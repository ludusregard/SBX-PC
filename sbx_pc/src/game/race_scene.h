// The race scene object at [0x826C7D7C].

#pragma once

#include "game/game_modes.h"
#include "game/guest_types.h"
#include "game/math.h"
#include "game/scene_loads.h"

namespace game {

using guest::i32_be;
using guest::ptr;
using guest::u32_be;

struct SceneModel;  // scene_models.h
struct CarScene;    // scene.h

// `model` is in pool 7 of the car scene's second set; `pool_slot` its index
// there (-1 for none).
struct RaceSceneCar {
  ptr<SceneModel> model;
  uint8_t unknown_4[12];
  SceneModelRecord record;
  uint8_t unknown_4260[12];
  i32_be pool_slot;
  uint8_t unknown_4276[12];
};
GUEST_OFFSET(RaceSceneCar, record, 16);
GUEST_OFFSET(RaceSceneCar, pool_slot, 4272);
GUEST_SIZE(RaceSceneCar, 4288);

struct RaceLight {
  static constexpr uint32_t kDirectional = 1;
  static constexpr uint32_t kSpot = 2;

  u32_be kind;
  uint8_t unknown_4[12];
  Vector direction;  // kDirectional: uploaded normalized as a sun direction
  Vector level;
  Vector white;
  Vector spot;
  Vector cone;   // Cosines of the outer and inner angles.
};
GUEST_SIZE(RaceLight, 96);
GUEST_OFFSET(RaceLight, direction, 16);
GUEST_OFFSET(RaceLight, cone, 80);

struct RaceLights {
  static constexpr int kLights = 11;

  u32_be count;
  u32_be points;
  u32_be spots;
  uint8_t unknown_12[4];
  RaceLight lights[kLights];
  u32_be unknown_1072;
};
GUEST_OFFSET(RaceLights, lights, 16);
GUEST_OFFSET(RaceLights, unknown_1072, 1072);

// RaceScene +16, by vehicle.
struct SceneCars {
  static constexpr int kCars = 7;

  i32_be count;
  uint8_t unknown_4[12];
  RaceSceneCar cars[kCars];
  uint8_t unknown_30032[16];
};
GUEST_OFFSET(SceneCars, cars, 16);
GUEST_SIZE(SceneCars, 30048);

struct RaceScene {
  u32_be scenery;  // The course scenery's manager.
  uint8_t unknown_4[12];
  SceneCars cars;
  RaceLights lights;
  uint8_t unknown_31140[12];
  // The main view, then split screen's two; 0 when not made.
  u32_be screens[3];
  uint8_t unknown_31164[4];
};
GUEST_OFFSET(RaceScene, screens, 31152);
GUEST_SIZE(RaceScene, 31168);
GUEST_OFFSET(RaceScene, lights, 30064);

constexpr uint32_t kRaceScene = 0x826C7D7C;  // [it] the race scene

inline RaceScene* TheRaceScene() { return guest::At<RaceScene>(*guest::At<u32_be>(kRaceScene)); }

struct PostEffectObject {
  u32_be vtable;
};

}  // namespace game

namespace game {

// The post effects' state at [0x826B29C8].
struct PostEffectsState {
  uint8_t unknown_0[8];
  guest::u32_be split_screen;
};

namespace race_scene {

// RaceSceneMachine::Init (sub_8215B768)
void InitMachine(guest::Guest& g, RaceSceneMachine* machine);
// RaceScene::RaceScene (sub_8215B628, returns the scene), RaceScene::Create
// (sub_8215B698, the scene at [0x826C7D7C]), RaceLights::SetUp
// (sub_8215AF70) and RaceScene::SetEffectParams (sub_8228C9A8: the glows by
// `kind` and `index`, then the color filters), on the original's frames.
RaceScene* Construct(guest::Guest& g, RaceScene* scene);
void Create(guest::Guest& g);
void SetUpLights(guest::Guest& g, RaceLights* set);
void SetEffectParams(guest::Guest& g, int32_t kind, int32_t index);

}  // namespace race_scene

namespace race_update {

// Car::TickUpdate (sub_8215A788) and RaceLights::Update (sub_8215B000)
void TickUpdate(guest::Guest& g, SceneCars* cars);
void UpdateLights(guest::Guest& g, const RaceLights* lights);
// RaceScene::RemakeCarModel (sub_8215A0E0): false while the old model still
// loads; `paint` the paint pick.
bool RemakeCarModel(guest::Guest& g, CarScene* pools, RaceSceneCar* scene_car, Car* car,
                    int32_t paint);

}  // namespace race_update

// Race::SetUpCarScene (sub_8215A250; wrapped by the parking area's hook) and
// Race::DrawStep (sub_82159540; wrapped by subtick, src/subtick/game_messages.cpp).
void RaceSetUpCarScene(guest::Guest& g, SceneCars* cars);
void RaceDrawStep(guest::Guest& g, RaceScene* scene);

}  // namespace game
