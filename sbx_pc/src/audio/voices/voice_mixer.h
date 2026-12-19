// SBX's car voices: the part of XAudio the cars use, on the host. Source
// voices play a PCM wave from the game's buffer (once, or looped over its
// loop region), at a volume and a frequency ratio, through output matrices
// to the master (the output frame) and to submix voices; a submix voice adds
// what it was sent, runs its effect (the cars' reverb, src/audio/voices/
// reverb.h, ported exactly) and sends the effect's 5.1 output on through its
// own matrix. Mixed into the audio output's 6-channel frames
// (256 samples a channel, 48 kHz), in XAudio's steps:
//
// - a voice's frequency ratio is 2 to the power of its pitch in octaves; each
//   channel resamples from its rate times the ratio, truncated to whole Hz,
//   linearly between two frames with a 32.32 position (the console's
//   converter, as SBX's cue runtime does it);
// - a voice's volume moves from the last frame's to the new one over a frame
//   (at once on its first frame);
// - a matrix level moves from its last value to the new one over the frame in
//   XAudio's four-lane steps (src/audio/voices/voice_mixer.cpp, MixRamp), or
//   at once while the voice isn't playing.
//
// It knows nothing of guest memory: src/game/car_voices.cpp gives the game
// handles for its voices and calls it. docs/audio.md, "SBX's car voices".

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

#include "audio/voices/reverb.h"

namespace audio::voices {

constexpr uint32_t kOutputRate = 48000;
constexpr uint32_t kOutputChannels = 6;
constexpr uint32_t kFrameSamples = 256;

// XAudio's results the game can see.
constexpr int32_t kOk = 0;
constexpr int32_t kInvalidArgument = int32_t(0x80070057);

// A voice's state bits, as XAudio's GetState answers them for the car code.
constexpr uint8_t kVoicePlaying = 0x01;
// Stopping (from a Stop until the voice stops, 11 output frames later), and
// kept once a voice has played its buffer to the end.
constexpr uint8_t kVoiceStopping = 0x04;

// A source voice's tail after a Stop: the PCM codec's (XAudio's GetInfo,
// sub_8244E740: 10 passes, the halfword at 0x82048810); its stop fade runs
// as many.
constexpr uint32_t kStopPasses = 10;

// The master voice's key in an output list.
constexpr uint32_t kMaster = 0;

// A matrix entry: an input channel to an output channel at a level.
struct MatrixEntry {
  uint8_t input = 0;
  uint8_t output = 0;
  float level = 0.0f;
};

// A level change for one entry of a matrix (by its index).
struct LevelChange {
  uint8_t index = 0;
  float level = 0.0f;
};

struct Output {
  uint32_t voice = kMaster;  // kMaster or a submix's key.
  std::vector<MatrixEntry> matrix;
};

// A PCM wave as the game describes it.
struct WaveFormat {
  uint32_t sample_bytes = 2;  // 2: 16-bit big-endian; 1: 8-bit unsigned.
  uint32_t channels = 1;
  uint32_t rate = 44100;
};

// A submitted buffer: the wave's bytes in the game's memory (read as the
// voice plays), its loop region in frames and how many times it loops (0
// none, 0xFFFFFFFF forever).
struct Buffer {
  const uint8_t* data = nullptr;
  uint32_t bytes = 0;
  uint32_t loop_count = 0;
  uint32_t loop_start = 0;
  uint32_t loop_length = 0;
};

// What a submix's reverb needs from the game: its math (the C runtime's,
// on the thread that mixes) and the game's vector of ones, read each block.
struct ReverbHost {
  ReverbMath math;
  std::function<float()> ones;
};

class Mixer {
 public:
  Mixer();
  ~Mixer();
  Mixer(const Mixer&) = delete;
  Mixer& operator=(const Mixer&) = delete;

  // Voices, by the keys the guest side gives them. A voice sends only to
  // voices that exist when it's made (the master always does).
  bool CreateSource(uint32_t key, const WaveFormat& format, std::vector<Output> outputs);
  // A submix of `channels` input channels whose effect (the reverb) makes
  // six.
  bool CreateSubmix(uint32_t key, uint32_t channels, std::vector<Output> outputs,
                    ReverbHost reverb);
  bool Has(uint32_t key) const;
  void Destroy(uint32_t key);

  // Source voices.
  int32_t Submit(uint32_t key, const Buffer& buffer);
  int32_t Start(uint32_t key);
  // `immediate` stops it now; otherwise it plays on for 10 output frames,
  // its volume halved each frame and 0 at the tenth, and stops at the 11th
  // (kVoiceStopping until then).
  int32_t Stop(uint32_t key, bool immediate);
  uint8_t State(uint32_t key) const;
  int32_t SetVolume(uint32_t key, float volume);
  int32_t SetPitch(uint32_t key, double octaves);

  // An output's matrix levels (by the output's index in the voice's list):
  // at once while the voice isn't playing, else over the next frame. Entries
  // before a bad index are kept, as XAudio's.
  int32_t SetLevels(uint32_t key, uint32_t output, const std::vector<LevelChange>& changes);

  // The submix's reverb: its preset and its wet level (0 to 1), taken at
  // the next frame.
  int32_t SetReverbPreset(uint32_t key, const ReverbPreset& preset);
  int32_t SetReverbWetLevel(uint32_t key, float level);

  // The audio thread: every source voice, then every submix (in the order
  // made), added to `frame` (6 x 256 host floats, channel after channel).
  void MixFrame(float* frame);

  // How the converter steps for a rate and a pitch (for tests): the rate
  // truncated to whole Hz, and the 32.32 step.
  static uint32_t ResampledRate(uint32_t rate, double octaves);
  static uint64_t StepOf(uint32_t resampled_rate);

  size_t voice_count() const;

 private:
  struct Matrix;
  struct Voice;

  Voice* Find(uint32_t key) const;
  void MixSource(Voice& voice, float* frame);
  void MixSubmix(Voice& voice, float* frame);
  void Send(Voice& voice, const float* channels, uint32_t channel_count, float* frame);

  mutable std::mutex mutex_;
  std::vector<std::pair<uint32_t, std::unique_ptr<Voice>>> voices_;  // In the order made.
};

// XAudio's matrix mix of one entry over a frame: `out` += `in` x a level
// moving from `current` to `target` in four lanes of four samples, the
// products rounded to float before the sums (the vector unit's multiply-add).
void MixRamp(float* out, const float* in, float current, float target);

// The car voices the output mixes, if any (set by src/game/car_voices.cpp).
void SetActiveMixer(std::shared_ptr<Mixer> mixer);
std::shared_ptr<Mixer> ActiveMixer();

}  // namespace audio::voices
