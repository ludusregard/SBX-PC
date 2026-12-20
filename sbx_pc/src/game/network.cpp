// The game's network layer (see network.h): the session's steps, the linked
// consoles, the sends, the keep-alives, the stats and the voice chat. The
// socket, session, stats and voice engine calls underneath are SBX's (src/online)
// or the system library's, called as the game calls them.

#include "game/network.h"
#include "hooks/online_cars.h"
#include "game/c_runtime.h"

#include "base/float_convert.h"
#include "base/integer_ops.h"
#include "base/settings.h"
#include "game/ai_drivers.h"
#include "game/memory.h"
#include "game/mode_tick.h"
#include "game/online_requests.h"
#include "game/std_types.h"
#include "game/threads.h"
#include "game/voice.h"
#include "game/xapi.h"
#include "game/files.h"
#include "game/sound_cues.h"
#include "game/voice.h"
#include "online/offline_answers.h"
#include "online/sessions.h"
#include "online/sockets.h"
#include "online/stats.h"
#include "renderer/buffers.h"

#include <cstring>


namespace game::network {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;
using guest::StackFrame;

// The layer's state (writable).
constexpr uint32_t kRequest = 0x826B5D58;         // The stats and profile requests' record.
constexpr uint32_t kReceivedTime = 0x826B5D74;    // The peer's race state: its time,
constexpr uint32_t kReceivedRotation = 0x826B5E7C;  // rotation (4 floats),
constexpr uint32_t kReceivedPosition = 0x826B5E94;  // position (3 floats),
constexpr uint32_t kReceivedInput = 0x826B5FC4;     // car input (20 bytes)
constexpr uint32_t kReceivedItem = 0x826B6104;      // and item word.
constexpr uint32_t kStatsSpec = 0x826B5FD8;       // The stats read's view and columns.
constexpr uint32_t kRaceStats = 0x826B6060;       // The race stats' four properties,
constexpr uint32_t kRaceOutcomes = 0x826B5E8C;    // by race: 1 a win,
constexpr uint32_t kRaceScores = 0x826B60FC;      // and a score.
constexpr uint32_t kSkillStats = 0x826B60C0;      // The skill view's two properties.
constexpr uint32_t kStatsViews = 0x826B6108;      // The two views written.
constexpr uint32_t kStatsLeft = 0x826B6120;       // 60 bytes cleared at start-up.
constexpr uint32_t kDatagramSocket = 0x826B6570;  // Port 1000.
constexpr uint32_t kNetState = 0x826B6574;
constexpr uint32_t kStatsWriteStep = 0x826B6578;
constexpr uint32_t kNetBuffer = 0x826B657C;
constexpr uint32_t kInviteListener = 0x826B6580;
constexpr uint32_t kNetListener = 0x826B6584;
constexpr uint32_t kUnknown6590 = 0x826B6590;     // -1 at start-up.
constexpr uint32_t kStatsResults = 0x826B65A0;    // The stats read's results.
constexpr uint32_t kReadyCheckTick = 0x826B65A4;
constexpr uint32_t kRankingRead = 0x826B65AC;     // The rankings read the ranking columns.
constexpr uint32_t kRankingPending = 0x826B65B0;
constexpr uint32_t kFlag18 = 0x826B65BC;          // Set by messages 18, 19 and 20.
constexpr uint32_t kFlag19 = 0x826B65C8;
constexpr uint32_t kFlag20 = 0x826B65CC;
constexpr uint32_t kRaceIndex = 0x826B65DE;       // Byte: the race stats written.
constexpr uint32_t kUnranked = 0x826B65E4;        // Player match (no arbitration).
constexpr uint32_t kGameType = 0x826B6D40;        // Context 0x800B.
constexpr uint32_t kGameMode = 0x826B6D44;        // Context 2.
constexpr uint32_t kLastKeepAlive = 0x826B6DAC;
constexpr uint32_t kInvitePending = 0x826B6DB8;
constexpr uint32_t kNetHost = 0x826B6DBC;
constexpr uint32_t kDefaultPeer = 0x826B6DD8;     // The host, for a console that joined.
constexpr uint32_t kStatsWritePeer = 0x826B6F58;  // PeerIterator.
constexpr uint32_t kPlayerUsers = 0x826AA884;     // Player 0's user.
constexpr uint32_t kStreamSocket = 0x82608ABC;    // Port 1006: listening, or connected.
constexpr uint32_t kAcceptedSocket = 0x82608AC0;  // The host's accepted stream.

// The session's properties (XUserSetProperty), by id, from these words.
struct SessionProperty {
  uint32_t id;
  uint32_t size;
  uint32_t value;
};
constexpr SessionProperty kSessionProperties[] = {
    {0x10000007, 4, 0x826B6D4C}, {0x1000000A, 4, 0x826B6D48}, {0x10000002, 4, 0x826B6D50},
    {0x20000008, 8, 0x826B6D68}, {0x20000005, 8, 0x826B6D58}, {0x20000004, 8, 0x826B6D60},
    {0x20000010, 8, 0x826B6D70}, {0x20000011, 8, 0x826B6D78}, {0x20000012, 8, 0x826B6D80},
};
constexpr SessionProperty kRankedProperty = {0x2000000D, 4, 0x826B6D54};
constexpr uint32_t kGameTypeContext = 0x800B;
constexpr uint32_t kGameModeContext = 2;
constexpr uint32_t kUnrankedContext = 0x800A;

// Debug texts the session leaves (read-only, UTF-16).
constexpr uint32_t kNotHostingText = 0x82008ED4;
constexpr uint32_t kRegisterFailedText = 0x82009090;
constexpr uint32_t kStartFailedText = 0x820090D4;
constexpr uint32_t kEndFailedText = 0x82009104;

// The voice engine's processing modes (read-only words; named by their use).
constexpr uint32_t kChatMode = 0x82064308;        // Started for every talker.
constexpr uint32_t kLoopbackMode = 0x8206430C;    // Local only, stopped once chat starts.

constexpr uint32_t kThisConsole = 0;  // The address read-only 0x82008DDC holds.
constexpr uint32_t kLoopback = 0x7F000001;
constexpr uint16_t kDatagramPort = 1000;
constexpr uint16_t kStreamPort = 1006;
constexpr uint32_t kNonBlocking = 0x8004667E;  // FIONBIO
constexpr uint32_t kPeerTimeout = 10000;       // ms without a message.
constexpr uint32_t kKeepAliveInterval = 1000;
constexpr uint32_t kStatsView = 0xFFFF0000;    // The skill view.
constexpr uint32_t kRaceStatsView = 18;
constexpr uint32_t kMoreData = 122;            // ERROR_INSUFFICIENT_BUFFER
constexpr uint32_t kFailed = 0x80004005;

u32_be& Word(uint32_t address) { return *At<u32_be>(address); }
NetSession* Session() { return At<NetSession>(NetSession::kAddress); }
PeerList* Peers() { return At<PeerList>(PeerList::kAddress); }
NetPeer* DefaultPeer() { return At<NetPeer>(kDefaultPeer); }
LocalPlayers* Local() { return At<LocalPlayers>(LocalPlayers::kAddress); }
VoiceChat* Voice() { return At<VoiceChat>(VoiceChat::kAddress); }
bool Hosting() { return Session()->hosting != 0; }

// GetTickCount (sub_82293130)
uint32_t Ticks(Guest& g) { return game::xapi::TickCount(); }
// XGetOverlappedExtendedError (sub_82293140): also called with 0 after a
// failed call, which the game ignores.
int32_t RequestError(Guest& g, OverlappedRecord* request) {
  return int32_t(threads::SystemOverlappedExtendedError(g, request));
}
void NoteFailure(Guest& g) { threads::SystemOverlappedExtendedError(g, 0u); }

void ClearRequest(OverlappedRecord* request) { std::memset(request, 0, sizeof(OverlappedRecord)); }

constexpr uint32_t kNeverPlay = 0xFFFFFFFF;  // A muted talker's playback priority.

void* Engine(VoiceChat* voice) { return At<uint8_t>(voice->engine); }

// A socket address (sockaddr_in) on the frame: bytes past the address are
// left as the frame holds them, as the game leaves them.
struct SocketAddress {
  guest::u16_be family;
  guest::u16_be port;
  u32_be address;
  uint8_t zero[8];
};
GUEST_SIZE(SocketAddress, 16);
constexpr uint16_t kInternet = 2;

uint32_t PeerCount(const PeerList* list) {
  return uint32_t(list->last.address - list->first.address) / uint32_t(sizeof(NetPeer));
}

}  // namespace

// --- Messages and sends ---

uint32_t PayloadSize(const NetMessage* message) {
  switch (message->type) {
    case 0:
      return 258;
    case 1:
      return 282;
    case 2:
      return 250;
    case 3:
    case 7:
      return 17;
    case 10:
      return 9;
    case 11:
      return 302;
    case 12:
      return 73;
    case 13:
      return 777;
    case 14:
      return 497;
    case 15:
      return 657;
    case 23:
      return 7;
    case 24:
      return 2;
    case 25:
      return 4;
    case 26:
      return 5;
    case hooks::online_cars::kCarKeyMessage:  // SBX's car key (hooks/online_cars.h)
      return hooks::online_cars::kCarKeyMessageBytes;
    default:
      return 1;
  }
}

uint32_t SetLength(NetMessage* message) {
  const uint32_t size = PayloadSize(message);
  message->length = uint16_t(size);
  uint16_t bytes = uint16_t(size + 2);
  if (message->type == NetMessage::kVoice) {
    bytes = uint16_t(bytes + LoadU16Bytes(reinterpret_cast<uint8_t*>(message) + NetMessage::kVoiceLength));
  }
  return bytes;
}

namespace {

// The destination on the frame: `port` at `address`, this console's own
// address given as the loopback.
SocketAddress* Destination(StackFrame& frame, uint32_t address, bool set_port, uint16_t port) {
  SocketAddress* to = At<SocketAddress>(frame.Local(80));
  std::memset(reinterpret_cast<uint8_t*>(to) + 2, 0, 14);
  to->address = address;
  to->family = kInternet;
  if (set_port) {
    to->port = port;
  }
  return to;
}

// sendto (sub_82442C60): the bytes sent.
int32_t SendTo(Guest& g, uint32_t socket, NetMessage* message, uint32_t bytes, SocketAddress* to) {
  return int32_t(sbx::online::SocketSendTo(g, socket, guest::AddressOf(message), bytes, 0u,
                                           guest::AddressOf(to), uint32_t(sizeof(SocketAddress))));
}

}  // namespace

void Send(Guest& g, NetMessage* message, uint32_t address) {
  StackFrame frame(g.ctx, 128);
  SocketAddress* to = Destination(frame, address, true, kDatagramPort);
  if (address == kThisConsole) {
    to->address = kLoopback;
  }
  const uint32_t bytes = SetLength(message);
  const int32_t sent = SendTo(g, Word(kDatagramSocket), message, bytes, to);
  if (sent != int32_t(SetLength(message))) {
    DropPeer(g, address);
  }
}

void SendReliable(Guest& g, NetMessage* message, uint32_t address) {
  StackFrame frame(g.ctx, 128);
  SocketAddress* to = Destination(frame, address, false, 0);
  uint32_t socket;
  uint32_t bytes;
  if (address == kThisConsole) {
    to->port = kDatagramPort;
    to->address = kLoopback;
    bytes = SetLength(message);
    socket = Word(kDatagramSocket);
  } else {
    to->port = kStreamPort;
    bytes = SetLength(message);
    socket = Hosting() ? Word(kAcceptedSocket) : Word(kStreamSocket);
  }
  const int32_t sent = SendTo(g, socket, message, bytes, to);
  if (sent != int32_t(SetLength(message))) {
    sbx::online::SocketLastError(g);  // WSAGetLastError
    DropPeer(g, address);
  }
}

namespace {

// A message on a 1,392-byte frame (the original's), the type set; the rest
// of it is what the frame holds until the sender writes it.
NetMessage* FrameMessage(StackFrame& frame, uint8_t type) {
  NetMessage* message = At<NetMessage>(frame.Local(80));
  message->type = type;
  return message;
}

void SendToAll(Guest& g, NetMessage* message) {
  PeerList* list = Peers();
  for (NetPeer* peer = list->first; peer != list->last; peer++) {
    Send(g, message, peer->address);
  }
}

}  // namespace

void DropPeer(Guest& g, uint32_t address) {
  StackFrame frame(g.ctx, 1392);
  NetSession* session = Session();
  if (session->hosting == 0) {
    session->status_text = kNotHostingText;
    return;
  }
  Word(kAcceptedSocket) = 0xFFFFFFFF;
  PeerList* list = Peers();
  uint64_t id = 0;
  for (NetPeer* peer = list->first; peer != list->last; peer++) {
    if (peer->address == address) {
      id = LoadU64Bytes(peer->machine_id);
    }
  }
  if (id == 0) {
    return;
  }
  NetMessage* message = FrameMessage(frame, NetMessage::kConsoleInfo);
  ConsoleInfoPayload* info = reinterpret_cast<ConsoleInfoPayload*>(message->payload);
  StoreU64Bytes(info->id, id);
  info->count = 0;
  for (NetPeer* peer = list->first; peer != list->last; peer++) {
    if (peer->address != address) {
      Send(g, message, peer->address);
    }
  }
  Send(g, message, kThisConsole);
}

namespace {
void BuildMuteList(Guest& g, VoiceChat* voice, MuteListPayload* list);
}

// Network::SendMuteList: each local user's id and muted ids to the host, or
// to every linked console.
void SendMuteList(Guest& g) {
  StackFrame frame(g.ctx, 1392);
  NetMessage* message = FrameMessage(frame, NetMessage::kMuteList);
  BuildMuteList(g, Voice(), reinterpret_cast<MuteListPayload*>(message->payload));
  if (!Hosting()) {
    Send(g, message, DefaultPeer()->address);
    return;
  }
  SendToAll(g, message);
}

namespace {

// Network::PingPeer (sub_821495A0): a keep-alive; a console not heard from
// for 10 s is dropped (then E_FAIL).
uint32_t PingPeer(Guest& g, NetPeer* peer) {
  StackFrame frame(g.ctx, 1376);
  NetMessage* message = FrameMessage(frame, NetMessage::kKeepAlive);
  Send(g, message, peer->address);
  if (Ticks(g) - peer->last_heard > kPeerTimeout) {
    DropPeer(g, peer->address);
    return kFailed;
  }
  return 0;
}

}  // namespace

void SendKeepAlives(Guest& g) {
  StackFrame frame(g.ctx, 112);  // The original's frame, so callees' records sit where they did.
  const uint32_t now = Ticks(g);
  if (now - Word(kLastKeepAlive) < kKeepAliveInterval) {
    return;
  }
  Word(kLastKeepAlive) = now;
  if (!Hosting()) {
    PingPeer(g, DefaultPeer());
    return;
  }
  PeerList* list = Peers();
  for (NetPeer* peer = list->first; peer != list->last; peer++) {
    if (int32_t(PingPeer(g, peer)) < 0) {
      return;
    }
  }
}

namespace {
uint32_t TakeVoiceData(Guest& g, VoiceChat* voice, uint8_t* out, uint32_t space);
}

void SendVoice(Guest& g) {
  StackFrame frame(g.ctx, 1392);
  NetMessage* message = FrameMessage(frame, NetMessage::kVoice);
  uint8_t* bytes = reinterpret_cast<uint8_t*>(message);
  StoreU64Bytes(message->payload, LoadU64Bytes(Local()->players.machine_id));
  StoreU16Bytes(bytes + NetMessage::kVoiceLength, 0);
  const uint32_t header = SetLength(message);
  const uint32_t taken = TakeVoiceData(g, Voice(), bytes + NetMessage::kVoiceData,
                                       uint16_t(NetMessage::kVoiceDataMax - header));
  StoreU16Bytes(bytes + NetMessage::kVoiceLength, uint16_t(taken));
  if (!Hosting()) {
    Send(g, message, DefaultPeer()->address);
  }
  SendToAll(g, message);
}

// Network::SendStart (sub_82149838): the start to every linked console and
// this one, on the streams.
void SendStart(Guest& g) {
  StackFrame frame(g.ctx, 1392);
  NetMessage* message = FrameMessage(frame, NetMessage::kStart);
  PeerList* list = Peers();
  for (NetPeer* peer = list->first; peer != list->last; peer++) {
    SendReliable(g, message, peer->address);
  }
  SendReliable(g, message, kThisConsole);
}

// Network::SendReadyCheck (sub_821498F8): each linked console asked to
// answer (Network::OnReady marks it present); net state 4099.
void SendReadyCheck(Guest& g) {
  StackFrame frame(g.ctx, 1392);
  Word(kReadyCheckTick) = Ticks(g);
  Word(kNetState) = 4099;
  NetMessage* message = FrameMessage(frame, NetMessage::kReadyCheck);
  PeerList* list = Peers();
  for (NetPeer* peer = list->first; peer != list->last; peer++) {
    peer->present = 0;
    Send(g, message, peer->address);
  }
}

// --- Sockets ---

namespace {

uint32_t OpenSocket(Guest& g, uint32_t type, uint32_t protocol) {
  return sbx::online::SocketOpen(g, uint32_t(kInternet), type, protocol);  // socket
}

// bind (sub_82442BC8) to `port` on any address, then ioctlsocket
// (sub_82442BB0) non-blocking.
void BindNonBlocking(Guest& g, StackFrame& frame, uint32_t socket, uint32_t socket_word,
                     uint16_t port) {
  SocketAddress* at = At<SocketAddress>(frame.Local(96));
  at->family = kInternet;
  at->address = 0;
  at->port = port;
  sbx::online::SocketBind(g, socket, guest::AddressOf(at), uint32_t(sizeof(SocketAddress)));
  u32_be* on = At<u32_be>(frame.Local(80));
  *on = 1;
  sbx::online::SocketIoctl(g, uint32_t(Word(socket_word)), kNonBlocking, guest::AddressOf(on));
}

// Network::OpenDatagramSocket (sub_82147200): port 1000.
void OpenDatagramSocket(Guest& g) {
  StackFrame frame(g.ctx, 128);
  const uint32_t socket = OpenSocket(g, 2, 254);  // SOCK_DGRAM, the secure datagram protocol
  Word(kDatagramSocket) = socket;
  BindNonBlocking(g, frame, socket, kDatagramSocket, kDatagramPort);
}

}  // namespace

// Network::CloseStreams (sub_82147280): closesocket (sub_82442BA0) on the
// host's accepted stream and the stream.
void CloseStreams(Guest& g) {
  if (Hosting() && Word(kAcceptedSocket) != 0xFFFFFFFF) {
    sbx::online::SocketClose(g, uint32_t(Word(kAcceptedSocket)));
  }
  if (Word(kStreamSocket) != 0xFFFFFFFF) {
    sbx::online::SocketClose(g, uint32_t(Word(kStreamSocket)));
  }
}

namespace {

// Network::OpenStreamSocket (sub_821472D8): port 1006, the old one closed.
void OpenStreamSocket(Guest& g) {
  StackFrame frame(g.ctx, 128);
  if (Word(kStreamSocket) != 0xFFFFFFFF) {
    sbx::online::SocketClose(g, uint32_t(Word(kStreamSocket)));  // closesocket
  }
  const uint32_t socket = OpenSocket(g, 1, 6);  // SOCK_STREAM, TCP
  Word(kStreamSocket) = socket;
  BindNonBlocking(g, frame, socket, kStreamSocket, kStreamPort);
}

// Network::Connect (sub_82147368): the stream to `address`, port 1006
// (connect, sub_82442BE0).
void Connect(Guest& g, uint32_t address) {
  StackFrame frame(g.ctx, 112);
  SocketAddress* to = At<SocketAddress>(frame.Local(80));
  to->address = address;
  to->port = kStreamPort;
  to->family = kInternet;
  sbx::online::SocketConnect(g, uint32_t(Word(kStreamSocket)), guest::AddressOf(to),
                             uint32_t(sizeof(SocketAddress)));
}

}  // namespace

