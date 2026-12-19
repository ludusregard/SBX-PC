// The system's answers to the game's profile and session calls without Xbox
// Live (--sbx_system_offline): one local profile signed in (not online), and
// sessions, stats and storage calls answered the way ReXGlue's system apps
// answered them (its XAM user calls, the XGI and XLiveBase apps behind
// XMsgStartIORequest): the session layer (0x8255B950-0x8255E5F0) no longer
// runs. online/sessions.cpp and online/stats.cpp add the online back-end's
// answers on top of these when online_backend is on.
//
// Each answer returns the Win32 code (or HRESULT where the call returns one)
// the game's wrapper returned. A call given a request record (an XOVERLAPPED)
// completes it at once, as the system did, and returns 997.

#pragma once

#include "base/settings.h"
#include "game/guest_types.h"
#include "game/system_library.h"
#include "guest.h"

#include <cstdint>
#include <string>

SBX_SETTING_DECLARE(bool, sbx_system_offline);

namespace sbx::online::offline {

using game::OverlappedRecord;
using guest::Guest;
using guest::i32_be;
using guest::u16_be;
using guest::u32_be;
using u64_be = guest::be<uint64_t>;

// Win32 codes the calls return.
constexpr uint32_t kSuccess = 0;
constexpr uint32_t kInvalidParameter = 87;
constexpr uint32_t kInsufficientBuffer = 122;
constexpr uint32_t kIoPending = 997;
constexpr uint32_t kNotLoggedOn = 1245;
constexpr uint32_t kNoSuchUser = 1317;
constexpr uint32_t kFunctionFailed = 1627;
// HRESULTs.
constexpr uint32_t kFailed = 0x80004005;           // E_FAIL
constexpr uint32_t kInvalidArgument = 0x80070057;  // E_INVALIDARG
constexpr uint32_t kUnknownUser = 0x80070525;      // the HRESULT of kNoSuchUser

// The local profile: its id (the saves' folder, game/content_packages.cpp)
// and its name (the profile's, as online uses it).
constexpr uint64_t kProfileId = 0xB13EBABEBABEBABEull;
std::string ProfileName();

// What a session handle is: the system makes every session with this one.
constexpr uint32_t kSessionHandle = 0xCAFEDEAD;

// XUSER_STATS_SPEC: one view of a stats read.
struct StatsSpec {
  u32_be view_id;
  u32_be column_count;
  u16_be column_ids[64];
};
GUEST_SIZE(StatsSpec, 136);
GUEST_OFFSET(StatsSpec, column_count, 4);

// XUSER_READ_PROFILE_SETTING_RESULT, then its settings (40 bytes each:
// XUSER_PROFILE_SETTING), then the text and binary values they point at.
struct ProfileSettingsRead {
  u32_be count;
  u32_be settings;
};
GUEST_SIZE(ProfileSettingsRead, 8);

struct ProfileSetting {
  static constexpr uint32_t kNotSet = 0;
  static constexpr uint32_t kFromProfile = 1;
  static constexpr uint32_t kFromTitle = 2;

