// Voice chat's engine (see voice.h): SBX's null engine behind the voice
// library's entry points and vtable, and the library's step in the audio
// engine's set-up. Voice chat comes back later over SBX's online layer.
// With the flag off the library runs as compiled; its worker thread is
// skipped either way (it found no talkers and fed nothing in play).

#include "game/voice.h"

#include "base/settings.h"
#include "hooks/guest_call.h"

SBX_SETTING_BOOL(native_voice, true, "Overrides", "System",
                 "Voice chat's engine: a null engine in place of the voice library (nothing played).");

namespace game::voice {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;
using guest::StackFrame;

// The library engine's vtable (writable, filled once) and its methods.
constexpr uint32_t kEngineVtable = 0x82959B30;
constexpr uint32_t kEngineMethods[VoiceEngineSlots::kCount] = {
    0x825602B8, 0x82560CF8, 0x825602E0, 0x82560368, 0x825603D8, 0x82560EC8, 0x82560F38, 0x82560448,
    0x82560470, 0x82560528, 0x82560FA8, 0x825610B0, 0x82561110, 0x825605B0, 0x82560608, 0x825611D0,
    0x82561228, 0x82561290, 0x82560638, 0x82560640, 0x82561318, 0x82561388,
};

// XMemAlloc's attributes for the engine (zeroed, from the heap).
constexpr uint32_t kEngineAttributes = 0x618A800C;
// XMemAlloc's attributes for the effect tables.
// reach: unused with native_audio_cars, native_audio_runtime, native_voice (only from sub_8255E910)
constexpr uint32_t kEffectAttributes = 0x608A2002;

// The library's effects (writable), added to the audio engine's when XAudio
// starts (CreateAudioEngine, sub_8255E910, from XAudio's initialize).
// reach: unused with native_audio_cars, native_audio_runtime, native_voice (only from sub_8255E910)
constexpr uint32_t kVoiceEffects = 0x8264D1BC;

// The chat processing mode's word (read-only): chat data goes through it.
constexpr uint32_t kChatModeWord = 0x82064308;

// A remote talker id the library leaves out of the remote talkers it lists.
constexpr uint64_t kUnlistedIdBits = 0xFBDF00DDEADBEEF0ull;

// Result codes.
constexpr uint32_t kOk = 0;
constexpr uint32_t kFalse = 1;
constexpr uint32_t kPending = 0x8000000A;
constexpr uint32_t kFail = 0x80004005;
constexpr uint32_t kOutOfMemory = 0x8007000E;
constexpr uint32_t kInvalidArgument = 0x80070057;

bool Failed(uint32_t result) { return int32_t(result) < 0; }

// XMemAlloc (sub_82295118) and XMemFree (sub_822951B0).
uint32_t Allocate(Guest& g, uint32_t bytes, uint32_t attributes) {
  return g.Call(sub_82295118, bytes, attributes);
}
void Free(Guest& g, uint32_t block, uint32_t attributes) { g.Call(sub_822951B0, block, attributes); }

// memcpy (sub_8258CB90, wrapped).
void Copy(Guest& g, uint32_t to, uint32_t from, uint32_t bytes) { g.Call(sub_8258CB90, to, from, bytes); }

// --- The null engine ---

NullRemoteTalker* RemoteTalker(NullVoiceEngine* engine, uint32_t index) {
  return Element<NullRemoteTalker>(AddressOf(engine) + uint32_t(sizeof(NullVoiceEngine)), index);
}

// The first remote talker with `id` (0 finds a free entry), or nullptr.
NullRemoteTalker* FindRemoteTalker(NullVoiceEngine* engine, uint64_t id) {
  for (uint32_t i = 0; i < engine->max_remote_talkers; i++) {
    NullRemoteTalker* talker = RemoteTalker(engine, i);
    if (talker->id == id) {
      return talker;
    }
  }
  return nullptr;
}

// A local user's talker; users past the four hold none.
bool HoldsLocalTalker(const NullVoiceEngine* engine, uint32_t user) {
  return user < 4 && engine->local_talker[user] != 0;
}

bool HasMode(const u32_be* modes, uint32_t count, uint32_t mode) {
  for (uint32_t i = 0; i < count; i++) {
    if (modes[i] == mode) {
      return true;
    }
  }
  return false;
}

// Starting or stopping modes: each in turn while the talker has it; the last
// one's result (a mode it doesn't have ends the list; none at all is an
// invalid argument).
uint32_t ChangeModes(const u32_be* talker_modes, uint32_t talker_mode_count, const u32_be* modes,
                     uint32_t count) {
  uint32_t result = kInvalidArgument;
  for (uint32_t i = 0; i < count; i++) {
    if (!HasMode(talker_modes, talker_mode_count, modes[i])) {
      break;
    }
    result = kOk;
  }
  return result;
}

uint32_t ChangeLocalModes(NullVoiceEngine* engine, uint32_t user, const u32_be* modes, uint32_t count) {
  if (!HoldsLocalTalker(engine, user)) {
    return kInvalidArgument;
  }
  return ChangeModes(engine->local_modes, engine->local_mode_count, modes, count);
}

uint32_t ChangeRemoteModes(NullVoiceEngine* engine, uint64_t id, const u32_be* modes, uint32_t count) {
  if (FindRemoteTalker(engine, id) == nullptr) {
    return kInvalidArgument;
  }
  return ChangeModes(engine->remote_modes, engine->remote_mode_count, modes, count);
}

// The modes a talker takes: the first two.
void CopyModes(u32_be* to, u32_be* to_count, uint32_t from, uint32_t count) {
  const uint32_t kept = count < NullVoiceEngine::kMaxModes ? count : NullVoiceEngine::kMaxModes;
  for (uint32_t i = 0; i < kept; i++) {
    to[i] = *Element<u32_be>(from, i);
  }
  *to_count = kept;
}

uint32_t AddRef(NullVoiceEngine* engine) {
  engine->ref_count += 1;
  return engine->ref_count;
}

// Freed with the last reference.
uint32_t Release(Guest& g, NullVoiceEngine* engine) {
  engine->ref_count -= 1;
  const uint32_t count = engine->ref_count;
  if (count == 0) {
    Free(g, AddressOf(engine), kEngineAttributes);
  }
  return count;
}

// Nothing else uses the engine, so a lock is always had.
uint32_t Lock(uint32_t type) { return type < 3 ? kOk : kInvalidArgument; }

uint32_t SetMaxDecodePackets(NullVoiceEngine* engine, uint32_t packets) {
  engine->max_decode_packets = packets;
  return kOk;
}

// A user takes one of the local talkers made at the start (a user registered
// twice takes a second, as the library does).
uint32_t RegisterLocalTalker(NullVoiceEngine* engine, uint32_t user) {
  if (engine->free_local_talkers == 0) {
    return kFail;
  }
  if (user >= 4) {
    return kInvalidArgument;
  }
  engine->free_local_talkers -= 1;
  engine->local_talker[user] = 1;
  return kOk;
}

uint32_t UnregisterLocalTalker(NullVoiceEngine* engine, uint32_t user) {
  if (HoldsLocalTalker(engine, user)) {
    engine->local_talker[user] = 0;
    engine->free_local_talkers += 1;
  }
  return kOk;
}

uint32_t RegisterRemoteTalker(NullVoiceEngine* engine, uint64_t id, uint32_t output_voice) {
  NullRemoteTalker* talker = FindRemoteTalker(engine, 0);
  if (talker == nullptr) {
    return kFail;
  }
  talker->id = id;
  talker->output_voice = output_voice;
  return kOk;
}

uint32_t UnregisterRemoteTalker(NullVoiceEngine* engine, uint64_t id) {
  NullRemoteTalker* talker = FindRemoteTalker(engine, id);
  if (talker == nullptr) {
    return kInvalidArgument;
  }
  talker->id = 0;
  talker->output_voice = 0;
  return kOk;
}

// The registered remote talkers' ids, in entry order; the caller's count
// isn't checked.
uint32_t RemoteTalkers(NullVoiceEngine* engine, u32_be* count, u64_be* ids) {
  *count = 0;
  for (uint32_t i = 0; i < engine->max_remote_talkers; i++) {
    const uint64_t id = RemoteTalker(engine, i)->id;
    if (id != 0 && (id & kUnlistedIdBits) != kUnlistedIdBits) {
      ids[*count] = id;
      *count += 1;
    }
  }
  return kOk;
}

uint32_t SetRemoteOutputVoice(NullVoiceEngine* engine, uint64_t id, uint32_t output_voice) {
  NullRemoteTalker* talker = FindRemoteTalker(engine, id);
  if (talker == nullptr) {
    return kInvalidArgument;
  }
  if (talker->output_voice == output_voice) {
    return kFalse;
  }
  talker->output_voice = output_voice;
  return kOk;
}

// Remote talkers' calls that only touch their audio.
uint32_t RemoteTalkerCall(NullVoiceEngine* engine, uint64_t id) {
  return FindRemoteTalker(engine, id) != nullptr ? kOk : kInvalidArgument;
}

// No headset: no local chat data, ever (the size and packet count 0).
uint32_t LocalChatData(NullVoiceEngine* engine, uint32_t user, u32_be* size, u32_be* packets) {
  if (!HoldsLocalTalker(engine, user) ||
      !HasMode(engine->local_modes, engine->local_mode_count, *At<u32_be>(kChatModeWord))) {
    return kInvalidArgument;
  }
  if (packets != nullptr) {
    *packets = 0;
  }
  *size = 0;
  return kPending;
}

// Received chat data is taken whole and dropped (*size stays as given).
uint32_t SubmitChatData(NullVoiceEngine* engine, uint64_t id) {
  if (FindRemoteTalker(engine, id) == nullptr) {
    return kInvalidArgument;
  }
  if (!HasMode(engine->remote_modes, engine->remote_mode_count, *At<u32_be>(kChatModeWord))) {
    return kFail;
  }
  return kOk;
}

// The library's vtable filled (sub_825614A8), once.
void FillEngineVtable(u32_be* vtable) {
  if (vtable[0] != 0) {
    return;
  }
  for (uint32_t slot = 0; slot < VoiceEngineSlots::kCount; slot++) {
    vtable[slot] = kEngineMethods[slot];
  }
}

// Voice::Init (sub_825615C8): the null engine for the parameters; *engine_out
// 0 on failure.
uint32_t InitEngine(Guest& g, const VoiceEngineParams* params, u32_be* engine_out) {
  FillEngineVtable(At<u32_be>(kEngineVtable));
  const uint32_t remote_talkers = params->max_remote_talkers;
  NullVoiceEngine* engine = At<NullVoiceEngine>(Allocate(
      g, uint32_t(sizeof(NullVoiceEngine) + sizeof(NullRemoteTalker) * remote_talkers), kEngineAttributes));
  if (engine == nullptr) {
    *engine_out = 0;
    return kOutOfMemory;
  }
  engine->vtable = kEngineVtable;
  engine->ref_count = 1;
  engine->max_remote_talkers = remote_talkers;
  engine->max_local_talkers = params->max_local_talkers;
  engine->free_local_talkers = params->max_local_talkers;
  for (uint32_t user = 0; user < 4; user++) {
    engine->local_talker[user] = 0;
  }
  CopyModes(engine->local_modes, &engine->local_mode_count, params->local_modes, params->local_mode_count);
  CopyModes(engine->remote_modes, &engine->remote_mode_count, params->remote_modes,
            params->remote_mode_count);
  engine->max_decode_packets = 0;
  for (uint32_t i = 0; i < remote_talkers; i++) {
    *RemoteTalker(engine, i) = NullRemoteTalker{};
  }
  *engine_out = AddressOf(engine);
  return kOk;
}

// XHVCreateEngine (sub_8255EA18): the engine made; one that failed half-made
// released.
uint32_t CreateEngineFull(Guest& g, const VoiceEngineParams* params, uint32_t worker_thread,
                          uint32_t no_worker, u32_be* engine) {
  (void)worker_thread;
  (void)no_worker;
  const uint32_t result = InitEngine(g, params, engine);
  if (Failed(result) && *engine != 0) {
    g.CallVirtual(At<uint8_t>(*engine), VoiceEngineSlots::kRelease);
    *engine = 0;
  }
  return result;
}

// --- The audio engine's set-up ---

// reach: unused with native_audio_cars, native_audio_runtime, native_voice (only from sub_8255E910)
const AudioEffectEntry* EffectAt(uint32_t entries, uint32_t index) {
  return Element<AudioEffectEntry>(entries, index);
}

// reach: unused with native_audio_cars, native_audio_runtime, native_voice (only from sub_8255E910)
bool InTable(const AudioEffectTable* table, uint8_t id) {
  if (table == nullptr) {
    return false;
  }
  bool found = false;
  for (uint32_t i = 0; i < table->count; i++) {
    if (EffectAt(table->entries, i)->id == id) {
      found = true;
    }
  }
  return found;
}

// sub_8255E6E0: a new effect table, the game's effects then the library's
// that the game's lacks (by id); nullptr when out of memory.
// reach: unused with native_audio_cars, native_audio_runtime, native_voice (only from sub_8255E910)
AudioEffectTable* AddVoiceEffects(Guest& g, const AudioEffectTable* effects) {
  const AudioEffectTable* voice = At<AudioEffectTable>(kVoiceEffects);
  uint8_t added = 0;
  for (uint32_t i = 0; i < voice->count; i++) {
    if (!InTable(effects, EffectAt(voice->entries, i)->id)) {
      added = uint8_t(added + 1);
    }
  }
  AudioEffectTable* table = At<AudioEffectTable>(Allocate(g, 8, kEffectAttributes));
  if (table == nullptr) {
    return nullptr;
  }
  if (effects != nullptr) {
    table->count = effects->count;
  }
  table->count = uint8_t(table->count + added);
  table->entries = Allocate(g, table->count * 12u, kEffectAttributes);
  if (table->entries == 0) {
    Free(g, AddressOf(table), kEffectAttributes);
    return nullptr;
  }
  uint8_t next = 0;
  if (effects != nullptr) {
    next = effects->count;
    if (effects->entries != 0) {
      Copy(g, table->entries, effects->entries, next * 12u);
    }
  }
  const uint32_t voice_count = voice->count;
  const uint32_t voice_entries = voice->entries;
  for (uint32_t i = 0; i < voice_count; i++) {
    if (!InTable(effects, EffectAt(voice_entries, i)->id)) {
      Copy(g, table->entries + next * 12u, voice_entries + i * 12u, 12);
      next = uint8_t(next + 1);
    }
  }
  return table;
}

// sub_8255E910: the first audio engine maker in XAudio's table after this
// one (`slot`, up to `end`) run with the library's effects added and the two
// counts the voice library needs; the table freed if that fails.
// reach: unused with native_audio_cars, native_audio_runtime, native_voice (only from sub_8255E910)
uint32_t CreateAudioEngine(Guest& g, uint32_t slot, uint32_t end, const AudioEngineParams* params,
                           uint32_t engine) {
  StackFrame frame(g.ctx, 128);
  AudioEngineParams* own = At<AudioEngineParams>(frame.Local(80));
  const AudioEffectTable* effects = params->effects;
  *own = *params;
  own->effects = AddVoiceEffects(g, effects);
  if (own->effects.address == 0) {
    return kOutOfMemory;
  }
  if (own->unknown_0 < 4) {
    own->unknown_0 = 4;
  }
  if (own->unknown_1 < 3) {
    own->unknown_1 = 3;
  }
  uint32_t next = slot + 4;
  while (next < end && *At<u32_be>(next) == 0) {
    next += 4;
  }
  const uint32_t result = g.CallAddress(*At<u32_be>(next), next, end, own, engine);
  if (Failed(result) && own->effects.address != 0) {
    AudioEffectTable* table = own->effects;
    if (table->entries != 0) {
      Free(g, table->entries, kEffectAttributes);
      table->entries = 0;
    }
    Free(g, own->effects.address, kEffectAttributes);
  }
  return result;
}

}  // namespace

