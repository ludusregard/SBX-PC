// Matrix helpers and the vector library (game/math.h, --native_matrix_math).
// The other math kernels are still recompiled.
//
// Replays depend on these floats: each step matches the game's, in order.
// Two NaNs meeting in a step may propagate the other one than the game's.

#include <cmath>

#include <simde/x86/sse4.1.h>

#include "base/settings.h"
#include "game/math.h"

// No multiply and add may be fused unless written so.
#if defined(__clang__)
#pragma clang fp contract(off)
#endif

SBX_SETTING_BOOL(native_matrix_math, true, "Overrides", "Runtime", "Matrix helpers.");

namespace {

using game::Matrix;
using game::Vector;
using guest::AddressOf;
using guest::At;
using guest::Guest;

constexpr uint32_t kIdentity = 0x82955CB0;  // Writable data.
constexpr uint32_t kOrigin = 0x82628220;    // (0, 0, 0, 1), writable data.

struct InvertibleObject {
  uint8_t unknown_0[208];
  Matrix matrix;
  uint8_t unknown_272[288];
  Matrix inverse;
};
GUEST_OFFSET(InvertibleObject, inverse, 560);

bool On() { return SBX_GET(native_matrix_math); }

constexpr float kOne = 1.0f;   // 0x82000A20
constexpr float kZero = 0.0f;  // 0x82000A24

// a * b + c and a * b - c rounded once (fmadds, fmsubs).
float MulAdd(float a, float b, float c) { return float(std::fma(double(a), double(b), double(c))); }
float MulSub(float a, float b, float c) { return float(std::fma(double(a), double(b), -double(c))); }

// The vector unit's flush to zero for the scope.
class FlushToZero {
 public:
  using Fpscr = rex::ppc::FPSCRRegister;
  FlushToZero() : saved_(Fpscr::Platform::getcsr()) {
    Fpscr::Platform::setcsr(saved_ | uint32_t(Fpscr::FlushMask));
  }
  ~FlushToZero() { Fpscr::Platform::setcsr(saved_); }
  FlushToZero(const FlushToZero&) = delete;
  FlushToZero& operator=(const FlushToZero&) = delete;

 private:
  uint32_t saved_;
};

}  // namespace

