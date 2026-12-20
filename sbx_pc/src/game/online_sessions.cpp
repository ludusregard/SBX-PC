// The online session list (Type12Screen8, UI movie 42): the sessions a
// search found, eight rows a page with each host's name, points, average,
// wins, races and region, the player's own stats, and the scroll by pages.

#include "game/online_screens.h"

#include "game/front_end_movies.h"
#include "game/game_modes.h"
#include "game/mode_tick.h"
#include "game/race_screens.h"
#include "game/system_library.h"
#include "game/threads.h"
#include "game/tuning_pages.h"
#include "game/type12_screens.h"
#include "game/ui_movie_draw.h"
#include "game/ui_movie_nodes.h"
#include "game/ui_movie_text.h"
#include "game/ui_movies.h"
#include "game/xapi.h"
#include "online/sockets.h"

namespace game {
namespace {

using namespace online;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::StackFrame;

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }

constexpr uint32_t kMovie = kSessionListMovie;

ScreenPages* Pages() { return At<ScreenPages>(Global(kSessionListPages)); }
MenuCursor* Cursor() { return At<MenuCursor>(Global(kSessionListCursor)); }
LeaderboardResults* Results() { return At<LeaderboardRead>(Global(kSessionSearch))->results.get(); }
LeaderboardRow* Row(int32_t index) {
  return guest::Element<LeaderboardRow>(Results()->rows.address, uint32_t(index));
}
// The host stats' columns.
constexpr int kWinsColumn = 0;
constexpr int kRacesColumn = 1;
constexpr int kRegionColumn = 2;

// .rdata: the fades' passes and the help's scroll speed.
constexpr int32_t kFadeInPasses = 5;    // 0x82001BE4
constexpr int32_t kFadeOutPasses = 15;  // 0x82001BE8
constexpr double kHelpScrollSpeed = 1.0;  // 0x82000A20

// Rows a page shows, and the most points, wins and races shown.
constexpr int32_t kRowsShown = 8;
constexpr int32_t kCursorRows = 7;
constexpr uint32_t kMaxPoints = 9999999;
constexpr uint32_t kMaxCount = 9999;

// Strings: "%d" and the wins' format.
constexpr uint32_t kNumber = 8;
constexpr uint32_t kWinsNumber = 326;
// .rdata, 8-bit: the stats' placeholders without a ranked record.
constexpr uint32_t kNoRaces = 0x82011480;      // "-"
constexpr uint32_t kNoPoints = 0x82011478;     // "-------"
constexpr uint32_t kNoAverage = 0x82011470;    // "----"
constexpr uint32_t kNoWins = 0x82011468;       // "----/"

// Other screens' words.
constexpr uint32_t kRankedShown = 0x8280F128;  // The lobby shows the ranked layout.
constexpr uint32_t kLastAverage = 0x8280F12C;
constexpr uint32_t kLobbyStep = 0x8280F1E4;
constexpr uint32_t kSessionDialog = 0x8280F1B8;
constexpr uint32_t kLocalRegion = 0x826B6D50;
// The search's overlapped request: its status 997 while it's pending.
constexpr uint32_t kSearchRequest = 0x826B5D58;
constexpr uint32_t kRequestPending = 997;
// The signed-in players' wins (a word each, after their race counts).
constexpr uint32_t kUserWins = OnlineWords::kUsers + 364;

// Messages.
constexpr uint32_t kMessageSearch = 16;
constexpr uint32_t kMessageDialog = 18;
constexpr uint32_t kMessageBack = 28;
constexpr uint32_t kMessageSearchDone = 37;
constexpr uint32_t kMessageSearchFound = 39;
constexpr uint32_t kMessageSearchFailed = 40;

// The pages.
constexpr int32_t kPageMenu = 0;
constexpr int32_t kPageSearching = 1;
constexpr int32_t kPageSearchEnd = 2;
constexpr int32_t kPageError = 4;
constexpr int32_t kPageLeave = 5;
// The transitions (Draw's table).
constexpr int32_t kStepIntro = 0;
constexpr int32_t kStepScroll = 1;
constexpr int32_t kStepRowChange = 2;
constexpr int32_t kStepClose = 3;

// The menu sounds.
constexpr uint32_t kSoundAccept = 0;
constexpr uint32_t kSoundCancel = 2;
constexpr uint32_t kSoundMove = 4;

// The menu's actions besides the cursor's.
constexpr uint32_t kActionProfileCard = 160;
constexpr uint32_t kActionSort = 157;

// The row's numbers: the arguments as the game hands them (64-bit words; a
// value past the most shown is the most).
uint64_t ClampLow(uint64_t value, uint32_t most) { return uint32_t(value) > most ? most : value; }

// The highlighted session's index on the page (the cursor's row less its
// first row shown, when the page scrolls), as the game hands it on.
uint64_t ShownOffset(const SessionListScreen* screen) {
  if (screen->count <= kCursorRows) {
    return 0;
  }
  const MenuCursor* cursor = Cursor();
  return uint64_t(uint32_t(cursor->row)) - uint64_t(uint32_t(cursor->unknown_48));
}

// The rows' highlight at the cursor (the scroll's when the page scrolls).
int32_t HighlightRow(const MenuCursor* cursor, bool scrolls) {
  return scrolls ? int32_t(cursor->unknown_48) : int32_t(cursor->row);
}

// SessionList::FillRows (sub_8225F120): the eight rows from session
// `first` (the last row the one before it unless `wraps`).
void FillRows(Guest& g, SessionListScreen* screen, uint64_t first, uint32_t wraps) {
  constexpr int32_t kRowsScene = 8;
  UiMovie* movie = FindMovie(kMovie);
  for (int32_t i = 0; i < kRowsShown; i++) {
    const int32_t row_node = i + 1;
    MovieGroup* group = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, kRowsScene, row_node));
    uint64_t entry = uint64_t(int64_t(i)) + first;
    if (i == kRowsShown - 1 && wraps == 0) {
      entry = first - 1;
    }
    if (int32_t(screen->count) <= int32_t(uint32_t(entry))) {
      HideNode(g, movie, kRowsScene, row_node);
      continue;
    }
    LeaderboardRow* row = Row(int32_t(uint32_t(entry)));
    LeaderboardColumns* stats = row->columns;
    const uint64_t points = row->rating;
    uint64_t races = stats->column[kRacesColumn].value;
    const uint64_t shown_points = ClampLow(points, kMaxPoints);
    const uint64_t average =
        uint32_t(races) != 0 ? uint64_t(uint32_t(points) / uint32_t(races)) : 0;
    const int64_t wins = int64_t(uint64_t(stats->column[kWinsColumn].value));
    const int64_t shown_wins = int64_t(int32_t(uint32_t(wins > int64_t(kMaxCount) ? kMaxCount : wins)));
    races = ClampLow(races, kMaxCount);
    const uint32_t region = Row(int32_t(uint32_t(entry)))->columns->column[kRegionColumn].Word();
    ShowNode(g, movie, kRowsScene, row_node);
    const uint64_t number = uint64_t(uint32_t(screen->first)) + entry + 1;
    UiMovieSetNodeText(g, movie, Child(group, 0), kNumber, number);
    UiMovieSetNodeCharText(g, movie, Child(group, 1),
           AddressOf(Row(int32_t(uint32_t(entry)))->name));  // UiMovie::SetNodeCharText
    UiMovieSetNodeText(g, movie, Child(group, 6), kNumber, shown_points);
    UiMovieSetNodeText(g, movie, Child(group, 7), kNumber, average);
    UiMovieSetNodeText(g, movie, Child(group, 8), kWinsNumber, uint64_t(shown_wins));
    UiMovieSetNodeText(g, movie, Child(group, 9), kNumber, races);
    MovieGroup* row_group = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, kRowsScene, row_node));
    MovieGroup* flag = reinterpret_cast<MovieGroup*>(Child(row_group, 2));
    const uint32_t texture = LeaderboardCarLogo(region);  // Region::FlagTexture
    reinterpret_cast<MoviePicture*>(Child(flag, 0))->texture_entry = texture;
  }
}

