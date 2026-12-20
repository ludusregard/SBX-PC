// The game's sound layer over XACT: the AudioManager
// (its bank slots, one-shot and handle sounds, listener, global settings
// load, update and app events), the bank pairs it loads from the archive and
// the sounds it plays. XLAudio (Genki's XACT wrapper, 0x82582xxx), XACT and
// the archive stay below as calls. AudioManager::PlayCue goes through
// Guest::Call (subtick wraps it). docs/audio.md, "AudioManager".

#include "game/archive.h"
#include "game/memory.h"
#include "game/model_animation.h"
#include "game/sound_layer.h"
#include "game/sound_cues.h"

#include "base/settings.h"
#include "game/app.h"
#include "game/app_states.h"
#include "game/c_runtime.h"
#include "game/car_voices.h"
#include "game/memory.h"
#include "game/physics.h"
#include "game/std_types.h"
#include "game/xact_runtime.h"
#include "game/file_layer.h"
#include "game/files.h"
#include "game/positional_audio.h"
#include "subtick/per_frame_logic.h"

#include <bit>

namespace game {
namespace {

using app::Delegate;
using app::MemberDelegate;
using app::PoolJob;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::StackFrame;

// The job's bases' vtables, as its destructor leaves them.
constexpr uint32_t kJobBaseVtable = 0x82000EB0;
constexpr uint32_t kJobSecondBaseVtable = 0x82000BB8;
constexpr uint32_t kJobSecondRootVtable = 0x82000AB8;

// The archive's callbacks a bank pair's reads end in.
constexpr uint32_t kWaveRead = 0x821178E0;
constexpr uint32_t kSoundRead = 0x82117938;
constexpr uint32_t kFixedWaveRead = 0x82117990;
constexpr uint32_t kFixedSoundRead = 0x821179E0;

// Slot 2's fixed buffers (allocated by AudioSystem::Init).
constexpr uint32_t kFixedWaveBuffer = 0x826B5968;
constexpr uint32_t kFixedSoundBuffer = 0x826B596C;

// The manager's handlers, by address.
constexpr uint32_t kEmptyHandler = 0x821611F0;
constexpr uint32_t kDoWorkHandler = 0x82117FF0;
constexpr uint32_t kUpdateHandler = 0x82119288;
constexpr uint32_t kAppEventHandler = 0x821192F8;
constexpr uint32_t kLoadSettings = 0x82118818;

constexpr uint32_t kMusicCategoryName = 0x820082DC;  // "Music"
constexpr uint32_t kSettingsPath = 0x820082E4;       // "data\audio\%s.xgs"
constexpr uint32_t kVectorTooLong = 0x82000D58;      // "vector<T> too long"
constexpr uint32_t kLengthErrorVtable = 0x82000CF4;

// --- XLAudio's holders and cue holder ---

void ConstructCueHolder(CueHolder* holder) {
  holder->unknown_0 = 0;
  holder->cone_address = AddressOf(holder->cone);
  holder->unknown_12[0] = 0.0f;
  holder->unknown_12[1] = 0.0f;
  holder->unknown_20 = 1.0f;
  holder->unknown_24 = 0.0f;
  holder->unknown_28 = 1.0f;
  holder->unknown_32 = 0.0f;
  holder->position.x = 0.0f;
  holder->position.y = 0.0f;
  holder->position.z = 0.0f;
  for (f32_be& v : holder->unknown_48) {
    v = 0.0f;
  }
  holder->channel_count = 1;
  holder->unknown_64 = 0.0f;
  holder->curve_address = AddressOf(holder->curve_values);
  for (u32_be& word : holder->unknown_72) {
    word = 0;
  }
  holder->unknown_92[0] = 1.0f;
  holder->unknown_92[1] = 1.0f;
  static constexpr float kCone[8] = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 1.0f};
  for (int i = 0; i < 8; i++) {
    holder->cone[i] = kCone[i];
  }
  holder->curve_values[0] = 0.0f;
  holder->curve_values[5] = 1.0f;
  holder->unknown_156 = 1.0f;

