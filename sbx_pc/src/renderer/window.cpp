#include "renderer/window.h"

#include "renderer/app_window.h"
#include "renderer/debug_camera.h"
#include "renderer/overlay.h"
#include "renderer/renderer.h"

#include "base/log.h"
#include "base/settings.h"
#include "input/hotkeys.h"
#include "hooks/patch_loader.h"
#include "hooks/toc_xml.h"


#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>
#include <format>

SBX_SETTING_INT(width, 0, "Graphics", "Window", "0: 1280, or from height at 16:9.");
SBX_SETTING_INT(height, 0, "Graphics", "Window", "0: 720, or from width at 16:9.");
SBX_SETTING_STRING(vsync, "fast", "Graphics", "Graphics API", "");
SBX_SETTING_STRING(aspect_ratio, "auto", "Graphics", "Window",
                   "Auto: the window's. The HUD and menus stay 16:9.");
SBX_SETTING_INT(display, 0, "Graphics", "Window",
                "The display for fullscreen, and for the HUD when spanning. 0: the main one.");
SBX_SETTING_BOOL(span_displays, false, "Graphics", "Window/Displays",
                 "One borderless window across the displays beside the chosen one. Not on "
                 "Wayland: run with SDL_VIDEO_DRIVER=x11.");
SBX_SETTING_INT(bezel_width, 0, "Graphics", "Window/Displays",
                "Spanning: pixels hidden behind each seam between displays.");
SBX_SETTING_INT(display_angle, 0, "Graphics", "Window/Displays",
                "Spanning: degrees each side display turns toward you. Experimental.");
// The SDK's; ours follows it.
// The name and place ReXGlue's cvar had; base/log_sdk.cpp hands it on to the SDK.
SBX_SETTING_BOOL(fullscreen, true, "Graphics", "Window", "Start the window in fullscreen mode");
SBX_SETTING_BOOL(exclusive_fullscreen, false, "Graphics", "Window",
                 "Fullscreen sets the display's mode (--width/--height if set) instead of a "
                 "borderless window.");

