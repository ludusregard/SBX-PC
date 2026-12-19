// SDL gamepads and the three input calls (pads.h).

#include "input/pads.h"

#include "base/log.h"
#include "base/settings.h"
#include "input/devices.h"
#include "system/system_ui.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

SBX_SETTING_BOOL(sbx_input, false, "Overrides", "System",
                 "SBX's input: SDL gamepads and the keyboard answer the game's input calls in "
                 "place of ReXGlue's input system.",
                 sbx::kRestart);
// The names and places ReXGlue's cvars had; base/log_sdk.cpp hands them on to
// the SDK, whose input system reads them while --sbx_input is off.
SBX_SETTING_BOOL(guide_button, false, "ReXGlue", "Input", "Enable guide button pass-through");
SBX_SETTING_STRING(hid_mappings_file, "gamecontrollerdb.txt", "ReXGlue", "Input",
                   "Path to SDL gamecontroller mappings file", sbx::kRestart);

namespace input {

namespace {

constexpr uint32_t kPlayers = 4;
constexpr uint32_t kFlagGamepad = 0x1;
constexpr uint32_t kFlagAnyUser = 1u << 30;
// SDL caps a rumble's length at its own maximum; the console's lasts until
// the game changes it, so each is asked for the longest and replaced by the
// next call.
constexpr uint32_t kRumbleMs = 0xFFFF;
// Gamepad events pile up in SDL's queue when nothing takes them.
constexpr int kFlushEvery = 64;

// The keyboard's device, after every pad.
constexpr uint64_t kKeyboardDevice = 0x4D4E4B00;

struct Pad {
  SDL_Gamepad* sdl = nullptr;
  SDL_JoystickID joystick = 0;
  uint64_t device = 0;    // never reused
  uint32_t player = 0;    // the first slot free when it was connected
  State state;
  bool changed = true;    // the first read is packet 1
};

bool g_enabled = false;

// Gamepad events as the watch saw them; taken on the next call. The watch
// takes no other lock: SDL may hold its joystick lock while it runs.
std::mutex g_event_mutex;
std::vector<SDL_Event> g_events;
std::atomic<int> g_unflushed{0};

// The pads, under g_pads_mutex (SDL is called with it held, never the reverse).
std::mutex g_pads_mutex;
std::vector<Pad> g_pads;
uint64_t g_next_device = 1;
std::array<uint64_t, kPlayers> g_active = {};  // each player's pad in hand

std::atomic<bool> g_update_asked{false};

// Under g_pads_mutex: each player's input reads neutral while a system dialog
// is open, then until everything is let go (the press that closed it isn't
// the game's).
std::array<bool, kPlayers> g_held_for_system = {};

bool SDLCALL WatchEvents(void*, SDL_Event* event) {
  const uint32_t type = event->type;
  if (type >= SDL_EVENT_JOYSTICK_AXIS_MOTION && type < SDL_EVENT_FINGER_DOWN) {
    if (++g_unflushed > kFlushEvery) {
      SDL_FlushEvents(SDL_EVENT_JOYSTICK_AXIS_MOTION, SDL_EVENT_FINGER_DOWN - 1);
      g_unflushed = 0;
    }
    std::lock_guard lock(g_event_mutex);
    g_events.push_back(*event);
    return true;
  }
  detail::OnKeyboardEvent(*event);
  return true;
}

// SDL reads the pads on the main thread as it pumps events; a read asks for
// one more there so it isn't a pump behind.
void SDLCALL UpdateOnMainThread(void*) {
  g_update_asked = false;
  SDL_UpdateGamepads();
}

void AskForUpdate() {
  if (g_update_asked.exchange(true)) {
    return;
  }
  if (!SDL_RunOnMainThread(UpdateOnMainThread, nullptr, false)) {
    g_update_asked = false;
  }
}

Pad* FindPad(SDL_JoystickID joystick) {
  for (Pad& pad : g_pads) {
    if (pad.joystick == joystick) {
      return &pad;
    }
  }
  return nullptr;
}

uint32_t FreePlayer() {
  uint32_t player = 0;
  while (std::any_of(g_pads.begin(), g_pads.end(),
                     [player](const Pad& pad) { return pad.player == player; })) {
    player++;
  }
  return player;
}

void Added(SDL_JoystickID joystick) {
  if (FindPad(joystick)) {
    return;
  }
  SDL_Gamepad* sdl = SDL_OpenGamepad(joystick);
  if (!sdl) {
    SBX_LOG_WARN("input: gamepad {} didn't open: {}", joystick, SDL_GetError());
    return;
  }
  const uint32_t player = FreePlayer();
  Pad& pad = g_pads.emplace_back();
  pad.sdl = sdl;
  pad.joystick = joystick;
  pad.device = g_next_device++;
  pad.player = player;
  SDL_SetGamepadPlayerIndex(sdl, int(g_pads.size()) - 1);
  const char* name = SDL_GetGamepadName(sdl);
  SBX_LOG_INFO("input: gamepad \"{}\" (vendor 0x{:04X}, product 0x{:04X}) connected as player {}{}",
               name ? name : "", SDL_GetGamepadVendor(sdl), SDL_GetGamepadProduct(sdl),
               pad.player + 1, pad.player < kPlayers ? "" : " (more pads than players: unused)");
}

void Removed(SDL_JoystickID joystick) {
  auto it = std::find_if(g_pads.begin(), g_pads.end(),
                         [joystick](const Pad& pad) { return pad.joystick == joystick; });
  if (it == g_pads.end()) {
    return;
  }
  for (uint64_t& active : g_active) {
    if (active == it->device) {
      active = 0;
    }
  }
  SDL_CloseGamepad(it->sdl);
  SBX_LOG_INFO("input: player {}'s gamepad disconnected", it->player + 1);
  g_pads.erase(it);
  // The lights only: each pad keeps its player.
  for (size_t i = 0; i < g_pads.size(); i++) {
    SDL_SetGamepadPlayerIndex(g_pads[i].sdl, int(i));
  }
}

void Axis(const SDL_GamepadAxisEvent& event) {
  Pad* pad = FindPad(event.which);
  if (!pad) {
    return;  // removed since the event came
  }
  Gamepad& gamepad = pad->state.gamepad;
  switch (event.axis) {
    case SDL_GAMEPAD_AXIS_LEFTX:
      gamepad.thumb_lx = event.value;
      break;
    case SDL_GAMEPAD_AXIS_LEFTY:
      gamepad.thumb_ly = int16_t(~event.value);  // up is positive
      break;
    case SDL_GAMEPAD_AXIS_RIGHTX:
      gamepad.thumb_rx = event.value;
      break;
    case SDL_GAMEPAD_AXIS_RIGHTY:
      gamepad.thumb_ry = int16_t(~event.value);
      break;
    case SDL_GAMEPAD_AXIS_LEFT_TRIGGER:
      gamepad.left_trigger = uint8_t(event.value >> 7);
      break;
    case SDL_GAMEPAD_AXIS_RIGHT_TRIGGER:
      gamepad.right_trigger = uint8_t(event.value >> 7);
      break;
    default:
      return;
  }
  pad->changed = true;
}

void Button(const SDL_GamepadButtonEvent& event) {
  // In SDL's button order. Past the standard 15: the misc button, an Elite
  // pad's paddles and a PlayStation pad's touchpad.
  static constexpr std::array<uint16_t, 21> kButtons = {
      kA,         kB,          kX,          kY,           kBack,        kGuide,
      kStart,     kLeftThumb,  kRightThumb, kLeftShoulder, kRightShoulder, kDpadUp,
      kDpadDown,  kDpadLeft,   kDpadRight,  kGuide,       kY,           kB,
      kX,         kA,          kGuide,
  };
  static_assert(SDL_GAMEPAD_BUTTON_SOUTH == 0 && SDL_GAMEPAD_BUTTON_DPAD_RIGHT == 14);
  Pad* pad = FindPad(event.which);
  if (!pad) {
    return;
  }
  if (event.button >= kButtons.size()) {
    SBX_LOG_INFO("input: unknown gamepad button {}", event.button);
    return;
  }
  const uint16_t bit = kButtons[event.button];
  uint16_t& buttons = pad->state.gamepad.buttons;
  if (event.down) {
    if (bit == kGuide && !SBX_GET(guide_button)) {
      return;
    }
    buttons = uint16_t(buttons | bit);
  } else {
    buttons = uint16_t(buttons & ~bit);
  }
  pad->changed = true;
}

// Takes the events the watch kept. g_pads_mutex held.
void TakeEvents() {
  std::vector<SDL_Event> events;
  {
    std::lock_guard lock(g_event_mutex);
    events.swap(g_events);
  }
  for (const SDL_Event& event : events) {
    switch (event.type) {
      case SDL_EVENT_GAMEPAD_ADDED:
        Added(event.gdevice.which);
        break;
      case SDL_EVENT_GAMEPAD_REMOVED:
        Removed(event.gdevice.which);
        break;
      case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        Axis(event.gaxis);
        break;
      case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
      case SDL_EVENT_GAMEPAD_BUTTON_UP:
        Button(event.gbutton);
        break;
      default:
        break;
    }
  }
}

// The player's pads (one at most: each has its own slot). g_pads_mutex held.
std::vector<Pad*> PadsOf(uint32_t player) {
  std::vector<Pad*> pads;
  for (Pad& pad : g_pads) {
    if (pad.player == player) {
      pads.push_back(&pad);
    }
  }
  return pads;
}

bool HasKeyboard(uint32_t player) {
  return player == 0 && detail::KeyboardOn();
}

void PadCapabilities(const Pad& pad, Capabilities& capabilities) {
  uint16_t flags = 0;
  SDL_Joystick* joystick = SDL_GetGamepadJoystick(pad.sdl);
  if (SDL_GetJoystickConnectionState(joystick) == SDL_JOYSTICK_CONNECTION_WIRELESS) {
    flags |= 0x0002;  // XINPUT_CAPS_WIRELESS
  }
  for (SDL_GamepadButton button :
       {SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_DPAD_UP,
        SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT,
        SDL_GAMEPAD_BUTTON_DPAD_RIGHT}) {
    if (!SDL_GamepadHasButton(pad.sdl, button)) {
      flags |= 0x0010;  // XINPUT_CAPS_NO_NAVIGATION
      break;
    }
  }
  capabilities = {};
  capabilities.type = 0x01;      // a gamepad
  capabilities.sub_type = 0x01;  // a plain gamepad
  capabilities.flags = flags;
  capabilities.gamepad.buttons = uint16_t(0xF3FF | (SBX_GET(guide_button) ? kGuide : 0));
  capabilities.gamepad.left_trigger = 0xFF;
  capabilities.gamepad.right_trigger = 0xFF;
  capabilities.gamepad.thumb_lx = -1;
  capabilities.gamepad.thumb_ly = -1;
  capabilities.gamepad.thumb_rx = -1;
  capabilities.gamepad.thumb_ry = -1;
  capabilities.left_motor_speed = 0xFFFF;
  capabilities.right_motor_speed = 0xFFFF;
}

// The import's own checks: another device type isn't there, and 0xFF or the
// any-user flag means player 1.
std::optional<uint32_t> PlayerFor(uint32_t user, uint32_t flags) {
  if ((flags & 0xFF) && (flags & kFlagGamepad) == 0) {
    return std::nullopt;
  }
  if ((user & 0xFF) == 0xFF || (flags & kFlagAnyUser)) {
    return 0;
  }
  return user;
}

}  // namespace

namespace detail {

bool IsNeutral(const Gamepad& gamepad) {
  auto past = [](int16_t axis) { return std::abs(int32_t(axis)) >= kThumbDeadzone; };
  return gamepad.buttons == 0 && gamepad.left_trigger < kTriggerThreshold &&
         gamepad.right_trigger < kTriggerThreshold && !past(gamepad.thumb_lx) &&
         !past(gamepad.thumb_ly) && !past(gamepad.thumb_rx) && !past(gamepad.thumb_ry);
}

void MergeInto(State& into, const State& from) {
  auto further = [](int16_t a, int16_t b) {
    return std::abs(int32_t(a)) >= std::abs(int32_t(b)) ? a : b;
  };
  Gamepad& a = into.gamepad;
  const Gamepad& b = from.gamepad;
  a.buttons = uint16_t(a.buttons | b.buttons);
  a.left_trigger = std::max(a.left_trigger, b.left_trigger);
  a.right_trigger = std::max(a.right_trigger, b.right_trigger);
  a.thumb_lx = further(a.thumb_lx, b.thumb_lx);
  a.thumb_ly = further(a.thumb_ly, b.thumb_ly);
  a.thumb_rx = further(a.thumb_rx, b.thumb_rx);
  a.thumb_ry = further(a.thumb_ry, b.thumb_ry);
  into.packet_number = std::max(into.packet_number, from.packet_number);
}

}  // namespace detail

void Start() {
  g_enabled = SBX_GET(sbx_input);
  if (!g_enabled) {
    return;
  }
  // Before the subsystem starts, so the pads already plugged in are seen.
  SDL_AddEventWatch(WatchEvents, nullptr);
  if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
    SBX_LOG_ERROR("input: SDL's gamepads didn't start: {}", SDL_GetError());
    return;
  }
  const std::string& mappings = SBX_GET(hid_mappings_file);
  if (!mappings.empty()) {
    std::error_code error;
    if (!std::filesystem::exists(mappings, error)) {
      SBX_LOG_WARN("input: no gamepad mappings file {}", mappings);
    } else if (int added = SDL_AddGamepadMappingsFromFile(mappings.c_str()); added < 0) {
      SBX_LOG_ERROR("input: gamepad mappings file {}: {}", mappings, SDL_GetError());
    } else {
      SBX_LOG_INFO("input: {} gamepad mappings from {}", added, mappings);
    }
  }
  SBX_LOG_INFO("input: SBX's input answers the game (SDL {}.{}.{}), keyboard {}",
               SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_MICRO_VERSION,
               detail::KeyboardOn() ? "on" : "off");
}

