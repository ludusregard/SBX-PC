// The keyboard and mouse as player 1's pad (--mnk_mode), for SBX's input
// (pads.h): the same binds, names and rules as ReXGlue's keyboard driver.
//
// A bind is a comma-separated list of keys, each with optional Shift+, Ctrl+
// and Alt+ in front; the modifiers must match exactly, so "Up" and
// "Shift+Up" can share the arrow keys. Keys are by position (scancode), as
// the SDK's are.

#include "base/log.h"
#include "base/settings.h"
#include "input/devices.h"
#include "input/hotkeys.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <iterator>
#include <mutex>
#include <string_view>
#include <vector>

// The names and places ReXGlue's cvars had; base/log_sdk.cpp hands them on to
// the SDK, whose input system reads them while --sbx_input is off.
SBX_SETTING_BOOL(mnk_mode, false, "ReXGlue", "Input", "Enable keyboard/mouse controller emulation");
SBX_SETTING_BOOL(pc_hotkeys, true, "Graphics", "Window", "F11 or Alt+Enter: fullscreen. Ctrl+Q: quit.");
SBX_SETTING_BOOL(mnk_mouse, false, "ReXGlue", "Input",
                 "Use the mouse for the right stick. Off means the right stick comes from the "
                 "keybind_rstick_* keys only");
SBX_SETTING_DOUBLE(mnk_sensitivity, 1.0, "ReXGlue", "Input", "Mouse sensitivity for right stick");

