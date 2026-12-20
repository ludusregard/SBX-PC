// The type 12 (online) mode's screens: the menu
// (Type12Screen3, UI movie 32) over the garage stand with the player's car,
// and the leaderboard (Type12Screen8, UI movie 42).

#include "game/type12_screens.h"
#include "game/race_states.h"
#include "game/c_runtime.h"

#include "base/settings.h"
#include "game/car_spec.h"
#include "game/front_end_movies.h"
#include "game/game_modes.h"
#include "game/garage_stage.h"
#include "game/menu.h"
#include "game/mode_tick.h"
#include "game/network.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/save_data.h"
#include "game/stand_models.h"
#include "game/threads.h"
#include "game/type67_modes.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "game/xapi.h"
#include "online/sockets.h"
#include "renderer/buffers.h"
#include "subtick/per_frame_logic.h"

#include <cstddef>
#include <cstring>


namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Guest;


u32_be& Global(uint32_t address) { return *At<u32_be>(address); }

// ---- The menu (Type12Screen3)

constexpr uint32_t kMenuMovie = 32;
constexpr uint32_t kMenuMovieAsset = 22581;
constexpr uint32_t kMenuWaitMovie = 33;  // WaitForMovie waits on this one.

// .rdata: the rows' help strings (961, 963, 962, 919).
constexpr uint32_t kRowHelp = 0x82011430;
constexpr uint32_t kFadePasses = 0x82001BE4;     // 5
constexpr uint32_t kFadeOutPasses = 0x82001BE8;  // 15

// Another screen's block: the menu clears its +8 when a row is picked.
constexpr uint32_t kOtherBlock = 0x8280F188;
constexpr uint32_t kHelpShown = 0x8280F1AC;  // Cleared when the last row is picked.

// The menu's rows: the last is the help page.
constexpr int32_t kLastRow = 3;
constexpr int32_t kRowHighlights = 7;  // Named 7 on: the rows' highlights.

// Machine states.
constexpr uint32_t kStateOpen = 1;
constexpr uint32_t kStateStart = 4;
constexpr uint32_t kStateClosing = 7;
constexpr uint32_t kStatePicked = 8;
constexpr uint32_t kStateDormant = 9;

ScreenPages* MenuPages() { return At<ScreenPages>(Global(kType12MenuPages)); }
MenuCursor* MenuCursorOf() { return At<MenuCursor>(Global(kType12MenuCursor)); }
Type12MenuData* MenuData() { return At<Type12MenuData>(Global(kType12MenuData)); }
UiMovie* MenuMovie() { return FindMovie(kMenuMovie); }
GarageStageHolder* StandHolder() { return At<StandScreens>(Global(kStandScreens))->holder; }

uint32_t RowHelp(int32_t row) { return *At<u32_be>(kRowHelp + 4 * uint32_t(row)); }

void HideNode(Guest& g, UiMovie* movie, int32_t scene, int32_t node) {
  UiMovieHideNode(movie, scene, node);  // UiMovie::HideNode
}
void ShowNode(Guest& g, UiMovie* movie, int32_t scene, int32_t node) {
  UiMovieShowNode(movie, scene, node);  // UiMovie::ShowNode
}
void SetNodeTexture(Guest& g, UiMovie* movie, int32_t scene, int32_t node, uint32_t entry) {
  UiMovieSetNodeTexture(movie, scene, node, entry);  // UiMovie::SetNodeTexture
}
void SetPlates(Guest& g, GarageStageHolder* holder, uint32_t plates) {
  GarageStageSetPlates(holder, plates);  // GarageStage::SetPlates
}
void SetDrawWord(Guest& g, GarageStageHolder* holder, uint32_t word) {
  GarageStageSetDrawWord(g, holder, word);  // GarageStage::SetDrawWord
}

// Scene 2's help line: the row's text, scrolled from its start.
void ShowRowHelp(Guest& g, UiMovie* movie, int32_t row) {
  SetSceneText(g, movie, 2, 0, RowHelp(row));
  UiMovieScrollText(g, movie, 2, 0u, 1u);
  UiMovieRestartTextScroll(g, movie, 2, 0u);
}

// The garage stand's car from the menu's car (a copy built on `frame` at
// `saved` and `car`, as the original's frame holds them): refreshed and set
// on the stage with its plates.
void SetStandCar(Guest& g, const guest::StackFrame& frame, uint32_t saved, uint32_t car_at,
                 int16_t pick) {
  GarageStageHolder* holder = StandHolder();
  Car* car = At<Car>(frame.Local(car_at));
  race_setup::InitCar(g, car);
  renderer::Memcpy(g, AddressOf(car), frame.Local(saved), SavedCar::kCarBytes);  // memcpy
  car->unknown_3888 = car->unknown_3888 | 1;
  RefreshCar(g, *car);
  SetPlates(g, holder, Global(kType12Plates));
  GarageStageSetCar(g, holder, AddressOf(car), int32_t(pick));  // GarageStage::SetCar
}

}  // namespace

// Type12Screen3::Create (sub_8225BA10): the pages, the cursor (rows 0 to 3,
// wrapping) and the data.
void Type12MenuCreate(Guest& g, FrontEndScreen* screen) {
  screen->movie_loaded = 0;
  const uint32_t pages_address = AllocPages(g, sizeof(ScreenPages));
  Global(kType12MenuPages) = pages_address;
  ScreenPages* pages = At<ScreenPages>(pages_address);
  pages->next = 0;
  pages->page = 0;
  pages->unknown_8 = 0;
  pages->unknown_20 = -1;
  pages->pending = -1;
  pages->unknown_24 = 0;

  const uint32_t cursor_address = AllocPages(g, sizeof(MenuCursor));
  Global(kType12MenuCursor) = cursor_address;
  MenuCursor* cursor = At<MenuCursor>(cursor_address);
  cursor->first_row = 0;
  cursor->wraps = 1;
  cursor->row = 0;
  cursor->previous_row = 0;
  cursor->last_row = kLastRow;
  cursor->moved = 0;
  cursor->wrapped = 0;
  cursor->unknown_48 = 0;
  cursor->unknown_52 = 0;
  cursor->side = 0;
  cursor->player = 0;
  cursor->up_down_locked = 0;
  cursor->left_right_step_rows = 0;
  cursor->shoulders_step_rows = 0;

  const uint32_t data_address = AllocPages(g, sizeof(Type12MenuData));
  Global(kType12MenuData) = data_address;
  Type12MenuData* data = At<Type12MenuData>(data_address);
  data->filled = 0;
  data->unknown_4 = 0;
  data->next_page = -1;
  data->next_step = -1;
  data->stand_loaded = 0;
  data->stage_busy = 0;
  screen->unknown_9624 = 0;
  screen->unknown_9628 = 0;
  screen->unknown_9632 = 0;
  screen->machine.state = screen->open_at_start != 0 ? kStateOpen : kStateDormant;
}

// Type12Screen3::Destroy (sub_8225BB28): the machine to 14 or 15 by what the
// screen was left for; the blocks freed.
void Type12MenuDestroy(Guest& g, FrontEndScreen* screen) {
  const Type12MenuData* data = MenuData();
  if (data != nullptr && data->unknown_4 != 0) {
    screen->machine.state = 14;
  }
  if (screen->unknown_9624 == 1) {
    screen->machine.state = 14;
  } else if (screen->unknown_9632 == 1) {
    screen->machine.state = 15;
  }
  FreePages(g, Global(kType12MenuPages));
  FreePages(g, Global(kType12MenuCursor));
  FreePages(g, Global(kType12MenuData));
  Global(kType12MenuPages) = 0;
  Global(kType12MenuCursor) = 0;
  Global(kType12MenuData) = 0;
}

// Type12Screen3::WaitForMovie (sub_8225BBD8)
void Type12MenuWaitForMovie(FrontEndScreen* screen) {
  if (screen->movie_loaded == 0 && UiMoviesIsLoaded(kMenuWaitMovie)) {
    screen->movie_loaded = 1;
  }
  // Every 15 passes the original calls an empty function here.
  Global(kType12MenuTicks) = Global(kType12MenuTicks) + 1;
  if (screen->movie_loaded != 0) {
    screen->machine.state = screen->open_at_start != 0 ? kStateDormant : kStateStart;
  }
}

