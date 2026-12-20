// The cars' sounds: the seven car audio objects, their
// set-up and teardown, the XWB views their waves come from, the voices of
// each sound part (add, pitch, volume, pause, resume, stop), the engine's
// layers, the tire squeal and the impacts; the audio system's start and
// shutdown, and each car's update (CarSound::Update, sub_8210FFA0, which
// online/car_audio_log.cpp wraps) with its 3D step and its parts' steps.
// XAudio's voice calls stay below as calls.
// docs/audio.md, "Car sounds".
//
// Voices are made from records built on the original's stack frames (the
// words the game leaves unwritten keep what the stack held), so the natives
// on the way to AddVoice keep their original frames. Float arguments that
// come in registers stay doubles, as the game's single-precision steps take
// them.

#include "game/car_sounds.h"
#include "game/c_runtime.h"

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/c_runtime.h"
#include "game/car_voices.h"
#include "game/memory.h"
#include "game/model.h"
#include "game/network.h"
#include "game/part_catalog.h"
#include "game/race_camera.h"
#include "game/race_setup.h"
#include "game/scene_models.h"
#include "game/table_refs.h"
#include "game/vector_unit.h"
#include "game/vehicle.h"
#include "game/vehicle_accessors.h"
#include "game/xapi.h"
#include "hooks/custom_music.h"
#include "game/positional_audio.h"

#include <bit>
#include <climits>
#include <cmath>


// No multiply and add may be fused unless written so.
#if defined(__clang__)
#pragma clang fp contract(off)
#endif

namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::StackFrame;


// Writable globals.
constexpr uint32_t kSubmixEffect = 0x826065C0;  // The submix's effect preset.
constexpr uint32_t kAzimuths = 0x826B5918;
constexpr uint32_t kAudioManager = 0x826B5960;
constexpr uint32_t kFixedWaveBuffer = 0x826B5968;  // Bank slot 2's buffers.
constexpr uint32_t kFixedSoundBuffer = 0x826B596C;
constexpr uint32_t kCarListener = 0x826B5970;  // The cars' X3DAudio instance.
constexpr uint32_t kMusicLevel = 0x82606B74;
constexpr uint32_t kSavedMusicLevel = 0x82606BBC;
constexpr uint32_t kEffectsLevel = 0x82606BC0;
constexpr uint32_t kEffectsOption = 0x82606BC4;
constexpr uint32_t kMusicFading = 0x826B5964;  // Byte.
constexpr uint32_t kMusicFlag = 0x826B5965;    // Byte.
constexpr uint32_t kSoundWordsA = 0x826B5944;  // 7 words each, cleared at start.
constexpr uint32_t kSoundWordsB = 0x826B5928;

// Read-only data.
constexpr uint32_t kSystemBankName = 0x82008098;  // "SB_SYSTEM_SE"
constexpr uint32_t kSubmixChain = 0x82007FA8;

// The game's constants by their bits.
float F(uint32_t bits) { return std::bit_cast<float>(bits); }
const float kSpeedOfSound = F(0x43AA251F);   // 340.29
const float kRangeScale = F(0x3A23D70A);     // 1 / 1600
const float kPitchScale = F(0x39000000);     // 1 / 8192
const float kPowScale = F(0xB983126F);       // -1 / 4000
const float kOnScale = F(0x3903126F);        // 1 / 8000
const float kFadeScale = F(0x3D088889);      // 1 / 30
const float kImpactScale = F(0x39AEC33E);    // 1 / 3000
const float kLoudnessScale = F(0x39690453);  // 1 / 4500
const float kScrapeScale = F(0x3C088889);    // 1 / 120

// XAudio's voice calls.
constexpr uint8_t kPlaying = 0x1;
constexpr uint8_t kFinished = 0x4;

void VoiceState(Guest& g, uint32_t voice, uint32_t state) { XAudioVoiceGetState(g, voice, At<uint8_t>(state)); }
void VoiceStart(Guest& g, uint32_t voice) { XAudioVoiceStart(g, voice); }
void VoiceStop(Guest& g, uint32_t voice) { XAudioVoiceStop(g, voice, 0u); }
void VoiceDestroy(Guest& g, uint32_t voice) { XAudioVoiceRelease(g, voice); }
void VoiceSetOutputs(Guest& g, uint32_t voice, uint32_t outputs) {
  XAudioVoiceSetOutputs(g, voice, At<VoiceOutputLevelList>(outputs));
}
void VoiceSetVolume(Guest& g, uint32_t voice, double volume) {
  XAudioVoiceSetVolume(g, voice, float(volume));
}
void VoiceSetPitch(Guest& g, uint32_t voice, float octaves) {
  XAudioVoiceSetPitch(g, voice, double(octaves));
}

// Single-precision steps on double inputs, and the fused ones, rounded as the
// game rounds them.
float Mul(double a, double b) { return float(a * b); }
float MulAdd(double a, double b, double c) { return float(std::fma(a, b, c)); }
float NegMulSub(double a, double b, double c) { return float(-std::fma(a, b, -c)); }

// The low word of a 64-bit truncation toward zero, held at the type's ends; 0 for a NaN.
uint32_t TruncateLowWord(double value) {
  if (std::isnan(value) || value <= -9223372036854775808.0) {
    return 0;
  }
  if (value >= 9223372036854775808.0) {
    return 0xFFFFFFFF;
  }
  return uint32_t(int64_t(value));
}

// --- The wave bank views ---

WaveBankData* BankData(WaveBankView* view) { return At<WaveBankData>(view->bank_data); }
WaveBankEntry* EntryOf(WaveBankView* view, uint32_t index) {
  return At<WaveBankEntry>(view->entries + index * uint32_t(sizeof(WaveBankEntry)));
}

// WaveBankView::Format: 1 for a wave out of range or not PCM.
uint32_t WaveFormatOf(WaveBankView* view, uint32_t index, WaveFormat* out) {
  if (index >= BankData(view)->entry_count) {
    return 1;
  }
  const bool compact = (BankData(view)->flags & WaveBankData::kCompact) != 0;
  const uint32_t format =
      compact ? uint32_t(BankData(view)->compact_format) : uint32_t(EntryOf(view, index)->format);
  if ((format & 3) != 0) {
    return 1;
  }
  out->sample_kind = (format >> 31) != 0 ? 1 : 2;
  out->sample_rate = (format >> 5) & 0x3FFFF;
  out->channels = uint8_t((format >> 2) & 7);
  return 0;
}

uint32_t WaveLength(WaveBankView* view, uint32_t index, u32_be* out) {
  if (index >= BankData(view)->entry_count) {
    return 1;
  }
  *out = EntryOf(view, index)->length;
  return 0;
}

uint32_t WaveData(WaveBankView* view, uint32_t index, u32_be* out) {
  if (index >= BankData(view)->entry_count) {
    return 1;
  }
  *out = EntryOf(view, index)->offset + view->wave_data;
  return 0;
}

uint32_t WaveEntry(Guest& g, WaveBankView* view, uint32_t index, uint32_t out) {
  game::xapi::CopyMemory(g, out, view->entries + index * uint32_t(sizeof(WaveBankEntry)),
         uint32_t(sizeof(WaveBankEntry)));  // XMemCpy
  return 0;
}

uint32_t InitWaveBankView(WaveBankView* view, uint32_t file) {
  view->file = file;
  view->bank_data = 0;
  view->entries = 0;
  view->wave_data = 0;
  view->unknown_4 = 0;
  view->unknown_8 = file;
  const WaveBankFile* header = At<WaveBankFile>(file);
  view->bank_data = header->segments[WaveBankFile::kBankData].offset + file;
  view->entries = header->segments[WaveBankFile::kEntries].offset + file;
  view->wave_data = header->segments[WaveBankFile::kWaveData].offset + file;
  return 0;
}

// --- A channel's voices ---

// A voice slot by index, by guest address (an index out of range reads
// where the original's does).
u32_be& VoiceAt(SoundChannel* channel, int32_t index) {
  return *At<u32_be>(AddressOf(channel->voices) + uint32_t(index) * 4);
}

void Memset(Guest& g, uint32_t address, uint32_t value, uint32_t bytes) {
  game::crt::FillMemory(address, value, bytes);
}

// SoundChannel::AddVoice: a source voice for the wave (looped over its loop
// region when `loop`), sent to the master and the cars' submix, its buffer
// submitted. The voice's records are built on the 512-byte frame at the
// original's offsets; the voice's index, or -1 when all four are taken.
int32_t AddVoice(Guest& g, SoundChannel* channel, WaveBankView* view, uint32_t wave, bool loop) {
  StackFrame frame(g.ctx, 512);
  auto byte = [&](uint32_t offset) -> uint8_t& { return *At<uint8_t>(frame.Local(offset)); };
  auto word = [&](uint32_t offset) -> u32_be& { return *At<u32_be>(frame.Local(offset)); };
  auto real = [&](uint32_t offset) -> f32_be& { return *At<f32_be>(frame.Local(offset)); };

  // The output matrix: the wave to each of the six channels, at 0.0.
  for (uint32_t i = 0; i < 6; i++) {
    real(100 + 8 * i) = 0.0f;
  }
  byte(121) = 3;
  byte(96) = 0;
  byte(97) = 0;
  byte(104) = 0;
  byte(105) = 1;
  byte(129) = 4;
  byte(112) = 0;
  byte(113) = 2;
  byte(120) = 0;
  byte(128) = 0;
  byte(137) = 5;
  byte(136) = 0;
  byte(80) = 6;
  // The outputs: the master (0) and the cars' submix, each with the matrix.
  byte(144) = 2;
  word(160) = 0;
  word(84) = frame.Local(96);
  word(148) = frame.Local(160);
  word(164) = frame.Local(80);
  word(168) = *At<u32_be>(kCarSubmix);
  word(172) = frame.Local(80);

  int32_t index = 0;
  while (channel->voices[index] != 0) {
    index++;
    if (index >= SoundChannel::kVoices) {
      return -1;
    }
  }
  // The voice's set-up: the format (always wave 0's), its outputs.
  for (uint32_t offset = 320; offset < 412; offset += 4) {
    word(offset) = 0;
  }
  WaveFormatOf(view, 0, At<WaveFormat>(frame.Local(320)));
  byte(377) = 2;
  byte(378) = 6;
  byte(379) = 1;
  u32_be* voice = &channel->voices[index];
  *voice = 0;
  word(392) = frame.Local(144);
  game::XAudioCreateSourceVoice(g, At<SourceVoiceSetup>(frame.Local(320)), voice);  // XAudioCreateSourceVoice

  // The buffer: the wave's data and length, its loop region when looped.
  word(224) = 0;
  Memset(g, frame.Local(228), 0, 84);
  WaveLength(view, wave, &word(88));
  WaveData(view, wave, &word(224));
  word(176) = 0;
  Memset(g, frame.Local(180), 0, 36);
  word(228) = word(88);
  WaveEntry(g, view, wave, frame.Local(176));
  if (loop) {
    word(236) = word(192);
    word(240) = word(196);
    word(232) = 0xFFFFFFFF;
  }
  XAudioSubmitSourceBuffer(g, uint32_t(*voice), At<VoiceBuffer>(frame.Local(224)));  // SubmitSourceBuffer
  channel->voice_count = channel->voice_count + 1;
  return index;
}

// The pitch floor: -12 octaves for a part that may drop that far, else -1.
float PitchFloor(bool deep) { return deep ? -12.0f : -1.0f; }

