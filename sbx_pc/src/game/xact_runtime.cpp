// SBX's cue runtime under the game's XACT calls (--native_audio_runtime, off
// by default; audio/cues/). With the setting on when the engine is made, the
// game gets SBX's engine from XACTCreateEngine and XACT's engine is never
// made: the global settings, the categories, every wave bank and sound bank
// and their cues are SBX's, mixed into the audio output's frames, their
// states as XACT reports them. With it off every override below runs XACT's
// function.
// SBX's objects are small guest blocks that carry XACT's own vtables, so the
// game's virtual calls land here; every override runs XACT's function for an
// object that isn't SBX's. docs/audio.md, "SBX's cue runtime".
// --log_cues logs the cue calls and the states the game reads back, on
// either side, for comparing runs.

#include "audio/cues/cue_runtime.h"
#include "audio/music/track.h"
#include "base/load_counts.h"
#include "base/log.h"
#include "base/settings.h"
#include "game/guest_types.h"
#include "hooks/custom_music.h"
#include "subtick/frame_pacer.h"

#include <array>
#include <bit>
#include <chrono>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>

SBX_SETTING_BOOL(native_audio_runtime, false, "Overrides", "Audio",
                 "SBX's cue runtime plays every sound bank (the menu and HUD effects, the music) "
                 "in place of XACT, whose engine isn't made. Read when the audio engine is made.");
SBX_SETTING_STRING(audio_cue_resampler, "console", "Overrides", "Audio",
                   "SBX's cue runtime's resampler: console (linear, as the console's mixer) or "
                   "sinc (a windowed sinc). Read when the audio engine is made.",
                   sbx::kRestart);
SBX_SETTING_STRING(audio_cue_mono_levels, "1,1,0,0,0,0", "Overrides", "Audio",
                   "SBX's cue runtime: a mono cue's levels on the six channels (front left, front "
                   "right, center, low frequency, back left, back right), as measured from a "
                   "recording with native_audio_runtime off (tools/audio_ab.py mono).",
                   sbx::kRestart);
SBX_SETTING_BOOL(log_cues, false, "Logging", "Audio",
                 "Logs every cue call (prepare, play, stop, destroy) and each change of the state "
                 "the game reads back, with the tick, from XACT or SBX's cue runtime alike.");

