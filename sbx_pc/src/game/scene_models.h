// Scene model: a car or traffic model in the car scene, its parts and its deferred build.

#pragma once

#include "game/guest_types.h"
#include "game/load_poll.h"
#include "game/math.h"
#include "game/scene_loads.h"

namespace game {

using guest::f32_be;
using guest::i32_be;
using guest::ptr;
using guest::u32_be;

// The scene model (pool 7 of the second set; 5,120 bytes).
struct SceneModel {
  static constexpr uint32_t kTraffic = 3;  // Record kind for a traffic car.

  uint8_t unknown_0[16];
  u32_be state;  // 3 while in use.
  u32_be slot;   // Index in pool 7; also its sound slot.
  uint8_t unknown_24[8];
  SceneModelRecord record;
  uint8_t unknown_4276[12];
  // Set by Car::TickUpdate: 1, 9 for a racer with controls bit 0x8; +16 in reverse,
  // +64 with controls bit 0x100; 65 or 1 when only its pose is kept.
  guest::be<uint64_t> draw_flags;
  // GarageStage::MakeModel's flag. Front end: interior ready. Race: set while drawn.
  u32_be unknown_4296;
  u32_be unknown_4300;  // Set by Car::TickUpdate when its viewport's camera is mode 1.
  Matrix transform;  // Accessory anchor's parent; the body's matrix in a race.
  Matrix wheel_mounts[4];  // Turned and steered, at the axle with its travel.
  Matrix wheel_spins[4];
  u32_be unknown_4880;     // 1 for a traffic model whose record's +16 is 0 or 7 (RaceScene::RemakeCarModel).
  i32_be wheel_blur[4];    // 0, 1 above 5 pi rad/s of spin, 2 above 10 pi.
  f32_be wheel_values[4];  // Vehicle's brake_fade_copy x 0.01.
  f32_be unknown_4916;  // Set by SceneModel::SetUp from the scene's kind.
  uint8_t unknown_4920[8];
  f32_be lid;  // GarageStage::Step: the stand pose's bonnet opening.
  uint8_t unknown_4932[12];
  Vector doors;  // GarageStage::Step: the stand pose's doors (y the opening, z a folding door's second stage).
  Vector unknown_4960;  // GarageStage::Step: the doors again.
  u32_be lights_on;    // GarageStage::SetLightsOn.
  f32_be light_value;  // 0.0 with the lights on, else the parts' light value.
  f32_be speed;  // km/h, each race tick.
  f32_be revs;
  f32_be boost;
  uint8_t unknown_4996[4];
  f32_be power;
  f32_be oil_temperature;
  f32_be water_temperature;
  uint8_t unknown_5012[4];
  u32_be unknown_5016;
  u32_be unknown_5020;  // 1 once the race's tick has posed it.
  u32_be unknown_5024;  // Set by SceneModel::SetUp.
  u32_be release_pending;  // Probably.
  u32_be second_wheels_added;
  u32_be ready;  // Everything loaded and applied; cleared to load again.
  u32_be build_pending;
  i32_be build_countdown;
  ptr<SceneCarModel> car_model;
  u32_be car_model_ready;
  u32_be decals_ready;
  ptr<SceneParts> parts;
  u32_be parts_ready;
  ptr<SceneInterior> interior;
  u32_be interior_ready;
  ptr<SceneCockpit> cockpit;  // Or 0.
  u32_be cockpit_ready;        // Set at once when there's no cockpit.
  ptr<SceneLights> lights;
  u32_be lights_ready;
  ptr<SceneTraffic> traffic;  // A traffic model's body.
  u32_be traffic_ready;
  ptr<SceneWheels> wheels;
  u32_be wheels_ready;
  ptr<SceneWheels> second_wheels;
  u32_be unknown_5112;
  ptr<CarScene> scene;
};
GUEST_OFFSET(SceneModel, slot, 20);
GUEST_OFFSET(SceneModel, record, 32);
GUEST_OFFSET(SceneModel, unknown_4296, 4296);
GUEST_OFFSET(SceneModel, draw_flags, 4288);
GUEST_OFFSET(SceneModel, transform, 4304);
GUEST_OFFSET(SceneModel, wheel_mounts, 4368);
GUEST_OFFSET(SceneModel, wheel_spins, 4624);
GUEST_OFFSET(SceneModel, wheel_blur, 4884);
GUEST_OFFSET(SceneModel, speed, 4984);
GUEST_OFFSET(SceneModel, unknown_5020, 5020);
GUEST_OFFSET(SceneModel, lid, 4928);
GUEST_OFFSET(SceneModel, doors, 4944);
GUEST_OFFSET(SceneModel, unknown_4960, 4960);
GUEST_OFFSET(SceneModel, unknown_4916, 4916);
GUEST_OFFSET(SceneModel, lights_on, 4976);
GUEST_OFFSET(SceneModel, unknown_5016, 5016);
GUEST_OFFSET(SceneModel, unknown_5024, 5024);
GUEST_OFFSET(SceneModel, release_pending, 5028);
GUEST_OFFSET(SceneModel, second_wheels_added, 5032);
GUEST_OFFSET(SceneModel, ready, 5036);
GUEST_OFFSET(SceneModel, build_countdown, 5044);
GUEST_OFFSET(SceneModel, car_model, 5048);
GUEST_OFFSET(SceneModel, decals_ready, 5056);
GUEST_OFFSET(SceneModel, parts, 5060);
GUEST_OFFSET(SceneModel, interior, 5068);
GUEST_OFFSET(SceneModel, cockpit, 5076);
GUEST_OFFSET(SceneModel, lights, 5084);
GUEST_OFFSET(SceneModel, traffic, 5092);
GUEST_OFFSET(SceneModel, wheels, 5100);
GUEST_OFFSET(SceneModel, second_wheels, 5108);
GUEST_OFFSET(SceneModel, scene, 5116);
GUEST_SIZE(SceneModel, 5120);

// Car sound asset ids per car block (traffic is block 47).
// A model block's engine sound record (EngineSoundRecords; game/table_refs.h).
struct CarSoundIds {
  u32_be tiers;  // The run of sets by tier (CarSounds::SetBanks).
  uint8_t unknown_4[4];
  u32_be second;  // By variant.
  u32_be first;   // By variant.
};
GUEST_SIZE(CarSoundIds, 16);

// Record defaults (each record's Reset) and SceneModelRecord's constructor.
void Record12Reset(Record12& record);
void CarRecordReset(SceneCarRecord& record);
void CarRecordSetW(SceneCarRecord& record);  // CarRecord::CarRecord.
void PartsRecordReset(PartsRecord& record);
void InteriorRecordReset(InteriorRecord& record);
void CockpitRecordReset(CockpitRecord& record);
void WheelsRecordReset(WheelsRecord& record);
void Pool4RecordReset(Pool4Record& record);
void SceneModelRecordReset(SceneModelRecord& record);
void SceneModelRecordInit(SceneModelRecord& record);

uint32_t AccessoriesGet();
uint32_t CarModelAllocPages(Guest& g, u32_be* out, uint32_t bytes);
uint32_t ScenePoolsSetUpB(Guest& g, CarScene* scene, uint32_t pool, uint32_t index,
                          uint32_t record);
uint32_t SceneModelApplyRecord(Guest& g, SceneModel* model);
void SceneModelReloadDecals(Guest& g, SceneModel* model);
// SceneModel::Update (sub_820D9E48)
void SceneModelUpdate(Guest& g, SceneModel* model);
// SceneModelRecord::Copy (sub_820DAF58)
void SceneModelRecordCopy(Guest& g, SceneModelRecord& to, const SceneModelRecord& from);
uint32_t SceneModelAddSecondWheels(Guest& g, SceneModel* model);
void SetCarModel(CarSceneObjectHead* object, uint32_t car_model);

}  // namespace game
