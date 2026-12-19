// Tick replay's keeper and its check mode (renderer/kept_frame.h).

#include "renderer/kept_frame.h"

#include "base/log.h"
#include "base/settings.h"
#include "renderer/debug_camera.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>
#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>

SBX_SETTING_BOOL(log_tick_replay, false, "Logging", "Renderer",
                 "Every 5 s, tick replay's frames kept and, in check mode, how the frames "
                 "between ticks compare. Needs tick replay (experimental) on or check. For "
                 "testing; costs frame rate.");
SBX_SETTING_BOOL(log_subtick, false, "Logging", "Renderer",
                 "Every 5 s, how smoothly the frames between ticks drawn by render-only passes "
                 "move (tick replay off): every fourth tick, the first frame between's constants "
                 "against the tick frames on both sides. For testing; costs frame rate.");
SBX_SETTING_DECLARE(bool, subtick);
SBX_SETTING_BOOL(tick_replay_self_test, true, "Logging", "Renderer",
                 "Every 5 s, tick replay's frames between worked out at the tick's own point "
                 "and compared with the tick frame: any difference is a bug. Tests 32 draws a "
                 "tick (its time is on the timing line). Needs tick replay (experimental) on.");

namespace renderer {

// --- Math ---

namespace tick_math {

Mat4 Load(const float* values) {
  Mat4 out;
  std::memcpy(out.m, values, sizeof(out.m));
  return out;
}

Mat4 Multiply(const Mat4& a, const Mat4& b) {
  Mat4 out;
  for (int r = 0; r < 4; r++) {
    for (int c = 0; c < 4; c++) {
      float sum = 0.0f;
      for (int k = 0; k < 4; k++) {
        sum += a.m[r * 4 + k] * b.m[k * 4 + c];
      }
      out.m[r * 4 + c] = sum;
    }
  }
  return out;
}

Mat4 Transpose(const Mat4& a) {
  Mat4 out;
  for (int r = 0; r < 4; r++) {
    for (int c = 0; c < 4; c++) {
      out.m[c * 4 + r] = a.m[r * 4 + c];
    }
  }
  return out;
}

bool Invert(const Mat4& a, Mat4& out) {
  Mat4d d;
  if (!Invert(a, d)) {
    return false;
  }
  for (int i = 0; i < 16; i++) {
    out.m[i] = float(d.m[i]);
  }
  return true;
}

bool Invert(const Mat4& a, Mat4d& out) {
  const float* m = a.m;
  double inv[16];
  inv[0] = double(m[5]) * m[10] * m[15] - double(m[5]) * m[11] * m[14] - double(m[9]) * m[6] * m[15] +
           double(m[9]) * m[7] * m[14] + double(m[13]) * m[6] * m[11] - double(m[13]) * m[7] * m[10];
  inv[4] = -double(m[4]) * m[10] * m[15] + double(m[4]) * m[11] * m[14] + double(m[8]) * m[6] * m[15] -
           double(m[8]) * m[7] * m[14] - double(m[12]) * m[6] * m[11] + double(m[12]) * m[7] * m[10];
  inv[8] = double(m[4]) * m[9] * m[15] - double(m[4]) * m[11] * m[13] - double(m[8]) * m[5] * m[15] +
           double(m[8]) * m[7] * m[13] + double(m[12]) * m[5] * m[11] - double(m[12]) * m[7] * m[9];
  inv[12] = -double(m[4]) * m[9] * m[14] + double(m[4]) * m[10] * m[13] + double(m[8]) * m[5] * m[14] -
            double(m[8]) * m[6] * m[13] - double(m[12]) * m[5] * m[10] + double(m[12]) * m[6] * m[9];
  inv[1] = -double(m[1]) * m[10] * m[15] + double(m[1]) * m[11] * m[14] + double(m[9]) * m[2] * m[15] -
           double(m[9]) * m[3] * m[14] - double(m[13]) * m[2] * m[11] + double(m[13]) * m[3] * m[10];
  inv[5] = double(m[0]) * m[10] * m[15] - double(m[0]) * m[11] * m[14] - double(m[8]) * m[2] * m[15] +
           double(m[8]) * m[3] * m[14] + double(m[12]) * m[2] * m[11] - double(m[12]) * m[3] * m[10];
  inv[9] = -double(m[0]) * m[9] * m[15] + double(m[0]) * m[11] * m[13] + double(m[8]) * m[1] * m[15] -
           double(m[8]) * m[3] * m[13] - double(m[12]) * m[1] * m[11] + double(m[12]) * m[3] * m[9];
  inv[13] = double(m[0]) * m[9] * m[14] - double(m[0]) * m[10] * m[13] - double(m[8]) * m[1] * m[14] +
            double(m[8]) * m[2] * m[13] + double(m[12]) * m[1] * m[10] - double(m[12]) * m[2] * m[9];
  inv[2] = double(m[1]) * m[6] * m[15] - double(m[1]) * m[7] * m[14] - double(m[5]) * m[2] * m[15] +
           double(m[5]) * m[3] * m[14] + double(m[13]) * m[2] * m[7] - double(m[13]) * m[3] * m[6];
  inv[6] = -double(m[0]) * m[6] * m[15] + double(m[0]) * m[7] * m[14] + double(m[4]) * m[2] * m[15] -
           double(m[4]) * m[3] * m[14] - double(m[12]) * m[2] * m[7] + double(m[12]) * m[3] * m[6];
  inv[10] = double(m[0]) * m[5] * m[15] - double(m[0]) * m[7] * m[13] - double(m[4]) * m[1] * m[15] +
            double(m[4]) * m[3] * m[13] + double(m[12]) * m[1] * m[7] - double(m[12]) * m[3] * m[5];
  inv[14] = -double(m[0]) * m[5] * m[14] + double(m[0]) * m[6] * m[13] + double(m[4]) * m[1] * m[14] -
            double(m[4]) * m[2] * m[13] - double(m[12]) * m[1] * m[6] + double(m[12]) * m[2] * m[5];
  inv[3] = -double(m[1]) * m[6] * m[11] + double(m[1]) * m[7] * m[10] + double(m[5]) * m[2] * m[11] -
           double(m[5]) * m[3] * m[10] - double(m[9]) * m[2] * m[7] + double(m[9]) * m[3] * m[6];
  inv[7] = double(m[0]) * m[6] * m[11] - double(m[0]) * m[7] * m[10] - double(m[4]) * m[2] * m[11] +
           double(m[4]) * m[3] * m[10] + double(m[8]) * m[2] * m[7] - double(m[8]) * m[3] * m[6];
  inv[11] = -double(m[0]) * m[5] * m[11] + double(m[0]) * m[7] * m[9] + double(m[4]) * m[1] * m[11] -
            double(m[4]) * m[3] * m[9] - double(m[8]) * m[1] * m[7] + double(m[8]) * m[3] * m[5];
  inv[15] = double(m[0]) * m[5] * m[10] - double(m[0]) * m[6] * m[9] - double(m[4]) * m[1] * m[10] +
            double(m[4]) * m[2] * m[9] + double(m[8]) * m[1] * m[6] - double(m[8]) * m[2] * m[5];
  const double det = double(m[0]) * inv[0] + double(m[1]) * inv[4] + double(m[2]) * inv[8] +
                     double(m[3]) * inv[12];
  if (!std::isfinite(det) || std::abs(det) < 1e-30) {
    return false;
  }
  for (int i = 0; i < 16; i++) {
    out.m[i] = inv[i] / det;
  }
  return true;
}

Mat4d ToDouble(const Mat4& a) {
  Mat4d out;
  for (int i = 0; i < 16; i++) {
    out.m[i] = a.m[i];
  }
  return out;
}

Mat4d Multiply(const Mat4d& a, const Mat4d& b) {
  Mat4d out;
  for (int r = 0; r < 4; r++) {
    for (int c = 0; c < 4; c++) {
      double sum = 0.0;
      for (int k = 0; k < 4; k++) {
        sum += a.m[r * 4 + k] * b.m[k * 4 + c];
      }
      out.m[r * 4 + c] = sum;
    }
  }
  return out;
}

Mat4d Add(const Mat4d& a, const Mat4d& b) {
  Mat4d out;
  for (int i = 0; i < 16; i++) {
    out.m[i] = a.m[i] + b.m[i];
  }
  return out;
}

Mat4d Subtract(const Mat4d& a, const Mat4d& b) {
  Mat4d out;
  for (int i = 0; i < 16; i++) {
    out.m[i] = a.m[i] - b.m[i];
  }
  return out;
}

bool IsZero(const Mat4d& a) {
  for (double v : a.m) {
    if (v != 0.0) {
      return false;
    }
  }
  return true;
}

Mat4 ApplyDelta(const Mat4& c, const Mat4d& delta) {
  if (IsZero(delta)) {
    return c;
  }
  Mat4 out;
  for (int r = 0; r < 4; r++) {
    for (int col = 0; col < 4; col++) {
      double sum = c.m[r * 4 + col];
      for (int k = 0; k < 4; k++) {
        sum += double(c.m[r * 4 + k]) * delta.m[k * 4 + col];
      }
      out.m[r * 4 + col] = float(sum);
    }
  }
  return out;
}

Mat4 IdentityPlus(const Mat4d& delta) {
  Mat4 out;
  for (int i = 0; i < 16; i++) {
    out.m[i] = float((i % 5 == 0 ? 1.0 : 0.0) + delta.m[i]);
  }
  return out;
}

namespace {

struct Quat {
  float x, y, z, w;
};

// From a rotation's rows (orthonormal, determinant 1).
Quat FromRows(const float r[9]) {
  // Row-vector rotation: the column-vector matrix is its transpose.
  const float m00 = r[0], m01 = r[3], m02 = r[6];
  const float m10 = r[1], m11 = r[4], m12 = r[7];
  const float m20 = r[2], m21 = r[5], m22 = r[8];
  Quat q;
  const float trace = m00 + m11 + m22;
  if (trace > 0.0f) {
    const float s = std::sqrt(trace + 1.0f) * 2.0f;
    q = {(m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, 0.25f * s};
  } else if (m00 > m11 && m00 > m22) {
    const float s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
    q = {0.25f * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s};
  } else if (m11 > m22) {
    const float s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
    q = {(m01 + m10) / s, 0.25f * s, (m12 + m21) / s, (m02 - m20) / s};
  } else {
    const float s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
    q = {(m02 + m20) / s, (m12 + m21) / s, 0.25f * s, (m10 - m01) / s};
  }
  return q;
}

void ToRows(const Quat& q, float r[9]) {
  const float x = q.x, y = q.y, z = q.z, w = q.w;
  // Column-vector matrix, written transposed (row-vector rows).
  const float m00 = 1 - 2 * (y * y + z * z), m01 = 2 * (x * y - z * w), m02 = 2 * (x * z + y * w);
  const float m10 = 2 * (x * y + z * w), m11 = 1 - 2 * (x * x + z * z), m12 = 2 * (y * z - x * w);
  const float m20 = 2 * (x * z - y * w), m21 = 2 * (y * z + x * w), m22 = 1 - 2 * (x * x + y * y);
  r[0] = m00, r[1] = m10, r[2] = m20;
  r[3] = m01, r[4] = m11, r[5] = m21;
  r[6] = m02, r[7] = m12, r[8] = m22;
}

Quat Slerp(Quat a, Quat b, float t) {
  float dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
  if (dot < 0.0f) {
    b = {-b.x, -b.y, -b.z, -b.w};
    dot = -dot;
  }
  float wa, wb;
  if (dot > 0.9995f) {
    wa = 1.0f - t;
    wb = t;
  } else {
    const float angle = std::acos(std::clamp(dot, -1.0f, 1.0f));
    const float sine = std::sin(angle);
    wa = std::sin((1.0f - t) * angle) / sine;
    wb = std::sin(t * angle) / sine;
  }
  Quat q{a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb, a.w * wa + b.w * wb};
  const float length = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
  if (length > 0.0f) {
    q = {q.x / length, q.y / length, q.z / length, q.w / length};
  }
  return q;
}

// A camera's placement (the view's inverse): rotation rows, their lengths and
// handedness kept aside, and the position row.
struct Placement {
  Quat rotation{0, 0, 0, 1};
  float scale[3] = {1, 1, 1};
  float flip = 1.0f;  // -1: a mirrored view (z negated before the rotation)
  float position[3] = {};
};

bool Decompose(const Mat4& view, Placement& out) {
  Mat4 world;
  if (!Invert(view, world)) {
    return false;
  }
  float rows[9];
  for (int r = 0; r < 3; r++) {
    float length = std::sqrt(world.m[r * 4] * world.m[r * 4] + world.m[r * 4 + 1] * world.m[r * 4 + 1] +
                             world.m[r * 4 + 2] * world.m[r * 4 + 2]);
    if (length <= 0.0f) {
      return false;
    }
    out.scale[r] = length;
    for (int c = 0; c < 3; c++) {
      rows[r * 3 + c] = world.m[r * 4 + c] / length;
    }
  }
  const float det = rows[0] * (rows[4] * rows[8] - rows[5] * rows[7]) -
                    rows[1] * (rows[3] * rows[8] - rows[5] * rows[6]) +
                    rows[2] * (rows[3] * rows[7] - rows[4] * rows[6]);
  out.flip = det < 0.0f ? -1.0f : 1.0f;
  if (out.flip < 0.0f) {
    rows[6] = -rows[6], rows[7] = -rows[7], rows[8] = -rows[8];
  }
  out.rotation = FromRows(rows);
  for (int c = 0; c < 3; c++) {
    out.position[c] = world.m[12 + c];
  }
  return true;
}

Mat4 Compose(const Placement& p) {
  float rows[9];
  ToRows(p.rotation, rows);
  if (p.flip < 0.0f) {
    rows[6] = -rows[6], rows[7] = -rows[7], rows[8] = -rows[8];
  }
  Mat4 world;
  for (int r = 0; r < 3; r++) {
    for (int c = 0; c < 3; c++) {
      world.m[r * 4 + c] = rows[r * 3 + c] * p.scale[r];
    }
    world.m[r * 4 + 3] = 0.0f;
  }
  for (int c = 0; c < 3; c++) {
    world.m[12 + c] = p.position[c];
  }
  world.m[15] = 1.0f;
  Mat4 view;
  if (!Invert(world, view)) {
    return world;
  }
  return view;
}

}  // namespace

void BlendCamera(const subtick::TickCamera& camera, float amount, Mat4& view, Mat4& projection,
                 Mat4& view_projection) {
  const Mat4 view0 = Load(camera.view[0]), view1 = Load(camera.view[1]);
  Placement a, b;
  if (Decompose(view0, a) && Decompose(view1, b) && a.flip == b.flip) {
    Placement p = a;
    p.rotation = Slerp(a.rotation, b.rotation, amount);
    for (int i = 0; i < 3; i++) {
      p.scale[i] = a.scale[i] + (b.scale[i] - a.scale[i]) * amount;
      p.position[i] = a.position[i] + (b.position[i] - a.position[i]) * amount;
    }
    view = Compose(p);
  } else {
    for (int i = 0; i < 16; i++) {
      view.m[i] = view0.m[i] + (view1.m[i] - view0.m[i]) * amount;
    }
  }
  for (int i = 0; i < 16; i++) {
    projection.m[i] =
        camera.projection[0][i] + (camera.projection[1][i] - camera.projection[0][i]) * amount;
  }
  view_projection = Multiply(view, projection);
}

void BlendCameraFrom(const subtick::TickCamera& camera, float drawn_amount, const Mat4& drawn_view,
                     const Mat4& drawn_projection, float amount, Mat4& view, Mat4& projection,
                     Mat4& view_projection, const Mat4* drawn_vp, Mat4d* vp_delta, bool* still) {
  Mat4 view0, projection0, vp0, view_a, projection_a, vp_a;
  BlendCamera(camera, drawn_amount, view0, projection0, vp0);
  BlendCamera(camera, amount, view_a, projection_a, vp_a);
  Mat4d view0_inverse;
  if (!Invert(view0, view0_inverse)) {
    view = view_a, projection = projection_a, view_projection = vp_a;
    if (vp_delta) {
      *vp_delta = Subtract(ToDouble(vp_a), ToDouble(drawn_vp ? *drawn_vp : vp_a));
    }
    if (still) {
      *still = false;
    }
    return;
  }
  // As differences, so the tick's own point (the same ends' camera twice) is
  // the drawn camera exactly. World points move as the ends moved (D, in the
  // ends' view space), then the drawn view: V(a) = Vd + D x Vd.
  const Mat4d d = Multiply(Subtract(ToDouble(view_a), ToDouble(view0)), view0_inverse);
  const Mat4d dp = Subtract(ToDouble(projection_a), ToDouble(projection0));
  const Mat4d vd = ToDouble(drawn_view);
  const Mat4d view_d = Add(vd, Multiply(d, vd));
  // VP(a) - VPd = D x VPd + V(a) x dP: VPd as the draws used it (its own
  // projection, whatever the game put in it).
  const Mat4d base = drawn_vp ? ToDouble(*drawn_vp) : Multiply(vd, ToDouble(drawn_projection));
  const Mat4d delta = Add(Multiply(d, base), Multiply(view_d, dp));
  for (int i = 0; i < 16; i++) {
    view.m[i] = float(view_d.m[i]);
    projection.m[i] = float(double(drawn_projection.m[i]) + dp.m[i]);
    view_projection.m[i] = float(base.m[i] + delta.m[i]);
  }
  if (vp_delta) {
    *vp_delta = delta;
  }
  if (still) {
    *still = IsZero(d) && IsZero(dp);
  }
}

bool Eye(const Mat4& view, float out[3]) {
  Mat4 world;
  if (!Invert(view, world)) {
    return false;
  }
  out[0] = world.m[12], out[1] = world.m[13], out[2] = world.m[14];
  return true;
}

DepthRange DepthRangeOf(const Mat4& c, const Mat4d& vp0_inverse) {
  DepthRange r;
  for (int i = 0; i < 4; i++) {
    r.k.m[5 * i] = r.k_inverse.m[5 * i] = 1.0;
  }
  const Mat4d& q = vp0_inverse;
  const double q23 = q.m[2 * 4 + 3];
  Mat4d c_inverse;
  if (!(std::abs(q23) > 0.0) || !std::isfinite(q23) || !tick_math::Invert(c, c_inverse)) {
    return r;
  }
  // The column of W x VP0 that K changes, from W's last column (0, 0, 0, 1).
  double g[4];
  for (int i = 0; i < 4; i++) {
    const double rest = double(c.m[4 * i]) * q.m[3] + double(c.m[4 * i + 1]) * q.m[7] +
                        double(c.m[4 * i + 3]) * q.m[15];
    g[i] = ((i == 3 ? 1.0 : 0.0) - rest) / q23;
  }
  // K^-1's depth column: C x mu = g.
  double mu[4];
  for (int i = 0; i < 4; i++) {
    mu[i] = c_inverse.m[4 * i] * g[0] + c_inverse.m[4 * i + 1] * g[1] +
            c_inverse.m[4 * i + 2] * g[2] + c_inverse.m[4 * i + 3] * g[3];
  }
  if (!std::isfinite(mu[0]) || !std::isfinite(mu[1]) || !std::isfinite(mu[2]) ||
      !std::isfinite(mu[3]) || std::abs(mu[2]) < 1e-12) {
    r.kind = DepthRange::kOther;
    return r;
  }
  const double nu[4] = {-mu[0] / mu[2], -mu[1] / mu[2], 1.0 / mu[2], -mu[3] / mu[2]};
  if (std::abs(nu[2] - 1.0) <= 1e-5 && std::abs(nu[3]) <= 1e-8 &&
      std::abs(nu[0]) + std::abs(nu[1]) <= 1e-8) {
    return r;  // the kept camera's
  }
  // Depth only: x and y don't feed the draw's depth.
  if (std::abs(nu[0]) + std::abs(nu[1]) > 1e-3 * (std::abs(nu[2]) + std::abs(nu[3]))) {
    r.kind = DepthRange::kOther;
    return r;
  }
  for (int i = 0; i < 4; i++) {
    r.k.m[4 * i + 2] = nu[i];
    r.k_inverse.m[4 * i + 2] = mu[i];
  }
  r.kind = DepthRange::kOwn;
  r.scale = nu[2];
  r.offset = nu[3];
  return r;
}

// A change X - I taken through the draw's depth range: K^-1 (X - I) K.
Mat4d ThroughDepthRange(const Mat4d& delta, const DepthRange& range) {
  if (range.kind != DepthRange::kOwn || tick_math::IsZero(delta)) {
    return delta;
  }
  return tick_math::Multiply(tick_math::Multiply(range.k_inverse, delta), range.k);
}

// The draw's world: C x K^-1 x VP0^-1.
Mat4 WorldThroughDepthRange(const Mat4& c, const Mat4& world, const Mat4d& vp0_inverse,
                            const DepthRange& range) {
  if (range.kind != DepthRange::kOwn) {
    return world;
  }
  const Mat4d w = tick_math::Multiply(tick_math::Multiply(tick_math::ToDouble(c), range.k_inverse),
                                      vp0_inverse);
  Mat4 out;
  for (int i = 0; i < 16; i++) {
    out.m[i] = float(w.m[i]);
  }
  return out;
}

}  // namespace tick_math

// --- The keeper ---

void KeptFrame::Clear() {
  valid = false;
  keepable = true;
  frame_serial = 0;
  mirror_slot = 0;
  info.reset();
  camera = {};
  draws.clear();
  events.clear();
  registers.clear();
  values.clear();
}

namespace {

using Clock = std::chrono::steady_clock;

// Pixel and vertex register changes between a tick's frame and a later one,
// explained by a rule each.
enum Rule : uint32_t {
  kUnexplained,
  kEye,           // the camera's eye at the frame's point
  kWorldRow,      // a row of the owner car's world matrix
  kRowMoved,      // moved as c0-c3 (another matrix row with the same camera/car change)
  kCarPoint,      // a point carried by a car's move
  kCarDirection,  // a direction turned by a car's move
  kViewPoint,     // a view-space point following the camera's change
  kViewDirection,
  kCarViewPoint,  // a view-space point of a car (car's move, then the camera's)
  kCarViewDirection,
  kRules,
};
constexpr const char* kRuleNames[kRules] = {
    "unexplained", "eye", "world row", "moved as c0-c3", "car point", "car direction",
    "view point", "view direction", "car point in view space", "car direction in view space"};

struct RegisterStat {
  uint64_t seen = 0;
  std::array<uint64_t, kRules> rules{};
};

bool Near(float a, float b) {
  return std::abs(a - b) <= 1e-3f * std::max(1.0f, std::abs(b));
}

bool Near3(const float* a, const float* b) {
  return Near(a[0], b[0]) && Near(a[1], b[1]) && Near(a[2], b[2]);
}

bool Near4(const float* a, const float* b) {
  return Near3(a, b) && Near(a[3], b[3]);
}

// v (xyz, w) times a row-vector matrix.
void Transform(const float* v, float w, const Mat4& m, float out[4]) {
  for (int c = 0; c < 4; c++) {
    out[c] = v[0] * m.m[c] + v[1] * m.m[4 + c] + v[2] * m.m[8 + c] + w * m.m[12 + c];
  }
}

float RelativeError(const Mat4& predicted, const float* actual) {
  float worst = 0.0f;
  for (int i = 0; i < 16; i++) {
    worst = std::max(worst, std::abs(predicted.m[i] - actual[i]) / std::max(1.0f, std::abs(actual[i])));
  }
  return worst;
}

}  // namespace

struct FrameKeeper::Stats {
  Clock::time_point last_log = Clock::now();
  uint64_t frames = 0, tick_frames = 0, kept = 0, between = 0, compared = 0, no_kept = 0;
  std::map<std::string, uint64_t> not_kept;
  uint64_t draws = 0, matched = 0, unmatched = 0, owner_car = 0, owner_stage = 0;
  // c0-c3 (the object's world x view-projection).
  uint64_t wvp_draws = 0, wvp_unchanged = 0, wvp_rows = 0, wvp_columns = 0, wvp_off = 0,
           wvp_other_target = 0, wvp_no_car = 0;
  float wvp_worst = 0.0f;
  std::map<uint32_t, uint64_t> other_targets;  // c0-c3 changed on another target, by target
  // The camera blended to each frame's point against the one it was drawn with.
  uint64_t camera_samples = 0;
  float camera_worst = 0.0f;
  std::map<std::pair<uint64_t, uint16_t>, RegisterStat> vertex, pixel;
};

// A draw's float constants into `f`'s registers and values: `mask` the
// registers its stage reads (a bit each), `values` theirs packed in that order.
void AddRegisters(KeptFrame& f, const std::array<uint64_t, 4>* mask, const float* values,
                  uint32_t& first, uint32_t& count) {
  first = uint32_t(f.registers.size());
  count = 0;
  if (!mask || !values) {
    return;
  }
  uint32_t packed = 0;
  for (uint32_t w = 0; w < 4; w++) {
    uint64_t bits = (*mask)[w];
    while (bits) {
      const uint32_t bit = std::countr_zero(bits);
      bits &= bits - 1;
      f.registers.push_back(uint16_t(64 * w + bit));
      f.values.insert(f.values.end(), values + 4 * packed, values + 4 * packed + 4);
      packed++;
      count++;
    }
  }
}

FrameKeeper::FrameKeeper() : stats_(std::make_unique<Stats>()) {}
FrameKeeper::~FrameKeeper() = default;

void FrameKeeper::BeginFrame(uint64_t frame_serial, uint32_t mirror_slot) {
  const subtick::TickReplayMode mode = subtick::TickReplay_Mode();
  recording_ = mode != subtick::TickReplayMode::kOff;
  current_.Clear();
  not_keepable_ = nullptr;
  if (!recording_) {
    kept_.Clear();
    return;
  }
  current_.frame_serial = frame_serial;
  current_.mirror_slot = mirror_slot;
  current_.info = subtick::TickTags_Replaying();
  current_.camera = Renderer_ReplayingCamera();
}

void FrameKeeper::OnDraw(uint32_t view, uint32_t target, uint32_t depth_target,
                         bool screen_target, uint64_t textures,
                         uint64_t vertex_shader, uint64_t pixel_shader,
                         uint32_t type, uint32_t index_count, bool inline_vertices,
                         const std::array<uint64_t, 4>* vertex_mask, const float* vertex,
                         const std::array<uint64_t, 4>* pixel_mask, const float* pixel) {
  KeptFrame& f = current_;
  KeptDraw& draw = f.draws.emplace_back();
  draw.owner = subtick::TickTags_DrawOwner();
  draw.view = view;
  draw.target = target;
  draw.depth_target = depth_target;
  draw.screen_target = screen_target;
  draw.caster = subtick::TickTags_DrawCaster();
  draw.textures = textures;
  draw.vertex_shader = vertex_shader;
  draw.pixel_shader = pixel_shader;
  draw.type = type;
  draw.index_count = index_count;
  draw.inline_vertices = inline_vertices;
  AddRegisters(f, vertex_mask, vertex, draw.vertex_first, draw.vertex_count);
  AddRegisters(f, pixel_mask, pixel, draw.pixel_first, draw.pixel_count);
  f.events.push_back({KeptEventKind::kDraw, uint32_t(f.draws.size() - 1), {}});
}

void FrameKeeper::OnEvent(KeptEventKind kind, std::initializer_list<uint32_t> args) {
  KeptEvent& event = current_.events.emplace_back();
  event.kind = kind;
  std::copy_n(args.begin(), std::min<size_t>(args.size(), event.args.size()), event.args.begin());
  if (kind == KeptEventKind::kMovie) {
    NotKeepable("a movie");
  }
}

void FrameKeeper::NotKeepable(const char* reason) {
  if (!not_keepable_) {
    not_keepable_ = reason;
  }
}

bool FrameKeeper::EndFrame() {
  if (!recording_) {
    return false;
  }
  recording_ = false;
  bool kept = false;
  Stats& s = *stats_;
  s.frames++;
  const bool logic = !current_.info || current_.info->logic_pass;
  if (!current_.info) {
    NotKeepable("no tick replay data for the list");
  }
  if (logic) {
    s.tick_frames++;
    if (not_keepable_) {
      s.not_kept[not_keepable_]++;
      kept_.Clear();  // the frames until the next tick draw as today
    } else {
      current_.valid = true;
      current_.keepable = true;
      std::swap(kept_, current_);
      s.kept++;
      kept = true;
    }
  } else {
    s.between++;
    if (subtick::TickReplay_Mode() == subtick::TickReplayMode::kCheck) {
      if (kept_.valid && kept_.info && current_.info) {
        Compare(kept_, current_);
        s.compared++;
      } else {
        s.no_kept++;
      }
    }
  }
  LogSummary();
  return kept;
}

void FrameKeeper::Compare(const KeptFrame& tick, const KeptFrame& now) {
  Stats& s = *stats_;
  const subtick::TickListInfo& ti = *tick.info;
  const float a0 = ti.amount;
  const float a = now.info->amount;

  // The cameras at this frame's point, and the ones the tick's frame drew with.
  struct CameraAt {
    bool valid = false;
    Mat4 vp0, vp0_inverse, view0, view0_inverse, view, vp;
    float eye[3] = {};
  };
  auto camera_at = [&](const subtick::TickCamera& ends, const float* drawn_vp,
                       const float* drawn_view, bool drawn_valid, const float* actual_vp,
                       bool actual_valid) {
    CameraAt c;
    if (!ends.valid || !drawn_valid) {
      return c;
    }
    Mat4 projection;
    tick_math::BlendCamera(ends, a, c.view, projection, c.vp);
    c.vp0 = tick_math::Load(drawn_vp);
    c.view0 = tick_math::Load(drawn_view);
    if (!tick_math::Invert(c.vp0, c.vp0_inverse) || !tick_math::Invert(c.view0, c.view0_inverse)) {
      return c;
    }
    tick_math::Eye(c.view, c.eye);
    if (actual_valid) {
      s.camera_samples++;
      s.camera_worst = std::max(s.camera_worst, RelativeError(c.vp, actual_vp));
    }
    c.valid = true;
    return c;
  };
  const CameraAt main =
      camera_at(ti.main, tick.camera.view_projection, tick.camera.view, tick.camera.valid,
                now.camera.view_projection, now.camera.valid);
  const CameraAt mirror = camera_at(ti.mirror, tick.camera.mirror_view_projection,
                                    tick.camera.mirror_view, tick.camera.mirror_valid,
                                    now.camera.mirror_view_projection, now.camera.mirror_valid);

  // Each car's move from the tick frame's point to this one's: W(a0)^-1 W(a).
  struct CarMove {
    uint32_t car;
    Mat4 move;
  };
  std::vector<CarMove> moves;
  moves.reserve(ti.cars.size());
  for (const subtick::TickCar& car : ti.cars) {
    Mat4 w0, wa, w0_inverse;
    subtick::TickTags_BlendPose(car.pose[0], car.pose[1], a0, w0.m);
    subtick::TickTags_BlendPose(car.pose[0], car.pose[1], a, wa.m);
    if (tick_math::Invert(w0, w0_inverse)) {
      moves.push_back({car.car, tick_math::Multiply(w0_inverse, wa)});
    }
  }
  auto find_move = [&](uint32_t owner) -> const Mat4* {
    for (const CarMove& m : moves) {
      if (m.car == owner) {
        return &m.move;
      }
    }
    return nullptr;
  };

  // Draws in order; a draw missing on one side is skipped (a short look ahead).
  size_t i = 0, j = 0;
  auto same = [&](const KeptDraw& x, const KeptDraw& y) {
    return x.vertex_shader == y.vertex_shader && x.pixel_shader == y.pixel_shader &&
           x.owner == y.owner && x.index_count == y.index_count && x.type == y.type;
  };
  while (i < tick.draws.size() && j < now.draws.size()) {
    const KeptDraw& k = tick.draws[i];
    const KeptDraw& n = now.draws[j];
    s.draws++;
    if (!same(k, n)) {
      s.unmatched++;
      bool found = false;
      for (size_t ahead = 1; ahead <= 8 && !found; ahead++) {
        if (j + ahead < now.draws.size() && same(k, now.draws[j + ahead])) {
          j += ahead;
          found = true;
        } else if (i + ahead < tick.draws.size() && same(tick.draws[i + ahead], n)) {
          i += ahead;
          found = true;
        }
      }
      if (!found) {
        i++;
        j++;
        continue;
      }
    }
    const KeptDraw& kd = tick.draws[i];
    const KeptDraw& nd = now.draws[j];
    i++;
    j++;
    s.matched++;
    s.owner_car += subtick::IsCarOwner(kd.owner);
    s.owner_stage += kd.owner == subtick::kOwnerStage;
    const CameraAt* camera = kd.view == kKeptMirrorView ? &mirror
                             : kd.view == kKeptRaceView || kd.view == kKeptMenuView ? &main
                                                                                     : nullptr;
    const Mat4* car_move = subtick::IsCarOwner(kd.owner) ? find_move(kd.owner) : nullptr;
    // The change c0-c3 take: X = VP0^-1 [W(a0)^-1 W(a)] VP(a).
    bool have_move = false;
    Mat4 change;
    if (camera && camera->valid && (!subtick::IsCarOwner(kd.owner) || car_move)) {
      change = subtick::IsCarOwner(kd.owner)
                   ? tick_math::Multiply(tick_math::Multiply(camera->vp0_inverse, *car_move),
                                         camera->vp)
                   : tick_math::Multiply(camera->vp0_inverse, camera->vp);
      have_move = true;
    }
    // c0-c3.
    const uint16_t* kr = tick.registers.data() + kd.vertex_first;
    const uint16_t* nr = now.registers.data() + nd.vertex_first;
    const float* kv = tick.values.data() + 4 * size_t(kd.vertex_first);
    const float* nv = now.values.data() + 4 * size_t(nd.vertex_first);
    const bool has_wvp = kd.vertex_count >= 4 && nd.vertex_count == kd.vertex_count &&
                         kr[0] == 0 && kr[1] == 1 && kr[2] == 2 && kr[3] == 3;
    bool rows_layout = true;
    if (has_wvp) {
      s.wvp_draws++;
      if (std::memcmp(kv, nv, 16 * sizeof(float)) == 0) {
        s.wvp_unchanged++;
      } else if (!camera) {
        s.wvp_other_target++;
        s.other_targets[kd.target]++;
      } else if (!have_move) {
        s.wvp_no_car++;
      } else {
        const Mat4 kept = tick_math::Load(kv);
        const Mat4 rows = tick_math::Multiply(kept, change);
        const Mat4 columns =
            tick_math::Transpose(tick_math::Multiply(tick_math::Transpose(kept), change));
        const float rows_error = RelativeError(rows, nv);
        const float columns_error = RelativeError(columns, nv);
        rows_layout = rows_error <= columns_error;
        const float error = std::min(rows_error, columns_error);
        if (error <= 1e-3f) {
          (rows_layout ? s.wvp_rows : s.wvp_columns)++;
        } else {
          s.wvp_off++;
          s.wvp_worst = std::max(s.wvp_worst, error);
        }
      }
    }
    // Other vertex registers that changed.
    if (nd.vertex_count == kd.vertex_count) {
      for (uint32_t r = has_wvp ? 4 : 0; r < kd.vertex_count; r++) {
        const float* kx = kv + 4 * r;
        const float* nx = nv + 4 * r;
        if (kr[r] != nr[r] || std::memcmp(kx, nx, 4 * sizeof(float)) == 0) {
          continue;
        }
        RegisterStat& stat = s.vertex[{kd.vertex_shader, kr[r]}];
        stat.seen++;
        Rule rule = kUnexplained;
        if (camera && camera->valid && Near3(nx, camera->eye)) {
          rule = kEye;
        } else if (have_move) {
          float moved[4];
          if (rows_layout) {
            Transform(kx, kx[3], change, moved);
          } else {
            // A column: the same change applied from the other side.
            const Mat4 t = tick_math::Transpose(change);
            for (int c = 0; c < 4; c++) {
              moved[c] = t.m[c * 4] * kx[0] + t.m[c * 4 + 1] * kx[1] + t.m[c * 4 + 2] * kx[2] +
                         t.m[c * 4 + 3] * kx[3];
            }
          }
          if (Near4(moved, nx)) {
            rule = kRowMoved;
          }
        }
        if (rule == kUnexplained && car_move) {
          // A row of the car's world matrix at this frame's point.
          for (const subtick::TickCar& car : ti.cars) {
            if (car.car != kd.owner) {
              continue;
            }
            float wa[16];
            subtick::TickTags_BlendPose(car.pose[0], car.pose[1], a, wa);
            for (int row = 0; row < 4 && rule == kUnexplained; row++) {
              float column[4] = {wa[row], wa[4 + row], wa[8 + row], wa[12 + row]};
              if (Near4(wa + 4 * row, nx) || Near4(column, nx)) {
                rule = kWorldRow;
              }
            }
          }
        }
        stat.rules[rule]++;
      }
    }
    // Pixel registers that changed: lights and the like.
    if (nd.pixel_count == kd.pixel_count) {
      const uint16_t* kp = tick.registers.data() + kd.pixel_first;
      const uint16_t* np = now.registers.data() + nd.pixel_first;
      const float* kpv = tick.values.data() + 4 * size_t(kd.pixel_first);
      const float* npv = now.values.data() + 4 * size_t(nd.pixel_first);
      for (uint32_t r = 0; r < kd.pixel_count; r++) {
        const float* kx = kpv + 4 * r;
        const float* nx = npv + 4 * r;
        if (kp[r] != np[r] || std::memcmp(kx, nx, 4 * sizeof(float)) == 0) {
          continue;
        }
        RegisterStat& stat = s.pixel[{kd.pixel_shader, kp[r]}];
        stat.seen++;
        Rule rule = kUnexplained;
        float out[4];
        Mat4 view_change;
        const bool have_view = camera && camera->valid;
        if (have_view) {
          view_change = tick_math::Multiply(camera->view0_inverse, camera->view);
          Transform(kx, 1.0f, view_change, out);
          if (Near3(out, nx)) {
            rule = kViewPoint;
          } else {
            Transform(kx, 0.0f, view_change, out);
            if (Near3(out, nx)) {
              rule = kViewDirection;
            }
          }
        }
        for (const CarMove& m : moves) {
          if (rule != kUnexplained) {
            break;
          }
          Transform(kx, 1.0f, m.move, out);
          if (Near3(out, nx)) {
            rule = kCarPoint;
            break;
          }
          Transform(kx, 0.0f, m.move, out);
          if (Near3(out, nx)) {
            rule = kCarDirection;
            break;
          }
          if (have_view) {
            // View space: back to the world with the tick's camera, the car's
            // move, then this frame's camera.
            const Mat4 through = tick_math::Multiply(
                tick_math::Multiply(camera->view0_inverse, m.move), camera->view);
            Transform(kx, 1.0f, through, out);
            if (Near3(out, nx)) {
              rule = kCarViewPoint;
              break;
            }
            Transform(kx, 0.0f, through, out);
            if (Near3(out, nx)) {
              rule = kCarViewDirection;
              break;
            }
          }
        }
        stat.rules[rule]++;
      }
    }
  }
}

void FrameKeeper::LogSummary() {
  Stats& s = *stats_;
  const auto now = Clock::now();
  if (now - s.last_log < std::chrono::seconds(5)) {
    return;
  }
  s.last_log = now;
  if (SBX_GET(log_tick_replay)) {
    std::string not_kept;
    for (const auto& [reason, count] : s.not_kept) {
      not_kept += std::format(", {} {}", count, reason);
    }
    SBX_LOG_INFO("tick replay: {} frames: {} tick frames, {} kept{}; {} between ticks, {} compared "
                 "({} with no kept frame)",
                 s.frames, s.tick_frames, s.kept, not_kept, s.between, s.compared, s.no_kept);
    if (s.compared) {
      auto share = [](uint64_t n, uint64_t of) { return of ? 100.0 * double(n) / double(of) : 0.0; };
      SBX_LOG_INFO(
          "tick replay: check: {} draws compared, {:.1f}% matched in order ({:.1f}% a car's, "
          "{:.1f}% the garage stage's); camera blended to the frame's point vs drawn: worst "
          "{:.2g} over {} frames",
          s.draws, share(s.matched, s.draws), share(s.owner_car, s.matched),
          share(s.owner_stage, s.matched), s.camera_worst, s.camera_samples);
      SBX_LOG_INFO(
          "tick replay: check: c0-c3 in {} draws: {:.1f}% unchanged, {:.1f}% moved right as rows, "
          "{:.1f}% as columns, {:.1f}% off (worst {:.2g}), {:.1f}% another target, {:.1f}% a car "
          "missing",
          s.wvp_draws, share(s.wvp_unchanged, s.wvp_draws), share(s.wvp_rows, s.wvp_draws),
          share(s.wvp_columns, s.wvp_draws), share(s.wvp_off, s.wvp_draws), s.wvp_worst,
          share(s.wvp_other_target, s.wvp_draws), share(s.wvp_no_car, s.wvp_draws));
      if (!s.other_targets.empty()) {
        std::vector<std::pair<uint64_t, uint32_t>> targets;
        for (const auto& [target, count] : s.other_targets) {
          targets.emplace_back(count, target);
        }
        std::sort(targets.begin(), targets.end(), std::greater<>());
        std::string text;
        for (size_t n = 0; n < targets.size() && n < 8; n++) {
          const uint32_t t = targets[n].second;
          text += t == kKeptNoTarget
                      ? std::format("{}depth only {}", n ? ", " : "", targets[n].first)
                      : std::format("{}pitch {} MSAA {} format {} EDRAM {} {}", n ? ", " : "",
                                    t & 0x3FFF, (t >> 14) & 3, (t >> 16) & 0xF, t >> 20,
                                    targets[n].first);
        }
        SBX_LOG_INFO("tick replay: check: c0-c3 changed on other targets: {}", text);
      }
      auto log_registers = [&](const char* stage,
                               const std::map<std::pair<uint64_t, uint16_t>, RegisterStat>& map) {
        std::vector<std::pair<uint64_t, std::string>> lines;
        for (const auto& [key, stat] : map) {
          std::string rules;
          for (uint32_t r = 0; r < kRules; r++) {
            if (stat.rules[r]) {
              rules += std::format(" {} {}", kRuleNames[r], stat.rules[r]);
            }
          }
          lines.emplace_back(stat.seen,
                             std::format("{:016X} c{}:{}", key.first, key.second, rules));
        }
        std::sort(lines.begin(), lines.end(), [](const auto& x, const auto& y) { return x.first > y.first; });
        for (size_t n = 0; n < lines.size() && n < 16; n++) {
          SBX_LOG_INFO("tick replay: check: {} register changed {} times: {}", stage,
                       lines[n].first, lines[n].second);
        }
      };
      log_registers("vertex", s.vertex);
      log_registers("pixel", s.pixel);
    }
  }
  Clock::time_point last = s.last_log;
  s = Stats{};
  s.last_log = last;
}

// --- The smoothness checks ---

float SmoothExpectedShare(float a0, float a, float a1) {
  return std::clamp((a - a0) / std::max(1.0f + a1 - a0, 1e-3f), 0.0f, 1.0f);
}

SmoothVerdict SmoothCheckValue(const float* x0, const float* xb, const float* x1, float expected) {
  auto changed = [](const float* last, const float* now) {
    float change = 0.0f, scale = 1.0f;
    for (int k = 0; k < 4; k++) {
      change = std::max(change, std::abs(now[k] - last[k]));
      scale = std::max(scale, std::abs(now[k]));
    }
    return change > 1e-4f * scale;
  };
  SmoothVerdict v;
  const bool moved = changed(x0, x1);
  if (!moved) {
    if (changed(x0, xb)) {
      v.how = SmoothHow::kFlashed;
      v.error = INFINITY;
    }
    return v;
  }
  double dd = 0.0, bd = 0.0;
  for (int k = 0; k < 4; k++) {
    dd += double(x1[k] - x0[k]) * (x1[k] - x0[k]);
    bd += double(xb[k] - x0[k]) * (x1[k] - x0[k]);
  }
  v.share = float(bd / dd);
  double off_line = 0.0;
  for (int k = 0; k < 4; k++) {
    const double e = (xb[k] - x0[k]) - v.share * double(x1[k] - x0[k]);
    off_line += e * e;
  }
  const float residual = float(std::sqrt(off_line / dd));
  if (std::abs(v.share - expected) <= 0.3f && residual <= 0.3f) {
    v.how = SmoothHow::kOnPath;
    return v;
  }
  v.how = std::abs(v.share) <= 0.1f && residual <= 0.1f ? SmoothHow::kHeld : SmoothHow::kOff;
  v.error = std::max(std::abs(v.share - expected), residual);
  return v;
}

bool SmoothLightRegister(bool vertex, uint16_t reg) {
  return vertex ? (reg >= 87 && reg <= 90) || (reg >= 119 && reg <= 138)
                : reg == 4 || (reg >= 8 && reg <= 15) || (reg >= 24 && reg <= 31);
}

// --- --log_subtick ---

struct SubtickCheck::Recorded {
  KeptFrame frame;
  ListCamera camera;  // amount, tick and cut as handed over
  uint32_t between_frames = 0;  // frames between ticks drawn since (the tick frame's)
};

struct SubtickCheck::Stats {
  Clock::time_point last_log = Clock::now();
  uint64_t frames = 0;
  Clock::duration cost{}, cost_most{}, frame_cost{};  // frame_cost: this frame's so far
  uint64_t ticks = 0, recorded = 0, compared = 0;
  // Captures dropped: no frame between before the next tick, the next tick
  // not the following one, a camera cut, too long (a pause).
  uint64_t no_between = 0, not_next = 0, cut = 0, too_long = 0;
  uint64_t draws = 0, matched = 0;
  uint64_t checked = 0, on = 0, held = 0, off = 0, flashed = 0;
  uint64_t lights[3] = {};  // on, held, off
  uint64_t views[4][3] = {};  // race, menu, mirror, other targets: on, held, off
  struct Register {
    bool vertex = false;
    uint64_t shader = 0;
    uint16_t reg = 0;
    SmoothHow how = SmoothHow::kHeld;
    uint64_t count = 0;
    float worst = -1.0f, share = 0.0f, expected = 0.0f;
    float tick[4] = {}, between[4] = {}, next[4] = {};
  };
  std::unordered_map<uint64_t, Register> registers;
};

namespace {
enum SubtickPhase { kIdle, kTickRecorded, kBetweenRecorded, kNextRecording };
constexpr uint64_t kSubtickEvery = 4;          // ticks
constexpr uint32_t kSubtickMostBetween = 64;   // frames between (longer: a pause)
}  // namespace

SubtickCheck::SubtickCheck()
    : tick_(std::make_unique<Recorded>()),
      between_(std::make_unique<Recorded>()),
      next_(std::make_unique<Recorded>()),
      stats_(std::make_unique<Stats>()) {}
SubtickCheck::~SubtickCheck() = default;

void SubtickCheck::BeginFrame() {
  target_ = nullptr;
  if (!SBX_GET(log_subtick) || !SBX_GET(subtick) ||
      subtick::TickReplay_Mode() != subtick::TickReplayMode::kOff || debug_camera::Active()) {
    phase_ = kIdle;
    return;
  }
  Stats& s = *stats_;
  s.frames++;
  const ListCamera camera = Renderer_ReplayingCamera();
  Recorded* into = nullptr;
  if (Renderer_ReplayingLogicList()) {
    s.ticks++;
    if (phase_ == kBetweenRecorded) {
      if (camera.tick != tick_->camera.tick + 1) {
        s.not_next++;
      } else if (camera.tick_cut || camera.cut_serial != tick_->camera.cut_serial) {
        s.cut++;
      } else {
        into = next_.get();
        phase_ = kNextRecording;
      }
    } else if (phase_ == kTickRecorded) {
      s.no_between++;
    }
    if (!into) {
      phase_ = kIdle;
      if (camera.tick % kSubtickEvery == 0) {
        into = tick_.get();
        phase_ = kTickRecorded;
      }
    }
  } else if (phase_ == kTickRecorded) {
    if (camera.tick == tick_->camera.tick) {
      into = between_.get();
      phase_ = kBetweenRecorded;
    } else {
      phase_ = kIdle;
      s.not_next++;
    }
  } else if (phase_ == kBetweenRecorded && ++between_->between_frames > kSubtickMostBetween) {
    phase_ = kIdle;
    s.too_long++;
  }
  if (into) {
    into->frame.Clear();
    into->camera = camera;
    into->between_frames = 0;
    target_ = into;
  }
}

void SubtickCheck::OnDraw(uint32_t view, uint32_t target, uint64_t textures,
                          uint64_t vertex_shader, uint64_t pixel_shader, uint32_t type,
                          uint32_t index_count, const std::array<uint64_t, 4>* vertex_mask,
                          const float* vertex, const std::array<uint64_t, 4>* pixel_mask,
                          const float* pixel) {
  const Clock::time_point start = Clock::now();
  KeptFrame& f = target_->frame;
  KeptDraw& draw = f.draws.emplace_back();
  draw.view = view;
  draw.target = target;
  draw.textures = textures;
  draw.vertex_shader = vertex_shader;
  draw.pixel_shader = pixel_shader;
  draw.type = type;
  draw.index_count = index_count;
  AddRegisters(f, vertex_mask, vertex, draw.vertex_first, draw.vertex_count);
  AddRegisters(f, pixel_mask, pixel, draw.pixel_first, draw.pixel_count);
  stats_->frame_cost += Clock::now() - start;
}

void SubtickCheck::EndFrame() {
  if (!target_ && phase_ == kIdle && !SBX_GET(log_subtick)) {
    return;  // off: nothing timed or logged
  }
  const Clock::time_point start = Clock::now();
  Stats& s = *stats_;
  if (target_) {
    s.recorded++;
    if (phase_ == kNextRecording) {
      Compare();
      phase_ = kIdle;
    }
    target_ = nullptr;
  }
  s.frame_cost += Clock::now() - start;
  s.cost += s.frame_cost;
  s.cost_most = std::max(s.cost_most, s.frame_cost);
  s.frame_cost = {};
  Log();
}

void SubtickCheck::Compare() {
  Stats& s = *stats_;
  const KeptFrame& t = tick_->frame;
  const KeptFrame& b = between_->frame;
  const KeptFrame& n = next_->frame;
  const float expected =
      SmoothExpectedShare(tick_->camera.amount, between_->camera.amount, next_->camera.amount);
  // Draws in order: alike in shaders, target, draw and registers; a draw
  // missing on one side is skipped (a short look-ahead).
  auto same = [](const KeptFrame& fx, const KeptDraw& x, const KeptFrame& fy, const KeptDraw& y) {
    return x.vertex_shader == y.vertex_shader && x.pixel_shader == y.pixel_shader &&
           x.view == y.view && x.target == y.target && x.type == y.type &&
           x.index_count == y.index_count && x.vertex_count == y.vertex_count &&
           x.pixel_count == y.pixel_count &&
           std::equal(fx.registers.begin() + x.vertex_first,
                      fx.registers.begin() + x.vertex_first + x.vertex_count,
                      fy.registers.begin() + y.vertex_first) &&
           std::equal(fx.registers.begin() + x.pixel_first,
                      fx.registers.begin() + x.pixel_first + x.pixel_count,
                      fy.registers.begin() + y.pixel_first);
  };
  auto align = [&](const KeptFrame& x, const KeptFrame& y) {
    std::vector<int> pairs(x.draws.size(), -1);
    size_t i = 0, j = 0;
    while (i < x.draws.size() && j < y.draws.size()) {
      if (!same(x, x.draws[i], y, y.draws[j])) {
        bool found = false;
        for (size_t ahead = 1; ahead <= 8 && !found; ahead++) {
          if (j + ahead < y.draws.size() && same(x, x.draws[i], y, y.draws[j + ahead])) {
            j += ahead;
            found = true;
          } else if (i + ahead < x.draws.size() && same(x, x.draws[i + ahead], y, y.draws[j])) {
            i += ahead;
            found = true;
          }
        }
        if (!found) {
          i++;
          j++;
          continue;
        }
      }
      pairs[i++] = int(j++);
    }
    return pairs;
  };
  const std::vector<int> tb = align(t, b);
  const std::vector<int> bn = align(b, n);
  s.draws += t.draws.size();
  for (size_t i = 0; i < t.draws.size(); i++) {
    if (tb[i] < 0 || bn[size_t(tb[i])] < 0) {
      continue;
    }
    s.matched++;
    const KeptDraw& td = t.draws[i];
    const KeptDraw& bd = b.draws[size_t(tb[i])];
    const KeptDraw& nd = n.draws[size_t(bn[size_t(tb[i])])];
    const int view = td.view < 3 ? int(td.view) : 3;
    for (int side = 0; side < 2; side++) {
      const bool vertex = side == 0;
      const uint32_t count = vertex ? td.vertex_count : td.pixel_count;
      const uint32_t tf = vertex ? td.vertex_first : td.pixel_first;
      const uint32_t bf = vertex ? bd.vertex_first : bd.pixel_first;
      const uint32_t nf = vertex ? nd.vertex_first : nd.pixel_first;
      for (uint32_t r = 0; r < count; r++) {
        const float* x0 = t.values.data() + 4 * size_t(tf + r);
        const float* xb = b.values.data() + 4 * size_t(bf + r);
        const float* x1 = n.values.data() + 4 * size_t(nf + r);
        const SmoothVerdict v = SmoothCheckValue(x0, xb, x1, expected);
        if (v.how == SmoothHow::kUnchanged) {
          continue;
        }
        const uint16_t reg = t.registers[tf + r];
        const bool light = SmoothLightRegister(vertex, reg);
        const int outcome = v.how == SmoothHow::kOnPath ? 0 : v.how == SmoothHow::kHeld ? 1 : 2;
        s.checked++;
        s.views[view][outcome]++;
        if (light) {
          s.lights[outcome]++;
        }
        if (outcome == 0) {
          s.on++;
          continue;
        }
        (outcome == 1 ? s.held : s.off)++;
        s.flashed += v.how == SmoothHow::kFlashed;
        const uint64_t shader = vertex ? td.vertex_shader : td.pixel_shader;
        const uint64_t key = ((shader * 0x9E3779B97F4A7C15ull + reg) ^
                              (vertex ? 0x5555555555555555ull : 0)) * 31 ^ uint64_t(v.how);
        Stats::Register& sr = s.registers[key];
        sr.vertex = vertex;
        sr.shader = shader;
        sr.reg = reg;
        sr.how = v.how;
        sr.count++;
        const float error = std::isfinite(v.error) ? v.error : 1e9f;
        if (error > sr.worst) {
          sr.worst = error;
          sr.share = v.share;
          sr.expected = expected;
          std::copy(x0, x0 + 4, sr.tick);
          std::copy(xb, xb + 4, sr.between);
          std::copy(x1, x1 + 4, sr.next);
        }
      }
    }
  }
  s.compared++;
}

void SubtickCheck::Log() {
  Stats& s = *stats_;
  const Clock::time_point now = Clock::now();
  if (now - s.last_log < std::chrono::seconds(5)) {
    return;
  }
  if (s.ticks > 0) {
    const double ms = std::chrono::duration<double, std::milli>(s.cost).count();
    auto views = [&](int k) {
      return std::format("{}/{}/{}", s.views[k][0], s.views[k][1], s.views[k][2]);
    };
    SBX_LOG_INFO(
        "subtick: smoothness (the first render-only frame after a tick vs the tick frames on "
        "both sides, every {} ticks): {} ticks, {} checked ({} dropped: {} with no frame "
        "between, {} not followed by the next tick, {} camera cuts, {} too long); draws "
        "matched on all three {} of {}; {} changed values: {} on the path, {} held at the "
        "tick's value (step at the tick rate), {} off the path ({} changed only between ticks); "
        "light registers (eye, slots, projectors) on/held/off {}/{}/{}; by view on/held/off: "
        "race {}, menu {}, mirror {}, other targets {}; cost {:.3f} ms a frame on average "
        "({:.1f} ms over {} frames, {} recorded, {:.2f} ms the most on one)",
        kSubtickEvery, s.ticks, s.compared, s.no_between + s.not_next + s.cut + s.too_long,
        s.no_between, s.not_next, s.cut, s.too_long, s.matched, s.draws, s.checked, s.on,
        s.held, s.off, s.flashed, s.lights[0], s.lights[1], s.lights[2], views(0), views(1),
        views(2), views(3), s.frames ? ms / double(s.frames) : 0.0, ms, s.frames, s.recorded,
        std::chrono::duration<double, std::milli>(s.cost_most).count());
    std::vector<const Stats::Register*> worst;
    for (const auto& [key, r] : s.registers) {
      worst.push_back(&r);
    }
    std::sort(worst.begin(), worst.end(),
              [](const auto* x, const auto* y) { return x->count > y->count; });
    std::string text;
    for (size_t i = 0; i < worst.size() && i < 12; i++) {
      const Stats::Register& r = *worst[i];
      const char* how = r.how == SmoothHow::kHeld      ? "held"
                        : r.how == SmoothHow::kFlashed ? "changed only between"
                                                       : "off";
      text += std::format(
          "{}{:016X} {}{} ({}): {} times, share {:.2f} (want {:.2f}), tick ({:.4g} {:.4g} {:.4g} "
          "{:.4g}) between ({:.4g} {:.4g} {:.4g} {:.4g}) next tick ({:.4g} {:.4g} {:.4g} {:.4g})",
          i ? "; " : "", r.shader, r.vertex ? 'c' : 'p', r.reg, how, r.count, r.share,
          r.expected, r.tick[0], r.tick[1], r.tick[2], r.tick[3], r.between[0], r.between[1],
          r.between[2], r.between[3], r.next[0], r.next[1], r.next[2], r.next[3]);
    }
    if (!text.empty()) {
      SBX_LOG_INFO("subtick: smoothness, most held or off: {}", text);
    }
  }
  *stats_ = Stats{};
  stats_->last_log = now;
}

}  // namespace renderer
