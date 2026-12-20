// Addon cars online (see online_cars.h).

#include "hooks/online_cars.h"

#include "base/log.h"
#include "game/car_registry.h"
#include "game/guest_types.h"
#include "system/system_ui.h"

#include <algorithm>
#include <cstring>
#include <mutex>
#include <string>

namespace hooks::online_cars {

namespace {

constexpr uint32_t kKeyBytes = 32;

// The peer's last key message.
struct PeerKey {
  std::string key;  // empty: a stock car
  uint64_t hash = 0;
  int32_t base_id = 0;
};

std::mutex g_mutex;
PeerKey g_peer;
std::string g_noticed;  // the key the last notice was about

uint32_t LoadBe32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
void StoreBe32(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; ++i) p[i] = uint8_t(v >> (24 - 8 * i));
}

uint32_t PeerCarId(uint32_t peer_car) { return *guest::At<guest::u32_be>(peer_car); }
void SetPeerCarId(uint32_t peer_car, uint32_t id) { *guest::At<guest::u32_be>(peer_car) = id; }

// The peer's car word as this PC's id for its key, once part A (with the
// base id) is in.
void Resolve(uint32_t peer_car) {
  const uint32_t id = PeerCarId(peer_car);
  if (g_peer.key.empty()) {
    // A stock car now: an addon id left from an earlier key goes back to its base.
    if (const game::car_registry::AddonCar* car = game::car_registry::Find(int32_t(id))) {
      SetPeerCarId(peer_car, uint32_t(car->base_id));
    }
    return;
  }
  const game::car_registry::AddonCar* car = game::car_registry::FindKey(g_peer.key);
  if (car && car->content_hash == g_peer.hash && int32_t(id) == g_peer.base_id) {
    SetPeerCarId(peer_car, uint32_t(car->id));
  }
}

}  // namespace

uint32_t PrepareCarKey(uint32_t car_id, uint8_t* p) {
  std::memset(p, 0, kCarKeyMessageBytes - 17);
  const game::car_registry::AddonCar* car = game::car_registry::Find(int32_t(car_id));
  if (!car) {
    return car_id;
  }
  p[0] = uint8_t(std::min<size_t>(car->key.size(), kKeyBytes));
  std::memcpy(p + 1, car->key.data(), p[0]);
  StoreBe32(p + 1 + kKeyBytes, uint32_t(car->content_hash >> 32));
  StoreBe32(p + 5 + kKeyBytes, uint32_t(car->content_hash));
  StoreBe32(p + 9 + kKeyBytes, uint32_t(car->base_id));
  return uint32_t(car->base_id);
}

void OnCarKey(const uint8_t* p, uint32_t peer_car) {
  std::lock_guard lock(g_mutex);
  const size_t length = std::min<size_t>(p[0], kKeyBytes);
  g_peer.key.assign(reinterpret_cast<const char*>(p + 1), length);
  g_peer.hash = uint64_t(LoadBe32(p + 1 + kKeyBytes)) << 32 | LoadBe32(p + 5 + kKeyBytes);
  g_peer.base_id = int32_t(LoadBe32(p + 9 + kKeyBytes));
  if (!g_peer.key.empty()) {
    SBX_LOG_INFO("online: the other player's car is the addon {} (base {})", g_peer.key, g_peer.base_id);
  }
  Resolve(peer_car);
}

void OnCarPartA(uint32_t peer_car) {
  std::lock_guard lock(g_mutex);
  Resolve(peer_car);
}

bool PeerCarReady(uint32_t peer_car) {
  std::lock_guard lock(g_mutex);
  if (g_peer.key.empty()) {
    return true;
  }
  const game::car_registry::AddonCar* car = game::car_registry::FindKey(g_peer.key);
  if (car && car->content_hash == g_peer.hash && PeerCarId(peer_car) == uint32_t(car->id)) {
    return true;
  }
  if (g_noticed != g_peer.key) {
    g_noticed = g_peer.key;
    const std::string why = car ? "a different version of it is installed here" : "it isn't installed here";
    SBX_LOG_WARN("online: can't ready up: the other player's addon car {}: {}", g_peer.key, why);
    sbx::system_ui::ShowNotice("Can't ready up", "The other player's car is the addon car " + g_peer.key + ", and " +
                                                     why + ". Install the same mod package (or pick another car).");
  }
  return false;
}

}  // namespace hooks::online_cars
