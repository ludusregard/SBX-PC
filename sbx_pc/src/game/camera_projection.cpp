// The graphics library's camera (vtable 0x82001E98): its field of view and
// projection (--native_cameras).

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/math.h"
#include "game/race_camera.h"

#include <bit>
#include <climits>
#include <cmath>

SBX_SETTING_DECLARE(bool, native_cameras);

namespace game {

namespace {

using guest::At;
using guest::f32_be;
using guest::Guest;

constexpr float kRadiansPerDegree = std::bit_cast<float>(0x3C8EFA35u);  // [0x82002920]
constexpr float kTurn = std::bit_cast<float>(0x40C90FDBu);              // 2 pi, [0x82001F80]
constexpr float kInverseTurn = std::bit_cast<float>(0x3E22F983u);       // 1 / (2 pi), [0x82001F7C]
constexpr uint32_t kPiBits = 0x40490FDB;

}  // namespace

// Camera::SetFieldOfView (sub_82578A80, vtable slot 1): `degrees` in
// radians, brought into -pi to pi by whole turns.
void CameraSetFieldOfView(Guest& g, CameraPass* camera, double degrees) {
  g.ctx.fpscr.disableFlushMode();
  const float radians = float(degrees * double(kRadiansPerDegree));
  const uint32_t sign = std::bit_cast<uint32_t>(radians) & 0x80000000u;
  const float half_turn = std::bit_cast<float>(sign | kPiBits);
  const float turns = (half_turn + radians) * kInverseTurn;
  const float whole = float(double(base::TruncateToInt32(double(turns))));
  camera->field_of_view = float(-std::fma(double(whole), double(kTurn), -double(radians)));
}

// Camera::BuildProjection (sub_82578AF0): the perspective projection from
// the field of view, the aspect and the planes (by address): x and y scaled
// by the half angle's cotangent (x over the aspect), z by near / (near - far)
// less far times that, w the view depth. (With the CameraPass fields' names,
// as SetViewportSize passes them: a D3D projection with the two swapped.)
void CameraBuildProjection(Guest& g, CameraPass* camera, const f32_be* field_of_view,
                           const f32_be* aspect, const f32_be* far_plane,
                           const f32_be* near_plane) {
  Matrix& m = camera->projection;
  m.right = Vector{0.0f, 0.0f, 0.0f, 0.0f};
  m.up = Vector{0.0f, 0.0f, 0.0f, 0.0f};
  m.position = Vector{0.0f, 0.0f, 0.0f, 0.0f};
  m.forward = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  g.ctx.fpscr.disableFlushMode();
  float sine, cosine;
  SinCos(double(float(*field_of_view) * 0.5f), &sine, &cosine);
  const float cotangent = cosine / sine;
  const float depth = float(*near_plane) - float(*far_plane);
  const float x_scale = cotangent / float(*aspect);
  const float z_scale = float(*near_plane) / depth;
  const float z_offset = -(float(*far_plane) * z_scale);
  m.right.x = x_scale;
  m.up.y = cotangent;
  m.forward.z = z_scale;
  m.position.z = z_offset;
}

}  // namespace game

namespace {

using game::CameraPass;
using guest::At;
using guest::f32_be;
using guest::Guest;

bool On() { return SBX_GET(native_cameras); }

}  // namespace

#define SBX_CAMERA_PROJECTION_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                       \
  if (!On()) {                               \
    __imp__##name(ctx, base);                \
    return;                                  \
  }                                          \
  Guest g(ctx, base);

// Camera::SetFieldOfView: f1 the degrees.
extern "C" REX_FUNC(sub_82578A80) {
  SBX_CAMERA_PROJECTION_FALLBACK(sub_82578A80)
  game::CameraSetFieldOfView(g, At<CameraPass>(ctx.r3.u32), ctx.f1.f64);
}

// Camera::BuildProjection: r4 the field of view, r5 the aspect, r6 the far
// plane, r7 the near plane (by address).
extern "C" REX_FUNC(sub_82578AF0) {
  SBX_CAMERA_PROJECTION_FALLBACK(sub_82578AF0)
  game::CameraBuildProjection(g, At<CameraPass>(ctx.r3.u32), At<f32_be>(ctx.r4.u32),
                              At<f32_be>(ctx.r5.u32), At<f32_be>(ctx.r6.u32),
                              At<f32_be>(ctx.r7.u32));
}
