// The cars' sounds: raw XAudio voices from the engine and car_se wave
// banks, seven car audio objects (car_sounds.cpp).
// docs/audio.md, "Car sounds".

#pragma once

#include "game/guest_types.h"
#include "game/math.h"
#include "game/positional_audio.h"

namespace game {

using guest::f32_be;
using guest::i16_be;
using guest::i32_be;
using guest::u16_be;
using guest::u32_be;

// An XWB file's header: its segments (offset, length) from +8.
struct WaveBankFile {
  static constexpr int kBankData = 0;
  static constexpr int kEntries = 1;
  static constexpr int kWaveData = 4;

  u32_be signature;
  u32_be version;
  struct Segment {
    u32_be offset;
    u32_be length;
  } segments[5];
};
GUEST_SIZE(WaveBankFile, 48);

// An in-memory XWB wave bank's parts (WaveBankView::Init).
struct WaveBankView {
  u32_be file;
  u32_be unknown_4;
  u32_be unknown_8;   // The file again.
  u32_be bank_data;   // The file + its word 8: flags (+0), entry count (+4), the compact format (+84).
  u32_be entries;     // The file + its word 16: 40 bytes an entry.
  u32_be wave_data;   // The file + its word 40.
};
GUEST_SIZE(WaveBankView, 24);

struct WaveBankData {
  static constexpr uint32_t kCompact = 0x20000;  // Every entry has the bank's format.

  u32_be flags;
  u32_be entry_count;
  uint8_t unknown_8[76];
  u32_be compact_format;
};
GUEST_OFFSET(WaveBankData, compact_format, 84);

struct WaveBankEntry {
  u32_be unknown_0;
  u32_be format;  // Low 2 bits the tag (0 PCM), then channels (3 bits), rate (18), 16-bit (top).
  u32_be offset;  // Into the wave data.
  u32_be length;
  u32_be loop_start;
  u32_be loop_length;
  uint8_t unknown_24[16];
};
GUEST_SIZE(WaveBankEntry, 40);

// WaveBankView::Format's answer.
struct WaveFormat {
  uint8_t sample_kind;  // 1: 16-bit, 2: 8-bit (probably).
  uint8_t unknown_1[3];
  uint8_t channels;
  uint8_t unknown_5[3];
  u32_be sample_rate;
};
GUEST_SIZE(WaveFormat, 12);

// Up to four voices playing one sound's waves.
struct SoundChannel {
  static constexpr uint32_t kVtable = 0x82000A40;
  static constexpr int kVoices = 4;

  u32_be vtable;
  u32_be voices[kVoices];  // XAudio source voices, 0 for none.
  u32_be voice_count;      // Voices added.
  u32_be paused[kVoices];  // Playing when paused (resumed by Resume).
};
GUEST_SIZE(SoundChannel, 40);

// A sound part's voices and its wave bank (a CarSound's car_se parts).
struct CarSoundPart {
  SoundChannel channel;
  u32_be view;   // The WaveBankView its waves come from.
  uint8_t slot;  // The car audio object's index.
  uint8_t unknown_45[3];
};
GUEST_SIZE(CarSoundPart, 48);

// One engine bank's four looped layers.
struct EngineLayer {
  static constexpr uint32_t kVtable = 0x82007FB0;

