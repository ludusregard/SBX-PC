// Front-end type 6 and 7 screens and the garage stage (--native_type67_modes).

#include "base/settings.h"
#include "game/game_modes.h"

SBX_SETTING_BOOL(native_type67_modes, true, "Overrides", "Menus and UI", "Type 6 and 7 screens.");

namespace {

using game::StateTable;
using game::Vector;
using guest::At;
using guest::f32_be;
using guest::Guest;
using guest::u32_be;

constexpr uint32_t kMemRelease = 0x8000;

struct GaragePose {
  f32_be unknown_0;
  uint8_t unknown_4[12];
  Vector points[3];
  u32_be unknown_64;
};
GUEST_OFFSET(GaragePose, points, 16);

struct CameraPreset {
  uint8_t unknown_0[4];
  f32_be unknown_4[3];
  Vector points[3];
};

struct GarageCamera {
  u32_be unknown_0;
  uint8_t unknown_4[288];
  u32_be presets;  // Table address.
  uint8_t unknown_296[4096];
  u32_be unknown_4392;
};
GUEST_OFFSET(GarageCamera, presets, 292);
GUEST_OFFSET(GarageCamera, unknown_4392, 4392);
constexpr uint32_t kGarageCameraPresets = 0x82609388;

constexpr uint32_t kControllerOptionBuffers = 0x826C7F34;

// Four dialog movie slots and movies, from these.
constexpr uint32_t kDialogMovieSlots = 16;
constexpr uint32_t kDialogMovies = 0x581E;

constexpr uint32_t kControllerOptionsOpenState = 4;
constexpr uint32_t kScreenWaitState = 9;

struct Type6Screen {
  StateTable machine;
  uint8_t unknown_9608[32];
  u32_be buffers[3];  // Freed when the screen's left.
  uint8_t unknown_9652[104];
  u32_be dialog_shown;
};
GUEST_OFFSET(Type6Screen, buffers, 9640);
GUEST_OFFSET(Type6Screen, dialog_shown, 9756);

struct Type7Screen {
  StateTable machine;
  uint8_t unknown_9608[36];
  u32_be buffers[3];
  uint8_t unknown_9656[104];
  u32_be dialog_shown;
};
GUEST_OFFSET(Type7Screen, buffers, 9644);
GUEST_OFFSET(Type7Screen, dialog_shown, 9760);

struct PanelScreen {
  uint8_t unknown_0[11672];
  u32_be unknown_11672;
  uint8_t unknown_11676[4];
  u32_be unknown_11680;
};

bool On() { return SBX_GET(native_type67_modes); }

void FreeBuffer(Guest& g, u32_be& buffer) {
  g.Call(sub_82292D70, buffer, 0u, kMemRelease);  // VirtualFree
}

void SetPoint(Vector& v, float y) {
  v = Vector{0.0f, y, 0.0f, 1.0f};
}

}  // namespace

#define SBX_TYPE67_FALLBACK(name)   \
  REX_FUNC_PROLOGUE();              \
  if (!On()) {                      \
    __imp__##name(ctx, base);       \
    return;                         \
  }                                 \
  Guest g(ctx, base);

// GarageStage::ResetPose
extern "C" REX_FUNC(sub_82178328) {
  SBX_TYPE67_FALLBACK(sub_82178328)
  GaragePose* pose = At<GaragePose>(ctx.r3.u32);
  pose->unknown_0 = 0.0f;
  SetPoint(pose->points[0], 0.0f);
  SetPoint(pose->points[1], 0.0f);
  SetPoint(pose->points[2], -0.704335f);
  pose->unknown_64 = 0;
}

// CameraPreset::CameraPreset
extern "C" REX_FUNC(sub_82179E58) {
  SBX_TYPE67_FALLBACK(sub_82179E58)
  CameraPreset* preset = At<CameraPreset>(ctx.r3.u32);
  for (f32_be& v : preset->unknown_4) {
    v = 0.0f;
  }
  for (Vector& point : preset->points) {
    SetPoint(point, 0.0f);
  }
}

// GarageCamera::Init
extern "C" REX_FUNC(sub_8217E808) {
  SBX_TYPE67_FALLBACK(sub_8217E808)
  GarageCamera* camera = At<GarageCamera>(ctx.r3.u32);
  g.Call(sub_8217B770, camera);
  camera->unknown_4392 = 0;
  camera->presets = kGarageCameraPresets;
  camera->unknown_0 = 0;
  g.Call(sub_8217E1C0, camera);
}

// Dialog::OpenMovies
extern "C" REX_FUNC(sub_82184340) {
  SBX_TYPE67_FALLBACK(sub_82184340)
  for (uint32_t i = 0; i < 4; i++) {
    g.Call(sub_8211E9C8, kDialogMovieSlots + i, kDialogMovies + i);  // UiMovies::Open
  }
}

// ControllerOptions::OnLeft
extern "C" REX_FUNC(sub_821B9708) {
  SBX_TYPE67_FALLBACK(sub_821B9708)
  u32_be* buffers = At<u32_be>(kControllerOptionBuffers);
  FreeBuffer(g, buffers[1]);
  FreeBuffer(g, buffers[0]);
  buffers[1] = 0;
  buffers[0] = 0;
}

// ControllerOptions::Open and ScreenMachine::Wait
extern "C" REX_FUNC(sub_821BABA8) {
  SBX_TYPE67_FALLBACK(sub_821BABA8)
  At<StateTable>(ctx.r3.u32)->state = kControllerOptionsOpenState;
}

extern "C" REX_FUNC(sub_82274630) {
  SBX_TYPE67_FALLBACK(sub_82274630)
  At<StateTable>(ctx.r3.u32)->state = kScreenWaitState;
}

// Type6Dialog::Shown and Type7Dialog::Shown
extern "C" REX_FUNC(sub_8222FA58) {
  SBX_TYPE67_FALLBACK(sub_8222FA58)
  At<Type6Screen>(ctx.r3.u32)->dialog_shown = 0;
}

extern "C" REX_FUNC(sub_8223F558) {
  SBX_TYPE67_FALLBACK(sub_8223F558)
  At<Type7Screen>(ctx.r3.u32)->dialog_shown = 0;
}

// Type6Screen0::OnLeft and Type7Screen0::OnLeft
extern "C" REX_FUNC(sub_82231C80) {
  SBX_TYPE67_FALLBACK(sub_82231C80)
  Type6Screen* screen = At<Type6Screen>(ctx.r3.u32);
  for (u32_be& buffer : screen->buffers) {
    FreeBuffer(g, buffer);
  }
  for (u32_be& buffer : screen->buffers) {
    buffer = 0;
  }
}

extern "C" REX_FUNC(sub_82241948) {
  SBX_TYPE67_FALLBACK(sub_82241948)
  Type7Screen* screen = At<Type7Screen>(ctx.r3.u32);
  for (u32_be& buffer : screen->buffers) {
    FreeBuffer(g, buffer);
  }
  for (u32_be& buffer : screen->buffers) {
    buffer = 0;
  }
}

// PanelScreen::InitWords
extern "C" REX_FUNC(sub_8223DDA8) {
  SBX_TYPE67_FALLBACK(sub_8223DDA8)
  PanelScreen* screen = At<PanelScreen>(ctx.r3.u32);
  screen->unknown_11672 = 4;
  screen->unknown_11680 = 9;
}
