// Autosave: saves when the player is back at the garage's top menu after a day
// of racing or after a shop or car menu. The game itself only saves from the
// System menu or the save / load menu.
//
// Garage menus are handler objects with a state at +9604, driven through
// StateTable::Handle (sub_82106410; its override in title_screen.cpp calls
// Autosave_OnDispatch):
// - A menu opens on its open message in state 9 (dormant). The System menu
//   (14) saves on its own; the rival list (21) changes nothing.
// - The garage top is the object PostRace::Check (sub_8218C240) runs for.
//   When it becomes active again (state 5) or takes message 6, the menu that
//   just closed decides whether to save.
// - A race drawn after the first garage entry marks a day of racing, so the
//   title screen's attract race doesn't count.
//
// The save goes through SaveGame::Write (sub_8228CEE8), so the file is a
// manual save's. Skipped when sub_8228CDD0 answers 1 (no storage device).
//
// TODO: confirm with --log_autosave the open ids, that the top's activation
// is seen, and SaveGame::Status's values.

#include "hooks/autosave.h"

#include "base/settings.h"
#include "guest.h"
#include "game/save_interface.h"

#ifdef SBX_RENDERER
#include "renderer/overlay.h"
#endif

#include "base/log.h"

#include <chrono>
#include <cstdio>

SBX_SETTING_BOOL(autosave, false, "Game", "Saves",
                 "Saves on returning to the garage menu after a race or shop.");
SBX_SETTING_BOOL(log_autosave, false, "Logging", "Game", "Garage menu changes and autosave calls.");