// --- Start-up and the session's settings ---

namespace {

// Network::StartUp (sub_82147110): the network started, the listeners
// made, the state cleared; `host` kept.
void StartUp(Guest& g, uint32_t host) {
  StackFrame frame(g.ctx, 96);  // The original's frame, so callees' records sit where they did.
  sbx::online::offline::StartNetwork(g);  // The network start-up (WSAStartup and the secure layer)
  Word(kInviteListener) = system_library::CreateListener(2);
  Word(kNetListener) = system_library::CreateListener(1);
  Word(kNetBuffer) = 0;
  Word(kUnknown6590) = 0xFFFFFFFF;
  std::memset(At<uint8_t>(kStatsLeft), 0, 60);
  std::memset(At<uint8_t>(kRequest), 0, sizeof(OverlappedRecord));
  Word(kInvitePending) = 0;
  Word(kNetHost) = host;
  std::memset(Local(), 0, sizeof(NetPeer));
}

// XUserSetProperty (sub_82292A58) and XUserSetContext (sub_822929B0).
void SetProperty(Guest& g, const SessionProperty& property) {
  game::xapi::SetUserProperty(g, uint32_t(Session()->user), property.id, property.size, property.value);
}
void SetContext(Guest& g, uint32_t id, uint32_t value) {
  game::xapi::SetUserContext(g, uint32_t(Session()->user), id, value);
}

}  // namespace

// Network::SetSessionDetails (sub_821473B0): the properties and contexts the
// session is created with.
void SetSessionDetails(Guest& g) {
  if (Word(kUnranked) == 0) {
    SetProperty(g, kRankedProperty);
  }
  for (const SessionProperty& property : kSessionProperties) {
    SetProperty(g, property);
  }
  SetContext(g, kGameTypeContext, Word(kGameType));
  SetContext(g, kGameModeContext, Word(kGameMode));
  SetContext(g, kUnrankedContext, Word(kUnranked));
}

namespace {

// Network::OnFlagMessage (sub_821477D8)
void OnFlagMessage(const NetMessage* message) {
  if (message->type == NetMessage::kFlag18) {
    Word(kFlag18) = 1;
  }
  if (message->type == NetMessage::kFlag19) {
    Word(kFlag19) = 1;
  }
  if (message->type == NetMessage::kFlag20) {
    Word(kFlag20) = 1;
  }
}

}  // namespace

// Network::BeginSession (sub_82147828): a session made (this console not
// yet hosting), its users private or not.
void BeginSession(Guest& g, uint32_t is_private) {
  StackFrame frame(g.ctx, 112);  // The original's frame, so callees' records sit where they did.
  NetSession* session = Session();
  Local()->players.is_private = is_private;
  session->hosting = 0;
  SetContext(g, kUnrankedContext, Word(kUnranked));
  SetContext(g, kGameTypeContext, Word(kGameType));
  session->flags = 46;
  if (Word(kUnranked) == 0) {
    session->flags = 62;
  }
  SetSessionStep(g, session, NetSession::kCreate, 0);
}

// --- Stats ---

namespace {

using game::StatsProperty;
using game::StatsSpec;

// A view written (XSESSION_VIEW_PROPERTIES).
struct StatsView {
  u32_be view;
  u32_be count;
  u32_be properties;
};
GUEST_SIZE(StatsView, 12);

constexpr uint32_t kSkillMuColumn = 63;
constexpr uint32_t kSkillSigmaColumn = 64;
constexpr uint32_t kSkillGamesColumn = 62;

// The stats read's results (XUSER_STATS_READ_RESULTS): views, their rows,
// each row's columns.
struct StatsReadColumn {
  guest::u16_be id;
  uint8_t unknown_2[6];
  uint8_t type;
  uint8_t unknown_9[7];
  guest::be<double> value;
};
GUEST_SIZE(StatsReadColumn, 24);
struct StatsReadRow {
  uint8_t unknown_0[44];
  guest::ptr<StatsReadColumn> columns;
};
GUEST_SIZE(StatsReadRow, 48);
struct StatsViewResult {
  u32_be view;
  u32_be total_rows;
  u32_be row_count;
  guest::ptr<StatsReadRow> rows;
};
struct StatsResults {
  u32_be view_count;
  guest::ptr<StatsViewResult> views;
};

// Network::ReadSkill (sub_82147B08): a console's users' skill (mu, sigma),
// 3 and 1 for a user with none. XUserReadStats (sub_82292B00), first for the
// size.
void ReadSkill(Guest& g, NetPeer* peer) {
  StackFrame frame(g.ctx, 160);
  if (Word(kStatsResults) != 0) {
    memory::OperatorDeleteArray(g, uint32_t(Word(kStatsResults)));  // operator delete[]
    Word(kStatsResults) = 0;
  }
  u64_be* ids = At<u64_be>(frame.Local(96));
  if (peer->count != 0) {
    game::crt::CopyForward(guest::AddressOf(ids), guest::AddressOf(peer->user_ids), uint32_t(peer->count) * 8);  // memcpy
  }
  StatsSpec* spec = At<StatsSpec>(kStatsSpec);
  spec->view = kStatsView;
  spec->column_count = 2;
  spec->columns[0] = kSkillMuColumn;
  spec->columns[1] = kSkillSigmaColumn;
  u32_be* size = At<u32_be>(frame.Local(80));
  *size = 0;
  if (sbx::online::UserReadStats(g, 0u, uint32_t(peer->count), AddressOf(ids), 1u, AddressOf(spec),
                                 AddressOf(size), 0u, 0u) != kMoreData) {
    return;
  }
  Word(kStatsResults) = memory::OperatorNewArray(g, uint32_t(*size));  // operator new[]
  if (sbx::online::UserReadStats(g, 0u, uint32_t(peer->count), AddressOf(ids), 1u, AddressOf(spec),
                                 AddressOf(size), uint32_t(Word(kStatsResults)), 0u) != 0) {
    return;
  }
  const StatsViewResult* view = At<StatsResults>(Word(kStatsResults))->views;
  for (uint32_t i = 0; i < peer->count; i++) {
    const double mu = view->rows.get()[i].columns->value;
    peer->skill_mu[i] = mu;
    const double sigma = view->rows.get()[i].columns.get()[1].value;
    peer->skill_sigma[i] = sigma;
    if (mu == 0.0 && sigma == 0.0) {
      peer->skill_mu[i] = 3.0;
      peer->skill_sigma[i] = 1.0;
    }
  }
}

// Network::WriteStats (sub_82147C80): user `slot` of `peer`'s outcome to the
// skill view; for this console's user, or in a player match, the race view too.
// XSessionWriteStats (sub_8255C520).
void WriteStats(Guest& g, NetPeer* peer, uint32_t slot) {
  const uint64_t user_id = *Element<u64_be>(AddressOf(peer->user_ids), slot);
  StatsProperty* skill = At<StatsProperty>(kSkillStats);
  StatsView* views = At<StatsView>(kStatsViews);
  skill[0].id = 0x1000800A;
  skill[0].Value32() = *Element<u32_be>(AddressOf(peer->outcomes), slot);
  skill[0].type = 1;
  skill[1].id = 0x1000800B;
  skill[1].type = 1;
  views[0].count = 2;
  views[0].view = kStatsView;
  views[0].properties = kSkillStats;
  skill[1].Value32() = uint32_t(user_id >> 32) ^ uint32_t(user_id);
  uint32_t view_count = 1;
  if (Word(kUnranked) == 0 || peer == &Local()->players) {
    const uint32_t race = *At<uint8_t>(kRaceIndex);
    view_count = 2;
    StatsProperty* stats = At<StatsProperty>(kRaceStats);
    stats[0].id = 0x20000005;
    const uint32_t outcome = Element<u32_be>(kRaceOutcomes, race)[0];
    stats[0].Value64() = 1;
    stats[0].type = 2;
    stats[1].id = 0x20000004;
    stats[1].Value64() = outcome == 1 ? 1 : 0;
    stats[1].type = 2;
    stats[2].id = 0x20000008;
    stats[2].Value64() = uint32_t(Element<u32_be>(kRaceScores, race)[0]);
    stats[2].type = 2;
    stats[3].id = 0x1000000B;
    stats[3].Value32() = *Element<u32_be>(AddressOf(peer->regions), slot);
    stats[3].type = 1;
    views[1].count = 4;
    views[1].view = kRaceStatsView;
    views[1].properties = kRaceStats;
  }
  OverlappedRecord* request = At<OverlappedRecord>(kRequest);
  ClearRequest(request);
  // Xbox Live: XSessionWriteStats
  sbx::online::SessionWriteStats(g, uint32_t(Session()->handle), user_id, view_count, kStatsViews,
                                 AddressOf(request));
  *At<uint8_t>(kRaceIndex) += 1;
}

}  // namespace

// Network::ReadRankings (sub_82147E38): the time-attack rankings from `rank`,
// or around `user_id` (rank 0). XUserCreateStatsEnumeratorByRank
// (sub_82292BE8) or ByXuid (sub_82292C48), then XEnumerate (sub_82293778).
void ReadRankings(Guest& g, uint32_t rank, uint64_t user_id) {
  StackFrame frame(g.ctx, 128);
  if (Word(kStatsResults) != 0) {
    memory::OperatorDeleteArray(g, uint32_t(Word(kStatsResults)));  // operator delete[]
    Word(kStatsResults) = 0;
  }
  StatsSpec* spec = At<StatsSpec>(kStatsSpec);
  spec->view = kRaceStatsView;
  spec->column_count = 3;
  if (Word(kRankingRead) != 0) {
    spec->columns[0] = kSkillMuColumn;
    spec->columns[1] = kSkillSigmaColumn;
    spec->columns[2] = kSkillGamesColumn;
  } else {
    spec->columns[0] = 1;
    spec->columns[1] = 2;
    spec->columns[2] = 3;
  }
  u32_be* size = At<u32_be>(frame.Local(80));
  u32_be* handle = At<u32_be>(frame.Local(84));
  if (rank != 0) {
    sbx::online::UserCreateStatsEnumeratorByRank(g, 0u, rank, 100u, 1u, AddressOf(spec),
                                                 AddressOf(size), AddressOf(handle));
  } else {
    sbx::online::UserCreateStatsEnumeratorByXuid(g, 0u, user_id, 100u, 1u, AddressOf(spec),
                                                 AddressOf(size), AddressOf(handle));
  }
  const uint32_t results = memory::OperatorNewArray(g, uint32_t(*size));  // operator new[]
  Word(kStatsResults) = results;
  OverlappedRecord* request = At<OverlappedRecord>(kRequest);
  ClearRequest(request);
  sbx::online::Enumerate(g, uint32_t(*handle), results, uint32_t(*size), 0u, AddressOf(request));
  Word(kRankingPending) = 1;
}

// Network::WriteAllStats (sub_82148F78): one console's stats a call (this
// one's, the host's, then each linked one's); false once all are written.
bool WriteAllStats(Guest& g) {
  StackFrame frame(g.ctx, 128);  // The original's frame, so callees' records sit where they did.
  if (At<OverlappedRecord>(kRequest)->result == OverlappedRecord::kPending) {
    return true;
  }
  const uint32_t step = Word(kStatsWriteStep);
  if (step == 3) {
    return false;
  }
  PeerList* list = Peers();
  PeerIterator* next = At<PeerIterator>(kStatsWritePeer);
  if (step == 0) {
    WriteStats(g, &Local()->players, uint32_t(game::PlayersSignedInSlot(0)));  // Players::SignedInSlot
    if (!Hosting()) {
      Word(kStatsWriteStep) = 1;
      return true;
    }
  } else if (step == 1) {
    WriteStats(g, DefaultPeer(), 0);
  } else if (step == 2) {
    if (next->peer.address == list->last.address) {
      Word(kStatsWriteStep) = 3;
      return true;
    }
    WriteStats(g, next->peer, 0);
    next->peer = next->peer.get() + 1;
    if (next->peer.address == list->last.address) {
      Word(kStatsWriteStep) = 3;
    }
    return true;
  } else {
    return true;
  }
  Word(kStatsWriteStep) = 2;
  next->list = list;
  next->peer = list->first;
  return true;
}

// --- The linked consoles ---

namespace {

// The arbitration's registrants: a count and 24-byte entries, each a
// console's machine id first.
struct Registrant {
  u64_be machine_id;
  uint8_t unknown_8[16];
};
GUEST_SIZE(Registrant, 24);
struct Registrants {
  u32_be count;
  guest::ptr<Registrant> entries;
};

// Network::DropUnregistered (sub_82148810): each linked console among the
// session's registrants kept, the others dropped.
void DropUnregistered(Guest& g) {
  StackFrame frame(g.ctx, 112);  // The original's frame, so callees' records sit where they did.
  PeerList* list = Peers();
  for (NetPeer* peer = list->first; peer != list->last; peer++) {
    peer->present = 0;
  }
  const Registrants* registrants = At<Registrants>(Session()->registrants);
  for (uint32_t i = 0; i < registrants->count; i++) {
    for (NetPeer* peer = list->first; peer != list->last; peer++) {
      if (LoadU64Bytes(peer->machine_id) == registrants->entries.get()[i].machine_id) {
        peer->present = 1;
      }
    }
  }
  for (NetPeer* peer = list->first; peer != list->last; peer++) {
    if (peer->present == 0) {
      DropPeer(g, peer->address);
    }
  }
}

// Network::CountSlots (sub_821489E8): the session's filled slots, private
// ones up to the private slots.
void CountSlots() {
  NetSession* session = Session();
  uint32_t total = 1;
  uint32_t private_users = 1;
  if (session->hosting == 0) {
    private_users = DefaultPeer()->count;
    total = private_users + 1;
  }
  PeerList* list = Peers();
  for (NetPeer* peer = list->first; peer != list->last; peer++) {
    total += peer->count;
    if (peer->is_private != 0) {
      private_users += peer->count;
    }
  }
  if (private_users > session->private_slots) {
    private_users = session->private_slots;
  }
  session->private_filled = private_users;
  session->public_filled = total - private_users;
}

// Network::Heard (sub_82148AD0): the time a message came from `address`.
void Heard(Guest& g, uint32_t address) {
  if (!Hosting()) {
    if (address == DefaultPeer()->address) {
      DefaultPeer()->last_heard = Ticks(g);
    }
    return;
  }
  PeerList* list = Peers();
  for (NetPeer* peer = list->first; peer != list->last; peer++) {
    if (peer->address == address) {
      peer->last_heard = Ticks(g);
    }
  }
}

// The console a message came from, by its id; null for none.
NetPeer* PeerById(uint64_t id) {
  if (!Hosting() && id == LoadU64Bytes(DefaultPeer()->machine_id)) {
    return DefaultPeer();
  }
  PeerList* list = Peers();
  for (NetPeer* peer = list->first; peer != list->last; peer++) {
    if (LoadU64Bytes(peer->machine_id) == id) {
      return peer;
    }
  }
  return nullptr;
}

void SubmitVoice(Guest& g, VoiceChat* voice, const uint8_t* data, uint32_t length, NetPeer* peer);

// Network::OnVoice (sub_82148C00): a type 10 message's chat data to the
// voice engine.
void OnVoice(Guest& g, const NetMessage* message) {
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(message);
  NetPeer* peer = PeerById(LoadU64Bytes(message->payload));
  if (peer == nullptr) {
    return;
  }
  SubmitVoice(g, Voice(), bytes + NetMessage::kVoiceData,
              LoadU16Bytes(bytes + NetMessage::kVoiceLength), peer);
}

// A race state message's payload, as copied to the frame (72 bytes).
struct RaceStateCopy {
  u64_be id;
  uint8_t unknown_8[8];
  u32_be time;  // Race time in ms.
  uint8_t input[20];
  u32_be item;
  u32_be rotation[4];  // Floats.
  u32_be position[3];
};
GUEST_SIZE(RaceStateCopy, 72);

// Network::OnRaceState (sub_82148CD8): in a race (net state 4103), a linked
// console's race state kept for the race world (its time, input, item,
// rotation, position). A signaling NaN among the floats
// comes out quiet.
void OnRaceState(Guest& g, const NetMessage* message) {
  StackFrame frame(g.ctx, 176);
  if (Word(kNetState) != 4103) {
    return;
  }
  RaceStateCopy* state = At<RaceStateCopy>(frame.Local(96));
  renderer::Memcpy(g, AddressOf(state), AddressOf(message->payload),
                   uint32_t(sizeof(RaceStateCopy)));  // memcpy
  const uint64_t id = state->id;
  if (id != LoadU64Bytes(DefaultPeer()->machine_id) &&
      id != LoadU64Bytes(Local()->players.machine_id)) {
    PeerList* list = Peers();
    NetPeer* found = nullptr;
    for (NetPeer* peer = list->first; peer != list->last; peer++) {
      if (LoadU64Bytes(peer->machine_id) == id) {
        found = peer;
      }
    }
    if (found == nullptr) {
      return;
    }
  }
  guest::f32_be* position = At<guest::f32_be>(kReceivedPosition);
  guest::f32_be* rotation = At<guest::f32_be>(kReceivedRotation);
  for (uint32_t i = 0; i < 3; i++) {
    position[i] = std::bit_cast<float>(base::QuietNaNWord(state->position[i]));
  }
  rotation[0] = std::bit_cast<float>(base::QuietNaNWord(state->rotation[0]));
  Word(kReceivedItem) = state->item;
  for (uint32_t i = 1; i < 4; i++) {
    rotation[i] = std::bit_cast<float>(base::QuietNaNWord(state->rotation[i]));
  }
  Word(kReceivedTime) = state->time;
  renderer::Memcpy(g, kReceivedInput, AddressOf(state->input), 20u);  // memcpy
}

// Network::OnReady (sub_82148E68): `address` answered the ready check; once
// every linked console has, the session registers for arbitration (4100).
void OnReady(Guest& g, uint32_t address) {
  StackFrame frame(g.ctx, 96);  // The original's frame, so callees' records sit where they did.
  bool all = true;
  PeerList* list = Peers();
  for (NetPeer* peer = list->first; peer != list->last; peer++) {
    if (peer->address == address) {
      peer->present = 1;
    }
    if (peer->present == 0) {
      all = false;
    }
  }
  if (all) {
    SetSessionStep(g, Session(), NetSession::kRegister, 0);
    Word(kNetState) = 4100;
  }
}

void JoinLocal(Guest& g, NetSession* session, NetPeer* peer);
void JoinRemote(Guest& g, NetSession* session, NetPeer* peer);

// Network::AddToSession (sub_82149AB0): a console's users joined to the
// session (their skill read first in a ranked match); the mute list sent.
void AddToSession(Guest& g, NetPeer* peer) {
  StackFrame frame(g.ctx, 96);  // The original's frame, so callees' records sit where they did.
  if (Word(kUnranked) == 0) {
    ReadSkill(g, peer);
  }
  if (peer == &Local()->players) {
    JoinLocal(g, Session(), peer);
  } else {
    JoinRemote(g, Session(), peer);
  }
  SendMuteList(g);
}

}  // namespace

// --- The containers (std::vector of peers, std::set of ids) ---

