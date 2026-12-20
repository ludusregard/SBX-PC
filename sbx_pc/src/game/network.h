// The game's network layer (network.cpp): the online
// session, the linked consoles (peers), the messages they exchange, the
// time-attack stats and the voice chat. docs/online.md has what SBX does
// under it (the sockets and the session calls).

#pragma once

#include "game/guest_types.h"
#include "game/system_events.h"
#include "game/system_library.h"

namespace game {

using guest::u16_be;
using guest::u32_be;
using u64_be = guest::be<uint64_t>;

// A message: its length (of what follows the length) as a big-endian u16, its
// type, then the type's payload. Payloads aren't aligned, so they're read and
// written as bytes (LoadU64Bytes, StoreU64Bytes).
struct NetMessage {
  // Types the layer itself sends or reads.
  static constexpr uint8_t kJoinRequest = 0;
  static constexpr uint8_t kJoinAnswer = 1;
  static constexpr uint8_t kConsoleInfo = 2;  // A console's users; none: it left.
  static constexpr uint8_t kStart = 4;       // The host starts the race.
  static constexpr uint8_t kReadyCheck = 5;
  static constexpr uint8_t kReady = 6;       // The answer to 5.
  static constexpr uint8_t kKeepAlive = 8;
  static constexpr uint8_t kVoice = 10;      // Sender id, chat data, its length at +1275.
  static constexpr uint8_t kMuteList = 11;   // Each user's id and muted ids.
  static constexpr uint8_t kRaceState = 12;
  static constexpr uint8_t kFlag18 = 18;     // Three one-shot flags (game messages).
  static constexpr uint8_t kFlag19 = 19;
  static constexpr uint8_t kFlag20 = 20;

  static constexpr uint32_t kVoiceData = 11;          // Type 10's chat data.
  static constexpr uint32_t kVoiceDataMax = 1264;
  static constexpr uint32_t kVoiceLength = 1275;      // Type 10's u16 data length.

  u16_be length;
  uint8_t type;
  uint8_t payload[1];  // At least.
};

// The payloads (from the message's +3, so byte arrays: nothing in them is
// aligned). Multi-byte values are big-endian.

// Type 0: a console asks to join; its users.
struct JoinRequestPayload {
  uint8_t id[8];  // Machine id.
  uint8_t count;
  uint8_t names[4][32];  // UTF-16.
  uint8_t slots[4];
  uint8_t user_ids[4][8];
  uint8_t voice[4][4];  // Each user registered for voice.
  uint8_t is_private[4];
  uint8_t regions[4][4];
  uint8_t words332[4][4];  // NetPeer's unknown_332, unknown_348, unknown_364.
  uint8_t words348[4][4];
  uint8_t words364[4][4];
  uint8_t unknown_257;
};
GUEST_SIZE(JoinRequestPayload, 258);
GUEST_OFFSET(JoinRequestPayload, user_ids, 141);
GUEST_OFFSET(JoinRequestPayload, is_private, 189);
GUEST_OFFSET(JoinRequestPayload, words364, 241);

// Type 1: the host's answer (0 joined, 1 full, 2 refused), its record and
// the match's settings.
struct JoinAnswerPayload {
  uint8_t result[4];
  uint8_t id[8];
  uint8_t nonce[8];
  uint8_t race_count[4];
  uint8_t game_mode[4];
  uint8_t unknown_28[4];
  uint8_t count;
  uint8_t names[4][32];
  uint8_t user_ids[4][8];
  uint8_t voice[4][4];
  uint8_t slots[4];  // The session's public and private slots.
  uint8_t flags[4];  // The session's flags.
  uint8_t regions[4][4];
  uint8_t words332[4][4];
  uint8_t words348[4][4];
  uint8_t words364[4][4];
  uint8_t unknown_281;
};
GUEST_SIZE(JoinAnswerPayload, 282);
GUEST_OFFSET(JoinAnswerPayload, names, 33);
GUEST_OFFSET(JoinAnswerPayload, slots, 209);
GUEST_OFFSET(JoinAnswerPayload, regions, 217);

// Type 2: a console's users; a count of 0: it left.
struct ConsoleInfoPayload {
  uint8_t id[8];
  uint8_t count;
  uint8_t names[4][32];
  uint8_t user_ids[4][8];
  uint8_t voice[4][4];
  uint8_t regions[4][4];
  uint8_t words332[4][4];
  uint8_t words348[4][4];
  uint8_t words364[4][4];
  uint8_t unknown_249;
};
GUEST_SIZE(ConsoleInfoPayload, 250);
GUEST_OFFSET(ConsoleInfoPayload, regions, 185);

// Type 11: each of the sender's users and the ids they muted.
struct MuteListPayload {
  uint8_t unknown_0[8];
  uint8_t count;
  uint8_t user_ids[4][8];
  uint8_t muted_counts[4];
  uint8_t muted_ids[4][8][8];
  uint8_t unknown_301;
};
GUEST_SIZE(MuteListPayload, 302);
GUEST_OFFSET(MuteListPayload, muted_counts, 41);
GUEST_OFFSET(MuteListPayload, muted_ids, 45);

// Types 13 to 15: a car's data (760, 480 and 640 bytes) after 16 bytes.
struct CarDataPayload {
  uint8_t unknown_0[16];
  uint8_t data[760];
};

// A linked console, or the local one: the player records the network keeps
// (NetPlayers, game/system_events.h, 384 bytes: the machine id, the address,
// the user count, the users' names and ids).
using NetPeer = NetPlayers;

// The linked consoles (a std::vector of 384-byte NetPeers, at 0x826B6DC4).
struct PeerList {
  static constexpr uint32_t kAddress = 0x826B6DC4;

