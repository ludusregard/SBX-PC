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
//
// With --subtick and tick replay off, c100 is the camera pass's view-projection
// one tick before the frame's point, on every frame: each frame's camera is
// kept (by the ticks and progress it was drawn at) and the one a tick back
// lerped from the two around it. The game's own values held the last logic
// pass's on render-only passes: the blur grew through the tick and snapped
// back at the next. One tick keeps the game's blur length at any frame rate.
// Without that much kept (a cut, the start) the oldest kept is taken.

#include "base/settings.h"
#include "game/post_effect_objects.h"
#include "guest.h"
#include "renderer/debug_camera.h"
#include "subtick/car_transforms.h"
#include "subtick/frame_pacer.h"
#include "subtick/game_messages.h"
#include "subtick/tick_tags.h"

#include <algorithm>
#include <deque>
#include <unordered_map>

SBX_SETTING_BOOL(bloom, true, "Graphics", "Enhancements/Post-Process", "");
SBX_SETTING_DECLARE(bool, subtick);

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
constexpr uint32_t kEffectNoHistory = 44;  // PostEffect +44
constexpr uint32_t kEffectUpdated = 48;    // PostEffect +48: a logic pass

// A view's cameras as drawn: the frame's point (ticks + progress) and the
// pass's view-projection.
struct KeptCamera {
  double at = 0.0;
  float view_projection[16] = {};
};
struct BlurCameras {
  std::deque<KeptCamera> kept;
  uint64_t cut_serial = 0;
};
constexpr size_t kMostKeptCameras = 64;
std::unordered_map<uint32_t, BlurCameras> g_blur_cameras;  // by view

void LoadMatrix(uint8_t* base, uint32_t address, float* out) {
  for (uint32_t i = 0; i < 16; i++) {
    out[i] = guest::LoadFloat(base, address + 4 * i);
  }
}

void StoreMatrix(uint8_t* base, uint32_t address, const float* in) {
  for (uint32_t i = 0; i < 16; i++) {
    guest::StoreFloat(base, address + 4 * i, in[i]);
  }
}

