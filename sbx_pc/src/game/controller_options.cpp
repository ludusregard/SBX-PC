// The controller options (player 1's pad: sliders, buttons and analog
// pages on the options' movie), shown by the type 2, 4, 6, 7 and 8 modes
// (--native_front_end, defined in title_screen.cpp). Their page set-ups and
// list helpers are the options screen's (options_pages.cpp).

#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/front_end_screens.h"
#include "game/game_modes.h"
#include "game/menu.h"
#include "game/options_load_save.h"
#include "game/options_pages.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"

SBX_SETTING_DECLARE(bool, native_front_end);

// An override's flag check: with the flag off the recompiled function runs.
#define SBX_CONTROLLER_FALLBACK(name)  \
  REX_FUNC_PROLOGUE();                 \
  if (!SBX_GET(native_front_end)) {    \
    __imp__##name(ctx, base);          \
    return;                            \
  }                                    \
  guest::Guest g(ctx, base);

namespace {

using game::FrontEndScreen;
using game::MenuCursor;
using game::OptionsScreen;
using game::ScreenPages;
using game::UiMovie;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::i32_be;
using guest::u32_be;

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }
ScreenPages* Pages() { return At<ScreenPages>(Global(game::kControllerPages)); }
MenuCursor* Cursor() { return At<MenuCursor>(Global(game::kControllerCursor)); }
OptionsScreen* Settings() { return At<OptionsScreen>(Global(game::kControllerSettings)); }
UiMovie* Movie() { return game::FindMovie(game::kOptionsMovie); }

// The machine's states.
constexpr uint32_t kStateClosing = 7;

// The pages (Draw) and steps (Update).
constexpr int32_t kSlidersPage = 0;
constexpr int32_t kButtonsPage = 1;
constexpr int32_t kAnalogPage = 2;
constexpr int32_t kSlidersMoveStep = 1;
constexpr int32_t kSlidersStepStep = 2;
constexpr int32_t kButtonsMoveStep = 5;
constexpr int32_t kButtonsChangeStep = 6;
constexpr int32_t kAnalogMoveStep = 9;
constexpr int32_t kAnalogChangeStep = 10;

// The pages' bottom rows (OK and Default; Default on the sliders page).
constexpr int32_t kSlidersDefaultRow = 3;
constexpr int32_t kButtonRows = 13;
constexpr int32_t kAnalogRows = 7;

constexpr uint32_t kSoundAccept = 0;
constexpr uint32_t kSoundMove = 4;

// The sliders page's named animations: the rows' highlights (346 to 348,
// Default's 350) and the slider's left and right moves.
constexpr int32_t kSliderRowNamed[] = {346, 347, 348, 350};
constexpr int32_t kSliderLeft = 297;
constexpr int32_t kSliderRight = 298;
// The buttons and analog pages': the rows' highlights, the bottom row's,
// the bottom row's leaving and the marks' (on the original's frame).
constexpr int32_t kButtonRowNamed = 581;
constexpr int32_t kButtonBottomNamed = 599;
constexpr int32_t kButtonBottomLeave = 597;
constexpr int32_t kButtonMarks = 530;
constexpr int32_t kAnalogRowNamed = 820;
constexpr int32_t kAnalogBottomNamed = 838;
constexpr int32_t kAnalogBottomLeave = 836;
constexpr int32_t kAnalogMarks = 769;
constexpr uint32_t kMarkCount = 13;

// The mode's message for Leave, by the mode type (2, 4, 6, 7, 8); 0 none.
uint32_t LeaveMessage() {
  switch (int32_t(Global(game::kGameMode))) {
    case 2:
    case 4:
    case 6:
    case 8: return 4;
    case 7: return 3;
    default: return 0;
  }
}

void PlayLooped(Guest& g, UiMovie* movie, int32_t named) {
  game::PlayNamed(g, movie, named);
  game::UiMovieMoveNamedAnimation(movie, named, true);
}

// A named animation played to its end at once.
void PlayToEnd(Guest& g, UiMovie* movie, int32_t named) {
  game::PlayNamed(g, movie, named, 1);
  game::UiMovieFinishNamed(g, movie, named);
}