namespace game::vec {

float Sqrt(double x) { return float(std::sqrt(x)); }

void SetTranslation(Matrix& m, const Vector& v) {
  m.position = Vector{v.x, v.y, v.z, kOne};
  m.position.w = kOne;
}

void Rotate(Vector& out, const Matrix& m, const Vector& v) {
  const float x = v.x, y = v.y, z = v.z;
  const float rx = MulAdd(x, m.right.x, MulAdd(m.up.x, y, m.forward.x * z));
  const float ry = MulAdd(m.forward.y, z, MulAdd(m.right.y, x, m.up.y * y));
  const float rz = MulAdd(m.forward.z, z, MulAdd(m.right.z, x, m.up.z * y));
  out.w = kZero;
  out.x = rx;
  out.y = ry;
  out.z = rz;
}

void TransformPoint(Vector& out, const Matrix& m, const Vector& v) {
  const float x = v.x, y = v.y, z = v.z;
  const float rx = MulAdd(x, m.right.x, MulAdd(m.up.x, y, m.forward.x * z));
  const float ry = MulAdd(m.forward.y, z, MulAdd(m.right.y, x, m.up.y * y));
  const float rz = MulAdd(m.forward.z, z, MulAdd(m.right.z, x, m.up.z * y));
  const float px = m.position.x, py = m.position.y, pz = m.position.z;
  out.w = kZero;
  out.x = rx + px;
  out.y = ry + py;
  out.z = rz + pz;
}

void Add(Vector& out, const Vector& a, const Vector& b) {
  out.x = a.x + b.x;
  out.y = a.y + b.y;
  const float z = a.z + b.z;
  out.w = kOne;
  out.z = z;
}

void Sub(Vector& out, const Vector& a, const Vector& b) {
  out.x = a.x - b.x;
  out.y = a.y - b.y;
  const float z = a.z - b.z;
  out.w = kOne;
  out.z = z;
}

void ScaleTo(Vector& out, const Vector& v, double scale) {
  out.x = float(double(v.x) * scale);
  out.y = float(double(v.y) * scale);
  out.z = float(double(v.z) * scale);
  out.w = float(double(v.w) * scale);
}

// Reads interleave with the stores as in the game, so an `out` that is `a`
// gives the game's mix.
void CrossW1(Vector& out, const Vector& a, const Vector& b) {
  out.x = MulSub(b.z, a.y, a.z * b.y);
  out.y = MulSub(a.z, b.x, b.z * a.x);
  const float z = MulSub(a.x, b.y, b.x * a.y);
  out.w = kOne;
  out.z = z;
}

// vmsum3fp: lanes summed as the hardware does.
float Dot(const Vector& a, const Vector& b) {
  FlushToZero vector_mode;
  const simde__m128 sum = simde_mm_dp_ps(simde_mm_set_ps(a.x, a.y, a.z, a.w),
                                         simde_mm_set_ps(b.x, b.y, b.z, b.w), 0xEF);
  return simde_mm_cvtss_f32(simde_mm_shuffle_ps(sum, sum, 0xFF));
}

float Normalize(Vector& out, const Vector& v) {
  const float x = v.x;
  const float length = Sqrt(MulAdd(v.z, v.z, MulAdd(x, x, v.y * v.y)));
  const float inverse = kOne / length;
  out.x = inverse * x;
  out.y = inverse * v.y;
  const float z = inverse * v.z;
  out.w = kOne;
  out.z = z;
  return length;
}

float Direction(Vector& out, const Vector& to, const Vector& from) {
  out.x = to.x - from.x;
  const float y = to.y - from.y;
  out.y = y;
  const float z = to.z - from.z;
  const float x = out.x;
  out.w = kOne;
  out.z = z;
  const float length = Sqrt(MulAdd(z, z, MulAdd(x, x, y * y)));
  const float inverse = kOne / length;
  out.x = inverse * x;
  out.y = inverse * y;
  out.z = inverse * z;
  return length;
}

float Length(const Vector& v) { return Sqrt(Dot(v, v)); }

float NormalizeSelf(Vector& v) { return Normalize(v, v); }

void Sum(Vector& out, const Vector& a, const Vector& b) {
  out.w = kZero;
  Add(out, a, b);
}

void Difference(Vector& out, const Vector& a, const Vector& b) {
  out.w = kZero;
  Sub(out, a, b);
}

void SubFrom(Vector& v, const Vector& offset) { Sub(v, v, offset); }

void ScaleBy(Vector& v, double scale) { ScaleTo(v, v, scale); }

float DivideBy(Vector& v, double divisor) {
  const float scale = float(double(kOne) / divisor);
  ScaleTo(v, v, double(scale));
  return scale;
}

// Through a temporary: the same as Sub.
void DifferenceW1(Vector& out, const Vector& a, const Vector& b) {
  Vector difference;
  Sub(difference, a, b);
  out.x = difference.x;
  out.y = difference.y;
  out.z = difference.z;
  out.w = kOne;
}

void AddTo(Vector& v, const Vector& offset) { Add(v, v, offset); }

// Through a temporary: the same as Add.
void SumW1(Vector& out, const Vector& a, const Vector& b) {
  Vector sum;
  Add(sum, a, b);
  out.x = sum.x;
  out.y = sum.y;
  out.z = sum.z;
  out.w = kOne;
}

// w cleared first: a vector scaled in place gets 0 times the scale.
void Scaled(Vector& out, const Vector& v, double scale) {
  out.w = kZero;
  ScaleTo(out, v, scale);
}

void ScaledW1(Vector& out, const Vector& v, double scale) {
  Vector scaled;
  ScaleTo(scaled, v, scale);
  out.x = scaled.x;
  out.y = scaled.y;
  out.z = scaled.z;
  out.w = kOne;
}

void Cross(Vector& out, const Vector& a, const Vector& b) {
  const float ax = a.x, ay = a.y, az = a.z, bx = b.x, by = b.y, bz = b.z;
  out.x = MulSub(bz, ay, by * az);
  out.y = MulSub(bx, az, ax * bz);
  out.z = MulSub(ax, by, bx * ay);
  out.w = kZero;
}

void Lerp(Vector& out, const Vector& a, const Vector& b, double t) {
  Vector difference;
  Sub(difference, a, b);
  Vector scaled;
  ScaleTo(scaled, difference, t);
  out.w = kZero;
  Sub(out, a, scaled);
}

}  // namespace game::vec

