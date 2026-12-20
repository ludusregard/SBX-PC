// The type 2 mode's garage screen, where the player's cars are looked at,
// used, sold and plated: its state machine's handlers, pages and transitions.
// Its blocks are found through
// globals on every call: the pages ([kGaragePages], a ScreenPages), its two
// menus and its data (car_screens.h's GarageScreenData).

#include <cmath>
#include <cstring>

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/car_registry.h"
#include "game/c_runtime.h"
#include "game/car_screens.h"
#include "game/car_spec.h"
#include "game/career.h"
#include "game/front_end_movies.h"
#include "game/front_end_screens.h"
#include "game/game_modes.h"
#include "game/garage_stage.h"
#include "game/input.h"
#include "game/menu.h"
#include "game/mode_tick.h"
#include "game/physics.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/save_data.h"
#include "game/stand_models.h"
#include "game/tuning_screen.h"
#include "game/type67_modes.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "game/vehicle.h"
#include "game/xact.h"
#include "hooks/car_sidecar.h"
#include "renderer/buffers.h"
#include "subtick/per_frame_logic.h"
#include "game/units.h"

namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Guest;
using base::TruncateToInt32;


// [each] the screen's blocks.
constexpr uint32_t kGaragePages = 0x826C7EC8;  // ScreenPages
constexpr uint32_t kGarageMenu = 0x826C7ECC;   // MenuList: the cars, the actions or the options
constexpr uint32_t kGarageMenu2 = 0x826C7ED0;  // MenuList: the cars beside the actions
constexpr uint32_t kSpecSheetData = 0x826C7F14;  // [it] a SpecSheetData

// The garage's UI movie and its asset; the dialog's movie.
constexpr uint32_t kGarageMovie = 5;
constexpr uint32_t kGarageMovieAsset = 22578;
constexpr uint32_t kDialogMovie = 16;
constexpr uint32_t kSaleDialogMovie = 18;

// The machine's states the handlers move to (InitStates' table).
constexpr uint32_t kStateOpen = 1;
constexpr uint32_t kStateStart = 4;
constexpr uint32_t kStateClosed = 7;
constexpr uint32_t kStateWait = 9;

// The messages the handlers post to the mode.
constexpr uint32_t kCloseMessage = 4;
constexpr uint32_t kLeaveMessage = 22;
constexpr uint32_t kPlateCloseMessage = 32;
constexpr uint32_t kQuestionMessage = 34;

// GarageStage's commands (sub_8217DFF0) the stand buttons send.
enum StandCommand : uint32_t {
  kTurnOn = 0,
  kTurnOff = 1,
  kDoorsOn = 2,
  kDoorsOff = 3,
  kDoors2On = 4,
  kDoors2Off = 5,
  kTurnLeft = 9,
  kTurnRight = 10,
  kStandReset = 15,
  kStandView = 58,
};

// The busy sign's named animations: shown, looping, hidden.
constexpr int32_t kBusyShow = 122;
constexpr int32_t kBusyLoop = 120;
constexpr int32_t kBusyHide = 123;

// A day shown at most.
constexpr int32_t kMostDays = 999;
// The most money the save holds.
constexpr int32_t kMostMoney = 9999999;

// The save garage copied onto a frame: up to its slot count.
constexpr uint32_t kGarageCopyBytes = 98412;

// The plate editor's four limits on the spec (displacement and three of
// words_72), as the dealer's.
constexpr uint32_t kMostDisplacement = 2000;
constexpr uint32_t kMostWord1 = 4700;
constexpr uint32_t kMostWord2 = 2000;
constexpr uint32_t kMostWord3 = 1700;

// The spec sheet's engine icon by the spec's engine type.
constexpr uint32_t kSpecSheetEngines[8] = {6, 2, 3, 4, 6, 0, 1, 5};
// The car's weight: its mass and both axles' wheels, two to an axle (.rdata).
constexpr uint32_t kWheelsPerAxle = 0x820021A8;
// Newton meters to kgf meters for the torque (.rdata, 1 / 9.80665).
constexpr uint32_t kNewtonMetersToKgf = 0x82009E00;
constexpr uint32_t kFadeInPasses = 0x82001BE4;   // Read-only.
constexpr uint32_t kFadeOutPasses = 0x82001BE8;  // Read-only.

ScreenPages* Pages() { return At<ScreenPages>(*At<u32_be>(kGaragePages)); }
GarageScreenData* Data() { return At<GarageScreenData>(*At<u32_be>(kGarageScreenData)); }
uint32_t StandStage() { return At<u32_be>(*At<u32_be>(kStandScreens))[0]; }
// The stand's holder (the commands' argument) and its stage.
GarageStageHolder* StandHolder() { return At<GarageStageHolder>(StandStage()); }
void StandCommand(Guest& g, uint32_t command) { GarageStageCommand(g, At<GarageStageHolder>(StandStage()), command); }

UiMovie* Movie() { return FindMovie(kGarageMovie); }

// UiMovie::Run (sub_8211E378): 0 once the animation playing has ended.
uint32_t RunGarageMovie(Guest& g, UiMovie* movie) { return UiMovieRun(g, movie, 0u); }

void Play(Guest& g, UiMovie* movie, int32_t named) { UiMoviePlayNamed(g, movie, named, 0, 0, 0, 0); }
// Plays a named animation and moves it to the looping list (LoopNamed,
// sub_8211DFA0).
void PlayLooped(Guest& g, UiMovie* movie, int32_t named) {
  Play(g, movie, named);
  UiMovieMoveNamedAnimation(movie, named, true);
}

// MenuList::Selection (sub_8242B828) of the menu at a global.
int32_t Selection(Guest& g, uint32_t menu) { return int32_t(game::MenuListSelection(guest::At<game::MenuList>(*At<u32_be>(menu)))); }

// The player's garage (the save ReadSave keeps).
SaveGarage& Garage() { return At<SaveData>(Data()->save)->garage; }

// Whether the car shown is the current one.
bool ShownCarIsCurrent() {
  const GarageScreenData* data = Data();
  return uint32_t(data->first_row + data->row) == Garage().selected;
}

// Flips a toggle: set, the `on` command; cleared, the `off` one.
void Toggle(Guest& g, u32_be& toggle, uint32_t on, uint32_t off) {
  if (toggle != 0) {
    toggle = 0;
    StandCommand(g, off);
  } else {
    toggle = 1;
    StandCommand(g, on);
  }
}

// A car rebuilt from a saved car's bytes (Car::Init, memcpy, Car::Refresh);
// its spec record (Vehicle::GetRecord1888, sub_820C4360).
const SpecBlock2* RebuildCar(Guest& g, Car* car, const SavedCar* saved) {
  race_setup::InitCar(g, car);
  renderer::Memcpy(g, AddressOf(car), AddressOf(saved), SavedCar::kCarBytes);  // memcpy
  RefreshCar(g, *car);
  return game::CarSpecSheet(car);
}

const Car* CarOf(const SavedCar* saved) { return At<Car>(AddressOf(saved->car)); }

}  // namespace

// VirtualAlloc and VirtualFree (sub_82292DD8, sub_82292D70) go through
// AllocPages and FreePages; UiMovie::FinishAll
// (sub_8211E1B8) and UiMovies::Delete (sub_8211E418) through ui_movie_text's
// C++.

// GarageScreen::OpenMovie (sub_8218F220): UiMovies::Open (sub_8211E9C8) of
// movie 5; its answer.
uint32_t GarageScreenOpenMovie(Guest& g) {
  return UiMoviesOpen(g, kGarageMovie, kGarageMovieAsset);
}

// GarageScreen::ToggleTurn, ToggleDoors and ToggleDoors2 (sub_8218F4E0,
// sub_8218F530, sub_8218F580): the stand's toggles.
void GarageScreenToggleTurn(Guest& g) { Toggle(g, Data()->turn_toggle, kTurnOn, kTurnOff); }
void GarageScreenToggleDoors(Guest& g) { Toggle(g, Data()->doors_toggle, kDoorsOn, kDoorsOff); }
void GarageScreenToggleDoors2(Guest& g) { Toggle(g, Data()->doors2_toggle, kDoors2On, kDoors2Off); }

// GarageScreen::TurnLeft, TurnRight (sub_8218F5D0, sub_8218F628): the turn
// toggle cleared and stopped, then the turn.
void GarageScreenTurn(Guest& g, uint32_t command) {
  Data()->turn_toggle = 0;
  StandCommand(g, kTurnOff);
  StandCommand(g, command);
}

// GarageScreen::CameraA, CameraB (sub_8218F680, sub_8218F6D8): the turn
// stopped, then the stand's camera (sub_8217E7E0) 0 or 1.
void GarageScreenCamera(Guest& g, uint32_t camera) {
  Data()->turn_toggle = 0;
  StandCommand(g, kTurnOff);
  GarageStageCameraCommand(g, At<GarageStageHolder>(StandStage()), camera);
}

// GarageScreen::Destroy (sub_8218F1B8): the pages, the first menu and the
// data freed (the second menu is left).
void GarageScreenDestroy(Guest& g) {
  FreePages(g, *At<u32_be>(kGaragePages));
  FreePages(g, *At<u32_be>(kGarageMenu));
  FreePages(g, *At<u32_be>(kGarageScreenData));
  *At<u32_be>(kGaragePages) = 0;
  *At<u32_be>(kGarageMenu) = 0;
  *At<u32_be>(kGarageScreenData) = 0;
}

// GarageScreen::ResetStand (sub_8218F730): the turn stopped, the stand reset,
// and the doors closed where they were open.
void GarageScreenResetStand(Guest& g) {
  StandCommand(g, kTurnOff);
  Data()->turn_toggle = 0;
  StandCommand(g, kStandReset);
  if (Data()->doors_toggle == 1) {
    Data()->doors_toggle = 0;
    StandCommand(g, kDoorsOff);
  }
  if (Data()->doors2_toggle == 1) {
    Data()->doors2_toggle = 0;
    StandCommand(g, kDoors2Off);
  }
}

// GarageScreen::ReadSave (sub_8218F7C0): player 0's name, money, day (at
// most 999) and weekday copied, and the save kept (answered, the original's
// r3).
uint32_t GarageScreenReadSave() {
  const SaveData* save = SaveDataOf(0);
  const u32_be* name = reinterpret_cast<const u32_be*>(&save->unknown_8);
  for (int i = 0; i < 5; i++) {
    Data()->player_name[i] = name[i];
  }
  const int32_t day = save->day;
  Data()->money = int32_t(save->unknown_6116);
  Data()->weekday = day - (day / 7) * 7;
  Data()->day = day > kMostDays ? kMostDays : day;
  const uint32_t kept = AddressOf(SaveDataOf(0));
  Data()->save = kept;
  return kept;
}

// GarageScreen::WaitForLoad (sub_8218F980): once movie 5 has loaded, state 9
// (opened at start) or 4.
void GarageScreenWaitForLoad(FrontEndScreen* screen) {
  if (screen->movie_loaded == 0 && UiMoviesIsLoaded(kGarageMovie)) {
    screen->movie_loaded = 1;
  }
  if (screen->movie_loaded != 0) {
    screen->machine.state = screen->open_at_start != 0 ? kStateWait : kStateStart;
  }
}

// GarageScreen::Unload (sub_821903F8): the movie's animations finished, and
// the movie deleted when asked.
void GarageScreenUnload(Guest& g, FrontEndScreen* screen) {
  UiMovieFinishAll(g, Movie());
  if (screen->deletes_movie != 0) {
    UiMoviesDelete(g, kGarageMovie);
    screen->movie_loaded = 0;
  }
}

// GarageScreen::Close (sub_82190460): state 7, the movie finished and
// deleted, message 4 to the mode.
void GarageScreenClose(Guest& g, FrontEndScreen* screen, MessageDispatcher* mode) {
  screen->machine.state = kStateClosed;
  UiMovieFinishAll(g, Movie());
  UiMoviesDelete(g, kGarageMovie);
  QueueMessage(mode, kCloseMessage);
}

// GarageScreen::OnPlateCancelled (sub_82190508): the plate editor closed.
void GarageScreenOnPlateCancelled(MessageDispatcher* mode) {
  Data()->plate_asked = 0;
  QueueMessage(mode, kPlateCloseMessage);
}

// GarageScreen::OnNo (sub_821907B8): the answer kept; the plate editor closed
// unless the question was another's.
void GarageScreenOnNo(MessageDispatcher* mode) {
  Data()->answered_yes = 0;
  if (Data()->question != 0) {
    return;
  }
  QueueMessage(mode, kPlateCloseMessage);
}

