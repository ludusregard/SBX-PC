// The type 6 and 7 modes' first screens (Type6Screen0, Type7Screen0): the
// mode's menu on UI movie 22 over the garage stage, the car shown, the quit
// confirm.

#include <iterator>

#include "game/car_registry.h"
#include "game/career.h"
#include "game/car_makers.h"
#include "game/front_end_movies.h"
#include "game/front_end_screens.h"
#include "game/game_modes.h"
#include "game/garage_stage.h"
#include "game/memory.h"
#include "game/menu.h"
#include "game/menu_sounds.h"
#include "game/mode_tick.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/save_data.h"
#include "game/sound_layer.h"
#include "game/stand_models.h"
#include "game/type67_screens.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "game/power_graph.h"
#include "renderer/buffers.h"
#include "subtick/per_frame_logic.h"

namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::u32_be;

constexpr uint32_t kMenuMovie = 22;
constexpr uint32_t kConfirmMovie = 16;

constexpr uint32_t kOpenState = 1;
constexpr uint32_t kClosedState = 7;
constexpr uint32_t kWaitState = 9;
constexpr uint32_t kPowerGraphState = 10;

constexpr int32_t kOpenStep = 0;
constexpr int32_t kGoOnStep = 3;

// The stage's command after making the car's model.
constexpr uint32_t kStageShowCommand = 14;

constexpr int32_t kFadeOutPasses = 15;  // [0x82001BE8]
constexpr int32_t kSetUpCarFadePasses = 1;

// The confirm's strings: the quit question, asked again (type 6), yes, no.
constexpr uint32_t kQuitString = 27;
constexpr uint32_t kQuitAgainString = 29;
constexpr uint32_t kYesString = 2;
constexpr uint32_t kNoString = 3;

// Menu music (bank 1 cue 0) back on after the back cue (2) is stopped.
constexpr uint32_t kSoundManager = 0x826B5960;
constexpr uint32_t kMenuBank = 1;
constexpr uint32_t kMusicCue = 0;
constexpr uint32_t kBackCue = 2;

// What differs between the two screens.
struct FirstScreenKind {
  uint32_t car;              // Type67Car
  uint32_t movie_file;       // UI movie 22's file
  uint32_t leave_message;
  uint32_t car_message;      // SetUpCar's: the car is set
  uint32_t no_car_message;   // ... the garage is empty
  uint32_t confirm_message;  // Opens the quit confirm.
  int32_t last_row;
  uint32_t cursor_60;
  int32_t info_scene;        // The car info's scene and its first text child.
  uint32_t spec_child;
  const uint32_t* info_strings;
  uint32_t info_count;
  // The rows' messages (the first one also brings the music back); the row
  // after them opens the power graph.
  const uint32_t* row_messages;
  uint32_t row_count;
  int32_t cursor_node;
};

constexpr uint32_t kType6InfoStrings[] = {109, 120, 110, 113, 114};
constexpr uint32_t kType7InfoStrings[] = {109, 110, 113, 114};
constexpr uint32_t kType6RowMessages[] = {14, 16, 18, 26};
constexpr uint32_t kType7RowMessages[] = {13, 15, 23};

constexpr FirstScreenKind kType6{kType6Car, 22563, 4, 6, 20, 7, 4, 5, 4, 10, kType6InfoStrings, 5,
                                 kType6RowMessages, 4, 4};
constexpr FirstScreenKind kType7{kType7Car, 22568, 3, 5, 17, 6, 3, 4, 3, 12, kType7InfoStrings, 4,
                                 kType7RowMessages, 3, 3};

FirstScreen* Type6Of(uint32_t address) { return &At<Type6Screen0>(address)->screen; }
FirstScreen* Type7Of(uint32_t address) { return &At<Type7Screen0>(address)->screen; }

FirstScreenState* StateOf(FirstScreen* screen) { return At<FirstScreenState>(screen->state); }
ScreenPages* PagesOf(FirstScreen* screen) { return At<ScreenPages>(screen->pages); }
MenuCursor* CursorOf(FirstScreen* screen) { return At<MenuCursor>(screen->cursor); }
UiMovie* MenuMovie() { return FindMovie(kMenuMovie); }

Car* CarObject(uint32_t car) { return At<Car>(car); }

// The garage's selected car copied as the screen's car (the garage tab),
// after GarageCar::Reset. False (and no copy) when the garage is empty.
bool PickGarageCar(Guest& g, Type67Car* car, SaveData* save) {
  GarageCarReset(g, reinterpret_cast<GarageCar*>(car));  // GarageCar::Reset
  SaveGarage& garage = save->garage;
  if (uint16_t(garage.list.count) == 0) {
    return false;
  }
  renderer::Memcpy(g, AddressOf(car), AddressOf(&garage.Selected()), uint32_t(sizeof(SavedCar)));  // memcpy
  car->tab = 2;
  car->entry = int32_t(garage.selected);
  car->color = int16_t(At<Car>(AddressOf(&garage.Selected()))->unknown_0);
  return true;
}

// UI movie 22 opened and the stage's car model made (the default block).
void OpenMovie(Guest& g, const FirstScreenKind& kind) {
  UiMoviesOpen(g, kMenuMovie, kind.movie_file);
  const uint32_t block = CarModelBlock(0u);  // CarModels::BlockOf
  StandScreens* stand = At<StandScreens>(*At<u32_be>(kStandScreens));
  GarageStageMakeModel(g, stand->holder, block, 1u);  // GarageStage::MakeModel
  stand = At<StandScreens>(*At<u32_be>(kStandScreens));
  GarageStageCommand(g, stand->holder, kStageShowCommand);
}

void Suspend(Guest& g, FirstScreen* screen) {
  if (screen->deletes_movie == 0) {
    return;
  }
  DeleteMovie(g, kMenuMovie);
  screen->movie_loaded = 0;
}

