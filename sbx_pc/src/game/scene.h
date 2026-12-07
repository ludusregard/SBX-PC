// The car scene and its assets, as far as their constructors, destructor and
// release show them.

#pragma once

#include "game/guest_types.h"
#include "game/math.h"
#include "game/model.h"
#include "game/scene_loads.h"

namespace game {

using guest::i16_be;
using guest::u16_be;
using guest::u32_be;

struct AssetLoad {
  LoadSlot slot;
  XPR xpr;
  XPRList list;
};
GUEST_SIZE(AssetLoad, 68);

// A 20-byte record the assets clear when made.
struct AssetRecord {
  uint8_t unknown_0[3];
  uint8_t unknown_3;
  i16_be unknown_4[2];
  uint8_t unknown_8;
  uint8_t unknown_9;
  u16_be unknown_10[4];
  uint8_t unknown_18[2];
};
GUEST_SIZE(AssetRecord, 20);

struct SceneAssets {
  LoadSlot slot_0;
  XPR xpr_24;
  LoadSlot slot_48;
  LoadSlot slot_72;
  XPR xprs_96[2];
  XPRList lists_144[2];
  AssetLoad loads_184[3];
  LoadSlot slot_388;
  uint8_t unknown_412[4];
  PartModel part_416;
  LoadSlot slot_880;
  LoadSlot slot_904;
  AssetRecord record_928;
  u32_be pages_948;  // VirtualAlloc'd pages, freed by Release.
  AssetLoad loads_952[2];
  LoadSlot slots_1088[4];
  PartModel parts_1184[4];
  LoadSlot slots_3040[4];
  LoadSlot slots_3136[19];
  u32_be pages_3592[19];
  AssetRecord records_3668[19];
  LoadSlot slot_4048;
  LoadSlot slot_4072;
  PartModel part_4096;
  LoadSlot slots_4560[4];
  XPR xprs_4656[4];
  XPRList lists_4752[4];
};
GUEST_OFFSET(SceneAssets, loads_184, 184);
GUEST_OFFSET(SceneAssets, part_416, 416);
GUEST_OFFSET(SceneAssets, record_928, 928);
GUEST_OFFSET(SceneAssets, loads_952, 952);
GUEST_OFFSET(SceneAssets, parts_1184, 1184);
GUEST_OFFSET(SceneAssets, slots_3136, 3136);
GUEST_OFFSET(SceneAssets, pages_3592, 3592);
GUEST_OFFSET(SceneAssets, records_3668, 3668);
GUEST_OFFSET(SceneAssets, part_4096, 4096);
GUEST_OFFSET(SceneAssets, xprs_4656, 4656);
GUEST_OFFSET(SceneAssets, lists_4752, 4752);
GUEST_SIZE(SceneAssets, 4832);

struct LightCone {
  f32_be cos_inner;  // Of the half angle.
  f32_be cos_outer;
  f32_be falloff;  // 1 / (cos_inner - cos_outer)
  f32_be angle;  // Full angle, radians.
};
GUEST_SIZE(LightCone, 16);

// CarScene + 5200, set by CarScene::InitLighting.
struct CarSceneLighting {
  union {
    Vector vectors[17];  // CarScene's constructor sets each w to 1.0.
    struct {
      Vector unknown_0[11];
      LightCone cone_176;
      LightCone cone_192;
      Vector unknown_208[2];
      LightCone cone_240;
      Vector unknown_256;
    };
  };
  f32_be unknown_272;
};
GUEST_OFFSET(CarSceneLighting, cone_176, 176);
GUEST_OFFSET(CarSceneLighting, cone_240, 240);
GUEST_SIZE(CarSceneLighting, 276);

// [0x826B2B24] (CarScene::Create). Car parts load into load_buffer one at a time.
struct CarScene {
  static constexpr int kPools = 8;
  static constexpr int kModelPool = 7;

  u32_be state;      // 3 once set up; 4 in the teardown.
  u32_be model_set;  // 0 front end (set a), 1 race (set b).
  // Pool object counts (CarScene::SetUp).
  i32_be car_models;
  i32_be parts;
  i32_be interiors;
  i32_be cockpits;
  i32_be lights;
  i32_be wheels;
  i32_be scene_models;
  i32_be traffic;
  u32_be own_buffer;  // The record's load buffer (0: the archive's).
  u32_be own_buffer_size;
  u32_be teardown_ticks;
  uint8_t unknown_52[12];
  SceneAssets assets;
  PoolNodeList pools[kPools];  // The second pool set.
  ptr<ScenePoolSet> first_set;  // [0x826B2B20] when made.
  u32_be unknown_4996;  // CarScene::SetUp's r5 (cleared by CarScene::Create).
  u32_be unknown_5000;  // Set: SceneModel::Update leaves the accessories alone.
  u32_be unknown_5004;
  u32_be load_buffer;  // Cleared at the teardown when own_buffer is 0.
  u32_be load_buffer_size;
  uint8_t unknown_5016[104];
  Vector unknown_5120[5];  // Made with w = 1.0.
  CarSceneLighting lighting;
  uint8_t unknown_5476[12];
};
GUEST_OFFSET(CarScene, own_buffer, 40);
GUEST_OFFSET(CarScene, teardown_ticks, 48);
GUEST_OFFSET(CarScene, assets, 64);
GUEST_OFFSET(CarScene, pools, 4896);
GUEST_OFFSET(CarScene, first_set, 4992);
GUEST_OFFSET(CarScene, unknown_5000, 5000);
GUEST_OFFSET(CarScene, load_buffer, 5008);
GUEST_OFFSET(CarScene, unknown_5120, 5120);
GUEST_OFFSET(CarScene, lighting, 5200);
GUEST_SIZE(CarScene, 5488);

// CarScene::StartTeardown (sub_820C4B80)
void CarSceneStartTeardown(guest::Guest& g);

struct SceneSetUp {
  uint8_t unknown_0[36];
  u32_be unknown_36[2];
};
GUEST_OFFSET(SceneSetUp, unknown_36, 36);

}  // namespace game