#define SBX_MATRIX_FALLBACK(name)   \
  REX_FUNC_PROLOGUE();              \
  if (!On()) {                      \
    __imp__##name(ctx, base);       \
    return;                         \
  }                                 \
  Guest g(ctx, base);

// SetWsToOne
extern "C" REX_FUNC(sub_8209B158) {
  SBX_MATRIX_FALLBACK(sub_8209B158)
  Matrix* m = At<Matrix>(ctx.r3.u32);
  m->right.w = 1.0f;
  m->up.w = 1.0f;
  m->forward.w = 1.0f;
  m->position.w = 1.0f;
}

// ObjectInverse
extern "C" REX_FUNC(sub_820A9B80) {
  SBX_MATRIX_FALLBACK(sub_820A9B80)
  InvertibleObject* object = At<InvertibleObject>(ctx.r3.u32);
  g.Call(sub_820A9AD8, &object->inverse, &object->matrix);  // Matrix::Inverse
}

// Matrix::Set: returns r3's position row.
extern "C" REX_FUNC(sub_82290FE0) {
  SBX_MATRIX_FALLBACK(sub_82290FE0)
  Matrix* m = At<Matrix>(ctx.r3.u32);
  *m = *At<Matrix>(ctx.r4.u32);
  ctx.r3.u64 = AddressOf(&m->position);
}

// Matrix::SetIdentity
extern "C" REX_FUNC(sub_82291120) {
  SBX_MATRIX_FALLBACK(sub_82291120)
  g.Call(sub_82290FE0, ctx.r3.u32, kIdentity);  // Matrix::Set
}

// Matrix::FromQuaternionAndRow: returns its position row.
extern "C" REX_FUNC(sub_82291218) {
  SBX_MATRIX_FALLBACK(sub_82291218)
  Matrix* m = At<Matrix>(ctx.r3.u32);
  g.Call(sub_82291130, m);  // Matrix::FromQuaternion (r4 as given)
  m->position = *At<Vector>(kOrigin);
  ctx.r3.u64 = AddressOf(&m->position);
}

// Matrix::MultiplyReversed: r3 = r5 x r4.
extern "C" REX_FUNC(sub_822913C8) {
  SBX_MATRIX_FALLBACK(sub_822913C8)
  g.Call(sub_82290FD8, ctx.r3.u32, ctx.r5.u32, ctx.r4.u32);  // Matrix::Multiply
}

// Vec3::SwapXZ
extern "C" REX_FUNC(sub_820AB640) {
  SBX_MATRIX_FALLBACK(sub_820AB640)
  Vector* v = At<Vector>(ctx.r3.u32);
  const guest::f32_be x = v->x;
  v->x = v->z;
  v->z = x;
}

// --- Vector library hooks ---
// The float mode is set as the game's first float step sets it; r3 and f1
// are left as the game leaves them where a caller may read them.

#define SBX_VECTOR_FALLBACK(name) \
  SBX_MATRIX_FALLBACK(name)       \
  ctx.fpscr.disableFlushMode();