namespace game {
namespace {

using guest::At;
using guest::Guest;
using guest::u16_be;
using guest::u32_be;

// XACT's interfaces' vtables (read-only data) and the slots the game calls.
// SBX's objects carry them; the game's sound layer (sound_cues.cpp, the
// slots in sound_layer.h) calls only the slots listed in each line's
// `reach: slots` (tools/derex/reach.py), every one of them overridden below.
struct XactEngineInterface {
  static constexpr uint32_t kVtable = 0x820721A0;  // reach: slots 1, 2, 4, 5, 6, 10, 12, 13
};
struct XactSoundBankInterface {
  // GetCueIndex 0, Prepare 1, Destroy 4, GetState 5.
  static constexpr uint32_t kVtable = 0x820728D8;  // reach: slots 0, 1, 4, 5
  static constexpr uint32_t kFileData = 16;        // the bank's file in memory
};
constexpr uint32_t kWaveBankVtable = 0x82072938;  // In-memory wave bank: Destroy 0. reach: slots 0
// Play 0, Stop 1, GetState 2, Destroy 3, the properties 15.
constexpr uint32_t kSimpleCueVtable = 0x82072748;  // reach: slots 0, 1, 2, 3, 15

// XACT's gain table: a volume byte to a gain (256 floats).
constexpr uint32_t kGainTable = 0x82072258;

// The attributes SBX's blocks are allocated with (XACT's small blocks').
constexpr uint32_t kBlockAttributes = 0x20840001;

// SBX's engine, banks and cues as the game holds them.
struct RuntimeObject {
  u32_be vtable;
  u32_be engine;
};
GUEST_SIZE(RuntimeObject, 8);

// XACT's runtime parameters (Initialize's r4), as XLAudio fills them.
struct EngineParameters {
  u32_be lookahead;
  u32_be settings;  // The global settings file's bytes.
  u32_be settings_size;
};

// The cue properties record (slot 15's r4).
struct CuePropertiesRecord {
  u16_be category;
  uint8_t track_count;
  uint8_t priority;
  u16_be wave_index;
  uint8_t pad_6[2];
  u32_be wave_milliseconds;
  uint8_t channels;
  uint8_t loop_count;
};
GUEST_OFFSET(CuePropertiesRecord, wave_milliseconds, 8);
GUEST_OFFSET(CuePropertiesRecord, channels, 12);

// A sound bank file's name (+74).
constexpr uint32_t kBankName = 74;

// The engine of SBX's that the game holds, and its runtime. One engine: XACT
// keeps a single engine too, and its count of references (XACT's +8).
uint32_t engine_address = 0;
uint32_t engine_references = 0;
std::shared_ptr<audio::cues::Runtime> runtime;
std::array<float, 256> gains;

bool IsEngine(uint32_t address) { return address != 0 && address == engine_address; }
bool IsWaveBank(uint32_t address) { return runtime && runtime->HasWaveBank(address); }
bool IsSoundBank(uint32_t address) { return runtime && runtime->HasSoundBank(address); }
bool IsCue(uint32_t address) { return runtime && runtime->HasCue(address); }

uint32_t AllocateBlock(Guest& g, uint32_t bytes) {
  return g.Call(sub_82295118, bytes, kBlockAttributes);  // XMemAlloc
}
void FreeBlock(Guest& g, uint32_t block) {
  g.Call(sub_822951B0, block, kBlockAttributes);  // XMemFree
}

uint32_t NewObject(Guest& g, uint32_t vtable) {
  const uint32_t block = AllocateBlock(g, sizeof(RuntimeObject));
  if (block != 0) {
    At<RuntimeObject>(block)->vtable = vtable;
    At<RuntimeObject>(block)->engine = engine_address;
  }
  return block;
}

// --- --log_cues ---

// Diagnostic only: each cue's name and the last state the game read, on
// either side. Nothing the game reads comes from here.
std::mutex log_mutex;
std::map<uint32_t, std::string> cue_names;
std::map<uint32_t, uint32_t> cue_states;
const auto log_start = std::chrono::steady_clock::now();

bool LoggingCues() { return SBX_GET(log_cues); }

std::string Stamp() {
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - log_start)
                      .count();
  return std::format("tick {} ({} ms)", subtick::GetFramePacer().TicksReleased(), ms);
}

std::string CueName(uint32_t cue) {
  std::lock_guard lock(log_mutex);
  auto found = cue_names.find(cue);
  return found != cue_names.end() ? found->second : std::format("cue {:08X}", cue);
}

void LogPrepare(const char* side, const char* bank_name, uint32_t index, int32_t result, uint32_t cue) {
  const std::string name = std::format("{}:{}", bank_name, index);
  if (result >= 0) {
    std::lock_guard lock(log_mutex);
    cue_names[cue] = name;
    cue_states.erase(cue);
  }
  SBX_LOG_INFO("cues: {}: {} prepare {} -> {:08X}", Stamp(), side, name, uint32_t(result));
}

void LogCall(const char* call, uint32_t cue, int32_t result) {
  SBX_LOG_INFO("cues: {}: {} {} -> {:08X}", Stamp(), CueName(cue), call, uint32_t(result));
}

void LogState(uint32_t cue, uint32_t state) {
  {
    std::lock_guard lock(log_mutex);
    auto found = cue_states.find(cue);
    if (found != cue_states.end() && found->second == state) {
      return;
    }
    cue_states[cue] = state;
  }
  SBX_LOG_INFO("cues: {}: {} reads state {:02X}", Stamp(), CueName(cue), state);
}

void ForgetCue(uint32_t cue) {
  std::lock_guard lock(log_mutex);
  cue_states.erase(cue);
}

// The runtime's own changes on the audio thread, with the output frame.
void LogRuntimeChange(uint32_t cue, uint32_t state, uint64_t frame) {
  SBX_LOG_INFO("cues: frame {}: {} becomes {:02X}", frame, CueName(cue), state);
}

// --- Custom music ---

// A custom track (docs/custom_music.md) read as a voice's frames, the way
// src/hooks/xma.cpp reads it for XAudio's voice: decoded a little ahead,
// with shuffle's next track chained before this one ends.
class CustomTrackSource : public audio::cues::FrameSource {
 public:
  CustomTrackSource(std::unique_ptr<audio::music::Track> track, uint32_t rate, uint32_t channels)
      : track_(std::move(track)), rate_(rate), channels_(channels) {}