// SoundChannel::SetPitchScaled: `pitch` (8191 the recorded pitch) over the
// range (1600 an octave), at least the floor (scaled by the range unless
// deep), plus `offset`, in octaves. 0 is the floor itself.
void SetPitchScaled(Guest& g, SoundChannel* channel, int32_t index, double pitch, double offset,
                    bool deep, int32_t range) {
  float octaves;
  if (pitch == 0.0) {
    octaves = PitchFloor(deep);
  } else {
    const float above = float(pitch - 8191.0);
    const float scale = float(double(range)) * kRangeScale;
    octaves = above * scale * kPitchScale;
    const float floor = deep ? -12.0f : scale * -1.0f;
    if (octaves < floor) {
      octaves = floor;
    }
  }
  const float with_offset = float(double(octaves) + offset);
  VoiceSetPitch(g, VoiceAt(channel, index), with_offset - 1.0f);
}

// SoundChannel::SetPitch: as SetPitchScaled over one octave.
void SetPitch(Guest& g, SoundChannel* channel, int32_t index, double pitch, bool deep) {
  float octaves;
  if (pitch == 0.0) {
    octaves = PitchFloor(deep);
  } else {
    octaves = float(pitch - 8191.0) * kPitchScale;
    const float floor = PitchFloor(deep);
    if (octaves < floor) {
      octaves = floor;
    }
  }
  VoiceSetPitch(g, VoiceAt(channel, index), octaves);
}

// SoundChannel::IsPlaying: the voice's state on the original's frame.
bool VoicePlaying(Guest& g, SoundChannel* channel, int32_t index) {
  StackFrame frame(g.ctx, 112);
  if (index == -1) {
    return false;
  }
  const uint32_t voice = VoiceAt(channel, index);
  if (voice == 0) {
    return false;
  }
  VoiceState(g, voice, frame.Local(80));
  return (*At<uint8_t>(frame.Local(80)) & kPlaying) != 0;
}

// SoundChannel::Pause: playing voices stopped and marked to resume.
void PauseChannel(Guest& g, SoundChannel* channel) {
  StackFrame frame(g.ctx, 112);
  for (int i = 0; i < SoundChannel::kVoices; i++) {
    channel->paused[i] = 0;
    const uint32_t voice = channel->voices[i];
    if (voice == 0) {
      continue;
    }
    VoiceState(g, voice, frame.Local(80));
    if ((*At<uint8_t>(frame.Local(80)) & kPlaying) != 0) {
      channel->paused[i] = 1;
      VoiceStop(g, channel->voices[i]);
    }
  }
}

void ResumeChannel(Guest& g, SoundChannel* channel) {
  for (int i = 0; i < SoundChannel::kVoices; i++) {
    if (channel->voices[i] != 0 && int32_t(channel->paused[i]) != 0) {
      VoiceStart(g, channel->voices[i]);
    }
  }
}

// SoundChannel::Clear: every voice stopped and destroyed.
void ClearChannel(Guest& g, SoundChannel* channel) {
  for (int i = 0; i < SoundChannel::kVoices; i++) {
    if (channel->voices[i] != 0) {
      VoiceStop(g, channel->voices[i]);
      VoiceDestroy(g, channel->voices[i]);
      channel->voices[i] = 0;
    }
  }
  channel->voice_count = 0;
}

// SoundChannel::UpdateVoices: finished voices destroyed, playing ones sent to
// `outputs` (a record passed by value, kept in the caller's parameter area as
// the original keeps it).
void UpdateVoices(Guest& g, SoundChannel* channel, uint64_t outputs) {
  StackFrame frame(g.ctx, 112);
  *At<guest::be<uint64_t>>(frame.Local(136)) = outputs;
  for (int i = 0; i < SoundChannel::kVoices; i++) {
    const uint32_t voice = channel->voices[i];
    if (voice == 0) {
      continue;
    }
    VoiceState(g, voice, frame.Local(80));
    const uint8_t state = *At<uint8_t>(frame.Local(80));
    if ((state & kFinished) != 0) {
      VoiceStop(g, channel->voices[i]);
      VoiceDestroy(g, channel->voices[i]);
      channel->voices[i] = 0;
    } else if ((state & kPlaying) != 0) {
      VoiceSetOutputs(g, channel->voices[i], frame.Local(136));
    }
  }
}

// CarSound::PlayOnce: a voice of the wave started at the volume and pitch;
// its index, or -1.
int32_t PlayOnce(Guest& g, SoundChannel* channel, uint32_t view, uint32_t wave, double volume,
                 double pitch, bool loop) {
  StackFrame frame(g.ctx, 128);
  const int32_t index = AddVoice(g, channel, At<WaveBankView>(view), wave, loop);
  if (index != -1) {
    VoiceStart(g, VoiceAt(channel, index));
    VoiceSetVolume(g, VoiceAt(channel, index), volume);
    SetPitch(g, channel, index, pitch, false);
  }
  return index;
}

// --- The engine ---

void ConstructChannel(SoundChannel* channel) {
  channel->vtable = SoundChannel::kVtable;
  channel->voice_count = 0;
  for (int i = 0; i < SoundChannel::kVoices; i++) {
    channel->voices[i] = 0;
    channel->paused[i] = 0;
  }
}

void ConstructEngineSound(EngineSound* sound) {
  for (EngineLayer& layer : sound->layers) {
    layer.vtable = EngineLayer::kVtable;
    ConstructChannel(&layer.channel);
  }
}

// EngineLayer::Start: the layer cleared and the bank's four waves added,
// looped.
void StartEngineLayer(Guest& g, EngineLayer* layer, uint32_t view) {
  StackFrame frame(g.ctx, 112);
  layer->curves = 0;
  for (u32_be& word : layer->unknown_8) {
    word = 0;
  }
  Memset(g, AddressOf(layer->volumes), 0, 24);
  for (uint32_t wave = 0; wave < 4; wave++) {
    AddVoice(g, &layer->channel, At<WaveBankView>(view), wave, true);
  }
}

// EngineSound::Start: the _on layer from the first bank, the _off layer from
// the second.
void StartEngineSound(Guest& g, EngineSound* sound, const u32_be* views) {
  StackFrame frame(g.ctx, 112);
  StartEngineLayer(g, &sound->layers[1], views[0]);
  StartEngineLayer(g, &sound->layers[0], views[1]);
  sound->throttle = 0.0f;
  sound->demo_rpm = 800.0f;
}

// A curve's value at x: interpolated between the points around it, the
// first point's below them, the last point's past them (x = -1 ends them).
float CurveValue(const f32_be* points, double x) {
  const f32_be* point = points;
  const f32_be* before = points;
  while (float(point[0]) > -1.0f) {
    if (!(x > double(float(point[0])))) {
      if (point == before) {
        return point[1];
      }
      const float span = float(point[0]) - float(before[0]);
      const float into = float(x - double(float(before[0])));
      const float rise = float(point[1]) - float(before[1]);
      return MulAdd(into / span, rise, float(before[1]));
    }
    before = point;
    point += 2;
  }
  return point[-1];
}

// EngineLayer::Update: each layer's voice at its curves' volume and pitch for
// x (rpm scaled to 8000), started once its volume is above 0; sent to
// `outputs` (a record passed by value).
void UpdateEngineLayer(Guest& g, EngineLayer* layer, double x, double gain, double offset,
                       double car_gain, uint64_t outputs) {
  StackFrame frame(g.ctx, 272);
  const uint32_t curves = layer->curves;
  if (curves == 0) {
    return;
  }
  if (x > 8000.0) {
    x = 8000.0;
  }
  f32_be* volume_out = layer->volumes;
  int32_t index = 0;
  EngineCurveBlock* block = At<EngineCurveBlock>(curves);
  for (EngineCurveLayer* curve = block->layers; curve->tag > -1;
       curve++, index++) {
    const float volume = CurveValue(curve->volume, x);
    *volume_out++ = volume;
    const float pitch = CurveValue(curve->pitch, x);
    VoiceState(g, VoiceAt(&layer->channel, index), frame.Local(80));
    if (volume > 0.0f && (*At<uint8_t>(frame.Local(80)) & kPlaying) == 0) {
      VoiceStart(g, VoiceAt(&layer->channel, index));
    }
    const float set_volume = float(double(uint32_t(block->volume)));
    const float scaled = Mul(Mul(set_volume * 0.0078125f * volume, gain), car_gain);
    VoiceSetVolume(g, VoiceAt(&layer->channel, index), scaled * 0.4f);
    SetPitchScaled(g, &layer->channel, index, pitch, offset, false, curve->pitch_range);
    *At<guest::be<uint64_t>>(frame.Local(96)) = outputs;
    VoiceSetOutputs(g, VoiceAt(&layer->channel, index), frame.Local(96));
  }
}

// EngineLayer::UpdatePitched: the _on layer, its gain by x and throttle
// (x over 12000 is held near 8000 by a square curve).
void UpdateEngineOnLayer(Guest& g, EngineSound* sound, double x, double throttle, double offset,
                         double car_gain, uint64_t outputs) {
  StackFrame frame(g.ctx, 144);
  double level;
  if (x > 12000.0) {
    const double clamped = x > 8000.0 ? 8000.0 : x;
    g.ctx.f1.f64 = float(float(clamped - 12000.0) * kPowScale);
    g.ctx.f2.f64 = 2.0;
    g.ctx.f1.f64 = crt::Pow(g, g.ctx.f1.f64, g.ctx.f2.f64);  // pow
    float held = NegMulSub(float(g.ctx.f1.f64), 4400.0, 12000.0);
    if (held > 8000.0f) {
      held = 8000.0f;
    }
    level = held;
  } else {
    level = x;
  }
  const float scale = Mul(level, kOnScale);
  const float throttle_gain = MulAdd(throttle, 0.7f, 0.3f);
  UpdateEngineLayer(g, &sound->layers[1], x, scale * throttle_gain, offset, car_gain, outputs);
}

// --- The tires ---

// TireSound::Amount: the volume from the slip (to 1.0 at 32, 0.75 of it
// with no input), the pitch eased a third of the way to its target.
void TireAmount(TireSound* tires, double input) {
  float volume;
  if (tires->slip < 64.0f) {
    volume = tires->slip * 0.03125f;
    tires->volume = volume;
    if (volume > 1.0f) {
      volume = 1.0f;
    }
  } else {
    volume = 1.0f;
  }
  tires->volume = volume;
  if (input == 0.0) {
    tires->volume = tires->volume * 0.75f;
  }
  int32_t target;
  const uint16_t ticks = tires->pitch_ticks;
  if (ticks < 7) {
    target = int16_t(8192 - int16_t(ticks) * 14);
  } else {
    const int16_t scaled = int16_t(base::TruncateToInt32(Mul(input, 8191.0)));
    const bool keep = input > 0.0 ? input > 0.5 : !(input < 0.0);
    target = keep ? scaled : int16_t(-scaled);
  }
  if (target < -1170) {
    target = -1170;
  } else if (target > 1170) {
    target = 1170;
  }
  const int32_t pitch = int16_t(tires->pitch);
  tires->pitch = int16_t((target - pitch) / 3 + pitch);
}

// TireSound::Start: its two looped voices of wave 1.
void StartTires(Guest& g, TireSound* tires, uint8_t slot, uint32_t view) {
  StackFrame frame(g.ctx, 128);
  tires->slot = slot;
  tires->volume = 0.0f;
  tires->slip = 0.0f;
  tires->view = view;
  tires->pitch_ticks = 0;
  tires->pitch = 0;
  AddVoice(g, &tires->channel, At<WaveBankView>(view), 1, true);
  AddVoice(g, &tires->channel, At<WaveBankView>(view), 1, true);
  for (int i = 0; i < 2; i++) {
    tires->layers[i].voice = i;
    tires->layers[i].was_on = 0;
    tires->layers[i].on_ticks = 0;
    tires->layers[i].off_ticks = 0;
    tires->layers[i].fade_ticks = 0;
  }
}

