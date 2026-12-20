#include "subtick/game_messages.h"

#include "base/settings.h"
#include "debug/frame_state_diff.h"
#include "guest.h"
#include "hooks/autosave.h"
#include "hooks/title_screen.h"
#include "subtick/car_transforms.h"
#include "subtick/frame_pacer.h"
#include "subtick/per_frame_logic.h"

#ifdef SBX_RENDERER
#include "renderer/textures.h"
#endif

#include "base/log.h"
#include "game/app.h"
#include "game/game_modes.h"
#include "game/guest_types.h"
#include "game/race_scene.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <map>
#include <cstring>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <format>

SBX_SETTING_DECLARE(bool, subtick);
// The redraw_rival_logo setting is commented out in per_frame_logic.cpp;
// restore it there and SBX_GET it here to bring it back.
constexpr bool kRedrawRivalLogo = true;
SBX_SETTING_BOOL(log_message_handlers, false, "Logging", "Game",
                 "Update and Draw handler changes.");

namespace subtick {

namespace {

// The dispatcher object (r3 of sub_82106478).
constexpr uint32_t kHandlersOffset = 0;  // array of handler pointers
constexpr uint32_t kHandlerCountOffset = 200;
constexpr uint32_t kQueueOffset = 204;  // ring of messages
constexpr uint32_t kQueueCountOffset = 804;
constexpr uint32_t kQueueReadIndexOffset = 808;
constexpr uint32_t kQueueCapacity = 50;
constexpr uint32_t kMessageBytes = 12;  // id and two arguments

// The rival intro cutscene's Update handler: the one Update render-only
// passes still deliver, to redraw its logo.
constexpr uint32_t kRivalCutsceneHandler = 0x82157948;

constexpr uint32_t kDelegateInvoke = 0x8216F0F8;
constexpr uint32_t kMemberDelegateInvoke = 0x8222E468;

enum MessageId : uint32_t {
  kUpdate = 0,
  kDraw = 1,
};

bool g_render_only_pass = false;
bool g_delivering = false;
uint32_t g_handler_target = 0;
uint64_t g_ui_redrawn_pass = ~0ull;
// Menu logic passes in a row with the same scene mode (Scene::Draw's +64).
uint32_t g_scene_mode = 0;             // as the latest Scene::Draw saw it
uint32_t g_settled_mode = 0;           // as of the last logic pass
uint32_t g_menu_settled_passes = 0;
constexpr uint32_t kMenuSettledPasses = 2;

// The menus' state tables (StateTable, docs/menus.md): 48-byte entries from
// +0 (state +0, message id +4), count +9600, state +9604. A closing menu waits
// in a state whose only entry is message 3 (the garage's state 8). With frames
// between ticks that wait sometimes never ended (garage to course select or
// tuning shop), so while any handler waits so the menus run at 30 Hz. Over
// 10 s in such a state is taken as resting there.
constexpr uint32_t kStateEntryBytes = 48;
constexpr uint32_t kStateCount = 9600;
constexpr uint32_t kStateCurrent = 9604;
constexpr uint32_t kMaxStateEntries = 200;
constexpr uint32_t kClosedMessage = 3;
constexpr uint32_t kRestingPasses = 300;
struct HandlerState {
  uint32_t state = ~0u;
  uint32_t passes = 0;  // logic passes in it
};
std::map<uint32_t, HandlerState> g_handler_states;  // by handler object
std::vector<uint32_t> g_pass_handler_objects;       // delivered to this logic pass
bool g_menu_waiting = false;                        // as of the last logic pass
std::atomic<bool> g_menu_hold{false};               // GameMessages_HoldMenusAt30Hz
std::thread::id g_main_thread{};
bool g_race_draw_step_seen = false;  // during the current logic pass
bool g_in_race = false;              // as of the last logic pass
uint64_t g_passes = 0;
uint64_t g_logic_pass = 0;
// number * 2 + render-only, for the renderer's diagnostics.
std::atomic<uint64_t> g_pass_any_thread{0};
// --log_message_handlers: (message, target) this logic pass, and last logged.
std::vector<std::pair<uint32_t, uint32_t>> g_pass_handlers, g_logged_handlers;

void LogHandlersIfChanged() {
  std::sort(g_pass_handlers.begin(), g_pass_handlers.end());
  g_pass_handlers.erase(std::unique(g_pass_handlers.begin(), g_pass_handlers.end()),
                        g_pass_handlers.end());
  if (!g_pass_handlers.empty() && g_pass_handlers != g_logged_handlers) {
    std::string update, draw;
    for (auto [message, target] : g_pass_handlers) {
      std::string& list = message == kDraw ? draw : update;
      list += std::format(" {:08X}", target);
    }
    SBX_LOG_INFO("message handlers (pass {}): Update:{}; Draw:{}", g_passes,
                 update.empty() ? " none" : update, draw.empty() ? " none" : draw);
    g_logged_handlers = g_pass_handlers;
  }
  g_pass_handlers.clear();
}

// only_target, when set, delivers to that handler alone.
void Deliver(guest::Guest& g, uint32_t dispatcher, uint32_t message, uint32_t only_target = 0) {
  uint8_t* base = g.base;
  uint32_t handler_count = guest::LoadU32(base, dispatcher + kHandlerCountOffset);
  const bool note_objects = !g_render_only_pass && !g_in_race &&
                            std::this_thread::get_id() == g_main_thread;
  for (uint32_t i = 0; i < handler_count; i++) {
    if (note_objects) {
      g_pass_handler_objects.push_back(guest::LoadU32(base, dispatcher + kHandlersOffset + 4 * i));
    }
    // StateTable::Handle (sub_82106410) picks the object that handles this
    // message for handler i; its first virtual method takes it.
    const uint32_t picked =
        hooks::StateTableHandle(g, guest::LoadU32(base, dispatcher + kHandlersOffset + 4 * i), message);
    uint32_t object = guest::LoadU32(base, picked);
    uint32_t method = guest::LoadU32(base, guest::LoadU32(base, object));
    // Delegate::Invoke and MemberDelegate::Invoke keep the real target at +8.
    uint32_t target = (method == kDelegateInvoke || method == kMemberDelegateInvoke)
                          ? guest::LoadU32(base, object + 8)
                          : method;
    if (only_target != 0 && target != only_target) {
      continue;
    }
    if (SBX_GET(log_message_handlers) && !g_render_only_pass) {
      g_pass_handlers.emplace_back(guest::LoadU32(base, message), target);
    }
    debug::FrameStateDiff_Before(base);
    const uint32_t outer_target = g_handler_target;
    g_handler_target = target;
    g.CallAddress(method, object, dispatcher);
    g_handler_target = outer_target;
    debug::FrameStateDiff_After(base, "message handler", target);
  }
}

// A render-only pass in the menus. Their state tables tick on message 1
// (0 is their update and UI movies), so nothing is delivered. Update and Draw
// are consumed; other messages stay queued for the next logic pass. The last
// logic pass's UI movies are drawn again instead.
void DispatchMenuRenderOnly(guest::Guest& g, uint32_t dispatcher) {
  uint8_t* base = g.base;
  std::vector<std::array<uint32_t, 3>> kept;
  while (guest::LoadU32(base, dispatcher + kQueueCountOffset) != 0) {
    uint32_t count = guest::LoadU32(base, dispatcher + kQueueCountOffset);
    uint32_t read = guest::LoadU32(base, dispatcher + kQueueReadIndexOffset);
    guest::StoreU32(base, dispatcher + kQueueCountOffset, count - 1);
    guest::StoreU32(base, dispatcher + kQueueReadIndexOffset, read + 1);
    uint32_t slot = dispatcher + kQueueOffset + (read % kQueueCapacity) * kMessageBytes;
    std::array<uint32_t, 3> message{};
    for (uint32_t k = 0; k < 3; k++) {
      message[k] = guest::LoadU32(base, slot + 4 * k);
    }
    if (message[0] != kUpdate && message[0] != kDraw) {
      kept.push_back(message);
    }
  }
  for (const auto& message : kept) {  // back in the queue, in order
    uint32_t count = guest::LoadU32(base, dispatcher + kQueueCountOffset);
    uint32_t read = guest::LoadU32(base, dispatcher + kQueueReadIndexOffset);
    uint32_t slot = dispatcher + kQueueOffset + ((read + count) % kQueueCapacity) * kMessageBytes;
    for (uint32_t k = 0; k < 3; k++) {
      guest::StoreU32(base, slot + 4 * k, message[k]);
    }
    guest::StoreU32(base, dispatcher + kQueueCountOffset, count + 1);
  }
  if (g_ui_redrawn_pass != g_passes) {
    g_ui_redrawn_pass = g_passes;
    // The redraw can post messages (an animation ending, a menu stepping on)
    // that the next logic pass would take twice, hanging a garage sub-menu's
    // opening. The queue is put back as it was.
    constexpr uint32_t kQueueBytes = kQueueReadIndexOffset + 4 - kQueueOffset;
    std::array<uint8_t, kQueueBytes> queue;
    std::memcpy(queue.data(), base + dispatcher + kQueueOffset, kQueueBytes);
    const uint32_t count = guest::LoadU32(base, dispatcher + kQueueCountOffset);
    PerFrameLogic_RedrawMenuUiMovies(g);
    const int32_t posted = int32_t(guest::LoadU32(base, dispatcher + kQueueCountOffset) - count);
    if (posted != 0 && SBX_GET(log_message_handlers)) {
      SBX_LOG_INFO("message handlers (pass {}): the menus' redraw changed the queue by {} "
                   "message(s); put back",
                   g_passes, posted);
    }
    std::memcpy(base + dispatcher + kQueueOffset, queue.data(), kQueueBytes);
  }
}

// Whether a handler waits in a closing state (see kClosedMessage).
bool WaitsForClosedMessage(uint8_t* base, uint32_t object, uint32_t state) {
  const uint32_t count = std::min(guest::LoadU32(base, object + kStateCount), kMaxStateEntries);
  bool closed = false;
  for (uint32_t i = 0; i < count; i++) {
    const uint32_t entry = object + i * kStateEntryBytes;
    if (guest::LoadU32(base, entry) != state) {
      continue;
    }
    const uint32_t message = guest::LoadU32(base, entry + 4);
    if (message == kUpdate || message == kDraw) {
      return false;
    }
    closed = closed || message == kClosedMessage;
  }
  return closed;
}

void NoteMenuWaits(uint8_t* base) {
  std::sort(g_pass_handler_objects.begin(), g_pass_handler_objects.end());
  g_pass_handler_objects.erase(
      std::unique(g_pass_handler_objects.begin(), g_pass_handler_objects.end()),
      g_pass_handler_objects.end());
  bool waiting = false;
  uint32_t waiting_object = 0, waiting_state = 0;
  for (uint32_t object : g_pass_handler_objects) {
    if (object == 0) {
      continue;
    }
    HandlerState& handler = g_handler_states[object];
    const uint32_t state = guest::LoadU32(base, object + kStateCurrent);
    if (state != handler.state) {
      handler.state = state;
      handler.passes = 0;
    } else if (handler.passes < kRestingPasses) {
      handler.passes++;
    }
    if (handler.passes < kRestingPasses && WaitsForClosedMessage(base, object, state)) {
      waiting = true;
      waiting_object = object;
      waiting_state = state;
    }
  }
  if (waiting != g_menu_waiting && SBX_GET(log_message_handlers)) {
    if (waiting) {
      SBX_LOG_INFO("message handlers (pass {}): handler {:08X} waits in state {} for message 3; "
                   "the menus run at 30 Hz until it comes",
                   g_passes, waiting_object, waiting_state);
    } else {
      SBX_LOG_INFO("message handlers (pass {}): no handler waits for message 3", g_passes);
    }
  }
  g_menu_waiting = waiting;
  g_pass_handler_objects.clear();
}

void DispatchMessages(guest::Guest& g, uint32_t dispatcher) {
  uint8_t* base = g.base;
  const bool main_thread = std::this_thread::get_id() == g_main_thread;
  if (g_render_only_pass && main_thread && !g_in_race) {
    DispatchMenuRenderOnly(g, dispatcher);
    return;
  }
  // The original's frame (stwu r1,-144(r1)), with the message copied to +80.
  guest::StackFrame frame(g.ctx, 144);
  uint32_t message = frame.Local(80);
  while (guest::LoadU32(base, dispatcher + kQueueCountOffset) != 0) {
    uint32_t count = guest::LoadU32(base, dispatcher + kQueueCountOffset);
    uint32_t read = guest::LoadU32(base, dispatcher + kQueueReadIndexOffset);
    guest::StoreU32(base, dispatcher + kQueueCountOffset, count - 1);
    guest::StoreU32(base, dispatcher + kQueueReadIndexOffset, read + 1);
    uint32_t slot = dispatcher + kQueueOffset + (read % kQueueCapacity) * kMessageBytes;
    for (uint32_t k = 0; k < kMessageBytes; k += 4) {
      guest::StoreU32(base, message + k, guest::LoadU32(base, slot + k));
    }
    if (guest::LoadU32(base, message) == kUpdate && g_render_only_pass && main_thread) {
      // Render-only: only the rival intro cutscene's handler runs.
      if (kRedrawRivalLogo) {
        Deliver(g, dispatcher, message, kRivalCutsceneHandler);
      }
      continue;
    }
    const bool outer = g_delivering;  // a dispatch from inside a handler
    g_delivering = outer || main_thread;
    // F3's draw step time: the main thread's outermost Draw messages.
    const bool timed = main_thread && !outer && guest::LoadU32(base, message) == kDraw;
    const FramePacer::Clock::time_point start =
        timed ? FramePacer::Clock::now() : FramePacer::Clock::time_point{};
    Deliver(g, dispatcher, message);
    if (timed) {
      GetFramePacer().AddDrawTime(FramePacer::Clock::now() - start);
    }
    g_delivering = outer;
  }
}

}  // namespace

void GameMessages_OnPassFinished(uint8_t* base) {
  if (g_render_only_pass) {
    return;
  }
  if (SBX_GET(log_message_handlers)) {
    LogHandlersIfChanged();
  }
  // A logic pass decides whether we're in a race.
#ifdef SBX_RENDERER
  if (g_in_race && !g_race_draw_step_seen) {
    renderer::TextureCache_RaceLeft();
  }
#endif
  g_in_race = g_race_draw_step_seen;
  g_race_draw_step_seen = false;
  if (g_in_race) {
    g_pass_handler_objects.clear();
    g_menu_waiting = false;
  } else {
    NoteMenuWaits(base);
  }
  if (g_in_race || g_scene_mode != g_settled_mode || g_menu_waiting ||
      g_menu_hold.load(std::memory_order_relaxed)) {
    g_menu_settled_passes = 0;
  } else if (g_menu_settled_passes < kMenuSettledPasses) {
    g_menu_settled_passes++;
  }
  g_settled_mode = g_scene_mode;
}

void GameMessages_SetRenderOnlyPass(bool render_only) {
  g_main_thread = std::this_thread::get_id();
  g_passes++;
  g_render_only_pass = render_only;
  if (!render_only) {
    g_logic_pass = g_passes;
  }
  g_pass_any_thread.store(g_passes * 2 + (render_only ? 1 : 0), std::memory_order_relaxed);
}

bool GameMessages_IsRenderOnlyPass() {
  return g_render_only_pass;
}

bool GameMessages_Delivering() {
  return g_delivering;
}

uint32_t GameMessages_HandlerTarget() {
  return g_handler_target;
}

void GameMessages_HoldMenusAt30Hz(bool hold) {
  g_menu_hold.store(hold, std::memory_order_relaxed);
}

bool GameMessages_MenusSettled() {
  return !g_in_race && g_menu_settled_passes >= kMenuSettledPasses;
}

bool GameMessages_InRace() {
  return g_in_race;
}

uint64_t GameMessages_PassNumber() {
  return g_passes;
}

uint64_t GameMessages_LastLogicPass() {
  return g_logic_pass;
}

void GameMessages_PassFromAnyThread(uint64_t& number, bool& render_only, bool& main_thread) {
  uint64_t packed = g_pass_any_thread.load(std::memory_order_relaxed);
  number = packed >> 1;
  render_only = packed & 1;
  main_thread = std::this_thread::get_id() == g_main_thread;
}

}  // namespace subtick