namespace renderer {

void SetFullscreenMode(SDL_Window* window, SDL_DisplayID id);  // below

gpu::Extent2D WindowSize() {
  int32_t width = SBX_GET(width), height = SBX_GET(height);
  if (width <= 0 && height <= 0) {
    return {kDefaultWidth, kDefaultHeight};
  }
  if (width <= 0) {
    width = (height * 16 + 8) / 9;
  } else if (height <= 0) {
    height = (width * 9 + 8) / 16;
  }
  return {uint32_t(width), uint32_t(height)};
}

namespace {

std::atomic<float> g_frame_aspect{1.0f};

// --aspect_ratio as width over height; 0 for the window's shape (auto, or
// window from before).
float AspectSetting() {
  std::string value = SBX_GET(aspect_ratio);
  for (char& c : value) {
    c = char(std::tolower(static_cast<unsigned char>(c)));
  }
  if (value == "auto" || value == "window") {
    return 0.0f;
  }
  float width = 0.0f, height = 0.0f;
  if (std::sscanf(value.c_str(), "%f:%f", &width, &height) == 2 && width > 0.0f &&
      height > 0.0f) {
    return width / height;
  }
  if (value != "16:9") {
    SBX_LOG_WARN("renderer: --aspect_ratio={}: not auto or width:height; 16:9", value);
  }
  return 16.0f / 9.0f;
}

// The displays, as last seen on the main thread (RefreshDisplays).
struct Display {
  SDL_DisplayID id = 0;
  SDL_Rect bounds{};  // desktop units
  float density = 1.0f;
  std::string name;
};
std::mutex g_displays_mutex;
std::vector<Display> g_displays;
SDL_DisplayID g_primary = 0;
// Wayland doesn't let a window place itself, so no spanning there.
std::atomic<bool> g_wayland{false};

// The bezel the frame was last shaped with (ComputeFrameShape), and whether
// it was shaped for angled displays.
std::atomic<uint32_t> g_shaped_bezel{0};
std::atomic<bool> g_shaped_angled{false};
// The last P11 seen in the 3D view's projection, and the one the frame was
// shaped with.
std::atomic<float> g_view_p11{0.0f};
std::atomic<float> g_shaped_p11{0.0f};
// A vertical field of view of about 50 degrees, until a frame has a camera.
constexpr float kDefaultP11 = 2.1445f;

// --display among `displays`: its index, or -1.
int ChosenIndex(const std::vector<Display>& displays, SDL_DisplayID primary) {
  const int64_t chosen = SBX_GET(display);
  if (chosen >= 1 && chosen <= int64_t(displays.size())) {
    return int(chosen - 1);
  }
  for (size_t i = 0; i < displays.size(); i++) {
    if (displays[i].id == primary) {
      return int(i);
    }
  }
  return displays.empty() ? -1 : 0;
}

}  // namespace

// Main thread.
void RefreshDisplays() {
  std::vector<Display> displays;
  int count = 0;
  if (SDL_DisplayID* ids = SDL_GetDisplays(&count)) {
    for (int i = 0; i < count; i++) {
      Display& d = displays.emplace_back();
      d.id = ids[i];
      SDL_GetDisplayBounds(ids[i], &d.bounds);
      if (const SDL_DisplayMode* mode = SDL_GetDesktopDisplayMode(ids[i])) {
        d.density = mode->pixel_density > 0.0f ? mode->pixel_density : 1.0f;
      }
      const char* name = SDL_GetDisplayName(ids[i]);
      d.name = name ? name : "";
    }
    SDL_free(ids);
  }
  const char* driver = SDL_GetCurrentVideoDriver();
  g_wayland = driver && std::string_view(driver) == "wayland";
  std::lock_guard lock(g_displays_mutex);
  g_displays = std::move(displays);
  g_primary = SDL_GetPrimaryDisplay();
}

bool SpanningSupported() {
  return !g_wayland.load();
}

std::vector<std::string> DisplayNames() {
  std::lock_guard lock(g_displays_mutex);
  std::vector<std::string> names;
  for (const Display& d : g_displays) {
    names.push_back(std::format("{} ({}x{})", d.name.empty() ? "Display" : d.name,
                                std::lround(d.bounds.w * d.density),
                                std::lround(d.bounds.h * d.density)));
  }
  return names;
}

SpanLayout CurrentSpan() {
  SpanLayout span;
  if (!SBX_GET(span_displays) || g_wayland.load()) {
    return span;
  }
  std::lock_guard lock(g_displays_mutex);
  const int chosen = ChosenIndex(g_displays, g_primary);
  if (chosen < 0) {
    return span;
  }
  // The displays in the chosen one's row: overlapping it by half its height.
  const SDL_Rect main = g_displays[chosen].bounds;
  std::vector<const Display*> row;
  for (const Display& d : g_displays) {
    const int overlap = std::min(d.bounds.y + d.bounds.h, main.y + main.h) -
                        std::max(d.bounds.y, main.y);
    if (overlap * 2 >= main.h) {
      row.push_back(&d);
    }
  }
  std::sort(row.begin(), row.end(),
            [](const Display* a, const Display* b) { return a->bounds.x < b->bounds.x; });
  SDL_Rect area = row.front()->bounds;
  for (const Display* d : row) {
    SDL_Rect both;
    SDL_GetRectUnion(&area, &d->bounds, &both);
    area = both;
  }
  // Each display's width at its own pixel density; a gap between two
  // displays at the left one's.
  span.area = area;
  uint32_t x = 0;
  const Display* previous = nullptr;
  for (const Display* d : row) {
    if (d == &g_displays[chosen]) {
      span.main = int(span.segments.size());
    }
    if (previous) {
      const int gap = d->bounds.x - (previous->bounds.x + previous->bounds.w);
      x += uint32_t(std::lround(std::max(gap, 0) * previous->density));
    }
    const uint32_t width = uint32_t(std::lround(d->bounds.w * d->density));
    span.segments.push_back({x, width});
    x += width;
    previous = d;
  }
  span.pixels = {x, uint32_t(std::lround(area.h * g_displays[chosen].density))};
  span.bezel = span.segments.size() > 1 ? uint32_t(std::max<int64_t>(SBX_GET(bezel_width), 0)) : 0;
  return span;
}

gpu::Extent2D SpanLayout::Virtual() const {
  return {pixels.width + bezel * uint32_t(segments.size() - 1), pixels.height};
}

void NoteViewProjectionScale(float p11) {
  if (p11 > 0.1f && p11 < 100.0f) {
    g_view_p11.store(p11, std::memory_order_relaxed);
  }
}

namespace {

// --display_angle in radians, 0 when flat or not spanning.
float SpanAngle(const SpanLayout& span) {
  if (!span.Spanning() || span.segments.size() < 2) {
    return 0.0f;
  }
  const float degrees = float(std::clamp<int64_t>(SBX_GET(display_angle), 0, 80));
  return degrees * 3.14159265f / 180.0f;
}

// The layout in `span`'s pixels for the eye at `eye` from the chosen display.
AngledLayout LayOut(const SpanLayout& span, float angle, float eye) {
  AngledLayout layout;
  if (angle == 0.0f) {
    return layout;
  }
  layout.eye = eye;
  layout.height = float(span.pixels.height);
  const auto& main = span.segments[span.main];
  AngledDisplay& chosen = layout.displays.emplace_back();
  chosen.origin[0] = -float(main.width) * 0.5f;
  chosen.origin[1] = eye;
  chosen.direction[0] = 1.0f;
  chosen.x = main.x;
  chosen.width = main.width;
  // Outward on each side, each display turned by `angle` more than the last,
  // past the bezel along its own direction.
  for (int side : {-1, 1}) {
    float edge[2] = {float(side) * float(main.width) * 0.5f, eye};
    int turns = 0;
    for (int i = span.main + side; i >= 0 && i < int(span.segments.size()); i += side) {
      const auto& segment = span.segments[i];
      ++turns;
      const float direction[2] = {float(side) * std::cos(angle * float(turns)),
                                  -std::sin(angle * float(turns))};
      AngledDisplay& d = layout.displays.emplace_back();
      d.origin[0] = edge[0] + direction[0] * float(span.bezel);
      d.origin[1] = edge[1] + direction[1] * float(span.bezel);
      d.direction[0] = direction[0];
      d.direction[1] = direction[1];
      d.x = segment.x;
      d.width = segment.width;
      d.left = side < 0;
      edge[0] = d.origin[0] + direction[0] * float(segment.width);
      edge[1] = d.origin[1] + direction[1] * float(segment.width);
    }
  }
  // The planar view wide enough for every display's edges (in front of the
  // eye), the same either side of the chosen display's middle.
  float half = float(main.width) * 0.5f;
  for (const AngledDisplay& d : layout.displays) {
    const float z = d.origin[1] + d.direction[1] * float(d.width);
    const float x = d.origin[0] + d.direction[0] * float(d.width);
    half = std::max(half, z > eye * 0.05f ? std::abs(x) * eye / z : half * 6.0f);
  }
  layout.half_width = std::min(half, layout.height * 3.0f);  // 6:1 at most
  return layout;
}

}  // namespace

AngledLayout CurrentAngledLayout(gpu::Extent2D window, float p11) {
  SpanLayout span = CurrentSpan();
  const float angle = SpanAngle(span);
  if (angle == 0.0f || !g_shaped_angled.load() || !span.pixels.width || !span.pixels.height) {
    return {};
  }
  // The displays' pixels as the window has them (a window has one density).
  const double sx = double(window.width) / double(span.pixels.width);
  const double sy = double(window.height) / double(span.pixels.height);
  if (std::abs(sx - sy) > 0.1 * sy || sx <= 0.0) {
    return {};
  }
  for (auto& segment : span.segments) {
    const uint32_t end = uint32_t(std::lround(double(segment.x + segment.width) * sx));
    segment.x = uint32_t(std::lround(double(segment.x) * sx));
    segment.width = end - segment.x;
  }
  span.pixels = window;
  span.bezel = uint32_t(std::lround(double(span.bezel) * sx));
  if (p11 <= 0.0f) {
    p11 = g_shaped_p11.load();
  }
  return LayOut(span, angle, float(span.pixels.height) * 0.5f * p11);
}

// The aspect from --aspect_ratio (or the window's), between 1:1 and 6:1 (three
// 16:9 screens are 5.3:1). In
// fullscreen with --width or --height, the largest frame that fits them;
// otherwise the largest that fits the swapchain.
FrameShape ComputeFrameShape(gpu::Extent2D pixels) {
  bool sized = SBX_GET(width) > 0 || SBX_GET(height) > 0;
  const SpanLayout span = CurrentSpan();
  gpu::Extent2D size = span.Spanning()                                                ? span.Virtual()
                       : (SBX_GET(fullscreen) && sized) || !pixels.width || !pixels.height
                           ? WindowSize()
                           : pixels;
  g_shaped_bezel = span.Spanning() ? span.bezel : 0;
  // Angled displays: the planar view that covers them, for the eye the last
  // camera gave.
  const float angle = SpanAngle(span);
  g_shaped_angled = angle != 0.0f;
  if (angle != 0.0f) {
    float p11 = g_view_p11.load();
    p11 = p11 > 0.0f ? p11 : kDefaultP11;
    g_shaped_p11 = p11;
    const AngledLayout layout = LayOut(span, angle, float(span.pixels.height) * 0.5f * p11);
    size = {uint32_t(std::ceil(layout.half_width * 2.0f)), span.pixels.height};
  }
  float aspect = AspectSetting();
  if (aspect == 0.0f) {
    aspect = float(size.width) / float(std::max(size.height, 1u));
  }
  aspect = std::clamp(aspect, 1.0f, 6.0f);
  FrameShape shape;
  // Exactly 1 at 16:9 (the game's own frame), however it was written.
  shape.aspect = std::abs(aspect * 9.0f / 16.0f - 1.0f) < 0.002f ? 1.0f : aspect * 9.0f / 16.0f;
  shape.scale = std::min(float(size.width) / shape.guest_width(),
                         float(size.height) / shape.guest_height());
  // Spanning: the HUD over the chosen display's middle, as a part of the
  // frame's width (the frame centered in `size`).
  if (span.Spanning() && angle == 0.0f) {
    const float frame_width = shape.guest_width() * shape.scale;
    const auto& main = span.segments[span.main];
    const float center = float(main.x + span.bezel * span.main) + float(main.width) * 0.5f;
    shape.hud_center =
        std::clamp((center - (float(size.width) - frame_width) * 0.5f) / frame_width, 0.0f, 1.0f);
  }
  g_frame_aspect = shape.aspect;
  return shape;
}

float FrameAspect() {
  return g_frame_aspect.load(std::memory_order_relaxed);
}

float Renderer_FrameAspect() {
  return FrameAspect();
}

namespace {

// Set from the main thread's event loop.
std::atomic<bool> g_window_resized{false};
// The window's screen in pixels, as last seen on the main thread.
std::atomic<uint32_t> g_display_width{0}, g_display_height{0};

void NoteDisplay(SDL_Window* window, gpu::Extent2D* out) {
  if (const SDL_DisplayMode* mode = SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(window))) {
    const gpu::Extent2D display{uint32_t(std::lround(mode->w * mode->pixel_density)),
                                uint32_t(std::lround(mode->h * mode->pixel_density))};
    g_display_width = display.width;
    g_display_height = display.height;
    if (out) {
      *out = display;
    }
  }
}
SDL_WindowID g_window_id = 0;

// The window's icon: the game's title image, which the launcher writes from
// the player's disc at install (ACHIEVEMENTS/<build>/title.png; SBX's first).
// None when it isn't there: the program carries no icon of its own.
void SetTitleIcon(SDL_Window* window) {
  const std::filesystem::path root = patch_loader::GameDataRoot();
  if (root.empty()) {
    return;
  }
  std::vector<std::filesystem::path> folders;
  if (std::filesystem::path sbx = toc_xml::Resolve(root, "ACHIEVEMENTS/SBX"); !sbx.empty()) {
    folders.push_back(sbx);
  }
  std::error_code ec;
  if (std::filesystem::path all = toc_xml::Resolve(root, "ACHIEVEMENTS"); !all.empty()) {
    for (const auto& entry : std::filesystem::directory_iterator(all, ec)) {
      if (entry.is_directory(ec)) {
        folders.push_back(entry.path());
      }
    }
  }
  for (const std::filesystem::path& folder : folders) {
    const std::filesystem::path file = toc_xml::FileIn(folder, "title.png");
    if (file.empty()) {
      continue;
    }
    const std::u8string name = file.u8string();
    SDL_Surface* icon = SDL_LoadPNG(reinterpret_cast<const char*>(name.c_str()));
    if (icon == nullptr) {
      SBX_LOG_WARN("window: can't read the title image {}: {}", file.string(), SDL_GetError());
      return;
    }
    SDL_SetWindowIcon(window, icon);
    SDL_DestroySurface(icon);
    return;
  }
}

bool SDLCALL WatchWindowEvents(void*, SDL_Event* event) {
  if (event->type == SDL_EVENT_KEY_DOWN && !event->key.repeat &&
      event->key.windowID == g_window_id) {
    switch (input::WindowHotkey(event->key)) {
      case input::Hotkey::kFullscreen:
        // The renderer reloads for it at the end of its frame.
        SBX_SETTING(fullscreen).Set(!SBX_GET(fullscreen));
        return true;
      case input::Hotkey::kQuit: {
        SDL_Event quit{};  // as closing the window
        quit.type = SDL_EVENT_QUIT;
        SDL_PushEvent(&quit);
        return true;
      }
      case input::Hotkey::kNone:
        break;
    }
  }
  if (event->type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED &&
      event->window.windowID == g_window_id) {
    g_window_resized = true;
  }
  if (event->type >= SDL_EVENT_DISPLAY_FIRST && event->type <= SDL_EVENT_DISPLAY_LAST) {
    RefreshDisplays();
  }
  overlay::OnEvent(*event, g_window_id);  // F3, F4 and the panels' input
  debug_camera::OnEvent(*event, g_window_id);  // F6, H and the camera's mouse
  return true;
}

}  // namespace

