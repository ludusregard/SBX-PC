// Race camera types: viewports, camera passes and cockpit camera points.
// Modes: 0 chase, 1 cockpit, 2 hood (both players in split screen),
// 3 unknown, 4 TV, 5 scripted (race and rival intros).
// How a frame's camera is made: docs/functions.md.

#pragma once

#include "game/app.h"
#include "game/game_modes.h"
#include "game/guest_types.h"
#include "game/math.h"

namespace game {

using guest::f32_be;
using guest::i16_be;
using guest::i32_be;
using guest::ptr;
using guest::u32_be;

// --- Viewports ---

// Set up by Viewport::Init (sub_820AAFA8). The camera modes write eye,
// target and up; Viewport::UpdateEntries (sub_820AA508) turns them into
// the views (ViewportView, game/camera_modes.h).
struct Viewport {
  static constexpr int kViews = 20;

  ViewportView views[kViews];
  Vector eye;
  Vector target;
  Vector up;
  Vector reflection_center;  // Origin of the reflection cube (views 2-7) and the overhead view.
  Vector alternate_target;   // Main view's target in cockpit mode.
  // Car-space start points for the cockpit and hood cameras.
  Vector eye_offset;
  Vector target_offset;
  Vector up_offset;
  Vector unknown_1728;
  Vector alternate_target_offset;
  // Main view's eye, target and up from the previous frame.
  Vector last_eye;
  Vector last_target;
  Vector last_up;
  Vector unknown_1808[2];  // (0, 0, 0, 1) each (Viewport::Init).
  Vector next_eye;         // Next TV camera's eye (TvCamera::Step).
  f32_be overhead_height;  // 8,000; the overhead view's eye is at half of it.
  u32_be mode;  // RaceModeMember::camera_mode
  f32_be unknown_1864;  // View 0's zoom as Viewport::Init left it.
  f32_be unknown_1868;  // Camera pass 0's near plane as Viewport::Init left it.
};
GUEST_SIZE(Viewport, 1872);
GUEST_OFFSET(Viewport, eye, 1600);
GUEST_OFFSET(Viewport, target, 1616);
GUEST_OFFSET(Viewport, up, 1632);
GUEST_OFFSET(Viewport, reflection_center, 1648);
GUEST_OFFSET(Viewport, alternate_target, 1664);
GUEST_OFFSET(Viewport, eye_offset, 1680);
GUEST_OFFSET(Viewport, up_offset, 1712);
GUEST_OFFSET(Viewport, alternate_target_offset, 1744);
GUEST_OFFSET(Viewport, last_eye, 1760);
GUEST_OFFSET(Viewport, unknown_1808, 1808);
GUEST_OFFSET(Viewport, next_eye, 1840);
GUEST_OFFSET(Viewport, overhead_height, 1856);
GUEST_OFFSET(Viewport, mode, 1860);

// One per player; made by Viewports::Init (sub_820AB310).
struct Viewports {
  ptr<Viewport> players[2];
  u32_be split_screen;
};
GUEST_SIZE(Viewports, 12);
constexpr uint32_t kViewports = 0x826B29C8;  // Holds the viewports' address.

// Made once by Viewport::Init (guard bits in kViewportVectorGuard) and
// copied into every viewport.
constexpr uint32_t kViewportUp = 0x826B29D0;           // (0, 1, 0, 1)
constexpr uint32_t kViewportTargetOffset = 0x826B29E0;  // (10, 0, 0, 1)
constexpr uint32_t kViewportOrigin = 0x826B29F0;        // (0, 0, 0, 1)
constexpr uint32_t kViewportVectorGuard = 0x826B2A00;

// --- Camera passes ---

// The graphics library's camera (vtable 0x82001E98: slot 0 SetViewportSize,
// 1 SetFieldOfView, 2 Update) and the game's passes on it, set up at boot
// (CameraPasses::Init). Type = index: 0-2 the screen (one view, split
// screen's two), 3 the mirror, 4-9 reflection cube faces, 10-18 shadows
// (three sets of three), 19 overhead, 20 a full-size effect pass.
struct CameraPass {
  u32_be vtable;
  uint8_t unknown_4[12];
  Matrix view;
  Matrix projection;
  Matrix view_projection;
  Matrix built_view;   // Camera::Update builds this, then copies it to view.
  Vector position;
  Vector angles;       // Euler; Camera::Update turns by -y, -x, -z.
  Matrix unknown_304;  // Rows' w set to 1.
  f32_be field_of_view;  // Radians, in -pi..pi.
  f32_be view_scale;     // Half the height over tan(half the field of view).
  f32_be width;          // Viewport size as floats.
  f32_be height;
  f32_be near_plane;  // Pass 0's is set by Viewport::SetNearClip.
  f32_be far_plane;
  f32_be aspect;
  uint8_t unknown_396[4];
  Vector eye;
  Vector target;
  Vector up;
  f32_be roll;
  uint8_t unknown_452[12];
  Vector forward;  // target - eye, normalized (w 1).
  Vector side;     // up x forward, normalized.
  i32_be viewport_x;  // Pixels.
  i32_be viewport_y;
  i32_be viewport_width;
  i32_be viewport_height;
  u32_be unknown_512;
  f32_be zoom;  // Field of view is atan(height / 2 / zoom).
  f32_be unknown_520;
  f32_be unknown_524;
  f32_be unknown_528;
  f32_be unknown_532;
  f32_be unknown_536;
  f32_be unknown_540;
  f32_be initial_near_plane;  // CameraPass::Init copies these to the planes.
  f32_be initial_far_plane;
  u32_be unknown_552;
  u32_be unknown_556;
  u32_be unknown_560;
  u32_be clear_color;  // 0xFF000000, but 0 for the overhead pass.
  u32_be unknown_568;
  u32_be clear_depth;  // An integer, recorded as a float.
  u32_be color_surface;  // 0 for none.
  u32_be depth_surface;
  i32_be type;
  u32_be enabled;  // Recorded this frame.
};
GUEST_SIZE(CameraPass, 592);
GUEST_OFFSET(CameraPass, view, 16);
GUEST_OFFSET(CameraPass, built_view, 208);
GUEST_OFFSET(CameraPass, position, 272);
GUEST_OFFSET(CameraPass, field_of_view, 368);
GUEST_OFFSET(CameraPass, near_plane, 384);
GUEST_OFFSET(CameraPass, aspect, 392);
GUEST_OFFSET(CameraPass, eye, 400);
GUEST_OFFSET(CameraPass, roll, 448);
GUEST_OFFSET(CameraPass, forward, 464);
GUEST_OFFSET(CameraPass, viewport_x, 496);
GUEST_OFFSET(CameraPass, zoom, 516);
GUEST_OFFSET(CameraPass, initial_near_plane, 544);
GUEST_OFFSET(CameraPass, clear_color, 564);
GUEST_OFFSET(CameraPass, color_surface, 576);
GUEST_OFFSET(CameraPass, type, 584);
GUEST_OFFSET(CameraPass, enabled, 588);
constexpr uint32_t kCameraPasses = 0x826AA8E0;
constexpr int kCameraPassCount = 21;

// Just before the camera passes. Mode: 0 2D reflection map, 1 reflection
// cube. Then render target textures (see CameraPasses::RenderTarget); all
// but 12 are cleared by CameraPasses::Init.
struct CameraPassWords {
  u32_be mode;
  u32_be words[15];
};
GUEST_SIZE(CameraPassWords, 64);
constexpr uint32_t kCameraPassWords = 0x826AA8A0;

// AppCamera::Camera (vtable 0x82002768). The first 400 bytes are a
// CameraPass prefix; the camera class's functions take it as one.
struct AppCameraCamera {
  uint8_t camera[400];
  Vector eye;       // (0, 0, 0, 1)
  Vector target;    // (0, 0, 10, 1)
  Vector position;  // Copied.
  Vector unknown_448[2];  // Target, copied.
  Vector unknown_480[3];  // w 1.
  uint8_t unknown_528[32];
  Vector unknown_560[4];  // w 1.
  Vector unknown_624[3];  // (0, 0, 0, 1)
  f32_be unknown_672;  // 45
  f32_be unknown_676;  // 0.09
  f32_be unknown_680;  // 1.5
  f32_be unknown_684;  // 0
  f32_be unknown_688;  // 30
  f32_be unknown_692;  // 200
  uint8_t unknown_696[108];
  f32_be unknown_804;  // -89
  f32_be unknown_808;  // 89
  f32_be unknown_812;  // -45
  f32_be unknown_816;  // 45
  uint8_t unknown_820[12];
};
GUEST_SIZE(AppCameraCamera, 832);
GUEST_OFFSET(AppCameraCamera, eye, 400);
GUEST_OFFSET(AppCameraCamera, unknown_560, 560);
GUEST_OFFSET(AppCameraCamera, unknown_672, 672);
GUEST_OFFSET(AppCameraCamera, unknown_804, 804);

// AppCamera::AppCamera (sub_820A8B00); made once at boot as the app's +120.
struct AppCamera {
  u32_be vtable;  // 0x82002670
  u32_be unknown_4;
  u32_be vtable_8;   // 0x82002660
  u32_be vtable_12;  // 0x82002654
  u32_be services;   // App +4.
  uint8_t unknown_20[8];
  ptr<AppCameraCamera> camera;
  u32_be list;  // An AppCameraList.
  uint8_t unknown_36[12];
  Vector unknown_48[2];  // w 1.
  uint8_t unknown_80[16];
  Vector unknown_96[8];  // w 1.
  uint8_t unknown_224[16];
  Vector unknown_240[4];  // w 1.
  uint8_t unknown_304[12];
  u32_be unknown_316;  // 0
  u32_be unknown_320;  // 0
  u32_be unknown_324;  // 1
  u32_be unknown_328;  // 1
  u32_be unknown_332;  // 10
  u32_be unknown_336;  // 10
  u32_be unknown_340;  // 0
  u32_be unknown_344;  // 2
  uint8_t unknown_348[20];
};
GUEST_SIZE(AppCamera, 368);
GUEST_OFFSET(AppCamera, camera, 28);
GUEST_OFFSET(AppCamera, unknown_96, 96);
GUEST_OFFSET(AppCamera, unknown_316, 316);

// AppCamera::AppCamera's argument.
struct AppCameraSetUp {
  u32_be events;    // App +20.
  u32_be services;  // App +4.
};
GUEST_SIZE(AppCameraSetUp, 8);

// Vtable 0x82002738; virtual 1 is Add.
struct AppCameraList {
  u32_be vtable;
  u32_be vector;  // 16 bytes: +4 first, +8 last, +12 end.
};
GUEST_SIZE(AppCameraList, 8);

using WordVector = app::Vector<u32_be>;
GUEST_SIZE(WordVector, 16);

// The app camera's event delegates are app.h's MemberDelegate.

// Device::CreateSurface's header: a camera pass's color or depth surface.
struct DeviceSurface {
  uint8_t unknown_0[44];
  u32_be edram_bytes;  // Whole tiles of 5,120 bytes.
};
GUEST_SIZE(DeviceSurface, 48);

// --- Display and render manager ---

// [kDisplay]'s virtual 7, then that's virtual 3, gives the display settings.
constexpr uint32_t kDisplay = 0x8265CD68;
struct DisplaySettings {
  uint8_t unknown_0[296];
  i32_be width;
  i32_be height;
};
GUEST_OFFSET(DisplaySettings, width, 296);

// Virtual 8 is the scene, whose virtual 1 is the command list and 2 the
// render queue (virtual 4 queues a chunk with a sort key).
constexpr uint32_t kRenderManager = 0x826AA880;

struct CommandSlot {
  u32_be words[4];
};
GUEST_SIZE(CommandSlot, 16);

struct CommandChunkHeader {
  uint8_t unknown_0[2];
  guest::u16_be kind;  // 5.
  u32_be unknown_4;
  uint8_t unknown_8[8];
};
GUEST_SIZE(CommandChunkHeader, 16);

struct Command {
  u32_be command;
  u32_be count;
  u32_be argument;
  uint8_t unknown_12[4];
};
GUEST_SIZE(Command, 16);

// Command 26's item.
struct ClearItem {
  u32_be unknown_0;
  u32_be unknown_4;
  u32_be flags;  // 48 or 49.
  uint8_t unknown_12[256];
  u32_be color;
  f32_be depth;
  u32_be unknown_276;
};
GUEST_SIZE(ClearItem, 280);
GUEST_OFFSET(ClearItem, color, 268);

// Command 25's item (CommandList::AllocateResolve).
struct ResolveItem {
  u32_be unknown_0;  // 2.
  u32_be mode;       // 768, 516, 4 or 0.
  uint8_t unknown_8[16];
  u32_be texture;  // Render target it resolves into.
  uint8_t unknown_28[8];
  u32_be unknown_36;
  u32_be face;  // Cube map face.
  uint8_t unknown_44[3];
  uint8_t unknown_47;  // 255.
  f32_be unknown_48;
  u32_be unknown_52;
  u32_be color_format;
  u32_be unknown_60;
  u32_be depth_format;
  uint8_t unknown_68[12];
};
GUEST_SIZE(ResolveItem, 80);
GUEST_OFFSET(ResolveItem, texture, 24);
GUEST_OFFSET(ResolveItem, unknown_48, 48);
GUEST_OFFSET(ResolveItem, depth_format, 64);

// Command 30's slot.
struct ViewportCommandItem {
  guest::u16_be x, y, width, height;
  f32_be min_depth;
  f32_be max_depth;
};
GUEST_SIZE(ViewportCommandItem, 16);

// --- Race camera inputs ---

// CarInput flags (game/vehicle.h): 0x40 view button, 0x80 chase camera reset.

constexpr uint32_t kRaceData = 0x826B580C;  // Holds the race data's address.

// --- Cockpit camera points ---

// A car scene list item as sub_820C5B28 finds it: kind 3, type 2 is the car
// model; model_block is in car model order (0 RX7 ... 44 LEAD06,
// docs/game_data.md).
struct CarSceneItem {
  uint8_t unknown_0[16];
  u32_be kind;
  uint8_t unknown_20[12];
  u32_be type;
  uint8_t unknown_36[12];
  u32_be model_block;
};
GUEST_OFFSET(CarSceneItem, kind, 16);
GUEST_OFFSET(CarSceneItem, type, 32);
GUEST_OFFSET(CarSceneItem, model_block, 48);

// Car space: x forward, y up, z about -0.38 for right-hand drive, +0.33 for
// the left-hand-drive ECLI and the rivals built on it.
struct CockpitPoint {
  Vector eye;
  Vector target;
};
GUEST_SIZE(CockpitPoint, 32);

// One per car model block. Writable guest data, so read in place, not copied.
constexpr uint32_t kCockpitPoints = 0x82608D20;
constexpr uint32_t kCockpitPointCount = 45;

namespace camera_modes {

// CameraDirector::InitStates (sub_82157950), in game/camera_modes.cpp.
void InitDirectorStates(RaceModeMember* director);
// ScriptedCamera::Start (sub_82154C58, Cutscene::Cutscene). Returns the camera.
uint32_t ScriptedCameraStart(guest::Guest& g, Member56896* scripted, uint32_t viewport,
                             uint32_t car);

}  // namespace camera_modes

}  // namespace game