// GarageScreen::OnYes (sub_82190568): the answer kept, then by the question:
// the plate's (0): the plate editor closed and its plate (with the
// confirmation's word) given to the car shown; the use's (1): the car shown
// made the current one, the save's name step (sub_82115B30, as the
// dealer's) and the name shown again; the sale's (2): the car sold
// (sub_82116EF0), its price added to the money (at most 9,999,999) and to
// the stats (Stats::AddPoints, sub_82110A88), the money shown, and the
// list's selection moved up when the last car went.
void GarageScreenOnYes(Guest& g, MessageDispatcher* mode) {
  Data()->answered_yes = 1;
  GarageScreenData* data = Data();
  const uint32_t question = data->question;
  if (question == 0) {
    QueueMessage(mode, kPlateCloseMessage);
    data = Data();
    SavedCar& car = Garage().CarAt(uint32_t(data->first_row + data->row));
    const PlateEditorData* plate = At<PlateEditorData>(*At<u32_be>(kPlateEditorData));
    std::memcpy(&At<Car>(AddressOf(car.car))->options,
                reinterpret_cast<const uint8_t*>(plate) + offsetof(PlateEditorData, plate), sizeof(CarOptions));
  } else if (question == 1) {
    At<SaveData>(data->save)->garage.selected = uint32_t(data->first_row + data->row);
    CareerPickNext(g, SaveDataOf(0), true);
    const u32_be* name = reinterpret_cast<const u32_be*>(&SaveDataOf(0)->unknown_8);
    for (int i = 0; i < 5; i++) {
      Data()->player_name[i] = name[i];
    }
    UiMovieSetChildNameText(g, Movie(), 15, 6, AddressOf(Data()->player_name));
  } else if (question == 2) {
    UiMovie* movie = Movie();
    SaveData* save = At<SaveData>(data->save);
    const int32_t count = save->garage.list.count;
    GarageSell(save, uint32_t(data->first_row + data->row));
    save = At<SaveData>(Data()->save);
    const uint32_t price = uint32_t(Data()->sale_price);
    const int32_t money = int32_t(uint32_t(save->unknown_6116) + price);
    save->unknown_6116 = uint32_t(money > kMostMoney ? kMostMoney : money);
    StatsAddPoints(&save->stats, price);
    data = Data();
    data->money = int32_t(At<SaveData>(data->save)->unknown_6116);
    UiMovieSetNumberText(g, movie, 15, 9, uint32_t(Data()->money));
    data = Data();
    if (count - 1 == data->first_row + data->row) {
      data->row = data->row - 1;
    }
  }
}

// GarageScreen::LeavePage (sub_82190828): the stand's garage no longer
// drawn, message 22 to the mode.
void GarageScreenLeavePage(MessageDispatcher* mode) {
  StandHolder()->stage->reflection = 1;
  QueueMessage(mode, kLeaveMessage);
}

// GarageScreen::SetPrompts (sub_82191570): scene 16's three button prompts,
// each an icon and a label text (-1 in either hides the prompt). Answers
// the last label node's address (the original's r3).
uint32_t GarageScreenSetPrompts(const int32_t (&icons)[3], const int32_t (&labels)[3]) {
  UiMovie* movie = Movie();
  uint32_t last = 0;
  for (int32_t i = 0; i < 3; i++) {
    MovieGroup* prompt = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, 16, i));
    MovieTextNode* icon = reinterpret_cast<MovieTextNode*>(UiMovieFindNode(movie, 16, prompt->first_child));
    MovieTextNode* label = reinterpret_cast<MovieTextNode*>(UiMovieFindNode(movie, 16, prompt->first_child + 1));
    last = AddressOf(label);
    if (icons[i] != -1 && labels[i] != -1) {
      prompt->node.visible = 1;
      icon->text_id = uint32_t(icons[i]);
      label->text_id = uint32_t(labels[i]);
    } else {
      prompt->node.visible = 0;
    }
  }
  return last;
}

// GarageScreen::OnSpecSheetClosed (sub_82191A08): back to the actions (page
// 1) at once, with their prompts.
uint32_t GarageScreenOnSpecSheetClosed() {
  ShowPage(Pages(), 1);
  return GarageScreenSetPrompts({0, 1, -1}, {0, 1, -1});
}

// GarageScreen::OnPlateEditorLeft (sub_82191AE8): unless the plate question
// is open, transition 17 back to the actions (page 1), with their prompts
// (SetPrompts' answer in `answer`).
bool GarageScreenOnPlateEditorLeft(uint32_t* answer) {
  if (Data()->plate_asked != 0) {
    return false;
  }
  StartTransition(Pages(), 17, kNoPage, 1);
  *answer = GarageScreenSetPrompts({0, 1, -1}, {0, 1, -1});
  return true;
}

// GarageScreen::OnDialogDone (sub_82191B50): the dialog closed. After a yes,
// transition 8 back to the list (page 0). Otherwise the actions' prompts
// (their answer in `answer`), then for the plate's question transition 17
// back to the actions (page 1), for questions 1 and 2 the actions at once.
bool GarageScreenOnDialogDone(uint32_t* answer) {
  ScreenPages* pages = Pages();
  if (Data()->answered_yes != 0) {
    StartTransition(pages, 8, kNoPage, 0);
    return false;
  }
  *answer = GarageScreenSetPrompts({0, 1, -1}, {0, 1, -1});
  const uint32_t question = Data()->question;
  if (question < 1) {
    StartTransition(Pages(), 17, kNoPage, 1);
  } else if (question < 3) {
    ShowPage(Pages(), 1);
  }
  return true;
}

// GarageScreen::SetHelpLine (sub_82191660): scene 17's help line text, its
// scroll restarted.
void GarageScreenSetHelpLine(Guest& g, uint32_t string) {
  UiMovie* movie = Movie();
  UiMovieSetText(g, movie, 17, 0, string);
  UiMovieScrollText(g, movie, 17, 0, 1);       // UiMovie::SetTextScroll
  UiMovieRestartTextScroll(g, movie, 17, 0);
}

// GarageScreen::SetUpView (sub_82192698): the stand's view command, the
// garage drawn again and the view's help line (string 554).
void GarageScreenSetUpView(Guest& g) {
  StandCommand(g, kStandView);
  StandHolder()->stage->reflection = 0;
  GarageScreenSetHelpLine(g, 554);
}

// GarageScreen::SetHeader (sub_82190890): the movie's pose reset, then scene
// 15's status: the player's name, money, day and weekday; the data's flags
// reset.
void GarageScreenSetHeader(Guest& g) {
  hooks::car_sidecar::RemindParked();  // addon cars and parts the save couldn't put back
  UiMovie* movie = Movie();
  ResetPose(g, movie);
  UiMovieSetChildNameText(g, movie, 15, 6, AddressOf(Data()->player_name));
  UiMovieSetNumberText(g, movie, 15, 9, uint32_t(Data()->money));
  UiMovieSetText(g, movie, 15, 13, 8, uint32_t(Data()->day));
  MovieTextNode* weekday = reinterpret_cast<MovieTextNode*>(UiMovieFindNode(movie, 15, 11));
  weekday->text_id = uint32_t(Data()->weekday);
  Data()->stand_shown = 0;
  Data()->stand_loaded = 0;
  Data()->status_set = 1;
}

// GarageScreen::Start (sub_82191990): the save read, the header set,
// transitions 0 and 1 to page 0, and the screen faded in.
void GarageScreenStart(Guest& g) {
  GarageScreenReadSave();
  GarageScreenSetHeader(g);
  StartTransition(Pages(), 0, 1, 0);
  ScreenFadesFadeIn(int32_t(*At<u32_be>(kFadeInPasses)), 0, 0, 0, 0);
}

// GarageScreen::ShowBusy (sub_82191828): the busy sign shown, then its loop.
void GarageScreenShowBusy(Guest& g) {
  UiMovie* movie = Movie();
  Play(g, movie, kBusyShow);
  PlayLooped(g, movie, kBusyLoop);
}

// GarageScreen::HideBusy (sub_821918B0) and HideBusyNow (sub_82191918): the
// loop stopped, the sign hidden (and the hiding finished at once).
void GarageScreenHideBusy(Guest& g, bool now) {
  UiMovie* movie = Movie();
  UiMovieFinishNamed(g, movie, kBusyLoop);
  Play(g, movie, kBusyHide);
  if (now) {
    UiMovieFinishNamed(g, movie, kBusyHide);
  }
}

// GarageScreen::SetActionMarker (sub_821912C0): scene 7's marker's y; and
// SetOptionMarker (sub_82191330): scene 2's child 1's first child's y.
void GarageScreenSetActionMarker(int32_t y) { UiMovieFindNode(Movie(), 7, 0)->y = float(y); }
void GarageScreenSetOptionMarker(int32_t y) {
  MovieNode* options = UiMovieFindNode(Movie(), 2, 1);
  Child(reinterpret_cast<MovieGroup*>(options), 0)->y = float(y);
}

// GarageScreen::ShowCarNames (sub_821914E0): the live scene's maker (string
// 1935 + it) and the car's two names (1647 + id, 1719 + id).
void GarageScreenShowCarNames(Guest& g, uint64_t car_id, uint64_t maker) {
  UiMovie* movie = Movie();
  UiMovieSetText(g, movie, -1, 19, maker + 1935);
  UiMovieSetText(g, movie, -1, 20, CarString(CarText::kMaker, int32_t(uint32_t(car_id))));
  UiMovieSetText(g, movie, -1, 21, CarString(CarText::kName, int32_t(uint32_t(car_id))));
}

// GarageScreen::SetScrollArrows (sub_82190E98): scene 6's arrows (children 3
// and 4): up unless on the first row, down unless the last four are shown.
void GarageScreenSetScrollArrows(int32_t first, int32_t count) {
  UiMovie* movie = Movie();
  MovieNode* up = UiMovieFindNode(movie, 6, 3);
  MovieNode* down = UiMovieFindNode(movie, 6, 4);
  if (first == 0) {
    up->visible = 0;
    down->visible = 1;
    return;
  }
  up->visible = 1;
  down->visible = first + 4 == count ? 0 : 1;
}

// GarageScreen::SetPlateQuestion (sub_82190F30): the dialog movie's cursor
// on yes, its question (string 96) and its yes and no buttons (strings 2
// and 3, scene 1's children 3 and 4).
void GarageScreenSetPlateQuestion(Guest& g) {
  UiMovie* movie = FindMovie(kDialogMovie);
  movie->cursor = 0;
  MovieNode* question = UiMovieFindNode(movie, -1, 0);
  MovieNode* yes = UiMovieFindNode(movie, 1, 3);
  MovieNode* no = UiMovieFindNode(movie, 1, 4);
  UiMovieSetNodeText(g, movie, question, 96);
  UiMovieSetNodeText(g, movie, yes, 2);
  UiMovieSetNodeText(g, movie, no, 3);
}

// GarageScreen::OnPlateDone (sub_82191A50): the plate editor's plate made:
// the question whether to keep it (message 34).
void GarageScreenOnPlateDone(Guest& g, MessageDispatcher* mode) {
  Data()->plate_asked = 1;
  GarageScreenSetPlateQuestion(g);
  QueueMessage(mode, kQuestionMessage);
  Data()->question = 0;
}

// GarageScreen::CopyGarageCar (sub_82190380): the car at `place` in a save
// garage's list (or a frame's copy of one), 1,964 bytes, into `out`.
void GarageScreenCopyGarageCar(Guest& g, SavedCar* out, const SaveGarage* garage, uint32_t place) {
  renderer::Memcpy(g, AddressOf(out), AddressOf(&garage->CarAt(place)), uint32_t(sizeof(SavedCar)));  // memcpy
}

namespace {

// The save's garage copied onto the frame (`copy`), and the car shown
// copied out of it.
void CopyShownCar(Guest& g, SavedCar* out, SaveGarage* copy) {
  renderer::Memcpy(g, AddressOf(copy), AddressOf(&Garage()), kGarageCopyBytes);  // memcpy
  const GarageScreenData* data = Data();
  GarageScreenCopyGarageCar(g, out, copy, uint32_t(data->first_row + data->row));
}

}  // namespace