namespace {
constexpr const char* kVSyncNames[] = {"off", "fast", "double", "triple", "adaptive"};
}  // namespace

VSync VSyncMode() {
  const std::string& value = SBX_GET(vsync);
  for (int i = 0; i < 5; i++) {
    if (value == kVSyncNames[i]) {
      return VSync(i);
    }
  }
  if (value == "on" || value == "true" || value == "1") {
    return VSync::kTriple;
  }
  if (value == "false" || value == "0") {
    return VSync::kOff;
  }
  return VSync::kFast;
}

const char* VSyncName(VSync mode) {
  return kVSyncNames[int(mode)];
}

uint32_t VSyncBuffers(VSync mode) {
  return mode == VSync::kDouble ? 2 : 3;
}

float RefreshRate(SDL_Window* window) {
  const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window));
  return mode && mode->refresh_rate > 1.0f ? mode->refresh_rate : 60.0f;
}

bool TakeWindowResized() {
  return g_window_resized.exchange(false);
}

gpu::Offset3D FitOffsets(gpu::Extent2D source, gpu::Extent2D target, gpu::Offset3D& end) {
  uint64_t width = target.width, height = target.height;
  if (uint64_t(target.width) * source.height > uint64_t(target.height) * source.width) {
    width = (uint64_t(target.height) * source.width + source.height / 2) / source.height;
  } else {
    height = (uint64_t(target.width) * source.height + source.width / 2) / source.width;
  }
  gpu::Offset3D start{int32_t((target.width - width) / 2), int32_t((target.height - height) / 2), 0};
  end = {start.x + int32_t(width), start.y + int32_t(height), 1};
  return start;
}

