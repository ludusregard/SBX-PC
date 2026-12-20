// The online menu (Type12Screen6, UI movie 38): the type 12 mode's first
// screen over the garage stand with the player's car; its machine's
// handlers, its pages' ticks and transitions and the stand's car.

#include "game/menu.h"
#include "game/online_screens.h"

#include "game/car_spec.h"
#include "game/front_end_movies.h"
#include "game/game_modes.h"
#include "game/garage_stage.h"
#include "game/mode_tick.h"
#include "game/network.h"
#include "game/online_mode.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/threads.h"
#include "game/type12_screens.h"
#include "game/type67_modes.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "game/xapi.h"
#include "online/sockets.h"
#include "renderer/buffers.h"
#include "subtick/per_frame_logic.h"

namespace game {
namespace {

using namespace online;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::StackFrame;

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }

constexpr uint32_t kMovie = kOnlineMenuMovie;

ScreenPages* Pages() { return At<ScreenPages>(Global(kOnlineMenuPages)); }
MenuCursor* Cursor() { return At<MenuCursor>(Global(kOnlineMenuCursor)); }
uint32_t GarageStage() { return Global(Type12Words::kGarageStage); }

// The garage stand ([[0x826C7E88]]) and the plates shown on its car.
constexpr uint32_t kStandHolder = 0x826C7E88;
uint32_t Stand() { return Global(Global(kStandHolder)); }
constexpr uint32_t kPlates = 0x8280FE3C;
constexpr uint32_t kStageBack = 8;          // The stage's word the closing step sets.
constexpr uint32_t kStageCar = 832;         // A SavedCar
constexpr uint32_t kStageCarModel = 844;
constexpr uint32_t kCarBytes = 1880;
constexpr uint32_t kCarShownFlag = 1;       // Car::unknown_3888's.

// Words other screens read.
constexpr uint32_t kSessionDialog = 0x8280F1B8;  // The dialog the menu opens (0, 1).
constexpr uint32_t kLeaderboardStep = 0x8280F148;
// The title's "came back from online" word (+16 of the block at 0x826AA820).
constexpr uint32_t kTitleReturn = 0x826AA830;

// Messages.
constexpr uint32_t kMessageClose = 4;
constexpr uint32_t kMessageToTitle = 5;
constexpr uint32_t kMessageToRoom = 6;
constexpr uint32_t kMessageBack = 13;
constexpr uint32_t kMessageHost = 14;
constexpr uint32_t kMessageLeaderboard = 17;
constexpr uint32_t kMessageDialog = 18;
constexpr uint32_t kMessageHelpDone = 26;

// Machine states.
constexpr uint32_t kStateOpen = 1;
constexpr uint32_t kStateStart = 4;
constexpr uint32_t kStateDormant = 9;
constexpr uint32_t kStateLeaveA = 14;
constexpr uint32_t kStateLeaveB = 15;

// The pages.
constexpr int32_t kPageMenu = 0;
constexpr int32_t kPageRankedMenu = 1;
constexpr int32_t kPageLeaderboard = 8;
constexpr int32_t kPageHelp = 13;
// The transitions (Draw's table, 0 to 10).
constexpr int32_t kStepIntro = 0;
constexpr int32_t kStepReturn = 5;
constexpr int32_t kStepRankedBack = 9;
constexpr int32_t kStepHelp = 10;

// The menus' last rows: the first page's, and the match menu's (a ranked
// match's has five rows).
constexpr int32_t kRowsFirst = 2;
constexpr int32_t kLastRowRanked = 4;
constexpr int32_t kLastRowPrivate = 3;

int32_t MenuLastRow() { return Global(Type12Words::kPrivateMatch) != 0 ? kLastRowPrivate : kLastRowRanked; }

}  // namespace

// ---- The pages and their transitions