// GarageScreen::ReloadStandCar (sub_821916E0): the stand's model reloaded
// for the car shown (CarModels::BlockOf, sub_82158AD0; GarageStage::
// ReloadModel, sub_8217D768); its answer kept. The garage copy (+2048) and
// the car (+80) on the original's 100,496-byte frame.
void GarageScreenReloadStandCar(Guest& g) {
  guest::StackFrame frame(g.ctx, 100496);
  SavedCar* car = At<SavedCar>(frame.Local(80));
  CopyShownCar(g, car, At<SaveGarage>(frame.Local(2048)));
  const uint32_t block = CarModelBlock(uint32_t(CarOf(car)->car_id));
  Data()->stand_loaded = GarageStageReloadModel(g, At<GarageStageHolder>(StandStage()), block);
}

// GarageScreen::PutCarOnStand (sub_82191778): the car shown made into a car
// (Car::Init, its saved bytes, no collisions, Car::Refresh) and set on the
// stand (GarageStage::SetCar, sub_8217DC40). The garage copy (+5952), the
// saved car (+3984) and the car (+80) on the original's 104,384-byte frame.
void GarageScreenPutCarOnStand(Guest& g) {
  guest::StackFrame frame(g.ctx, 104384);
  SavedCar* saved = At<SavedCar>(frame.Local(3984));
  CopyShownCar(g, saved, At<SaveGarage>(frame.Local(5952)));
  Car* car = At<Car>(frame.Local(80));
  race_setup::InitCar(g, car);
  renderer::Memcpy(g, AddressOf(car), AddressOf(saved), SavedCar::kCarBytes);  // memcpy
  car->unknown_3888 = car->unknown_3888 | 1;
  RefreshCar(g, *car);
  GarageStageSetCar(g, At<GarageStageHolder>(StandStage()), AddressOf(car), uint32_t(-1));
}

// GarageScreen::SetUpPlateEditor (sub_8218F420): the plate editor's data for
// a garage car: no random plate, whether the spec is within the limits (the
// car rebuilt on the original's 4,000-byte frame, +80) and the car's plate
// to start from.
void GarageScreenSetUpPlateEditor(Guest& g, const SavedCar* saved) {
  guest::StackFrame frame(g.ctx, 4000);
  const SpecBlock2* spec = RebuildCar(g, At<Car>(frame.Local(80)), saved);
  PlateEditorData* plate = At<PlateEditorData>(*At<u32_be>(kPlateEditorData));
  plate->random_plate = 0;
  const bool fits = uint32_t(spec->displacement) <= kMostDisplacement &&
                    uint32_t(spec->words_72[1]) <= kMostWord1 &&
                    uint32_t(spec->words_72[2]) <= kMostWord2 &&
                    uint32_t(spec->words_72[3]) <= kMostWord3;
  plate->fits_limits = fits ? 1 : 0;
  std::memcpy(plate->start_plate, &CarOf(saved)->options, sizeof(plate->start_plate));
}

// GarageScreen::SetUpSpecSheet (sub_8218F230): the spec sheet's data for a
// garage car (opened by 2): the car rebuilt on the original's 5,104-byte
// frame (+1152), the sheet's CarData set up from it (Vehicle::SetupFromCar)
// and the power curve made there (+80, its peak not moved); the figures
// from the saved car, the car data, the spec and the curve.
void GarageScreenSetUpSpecSheet(Guest& g, const SavedCar* saved) {
  guest::StackFrame frame(g.ctx, 5104);
  SpecSheetData* sheet = At<SpecSheetData>(*At<u32_be>(kSpecSheetData));
  Car* car = At<Car>(frame.Local(1152));
  const SpecBlock2* spec = RebuildCar(g, car, saved);
  CarData* data = At<CarData>(AddressOf(sheet->car_data));
  SetUpCarData(g, data, car);
  PowerCurve* curve = At<PowerCurve>(frame.Local(80));
  PowerCurveForEngine(g, curve, data->drivetrain);  // PowerCurve::FromEngine
  ShiftPowerCurvePeak(g, curve, 0);                 // PowerCurve::ShiftPeak
  const Car* saved_car = CarOf(saved);
  sheet->opened_by = 2;
  std::memcpy(sheet->parts, &saved_car->options, sizeof(sheet->parts));
  sheet->figures[0] = TruncateToInt32(double(float(saved->distance)));
  const float wheels = float(data->axles[1].wheel_mass) + float(data->axles[0].wheel_mass);
  const float per_axle = *At<guest::f32_be>(kWheelsPerAxle);
  sheet->figures[1] = TruncateToInt32(float(std::fma(double(wheels), double(per_axle), double(float(data->mass)))));
  sheet->figures[2] = int32_t(uint32_t(spec->words_72[1]));
  sheet->figures[3] = int32_t(uint32_t(spec->words_72[3]));
  sheet->figures[4] = int32_t(uint32_t(spec->words_72[2]));
  sheet->car = saved_car->car_id;
  sheet->maker = spec->unknown_129;
  sheet->layout = spec->unknown_130;
  if (spec->engine_type < 8) {
    sheet->engine_icon = kSpecSheetEngines[spec->engine_type];
  }
  sheet->turbo = spec->turbo != 0 ? 1 : 0;
  sheet->displacement = spec->displacement;
  sheet->most_power = TruncateToInt32(float(curve->most_power));
  sheet->most_power_rpm = TruncateToInt32(float(curve->most_power_rpm));
  sheet->peak_torque = float(curve->peak_torque) * float(*At<guest::f32_be>(kNewtonMetersToKgf));
  sheet->peak_rpm = TruncateToInt32(float(curve->peak_rpm));
}

// GarageScreen::SetUseQuestion (sub_82190FE0): the dialog movie's cursor on
// yes, its question (string 97 with string 24 and the car's names; the maker
// from the car rebuilt on the original's 4,064-byte frame, +96) and its yes
// and no buttons.
void GarageScreenSetUseQuestion(Guest& g, const SavedCar* saved) {
  guest::StackFrame frame(g.ctx, 4064);
  UiMovie* movie = FindMovie(kDialogMovie);
  const uint64_t car_id = CarOf(saved)->car_id;
  const SpecBlock2* spec = RebuildCar(g, At<Car>(frame.Local(96)), saved);
  movie->cursor = 0;
  const uint64_t maker = uint64_t(spec->unknown_129) + 1935;
  MovieNode* question = UiMovieFindNode(movie, -1, 0);
  MovieNode* yes = UiMovieFindNode(movie, 1, 3);
  MovieNode* no = UiMovieFindNode(movie, 1, 4);
  UiMovieSetNodeText(g, movie, question, 97, 24, maker, CarString(CarText::kMaker, int32_t(uint32_t(car_id))), CarString(CarText::kName, int32_t(uint32_t(car_id))));
  UiMovieSetNodeText(g, movie, yes, 2);
  UiMovieSetNodeText(g, movie, no, 3);
}

// ---- The sale

namespace {

// PartValueShares (.rdata): a part's value as a share of the car's base
// price, by row.
constexpr uint32_t kPartValueShares = 0x8200A154;
float PartValueShare(uint32_t row) { return *guest::Element<f32_be>(kPartValueShares, row); }

// CarValue's part bits, in the code: a range of bits, each its own row of
// PartValueShares from `first_row` on, or one row for the whole range. Bits
// 96 to 99 (the first tire type's grades, rows 74 to 77) add nothing: the
// original's test for them (bit >= 96 and bit < 20) never holds.
struct PartShareRange {
  uint32_t first, last;
  uint32_t first_row;
  bool shared;
};
constexpr PartShareRange kPartShareRanges[] = {
    {1, 9, 0, false},      {11, 19, 0, false},    {21, 26, 9, false},    {28, 33, 9, false},
    {35, 40, 15, false},   {42, 47, 21, false},   {49, 54, 27, false},   {56, 61, 33, false},
    {63, 68, 39, false},   {70, 75, 45, false},   {77, 79, 51, false},   {81, 83, 54, false},
    {85, 87, 57, false},   {89, 94, 60, false},   {100, 107, 78, false}, {109, 118, 66, true},
    {120, 129, 66, true},  {131, 140, 66, true},  {142, 151, 66, true},  {153, 157, 66, true},
    {159, 163, 68, true},  {165, 169, 68, true},  {171, 173, 66, true},  {175, 177, 66, true},
    {179, 181, 66, true},  {183, 185, 66, true},  {187, 188, 73, true},
};
constexpr uint32_t kPartBits = 454;
constexpr uint32_t kZero = 0x82000A24;  // .rdata 0.0

// SalePrice's figures: the share of the base price a sale gives back
// (PartValueShares row 73, a half; also bits 187 and 188's share), a fifth of the parts' value
// (GarageConstants), and the factor by distance: the first of eight
// SaleDistances (km) the car hasn't passed picks the SaleFactors row beside
// it, else the ninth.
constexpr uint32_t kBasePriceShareRow = 73;
constexpr uint32_t kPartsShare = 0x820021C8;
constexpr uint32_t kSaleDistances = 0x8200A2AC;
constexpr uint32_t kSaleFactors = 0x8200A2CC;
constexpr uint32_t kSaleFactorCount = 9;
constexpr int32_t kLeastSalePrice = 50;

float ReadFloat(uint32_t address) { return *At<f32_be>(address); }

}  // namespace

// GarageScreen::CarValue (sub_8218FF88): the parts' value: for each part bit
// set, the base price times the part's PartValueShares share, summed (fused,
// as the original).
float GarageScreenCarValue(Guest& g, const SavedCar* saved) {
  g.ctx.fpscr.disableFlushMode();
  const double price = double(float(double(int64_t(int32_t(saved->value)))));
  double value = double(ReadFloat(kZero));
  for (uint32_t bit = 1; bit < kPartBits; bit++) {
    if ((uint32_t(saved->owned_parts[bit >> 5]) & (1u << (bit & 31))) == 0) {
      continue;
    }
    for (const PartShareRange& range : kPartShareRanges) {
      if (bit >= range.first && bit <= range.last) {
        const uint32_t row = range.shared ? range.first_row : range.first_row + (bit - range.first);
        value = double(float(std::fma(price, double(PartValueShare(row)), value)));
        break;
      }
    }
  }
  return float(value);
}

// GarageScreen::SalePrice (sub_821902A0): (half the base price plus a fifth
// of the parts' value) times the factor by distance, truncated; at least 50.
int32_t GarageScreenSalePrice(Guest& g, const SavedCar* saved) {
  double factor = double(ReadFloat(kZero));
  const double price = double(float(double(int64_t(int32_t(saved->value)))));
  const double base_share = double(float(price * double(PartValueShare(kBasePriceShareRow))));
  const double parts = double(GarageScreenCarValue(g, saved));
  const double distance = double(float(saved->distance));
  const double parts_share = double(float(parts * double(ReadFloat(kPartsShare))));
  // As the branch reads: a distance not below the car's (a NaN picks the
  // first factor).
  for (uint32_t i = 0; i < kSaleFactorCount; i++) {
    if (i == kSaleFactorCount - 1 || !(double(*guest::Element<f32_be>(kSaleDistances, i)) < distance)) {
      factor = double(*guest::Element<f32_be>(kSaleFactors, i));
      break;
    }
  }
  const double sum = double(float(parts_share + base_share));
  const int32_t sale = TruncateToInt32(double(float(sum * factor)));
  return sale < kLeastSalePrice ? kLeastSalePrice : sale;
}

// GarageScreen::SetSaleQuestion (sub_821910E0): the sale price kept, and the
// sale dialog (movie 18; its cursor on no): string 25, the car's maker
// (rebuilt on the original's 4,112-byte frame, +96) and names, the price,
// strings 528 and 436, and the yes and no buttons.
void GarageScreenSetSaleQuestion(Guest& g, const SavedCar* saved) {
  guest::StackFrame frame(g.ctx, 4112);
  UiMovie* movie = FindMovie(kSaleDialogMovie);
  const uint64_t car_id = CarOf(saved)->car_id;
  Data()->sale_price = GarageScreenSalePrice(g, saved);
  const SpecBlock2* spec = RebuildCar(g, At<Car>(frame.Local(96)), saved);
  movie->cursor = 1;
  MovieNode* title = UiMovieFindNode(movie, -1, 4);
  MovieNode* maker = UiMovieFindNode(movie, -1, 5);
  MovieNode* name = UiMovieFindNode(movie, -1, 6);
  MovieNode* name2 = UiMovieFindNode(movie, -1, 7);
  MovieNode* label = UiMovieFindNode(movie, 1, 4);
  MovieNode* price = UiMovieFindNode(movie, 1, 2);
  MovieNode* unit = UiMovieFindNode(movie, 1, 3);
  MovieNode* yes = UiMovieFindNode(movie, 2, 3);
  MovieNode* no = UiMovieFindNode(movie, 2, 4);
  UiMovieSetNodeText(g, movie, title, 25);
  UiMovieSetNodeText(g, movie, maker, uint64_t(spec->unknown_129) + 1935);
  UiMovieSetNodeText(g, movie, name, CarString(CarText::kMaker, int32_t(uint32_t(car_id))));
  UiMovieSetNodeText(g, movie, name2, CarString(CarText::kName, int32_t(uint32_t(car_id))));
  UiMovieSetNodeNumberText(g, movie, price, uint32_t(Data()->sale_price));
  UiMovieSetNodeText(g, movie, label, 528);
  UiMovieSetNodeText(g, movie, unit, 436);
  UiMovieSetNodeText(g, movie, yes, 2);
  UiMovieSetNodeText(g, movie, no, 3);
}