// OnEnter: the state, pages and cursor allocated and reset; loads at once
// when it opens at the start.
void Enter(Guest& g, FirstScreen* screen, const FirstScreenKind& kind) {
  screen->state = AllocPages(g, sizeof(FirstScreenState));
  screen->pages = AllocPages(g, sizeof(ScreenPages));
  screen->cursor = AllocPages(g, sizeof(MenuCursor));
  if (screen->pages != 0) {
    ScreenPages* pages = PagesOf(screen);
    pages->next = 0;
    pages->page = 0;
    pages->unknown_8 = 0;
    pages->unknown_20 = kNoPage;
    pages->pending = kNoPage;
    pages->unknown_24 = 0;
  }
  FirstScreenState* state = StateOf(screen);
  state->answer = -1;
  state->unknown_68 = 0;
  state->loading_shown = 0;
  screen->row = 0;
  MenuCursor* cursor = CursorOf(screen);
  cursor->first_row = 0;
  cursor->last_row = kind.last_row;
  cursor->wraps = 1;
  cursor->row = 0;
  cursor->previous_row = 0;
  cursor->moved = 0;
  cursor->wrapped = 0;
  cursor->unknown_44 = 0;
  cursor->unknown_48 = 0;
  cursor->unknown_52 = 0;
  cursor->unknown_56 = 0;
  cursor->unknown_60 = kind.cursor_60;
  cursor->side = 0;
  cursor->player = 0;
  cursor->up_down_locked = 0;
  cursor->left_right_step_rows = 0;
  cursor->shoulders_step_rows = 0;
  screen->machine.state = screen->opens_at_start != 0 ? kOpenState : kWaitState;
}

void WaitForMovie(FirstScreen* screen) {
  if (screen->movie_loaded != 0) {
    screen->machine.state = kWaitState;
  } else if (MovieLoaded(kMenuMovie)) {
    screen->movie_loaded = 1;
  }
}

// The car's info texts: the info scene's labels, then its class and names
// from a car built on the original's frame (type 6 from the model, type 7
// from the car's bytes).
void ShowCarInfo(Guest& g, const FirstScreenKind& kind) {
  UiMovie* movie = MenuMovie();
  ResetPose(g, movie);
  for (uint32_t i = 0; i < kind.info_count; i++) {
    SetSceneText(g, movie, kind.info_scene, 5 + i, kind.info_strings[i]);
  }
  const bool type6 = kind.car == kType6Car;
  guest::StackFrame frame(g.ctx, type6 ? 4064 : 4048);
  Car* car = At<Car>(frame.Local(type6 ? 128 : 112));
  race_setup::InitCar(g, car);
  Car* shown = CarObject(kind.car);
  if (type6) {
    race_setup::SetModel(g, car, shown->car_id);
    car->unknown_3888 = car->unknown_3888 | 1;
  } else {
    renderer::Memcpy(g, AddressOf(car), AddressOf(shown), SavedCar::kCarBytes);  // memcpy
  }
  RefreshCar(g, *car);
  SetMovieText(g, movie, kind.spec_child, car->setup.block2.unknown_129 + 1935u);  // Car::GetSpecSheet
  SetMovieText(g, movie, kind.spec_child + 1, CarString(CarText::kMaker, int32_t(uint32_t(CarObject(kind.car)->car_id))));
  SetMovieText(g, movie, kind.spec_child + 2, CarString(CarText::kName, int32_t(uint32_t(CarObject(kind.car)->car_id))));
}

// Show: the garage's car picked when none is, the cursor back on its row,
// the car info, and the opening step.
void Show(Guest& g, FirstScreen* screen, const FirstScreenKind& kind) {
  guest::StackFrame frame(g.ctx, 128);  // The original's, so the car info's sits where it did.
  Type67Car* car = At<Type67Car>(kind.car);
  car->unknown_1964 = 0;
  StateOf(screen)->loading_shown = 0;
  if (car->tab == -1) {
    SaveData* save = SaveDataOf(0);
    if (!PickGarageCar(g, car, save)) {
      CarSetModelAndClass(g, At<SavedCar>(AddressOf(car)), 0);  // Car::SetModelAndClass
      Car* object = CarObject(kind.car);
      if (object->unknown_4 == -1) {
        object->unknown_4 = 0;
      }
      object->unknown_2 = object->unknown_0;
      object->unknown_0 = 0;
      car->tab = 0;
      car->entry = 0;
      car->color = 0;
    }
  }
  MenuCursor* cursor = CursorOf(screen);
  const int32_t row = cursor->row;
  cursor->row = screen->row;
  cursor->previous_row = row;
  ShowCarInfo(g, kind);
  StartTransition(PagesOf(screen), kOpenStep, kNoPage, kOpenStep);
}

void Leave(Guest& g, FirstScreen* screen, MessageDispatcher* messages, const FirstScreenKind& kind) {
  if (kind.car == kType6Car) {
    screen->machine.state = kClosedState;
    DeleteMovie(g, kMenuMovie);
  } else {
    DeleteMovie(g, kMenuMovie);
    screen->machine.state = kClosedState;
  }
  QueueMessage(messages, kind.leave_message);
}

// SetUpCar: the garage's car picked when none is (an empty garage posts its
// own message), then the fade out.
void SetUpCar(Guest& g, MessageDispatcher* messages, const FirstScreenKind& kind) {
  SaveData* save = SaveDataOf(0);
  Type67Car* car = At<Type67Car>(kind.car);
  uint32_t message = kind.car_message;
  if (car->tab == -1 && !PickGarageCar(g, car, save)) {
    message = kind.no_car_message;
  }
  QueueMessage(messages, message);
  ScreenFadesFadeOut(kSetUpCarFadePasses, 0, 0, 0, 0);
}

// The quit confirm opened on `string`, its cursor on no (1) or yes (0).
void Confirm(Guest& g, MessageDispatcher* messages, uint32_t string, uint32_t row, const FirstScreenKind& kind) {
  UiMovie* movie = FindMovie(kConfirmMovie);
  SetMovieText(g, movie, 0, string);
  SetSceneText(g, movie, 1, 3, kYesString);
  SetSceneText(g, movie, 1, 4, kNoString);
  movie->cursor = row;
  QueueMessage(messages, kind.confirm_message);
}

