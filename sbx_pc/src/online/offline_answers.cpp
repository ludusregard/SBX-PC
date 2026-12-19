// The system's answers to the game's profile and session calls without Xbox
// Live: see offline_answers.h. Each answer is what the call returned and
// wrote with ReXGlue's system apps under the recompiled session layer.

#include "online/offline_answers.h"

#include "game/files.h"
#include "game/threads.h"
#include "guest.h"
#include "online/host_net.h"
#include "online/online.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <string_view>

SBX_SETTING_BOOL(sbx_system_offline, false, "Overrides", "System",
                 "SBX answers the profile, sign-in and session calls (one local profile, no "
                 "Xbox Live) in place of ReXGlue's system apps and the recompiled session layer.",
                 sbx::kRestart);
SBX_SETTING_BOOL(online_socket_fixes, false, "Online", "General",
                 "With online off, the game's sockets work as on the Xbox (system link). Off: "
                 "as ReXGlue answered them.");

namespace sbx::online::offline {

namespace {

using guest::At;
namespace files = game::files;
namespace threads = game::threads;

// The executable's title id (its execution info): the system library checks
// a call's title against its top half.
constexpr uint32_t kTitleId = 0x474507D1;

// XUSER_DATA types.
constexpr uint8_t kNumber = 1;
constexpr uint8_t kText = 4;
constexpr uint8_t kFloat = 5;
constexpr uint8_t kBinary = 6;

// A setting of the profile: its type, its number (a float's bits), or its
// text; the title's own binary settings are never set.
struct ProfileValue {
  uint32_t id;
  uint8_t type;
  bool set;
  uint32_t number;
  std::u16string_view text;
};

// The profile's settings, as the system's profile holds them.
constexpr ProfileValue kProfileValues[] = {
    {0x10040002, kNumber, true, 0, {}},           // Y axis inverted
    {0x10040003, kNumber, true, 3, {}},           // controller vibration
    {0x10040004, kNumber, true, 0, {}},           // profile card zone
    {0x10040005, kNumber, true, 0, {}},           // profile card region
    {0x10040006, kNumber, true, 0xFA, {}},        // profile card credit
    {0x5004000B, kFloat, true, 0, {}},            // reputation (0.0)
    {0x1004000C, kNumber, true, 0, {}},           // voice muted
    {0x1004000D, kNumber, true, 0, {}},           // voice through the speakers
    {0x1004000E, kNumber, true, 0x64, {}},        // voice volume
    {0x402C0011, kText, true, 0, u""},            // motto
    {0x10040012, kNumber, true, 1, {}},           // titles played
    {0x10040013, kNumber, true, 0, {}},           // achievements earned
    {0x10040015, kNumber, true, 0, {}},           // difficulty
    {0x10040018, kNumber, true, 0, {}},           // control sensitivity
    {0x1004001D, kNumber, true, 0xFFFF0000, {}},  // preferred color 1
    {0x1004001E, kNumber, true, 0xFF00FF00, {}},  // preferred color 2
    {0x10040022, kNumber, true, 1, {}},           // auto aim
    {0x10040023, kNumber, true, 0, {}},           // auto center
    {0x10040024, kNumber, true, 0, {}},           // movement control
    {0x10040026, kNumber, true, 0, {}},           // racing: transmission
    {0x10040027, kNumber, true, 0, {}},           // racing: camera
    {0x10040028, kNumber, true, 0, {}},           // racing: brake control
    {0x10040029, kNumber, true, 0, {}},           // racing: accelerator control
    {0x10040038, kNumber, true, 0, {}},           // credit earned in this title
    {0x10040039, kNumber, true, 0, {}},           // achievements earned in this title
    {0x4064000F, kText, true, 0, u"gamercard_picture_key"},  // picture key
    {0x63E83FFF, kBinary, false, 0, {}},          // the title's settings 1-3
    {0x63E83FFE, kBinary, false, 0, {}},
    {0x63E83FFD, kBinary, false, 0, {}},
};

const ProfileValue* FindProfileValue(uint32_t id) {
  for (const ProfileValue& value : kProfileValues) {
    if (value.id == id) {
      return &value;
    }
  }
  return nullptr;
}

// A setting the title keeps (source 2), by its id.
bool IsTitleSetting(uint32_t id) { return (id & 0x3F00) == 0x3F00; }

// The room a setting's value takes after the settings: a text's or binary
// value's largest size, from its id.
uint32_t ValueRoom(uint32_t id) {
  const uint32_t type = id >> 28;
  return type == kText || type == kBinary ? (id >> 16) & 0xFFF : 0;
}

// The system library's title check (sub_82294908): 0 or this game's title.
bool IsThisTitle(uint32_t title) { return title == 0 || (title >> 16) == (kTitleId >> 16); }

// A call the system answers at once: the request record, if any, completed
// with `answer` (length 0, or -1 for a failure) and 997 returned.
uint32_t CompleteAtOnce(Guest& g, uint32_t answer, OverlappedRecord* request) {
  if (request == nullptr) {
    return answer;
  }
  files::CompleteSystemCall(g, request, answer, answer, answer == kSuccess ? 0 : 0xFFFFFFFF);
  return kIoPending;
}

// A message to the system's apps, answered at once: as CompleteAtOnce, and
// the last error cleared unless it failed without a record.
uint32_t AnswerRequest(Guest& g, uint32_t answer, OverlappedRecord* request) {
  answer = CompleteAtOnce(g, answer, request);
  if (answer == kSuccess || answer == kIoPending) {
    threads::SetLastError(g, 0);
  }
  return answer;
}

// A request the game's wrappers send the system and read the same way: 1627
// when it failed, 997 with a record, else 0 (1627 if the last error is set).
// `known`: the system's app handles the message; it fails the others.
uint32_t SendRequest(Guest& g, bool known, OverlappedRecord* request) {
  const uint32_t answer = AnswerRequest(g, known ? kSuccess : kFailed, request);
  if (int32_t(answer) < 0) {
    return kFunctionFailed;
  }
  if (request != nullptr) {
    return kIoPending;
  }
  return threads::LastError(g) != 0 ? kFunctionFailed : kSuccess;
}

// --- The online library's message table ---

// The online library's message table (0x82959AE0): a header copied from
// the library's data, then where each part of that data is. A message's id
// is looked up for its index in the records.
struct MessageTable {
  uint8_t unknown_0[8];
  u32_be flags;  // Bit 0: data the library refuses.
  uint8_t unknown_12[8];
  u32_be data_size;
  u16_be unknown_24;  // Entries of unknown_26 bytes in the part at unknown_64
  u16_be unknown_26;
  uint8_t unknown_28[4];
  u16_be unknown_32;  // Halfwords in the part at unknown_68
  uint8_t unknown_34[4];
  u16_be prefix_size;  // Bytes before the lookup table
  u16_be message_count;
  u16_be record_size;
  // Set up from the data:
  u32_be lookup;  // message_count {id, index} halfword pairs, by id
  u32_be records;
  u32_be records_end;
  u32_be rest_size;  // The data's bytes after the records
  u32_be prefix;
  u32_be unknown_64;
  u32_be unknown_68;
  u32_be unknown_72;
};
GUEST_SIZE(MessageTable, 76);
GUEST_OFFSET(MessageTable, data_size, 20);
GUEST_OFFSET(MessageTable, prefix_size, 38);
GUEST_OFFSET(MessageTable, lookup, 44);
GUEST_OFFSET(MessageTable, prefix, 60);

struct MessageLookup {
  u16_be id;
  u16_be index;
};
GUEST_SIZE(MessageLookup, 4);

constexpr uint32_t kMessageTable = 0x82959AE0;
// Where the library's data is (the word before it, its size, isn't read).
constexpr uint32_t kMessageData = 0x8264D188;
constexpr uint32_t kHeaderBytes = 44;

// sub_8255D3A0: the table's header copied from the data, its parts placed.
bool SetUpMessageTable(Guest& g, MessageTable* table, uint32_t data) {
  g.Call(sub_8258CB90, guest::AddressOf(table), data, kHeaderBytes);  // memcpy
  if ((table->flags & 1) != 0) {
    return false;
  }
  uint32_t next = data + kHeaderBytes;
  if (table->prefix_size != 0) {
    table->prefix = next;
    next += table->prefix_size;
  }
  const uint32_t lookup_bytes = uint32_t(table->message_count) * 4;
  const uint32_t record_bytes = uint32_t(table->record_size) * table->message_count;
  table->lookup = next;
  table->records = next + lookup_bytes;
  table->records_end = table->records + record_bytes;
  table->rest_size =
      table->data_size - lookup_bytes - table->prefix_size - record_bytes - kHeaderBytes;
  table->unknown_64 = table->records_end + table->rest_size;
  table->unknown_68 = table->unknown_64 + uint32_t(table->unknown_26) * table->unknown_24;
  table->unknown_72 = table->unknown_68 + uint32_t(table->unknown_32) * 2;
  return true;
}

// Whether the table knows message `id` (the library's lookup and record
// copy, sub_8255B9B0 and sub_8255D310, succeed).
bool KnowsMessage(const MessageTable* table, uint16_t id) {
  const uint32_t count = table->message_count;
  const MessageLookup* lookup = At<MessageLookup>(table->lookup);
  for (uint32_t i = 0; lookup != nullptr && i < count; i++) {
    if (lookup[i].id == id) {
      return lookup[i].index < count;
    }
  }
  return false;
}

}  // namespace

// One name online and off: the profile's, else this PC's user name (online.cpp).
std::string ProfileName() { return sbx::online::LocalName(); }

// --- The profile ---

uint32_t SignInState(uint32_t user) { return user == 0 ? 1 : 0; }

uint32_t GetProfileName(uint32_t user, uint32_t buffer, uint32_t size) {
  if (user >= 4) {
    return kInvalidArgument;
  }
  if (user != 0) {
    return kUnknownUser;
  }
  const uint32_t room = std::min(size, 16u);
  if (room == 0) {
    return kSuccess;
  }
  const std::string name = ProfileName();
  const uint32_t length = std::min(uint32_t(name.size()), room - 1);
  uint8_t* out = guest::Host(buffer);
  std::memcpy(out, name.data(), length);
  out[length] = 0;
  return kSuccess;
}

uint32_t GetProfileId(uint32_t user, u64_be* id) {
  if (id == nullptr) {
    return kInvalidParameter;
  }
  if (user >= 4) {
    *id = 0;
    return kInvalidParameter;
  }
  if (user != 0) {
    *id = 0;
    return kNoSuchUser;
  }
  *id = kProfileId;
  return kSuccess;
}

uint32_t CheckPrivilege(uint32_t user, uint32_t, u32_be* result) {
  // The system's version is older than the one with privileges for local
  // profiles: a profile signed in locally has none.
  constexpr uint32_t kAllUsers = 0xFF;
  if (user == kAllUsers) {
    for (uint32_t i = 0; i < 4; i++) {
      if (SignInState(i) == 1) {
        *result = 0;
        return kNotLoggedOn;
      }
    }
  } else if (SignInState(user) == 1) {
    *result = 0;
    return kNotLoggedOn;
  }
  if (user != kAllUsers) {
    if (user >= 4) {
      return kInvalidParameter;
    }
    if (user != 0) {
      return kNoSuchUser;
    }
  }
  *result = 0;
  return kSuccess;
}

uint32_t ReadProfileSettings(Guest& g, uint32_t title, uint32_t user, uint32_t count,
                             const u32_be* ids, u32_be* size, uint32_t results,
                             OverlappedRecord* request) {
  if (!IsThisTitle(title)) {
    return kFunctionFailed;
  }
  if (count < 1 || count > 32 || size == nullptr) {
    return kInvalidParameter;
  }
  const uint32_t room = *size;
  if (room != 0 && results == 0) {
    return kInvalidParameter;
  }
  const uint32_t headers_size = uint32_t(sizeof(ProfileSettingsRead)) + count * 40;
  uint32_t needed = headers_size;
  for (uint32_t i = 0; i < count; i++) {
    needed += ValueRoom(ids[i]);
  }
  if (results == 0 || room < needed) {
    if (room == 0) {
      *size = needed;
    }
    return kInsufficientBuffer;
  }
  if (user != 0) {
    return CompleteAtOnce(g, kNoSuchUser, request);
  }
  for (uint32_t i = 0; i < count; i++) {
    if (FindProfileValue(ids[i]) == nullptr) {
      return CompleteAtOnce(g, kInvalidParameter, request);
    }
  }
  ProfileSettingsRead* read = At<ProfileSettingsRead>(results);
  read->count = count;
  read->settings = results + uint32_t(sizeof(ProfileSettingsRead));
  ProfileSetting* settings = At<ProfileSetting>(read->settings);
  uint32_t text_at = results + headers_size;
  for (uint32_t i = 0; i < count; i++) {
    const ProfileValue& value = *FindProfileValue(ids[i]);
    ProfileSetting& setting = settings[i];
    std::memset(&setting, 0, sizeof(setting));
    setting.source = !value.set                  ? ProfileSetting::kNotSet
                     : IsTitleSetting(value.id) ? ProfileSetting::kFromTitle
                                                 : ProfileSetting::kFromProfile;
    setting.user = user;
    setting.id = value.id;
    if (!value.set) {
      continue;
    }
    setting.type = value.type;
    if (value.type != kText) {
      setting.value = value.number;
    } else if (!value.text.empty()) {
      const uint32_t chars = uint32_t(value.text.size()) + 1;
      setting.value = chars * 2;
      setting.text = text_at;
      u16_be* text = At<u16_be>(text_at);
      for (uint32_t c = 0; c < chars; c++) {
        text[c] = c < value.text.size() ? uint16_t(value.text[c]) : 0;
      }
      text_at += chars * 2;
    }
  }
  return CompleteAtOnce(g, kSuccess, request);
}

uint32_t SetContext(Guest& g, OverlappedRecord* request) { return SendRequest(g, true, request); }

uint32_t SetProperty(Guest& g, OverlappedRecord* request) { return SendRequest(g, true, request); }

uint32_t ReadStats(Guest& g, uint32_t user_count, uint32_t spec_count, const StatsSpec* specs,
                   u32_be* size, OverlappedRecord* request) {
  // The results: a header, each view's header and rows, each row's columns.
  uint32_t needed = (user_count * 52 + 16) * spec_count + 8;
  for (uint32_t i = 0; i < spec_count; i++) {
    needed += specs[i].column_count * user_count * 28;
  }
  if (needed > *size) {
    *size = needed;
    return kInsufficientBuffer;
  }
  return SendRequest(g, true, request);
}

uint32_t CreateStatsEnumerator(uint32_t title) {
  return IsThisTitle(title) ? title : kFunctionFailed;
}

// --- Sessions ---

uint32_t CreateSession(Guest& g, uint32_t flags, uint32_t user, uint32_t nonce, uint32_t info,
                       OverlappedRecord* request, u32_be* handle) {
  // XSESSION_CREATE flags.
  constexpr uint32_t kHost = 0x1;
  constexpr uint32_t kUsesPresence = 0x2;
  constexpr uint32_t kUsesStats = 0x4;
  constexpr uint32_t kUsesMatchmaking = 0x8;
  constexpr uint32_t kUsesArbitration = 0x10;
  constexpr uint32_t kUsesPeerNetwork = 0x20;
  constexpr uint32_t kJoinFlags = 0x700;
  constexpr uint32_t kJoinInProgressDisabled = 0x400;
  constexpr uint32_t kAllowed = 0x173F;
  if (user >= 4 || info == 0 || nonce == 0 || handle == nullptr) {
    return kInvalidParameter;
  }
  *handle = 0xFFFFFFFF;
  const bool valid =
      (flags & ~kAllowed) == 0 &&
      ((flags & kUsesMatchmaking) == 0 || (flags & kUsesPeerNetwork) != 0) &&
      ((flags & kUsesArbitration) == 0 || (flags & kUsesStats) != 0) &&
      ((flags & kHost) == 0 || (flags & (kUsesStats | kUsesMatchmaking | kUsesPeerNetwork)) != 0);
  if (!valid) {
    return kInvalidParameter;
  }
  if ((flags & kJoinFlags) != 0) {
    if ((flags & (kUsesPresence | kUsesMatchmaking)) == 0) {
      return kInvalidParameter;
    }
    // Matchmaking without presence: only joins in progress may be turned off.
    if ((flags & kUsesPresence) == 0 && (flags & kUsesMatchmaking) != 0 &&
        (flags & kJoinFlags) != kJoinInProgressDisabled) {
      return kInvalidParameter;
    }
  }
  *handle = kSessionHandle;
  const uint32_t result = SendRequest(g, true, request);
  if (result != kSuccess && result != kIoPending) {
    // Never taken: the system always makes the session.
    g.Call(sub_82292860, uint32_t(*handle));  // CloseHandle
    *handle = 0;
  }
  return result;
}

uint32_t UpdateSession(Guest& g, OverlappedRecord* request) { return SendRequest(g, true, request); }

uint32_t LeaveSession(Guest& g, OverlappedRecord* request) { return SendRequest(g, false, request); }

uint32_t SearchSessions(Guest& g, uint32_t max_results, u32_be* size, SessionSearchResults* results,
                        OverlappedRecord* request) {
  constexpr uint32_t kResultSize = 92;        // XSESSION_SEARCHRESULT
  constexpr uint32_t kResultWithDetails = 1326;
  if (*size < max_results * kResultSize + 8 || results == nullptr) {
    *size = max_results * kResultWithDetails + 8;
    return kInsufficientBuffer;
  }
  results->count = 0;
  return SendRequest(g, true, request);
}

uint32_t RegisterArbitration(Guest& g, u32_be* size, uint32_t results, OverlappedRecord* request) {
  if (results == 0 || *size <= 68) {
    *size = 1572;
    return kInsufficientBuffer;
  }
  return SendRequest(g, true, request);
}

uint32_t WriteSessionStats(Guest& g, uint64_t user_id, OverlappedRecord* request) {
  // An online id (top nibble pattern 9) with guest bits: a guest's stats
  // aren't written.
  const uint32_t top = uint32_t(user_id >> 48);
  if ((top & 0xF) == 9 && (top & 0xC0) != 0) {
    return kSuccess;
  }
  return SendRequest(g, true, request);
}

uint32_t GetAcceptedInvite(Guest& g) {
  // The system doesn't know the call (or the message table isn't set up).
  threads::SetLastError(g, kFailed);
  return kFunctionFailed;
}

uint32_t QueryMuteList() { return kSuccess; }

uint32_t BuildStoragePath() { return kFunctionFailed; }

uint32_t TransferStorage(Guest& g, bool upload, uint32_t path, OverlappedRecord* request) {
  // The messages the library looks up first: the call's own, then its
  // storage and transfer steps.
  constexpr uint16_t kDownload[] = {0xD01, 0xC01, 0xE01, 0xE11};
  constexpr uint16_t kUpload[] = {0xD01, 0xE02, 0xE13};
  // The longest path (UTF-16 characters) the library's message has room for
  // (measured over the recompiled library: 307 fits, 308 doesn't).
  constexpr uint32_t kLongestPath = 307;
  constexpr uint32_t kTooLong = 0x8007007A;  // the HRESULT of kInsufficientBuffer
  const MessageTable* table = At<MessageTable>(kMessageTable);
  const auto knows = [&](uint16_t id) { return KnowsMessage(table, id); };
  const bool known = upload ? std::all_of(std::begin(kUpload), std::end(kUpload), knows)
                            : std::all_of(std::begin(kDownload), std::end(kDownload), knows);
  uint32_t error = kFailed;
  if (known) {
    // The request is pending until the system answers.
    if (request != nullptr) {
      if (request->event != 0) {
        threads::ResetEvent(g, request->event);
      }
      request->result = kIoPending;
    }
    const u16_be* text = At<u16_be>(path);
    uint32_t length = 0;
    while (text[length] != 0) {
      length++;
    }
    if (length > kLongestPath) {
      error = kTooLong;
    } else {
      // The system doesn't know the transfer's message.
      error = AnswerRequest(g, kFailed, request);
      if (int32_t(error) >= 0) {
        return kIoPending;
      }
    }
  }
  if (request != nullptr) {
    request->extended_error = error;
  } else {
    threads::SetLastError(g, error);
  }
  return kFunctionFailed;
}

uint32_t GetTitleNetworkAddress(NetworkAddress* address) {
  constexpr uint32_t kLoopback = 0x7F000001;
  constexpr uint32_t kStaticAddress = 4;
  address->ip = kLoopback;
  address->online_ip = 0;
  address->online_port = 0;
  std::memset(address->ethernet, 0xCC, sizeof(address->ethernet));
  std::memset(address->online_id, 0, sizeof(address->online_id));
  return kStaticAddress;
}

uint32_t NetworkAddressToMachineId() { return 1; }

uint32_t NetworkAddressToIp() { return 1; }

uint32_t SocketSetHas(uint32_t socket, const SocketSet* set) {
  const uint32_t count = std::min<uint32_t>(set->count, 64);
  for (uint32_t i = 0; i < count; i++) {
    if (set->sockets[i] == socket) {
      return 1;
    }
  }
  return 0;
}

uint32_t SocketError(Guest& g) { return threads::LastError(g); }

// --- The game's sockets ---

namespace {

constexpr uint32_t kSocketFailed = 0xFFFFFFFF;  // SOCKET_ERROR and INVALID_SOCKET
constexpr uint32_t kBadAddress = 10014;         // WSAEFAULT
constexpr uint32_t kNotSocket = 10038;          // WSAENOTSOCK
// The system's last error for any failed socket call: its one failure
// status as a Win32 code (ERROR_GEN_FAILURE).
constexpr uint32_t kGeneralFailure = 31;
// VDP, the protocol of the game's datagrams, is UDP on this PC.
constexpr uint32_t kProtocolVdp = 254;
constexpr uint32_t kProtocolUdp = 17;
constexpr uint32_t kNoSocket = 0xFFFFFFFF;  // Ends a socket set early.

// A socket the game opened: this PC's socket behind one of SBX's handles.
struct OpenedSocket : files::HandleObject {
  explicit OpenedSocket(host::Socket host) : host(host) {}
  host::Socket host;
};

// This PC's socket behind `socket`, or kInvalidSocket when it isn't one.
host::Socket HostSocket(uint32_t socket) {
  const auto opened = files::Find<OpenedSocket>(socket);
  return opened ? opened->host : host::kInvalidSocket;
}

// This PC's socket behind `socket`; else kInvalidSocket with last error 10038.
host::Socket FindSocket(Guest& g, uint32_t socket) {
  const host::Socket s = HostSocket(socket);
  if (s == host::kInvalidSocket) {
    threads::SetLastError(g, kNotSocket);
  }
  return s;
}

// An address in this PC's sockaddr layout (the family a host u16).
struct HostAddress {
  uint8_t bytes[16] = {};