// SessionList::SetPlayerStats (sub_8225F368): the player's own name, region
// and ranked record (placeholders without one).
void SetPlayerStats(Guest& g) {
  constexpr int32_t kScene = 18;
  constexpr uint32_t kFrame = 416;
  constexpr uint32_t kNameAt = 96;
  StackFrame frame(g.ctx, kFrame);
  UiMovie* movie = FindMovie(kMovie);
  const uint32_t slot = uint32_t(game::PlayersSignedInSlot(0));  // Players::SignedInSlot
  const int32_t ranked = int32_t(Global(kRankedShown));
  if (ranked > 0) {
    const uint32_t total = Global(OnlineWords::kUserTotals + slot * 4);
    const uint32_t average = Global(kLastAverage);
    const uint32_t wins = Global(kUserWins + slot * 4);
    const uint32_t races = Global(OnlineWords::kUserRaces + slot * 4);
    // The first one gets the ranked word as its number, as the game hands it.
    SetTextWith(g, movie, kScene, 0, kNumber, uint32_t(ranked));
    SetTextWith(g, movie, kScene, 6, kNumber, total > kMaxPoints ? kMaxPoints : total);
    SetTextWith(g, movie, kScene, 7, kNumber, average);
    SetTextWith(g, movie, kScene, 8, kWinsNumber, wins > kMaxCount ? kMaxCount : wins);
    SetTextWith(g, movie, kScene, 9, kNumber, races > kMaxCount ? kMaxCount : races);
  } else {
    SetCharText(g, movie, kScene, 0, kNoRaces);
    SetCharText(g, movie, kScene, 6, kNoPoints);
    SetCharText(g, movie, kScene, 7, kNoAverage);
    SetCharText(g, movie, kScene, 8, kNoWins);
    SetCharText(g, movie, kScene, 9, kNoAverage);
  }
  // The profile name made 8-bit (WideCharToMultiByte).
  const uint32_t name = OnlineWords::kUsers + 14 + slot * 32;
  game::xapi::WideCharToMultiByte(g, 0u, name, -1, frame.Local(kNameAt), 256u, nullptr);
  SetCharText(g, movie, kScene, 1, frame.Local(kNameAt));
  MovieGroup* flag = reinterpret_cast<MovieGroup*>(UiMovieFindNode(movie, kScene, 2));
  const uint32_t texture = LeaderboardCarLogo(uint32_t(Global(kLocalRegion)));  // Region::FlagTexture
  reinterpret_cast<MoviePicture*>(Child(flag, 0))->texture_entry = texture;
}

