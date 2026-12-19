// The type 2, 5 and 10 modes (--native_type2_modes): their Inits, the
// delegate steps Modes::Tick runs each tick, their +32 members' Interrupt,
// ForceExit and Resume, and the modes' slot thunks.

#include "base/settings.h"
#include "game/strings.h"
#include "game/front_end_screens.h"
#include "game/game_modes.h"
#include "game/input.h"
#include "game/location_screen.h"
#include "game/mode_tick.h"
#include "game/options_load_save.h"
#include "game/race_setup.h"
#include "game/race_states.h"
#include "game/save_data.h"
#include "game/type2_screens.h"
#include "hooks/kd3_test.h"

#include <algorithm>

SBX_SETTING_BOOL(native_type2_modes, true, "Overrides", "Menus",
                 "The type 2, 5 and 10 modes, the type 2 screens and dialogs.");

namespace {

using namespace game;
using guest::AddressOf;
using guest::At;
using guest::Guest;

bool On() { return SBX_GET(native_type2_modes); }

constexpr uint32_t kStringTable = 0x826B5914;     // Holds the string table's address.
constexpr uint32_t kFadeInPasses = 0x82001BE4;    // Read-only.
constexpr uint32_t kPreviousModeType = 0x825F3268;
constexpr uint32_t kDialogStatus = 0x82626164;    // The type 2 dialog's (Type2Dialog::TakesInput).
constexpr uint32_t kDialogHidden = 3;
constexpr uint32_t kOptionsScreen = 0x826C7F20;   // [it] the options screen.
constexpr uint32_t kTheaterPages = 0x8280F1E8;    // [it] the replay theater's pages.

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }

void ClearAnswer(NextMode* answer) {
  answer->mode = 0;
  answer->change = 0;
}

using game::Mode852OfMember;

void Queue(Mode852* mode, uint32_t message) { QueueMessage(mode->mode.dispatcher(), message); }

// Builds the next-mode answer where the original does, on its frame at +80:
// byte 0 set, bytes 1 to 3 as the stack holds them, then the mode.
NextMode BuildAnswer(guest::StackFrame& frame, uint32_t mode) {
  NextMode* built = At<NextMode>(frame.Local(80));
  built->change = 1;
  built->mode = mode;
  return *built;
}

// The delegate the original builds at its frame's +80 before setting it.
void SetModeStepOnFrame(guest::StackFrame& frame, Mode* mode, uint32_t thunk) {
  *At<u32_be>(frame.Local(80)) = thunk;
  *At<u32_be>(frame.Local(84)) = 0;
  SetModeStep(mode, thunk);
}

// Sound::Play (sub_82173710) of a bank's cue, both handed by address from
// the original's frame (bank at +88, cue at +80).
void PlayCue(Guest& g, guest::StackFrame& frame, uint32_t bank, uint32_t cue) {
  *At<u32_be>(frame.Local(80)) = cue;
  *At<u32_be>(frame.Local(88)) = bank;
  g.Call(sub_82173710, frame.Local(88), frame.Local(80));
}

// ---- The type 2 mode

ModeType2Block* Block2(Mode852* mode) { return At<ModeType2Block>(mode->unknown_848); }

// ModeType2::MachineOf: the screens by index, nullptr for the others.
FrontEndScreen* MachineOf2(ModeType2Block* block, int32_t index) {
  switch (index) {
    case 0:
      return &block->hub;
    case 1:
      return &block->race_menu;
    case 2:
      return &block->tuning;
    case 3:
      return &block->car_settings;
    case 4:
      return &block->car_dealer;
    case 5:
      return &block->garage_screen;
    case 6:
      return &block->build_screen;
    case 7:
      return &block->options;
    case 9:
      return &block->power_graph;
    case 10:
      return &block->user_info;
    case 12:
      return &block->controller_options;
    case 16:
      return &block->dialog;
    case 26:
      return &block->plate_editor;
    case 44:
      return &block->save_screen;
  }
  return nullptr;
}

// The shown screen's machine; with none, the words at guest 0 as the original
// reads.
FrontEndScreen* Shown2(ModeType2Block* block) {
  FrontEndScreen* screen = MachineOf2(block, block->shown);
  return screen != nullptr ? screen : reinterpret_cast<FrontEndScreen*>(guest::Host(0));
}

// ModeType2::AllLoaded: every screen with a movie but the controller options
// and the dialog has it.
bool AllLoaded2(const ModeType2Block* block) {
  for (const FrontEndScreen* screen :
       {&block->hub, &block->race_menu, &block->tuning, &block->car_settings, &block->car_dealer,
        &block->garage_screen, &block->build_screen, &block->options, &block->power_graph,
        &block->user_info, &block->plate_editor, &block->save_screen}) {
    if (screen->movie_loaded == 0) {
      return false;
    }
  }
  return true;
}

// ModeType2::FindShown: the last of the hub and the screens it opens (0 to
// 7) starting or running.
void FindShown2(ModeType2Block* block) {
  for (int32_t i = 0; i < 8; i++) {
    FrontEndScreen* screen = MachineOf2(block, i);
    if (screen == nullptr) {
      continue;
    }
    const uint32_t state = screen->machine.state;
    if (state == ScreenState::kRunning || state == ScreenState::kStarting) {
      block->shown = i;
    }
  }
}

