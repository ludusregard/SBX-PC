// Online races: the other player's car plays as a remote car, not as ours.
//
// CarSound::Update (sub_8210FFA0) treats a car as the player's when its
// car+6148 & 0x81: that car is played centered in the cockpit view and gets
// the player-only parts (road noise, wind, horn, blow-off...; docs/audio.md,
// "The car audio object"). Online, this PC's car has 0x01 (0x401 seen) and
// the peer's car 0x80 (seen 2026-12-01), so both played as cockpit engines.
// While the update runs, a car with 0x80 but not 0x01 has 0x80 cleared, so
// only this PC's car takes the player's path; the flag is put back after.
//
// With online_log, logs each audio object's car once: slot, +6148, the
// path it takes, the camera mode.

#include "online/car_audio_log.h"

#include "online/online.h"

#include "game/car_sounds.h"
#include "game/guest_types.h"
#include "guest.h"

#include <cstdint>
#include <unordered_map>

namespace {

constexpr uint32_t kCarSounds = 0x826B591C;  // [it] the seven car audio objects
constexpr uint32_t kCarSoundSize = 1264;
constexpr uint32_t kCamera = 0x826B29C8;  // [[it]]+1860 the camera mode (1 the cockpit)

constexpr uint32_t kLocalPlayer = 0x01;
constexpr uint32_t kNetworkPlayer = 0x80;

}  // namespace

using namespace sbx::online;

void sbx::online::UpdateCarSound(guest::Guest& g, uint32_t sound) {
  uint8_t* base = g.base;
  const uint32_t object = sound;
  const uint32_t car = Enabled() && object ? guest::LoadU32(base, object + 400) : 0;
  const uint32_t flags = car ? guest::LoadU32(base, car + 6148) : 0;
  const bool remote = (flags & kNetworkPlayer) && !(flags & kLocalPlayer);

  if (car && LogEnabled()) {
    static std::unordered_map<uint32_t, uint32_t> s_cars;  // object -> car last logged
    if (s_cars[object] != car) {
      s_cars[object] = car;
      const uint32_t first = guest::LoadU32(base, kCarSounds);
      const int slot = first && object >= first ? int((object - first) / kCarSoundSize) : -1;
      const uint32_t holder = guest::LoadU32(base, kCamera);
      const uint32_t camera = holder ? guest::LoadU32(base, holder) : 0;
      const uint32_t camera_mode = camera ? guest::LoadU32(base, camera + 1860) : 0;
      Log("car sound {}: car {:#x}, +6148 {:#x}: {}, camera mode {}", slot, car, flags,
          remote                         ? "the peer's car, played as a remote car"
          : (flags & 0x81) ? "this PC's car (player's path)"
                                         : "another car",
          camera_mode);
    }
  }

  if (remote) guest::StoreU32(base, car + 6148, flags & ~kNetworkPlayer);
  game::CarSoundUpdate(g, guest::At<game::CarSound>(object));
  if (remote) guest::StoreU32(base, car + 6148, flags);
}

// CarSound::Update(car sound): r3 the car audio object, the car at +400.
// Runs on the game thread, once a tick per race car.
extern "C" GUEST_FUNC(sub_8210FFA0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  sbx::online::UpdateCarSound(g, ctx.r3.u32);
}
