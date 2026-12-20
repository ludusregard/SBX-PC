// The scene parts' point tables: the point records (clear,
// names, finds by shape), each part group's defaults, the resets and finds for the
// car body, cockpit, interior, lights, traffic cars and wheels, the scene objects
// that own them (constructors, releases, destructors), the scene model's
// constructor, release and pose reset, the models' stream getters and Morph::Run.
// Morph::SetUp and Morph::Blend are in morph.cpp, the wheels' set-ups in
// wheel_setups.cpp.

#include <cstddef>

#include "base/settings.h"
#include "game/c_runtime.h"
#include "game/load_poll.h"
#include "game/matrix_math.h"
#include "game/memory.h"
#include "game/model.h"
#include "game/model_animation.h"
#include "game/scene.h"
#include "game/scene_loads.h"
#include "game/scene_models.h"
#include "game/scene_points.h"
#include "game/second_set.h"
#include "game/vehicle.h"
#include "renderer/buffers.h"


namespace {

using game::BrakePoints;
using game::CarScene;
using game::CockpitPoints;
using game::DoorPoints;
using game::HeadlightPoints;
using game::InteriorPoints;
using game::LightPoints;
using game::Matrix;
using game::Model;
using game::ModelShapeNode;
using game::Morph;
using game::MufflerPoints;
using game::PartsPoints;
using game::PointGroup;
using game::PointRecord;
using game::RimPoints;
using game::SceneCarModel;
using game::SceneCockpit;
using game::SceneInterior;
using game::SceneLights;
using game::SceneModel;
using game::SceneModelBlock;
using game::SceneParts;
using game::ScenePoolObjectHeader;
using game::SceneTraffic;
using game::SceneWheels;
using game::TirePoints;
using game::TrafficPoints;
using game::Vector;
using game::WheelPoints;
using guest::At;
using guest::Guest;
using guest::u32_be;


// Writable: the car scene, copied into each scene object when it's reset.
constexpr uint32_t kResetValue = 0x826B2B24;
constexpr uint32_t kFirstSet = 0x826B2B20;  // Writable: the first pool set.

// Vtables.
constexpr uint32_t kPoolNodeVtable = 0x82004F70;
constexpr uint32_t kSceneCarModelVtable = 0x82005110;
constexpr uint32_t kSceneCockpitVtable = 0x8200525C;
constexpr uint32_t kSceneLightsVtable = 0x820056C0;
constexpr uint32_t kScenePartsVtable = 0x82006004;
constexpr uint32_t kSceneInteriorVtable = 0x820062C4;
constexpr uint32_t kSceneTrafficVtable = 0x82006404;
constexpr uint32_t kSceneWheelsVtable = 0x82006618;

// The groups' name tables (words pointing at the names). The cockpit's and the
// lights' are read-only; the rest are writable data and read live.
constexpr uint32_t kCockpitFenderNames = 0x82005218;
constexpr uint32_t kCockpitCabinNames = 0x82005224;
constexpr uint32_t kCockpitBonnetName = 0x8200522C;
constexpr uint32_t kCockpitDoorNames = 0x82005230;
constexpr uint32_t kCockpitMirrorName = 0x82005238;
constexpr uint32_t kCockpitHeadlightNames = 0x8200523C;
constexpr uint32_t kLightFrontNames = 0x820055D0;
constexpr uint32_t kLightSideNames = 0x82005618;
constexpr uint32_t kLightRearNames = 0x82005660;
constexpr uint32_t kFrontBumperNames = 0x825F25A4;
constexpr uint32_t kCoolerName = 0x825F25D0;
constexpr uint32_t kRearBumperNames = 0x825F25D4;
constexpr uint32_t kSideSkirtsName = 0x825F25F0;
constexpr uint32_t kRearSpoilerNames = 0x825F25F4;
constexpr uint32_t kBonnetNames = 0x825F2600;
constexpr uint32_t kLeftDoorNames = 0x825F2608;
constexpr uint32_t kLeftMirrorName = 0x825F266C;
constexpr uint32_t kRightDoorNames = 0x825F2670;
constexpr uint32_t kRightMirrorName = 0x825F26D4;
constexpr uint32_t kDoorNames = 0x825F26D8;
constexpr uint32_t kMirrorName = 0x825F2734;
constexpr uint32_t kHeadlightNames = 0x825F2738;
constexpr uint32_t kTailLightNames = 0x825F276C;
constexpr uint32_t kFenderNames = 0x825F27A8;
constexpr uint32_t kCabinNames = 0x825F27C4;
constexpr uint32_t kEngineNames = 0x825F27D8;
constexpr uint32_t kMufflerNames = 0x825F27E0;
constexpr uint32_t kShadowNames = 0x825F27F4;
constexpr uint32_t kInteriorBodyName = 0x825F2814;
constexpr uint32_t kDialNames = 0x825F2818;
constexpr uint32_t kMeterNames = 0x825F2848;
constexpr uint32_t kSteeringNames = 0x825F28A0;
constexpr uint32_t kSeatNames = 0x825F28B0;
constexpr uint32_t kRollCageNames = 0x825F28C0;
constexpr uint32_t kTrafficBodyNames = 0x825F28DC;
constexpr uint32_t kTrafficHeadlightNames = 0x825F28F4;
constexpr uint32_t kTrafficTailLightNames = 0x825F2910;
constexpr uint32_t kTireNames = 0x825F294C;
constexpr uint32_t kRimANames = 0x825F2964;
constexpr uint32_t kRimBNames = 0x825F2980;
constexpr uint32_t kBrakeNames = 0x825F299C;

// How near two found points are taken to be one (sub_820D16B0's f1).
constexpr double kPartsLinkDistance = 5.0;
constexpr double kNearLinkDistance = 1.0;  // The cockpit's, lights', dials' and plate's.
constexpr double kTrafficLinkDistance = 3.0;

void SetW(Vector& v) { v.w = 1.0f; }

using game::Identity;

// The point records' matrices: the first at +16, the second at +80.
Matrix* RecordMatrix(PointRecord& record, int which) {
  return At<Matrix>(guest::AddressOf(&record.points[4 * which]));
}

const char* NameAt(uint32_t table, int index) {
  return At<char>(*guest::Element<u32_be>(table, uint32_t(index)));
}

// The object a point table belongs to (the adapters get the table's address).
template <typename Owner>
Owner* OwnerOf(uint32_t member, size_t offset) {
  return At<Owner>(member - uint32_t(offset));
}

// Each record cleared and named: the first `nodes` by node, the rest by shape.
void ResetRecords(Guest& g, PointRecord* records, int count, uint32_t names, int nodes = 0) {
  for (int i = 0; i < count; i++) {
    game::PointRecordClear(g, &records[i]);
    if (i < nodes) {
      game::PointRecordSetNode(&records[i], NameAt(names, i));
    } else {
      game::PointRecordSetShape(&records[i], NameAt(names, i));
    }
  }
}

// A lone record's defaults: cleared and named by shape.
void ResetRecord(Guest& g, PointRecord& record, uint32_t name) {
  game::PointRecordClear(g, &record);
  game::PointRecordSetShape(&record, NameAt(name, 0));
}

// A lone record's constructor (PartsPoints::InitCooling and the like).
uint32_t InitRecord(Guest& g, PointRecord* record, uint32_t name) {
  game::PointRecordConstruct(g, record);
  ResetRecord(g, *record, name);
  return guest::AddressOf(record);
}

template <size_t N>
void ConstructRecords(Guest& g, PointRecord (&records)[N]) {
  for (PointRecord& record : records) {
    game::PointRecordConstruct(g, &record);
  }
}

// The records' destructor is empty.
void DestroyRecord(Guest& g, PointRecord& record) {}

template <size_t N>
void DestroyRecords(Guest& g, PointRecord (&records)[N]) {
  for (int i = int(N) - 1; i >= 0; i--) {
    DestroyRecord(g, records[i]);
  }
}

void FindByNode(Guest& g, PointRecord& record, uint32_t model) {
  game::FindPointByNode(g, &record, At<game::PartModel>(model));
}
void FindByShape(Guest& g, PointRecord& record, uint32_t model) {
  game::ModelPointFindShape(g, &record, model);
}

// The first `nodes` records found by node, the rest by shape.
void FindRecords(Guest& g, PointRecord* records, int count, int nodes, uint32_t model) {
  for (int i = 0; i < count; i++) {
    if (i < nodes) {
      FindByNode(g, records[i], model);
    } else {
      FindByShape(g, records[i], model);
    }
  }
}

// sub_820D16B0 on what a find left in the record, with a distance in f1.
void Link(Guest& g, const PointRecord& record, double distance) {
  game::ScaleMaterials(g, At<game::Model>(record.unknown_4), record.unknown_228, float(distance));
}

void ResetValue(u32_be& to) { to = *At<u32_be>(kResetValue); }

// ScenePools::ReleaseA on a first-set object, and ReleaseB on one of a car scene's.
void ReleaseFirstSet(Guest& g, uint32_t pool, uint32_t object) {
  const uint32_t index = uint32_t(At<ScenePoolObjectHeader>(object)->index);
  game::ScenePoolsReleaseA(g, At<game::ScenePoolSet>(uint32_t(*At<u32_be>(kFirstSet))), pool, index);
}
void ReleaseSecondSet(Guest& g, uint32_t scene, uint32_t pool, uint32_t object) {
  const int32_t index = At<ScenePoolObjectHeader>(object)->index;
  game::ScenePoolsReleaseB(g, At<CarScene>(scene), pool, index);
}

// The scene objects' base: PoolNode::PoolNode (with the list the caller gave).
void ConstructBase(Guest& g, ScenePoolObjectHeader* header, uint32_t list, uint32_t vtable) {
  game::PoolNodeConstruct(&header->node, At<game::PoolNodeList>(list));  // PoolNode::PoolNode
  header->index = -1;
  header->node.vtable = vtable;
  header->state = 0;
}

uint32_t DestroyBase(Guest& g, ScenePoolObjectHeader* header) {
  header->node.vtable = kPoolNodeVtable;
  return guest::AddressOf(game::PoolNodeDestroy(&header->node));  // PoolNode::~PoolNode
}

// A deleting destructor's flag 1 frees the object.
void FreeIf(Guest& g, void* object, uint32_t flags) {
  if (flags & 1) {
    game::memory::OperatorDelete(g, object);  // operator delete
  }
}

}  // namespace

#define SBX_SECOND_SET_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();              \
  Guest g(ctx, base);