  uint32_t channels() const override { return channels_; }
  bool ended() const override { return !track_->playing(); }

  uint32_t Read(float* out, uint32_t frames) override {
    uint32_t done = 0;
    while (done < frames) {
      DecodeAhead();
      const uint32_t count = track_->Contiguous(frames - done);
      if (count == 0) {
        break;
      }
      const uint8_t* samples = track_->SamplesAt(track_->position());
      for (uint32_t i = 0; i < count * channels_; i++) {
        out[size_t(done) * channels_ + i] =
            float(int16_t(audio::cues::ReadHalf(samples + 2 * i))) * (1.0f / 32768.0f);
      }
      track_->Consume(count);
      done += count;
    }
    return done;
  }

  static constexpr uint32_t kAhead = 8192;

 private:
  void DecodeAhead() {
    track_->DecodeAhead(kAhead);
    if (track_->WantsNext()) {
      auto next = custom_music::NextTrack(rate_, channels_, kAhead);
      if (next) {
        track_->Chain(std::move(next));
      } else {
        track_->SetShuffle(false);
      }
    }
  }

  std::unique_ptr<audio::music::Track> track_;
  uint32_t rate_, channels_;
};

std::unique_ptr<audio::cues::FrameSource> ReplaceMusic(const audio::cues::WaveStart& wave) {
  auto track = custom_music::TakeTrack(guest::AddressOf(wave.data), wave.data, wave.size, wave.rate,
                                       wave.channels, CustomTrackSource::kAhead);
  if (!track) {
    return nullptr;
  }
  track->SetShuffle(custom_music::Shuffle());
  // XAudio hands the loop count over only when it isn't 0 (`82453C98`).
  if (wave.loop_count != 0) {
    track->SetLoopCount(wave.loop_count);
  }
  return std::make_unique<CustomTrackSource>(std::move(track), wave.rate, wave.channels);
}

// --- The engine ---

audio::cues::RuntimeOptions Options() {
  audio::cues::RuntimeOptions options;
  if (SBX_GET(audio_cue_resampler) == "sinc") {
    options.resampling = audio::cues::Resampling::kSinc;
  }
  std::stringstream levels(SBX_GET(audio_cue_mono_levels));
  std::string item;
  for (size_t i = 0; i < options.mono_levels.size() && std::getline(levels, item, ','); i++) {
    try {
      options.mono_levels[i] = std::stof(item);
    } catch (...) {
      SBX_LOG_ERROR("audio runtime: audio_cue_mono_levels: '{}' isn't a number", item);
    }
  }
  options.replace_music = ReplaceMusic;
  if (LoggingCues()) {
    options.state_changed = LogRuntimeChange;
  }
  return options;
}

// XACTCreateEngine (r3 flags, r4 the engine out): SBX's engine, made once and
// handed out again as XACT hands out its one engine (no new reference).
int32_t CreateEngine(Guest& g, u32_be* out) {
  if (engine_address != 0) {
    *out = engine_address;
    return audio::cues::kOk;
  }
  const uint32_t engine = AllocateBlock(g, sizeof(RuntimeObject));
  if (engine == 0) {
    return audio::cues::kOutOfMemory;
  }
  At<RuntimeObject>(engine)->vtable = XactEngineInterface::kVtable;
  At<RuntimeObject>(engine)->engine = 0;
  for (uint32_t i = 0; i < gains.size(); i++) {
    gains[i] = float(*guest::Element<guest::f32_be>(kGainTable, i));
  }
  engine_address = engine;
  engine_references = 1;
  runtime = std::make_shared<audio::cues::Runtime>(gains.data(), Options());
  audio::cues::SetActiveRuntime(runtime);
  *out = engine;
  SBX_LOG_INFO("audio runtime: SBX's cue runtime is the audio engine ({} resampler)",
               SBX_GET(audio_cue_resampler));
  return audio::cues::kOk;
}

// Release: when the last reference goes, the runtime and every object it
// still holds go with the engine.
uint32_t ReleaseEngine(Guest& g) {
  if (engine_references != 0) {
    engine_references--;
  }
  if (engine_references != 0) {
    return engine_references;
  }
  std::vector<uint32_t> blocks;
  runtime->TakeAllKeys(&blocks);
  audio::cues::SetActiveRuntime(nullptr);
  runtime.reset();
  for (uint32_t block : blocks) {
    FreeBlock(g, block);
  }
  FreeBlock(g, engine_address);
  engine_address = 0;
  return 0;
}

// Initialize: the global settings the game read.
int32_t InitializeEngine(const EngineParameters* parameters) {
  if (parameters == nullptr) {
    return audio::cues::kInvalidArgument;
  }
  const uint32_t settings = parameters->settings;
  if (!runtime->Initialize(settings != 0 ? At<uint8_t>(settings) : nullptr,
                           parameters->settings_size)) {
    SBX_LOG_ERROR("audio runtime: the global settings at {:08X} didn't read", settings);
    return audio::cues::kInvalidArgument;
  }
  return audio::cues::kOk;
}

// CreateSoundBank (r4 the bytes, r5 the size, r8 the bank out).
int32_t CreateSoundBank(Guest& g, uint32_t bytes, uint32_t size, u32_be* out) {
  if (bytes == 0 || out == nullptr) {
    return audio::cues::kInvalidArgument;
  }
  const uint32_t bank = NewObject(g, XactSoundBankInterface::kVtable);
  if (bank == 0) {
    return audio::cues::kOutOfMemory;
  }
  if (!runtime->AddSoundBank(bank, At<uint8_t>(bytes), size)) {
    FreeBlock(g, bank);
    SBX_LOG_ERROR("audio runtime: the sound bank at {:08X} didn't read", bytes);
    return audio::cues::kInvalidArgument;
  }
  *out = bank;
  const std::string name = runtime->SoundBankName(bank);
  SBX_LOG_INFO("audio runtime: sound bank {}", name);
  if (base::load_counts::On()) {
    base::load_counts::g_sound_banks.fetch_add(1, std::memory_order_relaxed);
  }
  for (const std::string& part : runtime->SoundBankUnsupported(bank)) {
    SBX_LOG_ERROR("audio runtime: sound bank {} has {}: not played (silent)", name, part);
  }
  return audio::cues::kOk;
}

// CreateInMemoryWaveBank (the same arguments).
int32_t CreateWaveBank(Guest& g, uint32_t bytes, uint32_t size, u32_be* out) {
  if (bytes == 0 || out == nullptr) {
    return audio::cues::kInvalidArgument;
  }
  const uint32_t bank = NewObject(g, kWaveBankVtable);
  if (bank == 0) {
    return audio::cues::kOutOfMemory;
  }
  if (!runtime->AddWaveBank(bank, At<uint8_t>(bytes), size)) {
    FreeBlock(g, bank);
    SBX_LOG_ERROR("audio runtime: the wave bank at {:08X} didn't read", bytes);
    return audio::cues::kInvalidArgument;
  }
  *out = bank;
  return audio::cues::kOk;
}

// --- Sound banks ---

// Prepare (r4 the cue index, r5 flags, r6 the cue out).
int32_t PrepareCue(Guest& g, uint32_t bank, uint16_t index, u32_be* out) {
  if (out == nullptr) {
    return audio::cues::kInvalidArgument;
  }
  const uint32_t cue = NewObject(g, kSimpleCueVtable);
  if (cue == 0) {
    return audio::cues::kOutOfMemory;
  }
  const int32_t result = runtime->Prepare(bank, index, cue);
  if (result < 0) {
    FreeBlock(g, cue);
    return result;
  }
  *out = cue;
  return result;
}

// Destroy: the bank's cues go with it.
void DestroySoundBank(Guest& g, uint32_t bank) {
  std::vector<uint32_t> cues;
  runtime->RemoveSoundBank(bank, &cues);
  for (uint32_t cue : cues) {
    ForgetCue(cue);
    FreeBlock(g, cue);
  }
  FreeBlock(g, bank);
}

void DestroyWaveBank(Guest& g, uint32_t bank) {
  runtime->RemoveWaveBank(bank);
  FreeBlock(g, bank);
}

// --- Cues ---

void WriteProperties(CuePropertiesRecord* record, const audio::cues::CueProperties& properties) {
  record->category = properties.category;
  record->track_count = properties.track_count;
  record->priority = properties.priority;
  record->wave_index = properties.wave_index;
  record->wave_milliseconds = properties.wave_milliseconds;
  record->channels = properties.channels;
  record->loop_count = properties.loop_count;
}

void DestroyCue(Guest& g, uint32_t cue) {
  runtime->Destroy(cue);
  FreeBlock(g, cue);
}

// The name of XACT's sound bank (its file's +74), for the log.
std::string XactBankName(Guest& g, uint32_t bank) {
  const uint32_t data = g.CallVirtual(At<void>(bank), XactSoundBankInterface::kFileData);
  if (data == 0) {
    return std::format("bank {:08X}", bank);
  }
  return std::string(At<const char>(data + kBankName), strnlen(At<const char>(data + kBankName), 64));
}

}  // namespace
}  // namespace game

