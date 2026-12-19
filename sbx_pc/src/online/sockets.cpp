// The game's sockets as virtual sockets over the active link: a VDP datagram
// socket on port 1000 and a TCP stream socket on port 1006. Each send on a
// stream is one kStreamData, and one recv returns one of them. A peer the link
// loses resets its streams, so the game sees the disconnect it expects.
//
// The overrides are the game's one-line wrappers around the Xbox imports
// (sub_82442B88..sub_82442CB8): plain Winsock arguments in r3 on, the
// XNCALLER argument added inside. See docs/online.md.

#include "online/host_net.h"
#include "online/offline_answers.h"
#include "online/online.h"
#include "online/tick_sync.h"

#include "base/settings.h"
#include "guest.h"
#include "hooks/native_calls.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <deque>
#include <map>
#include <vector>

SBX_SETTING_BOOL(online_log_packets, false, "Logging", "Online", "Each online message.");

namespace sbx::online {

namespace {

constexpr uint32_t kInvalidSocket = 0xFFFFFFFF;
constexpr int32_t kSocketError = -1;
constexpr int32_t kWouldBlock = 10035;   // WSAEWOULDBLOCK
constexpr int32_t kNotSocket = 10038;    // WSAENOTSOCK
constexpr int32_t kInvalid = 10022;      // WSAEINVAL
constexpr int32_t kAddressInUse = 10048; // WSAEADDRINUSE
constexpr int32_t kConnectionReset = 10054;  // WSAECONNRESET
constexpr int32_t kNotConnected = 10057;     // WSAENOTCONN
constexpr int32_t kSockStream = 1;
constexpr int32_t kSockDatagram = 2;
constexpr uint32_t kFionread = 0x4004667F;
constexpr uint32_t kMaxFdSet = 64;
constexpr size_t kMaxQueue = 512;
constexpr uint16_t kFirstEphemeralPort = 49152;

struct Received {
  Address from = 0;
  uint16_t from_port = 0;
  std::vector<uint8_t> data;
};

struct VirtualSocket {
  bool stream = false;
  uint16_t port = 0;  // bound local port, 0 if not bound yet
  bool listening = false;
  bool connected = false;
  bool peer_closed = false;  // kStreamClose arrived: recv returns 0 when drained
  bool reset = false;        // the peer was lost
  Address peer = 0;
  uint16_t peer_port = 0;
  bool accepted = false;     // made by a listener for a joining peer
  std::deque<Received> queue;
  std::deque<uint32_t> accept_queue;
};

std::map<uint32_t, VirtualSocket> g_sockets;
uint32_t g_next_handle = 0x100;
uint16_t g_next_port = kFirstEphemeralPort;
int32_t g_last_error = 0;

VirtualSocket* Find(uint32_t handle) {
  const auto it = g_sockets.find(handle);
  return it == g_sockets.end() ? nullptr : &it->second;
}

bool IsLocal(Address a) { return a == kLoopback || a == GetLink().LocalAddress(); }

uint16_t EphemeralPort() {
  if (g_next_port < kFirstEphemeralPort) g_next_port = kFirstEphemeralPort;
  return g_next_port++;
}

// Messages are logged by their type byte at +2, after the u16 length. Type 12,
// the race state every tick, is only counted.
constexpr uint8_t kRaceStateType = 12;

const char* KindName(PacketKind kind) {
  switch (kind) {
    case PacketKind::kDatagram: return "datagram";
    case PacketKind::kStreamOpen: return "stream open";
    case PacketKind::kStreamData: return "stream";
    case PacketKind::kStreamClose: return "stream close";
    case PacketKind::kPeerLost: return "peer lost";
  }
  return "?";
}

void TracePacket(bool out, Address peer, const Packet& p, const char* note = "") {
  if (!SBX_GET(online_log_packets)) return;
  const bool has_type = p.data.size() >= 3;
  const uint8_t type = has_type ? p.data[2] : 0;
  if (has_type && type == kRaceStateType) {
    static int sent = 0, received = 0;
    static auto since = std::chrono::steady_clock::now();
    ++(out ? sent : received);
    const auto now = std::chrono::steady_clock::now();
    if (now - since >= std::chrono::seconds(5)) {
      Log("packets: race state {} sent, {} received in the last 5 s", sent, received);
      sent = received = 0;
      since = now;
    }
    return;
  }
  Log("packets: {} {} {} {}:{} -> :{}, {} bytes{}{}", out ? "out" : "in", KindName(p.kind),
      out ? "to" : "from", host::ToString(peer), p.from_port, p.to_port,
      p.data.size(), has_type ? std::format(", type {}", type) : std::string(), note);
}

// Loops back into our own sockets for this PC: the game sends to itself at 127.0.0.1.
void SendPacket(Address to, Packet packet) {
  TracePacket(true, to, packet, IsLocal(to) ? " (this PC)" : "");
  if (IsLocal(to)) {
    packet.from = kLoopback;
    DeliverPacket(packet);
    return;
  }
  GetLink().Send(to, packet);
}

// A guest sockaddr_in: family u16, port u16, address u32, big-endian.
void ReadSockaddr(uint8_t* base, uint32_t address, Address& ip, uint16_t& port) {
  port = guest::LoadU16(base, address + 2);
  ip = guest::LoadU32(base, address + 4);
}

void StoreSockaddr(uint8_t* base, uint32_t address, uint32_t length_address, Address ip,
                   uint16_t port) {
  if (!address) return;
  guest::StoreU16(base, address + 0, 2);  // AF_INET
  guest::StoreU16(base, address + 2, port);
  guest::StoreU32(base, address + 4, ip);
  for (uint32_t i = 8; i < 16; ++i) guest::StoreU8(base, address + i, 0);
  if (length_address) guest::StoreU32(base, length_address, 16);
}

void CopyToGuest(uint8_t* base, uint32_t address, const uint8_t* data, size_t size) {
  for (size_t i = 0; i < size; ++i) guest::StoreU8(base, address + uint32_t(i), data[i]);
}

std::vector<uint8_t> CopyFromGuest(uint8_t* base, uint32_t address, uint32_t size) {
  std::vector<uint8_t> data(size);
  for (uint32_t i = 0; i < size; ++i) data[i] = guest::LoadU8(base, address + i);
  return data;
}

// SOCKET_ERROR, with `error` for WSAGetLastError.
int32_t Fail(int32_t error) {
  g_last_error = error;
  return kSocketError;
}

bool Readable(const VirtualSocket& s) {
  if (s.listening) return !s.accept_queue.empty();
  return !s.queue.empty() || s.peer_closed || s.reset;
}

bool Writable(const VirtualSocket& s) { return !s.stream || (s.connected && !s.reset); }

}  // namespace

void DeliverPacket(const Packet& packet) {
  if (!IsLocal(packet.from)) TracePacket(false, packet.from, packet);
  switch (packet.kind) {
    case PacketKind::kDatagram:
      for (auto& [handle, s] : g_sockets) {
        if (!s.stream && s.port == packet.to_port) {
          if (s.queue.size() < kMaxQueue) {
            s.queue.push_back({packet.from, packet.from_port, packet.data});
          }
          return;
        }
      }
      return;

    case PacketKind::kStreamOpen: {
      // A new connection from the same peer and ports replaces any older one:
      // the game reuses port 1006 on both ends, so a connection left from an
      // earlier lobby would otherwise take the new one's data.
      for (auto& [handle, old] : g_sockets) {
        if (old.stream && !old.listening && old.port == packet.to_port &&
            old.peer_port == packet.from_port && old.peer == packet.from && !old.reset) {
          old.reset = true;
          Log("stream from {} replaced by a new one", host::ToString(packet.from));
        }
      }
      for (auto& [handle, listener] : g_sockets) {
        if (!listener.stream || !listener.listening || listener.port != packet.to_port) continue;
        VirtualSocket joined;
        joined.stream = true;
        joined.port = packet.to_port;
        joined.connected = true;
        joined.accepted = true;
        joined.peer = packet.from;
        joined.peer_port = packet.from_port;
        const uint32_t joined_handle = g_next_handle++;
        listener.accept_queue.push_back(joined_handle);
        g_sockets.emplace(joined_handle, std::move(joined));
        Log("stream from {}:{} on port {}", host::ToString(packet.from), packet.from_port,
            packet.to_port);
        return;
      }
      // Nobody listening: refuse, so the other side's stream resets.
      Packet refuse;
      refuse.kind = PacketKind::kStreamClose;
      refuse.from_port = packet.to_port;
      refuse.to_port = packet.from_port;
      SendPacket(packet.from, std::move(refuse));
      return;
    }

    case PacketKind::kStreamData:
    case PacketKind::kStreamClose: {
      // The newest live connection with these ports (handles only grow).
      VirtualSocket* target = nullptr;
      for (auto& [handle, s] : g_sockets) {
        if (!s.stream || s.listening || !s.connected || s.reset || s.peer_closed ||
            s.port != packet.to_port || s.peer_port != packet.from_port ||
            !(s.peer == packet.from || (IsLocal(s.peer) && IsLocal(packet.from)))) {
          continue;
        }
        target = &s;
      }
      if (!target) {
        if (packet.kind == PacketKind::kStreamData) {
          Log("stream data from {} for no open connection (port {})",
              host::ToString(packet.from), packet.to_port);
        }
        return;
      }
      if (packet.kind == PacketKind::kStreamClose) {
        target->peer_closed = true;
        Log("stream from {} closed", host::ToString(packet.from));
      } else if (target->queue.size() < kMaxQueue) {
        target->queue.push_back({packet.from, packet.from_port, packet.data});
      }
      return;
    }

    case PacketKind::kPeerLost:
      for (auto& [handle, s] : g_sockets) {
        if (s.stream && s.peer == packet.from) s.reset = true;
      }
      return;
  }
}

int AcceptedStreamCount() {
  int count = 0;
  for (const auto& [handle, s] : g_sockets) {
    if (s.accepted && !s.reset && !s.peer_closed) ++count;
  }
  return count;
}

}  // namespace sbx::online