// The row chosen: its message (the first row's brings the menu music back),
// or the power graph.
void ChosenPage(Guest& g, FirstScreen* screen, MessageDispatcher* messages, const FirstScreenKind& kind) {
  const uint32_t row = uint32_t(CursorOf(screen)->row);
  if (row == kind.row_count) {
    screen->machine.state = kPowerGraphState;
    return;
  }
  if (row > kind.row_count) {
    return;
  }
  screen->machine.state = kWaitState;
  QueueMessage(messages, kind.row_messages[row]);
  if (row != 0) {
    return;
  }
  struct Locals {
    u32_be stop_cue;
    u32_be stop_bank;
    u32_be play_cue;
    u32_be play_bank;
  };
  guest::StackFrame frame(g.ctx, 112);
  Locals* locals = At<Locals>(frame.Local(80));
  locals->stop_bank = kMenuBank;
  locals->stop_cue = kBackCue;
  g.CallVirtual(At<u32_be>(*At<u32_be>(kSoundManager)), AudioManagerSlots::kStopCue, &locals->stop_bank,
                &locals->stop_cue);
  locals->play_bank = kMenuBank;
  locals->play_cue = kMusicCue;
  PlaySoundCue(g, &locals->play_bank, &locals->play_cue);  // Sound::Play
}

// The fade out started once, the movie run; true (and the movie's
// animations finished) once the fades are done.
bool FadeOutStep(Guest& g, FirstScreen* screen) {
  UiMovie* movie = MenuMovie();
  ScreenPages* pages = PagesOf(screen);
  if (pages->unknown_24 == 0) {
    ScreenFadesFadeOut(kFadeOutPasses, 0, 0, 0, 0);
    pages->unknown_24 = 1;
  }
  UiMovieRun(g, movie, 0u);
  const ScreenFades& fades = TheScreenFades();
  const bool done = (fades.out_count[0] | fades.in_count[0]) == 0;
  if (done) {
    FinishMovie(g, movie);
  }
  return done;
}

// The row's highlight (named 5 on) played and looped; type 7 finishes and
// unloops it first.
void PlayItem(Guest& g, FirstScreen* screen, const FirstScreenKind& kind) {
  UiMovie* movie = MenuMovie();
  const int32_t named = CursorOf(screen)->row + 5;
  if (kind.car == kType7Car) {
    FinishNamed(g, movie, named);
    UiMovieMoveNamedAnimation(movie, named, false);  // UiMovie::UnloopNamed
  }
  PlayNamed(g, movie, named, 1);
  LoopNamed(movie, named);
}

// The cursor node's first child put at the row (40 apart).
void PlaceCursor(FirstScreen* screen, int32_t row, const FirstScreenKind& kind) {
  (void)screen;
  MovieNode* node = UiMovieFindNode(MenuMovie(), -1, kind.cursor_node);
  Child(At<MovieGroup>(AddressOf(node)), 0)->y = float(int32_t(row * 40));
}

// ShowPage: the menu's buttons (type 6 scene 3, type 7 scene 2) by what
// the screen shows: 0 the menu, 1 the power graph, 2 the quit confirm, 3 and
// 4 (type 6) after the save's answer.
void ShowNode(Guest& g, UiMovie* movie, int32_t scene, int32_t node) {
  UiMovieShowNode(movie, scene, node);  // UiMovie::ShowNode
}

void HideNode(Guest& g, UiMovie* movie, int32_t scene, int32_t node) {
  UiMovieHideNode(movie, scene, node);  // UiMovie::HideNode
}

void SetTexture(Guest& g, UiMovie* movie, int32_t scene, int32_t node, uint32_t entry) {
  UiMovieSetNodeTexture(movie, scene, node, entry);  // UiMovie::SetNodeTexture
}

void ShowType6Page(Guest& g, int32_t page) {
  constexpr int32_t kScene = 3;
  UiMovie* movie = MenuMovie();
  ShowNode(g, movie, kScene, 4);
  ShowNode(g, movie, kScene, 5);
  for (int32_t node : {6, 7, 8, 9, 13, 14}) {
    HideNode(g, movie, kScene, node);
  }
  switch (page) {
    case 0:
    case 2:
      ShowNode(g, movie, kScene, 6);
      ShowNode(g, movie, kScene, 7);
      SetTexture(g, movie, kScene, 4, 0);
      SetTexture(g, movie, kScene, 6, page == 0 ? 6 : 1);
      SetTexture(g, movie, kScene, 5, 0);
      SetTexture(g, movie, kScene, 7, page == 0 ? 2 : 1);
      break;
    case 1:
      SetTexture(g, movie, kScene, 4, 6);
      SetTexture(g, movie, kScene, 5, 1);
      break;
    case 3:
      SetTexture(g, movie, kScene, 4, 0);
      SetTexture(g, movie, kScene, 5, 0);
      break;
    default:
      HideNode(g, movie, kScene, 4);
      HideNode(g, movie, kScene, 5);
      break;
  }
}

void ShowType7Page(Guest& g, int32_t page) {
  constexpr int32_t kScene = 2;
  UiMovie* movie = MenuMovie();
  for (int32_t node : {4, 5, 6, 7}) {
    ShowNode(g, movie, kScene, node);
  }
  HideNode(g, movie, kScene, 8);
  HideNode(g, movie, kScene, 9);
  if (page == 1) {
    SetTexture(g, movie, kScene, 4, 6);
    SetTexture(g, movie, kScene, 5, 1);
    HideNode(g, movie, kScene, 6);
    HideNode(g, movie, kScene, 7);
    return;
  }
  SetTexture(g, movie, kScene, 4, 0);
  SetTexture(g, movie, kScene, 6, page == 0 ? 6 : 1);
  SetTexture(g, movie, kScene, 5, 0);
  SetTexture(g, movie, kScene, 7, page == 0 ? 2 : 1);
}

void ShowKindPage(Guest& g, int32_t page, const FirstScreenKind& kind) {
  if (kind.car == kType6Car) {
    ShowType6Page(g, page);
  } else {
    ShowType7Page(g, page);
  }
}

// The help line (scene 2 in type 6, 1 in type 7) for the row, scrolling.
void ShowHelp(Guest& g, int32_t row, const FirstScreenKind& kind) {
  UiMovie* movie = MenuMovie();
  constexpr uint32_t kType6Help[] = {921, 922, 917, 918, 919};
  constexpr uint32_t kType7Help[] = {920, 917, 918, 919};
  const bool type6 = kind.car == kType6Car;
  const int32_t scene = type6 ? 2 : 1;
  uint32_t string = 920;
  if (row >= 0 && row < (type6 ? 5 : 4)) {
    string = type6 ? kType6Help[row] : kType7Help[row];
  }
  UiMovieRestartTextScroll(g, movie, scene, 0u);
  SetSceneText(g, movie, scene, 0, string);
  UiMovieScrollText(g, movie, scene, 0u, 1u);
}

