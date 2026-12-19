// Native car scene (--native_scene): set-up, asset loads, updates, teardown,
// lighting and the cars' draws (CarScene::DrawObjects).

#include "game/accessories.h"
#include "game/scene.h"

#include "base/settings.h"
#include "game/car_models.h"
#include "game/command_list.h"
#include "game/course_scenery.h"
#include "game/load_poll.h"
#include "game/matrix_math.h"
#include "game/model.h"
#include "game/part_draws.h"
#include "game/race_camera.h"
#include "game/race_screens.h"
#include "game/race_setup.h"
#include "game/render_services.h"
#include "game/scene_models.h"
#include "game/vehicle.h"
#include "game/vector_unit.h"
#include "hooks/native_calls.h"
#include "subtick/tick_tags.h"

SBX_SETTING_BOOL(native_scene, true, "Overrides", "Scene", "Scene set-up, loads and teardown.");

namespace {
using game::CarSceneLoadsDone;
using game::ScaleMaterials;
using game::CarSceneLoadAssets;
using game::CarSceneGetTga;

using game::AssetLoad;
using guest::AddressOf;
using game::AssetRecord;
using game::CarScene;
using game::DeferredRelease;
using game::LoadSlot;
using game::PartModel;
using game::PoolNode;
using game::PoolNodeList;
using game::SceneAssets;
using game::ScenePoolSet;
using game::SceneSetUp;
using game::Vector;
using game::XPR;
using game::XPRList;
using guest::At;
using guest::Guest;
using guest::u16_be;
using guest::u32_be;

void ResetAssets(Guest& g, SceneAssets& a);
void InitLighting(Guest& g, game::CarSceneLighting& l);

bool On() { return SBX_GET(native_scene); }

constexpr uint32_t kMemRelease = 0x8000;
constexpr uint32_t kFirstSet = 0x826B2B20;  // Holds the first pool set's address.
constexpr uint32_t kCarScene = 0x826B2B24;  // Holds the car scene's address.
constexpr uint32_t kSceneDrawState = 0x825F180C;  // Set to 3 by each update.
constexpr uint32_t kTearingDown = 4;  // The scene's and the first set's state.

// As the assets' constructor makes it inline.
void ClearXPR(XPR& xpr) {
  xpr.header = 0;
  xpr.header_size = 0;
  xpr.data = 0;
  xpr.data_size = 0;
  xpr.records = 0;
  xpr.record_count = 0;
}

void ConstructList(Guest& g, XPRList& list) { game::XprListConstruct(g, &list, -1); }  // Reserved: 64.
void DestroyList(Guest& g, XPRList& list) { game::XprListDestruct(g, &list); }
void DestroyXPR(Guest& g, XPR& xpr) { game::XprFree(g, &xpr); }
void ConstructPart(Guest& g, PartModel& part) { (game::PartModelConstruct(g, &part)); }
void DestroyPart(Guest& g, PartModel& part) { game::PartModelDestruct(g, &part); }
void FreeSlot(Guest& g, LoadSlot& slot) { game::LoadSlotReleaseBuffer(g, &slot); }
void FreePages(Guest& g, u32_be& pages) {
  g.Call(sub_82292D70, uint32_t(pages), 0u, kMemRelease);  // VirtualFree
}

void ClearRecord(AssetRecord& record) {
  for (uint8_t& byte : record.unknown_0) {
    byte = 0;
  }
  record.unknown_4[0] = 0;
  record.unknown_4[1] = 0;
  record.unknown_8 = 0;
  for (u16_be& half : record.unknown_10) {
    half = 0;
  }
  record.unknown_18[0] = 0;
  record.unknown_18[1] = 0;
}

void ConstructLoad(Guest& g, AssetLoad& load) {
  ClearXPR(load.xpr);
  ConstructList(g, load.list);
}

// SceneAssets::~SceneAssets
void DestroyAssets(Guest& g, SceneAssets* assets) {
  for (int i = 3; i >= 0; i--) {
    DestroyList(g, assets->lists_4752[i]);
  }
  for (int i = 3; i >= 0; i--) {
    DestroyXPR(g, assets->xprs_4656[i]);
  }
  DestroyPart(g, assets->part_4096);
  for (int i = 3; i >= 0; i--) {
    DestroyPart(g, assets->parts_1184[i]);
  }
  for (int i = 1; i >= 0; i--) {
    DestroyList(g, assets->loads_952[i].list);
    DestroyXPR(g, assets->loads_952[i].xpr);
  }
  DestroyPart(g, assets->part_416);
  for (int i = 2; i >= 0; i--) {
    DestroyList(g, assets->loads_184[i].list);
    DestroyXPR(g, assets->loads_184[i].xpr);
  }
  DestroyList(g, assets->lists_144[1]);
  DestroyList(g, assets->lists_144[0]);
  DestroyXPR(g, assets->xprs_96[1]);
  DestroyXPR(g, assets->xprs_96[0]);
  DestroyXPR(g, assets->xpr_24);
}

// SceneAssets::Release
void ReleaseAssets(Guest& g, SceneAssets* assets) {
  FreeSlot(g, assets->slot_0);
  FreeSlot(g, assets->slot_48);
  FreeSlot(g, assets->slot_72);
  for (AssetLoad& load : assets->loads_184) {
    FreeSlot(g, load.slot);
  }
  FreeSlot(g, assets->slot_388);
  FreeSlot(g, assets->slot_880);
  FreeSlot(g, assets->slot_904);
  FreePages(g, assets->pages_948);
  for (AssetLoad& load : assets->loads_952) {
    FreeSlot(g, load.slot);
  }
  FreeSlot(g, assets->slot_4048);
  FreeSlot(g, assets->slot_4072);
  game::ModelRelease(g, &assets->part_4096.model);
  for (int i = 0; i < 4; i++) {
    FreeSlot(g, assets->slots_1088[i]);
    FreeSlot(g, assets->slots_3040[i]);
  }
  for (int i = 0; i < 19; i++) {
    FreeSlot(g, assets->slots_3136[i]);
    FreePages(g, assets->pages_3592[i]);
  }
  for (LoadSlot& slot : assets->slots_4560) {
    FreeSlot(g, slot);
  }
  ResetAssets(g, *assets);
}

// List::DeleteAll: the deleting destructor (flags 1) unlinks each object.
void DeleteAll(Guest& g, PoolNodeList* list) {
  while (PoolNode* node = list->first) {
    g.CallVirtual(node, guest::kDeletingDestructorSlot, 1);
  }
}

// Destructor with flags 0 (not freed), then the pages released.
void FreePoolObject(Guest& g, PoolNode* object) {
  g.CallVirtual(object, guest::kDeletingDestructorSlot, 0);
  g.Call(sub_82292D70, object, 0u, kMemRelease);  // VirtualFree
}

ScenePoolSet* FirstSet() { return At<ScenePoolSet>(*At<u32_be>(kFirstSet)); }
CarScene* TheCarScene() { return At<CarScene>(*At<u32_be>(kCarScene)); }

// ScenePools::StartTeardownA: run by the next two ScenePools::UpdateA calls.
void StartFirstSetTeardown() {
  FirstSet()->unknown_4 = kTearingDown;
  FirstSet()->teardown_ticks = 2;
}

// CarScene::StartTeardown: run by the next two CarScene::Update calls.
void StartTeardown(Guest& g) {
  if (TheCarScene() == nullptr) {
    return;
  }
  TheCarScene()->state = kTearingDown;
  TheCarScene()->teardown_ticks = 2;
  StartFirstSetTeardown();
  const uint32_t accessories = game::AccessoriesGet();  // Accessories::The
  game::AccessoriesReleaseAll(g, At<game::Accessories>(accessories));                  // Accessories::ReleaseAll
}

// ScenePools::DestroyA
void DestroyFirstSet(Guest& g, ScenePoolSet& set) {
  for (PoolNodeList& list : set.lists) {
    while (PoolNode* object = game::ListAt(&list, 0)) {
      FreePoolObject(g, object);
    }
  }
}

DeferredRelease& Release(const ScenePoolSet& set, int32_t index) {
  return *guest::Element<DeferredRelease>(set.releases.address, uint32_t(index));
}

// Frees a deferred release's two textures.
void FinishRelease(Guest& g, const ScenePoolSet& set, int32_t index) {
  game::TextureFree(g, &Release(set, index).words[0], &Release(set, index).words[1]);
  game::TextureFree(g, &Release(set, index).words[2], &Release(set, index).words[3]);
  for (int i = 0; i < 4; i++) {
    Release(set, index).words[i] = 0;
  }
}

int32_t ReleaseCount(const ScenePoolSet& set) { return (set.traffic_cars + set.car_models) * 4; }

// ScenePools::UpdateA: otherwise each pending release counts down and
// finishes at 0.
void UpdateFirstSet(Guest& g) {
  ScenePoolSet* set = FirstSet();
  if (set == nullptr) {
    return;
  }
  if (set->unknown_4 == kTearingDown) {
    if (set->teardown_ticks != 0) {
      set->teardown_ticks = set->teardown_ticks - 1;
      return;
    }
    DestroyFirstSet(g, *set);
    set = FirstSet();
    const int32_t count = ReleaseCount(*set);
    for (int32_t i = 0; i < count; i++) {
      if (int32_t(Release(*set, i).state) > 0) {
        FinishRelease(g, *set, i);
      }
    }
    g.Call(sub_82292D70, FirstSet()->releases.address, 0u, kMemRelease);  // VirtualFree
    g.Call(sub_82292D70, *At<u32_be>(kFirstSet), 0u, kMemRelease);  // VirtualFree
    *At<u32_be>(kFirstSet) = 0;
    return;
  }
  const int32_t count = ReleaseCount(*set);
  for (int32_t i = 0; i < count; i++) {
    if (int32_t(Release(*set, i).state) <= 0) {
      continue;
    }
    Release(*set, i).state = Release(*set, i).state - 1;
    if (Release(*set, i).state == 0) {
      FinishRelease(g, *set, i);
    }
  }
}


// ScenePools::DestroyB
void DestroySecondSet(Guest& g, CarScene& scene) {
  CarSceneLoadsDone(g, scene);  // The answer isn't read.
  for (PoolNodeList& list : scene.pools) {
    while (PoolNode* object = game::ListAt(&list, 0)) {
      FreePoolObject(g, object);
    }
  }
}

// CarScene::SetInteriorWord
void SetInteriorWord(CarScene& scene, uint32_t word) {
  PoolNodeList& models = scene.pools[CarScene::kModelPool];
  const int32_t count = int32_t(models.count);
  for (int32_t i = 0; i < count; i++) {
    game::SceneModel* model = reinterpret_cast<game::SceneModel*>(game::ListAt(&models, i));
    if (model->interior_ready != 0) {
      model->interior->accessory_word = word;
    }
  }
}

// CarScene::~CarScene
void DestroyCarScene(Guest& g, CarScene& scene, bool free) {
  for (int i = CarScene::kPools - 1; i >= 0; i--) {
    DeleteAll(g, &scene.pools[i]);
  }
  DestroyAssets(g, &scene.assets);
  if (free) {
    g.Call(sub_8258C868, &scene);  // operator delete
  }
}

// CarScene::Update
void UpdateCarScene(Guest& g) {
  CarScene* scene = TheCarScene();
  if (scene != nullptr) {
    if (scene->state == kTearingDown) {
      if (scene->teardown_ticks != 0) {
        scene->teardown_ticks = scene->teardown_ticks - 1;
      } else {
        DestroySecondSet(g, *scene);
        if (TheCarScene()->own_buffer == 0) {
          TheCarScene()->load_buffer = 0;
        }
        ReleaseAssets(g, &TheCarScene()->assets);
        DestroyCarScene(g, *TheCarScene(), false);
        g.Call(sub_82292D70, TheCarScene(), 0u, kMemRelease);  // VirtualFree
        *At<u32_be>(kCarScene) = 0;
      }
    } else {
      game::CarSceneUpdateModels(g, scene);
      *At<u32_be>(kSceneDrawState) = 3;
    }
  }
  UpdateFirstSet(g);
  if (TheCarScene() == nullptr) {
    const uint32_t accessories = game::AccessoriesGet();  // Accessories::The
    if (accessories != 0) {
      game::AccessoriesDestroy(g);  // Accessories::Destroy
    }
  }
}

// SceneAssets::SceneAssets
void ConstructAssets(Guest& g, SceneAssets* assets) {
  ClearXPR(assets->xpr_24);
  for (XPR& xpr : assets->xprs_96) {
    ClearXPR(xpr);
  }
  for (XPRList& list : assets->lists_144) {
    ConstructList(g, list);
  }
  for (AssetLoad& load : assets->loads_184) {
    ConstructLoad(g, load);
  }
  ConstructPart(g, assets->part_416);
  ClearRecord(assets->record_928);
  for (AssetLoad& load : assets->loads_952) {
    ConstructLoad(g, load);
  }
  for (PartModel& part : assets->parts_1184) {
    ConstructPart(g, part);
  }
  for (AssetRecord& record : assets->records_3668) {
    ClearRecord(record);
  }
  ConstructPart(g, assets->part_4096);
  for (XPR& xpr : assets->xprs_4656) {
    ClearXPR(xpr);
  }
  for (XPRList& list : assets->lists_4752) {
    ConstructList(g, list);
  }
}

// CarScene::CarScene
void ConstructCarScene(Guest& g, CarScene* scene) {
  scene->own_buffer = 0;
  scene->own_buffer_size = 0;
  ConstructAssets(g, &scene->assets);
  for (PoolNodeList& pool : scene->pools) {
    pool.first = nullptr;
    pool.count = 0;
  }
  for (Vector& v : scene->unknown_5120) {
    v.w = 1.0f;
  }
  for (Vector& v : scene->lighting.vectors) {
    v.w = 1.0f;
  }
}

// CarScene::Create
void CreateCarScene(Guest& g) {
  constexpr uint32_t kSceneBytes = 5488;
  constexpr uint32_t kMemCommit = 0x1000, kPageReadWrite = 4;
  constexpr uint32_t kDrawValueA = 0x825F1804, kDrawValueB = 0x825F1808;
  constexpr float kAccessoryScale = 0.0833333358f;  // The image's 0x82002FC8.
  const uint32_t block = g.Call(sub_82292DD8, 0u, kSceneBytes, kMemCommit, kPageReadWrite);  // VirtualAlloc
  *At<u32_be>(kCarScene) = block;
  if (block != 0) {
    ConstructCarScene(g, At<CarScene>(block));
  }
  CarScene* scene = At<CarScene>(*At<u32_be>(kCarScene));
  scene->state = 0;
  *At<u32_be>(kDrawValueA) = 167;
  *At<u32_be>(kDrawValueB) = 270;
  game::ScenePoolsMakeA(g);
  scene->first_set.address = *At<u32_be>(kFirstSet);
  InitLighting(g, scene->lighting);
  ResetAssets(g, scene->assets);
  scene->unknown_4996 = 0;
  scene->unknown_5000 = 0;
  scene->unknown_5004 = 0;
  g.Call(sub_820D1F78);
  game::AccessoriesCreate(g);
  guest::StackFrame frame(g.ctx, 128);
  Vector* scale = At<Vector>(frame.Local(80));
  scale->x = kAccessoryScale;
  scale->y = kAccessoryScale;
  scale->z = kAccessoryScale;
  scale->w = 1.0f;
  const uint32_t accessories = game::AccessoriesGet();
  game::AccessoriesSetScale(At<game::Accessories>(accessories), scale);              // Accessories::SetScale
}

// --- Assets ---

void ReleaseXpr(Guest& g, XPR& xpr) { game::XprFree(g, &xpr); }
void ClearXprList(Guest& g, XPRList& list) { g.CallVirtual(&list, game::XPRList::kResetSlot); }
void ReleaseModel(Guest& g, PartModel& part) { game::ModelRelease(g, &part.model); }
void ResetAssetLoad(Guest& g, AssetLoad& load) {
  game::LoadSlotReset(&load.slot);
  ReleaseXpr(g, load.xpr);
  ClearXprList(g, load.list);
}

// SceneAssets::Reset: in the assets' order.
void ResetAssets(Guest& g, SceneAssets& a) {
  game::LoadSlotReset(&a.slot_0);
  ReleaseXpr(g, a.xpr_24);
  for (int k = 0; k < 2; k++) {
    game::LoadSlotReset(k == 0 ? &a.slot_48 : &a.slot_72);
    ReleaseXpr(g, a.xprs_96[k]);
    ClearXprList(g, a.lists_144[k]);
  }
  for (AssetLoad& load : a.loads_184) {
    ResetAssetLoad(g, load);
  }
  game::LoadSlotReset(&a.slot_388);
  ReleaseModel(g, a.part_416);
  game::LoadSlotReset(&a.slot_880);
  game::LoadSlotReset(&a.slot_904);
  a.pages_948 = 0;
  for (AssetLoad& load : a.loads_952) {
    ResetAssetLoad(g, load);
  }
  game::LoadSlotReset(&a.slot_4048);
  game::LoadSlotReset(&a.slot_4072);
  ReleaseModel(g, a.part_4096);
  for (int k = 0; k < 4; k++) {
    game::LoadSlotReset(&a.slots_1088[k]);
    ReleaseModel(g, a.parts_1184[k]);
    game::LoadSlotReset(&a.slots_3040[k]);
  }
  for (int k = 0; k < 19; k++) {
    game::LoadSlotReset(&a.slots_3136[k]);
    a.pages_3592[k] = 0;
  }
  for (int k = 0; k < 4; k++) {
    game::LoadSlotReset(&a.slots_4560[k]);
    ReleaseXpr(g, a.xprs_4656[k]);
    ClearXprList(g, a.lists_4752[k]);
  }
}

// --- Loads ---

constexpr uint32_t kOnFileLoaded = 0x820C5088;  // CarScene::OnFileLoaded

void MakeListedXpr(Guest& g, XPR& xpr, XPRList& list, uint32_t file) {
  g.Call(sub_8257C880, &xpr, file);  // XPR::Create
  g.CallVirtual(&list, game::XPRList::kSetSlot, 0, &xpr);  // Insert at 0.
}

// TGA::CreateImage is car_models.cpp's, called through its address.
void MakeImage(Guest& g, AssetRecord& record, const LoadSlot& slot, uint32_t file, u32_be& pages) {
  guest::StackFrame frame(g.ctx, 96);
  const uint32_t data = frame.Local(80);
  *At<u32_be>(data) = file;
  game::TgaCreateImage(g, reinterpret_cast<game::TGAHeader*>(&record), slot.unknown_8, file, &pages);
}

bool Is(const LoadSlot& slot, uint32_t request) { return uint32_t(int32_t(slot.unknown_4)) == request; }

// CarScene::OnFileLoaded: slots that only hold a file for the next slot's
// model are just marked arrived.
void OnFileLoaded(Guest& g, uint32_t request, uint32_t file, CarScene& scene) {
  constexpr float kBrighten = 1.0f;  // 0x82000A20
  SceneAssets& a = scene.assets;
  auto done = [&](LoadSlot& slot) {
    game::LoadSlotReleaseBuffer(g, &slot);
    slot.state = LoadSlot::kArrived;
  };
  auto listed = [&](LoadSlot& slot, XPR& xpr, XPRList& list) {
    MakeListedXpr(g, xpr, list, file);
    done(slot);
  };
  if (Is(a.slot_0, request)) {
    g.Call(sub_8257C880, &a.xpr_24, file);  // XPR::Create
    done(a.slot_0);
    return;
  }
  for (int k = 0; k < 2; k++) {
    LoadSlot& slot = k == 0 ? a.slot_48 : a.slot_72;
    if (Is(slot, request)) {
      listed(slot, a.xprs_96[k], a.lists_144[k]);
      return;
    }
  }
  for (AssetLoad& load : a.loads_184) {
    if (Is(load.slot, request)) {
      listed(load.slot, load.xpr, load.list);
      return;
    }
  }
  if (Is(a.slot_388, request)) {
    a.slot_388.state = LoadSlot::kArrived;
    return;
  }
  if (Is(a.slot_880, request)) {
    game::ModelLoad(g, &a.part_416.model, a.slot_388.block, file);
    game::LoadSlotReleaseBuffer(g, &a.slot_388);
    game::LoadSlotReleaseBuffer(g, &a.slot_880);
    const int32_t shapes = a.part_416.model.shape_count;
    a.slot_880.state = LoadSlot::kArrived;
    for (int32_t i = 0; i < shapes; i++) {
      ScaleMaterials(g, &a.part_416.model, uint32_t(i), kBrighten);
    }
    return;
  }
  if (Is(a.slot_904, request)) {
    MakeImage(g, a.record_928, a.slot_904, file, a.pages_948);
    done(a.slot_904);
    return;
  }
  for (AssetLoad& load : a.loads_952) {
    if (Is(load.slot, request)) {
      listed(load.slot, load.xpr, load.list);
      return;
    }
  }
  for (int k = 0; k < 4; k++) {
    if (Is(a.slots_1088[k], request)) {
      a.slots_1088[k].state = LoadSlot::kArrived;
      return;
    }
    if (Is(a.slots_3040[k], request)) {
      game::ModelLoad(g, &a.parts_1184[k].model, a.slots_1088[k].block, file);
      game::LoadSlotReleaseBuffer(g, &a.slots_1088[k]);
      done(a.slots_3040[k]);
      return;
    }
  }
  for (int k = 0; k < 19; k++) {
    if (Is(a.slots_3136[k], request)) {
      MakeImage(g, a.records_3668[k], a.slots_3136[k], file, a.pages_3592[k]);
      done(a.slots_3136[k]);
      return;
    }
  }
  if (Is(a.slot_4048, request)) {
    a.slot_4048.state = LoadSlot::kArrived;
    return;
  }
  if (Is(a.slot_4072, request)) {
    game::ModelLoad(g, &a.part_4096.model, a.slot_4048.block, file);
    game::LoadSlotReleaseBuffer(g, &a.slot_4048);
    done(a.slot_4072);
    return;
  }
  for (int k = 0; k < 4; k++) {
    if (Is(a.slots_4560[k], request)) {
      listed(a.slots_4560[k], a.xprs_4656[k], a.lists_4752[k]);
      return;
    }
  }
}


// --- Lighting ---

// The C runtime's cos, recompiled.
float Cosine(Guest& g, double angle) {
  g.ctx.f1.f64 = angle;
  g.Call(sub_8258E218);  // cos
  g.ctx.fpscr.disableFlushMode();
  return float(g.ctx.f1.f64);
}

// From the image's half angles (doubles).
game::LightCone MakeCone(Guest& g, uint32_t inner, uint32_t outer, float angle) {
  const float cos_inner = Cosine(g, *At<guest::be<double>>(inner));
  const float cos_outer = Cosine(g, *At<guest::be<double>>(outer));
  game::LightCone cone;
  cone.cos_inner = cos_inner;
  cone.cos_outer = cos_outer;
  cone.falloff = 1.0f / (cos_inner - cos_outer);
  cone.angle = angle;
  return cone;
}

Vector Vec(float x, float y, float z, float w) {
  Vector v;
  v.x = x;
  v.y = y;
  v.z = z;
  v.w = w;
  return v;
}

// CarScene::InitLighting: three spot cones, 2.5 degrees inside and 50, 40 and
// 35 outside.
void InitLighting(Guest& g, game::CarSceneLighting& l) {
  // Half angles in radians (doubles in the image).
  constexpr uint32_t kInner = 0x82002FC0, kOuterA = 0x82002FB8, kOuterB = 0x82002FA8,
                     kOuterC = 0x82002F98;
  l.unknown_0[0] = Vec(2.5f, 2.5f, 2.5f, 1.0f);
  l.unknown_0[1] = Vec(5.0f, 5.0f, 5.0f, 1.0f);
  l.unknown_0[2] = Vec(0.25f, 0.25f, 0.25f, 0.0f);
  l.unknown_0[3] = Vec(4.0f, 4.0f, 4.0f, 1.0f);
  l.unknown_0[4] = Vec(0.3f, 0.3f, 0.3f, 1.0f);
  l.unknown_0[5] = Vec(0.2f, 0.2f, 0.2f, 0.0f);
  l.unknown_0[6] = Vec(2.0f, 2.0f, 2.0f, 1.0f);
  l.unknown_0[7] = Vec(5.0f, 5.0f, 5.0f, 5.0f);
  l.unknown_0[8] = Vec(0.8f, 0.6f, 0.0f, 1.0f);
  l.unknown_0[9] = Vec(1.0f, -0.1f, 0.0f, 0.0f);
  l.unknown_0[10] = Vec(1.0f, 0.0f, 0.0f, 0.0f);
  l.cone_176 = MakeCone(g, kInner, kOuterA, 1.74532926f);
  l.cone_192 = MakeCone(g, kInner, kOuterB, 1.39626336f);
  l.unknown_208[0] = Vec(0.0005f, 0.01f, 1.0f, 1.0f);
  l.unknown_208[1] = Vec(0.0001f, 0.005f, 1.0f, 1.0f);
  l.cone_240 = MakeCone(g, kInner, kOuterC, 1.22173047f);
  l.unknown_256 = Vec(0.0002f, 0.01f, 1.0f, 1.0f);
  l.unknown_272 = 0.04f;
}

// sub_820C4DB0: the car model set a draw uses: `set` when given; otherwise
// in a system link race with the second car model in use (Race::AddRacer's
// 2), set 1 while the link list isn't in use, else 0.
uint32_t CarDrawModelSet(uint32_t set) {
  if (set != 0) {
    return set;
  }
  const game::RaceData* race = At<game::RaceData>(*At<u32_be>(game::kRaceData));
  if (race->play_mode != game::RaceData::kPlaySystemLink ||
      race->racers.unknown_444768[1] != 2) {
    return 0;
  }
  return At<game::SystemLinkMode>(game::kSystemLinkMode)->list_in_use == 0 ? 1 : 0;
}

// sub_820C4CB0 (CarScene::DrawObjects'): the shadow view looking along
// `direction` (normalized the vector unit's way) from `distance` back from
// the origin: the identity rotation, the position -distance * direction.
void SetShadowView(Guest& g, CarScene* scene, const Vector* direction, double distance) {
  constexpr uint32_t kIdentity = 96;  // The frame's identity matrix, copied in.
  guest::StackFrame frame(g.ctx, 192);
  game::vu::VectorFloats(g);
  const game::vu::Vec unit =
      game::vu::Normalize(game::vu::Load(*At<Vector>(AddressOf(direction) & ~0xFu)));
  game::Matrix* identity = At<game::Matrix>(frame.Local(kIdentity));
  identity->right = Vec(1.0f, 0.0f, 0.0f, 0.0f);
  identity->up = Vec(0.0f, 1.0f, 0.0f, 0.0f);
  identity->forward = Vec(0.0f, 0.0f, 1.0f, 0.0f);
  identity->position = Vec(0.0f, 0.0f, 0.0f, 1.0f);
  game::vu::Store(scene->shadow_direction, unit);
  g.Call(sub_8258CB90, &scene->shadow_view, identity, 64u);  // memcpy
  game::vu::ScalarFloats(g);
  const double back = -distance;
  const Vector& d = scene->shadow_direction;
  scene->shadow_view.position = Vec(float(double(d.x) * back), float(double(d.y) * back),
                                    float(double(d.z) * back), 1.0f);
}

}  // namespace