// ModeType2::TearDown (slot 11): the answer the mode picked, once the stand's
// scene is torn down.
void TearDown2(Guest& g, NextMode* answer, Mode852* mode) {
  ClearAnswer(answer);
  if (g.Call(sub_82177B38) != 0) {  // StandScene::PollTeardown
    *answer = Block2(mode)->next_mode;
  }
}

// ModeType2::Init (slot 0): the strings and the stand's scene, the block
// with its 14 screens added to the dispatcher, the career's day moved on
// when it's the first, and the first screen picked: the car dealer with an
// empty garage, the car settings back from a test run (from the race with
// race mode 0 or 1), else the hub.
void InitMode2(Guest& g, Mode852* mode) {
  constexpr uint32_t kStrings = 0x100BB;
  constexpr uint32_t kStandScene = 3;
  guest::StackFrame frame(g.ctx, 224);  // The original's: the Inits' frames sit below it.
  g.Call(sub_8211AED0);  // UiMovies::Reset
  game::StringsLoad(g, At<game::StringTable>(uint32_t(Global(kStringTable))), kStrings);  // Strings::Load
  g.Call(sub_8209D850);                // Archive::WaitIdle
  g.Call(sub_8217E9F0, kStandScene);   // StandScene::Create
  mode->unknown_848 = AllocPages(g, sizeof(ModeType2Block));
  InitType2Hub(g, &Block2(mode)->hub);
  g.Call(sub_8218AC78, &Block2(mode)->race_menu);    // RaceMenu::Init
  g.Call(sub_821E5928, &Block2(mode)->tuning);       // TuningMachine::Init
  g.Call(sub_821B7580, &Block2(mode)->power_graph);  // PowerGraphScreen2::InitStates
  InitUserInfoScreen(g, &Block2(mode)->user_info);
  InitType2Options(g, &Block2(mode)->options);
  InitType2ControllerOptions(g, &Block2(mode)->controller_options);
  g.Call(sub_821B54D8, &Block2(mode)->car_settings);  // CarSettings::Init
  g.Call(sub_821837D0, &Block2(mode)->car_dealer);    // CarDealer::InitStates
  g.Call(sub_8219FBE0, &Block2(mode)->build_screen);  // BuildScreen::InitStates
  g.Call(sub_821940F0, &Block2(mode)->garage_screen); // GarageScreen::InitStates
  InitType2SaveScreen(g, &Block2(mode)->save_screen);
  g.Call(sub_82185FE0, &Block2(mode)->dialog);        // Type2Dialog::Init
  g.Call(sub_821997B0, &Block2(mode)->plate_editor);  // PlateEditor::InitStates
  ScreenFadesFadeIn(int32_t(*At<i32_be>(kFadeInPasses)), 0, 0, 0, 0);

  ModeType2Block* block = Block2(mode);
  for (FrontEndScreen* screen :
       {&block->hub, &block->race_menu, &block->tuning, &block->power_graph, &block->user_info,
        &block->options, &block->controller_options, &block->car_settings, &block->car_dealer,
        &block->build_screen, &block->garage_screen, &block->save_screen, &block->dialog,
        &block->plate_editor}) {
    AddMessageHandler(mode->mode.dispatcher(), &screen->machine);
  }

  SaveData* save = SaveDataOf(0);
  const int32_t garage_cars = save->garage.list.count;
  if (std::min(int32_t(save->day), 999) == 0) {
    g.Call(sub_82116C58, save);  // Career::NextDay
  }
  if (Global(kPreviousModeType) != ModeTypes::kTitle && save->day <= 999 && save->day == 1) {
    g.Call(sub_82116C58, save);
  }
  int32_t first = 0;
  if (garage_cars <= 0) {
    first = 4;
  } else if (Global(kPreviousModeType) == ModeTypes::kRace) {
    const uint32_t race_mode = At<RaceData>(Global(kRaceDataPointer))->race_mode;
    if (race_mode == 0 || race_mode == 1) {
      first = 3;
    }
  }
  block->first_shown = first;
  block->shown = first;

  for (FrontEndScreen* screen :
       {&block->hub, &block->race_menu, &block->tuning, &block->power_graph, &block->user_info,
        &block->options, &block->controller_options, &block->car_settings, &block->car_dealer,
        &block->build_screen, &block->dialog, &block->plate_editor, &block->garage_screen,
        &block->save_screen}) {
    screen->open_at_start = 1;
    screen->deletes_movie = 0;
  }
  g.Call(sub_82245470, 1u, 0u, -1);  // LoadingScreen::Show
  SetModeStep(&mode->mode, ModeSlotThunks::kSlot9);
}

// ModeType2::WaitForLoads (slot 9): the loading screen until the movies are
// in; then the first screen opened (6 the hub, 19 the car settings, 10 the
// car dealer) and the garage music started.
void WaitForLoads2(Guest& g, NextMode* answer, Mode852* mode) {
  constexpr uint32_t kOpenHub = 6;
  constexpr uint32_t kOpenCarDealer = 10;
  constexpr uint32_t kOpenCarSettings = 19;
  guest::StackFrame frame(g.ctx, 144);
  ClearAnswer(answer);
  FindShown2(Block2(mode));
  LoadingScreenRun(g, -1);
  if (AllLoaded2(Block2(mode))) {
    LoadingScreenFinish(g, -1);
    switch (Block2(mode)->shown) {
      case 0:
        Queue(mode, kOpenHub);
        break;
      case 3:
        Type2HubSelectCarSettings();
        Queue(mode, kOpenCarSettings);
        break;
      case 4:
        Queue(mode, kOpenCarDealer);
        break;
    }
    *At<u32_be>(frame.Local(88)) = ModeSlotThunks::kNextMode;
    *At<u32_be>(frame.Local(92)) = 0;
    SetModeStep(&mode->mode, ModeSlotThunks::kNextMode);
    PlayCue(g, frame, 1, 2);
  }
  Queue(mode, ModeMessage::kDraw);
  DispatchMode(g, &mode->mode);
}