constexpr int32_t kMenuPage = 0;
constexpr int32_t kPowerGraphPage = 1;
constexpr int32_t kQuitPage = 2;  // Type 6's buttons while the confirm is open.
constexpr int32_t kChosenPage = 3;  // Type 7's is 2.
constexpr int32_t kQuitAnsweredButtons = 3;

// The menu page back, its buttons and no answer.
void BackToMenu(Guest& g, FirstScreen* screen, const FirstScreenKind& kind) {
  ShowPage(PagesOf(screen), kMenuPage);
  StateOf(screen)->answer = -1;
  ShowKindPage(g, kMenuPage, kind);
}

// The power graph page: back on the menu once the power graph screen was
// left (the answer back); the car's power graph drawn.
void PowerGraphPage(Guest& g, FirstScreen* screen, const FirstScreenKind& kind) {
  if (StateOf(screen)->answer == 2) {
    BackToMenu(g, screen, kind);
  }
  CarListDrawCarPowerGraph(g, kind.car);
}

uint32_t RunMenuMovie(Guest& g, UiMovie* movie) {
  return UiMovieRun(g, movie, 0u);
}

// The menu's named animations: the rows' highlights from 5, the up and down
// arrows, the opening and its loop, the cursor's loop.
constexpr int32_t kFirstRowNamed = 5;
constexpr int32_t kUpNamed = 15;
constexpr int32_t kDownNamed = 16;
constexpr int32_t kOpeningNamed = 48;
constexpr int32_t kBackgroundNamed = 0;
constexpr int32_t kCursorNamed = 43;
constexpr int32_t kFadeInPasses = 5;  // [0x82001BE4]

// The row's highlight and help (type 7 the help first).
void PlayItemAndHelp(Guest& g, FirstScreen* screen, int32_t row, const FirstScreenKind& kind) {
  if (kind.car == kType7Car) {
    ShowHelp(g, row, kind);
    PlayItem(g, screen, kind);
  } else {
    PlayItem(g, screen, kind);
    ShowHelp(g, row, kind);
  }
}

// OpeningStep: the opening animations and the fade in once, the buttons,
// cursor and help; true once the opening has played (the cursor's loop
// started).
bool OpeningStep(Guest& g, FirstScreen* screen, const FirstScreenKind& kind) {
  UiMovie* movie = MenuMovie();
  ScreenPages* pages = PagesOf(screen);
  const bool type7 = kind.car == kType7Car;
  if (pages->unknown_24 == 0) {
    FinishMovie(g, movie);
    if (type7) {
      FinishNamed(g, movie, kOpeningNamed);
    }
    PlayNamed(g, movie, kOpeningNamed);
    if (type7) {
      FinishNamed(g, movie, kBackgroundNamed);
    }
    PlayNamed(g, movie, kBackgroundNamed, 1);
    LoopNamed(movie, kBackgroundNamed);
    ScreenFadesFadeIn(kFadeInPasses, 0, 0, 0, 0);
    PlaceCursor(screen, CursorOf(screen)->row, kind);
    ShowKindPage(g, 0, kind);
    ShowHelp(g, CursorOf(screen)->row, kind);
    if (type7) {
      PlayItem(g, screen, kind);
    }
    pages->unknown_24 = 1;
  }
  const bool done = RunMenuMovie(g, movie) == 0;
  if (done) {
    if (type7) {
      FinishNamed(g, movie, kCursorNamed);
    } else {
      PlayItem(g, screen, kind);
    }
    PlayNamed(g, movie, kCursorNamed, 1);
    LoopNamed(movie, kCursorNamed);
  }
  return done;
}

// CursorStep: the row before stopped; a move of one row plays its arrow
// (type 7 with the next), a jump places the cursor; the row's highlight and
// help.
void CursorStep(Guest& g, FirstScreen* screen, const FirstScreenKind& kind) {
  UiMovie* movie = MenuMovie();
  MenuCursor* cursor = CursorOf(screen);
  const int32_t previous = cursor->previous_row;
  const int32_t row = cursor->row;
  const int32_t moved = row - previous;
  FinishNamed(g, movie, previous + kFirstRowNamed);
  UiMovieMoveNamedAnimation(movie, previous + kFirstRowNamed, false);  // UiMovie::UnloopNamed
  FinishNamed(g, movie, kUpNamed);
  FinishNamed(g, movie, kDownNamed);
  const uint32_t with_next = kind.car == kType7Car ? 1 : 0;
  if (uint32_t(moved + 1) > 2) {
    PlaceCursor(screen, row, kind);
  } else if (moved > 0) {
    PlayNamed(g, movie, kDownNamed, with_next);
  } else if (moved < 0) {
    PlayNamed(g, movie, kUpNamed, with_next);
  }
  PlayItemAndHelp(g, screen, row, kind);
  RunMenuMovie(g, movie);
}

// BackStep: every row's highlight and the arrows stopped, the cursor placed
// on its row with its highlight and help.
void BackStep(Guest& g, FirstScreen* screen, const FirstScreenKind& kind) {
  UiMovie* movie = MenuMovie();
  for (int32_t row = 0; row <= kind.last_row; row++) {
    FinishNamed(g, movie, row + kFirstRowNamed);
  }
  FinishNamed(g, movie, kUpNamed);
  FinishNamed(g, movie, kDownNamed);
  const int32_t row = CursorOf(screen)->row;
  PlaceCursor(screen, row, kind);
  PlayItemAndHelp(g, screen, row, kind);
  RunMenuMovie(g, movie);
}