namespace {

// _Tree::_Max/_Min and the iterator steps, as MSVC's std::set.
IdSetNode* Next(IdSetNode* node) {
  if (node->right->is_nil == 0) {
    node = node->right;
    while (node->left->is_nil == 0) {
      node = node->left;
    }
    return node;
  }
  IdSetNode* parent = node->parent;
  while (parent->is_nil == 0 && node == parent->right.get()) {
    node = parent;
    parent = parent->parent;
  }
  return parent;
}

// IdSet::Increment (sub_82147FF8)
void Increment(IdSetIterator* it) {
  if (it->node->is_nil != 0) {
    return;  // The game traps (++end()).
  }
  it->node = Next(it->node);
}

// IdSet::Decrement (sub_82147F48)
void Decrement(IdSetIterator* it) {
  IdSetNode* node = it->node;
  if (node->is_nil != 0) {
    it->node = node->right;  // The last node (the game traps on an empty set).
    return;
  }
  IdSetNode* left = node->left;
  if (left->is_nil == 0) {
    while (left->right->is_nil == 0) {
      left = left->right;
    }
    it->node = left;
    return;
  }
  IdSetNode* parent = node->parent;
  while (parent->is_nil == 0 && it->node.get() == parent->left.get()) {
    it->node = parent;
    parent = parent->parent;
  }
  if (it->node->is_nil == 0) {
    it->node = parent;
  }
}

// IdSet::LowerBound (sub_82148080): the first node not below `key`.
IdSetNode* LowerBound(IdSet* set, uint64_t key) {
  IdSetNode* found = set->head;
  IdSetNode* node = found->parent;
  while (node->is_nil == 0) {
    if (node->key < key) {
      node = node->right;
    } else {
      found = node;
      node = node->left;
    }
  }
  return found;
}

// IdSet::UpperBound (sub_821481B0): the first node above `key`.
IdSetNode* UpperBound(IdSet* set, uint64_t key) {
  IdSetNode* found = set->head;
  IdSetNode* node = found->parent;
  while (node->is_nil == 0) {
    if (key < node->key) {
      found = node;
      node = node->left;
    } else {
      node = node->right;
    }
  }
  return found;
}

// IdSet::RotateLeft (sub_821480D8) and RotateRight (sub_82148140).
void RotateLeft(IdSet* set, IdSetNode* node) {
  IdSetNode* pivot = node->right;
  node->right = pivot->left;
  if (pivot->left->is_nil == 0) {
    pivot->left->parent = node;
  }
  pivot->parent = node->parent;
  IdSetNode* head = set->head;
  if (node == head->parent.get()) {
    head->parent = pivot;
  } else if (node == node->parent->left.get()) {
    node->parent->left = pivot;
  } else {
    node->parent->right = pivot;
  }
  pivot->left = node;
  node->parent = pivot;
}

void RotateRight(IdSet* set, IdSetNode* node) {
  IdSetNode* pivot = node->left;
  node->left = pivot->right;
  if (pivot->right->is_nil == 0) {
    pivot->right->parent = node;
  }
  pivot->parent = node->parent;
  IdSetNode* head = set->head;
  if (node == head->parent.get()) {
    head->parent = pivot;
  } else if (node == node->parent->right.get()) {
    node->parent->right = pivot;
  } else {
    node->parent->left = pivot;
  }
  pivot->right = node;
  node->parent = pivot;
}

// IdSet::AllocateNodes (sub_82148280) and PeerList::Allocate (sub_82148208).
uint32_t AllocateNodes(Guest& g, uint32_t count) {
  return AllocateArray(g, count, sizeof(IdSetNode));
}
uint32_t AllocatePeers(Guest& g, uint32_t count) { return AllocateArray(g, count, sizeof(NetPeer)); }

// IdSet::EraseTree (sub_821482F8): a subtree's nodes freed.
void EraseTree(Guest& g, IdSet* set, IdSetNode* node) {
  while (node->is_nil == 0) {
    EraseTree(g, set, node->right);
    IdSetNode* left = node->left;
    memory::OperatorDelete(g, node);  // operator delete
    node = left;
  }
}

// IdSet::Clear (sub_82148498)
void Clear(Guest& g, IdSet* set) {
  EraseTree(g, set, set->head->parent);
  IdSetNode* head = set->head;
  head->parent = head;
  set->size = 0;
  head->left = head;
  head->right = head;
}

// IdSet::NewHead (sub_82148550): a node, black, links cleared.
IdSetNode* NewHead(Guest& g) {
  IdSetNode* node = At<IdSetNode>(AllocateNodes(g, 1));
  node->left = nullptr;
  node->parent = nullptr;
  node->right = nullptr;
  node->color = 1;
  node->is_nil = 0;
  return node;
}

}  // namespace

// IdSet::IdSet (sub_82149268)
void Construct(Guest& g, IdSet* set) {
  set->head = NewHead(g);
  IdSetNode* head = set->head;
  head->is_nil = 1;
  head->parent = head;
  head->left = head;
  head->right = head;
  set->size = 0;
}

namespace {

// std::distance over a set (sub_821483B8), added to *count.
void Distance(IdSetIterator first, IdSetIterator last, u32_be* count) {
  while (first.node.address != last.node.address) {
    *count += 1;
    Increment(&first);
  }
}

// IdSet::Find (sub_8214E338)
IdSetIterator Find(IdSet* set, uint64_t key) {
  IdSetNode* found = LowerBound(set, key);
  if (found == set->head.get() || key < found->key) {
    return {set, set->head};
  }
  return {set, found};
}

// The peers' copies (memcpy, each 384 bytes): forward (sub_82148358, the end
// copied to returned), backward (sub_821485B0, the first copied to returned),
// and a fill (sub_82149A50).
uint32_t CopyPeers(Guest& g, uint32_t first, uint32_t last, uint32_t to) {
  const uint32_t end = uint32_t(int32_t(last - first) / int32_t(sizeof(NetPeer))) * sizeof(NetPeer) + to;
  for (uint32_t from = first; from != last; from += sizeof(NetPeer)) {
    renderer::Memcpy(g, to + (from - first), from, uint32_t(sizeof(NetPeer)));  // memcpy
  }
  return end;
}
uint32_t CopyPeersBackward(Guest& g, uint32_t first, uint32_t last, uint32_t to_end) {
  const uint32_t begin = to_end - uint32_t(int32_t(last - first) / int32_t(sizeof(NetPeer))) * sizeof(NetPeer);
  for (uint32_t from = last; from != first;) {
    from -= sizeof(NetPeer);
    renderer::Memcpy(g, to_end - (last - from), from, uint32_t(sizeof(NetPeer)));  // memcpy
  }
  return begin;
}
uint32_t FillPeers(Guest& g, uint32_t to, uint32_t count, uint32_t value) {
  uint32_t at = to;
  for (uint32_t i = 0; i < count; i++, at += sizeof(NetPeer)) {
    if (at != 0) {
      renderer::Memcpy(g, at, value, uint32_t(sizeof(NetPeer)));  // memcpy
    }
  }
  return to + count * sizeof(NetPeer);
}

// PeerList::Erase (sub_821499D8): [first, last) removed; returns first.
uint32_t ErasePeers(Guest& g, PeerList* list, uint32_t first, uint32_t last) {
  if (first != last) {
    list->last = At<NetPeer>(CopyPeers(g, last, list->last.address, first));
  }
  return first;
}

}  // namespace

// --- The session ---

namespace {

void CreateSession(Guest& g, NetSession* session, uint32_t ranked);
void Register(Guest& g, NetSession* session);

}  // namespace

// NetSession::NetSession (sub_8214CC78)
void ConstructSession(NetSession* session) {
  session->handle = 0xFFFFFFFF;
  session->status_text = 0;
  session->registrants = 0;
  session->hosting = 0;
  session->user = 0;
  session->flags = 46;
  session->state = NetSession::kIdle;
  session->public_slots = 1;
  session->private_slots = 1;
  std::memset(session->info, 0, 60);
}

// NetSession::Close (sub_8214CCE8): XSessionDelete (sub_8255BEB8), then the
// handle closed (sub_82292860).
void CloseSession(Guest& g, NetSession* session) {
  if (session->handle == 0xFFFFFFFF) {
    return;
  }
  sbx::online::SessionDelete(g, uint32_t(session->handle), 0u);
  game::files::CloseAnyHandle(g, uint32_t(session->handle));
  session->handle = 0xFFFFFFFF;
}

namespace {

// NetSession::Create (sub_8214CD38): XSessionCreate (sub_8255BC88); a
// ranked session's slots are both private.
void CreateSession(Guest& g, NetSession* session, uint32_t ranked) {
  if (ranked == 0) {
    session->public_slots = 1;
    session->private_slots = 1;
  } else {
    session->public_slots = 0;
    session->private_slots = 2;
  }
  session->public_filled = 0;
  session->private_filled = 0;
  if (session->hosting != 0) {
    session->flags |= 1;
  }
  ClearRequest(&session->request);
  sbx::online::SessionCreate(g, uint32_t(session->flags), uint32_t(session->user),
                             uint32_t(session->public_slots), uint32_t(session->private_slots),
                             guest::AddressOf(&session->nonce), guest::AddressOf(session->info),
                             guest::AddressOf(&session->request), guest::AddressOf(session));
}

}  // namespace

// NetSession::Modify (sub_8214CDE8): the flags' join bits (0x10, 0x700) from
// `flags` (XSessionModify, sub_8255BE18).
void ModifySession(Guest& g, NetSession* session, uint32_t flags) {
  const int32_t state = int32_t(uint32_t(session->state));
  if (state <= 1 || state >= 11) {
    return;
  }
  session->flags = (session->flags & ~0x710u) | (flags & 0x710u);
  ClearRequest(&session->request);
  if (sbx::online::SessionModify(g, uint32_t(session->handle), uint32_t(session->flags),
                                 uint32_t(session->public_slots), uint32_t(session->private_slots),
                                 guest::AddressOf(&session->request)) != system_library::kIoPending) {
    NoteFailure(g);
  }
  session->state = NetSession::kModified;
}

namespace {

// NetSession::InfoDiffers (sub_8214CE88): whether the 8 bytes at `id` differ
// from the session's id (its info's first 8 bytes).
bool InfoDiffers(const NetSession* session, const uint8_t* id) {
  return std::memcmp(id, session->info, 8) != 0;
}

// Accounting after a join or leave: private users fill private slots (up to
// their number), the others public ones.
void AddFilled(NetSession* session, const NetPeer* peer) {
  uint32_t public_users = peer->count;
  if (peer->is_private != 0) {
    session->private_filled += peer->count;
    public_users = 0;
    if (session->private_filled > session->private_slots) {
      session->private_filled = uint32_t(session->private_slots);
    }
  }
  session->public_filled += public_users;
}
void RemoveFilled(NetSession* session, const NetPeer* peer) {
  if (peer->is_private != 0) {
    session->private_filled -= peer->count;
  } else {
    session->public_filled -= peer->count;
  }
}

// NetSession::JoinLocal (sub_8214CEC0): player 0's user (XSessionJoinLocal,
// sub_8255BF68).
void JoinLocal(Guest& g, NetSession* session, NetPeer* peer) {
  StackFrame frame(g.ctx, 144);
  u32_be* user = At<u32_be>(frame.Local(80));
  u32_be* is_private = At<u32_be>(frame.Local(96));
  *user = Word(kPlayerUsers);
  *is_private = peer->is_private;
  if (sbx::online::offline::UpdateSession(g, nullptr) != 0) {  // XSessionJoinLocal (the handle, the users and slots not read)
    NoteFailure(g);
    return;
  }
  AddFilled(session, peer);
}

// NetSession::JoinRemote (sub_8214CF78): a linked console's users
// (XSessionJoinRemote, sub_8255C010).
void JoinRemote(Guest& g, NetSession* session, NetPeer* peer) {
  StackFrame frame(g.ctx, 160);
  const uint32_t count = peer->count;
  u32_be* is_private = At<u32_be>(frame.Local(80));
  const uint32_t ids = frame.Local(96);
  if (count != 0) {
    for (uint32_t i = 0; i < count; i++) {
      is_private[i] = peer->is_private;
    }
    game::crt::CopyForward(ids, guest::AddressOf(peer->user_ids), count * 8);  // memcpy
  }
  if (sbx::online::offline::UpdateSession(g, nullptr) != 0) {  // XSessionJoinRemote (the handle, the ids and slots not read)
    NoteFailure(g);
    return;
  }
  AddFilled(session, peer);
}

// A user's skill outcome written while the session is started (flag 0x10,
// states 6 and 7), before it leaves: the skill view's two properties built on
// the frame at `properties`, the view at +80.
void WriteLeaveStats(Guest& g, StackFrame& frame, NetSession* session, uint32_t properties,
                     uint64_t user, uint64_t user_id) {
  if ((session->flags & 0x10) == 0 ||
      (session->state != NetSession::kStart && session->state != NetSession::kStarted)) {
    return;
  }
  StatsProperty* stats = At<StatsProperty>(properties);
  stats[0].type = 1;
  stats[1].type = 1;
  stats[0].id = 0x1000800A;
  stats[0].Value32() = 0;
  stats[1].id = 0x1000800B;
  StatsView* view = At<StatsView>(frame.Local(80));
  view->count = 2;
  view->view = kStatsView;
  view->properties = properties;
  stats[1].Value32() = uint32_t(user_id >> 32) ^ uint32_t(user_id);
  // Xbox Live: XSessionWriteStats
  if (sbx::online::SessionWriteStats(g, uint32_t(session->handle), user, 1u, AddressOf(view), 0u) != 0) {
    NoteFailure(g);
  }
}

// NetSession::LeaveLocal (sub_8214D038): this console's users, by index
// (XSessionLeaveLocal, sub_8255C0B8).
void LeaveLocal(Guest& g, NetSession* session, NetPeer* peer) {
  StackFrame frame(g.ctx, 224);
  u32_be* users = At<u32_be>(frame.Local(96));
  for (uint32_t i = 0; i < peer->count; i++) {
    users[i] = peer->user_indexes[i];
    WriteLeaveStats(g, frame, session, frame.Local(112), uint32_t(peer->user_indexes[i]),
                    peer->user_ids[i]);
  }
  if (sbx::online::offline::LeaveSession(g, nullptr) != 0) {  // XSessionLeaveLocal (the handle and users not read)
    NoteFailure(g);
    return;
  }
  RemoveFilled(session, peer);
}

// NetSession::LeaveRemote (sub_8214D198): a linked console's users, by id
// (XSessionLeaveRemote, sub_8255C160).
void LeaveRemote(Guest& g, NetSession* session, NetPeer* peer) {
  StackFrame frame(g.ctx, 240);
  u64_be* ids = At<u64_be>(frame.Local(96));
  for (uint32_t i = 0; i < peer->count; i++) {
    ids[i] = peer->user_ids[i];
    WriteLeaveStats(g, frame, session, frame.Local(128), peer->user_ids[i], peer->user_ids[i]);
  }
  if (sbx::online::offline::LeaveSession(g, nullptr) != 0) {  // XSessionLeaveRemote (the handle and ids not read)
    NoteFailure(g);
    return;
  }
  RemoveFilled(session, peer);
}

// NetSession::Register (sub_8214D2F0): arbitration registration
// (XSessionArbitrationRegister, sub_8255C208), first for the results' size.
void Register(Guest& g, NetSession* session) {
  StackFrame frame(g.ctx, 112);
  u32_be* size = At<u32_be>(frame.Local(80));
  *size = 0;
  session->registrants = 0;
  ClearRequest(&session->request);
  sbx::online::SessionArbitrationRegister(g, uint32_t(session->handle), 0u,
                                          uint64_t(session->nonce), AddressOf(size), 0u, 0u);
  const uint32_t results = memory::OperatorNewArray(g, uint32_t(*size));  // operator new[]
  session->registrants = results;
  if (sbx::online::SessionArbitrationRegister(g, uint32_t(session->handle), 0u,
                                              uint64_t(session->nonce), AddressOf(size), results,
                                              AddressOf(&session->request)) !=
      system_library::kIoPending) {
    NoteFailure(g);
  }
  session->state = NetSession::kRegister;
}

}  // namespace

void SetSessionStep(Guest& g, NetSession* session, uint32_t step, uint32_t ranked) {
  StackFrame frame(g.ctx, 112);  // Register's frame sits below it, as in the game.
  switch (uint32_t(session->state)) {
    case NetSession::kRegistered:
      if (session->registrants != 0) {
        memory::OperatorDeleteArray(g, uint32_t(session->registrants));  // operator delete[]
        session->registrants = 0;
      }
      break;
    case NetSession::kStarted:
    case NetSession::kEnded:
      session->public_filled = 0;
      session->private_filled = 0;
      session->status_text = 0;
      break;
    default:
      break;
  }
  switch (step) {
    case NetSession::kCreate:
    case NetSession::kCreateRanked:
      CreateSession(g, session, ranked);
      break;
    case NetSession::kRegister:
      Register(g, session);
      break;
    case NetSession::kStart:
      ClearRequest(&session->request);
      sbx::online::SessionStart(g, uint32_t(session->handle), 0u,
                                guest::AddressOf(&session->request));  // XSessionStart
      break;
    case NetSession::kEnd:
      ClearRequest(&session->request);
      sbx::online::offline::UpdateSession(g, &session->request);  // XSessionEnd
      break;
    case NetSession::kDelete:
      ClearRequest(&session->request);
      if (session->handle != 0xFFFFFFFF) {
        sbx::online::SessionDelete(g, uint32_t(session->handle),
                                   guest::AddressOf(&session->request));  // XSessionDelete
      }
      break;
    default:
      break;
  }
  session->state = step;
}

namespace {

// A step's request done: on success the next step and its event; on failure
// the fallback step, its event and a debug text (where the game has one).
// Event numbers are Network::OnSessionEvent's.
struct StepResult {
  uint32_t step;
  uint32_t event;
};
struct StepOutcome {
  StepResult ok;
  bool fails;  // Failure handled (else nothing happens on failure).
  StepResult failed;
  uint32_t text;
};

void FinishStep(Guest& g, NetSession* session, const StepOutcome& outcome) {
  StackFrame frame(g.ctx, 96);  // The original's frame, so callees' records sit where they did.
  if (session->request.result == OverlappedRecord::kPending) {
    return;
  }
  if (RequestError(g, &session->request) >= 0) {
    SetSessionStep(g, session, outcome.ok.step, 0);
    OnSessionEvent(g, outcome.ok.event);
  } else if (outcome.fails) {
    SetSessionStep(g, session, outcome.failed.step, 0);
    OnSessionEvent(g, outcome.failed.event);
    session->status_text = outcome.text;
  }
}

}  // namespace

namespace {

// The steps' completions (Network::OnSessionEvent's events in the results).
void FinishCreate(Guest& g, NetSession* session) {  // sub_8214D530
  FinishStep(g, session, {{NetSession::kCreated, 0}, false, {}, 0});
}
void FinishRegister(Guest& g, NetSession* session) {  // sub_8214D590
  FinishStep(g, session,
             {{NetSession::kRegistered, 1}, true, {NetSession::kCreated, 2}, kRegisterFailedText});
}
void FinishStart(Guest& g, NetSession* session) {  // sub_8214D610
  FinishStep(g, session,
             {{NetSession::kStarted, 3}, true, {NetSession::kCreated, 4}, kStartFailedText});
}
void FinishEnd(Guest& g, NetSession* session) {  // sub_8214D690
  FinishStep(g, session, {{NetSession::kEnded, 5}, true, {NetSession::kStarted, 6}, kEndFailedText});
}
void FinishModify(Guest& g, NetSession* session) {  // sub_8214D4D0
  FinishStep(g, session, {{NetSession::kCreated, 8}, false, {}, 0});
}
void FinishCreateRanked(Guest& g, NetSession* session) {  // sub_8214D770
  FinishStep(g, session, {{NetSession::kCreated, 9}, false, {}, 0});
}
// sub_8214D710: the handle closed once the delete is done (whatever its result).
void FinishDelete(Guest& g, NetSession* session) {
  StackFrame frame(g.ctx, 96);  // The original's frame, so callees' records sit where they did.
  if (session->request.result == OverlappedRecord::kPending) {
    return;
  }
  game::files::CloseAnyHandle(g, uint32_t(session->handle));  // CloseHandle
  session->handle = 0xFFFFFFFF;
  SetSessionStep(g, session, NetSession::kIdle, 0);
  OnSessionEvent(g, 7);
}

}  // namespace

void PollSession(Guest& g, NetSession* session) {
  switch (uint32_t(session->state)) {
    case NetSession::kCreate:
      FinishCreate(g, session);
      break;
    case NetSession::kRegister:
      FinishRegister(g, session);
      break;
    case NetSession::kStart:
      FinishStart(g, session);
      break;
    case NetSession::kEnd:
      FinishEnd(g, session);
      break;
    case NetSession::kModified:
      FinishModify(g, session);
      break;
    case NetSession::kDelete:
      FinishDelete(g, session);
      break;
    case NetSession::kCreateRanked:
      FinishCreateRanked(g, session);
      break;
    default:
      break;
  }
}

