// The type 12 (online) mode (--native_online_screens): the mode's steps and its
// screens' common transitions (online_mode.cpp), the online mode select
// (online_mode_select.cpp), the mode's two message dialogs (online_dialogs.cpp),
// the time attack course select (online_time_attack.cpp) and the rankings'
// screen (online_ranking.cpp).

#pragma once

#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/front_end_screens.h"
#include "game/game_modes.h"
#include "game/guest_types.h"
#include "game/menu.h"
#include "game/mode_tick.h"
#include "game/online_requests.h"
#include "game/race_screens.h"

SBX_SETTING_DECLARE(bool, native_online_screens);

// An override's flag check: with the flag off the recompiled function runs.
#define SBX_ONLINE_MODE_FALLBACK(name)   \
  REX_FUNC_PROLOGUE();                   \
  if (!SBX_GET(native_online_screens)) {    \
    __imp__##name(ctx, base);            \
    return;                              \
  }                                      \
  guest::Guest g(ctx, base);

namespace game {

using guest::i32_be;
using guest::u32_be;

struct UiMovie;
struct MoviePicture;

// ---- The mode (online_mode.cpp)

// The mode's two message dialogs' machines (online_dialogs.cpp): a message
// with yes / no (Type12Dialog13) and one with OK (Type12Dialog12).
struct Type12Dialog13Screen {
  FrontEndScreen base;
  u32_be answered;  // An answer was given: the window closes.
};
GUEST_SIZE(Type12Dialog13Screen, 9644);
struct Type12Dialog12Screen {
  FrontEndScreen base;
  u32_be answered;  // OK was given: the window closes.
  u32_be closing;   // The window's closing animation has started.
};
GUEST_SIZE(Type12Dialog12Screen, 9648);
// The online wait notice (Type12Dialog10, online_dialogs.cpp): a message
// window shown while the online layer works, closed from outside.
struct Type12Dialog10Screen {
  FrontEndScreen base;
  u32_be close_asked;  // Message 37: the window may close.
  u32_be shown_ticks;  // Ticks shown on the first page (30 at most).
};
GUEST_SIZE(Type12Dialog10Screen, 9648);

// The type 12 mode's block (Mode852::unknown_848, VirtualAlloc'd by Init): its
// 14 screens' machines in the order Init builds them, each a FrontEndScreen
// with the fields of its own after it.
struct ModeType12Block {
  FrontEndScreen mode_select;     // NetModeSelect (online_mode_select.cpp)
  static constexpr uint32_t kScreens = 15;  // MachineOf's indices (2 has none).

