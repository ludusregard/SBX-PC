// The cars' reverb (reverb.h). docs/audio.md, "SBX's car voices".

#include "audio/voices/reverb.h"
#include "base/float_convert.h"

#include <cfloat>
#include <cmath>
#include <array>
#include <cstring>
#include <memory>

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#include <xmmintrin.h>
#define SBX_REVERB_X86 1
#endif

// No multiply and add may be fused unless written so.
#if defined(__clang__)
#pragma clang fp contract(off)
#endif

namespace audio::voices {

namespace {

constexpr uint32_t kFrames = kReverbFrames;

// The console's fused multiply-add on floats: a * b + c in double, rounded
// once to float (as the generated code does it).
float MulAdd(float a, float b, float c) {
  return float(std::fma(double(a), double(b), double(c)));
}

// The vector unit: denormal inputs read as zero, denormal results flushed
// (keeping the sign); its multiply-add is the product rounded, then the sum.
float Flush(float x) { return std::fabs(x) < FLT_MIN ? std::copysign(0.0f, x) : x; }
float VectorAdd(float a, float b) { return Flush(Flush(a) + Flush(b)); }
float VectorSub(float a, float b) { return Flush(Flush(a) - Flush(b)); }
float VectorMul(float a, float b) { return Flush(Flush(a) * Flush(b)); }
float VectorMulAdd(float a, float b, float c) { return VectorAdd(VectorMul(a, b), c); }

using base::TruncateToInt64;

// The scalar unit keeps denormals: the host's flush switches are off while
// the reverb runs.
class KeepDenormals {
 public:
  KeepDenormals() {
#if defined(SBX_REVERB_X86)
    saved_ = _mm_getcsr();
    _mm_setcsr(saved_ & ~0x8040u);
#endif
  }
  ~KeepDenormals() {
#if defined(SBX_REVERB_X86)
    _mm_setcsr(saved_);
#endif
  }
  KeepDenormals(const KeepDenormals&) = delete;
  KeepDenormals& operator=(const KeepDenormals&) = delete;

