// The audio library's XMA layer over our own decoding (audio/xma_stream.h),
// so the SDK's XMA decoder has nothing to do. A source voice's XMA object
// (voice +180, reached only through these helpers) is an opaque system heap
// handle for an Object here. Each stream copies the samples at its position
// into a guest staging buffer the voice's recompiled mixer reads; "ready" is
// capped at the output ring size the 360 would have had.
//
// Custom music: a stereo sound (only the music is stereo XMA) with a chosen
// track reads that track instead. The game's loop count still applies; its
// loop points don't. See docs/custom_music.md.

#include "guest.h"

#include "audio/music/track.h"
#include "audio/xma_packets.h"
#include "audio/xma_stream.h"
#include "hooks/custom_music.h"

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace {

// Decoding keeps twice the voice's ring size ahead, at least this many.
constexpr uint32_t kMinimumAhead = 4096;
constexpr uint32_t kBothInUse = 0x80070005;

struct StreamState {
  uint32_t sample_rate = 0;
  uint32_t ring_samples = 0;  // the output ring's size the voice asked for: the "ready" cap
  uint32_t channels = 0;
  uint32_t input = 0;    // the sound's data (guest), 0 when none
  uint32_t pending = 0;  // a second sound given while one plays, not seen in play
  uint32_t pending_size = 0;
  uint32_t staging = 0;  // where the voice reads samples (guest, system heap)
  uint32_t staging_samples = 0;
  uint32_t consumed = 0;
  audio::xma::Stream stream;
  std::unique_ptr<audio::music::Track> custom;
};

struct Object {
  std::mutex mutex;
  bool contexts_made = false;
  std::vector<std::unique_ptr<StreamState>> streams;
};

std::mutex g_objects_mutex;
std::unordered_map<uint32_t, std::shared_ptr<Object>> g_objects;

rex::memory::Memory* Memory() {
  return rex::system::kernel_state()->memory();
}

std::shared_ptr<Object> Find(uint32_t handle) {
  std::lock_guard lock(g_objects_mutex);
  auto it = g_objects.find(handle);
  return it == g_objects.end() ? nullptr : it->second;
}

uint32_t Ahead(const StreamState& s) {
  return std::max(s.ring_samples * 2, kMinimumAhead);
}

bool Playing(const StreamState& s) {
  return s.custom ? s.custom->playing() : s.stream.playing();
}

void DecodeAhead(StreamState& s) {
  if (s.custom) {
    s.custom->DecodeAhead(Ahead(s));
    if (s.custom->WantsNext()) {
      // Shuffle: queue the next track before this one ends; without one it loops.
      auto next = custom_music::NextTrack(s.sample_rate, s.channels, Ahead(s));
      if (next) {
        s.custom->Chain(std::move(next));
      } else {
        s.custom->SetShuffle(false);
      }
    }
  } else {
    s.stream.DecodeAhead(Ahead(s));
  }
}

uint32_t Contiguous(const StreamState& s, uint32_t cap) {
  return s.custom ? s.custom->Contiguous(cap) : s.stream.Contiguous(cap);
}

uint32_t ReadyCount(const StreamState& s, uint32_t cap) {
  return s.custom ? s.custom->Ready(cap) : s.stream.Ready(cap);
}

uint32_t Consume(StreamState& s, uint32_t count) {
  return s.custom ? s.custom->Consume(count) : s.stream.Consume(count);
}

const uint8_t* SamplesAtPosition(const StreamState& s) {
  return s.custom ? s.custom->SamplesAt(s.custom->position())
                  : s.stream.SamplesAt(s.stream.position());
}

void FreeBuffer(StreamState& s) {
  s.stream.End();
  s.custom.reset();
  if (s.staging) {
    Memory()->SystemHeapFree(s.staging);
    s.staging = 0;
  }
  s.input = 0;
}

// Copies the contiguous samples at the position, at most a ring's worth, to staging.
uint32_t Stage(uint8_t* base, StreamState& s) {
  const uint32_t count = std::min(Contiguous(s, s.ring_samples), s.staging_samples);
  if (count) {
    std::memcpy(REX_RAW_ADDR(s.staging), SamplesAtPosition(s), size_t(count) * s.channels * 2);
  }
  return count;
}

void Reset(StreamState& s) {
  FreeBuffer(s);
  s.pending = s.pending_size = 0;
  s.consumed = 0;
}

bool Start(uint8_t* base, StreamState& s, uint32_t data, uint32_t size) {
  FreeBuffer(s);
  // REX_RAW_ADDR, not base + data: the 0xE0000000-0xFFFFFFFF range sits
  // 4 KB further on in host memory (REX_PHYS_HOST_OFFSET), and SBX's banks
  // load there (FD8C6800...).
  const uint8_t* host = REX_RAW_ADDR(data);
  s.staging_samples = std::max(s.ring_samples, 1u);
  const uint32_t bytes = s.staging_samples * s.channels * 2;
  s.staging = Memory()->SystemHeapAlloc(bytes);
  if (!s.staging) {
    REXLOG_ERROR("xma: no system heap for {} bytes", bytes);
    return false;
  }
  if (s.channels == 2) {
    s.custom = custom_music::TakeTrack(data, host, size, s.sample_rate, s.channels, Ahead(s));
    if (s.custom) {
      s.custom->SetShuffle(custom_music::Shuffle());
      s.input = data;
      return true;
    }
  }
  if (!s.stream.Begin(host, size, s.channels, s.sample_rate)) {
    REXLOG_ERROR("xma: couldn't start the decoder ({} channels, {} Hz)", s.channels,
                 s.sample_rate);
    FreeBuffer(s);
    return false;
  }
  s.input = data;
  s.stream.DecodeAhead(Ahead(s));
  return true;
}

bool Valid(const StreamState& s) {
  return s.input && Playing(s);
}

// Moves to a second sound once the first has played out.
void Advance(uint8_t* base, StreamState& s) {
  if (s.input && !Playing(s)) {
    FreeBuffer(s);
    if (s.pending) {
      const uint32_t data = s.pending, size = s.pending_size;
      s.pending = s.pending_size = 0;
      Start(base, s, data, size);
    }
  }
}

// Runs `f(state)` on stream r4 of object r3 under its lock; r3 = `none` for
// a handle or stream that isn't ours.
template <typename F>
void OnStream(PPCContext& ctx, uint32_t none, F f) {
  auto object = Find(ctx.r3.u32);
  const uint32_t index = ctx.r4.u32;
  if (!object) {
    REXLOG_ERROR("xma: unknown object {:08X} (from {:08X})", ctx.r3.u32, uint32_t(ctx.lr));
    ctx.r3.u64 = none;
    return;
  }
  std::lock_guard lock(object->mutex);
  if (index >= object->streams.size()) {
    REXLOG_ERROR("xma: no stream {} in {:08X}", index, ctx.r3.u32);
    ctx.r3.u64 = none;
    return;
  }
  ctx.r3.u64 = f(*object->streams[index]);
}

}  // namespace