  uint16_t Family() const {
    uint16_t family;
    std::memcpy(&family, bytes, 2);
    return family;
  }
  void SetFamily(uint16_t family) { std::memcpy(bytes, &family, 2); }
};

// The game's sockaddr for bind: the family's value, the port and address as
// the game's bytes (network order).
HostAddress BindAddress(const SocketAddress& address) {
  HostAddress a;
  a.SetFamily(address.family);
  std::memcpy(a.bytes + 2, &address.port, 2);
  std::memcpy(a.bytes + 4, &address.ip, 4);
  return a;
}

// The game's sockaddr for connect: the family's value, then the game's
// other 14 bytes as they are.
HostAddress ConnectAddress(const SocketAddress& address) {
  HostAddress a;
  a.SetFamily(address.family);
  std::memcpy(a.bytes + 2, &address.port, 14);
  return a;
}

// online_socket_fixes: the game's sockets as the Xbox's Winsock answers
// them. Off, as the system answered them: sendto's port and address and
// recvfrom's sender port byte-swapped on a little-endian PC, ioctlsocket's
// commands handed on as they are, select's count as given, and every
// failure ERROR_GEN_FAILURE (host_net.h).
bool Fixed() { return SBX_GET(online_socket_fixes); }

// The game's sockaddr for sendto (host::SendAddress).
HostAddress SendAddress(const SocketAddress& address) {
  HostAddress a;
  host::SendAddress(reinterpret_cast<const uint8_t*>(&address), a.bytes, Fixed());
  return a;
}

// A sender from recvfrom in the game's sockaddr (host::StoreSender).
void StoreSender(const HostAddress& sender, SocketAddress* from) {
  host::StoreSender(sender.bytes, reinterpret_cast<uint8_t*>(from), Fixed());
}

// A failed call's last error: with the fixes this PC's error as Winsock's,
// else the system's one failure status.
void SetFailure(Guest& g) {
  threads::SetLastError(g, Fixed() ? uint32_t(host::PlainWinsockError()) : kGeneralFailure);
}

// A socket set of the game's for select, with the handles it held.
struct SelectSet {
  SocketSet* set = nullptr;
  uint32_t handles[64] = {};
  host::SocketList list;