void game::CarSceneStartTeardown(Guest& g) { StartTeardown(g); }

#define SBX_SCENE_FALLBACK(name) \
  REX_FUNC_PROLOGUE();           \
  if (!On()) {                   \
    __imp__##name(ctx, base);    \
    return;                      \
  }                              \
  Guest g(ctx, base);

namespace game {

}  // namespace game

// sub_820C4DB0: r3 the requested model set.
extern "C" REX_FUNC(sub_820C4DB0) {
  SBX_SCENE_FALLBACK(sub_820C4DB0)
  ctx.r3.u64 = CarDrawModelSet(ctx.r3.u32);
}

// sub_820C4CB0: r3 a car scene's +5024 (its current pass), r4 the
// direction, f1 the distance.
extern "C" REX_FUNC(sub_820C4CB0) {
  SBX_SCENE_FALLBACK(sub_820C4CB0)
  constexpr uint32_t kCurrentPassOffset = 5024;
  SetShadowView(g, At<CarScene>(ctx.r3.u32 - kCurrentPassOffset), At<Vector>(ctx.r4.u32),
                ctx.f1.f64);
}

namespace game {

// CarScene::GetTga: the 20-byte TGA header and the pixels' address.
void CarSceneGetTga(Guest& g, CarScene& scene, uint32_t header, u32_be* pixels) {
  g.Call(sub_8258CB90, header, &scene.assets.record_928, uint32_t(sizeof(AssetRecord)));  // memcpy
  *pixels = scene.assets.pages_948;
}

// CarScene::LoadAssets
void CarSceneLoadAssets(Guest& g, CarScene& scene) {
  SceneAssets& a = scene.assets;
  const uint32_t context = AddressOf(&scene);
  auto shared = [&](LoadSlot& slot, uint32_t id) {
    game::LoadSlotLoadShared(g, &slot, id, context, kOnFileLoaded);
  };
  auto own = [&](LoadSlot& slot, uint32_t id) { game::LoadSlotLoad(g, &slot, id, context, kOnFileLoaded); };
  const bool front_end = scene.model_set == 0;
  shared(a.slot_48, 585);
  if (front_end || scene.unknown_4996 != 0) {
    shared(a.slot_0, 140);
  }
  shared(a.loads_184[0].slot, 887);
  shared(a.loads_184[1].slot, 143);
  shared(a.loads_184[2].slot, 144);
  own(a.slot_388, 141);
  shared(a.slot_880, 142);
  shared(a.slot_904, 145);
  shared(a.loads_952[0].slot, 105);
  shared(a.loads_952[1].slot, 106);
  if (front_end) {
    own(a.slot_4048, 107);
    shared(a.slot_4072, 108);
  }
  for (uint32_t k = 0; k < 4; k++) {
    own(a.slots_1088[k], (front_end ? 128 : 132) + k);
    shared(a.slots_3040[k], 136 + k);
  }
  for (uint32_t k = 0; k < 19; k++) {
    shared(a.slots_3136[k], 109 + k);
  }
  for (uint32_t k = 0; k < 4; k++) {
    shared(a.slots_4560[k], (front_end ? 97 : 101) + k);
  }
}

// A part model's brightening (sub_820D16B0): group 1 materials below kBright.
void ScaleMaterials(Guest& g, game::Model* model, uint32_t shape, float factor) {
  constexpr float kBright = 1.1f;  // 0x82002C94
  if (model == nullptr) {
    return;
  }
  game::MaterialCount(model, shape, 0);  // Asked first, the answer unused.
  const int32_t count = int32_t(game::MaterialCount(model, shape, 1));
  for (int32_t i = 0; i < count; i++) {
    game::Material* m = game::ModelMaterial(model, shape, uint32_t(i), 1);
    g.ctx.fpscr.disableFlushMode();
    if (m->vertex_color.x < kBright) {
      m->vertex_color.x = m->vertex_color.x * factor;
      m->vertex_color.y = m->vertex_color.y * factor;
      m->vertex_color.z = m->vertex_color.z * factor;
    }
    m->vertex_color.w = 1.0f;
    m->blend = 2;
  }
}

// CarScene::LoadsDone: only some of the asset slots are checked.
bool CarSceneLoadsDone(Guest& g, CarScene& scene) {
  // load_poll.cpp's, called through their addresses.
  Guest::Function* const kFinishers[] = {
      nullptr,       // Car models: their own test.
      sub_820E2A30,  // SceneParts::Finish
      sub_820DBC68,  // SceneCockpit::Finish
      sub_820E3D08,  // SceneInterior::Finish
      sub_820DD6D8,  // SceneLights::Finish
      sub_820E6F10,  // SceneWheels::Finish
      sub_820E5658,  // SceneTraffic::Finish
      nullptr,       // Scene models: their pending build.
  };
  const SceneAssets& a = scene.assets;
  for (const LoadSlot* slot : {&a.slot_0, &a.slot_48, &a.slot_72, &a.loads_184[0].slot, &a.slot_388,
                               &a.slot_880, &a.slot_4072, &a.slots_4560[3]}) {
    if (slot->state == LoadSlot::kLoading) {
      return false;
    }
  }
  for (int pool = 0; pool < CarScene::kPools; pool++) {
    const game::PoolNodeList& list = scene.pools[pool];
    for (int32_t i = 0; i < int32_t(uint32_t(list.count)); i++) {
      game::PoolNode* node = game::ListAt(&list, i);
      const uint32_t object = AddressOf(node);
      if (At<game::ScenePoolObjectHeader>(object)->state != game::ScenePoolObjectHeader::kInUse) {
        continue;
      }
      if (pool == 0) {
        game::CarModel* model = At<game::SceneCarModel>(object)->model;
        if ((game::CarModelReady(model)) == 0 || model->loads.decals_state == LoadSlot::kLoading) {  // CarModel::IsReady
          return false;
        }
      } else if (pool == CarScene::kModelPool) {
        if (At<game::SceneModel>(object)->build_pending != 0) {
          return false;
        }
      } else if (g.Call(kFinishers[pool], object) == 0) {
        return false;
      }
    }
  }
  return true;
}

}  // namespace game

