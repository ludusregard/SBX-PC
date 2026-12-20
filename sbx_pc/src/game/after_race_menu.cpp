// The menu after a race (AfterRaceMenu, UI movie 9):
// up to four items by the race's kind (retry, the replay save, leaving...),
// the replay list where the save picks a slot, the confirm dialog and the
// answer the race HUD machine reads.

#include "base/settings.h"
#include "game/car_registry.h"
#include "game/front_end_movies.h"
#include "game/memory.h"
#include "game/menu_sounds.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/replay_snapshots.h"
#include "game/save_interface.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "game/xapi.h"
#include "hooks/autosave.h"

#include <cstring>
#include <iterator>


namespace game {
namespace {

using guest::At;
using guest::Element;
using guest::Guest;


// [each] the object.
constexpr uint32_t kAfterRaceScreen = 0x826C7FB0;
constexpr uint32_t kAfterRaceMenu = 0x826C7FB4;
constexpr uint32_t kAfterRacePages = 0x826C7FB8;
constexpr uint32_t kAfterRaceList = 0x826C7FBC;
constexpr uint32_t kSaveBuffers = 0x8280F1F8;  // Holds the SaveBuffers' address.
// Each kind's item ids, four words (-1 ends them): 0, 1 and 7 answer at once,
// 2 saves the replay, the others end the race after the confirm dialog.
constexpr uint32_t kMenuItems = 0x820100E0;
constexpr uint32_t kItemsPerKind = 4;
constexpr uint32_t kFinalizeError = 0x8201015C;  // "error ... ResultMenu::Finalize".

constexpr uint32_t kMenuMovie = 9;
constexpr uint32_t kItemString = 1961;  // + the item's id.
constexpr uint32_t kSlotString = 472;   // A replay slot's number.
constexpr uint32_t kEmptySlotString = 473;
constexpr int32_t kListRows = 6;

constexpr int32_t kLiveScene = -1;
constexpr int32_t kReplayScene = 0;
constexpr int32_t kListScene = 2;
constexpr int32_t kItemScene = 4;

enum Page : int32_t {
  kStartPage = 0,
  kMainPage = 1,
  kSavePage = 2,
  kSlotPage = 3,
  kNoDevicePage = 4,
  kListPage = 5,
  kConfirmPage = 6,
  kAnswerPage = 7,
};
enum Step : int32_t {
  kIntro = 0,
  kShowMain = 1,
  kBackToMain = 2,
  kMoveMain = 3,
  kCloseMain = 4,
  kOpenList = 5,
  kShowListRow = 6,
  kMoveList = 7,
  kCloseList = 8,
  kEndListRow = 9,
};

constexpr uint32_t kAcceptSound = 0;
constexpr uint32_t kBackSound = 2;
constexpr uint32_t kMoveSound = 4;

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }
AfterRaceMenu* Menu() { return At<AfterRaceMenu>(Global(kAfterRaceMenu)); }
ScreenPages* Pages() { return At<ScreenPages>(Global(kAfterRacePages)); }
MenuList* List() { return At<MenuList>(Global(kAfterRaceList)); }
uint32_t Movie() { return At<AfterRaceScreen>(Global(kAfterRaceScreen))->movie; }
SaveBuffers* Buffers() { return At<SaveBuffers>(Global(kSaveBuffers)); }

int32_t ItemId(uint32_t kind, uint32_t index) {
  return *Element<i32_be>(kMenuItems, kind * kItemsPerKind + index);
}

MovieNode* FindNode(uint32_t movie, int32_t scene, int32_t index) {
  return UiMovieFindNode(MovieAt(movie), scene, index);
}
MovieGroup* Group(MovieNode* node) { return reinterpret_cast<MovieGroup*>(node); }
MovieGroup* FindGroup(uint32_t movie, int32_t scene, int32_t index) {
  return Group(FindNode(movie, scene, index));
}

int32_t Selection() { return int32_t(uint32_t(List()->selection)); }
int32_t PreviousSelection() { return int32_t(uint32_t(List()->previous_selection)); }
int32_t Top() { return int32_t(uint32_t(List()->unknown_4[0])); }

void Go(int32_t page, int32_t step, int32_t after) { ScreenPagesGo(Pages(), page, step, after); }
void PlaySound(Guest& g, uint32_t sound) { PlayMenuCue(g, sound); }  // MenuSound::Play
void PlayNamed(Guest& g, uint32_t movie, int32_t named) {
  UiMoviePlayNamed(g, At<UiMovie>(movie), named, 0u, 0u, 0u, 0u);
}
void FinishNamed(Guest& g, uint32_t movie, int32_t named) {
  UiMovieFinishNamed(g, MovieAt(movie), named);
}
uint32_t DeviceState(Guest& g) { return hooks::SaveGameDeviceState(g, 0u); }

// UiMovie::SetText on a child of the replay scene (the string's arguments in
// r7 to r10).
void SetReplayText(Guest& g, uint32_t movie, int32_t child, uint32_t string, uint32_t a = 0,
                   uint32_t b = 0, uint32_t c = 0, uint32_t d = 0) {
  UiMovieSetText(g, At<UiMovie>(movie), kReplayScene, child, string, a, b, c, d);
}
void ClearReplayText(Guest& g, uint32_t movie, int32_t child) {
  UiMovieClearText(g, At<UiMovie>(movie), kReplayScene, child);
}

// The list's arrow at the selected row (40 a row).
void PlaceListArrow(uint32_t movie) {
  Child(FindGroup(movie, kListScene, 0), 0)->y = float(double(int64_t(Selection() * 40)));
}

}  // namespace

