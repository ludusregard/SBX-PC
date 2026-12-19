// The vector unit's float steps as the generated code does them, so native code
// gets the same bits: products and sums rounded after each step (no fused
// multiply-add), the 1 / square root estimate as a full division, and
// flush-to-zero on while the vector unit works (VectorFloats).

#pragma once

#include "game/math.h"

#include <simde/x86/sse4.1.h>

namespace game::vu {

// A vector register as the generated code keeps it: lane 3 is the vector's x,
// lane 0 its w.
using Vec = simde__m128;

// The generated code runs scalar float math with flush-to-zero off and the
// vector unit's with it on; native code does the same before each part.
inline void ScalarFloats(guest::Guest& g) { g.ctx.fpscr.disableFlushMode(); }
inline void VectorFloats(guest::Guest& g) { g.ctx.fpscr.enableFlushMode(); }

// Flush-to-zero on while alive, then off.
class VectorMode {
 public:
  explicit VectorMode(guest::Guest& g) : g_(g) { g_.ctx.fpscr.enableFlushModeUnconditional(); }
  ~VectorMode() { g_.ctx.fpscr.disableFlushModeUnconditional(); }
  VectorMode(const VectorMode&) = delete;
  VectorMode& operator=(const VectorMode&) = delete;

 private:
  guest::Guest& g_;
};

inline Vec Make(float x, float y, float z, float w) { return simde_mm_set_ps(x, y, z, w); }
inline Vec Splat(float value) { return simde_mm_set1_ps(value); }
inline Vec Load(const Vector& v) { return Make(v.x, v.y, v.z, v.w); }
inline void Store(Vector& to, Vec v) {
  alignas(16) float lanes[4];
  simde_mm_store_ps(lanes, v);
  to = Vector{lanes[3], lanes[2], lanes[1], lanes[0]};
}
inline Vector FromLanes(Vec v) {
  alignas(16) float lanes[4];
  simde_mm_store_ps(lanes, v);
  return Vector{lanes[3], lanes[2], lanes[1], lanes[0]};
}
inline float X(Vec v) {
  alignas(16) float lanes[4];
  simde_mm_store_ps(lanes, v);
  return lanes[3];
}

inline Vec Add(Vec a, Vec b) { return simde_mm_add_ps(a, b); }
inline Vec Subtract(Vec a, Vec b) { return simde_mm_sub_ps(a, b); }
inline Vec Multiply(Vec a, Vec b) { return simde_mm_mul_ps(a, b); }
// a * b + c, rounded after each step.
inline Vec MultiplyAdd(Vec a, Vec b, Vec c) { return simde_mm_add_ps(simde_mm_mul_ps(a, b), c); }
// c - a * b, worked as -(a * b - c).
inline Vec NegativeMultiplySubtract(Vec a, Vec b, Vec c) {
  return simde_mm_xor_ps(simde_mm_sub_ps(simde_mm_mul_ps(a, b), c),
                         simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x80000000))));
}
// Each lane to the nearest whole number (ties to even).
inline Vec RoundNearest(Vec v) {
  return simde_mm_round_ps(v, SIMDE_MM_FROUND_TO_NEAREST_INT | SIMDE_MM_FROUND_NO_EXC);
}
// The dot of x, y and z in every lane.
inline Vec Dot3(Vec a, Vec b) { return simde_mm_dp_ps(a, b, 0xEF); }
// x^2 + y^2 + z^2, flush-to-zero on for the step and off after it.
inline float SquaredLength(guest::Guest& g, float x, float y, float z) {
  g.ctx.fpscr.enableFlushModeUnconditional();
  const Vec v = Make(x, y, z, 1.0f);
  const float squared = simde_mm_cvtss_f32(Dot3(v, v));
  g.ctx.fpscr.disableFlushModeUnconditional();
  return squared;
}

// The lanes moved to (y, z, x, w) and (z, x, y, w), for cross products.
inline Vec YZX(Vec v) { return simde_mm_shuffle_ps(v, v, 0x9C); }
inline Vec ZXY(Vec v) { return simde_mm_shuffle_ps(v, v, 0x78); }
// a x b: a.yzx b.zxy less a.zxy b.yzx (w = -(a.w b.w - a.w b.w)).
inline Vec Cross(Vec a, Vec b) {
  return NegativeMultiplySubtract(ZXY(a), YZX(b), Multiply(YZX(a), ZXY(b)));
}

// Normalize the vector unit's way: the 1 / length estimate and one Newton
// step; length 0 gives its dot (all 0). All four lanes are scaled.
inline Vec Normalize(Vec v) {
  const Vec half = Splat(0.5f);
  const Vec dot = Dot3(v, v);
  Vec estimate = simde_mm_div_ps(Splat(1.0f), simde_mm_sqrt_ps(dot));
  const Vec half_dot = Multiply(dot, half);
  const Vec zero = simde_mm_cmpeq_ps(dot, simde_mm_setzero_ps());
  const Vec squared = Multiply(estimate, estimate);
  const Vec step = NegativeMultiplySubtract(half_dot, squared, half);
  estimate = MultiplyAdd(estimate, step, estimate);
  const Vec scaled = Multiply(v, estimate);
  return simde_mm_or_ps(simde_mm_andnot_ps(zero, scaled), simde_mm_and_ps(zero, dot));
}

inline Vector Normalized(const Vector& v) { return FromLanes(Normalize(Load(v))); }

// A length from its square the same way, the estimate times the square; 0
// stays 0.
inline Vec LengthFromSquare(Vec square) {
  const Vec half = Splat(0.5f);
  Vec estimate = simde_mm_div_ps(Splat(1.0f), simde_mm_sqrt_ps(square));
  const Vec half_square = Multiply(square, half);
  const Vec zero = simde_mm_cmpeq_ps(square, simde_mm_setzero_ps());
  const Vec step = NegativeMultiplySubtract(half_square, Multiply(estimate, estimate), half);
  estimate = MultiplyAdd(estimate, step, estimate);
  const Vec length = Multiply(square, estimate);
  return simde_mm_or_ps(simde_mm_andnot_ps(zero, length), simde_mm_and_ps(zero, square));
}

}  // namespace game::vu
