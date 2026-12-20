// Frame pacing for --subtick: game logic keeps its fixed 30 Hz tick, with
// extra frames drawn between ticks.
//
// After Renderer::WaitForFrame the pacer picks the coming pass: a logic pass
// when the next tick is due, otherwise it waits for the next --max_fps slot
// and the pass is render-only (Update skipped). The menus do so too once
// settled (game_messages.h). The present's 2-vblank wait is dropped.

#include "subtick/renderer_hooks.h"

#include "base/log.h"
#include "base/settings.h"
#include "debug/frame_state_diff.h"
#include "guest.h"
#include "hooks/intro_movie.h"
#include "online/tick_sync.h"
#include "renderer/device_present.h"
#include "subtick/car_transforms.h"
#include "subtick/frame_pacer.h"
#include "subtick/game_messages.h"
#include "subtick/input.h"
#include "subtick/tick_tags.h"

#ifdef SBX_RENDERER
#include "game/app.h"
#include "game/guest_types.h"
#include "renderer/debug_camera.h"
#include "renderer/overlay.h"
#include "renderer/renderer.h"
#endif


#include <cmath>
#include <cstring>
#include <set>
#include <string>
#include <format>

SBX_SETTING_DECLARE(bool, log_camera_cuts);
SBX_SETTING_DECLARE(bool, reset_effects_on_camera_cut);

SBX_SETTING_BOOL(subtick, true, "Graphics", "Game/Frame Rate",
                 "Frames between the game's 30 Hz ticks.");

