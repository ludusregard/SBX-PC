// The cars' world matrices and the camera passes between ticks (--subtick).
//
// Cars: the world matrix (car+16, 4x4 row-major, position row last) is set
// once a tick and drawn by Car::DrawUpdate (sub_820DA930), once per view.
// Around Race::DrawStep each car is blended between its last two poses and
// put back only if it still holds the blend. On a logic pass the game sets the
// new pose during the draw, so Car::DrawUpdate records and blends too. No
// blend across non-consecutive ticks or a move over kCut (a recycled car).
// Rotation rows are lerped keeping their length, so scale is kept.
//
// Cameras: camera passes at 0x826AA8E0, 592 bytes each (pass 0 the main
// camera). CameraPass::Update (sub_820A3B98) builds view (+16) and
// view-projection (+144 = view * projection +80) from eye (+400), target
// (+416), up (+432) and roll (+448), several times a Draw. Calls on a pass are
// matched by their order within the main loop pass; a call given exactly the
// tick's values builds from the blend instead. The game's camera switches
// (camera_cuts.cpp) aren't blended, nor a jump between two ticks no camera
// makes while following (CameraJumped): a switch the game doesn't report.
//
// The blend stays in the pass until CarTransforms_EndFrame: the draw also
// reads the eye for the cars' reflections (0x8264EA40, set per view by
// sub_820C5BA0) and the light glows' billboards (sub_8209C800).
//
// Race::DrawStep draws the cars (sub_820C5BA0) before its own camera updates
// (sub_820F5F48), so they use whatever +144 holds. A render-only pass skips the
// Update message, so CarTransforms_RebuildCamera redoes its camera calls first.
//
// The menus' garage stage (sub_8217DD48) is blended the same way, its calls
// counted only within the stage's steps.
//
// Wheels (--subtick_wheels): Car::TickUpdate (sub_8215A788) poses each
// wheel once a tick into two matrix arrays after the world matrix: the mounts
// (car+80: camber, toe and steering, at the axle lowered by the travel) and
// the spins (car+336: the turn about the axle). They're recorded and blended
// with the world matrix: the mounts row by row as the car, the spins by their
// angle the shorter way round (Vehicle::TurnWheels moves the shown angle by
// under 0.52 rad a step, so about 1 rad a tick at most: the shorter way is
// always the way it turned). Not across a car's cut, a wheel mount moving over
// kWheelCut (a model remade), a camera cut, or with tick replay on.

#include "subtick/car_transforms.h"

#include "base/settings.h"
#include "renderer/debug_camera.h"
#include "renderer/renderer.h"
#include "game/cameras.h"
#include "game/scenery_lists.h"
#include "subtick/frame_pacer.h"
#include "subtick/game_messages.h"
#include "subtick/tick_tags.h"

#include "base/log.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>
#include <format>

SBX_SETTING_DECLARE(bool, subtick);

SBX_SETTING_BOOL(log_record_matrix, false, "Logging", "Debugging",
                 "First 40 view-projections the recorder uses.");
SBX_SETTING_BOOL(subtick_camera_cuts, true, "Graphics", "Game/Frame Rate",
                 "No camera blending across the game's camera switches.");
SBX_SETTING_BOOL(subtick_camera_jumps, true, "Graphics", "Game/Frame Rate",
                 "Also no camera blending across a jump between two ticks no following camera "
                 "makes (over 6 m or 45 degrees): switches the game doesn't report.");
SBX_SETTING_BOOL(subtick_wheels, true, "Graphics", "Game/Frame Rate",
                 "Wheel spin, steering and suspension between ticks.");
SBX_SETTING_BOOL(log_camera_cuts, false, "Logging", "Game", "Camera cuts and camera passes.");
SBX_SETTING_INT(camera_fov, 0, "Graphics", "Game/Camera",
                "Vertical FOV in degrees (10-170). 0: game default.");