  for (int i = 0; i < 6; i++) {
    holder->points_a[i].index = uint8_t(i);
    holder->points_a[i].value = 1.0f;
  }
  holder->curve_a.count = 6;
  holder->curve_a.points = AddressOf(holder->points_a);
  holder->point_b.index = 0;
  holder->point_b.value = 1.0f;
  holder->curve_b.count = 1;
  holder->curve_b.points = AddressOf(&holder->point_b);
  holder->references[0].kind = 0;
  holder->references[0].target = AddressOf(&holder->curve_a);
  holder->references[1].kind = 1;
  holder->references[1].target = AddressOf(&holder->curve_b);
  holder->references[2].kind = 1;
  holder->references[2].target = AddressOf(&holder->references[0]);
}

void ConstructListener(AudioListener* listener) {
  listener->front = {0.0f, 0.0f, 1.0f};
  listener->top = {0.0f, 1.0f, 0.0f};
  listener->position = {0.0f, 0.0f, 10.0f};
  listener->velocity = {0.0f, 0.0f, 0.0f};
  listener->near_distance = 100.0f;
  listener->far_distance = 200.0f;
}

void ConstructSoundBankHolder(SoundBankHolder* holder) {
  holder->buffer = 0;
  holder->size = 0;
  holder->bank = 0;
}

void ConstructWaveBankHolder(WaveBankHolder* holder) {
  holder->buffer = 0;
  holder->size = 0;
  holder->bank = 0;
  holder->handle = -1;
}

uint32_t OperatorNew(Guest& g, uint32_t bytes) { return memory::OperatorNew(g, bytes); }
void OperatorDelete(Guest& g, uint32_t block) { memory::OperatorDelete(g, block); }

// --- XLAudio's engine and cue calls (0x82582xxx) ---

constexpr uint32_t kEngineSourceFile = 0x8206E264;  // ".\Src\XLAudio\XLAudio_Engine.cpp"
constexpr uint32_t kFileLineFormat = 0x82068E1C;    // "%s(%d):"
constexpr uint32_t kXAudioInitializeError = 0x8206E240;
constexpr uint32_t kWaveBankError = 0x8206E288;
constexpr uint32_t kSoundBankError = 0x8206E2B4;
constexpr uint32_t kEngineInitializeError = 0x8206E2D8;  // "XACTInitialized failed with error %#X"
// XAudio's set-up tables (read-only data the parameters point at). Only
// XAudio's own initialize reads them: SBX's (car_voices.cpp) doesn't start
// XAudio with the cues, the cars and voice chat SBX's.
constexpr uint32_t kXAudioVoiceTable = 0x8206E1C0;
constexpr uint32_t kXAudioEffectTable = 0x8206E1B8;
// The XACT engine's notification callback (sub_825828C0).
constexpr uint32_t kNotificationCallback = 0x825828C0;
constexpr float kSpeedOfSound = std::bit_cast<float>(0x43AA251Fu);  // 340.29, [0x8206E23C]
constexpr uint32_t kAllSpeakers = 63;     // The 3D handle's speaker mask (5.1).
constexpr uint32_t kCalculateFlags = 61;  // The 3D calculation's: matrix, Doppler, LPF, reverb.

// The game file the settings are read from (its virtuals).
struct GameFileSlots {
  static constexpr uint32_t kRead = 2;  // r4 the buffer, r5 the size's address.
  static constexpr uint32_t kSize = 5;
};

// A failed call: the file and line, then the message with the result, then
// the write to address 0 the game stops on.
void FailEngineCall(Guest& g, uint32_t line, uint32_t message, int32_t result) {
  DebugPrintf(g, kFileLineFormat, kEngineSourceFile, line);  // DebugPrintf
  DebugPrintf(g, message, result);
  *reinterpret_cast<u32_be*>(guest::Host(0)) = 0u;
}

// XAudioInitialize's parameters, on InitAudio's frame from +80 (the bytes
// between the fields are never written).
struct XAudioInitRecord {
  uint8_t effect_kind;  // 7.
  uint8_t unknown_1[3];
  u32_be voice_table;
  uint8_t unknown_8;  // XAudioInitialize gets this (+88) onward: 6.
  uint8_t unknown_9;  // 1.
  uint8_t unknown_10;  // 48.
  uint8_t unknown_11;
  u32_be effect;  // The record's start.
  u32_be effects;  // `effect_table` below.
  uint8_t unknown_20[4];
  u32_be effect_table;
  u32_be unknown_28;
  u32_be unknown_32;
};
GUEST_OFFSET(XAudioInitRecord, unknown_8, 8);
GUEST_OFFSET(XAudioInitRecord, effect_table, 24);

// XLAudio::InitAudio (sub_82582450): XAudio started; returns its result.
int32_t InitAudio(Guest& g) {
  StackFrame frame(g.ctx, 144);
  XAudioInitRecord* record = At<XAudioInitRecord>(frame.Local(80));
  record->unknown_28 = 0;
  record->unknown_32 = 0;
  record->effect_kind = 7;
  record->effect_table = kXAudioEffectTable;
  record->voice_table = kXAudioVoiceTable;
  record->unknown_8 = 6;
  record->unknown_9 = 1;
  record->effects = AddressOf(&record->effect_table);
  record->effect = AddressOf(record);
  record->unknown_10 = 48;
  const int32_t result = int32_t(game::XAudioInitialize(AddressOf(&record->unknown_8)));  // XAudioInitialize
  if (result < 0) {
    FailEngineCall(g, 173, kXAudioInitializeError, result);
  }
  return result;
}

// The 3D calculation's settings: one source channel onto six, every
// coefficient 1.
void SetUpCalculation(AudioEngineHolder* holder) {
  holder->matrix_coefficients = AddressOf(holder->coefficients);
  holder->source_channels = 1;
  holder->destination_channels = 6;
  for (f32_be& coefficient : holder->coefficients) {
    coefficient = 1.0f;
  }
}

// AudioEngine::Start3D (sub_82582510): the 3D audio handle (X3DAudioInitialize).
void Start3D(Guest& g, AudioEngineHolder* holder) {
  PositionalInit(At<PositionalAudio>(AddressOf(holder->positional)), kAllSpeakers,
                 double(kSpeedOfSound));  // X3DAudioInitialize
  SetUpCalculation(holder);
}

// XACT's runtime parameters, on CreateEngine's frame at +96.
struct EngineRuntimeParameters {
  u32_be lookahead;
  u32_be settings;  // The global settings file's bytes.
  u32_be settings_size;
  u32_be unknown_12[4];
  u32_be notification_callback;
};
GUEST_SIZE(EngineRuntimeParameters, 32);

// XLAudio::CreateEngine (sub_825828F0): the XACT engine made and started
// with the settings read from `file` (none without one).
void CreateEngine(Guest& g, AudioEngineHolder* holder, uint32_t file) {
  StackFrame frame(g.ctx, 208);
  int32_t result = int32_t(CreateXactEngine(g, 0u, &holder->engine));  // XACTCreateEngine
  if (result < 0) {
    FailEngineCall(g, 206, kEngineInitializeError, result);
  }
  if (file != 0) {
    holder->settings_size = g.CallVirtual(At<void>(file), GameFileSlots::kSize);
    holder->settings =
        memory::OperatorNewArray(g, uint32_t(holder->settings_size));  // operator new[]
    u32_be* size = At<u32_be>(frame.Local(80));
    *size = holder->settings_size;
    g.CallVirtual(At<void>(file), GameFileSlots::kRead, uint32_t(holder->settings), size);
  } else {
    holder->settings = 0;
    holder->settings_size = 0;
  }
  EngineRuntimeParameters* parameters = At<EngineRuntimeParameters>(frame.Local(96));
  *parameters = {};
  parameters->settings = holder->settings;
  parameters->settings_size = holder->settings_size;
  parameters->notification_callback = kNotificationCallback;
  result = int32_t(g.CallVirtual(At<void>(holder->engine), XactEngineSlots::kInitialize, parameters));
  if (result < 0) {
    FailEngineCall(g, 228, kEngineInitializeError, result);
  }
  SetUpCalculation(holder);
}

// sub_82582A70: the settings' bytes freed and the XACT engine released.
void ShutDownEngine(Guest& g, AudioEngineHolder* holder) {
  if (holder->settings != 0) {
    memory::OperatorDeleteArray(g, uint32_t(holder->settings));  // operator delete[]
    holder->settings = 0;
  }
  if (holder->engine != 0) {
    g.CallVirtual(At<void>(holder->engine), XactEngineSlots::kRelease);
    holder->engine = 0;
  }
}

// AudioEngine::CreateWaveBank (sub_82582578) and CreateSoundBank
// (sub_82582610): the bank made from the bytes; sub_825826A8 and
// sub_82582738 the same from the holder's own buffer.
int32_t CreateBank(Guest& g, AudioEngineHolder* holder, uint32_t slot, u32_be* bank, uint32_t buffer,
                   uint32_t size, uint32_t line, uint32_t message) {
  const int32_t result =
      int32_t(g.CallVirtual(At<void>(holder->engine), slot, buffer, size, 0u, 0u, bank));
  if (result < 0) {
    FailEngineCall(g, line, message, result);
  }
  return result;
}

int32_t CreateWaveBank(Guest& g, AudioEngineHolder* holder, WaveBankHolder* wave, uint32_t buffer,
                       uint32_t size) {
  wave->buffer = buffer;
  wave->size = size;
  return CreateBank(g, holder, XactEngineSlots::kCreateInMemoryWaveBank, &wave->bank, buffer, size,
                    279, kWaveBankError);
}

int32_t CreateSoundBank(Guest& g, AudioEngineHolder* holder, SoundBankHolder* sound, uint32_t buffer,
                        uint32_t size) {
  sound->buffer = buffer;
  sound->size = size;
  return CreateBank(g, holder, XactEngineSlots::kCreateSoundBank, &sound->bank, buffer, size, 290,
                    kSoundBankError);
}

int32_t CreateWaveBankInPlace(Guest& g, AudioEngineHolder* holder, WaveBankHolder* wave, uint32_t size) {
  wave->size = size;
  return CreateBank(g, holder, XactEngineSlots::kCreateInMemoryWaveBank, &wave->bank, wave->buffer,
                    size, 300, kWaveBankError);
}

int32_t CreateSoundBankInPlace(Guest& g, AudioEngineHolder* holder, SoundBankHolder* sound,
                               uint32_t size) {
  sound->size = size;
  return CreateBank(g, holder, XactEngineSlots::kCreateSoundBank, &sound->bank, sound->buffer, size,
                    308, kSoundBankError);
}

// WaveBankHolder::~WaveBankHolder (sub_82582B20): its handle closed.
void DestroyWaveBankHolder(Guest& g, WaveBankHolder* holder) {
  if (holder->handle != -1) {
    game::files::CloseAnyHandle(g, uint32_t(int32_t(holder->handle)));  // CloseHandle
    holder->handle = -1;
  }
}

// The cue's state (XactCueSlots::kGetState) into the frame word at +80.
uint32_t CueState(Guest& g, CueHolder* holder, const StackFrame& frame) {
  u32_be* state = At<u32_be>(frame.Local(80));
  g.CallVirtual(At<void>(holder->unknown_0), XactCueSlots::kGetState, state);
  return *state;
}

// Emitter::IsNotStopped (sub_825823A0): true without a cue.
bool CueActive(Guest& g, CueHolder* holder) {
  StackFrame frame(g.ctx, 96);
  if (holder->unknown_0 == 0) {
    return true;
  }
  return (CueState(g, holder, frame) & kCueStopped) == 0;
}

// Emitter::IsPrepared (sub_825823F8)
bool CuePrepared(Guest& g, CueHolder* holder) {
  StackFrame frame(g.ctx, 96);
  if (holder->unknown_0 == 0) {
    return false;
  }
  return (CueState(g, holder, frame) & kCuePrepared) != 0;
}

// Emitter::Prepare (sub_82582260): a cue for `index` prepared in the bank,
// when the holder has none yet. True when it was.
bool PrepareCueHolder(Guest& g, CueHolder* holder, SoundBankHolder* bank,
                      const guest::be<uint16_t>* index) {
  if (bank->bank == 0 || holder->unknown_0 != 0) {
    return false;
  }
  const int32_t result = int32_t(g.CallVirtual(At<void>(bank->bank), XactSoundBankSlots::kPrepare,
                                               uint32_t(uint16_t(*index)), 0u, holder));
  if (result != 0) {
    return false;
  }
  g.CallVirtual(At<void>(holder->unknown_0), XactCueSlots::kSlot15, &holder->curve_values[1]);
  return true;
}

// sub_82582860: the cue's 3D settings from the listener (X3DAudioCalculate on
// the holder's emitter, from its +8).
void Calculate3D(Guest& g, AudioEngineHolder* engine, CueHolder* cue, uint32_t listener) {
  X3DAudioCalculate(g, At<PositionalAudio>(AddressOf(engine->positional)),
                    At<PositionalListener>(listener),
                    At<PositionalEmitter>(AddressOf(&cue->cone_address)), kCalculateFlags,
                    At<PositionalResult>(AddressOf(&engine->matrix_coefficients)));
}

// --- XLAudio's small calls (0x82582xxx) ---

// Emitter::Play (sub_82582350): the cue's Play; 0 without a cue.
uint32_t PlayCueHolder(Guest& g, CueHolder* holder) {
  if (holder->unknown_0 == 0) {
    return 0;
  }
  return g.CallVirtual(At<void>(holder->unknown_0), XactCueSlots::kPlay);
}

// Emitter::Stop (sub_82582370): immediately.
uint32_t StopCueHolder(Guest& g, CueHolder* holder) {
  if (holder->unknown_0 == 0) {
    return 0;
  }
  return g.CallVirtual(At<void>(holder->unknown_0), XactCueSlots::kStop, 1u);
}

// Emitter::DestroyCue (sub_82582300)
void DestroyCue(Guest& g, CueHolder* holder) {
  if (holder->unknown_0 != 0) {
    g.CallVirtual(At<void>(holder->unknown_0), XactCueSlots::kDestroy);
    holder->unknown_0 = 0;
  }
}

void* XactEngine(AudioEngineHolder* holder) { return At<void>(holder->engine); }
AudioEngineHolder* EngineOf(AudioManager* manager) {
  return reinterpret_cast<AudioEngineHolder*>(manager->engine);
}

// AudioEngine::GetCategory (sub_825827C8): r4 the name, as it came.
uint32_t EngineCategory(Guest& g, AudioEngineHolder* holder) {
  return g.CallVirtual(XactEngine(holder), XactEngineSlots::kGetCategory) & 0xFFFF;
}

// sub_82582800: the category's volume (category and volume by address).
void EngineSetVolume(Guest& g, AudioEngineHolder* holder, uint32_t category, uint32_t volume) {
  g.ctx.f1.f64 = double(float(*At<f32_be>(volume)));
  g.CallVirtual(XactEngine(holder), XactEngineSlots::kSetVolume, *At<u32_be>(category) & 0xFFFF);
}

// sub_82582820 and sub_82582840: the category paused or resumed.
void EnginePause(Guest& g, AudioEngineHolder* holder, uint32_t category, bool pause) {
  g.CallVirtual(XactEngine(holder), XactEngineSlots::kPause, *At<u32_be>(category) & 0xFFFF,
                pause ? 1u : 0u);
}

// AudioEngine::DoWork (sub_825828A8)
void EngineDoWork(Guest& g, AudioEngineHolder* holder) {
  g.CallVirtual(XactEngine(holder), XactEngineSlots::kDoWork);
}

// sub_82582C90: the cue's position, three floats as they are.
void SetCuePosition(CueHolder* holder, const SoundVector3* position) {
  holder->position.x.raw = position->x.raw;
  holder->position.y.raw = position->y.raw;
  holder->position.z.raw = position->z.raw;
}

// --- Sound ---

void SetSoundPosition(Guest& g, Sound* sound, uint32_t position) {
  SetCuePosition(sound->cue_holder.get(), At<SoundVector3>(position));
}

// Prepares the sound's cue in the bank (the cue's index as a halfword on the
// caller's frame).
void PrepareCue(Guest& g, Sound* sound, uint32_t bank, const StackFrame& frame) {
  guest::be<uint16_t>* index = At<guest::be<uint16_t>>(frame.Local(80));
  *index = uint16_t(int32_t(sound->cue));
  PrepareCueHolder(g, sound->cue_holder.get(), At<SoundBankHolder>(bank), index);
}

uint32_t SoundBankOf(Guest& g, Sound* sound, i32_be* slot) {
  return g.CallVirtual(At<void>(sound->source), SoundSourceSlots::kSoundBank, slot);
}

// Sound::Sound: the cue prepared in the slot's bank when there is one.
Sound* ConstructSound(Guest& g, Sound* sound, const i32_be* slot, const i32_be* cue,
                      uint32_t source) {
  StackFrame frame(g.ctx, 128);
  sound->source = source;
  const uint32_t holder = OperatorNew(g, CueHolder::kBytes);
  if (holder != 0) {
    ConstructCueHolder(At<CueHolder>(holder));
  }
  sound->cue_holder = At<CueHolder>(holder);
  sound->is_3d = 0;
  sound->replay = 0;
  sound->active = 0;
  sound->started = 0;
  sound->handle = 0;
  sound->slot = int32_t(*slot);
  sound->cue = int32_t(*cue);
  const uint32_t bank = g.CallVirtual(At<void>(sound->source), SoundSourceSlots::kSoundBank, slot);
  if (bank != 0) {
    PrepareCue(g, sound, bank, frame);
  }
  return sound;
}

void StopSound(Guest& g, Sound* sound) { StopCueHolder(g, sound->cue_holder.get()); }

bool SoundStopped(Guest& g, Sound* sound) { return !CueActive(g, sound->cue_holder.get()); }

// Sound::Update: plays a prepared sound that was started, applies its 3D,
// and plays a stopped sound again when it repeats.
void UpdateSound(Guest& g, Sound* sound) {
  StackFrame frame(g.ctx, 128);
  if (sound->started != 0 && CuePrepared(g, sound->cue_holder.get())) {
    sound->started = 0;
    PlayCueHolder(g, sound->cue_holder.get());
  }
  if (sound->is_3d != 0 && CueActive(g, sound->cue_holder.get())) {
    void* source = At<void>(sound->source);
    const uint32_t listener = g.CallVirtual(source, SoundSourceSlots::kListener);
    const uint32_t engine = g.CallVirtual(At<void>(sound->source), SoundSourceSlots::kEngine);
    Calculate3D(g, At<AudioEngineHolder>(engine), sound->cue_holder.get(), listener);
  }
  if (CueActive(g, sound->cue_holder.get())) {
    sound->active = 1;
    return;
  }
  if (sound->active != 0 && sound->replay != 0) {
    DestroyCue(g, sound->cue_holder.get());
    const uint32_t bank = SoundBankOf(g, sound, &sound->slot);
    if (bank != 0) {
      PrepareCue(g, sound, bank, frame);
      PlayCueHolder(g, sound->cue_holder.get());
    }
  }
  sound->active = 0;
}

// Destroys the cue and frees the holder at *holder.
void DeleteCueHolder(Guest& g, ptr<CueHolder>* holder) {
  CueHolder* object = holder->get();
  if (object != nullptr) {
    DestroyCue(g, object);
    OperatorDelete(g, AddressOf(object));
    *holder = nullptr;
  }
}

// Sound::~Sound: the cue destroyed, then again as its holder is freed.
void DestroySound(Guest& g, Sound* sound) {
  if (sound->cue_holder.get() != nullptr) {
    DestroyCue(g, sound->cue_holder.get());
    DeleteCueHolder(g, &sound->cue_holder);
  }
}

// Deletes the sound at *sound and clears it.
void DeleteSound(Guest& g, u32_be* sound) {
  Sound* object = At<Sound>(*sound);
  if (object != nullptr) {
    DestroySound(g, object);
    OperatorDelete(g, AddressOf(object));
    *sound = 0;
  }
}

// AudioManager::DeleteIfStopped (remove_if's predicate).
bool DeleteSoundIfStopped(Guest& g, uint32_t sound) {
  if (!SoundStopped(g, At<Sound>(sound))) {
    return false;
  }
  u32_be local = sound;
  DeleteSound(g, &local);
  return true;
}

// --- BankPair ---

bool BankPairLoading(const BankPair* pair) {
  return pair->wave_loaded == 0 || pair->sound_loaded == 0;
}

bool BankPairLoaded(const BankPair* pair) {
  return pair->wave_loaded == 1 && pair->sound_loaded == 1;
}

uint32_t BankPairCueIndex(Guest& g, BankPair* pair, uint32_t name) {
  return SoundBankHolderCueIndex(g, pair->sound_holder.get(), name) & 0xFFFF;
}

// BankPair::CanFree: released, and its sound bank no longer in use.
bool BankPairCanFree(Guest& g, BankPair* pair) {
  StackFrame frame(g.ctx, 96);
  if (pair->released == 0 || pair->sound_holder.get() == nullptr ||
      pair->sound_holder->bank == 0) {
    return false;
  }
  const uint32_t state = frame.Local(80);
  const int32_t result = int32_t(
      g.CallVirtual(At<void>(pair->sound_holder->bank), SoundBankSlots::kGetState, state));
  if (result < 0) {
    return false;
  }
  return (*At<u32_be>(state) & 1) == 0;
}

uint32_t EngineOf(Guest& g, BankPair* pair) {
  return g.CallVirtual(At<void>(pair->engine_source), EngineSourceSlots::kEngine);
}

// The archive's callbacks: the bank made from the bytes read.
void OnWaveBankRead(Guest& g, BankPair* pair) {
  const uint32_t engine = EngineOf(g, pair);
  CreateWaveBank(g, At<AudioEngineHolder>(engine), pair->wave_holder.get(), pair->wave_buffer,
                 pair->wave_size);
  pair->wave_loaded = 1;
}

void OnSoundBankRead(Guest& g, BankPair* pair) {
  const uint32_t engine = EngineOf(g, pair);
  CreateSoundBank(g, At<AudioEngineHolder>(engine), pair->sound_holder.get(), pair->sound_buffer,
                  pair->sound_size);
  pair->sound_loaded = 1;
}

// Slot 2's: the banks read into the fixed buffers.
void OnFixedWaveBankRead(Guest& g, BankPair* pair) {
  const uint32_t engine = EngineOf(g, pair);
  CreateWaveBankInPlace(g, At<AudioEngineHolder>(engine), pair->wave_holder.get(), pair->wave_size);
  pair->wave_loaded = 1;
}

void OnFixedSoundBankRead(Guest& g, BankPair* pair) {
  const uint32_t engine = EngineOf(g, pair);
  CreateSoundBankInPlace(g, At<AudioEngineHolder>(engine), pair->sound_holder.get(),
                         pair->sound_size);
  pair->sound_loaded = 1;
}

uint32_t ArchiveSize(Guest& g, uint32_t id) { return ArchiveAssetSize(id); }

void ArchiveRead(Guest& g, uint32_t id, uint32_t buffer, uint32_t callback, BankPair* pair) {
  ArchiveLoad(g, id, buffer, callback, AddressOf(pair), 0u, 0u);
}

// The archive reads in 2 KB sectors.
uint32_t SectorRounded(uint32_t bytes) { return (bytes + 2047) & ~2047u; }

// BankPair::Load: the holders made and both banks' reads started; slot 2
// reads into its fixed buffers, the others into new ones.
void LoadBankPair(Guest& g, BankPair* pair) {
  StackFrame frame(g.ctx, 128);
  pair->wave_loaded = 0;
  pair->sound_loaded = 0;
  const bool fixed = pair->slot == BankPair::kFixedSlot;

  const uint32_t wave_holder = OperatorNew(g, sizeof(WaveBankHolder));
  if (wave_holder != 0) {
    ConstructWaveBankHolder(At<WaveBankHolder>(wave_holder));
  }
  pair->wave_holder = At<WaveBankHolder>(wave_holder);
  const uint32_t sound_holder = OperatorNew(g, sizeof(SoundBankHolder));
  if (sound_holder != 0) {
    ConstructSoundBankHolder(At<SoundBankHolder>(sound_holder));
  }
  pair->sound_holder = At<SoundBankHolder>(sound_holder);
  if (fixed) {
    pair->wave_holder->buffer = *At<u32_be>(kFixedWaveBuffer);
    pair->sound_holder->buffer = *At<u32_be>(kFixedSoundBuffer);
  }

  const uint32_t file = frame.Local(80);
  GameFileConstruct(file);
  if (!fixed) {
    if (pair->keep_wave == 0) {
      pair->wave_size = ArchiveSize(g, pair->wave_id);
      const uint32_t bytes = SectorRounded(ArchiveSize(g, pair->wave_id));
      const uint32_t buffer = memory::AllocatePhysical(g, bytes, -1, 0, 4);  // XPhysicalAlloc
      pair->wave_buffer = buffer;
      ArchiveRead(g, pair->wave_id, buffer, kWaveRead, pair);
    }
    pair->sound_size = ArchiveSize(g, pair->sound_id);
    const uint32_t bytes = SectorRounded(ArchiveSize(g, pair->sound_id));
    const uint32_t buffer = memory::OperatorNewArray(g, bytes);  // operator new[]
    pair->sound_buffer = buffer;
    ArchiveRead(g, pair->sound_id, buffer, kSoundRead, pair);
  } else {
    pair->wave_size = ArchiveSize(g, pair->wave_id);
    ArchiveRead(g, pair->wave_id, pair->wave_holder->buffer, kFixedWaveRead, pair);
    pair->sound_size = ArchiveSize(g, pair->sound_id);
    ArchiveRead(g, pair->sound_id, pair->sound_holder->buffer, kFixedSoundRead, pair);
  }
  GameFileDestruct(file);  // GameFile::~GameFile
}

// Destroys the holder at *holder (WaveBankHolder::~WaveBankHolder) and frees it.
void DeleteWaveHolder(Guest& g, ptr<WaveBankHolder>* holder) {
  WaveBankHolder* object = holder->get();
  if (object != nullptr) {
    DestroyWaveBankHolder(g, object);
    OperatorDelete(g, AddressOf(object));
    *holder = nullptr;
  }
}

// The sound bank holder's destructor is empty.
void DeleteSoundHolder(Guest& g, ptr<SoundBankHolder>* holder) {
  SoundBankHolder* object = holder->get();
  if (object != nullptr) {
    OperatorDelete(g, AddressOf(object));
    *holder = nullptr;
  }
}

// BankPair::~BankPair: both XACT banks destroyed, the buffers freed (not
// slot 2's fixed ones), the holders and the name freed, the job's vtables
// back to its bases'.
void DestroyBankPair(Guest& g, BankPair* pair) {
  const bool fixed = pair->slot == BankPair::kFixedSlot;
  if (pair->wave_holder->bank != 0) {
    g.CallVirtual(At<void>(pair->wave_holder->bank), WaveBankSlots::kDestroy);
    pair->wave_holder->bank = 0;
  }
  if (!fixed && pair->wave_holder->buffer != 0) {
    memory::FreePhysical(uint32_t(pair->wave_holder->buffer));  // XPhysicalFree
    pair->wave_holder->buffer = 0;
  }
  if (pair->sound_holder->bank != 0) {
    g.CallVirtual(At<void>(pair->sound_holder->bank), SoundBankSlots::kDestroy);
    pair->sound_holder->bank = 0;
  }
  if (!fixed) {
    SoundBankHolder* holder = pair->sound_holder.get();
    if (holder->buffer != 0) {
      OperatorDelete(g, holder->buffer);
      holder->buffer = 0;
    }
  }
  DeleteWaveHolder(g, &pair->wave_holder);
  DeleteSoundHolder(g, &pair->sound_holder);
  StringTidy(g, &pair->name, true, 0);
  pair->delegate.vtable = Delegate::kBaseVtable;
  pair->job.second_vtable = kJobSecondBaseVtable;
  pair->job.second_vtable = kJobSecondRootVtable;
  pair->job.vtable = kJobBaseVtable;
}

// BankPair::BankPair: then its banks' reads started.
BankPair* ConstructBankPair(Guest& g, BankPair* pair, uint32_t name, const uint8_t* keep_wave,
                            uint32_t engine_source, int32_t slot, uint32_t wave_id,
                            uint32_t sound_id) {
  pair->job.second_vtable = kJobSecondRootVtable;
  pair->job.unknown_8 = 0;
  pair->job.state = 0;
  pair->job.unknown_16 = 0;
  pair->job.unknown_17 = 1;
  pair->job.unknown_18 = 0;
  pair->job.vtable = PoolJob::kVtable;
  pair->job.second_vtable = PoolJob::kSecondVtable;
  pair->delegate.vtable = Delegate::kVtable;
  pair->delegate.object = 0;
  pair->delegate.function = 0;
  pair->engine_source = engine_source;
  game::ConstructString(g, &pair->name, At<char>(name));  // std::string::string
  pair->released = 0;
  pair->wave_holder = nullptr;
  pair->sound_holder = nullptr;
  pair->slot = slot;
  pair->keep_wave = *keep_wave;
  pair->wave_id = wave_id;
  pair->sound_id = sound_id;
  LoadBankPair(g, pair);
  return pair;
}

// Destroys and frees the pair at *pair, and clears it.
void DeleteBankPair(Guest& g, u32_be* pair) {
  BankPair* object = At<BankPair>(*pair);
  if (object != nullptr) {
    DestroyBankPair(g, object);
    OperatorDelete(g, AddressOf(object));
    *pair = 0;
  }
}

// --- AudioManager ---

// A bank slot's pair, or null.
BankPair* SlotPair(AudioManager* manager, uint32_t slot) {
  return At<BankPair>(BankSlotAt(manager->banks, slot));
}

uint32_t SlotIndex(const i32_be* slot) { return uint32_t(int32_t(*slot)); }

// Walks a list of sounds; `fn` may not erase the node it's given.
template <typename Fn>
void ForEachSound(PtrList* list, Fn fn) {
  PtrListNode* head = list->head.get();
  for (PtrListNode* node = head->next.get(); node != head; node = node->next.get()) {
    fn(At<Sound>(node->value));
  }
}

bool AnyBankLoading(AudioManager* manager) {
  for (uint32_t i = 0; i < BankSlotCount(manager->banks); i++) {
    BankPair* pair = SlotPair(manager, i);
    if (pair != nullptr && BankPairLoading(pair)) {
      return true;
    }
  }
  return false;
}

int32_t FindFreeBankSlot(AudioManager* manager, uint32_t first) {
  for (uint32_t i = first; i < BankSlotCount(manager->banks); i++) {
    if (BankSlotAt(manager->banks, i) == 0) {
      return int32_t(i);
    }
  }
  return -1;
}

int32_t FindBank(Guest& g, AudioManager* manager, uint32_t name) {
  for (uint32_t i = 0; i < BankSlotCount(manager->banks); i++) {
    BankPair* pair = SlotPair(manager, i);
    if (pair != nullptr && game::StringEquals(g, &pair->name, At<char>(name))) {
      return int32_t(i);
    }
  }
  return -1;
}

// AudioManager::Load: a new pair in an empty slot.
void LoadBank(Guest& g, AudioManager* manager, const i32_be* slot, uint32_t name,
              const uint8_t* keep_wave, const u32_be* wave_id, const u32_be* sound_id) {
  if (SlotPair(manager, SlotIndex(slot)) != nullptr) {
    return;
  }
  const uint32_t pair = OperatorNew(g, BankPair::kBytes);
  if (pair != 0) {
    ConstructBankPair(g, At<BankPair>(pair), name, keep_wave, manager->EngineSource(), *slot,
                      *wave_id, *sound_id);
  }
  BankSlotAt(manager->banks, SlotIndex(slot)) = pair;
}

int32_t CueIndex(Guest& g, AudioManager* manager, const i32_be* slot, uint32_t name) {
  StackFrame frame(g.ctx, 128);  // The original's, under which CanFree's sits.
  BankPair* pair = SlotPair(manager, SlotIndex(slot));
  if (pair == nullptr || BankPairCanFree(g, pair)) {
    return -1;
  }
  const uint32_t index = BankPairCueIndex(g, SlotPair(manager, SlotIndex(slot)), name);
  return index != 0xFFFF ? int32_t(index) : -1;
}

void FreeReleasedBanks(Guest& g, AudioManager* manager) {
  StackFrame frame(g.ctx, 112);
  for (uint32_t i = 0; i < BankSlotCount(manager->banks); i++) {
    BankPair* pair = SlotPair(manager, i);
    if (pair != nullptr && BankPairCanFree(g, pair)) {
      DeleteBankPair(g, &BankSlotAt(manager->banks, i));
    }
  }
}

// Every slot's pair deleted (its state asked first, the answer unused).
void DeleteAllBanks(Guest& g, AudioManager* manager) {
  StackFrame frame(g.ctx, 112);
  const uint32_t count = BankSlotCount(manager->banks);
  for (uint32_t i = 0; i < count; i++) {
    if (BankSlotAt(manager->banks, i) != 0) {
      BankPairCanFree(g, SlotPair(manager, i));
      DeleteBankPair(g, &BankSlotAt(manager->banks, i));
    }
  }
}

// std::list::remove_if over a list of sounds.
template <typename Predicate>
void RemoveSoundsIf(Guest& g, PtrList* list, Predicate predicate) {
  StackFrame frame(g.ctx, 144);
  PtrListIterator* next = At<PtrListIterator>(frame.Local(88));
  PtrListNode* head = list->head.get();
  PtrListNode* node = head->next.get();
  while (node != head) {
    if (predicate(uint32_t(node->value))) {
      PtrListIterator where;
      where.list = list;
      where.node = node;
      PtrListErase(g, next, list, where);  // PtrList::Erase
      node = next->node.get();
    } else {
      node = node->next.get();
    }
  }
}

void RemoveStoppedSounds(Guest& g, AudioManager* manager) {
  RemoveSoundsIf(g, &manager->sounds,
                 [&](uint32_t sound) { return DeleteSoundIfStopped(g, sound); });
}

void StopBank(Guest& g, AudioManager* manager, const i32_be* slot) {
  ForEachSound(&manager->sounds, [&](Sound* sound) {
    if (sound->slot == *slot) {
      StopSound(g, sound);
    }
  });
}

void StopCue(Guest& g, AudioManager* manager, const i32_be* slot, const i32_be* cue) {
  ForEachSound(&manager->sounds, [&](Sound* sound) {
    if (sound->slot == *slot && sound->cue == *cue) {
      StopSound(g, sound);
    }
  });
}

// Whether a sound of the cue is in the list (stopped or not).
bool CuePlaying(AudioManager* manager, const i32_be* slot, const i32_be* cue) {
  PtrListNode* head = manager->sounds.head.get();
  for (PtrListNode* node = head->next.get(); node != head; node = node->next.get()) {
    const Sound* sound = At<Sound>(node->value);
    if (sound->slot == *slot && sound->cue == *cue) {
      return true;
    }
  }
  return false;
}

void ClearList(Guest& g, PtrList* list) { ListClear(g, list); }  // List::Clear

// Every handle sound deleted, the list emptied.
void ClearHandles(Guest& g, AudioManager* manager) {
  PtrListNode* head = manager->handles.head.get();
  for (PtrListNode* node = head->next.get(); node != head; node = node->next.get()) {
    DeleteSound(g, &node->value);
  }
  ClearList(g, &manager->handles);
}

Sound* FindHandle(AudioManager* manager, const u32_be* handle) {
  PtrListNode* head = manager->handles.head.get();
  for (PtrListNode* node = head->next.get(); node != head; node = node->next.get()) {
    Sound* sound = At<Sound>(node->value);
    if (sound->handle == *handle) {
      return sound;
    }
  }
  return nullptr;
}

void RemoveHandle(Guest& g, AudioManager* manager, const u32_be* handle) {
  u32_be sound = AddressOf(FindHandle(manager, handle));
  if (sound != 0) {
    PtrListRemove(g, &manager->handles, &sound);
    DeleteSound(g, &sound);
  }
}

// Every one-shot deleted, the list emptied.
void DeleteAllSounds(Guest& g, AudioManager* manager) {
  PtrListNode* head = manager->sounds.head.get();
  for (PtrListNode* node = head->next.get(); node != head; node = node->next.get()) {
    u32_be sound = node->value;
    DeleteSound(g, &sound);
  }
  ClearList(g, &manager->sounds);
}

// The tick handler: XACT's work, the settings job finished, released banks
// freed (twice), every one-shot updated and the stopped ones dropped.
void UpdateManager(Guest& g, AudioManager* manager) {
  EngineDoWork(g, EngineOf(manager));
  if (manager->settings_job.job.state == 3) {
    game::app::WaitForJob(g, At<game::app::PoolJob>(guest::AddressOf(&manager->settings_job)));  // PoolJob::Finish
  }
  FreeReleasedBanks(g, manager);
  FreeReleasedBanks(g, manager);
  ForEachSound(&manager->sounds, [&](Sound* sound) { UpdateSound(g, sound); });
  RemoveStoppedSounds(g, manager);
}

// The app event listener: 5 (tear down) drops every sound and bank, 6 (shut
// down) takes the manager's handlers off the app.
void OnAppEvent(Guest& g, AudioManager* manager, uint32_t app_interface, const i32_be* event) {
  StackFrame frame(g.ctx, 128);
  constexpr uint32_t kRemoveAlwaysHandler = 6;
  if (*event == 6) {
    void* app = At<void>(app_interface);
    u32_be* keys = At<u32_be>(frame.Local(80));
    keys[0] = 7;
    g.CallVirtual(app, app::AppInterfaceSlot::kRemoveHandler, &keys[0]);
    keys[1] = 1;
    g.CallVirtual(app, app::AppInterfaceSlot::kRemoveToggledHandler, &keys[1]);
    keys[2] = 6;
    g.CallVirtual(app, kRemoveAlwaysHandler, &keys[2]);
    keys[3] = 8;
    g.CallVirtual(app, app::AppInterfaceSlot::kRemoveListener, &keys[3]);
  } else if (*event == 5) {
    DeleteAllSounds(g, manager);
    g.CallVirtual(manager, AudioManagerSlots::kClearHandles);
    DeleteAllBanks(g, manager);
  }
}

// The worker pool job: the global settings file (data\audio\<name>.xgs)
// read and the XACT engine made from it; the Music category at full volume.
void LoadSettings(Guest& g, AudioManager* manager) {
  StackFrame frame(g.ctx, 384);
  const uint32_t path = frame.Local(112);
  const uint32_t file = frame.Local(96);
  const uint32_t flag = frame.Local(80);
  crt::Sprintf(g, path, kSettingsPath, manager->name.Text());  // sprintf
  GameFileConstruct(file);
  *At<uint8_t>(flag) = 0;
  if ((GameFileOpenRead(g, file, path, flag) & 0xFF) != 0) {
    CreateEngine(g, EngineOf(manager), file);
    FileClose(g, file);
    i32_be* category = At<i32_be>(frame.Local(84));
    *category =
        int32_t(g.CallVirtual(manager, AudioManagerSlots::kGetCategory, kMusicCategoryName));
    if (*category != -1) {
      f32_be* volume = At<f32_be>(frame.Local(88));
      *volume = 1.0f;
      g.CallVirtual(manager, AudioManagerSlots::kSetCategoryVolume, category, volume);
    }
  }
  GameFileDestruct(file);  // GameFile::~GameFile
}

// Throws std::length_error("vector<T> too long").
void ThrowVectorTooLong(Guest& g) {
  StackFrame frame(g.ctx, 160);
  const uint32_t message = frame.Local(80);
  const uint32_t error = frame.Local(112);
  game::ConstructString(g, At<game::String>(message), At<char>(kVectorTooLong));  // std::string::string
  game::LogicError* made = game::ConstructRangeError(g, At<game::LogicError>(error),
                                                     At<game::String>(message));  // std::logic_error::logic_error
  game::RaiseException(g, &made->base);  // exception::_Raise, of the error the constructor returned
  *At<u32_be>(error) = kLengthErrorVtable;
  game::DestroyLogicError(g, At<game::LogicError>(error));  // throw
  StringTidy(g, At<String>(message), true, 0);
}

// WordVector::Fill: `count` copies of *value. Returns whether any.
bool FillBankSlots(Guest& g, BankSlots* slots, uint32_t count, const u32_be* value) {
  if (!memory::AllocateWords(g, slots, count)) {  // WordVector::Allocate
    return false;
  }
  const uint32_t first = slots->first.address;
  for (uint32_t i = 0; i < count; i++) {
    *At<u32_be>(first + i * 4) = *value;
  }
  slots->last.address = first + count * 4;
  return true;
}

void ResetSettingsJob(PoolJob* job) {
  job->unknown_8 = 0;
  job->state = 0;
  job->unknown_16 = 0;
  job->unknown_17 = 1;
  job->unknown_18 = 0;
}

// AudioManager::AudioManager: the XLAudio engine (XAudio and X3DAudio; its
// constructor is empty), the listener, the bank slots, the lists, the name;
// the settings load queued on the worker pool; DoWork, the update and the
// app event listener on the app. The settings job's result word is the
// frame word at 180, which the original never writes.
AudioManager* ConstructAudioManager(Guest& g, AudioManager* manager, uint32_t app_parts,
                                    uint32_t name, uint32_t slot_count) {
  StackFrame frame(g.ctx, 256);
  manager->engine_source_vtable = AudioManager::kInterfaceBaseVtable;
  manager->sound_source_vtable = AudioManager::kInterfaceBaseVtable;
  manager->vtable = AudioManager::kVtable;
  manager->engine_source_vtable = AudioManager::kEngineSourceVtable;
  manager->sound_source_vtable = AudioManager::kSoundSourceVtable;
  manager->app_parts = app_parts;
  ConstructListener(&manager->listener);
  u32_be* zero = At<u32_be>(frame.Local(80));
  *zero = 0;
  FillBankSlots(g, &manager->banks, slot_count, zero);
  PtrListConstruct(g, &manager->sounds);
  PtrListConstruct(g, &manager->handles);
  manager->next_handle = 1;
  game::ConstructString(g, &manager->name, At<char>(name));  // std::string::string

  AudioSettingsJob& settings = manager->settings_job;
  settings.job.second_vtable = kJobSecondRootVtable;
  ResetSettingsJob(&settings.job);
  settings.job.vtable = PoolJob::kVtable;
  settings.job.second_vtable = PoolJob::kSecondVtable;
  settings.delegate = {MemberDelegate::kVtable, 0, 0, 0};
  InitAudio(g);
  Start3D(g, EngineOf(manager));
  ResetSettingsJob(&settings.job);
  settings.job.result = *At<u32_be>(frame.Local(180));
  settings.delegate.object = AddressOf(manager);
  settings.delegate.function = kLoadSettings;
  settings.delegate.adjustment = 0;
  const uint32_t pool = g.CallVirtual(At<void>(manager->app_parts), AppPartsSlots::kWorkerPool);
  g.CallVirtual(At<void>(pool), WorkerPoolSlots::kQueue, &settings, 0u);

  // Each handler's delegate is left with its base's vtable once added.
  u32_be* key = At<u32_be>(frame.Local(80));
  MemberDelegate* empty = At<MemberDelegate>(frame.Local(96));
  MemberDelegate* do_work = At<MemberDelegate>(frame.Local(112));
  MemberDelegate* update = At<MemberDelegate>(frame.Local(128));
  MemberDelegate* on_event = At<MemberDelegate>(frame.Local(144));
  *empty = {MemberDelegate::kVtable, AddressOf(manager), kEmptyHandler, 0};
  *key = 7;
  uint32_t app = g.CallVirtual(At<void>(manager->app_parts), AppPartsSlots::kInterface);
  g.CallVirtual(At<void>(app), app::AppInterfaceSlot::kAddHandler, key, empty);

  *do_work = {MemberDelegate::kVtable, AddressOf(manager), kDoWorkHandler, 0};
  empty->vtable = MemberDelegate::kBaseVtable;
  *key = 1;
  app = g.CallVirtual(At<void>(manager->app_parts), AppPartsSlots::kInterface);
  g.CallVirtual(At<void>(app), app::AppInterfaceSlot::kAddToggledHandler, key, do_work);

  *update = {MemberDelegate::kVtable, AddressOf(manager), kUpdateHandler, 0};
  do_work->vtable = MemberDelegate::kBaseVtable;
  *key = 6;
  app = g.CallVirtual(At<void>(manager->app_parts), AppPartsSlots::kInterface);
  g.CallVirtual(At<void>(app), app::AppInterfaceSlot::kAddAlwaysHandler, key, update);

  *on_event = {MemberDelegate::kVtable, AddressOf(manager), kAppEventHandler, 0};
  update->vtable = MemberDelegate::kBaseVtable;
  *key = 8;
  app = g.CallVirtual(At<void>(manager->app_parts), AppPartsSlots::kInterface);
  g.CallVirtual(At<void>(app), app::AppInterfaceSlot::kAddListener, key, on_event);

  for (uint32_t i = 0; i < BankSlotCount(manager->banks); i++) {
    BankSlotAt(manager->banks, i) = 0;
  }
  return manager;
}

// AudioManager::~AudioManager: every sound and bank dropped, the engine shut
// down, the settings job's vtables back to its bases', the name, lists and
// slots freed, the interfaces' vtables back to the bases'. (The engine's
// destructor is empty.)
void DestroyAudioManager(Guest& g, AudioManager* manager) {
  manager->vtable = AudioManager::kVtable;
  manager->engine_source_vtable = AudioManager::kEngineSourceVtable;
  manager->sound_source_vtable = AudioManager::kSoundSourceVtable;
  DeleteAllSounds(g, manager);
  DeleteAllBanks(g, manager);
  ShutDownEngine(g, EngineOf(manager));
  AudioSettingsJob& settings = manager->settings_job;
  settings.delegate.vtable = Delegate::kBaseVtable;
  settings.job.second_vtable = kJobSecondBaseVtable;
  settings.job.second_vtable = kJobSecondRootVtable;
  settings.job.vtable = kJobBaseVtable;
  StringTidy(g, &manager->name, true, 0);
  ClearList(g, &manager->handles);
  OperatorDelete(g, manager->handles.head.address);
  manager->handles.head = nullptr;
  ClearList(g, &manager->sounds);
  OperatorDelete(g, manager->sounds.head.address);
  manager->sounds.head = nullptr;
  if (manager->banks.first.address != 0) {
    OperatorDelete(g, manager->banks.first.address);
  }
  manager->banks.first = nullptr;
  manager->banks.last = nullptr;
  manager->banks.end = nullptr;
  manager->sound_source_vtable = AudioManager::kInterfaceBaseVtable;
  manager->engine_source_vtable = AudioManager::kInterfaceBaseVtable;
  manager->vtable = AudioManager::kBaseVtable;
}

uint32_t DeleteAudioManager(Guest& g, AudioManager* manager, uint32_t flags) {
  DestroyAudioManager(g, manager);
  if ((flags & 1) != 0) {
    OperatorDelete(g, AddressOf(manager));
  }
  return AddressOf(manager);
}

// AudioManager::PlayCue (wrapped by subtick): r6 the position, r7 the
// volume (unused), r8 the 3D flag's address.
uint32_t PlayCue(Guest& g, AudioManager* manager, uint32_t slot, uint32_t cue, uint32_t position,
                 uint32_t volume, uint32_t is_3d) {
  return subtick::PerFrameLogic_PlayCue(g, AddressOf(manager), slot, cue, position, volume, is_3d);
}

// AudioManager::PlayCue's body (sub_821196D0): a one-shot sound of the
// slot's cue at `position`, started and kept in the manager's list. Nothing
// when the slot or cue is negative or the slot empty. The original's range
// check on the slot (a trap) is not kept; its call to an empty volume
// setter (sub_821611F0) is left out.
void StartCue(Guest& g, AudioManager* manager, const i32_be* slot, const i32_be* cue,
              uint32_t position, const uint8_t* is_3d) {
  StackFrame frame(g.ctx, 160);
  if (*slot < 0 || *cue < 0 || SlotPair(manager, SlotIndex(slot)) == nullptr) {
    return;
  }
  const uint32_t address = OperatorNew(g, Sound::kBytes);
  if (address != 0) {
    ConstructSound(g, At<Sound>(address), slot, cue, manager->SoundSource());
  }
  Sound* sound = At<Sound>(address);
  sound->is_3d = *is_3d;
  SetSoundPosition(g, sound, position);
  UpdateSound(g, sound);
  sound->started = 1;
  PtrListInsert(g, &manager->sounds, manager->sounds.head.get(), address);
}

// AudioManager::PlayHandle: a sound at the origin, kept with the next handle
// (returned), or -1 when the slot or cue is out of range or the slot empty.
// (The sound's velocity setter, given 1.0, is empty.)
int32_t PlayHandle(Guest& g, AudioManager* manager, const i32_be* slot, const i32_be* cue) {
  StackFrame frame(g.ctx, 160);
  if (*slot < 0 || *cue < 0 || SlotPair(manager, SlotIndex(slot)) == nullptr) {
    return -1;
  }
  const uint32_t address = OperatorNew(g, Sound::kBytes);
  if (address != 0) {
    ConstructSound(g, At<Sound>(address), slot, cue, manager->SoundSource());
  }
  Sound* sound = At<Sound>(address);
  sound->is_3d = 0;
  f32_be* position = At<f32_be>(frame.Local(96));
  position[0] = 0.0f;
  position[1] = 0.0f;
  position[2] = 0.0f;
  position[3] = 1.0f;
  SetSoundPosition(g, sound, frame.Local(96));
  sound->handle = manager->next_handle;
  UpdateSound(g, sound);
  PtrListInsert(g, &manager->handles, manager->handles.head.get(), address);
  const uint32_t handle = manager->next_handle;
  manager->next_handle = handle + 1;
  return int32_t(handle);
}

}  // namespace
}  // namespace game

