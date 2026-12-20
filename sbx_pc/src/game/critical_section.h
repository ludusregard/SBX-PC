// The game's critical section calls (in models.cpp): a
// critical section is a 28-byte kernel record in guest memory.

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace game {

void CriticalSectionInit(guest::Guest& g, uint32_t section);   // sub_82574148
void CriticalSectionEnter(guest::Guest& g, uint32_t section);  // sub_82574178

// A lock held while it lives: the section entered by its constructor
// (sub_82574180, returns the holder) and left by its destructor (sub_825741B8).
struct ScopedLock {
  guest::u32_be lock;
};
ScopedLock* ScopedLockConstruct(guest::Guest& g, ScopedLock* holder, uint32_t section);
void ScopedLockDestruct(guest::Guest& g, ScopedLock* holder);

}  // namespace game