// MenuPage: a move steps the highlight; button 163 opens the car's power
// graph; accept runs a row's step (type 6's last row and type 7's fourth
// open the quit confirm); cancel goes to the last row.
void MenuPage(Guest& g, FirstScreen* screen, MessageDispatcher* messages, const FirstScreenKind& kind) {
  constexpr uint32_t kPowerGraphButton = 163;
  constexpr int32_t kCursorStep = 2;
  constexpr int32_t kBackStep = 1;
  const bool type6 = kind.car == kType6Car;
  MenuCursorUpdate(g, CursorOf(screen));
  ScreenPages* pages = PagesOf(screen);
  if (CursorOf(screen)->moved != 0) {
    PlayMenuSound(g, 4);
    StartTransition(pages, kCursorStep, kNoPage, kMenuPage);
    return;
  }
  if (MenuCursorPressed(g, CursorOf(screen), kPowerGraphButton)) {
    PlayMenuSound(g, 0);
    Type67Car* car = At<Type67Car>(kind.car);
    PowerGraphSetCar(g, AddressOf(car), car->tab + 3);  // The power graph's car.
    QueueMessage(messages, type6 ? 21 : 18);
    ShowPage(PagesOf(screen), kPowerGraphPage);
    ShowKindPage(g, kPowerGraphPage, kind);
    return;
  }
  if (MenuCursorPressed(g, CursorOf(screen), kMenuAccept)) {
    PlayMenuSound(g, 0);
    screen->row = CursorOf(screen)->row;
    const uint32_t row = uint32_t(CursorOf(screen)->row);
    const uint32_t quit_row = uint32_t(kind.last_row);
    if (row < quit_row) {
      StartTransition(PagesOf(screen), kGoOnStep, kNoPage, type6 ? kChosenPage : 2);
    } else if (row == quit_row) {
      Confirm(g, messages, kQuitString, 1, kind);
      HidePage(PagesOf(screen));
      if (type6) {
        Type6Screen0* type6_screen = At<Type6Screen0>(AddressOf(screen));
        type6_screen->unknown_9656 = 0;
        type6_screen->confirm = 4;
      }
      ShowKindPage(g, kQuitPage, kind);
    }
    return;
  }
  if (MenuCursorPressed(g, CursorOf(screen), kMenuCancel)) {
    PlayMenuSound(g, 2);
    MenuCursor* cursor = CursorOf(screen);
    const int32_t row = cursor->row;
    cursor->row = kind.last_row;
    cursor->previous_row = row;
    StartTransition(PagesOf(screen), kBackStep, kNoPage, kMenuPage);
  }
}

// Type6Screen0::OnDialogClosed: the quit question's yes asks again; the
// second yes posts 29 (the save) with the answered buttons, its no goes on
// to the chosen step; no or back returns to the menu.
void Type6DialogClosed(Guest& g, Type6Screen0* type6, MessageDispatcher* messages) {
  FirstScreen* screen = &type6->screen;
  const int32_t confirm = type6->confirm;
  if (confirm != 4 && confirm != 5) {
    return;
  }
  type6->confirm = -1;
  const uint32_t answer = uint32_t(StateOf(screen)->answer);
  if (answer >= 3) {
    return;
  }
  if (answer == 2 || (answer == 0 && confirm == 4)) {
    BackToMenu(g, screen, kType6);
    return;
  }
  if (confirm == 4) {
    HidePage(PagesOf(screen));
    StateOf(screen)->answer = -1;
    Confirm(g, messages, kQuitAgainString, 0, kType6);
    type6->unknown_9656 = 0;
    type6->confirm = 5;
    ShowKindPage(g, kQuitPage, kType6);
  } else if (answer == 0) {
    StartTransition(PagesOf(screen), kGoOnStep, kNoPage, kChosenPage);
    StateOf(screen)->answer = -1;
  } else {
    ShowPage(PagesOf(screen), kQuitPage);
    StateOf(screen)->answer = -1;
    QueueMessage(messages, 29);
    ShowKindPage(g, kQuitAnsweredButtons, kType6);
  }
}

// Type7Screen0::OnDialogClosed: yes goes on to the chosen step; no or back
// returns to the menu.
void Type7DialogClosed(Guest& g, FirstScreen* screen) {
  const uint32_t answer = uint32_t(StateOf(screen)->answer);
  if (answer == 1) {
    StartTransition(PagesOf(screen), kGoOnStep, kNoPage, 2);
    StateOf(screen)->answer = -1;
  } else if (answer < 3) {
    BackToMenu(g, screen, kType7);
  }
}

GarageStageHolder* StageHolder() {
  return At<StandScreens>(*At<u32_be>(kStandScreens))->holder;
}

// The stage's loading sign (named 45 then looping 44 while the model loads,
// 46 once loaded) and the car's model: requested until the stage takes it
// (+1964 set), then set up from a car built on the original's frame; after
// that the stage steps.
void UpdateStage(Guest& g, FirstScreen* screen, UiMovie* movie, const FirstScreenKind& kind) {
  constexpr int32_t kLoadingNamed = 45;
  constexpr int32_t kLoadingLoop = 44;
  constexpr int32_t kLoadedNamed = 46;
  Type67Car* car = At<Type67Car>(kind.car);
  if (car->tab == -1) {
    return;
  }
  GarageStageHolder* holder = StageHolder();
  const uint32_t loading = GarageStageIsBusy(g, holder);  // GarageStage::IsLoading (probably)
  FirstScreenState* state = StateOf(screen);
  if (loading != 0) {
    if (state->loading_shown == 0) {
      state->loading_shown = 1;
      FinishNamed(g, movie, kLoadingNamed);
      PlayNamed(g, movie, kLoadingNamed, 1);
      FinishNamed(g, movie, kLoadingLoop);
      PlayNamed(g, movie, kLoadingLoop, 1);
      LoopNamed(movie, kLoadingLoop);
    }
  } else if (state->loading_shown == 1) {
    state->loading_shown = 0;
    FinishNamed(g, movie, kLoadingLoop);
    FinishNamed(g, movie, kLoadedNamed);
    PlayNamed(g, movie, kLoadedNamed, 1);
  }
  if (car->unknown_1964 != 0) {
    subtick::PerFrameLogic_GarageStageStep(g, AddressOf(holder), 0u, 1u);  // GarageStage::Step
    return;
  }
  const uint32_t block = CarModelBlock(CarObject(kind.car)->car_id);  // CarModels::BlockOf
  car->unknown_1964 = GarageStageReloadModel(g, StageHolder(), block);  // GarageStage::ReloadModel
  if (car->unknown_1964 != 1) {
    return;
  }
  guest::StackFrame frame(g.ctx, 4064);
  Car* shown = At<Car>(frame.Local(96));
  race_setup::InitCar(g, shown);
  renderer::Memcpy(g, AddressOf(shown), AddressOf(car), SavedCar::kCarBytes);  // memcpy
  shown->unknown_3888 = shown->unknown_3888 | 1;
  RefreshCar(g, *shown);
  GarageStageSetCar(g, holder, AddressOf(shown), -1);  // GarageStage::SetCar
  holder->stage.get()->plates = car->tab == 2 ? 1 : 0;  // GarageStage::SetPlates
}

