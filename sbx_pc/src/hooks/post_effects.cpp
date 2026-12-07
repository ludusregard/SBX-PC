// The race's post effects (Glow::Glow 821370E8, MotionBlur::MotionBlur 82134C08).
//
// --bloom=false records the glow with its strength (+8452, set from f1 by
// Glow::SetStrength, sub_821359F0) at 0, so the bloom combine's c33.y (pixel
// shader 9750599DF5ED3B39) adds nothing.
//
// While the debug camera has the game paused (renderer/debug_camera.h), the
// glow takes no history: render-only passes cross-fade with the last tick's,
// which would hold the bloom of the view the game paused on.
//
// On a camera cut tick the effects that carry earlier frames start again, so
// the old view doesn't bleed into the new one:
// - The glow's one-shot flag at +40 (set by its constructor, cleared by
//   Record) makes the cross-fade's history weight (+8460) 0 for a frame.
// - View::UploadPreviousViewProjection (sub_82134EC8) records the previous
//   view-projection into vertex c100: on a logic pass +8080, then moves it to
//   +8144 before taking the new one; on render-only passes +8144. On a cut tick
//   both are the camera pass's for the call (put back after on render-only).

#include "base/settings.h"
#include "guest.h"
#include "renderer/debug_camera.h"
#include "subtick/car_transforms.h"
#include "subtick/game_messages.h"

SBX_SETTING_BOOL(bloom, true, "Graphics", "Enhancements/Post-Process", "");

SBX_SETTING_BOOL(reset_effects_on_camera_cut, true, "Graphics", "Enhancements/Post-Process",
                 "Resets effect history on camera cuts.");

namespace {
constexpr uint32_t kGlowStrength = 8452;  // float
constexpr uint32_t kGlowNoHistory = 40;   // one-shot: this frame's cross-fade weight 0

// The view (r3 of View::UploadPreviousViewProjection).
constexpr uint32_t kViewCameraPass = 36;      // its camera pass's index
constexpr uint32_t kViewProjection = 8080;    // the last tick's view-projection
constexpr uint32_t kViewPrevious = 8144;      // the one before it
constexpr uint32_t kCameraPasses = 0x826AA8E0;
constexpr uint32_t kCameraPassSize = 592;
constexpr uint32_t kCameraPassCount = 21;
constexpr uint32_t kCameraPassViewProjection = 144;
constexpr uint32_t kCameraPassEnabled = 588;

bool CameraCutThisTick() {
  return SBX_GET(reset_effects_on_camera_cut) && subtick::CarTransforms_CameraCutThisTick();
}

void CopyMatrix(uint8_t* base, uint32_t to, uint32_t from) {
  for (uint32_t i = 0; i < 16; i++) {
    guest::StoreU32(base, to + 4 * i, guest::LoadU32(base, from + 4 * i));
  }
}
}  // namespace

// Glow::Record (sub_821364B0, vtable slot 0): r3 = the glow.
extern "C" REX_FUNC(sub_821364B0) {
  REX_FUNC_PROLOGUE();
  if (CameraCutThisTick() || renderer::debug_camera::Active()) {
    guest::StoreU32(base, ctx.r3.u32 + kGlowNoHistory, 1);
  }
  if (SBX_GET(bloom)) {
    __imp__sub_821364B0(ctx, base);
    return;
  }
  uint32_t glow = ctx.r3.u32;
  uint32_t strength = guest::LoadU32(base, glow + kGlowStrength);
  guest::StoreU32(base, glow + kGlowStrength, 0);  // 0.0f
  __imp__sub_821364B0(ctx, base);
  guest::StoreU32(base, glow + kGlowStrength, strength);
}

// View::UploadPreviousViewProjection (sub_82134EC8): r3 = the view.
extern "C" REX_FUNC(sub_82134EC8) {
  REX_FUNC_PROLOGUE();
  const uint32_t view = ctx.r3.u32;
  const uint32_t index = guest::LoadU32(base, view + kViewCameraPass);
  const uint32_t pass = kCameraPasses + kCameraPassSize * index;
  if (!CameraCutThisTick() || index >= kCameraPassCount ||
      guest::LoadU32(base, pass + kCameraPassEnabled) == 0) {
    __imp__sub_82134EC8(ctx, base);
    return;
  }
  uint32_t saved[2][16];
  for (uint32_t i = 0; i < 16; i++) {
    saved[0][i] = guest::LoadU32(base, view + kViewProjection + 4 * i);
    saved[1][i] = guest::LoadU32(base, view + kViewPrevious + 4 * i);
  }
  CopyMatrix(base, view + kViewProjection, pass + kCameraPassViewProjection);
  CopyMatrix(base, view + kViewPrevious, pass + kCameraPassViewProjection);
  __imp__sub_82134EC8(ctx, base);
  if (subtick::GameMessages_IsRenderOnlyPass()) {
    for (uint32_t i = 0; i < 16; i++) {
      guest::StoreU32(base, view + kViewProjection + 4 * i, saved[0][i]);
      guest::StoreU32(base, view + kViewPrevious + 4 * i, saved[1][i]);
    }
  }
}
