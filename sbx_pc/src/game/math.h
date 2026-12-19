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

inline Matrix Identity() {
  return {{1.0f, 0.0f, 0.0f, 0.0f},
          {0.0f, 1.0f, 0.0f, 0.0f},
          {0.0f, 0.0f, 1.0f, 0.0f},
          {0.0f, 0.0f, 0.0f, 1.0f}};
}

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
// v rotated by the unit quaternion q (x, y, z, w), w 0 (sub_82291718).
void QuaternionRotate(Vector& out, const Vector& q, const Vector& v);

}  // namespace vec

void Vec3SwapXZ(Vector* v);  // sub_820AB640
uint32_t MatrixSet(Matrix* m, Matrix* matrix);  // sub_82290FE0
void MatrixSetIdentity(Matrix* m);  // sub_82291120
// A rotation (a quaternion), a translation and a scale (+32): a point scaled,
// rotated, then moved (sub_822919A8).
struct ScaledPose {
  Vector rotation;
  Vector translation;
  f32_be scale;
};
GUEST_OFFSET(ScaledPose, scale, 32);
void PoseTransformPoint(Vector& out, const ScaledPose& pose, const Vector& point);
// The angle's sine and cosine as the game computes them (sub_820A0CA8): the
// angle (a double, as the game takes it) brought into -pi to pi by whole turns,
// then the vector unit's series. Called with the scalar float mode on.
void SinCos(double angle, float* sine, float* cosine);
// Rotations about x, y and z by `angle` radians (sub_820A6818, sub_820A68E8,
// sub_820A3088): the whole matrix written, the position 0.
void MatrixRotationX(Matrix* m, double angle);
void MatrixRotationY(Matrix* m, double angle);
void MatrixRotationZ(Matrix* m, double angle);
void CollisionWorldCallback(guest::Guest& g);  // sub_820B8630

}  // namespace game
