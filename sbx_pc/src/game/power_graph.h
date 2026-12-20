// The power graphs (power_graph.cpp) for native callers.

#pragma once

#include "game/guest_types.h"

namespace game {

struct CarDealerEntry;
struct TuningScreen;

// TuningScreen::DrawPowerGraph (sub_821DD790)
void TuningScreenDrawPowerGraph(guest::Guest& g, TuningScreen* screen);
// CarList::DrawEntryPowerGraph (sub_8224E050) and DrawCarPowerGraph
// (sub_8224E0E0, a garage car's address).
void CarListDrawEntryPowerGraph(guest::Guest& g, CarDealerEntry* entry);
void CarListDrawCarPowerGraph(guest::Guest& g, uint32_t car);

struct CarData;  // physics.h

// PowerGraph::Draw (sub_8217A620): `x` the graph's left, `y` its base, from
// the car data's torque curve. Wrapped by subtick, which redraws it.
void PowerGraphDraw(guest::Guest& g, double x, double y, const CarData* car);

}  // namespace game
