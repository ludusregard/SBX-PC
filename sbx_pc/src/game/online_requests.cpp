// The online mode's requests: the online match
// ([0x8280FE38]) and what the online menus ask through it (SystemRequest::
// Check and Answer's steps, race_loading.cpp), the time attack's session
// steps, the leaderboard reads and the ghost download and upload. Each online
// service call completes in the one request record (0x826B5D58); the game
// polls it. The Xbox Live names of the calls are noted as they are made.

#include "game/online_requests.h"

#include "game/memory.h"
#include "game/menu.h"
#include "game/part_catalog.h"
#include "game/system_events.h"
#include "game/system_library.h"
#include "game/files.h"
#include "game/save_screen.h"
#include "game/threads.h"
#include "game/xapi.h"
#include "base/log.h"
#include "hooks/packages.h"
#include "hooks/unlock_cut_cars.h"
#include "launcher/car_addons.h"
#include "online/offline_answers.h"
#include "online/sessions.h"
#include "online/sockets.h"
#include "online/stats.h"

#include <cstring>

#define SBX_ONLINE_REQUESTS_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                   \
  guest::Guest g(ctx, base);

namespace game {

using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::StackFrame;

namespace {

using Words = OnlineRequestWords;

constexpr uint32_t kNetState = 0x826B6574;    // Network::SetState's word.
constexpr uint32_t kLocalRegion = 0x826B6D50;  // The profile's region (property 0x10000002).
constexpr uint32_t kOnlineUsers = 0x826B741C;  // A bit per user signed in online.
constexpr uint32_t kReplay = 0x826B5830;        // [it] the replay of the last race.
constexpr uint32_t kNoSession = 0xFFFFFFFF;
constexpr uint32_t kNoTime = 3600000;         // 60 minutes, in ms.
constexpr uint32_t kRowsRead = 100;           // A board read's rows.
constexpr uint32_t kInsufficientBuffer = 122;  // Xbox Live: ERROR_INSUFFICIENT_BUFFER
constexpr uint32_t kSignedInOnline = 2;      // Xbox Live: eXUserSigninState_SignedInToLive
constexpr int32_t kSessionGone = int32_t(0x80159002);  // Xbox Live: the session no longer exists.
constexpr uint32_t kPerTitleStorage = 1;     // Xbox Live: XSTORAGE_FACILITY_PER_TITLE
constexpr uint32_t kMatchBytes = sizeof(OnlineMatch);
constexpr uint32_t kMemCommit = 0x1000;
constexpr uint32_t kPageReadWrite = 4;
constexpr uint32_t kMemRelease = 0x8000;
constexpr uint32_t kCreateUsesStats = 4;    // Xbox Live: XSESSION_CREATE_USES_STATS
constexpr uint32_t kGameTypeContext = 0x800A;  // Xbox Live: X_CONTEXT_GAME_TYPE
constexpr uint32_t kGameTypeRanked = 1;        // Xbox Live: X_CONTEXT_GAME_TYPE_RANKED
constexpr uint32_t kPressedSlot = 10;          // The action mapper's: pressed this tick.

// The written stats' property ids and types.
constexpr uint32_t kTimeProperty = 0x20000006;
constexpr uint32_t kTimeLeftProperty = 0x20000009;
constexpr uint32_t kRegionProperty = 0x1000000B;
constexpr uint32_t kCarProperty = 0x1000000C;
constexpr uint8_t kInt32 = 1;  // Xbox Live: XUSER_DATA_TYPE_INT32
constexpr uint8_t kInt64 = 2;  // Xbox Live: XUSER_DATA_TYPE_INT64

u32_be& Global(uint32_t address) { return *At<u32_be>(address); }
OnlineMatch* Match() { return reinterpret_cast<OnlineMatch*>(guest::Host(Global(Words::kMatch))); }
OverlappedRecord* Request() { return At<OverlappedRecord>(Words::kRequest); }
bool Pending() { return Request()->result == OverlappedRecord::kPending; }
void ClearRequest() { std::memset(Request(), 0, sizeof(OverlappedRecord)); }
LeaderboardResults* Board() { return At<LeaderboardRead>(Global(Words::kLeaderboard))->results; }
LeaderboardRow* RowOf(LeaderboardResults* board, uint32_t index) {
  return guest::Element<LeaderboardRow>(board->rows.address, index);
}
uint32_t Player() { return Global(kPlayerEntryIndex); }

// The local console's users ([0x826B7130]): a signed-in slot's online id
// and profile name, addressed as the game does.
uint32_t UserIdAddress(uint32_t slot) {
  return NetPlayers::kAddress + uint32_t(offsetof(NetPlayers, user_ids)) + 8 * slot;
}
uint32_t UserNameAddress(uint32_t slot) {
  return NetPlayers::kAddress + uint32_t(offsetof(NetPlayers, names)) + 32 * slot;
}
uint64_t SessionUserId(uint32_t index) {
  return *At<guest::be<uint64_t>>(Words::kSessionUserIds + 8 * index);
}

// Network::SetState (sub_82149B80, wrapped by the online layer).
void SetNetState(Guest& g, uint32_t state) { sbx::online::NetStateSet(g, state); }
// Xbox Live: XGetOverlappedExtendedError of the request.
int32_t RequestError(Guest& g) { return int32_t(threads::SystemOverlappedExtendedError(g, At<OverlappedRecord>(Words::kRequest))); }
void DeleteArray(Guest& g, uint32_t block) {
  memory::OperatorDeleteArray(g, block);
}  // operator delete[]
uint32_t NewArray(Guest& g, uint32_t bytes) {
  return memory::OperatorNewArray(g, bytes);
}  // operator new[]

// The board read freed.
void FreeBoard(Guest& g) {
  if (Global(Words::kLeaderboard) != 0) {
    DeleteArray(g, Global(Words::kLeaderboard));
    Global(Words::kLeaderboard) = 0;
  }
}

// The session closed: deleted (Xbox Live: XSessionDelete without a request)
// and its handle closed.
void CloseSession(Guest& g) {
  if (Global(Words::kSession) == kNoSession) {
    return;
  }
  sbx::online::SessionDelete(g, uint32_t(Global(Words::kSession)), 0u);  // Xbox Live: XSessionDelete
  game::files::CloseAnyHandle(g, uint32_t(Global(Words::kSession)));      // CloseHandle
  Global(Words::kSession) = kNoSession;
}

// The storage path of the board's ghosts (UTF-16, new[]'d into
// match->server_path), as Xbox Live's XStorageBuildServerPath(ByXuid) give
// it: first its length, then the path. `build` makes the call with the path
// buffer (0 for the length). False when the first call fails.
template <typename Build>
bool BuildServerPath(Guest& g, OnlineMatch* match, const StackFrame& frame, Build build) {
  constexpr uint32_t kLength = 80;
  constexpr uint32_t kBoardId = 84;
  *At<u32_be>(frame.Local(kBoardId)) = Global(Words::kBoard);
  if (match->server_path != 0) {
    DeleteArray(g, match->server_path);
  }
  match->server_path = 0;
  if (build(frame.Local(kBoardId), 0u, frame.Local(kLength)) != 0) {
    return false;
  }
  const uint32_t length = *At<u32_be>(frame.Local(kLength));
  const uint32_t path = NewArray(g, length <= 0x7FFFFFFFu ? length * 2 : 0xFFFFFFFFu);
  match->server_path = path;
  build(frame.Local(kBoardId), path, frame.Local(kLength));
  return true;
}

// A ghost of `user_id`'s from the board's storage into `buffer` (Xbox Live:
// XStorageDownloadToMemory). True when the download was started.
bool DownloadGhost(Guest& g, OnlineMatch* match, uint64_t user_id, uint32_t bytes, uint8_t* buffer,
                   bool clear_header) {
  if (Pending()) {
    return false;
  }
  StackFrame frame(g.ctx, 144);
  const bool built = BuildServerPath(g, match, frame, [&](uint32_t board, uint32_t path, uint32_t length) {
    // Xbox Live: XStorageBuildServerPathByXuid
    return sbx::online::StorageBuildServerPath(g, user_id, kPerTitleStorage, board, 4u, 0u, path, length);
  });
  if (!built) {
    return false;
  }
  std::memset(&match->downloaded_bytes, 0, 20);
  ClearRequest();
  if (clear_header) {
    std::memset(match->ghost_header, 0, sizeof(match->ghost_header));
  }
  // Xbox Live: XStorageDownloadToMemory
  const uint32_t result = sbx::online::offline::TransferStorage(g, false, uint32_t(match->server_path),
                                                                At<OverlappedRecord>(Words::kRequest));
  return result == OverlappedRecord::kPending;
}

// XUserReadStats of the session's users on the board (its first call for
// the size), the read made the match's step.
void ReadSessionStats(Guest& g, OnlineMatch* match, uint32_t frame_bytes, uint32_t step) {
  constexpr uint32_t kSize = 80;
  StackFrame frame(g.ctx, frame_bytes);
  LeaderboardSetUpSpec();
  *At<u32_be>(frame.Local(kSize)) = 0;
  // Xbox Live: XUserReadStats, for the results' size.
  if (sbx::online::UserReadStats(g, 0u, uint32_t(Global(Words::kSessionUsers)),
                                 Words::kSessionUserIds, 1u, Words::kStatsSpec, frame.Local(kSize),
                                 0u, 0u) != kInsufficientBuffer) {
    SetNetState(g, OnlineState::kRankingDone);
    return;
  }
  const uint32_t results = NewArray(g, *At<u32_be>(frame.Local(kSize)));
  Global(Words::kLeaderboard) = results;
  ClearRequest();
  // Xbox Live: XUserReadStats
  if (sbx::online::UserReadStats(g, 0u, uint32_t(Global(Words::kSessionUsers)),
                                 Words::kSessionUserIds, 1u, Words::kStatsSpec, frame.Local(kSize),
                                 results, Words::kRequest) != OverlappedRecord::kPending) {
    SetNetState(g, OnlineState::kRankingDone);
  }
  match->session_step = step;
}

// ---- The time attack's session steps (each makes its request and becomes
// the step waited for)

// OnlineMatch::CreateSession (sub_8228EB68): Xbox Live: XSessionCreate of a
// ranked game with stats, for the menu player.
void CreateSession(Guest& g, OnlineMatch* match) {
  const uint32_t player = Player();
  ClearRequest();
  game::xapi::SetUserContext(g, player, kGameTypeContext, kGameTypeRanked);  // Xbox Live: XUserSetContext
  if (sbx::online::SessionCreate(g, kCreateUsesStats, player, 1u, 0u, Words::kSessionNonce,
                                 Words::kSessionInfo, Words::kRequest,
                                 Words::kSession) != OverlappedRecord::kPending) {  // Xbox Live: XSessionCreate
    SetNetState(g, OnlineState::kRankingDone);
  }
  match->session_step = OnlineMatch::kCreate;
}

// OnlineMatch::JoinSession (sub_8228EC08): the menu player the session's one
// user (Xbox Live: XSessionJoinRemote).
void JoinSession(Guest& g, OnlineMatch* match) {
  Global(Words::kSessionUsers) = 0;
  for (u32_be& slot : match->join_private) {
    slot = 0;
  }
  const uint32_t player = Player();
  const uint32_t index = Global(Words::kSessionUsers);
  Global(Words::kSessionUsers) = 1;
  *At<guest::be<uint64_t>>(Words::kSessionUserIds + 8 * index) =
      uint64_t(*At<guest::be<uint64_t>>(UserIdAddress(player)));
  ClearRequest();
  // XSessionJoinRemote (the session, the ids and slots not read)
  if (sbx::online::offline::UpdateSession(g, At<OverlappedRecord>(Words::kRequest)) != OverlappedRecord::kPending) {
    SetNetState(g, OnlineState::kRankingDone);
  }
  match->session_step = OnlineMatch::kJoin;
}

// OnlineMatch::StartSession (sub_8228ECD0): Xbox Live: XSessionStart.
void StartSession(Guest& g, OnlineMatch* match) {
  ClearRequest();
  if (sbx::online::SessionStart(g, uint32_t(Global(Words::kSession)), 0u, Words::kRequest) !=
      OverlappedRecord::kPending) {
    SetNetState(g, OnlineState::kRankingDone);
  }
  match->session_step = OnlineMatch::kStart;
}

// OnlineMatch::EndSession (sub_8228ED50): the board read freed; Xbox Live:
// XSessionEnd. Without a session (or the call failing) the session is
// closed.
void EndSession(Guest& g, OnlineMatch* match) {
  FreeBoard(g);
  if (Global(Words::kSession) == kNoSession) {
    match->session_step = OnlineMatch::kClosed;
    return;
  }
  match->session_step = OnlineMatch::kEnd;
  ClearRequest();
  if (sbx::online::offline::UpdateSession(g, At<OverlappedRecord>(Words::kRequest)) !=
      OverlappedRecord::kPending) {  // XSessionEnd
    match->session_step = OnlineMatch::kClosed;
  }
}

// OnlineMatch::LeaveSession (sub_8228EDF0): Xbox Live: XSessionLeaveRemote
// of the session's users.
void LeaveSession(Guest& g, OnlineMatch* match) {
  if (Global(Words::kSession) == kNoSession) {
    match->session_step = OnlineMatch::kClosed;
    return;
  }
  match->session_step = OnlineMatch::kLeave;
  ClearRequest();
  // XSessionLeaveRemote (the session and ids not read)
  if (sbx::online::offline::LeaveSession(g, At<OverlappedRecord>(Words::kRequest)) != OverlappedRecord::kPending) {
    match->session_step = OnlineMatch::kClosed;
  }
}

// OnlineMatch::DeleteSession (sub_8228EE80): Xbox Live: XSessionDelete.
void DeleteSession(Guest& g, OnlineMatch* match) {
  if (Global(Words::kSession) == kNoSession) {
    match->session_step = OnlineMatch::kClosed;
    return;
  }
  match->session_step = OnlineMatch::kDelete;
  ClearRequest();
  if (sbx::online::SessionDelete(g, uint32_t(Global(Words::kSession)),
                                 Words::kRequest) != OverlappedRecord::kPending) {
    match->session_step = OnlineMatch::kClosed;
  }
}

// OnlineMatch::ReadStats and ReadStatsAfter (sub_8228FDE8, sub_82290148):
// the session users' rows on the board, before the race and after it.
void ReadStats(Guest& g, OnlineMatch* match) { ReadSessionStats(g, match, 144, OnlineMatch::kReadStats); }
void ReadStatsAfter(Guest& g, OnlineMatch* match) {
  StackFrame frame(g.ctx, 16);  // The original's 160 with ReadSessionStats' 144.
  FreeBoard(g);
  ReadSessionStats(g, match, 144, OnlineMatch::kReadStatsAfter);
}

// OnlineMatch::WriteStats (sub_8228FEC8): `first` sets up the stats (the
// race's time, the time left of 60 minutes, the region and the car) and the
// session's first user; else the next user's are written (Xbox Live:
// XSessionWriteStats), and after the last the session ends.
void WriteStats(Guest& g, OnlineMatch* match, bool first) {
  if (first) {
    match->stats_written = 0;
    ClearRequest();
    const uint32_t region = uint32_t(match->region);
    const uint32_t car = match->car_id;
    const uint32_t race_ms = match->race_ms;
    match->written_users = 0;
    *reinterpret_cast<u32_be*>(match->written[2].value) = region;
    *reinterpret_cast<u32_be*>(match->written[3].value) = car;
    match->written[0].id = kTimeProperty;
    match->write_properties = &match->written[0];
    match->write_board = Global(Words::kBoard);
    match->write_property_count = 4;
    match->written[0].type = kInt64;
    match->written[1].type = kInt64;
    match->written[2].id = kRegionProperty;
    match->written[2].type = kInt32;
    match->written[1].id = kTimeLeftProperty;
    match->session_step = OnlineMatch::kWriteStats;
    match->written[3].id = kCarProperty;
    match->written[3].type = kInt32;
    *reinterpret_cast<guest::be<uint64_t>*>(match->written[0].value) = uint64_t(race_ms);
    *reinterpret_cast<guest::be<uint64_t>*>(match->written[1].value) = uint64_t(uint32_t(kNoTime - race_ms));
    return;
  }
  if (match->written_users < Global(Words::kSessionUsers)) {
    ClearRequest();
    // Xbox Live: XSessionWriteStats of the board's view (write_board, its
    // property count and properties).
    if (sbx::online::SessionWriteStats(g, uint32_t(Global(Words::kSession)),
                                       SessionUserId(match->written_users), 1u,
                                       AddressOf(&match->write_board), Words::kRequest) !=
        OverlappedRecord::kPending) {
      SetNetState(g, OnlineState::kRankingDone);
    }
    match->written_users = match->written_users + 1;
    return;
  }
  SetNetState(g, OnlineState::kRankingDone);
  EndSession(g, match);
  match->stats_written = 1;
}

// OnlineMatch::UploadGhost (sub_822903D8): the last race's replay packed and
// uploaded as the player's ghost (Xbox Live: XStorageUploadFromMemory). The
// upload word steps from 0 (asked once) to 1 (waits); at 3 it's done. True
// when the upload was started.
bool UploadGhost(Guest& g, OnlineMatch* match) {
  const uint32_t upload = match->upload;
  if (upload == 0) {
    match->upload = 1;
    return false;
  }
  if (upload == 1) {
    return false;
  }
  bool started = false;
  // An unranked run (an addon car, a cut car with unlock_cut_cars off, a
  // gameplay mod) uploads no ghost: the session goes on as after a failed upload.
  const launcher::cars::Ranked ranked = launcher::cars::RankedRun(
      int32_t(uint32_t(match->car_id)), hooks::CutCars_Unlocked(), packages::GameplayBaseline(),
      game::part_catalog::SelectedCarHasGameplayPart());
  if (upload != 3 && ranked != launcher::cars::Ranked::kYes) {
    SBX_LOG_INFO("online: no ghost upload: {}", launcher::cars::RankedReason(ranked));
  } else if (upload != 3) {
    StackFrame frame(g.ctx, 144);
    const uint32_t player = Player();
    const bool built = BuildServerPath(g, match, frame, [&](uint32_t board, uint32_t path, uint32_t length) {
      // Xbox Live: XStorageBuildServerPath (of the player's own)
      return sbx::online::StorageBuildServerPath(g, uint64_t(*At<guest::be<uint64_t>>(UserIdAddress(player))),
                                                 kPerTitleStorage, board, 4u, 0u, path, length);
    });
    if (!built) {
      return false;
    }
    ClearRequest();
    ReplayCopyFrom(g, At<Replay>(Words::kUploadGhost), At<Replay>(uint32_t(Global(kReplay))));
    started = sbx::online::offline::TransferStorage(g, true, uint32_t(match->server_path),
                                                    At<OverlappedRecord>(Words::kRequest)) ==
              OverlappedRecord::kPending;  // XStorageUploadFromMemory
  }
  match->session_step = OnlineMatch::kUpload;
  return started;
}

// OnlineMatch::StepSession (sub_82290248): the session's first steps, once
// the request waited for has completed: create, join, start, read, then the
// race (its time from 0); the stats' writes go on one user at a time. A
// session gone starts the race too; another failure closes the session.
void StepSession(Guest& g, OnlineMatch* match) {
  if (Pending()) {
    return;
  }
  const int32_t error = RequestError(g);
  if (error >= 0) {
    switch (uint32_t(match->session_step)) {
      case OnlineMatch::kCreate:
        JoinSession(g, match);
        return;
      case OnlineMatch::kJoin:
        StartSession(g, match);
        return;
      case OnlineMatch::kStart:
        ReadStats(g, match);
        return;
      case OnlineMatch::kReadStats:
        match->session_step = OnlineMatch::kRacing;
        match->race_ms = 0;
        return;
      case OnlineMatch::kWriteStats:
        WriteStats(g, match, false);
        return;
      default:
        return;
    }
  }
  if (error == kSessionGone) {
    match->session_step = OnlineMatch::kRacing;
    match->race_ms = 0;
    return;
  }
  CloseSession(g);
  SetNetState(g, OnlineState::kRankingDone);
}

// OnlineMatch::StepSessionEnd (sub_82290540): the session's last steps:
// ended, the stats read again, the ghost uploaded, left, deleted, closed. A
// failure closes the session.
void StepSessionEnd(Guest& g, OnlineMatch* match) {
  if (Pending()) {
    return;
  }
  if (RequestError(g) < 0) {
    CloseSession(g);
    match->session_step = OnlineMatch::kClosed;
    return;
  }
  switch (uint32_t(match->session_step)) {
    case OnlineMatch::kEnd:
      ReadStatsAfter(g, match);
      break;
    case OnlineMatch::kLeave:
      DeleteSession(g, match);
      break;
    case OnlineMatch::kDelete:
      game::files::CloseAnyHandle(g, uint32_t(Global(Words::kSession)));  // CloseHandle
      Global(Words::kSession) = kNoSession;
      match->session_step = OnlineMatch::kClosed;
      break;
    case OnlineMatch::kReadStatsAfter:
      UploadGhost(g, match);
      break;
    case OnlineMatch::kUpload:
      LeaveSession(g, match);
      break;
    default:
      break;
  }
}

}  // namespace

// ---- SystemRequest::Check's steps, by the net state

// Net state 0 (sub_8228FCD8): cancel pressed holds the pad reader (once);
// the request ends (4113) and the match is reset.
void OnlineRequestCheckIdle(Guest& g, OnlineMatch* match) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so callees' frames sit as they did.
  ActionMapperEntry* entry = guest::Element<ActionMapperEntry>(kMapperEntries, Player());
  if (entry->disabled != 1 &&
      (g.CallVirtual(entry->mapper.get(), kPressedSlot, uint32_t(kMenuCancel)) & 0xFF) != 0 &&
      Global(kPadReadHolds) == 0 && Global(kPadReadHolds + 4) == 0) {
    Global(kPadReadHolds + 4) = 1;
  }
  SetNetState(g, OnlineState::kLeft);
  OnlineMatchReset(g);
  match->next_request = OnlineMatch::kNoRequest;
}