  u32_be vtable;
  u32_be curves;  // The curve block half: the set's volume (+0), then 136-byte layers ended by tag -1.
  u32_be unknown_8[3];
  f32_be volumes[SoundChannel::kVoices];  // Each layer's volume curve at the last update.
  u32_be unknown_36[2];
  SoundChannel channel;
};
GUEST_SIZE(EngineLayer, 84);
GUEST_OFFSET(EngineLayer, volumes, 20);
GUEST_OFFSET(EngineLayer, channel, 44);

// A curve block layer (136 bytes): a tag, the pitch range, then the volume and
// pitch curves, 8 (x, value) pairs each, ended by x = -1.
struct EngineCurveLayer {
  i32_be tag;
  i32_be pitch_range;
  f32_be volume[16];
  f32_be pitch[16];
};
GUEST_SIZE(EngineCurveLayer, 136);

// A curve block half: the set's volume (65-127, / 128), then its layers.
struct EngineCurveBlock {
  u32_be volume;
  EngineCurveLayer layers[1];  // Ended by tag -1.
};

struct EngineSound {
  EngineLayer layers[2];  // The _off bank's, then the _on bank's.
  f32_be throttle;        // Smoothed (0.0 at the start).
  f32_be demo_rpm;        // 800.0 at the start; without a car it sweeps to 7000.
};
GUEST_SIZE(EngineSound, 176);

// A looped voice's fade state (TireLayer::Update).
struct TireLayerState {
  i32_be voice;   // Its index in the tire channel.
  u32_be was_on;  // The last update's on flag.
  uint8_t on_ticks;
  uint8_t off_ticks;
  uint8_t fade_ticks;
  uint8_t unknown_11;
};
GUEST_SIZE(TireLayerState, 12);

// Tire squeal: two looped voices of car_se 1.
struct TireSound {
  TireLayerState layers[2];
  SoundChannel channel;
  u32_be view;
  uint8_t slot;
  uint8_t unknown_69;
  u16_be pitch_ticks;  // Below 7: the pitch steps up from 8192.
  f32_be slip;
  i16_be pitch;  // Smoothed, around 0.
  uint8_t unknown_78[2];
  f32_be volume;
};
GUEST_SIZE(TireSound, 84);
GUEST_OFFSET(TireSound, channel, 24);
GUEST_OFFSET(TireSound, view, 64);
GUEST_OFFSET(TireSound, slip, 72);
GUEST_OFFSET(TireSound, pitch, 76);
GUEST_OFFSET(TireSound, volume, 80);

// The impacts and the scrape (car_se 9 to 12).
struct ImpactSound {
  CarSoundPart part;
  i32_be wait_ticks;     // The update waits these out after an impact.
  u32_be scrape_ticks;   // Updates without a scrape while its voice plays.
  i32_be scrape_voice;   // -1 for none.
  i32_be strength;       // The last impact's.
  i32_be since_impact;   // Ticks since the last impact (to 32), -1 none.
};
GUEST_SIZE(ImpactSound, 68);

// The blow-off (car_se 5) as the wastegate opens.
struct BlowOffSound {
  CarSoundPart part;
  i32_be ticks;  // 32 after one; counts down while the wastegate's shut.
  i32_be voice;
};
GUEST_SIZE(BlowOffSound, 56);

// The nitrous (car_se 0, looped while it's on): it swells in and fades out.
struct NitrousSound {
  CarSoundPart part;
  i32_be playing;
  i32_be voice;
  f32_be release;  // The fade-out's ticks (15 down to 0), -1 for none.
  f32_be swell;    // 30 down to 0 while it plays, -1 before it starts.
};
GUEST_SIZE(NitrousSound, 64);

// The turbo's whine (car_se 4), by the boost.
struct WhineSound {
  CarSoundPart part;
  i32_be voice;
  f32_be boost;  // At the last update.
  i16_be pitch;  // Above 8192: up to 3072.
  uint8_t wait;  // Updates before it may start again.
  uint8_t ticks;  // Updates since it started (its volume rises with them).
  f32_be volume;
};
GUEST_SIZE(WhineSound, 64);

// Played once as a wheel reaches a slow surface (car_se 6).
struct OffRoadSound {
  CarSoundPart part;
  i32_be played;  // Until no wheel is on one.
  i32_be unknown_52;  // -1 from the start.
};
GUEST_SIZE(OffRoadSound, 56);

// The horn (car_se 13 to 15, by the car's horn), held by the input's horn
// bit. In an online race the other console's player's horn is the second.
struct HornSound {
  CarSoundPart part;
  i32_be voices[2];
  i32_be on[2];
};
GUEST_SIZE(HornSound, 64);

// The pass-by (car_se 17), when the 3D step marks one.
struct PassBySound {
  CarSoundPart part;
  i32_be unknown_48;  // -1 from the start.
  i32_be unknown_52;
};
GUEST_SIZE(PassBySound, 56);

// New levels for a matrix's entries (by index).
struct VoiceLevelEntry {
  uint8_t index;
  uint8_t unknown_1[3];
  f32_be level;
};
GUEST_SIZE(VoiceLevelEntry, 8);

struct VoiceLevelList {
  uint8_t count;
  uint8_t unknown_1[3];
  u32_be entries;  // VoiceLevelEntry[count]
};
GUEST_SIZE(VoiceLevelList, 8);

// SetOutputs' record (passed by value in a register, kept on the caller's
// frame): new levels for some of the voice's outputs (by their index).
struct VoiceOutputLevels {
  uint8_t output;
  uint8_t unknown_1[3];
  u32_be levels;  // VoiceLevelList
};
GUEST_SIZE(VoiceOutputLevels, 8);

struct VoiceOutputLevelList {
  uint8_t count;
  uint8_t unknown_1[3];
  u32_be entries;  // VoiceOutputLevels[count]
};
GUEST_SIZE(VoiceOutputLevelList, 8);

// The car audio object (1264 bytes): its 3D state, the engine, the car_se
// parts. The 3D state (0-399): the listener and the car as the emitter
// (CarSound::SetUp, CarSound::Update3D), the positional result, and the
// levels the 3D step works out for every voice's two outputs (the master's
// six speakers and the cars' submix).
struct CarSound {
  static constexpr uint32_t kBytes = 1264;

