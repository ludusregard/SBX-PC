// The title screen's and the boot splash's entry points (title_screen.cpp).

#pragma once

#include "game/guest_types.h"

namespace game {

// Splash::Run: `started` the step's animation-started word. Called from the
// intro movie's wrapper (src/hooks/intro_movie.cpp).
void SplashRun(guest::Guest& g, guest::u32_be* started);

// TitleScreen::Update (its dispatcher and screen aren't read). Called from
// src/hooks/title_screen.cpp's wrapper.
void TitleScreenUpdate(guest::Guest& g);

}  // namespace game
