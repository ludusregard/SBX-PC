// The type 12 (online) mode's screens: its menu (Type12Screen3, UI movie 32)
// and the leaderboard (Type12Screen8, UI movie 42), and the leaderboard's
// rows.

#pragma once

#include "game/front_end_screens.h"
#include "game/guest_types.h"
#include "game/online_requests.h"

namespace game {

struct Car;

using guest::i32_be;
using guest::u32_be;

// ---- The menu (Type12Screen3)

// [0x8280F0F0] (24 bytes, VirtualAlloc'd by Create).
struct Type12MenuData {
  u32_be filled;  // The texts and the stand car set up (Fill).
  u32_be unknown_4;  // Destroy moves the machine to 14 when set.
  i32_be next_page;  // Messages 39 and 40 set them, 38 applies them (-1 none).
  i32_be next_step;
  u32_be stand_loaded;  // The stand's car model is in.
  u32_be stage_busy;    // The stage's busy animation (named 46) is shown.
};
GUEST_OFFSET(Type12MenuData, next_page, 8);
GUEST_OFFSET(Type12MenuData, stand_loaded, 16);
GUEST_SIZE(Type12MenuData, 24);

// The menu's blocks ([each] the block's address) and words.
constexpr uint32_t kType12MenuPages = 0x8280F0E8;   // ScreenPages
constexpr uint32_t kType12MenuCursor = 0x8280F0EC;  // MenuCursor
constexpr uint32_t kType12MenuData = 0x8280F0F0;    // Type12MenuData
constexpr uint32_t kType12MenuTicks = 0x8280F0F4;   // WaitForMovie's passes.
constexpr uint32_t kType12Car = 0x8280F688;         // The player's car shown (a SavedCar).
constexpr uint32_t kType12Plates = 0x8280FE3C;      // Its plates (GarageStage::SetPlates).

// The system request ([0x8280FE38]): the OnlineMatch (online_requests.h).
constexpr uint32_t kSystemRequest = OnlineRequestWords::kMatch;

// ---- The leaderboard (Type12Screen8)

// The leaderboard screen: a FrontEndScreen and its window on the board. The
// board is read 100 entries at a time; its cursor (a MenuCursor) holds the
// entry picked as its row, the row shown first as unknown_48 and unknown_52.
struct Type12Leaderboard {
  FrontEndScreen screen;
  i32_be rows;    // The entries read into the window.
  i32_be total;   // The board's entries.
  i32_be window;  // The window's first entry.
  i32_be wanted;  // The entry to read from next.
  u32_be unknown_9656;
  u32_be unknown_9660;
  u32_be unknown_9664;  // Set by Create and by the help's close.
};
GUEST_OFFSET(Type12Leaderboard, rows, 9640);
GUEST_OFFSET(Type12Leaderboard, wanted, 9652);
GUEST_OFFSET(Type12Leaderboard, unknown_9664, 9664);

constexpr uint32_t kLeaderboardPages = 0x8280F14C;   // ScreenPages
constexpr uint32_t kLeaderboardCursor = 0x8280F150;  // MenuCursor
constexpr uint32_t kLeaderboardPlayerRank = 0x8280F128;  // The player's rank (0 none).
constexpr uint32_t kLeaderboardLeft = 0x8280F164;  // Set when the board is left (not for the help).

// ---- The online mode's records (Xbox Live: the stats and leaderboard reads)

// A row's property: StatsProperty (online_requests.h).

// A column: an id and a word.
struct StatsColumn {
  u32_be id;
  u32_be value;
};
GUEST_SIZE(StatsColumn, 8);

// A board row as the game keeps the read (92 bytes).
struct StatsRow {
  uint8_t unknown_0[76];
  u32_be property_count;
  u32_be column_count;
  guest::ptr<StatsProperty> properties;
  guest::ptr<StatsColumn> columns;
};
GUEST_OFFSET(StatsRow, property_count, 76);
GUEST_SIZE(StatsRow, 92);

// [[0x826B657C]]: the rows read.
struct StatsRows {
  u32_be unknown_0;
  guest::ptr<StatsRow> rows;
};
constexpr uint32_t kStatsRows = 0x826B657C;

// The rank read ([0x826B65A0]): the LeaderboardRead (online_requests.h).
constexpr uint32_t kRankRead = OnlineRequestWords::kLeaderboard;

// [0x826B7130]: the signed-in players' online ids and their kept figures.
struct OnlinePlayers {
  uint8_t unknown_0[144];
  uint8_t ids[4][8];
  uint8_t unknown_176[156];
  u32_be figures_a[4];  // The rank entry's +16 (low word).
  u32_be figures_b[4];  // Its values' +40.
  u32_be figures_c[4];  // Its values' +16.
};
GUEST_OFFSET(OnlinePlayers, ids, 144);
GUEST_OFFSET(OnlinePlayers, figures_a, 332);
GUEST_OFFSET(OnlinePlayers, figures_b, 348);
GUEST_OFFSET(OnlinePlayers, figures_c, 364);
constexpr uint32_t kOnlinePlayers = 0x826B7130;

// The session search's rows ([[0x826B657C]] + 4): Leaderboard::RowIds
// (sub_8225D5A0) the row's properties 0x20000010 and 0x20000011 (16 bytes,
// the host's profile name) into `out`; a 32-bit property's value
// (sub_8225D730 0x10000002 the region, sub_8225D7E8 0x1000000A); a 64-bit
// one's low word (sub_8225D848 0x20000008, sub_8225D8B0 0x20000004,
// sub_8225D918 0x20000005); column 2's word (sub_8225D790).
void LeaderboardRowIds(uint8_t* out, uint32_t index);
uint32_t LeaderboardRowWord(uint32_t index, uint32_t id);
int32_t LeaderboardRowLow(uint32_t index, uint32_t id);
uint32_t LeaderboardRowColumn2(uint32_t index);
// Leaderboard::BoardOf and KindOf (sub_8225DB88, sub_8225DBC8): the board
// kinds' order one way and back (0 for others).
uint32_t LeaderboardBoardOf(uint32_t kind);
uint32_t LeaderboardKindOf(uint32_t board);
// Leaderboard::Row64 (sub_8225D6D0): property 0x20000012's 64-bit value (the
// host's online id).
uint64_t LeaderboardRowValue64(uint32_t index);
// OnlineSession::Set (sub_8225E098): the opponent's record at [0x8280F0F8]:
// its 16 name bytes, online id and word.
void OnlineSessionSet(const uint8_t* bytes16, uint64_t id, uint32_t word);
// OnlineCar::Unpack (sub_8225DE80): the car the other console sent (its
// three messages) into `car`; returns its address.
uint32_t OnlineCarUnpack(guest::Guest& g, Car* car);

// Leaderboard::CarLogo (sub_8225D9E0): a car id's logo on the board (0 none).
uint32_t LeaderboardCarLogo(int32_t car);

// Leaderboard::ReadPlayerRank (sub_8225DC08): the player's rank and figures
// from the rank read; `kind` 1 picks the first signed-in player.
void LeaderboardReadPlayerRank(guest::Guest& g, uint32_t kind);
// Leaderboard::ReadAroundPlayer (sub_8225DDF0): the board read around the
// player's own entry; `kind` 1 picks the first signed-in player.
void LeaderboardReadAroundPlayer(guest::Guest& g, uint32_t kind);
// OnlineEvents::Note (sub_8225E100): the first event kept (0 clears it);
// while one is kept, the others set their own flags.
void OnlineEventsNote(uint32_t event);
// SystemLink::EndSession (sub_8225E218): the session's end sent to the
// linked consoles and the session cleared.
void SystemLinkEndSession(guest::Guest& g);

// Type12Screen3::InitStates (sub_8225CD48).
void Type12MenuInitStates(guest::Guest& g, FrontEndScreen* screen);
// The leaderboard's ReadWindow, ShowHelpNodes and StartRead (sub_8225E390,
// sub_8225ED78, sub_8225EE20), and its moves (sub_8225E448 to sub_8225E8B8):
// true when the window has to be read again.
void LeaderboardReadWindow(guest::Guest& g, Type12Leaderboard* board);
void LeaderboardShowHelpNodes(guest::Guest& g);
void LeaderboardStartRead(guest::Guest& g, MessageDispatcher* dispatcher);
bool LeaderboardPageUp(Type12Leaderboard* board);
bool LeaderboardPageDown(Type12Leaderboard* board);
bool LeaderboardTop(Type12Leaderboard* board);
bool LeaderboardBottom(Type12Leaderboard* board);
bool LeaderboardBackHundred(Type12Leaderboard* board);
bool LeaderboardAheadHundred(Type12Leaderboard* board);
bool LeaderboardToPlayer(Type12Leaderboard* board);
// OnlineSession::Get (sub_8225E0D0): the opponent's record into `out`, and
// OnlineEvents::Poll (sub_8225E170): true with an event to `out`.
void OnlineSessionGet(uint8_t* out);
bool OnlineEventsPoll(guest::Guest& g, u32_be* out);

}  // namespace game