// Net state 4113 (sub_8228EB10): request 0 closes the session and ends
// (4109).
void OnlineRequestCheckLeft(Guest& g, OnlineMatch* match) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so callees' frames sit as they did.
  if (match->next_request == 0) {
    match->session_step = OnlineMatch::kClosed;
    SetNetState(g, OnlineState::kRankingDone);
  }
  match->next_request = OnlineMatch::kNoRequest;
}

// Net state 4110 (sub_8228FD88): request 0 starts the session (4111), 1
// ends (4109).
void OnlineRequestCheckBoardRead(Guest& g, OnlineMatch* match) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so callees' frames sit as they did.
  const uint32_t request = uint32_t(match->next_request);
  if (request == 0) {
    SetNetState(g, OnlineState::kSessionDone);
    CreateSession(g, match);
  } else if (request == 1) {
    SetNetState(g, OnlineState::kRankingDone);
  }
  match->next_request = OnlineMatch::kNoRequest;
}

// Net state 4111 (sub_82290360): the session's first steps; in the race,
// request 1 writes the stats with the race's time.
void OnlineRequestCheckSession(Guest& g, OnlineMatch* match) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so callees' frames sit as they did.
  if (match->session_step != OnlineMatch::kRacing) {
    StepSession(g, match);
    return;
  }
  if (match->next_request == 1) {
    match->race_ms = uint32_t(uint64_t(match->race_time));
    WriteStats(g, match, true);
  }
  match->next_request = OnlineMatch::kNoRequest;
}

