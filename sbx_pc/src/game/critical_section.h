// The game's critical section calls (in models.cpp, --native_models): a
// critical section is a 28-byte kernel record in guest memory.

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace game {

void CriticalSectionInit(guest::Guest& g, uint32_t section);   // sub_82574148
void CriticalSectionEnter(guest::Guest& g, uint32_t section);  // sub_82574178

}  // namespace game