  // The set up to its first -1 entry (64 at most); a handle that isn't a
  // socket stays in it as kInvalidSocket.
  void Load(SocketSet* guest_set) {
    set = guest_set;
    if (set == nullptr) {
      return;
    }
    list.count = std::min<uint32_t>(set->count, 64);
    for (uint32_t i = 0; i < list.count; i++) {
      handles[i] = set->sockets[i];
      if (handles[i] == kNoSocket) {
        list.count = i;
        break;
      }
      list.sockets[i] = HostSocket(handles[i]);
    }
  }

  // The set rewritten to its ready sockets, in order.
  void Store() {
    if (set == nullptr) {
      return;
    }
    uint32_t kept = 0;
    for (uint32_t i = 0; i < list.count; i++) {
      if (list.ready[i]) {
        set->sockets[kept++] = handles[i];
      }
    }
    set->count = kept;
  }

  host::SocketList* Host() { return set != nullptr ? &list : nullptr; }
};

}  // namespace

uint32_t OpenSocket(Guest& g, uint32_t family, uint32_t type, uint32_t protocol) {
  const uint32_t host_protocol = protocol == kProtocolVdp ? kProtocolUdp : protocol;
  const host::Socket s = host::PlainSocket(int(family), int(type), int(host_protocol));
  if (s == host::kInvalidSocket) {
    SetFailure(g);
    return kSocketFailed;
  }
  return files::AddHandle(std::make_shared<OpenedSocket>(s));
}

uint32_t CloseSocket(Guest& g, uint32_t socket) {
  const host::Socket s = FindSocket(g, socket);
  if (s == host::kInvalidSocket) {
    return kSocketFailed;
  }
  host::PlainClose(s);
  files::CloseHandle(socket);
  return 0;
}

uint32_t ControlSocket(Guest& g, uint32_t socket, uint32_t command, uint8_t* argument) {
  const host::Socket s = FindSocket(g, socket);
  if (s == host::kInvalidSocket) {
    return kSocketFailed;
  }
  if (host::GameControl(s, command, argument, Fixed()) < 0) {
    SetFailure(g);
    return kSocketFailed;
  }
  return 0;
}

uint32_t BindSocket(Guest& g, uint32_t socket, const SocketAddress* address, uint32_t length) {
  const host::Socket s = FindSocket(g, socket);
  if (s == host::kInvalidSocket) {
    return kSocketFailed;
  }
  HostAddress a;
  if (address != nullptr) {
    a = BindAddress(*address);
  }
  if (host::PlainBind(s, address != nullptr ? a.bytes : nullptr, int(length)) < 0) {
    SetFailure(g);
    return kSocketFailed;
  }
  return 0;
}

uint32_t ConnectSocket(Guest& g, uint32_t socket, const SocketAddress* address, uint32_t length) {
  const host::Socket s = FindSocket(g, socket);
  if (s == host::kInvalidSocket) {
    return kSocketFailed;
  }
  HostAddress a;
  if (address != nullptr) {
    a = ConnectAddress(*address);
  }
  // A connection still on its way fails too, as with the system (with the
  // fixes, WSAEWOULDBLOCK as Winsock).
  if (host::PlainConnect(s, address != nullptr ? a.bytes : nullptr, int(length)) < 0) {
    SetFailure(g);
    return kSocketFailed;
  }
  return 0;
}

uint32_t ListenSocket(Guest& g, uint32_t socket, int32_t backlog) {
  const host::Socket s = FindSocket(g, socket);
  if (s == host::kInvalidSocket) {
    return kSocketFailed;
  }
  if (host::PlainListen(s, backlog) < 0) {
    SetFailure(g);
    return kSocketFailed;
  }
  return 0;
}

uint32_t AcceptSocket(Guest& g, uint32_t socket, SocketAddress* address, u32_be* length) {
  if (address == nullptr) {
    threads::SetLastError(g, kBadAddress);
    return kSocketFailed;
  }
  const host::Socket s = FindSocket(g, socket);
  if (s == host::kInvalidSocket) {
    return kSocketFailed;
  }
  HostAddress peer;
  int peer_length = 0;
  const host::Socket accepted = host::PlainAccept(s, peer.bytes, &peer_length);
  if (accepted == host::kInvalidSocket) {
    if (Fixed()) {
      SetFailure(g);
    }
    return kSocketFailed;
  }
  const uint32_t handle = files::AddHandle(std::make_shared<OpenedSocket>(accepted));
  // The family's value, then as many of the other bytes as the game's
  // length leaves room for.
  address->family = peer.Family();
  if (length != nullptr) {
    const uint32_t room = *length;
    if (room > 2) {
      std::memcpy(&address->port, peer.bytes + 2, std::min<uint32_t>(room - 2, 14));
    }
    *length = uint32_t(peer_length);
  }
  return handle;
}

int32_t SelectSockets(int32_t count, SocketSet* read, SocketSet* write, SocketSet* except,
                      const i32_be* timeout) {
  SelectSet sets[3];
  sets[0].Load(read);
  sets[1].Load(write);
  sets[2].Load(except);
  int32_t wait[2] = {};
  if (timeout != nullptr) {
    wait[0] = timeout[0];
    wait[1] = timeout[1];
  }
  const int host_count =
      host::SelectCount(count, sets[0].Host(), sets[1].Host(), sets[2].Host(), Fixed());
  const int ready = host::PlainSelect(host_count, sets[0].Host(), sets[1].Host(), sets[2].Host(),
                                      timeout != nullptr ? wait : nullptr);
  for (SelectSet& set : sets) {
    set.Store();
  }
  return ready;
}

uint32_t ReceiveFrom(Guest& g, uint32_t socket, uint8_t* buffer, uint32_t size, uint32_t flags,
                     SocketAddress* from, u32_be* from_length) {
  const host::Socket s = FindSocket(g, socket);
  if (s == host::kInvalidSocket) {
    return kSocketFailed;
  }
  HostAddress sender;
  int sender_length = 0;
  const int received = host::PlainRecvFrom(s, buffer, size, flags, sender.bytes, &sender_length);
  if (received == -1 && Fixed()) {
    // Winsock leaves the sender alone when the call fails.
    SetFailure(g);
    return kSocketFailed;
  }
  if (from != nullptr) {
    StoreSender(sender, from);
  }
  if (from_length != nullptr) {
    *from_length = uint32_t(sender_length);
  }
  if (received == -1) {
    threads::SetLastError(g, uint32_t(host::PlainError()));
  }
  return uint32_t(received);
}

uint32_t SendTo(Guest& g, uint32_t socket, const uint8_t* data, uint32_t size, uint32_t flags,
                const SocketAddress* to, uint32_t to_length) {
  const host::Socket s = FindSocket(g, socket);
  if (s == host::kInvalidSocket) {
    return kSocketFailed;
  }
  HostAddress a;
  if (to != nullptr) {
    a = SendAddress(*to);
  }
  const int sent =
      host::PlainSendTo(s, data, size, flags, to != nullptr ? a.bytes : nullptr, int(to_length));
  if (sent < 0 && Fixed()) {
    SetFailure(g);
  }
  return uint32_t(sent);
}

uint32_t StartNetwork(Guest& g) {
  constexpr uint16_t kWinsockVersion = 2;
  const int status = host::StartWinsock(kWinsockVersion);
  if (status != 0) {
    return uint32_t(status);
  }
  const uint32_t data = *At<u32_be>(kMessageData);
  return SetUpMessageTable(g, At<MessageTable>(kMessageTable), data) ? kSuccess : kFunctionFailed;
}

// --- The calls online/sessions.cpp and online/stats.cpp override ---

// The recompiled original with --sbx_system_offline off.
#define SBX_SYSTEM_OFFLINE_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                    \
  if (!SBX_GET(sbx_system_offline)) {     \
    __imp__##name(ctx, base);             \
    return;                               \
  }                                       \
  [[maybe_unused]] Guest g(ctx, base);

namespace {

// A request record argument (nullptr for none).
OverlappedRecord* Request(uint32_t address) { return At<OverlappedRecord>(address); }

}  // namespace

// XUserSetContextEx(user, id, value, request)
void AnswerSetContext(PPCContext& ctx, uint8_t* base) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_82292918)
  ctx.r3.u64 = SetContext(g, Request(ctx.r6.u32));
}

