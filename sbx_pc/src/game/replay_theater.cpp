// The type 10 mode's replay theater: its machine,
// set-up, answers to the mode's messages and leave. Its pages, list and data
// are globals its Create allocates.

#include <cstddef>
#include <iterator>

#include "base/settings.h"
#include "game/car_registry.h"
#include "game/car_spec.h"
#include "game/front_end_movies.h"
#include "game/front_end_screens.h"
#include "game/game_modes.h"
#include "game/menu.h"
#include "game/mode_tick.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/replay_snapshots.h"
#include "game/replay_theater.h"
#include "game/save_data.h"
#include "game/save_interface.h"
#include "game/type2_screens.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movies.h"
#include "game/ui_movie_text.h"
#include "hooks/autosave.h"
#include "renderer/buffers.h"


namespace {

using namespace game;
using guest::AddressOf;
using guest::At;
using guest::Guest;


constexpr uint32_t kTheaterPages = 0x8280F1E8;
constexpr uint32_t kTheaterList = 0x8280F1EC;
constexpr uint32_t kTheaterData = 0x8280F1F0;
constexpr uint32_t kTheaterMovie = 45;
constexpr uint32_t kTheaterAsset = 22590;
constexpr uint32_t kSaveBuffers = 0x8280F1F8;  // [it] the replays' records (SaveBuffers).
constexpr uint32_t kFadeInPasses = 0x82001BE4;   // Read-only.
constexpr uint32_t kFadeOutPasses = 0x82001BE8;  // Read-only.

// The theater's data block (16 bytes).
struct TheaterData {
  u32_be movie_ready;
  u32_be dialog;       // The question asked: 0 to 3.
  u32_be start_replay;  // Leaving starts the replay (the race mode) rather than the title.
  u32_be interrupted;
};
GUEST_SIZE(TheaterData, 16);

enum TheaterState : uint32_t {
  kLoadMovie = 1,
  kStart = 4,
  kLeaving = 7,
  kWaiting = 9,
  kToRace = 11,
  kToTitle = 14,
};

constexpr uint32_t kLeaveMessage = 4;

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }
ScreenPages* Pages() { return At<ScreenPages>(Global(kTheaterPages)); }
TheaterData* Data() { return At<TheaterData>(Global(kTheaterData)); }

using game::ShowPage;

// ReplayTheater::Create
void CreateTheater(Guest& g, FrontEndScreen* machine) {
  constexpr uint32_t kMenuListBytes = 72;
  machine->movie_loaded = 0;
  Global(kTheaterPages) = AllocPages(g, sizeof(ScreenPages));
  ScreenPages* pages = Pages();
  pages->next = 0;
  pages->page = 0;
  pages->unknown_8 = 0;
  pages->unknown_24 = 0;
  pages->unknown_20 = kNoPage;
  pages->pending = kNoPage;
  Global(kTheaterList) = AllocPages(g, kMenuListBytes);
  if (MenuList* list = At<MenuList>(Global(kTheaterList)); list != nullptr) {
    list->enabled = 0;
    list->unknown_60 = 0;
  }
  Global(kTheaterData) = AllocPages(g, sizeof(TheaterData));
  Data()->movie_ready = 0;
  Data()->interrupted = 0;
  machine->machine.state = machine->open_at_start != 0 ? kLoadMovie : kWaiting;
}

// ReplayTheater::Destroy: the state the mode leaves by (the race to play the
// replay, else the title); the blocks freed.
void DestroyTheater(Guest& g, FrontEndScreen* machine) {
  machine->machine.state = Data()->start_replay != 0 ? kToRace : kToTitle;
  for (uint32_t global : {kTheaterPages, kTheaterList, kTheaterData}) {
    FreePages(g, Global(global));
  }
  for (uint32_t global : {kTheaterPages, kTheaterList, kTheaterData}) {
    Global(global) = 0;
  }
}

// ReplayTheater::WaitForMovie
void WaitForTheaterMovie(FrontEndScreen* machine) {
  if (machine->movie_loaded == 0 && MovieLoaded(kTheaterMovie)) {
    machine->movie_loaded = 1;
  }
  if (machine->movie_loaded != 0) {
    machine->machine.state = machine->open_at_start != 0 ? kWaiting : kStart;
  }
}

// ReplayTheater::Unload: the movie finished; deleted when the screen deletes
// its movie.
void UnloadTheater(Guest& g, FrontEndScreen* machine) {
  FinishMovie(g, FindMovie(kTheaterMovie));
  if (machine->deletes_movie != 0) {
    DeleteMovie(g, kTheaterMovie);
    machine->movie_loaded = 0;
  }
}

