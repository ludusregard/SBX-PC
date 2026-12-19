// The cars' reverb: XAudio's I3DL2 reverb effect, ported exactly (the
// submix effect src/game/car_voices.cpp sets up for the cars' submix;
// src/audio/voices/voice_mixer.cpp runs it). docs/audio.md, "SBX's car
// voices".
//
// The effect takes one channel (or two) of 256 samples at 48 kHz and writes
// the front and back pairs of a 5.1 frame (center and LFE stay silent):
//
// - each input runs through its reflections path: a delay that crossfades
//   to a new length when the preset changes, a low-pass, a tapped delay, an
//   allpass, a second tapped delay and two allpasses; the taps feed the early
//   reflections and the two inputs of the late reverb;
// - the late reverb is a loop of allpasses, low-passes and four long delays,
//   run a sample at a time; its taps make the four outputs;
// - the loop's front outputs pass two more allpasses each, its back outputs
//   a crossfading delay; then the wet level mixes the front pair with the
//   dry input and sets the back pair.
//
// The state mirrors the original's object word for word (the same members at
// the same offsets, host floats), so the tests can compare it with the
// recompiled effect's memory. The parameter conversion uses the C runtime's
// pow, log10 and cos, which take the game's math state: the caller hands them
// in (ReverbMath). Everything runs in float as the original does (each
// fused multiply-add as the console rounds it); the scalar part keeps
// denormals and the final mix flushes them as the vector unit does.

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