// TireLayer::Update: on, the voice plays at the volume and pitch; off, it
// fades out over some ticks (more the longer it was on) and stops.
void UpdateTireLayer(Guest& g, TireSound* tires, TireLayerState* layer, uint32_t on, double scale,
                     uint64_t outputs) {
  StackFrame frame(g.ctx, 160);
  if (on != 0) {
    if (!VoicePlaying(g, &tires->channel, layer->voice)) {
      VoiceStart(g, VoiceAt(&tires->channel, layer->voice));
    }
    VoiceSetVolume(g, VoiceAt(&tires->channel, layer->voice),
                   Mul(tires->volume, scale) * 0.5f);
    SetPitch(g, &tires->channel, layer->voice, float(int16_t(tires->pitch)) + 4096.0f, false);
    *At<guest::be<uint64_t>>(frame.Local(80)) = outputs;
    VoiceSetOutputs(g, VoiceAt(&tires->channel, layer->voice), frame.Local(80));
    layer->off_ticks = 0;
    layer->on_ticks = uint8_t(layer->on_ticks + 1);
  } else if (VoicePlaying(g, &tires->channel, layer->voice)) {
    if (layer->was_on != 0) {
      const float fade = float(double(int32_t(layer->on_ticks) * 10)) * kFadeScale;
      layer->fade_ticks = uint8_t(TruncateLowWord(fade));
      float ticks;
      if (layer->fade_ticks >= 10) {
        ticks = float(double(int32_t(layer->fade_ticks)));
        if (ticks > 25.0f) {
          ticks = 25.0f;
        }
      } else {
        ticks = 10.0f;
      }
      layer->fade_ticks = uint8_t(TruncateLowWord(ticks));
    }
    int32_t target = int32_t(layer->off_ticks) << 7;
    if (target > 16383) {
      target = 16383;
    }
    const int32_t pitch = int16_t(tires->pitch);
    const int16_t eased = int16_t((int16_t(target) - pitch) / 2 + uint16_t(tires->pitch));
    if (layer->off_ticks < layer->fade_ticks) {
      VoiceSetVolume(g, VoiceAt(&tires->channel, layer->voice), tires->volume * 0.5f);
      SetPitch(g, &tires->channel, layer->voice, float(eased) + 4096.0f, false);
      *At<guest::be<uint64_t>>(frame.Local(80)) = outputs;
      VoiceSetOutputs(g, VoiceAt(&tires->channel, layer->voice), frame.Local(80));
    } else {
      VoiceStop(g, VoiceAt(&tires->channel, layer->voice));
      layer->on_ticks = 0;
      layer->off_ticks = 0;
    }
    layer->off_ticks = uint8_t(layer->off_ticks + 1);
  }
  layer->was_on = on;
}

// --- The impacts ---

constexpr double kImpactPitch = 8192.0;

uint32_t ContactFlags(Vehicle* car) { return car->contact_flags; }

// The car's contact strength against a mask (Contact::Strength); false
// without a contact.
bool ContactStrength(Guest& g, Vehicle* car, uint32_t mask, double* strength) {
  const uint32_t object = car->dynamics.collision_object.address;
  if (object == 0) {
    return false;
  }
  const uint32_t contact = AddressOf(CollisionObjectFirstContact(At<CollisionObject>(object), mask));
  if (contact == 0) {
    return false;
  }
  *strength = game::GetContactStrength(g, At<game::Contact>(contact));
  return true;
}

// The impact level: 0 to 2 by strength / 3000.
int32_t ImpactLevel(double strength) {
  float scaled = Mul(strength, kImpactScale);
  if (scaled > 2.0f) {
    scaled = 2.0f;
  }
  return int32_t(TruncateLowWord(scaled));
}

float Capped(float value) { return value > 1.0f ? 1.0f : value; }

// The wait after an impact: 8 ticks a level.
int32_t ImpactWait(int32_t level) {
  const float ticks = float(double(uint32_t(level + 1))) * 8.0f;
  return int32_t(TruncateLowWord(ticks));
}

// ImpactSound::Hit (the car touched another object): an impact wave (9 +
// the level) once it's hard enough: above 100 with none sounding, above 500
// while one is.
void UpdateImpacts(Guest& g, ImpactSound* impacts, Vehicle* car) {
  StackFrame frame(g.ctx, 144);
  if ((ContactFlags(car) & Vehicle::kTouchedObject) == 0) {
    return;
  }
  double strength = 0.0;
  int32_t level = 0;
  uint32_t wave = 0;
  if (ContactStrength(g, car, 0x00FFFFFF, &strength)) {
    level = ImpactLevel(strength);
    wave = uint32_t(level + 9);
  }
  const float loudness = Capped(Mul(strength, kLoudnessScale));
  const float volume = MulAdd(loudness, 96.0f, 32.0f) * 0.0078125f;
  const bool first = strength > 100.0 && impacts->since_impact == -1;
  const bool harder = !first && strength > 500.0 && impacts->since_impact >= 0;
  if (first || harder) {
    PlayOnce(g, &impacts->part.channel, impacts->part.view, wave, volume * 0.5f, kImpactPitch,
             false);
    impacts->wait_ticks = ImpactWait(level);
    impacts->strength = base::TruncateToInt32(strength);
    impacts->since_impact = 0;
  } else if (strength > 100.0) {
    impacts->since_impact = 0;
  }
}

// ImpactSound::Scrape (the car touched the track and nothing else): a looped
// scrape (wave 12) while the contact's strength x speed is between 10 and
// 500, an impact above it; the scrape stops a few updates after it ends.
void UpdateScrape(Guest& g, ImpactSound* impacts, Vehicle* car) {
  StackFrame frame(g.ctx, 192);
  const uint32_t flags = ContactFlags(car);
  if ((flags & Vehicle::kTouchedObject) != 0 || (flags & Vehicle::kTouchedTrack) == 0) {
    if (VoicePlaying(g, &impacts->part.channel, impacts->scrape_voice)) {
      impacts->scrape_ticks = impacts->scrape_ticks + 1;
      if (impacts->scrape_ticks > 2) {
        VoiceStop(g, VoiceAt(&impacts->part.channel, impacts->scrape_voice));
        impacts->scrape_voice = -1;
      }
    }
    return;
  }
  float strength = 0.0f;
  double contact;
  if (ContactStrength(g, car, 0xFF000000, &contact)) {
    strength = Mul(double(game::VehicleSpeedKmh(g, car)), contact) * kScrapeScale;  // The car's speed (probably)
  }
  const float loudness = strength * kLoudnessScale;
  float volume = MulAdd(Capped(loudness), 96.0f, 32.0f) * 0.0078125f;
  if (strength > 10.0f && strength < 500.0f) {
    if (VoicePlaying(g, &impacts->part.channel, impacts->scrape_voice)) {
      volume = MulAdd(Capped(loudness) * 2.0f, 96.0f, 32.0f) * 0.00390625f;
      VoiceSetVolume(g, VoiceAt(&impacts->part.channel, impacts->scrape_voice), volume * 0.5f);
    } else {
      impacts->scrape_voice = PlayOnce(g, &impacts->part.channel, impacts->part.view, 12,
                                       volume * 0.5f, kImpactPitch, true);
    }
    impacts->wait_ticks = 4;
    impacts->scrape_ticks = 0;
  }
  if (strength > 500.0f) {
    const int32_t level = ImpactLevel(strength);
    PlayOnce(g, &impacts->part.channel, impacts->part.view, uint32_t(level + 9), volume * 0.5f,
             kImpactPitch, false);
    impacts->wait_ticks = ImpactWait(level);
  }
}

// ImpactSound::Land (wave 11 when the car lands).
void UpdateLanding(Guest& g, ImpactSound* impacts, Vehicle* car) {
  StackFrame frame(g.ctx, 96);
  if ((ContactFlags(car) & Vehicle::kLanded) == 0) {
    return;
  }
  PlayOnce(g, &impacts->part.channel, impacts->part.view, 11, 0.5f, kImpactPitch, false);
  impacts->wait_ticks = 32;
}

// --- The car audio object ---

void ConstructCarSound(CarSound* sound) {
  ConstructEngineSound(&sound->engine);
  for (SoundChannel* channel :
       {&sound->impacts.part.channel, &sound->tires.channel, &sound->blow_off.part.channel,
        &sound->road_noise.channel, &sound->event.channel, &sound->nitrous.part.channel,
        &sound->whine.part.channel, &sound->off_road.part.channel, &sound->horn.part.channel,
        &sound->pass_by.part.channel}) {
    ConstructChannel(channel);
  }
}

// Every channel of the car's, in the order stop and release go through them.
template <typename Fn>
void EachChannelForStop(CarSound* sound, Fn fn) {
  for (SoundChannel* channel :
       {&sound->engine.layers[0].channel, &sound->engine.layers[1].channel,
        &sound->impacts.part.channel, &sound->tires.channel, &sound->blow_off.part.channel,
        &sound->event.channel, &sound->road_noise.channel, &sound->nitrous.part.channel,
        &sound->whine.part.channel, &sound->off_road.part.channel, &sound->horn.part.channel,
        &sound->pass_by.part.channel}) {
    fn(channel);
  }
}

// The order pause and resume go through them.
template <typename Fn>
void EachChannelForPause(CarSound* sound, Fn fn) {
  for (SoundChannel* channel :
       {&sound->engine.layers[0].channel, &sound->engine.layers[1].channel,
        &sound->whine.part.channel, &sound->impacts.part.channel, &sound->tires.channel,
        &sound->blow_off.part.channel, &sound->event.channel, &sound->road_noise.channel,
        &sound->nitrous.part.channel, &sound->off_road.part.channel, &sound->horn.part.channel,
        &sound->pass_by.part.channel}) {
    fn(channel);
  }
}

void ReleaseCarSound(Guest& g, CarSound* sound) {
  EachChannelForStop(sound, [&](SoundChannel* channel) { ClearChannel(g, channel); });
  memory::OperatorDeleteArray(g, sound->result.matrix);  // operator delete[]
  sound->playing = 0;
}

void StopCarSound(Guest& g, CarSound* sound) {
  EachChannelForStop(sound, [&](SoundChannel* channel) { ClearChannel(g, channel); });
  sound->playing = 0;
}

// CarSound::SetUp: the listener (facing +z, 10 m behind) and the car as
// the emitter, its cone and volume curve, the result's matrix (one channel to
// six).
void SetUpCarSound(Guest& g, CarSound* sound) {
  StackFrame frame(g.ctx, 144);
  PositionalListener& listener = sound->listener;
  PositionalEmitter& emitter = sound->emitter;
  emitter.cone = AddressOf(&sound->cone);
  listener.front = {0.0f, 0.0f, 1.0f};
  listener.top = {0.0f, 1.0f, 0.0f};
  listener.position = {0.0f, 0.0f, -10.0f};
  listener.velocity = {0.0f, 0.0f, 0.0f};
  emitter.position = {0.0f, 0.0f, 0.0f};
  emitter.velocity = {0.0f, 0.0f, 0.0f};
  emitter.front = {0.0f, 0.0f, 1.0f};
  emitter.top = {0.0f, 1.0f, 0.0f};
  PositionalCone& cone = sound->cone;
  cone.inner_angle = 0.0f;
  cone.outer_angle = 0.0f;
  cone.inner_volume = 0.0f;
  cone.outer_volume = 1.0f;
  cone.inner_lpf = 0.0f;
  cone.outer_lpf = 1.0f;
  cone.inner_reverb = 0.0f;
  cone.outer_reverb = 1.0f;
  static constexpr float kVolumeCurve[12] = {0.0f, 1.0f, 0.2f, 1.0f, 0.4f, 0.35f,
                                             0.6f, 0.2f, 0.8f, 0.1f, 1.0f, 0.0f};
  for (int i = 0; i < 12; i++) {
    sound->volume_curve_points[i] = kVolumeCurve[i];
  }
  sound->volume_curve_count = 6;
  emitter.channel_count = 1;
  emitter.lfe_curve = 0;
  emitter.lpf_direct_curve = 0;
  emitter.lpf_reverb_curve = 0;
  emitter.reverb_curve = 0;
  emitter.azimuths = kAzimuths;
  sound->result.source_channels = 1;
  sound->result.destination_channels = 6;
  emitter.channel_radius = 0.0f;
  sound->volume_curve_points_address = AddressOf(sound->volume_curve_points);
  emitter.curve_distance_scaler = 70.0f;
  emitter.volume_curve = AddressOf(&sound->volume_curve_points_address);
  emitter.doppler_scaler = 1.0f;
  sound->result.matrix = memory::OperatorNewArray(g, 24u);  // operator new[]
  sound->emitter_position = Vector{0.0f, 0.0f, 0.0f, 0.0f};
  sound->listener_position = Vector{0.0f, 0.0f, -10.0f, 0.0f};
}