using namespace sbx::online;

// Runs `answer` with the online lock held and the link pumped; with online
// off, the system's `offline` answer (offline_answers.h) with
// --sbx_system_offline, else the recompiled original.
#define SBX_ONLINE_SOCKET_CALL_OFFLINE(name, answer, offline) \
  extern "C" REX_FUNC(name) {                                 \
    REX_FUNC_PROLOGUE();                                      \
    if (!Enabled()) {                                         \
      if (!SBX_GET(sbx_system_offline)) {                     \
        __imp__##name(ctx, base);                             \
        return;                                               \
      }                                                       \
      guest::Guest g(ctx, base);                              \
      ctx.r3.u64 = offline(g);                                \
      return;                                                 \
    }                                                         \
    std::lock_guard hold(Lock());                             \
    Pump();                                                   \
    ctx.r3.s64 = int64_t(answer(ctx, base));                  \
  }

namespace {

// socket(af, type, protocol)
int64_t Socket(PPCContext& ctx, uint8_t*) {
  const int32_t type = ctx.r4.s32;
  if (type != kSockStream && type != kSockDatagram) return int64_t(int32_t(kInvalidSocket));
  VirtualSocket s;
  s.stream = type == kSockStream;
  const uint32_t handle = g_next_handle++;
  if (SBX_GET(online_log_packets)) {
    Log("socket {}: {}", handle, type == kSockStream ? "stream" : "datagram");
  }
  g_sockets.emplace(handle, std::move(s));
  return handle;
}

// closesocket(s)
int64_t CloseSocket(PPCContext& ctx, uint8_t*) {
  VirtualSocket* s = Find(ctx.r3.u32);
  if (!s) return Fail(kNotSocket);
  if (s->stream && s->connected && !s->reset && !s->peer_closed) {
    Packet close;
    close.kind = PacketKind::kStreamClose;
    close.from_port = s->port;
    close.to_port = s->peer_port;
    SendPacket(s->peer, std::move(close));
  }
  if (SBX_GET(online_log_packets)) {
    Log("socket {} closed ({} on port {}{})", ctx.r3.u32, s->stream ? "stream" : "datagram",
        s->port, s->listening ? ", listening" : s->accepted ? ", accepted" : "");
  }
  g_sockets.erase(ctx.r3.u32);
  return 0;
}

// ioctlsocket(s, cmd, argp)
int64_t IoctlSocket(PPCContext& ctx, uint8_t* base) {
  VirtualSocket* s = Find(ctx.r3.u32);
  if (!s) return Fail(kNotSocket);
  if (ctx.r4.u32 == kFionread && ctx.r5.u32) {
    guest::StoreU32(base, ctx.r5.u32, s->queue.empty() ? 0 : uint32_t(s->queue.front().data.size()));
  }
  // FIONBIO (0x8004667E): our sockets never block.
  return 0;
}

// bind(s, name, namelen)
int64_t Bind(PPCContext& ctx, uint8_t* base) {
  VirtualSocket* s = Find(ctx.r3.u32);
  if (!s) return Fail(kNotSocket);
  Address ip;
  uint16_t port;
  ReadSockaddr(base, ctx.r4.u32, ip, port);
  if (port == 0) port = EphemeralPort();
  for (const auto& [handle, other] : g_sockets) {
    if (&other != s && other.stream == s->stream && other.port == port && !other.accepted) {
      if (SBX_GET(online_log_packets)) {
        Log("socket {}: port {} is in use by socket {}", ctx.r3.u32, port, handle);
      }
      return Fail(kAddressInUse);
    }
  }
  s->port = port;
  if (SBX_GET(online_log_packets)) Log("socket {} bound to port {}", ctx.r3.u32, port);
  return 0;
}

// connect(s, name, namelen)
int64_t Connect(PPCContext& ctx, uint8_t* base) {
  VirtualSocket* s = Find(ctx.r3.u32);
  if (!s) return Fail(kNotSocket);
  if (!s->stream) return Fail(kInvalid);
  ReadSockaddr(base, ctx.r4.u32, s->peer, s->peer_port);
  if (s->port == 0) s->port = EphemeralPort();
  s->connected = true;
  s->peer_closed = s->reset = false;
  s->queue.clear();
  Log("connecting stream to {}:{}", host::ToString(s->peer), s->peer_port);
  Packet open;
  open.kind = PacketKind::kStreamOpen;
  open.from_port = s->port;
  open.to_port = s->peer_port;
  SendPacket(s->peer, std::move(open));
  return 0;
}

// listen(s, backlog)
int64_t Listen(PPCContext& ctx, uint8_t*) {
  VirtualSocket* s = Find(ctx.r3.u32);
  if (!s) return Fail(kNotSocket);
  if (!s->stream || s->port == 0) return Fail(kInvalid);
  s->listening = true;
  return 0;
}

// accept(s, addr, addrlen)
int64_t Accept(PPCContext& ctx, uint8_t* base) {
  VirtualSocket* s = Find(ctx.r3.u32);
  if (!s) return int64_t(int32_t(Fail(kNotSocket)));
  if (!s->listening) return Fail(kInvalid);
  if (s->accept_queue.empty()) return Fail(kWouldBlock);
  const uint32_t handle = s->accept_queue.front();
  s->accept_queue.pop_front();
  const VirtualSocket* joined = Find(handle);
  if (!joined) return Fail(kWouldBlock);
  StoreSockaddr(base, ctx.r4.u32, ctx.r5.u32, joined->peer, joined->peer_port);
  return handle;
}

// Rewrites a guest fd_set (u32 count, u32 handles[64]) to the ready ones.
int FilterFdSet(uint8_t* base, uint32_t set, bool (*ready)(const VirtualSocket&)) {
  if (!set) return 0;
  const uint32_t count = std::min(guest::LoadU32(base, set), kMaxFdSet);
  uint32_t kept = 0;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t handle = guest::LoadU32(base, set + 4 + i * 4);
    const VirtualSocket* s = Find(handle);
    if (s && ready(*s)) guest::StoreU32(base, set + 4 + kept++ * 4, handle);
  }
  guest::StoreU32(base, set, kept);
  return int(kept);
}