uint32_t CreateEngine(Guest& g, const VoiceEngineParams* params, uint32_t worker_thread, u32_be* engine) {
  return CreateEngineFull(g, params, worker_thread, 0, engine);
}

}  // namespace game::voice

namespace {

using game::NullVoiceEngine;
using game::u64_be;
using guest::At;
using guest::Guest;
using guest::u32_be;
namespace voice = game::voice;

bool On() { return SBX_GET(native_voice); }

}  // namespace

#define SBX_VOICE_FALLBACK(name) \
  REX_FUNC_PROLOGUE();           \
  if (!On()) {                   \
    __imp__##name(ctx, base);    \
    return;                      \
  }                              \
  Guest g(ctx, base);

// --- The library's entry points ---

// The audio engine maker in XAudio's table (XAudio's initialize).
// reach: unused with native_audio_cars, native_audio_runtime, native_voice
extern "C" REX_FUNC(sub_8255E910) {
  SBX_VOICE_FALLBACK(sub_8255E910)
  ctx.r3.u64 = voice::CreateAudioEngine(g, ctx.r3.u32, ctx.r4.u32, At<game::AudioEngineParams>(ctx.r5.u32),
                                        ctx.r6.u32);
}

// reach: unused with native_audio_cars, native_audio_runtime, native_voice
extern "C" REX_FUNC(sub_8255E6E0) {
  SBX_VOICE_FALLBACK(sub_8255E6E0)
  ctx.r3.u64 = guest::AddressOf(voice::AddVoiceEffects(g, At<game::AudioEffectTable>(ctx.r3.u32)));
}

