// The type 8 front-end mode: the mode's slots, its first
// screen (Type8Screen0: the menu over the stand with both players' cars) and
// its dialog (Type8Dialog: the quit question and the notice).

#include "game/car_registry.h"
#include "game/car_screens.h"
#include "game/memory.h"
#include "game/menu_sounds.h"
#include "game/race_screens.h"
#include "game/strings.h"
#include "game/race_screens.h"
#include "game/type67_screens.h"
#include "game/type8_mode.h"

#include "base/settings.h"
#include "game/car_makers.h"
#include "game/car_spec.h"
#include "game/front_end_movies.h"
#include "game/garage_stage.h"
#include "game/mode_tick.h"
#include "game/race_setup.h"
#include "game/race_states.h"
#include "game/save_data.h"
#include "game/screen_constructors.h"
#include "game/sound_layer.h"
#include "game/stand_models.h"
#include "game/type67_modes.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "game/xact.h"
#include "hooks/parking_area_wheels.h"
#include "renderer/buffers.h"
#include "subtick/game_messages.h"

#include <cstring>


namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;


// ---- Shared

constexpr uint32_t kStringTable = 0x826B5914;
constexpr uint32_t kType8Strings = 3;
constexpr uint32_t kSoundManager = 0x826B5960;
constexpr uint32_t kModeBefore = 0x825F3268;     // The mode type before this one (1 the race).
constexpr uint32_t kAskingPlayer = 0x8280DE7C;   // The dialog's asking player.
constexpr uint32_t kQuitToFrontEnd = 0x8262644C;  // Set when the mode is left for the front end.
constexpr uint32_t kPadBlocked = 0x826B7420;     // Two words: the pad isn't read.
constexpr int32_t kFadeInPasses = 5;    // [0x82001BE4]
constexpr int32_t kFadeOutPasses = 15;  // [0x82001BE8]

// The sound manager's slot 6: (bank*) nonzero while the bank is busy loading.
constexpr uint32_t kSoundBankBusySlot = 6;

GarageCar* GarageCarOf(uint32_t player) { return Element<GarageCar>(kGarageCars, player); }
// The car record a garage car starts with.
Car* GarageCarRecord(GarageCar* car) { return reinterpret_cast<Car*>(car->car); }

// The stand's stage holders: [kStandScreens]'s words, stage 1 and 2 the
// players'.
GarageStageHolder* StageHolder(uint32_t index) {
  StandScreens* screens = At<StandScreens>(*At<u32_be>(kStandScreens));
  return Element<ptr<GarageStageHolder>>(AddressOf(&screens->holder), index)->get();
}

u32_be* SoundManager() { return At<u32_be>(*At<u32_be>(kSoundManager)); }

void Dispatch(Guest& g, MessageDispatcher* dispatcher) {
  subtick::DispatchGameMessages(g, AddressOf(dispatcher));  // GameMessages::Dispatch
}

// The mode's next-mode delegate set to one of its steps.
void SetModeStep(Mode* mode, uint32_t step) {
  mode->member_vtable = ModeDelegate::kVtable;
  mode->delegate_object = AddressOf(mode);
  mode->delegate_function = step;
  mode->delegate_adjustment = 0;
  mode->member = AddressOf(&mode->member_vtable);
}

void ClearNext(NextMode* next) {
  next->mode = 0;
  next->change = 0;
}

// The answer TearDown hands back once the stand is down.
NextMode* LeavingTo(ModeType8* mode) {
  return reinterpret_cast<NextMode*>(&mode->member.unknown_86912);
}

// Stops one of the music's cues when it's playing.
void StopCueIfPlaying(Guest& g, guest::StackFrame& frame, uint32_t offset, uint32_t bank,
                      uint32_t cue) {
  u32_be* words = At<u32_be>(frame.Local(offset));
  words[0] = cue;
  words[1] = bank;
  if ((g.CallVirtual(SoundManager(), AudioManagerSlots::kIsCuePlaying, &words[1], &words[0]) &
       0xFF) != 0) {
    words[2] = cue;
    words[3] = bank;
    g.CallVirtual(SoundManager(), AudioManagerSlots::kStopCue, &words[3], &words[2]);
  }
}

// The first screen and the dialog's UI movies.
constexpr uint32_t kScreen0Movie = 24;
constexpr uint32_t kScreen0Asset = 22582;
constexpr uint32_t kQuestionMovie = 16;
constexpr uint32_t kNoticeMovie = 19;
constexpr uint32_t kDialogMovies[] = {16, 17, 18, 19, 20};
constexpr uint32_t kDialogAssets[] = {22558, 22559, 22560, 22561, 22586};

// The messages the mode's screens post.
struct Type8Message {
  static constexpr uint32_t kTick = 0;
  static constexpr uint32_t kDraw = 1;
  static constexpr uint32_t kLoaded = 2;  // The panel screen's: the car pick opens first.
  static constexpr uint32_t kLeave = 4;
  static constexpr uint32_t kAsk = 7;  // The dialog's question.
  static constexpr uint32_t kYes = 9;
  static constexpr uint32_t kNo = 10;
  static constexpr uint32_t kNoticeClosed = 11;
  static constexpr uint32_t kBack = 12;
  static constexpr uint32_t kDialogClosed = 13;
  static constexpr uint32_t kColorList = 16;
  static constexpr uint32_t kList = 14;
  static constexpr uint32_t kCarPick = 19;
  static constexpr uint32_t kOptions = 21;
  static constexpr uint32_t kSaveCancel = 30;  // SaveScreen::Cancel.
};

// The screens' states.
struct Type8State {
  static constexpr uint32_t kOpenMovie = 1;
  static constexpr uint32_t kShow = 4;
  static constexpr uint32_t kDone = 6;  // The first screen's quit.
  static constexpr uint32_t kWaiting = 9;
  static constexpr uint32_t kRacePicked = 11;  // A list screen's race picked.
};

// ---- ModeType8's member

ListScreen* ListScreenOf(ModeType8Member* member) {
  return reinterpret_cast<ListScreen*>(member->unknown_19544);
}
ListScreen* ColorListScreenOf(ModeType8Member* member) {
  return reinterpret_cast<ListScreen*>(member->unknown_30912);
}
MachineScreen* PanelScreenOf(ModeType8Member* member) {
  return reinterpret_cast<MachineScreen*>(member->unknown_42740);
}
FrontEndScreen* ScreenOf(ScreenMachine* machine) {
  return reinterpret_cast<FrontEndScreen*>(machine);
}

// ---- Type8Screen0

// The step and page tables Update and Draw build on their first call.
constexpr uint32_t kScreen0Steps = 0x8280DE80;
constexpr uint32_t kScreen0StepsGuard = 0x8280DEA0;
constexpr uint32_t kScreen0Pages = 0x8280DEA4;
constexpr uint32_t kScreen0PagesGuard = 0x8280DEC4;
// Each player's stage: its index among the stand's holders, the car's flag
// word and the stage's command (writable: {1, 1, 56}, {2, 0x80, 57}).
struct StandStage {
  u32_be holder;
  u32_be car_flags;
  u32_be command;
};
constexpr uint32_t kStandStages = 0x82626F38;

enum Screen0Page : int32_t { kMenuPage = 0, kConfirmPage = 1, kEmptyPage = 2, kChosenPage = 3 };
enum Screen0Step : int32_t { kOpeningStep = 0, kItemStep = 1, kCursorStep = 2, kFadeOutStep = 3 };
constexpr uint32_t kQuitItem = 4;

UiMovie* Screen0Movie() { return FindMovie(kScreen0Movie); }

void BuildTable(uint32_t guard, uint32_t table, const uint32_t (&functions)[4]) {
  u32_be* bits = At<u32_be>(guard);
  if ((*bits & 1) != 0) {
    return;
  }
  *bits = *bits | 1;
  for (uint32_t i = 0; i < 4; i++) {
    MemberFunction* entry = Element<MemberFunction>(table, i);
    entry->function = functions[i];
    entry->adjustment = 0;
  }
}

uint32_t MenuSelection(Guest& g, MenuList* menu) {
  return game::MenuListSelection(menu);  // MenuList::Selection
}