namespace {
Vector& VectorAt(const PPCRegister& r) { return *At<Vector>(r.u32); }
Matrix& MatrixAt(const PPCRegister& r) { return *At<Matrix>(r.u32); }
}  // namespace

// sqrtf
extern "C" REX_FUNC(sub_82290FD0) {
  SBX_VECTOR_FALLBACK(sub_82290FD0)
  ctx.f1.f64 = double(game::vec::Sqrt(ctx.f1.f64));
}

// Matrix::SetTranslation: returns its position row.
extern "C" REX_FUNC(sub_82291258) {
  SBX_VECTOR_FALLBACK(sub_82291258)
  Matrix& m = MatrixAt(ctx.r3);
  game::vec::SetTranslation(m, VectorAt(ctx.r4));
  ctx.r3.u64 = AddressOf(&m.position);
}

// Matrix::Rotate
extern "C" REX_FUNC(sub_822912C0) {
  SBX_VECTOR_FALLBACK(sub_822912C0)
  game::vec::Rotate(VectorAt(ctx.r3), MatrixAt(ctx.r4), VectorAt(ctx.r5));
}

// Matrix::TransformPoint
extern "C" REX_FUNC(sub_82291330) {
  SBX_VECTOR_FALLBACK(sub_82291330)
  game::vec::TransformPoint(VectorAt(ctx.r3), MatrixAt(ctx.r4), VectorAt(ctx.r5));
}

// Vec3::Add, Sub
extern "C" REX_FUNC(sub_82291A68) {
  SBX_VECTOR_FALLBACK(sub_82291A68)
  game::vec::Add(VectorAt(ctx.r3), VectorAt(ctx.r4), VectorAt(ctx.r5));
}
extern "C" REX_FUNC(sub_82291AA8) {
  SBX_VECTOR_FALLBACK(sub_82291AA8)
  game::vec::Sub(VectorAt(ctx.r3), VectorAt(ctx.r4), VectorAt(ctx.r5));
}

// Vec4::ScaleTo
extern "C" REX_FUNC(sub_82291AE8) {
  SBX_VECTOR_FALLBACK(sub_82291AE8)
  game::vec::ScaleTo(VectorAt(ctx.r3), VectorAt(ctx.r4), ctx.f1.f64);
}

// Vec3::CrossW1, Cross
extern "C" REX_FUNC(sub_82291B48) {
  SBX_VECTOR_FALLBACK(sub_82291B48)
  game::vec::CrossW1(VectorAt(ctx.r3), VectorAt(ctx.r4), VectorAt(ctx.r5));
}
extern "C" REX_FUNC(sub_82291F58) {
  SBX_VECTOR_FALLBACK(sub_82291F58)
  game::vec::Cross(VectorAt(ctx.r3), VectorAt(ctx.r4), VectorAt(ctx.r5));
}

// Vec3::Dot, Vec3::DotOf
extern "C" REX_FUNC(sub_82291BB0) {
  SBX_VECTOR_FALLBACK(sub_82291BB0)
  ctx.f1.f64 = double(game::vec::Dot(VectorAt(ctx.r3), VectorAt(ctx.r4)));
}
extern "C" REX_FUNC(sub_82292048) {
  SBX_VECTOR_FALLBACK(sub_82292048)
  ctx.f1.f64 = double(game::vec::Dot(VectorAt(ctx.r3), VectorAt(ctx.r4)));
}

// Vec3::Normalize
extern "C" REX_FUNC(sub_82291BF0) {
  SBX_VECTOR_FALLBACK(sub_82291BF0)
  ctx.f1.f64 = double(game::vec::Normalize(VectorAt(ctx.r3), VectorAt(ctx.r4)));
}

// Vec3::Direction
extern "C" REX_FUNC(sub_82291C40) {
  SBX_VECTOR_FALLBACK(sub_82291C40)
  ctx.f1.f64 = double(game::vec::Direction(VectorAt(ctx.r3), VectorAt(ctx.r4), VectorAt(ctx.r5)));
}