// XUserSetPropertyEx(user, id, size, value, request)
void AnswerSetProperty(PPCContext& ctx, uint8_t* base) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_822929B8)
  ctx.r3.u64 = SetProperty(g, Request(ctx.r7.u32));
}

// XUserGetName(user, buffer, size)
void AnswerGetProfileName(PPCContext& ctx, uint8_t* base) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_82292A60)
  ctx.r3.u64 = GetProfileName(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// XUserGetSigninState(user)
void AnswerSignInState(PPCContext& ctx, uint8_t* base) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_82292A68)
  ctx.r3.u64 = SignInState(ctx.r3.u32);
}

// XUserCheckPrivilege(user, privilege, result*)
void AnswerCheckPrivilege(PPCContext& ctx, uint8_t* base) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_82292A70)
  ctx.r3.u64 = CheckPrivilege(ctx.r3.u32, ctx.r4.u32, At<u32_be>(ctx.r5.u32));
}

// XUserReadStats(title, user count, user ids, spec count, specs, size*,
// results, request)
void AnswerReadStats(PPCContext& ctx, uint8_t* base) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_82292B00)
  ctx.r3.u64 = ReadStats(g, ctx.r4.u32, ctx.r6.u32, At<StatsSpec>(ctx.r7.u32),
                         At<u32_be>(ctx.r8.u32), Request(ctx.r10.u32));
}

