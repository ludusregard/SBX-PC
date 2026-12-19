// The cars' voices on SBX's mixer (--native_audio_cars, off by default; read
// once, at start-up): XAudio's voice calls the car sounds make, answered for
// SBX's own voices (src/audio/voices/voice_mixer.h), and XAudio itself not
// started when nothing else needs it. docs/audio.md, "SBX's car voices".
//
// The cars' submix (made into [0x826B5924]) is SBX's, and so is every source
// voice that sends to it (the car sounds' AddVoice); any other voice (XACT's
// with --native_audio_runtime off, voice chat's with --native_voice off) is
// XAudio's, and every call on it runs XAudio's function. Each voice the game
// holds is a small guest block (its handle); the mixer keys the voice by it.
//
// XAudioInitialize doesn't start XAudio when the cues (--native_audio_runtime)
// and voice chat (--native_voice) are SBX's too: no XAudio voice can be made
// then, and SBX's own output client makes every frame.
//
// The cars' submix runs XAudio's reverb ported exactly
// (src/audio/voices/reverb.h): its math is the game's C runtime on the
// thread that mixes, and it reads the game's vector of ones each frame.

#include "game/car_voices.h"

#include "audio/native_audio.h"
#include "audio/voices/voice_mixer.h"
#include "base/log.h"
#include "base/settings.h"
#include "game/c_runtime.h"
#ifdef SBX_KERNEL_IMPORTS
#include "guest/kernel/threads.h"
#endif

#include <rex/system/thread_state.h>

#include <memory>
#include <mutex>
#include <vector>

SBX_SETTING_BOOL(native_audio_cars, false, "Overrides", "Audio",
                 "SBX's mixer plays the cars' voices (engine, tires, impacts) and their reverb in "
                 "place of XAudio; with the cues and voice chat native too, XAudio isn't started.",
                 sbx::kRestart);
SBX_SETTING_DECLARE(bool, native_audio_runtime);
SBX_SETTING_DECLARE(bool, native_voice);

