// The type 2 mode's spec sheet, license plate editor and build screen:
// their machines, set-ups and leaves. Each screen's
// pages, menu and data are globals its Create allocates.

#include <cmath>
#include <cstdint>
#include <iterator>

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/c_runtime.h"
#include "game/car_makers.h"
#include "game/car_screens.h"
#include "game/data_tables.h"
#include "game/fixed_list.h"
#include "game/front_end_movies.h"
#include "game/front_end_screens.h"
#include "game/game_modes.h"
#include "game/menu.h"
#include "game/mode_tick.h"
#include "game/race_overlays.h"
#include "game/race_screens.h"
#include "game/rival_list.h"
#include "game/save_data.h"
#include "game/save_interface.h"
#include "game/stand_models.h"
#include "game/type2_screens.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movies.h"
#include "game/career.h"
#include "game/ui_movie_text.h"
#include "game/xapi.h"
#include "renderer/buffers.h"


namespace {

using namespace game;
using guest::AddressOf;
using guest::At;
using guest::Guest;


constexpr uint32_t kFadeInPasses = 0x82001BE4;  // Read-only.

// The front-end screens' states (their machines' shared shape).
enum ScreenMachineState : uint32_t {
  kLoadMovie = 1,
  kStart = 4,
  kLeaving = 7,
  kWaiting = 9,
};

// Messages to the mode.
constexpr uint32_t kLeaveMessage = 4;
constexpr uint32_t kBackToHubMessage = 6;

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }

// A screen's page object as the screens' Create makes it.
ScreenPages* NewPages(Guest& g, uint32_t global) {
  Global(global) = AllocPages(g, sizeof(ScreenPages));
  ScreenPages* pages = At<ScreenPages>(Global(global));
  pages->next = 0;
  pages->page = 0;
  pages->unknown_8 = 0;
  pages->unknown_24 = 0;
  pages->unknown_20 = kNoPage;
  pages->pending = kNoPage;
  return pages;
}

// A row cursor over rows 0 to `last_row`.
void NewMenuCursor(Guest& g, uint32_t global, int32_t last_row) {
  Global(global) = AllocPages(g, sizeof(MenuCursor));
  MenuCursor* menu = At<MenuCursor>(Global(global));
  menu->first_row = 0;
  menu->wraps = 0;
  menu->row = 0;
  menu->previous_row = 0;
  menu->last_row = last_row;
  menu->moved = 0;
  menu->wrapped = 0;
  menu->unknown_48 = 0;
  menu->unknown_52 = 0;
  menu->side = 0;
  menu->player = 0;
  menu->up_down_locked = 0;
  menu->left_right_step_rows = 0;
  menu->shoulders_step_rows = 0;
}

// A menu list (MenuList::MenuList's two words).
void NewMenuList(Guest& g, uint32_t global) {
  constexpr uint32_t kMenuListBytes = 72;
  Global(global) = AllocPages(g, kMenuListBytes);
  MenuList* list = At<MenuList>(Global(global));
  if (list != nullptr) {
    list->enabled = 0;
    list->unknown_60 = 0;
  }
}

// The screens' Create ends: the movie loaded first when the mode opens the
// screen at once, else the screen waits for its message.
void SetFirstState(FrontEndScreen* machine) {
  machine->machine.state = machine->open_at_start != 0 ? kLoadMovie : kWaiting;
}

// The screens' WaitForLoad: the movie loaded, then started (or waiting when
// the mode opens it later).
void WaitForScreenMovie(FrontEndScreen* machine, uint32_t movie) {
  if (machine->movie_loaded == 0 && MovieLoaded(movie)) {
    machine->movie_loaded = 1;
  }
  if (machine->movie_loaded != 0) {
    machine->machine.state = machine->open_at_start != 0 ? kWaiting : kStart;
  }
}

// The screens' Close: the movie finished and deleted, every screen told to
// leave.
void CloseScreen(Guest& g, FrontEndScreen* machine, MessageDispatcher* dispatcher, uint32_t movie) {
  machine->machine.state = kLeaving;
  FinishMovie(g, FindMovie(movie));
  DeleteMovie(g, movie);
  QueueMessage(dispatcher, kLeaveMessage);
}

// The three blocks freed and their globals cleared.
void FreeBlocks(Guest& g, const uint32_t (&globals)[3]) {
  for (uint32_t global : globals) {
    FreePages(g, Global(global));
  }
  for (uint32_t global : globals) {
    Global(global) = 0;
  }
}

// ---- The spec sheet (the type 2 mode's power graph screen)

constexpr uint32_t kSpecPages = 0x826C7F0C;
constexpr uint32_t kSpecMenu = 0x826C7F10;
constexpr uint32_t kSpecData = 0x826C7F14;
constexpr uint32_t kSpecMovie = 9;
constexpr uint32_t kSpecAsset = 22549;
constexpr uint32_t kSpecDataBytes = 1952;

ScreenPages* SpecPages() { return At<ScreenPages>(Global(kSpecPages)); }
SpecSheetData* SpecData() { return At<SpecSheetData>(Global(kSpecData)); }

// PowerGraphScreen::Create
void CreateSpecSheet(Guest& g, FrontEndScreen* machine) {
  constexpr int32_t kLastRow = 7;
  machine->movie_loaded = 0;
  NewPages(g, kSpecPages);
  NewMenuCursor(g, kSpecMenu, kLastRow);
  Global(kSpecData) = AllocPages(g, kSpecDataBytes);
  SpecSheetData* data = SpecData();
  data->movie_ready = 0;
  data->graph_shown = 0;
  data->next_state = PowerGraphData::kNoState;
  SetFirstState(machine);
}

// PowerGraphScreen::WaitForLoad: once its movie is in, the data past its
// first 16 bytes cleared and the screen waits for its message.
void WaitForSpecSheet(Guest& g, FrontEndScreen* machine) {
  constexpr uint32_t kClearFrom = 16;
  if (machine->movie_loaded == 0) {
    if (MovieLoaded(kSpecMovie)) {
      machine->movie_loaded = 1;
    }
    return;
  }
  SpecData()->movie_ready = 1;
  SpecData()->graph_shown = 0;
  game::crt::FillMemory(Global(kSpecData) + kClearFrom, 0u, kSpecDataBytes - kClearFrom);  // memset
  machine->machine.state = kWaiting;
}

// PowerGraphScreen::Open (message 24): the open step, or the movie loaded
// first.
void OpenSpecSheet(FrontEndScreen* machine) {
  if (machine->movie_loaded != 0) {
    StartTransition(SpecPages(), 0, kNoPage, 0);
    machine->machine.state = kStart;
  } else {
    machine->machine.state = kLoadMovie;
  }
}

// PowerGraphScreen::Page0: back (or the button its opener uses) closes it,
// message 25.
void SpecSheetPage0(Guest& g, MessageDispatcher* dispatcher) {
  constexpr uint32_t kSpecButton = 163;
  constexpr uint32_t kClosing = 25;
  constexpr uint32_t kSoundBack = 2;
  MenuCursorUpdate(g, At<MenuCursor>(Global(kSpecMenu)));
  const uint32_t opened_by = SpecData()->opened_by;
  bool close = false;
  if (opened_by < 1) {
    close = MenuCursorPressed(g, At<MenuCursor>(Global(kSpecMenu)), kMenuCancel) ||
            MenuCursorPressed(g, At<MenuCursor>(Global(kSpecMenu)), kSpecButton);
  } else if (opened_by < 3) {
    close = MenuCursorPressed(g, At<MenuCursor>(Global(kSpecMenu)), kMenuCancel) ||
            MenuCursorPressed(g, At<MenuCursor>(Global(kSpecMenu)), kMenuAccept);
  }
  if (!close) {
    return;
  }
  StartTransition(SpecPages(), 1, kNoPage, 1);
  QueueMessage(dispatcher, kClosing);
  PlayMenuSound(g, kSoundBack);
}

// PowerGraphScreen::Page1: closed; the screen waits again (message 26).
void SpecSheetPage1(MessageDispatcher* dispatcher) {
  constexpr uint32_t kClosed = 26;
  SpecData()->next_state = int32_t(kWaiting);
  QueueMessage(dispatcher, kClosed);
}

// PowerGraphScreen::Draw
void DrawSpecSheet(Guest& g, MessageDispatcher* dispatcher) {
  switch (SpecPages()->page) {
    case 0:
      SpecSheetPage0(g, dispatcher);
      break;
    case 1:
      SpecSheetPage1(dispatcher);
      break;
  }
}

// PowerGraphScreen::Close: the movie deleted, every screen told to leave.
void CloseSpecSheet(Guest& g, FrontEndScreen* machine, MessageDispatcher* dispatcher) {
  machine->machine.state = kLeaving;
  DeleteMovie(g, kSpecMovie);
  QueueMessage(dispatcher, kLeaveMessage);
}

constexpr Transition kSpecSheetTransitions[] = {
    {0, 1, 0x821B6638, 0},                     // Create
    {1, 1, 0x8224DCF8, 2},                     // OpenMovie
    {2, 1, 0x821B6EA0, 0},                     // WaitForLoad
    {4, 1, Transition::kDoNothing, 5},
    {5, 1, 0x821B6DE0, 0},                     // Draw
    {5, 0, 0x821B7408, 0},                     // SpecSheet::Update
    {5, 5, Transition::kDoNothing, 8},
    {8, 3, 0x82274630, 0},                     // ScreenMachine::Wait
    {9, 24, 0x821B6750, 0},                    // Open
    {5, 4, 0x821B6838, 0},                     // Close
    {9, 4, 0x821B6838, 0},
    {7, 4, 0x821B65D0, 6},                     // Destroy
};

// The type 12 mode's spec sheet (PowerGraphScreen12::InitStates, sub_821B7B60):
// its own draw (SpecSheet::Draw12) and opening message (34).
constexpr Transition kSpecSheet12Transitions[] = {
    {0, 1, 0x821B6638, 0},                     // Create
    {1, 1, 0x8224DCF8, 2},                     // OpenMovie
    {2, 1, 0x821B6EA0, 0},                     // WaitForLoad
    {4, 1, Transition::kDoNothing, 5},
    {5, 1, 0x821B6E40, 0},                     // Draw
    {5, 0, 0x821B7408, 0},                     // SpecSheet::Update
    {8, 3, 0x82274630, 0},                     // ScreenMachine::Wait
    {9, 34, 0x821B6750, 0},                    // Open
    {5, 4, 0x821B6838, 0},                     // Close
    {9, 4, 0x821B6838, 0},
    {7, 4, 0x821B65D0, 6},                     // Destroy
};
constexpr FunctorSlots kSpecSheet12Slots[] = {
    {420, 452}, {388, 740}, {196, 548}, {324, 676}, {260, 612}, {132, 484},
    {164, 516}, {228, 580}, {292, 644}, {356, 708}, {100, 772}};
constexpr uint32_t kSpecSheet12Frame = 848;

// The three screens' InitStates share their frame's layout.
constexpr FunctorSlots kInitStatesSlots[] = {
    {452, 484}, {164, 548}, {420, 804}, {228, 612}, {356, 740}, {292, 676},
    {132, 516}, {196, 580}, {260, 644}, {324, 708}, {388, 772}, {100, 836}};
constexpr uint32_t kInitStatesFrame = 912;

// ---- The license plate editor

constexpr uint32_t kPlatePages = 0x826C7ED8;
constexpr uint32_t kPlateMenu = 0x826C7EDC;
constexpr uint32_t kPlateMovie = 26;
constexpr uint32_t kPlateAsset = 22555;

PlateEditorData* PlateData() { return At<PlateEditorData>(Global(kPlateEditorData)); }