// Net state 4109 (sub_82290638): the session's last steps; once closed, the
// next request: 0 a board read (4110), 1 leave (4113), 2 read the board
// (4112: around the player, or from the first rank), 3 net state 0.
void OnlineRequestCheckRanking(Guest& g, OnlineMatch* match) {
  guest::StackFrame frame(g.ctx, 96);  // The original's, so callees' frames sit as they did.
  if (match->session_step != OnlineMatch::kClosed) {
    StepSessionEnd(g, match);
    return;
  }
  match->upload = 0;
  switch (uint32_t(match->next_request)) {
    case 0:
      SetNetState(g, OnlineState::kBoardRead);
      break;
    case 1:
      SetNetState(g, OnlineState::kLeft);
      break;
    case 2:
      SetNetState(g, OnlineState::kReadBoard);
      Global(Words::kBoard) = match->board;
      if (match->read_by_user != 0) {
        LeaderboardReadBoard(g, match, 0, match->user_id);
      } else {
        LeaderboardReadBoard(g, match, match->first_rank, 0);
      }
      break;
    case 3:
      SetNetState(g, 0);
      break;
    default:
      break;
  }
  match->next_request = OnlineMatch::kNoRequest;
}

// Net state 4112 (sub_8228EF00): the board read's row found (by rank, or
// the player's online id) once its request completes; a failure gives its
// error (negative). With no read made, request 0 ends (4109).
int32_t OnlineRequestCheckReadBoard(Guest& g, OnlineMatch* match) {
  if (Pending()) {
    return 0;
  }
  if (match->read_pending == 0) {
    if (match->next_request == 0) {
      SetNetState(g, OnlineState::kRankingDone);
    }
    match->next_request = OnlineMatch::kNoRequest;
    return 0;
  }
  const int32_t error = RequestError(g);
  if (error < 0) {
    match->status = 4;
    return error;
  }
  match->found_row = 0;
  LeaderboardResults* board = Board();
  const uint32_t count = uint32_t(board->count);
  const uint32_t wanted_rank = uint32_t(match->wanted_rank);
  for (uint32_t i = 0; i < count; i++) {
    LeaderboardRow* row = RowOf(board, i);
    const bool found = wanted_rank != 0 ? uint32_t(row->rank) == wanted_rank
                                        : uint64_t(row->user_id) == uint64_t(match->wanted_user);
    if (found) {
      match->found_row = int32_t(i);
      break;
    }
  }
  match->read_pending = 0;
  return 0;
}

