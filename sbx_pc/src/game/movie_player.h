// The game's movie (movie_player.cpp, --native_movie_player).

#pragma once

#include "game/guest_types.h"

namespace game {

// Movie::Movie (sub_820AE970): `set_up` holds the app interface and the file
// system. Returns `address`.
uint32_t MovieConstruct(guest::Guest& g, uint32_t address, const guest::u32_be* set_up);
// Movie::~Movie (sub_820AE8E0)
void MovieDestruct(guest::Guest& g, uint32_t address);

}  // namespace game
