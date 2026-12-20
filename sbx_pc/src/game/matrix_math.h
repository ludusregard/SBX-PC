// The matrix kernels the game calls through its whole code (copy, multiply,
// a vector through a matrix), native in matrix_math.cpp.

#pragma once

#include "game/math.h"

namespace game {

// Matrix::FromValues (sub_82090000): the 16 values in row order, each read
// from its address (the rows' w set to 1 first).
void MatrixFromValues(Matrix* m, const guest::f32_be* const values[16]);
// Matrix::Copy (sub_820A0E18): the 64 bytes as the game copies them (an
// overlapping copy mixes as the game's does).
void MatrixCopy(guest::Guest& g, Matrix* to, const Matrix* from);
// Matrix::Multiply (sub_8209BE70): out = a * b, rows times b's columns on the
// vector unit; `out` taken 16-byte aligned (the vector stores').
void MatrixMultiply(guest::Guest& g, Matrix* out, const Matrix* a, const Matrix* b);
// Vec4::Transform (sub_820AB518): out = v * m (the row vector through the
// matrix); `out` and `v` taken 16-byte aligned (the vector loads and stores').
void VectorTransform(guest::Guest& g, Vector* out, const Matrix* m, const Vector* v);

// The graphics library's matrix multiply (out = a * b) and transpose, which
// stay with the library (Matrix::Multiply, sub_82290FD8; Matrix::Transpose,
// sub_82291118).
void MatrixMultiplyLibrary(guest::Guest& g, Matrix* out, const Matrix* a, const Matrix* b);
void MatrixTransposeLibrary(guest::Guest& g, Matrix* out, const Matrix* m);

// Matrix::ProjectPoint (sub_82291040): the point through the matrix, divided by w (w 1).
void MatrixProjectPoint(Vector* out, const Matrix* m, const Vector* point);
// Matrix::FromQuaternion (sub_82291130): the rotation rows' first three
// columns from a quaternion of any length; the rest left.
void MatrixFromQuaternion(Matrix* m, const Vector* q);
void MatrixFromQuaternion(guest::Guest& g, Matrix* m, const Vector* q);
// Matrix::FromQuaternionAndRow (sub_82291218): the rotation and the origin as the position.
void MatrixFromQuaternionAndRow(Matrix* m, const Vector* q);
// Matrix::InverseRotate (sub_822913D8): the direction through the matrix's
// transposed rotation (w 0). Returns `out`.
Vector* MatrixInverseRotate(guest::Guest& g, Vector* out, const Matrix* m, const Vector* v);
// Matrix::TransformPoint (sub_82291330): the point through the matrix (w 0).
// Returns `out`.
Vector* MatrixTransformPoint(guest::Guest& g, Vector* out, const Matrix* m, const Vector* v);

// Quaternions: x, y, z, then w.
float QuaternionLengthSquared(const Vector* q);                      // sub_822916F0
void QuaternionFromMatrix(Vector* out, const Matrix* m);              // sub_82291518
void QuaternionFromMatrix(guest::Guest& g, Vector* out, const Matrix* m);
void QuaternionMultiply(Vector* out, const Vector* a, const Vector* b);  // sub_822917B8
// Returns `out`.
Vector* QuaternionMultiply(guest::Guest& g, Vector* out, const Vector* a, const Vector* b);
// The x axis turned by the quaternion, as a point (w 1) (sub_82291830).
void QuaternionXAxis(Vector* out, const Vector* q);
void QuaternionXAxis(guest::Guest& g, Vector* out, const Vector* q);
// The angle's half sine and cosine through the C runtime (sub_820B0CF8);
// a zero angle gives the identity (sub_822918A8).
void QuaternionFromAxisAngle(guest::Guest& g, Vector* out, const Vector* axis, double angle);
void QuaternionNormalizeSelf(Vector* q);  // sub_82291950
void QuaternionNormalizeSelf(guest::Guest& g, Vector* q);

// Pose::RotatePoint (sub_82291A10): the point scaled by the pose's scale and
// turned by its rotation (no translation).
void PoseRotatePoint(Vector* out, const ScaledPose* pose, const Vector* point);
// Returns `out`.
Vector* PoseRotatePoint(guest::Guest& g, Vector* out, const ScaledPose* pose, const Vector* point);
// Lerp (sub_82292038): a - (a - b) t.
float LerpScalar(double t, double a, double b);
float LerpScalar(guest::Guest& g, double t, double a, double b);

// The game's entry points to the rotations (sub_820A6818, sub_820A68E8,
// sub_820A3088) and the Vec3 kernels (sub_82291CD8 the length, sub_82291CE0,
// sub_82291D20, sub_82291DF8; those with an out vector return it). These, and
// the Guest overloads above, turn flush-to-zero off first, as the game's
// scalar code runs.
void MatrixRotationX(guest::Guest& g, Matrix* m, double angle);
void MatrixRotationY(guest::Guest& g, Matrix* m, double angle);
void MatrixRotationZ(guest::Guest& g, Matrix* m, double angle);
float Vec3NormalizeSelf(guest::Guest& g, Vector* v);
Vector* Vec3Sum(guest::Guest& g, Vector* out, const Vector* a, const Vector* b);
Vector* Vec3Difference(guest::Guest& g, Vector* out, const Vector* a, const Vector* b);
void Vec3AddTo(guest::Guest& g, Vector* v, const Vector* offset);

// Matrix::Inverse (sub_820A9AD8): the cofactors over the determinant on the
// vector unit; `inverse` taken 16-byte aligned.
void MatrixInverse(guest::Guest& g, Matrix* inverse, const Matrix* m);
// Matrix::TransposeRotation (sub_820D18F8): the rotation transposed, the
// position row 0, 0, 0, 1.
void MatrixTransposeRotation(guest::Guest& g, Matrix* out, const Matrix* m);
// Matrix::LookTo (sub_820D19B8): the view matrix of a camera at `eye` facing
// `direction` with `up` above.
void MatrixLookTo(guest::Guest& g, Matrix* view, const Vector* eye, const Vector* direction,
                  const Vector* up);

}  // namespace game