namespace {

// The video output's graphics device.
constexpr uint32_t kVideoOutputDeviceOffset = 140;

#ifdef SBX_RENDERER
// Camera pass 0.
constexpr uint32_t kMainCamera = 0x826AA8E0;
constexpr uint32_t kCameraView = 0x10;
constexpr uint32_t kCameraProjection = 0x50;
constexpr uint32_t kCameraViewProjection = 0x90;
constexpr uint32_t kCameraPassSize = 592;
constexpr uint32_t kCameraPasses = 21;

// The camera the list just recorded was drawn with, for the renderer's own
// passes (--ao): pass 0 in a race (the blend is still in place until
// CarTransforms_EndFrame), else the menu scene's camera.
// The camera pass the last list was drawn with (0: none), for the debug
// camera.
uint32_t g_frame_camera_pass = 0;
// The rear-view mirror's camera pass the last list was drawn with (0: none).
uint32_t g_frame_mirror_pass = 0;

renderer::ListCamera CaptureListCamera(uint8_t* base) {
  renderer::ListCamera camera;
  camera.in_race = subtick::GameMessages_InRace();
  if (SBX_GET(reset_effects_on_camera_cut)) {
    camera.cut_serial = subtick::CarTransforms_CameraCutSerial();
  }
  const uint32_t pass = camera.in_race ? kMainCamera : subtick::CarTransforms_MenuSceneCamera();
  g_frame_camera_pass = pass;
  g_frame_mirror_pass = 0;
  if (pass == 0) {
    return camera;
  }
  auto read = [&](uint32_t offset, float* out) {
    for (uint32_t i = 0; i < 16; i++) {
      uint32_t word = guest::LoadU32(base, pass + offset + 4 * i);
      std::memcpy(&out[i], &word, 4);
    }
  };
  read(kCameraView, camera.view);
  read(kCameraProjection, camera.projection);
  read(kCameraViewProjection, camera.view_projection);
  camera.valid = true;
  if (camera.in_race) {
    // The rear-view mirror resolves at 512x128 (kMirrorView), so its pass is
    // the first after 0 with a perspective projection of |P11 / P00| 4 (P00
    // may be negative, mirrored). Usually pass 3. Each new candidate set is
    // logged (up to 8).
    static std::set<std::string> logged_sets;
    std::string candidates;
    for (uint32_t index = 1; index < kCameraPasses; index++) {
      const uint32_t address = kMainCamera + index * kCameraPassSize;
      float projection[16];
      for (uint32_t i = 0; i < 16; i++) {
        uint32_t word = guest::LoadU32(base, address + kCameraProjection + 4 * i);
        std::memcpy(&projection[i], &word, 4);
      }
      const bool perspective = std::fabs(std::fabs(projection[11]) - 1.0f) < 1e-3f &&
                               std::fabs(projection[15]) < 1e-3f && projection[0] != 0.0f;
      if (!perspective) {
        continue;
      }
      const float aspect = std::fabs(projection[5] / projection[0]);
      candidates += std::format(" {} (aspect {:.2f}, P00 {:.3f})", index, aspect, projection[0]);
      if (!camera.mirror_valid && std::fabs(aspect - 4.0f) < 0.05f) {
        camera.mirror_valid = true;
        std::memcpy(camera.mirror_projection, projection, sizeof(projection));
        auto read_pass = [&](uint32_t offset, float* out) {
          for (uint32_t i = 0; i < 16; i++) {
            uint32_t word = guest::LoadU32(base, address + offset + 4 * i);
            std::memcpy(&out[i], &word, 4);
          }
        };
        read_pass(kCameraView, camera.mirror_view);
        read_pass(kCameraViewProjection, camera.mirror_view_projection);
        g_frame_mirror_pass = address;
        candidates += " <- mirror";
      }
    }
    if (logged_sets.size() < 8 && logged_sets.insert(candidates).second) {
      SBX_LOG_INFO_IF(log_camera_cuts,
                      "race camera passes with a perspective projection:{}",
                      candidates.empty() ? std::string(" none") : candidates);
    }
  }
  return camera;
}
#endif

// Tick replay draws the frames between this pass's tick and the next from
// its list: the pass was picked as a tick with no render-only passes after.
bool g_pass_between_ticks = false;
// Tick replay: the wait for the next tick happens after the next frame's
// kick (FramePacer_AfterFrameKick) instead of at the pass's end, so the list
// just recorded is drawn at once rather than a tick later.
bool g_tick_wait_after_kick = false;

void ReleaseTick(subtick::FramePacer& pacer) {
  pacer.WaitForNextTick();
  pacer.OnTickReleased();
  pacer.OnFrameStarted();
}

// Whether tick replay draws the frames between ticks (the render thread's
// own loop is running): the main loop then runs ticks only.
bool DrawsBetweenTicks() {
#ifdef SBX_RENDERER
  return subtick::TickReplay_Mode() == subtick::TickReplayMode::kOn &&
         renderer::Renderer_BetweenTicksLoop();
#else
  return false;
#endif
}

#ifdef SBX_RENDERER
// The debug camera (renderer/debug_camera.h) at a pass's start: a toggle
// turns it on (the game paused on the frame camera's pose) or off (the pass
// put back), either a cut for the renderer's history. While on, the input
// moves it.
void DebugCameraPass(uint8_t* base) {
  namespace debug_camera = renderer::debug_camera;
  subtick::FramePacer& pacer = subtick::GetFramePacer();
  if (debug_camera::TakeToggle()) {
    if (debug_camera::Active()) {
      subtick::CarTransforms_DebugCameraStop(base);
      debug_camera::Stop();
      pacer.SetPaused(false);
      subtick::CarTransforms_ViewCut();
    } else if (sbx::online::TickSync_Racing()) {
      renderer::overlay::Notify("Debug camera: not in an online race");
    } else {
      debug_camera::Pose pose;
      if (subtick::CarTransforms_DebugCameraStart(base, g_frame_camera_pass, pose)) {
        debug_camera::Start(pose);
        pacer.SetPaused(true);
        subtick::CarTransforms_ViewCut();
      } else {
        renderer::overlay::Notify("Debug camera: no 3D view here");
      }
    }
  }
  if (debug_camera::Active()) {
    debug_camera::Update();
  }
}
#endif

// Main thread, after the game's wait for the frame in flight.
void PaceNextPass(guest::Guest& g) {
  uint8_t* base = g.base;
  subtick::CarTransforms_EndFrame(base);
  subtick::FramePacer& pacer = subtick::GetFramePacer();
  if (g_tick_wait_after_kick) {
    // No kick since the last pass asked (the frame driver didn't run): the
    // tick it skipped is waited for here.
    g_tick_wait_after_kick = false;
    ReleaseTick(pacer);
  }
  bool finished_logic_pass = !subtick::GameMessages_IsRenderOnlyPass();
  subtick::GameMessages_OnPassFinished(base);
  if (finished_logic_pass) {
    subtick::Input_OnLogicPassFinished();
  }
  hooks::IntroMovie_OnPass();
#ifdef SBX_RENDERER
  DebugCameraPass(base);
#endif
  bool render_only;
  bool between_ticks = false;
  if (pacer.paused()) {
    // The debug camera: frames only, no ticks.
    pacer.WaitForPausedFrame();
    render_only = true;
  } else if (hooks::IntroMovie_HoldsGame()) {
    // The intro movie plays over a frozen front end: render-only at 30 Hz,
    // ticks still released so the pacer doesn't fall behind.
    pacer.WaitForNextTick();
    pacer.OnTickReleased();
    render_only = true;
  } else if ((subtick::GameMessages_InRace() || subtick::GameMessages_MenusSettled()) &&
             DrawsBetweenTicks()) {
    // Tick replay: ticks only; the render thread draws the frames between.
    // The tick is waited for after the next frame's kick.
    g_tick_wait_after_kick = true;
    render_only = false;
    between_ticks = true;
  } else if (subtick::GameMessages_InRace()) {
    render_only = pacer.WaitForNextFrame();  // false once the next tick is due
  } else if (subtick::GameMessages_MenusSettled()) {
    render_only = pacer.WaitForNextFrame();
  } else {
    pacer.WaitForNextTick();
    render_only = false;
  }
  if (!g_tick_wait_after_kick) {
    if (!render_only) {
      pacer.OnTickReleased();
    }
    pacer.OnFrameStarted();
  }
  g_pass_between_ticks = between_ticks;
  subtick::GameMessages_SetRenderOnlyPass(render_only);
  debug::FrameStateDiff_OnPassStart(base, render_only, subtick::GameMessages_InRace());
  if (render_only && !pacer.paused()) {
    subtick::Input_OnRenderOnlyPass(g, pacer.TickProgress());
  }
}

}  // namespace

