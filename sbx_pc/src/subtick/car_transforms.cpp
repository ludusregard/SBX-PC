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
// (camera_cuts.cpp) aren't blended.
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
// Wheel spin and steering still change once a tick. See docs/functions.md.

#include "subtick/car_transforms.h"

#include "base/settings.h"
#include "renderer/debug_camera.h"
#include "renderer/renderer.h"
#include "hooks/native_calls.h"
#include "subtick/frame_pacer.h"
#include "subtick/game_messages.h"

#include <fmt/format.h>
#include <rex/logging.h>
#include "base/log.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

SBX_SETTING_DECLARE(bool, subtick);

SBX_SETTING_BOOL(log_record_matrix, false, "Logging", "Debugging",
                 "First 40 view-projections the recorder uses.");
SBX_SETTING_BOOL(subtick_camera_cuts, true, "Graphics", "Game/Frame Rate",
                 "No camera blending across the game's camera switches.");
SBX_SETTING_BOOL(log_camera_cuts, false, "Logging", "Game", "Camera cuts and camera passes.");
SBX_SETTING_INT(camera_fov, 0, "Graphics", "Game/Camera",
                "Vertical FOV in degrees (10-170). 0: game default.");

namespace subtick {

namespace {

constexpr uint32_t kWorldMatrix = 16;  // car+16
// A move between ticks above this is a cut (not blended).
constexpr float kCut = 8.0f;

constexpr uint32_t kCameraState = 400;  // eye, target, up, roll
constexpr int kCameraFloats = 13;       // eye xyzw, target xyzw, up xyzw, roll
constexpr int kMaxCameraCalls = 16;     // per camera per pass

struct Pose {
  float prev[16] = {};
  float cur[16] = {};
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
                      ? fmt::format(" {}", offset / kCameraPassSize)
                      : fmt::format(" {:08X}", camera);
      }
      if (g_logged_menu_scene_cameras.size() < 16 &&
          g_logged_menu_scene_cameras.insert(passes).second) {
        SBX_REXLOG_INFO_IF(log_camera_cuts,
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

bool CameraEnabled() {
  return SBX_GET(subtick) && (GameMessages_InRace() || g_in_menu_stage);
}

// The frame's progress through the tick, fixed for the whole pass.
float Progress() {
  return std::clamp(GetFramePacer().FrameProgress(), 0.0f, 1.0f);
}

void TakePose(Pose& pose, bool fresh, uint64_t tick, const float* now) {
  bool consecutive = !fresh && pose.tick + 1 == tick;
  bool cut = consecutive && Distance3(now + 12, pose.cur + 12) > kCut;
  if (consecutive && !cut) {
    std::copy(pose.cur, pose.cur + 16, pose.prev);
  } else {
    std::copy(now, now + 16, pose.prev);  // no blending across a gap or a cut
  }
  std::copy(now, now + 16, pose.cur);
  pose.tick = tick;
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
    const bool cut = consecutive && game_cut;
    if (cut && (address == kCameraPasses || g_in_menu_stage)) {
      g_view_cuts++;
      g_view_cut_tick = tick;
    }
    if (cut && SBX_GET(log_camera_cuts) && g_logged_cuts < kMaxLoggedCuts) {
      g_logged_cuts++;
      REXLOG_INFO("camera cut, pass {:08X} call {}, tick {}: {}", address, call, tick,
                  g_game_cut_reason);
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
  // (renderer/passes.cpp, boxed): no change there.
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
  ReadFloats(base, car + kWorldMatrix, now, 16);
  TakePose(pose, fresh, tick, now);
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
      ReadFloats(base, car + kWorldMatrix, now, 16);
      if (std::memcmp(now, pose.cur, sizeof(now)) != 0) {
        TakePose(pose, false, tick, now);
      }
    }
  }
  float t = Progress();
  restores.reserve(g_poses.size());
  for (const auto& [car, pose] : g_poses) {
    if (pose.tick != tick) {
      continue;  // not recorded this tick: stale, or not yet moved on
    }
    CarTransformRestore restore;
    restore.address = car + kWorldMatrix;
    ReadFloats(base, restore.address, restore.saved, 16);
    Blend(pose.prev, pose.cur, t, restore.written);
    WriteFloats(base, restore.address, restore.written, 16);
    restores.push_back(restore);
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
  float blended[16];
  Blend(pose.prev, pose.cur, Progress(), blended);
  float now[16];
  ReadFloats(base, car + kWorldMatrix, now, 16);
  if (std::memcmp(now, blended, sizeof(now)) == 0) {
    return restore;  // already blended before Race::DrawStep
  }
  restore.address = car + kWorldMatrix;
  std::copy(now, now + 16, restore.saved);
  std::copy(blended, blended + 16, restore.written);
  WriteFloats(base, restore.address, blended, 16);
  return restore;
}

void CarTransforms_DrawEnd(uint8_t* base, const CarTransformRestore& restore) {
  if (restore.address == 0) {
    return;
  }
  float now[16];
  ReadFloats(base, restore.address, now, 16);
  if (std::memcmp(now, restore.written, sizeof(now)) == 0) {
    WriteFloats(base, restore.address, restore.saved, 16);
  }
}

void CarTransforms_RestoreAll(uint8_t* base, const std::vector<CarTransformRestore>& restores) {
  for (const CarTransformRestore& restore : restores) {
    float now[16];
    ReadFloats(base, restore.address, now, 16);
    if (std::memcmp(now, restore.written, sizeof(now)) == 0) {
      WriteFloats(base, restore.address, restore.saved, 16);
    }  // otherwise the game wrote a new pose during the draw: keep it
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

void CarTransforms_RebuildCamera(PPCContext& ctx, uint8_t* base) {
  if (!CameraEnabled() || !GameMessages_IsRenderOnlyPass()) {
    return;
  }
  std::vector<uint32_t> passes;
  for (const auto& [address, camera] : g_cameras) {
    if (camera.updated_before_draw) {
      passes.push_back(address);
    }
  }
  uint64_t r3 = ctx.r3.u64;
  uint64_t lr = ctx.lr;
  for (uint32_t address : passes) {
    ctx.r3.u64 = address;
    sub_820A3B98(ctx, base);  // through the wrapper below: built from the blend
  }
  ctx.r3.u64 = r3;
  ctx.lr = lr;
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

}  // namespace subtick

// CameraPass::Update (sub_820A3B98): r3 = the camera pass.
extern "C" REX_FUNC(sub_820A3B98) {
  REX_FUNC_PROLOGUE();
  const uint32_t pass = ctx.r3.u32;
  subtick::CarTransforms_DebugCameraBeforeUpdate(base, pass);  // the debug camera's pose
  if (subtick::CarTransforms_CameraEnabled()) {
    subtick::CarTransforms_CameraBegin(base, pass);
  }
  hooks::NativeCameras_PassUpdate(ctx, base);  // Our C++ (--native_cameras)
  subtick::CarTransforms_CameraFov(base, pass);  // after the game's update
  subtick::CarTransforms_DebugCameraAfterUpdate(base, pass);
  if (subtick::g_menu_scene_depth > 0) {
    subtick::NoteMenuSceneCamera(pass);
  }
}

// Recorder::RecordObject (sub_8257ACD0): r4 = the object's view-projection.
extern "C" REX_FUNC(sub_8257ACD0) {
  REX_FUNC_PROLOGUE();
  if (SBX_GET(log_record_matrix)) {
    static std::set<uint32_t> seen;
    uint32_t matrix = ctx.r4.u32;
    if (seen.size() < 40 && seen.insert(matrix).second) {
      int pass = -1;
      uint32_t offset = matrix - 0x826AA8E0u;
      if (matrix >= 0x826AA8E0u && offset < 21 * 592 && offset % 592 == 0x90) {
        pass = int(offset / 592);
      }
      REXLOG_INFO("record matrix {:08X} (camera pass {}, from {:08X}): row0 {} {} {} {}",
                  matrix, pass, uint32_t(ctx.lr), guest::LoadFloat(base, matrix),
                  guest::LoadFloat(base, matrix + 4), guest::LoadFloat(base, matrix + 8),
                  guest::LoadFloat(base, matrix + 12));
    }
  }
  hooks::NativeSceneryLists_RecordObject(ctx, base);  // Our C++ (--native_scenery_lists)
}