// CarSounds::SetBanks: the record's tier's curve block, its _on half for the
// _on layer and its _off half (820 bytes on) for the _off layer.
void SetEngineBanks(CarSound* sound, uint32_t record, uint32_t tier) {
  const uint32_t tiers = tables::kEngineSoundRecords[record].tiers;
  const uint32_t block = *At<u32_be>(tiers + tier * 4);
  EngineLayer& on = sound->engine.layers[1];
  on.curves = block;
  on.unknown_8[1] = *At<u32_be>(block);
  on.unknown_8[0] = block;
  on.unknown_8[2] = *At<u32_be>(block);
  EngineLayer& off = sound->engine.layers[0];
  const uint32_t off_block = block + 820;
  off.curves = off_block;
  off.unknown_8[1] = *At<u32_be>(off_block);
  off.unknown_8[0] = off_block;
  off.unknown_8[2] = *At<u32_be>(off_block);
  sound->playing = 1;
}

// CarSound::Start: the engine from its two banks, the tires, every part's
// bank (car_se) and slot, road noise's looped voice.
void StartCarSound(Guest& g, CarSound* sound, const u32_be* engine_views, uint32_t view) {
  StackFrame frame(g.ctx, 128);
  StartEngineSound(g, &sound->engine, engine_views);
  StartTires(g, &sound->tires, sound->slot, view);
  ImpactSound& impacts = sound->impacts;
  impacts.part.view = view;
  impacts.part.slot = sound->slot;
  impacts.wait_ticks = 0;
  impacts.scrape_ticks = 0;
  impacts.scrape_voice = -1;
  impacts.strength = 0;
  impacts.since_impact = -1;
  sound->blow_off.part.view = view;
  sound->blow_off.ticks = 0;
  sound->blow_off.voice = -1;
  sound->blow_off.part.slot = sound->slot;
  sound->event.view = view;
  sound->event.slot = sound->slot;
  sound->road_noise.view = view;
  sound->road_noise.slot = sound->slot;
  AddVoice(g, &sound->road_noise.channel, At<WaveBankView>(view), 2, true);
  sound->nitrous.part.view = view;
  sound->nitrous.playing = 0;
  sound->nitrous.voice = -1;
  sound->nitrous.release = -1.0f;
  sound->nitrous.part.slot = sound->slot;
  sound->nitrous.swell = -1.0f;
  sound->whine.boost = 0.0f;
  sound->whine.part.view = view;
  sound->whine.volume = 0.0f;
  sound->whine.voice = -1;
  sound->whine.pitch = 0;
  sound->whine.wait = 0;
  sound->whine.part.slot = sound->slot;
  sound->whine.ticks = 0;
  sound->off_road.part.view = view;
  sound->off_road.played = 0;
  sound->off_road.unknown_52 = -1;
  sound->off_road.part.slot = sound->slot;
  sound->horn.part.view = view;
  sound->horn.voices[0] = -1;
  sound->horn.voices[1] = -1;
  sound->horn.on[0] = 0;
  sound->horn.part.slot = sound->slot;
  sound->horn.on[1] = 0;
  sound->pass_by.part.view = view;
  sound->pass_by.unknown_48 = -1;
  sound->pass_by.unknown_52 = 0;
  sound->pass_by.part.slot = sound->slot;
  sound->last_doppler = 0.0f;
}

// The channels' and layers' vtables back to their bases' (CarSound's inline
// destructor).
void DestroyCarSound(CarSound* sound) {
  for (SoundChannel* channel :
       {&sound->pass_by.part.channel, &sound->horn.part.channel, &sound->off_road.part.channel,
        &sound->whine.part.channel, &sound->nitrous.part.channel, &sound->event.channel,
        &sound->road_noise.channel, &sound->blow_off.part.channel, &sound->tires.channel,
        &sound->impacts.part.channel}) {
    channel->vtable = SoundChannel::kVtable;
  }
  sound->engine.layers[1].vtable = EngineLayer::kVtable;
  sound->engine.layers[1].channel.vtable = SoundChannel::kVtable;
  sound->engine.layers[0].vtable = EngineLayer::kVtable;
  sound->engine.layers[0].channel.vtable = SoundChannel::kVtable;
}

// CarSounds::Destroy: the deleting destructor (flags 2: an array, from the
// last; 1: freed). Returns what's freed.
uint32_t DeleteCarSounds(Guest& g, uint32_t first, uint32_t flags) {
  if ((flags & 2) != 0) {
    const uint32_t block = first - 16;
    const int32_t count = int32_t(*At<u32_be>(block));
    for (int32_t i = count - 1; i >= 0; i--) {
      DestroyCarSound(At<CarSound>(first + uint32_t(i) * CarSound::kBytes));
    }
    if ((flags & 1) != 0) {
      memory::OperatorDeleteArray(g, block);  // operator delete[]
    }
    return block;
  }
  DestroyCarSound(At<CarSound>(first));
  if ((flags & 1) != 0) {
    memory::OperatorDelete(g, first);  // operator delete
  }
  return first;
}

uint32_t CarSoundsFirst() { return *At<u32_be>(kCarSounds); }
uint32_t CarSoundAt(uint32_t first, int slot) {
  return first != 0 ? first + uint32_t(slot) * CarSound::kBytes : 0;
}

// CarSounds::Init: the seven car audio objects (new[], cleared, made again
// and set up), the cars' submix (six channels, 48 kHz) and its effect.
void InitCarSounds(Guest& g) {
  StackFrame frame(g.ctx, 368);
  auto byte = [&](uint32_t offset) -> uint8_t& { return *At<uint8_t>(frame.Local(offset)); };
  auto word = [&](uint32_t offset) -> u32_be& { return *At<u32_be>(frame.Local(offset)); };
  auto real = [&](uint32_t offset) -> f32_be& { return *At<f32_be>(frame.Local(offset)); };

  const uint32_t block = memory::OperatorNewArray(g, 8864u);  // operator new[]
  uint32_t first = 0;
  if (block != 0) {
    *At<u32_be>(block) = kCarSoundSlots;
    first = block + 16;
    for (int i = 0; i < kCarSoundSlots; i++) {
      ConstructCarSound(At<CarSound>(first + uint32_t(i) * CarSound::kBytes));
    }
  }
  *At<u32_be>(kCarSounds) = first;
  Memset(g, first, 0, kCarSoundSlots * CarSound::kBytes);
  for (int i = 0; i < kCarSoundSlots; i++) {
    const uint32_t address = CarSoundAt(CarSoundsFirst(), i);
    CarSound* sound = guest::At<CarSound>(address);
    if (address != 0) {
      ConstructCarSound(sound);
    }
    sound->gain = 1.0f;
    sound->slot = uint8_t(i);
    sound->car = 0;
    sound->submix_effect = 0;
    sound->playing = 0;
    SetUpCarSound(g, sound);
  }
  *At<u32_be>(kCarSoundCount) = 0;

  // Six entries straight through at 1.0 (built, but no list points to
  // them), and the submix's output: the master, through the matrix at +208.
  for (uint32_t i = 0; i < 6; i++) {
    real(164 + 8 * i) = 1.0f;
    byte(160 + 8 * i) = 0;
    byte(161 + 8 * i) = uint8_t(i);
  }
  byte(144) = 1;
  word(148) = frame.Local(256);
  word(256) = 0;
  word(260) = frame.Local(208);
  Memset(g, frame.Local(225), 0, 27);
  // The output matrix (the one +208 points to): each of the effect's six
  // channels to itself, the center at 0.0, the rest at 0.2.
  for (uint32_t i = 0; i < 6; i++) {
    byte(96 + 8 * i) = uint8_t(i);
    byte(97 + 8 * i) = uint8_t(i);
    real(100 + 8 * i) = i == 2 ? 0.0f : 0.2f;
  }
  byte(208) = 6;
  word(236) = kSubmixChain;
  byte(233) = 6;
  byte(224) = 0;
  word(212) = frame.Local(96);
  byte(225) = 1;
  word(228) = 48000;
  word(240) = frame.Local(144);
  game::XAudioCreateSubmixVoice(g, At<SubmixVoiceSetup>(frame.Local(224)), At<u32_be>(kCarSubmix));  // XAudioCreateSubmixVoice

  word(84) = 0;
  word(80) = kSubmixEffect;
  word(84) = 48;
  XAudioVoiceSetEffectParameters(g, uint32_t(*At<u32_be>(kCarSubmix)), 0u, 1u, frame.Local(80));
}

// CarSounds::Release: every car's voices freed, the objects deleted, the
// submix destroyed.
void ReleaseCarSounds(Guest& g) {
  for (int i = 0; i < kCarSoundSlots; i++) {
    ReleaseCarSound(g, At<CarSound>(CarSoundAt(CarSoundsFirst(), i)));
  }
  if (CarSoundsFirst() != 0) {
    DeleteCarSounds(g, CarSoundsFirst(), 3);
  }
  VoiceDestroy(g, *At<u32_be>(kCarSubmix));
}

void StopAllCarSounds(Guest& g) {
  for (int i = 0; i < kCarSoundSlots; i++) {
    StopCarSound(g, At<CarSound>(CarSoundAt(CarSoundsFirst(), i)));
  }
}

// AudioSystem::Init: the levels at 1.0, the manager kept, bank slot 2's
// fixed buffers, the system effects bank into slot 0, the cars' X3DAudio
// (5.1, the speed of sound).
void InitAudioSystem(Guest& g, uint32_t manager) {
  StackFrame frame(g.ctx, 112);
  *At<f32_be>(kMusicLevel) = 1.0f;
  *At<u32_be>(kAudioManager) = manager;
  *At<f32_be>(kSavedMusicLevel) = 1.0f;
  *At<uint8_t>(kMusicFading) = 0;
  *At<f32_be>(kEffectsLevel) = 1.0f;
  *At<f32_be>(kEffectsOption) = 1.0f;
  *At<uint8_t>(kMusicFlag) = 0;
  for (uint32_t i = 0; i < 7; i++) {
    *guest::Element<u32_be>(kSoundWordsA, i) = 0;
  }
  for (uint32_t i = 0; i < 7; i++) {
    *guest::Element<u32_be>(kSoundWordsB, i) = 0;
  }
  // Memory::AllocPhysicalEx.
  *At<u32_be>(kFixedSoundBuffer) = memory::AllocatePhysicalBlock(g, 512u, 0u, -1, 0u, 4u);
  *At<u32_be>(kFixedWaveBuffer) = memory::AllocatePhysicalBlock(g, 0x300000u, 0u, -1, 2048u, 4u);
  *At<uint8_t>(frame.Local(80)) = 0;
  *At<u32_be>(frame.Local(84)) = 0;
  // Bgm::Load into slot 0 (wrapped by custom music).
  custom_music::LoadBgm(g, frame.Local(84), kSystemBankName, frame.Local(80), 0x82110280);
  PositionalInit(At<PositionalAudio>(kCarListener), 63u,
                 double(kSpeedOfSound));  // X3DAudioInitialize: speakers 0x3F
}

