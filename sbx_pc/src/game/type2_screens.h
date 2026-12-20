// The type 2 mode (the career's garage menus), its screens and dialog, and the
// type 5 (parking area) and type 10 (replay theater) modes.

#pragma once

#include "game/front_end_screens.h"
#include "game/game_modes.h"
#include "game/guest_types.h"
#include "game/ui_movie_text.h"
#include "subtick/game_messages.h"

namespace game {

using guest::i32_be;
using guest::u32_be;

// ---- The modes (type2_modes.cpp)

// The delegate functions a mode's +4 delegate can hold: each calls the mode's
// vtable slot of that number with the answer and the mode.
struct ModeSlotThunks {
  static constexpr uint32_t kNextMode = 0x8214F480;  // Mode::NextModeThunk (slot 6)
  static constexpr uint32_t kSlot8 = 0x8222D718;
  static constexpr uint32_t kSlot9 = 0x8223B7E0;
  static constexpr uint32_t kSlot10 = 0x8223B7D0;
  static constexpr uint32_t kSlot11 = 0x8222D708;
  static constexpr uint32_t kSlot12 = 0x8222D728;
  static constexpr uint32_t kSlot13 = 0x8222D738;
  static constexpr uint32_t kSlot14 = 0x8222D6F8;
};

// The front-end modes' messages to their screens.
struct ModeMessage {
  static constexpr uint32_t kTick = 0;
  static constexpr uint32_t kDraw = 1;
  static constexpr uint32_t kCloseShown = 3;  // The shown screen's leave (its state 8).
  static constexpr uint32_t kLeaveAll = 4;
};

// The front-end screens' states the modes read.
struct ScreenState {
  static constexpr uint32_t kStarting = 4;
  static constexpr uint32_t kRunning = 5;
  static constexpr uint32_t kLeft = 6;
  static constexpr uint32_t kLeaveAsked = 8;
  static constexpr uint32_t kLeaveAll = 10;
  static constexpr uint32_t kToRace = 11;
  static constexpr uint32_t kToParkingArea = 12;
  static constexpr uint32_t kToTitle = 14;
  static constexpr uint32_t kToBoot = 20;
};

// The type 2 mode's block (Mode852::unknown_848, VirtualAlloc'd): its 14
// screens' machines (each a FrontEndScreen, some with fields of their own
// after it) and which screen shows. MachineOf's indexes in comments.
struct ModeType2Block {
  FrontEndScreen hub;                 // 0
  FrontEndScreen race_menu;           // 1
  uint8_t race_menu_fields[512];
  FrontEndScreen tuning;              // 2
  uint8_t tuning_fields[27192];
  FrontEndScreen power_graph;         // 9
  FrontEndScreen user_info;           // 10
  FrontEndScreen options;             // 7
  FrontEndScreen controller_options;  // 12
  FrontEndScreen car_settings;        // 3
  FrontEndScreen car_dealer;          // 4
  FrontEndScreen build_screen;        // 6
  FrontEndScreen dialog;              // 16
  FrontEndScreen plate_editor;        // 26
  FrontEndScreen garage_screen;       // 5
  FrontEndScreen save_screen;         // 44
  i32_be shown;        // FindShown's: the screen starting or running.
  i32_be first_shown;  // The screen the mode opens first.
  uint8_t unknown_162672[4];
  NextMode next_mode;  // Answered by TearDown.
  uint8_t unknown_162684[4];
};
GUEST_OFFSET(ModeType2Block, race_menu, 9640);
GUEST_OFFSET(ModeType2Block, tuning, 19792);
GUEST_OFFSET(ModeType2Block, power_graph, 56624);
GUEST_OFFSET(ModeType2Block, user_info, 66264);
GUEST_OFFSET(ModeType2Block, options, 75904);
GUEST_OFFSET(ModeType2Block, controller_options, 85544);
GUEST_OFFSET(ModeType2Block, car_settings, 95184);
GUEST_OFFSET(ModeType2Block, car_dealer, 104824);
GUEST_OFFSET(ModeType2Block, build_screen, 114464);
GUEST_OFFSET(ModeType2Block, dialog, 124104);
GUEST_OFFSET(ModeType2Block, plate_editor, 133744);
GUEST_OFFSET(ModeType2Block, garage_screen, 143384);
GUEST_OFFSET(ModeType2Block, save_screen, 153024);
GUEST_OFFSET(ModeType2Block, shown, 162664);
GUEST_OFFSET(ModeType2Block, next_mode, 162676);
GUEST_SIZE(ModeType2Block, 162688);

// The type 5 (parking area) mode's block: the car settings, the location
// screen and the dialog.
struct ModeType5Block {
  static constexpr int32_t kCarSettings = 3;
  static constexpr int32_t kDialog = 16;
  static constexpr int32_t kLocation = 21;

