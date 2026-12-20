// The rankings' screen (NetRanking): the courses,
// the board's request and read, the rows' window and texts, the ghost's
// download and race; its machine, pages and transitions. UI movie 36.

#include "game/car_registry.h"
#include "game/online_mode.h"

#include "game/menu.h"
#include "game/mode_tick.h"
#include "game/race_states.h"
#include "game/replay_snapshots.h"
#include "game/type12_screens.h"
#include "game/type2_screens.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/save_screen.h"
#include "online/sessions.h"

namespace game {

using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::StackFrame;
using online_mode::Object;

namespace {

constexpr uint32_t kMovie = RankingWords::kMovie;
constexpr uint32_t kLoadedMovie = 33;  // The movie WaitForMovie waits for.
constexpr int32_t kRowsShown = 7;
constexpr uint32_t kSignedInOnline = 2;  // Xbox Live: eXUserSigninState_SignedInToLive
constexpr uint32_t kLiveStateRanking = 4109;

struct RankingMessage {
  static constexpr uint32_t kLeave = 4;
  static constexpr uint32_t kBackToModeSelect = 9;
  static constexpr uint32_t kOpenOtherDialog = 16;
  static constexpr uint32_t kRead = 24;  // The board's read.
  static constexpr uint32_t kClose = 37;
};

struct RankingPage {
  static constexpr int32_t kWaiting = 2;
  static constexpr int32_t kBoard = 5;
  static constexpr int32_t kRace = 13;
};

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }
ScreenPages* Pages() { return Object<ScreenPages>(RankingWords::kPages); }
MenuCursor* Cursor() { return Object<MenuCursor>(RankingWords::kCursor); }
RankingState* State() { return Object<RankingState>(RankingWords::kState); }
OnlineMatch* Match() { return Object<OnlineMatch>(OnlineModeWords::kMatch); }
UiMovie* Movie() { return online_mode::Movie(kMovie); }

// The board read ([0x826B65A0] + 4), nullptr before one.
LeaderboardResults* Board() {
  LeaderboardRead* read = At<LeaderboardRead>(Global(OnlineModeWords::kRankingBoard));
  return read != nullptr ? read->results.get() : nullptr;
}
LeaderboardRow* Row(LeaderboardResults* board, int32_t index) {
  return guest::Element<LeaderboardRow>(board->rows.address, uint32_t(index));
}
LeaderboardColumn* Column(LeaderboardRow* row, int column) { return &row->columns->column[column]; }

// Xbox Live: XUserGetSigninState (the game's wrapper) of the menu player.
uint32_t SigninState(Guest& g) { return sbx::online::UserSigninState(g, Global(kPlayerEntryIndex)); }

}  // namespace

// The board rows' window from the row with `rank`: seven rows, kept inside
// the board. True when the window was moved to fit.
bool RankingSetWindow(RankingState* state, int32_t rank) {
  LeaderboardResults* board = Board();
  const int32_t first_rank = board != nullptr ? int32_t(Row(board, 0)->rank) : -1;
  state->first = rank - first_rank + 1;
  state->end = state->first + kRowsShown;
  if (state->total <= kRowsShown) {
    state->end = state->total;
    state->first = 0;
    return true;
  }
  bool moved = false;
  if (state->end > state->count) {
    state->end = state->count;
    state->first = state->count - kRowsShown;
    moved = true;
  }
  if (state->first < 0) {
    state->end = kRowsShown;
    state->first = 0;
  }
  return moved;
}

// A row's time: minutes, seconds and milliseconds (59:59.999 at most).
void RankingRowTime(int32_t index, u32_be time[3]) {
  LeaderboardResults* board = Board();
  const uint64_t ms = board != nullptr ? uint64_t(Column(Row(board, index), RankingColumn::kTime)->value) : 0;
  const uint64_t seconds = ms / 1000;
  const uint32_t minutes = uint32_t(seconds / 60);
  time[0] = uint32_t(ms - seconds * 1000);
  time[2] = minutes;
  time[1] = uint32_t(seconds - uint64_t(minutes) * 60);
  if (int32_t(minutes) >= 60) {
    time[2] = 59;
    time[1] = 59;
    time[0] = 999;
  }
}

namespace {

// Messages from the board's request: 10 (none yet) or the board page's 6.
void OnRequestDialog() {
  RankingState* state = State();
  if (state->state == 0) {
    state->dialog_page = 10;
    State()->dialog_transition = kNoPage;
  } else if (Pages()->page == RankingPage::kBoard) {
    state->dialog_page = 0;
    State()->dialog_transition = 6;
  }
}
void OnRequestDialog2() {
  RankingState* state = State();
  if (state->state == 0) {
    state->dialog_page = 4;
    State()->dialog_transition = kNoPage;
  } else {
    state->dialog_page = kNoPage;
    State()->dialog_transition = kNoPage;
  }
}

// The board's counts and its first and last rows' ranks.
void ReadBoard(Guest& g) {
  StackFrame frame(g.ctx, 112);
  LeaderboardResults* board = Board();
  State()->total = board != nullptr ? int32_t(board->total) : -1;
  board = Board();
  State()->count = board != nullptr ? int32_t(board->count) : -1;
  State()->rank = LeaderboardRank();
  board = Board();
  State()->first_rank = board != nullptr ? int32_t(Row(board, 0)->rank) : -1;
  board = Board();
  State()->last_rank = board != nullptr ? int32_t(Row(board, board->count - 1)->rank) : -1;
}

// Create (state 0): the state, pages and the two cursors; open at once, or
// dormant.
void Create(Guest& g, FrontEndScreen* screen) {
  StackFrame frame(g.ctx, 128);
  screen->movie_loaded = 0;
  Global(RankingWords::kState) = AllocPages(g, sizeof(RankingState));
  RankingState* state = State();
  state->shown = 0;
  state->leaving = 0;
  state->variant = 0;
  state->rank = -1;
  state->count = 0;
  state->first_rank = 0;
  state->highlight_before = 0;
  state->highlight = 0;
  state->dialog_transition = kNoPage;
  state->dialog_page = kNoPage;
  state->request = 0;
  state->course_row_before = 0;
  state->course_row = 0;
  state->course_first = 0;
  state->board_move = 0;
  state->state = -1;
  state->wait_ticks = 0;
  state->closing = 0;
  state->signed_in = 1;
  state->own_row_set = 0;
  state->total = -1;
  Global(RankingWords::kPages) = AllocPages(g, sizeof(ScreenPages));
  ScreenPages* pages = Pages();
  pages->next = 0;
  pages->page = 0;
  pages->unknown_8 = 0;
  pages->unknown_20 = kNoPage;
  pages->pending = kNoPage;
  pages->unknown_24 = 0;
  Global(RankingWords::kCursor) = AllocPages(g, sizeof(MenuCursor));
  online_mode::ResetCursor(Cursor(), 7, 1);
  Global(RankingWords::kCursor2) = AllocPages(g, sizeof(MenuCursor));
  online_mode::ResetCursor(Object<MenuCursor>(RankingWords::kCursor2), 1, 0);
  screen->unknown_9624 = 0;
  screen->unknown_9628 = 0;
  screen->unknown_9632 = 0;
  screen->machine.state = screen->open_at_start != 0 ? 1 : 9;
}

// Destroy (state 7): to the title (14) when asked, else by the interrupt's
// leave requests (14, 15); the blocks freed.
void Destroy(Guest& g, FrontEndScreen* screen) {
  StackFrame frame(g.ctx, 128);
  if (State()->leaving != 0) {
    screen->machine.state = 14;
  }
  if (screen->unknown_9624 == 1) {
    screen->machine.state = 14;
  } else if (screen->unknown_9632 == 1) {
    screen->machine.state = 15;
  }
  FreePages(g, Global(RankingWords::kCursor2));
  FreePages(g, Global(RankingWords::kPages));
  FreePages(g, Global(RankingWords::kCursor));
  FreePages(g, Global(RankingWords::kState));
  Global(RankingWords::kCursor2) = 0;
  Global(RankingWords::kPages) = 0;
  Global(RankingWords::kCursor) = 0;
  Global(RankingWords::kState) = 0;
}

void WaitForMovie(FrontEndScreen* screen) {
  if (screen->movie_loaded == 0 && UiMoviesIsLoaded(kLoadedMovie)) {
    screen->movie_loaded = 1;
  }
  if (screen->movie_loaded != 0) {
    screen->machine.state = screen->open_at_start != 0 ? 9 : 4;
  }
}

// Open: the match's player reset (OnlineMatchReset), then the intro, or once shown
// the fade in.
void Open(Guest& g, FrontEndScreen* screen) {
  StackFrame frame(g.ctx, 96);
  OnlineMatchReset(g);
  if (screen->movie_loaded == 0) {
    screen->machine.state = 1;
    return;
  }
  StartTransition(Pages(), State()->shown != 0 ? 4 : 0, 1, 0);
  screen->machine.state = 4;
}

// Leaving from the board: the waiting page and message 37.
void StartClosing(MessageDispatcher* dispatcher) {
  State()->closing = 1;
  online_mode::ShowPage(Pages(), RankingPage::kWaiting);
  QueueMessage(dispatcher, RankingMessage::kClose);
}

void Close(Guest& g, FrontEndScreen* screen) {
  online_mode::CloseScreen(g, screen, kMovie);
}

// Back to the mode select (message 9), dormant.
void BackToModeSelect(FrontEndScreen* screen, MessageDispatcher* dispatcher) {
  QueueMessage(dispatcher, RankingMessage::kBackToModeSelect);
  screen->machine.state = 9;
}

void Leave(Guest& g, FrontEndScreen* screen, MessageDispatcher* dispatcher) {
  online_mode::LeaveScreen(g, screen, kMovie, dispatcher, RankingMessage::kLeave);
}

// The board's read asked for (message 24).
void AskRead(MessageDispatcher* dispatcher) { QueueMessage(dispatcher, RankingMessage::kRead); }

// The online layer's request answered: signed out, the waiting page; else by
// the request: 1 nothing, 2 the board's page 4 after the close, 3 the race
// page when a board is picked (else page 4), others page 5; each but 1 and 3's
// race closes with message 37.
void AnswerRequest(Guest& g, MessageDispatcher* dispatcher) {
  StackFrame frame(g.ctx, 112);
  State()->request = uint32_t(Match()->status);
  if (SigninState(g) != kSignedInOnline) {
    online_mode::ShowPage(Pages(), RankingPage::kWaiting);
    State()->signed_in = 0;
    State()->wait_ticks = 0;
    Match()->status = 0;
    return;
  }
  int32_t page;
  switch (State()->request) {
    case 1:
      return;
    case 2:
      QueueMessage(dispatcher, RankingMessage::kClose);
      online_mode::ShowPage(Pages(), RankingPage::kWaiting);
      State()->dialog_page = 4;
      State()->dialog_transition = kNoPage;
      return;
    case 3:
      if (Match()->read_by_user != 0) {
        Match()->next_request = 0;
        online_mode::ShowPage(Pages(), RankingPage::kRace);
        return;
      }
      page = 4;
      break;
    default:
      page = 5;
      break;
  }
  State()->dialog_page = page;
  State()->dialog_transition = kNoPage;
  online_mode::ShowPage(Pages(), RankingPage::kWaiting);
  QueueMessage(dispatcher, RankingMessage::kClose);
}

// The board's read finished (its request no longer pending): read (2) or
// failed (3), and the waiting page.
void ReadDone(Guest& g, MessageDispatcher* dispatcher) {
  StackFrame frame(g.ctx, 96);
  if (Global(OnlineModeWords::kRankingRequest) == 997) {
    return;
  }
  QueueMessage(dispatcher, RankingMessage::kClose);
  const bool read = LeaderboardGhostDownloaded(g, Match());
  State()->state = read ? 2 : 3;
  online_mode::ShowPage(Pages(), RankingPage::kWaiting);
}

// The header's tabs: both shown with their pictures, the last two hidden.
void ShowHeader(Guest& g) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = Movie();
  MovieNode* node = UiMovieFindNode(movie, 1, 0);
  if (node == nullptr) {
    return;
  }
  node->visible = 1;
  MoviePicture* left = reinterpret_cast<MoviePicture*>(UiMovieFindNode(movie, 1, 4));
  MoviePicture* right = reinterpret_cast<MoviePicture*>(UiMovieFindNode(movie, 1, 5));
  if (left == nullptr || right == nullptr) {
    return;
  }
  left->texture_entry = 0;
  right->texture_entry = 0;
  node = UiMovieFindNode(movie, 1, 1);
  if (node == nullptr) {
    return;
  }
  node->visible = 1;
  left = reinterpret_cast<MoviePicture*>(UiMovieFindNode(movie, 1, 6));
  right = reinterpret_cast<MoviePicture*>(UiMovieFindNode(movie, 1, 7));
  if (left == nullptr || right == nullptr) {
    return;
  }
  left->texture_entry = 1;
  right->texture_entry = 1;
  node = UiMovieFindNode(movie, 1, 2);
  if (node == nullptr) {
    return;
  }
  node->visible = 0;
  node = UiMovieFindNode(movie, 1, 10);
  if (node != nullptr) {
    node->visible = 0;
  }
}