std::vector<gpu::TextureBlit> PresentBlits(gpu::Extent2D source, gpu::Extent2D target,
                                           bool& bars) {
  std::vector<gpu::TextureBlit> blits;
  const SpanLayout span = CurrentSpan();
  const uint32_t bezel = g_shaped_bezel.load();
  // Angled displays: the frame comes already drawn for the window
  // (Passes::ApplyDisplayAngle), bezels included.
  if (!span.Spanning() || !bezel || span.bezel != bezel || g_shaped_angled.load() ||
      span.pixels.width != target.width || span.pixels.height != target.height) {
    gpu::TextureBlit& blit = blits.emplace_back();
    blit.src_offsets[1] = {int32_t(source.width), int32_t(source.height), 1};
    blit.dst_offsets[0] = FitOffsets(source, target, blit.dst_offsets[1]);
    bars = blit.dst_offsets[0].x || blit.dst_offsets[0].y ||
           blit.dst_offsets[1].x != int32_t(target.width) ||
           blit.dst_offsets[1].y != int32_t(target.height);
    return blits;
  }
  // The frame fitted to the displays with the bezels between them, each
  // display taking its part; what falls behind a bezel isn't shown.
  gpu::Offset3D end;
  const gpu::Offset3D start = FitOffsets(source, span.Virtual(), end);
  const double per_pixel = double(source.width) / double(end.x - start.x);
  for (size_t i = 0; i < span.segments.size(); i++) {
    const int32_t shift = int32_t(bezel * i);
    const int32_t from = std::max(int32_t(span.segments[i].x) + shift, start.x);
    const int32_t to =
        std::min(int32_t(span.segments[i].x + span.segments[i].width) + shift, end.x);
    if (from >= to) {
      continue;
    }
    gpu::TextureBlit& blit = blits.emplace_back();
    blit.src_offsets[0] = {int32_t(std::lround((from - start.x) * per_pixel)), 0, 0};
    blit.src_offsets[1] = {int32_t(std::lround((to - start.x) * per_pixel)),
                           int32_t(source.height), 1};
    blit.dst_offsets[0] = {from - shift, start.y, 0};
    blit.dst_offsets[1] = {to - shift, end.y, 1};
  }
  bars = true;
  return blits;
}

