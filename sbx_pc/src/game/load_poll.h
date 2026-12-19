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

}  // namespace game