// XmaObject::Create (sub_82445690): r3 stream count, r4 descriptions of 12
// bytes each (sample rate +0, output ring samples +4, channels +8), r5 flags
// with bit 0 = contexts made later, r6 out handle.
extern "C" REX_FUNC(sub_82445690) {
  REX_FUNC_PROLOGUE();
  const uint32_t count = ctx.r3.u32, descriptions = ctx.r4.u32, flags = ctx.r5.u32,
                 out = ctx.r6.u32;
  auto object = std::make_shared<Object>();
  object->contexts_made = !(flags & 1);
  for (uint32_t i = 0; i < count; i++) {
    auto s = std::make_unique<StreamState>();
    const uint32_t d = descriptions + 12 * i;
    s->sample_rate = guest::LoadU32(base, d);
    s->ring_samples = guest::LoadU32(base, d + 4);
    s->channels = guest::LoadU8(base, d + 8);
    object->streams.push_back(std::move(s));
  }
  const uint32_t handle = Memory()->SystemHeapAlloc(16);
  if (!handle) {
    ctx.r3.u64 = 0x8007000E;
    return;
  }
  {
    std::lock_guard lock(g_objects_mutex);
    g_objects[handle] = std::move(object);
  }
  guest::StoreU32(base, out, handle);
  ctx.r3.u64 = 0;
}

