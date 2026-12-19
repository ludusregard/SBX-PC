// The window's own keys (--pc_hotkeys): F11 or Alt+Enter toggles fullscreen,
// Ctrl+Q quits. Modifiers must match exactly; the keyboard controls don't see
// these presses.

#pragma once

#include "base/settings.h"

#include <SDL3/SDL_events.h>

SBX_SETTING_DECLARE(bool, pc_hotkeys);  // input/keyboard.cpp

namespace input {

enum class Hotkey { kNone, kFullscreen, kQuit };

inline Hotkey WindowHotkey(const SDL_KeyboardEvent& key) {
  if (!SBX_GET(pc_hotkeys)) {
    return Hotkey::kNone;
  }
  const SDL_Keymod mods = key.mod & (SDL_KMOD_CTRL | SDL_KMOD_SHIFT | SDL_KMOD_ALT | SDL_KMOD_GUI);
  const bool only_alt = mods != 0 && (mods & ~SDL_KMOD_ALT) == 0;
  const bool only_ctrl = mods != 0 && (mods & ~SDL_KMOD_CTRL) == 0;
  if ((key.key == SDLK_F11 && mods == 0) ||
      ((key.key == SDLK_RETURN || key.key == SDLK_KP_ENTER) && only_alt)) {
    return Hotkey::kFullscreen;
  }
  if (key.key == SDLK_Q && only_ctrl) {
    return Hotkey::kQuit;
  }
  return Hotkey::kNone;
}

}  // namespace input
