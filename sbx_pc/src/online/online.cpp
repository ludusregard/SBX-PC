// SBX's online layer: settings, the local player, and the shared pump. See
// online.h.

#include "online/online.h"

#include "base/log.h"
#include "base/paths.h"
#include "base/settings.h"
#include "guest.h"
#include "online/host_net.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <thread>

SBX_SETTING_STRING(online_backend, "eos", "Online", "General",
                   "EOS, LAN or off. EOS needs eos/config.ini (else LAN).",
                   sbx::kRestart);
SBX_SETTING_INT(online_region, 0, "Online", "General",
                "Xbox Live country code for the lobby flag. 0: none.");
SBX_SETTING_BOOL(online_log, false, "Logging", "Online", "Sessions and peers.");
SBX_SETTING_INT(online_lan_port, 41700, "Online", "LAN",
                "UDP and TCP port. Must match on every PC.",
                sbx::kRestart);
SBX_SETTING_STRING(online_lan_hosts, "", "Online", "LAN",
                   "Host IPs to ask directly, comma-separated.");
SBX_SETTING_STRING(online_lan_address, "", "Online", "LAN",
                   "Address given to peers. Empty: default route.",
                   sbx::kRestart);
SBX_SETTING_INT(online_lan_search_ms, 500, "Online", "LAN", "");

namespace sbx::online {

bool Enabled() {
  static const bool enabled =
      SBX_GET(online_backend) == "lan" || SBX_GET(online_backend) == "eos";
  return enabled;
}

std::recursive_mutex& Lock() {
  static std::recursive_mutex lock;
  return lock;
}

namespace {

// EOS needs ticking for signaling, relays and lobby updates, and a LAN host
// must keep beaconing, even while the game calls nothing of ours. Never
// joined: the process exits hard.
void StartBackgroundPump() {
  static std::once_flag started;
  std::call_once(started, [] {
    std::thread([] {
      for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        Pump();
      }
    }).detach();
  });
}

}  // namespace

Link& GetLink() {
  static const std::unique_ptr<Link> link = [] {
    std::unique_ptr<Link> made;
    if (SBX_GET(online_backend) == "eos") {
      made = MakeEosLink();
      if (!made) SBX_LOG_WARN("online: EOS isn't available, using the LAN back-end");
    }
    if (!made) made = MakeLanLink();
    SBX_LOG_INFO("online: {} back-end, {} as {}", made->Name(),
                 host::ToString(made->LocalAddress()), LocalName());
    return made;
  }();
  StartBackgroundPump();
  return *link;
}

void Pump() {
  std::lock_guard hold(Lock());
  Link& link = GetLink();
  link.Pump();
  Packet packet;
  while (link.Receive(packet)) DeliverPacket(packet);
  RefreshAdvertisement();
}

std::string LocalName() {
  // The profile's name (its folder's); without a profile, this PC's user name.
  std::filesystem::path folder = paths::ProfileFolder();
  if (!folder.empty() && !folder.has_filename()) folder = folder.parent_path();
  const std::u8string profile = folder.filename().u8string();
  std::string chosen(profile.begin(), profile.end());
  if (chosen.empty()) {
    const char* user = std::getenv("USERNAME");
    if (!user) user = std::getenv("USER");
    chosen = user ? user : "Player";
  }
  // A gamertag: 15 printable ASCII characters.
  std::string clean;
  for (const char c : chosen) {
    if (c >= 0x20 && c < 0x7F) clean += c;
    if (clean.size() == 15) break;
  }
  return clean.empty() ? std::string("Player") : clean;
}

uint64_t LocalXuid() {
  // Fixed for the run even if the name changes: the game and the peers keep it.
  static const uint64_t xuid = [] {
    // FNV-1a
    uint64_t hash = 0xCBF29CE484222325ull;
    for (const char c : host::HostName() + "/" + LocalName()) {
      hash = (hash ^ uint8_t(c)) * 0x100000001B3ull;
    }
    return 0x0009000000000000ull | (hash & 0x0000FFFFFFFFFFFFull);
  }();
  return xuid;
}

uint32_t LocalRegion() { return uint32_t(std::max(SBX_GET(online_region), 0)); }

uint16_t LanPort() { return uint16_t(SBX_GET(online_lan_port)); }

void StoreXnAddr(uint8_t* base, uint32_t address, Address ip) {
  // XNADDR: ina, inaOnline, wPortOnline, abEnet[6], abOnline[20].
  guest::StoreU32(base, address + 0, ip);
  guest::StoreU32(base, address + 4, ip);
  guest::StoreU16(base, address + 8, LanPort());
  const uint8_t enet[6] = {0x02, 0x53, uint8_t(ip >> 24), uint8_t(ip >> 16), uint8_t(ip >> 8),
                           uint8_t(ip)};
  for (uint32_t i = 0; i < 6; ++i) guest::StoreU8(base, address + 10 + i, enet[i]);
  for (uint32_t i = 0; i < 20; ++i) guest::StoreU8(base, address + 16 + i, 0);
}

bool LogEnabled() { return SBX_GET(online_log); }

void WriteLog(const std::string& line) { SBX_LOG_INFO("online: {}", line); }

}  // namespace sbx::online