// The header's tabs hidden (up to the first missing).
void HideTabs(Guest& g) {
  StackFrame frame(g.ctx, 160);
  UiMovie* movie = Movie();
  for (int32_t id : {0, 1, 2, 10}) {
    MovieNode* node = UiMovieFindNode(movie, 1, id);
    if (node == nullptr) {
      return;
    }
    node->visible = 0;
  }
}

// One tab shown, its pictures' entry `entry`.
void ShowTab(Guest& g, uint32_t entry, uint32_t frame_bytes) {
  StackFrame frame(g.ctx, frame_bytes);
  UiMovie* movie = Movie();
  HideTabs(g);
  MovieNode* node = UiMovieFindNode(movie, 1, 0);
  if (node == nullptr) {
    return;
  }
  node->visible = 1;
  MoviePicture* left = reinterpret_cast<MoviePicture*>(UiMovieFindNode(movie, 1, 4));
  MoviePicture* right = reinterpret_cast<MoviePicture*>(UiMovieFindNode(movie, 1, 5));
  if (left == nullptr || right == nullptr) {
    return;
  }
  left->texture_entry = entry;
  right->texture_entry = entry;
}

// SetUp: the state reset, the cursors, the texts, the rows hidden, the
// header and the toggle's highlight.
void SetUp(Guest& g) {
  StackFrame frame(g.ctx, 176);
  UiMovie* movie = Movie();
  ResetPose(g, movie);
  FinishMovie(g, movie);
  RankingState* state = State();
  state->count = 0;
  state->rank = -1;
  state->course_row = 0;
  state->course_first = 0;
  state->board_move = 0;
  state->first_rank = 0;
  state->state = -1;
  state->wait_ticks = 0;
  state->closing = 0;
  state->signed_in = 1;
  state->own_row_set = 0;
  state->total = -1;
  state->highlight_before = 0;
  state->highlight = 0;
  state->dialog_transition = kNoPage;
  state->dialog_page = kNoPage;
  state->request = 0;
  state->course_row_before = 0;
  online_mode::ResetCursor(Object<MenuCursor>(RankingWords::kCursor2), 1, 0);
  online_mode::ResetCursor(Cursor(), 7, 1);
  for (uint32_t i = 0; i < 6; i++) {
    online_mode::SetText(g, movie, 13, int32_t(5 + i), online_mode::StringOf(RankingWords::kRowStrings, i));
  }
  online_mode::HideRows(g, movie, 6, 7, false);
  online_mode::SetText(g, movie, 7, 55, 403);
  online_mode::SetText(g, movie, 7, 56, 402);
  online_mode::SetText(g, movie, 7, 57, 408);
  online_mode::SetText(g, movie, 7, 58, 409);
  ShowHeader(g);
  MovieNode* title = UiMovieFindNode(movie, 14, 0);
  MovieNode* left = UiMovieFindNode(movie, 14, 10);
  MovieNode* right = UiMovieFindNode(movie, 14, 11);
  online_mode::SetNodeText(g, movie, left, 0);
  online_mode::SetNodeText(g, movie, right, 1);
  online_mode::SetNodeText(g, movie, title, 322);
  UiMovieFinishNamed(g, movie, 97);
  UiMovieFinishNamed(g, movie, 98);
  online_mode::PlayLooping(g, movie, State()->variant != 0 ? 97 : 98);
  online_mode::SetText(g, movie, 2, 0, 966);
  online_mode::ScrollText(g, movie, 2, 0);
  State()->shown = 1;
  State()->leaving = 0;
}

// A row's texts cleared to the board's blanks and its flag reset.
void ClearRow(Guest& g, UiMovie* movie, MovieGroup* row) {
  online_mode::SetNodeText(g, movie, Child(row, 6), 532);
  online_mode::SetNodeText(g, movie, Child(row, 7), 535);
  online_mode::SetNodeText(g, movie, Child(row, 8), 535);
  online_mode::SetNodeText(g, movie, Child(row, 1), 535);
  online_mode::SetNodeText(g, movie, Child(row, 0), 534);
  MovieGroup* flag = reinterpret_cast<MovieGroup*>(Child(row, 2));
  reinterpret_cast<MoviePicture*>(Child(flag, 0))->texture_entry = 0;
}

// The seven rows (and while own_row_set is clear, the player's own, 31)
// cleared.
void ClearRows(Guest& g) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = Movie();
  for (int32_t i = 0; i < 8; i++) {
    ClearRow(g, movie, reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, 17, i + 1)));
  }
  if (State()->own_row_set == 0) {
    ClearRow(g, movie, reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, -1, 31)));
  }
}

// The window's rows filled from the board: the time, the car's maker and
// name, the profile name, the rank and the region's flag; the arrows by
// whether rows lie above and below.
void ShowRows(Guest& g) {
  constexpr uint32_t kTimeString = 529;
  constexpr uint32_t kRankString = 8;
  StackFrame frame(g.ctx, 208);
  UiMovie* movie = Movie();
  LeaderboardResults* board = Board();
  const int32_t before_first = (board != nullptr ? int32_t(Row(board, 0)->rank) : -1) - 1;
  RankingState* state = State();
  const int32_t first = state->first;
  const uint32_t rows = uint32_t(state->end - first);
  if (state->count < kRowsShown) {
    online_mode::HideNode(g, movie, -1, 33);
    online_mode::HideNode(g, movie, -1, 34);
  } else if (first + before_first == 0) {
    online_mode::HideNode(g, movie, -1, 33);
  } else if (uint32_t(state->end + before_first) == uint32_t(state->total)) {
    online_mode::HideNode(g, movie, -1, 34);
  } else {
    online_mode::ShowNode(g, movie, -1, 33);
    online_mode::ShowNode(g, movie, -1, 34);
  }
  u32_be* time = At<u32_be>(frame.Local(88));
  for (uint32_t i = 0; i < rows; i++) {
    const int32_t index = first + int32_t(i);
    MovieGroup* row = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, 17, int32_t(i + 1)));
    row->node.visible = 1;
    MovieNode* time_text = Child(row, 6);
    board = Board();
    const uint32_t region = board != nullptr ? Column(Row(board, index), RankingColumn::kRegion)->Word() : 0xFFFFFFFF;
    const uint32_t flag = game::LeaderboardCarLogo(region);  // Leaderboard::FlagTexture
    board = Board();
    const int32_t car = board != nullptr ? int32_t(Column(Row(board, index), RankingColumn::kCar)->Word()) : -1;
    time[2] = 0;
    time[1] = 0;
    time[0] = 0;
    RankingRowTime(index, time);
    online_mode::SetNodeText(g, movie, time_text, kTimeString, time[2], time[1], time[0]);
    online_mode::SetNodeText(g, movie, Child(row, 7), CarString(CarText::kMaker, int32_t(uint32_t(car))));
    online_mode::SetNodeText(g, movie, Child(row, 8), CarString(CarText::kName, int32_t(uint32_t(car))));
    board = Board();
    UiMovieSetNodeCharText(g, movie, Child(row, 1),
           board != nullptr ? AddressOf(Row(board, index)->name) : 0u);  // UiMovie::SetNodeCharText
    board = Board();
    online_mode::SetNodeText(g, movie, Child(row, 0), kRankString,
                             board != nullptr ? uint32_t(Row(board, index)->rank) : 0xFFFFFFFF);
    MovieGroup* flag_group = reinterpret_cast<MovieGroup*>(Child(row, 2));
    reinterpret_cast<MoviePicture*>(Child(flag_group, 0))->texture_entry = flag;
  }
}

