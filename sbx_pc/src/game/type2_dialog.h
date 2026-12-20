// The type 2 and type 5 dialogs (type2_dialog.cpp): the calls other files make.

#pragma once

#include "game/front_end_screens.h"
#include "game/guest_types.h"

namespace game {

// Type2Dialog::TakesInput (sub_821843A0): true while the dialog takes input; a
// dialog just shown is marked asked.
bool Type2DialogTakesInput();
// Type2Dialog::Init and Type5Dialog::Init (sub_82185FE0, sub_82224508): the
// machine's state transitions.
void Type2DialogInit(guest::Guest& g, FrontEndScreen* machine);
void Type5DialogInit(guest::Guest& g, FrontEndScreen* machine);

}  // namespace game
