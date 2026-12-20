// The car scene's ([0x826B2B24]) load poll: the second pool set's objects
// (scene_points.h's SceneParts, SceneInterior, etc.) finished once loaded.

#pragma once

#include "game/guest_types.h"
#include "game/math.h"
#include "game/model.h"
#include "game/scene.h"
#include "game/scene_loads.h"
#include "game/scene_points.h"

namespace game {

using guest::i32_be;
using guest::ptr;
using guest::u32_be;

struct SceneCarModel;

// The start of each second-set object.
struct CarSceneObjectHead {
  ScenePoolObjectHeader header;
  ptr<SceneCarModel> car_model;
};
GUEST_SIZE(CarSceneObjectHead, 28);

// Pool 0 of the second set.
struct SceneCarModel {
  ScenePoolObjectHeader header;
  ptr<CarModel> model;  // The first set's.
  uint8_t unknown_28[4];
  SceneCarRecord record;
  ptr<CarScene> scene;
  uint8_t unknown_3732[12];
};
GUEST_OFFSET(SceneCarModel, model, 24);
GUEST_OFFSET(SceneCarModel, record, 32);
GUEST_OFFSET(SceneCarModel, scene, 3728);
GUEST_SIZE(SceneCarModel, 3744);

using guest::Guest;

struct SceneModel;

uint32_t SceneModelPollLoad(Guest& g, SceneModel* model);
void SceneModelApplyPaint(Guest& g, SceneModel* model);
void SceneModelApplyWheelPaint(Guest& g, SceneModel* model);
uint32_t SceneModelApplyLightKit(Guest& g, SceneModel* model);
void ScenePartsBuild(Guest& g, SceneParts* parts);
uint32_t SceneInteriorSetGauges(Guest& g, SceneInterior* interior);
uint32_t WheelsSetRecord(Guest& g, Wheels* wheels, uint32_t record);
uint32_t WheelsSetCaliperTexture(Guest& g, Wheels* wheels);
uint32_t CarModelReady(CarModel* model);
// The second-set objects' Finish (SceneParts sub_820E2A30, SceneInterior
// sub_820E3D08, SceneCockpit sub_820DBC68, SceneLights sub_820DD6D8,
// SceneTraffic sub_820E5658, SceneWheels sub_820E6F10): 1 once finished.
uint32_t ScenePartsFinish(Guest& g, SceneParts* parts);
uint32_t SceneInteriorFinish(Guest& g, SceneInterior* interior);
uint32_t SceneCockpitFinish(Guest& g, SceneCockpit* cockpit);
uint32_t SceneLightsFinish(Guest& g, SceneLights* lights);
uint32_t SceneTrafficFinish(Guest& g, SceneTraffic* traffic);
uint32_t SceneWheelsFinish(Guest& g, SceneWheels* wheels);
// SceneLights::ApplyRecord (sub_820DC838): the 52-byte record.
void SceneLightsApplyRecord(Guest& g, SceneLights* lights, uint32_t record);
// Wheels::ApplyPalette (sub_820D8F68)
void WheelsApplyPalette(Guest& g, Wheels* wheels);
// SceneWheels::SetUpPoints (sub_820E84F0)
void SceneWheelsSetUpPoints(Guest& g, SceneWheels* wheels);
// SceneModel::ApplyPalettes (sub_820D9B68)
void SceneModelApplyPalettes(Guest& g, SceneModel* model);
// CarParts::SetVinylTextures (sub_820D6F88)
void CarPartsSetVinylTextures(Guest& g, CarParts* parts);

}  // namespace game