// RequestBoard: signed in, the board's rows around the player (when
// `around_player`), else from `first_rank`, asked of the online layer, with
// the other dialog's kind 7 opened first when asked.
void RequestBoard(Guest& g, int32_t first_rank, uint32_t around_player, uint32_t ask,
                  MessageDispatcher* dispatcher) {
  StackFrame frame(g.ctx, 128);
  if (SigninState(g) != kSignedInOnline) {
    online_mode::ShowPage(Pages(), RankingPage::kWaiting);
    return;
  }
  if (ask != 0) {
    Global(OnlineModeWords::kOtherDialogKind) = 7;
    QueueMessage(dispatcher, RankingMessage::kOpenOtherDialog);
  }
  OnlineSetState(g, kLiveStateRanking);
  Match()->status = 0;
  TimeAttackSetCourse(uint32_t(Cursor()->row), State()->variant);
  Match()->next_request = 2;
  if (around_player != 0) {
    Match()->read_by_user = around_player;
  } else {
    Match()->read_by_user = 0;
    Match()->first_rank = first_rank;
  }
}


// ---- The rankings' pages, transitions and the machine (UI movie 36)

constexpr uint32_t kRankingMovie = RankingWords::kMovie;
MenuCursor* BoardCursor() { return Object<MenuCursor>(RankingWords::kCursor2); }

// .rdata: the fades' passes.
constexpr int32_t kFadeInPasses = 5;    // 0x82001BE4
constexpr int32_t kFadeOutPasses = 15;  // 0x82001BE8

// The dialogs' kinds (online_mode.h) and their messages.
constexpr uint32_t kMessageWaitNotice = 16;  // Type12Dialog10
constexpr uint32_t kMessageNotice = 18;      // Type12Dialog12
constexpr uint32_t kMessageQuestion = 19;    // Type12Dialog13

// The time attack's board kept for the race (its toggle and course row): the
// rankings reopen on it after the race.
constexpr uint32_t kRaceBoardVariant = 0x8280FE40;
constexpr uint32_t kRaceBoardRow = 0x8280FE44;
// The replay the ghost is read into, its recordings, and the race data.
constexpr uint32_t kGhostReplay = 0x826B5830;
constexpr uint32_t kGhostRecordings = 0x826B582C;

// The board's buttons: X asks the player's own rows again, Y shows a row's
// profile card, the shoulders and triggers move by 100 or to the ends.
constexpr uint32_t kOwnRows = 157;
constexpr uint32_t kProfileCard = 160;
constexpr uint32_t kBack100 = kMenuLeftShoulder;
constexpr uint32_t kAhead100 = kMenuRightShoulder;
constexpr uint32_t kToTop = 163;
constexpr uint32_t kToEnd = 164;
constexpr int32_t kRowsWithGhost = 20;  // Only the first 20 rows have ghosts.

// The board read's windows (RankingState::board_move).
struct BoardMove {
  static constexpr uint32_t kPlayer = 0;
  static constexpr uint32_t kRow = 1;
  static constexpr uint32_t kPageUp = 2;
  static constexpr uint32_t kPageDown = 3;
  static constexpr uint32_t kTop = 4;
  static constexpr uint32_t kEnd = 5;
  static constexpr uint32_t kBack100 = 6;
  static constexpr uint32_t kAhead100 = 7;
};

UiMovie* RankingMovie() { return online_mode::Movie(kRankingMovie); }
void PlayAndLoopLast(Guest& g, UiMovie* movie, int32_t named) { online_mode::PlayLooping(g, movie, named); }
int32_t Clamp6(int32_t value) { return value < 0 ? 0 : (value > 6 ? 6 : value); }

// The board cursor (a window on the board's rows, `row` the rank index).
void SetBoardCursor(MenuCursor* cursor, int32_t last_row, int32_t row) {
  cursor->first_row = 0;
  cursor->last_row = last_row;
  cursor->wraps = 0;
  cursor->row = row;
  cursor->previous_row = row;
  cursor->moved = 0;
  cursor->unknown_44 = 0;
  cursor->unknown_56 = 0;
  cursor->unknown_60 = 8;
  cursor->side = 0;
  cursor->player = 0;
  cursor->up_down_locked = 0;
  cursor->left_right_step_rows = 0;
}

void ShowNode(Guest& g, UiMovie* movie, int32_t node) { online_mode::ShowNode(g, movie, -1, node); }
void HideNode(Guest& g, UiMovie* movie, int32_t node) { online_mode::HideNode(g, movie, -1, node); }

// The highlight's animations (119 + the row) stopped, the highlighted one
// played and looped.
void ShowHighlight(Guest& g, UiMovie* movie) {
  for (int32_t i = 0; i < 7; i++) {
    FinishNamed(g, movie, 119 + i);
  }
  PlayAndLoopLast(g, movie, State()->highlight + 119);
}

// Ranking::SetCourseY (sub_822827B8): the course cursor's y.
void SetCourseY(uint32_t y) {
  const float value = float(y);
  UiMovieFindNode(RankingMovie(), 13, 0)->y = value;
}

// Ranking::ShowCourseArrows (sub_82282828): by the course list's first row
// shown (0 no up arrow, 2 no down arrow).
void ShowCourseArrows(Guest& g, int32_t first) {
  UiMovie* movie = RankingMovie();
  if (first == 0) {
    HideNode(g, movie, 25);
    ShowNode(g, movie, 26);
  } else if (first == 2) {
    ShowNode(g, movie, 25);
    HideNode(g, movie, 26);
  } else {
    ShowNode(g, movie, 25);
    ShowNode(g, movie, 26);
  }
}

// Ranking::ShowBoardFrame (sub_822828C8): the board's frame and arrows.
void ShowBoardFrame(Guest& g, bool shown) {
  UiMovie* movie = RankingMovie();
  for (int32_t node : {17, 33, 34}) {
    if (shown) {
      ShowNode(g, movie, node);
    } else {
      HideNode(g, movie, node);
    }
  }
}

// Ranking::ShowVariant (sub_82281B48): the toggle's animation (97 set, 98 not).
void ShowVariant(Guest& g) {
  UiMovie* movie = RankingMovie();
  UiMovieFinishNamed(g, movie, 97);
  UiMovieFinishNamed(g, movie, 98);
  PlayAndLoopLast(g, movie, State()->variant != 0 ? 97 : 98);
}

// Ranking::ShowCourseRows (sub_82281898): the course list's rows hidden, the
// cursor's course shown (its group, its part and label) by the row's
// tables; the cursor's row animation (36 + the row).
void ShowCourseRows(Guest& g) {
  // By the course row (0 to 7): the group shown, a second one (-1 none), the
  // part of the group shown (6 to 9).
  static constexpr int32_t kGroup[8] = {0, 0, 2, 2, 5, 6, 3, 4};
  static constexpr int32_t kSecond[8] = {-1, -1, -1, -1, 25, 26, -1, -1};
  static constexpr uint32_t kPart[8] = {8, 9, 8, 9, 8, 6, 9, 8};
  UiMovie* movie = RankingMovie();
  FinishNamed(g, movie, Cursor()->previous_row + 36);
  PlayAndLoopLast(g, movie, Cursor()->row + 36);
  online_mode::HideRows(g, movie, 6, 7, false);
  const uint32_t row = uint32_t(int32_t(Cursor()->row));
  MovieGroup* group = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, 6, kGroup[row] + 1));
  Child(group, kPart[row])->visible = 1;
  online_mode::ShowNode(g, movie, 6, kGroup[row] + 1);
  online_mode::ShowNode(g, movie, 6, kSecond[row] + 1);
  UiMovieFindNode(movie, 7, kGroup[row] + 6)->visible = 1;
  if (kSecond[row] != -1) {
    UiMovieFindNode(movie, 7, kSecond[row] + 6)->visible = 1;
  }
}

// Ranking::ShowOwnRow (sub_82280D98): the player's own row (31): from the
// board when the player is on it (its time, rank, region and car), else
// blank with the profile's region and the time attack's car; filled once.
void ShowOwnRow(Guest& g) {
  constexpr uint32_t kTimeString = 529;
  constexpr uint32_t kRankString = 8;
  StackFrame frame(g.ctx, 192);
  UiMovie* movie = RankingMovie();
  const int32_t index = State()->rank - State()->first_rank + 1;
  MovieGroup* row = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, -1, 31));
  row->node.visible = 1;
  if (State()->own_row_set != 0) {
    return;
  }
  uint32_t flag;
  int32_t car;
  if (State()->rank != -1) {
    LeaderboardResults* board = Board();
    flag = LeaderboardCarLogo(board != nullptr ? int32_t(Column(Row(board, index), RankingColumn::kRegion)->Word()) : -1);
    board = Board();
    car = board != nullptr ? int32_t(Column(Row(board, index), RankingColumn::kCar)->Word()) : -1;
    u32_be* time = At<u32_be>(frame.Local(88));
    time[0] = 0;
    time[1] = 0;
    time[2] = 0;
    RankingRowTime(index, time);
    online_mode::SetNodeText(g, movie, Child(row, 6), kTimeString, time[2], time[1], time[0]);
    board = Board();
    online_mode::SetNodeText(g, movie, Child(row, 0), kRankString,
                             board != nullptr ? uint32_t(Row(board, index)->rank) : 0xFFFFFFFF);
    State()->own_row_set = 1;
  } else {
    flag = LeaderboardCarLogo(OnlineMatchRegion());
    car = int32_t(Match()->car_id);
    online_mode::SetNodeText(g, movie, Child(row, 6), 532);
    online_mode::SetNodeText(g, movie, Child(row, 0), 534);
  }
  online_mode::SetNodeText(g, movie, Child(row, 7), CarString(CarText::kMaker, int32_t(uint32_t(car))));
  online_mode::SetNodeText(g, movie, Child(row, 8), CarString(CarText::kName, int32_t(uint32_t(car))));
  UiMovieSetNodeCharText(g, movie, Child(row, 1), AddressOf(Match()->profile_name));
  MovieGroup* flag_group = reinterpret_cast<MovieGroup*>(Child(row, 2));
  reinterpret_cast<MoviePicture*>(Child(flag_group, 0))->texture_entry = flag;
}