 private:
  unsigned saved_ = 0;
};

// A fading delay's crossfade step a sample, and its 256-sample step.
constexpr float kFadeStep = 0.0002f;
constexpr float kFadeBlockStep = 0.0512f;

// The samples left of a delay's crossfade: the fade in ten-thousandths,
// halved (a negative fade reads as a huge count).
uint32_t FadeSamplesLeft(float fade) {
  return uint32_t(TruncateToInt64(double(fade * 10000.0f))) >> 1;
}

// The reflections delay (16384 samples): a block of `in` into `out` (a
// sample late: out[0] is the last block's last output). While the fade is
// running, out = old tap * fade + new tap * (1 - fade); when it's over the
// target length is taken (and a new fade started if it differs).
void ProcessReflectionsDelay(ReverbFadingDelay<16384>& d, const float* in, float* out) {
  constexpr uint32_t kMask = 16383;
  float* ring = d.ring;
  const uint32_t delay = uint32_t(d.delay);
  const uint32_t old_delay = uint32_t(d.old_delay);
  const uint32_t change = delay - old_delay;
  // (The original tests both differences, unsigned, against 4: true
  // whenever the lengths differ.)
  const bool fading = delay != old_delay;
  out[0] = d.last;
  float fade = d.fade;
  const uint32_t left = FadeSamplesLeft(fade);
  const uint32_t position = d.position;

  if (left < kFrames) {
    // The fade's last samples, then the target length.
    float gain = 1.0f - fade;
    uint32_t k = 0;
    for (; k < left; k++) {
      const float tap = ring[(position - delay + k) & kMask];
      const float old_tap = ring[(position - old_delay + k) & kMask];
      ring[position + k] = in[k];
      out[k + 1] = MulAdd(old_tap, fade, tap * gain);
      fade = fade - kFadeStep;
      gain = gain + kFadeStep;
    }
    const uint32_t target = uint32_t(d.target_delay);
    fade = target != delay ? 1.0f : 0.0f;
    gain = 1.0f - fade;
    d.old_delay = int32_t(delay);
    d.delay = int32_t(target);
    for (; k < kFrames; k++) {
      const float tap = ring[(position - target + k) & kMask];
      const float old_tap = ring[(position - delay + k) & kMask];
      ring[position + k] = in[k];
      out[k + 1] = MulAdd(old_tap, fade, tap * gain);
      fade = fade - kFadeStep;
      gain = gain + kFadeStep;
    }
    d.fade = fade;
    d.last = out[kFrames];
    d.position = (position + kFrames) & kMask;
    return;
  }

  const uint32_t end = position + kFrames;
  const uint32_t tap_start = position - delay;
  const uint32_t old_start = position - old_delay;
  if (end < 16384 && old_start + kFrames < 16384 && tap_start + kFrames < 16384 &&
      int32_t(old_start) >= 0 && int32_t(tap_start) >= 0) {
    if (!fading) {
      // One length: its tap is copied, four samples at a time
      // (each four read before the four written). The original copies 260:
      // the 4 past the block land where the next block writes first.
      // (The taps past the block, which nothing reads, aren't kept.)
      for (uint32_t k = 0; k < kFrames + 4; k += 4) {
        float taps[4] = {};
        for (uint32_t i = 0; i < 4 && k + i < kFrames; i++) {
          taps[i] = ring[old_start + k + i];
        }
        for (uint32_t i = 0; i < 4 && position + k + i <= kMask; i++) {
          ring[position + k + i] = in[k + i];
        }
        for (uint32_t i = 0; i < 4 && k + i < kFrames; i++) {
          out[k + i + 1] = taps[i];
        }
      }
      d.last = out[kFrames];
      d.position = end;
      d.fade = fade - kFadeBlockStep;
      return;
    }
    float gain = 1.0f - fade;
    for (uint32_t k = 0; k < kFrames; k++) {
      const float tap = ring[tap_start + k];
      const float faded = fade;
      const float scaled = tap * gain;
      const float old_tap = ring[old_start + k];
      ring[position + k] = in[k];
      fade = fade - kFadeStep;
      gain = gain + kFadeStep;
      out[k + 1] = MulAdd(old_tap, faded, scaled);
    }
    d.last = out[kFrames];
    d.position = end;
    d.fade = fade;
    return;
  }

  // Around the ring's end: the same mix, the two products summed.
  float gain = 1.0f - fade;
  for (uint32_t k = 0; k < kFrames; k++) {
    const float tap = ring[(tap_start + k) & kMask];
    const float old_tap = ring[(tap_start + k + change) & kMask];
    const float scaled = tap * gain;
    const float old_scaled = old_tap * fade;
    ring[position + k] = in[k];
    fade = fade - kFadeStep;
    gain = gain + kFadeStep;
    out[k + 1] = scaled + old_scaled;
  }
  d.fade = fade;
  d.last = out[kFrames];
  d.position = end & kMask;
}

// The back pair's delay (256 samples): as the reflections delay, without
// the copy; while the old fade ends, its samples past the first multiple of
// four are mixed with the new tap's product rounded first.
void ProcessBackDelay(ReverbFadingDelay<256>& d, const float* in, float* out) {
  constexpr uint32_t kMask = 255;
  float* ring = d.ring;
  out[0] = d.last;
  float fade = d.fade;
  const uint32_t position = d.position;
  const uint32_t left = FadeSamplesLeft(fade);

  if (left < kFrames) {
    const uint32_t delay = uint32_t(d.delay);
    const uint32_t old_delay = uint32_t(d.old_delay);
    float gain = 1.0f - fade;
    const uint32_t grouped = left >= 4 ? (left >> 2) * 4 : 0;
    uint32_t k = 0;
    for (; k < grouped; k++) {
      const float tap = ring[(position - delay + k) & kMask];
      const float old_tap = ring[(position - old_delay + k) & kMask];
      ring[position + k] = in[k];
      out[k + 1] = MulAdd(old_tap, fade, tap * gain);
      fade = fade - kFadeStep;
      gain = gain + kFadeStep;
    }
    for (; k < left; k++) {
      const float old_tap = ring[(position - old_delay + k) & kMask];
      const float old_scaled = old_tap * fade;
      const float tap = ring[(position - delay + k) & kMask];
      ring[position + k] = in[k];
      out[k + 1] = MulAdd(tap, gain, old_scaled);
      fade = fade - kFadeStep;
      gain = gain + kFadeStep;
    }
    const uint32_t target = uint32_t(d.target_delay);
    fade = target != delay ? 1.0f : 0.0f;
    gain = 1.0f - fade;
    d.delay = int32_t(target);
    d.old_delay = int32_t(delay);
    for (; k < kFrames; k++) {
      const float tap = ring[(position - target + k) & kMask];
      const float old_tap = ring[(position - delay + k) & kMask];
      ring[position + k] = in[k];
      out[k + 1] = MulAdd(old_tap, fade, tap * gain);
      fade = fade - kFadeStep;
      gain = gain + kFadeStep;
    }
    d.fade = fade;
    d.last = out[kFrames];
    d.position = (position + kFrames) & kMask;
    return;
  }

  const uint32_t tap_start = position - uint32_t(d.delay);
  const uint32_t change = uint32_t(d.delay) - uint32_t(d.old_delay);
  float gain = 1.0f - fade;
  for (uint32_t k = 0; k < kFrames; k++) {
    const float tap = ring[(tap_start + k) & kMask];
    const float old_tap = ring[(tap_start + k + change) & kMask];
    const float scaled = tap * gain;
    const float old_scaled = old_tap * fade;
    ring[position + k] = in[k];
    fade = fade - kFadeStep;
    gain = gain + kFadeStep;
    out[k + 1] = scaled + old_scaled;
  }
  d.fade = fade;
  d.last = out[kFrames];
  d.position = (position + kFrames) & kMask;
}

// The input low-pass over `count` samples (a sample late). The original
// runs four at a time, the first of each four rounding its first pole's
// sum differently, then one at a time for the rest.
void ProcessLowPass(ReverbLowPass& f, const float* in, float* out, uint32_t count) {
  float s1 = f.state1;
  float s2 = f.state2;
  out[0] = s2;
  const float pole = f.pole;
  const float rest = 1.0f - pole;
  const float gain = f.gain;
  uint32_t k = 0;
  if (count >= 4) {
    const float input_gain = gain * rest;
    for (; k + 4 <= (count & ~3u); k += 4) {
      for (uint32_t i = 0; i < 4; i++) {
        const float x = in[k + i];
        const float previous = s1;
        if (i == 0) {
          s1 = MulAdd(pole, s1, x * input_gain);
        } else {
          s1 = MulAdd(x * gain, rest, pole * s1);
        }
        s2 = MulAdd(input_gain, previous, pole * s2);
        out[k + i + 1] = s2;
      }
    }
  }
  if (k < count) {
    const float input_gain = rest * gain;
    for (; k < count; k++) {
      const float feedback2 = pole * s2;
      const float feedback1 = pole * s1;
      const float previous = s1;
      s1 = MulAdd(input_gain, in[k], feedback1);
      s2 = MulAdd(input_gain, previous, feedback2);
      out[k + 1] = s2;
    }
  }
  f.state1 = s1;
  f.state2 = s2;
}

// A tapped delay over a block: out0 = tap0 * gain0 + tap1 * gain1 (fused on
// the first), out2 = tap2 * gain2, both a sample late.
template <uint32_t kSize>
void ProcessTappedDelay(ReverbTappedDelay<kSize>& d, const float* in, float* out0, float* out2) {
  constexpr uint32_t kMask = kSize - 1;
  const uint32_t position = d.position;
  out0[0] = d.out0;
  out2[0] = d.out2;
  float sum = d.out0;
  float third = d.out2;
  for (uint32_t k = 0; k < kFrames; k++) {
    const float second = d.ring[(position - uint32_t(d.delay1) + k) & kMask] * d.gain1;
    const float first = d.ring[(position - uint32_t(d.delay0) + k) & kMask];
    const float last = d.ring[(position - uint32_t(d.delay2) + k) & kMask];
    d.ring[position + k] = in[k];
    third = last * d.gain2;
    out2[k + 1] = third;
    sum = MulAdd(first, d.gain0, second);
    out0[k + 1] = sum;
  }
  d.out0 = sum;
  d.out2 = third;
  d.position = (position + kFrames) & kMask;
}


// An allpass over samples [first, first + count) of a block, `x` read from
// `in` and the output written to `out` a sample late (in place when they're
// the same buffer: each input is read before its slot is written). The ring
// is written from `position` on.
template <uint32_t kSize>
float AllpassRun(ReverbAllpass<kSize>& a, const float* in, float* out, uint32_t first,
                 uint32_t count, uint32_t position, float carry) {
  constexpr uint32_t kMask = kSize - 1;
  const uint32_t delay = uint32_t(a.delay);
  for (uint32_t k = 0; k < count; k++) {
    const float x = in[first + k];
    out[first + k] = carry;
    const float tap = a.ring[(position - delay + k) & kMask];
    const float v = MulAdd(a.in_gain, tap, x);
    a.ring[(position + k) & kMask] = v;
    carry = MulAdd(a.out_gain, v, tap);
  }
  return carry;
}

// An allpass over a block in place (a sample late; the block's last output
// is also written one past the block).
template <uint32_t kSize>
void ProcessAllpass(ReverbAllpass<kSize>& a, float* buffer) {
  const uint32_t position = a.position;
  const float last = AllpassRun(a, buffer, buffer, 0, kFrames, position, a.out);
  a.out = last;
  buffer[kFrames] = last;
  a.position = (position + kFrames) & (kSize - 1);
}

// The 128-sample allpass: two halves, the second written from the ring's
// start (the position is always 0 here).
void ProcessAllpass128(ReverbAllpass<128>& a, float* buffer) {
  float carry = AllpassRun(a, buffer, buffer, 0, 128, a.position, a.out);
  carry = AllpassRun(a, buffer, buffer, 128, 128, 0, carry);
  a.out = carry;
  buffer[kFrames] = carry;
  a.position = 0;
}

// An allpass from `in` into `out` (a sample late; the block's last output is
// written one past the end of `in`, as the original leaves it).
template <uint32_t kSize>
void ProcessAllpassInto(ReverbAllpass<kSize>& a, float* in, float* out) {
  const uint32_t position = a.position;
  const float last = AllpassRun(a, in, out, 0, kFrames, position, a.out);
  a.out = last;
  in[kFrames] = last;
  a.position = (position + kFrames) & (kSize - 1);
}

// A two-tap delay over a block: each tap scaled, a sample late.
template <uint32_t kSize>
void ProcessTwoTapDelay(ReverbTwoTapDelay<kSize>& d, const float* in, float* out0, float* out1) {
  constexpr uint32_t kMask = kSize - 1;
  const uint32_t position = d.position;
  out0[0] = d.out0;
  out1[0] = d.out1;
  float first = d.out0;
  float second = d.out1;
  for (uint32_t k = 0; k < kFrames; k++) {
    const float tap0 = d.ring[(position - uint32_t(d.delay0) + k) & kMask];
    const float tap1 = d.ring[(position - uint32_t(d.delay1) + k) & kMask];
    first = tap0 * d.gain0;
    d.ring[position + k] = in[k];
    second = tap1 * d.gain1;
    out0[k + 1] = first;
    out1[k + 1] = second;
  }
  d.out0 = first;
  d.out1 = second;
  d.position = (position + kFrames) & kMask;
}

// The late loop's parts, a sample at a time. Each delay's tap is read
// before its new sample is written.
template <uint32_t kSize>
float Tap(const ReverbAllpass<kSize>& a) {
  return a.ring[(a.position - uint32_t(a.delay)) & (kSize - 1)];
}
template <uint32_t kSize>
float Tap(const ReverbAllpass2<kSize>& a) {
  return a.ring[(a.position - uint32_t(a.delay)) & (kSize - 1)];
}
template <typename Delay>
void Push(Delay& d, float value) {
  constexpr uint32_t kSize = sizeof(d.ring) / sizeof(d.ring[0]);
  d.ring[d.position] = value;
  d.position = (d.position + 1) & (kSize - 1);
}
template <uint32_t kSize>
void TapBoth(ReverbTwoTapDelay<kSize>& d, float* tap0, float* tap1) {
  *tap0 = d.ring[(d.position - uint32_t(d.delay0)) & (kSize - 1)];
  *tap1 = d.ring[(d.position - uint32_t(d.delay1)) & (kSize - 1)];
}
float Delayed(const float* history, int32_t select) { return history[select & 1]; }
void Shift(float* history, float value) {
  history[1] = history[0];
  history[0] = value;
}

// The early reflections' mix over a block: each side's taps from both inputs
// at the early gains, plus the other tapped delay's second output, at the
// input level.
struct EarlyBuffers {
  const float* taps_left;    // The left input's first tapped delay, after its allpass.
  const float* taps_right;
  const float* second_left;  // Its second output.
  const float* second_right;
  const float* early_left;   // The left input's long tapped delay, after its allpass.
  const float* early_right;
};
void MixEarly(const ReverbState& s, const EarlyBuffers& b, float* left, float* right) {
  const float level = s.input_gain;
  for (uint32_t k = 0; k < kFrames; k++) {
    right[k] = (MulAdd(b.taps_left[k], s.early_gain_left[0], b.early_right[k] * s.early_gain_right[1]) +
                b.second_right[k]) *
               level;
    if (k % 8 == 1) {
      left[k] = MulAdd(b.early_left[k], s.early_gain_left[1],
                       MulAdd(b.taps_right[k], s.early_gain_right[0], b.second_left[k])) *
                level;
    } else {
      left[k] = (MulAdd(b.taps_right[k], s.early_gain_right[0], b.early_left[k] * s.early_gain_left[1]) +
                 b.second_left[k]) *
                level;
    }
  }
}

// The late reverb's loop over a block. Its inputs: the early mix (both
// sides), the long tapped delays' second outputs and the reverb taps (both
// outputs of each side, which it overwrites with the loop's four outputs).
// Most parts take the part before them as it was a sample earlier.
struct LateBuffers {
  const float* early_left;
  const float* early_right;
  const float* second_left;
  const float* second_right;
  float* back_left;    // In: the left reverb taps' second; out: the back left.
  float* front_left;   // In: their first; out: the front left.
  float* back_right;
  float* front_right;
};
void RunLateLoop(ReverbState& s, const LateBuffers& b) {
  constexpr float kDelayGain = 8.0f;
  constexpr float kOutputGain = 2.0f;
  for (uint32_t k = 0; k < kFrames; k++) {
    // The parts' outputs from the last sample.
    const float damping_d = s.loop_damping_d.out;
    const float damping_c = s.loop_damping_c.out;
    const float delay_a_out0 = s.loop_delay_a.out0;
    const float delay_a_out1 = s.loop_delay_a.out1;
    const float delay_b_out0 = s.loop_delay_b.out0;
    const float delay_b_out1 = s.loop_delay_b.out1;
    const float delay_c_out0 = s.loop_delay_c.out0;
    const float delay_c_out1 = s.loop_delay_c.out1;
    const float delay_d_out0 = s.loop_delay_d.out0;
    const float delay_d_out1 = s.loop_delay_d.out1;
    const float feedforward_a2 = s.loop_feedforward_a2.out;
    const float feedforward_b2 = s.loop_feedforward_b2.out;
    const float back_left = b.back_left[k];
    const float front_left = b.front_left[k];
    const float back_right = b.back_right[k];
    const float front_right = b.front_right[k];

    // Branch A: the left reverb tap through two allpasses, a filter, a
    // shelf and a damping filter into delay A.
    {
      auto& a1 = s.loop_allpass_a1;
      const float tap = Tap(a1);
      const float w = (MulAdd(a1.in_gain, tap, damping_d) + damping_c) + front_left;
      Push(a1, w);
      const float a1_last = a1.out;
      a1.out = MulAdd(a1.out_gain, w, tap);

      auto& a2 = s.loop_allpass_a2;
      const float tap2 = Tap(a2);
      const float w2 = MulAdd(a2.in_gain, tap2, a1_last);
      Push(a2, w2);
      const float a2_last = a2.out;
      a2.out = MulAdd(a2.out_gain, w2, tap2);

      auto& ff = s.loop_feedforward_a;
      const float ff_x = b.second_left[k] + a2_last;
      const float ff_delayed = Delayed(ff.history, ff.select);
      const float ff_last = ff.out;
      Shift(ff.history, ff_x);
      ff.out = MulAdd(ff_delayed, ff.gain, ff_x);

      auto& shelf = s.loop_shelf_a;
      const float shelf_delayed = Delayed(shelf.history, shelf.select);
      const float shelf_last = shelf.out;
      const float shelf_w = MulAdd(shelf.b, shelf_delayed, ff_last);
      Shift(shelf.history, shelf_w);
      shelf.out = MulAdd(shelf_delayed, shelf.c, shelf_w * shelf.a);

      auto& damping = s.loop_damping_a;
      const float damping_delayed = Delayed(damping.history, damping.select);
      const float damping_last = damping.out;
      const float damping_w = MulAdd(damping_delayed, damping.feedback, shelf_last);
      Shift(damping.history, damping_w);
      damping.out = damping_w * damping.gain;

      auto& delay = s.loop_delay_a;
      float tap0, tap1;
      TapBoth(delay, &tap0, &tap1);
      delay.out0 = tap0 * delay.gain0;
      delay.out1 = tap1 * delay.gain1;
      Push(delay, damping_last * kDelayGain);

      auto& ff2 = s.loop_feedforward_a2;
      const float ff2_delayed = Delayed(ff2.history, ff2.select);
      ff2.out = ff2_delayed * ff2.gain;
      Shift(ff2.history, delay_a_out0);
    }

    // Branch B: the right reverb tap, the same way into delay B.
    {
      auto& b1 = s.loop_allpass_b1;
      const float tap = Tap(b1);
      const float w = MulAdd(b1.in_gain, tap, damping_d - damping_c) + front_right;
      Push(b1, w);
      const float b1_last = b1.out;
      b1.out = MulAdd(w, b1.out_gain, tap);

      auto& b2 = s.loop_allpass_b2;
      const float tap2 = Tap(b2);
      const float w2 = MulAdd(b2.in_gain, tap2, b1_last);
      Push(b2, w2);
      const float b2_last = b2.out;
      b2.out = MulAdd(w2, b2.out_gain, tap2);

      auto& ff = s.loop_feedforward_b;
      const float ff_x = b.second_right[k] + b2_last;
      const float ff_delayed = Delayed(ff.history, ff.select);
      const float ff_last = ff.out;
      Shift(ff.history, ff_x);
      ff.out = MulAdd(ff_delayed, ff.gain, ff_x);

      auto& shelf = s.loop_shelf_b;
      const float shelf_delayed = Delayed(shelf.history, shelf.select);
      const float shelf_last = shelf.out;
      const float shelf_w = MulAdd(shelf_delayed, shelf.b, ff_last);
      Shift(shelf.history, shelf_w);
      shelf.out = MulAdd(shelf.a, shelf_w, shelf_delayed * shelf.c);

      auto& damping = s.loop_damping_b;
      const float damping_delayed = Delayed(damping.history, damping.select);
      const float damping_last = damping.out;
      const float damping_w = MulAdd(damping_delayed, damping.feedback, shelf_last);
      Shift(damping.history, damping_w);
      damping.out = damping.gain * damping_w;

      auto& delay = s.loop_delay_b;
      float tap0, tap1;
      TapBoth(delay, &tap0, &tap1);
      delay.out0 = delay.gain0 * tap0;
      delay.out1 = tap1 * delay.gain1;
      Push(delay, damping_last * kDelayGain);

      auto& ff2 = s.loop_feedforward_b2;
      const float ff2_delayed = Delayed(ff2.history, ff2.select);
      ff2.out = ff2_delayed * ff2.gain;
      Shift(ff2.history, delay_b_out0);
    }

    // Branch C: the left reverb tap's first output and the feedforwards
    // through four allpasses into delay C, then its damping.
    {
      auto& c1 = s.loop_allpass_c1;
      const float tap = Tap(c1);
      const float w = (MulAdd(tap, c1.in_gain, back_right) + feedforward_b2) + feedforward_a2;
      Push(c1, w);
      const float c1_last = c1.out;
      c1.out = MulAdd(w, c1.out_gain, tap);

      auto& c2 = s.loop_allpass_c2;
      const float tap2 = Tap(c2);
      const float x2 = back_left + c1_last;
      Push(c2, MulAdd(tap2, c2.gain, x2));
      const float c2_last = c2.out;
      c2.out = MulAdd(c2.out_gain, x2, tap2 * c2.delay_gain);

      auto& c3 = s.loop_allpass_c3;
      const float tap3 = Tap(c3);
      const float w3 = MulAdd(tap3, c3.in_gain, c2_last);
      Push(c3, w3);
      const float c3_last = c3.out;
      c3.out = MulAdd(w3, c3.out_gain, tap3);

      auto& c4 = s.loop_allpass_c4;
      const float tap4 = Tap(c4);
      const float w4 = MulAdd(tap4, c4.in_gain, back_left) + c3_last;
      Push(c4, w4);
      const float c4_last = c4.out;
      c4.out = MulAdd(w4, c4.out_gain, tap4);

      auto& delay = s.loop_delay_c;
      float tap0, tap1;
      TapBoth(delay, &tap0, &tap1);
      delay.out0 = delay.gain0 * tap0;
      delay.out1 = delay.gain1 * tap1;
      Push(delay, b.second_left[k] + c4_last);

      auto& damping = s.loop_damping_c;
      const float damping_delayed = Delayed(damping.history, damping.select);
      Shift(damping.history, delay_c_out0);
      damping.out = MulAdd(damping_delayed, damping.feedback, damping.gain * delay_c_out0);
    }

    // Branch D: the right side's the same way into delay D.
    {
      auto& d1 = s.loop_allpass_d1;
      const float tap = Tap(d1);
      const float w = MulAdd(tap, d1.in_gain, feedforward_b2 - feedforward_a2) + back_left;
      Push(d1, w);
      const float d1_last = d1.out;
      d1.out = MulAdd(w, d1.out_gain, tap);

      auto& d2 = s.loop_allpass_d2;
      const float tap2 = Tap(d2);
      const float x2 = back_right + d1_last;
      Push(d2, MulAdd(tap2, d2.gain, x2));
      const float d2_last = d2.out;
      d2.out = MulAdd(x2, d2.out_gain, d2.delay_gain * tap2);

      auto& d3 = s.loop_allpass_d3;
      const float tap3 = Tap(d3);
      const float w3 = MulAdd(tap3, d3.in_gain, d2_last);
      Push(d3, w3);
      const float d3_last = d3.out;
      d3.out = MulAdd(d3.out_gain, w3, tap3);

      // The loop's outputs.
      b.front_right[k] = ((b.early_right[k] + delay_c_out1) + delay_b_out1) * kOutputGain;
      b.front_left[k] = ((b.early_left[k] + delay_d_out1) + delay_a_out1) * kOutputGain;
      b.back_left[k] = delay_a_out1;
      b.back_right[k] = delay_b_out1;

      auto& d4 = s.loop_allpass_d4;
      const float tap4 = Tap(d4);
      const float w4 = MulAdd(tap4, d4.in_gain, back_right) + d3_last;
      Push(d4, w4);
      const float d4_last = d4.out;
      d4.out = MulAdd(d4.out_gain, w4, tap4);

      auto& delay = s.loop_delay_d;
      float tap0, tap1;
      TapBoth(delay, &tap0, &tap1);
      delay.out0 = tap0 * delay.gain0;
      delay.out1 = delay.gain1 * tap1;
      Push(delay, b.second_right[k] + d4_last);

      auto& damping = s.loop_damping_d;
      const float damping_delayed = Delayed(damping.history, damping.select);
      Shift(damping.history, delay_d_out0);
      damping.out = MulAdd(damping_delayed, damping.feedback, damping.gain * delay_d_out0);
    }
  }
}

// One input's reflections path over a block. `taps` gets the first tapped
// delay's sum (after its allpass), `side` its other tap, `early` the long
// tapped delay's sum (after its allpass), `long_side` its other tap, and
// `front`/`back` the reverb taps.
struct InputPath {
  ReverbFadingDelay<16384>* delay;
  ReverbLowPass* low_pass;
  ReverbTappedDelay<512>* input_taps;
  ReverbAllpass<128>* input_allpass;
  ReverbTappedDelay<2048>* early_taps;
  ReverbAllpass<256>* early_allpass;
  ReverbAllpass<512>* early_allpass2;
  ReverbTwoTapDelay<1024>* reverb_taps;
};
struct PathBuffers {
  float* taps;
  float* side;
  float* early;
  float* long_side;
  float* diffused;
  float* back;    // The reverb taps' second (the late loop's back output).
  float* front;   // Their first (the late loop's front output).
};
void RunInputPath(const InputPath& p, const float* in, const PathBuffers& b) {
  float delayed[kFrames + 8];
  float filtered[kFrames + 8];
  ProcessReflectionsDelay(*p.delay, in, delayed);
  ProcessLowPass(*p.low_pass, delayed, filtered, kFrames);
  ProcessTappedDelay(*p.input_taps, filtered, b.taps, b.side);
  ProcessAllpass128(*p.input_allpass, b.taps);
  ProcessTappedDelay(*p.early_taps, b.taps, b.early, b.long_side);
  ProcessAllpass(*p.early_allpass, b.early);
  ProcessAllpassInto(*p.early_allpass2, b.early, b.diffused);
  ProcessTwoTapDelay(*p.reverb_taps, b.diffused, b.front, b.back);
}

// --- Set-up and parameters ---

// The conversion's tables (read-only data at 0x82047AE8 + the offset given).
// +132: the late loop's damping feedback, by unknown_44.
constexpr float kDampingFeedback[15] = {
    0.858459473f, 0.799255371f, 0.75189209f, 0.710449219f, 0.669006348f, 0.633483887f,
    0.603881836f, 0.574279785f, 0.550598145f, 0.526916504f, 0.503234863f, 0.485473633f,
    0.467712402f, 0.449951172f, 0.432189941f,
};
// +192: the reverb taps' first gain, by unknown_16 (left) and unknown_20 (right).
constexpr float kReverbTapGain[31] = {
    0.999000013f, 0.970000029f, 0.949999988f, 0.920000017f, 0.899999976f, 0.850000024f,
    0.800000012f, 0.75f, 0.699999988f, 0.600000024f, 0.5f, 0.550000012f,
    0.600000024f, 0.649999976f, 0.699999988f, 0.75f, 0.800000012f, 0.850000024f,
    0.899999976f, 0.949999988f, 0.99000001f, 0.949999988f, 0.899999976f, 0.850000024f,
    0.800000012f, 0.75f, 0.699999988f, 0.649999976f, 0.620000005f, 0.600000024f,
    0.600000024f,
};
// +316: the shelves' direct gain, by unknown_44.
constexpr float kShelfA[15] = {
    0.14151001f, 0.200714111f, 0.248077393f, 0.289520264f, 0.330963135f, 0.366485596f,
    0.396087646f, 0.425689697f, 0.449371338f, 0.473052979f, 0.496734619f, 0.51449585f,
    0.53225708f, 0.550018311f, 0.567779541f,
};
// +376: the reverb taps' second gain and delays C/D's second tap, by unknown_16/20.
constexpr float kReverbTapGain1[32] = {
    -0.999000013f, -0.999000013f, -0.999000013f, -0.999000013f, -0.999000013f, -0.999000013f,
    -0.999000013f, -0.999000013f, -0.999000013f, -0.999000013f, -0.999000013f, -0.949999988f,
    -0.899999976f, -0.850000024f, -0.800000012f, -0.75f, -0.699999988f, -0.600000024f,
    -0.5f, -0.449999988f, -0.5f, -0.550000012f, -0.600000024f, -0.649999976f,
    -0.699999988f, -0.75f, -0.800000012f, -0.850000024f, -0.899999976f, -0.949999988f,
    -0.999000013f, 0.0f,
};
// +504: the input taps' third gain, by unknown_8 (left) and unknown_12 (right).
constexpr float kInputTapGain2[32] = {
    -0.300000012f, -0.289999992f, -0.280000001f, -0.270000011f, -0.263999999f, -0.25f,
    -0.239999995f, -0.219999999f, -0.192000002f, -0.170000002f, -0.143999994f, -0.129999995f,
    -0.119999997f, -0.109999999f, -0.0960000008f, -0.0820000023f, -0.0719999969f, -0.0599999987f,
    -0.0480000004f, -0.0399999991f, -0.0350000001f, -0.0299999993f, -0.0250000004f, -0.0199999996f,
    -0.0149999997f, -0.00999999978f, -0.00700000022f, -0.00499999989f, -0.00240000011f, -0.00240000011f,
    -0.00240000011f, 0.0f,
};
// +632: the early mix's first gains, by unknown_12 (left) and unknown_8 (right).
constexpr float kEarlyGainA[32] = {
    -0.167999998f, -0.180000007f, -0.200000003f, -0.219999999f, -0.239999995f, -0.270000011f,
    -0.300000012f, -0.280000001f, -0.263999999f, -0.25f, -0.239999995f, -0.230000004f,
    -0.216000006f, -0.200000003f, -0.192000002f, -0.174999997f, -0.167999998f, -0.155000001f,
    -0.143999994f, -0.129999995f, -0.119999997f, -0.109999999f, -0.0960000008f, -0.0850000009f,
    -0.0719999969f, -0.0599999987f, -0.0480000004f, -0.0399999991f, -0.0299999993f, -0.0199999996f,
    -0.0120000001f, 0.0f,
};
// +760: the early mix's second gains, by unknown_8 (left) and unknown_12 (right).
constexpr float kEarlyGainB[32] = {
    -0.0240000002f, -0.0299999993f, -0.0359999985f, -0.0419999994f, -0.0480000004f, -0.0799999982f,
    -0.119999997f, -0.150000006f, -0.180000007f, -0.209999993f, -0.239999995f, -0.270000011f,
    -0.300000012f, -0.330000013f, -0.360000014f, -0.419999987f, -0.479999989f, -0.449999988f,
    -0.419999987f, -0.389999986f, -0.360000014f, -0.330000013f, -0.300000012f, -0.270000011f,
    -0.239999995f, -0.219999999f, -0.200000003f, -0.180000007f, -0.150000006f, -0.100000001f,
    -0.0599999987f, 0.0f,
};
// +888: the long taps' third gain (x -0.125) and delays A/B's second tap, by unknown_16/20.
constexpr float kEarlyTapGain2[32] = {
    0.125f, 0.140625f, 0.15625f, 0.171875f, 0.1875f, 0.21875f,
    0.25f, 0.296875f, 0.34375f, 0.375f, 0.40625f, 0.46875f,
    0.5f, 0.53125f, 0.5625f, 0.59375f, 0.625f, 0.65625f,
    0.6875f, 0.71875f, 0.75f, 0.765625f, 0.78125f, 0.796875f,
    0.8125f, 0.828125f, 0.8359375f, 0.84375f, 0.8515625f, 0.859375f,
    0.875f, 0.0f,
};
// +1016: the late feedforwards' gain, by low_shelf * 10 + unknown_36.
constexpr float kFeedforwardGain[130] = {
    -0.98815918f, -0.983428955f, -0.978942871f, -0.974304199f, -0.969909668f, -0.965515137f,
    -0.961242676f, -0.956970215f, -0.952789307f, -0.948730469f, -0.986236572f, -0.980712891f,
    -0.975463867f, -0.970062256f, -0.964935303f, -0.95980835f, -0.954833984f, -0.949829102f,
    -0.944946289f, -0.940216064f, -0.98425293f, -0.977966309f, -0.971954346f, -0.965820312f,
    -0.959960938f, -0.954101562f, -0.948364258f, -0.942657471f, -0.937103271f, -0.931671143f,
    -0.983276367f, -0.976593018f, -0.970214844f, -0.963653564f, -0.957427979f, -0.951202393f,
    -0.945159912f, -0.939086914f, -0.933166504f, -0.927398682f, -0.982299805f, -0.975219727f,
    -0.968444824f, -0.961547852f, -0.954956055f, -0.948364258f, -0.941925049f, -0.93548584f,
    -0.929229736f, -0.923126221f, -0.981506348f, -0.974121094f, -0.967041016f, -0.95980835f,
    -0.952941895f, -0.946044922f, -0.939331055f, -0.932617188f, -0.926086426f, -0.919708252f,
    -0.981109619f, -0.973571777f, -0.966339111f, -0.958984375f, -0.951934814f, -0.944915771f,
    -0.938049316f, -0.931182861f, -0.924530029f, -0.917999268f, -0.980712891f, -0.973022461f,
    -0.965637207f, -0.958099365f, -0.950927734f, -0.943756104f, -0.936767578f, -0.929748535f,
    -0.922943115f, -0.916290283f, -0.98034668f, -0.972473145f, -0.96496582f, -0.957275391f,
    -0.949951172f, -0.942626953f, -0.93548584f, -0.928344727f, -0.921386719f, -0.914611816f,
    -0.98034668f, -0.972473145f, -0.96496582f, -0.957275391f, -0.949951172f, -0.942626953f,
    -0.93548584f, -0.928344727f, -0.921386719f, -0.914611816f, -0.98034668f, -0.972473145f,
    -0.96496582f, -0.957275391f, -0.949951172f, -0.942626953f, -0.93548584f, -0.928344727f,
    -0.921386719f, -0.914611816f, -0.98034668f, -0.972473145f, -0.96496582f, -0.957275391f,
    -0.949951172f, -0.942626953f, -0.93548584f, -0.928344727f, -0.921386719f, -0.914611816f,
    -0.98034668f, -0.972473145f, -0.96496582f, -0.957275391f, -0.949951172f, -0.942626953f,
    -0.93548584f, -0.928344727f, -0.921386719f, -0.914611816f,
};
// +1536: the shelves' feedback, by low_shelf * 10 + unknown_36.
constexpr float kShelfB[130] = {
    0.98034668f, 0.972473145f, 0.96496582f, 0.957275391f, 0.949951172f, 0.942626953f,
    0.93548584f, 0.928344727f, 0.921386719f, 0.914611816f, 0.98034668f, 0.972473145f,
    0.96496582f, 0.957275391f, 0.949951172f, 0.942626953f, 0.93548584f, 0.928344727f,
    0.921386719f, 0.914611816f, 0.98034668f, 0.972473145f, 0.96496582f, 0.957275391f,
    0.949951172f, 0.942626953f, 0.93548584f, 0.928344727f, 0.921386719f, 0.914611816f,
    0.98034668f, 0.972473145f, 0.96496582f, 0.957275391f, 0.949951172f, 0.942626953f,
    0.93548584f, 0.928344727f, 0.921386719f, 0.914611816f, 0.98034668f, 0.972473145f,
    0.96496582f, 0.957275391f, 0.949951172f, 0.942626953f, 0.93548584f, 0.928344727f,
    0.921386719f, 0.914611816f, 0.98034668f, 0.972473145f, 0.96496582f, 0.957275391f,
    0.949951172f, 0.942626953f, 0.93548584f, 0.928344727f, 0.921386719f, 0.914611816f,
    0.98034668f, 0.972473145f, 0.96496582f, 0.957275391f, 0.949951172f, 0.942626953f,
    0.93548584f, 0.928344727f, 0.921386719f, 0.914611816f, 0.98034668f, 0.972473145f,
    0.96496582f, 0.957275391f, 0.949951172f, 0.942626953f, 0.93548584f, 0.928344727f,
    0.921386719f, 0.914611816f, 0.98034668f, 0.972473145f, 0.96496582f, 0.957275391f,
    0.949951172f, 0.942626953f, 0.93548584f, 0.928344727f, 0.921386719f, 0.914611816f,
    0.980712891f, 0.972839355f, 0.965637207f, 0.958099365f, 0.950927734f, 0.943756104f,
    0.936767578f, 0.929748535f, 0.922943115f, 0.916290283f, 0.981109619f, 0.973571777f,
    0.966339111f, 0.958984375f, 0.951934814f, 0.944915771f, 0.938049316f, 0.931182861f,
    0.924530029f, 0.917999268f, 0.981903076f, 0.97467041f, 0.96774292f, 0.960662842f,
    0.953948975f, 0.94720459f, 0.940643311f, 0.934051514f, 0.92767334f, 0.921417236f,
    0.982696533f, 0.975769043f, 0.969024658f, 0.962371826f, 0.955932617f, 0.949493408f,
    0.943206787f, 0.936920166f, 0.93081665f, 0.924835205f,
};
// +2056: the shelves' delayed gain, by high_shelf * 15 + unknown_44.
constexpr float kShelfC[136] = {
    0.00421142997f, 0.0209350605f, 0.100891113f, 0.0994262695f, 0.0911254883f, 0.0785522535f,
    0.0641479492f, 0.0462951697f, 0.0294494592f, 0.0103149395f, 0.467437744f, 0.485473633f,
    0.503601074f, 0.52166748f, 0.555389404f, 0.00180054002f, 0.0320129395f, 0.038970951f,
    0.0393676795f, 0.0338439904f, 0.0241394006f, 0.0124206496f, 0.292816162f, 0.317108154f,
    0.341552734f, 0.36618042f, 0.384613037f, 0.403259277f, 0.421905518f, 0.440582275f,
    -0.00659180013f, 0.00259398995f, 0.00653075986f, 0.00585938012f, 0.000427249994f, 0.14050293f,
    0.167755127f, 0.195831299f, 0.218811035f, 0.242156982f, 0.270507812f, 0.283996582f,
    0.302185059f, 0.320526123f, 0.341918945f, -0.0634460375f, -0.0569458008f, -0.0423889197f,
    -0.0240783691f, -0.00140380999f, 0.0209655799f, 0.04150391f, 0.0636291504f, 0.0823364332f,
    0.101776123f, 0.12210083f, 0.13772583f, 0.153778076f, 0.170196533f, 0.186920166f,
    -0.0909118727f, -0.103637703f, -0.105133057f, -0.100708008f, -0.0915222168f, -0.0801086426f,
    -0.0682983398f, -0.054595951f, -0.0422363319f, -0.0287475605f, -0.0142211895f, -0.0026855499f,
    0.00939941034f, 0.0186157208f, 0.035247799f, -0.104400627f, -0.127471924f, -0.138519287f,
    -0.143005371f, -0.142974854f, -0.139434814f, -0.134155273f, -0.126831055f, -0.119567871f,
    -0.111022949f, -0.101379387f, -0.0933837891f, -0.0847167969f, -0.0754394531f, -0.0657348633f,
    -0.113708504f, -0.145507812f, -0.164581299f, -0.176727295f, -0.184814453f, -0.188873291f,
    -0.189483643f, -0.188415527f, -0.186218262f, -0.182739258f, -0.178131104f, -0.173828125f,
    -0.168914795f, -0.163391113f, -0.157165527f, -0.11819458f, -0.154083252f, -0.177185059f,
    -0.193328857f, -0.205718994f, -0.213378906f, -0.217712402f, -0.220153809f, -0.22076416f,
    -0.220275879f, -0.218566895f, -0.216522217f, -0.213867188f, -0.210540771f, -0.206604004f,
    -0.120483398f, -0.158477783f, -0.183685303f, -0.201904297f, -0.21661377f, -0.226409912f,
    -0.23260498f, -0.236999512f, -0.239257812f, -0.240325928f, -0.240356445f, -0.239532471f,
    -0.238098145f, -0.236053467f, -0.233428955f, 0.0f,
};
// +2600: the dampings' gain, by high_shelf * 15 + unknown_44.
constexpr float kDampingGain[136] = {
    0.121368408f, 0.113189697f, 0.0888366699f, 0.0930175781f, 0.0979919434f, 0.102935791f,
    0.107574463f, 0.112731934f, 0.11730957f, 0.122314453f, 0.0643920898f, 0.0643005371f,
    0.0642089769f, 0.0641479492f, 0.0640563965f, 0.123413093f, 0.107788093f, 0.108032227f,
    0.110015869f, 0.11340332f, 0.117248543f, 0.121185303f, 0.0740356371f, 0.0732727125f,
    0.0725708008f, 0.0719299316f, 0.071502693f, 0.071105957f, 0.0707397535f, 0.0703735426f,
    0.131103516f, 0.123382568f, 0.121795647f, 0.122497559f, 0.124816887f, 0.0903320312f,
    0.0877990723f, 0.0856018066f, 0.0840454102f, 0.0826721191f, 0.0812988281f, 0.0805358887f,
    0.0797119066f, 0.0789489672f, 0.0782470703f, 0.226623535f, 0.174530029f, 0.150756836f,
    0.136352539f, 0.125518799f, 0.118225098f, 0.113128662f, 0.108734131f, 0.105621338f,
    0.102844238f, 0.100311279f, 0.0986022875f, 0.0969543532f, 0.0954589769f, 0.0940246582f,
    0.349639893f, 0.258544922f, 0.216949463f, 0.191680908f, 0.172790527f, 0.159973145f,
    0.151062012f, 0.1434021f, 0.137969971f, 0.133087158f, 0.128692627f, 0.125640869f,
    0.122833252f, 0.120178223f, 0.117675781f, 0.472625732f, 0.34262085f, 0.28314209f,
    0.247070312f, 0.220092773f, 0.201782227f, 0.189025879f, 0.178070068f, 0.170318604f,
    0.163330078f, 0.157043457f, 0.152709961f, 0.148651123f, 0.144866943f, 0.141326904f,
    0.636993408f, 0.454589844f, 0.371459961f, 0.320922852f, 0.28314209f, 0.257507324f,
    0.239654541f, 0.224273682f, 0.213470459f, 0.203704834f, 0.194915771f, 0.188781738f,
    0.183105469f, 0.177825928f, 0.172851562f, 0.759338379f, 0.538513184f, 0.4375f,
    0.376373291f, 0.330352783f, 0.299255371f, 0.277618408f, 0.25894165f, 0.245758057f,
    0.233947754f, 0.223236084f, 0.21585083f, 0.208984375f, 0.202545166f, 0.196502686f,
    0.84173584f, 0.594482422f, 0.481750488f, 0.413146973f, 0.361877441f, 0.327087402f,
    0.302886963f, 0.282043457f, 0.26739502f, 0.254119873f, 0.242218018f, 0.233917236f,
    0.226196289f, 0.218994141f, 0.212280273f, 0.0f,
};
// +3144: the allpasses' gain, by the diffusion (0..15).
constexpr float kDiffusionGain[16] = {
    0.0f, 0.015625f, 0.03125f, 0.046875f, 0.0703125f, 0.09375f,
    0.125f, 0.15625f, 0.1953125f, 0.234375f, 0.2734375f, 0.3125f,
    0.375f, 0.4375f, 0.5f, 0.625f,
};

template <size_t kCount>
float Entry(const float (&table)[kCount], int32_t index) {
  // The original reads past a table for settings no preset makes; those read 0 here.
  return index >= 0 && size_t(index) < kCount ? table[index] : 0.0f;
}

// The nearest prime from the library's table (1 below 2, 9973 at most).
uint32_t NearestPrime(uint32_t n);

// A delay part's ring filled with its initial value, from position 0.
template <typename Part>
void Clear(Part& part) {
  for (float& sample : part.ring) {
    sample = part.initial;
  }
  part.position = 0;
}

template <uint32_t kSize>
void SetUpAllpass(ReverbAllpass<kSize>& a, int32_t delay, float out_gain, float in_gain) {
  a.delay = delay;
  a.out_gain = out_gain;
  a.in_gain = in_gain;
  a.out = 0.0f;
  a.initial = 0.0f;
  Clear(a);
}
template <uint32_t kSize>
void SetUpAllpass2(ReverbAllpass2<kSize>& a, int32_t delay, float out_gain, float gain,
                   float delay_gain) {
  a.delay = delay;
  a.out_gain = out_gain;
  a.gain = gain;
  a.delay_gain = delay_gain;
  a.out = 0.0f;
  a.initial = 0.0f;
  Clear(a);
}
template <uint32_t kSize>
void SetUpTwoTap(ReverbTwoTapDelay<kSize>& d, int32_t delay0, float gain0, int32_t delay1,
                 float gain1) {
  d.delay0 = delay0;
  d.gain0 = gain0;
  d.out0 = 0.0f;
  d.delay1 = delay1;
  d.gain1 = gain1;
  d.out1 = 0.0f;
  d.initial = 0.0f;
  Clear(d);
}
template <uint32_t kSize>
void SetUpTapped(ReverbTappedDelay<kSize>& d, int32_t delay0, float gain0, int32_t delay1,
                 float gain1, int32_t delay2, float gain2) {
  d.delay0 = delay0;
  d.gain0 = gain0;
  d.out0 = 0.0f;
  d.delay1 = delay1;
  d.gain1 = gain1;
  d.unknown_20 = 0.0f;
  d.delay2 = delay2;
  d.gain2 = gain2;
  d.out2 = 0.0f;
  d.initial = 0.0f;
  Clear(d);
}
template <uint32_t kSize>
void SetUpFadingDelay(ReverbFadingDelay<kSize>& d, float sample_rate, int32_t delay) {
  d.sample_rate = sample_rate;
  d.fade = 0.0f;
  d.delay = delay;
  d.old_delay = delay;
  d.target_delay = delay;
  d.last = 0.0f;
  d.initial = 0.0f;
  Clear(d);
}
void SetUpFeedforward(ReverbFeedforward& f, float gain) {
  f = {};
  f.select = 1;
  f.gain = gain;
}
void SetUpShelf(ReverbShelf& f, float a, float b, float c) {
  f = {};
  f.select = 1;
  f.a = a;
  f.b = b;
  f.c = c;
}
void SetUpFilter(ReverbFilter& f, float gain, float feedback) {
  f = {};
  f.select = 1;
  f.gain = gain;
  f.feedback = feedback;
}

// The low-pass's gain and pole from its cutoff and its two levels (dB):
// the levels' sum is split by their shares, the gain is the square root of
// one share's level, and the pole puts the cutoff where the response falls
// by it.
void ComputeLowPass(ReverbLowPass& f, const ReverbMath& math) {
  const float total = f.unknown_12 + f.unknown_8;
  const float share = total >= 0.0f ? 1.0f : f.unknown_8 / total;
  const float rest = 1.0f - share;
  const double omega = double(f.cutoff) * 6.283185308 / double(f.sample_rate);
  const float rest_level = (rest * total) * 0.1f;
  const float angle = float(omega);
  const float rest_gain = float(math.pow(10.0, double(rest_level)));
  const float gain = float(math.pow(double(rest_gain), 0.5));
  const float level = (share * total) * 0.05f;
  f.gain = float(math.pow(10.0, double(level)));
  f.gain = float(math.pow(double(f.gain), 0.5));
  if (gain >= 0.995f) {
    f.pole = 0.0f;
    return;
  }
  const float c = float(math.cos(double(angle)));
  const float gain_squared = gain * gain;
  const float c_squared = c * c;
  const float c_gain = c * gain;
  const double one_minus_c = 1.0 - double(c);
  const double one_minus_gain = 1.0 - double(gain);
  const double one_minus_c_squared = 1.0 - double(c_squared);
  const double one_minus_c_gain = 1.0 - double(c_gain);
  const double a = one_minus_c * double(gain);
  const double b = one_minus_c_squared * double(gain_squared);
  const double root = std::sqrt(std::fma(a, 2.0, -b));
  f.pole = float(one_minus_c_gain - root) / float(one_minus_gain);
}

void ConstructState(ReverbState& s, const ReverbMath& math) {
  constexpr float kTap[] = {
      0.200000003f, 0.400000006f, -0.00100000005f, 0.375f, 0.200000003f, 0.600000024f,
      0.0500000007f, 0.5f, 0.5f, -0.699999988f, 0.0437499993f, -0.0125000002f,
      -0.0675000027f, -0.998449981f, 0.23906f, 0.984529972f, -0.0900999978f, 0.200599998f,
      0.760940015f, 0.617999971f, 0.5f, 0.999899983f, 0.600000024f, 0.617999971f,
      0.617999971f, 0.617999971f, 0.5f, 0.300000012f, 0.300000012f, -0.300000012f,
      -0.300000012f, 0.308999985f};
  // The table's words, by their byte offset.
  auto t = [&](int offset) { return kTap[offset / 4]; };

  s.unknown_0 = 0x820476DC;
  ReverbSettings& settings = s.settings;
  settings.reflections_delay = 5;
  settings.reverb_delay = 5;
  settings.unknown_8 = 6;
  settings.unknown_12 = 6;
  settings.diffusion_left = 8;
  settings.diffusion_right = 8;
  settings.low_shelf = 8;
  settings.unknown_36 = 4;
  settings.high_shelf = 8;
  settings.unknown_44 = 4;
  settings.back_delay = 5;
  settings.hf_reference = 5000.0f;
  settings.room = 0.0f;
  settings.room_hf = 0.0f;
  settings.reflections = 0.0f;
  settings.reverb = 0.0f;
  settings.decay_time = 1.0f;
  settings.density = 100.0f;
  settings.size = 100.0f;
  s.sample_rate = 48000.0f;
  s.wet = 1.0f;
  s.input_gain = float(math.pow(10.0, 0.0));
  s.input_mode = 0;

  for (auto& delay : s.reflections_delay) {
    SetUpFadingDelay(delay, 48000.0f, 40);
  }
  for (auto& f : s.input_low_pass) {
    f.sample_rate = s.sample_rate;
    f.cutoff = s.sample_rate * 0.5f;
    f.unknown_8 = 0.0f;
    f.unknown_12 = 0.0f;
    f.gain = 0.0f;
    f.pole = 0.0f;
    ComputeLowPass(f, math);
  }
  s.early_gain_left[0] = t(44);
  s.early_gain_left[1] = t(48);
  s.early_gain_right[0] = t(44);
  s.early_gain_right[1] = t(48);
  SetUpTapped(s.input_taps_left, 509, t(0), 508, t(4), 1, t(8));
  SetUpTapped(s.input_taps_right, 509, t(0), 508, t(4), 1, t(8));
  SetUpAllpass(s.input_allpass_left, 83, -0.375f, t(12));
  SetUpAllpass(s.input_allpass_right, 97, -0.375f, t(12));
  SetUpTapped(s.early_taps_left, 2039, t(0), 2038, t(20), 600, 0.05f);
  SetUpTapped(s.early_taps_right, 1297, t(0), 1296, t(20), 600, 0.05f);
  SetUpAllpass(s.early_allpass_left, 211, -0.5f, 0.5f);
  SetUpAllpass(s.early_allpass_right, 223, -0.5f, 0.5f);
  SetUpAllpass(s.early_allpass2_left, 311, -0.5f, 0.5f);
  SetUpAllpass(s.early_allpass2_right, 293, -0.5f, 0.5f);
  SetUpTwoTap(s.reverb_taps_left, 1020, t(36), 1, t(40));
  SetUpTwoTap(s.reverb_taps_right, 1020, t(36), 1, t(40));

  SetUpAllpass(s.loop_allpass_a1, 409, -0.618f, t(76));
  SetUpAllpass(s.loop_allpass_a2, 257, -0.5f, 0.5f);
  SetUpFeedforward(s.loop_feedforward_a, t(52));
  SetUpShelf(s.loop_shelf_a, t(56), t(60), t(64));
  SetUpFilter(s.loop_damping_a, t(68), t(72));
  const float loop_gain = float(math.pow(10.0, 0.0)) * t(84);
  SetUpTwoTap(s.loop_delay_a, 3432, 1.0f, 3432, loop_gain);
  SetUpFeedforward(s.loop_feedforward_a2, t(20));
  SetUpAllpass(s.loop_allpass_b1, 383, -0.618f, t(76));
  SetUpAllpass(s.loop_allpass_b2, 233, -0.5f, 0.5f);
  SetUpFeedforward(s.loop_feedforward_b, t(52));
  SetUpShelf(s.loop_shelf_b, t(56), t(60), t(64));
  SetUpFilter(s.loop_damping_b, t(68), t(72));
  SetUpTwoTap(s.loop_delay_b, 3820, 1.0f, 3820, float(math.pow(10.0, 0.0)) * t(84));
  SetUpFeedforward(s.loop_feedforward_b2, t(20));
  SetUpAllpass(s.loop_allpass_c1, 1511, -0.618f, t(76));
  SetUpAllpass2(s.loop_allpass_c2, 1061, t(76), t(76), -0.618f);
  SetUpAllpass(s.loop_allpass_c3, 853, -0.618f, t(76));
  SetUpAllpass(s.loop_allpass_c4, 541, -0.5f, 0.5f);
  SetUpTwoTap(s.loop_delay_c, 1510, 1.0f, 1510, float(math.pow(10.0, 0.0)) * t(84));
  SetUpFilter(s.loop_damping_c, 0.3f, 0.3f);
  SetUpAllpass(s.loop_allpass_d1, 1657, -0.618f, t(76));
  SetUpAllpass2(s.loop_allpass_d2, 1103, t(76), t(76), -0.618f);
  SetUpAllpass(s.loop_allpass_d3, 887, -0.618f, t(76));
  SetUpAllpass(s.loop_allpass_d4, 491, -0.5f, 0.5f);
  SetUpTwoTap(s.loop_delay_d, 1438, 1.0f, 1438, float(math.pow(10.0, 0.0)) * t(84));
  SetUpFilter(s.loop_damping_d, t(120), t(120));
  SetUpAllpass(s.output_allpass_left[0], 131, -0.309f, t(124));
  SetUpAllpass(s.output_allpass_left[1], 113, -0.309f, t(124));
  SetUpAllpass(s.output_allpass_right[0], 107, -0.309f, t(124));
  SetUpAllpass(s.output_allpass_right[1], 127, -0.309f, t(124));
  for (auto& delay : s.back_delay) {
    SetUpFadingDelay(delay, 48000.0f, 20);
  }
}

// The I3DL2 preset in the effect's settings (with the library's defaults
// for the rest): levels from hundredths of a dB to dB, the delays in whole
// ms (the reflections' 1-299, the reverb's below 85), the decay's
// high-frequency ratio as a shelf step, the diffusion as 0-15.
ReverbSettings SettingsFromPreset(const ReverbPreset& p, const ReverbMath& math) {
  ReverbSettings s{};
  s.back_delay = 5;
  s.unknown_8 = 6;
  s.unknown_12 = 6;
  s.unknown_16 = 27;
  s.unknown_20 = 27;
  s.size = 100.0f;
  s.room = float(double(p.room)) * 0.01f;
  s.unknown_36 = 4;
  s.unknown_44 = 6;
  s.room_hf = float(double(p.room_hf)) * 0.01f;
  // The decay's high frequencies: a ratio of 1 or more raises the low
  // shelf, below 1 the high shelf, in steps of a quarter decade.
  auto step = [](int32_t i) { return i < -8 ? 0 : i < 0 ? i + 8 : 8; };
  if (p.decay_hf_ratio >= 1.0f) {
    s.high_shelf = 8;
    const float decades = float(math.log10(double(p.decay_hf_ratio)));
    s.low_shelf = step(base::TruncateToInt32(double(decades) * -4.0));
    s.decay_time = p.decay_time * p.decay_hf_ratio;
  } else {
    s.low_shelf = 8;
    const float decades = float(math.log10(double(p.decay_hf_ratio)));
    s.high_shelf = step(base::TruncateToInt32(double(decades) * 4.0));
    s.decay_time = p.decay_time;
  }
  s.reflections = float(double(p.reflections)) * 0.01f;
  float reflections_ms = p.reflections_delay * 1000.0f;
  if (reflections_ms >= 300.0f) {
    reflections_ms = 300.0f - 1.0f;
  }
  if (!(reflections_ms > 1.0f)) {
    reflections_ms = 1.0f;
  }
  s.reflections_delay = int32_t(TruncateToInt64(reflections_ms));
  s.reverb = float(double(p.reverb)) * 0.01f;
  float reverb_ms = p.reverb_delay * 1000.0f;
  if (reverb_ms >= 85.0f) {
    reverb_ms = 85.0f - 1.0f;
  }
  s.reverb_delay = int32_t(TruncateToInt64(reverb_ms));
  s.diffusion_left = int32_t(TruncateToInt64(p.diffusion * 0.15f));
  s.diffusion_right = s.diffusion_left;
  s.density = p.density;
  s.hf_reference = p.hf_reference;
  return s;
}

// Milliseconds as samples (1 for 0).
int32_t Samples(int32_t ms, float sample_rate) {
  if (ms == 0) {
    return 1;
  }
  return int32_t(TruncateToInt64((float(double(uint32_t(ms))) * sample_rate) * 0.001f));
}

// A delay part's new length: taken now with a new fade when no fade is
// running, else when the running fade ends.
template <uint32_t kSize>
void Retarget(ReverbFadingDelay<kSize>& d, int32_t delay) {
  d.target_delay = delay;
  if (d.old_delay == d.delay) {
    d.delay = delay;
    d.fade = 1.0f;
  }
}

// The settings into the parts: the lengths (primes, scaled by the size and
// the density), the late loop's decay from the decay time and the loop's
// length, the gains from the tables, the levels, the low-passes and the
// delays.
void ApplySettings(ReverbState& state, const ReverbSettings& s, const ReverbMath& math) {
  state.settings = s;
  const float rate = state.sample_rate;

  // The late delays' second taps: the reverb delay.
  uint32_t reverb_delay = 1;
  if (s.reverb_delay != 0) {
    reverb_delay = uint32_t(
        TruncateToInt64((state.sample_rate * float(double(uint32_t(s.reverb_delay)))) * 0.001f));
  }
  reverb_delay = NearestPrime(reverb_delay);
  if (reverb_delay > 4095) {
    reverb_delay = 4095;
  }
  state.loop_delay_d.delay1 = int32_t(reverb_delay);
  state.loop_delay_a.delay1 = int32_t(reverb_delay);
  state.loop_delay_b.delay1 = int32_t(reverb_delay);
  state.loop_delay_c.delay1 = int32_t(reverb_delay);

  // The size scales every length; the density shortens the loop's parts in
  // quarters (each of four scales grows from 0 to 1 over its quarter).
  float size;
  if (s.size >= 50.0f) {
    size = ((s.size * 0.01f) * state.sample_rate) * 2.0833333e-05f;
  } else {
    size = ((MulAdd(s.size, 0.4f, 30.0f) * 0.01f) * state.sample_rate) * 2.0833333e-05f;
  }
  if (size < 0.3f) {
    size = 0.3f;
  }
  float scale = size * 2.0f;
  if (scale < 0.3f) {
    scale = 0.3f;
  } else if (scale > 1.0f) {
    scale = 1.0f;
  }
  float density1, density2, density3, density4;  // The quarters, highest first.
  if (s.density >= 75.0f) {
    density1 = (s.density - 75.0f) * 0.04f;
    density2 = density3 = density4 = 1.0f;
  } else if (s.density >= 50.0f) {
    density1 = 0.0f;
    density2 = (s.density - 50.0f) * 0.04f;
    density3 = density4 = 1.0f;
  } else if (s.density >= 25.0f) {
    density1 = density2 = 0.0f;
    density3 = (s.density - 25.0f) * 0.04f;
    density4 = 1.0f;
  } else {
    density1 = density2 = density3 = 0.0f;
    density4 = s.density * 0.04f;
  }
  auto length = [](float x) { return NearestPrime(uint32_t(TruncateToInt64(x))); };
  auto at_least_1 = [](uint32_t n) { return n == 0 ? 1u : n; };

  const uint32_t input_taps = length(scale * 509.0f);
  state.input_taps_left.delay0 = int32_t(input_taps);
  state.input_taps_left.delay1 = int32_t(input_taps - 1);
  const uint32_t early_left = length(scale * 2039.0f);
  state.early_taps_left.delay0 = int32_t(early_left);
  state.early_taps_left.delay1 = int32_t(early_left - 1);
  const float reverb_tap = float(double(uint32_t(s.reverb_delay == 0 ? 1020 : 9)));
  const uint32_t reverb_taps = uint32_t(TruncateToInt64(reverb_tap * scale));
  state.reverb_taps_left.delay0 = int32_t(NearestPrime(reverb_taps));
  state.input_taps_right.delay0 = int32_t(NearestPrime(uint32_t(TruncateToInt64(scale * 509.0f))));
  state.input_taps_right.delay1 = state.input_taps_right.delay0 - 1;
  const uint32_t early_right = length(scale * 1297.0f);
  state.early_taps_right.delay0 = int32_t(early_right);
  state.early_taps_right.delay1 = int32_t(early_right - 1);
  state.reverb_taps_right.delay0 = int32_t(NearestPrime(reverb_taps));

  const float scale1 = density1 * scale;
  state.loop_allpass_a1.delay = int32_t(at_least_1(length(scale1 * 409.0f)));
  state.loop_allpass_a2.delay = int32_t(length(scale * 257.0f));
  state.loop_delay_a.delay0 = int32_t(at_least_1(length((density1 * size) * 3432.0f)));
  state.loop_allpass_b1.delay = int32_t(at_least_1(length(scale1 * 383.0f)));
  state.loop_allpass_b2.delay = int32_t(length(scale * 233.0f));
  state.loop_delay_b.delay0 = int32_t(at_least_1(length((density2 * size) * 3820.0f)));
  const float scale3 = density3 * scale;
  state.loop_allpass_c1.delay = int32_t(at_least_1(length(scale3 * 1511.0f)));
  const float scale2 = density2 * scale;
  state.loop_allpass_c2.delay = int32_t(at_least_1(length(scale2 * 1061.0f)) - 1);
  state.loop_allpass_c3.delay = int32_t(length(scale * 853.0f));
  state.loop_allpass_c4.delay = int32_t(at_least_1(length(scale1 * 541.0f)));
  state.loop_delay_c.delay0 = int32_t(at_least_1(length((density4 * size) * 1510.0f)));
  state.loop_allpass_d1.delay = int32_t(at_least_1(length(scale3 * 1657.0f)));
  state.loop_allpass_d2.delay = int32_t(at_least_1(length(scale2 * 1103.0f)));
  state.loop_allpass_d3.delay = int32_t(at_least_1(length(scale1 * 887.0f)));
  state.loop_allpass_d4.delay = int32_t(length(scale1 * 491.0f));
  state.loop_delay_d.delay0 = int32_t(at_least_1(length(size * 1438.0f)));

  // The loop's decay a pass: 60 dB over the decay time, for half the loop's
  // total length.
  const uint32_t loop_length =
      uint32_t(state.loop_allpass_d3.delay) + uint32_t(state.loop_allpass_d4.delay) +
      uint32_t(state.loop_allpass_d2.delay) + uint32_t(state.loop_allpass_d1.delay) +
      uint32_t(state.loop_delay_c.delay0) + uint32_t(state.loop_allpass_c4.delay) +
      uint32_t(state.loop_allpass_c3.delay) + uint32_t(state.loop_allpass_c2.delay) +
      uint32_t(state.loop_allpass_c1.delay) + uint32_t(state.loop_delay_b.delay0) +
      uint32_t(state.loop_allpass_b2.delay) + uint32_t(state.loop_allpass_b1.delay) +
      uint32_t(state.loop_delay_a.delay0) + uint32_t(state.loop_allpass_a2.delay) +
      uint32_t(state.loop_allpass_a1.delay) + uint32_t(state.loop_delay_d.delay0);
  const float loop_seconds = float(double(loop_length >> 1)) / rate;
  const double decay = math.pow(10.0, -3.0 / (double(s.decay_time) / double(loop_seconds)));

  const int32_t left = s.unknown_16;
  const int32_t right = s.unknown_20;
  const float decay_gain = float(std::sqrt(decay * 0.5));
  const float loop_level = float(std::fma(-double(decay_gain), double(0.63f), double(0.9f)));
  const float diffusion_left = Entry(kDiffusionGain, s.diffusion_left);
  const float diffusion_right = Entry(kDiffusionGain, s.diffusion_right);
  const float reverb_gain_left = Entry(kReverbTapGain, left) * loop_level;
  const float reverb_gain1_left = Entry(kReverbTapGain1, left) * loop_level;
  const float reverb_gain_right = Entry(kReverbTapGain, right) * loop_level;
  const float reverb_gain1_right = Entry(kReverbTapGain1, right) * loop_level;
  const int32_t low = s.low_shelf * 10 + s.unknown_36;
  const int32_t high = s.high_shelf * 15 + s.unknown_44;

  // The reflections' delay (crossfaded to).
  const int32_t reflections = Samples(s.reflections_delay, state.sample_rate);
  Retarget(state.reflections_delay[0], reflections);
  Retarget(state.reflections_delay[1], reflections);

  auto set_allpass = [](auto& a, float gain) {
    a.in_gain = gain;
    a.out_gain = -gain;
  };
  state.input_taps_left.gain0 = 0.2f;
  state.input_taps_left.gain1 = 0.4f;
  state.input_taps_left.gain2 = Entry(kInputTapGain2, s.unknown_8);
  set_allpass(state.input_allpass_left, diffusion_left);
  state.early_taps_left.gain0 = 0.2f;
  state.early_taps_left.gain1 = 0.6f;
  state.early_taps_left.gain2 = Entry(kEarlyTapGain2, left) * -0.125f;
  set_allpass(state.early_allpass_left, diffusion_left);
  set_allpass(state.early_allpass2_left, diffusion_left);
  state.early_gain_left[0] = Entry(kEarlyGainA, s.unknown_12);
  state.reverb_taps_left.gain0 = reverb_gain_left;
  state.input_taps_right.gain0 = 0.2f;
  state.early_gain_left[1] = Entry(kEarlyGainB, s.unknown_8);
  state.reverb_taps_left.gain1 = reverb_gain1_left;
  state.input_taps_right.gain1 = 0.4f;
  state.input_taps_right.gain2 = Entry(kInputTapGain2, s.unknown_12);
  set_allpass(state.input_allpass_right, diffusion_left);
  state.early_taps_right.gain0 = 0.2f;
  state.early_taps_right.gain1 = 0.6f;
  state.early_taps_right.gain2 = Entry(kEarlyTapGain2, right) * -0.125f;
  set_allpass(state.early_allpass_right, diffusion_left);
  set_allpass(state.early_allpass2_right, diffusion_left);
  state.reverb_taps_right.gain1 = reverb_gain1_right;
  state.reverb_taps_right.gain0 = reverb_gain_right;
  state.early_gain_right[0] = Entry(kEarlyGainA, s.unknown_8);
  state.early_gain_right[1] = Entry(kEarlyGainB, s.unknown_12);

  // The late loop's allpasses (the input ones), filters and feedforwards.
  set_allpass(state.loop_allpass_a1, diffusion_right);
  set_allpass(state.loop_allpass_a2, diffusion_right);
  set_allpass(state.loop_allpass_b1, diffusion_right);
  set_allpass(state.loop_allpass_b2, diffusion_right);
  set_allpass(state.loop_allpass_c4, diffusion_right);
  set_allpass(state.loop_allpass_d4, diffusion_right);
  for (ReverbShelf* shelf : {&state.loop_shelf_a, &state.loop_shelf_b}) {
    shelf->a = Entry(kShelfA, s.unknown_44);
    shelf->b = Entry(kShelfB, low);
    shelf->c = Entry(kShelfC, high);
  }
  for (ReverbFilter* damping : {&state.loop_damping_a, &state.loop_damping_b}) {
    damping->feedback = Entry(kDampingFeedback, s.unknown_44);
    damping->gain = Entry(kDampingGain, high);
  }
  state.loop_feedforward_a.gain = Entry(kFeedforwardGain, low);
  state.loop_feedforward_b.gain = Entry(kFeedforwardGain, low);
  state.loop_feedforward_a2.gain = decay_gain;
  state.loop_feedforward_b2.gain = decay_gain;
  const float half_decay = decay_gain * 0.5f;
  state.loop_damping_c.gain = half_decay;
  state.loop_damping_c.feedback = half_decay;
  state.loop_damping_d.gain = -half_decay;
  state.loop_damping_d.feedback = -half_decay;

  // The levels: the reverb on the delays' second taps, the reflections on
  // the input.
  auto level = [&](float db) { return float(math.pow(10.0, double(db) * 0.05)); };
  state.loop_delay_a.gain1 = level(s.reverb) * Entry(kEarlyTapGain2, left);
  state.loop_delay_b.gain1 = level(s.reverb) * Entry(kEarlyTapGain2, right);
  state.loop_delay_c.gain1 = level(s.reverb) * (reverb_gain1_left * -0.125f);
  state.loop_delay_d.gain1 = level(s.reverb) * (reverb_gain1_right * -0.125f);
  state.input_gain = level(s.reflections);

  const float output_gain = diffusion_right * 0.6f;
  for (auto* a : {&state.output_allpass_left[0], &state.output_allpass_left[1],
                  &state.output_allpass_right[0], &state.output_allpass_right[1]}) {
    a->in_gain = output_gain;
    a->out_gain = -output_gain;
  }

  // The input low-passes: the high-frequency reference and the room's two
  // levels (each step recomputed, as the original does).
  for (ReverbLowPass& f : state.input_low_pass) {
    f.cutoff = s.hf_reference;
    ComputeLowPass(f, math);
    f.unknown_8 = s.room;
    ComputeLowPass(f, math);
    f.unknown_12 = s.room_hf;
    ComputeLowPass(f, math);
  }

  // The back pair's delay.
  const int32_t back = Samples(s.back_delay, state.sample_rate);
  Retarget(state.back_delay[0], back);
  Retarget(state.back_delay[1], back);
}

// The library's table: 1, then the primes below 10000.
constexpr std::array<uint32_t, 1230> MakePrimes() {
  std::array<uint32_t, 1230> primes{};
  primes[0] = 1;
  size_t count = 1;
  for (uint32_t n = 2; n < 10000; n++) {
    bool prime = true;
    for (uint32_t d = 2; d * d <= n; d++) {
      if (n % d == 0) {
        prime = false;
        break;
      }
    }
    if (prime) {
      primes[count++] = n;
    }
  }
  return primes;
}
constexpr std::array<uint32_t, 1230> kPrimes = MakePrimes();
static_assert(kPrimes[1229] == 9973);

uint32_t NearestPrime(uint32_t n) {
  if (n <= 1) {
    return 1;
  }
  if (n >= 9973) {
    return 9973;
  }
  // The library's binary search over its 1230 primes (the last probe's
  // prime when n isn't one).
  uint32_t low = 0, high = 1229, middle = 1;
  for (;;) {
    const uint32_t previous = middle;
    middle = (high + low) >> 1;
    const uint32_t prime = kPrimes[middle];
    if (prime == n) {
      break;
    }
    if (prime > n) {
      high = middle - 1;
    } else {
      low = middle + 1;
    }
    if (middle == previous) {
      break;
    }
  }
  return kPrimes[middle];
}

}  // namespace

void ProcessReverbBlock(ReverbState& s, const float* in_left, const float* in_right,
                        float* const* outputs, float ones) {
  KeepDenormals keep_denormals;
  // Each buffer has a sample's room past the block (the parts write their
  // last output there); the back pair's taps keep two samples before theirs.
  struct Block {
    float data[kFrames + 8];
  };
  Block taps_left, side_left, early_left, long_side_left, diffused_left;
  Block taps_right, side_right, early_right, long_side_right, diffused_right;
  Block back_left_room, front_left, back_right_room, front_right;
  Block mix_left, mix_right;
  float* back_left = back_left_room.data + 2;
  float* back_right = back_right_room.data + 2;

  RunInputPath({&s.reflections_delay[0], &s.input_low_pass[0], &s.input_taps_left,
                &s.input_allpass_left, &s.early_taps_left, &s.early_allpass_left,
                &s.early_allpass2_left, &s.reverb_taps_left},
               in_left,
               {taps_left.data, side_left.data, early_left.data, long_side_left.data,
                diffused_left.data, back_left, front_left.data});
  RunInputPath({&s.reflections_delay[1], &s.input_low_pass[1], &s.input_taps_right,
                &s.input_allpass_right, &s.early_taps_right, &s.early_allpass_right,
                &s.early_allpass2_right, &s.reverb_taps_right},
               in_right,
               {taps_right.data, side_right.data, early_right.data, long_side_right.data,
                diffused_right.data, back_right, front_right.data});

  MixEarly(s,
           {taps_left.data, taps_right.data, side_left.data, side_right.data, early_left.data,
            early_right.data},
           mix_left.data, mix_right.data);
  RunLateLoop(s, {mix_left.data, mix_right.data, long_side_left.data, long_side_right.data,
                  back_left, front_left.data, back_right, front_right.data});

  ProcessAllpass(s.output_allpass_left[0], front_left.data);
  ProcessAllpass(s.output_allpass_left[1], front_left.data);
  ProcessAllpass(s.output_allpass_right[0], front_right.data);
  ProcessAllpass(s.output_allpass_right[1], front_right.data);
  // The back pair's delays write a sample late into the two samples before.
  ProcessBackDelay(s.back_delay[0], back_left, back_left - 2);
  ProcessBackDelay(s.back_delay[1], back_right, back_right - 2);
  const float* delayed_left = back_left - 2;
  const float* delayed_right = back_right - 2;

  // The wet level: the front pair mixes the dry input with the reverb, the
  // back pair is the delayed reverb at twice the level (the vector unit).
  const float wet = s.wet;
  const float dry = VectorSub(ones, wet);
  const float back = VectorAdd(wet, wet);
  float* front_left_out = outputs[0];
  float* front_right_out = outputs[1];
  float* back_left_out = outputs[2];
  float* back_right_out = outputs[3];
  for (uint32_t k = 0; k < kFrames; k++) {
    front_left_out[k] = VectorMulAdd(dry, in_left[k], VectorMul(wet, front_left.data[k]));
    front_right_out[k] = VectorMulAdd(dry, in_right[k], VectorMul(wet, front_right.data[k]));
    back_left_out[k] = VectorMul(back, delayed_left[k]);
    back_right_out[k] = VectorMul(back, delayed_right[k]);
  }
}

}  // namespace audio::voices