// ModeType2::LeaveScreen (slot 10): the shown screen's leave, one tick.
void LeaveScreen2(Guest& g, NextMode* answer, Mode852* mode) {
  guest::StackFrame frame(g.ctx, 128);
  ClearAnswer(answer);
  FindShown2(Block2(mode));
  Queue(mode, ModeMessage::kCloseShown);
  DispatchMode(g, &mode->mode);
  SetModeStepOnFrame(frame, &mode->mode, ModeSlotThunks::kSlot12);
}

// ModeType2::AfterLeaveScreen (slot 12): a tick with nothing dispatched.
void AfterLeaveScreen2(Guest& g, NextMode* answer, Mode852* mode) {
  guest::StackFrame frame(g.ctx, 96);
  ClearAnswer(answer);
  FindShown2(Block2(mode));
  SetModeStepOnFrame(frame, &mode->mode, ModeSlotThunks::kNextMode);
}

// ModeType2::Restart (slot 8): back to waiting for the loads.
void Restart2(Guest& g, NextMode* answer, Mode852* mode) {
  guest::StackFrame frame(g.ctx, 112);
  ClearAnswer(answer);
  SetModeStepOnFrame(frame, &mode->mode, ModeSlotThunks::kSlot9);
  Queue(mode, ModeMessage::kDraw);
  DispatchMode(g, &mode->mode);
}

NextMode ExitAnswer(uint32_t thunk, uint32_t mode);

// Temporary (until the addon course registry): F4's KD3 tab's free run
// (hooks/kd3_test.h) from the garage's top menu, settled, with no save
// running, no options page and no dialog: the race set up and the garage left
// as ForceExit leaves it, answering the race instead of the title.
bool StartKd3FreeRun2(Guest& g, Mode852* mode) {
  ModeType2Block* block = Block2(mode);
  const char* busy = nullptr;
  if (block->shown != 0 || Shown2(block)->machine.state != ScreenState::kRunning) {
    busy = "open the garage's top menu";
  } else if (block->save_screen.machine.state == ScreenState::kRunning ||
             At<OptionsScreen>(Global(kOptionsScreen))->page_closing == 0) {
    busy = "the save or the options are open";
  } else if (Global(kDialogStatus) != kDialogHidden) {
    busy = "a dialog is open";
  }
  if (!kd3_test::TakeInGarage(g, busy == nullptr, busy != nullptr ? busy : "")) {
    return false;
  }
  SetModeStep(&mode->mode, ModeSlotThunks::kSlot13);
  block->next_mode = ExitAnswer(ModeSlotThunks::kSlot13, ModeTypes::kRace);
  return true;
}

// ModeType2::NextMode (slot 6): each tick the screens drawn (unless the pad
// reader is held) and updated; the shown screen's state picks what comes
// next: 8 its leave, 10 every screen's, 11 the race, 12 the parking area,
// the hub's or car dealer's 14 the title, 20 the boot mode.
void NextMode2(Guest& g, NextMode* answer, Mode852* mode) {
  guest::StackFrame frame(g.ctx, 144);
  ClearAnswer(answer);
  FindShown2(Block2(mode));
  if (StartKd3FreeRun2(g, mode)) {
    return;
  }
  if (Shown2(Block2(mode))->machine.state == ScreenState::kLeaveAsked) {
    SetModeStepOnFrame(frame, &mode->mode, ModeSlotThunks::kSlot10);
  }
  if (Shown2(Block2(mode))->machine.state == ScreenState::kLeaveAll) {
    Queue(mode, ModeMessage::kLeaveAll);
  }
  if (Global(kPadReadHolds) == 0 && Global(kPadReadHolds + 4) == 0) {
    Queue(mode, ModeMessage::kDraw);
  }
  Queue(mode, ModeMessage::kTick);
  DispatchMode(g, &mode->mode);

  ModeType2Block* block = Block2(mode);
  uint32_t next = 0;
  if (Shown2(block)->machine.state == ScreenState::kToRace) {
    next = ModeTypes::kRace;
  } else if (Shown2(block)->machine.state == ScreenState::kToParkingArea) {
    next = ModeTypes::kParkingArea;
  } else if (block->hub.machine.state == ScreenState::kToTitle ||
             block->car_dealer.machine.state == ScreenState::kToTitle) {
    next = ModeTypes::kTitle;
    Global(kTitleOpened) = 0;
  } else if (Shown2(block)->machine.state == ScreenState::kToBoot) {
    next = ModeTypes::kBoot;
  } else {
    return;
  }
  block->next_mode = BuildAnswer(frame, next);
  SetModeStepOnFrame(frame, &mode->mode, ModeSlotThunks::kSlot11);
}

// The screens' states once they have gone (Leaving's wait).
bool HasGone(uint32_t state) {
  switch (state) {
    case ScreenState::kLeft:
    case ScreenState::kToRace:
    case ScreenState::kToTitle:
    case ScreenState::kToParkingArea:
    case ScreenState::kToBoot:
      return true;
  }
  return false;
}