namespace game {
namespace {

using guest::At;
using guest::Guest;
namespace voices = audio::voices;

constexpr uint32_t kBlockAttributes = 0x20840001;  // XMemAlloc's, as SBX's cue objects.
constexpr uint32_t kHandleBytes = 16;
constexpr int32_t kOutOfMemory = int32_t(0x8007000E);
// The reverb's vector of ones (writable data the final mix reads).
constexpr uint32_t kReverbOnes = 0x8263D280;

// The reverb's effect parameters (SetEffectParameters' index; 0, the
// effect's own settings, isn't used by the game).
constexpr uint32_t kReverbPresetParameter = 1;
constexpr uint32_t kReverbWetParameter = 2;

// The setting, read once.
bool On() {
  static const bool on = SBX_GET(native_audio_cars);
  return on;
}

std::mutex mixer_mutex;
std::shared_ptr<voices::Mixer> mixer;

voices::Mixer* Mixer() {
  std::lock_guard lock(mixer_mutex);
  return mixer.get();
}

voices::Mixer* MakeMixer() {
  std::lock_guard lock(mixer_mutex);
  if (!mixer) {
    mixer = std::make_shared<voices::Mixer>();
    voices::SetActiveMixer(mixer);
    SBX_LOG_INFO("car voices: SBX's mixer plays the cars");
  }
  return mixer.get();
}

bool IsSbxVoice(uint32_t voice) {
  voices::Mixer* m = Mixer();
  return voice != 0 && m != nullptr && m->Has(voice);
}

uint32_t AllocateHandle(Guest& g) {
  return g.Call(sub_82295118, kHandleBytes, kBlockAttributes);  // XMemAlloc
}
void FreeHandle(Guest& g, uint32_t handle) {
  g.Call(sub_822951B0, handle, kBlockAttributes);  // XMemFree
}

std::vector<voices::MatrixEntry> ReadMatrix(uint32_t address) {
  std::vector<voices::MatrixEntry> entries;
  const VoiceMatrix* matrix = At<VoiceMatrix>(address);
  if (matrix == nullptr) {
    return entries;
  }
  for (uint32_t i = 0; i < matrix->count; i++) {
    const VoiceMatrixEntry* entry =
        At<VoiceMatrixEntry>(matrix->entries + i * uint32_t(sizeof(VoiceMatrixEntry)));
    entries.push_back({entry->input, entry->output, float(entry->level)});
  }
  return entries;
}

std::vector<voices::Output> ReadOutputs(uint32_t address) {
  std::vector<voices::Output> outputs;
  const VoiceOutputList* list = At<VoiceOutputList>(address);
  if (list == nullptr) {
    return outputs;
  }
  for (uint32_t i = 0; i < list->count; i++) {
    const VoiceOutputEntry* entry =
        At<VoiceOutputEntry>(list->entries + i * uint32_t(sizeof(VoiceOutputEntry)));
    outputs.push_back({uint32_t(entry->voice), ReadMatrix(entry->matrix)});
  }
  return outputs;
}

// The C runtime's math for the reverb, on the calling thread's context (the
// game thread when the submix is made, the audio thread when a preset is
// taken; both are the SDK's threads). A thread without one gets a scratch
// context: the reverb's math reaches the runtime's error paths only for
// presets the game doesn't have.
PPCContext& MathContext() {
#ifdef SBX_KERNEL_IMPORTS
  // SBX's threads (ReXGlue's ThreadState isn't bound on them).
  if (auto* thread = guest::kernel::threads::Current()) {
    return guest::kernel::threads::ContextOf(*thread);
  }
#endif
  if (auto* state = rex::runtime::ThreadState::Get()) {
    return *state->context();
  }
  thread_local PPCContext scratch{};
  return scratch;
}

voices::ReverbHost MakeReverbHost() {
  voices::ReverbHost host;
  host.math.pow = [](double x, double y) {
    Guest g(MathContext(), guest::memory_base);
    return crt::Pow(g, x, y);
  };
  host.math.log10 = [](double x) {
    Guest g(MathContext(), guest::memory_base);
    return crt::Log10(g, x);
  };
  host.math.cos = [](double x) {
    Guest g(MathContext(), guest::memory_base);
    return crt::Cos(g, x);
  };
  host.ones = [] { return float(*At<f32_be>(kReverbOnes)); };
  return host;
}

// XAudioCreateSubmixVoice for the cars' submix: its format's channels in,
// the reverb as its effect.
int32_t CreateSubmix(Guest& g, const SubmixVoiceSetup* setup, u32_be* out) {
  const uint32_t handle = AllocateHandle(g);
  if (handle == 0) {
    return kOutOfMemory;
  }
  if (!MakeMixer()->CreateSubmix(handle, setup->channels, ReadOutputs(setup->outputs),
                                 MakeReverbHost())) {
    FreeHandle(g, handle);
    return voices::kInvalidArgument;
  }
  *out = handle;
  return voices::kOk;
}

// XAudioCreateSourceVoice for a voice sending to SBX's submix.
int32_t CreateSource(Guest& g, const SourceVoiceSetup* setup, u32_be* out) {
  voices::WaveFormat format;
  format.sample_bytes = setup->format.sample_kind == 1 ? 2 : 1;
  format.channels = setup->format.channels;
  format.rate = setup->format.sample_rate;
  const uint32_t handle = AllocateHandle(g);
  if (handle == 0) {
    return kOutOfMemory;
  }
  if (!Mixer()->CreateSource(handle, format, ReadOutputs(setup->outputs))) {
    SBX_LOG_ERROR("car voices: a source voice not made (sample kind {}, {} channels, {} Hz)",
                  uint32_t(setup->format.sample_kind), uint32_t(format.channels), format.rate);
    FreeHandle(g, handle);
    return voices::kInvalidArgument;
  }
  *out = handle;
  return voices::kOk;
}

bool SendsToSbx(const SourceVoiceSetup* setup) {
  for (const voices::Output& output : ReadOutputs(setup->outputs)) {
    if (output.voice != voices::kMaster && IsSbxVoice(output.voice)) {
      return true;
    }
  }
  return false;
}

int32_t Submit(uint32_t voice, const VoiceBuffer* buffer) {
  voices::Buffer spec;
  spec.data = At<uint8_t>(buffer->data);
  spec.bytes = buffer->bytes;
  spec.loop_count = buffer->loop_count;
  spec.loop_start = buffer->loop_start;
  spec.loop_length = buffer->loop_length;
  return Mixer()->Submit(voice, spec);
}

// SetOutputs: each listed output's levels, until one fails.
int32_t SetOutputs(uint32_t voice, const VoiceOutputLevelList* list) {
  int32_t result = voices::kOk;
  for (uint32_t i = 0; i < list->count && result >= 0; i++) {
    const VoiceOutputLevels* entry =
        At<VoiceOutputLevels>(list->entries + i * uint32_t(sizeof(VoiceOutputLevels)));
    const VoiceLevelList* levels = At<VoiceLevelList>(entry->levels);
    std::vector<voices::LevelChange> changes;
    for (uint32_t k = 0; k < levels->count; k++) {
      const VoiceLevelEntry* level =
          At<VoiceLevelEntry>(levels->entries + k * uint32_t(sizeof(VoiceLevelEntry)));
      changes.push_back({level->index, float(level->level)});
    }
    result = Mixer()->SetLevels(voice, entry->output, changes);
  }
  return result;
}

// SetEffectParameters on the submix's reverb (the effect's slot 4,
// sub_82449938): parameter 1 the preset (copied now, taken at the next
// frame), 2 the wet level (a float, 0 to 1). Parameter 0 (the effect's own
// settings) isn't sent by the game and isn't supported here.
int32_t SetReverbParameter(uint32_t submix, uint32_t effect, uint32_t parameter, uint32_t data) {
  if (effect != 0) {
    return voices::kInvalidArgument;  // The submix has one effect.
  }
  if (parameter == kReverbPresetParameter) {
    const ReverbPreset* preset = At<ReverbPreset>(At<ReverbParameterRecord>(data)->data);
    voices::ReverbPreset copy;
    copy.room = preset->room;
    copy.room_hf = preset->room_hf;
    copy.room_rolloff = preset->room_rolloff;
    copy.decay_time = preset->decay_time;
    copy.decay_hf_ratio = preset->decay_hf_ratio;
    copy.reflections = preset->reflections;
    copy.reflections_delay = preset->reflections_delay;
    copy.reverb = preset->reverb;
    copy.reverb_delay = preset->reverb_delay;
    copy.diffusion = preset->diffusion;
    copy.density = preset->density;
    copy.hf_reference = preset->hf_reference;
    return Mixer()->SetReverbPreset(submix, copy);
  }
  if (parameter == kReverbWetParameter) {
    return Mixer()->SetReverbWetLevel(submix, float(*At<f32_be>(data)));
  }
  return voices::kInvalidArgument;
}

// XAudio not started: the cues and voice chat are SBX's too.
bool XAudioUnneeded() {
  return On() && SBX_GET(native_audio_runtime) && SBX_GET(native_voice);
}

// A call on a voice SBX doesn't know while XAudio isn't started: logged once
// per function (a create that failed earlier leaves the game a 0 voice).
void NoteUnknownVoice(const char* name, uint32_t voice) {
  static std::mutex mutex;
  static std::vector<const char*> noted;
  std::lock_guard lock(mutex);
  for (const char* seen : noted) {
    if (seen == name) {
      return;
    }
  }
  noted.push_back(name);
  SBX_LOG_ERROR("car voices: {} on voice {:08X}, which SBX's mixer doesn't have (refused)", name,
                voice);
}

}  // namespace
}  // namespace game

