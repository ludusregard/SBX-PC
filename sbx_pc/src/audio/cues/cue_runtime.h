// SBX's cue runtime: the part of XACT the game's sound layer uses, on the
// host. It reads the game's global settings, sound banks and wave banks in
// place, keeps each cue's state as XACT reports it, and mixes the cues'
// voices into the audio output's 6-channel frames (256 samples a channel,
// 48 kHz). Its cue states change where XACT's do: at a call, or at the start
// of an output frame (XACT's per-frame update on the audio thread).
//
// Sounds are played as XACT prepares them: a simple sound is one track with
// one play-wave event; a complex sound has tracks, each an event list. Every
// play-wave event plays its wave from its time on, looping as its loop count
// and the wave's loop region say; a cue is stopped once every track's events
// have played out.
//
// It knows nothing of guest memory: src/game/xact_runtime.cpp gives the game
// handles for its objects and calls it. docs/audio.md, "SBX's cue runtime".

#pragma once

#include "audio/cues/xact_files.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace audio::cues {

// XACT's results the game can see.
constexpr int32_t kOk = 0;
constexpr int32_t kInvalidArgument = int32_t(0x80070057);
constexpr int32_t kOutOfMemory = int32_t(0x8007000E);
constexpr int32_t kInvalidUsage = int32_t(0x8AC70006);
constexpr int32_t kCategoryNotPublic = int32_t(0x8AC7000B);
constexpr int32_t kInvalidCueIndex = int32_t(0x8AC7000C);
constexpr int32_t kInvalidWaveIndex = int32_t(0x8AC7000D);
constexpr int32_t kWaveBankNotFound = int32_t(0x8AC70013);

// A cue's state bits, as XACT's GetState answers.
constexpr uint32_t kCueCreated = 0x01;
constexpr uint32_t kCuePreparing = 0x02;
constexpr uint32_t kCuePrepared = 0x04;
constexpr uint32_t kCuePlaying = 0x08;
constexpr uint32_t kCueStopping = 0x10;
constexpr uint32_t kCueStopped = 0x20;
constexpr uint32_t kCuePaused = 0x40;

// What XACT's cue properties call (the cue vtable's slot 15) writes, field by
// field; the guest side stores it big-endian at the address the game gives.
struct CueProperties {
  uint16_t category = 0xFFFF;
  uint8_t track_count = 0;
  uint8_t priority = 0;
  uint16_t wave_index = 0xFFFF;  // The first track's wave event's wave.
  uint32_t wave_milliseconds = 0;
  uint8_t channels = 0;    // The most of any track's wave.
  uint8_t loop_count = 0;  // The most of any track's wave event.
};

// The output: 6 channels (front left, front right, center, low frequency,
// back left, back right) of 256 samples, one channel after another.
constexpr uint32_t kOutputRate = 48000;
constexpr uint32_t kOutputChannels = 6;
constexpr uint32_t kFrameSamples = 256;

// A voice's samples as frames of `channels()` floats, in order, the wave's
// loops already applied.
class FrameSource {
 public:
  virtual ~FrameSource() = default;
  virtual uint32_t channels() const = 0;
  // Up to `frames` frames into `out` (interleaved); fewer when no more are
  // ready yet or the sound has ended.
  virtual uint32_t Read(float* out, uint32_t frames) = 0;
  // No frame will come any more.
  virtual bool ended() const = 0;
};

// A play-wave event's wave, for a source made outside the runtime.
struct WaveStart {
  const uint8_t* data = nullptr;  // The wave's bytes, in the game's buffer.
  uint32_t size = 0;
  uint32_t channels = 0;
  uint32_t rate = 0;
  Codec codec = Codec::kPCM;
  uint8_t loop_count = 0;  // 255 forever.
};

enum class Resampling : uint8_t {
  // As the console's mixer: linear between two input frames, the position in
  // 32.32 fixed point, the fraction's top 31 bits as the weight.
  kConsole,
  // A Kaiser-windowed sinc (32 taps), for comparison.
  kSinc,
};

struct RuntimeOptions {
  Resampling resampling = Resampling::kConsole;
  // Where a mono voice goes among the six channels. XACT gives a mono wave
  // the front center's speaker mask; the levels its mixer gives that are to
  // be measured from a recording (tools/audio_ab.py, "mono"). Until then,
  // front left and right at 1.0.
  std::array<float, kOutputChannels> mono_levels = {1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f};
  // A stereo XMA wave starting (the music): a source of SBX's own to play in
  // its place (custom music), or nullptr for the wave itself.
  std::function<std::unique_ptr<FrameSource>(const WaveStart&)> replace_music;
  // Each change of a cue's state on the audio thread: the cue's key, its
  // GetState bits and the output frame (for --log_cues).
  std::function<void(uint32_t cue, uint32_t state, uint64_t frame)> state_changed;
};