// XUserCreateStatsEnumeratorByRank(title, rank, rows, spec count, specs,
// size*, handle*)
void AnswerCreateStatsEnumerator(PPCContext& ctx, uint8_t* base) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_82292BE8)
  ctx.r3.u64 = CreateStatsEnumerator(ctx.r3.u32);
}

// XUserCreateStatsEnumeratorByXuid(title, user id, rows, spec count, specs,
// size*, handle*)
void AnswerCreateStatsEnumeratorByXuid(PPCContext& ctx, uint8_t* base) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_82292C48)
  ctx.r3.u64 = CreateStatsEnumerator(ctx.r3.u32);
}

// XUserGetXUID(user, id*)
void AnswerGetProfileId(PPCContext& ctx, uint8_t* base) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_82292CA8)
  ctx.r3.u64 = GetProfileId(ctx.r3.u32, At<u64_be>(ctx.r4.u32));
}

// XSessionCreate(flags, user, public slots, private slots, nonce*, info*,
// request, handle*)
void AnswerCreateSession(PPCContext& ctx, uint8_t* base) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_8255BC88)
  ctx.r3.u64 = CreateSession(g, ctx.r3.u32, ctx.r4.u32, ctx.r7.u32, ctx.r8.u32,
                             Request(ctx.r9.u32), At<u32_be>(ctx.r10.u32));
}

