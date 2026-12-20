// The game's movie (movie_player.cpp).

#pragma once

#include "game/guest_types.h"

namespace game {

// Movie::Movie (sub_820AE970): `set_up` holds the app interface and the file
// system. Returns `address`.
uint32_t MovieConstruct(guest::Guest& g, uint32_t address, const guest::u32_be* set_up);
// Movie::~Movie (sub_820AE8E0)
void MovieDestruct(guest::Guest& g, uint32_t address);

// The movies' player (Movies, the static class): Set (sub_820A4588, the
// player is `source`'s virtual 11), Clear (sub_820A45C0), Play (sub_820A45D0,
// by number), Start, Stop, Pause, Resume and Release (sub_820A4600 to
// sub_820A4660) and IsFinished (sub_820A4678, the player's state, 0 to 3).
void MoviesSet(guest::Guest& g, uint32_t source);
void MoviesClear();
void MoviesPlay(guest::Guest& g, uint32_t number);
void MoviesStart(guest::Guest& g);
void MoviesStop(guest::Guest& g);
void MoviesPause(guest::Guest& g);
void MoviesResume(guest::Guest& g);
void MoviesRelease(guest::Guest& g);
uint32_t MoviesState(guest::Guest& g);

}  // namespace game
