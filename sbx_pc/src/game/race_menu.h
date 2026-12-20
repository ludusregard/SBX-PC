// The career's race menu (race_menu.cpp).

#pragma once

#include "game/guest_types.h"

namespace game {

struct FrontEndScreen;

// RaceMenu::Init (sub_8218AC78): the menu's machine (the type 2 block's
// race_menu screen and the fields after it) given its transitions.
void RaceMenuInit(guest::Guest& g, FrontEndScreen* menu);

}  // namespace game