bool Enabled() {
  return g_enabled;
}

uint32_t GetState(uint32_t user, uint32_t flags, State* state) {
  const std::optional<uint32_t> player = PlayerFor(user, flags);
  if (!player || *player >= kPlayers) {
    return kDeviceNotConnected;
  }
  AskForUpdate();
  std::lock_guard lock(g_pads_mutex);
  TakeEvents();
  State merged;
  bool any = false;
  auto add = [&](const State& read, uint64_t device) {
    if (!detail::IsNeutral(read.gamepad)) {
      g_active[*player] = device;
    }
    if (!any) {
      merged = read;
      any = true;
    } else {
      detail::MergeInto(merged, read);
    }
  };
  for (Pad* pad : PadsOf(*player)) {
    // One packet a read however many events came, as XInput counts.
    if (pad->changed) {
      pad->state.packet_number++;
      pad->changed = false;
    }
    add(pad->state, pad->device);
  }
  if (HasKeyboard(*player)) {
    State keys;
    detail::ReadKeyboard(keys);
    add(keys, kKeyboardDevice);
  } else if (*player == 0) {
    detail::KeyboardOff();
  }
  if (!any) {
    return kDeviceNotConnected;
  }
  if (sbx::system_ui::DialogOpen()) {
    g_held_for_system[*player] = true;
  } else if (g_held_for_system[*player] && detail::IsNeutral(merged.gamepad)) {
    g_held_for_system[*player] = false;
  }
  if (g_held_for_system[*player]) {
    merged.gamepad = {};
  }
  if (state) {
    *state = merged;
  }
  return kSuccess;
}