// AudioSystem::Shutdown: slot 0 released, the fixed buffers freed later.
void ShutdownAudioSystem(Guest& g) {
  StackFrame frame(g.ctx, 112);
  constexpr uint32_t kReleaseSlot = 5;
  const uint32_t manager = *At<u32_be>(kAudioManager);
  *At<u32_be>(frame.Local(80)) = 0;
  g.CallVirtual(At<void>(manager), kReleaseSlot, frame.Local(80));
  const uint32_t wave_buffer = *At<u32_be>(kFixedWaveBuffer);
  *At<u32_be>(kAudioManager) = 0;
  game::FreeLater(g, wave_buffer);  // Memory::FreeLater
  game::FreeLater(g, uint32_t(*At<u32_be>(kFixedSoundBuffer)));
}

}  // namespace

uint32_t WaveBankViewInit(WaveBankView* view, uint32_t file) { return InitWaveBankView(view, file); }

void CarSoundSetBanks(CarSound* sound, uint32_t record, uint32_t tier) {
  SetEngineBanks(sound, record, tier);
}

void CarSoundStart(Guest& g, CarSound* sound, const u32_be* engine_views, uint32_t view) {
  StartCarSound(g, sound, engine_views, view);
}

void CarSoundStop(Guest& g, CarSound* sound) { StopCarSound(g, sound); }

void CarSoundPauseAll(Guest& g, CarSound* sound) {
  guest::StackFrame frame(g.ctx, 112);
  EachChannelForPause(sound, [&](SoundChannel* channel) { PauseChannel(g, channel); });
}

void CarSoundResumeAll(Guest& g, CarSound* sound) {
  guest::StackFrame frame(g.ctx, 112);
  EachChannelForPause(sound, [&](SoundChannel* channel) { ResumeChannel(g, channel); });
}

void CarSoundsInit(Guest& g) { InitCarSounds(g); }
void CarSoundsRelease(Guest& g) { ReleaseCarSounds(g); }
void CarSoundsStopAll(Guest& g) { StopAllCarSounds(g); }
void AudioSystemInit(Guest& g, uint32_t manager) { InitAudioSystem(g, manager); }
void AudioSystemShutdown(Guest& g) { ShutdownAudioSystem(g); }

}  // namespace game

using namespace game;
using guest::AddressOf;
using guest::At;
using guest::Guest;

#define SBX_CAR_SOUNDS_FALLBACK(name)   \
  GUEST_FUNC_PROLOGUE();                \
  Guest g(ctx, base);

// --- The wave bank views: r3 the view, r4 a wave, r5 the answer's address.
// Each returns 0, or 1 for a wave out of range. ---

extern "C" GUEST_FUNC(sub_8210C988) {  // WaveBankView::Format
  SBX_CAR_SOUNDS_FALLBACK(sub_8210C988)
  ctx.r3.u64 = WaveFormatOf(At<WaveBankView>(ctx.r3.u32), ctx.r4.u32, At<WaveFormat>(ctx.r5.u32));
}

extern "C" GUEST_FUNC(sub_8210CA58) {  // WaveBankView::Length
  SBX_CAR_SOUNDS_FALLBACK(sub_8210CA58)
  ctx.r3.u64 = WaveLength(At<WaveBankView>(ctx.r3.u32), ctx.r4.u32, At<u32_be>(ctx.r5.u32));
}

extern "C" GUEST_FUNC(sub_8210CA90) {  // WaveBankView::Data
  SBX_CAR_SOUNDS_FALLBACK(sub_8210CA90)
  ctx.r3.u64 = WaveData(At<WaveBankView>(ctx.r3.u32), ctx.r4.u32, At<u32_be>(ctx.r5.u32));
}

extern "C" GUEST_FUNC(sub_8210CAD0) {  // WaveBankView::Entry (40 bytes)
  SBX_CAR_SOUNDS_FALLBACK(sub_8210CAD0)
  ctx.r3.u64 = WaveEntry(g, At<WaveBankView>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// WaveBankView::Init: r4 the bank file.
extern "C" GUEST_FUNC(sub_8210CB10) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210CB10)
  ctx.r3.u64 = game::WaveBankViewInit(At<WaveBankView>(ctx.r3.u32), ctx.r4.u32);
}

// TireSound::Amount: r3 the tires, f1 the input.
extern "C" GUEST_FUNC(sub_8210CB60) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210CB60)
  TireAmount(At<TireSound>(ctx.r3.u32), ctx.f1.f64);
}

extern "C" GUEST_FUNC(sub_8210CC80) {  // CarSound::SetUp
  SBX_CAR_SOUNDS_FALLBACK(sub_8210CC80)
  SetUpCarSound(g, At<CarSound>(ctx.r3.u32));
}

// CarSounds::SetBanks: r4 the sound record, r5 the tier.
extern "C" GUEST_FUNC(sub_8210CEE8) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210CEE8)
  game::CarSoundSetBanks(At<CarSound>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// EngineSound::EngineSound: returns r3.
extern "C" GUEST_FUNC(sub_8210CF40) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210CF40)
  ConstructEngineSound(At<EngineSound>(ctx.r3.u32));
}

// CarSound::CarSound: returns r3.
extern "C" GUEST_FUNC(sub_8210CFB8) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210CFB8)
  ConstructCarSound(At<CarSound>(ctx.r3.u32));
}

// EngineLayer's deleting destructor: r4 the flags. Returns the layer.
extern "C" GUEST_FUNC(sub_8210D188) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210D188)
  EngineLayer* layer = At<EngineLayer>(ctx.r3.u32);
  layer->vtable = EngineLayer::kVtable;
  layer->channel.vtable = SoundChannel::kVtable;
  if ((ctx.r4.u32 & 1) != 0) {
    memory::OperatorDelete(g, layer);  // operator delete
  }
  ctx.r3.u64 = AddressOf(layer);
}

// SoundChannel::AddVoice: r4 the view, r5 the wave, r6 looped.
extern "C" GUEST_FUNC(sub_8210D1D8) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210D1D8)
  ctx.r3.s64 = AddVoice(g, At<SoundChannel>(ctx.r3.u32), At<WaveBankView>(ctx.r4.u32),
                        ctx.r5.u32, ctx.r6.u32 != 0);
}

// SoundChannel::SetPitchScaled: r4 the voice, f1 the pitch, f3 the offset,
// r7 deep, r9 the range.
extern "C" GUEST_FUNC(sub_8210D3D0) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210D3D0)
  SetPitchScaled(g, At<SoundChannel>(ctx.r3.u32), ctx.r4.s32, ctx.f1.f64, ctx.f3.f64,
                 ctx.r7.s32 != 0, ctx.r9.s32);
}

// SoundChannel::SetPitch: r4 the voice, f1 the pitch, r7 deep.
extern "C" GUEST_FUNC(sub_8210D4A8) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210D4A8)
  SetPitch(g, At<SoundChannel>(ctx.r3.u32), ctx.r4.s32, ctx.f1.f64, ctx.r7.s32 != 0);
}

// SoundChannel::IsPlaying: r4 the voice.
extern "C" GUEST_FUNC(sub_8210D528) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210D528)
  ctx.r3.u64 = VoicePlaying(g, At<SoundChannel>(ctx.r3.u32), ctx.r4.s32) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_8210D590) {  // SoundChannel::Pause
  SBX_CAR_SOUNDS_FALLBACK(sub_8210D590)
  PauseChannel(g, At<SoundChannel>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8210D610) {  // SoundChannel::Resume
  SBX_CAR_SOUNDS_FALLBACK(sub_8210D610)
  ResumeChannel(g, At<SoundChannel>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8210D670) {  // SoundChannel::Clear
  SBX_CAR_SOUNDS_FALLBACK(sub_8210D670)
  ClearChannel(g, At<SoundChannel>(ctx.r3.u32));
}

// SoundChannel::UpdateVoices: r4 the outputs (passed by value).
extern "C" GUEST_FUNC(sub_8210D6C8) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210D6C8)
  UpdateVoices(g, At<SoundChannel>(ctx.r3.u32), ctx.r4.u64);
}

// EngineLayer::Start: r5 the bank's view.
extern "C" GUEST_FUNC(sub_8210D760) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210D760)
  StartEngineLayer(g, At<EngineLayer>(ctx.r3.u32), ctx.r5.u32);
}

// EngineLayer::Update: f1 x, f2 the gain, f4 the pitch offset, f5 the car's
// gain, r7 the outputs (passed by value). Returns 0.
extern "C" GUEST_FUNC(sub_8210D7C8) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210D7C8)
  UpdateEngineLayer(g, At<EngineLayer>(ctx.r3.u32), ctx.f1.f64, ctx.f2.f64, ctx.f4.f64,
                    ctx.f5.f64, ctx.r7.u64);
  ctx.r3.u64 = 0;
}

// EngineSound::Start: r5 the two banks' views.
extern "C" GUEST_FUNC(sub_8210DA10) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210DA10)
  StartEngineSound(g, At<EngineSound>(ctx.r3.u32), At<u32_be>(ctx.r5.u32));
}

// EngineLayer::UpdatePitched: r3 the engine, f1 x, f2 the throttle, f3 the
// pitch offset, f4 the car's gain, r6 the outputs (passed by value).
extern "C" GUEST_FUNC(sub_8210DA68) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210DA68)
  UpdateEngineOnLayer(g, At<EngineSound>(ctx.r3.u32), ctx.f1.f64, ctx.f2.f64, ctx.f3.f64,
                      ctx.f4.f64, ctx.r6.u64);
  ctx.r3.u64 = 0;  // EngineLayer::Update's.
}

// TireSound::Start: r4 the slot, r5 the view.
extern "C" GUEST_FUNC(sub_8210DB50) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210DB50)
  StartTires(g, At<TireSound>(ctx.r3.u32), uint8_t(ctx.r4.u32), ctx.r5.u32);
}

// TireLayer::Update: r4 the layer, r5 on, f1 the volume scale, r7 the
// outputs (passed by value).
extern "C" GUEST_FUNC(sub_8210DBE8) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210DBE8)
  UpdateTireLayer(g, At<TireSound>(ctx.r3.u32), At<TireLayerState>(ctx.r4.u32), ctx.r5.u32,
                  ctx.f1.f64, ctx.r7.u64);
}

// CarSounds::Destroy: r4 the flags.
extern "C" GUEST_FUNC(sub_8210E000) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210E000)
  ctx.r3.u64 = DeleteCarSounds(g, ctx.r3.u32, ctx.r4.u32);
}

// CarSound::Start: r4 the engine banks' views, r5 car_se's view.
extern "C" GUEST_FUNC(sub_8210E120) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210E120)
  game::CarSoundStart(g, At<CarSound>(ctx.r3.u32), At<u32_be>(ctx.r4.u32), ctx.r5.u32);
}

extern "C" GUEST_FUNC(sub_8210E260) {  // CarSound::Release
  SBX_CAR_SOUNDS_FALLBACK(sub_8210E260)
  ReleaseCarSound(g, At<CarSound>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8210E308) {  // CarSound::Stop
  SBX_CAR_SOUNDS_FALLBACK(sub_8210E308)
  game::CarSoundStop(g, At<CarSound>(ctx.r3.u32));
}

// CarSound::PauseAll and ResumeAll
extern "C" GUEST_FUNC(sub_8210E3A8) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210E3A8)
  game::CarSoundPauseAll(g, At<CarSound>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8210E440) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210E440)
  game::CarSoundResumeAll(g, At<CarSound>(ctx.r3.u32));
}

// CarSound::PlayOnce: r3 the channel, r4 the view, r5 the wave, f1 the
// volume, f2 the pitch, r8 looped. The voice's index, or -1.
extern "C" GUEST_FUNC(sub_8210E8D0) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210E8D0)
  ctx.r3.s64 = PlayOnce(g, At<SoundChannel>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.f1.f64,
                        ctx.f2.f64, ctx.r8.u32 != 0);
}