// ReplayTheater::Leave: the replay list freed, the movie finished and
// deleted, every screen told to leave.
void LeaveTheater(Guest& g, FrontEndScreen* machine, MessageDispatcher* dispatcher) {
  machine->machine.state = kLeaving;
  game::DestroySaveBuffers(g);  // ReplayList::Free
  FinishMovie(g, FindMovie(kTheaterMovie));
  DeleteMovie(g, kTheaterMovie);
  QueueMessage(dispatcher, kLeaveMessage);
}

// ReplayTheater::OnFailed (message 12): the question's failure shown: dialogs
// 0 and 1 to page 3, 2 to page 1, 3 back to the list; when interrupted,
// dialogs 1 to 3 closed.
void OnFailed() {
  const uint32_t dialog = Data()->dialog;
  if (Data()->interrupted == 0) {
    switch (dialog) {
      case 0:
      case 1:
        StartTransition(Pages(), 1, kNoPage, 3);
        break;
      case 2:
        StartTransition(Pages(), 5, kNoPage, 1);
        break;
      case 3:
        ShowPage(Pages(), 0);
        break;
    }
  } else if (dialog >= 1 && dialog <= 3) {
    StartTransition(Pages(), 5, kNoPage, kNoPage);
  }
}

// ReplayTheater::OnInterrupt (message 15): marked; the list page closed.
void OnInterrupt() {
  Data()->interrupted = 1;
  if (Pages()->page == 0) {
    StartTransition(Pages(), 5, kNoPage, kNoPage);
  }
}

// ReplayTheater::OnResume (message 16): the list page again.
void OnResume() {
  Data()->interrupted = 0;
  ShowPage(Pages(), 1);
}

MenuList* List() { return At<MenuList>(Global(kTheaterList)); }
SaveBuffers* Buffers() { return At<SaveBuffers>(Global(kSaveBuffers)); }
UiMovie* TheaterMovie() { return FindMovie(kTheaterMovie); }
int32_t Row() { return int32_t(uint32_t(List()->selection)); }
int32_t Top() { return int32_t(uint32_t(List()->unknown_4[0])); }

using game::FadesDone;

using game::SetPictureFrame;

// ReplayTheater::SetPrompts: the three button prompts of scene 2, each a
// pair of pictures; a pair with -1 hides its prompt.
void SetPrompts(int32_t a0, int32_t a1, int32_t b0, int32_t b1, int32_t c0, int32_t c1) {
  const int32_t firsts[3] = {a0, b0, c0};
  const int32_t seconds[3] = {a1, b1, c1};
  UiMovie* movie = TheaterMovie();
  for (int32_t i = 0; i < 3; i++) {
    const MovieGroup* prompt = reinterpret_cast<const MovieGroup*>(UiMovieFindNode(movie, 2, i));
    MovieNode* first = UiMovieFindNode(movie, 2, prompt->first_child);
    MovieNode* second = UiMovieFindNode(movie, 2, prompt->first_child + 1);
    if (firsts[i] != -1 && seconds[i] != -1) {
      first->visible = 1;
      second->visible = 1;
      SetPictureFrame(first, uint32_t(firsts[i]));
      SetPictureFrame(second, uint32_t(seconds[i]));
    } else {
      first->visible = 0;
      second->visible = 0;
    }
  }
}

// ReplayTheater::WaitPage: the prompts by the save screen's state (0 none,
// 1 the first two).
void WaitPage() {
  const uint32_t state = At<SaveScreenData>(Global(kSaveScreenData))->unknown_56;
  if (state == 0) {
    SetPrompts(-1, -1, -1, -1, -1, -1);
  } else if (state == 1) {
    SetPrompts(0, 0, -1, -1, -1, -1);
  }
}

// ReplayTheater::StartPage: no prompts; the movie set up, no replay to start.
void StartPage() {
  SetPrompts(-1, -1, -1, -1, -1, -1);
  Data()->movie_ready = 1;
  Data()->start_replay = 0;
}

// ReplayTheater::Start: the replays listed, the start page set up, the
// open step to page 1.
void StartTheater(Guest& g) {
  game::SaveBuffersCreate(g);  // ReplayList::Load
  StartPage();
  StartTransition(Pages(), 0, kNoPage, 1);
}

// The list's rows: scene 3's node 2, its rows children 5 to 13.
constexpr int32_t kListScene = 3;
constexpr int32_t kRows = 9;
constexpr uint32_t kFirstRowChild = 5;
constexpr uint32_t kNumberString = 472;
MovieGroup* RowsGroup(UiMovie* movie) {
  return reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, kListScene, 2));
}
// UiMovie::SetNodeText (sub_8211C9B0) with the replay's number.
void SetRowNumber(Guest& g, UiMovie* movie, MovieNode* row, int32_t number) {
  UiMovieSetNodeText(g, movie, row, kNumberString, uint64_t(uint32_t(number)));
}