namespace audio::voices {

constexpr uint32_t kReverbFrames = 256;

// The game's preset (I3DL2): levels in hundredths of a decibel, times in
// seconds, the diffusion and density in percent.
struct ReverbPreset {
  int32_t room = -10000;
  int32_t room_hf = 0;
  float room_rolloff = 0.0f;
  float decay_time = 1.0f;
  float decay_hf_ratio = 0.5f;
  int32_t reflections = -10000;
  float reflections_delay = 0.02f;
  int32_t reverb = -10000;
  float reverb_delay = 0.04f;
  float diffusion = 100.0f;
  float density = 100.0f;
  float hf_reference = 5000.0f;
};
static_assert(sizeof(ReverbPreset) == 48);

// The effect's own settings, made from a preset: delays in milliseconds,
// levels in decibels, the shelves' steps, table columns (the unknown_ ones
// are constants a preset doesn't change: 6, 6, 27, 27, 4, 6).
struct ReverbSettings {
  int32_t reflections_delay;  // ms
  int32_t reverb_delay;       // ms
  int32_t unknown_8;
  int32_t unknown_12;
  int32_t unknown_16;
  int32_t unknown_20;
  int32_t diffusion_left;     // 0..15
  int32_t diffusion_right;
  int32_t low_shelf;          // 0..8: the decay's low-frequency step
  int32_t unknown_36;
  int32_t high_shelf;         // 0..8: the decay's high-frequency step
  int32_t unknown_44;
  int32_t back_delay;         // ms
  float hf_reference;         // Hz
  float room;                 // dB
  float room_hf;              // dB
  float reflections;          // dB
  float reverb;               // dB
  float decay_time;           // s
  float density;              // percent
  float size;                 // percent
};
static_assert(sizeof(ReverbSettings) == 84);

// The C runtime's math (the game's pow, log10 and cos).
struct ReverbMath {
  std::function<double(double, double)> pow;
  std::function<double(double)> log10;
  std::function<double(double)> cos;
};

// The parts of the effect. Each mirrors the original's layout.

// A delay whose length changes by crossfading from the old length to the new
// one over about 5000 samples; its output is a sample late.
template <uint32_t kSize>
struct ReverbFadingDelay {
  float sample_rate;
  float fade;            // The old length's share, falling 0.0002 a sample.
  int32_t delay;         // Samples.
  int32_t old_delay;
  int32_t target_delay;  // Taken when the fade is over.
  float last;            // The last output, the next block's first.
  uint32_t position;
  float initial;         // What the ring was filled with.
  float ring[kSize];
};
static_assert(sizeof(ReverbFadingDelay<16384>) == 0x10020);

// A two-pole low-pass (two one-poles in a row); its output is a sample late.
struct ReverbLowPass {
  float sample_rate;
  float cutoff;          // Hz
  float unknown_8;
  float unknown_12;
  float state1;
  float state2;          // The output.
  float gain;            // The input's gain.
  float pole;
};
static_assert(sizeof(ReverbLowPass) == 32);

// A delay with three taps: the first two summed into one output, the third
// the other; both a sample late.
template <uint32_t kSize>
struct ReverbTappedDelay {
  int32_t delay0;
  float gain0;
  float out0;
  int32_t delay1;
  float gain1;
  float unknown_20;
  int32_t delay2;
  float gain2;
  float out2;
  uint32_t position;
  float initial;
  float ring[kSize];
};
static_assert(sizeof(ReverbTappedDelay<512>) == 44 + 512 * 4);

// An allpass: v = x + in_gain * d into the delay, y = d + out_gain * v.
template <uint32_t kSize>
struct ReverbAllpass {
  int32_t delay;
  float out_gain;
  float in_gain;
  float out;
  uint32_t position;
  float initial;
  float ring[kSize];
};
static_assert(sizeof(ReverbAllpass<512>) == 24 + 512 * 4);

// The late reverb's other allpass: x + gain * d into the delay, the output
// x * out_gain + d * delay_gain.
template <uint32_t kSize>
struct ReverbAllpass2 {
  int32_t delay;
  float out_gain;
  float gain;
  float delay_gain;
  float out;
  uint32_t position;
  float initial;
  float ring[kSize];
};
static_assert(sizeof(ReverbAllpass2<2048>) == 28 + 2048 * 4);

// A delay with two taps, each scaled.
template <uint32_t kSize>
struct ReverbTwoTapDelay {
  int32_t delay0;
  float gain0;
  float out0;
  int32_t delay1;
  float gain1;
  float out1;
  uint32_t position;
  float initial;
  float ring[kSize];
};
static_assert(sizeof(ReverbTwoTapDelay<4096>) == 32 + 4096 * 4);

// A one-coefficient filter over the input one or two samples back:
// y = x + gain * x[n - 1 - select].
struct ReverbFeedforward {
  int32_t select;  // Bit 0: two samples back.
  float gain;
  float out;
  float unknown_12;
  float history[2];  // x[n-1], x[n-2].
};
static_assert(sizeof(ReverbFeedforward) == 24);

// A first-order section on a one- or two-sample delay:
// w = x + b * w[n - 1 - select], y = a * w + c * w[n - 1 - select].
struct ReverbShelf {
  int32_t select;
  float a;
  float b;
  float c;
  float out;
  float unknown_20;
  float history[2];  // w[n-1], w[n-2].
};
static_assert(sizeof(ReverbShelf) == 32);

// A first-order filter on a one- or two-sample delay. The damping in
// branches A and B: w = x + feedback * w[n - 1 - select], y = gain * w; in
// branches C and D: y = gain * x + feedback * x[n - 1 - select].
struct ReverbFilter {
  int32_t select;
  float out;
  float gain;
  float feedback;
  float unknown_16;
  float history[2];
};
static_assert(sizeof(ReverbFilter) == 28);

// The effect's whole state (the original's 0x4B9D0-byte object).
struct ReverbState {
  uint32_t unknown_0;        // The original's vtable.
  ReverbSettings settings;
  float sample_rate;         // 48000
  float wet;                 // 0..1: the reverb's share of the front pair.
  float input_gain;          // The reverb's input level (linear).
  uint32_t input_mode;       // 0 stereo, 1 the first channel to both sides.

  // Each input's reflections path.
  ReverbFadingDelay<16384> reflections_delay[2];
  ReverbLowPass input_low_pass[2];
  float early_gain_left[2];  // The early mix's gains for the left side.
  ReverbTappedDelay<512> input_taps_left;
  ReverbAllpass<128> input_allpass_left;
  ReverbTappedDelay<2048> early_taps_left;
  ReverbAllpass<256> early_allpass_left;
  ReverbAllpass<512> early_allpass2_left;
  ReverbTwoTapDelay<1024> reverb_taps_left;
  float early_gain_right[2];
  ReverbTappedDelay<512> input_taps_right;
  ReverbAllpass<128> input_allpass_right;
  ReverbTappedDelay<2048> early_taps_right;
  ReverbAllpass<256> early_allpass_right;
  ReverbAllpass<512> early_allpass2_right;
  ReverbTwoTapDelay<1024> reverb_taps_right;