// Type6Screen0::Update: the step from the table in .data to its end, else
// the movie run; then the stage.
void Type6Update(Guest& g, FirstScreen* screen) {
  constexpr uint32_t kType6Steps = 0x82626728;
  UiMovie* movie = MenuMovie();
  const int32_t step = PagesOf(screen)->pending;
  if (step != kNoPage) {
    if (g.CallAddress(*guest::Element<u32_be>(kType6Steps, uint32_t(step)), AddressOf(screen)) != 0) {
      FinishTransition(PagesOf(screen));
    }
  } else {
    RunMenuMovie(g, movie);
  }
  UpdateStage(g, screen, movie, kType6);
}

// Type7Screen0::Update: the step from its member table (opening, back,
// cursor, fade out; built on first use) to its end, else the movie run; then
// the stage.
void Type7Update(Guest& g, Type7Screen0* screen0) {
  constexpr uint32_t kType7Steps = 0x8280EE44;
  constexpr uint32_t kType7StepsGuard = 0x8280EE64;
  FirstScreen* screen = &screen0->screen;
  UiMovie* movie = MenuMovie();
  {
    guest::StackFrame frame(g.ctx, 4080);  // The original's, for the steps' frames below it.
    const uint32_t table = MemberTable(kType7Steps, kType7StepsGuard, {0x822429C0, 0x82242BF8, 0x82242B10, 0x822422A0});
    const int32_t step = PagesOf(screen)->pending;
    if (step != kNoPage) {
      if (CallMember(g, table, step, screen0) != 0) {
        FinishTransition(PagesOf(screen));
      }
    } else {
      RunMenuMovie(g, movie);
    }
  }
  UpdateStage(g, screen, movie, kType7);
}

// ---- The state machines' Inits

using Transition = game::Transition;

// Type6Screen0's (messages: 1 tick, 0 update, 4 leave, 5 suspend, 3 the
// wait's end, 6 reenter, 9, 10 and 12 the confirm's yes, no and back, 13
// the dialog closed, 30 go on, 31 back to the menu, 34 set up the car, 24
// back from the power graph).
constexpr Transition kType6Transitions[] = {
    {0, 1, 0x82231E00, 0},   // OnEnter
    {7, 4, 0x82231C80, 6},   // OnLeft
    {5, 1, 0x822332E8, 0},   // Draw
    {5, 0, 0x82233318, 0},   // Update
    {1, 1, 0x82231CF8, 2},   // OpenMovie
    {2, 1, 0x82231F28, 0},   // WaitForMovie
    {4, 1, 0x82232090, 5},   // Show
    {5, 5, 0x82231D58, 8},   // Suspend
    {8, 3, 0x82274630, 0},   // ScreenMachine::Wait
    {9, 6, 0x821BA140, 0},   // ScreenMachine::Reenter
    {5, 4, 0x82232208, 0},   // Leave
    {9, 4, 0x82232208, 0},
    {10, 4, 0x82232208, 0},
    {7, 4, 0x82231C80, 6},
    {5, 9, 0x82231DA0, 0},   // PickYes
    {5, 10, 0x82231DB0, 0},  // PickNo
    {5, 12, 0x82231DC0, 0},  // PickBack
    {5, 13, 0x82232B78, 0},  // OnDialogClosed
    {5, 30, 0x82231DD0, 0},  // GoOn
    {5, 31, 0x82232D38, 0},  // BackToMenu
    {9, 34, 0x82232290, 0},  // SetUpCar
    {5, 24, 0x82231DC0, 0},  // PickBack
};
constexpr FunctorSlots kType6Slots[] = {
    {772, 804}, {164, 868}, {484, 1188}, {228, 932}, {740, 1444}, {292, 996}, {548, 1252}, {356, 1060},
    {676, 1380}, {420, 1124}, {612, 1316}, {132, 836}, {196, 900}, {260, 964}, {324, 1028}, {388, 1092},
    {452, 1156}, {516, 1220}, {580, 1284}, {644, 1348}, {708, 1412}, {100, 1476}};

// Type7Screen0's (its messages one lower: 3 leave, 4 suspend, 2 the wait's
// end, 5 reenter, 8, 9 and 11 yes, no and back, 12 closed, 28 set up the
// car, 21 back from the power graph).
constexpr Transition kType7Transitions[] = {
    {0, 1, 0x82241A98, 0},   // OnEnter
    {7, 3, 0x82241948, 6},   // OnLeft
    {5, 1, 0x82242C98, 0},   // Draw
    {5, 0, 0x82242D50, 0},   // Update
    {1, 1, 0x822419C0, 2},   // OpenMovie
    {2, 1, 0x82241BC0, 0},   // WaitForMovie
    {4, 1, 0x82241D18, 5},   // Show
    {5, 4, 0x82241A20, 8},   // Suspend
    {8, 2, 0x8224E2D0, 0},   // Screen::Wait
    {9, 5, 0x82239AD0, 0},   // Screen::Reenter
    {5, 3, 0x82241E90, 0},   // Leave
    {9, 3, 0x82241E90, 0},
    {10, 3, 0x82241E90, 0},
    {7, 3, 0x82241948, 6},
    {5, 8, 0x82241A68, 0},   // PickYes
    {5, 9, 0x82241A78, 0},   // PickNo
    {5, 11, 0x82241A88, 0},  // PickBack
    {5, 12, 0x822426B0, 0},  // OnDialogClosed
    {9, 28, 0x82241F20, 0},  // SetUpCar
    {5, 21, 0x82241A88, 0},  // PickBack
};
constexpr FunctorSlots kType7Slots[] = {
    {708, 740}, {164, 804}, {676, 1316}, {228, 868}, {484, 1124}, {292, 932}, {612, 1252},
    {356, 996}, {548, 1188}, {420, 1060}, {132, 772}, {196, 836}, {260, 900}, {324, 964},
    {388, 1028}, {452, 1092}, {516, 1156}, {580, 1220}, {644, 1284}, {100, 1348}};

