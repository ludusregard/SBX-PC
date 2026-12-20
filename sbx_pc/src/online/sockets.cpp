// The game's sockets as virtual sockets over the active link: a VDP datagram
// socket on port 1000 and a TCP stream socket on port 1006. Each send on a
// stream is one kStreamData, and one recv returns one of them. A peer the link
// loses resets its streams, so the game sees the disconnect it expects.
//
// The overrides are the game's one-line wrappers around the Xbox imports
// (sub_82442B88..sub_82442CB8): plain Winsock arguments in r3 on, the
// XNCALLER argument added inside. See docs/online.md.

#include "online/sockets.h"

#include "online/host_net.h"
#include "online/offline_answers.h"
#include "online/online.h"
#include "online/tick_sync.h"

#include "base/settings.h"
#include "game/network.h"
#include "guest.h"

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
// off, the system's `offline` answer (offline_answers.h). The answer is the
// call's r3 word: a failure's -1 sign-extended, as the game's wrappers left it.
template <typename Answer, typename Offline>
int64_t SocketCall(Answer answer, Offline offline) {
  if (!Enabled()) {
    return offline();
  }
  std::lock_guard hold(Lock());
  Pump();
  return answer();
}

namespace {

using guest::At;

// socket(af, type, protocol)
int64_t Socket(int32_t type) {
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
int64_t CloseSocket(uint32_t socket) {
  VirtualSocket* s = Find(socket);
  if (!s) return Fail(kNotSocket);
  if (s->stream && s->connected && !s->reset && !s->peer_closed) {
    Packet close;
    close.kind = PacketKind::kStreamClose;
    close.from_port = s->port;
    close.to_port = s->peer_port;
    SendPacket(s->peer, std::move(close));
  }
  if (SBX_GET(online_log_packets)) {
    Log("socket {} closed ({} on port {}{})", socket, s->stream ? "stream" : "datagram",
        s->port, s->listening ? ", listening" : s->accepted ? ", accepted" : "");
  }
  g_sockets.erase(socket);
  return 0;
}

// ioctlsocket(s, cmd, argp)
int64_t IoctlSocket(uint8_t* base, uint32_t socket, uint32_t command, uint32_t argument) {
  VirtualSocket* s = Find(socket);
  if (!s) return Fail(kNotSocket);
  if (command == kFionread && argument) {
    guest::StoreU32(base, argument, s->queue.empty() ? 0 : uint32_t(s->queue.front().data.size()));
  }
  // FIONBIO (0x8004667E): our sockets never block.
  return 0;
}

// bind(s, name, namelen)
int64_t Bind(uint8_t* base, uint32_t socket, uint32_t address) {
  VirtualSocket* s = Find(socket);
  if (!s) return Fail(kNotSocket);
  Address ip;
  uint16_t port;
  ReadSockaddr(base, address, ip, port);
  if (port == 0) port = EphemeralPort();
  for (const auto& [handle, other] : g_sockets) {
    if (&other != s && other.stream == s->stream && other.port == port && !other.accepted) {
      if (SBX_GET(online_log_packets)) {
        Log("socket {}: port {} is in use by socket {}", socket, port, handle);
      }
      return Fail(kAddressInUse);
    }
  }
  s->port = port;
  if (SBX_GET(online_log_packets)) Log("socket {} bound to port {}", socket, port);
  return 0;
}

// connect(s, name, namelen)
int64_t Connect(uint8_t* base, uint32_t socket, uint32_t address) {
  VirtualSocket* s = Find(socket);
  if (!s) return Fail(kNotSocket);
  if (!s->stream) return Fail(kInvalid);
  ReadSockaddr(base, address, s->peer, s->peer_port);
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
int64_t Listen(uint32_t socket) {
  VirtualSocket* s = Find(socket);
  if (!s) return Fail(kNotSocket);
  if (!s->stream || s->port == 0) return Fail(kInvalid);
  s->listening = true;
  return 0;
}

// accept(s, addr, addrlen)
int64_t Accept(uint8_t* base, uint32_t socket, uint32_t address, uint32_t length) {
  VirtualSocket* s = Find(socket);
  if (!s) return int64_t(int32_t(Fail(kNotSocket)));
  if (!s->listening) return Fail(kInvalid);
  if (s->accept_queue.empty()) return Fail(kWouldBlock);
  const uint32_t handle = s->accept_queue.front();
  s->accept_queue.pop_front();
  const VirtualSocket* joined = Find(handle);
  if (!joined) return Fail(kWouldBlock);
  StoreSockaddr(base, address, length, joined->peer, joined->peer_port);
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
int64_t Select(uint8_t* base, uint32_t read, uint32_t write, uint32_t except) {
  int ready = FilterFdSet(base, read, Readable);
  ready += FilterFdSet(base, write, Writable);
  ready += FilterFdSet(base, except, [](const VirtualSocket& s) { return s.reset; });
  return ready;
}

// recvfrom(s, buf, len, flags, from, fromlen)
int64_t RecvFrom(uint8_t* base, uint32_t socket, uint32_t buffer, uint32_t room, uint32_t from,
                 uint32_t from_length) {
  VirtualSocket* s = Find(socket);
  if (!s) return Fail(kNotSocket);
  if (s->stream && s->reset) return Fail(kConnectionReset);
  if (s->queue.empty()) {
    if (s->stream && s->peer_closed) return 0;
    return Fail(kWouldBlock);
  }
  Received& front = s->queue.front();
  const size_t size = std::min<size_t>(front.data.size(), room);
  CopyToGuest(base, buffer, front.data.data(), size);
  StoreSockaddr(base, from, from_length, front.from, front.from_port);
  if (!s->stream) TickSync_OnReceived(base, front.data.data(), size);
  if (s->stream && size < front.data.size()) {
    front.data.erase(front.data.begin(), front.data.begin() + size);  // rest on the next recv
  } else {
    s->queue.pop_front();  // a datagram too big for the buffer is cut, as Winsock does
  }
  return int64_t(size);
}

// sendto(s, buf, len, flags, to, tolen)
int64_t SendTo(uint8_t* base, uint32_t socket, uint32_t buffer, uint32_t length, uint32_t to_address) {
  VirtualSocket* s = Find(socket);
  if (!s) return Fail(kNotSocket);
  Packet packet;
  packet.data = CopyFromGuest(base, buffer, length);
  Address to;
  if (s->stream) {
    if (s->reset) return Fail(kConnectionReset);
    if (!s->connected) return Fail(kNotConnected);
    packet.kind = PacketKind::kStreamData;
    packet.to_port = s->peer_port;
    to = s->peer;
  } else {
    if (!to_address) return Fail(kNotConnected);
    ReadSockaddr(base, to_address, to, packet.to_port);
    if (s->port == 0) s->port = EphemeralPort();
    packet.kind = PacketKind::kDatagram;
  }
  packet.from_port = s->port;
  SendPacket(to, std::move(packet));
  return int64_t(length);
}

// __WSAFDIsSet(s, set)
int64_t FdIsSet(uint8_t* base, uint32_t socket, uint32_t set) {
  if (!set) return 0;
  const uint32_t count = std::min(guest::LoadU32(base, set), kMaxFdSet);
  for (uint32_t i = 0; i < count; ++i) {
    if (guest::LoadU32(base, set + 4 + i * 4) == socket) return 1;
  }
  return 0;
}

// XNetXnAddrToInAddr(xnaddr, xnkid, in_addr*): a peer's address is its XNADDR's ina.
int64_t XnAddrToInAddr(uint8_t* base, uint32_t xnaddr, uint32_t in_addr) {
  if (!xnaddr || !in_addr) return 0x80070057;  // E_INVALIDARG
  guest::StoreU32(base, in_addr, guest::LoadU32(base, xnaddr));
  return 0;
}

// XNetXnAddrToMachineId(xnaddr, u64*)
int64_t XnAddrToMachineId(uint8_t* base, uint32_t xnaddr, uint32_t machine_id) {
  if (!xnaddr || !machine_id) return 0x80070057;
  const uint32_t ip = guest::LoadU32(base, xnaddr);
  guest::StoreU32(base, machine_id, 0xFA000000);
  guest::StoreU32(base, machine_id + 4, ip);
  return 0;
}

// XNetGetTitleXnAddr(xnaddr): with the status bits a signed-in Xbox reports.
int64_t GetTitleXnAddr(uint8_t* base, uint32_t xnaddr) {
  if (xnaddr) StoreXnAddr(base, xnaddr, GetLink().LocalAddress());
  // ETHERNET | STATIC | GATEWAY | DNS | ONLINE
  return 0x02 | 0x04 | 0x20 | 0x40 | 0x80;
}

// The calls' answers as r3 words, online or offline.

int64_t SocketWord(guest::Guest& g, uint32_t family, uint32_t type, uint32_t protocol) {
  return SocketCall([&] { return Socket(int32_t(type)); },
                    [&] { return int64_t(offline::OpenSocket(g, family, type, protocol)); });
}

int64_t CloseSocketWord(guest::Guest& g, uint32_t socket) {
  return SocketCall([&] { return CloseSocket(socket); },
                    [&] { return int64_t(offline::CloseSocket(g, socket)); });
}

int64_t IoctlSocketWord(guest::Guest& g, uint32_t socket, uint32_t command, uint32_t argument) {
  return SocketCall([&] { return IoctlSocket(g.base, socket, command, argument); }, [&] {
    return int64_t(offline::ControlSocket(g, socket, command, At<uint8_t>(argument)));
  });
}

int64_t BindWord(guest::Guest& g, uint32_t socket, uint32_t address, uint32_t length) {
  return SocketCall([&] { return Bind(g.base, socket, address); }, [&] {
    return int64_t(offline::BindSocket(g, socket, At<offline::SocketAddress>(address), length));
  });
}

int64_t ConnectWord(guest::Guest& g, uint32_t socket, uint32_t address, uint32_t length) {
  return SocketCall([&] { return Connect(g.base, socket, address); }, [&] {
    return int64_t(offline::ConnectSocket(g, socket, At<offline::SocketAddress>(address), length));
  });
}

int64_t ListenWord(guest::Guest& g, uint32_t socket, uint32_t backlog) {
  return SocketCall([&] { return Listen(socket); },
                    [&] { return int64_t(offline::ListenSocket(g, socket, int32_t(backlog))); });
}

int64_t AcceptWord(guest::Guest& g, uint32_t socket, uint32_t address, uint32_t length) {
  return SocketCall([&] { return Accept(g.base, socket, address, length); }, [&] {
    return int64_t(offline::AcceptSocket(g, socket, At<offline::SocketAddress>(address),
                                         At<guest::u32_be>(length)));
  });
}

// select's offline count is signed (sign-extended into r3).
int64_t SelectWord(guest::Guest& g, uint32_t count, uint32_t read, uint32_t write,
                   uint32_t except, uint32_t timeout) {
  return SocketCall([&] { return Select(g.base, read, write, except); }, [&] {
    return int64_t(offline::SelectSockets(int32_t(count), At<offline::SocketSet>(read),
                                          At<offline::SocketSet>(write),
                                          At<offline::SocketSet>(except),
                                          At<guest::i32_be>(timeout)));
  });
}

int64_t RecvFromWord(guest::Guest& g, uint32_t socket, uint32_t buffer, uint32_t length,
                     uint32_t flags, uint32_t from, uint32_t from_length) {
  return SocketCall([&] { return RecvFrom(g.base, socket, buffer, length, from, from_length); },
                    [&] {
                      return int64_t(offline::ReceiveFrom(
                          g, socket, At<uint8_t>(buffer), length, flags,
                          At<offline::SocketAddress>(from), At<guest::u32_be>(from_length)));
                    });
}

int64_t SendToWord(guest::Guest& g, uint32_t socket, uint32_t buffer, uint32_t length,
                   uint32_t flags, uint32_t to, uint32_t to_length) {
  return SocketCall([&] { return SendTo(g.base, socket, buffer, length, to); }, [&] {
    return int64_t(offline::SendTo(g, socket, At<uint8_t>(buffer), length, flags,
                                   At<offline::SocketAddress>(to), to_length));
  });
}

int64_t LastErrorWord(guest::Guest& g) {
  return SocketCall([&] { return int64_t(g_last_error); },
                    [&] { return int64_t(offline::SocketError(g)); });
}

int64_t FdIsSetWord(guest::Guest& g, uint32_t socket, uint32_t set) {
  return SocketCall([&] { return FdIsSet(g.base, socket, set); }, [&] {
    return int64_t(offline::SocketSetHas(socket, At<offline::SocketSet>(set)));
  });
}

int64_t XnAddrToInAddrWord(guest::Guest& g, uint32_t xnaddr, uint32_t in_addr) {
  return SocketCall([&] { return XnAddrToInAddr(g.base, xnaddr, in_addr); },
                    [&] { return int64_t(offline::NetworkAddressToIp()); });
}

int64_t XnAddrToMachineIdWord(guest::Guest& g, uint32_t xnaddr, uint32_t machine_id) {
  return SocketCall([&] { return XnAddrToMachineId(g.base, xnaddr, machine_id); },
                    [&] { return int64_t(offline::NetworkAddressToMachineId()); });
}

int64_t GetTitleXnAddrWord(guest::Guest& g, uint32_t xnaddr) {
  return SocketCall([&] { return GetTitleXnAddr(g.base, xnaddr); }, [&] {
    return int64_t(offline::GetTitleNetworkAddress(At<offline::NetworkAddress>(xnaddr)));
  });
}

}  // namespace

// The typed entries: the answer's low word.

uint32_t sbx::online::SocketOpen(guest::Guest& g, uint32_t family, uint32_t type,
                                 uint32_t protocol) {
  return uint32_t(SocketWord(g, family, type, protocol));
}

uint32_t sbx::online::SocketClose(guest::Guest& g, uint32_t socket) {
  return uint32_t(CloseSocketWord(g, socket));
}

uint32_t sbx::online::SocketIoctl(guest::Guest& g, uint32_t socket, uint32_t command,
                                  uint32_t argument) {
  return uint32_t(IoctlSocketWord(g, socket, command, argument));
}

uint32_t sbx::online::SocketBind(guest::Guest& g, uint32_t socket, uint32_t address,
                                 uint32_t length) {
  return uint32_t(BindWord(g, socket, address, length));
}

uint32_t sbx::online::SocketConnect(guest::Guest& g, uint32_t socket, uint32_t address,
                                    uint32_t length) {
  return uint32_t(ConnectWord(g, socket, address, length));
}

uint32_t sbx::online::SocketListen(guest::Guest& g, uint32_t socket, uint32_t backlog) {
  return uint32_t(ListenWord(g, socket, backlog));
}

uint32_t sbx::online::SocketAccept(guest::Guest& g, uint32_t socket, uint32_t address,
                                   uint32_t length) {
  return uint32_t(AcceptWord(g, socket, address, length));
}

uint32_t sbx::online::SocketSelect(guest::Guest& g, uint32_t count, uint32_t read, uint32_t write,
                                   uint32_t except, uint32_t timeout) {
  return uint32_t(SelectWord(g, count, read, write, except, timeout));
}

uint32_t sbx::online::SocketReceiveFrom(guest::Guest& g, uint32_t socket, uint32_t buffer,
                                        uint32_t length, uint32_t flags, uint32_t from,
                                        uint32_t from_length) {
  return uint32_t(RecvFromWord(g, socket, buffer, length, flags, from, from_length));
}

uint32_t sbx::online::SocketSendTo(guest::Guest& g, uint32_t socket, uint32_t buffer,
                                   uint32_t length, uint32_t flags, uint32_t to,
                                   uint32_t to_length) {
  return uint32_t(SendToWord(g, socket, buffer, length, flags, to, to_length));
}

uint32_t sbx::online::SocketLastError(guest::Guest& g) {
  return uint32_t(LastErrorWord(g));
}

uint32_t sbx::online::SocketIsSet(guest::Guest& g, uint32_t socket, uint32_t set) {
  return uint32_t(FdIsSetWord(g, socket, set));
}

uint32_t sbx::online::XNetXnAddrToInAddr(guest::Guest& g, uint32_t xnaddr, uint32_t xnkid,
                                         uint32_t in_addr) {
  return uint32_t(XnAddrToInAddrWord(g, xnaddr, in_addr));
}

uint32_t sbx::online::XNetXnAddrToMachineId(guest::Guest& g, uint32_t xnaddr, uint32_t machine_id) {
  return uint32_t(XnAddrToMachineIdWord(g, xnaddr, machine_id));
}

uint32_t sbx::online::XNetGetTitleXnAddr(guest::Guest& g, uint32_t xnaddr) {
  return uint32_t(GetTitleXnAddrWord(g, xnaddr));
}

// The game's one-line wrappers: r3 on, the answer's word back in r3.
#define SBX_SOCKET_ADAPTER(name, word)        \
  extern "C" GUEST_FUNC(name) {               \
    GUEST_FUNC_PROLOGUE();                    \
    guest::Guest g(ctx, base);                \
    ctx.r3.s64 = word;                        \
  }

SBX_SOCKET_ADAPTER(sub_82442B88, SocketWord(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32))
SBX_SOCKET_ADAPTER(sub_82442BA0, CloseSocketWord(g, ctx.r3.u32))
SBX_SOCKET_ADAPTER(sub_82442BB0, IoctlSocketWord(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32))
SBX_SOCKET_ADAPTER(sub_82442BC8, BindWord(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32))
SBX_SOCKET_ADAPTER(sub_82442BE0, ConnectWord(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32))
SBX_SOCKET_ADAPTER(sub_82442BF8, ListenWord(g, ctx.r3.u32, ctx.r4.u32))
SBX_SOCKET_ADAPTER(sub_82442C08, AcceptWord(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32))
SBX_SOCKET_ADAPTER(sub_82442C20, SelectWord(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                            ctx.r7.u32))
SBX_SOCKET_ADAPTER(sub_82442C40, RecvFromWord(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                              ctx.r7.u32, ctx.r8.u32))
SBX_SOCKET_ADAPTER(sub_82442C60, SendToWord(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                            ctx.r7.u32, ctx.r8.u32))
SBX_SOCKET_ADAPTER(sub_82442C80, LastErrorWord(g))
SBX_SOCKET_ADAPTER(sub_82442C88, FdIsSetWord(g, ctx.r3.u32, ctx.r4.u32))
SBX_SOCKET_ADAPTER(sub_82442C90, XnAddrToInAddrWord(g, ctx.r3.u32, ctx.r5.u32))
SBX_SOCKET_ADAPTER(sub_82442CA8, XnAddrToMachineIdWord(g, ctx.r3.u32, ctx.r4.u32))
SBX_SOCKET_ADAPTER(sub_82442CB8, GetTitleXnAddrWord(g, ctx.r3.u32))

// NetState::Set (sub_82149B80): lobby, connecting, race start 4102 from a
// type 4 message... The menu page is the first word of the object at
// [0x8280F168]. The state's own work is game/network.cpp's. `caller` names
// the call in the log.
void sbx::online::NetStateSet(guest::Guest& g, uint32_t state, uint32_t caller) {
  uint8_t* base = g.base;
  if (!Enabled()) {
    game::network::ApplyNetState(g, int32_t(state));
    return;
  }
  constexpr uint32_t kNetState = 0x826B6574;
  constexpr uint32_t kMenu = 0x8280F168;
  const uint32_t before = guest::LoadU32(base, kNetState);
  game::network::ApplyNetState(g, int32_t(state));
  const uint32_t after = guest::LoadU32(base, kNetState);
  std::lock_guard hold(Lock());
  OnNetState(after);
  if (SBX_GET(online_log_packets)) {
    const uint32_t menu = guest::LoadU32(base, kMenu);
    const uint32_t page = menu ? guest::LoadU32(base, menu) : 0;
    const uint32_t previous = menu ? guest::LoadU32(base, menu + 8) : 0;
    Log("net state {} -> {} (asked {}, from {:08X}, menu page {}, was {})", before, after,
        state, caller, page, previous);
  }
}

extern "C" GUEST_FUNC(sub_82149B80) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  sbx::online::NetStateSet(g, ctx.r3.u32, uint32_t(ctx.lr));
}