// Type12Screen3::Reenter (sub_8225BC90, message 9 while dormant): back to
// the menu (transition 4 once filled, else the opening), or the movie
// opened again.
void Type12MenuReenter(FrontEndScreen* screen) {
  if (screen->movie_loaded == 0) {
    screen->machine.state = kStateOpen;
    return;
  }
  StartTransition(MenuPages(), MenuData()->filled != 0 ? 4 : 0, 1, 0);
  screen->machine.state = kStateStart;
}

// Messages 39 and 40: the page and step message 38 applies.
void Type12MenuQueueHelp() {
  MenuData()->next_page = 3;
  MenuData()->next_step = 3;
}
void Type12MenuQueueMenu() {
  MenuData()->next_page = 0;
  MenuData()->next_step = -1;
}

// Type12Screen3::ApplyQueued (sub_8225BD30, message 38): the queued page
// shown (through its step when one is queued); the help node hidden.
void Type12MenuApplyQueued(Guest& g) {
  ScreenPages* pages = MenuPages();
  Type12MenuData* data = MenuData();
  const int32_t page = data->next_page;
  const int32_t step = data->next_step;
  if (page != pages->page) {
    pages->unknown_8 = pages->page;
  }
  pages->pending_after = kNoPage;
  if (step == kNoPage) {
    pages->page = page;
    pages->pending = kNoPage;
  } else {
    pages->pending = step;
    pages->next = page;
    pages->page = kNoPage;
  }
  MenuData()->next_page = kNoPage;
  MenuData()->next_step = kNoPage;
  HideNode(g, MenuMovie(), 1, 1);
}

// Type12Screen3::Unload (sub_8225BDD8, message 23)
void Type12MenuUnload(Guest& g, FrontEndScreen* screen) {
  UiMovieFinishAll(g, MenuMovie());
  if (screen->deletes_movie != 0) {
    UiMoviesDelete(g, kMenuMovie);
    screen->movie_loaded = 0;
  }
}

// Type12Screen3::Picked (sub_8225BE40, message 3 once closed): the row's
// message to the mode (11, 7, 10 or 5), the system request's kind set for
// rows 0, 1 and 3 (row 3 also frees the match, OnlineMatchFree); the machine waits.
void Type12MenuPicked(Guest& g, FrontEndScreen* screen, MessageDispatcher* dispatcher) {
  OnlineMatch* request = At<OnlineMatch>(Global(kSystemRequest));
  uint32_t message = 0;
  switch (uint32_t(MenuCursorOf()->row)) {
    case 0:
      message = 11;
      request->next_request = 0;
      break;
    case 1:
      message = 7;
      request->next_request = 1;
      break;
    case 2:
      message = 10;
      break;
    case 3:
      request->next_request = 3;
      OnlineMatchFree(g);
      message = 5;
      break;
    default:
      return;
  }
  QueueMessage(dispatcher, message);
  screen->machine.state = kStateDormant;
}

// Type12Screen3::Leave (sub_8225BF30, message 4): the movie finished and
// deleted, the mode told.
void Type12MenuLeave(Guest& g, FrontEndScreen* screen, MessageDispatcher* dispatcher) {
  screen->machine.state = kStateClosing;
  UiMovie* movie = MenuMovie();
  if (AddressOf(movie) != 0) {
    UiMovieFinishAll(g, movie);
  }
  UiMoviesDelete(g, kMenuMovie);
  QueueMessage(dispatcher, ScreenMessage::kClose);
}

// Type12Screen3::Fill (sub_8225BFE0): the rows' texts, the stand's car from
// the menu's car, the help nodes and the row's help. The cars are built on
// the original's frame.
void Type12MenuFill(Guest& g) {
  guest::StackFrame frame(g.ctx, 6032);
  constexpr uint32_t kSaved = 112;
  constexpr uint32_t kCar = 2080;
  static constexpr uint32_t kRowTexts[4] = {109, 110, 309, 115};
  UiMovie* movie = MenuMovie();
  for (uint32_t i = 0; i < 4; i++) {
    SetSceneText(g, movie, 4, 5 + i, kRowTexts[i]);
  }
  GarageStageHolder* holder = StandHolder();
  renderer::Memcpy(g, frame.Local(kSaved), kType12Car, uint32_t(sizeof(SavedCar)));  // memcpy
  SetStandCar(g, frame, kSaved, kCar, int16_t(At<Car>(frame.Local(kSaved))->unknown_0));
  SetDrawWord(g, holder, 0);
  SetNodeTexture(g, movie, 1, 4, 0);
  SetNodeTexture(g, movie, 1, 5, 0);
  HideNode(g, movie, 1, 1);
  HideNode(g, movie, 1, 2);
  HideNode(g, movie, 1, 10);
  ShowRowHelp(g, movie, MenuCursorOf()->row);
  MenuData()->filled = 1;
  MenuData()->unknown_4 = 0;
  MenuData()->stand_loaded = 0;
}

// Type12Screen3::Start (sub_8225C5D8, state 4): the stand's model made for
// the menu's car if it has none, the stage's command 14 and plates, the menu
// filled; transition 0 (then 1) to page 0.
void Type12MenuStart(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);
  GarageStageHolder* holder = StandHolder();
  if (holder->stage->has_model == 0) {
    const uint32_t block = CarModelBlock(uint32_t(At<Car>(kType12Car)->car_id));  // CarModels::BlockOf
    GarageStageMakeModel(g, holder, block, 1u);  // GarageStage::MakeModel
  }
  GarageStageCommand(g, holder, 14u);  // GarageStage::Command
  SetPlates(g, holder, 1);
  Type12MenuFill(g);
  StartTransition(MenuPages(), 0, 1, 0);
}

// Type12Screen3::PlaceHighlight (sub_8225C450): the rows' highlight at `y`.
void Type12MenuPlaceHighlight(uint32_t y) {
  const float position = float(y);
  UiMovieFindNode(MenuMovie(), 4, 0)->y = position;
}

// Type12Screen3::ShowBusy and HideBusy (sub_8225C4C0, sub_8225C558): the
// stage's busy animation (named 46) while it loads, with its frames (47, 48).
void Type12MenuShowBusy(Guest& g) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = MenuMovie();
  FinishNamed(g, movie, 47);
  FinishNamed(g, movie, 48);
  PlayNamed(g, movie, 47);
  PlayNamed(g, movie, 46);
  LoopLastStarted(g, movie);
}
void Type12MenuHideBusy(Guest& g) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = MenuMovie();
  FinishNamed(g, movie, 47);
  FinishNamed(g, movie, 48);
  PlayNamed(g, movie, 48);
  FinishNamed(g, movie, 46);
}

// Page 0, Type12Screen3::MenuPage (sub_8225C688): the cursor's input. Accept
// on the help row shows the help page (message 19), on another row closes
// the menu (transition 3, page 3); back moves to the help row.
void Type12MenuPage(Guest& g, MessageDispatcher* dispatcher) {
  guest::StackFrame frame(g.ctx, 160);
  constexpr uint32_t kSoundAccept = 0;
  constexpr uint32_t kSoundBack = 2;
  constexpr uint32_t kSoundMoved = 4;
  MenuCursorUpdate(g, MenuCursorOf());
  if (MenuCursorPressed(g, MenuCursorOf(), kMenuAccept)) {
    PlayMenuSound(g, kSoundAccept);
    if (MenuCursorOf()->row == kLastRow) {
      Global(kHelpShown) = 0;
      ScreenPages* pages = MenuPages();
      const int32_t page = pages->page;
      if (page != 2) {
        pages->unknown_8 = page;
      }
      pages->page = 2;
      pages->pending = kNoPage;
      pages->pending_after = kNoPage;
      QueueMessage(dispatcher, 19);
      UiMovie* movie = MenuMovie();
      ShowNode(g, movie, 1, 1);
      SetNodeTexture(g, movie, 1, 6, 1);
      SetNodeTexture(g, movie, 1, 7, 1);
    } else {
      At<u32_be>(Global(kOtherBlock))[2] = 0;
      StartTransition(MenuPages(), 3, kNoPage, 3);
    }
  } else if (MenuCursorPressed(g, MenuCursorOf(), kMenuCancel)) {
    const int32_t last = MenuCursorOf()->last_row;
    PlayMenuSound(g, kSoundBack);
    const int32_t row = MenuCursorOf()->row;
    if (row != last) {
      UiMovie* movie = MenuMovie();
      FinishNamed(g, movie, row + kRowHighlights);
      PlayNamed(g, movie, last + kRowHighlights);
      LoopLastStarted(g, movie);
      FinishNamed(g, movie, 17);
      FinishNamed(g, movie, 18);
      MenuCursor* cursor = MenuCursorOf();
      const int32_t previous = cursor->row;
      cursor->row = last;
      cursor->previous_row = previous;
      Type12MenuPlaceHighlight(uint32_t(MenuCursorOf()->row * 40));
      ShowRowHelp(g, movie, MenuCursorOf()->row);
    }
  }
  if (MenuCursorOf()->moved != 0) {
    PlayMenuSound(g, kSoundMoved);
    StartTransition(MenuPages(), 2, kNoPage, 0);
  }
}