// select(nfds, readfds, writefds, exceptfds, timeout). Never waits: the
// game polls it each frame with a zero timeout.
int64_t Select(PPCContext& ctx, uint8_t* base) {
  int ready = FilterFdSet(base, ctx.r4.u32, Readable);
  ready += FilterFdSet(base, ctx.r5.u32, Writable);
  ready += FilterFdSet(base, ctx.r6.u32, [](const VirtualSocket& s) { return s.reset; });
  return ready;
}

// recvfrom(s, buf, len, flags, from, fromlen)
int64_t RecvFrom(PPCContext& ctx, uint8_t* base) {
  VirtualSocket* s = Find(ctx.r3.u32);
  if (!s) return Fail(kNotSocket);
  if (s->stream && s->reset) return Fail(kConnectionReset);
  if (s->queue.empty()) {
    if (s->stream && s->peer_closed) return 0;
    return Fail(kWouldBlock);
  }
  Received& front = s->queue.front();
  const uint32_t room = ctx.r5.u32;
  const size_t size = std::min<size_t>(front.data.size(), room);
  CopyToGuest(base, ctx.r4.u32, front.data.data(), size);
  StoreSockaddr(base, ctx.r7.u32, ctx.r8.u32, front.from, front.from_port);
  if (!s->stream) TickSync_OnReceived(base, front.data.data(), size);
  if (s->stream && size < front.data.size()) {
    front.data.erase(front.data.begin(), front.data.begin() + size);  // rest on the next recv
  } else {
    s->queue.pop_front();  // a datagram too big for the buffer is cut, as Winsock does
  }
  return int64_t(size);
}