// PlateEditor::Create
void CreatePlateEditor(Guest& g, FrontEndScreen* machine) {
  constexpr uint32_t kDataBytes = 64;
  machine->movie_loaded = 0;
  NewPages(g, kPlatePages);
  NewMenuList(g, kPlateMenu);
  Global(kPlateEditorData) = AllocPages(g, kDataBytes);
  PlateData()->movie_ready = 0;
  PlateData()->next_state = PowerGraphData::kNoState;
  SetFirstState(machine);
}

// PlateEditor::CharLineKind: 0 with nothing entered; for a line ending in
// character 10, 2 when it has three characters (else 0); otherwise 1.
uint32_t CharLineKind(const i32_be* chars) {
  constexpr int32_t kRegionEnd = 10;
  const uint32_t length = PlateData()->line_length;
  if (length == 0) {
    return 0;
  }
  if (chars[length - 1] == kRegionEnd) {
    return length == 3 ? 2 : 0;
  }
  return 1;
}

// PlateEditor::ResetMovie
void ResetPlateMovie(Guest& g) {
  constexpr uint32_t kResetAnimation = 35;
  UiMovie* movie = FindMovie(kPlateMovie);
  PlateData()->animation = kResetAnimation;
  ResetPose(g, movie);
}

UiMovie* PlateMovie() { return FindMovie(kPlateMovie); }
MenuList* PlateMenu() { return At<MenuList>(Global(kPlateMenu)); }
ScreenPages* PlatePages() { return At<ScreenPages>(Global(kPlatePages)); }
int32_t PlateRow() { return int32_t(uint32_t(PlateMenu()->selection)); }

// A scene's child counted from a group node's first child.
MovieNode* GroupChild(UiMovie* movie, int32_t scene, const MovieGroup* group, int32_t i) {
  return UiMovieFindNode(movie, scene, group->first_child + i);
}
const MovieGroup* FindGroup(UiMovie* movie, int32_t scene, int32_t child) {
  return reinterpret_cast<const MovieGroup*>(UiMovieFindNode(movie, scene, child));
}
using game::SetPictureFrame;

// The cells' named animations: the region grid's (3 a row), the digit
// grid's (4 a row), the kana grid's (10 a row), the confirmation's.
int32_t RegionCellNamed() { return PlateData()->column + PlateRow() * 3 + 2; }
int32_t DigitCellNamed() { return PlateData()->column + PlateRow() * 4 + 15; }
int32_t KanaCellNamed() { return PlateData()->column + PlateRow() * 10 + 28; }
constexpr int32_t kConfirmNamed = 61;

// PlateEditor::FinishRegionAnim and FinishDigitAnim
void FinishRegionAnim(Guest& g) {
  UiMovie* movie = PlateMovie();
  FinishNamed(g, movie, RegionCellNamed());
}
void FinishDigitAnim(Guest& g) {
  UiMovie* movie = PlateMovie();
  FinishNamed(g, movie, DigitCellNamed());
}

// The two arrows (nodes 8 and 9) hidden.
void HideArrows(UiMovie* movie) {
  MovieNode* left = UiMovieFindNode(movie, -1, 8);
  MovieNode* right = UiMovieFindNode(movie, -1, 9);
  left->visible = 0;
  right->visible = 0;
}

// PlateEditor::ShowDigitCells: the digit grid's cells 0 to 9, the rest
// cleared; the arrows hidden.
void ShowDigitCells(Guest& g) {
  constexpr uint32_t kNumberString = 8;
  UiMovie* movie = PlateMovie();
  const MovieGroup* grid = FindGroup(movie, 4, 0);
  for (int32_t i = 0; i < grid->child_count; i++) {
    const int32_t child = grid->first_child + i;
    if (i < 10) {
      UiMovieSetText(g, movie, 4, child, kNumberString, uint64_t(uint32_t(i)));
    } else {
      UiMovieClearText(g, movie, 4, child);
    }
  }
  HideArrows(movie);
}

// PlateEditor::ShowCharLine: the kana line's cells colored by the line's
// kind (CharLineKind): 0 the first cell marked, 1 the eleventh, 2 both.
void ShowCharLine(Guest& g, uint32_t kind) {
  constexpr uint32_t kMarked = 2;
  UiMovie* movie = PlateMovie();
  const MovieGroup* line = FindGroup(movie, 4, 2);
  if (kind >= 3) {
    return;
  }
  for (int32_t i = 0; i < line->child_count; i++) {
    MovieNode* cell = GroupChild(movie, 4, line, i);
    const bool marked = kind == 0 ? i == 0 : kind == 1 ? i == 10 : (i == 10 || i == 0);
    game::UiMovieSetColor(cell, marked ? kMarked : 0u);  // UiMovie::SetColor
  }
}

// PlateEditor::ShowConfirmCells: the confirmation's rows (strings 270 on);
// the arrows hidden.
void ShowConfirmCells(Guest& g) {
  constexpr uint32_t kFirstString = 270;
  UiMovie* movie = PlateMovie();
  const MovieGroup* rows = FindGroup(movie, 6, 0);
  for (int32_t i = 0; i < rows->child_count; i++) {
    UiMovieSetText(g, movie, 6, rows->first_child + i, kFirstString + uint32_t(i));
  }
  HideArrows(movie);
}

// PlateEditor::ShowRegion and ShowKana: the plate's region and kana pictures.
void ShowRegion(int32_t region) { SetPictureFrame(UiMovieFindNode(PlateMovie(), 2, 0), uint32_t(region)); }
void ShowKana(int32_t kana) { SetPictureFrame(UiMovieFindNode(PlateMovie(), 2, 1), uint32_t(kana)); }

// PlateEditor::ShowDigits: the plate's three small digits (10 hides one).
void ShowDigits(const i32_be* digits) {
  constexpr int32_t kNone = 10;
  UiMovie* movie = PlateMovie();
  const MovieGroup* cells = FindGroup(movie, 2, 3);
  for (int32_t i = 0; i < cells->child_count; i++) {
    const int32_t digit = digits[i];
    MovieNode* cell = GroupChild(movie, 2, cells, i);
    if (digit != kNone) {
      SetPictureFrame(cell, uint32_t(digit));
      cell->visible = 1;
    } else {
      cell->visible = 0;
    }
  }
}

// PlateEditor::ShowNumber: the plate's four large digits; the dash shown
// unless the first is none.
void ShowNumber(const i32_be* digits) {
  constexpr int32_t kNone = 10;
  UiMovie* movie = PlateMovie();
  const MovieGroup* cells = FindGroup(movie, 2, 2);
  for (int32_t i = 0; i < 4; i++) {
    const int32_t digit = digits[i];
    SetPictureFrame(GroupChild(movie, 2, cells, i), uint32_t(digit));
  }
  MovieNode* dash = UiMovieFindNode(movie, 2, 9);
  dash->visible = digits[0] != kNone ? 1 : 0;
}

// PlateEditor::ShowPlate: a plate's region, digits, kana and number (the
// digits widened on the stack).
void ShowPlate(Guest& g, const int8_t* plate) {
  guest::StackFrame frame(g.ctx, 128);
  i32_be* digits = At<i32_be>(frame.Local(80));
  i32_be* number = At<i32_be>(frame.Local(96));
  for (int i = 0; i < 3; i++) {
    digits[i] = plate[2 + i];
  }
  for (int i = 0; i < 4; i++) {
    number[i] = plate[6 + i];
  }
  ShowRegion(plate[1]);
  ShowDigits(digits);
  ShowKana(plate[5]);
  ShowNumber(number);
}

// PlateEditor::MarkField: field `field` of the plate's outline shown.
void MarkField(int32_t field) {
  UiMovie* movie = PlateMovie();
  const MovieGroup* fields = FindGroup(movie, 1, 0);
  for (int32_t i = 0; i < fields->child_count; i++) {
    GroupChild(movie, 1, fields, i)->visible = i == field ? 1 : 0;
  }
}

// ---- The editor's pages: r3 the mode

constexpr uint32_t kPlateDone = 29;
enum PlateTransition : int32_t {
  kNumberMoved = 16,
  kNumberCell = 17,
  kNumberBack = 18,
  kConfirmMoved = 21,
  kConfirmBack = 22,
  kPlateFinished = 23,
};
enum PlateNumberStep : int32_t { kNumberNext = 15 };

// MenuList::Update, Accepted, Cancelled and StartPressed.
void UpdatePlateMenu(Guest& g) { game::MenuListUpdate(g, PlateMenu()); }
bool PlateAccepted(Guest& g) { return game::MenuListAccepted(g, PlateMenu()); }
bool PlateCancelled(Guest& g) { return game::MenuListCancelled(g, PlateMenu()); }
bool PlateStart(Guest& g) { return game::MenuListStartPressed(g, PlateMenu()); }

// The number's digit being entered set from the grid.
void SetNumberDigit() {
  PlateEditorData* data = PlateData();
  data->plate[6 + data->line_length] = int8_t(data->column + PlateRow() * 4);
}

// The plate finished (message 29).
void FinishPlate(MessageDispatcher* mode) {
  StartTransition(PlatePages(), kPlateFinished, kNoPage, kNoPage);
  QueueMessage(mode, kPlateDone);
}

// PlateEditor::CharsPage (the number's page): accept sets the digit and goes
// on (the fourth finishes the plate), back goes back (from the first, to the
// kana); start sets it and finishes; a move moves the cursor.
void PlateNumberPage(Guest& g, MessageDispatcher* mode) {
  constexpr int32_t kLastDigit = 3;
  constexpr int32_t kKanaPage = 2;
  constexpr int32_t kNumberPage = 3;
  UpdatePlateMenu(g);
  if (PlateAccepted(g)) {
    PlayMenuSound(g, 0);
    SetNumberDigit();
    if (PlateData()->line_length == kLastDigit) {
      FinishPlate(mode);
      return;
    }
    PlateData()->line_length = PlateData()->line_length + 1;
    StartTransition(PlatePages(), kNumberCell, kNumberNext, kNumberPage);
  } else if (PlateCancelled(g)) {
    PlayMenuSound(g, 2);
    if (PlateData()->line_length == 0) {
      StartTransition(PlatePages(), kNumberBack, kNoPage, kKanaPage);
      return;
    }
    PlateData()->line_length = PlateData()->line_length - 1;
    StartTransition(PlatePages(), kNumberCell, kNumberNext, kNumberPage);
  } else if (PlateStart(g)) {
    PlayMenuSound(g, 0);
    SetNumberDigit();
    FinishPlate(mode);
  } else if (PlateMenu()->unknown_24[0] != 0 || PlateMenu()->unknown_24[1] != 0) {
    StartTransition(PlatePages(), kNumberMoved, kNoPage, kNumberPage);
    PlayMenuSound(g, 4);
  }
}

// PlateEditor::ConfirmPage: accept keeps the row picked and finishes; back
// returns (page 14); a move moves the cursor.
void PlateConfirmPage(Guest& g, MessageDispatcher* mode) {
  constexpr int32_t kBackPage = 14;
  constexpr int32_t kConfirmPage = 4;
  UpdatePlateMenu(g);
  if (PlateAccepted(g)) {
    PlayMenuSound(g, 0);
    PlateData()->confirm_row = PlateMenu()->selection;
    FinishPlate(mode);
  } else if (PlateCancelled(g)) {
    PlayMenuSound(g, 2);
    StartTransition(PlatePages(), kConfirmBack, kNoPage, kBackPage);
  }
  if (PlateMenu()->unknown_24[0] != 0) {
    StartTransition(PlatePages(), kConfirmMoved, kNoPage, kConfirmPage);
    PlayMenuSound(g, 4);
  }
}