// XSessionModify(handle, flags, public slots, private slots, request)
void AnswerModifySession(PPCContext& ctx, uint8_t* base) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_8255BE18)
  ctx.r3.u64 = UpdateSession(g, Request(ctx.r7.u32));
}

// XSessionDelete(handle, request)
void AnswerDeleteSession(PPCContext& ctx, uint8_t* base) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_8255BEB8)
  ctx.r3.u64 = UpdateSession(g, Request(ctx.r4.u32));
}

// XSessionArbitrationRegister(handle, flags, nonce, size*, results, request)
void AnswerRegisterArbitration(PPCContext& ctx, uint8_t* base) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_8255C208)
  ctx.r3.u64 = RegisterArbitration(g, At<u32_be>(ctx.r6.u32), ctx.r7.u32, Request(ctx.r8.u32));
}

// XSessionStart(handle, flags, request)
void AnswerStartSession(PPCContext& ctx, uint8_t* base) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_8255C2E0)
  ctx.r3.u64 = UpdateSession(g, Request(ctx.r5.u32));
}

// XSessionSearchEx(procedure, user, max results, users, property count,
// context count, properties, contexts, [stack] size*, results, request)
void AnswerSearchSessions(PPCContext& ctx, uint8_t* base) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_8255C428)
  const uint32_t size = guest::LoadU32(base, ctx.r1.u32 + 84);
  const uint32_t results = guest::LoadU32(base, ctx.r1.u32 + 92);
  const uint32_t request = guest::LoadU32(base, ctx.r1.u32 + 100);
  ctx.r3.u64 = SearchSessions(g, ctx.r5.u32, At<u32_be>(size), At<SessionSearchResults>(results),
                              Request(request));
}

