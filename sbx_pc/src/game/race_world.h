// Race manager helpers for other native code.

#pragma once

#include "game/game_modes.h"
#include "game/guest_types.h"
#include "game/race_setup.h"

namespace game {

constexpr int kRaceVehicles = RaceRacers::kMax;

inline RaceRacers* TheRaceManager() { return guest::At<RaceRacers>(*guest::At<u32_be>(kRaceRacers)); }

// 0 free, -1 freed before, else its ticks in use.
inline u32_be& RaceManagerVehicleSlot(RaceRacers& manager, int vehicle) {
  return manager.vehicle_slots[vehicle];
}

// Up to 100 values sorted by key, doubly linked; lives on the caller's stack.
struct SortedList {
  static constexpr int kNodes = 100;

  struct Node {
    u32_be value;
    f32_be key;
    guest::ptr<Node> smaller;
    guest::ptr<Node> larger;
  };

  Node nodes[kNodes];
  guest::ptr<Node> smallest;
  guest::ptr<Node> cursor;    // Last inserted; the next insert searches from here.
  u32_be used;

  // SortedList::Clear (sub_8216E930)
  void Clear() {
    smallest = nullptr;
    cursor = nullptr;
    used = 0;
  }
};
GUEST_SIZE(SortedList::Node, 16);
GUEST_OFFSET(SortedList, smallest, 1600);
GUEST_SIZE(SortedList, 1612);

// SortedList::Insert (sub_8216E948)
void SortedListInsert(guest::Guest& g, SortedList& list, uint32_t value, double key);

}  // namespace game
