// The car dealer (car_dealer.cpp) for native callers.

#pragma once

#include "game/guest_types.h"

namespace game {

struct FrontEndScreen;
struct MovieGroup;
struct SwatchRecord;

// CarDealer::StartFirstRace (sub_8217EBD8): leaving with an empty garage
// starts the career's first race.
void CarDealerStartFirstRace(guest::Guest& g);
// CarDealer::InitStates (sub_821837D0): the screen's machine.
void CarDealerInitStates(guest::Guest& g, FrontEndScreen* screen);
// Swatch::SetColor (sub_8217F160): the swatch row's pill gets the record's
// color (paint_swatches.cpp's wrapper).
void CarDealerSetSwatchColor(MovieGroup* row, const SwatchRecord* record);

}  // namespace game