// The scroll arrows: up hidden on the first page's top, down on the last
// page's bottom.
void ShowScrollArrows(Guest& g, UiMovie* movie, const SessionListScreen* screen) {
  const MenuCursor* cursor = Cursor();
  if (int32_t(cursor->row - int32_t(cursor->unknown_48)) == 0 && screen->first == 0) {
    HideNode(g, movie, -1, 16);
  } else {
    ShowNode(g, movie, -1, 16);
  }
  cursor = Cursor();
  if (screen->count - 7 == int32_t(cursor->row - int32_t(cursor->unknown_48)) &&
      screen->total == screen->first + screen->count) {
    HideNode(g, movie, -1, 17);
  } else {
    ShowNode(g, movie, -1, 17);
  }
}

// SessionList::Intro (sub_8225FE28): the rows, stats and help shown and the
// intro played; done once the fades have.
bool Intro(Guest& g, SessionListScreen* screen, u32_be* started) {
  constexpr uint32_t kHelp = 960;
  constexpr uint32_t kScrollDelay = 300;
  UiMovie* movie = FindMovie(kMovie);
  if (*started == 0) {
    FillRows(g, screen, uint32_t(Cursor()->row), 1);
    SetPlayerStats(g);
    SetText(g, movie, 2, 0, kHelp);
    UiMovieSetTextScroll(g, movie, 2, 0, kScrollDelay,
                         float(kHelpScrollSpeed));  // UiMovie::SetTextScrollTiming
    UiMovieScrollText(g, movie, 2, 0, 1u);            // UiMovie::SetTextScroll
    PlayLooping(g, movie, 38);
    PlayLooping(g, movie, 39);
    PlayLooping(g, movie, 0);
    PlayNamed(g, movie, 37);
    ScreenFadesFadeIn(kFadeInPasses, 0, 0, 0, 0);
    if (screen->total > 7) {
      ShowNode(g, movie, -1, 6);
    } else {
      HideNode(g, movie, -1, 6);
    }
    *started = 1;
  }
  RunUiMovie(g, movie);
  return FadesDone();
}