// ModeType2::Leaving (slot 13): every screen told to leave; once all have
// gone, TearDown.
void Leaving2(Guest& g, NextMode* answer, Mode852* mode) {
  guest::StackFrame frame(g.ctx, 128);
  ClearAnswer(answer);
  Queue(mode, ModeMessage::kLeaveAll);
  DispatchMode(g, &mode->mode);
  ModeType2Block* block = Block2(mode);
  for (int32_t i = 0; i < 47; i++) {
    FrontEndScreen* screen = MachineOf2(block, i);
    if (screen != nullptr && !HasGone(screen->machine.state)) {
      return;
    }
  }
  SetModeStepOnFrame(frame, &mode->mode, ModeSlotThunks::kSlot11);
}

// Type2Dialog::TakesInput (sub_821843A0)
bool DialogTakesInput(Guest& g) { return g.Call(sub_821843A0) != 0; }

// ModeType2::Interrupt (+32 slot 0): 0 until the movies are in; with the save
// screen running or no options page closing, the dialog's cancel (message
// 48); refused (1) while the dialog is hidden.
bool Interrupt2(Guest& g, Mode852* mode) {
  constexpr uint32_t kCancel = 48;
  ModeType2Block* block = Block2(mode);
  if (!AllLoaded2(block)) {
    return false;
  }
  if (block->save_screen.machine.state != ScreenState::kRunning &&
      At<OptionsScreen>(Global(kOptionsScreen))->page_closing != 0) {
    if (Global(kDialogStatus) == kDialogHidden) {
      return true;
    }
    if (!DialogTakesInput(g)) {
      return false;
    }
  }
  Queue(mode, kCancel);
  return false;
}

// The answer ForceExit leaves: built over the thunk's address on the stack,
// so its bytes 1 to 3 are the address's.
NextMode ExitAnswer(uint32_t thunk, uint32_t mode) {
  NextMode answer;
  answer.change = 1;
  answer.unknown_1[0] = uint8_t(thunk >> 16);
  answer.unknown_1[1] = uint8_t(thunk >> 8);
  answer.unknown_1[2] = uint8_t(thunk);
  answer.mode = mode;
  return answer;
}

// ModeType2::ForceExit (+32 slot 1): reasons 0 and 1 leave for the title, 2
// and 3 for mode 12, through Leaving.
void ForceExit2(Mode852* mode, uint32_t reason) {
  if (reason >= 4) {
    return;
  }
  SetModeStep(&mode->mode, ModeSlotThunks::kSlot13);
  if (reason >= 2) {
    Block2(mode)->next_mode = ExitAnswer(ModeSlotThunks::kSlot13, ModeTypes::kType12);
  } else {
    Block2(mode)->next_mode = ExitAnswer(ModeSlotThunks::kSlot13, ModeTypes::kTitle);
    Global(kTitleOpened) = 1;
  }
}

// ---- The type 5 (parking area) mode

ModeType5Block* Block5(Mode852* mode) { return At<ModeType5Block>(mode->unknown_848); }

FrontEndScreen* MachineOf5(ModeType5Block* block, int32_t index) {
  switch (index) {
    case ModeType5Block::kCarSettings:
      return &block->car_settings;
    case ModeType5Block::kDialog:
      return &block->dialog;
    case ModeType5Block::kLocation:
      return &block->location;
  }
  return nullptr;
}

FrontEndScreen* Shown5(ModeType5Block* block) {
  FrontEndScreen* screen = MachineOf5(block, block->shown);
  return screen != nullptr ? screen : reinterpret_cast<FrontEndScreen*>(guest::Host(0));
}

bool AllLoaded5(const ModeType5Block* block) {
  return block->location.movie_loaded == 1 && block->car_settings.movie_loaded == 1 &&
         block->dialog.movie_loaded == 1;
}

// ModeType5::FindShown
void FindShown5(ModeType5Block* block) {
  for (int32_t i = 0; i < 47; i++) {
    FrontEndScreen* screen = MachineOf5(block, i);
    if (screen == nullptr) {
      continue;
    }
    const uint32_t state = screen->machine.state;
    if (state == ScreenState::kRunning || state == ScreenState::kStarting) {
      block->shown = i;
    }
  }
}

// ModeType5::Init (slot 0): the block with its three screens; the location
// screen first.
void InitMode5(Guest& g, Mode852* mode) {
  constexpr uint32_t kStrings = 32763;
  guest::StackFrame frame(g.ctx, 128);
  g.Call(sub_8211AED0);  // UiMovies::Reset
  game::StringsLoad(g, At<game::StringTable>(uint32_t(Global(kStringTable))), kStrings);  // Strings::Load
  g.Call(sub_8209D850);  // Archive::WaitIdle
  mode->unknown_848 = AllocPages(g, sizeof(ModeType5Block));
  g.Call(sub_8222CD00, &Block5(mode)->location);      // LocationScreen::InitStates
  g.Call(sub_821B5D90, &Block5(mode)->car_settings);  // CarSettings::InitType5
  g.Call(sub_82224508, &Block5(mode)->dialog);        // Type5Dialog::Init
  ModeType5Block* block = Block5(mode);
  for (FrontEndScreen* screen : {&block->location, &block->car_settings, &block->dialog}) {
    AddMessageHandler(mode->mode.dispatcher(), &screen->machine);
  }
  block->first_shown = ModeType5Block::kLocation;
  block->shown = ModeType5Block::kLocation;
  for (FrontEndScreen* screen : {&block->location, &block->car_settings, &block->dialog}) {
    screen->open_at_start = 1;
    screen->deletes_movie = 0;
  }
  ScreenFadesFadeIn(int32_t(*At<i32_be>(kFadeInPasses)), 0, 0, 0, 0);
  g.Call(sub_82245470, 1u, 0u, -1);  // LoadingScreen::Show
  SetModeStepOnFrame(frame, &mode->mode, ModeSlotThunks::kSlot8);
}