void HideNode(Guest& g, UiMovie* movie, int32_t scene, int32_t child) {
  UiMovieHideNode(movie, scene, child);  // UiMovie::HideNode
}
void ShowNode(Guest& g, UiMovie* movie, int32_t scene, int32_t child) {
  UiMovieShowNode(movie, scene, child);  // UiMovie::ShowNode
}
void SetNodeTexture(Guest& g, UiMovie* movie, int32_t scene, int32_t child, uint32_t entry) {
  UiMovieSetNodeTexture(movie, scene, child, entry);  // UiMovie::SetNodeTexture
}
void PlayNamedOnce(Guest& g, UiMovie* movie, int32_t named) { PlayNamed(g, movie, named); }
void PlayNamedLooped(Guest& g, UiMovie* movie, int32_t named) {
  PlayNamed(g, movie, named, 1);
  LoopNamed(movie, named);
}
uint32_t RunScreenMovie(Guest& g, UiMovie* movie) {
  return UiMovieRun(g, movie, 0u);
}

// Type8Screen0::Type8Screen0 (sub_8223B680)
void ConstructScreen0(Guest& g, Type8Screen0* screen) {
  ConstructScreenMachine(g, reinterpret_cast<ScreenMachine*>(&screen->screen));
  screen->vtable = Type8Screen0::kVtable;
  screen->menu.enabled = 0;
  screen->menu.unknown_60 = 0;
  for (Type8StandBlock& block : screen->stand) {
    block.shown = 0;
    block.move_animation = -1;
    block.shown_animation = -1;
    block.hidden_animation = -1;
    block.model_made = 0;
  }
  screen->stand[0].hidden_animation = 45;
  screen->stand[0].shown_animation = 44;
  screen->stand[0].move_animation = 46;
  screen->menu_active = 1;
  screen->stand[1].hidden_animation = 48;
  screen->stand[1].shown_animation = 47;
  screen->stand[1].move_animation = 49;
}

// Type8Screen0::~Type8Screen0 (sub_8223A290)
void DestroyScreen0(Guest& g, Type8Screen0* screen) {
  screen->vtable = Type8Screen0::kVtable;
  game::ReleaseMenuList(g, &screen->menu);  // MenuList::Release
}

// Type8Screen0::OpenMovie (sub_822398C0)
uint32_t OpenScreen0Movie(Guest& g) {
  return UiMoviesOpen(g, kScreen0Movie, kScreen0Asset);
}

// Type8Screen0::Suspend (sub_822398D0)
void SuspendScreen0(Guest& g, Type8Screen0* screen) {
  if (screen->screen.deletes_movie != 0) {
    DeleteMovie(g, kScreen0Movie);
    screen->screen.movie_loaded = 0;
  }
}

// Type8Screen0::ConfirmPage (sub_82239950): waits on the quit question.
void Screen0ConfirmPage(Type8Screen0* screen) {
  ScreenPages& pages = screen->pages;
  const uint32_t answer = uint32_t(int32_t(screen->answer));
  if (answer == 1) {
    StartTransition(&pages, kFadeOutStep, kNoPage, kChosenPage);
  } else if (answer == 0 || answer == 2) {
    // Back to the menu at once.
    if (pages.page != kMenuPage) {
      pages.unknown_8 = int32_t(pages.page);
    }
    pages.pending = kNoPage;
    pages.page = kMenuPage;
    pages.pending_after = kNoPage;
    screen->answer = -1;
  }
}

// Type8Screen0::OnEnter (sub_822399C0)
void EnterScreen0(Guest& g, Type8Screen0* screen) {
  screen->answer = -1;
  screen->menu_active = 1;
  screen->pages.next = 0;
  screen->pages.page = kMenuPage;
  screen->pages.unknown_8 = 0;
  screen->pages.unknown_20 = -1;
  screen->pages.pending = kNoPage;
  screen->pages.unknown_24 = 0;
  InitMenuList(g, &screen->menu, 5, 5, 1);
  game::MenuListSetSelection(&screen->menu, 0u);  // MenuList::SetSelection
  screen->screen.machine.state =
      screen->screen.open_at_start != 0 ? Type8State::kOpenMovie : Type8State::kWaiting;
}

// Type8Screen0::WaitForMovie (sub_82239A68)
void WaitForScreen0Movie(Type8Screen0* screen) {
  if (screen->screen.movie_loaded != 0 || !MovieLoaded(kScreen0Movie)) {
    return;
  }
  screen->screen.movie_loaded = 1;
  screen->screen.machine.state =
      *At<u32_be>(kModeBefore) == ModeTypes::kRace ? Type8State::kShow : Type8State::kWaiting;
}

// Type8Screen0::SetTexts: the menu's five labels.
void SetScreen0Texts(Guest& g) {
  constexpr uint32_t kLabels[] = {121, 122, 110, 113, 114};
  UiMovie* movie = Screen0Movie();
  ResetPose(g, movie);
  for (uint32_t i = 0; i < 5; i++) {
    SetSceneText(g, movie, 0, 5 + i, kLabels[i]);
  }
  for (uint32_t i = 0; i < 5; i++) {
    UiMovieFinishNamed(g, movie, int32_t(2 + i));
  }
}

// Type8Screen0::UpdateStand: each player's stage model, made one a call, and
// the stage's animations once it's ready.
void UpdateScreen0Stand(Guest& g, Type8Screen0* screen) {
  guest::StackFrame frame(g.ctx, 4096);  // The car is built at +96.
  UiMovie* movie = Screen0Movie();
  bool reloaded = false;
  for (uint32_t player = 0; player < 2; player++) {
    const StandStage* stage = Element<StandStage>(kStandStages, player);
    Type8StandBlock& block = screen->stand[player];
    GarageStageHolder* holder = StageHolder(stage->holder);
    if (block.model_made != 0 || reloaded) {
      continue;
    }
    GarageCar* garage = GarageCarOf(player);
    const uint32_t model = CarModelBlock(uint32_t(GarageCarRecord(garage)->car_id));  // CarMakers::ModelOf
    const uint32_t made = GarageStageReloadModel(g, holder, model);  // GarageStage::ReloadModel
    reloaded = true;
    block.model_made = made;
    if (made == 0) {
      continue;
    }
    Car* car = At<Car>(frame.Local(96));
    race_setup::InitCar(g, car);
    renderer::Memcpy(g, AddressOf(car), AddressOf(garage), 1880u);  // memcpy
    car->unknown_3888 = car->unknown_3888 | stage->car_flags;
    RefreshCar(g, *car);
    GarageStageSetPlates(StageHolder(stage->holder), uint32_t(garage->from_garage));
    GarageStageSetCar(g, StageHolder(stage->holder), AddressOf(car), int32_t(int16_t(uint16_t(GarageCarRecord(garage)->unknown_0))));
  }
  for (uint32_t player = 0; player < 2; player++) {
    const StandStage* stage = Element<StandStage>(kStandStages, player);
    Type8StandBlock& block = screen->stand[player];
    GarageStageHolder* holder = StageHolder(stage->holder);
    uint32_t draw = 0;
    if (GarageStageIsBusy(g, holder) == 0 && !reloaded) {  // GarageStage::IsReady
      if (block.shown != 0) {
        UiMovieFinishNamed(g, movie, block.shown_animation);
        UiMovieFinishNamed(g, movie, block.move_animation);
        PlayNamedOnce(g, movie, block.move_animation);
        block.shown = 0;
      }
      holder->stage->reflection = 0;
      GarageStageCommand(g, holder, uint32_t(stage->command));  // GarageStage::Command
      draw = 1;
    } else if (block.shown == 0) {
      UiMovieFinishNamed(g, movie, block.hidden_animation);
      PlayNamedOnce(g, movie, block.hidden_animation);
      UiMovieFinishNamed(g, movie, block.shown_animation);
      PlayNamedOnce(g, movie, block.shown_animation);
      LoopNamed(movie, block.shown_animation);
      block.shown = 1;
    }
    GarageStageSetDrawWord(g, holder, draw);  // GarageStage::SetDrawWord
  }
  GarageStagesDrawAll(g);  // GarageStages::DrawAll
}

// Type8Screen0::Leave (sub_82239DD8)
void LeaveScreen0(Guest& g, MessageDispatcher* dispatcher) {
  UiMovie* movie = Screen0Movie();
  if (movie != nullptr) {
    FinishMovie(g, movie);
    DeleteMovie(g, kScreen0Movie);
  }
  QueueMessage(dispatcher, Type8Message::kLeave);
}