static_assert(std::size(kType6Transitions) == std::size(kType6Slots));
static_assert(std::size(kType7Transitions) == std::size(kType7Slots));

}  // namespace

// Type 7's transitions call members of the screen (its vtable before the
// machine): each functor the adjusted kind with the adjustment (0) written,
// words 4 and 5 the frame's, built and copied on the original's frame.
void AddMemberTransitions(Guest& g, StateTable* machine, uint32_t owner, const Transition* transitions,
                          const FunctorSlots* slots, size_t count, uint32_t frame_bytes) {
  constexpr uint32_t kKey = 80;
  constexpr size_t kFunctorWords = 6;
  guest::StackFrame frame(g.ctx, frame_bytes);
  for (size_t i = 0; i < count; i++) {
    const Transition& transition = transitions[i];
    const uint32_t built = frame.Local(slots[i].built);
    const uint32_t copy = frame.Local(slots[i].copy);
    // The member pointer, read back as one doubleword.
    u32_be* member = At<u32_be>(frame.Local(kKey));
    member[0] = transition.function;
    member[1] = 0;
    *At<u32_be>(built - 4) = built;
    u32_be* functor = At<u32_be>(built);
    functor[0] = HandlerVtables::kAdjusted;
    functor[1] = owner;
    functor[2] = transition.function;
    functor[3] = 0;
    u32_be* copied = At<u32_be>(copy);
    for (size_t w = 0; w < kFunctorWords; w++) {
      copied[w] = uint32_t(functor[w]);
    }
    *At<u32_be>(copy - 4) = copy;
    copied[kFunctorWords] = transition.next_state;
    StateKey* key = At<StateKey>(frame.Local(kKey));
    key->words[0] = transition.state;
    key->words[1] = transition.message;
    key->words[2] = 0;
    key->words[3] = 0;
    AddState(machine, *key, *At<Handler>(copy - 4));
  }
}

namespace {

}  // namespace
}  // namespace game

using game::kType6;
using game::kType7;
using game::MessageDispatcher;
using guest::At;