namespace {

// The dialogs' kinds (online_mode.h) and the messages that open them.
constexpr uint32_t kMessageWaitNotice = 16;  // Type12Dialog10, its kind first
constexpr uint32_t kMessageQuestion = 19;    // Type12Dialog13, its kind first
constexpr uint32_t kMessageWaitDone = 37;    // The wait notice may close.
constexpr uint32_t kMessageRequestOk = 39;
constexpr uint32_t kMessageRequestFailed = 40;

// The online layer's net states (Network::SetState, wrapped).
constexpr uint32_t kNetOffline = 3;
constexpr uint32_t kNetSearching = 9;
constexpr uint32_t kNetLobby = 4096;
// A request still under way (Xbox Live: ERROR_IO_PENDING).
constexpr uint32_t kRequestPending = 997;
// The session's flag for a private match (set unless the match is ranked).
constexpr uint32_t kSessionPrivateFlag = 0x10;
// Without word from the online service this long (ms), the session is lost.
constexpr uint32_t kServiceTimeout = 10000;
constexpr uint32_t kLastContact = 0x826B6DA8;
// The session search's flag the join clears.
constexpr uint32_t kSearchJoinByte = 0x826B65D8;
// The events OnlineEvents::Note keeps (cleared with the first).
constexpr uint32_t kEventFlags[] = {0x8280F138, 0x8280F13C, 0x8280F140};

// .rdata: the fades' passes, the help's scroll speed and the cursor's ends.
constexpr int32_t kFadeInPasses = 5;      // 0x82001BE4
constexpr int32_t kFadeOutPasses = 15;    // 0x82001BE8
constexpr double kHelpScrollSpeed = 1.0;  // 0x82000A20
constexpr uint32_t kHelpScrollDelay = 300;
constexpr float kRowHeight = 40.0f;  // 0x82001F88
constexpr float kFirstRowY = 0.0f;   // 0x82000A24
constexpr float kThirdRowY = 80.0f;  // 0x82001E64

// The movie's named animations.
constexpr int32_t kAnimBackground = 0;
constexpr int32_t kAnimCursorUp = 17;
constexpr int32_t kAnimCursorDown = 18;
constexpr int32_t kAnimTopRows = 7;  // + the row
constexpr int32_t kAnimTopRowsShown = 84;
constexpr int32_t kAnimStandIntro = 86;
constexpr int32_t kAnimStand = 85;
constexpr int32_t kAnimMatchRows = 46;  // + the row
constexpr int32_t kAnimMatchCursorUp = 56;
constexpr int32_t kAnimMatchCursorDown = 57;

UiMovie* Movie() { return FindMovie(kMovie); }
// The stand ([[0x826C7E88]]), read again each time as the original does.
uint32_t StandNow() { return Global(Global(kStandHolder)); }

bool NamedActive(Guest& g, UiMovie* movie, int32_t named) {
  return UiMovieIsNamedActive(movie, named) != 0;  // UiMovie::IsNamedActive
}
void PlayAndLoop(Guest& g, UiMovie* movie, int32_t named) {
  PlayNamed(g, movie, named);
  LoopNamed(movie, named);
}
void ClearText(Guest& g, UiMovie* movie, int32_t scene, int32_t node) {
  UiMovieClearText(g, movie, scene, node);
}
// A node's y (its MovieNode's).
void SetY(UiMovie* movie, int32_t scene, int32_t node, float y) { UiMovieFindNode(movie, scene, node)->y = y; }
float RowY(int32_t row) { return float(int32_t(uint32_t(row) * 40)); }

// The help line (scene 2's text) scrolled from its start.
void ScrollHelp(Guest& g, UiMovie* movie) {
  UiMovieRestartTextScroll(g, movie, 2, 0);
  UiMovieSetTextScroll(g, movie, 2, 0, kHelpScrollDelay, float(kHelpScrollSpeed));
  UiMovieScrollText(g, movie, 2, 0, 1u);
}

// The first page's help line by its row: ranked, private, and (`back` set)
// the leaderboards' row's; other rows clear it (`back` clear) or keep it.
void TopHelp(Guest& g, UiMovie* movie, uint32_t row, bool back) {
  if (row == 0) {
    online::SetText(g, movie, 2, 0, 938);
  } else if (row == 1) {
    online::SetText(g, movie, 2, 0, 939);
  } else if (row == 2) {
    if (back) {
      online::SetText(g, movie, 2, 0, 919);
    } else {
      ClearText(g, movie, 2, 0);
    }
  }
}

// The first page's row texts.
void TopTexts(Guest& g, UiMovie* movie) {
  online::SetText(g, movie, 5, 5, 300);
  online::SetText(g, movie, 5, 6, 301);
  online::SetText(g, movie, 5, 7, 115);
}

// The match menu's texts: the match kind's title (ranked or private) and its
// rows (a private match has no fifth).
void MatchTexts(Guest& g, UiMovie* movie) {
  if (Global(Type12Words::kPrivateMatch) == 0) {
    online::SetText(g, movie, 5, 5, 300);
    ClearText(g, movie, 5, 6);
  } else {
    ClearText(g, movie, 5, 5);
    online::SetText(g, movie, 5, 6, 301);
  }
  ClearText(g, movie, 5, 7);
  online::SetText(g, movie, 6, 5, 302);
  online::SetText(g, movie, 6, 6, 304);
  online::SetText(g, movie, 6, 7, 303);
  online::SetText(g, movie, 6, 8, 110);
  if (Global(Type12Words::kPrivateMatch) == 0) {
    online::SetText(g, movie, 6, 9, 309);
  } else {
    ClearText(g, movie, 6, 9);
  }
}

// The frame's buttons (scene 1): one, or two (the second's pictures 1).
void ShowOneButton(Guest& g, UiMovie* movie) {
  online::ShowNode(g, movie, 1, 0);
  online::HideNode(g, movie, 1, 1);
  online::HideNode(g, movie, 1, 2);
  online::HideNode(g, movie, 1, 10);
  online::SetNodeTexture(g, movie, 1, 4, 0);
  online::SetNodeTexture(g, movie, 1, 5, 0);
}

bool FadeEnded(Guest& g, UiMovie* movie) {
  RunUiMovie(g, movie);
  return FadesDone();
}

}  // namespace

// OnlineMenu::ShowOneButton (sub_82265320)
void OnlineMenuShowOneButton(Guest& g) { ShowOneButton(g, Movie()); }

// OnlineMenu::ShowTwoButtons (sub_82265250)
void OnlineMenuShowTwoButtons(Guest& g) {
  UiMovie* movie = Movie();
  online::ShowNode(g, movie, 1, 0);
  online::ShowNode(g, movie, 1, 1);
  online::HideNode(g, movie, 1, 2);
  online::HideNode(g, movie, 1, 10);
  online::SetNodeTexture(g, movie, 1, 4, 0);
  online::SetNodeTexture(g, movie, 1, 5, 0);
  online::SetNodeTexture(g, movie, 1, 6, 1);
  online::SetNodeTexture(g, movie, 1, 7, 1);
}

// OnlineMenu::SetUpMovie (sub_82263800): the background looped, the frame's
// buttons, the stand lit and run, and its intro then its loop.
void OnlineMenuSetUpMovie(Guest& g) {
  constexpr uint32_t kStandCommand = 14;
  UiMovie* movie = Movie();
  if (!NamedActive(g, movie, kAnimBackground)) {
    PlayNamed(g, movie, kAnimBackground);
    LoopNamed(movie, kAnimBackground);
  }
  ShowOneButton(g, movie);
  online::SetNodeTexture(g, movie, 1, 6, 1);
  online::SetNodeTexture(g, movie, 1, 7, 1);
  GarageStageSetDrawWord(g, At<GarageStageHolder>(StandNow()), 0u);      // GarageStage::SetDrawWord
  subtick::PerFrameLogic_GarageStageStep(g, StandNow(), 0u, 1u);  // GarageStage::Step
  GarageStageCommand(g, At<GarageStageHolder>(StandNow()), kStandCommand);  // GarageStage::Command
  if (!NamedActive(g, movie, kAnimStand)) {
    PlayNamed(g, movie, kAnimStandIntro, 1);
    PlayNamed(g, movie, kAnimStand);
    LoopNamed(movie, kAnimStand);
  }
}

// ---- The page ticks: r3 the screen, r4 the dispatcher.