namespace {

// SignIn::SetUp (sub_8214D830): the sign-in watch's limits; its listener made
// once.
void SetUpSignIn(uint32_t fewest, uint32_t most, uint32_t online_only, uint32_t panes,
                 uint32_t app_source) {
  SignInState* state = At<SignInState>(SignInState::kAddress);
  SignInLimits* limits = At<SignInLimits>(SignInLimits::kAddress);
  state->fewest_users = fewest;
  limits->most_users = most;
  state->online_only = online_only;
  limits->sign_in_panes = panes;
  if (app_source != 0) {
    state->app_source = app_source;
  }
  if (state->listener == 0) {
    state->events = 0;
    state->prompt_sign_in = 0;
    state->listener = system_library::CreateListener(3);
  }
}

}  // namespace

// Network::CheckPrivilege (sub_8214DC90): whether `user` has `privilege`
// (XUserCheckPrivilege, sub_82292A70).
bool CheckPrivilege(Guest& g, uint32_t user, uint32_t privilege) {
  StackFrame frame(g.ctx, 96);
  u32_be* result = At<u32_be>(frame.Local(80));
  return sbx::online::UserCheckPrivilege(g, user, privilege,
                                         guest::AddressOf(result)) == 0 && *result != 0;
}

// --- The voice chat ---

// VoiceChat::Shutdown (sub_8214DD00): the engine released, the handle closed.
void ShutDownVoice(Guest& g, VoiceChat* voice) {
  if (voice->engine != 0) {
    g.CallVirtual(Engine(voice), VoiceEngineSlots::kRelease);
    voice->engine = 0;
  }
  game::files::CloseAnyHandle(g, uint32_t(voice->handle));  // CloseHandle
}

namespace {

// Network::SetUpVoice (sub_8214DD58): the voice engine made (Voice::Init,
// sub_8255EA98): 8 remote and 4 local talkers, the chat and loopback modes locally, chat
// remotely. The set-up record on the frame at +96, the modes at +80 and +88.
void SetUpVoice(Guest& g, VoiceChat* voice, LocalPlayers* players) {
  StackFrame frame(g.ctx, 160);
  voice->players = players;
  std::memset(At<uint8_t>(frame.Local(100)), 0, 44);
  u32_be* params = At<u32_be>(frame.Local(96));
  params[1] = 4;   // The most local talkers.
  params[0] = 8;   // The most remote ones.
  u32_be* local_modes = At<u32_be>(frame.Local(88));
  u32_be* remote_modes = At<u32_be>(frame.Local(80));
  local_modes[0] = Word(kLoopbackMode);
  local_modes[1] = Word(kChatMode);
  remote_modes[0] = Word(kChatMode);
  params[2] = AddressOf(local_modes);
  params[4] = AddressOf(remote_modes);
  params[3] = 2;
  params[5] = 1;
  voice::CreateEngine(g, reinterpret_cast<const VoiceEngineParams*>(params), 0u, &voice->engine);
  voice->last_sent = Ticks(g);
}

}  // namespace

void UpdateVoiceUsers(Guest& g, VoiceChat* voice) {
  const uint32_t online = At<SignInState>(SignInState::kAddress)->online;
  for (uint32_t user = 0; user < 4; user++) {
    const bool registered = voice->registered[user] != 0;
    if ((online & (1u << user)) != 0) {
      if (!registered) {
        g.CallVirtual(Engine(voice), VoiceEngineSlots::kRegisterLocalTalker, user);
      }
      if (int32_t(g.CallVirtual(Engine(voice), VoiceEngineSlots::kStartLocalModes, user, kChatMode,
                                1u)) >= 0) {
        g.CallVirtual(Engine(voice), VoiceEngineSlots::kStopLocalModes, user, kLoopbackMode, 1u);
      }
      voice->unknown_20[user] = 0;
      voice->registered[user] = 1;
      voice->chat_length[user] = 0;
    } else if (registered) {
      g.CallVirtual(Engine(voice), VoiceEngineSlots::kUnregisterLocalTalker, user);
      voice->registered[user] = 0;
    }
  }
}

namespace {

// XUserMuteListQuery (sub_8255CD20): whether `user` muted `id`, into *muted.
void QueryMuted(Guest& g, uint32_t user, uint64_t id, u32_be* muted) {
  sbx::online::offline::QueryMuteList();  // XUserMuteListQuery (nothing written to `muted`)
}

// VoiceChat::CopyRegistered (sub_8214DF80): the four registered words, for
// the join messages.
void CopyRegistered(const VoiceChat* voice, uint8_t* to) { std::memcpy(to, voice->registered, sizeof(voice->registered)); }

// VoiceChat::AddTalkers (sub_8214DFA8): a console's users with voice, each
// played to the local users who haven't muted them.
void AddTalkers(Guest& g, VoiceChat* voice, NetPeer* peer) {
  StackFrame frame(g.ctx, 160);
  u32_be* muted = At<u32_be>(frame.Local(80));
  for (uint32_t i = 0; i < 4; i++) {
    if (peer->talk_privileges[i] == 0) {
      continue;
    }
    g.CallVirtual(Engine(voice), VoiceEngineSlots::kRegisterRemoteTalker, uint64_t(peer->user_ids[i]),
                  0u, 0u, 0u);
    g.CallVirtual(Engine(voice), VoiceEngineSlots::kStartRemoteModes, uint64_t(peer->user_ids[i]),
                  kChatMode, 1u);
    for (uint32_t user = 0; user < 4; user++) {
      if (voice->registered[user] == 0) {
        continue;
      }
      QueryMuted(g, user, peer->user_ids[i], muted);
      g.CallVirtual(Engine(voice), VoiceEngineSlots::kSetPlaybackPriority,
                    uint64_t(peer->user_ids[i]), user, *muted != 0 ? kNeverPlay : 0u);
    }
  }
}

// VoiceChat::RemoveTalkers (sub_8214E090)
void RemoveTalkers(Guest& g, VoiceChat* voice, NetPeer* peer) {
  for (uint32_t i = 0; i < 4; i++) {
    if (peer->talk_privileges[i] != 0) {
      g.CallVirtual(Engine(voice), VoiceEngineSlots::kUnregisterRemoteTalker,
                    uint64_t(peer->user_ids[i]));
    }
  }
}

}  // namespace

bool VoiceHasData(Guest& g, VoiceChat* voice) {
  StackFrame frame(g.ctx, 128);
  const uint32_t ready_users = g.CallVirtual(Engine(voice), VoiceEngineSlots::kDataReady);
  const uint32_t user = Word(kPlayerUsers);
  uint32_t length = 0;
  if (*Element<u32_be>(AddressOf(voice->registered), user) != 0) {
    bool full = false;
    if ((ready_users & base::Bit(user)) != 0) {
      // The game fills user 0's buffer, whichever user it reads.
      u32_be* size = At<u32_be>(frame.Local(80));
      *size = VoiceChat::kBufferSize - voice->chat_length[0];
      if (*size < 10) {
        full = true;
      } else {
        g.CallVirtual(Engine(voice), VoiceEngineSlots::kLocalChatData, user,
                      &voice->chat_data[0][0] + voice->chat_length[0], size, frame.Local(84));
        voice->chat_length[0] = uint16_t(voice->chat_length[0] + *size);
        full = voice->chat_length[0] > 70;
      }
    }
    length = voice->chat_length[0];
    if (full) {
      return true;
    }
  }
  return length != 0 && Ticks(g) - voice->last_sent > 200;
}

namespace {

// VoiceChat::TakeData (sub_8214E1D8): each user's chat data that fits, as
// (user, u16 length, data); the bytes written. The game copies every user's
// data to the same place after the first header (later ones overwrite it).
uint32_t TakeVoiceData(Guest& g, VoiceChat* voice, uint8_t* out, uint32_t space) {
  bool all = true;
  uint32_t total = 0;
  for (uint32_t user = 0; user < 4 && uint16_t(space) != 0; user++) {
    const uint32_t length = voice->chat_length[user];
    if (length == 0) {
      continue;
    }
    if (uint16_t(space) < length + 3) {
      all = false;
      continue;
    }
    out[0] = uint8_t(user);
    StoreU16Bytes(out + 1, uint16_t(length));
    out += 3;
    const uint32_t left = uint16_t(space - 3);
    game::crt::CopyMemoryChecked(g, guest::AddressOf(out), left, guest::AddressOf(voice->chat_data[user]), uint32_t(voice->chat_length[user]));  // memcpy_s
    const uint32_t copied = voice->chat_length[user];
    voice->chat_length[user] = 0;
    total = uint16_t(copied + uint16_t(total) + 3);
    space = uint16_t(left - copied);
  }
  if (all) {
    voice->last_sent = Ticks(g);
  }
  return total;
}

// VoiceChat::SubmitData (sub_8214E2B0): received chat data to the engine,
// each (user, u16 length, data) as from that console user.
void SubmitVoice(Guest& g, VoiceChat* voice, const uint8_t* data, uint32_t length, NetPeer* peer) {
  StackFrame frame(g.ctx, 128);
  u32_be* size = At<u32_be>(frame.Local(80));
  while (uint16_t(length) != 0) {
    *size = LoadU16Bytes(data + 1);
    g.CallVirtual(Engine(voice), VoiceEngineSlots::kSubmitChatData,
                  uint64_t(Element<u64_be>(AddressOf(peer->user_ids), data[0])[0]), data + 3, size);
    const uint32_t used = LoadU16Bytes(data + 1);
    length = uint16_t(length - used - 3);
    data += used + 3;
  }
}

// VoiceChat::IsMuted (sub_8214E3D8): `id` in user `user`'s muted set.
bool IsMuted(LocalPlayers* players, uint32_t user, uint64_t id) {
  IdSet* set = Element<IdSet>(AddressOf(players->muted), user);
  return Find(set, id).node.address != set->head.address;
}

// VoiceChat::BuildMuteList (sub_8214E468): each registered user's id and the
// remote talkers they muted; the playback priorities set as it goes.
void BuildMuteList(Guest& g, VoiceChat* voice, MuteListPayload* list) {
  StackFrame frame(g.ctx, 240);
  u32_be* talker_count = At<u32_be>(frame.Local(84));
  u64_be* talkers = At<u64_be>(frame.Local(96));
  u32_be* muted = At<u32_be>(frame.Local(80));
  *talker_count = 8;
  g.CallVirtual(Engine(voice), VoiceEngineSlots::kRemoteTalkers, talker_count, talkers);
  list->count = 0;
  for (uint32_t user = 0; user < voice->players->players.count; user++) {
    list->muted_counts[user] = 0;
    if (voice->registered[user] == 0) {
      continue;
    }
    StoreU64Bytes(list->user_ids[list->count], voice->players->players.user_ids[user]);
    for (uint32_t k = 0; k < *talker_count; k++) {
      QueryMuted(g, user, talkers[k], muted);
      if (*muted != 0) {
        // Kept under the entry's count (the game indexes by the entry,
        // where it cleared the count by user).
        const uint32_t entry = list->count;
        StoreU64Bytes(list->muted_ids[entry][list->muted_counts[entry]], talkers[k]);
        list->muted_counts[entry] = uint8_t(list->muted_counts[entry] + 1);
      } else {
        *muted = IsMuted(voice->players, user, talkers[k]) ? 1 : 0;
      }
      g.CallVirtual(Engine(voice), VoiceEngineSlots::kSetPlaybackPriority, uint64_t(talkers[k]),
                    user, *muted != 0 ? kNeverPlay : 0u);
    }
    list->count = uint8_t(list->count + 1);
  }
}

// VoiceChat::UpdatePriority (sub_8214E5E8): a remote talker played to `user`
// unless muted (by the game's list or the system's).
void UpdatePriority(Guest& g, VoiceChat* voice, uint32_t user, uint64_t id) {
  StackFrame frame(g.ctx, 128);
  u32_be* muted = At<u32_be>(frame.Local(80));
  *muted = IsMuted(voice->players, user, id) ? 1 : 0;
  uint32_t priority = kNeverPlay;
  if (*muted == 0) {
    QueryMuted(g, user, id, muted);
    priority = *muted != 0 ? kNeverPlay : 0u;
  }
  g.CallVirtual(Engine(voice), VoiceEngineSlots::kSetPlaybackPriority, id, user, priority);
}

}  // namespace

// --- The sets' and the peer list's inserts and erases ---

namespace {

constexpr uint32_t kSetTooLong = 0x82000D28;       // "map/set<T> too long"
constexpr uint32_t kInvalidIterator = 0x82000D0C;  // "invalid map/set<T> iterator"
constexpr uint32_t kLogicErrorVtable = 0x82000CF4;
constexpr uint32_t kMostPeers = 0xAAAAAA;          // The peer vector's max_size.

// The std::_Throw of a logic error with `text` (on the caller's 224-byte
// frame: the message string at +80, the error at +112).
void ThrowLogicError(Guest& g, StackFrame& frame, uint32_t text) {
  const uint32_t message = frame.Local(80);
  const uint32_t error = frame.Local(112);
  game::ConstructString(g, At<game::String>(message), At<char>(text));  // std::string::string
  game::LogicError* made = game::ConstructRangeError(g, At<game::LogicError>(error),
                                                     At<game::String>(message));  // std::logic_error::logic_error
  game::RaiseException(g, &made->base);  // exception::_Raise, of the error the constructor returned
  *At<u32_be>(error) = kLogicErrorVtable;
  game::DestroyLogicError(g, At<game::LogicError>(error));  // throw
  StringTidy(g, At<String>(message), true, 0);
}

// IdSet::Insert (sub_8214A510): a new red node for `key` under `parent`
// (on the left when `left`), then the tree rebalanced. Returns its iterator.
IdSetIterator InsertNode(Guest& g, IdSet* set, bool left, IdSetNode* parent, uint64_t key) {
  StackFrame frame(g.ctx, 224);
  if (set->size >= 0x1FFFFFFEu) {
    ThrowLogicError(g, frame, kSetTooLong);
  }
  IdSetNode* head = set->head;
  IdSetNode* node = At<IdSetNode>(AllocateNodes(g, 1));
  if (node != nullptr) {
    node->left = head;
    node->parent = parent;
    node->right = head;
    node->color = 0;
    node->is_nil = 0;
    node->key = key;
  }
  set->size += 1;
  if (parent == set->head.get()) {
    set->head->parent = node;
    set->head->left = node;
    set->head->right = node;
  } else if (left) {
    parent->left = node;
    if (parent == set->head->left.get()) {
      set->head->left = node;
    }
  } else {
    parent->right = node;
    if (parent == set->head->right.get()) {
      set->head->right = node;
    }
  }
  IdSetNode* at = node;
  while (at->parent->color == 0) {
    IdSetNode* up = at->parent;
    IdSetNode* grand = up->parent;
    if (up == grand->left.get()) {
      IdSetNode* uncle = grand->right;
      if (uncle->color == 0) {
        up->color = 1;
        uncle->color = 1;
        up->parent->color = 0;
        at = at->parent->parent;
        continue;
      }
      if (at == up->right.get()) {
        at = up;
        RotateLeft(set, at);
      }
      at->parent->color = 1;
      at->parent->parent->color = 0;
      RotateRight(set, at->parent->parent);
    } else {
      IdSetNode* uncle = grand->left;
      if (uncle->color == 0) {
        up->color = 1;
        uncle->color = 1;
        up->parent->color = 0;
        at = at->parent->parent;
        continue;
      }
      if (at == up->left.get()) {
        at = up;
        RotateRight(set, at);
      }
      at->parent->color = 1;
      at->parent->parent->color = 0;
      RotateLeft(set, at->parent->parent);
    }
  }
  set->head->parent->color = 1;
  return {set, node};
}

IdSetNode* Leftmost(IdSetNode* node) {
  while (node->left->is_nil == 0) {
    node = node->left;
  }
  return node;
}
IdSetNode* Rightmost(IdSetNode* node) {
  while (node->right->is_nil == 0) {
    node = node->right;
  }
  return node;
}

// IdSet::Erase (sub_8214A750): the node at `where` unlinked, the tree
// rebalanced, the node freed. Returns the iterator after it.
IdSetIterator EraseNode(Guest& g, IdSet* set, IdSetIterator where) {
  StackFrame frame(g.ctx, 224);
  IdSetNode* erased = where.node;
  if (erased->is_nil != 0) {
    ThrowLogicError(g, frame, kInvalidIterator);
  }
  Increment(&where);
  IdSetNode* fix;
  IdSetNode* fix_parent;
  if (erased->left->is_nil != 0 || erased->right->is_nil != 0 || where.node.get() == erased) {
    fix = erased->left->is_nil != 0 ? erased->right.get() : erased->left.get();
    if (erased->left->is_nil == 0 && erased->right->is_nil == 0) {
      fix = where.node->right;
    }
    fix_parent = erased->parent;
    if (fix->is_nil == 0) {
      fix->parent = fix_parent;
    }
    IdSetNode* head = set->head;
    if (head->parent.get() == erased) {
      head->parent = fix;
    } else if (fix_parent->left.get() == erased) {
      fix_parent->left = fix;
    } else {
      fix_parent->right = fix;
    }
    head = set->head;
    if (head->left.get() == erased) {
      head->left = fix->is_nil != 0 ? fix_parent : Leftmost(fix);
    }
    head = set->head;
    if (head->right.get() == erased) {
      head->right = fix->is_nil != 0 ? fix_parent : Rightmost(fix);
    }
  } else {
    // Two children: the successor takes the erased node's place.
    IdSetNode* next = where.node;
    fix = next->right;
    erased->left->parent = next;
    next->left = erased->left;
    if (next == erased->right.get()) {
      fix_parent = next;
    } else {
      fix_parent = next->parent;
      if (fix->is_nil == 0) {
        fix->parent = fix_parent;
      }
      fix_parent->left = fix;
      next->right = erased->right;
      erased->right->parent = next;
    }
    IdSetNode* head = set->head;
    if (head->parent.get() == erased) {
      head->parent = next;
    } else if (erased->parent->left.get() == erased) {
      erased->parent->left = next;
    } else {
      erased->parent->right = next;
    }
    next->parent = erased->parent;
    const uint8_t color = next->color;
    next->color = erased->color;
    erased->color = color;
  }
  if (erased->color == 1) {
    while (fix != set->head->parent.get() && fix->color == 1) {
      if (fix == fix_parent->left.get()) {
        IdSetNode* sibling = fix_parent->right;
        if (sibling->color == 0) {
          sibling->color = 1;
          fix_parent->color = 0;
          RotateLeft(set, fix_parent);
          sibling = fix_parent->right;
        }
        if (sibling->is_nil == 0) {
          if (sibling->left->color == 1 && sibling->right->color == 1) {
            sibling->color = 0;
          } else {
            if (sibling->right->color == 1) {
              sibling->left->color = 1;
              sibling->color = 0;
              RotateRight(set, sibling);
              sibling = fix_parent->right;
            }
            sibling->color = fix_parent->color;
            fix_parent->color = 1;
            sibling->right->color = 1;
            RotateLeft(set, fix_parent);
            break;
          }
        }
      } else {
        IdSetNode* sibling = fix_parent->left;
        if (sibling->color == 0) {
          sibling->color = 1;
          fix_parent->color = 0;
          RotateRight(set, fix_parent);
          sibling = fix_parent->left;
        }
        if (sibling->is_nil == 0) {
          if (sibling->right->color == 1 && sibling->left->color == 1) {
            sibling->color = 0;
          } else {
            if (sibling->left->color == 1) {
              sibling->right->color = 1;
              sibling->color = 0;
              RotateLeft(set, sibling);
              sibling = fix_parent->left;
            }
            sibling->color = fix_parent->color;
            fix_parent->color = 1;
            sibling->left->color = 1;
            RotateRight(set, fix_parent);
            break;
          }
        }
      }
      fix = fix_parent;
      fix_parent = fix->parent;
    }
    fix->color = 1;
  }
  memory::OperatorDelete(g, erased);  // operator delete
  if (set->size != 0) {
    set->size -= 1;
  }
  return where;
}

// IdSet::InsertUnique (sub_8214AF28): `key` added unless there; the
// iterator to it and whether it was added.
struct InsertResult {
  IdSetIterator at;
  bool added;
};
InsertResult InsertUnique(Guest& g, IdSet* set, uint64_t key) {
  StackFrame frame(g.ctx, 144);  // The original's frame, so callees' records sit where they did.
  IdSetNode* parent = set->head;
  bool left = true;
  for (IdSetNode* node = parent->parent; node->is_nil == 0;) {
    parent = node;
    left = key < node->key;
    node = left ? node->left.get() : node->right.get();
  }
  IdSetIterator where = {set, parent};
  if (left) {
    if (where.node.get() == set->head->left.get()) {
      return {InsertNode(g, set, true, parent, key), true};
    }
    Decrement(&where);
  }
  if (where.node->key < key) {
    return {InsertNode(g, set, left, parent, key), true};
  }
  return {where, false};
}

// IdSet::EraseRange (sub_8214B048): [first, last); the whole set cleared at once.
IdSetIterator EraseRange(Guest& g, IdSet* set, IdSetIterator first, IdSetIterator last) {
  StackFrame frame(g.ctx, 144);  // The original's frame, so callees' records sit where they did.
  IdSetNode* head = set->head;
  if (first.node.get() == head->left.get() && last.node.get() == head) {
    Clear(g, set);
    return {set, set->head->left};
  }
  while (first.node.address != last.node.address) {
    const IdSetIterator erase = first;
    Increment(&first);
    EraseNode(g, set, erase);
  }
  return first;
}

}  // namespace