// ModeType5::Interrupt (+32 slot 0): with the movies in, refused (1) while
// the dialog is open; else message 18.
bool Interrupt5(Mode852* mode) {
  constexpr uint32_t kDialogOpen = 9;
  constexpr uint32_t kInterrupt = 18;
  ModeType5Block* block = Block5(mode);
  if (!AllLoaded5(block)) {
    return false;
  }
  if (block->dialog.machine.state == kDialogOpen) {
    return true;
  }
  Queue(mode, kInterrupt);
  return false;
}

// ModeType5::ForceExit (+32 slot 1): as the type 2 mode's, through slot 14.
void ForceExit5(Mode852* mode, uint32_t reason) {
  if (reason >= 4) {
    return;
  }
  SetModeStep(&mode->mode, ModeSlotThunks::kSlot14);
  if (reason >= 2) {
    Block5(mode)->next_mode = ExitAnswer(ModeSlotThunks::kSlot14, ModeTypes::kType12);
  } else {
    Global(kTitleOpened) = 1;
    Block5(mode)->next_mode = ExitAnswer(ModeSlotThunks::kSlot14, ModeTypes::kTitle);
  }
}

// ModeType5::WaitForLoads (slot 8): the loading screen until the three
// movies are in; then the parking area's music and NextMode.
void WaitForLoads5(Guest& g, NextMode* answer, Mode852* mode) {
  guest::StackFrame frame(g.ctx, 128);
  ClearAnswer(answer);
  LoadingScreenRun(g, -1);
  if (AllLoaded5(Block5(mode))) {
    PlayCue(g, frame, 1, 3);
    LoadingScreenFinish(g, -1);
    *At<u32_be>(frame.Local(88)) = ModeSlotThunks::kNextMode;
    *At<u32_be>(frame.Local(92)) = 0;
    SetModeStep(&mode->mode, ModeSlotThunks::kNextMode);
  }
  Queue(mode, ModeMessage::kDraw);
  DispatchMode(g, &mode->mode);
}

// ModeType5::WaitForShown (slot 11): until the movies are in again.
void WaitForShown5(Guest& g, NextMode* answer, Mode852* mode) {
  guest::StackFrame frame(g.ctx, 112);
  ClearAnswer(answer);
  FindShown5(Block5(mode));
  if (AllLoaded5(Block5(mode))) {
    SetModeStepOnFrame(frame, &mode->mode, ModeSlotThunks::kNextMode);
  }
  Queue(mode, ModeMessage::kDraw);
  DispatchMode(g, &mode->mode);
}

// ModeType5::LeaveScreen (slot 12): the shown screen's leave.
void LeaveScreen5(Guest& g, NextMode* answer, Mode852* mode) {
  guest::StackFrame frame(g.ctx, 128);
  ClearAnswer(answer);
  FindShown5(Block5(mode));
  Queue(mode, ModeMessage::kCloseShown);
  DispatchMode(g, &mode->mode);
  SetModeStepOnFrame(frame, &mode->mode, ModeSlotThunks::kSlot11);
}

// ModeType5::Leaving (slot 14): every screen told to leave. Its wait looks at
// indexes 0 to 2 only, none of them a screen, so the answer (slot 13)
// follows at once.
void Leaving5(Guest& g, NextMode* answer, Mode852* mode) {
  guest::StackFrame frame(g.ctx, 128);
  ClearAnswer(answer);
  Queue(mode, ModeMessage::kLeaveAll);
  DispatchMode(g, &mode->mode);
  ModeType5Block* block = Block5(mode);
  for (int32_t i = 0; i < 3; i++) {
    FrontEndScreen* screen = MachineOf5(block, i);
    if (screen != nullptr && !HasGone(screen->machine.state)) {
      return;
    }
  }
  SetModeStepOnFrame(frame, &mode->mode, ModeSlotThunks::kSlot13);
}

// ModeType5::NextMode (slot 6): each tick the screens drawn and updated; the
// shown screen's 8 its leave, the location screen's 10 every screen's, 11
// the race, 13 the type 9 mode.
void NextMode5(Guest& g, NextMode* answer, Mode852* mode) {
  guest::StackFrame frame(g.ctx, 160);
  ClearAnswer(answer);
  FindShown5(Block5(mode));
  if (Shown5(Block5(mode))->machine.state == ScreenState::kLeaveAsked) {
    SetModeStepOnFrame(frame, &mode->mode, ModeSlotThunks::kSlot12);
  }
  if (Block5(mode)->location.machine.state == ScreenState::kLeaveAll) {
    Queue(mode, ModeMessage::kLeaveAll);
  }
  Queue(mode, ModeMessage::kDraw);
  Queue(mode, ModeMessage::kTick);
  DispatchMode(g, &mode->mode);
  ModeType5Block* block = Block5(mode);
  uint32_t next = 0;
  if (block->location.machine.state == ScreenState::kToRace) {
    next = ModeTypes::kRace;
  } else if (block->location.machine.state == 13) {
    next = ModeTypes::kType9;
  } else {
    return;
  }
  block->next_mode = BuildAnswer(frame, next);
  SetModeStepOnFrame(frame, &mode->mode, ModeSlotThunks::kSlot14);
}

