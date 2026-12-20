// The type 12 (online) mode's screens: the online results after a match
// (Type12Screen9, UI movie 43), the lobby's steps (Type12Screen8, UI movie
// 42), the online menu (Type12Screen6, UI movie 38) and the session room
// (Type12Screen7, UI movie 39).

#pragma once

#include "base/settings.h"
#include "game/front_end_movies.h"
#include "game/front_end_screens.h"
#include "game/guest_types.h"
#include "game/menu.h"
#include "game/mode_tick.h"
#include "game/online_requests.h"


// An override's flag check: with the flag off the recompiled function runs.
#define SBX_ONLINE_SCREENS_FALLBACK(name)       \
  GUEST_FUNC_PROLOGUE();                        \
  guest::Guest g(ctx, base);

namespace game {

using guest::i32_be;
using guest::u32_be;

struct MessageDispatcher;
struct UiMovie;

struct MovieNode;
struct ScreenPages;

// The screens' shared helpers (online_results.cpp).
namespace online {
uint32_t RunUiMovie(guest::Guest& g, UiMovie* movie);  // UiMovie::Run
void ShowNode(guest::Guest& g, UiMovie* movie, int32_t scene, int32_t node);
void HideNode(guest::Guest& g, UiMovie* movie, int32_t scene, int32_t node);
void SetNodeTexture(guest::Guest& g, UiMovie* movie, int32_t scene, int32_t node, uint32_t entry);
void SetText(guest::Guest& g, UiMovie* movie, int32_t scene, int32_t node, uint32_t string);
void SetTextWith(guest::Guest& g, UiMovie* movie, int32_t scene, int32_t node, uint32_t string,
                 uint32_t argument);
void SetCharText(guest::Guest& g, UiMovie* movie, int32_t scene, int32_t node, uint32_t text);
void SetNodeRgb(MovieNode* node, int32_t red, int32_t green, int32_t blue);  // UiNode::SetRgb
void PlayLooping(guest::Guest& g, UiMovie* movie, int32_t named);  // PlayNamed, then LoopNamed
using game::ShowPage;
using game::FadesDone;
// A closing step: the fade out started once (`started`), the movie run; true
// once the fades are done.
bool FadeOutStep(guest::Guest& g, u32_be* started, uint32_t movie, int32_t passes);
// WaitForMovie (state 2): dormant or starting once the movie is in.
void WaitForMovie(FrontEndScreen* screen, uint32_t movie);
// Leave: the movie finished and deleted, `message` posted.
void LeaveScreen(guest::Guest& g, FrontEndScreen* screen, uint32_t movie,
                 MessageDispatcher* dispatcher, uint32_t message);
// The menu player's action mapper: the action pressed or repeating.
bool Fired(guest::Guest& g, uint32_t action);
}  // namespace online

// ---- Shared by the online screens (online_results.cpp)

// The online layer's words the screens read.
struct OnlineWords {
  // The net state (NetState::Set, sub_82149B80): 4103 the race, 4104 its
  // finish, 4107 the lobby after a race, 3 offline.
  static constexpr uint32_t kNetState = 0x826B6574;
  // 1 for a ranked (player match) session, 0 a private one.
  static constexpr uint32_t kRanked = 0x826B65E4;
  // The session's player count.
  static constexpr uint32_t kPlayerCount = 0x826B6D48;
  // The link: +4 1 on the host, +88 set once the peer has gone.
  static constexpr uint32_t kLink = 0x826B72E0;
  // The peers: a list (+4 its first entry, +8 its end; 12-byte entries, the
  // peer at +8), and the one peer of a joiner at +20 + 8.
  static constexpr uint32_t kPeers = 0x826B6DC4;
  static constexpr uint32_t kJoinerPeer = 0x826B6DD8;
  // The signed-in players' records (32 bytes from +0; the profile name at
  // +14), their point totals (+332) and race counts (+348), a word each.
  static constexpr uint32_t kUsers = 0x826B7130;
  static constexpr uint32_t kUserTotals = kUsers + 332;
  static constexpr uint32_t kUserRaces = kUsers + 348;
  // A word per signed-in slot: +176, sent in the lobby status.
  static constexpr uint32_t kUserStatus = kUsers + 176;
  // The players allowed to send their points (bit per mapper player).
  static constexpr uint32_t kPointsSenders = 0x826B741C;