// Page 7 (OnlineMenu::StartSearch, sub_822632B0): the session's kind (ranked
// or private) and player set, the search started (net state 9), page 4.
void OnlineMenuStartSearch(Guest& g, OnlineMenuScreen* screen) {
  const uint32_t player = Global(kPlayerEntryIndex);
  game::PlayersSignedInSlot(0);  // Players::SignedInSlot (its answer unused here)
  NetSession* session = At<NetSession>(NetSession::kAddress);
  session->status_text = 0;
  const uint32_t kind = Global(Type12Words::kPrivateMatch);
  Global(OnlineWords::kRanked) = kind;
  if (kind == 1) {
    session->flags = session->flags & ~kSessionPrivateFlag;
  } else {
    session->flags = session->flags | kSessionPrivateFlag;
  }
  session->user = player;
  sbx::online::NetStateSet(g, kNetSearching);  // Network::SetState
  screen->unknown_9652 = 0;
  ShowPage(Pages(), 4);
}

// Page 6 (OnlineMenu::StartPrivateRead, sub_82263370): a private session's
// read (Xbox Live: the sessions' search, Network::ReadRankings from rank 1),
// page 3.
void OnlineMenuStartPrivateRead(Guest& g, OnlineMenuScreen* screen) {
  Global(OnlineWords::kRanked) = 0;
  Global(OnlineRequestWords::kBoard) = 1;
  NetSession* session = At<NetSession>(NetSession::kAddress);
  session->flags = session->flags | kSessionPrivateFlag;
  network::ReadRankings(g, 1u, uint64_t(0));  // Network::ReadRankings
  screen->unknown_9652 = 0;
  ShowPage(Pages(), 3);
}

// Page 9 (OnlineMenu::JoinSession, sub_82263C70): the session found joined:
// the wait notice (kind 1), page 5, the session's info from the search's first
// row and the join begun.
void OnlineMenuJoinSession(Guest& g, OnlineMenuScreen* screen, MessageDispatcher* dispatcher) {
  constexpr uint32_t kSessionInfoBytes = 60;
  const uint32_t player = Global(kPlayerEntryIndex);
  game::PlayersSignedInSlot(0);  // Players::SignedInSlot (its answer unused here)
  Global(Type12DialogWords::kDialog10Kind) = 1;
  QueueMessage(dispatcher, kMessageWaitNotice);
  ShowPage(Pages(), 5);
  screen->pages_active = 0;
  screen->unknown_9652 = 0;
  NetSession* session = At<NetSession>(NetSession::kAddress);
  *At<uint8_t>(kSearchJoinByte) = 0;
  session->user = player;
  renderer::Memcpy(g, AddressOf(session->info), uint32_t(At<StatsRows>(Global(kStatsRows))->rows.address),
         kSessionInfoBytes);  // memcpy
  network::BeginSession(g, 0u);  // Network::BeginSession
}

namespace {

// The online layer's request ([0x826B5D58]) has completed.
bool RequestPending() { return Global(OnlineRequestWords::kRequest) == kRequestPending; }
// Xbox Live: XGetOverlappedExtendedError of the request: below 0 a failure.
int32_t RequestError(Guest& g) { return int32_t(threads::SystemOverlappedExtendedError(g, At<OverlappedRecord>(OnlineRequestWords::kRequest))); }

// The wait notice closed and the request's answer (39 or 40) posted.
void PostAnswer(OnlineMenuScreen* screen, MessageDispatcher* dispatcher, uint32_t answer) {
  QueueMessage(dispatcher, kMessageWaitDone);
  QueueMessage(dispatcher, answer);
  screen->unknown_9652 = 1;
}

}  // namespace

// Page 2 (OnlineMenu::WaitForRank, sub_82263D60): the player's rank read; on
// to the search (page 7, ranked) or the private read (page 6), or offline on
// a failure.
void OnlineMenuWaitForRank(Guest& g, OnlineMenuScreen* screen, MessageDispatcher* dispatcher) {
  if (screen->unknown_9652 != 0 || RequestPending()) {
    return;
  }
  if (RequestError(g) < 0) {
    sbx::online::NetStateSet(g, kNetOffline);  // Network::SetState
    PostAnswer(screen, dispatcher, kMessageRequestFailed);
    return;
  }
  LeaderboardReadPlayerRank(g, 0);
  ShowPage(Pages(), Global(Type12Words::kMenuRow) == 0 ? 7 : 6);
  screen->unknown_9652 = 1;
}

// Page 3 (OnlineMenu::WaitForPrivateRead, sub_82263EC8): the read answered
// (offline on a failure).
void OnlineMenuWaitForPrivateRead(Guest& g, OnlineMenuScreen* screen, MessageDispatcher* dispatcher) {
  if (screen->unknown_9652 != 0 || RequestPending()) {
    return;
  }
  uint32_t answer = kMessageRequestOk;
  if (RequestError(g) < 0) {
    sbx::online::NetStateSet(g, kNetOffline);  // Network::SetState
    answer = kMessageRequestFailed;
  }
  PostAnswer(screen, dispatcher, answer);
}

// Page 4 (OnlineMenu::WaitForSearch, sub_82263FD8): the search answered: a
// session found, or none (or a failure).
void OnlineMenuWaitForSearch(Guest& g, OnlineMenuScreen* screen, MessageDispatcher* dispatcher) {
  if (screen->unknown_9652 != 0 || RequestPending()) {
    return;
  }
  uint32_t answer = kMessageRequestFailed;
  if (RequestError(g) >= 0 && At<StatsRows>(Global(kStatsRows))->unknown_0 != 0) {
    answer = kMessageRequestOk;
  }
  PostAnswer(screen, dispatcher, answer);
}

