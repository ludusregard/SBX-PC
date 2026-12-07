// The debug camera (Graphics > Debug; F6, or F4's button): the game paused
// (no ticks; frames keep coming as render-only passes, subtick) and a free
// camera in the place of the frame's camera pass (the race's pass 0, the
// menus' scene camera: subtick/car_transforms.cpp). The game draws from it,
// so its culling and every draw's matrices follow. Groundwork for a photo
// mode.
//
// Keys: WASD move, Q/E down and up, the right mouse button held to look,
// Shift faster, Ctrl slower, Z/C roll, the wheel the field of view, H the HUD.
// Pad: the left stick moves, the right looks, LB/RB down and up, the
// triggers slower and faster, the D-pad up and down the field of view.

#pragma once

#include <SDL3/SDL.h>

namespace renderer::debug_camera {

// A camera in world space: the game's eye, its looking direction and up.
struct Pose {
  float eye[3] = {};
  float forward[3] = {0, 0, 1};
  float up[3] = {0, 1, 0};
  float right[3] = {1, 0, 0};  // the screen's right, as the game's view has it
  float fov = 50.0f;           // vertical, degrees
};

// Main thread (the SDL event watch): F6, H, the mouse's look and wheel.
void OnEvent(const SDL_Event& event, SDL_WindowID our_window);
// Any thread: F4's button.
void RequestToggle();

// Any thread.
bool Active();
bool HudHidden();

// Main thread, at a pass's start: a toggle asked for since the last call.
bool TakeToggle();
// Main thread: on from the game camera's pose, or off.
void Start(const Pose& game);
void Stop();
// Main thread, each pass while on: moved by the keyboard, mouse and pad.
void Update();
// Main thread.
const Pose& Current();

}  // namespace renderer::debug_camera
