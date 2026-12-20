// The LAN back-end: the game's packets over this PC's sockets, sessions found
// by broadcast or by asking online_lan_hosts directly. One port carries UDP
// (datagrams, beacons, queries; "SBXD" + type byte) and TCP (one connection
// per peer, frames: kind u8, from port u16, to port u16, size u16, data;
// big-endian). See docs/online.md.

#include "online/host_net.h"
#include "online/link.h"
#include "online/online.h"

#include "base/settings.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <deque>
#include <optional>
#include <string>
#include <thread>

SBX_SETTING_DECLARE(std::string, online_lan_hosts);
SBX_SETTING_DECLARE(std::string, online_lan_address);
SBX_SETTING_DECLARE(int32_t, online_lan_search_ms);

namespace sbx::online {

namespace {

using Clock = std::chrono::steady_clock;

constexpr uint8_t kMagic[4] = {'S', 'B', 'X', 'D'};
constexpr uint16_t kProtocol = 2;  // bump when the wire format changes (2: addon cars' key message)
constexpr Address kBroadcast = 0xFFFFFFFF;
constexpr auto kBeaconEvery = std::chrono::seconds(1);
constexpr auto kSessionTimeout = std::chrono::seconds(3);
constexpr size_t kMaxInbox = 1024;

enum class UdpType : uint8_t { kData = 0, kBeacon = 1, kQuery = 2 };

// Big-endian, for the wire formats.
class Writer {
 public:
  void U8(uint8_t v) { bytes.push_back(v); }
  void U16(uint16_t v) {
    U8(uint8_t(v >> 8));
    U8(uint8_t(v));
  }
  void U32(uint32_t v) {
    U16(uint16_t(v >> 16));
    U16(uint16_t(v));
  }
  void Bytes(const uint8_t* data, size_t size) { bytes.insert(bytes.end(), data, data + size); }
  std::vector<uint8_t> bytes;
};

class Reader {
 public:
  Reader(const uint8_t* data, size_t size) : data_(data), size_(size) {}
  bool U8(uint8_t& v) {
    if (at_ + 1 > size_) return false;
    v = data_[at_++];
    return true;
  }
  bool U16(uint16_t& v) {
    uint8_t a, b;
    if (!U8(a) || !U8(b)) return false;
    v = uint16_t((a << 8) | b);
    return true;
  }
  bool U32(uint32_t& v) {
    uint16_t a, b;
    if (!U16(a) || !U16(b)) return false;
    v = (uint32_t(a) << 16) | b;
    return true;
  }
  bool Bytes(uint8_t* out, size_t size) {
    if (at_ + size > size_) return false;
    std::memcpy(out, data_ + at_, size);
    at_ += size;
    return true;
  }
  const uint8_t* Rest() const { return data_ + at_; }
  size_t RestSize() const { return size_ - at_; }

 private:
  const uint8_t* data_;
  size_t size_;
  size_t at_ = 0;
};

void WriteHeader(Writer& w, UdpType type) {
  w.Bytes(kMagic, 4);
  w.U8(uint8_t(type));
  w.U16(kProtocol);
}

std::vector<uint8_t> BeaconBytes(const SessionAd& ad) {
  Writer w;
  WriteHeader(w, UdpType::kBeacon);
  w.Bytes(ad.id, 8);
  w.Bytes(ad.key, 16);
  w.U8(ad.max_public);
  w.U8(ad.max_private);
  w.U8(ad.filled_public);
  w.U8(ad.filled_private);
  w.U8(uint8_t(std::min<size_t>(ad.contexts.size(), 32)));
  for (size_t i = 0; i < ad.contexts.size() && i < 32; ++i) {
    w.U32(ad.contexts[i].id);
    w.U32(ad.contexts[i].value);
  }
  w.U8(uint8_t(std::min<size_t>(ad.properties.size(), 32)));
  for (size_t i = 0; i < ad.properties.size() && i < 32; ++i) {
    w.U32(ad.properties[i].id);
    w.U8(ad.properties[i].size);
    w.Bytes(ad.properties[i].value, ad.properties[i].size);
  }
  return w.bytes;
}

bool ParseBeacon(Reader& r, SessionAd& ad) {
  uint8_t count = 0;
  if (!r.Bytes(ad.id, 8) || !r.Bytes(ad.key, 16) || !r.U8(ad.max_public) ||
      !r.U8(ad.max_private) || !r.U8(ad.filled_public) || !r.U8(ad.filled_private) ||
      !r.U8(count)) {
    return false;
  }
  ad.contexts.resize(count);
  for (auto& c : ad.contexts) {
    if (!r.U32(c.id) || !r.U32(c.value)) return false;
  }
  if (!r.U8(count)) return false;
  ad.properties.resize(count);
  for (auto& p : ad.properties) {
    if (!r.U32(p.id) || !r.U8(p.size) || p.size > 8 || !r.Bytes(p.value, p.size)) return false;
  }
  return true;
}

std::vector<Address> ParseHostList(const std::string& text) {
  std::vector<Address> hosts;
  size_t start = 0;
  while (start <= text.size()) {
    size_t end = text.find(',', start);
    if (end == std::string::npos) end = text.size();
    std::string item = text.substr(start, end - start);
    item.erase(0, item.find_first_not_of(" \t"));
    item.erase(item.find_last_not_of(" \t") + 1);
    if (const Address a = host::ParseAddress(item)) hosts.push_back(a);
    start = end + 1;
  }
  return hosts;
}

class LanLink final : public Link {
 public:
  LanLink() {
    host::Startup();
    port_ = LanPort();
    const Address chosen = host::ParseAddress(SBX_GET(online_lan_address));
    local_ = chosen ? chosen : host::GuessLocalAddress();
    udp_ = host::OpenUdp(port_);
    listener_ = host::OpenTcpListener(port_);
    if (udp_ == host::kInvalidSocket || listener_ == host::kInvalidSocket) {
      Log("LAN: couldn't open port {} (in use by another program?)", port_);
    }
  }