// Page 5 (OnlineMenu::WaitForLobby, sub_822640D0): the messages read; after
// 10 seconds without the service the join fails (offline, the events
// cleared); in the lobby (net state 4096) it has succeeded.
void OnlineMenuWaitForLobby(Guest& g, OnlineMenuScreen* screen, MessageDispatcher* dispatcher) {
  if (screen->unknown_9652 != 0) {
    return;
  }
  network::Receive(g);                        // Network::Receive
  const uint32_t now = game::xapi::TickCount();  // GetTickCount
  if (now - Global(kLastContact) > kServiceTimeout) {
    At<NetSession>(NetSession::kAddress)->status_text = 0;
    sbx::online::NetStateSet(g, kNetOffline);  // Network::SetState
    PostAnswer(screen, dispatcher, kMessageRequestFailed);
    OnlineEventsNote(0);
    for (uint32_t flag : kEventFlags) {
      Global(flag) = 0;
    }
  }
  if (Global(OnlineWords::kNetState) == kNetLobby) {
    PostAnswer(screen, dispatcher, kMessageRequestOk);
  }
}

// Page 0 (OnlineMenu::TopTick, sub_82265AE8): ranked, private, or back (the
// leave question, kind 0). Cancel moves the cursor to back.
void OnlineMenuTopTick(Guest& g, OnlineMenuScreen* screen, MessageDispatcher* dispatcher) {
  constexpr uint32_t kRowBack = 2;
  MenuCursor* cursor = Cursor();
  MenuCursorUpdate(g, cursor);
  if (Cursor()->moved != 0) {
    PlayMenuSound(g, 4);
    StartTransition(Pages(), 2, kNoPage, kPageMenu);
    return;
  }
  if (MenuCursorPressed(g, Cursor(), kMenuAccept)) {
    PlayMenuSound(g, 0);
    const uint32_t row = uint32_t(int32_t(Cursor()->row));
    Global(Type12Words::kPrivateMatch) = row;
    if (row == 0 || row == 1) {
      StartTransition(Pages(), 3, 6, kPageRankedMenu);
      ResetCursor(Cursor(), row == 0 ? kLastRowRanked : kLastRowPrivate);
    } else if (row == kRowBack) {
      Global(Type12DialogWords::kDialog13Kind) = 0;
      QueueMessage(dispatcher, kMessageQuestion);
      OnlineMenuShowTwoButtons(g);
      screen->pages_active = 0;
    }
    return;
  }
  if (MenuCursorPressed(g, Cursor(), kMenuCancel)) {
    PlayMenuSound(g, 2);
    if (uint32_t(int32_t(Cursor()->row)) == kRowBack) {
      return;
    }
    StartTransition(Pages(), 1, kNoPage, kPageMenu);
    MenuCursor* moved = Cursor();
    moved->previous_row = int32_t(moved->row);
    moved->row = int32_t(kRowBack);
  }
}

// Page 1 (OnlineMenu::MatchTick, sub_822639A8): the match menu. Its first
// row (a quick match) and its fifth (ranked only) read the player's rank
// first (page 2, the wait notice kind 0 or 2); rows 1 to 3 leave the menu
// (fade to page 13); cancel back to the first page with the cursor on the
// match kind.
void OnlineMenuMatchTick(Guest& g, OnlineMenuScreen* screen, MessageDispatcher* dispatcher) {
  MenuCursorUpdate(g, Cursor());
  if (MenuCursorPressed(g, Cursor(), kMenuAccept)) {
    PlayMenuSound(g, 0);
    Global(Type12Words::kRematchAsked) = 1;
    Global(Type12Words::kMenuRow) = uint32_t(int32_t(Cursor()->row));
    const uint32_t row = uint32_t(int32_t(Cursor()->row));
    if (row == 0) {
      Global(Type12DialogWords::kDialog10Kind) = 0;
      QueueMessage(dispatcher, kMessageWaitNotice);
      ShowPage(Pages(), 2);
      screen->pages_active = 0;
      screen->unknown_9652 = 0;
      LeaderboardReadAroundPlayer(g, 0);
    } else if (row <= 3) {
      StartTransition(Pages(), kStepHelp, kNoPage, kPageHelp);
    } else if (row == 4) {
      LeaderboardReadAroundPlayer(g, 0);
      Global(Type12DialogWords::kDialog10Kind) = 2;
      QueueMessage(dispatcher, kMessageWaitNotice);
      ShowPage(Pages(), 2);
      screen->pages_active = 0;
      screen->unknown_9652 = 0;
    }
  } else if (MenuCursorPressed(g, Cursor(), kMenuCancel)) {
    PlayMenuSound(g, 2);
    Global(Type12Words::kRematchAsked) = 0;
    StartTransition(Pages(), 4, 1, kPageMenu);
    MenuCursor* cursor = Cursor();
    ResetCursor(cursor, kRowsFirst);
    const int32_t was = cursor->row;
    cursor->row = int32_t(Global(Type12Words::kPrivateMatch));
    cursor->previous_row = was;
  }
  if (Cursor()->moved != 0) {
    PlayMenuSound(g, 4);
    StartTransition(Pages(), 7, kNoPage, kPageRankedMenu);
  }
}

// ---- The transitions (Draw's table, 0 to 10): `started` the pages' word;
// true once the transition has ended.

// 0 (OnlineMenu::Intro, sub_82264288): the first page shown on its row,
// faded in.
bool OnlineMenuIntro(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    TopTexts(g, movie);
    TopHelp(g, movie, uint32_t(int32_t(Cursor()->row)), false);
    ScrollHelp(g, movie);
    const int32_t row = Cursor()->row;
    SetY(movie, 5, 0, RowY(row));
    PlayNamed(g, movie, 89);
    ScreenFadesFadeIn(kFadeInPasses, 0, 0, 0, 0);
    *started = 1;
  }
  return FadeEnded(g, movie);
}