// ---- The type 10 (replay theater) mode

ModeType10Block* Block10(Mode852* mode) { return At<ModeType10Block>(mode->unknown_848); }

// ModeType9::ForceExit and ModeType10::ForceExit (one folded body, +32 slot
// 1): as ModeType2's. Both blocks keep their answer at the same offset.
void ForceExit9And10(Mode852* mode, uint32_t reason) {
  if (reason >= 4) {
    return;
  }
  SetModeStep(&mode->mode, ModeSlotThunks::kSlot13);
  NextMode* answer = &Block10(mode)->next_mode;
  if (reason >= 2) {
    *answer = ExitAnswer(ModeSlotThunks::kSlot13, ModeTypes::kType12);
  } else {
    *answer = ExitAnswer(ModeSlotThunks::kSlot13, ModeTypes::kTitle);
    Global(kTitleOpened) = 1;
  }
}

FrontEndScreen* MachineOf10(ModeType10Block* block, uint32_t index) {
  switch (index) {
    case 0:
      return &block->theater;
    case 1:
      return &block->save_screen;
  }
  return nullptr;
}

FrontEndScreen* Shown10(ModeType10Block* block) {
  FrontEndScreen* screen = MachineOf10(block, block->shown);
  return screen != nullptr ? screen : reinterpret_cast<FrontEndScreen*>(guest::Host(0));
}

// ModeType10::FindShown
void FindShown10(ModeType10Block* block) {
  for (uint32_t i = 0; i < 2; i++) {
    const uint32_t state = MachineOf10(block, i)->machine.state;
    if (state == ScreenState::kRunning || state == ScreenState::kStarting) {
      block->shown = int32_t(i);
    }
  }
}

// ModeType10::Init (slot 0): the block with the theater and the save screen.
void InitMode10(Guest& g, Mode852* mode) {
  constexpr uint32_t kStrings = 11;
  guest::StackFrame frame(g.ctx, 112);
  g.Call(sub_8211AED0);  // UiMovies::Reset
  game::StringsLoad(g, At<game::StringTable>(uint32_t(Global(kStringTable))), kStrings);  // Strings::Load
  mode->unknown_848 = AllocPages(g, sizeof(ModeType10Block));
  g.Call(sub_82288030, Block10(mode));  // ReplayTheater::InitStates
  InitType10SaveScreen(g, &Block10(mode)->save_screen);
  ScreenFadesFadeIn(int32_t(*At<i32_be>(kFadeInPasses)), 0, 0, 0, 0);
  ModeType10Block* block = Block10(mode);
  AddMessageHandler(mode->mode.dispatcher(), &block->theater.machine);
  AddMessageHandler(mode->mode.dispatcher(), &block->save_screen.machine);
  block->first_shown = 0;
  block->shown = 0;
  for (FrontEndScreen* screen : {&block->theater, &block->save_screen}) {
    screen->open_at_start = 1;
    screen->deletes_movie = 0;
  }
  SetModeStepOnFrame(frame, &mode->mode, ModeSlotThunks::kSlot8);
}

// ReplayTheater::OnList (sub_822867F0): its list page shows.
bool TheaterOnList() { return At<ScreenPages>(Global(kTheaterPages))->page == 0; }

// ModeType10::Interrupt (+32 slot 0): with both movies in, refused (1) while
// the save screen isn't running and the theater is past its list page; else
// message 15.
bool Interrupt10(Mode852* mode) {
  constexpr uint32_t kInterrupt = 15;
  ModeType10Block* block = Block10(mode);
  if (block->theater.movie_loaded == 0 || block->save_screen.movie_loaded == 0) {
    return false;
  }
  if (block->save_screen.machine.state != ScreenState::kRunning && !TheaterOnList()) {
    return true;
  }
  Queue(mode, kInterrupt);
  return false;
}

// ModeType10::WaitForLoads (slot 8): until both movies are in; then the
// theater opened (message 5).
void WaitForLoads10(Guest& g, NextMode* answer, Mode852* mode) {
  constexpr uint32_t kOpenTheater = 5;
  guest::StackFrame frame(g.ctx, 112);
  ClearAnswer(answer);
  ModeType10Block* block = Block10(mode);
  if (block->theater.movie_loaded != 0 && block->save_screen.movie_loaded != 0) {
    SetModeStepOnFrame(frame, &mode->mode, ModeSlotThunks::kNextMode);
    Queue(mode, kOpenTheater);
  }
  Queue(mode, ModeMessage::kDraw);
  DispatchMode(g, &mode->mode);
}

// ModeType10::WaitForShown (slot 10): the loading screen until the shown
// screen's movie is in again.
void WaitForShown10(Guest& g, NextMode* answer, Mode852* mode) {
  guest::StackFrame frame(g.ctx, 128);
  ClearAnswer(answer);
  FindShown10(Block10(mode));
  LoadingScreenRun(g, -1);
  if (Shown10(Block10(mode))->movie_loaded == 1) {
    SetModeStepOnFrame(frame, &mode->mode, ModeSlotThunks::kNextMode);
  }
  Queue(mode, ModeMessage::kDraw);
  DispatchMode(g, &mode->mode);
}

