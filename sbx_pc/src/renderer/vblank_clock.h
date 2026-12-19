// The display's refresh times for frame pacing (--vblank_pacing): a thread
// waits for each vertical blank of the window's display and hands the
// pacer a steady estimate of when it came (FramePacer::NoteVblank). Windows
// only (the display driver's vertical blank event); elsewhere nothing is
// noted and the pacer keeps its own clock. docs/renderer.md, "Frame pacing".

#pragma once

struct SDL_Window;

namespace renderer::vblank_clock {

// Render thread, now and then: the window whose display to follow and its
// refresh rate in Hz. The thread starts with the first call that `wanted`
// it and runs from then on.
void Follow(SDL_Window* window, float refresh_hz, bool wanted);

}  // namespace renderer::vblank_clock