// 1 (OnlineMenu::ToTop, sub_82264440): back to the first page's rows.
bool OnlineMenuToTop(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    FinishNamed(g, movie, kAnimCursorUp);
    FinishNamed(g, movie, kAnimCursorDown);
    for (int32_t i = 0; i < 3; i++) {
      FinishNamed(g, movie, kAnimTopRows + i);
    }
    TopHelp(g, movie, uint32_t(int32_t(Cursor()->row)), true);
    ScrollHelp(g, movie);
    const int32_t row = Cursor()->row;
    SetY(movie, 5, 0, RowY(row));
    if (!NamedActive(g, movie, kAnimTopRowsShown)) {
      PlayAndLoop(g, movie, kAnimTopRowsShown);
    }
    PlayAndLoop(g, movie, kAnimTopRows + Cursor()->row);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// 2 (OnlineMenu::TopRowChange, sub_82264600): the first page's cursor moved:
// a wrap past either end puts it at the row at once, else it slides.
bool OnlineMenuTopRowChange(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    FinishNamed(g, movie, kAnimCursorUp);
    FinishNamed(g, movie, kAnimCursorDown);
    FinishNamed(g, movie, kAnimTopRows + Cursor()->previous_row);
    PlayAndLoop(g, movie, kAnimTopRows + Cursor()->row);
    const MenuCursor* cursor = Cursor();
    if (cursor->moved == -1) {
      if (cursor->previous_row == 2 && cursor->row == 0) {
        SetY(movie, 5, 0, kFirstRowY);
      } else {
        PlayNamed(g, movie, kAnimCursorUp);
      }
    } else if (cursor->moved == 1) {
      if (cursor->previous_row == 0 && cursor->row == 2) {
        SetY(movie, 5, 0, kThirdRowY);
      } else {
        PlayNamed(g, movie, kAnimCursorDown);
      }
    }
    TopHelp(g, movie, uint32_t(int32_t(Cursor()->row)), true);
    ScrollHelp(g, movie);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// 3 (OnlineMenu::ToMatch, sub_822647E8): the match menu shown (faded in
// after a rematch).
bool OnlineMenuToMatch(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    MatchTexts(g, movie);
    online::SetText(g, movie, 2, 0, uint32_t(Cursor()->row + 940));
    ScrollHelp(g, movie);
    online::ShowNode(g, movie, 1, 1);
    FinishNamed(g, movie, int32_t(Global(Type12Words::kPrivateMatch) + kAnimTopRows));
    const int32_t row = Cursor()->row;
    SetY(movie, 6, 0, RowY(row));
    PlayNamed(g, movie, Global(Type12Words::kPrivateMatch) != 0 ? 93 : 90);
    if (Global(Type12Words::kRematchAsked) == 1) {
      ScreenFadesFadeIn(kFadeInPasses, 0, 0, 0, 0);
    }
    *started = 1;
  }
  const bool ended = RunUiMovie(g, movie) == 0;
  if (Global(Type12Words::kRematchAsked) == 1) {
    return FadesDone();
  }
  return ended;
}

// 4 (OnlineMenu::MatchToTop, sub_82264A50): the match menu closed back to
// the first page.
bool OnlineMenuMatchToTop(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    for (int32_t i = 0; i < 5; i++) {
      FinishNamed(g, movie, kAnimMatchRows + i);
    }
    FinishNamed(g, movie, kAnimMatchCursorUp);
    FinishNamed(g, movie, kAnimMatchCursorDown);
    TopTexts(g, movie);
    online::HideNode(g, movie, 1, 1);
    const int32_t row = int32_t(Global(Type12Words::kPrivateMatch));
    SetY(movie, 5, 0, RowY(row));
    PlayNamed(g, movie, Global(Type12Words::kPrivateMatch) != 0 ? 95 : 92);
    *started = 1;
  }
  return RunUiMovie(g, movie) == 0;
}

// 5 (OnlineMenu::ReturnToMatch, sub_82264B90): the match menu shown at once
// on return, faded in.
bool OnlineMenuReturnToMatch(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    MatchTexts(g, movie);
    online::SetText(g, movie, 2, 0, uint32_t(Cursor()->row + 940));
    ScrollHelp(g, movie);
    online::ShowNode(g, movie, 1, 1);
    SetY(movie, 5, 6, kRowHeight);
    const int32_t row = Cursor()->row;
    SetY(movie, 6, 0, RowY(row));
    PlayNamed(g, movie, Global(Type12Words::kPrivateMatch) != 0 ? 94 : 91);
    ScreenFadesFadeIn(kFadeInPasses, 0, 0, 0, 0);
    *started = 1;
  }
  return FadeEnded(g, movie);
}