// ModeType10::LeaveScreen (slot 11): the shown screen's leave.
void LeaveScreen10(Guest& g, NextMode* answer, Mode852* mode) {
  guest::StackFrame frame(g.ctx, 128);
  ClearAnswer(answer);
  FindShown10(Block10(mode));
  Queue(mode, ModeMessage::kCloseShown);
  DispatchMode(g, &mode->mode);
  SetModeStepOnFrame(frame, &mode->mode, ModeSlotThunks::kSlot10);
}

// ModeType10::NextMode (slot 6): each tick the screens drawn (unless the pad
// reader is held) and updated; the shown screen's 8 its leave, 10 every
// screen's, 11 the race, 14 the title, answered at once.
void NextMode10(Guest& g, NextMode* answer, Mode852* mode) {
  guest::StackFrame frame(g.ctx, 128);
  ClearAnswer(answer);
  FindShown10(Block10(mode));
  if (Shown10(Block10(mode))->machine.state == ScreenState::kLeaveAsked) {
    SetModeStepOnFrame(frame, &mode->mode, ModeSlotThunks::kSlot11);
  }
  if (Shown10(Block10(mode))->machine.state == ScreenState::kLeaveAll) {
    Queue(mode, ModeMessage::kLeaveAll);
  }
  if (Global(kPadReadHolds) == 0 && Global(kPadReadHolds + 4) == 0) {
    Queue(mode, ModeMessage::kDraw);
  }
  Queue(mode, ModeMessage::kTick);
  DispatchMode(g, &mode->mode);
  if (Shown10(Block10(mode))->machine.state == ScreenState::kToRace) {
    *answer = BuildAnswer(frame, ModeTypes::kRace);
  } else if (Shown10(Block10(mode))->machine.state == ScreenState::kToTitle) {
    Global(kTitleOpened) = 0;
    *answer = BuildAnswer(frame, ModeTypes::kTitle);
  }
}

// ModeType10::Leaving (slot 13): every screen told to leave; once both have
// gone, the answer (slot 12).
void Leaving10(Guest& g, NextMode* answer, Mode852* mode) {
  guest::StackFrame frame(g.ctx, 128);
  ClearAnswer(answer);
  Queue(mode, ModeMessage::kLeaveAll);
  DispatchMode(g, &mode->mode);
  ModeType10Block* block = Block10(mode);
  for (uint32_t i = 0; i < 47; i++) {
    FrontEndScreen* screen = MachineOf10(block, i);
    if (screen != nullptr && !HasGone(screen->machine.state)) {
      return;
    }
  }
  SetModeStepOnFrame(frame, &mode->mode, ModeSlotThunks::kSlot12);
}

}  // namespace

#define SBX_TYPE2_MODES_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                 \
  if (!On()) {                         \
    __imp__##name(ctx, base);          \
    return;                            \
  }                                    \
  Guest g(ctx, base);

// A delegate step: r3 the answer, r4 the mode; returns the answer.
#define SBX_MODE_STEP(name, function)                                 \
  extern "C" REX_FUNC(name) {                                         \
    SBX_TYPE2_MODES_FALLBACK(name)                                    \
    const uint32_t answer = ctx.r3.u32;                               \
    function(g, At<NextMode>(answer), At<Mode852>(ctx.r4.u32));       \
    ctx.r3.u64 = answer;                                              \
  }

// Mode::SlotNThunk: the mode's (r4) vtable slot with the answer (r3) and the
// mode, as the original's jump.
#define SBX_MODE_SLOT_THUNK(name, slot)                                  \
  extern "C" REX_FUNC(name) {                                            \
    SBX_TYPE2_MODES_FALLBACK(name)                                       \
    const uint32_t answer = ctx.r3.u32, mode = ctx.r4.u32;               \
    const u32_be* vtable = At<u32_be>(*At<u32_be>(mode));                \
    ctx.r3.u64 = g.CallAddress(vtable[slot], answer, mode);              \
  }

SBX_MODE_SLOT_THUNK(sub_8222D718, 8)
SBX_MODE_SLOT_THUNK(sub_8223B7E0, 9)
SBX_MODE_SLOT_THUNK(sub_8223B7D0, 10)
SBX_MODE_SLOT_THUNK(sub_8222D708, 11)
SBX_MODE_SLOT_THUNK(sub_8222D728, 12)
SBX_MODE_SLOT_THUNK(sub_8222D738, 13)
SBX_MODE_SLOT_THUNK(sub_8222D6F8, 14)

// ModeType2::MachineOf
extern "C" REX_FUNC(sub_82194B90) {
  SBX_TYPE2_MODES_FALLBACK(sub_82194B90)
  ctx.r3.u64 = AddressOf(MachineOf2(At<ModeType2Block>(ctx.r3.u32), ctx.r4.s32));
}

// ModeType2::MachineOf's case 0 (the hub: the block itself), split off by the
// recompiler at the jump table's first target.
extern "C" REX_FUNC(sub_82194BD0) {
  SBX_TYPE2_MODES_FALLBACK(sub_82194BD0)
}

// ModeType2::Resume (+32 slot 2): the hub's.
extern "C" REX_FUNC(sub_82194C88) {
  SBX_TYPE2_MODES_FALLBACK(sub_82194C88)
  Type2HubResume();
}

SBX_MODE_STEP(sub_82194C90, TearDown2)

// ModeType2::AllLoaded
extern "C" REX_FUNC(sub_82194D00) {
  SBX_TYPE2_MODES_FALLBACK(sub_82194D00)
  ctx.r3.u64 = AllLoaded2(At<ModeType2Block>(ctx.r3.u32)) ? 1 : 0;
}