// ---- The items

namespace {

// The kind's items' texts; children past them or past four hidden.
void ShowItems(Guest& g) {
  const uint32_t movie = Movie();
  MovieGroup* group = FindGroup(movie, kItemScene, 0);
  for (int32_t i = 0; i < group->child_count; i++) {
    const int32_t id = ItemId(Menu()->kind, uint32_t(i));
    const int32_t child = group->first_child + i;
    if (id != -1 && i < int32_t(kItemsPerKind)) {
      UiMovieSetText(g, At<UiMovie>(movie), kItemScene, child, kItemString + id, 0u, 0u, 0u, 0u);
    } else {
      FindNode(movie, kItemScene, child)->visible = 0;
    }
  }
}

// Enabled items yellow, the others white.
void ColorItems(Guest& g, AfterRaceScreen* screen) {
  MovieGroup* group = FindGroup(screen->movie, kItemScene, 0);
  for (int32_t i = 0; i < group->child_count; i++) {
    const bool enabled = game::MenuListIsEnabled(List(), i) != 0;  // MenuList::IsEnabled
    const int32_t child = group->first_child + i;
    FindNode(screen->movie, kItemScene, child)->red = enabled ? 205 : 255;
    FindNode(screen->movie, kItemScene, child)->green = enabled ? 235 : 255;
    FindNode(screen->movie, kItemScene, child)->blue = enabled ? 67 : 255;
  }
}

// The list on the kind's items, the kept selection; with no_saving, items 1
// and 2 grayed.
void SetUpItems(Guest& g) {
  InitScreenList(g, List(), uint32_t(Menu()->item_count), uint32_t(Menu()->item_count), 1, 144);
  game::MenuListSetSelection(List(), uint32_t(Menu()->main_selection));  // MenuList::SetSelection
  if (Menu()->no_saving != 0) {
    for (int32_t i = 0; i < Menu()->item_count; i++) {
      const int32_t id = ItemId(Menu()->kind, uint32_t(i));
      if (id == 1 || id == 2) {
        game::MenuListSetEnabled(List(), i, 0u);  // MenuList::SetEnabled
      }
    }
  }
  ShowItems(g);
}

// ---- The replay list

// A replay's figures on the replay scene: its date, mode, time and car and
// its course or event; an empty slot's texts cleared.
// The original's frame: SetText's ninth argument and the event names' table.
struct ShowReplayFrame {
  uint8_t linkage[84];
  u32_be minute;  // SetText's ninth argument.
  uint8_t unknown_88[8];
  u32_be event_names[8];
};
GUEST_OFFSET(ShowReplayFrame, minute, 84);
GUEST_OFFSET(ShowReplayFrame, event_names, 96);

void ShowReplay(Guest& g, const ReplayRecord* record) {
  guest::StackFrame frame(g.ctx, 160);
  ShowReplayFrame* locals = At<ShowReplayFrame>(frame.Local(0));
  const uint32_t movie = Movie();
  uint32_t time = record->time;
  // Past 59 minutes it shows 59:59.999.
  if ((time & 0x7FFF0000) > (59u << 16)) {
    time = (time & 0x80000000) | (59u << 16) | (59u << 10) | 999u;
  }
  if (record->number == 0) {
    for (const int32_t child : {6, 7, 10, 16, 17, 18}) {
      ClearReplayText(g, movie, child);
    }
    reinterpret_cast<MoviePicture*>(FindNode(movie, kReplayScene, 14))->texture_entry = 0;
    ClearReplayText(g, movie, 9);
    return;
  }
  locals->minute = uint32_t(record->minute);
  SetReplayText(g, movie, 6, 531, record->year, record->month, record->day, record->hour);
  SetReplayText(g, movie, 7, 474 + record->mode);
  SetReplayText(g, movie, 10, 529, (time >> 16) & 0x7FFF, (time >> 10) & 0x3F, time & 0x3FF);
  const uint32_t car = record->unknown_24;
  SetReplayText(g, movie, 16, CarString(CarText::kMaker, int32_t(uint32_t(car))));
  SetReplayText(g, movie, 17, CarString(CarText::kClass, int32_t(uint32_t(car))));
  SetReplayText(g, movie, 18, CarString(CarText::kName, int32_t(uint32_t(car))));
  switch (uint32_t(record->mode)) {
    case 0:
      reinterpret_cast<MoviePicture*>(FindNode(movie, kReplayScene, 14))->texture_entry = 0;
      SetReplayText(g, movie, 9, 4651 + record->unknown_32);
      break;
    case 1:
    case 3: {
      // The event's names, a table the game builds on its frame and indexes
      // unchecked.
      constexpr uint32_t kEventNames[8] = {396, 397, 398, 399, 402, 403, 405, 404};
      for (uint32_t i = 0; i < std::size(kEventNames); i++) {
        locals->event_names[i] = kEventNames[i];
      }
      reinterpret_cast<MoviePicture*>(FindNode(movie, kReplayScene, 14))->texture_entry = 1;
      const uint32_t names = guest::AddressOf(locals->event_names);
      SetReplayText(g, movie, 9, *Element<u32_be>(names, record->unknown_32));
      break;
    }
    case 2:
      reinterpret_cast<MoviePicture*>(FindNode(movie, kReplayScene, 14))->texture_entry = 0;
      SetReplayText(g, movie, 9, 478);
      break;
  }
}

// The six rows from the first shown: each slot's number, or the empty text;
// the arrows up (node 4) and down (node 5) shown when the list scrolls.
void ShowList(Guest& g) {
  SaveBuffers* buffers = Buffers();
  const int32_t count = buffers->count;
  const uint32_t records = buffers->records;
  const uint32_t movie = Movie();
  const int32_t top = Top();
  const int32_t rows = count < kListRows ? count : kListRows;
  MovieGroup* group = FindGroup(movie, kListScene, 0);
  for (uint32_t i = 0; i < uint32_t(kListRows); i++) {
    UiMovieClearNodeText(g, At<UiMovie>(movie), Child(group, i + 5));
  }
  for (int32_t i = 0; i < rows; i++) {
    MovieNode* row = Child(group, uint32_t(i + 5));
    const int32_t number = Element<ReplayRecord>(records, uint32_t(top + i))->number;
    UiMovieSetNodeText(g, At<UiMovie>(movie), row, number == 0 ? kEmptySlotString : kSlotString,
                       uint32_t(number));
  }
  bool up = false, down = false;
  if (count > kListRows) {
    up = top != 0;
    down = top != count - kListRows;
  }
  FindNode(movie, kReplayScene, 4)->visible = up ? 1 : 0;
  FindNode(movie, kReplayScene, 5)->visible = down ? 1 : 0;
}

// The replays' list (at most six rows shown), the arrow at the row, the rows
// and the selected replay.
void SetUpList(Guest& g) {
  SaveBuffers* buffers = Buffers();
  const int32_t count = buffers->count;
  const uint32_t records = buffers->records;
  const uint32_t movie = Movie();
  InitScreenList(g, List(), uint32_t(count), uint32_t(count < kListRows ? count : kListRows), 1, 144);
  PlaceListArrow(movie);
  ShowList(g);
  ShowReplay(g, Element<ReplayRecord>(records, uint32_t(Selection())));
}

// AfterRaceMenu::SaveReplay: the race's record (the date, its car, time and
// mode) built on the frame and the slot question asked over the selected row.
void SaveReplay(Guest& g) {
  guest::StackFrame frame(g.ctx, 176);  // The original's: the record is handed on.
  RaceData* race = At<RaceData>(Global(kRaceDataPointer));
  RaceEntries* entries = &race->entries;
  const uint32_t slot = uint32_t(Top() + Selection());
  RaceEntriesAt(entries, -1);
  ReplayRecord* record = At<ReplayRecord>(frame.Local(80));
  std::memset(record, 0, sizeof(ReplayRecord));
  const uint32_t replay = Global(kReplay);
  game::xapi::LocalTimeNow(g, reinterpret_cast<game::LocalTime*>(record));  // The local time into the record.
  record->unknown_24 = race->racers.records[0].car.car_id;
  record->time = RaceEntriesAt(entries, -1)->parts[0].time;
  switch (uint32_t(race->play_mode)) {
    case RaceData::kPlayCareer:
      record->unknown_32 = RaceEntriesAt(entries, -1)->parts[1].unknown_4;
      record->mode = 0;
      break;
    case 2:
      record->unknown_32 = *reinterpret_cast<u32_be*>(RaceEntriesAt(entries, -1)->unknown_3892);
      record->mode = 1;
      break;
    case RaceData::kPlaySplitScreen:
      record->unknown_32 = 0;
      record->mode = 2;
      break;
    case RaceData::kPlaySystemLink:
      record->unknown_32 = *reinterpret_cast<u32_be*>(RaceEntriesAt(entries, -1)->unknown_3892);
      record->mode = 3;
      break;
  }
  RaceDialogAskSlot(g, slot, guest::AddressOf(record), replay);
}

// ---- Steps (the step's started word; true once it has ended)

void LoopSelectedItem(Guest& g, uint32_t movie) {
  PlayAnimation(g, movie, kItemScene, Selection() + 1, 1);
  LoopAnimation(g, movie, kItemScene, Selection() + 1);
}

bool Intro(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    *started = 1;
    PlayAnimation(g, Movie(), kLiveScene, 0);
  }
  return RunScreenMovie(g, movie) == 0;
}