// 6 (OnlineMenu::ShowMatchRows, sub_82264DF0): the match menu's rows looped.
bool OnlineMenuShowMatchRows(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    if (!NamedActive(g, movie, kAnimTopRowsShown)) {
      PlayAndLoop(g, movie, kAnimTopRowsShown);
    }
    PlayAndLoop(g, movie, kAnimMatchRows + Cursor()->row);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// 7 (OnlineMenu::MatchRowChange, sub_82264EC0): the match menu's cursor
// moved (its rows: four, five when ranked).
bool OnlineMenuMatchRowChange(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  const int32_t rows = Global(Type12Words::kPrivateMatch) == 0 ? 5 : 4;
  if (*started == 0) {
    FinishNamed(g, movie, kAnimMatchCursorUp);
    FinishNamed(g, movie, kAnimMatchCursorDown);
    FinishNamed(g, movie, kAnimMatchRows + Cursor()->previous_row);
    PlayAndLoop(g, movie, kAnimMatchRows + Cursor()->row);
    const MenuCursor* cursor = Cursor();
    if (cursor->moved == -1) {
      if (rows - 1 == cursor->previous_row && cursor->row == 0) {
        SetY(movie, 6, 0, kFirstRowY);
      } else {
        PlayNamed(g, movie, kAnimMatchCursorUp);
      }
    } else if (cursor->moved == 1) {
      const int32_t row = cursor->row;
      if (cursor->previous_row == 0 && rows - 1 == row) {
        SetY(movie, 6, 0, RowY(row));
      } else {
        PlayNamed(g, movie, kAnimMatchCursorDown);
      }
    }
    online::SetText(g, movie, 2, 0, uint32_t(Cursor()->row + 940));
    ScrollHelp(g, movie);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// 8 (OnlineMenu::ShowThirdButton, sub_822650B8)
bool OnlineMenuShowThirdButton(Guest& g, u32_be*) {
  UiMovie* movie = Movie();
  online::ShowNode(g, movie, 1, 2);
  online::SetNodeTexture(g, movie, 1, 8, 2);
  online::SetNodeTexture(g, movie, 1, 9, 8);
  RunUiMovie(g, movie);
  return true;
}

// 9 (OnlineMenu::HideThirdButton, sub_82265140)
bool OnlineMenuHideThirdButton(Guest& g, u32_be*) {
  UiMovie* movie = Movie();
  online::HideNode(g, movie, 1, 2);
  RunUiMovie(g, movie);
  return true;
}

// 10 (OnlineMenu::FadeOut, sub_822651A0)
bool OnlineMenuFadeOut(Guest& g, u32_be* started) {
  UiMovie* movie = Movie();
  if (*started == 0) {
    ScreenFadesFadeOut(kFadeOutPasses, 0, 0, 0, 0);
    *started = 1;
  }
  return FadeEnded(g, movie);
}

// OnlineMenu::Create (sub_82263408): the pages and the menu's cursor.
void OnlineMenuCreate(Guest& g, OnlineMenuScreen* screen) {
  screen->base.movie_loaded = 0;
  Global(kOnlineMenuPages) = AllocPages(g, sizeof(ScreenPages));
  Global(kOnlineMenuCursor) = AllocPages(g, sizeof(MenuCursor));
  ScreenPages* pages = Pages();
  pages->next = 0;
  pages->page = kPageMenu;
  pages->unknown_8 = 0;
  pages->unknown_20 = -1;
  pages->pending = kNoPage;
  pages->unknown_24 = 0;
  ResetCursor(Cursor(), kRowsFirst);
  Global(Type12Words::kRematchAsked) = 0;
  screen->car_pending = 0;
  screen->base.machine.state = screen->base.open_at_start != 0 ? kStateOpen : kStateDormant;
}

// OnlineMenu::Destroy (sub_822634F0)
void OnlineMenuDestroy(Guest& g, OnlineMenuScreen* screen) {
  if (screen->base.unknown_9624 == 1) {
    screen->base.machine.state = kStateLeaveA;
  } else if (screen->base.unknown_9632 == 1) {
    screen->base.machine.state = kStateLeaveB;
  }
  FreePages(g, Global(kOnlineMenuPages));
  FreePages(g, Global(kOnlineMenuCursor));
  Global(kOnlineMenuPages) = 0;
  Global(kOnlineMenuCursor) = 0;
}

// OnlineMenu::WaitForMovie (sub_82263580)
void OnlineMenuWaitForMovie(OnlineMenuScreen* screen) {
  online::WaitForMovie(&screen->base, kMovie);
}

// OnlineMenu::Open (sub_822635D8, the dormant state's message 12)
void OnlineMenuOpen(OnlineMenuScreen* screen) {
  if (screen->base.movie_loaded == 0) {
    screen->base.machine.state = kStateOpen;
    return;
  }
  ShowPage(Pages(), kPageMenu);
  screen->base.machine.state = kStateStart;
}

// OnlineMenu::FinishMovie (sub_82263628, message 26)
void OnlineMenuFinishMovie(Guest& g) { UiMovieFinishAll(g, FindMovie(kMovie)); }

// OnlineMenu::Closed (sub_82263668, state 8's message 3): where the menu's
// row leads. Rows past 4 post the word the original reads from below its
// stack pointer (`leftover`).
void OnlineMenuClosed(OnlineMenuScreen* screen, MessageDispatcher* dispatcher, uint32_t leftover) {
  uint32_t message;
  if (screen->base.unknown_9632 == 1) {
    message = kMessageBack;
  } else if (screen->leaving == 1) {
    *At<u32_be>(GarageStage() + kStageBack) = 1;
    Global(kTitleReturn) = 1;
    message = kMessageToTitle;
  } else {
    const uint32_t row = uint32_t(Cursor()->row);
    if (row < 3) {
      message = kMessageBack;
    } else if (row == 3) {
      *At<u32_be>(GarageStage() + kStageBack) = 0;
      message = kMessageToRoom;
    } else if (row < 5) {
      message = kMessageHost;
    } else {
      message = leftover;
    }
  }
  QueueMessage(dispatcher, message);
  screen->base.machine.state = kStateDormant;
}

// OnlineMenu::Leave (sub_82263740): the movie finished and deleted.
void OnlineMenuLeave(Guest& g, OnlineMenuScreen* screen, MessageDispatcher* dispatcher) {
  online::LeaveScreen(g, &screen->base, kMovie, dispatcher, kMessageClose);
}

// OnlineMenu::Answer (sub_82265820, message 38): a dialog's yes, by page.
void OnlineMenuAnswer(Guest& g, OnlineMenuScreen* screen) {
  ScreenPages* pages = Pages();
  if (screen->base.unknown_9624 == 1 || screen->base.unknown_9632 == 1 ||
      screen->base.unknown_9628 == 1 || screen->base.unknown_9636 == 1) {
    // Left while on a submenu page (10 to 12): back to the ranked menu.
    if (uint32_t(pages->page - 10) > 2) {
      return;
    }
    screen->pages_active = 1;
    screen->unknown_9652 = 0;
    StartTransition(Pages(), kStepRankedBack, kNoPage, kPageRankedMenu);
    ResetCursor(Cursor(), MenuLastRow());
    return;
  }
  const int32_t page = pages->page;
  if (screen->accept_open == 1) {
    if (page == kPageMenu) {
      StartTransition(pages, kStepHelp, kNoPage, kPageHelp);
      screen->leaving = 1;
    } else if (page == 3 || page == 5) {
      StartTransition(pages, kStepHelp, kNoPage, kPageHelp);
    } else if (page == 4) {
      StartTransition(pages, 8, kNoPage, 8);
    } else if (page == kPageLeaderboard) {
      StartTransition(pages, 9, kNoPage, 9);
    } else if (uint32_t(page - 10) <= 2) {
      StartTransition(pages, kStepRankedBack, kNoPage, kPageRankedMenu);
    }
  } else {
    if (page == kPageMenu) {
      OnlineMenuShowOneButton(g);
    } else if (page <= 1) {
      // Nothing.
    } else if (page <= 3) {
      ShowPage(pages, 10);
    } else if (page == 4) {
      ShowPage(pages, 11);
    } else if (page == 5) {
      ShowPage(pages, 12);
    } else if (page == kPageLeaderboard) {
      StartTransition(pages, kStepRankedBack, kNoPage, kPageRankedMenu);
    }
  }
  screen->pages_active = 1;
  screen->unknown_9652 = 0;
}

// OnlineMenu::Start (sub_82265650): the stand's car model asked for, the
// menu set up, and the first transition (the menu, or back to the session
// page after a rematch).
void OnlineMenuStart(Guest& g, OnlineMenuScreen* screen) {
  const uint32_t stand_holder = Global(kStandHolder);
  if (*At<u32_be>(Global(Global(stand_holder)) + 16) == 0) {
    const uint32_t model = CarModelBlock(uint32_t(*At<u32_be>(GarageStage() + kStageCarModel)));  // CarModels::IdOf
    GarageStageMakeModel(g, At<GarageStageHolder>(uint32_t(Global(Global(kStandHolder)))), model, 1u);  // Stand::LoadModel
  }
  screen->car_pending = 1;
  OnlineMenuSetUpMovie(g);
  screen->pages_active = 1;
  screen->leaving = 0;
  screen->base.unknown_9624 = 0;
  screen->base.unknown_9628 = 0;
  screen->base.unknown_9632 = 0;
  screen->unknown_9652 = 0;
  screen->base.unknown_9636 = 0;
  const uint32_t rematch = Global(Type12Words::kRematchAsked);
  if (rematch == 0) {
    StartTransition(Pages(), kStepIntro, 1, kPageMenu);
    ResetCursor(Cursor(), kRowsFirst);
  } else if (rematch == 1) {
    MenuCursor* cursor = Cursor();
    ResetCursor(cursor, MenuLastRow());
    const int32_t was = Cursor()->row;
    Cursor()->row = int32_t(Global(Type12Words::kMenuRow));
    Cursor()->previous_row = was;
    StartTransition(Pages(), kStepReturn, 6, kPageRankedMenu);
  }
}

// OnlineMenu::Tick (sub_82266038, the run state's message 1): the page's
// tick, or a dialog or the leaderboards opened.
void OnlineMenuTick(Guest& g, OnlineMenuScreen* screen, MessageDispatcher* dispatcher) {
  if (screen->base.unknown_9624 == 1) {
    return;
  }
  const int32_t page = Pages()->page;
  if (screen->pages_active == 1) {
    uint32_t dialog = 0;
    uint32_t message = kMessageDialog;
    if (page == 13) {
      QueueMessage(dispatcher, kMessageHelpDone);
      return;
    } else if (page == 12) {
      dialog = 1;
    } else if (page == 10 || page == 11) {
      dialog = 0;
    } else if (page == kPageLeaderboard) {
      Global(kLeaderboardStep) = 0;
      message = kMessageLeaderboard;
    } else {
      switch (uint32_t(page)) {
        case 0:
          OnlineMenuTopTick(g, screen, dispatcher);
          break;
        case 1:
          OnlineMenuMatchTick(g, screen, dispatcher);
          break;
        case 9:
          OnlineMenuJoinSession(g, screen, dispatcher);
          break;
        default:
          break;
      }
      return;
    }
    if (message == kMessageDialog) {
      Global(kSessionDialog) = dialog;
    }
    QueueMessage(dispatcher, message);
    screen->pages_active = 0;
    return;
  }
  switch (page) {
    case 2:
      OnlineMenuWaitForRank(g, screen, dispatcher);
      break;
    case 3:
      OnlineMenuWaitForPrivateRead(g, screen, dispatcher);
      break;
    case 4:
      OnlineMenuWaitForSearch(g, screen, dispatcher);
      break;
    case 5:
      OnlineMenuWaitForLobby(g, screen, dispatcher);
      break;
    case 6:
      OnlineMenuStartPrivateRead(g, screen);
      break;
    case 7:
      OnlineMenuStartSearch(g, screen);
      break;
    default:
      break;
  }
}

// OnlineMenu::Draw (sub_822653C8, the run state's message 0): the running
// transition (steps 0 to 10) to its end, else the movie run; then
// the stand: the player's car placed once its model is in, else the stand
// run; the help's animation moved on once the stand is idle.
void OnlineMenuDraw(Guest& g, OnlineMenuScreen* screen) {
  constexpr uint32_t kFrame = 4064;
  constexpr uint32_t kCarAt = 96;
  // The transitions, in Draw's table's order (.rdata 0x820114F8).
  static constexpr TransitionStep kSteps[] = {
      OnlineMenuIntro,           OnlineMenuToTop,       OnlineMenuTopRowChange, OnlineMenuToMatch,
      OnlineMenuMatchToTop,      OnlineMenuReturnToMatch, OnlineMenuShowMatchRows,
      OnlineMenuMatchRowChange,  OnlineMenuShowThirdButton, OnlineMenuHideThirdButton,
      OnlineMenuFadeOut};
  StackFrame frame(g.ctx, kFrame);
  UiMovie* movie = FindMovie(kMovie);
  ScreenPages* pages = Pages();
  const int32_t transition = pages->pending;
  if (transition == kNoPage) {
    if (pages->page != kPageHelp) {
      RunUiMovie(g, movie);
    }
  } else if (uint32_t(transition) > 10) {
    FinishTransition(pages);
  } else if (kSteps[transition](g, &pages->unknown_24)) {
    FinishTransition(Pages());
  }
  const uint32_t stand = Stand();
  bool placed = false;
  if (screen->car_pending == 1) {
    const uint32_t model = CarModelBlock(uint32_t(*At<u32_be>(GarageStage() + kStageCarModel)));  // CarModels::IdOf
    if (GarageStageReloadModel(g, At<GarageStageHolder>(stand), model) == 1) {  // Stand::ModelLoaded
      Car* car = At<Car>(frame.Local(kCarAt));
      race_setup::InitCar(g, car);
      renderer::Memcpy(g, AddressOf(car), GarageStage() + kStageCar, kCarBytes);  // memcpy
      car->unknown_3888 = car->unknown_3888 | kCarShownFlag;
      RefreshCar(g, *car);
      GarageStageSetDrawWord(g, At<GarageStageHolder>(stand), 1u);                            // Stand::SetLights
      GarageStageSetPlates(At<GarageStageHolder>(stand), uint32_t(Global(kPlates)));     // Stand::SetPlates
      const int32_t model_id = int16_t(*At<guest::be<uint16_t>>(GarageStage() + kStageCar));
      GarageStageSetCar(g, At<GarageStageHolder>(stand), AddressOf(car), model_id);  // Stand::ShowCar
      screen->car_pending = 0;
      placed = true;
    }
  }
  if (!placed) {
    subtick::PerFrameLogic_GarageStageStep(g, stand, 0u, 1u);  // Stand::Run
  }
  if (screen->car_pending == 0 && GarageStageIsBusy(g, At<GarageStageHolder>(uint32_t(Stand()))) == 0 &&  // Stand::Busy
      UiMovieIsNamedActive(movie, 85) == 1) {  // UiMovie::IsNamedActive
    UiMovieFinishNamed(g, movie, 85);
    PlayNamed(g, movie, 87);
  }
}

}  // namespace game

using game::MessageDispatcher;
using game::OnlineMenuScreen;
using guest::At;

namespace {
OnlineMenuScreen* MenuAt(uint32_t address) { return At<OnlineMenuScreen>(address); }
}  // namespace

extern "C" GUEST_FUNC(sub_82263280) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82263280)
  game::UiMoviesOpen(g, game::kOnlineMenuMovie, game::kOnlineMenuAsset);
}

