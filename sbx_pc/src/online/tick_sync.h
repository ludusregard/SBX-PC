// Soft tick sync for online races: the joiner's 30 Hz tick rate is steered a
// little (at most 10%) so its game stays in step with the host's after a
// stall on either PC, closing a gap over about 3 seconds instead of jumping.
// The host is the clock and never adjusts.
//
// The race state message (type 12, every tick, sub_82172268) carries the
// sender's counter (0x826B7130, u64 at +3) and, at +11, its copy of the
// receiver's (taken as the last one it got from us, which gives the round
// trip). Steering starts only once the peer's counter is seen to advance at
// about 30 a second, and works on the change from the offset seen at the
// start of the race, not the offset itself.

#pragma once

#include <cstddef>
#include <cstdint>

namespace sbx::online {

// recvfrom (game thread): a datagram the game took. Only race states count.
void TickSync_OnReceived(uint8_t* base, const uint8_t* data, size_t size);

// OnNetState: a race started or ended, and whether this PC hosts.
void TickSync_SetRacing(bool racing, bool host);

// Game thread: an online race is on (the debug camera can't pause it).
bool TickSync_Racing();

}  // namespace sbx::online