// Type12Screen3::Draw (sub_8225CA90): the page shown (0 the menu, 3 picked:
// the machine to 8; pages 1 and 2 nothing), then a pending system request
// answered.
void Type12MenuDraw(Guest& g, FrontEndScreen* screen, MessageDispatcher* dispatcher) {
  guest::StackFrame frame(g.ctx, 112);
  switch (MenuPages()->page) {
    case 0:
      Type12MenuPage(g, dispatcher);
      break;
    case 3:
      screen->machine.state = kStatePicked;
      break;
    default:
      // Pages 1 and 2 are the empty function; other pages (never shown)
      // would call a word of the original's frame.
      break;
  }
  game::AnswerSystemRequest(g);  // SystemRequest::AnswerPending
}

// ---- Update's steps: the started word; true once done.

// Step 0: the menu's opening (named 50 and 0, looping), the fade in; once
// both have ended, the stage busy animation's start (45) and the stand drawn.
bool Type12MenuOpen(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = MenuMovie();
  if (*started == 0) {
    UiMovieFinishAll(g, movie);
    PlayNamed(g, movie, 50);
    PlayNamed(g, movie, 0);
    LoopLastStarted(g, movie);
    ScreenFadesFadeIn(int32_t(Global(kFadePasses)), 0, 0, 0, 0);
    *started = 1;
  }
  const ScreenFades& fades = TheScreenFades();
  const bool faded = (int32_t(fades.out_count[0]) | int32_t(fades.in_count[0])) == 0;
  if (RunMovie(g, movie) != 0 || !faded) {
    return false;
  }
  PlayNamed(g, movie, 45);
  LoopLastStarted(g, movie);
  SetDrawWord(g, StandHolder(), 1);
  return true;
}

// Step 1: the row's highlight played again, looping.
bool Type12MenuShowRow(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 128);
  UiMovie* movie = MenuMovie();
  if (*started == 0) {
    FinishNamed(g, movie, MenuCursorOf()->row + kRowHighlights);
    PlayNamed(g, movie, MenuCursorOf()->row + kRowHighlights);
    LoopLastStarted(g, movie);
    *started = 1;
  }
  RunMovie(g, movie);
  return true;
}

// Step 2: the cursor moved: the highlights swapped, the highlight bar moved
// (wrapping from the last row to the first or back jumps it; otherwise the
// arrows' animations, 17 up and 18 down) and the row's help.
bool Type12MenuMoveCursor(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 144);
  UiMovie* movie = MenuMovie();
  if (*started == 0) {
    const MenuCursor* cursor = MenuCursorOf();
    const int32_t previous = cursor->previous_row;
    const int32_t row = cursor->row;
    const int32_t moved = cursor->moved;
    FinishNamed(g, movie, previous + kRowHighlights);
    PlayNamed(g, movie, row + kRowHighlights);
    LoopLastStarted(g, movie);
    FinishNamed(g, movie, 17);
    FinishNamed(g, movie, 18);
    if (previous == 0 && row == kLastRow) {
      Type12MenuPlaceHighlight(120);
    } else if (previous == kLastRow && row == 0) {
      Type12MenuPlaceHighlight(0);
    } else if (moved == -1) {
      PlayNamed(g, movie, 17);
    } else if (moved == 1) {
      PlayNamed(g, movie, 18);
    }
    ShowRowHelp(g, movie, row);
    *started = 1;
  }
  RunMovie(g, movie);
  return true;
}

// Step 3: the fade out; once it has ended the stand isn't drawn.
bool Type12MenuClose(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 112);
  UiMovie* movie = MenuMovie();
  if (*started == 0) {
    ScreenFadesFadeOut(int32_t(Global(kFadeOutPasses)), 0, 0, 0, 0);
    *started = 1;
  }
  RunMovie(g, movie);
  const ScreenFades& fades = TheScreenFades();
  const bool done = (int32_t(fades.out_count[0]) | int32_t(fades.in_count[0])) == 0;
  if (done) {
    SetDrawWord(g, StandHolder(), 0);
  }
  return done;
}

// Type12Screen3::Update (sub_8225CB18): the running step to its end (then
// the queued one or the next page), else the movie run (not on page 3);
// the stage's busy animation follows GarageStage::IsBusy; the stand's car
// reloaded until its model is in, then the stage stepped.
void Type12MenuUpdate(Guest& g) {
  guest::StackFrame frame(g.ctx, 6032);
  constexpr uint32_t kSaved = 128;
  constexpr uint32_t kCar = 2096;
  UiMovie* movie = MenuMovie();
  ScreenPages* pages = MenuPages();
  const int32_t step = pages->pending;
  if (step == kNoPage) {
    if (pages->page != 3) {
      RunMovie(g, movie);
    }
  } else {
    bool done = true;
    switch (step) {
      case 0: done = Type12MenuOpen(g, &pages->unknown_24); break;
      case 1: done = Type12MenuShowRow(g, &pages->unknown_24); break;
      case 2: done = Type12MenuMoveCursor(g, &pages->unknown_24); break;
      case 3: done = Type12MenuClose(g, &pages->unknown_24); break;
      case 4: done = true; break;  // A step that answers done at once.
      default:
        // Below -1 the step counts as done; past the table (never started)
        // the original calls a word of its frame.
        done = step < 0;
        break;
    }
    if (done) {
      FinishTransition(MenuPages());
    }
  }

  GarageStageHolder* holder = StandHolder();
  const bool busy = GarageStageIsBusy(g, holder) != 0;  // GarageStage::IsBusy
  const uint32_t busy_shown = MenuData()->stage_busy;
  if (busy) {
    if (busy_shown == 0) {
      Type12MenuShowBusy(g);
      MenuData()->stage_busy = 1;
    }
  } else if (busy_shown == 1) {
    Type12MenuHideBusy(g);
    MenuData()->stage_busy = 0;
  }
  if (MenuData()->stand_loaded == 0) {
    renderer::Memcpy(g, frame.Local(kSaved), kType12Car, uint32_t(sizeof(SavedCar)));  // memcpy
    const uint32_t car_id = At<Car>(frame.Local(kSaved))->car_id;
    MenuData()->stand_loaded = GarageStageReloadModel(g, holder, car_id);  // GarageStage::ReloadModel
    if (MenuData()->stand_loaded != 0) {
      Car* car = At<Car>(frame.Local(kCar));
      race_setup::InitCar(g, car);
      renderer::Memcpy(g, AddressOf(car), frame.Local(kSaved), SavedCar::kCarBytes);  // memcpy
      car->unknown_3888 = car->unknown_3888 | 1;
      RefreshCar(g, *car);
      SetPlates(g, holder, Global(kType12Plates));
      GarageStageSetCar(g, holder, AddressOf(car), int32_t(int16_t(car->unknown_0)));  // GarageStage::SetCar
    }
  } else {
    SetDrawWord(g, holder, 1);
    subtick::PerFrameLogic_GarageStageStep(g, AddressOf(holder), 0u, 1u);  // GarageStage::Step
  }
}

// Type12Screen3::InitStates (sub_8225CD48)
constexpr uint32_t kMenuCreate = 0x8225BA10, kMenuOpenMovie = 0x8225BA00,
                   kMenuWaitForMovie = 0x8225BBD8, kMenuStart = 0x8225C5D8,
                   kMenuDraw = 0x8225CA90, kMenuUpdate = 0x8225CB18, kMenuQueueHelp = 0x8225B9C0,
                   kMenuQueueMenu = 0x8225B9E0, kMenuApplyQueued = 0x8225BD30,
                   kMenuUnload = 0x8225BDD8, kMenuPicked = 0x8225BE40, kMenuReenter = 0x8225BC90,
                   kMenuLeave = 0x8225BF30, kMenuDestroy = 0x8225BB28;