using namespace game;
using guest::At;
using guest::Guest;

// The voice calls: r3 the voice. SBX's voices are answered here, any other
// runs XAudio's function. Any other voice is XAudio's, made only once XAudio
// is started (with the cues and voice chat SBX's too it isn't, and the car
// code's voices are all SBX's).
#define SBX_CAR_VOICE_FALLBACK(name, voice)                                          \
  if (!On() || !IsSbxVoice(voice)) {                                                 \
    /* XAudio isn't started then: no voice of its own exists, so a voice SBX */     \
    /* doesn't know (0 from a failed create) is refused, not handed to XAudio. */   \
    if (XAudioUnneeded()) {                                                          \
      NoteUnknownVoice(#name, voice);                                                \
      ctx.r3.s64 = voices::kInvalidArgument;                                         \
      return;                                                                        \
    }                                                                                \
    /* reach: unused with native_audio_cars, native_audio_runtime, native_voice      \
       (only from __imp__sub_82443668) */                                            \
    __imp__##name(ctx, base);                                                        \
    return;                                                                          \
  }

// XAudioInitialize: r3 its parameters. Not started when nothing needs it;
// SBX's output client makes the frames then.
extern "C" REX_FUNC(sub_82443668) {
  REX_FUNC_PROLOGUE();
  if (!XAudioUnneeded()) {
    // reach: unused with native_audio_cars, native_audio_runtime, native_voice
    __imp__sub_82443668(ctx, base);
    return;
  }
  MakeMixer();
  const bool started = native_audio::StartHostOutput();
  SBX_LOG_INFO("car voices: XAudio not started; SBX's output makes every frame{}",
               started ? "" : " (the output didn't open)");
  ctx.r3.u64 = 0;
}

// XAudioCreateSourceVoice: r3 the set-up, r4 the voice out.
extern "C" REX_FUNC(sub_82443670) {
  REX_FUNC_PROLOGUE();
  const SourceVoiceSetup* setup = At<SourceVoiceSetup>(ctx.r3.u32);
  if (!On() || setup == nullptr || !SendsToSbx(setup)) {
    // The car code's voices all send to the cars' submix (SBX's); any other
    // is made by XACT, voice chat or the movie library, on XAudio.
    // reach: unused with native_audio_cars, native_audio_runtime, native_voice (only from __imp__sub_82443668)
    __imp__sub_82443670(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.s64 = CreateSource(g, setup, At<u32_be>(ctx.r4.u32));
}

// XAudioCreateSubmixVoice: r3 the set-up, r4 the voice out; the cars'
// submix is SBX's.
extern "C" REX_FUNC(sub_824436D0) {
  REX_FUNC_PROLOGUE();
  if (!On() || ctx.r4.u32 != kCarSubmix) {
    // reach: unused with native_audio_cars, native_audio_runtime, native_voice (only from __imp__sub_82443668)
    __imp__sub_824436D0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.s64 = CreateSubmix(g, At<SubmixVoiceSetup>(ctx.r3.u32), At<u32_be>(ctx.r4.u32));
}

// SubmitSourceBuffer: r4 the buffer, r5 its flags.
extern "C" REX_FUNC(sub_82442FB8) {
  REX_FUNC_PROLOGUE();
  const uint32_t voice = ctx.r3.u32;
  SBX_CAR_VOICE_FALLBACK(sub_82442FB8, voice)
  ctx.r3.s64 = Submit(voice, At<VoiceBuffer>(ctx.r4.u32));
}

// Voice Start: r4 the flags (the car code passes 0: at once).
extern "C" REX_FUNC(sub_82443070) {
  REX_FUNC_PROLOGUE();
  const uint32_t voice = ctx.r3.u32;
  SBX_CAR_VOICE_FALLBACK(sub_82443070, voice)
  ctx.r3.s64 = Mixer()->Start(voice);
}

// Voice Stop: r4 the flags (bit 0: at once).
extern "C" REX_FUNC(sub_824430B8) {
  REX_FUNC_PROLOGUE();
  const uint32_t voice = ctx.r3.u32;
  SBX_CAR_VOICE_FALLBACK(sub_824430B8, voice)
  ctx.r3.s64 = Mixer()->Stop(voice, (ctx.r4.u32 & 1) != 0);
}

// Voice Release: the voice destroyed and its handle freed.
extern "C" REX_FUNC(sub_82442D80) {
  REX_FUNC_PROLOGUE();
  const uint32_t voice = ctx.r3.u32;
  SBX_CAR_VOICE_FALLBACK(sub_82442D80, voice)
  Guest g(ctx, base);
  Mixer()->Destroy(voice);
  FreeHandle(g, voice);
  ctx.r3.u64 = 0;
}

// Voice GetState: r4 the state byte out.
extern "C" REX_FUNC(sub_82442F08) {
  REX_FUNC_PROLOGUE();
  const uint32_t voice = ctx.r3.u32;
  SBX_CAR_VOICE_FALLBACK(sub_82442F08, voice)
  *At<uint8_t>(ctx.r4.u32) = Mixer()->State(voice);
  ctx.r3.u64 = 0;
}

// Source voice SetVolume: f1 the volume.
extern "C" REX_FUNC(sub_824431D0) {
  REX_FUNC_PROLOGUE();
  const uint32_t voice = ctx.r3.u32;
  SBX_CAR_VOICE_FALLBACK(sub_824431D0, voice)
  ctx.r3.s64 = Mixer()->SetVolume(voice, float(ctx.f1.f64));
}

// Source voice SetFrequencyRatio: f1 the pitch in octaves.
extern "C" REX_FUNC(sub_82443248) {
  REX_FUNC_PROLOGUE();
  const uint32_t voice = ctx.r3.u32;
  SBX_CAR_VOICE_FALLBACK(sub_82443248, voice)
  ctx.r3.s64 = Mixer()->SetPitch(voice, ctx.f1.f64);
}

// Voice SetOutputs: r4 the outputs' new levels.
extern "C" REX_FUNC(sub_82442EB0) {
  REX_FUNC_PROLOGUE();
  const uint32_t voice = ctx.r3.u32;
  SBX_CAR_VOICE_FALLBACK(sub_82442EB0, voice)
  ctx.r3.s64 = SetOutputs(voice, At<VoiceOutputLevelList>(ctx.r4.u32));
}

// Voice SetEffectParameters: r4 the effect's index, r5 the parameter, r7
// its data (r6, 3 from the car code, is read by no path the car code takes).
extern "C" REX_FUNC(sub_82442DE8) {
  REX_FUNC_PROLOGUE();
  const uint32_t voice = ctx.r3.u32;
  SBX_CAR_VOICE_FALLBACK(sub_82442DE8, voice)
  ctx.r3.s64 = SetReverbParameter(voice, ctx.r4.u32 & 0xFF, ctx.r5.u32 & 0xFF, ctx.r7.u32);
}
