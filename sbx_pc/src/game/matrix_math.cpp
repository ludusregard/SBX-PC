// Matrix helpers and the vector library (game/math.h).
// The other math kernels are still recompiled.
//
// Replays depend on these floats: each step matches the game's, in order.
// Two NaNs meeting in a step may propagate the other one than the game's.

#include <bit>
#include <climits>
#include <cmath>

#include <simde/x86/sse4.1.h>

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/library_leftovers.h"
#include "game/math.h"
#include "game/matrix_math.h"
#include "game/physics.h"
#include "game/vector_ops.h"
#include "game/vector_unit.h"
#include "renderer/buffers.h"

// No multiply and add may be fused unless written so.
#if defined(__clang__)
#pragma clang fp contract(off)
#endif


namespace {

using game::Matrix;
using game::Vector;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::StackFrame;

constexpr uint32_t kIdentity = 0x82955CB0;  // Writable data.
constexpr uint32_t kOrigin = 0x82628220;    // (0, 0, 0, 1), writable data.

struct InvertibleObject {
  uint8_t unknown_0[208];
  Matrix matrix;
  uint8_t unknown_272[288];
  Matrix inverse;
};
GUEST_OFFSET(InvertibleObject, inverse, 560);


constexpr float kOne = 1.0f;   // 0x82000A20
constexpr float kZero = 0.0f;  // 0x82000A24

// a * b + c and a * b - c rounded once.
float MulAdd(float a, float b, float c) { return float(std::fma(double(a), double(b), double(c))); }
float MulSub(float a, float b, float c) { return float(std::fma(double(a), double(b), -double(c))); }

// The vector unit's flush to zero for the scope.
class FlushToZero {
 public:
  using Fpscr = guest::FloatMode;
  FlushToZero() : saved_(Fpscr::getcsr()) {
    Fpscr::setcsr(saved_ | uint32_t(Fpscr::kFlushMask));
  }
  ~FlushToZero() { Fpscr::setcsr(saved_); }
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

// The dot of x, y and z, the lanes summed in the vector unit's order.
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
  GUEST_FUNC_PROLOGUE();            \
  Guest g(ctx, base);

namespace game {

// Vec3::SwapXZ
void Vec3SwapXZ(Vector* v) {
  const guest::f32_be x = v->x;
  v->x = v->z;
  v->z = x;
}

// Matrix::Set: returns the destination's position row.
uint32_t MatrixSet(Matrix* m, Matrix* matrix) {
  *m = *matrix;
  return AddressOf(&m->position);
}

// Matrix::SetIdentity: a copy of the identity the game keeps at kIdentity.
void MatrixSetIdentity(Matrix* m) { MatrixSet(m, At<Matrix>(kIdentity)); }

namespace {

using Lanes = simde__m128;

// A vector as the generated code keeps it in a register: lane 3 is element 0.
Lanes LoadLanes(uint32_t address) {
  const Vector& v = *At<Vector>(address);
  return simde_mm_set_ps(v.x, v.y, v.z, v.w);
}
Lanes Splat(float value) { return simde_mm_set1_ps(value); }
float First(Lanes v) { return simde_mm_cvtss_f32(simde_mm_shuffle_ps(v, v, 0xFF)); }
float Lane(Lanes v, int element) {
  alignas(16) float lanes[4];
  simde_mm_store_ps(lanes, v);
  return lanes[3 - element];
}
// The four products' sum in every lane.
Lanes Dot4(Lanes a, Lanes b) { return simde_mm_dp_ps(a, b, 0xFF); }

// The series' coefficients (.rdata): cosine's even powers 0 to 6, 8 to 14 and
// 16 to 22, sine's odd powers 1 to 7, 9 to 15 and 17 to 23.
constexpr uint32_t kCosine0 = 0x820009E0;
constexpr uint32_t kCosine8 = 0x820009F0;
constexpr uint32_t kCosine16 = 0x82000A00;
constexpr uint32_t kSine1 = 0x820009B0;
constexpr uint32_t kSine9 = 0x820009C0;
constexpr uint32_t kSine17 = 0x820009D0;
constexpr float kTurn = std::bit_cast<float>(0x40C90FDBu);         // 2 pi, [0x82001F80]
constexpr float kInverseTurn = std::bit_cast<float>(0x3E22F983u);  // 1 / (2 pi), [0x82001F7C]
constexpr uint32_t kPiBits = 0x40490FDB;

// The rows a rotation leaves, written in the order `order` gives.
void WriteRotation(Matrix* m, const Vector (&rows)[4], const int (&order)[4]) {
  Vector* out[4] = {&m->right, &m->up, &m->forward, &m->position};
  for (int i : order) {
    *out[i] = rows[i];
  }
}

}  // namespace

void SinCos(double angle, float* sine, float* cosine) {
  // Whole turns off: pi with the angle's sign, added, over a turn, truncated.
  const uint32_t sign = std::bit_cast<uint32_t>(float(angle)) & 0x80000000u;
  const float half_turn = std::bit_cast<float>(sign | kPiBits);
  const float shifted = float(double(half_turn) + angle);
  const float turns = float(double(shifted) * double(kInverseTurn));
  const float whole = float(double(base::TruncateToInt32(double(turns))));
  const float x = float(-std::fma(double(whole), double(kTurn), -angle));
  const float x2 = x * x;
  const float x3 = x2 * x;

  float a, b, c, d, e, f;
  {
    FlushToZero vector_mode;
    const Lanes powers = simde_mm_set_ps(1.0f, x, x2, x3);
    const Lanes even = simde_mm_mul_ps(powers, powers);  // 1, x^2, x^4, x^6
    const Lanes odd = simde_mm_mul_ps(even, Splat(x));   // x, x^3, x^5, x^7
    a = First(Dot4(even, LoadLanes(kCosine0)));
    b = First(Dot4(odd, LoadLanes(kSine1)));
    const Lanes step = simde_mm_mul_ps(Splat(Lane(even, 3)), Splat(x2));  // x^8
    const Lanes even8 = simde_mm_mul_ps(even, step);
    const Lanes odd9 = simde_mm_mul_ps(odd, step);
    const Lanes even16 = simde_mm_mul_ps(even8, step);
    const Lanes odd17 = simde_mm_mul_ps(odd9, step);
    c = First(Dot4(even8, LoadLanes(kCosine8)));
    d = First(Dot4(odd9, LoadLanes(kSine9)));
    e = First(Dot4(odd17, LoadLanes(kSine17)));
    f = First(Dot4(even16, LoadLanes(kCosine16)));
  }
  *cosine = (f + c) + a;
  *sine = (e + d) + b;
}

namespace vec {

void QuaternionRotate(Vector& out, const Vector& q, const Vector& v) {
  constexpr float kTwo = 2.0f;  // 0x820021A8
  const float x = q.x, y = q.y, z = q.z, w = q.w;
  const float vx = v.x, vy = v.y, vz = v.z;
  float scale = MulSub(w, w, x * x);
  float dot = MulAdd(vz, z, vy * y);
  const float w2 = w * kTwo;
  const float cross_y = MulSub(vx, z, vz * x);
  const float cross_x = MulSub(vz, y, vy * z);
  const float cross_z = MulSub(vy, x, vx * y);
  scale = -MulSub(y, y, scale);
  dot = MulAdd(vx, x, dot);
  scale = -MulSub(z, z, scale);
  const float dot2 = dot * kTwo;
  const float rx = MulAdd(cross_x, w2, vx * scale);
  const float ry = MulAdd(cross_y, w2, vy * scale);
  const float rz = MulAdd(cross_z, w2, vz * scale);
  out.x = MulAdd(x, dot2, rx);
  out.y = MulAdd(y, dot2, ry);
  out.z = MulAdd(z, dot2, rz);
  out.w = kZero;
}

}  // namespace vec

void PoseTransformPoint(Vector& out, const ScaledPose& pose, const Vector& point) {
  Vector scaled, rotated;
  vec::Scaled(scaled, point, double(float(pose.scale)));
  vec::QuaternionRotate(rotated, pose.rotation, scaled);
  vec::Sum(out, rotated, pose.translation);
}

void MatrixRotationX(Matrix* m, double angle) {
  float s, c;
  SinCos(angle, &s, &c);
  const Vector rows[4] = {{1, 0, 0, 0}, {0, c, s, 0}, {0, -s, c, 0}, {0, 0, 0, 1}};
  WriteRotation(m, rows, {3, 0, 1, 2});
}

void MatrixRotationY(Matrix* m, double angle) {
  float s, c;
  SinCos(angle, &s, &c);
  const Vector rows[4] = {{c, 0, -s, 0}, {0, 1, 0, 0}, {s, 0, c, 0}, {0, 0, 0, 1}};
  WriteRotation(m, rows, {1, 3, 2, 0});
}

void MatrixRotationZ(Matrix* m, double angle) {
  float s, c;
  SinCos(angle, &s, &c);
  const Vector rows[4] = {{c, s, 0, 0}, {-s, c, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
  WriteRotation(m, rows, {2, 3, 1, 0});
}

}  // namespace game

namespace game {

void MatrixMultiplyLibrary(Guest& g, Matrix* out, const Matrix* a, const Matrix* b) {
  library::MatrixMultiply(g, AddressOf(out), AddressOf(a), AddressOf(b));
}

void MatrixTransposeLibrary(Guest& g, Matrix* out, const Matrix* m) {
  library::MatrixTranspose(g, AddressOf(out), AddressOf(m));
}

void MatrixProjectPoint(Vector* out, const Matrix* m, const Vector* point) {
  const float x = point->x, y = point->y, z = point->z;
  float w = MulAdd(m->right.w, x, m->up.w * y);
  float py = MulAdd(m->right.y, x, m->up.y * y);
  float pz = MulAdd(m->right.z, x, m->up.z * y);
  float px = MulAdd(x, m->right.x, y * m->up.x);
  out->w = kOne;
  w = MulAdd(m->forward.w, z, w);
  py = MulAdd(m->forward.y, z, py);
  pz = MulAdd(m->forward.z, z, pz);
  px = MulAdd(m->forward.x, z, px);
  w = w + m->position.w;
  py = py + m->position.y;
  pz = pz + m->position.z;
  px = px + m->position.x;
  const float inverse = kOne / w;
  out->x = px * inverse;
  out->y = inverse * py;
  out->z = inverse * pz;
}

void MatrixFromQuaternion(Matrix* m, const Vector* q) {
  constexpr float kTwo = 2.0f;  // 0x820021A8
  const float length_squared = QuaternionLengthSquared(q);
  const float x = q->x, y = q->y, z = q->z, w = q->w;
  const float scale = kTwo / length_squared;
  const float y2 = y * scale;
  const float z2 = z * scale;
  const float x2 = x * scale;
  const float yy = y * y2;
  const float zz = z * z2;
  const float xx = x * x2;
  const float wy = w * y2;
  const float wx = w * x2;
  const float xy = x * y2;
  const float wz = w * z2;
  const float xz = x * z2;
  const float yz = y * z2;
  m->right.y = xy + wz;
  m->right.z = xz - wy;
  m->forward.x = xz + wy;
  m->up.x = xy - wz;
  m->right.x = kOne - (zz + yy);
  m->up.z = yz + wx;
  m->up.y = kOne - (zz + xx);
  m->forward.y = yz - wx;
  m->forward.z = kOne - (yy + xx);
}

void MatrixFromQuaternionAndRow(Matrix* m, const Vector* q) {
  MatrixFromQuaternion(m, q);
  m->position = *At<Vector>(kOrigin);
}

Vector* MatrixInverseRotate(Guest& g, Vector* out, const Matrix* m, const Vector* v) {
  g.ctx.fpscr.disableFlushMode();
  // The transpose goes through the library, into the original's frame.
  guest::StackFrame frame(g.ctx, 176);
  Matrix* t = At<Matrix>(frame.Local(80));
  MatrixTransposeLibrary(g, t, m);
  const float y = v->y, z = v->z;
  const float fz = z * t->forward.x;
  const float hz = z * t->forward.z;
  out->w = kZero;
  const float uy = y * t->up.y;
  const float x = v->x;
  float rx = MulAdd(x, t->right.x, fz);
  float ry = MulAdd(z, t->forward.y, uy);
  float rz = MulAdd(x, t->right.z, hz);
  rx = MulAdd(y, t->up.x, rx);
  out->x = rx;
  ry = MulAdd(x, t->right.y, ry);
  out->y = ry;
  rz = MulAdd(y, t->up.z, rz);
  out->z = rz;
  return out;
}

float QuaternionLengthSquared(const Vector* q) {
  float sum = q->y * q->y;
  sum = MulAdd(q->x, q->x, sum);
  sum = MulAdd(q->z, q->z, sum);
  return MulAdd(q->w, q->w, sum);
}

namespace {

// A matrix element by row and column.
float Element(const Matrix* m, int row, int column) {
  const Vector* rows = &m->right;
  const f32_be* values = &rows[row].x;
  return values[column];
}

}  // namespace

// The largest of the trace and the diagonal picks how the quaternion is built.
void QuaternionFromMatrix(Vector* out, const Matrix* m) {
  constexpr float kHalf = 0.5f;  // 0x82001BDC
  const float m22 = m->forward.z;
  const float m00 = m->right.x;
  const float m11 = m->up.y;
  const float trace = (m00 + m22) + m11;
  if (trace > kZero) {
    const float root = vec::Sqrt(double(trace + kOne));
    out->w = root * kHalf;
    const float scale = kHalf / root;
    out->x = (m->up.z - m->forward.y) * scale;
    out->y = (m->forward.x - m->right.z) * scale;
    out->z = (m->right.y - m->up.x) * scale;
    return;
  }
  int i = 0;
  if (m11 > m00) {
    i = 1;
  }
  if (m22 > Element(m, i, i)) {
    i = 2;
  }
  constexpr int kNext[3] = {1, 2, 0};
  const int j = kNext[i];
  const int k = kNext[j];
  float q[3];
  float root = vec::Sqrt(double((Element(m, i, i) - (Element(m, k, k) + Element(m, j, j))) + kOne));
  q[i] = root * kHalf;
  if (root != kZero) {
    root = kHalf / root;
  }
  out->w = (Element(m, j, k) - Element(m, k, j)) * root;
  q[j] = (Element(m, j, i) + Element(m, i, j)) * root;
  q[k] = (Element(m, k, i) + Element(m, i, k)) * root;
  out->x = q[0];
  out->y = q[1];
  out->z = q[2];
}

void QuaternionMultiply(Vector* out, const Vector* a, const Vector* b) {
  const float ax = a->x, ay = a->y, az = a->z, aw = a->w;
  const float bx = b->x, by = b->y, bz = b->z, bw = b->w;
  float y = by * aw;
  float z = az * bw;
  float x = ax * bw;
  float w = bx * ax;
  y = MulAdd(az, bx, y);
  z = MulAdd(by, ax, z);
  x = MulAdd(bx, aw, x);
  w = MulSub(aw, bw, w);
  y = MulAdd(bw, ay, y);
  z = MulAdd(aw, bz, z);
  x = MulAdd(bz, ay, x);
  w = -MulSub(by, ay, w);
  out->y = -MulSub(ax, bz, y);
  out->z = -MulSub(bx, ay, z);
  out->x = -MulSub(by, az, x);
  out->w = -MulSub(az, bz, w);
}

void QuaternionXAxis(Vector* out, const Vector* q) {
  out->x = kOne;
  out->y = kZero;
  out->z = kZero;
  out->w = kOne;
  Matrix rotation;
  MatrixSetIdentity(&rotation);
  MatrixFromQuaternionAndRow(&rotation, q);
  MatrixProjectPoint(out, &rotation, out);
}

void QuaternionFromAxisAngle(Guest& g, Vector* out, const Vector* axis, double angle) {
  g.ctx.fpscr.disableFlushMode();
  constexpr float kHalf = 0.5f;  // 0x82001BDC
  if (angle == double(kZero)) {
    out->x = kZero;
    out->y = kZero;
    out->z = kZero;
    out->w = kOne;
    return;
  }
  // The sine and cosine are written to the original's frame.
  guest::StackFrame frame(g.ctx, 112);
  const uint32_t sine = frame.Local(80);
  const uint32_t cosine = frame.Local(84);
  g.ctx.f1.f64 = double(float(angle * double(kHalf)));
  RuntimeSinCos(g, g.ctx.f1.f64, At<f32_be>(sine), At<f32_be>(cosine));  // SinCos through the C runtime
  const float s = *guest::At<f32_be>(sine);
  out->x = axis->x * s;
  out->y = axis->y * s;
  const float z = axis->z;
  out->w = *guest::At<f32_be>(cosine);
  out->z = z * s;
}

void QuaternionNormalizeSelf(Vector* q) {
  const float x = q->x, y = q->y, z = q->z, w = q->w;
  float sum = y * y;
  sum = MulAdd(x, x, sum);
  sum = MulAdd(z, z, sum);
  sum = MulAdd(w, w, sum);
  const float inverse = kOne / float(std::sqrt(double(sum)));
  q->x = x * inverse;
  q->w = w * inverse;
  q->y = y * inverse;
  q->z = z * inverse;
}

void PoseRotatePoint(Vector* out, const ScaledPose* pose, const Vector* point) {
  Vector scaled;
  vec::Scaled(scaled, *point, double(float(pose->scale)));
  Vector rotated;
  vec::QuaternionRotate(rotated, pose->rotation, scaled);
  *out = rotated;
}

float LerpScalar(double t, double a, double b) {
  const float difference = float(a - b);
  return float(-std::fma(double(difference), t, -a));
}

}  // namespace game

// SetWsToOne
extern "C" GUEST_FUNC(sub_8209B158) {
  SBX_MATRIX_FALLBACK(sub_8209B158)
  Matrix* m = At<Matrix>(ctx.r3.u32);
  m->right.w = 1.0f;
  m->up.w = 1.0f;
  m->forward.w = 1.0f;
  m->position.w = 1.0f;
}

// ObjectInverse
extern "C" GUEST_FUNC(sub_820A9B80) {
  SBX_MATRIX_FALLBACK(sub_820A9B80)
  InvertibleObject* object = At<InvertibleObject>(ctx.r3.u32);
  game::MatrixInverse(g, &object->inverse, &object->matrix);
}

// Matrix::Set
extern "C" GUEST_FUNC(sub_82290FE0) {
  SBX_MATRIX_FALLBACK(sub_82290FE0)
  ctx.r3.u64 = game::MatrixSet(At<Matrix>(ctx.r3.u32), At<Matrix>(ctx.r4.u32));
}

// Matrix::SetIdentity
extern "C" GUEST_FUNC(sub_82291120) {
  SBX_MATRIX_FALLBACK(sub_82291120)
  game::MatrixSetIdentity(At<Matrix>(ctx.r3.u32));
}

// Matrix::FromQuaternionAndRow: returns its position row.
extern "C" GUEST_FUNC(sub_82291218) {
  SBX_MATRIX_FALLBACK(sub_82291218)
  ctx.fpscr.disableFlushMode();
  Matrix* m = At<Matrix>(ctx.r3.u32);
  game::MatrixFromQuaternionAndRow(m, At<Vector>(ctx.r4.u32));
  ctx.r3.u64 = AddressOf(&m->position);
}

// Matrix::MultiplyReversed: r3 = r5 x r4.
extern "C" GUEST_FUNC(sub_822913C8) {
  SBX_MATRIX_FALLBACK(sub_822913C8)
  game::MatrixMultiplyLibrary(g, At<Matrix>(ctx.r3.u32), At<Matrix>(ctx.r5.u32),
                              At<Matrix>(ctx.r4.u32));
}

// Matrix::Multiply: r3 = r4 x r5 (the library's).
extern "C" GUEST_FUNC(sub_82290FD8) {
  SBX_MATRIX_FALLBACK(sub_82290FD8)
  game::MatrixMultiplyLibrary(g, At<Matrix>(ctx.r3.u32), At<Matrix>(ctx.r4.u32),
                              At<Matrix>(ctx.r5.u32));
}

// Matrix::Transpose: r3 = r4 transposed (the library's).
extern "C" GUEST_FUNC(sub_82291118) {
  SBX_MATRIX_FALLBACK(sub_82291118)
  game::MatrixTransposeLibrary(g, At<Matrix>(ctx.r3.u32), At<Matrix>(ctx.r4.u32));
}

// Vec3::SwapXZ
extern "C" GUEST_FUNC(sub_820AB640) {
  SBX_MATRIX_FALLBACK(sub_820AB640)
  game::Vec3SwapXZ(At<Vector>(ctx.r3.u32));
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
extern "C" GUEST_FUNC(sub_82290FD0) {
  SBX_VECTOR_FALLBACK(sub_82290FD0)
  ctx.f1.f64 = double(game::vec::Sqrt(ctx.f1.f64));
}

// Matrix::SetTranslation: returns its position row.
extern "C" GUEST_FUNC(sub_82291258) {
  SBX_VECTOR_FALLBACK(sub_82291258)
  Matrix& m = MatrixAt(ctx.r3);
  game::vec::SetTranslation(m, VectorAt(ctx.r4));
  ctx.r3.u64 = AddressOf(&m.position);
}

// Matrix::Rotate
extern "C" GUEST_FUNC(sub_822912C0) {
  SBX_VECTOR_FALLBACK(sub_822912C0)
  game::vec::Rotate(VectorAt(ctx.r3), MatrixAt(ctx.r4), VectorAt(ctx.r5));
}

// Matrix::TransformPoint
Vector* game::MatrixTransformPoint(Guest& g, Vector* out, const Matrix* m, const Vector* v) {
  g.ctx.fpscr.disableFlushMode();
  vec::TransformPoint(*out, *m, *v);
  return out;
}
extern "C" GUEST_FUNC(sub_82291330) {
  SBX_VECTOR_FALLBACK(sub_82291330)
  game::MatrixTransformPoint(g, At<Vector>(ctx.r3.u32), At<Matrix>(ctx.r4.u32), At<Vector>(ctx.r5.u32));
}

// Vec3::Add, Sub
extern "C" GUEST_FUNC(sub_82291A68) {
  SBX_VECTOR_FALLBACK(sub_82291A68)
  game::vec::Add(VectorAt(ctx.r3), VectorAt(ctx.r4), VectorAt(ctx.r5));
}
extern "C" GUEST_FUNC(sub_82291AA8) {
  SBX_VECTOR_FALLBACK(sub_82291AA8)
  game::vec::Sub(VectorAt(ctx.r3), VectorAt(ctx.r4), VectorAt(ctx.r5));
}

// Vec4::ScaleTo
extern "C" GUEST_FUNC(sub_82291AE8) {
  SBX_VECTOR_FALLBACK(sub_82291AE8)
  game::vec::ScaleTo(VectorAt(ctx.r3), VectorAt(ctx.r4), ctx.f1.f64);
}

// Vec3::CrossW1, Cross
extern "C" GUEST_FUNC(sub_82291B48) {
  SBX_VECTOR_FALLBACK(sub_82291B48)
  game::vec::CrossW1(VectorAt(ctx.r3), VectorAt(ctx.r4), VectorAt(ctx.r5));
}
extern "C" GUEST_FUNC(sub_82291F58) {
  SBX_VECTOR_FALLBACK(sub_82291F58)
  game::vec::Cross(VectorAt(ctx.r3), VectorAt(ctx.r4), VectorAt(ctx.r5));
}

// Vec3::Dot, Vec3::DotOf
extern "C" GUEST_FUNC(sub_82291BB0) {
  SBX_VECTOR_FALLBACK(sub_82291BB0)
  ctx.f1.f64 = double(game::vec::Dot(VectorAt(ctx.r3), VectorAt(ctx.r4)));
}
extern "C" GUEST_FUNC(sub_82292048) {
  SBX_VECTOR_FALLBACK(sub_82292048)
  ctx.f1.f64 = double(game::vec::Dot(VectorAt(ctx.r3), VectorAt(ctx.r4)));
}

// Vec3::Normalize
extern "C" GUEST_FUNC(sub_82291BF0) {
  SBX_VECTOR_FALLBACK(sub_82291BF0)
  ctx.f1.f64 = double(game::vec::Normalize(VectorAt(ctx.r3), VectorAt(ctx.r4)));
}

// Vec3::Direction
extern "C" GUEST_FUNC(sub_82291C40) {
  SBX_VECTOR_FALLBACK(sub_82291C40)
  ctx.f1.f64 = double(game::vec::Direction(VectorAt(ctx.r3), VectorAt(ctx.r4), VectorAt(ctx.r5)));
}

// Vec3::Length
extern "C" GUEST_FUNC(sub_82291CB0) {
  SBX_VECTOR_FALLBACK(sub_82291CB0)
  ctx.f1.f64 = double(game::vec::Length(VectorAt(ctx.r3)));
}

// Vec3::NormalizeSelf
float game::Vec3NormalizeSelf(Guest& g, Vector* v) {
  g.ctx.fpscr.disableFlushMode();
  return vec::NormalizeSelf(*v);
}
extern "C" GUEST_FUNC(sub_82291CD8) {
  SBX_VECTOR_FALLBACK(sub_82291CD8)
  ctx.f1.f64 = double(game::Vec3NormalizeSelf(g, At<Vector>(ctx.r3.u32)));
}

// Vec3::Sum, Difference, DifferenceW1, SumW1
Vector* game::Vec3Sum(Guest& g, Vector* out, const Vector* a, const Vector* b) {
  g.ctx.fpscr.disableFlushMode();
  vec::Sum(*out, *a, *b);
  return out;
}
Vector* game::Vec3Difference(Guest& g, Vector* out, const Vector* a, const Vector* b) {
  g.ctx.fpscr.disableFlushMode();
  vec::Difference(*out, *a, *b);
  return out;
}
extern "C" GUEST_FUNC(sub_82291CE0) {
  SBX_VECTOR_FALLBACK(sub_82291CE0)
  game::Vec3Sum(g, At<Vector>(ctx.r3.u32), At<Vector>(ctx.r4.u32), At<Vector>(ctx.r5.u32));
}
extern "C" GUEST_FUNC(sub_82291D20) {
  SBX_VECTOR_FALLBACK(sub_82291D20)
  game::Vec3Difference(g, At<Vector>(ctx.r3.u32), At<Vector>(ctx.r4.u32), At<Vector>(ctx.r5.u32));
}
extern "C" GUEST_FUNC(sub_82291D90) {
  SBX_VECTOR_FALLBACK(sub_82291D90)
  game::vec::DifferenceW1(VectorAt(ctx.r3), VectorAt(ctx.r4), VectorAt(ctx.r5));
}
extern "C" GUEST_FUNC(sub_82291E08) {
  SBX_VECTOR_FALLBACK(sub_82291E08)
  game::vec::SumW1(VectorAt(ctx.r3), VectorAt(ctx.r4), VectorAt(ctx.r5));
}

// Vec3::SubFrom, AddTo
extern "C" GUEST_FUNC(sub_82291D60) {
  SBX_VECTOR_FALLBACK(sub_82291D60)
  game::vec::SubFrom(VectorAt(ctx.r3), VectorAt(ctx.r4));
}
void game::Vec3AddTo(Guest& g, Vector* v, const Vector* offset) {
  g.ctx.fpscr.disableFlushMode();
  vec::AddTo(*v, *offset);
}
extern "C" GUEST_FUNC(sub_82291DF8) {
  SBX_VECTOR_FALLBACK(sub_82291DF8)
  game::Vec3AddTo(g, At<Vector>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}

// Vec4::ScaleBy, DivideBy: DivideBy returns the scale it used in f1.
extern "C" GUEST_FUNC(sub_82291D70) {
  SBX_VECTOR_FALLBACK(sub_82291D70)
  game::vec::ScaleBy(VectorAt(ctx.r3), ctx.f1.f64);
}
extern "C" GUEST_FUNC(sub_82291D78) {
  SBX_VECTOR_FALLBACK(sub_82291D78)
  ctx.f1.f64 = double(game::vec::DivideBy(VectorAt(ctx.r3), ctx.f1.f64));
}

// Vec4::Scaled (sub_82291EB0 takes the vector in r5), ScaledW1
extern "C" GUEST_FUNC(sub_82291E70) {
  SBX_VECTOR_FALLBACK(sub_82291E70)
  game::vec::Scaled(VectorAt(ctx.r3), VectorAt(ctx.r4), ctx.f1.f64);
}
extern "C" GUEST_FUNC(sub_82291EB0) {
  SBX_VECTOR_FALLBACK(sub_82291EB0)
  game::vec::Scaled(VectorAt(ctx.r3), VectorAt(ctx.r5), ctx.f1.f64);
}
extern "C" GUEST_FUNC(sub_82291EF0) {
  SBX_VECTOR_FALLBACK(sub_82291EF0)
  game::vec::ScaledW1(VectorAt(ctx.r3), VectorAt(ctx.r4), ctx.f1.f64);
}

// Vec3::Lerp: r3 out, r5 a, r6 b, f1 t.
extern "C" GUEST_FUNC(sub_82291FA8) {
  SBX_VECTOR_FALLBACK(sub_82291FA8)
  game::vec::Lerp(VectorAt(ctx.r3), VectorAt(ctx.r5), VectorAt(ctx.r6), ctx.f1.f64);
}

// SinCos: f1 the angle, r3 and r4 where the sine and cosine go.
extern "C" GUEST_FUNC(sub_820A0CA8) {
  SBX_MATRIX_FALLBACK(sub_820A0CA8)
  ctx.fpscr.disableFlushMode();
  float sine, cosine;
  game::SinCos(ctx.f1.f64, &sine, &cosine);
  *At<guest::f32_be>(ctx.r4.u32) = cosine;
  *At<guest::f32_be>(ctx.r3.u32) = sine;
}

// Matrix::RotationX, RotationY and RotationZ: r3 the matrix, f1 the angle.
void game::MatrixRotationX(Guest& g, Matrix* m, double angle) {
  g.ctx.fpscr.disableFlushMode();
  MatrixRotationX(m, angle);
}

extern "C" GUEST_FUNC(sub_820A6818) {
  SBX_MATRIX_FALLBACK(sub_820A6818)
  game::MatrixRotationX(g, At<Matrix>(ctx.r3.u32), ctx.f1.f64);
}

void game::MatrixRotationY(Guest& g, Matrix* m, double angle) {
  g.ctx.fpscr.disableFlushMode();
  MatrixRotationY(m, angle);
}

extern "C" GUEST_FUNC(sub_820A68E8) {
  SBX_MATRIX_FALLBACK(sub_820A68E8)
  game::MatrixRotationY(g, At<Matrix>(ctx.r3.u32), ctx.f1.f64);
}

void game::MatrixRotationZ(Guest& g, Matrix* m, double angle) {
  g.ctx.fpscr.disableFlushMode();
  MatrixRotationZ(m, angle);
}

extern "C" GUEST_FUNC(sub_820A3088) {
  SBX_MATRIX_FALLBACK(sub_820A3088)
  game::MatrixRotationZ(g, At<Matrix>(ctx.r3.u32), ctx.f1.f64);
}

// Quaternion::Rotate: r3 out, r4 the quaternion, r5 the vector.
extern "C" GUEST_FUNC(sub_82291718) {
  SBX_MATRIX_FALLBACK(sub_82291718)
  ctx.fpscr.disableFlushMode();
  Vector rotated;
  game::vec::QuaternionRotate(rotated, *At<Vector>(ctx.r4.u32), *At<Vector>(ctx.r5.u32));
  *At<Vector>(ctx.r3.u32) = rotated;
}

// Pose::TransformPoint: r3 out, r4 the pose, r5 the point. Returns r3.
extern "C" GUEST_FUNC(sub_822919A8) {
  SBX_MATRIX_FALLBACK(sub_822919A8)
  ctx.fpscr.disableFlushMode();
  const uint32_t out = ctx.r3.u32;
  Vector point;
  game::PoseTransformPoint(point, *At<game::ScaledPose>(ctx.r4.u32), *At<Vector>(ctx.r5.u32));
  *At<Vector>(out) = point;
  ctx.r3.u64 = out;
}

// --- Copy, multiply, transform ---

namespace game {
namespace {

// The vector unit's view of a row: lanes as the generated code holds them.
Lanes RowLanes(const Vector& v) { return simde_mm_set_ps(v.x, v.y, v.z, v.w); }

}  // namespace

// Copied twice as floats (a signaling NaN comes out quiet), then a plain copy
// by double words; the read-only loops after it change nothing.
void MatrixCopy(Guest& g, Matrix* to, const Matrix* from) {
  g.ctx.fpscr.disableFlushMode();
  auto* to_words = reinterpret_cast<guest::u32_be*>(to);
  auto* from_words = reinterpret_cast<const guest::u32_be*>(from);
  for (int pass = 0; pass < 2; pass++) {
    for (int i = 0; i < 16; i++) {
      to_words[i] = base::QuietNaNWord(from_words[i]);
    }
  }
  auto* to_pairs = reinterpret_cast<guest::be<uint64_t>*>(to);
  auto* from_pairs = reinterpret_cast<const guest::be<uint64_t>*>(from);
  for (int i = 0; i < 8; i++) {
    to_pairs[i] = from_pairs[i];
  }
}

void MatrixFromValues(Matrix* m, const guest::f32_be* const values[16]) {
  Vector* rows[4] = {&m->right, &m->up, &m->forward, &m->position};
  for (Vector* row : rows) {
    row->w = kOne;
  }
  guest::f32_be* out = &m->right.x;
  for (int i = 0; i < 16; i++) {
    out[i] = *values[i];
  }
}

void MatrixMultiply(Guest& g, Matrix* product, const Matrix* a, const Matrix* b) {
  Matrix* out = At<Matrix>(AddressOf(product) & ~0xFu);  // Where the vector stores put it.
  const Matrix right = *b;
  const Matrix left = *a;
  g.ctx.fpscr.enableFlushMode();
  const Vector* b_rows[4] = {&right.right, &right.up, &right.forward, &right.position};
  Lanes columns[4];
  for (int c = 0; c < 4; c++) {
    columns[c] = simde_mm_set_ps(Lane(RowLanes(*b_rows[0]), c), Lane(RowLanes(*b_rows[1]), c),
                                 Lane(RowLanes(*b_rows[2]), c), Lane(RowLanes(*b_rows[3]), c));
  }
  const Vector* a_rows[4] = {&left.right, &left.up, &left.forward, &left.position};
  Vector* out_rows[4] = {&out->right, &out->up, &out->forward, &out->position};
  Vector results[4];
  for (int r = 0; r < 4; r++) {
    const Lanes row = RowLanes(*a_rows[r]);
    results[r] = {First(Dot4(row, columns[0])), First(Dot4(row, columns[1])),
                  First(Dot4(row, columns[2])), First(Dot4(row, columns[3]))};
  }
  for (int r = 0; r < 4; r++) {
    *out_rows[r] = results[r];
  }
}

void VectorTransform(Guest& g, Vector* result, const Matrix* m, const Vector* vector) {
  // The vector loads and stores take them 16-byte aligned.
  Vector* out = At<Vector>(AddressOf(result) & ~0xFu);
  const Vector* v = At<Vector>(AddressOf(vector) & ~0xFu);
  const Matrix matrix = *m;
  const Lanes row = RowLanes(*v);
  g.ctx.fpscr.enableFlushMode();
  const Vector* rows[4] = {&matrix.right, &matrix.up, &matrix.forward, &matrix.position};
  float sums[4];
  for (int c = 0; c < 4; c++) {
    const Lanes column = simde_mm_set_ps(Lane(RowLanes(*rows[0]), c), Lane(RowLanes(*rows[1]), c),
                                         Lane(RowLanes(*rows[2]), c), Lane(RowLanes(*rows[3]), c));
    sums[c] = First(Dot4(row, column));
  }
  *out = {sums[0], sums[1], sums[2], sums[3]};
}

// Matrix::Inverse (sub_820A9AD8, its core sub_820A98A0): the cofactors of the
// transposed rows over the determinant, on the vector unit. The 1 /
// determinant estimate gets two Newton steps (the first's result if the
// second's input is NaN). The original hands the last row to its core in a
// stack copy (memcpy) and the result back through a stack buffer.
void MatrixInverse(Guest& g, Matrix* inverse, const Matrix* m) {
  using namespace v4;
  StackFrame frame(g.ctx, 208);
  renderer::Memcpy(g, frame.Local(80), AddressOf(&m->position), 16);  // memcpy
  vu::VectorFloats(g);
  const Vec4 r0 = Load(m->right), r1 = Load(m->up), r2 = Load(m->forward), r3 = Load(m->position);
  // The transposed rows (the columns).
  const Vec4 t0{r0.x, r1.x, r2.x, r3.x};
  const Vec4 t1{r0.y, r1.y, r2.y, r3.y};
  const Vec4 t2{r0.z, r1.z, r2.z, r3.z};
  const Vec4 t3{r0.w, r1.w, r2.w, r3.w};

  // The 2x2 minors of the columns' pairs.
  const Vec4 d0 = NegMulSub(Swizzle(t0, 2, 3, 2, 3), Swizzle(t1, 0, 0, 1, 1),
                            Mul(Swizzle(t0, 0, 0, 1, 1), Swizzle(t1, 2, 3, 2, 3)));
  const Vec4 d1 = NegMulSub(Swizzle(t2, 2, 3, 2, 3), Swizzle(t3, 0, 0, 1, 1),
                            Mul(Swizzle(t2, 0, 0, 1, 1), Swizzle(t3, 2, 3, 2, 3)));
  const Vec4 d2 = NegMulSub(Vec4{t2.y, t2.w, t0.y, t0.w}, Vec4{t3.x, t3.z, t1.x, t1.z},
                            Mul(Vec4{t2.x, t2.z, t0.x, t0.z}, Vec4{t3.y, t3.w, t1.y, t1.w}));

  // The cofactors, three products a row.
  Vec4 c0 = Mul(Swizzle(t1, 1, 2, 0, 1), Vec4{d2.y, d1.y, d1.w, d1.x});
  Vec4 c1 = Mul(Swizzle(t0, 2, 0, 1, 0), Vec4{d1.w, d2.y, d1.y, d1.z});
  Vec4 c3 = Mul(Swizzle(t2, 2, 0, 1, 0), Vec4{d0.w, d2.w, d0.y, d0.z});
  Vec4 c2 = Mul(Swizzle(t3, 1, 2, 0, 1), Vec4{d2.w, d0.y, d0.w, d0.x});
  c0 = NegMulSub(Swizzle(t1, 2, 3, 1, 2), Vec4{d1.w, d1.x, d1.y, d2.x}, c0);
  c1 = NegMulSub(Swizzle(t0, 3, 2, 3, 1), Vec4{d1.z, d1.y, d2.x, d1.x}, c1);
  c3 = NegMulSub(Swizzle(t2, 3, 2, 3, 1), Vec4{d0.z, d0.y, d2.z, d0.x}, c3);
  c2 = NegMulSub(Swizzle(t3, 2, 3, 1, 2), Vec4{d0.w, d0.x, d0.y, d2.z}, c2);
  c0 = MulAdd(Vec4{t1.w, Negate(t1.x), t1.w, Negate(t1.x)}, Vec4{d1.z, d2.y, d2.x, d1.z}, c0);
  c1 = MulAdd(Vec4{Negate(t0.y), t0.w, Negate(t0.x), t0.z}, Vec4{d2.y, d1.x, d1.w, d2.x}, c1);
  c3 = MulAdd(Vec4{Negate(t2.y), t2.w, Negate(t2.x), t2.z}, Vec4{d2.w, d0.x, d0.w, d2.z}, c3);
  c2 = MulAdd(Vec4{t3.w, Negate(t3.x), t3.w, Negate(t3.x)}, Vec4{d0.z, d2.w, d2.z, d0.z}, c2);

  const float determinant = Dot4(c0, t0);
  const float estimate = Reciprocal(determinant);
  const float first = MulAdd(estimate, NegMulSub(determinant, estimate, 1.0f), estimate);
  const float second = MulAdd(first, NegMulSub(determinant, first, 1.0f), first);
  const float scale = first == first ? second : estimate;

  // The vector stores take the result 16-byte aligned.
  Matrix* out = At<Matrix>(AddressOf(inverse) & ~0xFu);
  const Vec4 s = v4::Splat(scale);
  Store(out->right, Mul(c0, s));
  Store(out->up, Mul(c1, s));
  Store(out->forward, Mul(c2, s));
  Store(out->position, Mul(c3, s));
}

// Matrix::TransposeRotation (sub_820D18F8): the identity (memcpy from a stack
// copy), then the rotation rows' transpose; the position row stays 0, 0, 0, 1.
void MatrixTransposeRotation(Guest& g, Matrix* out, const Matrix* m) {
  StackFrame frame(g.ctx, 176);
  Matrix* identity = At<Matrix>(frame.Local(80));
  identity->right = Vector{1.0f, 0.0f, 0.0f, 0.0f};
  identity->up = Vector{0.0f, 1.0f, 0.0f, 0.0f};
  identity->forward = Vector{0.0f, 0.0f, 1.0f, 0.0f};
  identity->position = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  renderer::Memcpy(g, AddressOf(out), AddressOf(identity), 64);  // memcpy
  vu::ScalarFloats(g);
  out->right.x = m->right.x;
  out->right.y = m->up.x;
  out->right.z = m->forward.x;
  out->up.x = m->right.y;
  out->up.y = m->up.y;
  out->up.z = m->forward.y;
  out->forward.x = m->right.z;
  out->forward.y = m->up.z;
  out->forward.z = m->forward.z;
}

// Matrix::LookTo (sub_820D19B8): the view matrix of a camera at `eye`
// looking along `direction`: the basis (side = up x direction normalized,
// direction normalized, their cross product as up) moved to the eye, inverted.
// The direction and up vectors are read 16-byte aligned.
void MatrixLookTo(Guest& g, Matrix* view, const Vector* eye, const Vector* direction,
                  const Vector* up) {
  using namespace v4;
  StackFrame frame(g.ctx, 224);
  Matrix* basis = At<Matrix>(frame.Local(144));
  const Vec4 forward_in = Load(*At<Vector>(AddressOf(direction) & ~0xFu));
  const Vec4 up_in = Load(*At<Vector>(AddressOf(up) & ~0xFu));
  vu::VectorFloats(g);
  const Vec4 side = Normalize(Cross(up_in, forward_in));
  const Vec4 forward = Normalize(forward_in);
  Store(basis->right, side);
  Store(basis->up, Cross(forward, side));
  Store(basis->forward, forward);
  basis->position = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  MatrixMultiplyTranslation(g, basis, basis, eye);
  MatrixInverse(g, view, basis);
}

}  // namespace game

// Matrix::FromValues: r3 the matrix, r4 to r10 the first seven values
// addresses, the other nine in the caller's argument words (+84, +92, ...).
extern "C" GUEST_FUNC(sub_82090000) {
  SBX_MATRIX_FALLBACK(sub_82090000)
  const PPCRegister* registers[] = {&ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
  const guest::f32_be* values[16];
  for (int i = 0; i < 7; i++) {
    values[i] = At<guest::f32_be>(registers[i]->u32);
  }
  for (int i = 0; i < 9; i++) {
    values[7 + i] = At<guest::f32_be>(*At<guest::u32_be>(ctx.r1.u32 + 84 + 8 * i));
  }
  game::MatrixFromValues(At<Matrix>(ctx.r3.u32), values);
}

// Matrix::Copy: r3 the copy, r4 the matrix.
extern "C" GUEST_FUNC(sub_820A0E18) {
  SBX_MATRIX_FALLBACK(sub_820A0E18)
  game::MatrixCopy(g, At<Matrix>(ctx.r3.u32), At<Matrix>(ctx.r4.u32));
}

// Matrix::Multiply: r3 the product, r4 and r5 the factors.
extern "C" GUEST_FUNC(sub_8209BE70) {
  SBX_MATRIX_FALLBACK(sub_8209BE70)
  game::MatrixMultiply(g, At<Matrix>(ctx.r3.u32), At<Matrix>(ctx.r4.u32), At<Matrix>(ctx.r5.u32));
}

// Vec4::Transform: r3 the result, r4 the matrix, r5 the vector.
extern "C" GUEST_FUNC(sub_820AB518) {
  SBX_MATRIX_FALLBACK(sub_820AB518)
  game::VectorTransform(g, At<Vector>(ctx.r3.u32), At<Matrix>(ctx.r4.u32), At<Vector>(ctx.r5.u32));
}

// Matrix::ProjectPoint: r3 out, r4 the matrix, r5 the point.
extern "C" GUEST_FUNC(sub_82291040) {
  SBX_VECTOR_FALLBACK(sub_82291040)
  game::MatrixProjectPoint(&VectorAt(ctx.r3), &MatrixAt(ctx.r4), &VectorAt(ctx.r5));
}

// Matrix::FromQuaternion: r3 the matrix, r4 the quaternion.
void game::MatrixFromQuaternion(Guest& g, Matrix* m, const Vector* q) {
  g.ctx.fpscr.disableFlushMode();
  MatrixFromQuaternion(m, q);
}
extern "C" GUEST_FUNC(sub_82291130) {
  SBX_VECTOR_FALLBACK(sub_82291130)
  game::MatrixFromQuaternion(g, At<Matrix>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}

// Matrix::InverseRotate: r3 out, r4 the matrix, r5 the direction. Returns r3.
extern "C" GUEST_FUNC(sub_822913D8) {
  SBX_VECTOR_FALLBACK(sub_822913D8)
  ctx.r3.u64 = AddressOf(game::MatrixInverseRotate(g, At<Vector>(ctx.r3.u32), At<Matrix>(ctx.r4.u32),
                                                   At<Vector>(ctx.r5.u32)));  // Callers read it.
}

// Quaternion::FromMatrix: r3 out, r4 the matrix.
void game::QuaternionFromMatrix(Guest& g, Vector* out, const Matrix* m) {
  g.ctx.fpscr.disableFlushMode();
  QuaternionFromMatrix(out, m);
}
extern "C" GUEST_FUNC(sub_82291518) {
  SBX_VECTOR_FALLBACK(sub_82291518)
  game::QuaternionFromMatrix(g, At<Vector>(ctx.r3.u32), At<Matrix>(ctx.r4.u32));
}

// Quaternion::LengthSquared: r3 the quaternion.
extern "C" GUEST_FUNC(sub_822916F0) {
  SBX_VECTOR_FALLBACK(sub_822916F0)
  ctx.f1.f64 = double(game::QuaternionLengthSquared(&VectorAt(ctx.r3)));
}

// Quaternion::Multiply: r3 out, r4 and r5 the quaternions.
Vector* game::QuaternionMultiply(Guest& g, Vector* out, const Vector* a, const Vector* b) {
  g.ctx.fpscr.disableFlushMode();
  QuaternionMultiply(out, a, b);
  return out;
}
extern "C" GUEST_FUNC(sub_822917B8) {
  SBX_VECTOR_FALLBACK(sub_822917B8)
  game::QuaternionMultiply(g, At<Vector>(ctx.r3.u32), At<Vector>(ctx.r4.u32), At<Vector>(ctx.r5.u32));
}

// Quaternion::XAxis: r3 out, r4 the quaternion.
void game::QuaternionXAxis(Guest& g, Vector* out, const Vector* q) {
  g.ctx.fpscr.disableFlushMode();
  QuaternionXAxis(out, q);
}
extern "C" GUEST_FUNC(sub_82291830) {
  SBX_VECTOR_FALLBACK(sub_82291830)
  game::QuaternionXAxis(g, At<Vector>(ctx.r3.u32), At<Vector>(ctx.r4.u32));
}

// Quaternion::FromAxisAngle: r3 out, r4 the axis, f1 the angle.
extern "C" GUEST_FUNC(sub_822918A8) {
  SBX_VECTOR_FALLBACK(sub_822918A8)
  game::QuaternionFromAxisAngle(g, &VectorAt(ctx.r3), &VectorAt(ctx.r4), ctx.f1.f64);
}

// Quaternion::NormalizeSelf: r3 the quaternion.
void game::QuaternionNormalizeSelf(Guest& g, Vector* q) {
  g.ctx.fpscr.disableFlushMode();
  QuaternionNormalizeSelf(q);
}
extern "C" GUEST_FUNC(sub_82291950) {
  SBX_VECTOR_FALLBACK(sub_82291950)
  game::QuaternionNormalizeSelf(g, At<Vector>(ctx.r3.u32));
}

// Pose::RotatePoint: r3 out, r4 the pose, r5 the point. Returns r3.
Vector* game::PoseRotatePoint(Guest& g, Vector* out, const ScaledPose* pose, const Vector* point) {
  g.ctx.fpscr.disableFlushMode();
  PoseRotatePoint(out, pose, point);
  return out;
}
extern "C" GUEST_FUNC(sub_82291A10) {
  SBX_VECTOR_FALLBACK(sub_82291A10)
  ctx.r3.u64 = AddressOf(game::PoseRotatePoint(g, At<Vector>(ctx.r3.u32),
                                               At<game::ScaledPose>(ctx.r4.u32), At<Vector>(ctx.r5.u32)));
}

// Lerp: f1 t, f2 a, f3 b.
float game::LerpScalar(Guest& g, double t, double a, double b) {
  g.ctx.fpscr.disableFlushMode();
  return LerpScalar(t, a, b);
}
extern "C" GUEST_FUNC(sub_82292038) {
  SBX_VECTOR_FALLBACK(sub_82292038)
  ctx.f1.f64 = double(game::LerpScalar(g, ctx.f1.f64, ctx.f2.f64, ctx.f3.f64));
}

// Matrix::Inverse: r3 the result, r4 the matrix.
extern "C" GUEST_FUNC(sub_820A9AD8) {
  SBX_MATRIX_FALLBACK(sub_820A9AD8)
  const uint32_t out = ctx.r3.u32;
  game::MatrixInverse(g, At<Matrix>(out), At<Matrix>(ctx.r4.u32));
  ctx.r3.u64 = out;  // Callers may read it (the original returns it).
}

// Matrix::TransposeRotation: r3 the result, r4 the matrix.
extern "C" GUEST_FUNC(sub_820D18F8) {
  SBX_MATRIX_FALLBACK(sub_820D18F8)
  game::MatrixTransposeRotation(g, At<Matrix>(ctx.r3.u32), At<Matrix>(ctx.r4.u32));
}

// Matrix::LookTo: r3 the view matrix, r4 the eye, r5 the direction, r6 up.
extern "C" GUEST_FUNC(sub_820D19B8) {
  SBX_MATRIX_FALLBACK(sub_820D19B8)
  const uint32_t out = ctx.r3.u32;
  game::MatrixLookTo(g, At<Matrix>(out), At<Vector>(ctx.r4.u32), At<Vector>(ctx.r5.u32),
                     At<Vector>(ctx.r6.u32));
  ctx.r3.u64 = out;  // As Matrix::Inverse leaves it.
}