// SystemRequest::Answer's 4112 (sub_8228F3D0): the board read's answer: 1
// waiting, 4 failed, 3 no rows, else 2 with the player's time on the board
// kept. (Its debug lines are compiled out.)
void OnlineRequestAnswerReadBoard(Guest& g, OnlineMatch* match) {
  if (Pending()) {
    match->status = 1;
    return;
  }
  if (RequestError(g) < 0) {
    match->status = 4;
    return;
  }
  LeaderboardResults* board = Board();
  const uint32_t count = uint32_t(board->count);
  if (count == 0) {
    match->status = 3;
    return;
  }
  for (uint32_t i = 0; i < count; i++) {
    LeaderboardRow* row = RowOf(Board(), i);
    if (uint64_t(row->user_id) == uint64_t(match->user_id)) {
      match->board_time = uint64_t(row->columns->column[0].value);
    }
  }
  match->status = 2;
}


// ---- Shared

int32_t OnlineMatchRegion() {
  if (Match()->region == -1) {
    Match()->region = int32_t(Global(kLocalRegion));
  }
  return Match()->region;
}

int32_t LeaderboardRank() {
  if (Global(Words::kLeaderboard) == 0) {
    return -1;
  }
  LeaderboardResults* board = Board();
  int32_t rank = 0;
  const uint32_t count = uint32_t(board->count);
  if (count != 0) {
    const uint64_t user_id = Match()->user_id;
    for (uint32_t i = 0; i < count; i++) {
      LeaderboardRow* row = RowOf(board, i);
      if (uint64_t(row->user_id) == user_id) {
        rank = row->rank;
        break;
      }
    }
  }
  return rank - 1;
}