// Ranking::SetUpBoard (sub_82280FE8): after a board read, the window, the
// highlight and the board cursor for the move it was for (board_move), the
// highlight's animation, the course's and toggle's texts and the help.
void SetUpBoard(Guest& g) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RankingMovie();
  RankingState* state = State();
  if (state->rank != -1) {
    state->own_row_set = 0;
    state = State();
  }
  const bool full = state->count >= 7;
  state->rows_shown = full ? 7 : int32_t(state->count);
  state = State();
  const int32_t last = state->total - 1;
  MenuCursor* cursor = BoardCursor();
  // The cursor's row (and its last row and the rest) set.
  auto set_cursor = [&](int32_t row) { SetBoardCursor(BoardCursor(), last, row); };
  switch (uint32_t(state->board_move)) {
    case BoardMove::kPlayer: {
      const int32_t rank = state->rank;
      if (rank == -1) {
        state->highlight = 0;
        state->highlight_before = 0;
        RankingSetWindow(State(), 0);
        cursor->row = 0;
        cursor->previous_row = 0;
        set_cursor(0);
        break;
      }
      if (full) {
        const int32_t from = rank - 4 < 0 ? 0 : rank - 4;
        RankingSetWindow(state, from);
        state = State();
        if (from != 0 && state->first != 0) {
          if (uint32_t(last - state->rank) >= 4) {
            state->highlight = 4;
            state->highlight_before = 4;
          } else {
            const int32_t at = state->rank - last + 6;
            state->highlight_before = Clamp6(at);
            state->highlight = Clamp6(at);
          }
        } else {
          state->highlight_before = Clamp6(state->rank);
          state->highlight = Clamp6(state->rank);
        }
      } else {
        RankingSetWindow(state, 0);
        state = State();
        state->highlight_before = Clamp6(state->rank);
        state->highlight = Clamp6(state->rank);
      }
      set_cursor(State()->rank);
      break;
    }
    case BoardMove::kRow:
    case BoardMove::kPageUp: {
      const int32_t row = cursor->row - (state->board_move == BoardMove::kPageUp ? 7 : 0);
      RankingSetWindow(state, row);
      State()->highlight = 0;
      State()->highlight_before = 0;
      set_cursor(row);
      break;
    }
    case BoardMove::kPageDown: {
      const int32_t ahead = cursor->row + 7;
      if (uint32_t(ahead) >= uint32_t(last)) {
        RankingSetWindow(state, last);
        State()->highlight = 6;
        State()->highlight_before = 6;
        set_cursor(last);
      } else {
        RankingSetWindow(state, ahead - state->highlight);
        set_cursor(ahead);
      }
      break;
    }
    case BoardMove::kTop:
      RankingSetWindow(state, 0);
      State()->highlight = 0;
      State()->highlight_before = 0;
      set_cursor(0);
      break;
    case BoardMove::kEnd: {
      RankingSetWindow(state, state->total);
      state = State();
      int32_t shown = state->end - state->first;
      if (state->total <= 7) {
        shown -= 1;
      }
      state->highlight = Clamp6(shown);
      state->highlight_before = Clamp6(shown);
      set_cursor(last);
      break;
    }
    case BoardMove::kBack100: {
      const int32_t back = cursor->row - 100 < 0 ? 0 : cursor->row - 100;
      RankingSetWindow(state, back);
      set_cursor(back);
      if (uint32_t(last) < 100 || back == 0) {
        RankingSetWindow(State(), 0);
        State()->highlight = 0;
        State()->highlight_before = 0;
      } else {
        RankingSetWindow(State(), back - State()->highlight);
      }
      break;
    }
    case BoardMove::kAhead100: {
      const uint32_t ahead = uint32_t(cursor->row + 100);
      const int32_t to = ahead > uint32_t(last) ? last : int32_t(ahead);
      if (uint32_t(last) < 100) {
        RankingSetWindow(state, to);
        if (uint32_t(last) >= 7) {
          State()->highlight = 6;
          State()->highlight_before = 6;
        } else {
          State()->highlight_before = Clamp6(last);
          State()->highlight = Clamp6(last);
        }
      } else if (to == last) {
        RankingSetWindow(state, to);
        State()->highlight = 6;
        State()->highlight_before = 6;
      } else {
        RankingSetWindow(state, to - state->highlight);
        const int32_t left = last - to;
        if (uint32_t(left) < 6) {
          State()->highlight_before = Clamp6(left);
          State()->highlight = Clamp6(left);
        }
      }
      set_cursor(to);
      break;
    }
    default:
      break;
  }
  State()->board_move = 0;
  ShowHighlight(g, movie);
  online_mode::SetText(g, movie, -1, 29, online_mode::StringOf(RankingWords::kRowStrings, uint32_t(int32_t(Cursor()->row))));
  online_mode::SetText(g, movie, -1, 30, State()->variant != 1 ? 1 : 0);
  online_mode::SetText(g, movie, 2, 0, 967);
  online_mode::ScrollText(g, movie, 2, 0);
}

// ---- The transitions (Draw's table, 0 to 16): `started` the pages' word.

bool FadeEnded(Guest& g, UiMovie* movie) {
  RunUiMovie(g, movie);
  return online_mode::FadesDone();
}

// The course list's loops as the screen opens (after the fade in).
void ShowCourseList(Guest& g, UiMovie* movie) {
  ShowCourseRows(g);
  PlayAndLoopLast(g, movie, 100);
  PlayAndLoopLast(g, movie, 137);
  PlayAndLoopLast(g, movie, 32);
  PlayAndLoopLast(g, movie, 96);
  ShowVariant(g);
  online_mode::ShowNode(g, movie, 6, 1);
}

// 0 and 15 (Ranking::Intro sub_82283A98, IntroAgain sub_82283C80): the
// screen's loops and the fade in (0 also the course arrows), then the
// course list.
bool RankingIntro(Guest& g, u32_be* started, bool arrows) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = RankingMovie();
  if (*started == 0) {
    UiMovieFinishAll(g, movie);
    PlayNamed(g, movie, 134);
    PlayAndLoopLast(g, movie, 0);
    PlayAndLoopLast(g, movie, 133);
    if (arrows) {
      ShowCourseArrows(g, State()->course_first);
    }
    ScreenFadesFadeIn(kFadeInPasses, 0, 0, 0, 0);
    *started = 1;
  }
  const bool fades_done = online_mode::FadesDone();
  if (RunUiMovie(g, movie) == 0 && fades_done) {
    ShowCourseList(g, movie);
    return true;
  }
  return false;
}

