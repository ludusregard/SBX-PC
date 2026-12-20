// Addon cars online (docs/online.md, "Addon cars"). The game sends its car in
// three parts (messages 13-15) with the car id in part A; another PC may not
// have an addon car, or have it at another id. So:
//   - part A carries the base stock car's id for an addon car, and just
//     before it SBX sends its own message, the car key (type 40, reliable):
//     the key, its content hash and the base id; an empty key for a stock car;
//   - the receiver puts its own id for that key in the peer's car once both
//     are in (in either order);
//   - a peer car whose key isn't installed here, or whose content hash
//     differs, can't race: the guest can't ready up and the host can't take
//     the guest's ready, with a notice naming the car.
// An older SBX never meets this one: the LAN and EOS protocol versions (2)
// keep them apart.

#pragma once

#include <cstdint>

namespace guest {
struct Guest;
}

namespace hooks::online_cars {

// SBX's message type for the car key, and its size from the type byte (the
// game's Message::PayloadSize counts the same way).
inline constexpr uint8_t kCarKeyMessage = 40;
inline constexpr uint32_t kCarKeyMessageBytes = 1 + 16 + 1 + 32 + 8 + 4;

// Before part A goes out: `car_id` the local car; returns the id part A
// carries (an addon car's base) and fills the key message's payload after its
// 16 header bytes (the caller writes the type and header, as part A's).
uint32_t PrepareCarKey(uint32_t car_id, uint8_t* payload_after_header);

// A key message came in (its payload after the 16 header bytes), and part A
// came in (the peer's car word at `peer_car` holds its id).
void OnCarKey(const uint8_t* payload_after_header, uint32_t peer_car);
void OnCarPartA(uint32_t peer_car);

// The peer's car can race here; false shows a notice (once per car) naming it.
bool PeerCarReady(uint32_t peer_car);

}  // namespace hooks::online_cars
