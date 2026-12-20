// The second set's point tables and model blocks (second_set.cpp): the calls
// native code makes by name.

#pragma once

#include "game/guest_types.h"
#include "game/scene_points.h"

namespace game {

// CockpitPoints::Find (sub_820DB8F8): the points in the six part models.
void CockpitPointsFind(guest::Guest& g, CockpitPoints* cockpit, const guest::u32_be* models);
// PartsPoints::Reset (sub_820DFC98) and Find (sub_820DFE00), of the scene's parts.
void PartsPointsReset(guest::Guest& g, SceneParts* scene);
void PartsPointsFind(guest::Guest& g, SceneParts* scene, const guest::u32_be* models);
// InteriorPoints::Find (sub_820E3228), of the scene's interior.
void InteriorPointsFind(guest::Guest& g, SceneInterior* scene, const guest::u32_be* models);
// TrafficPoints::Find (sub_820E54B8)
void TrafficPointsFind(guest::Guest& g, TrafficPoints* traffic, const guest::u32_be* models);
// SceneModelBlock::SceneModelBlock (sub_820D9DD0)
void SceneModelBlockConstruct(SceneModelBlock* block);

}  // namespace game