void OnlineMatchReset(Guest& g) {
  StackFrame frame(g.ctx, 112);
  Match()->user_id = uint64_t(*At<guest::be<uint64_t>>(UserIdAddress(Player())));
  // MultiByteToWideChar (sub_82294168) of the profile name.
  game::xapi::WideCharToMultiByte(g, 0u, UserNameAddress(Player()), -1, AddressOf(Match()->profile_name), 256u, nullptr);
  Match()->region = int32_t(Global(kLocalRegion));
}

void OnlineMatchInit(Guest& g, OnlineMatch* match) {
  StackFrame frame(g.ctx, 112);
  Global(kNetState) = 0;
  match->next_request = 0;
  Global(Words::kLeaderboard) = 0;
  match->status = 0;
  match->board = 1;
  match->stats_written = 0;
  match->board_time = kNoTime;
  match->race_time = kNoTime;
  match->car_id = 0;
  match->region = -1;
  match->read_pending = 0;
  match->privilege = 0;
  match->upload = 0;
  match->first_rank = 1;
  match->user_id = 0;
  match->unknown_236 = 0;
  match->unknown_240 = 0;
  match->read_by_user = 1;
  match->server_path = 0;
  game::xapi::FillMemory(AddressOf(match->profile_name), 0u, 256u);  // memset (the system library's)
}

