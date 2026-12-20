// The kind 6 race's results menu (kind6_menu.cpp).

#pragma once

#include "game/guest_types.h"
#include "game/race_screens.h"

#include <cstdint>

namespace game {

// Kind6Menu::Close (sub_82219EC8): the four movies finished.
void Kind6MenuClose(guest::Guest& g);
// Kind6Menu::Open (sub_8221C7D0): `record` the race's record (guest address).
void Kind6MenuOpen(guest::Guest& g, Kind6Menu* menu, uint32_t record);
// Kind6Menu::Draw (sub_8221CAE8).
void Kind6MenuDraw(guest::Guest& g, Kind6Menu* menu);
// Kind6Menu::Update (sub_8221CD70): the main page's answer.
uint32_t Kind6MenuUpdate(guest::Guest& g, Kind6Menu* menu);

}  // namespace game