// sendto(s, buf, len, flags, to, tolen)
int64_t SendTo(PPCContext& ctx, uint8_t* base) {
  VirtualSocket* s = Find(ctx.r3.u32);
  if (!s) return Fail(kNotSocket);
  Packet packet;
  packet.data = CopyFromGuest(base, ctx.r4.u32, ctx.r5.u32);
  Address to;
  if (s->stream) {
    if (s->reset) return Fail(kConnectionReset);
    if (!s->connected) return Fail(kNotConnected);
    packet.kind = PacketKind::kStreamData;
    packet.to_port = s->peer_port;
    to = s->peer;
  } else {
    if (!ctx.r7.u32) return Fail(kNotConnected);
    ReadSockaddr(base, ctx.r7.u32, to, packet.to_port);
    if (s->port == 0) s->port = EphemeralPort();
    packet.kind = PacketKind::kDatagram;
  }
  packet.from_port = s->port;
  SendPacket(to, std::move(packet));
  return int64_t(ctx.r5.u32);
}

// __WSAFDIsSet(s, set)
int64_t FdIsSet(PPCContext& ctx, uint8_t* base) {
  const uint32_t set = ctx.r4.u32;
  if (!set) return 0;
  const uint32_t count = std::min(guest::LoadU32(base, set), kMaxFdSet);
  for (uint32_t i = 0; i < count; ++i) {
    if (guest::LoadU32(base, set + 4 + i * 4) == ctx.r3.u32) return 1;
  }
  return 0;
}