// ---- Pages: each reads its menus once a tick.

namespace {

// MenuList::Update, Accepted and Cancelled of the menu at a global.
MenuList* GlobalMenu(uint32_t menu) { return At<MenuList>(*At<u32_be>(menu)); }
void UpdateMenu(Guest& g, uint32_t menu) { game::MenuListUpdate(g, GlobalMenu(menu)); }
bool Accepted(Guest& g, uint32_t menu) { return game::MenuListAccepted(g, GlobalMenu(menu)); }
bool Cancelled(Guest& g, uint32_t menu) { return game::MenuListCancelled(g, GlobalMenu(menu)); }

// Whether a menu is still moving (its scroll animating or its first row
// not yet where it goes).
bool Moving(uint32_t menu) {
  const MenuList* list = At<MenuList>(*At<u32_be>(menu));
  return list->unknown_24[0] != 0 || list->unknown_4[0] != list->unknown_4[1];
}

// The car shown, in the save's garage.
SavedCar* ShownCar() {
  const GarageScreenData* data = Data();
  return &Garage().CarAt(uint32_t(data->first_row + data->row));
}

// The messages the actions post to the mode.
constexpr uint32_t kSpecSheetMessage = 24;
constexpr uint32_t kPlateEditorMessage = 28;
constexpr uint32_t kSaleQuestionMessage = 36;

// The actions menu's entries.
enum Action : uint32_t {
  kActionUse = 0,
  kActionSell = 1,
  kActionPlate = 2,
  kActionView = 3,
  kActionSpecs = 4,
};

}  // namespace

// GarageScreen::CarListPage (sub_82191C48): the car list. While it scrolls,
// transition 2 (the rows' move, page 0); on accept the car picked, the stand
// reloaded and transition 4 to the actions (page 1, then 5); on cancel
// transition 3 out (page 4). Each with its sound.
void GarageScreenCarListPage(Guest& g) {
  UpdateMenu(g, kGarageMenu);
  if (Moving(kGarageMenu)) {
    StartTransition(Pages(), 2, kNoPage, 0);
    PlayMenuSound(g, 4);
  } else if (Accepted(g, kGarageMenu)) {
    Data()->row = Selection(g, kGarageMenu);
    Data()->first_row = int32_t(At<MenuList>(*At<u32_be>(kGarageMenu))->unknown_4[0]);
    GarageScreenReloadStandCar(g);
    StartTransition(Pages(), 4, 5, 1);
    PlayMenuSound(g, 0);
  } else if (Cancelled(g, kGarageMenu)) {
    StartTransition(Pages(), 3, kNoPage, 4);
    PlayMenuSound(g, 2);
  }
}

// GarageScreen::ActionsPage (sub_82191D78): the actions beside the car list.
// While the actions scroll, transition 6 (page 1); while the car list does,
// transition 7 (page 1, then 5). On accept: use and sell (not for the
// current car: sound 3 only) ask their question (the dialog's message, the
// page hidden); the plate opens the plate editor (transition 16); the view
// goes to page 2 (transition 9); the specs open the spec sheet. On cancel
// transition 8 back to the list (page 0). Each with its sound.
void GarageScreenActionsPage(Guest& g, MessageDispatcher* mode) {
  UpdateMenu(g, kGarageMenu);
  UpdateMenu(g, kGarageMenu2);
  if (Moving(kGarageMenu)) {
    StartTransition(Pages(), 6, kNoPage, 1);
    PlayMenuSound(g, 4);
    return;
  }
  if (Moving(kGarageMenu2)) {
    StartTransition(Pages(), 7, 5, 1);
    PlayMenuSound(g, 4);
    return;
  }
  if (!Accepted(g, kGarageMenu)) {
    if (Cancelled(g, kGarageMenu)) {
      StartTransition(Pages(), 8, kNoPage, 0);
      PlayMenuSound(g, 2);
    }
    return;
  }
  const uint32_t action = uint32_t(Selection(g, kGarageMenu));
  switch (action) {
    case kActionUse:
    case kActionSell: {
      const bool sell = action == kActionSell;
      if (ShownCarIsCurrent()) {
        PlayMenuSound(g, 3);
        return;
      }
      if (sell) {
        GarageScreenSetSaleQuestion(g, ShownCar());
      } else {
        GarageScreenSetUseQuestion(g, ShownCar());
      }
      HidePage(Pages());
      QueueMessage(mode, sell ? kSaleQuestionMessage : kQuestionMessage);
      Data()->question = sell ? 2 : 1;
      if (sell) {
        GarageScreenSetPrompts({0, 1, -1}, {0, 1, -1});
      } else {
        GarageScreenSetPrompts({0, -1, -1}, {0, -1, -1});
      }
      break;
    }
    case kActionPlate:
      GarageScreenSetUpPlateEditor(g, ShownCar());
      QueueMessage(mode, kPlateEditorMessage);
      StartTransition(Pages(), 16, kNoPage, kNoPage);
      GarageScreenSetPrompts({0, 1, -1}, {0, 1, -1});
      break;
    case kActionView:
      StartTransition(Pages(), 9, kNoPage, 2);
      break;
    case kActionSpecs:
      GarageScreenSetUpSpecSheet(g, ShownCar());
      QueueMessage(mode, kSpecSheetMessage);
      HidePage(Pages());
      GarageScreenSetPrompts({0, -1, -1}, {1, -1, -1});
      break;
    default:
      return;
  }
  PlayMenuSound(g, 0);
}

namespace {

// The player's actions the view reads.
enum ViewAction : uint32_t {
  kViewOptions = 157,
  kViewBack = 158,
  kViewAccept = 159,
  kCameraNear = 163,
  kCameraFar = 164,
  kViewCameraA = 171,
  kViewCameraB = 172,
  kViewTurnLeft = 173,
  kViewTurnRight = 174,
};

bool Fired(Guest& g, ActionMapperEntry* entry, uint32_t action) {
  return MapperReads(g, entry, ActionMapperSlots::kFired, action);
}
bool Held(Guest& g, ActionMapperEntry* entry, uint32_t action) {
  return MapperReads(g, entry, ActionMapperSlots::kHeld, action);
}

// The view's held buttons: the stand's cameras 4 and 5 (sub_8217E7E0), the
// turns and the two camera buttons.
void ViewButtons(Guest& g, ActionMapperEntry* entry) {
  if (Held(g, entry, kCameraNear)) {
    GarageStageCameraCommand(g, At<GarageStageHolder>(StandStage()), 4u);
  }
  if (Held(g, entry, kCameraFar)) {
    GarageStageCameraCommand(g, At<GarageStageHolder>(StandStage()), 5u);
  }
  if (Held(g, entry, kViewTurnLeft)) {
    GarageScreenTurn(g, kTurnLeft);
  }
  if (Held(g, entry, kViewTurnRight)) {
    GarageScreenTurn(g, kTurnRight);
  }
  if (Held(g, entry, kViewCameraA)) {
    GarageScreenCamera(g, 0);
  }
  if (Held(g, entry, kViewCameraB)) {
    GarageScreenCamera(g, 1);
  }
}

}  // namespace

// GarageScreen::ViewPage (sub_8218F9F0): the car on the stand. Back:
// transition 11 to the actions (page 1); the options button: transition 12
// to the options (page 3, then 13). Then the held buttons.
void GarageScreenViewPage(Guest& g) {
  ActionMapperEntry* entry = PlayerMapper();
  if (Fired(g, entry, kViewBack)) {
    StartTransition(Pages(), 11, kNoPage, 1);
    PlayMenuSound(g, 2);
  } else if (Fired(g, entry, kViewOptions)) {
    StartTransition(Pages(), 12, 13, 3);
    PlayMenuSound(g, 0);
  }
  ViewButtons(g, entry);
}

// GarageScreen::ViewOptionsPage (sub_8218FC40): the view's options. While
// the menu scrolls, transition 14 (page 3). On accept: the turn toggled; the
// doors and the second doors toggled (sound 3 only when the car's doors are
// grayed); or transition 15 back to the actions (page 1). Holding back:
// transition 15; holding the options button: transition 10 to the view
// (page 2). Then the held buttons.
void GarageScreenViewOptionsPage(Guest& g) {
  ActionMapperEntry* entry = PlayerMapper();
  UpdateMenu(g, kGarageMenu);
  if (At<MenuList>(*At<u32_be>(kGarageMenu))->unknown_24[0] != 0) {
    StartTransition(Pages(), 14, kNoPage, 3);
    PlayMenuSound(g, 4);
  } else if (Fired(g, entry, kViewAccept)) {
    switch (uint32_t(Selection(g, kGarageMenu))) {
      case 0:
        PlayMenuSound(g, 0);
        GarageScreenToggleTurn(g);
        break;
      case 1:
        if (Data()->unknown_80 != 0) {
          PlayMenuSound(g, 3);
        } else {
          GarageScreenToggleDoors(g);
          PlayMenuSound(g, 0);
        }
        break;
      case 2:
        if (Data()->unknown_80 != 0) {
          PlayMenuSound(g, 3);
        } else {
          GarageScreenToggleDoors2(g);
          PlayMenuSound(g, 0);
        }
        break;
      case 3:
        StartTransition(Pages(), 15, kNoPage, 1);
        PlayMenuSound(g, 0);
        break;
      default:
        break;
    }
  } else if (Held(g, entry, kViewBack)) {
    StartTransition(Pages(), 15, kNoPage, 1);
    PlayMenuSound(g, 2);
  } else if (Held(g, entry, kViewOptions)) {
    StartTransition(Pages(), 10, kNoPage, 2);
    PlayMenuSound(g, 0);
  }
  ViewButtons(g, entry);
}

void GarageScreenSetUpOptions(Guest& g);
void GarageScreenSetUpLists(Guest& g);
void GarageScreenSetUpActions(Guest& g);

// ---- Transitions: each runs the movie; `started` is 0 on its first call.

// Transition1 (sub_82190970): the car row's highlight (67 + the selection)
// and the list's loop (77), looping; always done.
bool GarageScreenTransition1(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t row = 67 + Selection(g, kGarageMenu);
    PlayLooped(g, movie, row);
    PlayLooped(g, movie, 77);
    *started = 1;
  }
  RunGarageMovie(g, movie);
  return true;
}

// Transition10 (sub_82193100): the action's highlight (2 + the selection)
// stopped, animation 144 and the view set up; done when the movie is.
bool GarageScreenTransition10(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    UiMovieFinishNamed(g, movie, 2 + Selection(g, kGarageMenu));
    Play(g, movie, 144);
    GarageScreenSetUpView(g);
    *started = 1;
  }
  return RunGarageMovie(g, movie) == 0;
}

// Transition16 (sub_82190CE8): animation 146 and scene 3's children 1 and 2
// set to texts 1 and 3; done when the movie is.
bool GarageScreenTransition16(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    Play(g, movie, 146);
    MovieTextNode* first = reinterpret_cast<MovieTextNode*>(UiMovieFindNode(movie, 3, 1));
    MovieTextNode* second = reinterpret_cast<MovieTextNode*>(UiMovieFindNode(movie, 3, 2));
    first->text_id = 1;
    second->text_id = 3;
    *started = 1;
  }
  return RunGarageMovie(g, movie) == 0;
}

// ---- Lifecycle, rows and specs