// SceneSetUp::SceneSetUp
extern "C" REX_FUNC(sub_820D0AE0) {
  SBX_SCENE_FALLBACK(sub_820D0AE0)
  SceneSetUp* setup = At<SceneSetUp>(ctx.r3.u32);
  setup->unknown_36[0] = 0;
  setup->unknown_36[1] = 0;
}

// FreePagesIn: r3 a word holding pages.
extern "C" REX_FUNC(sub_820D0750) {
  SBX_SCENE_FALLBACK(sub_820D0750)
  g.Call(sub_82292D70, *At<u32_be>(ctx.r3.u32), 0u, kMemRelease);  // VirtualFree
}

// SceneAssets::SceneAssets
extern "C" REX_FUNC(sub_820C4E00) {
  SBX_SCENE_FALLBACK(sub_820C4E00)
  const uint32_t address = ctx.r3.u32;
  ConstructAssets(g, At<SceneAssets>(address));
  ctx.r3.u64 = address;
}

// CarScene::CarScene
extern "C" REX_FUNC(sub_820C8760) {
  SBX_SCENE_FALLBACK(sub_820C8760)
  const uint32_t address = ctx.r3.u32;
  ConstructCarScene(g, At<CarScene>(address));
  ctx.r3.u64 = address;
}

// CarScene::Create
extern "C" REX_FUNC(sub_820C8808) {
  SBX_SCENE_FALLBACK(sub_820C8808)
  CreateCarScene(g);
}