  FrontEndScreen car_settings;
  FrontEndScreen location;
  FrontEndScreen dialog;
  i32_be shown;
  i32_be first_shown;
  NextMode next_mode;
  uint8_t unknown_28936[4];
};
GUEST_OFFSET(ModeType5Block, location, 9640);
GUEST_OFFSET(ModeType5Block, dialog, 19280);
GUEST_OFFSET(ModeType5Block, shown, 28920);
GUEST_OFFSET(ModeType5Block, next_mode, 28928);
GUEST_SIZE(ModeType5Block, 28940);

// The type 10 (replay theater) mode's block: the theater and the save
// screen.
struct ModeType10Block {
  FrontEndScreen theater;      // 0
  FrontEndScreen save_screen;  // 1
  i32_be shown;
  i32_be first_shown;
  uint8_t unknown_19288[4];
  NextMode next_mode;  // Answered by the mode's slot 12.
};
GUEST_OFFSET(ModeType10Block, save_screen, 9640);
GUEST_OFFSET(ModeType10Block, shown, 19280);
GUEST_OFFSET(ModeType10Block, next_mode, 19292);
GUEST_SIZE(ModeType10Block, 19300);

// ---- The hub (type2_hub.cpp)

// Type2Hub::InitStates (sub_8218E720), SelectCarSettings (sub_8218D228) and
// Resume (sub_8218BC38).
void InitType2Hub(guest::Guest& g, FrontEndScreen* screen);
void Type2HubSelectCarSettings();
void Type2HubResume();
// Type2Hub::FadeOut (sub_82220B28): true once the fade has run, `started`
// its word. (Type2Hub::FreeImage: race_screens.h.)
bool Type2HubFadeOut(guest::Guest& g, guest::u32_be* started);
// Type2Hub::ImagesLoadedA and B (sub_8218C0F8, sub_8218C140): every image of
// the hub data's first or second list is in.
bool Type2HubFirstImagesLoaded(uint32_t hub);
bool Type2HubSecondImagesLoaded(uint32_t hub);

// HelpLine::Set (sub_82197948, car_dealer.cpp): scene 17's help line of
// movie 4.
void HelpLineSet(guest::Guest& g, uint32_t string);

// ---- The screens (type2_screens.cpp)

// The machines' InitStates: the spec sheet (PowerGraphScreen2, sub_821B7580;
// type 12's, sub_821B7B60), the plate editor (sub_821997B0) and the build
// screen (sub_8219FBE0).
void SpecSheetInitStates(guest::Guest& g, FrontEndScreen* machine);
void SpecSheet12InitStates(guest::Guest& g, FrontEndScreen* machine);
void PlateEditorInitStates(guest::Guest& g, FrontEndScreen* machine);
void BuildScreenInitStates(guest::Guest& g, FrontEndScreen* machine);
// BuildScreen's pages (sub_8219D3E0, sub_8219D568, sub_8219D6E8, sub_82199E28)
// and LeavePage (sub_8219A8C8).
void BuildGroupsPage(guest::Guest& g);
void BuildBuildsPage(guest::Guest& g);
void BuildBuildPage(guest::Guest& g);
void BuildDetailsPage(guest::Guest& g);
void BuildLeavePage(guest::Guest& g, MessageDispatcher* dispatcher);

// ---- Shared by the screens

// A screen's step: called with the pages' started word, true once done.
using ScreenStep = bool (*)(guest::Guest& g, u32_be* started);

// The screens' Update: the pages' step run (a step past -1 below 0 counts
// as done); once done the next page shows, or the queued step starts.
// False when no step was running. The pages are read again after the step,
// as the originals do.
template <typename RunStep>
bool RunPagesStep(uint32_t pages_global, RunStep run_step) {
  ScreenPages* pages = guest::At<ScreenPages>(*guest::At<u32_be>(pages_global));
  const int32_t step = pages->pending;
  if (step == kNoPage) {
    return false;
  }
  if (step >= 0) {
    const bool done = run_step(step, &pages->unknown_24);
    pages = guest::At<ScreenPages>(*guest::At<u32_be>(pages_global));
    if (!done) {
      return true;
    }
  }
  if (pages->pending_after == kNoPage) {
    pages->page = pages->next;
    pages->pending = kNoPage;
  } else {
    pages->pending = pages->pending_after;
    pages->pending_after = kNoPage;
    pages->unknown_20 = 0;
  }
  pages->unknown_24 = 0;
  return true;
}

// UiMovie::Run (sub_8211E378): 0 once the animation playing has ended.
inline uint32_t RunUiMovie(guest::Guest& g, UiMovie* movie) {
  return UiMovieRun(g, movie, 0u);
}

// The mode's next-mode delegate set to one of the slot thunks.
inline void SetModeStep(Mode* mode, uint32_t thunk) {
  mode->member_vtable = ModeDelegate::kVtable;
  mode->delegate_object = guest::AddressOf(mode);
  mode->delegate_function = thunk;
  mode->delegate_adjustment = 0;
  mode->member = guest::AddressOf(&mode->member_vtable);
}

// GameMessages::Dispatch (subtick's wrapper) on the mode's dispatcher.
inline void DispatchMode(guest::Guest& g, Mode* mode) {
  subtick::DispatchGameMessages(g, guest::AddressOf(mode->dispatcher()));
}

}  // namespace game