// XHVCreateEngine's wrapper
extern "C" REX_FUNC(sub_8255EA98) {
  SBX_VOICE_FALLBACK(sub_8255EA98)
  ctx.r3.u64 =
      voice::CreateEngine(g, At<game::VoiceEngineParams>(ctx.r3.u32), ctx.r4.u32, At<u32_be>(ctx.r5.u32));
}

// XHVCreateEngine
extern "C" REX_FUNC(sub_8255EA18) {
  SBX_VOICE_FALLBACK(sub_8255EA18)
  ctx.r3.u64 = voice::CreateEngineFull(g, At<game::VoiceEngineParams>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32,
                                       At<u32_be>(ctx.r6.u32));
}

// Voice::Init: r3 the creation record (the parameters first).
extern "C" REX_FUNC(sub_825615C8) {
  SBX_VOICE_FALLBACK(sub_825615C8)
  const uint32_t params = *At<u32_be>(ctx.r3.u32);
  ctx.r3.u64 = voice::InitEngine(g, At<game::VoiceEngineParams>(params), At<u32_be>(ctx.r4.u32));
}

// The engine's vtable filled
extern "C" REX_FUNC(sub_825614A8) {
  SBX_VOICE_FALLBACK(sub_825614A8)
  voice::FillEngineVtable(At<u32_be>(ctx.r3.u32));
}

