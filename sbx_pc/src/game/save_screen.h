// The save screen (save_screen.cpp) for native callers.

#pragma once

#include "game/guest_types.h"

namespace game {

struct Replay;

// Replay::CopyFrom (sub_821A4BF0)
void ReplayCopyFrom(guest::Guest& g, Replay* to, const Replay* from);

}  // namespace game