void OnlineMatchRelease(Guest& g, OnlineMatch* match) {
  if (match->server_path != 0) {
    memory::OperatorDelete(g, uint32_t(match->server_path));  // operator delete
    match->server_path = 0;
  }
  FreeBoard(g);
}

void OnlineMatchMake(Guest& g) {
  StackFrame frame(g.ctx, 96);
  if (Global(Words::kMatch) != 0) {
    return;
  }
  const uint32_t match = memory::AllocateVirtual(g, 0u, kMatchBytes, kMemCommit, kPageReadWrite);  // VirtualAlloc
  Global(Words::kMatch) = match;
  OnlineMatchInit(g, reinterpret_cast<OnlineMatch*>(guest::Host(match)));
}

void OnlineMatchFree(Guest& g) {
  StackFrame frame(g.ctx, 96);
  if (Global(Words::kMatch) == 0) {
    return;
  }
  OnlineMatchRelease(g, Match());
  memory::FreeVirtual(g, uint32_t(Global(Words::kMatch)), 0u, kMemRelease);  // VirtualFree
  Global(Words::kMatch) = 0;
}

void LeaderboardSetUpSpec() {
  StatsSpec* spec = At<StatsSpec>(Words::kStatsSpec);
  const uint32_t board = Global(Words::kBoard);
  spec->view = board;
  if (board - 1 > 15) {
    return;
  }
  spec->column_count = 3;
  spec->columns[0] = 1;
  spec->columns[1] = 2;
  spec->columns[2] = 3;
}