void subtick::DispatchGameMessages(guest::Guest& g, uint32_t dispatcher) {
  PPCContext& ctx = g.ctx;
  uint8_t* base = g.base;
  ctx.r3.u64 = dispatcher;
  if (!SBX_GET(subtick) && !SBX_GET(log_message_handlers)) {
    game::GameMessagesDispatch(g, guest::At<game::MessageDispatcher>(dispatcher));
    return;
  }
  subtick::DispatchMessages(g, dispatcher);
}

// GameMessages::Dispatch (sub_82106478): r3 = the dispatcher. Replaced with
// the same steps when Update may be skipped or handlers logged.
extern "C" GUEST_FUNC(sub_82106478) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  subtick::DispatchGameMessages(g, ctx.r3.u32);
}

// Scene::Draw (sub_82098E68): r3 = the scene. Calls the mode object's (+64)
// vtable slot 5.
extern "C" GUEST_FUNC(sub_82098E68) {
  GUEST_FUNC_PROLOGUE();
  subtick::g_scene_mode = ctx.r3.u32 ? guest::LoadU32(base, ctx.r3.u32 + 64) : 0;
  if (SBX_GET(log_message_handlers)) {
    static uint32_t last_mode = 0, last_draw = 0;
    uint32_t scene = ctx.r3.u32;
    uint32_t mode = scene ? guest::LoadU32(base, scene + 64) : 0;
    uint32_t vtable = mode ? guest::LoadU32(base, mode) : 0;
    // Only a vtable in the image's data is read through.
    uint32_t draw = (vtable >= 0x82000000u && vtable < 0x82A00000u)
                        ? guest::LoadU32(base, vtable + 5 * 4)
                        : 0;
    if (mode != last_mode || draw != last_draw) {
      SBX_LOG_INFO("message handlers: scene {:08X} mode {:08X} (vtable {:08X}), its draw {:08X}",
                   scene, mode, vtable, draw);
      last_mode = mode;
      last_draw = draw;
    }
  }
  guest::Guest g(ctx, base);
  game::app::DrawScene(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

void subtick::RaceDrawStep(guest::Guest& g, uint32_t scene) {
  uint8_t* base = g.base;
  subtick::g_race_draw_step_seen = true;
  hooks::Autosave_OnRaceDrawn();  // a day of racing, for --autosave
  // Order: this frame's camera passes, then the race overlays recorded with
  // them, then the cars blended for the step.
  subtick::CarTransforms_RebuildCamera(g);
  subtick::PerFrameLogic_RecordRaceOverlays(g);
  auto restores = subtick::CarTransforms_BlendAll(base);
  subtick::CarTransforms_DrawStepBegin();
  game::RaceDrawStep(g, guest::At<game::RaceScene>(scene));
  subtick::CarTransforms_DrawStepEnd();
  subtick::CarTransforms_RestoreAll(base, restores);
}

// Race::DrawStep (sub_82159540): noted to tell races from menus.
extern "C" GUEST_FUNC(sub_82159540) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  subtick::RaceDrawStep(g, ctx.r3.u32);
}