// The library's worker thread (r3 the engine), with the flag off: its
// started event signaled, then it returns without running.
extern "C" REX_FUNC(sub_825613F8) {
  REX_FUNC_PROLOGUE();
  game::VoiceLibraryEngine* engine = At<game::VoiceLibraryEngine>(ctx.r3.u32);
  guest_call::InFrame(ctx, base, 112, 0x82561470, [&](uint32_t) {
    Guest g(ctx, base);
    g.Call(sub_8259F898, uint32_t(engine->started_event));  // SetEvent
  });
  ctx.r3.u64 = 0;
}

// --- The engine's methods (vtable slots 0-21) ---

// 0 AddRef
extern "C" REX_FUNC(sub_825602B8) {
  SBX_VOICE_FALLBACK(sub_825602B8)
  (void)g;
  ctx.r3.u64 = voice::AddRef(At<NullVoiceEngine>(ctx.r3.u32));
}

// 1 Release
extern "C" REX_FUNC(sub_82560CF8) {
  SBX_VOICE_FALLBACK(sub_82560CF8)
  ctx.r3.u64 = voice::Release(g, At<NullVoiceEngine>(ctx.r3.u32));
}

// 2 Lock: r4 the kind
extern "C" REX_FUNC(sub_825602E0) {
  SBX_VOICE_FALLBACK(sub_825602E0)
  (void)g;
  ctx.r3.u64 = voice::Lock(ctx.r4.u32);
}