  FrontEndScreen car_pick;        // Type12Screen1 (type12_car_pick.cpp)
  FrontEndScreen screen3;         // Type12Screen3
  FrontEndScreen ranking;         // NetRanking (online_ranking.cpp)
  FrontEndScreen time_attack;     // NetTaCourse (online_time_attack.cpp)
  FrontEndScreen power_graph;     // The power graph (sub_821B7B60)
  FrontEndScreen online_menu;     // Type12Screen6
  uint8_t online_menu_fields[20];
  FrontEndScreen session_room;    // Type12Screen7
  uint8_t session_room_fields[92];
  Type12Dialog10Screen dialog10;  // (online_dialogs.cpp)
  FrontEndScreen dialog11;        // Type12Dialog11
  uint8_t dialog11_fields[4];
  FrontEndScreen session_list;    // Type12Screen8
  uint8_t session_list_fields[28];
  FrontEndScreen online_results;  // Type12Screen9
  uint8_t online_results_fields[56];
  Type12Dialog12Screen dialog12;  // (online_dialogs.cpp)
  Type12Dialog13Screen dialog13;  // (online_dialogs.cpp)
  i32_be shown;                   // MachineOf's index of the screen starting or running.
  i32_be first_shown;             // The screen the mode opens first.
  NextMode next_mode;             // Answered by TearDown.
  uint8_t unknown_135196[8];
  u32_be quitting;  // The interrupt was a quit: the session is freed and the title reopens.
};
GUEST_OFFSET(ModeType12Block, car_pick, 9640);
GUEST_OFFSET(ModeType12Block, screen3, 19280);
GUEST_OFFSET(ModeType12Block, ranking, 28920);
GUEST_OFFSET(ModeType12Block, time_attack, 38560);
GUEST_OFFSET(ModeType12Block, power_graph, 48200);
GUEST_OFFSET(ModeType12Block, online_menu, 57840);
GUEST_OFFSET(ModeType12Block, session_room, 67500);
GUEST_OFFSET(ModeType12Block, dialog10, 77232);
GUEST_OFFSET(ModeType12Block, dialog11, 86880);
GUEST_OFFSET(ModeType12Block, session_list, 96524);
GUEST_OFFSET(ModeType12Block, online_results, 106192);
GUEST_OFFSET(ModeType12Block, dialog12, 115888);
GUEST_OFFSET(ModeType12Block, dialog13, 125536);
GUEST_OFFSET(ModeType12Block, shown, 135180);
GUEST_OFFSET(ModeType12Block, next_mode, 135188);
GUEST_OFFSET(ModeType12Block, quitting, 135204);
GUEST_SIZE(ModeType12Block, 135208);

// The online match ([0x8280FE38]): OnlineMatch, online_requests.h.

// The online mode's globals (each a word).
struct OnlineModeWords {
  static constexpr uint32_t kMatch = OnlineRequestWords::kMatch;  // [it] the OnlineMatch, or 0.
  static constexpr uint32_t kGarageStage = 0x8280F188;   // [it] the OnlineGarageStage.
  // The time attack's race (kept by the course select's close): its course
  // row, the toggle, the setting (0 to 2), the player's car (its first 1,880
  // bytes) and the question's answer (the car's last word).
  static constexpr uint32_t kTimeAttackCourse = 0x8280F660;
  static constexpr uint32_t kTimeAttackVariant = 0x8280F680;
  static constexpr uint32_t kTimeAttackSetting = 0x8280F684;
  static constexpr uint32_t kTimeAttackCar = 0x8280F688;
  static constexpr uint32_t kTimeAttackAnswer = 0x8280FE34;
  // The wait notice's kind (Type12Dialog10).
  static constexpr uint32_t kOtherDialogKind = 0x8280F1E4;
  // The rankings' list ([it] the LeaderboardRead).
  static constexpr uint32_t kRankingBoard = OnlineRequestWords::kLeaderboard;
  // An overlapped request: 997 while the rankings' read is pending.
  static constexpr uint32_t kRankingRequest = OnlineRequestWords::kRequest;
};

// The garage stage ([0x8280F188]): only the word the mode select sets.
struct OnlineGarageStage {
  u32_be unknown_0[2];
  u32_be unknown_8;  // Set when the mode select leaves for the battle or the time attack.
};

// The screens' common transitions by screen id 6 to 13 (sub_822788D0):
// the open, load, start, tick, draw, leave and free steps every type 12
// screen of those ids has, the handlers on `owner`.
void AddType12CommonTransitions(guest::Guest& g, StateTable* machine, uint32_t id, uint32_t owner);

namespace online_mode {

// The object a global points at; address 0's when it's 0, as the game reads it.
template <typename T>
T* Object(uint32_t global) {
  return reinterpret_cast<T*>(guest::Host(*guest::At<u32_be>(global)));
}

// Shared by the mode's screens (online_mode.cpp).
UiMovie* Movie(uint32_t id);  // UiMovies::Find's entry for the id.
using game::ShowPage;
// `page` shown after `transition` when it's not -1, else at once.
void ShowPageAfter(ScreenPages* pages, int32_t page, int32_t transition);
using game::FadesDone;
// UiMovie::Run (sub_8211E378): 0 once the animation playing has ended.
uint32_t RunUiMovie(guest::Guest& g, UiMovie* movie);
// UiMovie::PlayNamed with nothing else, then LoopLast.
void PlayLooping(guest::Guest& g, UiMovie* movie, int32_t named);
using game::ResetCursor;
// A closing step: the fade out started once (`started`), the movie run; true
// once the fades are done.
bool FadeOutStep(guest::Guest& g, u32_be* started, uint32_t movie, int32_t passes);
// Close (state 5): the movie's animations ended, deleted when the mode asks.
void CloseScreen(guest::Guest& g, FrontEndScreen* screen, uint32_t movie);
// Leave (message 4): the movie deleted and every screen told.
void LeaveScreen(guest::Guest& g, FrontEndScreen* screen, uint32_t movie,
                 MessageDispatcher* dispatcher, uint32_t message);
// UiMovie::SetText (sub_8211C3C8) of a string without arguments.
void SetText(guest::Guest& g, UiMovie* movie, int32_t scene, int32_t node, uint32_t string);
// The UiMovie node show and hide (sub_8211ADD0, sub_8211AE18).
void ShowNode(guest::Guest& g, UiMovie* movie, int32_t scene, int32_t node);
void HideNode(guest::Guest& g, UiMovie* movie, int32_t scene, int32_t node);
// The texture entry a picture shows (UiMovie::SetNodeTexture, sub_8211A8D8).
void SetNodeTexture(guest::Guest& g, UiMovie* movie, int32_t scene, int32_t node, uint32_t entry);
// UiMovie::SetNodeText (sub_8211C9B0) on a node, with the string's arguments.
void SetNodeText(guest::Guest& g, UiMovie* movie, MovieNode* node, uint32_t string,
                 uint32_t a = 0, uint32_t b = 0, uint32_t c = 0);
// UiMovie::ScrollText and RestartTextScroll (sub_8211C740, sub_8211C7C8) on a
// child of a scene: a text that scrolls, from its start.
void ScrollText(guest::Guest& g, UiMovie* movie, int32_t scene, int32_t node);
// The texts' tables' strings, read from the writable image each time.
uint32_t StringOf(uint32_t table, uint32_t index);
// The scene's rows' 27 entries hidden (each a group whose children 6 to 9
// are hidden too) and the scene `labels`' matching labels hidden.
void HideRows(guest::Guest& g, UiMovie* movie, int32_t rows, int32_t labels, bool hide_labels_by_node);

}  // namespace online_mode

// ---- The mode select (online_mode_select.cpp): the online mode's first
// screen, choosing the battle (sessions) or the time attack, signing in first
// when needed. UI movie 35.

// [0x8280F1A0] (36 bytes, VirtualAlloc'd by Create).
struct ModeSelectState {
  u32_be intro_played;      // Opening again fades in instead of the intro.
  u32_be back_to_title;     // Destroy leaves for the title (14).
  u32_be closed_to_title;   // The closing step leaves for the title (14).
  u32_be sign_in_shown;     // The sign-in screen has been asked for.
  u32_be from_battle;       // The sign-in question came from the battle row.
  i32_be dialog_page;       // The page the dialog's answer shows.
  i32_be dialog_transition; // Its transition, -1 none.
  i32_be sign_in_ticks;     // Ticks waited after the sign-in (10 at most).
  u32_be go_on_after_sign_in;  // A sign-in goes on to the time attack's page.
};
GUEST_SIZE(ModeSelectState, 36);

struct ModeSelectWords {
  static constexpr uint32_t kPages = 0x8280F198;   // [it] the ScreenPages.
  static constexpr uint32_t kCursor = 0x8280F19C;  // [it] the MenuCursor.
  static constexpr uint32_t kState = 0x8280F1A0;   // [it] the ModeSelectState.
  static constexpr uint32_t kMovie = 35;
  static constexpr uint32_t kAsset = 22580;
};

void ModeSelectInitStates(guest::Guest& g, FrontEndScreen* screen);  // sub_8227AB70

// ---- The mode's dialogs (online_dialogs.cpp): a message with yes / no
// (Type12Dialog13, UI movie 16) and a message with OK (Type12Dialog12, UI
// movie 17), the kind of each set by the screen that opens it.

struct Type12DialogWords {
  static constexpr uint32_t kDialog13Pages = 0x8280F1A4;
  static constexpr uint32_t kDialog13Cursor = 0x8280F1A8;
  static constexpr uint32_t kDialog13Kind = 0x8280F1AC;  // 0 to 9: its text.
  static constexpr uint32_t kDialog13Movie = 16;
  static constexpr uint32_t kDialog13Asset = 22558;
  static constexpr uint32_t kDialog12Pages = 0x8280F1B0;
  static constexpr uint32_t kDialog12Cursor = 0x8280F1B4;
  static constexpr uint32_t kDialog12Kind = 0x8280F1B8;  // 0 to 14: its text.
  static constexpr uint32_t kDialog12Movie = 17;
  static constexpr uint32_t kDialog10Pages = 0x8280F1DC;
  static constexpr uint32_t kDialog10Cursor = 0x8280F1E0;
  static constexpr uint32_t kDialog10Kind = 0x8280F1E4;  // 0 to 8: its text.
  static constexpr uint32_t kDialog10Movie = 40;
  static constexpr uint32_t kDialog10Asset = 22594;
};

// What the mode's dialogs queue to its message dispatcher.
struct Type12DialogMessage {
  static constexpr uint32_t kLeave = 4;
  static constexpr uint32_t kClose11 = 31;  // A dialog's own (screen 11, 12 or 13): its page closed.
  static constexpr uint32_t kClose12 = 32;
  static constexpr uint32_t kClose13 = 33;
  static constexpr uint32_t kClosed = 38;  // To the screen that opened it.
  static constexpr uint32_t kYes = 39;
  static constexpr uint32_t kNo = 40;
  static constexpr uint32_t kCancelled = 41;
};

void InitType12Dialog13(guest::Guest& g, Type12Dialog13Screen* screen);  // sub_8227BF40
void InitType12Dialog10(guest::Guest& g, Type12Dialog10Screen* screen);  // sub_822858F8
void InitType12Dialog12(guest::Guest& g, Type12Dialog12Screen* screen);  // sub_8227CBB8
// Type12Dialog13's and 12's interrupt checks (sub_8227BCB8, sub_8227C970):
// the window is closing and its closing animation has ended.
bool Type12Dialog13Interruptible(guest::Guest& g, Type12Dialog13Screen* screen);
bool Type12Dialog12Interruptible(guest::Guest& g, Type12Dialog12Screen* screen);

// ---- The time attack's course select (online_time_attack.cpp): the course,
// its direction and the race's settings for an online time attack. UI movie
// 37.

// [0x8280F1C4] (48 bytes, VirtualAlloc'd by Create).
struct TimeAttackState {
  u32_be shown;          // SetUp has run.
  u32_be leaving;        // Destroy leaves for the title (14).
  u32_be variant;        // The page's toggle (pictures 8 and 9): the course id's set.
  i32_be setting;        // 0 to 2, stepped by the shoulders.
  i32_be course;         // The course row picked.
  u32_be dialog_yes;     // The dialog's answer (39 yes, 40 no); kept in the save's options.
  u32_be answered;       // The dialog was answered: closing starts the race.
  i32_be first_row;      // The list's first row shown (0 or 2).
  i32_be scroll;         // The list's position animation (12 + it).
  i32_be last_scroll;
  i32_be dialog_page;
  i32_be dialog_transition;
};
GUEST_OFFSET(TimeAttackState, setting, 12);
GUEST_OFFSET(TimeAttackState, first_row, 28);
GUEST_OFFSET(TimeAttackState, dialog_page, 40);
GUEST_SIZE(TimeAttackState, 48);

struct TimeAttackWords {
  static constexpr uint32_t kPages = 0x8280F1BC;
  static constexpr uint32_t kCursor = 0x8280F1C0;
  static constexpr uint32_t kState = 0x8280F1C4;
  static constexpr uint32_t kWaitTicks = 0x8280F1C8;  // WaitForMovie's count.
  static constexpr uint32_t kRowStrings = 0x82627B20;  // 8 string ids (writable).
  static constexpr uint32_t kMovie = 37;
  static constexpr uint32_t kAsset = 22592;
};

void TimeAttackInitStates(guest::Guest& g, FrontEndScreen* screen);  // sub_8227ED48
// TimeAttack::SetCourse (sub_8227CEC8): the session's course id for the
// course row (0 to 7) and its direction.
void TimeAttackSetCourse(uint32_t row, uint32_t reverse);

// ---- The rankings' screen (online_ranking.cpp): the leaderboards' courses
// and the rows read for one. UI movie 36.

// [0x8280F1D8] (104 bytes, VirtualAlloc'd by Create).
struct RankingState {
  u32_be shown;          // SetUp has run.
  u32_be leaving;        // Destroy leaves for the title (14).
  u32_be variant;        // The course id's set (as the time attack's toggle).
  u32_be closing;        // Set by the leave page.
  i32_be dialog_page;    // The page (and transition) message 38 shows.
  i32_be dialog_transition;
  u32_be request;        // The online layer's request (OnlineMatch::status).
  u32_be board_move;     // The window move the board's read was for (0 to 7).
  u32_be wait_ticks;     // The race page's wait before it asks again.
  u32_be signed_in;      // Cleared when signed out (message 38 then shows the waiting page).
  u32_be own_row_set;    // The player's own row (31) has been filled.
  i32_be rank;           // Leaderboard::Rank (sub_8228E860).
  i32_be first_rank;     // The board's first and last rows' ranks.
  i32_be last_rank;
  i32_be highlight;      // The highlighted row (0 to 6) and before.
  i32_be highlight_before;
  i32_be first;          // The board's rows shown: first and end.
  i32_be end;
  i32_be count;          // The board's rows.
  i32_be total;          // The board's total.
  i32_be rows_shown;     // The rows the window shows (7 at most).
  u32_be unknown_84;
  i32_be course_first;   // The course list's first row shown (0 to 2).
  i32_be course_row;     // The cursor's row in it (0 to 5) and before.
  i32_be course_row_before;
  i32_be state;          // The board's read: -1 none, 0 asked, 2 read, 3 failed.
};
GUEST_OFFSET(RankingState, request, 24);
GUEST_OFFSET(RankingState, rank, 44);
GUEST_OFFSET(RankingState, highlight, 56);
GUEST_OFFSET(RankingState, first, 64);
GUEST_OFFSET(RankingState, rows_shown, 80);
GUEST_OFFSET(RankingState, course_row_before, 96);
GUEST_OFFSET(RankingState, total, 76);
GUEST_OFFSET(RankingState, state, 100);
GUEST_SIZE(RankingState, 104);

// The board read ([0x826B65A0]): LeaderboardRead, online_requests.h. The
// rankings' boards' columns: the time (ms), the region (the flag's id,
// Leaderboard::FlagTexture) and the car (its maker and name strings: 1647 +
// it, 1719 + it).
struct RankingColumn {
  static constexpr int kTime = 0;
  static constexpr int kRegion = 1;
  static constexpr int kCar = 2;
};

// NetRanking::InitStates (sub_82284770, online_ranking.cpp).
void InitRanking(guest::Guest& g, FrontEndScreen* screen);

struct RankingWords {
  static constexpr uint32_t kPages = 0x8280F1CC;
  static constexpr uint32_t kCursor = 0x8280F1D0;
  static constexpr uint32_t kCursor2 = 0x8280F1D4;
  static constexpr uint32_t kState = 0x8280F1D8;
  static constexpr uint32_t kRowStrings = 0x82627B6C;  // 6 string ids (writable).
  static constexpr uint32_t kMovie = 36;
  static constexpr uint32_t kAsset = 22589;
};

}  // namespace game