namespace {

void SDLCALL MakeWindow(void* data) {
  auto& setup = *static_cast<std::shared_ptr<WindowSetup>*>(data);
  auto finish = [&](std::string error) {
    setup->error = std::move(error);
    setup->done.set_value();
    delete static_cast<std::shared_ptr<WindowSetup>*>(data);
  };
  gpu::Extent2D size = WindowSize();
  // Fullscreen is borderless at the desktop's resolution. High pixel
  // density gives real pixels under desktop scaling instead of a smaller,
  // stretched surface.
  RefreshDisplays();
  // Spanning or on another display: placed once made (PlaceWindow).
  const bool placed = SBX_GET(span_displays) || SBX_GET(display) != 0;
  SDL_WindowFlags flags = setup->flags | SDL_WINDOW_RESIZABLE |
                          SDL_WINDOW_HIGH_PIXEL_DENSITY |
                          (SBX_GET(fullscreen) && !placed ? SDL_WINDOW_FULLSCREEN : 0);
  setup->window =
      SDL_CreateWindow("SBX PC", int(size.width), int(size.height), flags);
  if (!setup->window) {
    return finish(std::format("SDL_CreateWindow: {}", SDL_GetError()));
  }
  SetTitleIcon(setup->window);
  if (SBX_GET(fullscreen) && !placed && SBX_GET(exclusive_fullscreen)) {
    SetFullscreenMode(setup->window, 0);
    SDL_SetWindowFullscreen(setup->window, true);
    SDL_SyncWindow(setup->window);
  }
  NoteDisplay(setup->window, &setup->display);
  // --width/--height are pixels; SDL sizes in scaled desktop units.
  if (float density = SDL_GetWindowPixelDensity(setup->window);
      density > 0.0f && density != 1.0f && !SBX_GET(fullscreen)) {
    SDL_SetWindowSize(setup->window, int(std::lround(size.width / density)),
                      int(std::lround(size.height / density)));
    SDL_SyncWindow(setup->window);
  }
  if (placed) {
    PlaceWindow(setup->window, true);
    NoteDisplay(setup->window, &setup->display);
  }
  setup->density = SDL_GetWindowPixelDensity(setup->window);
  g_window_id = SDL_GetWindowID(setup->window);
  // Once: a renderer reload's new window takes the same watch (g_window_id).
  static bool watching = false;
  if (!watching) {
    watching = true;
    SDL_AddEventWatch(WatchWindowEvents, nullptr);
  }
  AppWindow_AdoptOurWindow(setup->window);
  if (setup->on_created) {
    if (std::string error = setup->on_created(setup->window); !error.empty()) {
      return finish(std::move(error));
    }
  }
  finish("");
}

}  // namespace