namespace {

using Clock = std::chrono::steady_clock;

// A handler object's state (StateTable).
constexpr uint32_t kStateOffset = 9604;
constexpr uint32_t kActive = 5;
constexpr uint32_t kDormant = 9;
// StateTable's "no entry" (returned by sub_82106380).
constexpr uint32_t kNoEntry = 0x826B5848;
// Message 6: back to the garage top.
constexpr uint32_t kBackToTop = 6;

// sub_8228CDD0's answer when nothing runs.
constexpr uint32_t kDeviceIdle = 3;
constexpr auto kSaveTimeout = std::chrono::seconds(20);
// How long a pending autosave waits for a running save to finish.
constexpr auto kBusyTimeout = std::chrono::seconds(10);
// About once a tick.
constexpr auto kPollInterval = std::chrono::milliseconds(30);

const char* MenuName(uint32_t open_message) {
  switch (open_message) {
    case 10: return "car shop";
    case 12: return "tuning shop";
    case 18:
    case 19: return "car setup";
    case 23: return "garage car";
    case 28: return "number plate";
    default: return nullptr;
  }
}

enum class Phase { kIdle, kPending, kSaving };

uint32_t g_garage_top = 0;      // the garage top's handler object
bool g_garage_seen = false;     // a garage has been entered this session
bool g_raced = false;           // a race was drawn since the top was last active
uint32_t g_last_menu = 0;       // the open message of the last garage menu opened
Phase g_phase = Phase::kIdle;
const char* g_reason = "";
Clock::time_point g_phase_start{};
Clock::time_point g_last_poll{};
uint32_t g_last_device = UINT32_MAX;
bool g_in_autosave = false;  // the save calls below are ours
bool g_left_idle = false;    // the device has left idle since the write

void Notify(const char* text) {
#ifdef SBX_RENDERER
  renderer::overlay::Notify(text);
#else
  (void)text;
#endif
}

// SaveGame's device state for player 0 (sub_8228CDD0), as the autosave's call.
uint32_t AutosaveDeviceState(guest::Guest& g) {
  g_in_autosave = true;
  const uint32_t state = hooks::SaveGameDeviceState(g, 0);
  g_in_autosave = false;
  return state;
}

void MarkPending(const char* reason) {
  if (!SBX_GET(autosave)) {
    return;
  }
  if (g_phase == Phase::kSaving) {
    SBX_LOG_INFO("autosave: {}: a save is already running; not saving again", reason);
    return;
  }
  g_phase = Phase::kPending;
  g_reason = reason;
  g_phase_start = Clock::now();
  SBX_LOG_INFO("autosave: back at the garage top {}; saving", reason);
}

// Follows the save as the game's save / load menu does: Write with the device
// at 3 (idle), then only reads the device state, which runs 7, 5, 6 and back to
// 3. SaveGame::Status stays 0 for these saves, and calling the pump
// (sub_8228CE40) or SaveGame::Finish around a write hangs a later manual save.
void Step(guest::Guest& g) {
  const auto now = Clock::now();
  if (now - g_last_poll < kPollInterval) {
    return;
  }
  g_last_poll = now;
  const bool log = SBX_GET(log_autosave);
  const auto elapsed = [&] {
    return std::chrono::duration_cast<std::chrono::milliseconds>(now - g_phase_start).count();
  };

  if (g_phase == Phase::kPending) {
    const uint32_t device = AutosaveDeviceState(g);
    if (device == 1) {
      SBX_LOG_WARN("autosave: not saved: no save device (sub_8228CDD0 answered 1)");
      Notify("Autosave skipped: no save device");
      g_phase = Phase::kIdle;
      return;
    }
    if (device != kDeviceIdle) {
      if (now - g_phase_start > kBusyTimeout) {
        SBX_LOG_WARN("autosave: not saved: the save device stayed busy (state {})", device);
        g_phase = Phase::kIdle;
      } else if (log) {
        SBX_LOG_INFO("autosave: waiting: device state {}", device);
      }
      return;
    }
    SBX_LOG_INFO("autosave: saving ({})", g_reason);
    g_in_autosave = true;
    hooks::SaveGameWrite(g);
    g_in_autosave = false;
    g_phase = Phase::kSaving;
    g_phase_start = now;
    g_last_device = UINT32_MAX;
    g_left_idle = false;
    return;
  }

  if (g_phase != Phase::kSaving) {
    return;
  }
  const uint32_t device = AutosaveDeviceState(g);
  if (device != g_last_device) {
    if (log) {
      SBX_LOG_INFO("autosave: device state {} after {} ms", device, elapsed());
    }
    g_last_device = device;
  }
  if (device != kDeviceIdle) {
    g_left_idle = true;
  } else if (g_left_idle) {
    g_phase = Phase::kIdle;
    SBX_LOG_INFO("autosave: saved ({}, {} ms)", g_reason, elapsed());
    Notify("Saved");
    return;
  }
  if (device == 1 || now - g_phase_start > kSaveTimeout) {
    g_phase = Phase::kIdle;
    SBX_LOG_WARN("autosave: the save didn't finish (device state {}); the game may not be "
                 "saved",
                 device);
    Notify("Autosave failed");
  }
}

void OnBackAtTop() {
  if (const char* menu = MenuName(g_last_menu)) {
    static thread_local char reason[48];
    std::snprintf(reason, sizeof(reason), "after the %s", menu);
    MarkPending(reason);
  } else if (g_raced) {
    MarkPending("after racing");
  }
  g_last_menu = 0;
  g_raced = false;
}

}  // namespace

namespace hooks {

void Autosave_OnGarageTopLoadStep(uint32_t garage_top) {
  if (garage_top != g_garage_top && SBX_GET(log_autosave)) {
    SBX_LOG_INFO("autosave: the garage top is {:08X}", garage_top);
  }
  g_garage_top = garage_top;
  g_garage_seen = true;
}

void Autosave_OnRaceDrawn() {
  if (g_garage_seen) {
    g_raced = true;
  }
  g_last_menu = 0;  // message ids mean other things in races
}

}  // namespace hooks