namespace game {

// --- Point records ---

// PointRecord::Clear: nothing found, both matrices the identity, the names empty.
void PointRecordClear(Guest& g, PointRecord* record) {
  guest::StackFrame frame(g.ctx, 208);
  Matrix* identity = At<Matrix>(frame.Local(96));
  record->unknown_224 = -1;
  record->unknown_228 = -1;
  record->unknown_0 = 0;
  record->unknown_4 = 0;
  record->unknown_8 = 0;
  *identity = Identity();
  renderer::Memcpy(g, guest::AddressOf(RecordMatrix(*record, 0)), guest::AddressOf(identity), 64u);  // memcpy
  *identity = Identity();
  renderer::Memcpy(g, guest::AddressOf(RecordMatrix(*record, 1)), guest::AddressOf(identity), 64u);  // memcpy
  record->points[8] = {0.0f, 0.0f, 0.0f, 1.0f};
  record->node[0] = 0;
  record->shape[0] = 0;
}

// PointRecord::PointRecord
uint32_t PointRecordConstruct(Guest& g, PointRecord* record) {
  for (Vector& point : record->points) {
    SetW(point);
  }
  PointRecordClear(g, record);
  return guest::AddressOf(record);
}

// PointRecord::SetNode and SetShape: the names a find looks for.
void PointRecordSetNode(PointRecord* record, const char* name) {
  for (char* to = record->node; (*to++ = *name++) != 0;) {
  }
}

void PointRecordSetShape(PointRecord* record, const char* name) {
  for (char* to = record->shape; (*to++ = *name++) != 0;) {
  }
}

// ModelPoint::FindShape: the record cleared, then the first of the model's shape
// nodes whose shape is named as the record's shape. Returns whether one was.
bool ModelPointFindShape(Guest& g, PointRecord* record, uint32_t model_address) {
  guest::StackFrame frame(g.ctx, 208);
  Matrix* identity = At<Matrix>(frame.Local(80));
  Model* model = At<Model>(model_address);
  record->unknown_228 = -1;
  record->unknown_0 = 0;
  record->unknown_4 = 0;
  record->unknown_8 = 0;
  *identity = Identity();
  renderer::Memcpy(g, guest::AddressOf(RecordMatrix(*record, 0)), guest::AddressOf(identity), 64u);  // memcpy
  const int32_t count = int32_t(model->header_count_1);
  for (int32_t i = 0; i < count; i++) {
    const ModelShapeNode* node =
        guest::Element<ModelShapeNode>(model->header_sections[1], uint32_t(i));
    if (node->shape_index == -1) {
      continue;
    }
    const uint32_t mesh = guest::AddressOf(model->MeshAt(uint32_t(int32_t(node->shape_index))));
    if (ModelNameMatches(At<char>(mesh), record->shape) != 0) {  // NameMatches
      record->unknown_4 = model_address;
      record->unknown_8 = mesh;
      record->unknown_228 = node->shape_index;
      return true;
    }
  }
  return false;
}

// --- The cockpit ---

void CockpitPointsResetFenders(Guest& g, PointRecord* records) {
  ResetRecords(g, records, 3, kCockpitFenderNames);
}
void CockpitPointsResetCabin(Guest& g, PointRecord* records) {
  ResetRecords(g, records, 2, kCockpitCabinNames);
}
void CockpitPointsResetDoors(Guest& g, PointRecord* records) {
  ResetRecords(g, records, 2, kCockpitDoorNames);
}
void CockpitPointsResetHeadlights(Guest& g, PointRecord* records) {
  ResetRecords(g, records, 8, kCockpitHeadlightNames, 4);
}

// CockpitPoints::InitBonnet and InitMirror
uint32_t CockpitPointsInitBonnet(Guest& g, PointRecord* record) {
  return InitRecord(g, record, kCockpitBonnetName);
}
uint32_t CockpitPointsInitMirror(Guest& g, PointRecord* record) {
  return InitRecord(g, record, kCockpitMirrorName);
}

// CockpitPoints::CockpitPoints
uint32_t CockpitPointsConstruct(Guest& g, CockpitPoints* cockpit) {
  ConstructRecords(g, cockpit->records_0);
  CockpitPointsResetFenders(g, cockpit->records_0);
  ConstructRecords(g, cockpit->records_720);
  CockpitPointsResetCabin(g, cockpit->records_720);
  CockpitPointsInitBonnet(g, &cockpit->record_1200);
  ConstructRecords(g, cockpit->records_1440);
  CockpitPointsResetDoors(g, cockpit->records_1440);
  CockpitPointsInitMirror(g, &cockpit->record_1920);
  ConstructRecords(g, cockpit->records_2160);
  CockpitPointsResetHeadlights(g, cockpit->records_2160);
  return guest::AddressOf(cockpit);
}

// CockpitPoints::~CockpitPoints
void CockpitPointsDestroy(Guest& g, CockpitPoints* cockpit) {
  DestroyRecords(g, cockpit->records_2160);
  DestroyRecord(g, cockpit->record_1920);
  DestroyRecords(g, cockpit->records_1440);
  DestroyRecord(g, cockpit->record_1200);
  DestroyRecords(g, cockpit->records_720);
  DestroyRecords(g, cockpit->records_0);
}

// CockpitPoints::Reset: the groups' defaults; the scene cockpit's record word cleared.
void CockpitPointsReset(Guest& g, SceneCockpit* scene) {
  CockpitPoints* cockpit = &scene->points;
  CockpitPointsResetFenders(g, cockpit->records_0);
  CockpitPointsResetCabin(g, cockpit->records_720);
  ResetRecord(g, cockpit->record_1200, kCockpitBonnetName);
  CockpitPointsResetDoors(g, cockpit->records_1440);
  ResetRecord(g, cockpit->record_1920, kCockpitMirrorName);
  CockpitPointsResetHeadlights(g, cockpit->records_2160);
  scene->record_address = 0;
}

// CockpitPoints::FindHeadlights: 8 records, 4 by node.
void CockpitPointsFindHeadlights(Guest& g, PointRecord* records, uint32_t model) {
  FindRecords(g, records, 8, 4, model);
  Link(g, records[5], kNearLinkDistance);
  Link(g, records[6], kNearLinkDistance);
}

// CockpitPoints::Find: `models` the cockpit's six part models.
void CockpitPointsFind(Guest& g, CockpitPoints* cockpit, const u32_be* models) {
  FindRecords(g, cockpit->records_0, 3, 0, models[4]);
  FindRecords(g, cockpit->records_720, 2, 0, models[5]);
  FindByShape(g, cockpit->record_1200, models[0]);
  FindRecords(g, cockpit->records_1440, 2, 0, models[1]);
  FindByShape(g, cockpit->record_1920, models[2]);
  CockpitPointsFindHeadlights(g, cockpit->records_2160, models[3]);
}

// SceneCockpit::Reset
void SceneCockpitReset(Guest& g, SceneCockpit* scene) {
  scene->car_model.address = 0;
  scene->interior.address = 0;
  scene->body.address = 0;
  scene->finished = 0;
  ResetValue(scene->scene.address);
  CockpitRecordReset(scene->record);
  CockpitPointsReset(g, scene);
  scene->record_address = guest::AddressOf(&scene->record);
  for (u32_be& v : scene->part_models) {
    v = 0;
  }
}

// SceneCockpit::Release: its first-set cockpit and its interior back to their pools.
void SceneCockpitRelease(Guest& g, SceneCockpit* scene) {
  if (scene->body.address != 0) {
    ReleaseFirstSet(g, 2, scene->body.address);
  }
  if (scene->interior.address != 0) {
    ReleaseSecondSet(g, scene->scene.address, 3, scene->interior.address);
  }
  SceneCockpitReset(g, scene);
}

uint32_t SceneCockpitDestroy(Guest& g, SceneCockpit* scene) {
  scene->header.node.vtable = kSceneCockpitVtable;
  SceneCockpitRelease(g, scene);
  CockpitPointsDestroy(g, &scene->points);
  return DestroyBase(g, &scene->header);
}

uint32_t SceneCockpitConstruct(Guest& g, SceneCockpit* scene, uint32_t list) {
  ConstructBase(g, &scene->header, list, kSceneCockpitVtable);
  CockpitPointsConstruct(g, &scene->points);
  SceneCockpitReset(g, scene);
  return guest::AddressOf(scene);
}

// --- The lights ---

void LightPointsResetGroup(Guest& g, PointGroup<18>* group, uint32_t names) {
  group->record = 0;
  ResetRecords(g, group->records, 18, names);
}
void LightPointsResetFront(Guest& g, PointGroup<18>* group) {
  LightPointsResetGroup(g, group, kLightFrontNames);
}
void LightPointsResetSides(Guest& g, PointGroup<18>* group) {
  LightPointsResetGroup(g, group, kLightSideNames);
}
void LightPointsResetRear(Guest& g, PointGroup<18>* group) {
  LightPointsResetGroup(g, group, kLightRearNames);
}

// LightPoints::LightPoints
uint32_t LightPointsConstruct(Guest& g, LightPoints* lights) {
  ConstructRecords(g, lights->groups[0].records);
  LightPointsResetFront(g, &lights->groups[0]);
  ConstructRecords(g, lights->groups[1].records);
  LightPointsResetSides(g, &lights->groups[1]);
  ConstructRecords(g, lights->groups[2].records);
  LightPointsResetRear(g, &lights->groups[2]);
  return guest::AddressOf(lights);
}

// LightPoints::~LightPoints
void LightPointsDestroy(Guest& g, LightPoints* lights) {
  for (int i = 2; i >= 0; i--) {
    DestroyRecords(g, lights->groups[i].records);
  }
}

// LightPoints::Reset
void LightPointsReset(Guest& g, LightPoints* lights) {
  LightPointsResetFront(g, &lights->groups[0]);
  LightPointsResetSides(g, &lights->groups[1]);
  LightPointsResetRear(g, &lights->groups[2]);
  for (u32_be& v : lights->unknown_8) {
    v = 0;
  }
}

// LightPoints::FindGroup
void LightPointsFindGroup(Guest& g, PointGroup<18>* group, uint32_t model) {
  for (PointRecord& record : group->records) {
    FindByShape(g, record, model);
    Link(g, record, kNearLinkDistance);
  }
}

// LightPoints::Find
void LightPointsFind(Guest& g, LightPoints* lights, uint32_t model) {
  for (auto& group : lights->groups) {
    LightPointsFindGroup(g, &group, model);
  }
}

// SceneLights::Reset
void SceneLightsReset(Guest& g, SceneLights* scene) {
  scene->car_model.address = 0;
  scene->object.address = 0;
  scene->model.address = 0;
  scene->finished = 0;
  Pool4RecordReset(scene->record);
  LightPointsReset(g, &scene->points);
  ResetValue(scene->scene.address);
  const uint32_t record = guest::AddressOf(&scene->record);
  scene->points.record = record;
  for (auto& group : scene->points.groups) {
    group.record = record;
  }
}

void SceneLightsRelease(Guest& g, SceneLights* scene) {
  if (scene->object.address != 0) {
    ReleaseFirstSet(g, 4, scene->object.address);
  }
  SceneLightsReset(g, scene);
}

uint32_t SceneLightsDestroy(Guest& g, SceneLights* scene) {
  scene->header.node.vtable = kSceneLightsVtable;
  SceneLightsRelease(g, scene);
  LightPointsDestroy(g, &scene->points);
  return DestroyBase(g, &scene->header);
}

uint32_t SceneLightsConstruct(Guest& g, SceneLights* scene, uint32_t list) {
  ConstructBase(g, &scene->header, list, kSceneLightsVtable);
  LightPointsConstruct(g, &scene->points);
  SceneLightsReset(g, scene);
  return guest::AddressOf(scene);
}

// --- The car body's parts ---

void PartsPointsResetFrontBumper(Guest& g, PartsPoints* parts) {
  parts->unknown_2648 = 0;
  parts->number_plate = 0;
  parts->unknown_2640 = 1;
  ResetRecords(g, parts->front_bumper, 11, kFrontBumperNames);
}

void PartsPointsResetRearBumper(Guest& g, PartsPoints* parts) {
  parts->unknown_4576 = 1;
  parts->rear_number_plate = 0;
  ResetRecords(g, parts->rear_bumper, 7, kRearBumperNames);
}

void PartsPointsResetRearSpoiler(Guest& g, PointRecord* records) {
  ResetRecords(g, records, 3, kRearSpoilerNames);
}
void PartsPointsResetBonnet(Guest& g, PointRecord* records) {
  ResetRecords(g, records, 2, kBonnetNames, 1);
}

void PartsPointsResetLeftDoor(Guest& g, DoorPoints* door) {
  door->unknown_6080 = 0;
  ResetRecords(g, door->records, 25, kLeftDoorNames, 2);
}

void PartsPointsResetRightDoor(Guest& g, DoorPoints* door) {
  ResetRecords(g, door->records, 25, kRightDoorNames, 2);
  for (int i = 7; i < 11; i++) {
    Link(g, door->records[i], kPartsLinkDistance);
  }
}

void PartsPointsResetDoors(Guest& g, PointRecord* records) {
  ResetRecords(g, records, 23, kDoorNames);
}

// The headlights' defaults; their matrix the identity.
void PartsPointsResetHeadlights(Guest& g, HeadlightPoints* lights) {
  guest::StackFrame frame(g.ctx, 192);
  Matrix* identity = At<Matrix>(frame.Local(80));
  ResetRecords(g, lights->records, 13, kHeadlightNames, 7);
  *identity = Identity();
  renderer::Memcpy(g, guest::AddressOf(lights->points), guest::AddressOf(identity), 64u);  // memcpy
}

void PartsPointsResetTailLights(Guest& g, PointRecord* records) {
  ResetRecords(g, records, 15, kTailLightNames, 8);
}
void PartsPointsResetFenders(Guest& g, PointRecord* records) {
  ResetRecords(g, records, 7, kFenderNames);
}
void PartsPointsResetCabin(Guest& g, PointRecord* records) {
  ResetRecords(g, records, 5, kCabinNames);
}
void PartsPointsResetEngine(Guest& g, PointRecord* records) {
  ResetRecords(g, records, 2, kEngineNames);
}
void PartsPointsResetMufflers(Guest& g, MufflerPoints* mufflers) {
  ResetRecords(g, mufflers->records, 5, kMufflerNames, 4);
}

// The shadows' defaults; the scene parts' word after the points cleared.
void PartsPointsResetShadows(Guest& g, SceneParts* scene) {
  scene->unknown_37232 = 0;
  ResetRecords(g, scene->points.shadows, 4, kShadowNames);
}

// PartsPoints::InitLeftDoor and InitRightDoor
uint32_t PartsPointsInitLeftDoor(Guest& g, DoorPoints* door) {
  ConstructRecords(g, door->records);
  for (Vector& point : door->points) {
    SetW(point);
  }
  PartsPointsResetLeftDoor(g, door);
  return guest::AddressOf(door);
}

uint32_t PartsPointsInitRightDoor(Guest& g, DoorPoints* door) {
  ConstructRecords(g, door->records);
  for (Vector& point : door->points) {
    SetW(point);
  }
  PartsPointsResetRightDoor(g, door);
  return guest::AddressOf(door);
}

// PartsPoints::InitMufflers
uint32_t PartsPointsInitMufflers(Guest& g, MufflerPoints* mufflers) {
  for (Vector& point : mufflers->points) {
    SetW(point);
  }
  ConstructRecords(g, mufflers->records);
  PartsPointsResetMufflers(g, mufflers);
  return guest::AddressOf(mufflers);
}

// PartsPoints::InitHeadlights
uint32_t PartsPointsInitHeadlights(Guest& g, HeadlightPoints* lights) {
  ConstructRecords(g, lights->records);
  for (Vector& point : lights->points) {
    SetW(point);
  }
  PartsPointsResetHeadlights(g, lights);
  return guest::AddressOf(lights);
}

// PartsPoints::PartsPoints
uint32_t PartsPointsConstruct(Guest& g, SceneParts* scene) {
  PartsPoints* parts = &scene->points;
  ConstructRecords(g, parts->front_bumper);
  PartsPointsResetFrontBumper(g, parts);
  InitRecord(g, &parts->cooler, kCoolerName);
  ConstructRecords(g, parts->rear_bumper);
  PartsPointsResetRearBumper(g, parts);
  InitRecord(g, &parts->side_skirts, kSideSkirtsName);
  ConstructRecords(g, parts->rear_spoiler);
  PartsPointsResetRearSpoiler(g, parts->rear_spoiler);
  ConstructRecords(g, parts->bonnet);
  PartsPointsResetBonnet(g, parts->bonnet);
  PartsPointsInitLeftDoor(g, &parts->left_door);
  PartsPointsInitRightDoor(g, &parts->right_door);
  ConstructRecords(g, parts->doors);
  PartsPointsResetDoors(g, parts->doors);
  InitRecord(g, &parts->unknown_23760, kLeftMirrorName);
  InitRecord(g, &parts->unknown_24000, kRightMirrorName);
  InitRecord(g, &parts->unknown_24240, kMirrorName);
  PartsPointsInitHeadlights(g, &parts->headlights);
  ConstructRecords(g, parts->tail_lights);
  PartsPointsResetTailLights(g, parts->tail_lights);
  ConstructRecords(g, parts->fenders);
  PartsPointsResetFenders(g, parts->fenders);
  ConstructRecords(g, parts->cabin);
  PartsPointsResetCabin(g, parts->cabin);
  ConstructRecords(g, parts->engine);
  PartsPointsResetEngine(g, parts->engine);
  PartsPointsInitMufflers(g, &parts->mufflers);
  ConstructRecords(g, parts->shadows);
  PartsPointsResetShadows(g, scene);
  return guest::AddressOf(parts);
}

// PartsPoints::~PartsPoints
void PartsPointsDestroy(Guest& g, PartsPoints* parts) {
  DestroyRecords(g, parts->shadows);
  DestroyRecords(g, parts->mufflers.records);
  DestroyRecords(g, parts->engine);
  DestroyRecords(g, parts->cabin);
  DestroyRecords(g, parts->fenders);
  DestroyRecords(g, parts->tail_lights);
  DestroyRecords(g, parts->headlights.records);
  DestroyRecord(g, parts->unknown_24240);
  DestroyRecord(g, parts->unknown_24000);
  DestroyRecord(g, parts->unknown_23760);
  DestroyRecords(g, parts->doors);
  DestroyRecords(g, parts->right_door.records);
  DestroyRecords(g, parts->left_door.records);
  DestroyRecords(g, parts->bonnet);
  DestroyRecords(g, parts->rear_spoiler);
  DestroyRecord(g, parts->side_skirts);
  DestroyRecords(g, parts->rear_bumper);
  DestroyRecord(g, parts->cooler);
  DestroyRecords(g, parts->front_bumper);
}

// PartsPoints::Reset: the scene words the finds copy cleared, then every group's
// defaults.
void PartsPointsReset(Guest& g, SceneParts* scene) {
  PartsPoints* parts = &scene->points;
  ResetValue(scene->points_scene);
  scene->car_record = 0;
  scene->points_skeleton = 0;
  PartsPointsResetFrontBumper(g, parts);
  ResetRecord(g, parts->cooler, kCoolerName);
  PartsPointsResetRearBumper(g, parts);
  ResetRecord(g, parts->side_skirts, kSideSkirtsName);
  PartsPointsResetRearSpoiler(g, parts->rear_spoiler);
  PartsPointsResetBonnet(g, parts->bonnet);
  PartsPointsResetLeftDoor(g, &parts->left_door);
  PartsPointsResetRightDoor(g, &parts->right_door);
  PartsPointsResetDoors(g, parts->doors);
  ResetRecord(g, parts->unknown_23760, kLeftMirrorName);
  ResetRecord(g, parts->unknown_24000, kRightMirrorName);
  ResetRecord(g, parts->unknown_24240, kMirrorName);
  PartsPointsResetHeadlights(g, &parts->headlights);
  PartsPointsResetTailLights(g, parts->tail_lights);
  PartsPointsResetFenders(g, parts->fenders);
  PartsPointsResetCabin(g, parts->cabin);
  PartsPointsResetEngine(g, parts->engine);
  PartsPointsResetMufflers(g, &parts->mufflers);
  PartsPointsResetShadows(g, scene);
}

// PartsPoints::FindFrontBumper: the found number plate gets the car model's word.
void PartsPointsFindFrontBumper(Guest& g, PartsPoints* parts, uint32_t model) {
  PointRecord* records = parts->front_bumper;
  FindRecords(g, records, 11, 0, model);
  for (int i = 3; i < 6; i++) {
    Link(g, records[i], kPartsLinkDistance);
  }
  if (records[8].unknown_4 != 0) {
    At<PartModel>(records[8].unknown_4)->unknown_452[1] = parts->number_plate;
  }
}

void PartsPointsFindRearBumper(Guest& g, PartsPoints* parts, uint32_t model) {
  PointRecord* records = parts->rear_bumper;
  FindRecords(g, records, 7, 0, model);
  Link(g, records[1], kNearLinkDistance);
  for (int i = 2; i < 5; i++) {
    Link(g, records[i], kPartsLinkDistance);
  }
  if (records[6].unknown_4 != 0) {
    At<PartModel>(records[6].unknown_4)->unknown_452[1] = parts->rear_number_plate;
  }
}

// The car body's finds of one group.
void PartsPointsFindRearSpoiler(Guest& g, PointRecord* records, uint32_t model) {
  FindRecords(g, records, 3, 0, model);
  Link(g, records[2], kPartsLinkDistance);
  Link(g, records[1], kPartsLinkDistance);
}
void PartsPointsFindBonnet(Guest& g, PointRecord* records, uint32_t model) {
  FindRecords(g, records, 2, 1, model);
}
void PartsPointsFindLeftDoor(Guest& g, PointRecord* records, uint32_t model) {
  FindRecords(g, records, 25, 2, model);
  for (int i = 7; i < 11; i++) {
    Link(g, records[i], kPartsLinkDistance);
  }
}
void PartsPointsFindRightDoor(Guest& g, PointRecord* records, uint32_t model) {
  FindRecords(g, records, 25, 2, model);
}
void PartsPointsFindDoors(Guest& g, PointRecord* records, uint32_t model) {
  FindRecords(g, records, 23, 0, model);
  for (int i = 3; i < 11; i++) {
    Link(g, records[i], kPartsLinkDistance);
  }
}
void PartsPointsFindTailLights(Guest& g, PointRecord* records, uint32_t model) {
  FindRecords(g, records, 15, 8, model);
  for (int i = 8; i < 13; i++) {
    Link(g, records[i], kPartsLinkDistance);
  }
}
void PartsPointsFindFenders(Guest& g, PointRecord* records, uint32_t model) {
  FindRecords(g, records, 7, 0, model);
  Link(g, records[3], kPartsLinkDistance);
  Link(g, records[4], kPartsLinkDistance);
}
void PartsPointsFindCabin(Guest& g, PointRecord* records, uint32_t model) {
  FindRecords(g, records, 5, 0, model);
  Link(g, records[0], kPartsLinkDistance);
  Link(g, records[1], kPartsLinkDistance);
}

// PartsPoints::FindHeadlights: 13 records, 7 by node; the first record's node angle
// kept.
void PartsPointsFindHeadlights(Guest& g, PartsPoints* parts, uint32_t model) {
  PointRecord* records = parts->headlights.records;
  FindRecords(g, records, 13, 7, model);
  if (records[0].unknown_4 == 0) {
    return;
  }
  Skeleton* skeleton = At<Skeleton>(records[0].unknown_0);
  parts->light_value = skeleton->State(uint32_t(int32_t(records[0].unknown_224)))->angles.x;
  for (int i = 7; i < 11; i++) {
    Link(g, records[i], kPartsLinkDistance);
  }
}

// PartsPoints::FindMufflers: four by node, each one's matrix copied to the mufflers'
// own; the fifth by shape.
void PartsPointsFindMufflers(Guest& g, MufflerPoints* mufflers, uint32_t model) {
  guest::StackFrame frame(g.ctx, 192);
  Matrix* copy = At<Matrix>(frame.Local(80));
  for (int i = 0; i < 5; i++) {
    PointRecord& record = mufflers->records[i];
    if (i < 4) {
      FindByNode(g, record, model);
      renderer::Memcpy(g, guest::AddressOf(copy), guest::AddressOf(RecordMatrix(record, 0)), 64u);  // memcpy
      game::MatrixCopy(g, reinterpret_cast<game::Matrix*>(&mufflers->points[4 * i]), copy);  // Matrix::Copy
    } else {
      FindByShape(g, record, model);
    }
  }
}

// PartsPoints::Find: `models` the 17 part models by kind (0 for a kind not there).
// The model set (0 the front end's, else the race's) picks the doors and mirrors.
void PartsPointsFind(Guest& g, SceneParts* scene, const u32_be* models) {
  PartsPoints* parts = &scene->points;
  const uint32_t word_37252 = scene->car_record;
  SceneCarModel* car_model = At<SceneCarModel>(scene->points_car_model);
  parts->unknown_2648 = word_37252;
  // The plates' two texture headers.
  const game::TexturePair& plate = car_model->model->loads.plate;
  parts->number_plate = plate.header;
  parts->rear_number_plate = plate.header_b;
  const auto model_set = [&] { return uint32_t(At<CarScene>(scene->points_scene)->model_set); };
  if (model_set() == 0) {
    parts->left_door.unknown_6080 = word_37252;
    parts->right_door.unknown_6080 = word_37252;
    parts->left_door.unknown_6084 = scene->record_address;
    parts->left_door.unknown_6000 = scene->points_skeleton;
    parts->right_door.unknown_6084 = scene->record_address;
    parts->right_door.unknown_6000 = scene->points_skeleton;
  } else {
    const uint32_t word_37256 = scene->record_address;
    parts->unknown_23744 = word_37256;
    scene->unknown_37232 = word_37256;
  }
  for (int kind = 0; kind < 17; kind++) {
    const uint32_t model = models[kind];
    if (model == 0) {
      continue;
    }
    const bool front_end = model_set() == 0;
    switch (kind) {
      case 0:
        PartsPointsFindFrontBumper(g, parts, model);
        break;
      case 1:
        FindByShape(g, parts->cooler, model);
        break;
      case 2:
        PartsPointsFindRearBumper(g, parts, model);
        break;
      case 3:
        FindByShape(g, parts->side_skirts, model);
        break;
      case 4:
        PartsPointsFindRearSpoiler(g, parts->rear_spoiler, model);
        break;
      case 5:
        PartsPointsFindBonnet(g, parts->bonnet, model);
        break;
      case 6:
        if (front_end) {
          PartsPointsFindLeftDoor(g, parts->left_door.records, model);
        } else {
          PartsPointsFindDoors(g, parts->doors, model);
        }
        break;
      case 7:
        if (front_end) {
          PartsPointsFindRightDoor(g, parts->right_door.records, model);
        }
        break;
      case 8:
        FindByShape(g, front_end ? parts->unknown_23760 : parts->unknown_24240, model);
        break;
      case 9:
        if (front_end) {
          FindByShape(g, parts->unknown_24000, model);
        }
        break;
      case 10:
        PartsPointsFindHeadlights(g, parts, model);
        break;
      case 11:
        PartsPointsFindTailLights(g, parts->tail_lights, model);
        break;
      case 12:
        PartsPointsFindFenders(g, parts->fenders, model);
        break;
      case 13:
        PartsPointsFindCabin(g, parts->cabin, model);
        break;
      case 14:
        FindRecords(g, parts->engine, 2, 0, model);
        break;
      case 15:
        PartsPointsFindMufflers(g, &parts->mufflers, model);
        break;
      case 16:
        if (!front_end) {
          FindRecords(g, parts->shadows, 4, 0, model);
        }
        break;
    }
  }
}

// SceneParts::Reset
void ScenePartsReset(Guest& g, SceneParts* scene) {
  PartsRecordReset(scene->record);
  PartsPointsReset(g, scene);
  scene->car_model.address = 0;
  scene->skeleton = 0;
  scene->parts.address = 0;
  scene->unknown_37280 = 0;
  scene->loaded = 0;
  ResetValue(scene->scene.address);
  game::crt::FillMemory(AddressOf(scene->part_models), 0u, uint32_t(sizeof(scene->part_models)));  // memset
}

void ScenePartsRelease(Guest& g, SceneParts* scene) {
  if (scene->parts.address != 0) {
    ReleaseFirstSet(g, 1, scene->parts.address);
  }
  ScenePartsReset(g, scene);
}

uint32_t ScenePartsDestroy(Guest& g, SceneParts* scene) {
  scene->header.node.vtable = kScenePartsVtable;
  ScenePartsRelease(g, scene);
  PartsPointsDestroy(g, &scene->points);
  return DestroyBase(g, &scene->header);
}

uint32_t ScenePartsConstruct(Guest& g, SceneParts* scene, uint32_t list) {
  ConstructBase(g, &scene->header, list, kScenePartsVtable);
  PartsPointsConstruct(g, scene);
  ScenePartsReset(g, scene);
  return guest::AddressOf(scene);
}

// --- The interior ---

void InteriorPointsResetDials(Guest& g, PointGroup<12>* dials) {
  dials->record = 0;
  dials->unknown_8 = 0;
  dials->unknown_4 = -1;
  ResetRecords(g, dials->records, 12, kDialNames, 2);
}

void InteriorPointsResetMeters(Guest& g, InteriorPoints* interior) {
  PointGroup<22>& meters = interior->meters.group;
  meters.record = 0;
  meters.unknown_4 = -1;
  interior->meters.texture_provider = 0;
  ResetRecords(g, meters.records, 22, kMeterNames, 7);
  for (u32_be& provider : interior->meters.gauge_providers) {
    provider = 0;
  }
}

void InteriorPointsResetSteering(Guest& g, PointGroup<4>* group) {
  ResetRecords(g, group->records, 4, kSteeringNames);
}
void InteriorPointsResetSeats(Guest& g, PointGroup<4>* group) {
  ResetRecords(g, group->records, 4, kSeatNames, 2);
}
void InteriorPointsResetRollCage(Guest& g, PointGroup<4>* group) {
  ResetRecords(g, group->records, 4, kRollCageNames);
}

// InteriorPoints::InitBody
uint32_t InteriorPointsInitBody(Guest& g, PointRecord* record) {
  return InitRecord(g, record, kInteriorBodyName);
}

// InteriorPoints::InteriorPoints
uint32_t InteriorPointsConstruct(Guest& g, InteriorPoints* interior) {
  InteriorPointsInitBody(g, &interior->record_0);
  ConstructRecords(g, interior->dials.group.records);
  InteriorPointsResetDials(g, &interior->dials.group);
  ConstructRecords(g, interior->meters.group.records);
  InteriorPointsResetMeters(g, interior);
  ConstructRecords(g, interior->group_8512.records);
  InteriorPointsResetSteering(g, &interior->group_8512);
  ConstructRecords(g, interior->group_9488.records);
  InteriorPointsResetSeats(g, &interior->group_9488);
  ConstructRecords(g, interior->group_10464.records);
  InteriorPointsResetRollCage(g, &interior->group_10464);
  return guest::AddressOf(interior);
}

// InteriorPoints::~InteriorPoints
void InteriorPointsDestroy(Guest& g, InteriorPoints* interior) {
  DestroyRecords(g, interior->group_10464.records);
  DestroyRecords(g, interior->group_9488.records);
  DestroyRecords(g, interior->group_8512.records);
  DestroyRecords(g, interior->meters.group.records);
  DestroyRecords(g, interior->dials.group.records);
  DestroyRecord(g, interior->record_0);
}

// InteriorPoints::Reset: the scene interior's words after the points, then the groups.
void InteriorPointsReset(Guest& g, SceneInterior* scene) {
  InteriorPoints* interior = &scene->points;
  scene->seat = 0;
  scene->record_address = 0;
  scene->skeleton_points = 0;
  scene->cockpit_points = 0;
  scene->accessory_word = 1;
  ResetRecord(g, interior->record_0, kInteriorBodyName);
  InteriorPointsResetDials(g, &interior->dials.group);
  InteriorPointsResetMeters(g, interior);
  InteriorPointsResetSteering(g, &interior->group_8512);
  InteriorPointsResetSeats(g, &interior->group_9488);
  InteriorPointsResetRollCage(g, &interior->group_10464);
}

// InteriorPoints::FindDials: 12 records, 2 by node; the blocks with dial lights link
// the last three.
void InteriorPointsFindDials(Guest& g, PointGroup<12>* dials, uint32_t model) {
  FindRecords(g, dials->records, 12, 2, model);
  if (IsBlockSetB(dials->unknown_4) || IsBlockSetA(dials->unknown_4)) {
    for (int i = 9; i < 12; i++) {
      Link(g, dials->records[i], kNearLinkDistance);
    }
  }
}

// InteriorPoints::FindMeters and FindSeats
void InteriorPointsFindMeters(Guest& g, PointGroup<22>* meters, uint32_t model) {
  FindRecords(g, meters->records, 22, 7, model);
}
void InteriorPointsFindSeats(Guest& g, PointGroup<4>* seats, uint32_t model) {
  FindRecords(g, seats->records, 4, 2, model);
}

// InteriorPoints::Find: the groups get the interior's record; `models` the six part
// models.
void InteriorPointsFind(Guest& g, SceneInterior* scene, const u32_be* models) {
  InteriorPoints* interior = &scene->points;
  const uint32_t record = scene->record_address;
  interior->dials.group.record = record;
  interior->group_9488.unknown_4 = int32_t(uint32_t(scene->seat));
  interior->meters.group.record = record;
  interior->group_8512.record = record;
  interior->group_9488.record = record;
  const int32_t index = At<InteriorRecord>(record)->unknown_100;
  if (index != 0) {
    // The car scene's part model for the record's index (1 on).
    CarScene* car_scene = At<CarScene>(*At<u32_be>(kResetValue));
    interior->group_9488.unknown_8 = guest::AddressOf(&car_scene->assets.parts_1184[0]) +
                                     uint32_t(index - 1) * uint32_t(sizeof(PartModel));
  }
  interior->group_10464.record = record;
  FindByShape(g, interior->record_0, models[2]);
  InteriorPointsFindDials(g, &interior->dials.group, models[3]);
  InteriorPointsFindMeters(g, &interior->meters.group, models[0]);
  FindRecords(g, interior->group_8512.records, 4, 0, models[5]);
  InteriorPointsFindSeats(g, &interior->group_9488, models[4]);
  FindRecords(g, interior->group_10464.records, 4, 0, models[1]);
}

// SceneInterior::Reset
void SceneInteriorReset(Guest& g, SceneInterior* scene) {
  scene->car_model.address = 0;
  scene->skeleton = 0;
  scene->texture_provider = 0;
  scene->interior.address = 0;
  scene->in_cockpit = 0;
  scene->finished = 0;
  scene->cockpit_texture = 0;
  InteriorRecordReset(scene->record);
  InteriorPointsReset(g, scene);
  ResetValue(scene->scene.address);
  for (u32_be& v : scene->part_models) {
    v = 0;
  }
}

void SceneInteriorRelease(Guest& g, SceneInterior* scene) {
  if (scene->interior.address != 0) {
    ReleaseFirstSet(g, 3, scene->interior.address);
  }
  SceneInteriorReset(g, scene);
}

uint32_t SceneInteriorDestroy(Guest& g, SceneInterior* scene) {
  scene->header.node.vtable = kSceneInteriorVtable;
  SceneInteriorRelease(g, scene);
  InteriorPointsDestroy(g, &scene->points);
  return DestroyBase(g, &scene->header);
}

uint32_t SceneInteriorConstruct(Guest& g, SceneInterior* scene, uint32_t list) {
  ConstructBase(g, &scene->header, list, kSceneInteriorVtable);
  InteriorPointsConstruct(g, &scene->points);
  SceneInteriorReset(g, scene);
  return guest::AddressOf(scene);
}

// --- The traffic cars ---

void TrafficPointsResetBody(Guest& g, PointRecord* records) {
  ResetRecords(g, records, 6, kTrafficBodyNames);
}
void TrafficPointsResetHeadlights(Guest& g, PointRecord* records) {
  ResetRecords(g, records, 7, kTrafficHeadlightNames, 4);
}
void TrafficPointsResetTailLights(Guest& g, PointRecord* records) {
  ResetRecords(g, records, 12, kTrafficTailLightNames, 8);
}

// TrafficPoints::TrafficPoints
uint32_t TrafficPointsConstruct(Guest& g, TrafficPoints* traffic) {
  ConstructRecords(g, traffic->body);
  TrafficPointsResetBody(g, traffic->body);
  ConstructRecords(g, traffic->headlights);
  TrafficPointsResetHeadlights(g, traffic->headlights);
  ConstructRecords(g, traffic->tail_lights);
  TrafficPointsResetTailLights(g, traffic->tail_lights);
  return guest::AddressOf(traffic);
}

// TrafficPoints::~TrafficPoints
void TrafficPointsDestroy(Guest& g, TrafficPoints* traffic) {
  DestroyRecords(g, traffic->tail_lights);
  DestroyRecords(g, traffic->headlights);
  DestroyRecords(g, traffic->body);
}

// TrafficPoints::Reset
void TrafficPointsReset(Guest& g, TrafficPoints* traffic) {
  traffic->unknown_0 = 0;
  TrafficPointsResetBody(g, traffic->body);
  TrafficPointsResetHeadlights(g, traffic->headlights);
  TrafficPointsResetTailLights(g, traffic->tail_lights);
}

// TrafficPoints::FindBody: four models for the six records.
void TrafficPointsFindBody(Guest& g, PointRecord* body, uint32_t a, uint32_t b, uint32_t c,
                           uint32_t d) {
  FindByShape(g, body[0], d);
  FindByShape(g, body[1], a);
  FindByShape(g, body[2], c);
  FindByShape(g, body[3], c);
  FindByShape(g, body[4], a);
  FindByShape(g, body[5], b);
}

void TrafficPointsFindHeadlights(Guest& g, PointRecord* records, uint32_t model) {
  FindRecords(g, records, 7, 4, model);
  Link(g, records[5], kTrafficLinkDistance);
}

void TrafficPointsFindTailLights(Guest& g, PointRecord* records, uint32_t model) {
  FindRecords(g, records, 12, 8, model);
  Link(g, records[9], kTrafficLinkDistance);
  Link(g, records[10], kTrafficLinkDistance);
}

// TrafficPoints::Find: `models` the six part models.
void TrafficPointsFind(Guest& g, TrafficPoints* traffic, const u32_be* models) {
  TrafficPointsFindBody(g, traffic->body, models[0], models[1], models[2], models[3]);
  TrafficPointsFindHeadlights(g, traffic->headlights, models[4]);
  TrafficPointsFindTailLights(g, traffic->tail_lights, models[5]);
}

// SceneTraffic::Reset
void SceneTrafficReset(Guest& g, SceneTraffic* scene) {
  CarRecordReset(scene->record);
  TrafficPointsReset(g, &scene->points);
  scene->skeleton = 0;
  scene->body.address = 0;
  scene->finished = 0;
  for (u32_be& v : scene->part_models) {
    v = 0;
  }
}

void SceneTrafficRelease(Guest& g, SceneTraffic* scene) {
  if (scene->body.address != 0) {
    ReleaseFirstSet(g, 6, scene->body.address);
  }
  SceneTrafficReset(g, scene);
}

// SceneTraffic::~SceneTraffic: no release here.
uint32_t SceneTrafficDestroy(Guest& g, SceneTraffic* scene) {
  scene->header.node.vtable = kSceneTrafficVtable;
  TrafficPointsDestroy(g, &scene->points);
  return DestroyBase(g, &scene->header);
}

uint32_t SceneTrafficConstruct(Guest& g, SceneTraffic* scene, uint32_t list) {
  ConstructBase(g, &scene->header, list, kSceneTrafficVtable);
  CarRecordSetW(scene->record);
  TrafficPointsConstruct(g, &scene->points);
  SceneTrafficReset(g, scene);
  return guest::AddressOf(scene);
}

// --- The wheels ---

// WheelPoints::ResetTire: the tire's words, its records named, its two points
// (0, 0, 0, 1), then the 288 bytes from +12 cleared.
void WheelPointsResetTire(Guest& g, TirePoints* tire) {
  tire->unknown_352[0] = 0.0f;
  tire->unknown_352[1] = 0.0f;
  tire->unknown_0[0] = 0;
  tire->unknown_0[1] = 0;
  tire->unknown_0[2] = 0;
  tire->unknown_300 = 1;
  ResetRecords(g, tire->records, 6, kTireNames);
  for (int i = 0; i < 6; i++) {
    tire->unknown_328[i] = 0.0f;
    tire->unknown_304[i] = -1;
  }
  for (Vector& point : tire->points) {
    point = {0.0f, 0.0f, 0.0f, 1.0f};
  }
  game::crt::FillMemory(guest::AddressOf(tire->sizes), 0u, uint32_t(sizeof(tire->sizes)));  // memset
}

// The rims' and the brakes' defaults.
template <typename Points>
void ResetRimOrBrakes(Guest& g, Points* points, int count, uint32_t names) {
  points->unknown_0 = 0;
  points->unknown_8 = 0;
  points->unknown_12 = 1;
  ResetRecords(g, points->records, count, names);
  for (Vector& point : points->points) {
    point = {0.0f, 0.0f, 0.0f, 1.0f};
  }
}
void WheelPointsResetRimA(Guest& g, RimPoints* rim) { ResetRimOrBrakes(g, rim, 7, kRimANames); }
void WheelPointsResetRimB(Guest& g, RimPoints* rim) { ResetRimOrBrakes(g, rim, 7, kRimBNames); }
void WheelPointsResetBrakes(Guest& g, BrakePoints* brakes) {
  ResetRimOrBrakes(g, brakes, 12, kBrakeNames);
}

// WheelPoints::Reset
void WheelPointsReset(Guest& g, WheelPoints* wheels) {
  WheelPointLinks& links = wheels->links;
  links.car_model = 0;
  links.traffic_record = 0;
  links.tire_positions = 0;
  links.record = 0;
  links.tires = 0;
  links.rims = 0;
  links.calipers = 0;
  for (TirePoints& tire : wheels->tires) {
    WheelPointsResetTire(g, &tire);
  }
  for (RimPoints& rim : wheels->rims_a) {
    WheelPointsResetRimA(g, &rim);
  }
  for (RimPoints& rim : wheels->rims_b) {
    WheelPointsResetRimB(g, &rim);
  }
  for (BrakePoints& brakes : wheels->brakes) {
    WheelPointsResetBrakes(g, &brakes);
  }
  wheels->tires[1].unknown_300 = 0;
  wheels->rims_a[1].unknown_12 = 0;
  wheels->rims_b[1].unknown_12 = 0;
  wheels->brakes[1].unknown_12 = 0;
}

// WheelPoints::InitTire, InitRimA, InitRimB and InitBrakes
uint32_t WheelPointsInitTire(Guest& g, TirePoints* tire) {
  ConstructRecords(g, tire->records);
  SetW(tire->points[0]);
  SetW(tire->points[1]);
  WheelPointsResetTire(g, tire);
  return guest::AddressOf(tire);
}
uint32_t WheelPointsInitRimA(Guest& g, RimPoints* rim) {
  ConstructRecords(g, rim->records);
  SetW(rim->points[0]);
  SetW(rim->points[1]);
  WheelPointsResetRimA(g, rim);
  return guest::AddressOf(rim);
}
uint32_t WheelPointsInitRimB(Guest& g, RimPoints* rim) {
  ConstructRecords(g, rim->records);
  SetW(rim->points[0]);
  SetW(rim->points[1]);
  WheelPointsResetRimB(g, rim);
  return guest::AddressOf(rim);
}
uint32_t WheelPointsInitBrakes(Guest& g, BrakePoints* brakes) {
  ConstructRecords(g, brakes->records);
  SetW(brakes->points[0]);
  SetW(brakes->points[1]);
  WheelPointsResetBrakes(g, brakes);
  return guest::AddressOf(brakes);
}

// WheelPoints::WheelPoints
uint32_t WheelPointsConstruct(Guest& g, WheelPoints* wheels) {
  for (TirePoints& tire : wheels->tires) {
    WheelPointsInitTire(g, &tire);
  }
  for (RimPoints& rim : wheels->rims_a) {
    WheelPointsInitRimA(g, &rim);
  }
  for (RimPoints& rim : wheels->rims_b) {
    WheelPointsInitRimB(g, &rim);
  }
  for (BrakePoints& brakes : wheels->brakes) {
    WheelPointsInitBrakes(g, &brakes);
  }
  return guest::AddressOf(wheels);
}

// WheelPoints::~WheelPoints
void WheelPointsDestroy(Guest& g, WheelPoints* wheels) {
  for (int i = 1; i >= 0; i--) {
    DestroyRecords(g, wheels->brakes[i].records);
  }
  for (int i = 1; i >= 0; i--) {
    DestroyRecords(g, wheels->rims_b[i].records);
  }
  for (int i = 1; i >= 0; i--) {
    DestroyRecords(g, wheels->rims_a[i].records);
  }
  for (int i = 1; i >= 0; i--) {
    DestroyRecords(g, wheels->tires[i].records);
  }
}

// SceneWheels::Reset
void SceneWheelsReset(Guest& g, SceneWheels* scene) {
  scene->car_model.address = 0;
  scene->wheels.address = 0;
  scene->finished = 0;
  scene->points_set = 0;
  scene->traffic_record = 0;
  scene->tire_positions = 0;
  ResetValue(scene->scene.address);
  WheelsRecordReset(scene->record);
  WheelPointsReset(g, &scene->points);
}

void SceneWheelsRelease(Guest& g, SceneWheels* scene) {
  if (scene->wheels.address != 0) {
    ReleaseFirstSet(g, 5, scene->wheels.address);
  }
  SceneWheelsReset(g, scene);
}

uint32_t SceneWheelsDestroy(Guest& g, SceneWheels* scene) {
  scene->header.node.vtable = kSceneWheelsVtable;
  SceneWheelsRelease(g, scene);
  WheelPointsDestroy(g, &scene->points);
  return DestroyBase(g, &scene->header);
}

uint32_t SceneWheelsConstruct(Guest& g, SceneWheels* scene, uint32_t list) {
  ConstructBase(g, &scene->header, list, kSceneWheelsVtable);
  Record12Reset(scene->record.unknown_44);
  Record12Reset(scene->record.unknown_56);
  WheelPointsConstruct(g, &scene->points);
  SceneWheelsReset(g, scene);
  return guest::AddressOf(scene);
}

// --- The car model (pool 0 of the second set) ---

void SceneCarModelRelease(Guest& g, SceneCarModel* car) {
  if (car->model.address != 0) {
    ReleaseFirstSet(g, 0, car->model.address);
  }
  CarRecordReset(car->record);
  car->model.address = 0;
  car->scene.address = 0;
}

uint32_t SceneCarModelDestroy(Guest& g, SceneCarModel* car) {
  car->header.node.vtable = kSceneCarModelVtable;
  SceneCarModelRelease(g, car);
  return DestroyBase(g, &car->header);
}

uint32_t SceneCarModelConstruct(Guest& g, SceneCarModel* car, uint32_t list) {
  ConstructBase(g, &car->header, list, kSceneCarModelVtable);
  CarRecordSetW(car->record);
  CarRecordReset(car->record);
  car->model.address = 0;
  car->scene.address = 0;
  return guest::AddressOf(car);
}

// --- The scene model ---

// SceneModelBlock::SceneModelBlock
void SceneModelBlockConstruct(SceneModelBlock* block) {
  for (Vector& point : block->points_16) {
    SetW(point);
  }
  for (Vector& point : block->points_80) {
    SetW(point);
  }
  for (Vector& point : block->points_336) {
    SetW(point);
  }
  for (Vector& point : block->points_656) {
    SetW(point);
  }
}

// SceneModelBlock::Reset: the pose back to identities, the gauges to their rests.
void SceneModelBlockReset(Guest& g, SceneModelBlock* block) {
  guest::StackFrame frame(g.ctx, 352);
  Matrix* first = At<Matrix>(frame.Local(80));
  Matrix* second = At<Matrix>(frame.Local(144));
  for (u32_be& v : block->unknown_0) {
    v = 0;
  }
  *first = Identity();
  renderer::Memcpy(g, guest::AddressOf(block->points_16), guest::AddressOf(first), 64u);  // memcpy
  block->unknown_592 = 0;
  for (int wheel = 0; wheel < 4; wheel++) {
    *first = Identity();
    renderer::Memcpy(g, guest::AddressOf(&block->points_336[4 * wheel]), guest::AddressOf(first),
                     64u);  // memcpy
    *second = Identity();
    renderer::Memcpy(g, guest::AddressOf(&block->points_80[4 * wheel]), guest::AddressOf(second),
                     64u);  // memcpy
    block->unknown_612[wheel] = 0.0f;
    block->unknown_596[wheel] = 2;
  }
  // The floats at 0x82002944, 0x820029E8 and 0x820021C8, then 0.
  block->unknown_628[0] = 0.3f;
  block->unknown_628[1] = 0.4f;
  block->unknown_628[2] = 0.2f;
  block->unknown_628[3] = 0.0f;
  for (Vector& point : block->points_656) {
    point = {0.0f, 0.0f, 0.0f, 0.0f};
  }
  block->unknown_688 = 0;
  for (guest::f32_be& v : block->unknown_692) {
    v = 0.0f;
  }
  block->unknown_724[0] = 0;
  block->unknown_724[1] = 0;
  block->unknown_724[2] = 1;
}

namespace {

// The pose block starts at the scene model's draw flags.
SceneModelBlock* PoseBlock(SceneModel* model) {
  return At<SceneModelBlock>(guest::AddressOf(&model->draw_flags));
}

// The scene model's parts and their flags cleared (all but the build countdown).
void ClearParts(SceneModel* model) {
  model->unknown_5024 = 0;
  model->release_pending = 0;
  model->second_wheels_added = 0;
  model->ready = 0;
  model->build_pending = 0;
  model->car_model.address = 0;
  model->car_model_ready = 0;
  model->decals_ready = 0;
  model->parts.address = 0;
  model->parts_ready = 0;
  model->interior.address = 0;
  model->interior_ready = 0;
  model->lights.address = 0;
  model->lights_ready = 0;
  model->cockpit.address = 0;
  model->cockpit_ready = 0;
  model->traffic.address = 0;
  model->traffic_ready = 0;
  model->wheels.address = 0;
  model->wheels_ready = 0;
  model->second_wheels.address = 0;
  model->unknown_5112 = 0;
}

}  // namespace

// SceneModel::Release: unless a build is still counting down, its parts go back to
// the car scene's pools (not a traffic car's car model); then it's reset.
void SceneModelRelease(Guest& g, SceneModel* model) {
  if (model->build_countdown == 0) {
    if (model->record.kind != SceneModel::kTraffic && model->car_model.address != 0) {
      ReleaseSecondSet(g, model->scene.address, 0, model->car_model.address);
    }
    const struct {
      uint32_t pool;
      const u32_be& object;
    } parts[] = {{1, model->parts.address},   {3, model->interior.address},
                 {4, model->lights.address},  {5, model->wheels.address},
                 {2, model->cockpit.address}, {6, model->traffic.address}};
    for (const auto& part : parts) {
      if (part.object != 0) {
        ReleaseSecondSet(g, model->scene.address, part.pool, part.object);
      }
    }
  }
  SceneModelRecordReset(model->record);
  SceneModelBlockReset(g, PoseBlock(model));
  ClearParts(model);
  model->build_countdown = 3;
  model->scene.address = *At<u32_be>(kResetValue);
}

// ScenePools::ReleaseB: a car scene's pool object back to its pool. One in
// use gets its kind's release first; then it's free (pools past the eight
// kinds are only marked free).
void ScenePoolsReleaseB(Guest& g, CarScene* scene, uint32_t pool, int32_t index) {
  PoolNodeList* list = guest::Element<PoolNodeList>(guest::AddressOf(scene->pools), pool);
  const uint32_t object = guest::AddressOf(ListAt(list, index));
  ScenePoolObjectHeader* header = At<ScenePoolObjectHeader>(object);
  if (header->state != ScenePoolObjectHeader::kInUse) {
    return;
  }
  switch (pool) {
    case 0:
      SceneCarModelRelease(g, At<SceneCarModel>(object));
      break;
    case 1:
      ScenePartsRelease(g, At<SceneParts>(object));
      break;
    case 2:
      SceneCockpitRelease(g, At<SceneCockpit>(object));
      break;
    case 3:
      SceneInteriorRelease(g, At<SceneInterior>(object));
      break;
    case 4:
      SceneLightsRelease(g, At<SceneLights>(object));
      break;
    case 5:
      SceneWheelsRelease(g, At<SceneWheels>(object));
      break;
    case 6:
      SceneTrafficRelease(g, At<SceneTraffic>(object));
      break;
    case 7:
      SceneModelRelease(g, At<SceneModel>(object));
      break;
    default:
      break;
  }
  header->state = 0;
}

// SceneModel::SceneModel (its vtable PoolNode's).
uint32_t SceneModelConstruct(Guest& g, SceneModel* model, uint32_t list) {
  ConstructBase(g, At<ScenePoolObjectHeader>(guest::AddressOf(model)), list, kPoolNodeVtable);
  SceneModelRecordInit(model->record);
  SceneModelBlockConstruct(PoseBlock(model));
  SceneModelRecordReset(model->record);
  SceneModelBlockReset(g, PoseBlock(model));
  ClearParts(model);
  model->build_countdown = 0;
  model->scene.address = *At<u32_be>(kResetValue);
  return guest::AddressOf(model);
}

}  // namespace game