// 3 StartLocalModes: r4 the user, r5 the modes, r6 their count
extern "C" REX_FUNC(sub_82560368) {
  SBX_VOICE_FALLBACK(sub_82560368)
  (void)g;
  ctx.r3.u64 = voice::ChangeLocalModes(At<NullVoiceEngine>(ctx.r3.u32), ctx.r4.u32, At<u32_be>(ctx.r5.u32),
                                       ctx.r6.u32);
}

// 4 StopLocalModes
extern "C" REX_FUNC(sub_825603D8) {
  SBX_VOICE_FALLBACK(sub_825603D8)
  (void)g;
  ctx.r3.u64 = voice::ChangeLocalModes(At<NullVoiceEngine>(ctx.r3.u32), ctx.r4.u32, At<u32_be>(ctx.r5.u32),
                                       ctx.r6.u32);
}

// 5 StartRemoteModes: r4 the talker's id, r5 the modes, r6 their count
extern "C" REX_FUNC(sub_82560EC8) {
  SBX_VOICE_FALLBACK(sub_82560EC8)
  (void)g;
  ctx.r3.u64 = voice::ChangeRemoteModes(At<NullVoiceEngine>(ctx.r3.u32), ctx.r4.u64, At<u32_be>(ctx.r5.u32),
                                        ctx.r6.u32);
}