bool StepSliders() {
  const MenuCursor* cursor = Cursor();
  const int32_t side = cursor->side;
  const uint32_t row = uint32_t(cursor->row);
  if (row >= 3 || (side != -1 && side != 1)) {
    return false;
  }
  i32_be& value = Settings()->sliders_2p[row];
  if (side == -1 ? value <= -10 : value >= 10) {
    return false;
  }
  value = value + side;
  return true;
}

// StepButtons and StepAnalog: the left or right asked kept in `step`; true
// unless on the bottom row.
bool StepList(u32_be OptionsScreen::*step, int32_t bottom_row) {
  const MenuCursor* cursor = Cursor();
  const int32_t side = cursor->side;
  const int32_t row = cursor->row;
  Settings()->*step = 0;
  if (side != -1 && side != 1) {
    return false;
  }
  Settings()->*step = uint32_t(side);
  return row != bottom_row;
}

// SetMarkY: the sliders page's Default mark's y.
void SetMarkY(int32_t y) {
  game::MovieNode* node = game::UiMovieFindNode(Movie(), 8, 5);
  game::MovieNode* mark = game::Child(At<game::MovieGroup>(AddressOf(node)), 0);
  game::Child(At<game::MovieGroup>(AddressOf(mark)), 0)->y = float(y);
}

// The open steps: the page's highlight looped.
uint32_t OpenPage(Guest& g, u32_be* started, int32_t named) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    PlayLooped(g, movie, named);
    *started = 1;
  }
  return 1;
}

uint32_t CloseSlidersPage(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const uint32_t row = uint32_t(Cursor()->row);
    if (row < 4) {
      game::UiMovieFinishNamed(g, movie, kSliderRowNamed[row]);
    }
    *started = 1;
  }
  return 1;
}

uint32_t CloseList(Guest& g, u32_be* started, int32_t rows, int32_t row_named, int32_t bottom_named) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t row = Cursor()->row;
    game::UiMovieFinishNamed(g, movie, row == rows ? bottom_named : row + row_named);
    *started = 1;
  }
  return 1;
}

// The sliders page's cursor moved: the row's highlight; leaving Default
// sets its mark; the slider's left or right move.
uint32_t MoveSlidersCursor(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started != 0) {
    return 1;
  }
  const MenuCursor* cursor = Cursor();
  const uint32_t previous = uint32_t(cursor->previous_row);
  const uint32_t row = uint32_t(cursor->row);
  if (previous < 4) {
    game::UiMovieFinishNamed(g, movie, kSliderRowNamed[previous]);
    if (previous == 3) {
      if (row == 0) {
        SetMarkY(0);
      } else if (row == 2) {
        SetMarkY(80);
      }
    }
  }
  if (row < 4) {
    PlayLooped(g, movie, kSliderRowNamed[row]);
  }
  game::UiMovieFinishNamed(g, movie, kSliderLeft);
  game::UiMovieFinishNamed(g, movie, kSliderRight);
  if (row != 3 && previous != 3) {
    const int32_t moved = Cursor()->moved;
    if (moved == 1) {
      game::PlayNamed(g, movie, kSliderRight);
    } else if (moved == -1) {
      game::PlayNamed(g, movie, kSliderLeft);
    }
  }
  *started = 1;
  return 1;
}

// The buttons and analog pages' cursor moved: the highlight from the row
// before to the row now (the bottom row's leaving played out; reaching it
// plays the row before's mark out, from the table on the original's frame).
uint32_t MoveListCursor(Guest& g, u32_be* started, int32_t rows, int32_t row_named, int32_t bottom_named,
                        int32_t bottom_leave, int32_t first_mark) {
  guest::StackFrame frame(g.ctx, 192);
  UiMovie* movie = Movie();
  const uint32_t marks = frame.Local(96);
  for (uint32_t i = 0; i < kMarkCount; i++) {
    *guest::Element<i32_be>(marks, i) = first_mark + int32_t(4 * i);
  }
  if (*started != 0) {
    return 1;
  }
  const MenuCursor* cursor = Cursor();
  const int32_t previous = cursor->previous_row;
  const int32_t row = cursor->row;
  if (previous < rows) {
    game::UiMovieFinishNamed(g, movie, previous + row_named);
  } else {
    game::UiMovieFinishNamed(g, movie, bottom_named);
    PlayToEnd(g, movie, bottom_leave);
  }
  if (row < rows) {
    PlayLooped(g, movie, row + row_named);
  } else {
    PlayToEnd(g, movie, *guest::Element<i32_be>(marks, uint32_t(previous)));
    PlayLooped(g, movie, bottom_named);
  }
  *started = 1;
  return 1;
}