// GarageScreen::Create (sub_8218F868): the pages, two menus and the data
// allocated; the movie opened at once or after the mode's wait.
void GarageScreenCreate(Guest& g, FrontEndScreen* screen) {
  screen->movie_loaded = 0;
  const uint32_t pages_address = AllocPages(g, sizeof(ScreenPages));
  *At<u32_be>(kGaragePages) = pages_address;
  ScreenPages* pages = At<ScreenPages>(pages_address);
  pages->next = 0;
  pages->page = 0;
  pages->unknown_8 = 0;
  pages->unknown_24 = 0;
  pages->unknown_20 = kNoPage;
  pages->pending = kNoPage;
  for (const uint32_t global : {kGarageMenu, kGarageMenu2}) {
    const uint32_t menu = AllocPages(g, sizeof(MenuList));
    *At<u32_be>(global) = menu;
    if (menu != 0) {
      At<MenuList>(menu)->enabled = 0;
      At<MenuList>(menu)->unknown_60 = 0;
    }
  }
  const uint32_t data_address = AllocPages(g, sizeof(GarageScreenData));
  *At<u32_be>(kGarageScreenData) = data_address;
  GarageScreenData* data = At<GarageScreenData>(data_address);
  data->status_set = 0;
  data->busy_shown = 0;
  data->turn_toggle = 0;
  data->doors_toggle = 0;
  data->doors2_toggle = 0;
  screen->machine.state = screen->open_at_start != 0 ? kStateOpen : kStateWait;
}

// GarageScreen::SetCarRow (sub_82190D90): a car row's children: 3 the car's
// picture, 5 the maker (string 1935 + the spec's maker byte), 6 and 7 the
// car's two names.
void GarageScreenSetCarRow(Guest& g, MovieGroup* row, const SavedCar* saved) {
  UiMovie* movie = Movie();
  const int32_t id = int32_t(CarOf(saved)->car_id);
  MoviePicture* picture = reinterpret_cast<MoviePicture*>(Child(row, 3));
  picture->texture_entry = uint32_t(CarPictureFrame(id));
  MovieNode* maker = Child(row, 5);
  const uint64_t maker_string = uint64_t(CarSpecOf(uint32_t(id))->block2.unknown_129) + 1935;
  UiMovieSetNodeText(g, movie, maker, maker_string);
  UiMovieSetNodeText(g, movie, Child(row, 6), CarString(CarText::kMaker, int32_t(uint32_t(id))));
  UiMovieSetNodeText(g, movie, Child(row, 7), CarString(CarText::kName, int32_t(uint32_t(id))));
}

// GarageScreen::FillRows (sub_821928A8): the four rows (scene 6, children 5
// to 8) from the garage's cars, from the menu's first row on (as many as
// the garage has).
void GarageScreenFillRows(Guest& g) {
  UiMovie* movie = Movie();
  const int32_t count = Garage().list.count;
  for (int32_t i = 0; i < 4; i++) {
    if (i >= count) {
      continue;
    }
    const uint32_t first = At<MenuList>(*At<u32_be>(kGarageMenu))->unknown_4[0];
    MovieGroup* row = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, 6, i + 5));
    GarageScreenSetCarRow(g, row, &Garage().CarAt(first + uint32_t(i)));
  }
}

// GarageScreen::ShowCarSpecs (sub_82192960): a garage car's spec texts and
// names. The car is rebuilt on the original's 6,976-byte frame (+3040), its
// car data (+1184) and power curve (+112, its peak not moved) made there;
// the texts' record (+80) as ShowSpecTexts reads it.
void GarageScreenShowCarSpecs(Guest& g, const SavedCar* saved) {
  guest::StackFrame frame(g.ctx, 6976);
  const SpecBlock2* spec = RebuildCar(g, At<Car>(frame.Local(3040)), saved);
  CarData* data = At<CarData>(frame.Local(1184));
  CarDataConstruct(g, data);
  SetUpCarData(g, data, At<Car>(frame.Local(3040)));
  PowerCurve* curve = At<PowerCurve>(frame.Local(112));
  PowerCurveForEngine(g, curve, data->drivetrain);  // PowerCurve::FromEngine
  ShiftPowerCurvePeak(g, curve, 0);                 // PowerCurve::ShiftPeak
  DealerSpecTexts* texts = At<DealerSpecTexts>(frame.Local(80));
  texts->layout = spec->unknown_130;
  texts->turbo = spec->turbo != 0 ? 1 : 0;
  const float wheels = float(data->axles[0].wheel_mass) + float(data->axles[1].wheel_mass);
  const float per_axle = *At<guest::f32_be>(kWheelsPerAxle);
  texts->value_8 = uint32_t(TruncateToInt32(float(std::fma(double(wheels), double(per_axle), double(float(data->mass))))));
  texts->displacement = spec->displacement;
  texts->value_16 = TruncateToInt32(float(curve->most_power));
  texts->value_20 = float(curve->peak_torque) * float(*At<guest::f32_be>(kNewtonMetersToKgf));
  ShowSpecTexts(g, Movie(), texts);
  GarageScreenShowCarNames(g, uint32_t(CarOf(saved)->car_id), spec->unknown_129);
}

// Transition3 (sub_82190A30): the list's highlights stopped (the row's, 77
// and 128) and the screen faded out; done when the fades are.
bool GarageScreenTransition3(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    UiMovieFinishNamed(g, movie, 67 + Selection(g, kGarageMenu));
    UiMovieFinishNamed(g, movie, 77);
    UiMovieFinishNamed(g, movie, 128);
    ScreenFadesFadeOut(int32_t(*At<u32_be>(kFadeOutPasses)), 0, 0, 0, 0);
    *started = 1;
  }
  RunGarageMovie(g, movie);
  const ScreenFades& fades = *At<ScreenFades>(kScreenFades);
  return (uint32_t(fades.out_count[0]) | uint32_t(fades.in_count[0])) == 0;
}

// Transition5 (sub_82190B08): the action's highlight (80 + the selection),
// looping, unless it is the current car's first or second action; the
// highlight marked shown. Always done.
bool GarageScreenTransition5(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t action = Selection(g, kGarageMenu);
    const GarageScreenData* data = Data();
    const int32_t place = data->first_row + data->row;
    if (place != int32_t(uint32_t(Garage().selected)) || (action != 0 && action != 1)) {
      PlayLooped(g, movie, 80 + action);
    }
    Data()->stand_shown = 1;
    *started = 1;
  }
  RunGarageMovie(g, movie);
  return true;
}

// Transition17 (sub_82193D40): back from the plate editor: animation 147,
// scene 3's children 1 and 2 set to texts 3 and 1, the data's +52 to 2 and
// the actions set up; done when the movie is.
bool GarageScreenTransition17(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    Play(g, movie, 147);
    MovieTextNode* first = reinterpret_cast<MovieTextNode*>(UiMovieFindNode(movie, 3, 1));
    MovieTextNode* second = reinterpret_cast<MovieTextNode*>(UiMovieFindNode(movie, 3, 2));
    first->text_id = 3;
    second->text_id = 1;
    Data()->unknown_52 = 2;
    GarageScreenSetUpActions(g);
    *started = 1;
  }
  return RunGarageMovie(g, movie) == 0;
}

namespace {

// A transition that changes the page itself: `transition` queued to page
// `page`, and the running one's started word cleared.
void QueueTransition(int32_t transition, int32_t page) {
  StartTransition(Pages(), transition, kNoPage, page);
  Pages()->unknown_24 = 0;
}

void PlayChained(Guest& g, UiMovie* movie, int32_t named) { UiMoviePlayNamed(g, movie, named, 1, 0, 0, 0); }

// The view's closing animations (138 to 140, chained), the data's +52 to
// 3, the stand reset and the actions set up.
void BackToActions(Guest& g, UiMovie* movie) {
  PlayChained(g, movie, 138);
  PlayChained(g, movie, 139);
  PlayChained(g, movie, 140);
  Data()->unknown_52 = 3;
  GarageScreenResetStand(g);
  GarageScreenSetUpActions(g);
}

}  // namespace

// Transition8 (sub_82193A00): back to the list: the action's highlight
// stopped, animation 133, the lists set up; once the movie is done,
// transition 1 to page 0. Answers 0 (it moves the pages itself).
bool GarageScreenTransition8(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    UiMovieFinishNamed(g, movie, 80 + Selection(g, kGarageMenu));
    Play(g, movie, 133);
    Data()->stand_shown = 0;
    GarageScreenSetUpLists(g);
    *started = 1;
  }
  if (RunGarageMovie(g, movie) == 0) {
    QueueTransition(1, 0);
  }
  return false;
}

// Transition9 (sub_82192FE0): into the view: the action's highlight
// stopped, animations 134 to 137 and 141, the view set up; done when the
// movie is.
bool GarageScreenTransition9(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    UiMovieFinishNamed(g, movie, 80 + Selection(g, kGarageMenu));
    PlayChained(g, movie, 134);
    PlayChained(g, movie, 135);
    PlayChained(g, movie, 136);
    Play(g, movie, 137);
    PlayChained(g, movie, 141);
    GarageScreenSetUpView(g);
    *started = 1;
  }
  return RunGarageMovie(g, movie) == 0;
}

// Transition11 (sub_82193AE0) and Transition15 (sub_82193C00): the view, or
// the view's options (their highlight stopped), back to the actions:
// animation 142 or 145 and the closing ones; once the movie is done,
// transition 5 to page 1. Answer 0.
bool GarageScreenTransition11(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    Play(g, movie, 142);
    BackToActions(g, movie);
    *started = 1;
  }
  if (RunGarageMovie(g, movie) == 0) {
    QueueTransition(5, 1);
  }
  return false;
}

bool GarageScreenTransition15(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    UiMovieFinishNamed(g, movie, 2 + Selection(g, kGarageMenu));
    Play(g, movie, 145);
    BackToActions(g, movie);
    *started = 1;
  }
  if (RunGarageMovie(g, movie) == 0) {
    QueueTransition(5, 1);
  }
  return false;
}

// Transition12 (sub_821931B0): into the view's options: animation 143 and
// the options set up; once done, with the data's +80 set, the second
// option row's children 6 and 7 colored 2 (sub_8211A800). Done when the
// movie is.
bool GarageScreenTransition12(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    Play(g, movie, 143);
    GarageScreenSetUpOptions(g);
    *started = 1;
  }
  const bool done = RunGarageMovie(g, movie) == 0;
  if (done && Data()->unknown_80 != 0) {
    MovieGroup* row = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, 2, 1));
    UiMovieSetColor(Child(row, 6), 2);
    UiMovieSetColor(Child(row, 7), 2);
  }
  return done;
}

// Transition13 (sub_82190BE0): the option's highlight (2 + the selection),
// looping; with the data's +80 set, options 1 and 2 play 26 and 27 (27
// backwards) and finish them at once. Always done.
bool GarageScreenTransition13(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t option = Selection(g, kGarageMenu);
    if (Data()->unknown_80 != 0 && (option == 1 || option == 2)) {
      Play(g, movie, 26);
      UiMovieFinishNamed(g, movie, 26);
      UiMoviePlayNamed(g, movie, 27, 1, 1, 0, 0);
      UiMovieFinishNamed(g, movie, 27);
    } else {
      PlayLooped(g, movie, option + 2);
    }
    *started = 1;
  }
  RunGarageMovie(g, movie);
  return true;
}

// Transition0 (sub_82193770): the opening: animation 131, the list's loops
// (128, 125, 126, 45, 49), the list's cursor at the top and the lists set
// up; done when the movie is.
bool GarageScreenTransition0(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    Play(g, movie, 131);
    for (const int32_t named : {128, 125, 126, 45, 49}) {
      PlayLooped(g, movie, named);
    }
    Data()->row = 0;
    Data()->first_row = 0;
    GarageScreenSetUpLists(g);
    *started = 1;
  }
  return RunGarageMovie(g, movie) == 0;
}

namespace {

// Whether the car shown uses car 0's parts (its spec's byte; the view's
// door options are grayed then): the car copied onto the frame (`out`)
// from the save's garage.
bool ShownCarUsesCar0Parts(Guest& g, SavedCar* out) {
  const GarageScreenData* data = Data();
  GarageScreenCopyGarageCar(g, out, &Garage(), uint32_t(data->first_row + data->row));
  return uint8_t(CarSpecOf(uint32_t(CarOf(out)->car_id))->block2.uses_car0_parts) == 1;
}

}  // namespace