// IdSet::~IdSet (sub_8214B150)
void DestroySet(Guest& g, IdSet* set) {
  StackFrame frame(g.ctx, 112);  // The original's frame, so callees' records sit where they did.
  EraseRange(g, set, {set, set->head->left}, {set, set->head});
  memory::OperatorDelete(g, set->head.address);  // operator delete
  set->head = nullptr;
  set->size = 0;
}

namespace {

// IdSet::EraseKey (sub_8214B4D8): the count erased.
uint32_t EraseKey(Guest& g, IdSet* set, uint64_t key) {
  StackFrame frame(g.ctx, 144);  // The original's frame, so callees' records sit where they did.
  const IdSetIterator lower = {set, LowerBound(set, key)};
  const IdSetIterator upper = {set, UpperBound(set, key)};
  u32_be count = 0;
  Distance(lower, upper, &count);
  EraseRange(g, set, lower, upper);
  return count;
}

// PeerList::InsertCopies (sub_8214B1C0): `count` copies of *value at `where`
// (the value copied to the frame first; std::vector::_Insert_n).
void InsertPeers(Guest& g, PeerList* list, uint32_t where, uint32_t count, uint32_t value) {
  constexpr uint32_t kSize = sizeof(NetPeer);
  StackFrame frame(g.ctx, 544);
  const uint32_t copy = frame.Local(80);
  renderer::Memcpy(g, copy, value, kSize);  // memcpy
  auto elements = [&](uint32_t from, uint32_t to) { return uint32_t(int32_t(to - from) / int32_t(kSize)); };
  const uint32_t first = list->first.address;
  const uint32_t capacity = first == 0 ? 0 : elements(first, list->end.address);
  if (count == 0) {
    return;
  }
  const uint32_t size = first == 0 ? 0 : elements(first, list->last.address);
  if (kMostPeers - size < count) {
    ThrowLengthError(g);  // std::vector::_Xlen (throws)
    return;
  }
  if (capacity < size + count) {
    uint32_t new_capacity = 0;
    if (kMostPeers - capacity / 2 >= capacity) {
      new_capacity = capacity / 2 + capacity;
    }
    if (new_capacity < size + count) {
      new_capacity = size + count;
    }
    const uint32_t block = AllocatePeers(g, new_capacity);
    uint32_t to = block;
    for (uint32_t from = list->first.address; from != where; from += kSize, to += kSize) {
      if (to != 0) {
        renderer::Memcpy(g, to, from, kSize);  // memcpy
      }
    }
    uint32_t after = FillPeers(g, to, count, copy);
    const uint32_t last = list->last.address;
    if (where != last) {
      const uint32_t shift = where - after;
      do {
        if (after != 0) {
          renderer::Memcpy(g, after, shift + after, kSize);  // memcpy
        }
        after += kSize;
      } while (shift + after != last);
    }
    const uint32_t old = list->first.address;
    const uint32_t new_size = (old == 0 ? 0 : elements(old, list->last.address)) + count;
    if (old != 0) {
      memory::OperatorDelete(g, old);  // operator delete
    }
    list->first = At<NetPeer>(block);
    list->end = At<NetPeer>(new_capacity * kSize + block);
    list->last = At<NetPeer>(new_size * kSize + block);
    return;
  }
  const uint32_t last = list->last.address;
  if (elements(where, last) < count) {
    // Past the end: the tail moved up, then the gap filled.
    const uint32_t bytes = count * kSize;
    for (uint32_t from = where, to = where + bytes; from != last; from += kSize, to += kSize) {
      if (to != 0) {
        renderer::Memcpy(g, to, from, kSize);  // memcpy
      }
    }
    FillPeers(g, list->last.address, count - elements(where, list->last.address), copy);
    const uint32_t new_last = bytes + list->last.address;
    list->last = At<NetPeer>(new_last);
    for (uint32_t at = where; at != new_last - bytes; at += kSize) {
      renderer::Memcpy(g, at, copy, kSize);  // memcpy
    }
    return;
  }
  const uint32_t bytes = count * kSize;
  const uint32_t moved = last - bytes;
  uint32_t to = list->last.address;
  for (uint32_t from = moved; from != last; from += kSize, to += kSize) {
    if (to != 0) {
      renderer::Memcpy(g, to, from, kSize);  // memcpy
    }
  }
  list->last = At<NetPeer>(to);
  CopyPeersBackward(g, where, moved, last);
  for (uint32_t at = where; at != bytes + where; at += kSize) {
    renderer::Memcpy(g, at, copy, kSize);  // memcpy
  }
}

// PeerList::Insert (sub_8214B540): *value at `where`; its iterator.
PeerIterator InsertPeer(Guest& g, PeerList* list, uint32_t where, uint32_t value) {
  StackFrame frame(g.ctx, 128);  // The original's frame, so callees' records sit where they did.
  uint32_t index = 0;
  const uint32_t first = list->first.address;
  if (first != 0 && PeerCount(list) != 0) {
    index = uint32_t(int32_t(where - first) / int32_t(sizeof(NetPeer)));
  }
  InsertPeers(g, list, where, 1, value);
  return {list, At<NetPeer>(index * sizeof(NetPeer) + list->first.address)};
}

// PeerList::PushBack (sub_8214B710)
void PushBack(Guest& g, PeerList* list, uint32_t value) {
  StackFrame frame(g.ctx, 112);  // The original's frame, so callees' records sit where they did.
  const uint32_t first = list->first.address;
  if (first != 0 && PeerCount(list) < uint32_t(int32_t(list->end.address - first) / int32_t(sizeof(NetPeer)))) {
    const uint32_t at = list->last.address;
    if (at != 0) {
      renderer::Memcpy(g, at, value, uint32_t(sizeof(NetPeer)));  // memcpy
    }
    list->last = At<NetPeer>(at + sizeof(NetPeer));
    return;
  }
  InsertPeer(g, list, list->last.address, value);
}

}  // namespace

// --- Messages received ---