constexpr Transition kMenuTransitions[] = {
    {0, 1, kMenuCreate, 0},        {1, 1, kMenuOpenMovie, 2},   {2, 1, kMenuWaitForMovie, 0},
    {4, 1, kMenuStart, 5},         {5, 1, kMenuDraw, 0},        {5, 0, kMenuUpdate, 0},
    {5, 39, kMenuQueueHelp, 0},    {5, 40, kMenuQueueMenu, 0},  {5, 38, kMenuApplyQueued, 0},
    {5, 23, kMenuUnload, 8},       {8, 3, kMenuPicked, 0},      {9, 9, kMenuReenter, 0},
    {5, 4, kMenuLeave, 0},         {9, 4, kMenuLeave, 0},       {10, 4, kMenuLeave, 0},
    {14, 4, kMenuLeave, 0},        {7, 4, kMenuDestroy, 6},
};
constexpr FunctorSlots kMenuSlots[] = {
    {612, 644}, {388, 932}, {196, 740}, {516, 1060}, {260, 804}, {452, 996},
    {324, 868}, {580, 1124}, {132, 676}, {164, 708}, {228, 772}, {292, 836},
    {356, 900}, {420, 964}, {484, 1028}, {548, 1092}, {100, 1156}};

void Type12MenuInitStates(Guest& g, FrontEndScreen* screen) {
  AddTransitionsOnFrame(g, screen, kMenuTransitions, kMenuSlots, 1232);
}

// ---- The leaderboard (Type12Screen8)

namespace {

constexpr uint32_t kBoardMovie = 42;
constexpr uint32_t kBoardMovieAsset = 22597;
constexpr int32_t kBoardRowsShown = 7;
constexpr int32_t kBoardRead = 100;  // Entries a read brings.

// Online words the board's read sets (Xbox Live: the leaderboard read's
// state).
constexpr uint32_t kBoardReadPending = 0x826B65E4;
constexpr uint32_t kBoardReadStarted = 0x826B6DB0;
constexpr uint32_t kSignInState = 0x826B5D58;  // 997 while signing in.

ScreenPages* BoardPages() { return At<ScreenPages>(Global(kLeaderboardPages)); }
MenuCursor* BoardCursor() { return At<MenuCursor>(Global(kLeaderboardCursor)); }
UiMovie* BoardMovie() { return FindMovie(kBoardMovie); }

// The cursor on `row` (the previous kept), the list redrawn (transition 1
// to page 0).
void SetBoardRow(int32_t row) {
  MenuCursor* cursor = BoardCursor();
  const int32_t previous = cursor->row;
  cursor->row = row;
  cursor->previous_row = previous;
}
void SetBoardFirstShown(int32_t first) {
  BoardCursor()->unknown_48 = uint32_t(first);
  BoardCursor()->unknown_52 = uint32_t(first);
}
void RedrawBoard() { StartTransition(BoardPages(), 1, kNoPage, 0); }

}  // namespace

// Type12Screen8::OpenMovie (sub_8225E320)
bool LeaderboardOpenMovie(Guest& g) { return UiMoviesOpen(g, kBoardMovie, kBoardMovieAsset); }

// Type12Screen8::CloseHelp (sub_8225E350): transition 3 to page 5.
void LeaderboardCloseHelp(Type12Leaderboard* board) {
  StartTransition(BoardPages(), 3, kNoPage, 5);
  board->unknown_9664 = 1;
}

// Type12Screen8::ReadWindow (sub_8225E390): the window from 50 before the
// wanted entry read (Xbox Live: the leaderboard's enumeration,
// sub_82147E38); page 2 waits for it.
void LeaderboardReadWindow(Guest& g, Type12Leaderboard* board) {
  Global(kBoardReadPending) = 0;
  Global(kBoardReadStarted) = 1;
  SystemLinkMode* link = At<SystemLinkMode>(kSystemLinkMode);
  link->flags = link->flags | 16;
  const int32_t window = int32_t(board->wanted) - 50;
  board->window = window;
  if (window < 0) {
    board->window = 0;
  }
  network::ReadRankings(g, int32_t(board->window) + 1, 0u);
  board->unknown_9656 = 0;
  ScreenPages* pages = BoardPages();
  const int32_t page = pages->page;
  if (page != 2) {
    pages->unknown_8 = page;
  }
  pages->pending = kNoPage;
  pages->page = 2;
  pages->pending_after = kNoPage;
}

// The board's moves: false when the cursor moved inside the window (the
// list redrawn), true when the window has to be read again from `wanted`.
// Few entries (7 or fewer) don't page.

// Type12Screen8::PageUp (sub_8225E448)
bool LeaderboardPageUp(Type12Leaderboard* board) {
  if (board->rows <= kBoardRowsShown) {
    return false;
  }
  const int32_t row = BoardCursor()->row;
  const int32_t above = row - int32_t(BoardCursor()->unknown_48) - kBoardRowsShown;
  if (above >= 0) {
    board->wanted = row - kBoardRowsShown;
    SetBoardRow(row - kBoardRowsShown);
  } else if (board->window == 0) {
    board->wanted = 0;
    SetBoardRow(0);
    SetBoardFirstShown(0);
  } else {
    const int32_t wanted = board->window + above;
    board->wanted = wanted;
    if (wanted < 0) {
      board->wanted = 0;
    }
    return true;
  }
  RedrawBoard();
  return false;
}

// Type12Screen8::PageDown (sub_8225E520)
bool LeaderboardPageDown(Type12Leaderboard* board) {
  if (board->rows <= kBoardRowsShown) {
    return false;
  }
  const int32_t window = board->window;
  const int32_t row = BoardCursor()->row;
  const int32_t below = row - int32_t(BoardCursor()->unknown_48) + 13;
  const int32_t entry = window + below;
  if (below >= kBoardRead) {
    const int32_t total = board->total;
    board->wanted = total <= entry ? total - kBoardRowsShown : entry - 6;
    return true;
  }
  if (entry >= board->total) {
    const int32_t last = board->total - window - 1;
    board->wanted = last;
    SetBoardRow(last);
    SetBoardFirstShown(6);
  } else {
    board->wanted = row + kBoardRowsShown;
    SetBoardRow(row + kBoardRowsShown);
  }
  RedrawBoard();
  return false;
}

// Type12Screen8::Top (sub_8225E618): the first entry.
bool LeaderboardTop(Type12Leaderboard* board) {
  const int32_t window = board->window;
  board->wanted = 0;
  if (window != 0) {
    return true;
  }
  SetBoardRow(0);
  SetBoardFirstShown(0);
  RedrawBoard();
  return false;
}

// The window's last entry shown at the bottom (or the first rows with fewer
// than 7 entries).
void ShowLastRow(Type12Leaderboard* board) {
  const int32_t last = board->rows - 1;
  board->wanted = last;
  SetBoardRow(last);
  if (board->total < kBoardRowsShown) {
    BoardCursor()->unknown_48 = uint32_t(int32_t(board->wanted));
    BoardCursor()->unknown_52 = uint32_t(int32_t(board->wanted));
  } else {
    SetBoardFirstShown(6);
  }
  RedrawBoard();
}

// Type12Screen8::Bottom (sub_8225E698): the last entry.
bool LeaderboardBottom(Type12Leaderboard* board) {
  const int32_t total = board->total;
  if (total > board->window + kBoardRead) {
    board->wanted = total - 1;
    return true;
  }
  ShowLastRow(board);
  return false;
}

// Type12Screen8::BackHundred (sub_8225E750): 100 entries up.
bool LeaderboardBackHundred(Type12Leaderboard* board) {
  const int32_t window = board->window;
  if (window == 0) {
    board->wanted = 0;
    SetBoardRow(0);
    SetBoardFirstShown(0);
    RedrawBoard();
    return false;
  }
  const int32_t wanted = window + BoardCursor()->row - kBoardRead;
  board->wanted = wanted;
  if (wanted < 0) {
    board->wanted = 0;
  }
  return true;
}

// Type12Screen8::AheadHundred (sub_8225E7F0): 100 entries down.
bool LeaderboardAheadHundred(Type12Leaderboard* board) {
  const int32_t window = board->window;
  if (board->rows + window >= window + kBoardRead) {
    board->wanted = window + BoardCursor()->row + kBoardRead;
    return true;
  }
  ShowLastRow(board);
  return false;
}