// GarageScreen::SetUpOptions (sub_821926F0): the view's options menu (four;
// MenuList::Init, its two stack words on the original's 2,160-byte frame),
// its marker, the rows' texts (131, 132, 133, 115), whether the doors are
// grayed (the car copied to +144), and the option's help line: from the
// frame's tables (+96 for a car with car 0's parts, else +128), read back
// as the original reads them (an option past the table reads the frame).
void GarageScreenSetUpOptions(Guest& g) {
  guest::StackFrame frame(g.ctx, 2160);
  UiMovie* movie = Movie();
  const uint32_t menu = *At<u32_be>(kGarageMenu);
  InitMenuList(g, At<MenuList>(menu), 4, 4, 1, {153, 154, 155, 156, 159, 158});  // MenuList::Init
  GarageScreenSetOptionMarker(Selection(g, kGarageMenu) * 40);
  u32_be* rows = At<u32_be>(frame.Local(96));
  rows[0] = 131;
  rows[1] = 132;
  rows[2] = 133;
  rows[3] = 115;
  MovieGroup* options = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, 2, 1));
  for (uint32_t i = 0; i < 4; i++) {
    UiMovieSetNodeText(g, movie, Child(options, i + 5), uint32_t(rows[i]));
  }
  SavedCar* car = At<SavedCar>(frame.Local(144));
  Data()->unknown_80 = ShownCarUsesCar0Parts(g, car) ? 1 : 0;
  const uint32_t option = uint32_t(Selection(g, kGarageMenu));
  static constexpr uint32_t kHelp[4] = {555, 556, 557, 558};
  static constexpr uint32_t kHelpGrayed[4] = {555, 591, 590, 558};
  u32_be* help = At<u32_be>(frame.Local(128));
  for (int i = 0; i < 4; i++) {
    help[i] = kHelp[i];
    rows[i] = kHelpGrayed[i];
  }
  const uint32_t table = ShownCarUsesCar0Parts(g, car) ? frame.Local(96) : frame.Local(128);
  GarageScreenSetHelpLine(g, *At<u32_be>(table + option * 4));
}

namespace {

// The action's help line, from tables on the caller's frame (+96 for the
// current car, else +128), read back as the originals read them (an action
// past the table reads the frame).
void ShowActionHelp(Guest& g, guest::StackFrame& frame, uint32_t action) {
  static constexpr uint32_t kHelpCurrent[5] = {586, 587, 562, 554, 564};
  static constexpr uint32_t kHelp[5] = {560, 561, 562, 554, 564};
  u32_be* current = At<u32_be>(frame.Local(96));
  u32_be* other = At<u32_be>(frame.Local(128));
  for (int i = 0; i < 5; i++) {
    current[i] = kHelpCurrent[i];
    other[i] = kHelp[i];
  }
  const uint32_t table = ShownCarIsCurrent() ? frame.Local(96) : frame.Local(128);
  GarageScreenSetHelpLine(g, *At<u32_be>(table + action * 4));
}

}  // namespace

// GarageScreen::SetUpLists (sub_82193290): both car menus (as many rows as
// the garage has cars, four shown at most; MenuList::Init's two stack words
// on the original's 176-byte frame), the list's selection and first row
// from the data, the four rows shown while there are cars, the scroll
// arrows, the rows filled, the current car's marker beside its row, the
// prompts and the list's help line (string 559).
void GarageScreenSetUpLists(Guest& g) {
  guest::StackFrame frame(g.ctx, 176);
  UiMovie* movie = Movie();
  const int32_t count = Garage().list.count;
  const int32_t shown = count < 4 ? count : 4;
  InitMenuList(g, At<MenuList>(*At<u32_be>(kGarageMenu)), count, shown, 1,
               {154, 153, 155, 156, 159, 158});  // MenuList::Init
  InitMenuList(g, At<MenuList>(*At<u32_be>(kGarageMenu2)), count, shown, 1,
               {162, 161, 153, 154, 159, 158});
  MenuList* menu = At<MenuList>(*At<u32_be>(kGarageMenu));
  game::MenuListSetSelection(menu, uint32_t(Data()->row));  // MenuList::SetSelection
  menu = At<MenuList>(*At<u32_be>(kGarageMenu));
  menu->unknown_4[0] = uint32_t(Data()->first_row);
  game::MenuListFit(GlobalMenu(kGarageMenu), true);
  for (int32_t i = 0; i < 4; i++) {
    UiMovieFindNode(movie, 6, i + 5)->visible = i < count ? 1 : 0;
  }
  MovieNode* arrows = UiMovieFindNode(movie, 6, 1);
  if (count > 4) {
    arrows->visible = 1;
    GarageScreenSetScrollArrows(int32_t(At<MenuList>(*At<u32_be>(kGarageMenu))->unknown_4[0]), count);
  } else {
    arrows->visible = 0;
  }
  GarageScreenFillRows(g);
  const uint32_t current = Garage().selected;
  MovieNode* marker = UiMovieFindNode(movie, 6, 0);
  marker->y = float(int32_t((current - uint32_t(Data()->first_row)) * 84 + 232));
  GarageScreenSetPrompts({0, 1, -1}, {0, 1, -1});
  GarageScreenSetHelpLine(g, 559);
}

// GarageScreen::SetUpActions (sub_821934A0): the actions menu (five) beside
// the car list (the second menu set to the list's selection and first row),
// its marker, the actions' texts (scene 7, children 5 to 9), the car's specs
// (the car copied to +160 of the original's 2,192-byte frame), the prompts,
// the current-car sign, the stand's garage no longer drawn, the action's
// help line (from the frame's tables: +96 for the current car, else +128,
// read back as the original reads them) and the sell and swap texts hidden
// when the garage has one car.
void GarageScreenSetUpActions(Guest& g) {
  guest::StackFrame frame(g.ctx, 2192);
  // UiMovies::Find's key word (+116), which the help table read can reach.
  *At<u32_be>(frame.Local(116)) = kGarageMovie;
  UiMovie* movie = Movie();
  InitMenuList(g, At<MenuList>(*At<u32_be>(kGarageMenu)), 5, 5, 1,
               {154, 153, 155, 156, 159, 158});                            // MenuList::Init
  game::MenuListSetSelection(guest::At<game::MenuList>(*At<u32_be>(kGarageMenu2)),
                             uint32_t(Data()->row));  // MenuList::SetSelection
  At<MenuList>(*At<u32_be>(kGarageMenu2))->unknown_4[0] = uint32_t(Data()->first_row);
  game::MenuListFit(GlobalMenu(kGarageMenu2), true);
  game::MenuListSetSelection(guest::At<game::MenuList>(*At<u32_be>(kGarageMenu)),
                             uint32_t(Data()->unknown_52));
  GarageScreenSetActionMarker(Selection(g, kGarageMenu) * 40);
  u32_be* table = At<u32_be>(frame.Local(96));
  static constexpr uint32_t kActions[5] = {134, 135, 136, 137, 112};
  for (int i = 0; i < 5; i++) {
    table[i] = kActions[i];
  }
  for (uint32_t i = 0; i < 5; i++) {
    UiMovieSetText(g, movie, 7, i + 5, uint32_t(table[i]));
  }
  SavedCar* car = At<SavedCar>(frame.Local(160));
  const GarageScreenData* data = Data();
  GarageScreenCopyGarageCar(g, car, &Garage(), uint32_t(data->first_row + data->row));
  GarageScreenShowCarSpecs(g, car);
  GarageScreenSetPrompts({0, 1, -1}, {0, 1, -1});
  MovieNode* current_sign = UiMovieFindNode(movie, -1, 5);
  data = Data();
  const uint32_t current = Garage().selected;
  current_sign->visible = uint32_t(data->first_row + data->row) == current ? 1 : 0;
  StandHolder()->stage->reflection = 1;
  ShowActionHelp(g, frame, uint32_t(Selection(g, kGarageMenu)));
  const uint16_t count = uint16_t(Garage().list.count);
  MovieNode* texts[3] = {UiMovieFindNode(movie, -1, 0), UiMovieFindNode(movie, -1, 13), UiMovieFindNode(movie, -1, 14)};
  for (MovieNode* text : texts) {
    text->visible = count == 1 ? 0 : 1;
  }
}

// Transition4 (sub_821938E0): into the actions: the row's highlight (67 +
// the selection) and the list's loop (77) finished, animation 132, the
// data's +52 and +56 cleared and the actions set up; once the movie is done,
// the first two actions (scene 7, children 5 and 6) colored 2 for the
// current car (it can't be used or sold), else 0.
bool GarageScreenTransition4(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    UiMovieFinishNamed(g, movie, 67 + Selection(g, kGarageMenu));
    UiMovieFinishNamed(g, movie, 77);
    Play(g, movie, 132);
    Data()->unknown_52 = 0;
    Data()->unknown_56 = 0;
    GarageScreenSetUpActions(g);
    *started = 1;
  }
  const bool done = RunGarageMovie(g, movie) == 0;
  if (done) {
    const uint32_t color = ShownCarIsCurrent() ? 2 : 0;
    SetNodeColor(g, movie, 7, 5, color);
    SetNodeColor(g, movie, 7, 6, color);
  }
  return done;
}

// Transition6 (sub_82192250): the actions' cursor moved: the old action's
// highlight (80 + it) finished; the new one's looped, or for use and sell on
// the current car animation 104 and 105 (backwards) finished at once; the
// scroll arrows' animations (90, 91) finished and replayed while the menu
// scrolls, else the marker moved; the action's help line (the tables on the
// original's 224-byte frame). Always done.
bool GarageScreenTransition6(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 224);
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t action = Selection(g, kGarageMenu);
    UiMovieFinishNamed(g, movie,
                       int32_t(MenuListPreviousSelection(At<MenuList>(*At<u32_be>(kGarageMenu)))) +
                           80);  // MenuList::PreviousSelection
    if (ShownCarIsCurrent() && (action == 0 || action == 1)) {
      Play(g, movie, 104);
      UiMovieFinishNamed(g, movie, 104);
      UiMoviePlayNamed(g, movie, 105, 1, 1, 0, 0);
      UiMovieFinishNamed(g, movie, 105);
    } else {
      PlayLooped(g, movie, action + 80);
    }
    UiMovieFinishNamed(g, movie, 90);
    UiMovieFinishNamed(g, movie, 91);
    const MenuList* menu = At<MenuList>(*At<u32_be>(kGarageMenu));
    if (menu->unknown_32 != 0) {
      GarageScreenSetActionMarker(action * 40);
    } else if (int32_t(At<MenuList>(*At<u32_be>(kGarageMenu))->unknown_24[0]) == 1) {
      Play(g, movie, 91);
    } else if (int32_t(At<MenuList>(*At<u32_be>(kGarageMenu))->unknown_24[0]) == -1) {
      Play(g, movie, 90);
    }
    ShowActionHelp(g, frame, uint32_t(Selection(g, kGarageMenu)));
    *started = 1;
  }
  RunGarageMovie(g, movie);
  return true;
}

// Transition14 (sub_82192480): the options' cursor moved: the old option's
// highlight (2 + it) finished; the new one's looped, or with the doors grayed
// options 1 and 2 play 26 and 27 (backwards) and finish them at once; the
// scroll arrows' animations (12, 13) finished and one replayed while the
// menu scrolls, else the marker moved; the option's help line (the tables
// on the original's 2,160-byte frame, the car copied to +128 for its spec's
// byte). Always done.
bool GarageScreenTransition14(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 2160);
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t option = Selection(g, kGarageMenu);
    const int32_t previous = int32_t(MenuListPreviousSelection(
        At<MenuList>(*At<u32_be>(kGarageMenu))));  // MenuList::PreviousSelection
    const uint32_t marker_moves = At<MenuList>(*At<u32_be>(kGarageMenu))->unknown_32;
    UiMovieFinishNamed(g, movie, previous + 2);
    if (Data()->unknown_80 != 0 && (option == 1 || option == 2)) {
      Play(g, movie, 26);
      UiMovieFinishNamed(g, movie, 26);
      UiMoviePlayNamed(g, movie, 27, 1, 1, 0, 0);
      UiMovieFinishNamed(g, movie, 27);
    } else {
      PlayLooped(g, movie, option + 2);
    }
    UiMovieFinishNamed(g, movie, 12);
    UiMovieFinishNamed(g, movie, 13);
    if (marker_moves != 0) {
      GarageScreenSetOptionMarker(option * 40);
    } else {
      Play(g, movie, int32_t(At<MenuList>(*At<u32_be>(kGarageMenu))->unknown_24[0]) > 0 ? 13 : 12);
    }
    const uint32_t help_option = uint32_t(Selection(g, kGarageMenu));
    static constexpr uint32_t kHelp[4] = {555, 556, 557, 558};
    static constexpr uint32_t kHelpGrayed[4] = {555, 591, 590, 558};
    u32_be* grayed = At<u32_be>(frame.Local(96));
    u32_be* help = At<u32_be>(frame.Local(112));
    for (int i = 0; i < 4; i++) {
      help[i] = kHelp[i];
      grayed[i] = kHelpGrayed[i];
    }
    const uint32_t table = ShownCarUsesCar0Parts(g, At<SavedCar>(frame.Local(128))) ? frame.Local(96) : frame.Local(112);
    GarageScreenSetHelpLine(g, *At<u32_be>(table + help_option * 4));
    *started = 1;
  }
  RunGarageMovie(g, movie);
  return true;
}