  ~LanLink() override {
    for (auto& c : connections_) host::Close(c.socket);
    host::Close(listener_);
    host::Close(udp_);
  }

  const char* Name() const override { return "lan"; }
  Address LocalAddress() const override { return local_; }

  void Pump() override {
    ReceiveUdp();
    AcceptConnections();
    PumpConnections();
    if (ad_ && Clock::now() - last_beacon_ >= kBeaconEvery) SendBeacon(kBroadcast);
  }

  void Send(Address to, const Packet& packet) override {
    if (packet.kind == PacketKind::kDatagram) {
      Writer w;
      WriteHeader(w, UdpType::kData);
      w.U16(packet.from_port);
      w.U16(packet.to_port);
      w.Bytes(packet.data.data(), packet.data.size());
      host::SendTo(udp_, to, port_, w.bytes.data(), w.bytes.size());
      return;
    }
    Connection& c = ConnectionTo(to);
    Writer w;
    w.U8(uint8_t(packet.kind));
    w.U16(packet.from_port);
    w.U16(packet.to_port);
    w.U16(uint16_t(packet.data.size()));
    w.Bytes(packet.data.data(), packet.data.size());
    c.out.insert(c.out.end(), w.bytes.begin(), w.bytes.end());
    Flush(c);
  }

  bool Receive(Packet& packet) override {
    if (inbox_.empty()) return false;
    packet = std::move(inbox_.front());
    inbox_.pop_front();
    return true;
  }

  void Advertise(const SessionAd* ad) override {
    if (!ad) {
      if (ad_) Log("LAN: stopped advertising");
      ad_.reset();
      return;
    }
    const bool first = !ad_;
    ad_ = *ad;
    if (first) Log("LAN: advertising a session on port {}", port_);
    SendBeacon(kBroadcast);
  }

  std::vector<SessionAd> Search() override {
    Writer query;
    WriteHeader(query, UdpType::kQuery);
    host::SendTo(udp_, kBroadcast, port_, query.bytes.data(), query.bytes.size());
    for (const Address direct : ParseHostList(SBX_GET(online_lan_hosts))) {
      host::SendTo(udp_, direct, port_, query.bytes.data(), query.bytes.size());
    }

    const auto until = Clock::now() + std::chrono::milliseconds(SBX_GET(online_lan_search_ms));
    while (Clock::now() < until) {
      Pump();
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }

    std::vector<SessionAd> found;
    const auto now = Clock::now();
    for (const auto& seen : seen_) {
      if (now - seen.at <= kSessionTimeout) found.push_back(seen.ad);
    }
    Log("LAN: search found {} session(s)", found.size());
    return found;
  }

 private:
  struct Connection {
    host::Socket socket = host::kInvalidSocket;
    Address peer = 0;
    bool connected = false;
    bool dead = false;
    std::vector<uint8_t> out;
    std::vector<uint8_t> in;
  };

  struct Seen {
    SessionAd ad;
    Clock::time_point at;
  };

  bool IsOwnSession(const SessionAd& ad) const {
    return ad_ && std::memcmp(ad.id, ad_->id, sizeof(ad.id)) == 0;
  }

  void SendBeacon(Address to) {
    if (!ad_) return;
    const auto bytes = BeaconBytes(*ad_);
    host::SendTo(udp_, to, port_, bytes.data(), bytes.size());
    if (to == kBroadcast) last_beacon_ = Clock::now();
  }

  void Push(Packet&& packet) {
    if (inbox_.size() < kMaxInbox) inbox_.push_back(std::move(packet));
  }