using namespace game;
using guest::AddressOf;
using guest::At;
using guest::Guest;

#define SBX_SOUND_FALLBACK(name)   \
  GUEST_FUNC_PROLOGUE();           \
  Guest g(ctx, base);

// --- XLAudio's holders (constructors return r3) ---

void game::SoundBankHolderConstruct(SoundBankHolder* holder) { ConstructSoundBankHolder(holder); }

extern "C" GUEST_FUNC(sub_82105B48) {  // SoundBankHolder::SoundBankHolder
  SBX_SOUND_FALLBACK(sub_82105B48)
  SoundBankHolderConstruct(At<SoundBankHolder>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82582B00) {  // WaveBankHolder::WaveBankHolder
  SBX_SOUND_FALLBACK(sub_82582B00)
  ConstructWaveBankHolder(At<WaveBankHolder>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_825820C8) {  // CueHolder::CueHolder
  SBX_SOUND_FALLBACK(sub_825820C8)
  ConstructCueHolder(At<CueHolder>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82582B60) {  // AudioListener::AudioListener
  SBX_SOUND_FALLBACK(sub_82582B60)
  ConstructListener(At<AudioListener>(ctx.r3.u32));
}

// --- Sound (r3 the sound) ---

void game::AudioManagerPlayCue(Guest& g, AudioManager* manager, const i32_be* slot,
                               const i32_be* cue, uint32_t position, const uint8_t* is_3d) {
  StartCue(g, manager, slot, cue, position, is_3d);
}

// Sound::Sound: r4 the slot's address, r5 the cue's, r6 the sound source.
extern "C" GUEST_FUNC(sub_821174B0) {
  SBX_SOUND_FALLBACK(sub_821174B0)
  ctx.r3.u64 = AddressOf(ConstructSound(g, At<Sound>(ctx.r3.u32), At<i32_be>(ctx.r4.u32),
                                        At<i32_be>(ctx.r5.u32), ctx.r6.u32));
}

// Sound::Start: returns the sound.
extern "C" GUEST_FUNC(sub_82117558) {
  SBX_SOUND_FALLBACK(sub_82117558)
  At<Sound>(ctx.r3.u32)->started = 1;
}

extern "C" GUEST_FUNC(sub_82117568) {  // Sound::Stop
  SBX_SOUND_FALLBACK(sub_82117568)
  StopSound(g, At<Sound>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82117570) {  // Sound::IsStopped
  SBX_SOUND_FALLBACK(sub_82117570)
  ctx.r3.u64 = SoundStopped(g, At<Sound>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_821175A0) {  // Sound::Update
  SBX_SOUND_FALLBACK(sub_821175A0)
  UpdateSound(g, At<Sound>(ctx.r3.u32));
}

// Sound::SetHandle: r4 the handle's address.
extern "C" GUEST_FUNC(sub_821176B8) {
  SBX_SOUND_FALLBACK(sub_821176B8)
  At<Sound>(ctx.r3.u32)->handle = *At<u32_be>(ctx.r4.u32);
}

// Sound::SetPosition: r4 the position's address.
extern "C" GUEST_FUNC(sub_821176C8) {
  SBX_SOUND_FALLBACK(sub_821176C8)
  Sound* sound = At<Sound>(ctx.r3.u32);
  SetSoundPosition(g, sound, ctx.r4.u32);
  ctx.r3.u64 = AddressOf(sound->cue_holder.get());  // As the original's last call leaves it.
}

// Sound::Set3D: r4 the flag's address. Returns the sound.
extern "C" GUEST_FUNC(sub_821176D0) {
  SBX_SOUND_FALLBACK(sub_821176D0)
  At<Sound>(ctx.r3.u32)->is_3d = *At<uint8_t>(ctx.r4.u32);
}

// Sound::IsCue, HasHandle, IsBank: r4 the value's address.
extern "C" GUEST_FUNC(sub_821176E0) {
  SBX_SOUND_FALLBACK(sub_821176E0)
  ctx.r3.u64 = At<Sound>(ctx.r3.u32)->cue == *At<i32_be>(ctx.r4.u32) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82117700) {
  SBX_SOUND_FALLBACK(sub_82117700)
  ctx.r3.u64 = At<Sound>(ctx.r3.u32)->handle == *At<u32_be>(ctx.r4.u32) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82117720) {
  SBX_SOUND_FALLBACK(sub_82117720)
  ctx.r3.u64 = At<Sound>(ctx.r3.u32)->slot == *At<i32_be>(ctx.r4.u32) ? 1 : 0;
}

// CueHolder delete: r3 the holder's address.
extern "C" GUEST_FUNC(sub_82117740) {
  SBX_SOUND_FALLBACK(sub_82117740)
  DeleteCueHolder(g, At<ptr<CueHolder>>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82117798) {  // Sound::~Sound
  SBX_SOUND_FALLBACK(sub_82117798)
  DestroySound(g, At<Sound>(ctx.r3.u32));
}

// --- BankPair (r3 the pair) ---

extern "C" GUEST_FUNC(sub_821177D8) {  // BankPair::IsLoading
  SBX_SOUND_FALLBACK(sub_821177D8)
  ctx.r3.u64 = BankPairLoading(At<BankPair>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82117800) {  // BankPair::IsLoaded
  SBX_SOUND_FALLBACK(sub_82117800)
  ctx.r3.u64 = BankPairLoaded(At<BankPair>(ctx.r3.u32)) ? 1 : 0;
}

// BankPair::GetCueIndex: r4 the cue's name.
extern "C" GUEST_FUNC(sub_82117828) {
  SBX_SOUND_FALLBACK(sub_82117828)
  ctx.r3.u64 = BankPairCueIndex(g, At<BankPair>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82117850) {  // BankPair::CanFree
  SBX_SOUND_FALLBACK(sub_82117850)
  ctx.r3.u64 = BankPairCanFree(g, At<BankPair>(ctx.r3.u32)) ? 1 : 0;
}

// BankPair::Release: returns the pair.
extern "C" GUEST_FUNC(sub_821178C8) {
  SBX_SOUND_FALLBACK(sub_821178C8)
  At<BankPair>(ctx.r3.u32)->released = 1;
}

extern "C" GUEST_FUNC(sub_821178D8) {  // BankPair::SoundBank (the holder)
  SBX_SOUND_FALLBACK(sub_821178D8)
  ctx.r3.u64 = At<BankPair>(ctx.r3.u32)->sound_holder.address;
}

// The archive's read callbacks: r6 the pair.
extern "C" GUEST_FUNC(sub_821178E0) {
  SBX_SOUND_FALLBACK(sub_821178E0)
  OnWaveBankRead(g, At<BankPair>(ctx.r6.u32));
}

extern "C" GUEST_FUNC(sub_82117938) {
  SBX_SOUND_FALLBACK(sub_82117938)
  OnSoundBankRead(g, At<BankPair>(ctx.r6.u32));
}

extern "C" GUEST_FUNC(sub_82117990) {
  SBX_SOUND_FALLBACK(sub_82117990)
  OnFixedWaveBankRead(g, At<BankPair>(ctx.r6.u32));
}

extern "C" GUEST_FUNC(sub_821179E0) {
  SBX_SOUND_FALLBACK(sub_821179E0)
  OnFixedSoundBankRead(g, At<BankPair>(ctx.r6.u32));
}

extern "C" GUEST_FUNC(sub_82117A30) {  // BankPair::Load
  SBX_SOUND_FALLBACK(sub_82117A30)
  LoadBankPair(g, At<BankPair>(ctx.r3.u32));
}

// The holders' deletes: r3 the holder's address.
extern "C" GUEST_FUNC(sub_82117C40) {
  SBX_SOUND_FALLBACK(sub_82117C40)
  DeleteWaveHolder(g, At<ptr<WaveBankHolder>>(ctx.r3.u32));
}

void game::SoundBankHolderDelete(Guest& g, ptr<SoundBankHolder>* holder) {
  DeleteSoundHolder(g, holder);
}

extern "C" GUEST_FUNC(sub_82117C98) {
  SBX_SOUND_FALLBACK(sub_82117C98)
  SoundBankHolderDelete(g, At<ptr<SoundBankHolder>>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82117CF0) {  // BankPair::~BankPair
  SBX_SOUND_FALLBACK(sub_82117CF0)
  DestroyBankPair(g, At<BankPair>(ctx.r3.u32));
}

// BankPair::HasName: r4 the name.
extern "C" GUEST_FUNC(sub_82117E68) {
  SBX_SOUND_FALLBACK(sub_82117E68)
  ctx.r3.u64 = game::StringEquals(g, &At<BankPair>(ctx.r3.u32)->name, At<char>(ctx.r4.u32));
}

// BankPair::BankPair: r4 the name, r5 the keep-wave flag's address, r6 the
// engine source, r7 the slot, r8 and r9 the wave and sound banks' ids.
extern "C" GUEST_FUNC(sub_82117E70) {
  SBX_SOUND_FALLBACK(sub_82117E70)
  ctx.r3.u64 = AddressOf(ConstructBankPair(g, At<BankPair>(ctx.r3.u32), ctx.r4.u32,
                                           At<uint8_t>(ctx.r5.u32), ctx.r6.u32,
                                           int32_t(ctx.r7.u32), ctx.r8.u32, ctx.r9.u32));
}

// --- AudioManager (r3 the manager) ---

// The base's deleting destructor: r4 the flags. Returns the object.
extern "C" GUEST_FUNC(sub_82117F28) {
  SBX_SOUND_FALLBACK(sub_82117F28)
  const uint32_t object = ctx.r3.u32;
  *At<u32_be>(object) = AudioManager::kBaseVtable;
  if ((ctx.r4.u32 & 1) != 0) {
    OperatorDelete(g, object);
  }
  ctx.r3.u64 = object;
}

// The listener's setters: r4 (and r5) the vectors. Each returns the listener.
extern "C" GUEST_FUNC(sub_82117F70) {  // AudioManager::SetListenerPosition
  SBX_SOUND_FALLBACK(sub_82117F70)
  AudioListener* listener = &At<AudioManager>(ctx.r3.u32)->listener;
  listener->position = *At<SoundVector3>(ctx.r4.u32);
  ctx.r3.u64 = AddressOf(listener);
}

extern "C" GUEST_FUNC(sub_82117F78) {  // AudioManager::SetListenerOrientation
  SBX_SOUND_FALLBACK(sub_82117F78)
  AudioListener* listener = &At<AudioManager>(ctx.r3.u32)->listener;
  listener->front = *At<SoundVector3>(ctx.r4.u32);
  listener->top = *At<SoundVector3>(ctx.r5.u32);
  ctx.r3.u64 = AddressOf(listener);
}

extern "C" GUEST_FUNC(sub_82117F80) {  // AudioManager::SetListenerVelocity
  SBX_SOUND_FALLBACK(sub_82117F80)
  AudioListener* listener = &At<AudioManager>(ctx.r3.u32)->listener;
  listener->velocity = *At<SoundVector3>(ctx.r4.u32);
  ctx.r3.u64 = AddressOf(listener);
}

// AudioManager::SetListenerParams: r4 the near distance's address, r5 the
// far one's.
extern "C" GUEST_FUNC(sub_82117F88) {
  SBX_SOUND_FALLBACK(sub_82117F88)
  AudioListener* listener = &At<AudioManager>(ctx.r3.u32)->listener;
  const uint32_t far_distance = ctx.r5.u32;
  game::RigidBodySetFloat48(reinterpret_cast<RigidBody*>(listener), At<f32_be>(ctx.r4.u32));    // The float at +48
  listener->far_distance.raw = At<f32_be>(far_distance)->raw;
}

// The categories: r4 the name or the category's address, r5 the value's.
extern "C" GUEST_FUNC(sub_82117FD0) {  // AudioManager::GetCategory
  SBX_SOUND_FALLBACK(sub_82117FD0)
  ctx.r3.u64 = EngineCategory(g, EngineOf(At<AudioManager>(ctx.r3.u32)));
}

extern "C" GUEST_FUNC(sub_82117FD8) {  // AudioManager::SetCategoryVolume
  SBX_SOUND_FALLBACK(sub_82117FD8)
  EngineSetVolume(g, EngineOf(At<AudioManager>(ctx.r3.u32)), ctx.r4.u32, ctx.r5.u32);
}

extern "C" GUEST_FUNC(sub_82117FE0) {  // AudioManager::PauseCategory
  SBX_SOUND_FALLBACK(sub_82117FE0)
  EnginePause(g, EngineOf(At<AudioManager>(ctx.r3.u32)), ctx.r4.u32, true);
}

extern "C" GUEST_FUNC(sub_82117FE8) {  // AudioManager::ResumeCategory
  SBX_SOUND_FALLBACK(sub_82117FE8)
  EnginePause(g, EngineOf(At<AudioManager>(ctx.r3.u32)), ctx.r4.u32, false);
}

extern "C" GUEST_FUNC(sub_82117FF0) {  // AudioManager::DoWork (the toggled handler)
  SBX_SOUND_FALLBACK(sub_82117FF0)
  EngineDoWork(g, EngineOf(At<AudioManager>(ctx.r3.u32)));
}

// The engine source's slots 1 and 2: the app parts' slots 2 and 3, the
// other registers as they came.
extern "C" GUEST_FUNC(sub_82117FF8) {
  SBX_SOUND_FALLBACK(sub_82117FF8)
  AudioManager* manager = AudioManager::FromEngineSource(ctx.r3.u32);
  g.CallVirtual(At<void>(manager->app_parts), AppPartsSlots::kWorkerPool);
}

extern "C" GUEST_FUNC(sub_82119560) {
  SBX_SOUND_FALLBACK(sub_82119560)
  AudioManager* manager = AudioManager::FromEngineSource(ctx.r3.u32);
  g.CallVirtual(At<void>(manager->app_parts), AppPartsSlots::kUnknown3);
}

// The engine source's slot 3 (and the sound source's slot 2): the engine.
extern "C" GUEST_FUNC(sub_82118010) {
  SBX_SOUND_FALLBACK(sub_82118010)
  ctx.r3.u64 = AddressOf(AudioManager::FromEngineSource(ctx.r3.u32)->engine);
}

extern "C" GUEST_FUNC(sub_82119578) {
  SBX_SOUND_FALLBACK(sub_82119578)
  ctx.r3.u64 = AddressOf(AudioManager::FromSoundSource(ctx.r3.u32)->engine);
}

// The sound source's slot 3: the listener.
extern "C" GUEST_FUNC(sub_82118018) {
  SBX_SOUND_FALLBACK(sub_82118018)
  ctx.r3.u64 = AddressOf(&AudioManager::FromSoundSource(ctx.r3.u32)->listener);
}

extern "C" GUEST_FUNC(sub_82118020) {  // AudioManager::IsAnyBankLoading
  SBX_SOUND_FALLBACK(sub_82118020)
  ctx.r3.u64 = AnyBankLoading(At<AudioManager>(ctx.r3.u32)) ? 1 : 0;
}

// AudioManager::FindFreeBankSlot: r4 the first slot's address.
extern "C" GUEST_FUNC(sub_821180E0) {
  SBX_SOUND_FALLBACK(sub_821180E0)
  ctx.r3.s64 = FindFreeBankSlot(At<AudioManager>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32));
}

// AudioManager::FindBank: r4 the name.
extern "C" GUEST_FUNC(sub_82118158) {
  SBX_SOUND_FALLBACK(sub_82118158)
  ctx.r3.s64 = FindBank(g, At<AudioManager>(ctx.r3.u32), ctx.r4.u32);
}

// AudioManager::Load: r4 the slot's address, r5 the name, r6 the keep-wave
// flag's address, r7 and r8 the banks' ids' addresses.
extern "C" GUEST_FUNC(sub_82118220) {
  SBX_SOUND_FALLBACK(sub_82118220)
  LoadBank(g, At<AudioManager>(ctx.r3.u32), At<i32_be>(ctx.r4.u32), ctx.r5.u32,
           At<uint8_t>(ctx.r6.u32), At<u32_be>(ctx.r7.u32), At<u32_be>(ctx.r8.u32));
}

// The slot calls: r4 the slot's address.
extern "C" GUEST_FUNC(sub_821182F8) {  // AudioManager::Release
  SBX_SOUND_FALLBACK(sub_821182F8)
  BankPair* pair = SlotPair(At<AudioManager>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32));
  if (pair != nullptr) {
    pair->released = 1;
    ctx.r3.u64 = AddressOf(pair);
  }
}

extern "C" GUEST_FUNC(sub_82118368) {  // AudioManager::IsLoading
  SBX_SOUND_FALLBACK(sub_82118368)
  BankPair* pair = SlotPair(At<AudioManager>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32));
  ctx.r3.u64 = pair != nullptr && BankPairLoading(pair) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_821183D8) {  // AudioManager::IsLoaded
  SBX_SOUND_FALLBACK(sub_821183D8)
  BankPair* pair = SlotPair(At<AudioManager>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32));
  ctx.r3.u64 = pair != nullptr && BankPairLoaded(pair) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82118448) {  // AudioManager::IsEmpty
  SBX_SOUND_FALLBACK(sub_82118448)
  ctx.r3.u64 =
      SlotPair(At<AudioManager>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32)) == nullptr ? 1 : 0;
}

// AudioManager::GetCueIndex: r5 the cue's name.
extern "C" GUEST_FUNC(sub_82118488) {
  SBX_SOUND_FALLBACK(sub_82118488)
  ctx.r3.s64 = CueIndex(g, At<AudioManager>(ctx.r3.u32), At<i32_be>(ctx.r4.u32), ctx.r5.u32);
}

// The sound source's slot 1: the slot's sound bank holder.
extern "C" GUEST_FUNC(sub_82118568) {
  SBX_SOUND_FALLBACK(sub_82118568)
  AudioManager* manager = AudioManager::FromSoundSource(ctx.r3.u32);
  ctx.r3.u64 = SlotPair(manager, *At<u32_be>(ctx.r4.u32))->sound_holder.address;
}

// The deletes: r3 the pointer's address.
extern "C" GUEST_FUNC(sub_821185A0) {
  SBX_SOUND_FALLBACK(sub_821185A0)
  DeleteBankPair(g, At<u32_be>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_821185F8) {
  SBX_SOUND_FALLBACK(sub_821185F8)
  DeleteSound(g, At<u32_be>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_821186C8) {  // AudioManager::FreeReleasedBanks
  SBX_SOUND_FALLBACK(sub_821186C8)
  FreeReleasedBanks(g, At<AudioManager>(ctx.r3.u32));
}

// AudioManager::DeleteIfStopped: r4 the sound.
extern "C" GUEST_FUNC(sub_821187A8) {
  SBX_SOUND_FALLBACK(sub_821187A8)
  ctx.r3.u64 = DeleteSoundIfStopped(g, ctx.r4.u32) ? 1 : 0;
}

// AudioManager::DeleteSound (the delete-all walk's functor): r4 the sound.
extern "C" GUEST_FUNC(sub_821187F0) {
  SBX_SOUND_FALLBACK(sub_821187F0)
  guest::u32_be sound = ctx.r4.u32;
  DeleteSound(g, &sound);
}

// AudioManager::LoadSettings (the worker pool job's delegate).
extern "C" GUEST_FUNC(sub_82118818) {
  SBX_SOUND_FALLBACK(sub_82118818)
  LoadSettings(g, At<AudioManager>(ctx.r3.u32));
}

// std::list::remove_if: r3 the list, r4 and r5 a member predicate (its
// function and adjustment, then the object).
extern "C" GUEST_FUNC(sub_82118A20) {
  SBX_SOUND_FALLBACK(sub_82118A20)
  const uint32_t function = uint32_t(ctx.r4.u64 >> 32);
  const uint32_t object = ctx.r4.u32 + uint32_t(ctx.r5.u64 >> 32);
  RemoveSoundsIf(g, At<PtrList>(ctx.r3.u32), [&](uint32_t value) {
    return (g.CallAddress(function, object, value) & 0xFF) != 0;
  });
}

extern "C" GUEST_FUNC(sub_82118B00) {  // AudioManager::DeleteAllBanks
  SBX_SOUND_FALLBACK(sub_82118B00)
  DeleteAllBanks(g, At<AudioManager>(ctx.r3.u32));
}

// AudioManager::StopBank: r4 the slot's address.
extern "C" GUEST_FUNC(sub_82118BC0) {
  SBX_SOUND_FALLBACK(sub_82118BC0)
  StopBank(g, At<AudioManager>(ctx.r3.u32), At<i32_be>(ctx.r4.u32));
}

// AudioManager::StopCue, IsCuePlaying: r4 the slot's address, r5 the cue's.
extern "C" GUEST_FUNC(sub_82118C60) {
  SBX_SOUND_FALLBACK(sub_82118C60)
  StopCue(g, At<AudioManager>(ctx.r3.u32), At<i32_be>(ctx.r4.u32), At<i32_be>(ctx.r5.u32));
}

extern "C" GUEST_FUNC(sub_82118D28) {
  SBX_SOUND_FALLBACK(sub_82118D28)
  ctx.r3.u64 =
      CuePlaying(At<AudioManager>(ctx.r3.u32), At<i32_be>(ctx.r4.u32), At<i32_be>(ctx.r5.u32))
          ? 1
          : 0;
}

extern "C" GUEST_FUNC(sub_82118DE8) {  // AudioManager::RemoveStoppedSounds
  SBX_SOUND_FALLBACK(sub_82118DE8)
  RemoveStoppedSounds(g, At<AudioManager>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82118E40) {  // AudioManager::ClearHandles
  SBX_SOUND_FALLBACK(sub_82118E40)
  ClearHandles(g, At<AudioManager>(ctx.r3.u32));
}

// The handle calls: r4 the handle's address.
extern "C" GUEST_FUNC(sub_82118EC0) {  // AudioManager::FindHandle
  SBX_SOUND_FALLBACK(sub_82118EC0)
  ctx.r3.u64 = AddressOf(FindHandle(At<AudioManager>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)));
}

// SetHandlePosition: r5 the position's address.
extern "C" GUEST_FUNC(sub_82118F60) {
  SBX_SOUND_FALLBACK(sub_82118F60)
  const uint32_t position = ctx.r5.u32;
  Sound* sound = FindHandle(At<AudioManager>(ctx.r3.u32), At<u32_be>(ctx.r4.u32));
  if (sound != nullptr) {
    SetSoundPosition(g, sound, position);
  }
}

// SetHandleVelocity: the sound's velocity setter is empty.
extern "C" GUEST_FUNC(sub_82118FA0) {
  SBX_SOUND_FALLBACK(sub_82118FA0)
  FindHandle(At<AudioManager>(ctx.r3.u32), At<u32_be>(ctx.r4.u32));
}

// SetHandle3D: r5 the flag's address.
extern "C" GUEST_FUNC(sub_82118FE0) {
  SBX_SOUND_FALLBACK(sub_82118FE0)
  Sound* sound = FindHandle(At<AudioManager>(ctx.r3.u32), At<u32_be>(ctx.r4.u32));
  if (sound != nullptr) {
    sound->is_3d = *At<uint8_t>(ctx.r5.u32);
  }
}

// SetHandle3DParams: r5 the position's address, r6 the velocity's (its
// setter is empty), r7 the 3D flag's.
extern "C" GUEST_FUNC(sub_82119020) {
  SBX_SOUND_FALLBACK(sub_82119020)
  const uint32_t position = ctx.r5.u32;
  const uint32_t is_3d = ctx.r7.u32;
  Sound* sound = FindHandle(At<AudioManager>(ctx.r3.u32), At<u32_be>(ctx.r4.u32));
  if (sound != nullptr) {
    SetSoundPosition(g, sound, position);
    sound->is_3d = *At<uint8_t>(is_3d);
  }
}

extern "C" GUEST_FUNC(sub_82119070) {  // AudioManager::StartHandle
  SBX_SOUND_FALLBACK(sub_82119070)
  Sound* sound = FindHandle(At<AudioManager>(ctx.r3.u32), At<u32_be>(ctx.r4.u32));
  if (sound != nullptr) {
    sound->started = 1;
  }
}

extern "C" GUEST_FUNC(sub_821190A0) {  // AudioManager::StopHandle
  SBX_SOUND_FALLBACK(sub_821190A0)
  Sound* sound = FindHandle(At<AudioManager>(ctx.r3.u32), At<u32_be>(ctx.r4.u32));
  if (sound != nullptr) {
    StopSound(g, sound);
  }
}

extern "C" GUEST_FUNC(sub_821190D0) {  // AudioManager::RemoveHandle
  SBX_SOUND_FALLBACK(sub_821190D0)
  RemoveHandle(g, At<AudioManager>(ctx.r3.u32), At<u32_be>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82119120) {  // AudioManager::UpdateSounds
  SBX_SOUND_FALLBACK(sub_82119120)
  ForEachSound(&At<AudioManager>(ctx.r3.u32)->sounds,
               [&](Sound* sound) { UpdateSound(g, sound); });
}

extern "C" GUEST_FUNC(sub_82119188) {  // AudioManager::DeleteAllSounds
  SBX_SOUND_FALLBACK(sub_82119188)
  DeleteAllSounds(g, At<AudioManager>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82119220) {  // AudioManager::UpdateHandles
  SBX_SOUND_FALLBACK(sub_82119220)
  ForEachSound(&At<AudioManager>(ctx.r3.u32)->handles,
               [&](Sound* sound) { UpdateSound(g, sound); });
}

extern "C" GUEST_FUNC(sub_82119288) {  // AudioManager::Update (the tick handler)
  SBX_SOUND_FALLBACK(sub_82119288)
  UpdateManager(g, At<AudioManager>(ctx.r3.u32));
}

// AudioManager::OnAppEvent: r4 the app's interface, r5 the event's address.
extern "C" GUEST_FUNC(sub_821192F8) {
  SBX_SOUND_FALLBACK(sub_821192F8)
  OnAppEvent(g, At<AudioManager>(ctx.r3.u32), ctx.r4.u32, At<i32_be>(ctx.r5.u32));
}

void game::ThrowLengthError(Guest& g) { ThrowVectorTooLong(g); }

extern "C" GUEST_FUNC(sub_821193E8) {  // Throws "vector<T> too long"
  SBX_SOUND_FALLBACK(sub_821193E8)
  ThrowLengthError(g);
}

extern "C" GUEST_FUNC(sub_82119448) {  // AudioManager::~AudioManager
  SBX_SOUND_FALLBACK(sub_82119448)
  DestroyAudioManager(g, At<AudioManager>(ctx.r3.u32));
}

// The deleting destructor and its thunks from the interfaces: r4 the flags.
extern "C" GUEST_FUNC(sub_82119620) {
  SBX_SOUND_FALLBACK(sub_82119620)
  ctx.r3.u64 = DeleteAudioManager(g, At<AudioManager>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82119580) {
  SBX_SOUND_FALLBACK(sub_82119580)
  ctx.r3.u64 = DeleteAudioManager(g, AudioManager::FromEngineSource(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82119588) {
  SBX_SOUND_FALLBACK(sub_82119588)
  ctx.r3.u64 = DeleteAudioManager(g, AudioManager::FromSoundSource(ctx.r3.u32), ctx.r4.u32);
}

// WordVector::Fill: r4 the count, r5 the value's address.
extern "C" GUEST_FUNC(sub_82119670) {
  SBX_SOUND_FALLBACK(sub_82119670)
  ctx.r3.u64 =
      FillBankSlots(g, At<BankSlots>(ctx.r3.u32), ctx.r4.u32, At<u32_be>(ctx.r5.u32)) ? 1 : 0;
}

// AudioManager::PlayCue3D: r4 the slot's address, r5 the cue's, r6 the
// position's, r7 the volume's.
extern "C" GUEST_FUNC(sub_821197D8) {
  SBX_SOUND_FALLBACK(sub_821197D8)
  guest::StackFrame frame(ctx, 96);
  *At<uint8_t>(frame.Local(80)) = 1;
  PlayCue(g, At<AudioManager>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
          frame.Local(80));
}

// AudioManager::PlayCue2D: r4 the slot's address, r5 the cue's, r6 the
// volume's. Played at the origin.
extern "C" GUEST_FUNC(sub_82119808) {
  SBX_SOUND_FALLBACK(sub_82119808)
  guest::StackFrame frame(ctx, 128);
  guest::f32_be* position = At<guest::f32_be>(frame.Local(96));
  position[0] = 0.0f;
  position[1] = 0.0f;
  position[2] = 0.0f;
  position[3] = 1.0f;
  *At<uint8_t>(frame.Local(80)) = 0;
  PlayCue(g, At<AudioManager>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, frame.Local(96), ctx.r6.u32,
          frame.Local(80));
}

// AudioManager::PlayHandle: r4 the slot's address, r5 the cue's.
extern "C" GUEST_FUNC(sub_82119860) {
  SBX_SOUND_FALLBACK(sub_82119860)
  ctx.r3.s64 = PlayHandle(g, At<AudioManager>(ctx.r3.u32), At<i32_be>(ctx.r4.u32),
                          At<i32_be>(ctx.r5.u32));
}

// AudioManager::AudioManager: r4 the app parts, r5 the name, r6 the slot
// count's address.
extern "C" GUEST_FUNC(sub_821199B0) {
  SBX_SOUND_FALLBACK(sub_821199B0)
  ctx.r3.u64 = AddressOf(ConstructAudioManager(g, At<AudioManager>(ctx.r3.u32), ctx.r4.u32,
                                               ctx.r5.u32, *At<u32_be>(ctx.r6.u32)));
}

// AudioManager::Create: nullptr when out of memory. Its frame is kept so the
// constructor's frame sits where it did.
AudioManager* game::AudioManagerCreate(Guest& g, uint32_t app_parts, uint32_t name,
                                       const u32_be* slot_count) {
  guest::StackFrame frame(g.ctx, 112);
  const uint32_t manager = OperatorNew(g, AudioManager::kBytes);
  if (manager == 0) {
    return nullptr;
  }
  return ConstructAudioManager(g, At<AudioManager>(manager), app_parts, name, *slot_count);
}

// r3 the app parts, r4 the name, r5 the slot count's address.
extern "C" GUEST_FUNC(sub_82119D08) {
  SBX_SOUND_FALLBACK(sub_82119D08)
  ctx.r3.u64 = AddressOf(AudioManagerCreate(g, ctx.r3.u32, ctx.r4.u32, At<u32_be>(ctx.r5.u32)));
}

// --- XLAudio's small calls ---

extern "C" GUEST_FUNC(sub_82582350) {  // Emitter::Play
  SBX_SOUND_FALLBACK(sub_82582350)
  CueHolder* holder = At<CueHolder>(ctx.r3.u32);
  if (holder->unknown_0 == 0) {
    ctx.r3.u64 = 0;
    return;
  }
  g.CallVirtual(At<void>(holder->unknown_0), XactCueSlots::kPlay);  // r3 as the cue leaves it
}

extern "C" GUEST_FUNC(sub_82582370) {  // Emitter::Stop
  SBX_SOUND_FALLBACK(sub_82582370)
  CueHolder* holder = At<CueHolder>(ctx.r3.u32);
  if (holder->unknown_0 == 0) {
    ctx.r3.u64 = 0;
    return;
  }
  g.CallVirtual(At<void>(holder->unknown_0), XactCueSlots::kStop, 1u);
}

extern "C" GUEST_FUNC(sub_82582300) {  // Emitter::DestroyCue
  SBX_SOUND_FALLBACK(sub_82582300)
  DestroyCue(g, At<CueHolder>(ctx.r3.u32));
}

// AudioEngine::GetCategory: r4 the name.
extern "C" GUEST_FUNC(sub_825827C8) {
  SBX_SOUND_FALLBACK(sub_825827C8)
  ctx.r3.u64 = EngineCategory(g, At<AudioEngineHolder>(ctx.r3.u32));
}

// r4 the category's address, r5 the volume's.
extern "C" GUEST_FUNC(sub_82582800) {
  SBX_SOUND_FALLBACK(sub_82582800)
  EngineSetVolume(g, At<AudioEngineHolder>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

extern "C" GUEST_FUNC(sub_82582820) {
  SBX_SOUND_FALLBACK(sub_82582820)
  EnginePause(g, At<AudioEngineHolder>(ctx.r3.u32), ctx.r4.u32, true);
}

extern "C" GUEST_FUNC(sub_82582840) {
  SBX_SOUND_FALLBACK(sub_82582840)
  EnginePause(g, At<AudioEngineHolder>(ctx.r3.u32), ctx.r4.u32, false);
}

extern "C" GUEST_FUNC(sub_825828A8) {  // AudioEngine::DoWork
  SBX_SOUND_FALLBACK(sub_825828A8)
  EngineDoWork(g, At<AudioEngineHolder>(ctx.r3.u32));
}

// SoundBankHolder::GetCueIndex: -1 without a bank.
uint32_t game::SoundBankHolderCueIndex(Guest& g, SoundBankHolder* holder, uint32_t name) {
  if (holder->bank == 0) {
    return UINT32_MAX;
  }
  return g.CallVirtual(At<void>(holder->bank), XactSoundBankSlots::kGetCueIndex, name);
}

// r4 the cue's name.
extern "C" GUEST_FUNC(sub_82582AD8) {
  SBX_SOUND_FALLBACK(sub_82582AD8)
  ctx.r3.u64 = SoundBankHolderCueIndex(g, At<SoundBankHolder>(ctx.r3.u32), ctx.r4.u32);
}

// r4 the position's three floats.
extern "C" GUEST_FUNC(sub_82582C90) {
  SBX_SOUND_FALLBACK(sub_82582C90)
  (void)g;
  SetCuePosition(At<CueHolder>(ctx.r3.u32), At<SoundVector3>(ctx.r4.u32));
}

// Listener::SetFarDistance: r4 the float's address.
extern "C" GUEST_FUNC(sub_82582CB0) {
  SBX_SOUND_FALLBACK(sub_82582CB0)
  (void)g;
  At<AudioListener>(ctx.r3.u32)->far_distance.raw = At<f32_be>(ctx.r4.u32)->raw;
}

// --- XLAudio's engine and cue calls ---

// Emitter::Prepare: r3 the cue holder, r4 the sound bank holder, r5 the cue index's address.
extern "C" GUEST_FUNC(sub_82582260) {
  SBX_SOUND_FALLBACK(sub_82582260)
  ctx.r3.u64 = PrepareCueHolder(g, At<CueHolder>(ctx.r3.u32), At<SoundBankHolder>(ctx.r4.u32),
                                At<guest::be<uint16_t>>(ctx.r5.u32))
                   ? 1
                   : 0;
}

extern "C" GUEST_FUNC(sub_825823A0) {  // Emitter::IsNotStopped
  SBX_SOUND_FALLBACK(sub_825823A0)
  ctx.r3.u64 = CueActive(g, At<CueHolder>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_825823F8) {  // Emitter::IsPrepared
  SBX_SOUND_FALLBACK(sub_825823F8)
  ctx.r3.u64 = CuePrepared(g, At<CueHolder>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82582450) {  // XLAudio::InitAudio
  SBX_SOUND_FALLBACK(sub_82582450)
  ctx.r3.s64 = InitAudio(g);
}

extern "C" GUEST_FUNC(sub_82582510) {  // AudioEngine::Start3D: r3 the engine.
  SBX_SOUND_FALLBACK(sub_82582510)
  Start3D(g, At<AudioEngineHolder>(ctx.r3.u32));
}

// The bank creates: r3 the engine, r4 the holder, r5 the bytes, r6 the size.
extern "C" GUEST_FUNC(sub_82582578) {  // AudioEngine::CreateWaveBank
  SBX_SOUND_FALLBACK(sub_82582578)
  ctx.r3.s64 = CreateWaveBank(g, At<AudioEngineHolder>(ctx.r3.u32), At<WaveBankHolder>(ctx.r4.u32),
                              ctx.r5.u32, ctx.r6.u32);
}

extern "C" GUEST_FUNC(sub_82582610) {  // AudioEngine::CreateSoundBank
  SBX_SOUND_FALLBACK(sub_82582610)
  ctx.r3.s64 = CreateSoundBank(g, At<AudioEngineHolder>(ctx.r3.u32), At<SoundBankHolder>(ctx.r4.u32),
                               ctx.r5.u32, ctx.r6.u32);
}

// From the holder's own buffer: r5 the size.
extern "C" GUEST_FUNC(sub_825826A8) {
  SBX_SOUND_FALLBACK(sub_825826A8)
  ctx.r3.s64 = CreateWaveBankInPlace(g, At<AudioEngineHolder>(ctx.r3.u32),
                                     At<WaveBankHolder>(ctx.r4.u32), ctx.r5.u32);
}

extern "C" GUEST_FUNC(sub_82582738) {
  SBX_SOUND_FALLBACK(sub_82582738)
  ctx.r3.s64 = CreateSoundBankInPlace(g, At<AudioEngineHolder>(ctx.r3.u32),
                                      At<SoundBankHolder>(ctx.r4.u32), ctx.r5.u32);
}

// r3 the engine, r4 the cue holder, r5 the listener.
extern "C" GUEST_FUNC(sub_82582860) {
  SBX_SOUND_FALLBACK(sub_82582860)
  Calculate3D(g, At<AudioEngineHolder>(ctx.r3.u32), At<CueHolder>(ctx.r4.u32), ctx.r5.u32);
}

// XLAudio::CreateEngine: r3 the engine, r4 the settings file (0 none).
extern "C" GUEST_FUNC(sub_825828F0) {
  SBX_SOUND_FALLBACK(sub_825828F0)
  CreateEngine(g, At<AudioEngineHolder>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_82582A70) {
  SBX_SOUND_FALLBACK(sub_82582A70)
  ShutDownEngine(g, At<AudioEngineHolder>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82582B20) {  // WaveBankHolder::~WaveBankHolder
  SBX_SOUND_FALLBACK(sub_82582B20)
  DestroyWaveBankHolder(g, At<WaveBankHolder>(ctx.r3.u32));
}

// The XACT engine's notification callback (kNotificationCallback): the
// notification handed to its context object's virtual 1 (the context word
// sits unaligned at +5, after the type byte and the time stamp). r3 the
// notification; r3 as the virtual leaves it.
extern "C" GUEST_FUNC(sub_825828C0) {
  SBX_SOUND_FALLBACK(sub_825828C0)
  constexpr uint32_t kContextOffset = 5;
  constexpr uint32_t kOnNotificationSlot = 1;
  const uint32_t notification = ctx.r3.u32;
  if (notification == 0) {
    return;
  }
  const uint32_t context = guest::LoadU32(base, notification + kContextOffset);
  if (context == 0) {
    return;
  }
  ctx.r3.u64 = g.CallVirtual(At<void>(context), kOnNotificationSlot, notification);
}