using game::Guest;
using guest::At;
using guest::u32_be;

// XACTCreateEngine: r3 the flags, r4 the engine out.
extern "C" REX_FUNC(sub_825A4B68) {
  REX_FUNC_PROLOGUE();
  if (!SBX_GET(native_audio_runtime) && game::engine_address == 0) {
    __imp__sub_825A4B68(ctx, base);  // reach: unused with native_audio_runtime
    return;
  }
  Guest g(ctx, base);
  ctx.r3.s64 = game::CreateEngine(g, At<u32_be>(ctx.r4.u32));
}

// An override's start: XACT's function for an object that isn't SBX's. With
// the setting on, XACT's engine is never made, so every object is SBX's.
#define SBX_RUNTIME_OBJECT(name, is_ours)                                            \
  REX_FUNC_PROLOGUE();                                                               \
  if (!(is_ours)) {                                                                  \
    /* reach: unused with native_audio_runtime (only from __imp__sub_825A4B68) */    \
    __imp__##name(ctx, base);                                                        \
    return;                                                                          \
  }                                                                                  \
  Guest g(ctx, base);

extern "C" REX_FUNC(sub_825A5DD8) {  // XACTEngine::Release
  SBX_RUNTIME_OBJECT(sub_825A5DD8, game::IsEngine(ctx.r3.u32))
  ctx.r3.u64 = game::ReleaseEngine(g);
}