// --- Adapters ---

using namespace game;

// Point records: r3 the record.
extern "C" GUEST_FUNC(sub_820CE7C8) {  // PointRecord::Clear (r3 left as memcpy left it)
  SBX_SECOND_SET_FALLBACK(sub_820CE7C8)
  PointRecordClear(g, At<PointRecord>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820D0030) {  // PointRecord::PointRecord
  SBX_SECOND_SET_FALLBACK(sub_820D0030)
  ctx.r3.u64 = PointRecordConstruct(g, At<PointRecord>(ctx.r3.u32));
}

// PointRecord::SetNode and SetShape: r4 the name.
extern "C" GUEST_FUNC(sub_820CE698) {
  SBX_SECOND_SET_FALLBACK(sub_820CE698)
  PointRecordSetNode(At<PointRecord>(ctx.r3.u32), At<char>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_820CE6C0) {
  SBX_SECOND_SET_FALLBACK(sub_820CE6C0)
  PointRecordSetShape(At<PointRecord>(ctx.r3.u32), At<char>(ctx.r4.u32));
}

// ModelPoint::FindShape: r4 the part model. Returns whether it found one.
extern "C" GUEST_FUNC(sub_820CE8F0) {
  SBX_SECOND_SET_FALLBACK(sub_820CE8F0)
  ctx.r3.u64 = ModelPointFindShape(g, At<PointRecord>(ctx.r3.u32), ctx.r4.u32) ? 1 : 0;
}

// Adapters that return nothing: r3 the group or object, r4 a model or the models.
#define SBX_SECOND_SET_GROUP(name, call) \
  extern "C" GUEST_FUNC(name) {          \
    SBX_SECOND_SET_FALLBACK(name)        \
    call;                                \
  }

// Constructors that return r3.
#define SBX_SECOND_SET_INIT(name, call) \
  extern "C" GUEST_FUNC(name) {         \
    SBX_SECOND_SET_FALLBACK(name)       \
    ctx.r3.u64 = call;                  \
  }

// Scene objects: destructor, deleting destructor (r4 the flags), constructor (r4 the
// pool's list), release.
#define SBX_SECOND_SET_OBJECT(Type, destroy, deleting, construct, release) \
  extern "C" GUEST_FUNC(destroy) {                                       \
    SBX_SECOND_SET_FALLBACK(destroy)                                     \
    ctx.r3.u64 = Type##Destroy(g, At<Type>(ctx.r3.u32));                 \
  }                                                                      \
  extern "C" GUEST_FUNC(deleting) {                                      \
    SBX_SECOND_SET_FALLBACK(deleting)                                    \
    Type* object = At<Type>(ctx.r3.u32);                                 \
    const uint32_t flags = ctx.r4.u32;                                   \
    Type##Destroy(g, object);                                            \
    FreeIf(g, object, flags);                                            \
    ctx.r3.u64 = guest::AddressOf(object);                               \
  }                                                                      \
  extern "C" GUEST_FUNC(construct) {                                     \
    SBX_SECOND_SET_FALLBACK(construct)                                   \
    ctx.r3.u64 = Type##Construct(g, At<Type>(ctx.r3.u32), ctx.r4.u32);   \
  }                                                                      \
  extern "C" GUEST_FUNC(release) {                                       \
    SBX_SECOND_SET_FALLBACK(release)                                     \
    Type##Release(g, At<Type>(ctx.r3.u32));                              \
  }

#define R3(Type) At<Type>(ctx.r3.u32)
#define R3_IN(Owner, offset) OwnerOf<Owner>(ctx.r3.u32, offset)
#define R4_MODELS At<u32_be>(ctx.r4.u32)

// The cockpit
SBX_SECOND_SET_GROUP(sub_820DB4E8, CockpitPointsResetFenders(g, R3(PointRecord)))
SBX_SECOND_SET_GROUP(sub_820DB5A0, CockpitPointsResetCabin(g, R3(PointRecord)))
SBX_SECOND_SET_GROUP(sub_820DB658, CockpitPointsResetDoors(g, R3(PointRecord)))
SBX_SECOND_SET_GROUP(sub_820DB710, CockpitPointsResetHeadlights(g, R3(PointRecord)))
SBX_SECOND_SET_GROUP(sub_820DB880,
                     CockpitPointsReset(g, R3_IN(SceneCockpit, offsetof(SceneCockpit, points))))
SBX_SECOND_SET_GROUP(sub_820DB778, CockpitPointsFindHeadlights(g, R3(PointRecord), ctx.r4.u32))
SBX_SECOND_SET_GROUP(sub_820DB8F8, CockpitPointsFind(g, R3(CockpitPoints), R4_MODELS))
SBX_SECOND_SET_INIT(sub_820DBD18, CockpitPointsInitBonnet(g, R3(PointRecord)))
SBX_SECOND_SET_INIT(sub_820DBD60, CockpitPointsInitMirror(g, R3(PointRecord)))
SBX_SECOND_SET_INIT(sub_820DBE00, CockpitPointsConstruct(g, R3(CockpitPoints)))
SBX_SECOND_SET_GROUP(sub_820DBEC8, CockpitPointsDestroy(g, R3(CockpitPoints)))
SBX_SECOND_SET_GROUP(sub_820DBA90, SceneCockpitReset(g, R3(SceneCockpit)))
SBX_SECOND_SET_OBJECT(SceneCockpit, sub_820DBF68, sub_820DC0B8, sub_820DC058, sub_820DBBF8)

// The lights
SBX_SECOND_SET_GROUP(sub_820DC3B8, LightPointsResetFront(g, R3(PointGroup<18>)))
SBX_SECOND_SET_GROUP(sub_820DC410, LightPointsResetSides(g, R3(PointGroup<18>)))
SBX_SECOND_SET_GROUP(sub_820DC4C0, LightPointsResetRear(g, R3(PointGroup<18>)))
SBX_SECOND_SET_INIT(sub_820DD970, LightPointsConstruct(g, R3(LightPoints)))
SBX_SECOND_SET_GROUP(sub_820DDA08, LightPointsDestroy(g, R3(LightPoints)))
SBX_SECOND_SET_GROUP(sub_820DC518, LightPointsReset(g, R3(LightPoints)))
SBX_SECOND_SET_GROUP(sub_820DC468, LightPointsFindGroup(g, R3(PointGroup<18>), ctx.r4.u32))
SBX_SECOND_SET_GROUP(sub_820DC570, LightPointsFind(g, R3(LightPoints), ctx.r4.u32))
SBX_SECOND_SET_GROUP(sub_820DC6B0, SceneLightsReset(g, R3(SceneLights)))
SBX_SECOND_SET_OBJECT(SceneLights, sub_820DDA78, sub_820DDD08, sub_820DDCA8, sub_820DC798)

// The car body's parts (r3 the group, at its place in the scene parts)
constexpr size_t kPartsPoints = offsetof(SceneParts, points);
SBX_SECOND_SET_GROUP(sub_820DDD58, PartsPointsResetFrontBumper(g, R3(PartsPoints)))
SBX_SECOND_SET_GROUP(sub_820DDFF8, PartsPointsResetRearBumper(
                                       g, R3_IN(PartsPoints, offsetof(PartsPoints, rear_bumper))))
SBX_SECOND_SET_GROUP(sub_820DE260, PartsPointsResetRearSpoiler(g, R3(PointRecord)))
SBX_SECOND_SET_GROUP(sub_820DE310, PartsPointsResetBonnet(g, R3(PointRecord)))
SBX_SECOND_SET_GROUP(sub_820DE3C8, PartsPointsResetLeftDoor(g, R3(DoorPoints)))
SBX_SECOND_SET_GROUP(sub_820DE638, PartsPointsResetRightDoor(g, R3(DoorPoints)))
SBX_SECOND_SET_GROUP(sub_820DE798, PartsPointsResetDoors(g, R3(PointRecord)))
SBX_SECOND_SET_GROUP(sub_820DF2E8, PartsPointsResetHeadlights(g, R3(HeadlightPoints)))
SBX_SECOND_SET_GROUP(sub_820DE9B8, PartsPointsResetTailLights(g, R3(PointRecord)))
SBX_SECOND_SET_GROUP(sub_820DEA98, PartsPointsResetFenders(g, R3(PointRecord)))
SBX_SECOND_SET_GROUP(sub_820DEC50, PartsPointsResetCabin(g, R3(PointRecord)))
SBX_SECOND_SET_GROUP(sub_820DEDE8, PartsPointsResetEngine(g, R3(PointRecord)))
SBX_SECOND_SET_GROUP(sub_820DEE88, PartsPointsResetMufflers(g, R3(MufflerPoints)))
SBX_SECOND_SET_GROUP(sub_820DEEF0, PartsPointsResetShadows(
                                       g, R3_IN(SceneParts, kPartsPoints + offsetof(PartsPoints, shadows))))
SBX_SECOND_SET_INIT(sub_820DF0D0, InitRecord(g, R3(PointRecord), kCoolerName))
SBX_SECOND_SET_INIT(sub_820DF118, InitRecord(g, R3(PointRecord), kSideSkirtsName))
SBX_SECOND_SET_INIT(sub_820DF210, InitRecord(g, R3(PointRecord), kLeftMirrorName))
SBX_SECOND_SET_INIT(sub_820DF258, InitRecord(g, R3(PointRecord), kRightMirrorName))
SBX_SECOND_SET_INIT(sub_820DF2A0, InitRecord(g, R3(PointRecord), kMirrorName))
SBX_SECOND_SET_INIT(sub_820DF160, PartsPointsInitLeftDoor(g, R3(DoorPoints)))
SBX_SECOND_SET_INIT(sub_820DF1B8, PartsPointsInitRightDoor(g, R3(DoorPoints)))
SBX_SECOND_SET_INIT(sub_820E0F48, PartsPointsInitHeadlights(g, R3(HeadlightPoints)))
SBX_SECOND_SET_INIT(sub_820DFBB8, PartsPointsInitMufflers(g, R3(MufflerPoints)))
SBX_SECOND_SET_INIT(sub_820E25D8, PartsPointsConstruct(g, R3_IN(SceneParts, kPartsPoints)))
SBX_SECOND_SET_GROUP(sub_820E27D8, PartsPointsDestroy(g, R3(PartsPoints)))
SBX_SECOND_SET_GROUP(sub_820DFC98, PartsPointsReset(g, R3_IN(SceneParts, kPartsPoints)))
SBX_SECOND_SET_GROUP(sub_820DDDB8, PartsPointsFindFrontBumper(g, R3(PartsPoints), ctx.r4.u32))
SBX_SECOND_SET_GROUP(sub_820DE058, PartsPointsFindRearBumper(
                                       g, R3_IN(PartsPoints, offsetof(PartsPoints, rear_bumper)),
                                       ctx.r4.u32))
SBX_SECOND_SET_GROUP(sub_820DE2B0, PartsPointsFindRearSpoiler(g, R3(PointRecord), ctx.r4.u32))
SBX_SECOND_SET_GROUP(sub_820DE378, PartsPointsFindBonnet(g, R3(PointRecord), ctx.r4.u32))
SBX_SECOND_SET_GROUP(sub_820DE430, PartsPointsFindLeftDoor(g, R3(PointRecord), ctx.r4.u32))
SBX_SECOND_SET_GROUP(sub_820DE6C8, PartsPointsFindRightDoor(g, R3(PointRecord), ctx.r4.u32))
SBX_SECOND_SET_GROUP(sub_820DE7E8, PartsPointsFindDoors(g, R3(PointRecord), ctx.r4.u32))
SBX_SECOND_SET_GROUP(sub_820DEA20, PartsPointsFindTailLights(g, R3(PointRecord), ctx.r4.u32))
SBX_SECOND_SET_GROUP(sub_820DEAE8, PartsPointsFindFenders(g, R3(PointRecord), ctx.r4.u32))
SBX_SECOND_SET_GROUP(sub_820DECA0, PartsPointsFindCabin(g, R3(PointRecord), ctx.r4.u32))
SBX_SECOND_SET_GROUP(sub_820DF398, PartsPointsFindHeadlights(
                                       g, R3_IN(PartsPoints, offsetof(PartsPoints, headlights)),
                                       ctx.r4.u32))
SBX_SECOND_SET_GROUP(sub_820DFC28, PartsPointsFindMufflers(g, R3(MufflerPoints), ctx.r4.u32))
SBX_SECOND_SET_GROUP(sub_820DFE00,
                     PartsPointsFind(g, R3_IN(SceneParts, kPartsPoints), R4_MODELS))
SBX_SECOND_SET_GROUP(sub_820E00B8, ScenePartsReset(g, R3(SceneParts)))
SBX_SECOND_SET_OBJECT(SceneParts, sub_820E29D8, sub_820E2B40, sub_820E2AE0, sub_820E0138)

// The interior
constexpr size_t kInteriorPoints = offsetof(SceneInterior, points);
SBX_SECOND_SET_GROUP(sub_820E2B90, InteriorPointsResetDials(g, R3(PointGroup<12>)))
SBX_SECOND_SET_GROUP(sub_820E2DC8, InteriorPointsResetMeters(
                                       g, R3_IN(InteriorPoints, offsetof(InteriorPoints, meters))))
SBX_SECOND_SET_GROUP(sub_820E2FB8, InteriorPointsResetSteering(g, R3(PointGroup<4>)))
SBX_SECOND_SET_GROUP(sub_820E3008, InteriorPointsResetSeats(g, R3(PointGroup<4>)))
SBX_SECOND_SET_GROUP(sub_820E30C0, InteriorPointsResetRollCage(g, R3(PointGroup<4>)))
SBX_SECOND_SET_INIT(sub_820E3578, InteriorPointsInitBody(g, R3(PointRecord)))
SBX_SECOND_SET_INIT(sub_820E4BC8, InteriorPointsConstruct(g, R3(InteriorPoints)))
SBX_SECOND_SET_GROUP(sub_820E4CB0, InteriorPointsDestroy(g, R3(InteriorPoints)))
SBX_SECOND_SET_GROUP(sub_820E31A0, InteriorPointsReset(g, R3_IN(SceneInterior, kInteriorPoints)))
SBX_SECOND_SET_GROUP(sub_820E2C88, InteriorPointsFindDials(g, R3(PointGroup<12>), ctx.r4.u32))
SBX_SECOND_SET_GROUP(sub_820E2E60, InteriorPointsFindMeters(g, R3(PointGroup<22>), ctx.r4.u32))
SBX_SECOND_SET_GROUP(sub_820E3070, InteriorPointsFindSeats(g, R3(PointGroup<4>), ctx.r4.u32))
SBX_SECOND_SET_GROUP(sub_820E3228,
                     InteriorPointsFind(g, R3_IN(SceneInterior, kInteriorPoints), R4_MODELS))
SBX_SECOND_SET_GROUP(sub_820E3310, SceneInteriorReset(g, R3(SceneInterior)))
SBX_SECOND_SET_OBJECT(SceneInterior, sub_820E4D68, sub_820E4F90, sub_820E4F30, sub_820E3458)

// The traffic cars
SBX_SECOND_SET_GROUP(sub_820E50D8, TrafficPointsResetBody(g, R3(PointRecord)))
SBX_SECOND_SET_GROUP(sub_820E52C0, TrafficPointsResetHeadlights(g, R3(PointRecord)))
SBX_SECOND_SET_GROUP(sub_820E5390, TrafficPointsResetTailLights(g, R3(PointRecord)))
SBX_SECOND_SET_INIT(sub_820E64D8, TrafficPointsConstruct(g, R3(TrafficPoints)))
SBX_SECOND_SET_GROUP(sub_820E6570, TrafficPointsDestroy(g, R3(TrafficPoints)))
SBX_SECOND_SET_GROUP(sub_820E5470, TrafficPointsReset(g, R3(TrafficPoints)))
SBX_SECOND_SET_GROUP(sub_820E5128, TrafficPointsFindBody(g, R3(PointRecord), ctx.r4.u32,
                                                         ctx.r5.u32, ctx.r6.u32, ctx.r7.u32))
SBX_SECOND_SET_GROUP(sub_820E5328, TrafficPointsFindHeadlights(g, R3(PointRecord), ctx.r4.u32))
SBX_SECOND_SET_GROUP(sub_820E53F8, TrafficPointsFindTailLights(g, R3(PointRecord), ctx.r4.u32))
SBX_SECOND_SET_GROUP(sub_820E54B8, TrafficPointsFind(g, R3(TrafficPoints), R4_MODELS))
SBX_SECOND_SET_GROUP(sub_820E5520, SceneTrafficReset(g, R3(SceneTraffic)))
SBX_SECOND_SET_OBJECT(SceneTraffic, sub_820E65E0, sub_820E6AC8, sub_820E6A60, sub_820E5608)

// The wheels
SBX_SECOND_SET_GROUP(sub_820E70A0, WheelPointsResetTire(g, R3(TirePoints)))
SBX_SECOND_SET_GROUP(sub_820E7500, WheelPointsResetRimA(g, R3(RimPoints)))
SBX_SECOND_SET_GROUP(sub_820E77F0, WheelPointsResetRimB(g, R3(RimPoints)))
SBX_SECOND_SET_GROUP(sub_820E7B78, WheelPointsResetBrakes(g, R3(BrakePoints)))
SBX_SECOND_SET_INIT(sub_820E8668, WheelPointsInitTire(g, R3(TirePoints)))
SBX_SECOND_SET_INIT(sub_820E95A8, WheelPointsInitRimA(g, R3(RimPoints)))
SBX_SECOND_SET_INIT(sub_820EA4D8, WheelPointsInitRimB(g, R3(RimPoints)))
SBX_SECOND_SET_INIT(sub_820EAF18, WheelPointsInitBrakes(g, R3(BrakePoints)))
SBX_SECOND_SET_INIT(sub_820EC880, WheelPointsConstruct(g, R3(WheelPoints)))
SBX_SECOND_SET_GROUP(sub_820EC8F0, WheelPointsDestroy(g, R3(WheelPoints)))
SBX_SECOND_SET_GROUP(sub_820E81B0, WheelPointsReset(g, R3(WheelPoints)))
SBX_SECOND_SET_GROUP(sub_820E8490, SceneWheelsReset(g, R3(SceneWheels)))
SBX_SECOND_SET_OBJECT(SceneWheels, sub_820ECA08, sub_820ECAF0, sub_820ECA78, sub_820E8598)

// The car model and the scene model
SBX_SECOND_SET_OBJECT(SceneCarModel, sub_820DB390, sub_820DB438, sub_820DB3E0, sub_820DB330)
SBX_SECOND_SET_GROUP(sub_820D9DD0, SceneModelBlockConstruct(R3(SceneModelBlock)))
SBX_SECOND_SET_GROUP(sub_820D9C18, SceneModelBlockReset(g, R3(SceneModelBlock)))
SBX_SECOND_SET_GROUP(sub_820DA298, SceneModelRelease(g, R3(SceneModel)))

// ScenePools::ReleaseB: r3 the car scene, r4 the pool, r5 the object's index.
SBX_SECOND_SET_GROUP(sub_820C5A40, ScenePoolsReleaseB(g, R3(CarScene), ctx.r4.u32, ctx.r5.s32))
SBX_SECOND_SET_INIT(sub_820DAFF8, SceneModelConstruct(g, R3(SceneModel), ctx.r4.u32))

// Morph::Run: r4 the morph, r5 and r6 its inputs.
extern "C" GUEST_FUNC(sub_8257A610) {
  SBX_SECOND_SET_FALLBACK(sub_8257A610)
  Morph* morph = At<Morph>(ctx.r4.u32);
  morph->input_a = ctx.r5.u32;
  morph->input_b = ctx.r6.u32;
  game::MorphBlend(g, morph);
}

// A model's mesh's streams: r3 the model, r4 the mesh's index.
extern "C" GUEST_FUNC(sub_8257A360) {  // Model::StreamData
  SBX_SECOND_SET_FALLBACK(sub_8257A360)
  ctx.r3.u64 = uint32_t(At<Model>(ctx.r3.u32)->MeshAt(ctx.r4.u32)->stream_data);
}

extern "C" GUEST_FUNC(sub_8257A378) {  // Model::StreamSize
  SBX_SECOND_SET_FALLBACK(sub_8257A378)
  ctx.r3.u64 = uint32_t(At<Model>(ctx.r3.u32)->MeshAt(ctx.r4.u32)->stream_size);
}

extern "C" GUEST_FUNC(sub_8257A390) {  // Model::StreamData2
  SBX_SECOND_SET_FALLBACK(sub_8257A390)
  ctx.r3.u64 = uint32_t(At<Model>(ctx.r3.u32)->MeshAt(ctx.r4.u32)->stream2_data);
}

extern "C" GUEST_FUNC(sub_8257A3A8) {  // Model::StreamSize2
  SBX_SECOND_SET_FALLBACK(sub_8257A3A8)
  ctx.r3.u64 = uint32_t(At<Model>(ctx.r3.u32)->MeshAt(ctx.r4.u32)->stream2_size);
}