// XNetXnAddrToInAddr(xnaddr, xnkid, in_addr*): a peer's address is its XNADDR's ina.
int64_t XnAddrToInAddr(PPCContext& ctx, uint8_t* base) {
  if (!ctx.r3.u32 || !ctx.r5.u32) return 0x80070057;  // E_INVALIDARG
  guest::StoreU32(base, ctx.r5.u32, guest::LoadU32(base, ctx.r3.u32));
  return 0;
}

// XNetXnAddrToMachineId(xnaddr, u64*)
int64_t XnAddrToMachineId(PPCContext& ctx, uint8_t* base) {
  if (!ctx.r3.u32 || !ctx.r4.u32) return 0x80070057;
  const uint32_t ip = guest::LoadU32(base, ctx.r3.u32);
  guest::StoreU32(base, ctx.r4.u32, 0xFA000000);
  guest::StoreU32(base, ctx.r4.u32 + 4, ip);
  return 0;
}

// XNetGetTitleXnAddr(xnaddr): with the status bits a signed-in Xbox reports.
int64_t GetTitleXnAddr(PPCContext& ctx, uint8_t* base) {
  if (ctx.r3.u32) StoreXnAddr(base, ctx.r3.u32, GetLink().LocalAddress());
  // ETHERNET | STATIC | GATEWAY | DNS | ONLINE
  return 0x02 | 0x04 | 0x20 | 0x40 | 0x80;
}