// ModeType2::FindShown
extern "C" REX_FUNC(sub_82194DE8) {
  SBX_TYPE2_MODES_FALLBACK(sub_82194DE8)
  FindShown2(At<ModeType2Block>(ctx.r3.u32));
}

// ModeType2::Init
extern "C" REX_FUNC(sub_82194E48) {
  SBX_TYPE2_MODES_FALLBACK(sub_82194E48)
  InitMode2(g, At<Mode852>(ctx.r3.u32));
}

SBX_MODE_STEP(sub_821953B0, AfterLeaveScreen2)

// ModeType2::Interrupt: r3 the mode's +32 member.
extern "C" REX_FUNC(sub_82195428) {
  SBX_TYPE2_MODES_FALLBACK(sub_82195428)
  ctx.r3.u64 = Interrupt2(g, Mode852OfMember(ctx.r3.u32)) ? 1 : 0;
}

// ModeType2::ForceExit: r3 the mode's +32 member, r4 the reason.
extern "C" REX_FUNC(sub_82195500) {
  SBX_TYPE2_MODES_FALLBACK(sub_82195500)
  ForceExit2(Mode852OfMember(ctx.r3.u32), ctx.r4.u32);
}

SBX_MODE_STEP(sub_82195600, Restart2)
SBX_MODE_STEP(sub_821956D0, WaitForLoads2)
SBX_MODE_STEP(sub_82195858, LeaveScreen2)
SBX_MODE_STEP(sub_82195920, NextMode2)
SBX_MODE_STEP(sub_82195BD8, Leaving2)

// ModeType5::Resume (+32 slot 2): the location screen told it resumed.
extern "C" REX_FUNC(sub_8222D6E0) {
  SBX_TYPE2_MODES_FALLBACK(sub_8222D6E0)
  TheLocationScreen()->resumed = 1;
}

// ModeType5::FindShown
extern "C" REX_FUNC(sub_8222D7C0) {
  SBX_TYPE2_MODES_FALLBACK(sub_8222D7C0)
  FindShown5(At<ModeType5Block>(ctx.r3.u32));
}

// ModeType5::Init
extern "C" REX_FUNC(sub_8222D820) {
  SBX_TYPE2_MODES_FALLBACK(sub_8222D820)
  InitMode5(g, At<Mode852>(ctx.r3.u32));
}

// ModeType5::Interrupt
extern "C" REX_FUNC(sub_8222D988) {
  SBX_TYPE2_MODES_FALLBACK(sub_8222D988)
  ctx.r3.u64 = Interrupt5(Mode852OfMember(ctx.r3.u32)) ? 1 : 0;
}

// ModeType5::ForceExit
extern "C" REX_FUNC(sub_8222DA18) {
  SBX_TYPE2_MODES_FALLBACK(sub_8222DA18)
  ForceExit5(Mode852OfMember(ctx.r3.u32), ctx.r4.u32);
}

SBX_MODE_STEP(sub_8222DB08, WaitForLoads5)
SBX_MODE_STEP(sub_8222DC20, WaitForShown5)
SBX_MODE_STEP(sub_8222DD18, LeaveScreen5)
SBX_MODE_STEP(sub_8222DDE0, Leaving5)
SBX_MODE_STEP(sub_8222DF10, NextMode5)

// The type 9 and 10 modes' slot 12: the answer their block holds.
extern "C" REX_FUNC(sub_82285BE8) {
  SBX_TYPE2_MODES_FALLBACK(sub_82285BE8)
  *At<NextMode>(ctx.r3.u32) = Block10(At<Mode852>(ctx.r4.u32))->next_mode;
}

// ModeType10::FindShown
extern "C" REX_FUNC(sub_82285C08) {
  SBX_TYPE2_MODES_FALLBACK(sub_82285C08)
  FindShown10(At<ModeType10Block>(ctx.r3.u32));
}

// ModeType10::Init
extern "C" REX_FUNC(sub_82285C58) {
  SBX_TYPE2_MODES_FALLBACK(sub_82285C58)
  InitMode10(g, At<Mode852>(ctx.r3.u32));
}

// ModeType10::Interrupt
extern "C" REX_FUNC(sub_82285D80) {
  SBX_TYPE2_MODES_FALLBACK(sub_82285D80)
  ctx.r3.u64 = Interrupt10(Mode852OfMember(ctx.r3.u32)) ? 1 : 0;
}

// ModeType9::ForceExit and ModeType10::ForceExit: r3 the mode's +32 member, r4 the reason.
extern "C" REX_FUNC(sub_82285E38) {
  SBX_TYPE2_MODES_FALLBACK(sub_82285E38)
  ForceExit9And10(Mode852OfMember(ctx.r3.u32), ctx.r4.u32);
}

// ModeType10::Resume (+32 slot 2): message 16.
extern "C" REX_FUNC(sub_82285F28) {
  SBX_TYPE2_MODES_FALLBACK(sub_82285F28)
  constexpr uint32_t kResume = 16;
  Queue(Mode852OfMember(ctx.r3.u32), kResume);
}

SBX_MODE_STEP(sub_82285F78, WaitForLoads10)
SBX_MODE_STEP(sub_822860A8, WaitForShown10)
SBX_MODE_STEP(sub_822861A8, LeaveScreen10)
SBX_MODE_STEP(sub_82286270, NextMode10)
SBX_MODE_STEP(sub_822864E0, Leaving10)
