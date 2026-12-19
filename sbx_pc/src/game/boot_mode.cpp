// Native boot mode (--native_boot_mode): the boot movies, BootMode's set-up
// and next-mode query, the modes' next-mode delegates, and the screen
// machines' constructor.

#include "base/settings.h"
#include "game/game_modes.h"
#include "game/mode_tick.h"
#include "game/race_camera.h"
#include "hooks/native_calls.h"

SBX_SETTING_BOOL(native_boot_mode, true, "Overrides", "Menus and UI",
                 "Boot mode and the screen machines.");

namespace {

using game::BootMachine;
using game::BootMode;
using game::BootMovies;
using game::kBootMovies;
using game::Mode;
using game::NextMode;
using game::ScreenMachine;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::u32_be;

bool On() { return SBX_GET(native_boot_mode); }

// The mode another screen asked for (13 for none), and whether the movie
// is paused.
constexpr uint32_t kModeAsked = 0x826B5888;
constexpr uint32_t kNoModeAsked = 13;
constexpr uint32_t kMoviePaused = 0x826B5884;
constexpr uint32_t kPadsBlocked = 0x826B7420;

struct PlayerMapper {
  u32_be mapper;
  u32_be state;  // 1: not reading.
};
GUEST_SIZE(PlayerMapper, 8);
constexpr uint32_t kPlayerMappers = 0x826AA860;
constexpr uint32_t kCurrentPlayer = 0x826AA884;

constexpr uint32_t kBootFadeScreen = 0x82001BE4;

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }
BootMovies* Movies() { return At<BootMovies>(kBootMovies); }

constexpr uint32_t kMessageUpdate = 0;
constexpr uint32_t kMessageMovieDone = 1;

// Boot::StartMovie (state 0, Update)
void StartMovie(Guest& g) {
  BootMovies* movies = Movies();
  g.Call(sub_820A45D0, uint32_t(movies->movies[movies->index]));  // Movies::Play
  const uint32_t screen = Global(kBootFadeScreen);
  movies->index = movies->index + 1;
  game::ScreenFadesFadeIn(screen, 0, 0, 0, 0);
}

// Boot::EndMovie (state 1, message 1)
void EndMovie(Guest& g) {
  g.Call(sub_820A4618);  // Movies::Stop
  g.Call(sub_820A4660);  // Movies::Release
}

// Boot::WaitForMovie (state 1, Update)
void WaitForMovie(Guest& g, BootMachine* machine, game::MessageDispatcher* dispatcher) {
  constexpr uint32_t kActionPressedSlot = 10;
  constexpr uint32_t kSkipAction = 152;
  bool end = false;
  if (int32_t(Movies()->skippable) != 0) {
    PlayerMapper* player = guest::Element<PlayerMapper>(kPlayerMappers, Global(kCurrentPlayer));
    if (int32_t(player->state) != 1 &&
        (g.CallVirtual(At<void>(player->mapper), kActionPressedSlot, kSkipAction) & 0xFF) != 0) {
      end = true;
    }
  }
  if (int32_t(g.Call(sub_820A4678)) == 1 && int32_t(machine->movie_started) == 1) {  // Movies::IsFinished
    end = true;
  }
  if (end) {
    game::ScreenFadesFadeOut(1, 0, 0, 0, 0);
    game::QueueMessage(dispatcher, kMessageMovieDone);
  }
  if (int32_t(g.Call(sub_820A4678)) == 1 && int32_t(machine->movie_started) == 0) {
    g.Call(sub_820A4600);  // Movies::Start
    machine->movie_started = 1;
  }
}

constexpr uint32_t kStateStart = 0;
constexpr uint32_t kStatePlaying = 1;
constexpr uint32_t kStateDone = 2;  // BootNextMode moves on.
constexpr uint32_t kStay = 0;       // A transition's next state: unchanged.

