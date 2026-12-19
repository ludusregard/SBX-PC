// SBX's input (--sbx_input): SDL gamepads and the keyboard (--mnk_mode)
// answering the game's three input calls (XamInputGetState, XamInputSetState,
// XamInputGetCapabilities) without ReXGlue's input system. Same mappings,
// thresholds and rumble as the SDK's SDL and keyboard drivers, the same
// player slots (each pad keeps the first free slot it found; the keyboard
// plays as player 1 with the first pad).
//
// Off (the default until compared), the SDK's input system answers.

#pragma once

#include <cstdint>

namespace input {

// XINPUT_GAMEPAD, XINPUT_STATE and XINPUT_CAPABILITIES in host order.
struct Gamepad {
  uint16_t buttons = 0;
  uint8_t left_trigger = 0;
  uint8_t right_trigger = 0;
  int16_t thumb_lx = 0;
  int16_t thumb_ly = 0;
  int16_t thumb_rx = 0;
  int16_t thumb_ry = 0;
};

struct State {
  uint32_t packet_number = 0;
  Gamepad gamepad;
};

struct Capabilities {
  uint8_t type = 0;
  uint8_t sub_type = 0;
  uint16_t flags = 0;
  Gamepad gamepad;
  uint16_t left_motor_speed = 0;
  uint16_t right_motor_speed = 0;
};

// The calls' results.
constexpr uint32_t kSuccess = 0;
constexpr uint32_t kBadArguments = 0xA0;
constexpr uint32_t kDeviceNotConnected = 0x48F;
constexpr uint32_t kFunctionFailed = 0x65B;

// Button bits.
constexpr uint16_t kDpadUp = 0x0001;
constexpr uint16_t kDpadDown = 0x0002;
constexpr uint16_t kDpadLeft = 0x0004;
constexpr uint16_t kDpadRight = 0x0008;
constexpr uint16_t kStart = 0x0010;
constexpr uint16_t kBack = 0x0020;
constexpr uint16_t kLeftThumb = 0x0040;
constexpr uint16_t kRightThumb = 0x0080;
constexpr uint16_t kLeftShoulder = 0x0100;
constexpr uint16_t kRightShoulder = 0x0200;
constexpr uint16_t kGuide = 0x0400;
constexpr uint16_t kA = 0x1000;
constexpr uint16_t kB = 0x2000;
constexpr uint16_t kX = 0x4000;
constexpr uint16_t kY = 0x8000;

// Main thread, at start-up (SbxApp::OnPostSetup): reads --sbx_input and, when
// on, opens SDL's gamepads and starts taking the events.
void Start();

// --sbx_input as read at start-up.
bool Enabled();

// The three calls as the game makes them: `user` 0-3 (0xFF or the any-user
// flag means player 1), `flags` the device type asked for (0 or the gamepad's
// 1). A null `state` only asks whether the player has a pad.
uint32_t GetState(uint32_t user, uint32_t flags, State* state);
uint32_t GetCapabilities(uint32_t user, uint32_t flags, Capabilities* capabilities);
uint32_t SetVibration(uint32_t user, uint16_t left_motor_speed, uint16_t right_motor_speed);

// While a system dialog is open (system/system_ui.h) GetState reads neutral,
// and then until everything is let go. The dialogs read player 1's pads here
// (no keyboard); false when there's none (or --sbx_input is off).
bool ReadForSystem(Gamepad* gamepad);

// Main thread: the overlay's panels or a system dialog take the mouse and
// keyboard. While open, mouse look lets go of the pointer and the keys and
// mouse read neutral for the game; closing lets the next read take it back.
void SetOverlayOpen(bool open);

}  // namespace input