uint32_t RefreshSlidersPage(Guest& g, u32_be* started) {
  if (*started == 0) {
    game::ShowControllerSliders(g);
    *started = 1;
  }
  return 1;
}

// The buttons page's value changed: the row's button code cycled (the
// sticks' and shoulders' rows by their own lists) to the left or right
// asked; the list and its clashes shown.
uint32_t ChangeButton(Guest& g, u32_be* started) {
  if (*started != 0) {
    return 1;
  }
  const uint32_t row = uint32_t(Cursor()->row);
  OptionsScreen* settings = Settings();
  i32_be* buttons = settings->buttons_2p;
  // The rows' slots (7 to 10 are stored out of order).
  i32_be* const slots[kButtonRows] = {&buttons[0], &buttons[1], &buttons[2], &buttons[3], &buttons[4],
                                      &buttons[5], &buttons[6], &buttons[10], &buttons[8], &buttons[9],
                                      &buttons[7], &buttons[11], &buttons[12]};
  if (row < uint32_t(kButtonRows)) {
    i32_be* slot = slots[row];
    const int32_t old_code = *slot;
    const uint32_t step = settings->unknown_720;
    int32_t code;
    if (row == 0 || row == 11) {
      code = int32_t(g.Call(sub_821B8B50, uint32_t(old_code), step));  // Controls::CycleButtonPair
    } else if (row < 3) {
      code = int32_t(g.Call(sub_821B8BC0, uint32_t(old_code), step));  // CycleButtonWide
    } else {
      code = int32_t(g.Call(sub_821B8A98, uint32_t(old_code), step));  // CycleButton
    }
    if (old_code != -1 && code != -1) {
      *slot = code;
      game::ShowControllerButtonList(g);
    }
  }
  game::ShowControllerButtonClashes(g);
  *started = 1;
  return 1;
}

uint32_t ChangeAnalog(Guest& g, u32_be* started) {
  if (*started != 0) {
    return 1;
  }
  const int32_t row = Cursor()->row;
  OptionsScreen* settings = Settings();
  i32_be* analog = settings->analog_2p;
  i32_be* const slots[kAnalogRows] = {&analog[0], &analog[1], &analog[2], &analog[3],
                                      &analog[5], &analog[4], &analog[6]};
  if (row >= 0 && row <= 6 && row != 4) {
    i32_be* slot = slots[row];
    const int32_t old_code = *slot;
    const int32_t code = int32_t(g.Call(sub_821B9258, uint32_t(old_code), settings->unknown_728));  // CycleAnalog
    if (old_code != -1 && code != -1) {
      *slot = code;
      game::ShowControllerAnalogList(g);
    }
  }
  game::ShowControllerAnalogClashes(g);
  *started = 1;
  return 1;
}