namespace audio::voices {

// For the tests: the two crossfading delays' blocks.
void TestReflectionsDelay(ReverbFadingDelay<16384>& d, const float* in, float* out) {
  KeepDenormals keep_denormals;
  ProcessReflectionsDelay(d, in, out);
}
void TestBackDelay(ReverbFadingDelay<256>& d, const float* in, float* out) {
  KeepDenormals keep_denormals;
  ProcessBackDelay(d, in, out);
}

ReverbSettings ReverbSettingsFromPreset(const ReverbPreset& preset, const ReverbMath& math) {
  return SettingsFromPreset(preset, math);
}

void ApplyReverbSettings(ReverbState& state, const ReverbSettings& settings,
                         const ReverbMath& math) {
  KeepDenormals keep_denormals;
  ApplySettings(state, settings, math);
}

void ConstructReverbState(ReverbState& state, const ReverbMath& math) {
  KeepDenormals keep_denormals;
  ConstructState(state, math);
}

Reverb::Reverb(const ReverbMath& math) : state_(std::make_unique<ReverbState>()) {
  ConstructReverbState(*state_, math);
}

Reverb::~Reverb() = default;

void Reverb::SetPreset(const ReverbPreset& preset) {
  pending_preset_ = preset;
  preset_pending_ = true;
}

void Reverb::SetWetLevel(float level) {
  pending_wet_ = level * 100.0f;
  wet_pending_ = true;
}

void Reverb::Process(const float* const* input, uint32_t channels, float* const* outputs,
                     float ones, const ReverbMath& math) {
  if (wet_pending_) {
    state_->wet = pending_wet_ * 0.01f;
  }
  if (preset_pending_) {
    preset_ = pending_preset_;
    ApplyReverbSettings(*state_, ReverbSettingsFromPreset(preset_, math), math);
  }
  wet_pending_ = false;
  preset_pending_ = false;
  // One channel feeds both sides.
  state_->input_mode = channels == 1 ? 1 : 0;
  const float* left = input[0];
  const float* right = channels == 1 ? input[0] : input[1];
  ProcessReverbBlock(*state_, left, right, outputs, ones);
}

}  // namespace audio::voices