// 6 StopRemoteModes
extern "C" REX_FUNC(sub_82560F38) {
  SBX_VOICE_FALLBACK(sub_82560F38)
  (void)g;
  ctx.r3.u64 = voice::ChangeRemoteModes(At<NullVoiceEngine>(ctx.r3.u32), ctx.r4.u64, At<u32_be>(ctx.r5.u32),
                                        ctx.r6.u32);
}

// 7 SetMaxDecodePackets
extern "C" REX_FUNC(sub_82560448) {
  SBX_VOICE_FALLBACK(sub_82560448)
  (void)g;
  ctx.r3.u64 = voice::SetMaxDecodePackets(At<NullVoiceEngine>(ctx.r3.u32), ctx.r4.u32);
}

// 8 RegisterLocalTalker: r4 the user
extern "C" REX_FUNC(sub_82560470) {
  SBX_VOICE_FALLBACK(sub_82560470)
  (void)g;
  ctx.r3.u64 = voice::RegisterLocalTalker(At<NullVoiceEngine>(ctx.r3.u32), ctx.r4.u32);
}

// 9 UnregisterLocalTalker
extern "C" REX_FUNC(sub_82560528) {
  SBX_VOICE_FALLBACK(sub_82560528)
  (void)g;
  ctx.r3.u64 = voice::UnregisterLocalTalker(At<NullVoiceEngine>(ctx.r3.u32), ctx.r4.u32);
}