bool ReadForSystem(Gamepad* gamepad) {
  if (!g_enabled) {
    return false;
  }
  AskForUpdate();
  std::lock_guard lock(g_pads_mutex);
  TakeEvents();
  State merged;
  bool any = false;
  for (Pad* pad : PadsOf(0)) {
    if (!any) {
      merged = pad->state;
      any = true;
    } else {
      detail::MergeInto(merged, pad->state);
    }
  }
  if (any && gamepad != nullptr) {
    *gamepad = merged.gamepad;
  }
  return any;
}

uint32_t GetCapabilities(uint32_t user, uint32_t flags, Capabilities* capabilities) {
  if (!capabilities) {
    return kBadArguments;
  }
  const std::optional<uint32_t> player = PlayerFor(user, flags);
  if (!player || *player >= kPlayers) {
    return kDeviceNotConnected;
  }
  AskForUpdate();
  std::lock_guard lock(g_pads_mutex);
  TakeEvents();
  // The device in hand, else the first: pads come before the keyboard.
  std::vector<Pad*> pads = PadsOf(*player);
  const uint64_t active = g_active[*player];
  for (Pad* pad : pads) {
    if (pad->device == active) {
      PadCapabilities(*pad, *capabilities);
      return kSuccess;
    }
  }
  if (HasKeyboard(*player) && (active == kKeyboardDevice || pads.empty())) {
    detail::KeyboardCapabilities(*capabilities);
    return kSuccess;
  }
  if (!pads.empty()) {
    PadCapabilities(*pads.front(), *capabilities);
    return kSuccess;
  }
  return kDeviceNotConnected;
}

uint32_t SetVibration(uint32_t user, uint16_t left_motor_speed, uint16_t right_motor_speed) {
  const uint32_t player = (user & 0xFF) == 0xFF ? 0 : user;
  if (player >= kPlayers) {
    return kDeviceNotConnected;
  }
  AskForUpdate();
  std::lock_guard lock(g_pads_mutex);
  TakeEvents();
  // Every pad of the player buzzes; only pads decide the answer.
  bool any_pad = false;
  bool rumbled = false;
  for (Pad* pad : PadsOf(player)) {
    any_pad = true;
    rumbled |= SDL_RumbleGamepad(pad->sdl, left_motor_speed, right_motor_speed, kRumbleMs);
  }
  if (any_pad) {
    return rumbled ? kSuccess : kFunctionFailed;
  }
  return HasKeyboard(player) ? kSuccess : kDeviceNotConnected;
}

}  // namespace input