// Type12Screen8::ToPlayer (sub_8225E8B8): the player's own entry (none
// without a rank, or already there).
bool LeaderboardToPlayer(Type12Leaderboard* board) {
  const int32_t rank = int32_t(Global(kLeaderboardPlayerRank));
  if (rank <= 0) {
    return false;
  }
  const int32_t window = board->window;
  const int32_t entry = rank - 1;
  if (entry == window + BoardCursor()->row) {
    return false;
  }
  board->wanted = entry;
  if (window > entry || window + kBoardRead <= entry) {
    return true;
  }
  int32_t first = 0;
  if (board->rows + window <= entry + kBoardRowsShown) {
    first = entry - board->rows - window + kBoardRowsShown;
  }
  SetBoardRow(entry);
  SetBoardFirstShown(first);
  RedrawBoard();
  return false;
}

// Type12Screen8::Create (sub_8225E990): the pages and the cursor; the
// board's window cleared.
void LeaderboardCreate(Guest& g, Type12Leaderboard* board) {
  FrontEndScreen* screen = &board->screen;
  screen->movie_loaded = 0;
  Global(kLeaderboardPages) = AllocPages(g, sizeof(ScreenPages));
  const uint32_t cursor_address = AllocPages(g, sizeof(MenuCursor));
  ScreenPages* pages = BoardPages();
  Global(kLeaderboardCursor) = cursor_address;
  pages->next = 0;
  pages->page = 0;
  pages->unknown_24 = 0;
  pages->unknown_8 = 0;
  pages->unknown_20 = -1;
  pages->pending = -1;
  MenuCursor* cursor = BoardCursor();
  cursor->first_row = 0;
  cursor->last_row = 0;
  cursor->wraps = 1;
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
  board->rows = 0;
  board->total = 0;
  screen->unknown_9624 = 0;
  screen->unknown_9628 = 0;
  screen->unknown_9632 = 0;
  board->unknown_9660 = 1;
  board->unknown_9664 = 1;
  board->unknown_9656 = 0;
  board->window = 0;
  board->wanted = 0;
  screen->machine.state = screen->open_at_start != 0 ? kStateOpen : kStateDormant;
}

// Type12Screen8::Destroy (sub_8225EAC8)
void LeaderboardDestroy(Guest& g, FrontEndScreen* screen) {
  if (screen->unknown_9624 == 1) {
    screen->machine.state = 14;
  } else if (screen->unknown_9632 == 1) {
    screen->machine.state = 15;
  }
  FreePages(g, Global(kLeaderboardPages));
  FreePages(g, Global(kLeaderboardCursor));
  Global(kLeaderboardPages) = 0;
  Global(kLeaderboardCursor) = 0;
}

// Type12Screen8::WaitForMovie (sub_8225EB58)
void LeaderboardWaitForMovie(FrontEndScreen* screen) {
  const bool loaded = UiMoviesIsLoaded(kBoardMovie);
  screen->movie_loaded = loaded ? 1 : 0;
  if (loaded) {
    screen->machine.state = screen->open_at_start != 0 ? kStateDormant : kStateStart;
  }
}

// Type12Screen8::Reenter (sub_8225EBB0): page 0 shown at once.
void LeaderboardReenter(FrontEndScreen* screen) {
  if (screen->movie_loaded == 0) {
    screen->machine.state = kStateOpen;
    return;
  }
  ScreenPages* pages = BoardPages();
  const int32_t page = pages->page;
  if (page != 0) {
    pages->unknown_8 = page;
  }
  pages->pending = kNoPage;
  pages->page = 0;
  pages->pending_after = kNoPage;
  screen->machine.state = kStateStart;
}

// Type12Screen8::Unload (sub_8225EC00)
void LeaderboardUnload(Guest& g) { UiMovieFinishAll(g, BoardMovie()); }

// Type12Screen8::Back (sub_8225EC40): the mode told (13 after the help, else
// 12 with the board marked left); the machine waits.
void LeaderboardBack(FrontEndScreen* screen, MessageDispatcher* dispatcher) {
  uint32_t message = 13;
  if (screen->unknown_9632 != 1) {
    Global(kLeaderboardLeft) = 1;
    message = 12;
  }
  QueueMessage(dispatcher, message);
  screen->machine.state = kStateDormant;
}

// Type12Screen8::Leave (sub_8225ECB8)
void LeaderboardLeave(Guest& g, FrontEndScreen* screen, MessageDispatcher* dispatcher) {
  UiMovie* movie = BoardMovie();
  if (AddressOf(movie) != 0) {
    UiMovieFinishAll(g, movie);
  }
  UiMoviesDelete(g, kBoardMovie);
  screen->movie_loaded = 0;
  screen->machine.state = kStateClosing;
  QueueMessage(dispatcher, ScreenMessage::kClose);
}

// Type12Screen8::ShowHelpNodes (sub_8225ED78)
void LeaderboardShowHelpNodes(Guest& g) {
  UiMovie* movie = BoardMovie();
  ShowNode(g, movie, 1, 0);
  HideNode(g, movie, 1, 1);
  HideNode(g, movie, 1, 2);
  HideNode(g, movie, 1, 10);
  SetNodeTexture(g, movie, 1, 4, 1);
  SetNodeTexture(g, movie, 1, 5, 1);
}

// Type12Screen8::StartRead (sub_8225EE20): nothing while signing in; when
// the online service can't be reached (Xbox Live: sub_82293140 below 0) the
// error (sub_82149B80) and messages 37 and 40; else the player's rank read
// (sub_8225DC08) and page 3.
void LeaderboardStartRead(Guest& g, MessageDispatcher* dispatcher) {
  if (Global(kSignInState) == 997) {
    return;  // The original calls an empty function here.
  }
  if (int32_t(threads::SystemOverlappedExtendedError(g, At<OverlappedRecord>(kSignInState))) < 0) {  // Xbox Live: the service's state
    sbx::online::NetStateSet(g, 3u);
    QueueMessage(dispatcher, 37);
    QueueMessage(dispatcher, 40);
    return;
  }
  LeaderboardReadPlayerRank(g, 0);
  ScreenPages* pages = BoardPages();
  const int32_t page = pages->page;
  if (page != 3) {
    pages->unknown_8 = page;
  }
  pages->pending = kNoPage;
  pages->page = 3;
  pages->pending_after = kNoPage;
}

// ---- The online mode's records

namespace {

uint64_t Load64(const uint8_t* bytes) {
  uint64_t value = 0;
  for (int i = 0; i < 8; i++) {
    value = value << 8 | bytes[i];
  }
  return value;
}

StatsRow* RowAt(uint32_t index) {
  return guest::Element<StatsRow>(At<StatsRows>(Global(kStatsRows))->rows.address, index);
}

// The row's property with `id`; with none, the entry past the last (as the
// original reads it).
const StatsProperty* FindProperty(const StatsRow* row, uint32_t id) {
  const uint32_t count = row->property_count;
  uint32_t i = 0;
  for (; i < count; i++) {
    if (guest::Element<StatsProperty>(row->properties.address, i)->id == id) {
      break;
    }
  }
  return guest::Element<StatsProperty>(row->properties.address, i);
}

uint32_t PropertyWord(uint32_t index, uint32_t id) {
  const StatsProperty* property = FindProperty(RowAt(index), id);
  return *reinterpret_cast<const u32_be*>(property->value);
}

// The player whose online id is used: with `first_signed_in`, the number of
// signed-in users less those missing among the first `count` slots (as the
// original counts), else Players::SignedInSlot.
uint32_t OnlinePlayerSlot(Guest& g, bool first_signed_in) {
  constexpr uint32_t kSignInCount = 0x826B6DB4;
  constexpr uint32_t kSignedInUsers = 0x826B7414;  // A bit per user.
  if (!first_signed_in) {
    return uint32_t(game::PlayersSignedInSlot(0));  // Players::SignedInSlot
  }
  const uint32_t count = Global(kSignInCount);
  uint32_t slot = count;
  for (uint32_t i = 0; i < count; i++) {
    const uint32_t bit = i < 32 ? 1u << i : 0;
    if ((Global(kSignedInUsers) & bit) == 0) {
      slot--;
    }
  }
  return slot;
}

// The slot's online id and figures, addressed as the original does (a slot
// out of range reads and writes past the tables).
uint64_t PlayerId(uint32_t slot) {
  return Load64(At<uint8_t>(kOnlinePlayers + uint32_t(offsetof(OnlinePlayers, ids)) + 8 * slot));
}
u32_be& PlayerFigure(size_t table, uint32_t slot) {
  return *At<u32_be>(kOnlinePlayers + uint32_t(table) + 4 * slot);
}

}  // namespace