// The handlers' guest addresses (this file's natives).
constexpr uint32_t kStartMovie = 0x82107CB8;    // Boot::StartMovie
constexpr uint32_t kEndMovie = 0x82107D20;      // Boot::EndMovie
constexpr uint32_t kWaitForMovie = 0x82107D80;  // Boot::WaitForMovie

constexpr game::Transition kBootTransitions[] = {
    {kStateStart, kMessageUpdate, kStartMovie, kStatePlaying},
    {kStatePlaying, kMessageUpdate, kWaitForMovie, kStay},
    {kStatePlaying, kMessageMovieDone, kEndMovie, kStateDone},
};

// BootMachine::Init: leaves the state as it was.
void InitBootMachine(Guest& g, BootMachine* machine) {
  static constexpr game::FunctorSlots kSlots[] = {
      {164, 196}, {132, 228}, {100, 260}};
  game::AddTransitionsOnFrame(g, &machine->machine, AddressOf(machine), kBootTransitions, kSlots, 336);
  machine->movie_started = 0;
}

// BootMode::Init (slot 0)
void InitBootMode(Guest& g, BootMode* mode) {
  guest::StackFrame frame(g.ctx, 112);  // The original's, so BootMachine::Init's sits where its did.
  InitBootMachine(g, &mode->machine);
  game::AddMessageHandler(mode->mode.dispatcher(), &mode->machine.machine);
  game::SetNextModeDelegate(&mode->mode);
  Global(kModeAsked) = kNoModeAsked;
  Global(kMoviePaused) = 0;
}

// BootMode::NextMode (slot 6): the boot mode repeats while a movie is left.
void BootNextMode(Guest& g, NextMode* answer, BootMode* mode) {
  answer->mode = 0;
  const uint32_t was_paused = Global(kMoviePaused);
  answer->change = 0;
  const bool paused = int32_t(At<u32_be>(kPadsBlocked)[0]) != 0 ||
                      int32_t(At<u32_be>(kPadsBlocked)[1]) != 0 ||
                      int32_t(Global(kModeAsked)) != int32_t(kNoModeAsked);
  Global(kMoviePaused) = paused ? 1 : 0;
  if (int32_t(was_paused) != (paused ? 1 : 0)) {
    if (paused) {
      g.Call(sub_820A4630);  // Movies::Pause
    } else {
      g.Call(sub_820A4648);  // Movies::Resume
    }
  }
  game::QueueMessage(mode->mode.dispatcher(), kMessageUpdate);
  g.Call(sub_82106478, mode->mode.dispatcher());  // GameMessages::Dispatch (wrapped)
  if (int32_t(mode->machine.machine.state) != 2) {
    return;
  }
  uint32_t next = Global(kModeAsked);
  if (int32_t(next) == int32_t(kNoModeAsked)) {
    BootMovies* movies = Movies();
    constexpr uint32_t kBootModeType = 3;
    next = movies->index < BootMovies::kCount &&
                   int32_t(movies->movies[movies->index]) != int32_t(BootMovies::kEnd)
               ? kBootModeType
               : uint32_t(movies->next_mode);
  }
  answer->mode = next;
  answer->change = 1;
}

}  // namespace

// ScreenMachine::ScreenMachine
void game::ConstructScreenMachine(Guest& g, ScreenMachine* machine) {
  (void)g;
  ConstructStateTable(&machine->machine);
  machine->machine.count = 0;
  machine->machine.state = 0;
  for (u32_be& word : machine->unknown_9608) {
    word = 0;
  }
}

#define SBX_BOOT_MODE_FALLBACK(name)   \
  REX_FUNC_PROLOGUE();                 \
  if (!On()) {                         \
    __imp__##name(ctx, base);          \
    return;                            \
  }                                    \
  Guest g(ctx, base);

namespace game {

}  // namespace game

// ScreenMachine::ScreenMachine
extern "C" REX_FUNC(sub_82107480) {
  SBX_BOOT_MODE_FALLBACK(sub_82107480)
  ScreenMachine* machine = At<ScreenMachine>(ctx.r3.u32);
  game::ConstructScreenMachine(g, machine);
  ctx.r3.u64 = AddressOf(machine);
}