// Type8Screen0::FadeOutStep (sub_82239E80): the screen faded out before the
// item chosen opens.
uint32_t Screen0FadeOutStep(Guest& g, Type8Screen0* screen) {
  UiMovie* movie = Screen0Movie();
  if (screen->menu_active == 0) {
    RunScreenMovie(g, movie);
    return 0;
  }
  if (screen->pages.unknown_24 == 0) {
    ScreenFadesFadeOut(kFadeOutPasses, 0, 0, 0, 0);
    screen->pages.unknown_24 = 1;
  }
  RunScreenMovie(g, movie);
  const bool done = FadesDone();
  if (done) {
    FinishMovie(g, movie);
  }
  return done ? 1 : 0;
}

// Type8Screen0::ItemStep (sub_82239F58): the item under the cursor looped.
uint32_t Screen0ItemStep(Guest& g, Type8Screen0* screen) {
  UiMovie* movie = Screen0Movie();
  if (screen->pages.unknown_24 == 0) {
    const int32_t item = int32_t(MenuSelection(g, &screen->menu) + 2);
    UiMovieFinishNamed(g, movie, item);
    PlayNamedLooped(g, movie, item);
    screen->pages.unknown_24 = 1;
  }
  RunScreenMovie(g, movie);
  return 1;
}

// Type8Screen0::CarCard (sub_82239FF8): a player's car's maker and names.
void SetScreen0CarCard(Guest& g, uint32_t player, uint32_t model, uint32_t maker) {
  constexpr int32_t kCards[] = {16, 14};
  UiMovie* movie = Screen0Movie();
  MovieNode* card = UiMovieFindNode(movie, -1, kCards[player]);
  MovieGroup* group = reinterpret_cast<MovieGroup*>(card);
  UiMovieSetNodeText(g, movie, Child(group, 6), maker + 1935);
  UiMovieSetNodeText(g, movie, Child(group, 10), CarString(CarText::kMaker, int32_t(uint32_t(model))));
  UiMovieSetNodeText(g, movie, Child(group, 8), CarString(CarText::kName, int32_t(uint32_t(model))));
}

// Type8Screen0::ShowPage (sub_8223A0B0): the menu's frame (scene 6), its
// arrows (with_arrows) and the question's frame (with_question).
void ShowScreen0Page(Guest& g, bool with_arrows, bool with_question) {
  constexpr int32_t kFrame = 6;
  UiMovie* movie = Screen0Movie();
  if (!with_arrows && !with_question) {
    HideNode(g, movie, -1, kFrame);
  } else {
    ShowNode(g, movie, -1, kFrame);
  }
  if (with_arrows) {
    ShowNode(g, movie, kFrame, 4);
    ShowNode(g, movie, kFrame, 5);
    SetNodeTexture(g, movie, kFrame, 4, 0);
    SetNodeTexture(g, movie, kFrame, 5, 0);
  } else {
    HideNode(g, movie, kFrame, 4);
    HideNode(g, movie, kFrame, 5);
  }
  if (with_question) {
    ShowNode(g, movie, kFrame, 6);
    ShowNode(g, movie, kFrame, 7);
    SetNodeTexture(g, movie, kFrame, 6, 1);
    SetNodeTexture(g, movie, kFrame, 7, 1);
  } else {
    HideNode(g, movie, kFrame, 6);
    HideNode(g, movie, kFrame, 7);
  }
  HideNode(g, movie, kFrame, 8);
  HideNode(g, movie, kFrame, 9);
}

// Type8Screen0::PlaceCursor (sub_8223A218)
void PlaceScreen0Cursor(int32_t item) {
  SetNodeY(Screen0Movie(), 0, 0, float(int32_t(item * 40)));
}

// Type8Screen0::Show (sub_8223A2A8)
void ShowScreen0(Guest& g, Type8Screen0* screen) {
  SetScreen0Texts(g);
  StartTransition(&screen->pages, kOpeningStep, kItemStep, kMenuPage);
  UiMovie* movie = Screen0Movie();
  for (Type8StandBlock& block : screen->stand) {
    block.model_made = 0;
    block.shown = 0;
    UiMovieFinishNamed(g, movie, block.hidden_animation);
    UiMovieFinishNamed(g, movie, block.shown_animation);
    UiMovieFinishNamed(g, movie, block.move_animation);
  }
  for (uint32_t player = 0; player < 2; player++) {
    const uint32_t car_id = GarageCarRecord(GarageCarOf(player))->car_id;
    const CarSpec* spec = CarSpecOf(car_id);
    SetScreen0CarCard(g, player, GarageCarRecord(GarageCarOf(player))->car_id,
                      spec->block2.unknown_129);
  }
  // The menu music: bank 1's cue 0 stopped, cue 2 started unless playing.
  guest::StackFrame frame(g.ctx, 176);
  StopCueIfPlaying(g, frame, 84, 1, 0);
  u32_be* words = At<u32_be>(frame.Local(100));
  words[0] = 2;
  words[1] = 1;
  if ((g.CallVirtual(SoundManager(), AudioManagerSlots::kIsCuePlaying, &words[1], &words[0]) &
       0xFF) == 0) {
    u32_be* cue = At<u32_be>(frame.Local(80));
    u32_be* bank = At<u32_be>(frame.Local(108));
    *cue = 2;
    *bank = 1;
    PlaySoundCue(g, bank, cue);  // MenuMusic::Play
  }
}

// Type8Screen0::OnDialogClosed (sub_8223A428)
void Screen0DialogClosed(Guest& g, Type8Screen0* screen) {
  screen->menu_active = 1;
  if (screen->answer != 1) {
    ShowScreen0Page(g, true, false);
  }
}

// Type8Screen0::ChosenPage (sub_8223A450): the item's screen opened, or the
// mode left.
void Screen0ChosenPage(Guest& g, Type8Screen0* screen, MessageDispatcher* dispatcher) {
  constexpr uint32_t kItemMessages[] = {Type8Message::kColorList, Type8Message::kList,
                                        Type8Message::kCarPick, Type8Message::kOptions};
  const uint32_t item = MenuSelection(g, &screen->menu);
  if (item >= kQuitItem) {
    ShowScreen0Page(g, false, false);
    screen->screen.machine.state = Type8State::kDone;
    return;
  }
  screen->screen.machine.state = Type8State::kWaiting;
  QueueMessage(dispatcher, kItemMessages[item]);
}

// Type8Screen0::OpeningStep (sub_8223A530)
uint32_t Screen0OpeningStep(Guest& g, Type8Screen0* screen) {
  UiMovie* movie = Screen0Movie();
  if (screen->pages.unknown_24 == 0) {
    PlayNamedOnce(g, movie, 55);
    if (UiMovieIsNamedActive(movie, 39) == 0) {  // UiMovie::IsNamedActive
      PlayNamedLooped(g, movie, 39);
    }
    const uint32_t item = MenuSelection(g, &screen->menu);
    UiMovieFinishNamed(g, movie, 2);
    UiMovieFinishNamed(g, movie, 12);
    UiMovieFinishNamed(g, movie, 13);
    PlaceScreen0Cursor(int32_t(item));
    ShowScreen0Page(g, true, false);
    ScreenFadesFadeIn(kFadeInPasses, 0, 0, 0, 0);
    screen->pages.unknown_24 = 1;
  }
  const uint32_t running = RunScreenMovie(g, movie);
  const bool done = running == 0 && FadesDone();
  if (done) {
    UiMovieFinishNamed(g, movie, 43);
    PlayNamedLooped(g, movie, 43);
  }
  return done ? 1 : 0;
}

// Type8Screen0::CursorStep (sub_8223A6C0): the cursor moved.
uint32_t Screen0CursorStep(Guest& g, Type8Screen0* screen) {
  UiMovie* movie = Screen0Movie();
  if (screen->pages.unknown_24 == 0) {
    const uint32_t item = MenuSelection(g, &screen->menu);
    const uint32_t previous =
        MenuListPreviousSelection(&screen->menu);  // MenuList::PreviousSelection
    const int32_t moved = int32_t(item - previous);
    UiMovieFinishNamed(g, movie, int32_t(previous + 2));
    UiMovieFinishNamed(g, movie, 12);
    UiMovieFinishNamed(g, movie, 13);
    if (moved == 1 || moved == -1) {
      const int32_t animation = moved > 0 ? 13 : 12;
      UiMovieFinishNamed(g, movie, animation);
      PlayNamedOnce(g, movie, animation);
    } else {
      PlaceScreen0Cursor(int32_t(item));
    }
    screen->pages.unknown_24 = 1;
  }
  RunScreenMovie(g, movie);
  return 1;
}

