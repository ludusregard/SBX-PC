// Four-float vectors on the host, worked out element by element the way the
// generated code works the vector unit: each product and sum rounded on its
// own (no fused multiply-add), the dot products summed in the hardware's
// order, the reciprocal and its square root estimates as full divisions.
// Callers turn flush-to-zero on first (vu::VectorFloats), as the game does.

#pragma once

#include "game/math.h"

#include <bit>
#include <cmath>
#include <cstdint>

namespace game::v4 {

struct Vec4 {
  float x, y, z, w;
  float& operator[](int i) { return (&x)[i]; }
  float operator[](int i) const { return (&x)[i]; }
};

inline Vec4 Load(const Vector& v) { return {v.x, v.y, v.z, v.w}; }
inline void Store(Vector& to, const Vec4& v) { to = Vector{v.x, v.y, v.z, v.w}; }
inline Vec4 Splat(float value) { return {value, value, value, value}; }
// The elements picked by index (0 x, 1 y, 2 z, 3 w).
inline Vec4 Swizzle(const Vec4& v, int x, int y, int z, int w) { return {v[x], v[y], v[z], v[w]}; }

// Kept as separate statements so no step is fused with the next.
inline float Mul(float a, float b) { return a * b; }
inline float MulAdd(float a, float b, float c) {
  const float product = a * b;
  return product + c;
}
// c - a * b as the generated code does it: -(a * b - c).
inline float NegMulSub(float a, float b, float c) {
  const float product = a * b;
  const float difference = product - c;
  return -difference;
}

inline Vec4 Mul(const Vec4& a, const Vec4& b) {
  return {Mul(a.x, b.x), Mul(a.y, b.y), Mul(a.z, b.z), Mul(a.w, b.w)};
}
inline Vec4 Add(const Vec4& a, const Vec4& b) { return {a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w}; }
inline Vec4 Sub(const Vec4& a, const Vec4& b) { return {a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w}; }
inline Vec4 MulAdd(const Vec4& a, const Vec4& b, const Vec4& c) {
  return {MulAdd(a.x, b.x, c.x), MulAdd(a.y, b.y, c.y), MulAdd(a.z, b.z, c.z), MulAdd(a.w, b.w, c.w)};
}
inline Vec4 NegMulSub(const Vec4& a, const Vec4& b, const Vec4& c) {
  return {NegMulSub(a.x, b.x, c.x), NegMulSub(a.y, b.y, c.y), NegMulSub(a.z, b.z, c.z),
          NegMulSub(a.w, b.w, c.w)};
}

// The sign bit flipped (the game flips signs with a mask, not a subtraction).
inline float Negate(float f) { return std::bit_cast<float>(std::bit_cast<uint32_t>(f) ^ 0x80000000u); }

// The four products summed as (w + z) + (y + x).
inline float Dot4(const Vec4& a, const Vec4& b) {
  const float xx = a.x * b.x, yy = a.y * b.y, zz = a.z * b.z, ww = a.w * b.w;
  const float low = ww + zz;
  const float high = yy + xx;
  return low + high;
}
// x, y and z: (0 + z) + (y + x).
inline float Dot3(const Vec4& a, const Vec4& b) {
  const float xx = a.x * b.x, yy = a.y * b.y, zz = a.z * b.z;
  const float low = 0.0f + zz;
  const float high = yy + xx;
  return low + high;
}

inline float Reciprocal(float f) { return 1.0f / f; }
inline float ReciprocalSqrt(float f) { return 1.0f / std::sqrt(f); }

// Normalize (x, y and z's length; all four scaled): the 1 / length estimate
// and one Newton step; a zero length gives the zero dot in every element.
inline Vec4 Normalize(const Vec4& v) {
  const float dot = Dot3(v, v);
  const float estimate = ReciprocalSqrt(dot);
  const float half_dot = Mul(dot, 0.5f);
  const float squared = Mul(estimate, estimate);
  const float step = NegMulSub(half_dot, squared, 0.5f);
  const float refined = MulAdd(estimate, step, estimate);
  if (dot == 0.0f) {
    return Splat(dot);
  }
  return Mul(v, Splat(refined));
}

// a x b as -(a.zxy * b.yzx - a.yzx * b.zxy), the order the game's cross
// products use. w is -(a.w b.w - a.w b.w).
inline Vec4 Cross(const Vec4& a, const Vec4& b) {
  const Vec4 first = Mul(Swizzle(a, 1, 2, 0, 3), Swizzle(b, 2, 0, 1, 3));
  return NegMulSub(Swizzle(a, 2, 0, 1, 3), Swizzle(b, 1, 2, 0, 3), first);
}

}  // namespace game::v4