void LeaderboardReadBoard(Guest& g, OnlineMatch* match, int32_t first_rank, uint64_t user_id) {
  constexpr uint32_t kSize = 80;
  constexpr uint32_t kHandle = 84;
  constexpr uint32_t kFailed = 4;
  StackFrame frame(g.ctx, 144);
  if (sbx::online::UserSigninState(g, Player()) != kSignedInOnline) {  // Xbox Live: XUserGetSigninState
    match->status = kFailed;
  }
  FreeBoard(g);
  LeaderboardSetUpSpec();
  uint32_t result;
  if (first_rank != 0) {
    // Xbox Live: XUserCreateStatsEnumeratorByRank
    result = sbx::online::UserCreateStatsEnumeratorByRank(g, 0u, uint32_t(first_rank), kRowsRead, 1u,
                                                          Words::kStatsSpec, frame.Local(kSize),
                                                          frame.Local(kHandle));
  } else {
    // Xbox Live: XUserCreateStatsEnumeratorByXuid
    result = sbx::online::UserCreateStatsEnumeratorByXuid(g, 0u, user_id, kRowsRead, 1u,
                                                          Words::kStatsSpec, frame.Local(kSize),
                                                          frame.Local(kHandle));
  }
  if (result != 0) {
    match->status = kFailed;
    return;
  }
  const uint32_t results = NewArray(g, *At<u32_be>(frame.Local(kSize)));
  Global(Words::kLeaderboard) = results;
  ClearRequest();
  // Xbox Live: XEnumerate
  if (sbx::online::Enumerate(g, uint32_t(*At<u32_be>(frame.Local(kHandle))), results,
                             uint32_t(*At<u32_be>(frame.Local(kSize))), 0u,
                             Words::kRequest) != OverlappedRecord::kPending) {
    match->status = kFailed;
    return;
  }
  match->read_pending = 1;
}

bool LeaderboardGhostDownloaded(Guest& g, OnlineMatch* match) {
  if (Pending()) {
    return false;
  }
  if (RequestError(g) < 0) {
    return false;
  }
  return match->downloaded_bytes == OnlineMatch::kGhostBytes;
}

bool OnlineRequestDone() { return !Pending(); }

bool LeaderboardDownloadGhostHeader(Guest& g, OnlineMatch* match, uint64_t user_id) {
  return DownloadGhost(g, match, user_id, 4, match->ghost_header, true);
}

bool LeaderboardDownloadGhost(Guest& g, OnlineMatch* match, uint64_t user_id) {
  return DownloadGhost(g, match, user_id, OnlineMatch::kGhostBytes, match->ghost, false);
}

void OnlineSetState(Guest& g, uint32_t state) {
  StackFrame frame(g.ctx, 96);
  switch (state) {
    case OnlineState::kRankingDone:
      SetNetState(g, OnlineState::kRankingDone);
      break;
    case OnlineState::kSessionDone:
      SetNetState(g, OnlineState::kSessionDone);
      CreateSession(g, Match());
      break;
    case OnlineState::kReadBoard:
      SetNetState(g, OnlineState::kReadBoard);
      Global(Words::kBoard) = Match()->board;
      Match()->status = 0;
      break;
    default:
      break;
  }
}

void LeaderboardShowCard(Guest& g, uint32_t row) {
  const uint32_t player = Player();
  const uint32_t shift = player & 63;
  const uint32_t bit = shift < 32 ? 1u << shift : 0;
  if ((bit & Global(kOnlineUsers)) == 0) {
    return;
  }
  // Xbox Live: XShowGamerCardUI
  system_library::ShowProfileCard(player, uint64_t(RowOf(Board(), row)->user_id));
}

}  // namespace game

// ---- Overrides

namespace {
game::OnlineMatch* MatchAt(uint32_t address) { return reinterpret_cast<game::OnlineMatch*>(guest::Host(address)); }
}  // namespace

// OnlineMatch::Region: returns r3.
extern "C" GUEST_FUNC(sub_8228E830) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228E830)
  ctx.r3.s64 = game::OnlineMatchRegion();
}

// Leaderboard::Rank: returns r3.
extern "C" GUEST_FUNC(sub_8228E860) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228E860)
  ctx.r3.s64 = game::LeaderboardRank();
}

// OnlineMatch::Reset: returns 1.
extern "C" GUEST_FUNC(sub_8228E8D8) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228E8D8)
  game::OnlineMatchReset(g);
  ctx.r3.u64 = 1;
}

// OnlineMatch::Init: r3 the match.
extern "C" GUEST_FUNC(sub_8228E978) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228E978)
  game::OnlineMatchInit(g, MatchAt(ctx.r3.u32));
}

// OnlineMatch::Release: r3 the match.
extern "C" GUEST_FUNC(sub_8228EA20) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228EA20)
  game::OnlineMatchRelease(g, MatchAt(ctx.r3.u32));
}

// SystemRequest::Answer's steps for net states 0, 4109, 4110 and 4111: debug
// lines only (compiled out in the game).
extern "C" GUEST_FUNC(sub_8228EA80) { SBX_ONLINE_REQUESTS_FALLBACK(sub_8228EA80) }
extern "C" GUEST_FUNC(sub_8228EFF8) { SBX_ONLINE_REQUESTS_FALLBACK(sub_8228EFF8) }
extern "C" GUEST_FUNC(sub_8228F0D8) { SBX_ONLINE_REQUESTS_FALLBACK(sub_8228F0D8) }
extern "C" GUEST_FUNC(sub_8228F2D0) { SBX_ONLINE_REQUESTS_FALLBACK(sub_8228F2D0) }

// SystemRequest::Check's 4113: r3 the match.
extern "C" GUEST_FUNC(sub_8228EB10) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228EB10)
  game::OnlineRequestCheckLeft(g, MatchAt(ctx.r3.u32));
}