#define SBX_KEYBIND(name, keys, description) \
  SBX_SETTING_STRING(keybind_##name, keys, "ReXGlue", "Input/Keybinds/Controller", description)
SBX_KEYBIND(a, "Semicolon,Space", "A button");
SBX_KEYBIND(b, "Quote,Backspace", "B button");
SBX_KEYBIND(x, "L", "X button");
SBX_KEYBIND(y, "P", "Y button");
SBX_KEYBIND(left_trigger, "Q,I", "Left trigger");
SBX_KEYBIND(right_trigger, "E,O", "Right trigger");
SBX_KEYBIND(left_shoulder, "1", "Left shoulder");
SBX_KEYBIND(right_shoulder, "3", "Right shoulder");
SBX_KEYBIND(lstick_up, "W", "Left stick up");
SBX_KEYBIND(lstick_down, "S", "Left stick down");
SBX_KEYBIND(lstick_left, "A", "Left stick left");
SBX_KEYBIND(lstick_right, "D", "Left stick right");
SBX_KEYBIND(lstick_press, "F", "Left stick press");
SBX_KEYBIND(rstick_up, "Up", "Right stick up");
SBX_KEYBIND(rstick_down, "Down", "Right stick down");
SBX_KEYBIND(rstick_left, "Left", "Right stick left");
SBX_KEYBIND(rstick_right, "Right", "Right stick right");
SBX_KEYBIND(rstick_press, "K", "Right stick press");
SBX_KEYBIND(dpad_up, "Shift+Up", "D-pad up");
SBX_KEYBIND(dpad_down, "Shift+Down", "D-pad down");
SBX_KEYBIND(dpad_left, "Shift+Left", "D-pad left");
SBX_KEYBIND(dpad_right, "Shift+Right", "D-pad right");
SBX_KEYBIND(back, "Z,Tab", "Back button");
SBX_KEYBIND(start, "X,Return", "Start button");
SBX_KEYBIND(guide, "", "Guide button");
#undef SBX_KEYBIND

namespace input::detail {

namespace {

// A key as the binds name it: up to two scancodes (Return is either Enter),
// or a mouse button.
struct Key {
  SDL_Scancode first = SDL_SCANCODE_UNKNOWN;
  SDL_Scancode second = SDL_SCANCODE_UNKNOWN;
  uint8_t mouse_button = 0;  // SDL_BUTTON_LEFT, _MIDDLE or _RIGHT
};

struct KeyName {
  std::string_view name;
  Key key;
};

// The SDK's names (rex::ui::ParseVirtualKey) and the keys they stand for.
constexpr KeyName kKeyNames[] = {
    {"F1", {SDL_SCANCODE_F1}},   {"F2", {SDL_SCANCODE_F2}},   {"F3", {SDL_SCANCODE_F3}},
    {"F4", {SDL_SCANCODE_F4}},   {"F5", {SDL_SCANCODE_F5}},   {"F6", {SDL_SCANCODE_F6}},
    {"F7", {SDL_SCANCODE_F7}},   {"F8", {SDL_SCANCODE_F8}},   {"F9", {SDL_SCANCODE_F9}},
    {"F10", {SDL_SCANCODE_F10}}, {"F11", {SDL_SCANCODE_F11}}, {"F12", {SDL_SCANCODE_F12}},
    {"F13", {SDL_SCANCODE_F13}}, {"F14", {SDL_SCANCODE_F14}}, {"F15", {SDL_SCANCODE_F15}},
    {"F16", {SDL_SCANCODE_F16}}, {"F17", {SDL_SCANCODE_F17}}, {"F18", {SDL_SCANCODE_F18}},
    {"F19", {SDL_SCANCODE_F19}}, {"F20", {SDL_SCANCODE_F20}}, {"F21", {SDL_SCANCODE_F21}},
    {"F22", {SDL_SCANCODE_F22}}, {"F23", {SDL_SCANCODE_F23}}, {"F24", {SDL_SCANCODE_F24}},
    {"A", {SDL_SCANCODE_A}},     {"B", {SDL_SCANCODE_B}},     {"C", {SDL_SCANCODE_C}},
    {"D", {SDL_SCANCODE_D}},     {"E", {SDL_SCANCODE_E}},     {"F", {SDL_SCANCODE_F}},
    {"G", {SDL_SCANCODE_G}},     {"H", {SDL_SCANCODE_H}},     {"I", {SDL_SCANCODE_I}},
    {"J", {SDL_SCANCODE_J}},     {"K", {SDL_SCANCODE_K}},     {"L", {SDL_SCANCODE_L}},
    {"M", {SDL_SCANCODE_M}},     {"N", {SDL_SCANCODE_N}},     {"O", {SDL_SCANCODE_O}},
    {"P", {SDL_SCANCODE_P}},     {"Q", {SDL_SCANCODE_Q}},     {"R", {SDL_SCANCODE_R}},
    {"S", {SDL_SCANCODE_S}},     {"T", {SDL_SCANCODE_T}},     {"U", {SDL_SCANCODE_U}},
    {"V", {SDL_SCANCODE_V}},     {"W", {SDL_SCANCODE_W}},     {"X", {SDL_SCANCODE_X}},
    {"Y", {SDL_SCANCODE_Y}},     {"Z", {SDL_SCANCODE_Z}},     {"0", {SDL_SCANCODE_0}},
    {"1", {SDL_SCANCODE_1}},     {"2", {SDL_SCANCODE_2}},     {"3", {SDL_SCANCODE_3}},
    {"4", {SDL_SCANCODE_4}},     {"5", {SDL_SCANCODE_5}},     {"6", {SDL_SCANCODE_6}},
    {"7", {SDL_SCANCODE_7}},     {"8", {SDL_SCANCODE_8}},     {"9", {SDL_SCANCODE_9}},
    {"Backtick", {SDL_SCANCODE_GRAVE}},
    {"Minus", {SDL_SCANCODE_MINUS}},
    {"Plus", {SDL_SCANCODE_EQUALS}},
    {"Comma", {SDL_SCANCODE_COMMA}},
    {"Period", {SDL_SCANCODE_PERIOD}},
    {"Semicolon", {SDL_SCANCODE_SEMICOLON}},
    {"Slash", {SDL_SCANCODE_SLASH}},
    {"Backslash", {SDL_SCANCODE_BACKSLASH}},
    {"LBracket", {SDL_SCANCODE_LEFTBRACKET}},
    {"RBracket", {SDL_SCANCODE_RIGHTBRACKET}},
    {"Quote", {SDL_SCANCODE_APOSTROPHE}},
    {"Escape", {SDL_SCANCODE_ESCAPE}},
    {"Return", {SDL_SCANCODE_RETURN, SDL_SCANCODE_KP_ENTER}},
    {"Space", {SDL_SCANCODE_SPACE}},
    {"Tab", {SDL_SCANCODE_TAB}},
    {"Backspace", {SDL_SCANCODE_BACKSPACE}},
    {"Delete", {SDL_SCANCODE_DELETE}},
    {"Insert", {SDL_SCANCODE_INSERT}},
    {"Home", {SDL_SCANCODE_HOME}},
    {"End", {SDL_SCANCODE_END}},
    {"PageUp", {SDL_SCANCODE_PAGEUP}},
    {"PageDown", {SDL_SCANCODE_PAGEDOWN}},
    {"Left", {SDL_SCANCODE_LEFT}},
    {"Right", {SDL_SCANCODE_RIGHT}},
    {"Up", {SDL_SCANCODE_UP}},
    {"Down", {SDL_SCANCODE_DOWN}},
    {"Shift", {SDL_SCANCODE_LSHIFT, SDL_SCANCODE_RSHIFT}},
    {"Control", {SDL_SCANCODE_LCTRL, SDL_SCANCODE_RCTRL}},
    {"Alt", {SDL_SCANCODE_LALT, SDL_SCANCODE_RALT}},
    {"Numpad0", {SDL_SCANCODE_KP_0}},
    {"Numpad1", {SDL_SCANCODE_KP_1}},
    {"Numpad2", {SDL_SCANCODE_KP_2}},
    {"Numpad3", {SDL_SCANCODE_KP_3}},
    {"Numpad4", {SDL_SCANCODE_KP_4}},
    {"Numpad5", {SDL_SCANCODE_KP_5}},
    {"Numpad6", {SDL_SCANCODE_KP_6}},
    {"Numpad7", {SDL_SCANCODE_KP_7}},
    {"Numpad8", {SDL_SCANCODE_KP_8}},
    {"Numpad9", {SDL_SCANCODE_KP_9}},
    {"NumpadEnter", {SDL_SCANCODE_RETURN, SDL_SCANCODE_KP_ENTER}},
    {"NumpadPlus", {SDL_SCANCODE_KP_PLUS}},
    {"NumpadMinus", {SDL_SCANCODE_KP_MINUS}},
    {"NumpadStar", {SDL_SCANCODE_KP_MULTIPLY}},
    {"NumpadSlash", {SDL_SCANCODE_KP_DIVIDE}},
    {"PrintScreen", {SDL_SCANCODE_PRINTSCREEN}},
    {"Pause", {SDL_SCANCODE_PAUSE}},
    {"CapsLock", {SDL_SCANCODE_CAPSLOCK}},
    {"NumLock", {SDL_SCANCODE_NUMLOCKCLEAR}},
    {"ScrollLock", {SDL_SCANCODE_SCROLLLOCK}},
    {"LMB", {SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN, SDL_BUTTON_LEFT}},
    {"RMB", {SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN, SDL_BUTTON_RIGHT}},
    {"MMB", {SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN, SDL_BUTTON_MIDDLE}},
};

constexpr uint8_t kShift = 1u << 0;
constexpr uint8_t kCtrl = 1u << 1;
constexpr uint8_t kAlt = 1u << 2;

// The mouse's full-tilt step: a pixel of motion at sensitivity 1 moves the
// right stick 200 of 32,767.
constexpr double kMouseScale = 200.0;

// Keys and buttons held, the mouse's motion since the last read, and focus.
// The watch writes them on the main thread; reads take them on the game's.
std::mutex g_mutex;
bool g_keys[SDL_SCANCODE_COUNT] = {};
bool g_mouse_buttons[8] = {};
float g_mouse_dx = 0.0f;
float g_mouse_dy = 0.0f;
uint32_t g_packet = 0;
std::atomic<bool> g_focus{true};
std::atomic<SDL_WindowID> g_window{0};  // the window the keys come to

// Mouse look's hold on the pointer (relative mouse mode): asked for on the
// game's thread, done on the main thread.
std::atomic<bool> g_capture_wanted{false};
std::atomic<bool> g_capture_asked{false};
std::atomic<bool> g_capturing{false};
SDL_WindowID g_captured = 0;  // main thread
std::atomic<bool> g_overlay_open{false};  // input::SetOverlayOpen

const Key* FindKey(std::string_view name) {
  for (const KeyName& entry : kKeyNames) {
    if (entry.name == name) {
      return &entry.key;
    }
  }
  return nullptr;
}

std::string_view Trim(std::string_view text) {
  while (!text.empty() && text.front() == ' ') {
    text.remove_prefix(1);
  }
  while (!text.empty() && text.back() == ' ') {
    text.remove_suffix(1);
  }
  return text;
}

// Strips Shift+, Ctrl+ (or Control+) and Alt+ off the front.
uint8_t TakeModifiers(std::string_view& token) {
  uint8_t modifiers = 0;
  for (;;) {
    const size_t plus = token.find('+');
    if (plus == std::string_view::npos || plus == 0) {
      return modifiers;
    }
    const std::string_view head = token.substr(0, plus);
    if (head == "Shift") {
      modifiers |= kShift;
    } else if (head == "Ctrl" || head == "Control") {
      modifiers |= kCtrl;
    } else if (head == "Alt") {
      modifiers |= kAlt;
    } else {
      return modifiers;
    }
    token.remove_prefix(plus + 1);
  }
}

// g_mutex held.
bool Held(const Key& key) {
  if (key.mouse_button) {
    return g_mouse_buttons[key.mouse_button];
  }
  return (key.first != SDL_SCANCODE_UNKNOWN && g_keys[key.first]) ||
         (key.second != SDL_SCANCODE_UNKNOWN && g_keys[key.second]);
}

// g_mutex held.
uint8_t HeldModifiers() {
  uint8_t modifiers = 0;
  if (g_keys[SDL_SCANCODE_LSHIFT] || g_keys[SDL_SCANCODE_RSHIFT]) {
    modifiers |= kShift;
  }
  if (g_keys[SDL_SCANCODE_LCTRL] || g_keys[SDL_SCANCODE_RCTRL]) {
    modifiers |= kCtrl;
  }
  if (g_keys[SDL_SCANCODE_LALT] || g_keys[SDL_SCANCODE_RALT]) {
    modifiers |= kAlt;
  }
  return modifiers;
}

// g_mutex held. A bare modifier's own bind ("Shift") never fires: holding it
// makes the held modifiers differ from the bind's none, as in the SDK.
bool Pressed(const std::string& bind) {
  const uint8_t held = HeldModifiers();
  std::string_view rest(bind);
  while (!rest.empty()) {
    const size_t comma = rest.find(',');
    std::string_view token = Trim(rest.substr(0, comma));
    rest = comma == std::string_view::npos ? std::string_view() : rest.substr(comma + 1);
    if (token.empty()) {
      continue;
    }
    const uint8_t wanted = TakeModifiers(token);
    if (wanted != held) {
      continue;
    }
    if (const Key* key = FindKey(token); key && Held(*key)) {
      return true;
    }
  }
  return false;
}

void SDLCALL ApplyCapture(void*) {
  g_capture_asked = false;
  const bool wanted = g_capture_wanted.load();
  if (wanted == (g_captured != 0)) {
    return;
  }
  if (!wanted) {
    if (SDL_Window* window = SDL_GetWindowFromID(g_captured)) {
      SDL_SetWindowRelativeMouseMode(window, false);
    }
    g_captured = 0;
    g_capturing = false;
    return;
  }
  SDL_Window* window = SDL_GetWindowFromID(g_window.load());
  if (!window) {
    return;
  }
  if (!SDL_SetWindowRelativeMouseMode(window, true)) {
    SBX_LOG_WARN("input: mouse look can't take the pointer: {}", SDL_GetError());
    return;
  }
  g_captured = SDL_GetWindowID(window);
  g_capturing = true;
  std::lock_guard lock(g_mutex);
  g_mouse_dx = 0.0f;  // no jump on the first read
  g_mouse_dy = 0.0f;
}

// Mouse look holds the pointer while it's on and the window has focus.
void AskForCapture(bool wanted) {
  g_capture_wanted = wanted;
  if (wanted == g_capturing.load() || g_capture_asked.exchange(true)) {
    return;
  }
  if (!SDL_RunOnMainThread(ApplyCapture, nullptr, false)) {
    g_capture_asked = false;
  }
}

int16_t Clamp16(int32_t value) {
  return int16_t(std::clamp<int32_t>(value, INT16_MIN, INT16_MAX));
}

}  // namespace

bool KeyboardOn() {
  return SBX_GET(mnk_mode);
}

void KeyboardOff() {
  AskForCapture(false);
}

void OnKeyboardEvent(const SDL_Event& event) {
  switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: {
      const bool down = event.type == SDL_EVENT_KEY_DOWN;
      if (!KeyboardOn() || (down && !g_focus.load())) {
        return;
      }
      if (down && input::WindowHotkey(event.key) != input::Hotkey::kNone) {
        return;  // the window's (renderer/window.cpp)
      }
      g_window = event.key.windowID;
      if (event.key.scancode < SDL_SCANCODE_COUNT) {
        std::lock_guard lock(g_mutex);
        g_keys[event.key.scancode] = down;
      }
      return;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
      const bool down = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
      if (!KeyboardOn() || (down && !g_focus.load())) {
        return;
      }
      if (event.button.button < std::size(g_mouse_buttons)) {
        std::lock_guard lock(g_mutex);
        g_mouse_buttons[event.button.button] = down;
      }
      return;
    }
    case SDL_EVENT_MOUSE_MOTION: {
      if (!KeyboardOn() || !g_focus.load()) {
        return;
      }
      std::lock_guard lock(g_mutex);
      g_mouse_dx += event.motion.xrel;
      g_mouse_dy += event.motion.yrel;
      return;
    }
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
      g_window = event.window.windowID;
      g_focus = true;
      return;
    case SDL_EVENT_WINDOW_FOCUS_LOST: {
      g_focus = false;
      {
        std::lock_guard lock(g_mutex);
        std::fill(std::begin(g_keys), std::end(g_keys), false);
        std::fill(std::begin(g_mouse_buttons), std::end(g_mouse_buttons), false);
        g_mouse_dx = 0.0f;
        g_mouse_dy = 0.0f;
      }
      // The next read lets go of the pointer (SDL already stops holding it
      // for a window without focus); not from inside SDL's event watch.
      return;
    }
    default:
      return;
  }
}

void ReadKeyboard(State& state) {
  const bool mouse_look = SBX_GET(mnk_mouse);
  const bool overlay = g_overlay_open.load();
  AskForCapture(mouse_look && g_focus.load() && !overlay);
  std::lock_guard lock(g_mutex);
  state = {};
  if (overlay) {
    g_mouse_dx = 0.0f;  // the overlay's, not the game's
    g_mouse_dy = 0.0f;
  }
  if (!g_focus.load() || overlay) {
    state.packet_number = g_packet;
    return;
  }
  uint16_t buttons = 0;
  auto button = [&buttons](const std::string& bind, uint16_t bit) {
    if (Pressed(bind)) {
      buttons = uint16_t(buttons | bit);
    }
  };
  button(SBX_GET(keybind_a), kA);
  button(SBX_GET(keybind_b), kB);
  button(SBX_GET(keybind_x), kX);
  button(SBX_GET(keybind_y), kY);
  button(SBX_GET(keybind_left_shoulder), kLeftShoulder);
  button(SBX_GET(keybind_right_shoulder), kRightShoulder);
  button(SBX_GET(keybind_lstick_press), kLeftThumb);
  button(SBX_GET(keybind_rstick_press), kRightThumb);
  button(SBX_GET(keybind_back), kBack);
  button(SBX_GET(keybind_start), kStart);
  button(SBX_GET(keybind_guide), kGuide);
  button(SBX_GET(keybind_dpad_up), kDpadUp);
  button(SBX_GET(keybind_dpad_down), kDpadDown);
  button(SBX_GET(keybind_dpad_left), kDpadLeft);
  button(SBX_GET(keybind_dpad_right), kDpadRight);

  auto axis = [](const std::string& negative, const std::string& positive) {
    int32_t value = 0;
    if (Pressed(negative)) {
      value -= INT16_MAX;
    }
    if (Pressed(positive)) {
      value += INT16_MAX;
    }
    return value;
  };
  const int32_t lx = axis(SBX_GET(keybind_lstick_left), SBX_GET(keybind_lstick_right));
  const int32_t ly = axis(SBX_GET(keybind_lstick_down), SBX_GET(keybind_lstick_up));
  int32_t rx = axis(SBX_GET(keybind_rstick_left), SBX_GET(keybind_rstick_right));
  int32_t ry = axis(SBX_GET(keybind_rstick_down), SBX_GET(keybind_rstick_up));
  if (mouse_look) {
    const double sensitivity = std::clamp(SBX_GET(mnk_sensitivity), 0.01, 10.0);
    rx += int32_t(double(g_mouse_dx) * sensitivity * kMouseScale);
    ry += int32_t(double(-g_mouse_dy) * sensitivity * kMouseScale);
  }
  // Taken every read, so turning mouse look on doesn't jump by the backlog.
  g_mouse_dx = 0.0f;
  g_mouse_dy = 0.0f;

  state.packet_number = ++g_packet;
  state.gamepad.buttons = buttons;
  state.gamepad.left_trigger = Pressed(SBX_GET(keybind_left_trigger)) ? 0xFF : 0;
  state.gamepad.right_trigger = Pressed(SBX_GET(keybind_right_trigger)) ? 0xFF : 0;
  state.gamepad.thumb_lx = Clamp16(lx);
  state.gamepad.thumb_ly = Clamp16(ly);
  state.gamepad.thumb_rx = Clamp16(rx);
  state.gamepad.thumb_ry = Clamp16(ry);
}

void KeyboardCapabilities(Capabilities& capabilities) {
  capabilities = {};
  capabilities.type = 0x01;
  capabilities.sub_type = 0x01;
  capabilities.gamepad.buttons = 0xFFFF;
  capabilities.gamepad.left_trigger = 0xFF;
  capabilities.gamepad.right_trigger = 0xFF;
  capabilities.gamepad.thumb_lx = INT16_MAX;
  capabilities.gamepad.thumb_ly = INT16_MAX;
  capabilities.gamepad.thumb_rx = INT16_MAX;
  capabilities.gamepad.thumb_ry = INT16_MAX;
  capabilities.left_motor_speed = 0xFFFF;
  capabilities.right_motor_speed = 0xFFFF;
}

}  // namespace input::detail

namespace input {

void SetOverlayOpen(bool open) {
  if (detail::g_overlay_open.exchange(open) == open) {
    return;
  }
  if (open) {
    detail::g_capture_wanted = false;
    detail::ApplyCapture(nullptr);  // let go now, before the cursor shows
  }
}

}  // namespace input