// The menu's loop, the row's and the named loop 40.
bool ShowMain(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    *started = 1;
    PlayAnimation(g, movie, kLiveScene, 2);
    LoopAnimation(g, movie, kLiveScene, 2);
    LoopSelectedItem(g, movie);
    PlayNamed(g, movie, 40);
    LoopNamed(MovieAt(movie), 40);
  }
  RunScreenMovie(g, movie);
  return true;
}

bool BackToMain(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    *started = 1;
    LoopSelectedItem(g, movie);
  }
  RunScreenMovie(g, movie);
  return true;
}

bool MoveMain(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    *started = 1;
    FinishAnimation(g, Movie(), kItemScene, PreviousSelection() + 1);
    LoopSelectedItem(g, Movie());
  }
  RunScreenMovie(g, movie);
  return true;
}

bool CloseMain(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    *started = 1;
    FinishAnimation(g, Movie(), kItemScene, Selection() + 1);
    FinishAnimation(g, Movie(), kLiveScene, 2);
    FinishNamed(g, Movie(), 40);
    PlayAnimation(g, Movie(), kLiveScene, 1);
  }
  return RunScreenMovie(g, movie) == 0;
}

// The selection kept, the row's loop finished, the list set up and opened
// (named 51).
bool OpenList(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    const int32_t row = Selection();
    Menu()->main_selection = row;
    FinishAnimation(g, movie, kItemScene, row + 1);
    PlayNamed(g, movie, 51);
    SetUpList(g);
    *started = 1;
  }
  return RunScreenMovie(g, movie) == 0;
}