// --subtick, tick replay off: records with c100 the camera a tick before the
// frame's point (see the top). False when the game's own call should run.
bool RecordTickBehind(PPCContext& ctx, uint8_t* base, uint32_t view, uint32_t pass) {
  if (!SBX_GET(subtick) || !subtick::GameMessages_InRace() ||
      subtick::TickReplay_Mode() != subtick::TickReplayMode::kOff ||
      renderer::debug_camera::Active()) {
    g_blur_cameras.clear();
    return false;
  }
  const subtick::FramePacer& pacer = subtick::GetFramePacer();
  const double at = double(pacer.TicksReleased()) +
                    double(std::clamp(pacer.FrameProgress(), 0.0f, 1.0f));
  BlurCameras& cameras = g_blur_cameras[view];
  std::deque<KeptCamera>& kept = cameras.kept;
  const uint64_t cut_serial = subtick::CarTransforms_CameraCutSerial();
  if (cut_serial != cameras.cut_serial || (!kept.empty() && (at < kept.back().at ||
                                                              at > kept.back().at + 2.0))) {
    kept.clear();  // a cut, or a gap: start again
    cameras.cut_serial = cut_serial;
  }
  if (kept.empty() || at > kept.back().at) {
    KeptCamera& now = kept.emplace_back();
    now.at = at;
    LoadMatrix(base, pass + kCameraPassViewProjection, now.view_projection);
    while (kept.size() > kMostKeptCameras || (kept.size() > 2 && kept[1].at <= at - 1.0)) {
      kept.pop_front();
    }
  }
  float previous[16];
  const double want = at - 1.0;
  if (kept.front().at >= want || kept.size() == 1) {
    std::copy(kept.front().view_projection, kept.front().view_projection + 16, previous);
  } else {
    size_t i = 0;
    while (i + 2 < kept.size() && kept[i + 1].at < want) {
      i++;
    }
    const KeptCamera& a = kept[i];
    const KeptCamera& b = kept[i + 1];
    const float t = float(std::clamp((want - a.at) / (b.at - a.at), 0.0, 1.0));
    for (int k = 0; k < 16; k++) {
      previous[k] = a.view_projection[k] + (b.view_projection[k] - a.view_projection[k]) * t;
    }
  }
  // The call records +8080 or +8144; both hold ours for it. When it takes
  // the pass's (a logic pass with history) +8144 gets the game's +8080.
  uint32_t saved[2][16];
  for (uint32_t i = 0; i < 16; i++) {
    saved[0][i] = guest::LoadU32(base, view + kViewProjection + 4 * i);
    saved[1][i] = guest::LoadU32(base, view + kViewPrevious + 4 * i);
  }
  const bool takes = guest::LoadU32(base, view + kEffectUpdated) != 0 &&
                     guest::LoadU32(base, view + kEffectNoHistory) == 0;
  StoreMatrix(base, view + kViewProjection, previous);
  StoreMatrix(base, view + kViewPrevious, previous);
  guest::Guest g(ctx, base);
  game::MotionBlurRecord(g, view);
  for (uint32_t i = 0; i < 16; i++) {
    if (!takes) {
      guest::StoreU32(base, view + kViewProjection + 4 * i, saved[0][i]);
    }
    guest::StoreU32(base, view + kViewPrevious + 4 * i, takes ? saved[0][i] : saved[1][i]);
  }
  return true;
}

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
extern "C" GUEST_FUNC(sub_821364B0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  if (CameraCutThisTick() || renderer::debug_camera::Active()) {
    guest::StoreU32(base, ctx.r3.u32 + kGlowNoHistory, 1);
  }
  if (SBX_GET(bloom)) {
    game::GlowRecord(g, ctx.r3.u32);
    return;
  }
  uint32_t glow = ctx.r3.u32;
  uint32_t strength = guest::LoadU32(base, glow + kGlowStrength);
  guest::StoreU32(base, glow + kGlowStrength, 0);  // 0.0f
  game::GlowRecord(g, glow);
  guest::StoreU32(base, glow + kGlowStrength, strength);
}

// View::UploadPreviousViewProjection (sub_82134EC8): r3 = the view.
extern "C" GUEST_FUNC(sub_82134EC8) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  const uint32_t view = ctx.r3.u32;
  const uint32_t index = guest::LoadU32(base, view + kViewCameraPass);
  const uint32_t pass = kCameraPasses + kCameraPassSize * index;
  if (!CameraCutThisTick() || index >= kCameraPassCount ||
      guest::LoadU32(base, pass + kCameraPassEnabled) == 0) {
    if (index < kCameraPassCount && guest::LoadU32(base, pass + kCameraPassEnabled) != 0 &&
        RecordTickBehind(ctx, base, view, pass)) {
      return;
    }
    game::MotionBlurRecord(g, view);
    return;
  }
  uint32_t saved[2][16];
  for (uint32_t i = 0; i < 16; i++) {
    saved[0][i] = guest::LoadU32(base, view + kViewProjection + 4 * i);
    saved[1][i] = guest::LoadU32(base, view + kViewPrevious + 4 * i);
  }
  CopyMatrix(base, view + kViewProjection, pass + kCameraPassViewProjection);
  CopyMatrix(base, view + kViewPrevious, pass + kCameraPassViewProjection);
  game::MotionBlurRecord(g, view);
  if (subtick::GameMessages_IsRenderOnlyPass()) {
    for (uint32_t i = 0; i < 16; i++) {
      guest::StoreU32(base, view + kViewProjection + 4 * i, saved[0][i]);
      guest::StoreU32(base, view + kViewPrevious + 4 * i, saved[1][i]);
    }
  }
}