// ReplayTheater::ShowListPage: the nine rows' texts cleared, the shown
// replays' numbers set; the arrows by where the list stands.
void ShowListPage(Guest& g) {
  SaveBuffers* buffers = Buffers();
  const uint32_t records = buffers->records;
  UiMovie* movie = TheaterMovie();
  const int32_t count = buffers->count;
  const int32_t top = Top();
  const int32_t shown = count < kRows ? count : kRows;
  MovieGroup* rows = RowsGroup(movie);
  for (uint32_t i = 0; i < uint32_t(kRows); i++) {
    UiMovieClearNodeText(g, movie, Child(rows, kFirstRowChild + i));
  }
  for (int32_t i = 0; i < shown; i++) {
    const ReplayRecord* record = guest::Element<ReplayRecord>(records, uint32_t(top + i));
    SetRowNumber(g, movie, Child(rows, kFirstRowChild + uint32_t(i)), record->number);
  }
  bool up = false;
  bool down = false;
  if (count > kRows) {
    up = top != 0;
    down = top != count - kRows;
  }
  UiMovieFindNode(movie, kListScene, 7)->visible = up ? 1 : 0;
  UiMovieFindNode(movie, kListScene, 8)->visible = down ? 1 : 0;
}

// ReplayTheater::ShowRecord: a replay's date, mode, time (at most
// 59:59.999), car, kind and number; none (or number 0) clears them.
void ShowRecord(Guest& g, uint32_t address) {
  constexpr uint32_t kDateString = 531;
  constexpr uint32_t kModeString = 474;
  constexpr uint32_t kTimeString = 529;
  constexpr CarText kCarTexts[3] = {CarText::kMaker, CarText::kClass, CarText::kName};
  constexpr uint32_t kUnlockTitleString = 4651;
  constexpr uint32_t kKind2String = 478;
  constexpr uint32_t kMaxTime = 0x003BEFE7;  // 59:59.999
  constexpr uint32_t kMinutes = 0x7FFF0000;
  constexpr uint32_t kKindStrings[8] = {396, 397, 398, 399, 402, 403, 405, 404};
  guest::StackFrame frame(g.ctx, 192);
  UiMovie* movie = TheaterMovie();
  const ReplayRecord* record = At<ReplayRecord>(address);
  if (address == 0 || record->number == 0) {
    for (uint32_t child : {9u, 10u, 13u, 19u, 20u, 21u}) {
      UiMovieClearText(g, movie, kListScene, child);
    }
    SetPictureFrame(UiMovieFindNode(movie, kListScene, 17), 0);
    UiMovieClearText(g, movie, kListScene, 12u);
    return;
  }
  uint32_t time = record->time;
  if ((time & kMinutes) > (59u << 16)) {
    time = (time & 0x80000000u) | kMaxTime;
  }
  // The minute goes on the stack, the date's fifth argument.
  *At<u32_be>(frame.Local(84)) = uint32_t(record->minute);
  UiMovieSetText(g, movie, kListScene, 9, kDateString, uint64_t(uint32_t(record->year)),
         uint64_t(uint32_t(record->month)), uint64_t(uint32_t(record->day)),
         uint64_t(uint32_t(record->hour)));  // SetText
  UiMovieSetText(g, movie, kListScene, 10, kModeString + uint32_t(record->mode));
  UiMovieSetText(g, movie, kListScene, 13, kTimeString, uint64_t((time >> 16) & 0x7FFF),
         uint64_t((time >> 10) & 0x3F), uint64_t(time & 0x3FF));
  for (uint32_t i = 0; i < 3; i++) {
    UiMovieSetText(g, movie, kListScene, 19 + i,
           CarString(kCarTexts[i], int32_t(uint32_t(At<ReplayRecord>(address)->unknown_24))));
  }
  const uint32_t mode = record->mode;
  if (mode < 4) {
    uint32_t kind_string;
    if (mode == 0) {
      SetPictureFrame(UiMovieFindNode(movie, kListScene, 17), 0);
      kind_string = kUnlockTitleString + uint32_t(record->unknown_32);
    } else if (mode == 2) {
      SetPictureFrame(UiMovieFindNode(movie, kListScene, 17), 0);
      kind_string = kKind2String;
    } else {
      // The table on the stack, read by the record's kind as the original does.
      for (uint32_t i = 0; i < 8; i++) {
        *guest::Element<u32_be>(frame.Local(112), i) = kKindStrings[i];
      }
      SetPictureFrame(UiMovieFindNode(movie, kListScene, 17), 1);
      kind_string = *guest::Element<u32_be>(frame.Local(112), uint32_t(record->unknown_32));
    }
    UiMovieSetText(g, movie, kListScene, 12, kind_string);
  }
  MovieNode* tens = UiMovieFindNode(movie, kListScene, 5);
  MovieNode* ones = UiMovieFindNode(movie, kListScene, 6);
  const int32_t number = record->number;
  SetPictureFrame(tens, uint32_t(number < 10 ? 0 : number / 10));
  SetPictureFrame(ones, uint32_t(int32_t(record->number) % 10));
}