  void ReceiveUdp() {
    uint8_t buffer[2048];
    Address from = 0;
    uint16_t from_port = 0;
    int size;
    while ((size = host::RecvFrom(udp_, buffer, sizeof(buffer), from, from_port)) > 0) {
      Reader r(buffer, size_t(size));
      uint8_t magic[4], type;
      uint16_t protocol;
      if (!r.Bytes(magic, 4) || std::memcmp(magic, kMagic, 4) != 0 || !r.U8(type) ||
          !r.U16(protocol) || protocol != kProtocol) {
        continue;
      }
      switch (UdpType(type)) {
        case UdpType::kData: {
          Packet p;
          p.kind = PacketKind::kDatagram;
          p.from = from;
          if (!r.U16(p.from_port) || !r.U16(p.to_port)) break;
          p.data.assign(r.Rest(), r.Rest() + r.RestSize());
          Push(std::move(p));
          break;
        }
        case UdpType::kBeacon: {
          SessionAd ad;
          if (!ParseBeacon(r, ad) || IsOwnSession(ad)) break;
          ad.host = from;
          auto it = std::find_if(seen_.begin(), seen_.end(), [&](const Seen& s) {
            return s.ad.host == from && std::memcmp(s.ad.id, ad.id, 8) == 0;
          });
          if (it == seen_.end()) {
            Log("LAN: heard a session at {}", host::ToString(from));
            seen_.push_back({std::move(ad), Clock::now()});
          } else {
            it->ad = std::move(ad);
            it->at = Clock::now();
          }
          break;
        }
        case UdpType::kQuery:
          SendBeacon(from);
          break;
      }
    }
    const auto now = Clock::now();
    std::erase_if(seen_, [&](const Seen& s) { return now - s.at > kSessionTimeout * 4; });
  }

  void AcceptConnections() {
    Address from = 0;
    host::Socket s;
    while ((s = host::Accept(listener_, from)) != host::kInvalidSocket) {
      Log("LAN: {} connected", host::ToString(from));
      Connection c;
      c.socket = s;
      c.peer = from;
      c.connected = true;
      connections_.push_back(std::move(c));
    }
  }

  Connection& ConnectionTo(Address to) {
    for (auto& c : connections_) {
      if (c.peer == to && !c.dead) return c;
    }
    Connection c;
    c.peer = to;
    c.socket = host::ConnectTcp(to, port_);
    c.dead = c.socket == host::kInvalidSocket;
    Log("LAN: connecting to {}", host::ToString(to));
    connections_.push_back(std::move(c));
    return connections_.back();
  }

  void Flush(Connection& c) {
    if (!c.connected || c.dead || c.out.empty()) return;
    const int sent = host::Send(c.socket, c.out.data(), c.out.size());
    if (sent < 0) {
      c.dead = true;
      return;
    }
    c.out.erase(c.out.begin(), c.out.begin() + sent);
  }

  void PumpConnections() {
    uint8_t buffer[4096];
    for (auto& c : connections_) {
      if (c.dead) continue;
      if (!c.connected) {
        const auto state = host::PollConnect(c.socket);
        if (state == host::ConnectState::kPending) continue;
        if (state == host::ConnectState::kFailed) {
          c.dead = true;
          continue;
        }
        c.connected = true;
      }
      Flush(c);
      for (;;) {
        const int size = host::Recv(c.socket, buffer, sizeof(buffer));
        if (size == -1) break;
        if (size <= 0) {
          c.dead = true;
          break;
        }
        c.in.insert(c.in.end(), buffer, buffer + size);
      }
      ParseFrames(c);
    }
    // Dropped connections: tell the sockets, so the game sees the peer go.
    for (auto& c : connections_) {
      if (!c.dead) continue;
      Log("LAN: lost {}", host::ToString(c.peer));
      host::Close(c.socket);
      Packet lost;
      lost.kind = PacketKind::kPeerLost;
      lost.from = c.peer;
      Push(std::move(lost));
    }
    std::erase_if(connections_, [](const Connection& c) { return c.dead; });
  }

  void ParseFrames(Connection& c) {
    size_t at = 0;
    while (c.in.size() - at >= 7) {
      const uint8_t* f = c.in.data() + at;
      const uint16_t size = uint16_t((f[5] << 8) | f[6]);
      if (c.in.size() - at < 7u + size) break;
      Packet p;
      p.kind = PacketKind(f[0]);
      p.from = c.peer;
      p.from_port = uint16_t((f[1] << 8) | f[2]);
      p.to_port = uint16_t((f[3] << 8) | f[4]);
      p.data.assign(f + 7, f + 7 + size);
      if (p.kind == PacketKind::kStreamOpen || p.kind == PacketKind::kStreamData ||
          p.kind == PacketKind::kStreamClose) {
        Push(std::move(p));
      }
      at += 7u + size;
    }
    c.in.erase(c.in.begin(), c.in.begin() + at);
  }

  uint16_t port_ = 0;
  Address local_ = kLoopback;
  host::Socket udp_ = host::kInvalidSocket;
  host::Socket listener_ = host::kInvalidSocket;
  std::vector<Connection> connections_;
  std::deque<Packet> inbox_;
  std::optional<SessionAd> ad_;
  Clock::time_point last_beacon_{};
  std::vector<Seen> seen_;
};

}  // namespace

std::unique_ptr<Link> MakeLanLink() { return std::make_unique<LanLink>(); }

}  // namespace sbx::online