// The pages: a cursor move or left/right runs its step; accept on the
// bottom row puts the defaults back (sliders) or applies them (buttons,
// analog); accept elsewhere on the sliders page jumps to Default.
void SlidersPage(Guest& g) {
  MenuCursor* cursor = Cursor();
  game::MenuCursorUpdate(g, cursor);
  if (Cursor()->moved != 0) {
    game::StartTransition(Pages(), kSlidersMoveStep, game::kNoPage, kSlidersPage);
    game::PlayMenuSound(g, kSoundMove);
  } else if (StepSliders()) {
    game::StartTransition(Pages(), kSlidersStepStep, game::kNoPage, kSlidersPage);
    game::PlayMenuSound(g, kSoundMove);
  } else if (game::MenuCursorPressed(g, Cursor(), game::kMenuAccept)) {
    game::PlayMenuSound(g, kSoundAccept);
    MenuCursor* now = Cursor();
    if (now->row == kSlidersDefaultRow) {
      OptionsScreen* settings = Settings();
      const i32_be* defaults = At<i32_be>(AddressOf(settings->defaults) +
                                          (offsetof(OptionsScreen, sliders_2p) - offsetof(OptionsScreen, hud)));
      for (int i = 0; i < 3; i++) {
        settings->sliders_2p[i] = defaults[i];
      }
      game::ShowControllerSliders(g);
    } else {
      now->previous_row = now->row;
      now->row = kSlidersDefaultRow;
      game::StartTransition(Pages(), kSlidersMoveStep, game::kNoPage, kSlidersPage);
    }
  }
}

// The defaults' copy of a settings member (`defaults` has the edits' layout).
uint32_t DefaultOf(OptionsScreen* settings, size_t member) {
  return AddressOf(settings->defaults) + uint32_t(member - offsetof(OptionsScreen, hud));
}

void ButtonsPage(Guest& g) {
  game::MenuCursorUpdate(g, Cursor());
  if (Cursor()->moved != 0) {
    game::PlayMenuSound(g, kSoundMove);
    game::StartTransition(Pages(), kButtonsMoveStep, game::kNoPage, kButtonsPage);
  } else if (StepList(&OptionsScreen::unknown_720, kButtonRows)) {
    game::PlayMenuSound(g, kSoundMove);
    game::StartTransition(Pages(), kButtonsChangeStep, game::kNoPage, kButtonsPage);
  } else if (game::MenuCursorPressed(g, Cursor(), game::kMenuAccept)) {
    game::PlayMenuSound(g, kSoundAccept);
    if (Cursor()->row == kButtonRows) {
      OptionsScreen* settings = Settings();
      g.Call(sub_8258CB90, AddressOf(settings->buttons_2p), DefaultOf(settings, offsetof(OptionsScreen, buttons_2p)),
             uint32_t(sizeof(settings->buttons_2p)));  // memcpy
      game::ShowControllerButtonList(g);
      game::ShowControllerButtonClashes(g);
    }
  }
}

void AnalogPage(Guest& g) {
  game::MenuCursorUpdate(g, Cursor());
  if (Cursor()->moved != 0) {
    game::StartTransition(Pages(), kAnalogMoveStep, game::kNoPage, kAnalogPage);
    game::PlayMenuSound(g, kSoundMove);
  } else if (StepList(&OptionsScreen::unknown_728, kAnalogRows)) {
    game::StartTransition(Pages(), kAnalogChangeStep, game::kNoPage, kAnalogPage);
    game::PlayMenuSound(g, kSoundMove);
  } else if (game::MenuCursorPressed(g, Cursor(), game::kMenuAccept)) {
    game::PlayMenuSound(g, kSoundAccept);
    if (Cursor()->row == kAnalogRows) {
      OptionsScreen* settings = Settings();
      g.Call(sub_8258CB90, AddressOf(settings->analog_2p), DefaultOf(settings, offsetof(OptionsScreen, analog_2p)),
             uint32_t(sizeof(settings->analog_2p)));  // memcpy
      game::ShowControllerAnalogList(g);
      game::ShowControllerAnalogClashes(g);
    }
  }
}

}  // namespace

// ControllerOptions::OnEnter: the cursor (rows 0 to 6, player 1's) and the
// pages allocated; the movie counts as loaded (it's the options').
extern "C" REX_FUNC(sub_821B9630) {
  SBX_CONTROLLER_FALLBACK(sub_821B9630)
  FrontEndScreen* screen = At<FrontEndScreen>(ctx.r3.u32);
  screen->movie_loaded = 1;
  Global(game::kControllerCursor) = game::AllocPages(g, sizeof(MenuCursor));
  MenuCursor* cursor = Cursor();
  cursor->first_row = 0;
  cursor->last_row = 6;
  cursor->wraps = 0;
  cursor->row = 0;
  cursor->previous_row = 0;
  cursor->moved = 0;
  cursor->wrapped = 0;
  cursor->unknown_48 = 0;
  cursor->unknown_52 = 0;
  cursor->side = 0;
  cursor->player = 0;
  cursor->up_down_locked = 0;
  cursor->left_right_step_rows = 0;
  cursor->shoulders_step_rows = 0;
  Cursor()->player = 1;
  Global(game::kControllerPages) = game::AllocPages(g, sizeof(ScreenPages));
  ScreenPages* pages = Pages();
  pages->next = 0;
  pages->page = 0;
  pages->unknown_8 = 0;
  pages->unknown_24 = 0;
  pages->unknown_20 = game::kNoPage;
  pages->pending = game::kNoPage;
}