  u32_be unknown_0;
  guest::ptr<NetPeer> first;
  guest::ptr<NetPeer> last;
  guest::ptr<NetPeer> end;

};
GUEST_SIZE(PeerList, 16);

// A checked vector iterator: the list and the element.
struct PeerIterator {
  guest::ptr<PeerList> list;
  guest::ptr<NetPeer> peer;
};
GUEST_SIZE(PeerIterator, 8);

// A std::set<uint64_t> node (the users' ids), and the set (a red-black
// tree with a head node).
struct IdSetNode {
  guest::ptr<IdSetNode> left;
  guest::ptr<IdSetNode> parent;
  guest::ptr<IdSetNode> right;
  uint8_t unknown_12[4];
  u64_be key;
  uint8_t color;   // 1 black.
  uint8_t is_nil;  // The head.
  uint8_t unknown_26[6];
};
GUEST_SIZE(IdSetNode, 32);
GUEST_OFFSET(IdSetNode, key, 16);
GUEST_OFFSET(IdSetNode, is_nil, 25);

struct IdSet {
  u32_be unknown_0;
  guest::ptr<IdSetNode> head;
  u32_be size;
};
GUEST_SIZE(IdSet, 12);

struct IdSetIterator {
  guest::ptr<IdSet> set;
  guest::ptr<IdSetNode> node;
};
GUEST_SIZE(IdSetIterator, 8);

// The local console's record (0x826B7130) and each local user's muted ids.
struct LocalPlayers {
  static constexpr uint32_t kAddress = 0x826B7130;

  NetPeer players;
  IdSet muted[4];
};
GUEST_SIZE(LocalPlayers, 432);
GUEST_OFFSET(LocalPlayers, muted, 384);

// The online session (0x826B72E0). `state` is the session step under way
// (the Step constants); each step's request completes in `request`.
struct NetSession {
  static constexpr uint32_t kAddress = 0x826B72E0;

  enum Step : uint32_t {
    kIdle = 0,
    kCreate = 1,
    kCreated = 2,
    kRegister = 4,     // Arbitration registration.
    kRegistered = 5,
    kStart = 6,
    kStarted = 7,
    kEnd = 8,
    kEnded = 9,
    kModified = 10,
    kDelete = 11,
    kCreateRanked = 12,
  };

  u32_be handle;    // -1 for none.
  u32_be hosting;
  uint8_t info[60];  // The session's info (id, host address, key).
  uint8_t unknown_68[4];
  u64_be nonce;
  u32_be flags;
  u32_be user;
  u32_be status_text;  // A debug text (UTF-16), 0 for none.
  OverlappedRecord request;
  u32_be public_slots;
  u32_be private_slots;
  u32_be public_filled;
  u32_be private_filled;
  u32_be registrants;  // The arbitration results' buffer.
  u32_be state;
};
GUEST_SIZE(NetSession, 144);
GUEST_OFFSET(NetSession, flags, 80);
GUEST_OFFSET(NetSession, request, 92);
GUEST_OFFSET(NetSession, state, 140);

// A session search's context (Xbox Live: XUSER_CONTEXT): an id and its value.
struct SearchContext {
  u32_be id;
  u32_be value;
};
GUEST_SIZE(SearchContext, 8);

// The voice chat (0x826B6F60): the voice engine, each local user's state and
// outgoing chat data.
struct VoiceChat {
  static constexpr uint32_t kAddress = 0x826B6F60;
  static constexpr uint32_t kBufferSize = 100;