  u32_be source;
  uint8_t unknown_4[4];
  u32_be user;
  uint8_t unknown_12[4];
  u32_be id;
  uint8_t unknown_20[4];
  uint8_t type;  // XUSER_DATA_TYPE
  uint8_t unknown_25[7];
  u32_be value;  // A number, or a text's or binary value's size
  u32_be text;   // Where the text or binary value is
};
GUEST_SIZE(ProfileSetting, 40);
GUEST_OFFSET(ProfileSetting, id, 16);
GUEST_OFFSET(ProfileSetting, type, 24);
GUEST_OFFSET(ProfileSetting, value, 32);

// XSESSION_SEARCHRESULT_HEADER.
struct SessionSearchResults {
  u32_be count;
  u32_be results;
};
GUEST_SIZE(SessionSearchResults, 8);

// --- The profile ---

// Xbox Live: XUserGetSigninState. 1 (signed in, not online) for user 0.
uint32_t SignInState(uint32_t user);
// Xbox Live: XUserGetName. The profile name into `buffer` (at most `size`
// bytes with its terminator, at most 16): 0, or an HRESULT for another user.
uint32_t GetProfileName(uint32_t user, uint32_t buffer, uint32_t size);
// Xbox Live: XUserGetXUID.
uint32_t GetProfileId(uint32_t user, u64_be* id);
// Xbox Live: XUserCheckPrivilege. A local profile has no online privileges:
// 1245 with *result 0.
uint32_t CheckPrivilege(uint32_t user, uint32_t privilege, u32_be* result);
// Xbox Live: XUserReadProfileSettings. The first call (no buffer) asks for the
// size.
uint32_t ReadProfileSettings(Guest& g, uint32_t title, uint32_t user, uint32_t count,
                             const u32_be* ids, u32_be* size, uint32_t results,
                             OverlappedRecord* request);
// Xbox Live: XUserSetContextEx, XUserSetPropertyEx: kept nowhere.
uint32_t SetContext(Guest& g, OverlappedRecord* request);
uint32_t SetProperty(Guest& g, OverlappedRecord* request);
// Xbox Live: XUserReadStats. Checks the results' size and writes nothing.
uint32_t ReadStats(Guest& g, uint32_t user_count, uint32_t spec_count, const StatsSpec* specs,
                   u32_be* size, OverlappedRecord* request);
// Xbox Live: XUserCreateStatsEnumeratorByRank and ByXuid. The system had no
// such call: `title` comes back, and nothing is written.
uint32_t CreateStatsEnumerator(uint32_t title);

// --- Sessions ---

// Xbox Live: XSessionCreate. kSessionHandle at *handle.
uint32_t CreateSession(Guest& g, uint32_t flags, uint32_t user, uint32_t nonce, uint32_t info,
                       OverlappedRecord* request, u32_be* handle);
// Xbox Live: XSessionModify, XSessionDelete, XSessionJoinLocal,
// XSessionJoinRemote, XSessionStart, XSessionEnd: done.
uint32_t UpdateSession(Guest& g, OverlappedRecord* request);
// Xbox Live: XSessionLeaveLocal, XSessionLeaveRemote: the system didn't know
// the call, so it fails.
uint32_t LeaveSession(Guest& g, OverlappedRecord* request);
// Xbox Live: XSessionSearchEx. No sessions found.
uint32_t SearchSessions(Guest& g, uint32_t max_results, u32_be* size, SessionSearchResults* results,
                        OverlappedRecord* request);
// Xbox Live: XSessionArbitrationRegister. Asks for the results' size first.
uint32_t RegisterArbitration(Guest& g, u32_be* size, uint32_t results, OverlappedRecord* request);
// Xbox Live: XSessionWriteStats. Nothing is written for an online guest.
uint32_t WriteSessionStats(Guest& g, uint64_t user_id, OverlappedRecord* request);
// Xbox Live: XInviteGetAcceptedInfo. There never is one.
uint32_t GetAcceptedInvite(Guest& g);
// Xbox Live: XUserMuteListQuery. Writes nothing; returns 0.
uint32_t QueryMuteList();
// Xbox Live: XStorageBuildServerPath, XStorageBuildServerPathByXuid. Fails.
uint32_t BuildStoragePath();
// Xbox Live: XStorageDownloadToMemory, XStorageUploadFromMemory: `path` the
// server path (UTF-16). Fails.
uint32_t TransferStorage(Guest& g, bool upload, uint32_t path, OverlappedRecord* request);

// --- The network with online off: the answers that need no socket ---

// XNADDR: a console's addresses.
struct NetworkAddress {
  u32_be ip;
  u32_be online_ip;
  u16_be online_port;
  uint8_t ethernet[6];
  uint8_t online_id[20];
};
GUEST_SIZE(NetworkAddress, 36);
GUEST_OFFSET(NetworkAddress, ethernet, 10);

// fd_set.
struct SocketSet {
  u32_be count;
  u32_be sockets[64];
};
GUEST_SIZE(SocketSet, 260);

// Xbox Live: XNetGetTitleXnAddr. This PC at 127.0.0.1 with the ethernet
// address CC-CC-CC-CC-CC-CC; 4 (a static address).
uint32_t GetTitleNetworkAddress(NetworkAddress* address);
// Xbox Live: XNetXnAddrToMachineId and XNetXnAddrToInAddr: 1 (not
// online), nothing written.
uint32_t NetworkAddressToMachineId();
uint32_t NetworkAddressToIp();
// __WSAFDIsSet: 1 when `socket` is in the set's first 64.
uint32_t SocketSetHas(uint32_t socket, const SocketSet* set);
// WSAGetLastError: the thread's last error.
uint32_t SocketError(Guest& g);

// --- The game's sockets with online off ---
// Plain sockets of this PC (host_net.h) behind SBX's handles, answered as the
// system answered them: an unknown handle gives -1 with last error 10038 (not
// a socket), a failed call -1 with last error 31 (the system's error for
// any failure), and the addresses go to and from this PC's calls the way the
// system copied them. Each returns what the game's call returned.

// sockaddr_in as the game keeps it: big-endian family, port and address.
struct SocketAddress {
  u16_be family;
  u16_be port;
  u32_be ip;
  uint8_t zero[8];
};
GUEST_SIZE(SocketAddress, 16);
GUEST_OFFSET(SocketAddress, ip, 4);

// socket: a new handle, or -1.
uint32_t OpenSocket(Guest& g, uint32_t family, uint32_t type, uint32_t protocol);
// closesocket: 0, or -1 for an unknown handle.
uint32_t CloseSocket(Guest& g, uint32_t socket);
// ioctlsocket: `command` and `argument` handed to this PC's call as they are
// (the argument word stays big-endian).
uint32_t ControlSocket(Guest& g, uint32_t socket, uint32_t command, uint8_t* argument);
uint32_t BindSocket(Guest& g, uint32_t socket, const SocketAddress* address, uint32_t length);
uint32_t ConnectSocket(Guest& g, uint32_t socket, const SocketAddress* address, uint32_t length);
uint32_t ListenSocket(Guest& g, uint32_t socket, int32_t backlog);
// accept: the new socket's handle and the peer's address, or -1 (a failed
// accept leaves the last error as it was).
uint32_t AcceptSocket(Guest& g, uint32_t socket, SocketAddress* address, u32_be* length);
// select: each set cut down to its ready sockets; this PC's answer (sets
// that hold a handle that isn't a socket keep it out of the call).
int32_t SelectSockets(int32_t count, SocketSet* read, SocketSet* write, SocketSet* except,
                      const i32_be* timeout);
// recvfrom: this PC's answer; the sender and its length always written when
// asked for.
uint32_t ReceiveFrom(Guest& g, uint32_t socket, uint8_t* buffer, uint32_t size, uint32_t flags,
                     SocketAddress* from, u32_be* from_length);
// sendto: this PC's answer (no last error set on failure).
uint32_t SendTo(Guest& g, uint32_t socket, const uint8_t* data, uint32_t size, uint32_t flags,
                const SocketAddress* to, uint32_t to_length);

// The game's network start-up (sub_8255B950): Winsock (XNetStartup's
// WSAStartup) and the online library's message table. 0, a Winsock error,
// or 1627.
uint32_t StartNetwork(Guest& g);

// --- The calls online/sessions.cpp and online/stats.cpp override ---
// Each answers the call in `ctx` (its registers in, r3 out) as the
// recompiled original did with --sbx_system_offline off, else with the
// answers above.

void AnswerSetContext(PPCContext& ctx, uint8_t* base);               // sub_82292918
void AnswerSetProperty(PPCContext& ctx, uint8_t* base);              // sub_822929B8
void AnswerGetProfileName(PPCContext& ctx, uint8_t* base);           // sub_82292A60
void AnswerSignInState(PPCContext& ctx, uint8_t* base);              // sub_82292A68
void AnswerCheckPrivilege(PPCContext& ctx, uint8_t* base);           // sub_82292A70
void AnswerReadStats(PPCContext& ctx, uint8_t* base);                // sub_82292B00
void AnswerCreateStatsEnumerator(PPCContext& ctx, uint8_t* base);    // sub_82292BE8
void AnswerCreateStatsEnumeratorByXuid(PPCContext& ctx, uint8_t* base);  // sub_82292C48
void AnswerGetProfileId(PPCContext& ctx, uint8_t* base);             // sub_82292CA8
void AnswerCreateSession(PPCContext& ctx, uint8_t* base);            // sub_8255BC88
void AnswerModifySession(PPCContext& ctx, uint8_t* base);            // sub_8255BE18
void AnswerDeleteSession(PPCContext& ctx, uint8_t* base);            // sub_8255BEB8
void AnswerRegisterArbitration(PPCContext& ctx, uint8_t* base);      // sub_8255C208
void AnswerStartSession(PPCContext& ctx, uint8_t* base);             // sub_8255C2E0
void AnswerSearchSessions(PPCContext& ctx, uint8_t* base);           // sub_8255C428
void AnswerReadProfileSettings(PPCContext& ctx, uint8_t* base);      // sub_8255CCB8

}  // namespace sbx::online::offline