void subtick::FramePacer_AfterFrameKick() {
  GetFramePacer().OnFrameKicked();
  if (!g_tick_wait_after_kick) {
    return;
  }
  g_tick_wait_after_kick = false;
  ReleaseTick(GetFramePacer());
}

// Renderer::WaitForFrame (sub_82092E60): r3 = renderer, main thread. The
// pass's command list is handed over first.
extern "C" GUEST_FUNC(sub_82092E60) {
  GUEST_FUNC_PROLOGUE();
#ifdef SBX_RENDERER
  {
    // While the debug camera holds the game (no ticks), tick replay takes
    // each pass's list as a tick's: kept and drawn as it is, one path.
    const bool logic_pass =
        !subtick::GameMessages_IsRenderOnlyPass() ||
        (subtick::GetFramePacer().paused() &&
         subtick::TickReplay_Mode() == subtick::TickReplayMode::kOn);
    const renderer::ListCamera camera = CaptureListCamera(base);
    // Tick replay's tags and the blend's ends (null when off).
    std::shared_ptr<const subtick::TickListInfo> info = subtick::TickTags_TakeList(
        ctx, base, logic_pass, camera.in_race, g_frame_camera_pass, g_frame_mirror_pass,
        g_pass_between_ticks && !subtick::GameMessages_IsRenderOnlyPass());
    renderer::Renderer_OnListHandedOver(logic_pass, camera, std::move(info));
  }
#endif
  {
    guest::Guest g(ctx, base);
    game::app::RendererWaitForFrame(g, ctx.r3.u32);
  }
  if (!SBX_GET(subtick)) {
#ifdef SBX_RENDERER
    subtick::GameMessages_OnPassFinished(base);  // tells when a race ends
    if (renderer::debug_camera::Active()) {  // subtick turned off: back to the game
      subtick::CarTransforms_DebugCameraStop(base);
      renderer::debug_camera::Stop();
      subtick::GetFramePacer().SetPaused(false);
    }
    if (renderer::debug_camera::TakeToggle()) {
      renderer::overlay::Notify("Debug camera: needs subtick");
    }
#endif
    // Turned off on a render-only pass (F4, mid-race): clear it, or Update
    // stays skipped.
    if (subtick::GameMessages_IsRenderOnlyPass()) {
      subtick::CarTransforms_EndFrame(base);
      subtick::GameMessages_SetRenderOnlyPass(false);
    }
    // The intro movie freezes the front end here too (30 Hz from
    // WaitForVblank below).
    hooks::IntroMovie_OnPass();
    if (hooks::IntroMovie_HoldsGame()) {
      subtick::GameMessages_SetRenderOnlyPass(true);
    }
    return;
  }
  uint32_t r1 = ctx.r1.u32;
  guest::Guest g(ctx, base);
  PaceNextPass(g);
  ctx.r1.u32 = r1;
}

// Renderer::DrawFrame (sub_82091FB0, render thread): r3 = renderer.
#ifdef SBX_RENDERER
void subtick::DrawFrame(guest::Guest& g, uint32_t driver) {
  renderer::Renderer_OnReplayStart();
  game::app::RendererDrawFrame(g, driver);
  renderer::Renderer_EndFrame();
}

extern "C" GUEST_FUNC(sub_82091FB0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  subtick::DrawFrame(g, ctx.r3.u32);
}
#endif

void subtick::WaitForVblank(guest::Guest& g, uint32_t output) {
  // The present interval's wait (sub_8229DD58) on the output's device.
  renderer::device::present::WaitForPresentInterval(
      g, guest::LoadU32(g.base, output + kVideoOutputDeviceOffset));
  // Without --subtick, hold 30 Hz here.
  if (!SBX_GET(subtick)) {
    subtick::FramePacer& pacer = subtick::GetFramePacer();
    pacer.WaitForNextTick();
    pacer.OnTickReleased();
  }
}

// VideoOutput::WaitForVblank (sub_82573638): r3 = the video output. The
// renderer gets no vblanks: keeps the device call, drops the 2-vblank wait.
extern "C" GUEST_FUNC(sub_82573638) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  subtick::WaitForVblank(g, ctx.r3.u32);
}
