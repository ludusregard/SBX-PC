// The intro movie, played before the title screen over a frozen front end,
// and skipping the boot splash.

#pragma once

#include <cstdint>
#include <filesystem>

namespace guest {
struct Guest;
}

namespace hooks {

// Splash::Run (sub_8221EC18): `step` the splash step; with --skip_splash
// handed over at once.
void SplashRun(guest::Guest& g, uint32_t step);

// Start-up (app/main.cpp).
void IntroMovie_Setup(const std::filesystem::path& data_root);

// Main thread, from UiMovies::Open and UiMovie::Play/PlayNamed. The title
// screen's movie starting the first time starts the intro.
void IntroMovie_OnUiMovieOpened(uint32_t key, uint32_t file);
void IntroMovie_OnUiMovieStarted(uint32_t key);

// Main thread, each main-loop pass.
void IntroMovie_OnPass();

// While the intro plays, then until the button that skipped it is let go.
bool IntroMovie_HoldsGame();

// Render thread, before the front buffer's resolve: draws over render target 0.
void IntroMovie_Draw(uint8_t* base, uint32_t device);

// Audio thread: the game's frames aren't taken while the front end is frozen.
bool IntroMovie_HoldsGameAudio();

}  // namespace hooks
