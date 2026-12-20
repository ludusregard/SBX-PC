// The minimap's helpers (minimap.cpp) other files call.

#pragma once

#include "game/guest_types.h"
#include "game/math.h"

namespace game {

struct CameraPass;
struct RaceRacer;
struct RaceRacers;
struct SceneryDrawPass;
struct SceneryManager;
struct Vehicle;

// Minimap::Draw (sub_820F5610), from subtick's wrapper.
void MinimapDraw(guest::Guest& g, SceneryManager* manager, SceneryDrawPass* draw_pass);

// Race::RacerVehicle (sub_8216E420): a racer slot's vehicle, null without the
// racers' manager.
Vehicle* RaceRacerVehicle(uint32_t number);
// Race::FindPlayerEntry (sub_8216E4B0): the player's racer entry (`first`:
// the first player's).
RaceRacer* RaceFindPlayerEntry(RaceRacers* racers, bool first);
// Primitive::RecordTransform (sub_82178EF8): the primitive's matrix (`world`,
// its first member) recorded for the pass. Returns the last slot.
uint32_t PrimitiveRecordTransform(guest::Guest& g, CameraPass* pass, Matrix* world);

}  // namespace game
