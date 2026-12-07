// The renderer's window, made on the main thread and shared by the back
// ends, and the resolution scale the game's frame is drawn at.

#pragma once

#include "renderer/gpu/gpu.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <future>
#include <string>
#include <vector>

namespace renderer {

// The game's own frame size (the 3D view is 1024x576 inside it).
constexpr uint32_t kDefaultWidth = 1280, kDefaultHeight = 720;

// Created on the main thread: SDL's window calls belong there and the SDK
// runs SDL's event loop on it.
struct WindowSetup {
  SDL_WindowFlags flags = 0;  // the back end's (SDL_WINDOW_VULKAN)
  // Main thread, once the window exists (Vulkan: instance and surface);
  // returns an error, or empty.
  std::function<std::string(SDL_Window*)> on_created;
  SDL_Window* window = nullptr;
  gpu::Extent2D display{};  // its screen's size in pixels
  float density = 1.0f;     // pixels per unit of the desktop's
  std::string error;
  std::promise<void> done;
};

// Waits 10 s at most. False, with the error logged, if it can't.
bool CreateWindowOnMainThread(WindowSetup& setup);

// Runs `work` on the main thread; with `wait`, waits for it (10 s at most).
// False, logged, if it couldn't be queued or didn't run in time.
bool RunOnMainThread(std::function<void()> work, bool wait);
// Main thread: the window to --width and --height (WindowSize), outside
// fullscreen.
void ApplyWindowSize(SDL_Window* window);
// Main thread: the window spanning the displays (--span_displays), or on
// --display, in or out of fullscreen, then ApplyWindowSize. `moved`: put it
// on its display whatever its place now.
void PlaceWindow(SDL_Window* window, bool moved);
void ApplyWindowMode(SDL_Window* window);  // PlaceWindow, where it is
// Main thread: the displays read again (at start, on a display event).
void RefreshDisplays();
// False on Wayland (windows can't place themselves): --span_displays is off.
bool SpanningSupported();
// Each display's name and size, as --display numbers them from 1. Any thread.
std::vector<std::string> DisplayNames();

// --span_displays: the displays in a row with --display, in the window's
// pixels. None when off.
struct SpanLayout {
  struct Segment {
    uint32_t x = 0, width = 0;
  };
  std::vector<Segment> segments;  // left to right
  int main = 0;                   // --display's
  SDL_Rect area{};                // desktop units
  gpu::Extent2D pixels{};
  uint32_t bezel = 0;  // --bezel_width, at each seam
  bool Spanning() const { return !segments.empty(); }
  // With the bezels: what the frame is shaped for.
  gpu::Extent2D Virtual() const;
};
SpanLayout CurrentSpan();

// --display_angle (experimental): spanning, the displays beside --display
// turned toward the viewer by that much each (a display two away by twice
// it). The frame is one planar wide view from the eye in front of the
// chosen display's middle; each display's part is drawn again from it
// (Passes::ApplyDisplayAngle), so the picture lines up across the seams.
// Coordinates in the chosen display's pixels: x across from its middle, z
// away from the eye, which is `eye` from it (the frame's projection: half
// its height times P11).
struct AngledDisplay {
  float origin[2] = {};     // the inner edge (the seam nearer the chosen display): x, z
  float direction[2] = {};  // outward along the display: x, z
  uint32_t x = 0, width = 0;  // its part of the window, in the window's pixels
  bool left = false;          // left of the chosen display: x runs inward
};
struct AngledLayout {
  std::vector<AngledDisplay> displays;  // the chosen display included
  float eye = 0.0f;
  float half_width = 0.0f;  // the planar view's half width that covers them (to 6:1)
  float height = 0.0f;      // the planar view's height (the chosen display's)
  bool On() const { return !displays.empty(); }
};
// None when not spanning or flat. `window`: the swapchain's size; `p11`: the
// projection's vertical scale (0: the one the frame was last shaped for).
AngledLayout CurrentAngledLayout(gpu::Extent2D window, float p11);
// The 3D view's vertical projection scale, from the last frame with a camera
// (the frame's shape for angled displays). Any thread.
void NoteViewProjectionScale(float p11);
// The frame (`source`) into the swapchain (`target`): one blit, or with
// --bezel_width one per display with what's behind the bezels left out.
// `bars`: the target needs clearing first.
std::vector<gpu::TextureBlit> PresentBlits(gpu::Extent2D source, gpu::Extent2D target,
                                           bool& bars);
// The swapchain's size once the window settles: its screen in fullscreen,
// else WindowSize. Any thread.
gpu::Extent2D TargetPixels();

// The window's size from --width and --height (one alone keeps 16:9).
gpu::Extent2D WindowSize();

// The frame's shape and size (--aspect_ratio), from the swapchain's size
// `pixels`. The game draws a 16:9 frame (1280x720); at another aspect the
// frame is wider (or, below 16:9, taller) in the guest's pixels: 1280 x
// `aspect` wide at 21:9, 720 / `aspect` tall at 4:3. The 3D view and what's
// made from it fill it; the HUD and the screens keep 16:9 in its middle.
struct FrameShape {
  float scale = 1.0f;   // host pixels per guest pixel, on the frame's short side
  float aspect = 1.0f;  // the frame's aspect over 16:9 (1: the game's own)
  float hud_center = 0.5f;  // the HUD's 16:9 box's middle, across the frame (0-1)
  // The frame in the guest's pixels (1280x720 at 16:9).
  float guest_width() const { return kDefaultWidth * std::max(aspect, 1.0f); }
  float guest_height() const { return kDefaultHeight * std::max(1.0f / aspect, 1.0f); }
};
FrameShape ComputeFrameShape(gpu::Extent2D pixels);

// The aspect over 16:9 the renderer started with (1 before it starts), for
// the game's projection. Any thread.
float FrameAspect();

// --vsync, read each frame: off (may tear); fast (mailbox, no tearing);
// double, triple (FIFO with 2 or 3 buffers: double has less latency, triple
// avoids halving the rate when a frame is late); adaptive (FIFO relaxed).
enum class VSync { kOff, kFast, kDouble, kTriple, kAdaptive };
VSync VSyncMode();
const char* VSyncName(VSync mode);
uint32_t VSyncBuffers(VSync mode);
// Hz; 60 if it can't be had.
float RefreshRate(SDL_Window* window);

// Render thread: whether the window's pixel size changed since the last
// call (Wayland never reports the swapchain out of date).
bool TakeWindowResized();

// Where a frame of `source`'s shape goes in `target`: as large as fits,
// centered. Returns the start; `end` is set to the end.
gpu::Offset3D FitOffsets(gpu::Extent2D source, gpu::Extent2D target, gpu::Offset3D& end);

}  // namespace renderer
