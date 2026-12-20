// XACT's small constructors and getters (xact.cpp) that native code calls by
// name.

#pragma once

#include <cstdint>

namespace game {

struct MenuList;

// XACTWaveEntry::XACTWaveEntry (sub_82587918): the first word cleared. Other
// classes' constructors share it.
void ConstructXactWaveEntry(void* entry);
// MenuList::GetPreviousSelection (sub_8242B820; XACT shares it).
uint32_t MenuListPreviousSelection(const MenuList* list);

}  // namespace game