// BootMachine::Init
extern "C" REX_FUNC(sub_82107EF8) {
  SBX_BOOT_MODE_FALLBACK(sub_82107EF8)
  InitBootMachine(g, At<BootMachine>(ctx.r3.u32));
}

// The boot machine's handlers.
extern "C" REX_FUNC(sub_82107CB8) {  // Boot::StartMovie
  SBX_BOOT_MODE_FALLBACK(sub_82107CB8)
  StartMovie(g);
}

extern "C" REX_FUNC(sub_82107D20) {  // Boot::EndMovie
  SBX_BOOT_MODE_FALLBACK(sub_82107D20)
  EndMovie(g);
}

// Boot::WaitForMovie (sub_82107D80), from title_screen.cpp's override.
void hooks::NativeBootMode_WaitForMovie(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_82107D80(ctx, base);
    return;
  }
  Guest g(ctx, base);
  WaitForMovie(g, At<BootMachine>(ctx.r3.u32), At<game::MessageDispatcher>(ctx.r4.u32));
}

// The boot mode's +32 interface: slot 0 asks for a mode, slot 1 ends the
// movie, slot 2 takes back the mode asked for.
extern "C" REX_FUNC(sub_82107D48) {
  SBX_BOOT_MODE_FALLBACK(sub_82107D48)
  const int32_t number = ctx.r4.s32;
  Global(kModeAsked) = number >= 2 && number <= 3 ? 12 : 4;
  ctx.r3.u64 = 1;
}

extern "C" REX_FUNC(sub_82107EA8) {
  SBX_BOOT_MODE_FALLBACK(sub_82107EA8)
  Mode* mode = At<Mode>(ctx.r3.u32 - uint32_t(offsetof(Mode, member2_vtable)));
  game::QueueMessage(mode->dispatcher(), kMessageMovieDone);
}

extern "C" REX_FUNC(sub_82107D70) {
  SBX_BOOT_MODE_FALLBACK(sub_82107D70)
  Global(kModeAsked) = kNoModeAsked;
}

// BootMode::Init (slot 0)
extern "C" REX_FUNC(sub_82108090) {
  SBX_BOOT_MODE_FALLBACK(sub_82108090)
  InitBootMode(g, At<BootMode>(ctx.r3.u32));
}

// BootMode::NextMode (slot 6)
extern "C" REX_FUNC(sub_82108140) {
  SBX_BOOT_MODE_FALLBACK(sub_82108140)
  NextMode* answer = At<NextMode>(ctx.r3.u32);
  BootNextMode(g, answer, At<BootMode>(ctx.r4.u32));
  ctx.r3.u64 = AddressOf(answer);
}

// Mode::NextModeThunk (the delegates' function): a tail call.
extern "C" REX_FUNC(sub_8214F480) {
  SBX_BOOT_MODE_FALLBACK(sub_8214F480)
  const uint32_t mode = ctx.r4.u32;
  const uint32_t vtable = *At<u32_be>(mode);
  g.CallAddress(At<u32_be>(vtable)[Mode::kNextModeSlot], ctx.r3.u32, mode);
}

// ModeDelegate::Invoke (slot 0)
extern "C" REX_FUNC(sub_82243B88) {
  SBX_BOOT_MODE_FALLBACK(sub_82243B88)
  const uint32_t answer = ctx.r3.u32;
  const game::ModeDelegate* delegate = At<game::ModeDelegate>(ctx.r4.u32);
  guest::StackFrame frame(ctx, 112);
  const uint32_t own = frame.Local(80);
  const uint32_t result =
      g.CallAddress(delegate->function, own, uint32_t(delegate->object + delegate->adjustment));
  *At<NextMode>(answer) = *At<NextMode>(result);
  ctx.r3.u64 = answer;
}