// List::~List
extern "C" REX_FUNC(sub_82579750) {
  SBX_SCENE_FALLBACK(sub_82579750)
  DeleteAll(g, At<PoolNodeList>(ctx.r3.u32));
}

// List::DeleteAll
extern "C" REX_FUNC(sub_825795A8) {
  SBX_SCENE_FALLBACK(sub_825795A8)
  DeleteAll(g, At<PoolNodeList>(ctx.r3.u32));
}

// SceneAssets::~SceneAssets
extern "C" REX_FUNC(sub_820C4F58) {
  SBX_SCENE_FALLBACK(sub_820C4F58)
  DestroyAssets(g, At<SceneAssets>(ctx.r3.u32));
}

// SceneAssets::Release
extern "C" REX_FUNC(sub_820C4A80) {
  SBX_SCENE_FALLBACK(sub_820C4A80)
  ReleaseAssets(g, At<SceneAssets>(ctx.r3.u32));
}

// ScenePools::StartTeardownA
extern "C" REX_FUNC(sub_820C3A90) {
  SBX_SCENE_FALLBACK(sub_820C3A90)
  StartFirstSetTeardown();
}

// CarScene::StartTeardown
extern "C" REX_FUNC(sub_820C4B80) {
  SBX_SCENE_FALLBACK(sub_820C4B80)
  StartTeardown(g);
}

// ScenePools::DestroyA
extern "C" REX_FUNC(sub_820C3B08) {
  SBX_SCENE_FALLBACK(sub_820C3B08)
  DestroyFirstSet(g, *At<ScenePoolSet>(ctx.r3.u32));
}

// ScenePools::UpdateA
extern "C" REX_FUNC(sub_820C3BB0) {
  SBX_SCENE_FALLBACK(sub_820C3BB0)
  UpdateFirstSet(g);
}

// ScenePools::DestroyB
extern "C" REX_FUNC(sub_820C5768) {
  SBX_SCENE_FALLBACK(sub_820C5768)
  DestroySecondSet(g, *At<CarScene>(ctx.r3.u32));
}

// CarScene::GetTga
extern "C" REX_FUNC(sub_820C4C60) {
  SBX_SCENE_FALLBACK(sub_820C4C60)
  const uint32_t header = ctx.r4.u32;
  CarSceneGetTga(g, *At<CarScene>(ctx.r3.u32), header, At<u32_be>(ctx.r5.u32));
}

// CarScene::SetInteriorWord
extern "C" REX_FUNC(sub_820C8708) {
  SBX_SCENE_FALLBACK(sub_820C8708)
  SetInteriorWord(*At<CarScene>(ctx.r3.u32), ctx.r4.u32);
}

// CarScene::~CarScene: r4 bit 0 frees.
extern "C" REX_FUNC(sub_820C8EB0) {
  SBX_SCENE_FALLBACK(sub_820C8EB0)
  const uint32_t address = ctx.r3.u32;
  DestroyCarScene(g, *At<CarScene>(address), (ctx.r4.u32 & 1) != 0);
  ctx.r3.u64 = address;
}

// CarScene::Update: called from frame_state_diff.cpp's wrapper.
void hooks::NativeScene_CarSceneUpdate(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_820C93A8(ctx, base);
    return;
  }
  Guest g(ctx, base);
  UpdateCarScene(g);
}

// SceneAssets::Reset
extern "C" REX_FUNC(sub_820C4880) {
  SBX_SCENE_FALLBACK(sub_820C4880)
  ResetAssets(g, *At<SceneAssets>(ctx.r3.u32));
}

// CarScene::LoadAssets
extern "C" REX_FUNC(sub_820C88F8) {
  SBX_SCENE_FALLBACK(sub_820C88F8)
  CarSceneLoadAssets(g, *At<CarScene>(ctx.r3.u32));
}

// CarScene::OnFileLoaded: r3 the request, r4 the file, r6 the scene.
extern "C" REX_FUNC(sub_820C5088) {
  SBX_SCENE_FALLBACK(sub_820C5088)
  OnFileLoaded(g, ctx.r3.u32, ctx.r4.u32, *At<CarScene>(ctx.r6.u32));
}

// CarScene::LoadsDone
extern "C" REX_FUNC(sub_820C5550) {
  SBX_SCENE_FALLBACK(sub_820C5550)
  ctx.r3.u64 = CarSceneLoadsDone(g, *At<CarScene>(ctx.r3.u32)) ? 1 : 0;
}