// Leaderboard::RowIds (sub_8225D5A0): the row's properties 0x20000010 and
// 0x20000011 (8 bytes each) into `out`.
void LeaderboardRowIds(uint8_t* out, uint32_t index) {
  const StatsRow* row = RowAt(index);
  const StatsProperty* first = FindProperty(row, 0x20000010);
  for (int i = 0; i < 8; i++) {
    out[i] = first->value[i];
  }
  const StatsProperty* second = FindProperty(row, 0x20000011);
  for (int i = 0; i < 8; i++) {
    out[8 + i] = second->value[i];
  }
}

// Leaderboard::Row64 (sub_8225D6D0): property 0x20000012's 64-bit value.
uint64_t LeaderboardRowValue64(uint32_t index) {
  return Load64(FindProperty(RowAt(index), 0x20000012)->value);
}

// The rows' 32-bit properties: 0x10000002, 0x1000000A, 0x10000007 (sub_8225D730,
// sub_8225D7E8, sub_8225D980); 64-bit ones whose low word is kept, signed:
// 0x20000008, 0x20000004, 0x20000005 (sub_8225D848, sub_8225D8B0,
// sub_8225D918).
uint32_t LeaderboardRowWord(uint32_t index, uint32_t id) { return PropertyWord(index, id); }
int32_t LeaderboardRowLow(uint32_t index, uint32_t id) {
  return int32_t(uint32_t(Load64(FindProperty(RowAt(index), id)->value)));
}

// Leaderboard::RowColumn2 (sub_8225D790): column 2's word.
uint32_t LeaderboardRowColumn2(uint32_t index) {
  const StatsRow* row = RowAt(index);
  const uint32_t count = row->column_count;
  uint32_t i = 0;
  for (; i < count; i++) {
    if (guest::Element<StatsColumn>(row->columns.address, i)->id == 2) {
      break;
    }
  }
  return guest::Element<StatsColumn>(row->columns.address, i)->value;
}

// Leaderboard::CarLogo (sub_8225D9E0): a car id's logo on the board (0 none).
uint32_t LeaderboardCarLogo(int32_t car) {
  static constexpr struct {
    int32_t car;
    uint32_t logo;
  } kLogos[] = {
      {5, 7},    {6, 6},    {8, 8},    {16, 9},   {18, 23},  {20, 25},  {24, 13},
      {25, 10},  {31, 21},  {32, 11},  {34, 12},  {35, 14},  {39, 3},   {44, 15},
      {50, 16},  {53, 1},   {56, 2},   {71, 17},  {74, 18},  {75, 20},  {76, 19},
      {90, 22},  {91, 4},   {101, 5},  {103, 24},
  };
  for (const auto& entry : kLogos) {
    if (entry.car == car) {
      return entry.logo;
    }
  }
  return 0;
}

// Leaderboard::BoardOf and KindOf (sub_8225DB88, sub_8225DBC8): the board
// kinds' order one way and back (0 for others).
uint32_t LeaderboardBoardOf(uint32_t kind) {
  switch (kind) {
    case 0: return 1;
    case 1: return 2;
    case 2: return 3;
    default: return 0;
  }
}
uint32_t LeaderboardKindOf(uint32_t board) {
  switch (board) {
    case 0: return 3;
    case 1: return 0;
    case 2: return 1;
    case 3: return 2;
    default: return 0;
  }
}

// Leaderboard::ReadPlayerRank (sub_8225DC08): the player's own entry found
// in the rank read (by online id; the last match, entry 0 with none) and
// its rank and figures kept; none read clears them. The average is figure
// a over figure b (0 when b is 0).
void LeaderboardReadPlayerRank(Guest& g, uint32_t kind) {
  constexpr uint32_t kPlayerAverage = 0x8280F12C;
  constexpr uint32_t kPlayerFigure = 0x8280F130;
  game::PlayersSignedInSlot(0);  // Players::SignedInSlot (its answer unused here)
  const uint32_t slot = OnlinePlayerSlot(g, kind == 1);
  u32_be& figure_a = PlayerFigure(offsetof(OnlinePlayers, figures_a), slot);
  u32_be& figure_b = PlayerFigure(offsetof(OnlinePlayers, figures_b), slot);
  u32_be& figure_c = PlayerFigure(offsetof(OnlinePlayers, figures_c), slot);
  const LeaderboardResults* read = At<LeaderboardRead>(Global(kRankRead))->results;
  const uint32_t count = uint32_t(read->count);
  if (count != 0) {
    const uint64_t id = PlayerId(slot);
    uint32_t found = 0;
    for (uint32_t i = 0; i < count; i++) {
      if (uint64_t(guest::Element<LeaderboardRow>(read->rows.address, i)->user_id) == id) {
        found = i;
      }
    }
    const LeaderboardRow* entry =
        guest::Element<LeaderboardRow>(At<LeaderboardRead>(Global(kRankRead))->results->rows.address, found);
    Global(kLeaderboardPlayerRank) = uint32_t(entry->rank);
    const LeaderboardColumns* values = entry->columns;
    Global(kPlayerFigure) = uint32_t(uint64_t(values->column[2].value));
    figure_a = uint32_t(uint64_t(entry->rating));
    figure_c = uint32_t(uint64_t(values->column[0].value));
    figure_b = uint32_t(uint64_t(values->column[1].value));
  } else {
    Global(kLeaderboardPlayerRank) = 0;
    figure_a = 0;
    figure_c = 0;
    Global(kPlayerFigure) = 0;
    figure_b = 0;
  }
  const uint32_t games = figure_b;
  Global(kPlayerAverage) = games != 0 ? uint32_t(figure_a) / games : 0;
}

// Leaderboard::ReadAroundPlayer (sub_8225DDF0): the board read around the
// player's own entry (Xbox Live: sub_82147E38 with the online id).
void LeaderboardReadAroundPlayer(Guest& g, uint32_t kind) {
  const uint32_t slot = OnlinePlayerSlot(g, kind == 1);
  network::ReadRankings(g, 0u, PlayerId(slot));
}

// OnlineCar::Unpack (sub_8225DE80): a car received online ([0x826B65E8],
// [0x826B68E0], [0x826B6AC0], copied to the original's frame first) cleared
// and filled in: its ids, settings, decals, options, slots and set-up.
uint32_t OnlineCarUnpack(Guest& g, Car* car) {
  guest::StackFrame frame(g.ctx, 2016);
  constexpr uint32_t kFirst = 80, kSecond = 1488, kThird = 848;
  renderer::Memcpy(g, frame.Local(kFirst), 0x826B65E8u, 760u);   // memcpy
  renderer::Memcpy(g, frame.Local(kSecond), 0x826B68E0u, 480u);  // memcpy
  renderer::Memcpy(g, frame.Local(kThird), 0x826B6AC0u, 640u);   // memcpy
  game::race_setup::ClearCar(g, car);  // Car::Clear
  const auto half = [&](uint32_t offset) { return uint16_t(*At<guest::u16_be>(frame.Local(offset))); };
  const auto word = [&](uint32_t offset) { return uint32_t(*At<u32_be>(frame.Local(offset))); };
  uint8_t* bytes = reinterpret_cast<uint8_t*>(car);
  const uint32_t car_at = AddressOf(car);
  const auto copy = [&](uint32_t to, uint32_t from, uint32_t size) {
    std::memcpy(bytes + to, At<uint8_t>(frame.Local(from)), size);
  };
  car->unknown_0 = half(80);
  car->unknown_2 = half(82);
  car->unknown_4 = int16_t(half(84));
  car->unknown_8 = half(86);
  car->unknown_10 = uint8_t(half(88) >> 8);
  car->unknown_11 = uint8_t(half(88));
  car->car_id = word(92);
  renderer::Memcpy(g, car_at + 16, frame.Local(96), 80u);    // memcpy: the settings
  renderer::Memcpy(g, car_at + 96, frame.Local(176), 192u);  // memcpy: decals 96
  copy(1568, 368, 16);
  copy(1584, 384, 60);
  renderer::Memcpy(g, car_at + 1644, frame.Local(444), 236u);  // memcpy: the set-up's start
  copy(288, 680, 160);
  for (uint32_t i = 0; i < 5; i++) {
    renderer::Memcpy(g, car_at + 448 + 32 * i, frame.Local(1488 + 32 * i), 32u);  // memcpy
    renderer::Memcpy(g, car_at + 608 + 32 * i, frame.Local(1648 + 32 * i), 32u);  // memcpy
  }
  copy(768, 1808, 160);
  copy(928, 848, 160);
  copy(1088, 1008, 160);
  for (uint32_t i = 0; i < 5; i++) {
    renderer::Memcpy(g, car_at + 1248 + 32 * i, frame.Local(1168 + 32 * i), 32u);  // memcpy
    renderer::Memcpy(g, car_at + 1408 + 32 * i, frame.Local(1328 + 32 * i), 32u);  // memcpy
  }
  return car_at;
}