// The impact part's updates: r3 the part, r4 the car's vehicle.
extern "C" GUEST_FUNC(sub_8210EC68) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210EC68)
  UpdateImpacts(g, At<ImpactSound>(ctx.r3.u32), At<Vehicle>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8210EE28) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210EE28)
  UpdateScrape(g, At<ImpactSound>(ctx.r3.u32), At<Vehicle>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8210F080) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210F080)
  UpdateLanding(g, At<ImpactSound>(ctx.r3.u32), At<Vehicle>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8210FC00) {  // CarSounds::Init
  SBX_CAR_SOUNDS_FALLBACK(sub_8210FC00)
  game::CarSoundsInit(g);
}

extern "C" GUEST_FUNC(sub_8210FE48) {  // CarSounds::Release
  SBX_CAR_SOUNDS_FALLBACK(sub_8210FE48)
  game::CarSoundsRelease(g);
}

extern "C" GUEST_FUNC(sub_8210FEC0) {  // CarSounds::StopAll
  SBX_CAR_SOUNDS_FALLBACK(sub_8210FEC0)
  game::CarSoundsStopAll(g);
}

// AudioSystem::Init: r3 the AudioManager.
extern "C" GUEST_FUNC(sub_82110180) {
  SBX_CAR_SOUNDS_FALLBACK(sub_82110180)
  game::AudioSystemInit(g, ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_821102B0) {  // AudioSystem::Shutdown
  SBX_CAR_SOUNDS_FALLBACK(sub_821102B0)
  game::AudioSystemShutdown(g);
}

// --- SoundChannel::FollowSpeed (from CarSound::Update) ---

namespace {

// SoundChannel::FollowSpeed (sub_8210DEB8, CarSound::Update's +792 channel):
// voice 0 follows the car's speed. Its loudness is the speed (km/h) squared
// over 40,000, at most 1; at 0 the voice stops (or doesn't start). Otherwise
// it's started if it isn't playing, its pitch set to 8192 plus 1365 steps a
// unit of half the loudness, its volume to a quarter of the loudness, and
// its outputs to `outputs` (handed over on the original's frame).
void ChannelFollowSpeed(Guest& g, SoundChannel* channel, const game::Vehicle* vehicle,
                        uint64_t outputs) {
  const float kSpeedScale = F(0x37D1B717);  // 1 / 40000
  constexpr float kMaxLoudness = 1.0f;      // 0x82007F60
  constexpr float kHalf = 0.5f;             // 0x82007F84
  constexpr float kPitchSteps = 1365.0f;    // 0x82007FD8
  constexpr float kPitchCenter = 8192.0f;   // 0x82007FD4
  StackFrame frame(g.ctx, 144);
  g.ctx.fpscr.disableFlushMode();
  const float speed = game::VehicleSpeedKmh(vehicle);
  float loudness = (speed * speed) * kSpeedScale;
  if (loudness > kMaxLoudness) {
    loudness = kMaxLoudness;
  }
  const float level = loudness * kHalf;
  const int32_t steps = base::TruncateToInt32(double(level * kPitchSteps));
  bool playing = false;
  if (channel->voices[0] != 0) {
    VoiceState(g, channel->voices[0], frame.Local(80));
    playing = (*At<uint8_t>(frame.Local(80)) & kPlaying) != 0;
  }
  if (playing) {
    if (level == 0.0f) {
      VoiceStop(g, channel->voices[0]);
      return;
    }
  } else {
    if (level == 0.0f) {
      return;
    }
    VoiceStart(g, channel->voices[0]);
  }
  const float pitch = float(double(steps)) + kPitchCenter;
  SetPitch(g, channel, 0, double(pitch), false);
  VoiceSetVolume(g, channel->voices[0], double(level * kHalf));
  *At<guest::be<uint64_t>>(frame.Local(88)) = outputs;
  VoiceSetOutputs(g, channel->voices[0], frame.Local(88));
}

}  // namespace

// SoundChannel::FollowSpeed: r3 the channel, r4 the vehicle, r5 the outputs
// (both words).
extern "C" GUEST_FUNC(sub_8210DEB8) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210DEB8)
  ChannelFollowSpeed(g, At<SoundChannel>(ctx.r3.u32), At<game::Vehicle>(ctx.r4.u32), ctx.r5.u64);
}

// --- CarSound::Update and its steps ---