// The list's rows are 40 apart.
float RowY(int32_t row) { return float(double(int32_t(uint32_t(row) * 40u))); }

// ReplayTheater::BuildList: the list made over the replays (nine shown at
// most), the cursor's bar placed, the page and record shown, the prompts.
void BuildList(Guest& g) {
  guest::StackFrame frame(g.ctx, 144);
  UiMovie* movie = TheaterMovie();
  SaveBuffers* buffers = Buffers();
  const int32_t count = buffers->count;
  const uint32_t records = buffers->records;
  // Down, up, left, right, accept and cancel.
  InitMenuList(g, List(), count, count < kRows ? count : kRows, 1u,
               {uint32_t(kMenuDown), uint32_t(kMenuUp), uint32_t(kMenuLeft), uint32_t(kMenuRight),
                uint32_t(kMenuAccept), uint32_t(kMenuCancel)});  // MenuList::Init
  const int32_t row = Row();
  MovieGroup* rows = RowsGroup(movie);
  g.ctx.fpscr.disableFlushMode();
  const float y = RowY(row);
  Child(rows, 0)->y = y;
  ShowListPage(g);
  ShowRecord(g, AddressOf(guest::Element<ReplayRecord>(records, uint32_t(row))));
  SetPrompts(0, 0, 1, 1, -1, -1);
}

// ---- The pages (Draw's table): r3 the mode

enum TheaterPage : int32_t { kListPage = 0, kAskListPage = 1, kAskLoadPage = 2, kLeavePage = 3, kWaitPage = 5 };
enum TheaterStep : int32_t {
  kIntro = 0,
  kFadeOut = 1,
  kFadeInList = 2,
  kShowCursor = 3,
  kMoveCursor = 4,
  kHideCursor = 5,
  kPickReplay = 6,
};
constexpr uint32_t kAskMessage = 9;
constexpr int32_t kQuestionPage = 5;

// ReplayTheater::ListPage: with the storage gone, the question; a move steps
// the cursor; accept picks the replay (the save screen's replay); back asks
// to leave.
void ListPage(Guest& g, MessageDispatcher* mode) {
  if (hooks::SaveGameDeviceState(g, 0u) == 1) {  // The player's storage check.
    HidePage(Pages());
    Data()->dialog = 2;
    QueueMessage(mode, kAskMessage);
  }
  game::MenuListUpdate(g, List());
  MenuList* list = List();
  if (list->unknown_24[0] != 0 || list->unknown_4[0] != list->unknown_4[1]) {
    StartTransition(Pages(), kMoveCursor, kNoPage, kListPage);
    PlayMenuSound(g, 4);
    return;
  }
  if (game::MenuListAccepted(g, List())) {
    At<SaveScreenData>(Global(kSaveScreenData))->replay = uint32_t(Top() + Row());
    StartTransition(Pages(), kPickReplay, kNoPage, kAskLoadPage);
    PlayMenuSound(g, 0);
  } else if (game::MenuListCancelled(g, List())) {
    ShowPage(Pages(), kQuestionPage);
    Data()->dialog = 3;
    QueueMessage(mode, kAskMessage);
    PlayMenuSound(g, 2);
  }
}

// ReplayTheater::AskList and AskLoad: the question (message 7 or 8).
void Ask(MessageDispatcher* mode, uint32_t message, uint32_t dialog) {
  QueueMessage(mode, message);
  ShowPage(Pages(), kQuestionPage);
  Data()->dialog = dialog;
}

// ReplayTheater::Draw (5, 1): the page's handler (page 4 none).
void DrawTheater(Guest& g, MessageDispatcher* mode) {
  switch (Pages()->page) {
    case kListPage:
      ListPage(g, mode);
      break;
    case kAskListPage:
      Ask(mode, 7, 0);
      break;
    case kAskLoadPage:
      Ask(mode, 8, 1);
      break;
    case kLeavePage:
      QueueMessage(mode, 6);
      break;
    case kWaitPage:
      WaitPage();
      break;
  }
}

// ---- The transitions (Update's table): r3 the started word, true once done

constexpr int32_t kCursorNamed = 5;

// Intro: the intro played; once it ends, the list's loops.
bool Intro(Guest& g, u32_be* started) {
  UiMovie* movie = TheaterMovie();
  if (*started == 0) {
    PlayNamed(g, movie, 52);
    *started = 1;
  }
  if (RunUiMovie(g, movie) == 0) {
    for (int32_t named : {49, 43, 0}) {
      PlayNamed(g, movie, named);
      LoopNamed(movie, named);
    }
  }
  return true;
}