// Type8Screen0::Confirm (sub_8223A7C0): asks whether to quit.
void AskQuit(Guest& g, Type8Screen0* screen, MessageDispatcher* dispatcher) {
  UiMovie* movie = FindMovie(kQuestionMovie);
  SetSceneText(g, movie, -1, 0, 27);
  SetSceneText(g, movie, 1, 3, 2);
  SetSceneText(g, movie, 1, 4, 3);
  movie->cursor = 1;  // On no.
  *At<u32_be>(kAskingPlayer) = 0;
  QueueMessage(dispatcher, Type8Message::kAsk);
  screen->answer = -1;
  screen->menu_active = 0;
  ShowScreen0Page(g, true, true);
}

// Type8Screen0::Update (sub_8223A918)
void UpdateScreen0(Guest& g, Type8Screen0* screen) {
  BuildTable(kScreen0StepsGuard, kScreen0Steps,
             {0x8223A530, 0x82239F58, 0x8223A6C0, 0x82239E80});
  UiMovie* movie = Screen0Movie();
  ScreenPages& pages = screen->pages;
  if (pages.pending == kNoPage) {
    RunScreenMovie(g, movie);
  } else {
    const MemberFunction* step = Element<MemberFunction>(kScreen0Steps, uint32_t(pages.pending));
    if (g.CallAddress(step->function, AddressOf(screen) + step->adjustment) != 0) {
      FinishTransition(&pages);
    }
  }
  UpdateScreen0Stand(g, screen);
}

// Type8Screen0::MenuPage (sub_8223AA48)
void Screen0MenuPage(Guest& g, Type8Screen0* screen, MessageDispatcher* dispatcher) {
  if (screen->menu_active == 0) {
    return;
  }
  MenuList* menu = &screen->menu;
  ScreenPages& pages = screen->pages;
  game::MenuListUpdate(g, menu);
  bool moved = false;
  if (game::MenuListAccepted(g, menu)) {
    PlayMenuSound(g, 0);
    if (MenuSelection(g, menu) >= kQuitItem) {
      AskQuit(g, screen, dispatcher);
      if (pages.page != kConfirmPage) {
        pages.unknown_8 = int32_t(pages.page);
      }
      pages.pending_after = kNoPage;
      pages.page = kConfirmPage;
      pages.pending = kNoPage;
    } else {
      StartTransition(&pages, kFadeOutStep, kNoPage, kChosenPage);
    }
  } else if (game::MenuListCancelled(g, menu)) {
    PlayMenuSound(g, 2);
    if (MenuSelection(g, menu) != kQuitItem) {
      game::MenuListSetSelection(menu, kQuitItem);  // MenuList::SetSelection
      StartTransition(&pages, kCursorStep, kItemStep, kMenuPage);
    }
  } else if (menu->unknown_24[0] != 0) {  // The cursor moved.
    PlayMenuSound(g, 4);
    moved = true;
    StartTransition(&pages, kCursorStep, kItemStep, kMenuPage);
  }
  UiMovie* movie = Screen0Movie();
  SetSceneText(g, movie, 5, 0, MenuSelection(g, menu) + 915);  // The item's help line.
  UiMovieScrollText(g, movie, 5, 0, 1u);
  if (moved) {
    UiMovieRestartTextScroll(g, movie, 5, 0);  // UiMovie::RestartScroll
  }
}

// Type8Screen0::Draw (sub_8223AC18)
void DrawScreen0(Guest& g, Type8Screen0* screen, MessageDispatcher* dispatcher) {
  BuildTable(kScreen0PagesGuard, kScreen0Pages,
             {0x8223AA48, 0x82239950, 0x821611F0, 0x8223A450});
  const int32_t page = screen->pages.page;
  if (page == kNoPage) {
    return;
  }
  const MemberFunction* entry = Element<MemberFunction>(kScreen0Pages, uint32_t(page));
  g.CallAddress(entry->function, AddressOf(screen) + entry->adjustment, dispatcher);
}

// ---- Type8Dialog

enum DialogPage : int32_t { kQuestionPage = 0, kNoticePage = 1 };
enum DialogStep : int32_t {
  kOpenQuestion = 0,
  kCloseQuestion = 1,
  kOpenNotice = 2,
  kCloseNotice = 3,
  kMoveCursor = 4
};

// Type8Dialog::OpenMovies (sub_822387F8)
void OpenDialogMovies(Guest& g) {
  for (size_t i = 0; i < std::size(kDialogMovies); i++) {
    UiMoviesOpen(g, kDialogMovies[i], kDialogAssets[i]);
  }
}

// Type8Dialog::OnEnter (sub_82238850)
void EnterDialog(Type8Dialog* dialog) {
  dialog->screen.movie_loaded = 0;
  ScreenPages& pages = dialog->pages;
  pages.next = 0;
  pages.page = 0;
  pages.unknown_8 = 0;
  pages.unknown_20 = -1;
  pages.pending = kNoPage;
  pages.unknown_24 = 0;
  MenuCursor& cursor = dialog->cursor;
  cursor.first_row = 0;
  cursor.last_row = 1;
  cursor.wraps = 1;
  cursor.row = 0;
  cursor.previous_row = 0;
  cursor.moved = 0;
  cursor.wrapped = 0;
  cursor.unknown_48 = 0;
  cursor.unknown_52 = 0;
  cursor.side = 0;
  cursor.player = 0;
  cursor.up_down_locked = 0;
  cursor.left_right_step_rows = 0;
  cursor.shoulders_step_rows = 0;
  dialog->shown = 0;
  dialog->queued_state = Type8Dialog::kNoState;
  dialog->movie = 0;
  dialog->reopen = 0;
  dialog->screen.machine.state =
      dialog->screen.open_at_start != 0 ? Type8State::kOpenMovie : Type8State::kWaiting;
}

// Type8Dialog::OpenNotice (sub_822388E8)
void OpenDialogNotice(Type8Dialog* dialog) {
  dialog->movie = kNoticeMovie;
  ScreenPages& pages = dialog->pages;
  pages.next = kNoticePage;
  pages.page = kNoticePage;
  pages.unknown_8 = kNoticePage;
  pages.unknown_20 = -1;
  pages.pending = kNoPage;
  pages.unknown_24 = 0;
  if (dialog->screen.movie_loaded == 0) {
    dialog->screen.machine.state = Type8State::kOpenMovie;
    return;
  }
  StartTransition(&pages, kOpenNotice, kNoPage, kNoticePage);
  dialog->screen.machine.state = Type8State::kShow;
}

// The question shown again: its cursor where the asker left it.
void OpenDialogQuestion(Guest& g, Type8Dialog* dialog, bool set_player) {
  dialog->movie = kQuestionMovie;
  UiMovie* movie = FindMovie(kQuestionMovie);
  ResetPose(g, movie);
  if (set_player) {
    dialog->cursor.player = *At<u32_be>(kAskingPlayer);
  }
  dialog->cursor.previous_row = int32_t(dialog->cursor.row);
  dialog->cursor.row = int32_t(movie->cursor);
  ScreenPages& pages = dialog->pages;
  pages.next = kQuestionPage;
  pages.page = kQuestionPage;
  pages.unknown_8 = kQuestionPage;
  pages.unknown_20 = -1;
  pages.pending = kNoPage;
  pages.unknown_24 = 0;
  if (dialog->screen.movie_loaded == 0) {
    dialog->screen.machine.state = Type8State::kOpenMovie;
    return;
  }
  StartTransition(&pages, kOpenQuestion, kNoPage, kQuestionPage);
  dialog->screen.machine.state = Type8State::kShow;
}

// Type8Dialog::DrawWaiting (sub_82238A38): a reopen queued while waiting.
void DialogDrawWaiting(Guest& g, Type8Dialog* dialog) {
  if (dialog->reopen == 0) {
    return;
  }
  dialog->reopen = 0;
  OpenDialogQuestion(g, dialog, false);
}