namespace {

using game::CarSound;
using game::Vehicle;
using game::VehicleDynamics;

constexpr uint32_t kTunnelReverb = 0x82606680;  // The submix's second preset.
constexpr uint32_t kPlayerCar = 0x01;           // Vehicle owner_flags bits: this console's car,
constexpr uint32_t kNetworkCar = 0x80;          // and the other console's.
constexpr uint32_t kInTunnel = 0x2;             // RoutePosition flags (probably a tunnel).
constexpr uint32_t kCockpitCamera = 1;
constexpr uint32_t kOnlineRace = 8;             // RaceData::race_mode.
constexpr uint32_t kHornHeld = 0x20000;         // A CarInput flag.
constexpr float kNone = -1.0f;
constexpr double kPlayPitch = 8192.0;           // The recorded pitch.

bool IsPlayerCar(const Vehicle* car) { return (car->owner_flags & (kPlayerCar | kNetworkCar)) != 0; }

// The voices' outputs as the 3D step left them (a record passed by value).
uint64_t Outputs(CarSound* sound) {
  return *At<guest::be<uint64_t>>(AddressOf(&sound->outputs));
}

Vehicle* SoundCar(CarSound* sound) { return At<Vehicle>(sound->car); }

uint32_t CameraMode() {
  const game::Viewports* viewports = At<game::Viewports>(*At<u32_be>(game::kViewports));
  return viewports->players[0]->mode;
}

// CarSound::Update3D (sub_8210E4D8): the listener at the camera (in split
// screen, pass 1's when the viewports are split), the car as the emitter
// (at the camera too in the cockpit view of the player's car), their
// velocities from the moves since the last update, the positional result,
// and from it every voice's output levels by the effects level: the six
// speakers by the matrix (0.4 each in the cockpit view of the player's car)
// and the submix by the reverb level. In the cockpit view of another car
// close by, a fall in its Doppler factor marks a pass-by.
void UpdateCarSound3D(Guest& g, CarSound* sound, bool player) {
  StackFrame frame(g.ctx, 256);
  const float kCockpitLevel = F(0x3ECCCCCD);   // 0.4
  constexpr float kVelocityScale = 10.0f;
  constexpr float kTicksPerSecond = 3.0f;      // With the 10 above: 30 a second.
  constexpr float kPassByRange = 20.0f;        // Squared distance.
  const float kPassByDrop = F(0x3C8B4396);     // 0.017
  constexpr uint32_t kCalculated = game::PositionalFlags::kMatrix | game::PositionalFlags::kLpfDirect |
                                   game::PositionalFlags::kLpfReverb |
                                   game::PositionalFlags::kReverb | game::PositionalFlags::kDoppler;

  const game::RaceData* race = At<game::RaceData>(*At<u32_be>(game::kRaceDataPointer));
  const game::Viewports* viewports = At<game::Viewports>(*At<u32_be>(game::kViewports));
  const game::CameraPass* pass = At<game::CameraPass>(game::kCameraPasses);
  if (race->play_mode == game::RaceData::kPlaySplitScreen && viewports->split_screen != 0) {
    pass = guest::Element<game::CameraPass>(game::kCameraPasses, 1);
  }
  const uint32_t mode = viewports->players[0]->mode;
  const float effects = *At<f32_be>(kEffectsLevel);
  const vu::Vec old_emitter = vu::Load(sound->emitter_position);
  const vu::Vec old_listener = vu::Load(sound->listener_position);
  const bool cockpit_player = mode == kCockpitCamera && player;

  float x, y, z;
  if (cockpit_player) {
    x = pass->eye.x;
    y = pass->eye.y;
    z = pass->eye.z;
  } else {
    const game::Vector& position = SoundCar(sound)->dynamics.body->position;
    x = position.x;
    y = position.y;
    z = position.z;
  }
  sound->emitter_position.x = x;
  sound->emitter_position.y = y;
  sound->emitter_position.z = z;
  sound->listener_position.x = pass->eye.x;
  sound->listener_position.y = pass->eye.y;
  sound->listener_position.z = pass->eye.z;
  game::PositionalListener& listener = sound->listener;
  game::PositionalEmitter& emitter = sound->emitter;
  listener.front.x = pass->forward.x;
  listener.front.y = 0.0f;
  listener.front.z = pass->forward.z;
  listener.position.x = sound->listener_position.x;
  listener.position.y = sound->listener_position.y;
  listener.position.z = sound->listener_position.z;
  emitter.position.x = x;
  emitter.position.y = y;
  emitter.position.z = z;

  vu::VectorFloats(g);
  const vu::Vec listener_move = vu::Subtract(vu::Load(sound->listener_position), old_listener);
  const vu::Vec emitter_move = vu::Subtract(vu::Load(sound->emitter_position), old_emitter);
  game::Vector listener_step, emitter_step;
  vu::Store(listener_step, vu::Multiply(listener_move, vu::Splat(kVelocityScale)));
  vu::Store(emitter_step, vu::Multiply(emitter_move, vu::Splat(kVelocityScale)));
  vu::ScalarFloats(g);
  listener.velocity.x = listener_step.x * kTicksPerSecond;
  listener.velocity.y = listener_step.y * kTicksPerSecond;
  listener.velocity.z = listener_step.z * kTicksPerSecond;
  emitter.velocity.x = emitter_step.x * kTicksPerSecond;
  emitter.velocity.y = emitter_step.y * kTicksPerSecond;
  emitter.velocity.z = emitter_step.z * kTicksPerSecond;

  // X3DAudioCalculate (positional_audio.cpp).
  X3DAudioCalculate(g, At<PositionalAudio>(kCarListener), &listener, &emitter, kCalculated,
                    &sound->result);

  const float cockpit_level = effects * kCockpitLevel;
  for (uint8_t i = 0; i < 6; i++) {
    sound->speaker_levels[i].index = i;
    sound->speaker_levels[i].level =
        cockpit_player ? cockpit_level : *guest::Element<f32_be>(sound->result.matrix, i) * effects;
  }
  sound->speaker_level_list.entries = AddressOf(sound->speaker_levels);
  sound->speaker_level_list.count = 6;
  sound->output_levels[0].levels = AddressOf(&sound->speaker_level_list);
  sound->output_levels[0].output = 0;
  for (uint8_t i = 0; i < 6; i++) {
    sound->submix_levels[i].index = i;
    sound->submix_levels[i].level = sound->result.reverb_level * effects;
  }
  sound->outputs.entries = AddressOf(sound->output_levels);
  sound->submix_level_list.count = 6;
  sound->submix_level_list.entries = AddressOf(sound->submix_levels);
  sound->output_levels[1].output = 1;
  sound->outputs.count = 2;
  sound->pass_by_due = 0;
  sound->output_levels[1].levels = AddressOf(&sound->submix_level_list);

  if (mode == kCockpitCamera && !player) {
    const float dy = sound->listener_position.y - sound->emitter_position.y;
    const float dx = sound->listener_position.x - sound->emitter_position.x;
    const float dz = sound->listener_position.z - sound->emitter_position.z;
    float distance = dy * dy;
    distance = MulAdd(dx, dx, distance);
    distance = MulAdd(dz, dz, distance);
    if (distance < kPassByRange) {
      const float last = sound->last_doppler;
      const float now = sound->result.doppler_factor;
      if (last - now > kPassByDrop && last > 1.0f && now < 1.0f) {
        sound->pass_by_due = 1;
      }
    }
  }
  sound->last_doppler = sound->result.doppler_factor;
}

// EngineSound::Update (sub_8210E958): x is the smoothed rpm over the rev limit
// scaled to 8000 (without a car, a sweep from 800 to 7000); the throttle eases
// a quarter of the way to the pedal (none while the limiter cuts or a shift
// runs from a gear). The _off layer at full gain, the _on layer by the
// throttle, both pitched by the Doppler factor.
void UpdateEngine(Guest& g, game::EngineSound* engine, Vehicle* car, double doppler, double gain,
                  uint64_t outputs) {
  StackFrame frame(g.ctx, 160);
  float x;
  if (car != nullptr) {
    const float limit = car->dynamics.car_data->rev_limit;
    const float rpm = car->dynamics.unknown_2224;  // Vehicle::Float2224 (sub_820BFF78)
    x = (rpm / limit) * 8000.0f;
  } else {
    engine->demo_rpm = engine->demo_rpm + 10.0f;
    if (engine->demo_rpm > 7000.0f) {
      engine->demo_rpm = 800.0f;
    }
    x = engine->demo_rpm;
  }
  float throttle;
  if (car != nullptr) {
    const VehicleDynamics& d = car->dynamics;
    float pedal;
    if (d.rev_limited != 0 || (d.shift_timer > 0.0f && d.gear_previous != 0)) {
      pedal = 0.0f;
    } else {
      pedal = d.gear != -1 ? float(d.throttle) : float(d.reverse_throttle);
    }
    const float previous = engine->throttle;
    throttle = MulAdd(pedal - previous, 0.25f, previous);
  } else {
    throttle = 1.0f;
  }
  UpdateEngineLayer(g, &engine->layers[0], x, MulAdd(throttle, 0.0f, 1.0f), doppler, gain, outputs);
  UpdateEngineOnLayer(g, engine, x, throttle, doppler, gain, outputs);
  engine->throttle = throttle;
}

// TireSound::Update (sub_8210EAB0): with a wheel down and the wheels slipping,
// the squeal's amount from the slip and the first layer on; with none down
// both voices stop. Once neither plays, the squeal's state is cleared.
void UpdateTires(Guest& g, game::TireSound* tires, Vehicle* car, uint64_t outputs) {
  StackFrame frame(g.ctx, 160);
  const double slip_value = game::VehicleSlipWheel(g, car, 30.0);  // Vehicle::SlipWheelValue
  int wheels_down = 0;
  for (const game::Wheel& wheel : car->dynamics.wheels) {
    if (wheel.on_ground != 0) {
      wheels_down++;
    }
  }
  uint32_t on = 0;
  if (wheels_down != 0) {
    if (game::VehicleMaxWheelSlip(g, &car->dynamics, 35.0) != 0.0f) {  // Vehicle::MaxWheelSlip
      TireAmount(tires, slip_value);
      on = 1;
      tires->pitch_ticks = uint16_t(tires->pitch_ticks + 1);
      tires->slip = tires->slip + 1.0f;
    }
  } else {
    for (int i = 0; i < 2; i++) {
      if (tires->channel.voices[i] != 0) {
        VoiceState(g, tires->channel.voices[i], frame.Local(80 + uint32_t(i)));
        if ((*At<uint8_t>(frame.Local(80 + uint32_t(i))) & kPlaying) != 0) {
          VoiceStop(g, tires->channel.voices[i]);
        }
      }
    }
  }
  if (on == 0 && !VoicePlaying(g, &tires->channel, tires->layers[0].voice) &&
      !VoicePlaying(g, &tires->channel, tires->layers[1].voice)) {
    tires->volume = 0.0f;
    tires->pitch_ticks = 0;
    tires->slip = 0.0f;
    tires->pitch = 0;
  }
  UpdateTireLayer(g, tires, &tires->layers[0], on, 1.0, outputs);
}

// ImpactSound::Update (sub_8210FF18): the hits, scrapes and landings unless a
// wait runs; the ticks since the last impact counted to 32.
void UpdateImpactSound(Guest& g, game::ImpactSound* impacts, Vehicle* car, uint64_t outputs) {
  StackFrame frame(g.ctx, 112);
  if (impacts->wait_ticks == 0) {
    UpdateImpacts(g, impacts, car);
    UpdateScrape(g, impacts, car);
    UpdateLanding(g, impacts, car);
  } else {
    impacts->wait_ticks = impacts->wait_ticks - 1;
  }
  if (impacts->since_impact >= 0) {
    impacts->since_impact = impacts->since_impact + 1;
  }
  if (impacts->since_impact > 32) {
    impacts->since_impact = -1;
  }
  UpdateVoices(g, &impacts->part.channel, outputs);
}

// WhineSound::Update (sub_8210F998): the whine starts (after a wait) as the
// boost rises past 1.0, and stops below 0.9; while it plays its volume rises
// with its ticks and its pitch climbs with the boost (to 3072 over 8192),
// falling back once it stops.
void UpdateWhine(Guest& g, game::WhineSound* whine, Vehicle* car, uint64_t outputs) {
  StackFrame frame(g.ctx, 144);
  const float kVolumeStep = F(0x3948FA21);  // 0.000191667
  const float kMostVolume = F(0x3C3C6A7F);  // 0.0115
  const float kStopBoost = F(0x3F666666);   // 0.9
  constexpr int16_t kMostPitch = 3072;
  const float boost = car->dynamics.boost;
  SoundChannel* channel = &whine->part.channel;
  float volume = MulAdd(float(whine->ticks), kVolumeStep, whine->volume);
  whine->volume = volume;
  if (volume > kMostVolume) {
    volume = kMostVolume;
  }
  whine->volume = volume;
  if (whine->wait != 0) {
    whine->wait = uint8_t(whine->wait - 1);
  } else if (!VoicePlaying(g, channel, whine->voice) && boost > 1.0f && boost > whine->boost) {
    const float pitch = float(int32_t(int16_t(whine->pitch)) + 8192);
    whine->voice =
        PlayOnce(g, channel, whine->part.view, 4, whine->volume, pitch, true);
    whine->volume = 0.0f;
    whine->ticks = 0;
    whine->wait = 16;
  } else if (boost < kStopBoost && VoicePlaying(g, channel, whine->voice)) {
    VoiceStop(g, VoiceAt(channel, whine->voice));
    whine->volume = 0.0f;
    whine->ticks = 0;
  }
  if (VoicePlaying(g, channel, whine->voice)) {
    const int16_t pitch = whine->pitch;
    if (pitch < kMostPitch) {
      const float rise = boost - whine->boost;
      if (!(rise < 0.0f)) {
        const float raised = MulAdd(rise, 16.0f, float(pitch)) + 32.0f;
        whine->pitch = int16_t(uint16_t(base::TruncateToInt32(raised)));
        if (int16_t(whine->pitch) > kMostPitch) {
          whine->pitch = kMostPitch;
        }
      }
    }
    SetPitch(g, channel, whine->voice, float(int32_t(int16_t(whine->pitch)) + 8192), false);
    VoiceSetVolume(g, VoiceAt(channel, whine->voice), whine->volume);
    whine->ticks = uint8_t(whine->ticks + 1);
  } else {
    const int32_t pitch = int16_t(whine->pitch);
    whine->pitch = int16_t(pitch - 255 >= 0 ? pitch - 255 : 0);
  }
  whine->boost = boost;
  UpdateVoices(g, channel, outputs);
}

// PassBySound::Update (sub_8210F538): a pass-by for another car when the 3D
// step marked one.
void UpdatePassBy(Guest& g, game::PassBySound* pass_by, Vehicle* car, uint32_t due,
                  uint64_t outputs) {
  StackFrame frame(g.ctx, 112);
  if (car == nullptr) {
    return;
  }
  if (!IsPlayerCar(car) && due != 0) {
    PlayOnce(g, &pass_by->part.channel, pass_by->part.view, 17, F(0x3ECCCCCD), kPlayPitch, false);
  }
  UpdateVoices(g, &pass_by->part.channel, outputs);
}

// BlowOffSound::Update (sub_8210F0E0), in gear only: as the wastegate opens,
// the blow-off by the wastegate's amount (0.6 below engine stage 2, 0.75 below
// 5, else full; full for a car on car 0's parts), then a wait of 32 updates
// counted down while it's shut.
void UpdateBlowOff(Guest& g, game::BlowOffSound* blow_off, Vehicle* car, uint64_t outputs) {
  StackFrame frame(g.ctx, 112);
  const VehicleDynamics& d = car->dynamics;
  if (d.gear == 0) {
    return;
  }
  if (d.wastegate_open != 0) {
    const game::Car* setup = car->car;
    float level;
    if (setup->setup.block2.uses_car0_parts == 1) {
      level = 1.0f;
    } else {
      // An addon engine part sounds as its From stage (game/part_catalog.h).
      const uint32_t stage = uint32_t(game::part_catalog::ShownLevel(int32_t(uint32_t(setup->car_id)),
                                                                     launcher::parts::Kind::kEngine,
                                                                     setup->setup.engine_stage));
      level = stage < 2 ? F(0x3F19999A) : stage < 5 ? 0.75f : 1.0f;
    }
    if (blow_off->ticks == 0) {
      const float volume = (d.wastegate * level) * F(0x3EB33333);  // 0.35
      blow_off->voice = PlayOnce(g, &blow_off->part.channel, blow_off->part.view, 5, volume,
                                 kPlayPitch, false);
      blow_off->ticks = 32;
    }
  } else if (blow_off->ticks != 0) {
    blow_off->ticks = blow_off->ticks - 1;
  }
  UpdateVoices(g, &blow_off->part.channel, outputs);
}

// The event part (sub_8210F1D8): a backfire's and a blow-off valve's pops.
void UpdateEvents(Guest& g, game::CarSoundPart* event, Vehicle* car, uint64_t outputs) {
  StackFrame frame(g.ctx, 112);
  if (car->dynamics.backfire != 0) {
    PlayOnce(g, &event->channel, event->view, 8, 0.5f, kPlayPitch, false);
  }
  if (car->dynamics.blow_off != 0) {
    PlayOnce(g, &event->channel, event->view, 8, F(0x3E4CCCCD), 16384.0, false);
  }
  UpdateVoices(g, &event->channel, outputs);
}

// NitrousSound::Update (sub_8210F390): a looped voice from the nitrous'
// start, its volume swelling down from 0.65 to 0.35 over 30 updates; once
// the nitrous is off it fades out over 15 and stops.
void UpdateNitrous(Guest& g, game::NitrousSound* nitrous, Vehicle* car, uint64_t outputs) {
  StackFrame frame(g.ctx, 144);
  const float kLevel = F(0x3EB33333);         // 0.35
  const float kSwellScale = F(0x3D088889);    // 1 / 30
  const float kReleaseScale = F(0x3D888889);  // 1 / 15
  const float kSwellLevel = F(0x3E99999A);    // 0.3
  SoundChannel* channel = &nitrous->part.channel;
  if (nitrous->playing == 0) {
    if (car->dynamics.nitrous_on != 0) {
      if (nitrous->swell == kNone) {
        nitrous->swell = 30.0f;
      }
      nitrous->voice = PlayOnce(g, channel, nitrous->part.view, 0, kLevel, kPlayPitch, true);
      nitrous->release = kNone;
      nitrous->playing = 1;
    }
  } else {
    nitrous->swell = nitrous->swell - 1.0f;
    if (!(nitrous->swell >= 0.0f)) {
      nitrous->swell = 0.0f;
    }
    VoiceSetVolume(g, VoiceAt(channel, nitrous->voice),
                   MulAdd(nitrous->swell * kSwellScale, kSwellLevel, kLevel));
    if (car->dynamics.nitrous_on == 0 && nitrous->release == kNone) {
      nitrous->release = 15.0f;
    }
  }
  if (nitrous->release != kNone) {
    nitrous->release = nitrous->release - 1.0f;
    VoiceSetVolume(g, VoiceAt(channel, nitrous->voice),
                   (nitrous->release * kReleaseScale) * kLevel);
    if (nitrous->release == 0.0f) {
      if (VoicePlaying(g, channel, nitrous->voice)) {
        VoiceStop(g, VoiceAt(channel, nitrous->voice));
      }
      nitrous->playing = 0;
      nitrous->release = kNone;
      nitrous->swell = kNone;
    }
  }
  UpdateVoices(g, channel, outputs);
}

// OffRoadSound::Update (sub_8210F260): once as a wheel reaches a slow surface
// above 50 km/h, louder with speed (more in the cockpit view); again only
// after every wheel has left one.
void UpdateOffRoad(Guest& g, game::OffRoadSound* off_road, Vehicle* car, uint64_t outputs) {
  StackFrame frame(g.ctx, 128);
  bool on_slow_surface = false;
  for (const game::RoutePosition& wheel : car->wheel_route_positions) {
    if ((wheel.flags & game::RoutePosition::kOnSlowSurface) != 0) {
      on_slow_surface = true;
      break;
    }
  }
  if (on_slow_surface && off_road->played == 0 && game::VehicleSpeedKmh(car) > 50.0f) {
    float loudness = game::VehicleSpeedKmh(car) * F(0x3BA3D70A);  // 1 / 200
    if (loudness > 1.0f) {
      loudness = 1.0f;
    }
    const float level = CameraMode() == kCockpitCamera ? 5.0f : 3.0f;
    PlayOnce(g, &off_road->part.channel, off_road->part.view, 6, (level * loudness) * F(0x3DCCCCCD),
             kPlayPitch, false);
    off_road->played = 1;
  } else if (!on_slow_surface && off_road->played == 1) {
    off_road->played = 0;
  }
  UpdateVoices(g, &off_road->part.channel, outputs);
}

// One horn: held, it starts (its wave by the car's horn) and follows the
// Doppler factor; let go, it stops once it's playing.
void UpdateHornVoice(Guest& g, game::HornSound* horn, int which, const game::CarInput* input,
                     const Vehicle* car, double doppler) {
  SoundChannel* channel = &horn->part.channel;
  const uint32_t kind = uint8_t(uint32_t(car->car->setup.unknown_140[2]));  // The horn's.
  constexpr int32_t kPitchRange = 1600;
  if ((input->flags & kHornHeld) != 0) {
    if (horn->on[which] == 0) {
      const int32_t voice =
          PlayOnce(g, channel, horn->part.view, kind + 13, F(0x3E99999A), kPlayPitch, true);
      horn->voices[which] = voice;
      SetPitchScaled(g, channel, voice, kPlayPitch, doppler, false, kPitchRange);
      horn->on[which] = 1;
    } else {
      SetPitchScaled(g, channel, horn->voices[which], kPlayPitch, doppler, false, kPitchRange);
    }
  } else if (horn->on[which] == 1 && VoicePlaying(g, channel, horn->voices[which])) {
    VoiceStop(g, VoiceAt(channel, horn->voices[which]));
    horn->on[which] = 0;
  }
}

// HornSound::Update (sub_8210F5C8): the player's horn from player 0's input;
// in an online race, this console's player's from its own input and the
// other console's from the input it sent.
void UpdateHorn(Guest& g, game::HornSound* horn, Vehicle* car, double doppler, uint64_t outputs) {
  StackFrame frame(g.ctx, 192);
  if (car == nullptr) {
    return;
  }
  const game::RaceData* race = At<game::RaceData>(*At<u32_be>(game::kRaceDataPointer));
  auto input_of = [](uint32_t player) {
    return At<game::CarInput>(*guest::Element<u32_be>(game::kCarInputs, player));
  };
  if (race->race_mode == kOnlineRace) {
    const uint32_t me = At<game::NetSession>(game::NetSession::kAddress)->hosting == 0 ? 1 : 0;
    const uint32_t mine = me == 0 ? kPlayerCar : kNetworkCar;
    const uint32_t theirs = me == 0 ? kNetworkCar : kPlayerCar;
    if ((car->owner_flags & mine) != 0) {
      UpdateHornVoice(g, horn, 0, input_of(me), car, doppler);
    }
    if ((car->owner_flags & theirs) != 0) {
      constexpr uint32_t kReceivedInput = 0x826B5FC4;  // The other console's last input.
      UpdateHornVoice(g, horn, 1, At<game::CarInput>(kReceivedInput), car, doppler);
    }
  } else {
    UpdateHornVoice(g, horn, 0, input_of(0), car, doppler);
  }
  UpdateVoices(g, &horn->part.channel, outputs);
}

// The submix's reverb preset (SetEffectParameters, sub_82442DE8), its record
// on the update's frame.
void SetSubmixReverb(Guest& g, StackFrame& frame, uint32_t offset, uint32_t preset) {
  game::ReverbParameterRecord* record = At<game::ReverbParameterRecord>(frame.Local(offset));
  record->bytes = 0;
  record->data = preset;
  record->bytes = 48;
  game::XAudioVoiceSetEffectParameters(g, uint32_t(*At<u32_be>(kCarSubmix)), 0u, 1u, AddressOf(record));
}

// CarSound::Update (sub_8210FFA0): the 3D step, the submix's reverb switched
// as the player's car enters or leaves a tunnel, then (while the car plays)
// the engine, tires, impacts, whine and pass-by, and for the player's car the
// blow-off, events, nitrous, road noise, off-road sound and horn.
void UpdateCarSound(Guest& g, CarSound* sound) {
  StackFrame frame(g.ctx, 128);
  if (SoundCar(sound) == nullptr) {
    return;
  }
  const bool player = IsPlayerCar(SoundCar(sound));
  UpdateCarSound3D(g, sound, player);
  if (player) {
    const bool tunnel = (SoundCar(sound)->route_position.flags & kInTunnel) != 0;
    if (sound->submix_effect == 0 && tunnel) {
      SetSubmixReverb(g, frame, 80, kTunnelReverb);
      sound->submix_effect = 1;
    } else if (sound->submix_effect == 1 && !tunnel) {
      SetSubmixReverb(g, frame, 88, kSubmixEffect);
      sound->submix_effect = 0;
    }
  }
  if (sound->playing == 0) {
    return;
  }
  const double doppler = sound->result.doppler_factor;
  UpdateEngine(g, &sound->engine, SoundCar(sound), doppler, sound->gain, Outputs(sound));
  UpdateTires(g, &sound->tires, SoundCar(sound), Outputs(sound));
  UpdateImpactSound(g, &sound->impacts, SoundCar(sound), Outputs(sound));
  UpdateWhine(g, &sound->whine, SoundCar(sound), Outputs(sound));
  UpdatePassBy(g, &sound->pass_by, SoundCar(sound), sound->pass_by_due, Outputs(sound));
  if (!player) {
    return;
  }
  UpdateBlowOff(g, &sound->blow_off, SoundCar(sound), Outputs(sound));
  UpdateEvents(g, &sound->event, SoundCar(sound), Outputs(sound));
  UpdateNitrous(g, &sound->nitrous, SoundCar(sound), Outputs(sound));
  ChannelFollowSpeed(g, &sound->road_noise.channel, SoundCar(sound), Outputs(sound));
  UpdateOffRoad(g, &sound->off_road, SoundCar(sound), Outputs(sound));
  UpdateHorn(g, &sound->horn, SoundCar(sound), sound->result.doppler_factor, Outputs(sound));
}

}  // namespace