extern "C" REX_FUNC(sub_825A54D8) {  // XACTEngine::Initialize: r4 the parameters
  SBX_RUNTIME_OBJECT(sub_825A54D8, game::IsEngine(ctx.r3.u32))
  ctx.r3.s64 = game::InitializeEngine(At<game::EngineParameters>(ctx.r4.u32));
}

// XACTEngine::DoWork: nothing to do for SBX's engine (no notifications are
// registered, and destroyed objects go at once).
extern "C" REX_FUNC(sub_825A6E98) {
  SBX_RUNTIME_OBJECT(sub_825A6E98, game::IsEngine(ctx.r3.u32))
  ctx.r3.u64 = 0;
}

extern "C" REX_FUNC(sub_825A6098) {  // XACTEngine::CreateSoundBank
  SBX_RUNTIME_OBJECT(sub_825A6098, game::IsEngine(ctx.r3.u32))
  ctx.r3.s64 = game::CreateSoundBank(g, ctx.r4.u32, ctx.r5.u32, At<u32_be>(ctx.r8.u32));
}

extern "C" REX_FUNC(sub_825A61B0) {  // XACTEngine::CreateInMemoryWaveBank
  SBX_RUNTIME_OBJECT(sub_825A61B0, game::IsEngine(ctx.r3.u32))
  ctx.r3.s64 = game::CreateWaveBank(g, ctx.r4.u32, ctx.r5.u32, At<u32_be>(ctx.r8.u32));
}

