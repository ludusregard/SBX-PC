// The game's vector and matrix types, as they sit in guest memory.

#pragma once

#include "game/guest_types.h"

namespace game {

using guest::f32_be;

// A point or direction: four floats, 16 bytes. Points carry w = 1.
struct Vector {
  f32_be x, y, z, w;
};
GUEST_SIZE(Vector, 16);

// A 4x4 matrix of row vectors: three rotation rows, then the position.
struct Matrix {
  Vector right, up, forward, position;
};
GUEST_SIZE(Matrix, 64);

// The game's vector library (sub_82290FD0 to sub_82292048). Float steps run
// in the game's order: fused multiply-adds round once, dot products flush to
// zero as the vector unit does. `out` may alias an argument. A scale or t is
// a double, as the game takes it.
namespace vec {

float Sqrt(double x);                                                // sqrtf, sub_82290FD0
void SetTranslation(Matrix& m, const Vector& v);                     // sub_82291258: w 1
void Rotate(Vector& out, const Matrix& m, const Vector& v);          // sub_822912C0: w 0
void TransformPoint(Vector& out, const Matrix& m, const Vector& v);  // sub_82291330: w 0
void Add(Vector& out, const Vector& a, const Vector& b);             // sub_82291A68: w 1
void Sub(Vector& out, const Vector& a, const Vector& b);             // sub_82291AA8: w 1
void ScaleTo(Vector& out, const Vector& v, double scale);            // sub_82291AE8: all four
void CrossW1(Vector& out, const Vector& a, const Vector& b);         // sub_82291B48: a x b, w 1
float Dot(const Vector& a, const Vector& b);                         // sub_82291BB0, DotOf sub_82292048
float Normalize(Vector& out, const Vector& v);                       // sub_82291BF0: w 1; the length
float Direction(Vector& out, const Vector& to, const Vector& from);  // sub_82291C40: to - from normalized
float Length(const Vector& v);                                       // sub_82291CB0
float NormalizeSelf(Vector& v);                                      // sub_82291CD8
void Sum(Vector& out, const Vector& a, const Vector& b);             // sub_82291CE0
void Difference(Vector& out, const Vector& a, const Vector& b);      // sub_82291D20
void SubFrom(Vector& v, const Vector& offset);                       // sub_82291D60
void ScaleBy(Vector& v, double scale);                               // sub_82291D70
float DivideBy(Vector& v, double divisor);                           // sub_82291D78: 1 / divisor
void DifferenceW1(Vector& out, const Vector& a, const Vector& b);    // sub_82291D90
void AddTo(Vector& v, const Vector& offset);                         // sub_82291DF8
void SumW1(Vector& out, const Vector& a, const Vector& b);           // sub_82291E08
void Scaled(Vector& out, const Vector& v, double scale);             // sub_82291E70, sub_82291EB0
void ScaledW1(Vector& out, const Vector& v, double scale);           // sub_82291EF0
void Cross(Vector& out, const Vector& a, const Vector& b);           // sub_82291F58: a x b, w 0
void Lerp(Vector& out, const Vector& a, const Vector& b, double t);  // sub_82291FA8: a - (a - b) t

}  // namespace vec

}  // namespace game