// Vec3::Length
extern "C" REX_FUNC(sub_82291CB0) {
  SBX_VECTOR_FALLBACK(sub_82291CB0)
  ctx.f1.f64 = double(game::vec::Length(VectorAt(ctx.r3)));
}

// Vec3::NormalizeSelf
extern "C" REX_FUNC(sub_82291CD8) {
  SBX_VECTOR_FALLBACK(sub_82291CD8)
  ctx.f1.f64 = double(game::vec::NormalizeSelf(VectorAt(ctx.r3)));
}

// Vec3::Sum, Difference, DifferenceW1, SumW1
extern "C" REX_FUNC(sub_82291CE0) {
  SBX_VECTOR_FALLBACK(sub_82291CE0)
  game::vec::Sum(VectorAt(ctx.r3), VectorAt(ctx.r4), VectorAt(ctx.r5));
}
extern "C" REX_FUNC(sub_82291D20) {
  SBX_VECTOR_FALLBACK(sub_82291D20)
  game::vec::Difference(VectorAt(ctx.r3), VectorAt(ctx.r4), VectorAt(ctx.r5));
}
extern "C" REX_FUNC(sub_82291D90) {
  SBX_VECTOR_FALLBACK(sub_82291D90)
  game::vec::DifferenceW1(VectorAt(ctx.r3), VectorAt(ctx.r4), VectorAt(ctx.r5));
}
extern "C" REX_FUNC(sub_82291E08) {
  SBX_VECTOR_FALLBACK(sub_82291E08)
  game::vec::SumW1(VectorAt(ctx.r3), VectorAt(ctx.r4), VectorAt(ctx.r5));
}

// Vec3::SubFrom, AddTo
extern "C" REX_FUNC(sub_82291D60) {
  SBX_VECTOR_FALLBACK(sub_82291D60)
  game::vec::SubFrom(VectorAt(ctx.r3), VectorAt(ctx.r4));
}
extern "C" REX_FUNC(sub_82291DF8) {
  SBX_VECTOR_FALLBACK(sub_82291DF8)
  game::vec::AddTo(VectorAt(ctx.r3), VectorAt(ctx.r4));
}

// Vec4::ScaleBy, DivideBy: DivideBy returns the scale it used in f1.
extern "C" REX_FUNC(sub_82291D70) {
  SBX_VECTOR_FALLBACK(sub_82291D70)
  game::vec::ScaleBy(VectorAt(ctx.r3), ctx.f1.f64);
}
extern "C" REX_FUNC(sub_82291D78) {
  SBX_VECTOR_FALLBACK(sub_82291D78)
  ctx.f1.f64 = double(game::vec::DivideBy(VectorAt(ctx.r3), ctx.f1.f64));
}

// Vec4::Scaled (sub_82291EB0 takes the vector in r5), ScaledW1
extern "C" REX_FUNC(sub_82291E70) {
  SBX_VECTOR_FALLBACK(sub_82291E70)
  game::vec::Scaled(VectorAt(ctx.r3), VectorAt(ctx.r4), ctx.f1.f64);
}
extern "C" REX_FUNC(sub_82291EB0) {
  SBX_VECTOR_FALLBACK(sub_82291EB0)
  game::vec::Scaled(VectorAt(ctx.r3), VectorAt(ctx.r5), ctx.f1.f64);
}
extern "C" REX_FUNC(sub_82291EF0) {
  SBX_VECTOR_FALLBACK(sub_82291EF0)
  game::vec::ScaledW1(VectorAt(ctx.r3), VectorAt(ctx.r4), ctx.f1.f64);
}

// Vec3::Lerp: r3 out, r5 a, r6 b, f1 t.
extern "C" REX_FUNC(sub_82291FA8) {
  SBX_VECTOR_FALLBACK(sub_82291FA8)
  game::vec::Lerp(VectorAt(ctx.r3), VectorAt(ctx.r5), VectorAt(ctx.r6), ctx.f1.f64);
}