// XmaObject::Destroy (sub_824458C0)
extern "C" REX_FUNC(sub_824458C0) {
  REX_FUNC_PROLOGUE();
  const uint32_t handle = ctx.r3.u32;
  std::shared_ptr<Object> object;
  {
    std::lock_guard lock(g_objects_mutex);
    auto it = g_objects.find(handle);
    if (it != g_objects.end()) {
      object = std::move(it->second);
      g_objects.erase(it);
    }
  }
  if (object) {
    std::lock_guard lock(object->mutex);
    for (auto& s : object->streams) {
      Reset(*s);
    }
    Memory()->SystemHeapFree(handle);
  }
  ctx.r3.u64 = 0;
}

// XmaObject::ReleaseContexts (sub_82445910) and MakeContexts (sub_824460E0):
// only the "made" state is kept; sub_82445988 reads it.
extern "C" REX_FUNC(sub_82445910) {
  REX_FUNC_PROLOGUE();
  if (auto object = Find(ctx.r3.u32)) {
    std::lock_guard lock(object->mutex);
    object->contexts_made = false;
  }
  ctx.r3.u64 = 0;
}

extern "C" REX_FUNC(sub_824460E0) {
  REX_FUNC_PROLOGUE();
  if (auto object = Find(ctx.r3.u32)) {
    std::lock_guard lock(object->mutex);
    object->contexts_made = true;
  }
  ctx.r3.u64 = 0;
}

extern "C" REX_FUNC(sub_82445988) {
  REX_FUNC_PROLOGUE();
  auto object = Find(ctx.r3.u32);
  ctx.r3.u64 = object && object->contexts_made ? 1 : 0;
}

// XmaObject::SetInputBuffer (sub_82445998): r5 data, r6 size in bytes.
extern "C" REX_FUNC(sub_82445998) {
  REX_FUNC_PROLOGUE();
  const uint32_t data = ctx.r5.u32, size = ctx.r6.u32;
  OnStream(ctx, kBothInUse, [&](StreamState& s) -> uint32_t {
    if (!s.input) {
      return Start(base, s, data, size) ? 0 : kBothInUse;
    }
    if (s.pending) {
      return kBothInUse;
    }
    REXLOG_WARN("xma: a second sound ({:08X}) given while {:08X} plays", data, s.input);
    s.pending = data;
    s.pending_size = size;
    return 0;
  });
}

// (object, stream, address): 1 if a sound at that address is still playing.
extern "C" REX_FUNC(sub_82445A70) {
  REX_FUNC_PROLOGUE();
  const uint32_t address = ctx.r5.u32;
  OnStream(ctx, 0, [&](StreamState& s) -> uint32_t {
    return (Valid(s) && s.input == address) || s.pending == address;
  });
}

// (object, stream): 1 unless both input slots are taken.
extern "C" REX_FUNC(sub_82445AD0) {
  REX_FUNC_PROLOGUE();
  OnStream(ctx, 0, [&](StreamState& s) -> uint32_t { return !(Valid(s) && s.pending); });
}

// (object, stream): 1 if no sound is playing.
extern "C" REX_FUNC(sub_82445B28) {
  REX_FUNC_PROLOGUE();
  OnStream(ctx, 1, [&](StreamState& s) -> uint32_t { return !Valid(s) && !s.pending; });
}

// (object, stream): samples ready.
extern "C" REX_FUNC(sub_82445B90) {
  REX_FUNC_PROLOGUE();
  OnStream(ctx, 0, [&](StreamState& s) -> uint32_t {
    return s.input ? ReadyCount(s, s.ring_samples) : 0;
  });
}

// (object, stream, r5 out address): where to read, and the contiguous samples there.
extern "C" REX_FUNC(sub_82445DC0) {
  REX_FUNC_PROLOGUE();
  const uint32_t out = ctx.r5.u32;
  OnStream(ctx, 0, [&](StreamState& s) -> uint32_t {
    guest::StoreU32(base, out, s.staging);
    return s.input ? Stage(base, s) : 0;
  });
}

// (object, stream, r5 samples, r6 out address): takes up to that many samples.
extern "C" REX_FUNC(sub_82445C08) {
  REX_FUNC_PROLOGUE();
  const uint32_t count = ctx.r5.u32, out = ctx.r6.u32;
  OnStream(ctx, 0, [&](StreamState& s) -> uint32_t {
    guest::StoreU32(base, out, s.staging);
    if (!s.input) {
      return 0;
    }
    Stage(base, s);
    const uint32_t taken = Consume(s, std::min(count, s.staging_samples));
    s.consumed += taken;
    DecodeAhead(s);
    return taken;
  });
}