extern "C" GUEST_FUNC(sub_82263408) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82263408)
  game::OnlineMenuCreate(g, MenuAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822634F0) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_822634F0)
  game::OnlineMenuDestroy(g, MenuAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82263580) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82263580)
  game::OnlineMenuWaitForMovie(MenuAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_822635D8) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_822635D8)
  game::OnlineMenuOpen(MenuAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82263628) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82263628)
  game::OnlineMenuFinishMovie(g);
}

extern "C" GUEST_FUNC(sub_82263668) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82263668)
  // The word below the stack pointer the original posts for rows past 4.
  const uint32_t leftover = *At<guest::u32_be>(ctx.r1.u32 - 16);
  game::OnlineMenuClosed(MenuAt(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32), leftover);
}

extern "C" GUEST_FUNC(sub_82263740) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82263740)
  game::OnlineMenuLeave(g, MenuAt(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82265820) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82265820)
  game::OnlineMenuAnswer(g, MenuAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82265650) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82265650)
  game::OnlineMenuStart(g, MenuAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82266038) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82266038)
  game::OnlineMenuTick(g, MenuAt(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_822653C8) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_822653C8)
  game::OnlineMenuDraw(g, MenuAt(ctx.r3.u32));
}

// ---- The pages' ticks (r3 the screen, r4 the dispatcher) and transitions
// (r4 the started word; r3 1 once ended).