namespace {

struct MainThreadWork {
  std::function<void()> work;
  std::promise<void> done;
};

void SDLCALL RunWork(void* data) {
  auto& shared = *static_cast<std::shared_ptr<MainThreadWork>*>(data);
  shared->work();
  shared->done.set_value();
  delete static_cast<std::shared_ptr<MainThreadWork>*>(data);
}

}  // namespace

bool RunOnMainThread(std::function<void()> work, bool wait) {
  static Uint32 wakeup_event = SDL_RegisterEvents(1);
  auto shared = std::make_shared<MainThreadWork>();
  shared->work = std::move(work);
  auto future = shared->done.get_future();
  if (!SDL_RunOnMainThread(RunWork, new std::shared_ptr<MainThreadWork>(shared), false)) {
    SBX_LOG_ERROR("renderer: SDL_RunOnMainThread: {}", SDL_GetError());
    return false;
  }
  SDL_Event wake{};
  wake.type = wakeup_event;
  SDL_PushEvent(&wake);
  if (!wait) {
    return true;
  }
  if (future.wait_for(std::chrono::seconds(10)) != std::future_status::ready) {
    SBX_LOG_ERROR("renderer: the main thread didn't run the renderer's work");
    return false;
  }
  return true;
}

// --exclusive_fullscreen: the mode fullscreen takes (null: borderless at the
// desktop's). The closest to --width/--height if set, else the desktop's.
void SetFullscreenMode(SDL_Window* window, SDL_DisplayID id) {
  const SDL_DisplayMode* mode = nullptr;
  SDL_DisplayMode closest{};
  if (SBX_GET(exclusive_fullscreen)) {
    if (!id) {
      id = SDL_GetDisplayForWindow(window);
    }
    if ((SBX_GET(width) > 0 || SBX_GET(height) > 0) &&
        SDL_GetClosestFullscreenDisplayMode(id, int(WindowSize().width),
                                            int(WindowSize().height), 0.0f, true, &closest)) {
      mode = &closest;
    } else {
      mode = SDL_GetDesktopDisplayMode(id);
    }
  }
  if (!SDL_SetWindowFullscreenMode(window, mode)) {
    SBX_LOG_WARN("renderer: --exclusive_fullscreen: {}", SDL_GetError());
  }
}

