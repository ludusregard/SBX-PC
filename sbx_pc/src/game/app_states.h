// The app's state stack and layers (app_states.cpp): the calls other files make.

#pragma once

#include "game/guest_types.h"
#include "game/std_types.h"

namespace game {

// List::Clear (sub_82118900): every node freed, the list left empty.
void ListClear(guest::Guest& g, PtrList* list);

}  // namespace game
