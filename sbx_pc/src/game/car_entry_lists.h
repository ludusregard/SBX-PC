// The car lists past their room (John, 2026-12-12: car lists scroll, no
// hard cap). The dealer's lists and the car list (CarEntryList, 128 entries)
// and the online car pick (Type12CarList, 64) are a fixed table of entry
// pointers then a count, in the game's objects. With more cars than that the
// count goes on and the entries past the table live in an SBX-owned
// extension per list (keyed by the list's address; no game memory moved).
// Every reader of an entry goes through Entry: an index inside the table
// reads the table as the original did, so stock lists are the original's.

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace game::car_entry_lists {

// Entry `index` of the list at `list` whose table holds `room` entries: the
// table's word for an index inside it (or before it), the extension's past
// it (0 past the stored ones).
uint32_t Entry(uint32_t list, uint32_t room, uint32_t index);
// The list's count + 1, the entry stored at the old count (the table or the extension).
void Append(uint32_t list, uint32_t room, uint32_t entry);
// The list's count - 1, its last entry returned (from the table or the extension).
uint32_t Pop(uint32_t list, uint32_t room);

}  // namespace game::car_entry_lists