  static constexpr uint32_t kRace = 4103;
  static constexpr uint32_t kRaceFinished = 4104;
  static constexpr uint32_t kLobbyAfterRace = 4107;
  static constexpr uint32_t kOffline = 3;
};

// The game's network message sender (sub_82149398) takes a record whose
// third byte is its type.
struct OnlineMessage {
  static constexpr uint8_t kLobbyStatus = 23;
  static constexpr uint8_t kPoints = 26;
};

// ---- The online results (Type12Screen9, online_results.cpp)

// The mode's screen block's +106192 (9,696 bytes).
struct OnlineResultsScreen {
  FrontEndScreen base;
  u32_be pages_active;  // The page ticks run (cleared while a dialog is up).
  u32_be accept_open;   // Messages 39 and 40: accept on the first page goes on.
  u32_be rematch;       // On closing (state 8) it posts 12 when set, else 13.
  u32_be points;        // This match's points (sent to the peer).
  u32_be total_points;
  u32_be average_points;
  u32_be races;  // From the race results.
  u32_be wins;
  u32_be losses;
  u32_be unknown_9676;  // From the race results, after the count: a loss counts as none.
  u32_be connected;     // The session is still up.
  u32_be music_started;
  u32_be movie_idle;    // The intro's movie run has ended.
  u32_be status_ticks;  // 0 to 29: the lobby status goes out at 0.
};
GUEST_OFFSET(OnlineResultsScreen, pages_active, 9640);
GUEST_OFFSET(OnlineResultsScreen, wins, 9668);
GUEST_OFFSET(OnlineResultsScreen, connected, 9680);
GUEST_SIZE(OnlineResultsScreen, 9696);

// [each] the object (VirtualAlloc'd by Create).
constexpr uint32_t kOnlineResultsPages = 0x8280F154;
constexpr uint32_t kOnlineResultsCursor = 0x8280F158;
constexpr uint32_t kOnlineResultsMovie = 43;
constexpr uint32_t kOnlineResultsAsset = 22598;

// ---- The session list (Type12Screen8, online_sessions.cpp): the sessions a
// search found, eight rows shown, with each host's points and record.

// The mode's screen block's +96524 (9,668 bytes).
struct SessionListScreen {
  FrontEndScreen base;
  i32_be count;     // The rows of the search's page.
  i32_be total;     // The sessions found in all.
  i32_be first;     // The page's first session.
  i32_be wanted;    // The session a page scroll asks for.
  u32_be searched;  // The search's end handled (its messages posted).
  u32_be loaded;    // The search's results are in (message 38 shows them).
  u32_be menu_active;  // The menu page's tick runs (cleared while a search or dialog runs).
};
GUEST_OFFSET(SessionListScreen, count, 9640);
GUEST_OFFSET(SessionListScreen, menu_active, 9664);
GUEST_SIZE(SessionListScreen, 9668);

// The search's results: the LeaderboardRead at [0x826B65A0]
// (online_requests.h); each row a host: its online id, points (the rating),
// profile name, and its stats' columns (the wins, the races, the region).
constexpr uint32_t kSessionSearch = OnlineRequestWords::kLeaderboard;

// [each] the object (VirtualAlloc'd by Create).
constexpr uint32_t kSessionListPages = 0x8280F14C;
constexpr uint32_t kSessionListCursor = 0x8280F150;
constexpr uint32_t kSessionListMovie = 42;

// ---- The online menu (Type12Screen6, online_lobby.cpp): the mode's first
// screen (find a ranked or private match, host one, the leaderboards), over
// the garage stand with the player's car.

// The mode's screen block's +57840 (9,660 bytes).
struct OnlineMenuScreen {
  FrontEndScreen base;
  u32_be pages_active;  // The page ticks run (cleared while a dialog is up).
  u32_be accept_open;   // Messages 39 and 40 (OnlineResults' too).
  u32_be leaving;       // Closing goes back to the title (message 5).
  u32_be unknown_9652;
  u32_be car_pending;   // The stand's car is to be shown once its model is in.
};
GUEST_OFFSET(OnlineMenuScreen, pages_active, 9640);
GUEST_OFFSET(OnlineMenuScreen, accept_open, 9644);
GUEST_OFFSET(OnlineMenuScreen, car_pending, 9656);
GUEST_SIZE(OnlineMenuScreen, 9660);

constexpr uint32_t kOnlineMenuPages = 0x8280F15C;
constexpr uint32_t kOnlineMenuCursor = 0x8280F160;
constexpr uint32_t kOnlineMenuMovie = 38;
constexpr uint32_t kOnlineMenuAsset = 22593;

// ---- The session room (Type12Screen7, online_room.cpp): the session's
// players, rules and ready state, the private sessions' list and the host's
// settings.

// The mode's screen block's +67500 (9,732 bytes).
struct SessionRoomScreen {
  FrontEndScreen base;
  u32_be unknown_9640;
  u32_be pages_active;  // The page ticks run (cleared while a dialog is up; message 44 sets it).
  u32_be unknown_9648;
  u32_be accept_open;   // Messages 39 and 40.
  // The list the cursor ([kSessionRoomCursor]) moves on: its rows, the node
  // of its cursor picture and its named animations.
  u32_be row_count;
  i32_be cursor_scene;
  i32_be cursor_node;
  u32_be cursor_child;    // The picture under the node (its y is the row x 40).
  i32_be row_animations;  // The row's animation: this + the row.
  i32_be down_animation;
  i32_be up_animation;
  // The session's settings as the rows show them: by the match menu's row
  // (1 the private match's rows 0 to 2 from settings[0], 2 the host's from
  // settings[1]).
  u32_be settings[4];
  u32_be toggle;          // The host's last row's on / off (its animation 179 + this).
  i32_be session_count;   // The private sessions found (the list scrolls past 7).
  u32_be unknown_9708;
  u32_be unknown_9712;
  u32_be unknown_9716;
  u32_be back_to_lobby;  // Closing goes back to the online menu (message 6), else 12.
  u32_be intro_ended;    // The intro's movie run has ended (set by its steps).
  u32_be unknown_9728;
};
GUEST_OFFSET(SessionRoomScreen, pages_active, 9644);
GUEST_OFFSET(SessionRoomScreen, accept_open, 9652);
GUEST_OFFSET(SessionRoomScreen, row_count, 9656);
GUEST_OFFSET(SessionRoomScreen, up_animation, 9680);
GUEST_OFFSET(SessionRoomScreen, settings, 9684);
GUEST_OFFSET(SessionRoomScreen, session_count, 9704);
GUEST_OFFSET(SessionRoomScreen, back_to_lobby, 9720);
GUEST_SIZE(SessionRoomScreen, 9732);

// Type12Screen7::InitStates (sub_8226C178, online_room.cpp).
void InitSessionRoom(guest::Guest& g, SessionRoomScreen* room);

// [each] the object (VirtualAlloc'd by Create): the pages (the net layer's
// log reads its page), the cursor and an 8-byte block.
constexpr uint32_t kSessionRoomPages = 0x8280F168;
constexpr uint32_t kSessionRoomCursor = 0x8280F16C;
constexpr uint32_t kSessionRoomPair = 0x8280F170;
constexpr uint32_t kSessionRoomMovie = 39;
constexpr uint32_t kSessionRoomAsset = 22595;

// The type 12 mode's words the screens share.
struct Type12Words {
  // Set when a screen closes for a rematch or a new session; the online
  // menu starts on its session page then.
  static constexpr uint32_t kRematchAsked = 0x8280F164;
  // The garage stage ([it]): +8 the room's "back" word, +832 the player's
  // car (a SavedCar), +844 its model's id.
  static constexpr uint32_t kGarageStage = 0x8280F188;
  // The online menu's first page's row picked: 0 a ranked match, 1 a private
  // one (its match menu has one row fewer); the match menu's row picked (the
  // menu starts on it after a rematch).
  static constexpr uint32_t kPrivateMatch = 0x8280F118;
  static constexpr uint32_t kMenuRow = 0x8280F11C;
};

// The screens' InitStates: Type12Screen8 the session list (sub_822603F0),
// Type12Screen9 the online results (sub_82262010), Type12Screen6 the lobby
// (sub_82265D28; online_results.cpp).
void SessionListInitStates(guest::Guest& g, FrontEndScreen* screen);
void OnlineResultsInitStates(guest::Guest& g, FrontEndScreen* screen);
void LobbyInitStates(guest::Guest& g, FrontEndScreen* screen);

}  // namespace game