namespace {

constexpr uint32_t kMatchNonce = 0x826B65C0;      // The host's session nonce (u64).
constexpr uint32_t kRaceCount = 0x826B6D48;       // The match's races (also property 0x1000000A).
constexpr uint32_t kUnknown6D4C = 0x826B6D4C;     // Property 0x10000007.
constexpr uint32_t kInviteUser = 0x826B6DB4;
constexpr uint32_t kInviteTaken = 0x826B6DC0;
constexpr uint32_t kJoinSent = 0x826B6DA8;        // Tick of the join request.
constexpr uint32_t kLinked = 0x826B65A8;          // In a lobby: the streams are read.
constexpr uint32_t kFlag21 = 0x826B65D0;          // Set by message 21 (loaded),
constexpr uint32_t kFlag22 = 0x826B65D4;          // and 22.
constexpr uint32_t kReady16 = 0x826B65B4;         // Messages 16 (1) and 17 (0).
constexpr uint32_t kLobbyStatus = 0x826B65D8;     // Message 23's 6 bytes.
constexpr uint32_t kLobbySetup = 0x826B65E0;      // Message 24's byte.
constexpr uint32_t kMessage26 = 0x826B6100;       // Message 26's word.
constexpr uint32_t kCarData13 = 0x826B65E8;       // The peer's car data, messages 13 to 15.
constexpr uint32_t kCarData14 = 0x826B68E0;
constexpr uint32_t kCarData15 = 0x826B6AC0;
constexpr uint32_t kSockets = 0x826B5EC0;         // The sockets to read (an fd_set),
constexpr uint32_t kReadable = 0x826B5D78;        // and select's copy.
constexpr uint32_t kRejectedText = 0x82008F88;    // Join answers 1 and 2.
constexpr uint32_t kRefusedText = 0x82008FB0;
constexpr uint32_t kAddressText = 0x82008FF8;

constexpr uint32_t kJoinRefused = 2;  // Not hosting a lobby.
constexpr uint32_t kSessionFull = 1;

void StoreU32Bytes(uint8_t* p, uint32_t v) {
  p[0] = uint8_t(v >> 24);
  p[1] = uint8_t(v >> 16);
  p[2] = uint8_t(v >> 8);
  p[3] = uint8_t(v);
}
uint32_t LoadU32Bytes(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

// memcpy_s (sub_8258C9F0) of a record's array, the size its own.
template <typename To, typename From>
void CopyArray(Guest& g, To& to, const From& from) {
  static_assert(sizeof(To) == sizeof(From));
  game::crt::CopyMemoryChecked(g, guest::AddressOf(&to), uint32_t(sizeof(To)), guest::AddressOf(&from), uint32_t(sizeof(To)));
}

// A console's users between a record and a message (`Users` a payload with
// names, user_ids, voice, regions and the three per-user words), in the
// game's order.
template <typename Users>
void CopyUsersFrom(Guest& g, NetPeer* peer, const Users& users) {
  CopyArray(g, peer->names, users.names);
  CopyArray(g, peer->user_ids, users.user_ids);
  CopyArray(g, peer->talk_privileges, users.voice);
  CopyArray(g, peer->regions, users.regions);
  CopyArray(g, peer->unknown_332, users.words332);
  CopyArray(g, peer->unknown_348, users.words348);
  CopyArray(g, peer->unknown_364, users.words364);
}
template <typename Users>
void CopyUsersTo(Guest& g, Users& users, const NetPeer* peer) {
  CopyArray(g, users.names, peer->names);
  CopyArray(g, users.user_ids, peer->user_ids);
  CopyArray(g, users.voice, peer->talk_privileges);
  CopyArray(g, users.regions, peer->regions);
  CopyArray(g, users.words332, peer->unknown_332);
  CopyArray(g, users.words348, peer->unknown_348);
  CopyArray(g, users.words364, peer->unknown_364);
}

// A console's info message for `peer`.
void BuildConsoleInfo(Guest& g, NetMessage* message, const NetPeer* peer) {
  ConsoleInfoPayload* info = reinterpret_cast<ConsoleInfoPayload*>(message->payload);
  message->type = NetMessage::kConsoleInfo;
  info->count = peer->count;
  StoreU64Bytes(info->id, LoadU64Bytes(peer->machine_id));
  CopyUsersTo(g, *info, peer);
}

void SetNetState(Guest& g, uint32_t state) { sbx::online::NetStateSet(g, state); }  // NetState::Set (online/sockets.cpp)

// Network::OnJoinAnswer (sub_8214A0A0): while joining (net state 10), the
// host's answer: refused (4108 and a debug text) or the host's record, the
// match settings and the session (a modify with the host's flags); 4097.
void OnJoinAnswer(Guest& g, const NetMessage* message) {
  StackFrame frame(g.ctx, 400);
  if (Word(kNetState) != 10) {
    return;
  }
  JoinAnswerPayload* answer = At<JoinAnswerPayload>(frame.Local(80));
  renderer::Memcpy(g, AddressOf(answer), AddressOf(message->payload), 281u);  // memcpy
  const uint32_t result = LoadU32Bytes(answer->result);
  if (result != 0) {
    if (result < 3) {
      Session()->status_text = result == kSessionFull ? kRejectedText : kRefusedText;
      SetNetState(g, 4108);
    }
    return;
  }
  NetPeer* host = DefaultPeer();
  NetSession* session = Session();
  host->count = answer->count;
  CopyUsersFrom(g, host, *answer);
  StoreU64Bytes(host->machine_id, LoadU64Bytes(answer->id));
  Word(kRaceCount) = LoadU32Bytes(answer->race_count);
  Word(kGameMode) = LoadU32Bytes(answer->game_mode);
  Word(kUnknown6D4C) = LoadU32Bytes(answer->unknown_28);
  session->private_slots = 0;
  session->private_filled = 0;
  session->public_slots = LoadU32Bytes(answer->slots);
  session->public_filled = 0;
  SetSessionStep(g, session, NetSession::kModified, 0);
  ModifySession(g, session, LoadU32Bytes(answer->flags));
  *At<u64_be>(kMatchNonce) = LoadU64Bytes(answer->nonce);
  SetNetState(g, 4097);
}

// The accepted invite's details (XInviteGetAcceptedInfo's record).
struct InviteInfo {
  uint8_t unknown_0[20];
  uint8_t session_info[60];
  u32_be unknown_80;  // Given to the session as its users' private flag.
};
GUEST_OFFSET(InviteInfo, unknown_80, 80);

}  // namespace

// Network::AcceptInvite (sub_8214A290): an accepted invite's session
// (XInviteGetAcceptedInfo, sub_8255C610) joined as a player match.
void AcceptInvite(Guest& g) {
  StackFrame frame(g.ctx, 192);
  NetSession* session = Session();
  Word(kUnranked) = 1;
  session->flags &= ~0x10u;
  SetNetState(g, 3);
  InviteInfo* info = At<InviteInfo>(frame.Local(80));
  sbx::online::offline::GetAcceptedInvite(g);  // XInviteGetAcceptedInfo (the user and info not read)
  if (!InfoDiffers(session, info->session_info)) {
    return;
  }
  renderer::Memcpy(g, AddressOf(session->info), AddressOf(info->session_info), 60u);  // memcpy
  session->user = Word(kInviteUser);
  BeginSession(g, info->unknown_80);
}

namespace {

// A won race's message (type 7), as copied to the frame.
struct WinCopy {
  u64_be console;
  u64_be user;
};

// Network::OnWin (sub_8214A328): in a race (4103), a race won by a user. The
// host passes it on to every linked console; once a user has the match's
// races, 4104.
void OnWin(Guest& g, const NetMessage* message) {
  StackFrame frame(g.ctx, 144);
  if (Word(kNetState) != 4103) {
    return;
  }
  WinCopy* win = At<WinCopy>(frame.Local(80));
  renderer::Memcpy(g, AddressOf(win), AddressOf(message->payload), uint32_t(sizeof(WinCopy)));  // memcpy
  const uint64_t console = win->console;
  NetPeer* peer = nullptr;
  if (console == LoadU64Bytes(DefaultPeer()->machine_id)) {
    peer = Hosting() ? &Local()->players : DefaultPeer();
  } else if (console == LoadU64Bytes(Local()->players.machine_id)) {
    peer = &Local()->players;
  } else {
    PeerList* list = Peers();
    for (NetPeer* at = list->first; at != list->last; at++) {
      if (LoadU64Bytes(at->machine_id) == console) {
        peer = at;
      }
    }
    if (peer == nullptr) {
      return;
    }
  }
  if (Hosting()) {
    PeerList* list = Peers();
    for (NetPeer* at = list->first; at != list->last; at++) {
      Send(g, const_cast<NetMessage*>(message), at->address);
    }
  }
  for (uint32_t i = 0; i < peer->count; i++) {
    if (peer->user_ids[i] == win->user) {
      peer->outcomes[i] += 1;
      if (peer->outcomes[i] == Word(kRaceCount)) {
        SetNetState(g, 4104);
      }
    }
  }
}

// Network::OnMuteList (sub_8214B620): which of the sender's users muted
// which local users; each local user's set updated and the playback
// priorities set.
void OnMuteList(Guest& g, const NetMessage* message) {
  StackFrame frame(g.ctx, 496);
  MuteListPayload* list = At<MuteListPayload>(frame.Local(96));
  renderer::Memcpy(g, AddressOf(list), AddressOf(message->payload), 301u);  // memcpy
  LocalPlayers* local = Local();
  for (uint32_t user = 0; user < 4; user++) {
    IdSet* muted = &local->muted[user];
    for (uint32_t i = 0; i < list->count; i++) {
      const uint64_t sender = LoadU64Bytes(list->user_ids[i]);
      EraseKey(g, muted, sender);
      for (uint32_t k = 0; k < list->muted_counts[i]; k++) {
        if (local->players.user_ids[user] == LoadU64Bytes(list->muted_ids[i][k])) {
          InsertUnique(g, muted, sender);
        }
      }
      UpdatePriority(g, Voice(), local->players.user_indexes[user], sender);
    }
  }
}

// Network::OnJoinRequest (sub_8214B7D8): a console asks to join. The host
// answers (refused, full, or its record and the match's settings); an
// accepted console is added (voice, session), told about each linked
// console and they about it, and kept in the list.
void OnJoinRequest(Guest& g, const NetMessage* message, uint32_t from) {
  StackFrame frame(g.ctx, 4384);
  const JoinRequestPayload* request = reinterpret_cast<const JoinRequestPayload*>(message->payload);
  NetSession* session = Session();
  NetMessage* answer_message = At<NetMessage>(frame.Local(464));
  JoinAnswerPayload* answer = reinterpret_cast<JoinAnswerPayload*>(answer_message->payload);
  answer_message->type = NetMessage::kJoinAnswer;
  const uint32_t state = Word(kNetState);
  if ((state != 4107 && state - 4096 > 7) || session->hosting == 0) {
    StoreU32Bytes(answer->result, kJoinRefused);
  } else {
    const uint32_t free_slots = (session->private_slots - session->private_filled) *
                                    LoadU32Bytes(request->is_private) -
                                session->public_filled + session->public_slots;
    if (request->count > free_slots) {
      StoreU32Bytes(answer->result, kSessionFull);
    } else {
      StoreU32Bytes(answer->result, 0);
      StoreU64Bytes(answer->nonce, session->nonce);
      StoreU32Bytes(answer->race_count, Word(kRaceCount));
      StoreU32Bytes(answer->game_mode, Word(kGameMode));
      StoreU32Bytes(answer->unknown_28, Word(kUnknown6D4C));
      // This console's one user (player 0), in the first entries.
      const uint32_t slot = uint32_t(game::PlayersSignedInSlot(0));  // Players::SignedInSlot
      std::memset(answer->user_ids, 0, sizeof(answer->user_ids));
      std::memset(answer->names, 0, sizeof(answer->names));
      std::memset(answer->regions, 0, sizeof(answer->regions));
      std::memset(answer->words332, 0, sizeof(answer->words332));
      std::memset(answer->words348, 0, sizeof(answer->words348));
      std::memset(answer->words364, 0, sizeof(answer->words364));
      answer->count = 1;
      LocalPlayers* local = Local();
      StoreU64Bytes(answer->user_ids[0], *Element<u64_be>(AddressOf(local->players.user_ids), slot));
      game::crt::CopyForward(guest::AddressOf(answer->names[0]), guest::AddressOf(Element<u16_be>(AddressOf(local->players.names), slot * 16)),
             32u);  // memcpy
      StoreU32Bytes(answer->regions[0], *Element<u32_be>(AddressOf(local->players.regions), slot));
      StoreU32Bytes(answer->words332[0], *Element<u32_be>(AddressOf(local->players.unknown_332), slot));
      StoreU32Bytes(answer->words348[0], *Element<u32_be>(AddressOf(local->players.unknown_348), slot));
      StoreU32Bytes(answer->words364[0], *Element<u32_be>(AddressOf(local->players.unknown_364), slot));
      CopyRegistered(Voice(), answer->voice[0]);
      StoreU32Bytes(answer->slots, session->public_slots + session->private_slots);
      StoreU64Bytes(answer->id, LoadU64Bytes(local->players.machine_id));
      StoreU32Bytes(answer->flags, session->flags & ~1u);
    }
  }
  Send(g, answer_message, from);
  if (LoadU32Bytes(answer->result) != 0) {
    return;
  }
  // The new console's record, on the frame.
  NetPeer* peer = At<NetPeer>(frame.Local(80));
  std::memset(peer, 0, sizeof(NetPeer));
  StoreU64Bytes(peer->machine_id, LoadU64Bytes(request->id));
  peer->address = from;
  peer->count = request->count;
  peer->last_heard = Ticks(g);
  for (uint32_t i = 0; i < 4; i++) {
    peer->user_ticks[i] = Ticks(g) - 5000;
  }
  CopyArray(g, peer->user_ids, request->user_ids);
  CopyArray(g, peer->names, request->names);
  CopyArray(g, peer->talk_privileges, request->voice);
  CopyArray(g, peer->regions, request->regions);
  CopyArray(g, peer->unknown_332, request->words332);
  CopyArray(g, peer->unknown_348, request->words348);
  CopyArray(g, peer->unknown_364, request->words364);
  peer->is_private = LoadU32Bytes(request->is_private);
  AddTalkers(g, Voice(), peer);
  AddToSession(g, peer);
  // Its record for the others, and each linked one's for it.
  NetMessage* joined = At<NetMessage>(frame.Local(3024));
  BuildConsoleInfo(g, joined, peer);
  PeerList* list = Peers();
  NetMessage* other = At<NetMessage>(frame.Local(1744));
  for (NetPeer* at = list->first; at != list->last; at++) {
    BuildConsoleInfo(g, other, at);
    Send(g, other, peer->address);
    Send(g, joined, at->address);
  }
  PushBack(g, list, AddressOf(peer));
  CountSlots();
}

// Network::OnConsoleInfo (sub_8214BD80): a console's users (added, or its
// record updated), or none: it left (its talkers and users removed, its
// record erased).
void OnConsoleInfo(Guest& g, const NetMessage* message) {
  StackFrame frame(g.ctx, 768);
  ConsoleInfoPayload* info = At<ConsoleInfoPayload>(frame.Local(96));
  renderer::Memcpy(g, AddressOf(info), AddressOf(message->payload), 249u);  // memcpy
  const uint64_t id = LoadU64Bytes(info->id);
  PeerList* list = Peers();
  NetPeer* peer = nullptr;
  for (NetPeer* at = list->first; at != list->last; at++) {
    if (LoadU64Bytes(at->machine_id) == id) {
      peer = at;
      break;
    }
  }
  if (peer == nullptr) {
    if (info->count == 0) {
      CountSlots();
      return;
    }
    NetPeer* blank = At<NetPeer>(frame.Local(352));
    std::memset(blank, 0, sizeof(NetPeer));
    PushBack(g, list, AddressOf(blank));
    peer = list->last.get() - 1;  // PeerList::Back (sub_82149130)
    if (peer == nullptr) {
      CountSlots();
      return;
    }
  }
  if (info->count != 0) {
    peer->count = info->count;
    StoreU64Bytes(peer->machine_id, id);
    CopyUsersFrom(g, peer, *info);
    AddTalkers(g, Voice(), peer);
    AddToSession(g, peer);
  } else {
    RemoveTalkers(g, Voice(), peer);
    if (peer == &Local()->players) {
      LeaveLocal(g, Session(), peer);
    } else {
      LeaveRemote(g, Session(), peer);
    }
    CopyPeers(g, AddressOf(peer + 1), list->last.address, AddressOf(peer));
    list->last = list->last.get() - 1;
  }
  CountSlots();
}

// An fd_set: a count and up to 64 sockets.
struct SocketSet {
  u32_be count;
  u32_be sockets[64];
};
GUEST_SIZE(SocketSet, 260);

void AddSocket(SocketSet* set, uint32_t socket) {
  uint32_t i = 0;
  while (i < set->count && set->sockets[i] != socket) {
    i++;
  }
  if (i == set->count && set->count < 64) {
    set->sockets[i] = socket;
    set->count += 1;
  }
}

// One message read from a socket, by type. The datagram socket (port 1000)
// and the streams (port 1006) take different types.
void Dispatch(Guest& g, NetMessage* message, uint32_t from, int32_t received, bool stream) {
  NetSession* session = Session();
  uint8_t* bytes = reinterpret_cast<uint8_t*>(message);
  switch (message->type) {
    case NetMessage::kJoinRequest:
      OnJoinRequest(g, message, from);
      break;
    case NetMessage::kJoinAnswer:
      OnJoinAnswer(g, message);
      break;
    case NetMessage::kConsoleInfo:
      OnConsoleInfo(g, message);
      break;
    case NetMessage::kStart:
      SetNetState(g, 4102);
      break;
    case NetMessage::kReadyCheck:
      SetSessionStep(g, session, NetSession::kRegister, 0);
      Word(kNetState) = 4100;
      break;
    case NetMessage::kReady:
      OnReady(g, from);
      break;
    case 7:
      OnWin(g, message);
      break;
    case NetMessage::kKeepAlive:
      Heard(g, from);
      break;
    case 9:
      DropPeer(g, from);
      break;
    case NetMessage::kVoice:
      if (!stream) {
        // The chat data's length: what came less the header.
        const uint32_t header = uint16_t(PayloadSize(message));
        StoreU16Bytes(bytes + NetMessage::kVoiceLength, uint16_t(received - header - 2));
        OnVoice(g, message);
      }
      break;
    case NetMessage::kMuteList:
      if (!stream) {
        OnMuteList(g, message);
      }
      break;
    case NetMessage::kRaceState:
      if (!stream) {
        OnRaceState(g, message);
      }
      break;
    case 13:
    case 14:
    case 15:
      if (!stream) {
        const uint32_t to = message->type == 13 ? kCarData13 : message->type == 14 ? kCarData14 : kCarData15;
        const uint32_t size = message->type == 13 ? 760 : message->type == 14 ? 480 : 640;
        renderer::Memcpy(g, to,
                         AddressOf(reinterpret_cast<CarDataPayload*>(message->payload)->data),
                         size);  // memcpy
        if (message->type == 13) {
          hooks::online_cars::OnCarPartA(kCarData13 + 12);  // an addon car's id put in
        }
      }
      break;
    case 16:
      Word(kReady16) = 1;
      break;
    case 17:
      Word(kReady16) = 0;
      break;
    case NetMessage::kFlag18:
    case NetMessage::kFlag19:
    case NetMessage::kFlag20:
      if (stream) {
        OnFlagMessage(message);
      }
      break;
    case 21:
      Word(kFlag21) = 1;
      break;
    case 22:
      if (stream) {
        Word(kFlag22) = 1;
      }
      break;
    case 23:
      renderer::Memcpy(g, kLobbyStatus, AddressOf(message->payload), 6u);  // memcpy
      break;
    case 24:
      Word(kLobbySetup) = message->payload[0];
      break;
    case 25:
      Word(kGameMode) = message->payload[0];
      Word(kRaceCount) = message->payload[1];
      Word(kUnknown6D4C) = message->payload[2];
      break;
    case 26:
      Word(kMessage26) = LoadU32Bytes(message->payload);
      break;
    case hooks::online_cars::kCarKeyMessage:
      if (stream) {
        hooks::online_cars::OnCarKey(message->payload + 16, kCarData13 + 12);
      }
      break;
    default:
      break;
  }
}

// Reads `socket` while messages come from `port` (recvfrom, sub_82442C40,
// into the frame: the sender at +80, its length at +96, the message at +112).
void ReadSocket(Guest& g, StackFrame& frame, uint32_t socket_word, uint16_t port, bool stream) {
  SocketAddress* from = At<SocketAddress>(frame.Local(80));
  NetMessage* message = At<NetMessage>(frame.Local(112));
  do {
    const int32_t received = int32_t(sbx::online::SocketReceiveFrom(g, uint32_t(Word(socket_word)), guest::AddressOf(message), 1277u, 0u, guest::AddressOf(from), frame.Local(96)));
    if (received == -1 || received <= 0) {
      return;
    }
    if (from->port == port && (message->type <= 26 || message->type == hooks::online_cars::kCarKeyMessage)) {
      Dispatch(g, message, from->address, received, stream);
    }
  } while (from->port == port);
}

// __WSAFDIsSet (sub_82442C88)
bool Readable(Guest& g, uint32_t socket) { return sbx::online::SocketIsSet(g, socket, kReadable) != 0; }

}  // namespace

void Receive(Guest& g) {
  StackFrame frame(g.ctx, 1552);
  SocketSet* sockets = At<SocketSet>(kSockets);
  At<NetMessage>(frame.Local(112))->type = 0;
  u32_be* timeout = At<u32_be>(frame.Local(104));
  timeout[0] = 0;
  timeout[1] = 0;
  *At<u32_be>(frame.Local(96)) = sizeof(SocketAddress);
  renderer::Memcpy(g, kReadable, kSockets, uint32_t(sizeof(SocketSet)));  // memcpy
  AddSocket(sockets, Word(kDatagramSocket));
  if (Word(kLinked) != 0) {
    if (Hosting()) {
      if (Word(kAcceptedSocket) == 0xFFFFFFFF) {
        // accept (sub_82442C08) the joiner's stream.
        Word(kAcceptedSocket) = sbx::online::SocketAccept(g, uint32_t(Word(kStreamSocket)),
                                                          frame.Local(80), frame.Local(96));
        AddSocket(sockets, Word(kAcceptedSocket) == 0xFFFFFFFF ? uint32_t(Word(kStreamSocket))
                                                               : uint32_t(Word(kAcceptedSocket)));
      } else {
        AddSocket(sockets, Word(kAcceptedSocket));
      }
    } else {
      AddSocket(sockets, Word(kStreamSocket));
    }
  }
  if (Word(kNetState) != 4108) {
    sbx::online::SocketSelect(g, 0u, kReadable, 0u, 0u, guest::AddressOf(timeout));  // select
  }
  if (Readable(g, Word(kDatagramSocket))) {
    ReadSocket(g, frame, kDatagramSocket, kDatagramPort, false);
  }
  if (Word(kLinked) == 0) {
    return;
  }
  if (Hosting()) {
    if (Word(kAcceptedSocket) != 0xFFFFFFFF && Readable(g, Word(kAcceptedSocket))) {
      ReadSocket(g, frame, kAcceptedSocket, kStreamPort, true);
    }
  } else if (Readable(g, Word(kStreamSocket))) {
    ReadSocket(g, frame, kStreamSocket, kStreamPort, true);
  }
}

void OnSessionEvent(Guest& g, uint32_t event) {
  StackFrame frame(g.ctx, 2704);
  NetSession* session = Session();
  const uint32_t state = Word(kNetState);
  switch (event) {
    case 0: {  // Created: the host's lobby (5) opens; a joiner sends its join request.
      if (state == 5) {
        if (session->hosting != 0) {
          Local()->players.is_private = 1;
        }
        AddToSession(g, &Local()->players);
        CountSlots();
        SetNetState(g, 4096);
        return;
      }
      if (session->hosting != 0) {
        return;
      }
      // XNetXnAddrToInAddr (sub_82442C90): the host's address from the session's info.
      if (sbx::online::XNetXnAddrToInAddr(g, guest::AddressOf(session->info + 8),
                                          guest::AddressOf(session->info),
                                          guest::AddressOf(&DefaultPeer()->address)) != 0) {
        session->status_text = kAddressText;
        SetNetState(g, 4096);
        return;
      }
      LocalPlayers* local = Local();
      NetMessage* request_message = At<NetMessage>(frame.Local(96));
      JoinRequestPayload* request = reinterpret_cast<JoinRequestPayload*>(request_message->payload);
      request_message->type = NetMessage::kJoinRequest;
      StoreU64Bytes(request->id, LoadU64Bytes(local->players.machine_id));
      request->count = 1;
      StoreU32Bytes(request->is_private, local->players.is_private);
      CopyRegistered(Voice(), request->voice[0]);
      for (uint32_t i = 0; i < 4; i++) {
        request->slots[i] = 0;
        StoreU32Bytes(request->regions[i], 0);
        StoreU32Bytes(request->words332[i], 0);
        StoreU32Bytes(request->words348[i], 0);
        StoreU32Bytes(request->words364[i], 0);
        StoreU64Bytes(request->user_ids[i], 0);
        StoreU16Bytes(request->names[i], 0);
      }
      // The user: player 0's, or the invited one. Its name is read to the
      // frame (+80) and widened into the request.
      uint32_t player = 0;
      if (Word(kInviteTaken) == 1 && Word(kInviteUser) != Word(kPlayerUsers)) {
        player = Word(kInviteUser);
      }
      const uint32_t slot = uint32_t(game::PlayersSignedInSlot(player));  // Players::SignedInSlot
      const uint32_t user = *Element<u32_be>(kPlayerUsers, player);
      uint8_t* name = At<uint8_t>(frame.Local(80));
      sbx::online::UserGetXuid(g, user, guest::AddressOf(request->user_ids[0]));  // XUserGetXUID
      sbx::online::UserGetName(g, user, guest::AddressOf(name), 16u);             // XUserGetName
      name[15] = 0;
      game::xapi::MultiByteToWideChar(g, 0u, AddressOf(name), -1, AddressOf(request->names[0]), 16u);  // MultiByteToWideChar
      request->slots[0] = uint8_t(slot);
      StoreU32Bytes(request->regions[0], *Element<u32_be>(AddressOf(local->players.regions), slot));
      StoreU32Bytes(request->words332[0], *Element<u32_be>(AddressOf(local->players.unknown_332), slot));
      StoreU32Bytes(request->words348[0], *Element<u32_be>(AddressOf(local->players.unknown_348), slot));
      StoreU32Bytes(request->words364[0], *Element<u32_be>(AddressOf(local->players.unknown_364), slot));
      Send(g, request_message, DefaultPeer()->address);
      Word(kJoinSent) = Ticks(g);
      SetNetState(g, 10);
      return;
    }
    case 1:  // Registered: the joiner tells the host (6); the host drops the unregistered.
      if (state != 4100) {
        return;
      }
      if (session->hosting == 0) {
        NetMessage* ready = At<NetMessage>(frame.Local(1376));
        ready->type = NetMessage::kReady;
        Send(g, ready, DefaultPeer()->address);
      } else {
        DropUnregistered(g);
      }
      SetNetState(g, 4101);
      return;
    case 2:  // Registration failed.
      if (state == 4100) {
        SetNetState(g, 4096);
      }
      return;
    case 3:  // Started.
      if (state == 4102) {
        SetNetState(g, 4103);
      }
      return;
    case 4:  // Start failed.
      if (state == 4102) {
        SetNetState(g, 4096);
      }
      return;
    case 5:  // Ended.
      if (state == 4104 || state == 4106) {
        SetNetState(g, 4107);
      }
      return;
    case 6:  // End failed.
      if (state == 4104 || state == 4106) {
        SetNetState(g, 4103);
      }
      return;
    case 7:  // Deleted.
      if (state == 4108) {
        SetNetState(g, 3);
      }
      return;
    case 8: {  // Modified: the joiner's session matches the host's; linked.
      if (state != 4097) {
        return;
      }
      NetPeer* host = DefaultPeer();
      session->nonce = uint64_t(*At<u64_be>(kMatchNonce));
      AddTalkers(g, Voice(), host);
      AddToSession(g, host);
      AddToSession(g, &Local()->players);
      CountSlots();
      Word(kLinked) = 1;
      Word(kFlag18) = 0;
      Word(kFlag19) = 0;
      Word(kFlag20) = 0;
      Word(kFlag21) = 0;
      Word(kFlag22) = 0;
      Word(kLobbySetup) = 0;
      OpenStreamSocket(g);
      At<SocketSet>(kSockets)->count = 0;
      At<SocketSet>(kReadable)->count = 0;
      Connect(g, host->address);
      SetNetState(g, 4096);
      return;
    }
    default:
      return;
  }
}

// Network::SetUp (sub_8214C7F8): sign-in limits (0 to 4 users), the
// network, the datagram socket, this console's machine id (once it has an
// address), the voice chat; the state cleared.
void SetUp(Guest& g, uint32_t host) {
  StackFrame frame(g.ctx, 144);
  SetUpSignIn(0, 4, 0, 1, host);
  StartUp(g, host);
  OpenDatagramSocket(g);
  while (sbx::online::XNetGetTitleXnAddr(g, frame.Local(80)) == 0) {  // XNetGetTitleXnAddr
  }
  sbx::online::XNetXnAddrToMachineId(g, frame.Local(80),
                                     guest::AddressOf(Local()->players.machine_id));  // XNetXnAddrToMachineId
  SetUpVoice(g, Voice(), Local());
  Word(kNetState) = 0;
  Word(kStatsResults) = 0;
  SignInState* sign_in = At<SignInState>(SignInState::kAddress);
  sign_in->read_profile = 0;
  sign_in->profile_read = 0;
  sign_in->privileges_changed = 0;
}

// --- The net state ---

namespace {

// Words only the net state's changes and the session search use.
constexpr uint32_t kSearchSetting = 0x826B6D90;  // The search's points range: 0 to 3.
constexpr uint32_t kSearchLow = 0x826B6D88;
constexpr uint32_t kSearchHigh = 0x826B6D8C;
constexpr uint32_t kRankedWord = 0x826B6D54;
constexpr uint32_t kSessionStepWord = 0x826B6DA4;  // Handed to the session's create.
constexpr uint32_t kSearchProperties = 0x826B7398;  // StatsProperty[]
constexpr uint32_t kSearchContexts = 0x826B7378;    // SearchContext[]
constexpr uint32_t kUnknown65B8 = 0x826B65B8;
constexpr uint32_t kUnknown6D94 = 0x826B6D94;  // Four words cleared by state 4110.
constexpr uint32_t kRaceVector = 0x826B60F0;   // The peer's race state: three more words.
constexpr uint32_t kNoPeersText = 0x82008F18;  // Read-only debug text (UTF-16).

// The session search's properties.
constexpr uint32_t kRaceCountProperty = 0x1000000A;
constexpr uint32_t kUnknown6D4CProperty = 0x10000007;
constexpr uint32_t kSearchLowProperty = 0x2000000F;
constexpr uint32_t kSearchPointsProperty = 0x2000000E;
constexpr uint8_t kInt32Data = 1;
constexpr uint8_t kInt64Data = 2;  // Only the value's first word is written.

constexpr uint32_t kSearchResultsMost = 10;
constexpr uint32_t kBacklog = 5;

// The checked vector iterators' failure, as the game's (a trap).
void IteratorTrap(Guest& g) { ::guest::Trap(g.ctx, g.base, 22); }

// Network::SearchSessions (sub_82147550): XSessionSearchEx (Xbox Live; SBX's
// sessions.cpp under it) asked for the results' size, a buffer made for them
// ([kNetBuffer]), then asked again with the match's properties and contexts.
// The search procedure follows the points range in a ranked match. The
// results' size is on the original's 192-byte frame.
void SearchSessions(Guest& g) {
  StackFrame frame(g.ctx, 192);
  u32_be* size = At<u32_be>(frame.Local(112));
  *size = 0;
  const bool ranked = Word(kUnranked) == 0;
  uint32_t procedure = 0;
  if (ranked) {
    const uint32_t setting = Word(kSearchSetting);
    if (setting == 1) {
      procedure = 1;
    } else if (setting == 2) {
      procedure = 2;
    } else if (setting == 0 || setting == 3) {
      procedure = 3;
    } else {
      procedure = *size;  // The word just cleared.
    }
  }
  ClearRequest(At<OverlappedRecord>(kRequest));
  sbx::online::SessionSearch(g, procedure, uint32_t(Session()->user), kSearchResultsMost, 1u, 0u,
                             0u, 0u, 0u, frame.Local(112), 0u,
                             kRequest);  // XSessionSearchEx (wrapped by online/sessions.cpp)
  const uint32_t buffer = memory::OperatorNewArray(g, uint32_t(*size));  // operator new[]
  Word(kNetBuffer) = buffer;

  StatsProperty* properties = At<StatsProperty>(kSearchProperties);
  uint16_t count = 0;
  auto add = [&](uint32_t id, uint8_t type, uint32_t value) {
    StatsProperty& property = properties[count];
    property.id = id;
    property.Value32() = value;
    property.type = type;
    count = uint16_t(count + 1);
  };
  if (Word(kRaceCount) != 0) {
    add(kRaceCountProperty, kInt32Data, Word(kRaceCount));
  }
  if (Word(kUnknown6D4C) != 2) {
    add(kUnknown6D4CProperty, kInt32Data, Word(kUnknown6D4C));
  }
  const uint32_t unranked = Word(kUnranked);
  if (unranked == 0) {
    const uint32_t setting = Word(kSearchSetting);
    if (setting == 1) {
      add(kSearchLowProperty, kInt64Data, Word(kSearchLow));
      add(kSearchPointsProperty, kInt64Data, Word(kSearchHigh));
    } else if (setting == 2 || setting == 3) {
      add(kSearchPointsProperty, kInt64Data, Word(kRankedWord));
    }
  }
  SearchContext* contexts = At<SearchContext>(kSearchContexts);
  contexts[0].id = kUnrankedContext;
  contexts[0].value = unranked;
  contexts[1].id = kGameTypeContext;
  contexts[1].value = Word(kGameType);
  uint32_t context_count = 2;
  const uint32_t game_mode = Word(kGameMode);
  if (game_mode != 6) {
    contexts[2].id = kGameModeContext;
    contexts[2].value = game_mode;
    context_count = 3;
  }
  sbx::online::SessionSearch(g, procedure, uint32_t(Session()->user), kSearchResultsMost, 1u,
                             uint32_t(count), context_count, guest::AddressOf(properties),
                             guest::AddressOf(contexts), frame.Local(112), buffer,
                             kRequest);  // XSessionSearchEx
}

// PeerList::Clear (sub_82149B18): every linked console erased.
void ClearPeers(Guest& g, PeerList* list) {
  const uint32_t first = list->first.address, last = list->last.address;
  if (first > last) {
    IteratorTrap(g);
  }
  ErasePeers(g, list, first, last);
}

// VoiceChat::UnregisterAll (sub_8214DE00): the voice engine's remote talkers
// (up to 8, listed on the original's frame) unregistered.
void UnregisterRemoteTalkers(Guest& g, VoiceChat* voice) {
  StackFrame frame(g.ctx, 192);
  u32_be* count = At<u32_be>(frame.Local(80));
  *count = 8;
  g.CallVirtual(Engine(voice), VoiceEngineSlots::kRemoteTalkers, count, frame.Local(96));
  for (uint32_t i = 0; i < *count; i++) {
    const uint64_t talker = *At<u64_be>(frame.Local(96) + i * 8);
    g.CallVirtual(Engine(voice), VoiceEngineSlots::kUnregisterRemoteTalker, talker);
  }
}

// The match's settings back to an open search's (states 4, 7 and 9).
void ResetMatchSettings(uint32_t unknown_6d4c, uint32_t race_count) {
  Word(kGameType) = 0;
  Word(kGameMode) = 6;
  Word(kUnknown6D4C) = unknown_6d4c;
  Word(kRaceCount) = race_count;
}

// State 4102 (the race starts): the peers' and this console's outcomes and
// the other console's race state cleared, then the session started.
void StartRaceState(Guest& g) {
  for (u32_be& outcome : DefaultPeer()->outcomes) {
    outcome = 0;
  }
  for (u32_be& outcome : Local()->players.outcomes) {
    outcome = 0;
  }
  Word(kReceivedItem) = 0xFFFFFFFE;
  for (uint32_t i = 0; i < 3; i++) {
    Word(kReceivedRotation + i * 4) = 0;
    Word(kRaceVector + i * 4) = 0;
    Word(kReceivedPosition + i * 4) = 0;
  }
  Word(kReceivedRotation + 12) = 0;
  Word(kReceivedTime) = 0xFFFFFFFF;
  game::CarInputClear(At<game::CarInput>(kReceivedInput));
  *At<uint8_t>(kLobbyStatus) = 255;
  PeerList* peers = Peers();
  if (peers->first.address > peers->last.address) {
    IteratorTrap(g);
  }
  uint32_t peer = peers->first.address;
  for (;;) {
    if (peers->first.address > peers->last.address) {
      IteratorTrap(g);
    }
    if (peer == peers->last.address) {
      break;
    }
    if (peer > peers->last.address) {
      IteratorTrap(g);
    }
    for (u32_be& outcome : At<NetPeer>(peer)->outcomes) {
      outcome = 0;
    }
    if (peer >= peers->last.address) {
      IteratorTrap(g);
    }
    peer += uint32_t(sizeof(NetPeer));
  }
  SetSessionStep(g, Session(), NetSession::kStart, 0);
}

// NetState::Set (sub_82149B80): what the old state leaves (a search's buffer
// freed, the rankings' results freed, the streams closed), then the new
// state's set-up; the state word last.
void ChangeNetState(Guest& g, int32_t state) {
  StackFrame frame(g.ctx, 128);
  NetSession* session = Session();
  switch (int32_t(Word(kNetState))) {
    case 8:
      if (Word(kNetBuffer) != 0) {
        memory::OperatorDeleteArray(g, uint32_t(Word(kNetBuffer)));  // operator delete[]
        Word(kNetBuffer) = 0;
      }
      break;
    case 11:
      if (Word(kStatsResults) != 0) {
        memory::OperatorDeleteArray(g, uint32_t(Word(kStatsResults)));  // operator delete[]
        Word(kStatsResults) = 0;
      }
      break;
    case 4108:
      CloseStreams(g);
      break;
    default:
      break;
  }

  switch (state) {
    case 2:
      Word(kUnranked) = 1;
      session->flags = 46;
      break;
    case 4:
      Word(kGameType) = 0;
      Word(kGameMode) = 6;
      Word(kUnknown6D4C) = 0;
      Word(kRaceCount) = 2;
      Word(kSessionStepWord) = 0;
      session->status_text = 0;
      break;
    case 5: {  // Hosting: a session made, the stream listened on.
      std::memset(DefaultPeer(), 0, sizeof(NetPeer));
      ClearPeers(g, Peers());
      SetSessionDetails(g);
      const uint32_t word = Word(kSessionStepWord);
      session->hosting = 1;
      SetSessionStep(g, session, NetSession::kCreate, word);
      Word(kLinked) = 1;
      Word(kFlag18) = 0;
      Word(kFlag19) = 0;
      Word(kFlag20) = 0;
      Word(kFlag21) = 0;
      Word(kFlag22) = 0;
      OpenStreamSocket(g);
      const uint32_t stream = Word(kStreamSocket);
      Word(kAcceptedSocket) = 0xFFFFFFFF;
      sbx::online::SocketListen(g, stream, kBacklog);  // listen
      Word(kSockets) = 0;
      Word(kReadable) = 0;
      Word(kReady16) = 0;
      break;
    }
    case 7:
      ResetMatchSettings(2, 0);
      session->status_text = 0;
      break;
    case 8:
      SearchSessions(g);
      break;
    case 9:
      ResetMatchSettings(2, 0);
      session->status_text = 0;
      SearchSessions(g);
      break;
    case 10:
      Word(kReady16) = 0;
      ClearPeers(g, Peers());
      break;
    case 11:
      Word(kRankingRead) = 0;
      Word(kRankingPending) = 0;
      ReadRankings(g, 1, 0);
      break;
    case 4096:
      Word(kLastKeepAlive) = Ticks(g);
      break;
    case 4101:  // The host starts the race once a console has joined.
      if (session->hosting != 0) {
        const PeerList* peers = Peers();
        int32_t count = 0;
        if (peers->first.address != 0) {
          count = int32_t(peers->last.address - peers->first.address) / int32_t(sizeof(NetPeer));
        }
        if (count == 0) {
          session->status_text = kNoPeersText;
          Word(kNetState) = 4096;
          SetSessionStep(g, session, NetSession::kCreated, 0);
        } else {
          SendStart(g);
        }
      }
      break;
    case 4102:
      StartRaceState(g);
      break;
    case 4104:
      if (Word(kUnranked) == 1) {
        SetSessionStep(g, session, NetSession::kEnd, 0);
        break;
      }
      *At<uint8_t>(kRaceIndex) = 0;
      ClearRequest(At<OverlappedRecord>(kRequest));
      Word(kUnknown65B8) = 0;
      Word(kStatsWriteStep) = 0;
      break;
    case 4106:
      SetSessionStep(g, session, NetSession::kEnd, 0);
      break;
    case 4108:  // Leaving: the peers dropped, the session deleted.
      Word(kLinked) = 0;
      std::memset(DefaultPeer(), 0, sizeof(NetPeer));
      ClearPeers(g, Peers());
      UnregisterRemoteTalkers(g, Voice());
      SetSessionStep(g, session, NetSession::kDelete, 0);
      break;
    case 4110:
      for (uint32_t i = 0; i < 4; i++) {
        Word(kUnknown6D94 + i * 4) = 0;
      }
      break;
    default:
      break;
  }
  Word(kNetState) = uint32_t(state);
}

}  // namespace

}  // namespace game::network