// CarScene::InitLighting: r3 the scene's lighting (+5200).
extern "C" REX_FUNC(sub_820C82E0) {
  SBX_SCENE_FALLBACK(sub_820C82E0)
  InitLighting(g, *At<game::CarSceneLighting>(ctx.r3.u32));
}

// A part model's brightening: r3 the model, r4 a shape, f1 the factor.
extern "C" REX_FUNC(sub_820D16B0) {
  SBX_SCENE_FALLBACK(sub_820D16B0)
  ScaleMaterials(g, At<game::Model>(ctx.r3.u32), ctx.r4.u32, float(ctx.f1.f64));
}

// PoolNode's deleting destructor (vtable 0x82069A90): r4 the flags.
extern "C" REX_FUNC(sub_82579758) {
  SBX_SCENE_FALLBACK(sub_82579758)
  const uint32_t node = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  g.Call(sub_82579678, node);  // PoolNode::~PoolNode
  if ((flags & 1) != 0) {
    g.Call(sub_8258C868, node);  // operator delete
  }
  ctx.r3.u64 = node;
}

// --- CarScene::DrawStage (from GarageStage::Step) ---

namespace {

// CarScene::DrawStage (sub_820C8238): in the front end (model set a), with
// `draw` set, the world matrix's position cleared to the origin and every
// shape of the scene's stage model (assets' part at +4096) drawn with it in
// camera pass 0.
void CarSceneDrawStage(Guest& g, CarScene* scene, game::Matrix* world, bool draw) {
  if (!draw || scene->model_set != 0) {
    return;
  }
  guest::StackFrame frame(g.ctx, 144);
  world->position = Vector{0.0f, 0.0f, 0.0f, 1.0f};
  game::Model* stage = &scene->assets.part_4096.model;
  const int32_t shapes = int32_t(stage->shape_count);
  game::CameraPass* pass = At<game::CameraPass>(game::kCameraPasses);
  for (int32_t shape = 0; shape < shapes; shape++) {
    game::ModelDrawShape(g, stage, &pass->view_projection, world, uint32_t(shape), 0, nullptr,
                         nullptr);
  }
}

}  // namespace

// CarScene::DrawStage: r3 the car scene, r4 the world matrix, r5 whether to draw.
extern "C" REX_FUNC(sub_820C8238) {
  SBX_SCENE_FALLBACK(sub_820C8238)
  CarSceneDrawStage(g, At<CarScene>(ctx.r3.u32), At<game::Matrix>(ctx.r4.u32), ctx.r5.s32 != 0);
}

// --- CarScene::DrawObjects (from Race::DrawStep, the garage and the menus' car views) ---