using game::OnlineMenuScreen;
using guest::u32_be;

namespace {
MessageDispatcher* DispatcherAt(uint32_t address) { return At<MessageDispatcher>(address); }
}  // namespace

extern "C" GUEST_FUNC(sub_82263800) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82263800)
  game::OnlineMenuSetUpMovie(g);
}

extern "C" GUEST_FUNC(sub_82265250) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82265250)
  game::OnlineMenuShowTwoButtons(g);
}

extern "C" GUEST_FUNC(sub_82265320) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82265320)
  game::OnlineMenuShowOneButton(g);
}

extern "C" GUEST_FUNC(sub_822632B0) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_822632B0)
  game::OnlineMenuStartSearch(g, MenuAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82263370) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82263370)
  game::OnlineMenuStartPrivateRead(g, MenuAt(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82263C70) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82263C70)
  game::OnlineMenuJoinSession(g, MenuAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82263D60) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82263D60)
  game::OnlineMenuWaitForRank(g, MenuAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82263EC8) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82263EC8)
  game::OnlineMenuWaitForPrivateRead(g, MenuAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82263FD8) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82263FD8)
  game::OnlineMenuWaitForSearch(g, MenuAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_822640D0) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_822640D0)
  game::OnlineMenuWaitForLobby(g, MenuAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82265AE8) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82265AE8)
  game::OnlineMenuTopTick(g, MenuAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_822639A8) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_822639A8)
  game::OnlineMenuMatchTick(g, MenuAt(ctx.r3.u32), DispatcherAt(ctx.r4.u32));
}

#define SBX_ONLINE_MENU_STEP(name, step)                          \
  extern "C" GUEST_FUNC(name) {                                   \
    SBX_ONLINE_SCREENS_FALLBACK(name)                             \
    ctx.r3.u64 = step(g, At<u32_be>(ctx.r4.u32)) ? 1 : 0;         \
  }
SBX_ONLINE_MENU_STEP(sub_82264288, game::OnlineMenuIntro)
SBX_ONLINE_MENU_STEP(sub_82264440, game::OnlineMenuToTop)
SBX_ONLINE_MENU_STEP(sub_82264600, game::OnlineMenuTopRowChange)
SBX_ONLINE_MENU_STEP(sub_822647E8, game::OnlineMenuToMatch)
SBX_ONLINE_MENU_STEP(sub_82264A50, game::OnlineMenuMatchToTop)
SBX_ONLINE_MENU_STEP(sub_82264B90, game::OnlineMenuReturnToMatch)
SBX_ONLINE_MENU_STEP(sub_82264DF0, game::OnlineMenuShowMatchRows)
SBX_ONLINE_MENU_STEP(sub_82264EC0, game::OnlineMenuMatchRowChange)
SBX_ONLINE_MENU_STEP(sub_822650B8, game::OnlineMenuShowThirdButton)
SBX_ONLINE_MENU_STEP(sub_82265140, game::OnlineMenuHideThirdButton)
SBX_ONLINE_MENU_STEP(sub_822651A0, game::OnlineMenuFadeOut)
#undef SBX_ONLINE_MENU_STEP