void ApplyWindowSize(SDL_Window* window) {
  if (!window || SBX_GET(fullscreen)) {
    return;
  }
  const gpu::Extent2D size = WindowSize();
  // --width/--height are pixels; SDL sizes in scaled desktop units.
  float density = SDL_GetWindowPixelDensity(window);
  density = density > 0.0f ? density : 1.0f;
  SDL_SetWindowSize(window, int(std::lround(size.width / density)),
                    int(std::lround(size.height / density)));
  SDL_SyncWindow(window);
}

void PlaceWindow(SDL_Window* window, bool moved) {
  if (!window) {
    return;
  }
  static bool spanned = false;
  RefreshDisplays();
  const SpanLayout span = CurrentSpan();
  if (SBX_GET(span_displays) && g_wayland.load()) {
    static bool logged = false;
    if (!logged) {
      logged = true;
      SBX_LOG_WARN("renderer: --span_displays: Wayland doesn't let windows place themselves; "
                   "off (run with SDL_VIDEO_DRIVER=x11 to span)");
    }
  }
  if (span.Spanning()) {
    // Borderless over the row, not fullscreen (that's one display).
    SDL_SetWindowFullscreen(window, false);
    SDL_SetWindowBordered(window, false);
    if (span.Spanning()) {
      SDL_SetWindowPosition(window, span.area.x, span.area.y);
      SDL_SetWindowSize(window, span.area.w, span.area.h);
    }
    SDL_SyncWindow(window);
    spanned = true;
    NoteDisplay(window, nullptr);
    return;
  }
  SDL_DisplayID id = 0;
  {
    std::lock_guard lock(g_displays_mutex);
    const int chosen = ChosenIndex(g_displays, g_primary);
    id = chosen >= 0 ? g_displays[chosen].id : 0;
  }
  // Onto the chosen display when it changed, or back from spanning.
  const bool move = id && (moved || spanned || SDL_GetDisplayForWindow(window) != id);
  SDL_SetWindowBordered(window, true);
  if (move) {
    SDL_SetWindowFullscreen(window, false);
    SDL_SyncWindow(window);
    spanned = false;
    ApplyWindowSize(window);
    SDL_SetWindowPosition(window, SDL_WINDOWPOS_CENTERED_DISPLAY(id),
                          SDL_WINDOWPOS_CENTERED_DISPLAY(id));
    SDL_SyncWindow(window);
  }
  if (SBX_GET(fullscreen)) {
    SetFullscreenMode(window, id);
  }
  SDL_SetWindowFullscreen(window, SBX_GET(fullscreen));
  SDL_SyncWindow(window);
  NoteDisplay(window, nullptr);
  ApplyWindowSize(window);
}