// OnlineSession::SetHost and GetHost (sub_8225E098, sub_8225E0D0): the
// session's 32-byte record at [0x8280F0F8]: 16 bytes, a 64-bit id and a word.
constexpr uint32_t kSessionRecord = 0x8280F0F8;
struct OnlineSessionRecord {
  uint8_t bytes[16];
  guest::be<uint64_t> id;
  u32_be word;
  uint8_t unknown_28[4];
};
GUEST_SIZE(OnlineSessionRecord, 32);
void OnlineSessionSet(const uint8_t* bytes16, uint64_t id, uint32_t word) {
  OnlineSessionRecord* record = At<OnlineSessionRecord>(kSessionRecord);
  for (int i = 0; i < 16; i++) {
    record->bytes[i] = bytes16[i];
  }
  record->id = id;
  record->word = word;
}
void OnlineSessionGet(uint8_t* out) { std::memcpy(out, At<uint8_t>(kSessionRecord), sizeof(OnlineSessionRecord)); }

// OnlineEvents::Note (sub_8225E100): the first event kept; while one is
// kept, events 4, 5 and 6 and any other set their own flags.
constexpr uint32_t kEventFirst = 0x8280F134;
constexpr uint32_t kEventOther = 0x8280F138;
constexpr uint32_t kEvent4 = 0x8280F13C;
constexpr uint32_t kEvent5 = 0x8280F140;
constexpr uint32_t kEvent6 = 0x8280F144;
void OnlineEventsNote(uint32_t event) {
  if (Global(kEventFirst) == 0 || event == 0) {
    Global(kEventFirst) = event;
    return;
  }
  switch (event) {
    case 5: Global(kEvent5) = 1; break;
    case 4: Global(kEvent4) = 1; break;
    case 6: Global(kEvent6) = 1; break;
    default: Global(kEventOther) = 1; break;
  }
}

// OnlineEvents::Poll (sub_8225E170): after 10 seconds without the service
// (since [0x826B6DA8]) the error (sub_82149B80 3) and the events cleared;
// a lost connection (status 4096) also answers 1 in `out`.
bool OnlineEventsPoll(Guest& g, u32_be* out) {
  constexpr uint32_t kLastContact = 0x826B6DA8;
  constexpr uint32_t kServiceStatus = 0x826B6574;
  bool answered = false;
  network::Receive(g);
  const uint32_t now = game::xapi::TickCount();  // GetTickCount
  if (now - Global(kLastContact) > 10000) {
    sbx::online::NetStateSet(g, 3u);
    answered = true;
    *out = 0;
    Global(kEventFirst) = 0;
    Global(kEventOther) = 0;
    Global(kEvent4) = 0;
    Global(kEvent5) = 0;
  }
  if (int32_t(Global(kServiceStatus)) == 4096) {
    *out = 1;
    answered = true;
  }
  return answered;
}

// SystemLink::EndSession (sub_8225E218): unless already ended, message 9
// (one byte written on the original's frame, the rest as the stack held
// them) sent to each linked console (the link list, or the default peer
// when it has a connection); then the session cleared (sub_82149B80 4108)
// and the default peer's connection dropped. The game's iterator checks
// only log and aren't kept.
void SystemLinkEndSession(Guest& g) {
  guest::StackFrame frame(g.ctx, 1408);
  constexpr uint32_t kMessage = 80;
  constexpr uint32_t kSessionCleared = 0x826B65B4;
  SystemLinkMode* session = At<SystemLinkMode>(kSystemLinkMode);
  if (session->ended == 0) {
    At<uint8_t>(frame.Local(kMessage))[2] = 9;
    network::CloseStreams(g);
    if (session->list_in_use != 0) {
      LinkPeers* peers = At<LinkPeers>(kLinkPeers);
      for (uint32_t peer = peers->begin; peer != peers->end; peer += sizeof(LinkPeer)) {
        network::Send(g, At<NetMessage>(frame.Local(kMessage)),
                      uint32_t(At<LinkPeer>(peer)->connection));
      }
    } else {
      const uint32_t connection = At<LinkPeer>(kLinkPeerDefault)->connection;
      if (connection != 0) {
        network::Send(g, At<NetMessage>(frame.Local(kMessage)), connection);
      }
    }
  }
  game::crt::FillMemory(AddressOf(session->session), 0u, 60u);  // memset
  session->ended = 0;
  Global(kSessionCleared) = 0;
  sbx::online::NetStateSet(g, 4108u);
  At<LinkPeer>(kLinkPeerDefault)->connection = 0;
}

}  // namespace game

using game::FrontEndScreen;
using game::MessageDispatcher;
using guest::At;
using guest::Guest;
using guest::u32_be;

#define SBX_TYPE12_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();          \
  Guest g(ctx, base);             \
  (void)g;

// The machine's handlers: r3 the screen, r4 the mode's dispatcher.
#define SBX_TYPE12_HANDLER(name, body)                                                  \
  extern "C" GUEST_FUNC(name) {                                                         \
    SBX_TYPE12_FALLBACK(name)                                                           \
    [[maybe_unused]] FrontEndScreen* screen = At<FrontEndScreen>(ctx.r3.u32);           \
    [[maybe_unused]] MessageDispatcher* dispatcher = At<MessageDispatcher>(ctx.r4.u32); \
    body;                                                                               \
  }

// Type12Screen3::OpenMovie
SBX_TYPE12_HANDLER(sub_8225BA00, ctx.r3.u64 = game::UiMoviesOpen(g, game::kMenuMovie, game::kMenuMovieAsset) ? 1 : 0)
SBX_TYPE12_HANDLER(sub_8225BA10, game::Type12MenuCreate(g, screen))
SBX_TYPE12_HANDLER(sub_8225BB28, game::Type12MenuDestroy(g, screen))
SBX_TYPE12_HANDLER(sub_8225BBD8, game::Type12MenuWaitForMovie(screen))
SBX_TYPE12_HANDLER(sub_8225BC90, game::Type12MenuReenter(screen))
SBX_TYPE12_HANDLER(sub_8225B9C0, game::Type12MenuQueueHelp())
SBX_TYPE12_HANDLER(sub_8225B9E0, game::Type12MenuQueueMenu())
SBX_TYPE12_HANDLER(sub_8225BD30, game::Type12MenuApplyQueued(g))
SBX_TYPE12_HANDLER(sub_8225BDD8, game::Type12MenuUnload(g, screen))
SBX_TYPE12_HANDLER(sub_8225BE40, game::Type12MenuPicked(g, screen, dispatcher))
SBX_TYPE12_HANDLER(sub_8225BF30, game::Type12MenuLeave(g, screen, dispatcher))
SBX_TYPE12_HANDLER(sub_8225C5D8, game::Type12MenuStart(g))
SBX_TYPE12_HANDLER(sub_8225CA90, game::Type12MenuDraw(g, screen, dispatcher))
SBX_TYPE12_HANDLER(sub_8225CB18, game::Type12MenuUpdate(g))

// Type12Screen3::Fill, ShowBusy and HideBusy: no arguments.
SBX_TYPE12_HANDLER(sub_8225BFE0, game::Type12MenuFill(g))
SBX_TYPE12_HANDLER(sub_8225C4C0, game::Type12MenuShowBusy(g))
SBX_TYPE12_HANDLER(sub_8225C558, game::Type12MenuHideBusy(g))

// Draw's page 3: r3 the dispatcher, r4 the screen.
extern "C" GUEST_FUNC(sub_8225BD20) {
  SBX_TYPE12_FALLBACK(sub_8225BD20)
  At<FrontEndScreen>(ctx.r4.u32)->machine.state = game::kStatePicked;
}

// Draw's page 0: r3 the dispatcher.
extern "C" GUEST_FUNC(sub_8225C688) {
  SBX_TYPE12_FALLBACK(sub_8225C688)
  game::Type12MenuPage(g, At<MessageDispatcher>(ctx.r3.u32));
}