// The list row's named loop (2 + the row).
bool ShowListRow(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    const int32_t named = Selection() + 2;
    PlayNamed(g, movie, named);
    LoopNamed(MovieAt(movie), named);
    *started = 1;
  }
  RunScreenMovie(g, movie);
  return true;
}

// A move: the rows' loops, the replay shown; a wrap puts the arrow at the
// row; else a step past the rows shown sets the row coming in (named 12 up
// with the row above, 13 down with the row below); a scroll redraws the rows
// and plays the arrows' named 24 (up) or 25 (down).
bool MoveList(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    const int32_t row = Selection();
    const int32_t previous = PreviousSelection();
    MenuList* list = List();
    const int32_t top = int32_t(uint32_t(list->unknown_4[0]));
    const int32_t scrolled = int32_t(uint32_t(list->unknown_4[0]) - uint32_t(list->unknown_4[1]));
    const uint32_t wrapped = list->unknown_32;
    const uint32_t records = Buffers()->records;
    FinishNamed(g, movie, previous + 2);
    PlayNamed(g, movie, row + 2);
    LoopNamed(MovieAt(movie), row + 2);
    ShowReplay(g, Element<ReplayRecord>(records, uint32_t(top + row)));
    FinishNamed(g, movie, 12);
    FinishNamed(g, movie, 13);
    MovieGroup* rows = FindGroup(movie, kListScene, 0);
    if (wrapped != 0) {
      PlaceListArrow(movie);
    } else {
      const int32_t moved = int32_t(uint32_t(List()->unknown_24[0]));
      if (moved < 0) {
        const int32_t number = Element<ReplayRecord>(records, uint32_t(top))->number;
        UiMovieSetNodeText(g, At<UiMovie>(movie), Child(rows, 15), kSlotString, uint32_t(number));
        PlayNamed(g, movie, 12);
      } else if (moved > 0) {
        const int32_t number = Element<ReplayRecord>(records, uint32_t(top + kListRows))->number;
        UiMovieSetNodeText(g, At<UiMovie>(movie), Child(rows, 11), kSlotString, uint32_t(number));
        PlayNamed(g, movie, 13);
      }
    }
    if (scrolled != 0) {
      FinishNamed(g, movie, 25);
      FinishNamed(g, movie, 24);
      ShowList(g);
      PlayNamed(g, movie, scrolled > 0 ? 25 : 24);
    }
    *started = 1;
  }
  RunScreenMovie(g, movie);
  return true;
}

