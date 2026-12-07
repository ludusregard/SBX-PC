#include "renderer/debug_camera.h"

#include "renderer/overlay.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>

namespace renderer::debug_camera {
namespace {

using Clock = std::chrono::steady_clock;

constexpr float kSpeed = 8.0f;          // meters a second
constexpr float kFast = 5.0f, kSlow = 0.2f;
constexpr float kMouseDegrees = 0.15f;  // per pixel
constexpr float kStickDegrees = 120.0f;  // a second, full tilt
constexpr float kRollDegrees = 45.0f;    // a second
constexpr float kFovStep = 2.0f;         // degrees a wheel notch
constexpr float kFovSpeed = 30.0f;       // degrees a second on the D-pad
constexpr float kDeadZone = 0.2f;
constexpr float kRadians = 3.14159265f / 180.0f;

std::atomic<bool> g_active{false};
std::atomic<bool> g_hud_hidden{false};
std::atomic<bool> g_toggle{false};

// Main thread.
Pose g_pose;
float g_world_up[3] = {0, 1, 0};
float g_handed = 1.0f;  // the game's right against up x forward
float g_roll = 0.0f;    // radians
Clock::time_point g_last{};
// Mouse look and wheel since the last Update (the event watch's).
std::mutex g_input_mutex;
float g_look[2] = {};
float g_wheel = 0.0f;
bool g_looking = false;
SDL_Gamepad* g_pad = nullptr;

void Normalize(float v[3]) {
  const float length = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  if (length > 1e-6f) {
    v[0] /= length;
    v[1] /= length;
    v[2] /= length;
  }
}

void Cross(const float a[3], const float b[3], float out[3]) {
  out[0] = a[1] * b[2] - a[2] * b[1];
  out[1] = a[2] * b[0] - a[0] * b[2];
  out[2] = a[0] * b[1] - a[1] * b[0];
}

float Dot(const float a[3], const float b[3]) {
  return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

// The screen's right for `forward` around the world's up.
void RightOf(const float forward[3], float out[3]) {
  Cross(g_world_up, forward, out);
  Normalize(out);
  for (int i = 0; i < 3; i++) {
    out[i] *= g_handed;
  }
}

// `v` turned by `angle` radians toward `toward` (both unit, perpendicular).
void Turn(float v[3], const float toward[3], float angle) {
  for (int i = 0; i < 3; i++) {
    v[i] = v[i] * std::cos(angle) + toward[i] * std::sin(angle);
  }
  Normalize(v);
}

float Stick(SDL_GamepadAxis axis) {
  if (!g_pad) {
    return 0.0f;
  }
  const float value = float(SDL_GetGamepadAxis(g_pad, axis)) / 32767.0f;
  return std::abs(value) < kDeadZone ? 0.0f
                                     : std::copysign((std::abs(value) - kDeadZone) / (1.0f - kDeadZone),
                                                     value);
}

bool Button(SDL_GamepadButton button) {
  return g_pad && SDL_GetGamepadButton(g_pad, button);
}

void OpenPad() {
  if (g_pad && SDL_GamepadConnected(g_pad)) {
    return;
  }
  g_pad = nullptr;
  int count = 0;
  if (SDL_JoystickID* pads = SDL_GetGamepads(&count)) {
    if (count > 0) {
      g_pad = SDL_OpenGamepad(pads[0]);
    }
    SDL_free(pads);
  }
}

}  // namespace

void OnEvent(const SDL_Event& event, SDL_WindowID our_window) {
  if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat &&
      event.key.windowID == our_window) {
    if (event.key.key == SDLK_F6) {
      RequestToggle();
      return;
    }
    if (event.key.key == SDLK_H && g_active.load() && !overlay::PanelsShown()) {
      g_hud_hidden = !g_hud_hidden.load();
      return;
    }
  }
  if (!g_active.load() || overlay::PanelsShown()) {
    return;
  }
  std::lock_guard lock(g_input_mutex);
  if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && event.button.button == SDL_BUTTON_RIGHT) {
    g_looking = true;
  } else if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.button == SDL_BUTTON_RIGHT) {
    g_looking = false;
  } else if (event.type == SDL_EVENT_MOUSE_MOTION && g_looking) {
    g_look[0] += event.motion.xrel;
    g_look[1] += event.motion.yrel;
  } else if (event.type == SDL_EVENT_MOUSE_WHEEL) {
    g_wheel += event.wheel.y;
  }
}

void RequestToggle() {
  g_toggle = true;
}

bool Active() {
  return g_active.load(std::memory_order_relaxed);
}

bool HudHidden() {
  return g_active.load(std::memory_order_relaxed) && g_hud_hidden.load(std::memory_order_relaxed);
}

bool TakeToggle() {
  return g_toggle.exchange(false);
}

void Start(const Pose& game) {
  g_pose = game;
  Normalize(g_pose.forward);
  // The world's up: the game camera's up without its roll toward the side.
  std::copy(game.up, game.up + 3, g_world_up);
  const float along_right = Dot(g_world_up, game.right);
  for (int i = 0; i < 3; i++) {
    g_world_up[i] -= game.right[i] * along_right;
  }
  Normalize(g_world_up);
  float right[3];
  Cross(g_world_up, g_pose.forward, right);
  g_handed = Dot(right, game.right) < 0.0f ? -1.0f : 1.0f;
  RightOf(g_pose.forward, g_pose.right);
  std::copy(g_world_up, g_world_up + 3, g_pose.up);
  g_pose.fov = std::clamp(game.fov, 10.0f, 120.0f);
  g_roll = 0.0f;
  g_last = Clock::now();
  {
    std::lock_guard lock(g_input_mutex);
    g_look[0] = g_look[1] = 0.0f;
    g_wheel = 0.0f;
    g_looking = false;
  }
  OpenPad();
  g_hud_hidden = false;
  g_active = true;
  overlay::Notify("Debug camera: game paused (F6 to go back)");
}