// XUserReadProfileSettings(title, user, count, ids, size*, results, request)
void AnswerReadProfileSettings(PPCContext& ctx, uint8_t* base) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_8255CCB8)
  ctx.r3.u64 = ReadProfileSettings(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, At<u32_be>(ctx.r6.u32),
                                   At<u32_be>(ctx.r7.u32), ctx.r8.u32, Request(ctx.r9.u32));
}

}  // namespace sbx::online::offline

using namespace sbx::online::offline;

// --- The session layer's other entry points ---

// The network start-up (Network::StartUp's first step)
extern "C" REX_FUNC(sub_8255B950) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_8255B950)
  ctx.r3.u64 = StartNetwork(g);
}

// XSessionJoinLocal(handle, user count, users, private slots, request)
extern "C" REX_FUNC(sub_8255BF68) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_8255BF68)
  ctx.r3.u64 = UpdateSession(g, Request(ctx.r7.u32));
}

// XSessionJoinRemote(handle, user count, user ids, private slots, request)
extern "C" REX_FUNC(sub_8255C010) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_8255C010)
  ctx.r3.u64 = UpdateSession(g, Request(ctx.r7.u32));
}

// XSessionLeaveLocal(handle, user count, users, request)
extern "C" REX_FUNC(sub_8255C0B8) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_8255C0B8)
  ctx.r3.u64 = LeaveSession(g, Request(ctx.r6.u32));
}

