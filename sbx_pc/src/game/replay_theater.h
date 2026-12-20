// The replay theater's screen (replay_theater.cpp): the calls native code
// makes by name.

#pragma once

#include "game/front_end_screens.h"
#include "game/guest_types.h"

namespace game {

// ReplayTheater::InitStates (sub_82288030)
void InitReplayTheaterStates(guest::Guest& g, FrontEndScreen* machine);

}  // namespace game
