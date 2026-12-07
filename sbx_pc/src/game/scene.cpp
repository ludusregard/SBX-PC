// Native car scene (--native_scene): set-up, asset loads, updates, teardown
// and lighting.

#include "game/scene.h"

#include "base/settings.h"
#include "game/car_models.h"
#include "game/load_poll.h"
#include "game/model.h"
#include "game/scene_models.h"
#include "game/vehicle.h"
#include "hooks/native_calls.h"

SBX_SETTING_BOOL(native_scene, true, "Overrides", "Scene", "Scene set-up, loads and teardown.");

namespace {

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
  for (u32_be& word : xpr.words) {
    word = 0;
  }
}

void ConstructList(Guest& g, XPRList& list) { g.Call(sub_8257A150, &list, -1); }  // Reserved: 64.
void DestroyList(Guest& g, XPRList& list) { g.Call(sub_82579948, &list); }
void DestroyXPR(Guest& g, XPR& xpr) { g.Call(sub_8257CA60, &xpr); }
void ConstructPart(Guest& g, PartModel& part) { g.Call(sub_820CE6E8, &part); }
void DestroyPart(Guest& g, PartModel& part) { g.Call(sub_820CE750, &part); }
void FreeSlot(Guest& g, LoadSlot& slot) { g.Call(sub_820D0518, &slot); }  // LoadSlot::Free
void FreePages(Guest& g, u32_be& pages) { g.Call(sub_820D0750, &pages); }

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
  g.Call(sub_8257A270, &assets->part_4096);  // Model::Release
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
    g.CallVirtual(node, 0, 1u);
  }
}

// Destructor with flags 0 (not freed), then the pages released.
void FreePoolObject(Guest& g, PoolNode* object) {
  g.CallVirtual(object, 0, 0u);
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
  const uint32_t accessories = g.Call(sub_820F0CE0);  // Accessories::The
  g.Call(sub_820F0968, accessories);                  // Accessories::ReleaseAll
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
  g.Call(sub_820ECC00, &Release(set, index).words[0], &Release(set, index).words[1]);  // Texture::Free
  g.Call(sub_820ECC00, &Release(set, index).words[2], &Release(set, index).words[3]);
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
    g.Call(sub_820D0750, &FirstSet()->releases);  // FreePagesIn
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

bool LoadsDone(Guest& g, CarScene& scene);

// ScenePools::DestroyB
void DestroySecondSet(Guest& g, CarScene& scene) {
  LoadsDone(g, scene);  // The answer isn't read.
  for (PoolNodeList& list : scene.pools) {
    while (PoolNode* object = game::ListAt(&list, 0)) {
      FreePoolObject(g, object);
    }
  }
}

// CarScene::GetTga: the 20-byte TGA header and the pixels' address.
void GetTga(Guest& g, CarScene& scene, uint32_t header, u32_be* pixels) {
  g.Call(sub_8258CB90, header, &scene.assets.record_928, uint32_t(sizeof(AssetRecord)));  // memcpy
  *pixels = scene.assets.pages_948;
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
  g.Call(sub_821611F0, &scene.model_set);  // The set-up record's (+4) empty destructor.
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
      g.Call(sub_820C5818, scene);  // CarScene::UpdateModels
      *At<u32_be>(kSceneDrawState) = 3;
    }
  }
  UpdateFirstSet(g);
  if (TheCarScene() == nullptr) {
    const uint32_t accessories = g.Call(sub_820F0CE0);  // Accessories::The
    if (accessories != 0) {
      g.Call(sub_820F0F08, accessories);  // Accessories::Update
    }
  }
}

// CarScene::CarScene
void ConstructCarScene(Guest& g, CarScene* scene) {
  scene->own_buffer = 0;
  scene->own_buffer_size = 0;
  g.Call(sub_820C4E00, &scene->assets);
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
  g.Call(sub_820C3A50);  // ScenePools::MakeA
  scene->first_set.address = *At<u32_be>(kFirstSet);
  InitLighting(g, scene->lighting);
  ResetAssets(g, scene->assets);
  scene->unknown_4996 = 0;
  scene->unknown_5000 = 0;
  scene->unknown_5004 = 0;
  g.Call(sub_820D1F78);
  g.Call(sub_820F0EC8);  // Accessories::Create
  guest::StackFrame frame(g.ctx, 128);
  Vector* scale = At<Vector>(frame.Local(80));
  scale->x = kAccessoryScale;
  scale->y = kAccessoryScale;
  scale->z = kAccessoryScale;
  scale->w = 1.0f;
  const uint32_t accessories = game::AccessoriesGet();
  g.Call(sub_820F0D90, accessories, scale);              // Accessories::SetScale
}

// --- Assets ---

void ReleaseXpr(Guest& g, XPR& xpr) { game::XprFree(g, &xpr); }
void ClearXprList(Guest& g, XPRList& list) { g.CallVirtual(&list, 2); }  // Vtable slot 2: clear.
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

// CarScene::LoadAssets
void LoadAssets(Guest& g, CarScene& scene) {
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

void MakeListedXpr(Guest& g, XPR& xpr, XPRList& list, uint32_t file) {
  g.Call(sub_8257C880, &xpr, file);  // XPR::Create
  g.CallVirtual(&list, 4, 0u, &xpr);  // Insert at 0.
}

// TGA::CreateImage is car_models.cpp's, called through its address.
void MakeImage(Guest& g, AssetRecord& record, const LoadSlot& slot, uint32_t file, u32_be& pages) {
  guest::StackFrame frame(g.ctx, 96);
  const uint32_t data = frame.Local(80);
  *At<u32_be>(data) = file;
  g.Call(sub_820ECC58, &record, slot.unknown_8, data, &pages);  // TGA::CreateImage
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

// CarScene::LoadsDone: only some of the asset slots are checked.
bool LoadsDone(Guest& g, CarScene& scene) {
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
        if (g.Call(sub_820D3CE8, model) == 0 || model->loads.decals_state == LoadSlot::kLoading) {  // CarModel::IsReady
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

}  // namespace

void game::CarSceneStartTeardown(Guest& g) { StartTeardown(g); }

#define SBX_SCENE_FALLBACK(name) \
  REX_FUNC_PROLOGUE();           \
  if (!On()) {                   \
    __imp__##name(ctx, base);    \
    return;                      \
  }                              \
  Guest g(ctx, base);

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
  SceneAssets* assets = At<SceneAssets>(address);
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
  GetTga(g, *At<CarScene>(ctx.r3.u32), header, At<u32_be>(ctx.r5.u32));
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
  LoadAssets(g, *At<CarScene>(ctx.r3.u32));
}

// CarScene::OnFileLoaded: r3 the request, r4 the file, r6 the scene.
extern "C" REX_FUNC(sub_820C5088) {
  SBX_SCENE_FALLBACK(sub_820C5088)
  OnFileLoaded(g, ctx.r3.u32, ctx.r4.u32, *At<CarScene>(ctx.r6.u32));
}

// CarScene::LoadsDone
extern "C" REX_FUNC(sub_820C5550) {
  SBX_SCENE_FALLBACK(sub_820C5550)
  ctx.r3.u64 = LoadsDone(g, *At<CarScene>(ctx.r3.u32)) ? 1 : 0;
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