namespace subtick {

namespace {

constexpr uint32_t kWorldMatrix = 16;  // car+16
// A move between ticks above this is a cut (not blended).
constexpr float kCut = 8.0f;
// The wheels' matrices: 4 mounts (car+80), then 4 spins (car+336).
constexpr uint32_t kWheelMatrices = 80;
constexpr int kWheelFloats = CarTransformRestore::kWheelFloats;
constexpr int kWheelSpins = 64;  // the spins' first float
// A wheel mount moving more than this between ticks isn't blended.
constexpr float kWheelCut = 0.5f;

constexpr uint32_t kCameraState = 400;  // eye, target, up, roll
// A camera move between two ticks taken as a switch (a cut): the eye moving
// over kCameraCutDistance (twice the fastest car's 2.8 a tick at 300 km/h), or
// the view turning over kCameraCutTurn degrees.
constexpr float kCameraCutDistance = 6.0f;
constexpr float kCameraCutTurnCos = 0.70710678f;  // 45 degrees
constexpr int kCameraFloats = 13;       // eye xyzw, target xyzw, up xyzw, roll
constexpr int kMaxCameraCalls = 16;     // per camera per pass

struct Pose {
  float prev[16] = {};
  float cur[16] = {};
  float wheels_prev[kWheelFloats] = {};
  float wheels_cur[kWheelFloats] = {};
  uint64_t tick = ~0ull;  // last recording tick
};

std::map<uint32_t, Pose> g_poses;  // by car address

struct CameraPose {
  float prev[kCameraFloats] = {};
  float cur[kCameraFloats] = {};
  uint64_t tick = ~0ull;
  uint64_t game_cut = 0;  // last g_game_cuts taken
};

// The game's camera switches. Each pose takes a new one as a cut at its next
// record, so a pose recorded before the switch is cut when its new values show.
uint64_t g_game_cuts = 0;
const char* g_game_cut_reason = "";
// Main camera cuts (pass 0 in a race, the garage's in the menus). A switch can
// give two ticks in a row with a cut, for the reason above.
uint64_t g_view_cuts = 0;
uint64_t g_view_cut_tick = ~0ull;
uint64_t g_game_cut_tick = ~0ull;  // the last tick the game reported a switch
int g_logged_cuts = 0;
constexpr int kMaxLoggedCuts = 400;

// One camera pass.
struct Camera {
  std::vector<CameraPose> poses;  // by the call's order within the main loop pass
  uint64_t counted_pass = ~0ull;  // main loop pass the calls are counted in
  int call = 0;
  // Updated by the Update message: rebuilt on render-only passes.
  bool updated_before_draw = false;
  // The blend held in the pass until the next main loop pass, and the tick's
  // values it replaced.
  bool held = false;
  int held_call = -1;  // the call whose pose the blend came from
  float raw[kCameraFloats];
  float blend[kCameraFloats];
};

std::map<uint32_t, Camera> g_cameras;  // by the camera pass's address
bool g_in_draw_step = false;
bool g_in_menu_stage = false;
// Camera passes a menu scene updated on g_menu_scene_pass, in order (with or
// without --subtick). Each new set is logged once.
constexpr uint32_t kCameraPasses = 0x826AA8E0;  // 592 bytes a pass
constexpr uint32_t kCameraPassSize = 592;
int g_menu_scene_depth = 0;
uint64_t g_menu_scene_pass = ~0ull;
std::vector<uint32_t> g_menu_scene_cameras;
std::set<std::string> g_logged_menu_scene_cameras;

void NoteMenuSceneCamera(uint32_t address) {
  const uint64_t pass = GameMessages_PassNumber();
  if (pass != g_menu_scene_pass) {
    if (!g_menu_scene_cameras.empty()) {
      std::string passes;
      for (uint32_t camera : g_menu_scene_cameras) {
        const uint32_t offset = camera - kCameraPasses;
        passes += camera >= kCameraPasses && offset % kCameraPassSize == 0 &&
                          offset / kCameraPassSize < 21
                      ? std::format(" {}", offset / kCameraPassSize)
                      : std::format(" {:08X}", camera);
      }
      if (g_logged_menu_scene_cameras.size() < 16 &&
          g_logged_menu_scene_cameras.insert(passes).second) {
        SBX_LOG_INFO_IF(log_camera_cuts,
                        "menu scene camera passes:{}", passes);
      }
    }
    g_menu_scene_pass = pass;
    g_menu_scene_cameras.clear();
  }
  if (std::find(g_menu_scene_cameras.begin(), g_menu_scene_cameras.end(), address) ==
      g_menu_scene_cameras.end()) {
    g_menu_scene_cameras.push_back(address);
  }
}

void ReadFloats(uint8_t* base, uint32_t address, float* out, int n) {
  for (int i = 0; i < n; i++) {
    out[i] = guest::LoadFloat(base, address + 4 * i);
  }
}

void WriteFloats(uint8_t* base, uint32_t address, const float* in, int n) {
  for (int i = 0; i < n; i++) {
    guest::StoreFloat(base, address + 4 * i, in[i]);
  }
}

float RowLength(const float* row) {
  return std::sqrt(row[0] * row[0] + row[1] * row[1] + row[2] * row[2]);
}

float Distance3(const float* a, const float* b) {
  float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

// Gives a lerped row back the length the two rows lerp to.
void KeepLength(const float* a, const float* b, float t, float* out) {
  float length = RowLength(a) + (RowLength(b) - RowLength(a)) * t;
  float current = RowLength(out);
  if (current > 0 && length > 0) {
    for (int j = 0; j < 3; j++) {
      out[j] *= length / current;
    }
  }
}

void Blend(const float* a, const float* b, float t, float* out) {
  for (int i = 0; i < 16; i++) {
    out[i] = a[i] + (b[i] - a[i]) * t;
  }
  for (int row = 0; row < 3; row++) {
    KeepLength(a + 4 * row, b + 4 * row, t, out + 4 * row);
  }
}

bool CarsEnabled() {
  return SBX_GET(subtick);
}

bool WheelsEnabled() {
  return SBX_GET(subtick) && SBX_GET(subtick_wheels) &&
         TickReplay_Mode() != TickReplayMode::kOn;
}

bool CameraEnabled() {
  return SBX_GET(subtick) && (GameMessages_InRace() || g_in_menu_stage);
}

// The frame's progress through the tick, fixed for the whole pass.
float Progress() {
  return std::clamp(GetFramePacer().FrameProgress(), 0.0f, 1.0f);
}

// A wheel mount (its position row) moved too far between two ticks to blend.
bool WheelsJumped(const float* last, const float* now) {
  for (int k = 0; k < 4; k++) {
    if (Distance3(last + 16 * k + 12, now + 16 * k + 12) > kWheelCut) {
      return true;
    }
  }
  return false;
}

void TakePose(Pose& pose, bool fresh, uint64_t tick, const float* now, const float* wheels) {
  bool consecutive = !fresh && pose.tick + 1 == tick;
  bool cut = consecutive && Distance3(now + 12, pose.cur + 12) > kCut;
  if (consecutive && !cut) {
    std::copy(pose.cur, pose.cur + 16, pose.prev);
  } else {
    std::copy(now, now + 16, pose.prev);  // no blending across a gap or a cut
  }
  std::copy(now, now + 16, pose.cur);
  if (consecutive && !cut && !WheelsJumped(pose.wheels_cur, wheels)) {
    std::copy(pose.wheels_cur, pose.wheels_cur + kWheelFloats, pose.wheels_prev);
  } else {
    std::copy(wheels, wheels + kWheelFloats, pose.wheels_prev);
  }
  std::copy(wheels, wheels + kWheelFloats, pose.wheels_cur);
  pose.tick = tick;
}

// Two ticks' camera values (eye, target, up, roll) too far apart to blend.
bool CameraJumped(const float* last, const float* now) {
  if (Distance3(last, now) > kCameraCutDistance) {
    return true;
  }
  float a[3], b[3];
  for (int i = 0; i < 3; i++) {
    a[i] = last[4 + i] - last[i];
    b[i] = now[4 + i] - now[i];
  }
  const float la = RowLength(a), lb = RowLength(b);
  if (la <= 0.0f || lb <= 0.0f) {
    return false;
  }
  return (a[0] * b[0] + a[1] * b[1] + a[2] * b[2]) / (la * lb) < kCameraCutTurnCos;
}

// Before a CameraPass::Update call: records the tick's values on a logic
// pass, and writes the blend if the call is given the tick's values (or this
// frame's blend, which stands for them).
void CameraBegin(uint8_t* base, uint32_t address) {
  Camera& camera = g_cameras[address];
  uint64_t pass = GameMessages_PassNumber();
  if (pass != camera.counted_pass) {
    camera.counted_pass = pass;
    camera.call = 0;
    if (!GameMessages_IsRenderOnlyPass()) {
      camera.updated_before_draw = false;
    }
  }
  if (!GameMessages_IsRenderOnlyPass() && !g_in_draw_step && !g_in_menu_stage) {
    camera.updated_before_draw = true;
  }
  int call = camera.call++;
  if (call >= kMaxCameraCalls) {
    return;
  }
  if (int(camera.poses.size()) <= call) {
    camera.poses.resize(call + 1);
  }
  CameraPose& pose = camera.poses[call];
  uint64_t tick = GetFramePacer().TicksReleased();
  float now[kCameraFloats];
  ReadFloats(base, address + kCameraState, now, kCameraFloats);
  if (camera.held && std::memcmp(now, camera.blend, sizeof(now)) == 0) {
    std::copy(camera.raw, camera.raw + kCameraFloats, now);
  }
  if (!GameMessages_IsRenderOnlyPass() && pose.tick != tick) {
    bool consecutive = pose.tick + 1 == tick;
    const bool game_cut = pose.game_cut != g_game_cuts && SBX_GET(subtick_camera_cuts);
    pose.game_cut = g_game_cuts;
    // A switch the game didn't report: too far from last tick's values.
    const bool jumped =
        SBX_GET(subtick_camera_jumps) && pose.tick != ~0ull && CameraJumped(pose.cur, now);
    const bool cut = consecutive && (game_cut || jumped);
    // Not blended across a gap either, but the renderer's history is reset
    // only for a jump (a camera skipped for a tick otherwise goes on).
    const bool view_cut = cut || (!consecutive && jumped);
    if (view_cut && (address == kCameraPasses || g_in_menu_stage)) {
      g_view_cuts++;
      g_view_cut_tick = tick;
    }
    if (view_cut && SBX_GET(log_camera_cuts) && g_logged_cuts < kMaxLoggedCuts) {
      g_logged_cuts++;
      SBX_LOG_INFO("camera cut, pass {:08X} call {}, tick {}: {}", address, call, tick,
                   game_cut ? g_game_cut_reason : "a jump between ticks");
    }
    if (consecutive && !cut) {
      std::copy(pose.cur, pose.cur + kCameraFloats, pose.prev);
    } else {
      std::copy(now, now + kCameraFloats, pose.prev);
    }
    std::copy(now, now + kCameraFloats, pose.cur);
    pose.tick = tick;
  }
  if (pose.tick != tick || std::memcmp(now, pose.cur, sizeof(now)) != 0) {
    return;  // not the tick's values: leave this call alone
  }
  float t = Progress();
  float out[kCameraFloats];
  for (int i = 0; i < kCameraFloats; i++) {
    out[i] = pose.prev[i] + (pose.cur[i] - pose.prev[i]) * t;
  }
  KeepLength(pose.prev + 8, pose.cur + 8, t, out + 8);  // the up vector
  WriteFloats(base, address + kCameraState, out, kCameraFloats);
  std::copy(now, now + kCameraFloats, camera.raw);
  std::copy(out, out + kCameraFloats, camera.blend);
  camera.held = true;
  camera.held_call = call;
}

// --camera_fov: scales pass 0's projection (+80 row-major: P00 +80, P11 +100).
// Runs after the game's update, which can rebuild the projection. P11 is
// cot(fov / 2) and P00 is P11 / aspect, so one factor keeps the aspect. Any
// projection other than what this wrote is taken as the game's.
// --aspect_ratio: the renderer draws the 3D view wider by
// Renderer_FrameAspect (or narrower below 16:9) at the game's 1024x576, so P00
// is divided by it: the same vertical view, more of it across (hor+).
constexpr uint32_t kMainCamera = 0x826AA8E0;
constexpr uint32_t kProjectionP00 = 0x50;
constexpr uint32_t kProjectionP11 = 0x64;
constexpr uint32_t kProjection = 0x50;
constexpr uint32_t kView = 0x10;
constexpr uint32_t kViewProjection = 0x90;
constexpr float kPi = 3.14159265358979f;

// The debug camera's pass (renderer/debug_camera.h), and its values from
// before, put back when it's off.
uint32_t g_debug_pass = 0;
float g_debug_saved[kCameraFloats] = {};
constexpr float kDebugTargetDistance = 10.0f;
// The signs of the game view's up and forward axes against the pose's, for
// building the view when the update ignores our eye.
float g_debug_up_sign = 1.0f, g_debug_forward_sign = 1.0f;
bool g_debug_logged_rebuild = false;
// The pass's depth rows (P22, P32) when the camera started, put back after:
// the debug camera's near plane is closer (kDebugNear) to fly up to things.
float g_debug_saved_p22 = 0.0f, g_debug_saved_p32 = 0.0f;
constexpr float kDebugNear = 0.1f;  // meters

// Writes the debug camera's pose into the pass before the game's update
// builds from it: the eye, a target ahead, the up vector (roll included),
// and the game's own roll set to 0.
void WriteDebugPose(uint8_t* base, uint32_t address) {
  const renderer::debug_camera::Pose& pose = renderer::debug_camera::Current();
  float state[kCameraFloats];
  ReadFloats(base, address + kCameraState, state, kCameraFloats);
  for (int i = 0; i < 3; i++) {
    state[i] = pose.eye[i];
    state[4 + i] = pose.eye[i] + pose.forward[i] * kDebugTargetDistance;
    state[8 + i] = pose.up[i];
  }
  state[12] = 0.0f;
  WriteFloats(base, address + kCameraState, state, kCameraFloats);
}

struct MainFov {
  bool applied = false;
  float game_p00 = 0, game_p11 = 0, game_p22 = 0, game_p32 = 0;
  float applied_p00 = 0, applied_p11 = 0;
};
// Row 2 (z) and 3 (w) of the projection: P22 +120, P23 +124, P32 +136, P33
// +140. A perspective projection's depth is z / w = P22 + P32 / w, w the view
// distance; the game's is reversed (1 at the near plane, 0 at the far).
constexpr uint32_t kProjectionP22 = 0x78, kProjectionP23 = 0x7C;
constexpr uint32_t kProjectionP32 = 0x88, kProjectionP33 = 0x8C;
MainFov g_main_fov;

// +144 = view (+16) * projection (+80), as the game builds it.
void RebuildViewProjection(uint8_t* base, uint32_t address) {
  float view[16];
  float projection[16];
  for (int i = 0; i < 16; i++) {
    view[i] = guest::LoadFloat(base, address + kView + 4 * i);
    projection[i] = guest::LoadFloat(base, address + kProjection + 4 * i);
  }
  float out[16];
  for (int r = 0; r < 4; r++) {
    for (int c = 0; c < 4; c++) {
      out[r * 4 + c] = view[r * 4 + 0] * projection[0 * 4 + c] +
                       view[r * 4 + 1] * projection[1 * 4 + c] +
                       view[r * 4 + 2] * projection[2 * 4 + c] +
                       view[r * 4 + 3] * projection[3 * 4 + c];
    }
  }
  for (int i = 0; i < 16; i++) {
    guest::StoreFloat(base, address + kViewProjection + 4 * i, out[i]);
  }
}

// The debug camera's near plane: kDebugNear where the projection's is
// farther (a perspective one; the game's depth is reversed or not). True if
// it changed the projection.
bool DebugCameraNear(uint8_t* base, uint32_t address) {
  const float a = guest::LoadFloat(base, address + kProjectionP22);
  const float b = guest::LoadFloat(base, address + kProjectionP32);
  const float at_0 = a != 0.0f ? -b / a : 0.0f, at_1 = a != 1.0f ? b / (1.0f - a) : 0.0f;
  const bool perspective = guest::LoadFloat(base, address + kProjectionP23) == 1.0f &&
                           guest::LoadFloat(base, address + kProjectionP33) == 0.0f &&
                           std::isfinite(at_0) && std::isfinite(at_1) && at_0 > 0.0f &&
                           at_1 > 0.0f && at_0 != at_1;
  if (!perspective) {
    return false;
  }
  const bool reversed = at_1 < at_0;
  const float near_plane = reversed ? at_1 : at_0, far_plane = reversed ? at_0 : at_1;
  if (near_plane <= kDebugNear * 1.001f || far_plane <= kDebugNear) {
    return false;
  }
  const float near_depth = reversed ? 1.0f : 0.0f, far_depth = 1.0f - near_depth;
  const float p32 = (near_depth - far_depth) / (1.0f / kDebugNear - 1.0f / far_plane);
  guest::StoreFloat(base, address + kProjectionP32, p32);
  guest::StoreFloat(base, address + kProjectionP22, far_depth - p32 / far_plane);
  return true;
}

void MainCameraFov(uint8_t* base, uint32_t address) {
  if (address != kMainCamera) {
    return;
  }
  float p00 = guest::LoadFloat(base, address + kProjectionP00);
  float p11 = guest::LoadFloat(base, address + kProjectionP11);
  bool was_applied = g_main_fov.applied;
  if (g_main_fov.applied && (p00 != g_main_fov.applied_p00 || p11 != g_main_fov.applied_p11)) {
    g_main_fov.applied = false;  // the game wrote the projection since
  }
  if (!g_main_fov.applied) {
    if (!(std::isfinite(p00) && std::isfinite(p11) && p00 > 0 && p11 > 0)) {
      return;
    }
    g_main_fov.game_p00 = p00;
    g_main_fov.game_p11 = p11;
    g_main_fov.game_p22 = guest::LoadFloat(base, address + kProjectionP22);
    g_main_fov.game_p32 = guest::LoadFloat(base, address + kProjectionP32);
  }
  // The debug camera's field of view while it holds this pass.
  float degrees = float(SBX_GET(camera_fov));
  if (renderer::debug_camera::Active() && address == g_debug_pass) {
    degrees = renderer::debug_camera::Current().fov;
  }
  // Below 16:9 the menus and the parking area are drawn 16:9, letterboxed
  // (renderer/passes*.cpp, boxed): no change there.
  float aspect = renderer::Renderer_FrameAspect();
  if (aspect < 1.0f && !GameMessages_InRace()) {
    aspect = 1.0f;
  }
  float new_p00 = g_main_fov.game_p00;
  float new_p11 = g_main_fov.game_p11;
  const bool fov = degrees >= 10.0f && degrees <= 170.0f;
  if (fov || aspect != 1.0f) {
    if (fov) {
      float target_p11 = 1.0f / std::tan(degrees * kPi / 360.0f);
      float scale = target_p11 / g_main_fov.game_p11;
      new_p00 = g_main_fov.game_p00 * scale;
      new_p11 = g_main_fov.game_p11 * scale;
    }
    new_p00 /= aspect;
    g_main_fov.applied = true;
    g_main_fov.applied_p00 = new_p00;
    g_main_fov.applied_p11 = new_p11;
  } else {
    g_main_fov.applied = false;
  }
  if (new_p00 != p00 || new_p11 != p11) {
    guest::StoreFloat(base, address + kProjectionP00, new_p00);
    guest::StoreFloat(base, address + kProjectionP11, new_p11);
  }
  // Above 16:9: the near plane closer by the aspect
  // squared, as the wider view's sides reach nearer things it would cut.
  float new_p22 = g_main_fov.game_p22, new_p32 = g_main_fov.game_p32;
  const float a = g_main_fov.game_p22, b = g_main_fov.game_p32;
  // The view distances where the depth is 0 and 1.
  const float at_0 = a != 0.0f ? -b / a : 0.0f, at_1 = a != 1.0f ? b / (1.0f - a) : 0.0f;
  const bool perspective = guest::LoadFloat(base, address + kProjectionP23) == 1.0f &&
                           guest::LoadFloat(base, address + kProjectionP33) == 0.0f &&
                           std::isfinite(at_0) && std::isfinite(at_1) && at_0 > 0.0f &&
                           at_1 > 0.0f && at_0 != at_1;
  if (g_main_fov.applied && aspect > 1.0f && perspective) {
    const bool reversed = at_1 < at_0;
    const float near_plane = reversed ? at_1 : at_0, far_plane = reversed ? at_0 : at_1;
    const float near_depth = reversed ? 1.0f : 0.0f, far_depth = 1.0f - near_depth;
    const float closer = near_plane / (aspect * aspect);
    new_p32 = (near_depth - far_depth) / (1.0f / closer - 1.0f / far_plane);
    new_p22 = far_depth - new_p32 / far_plane;
  }
  if (perspective && (new_p22 != guest::LoadFloat(base, address + kProjectionP22) ||
                      new_p32 != guest::LoadFloat(base, address + kProjectionP32))) {
    guest::StoreFloat(base, address + kProjectionP22, new_p22);
    guest::StoreFloat(base, address + kProjectionP32, new_p32);
  }
  if (was_applied || g_main_fov.applied) {
    RebuildViewProjection(base, address);
  }
}

// A spin matrix that only turns about x (a race's wheels; the garage's and
// the parking area's also lean or toe theirs).
bool TurnsAboutX(const float* m) {
  constexpr float kEpsilon = 1e-4f;
  static constexpr int kZeros[] = {1, 2, 3, 4, 7, 8, 11, 12, 13, 14};
  for (int i : kZeros) {
    if (std::fabs(m[i]) > kEpsilon) {
      return false;
    }
  }
  return std::fabs(m[0] - 1.0f) <= kEpsilon && std::fabs(m[15] - 1.0f) <= kEpsilon;
}

// A wheel's spin: its angle about x moved the shorter way round.
void BlendSpin(const float* a, const float* b, float t, float* out) {
  if (!TurnsAboutX(a) || !TurnsAboutX(b)) {
    Blend(a, b, t, out);
    return;
  }
  const float from = std::atan2(a[6], a[5]);
  const float step = std::remainder(std::atan2(b[6], b[5]) - from, 2.0f * kPi);
  const float angle = from + step * t;
  const float c = std::cos(angle), s = std::sin(angle);
  std::copy(a, a + 16, out);
  out[5] = c;
  out[6] = s;
  out[9] = -s;
  out[10] = c;
}

// The wheels' matrices between two ticks. Exactly `a` at 0.
void BlendWheels(const float* a, const float* b, float t, float* out) {
  for (int k = 0; k < 4; k++) {
    const float* mount_a = a + 16 * k;
    const float* mount_b = b + 16 * k;
    const float* spin_a = a + kWheelSpins + 16 * k;
    const float* spin_b = b + kWheelSpins + 16 * k;
    Blend(mount_a, mount_b, t, out + 16 * k);
    if (t <= 0.0f || std::memcmp(spin_a, spin_b, 16 * sizeof(float)) == 0) {
      std::copy(spin_a, spin_a + 16, out + kWheelSpins + 16 * k);
    } else {
      BlendSpin(spin_a, spin_b, t, out + kWheelSpins + 16 * k);
    }
  }
}

// The wheels are blended this tick: on, and no camera cut.
bool BlendsWheels(uint64_t tick) {
  return WheelsEnabled() && g_view_cut_tick != tick &&
         !(SBX_GET(subtick_camera_cuts) && g_game_cut_tick == tick);
}

}  // namespace

void CarTransforms_Record(uint8_t* base, uint32_t car) {
  if (!CarsEnabled() || GameMessages_IsRenderOnlyPass()) {
    return;
  }
  uint64_t tick = GetFramePacer().TicksReleased();
  auto [it, fresh] = g_poses.try_emplace(car);
  Pose& pose = it->second;
  if (pose.tick == tick) {
    return;  // already recorded this tick (another view's draw, or before the blend)
  }
  float now[16];
  float wheels[kWheelFloats];
  ReadFloats(base, car + kWorldMatrix, now, 16);
  ReadFloats(base, car + kWheelMatrices, wheels, kWheelFloats);
  TakePose(pose, fresh, tick, now, wheels);
}

std::vector<CarTransformRestore> CarTransforms_BlendAll(uint8_t* base) {
  std::vector<CarTransformRestore> restores;
  if (!CarsEnabled()) {
    return restores;
  }
  uint64_t tick = GetFramePacer().TicksReleased();
  if (!GameMessages_IsRenderOnlyPass()) {
    // Cars whose matrix already moved on hold the new pose: record it now.
    for (auto& [car, pose] : g_poses) {
      if (pose.tick + 1 != tick) {
        continue;
      }
      float now[16];
      float wheels[kWheelFloats];
      ReadFloats(base, car + kWorldMatrix, now, 16);
      ReadFloats(base, car + kWheelMatrices, wheels, kWheelFloats);
      if (std::memcmp(now, pose.cur, sizeof(now)) != 0 ||
          std::memcmp(wheels, pose.wheels_cur, sizeof(wheels)) != 0) {
        TakePose(pose, false, tick, now, wheels);
      }
    }
  }
  float t = Progress();
  const bool wheels = BlendsWheels(tick);
  restores.reserve(g_poses.size());
  for (const auto& [car, pose] : g_poses) {
    if (pose.tick != tick) {
      continue;  // not recorded this tick: stale, or not yet moved on
    }
    CarTransformRestore& restore = restores.emplace_back();
    restore.address = car + kWorldMatrix;
    restore.body = true;
    ReadFloats(base, restore.address, restore.saved, 16);
    Blend(pose.prev, pose.cur, t, restore.written);
    WriteFloats(base, restore.address, restore.written, 16);
    if (wheels) {
      restore.wheels = true;
      ReadFloats(base, car + kWheelMatrices, restore.wheels_saved, kWheelFloats);
      BlendWheels(pose.wheels_prev, pose.wheels_cur, t, restore.wheels_written);
      WriteFloats(base, car + kWheelMatrices, restore.wheels_written, kWheelFloats);
    }
  }
  return restores;
}

CarTransformRestore CarTransforms_DrawBegin(uint8_t* base, uint32_t car) {
  CarTransformRestore restore;
  if (!CarsEnabled()) {
    return restore;
  }
  auto it = g_poses.find(car);
  if (it == g_poses.end() || it->second.tick != GetFramePacer().TicksReleased()) {
    return restore;
  }
  const Pose& pose = it->second;
  const float t = Progress();
  float blended[16];
  Blend(pose.prev, pose.cur, t, blended);
  float now[16];
  ReadFloats(base, car + kWorldMatrix, now, 16);
  if (std::memcmp(now, blended, sizeof(now)) != 0) {
    restore.body = true;
    std::copy(now, now + 16, restore.saved);
    std::copy(blended, blended + 16, restore.written);
    WriteFloats(base, car + kWorldMatrix, blended, 16);
  }  // else already blended before Race::DrawStep
  if (BlendsWheels(GetFramePacer().TicksReleased())) {
    BlendWheels(pose.wheels_prev, pose.wheels_cur, t, restore.wheels_written);
    ReadFloats(base, car + kWheelMatrices, restore.wheels_saved, kWheelFloats);
    if (std::memcmp(restore.wheels_saved, restore.wheels_written, sizeof(restore.wheels_saved)) != 0) {
      restore.wheels = true;
      WriteFloats(base, car + kWheelMatrices, restore.wheels_written, kWheelFloats);
    }
  }
  if (restore.body || restore.wheels) {
    restore.address = car + kWorldMatrix;
  }
  return restore;
}

namespace {
// Puts back what the blend replaced, each part only if it still holds the
// blend (otherwise the game wrote a new pose during the draw: keep it).
void Restore(uint8_t* base, const CarTransformRestore& restore) {
  if (restore.address == 0) {
    return;
  }
  if (restore.body) {
    float now[16];
    ReadFloats(base, restore.address, now, 16);
    if (std::memcmp(now, restore.written, sizeof(now)) == 0) {
      WriteFloats(base, restore.address, restore.saved, 16);
    }
  }
  if (restore.wheels) {
    const uint32_t wheels = restore.address - kWorldMatrix + kWheelMatrices;
    float now[kWheelFloats];
    ReadFloats(base, wheels, now, kWheelFloats);
    if (std::memcmp(now, restore.wheels_written, sizeof(now)) == 0) {
      WriteFloats(base, wheels, restore.wheels_saved, kWheelFloats);
    }
  }
}
}  // namespace

void CarTransforms_DrawEnd(uint8_t* base, const CarTransformRestore& restore) {
  Restore(base, restore);
}

void CarTransforms_RestoreAll(uint8_t* base, const std::vector<CarTransformRestore>& restores) {
  for (const CarTransformRestore& restore : restores) {
    Restore(base, restore);
  }
}

void CarTransforms_EndFrame(uint8_t* base) {
  for (auto& [address, camera] : g_cameras) {
    if (!camera.held) {
      continue;
    }
    camera.held = false;
    float now[kCameraFloats];
    ReadFloats(base, address + kCameraState, now, kCameraFloats);
    if (std::memcmp(now, camera.blend, sizeof(now)) == 0) {
      WriteFloats(base, address + kCameraState, camera.raw, kCameraFloats);
    }
  }
}

void CarTransforms_RebuildCamera(guest::Guest& g) {
  if (!CameraEnabled() || !GameMessages_IsRenderOnlyPass()) {
    return;
  }
  std::vector<uint32_t> passes;
  for (const auto& [address, camera] : g_cameras) {
    if (camera.updated_before_draw) {
      passes.push_back(address);
    }
  }
  for (uint32_t address : passes) {
    // Through the wrapper below: built from the blend.
    subtick::CameraPassUpdate(g, guest::At<game::CameraPass>(address));
  }
}

void CarTransforms_DrawStepBegin() {
  g_in_draw_step = true;
}

void CarTransforms_DrawStepEnd() {
  g_in_draw_step = false;
}

bool CarTransforms_HoldsFrameCamera(uint8_t* base, uint32_t address) {
  if (!CameraEnabled()) {
    return false;
  }
  auto it = g_cameras.find(address);
  if (it == g_cameras.end()) {
    return false;
  }
  const Camera& camera = it->second;
  if (!camera.held || camera.counted_pass != GameMessages_PassNumber()) {
    return false;
  }
  float now[kCameraFloats];
  ReadFloats(base, address + kCameraState, now, kCameraFloats);
  return std::memcmp(now, camera.blend, sizeof(now)) == 0;
}

void CarTransforms_MenuStageBegin() {
  g_in_menu_stage = true;
}

void CarTransforms_MenuSceneBegin() {
  g_menu_scene_depth++;
}

void CarTransforms_MenuSceneEnd() {
  g_menu_scene_depth = std::max(g_menu_scene_depth - 1, 0);
}

uint32_t CarTransforms_MenuSceneCamera() {
  if (g_menu_scene_cameras.empty() || g_menu_scene_pass != GameMessages_PassNumber()) {
    return 0;
  }
  for (uint32_t address : g_menu_scene_cameras) {
    if (address == kCameraPasses) {
      return address;
    }
  }
  return g_menu_scene_cameras.front();
}

void CarTransforms_MenuStageEnd() {
  g_in_menu_stage = false;
}

bool CarTransforms_CameraEnabled() {
  return CameraEnabled();
}

void CarTransforms_CameraBegin(uint8_t* base, uint32_t address) {
  CameraBegin(base, address);
}

uint64_t CarTransforms_CameraCutSerial() {
  return g_view_cuts;
}

bool CarTransforms_CameraCutThisTick() {
  const uint64_t tick = GetFramePacer().TicksReleased();
  return g_view_cut_tick == tick || g_game_cut_tick == tick;
}

void CarTransforms_GameCameraCut(const char* reason) {
  g_game_cuts++;
  g_game_cut_reason = reason;
  g_game_cut_tick = GetFramePacer().TicksReleased();
}

void CarTransforms_CameraFov(uint8_t* base, uint32_t address) {
  MainCameraFov(base, address);
}

bool CarTransforms_DebugCameraStart(uint8_t* base, uint32_t address,
                                    renderer::debug_camera::Pose& pose) {
  if (address == 0) {
    return false;
  }
  float state[kCameraFloats];
  ReadFloats(base, address + kCameraState, state, kCameraFloats);
  // The screen's right: the view's first column (row vectors).
  const float right[3] = {guest::LoadFloat(base, address + kView),
                          guest::LoadFloat(base, address + kView + 16),
                          guest::LoadFloat(base, address + kView + 32)};
  const float p11 = guest::LoadFloat(base, address + kProjectionP11);
  if (!std::isfinite(p11) || p11 <= 0.0f) {
    return false;
  }
  for (int i = 0; i < 3; i++) {
    pose.eye[i] = state[i];
    pose.forward[i] = state[4 + i] - state[i];
    pose.up[i] = state[8 + i];
    pose.right[i] = right[i];
  }
  pose.fov = 2.0f * std::atan(1.0f / p11) * 180.0f / kPi;
  float up_column = 0.0f, forward_column = 0.0f;
  for (int i = 0; i < 3; i++) {
    up_column += guest::LoadFloat(base, address + kView + 16 * i + 4) * pose.up[i];
    forward_column += guest::LoadFloat(base, address + kView + 16 * i + 8) * pose.forward[i];
  }
  g_debug_up_sign = up_column < 0.0f ? -1.0f : 1.0f;
  g_debug_forward_sign = forward_column < 0.0f ? -1.0f : 1.0f;
  g_debug_saved_p22 = guest::LoadFloat(base, address + kProjectionP22);
  g_debug_saved_p32 = guest::LoadFloat(base, address + kProjectionP32);
  std::copy(state, state + kCameraFloats, g_debug_saved);
  g_debug_pass = address;
  return true;
}

void CarTransforms_DebugCameraStop(uint8_t* base) {
  if (g_debug_pass) {
    WriteFloats(base, g_debug_pass + kCameraState, g_debug_saved, kCameraFloats);
    guest::StoreFloat(base, g_debug_pass + kProjectionP22, g_debug_saved_p22);
    guest::StoreFloat(base, g_debug_pass + kProjectionP32, g_debug_saved_p32);
    if (g_debug_pass == kMainCamera) {
      g_main_fov.game_p22 = g_debug_saved_p22;  // --camera_fov's kept values too
      g_main_fov.game_p32 = g_debug_saved_p32;
    }
    RebuildViewProjection(base, g_debug_pass);
  }
  g_debug_pass = 0;
}

void CarTransforms_DebugCameraBeforeUpdate(uint8_t* base, uint32_t address) {
  if (renderer::debug_camera::Active() && address == g_debug_pass) {
    WriteDebugPose(base, address);
  }
}

void CarTransforms_DebugCameraAfterUpdate(uint8_t* base, uint32_t address) {
  if (!renderer::debug_camera::Active() || address != g_debug_pass) {
    return;
  }
  const renderer::debug_camera::Pose& pose = renderer::debug_camera::Current();
  const bool nearer = DebugCameraNear(base, address);
  float eye[3];
  ReadFloats(base, address + kCameraState, eye, 3);
  if (std::memcmp(eye, pose.eye, sizeof(eye)) == 0) {
    if (nearer) {
      RebuildViewProjection(base, address);
    }
    return;  // built from ours
  }
  // The update wrote its own eye: the view built here from the pose, with the
  // game's axis signs (row vectors: the axes are columns, the eye's
  // projections negated in the last row), and the view-projection after it.
  if (!g_debug_logged_rebuild) {
    g_debug_logged_rebuild = true;
    SBX_LOG_INFO("debug camera: pass {:08X} took its own eye; its view is set after the update",
                 address);
  }
  float forward[3], up[3];
  for (int i = 0; i < 3; i++) {
    forward[i] = pose.forward[i] * g_debug_forward_sign;
    up[i] = pose.up[i] * g_debug_up_sign;
  }
  const float* axes[3] = {pose.right, up, forward};
  for (int column = 0; column < 3; column++) {
    float along_eye = 0.0f;
    for (int row = 0; row < 3; row++) {
      guest::StoreFloat(base, address + kView + 16 * row + 4 * column, axes[column][row]);
      along_eye += axes[column][row] * pose.eye[row];
    }
    guest::StoreFloat(base, address + kView + 48 + 4 * column, -along_eye);
  }
  for (int row = 0; row < 3; row++) {
    guest::StoreFloat(base, address + kView + 16 * row + 12, 0.0f);
  }
  guest::StoreFloat(base, address + kView + 60, 1.0f);
  RebuildViewProjection(base, address);
}

void CarTransforms_ViewCut() {
  g_view_cuts++;
}

float CarTransforms_Progress() {
  return Progress();
}

void CarTransforms_TickCars(std::vector<TickCar>& out) {
  out.clear();
  if (!CarsEnabled()) {
    return;
  }
  const uint64_t tick = GetFramePacer().TicksReleased();
  for (const auto& [car, pose] : g_poses) {
    if (pose.tick != tick) {
      continue;
    }
    TickCar& entry = out.emplace_back();
    entry.car = car;
    std::copy(pose.prev, pose.prev + 16, entry.pose[0]);
    std::copy(pose.cur, pose.cur + 16, entry.pose[1]);
  }
}

bool CarTransforms_CameraEnds(PPCContext& ctx, uint8_t* base, uint32_t address, TickCamera& out) {
  out = {};
  if (address == 0) {
    return false;
  }
  out.pass = address;
  auto read = [&](int end) {
    ReadFloats(base, address + kView, out.view[end], 16);
    ReadFloats(base, address + kProjection, out.projection[end], 16);
    ReadFloats(base, address + kViewProjection, out.view_projection[end], 16);
  };
  auto it = g_cameras.find(address);
  const bool blended = CameraEnabled() && it != g_cameras.end() && it->second.held &&
                       it->second.held_call >= 0 &&
                       it->second.held_call < int(it->second.poses.size()) &&
                       !(renderer::debug_camera::Active() && address == g_debug_pass);
  if (!blended) {
    // Not blended this frame: the same camera at both ends.
    read(0);
    std::copy(out.view[0], out.view[0] + 16, out.view[1]);
    std::copy(out.projection[0], out.projection[0] + 16, out.projection[1]);
    std::copy(out.view_projection[0], out.view_projection[0] + 16, out.view_projection[1]);
    out.valid = true;
    return true;
  }
  const CameraPose& pose = it->second.poses[it->second.held_call];
  // The pass built again from each end's values, then put back as it was.
  uint8_t saved[kCameraPassSize];
  std::memcpy(saved, base + address, kCameraPassSize);
  const uint64_t r3 = ctx.r3.u64;
  const uint64_t lr = ctx.lr;
  for (int end = 0; end < 2; end++) {
    WriteFloats(base, address + kCameraState, end == 0 ? pose.prev : pose.cur, kCameraFloats);
    ctx.r3.u64 = address;
    {
      guest::Guest g(ctx, base);
      game::CameraPassUpdate(g, guest::At<game::CameraPass>(address));
    }
    MainCameraFov(base, address);
    read(end);
  }
  ctx.r3.u64 = r3;
  ctx.lr = lr;
  std::memcpy(base + address, saved, kCameraPassSize);
  out.valid = true;
  return true;
}

void TickTags_BlendPose(const float* a, const float* b, float t, float* out) {
  Blend(a, b, t, out);
}

}  // namespace subtick

// CameraPass::Update (sub_820A3B98).
void subtick::CameraPassUpdate(guest::Guest& g, game::CameraPass* pass_object) {
  uint8_t* base = g.base;
  const uint32_t pass = guest::AddressOf(pass_object);
  CarTransforms_DebugCameraBeforeUpdate(base, pass);  // the debug camera's pose
  if (CarTransforms_CameraEnabled()) {
    CarTransforms_CameraBegin(base, pass);
  }
  game::CameraPassUpdate(g, pass_object);  // Our C++
  CarTransforms_CameraFov(base, pass);  // after the game's update
  CarTransforms_DebugCameraAfterUpdate(base, pass);
  if (g_menu_scene_depth > 0) {
    NoteMenuSceneCamera(pass);
  }
}

extern "C" GUEST_FUNC(sub_820A3B98) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  subtick::CameraPassUpdate(g, guest::At<game::CameraPass>(ctx.r3.u32));
}