  u32_be submix_effect;  // 1 while the submix runs the second reverb preset (a tunnel, probably).
  PositionalListener listener;
  PositionalEmitter emitter;
  PositionalCone cone;  // The emitter's (no cone: full volume all round).
  PositionalResult result;
  VoiceLevelEntry submix_levels[6];   // Each speaker channel at the reverb level.
  VoiceLevelEntry speaker_levels[6];  // The positional matrix's levels.
  VoiceLevelList submix_level_list;   // -> submix_levels.
  VoiceLevelList speaker_level_list;  // -> speaker_levels.
  VoiceOutputLevels output_levels[2];  // The master (0) and the submix (1).
  VoiceOutputLevelList outputs;  // -> output_levels; every voice's outputs (passed by value).
  uint8_t unknown_360[8];
  Vector emitter_position;   // The car's, last update (w as it was).
  Vector listener_position;  // The camera's, last update.
  u32_be car;
  uint8_t slot;
  uint8_t unknown_405[3];
  EngineSound engine;
  ImpactSound impacts;  // car_se 9 to 12.
  TireSound tires;      // car_se 1.
  BlowOffSound blow_off;  // car_se 5.
  CarSoundPart road_noise;  // car_se 2, looped.
  CarSoundPart event;       // car_se 8: a backfire, a blow-off valve.
  NitrousSound nitrous;     // car_se 0.
  WhineSound whine;         // car_se 4.
  OffRoadSound off_road;    // car_se 6.
  HornSound horn;           // car_se 13 to 15.
  PassBySound pass_by;      // car_se 17.
  f32_be volume_curve_points[12];  // 6 (distance, value) pairs.
  u32_be volume_curve_points_address;  // The curve: its points, then their count.
  u32_be volume_curve_count;
  u32_be playing;
  f32_be gain;
  f32_be last_doppler;  // The Doppler factor at the last 3D step.
  u32_be pass_by_due;   // Set by the 3D step when the car passes the cockpit.
};
GUEST_OFFSET(CarSound, listener, 4);
GUEST_OFFSET(CarSound, emitter, 52);
GUEST_OFFSET(CarSound, cone, 144);
GUEST_OFFSET(CarSound, result, 176);
GUEST_OFFSET(CarSound, submix_levels, 224);
GUEST_OFFSET(CarSound, speaker_levels, 272);
GUEST_OFFSET(CarSound, submix_level_list, 320);
GUEST_OFFSET(CarSound, output_levels, 336);
GUEST_OFFSET(CarSound, outputs, 352);
GUEST_OFFSET(CarSound, emitter_position, 368);
GUEST_OFFSET(CarSound, listener_position, 384);
GUEST_OFFSET(CarSound, car, 400);
GUEST_OFFSET(CarSound, engine, 408);
GUEST_OFFSET(CarSound, impacts, 584);
GUEST_OFFSET(CarSound, tires, 652);
GUEST_OFFSET(CarSound, blow_off, 736);
GUEST_OFFSET(CarSound, road_noise, 792);
GUEST_OFFSET(CarSound, event, 840);
GUEST_OFFSET(CarSound, nitrous, 888);
GUEST_OFFSET(CarSound, whine, 952);
GUEST_OFFSET(CarSound, off_road, 1016);
GUEST_OFFSET(CarSound, horn, 1072);
GUEST_OFFSET(CarSound, pass_by, 1136);
GUEST_OFFSET(CarSound, volume_curve_points, 1192);
GUEST_OFFSET(CarSound, playing, 1248);
GUEST_OFFSET(CarSound, pass_by_due, 1260);
GUEST_SIZE(CarSound, 1264);

// The array of car audio objects (new[]: a count word, then padding).
struct CarSoundArray {
  u32_be count;
  u32_be unknown_4[3];
  CarSound sounds[7];
};
GUEST_OFFSET(CarSoundArray, sounds, 16);

// Writable globals.
constexpr uint32_t kCarSounds = 0x826B591C;      // [it] the seven car audio objects.
constexpr uint32_t kCarSubmix = 0x826B5924;      // [it] the cars' submix voice.
constexpr uint32_t kCarSoundCount = 0x826B5920;  // Set 0 by CarSounds::Init.
constexpr int kCarSoundSlots = 7;

// The car sound calls other files make (car_sounds.cpp):
// WaveBankView::Init (sub_8210CB10: `file` the bank file), CarSounds::SetBanks
// (sub_8210CEE8: `record` the sound record), CarSound::Start (sub_8210E120:
// the engine banks' views and car_se's view), Stop, PauseAll and ResumeAll
// (sub_8210E308, sub_8210E3A8, sub_8210E440), CarSounds::Init, Release and
// StopAll (sub_8210FC00, sub_8210FE48, sub_8210FEC0), AudioSystem::Init
// (sub_82110180: `manager` the AudioManager) and Shutdown (sub_821102B0).
uint32_t WaveBankViewInit(WaveBankView* view, uint32_t file);
void CarSoundSetBanks(CarSound* sound, uint32_t record, uint32_t tier);
void CarSoundStart(guest::Guest& g, CarSound* sound, const u32_be* engine_views, uint32_t view);
void CarSoundStop(guest::Guest& g, CarSound* sound);
void CarSoundPauseAll(guest::Guest& g, CarSound* sound);
void CarSoundResumeAll(guest::Guest& g, CarSound* sound);
void CarSoundsInit(guest::Guest& g);
void CarSoundsRelease(guest::Guest& g);
void CarSoundsStopAll(guest::Guest& g);
void AudioSystemInit(guest::Guest& g, uint32_t manager);
void AudioSystemShutdown(guest::Guest& g);
// CarSound::Update (sub_8210FFA0), from online/car_audio_log.cpp's wrapper.
void CarSoundUpdate(guest::Guest& g, CarSound* sound);

}  // namespace game
