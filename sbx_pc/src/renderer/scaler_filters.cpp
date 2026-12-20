// The video scaler's filters (scaler_filters.h): the library's
// sub_822B0180 and the filter code under it, written as the generated code
// does them, bit for bit.
//
// Float rules, as in the generated code: plain float steps (+, -, *, /) are
// the processor's single steps; the library's fused steps are
// float(std::fma(...)); the vector unit's steps run with flush-to-zero on
// (VectorMode) and everything else with it off. No step is contracted.

#include "renderer/scaler_filters.h"

#include "base/float_convert.h"
#include "guest/kernel/video.h"
#include "renderer/device_object.h"

#include <simde/x86/sse4.1.h>

#include <bit>
#include <climits>
#include <cmath>
#include <cstring>

#if defined(__clang__)
#pragma clang fp contract(off)
#endif

namespace renderer::device::scaler {
namespace {

using guest::At;
using guest::f32_be;
using guest::StackFrame;
using guest::u32_be;

// --- The records ---

// The kernel's video mode (VdQueryVideoMode) as the library reads it.
struct QueriedVideoMode {
  u32_be width;
  u32_be height;
  u32_be interlaced;
  uint8_t unknown_12[16];
  u32_be pixel_clock;  // the display's pixel rate, the GPU clock's unit
};
GUEST_OFFSET(QueriedVideoMode, pixel_clock, 28);

// One direction's filter: its taps, the cutoff its shape was made with, the
// coefficients (16 phases a tap, signed fixed point) and the source step per
// output pixel (2^19 = one pixel).
constexpr uint32_t kPhases = 16;
constexpr uint32_t kMaxTaps = 10;
struct ScalerFilter {
  u32_be taps;
  f32_be cutoff;
  u32_be coefficients[kMaxTaps * kPhases];  // [tap][phase]
  u32_be step;
};
GUEST_SIZE(ScalerFilter, 652);

// The record the kernel's scaler call is handed: both filters and the
// scaler's register words.
struct ScalerFilters {
  ScalerFilter height;
  ScalerFilter width;
  u32_be output_top;
  u32_be bottom_margin;
  u32_be output_left;
  u32_be right_margin;
  u32_be front_buffer_pitch;  // its width rounded up to 32
  uint8_t unknown_1324[16];   // 0
  u32_be front_buffer_pitch_2;
  u32_be front_buffer_height;  // rounded up to even
  u32_be unknown_1348;         // 0
  u32_be source_origin;  // left << 16 | top, 12 bits each
  u32_be source_size;    // width << 16 | height, 12 bits each
  u32_be unknown_1360;   // 1
  u32_be tap_counts;     // height taps - 1 in bits 0-2, width taps - 1 in bits 8-11
  uint8_t unknown_1368[8];  // 0
  u32_be width_step;   // the width filter's step << 5
  u32_be width_phase;  // its first phase
  u32_be unknown_1384;  // 0
  u32_be unknown_1388;  // 0x01000000
  u32_be height_step;   // the height filter's step << 5 (<< 4 interlaced)
  u32_be height_phase;  // its first phase (the first field's)
  u32_be height_phase_2;  // the second field's (interlaced only)
  u32_be source_blocks;   // the source width in fours, less one
};
GUEST_SIZE(ScalerFilters, 1408);
GUEST_OFFSET(ScalerFilters, output_top, 1304);
GUEST_OFFSET(ScalerFilters, front_buffer_pitch_2, 1340);
GUEST_OFFSET(ScalerFilters, tap_counts, 1364);
GUEST_OFFSET(ScalerFilters, source_blocks, 1404);

// The kernel variable slot of the GPU's clock (VdGpuClockInMHz).
constexpr uint32_t kGpuClockSlot = 0x82000724;

// The filter types.
constexpr uint32_t kFilterUp = 1;         // scaling up
constexpr uint32_t kFilterDown = 5;       // scaling down
constexpr uint32_t kFilterInterlaced = 5;
constexpr uint32_t kFilterSame = 7;       // the same size (one tap: a box)

// --- Float steps ---

uint32_t Bits(float value) { return std::bit_cast<uint32_t>(value); }
float FromBits(uint32_t bits) { return std::bit_cast<float>(bits); }

float MultiplyAdd(float a, float b, float c) {
  return float(std::fma(double(a), double(b), double(c)));
}
float MultiplySubtract(float a, float b, float c) {
  return float(std::fma(double(a), double(b), -double(c)));
}
// c - a * b, rounded once (fnmsubs).
float NegativeMultiplySubtract(float a, float b, float c) {
  return float(-std::fma(double(a), double(b), -double(c)));
}

// An unsigned or signed whole number as a float (fcfid, then frsp).
float ToFloat(uint32_t value) { return float(double(value)); }
float ToFloat(int32_t value) { return float(double(value)); }

// --- The vector unit, one lane ---
//
// The library's vector math works on {x, 0, 0, 0} and reads lane x back;
// every step is lane by lane but the dot products. Each step here is the
// generated code's for that instruction on the lane.

// Flush-to-zero on while the vector unit works, off again after (the
// generated code turns it off before its next scalar float step).
class VectorMode {
 public:
  explicit VectorMode(PPCContext& ctx) : ctx_(ctx) { ctx_.fpscr.enableFlushModeUnconditional(); }
  ~VectorMode() { ctx_.fpscr.disableFlushModeUnconditional(); }
  VectorMode(const VectorMode&) = delete;
  VectorMode& operator=(const VectorMode&) = delete;

