// The game's sound layer over XACT: the AudioManager (the cue banks, the
// one-shot and handle sounds, the listener), its bank pairs and sounds
// (sound_cues.cpp, --native_sound_cues). docs/audio.md, "AudioManager".

#pragma once

#include "game/app.h"
#include "game/std_types.h"

namespace game {

using guest::f32_be;
using guest::i32_be;
using guest::ptr;
using guest::u32_be;

struct SoundVector3 {
  f32_be x, y, z;
};
GUEST_SIZE(SoundVector3, 12);

// The listener the 3D cues are heard from.
struct AudioListener {
  SoundVector3 front;
  SoundVector3 top;
  SoundVector3 position;
  SoundVector3 velocity;
  f32_be near_distance;  // The distances sounds fade over.
  f32_be far_distance;
};
GUEST_SIZE(AudioListener, 56);

// XLAudio's engine (the AudioManager's +16): the XACT engine, the 3D audio
// handle and the 3D calculation's settings.
struct AudioEngineHolder {
  u32_be settings;  // The global settings file's bytes (operator new[]); 0 without a file.
  u32_be settings_size;
  u32_be engine;  // The XACT engine.
  uint8_t positional[16];  // The 3D audio handle (Start3D).
  // The 3D calculation's DSP settings, from +28.
  u32_be matrix_coefficients;  // `coefficients` below.
  uint8_t unknown_32[4];
  u32_be source_channels;       // 1.
  u32_be destination_channels;  // 6.
  uint8_t unknown_44[32];
  f32_be coefficients[6];  // 1 each.
  uint8_t unknown_100[1340];
};
GUEST_OFFSET(AudioEngineHolder, engine, 8);
GUEST_OFFSET(AudioEngineHolder, positional, 12);
GUEST_OFFSET(AudioEngineHolder, matrix_coefficients, 28);
GUEST_OFFSET(AudioEngineHolder, source_channels, 36);
GUEST_OFFSET(AudioEngineHolder, coefficients, 76);
GUEST_SIZE(AudioEngineHolder, 1440);

// The XACT engine's and cue's virtuals XLAudio calls.
struct XactEngineSlots {
  static constexpr uint32_t kRelease = 1;
  static constexpr uint32_t kInitialize = 2;  // r4 the runtime parameters.
  static constexpr uint32_t kDoWork = 4;
  static constexpr uint32_t kCreateSoundBank = 5;         // r4 the bytes, r5 the size, r8 the bank out.
  static constexpr uint32_t kCreateInMemoryWaveBank = 6;  // The same.
  static constexpr uint32_t kGetCategory = 10;
  static constexpr uint32_t kSetVolume = 12;
  static constexpr uint32_t kPause = 13;
};
struct XactCueSlots {
  static constexpr uint32_t kPlay = 0;
  static constexpr uint32_t kStop = 1;
  static constexpr uint32_t kGetState = 2;  // r4 the state word out.
  static constexpr uint32_t kDestroy = 3;
  static constexpr uint32_t kSlot15 = 15;  // Given the cue holder's +136 after Prepare.
};
struct XactSoundBankSlots {
  static constexpr uint32_t kGetCueIndex = 0;
  static constexpr uint32_t kPrepare = 1;  // r4 the cue index, r5 the flags, r6 the cue out.
};
// A cue's state bits (XactCueSlots::kGetState).
constexpr uint32_t kCuePrepared = 0x4;
constexpr uint32_t kCueStopped = 0x20;

// XLAudio's holders for an XACT bank made from memory.
struct SoundBankHolder {
  u32_be buffer;  // The bank file's bytes.
  u32_be size;
  u32_be bank;  // The XACT sound bank (slot 4 destroys it, 5 its state).
};
GUEST_SIZE(SoundBankHolder, 12);

struct WaveBankHolder {
  u32_be buffer;
  u32_be size;
  u32_be bank;  // The XACT wave bank (slot 0 destroys it).
  i32_be handle;  // A handle closed by the destructor; -1 none.
  uint8_t unknown_16[12];
};
GUEST_SIZE(WaveBankHolder, 28);

struct SoundBankSlots {
  static constexpr uint32_t kDestroy = 4;
  static constexpr uint32_t kGetState = 5;
};
struct WaveBankSlots {
  static constexpr uint32_t kDestroy = 0;
};

// XLAudio's cue holder (sub_825820C8): the cue, its emitter and its DSP
// settings. 300 bytes.
struct CueHolder {
  static constexpr uint32_t kBytes = 300;