int64_t GetLastError(PPCContext&, uint8_t*) { return g_last_error; }

// The system's answers with online off.
uint32_t OfflineFdIsSet(guest::Guest& g) {
  return offline::SocketSetHas(g.ctx.r3.u32, guest::At<offline::SocketSet>(g.ctx.r4.u32));
}
uint32_t OfflineXnAddrToInAddr(guest::Guest&) { return offline::NetworkAddressToIp(); }
uint32_t OfflineXnAddrToMachineId(guest::Guest&) { return offline::NetworkAddressToMachineId(); }
uint32_t OfflineGetTitleXnAddr(guest::Guest& g) {
  return offline::GetTitleNetworkAddress(guest::At<offline::NetworkAddress>(g.ctx.r3.u32));
}
uint32_t OfflineGetLastError(guest::Guest& g) { return offline::SocketError(g); }

// The game's own sockets with online off: plain sockets of this PC.
uint32_t OfflineSocket(guest::Guest& g) {
  return offline::OpenSocket(g, g.ctx.r3.u32, g.ctx.r4.u32, g.ctx.r5.u32);
}
uint32_t OfflineCloseSocket(guest::Guest& g) { return offline::CloseSocket(g, g.ctx.r3.u32); }
uint32_t OfflineIoctlSocket(guest::Guest& g) {
  return offline::ControlSocket(g, g.ctx.r3.u32, g.ctx.r4.u32, guest::At<uint8_t>(g.ctx.r5.u32));
}
uint32_t OfflineBind(guest::Guest& g) {
  return offline::BindSocket(g, g.ctx.r3.u32, guest::At<offline::SocketAddress>(g.ctx.r4.u32),
                             g.ctx.r5.u32);
}
uint32_t OfflineConnect(guest::Guest& g) {
  return offline::ConnectSocket(g, g.ctx.r3.u32, guest::At<offline::SocketAddress>(g.ctx.r4.u32),
                                g.ctx.r5.u32);
}
uint32_t OfflineListen(guest::Guest& g) {
  return offline::ListenSocket(g, g.ctx.r3.u32, g.ctx.r4.s32);
}
uint32_t OfflineAccept(guest::Guest& g) {
  return offline::AcceptSocket(g, g.ctx.r3.u32, guest::At<offline::SocketAddress>(g.ctx.r4.u32),
                               guest::At<guest::u32_be>(g.ctx.r5.u32));
}
// select returns a signed count (sign-extended into r3).
int32_t OfflineSelect(guest::Guest& g) {
  return offline::SelectSockets(g.ctx.r3.s32, guest::At<offline::SocketSet>(g.ctx.r4.u32),
                                guest::At<offline::SocketSet>(g.ctx.r5.u32),
                                guest::At<offline::SocketSet>(g.ctx.r6.u32),
                                guest::At<guest::i32_be>(g.ctx.r7.u32));
}
uint32_t OfflineRecvFrom(guest::Guest& g) {
  return offline::ReceiveFrom(g, g.ctx.r3.u32, guest::At<uint8_t>(g.ctx.r4.u32), g.ctx.r5.u32,
                              g.ctx.r6.u32, guest::At<offline::SocketAddress>(g.ctx.r7.u32),
                              guest::At<guest::u32_be>(g.ctx.r8.u32));
}
uint32_t OfflineSendTo(guest::Guest& g) {
  return offline::SendTo(g, g.ctx.r3.u32, guest::At<uint8_t>(g.ctx.r4.u32), g.ctx.r5.u32,
                         g.ctx.r6.u32, guest::At<offline::SocketAddress>(g.ctx.r7.u32),
                         g.ctx.r8.u32);
}

}  // namespace