namespace hooks {

bool Autosave_Watching() { return SBX_GET(autosave) || SBX_GET(log_autosave); }

// After StateTable::Handle (sub_82106410), with its answer, the table entry.
void Autosave_OnDispatch(guest::Guest& g, uint32_t object, uint32_t id, uint32_t before,
                         uint32_t entry) {
  const bool log = SBX_GET(log_autosave);
  const uint32_t after = guest::LoadU32(g.base, object + kStateOffset);
  const bool found = entry != kNoEntry;
  const bool top = object != 0 && object == g_garage_top;

  if (log && ((found && id > 1) || before != after)) {
    SBX_LOG_INFO("autosave: {:08X}{} message {} in state {} -> {}{}", object,
                 top ? " (garage top)" : "", id, before, after, found ? "" : " (no entry)");
  }
  if (found && before == kDormant && MenuName(id)) {
    g_last_menu = id;
  }
  if (top && ((after == kActive && before != kActive) || (found && id == kBackToTop))) {
    OnBackAtTop();
  }
  if (top && after == kActive && g_phase != Phase::kIdle) {
    Step(g);
  }
}

}  // namespace hooks

// --log_autosave's trace of the save functions, game's and ours, by caller
// (the adapters' return address; 0 from native code). Repeats of the same
// caller and answer aren't logged.

namespace {

struct TraceKey {
  uint32_t lr = 0, result = UINT32_MAX;
};

void Trace(TraceKey& last, const char* name, uint32_t lr, uint32_t result) {
  if (!SBX_GET(log_autosave) || (last.lr == lr && last.result == result)) {
    return;
  }
  last = {lr, result};
  SBX_LOG_INFO("autosave trace: {} from {:08X} ({}) -> {}", name, lr,
               g_in_autosave ? "autosave" : "game", result);
}

}  // namespace

#define SBX_TRACE_SAVE_CALL(name, label, typed, untraced)                     \
  uint32_t hooks::typed(guest::Guest& g, uint32_t player, uint32_t caller) { \
    static TraceKey last;                                                    \
    const uint32_t result = game::untraced(g, player);                       \
    Trace(last, label, caller, result);                                      \
    return result;                                                           \
  }                                                                          \
  extern "C" GUEST_FUNC(name) {                                              \
    GUEST_FUNC_PROLOGUE();                                                   \
    guest::Guest g(ctx, base);                                               \
    ctx.r3.u64 = hooks::typed(g, ctx.r3.u32, uint32_t(ctx.lr));              \
  }

SBX_TRACE_SAVE_CALL(sub_8228CDD0, "SaveGame::SlotState (sub_8228CDD0)", SaveGameDeviceState,
                    SaveInterfaceDeviceState)
SBX_TRACE_SAVE_CALL(sub_8228CE08, "SaveGame::Failure (sub_8228CE08)", SaveGameFailure,
                    SaveInterfaceStatus)
SBX_TRACE_SAVE_CALL(sub_8228CE40, "SaveGame::AcknowledgeFailure (sub_8228CE40)",
                    SaveGameAcknowledgeFailure, SaveInterfacePump)
SBX_TRACE_SAVE_CALL(sub_8228CD98, "SaveGame::RequestDevice (sub_8228CD98)", SaveGameRequestDevice,
                    SaveInterfaceFinish)
SBX_TRACE_SAVE_CALL(sub_8228CFA8, "SaveGame::Read (sub_8228CFA8)", SaveGameRead, SaveInterfaceRead)

// SaveGame::Write (sub_8228CEE8): also logs the device state before it.
void hooks::SaveGameWrite(guest::Guest& g, uint32_t caller) {
  if (SBX_GET(log_autosave)) {
    const uint32_t state = game::SaveInterfaceDeviceState(g, 0);
    SBX_LOG_INFO("autosave trace: SaveGame::Write from {:08X} ({}), device state {}", caller,
                 g_in_autosave ? "autosave" : "game", state);
  }
  game::SaveInterfaceWrite(g);
}

extern "C" GUEST_FUNC(sub_8228CEE8) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  hooks::SaveGameWrite(g, uint32_t(ctx.lr));
}