// Type12Screen3::PlaceHighlight: r3 the y.
extern "C" GUEST_FUNC(sub_8225C450) {
  SBX_TYPE12_FALLBACK(sub_8225C450)
  game::Type12MenuPlaceHighlight(ctx.r3.u32);
}

// Update's steps: r3 the started word.
#define SBX_TYPE12_STEP(name, step)                          \
  extern "C" GUEST_FUNC(name) {                              \
    SBX_TYPE12_FALLBACK(name)                                \
    ctx.r3.u64 = step(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;    \
  }
SBX_TYPE12_STEP(sub_8225C1A8, game::Type12MenuOpen)
SBX_TYPE12_STEP(sub_8225C3B0, game::Type12MenuShowRow)
SBX_TYPE12_STEP(sub_8225C930, game::Type12MenuMoveCursor)
SBX_TYPE12_STEP(sub_8225C2F0, game::Type12MenuClose)
#undef SBX_TYPE12_STEP

// Type12Screen3::InitStates: r3 the screen.
extern "C" GUEST_FUNC(sub_8225CD48) {
  SBX_TYPE12_FALLBACK(sub_8225CD48)
  game::Type12MenuInitStates(g, At<FrontEndScreen>(ctx.r3.u32));
}

// ---- The leaderboard's adapters

using game::Type12Leaderboard;

SBX_TYPE12_HANDLER(sub_8225E320, ctx.r3.u64 = game::LeaderboardOpenMovie(g) ? 1 : 0)
SBX_TYPE12_HANDLER(sub_8225EB58, game::LeaderboardWaitForMovie(screen))
SBX_TYPE12_HANDLER(sub_8225EBB0, game::LeaderboardReenter(screen))
SBX_TYPE12_HANDLER(sub_8225EC00, game::LeaderboardUnload(g))
SBX_TYPE12_HANDLER(sub_8225EC40, game::LeaderboardBack(screen, dispatcher))
SBX_TYPE12_HANDLER(sub_8225ECB8, game::LeaderboardLeave(g, screen, dispatcher))
SBX_TYPE12_HANDLER(sub_8225ED78, game::LeaderboardShowHelpNodes(g))
SBX_TYPE12_HANDLER(sub_8225EE20, game::LeaderboardStartRead(g, dispatcher))
SBX_TYPE12_HANDLER(sub_8225E990, game::LeaderboardCreate(g, At<Type12Leaderboard>(ctx.r3.u32)))
SBX_TYPE12_HANDLER(sub_8225EAC8, game::LeaderboardDestroy(g, screen))
SBX_TYPE12_HANDLER(sub_8225E350, game::LeaderboardCloseHelp(At<Type12Leaderboard>(ctx.r3.u32)))
SBX_TYPE12_HANDLER(sub_8225E390, game::LeaderboardReadWindow(g, At<Type12Leaderboard>(ctx.r3.u32)))

// The moves: r3 the board; 1 when the window has to be read again.
#define SBX_TYPE12_BOARD_MOVE(name, move)                                 \
  extern "C" GUEST_FUNC(name) {                                           \
    SBX_TYPE12_FALLBACK(name)                                             \
    ctx.r3.u64 = move(At<Type12Leaderboard>(ctx.r3.u32)) ? 1 : 0;         \
  }
SBX_TYPE12_BOARD_MOVE(sub_8225E448, game::LeaderboardPageUp)
SBX_TYPE12_BOARD_MOVE(sub_8225E520, game::LeaderboardPageDown)
SBX_TYPE12_BOARD_MOVE(sub_8225E618, game::LeaderboardTop)
SBX_TYPE12_BOARD_MOVE(sub_8225E698, game::LeaderboardBottom)
SBX_TYPE12_BOARD_MOVE(sub_8225E750, game::LeaderboardBackHundred)
SBX_TYPE12_BOARD_MOVE(sub_8225E7F0, game::LeaderboardAheadHundred)
SBX_TYPE12_BOARD_MOVE(sub_8225E8B8, game::LeaderboardToPlayer)
#undef SBX_TYPE12_BOARD_MOVE

// ---- The online records' adapters

extern "C" GUEST_FUNC(sub_8225D5A0) {
  SBX_TYPE12_FALLBACK(sub_8225D5A0)
  game::LeaderboardRowIds(At<uint8_t>(ctx.r3.u32), ctx.r4.u32);
}
extern "C" GUEST_FUNC(sub_8225D6D0) {
  SBX_TYPE12_FALLBACK(sub_8225D6D0)
  ctx.r3.u64 = game::LeaderboardRowValue64(ctx.r3.u32);
}
#define SBX_TYPE12_ROW_WORD(name, id)                                       \
  extern "C" GUEST_FUNC(name) {                                             \
    SBX_TYPE12_FALLBACK(name)                                               \
    ctx.r3.u64 = game::LeaderboardRowWord(ctx.r3.u32, id);                  \
  }
SBX_TYPE12_ROW_WORD(sub_8225D730, 0x10000002u)
SBX_TYPE12_ROW_WORD(sub_8225D7E8, 0x1000000Au)
SBX_TYPE12_ROW_WORD(sub_8225D980, 0x10000007u)
#undef SBX_TYPE12_ROW_WORD
#define SBX_TYPE12_ROW_LOW(name, id)                                        \
  extern "C" GUEST_FUNC(name) {                                             \
    SBX_TYPE12_FALLBACK(name)                                               \
    ctx.r3.s64 = game::LeaderboardRowLow(ctx.r3.u32, id);                   \
  }
SBX_TYPE12_ROW_LOW(sub_8225D848, 0x20000008u)
SBX_TYPE12_ROW_LOW(sub_8225D8B0, 0x20000004u)
SBX_TYPE12_ROW_LOW(sub_8225D918, 0x20000005u)
#undef SBX_TYPE12_ROW_LOW
extern "C" GUEST_FUNC(sub_8225D790) {
  SBX_TYPE12_FALLBACK(sub_8225D790)
  ctx.r3.u64 = game::LeaderboardRowColumn2(ctx.r3.u32);
}
extern "C" GUEST_FUNC(sub_8225D9E0) {
  SBX_TYPE12_FALLBACK(sub_8225D9E0)
  ctx.r3.u64 = game::LeaderboardCarLogo(ctx.r3.s32);
}
extern "C" GUEST_FUNC(sub_8225DB88) {
  SBX_TYPE12_FALLBACK(sub_8225DB88)
  ctx.r3.u64 = game::LeaderboardBoardOf(ctx.r3.u32);
}
extern "C" GUEST_FUNC(sub_8225DBC8) {
  SBX_TYPE12_FALLBACK(sub_8225DBC8)
  ctx.r3.u64 = game::LeaderboardKindOf(ctx.r3.u32);
}
extern "C" GUEST_FUNC(sub_8225DC08) {
  SBX_TYPE12_FALLBACK(sub_8225DC08)
  game::LeaderboardReadPlayerRank(g, ctx.r3.u32);
}
extern "C" GUEST_FUNC(sub_8225DDF0) {
  SBX_TYPE12_FALLBACK(sub_8225DDF0)
  game::LeaderboardReadAroundPlayer(g, ctx.r3.u32);
}
extern "C" GUEST_FUNC(sub_8225DE80) {
  SBX_TYPE12_FALLBACK(sub_8225DE80)
  ctx.r3.u64 = game::OnlineCarUnpack(g, At<game::Car>(ctx.r3.u32));
}
// r3 the 16 bytes, r4 the id (64 bits), r5 the word.
extern "C" GUEST_FUNC(sub_8225E098) {
  SBX_TYPE12_FALLBACK(sub_8225E098)
  game::OnlineSessionSet(At<uint8_t>(ctx.r3.u32), ctx.r4.u64, ctx.r5.u32);
}
extern "C" GUEST_FUNC(sub_8225E0D0) {
  SBX_TYPE12_FALLBACK(sub_8225E0D0)
  game::OnlineSessionGet(At<uint8_t>(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_8225E100) {
  SBX_TYPE12_FALLBACK(sub_8225E100)
  game::OnlineEventsNote(ctx.r3.u32);
}
extern "C" GUEST_FUNC(sub_8225E170) {
  SBX_TYPE12_FALLBACK(sub_8225E170)
  ctx.r3.u64 = game::OnlineEventsPoll(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}
extern "C" GUEST_FUNC(sub_8225E218) {
  SBX_TYPE12_FALLBACK(sub_8225E218)
  game::SystemLinkEndSession(g);
}