// FadeOut: the loops finished, the fade out.
bool FadeOut(Guest& g, u32_be* started) {
  UiMovie* movie = TheaterMovie();
  if (*started == 0) {
    FinishNamed(g, movie, Row() + kCursorNamed);
    FinishNamed(g, movie, 49);
    FinishNamed(g, movie, 43);
    FinishNamed(g, movie, 0);
    ScreenFadesFadeOut(*At<i32_be>(kFadeOutPasses), 0, 0, 0, 0);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return FadesDone();
}

// FadeInList: the list's animation, the fade in.
bool FadeInList(Guest& g, u32_be* started) {
  UiMovie* movie = TheaterMovie();
  if (*started == 0) {
    PlayNamed(g, movie, 50);
    ScreenFadesFadeIn(*At<i32_be>(kFadeInPasses), 0, 0, 0, 0);
    *started = 1;
  }
  return RunUiMovie(g, movie) == 0;
}

// ShowCursor: the row's highlight looped.
bool ShowCursor(Guest& g, u32_be* started) {
  UiMovie* movie = TheaterMovie();
  if (*started == 0) {
    const int32_t named = Row() + kCursorNamed;
    PlayNamed(g, movie, named);
    LoopNamed(movie, named);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// HideCursor: the highlight finished, the list's out animation.
bool HideCursor(Guest& g, u32_be* started) {
  UiMovie* movie = TheaterMovie();
  if (*started == 0) {
    FinishNamed(g, movie, Row() + kCursorNamed);
    PlayNamed(g, movie, 51);
    *started = 1;
  }
  return RunUiMovie(g, movie) == 0;
}

// PickReplay: the highlight finished.
bool PickReplay(Guest& g, u32_be* started) {
  UiMovie* movie = TheaterMovie();
  if (*started == 0) {
    FinishNamed(g, movie, Row() + kCursorNamed);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// ReplayTheater::MoveCursor: the highlight moved, the record shown; the bar
// placed (a list that doesn't scroll) or the row coming in written and the
// scroll played; the page redrawn when the list moved.
bool MoveCursor(Guest& g, u32_be* started) {
  constexpr int32_t kScrollUp = 15;
  constexpr int32_t kScrollDown = 16;
  constexpr int32_t kPageDown = 28;
  constexpr int32_t kPageUp = 27;
  UiMovie* movie = TheaterMovie();
  if (*started == 0) {
    const int32_t row = Row();
    const int32_t previous = int32_t(uint32_t(List()->previous_selection));
    const int32_t top = Top();
    const int32_t moved = top - int32_t(uint32_t(List()->unknown_4[1]));
    const uint32_t fixed = List()->unknown_32;
    const uint32_t records = Buffers()->records;
    FinishNamed(g, movie, previous + kCursorNamed);
    PlayNamed(g, movie, row + kCursorNamed);
    LoopNamed(movie, row + kCursorNamed);
    ShowRecord(g, AddressOf(guest::Element<ReplayRecord>(records, uint32_t(top + row))));
    FinishNamed(g, movie, kScrollUp);
    FinishNamed(g, movie, kScrollDown);
    if (fixed != 0) {
      MovieGroup* rows = RowsGroup(movie);
      g.ctx.fpscr.disableFlushMode();
      const float y = RowY(row);
      Child(rows, 0)->y = y;
    } else {
      const int32_t scroll = int32_t(uint32_t(List()->unknown_24[0]));
      MovieGroup* rows = RowsGroup(movie);
      if (scroll < 0) {
        MovieNode* in = Child(rows, 15);
        SetRowNumber(g, movie, in, guest::Element<ReplayRecord>(records, uint32_t(top))->number);
        PlayNamed(g, movie, kScrollUp);
      } else if (scroll > 0) {
        MovieNode* in = Child(rows, 14);
        SetRowNumber(g, movie, in,
                     guest::Element<ReplayRecord>(records, uint32_t(top + kRows))->number);
        PlayNamed(g, movie, kScrollDown);
      }
    }
    if (moved != 0) {
      FinishNamed(g, movie, kPageDown);
      FinishNamed(g, movie, kPageUp);
      ShowListPage(g);
      PlayNamed(g, movie, moved > 0 ? kPageDown : kPageUp);
    }
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

constexpr TransitionStep kSteps[] = {Intro,      FadeOut,    FadeInList, ShowCursor,
                                     MoveCursor, HideCursor, PickReplay};

// ReplayTheater::Update (5, 0): the running step to its end, else the movie
// run (not on page 3).
void UpdateTheater(Guest& g) {
  UiMovie* movie = TheaterMovie();
  ScreenPages* pages = Pages();
  const int32_t step = pages->pending;
  if (step == kNoPage) {
    if (pages->page != kLeavePage) {
      RunUiMovie(g, movie);
    }
  } else if (step < 0) {
    FinishTransition(pages);
  } else if (size_t(step) < std::size(kSteps)) {
    if (kSteps[step](g, &pages->unknown_24)) {
      FinishTransition(Pages());
    }
  }
}

// ReplayTheater::OnDone (message 11): by the question: the list again (0);
// the replay started (1: the race set up from the save's replay); the load
// failed (2); leaving (3).
void OnDone(Guest& g) {
  constexpr uint32_t kReplaySave = 0x826B5830;
  constexpr uint32_t kReplayData = 0x826B580C;
  constexpr uint32_t kReplayCar = 0x826B582C;
  switch (Data()->dialog) {
    case 0:
      BuildList(g);
      StartTransition(Pages(), kFadeInList, kShowCursor, kListPage);
      break;
    case 1:
      Data()->start_replay = 1;
      StartTransition(Pages(), kFadeOut, kNoPage, 3);
      ReplaySetUpRace(g, At<Replay>(Global(kReplaySave)), At<RaceData>(Global(kReplayData)),
                      At<InputRecordings>(Global(kReplayCar)));
      break;
    case 2:
      StartTransition(Pages(), 5, kNoPage, 1);
      break;
    case 3:
      StartTransition(Pages(), kFadeOut, kNoPage, 3);
      break;
  }
}

constexpr Transition kTheaterTransitions[] = {
    {0, 1, 0x82286810, 0},                     // Create
    {1, 1, 0x82286600, 2},                     // OpenMovie
    {2, 1, 0x82286978, 0},                     // WaitForMovie
    {4, 1, 0x82287E40, 5},                     // Start
    {5, 1, 0x82287C50, 0},                     // Draw
    {5, 0, 0x82287CE0, 0},                     // Update
    {5, 11, 0x82287E98, 0},                    // OnDone
    {5, 12, 0x82286610, 0},                    // OnFailed
    {5, 13, 0x82287FC8, 0},                    // OnRetry
    {5, 14, 0x82286710, 0},                    // OnBack
    {5, 15, 0x82286760, 0},                    // OnInterrupt
    {5, 16, 0x822867B0, 0},                    // OnResume
    {5, 6, 0x822869E8, 8},                     // Unload
    {8, 3, 0x82286A50, 0},                     // Wait
    {9, 5, 0x821BA140, 0},                     // Open
    {5, 4, 0x82286AA8, 0},                     // Leave
    {9, 4, 0x82286AA8, 0},
    {7, 4, 0x822868F0, 6},                     // Destroy
};
constexpr FunctorSlots kTheaterSlots[] = {
    {644, 676}, {164, 740}, {420, 996}, {228, 804}, {548, 1124}, {292, 868},
    {484, 1060}, {356, 932}, {612, 1188}, {132, 708}, {196, 772}, {260, 836},
    {324, 900}, {388, 964}, {452, 1028}, {516, 1092}, {580, 1156}, {100, 1220}};

}  // namespace

// --- The replay's race (Stages::Add, Replay::SetUpRace) ---

namespace {

// Stages::Add (sub_820FFCB0): a copy of `stage` put at `index`, or (-1)
// appended.
void StagesAdd(Guest& g, Stages* stages, const Stage* stage, int32_t index) {
  const bool append = index == -1;
  const uint32_t at = append ? uint32_t(stages->unknown_800) : uint32_t(index);
  renderer::Memcpy(g, AddressOf(guest::Element<Stage>(AddressOf(stages->stages), at)), AddressOf(stage),
         uint32_t(sizeof(Stage)));  // memcpy
  if (append) {
    stages->unknown_800 = stages->unknown_800 + 1;
  }
}

}  // namespace

namespace game {

// Replay::SetUpRace (sub_82105398): unless it was made already (+215372), the
// race data built from the kept replay: reset, its head and tail words and
// racer counts, each of the 113 racer records' car rebuilt (Car::Refresh) from
// the replay's, the stage, one race entry; the replay's start snapshot and
// first player's inputs copied into the recordings; the play mode set to
// replay.
bool ReplaySetUpRace(Guest& g, Replay* replay, RaceData* race, InputRecordings* recordings) {
  if (replay->unknown_215372 != 0) {
    return false;
  }
  // The original's frame: the car rebuilt at +128 (each record takes 3,904
  // bytes from there: the car and the frame's next 8), the entry at +4032.
  guest::StackFrame frame(g.ctx, 8048);
  game::race_setup::ResetRaceData(g);  // RaceData::Reset
  race_setup::ClearStages(g, &race->stages);
  for (int i = 0; i < 3; i++) {
    race->unknown_827876[i] = replay->race_tail[i];
  }
  race->play_mode = replay->race_tail[3];
  race->race_mode = replay->race_tail[4];
  renderer::Memcpy(g, AddressOf(&race->course), AddressOf(replay->race_head),
                   uint32_t(sizeof(replay->race_head)));  // memcpy
  race->unknown_827864[2] = replay->unknown_215348;

  Car* car = At<Car>(frame.Local(128));
  for (int i = 0; i < Racers::kRecords; i++) {
    const ReplayRacer& kept = replay->racers[i];
    renderer::Memcpy(g, AddressOf(car), AddressOf(&kept.car), uint32_t(sizeof(kept.car)));  // memcpy
    car->unknown_3888 = kept.car_flags;
    car->unknown_3892 = kept.unknown_4;
    RefreshCar(g, *car);
    RacerRecord& record = race->racers.records[i];
    renderer::Memcpy(g, AddressOf(&record), AddressOf(car), uint32_t(offsetof(RacerRecord, start)));  // memcpy
    record.start = kept.start;
    record.start_speed = kept.start_speed;
    record.unknown_3912 = kept.unknown_1896;
    record.unknown_3920 = kept.unknown_1900;
  }
  for (int i = 0; i < 4; i++) {
    race->racers.unknown_444768[i] = replay->racers_counts[i];
  }
  StagesAdd(g, &race->stages, &replay->stage, -1);

  RaceEntry* entry = At<RaceEntry>(frame.Local(4032));
  for (RaceEntryPart& part : entry->parts) {
    part.unknown_792 = 0.0f;
    part.unknown_796 = 0;
  }
  race_setup::ResetEntry(g, entry);
  entry->wall_mode = int32_t(uint32_t(replay->entry_words[0]));
  entry->unknown_3920 = replay->entry_words[1];
  entry->unknown_3924 = replay->entry_words[2];
  *At<guest::u32_be>(AddressOf(entry->unknown_3928)) = replay->entry_words[3];
  RaceEntriesAdd(g, &race->entries, AddressOf(entry));

  game::RaceSnapshotCopy(g, &recordings->start, &replay->snapshot);  // Replay::CopySnapshot
  renderer::Memcpy(g, AddressOf(&recordings->players[0]), AddressOf(&replay->inputs),
         uint32_t(sizeof(InputRecording)));  // memcpy
  At<RaceData>(*At<guest::u32_be>(kRaceDataPointer))->play_mode = RaceData::kPlayReplay;
  return true;
}

}  // namespace game

#define SBX_THEATER_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();           \
  Guest g(ctx, base);

// A machine's handler: r3 the machine, r4 the mode's dispatcher.
#define SBX_THEATER_HANDLER(name, body)                                                  \
  extern "C" GUEST_FUNC(name) {                                                          \
    SBX_THEATER_FALLBACK(name)                                                           \
    [[maybe_unused]] FrontEndScreen* machine = At<FrontEndScreen>(ctx.r3.u32);           \
    [[maybe_unused]] MessageDispatcher* dispatcher = At<MessageDispatcher>(ctx.r4.u32);  \
    body;                                                                                \
  }

// ReplayTheater::OpenMovie: UiMovies::Open's answer in r3.
extern "C" GUEST_FUNC(sub_82286600) {
  SBX_THEATER_FALLBACK(sub_82286600)
  ctx.r3.u64 = UiMoviesOpen(g, kTheaterMovie, kTheaterAsset);
}

SBX_THEATER_HANDLER(sub_82286610, OnFailed())
// ReplayTheater::OnBack (message 14): the first question's back to the list.
SBX_THEATER_HANDLER(sub_82286710, if (Data()->dialog == 1) {
  StartTransition(Pages(), 3, kNoPage, 0);
})
SBX_THEATER_HANDLER(sub_82286760, OnInterrupt())
SBX_THEATER_HANDLER(sub_822867B0, OnResume())

// ReplayTheater::OnList: 1 while the list page shows.
extern "C" GUEST_FUNC(sub_822867F0) {
  SBX_THEATER_FALLBACK(sub_822867F0)
  ctx.r3.u64 = Pages()->page == 0 ? 1 : 0;
}

SBX_THEATER_HANDLER(sub_82286810, CreateTheater(g, machine))
SBX_THEATER_HANDLER(sub_822868F0, DestroyTheater(g, machine))
SBX_THEATER_HANDLER(sub_82286978, WaitForTheaterMovie(machine))
SBX_THEATER_HANDLER(sub_822869E8, UnloadTheater(g, machine))
// ReplayTheater::Wait (8, 3): every screen told to leave; waiting.
SBX_THEATER_HANDLER(sub_82286A50, QueueMessage(dispatcher, kLeaveMessage);
                    machine->machine.state = kWaiting)
SBX_THEATER_HANDLER(sub_82286AA8, LeaveTheater(g, machine, dispatcher))
// ReplayTheater::LeavePage: r3 the dispatcher; the save screen opened (message 6).
SBX_THEATER_HANDLER(sub_82286E58, QueueMessage(At<MessageDispatcher>(ctx.r3.u32), 6))
SBX_THEATER_HANDLER(sub_82287898, WaitPage())
SBX_THEATER_HANDLER(sub_82287E40, StartTheater(g))
// The pages: r3 the mode.
SBX_THEATER_HANDLER(sub_82286B50, ListPage(g, At<MessageDispatcher>(ctx.r3.u32)))
SBX_THEATER_HANDLER(sub_82286D40, Ask(At<MessageDispatcher>(ctx.r3.u32), 7, 0))
SBX_THEATER_HANDLER(sub_82286DC8, Ask(At<MessageDispatcher>(ctx.r3.u32), 8, 1))
SBX_THEATER_HANDLER(sub_82287330, ShowListPage(g))
// ReplayTheater::ShowRecord: r3 the record (0 none).
SBX_THEATER_HANDLER(sub_822874C0, ShowRecord(g, ctx.r3.u32))
// ReplayTheater::SetPrompts: r3 to r8 the three pairs.
SBX_THEATER_HANDLER(sub_822877A0, SetPrompts(int32_t(ctx.r3.u32), int32_t(ctx.r4.u32),
                                             int32_t(ctx.r5.u32), int32_t(ctx.r6.u32),
                                             int32_t(ctx.r7.u32), int32_t(ctx.r8.u32)))
SBX_THEATER_HANDLER(sub_822878F0, StartPage())
SBX_THEATER_HANDLER(sub_82287948, BuildList(g))
// ReplayTheater::Draw: r4 the mode.
SBX_THEATER_HANDLER(sub_82287C50, DrawTheater(g, dispatcher))
SBX_THEATER_HANDLER(sub_82287CE0, UpdateTheater(g))
SBX_THEATER_HANDLER(sub_82287E98, OnDone(g))
// The steps: r3 the started word; answer done.
#define SBX_THEATER_STEP(name, function)                       \
  extern "C" GUEST_FUNC(name) {                                \
    SBX_THEATER_FALLBACK(name)                                 \
    ctx.r3.u64 = function(g, At<u32_be>(ctx.r3.u32)) ? 1 : 0;  \
  }
SBX_THEATER_STEP(sub_82286EA8, Intro)
SBX_THEATER_STEP(sub_82286FB8, FadeOut)
SBX_THEATER_STEP(sub_822870A8, FadeInList)
SBX_THEATER_STEP(sub_82287158, ShowCursor)
SBX_THEATER_STEP(sub_822871F0, HideCursor)
SBX_THEATER_STEP(sub_822872A0, PickReplay)
SBX_THEATER_STEP(sub_82287A40, MoveCursor)
// ReplayTheater::OnRetry (message 13): the first question's retry: the list
// built again and back to it.
SBX_THEATER_HANDLER(sub_82287FC8, if (Data()->dialog == 1) {
  BuildList(g);
  StartTransition(Pages(), 3, kNoPage, 0);
})
// ReplayTheater::InitStates
void game::InitReplayTheaterStates(Guest& g, FrontEndScreen* machine) {
  AddTransitionsOnFrame(g, machine, kTheaterTransitions, kTheaterSlots, 1296);
}

SBX_THEATER_HANDLER(sub_82288030, game::InitReplayTheaterStates(g, machine))

// Stages::Add: r3 the stages; the 80-byte stage by value, its first 56 bytes
// in r4 to r10, which the original stores to the caller's parameter area
// (+32) where the last 24 already are; the index the word after it (+116).
extern "C" GUEST_FUNC(sub_820FFCB0) {
  SBX_THEATER_FALLBACK(sub_820FFCB0)
  const uint32_t stage = ctx.r1.u32 + 32;
  const uint64_t words[7] = {ctx.r4.u64, ctx.r5.u64, ctx.r6.u64, ctx.r7.u64,
                             ctx.r8.u64, ctx.r9.u64, ctx.r10.u64};
  for (int i = 0; i < 7; i++) {
    GUEST_STORE_U64(stage + 8 * i, words[i]);
  }
  const int32_t index = *At<guest::i32_be>(ctx.r1.u32 + 116);
  StagesAdd(g, At<Stages>(ctx.r3.u32), At<Stage>(stage), index);
}

// Replay::SetUpRace: r3 the replay, r4 the race data, r5 the recordings; r3
// 1 when set up.
extern "C" GUEST_FUNC(sub_82105398) {
  SBX_THEATER_FALLBACK(sub_82105398)
  ctx.r3.u64 = ReplaySetUpRace(g, At<Replay>(ctx.r3.u32), At<RaceData>(ctx.r4.u32),
                               At<InputRecordings>(ctx.r5.u32))
                   ? 1
                   : 0;
}