// SessionList::ShowPageRows (sub_8225FFE0): a new page's rows and highlight.
bool ShowPageRows(Guest& g, SessionListScreen* screen, u32_be* started) {
  UiMovie* movie = FindMovie(kMovie);
  if (*started == 0) {
    for (int32_t i = 0; i < 7; i++) {
      UiMovieFinishNamed(g, movie, 23 + i);
    }
    FillRows(g, screen, ShownOffset(screen), 1);
    const bool few = screen->total < 7;
    PlayNamed(g, movie, HighlightRow(Cursor(), !few) + 23);
    LoopNamed(movie, HighlightRow(Cursor(), !few) + 23);
    ShowScrollArrows(g, movie, screen);
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// SessionList::MoveRow (sub_82260188): the highlight moved; on a scrolling
// page, the rows moved by one at its ends.
bool MoveRow(Guest& g, SessionListScreen* screen, u32_be* started) {
  UiMovie* movie = FindMovie(kMovie);
  if (*started == 0) {
    UiMovieFinishNamed(g, movie, 31);
    UiMovieFinishNamed(g, movie, 30);
    if (screen->count <= kCursorRows) {
      UiMovieFinishNamed(g, movie, Cursor()->previous_row + 23);
      PlayLooping(g, movie, Cursor()->row + 23);
      FillRows(g, screen, 0, 1);
    } else {
      UiMovieFinishNamed(g, movie, Cursor()->unknown_52 + 23);
      PlayLooping(g, movie, Cursor()->unknown_48 + 23);
      uint32_t wraps = 1;
      const MenuCursor* cursor = Cursor();
      if (cursor->unknown_52 == cursor->unknown_48) {
        if (cursor->moved == -1) {
          PlayNamed(g, movie, 30);
        } else if (cursor->moved == 1) {
          wraps = 0;
          PlayNamed(g, movie, 31);
        }
      }
      FillRows(g, screen, ShownOffset(screen), wraps);
      ShowScrollArrows(g, movie, screen);
    }
    *started = 1;
  }
  RunUiMovie(g, movie);
  return true;
}

// SessionList::Close (sub_8225F070): the fade out; done once the fades are.
bool Close(Guest& g, u32_be* started) {
  return FadeOutStep(g, started, kMovie, kFadeOutPasses);
}

// The cursor for the page's rows: a list scrolling seven rows when there
// are more.
void SetUpCursor(MenuCursor* cursor, int32_t count, int32_t last_row_when_few) {
  if (count > kCursorRows) {
    cursor->last_row = count - 1;
    cursor->unknown_44 = 0;
    cursor->unknown_56 = 0;
    cursor->unknown_60 = kCursorRows;
  } else {
    cursor->last_row = last_row_when_few;
    cursor->wrapped = 0;
    cursor->unknown_48 = 0;
    cursor->unknown_52 = 0;
    cursor->shoulders_step_rows = 0;
  }
  cursor->left_right_step_rows = 0;
  cursor->up_down_locked = 0;
  cursor->player = 0;
  cursor->side = 0;
  cursor->moved = 0;
  cursor->previous_row = 0;
  cursor->row = 0;
  cursor->wraps = 0;
  cursor->first_row = 0;
}

// SessionList::Search (sub_8225F580): a new search (for the page asked) and
// the searching page.
void Search(Guest& g, SessionListScreen* screen, MessageDispatcher* dispatcher) {
  LeaderboardReadAroundPlayer(g, 0u);  // Sessions::Search
  Global(kLobbyStep) = 6;
  QueueMessage(dispatcher, kMessageSearch);
  ShowPage(Pages(), kPageSearching);
  screen->menu_active = 0;
}

// SessionList::MenuTick (sub_8225F9A0): the rows, the page scroll at the
// list's ends, back, the host's profile card and the search options.
void MenuTick(Guest& g, SessionListScreen* screen, MessageDispatcher* dispatcher) {
  constexpr uint32_t kLastPageRow = 99;
  constexpr int32_t kPageSize = 100;
  MenuCursor* cursor = Cursor();
  if (Fired(g, kMenuUp) || Fired(g, kMenuUpAlternate)) {
    cursor = Cursor();
    if (cursor->row == 0 && screen->first > 0) {
      PlayMenuSound(g, kSoundMove);
      screen->wanted = screen->first + Cursor()->row - 1;
      Search(g, screen, dispatcher);
      return;
    }
  } else if (Fired(g, kMenuDown) || Fired(g, kMenuDownAlternate)) {
    cursor = Cursor();
    if (uint32_t(cursor->row) == kLastPageRow && screen->total > screen->first + kPageSize) {
      PlayMenuSound(g, kSoundMove);
      screen->wanted = screen->first + Cursor()->row + 1;
      Search(g, screen, dispatcher);
      return;
    }
  }
  cursor = Cursor();
  if (screen->count <= kCursorRows) {
    MenuCursorUpdate(g, cursor);
  } else {
    MenuStepList(g, cursor);
  }
  if (MenuCursorPressed(g, Cursor(), kMenuCancel)) {
    PlayMenuSound(g, kSoundCancel);
    StartTransition(Pages(), kStepClose, kNoPage, kPageLeave);
  } else if (MenuCursorPressed(g, Cursor(), kMenuAccept) ||
             MenuCursorPressed(g, Cursor(), kActionProfileCard)) {
    const int32_t row = Cursor()->row;
    if (screen->count > row) {
      const uint32_t slot = uint32_t(game::PlayersSignedInSlot(0));  // Players::SignedInSlot
      // Xbox Live: XShowGamerCardUI
      system_library::ShowProfileCard(slot, uint64_t(Row(row)->user_id));
    }
  } else {
    uint32_t search = 0;
    bool acted = true;
    if (Cursor()->moved == 0 && (Fired(g, kMenuLeft) || Fired(g, kMenuLeftAlternate))) {
      PlayMenuSound(g, kSoundMove);
      search = LeaderboardPageUp(reinterpret_cast<Type12Leaderboard*>(screen));  // SessionList::PreviousFilter
    } else if (Cursor()->moved == 0 && (Fired(g, kMenuRight) || Fired(g, kMenuRightAlternate))) {
      PlayMenuSound(g, kSoundMove);
      search = LeaderboardPageDown(reinterpret_cast<Type12Leaderboard*>(screen));  // SessionList::NextFilter
    } else if (MenuCursorPressed(g, Cursor(), 163)) {
      PlayMenuSound(g, kSoundAccept);
      search = LeaderboardTop(reinterpret_cast<Type12Leaderboard*>(screen));
    } else if (MenuCursorPressed(g, Cursor(), 164)) {
      PlayMenuSound(g, kSoundAccept);
      search = LeaderboardBottom(reinterpret_cast<Type12Leaderboard*>(screen));
    } else if (MenuCursorPressed(g, Cursor(), kMenuLeftShoulder)) {
      PlayMenuSound(g, kSoundAccept);
      search = LeaderboardBackHundred(reinterpret_cast<Type12Leaderboard*>(screen));
    } else if (MenuCursorPressed(g, Cursor(), kMenuRightShoulder)) {
      PlayMenuSound(g, kSoundAccept);
      search = LeaderboardAheadHundred(reinterpret_cast<Type12Leaderboard*>(screen));
    } else if (MenuCursorPressed(g, Cursor(), kActionSort)) {
      PlayMenuSound(g, kSoundAccept);
      search = LeaderboardToPlayer(reinterpret_cast<Type12Leaderboard*>(screen));
    } else {
      acted = false;
    }
    if (acted && search == 1) {
      Search(g, screen, dispatcher);
    }
  }
  if (Cursor()->moved != 0) {
    PlayMenuSound(g, kSoundMove);
    StartTransition(Pages(), kStepRowChange, kNoPage, kPageMenu);
  }
}

// SessionList::SearchEndTick (sub_8225EF60): once the search request is no
// longer pending, its messages (found, or failed and offline).
void SearchEndTick(Guest& g, SessionListScreen* screen, MessageDispatcher* dispatcher) {
  if (screen->searched != 0) {
    return;
  }
  if (Global(kSearchRequest) == kRequestPending) {
    return;
  }
  uint32_t message = kMessageSearchFound;
  // Xbox Live: XGetOverlappedExtendedError
  if (int32_t(threads::SystemOverlappedExtendedError(g, At<OverlappedRecord>(kSearchRequest))) < 0) {
    sbx::online::NetStateSet(g, OnlineWords::kOffline);  // NetState::Set
    message = kMessageSearchFailed;
  }
  QueueMessage(dispatcher, kMessageSearchDone);
  QueueMessage(dispatcher, message);
  screen->searched = 1;
}

}  // namespace

// SessionList::Start (sub_8225F648): the search's page of rows and the
// cursor set up, the intro started.
void SessionListStart(Guest& g, SessionListScreen* screen) {
  LeaderboardShowHelpNodes(g);  // SessionList::ResetFilters
  screen->count = 0;
  screen->total = 0;
  screen->base.unknown_9624 = 0;
  screen->base.unknown_9628 = 0;
  screen->base.unknown_9632 = 0;
  screen->loaded = 1;
  screen->menu_active = 1;
  screen->searched = 0;
  screen->first = 0;
  screen->wanted = 0;
  screen->count = Results()->count;
  screen->total = Results()->total;
  StartTransition(Pages(), kStepIntro, 1, kPageMenu);
  MenuCursor* cursor = Cursor();
  SetUpCursor(cursor, screen->count, screen->count == 0 ? 0 : screen->count - 1);
  MenuCursor* again = Cursor();
  const int32_t was = again->row;
  again->row = 0;
  again->previous_row = was;
  Cursor()->unknown_48 = 0;
  Cursor()->unknown_52 = 0;
}

// SessionList::OnResults (sub_8225F798, message 38): a search's results in:
// the rows of the page asked for; else to the error page.
void SessionListOnResults(Guest& g, SessionListScreen* screen) {
  ScreenPages* pages = Pages();
  const int32_t page = pages->page;
  if (screen->loaded == 1) {
    if (page == kPageSearchEnd) {
      StartTransition(pages, kStepScroll, kNoPage, kPageMenu);
      screen->count = Results()->count;
      screen->total = Results()->total;
      MenuCursor* cursor = Cursor();
      SetUpCursor(cursor, screen->count, kCursorRows - 1);
      // The row of the session asked for, kept in the page's view.
      const int32_t first = screen->first, count = screen->count;
      if (first + count <= screen->wanted) {
        screen->wanted = first + count - 1;
      }
      const int32_t row = screen->wanted - first;
      int32_t shown = 0;
      if (first + count <= screen->wanted + 7) {
        shown = row - count + 7;
      }
      cursor = Cursor();
      const int32_t was = cursor->row;
      cursor->row = row;
      cursor->previous_row = was;
      Cursor()->unknown_48 = shown;
      Cursor()->unknown_52 = shown;
      uint64_t offset = 0;
      if (screen->count > kCursorRows) {
        offset = uint64_t(uint32_t(Cursor()->row)) - uint64_t(uint32_t(Cursor()->unknown_48));
      }
      FillRows(g, screen, offset, 1);
      SetPlayerStats(g);
    } else if (page == kPageError) {
      StartTransition(pages, kStepClose, kNoPage, kPageLeave);
    }
  } else if (uint32_t(page - 1) <= 1) {
    ShowPage(pages, kPageError);
  }
  screen->menu_active = 1;
  screen->searched = 0;
}

// SessionList::Tick (sub_82260778, the run state's message 1)
void SessionListTick(Guest& g, SessionListScreen* screen, MessageDispatcher* dispatcher) {
  const int32_t page = Pages()->page;
  if (screen->menu_active == 1) {
    if (page == kPageMenu) {
      MenuTick(g, screen, dispatcher);
    } else if (page == kPageError) {
      Global(kSessionDialog) = 8;
      QueueMessage(dispatcher, kMessageDialog);
      screen->menu_active = 0;
    } else if (page == kPageLeave) {
      QueueMessage(dispatcher, kMessageBack);
    }
    return;
  }
  if (page == kPageSearching) {
    LeaderboardStartRead(g, dispatcher);  // SessionList::SearchingTick
  } else if (page == kPageSearchEnd) {
    SearchEndTick(g, screen, dispatcher);
  } else if (page == 3) {
    LeaderboardReadWindow(g, reinterpret_cast<Type12Leaderboard*>(screen));  // SessionList::JoinTick
  }
}

// SessionList::Draw (sub_82260888, the run state's message 0): the running
// transition to its end, else the movie run.
void SessionListDraw(Guest& g, SessionListScreen* screen) {
  UiMovie* movie = FindMovie(kMovie);
  ScreenPages* pages = Pages();
  const int32_t transition = pages->pending;
  if (transition == kNoPage) {
    if (pages->page != kPageLeave) {
      RunUiMovie(g, movie);
    }
    return;
  }
  u32_be* started = &pages->unknown_24;
  bool done = true;
  switch (uint32_t(transition)) {
    case kStepIntro:
      done = Intro(g, screen, started);
      break;
    case kStepScroll:
      done = ShowPageRows(g, screen, started);
      break;
    case kStepRowChange:
      done = MoveRow(g, screen, started);
      break;
    case kStepClose:
      done = Close(g, started);
      break;
    default:
      break;
  }
  if (done) {
    FinishTransition(Pages());
  }
}

}  // namespace game