// ControllerOptions::Show: no page, no step.
extern "C" REX_FUNC(sub_821B9770) {
  SBX_CONTROLLER_FALLBACK(sub_821B9770)
  game::HidePage(Pages());
}

// ControllerOptions::StepSliders, StepButtons and StepAnalog: true when the
// left or right asked was taken.
extern "C" REX_FUNC(sub_821B97A0) {
  SBX_CONTROLLER_FALLBACK(sub_821B97A0)
  ctx.r3.u64 = StepSliders() ? 1 : 0;
}

extern "C" REX_FUNC(sub_821B98C8) {
  SBX_CONTROLLER_FALLBACK(sub_821B98C8)
  ctx.r3.u64 = StepList(&OptionsScreen::unknown_720, kButtonRows) ? 1 : 0;
}

extern "C" REX_FUNC(sub_821B9AB0) {
  SBX_CONTROLLER_FALLBACK(sub_821B9AB0)
  ctx.r3.u64 = StepList(&OptionsScreen::unknown_728, kAnalogRows) ? 1 : 0;
}

// ControllerOptions::Leave: closing; the mode told.
extern "C" REX_FUNC(sub_821BE080) {
  SBX_CONTROLLER_FALLBACK(sub_821BE080)
  At<FrontEndScreen>(ctx.r3.u32)->machine.state = kStateClosing;
  const uint32_t message = LeaveMessage();
  if (message != 0) {
    game::QueueMessage(At<game::MessageDispatcher>(ctx.r4.u32), message);
  }
}

// The steps: r3 the step's started word.
extern "C" REX_FUNC(sub_821BE110) {
  SBX_CONTROLLER_FALLBACK(sub_821BE110)
  ctx.r3.u64 = OpenPage(g, At<u32_be>(ctx.r3.u32), kSliderRowNamed[0]);
}