// Type8Dialog::ConfirmPage (sub_82238BA0)
void DialogQuestionPage(Guest& g, Type8Dialog* dialog, MessageDispatcher* dispatcher) {
  MenuCursor* cursor = &dialog->cursor;
  MenuCursorUpdate(g, cursor);
  if (MenuCursorPressed(g, cursor, kMenuAccept)) {
    PlayMenuSound(g, 0);
    StartTransition(&dialog->pages, kCloseQuestion, kNoPage, kQuestionPage);
    QueueMessage(dispatcher, cursor->row != 0 ? Type8Message::kNo : Type8Message::kYes);
  } else if (MenuCursorPressed(g, cursor, kMenuCancel)) {
    PlayMenuSound(g, 2);
    StartTransition(&dialog->pages, kCloseQuestion, kNoPage, kQuestionPage);
    QueueMessage(dispatcher, Type8Message::kBack);
  } else if (cursor->moved != 0) {
    PlayMenuSound(g, 4);
    StartTransition(&dialog->pages, kMoveCursor, kNoPage, kQuestionPage);
  }
}

// Type8Dialog::NoticePage (sub_82238D40)
void DialogNoticePage(Guest& g, Type8Dialog* dialog, MessageDispatcher* dispatcher) {
  MenuCursor* cursor = &dialog->cursor;
  MenuCursorUpdate(g, cursor);
  if (!MenuCursorPressed(g, cursor, kMenuAccept) && !MenuCursorPressed(g, cursor, kMenuCancel)) {
    return;
  }
  PlayMenuSound(g, MenuCursorPressed(g, cursor, kMenuAccept) ? 0 : 2);
  StartTransition(&dialog->pages, kCloseNotice, kNoPage, kNoticePage);
  QueueMessage(dispatcher, Type8Message::kNoticeClosed);
}

// Type8Dialog::OpenConfirmStep (sub_82238E28)
uint32_t DialogOpenQuestionStep(Guest& g, Type8Dialog* dialog) {
  constexpr int32_t kCursorAnimations[] = {1, 2};  // Yes, no.
  UiMovie* movie = FindMovie(kQuestionMovie);
  if (dialog->pages.unknown_24 == 0) {
    PlayMenuSound(g, 5);
    PlayNamedOnce(g, movie, 5);
    dialog->pages.unknown_24 = 1;
  }
  const bool done = RunScreenMovie(g, movie) == 0;
  if (done) {
    ResetPose(g, movie);
    PlayNamed(g, movie, kCursorAnimations[dialog->cursor.row], 1);
    LoopLastStarted(g, movie);
  }
  return done ? 1 : 0;
}

// Type8Dialog::Draw (sub_82238F90)
void DrawDialog(Guest& g, Type8Dialog* dialog, MessageDispatcher* dispatcher) {
  switch (int32_t(dialog->pages.page)) {
    case kQuestionPage:
      DialogQuestionPage(g, dialog, dispatcher);
      break;
    case kNoticePage:
      DialogNoticePage(g, dialog, dispatcher);
      break;
    default:  // -1: none (the original has no other pages).
      break;
  }
}

// Type8Dialog::Update (sub_82238FE8)
void UpdateDialog(Guest& g, Type8Dialog* dialog, MessageDispatcher* dispatcher) {
  UiMovie* movie = FindMovie(dialog->movie);
  ScreenPages& pages = dialog->pages;
  const int32_t step = pages.pending;
  if (step == kNoPage) {
    RunScreenMovie(g, movie);
  } else {
    uint32_t done = 1;  // A negative step ends at once.
    switch (step < 0 ? -1 : step) {
      case -1:
        break;
      case kOpenQuestion:
        done = DialogOpenQuestionStep(g, dialog);
        break;
      case kCloseQuestion:
        done = DialogCloseConfirmStep(g, reinterpret_cast<Dialog*>(dialog));  // Dialog::CloseConfirmStep
        break;
      case kOpenNotice:
        done = DialogOpenNoticeStep(g, reinterpret_cast<Dialog*>(dialog));  // Dialog::OpenNoticeStep
        break;
      case kCloseNotice:
        done = DialogCloseNoticeStep(g, reinterpret_cast<Dialog*>(dialog));  // Dialog::CloseNoticeStep
        break;
      case kMoveCursor:
        done = DialogMoveCursorStep(g, reinterpret_cast<Dialog*>(dialog));  // Dialog::MoveCursorStep
        break;
      default:  // Past the table (the original has no others).
        done = 0;
        break;
    }
    if (done != 0) {
      FinishTransition(&pages);
    }
  }
  if (dialog->queued_state == Type8Dialog::kNoState) {
    return;
  }
  if (dialog->queued_state == int32_t(Type8State::kWaiting)) {
    QueueMessage(dispatcher, Type8Message::kDialogClosed);
  }
  dialog->screen.machine.state = uint32_t(int32_t(dialog->queued_state));
  dialog->queued_state = Type8Dialog::kNoState;
}

// Type8Dialog::WaitForMovies (sub_82239150)
void WaitForDialogMovies(Type8Dialog* dialog) {
  if (dialog->screen.movie_loaded != 0) {
    dialog->shown = 1;
    dialog->screen.machine.state = Type8State::kWaiting;
    return;
  }
  for (uint32_t id : kDialogMovies) {
    if (!MovieLoaded(id)) {
      return;
    }
  }
  dialog->screen.movie_loaded = 1;
}

// ---- ModeType8

ModeType8* ModeOf(uint32_t mode) { return At<ModeType8>(mode); }

// ModeType8::TearDown (sub_8223B7F0): the music stopped, the strings and
// movies released; the answer saved by NextMode or ForceExit.
void TearDownMode(Guest& g, NextMode* next, ModeType8* mode) {
  guest::StackFrame frame(g.ctx, 160);
  ClearNext(next);
  StopCueIfPlaying(g, frame, 80, 1, 0);
  StopCueIfPlaying(g, frame, 96, 1, 2);
  game::StringsRelease(g, At<game::StringTable>(uint32_t(*At<u32_be>(kStringTable))), kType8Strings);  // Strings::Release
  UiMoviesDeleteAll(g);
  std::memcpy(next, LeavingTo(mode), sizeof(NextMode));
}

// Player 0's options copied to or from the two-player save block.
void CopyTwoPlayerOptions(Guest& g, bool to_block) {
  const uint32_t block = TwoPlayerBlock();          // SaveData::TwoPlayerBlock
  const uint32_t first = guest::AddressOf(game::SaveDataOf(0u));  // SaveData::Of
  // Guest addresses: either may be 0 before the saves are made.
  const uint32_t two_options = block + uint32_t(offsetof(TwoPlayerSave, options));
  const uint32_t options = first + uint32_t(offsetof(SaveData, options));
  constexpr uint32_t kBytes = sizeof(SaveOptions);
  if (to_block) {
    renderer::Memcpy(g, two_options, options, kBytes);  // memcpy
  } else {
    renderer::Memcpy(g, options, two_options, kBytes);  // memcpy
  }
}