 private:
  PPCContext& ctx_;
};

simde__m128 Lane(float x) { return simde_mm_set1_ps(x); }
float LaneValue(simde__m128 v) { return simde_mm_cvtss_f32(v); }

// vrfim, vrfiz.
float Floor(float x) {
  return LaneValue(simde_mm_round_ps(Lane(x), SIMDE_MM_FROUND_TO_NEG_INF | SIMDE_MM_FROUND_NO_EXC));
}
float Truncate(float x) {
  return LaneValue(simde_mm_round_ps(Lane(x), SIMDE_MM_FROUND_TO_ZERO | SIMDE_MM_FROUND_NO_EXC));
}
// vrefp: a full division.
float ReciprocalEstimate(float x) { return LaneValue(simde_mm_div_ps(Lane(1.0f), Lane(x))); }
// vrsqrtefp: 1 / the square root, in full.
float ReciprocalSqrtEstimate(float x) {
  return LaneValue(simde_mm_div_ps(Lane(1.0f), simde_mm_sqrt_ps(Lane(x))));
}
// vlogefp: the C library's log2f.
float Log2Estimate(float x) { return log2f(x); }
// vexptefp: 2^floor(x) from the exponent bits, times a polynomial for
// 2^(the fraction).
float Exp2Estimate(float x) {
  const simde__m128 whole = simde_mm_round_ps(Lane(x), SIMDE_MM_FROUND_TO_NEG_INF | SIMDE_MM_FROUND_NO_EXC);
  const simde__m128 fraction = simde_mm_sub_ps(Lane(x), whole);
  simde__m128 p = Lane(1.8775767e-3f);
  for (float c : {8.9893397e-3f, 5.5826318e-2f, 2.4015361e-1f, 6.9315308e-1f, 1.0f}) {
    p = simde_mm_add_ps(simde_mm_mul_ps(p, fraction), Lane(c));
  }
  const simde__m128i exponent = simde_mm_slli_epi32(
      simde_mm_add_epi32(simde_mm_cvttps_epi32(whole), simde_mm_set1_epi32(127)), 23);
  return LaneValue(simde_mm_mul_ps(p, simde_mm_castsi128_ps(exponent)));
}
// vctsxs: to a whole number, saturated; NaN gives 0.
int32_t ToIntSaturated(float x) {
  if (std::isnan(x)) {
    return 0;
  }
  const int32_t value = simde_mm_cvtt_ss2si(Lane(x));
  if (value == INT32_MIN && (Bits(x) & 0x80000000) == 0) {
    return INT32_MAX;
  }
  return value;
}
// The compares (vcmpeqfp, vcmpgtfp): with flush-to-zero, a tiny value is 0.
bool Equal(float a, float b) { return simde_mm_movemask_ps(simde_mm_cmpeq_ps(Lane(a), Lane(b))) != 0; }
bool Greater(float a, float b) { return simde_mm_movemask_ps(simde_mm_cmpgt_ps(Lane(a), Lane(b))) != 0; }
// vmsum4fp128: a four-lane dot product (lane 0 of the vector unit first).
float Dot4(const float (&a)[4], const float (&b)[4]) {
  const simde__m128 va = simde_mm_set_ps(a[0], a[1], a[2], a[3]);
  const simde__m128 vb = simde_mm_set_ps(b[0], b[1], b[2], b[3]);
  return LaneValue(simde_mm_dp_ps(va, vb, 0xFF));
}

// The library's vector constants (read-only image data).
// 2^-f for f in [0, 1): 0x820141E0 and 0x820141F0.
constexpr float kExpLow[4] = {
    std::bit_cast<float>(0x3F800000u), std::bit_cast<float>(0xBF317218u),
    std::bit_cast<float>(0x3E75FDEDu), std::bit_cast<float>(0xBD6357CAu)};
constexpr float kExpHigh[4] = {
    std::bit_cast<float>(0x3C1D8C54u), std::bit_cast<float>(0xBAAE1854u),
    std::bit_cast<float>(0x391AA7D7u), std::bit_cast<float>(0xB7364261u)};
// log2(1 + t) / t for t in [0, 1): 0x82014210 and 0x82014200.
constexpr float kLogLow[4] = {
    std::bit_cast<float>(0x3FB8AA0Eu), std::bit_cast<float>(0xBF389E52u),
    std::bit_cast<float>(0x3EF5162Du), std::bit_cast<float>(0xBEB1D204u)};
constexpr float kLogHigh[4] = {
    std::bit_cast<float>(0x3E77ADBDu), std::bit_cast<float>(0xBE0CD4FBu),
    std::bit_cast<float>(0x3D5541C6u), std::bit_cast<float>(0xBC188B0Bu)};
// The sine's series, y^1 to y^23: 0x820009B0, 0x820009C0, 0x820009D0.
constexpr float kSine1[4] = {
    std::bit_cast<float>(0x3F800000u), std::bit_cast<float>(0xBE2AAAABu),
    std::bit_cast<float>(0x3C088889u), std::bit_cast<float>(0xB9500D01u)};
constexpr float kSine2[4] = {
    std::bit_cast<float>(0x3638EF1Du), std::bit_cast<float>(0xB2D7322Bu),
    std::bit_cast<float>(0x2F309231u), std::bit_cast<float>(0xAB573F9Fu)};
constexpr float kSine3[4] = {
    std::bit_cast<float>(0x274A963Cu), std::bit_cast<float>(0xA317A4DAu),
    std::bit_cast<float>(0x1EB8DC78u), std::bit_cast<float>(0x9A3B0DA1u)};

// 1 / q: the estimate, refined twice (the second refinement dropped when the
// first gave NaN).
float Reciprocal(float q, float one) {
  const float r0 = ReciprocalEstimate(q);
  const float error0 = -(q * r0 - one);
  const float r1 = r0 * error0 + r0;
  const float error1 = -(q * r1 - one);
  const float r2 = r1 * error1 + r1;
  return std::isnan(r1) ? r0 : r2;
}

// 2^x (sub_822AED60's lane, and the end of the vector x^y): 2^floor(x)
// over a polynomial for 2^-(the fraction). Flush-to-zero on.
float Exp2InVectorMode(float x) {
  const float whole = Floor(x);
  const float f = x - whole;
  const float scale = Exp2Estimate(whole);
  float low = f * kExpLow[1] + kExpLow[0];
  const float f2 = f * f;
  float high = f * kExpHigh[1] + kExpHigh[0];
  const float f3 = f * f2;
  low = f2 * kExpLow[2] + low;
  high = f2 * kExpHigh[2] + high;
  const float f4 = f2 * f2;
  low = f3 * kExpLow[3] + low;
  high = f3 * kExpHigh[3] + high;
  const float inverse = f4 * high + low;  // 2^-f
  return scale * Reciprocal(inverse, kExpLow[0]);
}

// sub_822AED60: the vector unit's 2^x.
float VectorExp2(PPCContext& ctx, float x) {
  VectorMode vector(ctx);
  return Exp2InVectorMode(x);
}

// sub_822AF120: the vector unit's square root: x over its reciprocal root
// refined once (x itself for 0 and infinity, where the step gives NaN).
float VectorSqrt(PPCContext& ctx, float x) {
  VectorMode vector(ctx);
  const float half = 0.5f;
  const float r0 = ReciprocalSqrtEstimate(x);
  const float half_x = x * half;
  const float r0_squared = r0 * r0;
  const float error = -(half_x * r0_squared - half);
  const float r1 = r0 * error + r0;
  const float root = x * r1;
  return std::isnan(error) != std::isnan(r0) ? x : root;
}

// sub_822AEEF8: the vector unit's x^y: y log2 x from log2's estimate of the
// exponent and a polynomial for the mantissa, then 2^ of that; the sign for
// a negative x and an odd y; 1 for y = 0, a signed 0 for x = 0 (y >= 0), NaN
// for x = 0 with y < 0 and for a negative x with a fractional y.
float VectorPow(PPCContext& ctx, float x, float y) {
  VectorMode vector(ctx);
  const uint32_t x_bits = Bits(x);
  const float magnitude = FromBits(x_bits & 0x7FFFFFFF);
  const float mantissa = FromBits((x_bits & 0x007FFFFF) | (Bits(1.0f) & 0xFF800000));  // in [1, 2)
  const float log2_estimate = Log2Estimate(magnitude);
  const float t = mantissa - 1.0f;
  float low = t * kLogLow[1] + kLogLow[0];
  const float t2 = t * t;
  float high = t * kLogHigh[1] + kLogHigh[0];
  const float t_y = t * y;
  const float exponent_y = Floor(log2_estimate) * y;
  low = t2 * kLogLow[2] + low;
  const float t3 = t * t2;
  high = t2 * kLogHigh[2] + high;
  const float t4 = t2 * t2;
  low = t3 * kLogLow[3] + low;
  high = t3 * kLogHigh[3] + high;
  const float log2_mantissa_over_t = t4 * high + low;
  const float y_log2_x = t_y * log2_mantissa_over_t + exponent_y;
  const float power = Exp2InVectorMode(y_log2_x);

  // A negative x to an odd power keeps its sign.
  const uint32_t odd = uint32_t(ToIntSaturated(y)) & 1;
  const uint32_t sign = x_bits & 0x80000000 & (odd << 31);
  const float signed_zero = FromBits(sign);
  const float result = FromBits(Bits(power) | sign);
  const bool y_whole = Equal(y, Truncate(y));
  const bool y_negative = Greater(0.0f, y);
  const bool x_negative = Greater(0.0f, x);
  const bool x_zero = Equal(x, 0.0f);
  const bool y_zero = Equal(y, 0.0f);
  float special = x_zero && !y_negative ? signed_zero : FromBits(0x7FC00000);
  if (y_zero) {
    special = 1.0f;
  }
  return (x_negative && !y_whole) || x_zero || y_zero ? special : result;
}

// sub_822AEDF8: the vector unit's sine: x brought into [-pi, pi], then the
// series to y^23 as three four-term dot products.
float VectorSine(PPCContext& ctx, float x) {
  constexpr uint32_t kPiBits = 0x40490FDB;
  constexpr float kInverseTwoPi = std::bit_cast<float>(0x3E22F983u);  // 0x82001F7C
  constexpr float kTwoPi = std::bit_cast<float>(0x40C90FDBu);         // 0x82001F80
  const float pi_signed = FromBits((Bits(x) & 0x80000000) | kPiBits);
  const float turns = (pi_signed + x) * kInverseTwoPi;
  const float whole_turns = float(double(base::TruncateToInt32(double(turns))));
  const float y = NegativeMultiplySubtract(whole_turns, kTwoPi, x);
  const float y2 = y * y;
  const float y3 = y2 * y;
  float near_terms, middle_terms, far_terms;
  {
    VectorMode vector(ctx);
    const float powers[4] = {1.0f, y, y2, y3};
    float odd[4];  // y, y^3, y^5, y^7
    for (int i = 0; i < 4; i++) {
      odd[i] = powers[i] * powers[i] * y;
    }
    const float y8 = odd[3] * y;
    near_terms = Dot4(odd, kSine1);
    float next[4], last[4];
    for (int i = 0; i < 4; i++) {
      next[i] = odd[i] * y8;  // y^9 to y^15
    }
    for (int i = 0; i < 4; i++) {
      last[i] = next[i] * y8;  // y^17 to y^23
    }
    middle_terms = Dot4(next, kSine2);
    far_terms = Dot4(last, kSine3);
  }
  return far_terms + middle_terms + near_terms;
}

// --- The filter shapes (scalar, flush-to-zero off) ---

constexpr float kZero = 0.0f;
constexpr float kOne = 1.0f;
constexpr float kHalf = 0.5f;
constexpr float kTwo = 2.0f;
constexpr float kThree = 3.0f;

// sub_822AF7E0: sin(pi x) / (pi x), 1 at 0.
float Sinc(PPCContext& ctx, float x) {
  constexpr float kPi = std::bit_cast<float>(0x40490FDBu);  // 0x82002200
  if (x == kZero) {
    return kOne;
  }
  const float pi_x = x * kPi;
  return VectorSine(ctx, pi_x) / pi_x;
}

// sub_822AF600: the modified Bessel function I0 (Abramowitz and Stegun's
// polynomials, the large one on the vector unit's 2^x and square root).
float BesselI0(PPCContext& ctx, float x) {
  constexpr float kSmallLimit = 3.75f;  // 0x82014260
  constexpr float kInverseSmallLimit = std::bit_cast<float>(0x3E888889u);  // 0x8201425C
  // 0x82014244 to 0x82014258: t^1 to t^6.
  constexpr float kSmall[6] = {
      std::bit_cast<float>(0x4060FFF7u), std::bit_cast<float>(0x4045C19Eu),
      std::bit_cast<float>(0x3F9A76C2u), std::bit_cast<float>(0x3E882DA4u),
      std::bit_cast<float>(0x3D13C544u), std::bit_cast<float>(0x3B961EBBu)};
  // 0x82014220 to 0x82014240: u^0 to u^8.
  constexpr float kLarge[9] = {
      std::bit_cast<float>(0x3ECC422Au), std::bit_cast<float>(0x3C59AD30u),
      std::bit_cast<float>(0x3B13AA41u), std::bit_cast<float>(0x3ACE860Au),
      std::bit_cast<float>(0x3C161F9Cu), std::bit_cast<float>(0x3CA89139u),
      std::bit_cast<float>(0x3CD7E738u), std::bit_cast<float>(0x3C86F95Eu),
      std::bit_cast<float>(0x3B8092F8u)};
  const float magnitude = std::fabs(x);
  if (magnitude < kSmallLimit) {
    const float scaled = x * kInverseSmallLimit;
    const float t = scaled * scaled;
    float sum = MultiplyAdd(t, kSmall[5], kSmall[4]);
    for (int i = 3; i >= 0; i--) {
      sum = MultiplyAdd(sum, t, kSmall[i]);
    }
    return MultiplyAdd(sum, t, kOne);
  }
  const float u = kSmallLimit / magnitude;
  const float growth = VectorExp2(ctx, magnitude);
  const float root = VectorSqrt(ctx, magnitude);
  // The signs alternate in pairs: 8 -, 7 +, 6 -, 5 +, 4 -, then all +.
  float sum = MultiplySubtract(u, kLarge[8], kLarge[7]);
  sum = MultiplyAdd(sum, u, kLarge[6]);
  sum = MultiplySubtract(sum, u, kLarge[5]);
  sum = MultiplyAdd(sum, u, kLarge[4]);
  sum = MultiplySubtract(sum, u, kLarge[3]);
  const float scale = growth / root;
  sum = MultiplyAdd(sum, u, kLarge[2]);
  sum = MultiplyAdd(sum, u, kLarge[1]);
  sum = MultiplyAdd(sum, u, kLarge[0]);
  return sum * scale;
}

// sub_822AF778: the Kaiser window at x for a half width and beta.
float Kaiser(PPCContext& ctx, float x, float half_width, float beta) {
  const float offset = (x - half_width) * (kOne / half_width);
  const float inside = NegativeMultiplySubtract(offset, offset, kOne);
  const float i0 = BesselI0(ctx, VectorSqrt(ctx, inside) * beta);
  return i0 / BesselI0(ctx, beta);
}

// sub_822AF838 and sub_822AF938: two cubic kernels (in |x| < 1 and
// 1 <= |x| < 2, 0 past 2), from the vector unit's |x|^3 and x^2.
struct CubicKernel {
  float near_cube, near_square, near_constant;  // a|x|^3 - b x^2 + c
  float far_cube, far_square, far_linear, far_constant;  // -a|x|^3 + b x^2 - c|x| + d
};
float Cubic(PPCContext& ctx, float x, const CubicKernel& k) {
  const float magnitude = std::fabs(x);
  if (magnitude < kOne) {
    const float cube = VectorPow(ctx, std::fabs(x), kThree);
    const float square = VectorPow(ctx, x, kTwo);
    const float terms = MultiplySubtract(cube, k.near_cube, square * k.near_square);
    return terms + k.near_constant;
  }
  if (magnitude < kTwo) {
    const float cube = VectorPow(ctx, std::fabs(x), kThree);
    const float square = VectorPow(ctx, x, kTwo);
    const float terms = MultiplySubtract(square, k.far_square, cube * k.far_cube);
    return NegativeMultiplySubtract(std::fabs(x), k.far_linear, terms) + k.far_constant;
  }
  return kZero;
}
// sub_822AF838: 7|x|^3 - 12x^2 + 5; -2|x|^3 + 12x^2 - 20|x| + 10.
constexpr CubicKernel kCubic4 = {7.0f, 12.0f, 5.0f, 2.0f, 12.0f, 20.0f, 10.0f};
// sub_822AF938: 9|x|^3 - 15x^2 + 6; -3|x|^3 + 15x^2 - 24|x| + 12.
constexpr CubicKernel kCubic1 = {9.0f, 15.0f, 6.0f, 3.0f, 15.0f, 24.0f, 12.0f};

// sub_822AFA38: the filter's shape sampled at `phases` x `taps` points
// (`scale` the frequency, `shape` its parameter), then each phase's taps
// made to sum to 1. With `skip_first`, the first sample is 0 and the points
// sit half a step off.
void Shape(PPCContext& ctx, uint32_t kind, float scale, float shape, uint32_t phases,
           uint32_t taps, uint32_t skip_first, float* samples) {
  const uint32_t count = phases * taps;
  const float offset = skip_first != 0 ? kZero : kHalf;
  // Each point's distance from the middle, in samples, scaled.
  auto at = [&](uint32_t i, float middle) { return (ToFloat(i) - middle + offset) * scale; };
  switch (int32_t(kind)) {
    case 1: {
      const float middle = ToFloat(count) * kHalf;
      for (uint32_t i = 0; i < count; i++) {
        samples[i] = Cubic(ctx, at(i, middle), kCubic1);
      }
      break;
    }
    case 2: {  // Kaiser-windowed sinc
      const float middle = ToFloat(count) * kHalf;
      const float half_width = middle - offset;
      for (uint32_t i = 0; i < count; i++) {
        const float window = Kaiser(ctx, ToFloat(i), half_width, shape);
        samples[i] = Sinc(ctx, at(i, middle)) * window;
      }
      break;
    }
    case 3: {  // Gaussian: 2^-(x / shape)^2
      const float inverse = kOne / shape;
      const float middle = ToFloat(count) * kHalf;
      for (uint32_t i = 0; i < count; i++) {
        const float x = (ToFloat(i) - middle + offset) * inverse * scale;
        samples[i] = VectorPow(ctx, kTwo, -(x * x));
      }
      break;
    }
    case 4: {
      const float middle = ToFloat(count) * kHalf;
      for (uint32_t i = 0; i < count; i++) {
        samples[i] = Cubic(ctx, at(i, middle), kCubic4);
      }
      break;
    }
    case 5: {  // Lanczos-style: sinc(x) sinc(x / shape)
      const float inverse = kOne / shape;
      const float middle = ToFloat(count) * kHalf;
      for (uint32_t i = 0; i < count; i++) {
        const float x = at(i, middle);
        const float lobe = Sinc(ctx, x);
        samples[i] = Sinc(ctx, inverse * x) * lobe;
      }
      break;
    }
    case 7: {  // a box `phases` wide in the middle
      for (uint32_t i = 0; i < count; i++) {
        samples[i] = kZero;
      }
      const uint32_t start = (count - phases) >> 1;
      const uint32_t end = (count + phases) >> 1;
      for (uint32_t i = start; i < end; i++) {
        samples[i] = kOne;
      }
      break;
    }
    default: {  // a triangle `phases` wide each side of the middle
      const uint32_t middle = count >> 1;
      for (uint32_t i = 0; i < count; i++) {
        if (i >= middle - phases && i < middle) {
          samples[i] = ToFloat(phases - middle + i) + offset;
        } else if (i < middle + phases && i >= middle) {
          samples[i] = ToFloat(middle - i + phases) - offset;
        } else {
          samples[i] = kZero;
        }
      }
      break;
    }
  }
  if (skip_first != 0) {
    samples[0] = kZero;
  }
  for (uint32_t phase = 0; phase < phases; phase++) {
    if (taps == 0) {
      continue;
    }
    float sum = kZero;
    for (uint32_t tap = 0; tap < taps; tap++) {
      sum = samples[phase + tap * phases] + sum;
    }
    const float normalize = kOne / sum;
    for (uint32_t tap = 0; tap < taps; tap++) {
      samples[phase + tap * phases] = normalize * samples[phase + tap * phases];
    }
  }
}

// sub_822AF1A8: the samples to signed fixed point, each phase's taps summing
// to exactly 512. The middle taps (the one or two at the center) get 9
// fraction bits, their neighbors 8, the rest 7; the rounding error is then
// spread, one step at a time, to the tap it changes least.
void Quantize(const float* samples, u32_be* out, int32_t taps, int32_t phases) {
  constexpr int32_t kTotal = 512;
  constexpr float kNoError = 1000.0f;  // 0x82001BD4
  // Each tap's precision: 0 for 9 fraction bits, 1 for 8, 2 for 7 (its value
  // is stored shifted left by 2 - this). For small tap counts the library
  // also sets entries just outside 0..taps-1; room is kept for them.
  int32_t precision_storage[kMaxTaps + 4] = {};
  int32_t* precision = precision_storage + 2;
  int32_t value[kMaxTaps + 1] = {};
  float column[kMaxTaps] = {};
  for (int32_t tap = 0; tap < taps; tap++) {
    precision[tap] = -1;
  }
  precision[taps / 2] = 0;
  precision[(taps - 1) / 2] = 0;
  if (taps != 2) {
    precision[(taps + 2) / 2] = 1;
    precision[(taps - 3) / 2] = 1;
  }
  for (int32_t tap = 0; tap < taps; tap++) {
    if (precision[tap] == -1) {
      precision[tap] = 2;
    }
  }
  auto unit = [&](int32_t tap) { return int32_t(1u << (precision[tap] + 7)); };
  auto step = [&](int32_t tap) { return 4 >> precision[tap]; };
  for (int32_t phase = 0; phase < phases; phase++) {
    int32_t left = kTotal;
    bool spread_down = false;
    if (taps > 0) {
      for (int32_t tap = 0; tap < taps; tap++) {
        column[tap] = samples[phase + tap * phases];
      }
      for (int32_t tap = 0; tap < taps; tap++) {
        const float scaled = ToFloat(unit(tap)) * column[tap];
        const double rounded = column[tap] > kZero ? double(scaled) + 0.5 : double(scaled) - 0.5;
        value[tap] = base::TruncateToInt32(rounded);
        left -= int32_t(uint32_t(value[tap]) << (2 - precision[tap]));
      }
      spread_down = left < 0;
    }
    // How far a tap's value would be from its sample after a step.
    auto error_after = [&](int32_t tap, int32_t stepped) {
      if (!(std::fabs(column[tap]) > kZero)) {
        return kNoError;
      }
      const float exact = ToFloat(unit(tap)) * column[tap];
      return std::fabs((ToFloat(stepped) - exact) / exact);
    };
    if (!spread_down) {
      // Short of the total: a step up for the tap it suits best.
      while (left > 0) {
        int32_t best = 0;
        float best_error = kNoError;
        for (int32_t tap = 0; tap < taps; tap++) {
          const float error = error_after(tap, value[tap]);
          if (value[tap] < 255 && !(left < step(tap)) && error < best_error) {
            best_error = error;
            best = tap;
          }
        }
        left -= step(best);
        value[best] += 1;
      }
      spread_down = left < 0;
    }
    if (spread_down) {
      // Over the total: a step down.
      while (left < 0) {
        int32_t best = 0;
        float best_error = kNoError;
        for (int32_t tap = 0; tap < taps; tap++) {
          const float error = error_after(tap, value[tap] - 1);
          const bool room = precision[tap] == 0 ? value[tap] > 0 : value[tap] > -256;
          if (!(left > -step(tap)) && room && error < best_error) {
            best_error = error;
            best = tap;
          }
        }
        left += step(best);
        value[best] -= 1;
      }
    }
    for (int32_t tap = 0; tap < taps; tap++) {
      out[phase + tap * phases] = uint32_t(value[tap]) << (2 - precision[tap]);
    }
  }
}

// sub_822AFEA0: one direction's filter for a scale `ratio` (source over
// output): its shape (the type, or a box when it's 1:1 or 2:1 interlaced)
// sampled, quantized, and its step.
void MakeFilter(PPCContext& ctx, ScalerFilter& filter, uint32_t interlaced, uint32_t type,
                const f32_be* parameters, uint32_t taps, uint32_t first, float ratio) {
  constexpr float kMinimum = -1.0f;  // 0x82001BD8
  constexpr float kSharpness = std::bit_cast<float>(0x3DCCCCCCu);  // 0x82014288: 0.1
  constexpr float kWidth = std::bit_cast<float>(0x3F19999Au);      // 0x820029EC: 0.6
  constexpr float kFieldWidth = std::bit_cast<float>(0x3EB33333u);  // 0x82002C34: 0.35
  constexpr float kFieldScale = 0.75f;                              // 0x82002934
  constexpr double kFieldLow = std::bit_cast<double>(0x3FFFFFF583A53B8Eull);   // 0x82014280: 1.99999
  constexpr double kFieldHigh = std::bit_cast<double>(0x400000053E2D6239ull);  // 0x82014278: 2.00001
  constexpr double kSameLow = std::bit_cast<double>(0x3FEFFFFDE7210BE9ull);    // 0x82014270: 0.999999
  constexpr double kSameHigh = std::bit_cast<double>(0x3FF000010C6F7A0Bull);   // 0x82014268: 1.000001
  constexpr float kCutoffScale = 0.0625f;   // 0x820092D8
  constexpr float kStepScale = 524288.0f;   // 0x82014264: 2^19
  constexpr uint32_t kMaxStep = 0x1FFFFF;
  const float no_parameters[3] = {kZero, kZero, kZero};
  auto parameter = [&](int i) {
    float p = parameters != nullptr ? float(parameters[i]) : no_parameters[i];
    if (p < kMinimum) {
      p = kMinimum;
    }
    if (p > kOne) {
      p = kOne;
    }
    return p;
  };
  bool box = true;  // 1:1 (or 2:1 for an interlaced field): no filtering
  const float sharpness = parameter(0);
  const float width = MultiplyAdd(NegativeMultiplySubtract(sharpness, kSharpness, kWidth), sharpness, kOne);
  float pass;
  if (first != 0 && interlaced != 0) {
    const float field = parameter(1);
    const float field_scale =
        NegativeMultiplySubtract(MultiplyAdd(field, kSharpness, kFieldWidth), field, kFieldScale);
    if (!(ratio > kFieldLow) || !(ratio < kFieldHigh)) {
      box = false;
    }
    if (width < kOne || field_scale < kOne) {
      box = false;
    }
    pass = kTwo / ratio;
    if (!(pass < kOne)) {
      pass = kOne;
    }
    pass = pass * field_scale;
  } else {
    if (!(ratio > kSameLow) || !(ratio < kSameHigh)) {
      box = false;
    }
    if (width < kOne) {
      box = false;
    }
    pass = kOne / ratio;
    if (!(pass < kOne)) {
      pass = kOne;
    }
  }
  filter.cutoff = pass * width * kCutoffScale;
  uint32_t step = uint32_t(base::TruncateToInt64(double(MultiplyAdd(ratio, kStepScale, kHalf))));
  filter.step = step;
  if (step > kMaxStep) {
    filter.step = kMaxStep;
  }
  const float cutoff = filter.cutoff;
  filter.taps = taps;
  // The shape's parameter.
  float shape = kZero;
  if (type == 2) {  // Kaiser's beta: 5 to 16
    const float p = parameter(2);
    shape = MultiplyAdd(MultiplyAdd(p, kThree, 8.0f), p, 5.0f);
  } else if (type == 3) {  // Gaussian's width: 0.05 to 0.95
    const float p = parameter(2);
    shape = MultiplyAdd(MultiplyAdd(p, std::bit_cast<float>(0x3D4CCCCDu), std::bit_cast<float>(0x3EE66666u)), p, kHalf);
  } else if (type == 5) {  // the Lanczos-style second lobe: 4 to 10
    const float p = parameter(2);
    shape = MultiplyAdd(MultiplyAdd(p, 1.5f, 4.5f), p, 4.0f);
  }
  float samples[kMaxTaps * kPhases];
  Shape(ctx, box ? kFilterSame : type, cutoff, shape, kPhases, taps, 1, samples);
  Quantize(samples, filter.coefficients, int32_t(taps), int32_t(kPhases));
}

}  // namespace

uint32_t MakeFilters(Guest& g, uint32_t device, uint32_t source_xy, uint32_t source_wh,
                     uint32_t output_xy, uint32_t output_wh, uint32_t front_buffer_wh,
                     uint32_t height_filter_address, uint32_t height_parameters,
                     uint32_t width_filter_address, uint32_t width_parameters,
                     uint32_t tables_address) {
  constexpr float kMaxShrink = 4.0f;  // 0x820021B8
  constexpr double kMaxShrinkSnap = std::bit_cast<double>(0x401000029F16B11Cull);  // 0x82014298: 4.00001
  constexpr uint32_t kSourceClockScale = 7680;
  constexpr uint32_t kMaxHeightTaps = 6;
  constexpr uint32_t kMaxWidthTaps = 10;
  // 0x82014294, 0x82014290, 0x8201428C: 1/2^19, 1/2^20, 3/2^20.
  constexpr float kStepToPhase = std::bit_cast<float>(0x36000000u);
  constexpr float kFieldStepToPhase = std::bit_cast<float>(0x35800000u);
  constexpr float kSecondFieldStepToPhase = std::bit_cast<float>(0x36400000u);
  constexpr float kPhaseScale = 64.0f;  // 0x82006788

  // The library's frame: the kernel's video mode at +112.
  StackFrame frame(g.ctx, 336);
  guest::kernel::WriteVideoMode(frame.Local(112));  // VdQueryVideoMode
  const QueriedVideoMode& mode = *At<QueriedVideoMode>(frame.Local(112));
  const DeviceObject& d = *At<DeviceObject>(device);
  u32_be& height_filter = *At<u32_be>(height_filter_address);
  u32_be& width_filter = *At<u32_be>(width_filter_address);

  const uint32_t interlaced = mode.interlaced;
  const uint32_t fields = interlaced != 0 ? 2 : 1;
  if (source_xy == 0 && source_wh == 0) {
    source_wh = front_buffer_wh;
  }
  const uint32_t output_left = output_xy >> 16, output_top = output_xy & 0xFFFF;
  const uint32_t source_left = source_xy >> 16, source_top = source_xy & 0xFFFF;
  const uint32_t source_width = source_wh >> 16, source_height = source_wh & 0xFFFF;
  const uint32_t output_width = output_wh >> 16, output_height = output_wh & 0xFFFF;
  const uint32_t fill_width = d.display_fill_width;
  const uint32_t display_height = d.display_height;

  // The types when not given: the same size, scaling up or down.
  if (width_filter == 0) {
    width_filter = source_width == output_width ? kFilterSame
                   : source_width < output_width ? kFilterUp
                                                 : kFilterDown;
  }
  if (height_filter == 0) {
    const uint32_t field_height = output_height / fields;
    if (source_height == field_height) {
      height_filter = interlaced == 0 ? kFilterSame : kFilterInterlaced;
    } else {
      height_filter = source_height < field_height ? kFilterUp : kFilterDown;
    }
  }

  // The scales (source over output), at most 4 (a hair over snaps to 4).
  float width_ratio = ToFloat(source_width) / ToFloat(output_width);
  if (!(width_ratio < kMaxShrink) && !(width_ratio > kMaxShrinkSnap)) {
    width_ratio = kMaxShrink;
  }
  if (width_ratio > kMaxShrink) {
    return 0;
  }
  float height_ratio = ToFloat(source_height) * ToFloat(fields) / ToFloat(output_height);
  if (!(height_ratio < kMaxShrink) && !(height_ratio > kMaxShrinkSnap)) {
    height_ratio = kMaxShrink;
  }
  if (height_ratio > kMaxShrink) {
    return 0;
  }
  // The GPU clocks a display pixel has: enough for the shrinking, and the
  // taps they allow.
  const uint32_t pixel_clock = mode.pixel_clock;
  if (pixel_clock == 0) {
    ::guest::Trap(g.ctx, g.base, 0);  // the library's divide check
  }
  const uint32_t gpu_clock = *At<u32_be>(*At<u32_be>(kGpuClockSlot));
  const uint32_t clocks = pixel_clock != 0 ? gpu_clock / pixel_clock : 0;
  if (ToFloat(clocks) < height_ratio * width_ratio) {
    return 0;
  }
  uint32_t width_taps = clocks * 2;
  if (width_taps > kMaxWidthTaps) {
    width_taps = kMaxWidthTaps;
  }
  if (source_width == 0) {
    ::guest::Trap(g.ctx, g.base, 0);  // the library's divide check
  }
  uint32_t height_taps = (source_width != 0 ? kSourceClockScale / source_width : 0) - 1;
  const uint32_t height_taps_limit = height_taps > kMaxHeightTaps ? kMaxHeightTaps : height_taps;
  const float clocks_per_line = ToFloat(gpu_clock) / (ToFloat(pixel_clock) * width_ratio);
  const uint32_t line_taps = uint32_t(base::TruncateToInt64(double(clocks_per_line)));
  if (height_taps_limit >= line_taps) {
    height_taps = line_taps;
  } else if (height_taps > kMaxHeightTaps) {
    height_taps = kMaxHeightTaps;
  }
  // Shrinking by 3 or more needs 4 taps, by 2 or more 3.
  if (!(height_ratio < kThree)) {
    if (height_taps < 4) {
      return 0;
    }
  } else if (!(height_ratio < kTwo)) {
    if (height_taps < 3) {
      return 0;
    }
  }

  ScalerFilters& tables = *At<ScalerFilters>(tables_address);
  std::memset(&tables, 0, sizeof(ScalerFilters));  // the words not set below stay 0
  MakeFilter(g.ctx, tables.height, interlaced, height_filter,
             At<f32_be>(height_parameters), height_taps, 1, height_ratio);
  MakeFilter(g.ctx, tables.width, interlaced, width_filter, At<f32_be>(width_parameters),
             width_taps, 0, width_ratio);

  const uint32_t front_width = front_buffer_wh >> 16, front_height = front_buffer_wh & 0xFFFF;
  const uint32_t pitch = (front_width + 31) & ~31u;
  tables.unknown_1360 = 1;
  tables.front_buffer_height = (front_height + 1) & ~1u;
  tables.front_buffer_pitch_2 = pitch;
  tables.front_buffer_pitch = pitch;
  tables.source_size = (source_width << 16 & 0x0FFF0000) | (source_height & 0xFFF);
  tables.source_blocks = (((source_width + 3) >> 2) - 1) & 0x3FF;
  tables.source_origin = (source_left << 16 & 0x0FFF0000) | (source_top & 0xFFF);
  tables.output_top = output_top & 0xFFF;
  tables.bottom_margin = (display_height - output_height - output_top) & 0xFFF;
  tables.output_left = output_left & 0xFFF;
  tables.right_margin = (fill_width - output_width - output_left) & 0xFFF;
  const uint32_t height_taps_made = tables.height.taps, width_taps_made = tables.width.taps;
  tables.tap_counts = (((height_taps_made - 1) & ~0xF00u) | ((width_taps_made - 1) << 8 & 0xF00)) & 0xF07;
  tables.width_step = uint32_t(tables.width.step) << 5 & 0x03FFFFE0;
  const uint32_t height_step = tables.height.step;
  const uint32_t height_shift = (interlaced == 0 ? 1 : 0) + 4;
  tables.height_step = (height_step << height_shift) & 0x03FFFFFF;
  tables.unknown_1388 = 0x01000000;
  // Each filter's first phase: the middle of its taps, less half a step
  // (in 1/64ths), placed at bits 9 and up.
  auto phase = [&](uint32_t step, uint32_t taps, float step_to_phase) {
    const float center = MultiplyAdd(ToFloat(step), step_to_phase, ToFloat(taps)) + kOne;
    return uint32_t(base::TruncateToInt64(double(MultiplyAdd(center, kPhaseScale, kHalf))));
  };
  tables.width_phase = phase(tables.width.step, width_taps_made, kStepToPhase) << 9 & 0x000FFE00;
  if (interlaced != 0) {
    tables.height_phase = phase(height_step, height_taps_made, kFieldStepToPhase) << 9 & 0x0007FE00;
    tables.height_phase_2 =
        phase(height_step, height_taps_made, kSecondFieldStepToPhase) << 9 & 0x0007FE00;
  } else {
    tables.height_phase = phase(height_step, height_taps_made, kStepToPhase) << 9 & 0x0007FE00;
  }
  return 1;
}

}  // namespace renderer::device::scaler
