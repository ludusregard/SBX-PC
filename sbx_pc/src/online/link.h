// The transport under the online layer: moves the game's packets between
// peers and finds sessions. LAN (lan_link.cpp) uses this PC's sockets; EOS
// (eos_link.cpp) uses EOS P2P and lobbies. The game never sees which one runs.

#pragma once

#include "online/stats_boards.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace sbx::online {

// An IPv4 address in host byte order. The game knows its peers by address:
// LAN uses their real ones, EOS hands out made-up ones per peer.
using Address = uint32_t;
inline constexpr Address kLoopback = 0x7F000001;  // 127.0.0.1

// Datagrams are unreliable and unordered (the game's VDP socket); the stream
// kinds are reliable and in order (its TCP socket).
enum class PacketKind : uint8_t {
  kDatagram = 0,
  kStreamOpen = 1,   // connect(): open a stream from from_port to to_port
  kStreamData = 2,   // one send() on a stream
  kStreamClose = 3,  // closesocket() on a connected stream
  kPeerLost = 4,     // made by the receiving link when a peer drops
};

struct Packet {
  PacketKind kind = PacketKind::kDatagram;
  Address from = 0;  // set by the receiving link
  uint16_t from_port = 0;
  uint16_t to_port = 0;
  std::vector<uint8_t> data;
};

// From XUserSetContext / XUserSetProperty, and carried by a session.
struct SessionContext {
  uint32_t id = 0;
  uint32_t value = 0;
};
struct SessionProperty {
  uint32_t id = 0;
  uint8_t size = 0;         // 4 or 8: fixed-size types only
  uint8_t value[8] = {};    // big-endian
};

struct SessionAd {
  uint8_t id[8] = {};    // XNKID
  uint8_t key[16] = {};  // XNKEY
  Address host = 0;      // set by the searching link
  uint8_t max_public = 0;
  uint8_t max_private = 0;
  uint8_t filled_public = 0;
  uint8_t filled_private = 0;
  std::vector<SessionContext> contexts;
  std::vector<SessionProperty> properties;
};

// A back-end's stats and leaderboards (EOS: Stats and Leaderboards). Users
// are the service's id strings. The answers come from Link::Pump, on
// whichever thread pumps, with Lock() held; a query that can't be made
// answers false at once.
class StatsService {
 public:
  using RanksDone = std::function<void(bool ok, std::vector<stats::Entry> entries)>;
  using ScoresDone = std::function<void(bool ok, stats::Scores scores)>;
  struct StatQuery {
    std::string name;
    stats::Aggregation aggregation;
  };

  virtual ~StatsService() = default;

  // This PC's player, empty until logged in.
  virtual std::string LocalUser() const = 0;
  // Adds to the local player's stats.
  virtual void Ingest(const std::vector<stats::Ingest>& ingests) = 0;
  // The leaderboard's top records (the service's limit), in any order.
  virtual void QueryRanks(const std::string& leaderboard, RanksDone done) = 0;
  // Each user's value of each stat; a user or stat without one is left out.
  virtual void QueryScores(const std::vector<std::string>& users,
                           const std::vector<StatQuery>& stats, ScoresDone done) = 0;
};

class Link {
 public:
  virtual ~Link() = default;

  virtual const char* Name() const = 0;

  virtual Address LocalAddress() const = 0;

  // Sends, receives and advertises whatever is due. Called from every
  // socket and session call the game makes.
  virtual void Pump() = 0;

  // Sends to a peer. Datagrams may be dropped; stream kinds arrive in order.
  virtual void Send(Address to, const Packet& packet) = 0;

  virtual bool Receive(Packet& packet) = 0;

  // Starts or updates advertising the hosted session; null stops.
  virtual void Advertise(const SessionAd* ad) = 0;

  // May wait briefly for answers; the game shows its own "searching" message.
  virtual std::vector<SessionAd> Search() = 0;

  // The back-end's stats, or null (the LAN back-end: reads come back empty).
  virtual StatsService* Stats() { return nullptr; }
};

std::unique_ptr<Link> MakeLanLink();

// Null when SBX was built without the EOS SDK, eos/config.ini is missing or
// incomplete, or the SDK fails to start.
std::unique_ptr<Link> MakeEosLink();

}  // namespace sbx::online
