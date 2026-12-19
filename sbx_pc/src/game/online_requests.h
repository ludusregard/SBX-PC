// The online mode's requests (--native_online_screens, online_requests.cpp):
// the online match ([0x8280FE38]) and its session's steps, the leaderboard
// reads and the time attack's ghost download and upload. The objects here are
// the online service's (Xbox Live) records as the game keeps them.

#pragma once

#include "base/settings.h"
#include "game/guest_types.h"

SBX_SETTING_DECLARE(bool, native_online_screens);

namespace game {

using guest::i32_be;
using guest::u32_be;

struct OverlappedRecord;

// ---- The leaderboard read ([0x826B65A0], new[]'d by the reads). Xbox Live:
// XUSER_STATS_READ_RESULTS, its views (XUSER_STATS_VIEW), rows
// (XUSER_STATS_ROW) and columns (XUSER_STATS_COLUMN). The session search's
// host stats and the rankings' boards are read into it.

// A column: its id and value (a 32-bit value is the first word of `value`).
struct LeaderboardColumn {
  guest::be<uint16_t> id;
  uint8_t unknown_2[6];
  uint8_t type;  // Xbox Live: XUSER_DATA_TYPE_*.
  uint8_t unknown_9[7];
  guest::be<uint64_t> value;

  uint32_t Word() const { return uint32_t(uint64_t(value) >> 32); }
};
GUEST_OFFSET(LeaderboardColumn, type, 8);
GUEST_OFFSET(LeaderboardColumn, value, 16);
GUEST_SIZE(LeaderboardColumn, 24);

// The columns the game asks for (the stats spec's ids 1 to 3), by board:
// - the rankings' boards (a course each): 0 the time (ms), 1 the region
//   (Word), 2 the car (Word);
// - the session search's host stats: 0 the wins, 1 the races, 2 the region
//   (Word);
// - Kind6Menu's player record: 0 the time (its low word a figure), 1 its high
//   word the car id and its low word a figure, 2 its low word a figure.
struct LeaderboardColumns {
  LeaderboardColumn column[3];
};
GUEST_SIZE(LeaderboardColumns, 72);

// A row (48 bytes): the player, the rank, the rating and the columns.
struct LeaderboardRow {
  guest::be<uint64_t> user_id;  // Xbox Live: the player's XUID.
  i32_be rank;
  u32_be unknown_12;
  guest::be<uint64_t> rating;  // The session search's host points; its low word a figure.
  uint8_t name[16];            // The player's profile name.
  u32_be column_count;
  guest::ptr<LeaderboardColumns> columns;
};
GUEST_OFFSET(LeaderboardRow, rank, 8);
GUEST_OFFSET(LeaderboardRow, rating, 16);
GUEST_OFFSET(LeaderboardRow, name, 24);
GUEST_OFFSET(LeaderboardRow, columns, 44);
GUEST_SIZE(LeaderboardRow, 48);

// A board's rows read (the read's first view).
struct LeaderboardResults {
  u32_be board;  // The view (board) id.
  i32_be total;  // The board's rows in all.
  i32_be count;  // The rows read.
  guest::ptr<LeaderboardRow> rows;
};
GUEST_SIZE(LeaderboardResults, 16);

struct LeaderboardRead {
  u32_be view_count;
  guest::ptr<LeaderboardResults> results;
};
GUEST_SIZE(LeaderboardRead, 8);

// A property written with the stats (Xbox Live: XUSER_PROPERTY): an id (its
// data type in the top bits), the type byte and the value (8 bytes; 32-bit
// values in the first four).
struct StatsProperty {
  u32_be id;
  uint8_t unknown_4[4];
  uint8_t type;  // Xbox Live: XUSER_DATA_TYPE_INT32 1, INT64 2.
  uint8_t unknown_9[7];
  uint8_t value[8];

  u32_be& Value32() { return *reinterpret_cast<u32_be*>(value); }
  guest::be<uint64_t>& Value64() { return *reinterpret_cast<guest::be<uint64_t>*>(value); }
};
GUEST_OFFSET(StatsProperty, type, 8);
GUEST_OFFSET(StatsProperty, value, 16);
GUEST_SIZE(StatsProperty, 24);

// The stats read's spec (Xbox Live: XUSER_STATS_SPEC): the view and its
// columns' ids (OnlineRequestWords::kStatsSpec).
struct StatsSpec {
  u32_be view;
  u32_be column_count;
  guest::u16_be columns[3];
};

// ---- The online match ([0x8280FE38], VirtualAlloc'd by OnlineMatch::Make):
// what the online menus ask of the online service and its answers, the time
// attack's session (its steps: OnlineMatch::Step) and its ghost.
struct OnlineMatch {
  // The session steps under way (session_step): the step's request has
  // been made and is waited for.
  enum Step : uint32_t {
    kCreate = 0,
    kJoin = 1,
    kStart = 2,
    kReadStats = 3,
    kWriteStats = 4,
    kRacing = 5,  // The race runs (race_ms counted).
    kEnd = 6,
    kLeave = 7,
    kDelete = 8,
    kReadStatsAfter = 9,
    kUpload = 10,
    kClosed = 11,
  };
  // next_request (-1 none, done by SystemRequest::Check's steps).
  static constexpr int32_t kNoRequest = -1;