// ModeType8::Init (sub_8223B8F8)
void InitMode(Guest& g, ModeType8* mode) {
  guest::StackFrame frame(g.ctx, 176);  // The game's frame, so the Inits' frames sit where its do.
  ResetUiMovies(g);  // Mode::StartScreen
  game::StringsLoad(g, At<game::StringTable>(uint32_t(*At<u32_be>(kStringTable))), kType8Strings);  // Strings::Load
  hooks::CreateStandScene(g, 3u);  // StandScene::Create
  for (uint32_t player = 0; player < 2; player++) {
    const uint32_t model = CarModelBlock(uint32_t(GarageCarRecord(GarageCarOf(player))->car_id));
    GarageStageMakeModel(g, StageHolder(1 + player), model, 0u);  // GarageStage::MakeModel
  }
  if (TwoPlayerBlock() == 0) {  // SaveData::TwoPlayerBlock
    CreateTwoPlayerBlock(g);    // SaveData::CreateTwoPlayerBlock
    CopyTwoPlayerOptions(g, true);
  }
  ModeType8Member* member = &mode->member;
  Type8Screen0* screen0 = Type8Screen0Of(member);
  Type8Dialog* dialog = Type8DialogOf(member);
  ListScreen* list = ListScreenOf(member);
  ListScreen* color_list = ColorListScreenOf(member);
  MachineScreen* panel = PanelScreenOf(member);
  InitType8Screen0(g, screen0);
  InitType8Dialog(g, dialog);
  game::InitPanelScreen(g, guest::At<game::PanelScreen>(guest::AddressOf(panel)));  // PanelScreen::Init
  game::InitListScreen(g, color_list);  // ListScreen::Init
  game::InitListScreen(g, list);
  InitType8Options(g, ScreenOf(&member->screen_57992));
  InitType8ControllerOptions(g, ScreenOf(&member->screen_67632));
  InitType8SaveScreen(g, ScreenOf(&member->screen_77272));
  MessageDispatcher* dispatcher = mode->mode.dispatcher();
  AddMessageHandler(dispatcher, &screen0->screen.machine);
  AddMessageHandler(dispatcher, &dialog->screen.machine);
  AddMessageHandler(dispatcher, &panel->machine);
  AddMessageHandler(dispatcher, &color_list->machine);
  AddMessageHandler(dispatcher, &list->machine);
  AddMessageHandler(dispatcher, &member->screen_57992.machine);
  AddMessageHandler(dispatcher, &member->screen_67632.machine);
  AddMessageHandler(dispatcher, &member->screen_77272.machine);
  screen0->screen.open_at_start = 1;
  screen0->screen.deletes_movie = 0;
  color_list->opens_at_start = 1;
  color_list->deletes_movie = 0;
  list->opens_at_start = 1;
  list->deletes_movie = 0;
  dialog->screen.open_at_start = 1;
  dialog->screen.deletes_movie = 0;
  panel->opens_at_start = 1;
  panel->deletes_movie = 0;
  for (ScreenMachine* other : {&member->screen_57992, &member->screen_67632, &member->screen_77272}) {
    ScreenOf(other)->open_at_start = 1;
    ScreenOf(other)->deletes_movie = 0;
  }
  game::LoadingScreenShow(g, 1u, 0u, -1);  // LoadingScreen::Show
  ScreenFadesFadeIn(kFadeInPasses, 0, 0, 0, 0);
  SetModeStep(&mode->mode, ModeType8Steps::kWaitForLoads);
}

// ModeType8::PollTeardown (sub_8223BC20)
void PollModeTeardown(Guest& g, NextMode* next, ModeType8* mode) {
  ClearNext(next);
  if (StandScenePollTeardown(g) != 0) {  // StandScene::PollTeardown
    SetModeStep(&mode->mode, ModeType8Steps::kTearDown);
  }
}

// ModeType8::Interrupt (sub_8223BC98, the +32 interface's slot 0): 1 lets the
// interruption through; the save screen asked to cancel first.
uint32_t InterruptMode(ModeType8* mode) {
  constexpr uint32_t kSaveScreenBusy = 5;
  if (!Type8AllLoaded(&mode->member)) {
    return 0;
  }
  if (mode->member.screen_77272.machine.state != kSaveScreenBusy) {
    return 1;
  }
  QueueMessage(mode->mode.dispatcher(), Type8Message::kSaveCancel);
  return 0;
}

// ModeType8::ForceExit (sub_8223BD38, the +32 interface's slot 1): the stand
// hidden; reasons 0 and 1 leave for the front end, 2 and 3 for the boot mode.
void ForceExitMode(Guest& g, ModeType8* mode, uint32_t reason) {
  for (uint32_t stage = 1; stage <= 2; stage++) {
    StageHolder(stage)->stage->reflection = 0;
  }
  for (uint32_t stage = 1; stage <= 2; stage++) {
    GarageStageSetDrawWord(g, StageHolder(stage), 0u);  // GarageStage::SetDrawWord
  }
  GarageStagesDrawAll(g);  // GarageStages::DrawAll
  if (reason >= 4) {
    return;
  }
  QueueMessage(mode->mode.dispatcher(), Type8Message::kLeave);
  SetModeStep(&mode->mode, ModeType8Steps::kPollTeardown);
  if (reason < 2) {
    *At<u32_be>(kQuitToFrontEnd) = 1;
  }
  // Built over the delegate's step in the frame: bytes 1 to 3 are its low bytes.
  NextMode* leaving = LeavingTo(mode);
  leaving->change = 1;
  leaving->unknown_1[0] = uint8_t(ModeType8Steps::kPollTeardown >> 16);
  leaving->unknown_1[1] = uint8_t(ModeType8Steps::kPollTeardown >> 8);
  leaving->unknown_1[2] = uint8_t(ModeType8Steps::kPollTeardown);
  leaving->mode = reason < 2 ? ModeTypes::kTitle : ModeTypes::kType12;
}

// ModeType8::WaitForLoads (sub_8223BEF8)
void WaitForModeLoads(Guest& g, NextMode* next, ModeType8* mode) {
  guest::StackFrame frame(g.ctx, 160);
  ClearNext(next);
  LoadingScreenRun(g, -1);
  if (Type8AllLoaded(&mode->member) && FadesDone()) {
    u32_be* bank = At<u32_be>(frame.Local(80));
    *bank = 1;
    const bool busy = (g.CallVirtual(SoundManager(), kSoundBankBusySlot, bank) & 0xFF) != 0;
    if (!busy && StageHolder(1)->stage->camera.shown != 0 &&
        StageHolder(2)->stage->camera.shown != 0) {
      GarageStageCommand(g, StageHolder(1), 56u);  // GarageStage::Command
      GarageStageCommand(g, StageHolder(2), 57u);
      LoadingScreenFinish(g, -1);
      u32_be* cue = At<u32_be>(frame.Local(84));
      u32_be* music_bank = At<u32_be>(frame.Local(88));
      *cue = 2;
      *music_bank = 1;
      PlaySoundCue(g, music_bank, cue);  // MenuMusic::Play
      QueueMessage(mode->mode.dispatcher(), Type8Message::kLoaded);
      SetModeStep(&mode->mode, ModeType8Steps::kNextMode);
    }
  }
  QueueMessage(mode->mode.dispatcher(), Type8Message::kDraw);
  Dispatch(g, mode->mode.dispatcher());
}

// SaveData::FreeTwoPlayerBlock (sub_821057A8)
void FreeTwoPlayerBlock(Guest& g) {
  u32_be* slot = Element<u32_be>(kSaveDataSlots, 1);
  if (*slot != 0) {
    memory::OperatorDelete(g, uint32_t(*slot));  // operator delete
    *slot = 0;
  }
}

// ModeType8::NextMode (sub_8223C0C8): draws and updates the screens; a list
// screen's race picked goes to the race, the first screen's quit to the
// title.
void NextModeTick(Guest& g, NextMode* next, ModeType8* mode) {
  guest::StackFrame frame(g.ctx, 144);  // The answer is built at +80.
  ClearNext(next);
  MessageDispatcher* dispatcher = mode->mode.dispatcher();
  if (At<u32_be>(kPadBlocked)[0] == 0 && At<u32_be>(kPadBlocked)[1] == 0) {
    QueueMessage(dispatcher, Type8Message::kDraw);
  }
  QueueMessage(dispatcher, Type8Message::kTick);
  Dispatch(g, dispatcher);
  ModeType8Member* member = &mode->member;
  uint32_t to = 0;
  if (ColorListScreenOf(member)->machine.state == Type8State::kRacePicked ||
      ListScreenOf(member)->machine.state == Type8State::kRacePicked) {
    to = ModeTypes::kRace;
  } else if (Type8Screen0Of(member)->screen.machine.state == Type8State::kDone) {
    CopyTwoPlayerOptions(g, false);
    FreeTwoPlayerBlock(g);
    *At<u32_be>(kQuitToFrontEnd) = 0;
    to = ModeTypes::kTitle;
  } else {
    return;
  }
  // Bytes 1 to 3 are the frame's, as the original copies them.
  NextMode* answer = At<NextMode>(frame.Local(80));
  answer->change = 1;
  answer->mode = to;
  std::memcpy(LeavingTo(mode), answer, sizeof(NextMode));
  SetModeStep(&mode->mode, ModeType8Steps::kPollTeardown);
}

}  // namespace

// ---- Shared with the pack's other files