extern "C" REX_FUNC(sub_821BE1A0) {
  SBX_CONTROLLER_FALLBACK(sub_821BE1A0)
  ctx.r3.u64 = CloseSlidersPage(g, At<u32_be>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_821BE240) {
  SBX_CONTROLLER_FALLBACK(sub_821BE240)
  ctx.r3.u64 = OpenPage(g, At<u32_be>(ctx.r3.u32), kButtonRowNamed);
}

extern "C" REX_FUNC(sub_821BE2D0) {
  SBX_CONTROLLER_FALLBACK(sub_821BE2D0)
  ctx.r3.u64 = MoveListCursor(g, At<u32_be>(ctx.r3.u32), kButtonRows, kButtonRowNamed, kButtonBottomNamed,
                              kButtonBottomLeave, kButtonMarks);
}

extern "C" REX_FUNC(sub_821BE458) {
  SBX_CONTROLLER_FALLBACK(sub_821BE458)
  ctx.r3.u64 = CloseList(g, At<u32_be>(ctx.r3.u32), kButtonRows, kButtonRowNamed, kButtonBottomNamed);
}

extern "C" REX_FUNC(sub_821BE4D8) {
  SBX_CONTROLLER_FALLBACK(sub_821BE4D8)
  ctx.r3.u64 = OpenPage(g, At<u32_be>(ctx.r3.u32), kAnalogRowNamed);
}

extern "C" REX_FUNC(sub_821BE568) {
  SBX_CONTROLLER_FALLBACK(sub_821BE568)
  ctx.r3.u64 = MoveListCursor(g, At<u32_be>(ctx.r3.u32), kAnalogRows, kAnalogRowNamed, kAnalogBottomNamed,
                              kAnalogBottomLeave, kAnalogMarks);
}

extern "C" REX_FUNC(sub_821BE6F0) {
  SBX_CONTROLLER_FALLBACK(sub_821BE6F0)
  ctx.r3.u64 = CloseList(g, At<u32_be>(ctx.r3.u32), kAnalogRows, kAnalogRowNamed, kAnalogBottomNamed);
}

// ControllerOptions::SetMarkY: r3 the y.
extern "C" REX_FUNC(sub_821BE770) {
  SBX_CONTROLLER_FALLBACK(sub_821BE770)
  SetMarkY(ctx.r3.s32);
}

// ControllerOptions::Page0 to Page2
extern "C" REX_FUNC(sub_821C3FC0) {
  SBX_CONTROLLER_FALLBACK(sub_821C3FC0)
  SlidersPage(g);
}

extern "C" REX_FUNC(sub_821C4110) {
  SBX_CONTROLLER_FALLBACK(sub_821C4110)
  ButtonsPage(g);
}

extern "C" REX_FUNC(sub_821C4210) {
  SBX_CONTROLLER_FALLBACK(sub_821C4210)
  AnalogPage(g);
}

extern "C" REX_FUNC(sub_821C4308) {
  SBX_CONTROLLER_FALLBACK(sub_821C4308)
  ctx.r3.u64 = MoveSlidersCursor(g, At<u32_be>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_821C44D8) {
  SBX_CONTROLLER_FALLBACK(sub_821C44D8)
  ctx.r3.u64 = RefreshSlidersPage(g, At<u32_be>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_821C4520) {
  SBX_CONTROLLER_FALLBACK(sub_821C4520)
  ctx.r3.u64 = ChangeButton(g, At<u32_be>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_821C4678) {
  SBX_CONTROLLER_FALLBACK(sub_821C4678)
  ctx.r3.u64 = ChangeAnalog(g, At<u32_be>(ctx.r3.u32));
}

// ControllerOptions::Draw: the page from the table on its frame (an index
// past it reads the frame's words, as the original).
extern "C" REX_FUNC(sub_821C6468) {
  SBX_CONTROLLER_FALLBACK(sub_821C6468)
  const uint32_t messages = ctx.r4.u32;
  guest::StackFrame frame(g.ctx, 112);
  const uint32_t table = frame.Local(80);
  constexpr uint32_t kPages[] = {0x821C3FC0, 0x821C4110, 0x821C4210};
  for (uint32_t i = 0; i < 3; i++) {
    *guest::Element<u32_be>(table, i) = kPages[i];
  }
  const int32_t page = Pages()->page;
  if (page != game::kNoPage) {
    g.CallAddress(*guest::Element<u32_be>(table, uint32_t(page)), messages);
  }
}

// ControllerOptions::Update: the step from the table on its frame to its
// end.
extern "C" REX_FUNC(sub_821C64D8) {
  SBX_CONTROLLER_FALLBACK(sub_821C64D8)
  guest::StackFrame frame(g.ctx, 176);
  g.Call(sub_821611F0, 100u, 30u, 0u, 0x8200A5D0u);  // Does nothing.
  const uint32_t table = frame.Local(80);
  constexpr uint32_t kSteps[] = {0x821BE110, 0x821C4308, 0x821C44D8, 0x821BE1A0, 0x821BE240, 0x821BE2D0,
                                 0x821C4520, 0x821BE458, 0x821BE4D8, 0x821BE568, 0x821C4678, 0x821BE6F0};
  for (uint32_t i = 0; i < 12; i++) {
    *guest::Element<u32_be>(table, i) = kSteps[i];
  }
  ScreenPages* pages = Pages();
  const int32_t step = pages->pending;
  if (step == game::kNoPage) {
    return;
  }
  if (step < 0 || g.CallAddress(*guest::Element<u32_be>(table, uint32_t(step)), AddressOf(&pages->unknown_24)) != 0) {
    game::FinishTransition(Pages());
  }
}