// 1 (Ranking::ShowCourse, sub_82281698): the course row's animation looped.
bool RankingShowCourse(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = RankingMovie();
  if (*started == 0) {
    PlayAndLoopLast(g, movie, Cursor()->row + 59);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// 2 (Ranking::CourseRowChange, sub_82283E58): the course cursor moved: the
// list scrolled at its ends (wraps jump), the rows' names and the row's
// animation.
bool RankingCourseRowChange(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 144);
  RankingState* state = State();
  UiMovie* movie = RankingMovie();
  if (*started == 0) {
    for (int32_t named : {81, 70, 82, 69}) {
      FinishNamed(g, movie, named);
    }
    state->course_row_before = state->course_row;
    const MenuCursor* cursor = Cursor();
    const int32_t was = cursor->previous_row;
    const int32_t row = cursor->row;
    int32_t animation = -1;
    if (was == 0 && row == 7) {
      state->course_first = 2;
      state->course_row = 5;
      state->course_row_before = 0;
      SetCourseY(200);
    } else if (was == 7 && row == 0) {
      state->course_first = 0;
      state->course_row = 0;
      state->course_row_before = 5;
      SetCourseY(0);
    } else if (cursor->moved == -1) {
      if (state->course_first == 2 && was == 2 && row == 1) {
        animation = 81;
        state->course_first = 1;
      } else if (state->course_first == 1 && was == 1 && row == 0) {
        animation = 81;
        state->course_first = 0;
      } else {
        animation = 69;
        state->course_row = state->course_row - 1;
      }
    } else if (cursor->moved == 1) {
      if (state->course_first == 0 && row == 6 && was == 5) {
        animation = 82;
        state->course_first = 1;
      } else if (state->course_first == 1 && row == 7 && was == 6) {
        animation = 82;
        state->course_first = 2;
      } else {
        animation = 70;
        state->course_row = state->course_row + 1;
      }
    }
    if (animation != -1) {
      PlayNamed(g, movie, animation);
    }
    ShowCourseRows(g);
    for (uint32_t i = 0; i < 6; i++) {
      online_mode::SetText(g, movie, 13, int32_t(5 + i),
                           online_mode::StringOf(RankingWords::kRowStrings, uint32_t(state->course_first) + i));
    }
    FinishNamed(g, movie, state->course_row_before + 59);
    PlayAndLoopLast(g, movie, state->course_row + 59);
    ShowCourseArrows(g, state->course_first);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// 3 (Ranking::FadeOut, sub_822815E8)
bool RankingFadeOut(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = RankingMovie();
  if (*started == 0) {
    ScreenFadesFadeOut(kFadeOutPasses, 0, 0, 0, 0);
    *started = 1;
  }
  return FadeEnded(g, movie);
}

// 5 (Ranking::ToBoard, sub_822840D0): the board's frame, rows cleared.
bool RankingToBoard(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = RankingMovie();
  if (*started == 0) {
    ShowBoardFrame(g, true);
    ClearRows(g);
    UiMovieResetNode(movie, -1, 18);  // UiMovie::ResetNode
    PlayNamed(g, movie, 135);
    UiMovieFinishNamed(g, movie, 132);
    PlayAndLoopLast(g, movie, 132);
    *started = 1;
  }
  const bool ended = RunUiMovie(g, movie) == 0;
  if (ended) {
    ShowNode(g, movie, 33);
    ShowNode(g, movie, 34);
  }
  return ended;
}

// 6 (Ranking::ToCourses, sub_822841D8): back from the board to the courses.
bool RankingToCourses(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RankingMovie();
  if (*started == 0) {
    HideNode(g, movie, 33);
    HideNode(g, movie, 34);
    ShowCourseArrows(g, State()->course_first);
    SetCourseY(uint32_t(State()->course_row) * 40);
    PlayNamed(g, movie, 136);
    *started = 1;
  }
  const bool ended = RunUiMovie(g, movie) == 0;
  if (ended) {
    UiMovieFinishAll(g, movie);
    for (int32_t named : {100, 32, 96, 0, 137}) {
      PlayAndLoopLast(g, movie, named);
    }
    online_mode::SetText(g, movie, 2, 0, 966);
    online_mode::ScrollText(g, movie, 2, 0);
    ShowCourseRows(g);
    ShowVariant(g);
    PlayAndLoopLast(g, movie, State()->course_row + 59);
  }
  return ended;
}

// The board's rows' change ended: the highlight played once the movie's run
// has ended, or (no window move) at once.
bool FinishBoardMove(Guest& g, UiMovie* movie, bool moving) {
  const bool ended = RunUiMovie(g, movie) == 0;
  if (ended) {
    PlayAndLoopLast(g, movie, State()->highlight + 119);
  }
  if (!moving) {
    ShowHighlight(g, movie);
    return true;
  }
  return ended;
}

// 7 (Ranking::BoardRowChange, sub_82281C70): the board cursor moved by one:
// the highlight moved, the window scrolled at its ends (126 up, 127 down).
bool RankingBoardRowChange(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 144);
  UiMovie* movie = RankingMovie();
  bool moving = false;
  if (*started == 0) {
    UiMovieFinishNamed(g, movie, 127);
    UiMovieFinishNamed(g, movie, 126);
    State()->highlight_before = State()->highlight;
    const int32_t moved = BoardCursor()->moved;
    if (moved == -1) {
      State()->highlight = State()->highlight - 1;
      if (State()->highlight < 0) {
        State()->highlight = 0;
        if (RankingSetWindow(State(), BoardCursor()->row)) {
          PlayNamed(g, movie, 126);
          moving = true;
        }
      }
    } else if (moved == 1) {
      State()->highlight = State()->highlight + 1;
      RankingState* state = State();
      if (state->highlight >= state->rows_shown) {
        state->highlight = state->rows_shown - 1;
        if (RankingSetWindow(State(), BoardCursor()->row - State()->highlight)) {
          PlayNamed(g, movie, 127);
          moving = true;
        }
      }
    }
    for (int32_t i = 0; i < 7; i++) {
      FinishNamed(g, movie, 119 + i);
    }
    ShowRows(g);
    *started = 1;
  } else {
    moving = true;
  }
  return FinishBoardMove(g, movie, moving);
}

// 14 (Ranking::BoardPageChange, sub_82281E80): left or right: the board
// cursor moved by seven (at the board's ends to the first or last row).
bool RankingBoardPageChange(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 144);
  UiMovie* movie = RankingMovie();
  bool moving = false;
  if (*started == 0) {
    LeaderboardResults* board = Board();
    const int32_t before_first = (board != nullptr ? int32_t(Row(board, 0)->rank) : -1) - 1;
    UiMovieFinishNamed(g, movie, 127);
    UiMovieFinishNamed(g, movie, 126);
    State()->highlight_before = State()->highlight;
    MenuCursor* cursor = BoardCursor();
    RankingState* state = State();
    const int32_t last = state->total - 1;
    if (cursor->side == -1) {
      const int32_t back = cursor->row - 7;
      SetBoardCursor(cursor, last, 0);
      if (back < 0) {
        cursor->row = 0;
        cursor->previous_row = 0;
        RankingSetWindow(State(), 0);
        State()->highlight = 0;
        State()->highlight_before = 0;
      } else {
        cursor->row = back;
        cursor->previous_row = back;
        RankingSetWindow(State(), BoardCursor()->row - State()->highlight);
      }
    } else if (cursor->side == 1) {
      const int32_t ahead = cursor->row + 7;
      if (uint32_t(last) > uint32_t(ahead)) {
        SetBoardCursor(cursor, last, ahead);
        RankingSetWindow(State(), State()->first + before_first + 7);
      } else {
        if (uint32_t(last) >= 7) {
          state->highlight = 6;
          state->highlight_before = 6;
        } else {
          state->highlight = Clamp6(last);
          state->highlight_before = Clamp6(last);
        }
        SetBoardCursor(cursor, last, last);
        RankingSetWindow(State(), last);
      }
    }
    for (int32_t i = 0; i < 7; i++) {
      FinishNamed(g, movie, 119 + i);
    }
    ShowRows(g);
    *started = 1;
  } else {
    moving = true;
  }
  return FinishBoardMove(g, movie, moving);
}

// 8 (Ranking::BoardToPlayer, sub_82282198): the board's window on the
// player's rank (row 4 of the window, or its own place near the top).
bool RankingBoardToPlayer(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RankingMovie();
  if (*started == 0) {
    UiMovieFinishNamed(g, movie, 127);
    UiMovieFinishNamed(g, movie, 126);
    MenuCursor* cursor = BoardCursor();
    const int32_t rank = State()->rank;
    cursor->previous_row = cursor->row;
    if (rank == -1) {
      cursor->row = 0;
      State()->first_rank = 0;
      State()->highlight_before = 0;
      State()->highlight = 0;
    } else {
      cursor->row = rank;
      RankingState* state = State();
      state->first_rank = state->rank - 4 < 0 ? 0 : state->rank - 4;
      if (State()->first_rank == 0) {
        State()->highlight_before = State()->rank;
        State()->highlight = State()->highlight_before;
      } else {
        State()->highlight_before = 4;
        State()->highlight = 4;
      }
    }
    ShowHighlight(g, movie);
    ShowRows(g);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// 9 (Ranking::BoardBack100, sub_822822F0): 100 rows back (to the first).
bool RankingBoardBack100(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RankingMovie();
  if (*started == 0) {
    UiMovieFinishNamed(g, movie, 127);
    UiMovieFinishNamed(g, movie, 126);
    State()->highlight_before = State()->highlight;
    const int32_t back = BoardCursor()->row - 100 < 0 ? 0 : BoardCursor()->row - 100;
    MenuCursor* cursor = BoardCursor();
    const int32_t was = cursor->row;
    cursor->row = back;
    cursor->previous_row = was;
    State()->first_rank = BoardCursor()->row;
    State()->highlight = 0;
    FinishNamed(g, movie, State()->highlight_before + 119);
    PlayAndLoopLast(g, movie, State()->highlight + 119);
    *started = 1;
  }
  RunUiMovie(g, movie);
  ShowRows(g);
  return true;
}

// 10 (Ranking::BoardAhead100, sub_822823F8): 100 rows ahead (to the last).
bool RankingBoardAhead100(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RankingMovie();
  if (*started == 0) {
    for (int32_t named : {127, 127, 127, 126, 126}) {
      UiMovieFinishNamed(g, movie, named);
    }
    RankingState* state = State();
    MenuCursor* cursor = BoardCursor();
    const int32_t count = state->count;
    const int32_t ahead = cursor->row + 100;
    if (count <= 7) {
      state->first_rank = 0;
      State()->highlight = BoardCursor()->row;
    } else if (ahead < count) {
      const int32_t was = cursor->row;
      cursor->row = ahead;
      cursor->previous_row = was;
      State()->first_rank = State()->highlight + BoardCursor()->row;
      State()->highlight = 0;
    } else {
      const int32_t was = cursor->row;
      cursor->row = count - 1;
      cursor->previous_row = was;
      State()->first_rank = State()->count - 7;
      State()->highlight = 6;
    }
    State()->highlight_before = State()->highlight;
    for (int32_t i = 0; i < 7; i++) {
      FinishNamed(g, movie, 119 + i);
    }
    PlayNamed(g, movie, State()->highlight + 119);
    LoopNamed(movie, State()->highlight + 119);
    *started = 1;
  }
  RunUiMovie(g, movie);
  ShowRows(g);
  return true;
}

// 11 (Ranking::BoardToTop, sub_82282590)
bool RankingBoardToTop(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RankingMovie();
  if (*started == 0) {
    UiMovieFinishNamed(g, movie, 127);
    UiMovieFinishNamed(g, movie, 126);
    State()->highlight_before = State()->highlight;
    MenuCursor* cursor = BoardCursor();
    const int32_t was = cursor->row;
    cursor->row = 0;
    cursor->previous_row = was;
    State()->first_rank = BoardCursor()->row;
    State()->highlight = 0;
    FinishNamed(g, movie, State()->highlight_before + 119);
    PlayAndLoopLast(g, movie, State()->highlight + 119);
    *started = 1;
  }
  RunUiMovie(g, movie);
  ShowRows(g);
  return true;
}

// 12 (Ranking::BoardToEnd, sub_82282688)
bool RankingBoardToEnd(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 128);
  UiMovie* movie = RankingMovie();
  if (*started == 0) {
    UiMovieFinishNamed(g, movie, 127);
    UiMovieFinishNamed(g, movie, 126);
    State()->highlight_before = State()->highlight;
    MenuCursor* cursor = BoardCursor();
    const int32_t was = cursor->row;
    cursor->row = State()->count - 1;
    cursor->previous_row = was;
    RankingState* state = State();
    if (state->count <= 7) {
      state->first_rank = 0;
      State()->highlight = BoardCursor()->row;
    } else {
      state->first_rank = BoardCursor()->row - 6;
      State()->highlight = 6;
    }
    ShowHighlight(g, movie);
    *started = 1;
  }
  RunUiMovie(g, movie);
  ShowRows(g);
  return true;
}

// 13 (Ranking::ToggleVariant, sub_82281BE0): the course set's toggle.
bool RankingToggleVariant(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = RankingMovie();
  if (*started == 0) {
    RankingState* state = State();
    state->variant = state->variant == 0 ? 1 : 0;
    ShowVariant(g);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// 16 (Ranking::IntroBoard, sub_82281738): back from the race to the board:
// its loops and the fade in; the arrows once both have ended.
bool RankingIntroBoard(Guest& g, u32_be* started) {
  StackFrame frame(g.ctx, 112);
  UiMovie* movie = RankingMovie();
  if (*started == 0) {
    ClearRows(g);
    UiMovieResetNode(movie, -1, 18);  // UiMovie::ResetNode
    PlayNamed(g, movie, 138);
    PlayNamed(g, movie, 33);
    UiMovieFinishNamed(g, movie, 132);
    PlayAndLoopLast(g, movie, 132);
    ScreenFadesFadeIn(kFadeInPasses, 0, 0, 0, 0);
    *started = 1;
  }
  const bool fades_done = online_mode::FadesDone();
  if (RunUiMovie(g, movie) == 0 && fades_done) {
    ShowNode(g, movie, 33);
    ShowNode(g, movie, 34);
    return true;
  }
  return false;
}

// ---- The page ticks: r3 the dispatcher.

// Page 0 (Ranking::CoursesTick, sub_82282DB8): the courses: accept asks for
// the course's board around the player (the wait notice, kind 7; page 6),
// cancel leaves (transition 3); up and down move the course (2), left and
// right toggle the set (13).
void RankingCoursesTick(Guest& g, MessageDispatcher* dispatcher) {
  StackFrame frame(g.ctx, 144);
  MenuCursorUpdate(g, Cursor());
  if (MenuCursorPressed(g, Cursor(), kMenuAccept)) {
    PlayMenuSound(g, 0);
    Global(Type12DialogWords::kDialog10Kind) = 7;
    QueueMessage(dispatcher, kMessageWaitNotice);
    RequestBoard(g, -1, 1, 0, nullptr);
    StartTransition(Pages(), 5, kNoPage, 6);
    HideTabs(g);
  } else if (MenuCursorPressed(g, Cursor(), kMenuCancel)) {
    PlayMenuSound(g, 2);
    StartTransition(Pages(), 3, kNoPage, 3);
  }
  if (Cursor()->moved != 0) {
    PlayMenuSound(g, 4);
    StartTransition(Pages(), 2, kNoPage, 0);
  }
  if (Cursor()->side != 0) {
    PlayMenuSound(g, 4);
    StartTransition(Pages(), 13, kNoPage, 0);
  }
}

// The board read asked for a window move (page 6 then waits).
void AskBoardMove(Guest& g, MessageDispatcher* dispatcher, int32_t first_rank, uint32_t move) {
  RequestBoard(g, first_rank, 0, 1, dispatcher);
  State()->board_move = move;
}
void WaitForBoard(Guest& g) {
  online_mode::ShowPage(Pages(), 6);
  HideTabs(g);
}

// Page 4 (Ranking::BoardTick, sub_822834A8): the board: accept on one of
// the first 20 rows downloads its ghost (page 8), cancel goes back to the
// courses; the cursor and the shoulders, triggers and left / right move it,
// reading the board again when it leaves the rows read; X reads the
// player's own rows again, Y shows a row's profile card.
void RankingBoardTick(Guest& g, MessageDispatcher* dispatcher) {
  StackFrame frame(g.ctx, 144);
  MenuCursorUpdate(g, BoardCursor());
  if (MenuCursorPressed(g, BoardCursor(), kMenuAccept)) {
    if (State()->total == -1) {
      return;
    }
    if (BoardCursor()->row >= kRowsWithGhost) {
      PlayMenuSound(g, 3);
    } else {
      PlayMenuSound(g, 0);
      online_mode::ShowPage(Pages(), 8);
      HideTabs(g);
    }
  } else if (MenuCursorPressed(g, BoardCursor(), kMenuCancel)) {
    PlayMenuSound(g, 2);
    Match()->next_request = 0;
    StartTransition(Pages(), 6, kNoPage, 0);
    State()->own_row_set = 0;
  }
  if (State()->total == -1) {
    return;
  }
  MenuCursor* cursor = BoardCursor();
  if (cursor->moved != 0) {
    PlayMenuSound(g, 4);
    if (State()->total == -1) {
      return;
    }
    const int32_t rank = BoardCursor()->row + 1;
    RankingState* state = State();
    if (state->first_rank <= rank && state->last_rank >= rank) {
      StartTransition(Pages(), 7, kNoPage, 4);
    } else {
      AskBoardMove(g, dispatcher, rank - 50 < 1 ? 1 : rank - 50, BoardMove::kRow);
      WaitForBoard(g);
    }
    return;
  }
  if (cursor->side == -1) {
    PlayMenuSound(g, 4);
    if (State()->total == -1) {
      return;
    }
    RankingState* state = State();
    const int32_t back = BoardCursor()->row - 7;
    if (back >= 7 && (state->first_rank > back || state->last_rank < back)) {
      AskBoardMove(g, dispatcher, back - 50 < 1 ? 1 : back - 50, BoardMove::kPageUp);
      WaitForBoard(g);
    } else {
      StartTransition(Pages(), 14, kNoPage, 4);
    }
    return;
  }
  if (cursor->side == 1) {
    PlayMenuSound(g, 4);
    RankingState* state = State();
    if (state->total == -1) {
      return;
    }
    const int32_t last_rank = state->last_rank;
    if (state->total > 100 && state->count >= 100 && last_rank - BoardCursor()->row - 7 < 7) {
      AskBoardMove(g, dispatcher, last_rank - 50, BoardMove::kPageDown);
      WaitForBoard(g);
    } else {
      StartTransition(Pages(), 14, kNoPage, 4);
    }
    return;
  }
  if (MenuCursorPressed(g, cursor, kToTop)) {
    PlayMenuSound(g, 0);
    if (State()->total == -1) {
      return;
    }
    State()->board_move = BoardMove::kTop;
    RequestBoard(g, 1, 0, 1, dispatcher);
    WaitForBoard(g);
  } else if (MenuCursorPressed(g, BoardCursor(), kToEnd)) {
    PlayMenuSound(g, 0);
    if (State()->total == -1) {
      return;
    }
    const int32_t from = State()->total + 1 - 100;
    AskBoardMove(g, dispatcher, from < 1 ? 1 : from, BoardMove::kEnd);
    WaitForBoard(g);
  } else if (MenuCursorPressed(g, BoardCursor(), kBack100)) {
    PlayMenuSound(g, 0);
    RankingState* state = State();
    if (state->total == -1) {
      return;
    }
    uint32_t from = uint32_t(BoardCursor()->row - 149);
    LeaderboardResults* board = Board();
    const uint32_t read_total = board != nullptr ? uint32_t(board->total) : 0xFFFFFFFF;
    if (from >= read_total) {
      from = 1;
    }
    if (from < 1) {
      from = 1;
    }
    state->board_move = BoardMove::kBack100;
    RequestBoard(g, int32_t(from), 0, 1, dispatcher);
    WaitForBoard(g);
  } else if (MenuCursorPressed(g, BoardCursor(), kAhead100)) {
    PlayMenuSound(g, 0);
    RankingState* state = State();
    if (state->total == -1) {
      return;
    }
    const uint32_t end = uint32_t(state->total + 1);
    const uint32_t row = uint32_t(BoardCursor()->row + 1);
    uint32_t from;
    if (end <= 100) {
      from = 1;
    } else if (row + 100 < end) {
      from = row + 50;
    } else {
      from = end - 100;
      if (from < 1) {
        from = 1;
      }
    }
    state->board_move = BoardMove::kAhead100;
    RequestBoard(g, int32_t(from), 0, 1, dispatcher);
    WaitForBoard(g);
  } else if (MenuCursorPressed(g, BoardCursor(), kOwnRows)) {
    PlayMenuSound(g, 0);
    if (State()->total == -1 || State()->own_row_set == 0) {
      return;
    }
    Global(Type12DialogWords::kDialog10Kind) = 7;
    QueueMessage(dispatcher, kMessageWaitNotice);
    RequestBoard(g, -1, 1, 0, nullptr);
    State()->board_move = BoardMove::kPlayer;
    WaitForBoard(g);
  } else if (MenuCursorPressed(g, BoardCursor(), kProfileCard)) {
    PlayMenuSound(g, 0);
    if (State()->total == -1) {
      return;
    }
    LeaderboardShowCard(g, uint32_t(BoardCursor()->row - State()->first_rank + 1));
  }
}

// The ghost's download failed: the notice (kind 14 or 11) and the waiting
// page, the first tab's pictures.
void GhostFailed(Guest& g, MessageDispatcher* dispatcher, uint32_t kind) {
  Global(Type12DialogWords::kDialog12Kind) = kind;
  QueueMessage(dispatcher, kMessageNotice);
  State()->state = 1;
  online_mode::ShowPage(Pages(), RankingPage::kWaiting);
  ShowTab(g, 0, 112);
}

// The picked row's player's online id (0 without a read).
uint64_t PickedUser() {
  LeaderboardResults* board = Board();
  return board != nullptr ? uint64_t(Row(board, BoardCursor()->row)->user_id) : 0;
}

// Page 8 (Ranking::AskGhost, sub_82283060): the picked row's ghost's
// header asked for (page 9).
void RankingAskGhost(Guest& g, MessageDispatcher* dispatcher) {
  StackFrame frame(g.ctx, 96);
  if (LeaderboardDownloadGhostHeader(g, Match(), PickedUser())) {
    online_mode::ShowPage(Pages(), 9);
  } else {
    GhostFailed(g, dispatcher, 14);
  }
}

// Page 9 (Ranking::GhostHeaderRead, sub_82283198): once read, the ghost's
// race asked about (the question, kind 9), or the notice when there is none.
void RankingGhostHeaderRead(Guest& g, MessageDispatcher* dispatcher) {
  StackFrame frame(g.ctx, 112);
  if (!OnlineRequestDone()) {
    return;
  }
  OnlineMatch* match = Match();
  if (match == nullptr || match->downloaded_bytes == 0) {
    GhostFailed(g, dispatcher, 14);
    return;
  }
  Global(Type12DialogWords::kDialog13Kind) = 9;
  QueueMessage(dispatcher, kMessageQuestion);
  State()->state = 0;
  online_mode::ShowPage(Pages(), RankingPage::kWaiting);
  ShowHeader(g);
}

// Page 10 (Ranking::DownloadGhost, sub_82283328): the ghost downloaded (the
// wait notice kind 8, page 7) or the notice (kind 11).
void RankingDownloadGhost(Guest& g, MessageDispatcher* dispatcher) {
  StackFrame frame(g.ctx, 96);
  if (LeaderboardDownloadGhost(g, Match(), PickedUser())) {
    Global(Type12DialogWords::kDialog10Kind) = 8;
    QueueMessage(dispatcher, kMessageWaitNotice);
    online_mode::ShowPage(Pages(), 7);
    HideTabs(g);
  } else {
    GhostFailed(g, dispatcher, 11);
  }
}

// Page 11 (Ranking::StartGhostRace, sub_822845F0): the ghost into the replay
// and its race set up; the machine to state 11 (the race), the board kept
// for the return.
void RankingStartGhostRace(Guest& g, FrontEndScreen* screen) {
  StackFrame frame(g.ctx, 112);
  Replay* replay = At<Replay>(Global(kGhostReplay));
  ReplayCopyFrom(g, replay, At<Replay>(AddressOf(Match()->ghost)));
  ReplaySetUpRace(g, At<Replay>(Global(kGhostReplay)), At<RaceData>(Global(kRaceDataPointer)),
                  At<InputRecordings>(Global(kGhostRecordings)));
  screen->machine.state = 11;
  Match()->unknown_240 = 1;
  Global(kRaceBoardVariant) = State()->variant;
  Global(kRaceBoardRow) = uint32_t(int32_t(Cursor()->row));
}

// Page 12 (Ranking::AskOwnRows, sub_82283A10): the wait notice (kind 7),
// page 6.
void RankingAskOwnRows(Guest& g, MessageDispatcher* dispatcher) {
  Global(Type12DialogWords::kDialog10Kind) = 7;
  QueueMessage(dispatcher, kMessageWaitNotice);
  WaitForBoard(g);
}

// Page 13 (Ranking::RaceWait, sub_82282F68): signed in, the player's rows
// asked again each second (page 6); signed out, the waiting page.
void RankingRaceWait(Guest& g) {
  StackFrame frame(g.ctx, 96);
  if (SigninState(g) != kSignedInOnline) {
    online_mode::ShowPage(Pages(), RankingPage::kWaiting);
    State()->signed_in = 0;
    State()->wait_ticks = 0;
    Match()->status = 0;
    return;
  }
  RankingState* state = State();
  const int32_t ticks = int32_t(state->wait_ticks);
  state->wait_ticks = uint32_t(ticks + 1);
  if (ticks < 30) {
    return;
  }
  online_mode::ShowPage(Pages(), 6);
  RequestBoard(g, 1, 0, 0, nullptr);
  State()->wait_ticks = 0;
}

// ---- The machine

// Ranking::Start (sub_82282970, state 4): set up, then back from the time
// attack's race the board it was on (transition 16 to page 12, its read
// asked), else the intro.
void RankingStart(Guest& g) {
  StackFrame frame(g.ctx, 112);
  SetUp(g);
  OnlineMatch* match = Match();
  if (match == nullptr || match->unknown_240 == 0) {
    StartTransition(Pages(), 0, 1, 0);
    return;
  }
  State()->variant = Global(kRaceBoardVariant);
  MenuCursor* cursor = Cursor();
  online_mode::ResetCursor(cursor, 7, 1);
  const int32_t was = Cursor()->row;
  Cursor()->row = int32_t(Global(kRaceBoardRow));
  Cursor()->previous_row = was;
  RankingState* state = State();
  state->course_row_before = int32_t(Global(kRaceBoardRow));
  State()->course_row = int32_t(Global(kRaceBoardRow));
  State()->course_first = int32_t(Global(kRaceBoardRow)) - 5;
  state = State();
  if (state->course_first < 0) {
    state->course_first = 0;
  } else {
    state->course_row_before = 5;
    State()->course_row = 5;
  }
  RequestBoard(g, -1, 1, 0, nullptr);
  StartTransition(Pages(), 16, kNoPage, 12);
  Match()->unknown_240 = 0;
}

// Ranking::Answer (sub_82282B10, message 38): a dialog has closed: the read's
// state handled (a failed read's notice, a ghost's question answered, the
// board shown when read), then the page (and transition) it asked for, the
// header's tabs.
void RankingAnswer(Guest& g, MessageDispatcher* dispatcher) {
  StackFrame frame(g.ctx, 144);
  RankingState* state = State();
  if (state->signed_in == 0) {
    online_mode::ShowPage(Pages(), RankingPage::kWaiting);
    state = State();
  }
  const int32_t read = state->state;
  state->state = -1;
  bool tab = false;
  switch (read) {
    case 0:
      break;
    case 1:
      State()->dialog_page = 4;
      State()->dialog_transition = kNoPage;
      break;
    case 2:
      State()->dialog_page = 11;
      State()->dialog_transition = kNoPage;
      break;
    case 3:
      Global(Type12DialogWords::kDialog12Kind) = 12;
      QueueMessage(dispatcher, kMessageNotice);
      State()->dialog_page = RankingPage::kWaiting;
      State()->dialog_transition = kNoPage;
      State()->state = 1;
      break;
    default: {
      State()->total = -1;
      State()->count = -1;
      State()->rank = -1;
      State()->first_rank = -1;
      State()->last_rank = -1;
      bool failed = false;
      bool read_board = false;
      const uint32_t request = State()->request;
      if (request == 2) {
        read_board = true;
        ReadBoard(g);
      } else if (request == 3) {
        if (Match()->read_by_user == 0) {
          ShowBoardFrame(g, false);
          tab = true;
          failed = true;
        }
      } else if (request >= 4) {
        Global(Type12DialogWords::kDialog12Kind) = 8;
        QueueMessage(dispatcher, kMessageNotice);
        failed = true;
        tab = true;
      }
      ClearRows(g);
      if (!failed && read_board) {
        SetUpBoard(g);
        ShowRows(g);
        ShowOwnRow(g);
      }
      break;
    }
  }
  online_mode::ShowPageAfter(Pages(), State()->dialog_page, State()->dialog_transition);
  if (read == 3) {
    ShowTab(g, 0, 112);
  } else {
    ShowHeader(g);
  }
  if (tab) {
    ShowTab(g, 1, 128);
  }
  State()->request = 0;
  State()->dialog_page = kNoPage;
  State()->dialog_transition = kNoPage;
}

// Ranking::Tick (sub_82284678, the run state's message 1): the page's tick,
// then the online layer's request answered (SystemRequest::Check).
void RankingTick(Guest& g, FrontEndScreen* screen, MessageDispatcher* dispatcher) {
  StackFrame frame(g.ctx, 208);
  switch (Pages()->page) {
    case 0: RankingCoursesTick(g, dispatcher); break;
    case 3: AskRead(dispatcher); break;
    case 4: RankingBoardTick(g, dispatcher); break;
    case 6: AnswerRequest(g, dispatcher); break;
    case 7: ReadDone(g, dispatcher); break;
    case 8: RankingAskGhost(g, dispatcher); break;
    case 9: RankingGhostHeaderRead(g, dispatcher); break;
    case 10: RankingDownloadGhost(g, dispatcher); break;
    case 11: RankingStartGhostRace(g, screen); break;
    case 12: RankingAskOwnRows(g, dispatcher); break;
    case 13: RankingRaceWait(g); break;
    default: break;  // 1, 2 and 5 do nothing (a debug print).
  }
  game::AnswerSystemRequest(g);  // SystemRequest::AnswerPending
}

// Ranking::Draw (sub_822843C0, the run state's message 0): the running
// transition (0 to 16) to its end, else the movie run (not on page 3).
void RankingDraw(Guest& g) {
  StackFrame frame(g.ctx, 272);
  UiMovie* movie = RankingMovie();
  ScreenPages* pages = Pages();
  u32_be* started = &pages->unknown_24;
  const int32_t transition = pages->pending;
  if (transition == kNoPage) {
    if (pages->page != 3) {
      RunUiMovie(g, movie);
    }
    return;
  }
  bool ended;
  switch (transition) {
    case 0: ended = RankingIntro(g, started, true); break;
    case 1: ended = RankingShowCourse(g, started); break;
    case 2: ended = RankingCourseRowChange(g, started); break;
    case 3: ended = RankingFadeOut(g, started); break;
    case 4: ended = true; break;
    case 5: ended = RankingToBoard(g, started); break;
    case 6: ended = RankingToCourses(g, started); break;
    case 7: ended = RankingBoardRowChange(g, started); break;
    case 8: ended = RankingBoardToPlayer(g, started); break;
    case 9: ended = RankingBoardBack100(g, started); break;
    case 10: ended = RankingBoardAhead100(g, started); break;
    case 11: ended = RankingBoardToTop(g, started); break;
    case 12: ended = RankingBoardToEnd(g, started); break;
    case 13: ended = RankingToggleVariant(g, started); break;
    case 14: ended = RankingBoardPageChange(g, started); break;
    case 15: ended = RankingIntro(g, started, false); break;
    case 16: ended = RankingIntroBoard(g, started); break;
    default: ended = true; break;
  }
  if (ended) {
    FinishTransition(Pages());
  }
}

constexpr uint32_t kRankingInitFrame = 1296;
constexpr Transition kRankingTransitions[] = {
    {0, 1, 0x8227F848, 0},   // Create
    {1, 1, 0x8227F588, 2},   // OpenMovie
    {2, 1, 0x8227FAB0, 0},   // WaitForMovie
    {4, 1, 0x82282970, 5},   // Start
    {5, 1, 0x82284678, 0},   // Tick
    {5, 0, 0x822843C0, 0},   // Draw
    {5, 43, 0x8227FBD8, 0},  // StartClosing
    {5, 39, 0x8227F598, 0},  // OnRequestDialog
    {5, 40, 0x8227F5E8, 0},  // OnRequestDialog2
    {5, 41, 0x8227F5E8, 0},
    {5, 38, 0x82282B10, 0},  // Answer
    {5, 24, 0x8227FC68, 8},  // Close
    {8, 3, 0x8227FCD0, 0},   // BackToModeSelect
    {9, 10, 0x8227FB20, 0},  // Open
    {5, 4, 0x8227FD28, 0},   // Leave
    {9, 4, 0x8227FD28, 0},
    {10, 4, 0x8227FD28, 0},
    {7, 4, 0x8227F9F8, 6},   // Destroy
};
constexpr FunctorSlots kRankingSlots[] = {{644, 676}, {164, 740}, {420, 996}, {228, 804}, {548, 1124},
                                          {292, 868}, {484, 1060}, {356, 932}, {612, 1188}, {132, 708},
                                          {196, 772}, {260, 836}, {324, 900}, {388, 964}, {452, 1028},
                                          {516, 1092}, {580, 1156}, {100, 1220}};

}  // namespace

// NetRanking::InitStates (sub_82284770): the machine's transitions on the
// original's frame.
void InitRanking(Guest& g, FrontEndScreen* screen) {
  StackFrame frame(g.ctx, kRankingInitFrame);
  AddTransitionsOnFrame(g, &screen->machine, AddressOf(screen), kRankingTransitions, kRankingSlots,
                        kCallerFrame);
}

}  // namespace game

using game::FrontEndScreen;
using game::MessageDispatcher;
using game::RankingState;
using guest::At;
using guest::u32_be;

namespace {
FrontEndScreen* ScreenAt(uint32_t address) { return At<FrontEndScreen>(address); }
MessageDispatcher* DispatcherAt(uint32_t address) { return At<MessageDispatcher>(address); }
}  // namespace

// OpenMovie (state 1): UiMovies::Open; its r3 returned.
extern "C" GUEST_FUNC(sub_8227F588) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227F588)
  ctx.r3.u64 = game::UiMoviesOpen(g, game::RankingWords::kMovie, game::RankingWords::kAsset);
}