// ---- The editor's transitions: r3 the started word, true once done

// The cell's named animation played and looped.
void LoopCell(Guest& g, UiMovie* movie, int32_t named) {
  PlayNamed(g, movie, named);
  LoopNamed(movie, named);
}

// The scene's marker shown (its alpha 1).
void ShowMarker(Guest& g, UiMovie* movie, int32_t scene) {
  constexpr uint32_t kOpaque = 0x82000A20;  // 1.0, read-only.
  MovieNode* marker = UiMovieFindNode(movie, scene, 1);
  g.ctx.fpscr.disableFlushMode();
  marker->alpha = float(*At<guest::f32_be>(kOpaque));
}

// Transition1: the region grid in: the cell's, the grid's (0) and the
// frame's (67) animations looped, the marker shown.
bool PlateRegionsIn(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    LoopCell(g, movie, RegionCellNamed());
    LoopCell(g, movie, 0);
    LoopCell(g, movie, 67);
    ShowMarker(g, movie, 3);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// Transition2: the region's cell looped, the marker shown.
bool PlateRegionCell(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    LoopCell(g, movie, RegionCellNamed());
    ShowMarker(g, movie, 3);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// Transition4: the region grid out (named 66); done once the movie stops.
bool PlateRegionsOut(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    FinishNamed(g, movie, RegionCellNamed());
    FinishNamed(g, movie, 0);
    FinishNamed(g, movie, 67);
    FinishMovie(g, movie);
    PlayNamed(g, movie, 66);
    *started = 1;
  }
  return RunUiMovie(g, movie) == 0;
}

// Transition6: the digit's cell looped, the marker shown.
bool PlateDigitCell(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    LoopCell(g, movie, DigitCellNamed());
    ShowMarker(g, movie, 4);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// Transition11: the kana's cell looped.
bool PlateKanaCell(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    LoopCell(g, movie, KanaCellNamed());
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// Transition16: the confirmation's row looped.
bool PlateConfirmCell(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    LoopCell(g, movie, kConfirmNamed + PlateRow());
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// Transition17: the confirmation's cursor moved: the old row's animation
// finished, the new one's looped.
bool PlateConfirmMoved(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    const int32_t row = PlateRow();
    FinishNamed(g, movie, kConfirmNamed + int32_t(uint32_t(PlateMenu()->previous_selection)));
    LoopCell(g, movie, kConfirmNamed + row);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// Transition19: done: every animation finished, nodes 3 to 7 hidden.
bool PlateDone(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    FinishMovie(g, movie);
    MovieNode* n7 = UiMovieFindNode(movie, -1, 7);
    MovieNode* n6 = UiMovieFindNode(movie, -1, 6);
    MovieNode* n5 = UiMovieFindNode(movie, -1, 5);
    MovieNode* n3 = UiMovieFindNode(movie, -1, 3);
    MovieNode* n4 = UiMovieFindNode(movie, -1, 4);
    n7->visible = 0;
    n6->visible = 0;
    n5->visible = 0;
    n3->visible = 0;
    n4->visible = 0;
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// ---- The editor's grids: the region (3 a row), the class number's digits
// and the number's (4 a row), the kana (10 a row)

constexpr uint32_t kRegionNames = 1804;  // The region rows' strings: (row + 1804) x 3 on.
constexpr uint32_t kKanaNames = 5517;
constexpr int32_t kNoDigit = 10;
// The help lines.
constexpr uint32_t kRegionHelp = 569;
constexpr uint32_t kDigitHelp = 570;
constexpr uint32_t kKanaHelp = 571;
constexpr uint32_t kNumberHelp = 572;
constexpr uint32_t kConfirmHelp = 573;

uint32_t PlateSelection() { return PlateMenu()->selection; }  // MenuList::Selection
void SetPlateSelection(Guest& g, uint32_t row) {
  game::MenuListSetSelection(PlateMenu(), row);  // MenuList::SetSelection
}

// The menu set up for a grid: `rows` rows (all shown when at most 3).
void InitPlateMenu(Guest& g, uint32_t rows, uint32_t shown, uint32_t wraps) {
  InitMenuList(g, PlateMenu(), rows, shown, wraps);
}

// The cursor put on a grid cell (`cell` / `columns` the row).
void PlaceCursor(Guest& g, int32_t cell, int32_t columns) {
  PlateData()->column = cell % columns;
  SetPlateSelection(g, uint32_t(cell / columns));
  MenuListFit(PlateMenu(), true);
}

// PlateEditor::RandomPlate (sub_82195F30): a plate made from the local
// time's milliseconds and rand: the region, the kana, the class number
// (3, or 5 or 7 for a small car) and its two digits, and a number from 1 to
// 10000 (its leading digits none). Returns the plate.
int8_t* RandomPlate(Guest& g, uint32_t small, int8_t* plate) {
  guest::StackFrame frame(g.ctx, 128);
  LocalTime* time = At<LocalTime>(frame.Local(80));
  // A pick: the milliseconds times rand.
  auto pick = [&]() {
    game::xapi::LocalTimeNow(g, time);  // The local time.
    const uint32_t random = uint32_t(game::Random());  // rand
    return uint32_t(time->millisecond) * random;
  };
  plate[1] = int8_t(pick() % 105);
  plate[5] = int8_t(pick() % 30);
  if (small == 0) {
    plate[2] = 3;
  } else {
    const uint32_t odd = pick() & 1;
    if (odd == 0) {
      plate[2] = 5;
    } else if (odd == 1) {
      plate[2] = 7;
    }
  }
  plate[3] = int8_t(pick() % 10);
  plate[4] = int8_t(pick() % 11);
  int32_t number = int32_t(pick() % 10000) + 1;
  for (int i = 9; i > 5; i--) {
    plate[i] = int8_t(number > 0 ? number % 10 : kNoDigit);
    number /= 10;
  }
  return plate;
}

// PlateEditor::PreparePlate (sub_821960B8): a new car's plate made at random
// over the start plate; the start plate (and its row word) copied to the
// plate edited.
void PreparePlate(Guest& g) {
  PlateEditorData* data = PlateData();
  if (data->random_plate != 0) {
    RandomPlate(g, data->fits_limits, reinterpret_cast<int8_t*>(data->start_plate));
    data = PlateData();
  }
  for (int i = 0; i < 4; i++) {
    reinterpret_cast<u32_be*>(data->plate)[i] = data->start_plate[i];
  }
}

// PlateEditor::ShowRegionGrid (sub_82196DB0): the region grid's rows from
// the first shown, and the arrows for more above or below.
void ShowRegionGrid(Guest& g) {
  UiMovie* movie = PlateMovie();
  const int32_t first = int32_t(PlateMenu()->unknown_4[0]);
  const MovieGroup* grid = FindGroup(movie, 3, 0);
  const uint32_t names = (uint32_t(first) + kRegionNames) * 3;
  for (int32_t i = 0; i < grid->child_count; i++) {
    MovieNode* cell = UiMovieFindNode(movie, 3, grid->first_child + i);
    UiMovieSetNodeText(g, movie, cell, names + uint32_t(i));
  }
  MovieNode* up = UiMovieFindNode(movie, -1, 8);
  MovieNode* down = UiMovieFindNode(movie, -1, 9);
  up->visible = first > 0 ? 1 : 0;
  // The menu's row count (EnterRegionGrid's).
  down->visible = first < int32_t(uint32_t(PlateData()->animation)) - 3 ? 1 : 0;
}

// PlateEditor::ShowRegionRow (sub_82196EB0): the region row scrolling in
// (scene 3's children 12 to 14).
void ShowRegionRow(Guest& g, int32_t row) {
  UiMovie* movie = PlateMovie();
  const uint32_t names = (uint32_t(row) + kRegionNames) * 3;
  for (int32_t i = 0; i < 3; i++) {
    MovieNode* cell = UiMovieFindNode(movie, 3, i + 12);
    UiMovieSetNodeText(g, movie, cell, names + uint32_t(i));
  }
}

// PlateEditor::ColorDigitCells (sub_82197058): the digit grid's cells grayed
// out where the class number's digit can't be: the first only 5 or 7, the
// second not none.
void ColorDigitCells(Guest& g, uint32_t digit) {
  constexpr uint32_t kGray = 2;
  UiMovie* movie = PlateMovie();
  const MovieGroup* grid = FindGroup(movie, 4, 2);
  if (digit >= 3) {
    return;
  }
  for (int32_t i = 0; i < grid->child_count; i++) {
    MovieNode* cell = UiMovieFindNode(movie, 4, grid->first_child + i);
    uint32_t color = 0;
    if (digit == 0) {
      color = i == 5 || i == 7 ? 0 : kGray;
    } else if (digit == 1) {
      color = i == 10 ? kGray : 0;
    }
    game::UiMovieSetColor(cell, color);  // UiMovie::SetColor
  }
}

// PlateEditor::ShowKanaGrid (sub_82197220): the kana grid's cells; the
// arrows hidden.
void ShowKanaGrid(Guest& g) {
  UiMovie* movie = PlateMovie();
  const MovieGroup* grid = FindGroup(movie, 5, 0);
  for (int32_t i = 0; i < grid->child_count; i++) {
    UiMovieSetText(g, movie, 5, grid->first_child + i, kKanaNames + uint32_t(i));
  }
  HideArrows(movie);
}

// PlateEditor::FinishKanaAnim (sub_821972D0)
void FinishKanaAnim(Guest& g) {
  UiMovie* movie = PlateMovie();
  FinishNamed(g, movie, KanaCellNamed());
}

// PlateEditor::ShowNumberCells (sub_82197348): the number grid's cells 0 to
// 9 and the dash (string 269); the arrows hidden.
void ShowNumberCells(Guest& g) {
  constexpr uint32_t kNumberString = 8;
  constexpr uint32_t kDashString = 269;
  UiMovie* movie = PlateMovie();
  const MovieGroup* grid = FindGroup(movie, 4, 0);
  for (int32_t i = 0; i < grid->child_count; i++) {
    const int32_t child = grid->first_child + i;
    if (i < 10) {
      UiMovieSetText(g, movie, 4, child, kNumberString, uint64_t(uint32_t(i)));
    } else {
      UiMovieSetText(g, movie, 4, child, kDashString);
    }
  }
  HideArrows(movie);
}

// PlateEditor::EnterRegionGrid (sub_82197A20): the menu on the region's
// cell, field 0 marked, the grid and its help line.
void EnterRegionGrid(Guest& g) {
  InitPlateMenu(g, PlateData()->animation, 3, 0);
  PlaceCursor(g, PlateData()->plate[1], 3);
  MarkField(0);
  ShowRegionGrid(g);
  HelpLineSet(g, kRegionHelp);
}

// PlateEditor::EnterDigitGrid (sub_82197AD8): the menu on the class
// number's digit being entered, its field marked, the digit grid.
void EnterDigitGrid(Guest& g) {
  InitPlateMenu(g, 3, 3, 0);
  PlateEditorData* data = PlateData();
  PlaceCursor(g, data->plate[2 + data->line_length], 4);
  MarkField(int32_t(uint32_t(PlateData()->line_length)) + 1);
  ShowDigitCells(g);
}

// PlateEditor::EnterKanaGrid (sub_82197B98): the menu on the kana, field 4
// marked, the grid, the kana shown and its help line.
void EnterKanaGrid(Guest& g) {
  InitPlateMenu(g, 3, 3, 0);
  const int32_t kana = PlateData()->plate[5];
  PlaceCursor(g, kana, 10);
  MarkField(4);
  ShowKanaGrid(g);
  ShowKana(kana);
  HelpLineSet(g, kKanaHelp);
}

// PlateEditor::EnterNumberGrid (sub_82197C58): the menu on the number's
// digit being entered, its field marked, the number grid.
void EnterNumberGrid(Guest& g) {
  InitPlateMenu(g, 3, 3, 0);
  PlateEditorData* data = PlateData();
  PlaceCursor(g, data->plate[6 + data->line_length], 4);
  MarkField(int32_t(uint32_t(PlateData()->line_length)) + 5);
  ShowNumberCells(g);
}

// PlateEditor::EnterConfirm (sub_82197D18): the two-row wrapping menu on
// the row picked before, no field marked, the rows and the help line.
void EnterConfirm(Guest& g) {
  InitPlateMenu(g, 2, 2, 1);
  SetPlateSelection(g, PlateData()->confirm_row);
  MarkField(-1);
  ShowConfirmCells(g);
  HelpLineSet(g, kConfirmHelp);
}

// The class number's three digits, the one being entered `entering`.
void ShowClassNumber(int32_t entering, int32_t digit) {
  i32_be digits[3];
  for (int32_t i = 0; i < 3; i++) {
    digits[i] = i == entering ? digit : int32_t(PlateData()->plate[2 + i]);
  }
  ShowDigits(digits);
}

// The number's four digits, the one being entered `entering`.
void ShowNumberDigits(int32_t entering, int32_t digit) {
  i32_be digits[4];
  for (int32_t i = 0; i < 4; i++) {
    digits[i] = i == entering ? digit : int32_t(PlateData()->plate[6 + i]);
  }
  ShowNumber(digits);
}

// The cursor's new column after a left or right: within 0 and `last`.
int32_t MovedColumn(int32_t column, int32_t last) {
  const int32_t moved = int32_t(PlateMenu()->unknown_24[1]) + column;
  if (moved < 0) {
    return 0;
  }
  return moved > last ? last : moved;
}

// A grid's highlight moved from one cell to another when the cursor moved
// up or down or its column changed.
void MoveCellHighlight(Guest& g, UiMovie* movie, int32_t old_column, int32_t old_named,
                       int32_t named) {
  if (PlateMenu()->unknown_24[0] != 0 || old_column != PlateData()->column) {
    FinishNamed(g, movie, old_named);
    LoopCell(g, movie, named);
  }
}

// ---- The editor's pages (Draw's table): r3 the mode

// PlateEditor::LeavePage (sub_821965F8): the screen waits again (message 31).
void PlateLeavePage(MessageDispatcher* mode) {
  PlateData()->next_state = int32_t(kWaiting);
  QueueMessage(mode, 31);
}

// A step started from the page, `after` queued, `page` shown once done.
void StartPlateStep(int32_t step, int32_t after, int32_t page) {
  StartTransition(PlatePages(), step, after, page);
}

// PlateEditor::RegionPage (sub_82197DA0): accept keeps the region and goes
// to the class number (steps 5, 6), back leaves the editor (step 4, message
// 30), start keeps it and finishes; a move or a scroll moves the cursor
// (step 3).
void PlateRegionPage(Guest& g, MessageDispatcher* mode) {
  constexpr uint32_t kLeft = 30;
  UpdatePlateMenu(g);
  const auto keep_region = [] {
    const MenuList* menu = PlateMenu();
    const uint32_t row = uint32_t(menu->unknown_4[0]) + PlateSelection();
    PlateData()->plate[1] = int8_t(row * 3 + uint32_t(PlateData()->column));
  };
  if (PlateAccepted(g)) {
    PlayMenuSound(g, 0);
    keep_region();
    StartPlateStep(5, 6, 1);
  } else if (PlateCancelled(g)) {
    PlayMenuSound(g, 2);
    StartPlateStep(4, kNoPage, 5);
    QueueMessage(mode, kLeft);
  } else if (PlateStart(g)) {
    PlayMenuSound(g, 0);
    keep_region();
    FinishRegionAnim(g);
    FinishPlate(mode);
  } else {
    const MenuList* menu = PlateMenu();
    if (menu->unknown_24[0] != 0 || menu->unknown_24[1] != 0 ||
        menu->unknown_4[0] != menu->unknown_4[1]) {
      PlayMenuSound(g, 4);
      StartPlateStep(3, kNoPage, 0);
    }
  }
}

// PlateEditor::DigitsPage (sub_82198010): the class number's digits: accept
// keeps the digit and goes on (the third to the kana, steps 10, 11), back
// goes back (from the first, or the second when the first is fixed, to the
// regions, step 9), start keeps it and finishes; a move moves the cursor
// (step 7).
void PlateDigitsPage(Guest& g, MessageDispatcher* mode) {
  UpdatePlateMenu(g);
  const auto keep_digit = [] {
    const uint32_t row = PlateSelection();
    PlateEditorData* data = PlateData();
    data->plate[2 + data->line_length] = int8_t(uint32_t(data->column) + row * 4);
  };
  if (PlateAccepted(g)) {
    PlayMenuSound(g, 0);
    keep_digit();
    if (PlateData()->line_length == 2) {
      StartPlateStep(10, 11, 2);
      return;
    }
    PlateData()->line_length = PlateData()->line_length + 1;
    StartPlateStep(8, 6, 1);
  } else if (PlateCancelled(g)) {
    PlayMenuSound(g, 2);
    const PlateEditorData* data = PlateData();
    if (data->line_length == 0 || (data->line_length == 1 && data->fits_limits == 0)) {
      StartPlateStep(9, kNoPage, 0);
      return;
    }
    PlateData()->line_length = PlateData()->line_length - 1;
    StartPlateStep(8, 6, 1);
  } else if (PlateStart(g)) {
    PlayMenuSound(g, 0);
    keep_digit();
    FinishDigitAnim(g);
    FinishPlate(mode);
  } else if (PlateMenu()->unknown_24[0] != 0 || PlateMenu()->unknown_24[1] != 0) {
    StartPlateStep(7, kNoPage, 1);
    PlayMenuSound(g, 4);
  }
}

// PlateEditor::KanaPage (sub_821982B0): accept keeps the kana and goes to
// the number (steps 14, 15), back to the class number (step 13), start
// keeps it and finishes; a move moves the cursor (step 12).
void PlateKanaPage(Guest& g, MessageDispatcher* mode) {
  UpdatePlateMenu(g);
  const auto keep_kana = [] {
    const uint32_t row = PlateSelection();
    PlateData()->plate[5] = int8_t(uint32_t(PlateData()->column) + row * 10);
  };
  if (PlateAccepted(g)) {
    PlayMenuSound(g, 0);
    keep_kana();
    StartPlateStep(14, 15, 3);
  } else if (PlateCancelled(g)) {
    PlayMenuSound(g, 2);
    StartPlateStep(13, kNoPage, 1);
  } else if (PlateStart(g)) {
    PlayMenuSound(g, 0);
    keep_kana();
    FinishKanaAnim(g);
    FinishPlate(mode);
  } else if (PlateMenu()->unknown_24[0] != 0 || PlateMenu()->unknown_24[1] != 0) {
    PlayMenuSound(g, 4);
    StartPlateStep(12, kNoPage, 2);
  }
}

// ---- The editor's steps (Update's table): r3 the started word, true once
// done

// Step 0: the editor opened (named 65) on the regions, the plate shown;
// done once the movie stops.
bool PlateOpen(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    PlayNamed(g, movie, 65);
    EnterRegionGrid(g);
    ShowPlate(g, PlateData()->plate);
    *started = 1;
  }
  return RunUiMovie(g, movie) == 0;
}

// Step 3: the region grid's cursor moved: the column held in the grid, the
// region shown, the highlight moved, and a scrolled grid's rows and arrow
// (11 up, 12 down).
bool PlateRegionMoved(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    const int32_t row = int32_t(PlateSelection());
    const int32_t previous = int32_t(uint32_t(PlateMenu()->previous_selection));  // GetPreviousSelection
    const int32_t column = PlateData()->column;
    const int32_t first = int32_t(PlateMenu()->unknown_4[0]);
    const int32_t old_named = previous * 3 + column + 2;
    const int32_t scrolled = first - int32_t(PlateMenu()->unknown_4[1]);
    const int32_t new_column = MovedColumn(column, 2);
    PlateData()->column = new_column;
    const int32_t cell = row * 3 + new_column;
    ShowRegion(first * 3 + cell);
    if (PlateMenu()->unknown_24[0] != 0 || column != new_column) {
      FinishNamed(g, movie, old_named);
      LoopCell(g, movie, cell + 2);
    }
    if (scrolled != 0) {
      ShowRegionGrid(g);
      FinishNamed(g, movie, 11);
      FinishNamed(g, movie, 12);
      if (scrolled < 0) {
        ShowRegionRow(g, first + 3);
        PlayNamed(g, movie, 12);
      } else {
        ShowRegionRow(g, first - 1);
        PlayNamed(g, movie, 11);
      }
    }
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// Step 5: from the regions to the class number (named 68): its first digit
// fixed at 3 unless a small car; done once the movie stops, the grid's
// cells then grayed for the digit.
bool PlateToDigits(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    FinishRegionAnim(g);
    PlayNamed(g, movie, 68);
    PlateEditorData* data = PlateData();
    if (data->fits_limits == 0) {
      data->line_length = 1;
      PlateData()->plate[2] = 3;
    } else {
      data->line_length = 0;
    }
    EnterDigitGrid(g);
    HelpLineSet(g, kDigitHelp);
    ShowClassNumber(-1, 0);
    *started = 1;
  }
  const bool done = RunUiMovie(g, movie) == 0;
  if (done) {
    ColorDigitCells(g, PlateData()->line_length);
  }
  return done;
}

// Step 7: the digit grid's cursor moved: cells the digit can't be put back
// (past the grid; the first digit only 5 or 7; the second not none), the
// digits shown with the one under the cursor, the highlight moved.
bool PlateDigitMoved(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    const int32_t row = int32_t(PlateSelection());
    const uint32_t previous = PlateMenu()->previous_selection;  // GetPreviousSelection
    const int32_t column = PlateData()->column;
    const int32_t new_column = MovedColumn(column, 3);
    const int32_t old_cell = int32_t(previous) * 4 + column;
    int32_t cell = row * 4 + new_column;
    const auto put_back = [&] {
      SetPlateSelection(g, previous);
      PlateData()->column = column;
      cell = old_cell;
    };
    if (cell >= 11 && PlateData()->line_length != 0) {
      put_back();
    } else {
      switch (uint32_t(PlateData()->line_length)) {
        case 0:  // The first digit: 5, or 7 from 5.
          SetPlateSelection(g, 1);
          if (old_cell != 5) {
            PlateData()->column = 1;
            cell = 5;
          } else {
            PlateData()->column = 3;
            cell = 7;
          }
          break;
        case 1:
          if (cell == kNoDigit) {
            put_back();
          } else {
            PlateData()->column = new_column;
          }
          break;
        case 2:
          PlateData()->column = new_column;
          break;
        default:
          break;
      }
    }
    ShowClassNumber(int32_t(uint32_t(PlateData()->line_length)), cell);
    MoveCellHighlight(g, movie, column, old_cell + 15, cell + 15);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// Step 8: the class number's next or previous digit: the grid on it.
bool PlateNextDigit(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    FinishNamed(g, movie, DigitCellNamed());
    EnterDigitGrid(g);
    ColorDigitCells(g, PlateData()->line_length);
    ShowClassNumber(-1, 0);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// Step 9: from the class number back to the regions (named 69); once the
// movie stops, step 2 on the regions' page.
bool PlateDigitsBack(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    FinishNamed(g, movie, DigitCellNamed());
    PlayNamed(g, movie, 69);
    ShowClassNumber(-1, 0);
    EnterRegionGrid(g);
    *started = 1;
  }
  if (RunUiMovie(g, movie) == 0) {
    StartTransition(PlatePages(), 2, kNoPage, 0);
    PlatePages()->unknown_24 = 0;
  }
  return false;
}

// Step 10: from the class number to the kana (named 70).
bool PlateToKana(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    FinishDigitAnim(g);
    PlayNamed(g, movie, 70);
    EnterKanaGrid(g);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// Step 12: the kana grid's cursor moved: the column held in the grid, the
// highlight and the kana shown moved.
bool PlateKanaMoved(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    const int32_t row = int32_t(PlateSelection());
    const int32_t previous = int32_t(uint32_t(PlateMenu()->previous_selection));  // GetPreviousSelection
    const int32_t column = PlateData()->column;
    const int32_t old_cell = previous * 10 + column;
    const int32_t new_column = MovedColumn(column, 9);
    PlateData()->column = new_column;
    const int32_t cell = row * 10 + new_column;
    if (cell != old_cell) {
      FinishNamed(g, movie, old_cell + 28);
      LoopCell(g, movie, cell + 28);
      ShowKana(cell);
    }
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// Step 13: from the kana back to the class number's last digit (named 71);
// once the movie stops, step 6 on the digits' page.
bool PlateKanaBack(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    FinishNamed(g, movie, KanaCellNamed());
    ShowKana(PlateData()->plate[5]);
    PlayNamed(g, movie, 71);
    PlateData()->line_length = 2;
    EnterDigitGrid(g);
    HelpLineSet(g, kDigitHelp);
    *started = 1;
  }
  if (RunUiMovie(g, movie) == 0) {
    StartTransition(PlatePages(), 6, kNoPage, 1);
    PlatePages()->unknown_24 = 0;
  }
  return false;
}

// Step 14: from the kana to the number's first digit (named 71); done once
// the movie stops, the line's cells then colored.
bool PlateToNumber(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    FinishKanaAnim(g);
    PlayNamed(g, movie, 71);
    PlateData()->line_kind = 0;
    PlateData()->line_length = 0;
    EnterNumberGrid(g);
    HelpLineSet(g, kNumberHelp);
    *started = 1;
  }
  const bool done = RunUiMovie(g, movie) == 0;
  if (done) {
    ShowCharLine(g, PlateData()->line_kind);
  }
  return done;
}

// Step 15: the number grid's highlight on the digit's cell, looping.
bool PlateNumberCell(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    LoopCell(g, movie, DigitCellNamed());
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// Step 16: the number grid's cursor moved: cells the line's kind refuses
// put back (past the grid; kind 0 not the first cell, kind 1 not the dash,
// kind 2 neither); the dash fills the digits before it and a dash put after
// none becomes 1; the number shown with the cell under the cursor, the
// highlight moved.
bool PlateNumberMoved(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    const int32_t row = int32_t(PlateSelection());
    const uint32_t previous = PlateMenu()->previous_selection;  // GetPreviousSelection
    const int32_t column = PlateData()->column;
    const int32_t new_column = MovedColumn(column, 3);
    const int32_t old_cell = int32_t(previous) * 4 + column;
    int32_t cell = row * 4 + new_column;
    bool put_back = cell >= 11;
    if (!put_back) {
      switch (uint32_t(PlateData()->line_kind)) {
        case 0:
          put_back = cell == 0;
          break;
        case 1:
          put_back = cell == kNoDigit;
          break;
        case 2:
          put_back = cell == kNoDigit || cell == 0;
          break;
        default:
          break;
      }
      if (!put_back && PlateData()->line_kind < 3) {
        PlateData()->column = new_column;
      }
    }
    if (put_back) {
      SetPlateSelection(g, previous);
      PlateData()->column = column;
      cell = old_cell;
    }
    const uint32_t entering = PlateData()->line_length;
    int8_t* plate = PlateData()->plate;
    if (cell == kNoDigit) {
      if (uint8_t(plate[7 + entering]) == 0) {
        plate[7 + entering] = 1;
      }
    } else {
      for (uint32_t i = entering + 1; int32_t(i) < 4; i++) {
        if (uint8_t(PlateData()->plate[6 + i]) == kNoDigit) {
          PlateData()->plate[6 + i] = 1;
        }
      }
    }
    ShowNumberDigits(int32_t(uint32_t(PlateData()->line_length)), cell);
    MoveCellHighlight(g, movie, column, old_cell + 15, cell + 15);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// Step 17: the number's next or previous digit: the grid on it, the line's
// kind worked out and shown.
bool PlateNextNumberDigit(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    FinishNamed(g, movie, DigitCellNamed());
    EnterNumberGrid(g);
    i32_be digits[4];
    PlateEditorData* data = PlateData();
    for (int i = 0; i < 4; i++) {
      digits[i] = data->plate[6 + i];
    }
    data->line_kind = CharLineKind(digits);
    ShowNumber(digits);
    ShowCharLine(g, PlateData()->line_kind);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// Step 18: from the number back to the kana (named 70); once the movie
// stops, step 11 on the kana's page.
bool PlateNumberBack(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    const uint32_t row = PlateSelection();
    const int32_t named = PlateData()->column + int32_t(row * 4) + 15;
    ShowNumberDigits(-1, 0);
    FinishNamed(g, movie, named);
    PlayNamed(g, movie, 70);
    EnterKanaGrid(g);
    *started = 1;
  }
  if (RunUiMovie(g, movie) == 0) {
    StartTransition(PlatePages(), 11, kNoPage, 2);
    PlatePages()->unknown_24 = 0;
  }
  return false;
}

// Step 19: from the number to the confirmation (named 72).
bool PlateToConfirm(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    FinishNamed(g, movie, DigitCellNamed());
    PlayNamed(g, movie, 72);
    EnterConfirm(g);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// Step 22: from the confirmation back to the number's last digit (named
// 73); once the movie stops, step 15 on the number's page and the line's
// cells colored.
bool PlateConfirmBack(Guest& g, u32_be* started) {
  UiMovie* movie = PlateMovie();
  if (*started == 0) {
    FinishNamed(g, movie, kConfirmNamed + int32_t(PlateSelection()));
    PlayNamed(g, movie, 73);
    PlateData()->line_length = 3;
    EnterNumberGrid(g);
    HelpLineSet(g, kNumberHelp);
    *started = 1;
  }
  if (RunUiMovie(g, movie) == 0) {
    StartTransition(PlatePages(), 15, kNoPage, 3);
    PlatePages()->unknown_24 = 0;
    ShowCharLine(g, PlateData()->line_kind);
  }
  return false;
}

// ---- Start, Draw and Update

// PlateEditor::Start (sub_821979C8): the plate prepared, the movie reset,
// step 0 then 1 on the regions' page.
void StartPlateEditor(Guest& g) {
  PreparePlate(g);
  ResetPlateMovie(g);
  StartTransition(PlatePages(), 0, 1, 0);
}

// PlateEditor::Draw (sub_821994E0): the page showing (none for -1), then the
// state a page asked for.
void DrawPlateEditor(Guest& g, FrontEndScreen* machine, MessageDispatcher* mode) {
  const int32_t page = PlatePages()->page;
  switch (page) {
    case kNoPage:
      break;
    case 0:
      PlateRegionPage(g, mode);
      break;
    case 1:
      PlateDigitsPage(g, mode);
      break;
    case 2:
      PlateKanaPage(g, mode);
      break;
    case 3:
      PlateNumberPage(g, mode);
      break;
    case 4:
      PlateConfirmPage(g, mode);
      break;
    case 5:
      PlateLeavePage(mode);
      break;
    default:
      break;  // Past the original's table: a word of its frame.
  }
  const int32_t next = PlateData()->next_state;
  if (next != PlateEditorData::kNoState) {
    machine->machine.state = uint32_t(next);
    PlateData()->next_state = PlateEditorData::kNoState;
  }
}

// PlateEditor::Update (sub_821995A0): the step running, else the movie run.
// (Its debug name print, sub_821611F0, does nothing.)
void UpdatePlateEditor(Guest& g) {
  static constexpr ScreenStep kSteps[] = {
      PlateOpen,           PlateRegionsIn,   PlateRegionCell,      PlateRegionMoved,
      PlateRegionsOut,     PlateToDigits,    PlateDigitCell,       PlateDigitMoved,
      PlateNextDigit,      PlateDigitsBack,  PlateToKana,          PlateKanaCell,
      PlateKanaMoved,      PlateKanaBack,    PlateToNumber,        PlateNumberCell,
      PlateNumberMoved,    PlateNextNumberDigit, PlateNumberBack,  PlateToConfirm,
      PlateConfirmCell,    PlateConfirmMoved, PlateConfirmBack,    PlateDone};
  UiMovie* movie = PlateMovie();
  const bool stepped = RunPagesStep(kPlatePages, [&](int32_t step, u32_be* started) {
    // Past the table the original calls a word of its frame; that never happens.
    return step < int32_t(std::size(kSteps)) ? kSteps[step](g, started) : false;
  });
  if (!stepped) {
    RunUiMovie(g, movie);
  }
}

constexpr Transition kPlateEditorTransitions[] = {
    {0, 1, 0x82195DE0, 0},                     // Create
    {1, 1, 0x82195D50, 2},                     // OpenMovie
    {2, 1, 0x82195EC0, 0},                     // WaitForLoad
    {4, 1, 0x821979C8, 5},                     // Start
    {5, 1, 0x821994E0, 0},                     // Draw
    {5, 0, 0x821995A0, 0},                     // Update
    {5, 32, 0x82195D60, 0},                    // OnMessage32
    {8, 3, 0x8219A7C8, 0},                     // Screen::LeaveToHub
    {9, 28, 0x821BA140, 0},                    // Open
    {5, 4, 0x82196130, 0},                     // Close
    {9, 4, 0x82196130, 0},
    {7, 4, 0x82195CE8, 6},                     // Destroy
};

// ---- The build screen

constexpr uint32_t kBuildPages = 0x826C7EE4;
constexpr uint32_t kBuildList = 0x826C7EE8;
constexpr uint32_t kBuildList2 = 0x826C7EEC;
constexpr uint32_t kBuildData = 0x826C7EF0;
constexpr uint32_t kBuildMovie = 6;
constexpr uint32_t kBuildAsset = 22556;

RivalListScreen* BuildData() { return At<RivalListScreen>(Global(kBuildData)); }

// BuildList::RemoveAt: the node at `position` unlinked and put on the free
// list.
void RivalEntryListRemoveAt(RivalEntryList* list, uint32_t position) {
  guest::i16_be* link = &list->head;
  if (position != 0) {
    int32_t index = list->head;
    for (uint32_t n = position - 1;; n--) {
      link = &list->NodeAt(index)->next;
      if (n == 0) {
        break;
      }
      index = *link;
    }
  }
  const int16_t removed = *link;
  RivalEntryList::Node* node = list->NodeAt(removed);
  const int16_t after = node->next;
  node->next = removed;
  *link = after;
  const int16_t free_head = list->free_head;
  list->free_head = list->NodeAt(removed)->next;
  list->NodeAt(removed)->next = free_head;
  list->count -= 1;
}

// BuildScreen::Create
void CreateBuildScreen(Guest& g, FrontEndScreen* machine) {
  machine->movie_loaded = 0;
  NewPages(g, kBuildPages);
  NewMenuList(g, kBuildList);
  NewMenuList(g, kBuildList2);
  Global(kBuildData) = AllocPages(g, sizeof(RivalListScreen));
  BuildData()->status_set = 0;
  BuildData()->busy_shown = 0;
  SetFirstState(machine);
}

// BuildScreen::Destroy: the first list's entries freed (MenuList::Free),
// the blocks freed; the second list's global is left.
void DestroyBuildScreen(Guest& g) {
  game::ReleaseMenuList(g, At<game::MenuList>(uint32_t(Global(kBuildList))));  // MenuList::Free
  for (uint32_t global : {kBuildPages, kBuildList, kBuildList2, kBuildData}) {
    FreePages(g, Global(global));
  }
  Global(kBuildPages) = 0;
  Global(kBuildList) = 0;
  Global(kBuildData) = 0;
}

// BuildScreen::SaveBuildStates: each item's state into player 0's save.
void SaveBuildStates() {
  SaveData* save = SaveDataOf(0);
  for (int i = 0; i < RivalListScreen::kEntries; i++) {
    save->item_results[i].build_state = BuildData()->entries[i].seen_flags;
  }
}

// BuildScreen::Unload: the movie finished; deleted when the screen deletes
// its movie.
void UnloadBuildScreen(Guest& g, FrontEndScreen* machine) {
  FinishMovie(g, FindMovie(kBuildMovie));
  if (machine->deletes_movie != 0) {
    DeleteMovie(g, kBuildMovie);
    machine->movie_loaded = 0;
  }
}

}  // namespace

// BuildScreen::LeavePage: the stand's car hidden, the states saved, message
// 20.
void game::BuildLeavePage(Guest& g, MessageDispatcher* dispatcher) {
  constexpr uint32_t kLeft = 20;
  GarageStageSetDark(At<StandScreens>(Global(kStandScreens))->holder.get(), 0);
  SaveBuildStates();
  QueueMessage(dispatcher, kLeft);
}

namespace {

// BuildScreen::Fill: the status from player 0's save; each item's build
// from its record and the save (result, flags, the state last seen); the
// groups' lists filled, their summaries, the builds past the career's level
// taken out.
void FillBuildScreen(Guest& g) {
  constexpr uint32_t kWonScale = 0x82002940;  // 0.25, read-only.
  constexpr uint32_t kPercent = 0x82002A10;   // 100.0, read-only.
  constexpr int32_t kMaxDay = 999;
  constexpr int32_t kSpecial48 = 48;
  constexpr int32_t kSpecial49 = 49;
  guest::StackFrame frame(g.ctx, 240);
  SaveData* save = SaveDataOf(0);
  for (uint32_t i = 0; i < 5; i++) {
    BuildData()->name[i] = *guest::Element<u32_be>(AddressOf(&save->unknown_8), i);
  }
  const int32_t day = save->day;
  BuildData()->money = save->unknown_6116;
  BuildData()->weekday = day % 7;
  BuildData()->day = day > kMaxDay ? kMaxDay : day;

  // The items' builds, made on the stack and copied in.
  for (int32_t i = 0; i < RivalListScreen::kEntries; i++) {
    const ItemRecord* record = DataItem(i);
    const ItemResult& result = save->item_results[i];
    RivalListEntry* item = At<RivalListEntry>(frame.Local(96));
    item->unknown_12 = 0;
    item->unknown_44 = 0;
    item->build = AddressOf(&record->build);
    item->mode = 0;
    const int32_t category = record->category;
    item->group = category;
    item->id = int32_t(record->id);
    const int32_t mask = record->unlock.mode_mask;
    item->location = record->location;
    item->level = int32_t(record->unlock.level);
    int32_t mode = 0;
    switch (mask) {
      case 1: mode = 0; item->mode = mode; break;
      case 2: mode = 1; item->mode = mode; break;
      case 4: mode = 2; item->mode = mode; break;
      case 7: mode = 3; item->mode = mode; break;
    }
    uint32_t flags;
    if (result.wins == 0 && result.unknown_4 == 0 && result.unknown_0 == 0) {
      item->result = 0;
      flags = 1;
    } else if (result.wins == 0) {
      item->result = 1;
      flags = 3;
    } else {
      item->result = 2;
      flags = 7;
    }
    item->flags = flags;
    if ((save->bits_109596[i >> 5] & (1u << (i & 31))) != 0) {
      item->bit_set = 1;
      item->flags = flags | 8;
    } else {
      item->bit_set = 0;
    }
    if (category == kSpecial48) {
      item->special = 2;
      item->group = mode == 0 ? 48 : mode == 1 ? 49 : 50 + (mode != 2 ? 1 : 0);
    } else if (category == kSpecial49) {
      item->special = 1;
      item->group = mode == 0 ? 52 : mode == 1 ? 53 : 54 + (mode != 2 ? 1 : 0);
    } else {
      item->special = 0;
    }
    item->seen_flags = result.build_state;
    renderer::Memcpy(g, AddressOf(&BuildData()->entries[i]), frame.Local(96),
           uint32_t(sizeof(RivalListEntry)));  // memcpy
  }
  for (RivalListGroup& group : BuildData()->groups) {
    group.entries.Reset();
  }
  // Each build at the end of its group's list.
  for (int32_t i = 0; i < RivalListScreen::kEntries; i++) {
    RivalListEntry* item = &BuildData()->entries[i];
    *At<u32_be>(frame.Local(80)) = AddressOf(item);
    RivalEntryList* list = &guest::Element<RivalListGroup>(AddressOf(BuildData()->groups),
                                                  uint32_t(int32_t(item->group)))->entries;
    list->Insert(*At<u32_be>(frame.Local(80)), uint32_t(int32_t(list->count)));
  }
  g.ctx.fpscr.disableFlushMode();
  int32_t won = 0;
  for (const RivalListEntry& item : BuildData()->entries) {
    if (item.result == 2) {
      won++;
    }
  }
  BuildData()->won_score =
      base::TruncateToInt32(float(double(float(double(won))) * double(float(*At<guest::f32_be>(kWonScale)))));
  const float percent = *At<guest::f32_be>(kPercent);
  for (int32_t index = 0; index < RivalListScreen::kGroups; index++) {
    RivalListGroup& group = BuildData()->groups[index];
    group.index = index;
    int32_t won_here = 0;
    uint32_t has_new = 0;
    int32_t location = -1;
    const int32_t count = group.entries.count;
    for (int32_t p = 0; p < count; p++) {
      const RivalListEntry* item = At<RivalListEntry>(*group.entries.ItemAtPosition(uint32_t(p)));
      if (item->result == 2) {
        won_here++;
      }
      if (item->flags != item->seen_flags) {
        has_new = 1;
      }
      group.mode = item->mode;
      if (location == -1) {
        location = item->location;
      } else if (location != -2 && location != item->location) {
        location = -2;
      }
      group.level = item->level;
    }
    group.location = location;
    if (count > 0) {
      group.count = count;
      group.won = won_here;
      const float share = float(double(float(double(won_here))) / double(float(double(count))));
      group.won_percent = base::TruncateToInt32(float(double(share) * double(percent)));
      group.all_won = won_here == count ? 1 : 0;
      group.has_new = has_new;
    } else {
      group.won_percent = 0;
      group.count = 0;
      group.won = 0;
      group.all_won = 0;
      group.has_new = 0;
    }
    if (uint32_t(index - 48) <= 3) {
      group.special = 2;
    } else if (uint32_t(index - 52) <= 3) {
      group.special = 1;
    } else {
      group.special = 0;
    }
  }
  // The builds past the career's level + 1 taken out.
  const int32_t level = int32_t(CareerStage(save)) + 1;  // The save's career level.
  for (RivalListGroup& group : BuildData()->groups) {
    const int32_t count = group.entries.count;
    int32_t removed = 0;
    for (int32_t p = 0; p < count; p++) {
      const uint32_t position = uint32_t(p - removed);
      if (At<RivalListEntry>(*group.entries.ItemAtPosition(position))->level > level) {
        RivalEntryListRemoveAt(&group.entries, position);
        removed++;
      }
    }
  }
  int32_t mode3_groups = 0;
  for (const RivalListGroup& group : BuildData()->groups) {
    if (group.mode == 3 && uint16_t(int16_t(group.entries.count)) != 0) {
      mode3_groups++;
    }
  }
  BuildData()->has_mode3_group = mode3_groups > 0 ? 1 : 0;
}

// BuildScreen::SetUpStatus: the movie's pose reset; the name, money, day and
// weekday.
void SetUpBuildStatus(Guest& g) {
  constexpr uint32_t kNumberString = 8;
  UiMovie* movie = FindMovie(kBuildMovie);
  ResetPose(g, movie);
  UiMovieSetChildNameText(g, movie, 0, 6, AddressOf(BuildData()->name));
  UiMovieSetNumberText(g, movie, 0, 9, uint64_t(uint32_t(BuildData()->money)));
  UiMovieSetText(g, movie, 0, 13, kNumberString,
         uint64_t(uint32_t(int32_t(BuildData()->day))));  // SetText
  MovieNode* weekday = UiMovieFindNode(movie, 0, 11);
  reinterpret_cast<MoviePicture*>(weekday)->texture_entry = uint32_t(int32_t(BuildData()->weekday));
  BuildData()->shows_car = 0;
  BuildData()->selected = 0;
  BuildData()->status_set = 1;
}

// ---- The build screen's pages: the first menu list picks a group, a build,
// then shows its details.

MenuList* BuildMenu() { return At<MenuList>(Global(kBuildList)); }
MenuList* BuildMenu2() { return At<MenuList>(Global(kBuildList2)); }
ScreenPages* BuildPages() { return At<ScreenPages>(Global(kBuildPages)); }

// MenuList::Update, Accepted and Cancelled.
void UpdateMenuList(Guest& g, MenuList* list) { game::MenuListUpdate(g, list); }
// The list stands still (not scrolling, its top where it's going).
bool MenuListStill(const MenuList* list) {
  return list->unknown_24[0] == 0 && list->unknown_4[0] == list->unknown_4[1];
}

// The player's action mapper fired (repeating while held) for `action`.
bool Fired(Guest& g, uint32_t action) {
  constexpr uint32_t kFiredSlot = 12;
  const ActionMapperEntry* entry =
      guest::Element<ActionMapperEntry>(kMapperEntries, *At<u32_be>(kPlayerEntryIndex));
  return entry->disabled != 1 &&
         (g.CallVirtual(entry->mapper.get(), kFiredSlot, action) & 0xFF) != 0;
}

// The jumps: `back` (or `forward`) moves the first list's cursor to the
// previous (next) entry `wanted` picks, wrapping around; the row's highlight
// (named animation `named`) finished. True when it jumped.
template <typename Wanted>
bool JumpTo(Guest& g, uint32_t back, uint32_t forward, int32_t count, int32_t named,
            UiMovie* movie, Wanted wanted) {
  MenuList* list = BuildMenu();
  const int32_t top = int32_t(uint32_t(list->unknown_4[0]));
  const int32_t at = top + int32_t(uint32_t(list->selection));
  int32_t found = -1;
  if (Fired(g, back)) {
    for (int32_t p = at - 1; p >= 0 && found < 0; p--) {
      if (wanted(p)) found = p;
    }
    for (int32_t p = count - 1; p > at && found < 0; p--) {
      if (wanted(p)) found = p;
    }
    if (found < 0) {
      return false;
    }
  } else if (Fired(g, forward)) {
    for (int32_t p = at + 1; p < count && found < 0; p++) {
      if (wanted(p)) found = p;
    }
    for (int32_t p = 0; p < at && found < 0; p++) {
      if (wanted(p)) found = p;
    }
    if (found < 0) {
      return false;
    }
  } else {
    return false;
  }
  FinishNamed(g, movie, named);
  game::MenuListSetSelection(BuildMenu(), found - top);  // MenuList::SetSelection
  game::MenuListFit(BuildMenu(), false);
  return true;
}

constexpr uint32_t kJumpBackA = 161, kJumpForwardA = 162;  // The shoulders.
constexpr uint32_t kJumpBackB = 163, kJumpForwardB = 164;

const RivalListGroup* ShownGroup(int32_t position) {
  return At<RivalListGroup>(*guest::Element<u32_be>(AddressOf(BuildData()->shown_groups),
                                                uint32_t(position)));
}
const RivalListEntry* ShownBuild(int32_t position) {
  return At<RivalListEntry>(*BuildData()->shown_entries.ItemAtPosition(uint32_t(position)));
}

// BuildScreen::JumpGroupA and B: to a group with new flags, or one not all
// won.
bool JumpGroup(Guest& g, bool new_flags) {
  UiMovie* movie = FindMovie(kBuildMovie);
  const int32_t named = int32_t(uint32_t(BuildMenu()->selection)) + 29;
  const int32_t count = BuildData()->shown_group_count;
  if (new_flags) {
    return JumpTo(g, kJumpBackA, kJumpForwardA, count, named, movie,
                  [](int32_t p) { return ShownGroup(p)->has_new != 0; });
  }
  return JumpTo(g, kJumpBackB, kJumpForwardB, count, named, movie,
                [](int32_t p) { return ShownGroup(p)->all_won == 0; });
}

// BuildScreen::JumpBuildA and B (the builds page, highlight 61 + the row) and
// JumpStandA and B (the build page, highlight 93): to a build with new flags,
// or one not won.
bool JumpBuild(Guest& g, bool new_flags, int32_t named_base, bool add_row) {
  UiMovie* movie = FindMovie(kBuildMovie);
  const int32_t named =
      named_base + (add_row ? int32_t(uint32_t(BuildMenu()->selection)) : 0);
  const int32_t count = BuildData()->shown_entries.count;
  if (new_flags) {
    return JumpTo(g, kJumpBackA, kJumpForwardA, count, named, movie, [](int32_t p) {
      return ShownBuild(p)->flags != ShownBuild(p)->seen_flags;
    });
  }
  return JumpTo(g, kJumpBackB, kJumpForwardB, count, named, movie,
                [](int32_t p) { return ShownBuild(p)->result != 2; });
}

// The build screen's transitions the pages start.
enum BuildTransition : int32_t {
  kGroupsMoving = 3,
  kGroupsFlag = 4,
  kGroupsBack = 5,
  kGroupsChosen = 6,
  kBuildsOpen = 7,
  kBuildsMoving = 8,
  kBuildsSecondList = 9,
  kBuildsBack = 10,
  kBuildsChosen = 11,
  kBuildOpen = 12,
  kBuildMoving = 14,
  kBuildSecondList = 15,
  kBuildBack = 16,
  kBuildChosen = 17,
  kDetailsOpen = 18,
  kDetailsMoving = 19,
  kDetailsBack = 20,
};
enum BuildPage : int32_t { kGroupsPage = 0, kBuildsPage = 1, kBuildPage = 2, kDetailsPage = 3, kLeavePage = 4 };

constexpr uint32_t kSoundAccept = 0, kSoundBack = 2, kSoundMove = 4;

}  // namespace

// BuildScreen::GroupsPage
void game::BuildGroupsPage(Guest& g) {
  UpdateMenuList(g, BuildMenu());
  if (!MenuListStill(BuildMenu()) || JumpGroup(g, true) || JumpGroup(g, false)) {
    StartTransition(BuildPages(), kGroupsMoving, kNoPage, kGroupsPage);
    PlayMenuSound(g, kSoundMove);
  } else if (MenuListAccepted(g, BuildMenu())) {
    PlayMenuSound(g, kSoundAccept);
    StartTransition(BuildPages(), kGroupsChosen, kBuildsOpen, kBuildsPage);
  } else if (MenuListCancelled(g, BuildMenu())) {
    PlayMenuSound(g, kSoundBack);
    StartTransition(BuildPages(), kGroupsBack, kNoPage, kLeavePage);
  } else if (BuildMenu()->unknown_24[1] != 0) {
    PlayMenuSound(g, kSoundMove);
    StartTransition(BuildPages(), kGroupsFlag, kNoPage, kGroupsPage);
  }
}


// BuildScreen::BuildsPage
void game::BuildBuildsPage(Guest& g) {
  UpdateMenuList(g, BuildMenu());
  UpdateMenuList(g, BuildMenu2());
  if (!MenuListStill(BuildMenu()) || JumpBuild(g, true, 61, true) || JumpBuild(g, false, 61, true)) {
    StartTransition(BuildPages(), kBuildsMoving, kNoPage, kBuildsPage);
    PlayMenuSound(g, kSoundMove);
  } else if (BuildMenu2()->unknown_24[0] != 0) {
    StartTransition(BuildPages(), kBuildsSecondList, kNoPage, kBuildsPage);
    PlayMenuSound(g, kSoundMove);
  } else if (MenuListAccepted(g, BuildMenu())) {
    StartTransition(BuildPages(), kBuildsChosen, kBuildOpen, kBuildPage);
    PlayMenuSound(g, kSoundAccept);
  } else if (MenuListCancelled(g, BuildMenu())) {
    StartTransition(BuildPages(), kBuildsBack, kNoPage, kNoPage);
    PlayMenuSound(g, kSoundBack);
  }
}


// BuildScreen::BuildPage: accepting marks the build seen.
void game::BuildBuildPage(Guest& g) {
  UpdateMenuList(g, BuildMenu());
  UpdateMenuList(g, BuildMenu2());
  if (!MenuListStill(BuildMenu()) || JumpBuild(g, true, 93, false) || JumpBuild(g, false, 93, false)) {
    StartTransition(BuildPages(), kBuildMoving, kNoPage, kBuildPage);
    PlayMenuSound(g, kSoundMove);
  } else if (BuildMenu2()->unknown_24[0] != 0) {
    StartTransition(BuildPages(), kBuildSecondList, kNoPage, kBuildPage);
    PlayMenuSound(g, kSoundMove);
  } else if (MenuListAccepted(g, BuildMenu())) {
    StartTransition(BuildPages(), kBuildChosen, kDetailsOpen, kDetailsPage);
    const int32_t position =
        int32_t(uint32_t(BuildMenu()->unknown_4[0])) + int32_t(uint32_t(BuildMenu()->selection));
    RivalListEntry* item = At<RivalListEntry>(*BuildData()->shown_entries.ItemAtPosition(uint32_t(position)));
    item->seen_flags = item->flags;
    PlayMenuSound(g, kSoundAccept);
  } else if (MenuListCancelled(g, BuildMenu())) {
    StartTransition(BuildPages(), kBuildBack, kNoPage, kNoPage);
    PlayMenuSound(g, kSoundBack);
  }
}


// BuildScreen::DetailsPage
void game::BuildDetailsPage(Guest& g) {
  UpdateMenuList(g, BuildMenu());
  if (!MenuListStill(BuildMenu())) {
    StartTransition(BuildPages(), kDetailsMoving, kNoPage, kDetailsPage);
    PlayMenuSound(g, kSoundMove);
  } else if (MenuListAccepted(g, BuildMenu())) {
    PlayMenuSound(g, kSoundAccept);
    StartTransition(BuildPages(), kDetailsBack, kNoPage, kNoPage);
  } else if (MenuListCancelled(g, BuildMenu())) {
    PlayMenuSound(g, kSoundBack);
    StartTransition(BuildPages(), kDetailsBack, kNoPage, kNoPage);
  }
}

namespace {

// BuildScreen::Enter: the lists filled and the status set up; the open step
// with the groups page queued, and the fade in.
void EnterBuildScreen(Guest& g) {
  guest::StackFrame frame(g.ctx, 96);  // Fill runs below the original's frame.
  FillBuildScreen(g);
  SetUpBuildStatus(g);
  StartTransition(At<ScreenPages>(Global(kBuildPages)), 0, 1, 0);
  ScreenFadesFadeIn(int32_t(*At<i32_be>(kFadeInPasses)), 0, 0, 0, 0);
}

constexpr Transition kBuildScreenTransitions[] = {
    {0, 1, 0x8219A248, 0},                     // Create
    {1, 1, 0x82199E18, 2},                     // OpenMovie
    {2, 1, 0x8219A360, 0},                     // WaitForLoad
    {4, 1, 0x8219ED80, 5},                     // Enter
    {5, 1, 0x8219DFA0, 0},                     // Draw
    {5, 0, 0x8219F8A0, 0},                     // Update
    {5, 20, 0x8219A760, 8},                    // Unload
    {8, 3, 0x8219A7C8, 0},                     // Screen::LeaveToHub
    {9, 21, 0x821BA140, 0},                    // Open
    {5, 4, 0x8219A820, 0},                     // Close
    {9, 4, 0x8219A820, 0},
    {7, 4, 0x82199D90, 6},                     // Destroy
};

}  // namespace

#define SBX_TYPE2_SCREENS_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                 \
  Guest g(ctx, base);

// A machine's handler: r3 the machine, r4 the mode's dispatcher.
#define SBX_SCREEN_HANDLER(name, body)                                                   \
  extern "C" GUEST_FUNC(name) {                                                          \
    SBX_TYPE2_SCREENS_FALLBACK(name)                                                     \
    [[maybe_unused]] FrontEndScreen* machine = At<FrontEndScreen>(ctx.r3.u32);           \
    [[maybe_unused]] MessageDispatcher* dispatcher = At<MessageDispatcher>(ctx.r4.u32);  \
    body;                                                                                \
  }

// A movie opener: UiMovies::Open's answer in r3.
#define SBX_SCREEN_OPEN_MOVIE(name, movie, asset)            \
  extern "C" GUEST_FUNC(name) {                              \
    SBX_TYPE2_SCREENS_FALLBACK(name)                         \
    ctx.r3.u64 = UiMoviesOpen(g, movie, asset);         \
  }

// The spec sheet.
SBX_SCREEN_HANDLER(sub_821B65D0, FreeBlocks(g, {kSpecPages, kSpecMenu, kSpecData}))
SBX_SCREEN_HANDLER(sub_821B6638, CreateSpecSheet(g, machine))
SBX_SCREEN_HANDLER(sub_821B6750, OpenSpecSheet(machine))
SBX_SCREEN_HANDLER(sub_821B6838, CloseSpecSheet(g, machine, dispatcher))
// The pages: r3 the dispatcher.
SBX_SCREEN_HANDLER(sub_821B68C0, SpecSheetPage0(g, At<MessageDispatcher>(ctx.r3.u32)))
SBX_SCREEN_HANDLER(sub_821B69E0, SpecSheetPage1(At<MessageDispatcher>(ctx.r3.u32)))
SBX_SCREEN_HANDLER(sub_821B6DE0, DrawSpecSheet(g, dispatcher))
SBX_SCREEN_HANDLER(sub_821B6EA0, WaitForSpecSheet(g, machine))
void game::SpecSheetInitStates(Guest& g, FrontEndScreen* machine) {
  AddTransitionsOnFrame(g, machine, kSpecSheetTransitions, kInitStatesSlots, kInitStatesFrame);
}
SBX_SCREEN_HANDLER(sub_821B7580, game::SpecSheetInitStates(g, machine))
SBX_SCREEN_OPEN_MOVIE(sub_8224DCF8, kSpecMovie, kSpecAsset)
void game::SpecSheet12InitStates(Guest& g, FrontEndScreen* machine) {
  AddTransitionsOnFrame(g, machine, kSpecSheet12Transitions, kSpecSheet12Slots, kSpecSheet12Frame);
}
SBX_SCREEN_HANDLER(sub_821B7B60, game::SpecSheet12InitStates(g, machine))

// The license plate editor.
SBX_SCREEN_HANDLER(sub_82195CE8, FreeBlocks(g, {kPlatePages, kPlateMenu, kPlateEditorData}))
SBX_SCREEN_OPEN_MOVIE(sub_82195D50, kPlateMovie, kPlateAsset)
// PlateEditor::OnMessage32: the step to page 5.
SBX_SCREEN_HANDLER(sub_82195D60, StartTransition(At<ScreenPages>(Global(kPlatePages)), 4, kNoPage, 5))
// PlateEditor::CharLineKind: r3 the line's characters.
extern "C" GUEST_FUNC(sub_82195D98) {
  SBX_TYPE2_SCREENS_FALLBACK(sub_82195D98)
  ctx.r3.u64 = CharLineKind(At<i32_be>(ctx.r3.u32));
}
SBX_SCREEN_HANDLER(sub_82195DE0, CreatePlateEditor(g, machine))
SBX_SCREEN_HANDLER(sub_82195EC0, WaitForScreenMovie(machine, kPlateMovie))
SBX_SCREEN_HANDLER(sub_82196130, CloseScreen(g, machine, dispatcher, kPlateMovie))
// PlateEditor::LeavePage: r3 the dispatcher; the screen waits again (message 31).
SBX_SCREEN_HANDLER(sub_821965F8, PlateLeavePage(At<MessageDispatcher>(ctx.r3.u32)))
SBX_SCREEN_HANDLER(sub_82196658, ResetPlateMovie(g))
SBX_SCREEN_HANDLER(sub_82196F20, FinishRegionAnim(g))
SBX_SCREEN_HANDLER(sub_821971A8, FinishDigitAnim(g))
SBX_SCREEN_HANDLER(sub_82196F98, ShowDigitCells(g))
// PlateEditor::ShowCharLine: r3 the line's kind.
SBX_SCREEN_HANDLER(sub_82197410, ShowCharLine(g, ctx.r3.u32))
SBX_SCREEN_HANDLER(sub_82197570, ShowConfirmCells(g))
// The plate's pictures: r3 the region, the kana; the digits' and the number's
// arrays; the plate; the field.
SBX_SCREEN_HANDLER(sub_82197620, ShowRegion(int32_t(ctx.r3.u32)))
SBX_SCREEN_HANDLER(sub_82197718, ShowKana(int32_t(ctx.r3.u32)))
SBX_SCREEN_HANDLER(sub_82197678, ShowDigits(At<i32_be>(ctx.r3.u32)))
SBX_SCREEN_HANDLER(sub_82197770, ShowNumber(At<i32_be>(ctx.r3.u32)))
SBX_SCREEN_HANDLER(sub_82197818, ShowPlate(g, At<int8_t>(ctx.r3.u32)))
SBX_SCREEN_HANDLER(sub_821978B8, MarkField(int32_t(ctx.r3.u32)))
// The pages: r3 the mode.
SBX_SCREEN_HANDLER(sub_821961D8, PlateNumberPage(g, At<MessageDispatcher>(ctx.r3.u32)))
SBX_SCREEN_HANDLER(sub_821964A0, PlateConfirmPage(g, At<MessageDispatcher>(ctx.r3.u32)))
// The plate's helpers.
// PlateEditor::RandomPlate: r3 a small car, r4 the plate; returns r4.
extern "C" GUEST_FUNC(sub_82195F30) {
  SBX_TYPE2_SCREENS_FALLBACK(sub_82195F30)
  int8_t* plate = At<int8_t>(ctx.r4.u32);
  ctx.r3.u64 = AddressOf(RandomPlate(g, ctx.r3.u32, plate));
}
SBX_SCREEN_HANDLER(sub_821960B8, PreparePlate(g))
SBX_SCREEN_HANDLER(sub_82196DB0, ShowRegionGrid(g))
// r3 the row.
SBX_SCREEN_HANDLER(sub_82196EB0, ShowRegionRow(g, int32_t(ctx.r3.u32)))
// r3 the class number's digit being entered.
SBX_SCREEN_HANDLER(sub_82197058, ColorDigitCells(g, ctx.r3.u32))
SBX_SCREEN_HANDLER(sub_82197220, ShowKanaGrid(g))
SBX_SCREEN_HANDLER(sub_821972D0, FinishKanaAnim(g))
SBX_SCREEN_HANDLER(sub_82197348, ShowNumberCells(g))
SBX_SCREEN_HANDLER(sub_82197A20, EnterRegionGrid(g))
SBX_SCREEN_HANDLER(sub_82197AD8, EnterDigitGrid(g))
SBX_SCREEN_HANDLER(sub_82197B98, EnterKanaGrid(g))
SBX_SCREEN_HANDLER(sub_82197C58, EnterNumberGrid(g))
SBX_SCREEN_HANDLER(sub_82197D18, EnterConfirm(g))
SBX_SCREEN_HANDLER(sub_821979C8, StartPlateEditor(g))
SBX_SCREEN_HANDLER(sub_821994E0, DrawPlateEditor(g, machine, dispatcher))
SBX_SCREEN_HANDLER(sub_821995A0, UpdatePlateEditor(g))
// More pages: r3 the mode.
SBX_SCREEN_HANDLER(sub_82197DA0, PlateRegionPage(g, At<MessageDispatcher>(ctx.r3.u32)))
SBX_SCREEN_HANDLER(sub_82198010, PlateDigitsPage(g, At<MessageDispatcher>(ctx.r3.u32)))
SBX_SCREEN_HANDLER(sub_821982B0, PlateKanaPage(g, At<MessageDispatcher>(ctx.r3.u32)))
// The transitions: r3 the started word; answer done.
#define SBX_PLATE_TRANSITION(name, function)                    \
  extern "C" GUEST_FUNC(name) {                                 \
    SBX_TYPE2_SCREENS_FALLBACK(name)                            \
    ctx.r3.u64 = function(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;   \
  }
SBX_PLATE_TRANSITION(sub_821966A8, PlateRegionsIn)
SBX_PLATE_TRANSITION(sub_821967C0, PlateRegionCell)
SBX_PLATE_TRANSITION(sub_82196888, PlateRegionsOut)
SBX_PLATE_TRANSITION(sub_82196968, PlateDigitCell)
SBX_PLATE_TRANSITION(sub_82196A30, PlateKanaCell)
SBX_PLATE_TRANSITION(sub_82196B80, PlateConfirmCell)
SBX_PLATE_TRANSITION(sub_82196C18, PlateConfirmMoved)
SBX_PLATE_TRANSITION(sub_82196CC8, PlateDone)
SBX_PLATE_TRANSITION(sub_821984A8, PlateOpen)
SBX_PLATE_TRANSITION(sub_82198550, PlateRegionMoved)
SBX_PLATE_TRANSITION(sub_821986D8, PlateToDigits)
SBX_PLATE_TRANSITION(sub_821987D8, PlateDigitMoved)
SBX_PLATE_TRANSITION(sub_821989C8, PlateNextDigit)
SBX_PLATE_TRANSITION(sub_82198A98, PlateDigitsBack)
SBX_PLATE_TRANSITION(sub_82198BB8, PlateToKana)
SBX_PLATE_TRANSITION(sub_82198C50, PlateKanaMoved)
SBX_PLATE_TRANSITION(sub_82198D58, PlateKanaBack)
SBX_PLATE_TRANSITION(sub_82198E68, PlateToNumber)
SBX_PLATE_TRANSITION(sub_82196AD8, PlateNumberCell)
SBX_PLATE_TRANSITION(sub_82198F20, PlateNumberMoved)
SBX_PLATE_TRANSITION(sub_82199120, PlateNextNumberDigit)
SBX_PLATE_TRANSITION(sub_82199200, PlateNumberBack)
SBX_PLATE_TRANSITION(sub_82199320, PlateToConfirm)
SBX_PLATE_TRANSITION(sub_821993E0, PlateConfirmBack)
void game::PlateEditorInitStates(Guest& g, FrontEndScreen* machine) {
  AddTransitionsOnFrame(g, machine, kPlateEditorTransitions, kInitStatesSlots, kInitStatesFrame);
}
SBX_SCREEN_HANDLER(sub_821997B0, game::PlateEditorInitStates(g, machine))

// The build screen.
SBX_SCREEN_HANDLER(sub_82199D90, DestroyBuildScreen(g))
SBX_SCREEN_OPEN_MOVIE(sub_82199E18, kBuildMovie, kBuildAsset)
SBX_SCREEN_HANDLER(sub_8219A248, CreateBuildScreen(g, machine))
SBX_SCREEN_HANDLER(sub_8219A360, WaitForScreenMovie(machine, kBuildMovie))
SBX_SCREEN_HANDLER(sub_8219A5C8, SaveBuildStates())
// BuildList::RemoveAt: r3 the list, r4 the position.
SBX_SCREEN_HANDLER(sub_8219A628, RivalEntryListRemoveAt(At<RivalEntryList>(ctx.r3.u32), ctx.r4.u32))
SBX_SCREEN_HANDLER(sub_8219A760, UnloadBuildScreen(g, machine))
// Screen::LeaveToHub (the plate editor's and build screen's (8, 3)): back to
// the hub (message 6), waiting.
SBX_SCREEN_HANDLER(sub_8219A7C8, QueueMessage(dispatcher, kBackToHubMessage);
                   machine->machine.state = kWaiting)
SBX_SCREEN_HANDLER(sub_8219A820, CloseScreen(g, machine, dispatcher, kBuildMovie))
// BuildScreen::LeavePage: r3 the dispatcher.
SBX_SCREEN_HANDLER(sub_8219A8C8, game::BuildLeavePage(g, At<MessageDispatcher>(ctx.r3.u32)))
SBX_SCREEN_HANDLER(sub_8219ED80, EnterBuildScreen(g))
SBX_SCREEN_HANDLER(sub_8219E748, FillBuildScreen(g))
SBX_SCREEN_HANDLER(sub_8219A958, SetUpBuildStatus(g))
// The pages: r3 the mode (not read).
SBX_SCREEN_HANDLER(sub_8219D3E0, game::BuildGroupsPage(g))
SBX_SCREEN_HANDLER(sub_8219D568, game::BuildBuildsPage(g))
SBX_SCREEN_HANDLER(sub_8219D6E8, game::BuildBuildPage(g))
SBX_SCREEN_HANDLER(sub_82199E28, game::BuildDetailsPage(g))
// The jumps: true when the cursor jumped.
#define SBX_BUILD_JUMP(name, call)               \
  extern "C" GUEST_FUNC(name) {                  \
    SBX_TYPE2_SCREENS_FALLBACK(name)             \
    ctx.r3.u64 = (call) ? 1 : 0;                 \
  }
SBX_BUILD_JUMP(sub_8219C0E8, JumpGroup(g, true))
SBX_BUILD_JUMP(sub_8219C2D8, JumpGroup(g, false))
SBX_BUILD_JUMP(sub_8219C4C8, JumpBuild(g, true, 61, true))
SBX_BUILD_JUMP(sub_8219C868, JumpBuild(g, false, 61, true))
SBX_BUILD_JUMP(sub_8219CB20, JumpBuild(g, true, 93, false))
SBX_BUILD_JUMP(sub_8219CEC0, JumpBuild(g, false, 93, false))
void game::BuildScreenInitStates(Guest& g, FrontEndScreen* machine) {
  AddTransitionsOnFrame(g, machine, kBuildScreenTransitions, kInitStatesSlots, kInitStatesFrame);
}
SBX_SCREEN_HANDLER(sub_8219FBE0, game::BuildScreenInitStates(g, machine))