void AddAdjustedTransitionsOnFrame(Guest& g, StateTable* machine, uint32_t owner,
                                   const Transition* transitions, const FunctorSlots* slots,
                                   size_t count, uint32_t frame_bytes) {
  constexpr uint32_t kKey = 80;
  constexpr size_t kFunctorWords = 6;
  guest::StackFrame frame(g.ctx, frame_bytes);
  for (size_t i = 0; i < count; i++) {
    const uint32_t built = frame.Local(slots[i].built);
    const uint32_t copy = frame.Local(slots[i].copy);
    u32_be* functor = At<u32_be>(built);
    functor[0] = HandlerVtables::kAdjusted;
    functor[1] = owner;
    functor[2] = transitions[i].function;
    functor[3] = 0;
    *At<u32_be>(built - 4) = built;
    u32_be* copied = At<u32_be>(copy);
    for (size_t w = 0; w < kFunctorWords; w++) {
      copied[w] = uint32_t(functor[w]);
    }
    copied[kFunctorWords] = transitions[i].next_state;
    *At<u32_be>(copy - 4) = copy;
    StateKey* key = At<StateKey>(frame.Local(kKey));
    key->words[0] = transitions[i].state;
    key->words[1] = transitions[i].message;
    key->words[2] = 0;
    key->words[3] = 0;
    AddState(machine, *key, *At<Handler>(copy - 4));
  }
}

Type8Screen0* Type8Screen0Of(ModeType8Member* member) {
  return reinterpret_cast<Type8Screen0*>(member->unknown_0);
}

Type8Dialog* Type8DialogOf(ModeType8Member* member) {
  return reinterpret_cast<Type8Dialog*>(&member->screen_9792);
}

bool Type8AllLoaded(ModeType8Member* member) {
  return Type8Screen0Of(member)->screen.movie_loaded != 0 &&
         ListScreenOf(member)->movie_loaded != 0 && ColorListScreenOf(member)->movie_loaded != 0 &&
         Type8DialogOf(member)->screen.movie_loaded != 0 &&
         PanelScreenOf(member)->movie_loaded != 0 &&
         ScreenOf(&member->screen_57992)->movie_loaded != 0 &&
         ScreenOf(&member->screen_77272)->movie_loaded != 0;
}

void InitType8Screen0(Guest& g, Type8Screen0* screen) {
  constexpr Transition kTransitions[] = {
      {0, 1, 0x822399C0, 0},  // OnEnter
      {1, 1, 0x822398C0, 2},  // OpenMovie
      {2, 1, 0x82239A68, 0},  // WaitForMovie
      {5, 5, 0x822398D0, 8},  // Suspend
      {8, 3, 0x8224E2D0, 0},  // Screen::Wait
      {9, 6, 0x82239AD0, 0},  // Screen::Reenter
      {4, 1, 0x8223A2A8, 5},  // Show
      {5, 1, 0x8223AC18, 0},  // Draw
      {5, 0, 0x8223A918, 0},  // Update
      {5, 9, 0x82239920, 0},  // PickYes
      {5, 10, 0x82239930, 0},  // PickNo
      {5, 12, 0x82239940, 0},  // PickBack
      {5, 13, 0x8223A428, 0},  // OnDialogClosed
      {5, 4, 0x82239DD8, 7},  // Leave
      {9, 4, 0x82239DD8, 7},
      {10, 4, 0x82239DD8, 7},
      {7, 4, 0x82239918, 6},  // OnLeft
  };
  constexpr FunctorSlots kSlots[] = {
      {612, 644}, {388, 932}, {196, 740}, {516, 1060}, {260, 804}, {452, 996},
      {324, 868}, {580, 1124}, {132, 676}, {164, 708}, {228, 772}, {292, 836},
      {356, 900}, {420, 964}, {484, 1028}, {548, 1092}, {100, 1156}};
  static_assert(std::size(kTransitions) == std::size(kSlots));
  AddAdjustedTransitionsOnFrame(g, &screen->screen.machine, AddressOf(screen), kTransitions,
                                kSlots, std::size(kTransitions), 1248);
  screen->screen.machine.state = 0;
}

void InitType8Dialog(Guest& g, Type8Dialog* dialog) {
  constexpr Transition kTransitions[] = {
      {0, 1, 0x82238850, 0},  // OnEnter
      {1, 1, 0x822387F8, 2},  // OpenMovies
      {2, 1, 0x82239150, 0},  // WaitForMovies
      {4, 1, Transition::kDoNothing, 5},
      {5, 1, 0x82238F90, 0},  // Draw
      {5, 0, 0x82238FE8, 0},  // Update
      {5, 7, 0x8223F568, 0},  // Type7Dialog::QueueReopen
      {8, 3, 0x82274630, 0},
      {9, 7, 0x82238958, 0},  // OpenConfirm
      {9, 8, 0x822388E8, 0},  // OpenNotice
      {9, 1, 0x82238A38, 0},  // DrawWaiting
      {5, 4, 0x82238B00, 0},  // Dialog::Leave
      {9, 4, 0x82238B00, 0},
      {7, 4, Transition::kDoNothing, 6},
  };
  constexpr FunctorSlots kSlots[] = {
      {516, 548}, {164, 612}, {356, 804}, {228, 676}, {484, 932}, {292, 740}, {420, 868},
      {132, 580}, {196, 644}, {260, 708}, {324, 772}, {388, 836}, {452, 900}, {100, 964}};
  static_assert(std::size(kTransitions) == std::size(kSlots));
  AddTransitionsOnFrame(g, &dialog->screen, kTransitions, kSlots, 1040);
}

}  // namespace game

using namespace game;

#define SBX_TYPE8_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();         \
  Guest g(ctx, base);

namespace {
Type8Screen0* Screen0At(uint32_t screen) { return At<Type8Screen0>(screen); }
Type8Dialog* DialogAt(uint32_t dialog) { return At<Type8Dialog>(dialog); }
MessageDispatcher* DispatcherAt(uint32_t address) { return At<MessageDispatcher>(address); }
}  // namespace

// SaveData::FreeTwoPlayerBlock
extern "C" GUEST_FUNC(sub_821057A8) {
  SBX_TYPE8_FALLBACK(sub_821057A8)
  FreeTwoPlayerBlock(g);
}

// ---- Type8Dialog: r3 the dialog, r4 the dispatcher.

extern "C" GUEST_FUNC(sub_822387F8) {
  SBX_TYPE8_FALLBACK(sub_822387F8)
  OpenDialogMovies(g);
}