namespace {

using guest::At;
using guest::Guest;
using guest::u32_be;
namespace net = game::network;
using game::IdSet;
using game::IdSetIterator;
using game::IdSetNode;
using game::NetMessage;
using game::NetPeer;
using game::NetSession;
using game::PeerIterator;
using game::PeerList;
using game::VoiceChat;


// An iterator passed by value in one register: the container in the high
// word, the element in the low.
IdSetIterator SetIterator(uint64_t word) {
  return {At<IdSet>(uint32_t(word >> 32)), At<IdSetNode>(uint32_t(word))};
}
uint32_t Low(uint64_t word) { return uint32_t(word); }

void Store(uint32_t address, const IdSetIterator& it) { *At<IdSetIterator>(address) = it; }
void Store(uint32_t address, const PeerIterator& it) { *At<PeerIterator>(address) = it; }
uint64_t Key(uint32_t address) { return *At<game::u64_be>(address); }

}  // namespace

#define SBX_NETWORK_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();           \
  Guest g(ctx, base);

// Message::PayloadSize
extern "C" GUEST_FUNC(sub_82147010) {
  SBX_NETWORK_FALLBACK(sub_82147010)
  ctx.r3.u64 = net::PayloadSize(At<NetMessage>(ctx.r3.u32));
}

// Message::PayloadSize's type 0 (a separate entry the switch jumps to).
extern "C" GUEST_FUNC(sub_82147048) {
  SBX_NETWORK_FALLBACK(sub_82147048)
  ctx.r3.u64 = 258;
}

// Message::SetLength
extern "C" GUEST_FUNC(sub_821470B8) {
  SBX_NETWORK_FALLBACK(sub_821470B8)
  ctx.r3.u64 = net::SetLength(At<NetMessage>(ctx.r3.u32));
}

// Network::StartUp
extern "C" GUEST_FUNC(sub_82147110) {
  SBX_NETWORK_FALLBACK(sub_82147110)
  net::StartUp(g, ctx.r3.u32);
}

// Network::OpenDatagramSocket
extern "C" GUEST_FUNC(sub_82147200) {
  SBX_NETWORK_FALLBACK(sub_82147200)
  net::OpenDatagramSocket(g);
}

// Network::CloseStreams
extern "C" GUEST_FUNC(sub_82147280) {
  SBX_NETWORK_FALLBACK(sub_82147280)
  net::CloseStreams(g);
}

// Network::OpenStreamSocket
extern "C" GUEST_FUNC(sub_821472D8) {
  SBX_NETWORK_FALLBACK(sub_821472D8)
  net::OpenStreamSocket(g);
}

// Network::Connect
extern "C" GUEST_FUNC(sub_82147368) {
  SBX_NETWORK_FALLBACK(sub_82147368)
  net::Connect(g, ctx.r3.u32);
}

// Network::SetSessionDetails
extern "C" GUEST_FUNC(sub_821473B0) {
  SBX_NETWORK_FALLBACK(sub_821473B0)
  net::SetSessionDetails(g);
}

// Network::ShowFriends: the system's friends screen.
extern "C" GUEST_FUNC(sub_821477D0) {
  SBX_NETWORK_FALLBACK(sub_821477D0)
  ctx.r3.u64 = game::system_library::ShowFriends(ctx.r3.u32);
}

// Network::OnFlagMessage
extern "C" GUEST_FUNC(sub_821477D8) {
  SBX_NETWORK_FALLBACK(sub_821477D8)
  net::OnFlagMessage(At<NetMessage>(ctx.r3.u32));
}

// Network::BeginSession
extern "C" GUEST_FUNC(sub_82147828) {
  SBX_NETWORK_FALLBACK(sub_82147828)
  net::BeginSession(g, ctx.r3.u32);
}

// Network::ReadSkill
extern "C" GUEST_FUNC(sub_82147B08) {
  SBX_NETWORK_FALLBACK(sub_82147B08)
  net::ReadSkill(g, At<NetPeer>(ctx.r3.u32));
}

// Network::WriteStats
extern "C" GUEST_FUNC(sub_82147C80) {
  SBX_NETWORK_FALLBACK(sub_82147C80)
  net::WriteStats(g, At<NetPeer>(ctx.r3.u32), ctx.r4.u32);
}

// Network::ReadRankings
extern "C" GUEST_FUNC(sub_82147E38) {
  SBX_NETWORK_FALLBACK(sub_82147E38)
  net::ReadRankings(g, ctx.r3.u32, ctx.r4.u64);
}

// IdSet::Decrement
extern "C" GUEST_FUNC(sub_82147F48) {
  SBX_NETWORK_FALLBACK(sub_82147F48)
  net::Decrement(At<IdSetIterator>(ctx.r3.u32));
}

// IdSet::Increment
extern "C" GUEST_FUNC(sub_82147FF8) {
  SBX_NETWORK_FALLBACK(sub_82147FF8)
  net::Increment(At<IdSetIterator>(ctx.r3.u32));
}

// IdSet::LowerBound
extern "C" GUEST_FUNC(sub_82148080) {
  SBX_NETWORK_FALLBACK(sub_82148080)
  ctx.r3.u64 = guest::AddressOf(net::LowerBound(At<IdSet>(ctx.r3.u32), Key(ctx.r4.u32)));
}

// IdSet::RotateLeft
extern "C" GUEST_FUNC(sub_821480D8) {
  SBX_NETWORK_FALLBACK(sub_821480D8)
  net::RotateLeft(At<IdSet>(ctx.r3.u32), At<IdSetNode>(ctx.r4.u32));
}

// IdSet::RotateRight
extern "C" GUEST_FUNC(sub_82148140) {
  SBX_NETWORK_FALLBACK(sub_82148140)
  net::RotateRight(At<IdSet>(ctx.r3.u32), At<IdSetNode>(ctx.r4.u32));
}

// IdSet::UpperBound
extern "C" GUEST_FUNC(sub_821481B0) {
  SBX_NETWORK_FALLBACK(sub_821481B0)
  ctx.r3.u64 = guest::AddressOf(net::UpperBound(At<IdSet>(ctx.r3.u32), Key(ctx.r4.u32)));
}

// PeerList::Allocate
extern "C" GUEST_FUNC(sub_82148208) {
  SBX_NETWORK_FALLBACK(sub_82148208)
  ctx.r3.u64 = net::AllocatePeers(g, ctx.r3.u32);
}

// IdSet::AllocateNodes
extern "C" GUEST_FUNC(sub_82148280) {
  SBX_NETWORK_FALLBACK(sub_82148280)
  ctx.r3.u64 = net::AllocateNodes(g, ctx.r3.u32);
}

// IdSet::EraseTree
extern "C" GUEST_FUNC(sub_821482F8) {
  SBX_NETWORK_FALLBACK(sub_821482F8)
  net::EraseTree(g, At<IdSet>(ctx.r3.u32), At<IdSetNode>(ctx.r4.u32));
}