#define SBX_FIRST_SCREEN(address6, address7, call)          \
  extern "C" GUEST_FUNC(sub_##address6) {                   \
    SBX_TYPE67_FALLBACK(sub_##address6)                     \
    game::FirstScreen* screen = game::Type6Of(ctx.r3.u32);  \
    const game::FirstScreenKind& kind = kType6;             \
    call;                                                   \
  }                                                         \
  extern "C" GUEST_FUNC(sub_##address7) {                   \
    SBX_TYPE67_FALLBACK(sub_##address7)                     \
    game::FirstScreen* screen = game::Type7Of(ctx.r3.u32);  \
    const game::FirstScreenKind& kind = kType7;             \
    call;                                                   \
  }

#define SBX_MESSAGES At<MessageDispatcher>(ctx.r4.u32)

// OpenMovie
SBX_FIRST_SCREEN(82231CF8, 822419C0, ((void)screen, game::OpenMovie(g, kind)))
// Suspend
SBX_FIRST_SCREEN(82231D58, 82241A20, ((void)kind, game::Suspend(g, screen)))
// PickYes, PickNo and PickBack: the quit confirm's answer.
SBX_FIRST_SCREEN(82231DA0, 82241A68, ((void)kind, game::StateOf(screen)->answer = 1))
SBX_FIRST_SCREEN(82231DB0, 82241A78, ((void)kind, game::StateOf(screen)->answer = 0))
SBX_FIRST_SCREEN(82231DC0, 82241A88, ((void)kind, game::StateOf(screen)->answer = 2))
// OnEnter
SBX_FIRST_SCREEN(82231E00, 82241A98, game::Enter(g, screen, kind))
// WaitForMovie
SBX_FIRST_SCREEN(82231F28, 82241BC0, ((void)kind, game::WaitForMovie(screen)))
// ShowCarInfo
SBX_FIRST_SCREEN(82231F80, 82241C18, ((void)screen, game::ShowCarInfo(g, kind)))
// Show
SBX_FIRST_SCREEN(82232090, 82241D18, game::Show(g, screen, kind))
// Leave
SBX_FIRST_SCREEN(82232208, 82241E90, game::Leave(g, screen, SBX_MESSAGES, kind))
// SetUpCar
SBX_FIRST_SCREEN(82232290, 82241F20, ((void)screen, game::SetUpCar(g, SBX_MESSAGES, kind)))
// Confirm: the quit question, the cursor on no.
SBX_FIRST_SCREEN(822323D8, 82242068,
                 ((void)screen, game::Confirm(g, SBX_MESSAGES, game::kQuitString, 1, kind)))
// ChosenPage
SBX_FIRST_SCREEN(822325A0, 82242150, game::ChosenPage(g, screen, SBX_MESSAGES, kind))
// FadeOutStep
SBX_FIRST_SCREEN(82232700, 822422A0, ((void)kind, ctx.r3.u64 = game::FadeOutStep(g, screen) ? 1 : 0))
// PlayItem
SBX_FIRST_SCREEN(822327B8, 82242358, game::PlayItem(g, screen, kind))
// PlaceCursor: r4 the row.
SBX_FIRST_SCREEN(82232838, 822423F0, game::PlaceCursor(screen, ctx.r4.s32, kind))

// Type6Screen0::GoOn: the go-on step to its page.
extern "C" GUEST_FUNC(sub_82231DD0) {
  SBX_TYPE67_FALLBACK(sub_82231DD0)
  game::StartTransition(game::PagesOf(game::Type6Of(ctx.r3.u32)), game::kGoOnStep, game::kNoPage,
                        game::kGoOnStep);
}

// Type6Screen0::ConfirmAgain: asked again, the cursor on yes.
extern "C" GUEST_FUNC(sub_822324C0) {
  SBX_TYPE67_FALLBACK(sub_822324C0)
  game::Confirm(g, SBX_MESSAGES, game::kQuitAgainString, 0, kType6);
}

// ShowPage: r4 what the screen shows.
SBX_FIRST_SCREEN(822328B8, 82242470, ((void)screen, game::ShowKindPage(g, ctx.r4.s32, kind)))
// ShowHelp: r4 the row.
SBX_FIRST_SCREEN(82232AB8, 822425F8, ((void)screen, game::ShowHelp(g, ctx.r4.s32, kind)))
// PowerGraphPage
SBX_FIRST_SCREEN(82232F90, 82242950, game::PowerGraphPage(g, screen, kind))

// Type6Screen0::BackToMenu: the menu page and its buttons.
extern "C" GUEST_FUNC(sub_82232D38) {
  SBX_TYPE67_FALLBACK(sub_82232D38)
  game::ShowPage(game::PagesOf(game::Type6Of(ctx.r3.u32)), game::kMenuPage);
  game::ShowKindPage(g, game::kMenuPage, kType6);
}

// Type6Screen0::QuitPage: the buttons by the save screen's answer (0 page
// 4, 1 page 3).
extern "C" GUEST_FUNC(sub_82233000) {
  SBX_TYPE67_FALLBACK(sub_82233000)
  const uint32_t answer = At<game::SaveScreenData>(*At<guest::u32_be>(game::kSaveScreenData))->unknown_56;
  if (answer == 0) {
    game::ShowKindPage(g, 4, kType6);
  } else if (answer == 1) {
    game::ShowKindPage(g, 3, kType6);
  }
}

// Type6Screen0::Draw: the page's function from the table in .data (r4, the
// messages, passed on).
extern "C" GUEST_FUNC(sub_822332E8) {
  SBX_TYPE67_FALLBACK(sub_822332E8)
  constexpr uint32_t kType6Pages = 0x82626718;
  const int32_t page = game::PagesOf(game::Type6Of(ctx.r3.u32))->page;
  if (page != game::kNoPage) {
    g.CallAddress(*guest::Element<guest::u32_be>(kType6Pages, uint32_t(page)), ctx.r3.u32);
  }
}

// Type7Screen0::Draw: the page from its member table (menu, power graph,
// chosen), built on first use.
extern "C" GUEST_FUNC(sub_82242C98) {
  SBX_TYPE67_FALLBACK(sub_82242C98)
  constexpr uint32_t kType7Pages = 0x8280EE28;
  constexpr uint32_t kType7PagesGuard = 0x8280EE40;
  game::Type7Screen0* screen = At<game::Type7Screen0>(ctx.r3.u32);
  guest::StackFrame frame(g.ctx, 112);
  const uint32_t table = game::MemberTable(kType7Pages, kType7PagesGuard, {0x82242748, 0x82242950, 0x82242150});
  const int32_t page = game::PagesOf(&screen->screen)->page;
  if (page != game::kNoPage) {
    game::CallMember(g, table, page, screen);
  }
}
// OpeningStep
SBX_FIRST_SCREEN(82233030, 822429C0, ctx.r3.u64 = game::OpeningStep(g, screen, kind) ? 1 : 0)
// CursorStep and BackStep: done at once.
SBX_FIRST_SCREEN(82233160, 82242B10, (game::CursorStep(g, screen, kind), ctx.r3.u64 = 1))
SBX_FIRST_SCREEN(82233248, 82242BF8, (game::BackStep(g, screen, kind), ctx.r3.u64 = 1))
// MenuPage
SBX_FIRST_SCREEN(82232D68, 82242748, game::MenuPage(g, screen, SBX_MESSAGES, kind))

// OnDialogClosed
extern "C" GUEST_FUNC(sub_82232B78) {
  SBX_TYPE67_FALLBACK(sub_82232B78)
  game::Type6DialogClosed(g, At<game::Type6Screen0>(ctx.r3.u32), SBX_MESSAGES);
}

extern "C" GUEST_FUNC(sub_822426B0) {
  SBX_TYPE67_FALLBACK(sub_822426B0)
  game::Type7DialogClosed(g, game::Type7Of(ctx.r3.u32));
}

// Type6Screen0::Update
extern "C" GUEST_FUNC(sub_82233318) {
  SBX_TYPE67_FALLBACK(sub_82233318)
  game::Type6Update(g, game::Type6Of(ctx.r3.u32));
}

// Type7Screen0::Update
extern "C" GUEST_FUNC(sub_82242D50) {
  SBX_TYPE67_FALLBACK(sub_82242D50)
  game::Type7Update(g, At<game::Type7Screen0>(ctx.r3.u32));
}

// Type6Screen0::Init and Type7Screen0::Init: the transitions, state 0.
void game::InitType6Screen0(Guest& g, Type6Screen0* screen0) {
  const uint32_t self = guest::AddressOf(screen0);
  game::FirstScreen* screen = game::Type6Of(self);
  game::AddTransitionsOnFrame(g, &screen->machine, self, game::kType6Transitions, game::kType6Slots,
                              std::size(game::kType6Transitions), 1568);
  screen->machine.state = 0;
}

void game::InitType7Screen0(Guest& g, Type7Screen0* screen0) {
  const uint32_t self = guest::AddressOf(screen0);
  game::FirstScreen* screen = game::Type7Of(self);
  game::AddMemberTransitions(g, &screen->machine, self, game::kType7Transitions, game::kType7Slots,
                             std::size(game::kType7Transitions), 1456);
  screen->machine.state = 0;
}

extern "C" GUEST_FUNC(sub_82233548) {
  SBX_TYPE67_FALLBACK(sub_82233548)
  game::InitType6Screen0(g, At<game::Type6Screen0>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82243008) {
  SBX_TYPE67_FALLBACK(sub_82243008)
  game::InitType7Screen0(g, At<game::Type7Screen0>(ctx.r3.u32));
}

// Empty functions (a lone return; nothing in the image refers to them).
extern "C" GUEST_FUNC(sub_8223302C) {
  SBX_TYPE67_FALLBACK(sub_8223302C)
  (void)g;
}
