// The boot up to the title screen and the title's idle wait before the attract
// race: --skip_cutscenes and --attract_after_s for automated runs,
// --log_boot_modes to see the sequence. The front end's state objects are at
// [0x8280DE3C], [0x8280DE40] and [0x8280DE44], created when the boot movie ends.
//
// --skip_cutscenes is read by src/movies/movie.cpp: every game movie opens as a
// missing file would, so it ends at once. Failing the game's own open of the
// movie file instead shows the dirty disc error.

#include "hooks/title_screen.h"

#include "base/settings.h"
#include "hooks/autosave.h"
#include "game/app.h"
#include "game/game_modes.h"
#include "game/title_screen.h"

#include "guest.h"
#include "base/log.h"


#include <format>
#include <string>

SBX_SETTING_BOOL(log_boot_modes, false, "Logging", "Game",
                 "Front-end state changes and boot movie wait.");
SBX_SETTING_BOOL(skip_cutscenes, false, "Game", "Title", "");
SBX_SETTING_INT(attract_after_s, 0, "Game", "Title",
                "Title screen wait before the attract race. 0: game default (20).");

namespace {

constexpr uint32_t kFrontEndPointers[] = {0x8280DE3C, 0x8280DE40, 0x8280DE44};
constexpr uint32_t kTitleScreenPointer = 0x8280DE44;
constexpr uint32_t kIdleTicksOffset = 36;
constexpr int32_t kAttractTicks = 600;
constexpr int32_t kTicksPerSecond = 30;

}  // namespace

// TitleScreen::Update (sub_8221FC48): counts idle ticks in +36 and at 600 sets
// +4 to 5, loading an attract race. With --attract_after_s the counter jumps to
// one short of the limit once it reaches the wait.
// The native update reads neither argument.
void hooks::TitleScreenUpdate(guest::Guest& g, [[maybe_unused]] uint32_t dispatcher,
                              [[maybe_unused]] uint32_t screen) {
  uint8_t* base = g.base;
  int32_t after = SBX_GET(attract_after_s) * kTicksPerSecond;
  uint32_t title = guest::LoadU32(base, kTitleScreenPointer);
  int32_t before = title ? int32_t(guest::LoadU32(base, title + kIdleTicksOffset)) : 0;
  game::TitleScreenUpdate(g);
  if (!title || guest::LoadU32(base, kTitleScreenPointer) != title) {
    return;
  }
  int32_t now = int32_t(guest::LoadU32(base, title + kIdleTicksOffset));
  if (after <= 0) {
    return;
  }
  if (now == before + 1 && now >= after && now < kAttractTicks - 1) {
    guest::StoreU32(base, title + kIdleTicksOffset, uint32_t(kAttractTicks - 1));
  }
}

extern "C" GUEST_FUNC(sub_8221FC48) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  hooks::TitleScreenUpdate(g, ctx.r3.u32, ctx.r4.u32);
}

// Scene::Update (sub_82098DF0): r3 = the scene. Hooked for --log_boot_modes.
extern "C" GUEST_FUNC(sub_82098DF0) {
  GUEST_FUNC_PROLOGUE();
  if (SBX_GET(log_boot_modes)) {
    static std::string last;
    std::string now;
    for (uint32_t pointer : kFrontEndPointers) {
      uint32_t object = guest::LoadU32(base, pointer);
      now += std::format(" [{:08X}]={:08X}:", pointer, object);
      for (uint32_t i = 0; object && i < 24; i += 4) {
        now += std::format(" {}", int32_t(guest::LoadU32(base, object + i)));
      }
    }
    if (now != last) {
      SBX_LOG_INFO("boot modes:{}", now);
      last = now;
    }
  }
  guest::Guest g(ctx, base);
  game::app::UpdateScene(g, ctx.r3.u32);
}

// StateTable::Handle (sub_82106410): r3 a handler set, r4 the message (id at
// +0). Looks up the set's state (+9604) and the message in its table
// (sub_82106380) and moves to the entry's next state (+28) if it has one.
// Hooked for --log_boot_modes and autosave. The native code's answer (the
// entry) back.
uint32_t hooks::StateTableHandle(guest::Guest& g, uint32_t set, uint32_t message_address) {
  PPCContext& ctx = g.ctx;
  uint8_t* base = g.base;
  game::StateTable* table = guest::At<game::StateTable>(set);
  const game::Message* message_object = guest::At<game::Message>(message_address);
  const bool log = SBX_GET(log_boot_modes);
  const bool autosave = hooks::Autosave_Watching();
  if (!log && !autosave) {
    return guest::AddressOf(game::StateTableHandleMessage(table, message_object));
  }
  uint32_t message = guest::LoadU32(base, message_address);
  uint32_t before = guest::LoadU32(base, set + 9604);
  const uint32_t entry = guest::AddressOf(game::StateTableHandleMessage(table, message_object));
  uint32_t after = guest::LoadU32(base, set + 9604);
  if (log && after != before) {
    SBX_LOG_INFO("boot modes: handler set {:08X} state {} -> {} on message {}", set, before,
                 after, message);
  }
  if (autosave) {
    hooks::Autosave_OnDispatch(g, set, message, before, entry);
  }
  return entry;
}

extern "C" GUEST_FUNC(sub_82106410) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = hooks::StateTableHandle(g, ctx.r3.u32, ctx.r4.u32);
}

// Boot::WaitForMovie (sub_82107D80): run each tick while the logo movie plays.
// Ends on a button press if skippable, or when Movie::IsFinished returns 1 and
// this+9608 is 1. Wrapped for --log_boot_modes.
extern "C" GUEST_FUNC(sub_82107D80) {
  GUEST_FUNC_PROLOGUE();
  if (SBX_GET(log_boot_modes)) {
    SBX_LOG_INFO("boot modes: movie wait, this {:08X} +9608 {}", ctx.r3.u32,
                 guest::LoadU32(base, ctx.r3.u32 + 9608));
  }
  guest::Guest g(ctx, base);
  game::BootWaitForMovie(g, guest::At<game::BootMachine>(ctx.r3.u32),
                         guest::At<game::MessageDispatcher>(ctx.r4.u32));
}