  u32_be engine;           // The voice engine's object.
  u32_be registered[4];    // By local user.
  u32_be unknown_20[4];
  uint8_t chat_data[4][kBufferSize];
  u16_be chat_length[4];
  u32_be last_sent;  // Tick of the last chat data sent.
  u32_be handle;
  uint8_t unknown_452[4];
  guest::ptr<LocalPlayers> players;
  uint8_t unknown_460[4];
};
GUEST_SIZE(VoiceChat, 464);
GUEST_OFFSET(VoiceChat, chat_data, 36);
GUEST_OFFSET(VoiceChat, chat_length, 436);
GUEST_OFFSET(VoiceChat, last_sent, 444);
GUEST_OFFSET(VoiceChat, players, 456);

// The network manager (0x826B6F60).
struct NetworkManager {
  u32_be unknown[9];
};
GUEST_SIZE(NetworkManager, 36);

// A u64 stored as 8 big-endian bytes at any alignment.
inline uint64_t LoadU64Bytes(const uint8_t* p) {
  uint64_t v = 0;
  for (int i = 0; i < 8; i++) {
    v = (v << 8) | p[i];
  }
  return v;
}
inline void StoreU64Bytes(uint8_t* p, uint64_t v) {
  for (int i = 7; i >= 0; i--) {
    p[i] = uint8_t(v);
    v >>= 8;
  }
}
inline uint16_t LoadU16Bytes(const uint8_t* p) { return uint16_t((p[0] << 8) | p[1]); }
inline void StoreU16Bytes(uint8_t* p, uint16_t v) {
  p[0] = uint8_t(v >> 8);
  p[1] = uint8_t(v);
}

namespace network {

// Message::PayloadSize (sub_82147010)
uint32_t PayloadSize(const NetMessage* message);
// Message::SetLength (sub_821470B8): the length word set; the bytes to send.
uint32_t SetLength(NetMessage* message);
// Network::Send (sub_821492C0): a datagram to `address` (0: this console).
void Send(guest::Guest& g, NetMessage* message, uint32_t address);
// Network::SendReliable (sub_82149398): on the stream to `address`.
void SendReliable(guest::Guest& g, NetMessage* message, uint32_t address);
// Network::DropPeer (sub_82148610): the others told that `address` left.
void DropPeer(guest::Guest& g, uint32_t address);
// NetSession::SetStep (sub_8214D3A0)
void SetSessionStep(guest::Guest& g, NetSession* session, uint32_t step, uint32_t ranked);
// NetSession::Poll (sub_8214D7D0): the step's request, once it completes.
void PollSession(guest::Guest& g, NetSession* session);
// Network::OnSessionEvent (sub_8214AB50)
void OnSessionEvent(guest::Guest& g, uint32_t event);
// Network::Receive (sub_8214BFC0): every message waiting, by type.
void Receive(guest::Guest& g);
// Network::SendKeepAlives (sub_82149610)
void SendKeepAlives(guest::Guest& g);
// Network::SendMuteList (sub_821494B8)
void SendMuteList(guest::Guest& g);
// Network::SendVoice (sub_821496F8)
void SendVoice(guest::Guest& g);

// Voice chat.
// VoiceChat::UpdateUsers (sub_8214DE80): local users registered or not.
void UpdateVoiceUsers(guest::Guest& g, VoiceChat* voice);
// VoiceChat::HasData (sub_8214E0E8): chat data to send.
bool VoiceHasData(guest::Guest& g, VoiceChat* voice);

// The game's calls (their guest addresses' adapters call these).
// Network::SetUp (sub_8214C7F8)
void SetUp(guest::Guest& g, uint32_t host);
// NetworkManager::NetworkManager (sub_8214DCD0)
void ConstructNetworkManager(NetworkManager* manager);
// Network::CloseStreams (sub_82147280)
void CloseStreams(guest::Guest& g);
// Network::SetSessionDetails (sub_821473B0)
void SetSessionDetails(guest::Guest& g);
// Network::BeginSession (sub_82147828)
void BeginSession(guest::Guest& g, uint32_t is_private);
// Network::ReadRankings (sub_82147E38): from `rank`, or around `user_id`.
void ReadRankings(guest::Guest& g, uint32_t rank, uint64_t user_id);
// Network::WriteAllStats (sub_82148F78): true while busy.
bool WriteAllStats(guest::Guest& g);
// Network::SendStart (sub_82149838), Network::SendReadyCheck (sub_821498F8)
void SendStart(guest::Guest& g);
void SendReadyCheck(guest::Guest& g);
// Network::AcceptInvite (sub_8214A290)
void AcceptInvite(guest::Guest& g);
// Network::CheckPrivilege (sub_8214DC90): whether `user` has `privilege`.
bool CheckPrivilege(guest::Guest& g, uint32_t user, uint32_t privilege);
// IdSet::IdSet (sub_82149268), IdSet::~IdSet (sub_8214B150)
void Construct(guest::Guest& g, IdSet* set);
void DestroySet(guest::Guest& g, IdSet* set);
// NetSession::NetSession (sub_8214CC78), Close (sub_8214CCE8), Modify (sub_8214CDE8)
void ConstructSession(NetSession* session);
void CloseSession(guest::Guest& g, NetSession* session);
void ModifySession(guest::Guest& g, NetSession* session, uint32_t flags);
// VoiceChat::Shutdown (sub_8214DD00)
void ShutDownVoice(guest::Guest& g, VoiceChat* voice);
// NetState::Set (sub_82149B80), from online/sockets.cpp's wrapper.
void ApplyNetState(guest::Guest& g, int32_t state);

}  // namespace network
}  // namespace game