  static constexpr uint32_t kGhostBytes = 1334880;

  uint8_t unknown_0[16];
  u32_be join_private[4];  // The session join's private-slot flags (cleared).
  // The stats written to the time attack's session (Xbox Live:
  // XSESSION_VIEW_PROPERTIES and its four properties).
  u32_be write_board;
  u32_be write_property_count;
  guest::ptr<StatsProperty> write_properties;
  uint8_t unknown_44[4];
  StatsProperty written[4];
  u32_be read_pending;  // A board read's request was made (Kind6Menu waits on it).
  i32_be wanted_rank;   // The row the find looks for: by rank when not 0,
  guest::be<uint64_t> wanted_user;  // else by the player's online id.
  i32_be next_request;  // What the mode asks next (kNoRequest none): 0 to 3.
  uint8_t unknown_164[4];
  guest::be<uint64_t> user_id;  // The player's online id (Xbox Live: XUID).
  uint8_t unknown_176[4];
  u32_be status;   // The read's progress: 1 asked, 2 read, 3 none, 4 failed.
  i32_be found_row;  // The row the find found.
  u32_be board;      // The course's board (TimeAttackSetCourse's ids).
  i32_be first_rank;  // A read by rank starts here.
  uint8_t unknown_196[4];
  guest::be<uint64_t> race_time;   // In ms (60 minutes when none).
  guest::be<uint64_t> board_time;  // The player's time on the board (60 minutes when none).
  u32_be car_id;   // The player's car for the time attack.
  i32_be region;   // The profile's region (-1 until read).
  u32_be stats_written;  // The session's stats are all written.
  u32_be privilege;      // The time attack's multiplayer privilege.
  u32_be upload;   // The upload's state: 1 asked, 2 sent, 3 done, 4 failed.
  u32_be unknown_236;  // After a race: the mode opens screen 3.
  u32_be unknown_240;  // After a race: the mode opens the time attack (screen 4).
  uint8_t profile_name[256];  // UTF-16.
  uint8_t ghost_header[52];   // A ghost's first word read (the 4-byte download).
  // Xbox Live: XSTORAGE_DOWNLOAD_TO_MEMORY_RESULTS of the downloads.
  u32_be downloaded_bytes;
  uint8_t unknown_556[16];
  uint8_t unknown_572[516];
  uint8_t ghost[kGhostBytes];  // A ghost downloaded.
  u32_be read_by_user;  // A board read is around the player (else from first_rank).
  u32_be server_path;   // The storage path (UTF-16, new[]'d).
  u32_be session_step;  // Step
  u32_be race_ms;       // The race's time, written with the stats.
  u32_be written_users;  // The stats written so far (by user).
  uint8_t unknown_1335988[12];
};
GUEST_OFFSET(OnlineMatch, join_private, 16);
GUEST_OFFSET(OnlineMatch, write_board, 32);
GUEST_OFFSET(OnlineMatch, written, 48);
GUEST_OFFSET(OnlineMatch, read_pending, 144);
GUEST_OFFSET(OnlineMatch, wanted_user, 152);
GUEST_OFFSET(OnlineMatch, next_request, 160);
GUEST_OFFSET(OnlineMatch, user_id, 168);
GUEST_OFFSET(OnlineMatch, status, 180);
GUEST_OFFSET(OnlineMatch, board, 188);
GUEST_OFFSET(OnlineMatch, race_time, 200);
GUEST_OFFSET(OnlineMatch, car_id, 216);
GUEST_OFFSET(OnlineMatch, privilege, 228);
GUEST_OFFSET(OnlineMatch, unknown_240, 240);
GUEST_OFFSET(OnlineMatch, profile_name, 244);
GUEST_OFFSET(OnlineMatch, ghost_header, 500);
GUEST_OFFSET(OnlineMatch, downloaded_bytes, 552);
GUEST_OFFSET(OnlineMatch, ghost, 1088);
GUEST_OFFSET(OnlineMatch, read_by_user, 1335968);
GUEST_OFFSET(OnlineMatch, session_step, 1335976);
GUEST_OFFSET(OnlineMatch, written_users, 1335984);
GUEST_SIZE(OnlineMatch, 1336000);

// The online layer's words the requests use.
struct OnlineRequestWords {
  static constexpr uint32_t kMatch = 0x8280FE38;  // [it] the OnlineMatch, or 0.
  // The request every call here completes (an OverlappedRecord): 997 while
  // pending.
  static constexpr uint32_t kRequest = 0x826B5D58;
  static constexpr uint32_t kLeaderboard = 0x826B65A0;  // [it] the LeaderboardRead, or 0.
  static constexpr uint32_t kBoard = 0x826B6DB0;        // The board (view) the reads ask for.
  // The stats read's spec (Xbox Live: XUSER_STATS_SPEC: the view, the
  // column count, the column ids).
  static constexpr uint32_t kStatsSpec = 0x826B5FD8;
  // The time attack's session: its handle (-1 none), nonce and info, and
  // its users' count and online ids.
  static constexpr uint32_t kSession = 0x826B6590;
  static constexpr uint32_t kSessionNonce = 0x826B6588;
  static constexpr uint32_t kSessionInfo = 0x826B6120;
  static constexpr uint32_t kSessionUsers = 0x826B6594;
  static constexpr uint32_t kSessionUserIds = 0x826B5EA0;
  // The ghost uploaded (packed from the replay at [0x826B5830]) and the
  // storage item's name (UTF-16).
  static constexpr uint32_t kUploadGhost = 0x8280FE50;
  static constexpr uint32_t kGhostItemName = 0x826280A0;
};

// The online layer's net state calls (Network::SetState, sub_82149B80).
struct OnlineState {
  static constexpr uint32_t kRankingDone = 4109;
  static constexpr uint32_t kBoardRead = 4110;
  static constexpr uint32_t kSessionDone = 4111;
  static constexpr uint32_t kReadBoard = 4112;
  static constexpr uint32_t kLeft = 4113;
};

// Set when the online play goes back to the session room: a lost-session
// notice closed with a new session search (mode_tick.cpp); after a race the
// online mode opens the room (Type12Screen7) when 1, else the results.
constexpr uint32_t kOnlineBackToRoom = 0x8280F124;

// ---- online_requests.cpp

// OnlineMatch::Region (sub_8228E830): the profile's region, read once.
int32_t OnlineMatchRegion();
// Leaderboard::Rank (sub_8228E860): the player's rank on the board read, 0
// when not on it; -1 with no read.
int32_t LeaderboardRank();
// OnlineMatch::Reset (sub_8228E8D8): the player's online id and profile name.
void OnlineMatchReset(guest::Guest& g);
// OnlineMatch::Init (sub_8228E978) and Release (sub_8228EA20).
void OnlineMatchInit(guest::Guest& g, OnlineMatch* match);
void OnlineMatchRelease(guest::Guest& g, OnlineMatch* match);
// OnlineMatch::Make (sub_8228FA58) and Free (sub_8228FAB0): the match at
// [0x8280FE38].
void OnlineMatchMake(guest::Guest& g);
void OnlineMatchFree(guest::Guest& g);
// Leaderboard::SetUpSpec (sub_8228F9E8): the board's spec (three columns).
void LeaderboardSetUpSpec();
// Leaderboard::Read (sub_82290050): a board read around `user_id` (when not
// 0), else from `first_rank`; 100 rows.
void LeaderboardReadBoard(guest::Guest& g, OnlineMatch* match, int32_t first_rank, uint64_t user_id);
// Leaderboard::Finish (sub_8228F6E8): a ghost download has completed whole.
bool LeaderboardGhostDownloaded(guest::Guest& g, OnlineMatch* match);
// OnlineRequest::Done (sub_8228F768): no request is pending.
bool OnlineRequestDone();
// Leaderboard::DownloadGhostHeader and DownloadGhost (sub_8228F788,
// sub_8228F8C0): `user_id`'s ghost from the board's storage. True when the
// download was started.
bool LeaderboardDownloadGhostHeader(guest::Guest& g, OnlineMatch* match, uint64_t user_id);
bool LeaderboardDownloadGhost(guest::Guest& g, OnlineMatch* match, uint64_t user_id);
// Network::SetLiveState (sub_8228FB50): a net state and its request.
void OnlineSetState(guest::Guest& g, uint32_t state);
// SystemRequest::Check's steps by the net state (race_loading.cpp): 0
// (sub_8228FCD8), 4113 (sub_8228EB10), 4110 (sub_8228FD88), 4111
// (sub_82290360), 4109 (sub_82290638) and 4112 (sub_8228EF00: 0, or the
// request's error); SystemRequest::Answer's 4112 (sub_8228F3D0). The
// Answer's other kinds only print (compiled out).
void OnlineRequestCheckIdle(guest::Guest& g, OnlineMatch* match);
void OnlineRequestCheckLeft(guest::Guest& g, OnlineMatch* match);
void OnlineRequestCheckBoardRead(guest::Guest& g, OnlineMatch* match);
void OnlineRequestCheckSession(guest::Guest& g, OnlineMatch* match);
void OnlineRequestCheckRanking(guest::Guest& g, OnlineMatch* match);
int32_t OnlineRequestCheckReadBoard(guest::Guest& g, OnlineMatch* match);
void OnlineRequestAnswerReadBoard(guest::Guest& g, OnlineMatch* match);
// Leaderboard::ShowCard (sub_8228FB08): the row's player's card.
void LeaderboardShowCard(guest::Guest& g, uint32_t row);

}  // namespace game