// CarSound::Update's original's work, for online/car_audio_log.cpp's wrapper.
void game::CarSoundUpdate(Guest& g, CarSound* sound) {
  g.ctx.fpscr.disableFlushMode();
  UpdateCarSound(g, sound);
}

// CarSound::Update3D: r4 1 for the player's car.
extern "C" GUEST_FUNC(sub_8210E4D8) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210E4D8)
  ctx.fpscr.disableFlushMode();
  UpdateCarSound3D(g, At<CarSound>(ctx.r3.u32), ctx.r4.u32 == 1);
}

// EngineSound::Update: r4 the car's vehicle (0 for none), f1 the Doppler
// factor, f2 the car's gain, r5 the outputs (passed by value).
extern "C" GUEST_FUNC(sub_8210E958) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210E958)
  ctx.fpscr.disableFlushMode();
  UpdateEngine(g, At<game::EngineSound>(ctx.r3.u32), At<Vehicle>(ctx.r4.u32), ctx.f1.f64,
               ctx.f2.f64, ctx.r5.u64);
}

// The parts' updates: r3 the part, r4 the car's vehicle, r5 the outputs
// (passed by value).
extern "C" GUEST_FUNC(sub_8210EAB0) {  // TireSound::Update
  SBX_CAR_SOUNDS_FALLBACK(sub_8210EAB0)
  ctx.fpscr.disableFlushMode();
  UpdateTires(g, At<game::TireSound>(ctx.r3.u32), At<Vehicle>(ctx.r4.u32), ctx.r5.u64);
}

extern "C" GUEST_FUNC(sub_8210F0E0) {  // BlowOffSound::Update
  SBX_CAR_SOUNDS_FALLBACK(sub_8210F0E0)
  ctx.fpscr.disableFlushMode();
  UpdateBlowOff(g, At<game::BlowOffSound>(ctx.r3.u32), At<Vehicle>(ctx.r4.u32), ctx.r5.u64);
}

extern "C" GUEST_FUNC(sub_8210F1D8) {  // The event part's update
  SBX_CAR_SOUNDS_FALLBACK(sub_8210F1D8)
  ctx.fpscr.disableFlushMode();
  UpdateEvents(g, At<game::CarSoundPart>(ctx.r3.u32), At<Vehicle>(ctx.r4.u32), ctx.r5.u64);
}

extern "C" GUEST_FUNC(sub_8210F260) {  // OffRoadSound::Update
  SBX_CAR_SOUNDS_FALLBACK(sub_8210F260)
  ctx.fpscr.disableFlushMode();
  UpdateOffRoad(g, At<game::OffRoadSound>(ctx.r3.u32), At<Vehicle>(ctx.r4.u32), ctx.r5.u64);
}

extern "C" GUEST_FUNC(sub_8210F390) {  // NitrousSound::Update
  SBX_CAR_SOUNDS_FALLBACK(sub_8210F390)
  ctx.fpscr.disableFlushMode();
  UpdateNitrous(g, At<game::NitrousSound>(ctx.r3.u32), At<Vehicle>(ctx.r4.u32), ctx.r5.u64);
}

// PassBySound::Update: r6 the 3D step's pass-by mark.
extern "C" GUEST_FUNC(sub_8210F538) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210F538)
  ctx.fpscr.disableFlushMode();
  UpdatePassBy(g, At<game::PassBySound>(ctx.r3.u32), At<Vehicle>(ctx.r4.u32), ctx.r6.u32,
               ctx.r5.u64);
}

// HornSound::Update: f1 the Doppler factor.
extern "C" GUEST_FUNC(sub_8210F5C8) {
  SBX_CAR_SOUNDS_FALLBACK(sub_8210F5C8)
  ctx.fpscr.disableFlushMode();
  UpdateHorn(g, At<game::HornSound>(ctx.r3.u32), At<Vehicle>(ctx.r4.u32), ctx.f1.f64, ctx.r5.u64);
}

extern "C" GUEST_FUNC(sub_8210F998) {  // WhineSound::Update
  SBX_CAR_SOUNDS_FALLBACK(sub_8210F998)
  ctx.fpscr.disableFlushMode();
  UpdateWhine(g, At<game::WhineSound>(ctx.r3.u32), At<Vehicle>(ctx.r4.u32), ctx.r5.u64);
}

extern "C" GUEST_FUNC(sub_8210FF18) {  // ImpactSound::Update
  SBX_CAR_SOUNDS_FALLBACK(sub_8210FF18)
  ctx.fpscr.disableFlushMode();
  UpdateImpactSound(g, At<game::ImpactSound>(ctx.r3.u32), At<Vehicle>(ctx.r4.u32), ctx.r5.u64);
}