// (object, stream): samples taken so far.
extern "C" REX_FUNC(sub_82445FF8) {
  REX_FUNC_PROLOGUE();
  OnStream(ctx, 0, [&](StreamState& s) -> uint32_t { return s.consumed; });
}

// XmaObject::ResetStream (sub_82445E68)
extern "C" REX_FUNC(sub_82445E68) {
  REX_FUNC_PROLOGUE();
  OnStream(ctx, 0, [&](StreamState& s) -> uint32_t {
    Reset(s);
    return 0;
  });
}

// (object, stream): the error status, always 0.
extern "C" REX_FUNC(sub_82445F30) {
  REX_FUNC_PROLOGUE();
  OnStream(ctx, 0, [&](StreamState&) -> uint32_t { return 0; });
}

// XmaObject::SetLoopData (sub_82445F80): r5 loop data with start bit +0 and
// end bit +4 (26 bits each), last-frame subframes - 1 +8, start skip +9, count +10.
extern "C" REX_FUNC(sub_82445F80) {
  REX_FUNC_PROLOGUE();
  const uint32_t loop = ctx.r5.u32;
  const uint32_t start_bit = guest::LoadU32(base, loop) & 0x3FFFFFF;
  const uint32_t end_bit = guest::LoadU32(base, loop + 4) & 0x3FFFFFF;
  const uint32_t end_subframe = guest::LoadU8(base, loop + 8) & 3;
  const uint32_t skip = guest::LoadU8(base, loop + 9) & 7;
  const uint32_t count = guest::LoadU8(base, loop + 10);
  OnStream(ctx, 0, [&](StreamState& s) -> uint32_t {
    if (s.custom) {
      s.custom->SetLoopCount(count);
      if (custom_music::Logging()) {
        REXLOG_INFO("custom_music: loop count {} from the game", count);
      }
      return 0;
    }
    s.stream.SetLoop(start_bit, end_bit, skip, end_subframe, count);
    return 0;
  });
}

// (object, stream, r5 the start's bit offset, r6 subframes to skip).
extern "C" REX_FUNC(sub_82446088) {
  REX_FUNC_PROLOGUE();
  const uint32_t bit = ctx.r5.u32 & 0x3FFFFFF, skip = ctx.r6.u32 & 7;
  OnStream(ctx, 0, [&](StreamState& s) -> uint32_t {
    if (!s.custom) {
      s.stream.SetStart(bit, skip);
    }
    return 0;
  });
}

// XmaObject::Lock (sub_824461B0), IsLocked (sub_82446310), Unlock
// (sub_82446490): nothing to wait for. Unlock decodes ahead.
extern "C" REX_FUNC(sub_824461B0) {
  REX_FUNC_PROLOGUE();
  ctx.r3.u64 = 0;
}

extern "C" REX_FUNC(sub_82446310) {
  REX_FUNC_PROLOGUE();
  ctx.r3.u64 = 1;
}

// The hardware wait: polled sub_82446310 and reset the XMA hardware after
// 1/8 s. Nothing to wait for.
extern "C" REX_FUNC(sub_82446248) {
  REX_FUNC_PROLOGUE();
  ctx.r3.u64 = 0;
}

extern "C" REX_FUNC(sub_82446490) {
  REX_FUNC_PROLOGUE();
  if (auto object = Find(ctx.r3.u32)) {
    std::lock_guard lock(object->mutex);
    for (auto& s : object->streams) {
      Advance(base, *s);
      DecodeAhead(*s);
    }
  }
  ctx.r3.u64 = 0;
}

// Reads the XMA registers' context array address at boot; no hardware.
extern "C" REX_FUNC(sub_82445678) {
  REX_FUNC_PROLOGUE();
}

extern "C" REX_FUNC(sub_82446018) {
  REX_FUNC_PROLOGUE();
  // (object, stream, r5 out): the input buffer's address, read offset and
  // word 1's low 3 bits. Called by the flush (sub_824539F0); no input
  // position is kept, so zeros.
  static bool logged = false;
  if (!logged) {
    logged = true;
    REXLOG_WARN("xma: sub_82446018 (the input position) called from {:08X}; answered 0",
                uint32_t(ctx.lr));
  }
  for (uint32_t i = 0; i < 3; i++) {
    guest::StoreU32(base, ctx.r5.u32 + 4 * i, 0);
  }
  ctx.r3.u64 = 0;
}