namespace {

using game::CameraPass;
using game::Command;
using game::CommandList;
using game::CommandChunkHeader;
using game::Matrix;
using game::SceneModel;
using guest::f32_be;
using guest::i32_be;

// The projector passes of the car draws, three sets ([kProjectorPassSets];
// read-only): the camera pass each set follows, its four projector passes
// (the headlights, two ground shadows seen from above, the sun's shadow),
// their render targets, the car model set it draws and the render queue keys
// of its chunks (the four passes', with the headlights' textures second).
struct ProjectorPassSet {
  u32_be view_pass;
  u32_be passes[4];
  u32_be targets[4];  // CameraPasses::RenderTarget ids.
  u32_be model_set;   // CarDrawModelSet's request.
  u32_be keys[5];
};
GUEST_SIZE(ProjectorPassSet, 60);
constexpr uint32_t kProjectorPassSets = 0x82002D20;
constexpr int kProjectorPassSetCount = 3;
constexpr int kHeadlights = 0, kGroundShadow = 1, kGroundShadow2 = 2, kSunShadow = 3;

// The car draws' set-ups, 64 bytes each (read-only), copied over the car
// scene's current_pass onwards for each view: four in a race (the screen's
// views), one in the front end (mode 8's or the others').
constexpr uint32_t kRaceDrawSetUps = 0x82002DD8;
constexpr uint32_t kMode8DrawSetUp = 0x82002F18;
constexpr uint32_t kFrontEndDrawSetUp = 0x82002ED8;
constexpr uint32_t kDrawSetUpBytes = 64;
constexpr uint32_t kRaceViews = 4;
constexpr uint32_t kGameMode = 0x825F3264;  // The mode running.
constexpr uint32_t kMode8 = 8;

// The draws' shared state (writable).
constexpr uint32_t kSharedEnvironmentTexture = 0x8296DD50;  // 0: the model's own.
constexpr uint32_t kGroup0Key = 0x8296DD6C;  // The draw groups' render queue keys.
constexpr uint32_t kGroup1Key = 0x8296DD60;
constexpr uint32_t kDrawKind = 0x8296DD68;
constexpr uint32_t kDefaultGroup0Key = 0x825F1804;
constexpr uint32_t kDefaultGroup1Key = 0x825F1808;
constexpr uint32_t kSunDirections = 0x8296DDB0;  // 3 vectors.
constexpr uint32_t kSunLevels = 0x8296DDE0;      // 3 vectors.
constexpr uint32_t kSunWhites = 0x8296DE10;      // 3 vectors.
constexpr uint32_t kLightPositions = 0x8296DE40;  // 8 vectors: the lights the cars' shaders see.
constexpr uint32_t kLightShapes = 0x8296DEC0;
constexpr uint32_t kLightDiffuse = 0x8296DF40;
constexpr uint32_t kLightAmbient = 0x8296DFC0;
constexpr uint32_t kLightDirections = 0x8296E040;
constexpr uint32_t kLightCones = 0x8296E0C0;
constexpr int kLights = 8;
constexpr int kSunLights = 3;
constexpr int kFirstCarLight = 2;  // Lights 2 to 7: the other cars' headlights.
constexpr uint32_t kSceneView = 0x8264EA00;    // Matrix.
constexpr uint32_t kSceneEye = 0x8264EA40;     // Vector.
constexpr uint32_t kEyePosition = 0x8264EA60;  // Vector.
constexpr int kCameraPassCount = 21;
constexpr uint32_t kTvCameras = 0x80;  // RaceData::camera_flags: TV cameras in the views.
constexpr uint32_t kViewModeTwo = 2;   // Viewport::mode

// Command ids and constant descriptors (models.cpp's).
constexpr uint32_t kSamplerStates = 2;
constexpr uint32_t kTextures = 4;
constexpr uint32_t kShaderConstants = 7;
constexpr uint32_t kChunkEnd = 36;
constexpr uint16_t kChunkKind = 5;
constexpr uint32_t kSamplerFilterMin = 20;  // Sampler states: the two filters and the address mode.
constexpr uint32_t kSamplerFilterMag = 16;
constexpr uint32_t kSamplerAddress = 24;
constexpr uint32_t kClamp = 2;
constexpr uint32_t kVertexConstantsC14 = 0x00010E04;  // Four vertex constants from c14 and so on.
constexpr uint32_t kVertexConstantsC87 = 0x00015704;
constexpr uint32_t kVertexConstantsC70 = 0x00014604;
constexpr uint32_t kVertexConstantsC74 = 0x00014A04;
constexpr uint32_t kPixelConstantC77 = 0x01014D01;  // One pixel constant, c77, and so on.
constexpr uint32_t kPixelConstantC68 = 0x01014401;
constexpr uint32_t kPixelConstantC69 = 0x01014501;
constexpr uint32_t kHeadlightSamplers = 11;  // Samplers 11 to 15: the headlights' textures.
constexpr int kHeadlightTextures = 5;

// Draw options cleared for some cars (CarScene::draw_options): the ground
// shadow, and in a type 0 pass with unknown_5004 set, 0x8 and 0xE0 (not
// identified).
constexpr uint32_t kGroundShadowOption = 0x4;
constexpr uint32_t kOption8 = 0x8;
constexpr uint32_t kOptions20To80 = 0xE0;

// The projector distances and shapes (read-only data).
constexpr double kFrontEndShadowDistance = 0.0199999995529651641845703125;  // 0.02f
constexpr double kRaceShadowDistance = 0.0500000007450580596923828125;      // 0.05f
constexpr float kFrontEndSunOffset = 3.0f;
constexpr float kFrontEndShadowSize = 5.0f;
constexpr float kFrontEndShadowDepth = 8.0f;
constexpr float kHeadlightFar = 300.0f;
constexpr float kFieldOfViewScale = 0.959931075572967529296875f;  // The views' range scales with it over the field of view.

// The original's frame (1,696 bytes): what it hands its callees sits at the
// original's offsets.
struct DrawObjectsFrame {
  uint8_t linkage[80];
  uint8_t unknown_80[32];
  Vector light_diffuse;   // 112
  Vector direction;       // 128: the front end's sun; a headlight's direction.
  uint8_t unknown_144[32];
  Vector sun;             // 176: the race's sun direction.
  uint8_t unknown_192[80];
  Vector car_position;    // 272
  uint8_t unknown_288[16];
  Vector up;              // 304: (0, 1, 0, 0).
  Vector ground_position_2;  // 320
  uint8_t unknown_336[16];
  Vector ground_position;    // 352
  uint8_t unknown_368[16];
  Vector light_up;        // 384
  Vector beam;            // 400; a car light's ambient.
  Vector sun_position;    // 416
  Vector light_position;  // 432
  Vector other_beam;      // 448
  Vector beam_turned;     // 464
  Vector light_offset;    // 480; a car light's direction.
  Vector front_end_up;    // 496
  Vector light_target;    // 512
  Matrix car;             // 528: a car's transform (copy).
  Vector front_end_eye;   // 592
  Vector other_light_position;  // 608
  Vector other_beam_out;  // 624
  Vector light_shape;     // 640
  Vector light_cone;      // 656
  Vector other_light_offset;  // 672
  Matrix front_end_projector;   // 688
  Matrix ground_projector;      // 752
  Matrix headlight_projector;   // 816
  Matrix sun_projector;         // 880
  Matrix ground_projector_2;    // 944
  Matrix world_view_projection;  // 1008
  Vector beam_color;      // 1072
  Vector beam_shape;      // 1088
  Vector beam_color_2;    // 1104
  union {
    Matrix sun_car;       // 1120
    game::Stage stage;
  };
  Matrix ground_car;      // 1200
  Matrix ground_car_2;    // 1264
  Matrix saved_view_projection;  // 1328
  uint8_t unknown_1392[304];
};
GUEST_OFFSET(DrawObjectsFrame, light_diffuse, 112);
GUEST_OFFSET(DrawObjectsFrame, sun, 176);
GUEST_OFFSET(DrawObjectsFrame, car_position, 272);
GUEST_OFFSET(DrawObjectsFrame, up, 304);
GUEST_OFFSET(DrawObjectsFrame, ground_position, 352);
GUEST_OFFSET(DrawObjectsFrame, car, 528);
GUEST_OFFSET(DrawObjectsFrame, front_end_projector, 688);
GUEST_OFFSET(DrawObjectsFrame, world_view_projection, 1008);
GUEST_OFFSET(DrawObjectsFrame, sun_car, 1120);
GUEST_OFFSET(DrawObjectsFrame, ground_car, 1200);
GUEST_OFFSET(DrawObjectsFrame, saved_view_projection, 1328);
GUEST_SIZE(DrawObjectsFrame, 1696);

CameraPass* PassAt(uint32_t index) {
  return guest::Element<CameraPass>(game::kCameraPasses, index);
}

SceneModel* CarModel(CarScene* scene, int32_t index) {
  return reinterpret_cast<SceneModel*>(game::ListAt(&scene->pools[CarScene::kModelPool], index));
}

// --- Recording ---

void* RenderScene(Guest& g) {
  return At<void>(g.CallVirtual(At<void>(*At<u32_be>(game::kRenderManager)),
                                game::RenderManagerSlots::kScene));
}
// The scene's command list, asked for again each time as the original does.
CommandList* SceneCommandList(Guest& g) {
  return At<CommandList>(g.CallVirtual(RenderScene(g), game::RenderSceneSlots::kCommandList));
}
Command* Take(Guest& g, uint32_t count) {
  return At<Command>(game::CommandListTake(g, SceneCommandList(g), count));
}
Command* Put(Guest& g, uint32_t command, uint32_t count, uint32_t argument) {
  Command* slot = Take(g, 1);
  slot->command = command;
  slot->count = count;
  slot->argument = argument;
  return slot;
}

CommandChunkHeader* OpenChunk(Guest& g) {
  game::CommandListOpenChunk(g, SceneCommandList(g));
  CommandChunkHeader* header = At<CommandChunkHeader>(AddressOf(Take(g, 1)));
  header->kind = kChunkKind;
  header->link = 0;
  return header;
}
// The chunk's end, then the chunk handed to the render queue with `key` at depth 0.
void CloseChunk(Guest& g, CommandChunkHeader* header, uint32_t key) {
  Put(g, kChunkEnd, 0, 0);
  game::CommandListCloseChunk(SceneCommandList(g));
  void* queue = At<void>(g.CallVirtual(RenderScene(g), game::RenderSceneSlots::kRenderQueue));
  g.ctx.f1.f64 = 0.0;
  g.CallVirtual(queue, game::RenderQueueSlots::kSubmit, header, key);
}

// A shadow projector for tick replay (fitted over the view, not carried by
// the car): the frames between ticks keep it and its pass as the tick drew
// them, moving the cars drawn through it. The headlights' projector is the
// car's and moves with it.
void MatrixValues(const Matrix& m, float* values) {
  const Vector* rows[4] = {&m.right, &m.up, &m.forward, &m.position};
  for (int r = 0; r < 4; r++) {
    values[4 * r] = rows[r]->x;
    values[4 * r + 1] = rows[r]->y;
    values[4 * r + 2] = rows[r]->z;
    values[4 * r + 3] = rows[r]->w;
  }
}

void NoteProjector(const Matrix& m) {
  float values[16];
  MatrixValues(m, values);
  subtick::TickTags_NoteProjector(values);
}

// The headlights' projector for tick replay: carried by the car, so its pass
// (the cars and the course seen from the light) is drawn again through the
// projector moved with the car, as the draws that receive it take it.
void NoteHeadlight(const Matrix& m, const Vector& light) {
  float values[16];
  MatrixValues(m, values);
  const float place[3] = {light.x, light.y, light.z};
  subtick::TickTags_NoteHeadlight(values, place);
}

// A projector's chunk up to its texture: the projection into four vertex
// constants, the sampler's filters (`filter`) and clamp, and the projector's
// render target as the sampler's texture.
CommandChunkHeader* OpenProjectorChunk(Guest& g, uint32_t constants, const Matrix* projection,
                                  uint32_t sampler, uint32_t filter, uint32_t target) {
  CommandChunkHeader* header = OpenChunk(g);
  Put(g, kShaderConstants, 4, constants);
  game::MatrixCopy(g, At<Matrix>(AddressOf(Take(g, 4))), projection);
  Put(g, kSamplerStates, 3, 0);
  Put(g, sampler, kSamplerFilterMin, filter);
  Put(g, sampler, kSamplerFilterMag, filter);
  Put(g, sampler, kSamplerAddress, kClamp);
  Put(g, kTextures, 1, 0);
  Command* texture = Take(g, 1);
  texture->command = sampler;
  texture->count = game::CameraPassesRenderTarget(target);
  return header;
}

// Pixel c77: the pass's viewport size (width, height, 0, 0).
void PutViewportSize(Guest& g, const CameraPass* pass) {
  Put(g, kShaderConstants, 1, kPixelConstantC77);
  Vector* size = At<Vector>(AddressOf(Take(g, 1)));
  size->x = float(int32_t(pass->viewport_width));
  size->y = float(int32_t(pass->viewport_height));
  size->z = 0.0f;
  size->w = 0.0f;
}

// One pixel constant: the plane facing `up` at `height`.
void PutGroundPlane(Guest& g, uint32_t constant, const Vector* up, float height) {
  Put(g, kShaderConstants, 1, constant);
  Vector* plane = At<Vector>(AddressOf(Take(g, 1)));
  *plane = *up;
  plane->w = height;
  const float values[4] = {plane->x, plane->y, plane->z, plane->w};
  subtick::TickTags_NoteProjectorPlane(values);
}

// The car's position: the origin through a copy of its transform (made by
// memcpy, as the original does).
void CarPosition(Guest& g, SceneModel* model, Matrix* copy, Vector* position) {
  g.Call(sub_8258CB90, copy, &model->transform, uint32_t(sizeof(Matrix)));  // memcpy
  *position = Vec(0.0f, 0.0f, 0.0f, 1.0f);
  game::VectorTransform(g, position, copy, position);
}

// --- The front end's sun shadow ---

// The car of each projector set drawn from the sun 3 units above it into the
// set's sun shadow pass (an orthographic 5 x 5 projector, depth 0 to 8).
void DrawFrontEndShadows(Guest& g, CarScene* scene, DrawObjectsFrame* f) {
  if (scene->assets.slot_0.state == 3) {
    *At<u32_be>(kSharedEnvironmentTexture) = game::XprGetTexture(&scene->assets.xpr_24, 0);
  } else {
    *At<u32_be>(kSharedEnvironmentTexture) = 0;
  }
  for (int i = 0; i < kCameraPassCount; i++) {
    g.Call(sub_820A0B40, PassAt(uint32_t(i)));  // CameraPass::Disable (wrapped)
  }
  g.Call(sub_820AA160);  // CameraPasses::EnableForView (wrapped)
  g.Call(sub_8209F998);  // CameraPasses::RecordBegins (wrapped)
  g.Call(sub_8209F9F8);  // CameraPasses::RecordEnds (wrapped)

  f->direction = *At<Vector>(kSunDirections);
  game::vu::VectorFloats(g);
  game::vu::Store(f->direction, game::vu::Normalize(game::vu::Load(f->direction)));
  const ProjectorPassSet* sets = At<ProjectorPassSet>(kProjectorPassSets);
  for (int s = 0; s < kProjectorPassSetCount; s++) {
    const ProjectorPassSet& set = sets[s];
    const CameraPass* view = PassAt(set.view_pass);
    SceneModel* model = CarModel(scene, int32_t(CarDrawModelSet(set.model_set)));
    if (view->enabled == 0 || model == nullptr) {
      continue;
    }
    SetShadowView(g, scene, &f->direction, kFrontEndShadowDistance);
    CarPosition(g, model, &f->car, &f->car_position);
    game::vu::ScalarFloats(g);
    const Vector& sun = f->direction;
    const Vector& car = f->car_position;
    f->front_end_up = Vec(0.0f, 1.0f, 0.0f, 1.0f);
    f->front_end_eye = Vec(sun.x * kFrontEndSunOffset + car.x, sun.y * kFrontEndSunOffset + car.y,
                           sun.z * kFrontEndSunOffset + car.z, 1.0f);
    game::OrthoProjectorBuild(g, &f->front_end_projector, &f->front_end_eye, &f->car_position,
                              &f->front_end_up, kFrontEndShadowSize, kFrontEndShadowSize, 0.0,
                              kFrontEndShadowDepth);
    game::MatrixCopy(g, &PassAt(set.passes[kSunShadow])->view_projection, &f->front_end_projector);
    NoteProjector(f->front_end_projector);

    CommandChunkHeader* header = OpenProjectorChunk(g, kVertexConstantsC14, &f->front_end_projector, 7, 0,
                                               set.targets[kSunShadow]);
    PutViewportSize(g, PassAt(set.passes[kSunShadow]));
    CloseChunk(g, header, set.keys[4]);
  }
}

// --- The race's projectors ---

// The race's lights: the sun from (-0.5, 1, 0) unless a course gave it
// (unknown_5004), with the car lights cleared and the sun's levels reset;
// then the scene's lighting eye.
void SetUpRaceLights(Guest& g, CarScene* scene, DrawObjectsFrame* f) {
  f->sun = Vec(-0.5f, 1.0f, 0.0f, 0.0f);
  f->up = Vec(0.0f, 1.0f, 0.0f, 0.0f);
  game::vu::VectorFloats(g);
  game::vu::Store(f->sun, game::vu::Normalize(game::vu::Load(f->sun)));
  if (scene->unknown_5004 != 0) {
    f->sun = *At<Vector>(kSunDirections);
    game::vu::Store(f->sun, game::vu::Normalize(game::vu::Load(f->sun)));
    return;
  }
  const Vector zero = Vec(0.0f, 0.0f, 0.0f, 0.0f);
  for (int i = 0; i < kLights; i++) {
    At<Vector>(kLightDiffuse)[i] = zero;
    At<Vector>(kLightAmbient)[i] = zero;
  }
  for (int i = 0; i < kSunLights; i++) {
    At<Vector>(kSunLevels)[i] = zero;
    At<Vector>(kSunWhites)[i] = zero;
  }
  const Vector none = Vec(0.0f, 0.0f, 0.0f, 1.0f);
  At<Vector>(kSunDirections)[0] = f->sun;
  At<Vector>(kSunLevels)[0] = Vec(0.5f, 0.5f, 0.5f, 1.0f);
  At<Vector>(kSunWhites)[0] = Vec(0.3f, 0.3f, 0.3f, 1.0f);
  At<Vector>(kSunLevels)[1] = none;
  At<Vector>(kSunWhites)[1] = none;
  At<Vector>(kSunLevels)[2] = none;
  At<Vector>(kSunWhites)[2] = none;
  *At<Vector>(kEyePosition) = scene->lighting.vectors[2];
}

// The headlights' projector: from the light's place on the car (lighting
// vector 8) along its beam, the cone's angle wide, out to 300.
void DrawHeadlights(Guest& g, CarScene* scene, const ProjectorPassSet& set, SceneModel* model,
                    DrawObjectsFrame* f) {
  game::SceneModelBeam(&f->beam, model);
  f->light_offset = scene->lighting.vectors[8];
  g.Call(sub_8258CB90, &f->car, &model->transform, uint32_t(sizeof(Matrix)));  // memcpy
  f->light_up = Vec(0.0f, 1.0f, 0.0f, 0.0f);
  game::VectorTransform(g, &f->light_position, &f->car, &f->light_offset);
  f->car.position = Vec(0.0f, 0.0f, 0.0f, 0.0f);  // The rotation only, from here.
  game::VectorTransform(g, &f->beam_turned, &f->car, &f->beam);
  game::VectorTransform(g, &f->light_up, &f->car, &f->light_up);
  game::vu::ScalarFloats(g);
  const Vector& beam = f->beam_turned;
  f->direction = Vec(-beam.x, -beam.y, -beam.z, -beam.w);
  const float angle = scene->lighting.cone_176.angle;
  f->light_target.w = 1.0f;
  game::vu::VectorFloats(g);
  Vector back;
  game::vu::Store(back, game::vu::Normalize(game::vu::Load(f->direction)));
  f->light_diffuse = back;
  game::vu::ScalarFloats(g);
  f->light_target.x = f->light_position.x - back.x;
  f->light_target.y = f->light_position.y - back.y;
  f->light_target.z = f->light_position.z - back.z;
  game::ProjectorBuild(g, &f->headlight_projector, &f->light_position, &f->light_target, &f->light_up,
                       angle, 1.0, 1.0, kHeadlightFar);
  game::MatrixCopy(g, &PassAt(set.passes[kHeadlights])->view_projection, &f->headlight_projector);
  NoteHeadlight(f->headlight_projector, f->light_position);

  CommandChunkHeader* header = OpenProjectorChunk(g, kVertexConstantsC87, &f->headlight_projector, 8, 0,
                                             set.targets[kHeadlights]);
  PutViewportSize(g, PassAt(set.passes[kHeadlights]));
  CloseChunk(g, header, set.keys[0]);

  // The headlights' textures (the third asset load's XPR list) on samplers 11 to 15.
  header = OpenChunk(g);
  XPRList* textures = &scene->assets.loads_184[2].list;
  for (int i = 0; i < kHeadlightTextures; i++) {
    const uint32_t sampler = kHeadlightSamplers + uint32_t(i);
    Put(g, kSamplerStates, 3, 0);
    Put(g, sampler, kSamplerFilterMin, 1);
    Put(g, sampler, kSamplerFilterMag, 1);
    Put(g, sampler, kSamplerAddress, 1);
    if (textures == nullptr ||
        g.CallVirtual(textures, XPRList::kGetSlot, 0u) == 0 ||
        game::XprGetTexture(At<XPR>(g.CallVirtual(textures, XPRList::kGetSlot, 0u)), 0) == 0) {
      continue;
    }
    Put(g, kTextures, 1, 0);
    Command* texture = Take(g, 1);
    texture->command = sampler;
    texture->count = game::XprGetTexture(At<XPR>(g.CallVirtual(textures, XPRList::kGetSlot, 0u)), 0);
  }
  CloseChunk(g, header, set.keys[1]);
}

// A shadow projector fitted over the view between a little below the car
// and `above` over it (FitShadowProjector), its range scaled by the view's
// field of view, into `pass`; recorded on `sampler` with the ground plane at
// the car's height.
struct GroundShadow {
  int pass;
  uint32_t constants;
  uint32_t sampler;
  uint32_t filter;
  uint32_t plane_constant;  // 0: none.
  float above;
  float view_range;
  float min_distance;
  double distance_factor;
};

void DrawShadowProjector(Guest& g, const ProjectorPassSet& set, CameraPass* view, SceneModel* model,
                         const Vector* light, const GroundShadow& shadow, Matrix* car_copy,
                         Vector* position, Matrix* projector) {
  CarPosition(g, model, car_copy, position);
  game::vu::ScalarFloats(g);
  const float range = kFieldOfViewScale / float(view->field_of_view);
  const float height = position->y;
  game::FitShadowProjector(g, projector, view, light, height + shadow.above, height - 5.0f,
                           range * shadow.view_range, range * shadow.min_distance,
                           shadow.distance_factor);
  game::MatrixCopy(g, &PassAt(set.passes[shadow.pass])->view_projection, projector);
  NoteProjector(*projector);
  CommandChunkHeader* header = OpenProjectorChunk(g, shadow.constants, projector, shadow.sampler,
                                             shadow.filter, set.targets[shadow.pass]);
  if (shadow.plane_constant != 0) {
    PutGroundPlane(g, shadow.plane_constant, light, position->y);
  }
  CloseChunk(g, header, set.keys[shadow.pass + 1]);
}

// Each projector set's car: its headlights, two ground shadows from straight
// above and the sun's shadow.
void DrawRaceProjectors(Guest& g, CarScene* scene, DrawObjectsFrame* f) {
  const ProjectorPassSet* sets = At<ProjectorPassSet>(kProjectorPassSets);
  for (int s = 0; s < kProjectorPassSetCount; s++) {
    const ProjectorPassSet& set = sets[s];
    CameraPass* view = PassAt(set.view_pass);
    SceneModel* model = CarModel(scene, int32_t(CarDrawModelSet(set.model_set)));
    if (view->enabled == 0 || model == nullptr) {
      continue;
    }
    DrawHeadlights(g, scene, set, model, f);
    DrawShadowProjector(g, set, view, model, &f->up,
                        {kGroundShadow, kVertexConstantsC70, 9, 1, kPixelConstantC68, 10.0f, 120.0f,
                         5.0f, 0.0500000007450580596923828125},
                        &f->ground_car, &f->ground_position, &f->ground_projector);
    DrawShadowProjector(g, set, view, model, &f->up,
                        {kGroundShadow2, kVertexConstantsC74, 10, 1, kPixelConstantC69, 5.0f, 100.0f,
                         6.0f, 0.0799999982118606567382812500},
                        &f->ground_car_2, &f->ground_position_2, &f->ground_projector_2);
    SetShadowView(g, scene, &f->sun, kRaceShadowDistance);
    DrawShadowProjector(g, set, view, model, &f->sun,
                        {kSunShadow, kVertexConstantsC14, 7, 0, 0, 5.0f, 30.0f, 2.5f,
                         0.0099999997764825820922851562},
                        &f->sun_car, &f->sun_position, &f->sun_projector);
  }
}

// --- The cars ---

// The scene's current camera pass, or null when it isn't recording.
CameraPass* CurrentPass(CarScene* scene) {
  CameraPass* pass = PassAt(scene->current_pass);
  return pass != nullptr && pass->enabled != 0 ? pass : nullptr;
}

// Which cars are drawn in the race's view: per the pass's type, the cars of
// the viewports whose camera is in mode 2 (inside the car) aren't
// (SceneModel::unknown_4296 0) and the others are (1).
void MarkViewCars(Guest& g, CarScene* scene, const CameraPass* pass, uint32_t own_set,
                  DrawObjectsFrame* f) {
  game::RaceData* race = At<game::RaceData>(*At<u32_be>(game::kRaceData));
  // Whether player `n`'s viewport has its camera in mode 2.
  auto in_car = [](int n) {
    const game::Viewports* viewports = At<game::Viewports>(*At<u32_be>(game::kViewports));
    const game::Viewport* viewport = viewports != nullptr ? viewports->players[n].get() : nullptr;
    return viewport != nullptr && viewport->mode == kViewModeTwo;
  };
  SceneModel* own = nullptr;
  switch (uint32_t(int32_t(pass->type))) {
    case 0:
      game::StagesCopy(g, &f->stage, &race->stages, -1);
      race = At<game::RaceData>(*At<u32_be>(game::kRaceData));
      if (race->play_mode == game::RaceData::kPlaySystemLink && f->stage.unknown_0 != 1) {
        return;
      }
      if ((race->camera_flags & kTvCameras) != 0) {
        return;
      }
      own = CarModel(scene, int32_t(own_set));
      if (own != nullptr) {
        own->unknown_4296 = in_car(0) ? 0 : 1;
      }
      return;
    case 1: {
      SceneModel* second = CarModel(scene, 1);
      if (second != nullptr) {
        second->unknown_4296 = 1;
      }
      if (!in_car(0)) {
        return;
      }
      own = CarModel(scene, int32_t(own_set));
      if (own != nullptr) {
        own->unknown_4296 = 0;
      }
      return;
    }
    case 2: {
      own = CarModel(scene, int32_t(own_set));
      if (own != nullptr) {
        own->unknown_4296 = 1;
      }
      if (!in_car(1)) {
        return;
      }
      SceneModel* second = CarModel(scene, 1);
      if (second != nullptr) {
        second->unknown_4296 = 0;
      }
      return;
    }
    case 3:
      own = CarModel(scene, int32_t(own_set));
      if (own != nullptr) {
        own->unknown_4296 = 0;
      }
      return;
    default:
      return;
  }
}

// In a race without the course's lights: the other cars' headlights as the
// shader's lights 2 to 7 (each from its place on the car along its beam,
// colored by the scene's two light colors).
void SetCarLights(Guest& g, CarScene* scene, int32_t car_index, int32_t count, DrawObjectsFrame* f) {
  const Vector zero = Vec(0.0f, 0.0f, 0.0f, 0.0f);
  for (int i = 0; i < kLights; i++) {
    At<Vector>(kLightDiffuse)[i] = zero;
    At<Vector>(kLightAmbient)[i] = zero;
  }
  const game::CarSceneLighting& lighting = scene->lighting;
  f->other_light_offset = lighting.vectors[8];
  int light = kFirstCarLight;
  for (int32_t j = 0; j < count; j++) {
    SceneModel* other = CarModel(scene, j);
    if (other != nullptr) {
      game::SceneModelBeam(&f->other_beam_out, other);
    }
    if (j == car_index || other == nullptr || other->state != 3 || other->car_model.address == 0 ||
        other->record.kind == SceneModel::kTraffic) {
      continue;
    }
    const int slot = light++;
    if (slot >= kLights) {
      return;
    }
    g.Call(sub_8258CB90, &f->car, &other->transform, uint32_t(sizeof(Matrix)));  // memcpy
    game::VectorTransform(g, &f->other_light_position, &f->car, &f->other_light_offset);
    f->car.position = Vec(0.0f, 0.0f, 0.0f, 0.0f);
    game::VectorTransform(g, &f->other_beam, &f->car, &f->other_beam_out);
    game::vu::ScalarFloats(g);
    const Vector& beam = f->other_beam;
    f->direction = Vec(-beam.x, -beam.y, -beam.z, -beam.w);
    f->light_cone = lighting.vectors[12];  // cone_192
    game::vu::VectorFloats(g);
    game::vu::Store(f->light_offset, game::vu::Normalize(game::vu::Load(f->direction)));
    f->light_shape = *game::SceneModelBeamShape(&f->beam_shape, other);
    const Vector* color = game::SceneModelBeamColor(&f->beam_color, other);
    game::vu::ScalarFloats(g);
    f->light_diffuse = Vec(lighting.vectors[0].x * color->x, color->y * lighting.vectors[0].y,
                           color->z * lighting.vectors[0].z, 1.0f);
    color = game::SceneModelBeamColor(&f->beam_color_2, other);
    game::vu::ScalarFloats(g);
    f->beam = Vec(color->x * lighting.vectors[1].x, color->y * lighting.vectors[1].y,
                  color->z * lighting.vectors[1].z, 1.0f);
    At<Vector>(kLightDirections)[slot] = f->light_offset;
    At<Vector>(kLightPositions)[slot] = f->other_light_position;
    At<Vector>(kLightDiffuse)[slot] = f->light_diffuse;
    At<Vector>(kLightAmbient)[slot] = f->beam;
    At<Vector>(kLightCones)[slot] = f->light_cone;
    At<Vector>(kLightShapes)[slot] = f->light_shape;
  }
}

// One car drawn in the view (Car::DrawUpdate) with the view's draw keys
// and its draw options, both put back after.
void DrawCar(Guest& g, CarScene* scene, SceneModel* car, int32_t index, uint32_t own_set) {
  scene->saved_group0_key = *At<u32_be>(kGroup0Key);
  scene->saved_group1_key = *At<u32_be>(kGroup1Key);
  *At<u32_be>(kGroup1Key) = scene->group1_key;
  *At<u32_be>(kGroup0Key) = scene->group0_key;
  scene->saved_draw_kind = *At<u32_be>(kDrawKind);
  *At<u32_be>(kDrawKind) = scene->draw_kind;
  const uint32_t options = scene->draw_options;
  uint32_t draw_options = options;
  const CameraPass* pass = CurrentPass(scene);
  switch (pass != nullptr ? uint32_t(int32_t(pass->type)) : 0u) {
    case 0:
      if (own_set == uint32_t(index)) {
        draw_options &= ~kGroundShadowOption;
      }
      if (scene->unknown_5004 != 0) {
        draw_options &= ~kOption8;
        draw_options &= ~kOptions20To80;
      }
      break;
    case 1:
      if (own_set == uint32_t(index)) {
        draw_options &= ~kGroundShadowOption;
      }
      break;
    case 2:
      if (index == 1) {
        draw_options &= ~kGroundShadowOption;
      }
      break;
    default:
      break;
  }
  scene->draw_options = draw_options;
  g.Call(sub_820DA930, car);  // Car::DrawUpdate (wrapped)
  scene->draw_options = options;
  *At<u32_be>(kDrawKind) = scene->saved_draw_kind;
  *At<u32_be>(kGroup1Key) = scene->saved_group1_key;
  *At<u32_be>(kGroup0Key) = scene->saved_group0_key;
}

// Each view (four in a race, one in the front end): its draw set-up over
// the scene's, the scene's view and eye from its camera pass, and every
// car in use with a model drawn.
void DrawCars(Guest& g, CarScene* scene, bool race, DrawObjectsFrame* f) {
  const int32_t count = int32_t(scene->pools[CarScene::kModelPool].count);
  *At<u32_be>(kGroup0Key) = *At<u32_be>(kDefaultGroup0Key);
  *At<u32_be>(kGroup1Key) = *At<u32_be>(kDefaultGroup1Key);
  const uint32_t views = race ? kRaceViews : 1;
  // In a system link race with the second car model, the model set of this console's car.
  const uint32_t own_set = CarDrawModelSet(0);
  for (uint32_t v = 0; v < views; v++) {
    uint32_t set_ups = kRaceDrawSetUps;
    if (!race) {
      set_ups = *At<u32_be>(kGameMode) == kMode8 ? kMode8DrawSetUp : kFrontEndDrawSetUp;
    }
    g.Call(sub_8258CB90, &scene->current_pass, set_ups + v * kDrawSetUpBytes, kDrawSetUpBytes);  // memcpy
    CameraPass* pass = CurrentPass(scene);
    if (pass == nullptr) {
      continue;
    }
    *At<Vector>(kSceneEye) = pass->eye;
    game::MatrixCopy(g, At<Matrix>(kSceneView), &pass->view);
    if (race) {
      MarkViewCars(g, scene, pass, own_set, f);
    }
    for (int32_t i = 0; i < count; i++) {
      SceneModel* car = CarModel(scene, i);
      if (car->state != 3 || car->car_model.address == 0) {
        continue;
      }
      if (race && scene->unknown_5004 == 0) {
        SetCarLights(g, scene, i, count, f);
      }
      DrawCar(g, scene, car, i, own_set);
    }
  }
}

// CarScene::DrawObjects (sub_820C5BA0): the cars' projectors (the front
// end's sun shadow, or the race's headlights and shadows), the lights, then
// every car in each view; camera pass 0's view-projection is taken times
// `world` (when given) for the draws and put back after. False (nothing
// done) while the scene is torn down.
bool CarSceneDrawObjects(Guest& g, CarScene* scene, const Matrix* world) {
  if (scene->state == kTearingDown) {
    return false;
  }
  guest::StackFrame frame(g.ctx, uint32_t(sizeof(DrawObjectsFrame)));
  DrawObjectsFrame* f = At<DrawObjectsFrame>(frame.Local(0));
  CameraPass* main = PassAt(0);
  f->saved_view_projection = main->view_projection;
  if (world != nullptr) {
    game::MatrixMultiply(g, &f->world_view_projection, world, &main->view_projection);
    game::MatrixCopy(g, &main->view_projection, &f->world_view_projection);
  }
  const bool race = scene->model_set != 0;
  if (!race) {
    DrawFrontEndShadows(g, scene, f);
  } else {
    if (scene->unknown_4996 != 0) {
      *At<u32_be>(kSharedEnvironmentTexture) = game::XprGetTexture(&scene->assets.xpr_24, 0);
    } else {
      *At<u32_be>(kSharedEnvironmentTexture) = game::CameraPassesRenderTarget(1);
    }
    SetUpRaceLights(g, scene, f);
    DrawRaceProjectors(g, scene, f);
  }
  DrawCars(g, scene, race, f);
  game::MatrixCopy(g, &main->view_projection, &f->saved_view_projection);
  return true;
}

}  // namespace

// CarScene::DrawObjects: called from frame_state_diff.cpp's wrapper. r3 the
// car scene, r4 a world matrix or 0. r3 is left as the original leaves it
// (camera pass 0's view-projection, from the last copy; the scene when torn
// down): a menu handler (sub_8222C840) returns it as its own result.
void hooks::NativeScene_DrawObjects(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_820C5BA0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  const uint32_t scene = ctx.r3.u32;
  if (CarSceneDrawObjects(g, At<CarScene>(scene), At<game::Matrix>(ctx.r4.u32))) {
    ctx.r3.u64 = AddressOf(&PassAt(0)->view_projection);
  } else {
    ctx.r3.u64 = scene;
  }
}