extern "C" REX_FUNC(sub_825A5690) {  // XACTEngine::GetCategory: r4 the name
  SBX_RUNTIME_OBJECT(sub_825A5690, game::IsEngine(ctx.r3.u32))
  // As XACT: -1 sign-extended, an index (or 0xFFFF) as it is.
  ctx.r3.s64 = int32_t(game::runtime->CategoryIndex(At<const char>(ctx.r4.u32)));
}

extern "C" REX_FUNC(sub_825A5718) {  // XACTEngine::SetVolume: r4 the category, f1 the volume
  SBX_RUNTIME_OBJECT(sub_825A5718, game::IsEngine(ctx.r3.u32))
  ctx.r3.s64 = game::runtime->SetCategoryVolume(uint16_t(ctx.r4.u32), float(ctx.f1.f64));
}

extern "C" REX_FUNC(sub_825A65C8) {  // XACTEngine::Pause: r4 the category, r5 pause
  SBX_RUNTIME_OBJECT(sub_825A65C8, game::IsEngine(ctx.r3.u32))
  ctx.r3.s64 = game::runtime->PauseCategory(uint16_t(ctx.r4.u32), ctx.r5.u32 != 0);
}

extern "C" REX_FUNC(sub_825B21A8) {  // XACTWaveBank::Destroy (in-memory wave banks)
  SBX_RUNTIME_OBJECT(sub_825B21A8, game::IsWaveBank(ctx.r3.u32))
  game::DestroyWaveBank(g, ctx.r3.u32);
  ctx.r3.u64 = 0;
}

extern "C" REX_FUNC(sub_825AC408) {  // XACTSoundBank::GetCueIndex: r4 the name
  SBX_RUNTIME_OBJECT(sub_825AC408, game::IsSoundBank(ctx.r3.u32))
  ctx.r3.u64 = game::runtime->CueIndex(ctx.r3.u32, At<const char>(ctx.r4.u32));
}