  // The late reverb's loop, a sample at a time.
  ReverbAllpass<512> loop_allpass_a1;
  ReverbAllpass<512> loop_allpass_a2;
  ReverbFeedforward loop_feedforward_a;
  ReverbShelf loop_shelf_a;
  ReverbFilter loop_damping_a;
  ReverbTwoTapDelay<4096> loop_delay_a;
  ReverbFeedforward loop_feedforward_a2;
  ReverbAllpass<512> loop_allpass_b1;
  ReverbAllpass<512> loop_allpass_b2;
  ReverbFeedforward loop_feedforward_b;
  ReverbShelf loop_shelf_b;
  ReverbFilter loop_damping_b;
  ReverbTwoTapDelay<4096> loop_delay_b;
  ReverbFeedforward loop_feedforward_b2;
  ReverbAllpass<2048> loop_allpass_c1;
  ReverbAllpass2<2048> loop_allpass_c2;
  ReverbAllpass<2048> loop_allpass_c3;
  ReverbAllpass<1024> loop_allpass_c4;
  ReverbTwoTapDelay<4096> loop_delay_c;
  ReverbFilter loop_damping_c;
  ReverbAllpass<2048> loop_allpass_d1;
  ReverbAllpass2<2048> loop_allpass_d2;
  ReverbAllpass<2048> loop_allpass_d3;
  ReverbAllpass<1024> loop_allpass_d4;
  ReverbTwoTapDelay<4096> loop_delay_d;
  ReverbFilter loop_damping_d;

  // The outputs' diffusion and the back pair's delay.
  ReverbAllpass<512> output_allpass_left[2];
  ReverbAllpass<512> output_allpass_right[2];
  ReverbFadingDelay<256> back_delay[2];
};
static_assert(offsetof(ReverbState, reflections_delay) == 0x68);
static_assert(offsetof(ReverbState, input_low_pass) == 0x200A8);
static_assert(offsetof(ReverbState, input_taps_left) == 0x200F0);
static_assert(offsetof(ReverbState, reverb_taps_left) == 0x23790);
static_assert(offsetof(ReverbState, early_gain_right) == 0x247B0);
static_assert(offsetof(ReverbState, reverb_taps_right) == 0x27E58);
static_assert(offsetof(ReverbState, loop_allpass_a1) == 0x28E78);
static_assert(offsetof(ReverbState, loop_delay_a) == 0x29EFC);
static_assert(offsetof(ReverbState, loop_delay_b) == 0x2EFB8);
static_assert(offsetof(ReverbState, loop_allpass_c2) == 0x35008);
static_assert(offsetof(ReverbState, loop_damping_c) == 0x3E074);
static_assert(offsetof(ReverbState, loop_damping_d) == 0x49114);
static_assert(offsetof(ReverbState, back_delay) == 0x4B190);
static_assert(sizeof(ReverbState) == 0x4B9D0);

// One block of the effect's core on its state (the original's process step,
// after the parameter changes): `in_left`/`in_right` 256 samples (4 more
// readable), `outputs` the front left, front right, back left, back right.
void ProcessReverbBlock(ReverbState& state, const float* in_left, const float* in_right,
                        float* const* outputs, float ones);

class Reverb {
 public:
  // Set up as XAudio makes the effect (the original's constructor; the
  // low-passes' coefficients take `math`).
  explicit Reverb(const ReverbMath& math);
  ~Reverb();
  Reverb(const Reverb&) = delete;
  Reverb& operator=(const Reverb&) = delete;

  // The effect's parameters, taken at the next block as XAudio takes them:
  // the preset (parameter 1) and the wet level, 0 to 1 (parameter 2).
  void SetPreset(const ReverbPreset& preset);
  void SetWetLevel(float level);

  // One block: `input` (one or two channels of 256 samples, each with 4
  // samples readable past its end) into `outputs`: the front left, front
  // right, back left and back right, 256 samples each. `ones` is the game's
  // vector of 1.0 (read each block: it's writable guest memory). A pending
  // preset is converted first, with `math`.
  void Process(const float* const* input, uint32_t channels, float* const* outputs, float ones,
               const ReverbMath& math);

  const ReverbState& state() const { return *state_; }
  ReverbState& state() { return *state_; }

 private:
  std::unique_ptr<ReverbState> state_;
  ReverbPreset preset_;         // The current preset.
  ReverbPreset pending_preset_;
  float pending_wet_ = 0.0f;    // Percent (the original keeps it so).
  bool preset_pending_ = false;
  bool wet_pending_ = false;
};

// The preset's conversion into settings, and the settings into the state
// (for tests: Reverb does both at the block after SetPreset).
ReverbSettings ReverbSettingsFromPreset(const ReverbPreset& preset, const ReverbMath& math);
void ApplyReverbSettings(ReverbState& state, const ReverbSettings& settings, const ReverbMath& math);
// The state as the effect's constructor leaves it.
void ConstructReverbState(ReverbState& state, const ReverbMath& math);

}  // namespace audio::voices