// The row's loop finished, the list closed (named 52) and the items set up.
bool CloseList(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    FinishNamed(g, movie, Selection() + 2);
    PlayNamed(g, movie, 52);
    SetUpItems(g);
    *started = 1;
  }
  return RunScreenMovie(g, movie) == 0;
}

bool EndListRow(Guest& g, u32_be* started) {
  const uint32_t movie = Movie();
  if (*started == 0) {
    FinishNamed(g, movie, Selection() + 2);
    *started = 1;
  }
  RunScreenMovie(g, movie);
  return true;
}

using StepFunction = bool (*)(Guest& g, u32_be* started);
constexpr StepFunction kSteps[] = {Intro,    ShowMain,    BackToMain, MoveMain,  CloseMain,
                                   OpenList, ShowListRow, MoveList,   CloseList, EndListRow};
static_assert(std::size(kSteps) == kEndListRow + 1);

// ---- Pages (the answer the race HUD machine reads; 0 none)

uint32_t StartPage(Guest& g) {
  ColorItems(g, At<AfterRaceScreen>(Global(kAfterRaceScreen)));
  Go(kMainPage, kShowMain, -1);
  return 0;
}

// A move animates the rows; accept runs the item.
uint32_t MainPage(Guest& g) {
  MenuListUpdate(g, List());
  const uint32_t row = uint32_t(Selection());
  if (List()->unknown_24[0] != 0) {
    Go(kMainPage, kMoveMain, -1);
    PlaySound(g, kMoveSound);
  }
  if (!MenuListAccepted(g, List())) {
    return 0;
  }
  PlaySound(g, kAcceptSound);
  AfterRaceMenu* menu = Menu();
  const uint32_t id = uint32_t(ItemId(menu->kind, row));
  // Items that end the race: the answer, then the confirm dialog's message.
  uint32_t answer = 0, message = 0;
  switch (id) {
    case 0:
    case 1:
    case 7:
      menu->answer_page = id == 7 ? 8 : id + 1;
      Go(kAnswerPage, kCloseMain, -1);
      return 0;
    case 2:  // Save the replay.
      Go(kSavePage, -1, -1);
      game::SaveBuffersCreate(g);  // SaveBuffers::Create
      RaceDialogStartSave(g);
      return 0;
    case 3:
      answer = 4, message = 0;
      break;
    case 4:
      answer = 5, message = 1;
      break;
    case 5:
      answer = 6, message = 3;
      break;
    case 6:
      answer = 7, message = 2;
      break;
    case 8:
      answer = 9, message = 2;
      break;
    default:
      return 0;
  }
  menu->answer_page = answer;
  RaceDialogOpen(g, message, 0);
  Go(kConfirmPage, -1, -1);
  return 0;
}