// 10 RegisterRemoteTalker: r4 the id, r5 and r6 effect chains, r7 the output voice
extern "C" REX_FUNC(sub_82560FA8) {
  SBX_VOICE_FALLBACK(sub_82560FA8)
  (void)g;
  ctx.r3.u64 = voice::RegisterRemoteTalker(At<NullVoiceEngine>(ctx.r3.u32), ctx.r4.u64, ctx.r7.u32);
}

// 11 UnregisterRemoteTalker
extern "C" REX_FUNC(sub_825610B0) {
  SBX_VOICE_FALLBACK(sub_825610B0)
  (void)g;
  ctx.r3.u64 = voice::UnregisterRemoteTalker(At<NullVoiceEngine>(ctx.r3.u32), ctx.r4.u64);
}

// 12 RemoteTalkers: r4 the count, r5 the ids
extern "C" REX_FUNC(sub_82561110) {
  SBX_VOICE_FALLBACK(sub_82561110)
  (void)g;
  ctx.r3.u64 =
      voice::RemoteTalkers(At<NullVoiceEngine>(ctx.r3.u32), At<u32_be>(ctx.r4.u32), At<u64_be>(ctx.r5.u32));
}

// 13 IsHeadsetPresent: no headset.
extern "C" REX_FUNC(sub_825605B0) {
  SBX_VOICE_FALLBACK(sub_825605B0)
  (void)g;
  ctx.r3.u64 = 0;
}

// 14 IsLocalTalking
extern "C" REX_FUNC(sub_82560608) {
  SBX_VOICE_FALLBACK(sub_82560608)
  (void)g;
  ctx.r3.u64 = 0;
}

// 15 IsRemoteTalking: nothing received is played.
extern "C" REX_FUNC(sub_825611D0) {
  SBX_VOICE_FALLBACK(sub_825611D0)
  (void)g;
  ctx.r3.u64 = 0;
}

// 16 SetRemoteOutputVoice: r4 the id, r5 the voice
extern "C" REX_FUNC(sub_82561228) {
  SBX_VOICE_FALLBACK(sub_82561228)
  (void)g;
  ctx.r3.u64 = voice::SetRemoteOutputVoice(At<NullVoiceEngine>(ctx.r3.u32), ctx.r4.u64, ctx.r5.u32);
}

// 17 SetRemoteEffectParameter: r4 the id
extern "C" REX_FUNC(sub_82561290) {
  SBX_VOICE_FALLBACK(sub_82561290)
  (void)g;
  ctx.r3.u64 = voice::RemoteTalkerCall(At<NullVoiceEngine>(ctx.r3.u32), ctx.r4.u64);
}

// 18 DataReady: the users with chat data, none.
extern "C" REX_FUNC(sub_82560638) {
  SBX_VOICE_FALLBACK(sub_82560638)
  (void)g;
  ctx.r3.u64 = 0;
}

// 19 LocalChatData: r4 the user, r5 the buffer, r6 its size, r7 the packet count
extern "C" REX_FUNC(sub_82560640) {
  SBX_VOICE_FALLBACK(sub_82560640)
  (void)g;
  ctx.r3.u64 = voice::LocalChatData(At<NullVoiceEngine>(ctx.r3.u32), ctx.r4.u32, At<u32_be>(ctx.r6.u32),
                                    At<u32_be>(ctx.r7.u32));
}

// 20 SetPlaybackPriority: r4 the id, r5 the user, r6 the priority
extern "C" REX_FUNC(sub_82561318) {
  SBX_VOICE_FALLBACK(sub_82561318)
  (void)g;
  ctx.r3.u64 = voice::RemoteTalkerCall(At<NullVoiceEngine>(ctx.r3.u32), ctx.r4.u64);
}

// 21 SubmitChatData: r4 the id, r5 the data, r6 its size
extern "C" REX_FUNC(sub_82561388) {
  SBX_VOICE_FALLBACK(sub_82561388)
  (void)g;
  ctx.r3.u64 = voice::SubmitChatData(At<NullVoiceEngine>(ctx.r3.u32), ctx.r4.u64);
}