// PeerList::Copy
extern "C" GUEST_FUNC(sub_82148358) {
  SBX_NETWORK_FALLBACK(sub_82148358)
  ctx.r3.u64 = net::CopyPeers(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// IdSet::Distance: r3 and r4 the iterators, r5 the count to add to.
extern "C" GUEST_FUNC(sub_821483B8) {
  SBX_NETWORK_FALLBACK(sub_821483B8)
  net::Distance(SetIterator(ctx.r3.u64), SetIterator(ctx.r4.u64), At<u32_be>(ctx.r5.u32));
}

// PeerIterator::Minus: r3 the result, r4 the iterator, r5 the count.
extern "C" GUEST_FUNC(sub_82148440) {
  SBX_NETWORK_FALLBACK(sub_82148440)
  const PeerIterator it = *At<PeerIterator>(ctx.r4.u32);
  Store(ctx.r3.u32, PeerIterator{it.list, At<NetPeer>(it.peer.address - ctx.r5.u32 * sizeof(NetPeer))});
}

// IdSet::Clear
extern "C" GUEST_FUNC(sub_82148498) {
  SBX_NETWORK_FALLBACK(sub_82148498)
  net::Clear(g, At<IdSet>(ctx.r3.u32));
}

// IdSet::UpperBoundIterator: r3 the result.
extern "C" GUEST_FUNC(sub_821484F0) {
  SBX_NETWORK_FALLBACK(sub_821484F0)
  IdSet* set = At<IdSet>(ctx.r4.u32);
  Store(ctx.r3.u32, IdSetIterator{set, net::UpperBound(set, Key(ctx.r5.u32))});
}

// IdSet::NewHead
extern "C" GUEST_FUNC(sub_82148550) {
  SBX_NETWORK_FALLBACK(sub_82148550)
  ctx.r3.u64 = guest::AddressOf(net::NewHead(g));
}

// PeerList::CopyBackward
extern "C" GUEST_FUNC(sub_821485B0) {
  SBX_NETWORK_FALLBACK(sub_821485B0)
  ctx.r3.u64 = net::CopyPeersBackward(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// Network::DropPeer
extern "C" GUEST_FUNC(sub_82148610) {
  SBX_NETWORK_FALLBACK(sub_82148610)
  net::DropPeer(g, ctx.r3.u32);
}

// Network::DropUnregistered
extern "C" GUEST_FUNC(sub_82148810) {
  SBX_NETWORK_FALLBACK(sub_82148810)
  net::DropUnregistered(g);
}

// Network::CountSlots
extern "C" GUEST_FUNC(sub_821489E8) {
  SBX_NETWORK_FALLBACK(sub_821489E8)
  net::CountSlots();
}

// Network::Heard: r3 the message, r4 its sender.
extern "C" GUEST_FUNC(sub_82148AD0) {
  SBX_NETWORK_FALLBACK(sub_82148AD0)
  net::Heard(g, ctx.r4.u32);
}

// Network::OnVoice
extern "C" GUEST_FUNC(sub_82148C00) {
  SBX_NETWORK_FALLBACK(sub_82148C00)
  net::OnVoice(g, At<NetMessage>(ctx.r3.u32));
}

// Network::OnRaceState
extern "C" GUEST_FUNC(sub_82148CD8) {
  SBX_NETWORK_FALLBACK(sub_82148CD8)
  net::OnRaceState(g, At<NetMessage>(ctx.r3.u32));
}

// Network::OnReady: r3 the message, r4 its sender.
extern "C" GUEST_FUNC(sub_82148E68) {
  SBX_NETWORK_FALLBACK(sub_82148E68)
  net::OnReady(g, ctx.r4.u32);
}

// Network::WriteAllStats
extern "C" GUEST_FUNC(sub_82148F78) {
  SBX_NETWORK_FALLBACK(sub_82148F78)
  ctx.r3.u64 = net::WriteAllStats(g) ? 1 : 0;
}

// PeerList::Back: the last record.
extern "C" GUEST_FUNC(sub_82149130) {
  SBX_NETWORK_FALLBACK(sub_82149130)
  ctx.r3.u64 = At<PeerList>(ctx.r3.u32)->last.address - uint32_t(sizeof(NetPeer));
}

// IdSet::LowerBoundIterator: r3 the result.
extern "C" GUEST_FUNC(sub_821491A0) {
  SBX_NETWORK_FALLBACK(sub_821491A0)
  IdSet* set = At<IdSet>(ctx.r4.u32);
  Store(ctx.r3.u32, IdSetIterator{set, net::LowerBound(set, Key(ctx.r5.u32))});
}

// IdSet::EqualRange: r3 the result (two iterators).
extern "C" GUEST_FUNC(sub_82149200) {
  SBX_NETWORK_FALLBACK(sub_82149200)
  IdSet* set = At<IdSet>(ctx.r4.u32);
  const uint64_t key = Key(ctx.r5.u32);
  const IdSetIterator lower = {set, net::LowerBound(set, key)};
  const IdSetIterator upper = {set, net::UpperBound(set, key)};
  Store(ctx.r3.u32 + 8, upper);
  Store(ctx.r3.u32, lower);
}

// IdSet::IdSet
extern "C" GUEST_FUNC(sub_82149268) {
  SBX_NETWORK_FALLBACK(sub_82149268)
  net::Construct(g, At<IdSet>(ctx.r3.u32));
}

// Network::Send
extern "C" GUEST_FUNC(sub_821492C0) {
  SBX_NETWORK_FALLBACK(sub_821492C0)
  net::Send(g, At<NetMessage>(ctx.r3.u32), ctx.r4.u32);
}

// Network::SendReliable
extern "C" GUEST_FUNC(sub_82149398) {
  SBX_NETWORK_FALLBACK(sub_82149398)
  net::SendReliable(g, At<NetMessage>(ctx.r3.u32), ctx.r4.u32);
}

// Network::SendMuteList
extern "C" GUEST_FUNC(sub_821494B8) {
  SBX_NETWORK_FALLBACK(sub_821494B8)
  net::SendMuteList(g);
}

// Network::PingPeer
extern "C" GUEST_FUNC(sub_821495A0) {
  SBX_NETWORK_FALLBACK(sub_821495A0)
  ctx.r3.u64 = net::PingPeer(g, At<NetPeer>(ctx.r3.u32));
}

// Network::SendKeepAlives
extern "C" GUEST_FUNC(sub_82149610) {
  SBX_NETWORK_FALLBACK(sub_82149610)
  net::SendKeepAlives(g);
}

// Network::SendVoice
extern "C" GUEST_FUNC(sub_821496F8) {
  SBX_NETWORK_FALLBACK(sub_821496F8)
  net::SendVoice(g);
}

// Network::SendStart
extern "C" GUEST_FUNC(sub_82149838) {
  SBX_NETWORK_FALLBACK(sub_82149838)
  net::SendStart(g);
}

// Network::SendReadyCheck
extern "C" GUEST_FUNC(sub_821498F8) {
  SBX_NETWORK_FALLBACK(sub_821498F8)
  net::SendReadyCheck(g);
}

// PeerList::Erase: r3 the result, r4 the list, r5 and r6 the iterators.
extern "C" GUEST_FUNC(sub_821499D8) {
  SBX_NETWORK_FALLBACK(sub_821499D8)
  const uint32_t out = ctx.r3.u32;
  const uint64_t first = ctx.r5.u64;
  net::ErasePeers(g, At<PeerList>(ctx.r4.u32), Low(first), Low(ctx.r6.u64));
  *At<game::u64_be>(out) = first;
  ctx.r3.u64 = out;
}

// PeerList::Fill: r4 the first, r5 the count, r6 the value.
extern "C" GUEST_FUNC(sub_82149A50) {
  SBX_NETWORK_FALLBACK(sub_82149A50)
  ctx.r3.u64 = net::FillPeers(g, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// Network::AddToSession
extern "C" GUEST_FUNC(sub_82149AB0) {
  SBX_NETWORK_FALLBACK(sub_82149AB0)
  net::AddToSession(g, At<NetPeer>(ctx.r3.u32));
}

// Network::OnJoinAnswer
extern "C" GUEST_FUNC(sub_8214A0A0) {
  SBX_NETWORK_FALLBACK(sub_8214A0A0)
  net::OnJoinAnswer(g, At<NetMessage>(ctx.r3.u32));
}

// Network::AcceptInvite
extern "C" GUEST_FUNC(sub_8214A290) {
  SBX_NETWORK_FALLBACK(sub_8214A290)
  net::AcceptInvite(g);
}

// Network::OnWin
extern "C" GUEST_FUNC(sub_8214A328) {
  SBX_NETWORK_FALLBACK(sub_8214A328)
  net::OnWin(g, At<NetMessage>(ctx.r3.u32));
}

// IdSet::Insert: r3 the result, r4 the set, r5 on the left, r6 the parent, r7 the key.
extern "C" GUEST_FUNC(sub_8214A510) {
  SBX_NETWORK_FALLBACK(sub_8214A510)
  const uint32_t out = ctx.r3.u32;
  Store(out, net::InsertNode(g, At<IdSet>(ctx.r4.u32), (ctx.r5.u32 & 0xFF) != 0,
                             At<IdSetNode>(ctx.r6.u32), Key(ctx.r7.u32)));
  ctx.r3.u64 = out;
}

// IdSet::Erase: r3 the result, r4 the set, r5 the iterator.
extern "C" GUEST_FUNC(sub_8214A750) {
  SBX_NETWORK_FALLBACK(sub_8214A750)
  const uint32_t out = ctx.r3.u32;
  Store(out, net::EraseNode(g, At<IdSet>(ctx.r4.u32), SetIterator(ctx.r5.u64)));
  ctx.r3.u64 = out;
}

// Network::OnSessionEvent
extern "C" GUEST_FUNC(sub_8214AB50) {
  SBX_NETWORK_FALLBACK(sub_8214AB50)
  net::OnSessionEvent(g, ctx.r3.u32);
}

// IdSet::InsertUnique: r3 the result (the iterator, then the added byte).
extern "C" GUEST_FUNC(sub_8214AF28) {
  SBX_NETWORK_FALLBACK(sub_8214AF28)
  const uint32_t out = ctx.r3.u32;
  const net::InsertResult result = net::InsertUnique(g, At<IdSet>(ctx.r4.u32), Key(ctx.r5.u32));
  // The pair as the game returns it: the iterator, then the added byte.
  struct Pair {
    IdSetIterator at;
    uint8_t added;
  };
  Pair* pair = At<Pair>(out);
  pair->added = result.added ? 1 : 0;
  pair->at = result.at;
  ctx.r3.u64 = out;
}

// IdSet::EraseRange: r3 the result, r4 the set, r5 and r6 the iterators.
extern "C" GUEST_FUNC(sub_8214B048) {
  SBX_NETWORK_FALLBACK(sub_8214B048)
  const uint32_t out = ctx.r3.u32;
  Store(out, net::EraseRange(g, At<IdSet>(ctx.r4.u32), SetIterator(ctx.r5.u64),
                             SetIterator(ctx.r6.u64)));
  ctx.r3.u64 = out;
}

// IdSet::~IdSet
extern "C" GUEST_FUNC(sub_8214B150) {
  SBX_NETWORK_FALLBACK(sub_8214B150)
  net::DestroySet(g, At<IdSet>(ctx.r3.u32));
}

// PeerList::InsertCopies: r4 the iterator, r5 the count, r6 the value.
extern "C" GUEST_FUNC(sub_8214B1C0) {
  SBX_NETWORK_FALLBACK(sub_8214B1C0)
  net::InsertPeers(g, At<PeerList>(ctx.r3.u32), Low(ctx.r4.u64), ctx.r5.u32, ctx.r6.u32);
}

// IdSet::EraseKey: the count erased.
extern "C" GUEST_FUNC(sub_8214B4D8) {
  SBX_NETWORK_FALLBACK(sub_8214B4D8)
  ctx.r3.u64 = net::EraseKey(g, At<IdSet>(ctx.r3.u32), Key(ctx.r4.u32));
}

// PeerList::Insert: r3 the result, r4 the list, r5 the iterator, r6 the value.
extern "C" GUEST_FUNC(sub_8214B540) {
  SBX_NETWORK_FALLBACK(sub_8214B540)
  const uint32_t out = ctx.r3.u32;
  Store(out, net::InsertPeer(g, At<PeerList>(ctx.r4.u32), Low(ctx.r5.u64), ctx.r6.u32));
  ctx.r3.u64 = out;
}

// Network::OnMuteList
extern "C" GUEST_FUNC(sub_8214B620) {
  SBX_NETWORK_FALLBACK(sub_8214B620)
  net::OnMuteList(g, At<NetMessage>(ctx.r3.u32));
}

// PeerList::PushBack
extern "C" GUEST_FUNC(sub_8214B710) {
  SBX_NETWORK_FALLBACK(sub_8214B710)
  net::PushBack(g, At<PeerList>(ctx.r3.u32), ctx.r4.u32);
}

// Network::OnJoinRequest: r3 the message, r4 its sender.
extern "C" GUEST_FUNC(sub_8214B7D8) {
  SBX_NETWORK_FALLBACK(sub_8214B7D8)
  net::OnJoinRequest(g, At<NetMessage>(ctx.r3.u32), ctx.r4.u32);
}

// Network::OnConsoleInfo
extern "C" GUEST_FUNC(sub_8214BD80) {
  SBX_NETWORK_FALLBACK(sub_8214BD80)
  net::OnConsoleInfo(g, At<NetMessage>(ctx.r3.u32));
}

// Network::Receive
extern "C" GUEST_FUNC(sub_8214BFC0) {
  SBX_NETWORK_FALLBACK(sub_8214BFC0)
  net::Receive(g);
}

// Network::SetUp
extern "C" GUEST_FUNC(sub_8214C7F8) {
  SBX_NETWORK_FALLBACK(sub_8214C7F8)
  net::SetUp(g, ctx.r3.u32);
}

// NetSession::NetSession
extern "C" GUEST_FUNC(sub_8214CC78) {
  SBX_NETWORK_FALLBACK(sub_8214CC78)
  net::ConstructSession(At<NetSession>(ctx.r3.u32));
}

// NetSession::Close
extern "C" GUEST_FUNC(sub_8214CCE8) {
  SBX_NETWORK_FALLBACK(sub_8214CCE8)
  net::CloseSession(g, At<NetSession>(ctx.r3.u32));
}

// NetSession::Create
extern "C" GUEST_FUNC(sub_8214CD38) {
  SBX_NETWORK_FALLBACK(sub_8214CD38)
  net::CreateSession(g, At<NetSession>(ctx.r3.u32), ctx.r4.u32);
}

// NetSession::Modify
extern "C" GUEST_FUNC(sub_8214CDE8) {
  SBX_NETWORK_FALLBACK(sub_8214CDE8)
  net::ModifySession(g, At<NetSession>(ctx.r3.u32), ctx.r4.u32);
}

// NetSession::InfoDiffers
extern "C" GUEST_FUNC(sub_8214CE88) {
  SBX_NETWORK_FALLBACK(sub_8214CE88)
  ctx.r3.u64 = net::InfoDiffers(At<NetSession>(ctx.r3.u32), At<uint8_t>(ctx.r4.u32)) ? 1 : 0;
}

// NetSession::JoinLocal
extern "C" GUEST_FUNC(sub_8214CEC0) {
  SBX_NETWORK_FALLBACK(sub_8214CEC0)
  net::JoinLocal(g, At<NetSession>(ctx.r3.u32), At<NetPeer>(ctx.r4.u32));
}

// NetSession::JoinRemote
extern "C" GUEST_FUNC(sub_8214CF78) {
  SBX_NETWORK_FALLBACK(sub_8214CF78)
  net::JoinRemote(g, At<NetSession>(ctx.r3.u32), At<NetPeer>(ctx.r4.u32));
}

// NetSession::LeaveLocal
extern "C" GUEST_FUNC(sub_8214D038) {
  SBX_NETWORK_FALLBACK(sub_8214D038)
  net::LeaveLocal(g, At<NetSession>(ctx.r3.u32), At<NetPeer>(ctx.r4.u32));
}

// NetSession::LeaveRemote
extern "C" GUEST_FUNC(sub_8214D198) {
  SBX_NETWORK_FALLBACK(sub_8214D198)
  net::LeaveRemote(g, At<NetSession>(ctx.r3.u32), At<NetPeer>(ctx.r4.u32));
}

// NetSession::Register
extern "C" GUEST_FUNC(sub_8214D2F0) {
  SBX_NETWORK_FALLBACK(sub_8214D2F0)
  net::Register(g, At<NetSession>(ctx.r3.u32));
}

// NetSession::SetStep
extern "C" GUEST_FUNC(sub_8214D3A0) {
  SBX_NETWORK_FALLBACK(sub_8214D3A0)
  net::SetSessionStep(g, At<NetSession>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// The session steps' completions.
#define SBX_NETWORK_FINISH(name, function)        \
  extern "C" GUEST_FUNC(name) {                   \
    SBX_NETWORK_FALLBACK(name)                    \
    net::function(g, At<NetSession>(ctx.r3.u32)); \
  }

SBX_NETWORK_FINISH(sub_8214D4D0, FinishModify)
SBX_NETWORK_FINISH(sub_8214D530, FinishCreate)
SBX_NETWORK_FINISH(sub_8214D590, FinishRegister)
SBX_NETWORK_FINISH(sub_8214D610, FinishStart)
SBX_NETWORK_FINISH(sub_8214D690, FinishEnd)
SBX_NETWORK_FINISH(sub_8214D710, FinishDelete)
SBX_NETWORK_FINISH(sub_8214D770, FinishCreateRanked)
SBX_NETWORK_FINISH(sub_8214D7D0, PollSession)

#undef SBX_NETWORK_FINISH

// SignIn::SetUp
extern "C" GUEST_FUNC(sub_8214D830) {
  SBX_NETWORK_FALLBACK(sub_8214D830)
  net::SetUpSignIn(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
}

// Network::CheckPrivilege
extern "C" GUEST_FUNC(sub_8214DC90) {
  SBX_NETWORK_FALLBACK(sub_8214DC90)
  ctx.r3.u64 = net::CheckPrivilege(g, ctx.r3.u32, ctx.r4.u32) ? 1 : 0;
}

// NetworkManager::NetworkManager: nine words cleared.
void game::network::ConstructNetworkManager(NetworkManager* manager) {
  *manager = NetworkManager{};
}

extern "C" GUEST_FUNC(sub_8214DCD0) {
  SBX_NETWORK_FALLBACK(sub_8214DCD0)
  net::ConstructNetworkManager(At<game::NetworkManager>(ctx.r3.u32));
}

// VoiceChat::Shutdown
extern "C" GUEST_FUNC(sub_8214DD00) {
  SBX_NETWORK_FALLBACK(sub_8214DD00)
  net::ShutDownVoice(g, At<VoiceChat>(ctx.r3.u32));
}

// Network::SetUpVoice
extern "C" GUEST_FUNC(sub_8214DD58) {
  SBX_NETWORK_FALLBACK(sub_8214DD58)
  net::SetUpVoice(g, At<VoiceChat>(ctx.r3.u32), At<game::LocalPlayers>(ctx.r4.u32));
}

// VoiceChat::UpdateUsers
extern "C" GUEST_FUNC(sub_8214DE80) {
  SBX_NETWORK_FALLBACK(sub_8214DE80)
  net::UpdateVoiceUsers(g, At<VoiceChat>(ctx.r3.u32));
}

// VoiceChat::CopyRegistered
extern "C" GUEST_FUNC(sub_8214DF80) {
  SBX_NETWORK_FALLBACK(sub_8214DF80)
  net::CopyRegistered(At<VoiceChat>(ctx.r3.u32), At<uint8_t>(ctx.r4.u32));
}

// VoiceChat::AddTalkers
extern "C" GUEST_FUNC(sub_8214DFA8) {
  SBX_NETWORK_FALLBACK(sub_8214DFA8)
  net::AddTalkers(g, At<VoiceChat>(ctx.r3.u32), At<NetPeer>(ctx.r4.u32));
}

// VoiceChat::RemoveTalkers
extern "C" GUEST_FUNC(sub_8214E090) {
  SBX_NETWORK_FALLBACK(sub_8214E090)
  net::RemoveTalkers(g, At<VoiceChat>(ctx.r3.u32), At<NetPeer>(ctx.r4.u32));
}

// VoiceChat::HasData
extern "C" GUEST_FUNC(sub_8214E0E8) {
  SBX_NETWORK_FALLBACK(sub_8214E0E8)
  ctx.r3.u64 = net::VoiceHasData(g, At<VoiceChat>(ctx.r3.u32)) ? 1 : 0;
}

// VoiceChat::TakeData
extern "C" GUEST_FUNC(sub_8214E1D8) {
  SBX_NETWORK_FALLBACK(sub_8214E1D8)
  ctx.r3.u64 = net::TakeVoiceData(g, At<VoiceChat>(ctx.r3.u32), At<uint8_t>(ctx.r4.u32), ctx.r5.u32);
}

// VoiceChat::SubmitData
extern "C" GUEST_FUNC(sub_8214E2B0) {
  SBX_NETWORK_FALLBACK(sub_8214E2B0)
  net::SubmitVoice(g, At<VoiceChat>(ctx.r3.u32), At<uint8_t>(ctx.r4.u32), ctx.r5.u32,
                   At<NetPeer>(ctx.r6.u32));
}

// IdSet::Find: r3 the result.
extern "C" GUEST_FUNC(sub_8214E338) {
  SBX_NETWORK_FALLBACK(sub_8214E338)
  const uint32_t out = ctx.r3.u32;
  Store(out, net::Find(At<IdSet>(ctx.r4.u32), Key(ctx.r5.u32)));
  ctx.r3.u64 = out;
}

// VoiceChat::IsMuted
extern "C" GUEST_FUNC(sub_8214E3D8) {
  SBX_NETWORK_FALLBACK(sub_8214E3D8)
  ctx.r3.u64 = net::IsMuted(At<game::LocalPlayers>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u64) ? 1 : 0;
}

// VoiceChat::BuildMuteList
extern "C" GUEST_FUNC(sub_8214E468) {
  SBX_NETWORK_FALLBACK(sub_8214E468)
  net::BuildMuteList(g, At<VoiceChat>(ctx.r3.u32), At<game::MuteListPayload>(ctx.r4.u32));
}

// VoiceChat::UpdatePriority
extern "C" GUEST_FUNC(sub_8214E5E8) {
  SBX_NETWORK_FALLBACK(sub_8214E5E8)
  net::UpdatePriority(g, At<VoiceChat>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u64);
}

// NetState::Set's original's work, for online/sockets.cpp's wrapper.
void game::network::ApplyNetState(Guest& g, int32_t state) { net::ChangeNetState(g, state); }

// Network::SearchSessions
extern "C" GUEST_FUNC(sub_82147550) {
  SBX_NETWORK_FALLBACK(sub_82147550)
  net::SearchSessions(g);
}

// PeerList::Clear: r3 the list.
extern "C" GUEST_FUNC(sub_82149B18) {
  SBX_NETWORK_FALLBACK(sub_82149B18)
  net::ClearPeers(g, At<PeerList>(ctx.r3.u32));
}

// VoiceChat::UnregisterAll: r3 the voice chat.
extern "C" GUEST_FUNC(sub_8214DE00) {
  SBX_NETWORK_FALLBACK(sub_8214DE00)
  net::UnregisterRemoteTalkers(g, At<VoiceChat>(ctx.r3.u32));
}