void Stop() {
  g_active = false;
  g_hud_hidden = false;
}

void Update() {
  const Clock::time_point now = Clock::now();
  const float dt = std::min(std::chrono::duration<float>(now - g_last).count(), 0.1f);
  g_last = now;
  float look[2], wheel;
  {
    std::lock_guard lock(g_input_mutex);
    look[0] = g_look[0];
    look[1] = g_look[1];
    wheel = g_wheel;
    g_look[0] = g_look[1] = g_wheel = 0.0f;
  }
  OpenPad();
  const bool typing = overlay::PanelsShown();
  const bool* keys = typing ? nullptr : SDL_GetKeyboardState(nullptr);
  auto key = [&](SDL_Scancode code) { return keys && keys[code]; };
  // Looking: the mouse (pixels) and the right stick, yaw about the world's up.
  float yaw = look[0] * kMouseDegrees * kRadians +
              Stick(SDL_GAMEPAD_AXIS_RIGHTX) * kStickDegrees * kRadians * dt;
  float pitch = -look[1] * kMouseDegrees * kRadians -
                Stick(SDL_GAMEPAD_AXIS_RIGHTY) * kStickDegrees * kRadians * dt;
  if (yaw != 0.0f) {
    float right[3];
    RightOf(g_pose.forward, right);
    Turn(g_pose.forward, right, yaw);
  }
  if (pitch != 0.0f) {
    // Kept short of straight up or down.
    const float now_pitch = std::asin(std::clamp(Dot(g_pose.forward, g_world_up), -1.0f, 1.0f));
    const float limit = 85.0f * kRadians;
    pitch = std::clamp(now_pitch + pitch, -limit, limit) - now_pitch;
    float right[3], up[3];
    RightOf(g_pose.forward, right);
    Cross(g_pose.forward, right, up);
    Normalize(up);
    if (Dot(up, g_world_up) < 0.0f) {
      for (float& c : up) c = -c;
    }
    Turn(g_pose.forward, up, pitch);
  }
  if (key(SDL_SCANCODE_Z)) g_roll -= kRollDegrees * kRadians * dt;
  if (key(SDL_SCANCODE_C)) g_roll += kRollDegrees * kRadians * dt;
  // Moving: along the view, its right and the world's up.
  float speed = kSpeed;
  if (key(SDL_SCANCODE_LSHIFT) || key(SDL_SCANCODE_RSHIFT)) speed *= kFast;
  if (key(SDL_SCANCODE_LCTRL) || key(SDL_SCANCODE_RCTRL)) speed *= kSlow;
  if (g_pad) {
    const float fast = float(SDL_GetGamepadAxis(g_pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)) / 32767.0f;
    const float slow = float(SDL_GetGamepadAxis(g_pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER)) / 32767.0f;
    speed *= 1.0f + (kFast - 1.0f) * std::max(fast, 0.0f);
    speed *= 1.0f - (1.0f - kSlow) * std::max(slow, 0.0f);
  }
  float ahead = -Stick(SDL_GAMEPAD_AXIS_LEFTY), side = Stick(SDL_GAMEPAD_AXIS_LEFTX), rise = 0.0f;
  if (key(SDL_SCANCODE_W)) ahead += 1.0f;
  if (key(SDL_SCANCODE_S)) ahead -= 1.0f;
  if (key(SDL_SCANCODE_D)) side += 1.0f;
  if (key(SDL_SCANCODE_A)) side -= 1.0f;
  if (key(SDL_SCANCODE_E) || Button(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)) rise += 1.0f;
  if (key(SDL_SCANCODE_Q) || Button(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER)) rise -= 1.0f;
  float right[3];
  RightOf(g_pose.forward, right);
  for (int i = 0; i < 3; i++) {
    g_pose.eye[i] +=
        (g_pose.forward[i] * ahead + right[i] * side + g_world_up[i] * rise) * speed * dt;
  }
  // The field of view: the wheel and the D-pad.
  g_pose.fov -= wheel * kFovStep;
  if (Button(SDL_GAMEPAD_BUTTON_DPAD_UP)) g_pose.fov -= kFovSpeed * dt;
  if (Button(SDL_GAMEPAD_BUTTON_DPAD_DOWN)) g_pose.fov += kFovSpeed * dt;
  g_pose.fov = std::clamp(g_pose.fov, 10.0f, 120.0f);
  // Up and right with the roll.
  float up[3];
  Cross(g_pose.forward, right, up);
  Normalize(up);
  if (Dot(up, g_world_up) < 0.0f) {
    for (float& c : up) c = -c;
  }
  for (int i = 0; i < 3; i++) {
    g_pose.up[i] = up[i] * std::cos(g_roll) + right[i] * std::sin(g_roll);
    g_pose.right[i] = right[i] * std::cos(g_roll) - up[i] * std::sin(g_roll);
  }
}

const Pose& Current() {
  return g_pose;
}

}  // namespace renderer::debug_camera
