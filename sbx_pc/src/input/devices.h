// What input/pads.cpp and input/keyboard.cpp share.

#pragma once

#include "input/pads.h"

#include <SDL3/SDL_events.h>

namespace input::detail {

// XInput's published dead zone and trigger threshold: a pad past them is in a
// player's hands (it answers the player's capabilities).
constexpr int32_t kThumbDeadzone = 7849;
constexpr uint8_t kTriggerThreshold = 30;

bool IsNeutral(const Gamepad& gamepad);

// Buttons OR'd, triggers the larger, each stick axis the one further out,
// the newer packet number.
void MergeInto(State& into, const State& from);

// The keyboard and mouse as a pad (--mnk_mode); it plays as player 1.
bool KeyboardOn();

// From the SDL event watch, on the thread that adds the event.
void OnKeyboardEvent(const SDL_Event& event);

// The pad the keys make now; counts a packet every read.
void ReadKeyboard(State& state);

// Player 1 read with the keyboard off: mouse look lets go of the pointer.
void KeyboardOff();

void KeyboardCapabilities(Capabilities& capabilities);

}  // namespace input::detail
