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
  uint8_t unknown_5016[8];
  u32_be current_pass;  // The camera pass the car draws use.
  u32_be ground_shadow_pass;  // The camera pass of the shadows on the ground (draw option 0x4).
  uint8_t unknown_5032[4];
  u32_be light_kit_pass;  // The camera pass of the light kits' draws (draw option 0x8).
  u32_be shadow_pass;  // The camera pass of the cars' shadow map.
  // The draw groups' render queue keys and draw kind the car draws use
  // (CarScene::DrawObjects puts them in [0x8296DD6C], [0x8296DD60] and
  // [0x8296DD68] for each car).
  u32_be group0_key;
  u32_be group1_key;
  u32_be draw_kind;
  u32_be ground_shadow_key;  // The render queue key of the ground shadow draws.
  uint8_t unknown_5060[16];
  u32_be light_kit_key;  // The render queue key of the light kits' draws.
  u32_be shadow_key;    // The render queue key the shadow draws use.
  u32_be draw_options;  // 0x100: the cars cast shadows; 0x2: the interior draws its depth.
  // The keys and kind those words held, put back after each car.
  u32_be saved_group0_key;
  u32_be saved_group1_key;
  u32_be saved_draw_kind;
  u32_be saved_depth_key;   // The depth keys while a shadow draw swaps them.
  u32_be saved_depth_key2;
  uint8_t unknown_5108[12];
  union {
    Vector unknown_5120[5];  // Made with w = 1.0.
    struct {
      Vector shadow_direction;  // Normalized (sub_820C4CB0).
      Matrix shadow_view;  // Into the shadow pass's view from the world.
    };
  };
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
GUEST_OFFSET(CarScene, current_pass, 5024);
GUEST_OFFSET(CarScene, ground_shadow_pass, 5028);
GUEST_OFFSET(CarScene, shadow_pass, 5040);
GUEST_OFFSET(CarScene, light_kit_pass, 5036);
GUEST_OFFSET(CarScene, light_kit_key, 5076);
GUEST_OFFSET(CarScene, ground_shadow_key, 5056);
GUEST_OFFSET(CarScene, shadow_key, 5080);
GUEST_OFFSET(CarScene, group0_key, 5044);
GUEST_OFFSET(CarScene, draw_kind, 5052);
GUEST_OFFSET(CarScene, draw_options, 5084);
GUEST_OFFSET(CarScene, saved_group0_key, 5088);
GUEST_OFFSET(CarScene, saved_draw_kind, 5096);
GUEST_OFFSET(CarScene, saved_depth_key, 5100);
GUEST_OFFSET(CarScene, shadow_view, 5136);
GUEST_OFFSET(CarScene, lighting, 5200);
GUEST_SIZE(CarScene, 5488);

// CarScene::StartTeardown (sub_820C4B80)
void CarSceneStartTeardown(guest::Guest& g);

struct SceneSetUp {
  uint8_t unknown_0[36];
  u32_be unknown_36[2];
};
GUEST_OFFSET(SceneSetUp, unknown_36, 36);

void CarSceneGetTga(guest::Guest& g, CarScene& scene, uint32_t header, u32_be* pixels);
void CarSceneLoadAssets(guest::Guest& g, CarScene& scene);
PoolNodeList* CarSceneList(CarScene* scene, uint32_t index);
// ScenePools::ReleaseB (sub_820C5A40): a pool object back to its pool, by index.
void ScenePoolsReleaseB(guest::Guest& g, CarScene* scene, uint32_t pool, int32_t index);
// CarScene::UpdateModels (sub_820C5818)
void CarSceneUpdateModels(guest::Guest& g, CarScene* scene);
int32_t CarScenePoolClaim(CarScene* scene, uint32_t pool);                   // sub_820C5868
PoolNode* CarScenePoolObject(CarScene* scene, uint32_t pool, int32_t index);  // sub_820C59D8
void ScaleMaterials(guest::Guest& g, game::Model* model, uint32_t shape, float factor);
bool CarSceneLoadsDone(guest::Guest& g, CarScene& scene);  // sub_820C5550
void CarSceneCreate(guest::Guest& g);                       // sub_820C8808
// CarScene::Update (sub_820C93A8): the adapter's wrapper (frame_state_diff.cpp)
// isn't run for native callers.
void CarSceneUpdate(guest::Guest& g);
// CarScene::DrawObjects (sub_820C5BA0; wrapped by frame_state_diff.cpp):
// `world` a world matrix or null. Returns what the original leaves in r3:
// camera pass 0's view-projection (from the last copy), or the scene when
// torn down; a menu handler (sub_8222C840) returns it as its own result.
uint32_t CarSceneDrawObjects(guest::Guest& g, CarScene* scene, const Matrix* world);
void CarSceneSetInteriorWord(CarScene* scene, uint32_t word);  // sub_820C8708
// CarScene::DrawStage (sub_820C8238): the stage model drawn at the origin
// when `draw` is set (the front end only).
void CarSceneDrawStage(guest::Guest& g, CarScene* scene, Matrix* world, bool draw);
// FreePagesIn (sub_820D0750): the pages a word holds freed (VirtualFree).
void FreePagesIn(guest::Guest& g, const u32_be* pages);

}  // namespace game