// Transition2 (sub_82192B00): the car list's cursor moved: the old row's
// highlight (67 + it) finished, the new one's looped. When the list
// scrolled: the rows refilled, the scroll animations (72, 73, 75, 76)
// finished, the current car's marker moved to its row before the scroll
// (while the marker moves with the menu), the spare row (scene 6, child 9)
// filled with the car scrolling out (the one past the four shown, scrolled
// up, or the one before them) and its two animations played (73 and 76, or
// 72 and 75), and the scroll arrows set. Always done.
bool GarageScreenTransition2(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t row = Selection(g, kGarageMenu);
    const int32_t previous = int32_t(MenuListPreviousSelection(
        At<MenuList>(*At<u32_be>(kGarageMenu))));  // MenuList::PreviousSelection
    const MenuList* menu = At<MenuList>(*At<u32_be>(kGarageMenu));
    const uint32_t first = menu->unknown_4[0];
    const int32_t scrolled = int32_t(first - uint32_t(menu->unknown_4[1]));
    MovieNode* marker = UiMovieFindNode(movie, 6, 0);
    UiMovieFinishNamed(g, movie, previous + 67);
    PlayLooped(g, movie, row + 67);
    if (scrolled != 0) {
      const int32_t count = Garage().list.count;
      MovieGroup* spare = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, 6, 9));
      GarageScreenFillRows(g);
      UiMovieFinishNamed(g, movie, 72);
      UiMovieFinishNamed(g, movie, 73);
      UiMovieFinishNamed(g, movie, 75);
      UiMovieFinishNamed(g, movie, 76);
      const uint32_t current = Garage().selected;
      if (At<MenuList>(*At<u32_be>(kGarageMenu))->unknown_32 != 0) {
        const uint32_t before = uint32_t(scrolled > 0 ? 1 : -1) - first + current;
        marker->y = float(int32_t(before * 84 + 232));
      }
      if (scrolled < 0) {
        GarageScreenSetCarRow(g, spare, &Garage().CarAt(first + 4));
        PlayChained(g, movie, 73);
        PlayChained(g, movie, 76);
      } else {
        GarageScreenSetCarRow(g, spare, &Garage().CarAt(first - 1));
        PlayChained(g, movie, 72);
        PlayChained(g, movie, 75);
      }
      GarageScreenSetScrollArrows(int32_t(first), count);
    }
    *started = 1;
  }
  RunGarageMovie(g, movie);
  return true;
}

// Transition7 (sub_82192D78): the car beside the actions changed: the list's
// row and first row taken from the second menu, the action's highlight
// (80 + it) finished, animations 104 and 105 (backwards) finished at once,
// the stand's model reloaded, the car's specs (the car copied to +160 of the
// original's 2,192-byte frame), the current-car sign, the first two actions
// colored 2 for the current car (else 0) and the action's help line (the
// frame's tables, as SetUpActions). Always done.
bool GarageScreenTransition7(Guest& g, u32_be* started) {
  guest::StackFrame frame(g.ctx, 2192);
  // UiMovies::Find's key word (+80), which the help table read can reach.
  *At<u32_be>(frame.Local(80)) = kGarageMovie;
  UiMovie* movie = Movie();
  if (*started == 0) {
    const int32_t row = Selection(g, kGarageMenu2);
    const uint32_t first = At<MenuList>(*At<u32_be>(kGarageMenu2))->unknown_4[0];
    const int32_t action = Selection(g, kGarageMenu);
    Data()->row = row;
    Data()->first_row = int32_t(first);
    UiMovieFinishNamed(g, movie, action + 80);
    Play(g, movie, 104);
    UiMovieFinishNamed(g, movie, 104);
    UiMoviePlayNamed(g, movie, 105, 1, 1, 0, 0);
    UiMovieFinishNamed(g, movie, 105);
    GarageScreenReloadStandCar(g);
    SavedCar* car = At<SavedCar>(frame.Local(160));
    GarageScreenCopyGarageCar(g, car, &Garage(), first + uint32_t(row));
    GarageScreenShowCarSpecs(g, car);
    MovieNode* current_sign = UiMovieFindNode(movie, -1, 5);
    current_sign->visible = ShownCarIsCurrent() ? 1 : 0;
    const uint32_t color = ShownCarIsCurrent() ? 2 : 0;
    SetNodeColor(g, movie, 7, 5, color);
    SetNodeColor(g, movie, 7, 6, color);
    ShowActionHelp(g, frame, uint32_t(Selection(g, kGarageMenu)));
    *started = 1;
  }
  RunGarageMovie(g, movie);
  return true;
}

namespace {

// Update's transitions table (the pages' pending steps), written on its
// frame as the original builds it.
constexpr uint32_t kTransitionAddresses[18] = {
    0x82193770, 0x82190970, 0x82192B00, 0x82190A30, 0x821938E0, 0x82190B08,
    0x82192250, 0x82192D78, 0x82193A00, 0x82192FE0, 0x82193100, 0x82193AE0,
    0x821931B0, 0x82190BE0, 0x82192480, 0x82193C00, 0x82190CE8, 0x82193D40};

// A step past 17 runs nothing (the original calls a word of its frame).
bool RunTransition(Guest& g, int32_t step, u32_be* started) {
  switch (step) {
    case 0: return GarageScreenTransition0(g, started);
    case 1: return GarageScreenTransition1(g, started);
    case 2: return GarageScreenTransition2(g, started);
    case 3: return GarageScreenTransition3(g, started);
    case 4: return GarageScreenTransition4(g, started);
    case 5: return GarageScreenTransition5(g, started);
    case 6: return GarageScreenTransition6(g, started);
    case 7: return GarageScreenTransition7(g, started);
    case 8: return GarageScreenTransition8(g, started);
    case 9: return GarageScreenTransition9(g, started);
    case 10: return GarageScreenTransition10(g, started);
    case 11: return GarageScreenTransition11(g, started);
    case 12: return GarageScreenTransition12(g, started);
    case 13: return GarageScreenTransition13(g, started);
    case 14: return GarageScreenTransition14(g, started);
    case 15: return GarageScreenTransition15(g, started);
    case 16: return GarageScreenTransition16(g, started);
    case 17: return GarageScreenTransition17(g, started);
    default: return false;
  }
}

// The page the movie isn't run on when no step is pending (the closing one).
constexpr int32_t kClosingPage = 4;

}  // namespace

// GarageScreen::Update (sub_82193E00): runs the pending step (a step below -1
// ends at once; none runs the movie unless on the closing page); then, while
// the stand follows the car shown, the busy sign follows the stand's loading
// (sub_82177C30), the model is reloaded until it loads (then the car is put
// on the stand and the stand reset), else the stand steps (GarageStage::Step,
// sub_8217DD48, wrapped by subtick). Otherwise the busy sign is hidden at
// once.
void GarageScreenUpdate(Guest& g) {
  guest::StackFrame frame(g.ctx, 272);
  game::crt::EmptyFunction();  // Does nothing.
  UiMovie* movie = Movie();
  u32_be* table = At<u32_be>(frame.Local(96));
  for (size_t i = 0; i < std::size(kTransitionAddresses); i++) {
    table[i] = kTransitionAddresses[i];
  }
  ScreenPages* pages = Pages();
  const int32_t step = pages->pending;
  if (step == -1) {
    if (pages->page != kClosingPage) {
      RunGarageMovie(g, movie);
    }
  } else if (step < 0 || RunTransition(g, step, &pages->unknown_24)) {
    FinishTransition(Pages());
  }
  if (Data()->stand_shown == 0) {
    if (Data()->busy_shown != 0) {
      GarageScreenHideBusy(g, true);
      Data()->busy_shown = 0;
    }
    return;
  }
  const bool loading = GarageStageIsBusy(g, At<GarageStageHolder>(StandStage())) != 0;
  if (loading) {
    if (Data()->busy_shown == 0) {
      GarageScreenShowBusy(g);
      Data()->busy_shown = 1;
    }
  } else if (Data()->busy_shown != 0) {
    GarageScreenHideBusy(g, false);
    Data()->busy_shown = 0;
  }
  if (Data()->stand_loaded == 0) {
    const SavedCar* shown = ShownCar();
    const uint32_t block = CarModelBlock(uint32_t(CarOf(shown)->car_id));  // CarModels::BlockOf
    Data()->stand_loaded = GarageStageReloadModel(g, At<GarageStageHolder>(StandStage()), block);  // GarageStage::ReloadModel
    if (Data()->stand_loaded != 0) {
      GarageScreenPutCarOnStand(g);
      StandCommand(g, kStandReset);
    }
  } else {
    subtick::PerFrameLogic_GarageStageStep(g, StandStage(), 0u, 0u);  // GarageStage::Step
  }
}

namespace {

// UpdatePage's pages table, written on its frame as the original builds it:
// the car list, the actions, the view, its options and the leave page.
constexpr uint32_t kGaragePageAddresses[5] = {0x82191C48, 0x82191D78, 0x8218F9F0, 0x8218FC40, 0x82190828};

}  // namespace

// GarageScreen::UpdatePage (sub_82192A78): the page shown runs, handed the
// mode. A page past the table runs nothing (the original calls a word of its
// frame).
void GarageScreenUpdatePage(Guest& g, MessageDispatcher* mode) {
  guest::StackFrame frame(g.ctx, 112);
  u32_be* table = At<u32_be>(frame.Local(80));
  for (size_t i = 0; i < std::size(kGaragePageAddresses); i++) {
    table[i] = kGaragePageAddresses[i];
  }
  switch (Pages()->page) {
    case 0: GarageScreenCarListPage(g); break;
    case 1: GarageScreenActionsPage(g, mode); break;
    case 2: GarageScreenViewPage(g); break;
    case 3: GarageScreenViewOptionsPage(g); break;
    case 4: GarageScreenLeavePage(mode); break;
    default: break;
  }
}

namespace {

// InitStates' machine states and the run state's messages.
constexpr uint32_t kStateCreate = 0;
constexpr uint32_t kStateLoad = 2;
constexpr uint32_t kStateRun = 5;
constexpr uint32_t kStateDestroyed = 6;
constexpr uint32_t kStateLeave = 8;
constexpr uint32_t kSpecSheetClosed = 26;
constexpr uint32_t kPlateDone = 29;
constexpr uint32_t kPlateCancelled = 30;
constexpr uint32_t kPlateEditorLeft = 31;
constexpr uint32_t kYes = 38;
constexpr uint32_t kNo = 39;
constexpr uint32_t kNo2 = 41;
constexpr uint32_t kDialogDone = 42;
constexpr uint32_t kMessage23 = 23;

// The machine's handlers, and where InitStates builds and copies their
// functors on its 1,424-byte frame.
constexpr uint32_t kInitFrame = 1424;
constexpr Transition kGarageTransitions[] = {
    {kStateCreate, ScreenMessage::kDraw, 0x8218F868, 0},           // Create
    {kStateOpen, ScreenMessage::kDraw, 0x8218F220, kStateLoad},    // OpenMovie
    {kStateLoad, ScreenMessage::kDraw, 0x8218F980, 0},             // WaitForLoad
    {kStateStart, ScreenMessage::kDraw, 0x82191990, kStateRun},    // Start
    {kStateRun, kSpecSheetClosed, 0x82191A08, 0},                  // OnSpecSheetClosed
    {kStateRun, kPlateCancelled, 0x82190508, 0},                   // OnPlateCancelled
    {kStateRun, kPlateDone, 0x82191A50, 0},                        // OnPlateDone
    {kStateRun, kPlateEditorLeft, 0x82191AE8, 0},                  // OnPlateEditorLeft
    {kStateRun, kYes, 0x82190568, 0},                              // OnYes
    {kStateRun, kNo, 0x821907B8, 0},                               // OnNo
    {kStateRun, kNo2, 0x821907B8, 0},                              // OnNo
    {kStateRun, kDialogDone, 0x82191B50, 0},                       // OnDialogDone
    {kStateRun, ScreenMessage::kDraw, 0x82192A78, 0},              // UpdatePage
    {kStateRun, ScreenMessage::kTick, 0x82193E00, 0},              // Update
    {kStateRun, kLeaveMessage, 0x821903F8, kStateLeave},           // Unload
    {kStateLeave, ScreenMessage::kWaitDone, 0x8219A7C8, 0},        // Leave
    {kStateWait, kMessage23, 0x821BA140, 0},
    {kStateRun, ScreenMessage::kClose, 0x82190460, 0},             // Close
    {kStateWait, ScreenMessage::kClose, 0x82190460, 0},            // Close
    {kStateClosed, ScreenMessage::kClose, 0x8218F1B8, kStateDestroyed},  // Destroy
};
constexpr FunctorSlots kGarageSlots[] = {
    {708, 740},  {164, 804}, {676, 1316}, {228, 868}, {484, 1124}, {292, 932},  {612, 1252},
    {356, 996},  {548, 1188}, {420, 1060}, {132, 772}, {196, 836}, {260, 900},  {324, 964},
    {388, 1028}, {452, 1092}, {516, 1156}, {580, 1220}, {644, 1284}, {100, 1348}};

}  // namespace