using game::MessageDispatcher;
using game::SessionListScreen;
using guest::At;

extern "C" GUEST_FUNC(sub_8225F648) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8225F648)
  game::SessionListStart(g, At<SessionListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8225F798) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8225F798)
  game::SessionListOnResults(g, At<SessionListScreen>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82260778) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82260778)
  game::SessionListTick(g, At<SessionListScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82260888) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82260888)
  game::SessionListDraw(g, At<SessionListScreen>(ctx.r3.u32));
}

// The screen's steps, for the recompiled callers with the flag off.
extern "C" GUEST_FUNC(sub_8225F120) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8225F120)
  game::FillRows(g, At<SessionListScreen>(ctx.r3.u32), ctx.r4.u64, ctx.r5.u32);
}

extern "C" GUEST_FUNC(sub_8225F368) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8225F368)
  game::SetPlayerStats(g);
}

extern "C" GUEST_FUNC(sub_8225F580) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8225F580)
  game::Search(g, At<SessionListScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8225F9A0) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8225F9A0)
  game::MenuTick(g, At<SessionListScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8225EF60) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8225EF60)
  game::SearchEndTick(g, At<SessionListScreen>(ctx.r3.u32), At<MessageDispatcher>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_8225FE28) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8225FE28)
  ctx.r3.u64 = game::Intro(g, At<SessionListScreen>(ctx.r3.u32), At<guest::u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_8225FFE0) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8225FFE0)
  ctx.r3.u64 =
      game::ShowPageRows(g, At<SessionListScreen>(ctx.r3.u32), At<guest::u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82260188) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_82260188)
  ctx.r3.u64 = game::MoveRow(g, At<SessionListScreen>(ctx.r3.u32), At<guest::u32_be>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_8225F070) {
  SBX_ONLINE_SCREENS_FALLBACK(sub_8225F070)
  ctx.r3.u64 = game::Close(g, At<guest::u32_be>(ctx.r4.u32)) ? 1 : 0;
}