extern "C" GUEST_FUNC(sub_82238850) {
  SBX_TYPE8_FALLBACK(sub_82238850)
  EnterDialog(DialogAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822388E8) {
  SBX_TYPE8_FALLBACK(sub_822388E8)
  OpenDialogNotice(DialogAt(ctx.r3.u32));
}

// Type8Dialog::OpenConfirm
extern "C" GUEST_FUNC(sub_82238958) {
  SBX_TYPE8_FALLBACK(sub_82238958)
  OpenDialogQuestion(g, DialogAt(ctx.r3.u32), true);
}

extern "C" GUEST_FUNC(sub_82238A38) {
  SBX_TYPE8_FALLBACK(sub_82238A38)
  DialogDrawWaiting(g, DialogAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82238BA0) {
  SBX_TYPE8_FALLBACK(sub_82238BA0)
  DialogQuestionPage(g, DialogAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82238D40) {
  SBX_TYPE8_FALLBACK(sub_82238D40)
  DialogNoticePage(g, DialogAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82238E28) {
  SBX_TYPE8_FALLBACK(sub_82238E28)
  ctx.r3.u64 = DialogOpenQuestionStep(g, DialogAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82238F90) {
  SBX_TYPE8_FALLBACK(sub_82238F90)
  DrawDialog(g, DialogAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82238FE8) {
  SBX_TYPE8_FALLBACK(sub_82238FE8)
  UpdateDialog(g, DialogAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82239150) {
  SBX_TYPE8_FALLBACK(sub_82239150)
  WaitForDialogMovies(DialogAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822391F0) {
  SBX_TYPE8_FALLBACK(sub_822391F0)
  InitType8Dialog(g, DialogAt(ctx.r3.u32));
}

// ---- Type8Screen0: r3 the screen, r4 the dispatcher.

extern "C" GUEST_FUNC(sub_822398C0) {
  SBX_TYPE8_FALLBACK(sub_822398C0)
  ctx.r3.u64 = OpenScreen0Movie(g);
}

extern "C" GUEST_FUNC(sub_822398D0) {
  SBX_TYPE8_FALLBACK(sub_822398D0)
  SuspendScreen0(g, Screen0At(ctx.r3.u32));
}

// Type8Screen0::OnLeft
extern "C" GUEST_FUNC(sub_82239918) {
  SBX_TYPE8_FALLBACK(sub_82239918)
  game::ReleaseMenuList(g, &Screen0At(ctx.r3.u32)->menu);  // MenuList::Release
}

// Type8Screen0::PickYes, PickNo and PickBack: the dialog's answer.
extern "C" GUEST_FUNC(sub_82239920) {
  SBX_TYPE8_FALLBACK(sub_82239920)
  Screen0At(ctx.r3.u32)->answer = 1;
}

extern "C" GUEST_FUNC(sub_82239930) {
  SBX_TYPE8_FALLBACK(sub_82239930)
  Screen0At(ctx.r3.u32)->answer = 0;
}

extern "C" GUEST_FUNC(sub_82239940) {
  SBX_TYPE8_FALLBACK(sub_82239940)
  Screen0At(ctx.r3.u32)->answer = 2;
}

extern "C" GUEST_FUNC(sub_82239950) {
  SBX_TYPE8_FALLBACK(sub_82239950)
  Screen0ConfirmPage(Screen0At(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822399C0) {
  SBX_TYPE8_FALLBACK(sub_822399C0)
  EnterScreen0(g, Screen0At(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82239A68) {
  SBX_TYPE8_FALLBACK(sub_82239A68)
  WaitForScreen0Movie(Screen0At(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82239AF0) {
  SBX_TYPE8_FALLBACK(sub_82239AF0)
  SetScreen0Texts(g);
}

extern "C" GUEST_FUNC(sub_82239B98) {
  SBX_TYPE8_FALLBACK(sub_82239B98)
  UpdateScreen0Stand(g, Screen0At(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82239DD8) {
  SBX_TYPE8_FALLBACK(sub_82239DD8)
  LeaveScreen0(g, DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82239E80) {
  SBX_TYPE8_FALLBACK(sub_82239E80)
  ctx.r3.u64 = Screen0FadeOutStep(g, Screen0At(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82239F58) {
  SBX_TYPE8_FALLBACK(sub_82239F58)
  ctx.r3.u64 = Screen0ItemStep(g, Screen0At(ctx.r3.u32));
}

// Type8Screen0::CarCard: r4 the player, r5 the car, r6 its maker.
extern "C" GUEST_FUNC(sub_82239FF8) {
  SBX_TYPE8_FALLBACK(sub_82239FF8)
  SetScreen0CarCard(g, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// Type8Screen0::ShowPage: r4 the arrows, r5 the question.
extern "C" GUEST_FUNC(sub_8223A0B0) {
  SBX_TYPE8_FALLBACK(sub_8223A0B0)
  ShowScreen0Page(g, ctx.r4.u32 != 0, ctx.r5.u32 != 0);
}

// Type8Screen0::PlaceCursor: r4 the item.
extern "C" GUEST_FUNC(sub_8223A218) {
  SBX_TYPE8_FALLBACK(sub_8223A218)
  PlaceScreen0Cursor(ctx.r4.s32);
}

void game::Type8Screen0Destruct(Guest& g, Type8Screen0* screen) { DestroyScreen0(g, screen); }

extern "C" GUEST_FUNC(sub_8223A290) {
  SBX_TYPE8_FALLBACK(sub_8223A290)
  Type8Screen0Destruct(g, Screen0At(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8223A2A8) {
  SBX_TYPE8_FALLBACK(sub_8223A2A8)
  ShowScreen0(g, Screen0At(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8223A428) {
  SBX_TYPE8_FALLBACK(sub_8223A428)
  Screen0DialogClosed(g, Screen0At(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8223A450) {
  SBX_TYPE8_FALLBACK(sub_8223A450)
  Screen0ChosenPage(g, Screen0At(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8223A530) {
  SBX_TYPE8_FALLBACK(sub_8223A530)
  ctx.r3.u64 = Screen0OpeningStep(g, Screen0At(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8223A6C0) {
  SBX_TYPE8_FALLBACK(sub_8223A6C0)
  ctx.r3.u64 = Screen0CursorStep(g, Screen0At(ctx.r3.u32));
}

// Type8Screen0::Confirm: r5 the dispatcher.
extern "C" GUEST_FUNC(sub_8223A7C0) {
  SBX_TYPE8_FALLBACK(sub_8223A7C0)
  AskQuit(g, Screen0At(ctx.r3.u32), DispatcherAt(ctx.r5.u32));
}

// Type8Screen0::DeletingDestructor
extern "C" GUEST_FUNC(sub_8223A8B8) {
  SBX_TYPE8_FALLBACK(sub_8223A8B8)
  const uint32_t screen = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestroyScreen0(g, At<Type8Screen0>(screen));
  if ((flags & 1) != 0) {
    memory::OperatorDelete(g, screen);  // operator delete
  }
  ctx.r3.u64 = screen;
}

extern "C" GUEST_FUNC(sub_8223A918) {
  SBX_TYPE8_FALLBACK(sub_8223A918)
  UpdateScreen0(g, Screen0At(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8223AA48) {
  SBX_TYPE8_FALLBACK(sub_8223AA48)
  Screen0MenuPage(g, Screen0At(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8223AC18) {
  SBX_TYPE8_FALLBACK(sub_8223AC18)
  DrawScreen0(g, Screen0At(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8223ACE0) {
  SBX_TYPE8_FALLBACK(sub_8223ACE0)
  InitType8Screen0(g, Screen0At(ctx.r3.u32));
}

void game::Type8Screen0Construct(Guest& g, Type8Screen0* screen) { ConstructScreen0(g, screen); }

extern "C" GUEST_FUNC(sub_8223B680) {
  SBX_TYPE8_FALLBACK(sub_8223B680)
  Type8Screen0Construct(g, Screen0At(ctx.r3.u32));
  ctx.r3.u64 = AddressOf(Screen0At(ctx.r3.u32));
}

// ---- ModeType8: the slots take r3 the answer and r4 the mode, the +32
// interface's r3 the mode + 32.

// ModeType8::Release: StandScene::Release.
extern "C" GUEST_FUNC(sub_8223B748) {
  SBX_TYPE8_FALLBACK(sub_8223B748)
  game::StandSceneRelease(g);
}

extern "C" GUEST_FUNC(sub_8223B750) {
  SBX_TYPE8_FALLBACK(sub_8223B750)
  ctx.r3.u64 = Type8AllLoaded(At<ModeType8Member>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_8223B7F0) {
  SBX_TYPE8_FALLBACK(sub_8223B7F0)
  const uint32_t next = ctx.r3.u32;
  TearDownMode(g, At<NextMode>(next), ModeOf(ctx.r4.u32));
  ctx.r3.u64 = next;
}

extern "C" GUEST_FUNC(sub_8223B8F8) {
  SBX_TYPE8_FALLBACK(sub_8223B8F8)
  InitMode(g, ModeOf(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8223BC20) {
  SBX_TYPE8_FALLBACK(sub_8223BC20)
  const uint32_t next = ctx.r3.u32;
  PollModeTeardown(g, At<NextMode>(next), ModeOf(ctx.r4.u32));
  ctx.r3.u64 = next;
}

extern "C" GUEST_FUNC(sub_8223BC98) {
  SBX_TYPE8_FALLBACK(sub_8223BC98)
  ctx.r3.u64 = InterruptMode(ModeOf(ctx.r3.u32 - 32));
}

extern "C" GUEST_FUNC(sub_8223BD38) {
  SBX_TYPE8_FALLBACK(sub_8223BD38)
  ForceExitMode(g, ModeOf(ctx.r3.u32 - 32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_8223BEF8) {
  SBX_TYPE8_FALLBACK(sub_8223BEF8)
  const uint32_t next = ctx.r3.u32;
  WaitForModeLoads(g, At<NextMode>(next), ModeOf(ctx.r4.u32));
  ctx.r3.u64 = next;
}

extern "C" GUEST_FUNC(sub_8223C0C8) {
  SBX_TYPE8_FALLBACK(sub_8223C0C8)
  const uint32_t next = ctx.r3.u32;
  NextModeTick(g, At<NextMode>(next), ModeOf(ctx.r4.u32));
  ctx.r3.u64 = next;
}

// Empty functions (a lone return; nothing in the image refers to them).
extern "C" GUEST_FUNC(sub_8223A448) {
  SBX_TYPE8_FALLBACK(sub_8223A448)
  (void)g;
}