extern "C" GUEST_FUNC(sub_8227F598) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227F598)
  game::OnRequestDialog();
}

extern "C" GUEST_FUNC(sub_8227F5E8) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227F5E8)
  game::OnRequestDialog2();
}

// A debug print's handler (the print does nothing).
extern "C" GUEST_FUNC(sub_8227F628) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227F628)
}

// RowTime: r3 the row, r4 the three words.
extern "C" GUEST_FUNC(sub_8227F640) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227F640)
  game::RankingRowTime(ctx.r3.s32, At<u32_be>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8227F6C8) {  // ReadBoard
  SBX_ONLINE_MODE_FALLBACK(sub_8227F6C8)
  game::ReadBoard(g);
}

// SetWindow: r3 the state, r4 the rank; r3 returned.
extern "C" GUEST_FUNC(sub_8227F7B0) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227F7B0)
  ctx.r3.u64 = game::RankingSetWindow(At<RankingState>(ctx.r3.u32), ctx.r4.s32) ? 1 : 0;
}

// The machine's handlers: r3 the screen, r4 the dispatcher.
extern "C" GUEST_FUNC(sub_8227F848) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227F848)
  game::Create(g, ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8227F9F8) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227F9F8)
  game::Destroy(g, ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8227FAB0) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227FAB0)
  guest::StackFrame frame(ctx, 96);
  game::WaitForMovie(ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8227FB20) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227FB20)
  game::Open(g, ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8227FBD8) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227FBD8)
  game::StartClosing(DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8227FC68) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227FC68)
  game::Close(g, ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8227FCD0) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227FCD0)
  game::BackToModeSelect(ScreenAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8227FD28) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227FD28)
  game::Leave(g, ScreenAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

// The pages: r3 the dispatcher.
extern "C" GUEST_FUNC(sub_8227FDD8) {
  SBX_ONLINE_MODE_FALLBACK(sub_8227FDD8)
  game::AnswerRequest(g, DispatcherAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82280058) {
  SBX_ONLINE_MODE_FALLBACK(sub_82280058)
  game::AskRead(DispatcherAt(ctx.r3.u32));
}

// RequestBoard: r3 the first rank, r4 around the player, r5 ask the dialog, r6 the dispatcher.
extern "C" GUEST_FUNC(sub_822800A8) {
  SBX_ONLINE_MODE_FALLBACK(sub_822800A8)
  game::RequestBoard(g, ctx.r3.s32, ctx.r4.u32, ctx.r5.u32, DispatcherAt(ctx.r6.u32));
}

extern "C" GUEST_FUNC(sub_822801D8) {
  SBX_ONLINE_MODE_FALLBACK(sub_822801D8)
  game::ReadDone(g, DispatcherAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822802C8) {  // ShowHeader
  SBX_ONLINE_MODE_FALLBACK(sub_822802C8)
  game::ShowHeader(g);
}

extern "C" GUEST_FUNC(sub_822803F0) {  // HideTabs
  SBX_ONLINE_MODE_FALLBACK(sub_822803F0)
  game::HideTabs(g);
}

extern "C" GUEST_FUNC(sub_82280478) {  // ShowTab (pictures 0)
  SBX_ONLINE_MODE_FALLBACK(sub_82280478)
  game::ShowTab(g, 0, 112);
}

extern "C" GUEST_FUNC(sub_82280528) {  // ShowTab (pictures 1)
  SBX_ONLINE_MODE_FALLBACK(sub_82280528)
  game::ShowTab(g, 1, 128);
}

extern "C" GUEST_FUNC(sub_822805B8) {  // SetUp
  SBX_ONLINE_MODE_FALLBACK(sub_822805B8)
  game::SetUp(g);
}

extern "C" GUEST_FUNC(sub_82280948) {  // ClearRows
  SBX_ONLINE_MODE_FALLBACK(sub_82280948)
  game::ClearRows(g);
}

extern "C" GUEST_FUNC(sub_82280B10) {  // ShowRows
  SBX_ONLINE_MODE_FALLBACK(sub_82280B10)
  game::ShowRows(g);
}

// ---- The rankings' pages, transitions and machine

extern "C" GUEST_FUNC(sub_82284770) {  // InitStates
  SBX_ONLINE_MODE_FALLBACK(sub_82284770)
  game::InitRanking(g, ScreenAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82282970) {  // Start
  SBX_ONLINE_MODE_FALLBACK(sub_82282970)
  game::RankingStart(g);
}

extern "C" GUEST_FUNC(sub_82282B10) {  // Answer (message 38): r4 the dispatcher
  SBX_ONLINE_MODE_FALLBACK(sub_82282B10)
  game::RankingAnswer(g, DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82284678) {  // Tick
  SBX_ONLINE_MODE_FALLBACK(sub_82284678)
  game::RankingTick(g, ScreenAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_822843C0) {  // Draw
  SBX_ONLINE_MODE_FALLBACK(sub_822843C0)
  game::RankingDraw(g);
}

// The page ticks: r3 the dispatcher (page 11: r4 the screen).
extern "C" GUEST_FUNC(sub_82282DB8) {
  SBX_ONLINE_MODE_FALLBACK(sub_82282DB8)
  game::RankingCoursesTick(g, DispatcherAt(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_822834A8) {
  SBX_ONLINE_MODE_FALLBACK(sub_822834A8)
  game::RankingBoardTick(g, DispatcherAt(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_82283060) {
  SBX_ONLINE_MODE_FALLBACK(sub_82283060)
  game::RankingAskGhost(g, DispatcherAt(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_82283198) {
  SBX_ONLINE_MODE_FALLBACK(sub_82283198)
  game::RankingGhostHeaderRead(g, DispatcherAt(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_82283328) {
  SBX_ONLINE_MODE_FALLBACK(sub_82283328)
  game::RankingDownloadGhost(g, DispatcherAt(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_822845F0) {
  SBX_ONLINE_MODE_FALLBACK(sub_822845F0)
  game::RankingStartGhostRace(g, ScreenAt(ctx.r4.u32));
}
extern "C" GUEST_FUNC(sub_82283A10) {
  SBX_ONLINE_MODE_FALLBACK(sub_82283A10)
  game::RankingAskOwnRows(g, DispatcherAt(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_82282F68) {
  SBX_ONLINE_MODE_FALLBACK(sub_82282F68)
  game::RankingRaceWait(g);
}

// The transitions: r3 the started word; r3 1 once ended.
#define SBX_RANKING_STEP(name, call)              \
  extern "C" GUEST_FUNC(name) {                   \
    SBX_ONLINE_MODE_FALLBACK(name)                \
    u32_be* started = At<u32_be>(ctx.r3.u32);     \
    ctx.r3.u64 = (call) ? 1 : 0;                  \
  }
SBX_RANKING_STEP(sub_82283A98, game::RankingIntro(g, started, true))
SBX_RANKING_STEP(sub_82281698, game::RankingShowCourse(g, started))
SBX_RANKING_STEP(sub_82283E58, game::RankingCourseRowChange(g, started))
SBX_RANKING_STEP(sub_822815E8, game::RankingFadeOut(g, started))
SBX_RANKING_STEP(sub_822840D0, game::RankingToBoard(g, started))
SBX_RANKING_STEP(sub_822841D8, game::RankingToCourses(g, started))
SBX_RANKING_STEP(sub_82281C70, game::RankingBoardRowChange(g, started))
SBX_RANKING_STEP(sub_82282198, game::RankingBoardToPlayer(g, started))
SBX_RANKING_STEP(sub_822822F0, game::RankingBoardBack100(g, started))
SBX_RANKING_STEP(sub_822823F8, game::RankingBoardAhead100(g, started))
SBX_RANKING_STEP(sub_82282590, game::RankingBoardToTop(g, started))
SBX_RANKING_STEP(sub_82282688, game::RankingBoardToEnd(g, started))
SBX_RANKING_STEP(sub_82281BE0, game::RankingToggleVariant(g, started))
SBX_RANKING_STEP(sub_82281E80, game::RankingBoardPageChange(g, started))
SBX_RANKING_STEP(sub_82283C80, game::RankingIntro(g, started, false))
SBX_RANKING_STEP(sub_82281738, game::RankingIntroBoard(g, started))
#undef SBX_RANKING_STEP

// The helpers.
extern "C" GUEST_FUNC(sub_82280D98) {  // ShowOwnRow
  SBX_ONLINE_MODE_FALLBACK(sub_82280D98)
  game::ShowOwnRow(g);
}
extern "C" GUEST_FUNC(sub_82280FE8) {  // SetUpBoard
  SBX_ONLINE_MODE_FALLBACK(sub_82280FE8)
  game::SetUpBoard(g);
}
extern "C" GUEST_FUNC(sub_82281898) {  // ShowCourseRows
  SBX_ONLINE_MODE_FALLBACK(sub_82281898)
  game::ShowCourseRows(g);
}
extern "C" GUEST_FUNC(sub_82281B48) {  // ShowVariant
  SBX_ONLINE_MODE_FALLBACK(sub_82281B48)
  game::ShowVariant(g);
}
extern "C" GUEST_FUNC(sub_822827B8) {  // SetCourseY: r3 the y
  SBX_ONLINE_MODE_FALLBACK(sub_822827B8)
  game::SetCourseY(ctx.r3.u32);
}
extern "C" GUEST_FUNC(sub_82282828) {  // ShowCourseArrows: r3 the first row shown
  SBX_ONLINE_MODE_FALLBACK(sub_82282828)
  game::ShowCourseArrows(g, ctx.r3.s32);
}
extern "C" GUEST_FUNC(sub_822828C8) {  // ShowBoardFrame: r3 shown
  SBX_ONLINE_MODE_FALLBACK(sub_822828C8)
  game::ShowBoardFrame(g, ctx.r3.u32 != 0);
}