class Runtime {
 public:
  // `gains` is XACT's 256-entry volume table (read-only data in the image).
  Runtime(const float* gains, RuntimeOptions options = {});
  ~Runtime();
  Runtime(const Runtime&) = delete;
  Runtime& operator=(const Runtime&) = delete;

  // The engine's Initialize: the global settings file (may be absent).
  bool Initialize(const uint8_t* settings, size_t size);

  // Categories, as XACT's engine answers: GetCategory (-1 without settings,
  // for a name that isn't there or for a category that isn't public), SetVolume
  // (the category's volume byte's gain times the game's value) and Pause
  // (every cue of the category or one under it that hasn't stopped).
  uint32_t CategoryIndex(const char* name) const;
  int32_t SetCategoryVolume(uint16_t category, float volume);
  int32_t PauseCategory(uint16_t category, bool pause);

  // Banks, by the keys the guest side gives them. False when the file
  // doesn't read.
  bool AddWaveBank(uint32_t key, const uint8_t* data, size_t size);
  void RemoveWaveBank(uint32_t key);
  bool HasWaveBank(uint32_t key) const;
  bool AddSoundBank(uint32_t key, const uint8_t* data, size_t size);
  // XACT's Destroy: every cue the bank still has goes with it (their keys in
  // `cues_destroyed`, for the guest side to free).
  void RemoveSoundBank(uint32_t key, std::vector<uint32_t>* cues_destroyed);
  bool HasSoundBank(uint32_t key) const;
  // 1 while the bank has cues (XACT_SOUNDBANKSTATE_INUSE), else 0.
  uint32_t SoundBankState(uint32_t key) const;
  uint16_t CueIndex(uint32_t bank, const char* name) const;
  // The sound bank's name (+74) and what the runtime doesn't play of it.
  std::string SoundBankName(uint32_t key) const;
  std::vector<std::string> SoundBankUnsupported(uint32_t key) const;

  // Cues, by the key the guest side gives them. Prepare checks the index
  // first (kInvalidCueIndex), then finds every play-wave event's wave
  // (kWaveBankNotFound, kInvalidWaveIndex), and makes the cue only when it
  // answers kOk: prepared at once.
  int32_t Prepare(uint32_t bank, uint16_t index, uint32_t cue_key);
  bool HasCue(uint32_t key) const;
  int32_t Play(uint32_t cue);
  int32_t Stop(uint32_t cue, uint32_t flags);
  uint32_t State(uint32_t cue) const;
  void Destroy(uint32_t cue);
  CueProperties Properties(uint32_t cue) const;

  // The engine's release: the keys of every cue, sound bank and wave bank
  // still held (for the guest side to free), and the runtime emptied.
  void TakeAllKeys(std::vector<uint32_t>* keys);

  // The audio thread: each cue's per-frame update, then the voices added to
  // `frame` (6 x 256 host floats, channel after channel).
  void MixFrame(float* frame);

  // Output frames mixed so far (for tests and logs).
  uint64_t frames_mixed() const;

 private:
  struct WaveBank;
  struct SoundBank;
  struct Cue;
  struct Track;
  struct PlayEvent;
  struct Voice;

  float CategoryVolume(uint16_t category) const;
  bool CategoryUnder(uint16_t category, uint16_t ancestor) const;
  const WaveBank* FindWaveBank(SoundBank& bank, uint8_t index);
  std::unique_ptr<Voice> StartVoice(const Cue& cue, const PlayEvent& event);
  void SetStep(uint32_t key, Cue& cue, uint8_t step);
  void UpdateCue(uint32_t key, Cue& cue);
  void MixVoice(Voice& voice, float gain, float* frame);

  mutable std::mutex mutex_;
  const float* gains_;
  RuntimeOptions options_;
  XGSFile settings_;
  bool has_settings_ = false;
  std::vector<float> category_volumes_;  // The gain of the volume byte x the game's value.
  // In the order made: XACT finds a wave bank by name in its list's order.
  std::vector<std::pair<uint32_t, std::unique_ptr<WaveBank>>> wave_banks_;
  std::vector<std::pair<uint32_t, std::unique_ptr<SoundBank>>> sound_banks_;
  std::vector<std::pair<uint32_t, std::unique_ptr<Cue>>> cues_;
  uint64_t frames_mixed_ = 0;

  template <typename List>
  static auto Find(List& list, uint32_t key) -> decltype(list.begin()->second.get());
};

// The runtime the game's engine uses, if any (set by src/game/xact_runtime.cpp).
void SetActiveRuntime(std::shared_ptr<Runtime> runtime);
// The audio output's thread, for every frame XAudio mixes (or SBX's own
// output makes, silent, when XAudio isn't started): the active runtime's
// voices and the cars' voices (audio/voices/voice_mixer.h) added to it
// (6 x 256 big-endian floats, channel after channel), then the frame written
// to --audio_record's file when one is set (audio/cues/output_hook.cpp).
void MixIntoGameFrame(uint8_t* frame);

}  // namespace audio::cues