// The session steps: r3 the match.
extern "C" GUEST_FUNC(sub_8228EB68) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228EB68)
  guest::StackFrame frame(ctx, 112);
  game::CreateSession(g, MatchAt(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_8228EC08) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228EC08)
  guest::StackFrame frame(ctx, 128);
  game::JoinSession(g, MatchAt(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_8228ECD0) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228ECD0)
  guest::StackFrame frame(ctx, 112);
  game::StartSession(g, MatchAt(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_8228ED50) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228ED50)
  guest::StackFrame frame(ctx, 112);
  game::EndSession(g, MatchAt(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_8228EDF0) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228EDF0)
  guest::StackFrame frame(ctx, 112);
  game::LeaveSession(g, MatchAt(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_8228EE80) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228EE80)
  guest::StackFrame frame(ctx, 112);
  game::DeleteSession(g, MatchAt(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_8228FDE8) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228FDE8)
  game::ReadStats(g, MatchAt(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_82290148) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_82290148)
  game::ReadStatsAfter(g, MatchAt(ctx.r3.u32));
}
// WriteStats: r3 the match, r4 set it up (first).
extern "C" GUEST_FUNC(sub_8228FEC8) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228FEC8)
  guest::StackFrame frame(ctx, 112);
  game::WriteStats(g, MatchAt(ctx.r3.u32), ctx.r4.s32 != 0);
}
// UploadGhost: returns r3.
extern "C" GUEST_FUNC(sub_822903D8) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_822903D8)
  ctx.r3.u64 = game::UploadGhost(g, MatchAt(ctx.r3.u32)) ? 1 : 0;
}
extern "C" GUEST_FUNC(sub_82290248) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_82290248)
  guest::StackFrame frame(ctx, 96);
  game::StepSession(g, MatchAt(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_82290540) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_82290540)
  guest::StackFrame frame(ctx, 112);
  game::StepSessionEnd(g, MatchAt(ctx.r3.u32));
}

// SystemRequest::Check's steps: r3 the match.
extern "C" GUEST_FUNC(sub_8228FCD8) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228FCD8)
  game::OnlineRequestCheckIdle(g, MatchAt(ctx.r3.u32));
}
extern "C" GUEST_FUNC(sub_8228FD88) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228FD88)
  game::OnlineRequestCheckBoardRead(g, MatchAt(ctx.r3.u32));
}
// Returns 0.
extern "C" GUEST_FUNC(sub_82290360) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_82290360)
  game::OnlineRequestCheckSession(g, MatchAt(ctx.r3.u32));
  ctx.r3.u64 = 0;
}
extern "C" GUEST_FUNC(sub_82290638) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_82290638)
  game::OnlineRequestCheckRanking(g, MatchAt(ctx.r3.u32));
}
// Returns 0, or the request's error (negative).
extern "C" GUEST_FUNC(sub_8228EF00) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228EF00)
  ctx.r3.s64 = game::OnlineRequestCheckReadBoard(g, MatchAt(ctx.r3.u32));
}
// SystemRequest::Answer's 4112: r3 the match; returns 0.
extern "C" GUEST_FUNC(sub_8228F3D0) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228F3D0)
  game::OnlineRequestAnswerReadBoard(g, MatchAt(ctx.r3.u32));
  ctx.r3.u64 = 0;
}

// Leaderboard::GhostDownloaded: r3 the match; returns r3.
extern "C" GUEST_FUNC(sub_8228F6E8) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228F6E8)
  ctx.r3.u64 = game::LeaderboardGhostDownloaded(g, MatchAt(ctx.r3.u32)) ? 1 : 0;
}

// OnlineRequest::Done: returns r3.
extern "C" GUEST_FUNC(sub_8228F768) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228F768)
  ctx.r3.u64 = game::OnlineRequestDone() ? 1 : 0;
}

// The ghost downloads: r3 the match, r4 the player's online id; return r3.
extern "C" GUEST_FUNC(sub_8228F788) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228F788)
  ctx.r3.u64 = game::LeaderboardDownloadGhostHeader(g, MatchAt(ctx.r3.u32), ctx.r4.u64) ? 1 : 0;
}
extern "C" GUEST_FUNC(sub_8228F8C0) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228F8C0)
  ctx.r3.u64 = game::LeaderboardDownloadGhost(g, MatchAt(ctx.r3.u32), ctx.r4.u64) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_8228F9E8) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228F9E8)
  game::LeaderboardSetUpSpec();
}

extern "C" GUEST_FUNC(sub_8228FA58) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228FA58)
  game::OnlineMatchMake(g);
}

extern "C" GUEST_FUNC(sub_8228FAB0) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228FAB0)
  game::OnlineMatchFree(g);
}

// Leaderboard::ShowCard: r3 the row.
extern "C" GUEST_FUNC(sub_8228FB08) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228FB08)
  game::LeaderboardShowCard(g, ctx.r3.u32);
}

// Network::SetLiveState: r3 the state.
extern "C" GUEST_FUNC(sub_8228FB50) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_8228FB50)
  game::OnlineSetState(g, ctx.r3.u32);
}

// Leaderboard::Read: r3 the match, r4 the first rank (0: around the player),
// r5 the player's online id.
extern "C" GUEST_FUNC(sub_82290050) {
  SBX_ONLINE_REQUESTS_FALLBACK(sub_82290050)
  game::LeaderboardReadBoard(g, MatchAt(ctx.r3.u32), int32_t(ctx.r4.u32), ctx.r5.u64);
}
