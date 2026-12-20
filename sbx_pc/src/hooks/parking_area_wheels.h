// Garage wheels in the parking area (--parking_area_garage_wheels).

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace game {
struct SceneCars;
struct SceneModelBlock;
struct SceneWheels;
struct WheelPoints;
}  // namespace game

namespace hooks {

// Main thread. Whether the last car scene set up is the parking area's with
// garage (set a) wheels.
bool ParkingArea_GarageWheels();

// The car scene set-ups that take the flag down: the race's (sub_8215A250)
// and GarageStage's (StandScene::Create, sub_8217E9F0; `kind` its kind).
void SetUpRaceCarScene(guest::Guest& g, game::SceneCars* cars);
void CreateStandScene(guest::Guest& g, uint32_t kind);
// WheelPoints::SetUp (sub_820E8250) and SceneWheels::Draw (sub_820ECA60),
// with set a's wheels when the flag is up.
void WheelPointsSetUp(guest::Guest& g, game::WheelPoints* points);
void SceneWheelsDraw(guest::Guest& g, game::SceneWheels* wheels, game::SceneModelBlock* block);

}  // namespace hooks