// XACTSoundBank::Prepare: r4 the cue index, r6 the cue out.
extern "C" REX_FUNC(sub_825ABF90) {
  REX_FUNC_PROLOGUE();
  const uint32_t bank = ctx.r3.u32, index = ctx.r4.u32 & 0xFFFF, out = ctx.r6.u32;
  Guest g(ctx, base);
  const bool ours = game::IsSoundBank(bank);
  if (ours) {
    ctx.r3.s64 = game::PrepareCue(g, bank, uint16_t(index), At<u32_be>(out));
  } else {
    // reach: unused with native_audio_runtime (only from __imp__sub_825A4B68)
    __imp__sub_825ABF90(ctx, base);
  }
  if (game::LoggingCues()) {
    const int32_t result = ctx.r3.s32;
    const uint32_t cue = result >= 0 && out != 0 ? uint32_t(*At<u32_be>(out)) : 0;
    const std::string name = ours ? game::runtime->SoundBankName(bank) : game::XactBankName(g, bank);
    game::LogPrepare(ours ? "SBX" : "XACT", name.c_str(), index, result, cue);
    ctx.r3.s64 = result;
  }
}

extern "C" REX_FUNC(sub_825ABED0) {  // XACTSoundBank::Destroy
  SBX_RUNTIME_OBJECT(sub_825ABED0, game::IsSoundBank(ctx.r3.u32))
  game::DestroySoundBank(g, ctx.r3.u32);
  ctx.r3.u64 = 0;
}

extern "C" REX_FUNC(sub_825AC3B8) {  // XACTSoundBank::GetState: r4 the state out
  SBX_RUNTIME_OBJECT(sub_825AC3B8, game::IsSoundBank(ctx.r3.u32))
  *At<u32_be>(ctx.r4.u32) = game::runtime->SoundBankState(ctx.r3.u32);
  ctx.r3.u64 = 0;
}

// The cue calls: SBX's runtime for SBX's cues, else XACT's; logged with
// --log_cues either way.
#define SBX_CUE_CALL(name, ours_body)                                                \
  REX_FUNC_PROLOGUE();                                                               \
  const uint32_t cue = ctx.r3.u32;                                                   \
  if (game::IsCue(cue)) {                                                            \
    Guest g(ctx, base);                                                              \
    ours_body;                                                                       \
  } else {                                                                           \
    /* reach: unused with native_audio_runtime (only from __imp__sub_825A4B68) */    \
    __imp__##name(ctx, base);                                                        \
  }

extern "C" REX_FUNC(sub_825AA098) {  // XACTCue::Play
  SBX_CUE_CALL(sub_825AA098, ctx.r3.s64 = game::runtime->Play(cue))
  if (game::LoggingCues()) {
    game::LogCall("play", cue, ctx.r3.s32);
  }
}

extern "C" REX_FUNC(sub_825AA140) {  // XACTCue::Stop: r4 the flags (1 immediately)
  SBX_CUE_CALL(sub_825AA140, ctx.r3.s64 = game::runtime->Stop(cue, ctx.r4.u32))
  if (game::LoggingCues()) {
    game::LogCall("stop", cue, ctx.r3.s32);
  }
}

extern "C" REX_FUNC(sub_825AA350) {  // XACTCue::GetState: r4 the state out
  const uint32_t out = ctx.r4.u32;
  SBX_CUE_CALL(sub_825AA350, (*At<u32_be>(out) = game::runtime->State(cue), ctx.r3.u64 = 0))
  if (game::LoggingCues() && out != 0) {
    game::LogState(cue, *At<u32_be>(out));
  }
}

extern "C" REX_FUNC(sub_825AA038) {  // XACTCue::Destroy
  SBX_CUE_CALL(sub_825AA038, (game::DestroyCue(g, cue), ctx.r3.u64 = 0))
  if (game::LoggingCues()) {
    game::LogCall("destroy", cue, ctx.r3.s32);
    game::ForgetCue(cue);
  }
}

extern "C" REX_FUNC(sub_825AAF28) {  // XACTCue's properties (slot 15): r4 the record
  SBX_RUNTIME_OBJECT(sub_825AAF28, game::IsCue(ctx.r3.u32))
  game::WriteProperties(At<game::CuePropertiesRecord>(ctx.r4.u32),
                        game::runtime->Properties(ctx.r3.u32));
  ctx.r3.u64 = 0;
}