// The save's notice: yes opens the replay list, no goes back.
uint32_t SavePage(Guest& g) {
  const uint32_t answer = RaceDialogUpdate(g);
  if (answer == 1) {
    Go(kListPage, kOpenList, kShowListRow);
  } else if (answer == 2) {
    Go(kMainPage, -1, -1);
    DestroySaveBuffers(g);
  }
  return 0;
}

// The slot question: back to the list, or the list closed.
uint32_t SlotPage(Guest& g) {
  const uint32_t answer = RaceDialogUpdate(g);
  if (answer == 1) {
    Go(kListPage, kShowListRow, -1);
    SetUpList(g);
  } else if (answer == 2) {
    DestroySaveBuffers(g);
    Go(kMainPage, kCloseList, kBackToMain);
  }
  return 0;
}

// The storage device was lost: once answered, the list closes.
uint32_t NoDevicePage(Guest& g) {
  if (RaceDialogUpdate(g) != 0) {
    DestroySaveBuffers(g);
    Go(kMainPage, kCloseList, kBackToMain);
  }
  return 0;
}

// The replay list: a move or a scroll animates it; accept asks for the slot,
// back closes it. The link's results or a lost storage device close it too.
uint32_t ListPage(Guest& g) {
  if (Menu()->leave_list == 1) {
    DestroySaveBuffers(g);
    Go(kMainPage, kCloseList, kBackToMain);
  }
  if (DeviceState(g) == 1) {
    RaceDialogShowSaving(g);
    Go(kNoDevicePage, -1, -1);
  }
  MenuListUpdate(g, List());
  MenuList* list = List();
  if (list->unknown_24[0] != 0 || list->unknown_4[0] != list->unknown_4[1]) {
    Go(kListPage, kMoveList, -1);
    PlaySound(g, kMoveSound);
  } else if (MenuListAccepted(g, List())) {
    PlaySound(g, kAcceptSound);
    Go(kSlotPage, kEndListRow, -1);
    SaveReplay(g);
  } else if (MenuListCancelled(g, List())) {
    DestroySaveBuffers(g);
    Go(kMainPage, kCloseList, kBackToMain);
    PlaySound(g, kBackSound);
  }
  return 0;
}

// The confirm dialog; yes closes the menu, no goes back to the list.
uint32_t ConfirmPage(Guest& g) {
  const uint32_t answer = RaceDialogUpdate(g);
  if (answer == 1) {
    Go(kAnswerPage, kCloseMain, -1);
  } else if (answer == 2) {
    Go(kMainPage, -1, -1);
  }
  return 0;
}

uint32_t AnswerPage() { return Menu()->answer_page; }

}  // namespace

// ---- The menu

void AfterRaceMenuCreate(Guest& g) {
  constexpr uint32_t kMemCommit = 0x1000, kPageReadWrite = 4;
  auto alloc = [&](uint32_t bytes) {
    return memory::AllocateVirtual(g, 0u, bytes, kMemCommit, kPageReadWrite);  // VirtualAlloc
  };
  Global(kAfterRaceScreen) = alloc(sizeof(AfterRaceScreen));
  Global(kAfterRaceMenu) = alloc(sizeof(AfterRaceMenu));
  Global(kAfterRacePages) = alloc(sizeof(ScreenPages));
  ScreenPagesInit(Pages(), 1);
  Global(kAfterRaceList) = alloc(sizeof(MenuList));
  if (MenuList* list = List()) {
    list->enabled = 0;
    list->unknown_60 = 0;
  }
}

void AfterRaceMenuDestroy(Guest& g) {
  constexpr uint32_t kMemRelease = 0x8000;
  if (Global(kAfterRaceScreen) == 0) {
    game::xapi::OutputDebugText(g, kFinalizeError);  // OutputDebugStringA
    return;
  }
  game::ReleaseMenuList(g, At<game::MenuList>(Global(kAfterRaceList)));  // MenuList::Release
  for (const uint32_t global : {kAfterRaceScreen, kAfterRaceMenu, kAfterRaceList, kAfterRacePages}) {
    memory::FreeVirtual(g, uint32_t(Global(global)), 0u, kMemRelease);  // VirtualFree
    Global(global) = 0;
  }
}