// Recorder::RecordObject (sub_8257ACD0): `object` (the model) isn't read; the
// log names the caller by lr.
uint32_t subtick::RecordObject(guest::Guest& g, uint32_t object, uint32_t view_projection,
                               uint32_t world) {
  uint8_t* base = g.base;
  PPCContext& ctx = g.ctx;
  if (SBX_GET(log_record_matrix)) {
    static std::set<uint32_t> seen;
    uint32_t matrix = view_projection;
    if (seen.size() < 40 && seen.insert(matrix).second) {
      int pass = -1;
      uint32_t offset = matrix - 0x826AA8E0u;
      if (matrix >= 0x826AA8E0u && offset < 21 * 592 && offset % 592 == 0x90) {
        pass = int(offset / 592);
      }
      SBX_LOG_INFO("record matrix {:08X} (camera pass {}, from {:08X}): row0 {} {} {} {}",
                   matrix, pass, uint32_t(ctx.lr), guest::LoadFloat(base, matrix),
                   guest::LoadFloat(base, matrix + 4), guest::LoadFloat(base, matrix + 8),
                   guest::LoadFloat(base, matrix + 12));
    }
  }
  // Tick replay: a car's object, by the view-projection it's recorded with
  // (read first: it may sit in the caller's frame).
  float values[16];
  const bool note = subtick::TickReplay_Mode() != subtick::TickReplayMode::kOff && view_projection != 0;
  if (note) {
    for (int i = 0; i < 16; i++) {
      values[i] = guest::LoadFloat(base, view_projection + 4u * uint32_t(i));
    }
  }
  const uint32_t recorded = game::RecorderRecordObject(g, view_projection, world);
  if (note) {
    subtick::TickTags_NoteObject(recorded, values);
  }
  return recorded;
}

extern "C" GUEST_FUNC(sub_8257ACD0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = subtick::RecordObject(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}