void ApplyWindowMode(SDL_Window* window) {
  PlaceWindow(window, false);
}

gpu::Extent2D TargetPixels() {
  if (const SpanLayout span = CurrentSpan(); span.Spanning()) {
    return span.pixels;
  }
  const gpu::Extent2D display{g_display_width.load(), g_display_height.load()};
  if (SBX_GET(fullscreen)) {
    // The chosen display's (the window moves there), else the window's.
    std::lock_guard lock(g_displays_mutex);
    if (const int chosen = ChosenIndex(g_displays, g_primary); chosen >= 0) {
      const Display& d = g_displays[chosen];
      return {uint32_t(std::lround(d.bounds.w * d.density)),
              uint32_t(std::lround(d.bounds.h * d.density))};
    }
    if (display.width && display.height) {
      return display;
    }
  }
  return WindowSize();
}

bool CreateWindowOnMainThread(WindowSetup& setup_in) {
  static Uint32 wakeup_event = SDL_RegisterEvents(1);
  // Shared with the main thread, which may finish after a timeout here.
  auto setup = std::make_shared<WindowSetup>();
  setup->flags = setup_in.flags;
  setup->on_created = setup_in.on_created;
  auto future = setup->done.get_future();
  // Runs as the main thread pumps events; our own event wakes it (the SDK's
  // loop ignores unknown event types).
  if (!SDL_RunOnMainThread(MakeWindow, new std::shared_ptr<WindowSetup>(setup), false)) {
    SBX_LOG_ERROR("renderer: SDL_RunOnMainThread: {}", SDL_GetError());
    return false;
  }
  SDL_Event wake{};
  wake.type = wakeup_event;
  SDL_PushEvent(&wake);
  // Making the window also starts the graphics API and the upscalers' DLLs
  // (on_created), which can take a while on a first start: waited for up to
  // two minutes, with a note every 10 seconds.
  const auto asked = std::chrono::steady_clock::now();
  int waited = 0;
  while (future.wait_for(std::chrono::seconds(10)) != std::future_status::ready) {
    waited += 10;
    if (waited >= 120) {
      SBX_LOG_ERROR("renderer: the main thread didn't create the window in {} s", waited);
      return false;
    }
    SBX_LOG_WARN("renderer: still waiting for the main thread to create the window ({} s)", waited);
  }
  SBX_LOG_INFO("renderer: the window took {} ms to make",
               std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now() - asked)
                   .count());
  if (!setup->error.empty()) {
    SBX_LOG_ERROR("renderer: {}", setup->error);
    return false;
  }
  setup_in.window = setup->window;
  setup_in.display = setup->display;
  setup_in.density = setup->density;
  SBX_LOG_INFO("renderer: window {}x{}{}, screen {}x{}, pixel density {}",
               WindowSize().width, WindowSize().height,
               SBX_GET(fullscreen) ? " (fullscreen)" : "", setup->display.width,
               setup->display.height, setup->density);
  return true;
}

}  // namespace renderer