// The kind's items (up to the first -1, at most four), the list set up, the
// intro first.
void AfterRaceMenuOpen(Guest& g, AfterRaceScreen* screen, uint32_t kind, uint32_t no_saving) {
  Menu()->kind = kind;
  screen->movie = ScreenMovieById(kMenuMovie);
  UiMovieResetPose(At<UiMovie>(uint32_t(screen->movie)));  // UiMovie::ResetPose
  AfterRaceMenu* menu = Menu();
  menu->item_count = int32_t(kItemsPerKind);
  for (uint32_t i = 0; i < kItemsPerKind; i++) {
    if (ItemId(menu->kind, i) == -1) {
      menu->item_count = int32_t(i);
      break;
    }
  }
  Menu()->no_saving = no_saving;
  Menu()->main_selection = 0;
  SetUpItems(g);
  ScreenPagesInit(Pages(), 1);
  ScreenPagesGo(Pages(), kStartPage, kIntro, -1);
  Menu()->leave_list = 0;
}

uint32_t AfterRaceMenuUpdate(Guest& g) {
  switch (Pages()->page) {
    case kStartPage:
      return StartPage(g);
    case kMainPage:
      return MainPage(g);
    case kSavePage:
      return SavePage(g);
    case kSlotPage:
      return SlotPage(g);
    case kNoDevicePage:
      return NoDevicePage(g);
    case kListPage:
      return ListPage(g);
    case kConfirmPage:
      return ConfirmPage(g);
    case kAnswerPage:
      return AnswerPage();
  }
  return 0;  // -1, or past the table (the game calls a word of its frame).
}

// The running step, or the movie; the dialog over pages 2 to 4 and 6.
void AfterRaceMenuDraw(Guest& g, AfterRaceScreen* screen) {
  ScreenPages* pages = Pages();
  const int32_t step = pages->pending;
  if (step < 0) {
    RunScreenMovie(g, screen->movie);
  } else if (step < int32_t(std::size(kSteps))) {
    const bool done = kSteps[step](g, &pages->unknown_24);
    ScreenPagesFinish(Pages(), done);
  }
  const int32_t page = Pages()->page;
  if ((page >= kSavePage && page <= kNoDevicePage) || page == kConfirmPage) {
    RaceDialogDraw(g);
  }
}

bool AfterRaceMenuNotOnList() { return Pages()->page != kListPage; }

}  // namespace game

using guest::At;
using guest::Guest;

#define SBX_AFTER_RACE_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();              \
  Guest g(ctx, base);