  u32_be unknown_0;  // The cue.
  uint8_t unknown_4[4];
  u32_be cone_address;  // `cone` below.
  f32_be unknown_12[2];
  f32_be unknown_20;
  f32_be unknown_24;
  f32_be unknown_28;
  f32_be unknown_32;
  SoundVector3 position;  // XLAudio's SetPosition (sub_82582C90).
  f32_be unknown_48[3];
  u32_be channel_count;
  f32_be unknown_64;
  u32_be curve_address;  // `curve_values` below.
  u32_be unknown_72[5];
  f32_be unknown_92[2];
  f32_be cone[8];
  f32_be curve_values[6];
  f32_be unknown_156;
  uint8_t unknown_160[4];
  struct Point {
    uint8_t index;
    uint8_t pad_1[3];
    f32_be value;
  };
  struct Curve {
    uint8_t count;
    uint8_t pad_1[3];
    u32_be points;
  };
  Point points_a[6];
  Curve curve_a;
  Point point_b;
  uint8_t unknown_228[40];
  Curve curve_b;
  // A target is a curve or another reference.
  struct Reference {
    uint8_t kind;
    uint8_t pad_1[3];
    u32_be target;
  } references[3];
};
GUEST_SIZE(CueHolder, 300);
GUEST_OFFSET(CueHolder, cone, 100);
GUEST_OFFSET(CueHolder, curve_values, 132);
GUEST_OFFSET(CueHolder, points_a, 164);
GUEST_OFFSET(CueHolder, curve_a, 212);
GUEST_OFFSET(CueHolder, point_b, 220);
GUEST_OFFSET(CueHolder, curve_b, 268);
GUEST_OFFSET(CueHolder, references, 276);

// The manager's interfaces a sound and a bank pair hold.
struct SoundSourceSlots {     // The manager + 8.
  static constexpr uint32_t kSoundBank = 1;  // r4 the slot's address.
  static constexpr uint32_t kEngine = 2;
  static constexpr uint32_t kListener = 3;
};
struct EngineSourceSlots {    // The manager + 4.
  static constexpr uint32_t kEngine = 3;
};

// A playing cue (24 bytes).
struct Sound {
  static constexpr uint32_t kBytes = 24;

  u32_be source;  // The manager's sound source interface.
  ptr<CueHolder> cue_holder;
  uint8_t is_3d;
  uint8_t replay;   // Prepared and played again once stopped.
  uint8_t active;   // Not stopped at the last update.
  uint8_t started;  // Play once prepared.
  u32_be handle;
  i32_be slot;  // The bank slot.
  i32_be cue;
};
GUEST_SIZE(Sound, 24);

// A wave and sound bank loaded from the archive into a bank slot (112
// bytes). It starts with a worker pool job and its delegate (never queued).
struct BankPair {
  static constexpr uint32_t kBytes = 112;
  static constexpr int32_t kFixedSlot = 2;  // Reads into the fixed buffers.

  app::PoolJob job;
  app::Delegate delegate;
  u32_be engine_source;  // The manager's engine source interface.
  String name;
  uint8_t keep_wave;  // Set: the wave bank isn't read (0 in every call).
  uint8_t released;
  uint8_t unknown_70[2];
  ptr<WaveBankHolder> wave_holder;
  ptr<SoundBankHolder> sound_holder;
  i32_be slot;
  u32_be wave_id;  // Archive ids.
  u32_be sound_id;
  u32_be wave_size;
  u32_be sound_size;
  u32_be wave_buffer;
  u32_be sound_buffer;
  uint8_t wave_loaded;
  uint8_t sound_loaded;
  uint8_t unknown_110[2];
};
GUEST_SIZE(BankPair, 112);
GUEST_OFFSET(BankPair, engine_source, 36);
GUEST_OFFSET(BankPair, name, 40);
GUEST_OFFSET(BankPair, keep_wave, 68);
GUEST_OFFSET(BankPair, wave_holder, 72);
GUEST_OFFSET(BankPair, slot, 80);
GUEST_OFFSET(BankPair, wave_buffer, 100);
GUEST_OFFSET(BankPair, wave_loaded, 108);

// std::vector<BankPair*> (the game's word vector).
using BankSlots = app::Vector<u32_be>;

// The game's count: the difference shifted as a signed word.
inline uint32_t BankSlotCount(const BankSlots& slots) {
  return slots.first.address != 0 ? uint32_t(int32_t(slots.last.address - slots.first.address) >> 2)
                                  : 0;
}
// By guest address, as the original's arithmetic.
inline u32_be& BankSlotAt(const BankSlots& slots, uint32_t index) {
  return *guest::At<u32_be>(slots.first.address + index * 4);
}

// The worker pool job that loads the global settings, with its delegate.
struct AudioSettingsJob {
  app::PoolJob job;
  app::MemberDelegate delegate;
};
GUEST_SIZE(AudioSettingsJob, 40);

// The game's sound API, at [0x826B5960] (1624 bytes).
struct AudioManager {
  static constexpr uint32_t kBytes = 1624;
  static constexpr uint32_t kVtable = 0x82008318;
  static constexpr uint32_t kEngineSourceVtable = 0x82008308;
  static constexpr uint32_t kSoundSourceVtable = 0x820082F8;
  static constexpr uint32_t kBaseVtable = 0x82008258;  // Left by its destructor.
  static constexpr uint32_t kInterfaceBaseVtable = 0x82000A7C;
  static constexpr uint32_t kEngineSourceOffset = 4;
  static constexpr uint32_t kSoundSourceOffset = 8;