// GarageScreen::InitStates (sub_821940F0): the screen's machine.
void GarageScreenInitStates(Guest& g, FrontEndScreen* screen) {
  AddTransitionsOnFrame(g, screen, kGarageTransitions, kGarageSlots, kInitFrame);
}

}  // namespace game

#define SBX_GARAGE_SCREEN_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                 \
  guest::Guest g(ctx, base);

using namespace game;

extern "C" GUEST_FUNC(sub_8218F220) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_8218F220)
  ctx.r3.u64 = GarageScreenOpenMovie(g);
}

// The stand's buttons: no arguments; r3 is left as the stand's call leaves it.
extern "C" GUEST_FUNC(sub_8218F4E0) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_8218F4E0)
  GarageScreenToggleTurn(g);
}

extern "C" GUEST_FUNC(sub_8218F530) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_8218F530)
  GarageScreenToggleDoors(g);
}

extern "C" GUEST_FUNC(sub_8218F580) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_8218F580)
  GarageScreenToggleDoors2(g);
}

extern "C" GUEST_FUNC(sub_8218F5D0) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_8218F5D0)
  GarageScreenTurn(g, kTurnLeft);
}

extern "C" GUEST_FUNC(sub_8218F628) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_8218F628)
  GarageScreenTurn(g, kTurnRight);
}

extern "C" GUEST_FUNC(sub_8218F680) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_8218F680)
  GarageScreenCamera(g, 0);
}

extern "C" GUEST_FUNC(sub_8218F6D8) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_8218F6D8)
  GarageScreenCamera(g, 1);
}

extern "C" GUEST_FUNC(sub_8218F1B8) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_8218F1B8)
  GarageScreenDestroy(g);
}

extern "C" GUEST_FUNC(sub_8218F730) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_8218F730)
  GarageScreenResetStand(g);
}

extern "C" GUEST_FUNC(sub_8218F7C0) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_8218F7C0)
  ctx.r3.u64 = GarageScreenReadSave();
}

// r3 the screen (r4 the mode where a handler takes it).
extern "C" GUEST_FUNC(sub_8218F980) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_8218F980)
  GarageScreenWaitForLoad(At<FrontEndScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_821903F8) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_821903F8)
  GarageScreenUnload(g, At<FrontEndScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82190460) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82190460)
  GarageScreenClose(g, At<FrontEndScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82190508) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82190508)
  GarageScreenOnPlateCancelled(At<MessageDispatcher>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82190568) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82190568)
  GarageScreenOnYes(g, At<MessageDispatcher>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_821907B8) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_821907B8)
  GarageScreenOnNo(At<MessageDispatcher>(ctx.r4.u32));
}

// r3 the mode (the page's argument).
extern "C" GUEST_FUNC(sub_82190828) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82190828)
  GarageScreenLeavePage(At<MessageDispatcher>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82191570) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82191570)
  const int32_t icons[3] = {ctx.r3.s32, ctx.r5.s32, ctx.r7.s32};
  const int32_t labels[3] = {ctx.r4.s32, ctx.r6.s32, ctx.r8.s32};
  ctx.r3.u64 = GarageScreenSetPrompts(icons, labels);
}

extern "C" GUEST_FUNC(sub_82191A08) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82191A08)
  ctx.r3.u64 = GarageScreenOnSpecSheetClosed();
}

// r3 is left as it came when the plate question is open.
// r3 is left as it came after a yes.
extern "C" GUEST_FUNC(sub_82191B50) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82191B50)
  uint32_t answer = 0;
  if (GarageScreenOnDialogDone(&answer)) {
    ctx.r3.u64 = answer;
  }
}

extern "C" GUEST_FUNC(sub_82191AE8) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82191AE8)
  uint32_t answer = 0;
  if (GarageScreenOnPlateEditorLeft(&answer)) {
    ctx.r3.u64 = answer;
  }
}

extern "C" GUEST_FUNC(sub_82191660) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82191660)
  GarageScreenSetHelpLine(g, ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_82192698) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82192698)
  GarageScreenSetUpView(g);
}

extern "C" GUEST_FUNC(sub_82190890) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82190890)
  GarageScreenSetHeader(g);
}

extern "C" GUEST_FUNC(sub_82191990) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82191990)
  GarageScreenStart(g);
}

extern "C" GUEST_FUNC(sub_82191828) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82191828)
  GarageScreenShowBusy(g);
}

extern "C" GUEST_FUNC(sub_821918B0) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_821918B0)
  GarageScreenHideBusy(g, false);
}

extern "C" GUEST_FUNC(sub_82191918) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82191918)
  GarageScreenHideBusy(g, true);
}

extern "C" GUEST_FUNC(sub_821912C0) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_821912C0)
  GarageScreenSetActionMarker(ctx.r3.s32);
}

extern "C" GUEST_FUNC(sub_82191330) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82191330)
  GarageScreenSetOptionMarker(ctx.r3.s32);
}

// r3 the car id, r4 the maker byte (whole registers, as the originals add).
extern "C" GUEST_FUNC(sub_821914E0) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_821914E0)
  GarageScreenShowCarNames(g, ctx.r3.u64, ctx.r4.u64);
}

extern "C" GUEST_FUNC(sub_82190E98) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82190E98)
  GarageScreenSetScrollArrows(ctx.r3.s32, ctx.r4.s32);
}

extern "C" GUEST_FUNC(sub_82190F30) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82190F30)
  GarageScreenSetPlateQuestion(g);
}

extern "C" GUEST_FUNC(sub_82191A50) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82191A50)
  GarageScreenOnPlateDone(g, At<MessageDispatcher>(ctx.r4.u32));
}

// r3 the copy (answered), r4 the garage, r5 the place.
extern "C" GUEST_FUNC(sub_82190380) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82190380)
  const uint32_t out = ctx.r3.u32;
  GarageScreenCopyGarageCar(g, At<SavedCar>(out), At<SaveGarage>(ctx.r4.u32), ctx.r5.u32);
  ctx.r3.u64 = out;
}

extern "C" GUEST_FUNC(sub_821916E0) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_821916E0)
  GarageScreenReloadStandCar(g);
}

extern "C" GUEST_FUNC(sub_82191778) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82191778)
  GarageScreenPutCarOnStand(g);
}

// r3 a saved car.
extern "C" GUEST_FUNC(sub_8218F420) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_8218F420)
  GarageScreenSetUpPlateEditor(g, At<SavedCar>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8218F230) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_8218F230)
  GarageScreenSetUpSpecSheet(g, At<SavedCar>(ctx.r3.u32));
}

// r3 a saved car; the value in f1 (r3 left as it came).
extern "C" GUEST_FUNC(sub_8218FF88) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_8218FF88)
  ctx.f1.f64 = double(GarageScreenCarValue(g, At<SavedCar>(ctx.r3.u32)));
}

extern "C" GUEST_FUNC(sub_821902A0) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_821902A0)
  ctx.r3.u64 = uint32_t(GarageScreenSalePrice(g, At<SavedCar>(ctx.r3.u32)));
}

extern "C" GUEST_FUNC(sub_821910E0) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_821910E0)
  GarageScreenSetSaleQuestion(g, At<SavedCar>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82191C48) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82191C48)
  GarageScreenCarListPage(g);
}

// r3 the mode.
extern "C" GUEST_FUNC(sub_82191D78) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82191D78)
  GarageScreenActionsPage(g, At<MessageDispatcher>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8218F9F0) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_8218F9F0)
  GarageScreenViewPage(g);
}

extern "C" GUEST_FUNC(sub_8218FC40) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_8218FC40)
  GarageScreenViewOptionsPage(g);
}

extern "C" GUEST_FUNC(sub_82190FE0) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82190FE0)
  GarageScreenSetUseQuestion(g, At<SavedCar>(ctx.r3.u32));
}

// The transitions: r3 their started word; the answer in r3.
extern "C" GUEST_FUNC(sub_82190970) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82190970)
  ctx.r3.u64 = GarageScreenTransition1(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82193100) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82193100)
  ctx.r3.u64 = GarageScreenTransition10(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82190CE8) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82190CE8)
  ctx.r3.u64 = GarageScreenTransition16(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_8218F868) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_8218F868)
  GarageScreenCreate(g, At<FrontEndScreen>(ctx.r3.u32));
}

// r3 the row's group, r4 a saved car.
extern "C" GUEST_FUNC(sub_82190D90) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82190D90)
  GarageScreenSetCarRow(g, At<MovieGroup>(ctx.r3.u32), At<SavedCar>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_821928A8) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_821928A8)
  GarageScreenFillRows(g);
}

extern "C" GUEST_FUNC(sub_821913A8) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_821913A8)
  ShowSpecTexts(g, Movie(), At<DealerSpecTexts>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82192960) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82192960)
  GarageScreenShowCarSpecs(g, At<SavedCar>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82190A30) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82190A30)
  ctx.r3.u64 = GarageScreenTransition3(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82190B08) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82190B08)
  ctx.r3.u64 = GarageScreenTransition5(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82193D40) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82193D40)
  ctx.r3.u64 = GarageScreenTransition17(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82193A00) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82193A00)
  ctx.r3.u64 = GarageScreenTransition8(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82192FE0) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82192FE0)
  ctx.r3.u64 = GarageScreenTransition9(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82193AE0) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82193AE0)
  ctx.r3.u64 = GarageScreenTransition11(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82193C00) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82193C00)
  ctx.r3.u64 = GarageScreenTransition15(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_821931B0) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_821931B0)
  ctx.r3.u64 = GarageScreenTransition12(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82190BE0) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82190BE0)
  ctx.r3.u64 = GarageScreenTransition13(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82193770) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82193770)
  ctx.r3.u64 = GarageScreenTransition0(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_821926F0) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_821926F0)
  GarageScreenSetUpOptions(g);
}

extern "C" GUEST_FUNC(sub_82193290) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82193290)
  GarageScreenSetUpLists(g);
}

extern "C" GUEST_FUNC(sub_821934A0) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_821934A0)
  GarageScreenSetUpActions(g);
}

extern "C" GUEST_FUNC(sub_821938E0) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_821938E0)
  ctx.r3.u64 = GarageScreenTransition4(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82192250) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82192250)
  ctx.r3.u64 = GarageScreenTransition6(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82192480) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82192480)
  ctx.r3.u64 = GarageScreenTransition14(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

// r4 the mode.
extern "C" GUEST_FUNC(sub_82192A78) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82192A78)
  GarageScreenUpdatePage(g, At<MessageDispatcher>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82192B00) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82192B00)
  ctx.r3.u64 = GarageScreenTransition2(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82192D78) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82192D78)
  ctx.r3.u64 = GarageScreenTransition7(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82193E00) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_82193E00)
  GarageScreenUpdate(g);
}

// r3 the screen.
extern "C" GUEST_FUNC(sub_821940F0) {
  SBX_GARAGE_SCREEN_FALLBACK(sub_821940F0)
  GarageScreenInitStates(g, At<FrontEndScreen>(ctx.r3.u32));
}