// The steps: r3 the step's started word; r3 = 1 once ended.
extern "C" GUEST_FUNC(sub_822183D8) {
  SBX_AFTER_RACE_FALLBACK(sub_822183D8)
  ctx.r3.u64 = game::Intro(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82218450) {
  SBX_AFTER_RACE_FALLBACK(sub_82218450)
  ctx.r3.u64 = game::ShowMain(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82218550) {
  SBX_AFTER_RACE_FALLBACK(sub_82218550)
  ctx.r3.u64 = game::BackToMain(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_822186C8) {
  SBX_AFTER_RACE_FALLBACK(sub_822186C8)
  ctx.r3.u64 = game::MoveMain(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_822185F8) {
  SBX_AFTER_RACE_FALLBACK(sub_822185F8)
  ctx.r3.u64 = game::CloseMain(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_822195C0) {
  SBX_AFTER_RACE_FALLBACK(sub_822195C0)
  ctx.r3.u64 = game::OpenList(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82218780) {
  SBX_AFTER_RACE_FALLBACK(sub_82218780)
  ctx.r3.u64 = game::ShowListRow(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82219070) {
  SBX_AFTER_RACE_FALLBACK(sub_82219070)
  ctx.r3.u64 = game::MoveList(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82219670) {
  SBX_AFTER_RACE_FALLBACK(sub_82219670)
  ctx.r3.u64 = game::CloseList(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82218808) {
  SBX_AFTER_RACE_FALLBACK(sub_82218808)
  ctx.r3.u64 = game::EndListRow(g, At<guest::u32_be>(ctx.r3.u32)) ? 1 : 0;
}

// The pages: r3 the answer (0 none).
extern "C" GUEST_FUNC(sub_82219508) {
  SBX_AFTER_RACE_FALLBACK(sub_82219508)
  ctx.r3.u64 = game::StartPage(g);
}

extern "C" GUEST_FUNC(sub_82218150) {
  SBX_AFTER_RACE_FALLBACK(sub_82218150)
  ctx.r3.u64 = game::MainPage(g);
}

extern "C" GUEST_FUNC(sub_822182B8) {
  SBX_AFTER_RACE_FALLBACK(sub_822182B8)
  ctx.r3.u64 = game::SavePage(g);
}

extern "C" GUEST_FUNC(sub_82219550) {
  SBX_AFTER_RACE_FALLBACK(sub_82219550)
  ctx.r3.u64 = game::SlotPage(g);
}

extern "C" GUEST_FUNC(sub_82218328) {
  SBX_AFTER_RACE_FALLBACK(sub_82218328)
  ctx.r3.u64 = game::NoDevicePage(g);
}

extern "C" GUEST_FUNC(sub_82218F40) {
  SBX_AFTER_RACE_FALLBACK(sub_82218F40)
  ctx.r3.u64 = game::ListPage(g);
}

extern "C" GUEST_FUNC(sub_82218370) {
  SBX_AFTER_RACE_FALLBACK(sub_82218370)
  ctx.r3.u64 = game::ConfirmPage(g);
}

extern "C" GUEST_FUNC(sub_822183C8) {
  SBX_AFTER_RACE_FALLBACK(sub_822183C8)
  ctx.r3.u64 = game::AnswerPage();
}

// The menu: Create, Destroy, Open (r3 the screen, r4 the kind, r5 items 1 and
// 2 grayed), Update (r3 the answer), Draw (r3 the screen), NotOnList (r3).
extern "C" GUEST_FUNC(sub_82218E98) {
  SBX_AFTER_RACE_FALLBACK(sub_82218E98)
  game::AfterRaceMenuCreate(g);
}

extern "C" GUEST_FUNC(sub_82218090) {
  SBX_AFTER_RACE_FALLBACK(sub_82218090)
  game::AfterRaceMenuDestroy(g);
}

extern "C" GUEST_FUNC(sub_82219710) {
  SBX_AFTER_RACE_FALLBACK(sub_82219710)
  game::AfterRaceMenuOpen(g, At<game::AfterRaceScreen>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

extern "C" GUEST_FUNC(sub_822199C8) {
  SBX_AFTER_RACE_FALLBACK(sub_822199C8)
  ctx.r3.u64 = game::AfterRaceMenuUpdate(g);
}

extern "C" GUEST_FUNC(sub_822197F0) {
  SBX_AFTER_RACE_FALLBACK(sub_822197F0)
  game::AfterRaceMenuDraw(g, At<game::AfterRaceScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82218888) {
  SBX_AFTER_RACE_FALLBACK(sub_82218888)
  ctx.r3.u64 = game::AfterRaceMenuNotOnList() ? 1 : 0;
}

// Close: the list's flags freed.
void game::AfterRaceMenuClose(Guest& g) {
  ReleaseMenuList(g, At<MenuList>(Global(kAfterRaceList)));
}

// r3 unused.
extern "C" GUEST_FUNC(sub_82218140) {
  SBX_AFTER_RACE_FALLBACK(sub_82218140)
  game::AfterRaceMenuClose(g);
}
  // MenuList::Release

// The helpers: no arguments unless noted.
extern "C" GUEST_FUNC(sub_822188A8) {
  SBX_AFTER_RACE_FALLBACK(sub_822188A8)
  game::ShowItems(g);
}

extern "C" GUEST_FUNC(sub_82219410) {
  SBX_AFTER_RACE_FALLBACK(sub_82219410)
  game::ColorItems(g, At<game::AfterRaceScreen>(ctx.r3.u32));
}
  // r3 the screen
extern "C" GUEST_FUNC(sub_82219270) {
  SBX_AFTER_RACE_FALLBACK(sub_82219270)
  game::SetUpItems(g);
}

extern "C" GUEST_FUNC(sub_82218968) {
  SBX_AFTER_RACE_FALLBACK(sub_82218968)
  game::ShowList(g);
}

extern "C" GUEST_FUNC(sub_82218B00) {
  SBX_AFTER_RACE_FALLBACK(sub_82218B00)
  game::ShowReplay(g, At<game::ReplayRecord>(ctx.r3.u32));
}
  // r3 the record
extern "C" GUEST_FUNC(sub_82219348) {
  SBX_AFTER_RACE_FALLBACK(sub_82219348)
  game::SetUpList(g);
}

extern "C" GUEST_FUNC(sub_82218D68) {
  SBX_AFTER_RACE_FALLBACK(sub_82218D68)
  game::SaveReplay(g);
}