SBX_ONLINE_SOCKET_CALL_OFFLINE(sub_82442B88, Socket, OfflineSocket)
SBX_ONLINE_SOCKET_CALL_OFFLINE(sub_82442BA0, CloseSocket, OfflineCloseSocket)
SBX_ONLINE_SOCKET_CALL_OFFLINE(sub_82442BB0, IoctlSocket, OfflineIoctlSocket)
SBX_ONLINE_SOCKET_CALL_OFFLINE(sub_82442BC8, Bind, OfflineBind)
SBX_ONLINE_SOCKET_CALL_OFFLINE(sub_82442BE0, Connect, OfflineConnect)
SBX_ONLINE_SOCKET_CALL_OFFLINE(sub_82442BF8, Listen, OfflineListen)
SBX_ONLINE_SOCKET_CALL_OFFLINE(sub_82442C08, Accept, OfflineAccept)
SBX_ONLINE_SOCKET_CALL_OFFLINE(sub_82442C20, Select, OfflineSelect)
SBX_ONLINE_SOCKET_CALL_OFFLINE(sub_82442C40, RecvFrom, OfflineRecvFrom)
SBX_ONLINE_SOCKET_CALL_OFFLINE(sub_82442C60, SendTo, OfflineSendTo)
SBX_ONLINE_SOCKET_CALL_OFFLINE(sub_82442C80, GetLastError, OfflineGetLastError)
SBX_ONLINE_SOCKET_CALL_OFFLINE(sub_82442C88, FdIsSet, OfflineFdIsSet)
SBX_ONLINE_SOCKET_CALL_OFFLINE(sub_82442C90, XnAddrToInAddr, OfflineXnAddrToInAddr)
SBX_ONLINE_SOCKET_CALL_OFFLINE(sub_82442CA8, XnAddrToMachineId, OfflineXnAddrToMachineId)
SBX_ONLINE_SOCKET_CALL_OFFLINE(sub_82442CB8, GetTitleXnAddr, OfflineGetTitleXnAddr)

// NetState::Set (sub_82149B80): lobby, connecting, race start 4102 from a
// type 4 message... The menu page is the first word of the object at
// [0x8280F168]. The state's own work is game/network.cpp's.
extern "C" REX_FUNC(sub_82149B80) {
  REX_FUNC_PROLOGUE();
  if (!Enabled()) {
    hooks::NativeNetwork_SetState(ctx, base);
    return;
  }
  constexpr uint32_t kNetState = 0x826B6574;
  constexpr uint32_t kMenu = 0x8280F168;
  const uint32_t before = guest::LoadU32(base, kNetState);
  const uint32_t wanted = ctx.r3.u32;
  const uint32_t caller = uint32_t(ctx.lr);
  hooks::NativeNetwork_SetState(ctx, base);
  const uint32_t after = guest::LoadU32(base, kNetState);
  std::lock_guard hold(Lock());
  OnNetState(after);
  if (SBX_GET(online_log_packets)) {
    const uint32_t menu = guest::LoadU32(base, kMenu);
    const uint32_t page = menu ? guest::LoadU32(base, menu) : 0;
    const uint32_t previous = menu ? guest::LoadU32(base, menu + 8) : 0;
    Log("net state {} -> {} (asked {}, from {:08X}, menu page {}, was {})", before, after,
        wanted, caller, page, previous);
  }
}