  u32_be vtable;
  u32_be engine_source_vtable;
  u32_be sound_source_vtable;
  u32_be app_parts;  // The app's +12 interface (AppPartsSlots).
  uint8_t engine[1440];  // XLAudio's engine.
  AudioListener listener;
  BankSlots banks;
  PtrList sounds;   // The one-shots.
  PtrList handles;  // The sounds played with a handle.
  u32_be next_handle;
  String name;  // The global settings file's name.
  AudioSettingsJob settings_job;

  static AudioManager* FromEngineSource(uint32_t address) {
    return guest::At<AudioManager>(address - kEngineSourceOffset);
  }
  static AudioManager* FromSoundSource(uint32_t address) {
    return guest::At<AudioManager>(address - kSoundSourceOffset);
  }
  uint32_t EngineSource() { return guest::AddressOf(this) + kEngineSourceOffset; }
  uint32_t SoundSource() { return guest::AddressOf(this) + kSoundSourceOffset; }
};
GUEST_OFFSET(AudioManager, engine, 16);
GUEST_OFFSET(AudioManager, listener, 1456);
GUEST_OFFSET(AudioManager, banks, 1512);
GUEST_OFFSET(AudioManager, sounds, 1528);
GUEST_OFFSET(AudioManager, handles, 1540);
GUEST_OFFSET(AudioManager, next_handle, 1552);
GUEST_OFFSET(AudioManager, name, 1556);
GUEST_OFFSET(AudioManager, settings_job, 1584);
GUEST_SIZE(AudioManager, 1624);

// The app's +12 interface, as the manager uses it.
struct AppPartsSlots {
  static constexpr uint32_t kInterface = 1;   // The app's interface (app::AppInterfaceSlot).
  static constexpr uint32_t kWorkerPool = 2;  // Its slot 1 queues a job (r5 0).
  static constexpr uint32_t kUnknown3 = 3;    // Forwarded by the engine source's slot 2.
};
struct WorkerPoolSlots {
  static constexpr uint32_t kQueue = 1;
};

// The manager's main vtable (0x82008318).
struct AudioManagerSlots {
  static constexpr uint32_t kLoadBanks = 4;     // r4 to r6 passed on, r7 the wave bank's id, r8 the sound bank's.
  // These take the bank slot's and the cue's numbers by address and answer in r3's low byte.
  static constexpr uint32_t kReleaseBank = 5;   // (bank*)
  static constexpr uint32_t kIsLoading = 6;     // (bank*)
  static constexpr uint32_t kIsEmpty = 8;       // (bank*): nothing loaded, so it can be loaded again.
  static constexpr uint32_t kStopCue = 13;      // (bank*, cue*)
  static constexpr uint32_t kIsCuePlaying = 14;  // (bank*, cue*)
  static constexpr uint32_t kClearHandles = 23;
  static constexpr uint32_t kGetCategory = 29;
  static constexpr uint32_t kSetCategoryVolume = 30;
  static constexpr uint32_t kPauseCategory = 31;
  static constexpr uint32_t kResumeCategory = 32;
};

}  // namespace game