// XSessionLeaveRemote(handle, user count, user ids, request)
extern "C" REX_FUNC(sub_8255C160) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_8255C160)
  ctx.r3.u64 = LeaveSession(g, Request(ctx.r6.u32));
}

// XSessionEnd(handle, request)
extern "C" REX_FUNC(sub_8255C378) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_8255C378)
  ctx.r3.u64 = UpdateSession(g, Request(ctx.r4.u32));
}

// XSessionWriteStats(handle, user id, view count, views, request)
extern "C" REX_FUNC(sub_8255C520) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_8255C520)
  ctx.r3.u64 = WriteSessionStats(g, ctx.r4.u64, Request(ctx.r7.u32));
}

// XInviteGetAcceptedInfo(user, info*)
extern "C" REX_FUNC(sub_8255C610) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_8255C610)
  ctx.r3.u64 = GetAcceptedInvite(g);
}

// XStorageDownloadToMemory(user, path, bytes, buffer, header bytes, results*,
// request)
extern "C" REX_FUNC(sub_8255C740) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_8255C740)
  ctx.r3.u64 = TransferStorage(g, false, ctx.r4.u32, Request(ctx.r9.u32));
}

// XStorageUploadFromMemory(user, path, bytes, buffer, request)
extern "C" REX_FUNC(sub_8255CA20) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_8255CA20)
  ctx.r3.u64 = TransferStorage(g, true, ctx.r4.u32, Request(ctx.r7.u32));
}

// XUserMuteListQuery(user, user id, muted*)
extern "C" REX_FUNC(sub_8255CD20) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_8255CD20)
  ctx.r3.u64 = QueryMuteList();
}

// XStorageBuildServerPath(user, storage, name, name length, item, path,
// length*)
extern "C" REX_FUNC(sub_8255CD70) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_8255CD70)
  ctx.r3.u64 = BuildStoragePath();
}

// XStorageBuildServerPathByXuid(user id, storage, name, name length, item,
// path, length*)
extern "C" REX_FUNC(sub_8255CE28) {
  SBX_SYSTEM_OFFLINE_FALLBACK(sub_8255CE28)
  ctx.r3.u64 = BuildStoragePath();
}
