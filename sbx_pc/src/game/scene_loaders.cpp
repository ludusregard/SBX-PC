// Scene loaders: the first pool set's objects and their loads (construct, destroy, reset,
// release), load checks, walks over arrived parts, and XPR records by name.
//
// Several functions build stack frames with the originals' sizes and layouts for their
// guest callees.

#include "base/settings.h"
#include "game/car_registry.h"
#include "game/c_runtime.h"
#include "game/matrix_math.h"
#include "game/material_passes.h"
#include "game/memory.h"
#include "game/model.h"
#include "game/scene_loads.h"

#include "game/accessories.h"
#include "game/car_models.h"
#include "game/data_file.h"
#include "game/model_animation.h"
#include "game/scene_models.h"
#include "game/scene_points.h"
#include "game/table_refs.h"
#include "game/vehicle.h"
#include "base/log.h"
#include "hooks/texture_library.h"
#include "renderer/buffers.h"


#include <cstring>
#include <iterator>
#include <mutex>
#include <string>
#include <unordered_set>
#include <format>

SBX_SETTING_BOOL(log_scene_loaders, false, "Logging", "Debugging",
                 "Each distinct scene loader call.");

namespace {
using game::FindPointByNode;

using game::Accessories;
using game::AccessoryEntry;
using game::CarBodyLoads;
using game::CarModel;
using game::CarModelLoads;
using game::CarParts;
using game::CarPartsLoads;
using game::CarSceneRecord;
using game::CockpitLoads;
using game::CockpitObject;
using game::DeferredRelease;
using game::InteriorObject;
using game::LoadSlot;
using game::Matrix;
using game::PartModel;
using game::PartPaint;
using game::Pool4Object;
using game::PoolNode;
using game::PoolNodeList;
using game::ScenePoolObjectHeader;
using game::ScenePoolSet;
using game::TexturePair;
using game::TrafficCarObject;
using game::TrafficLoads;
using game::Vector;
using game::Wheels;
using game::WheelsLoads;
using game::XPR;
using game::XPRList;
using guest::At;
using guest::Guest;


// --log_scene_loaders: each distinct call, native or not, with r3-r6, the returned r3 and a
// hash of the 4 KB at r3. Diff a native and a recompiled log to find mismatches.
class CallLog {
 public:
  CallLog(PPCContext& ctx, uint8_t* base, const char* name)
      : ctx_(ctx), base_(base), name_(name), r3_(ctx.r3.u32), r4_(ctx.r4.u32),
        r5_(ctx.r5.u32), r6_(ctx.r6.u32), on_(SBX_GET(log_scene_loaders)) {
    depth_++;
  }
  ~CallLog() {
    depth_--;
    if (!on_) {
      return;
    }
    uint64_t hash = 0xCBF29CE484222325ull;
    if (r3_ >= 0x10000 && r3_ < 0xFFFF0000u - 4096) {
      for (uint32_t i = 0; i < 4096; i++) {
        hash = (hash ^ base_[r3_ + i]) * 0x100000001B3ull;
      }
    }
    std::string line = std::format("{} {} r3={:08X} r4={:08X} r5={:08X} r6={:08X} -> {:08X} {:016X}",
                                   depth_, name_, r3_, r4_, r5_, r6_, ctx_.r3.u32, hash);
    static std::mutex mutex;
    static std::unordered_set<std::string> seen;
    std::lock_guard lock(mutex);
    if (seen.size() < 200000 && seen.insert(line).second) {
      SBX_LOG_INFO("scene_loaders: {}", line);
    }
  }

 private:
  static inline thread_local int depth_ = 0;
  PPCContext& ctx_;
  uint8_t* base_;
  const char* name_;
  uint32_t r3_, r4_, r5_, r6_;
  bool on_;
};

// Copied into the wheels and pool 4 objects when they're reset.
constexpr uint32_t kResetValue = 0x826B2B20;
// Same word: the first pool set, made by ScenePools::MakeA.
constexpr uint32_t kFirstSet = 0x826B2B20;

// kPoolObjectVtable is set before a node is destroyed.
constexpr uint32_t kPoolNodeVtable = 0x82069A90;
constexpr uint32_t kPoolObjectVtable = 0x82004F70;
constexpr uint32_t kCarModelVtable = 0x82004F74;
constexpr uint32_t kCockpitVtable = 0x82005000;
constexpr uint32_t kPool4ObjectVtable = 0x82005044;
constexpr uint32_t kCarPartsVtable = 0x82005074;
constexpr uint32_t kInteriorVtable = 0x8200507C;
constexpr uint32_t kTrafficCarVtable = 0x82005094;
constexpr uint32_t kWheelsVtable = 0x820050E0;

constexpr uint32_t kMemCommit = 0x1000;
constexpr uint32_t kPageReadWrite = 4;

constexpr uint32_t kArrived = LoadSlot::kArrived;

void ConstructSkeleton(Guest& g, uint8_t* skeleton) {
  game::SkeletonConstruct(g, reinterpret_cast<game::Skeleton*>(skeleton));
}
void DestroySkeleton(Guest& g, uint8_t* skeleton) {
  game::SkeletonDestruct(g, reinterpret_cast<game::Skeleton*>(skeleton));
}
void ConstructXPR(Guest& g, XPR* xpr) { game::XprConstruct(xpr); }
void DestroyXPR(Guest& g, XPR* xpr) { game::XprFree(g, xpr); }
void ConstructList(Guest& g, XPRList* list) { game::XprListConstruct(g, list, -1); }  // Reserved size: 64.
void DestroyList(Guest& g, XPRList* list) { game::XprListDestruct(g, list); }
void ConstructPart(Guest& g, PartModel* part) { (game::PartModelConstruct(g, part)); }
void DestroyPart(Guest& g, PartModel* part) { game::PartModelDestruct(g, part); }
void ReleaseModel(Guest& g, PartModel* part) { game::ModelRelease(g, &part->model); }
void ClearPart(Guest& g, PartModel* part) { game::ClearPartModel(part); }      // PartModel::Clear
void ResetSlot(LoadSlot* slot) { game::LoadSlotReset(slot); }
void FreeSlot(Guest& g, LoadSlot* slot) { game::LoadSlotReleaseBuffer(g, slot); }

void XprRelease(Guest& g, XPR* xpr) { game::XprFree(g, xpr); }
void FreeNodeValues(Guest& g, uint8_t* skeleton) {
  game::SkeletonFreeNodeValues(g, reinterpret_cast<game::Skeleton*>(skeleton));
}
// Texture provider reset (vtable slot 2).
void ResetProvider(Guest& g, XPRList* list) { g.CallVirtual(list, game::XPRList::kResetSlot); }
void OperatorDelete(Guest& g, uint32_t object) { game::memory::OperatorDelete(g, object); }
uint32_t AllocPages(Guest& g, uint32_t size) {
  return game::memory::AllocateVirtual(g, 0u, size, kMemCommit, kPageReadWrite);  // VirtualAlloc
}
uint32_t FirstSetWord() { return *At<guest::u32_be>(kFirstSet); }

void ReleasePart(Guest& g, LoadSlot* slot, PartModel* part) {
  ResetSlot(slot);
  ReleaseModel(g, part);
  ClearPart(g, part);
}

template <size_t N>
void ConstructParts(Guest& g, PartModel (&parts)[N]) {
  for (PartModel& part : parts) {
    ConstructPart(g, &part);
  }
}

template <size_t N>
void DestroyParts(Guest& g, PartModel (&parts)[N]) {
  for (int i = int(N) - 1; i >= 0; i--) {
    DestroyPart(g, &parts[i]);
  }
}

void ConstructModelParts(Guest& g, uint8_t* skeleton, XPR (&xprs)[2], XPRList (&lists)[2]) {
  ConstructSkeleton(g, skeleton);
  ConstructXPR(g, &xprs[0]);
  ConstructXPR(g, &xprs[1]);
  ConstructList(g, &lists[0]);
  ConstructList(g, &lists[1]);
}

void DestroyModelParts(Guest& g, uint8_t* skeleton, XPR (&xprs)[2], XPRList (&lists)[2]) {
  DestroyList(g, &lists[1]);
  DestroyList(g, &lists[0]);
  DestroyXPR(g, &xprs[1]);
  DestroyXPR(g, &xprs[0]);
  DestroySkeleton(g, skeleton);
}

}  // namespace

#define SBX_SCENE_LOADERS_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                 \
  CallLog call_log(ctx, base, #name);    \
  Guest g(ctx, base);

// --- Load constructors and destructors ---

namespace {

// CarModelLoads::CarModelLoads
void ConstructCarModelLoads(Guest& g, CarModelLoads* loads) {
  ConstructModelParts(g, loads->skeleton, loads->xprs, loads->texture_providers);
}

// CarModelLoads::~CarModelLoads
void DestroyCarModelLoads(Guest& g, CarModelLoads* loads) {
  DestroyModelParts(g, loads->skeleton, loads->xprs, loads->texture_providers);
}

void ConstructCockpitLoads(Guest& g, CockpitLoads* loads) {
  ConstructCarModelLoads(g, &loads->model);
  ConstructParts(g, loads->parts);
}

void DestroyCockpitLoads(Guest& g, CockpitLoads* loads) {
  DestroyParts(g, loads->parts);
  DestroyCarModelLoads(g, &loads->model);
}

void ConstructTrafficLoads(Guest& g, TrafficLoads* loads) {
  ConstructModelParts(g, loads->skeleton, loads->xprs, loads->lists);
  ConstructParts(g, loads->parts);
}

void DestroyTrafficLoads(Guest& g, TrafficLoads* loads) {
  DestroyParts(g, loads->parts);
  DestroyModelParts(g, loads->skeleton, loads->xprs, loads->lists);
}

void ConstructWheelsLoads(Guest& g, WheelsLoads* loads) {
  ConstructParts(g, loads->parts_48);
  ConstructParts(g, loads->parts_1024);
  ConstructXPR(g, &loads->xprs[0]);
  ConstructXPR(g, &loads->xprs[1]);
  ConstructList(g, &loads->lists[0]);
  ConstructList(g, &loads->lists[1]);
  ConstructParts(g, loads->parts_2144);
}

void DestroyWheelsLoads(Guest& g, WheelsLoads* loads) {
  DestroyParts(g, loads->parts_2144);
  DestroyList(g, &loads->lists[1]);
  DestroyList(g, &loads->lists[0]);
  DestroyXPR(g, &loads->xprs[1]);
  DestroyXPR(g, &loads->xprs[0]);
  DestroyParts(g, loads->parts_1024);
  DestroyParts(g, loads->parts_48);
}

void ConstructCarPartsLoads(Guest& g, CarPartsLoads* loads) {
  ConstructParts(g, loads->parts);
  for (Vector& point : loads->points) {
    point.w = 1.0f;
  }
}

void DestroyCarPartsLoads(Guest& g, CarPartsLoads* loads) { DestroyParts(g, loads->parts); }

// --- Load resets and releases ---

// CarParts::Release
void ReleaseCarParts(Guest& g, CarParts* parts) {
  CarPartsLoads& loads = parts->loads;
  for (int i = 0; i < CarPartsLoads::kParts; i++) {
    FreeSlot(g, &loads.slots[i]);
    ReleaseModel(g, &loads.parts[i]);
    ClearPart(g, &loads.parts[i]);
  }
}

void ResetWheelsLoads(Guest& g, WheelsLoads* loads);

// Wheels::Reset
void ResetWheels(Guest& g, Wheels* wheels) {
  wheels->head.car_model = nullptr;
  wheels->first_set.address = *At<guest::u32_be>(kResetValue);
  game::WheelsRecordReset(wheels->record);
  ResetWheelsLoads(g, &wheels->loads);
}

// Wheels::Release
void ReleaseWheels(Guest& g, Wheels* wheels) {
  WheelsLoads& loads = wheels->loads;
  for (int i = 0; i < 2; i++) {
    FreeSlot(g, &loads.slots_0[i]);
    FreeSlot(g, &loads.slots_976[i]);
    FreeSlot(g, &loads.slots_1952[i]);
    FreeSlot(g, &loads.slots_2088[i]);
  }
  ResetWheels(g, wheels);
}

// Pool4Object::Reset
void ResetPool4Object(Guest& g, Pool4Object* object) {
  object->head.car_model = nullptr;
  game::Pool4RecordReset(object->record);
  ResetSlot(&object->slot);
  ReleaseModel(g, &object->model);
  ClearPart(g, &object->model);
  object->first_set.address = *At<guest::u32_be>(kResetValue);
}

// Pool4Object::Release
void ReleasePool4Object(Guest& g, Pool4Object* object) {
  FreeSlot(g, &object->slot);
  ReleaseModel(g, &object->model);
  ResetPool4Object(g, object);
}

// XPR::Count: the record count, or 0 without records.
uint32_t XprCount(const XPR* xpr) { return xpr->records == 0 ? 0 : uint32_t(xpr->record_count); }

}  // namespace

namespace game {

// Pool4Object::SetRecord
void Pool4ObjectSetRecord(Guest& g, Pool4Object* object, uint32_t record) {
  renderer::Memcpy(g, guest::AddressOf(&object->record), record, uint32_t(sizeof(Pool4Record)));  // memcpy
}

// CarModel::IsLoaded
bool CarModelIsLoaded(const CarModel* model) {
  for (const LoadSlot& slot : model->loads.model.body_slots) {
    if (slot.state == LoadSlot::kLoading) {
      return false;
    }
  }
  return model->loads.model.node_slot.state != LoadSlot::kLoading;
}

// Pool4Object::IsLoaded
bool Pool4ObjectIsLoaded(const Pool4Object* object) {
  return object->slot.state != LoadSlot::kLoading;
}

}  // namespace game

// CarModelLoads::CarModelLoads: r3 the loads. Returns them.
extern "C" GUEST_FUNC(sub_820D3A80) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D3A80)
  CarModelLoads* loads = At<CarModelLoads>(ctx.r3.u32);
  ConstructCarModelLoads(g, loads);
  ctx.r3.u64 = guest::AddressOf(loads);
}

// CarModelLoads::~CarModelLoads: r3 the loads.
extern "C" GUEST_FUNC(sub_820D3AE0) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D3AE0)
  DestroyCarModelLoads(g, At<CarModelLoads>(ctx.r3.u32));
}

// CockpitLoads::CockpitLoads: r3 the loads. Returns them.
extern "C" GUEST_FUNC(sub_820D5CB8) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D5CB8)
  CockpitLoads* loads = At<CockpitLoads>(ctx.r3.u32);
  ConstructCockpitLoads(g, loads);
  ctx.r3.u64 = guest::AddressOf(loads);
}

// CockpitLoads::~CockpitLoads: r3 the loads.
extern "C" GUEST_FUNC(sub_820D5D38) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D5D38)
  DestroyCockpitLoads(g, At<CockpitLoads>(ctx.r3.u32));
}

// TrafficLoads::TrafficLoads: r3 the loads. Returns them.
extern "C" GUEST_FUNC(sub_820D78F0) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D78F0)
  TrafficLoads* loads = At<TrafficLoads>(ctx.r3.u32);
  ConstructTrafficLoads(g, loads);
  ctx.r3.u64 = guest::AddressOf(loads);
}

// TrafficLoads::~TrafficLoads: r3 the loads.
extern "C" GUEST_FUNC(sub_820D7970) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D7970)
  DestroyTrafficLoads(g, At<TrafficLoads>(ctx.r3.u32));
}

// WheelsLoads::WheelsLoads: r3 the loads. Returns them.
extern "C" GUEST_FUNC(sub_820D8C28) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D8C28)
  WheelsLoads* loads = At<WheelsLoads>(ctx.r3.u32);
  ConstructWheelsLoads(g, loads);
  ctx.r3.u64 = guest::AddressOf(loads);
}

// WheelsLoads::~WheelsLoads: r3 the loads.
extern "C" GUEST_FUNC(sub_820D8CD8) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D8CD8)
  DestroyWheelsLoads(g, At<WheelsLoads>(ctx.r3.u32));
}

// CarPartsLoads::CarPartsLoads: r3 the loads. Returns them.
extern "C" GUEST_FUNC(sub_820D6C38) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D6C38)
  CarPartsLoads* loads = At<CarPartsLoads>(ctx.r3.u32);
  ConstructCarPartsLoads(g, loads);
  ctx.r3.u64 = guest::AddressOf(loads);
}

// CarPartsLoads::~CarPartsLoads: r3 the loads.
extern "C" GUEST_FUNC(sub_820D6C98) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D6C98)
  DestroyCarPartsLoads(g, At<CarPartsLoads>(ctx.r3.u32));
}

// CarParts::Release: r3 the parts.
extern "C" GUEST_FUNC(sub_820D69B0) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D69B0)
  ReleaseCarParts(g, At<CarParts>(ctx.r3.u32));
}

// Wheels::Reset and Wheels::Release: r3 the wheels.
extern "C" GUEST_FUNC(sub_820D8810) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D8810)
  ResetWheels(g, At<Wheels>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820D8B30) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D8B30)
  ReleaseWheels(g, At<Wheels>(ctx.r3.u32));
}

// Pool4Object::Reset and Pool4Object::Release: r3 the object.
extern "C" GUEST_FUNC(sub_820D65F8) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D65F8)
  ResetPool4Object(g, At<Pool4Object>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820D66D0) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D66D0)
  ReleasePool4Object(g, At<Pool4Object>(ctx.r3.u32));
}

// Pool4Object::SetRecord: r3 the object, r4 the record.
extern "C" GUEST_FUNC(sub_820D6710) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D6710)
  game::Pool4ObjectSetRecord(g, At<Pool4Object>(ctx.r3.u32), ctx.r4.u32);
}

// CarModel::IsLoaded: r3 the car model; 1 or 0.
extern "C" GUEST_FUNC(sub_820D38C8) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D38C8)
  ctx.r3.u64 = game::CarModelIsLoaded(At<CarModel>(ctx.r3.u32)) ? 1 : 0;
}

// Pool4Object::IsLoaded: r3 the object; 1 or 0.
extern "C" GUEST_FUNC(sub_820D66B8) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D66B8)
  ctx.r3.u64 = game::Pool4ObjectIsLoaded(At<Pool4Object>(ctx.r3.u32)) ? 1 : 0;
}

// XPR::Count: r3 the XPR.
extern "C" GUEST_FUNC(sub_8257C838) {
  SBX_SCENE_LOADERS_FALLBACK(sub_8257C838)
  ctx.r3.u64 = XprCount(At<XPR>(ctx.r3.u32));
}
// --- Scene pool nodes and objects ---

namespace {

// PoolNode::PoolNode
void ConstructNode(PoolNode* node, PoolNodeList* list) {
  node->list = list;
  node->next = nullptr;
  node->vtable = kPoolNodeVtable;
  node->previous = nullptr;
  if (list->first == nullptr) {
    list->first = node;
    list->last = node;
  } else {
    list->last->next = node;
    node->previous = list->last;
    list->last = node;
  }
  list->count += 1;
}

// PoolNode::~PoolNode
void DestroyNode(PoolNode* node) {
  node->vtable = kPoolNodeVtable;
  PoolNodeList* list = node->list;
  if (list == nullptr) {
    return;
  }
  PoolNode* previous = node->previous;
  PoolNode* next = node->next;
  if (previous == nullptr) {
    list->first = next;
    if (next == nullptr) {
      list->last = nullptr;
    } else {
      next->previous = nullptr;
    }
  } else {
    if (next == nullptr) {
      list->last = previous;
    } else {
      next->previous = previous;
    }
    previous->next = next;
  }
  list->count -= 1;
}

void ConstructHeader(ScenePoolObjectHeader* header, PoolNodeList* list, uint32_t vtable) {
  ConstructNode(&header->node, list);
  header->state = 0;
  header->node.vtable = vtable;
  header->index = -1;
}

void DestroyHeader(ScenePoolObjectHeader* header) {
  header->node.vtable = kPoolObjectVtable;
  DestroyNode(&header->node);
}

// Only the w; the resets set the rest.
void SetRowsW(Matrix& m, float w) {
  m.right.w = w;
  m.up.w = w;
  m.forward.w = w;
  m.position.w = w;
}

void ResetAnchor(Vector& v) {
  v.x = 0.0f;
  v.y = 0.0f;
  v.z = 0.0f;
  v.w = 1.0f;
}

// --- Car models (pool 0) ---

void ResetCarModel(Guest& g, CarModel* model);
void ResetCarBodyLoads(Guest& g, game::CarBodyLoads* loads);

void ConstructCarModel(Guest& g, CarModel* model, PoolNodeList* list) {
  ConstructHeader(&model->header, list, kCarModelVtable);
  game::CarRecordSetW(model->record);  // CarRecord::CarRecord
  ConstructCarModelLoads(g, &model->loads.model);
  for (Matrix& m : model->tire_matrices) {
    SetRowsW(m, 1.0f);
  }
  for (Vector& v : model->tire_positions) {
    v.w = 1.0f;
  }
  for (Matrix& m : model->seat_matrices) {
    SetRowsW(m, 1.0f);
  }
  for (Vector& v : model->seat_positions) {
    v.w = 1.0f;
  }
  model->accessory_node.w = 1.0f;
  ResetCarModel(g, model);
}

// CarModel::Reset: the identity is built at +96 of the original's 304-byte frame and
// copied with memcpy.
void ResetCarModel(Guest& g, CarModel* model) {
  guest::StackFrame frame(g.ctx, 304);
  Matrix* identity = At<Matrix>(frame.Local(96));
  auto copy_identity = [&](Matrix& m) {
    identity->right = {1.0f, 0.0f, 0.0f, 0.0f};
    identity->up = {0.0f, 1.0f, 0.0f, 0.0f};
    identity->forward = {0.0f, 0.0f, 1.0f, 0.0f};
    identity->position = {0.0f, 0.0f, 0.0f, 1.0f};
    renderer::Memcpy(g, guest::AddressOf(&m), guest::AddressOf(identity), uint32_t(sizeof(Matrix)));  // memcpy
  };
  model->first_set.address = FirstSetWord();
  game::CarRecordReset(model->record);
  ResetCarBodyLoads(g, &model->loads);
  for (Matrix& m : model->tire_matrices) {
    copy_identity(m);
  }
  for (Vector& v : model->tire_positions) {
    ResetAnchor(v);
  }
  for (int i = 0; i < 2; i++) {
    copy_identity(model->seat_matrices[i]);
    ResetAnchor(model->seat_positions[i]);
  }
  for (guest::i32_be& name : model->interior_textures) {
    name = -1;
  }
  model->accessory_matrix = 0;
  ResetAnchor(model->accessory_node);
}

void DestroyCarModel(Guest& g, CarModel* model) {
  model->header.node.vtable = kCarModelVtable;
  game::CarModelRelease(g, model);
  DestroyCarModelLoads(g, &model->loads.model);
  DestroyHeader(&model->header);
}

// CarModel::SelectedTexture: 0 for none.
uint32_t SelectedTexture(Guest& g, CarModel* model) {
  const int32_t choice = int32_t(uint32_t(model->record.unknown_3676[0]));
  const int32_t name = *guest::Element<guest::i32_be>(guest::AddressOf(model->interior_textures),
                                                      uint32_t(choice));
  if (name == -1) {
    return 0;
  }
  return game::XprGetTexture(&model->loads.model.xprs[0], name);  // XPR::GetTexture
}

// --- Car parts (pool 1) ---

void ConstructCarParts(Guest& g, CarParts* parts, PoolNodeList* list) {
  ConstructHeader(&parts->head.header, list, kCarPartsVtable);
  ConstructCarPartsLoads(g, &parts->loads);
  parts->head.car_model = nullptr;
  for (int i = 0; i < CarPartsLoads::kParts; i++) {
    ReleasePart(g, &parts->loads.slots[i], &parts->loads.parts[i]);
  }
  game::PartsRecordReset(parts->record);
  parts->first_set.address = FirstSetWord();
}

void DestroyCarParts(Guest& g, CarParts* parts) {
  parts->head.header.node.vtable = kCarPartsVtable;
  ReleaseCarParts(g, parts);
  DestroyCarPartsLoads(g, &parts->loads);
  DestroyHeader(&parts->head.header);
}

bool Arrived(const LoadSlot& slot) { return slot.state == kArrived; }

// CarParts::IsLoaded: other sets than a and b never load.
bool CarPartsLoaded(CarParts* parts) {
  const uint32_t set = parts->first_set->model_set;
  if (set > 1) {
    return false;
  }
  const int count = set == 0 ? CarPartsLoads::kParts : 17;
  for (int i = 0; i < count; i++) {
    if (parts->loads.slots[i].state == LoadSlot::kLoading) {
      return false;
    }
  }
  return true;
}

// CarParts::SlotOf: set a's slot for a kind (and choice, for kinds 1, 8 and 9).
uint32_t PartSlot(uint32_t kind, uint32_t base, uint32_t choice) {
  switch (kind) {
    case 0: return base;
    case 1: return base + 13 + 7 * choice;
    case 2: return base + 104;
    case 3: return base + 117;
    case 4: return base + 130;
    case 5: return base + 143;
    case 6: return base + 151;
    case 7: return base + 154;
    case 8: return base + 157 + 4 * choice;
    case 9: return base + 169 + 4 * choice;
    case 10: return base + 181;
    case 11: return base + 185;
    case 12: return base + 190;
    case 13: return 189;
    case 14: return base + 196;
    default: return base + 211;  // 15
  }
}

// CarParts::Part: 0 until arrived. Set a has no kind 16; set b's slots are the kinds,
// without 7, 9 and 14.
uint32_t CarPart(CarParts* parts, int32_t kind, uint32_t base, uint32_t choice) {
  uint32_t slot;
  switch (uint32_t(parts->first_set->model_set)) {
    case 0:
      if (kind == 16 || uint32_t(kind) > 15) {
        return 0;
      }
      slot = PartSlot(uint32_t(kind), base, choice);
      break;
    case 1:
      if (kind == 7 || kind == 9 || kind == 14) {
        return 0;
      }
      slot = uint32_t(kind);
      break;
    default:
      return 0;
  }
  if (!Arrived(*guest::Element<LoadSlot>(guest::AddressOf(parts->loads.slots), slot))) {
    return 0;
  }
  return guest::AddressOf(guest::Element<PartModel>(guest::AddressOf(parts->loads.parts), slot));
}

// Looks up each shape's materials; the results aren't used.
void PartWalkMaterials(Guest& g, PartModel* part) {
  if (part == nullptr) {
    return;
  }
  const int32_t shapes = int32_t(uint32_t(part->model.shape_count));
  for (int32_t shape = 0; shape < shapes; shape++) {
    const int32_t first = int32_t(game::MaterialCount(&part->model, shape, 0));
    const int32_t second = int32_t(game::MaterialCount(&part->model, shape, 1));
    for (int32_t m = 0; m < first; m++) {
      game::ModelMaterial(&part->model, shape, m, 0);
    }
    for (int32_t m = 0; m < second; m++) {
      game::ModelMaterial(&part->model, shape, m, 1);
    }
  }
}

// PartModel::ApplyPalette on each arrived part.
void ApplyPalettes(Guest& g, LoadSlot* slots, PartModel* parts, int count) {
  for (int i = 0; i < count; i++) {
    if (Arrived(slots[i])) {
      game::PartModelApplyPalette(g, &parts[i]);
    }
  }
}

PartPaint PaintArguments(PPCContext& ctx) {
  return {{ctx.r4.u64, ctx.r5.u64, ctx.r6.u64, ctx.r7.u64, ctx.r8.u64, ctx.r9.u64}};
}

// PartModel::SetPaint on each arrived part.
void SetPaints(Guest& g, LoadSlot* slots, PartModel* parts, int count, const PartPaint& p) {
  for (int i = 0; i < count; i++) {
    if (Arrived(slots[i])) {
      game::PartModelSetPaint(g, &parts[i], p.words, false);
    }
  }
}

// --- Cockpits (pool 2) ---

void ResetCockpitState(CockpitObject* cockpit) {
  game::CockpitRecordReset(cockpit->record);
  cockpit->accessory_matrix = 0;
  ResetAnchor(cockpit->accessory_node);
  cockpit->texture = 0;
}

void ConstructCockpit(Guest& g, CockpitObject* cockpit, PoolNodeList* list) {
  CarModelLoads& model = cockpit->loads.model;
  ConstructHeader(&cockpit->head.header, list, kCockpitVtable);
  ConstructCockpitLoads(g, &cockpit->loads);
  cockpit->accessory_node.w = 1.0f;
  cockpit->head.car_model = nullptr;
  cockpit->first_set.address = FirstSetWord();
  FreeNodeValues(g, model.skeleton);
  ResetCockpitState(cockpit);
  ResetSlot(&model.node_slot);
  for (int k = 0; k < 2; k++) {
    ResetSlot(&model.body_slots[k]);
    XprRelease(g, &model.xprs[k]);
    ResetProvider(g, &model.texture_providers[k]);
  }
  for (int i = 0; i < 6; i++) {
    ReleasePart(g, &cockpit->loads.part_slots[i], &cockpit->loads.parts[i]);
  }
}

// Cockpit::Release: its part models aren't released here.
void ReleaseCockpit(Guest& g, CockpitObject* cockpit) {
  CarModelLoads& model = cockpit->loads.model;
  FreeSlot(g, &model.node_slot);
  ResetSlot(&model.node_slot);
  FreeNodeValues(g, model.skeleton);
  for (int k = 0; k < 2; k++) {
    FreeSlot(g, &model.body_slots[k]);
    ResetSlot(&model.body_slots[k]);
    XprRelease(g, &model.xprs[k]);
    ResetProvider(g, &model.texture_providers[k]);
  }
  cockpit->first_set = nullptr;
  cockpit->head.car_model = nullptr;
  ResetCockpitState(cockpit);
  for (LoadSlot& slot : cockpit->loads.part_slots) {
    FreeSlot(g, &slot);
    ResetSlot(&slot);
  }
}

void DestroyCockpit(Guest& g, CockpitObject* cockpit) {
  cockpit->head.header.node.vtable = kCockpitVtable;
  ReleaseCockpit(g, cockpit);
  DestroyCockpitLoads(g, &cockpit->loads);
  DestroyHeader(&cockpit->head.header);
}

// --- Interiors (pool 3) ---

void ConstructInterior(Guest& g, InteriorObject* interior, PoolNodeList* list) {
  ConstructHeader(&interior->head.header, list, kInteriorVtable);
  ConstructParts(g, interior->parts);
  interior->head.car_model = nullptr;
  for (int i = 0; i < 6; i++) {
    ReleasePart(g, &interior->part_slots[i], &interior->parts[i]);
  }
  game::InteriorRecordReset(interior->record);
  interior->in_cockpit = 0;
  interior->first_set.address = FirstSetWord();
}

uint32_t AccessoriesSet() { return game::AccessoriesGet(); }

// Interior::Release: set a gives back all three accessories, set b the one its record picked.
void ReleaseInterior(Guest& g, InteriorObject* interior) {
  for (int i = 0; i < 6; i++) {
    FreeSlot(g, &interior->part_slots[i]);
    ReleaseModel(g, &interior->parts[i]);
    ClearPart(g, &interior->parts[i]);
  }
  const uint32_t set = interior->first_set->model_set;
  if (set == 0) {
    for (uint32_t i = 0; i < 3; i++) {
      game::AccessoriesRelease(g, At<game::Accessories>(AccessoriesSet()), i);
    }
  } else if (set == 1) {
    const int32_t accessory = interior->record.accessory;
    game::AccessoriesRelease(g, At<game::Accessories>(AccessoriesSet()), accessory);
  }
  interior->in_cockpit = 0;
}

void DestroyInterior(Guest& g, InteriorObject* interior) {
  interior->head.header.node.vtable = kInteriorVtable;
  ReleaseInterior(g, interior);
  DestroyParts(g, interior->parts);
  DestroyHeader(&interior->head.header);
}

// Accessories::AllLoaded: checks each entry's +1048.
bool AccessoriesLoaded(Accessories* set) {
  for (const auto& entry : set->entries) {
    const AccessoryEntry* e = entry;
    if (e != nullptr && e->accessory.unknown_1048 == 0) {
      return false;
    }
  }
  return true;
}

// Interior::IsLoaded
bool InteriorLoaded(Guest& g, InteriorObject* interior) {
  bool loaded = interior->first_set->model_set <= 1;
  if (loaded) {
    for (const LoadSlot& slot : interior->part_slots) {
      if (slot.state == LoadSlot::kLoading) {
        loaded = false;
        break;
      }
    }
  }
  if (!AccessoriesLoaded(At<Accessories>(AccessoriesSet()))) {
    loaded = false;
  }
  return loaded;
}

// --- Pool 4 objects ---

void ConstructPool4Object(Guest& g, Pool4Object* object, PoolNodeList* list) {
  ConstructHeader(&object->head.header, list, kPool4ObjectVtable);
  ConstructPart(g, &object->model);
  ResetPool4Object(g, object);
}

void DestroyPool4Object(Guest& g, Pool4Object* object) {
  object->head.header.node.vtable = kPool4ObjectVtable;
  FreeSlot(g, &object->slot);
  ReleaseModel(g, &object->model);
  ResetPool4Object(g, object);
  DestroyPart(g, &object->model);
  DestroyHeader(&object->head.header);
}

// --- Wheels (pool 5) ---

void ConstructWheels(Guest& g, Wheels* wheels, PoolNodeList* list) {
  ConstructHeader(&wheels->head.header, list, kWheelsVtable);
  game::Record12Reset(wheels->record.unknown_44);
  game::Record12Reset(wheels->record.unknown_56);
  ConstructWheelsLoads(g, &wheels->loads);
  ResetWheels(g, wheels);
}

void DestroyWheels(Guest& g, Wheels* wheels) {
  wheels->head.header.node.vtable = kWheelsVtable;
  ReleaseWheels(g, wheels);
  DestroyWheelsLoads(g, &wheels->loads);
  DestroyHeader(&wheels->head.header);
}

// WheelsLoads::Reset
void ResetWheelsLoads(Guest& g, WheelsLoads* loads) {
  for (int k = 0; k < 2; k++) {
    ResetSlot(&loads->slots_0[k]);
    ReleaseModel(g, &loads->parts_48[k]);
    ClearPart(g, &loads->parts_48[k]);
    ReleasePart(g, &loads->slots_976[k], &loads->parts_1024[k]);
    ResetSlot(&loads->slots_1952[k]);
    XprRelease(g, &loads->xprs[k]);
    ResetProvider(g, &loads->lists[k]);
    ResetSlot(&loads->slots_2088[k]);
    ReleaseModel(g, &loads->parts_2144[k]);
    ClearPart(g, &loads->parts_2144[k]);
  }
}

// --- Traffic cars (pool 6) ---

// TrafficCar::Reset
void ResetTrafficCar(Guest& g, TrafficCarObject* car) {
  TrafficLoads& loads = car->loads;
  car->first_set.address = FirstSetWord();
  game::CarRecordReset(car->record);
  car->body_texture = -1;
  ResetSlot(&loads.head.node_slot);
  FreeNodeValues(g, loads.skeleton);
  for (int k = 0; k < 2; k++) {
    ResetSlot(&loads.xpr_slots[k]);
    XprRelease(g, &loads.xprs[k]);
    ResetProvider(g, &loads.lists[k]);
  }
  loads.head.sheet = {};
  car->plate = {};
  for (int i = 0; i < 6; i++) {
    ReleasePart(g, &loads.part_slots[i], &loads.parts[i]);
  }
}

void ConstructTrafficCar(Guest& g, TrafficCarObject* car, PoolNodeList* list) {
  ConstructHeader(&car->head.header, list, kTrafficCarVtable);
  game::CarRecordSetW(car->record);  // CarRecord::CarRecord
  ConstructTrafficLoads(g, &car->loads);
  for (Vector& v : car->tire_positions) {
    v.w = 1.0f;
  }
  for (Matrix& m : car->tire_matrices) {
    SetRowsW(m, 1.0f);
  }
  ResetTrafficCar(g, car);
}

// TrafficCar::Release
void ReleaseTrafficCar(Guest& g, TrafficCarObject* car) {
  game::DeferRelease(car->first_set, car->loads.head.sheet);
  game::DeferRelease(car->first_set, car->plate);
  FreeSlot(g, &car->loads.head.node_slot);
  ResetTrafficCar(g, car);
}

void DestroyTrafficCar(Guest& g, TrafficCarObject* car) {
  car->head.header.node.vtable = kTrafficCarVtable;
  ReleaseTrafficCar(g, car);
  DestroyTrafficLoads(g, &car->loads);
  DestroyHeader(&car->head.header);
}

// --- Car model loads and interior parts ---

// CarModelLoads::Reset: only the first three layers and six stickers are reset. Buffers
// aren't freed here.
void ResetCarBodyLoads(Guest& g, game::CarBodyLoads* loads) {
  CarModelLoads& model = loads->model;
  ResetSlot(&model.node_slot);
  FreeNodeValues(g, model.skeleton);
  for (int k = 0; k < 2; k++) {
    ResetSlot(&model.body_slots[k]);
    XprRelease(g, &model.xprs[k]);
    ResetProvider(g, &model.texture_providers[k]);
  }
  loads->decals_state = 0;
  for (int k = 0; k < 3; k++) {
    ResetSlot(&loads->layers[k].load);
    ResetSlot(&loads->layers[k].unknown_24);
  }
  for (int k = 0; k < 6; k++) {
    ResetSlot(&loads->stickers[k].load);
    ResetSlot(&loads->stickers[k].unknown_24);
  }
  loads->sheet.header = 0;
  loads->sheet.data = 0;
  loads->plate = {};
}

// Interior::OnPartLoaded
void InteriorPartLoaded(Guest& g, InteriorObject* interior, uint32_t request) {
  for (int i = 0; i < 6; i++) {
    LoadSlot& slot = interior->part_slots[i];
    if (uint32_t(int32_t(slot.unknown_4)) != request) {
      continue;
    }
    game::ModelLoad(g, &interior->parts[i].model, slot.block, 0);
    FreeSlot(g, &slot);
    slot.state = kArrived;
    return;
  }
}

// Wheels::OnPartLoaded: the arrived file of whichever of the wheels' loads
// asked for it (each end's tire, wheel part, XPR, caliper). Models and the XPR
// are made from `buffer` (the request's file), the slot's block released.
void WheelsPartLoaded(Guest& g, Wheels* wheels, uint32_t request, uint32_t buffer) {
  guest::StackFrame frame(g.ctx, 128);  // The original's, so the callees' frames sit where they did.
  WheelsLoads& loads = wheels->loads;
  auto matches = [&](const LoadSlot& slot) { return uint32_t(int32_t(slot.unknown_4)) == request; };
  for (int end = 0; end < 2; end++) {
    if (matches(loads.slots_0[end])) {
      game::ModelLoad(g, &loads.parts_48[end].model, buffer, 0);
      FreeSlot(g, &loads.slots_0[end]);
      loads.slots_0[end].state = kArrived;
      return;
    }
    if (matches(loads.slots_976[end])) {
      game::ModelLoad(g, &loads.parts_1024[end].model, buffer, 0);
      FreeSlot(g, &loads.slots_976[end]);
      loads.slots_976[end].state = kArrived;
      return;
    }
    if (matches(loads.slots_1952[end])) {
      texture_library::CreateXpr(g, &loads.xprs[end], buffer);  // XPR::Create (wrapped)
      g.CallVirtual(&loads.lists[end], game::XPRList::kSetSlot, 0, &loads.xprs[end]);
      FreeSlot(g, &loads.slots_1952[end]);
      loads.slots_1952[end].state = kArrived;
      return;
    }
    if (matches(loads.slots_2088[end])) {
      game::ModelLoad(g, &loads.parts_2144[end].model, buffer, 0);
      FreeSlot(g, &loads.slots_2088[end]);
      loads.slots_2088[end].state = kArrived;
      return;
    }
  }
}

// --- First pool set ---

// ScenePools::CreateA: each pool object gets its own pages.
void CreatePools(Guest& g, ScenePoolSet* set, const CarSceneRecord* sizes) {
  set->unknown_4 = 3;
  set->model_set = sizes->model_set;
  set->car_models = sizes->car_models;
  set->car_parts = sizes->car_parts;
  set->interiors = sizes->interiors + sizes->cockpits + sizes->traffic_cars;
  set->cockpits = sizes->cockpits;
  set->pool4_objects = sizes->pool4_objects;
  set->wheels = sizes->wheels + sizes->traffic_cars + sizes->unknown_28;
  set->unknown_36 = sizes->traffic_cars + sizes->unknown_28;
  const int32_t car_models = set->car_models;
  set->traffic_cars = sizes->traffic_cars;
  set->releases.address = AllocPages(g, uint32_t(car_models + sizes->traffic_cars) * 80);
  for (int32_t i = 0; i < (set->car_models + set->traffic_cars) * 4; i++) {
    guest::Element<DeferredRelease>(set->releases.address, uint32_t(i))->state = 0;
  }

  struct Pool {
    int32_t count;
    uint32_t size;
  };
  const Pool pools[7] = {
      {set->car_models, 7264},     {set->car_parts, 106016}, {set->cockpits, 3520},
      {set->interiors, 3104},      {set->pool4_objects, 592}, {set->wheels, 3280},
      {set->traffic_cars, 7408},
  };
  for (uint32_t p = 0; p < 7; p++) {
    PoolNodeList* list = &set->lists[p];
    for (int32_t j = 0; j < pools[p].count; j++) {
      const uint32_t object = AllocPages(g, pools[p].size);
      if (object == 0) {
        continue;  // (The original would write the index at guest address 20.)
      }
      switch (p) {
        case 0: ConstructCarModel(g, At<CarModel>(object), list); break;
        case 1: ConstructCarParts(g, At<CarParts>(object), list); break;
        case 2: ConstructCockpit(g, At<CockpitObject>(object), list); break;
        case 3: ConstructInterior(g, At<InteriorObject>(object), list); break;
        case 4: ConstructPool4Object(g, At<Pool4Object>(object), list); break;
        case 5: ConstructWheels(g, At<Wheels>(object), list); break;
        default: ConstructTrafficCar(g, At<TrafficCarObject>(object), list); break;
      }
      At<ScenePoolObjectHeader>(object)->index = j;
    }
  }
}

// --- Model point by node ---

// ModelPoint::Find's frame.
struct FindPointFrame {
  uint8_t unknown_0[80];
  Matrix scratch;
  Matrix turned;
  Matrix turn;
  uint8_t unknown_272[96];
};
GUEST_OFFSET(FindPointFrame, scratch, 80);
GUEST_OFFSET(FindPointFrame, turned, 144);
GUEST_OFFSET(FindPointFrame, turn, 208);
GUEST_SIZE(FindPointFrame, 368);

using game::Identity;

bool NameMatches(const char* a, const char* b);
int32_t FindByName(XPR* xpr, const char* name);


// --- Cockpit and traffic car file callbacks ---

// Cockpit::OnFileLoaded's frame.
struct AnchorFrame {
  uint8_t unknown_0[80];
  Matrix turn;
  Matrix turned;
};
GUEST_OFFSET(AnchorFrame, turn, 80);
GUEST_OFFSET(AnchorFrame, turned, 144);

constexpr char kAccessoryNode[] = "acce_null";  // 0x82004FBC

void PartArrived(Guest& g, LoadSlot* slot, PartModel* part) {
  game::ModelLoad(g, &part->model, slot->block, 0);
  FreeSlot(g, slot);
  slot->state = kArrived;
}

// Sets the XPR in its provider's slot 0 (vtable slot 4).
void XprArrived(Guest& g, LoadSlot* slot, XPR* xpr, XPRList* provider, uint32_t buffer) {
  texture_library::CreateXpr(g, xpr, buffer);  // XPR::Create
  g.CallVirtual(provider, game::XPRList::kSetSlot, 0, xpr);
  slot->state = kArrived;
}

uint32_t NodesArrived(Guest& g, LoadSlot* slot, uint8_t* skeleton_bytes) {
  game::Skeleton* skeleton = At<game::Skeleton>(guest::AddressOf(skeleton_bytes));
  game::SkeletonBind(g, skeleton, slot->block, 0u);  // Skeleton::Bind
  game::SkeletonResetPose(g, skeleton);
  game::SkeletonLocalMatrices(g, skeleton);
  game::SkeletonUpdateMatrices(g, skeleton);
  slot->state = kArrived;
  return guest::AddressOf(skeleton);
}

// The last node named kAccessoryNode wins.
uint32_t AccessoryMatrix(Guest& g, game::Skeleton* skeleton, uint32_t found) {
  const int32_t count = int32_t(game::SkeletonNodeCount(skeleton));
  for (int32_t i = 0; i < count; i++) {
    const char* name = reinterpret_cast<const char*>(skeleton->Node(uint32_t(i)));
    if (std::strcmp(kAccessoryNode, name) == 0) {
      found = guest::AddressOf(skeleton->MatrixAt(uint32_t(i)));
    }
  }
  return found;
}

// The node's position scaled by 0.1, turned a quarter about y.
void PlaceAnchor(Guest& g, AnchorFrame* f, uint32_t node_matrix, Vector* anchor) {
  f->turn = Identity();
  f->turned = f->turn;
  game::MatrixRotationY(g, &f->turn, double(-1.57079637f));  // Matrix::RotateY by the float at 0x82002A2C
  game::MatrixMultiply(g, &f->turned, &f->turned, &f->turn);  // Matrix::Multiply
  g.ctx.fpscr.disableFlushMode();  // Float math as the recompiled code's.
  *anchor = At<Matrix>(node_matrix)->position;
  anchor->w = 1.0f;
  const float scale = 0.1f;  // The float at 0x82001F94.
  anchor->x = anchor->x * scale;
  anchor->y = anchor->y * scale;
  anchor->z = anchor->z * scale;
  game::VectorTransform(g, anchor, &f->turned, anchor);  // Vector::Transform
}

// Cockpit::OnFileLoaded: a part, a body XPR, or the node file.
void CockpitFileLoaded(Guest& g, CockpitObject* cockpit, uint32_t request, uint32_t buffer) {
  guest::StackFrame frame(g.ctx, 256);
  CockpitLoads& loads = cockpit->loads;
  for (int i = 0; i < 6; i++) {
    if (uint32_t(int32_t(loads.part_slots[i].unknown_4)) == request) {
      PartArrived(g, &loads.part_slots[i], &loads.parts[i]);
      return;
    }
  }
  for (int k = 0; k < 2; k++) {
    if (uint32_t(int32_t(loads.model.body_slots[k].unknown_4)) == request) {
      XprArrived(g, &loads.model.body_slots[k], &loads.model.xprs[k],
                 &loads.model.texture_providers[k], buffer);
      return;
    }
  }
  if (uint32_t(int32_t(loads.model.node_slot.unknown_4)) != request) {
    return;
  }
  game::Skeleton* skeleton =
      At<game::Skeleton>(NodesArrived(g, &loads.model.node_slot, loads.model.skeleton));
  cockpit->accessory_matrix = AccessoryMatrix(g, skeleton, cockpit->accessory_matrix);
  if (cockpit->accessory_matrix != 0) {
    PlaceAnchor(g, At<AnchorFrame>(frame.Local(0)), cockpit->accessory_matrix,
                &cockpit->accessory_node);
  }
}

// TrafficCar::OnFileLoaded's frame.
struct TrafficFileFrame {
  uint8_t unknown_0[96];
  Matrix turn;
  Matrix turned;
  char texture_name[1120];
};
GUEST_OFFSET(TrafficFileFrame, turn, 96);
GUEST_OFFSET(TrafficFileFrame, turned, 160);
GUEST_OFFSET(TrafficFileFrame, texture_name, 224);
GUEST_SIZE(TrafficFileFrame, 1344);

constexpr const char* kTireNodes[4] = {"tire_fl", "tire_fr", "tire_rl", "tire_rr"};  // 0x82004F8C on
constexpr uint32_t kTextureSuffix = 0x82005098;  // "_ex"
constexpr uint32_t kTextureFormat = 0x82004FC8;  // "%s%s"
constexpr uint32_t kCarNames = 0x825F1930;       // A name per car.

uint32_t EntryOf(uint32_t file, uint32_t index) {
  return guest::AddressOf(At<game::DataFile>(file)->Entry(index, true));
}

// TrafficCar::OnFileLoaded: one file. Entry 0 is the body XPR, 1 the nodes, 2-7 the six parts.
void TrafficFileLoaded(Guest& g, TrafficCarObject* car, uint32_t request) {
  guest::StackFrame frame(g.ctx, 1344);
  TrafficFileFrame* f = At<TrafficFileFrame>(frame.Local(0));
  TrafficLoads& loads = car->loads;
  const uint32_t name = *guest::Element<guest::u32_be>(kCarNames, uint32_t(car->record.unknown_0));
  game::crt::Sprintf(g, f->texture_name, kTextureFormat, name, kTextureSuffix);  // sprintf
  if (uint32_t(int32_t(loads.head.node_slot.unknown_4)) != request) {
    return;
  }
  const uint32_t file = loads.head.node_slot.block;
  texture_library::CreateXpr(g, &loads.xprs[0], EntryOf(file, 0));  // XPR::Create
  g.CallVirtual(&loads.lists[0], game::XPRList::kSetSlot, 0, &loads.xprs[0]);
  game::CarModelMakePlate(g, &car->plate.header, &car->plate.data, &car->plate.header_b,
                          &car->plate.data_b, game::PlateWords::Of(car->record.part_order));
  car->body_texture = FindByName(&loads.xprs[0], f->texture_name);

  game::Skeleton* skeleton = At<game::Skeleton>(guest::AddressOf(loads.skeleton));
  game::SkeletonBind(g, skeleton, (EntryOf(file, 1)), 0u);  // Skeleton::Bind
  game::SkeletonResetPose(g, skeleton);
  game::SkeletonLocalMatrices(g, skeleton);
  game::SkeletonUpdateMatrices(g, skeleton);
  const int32_t count = int32_t(game::SkeletonNodeCount(skeleton));
  for (int32_t i = 0; i < count; i++) {
    const char* node = reinterpret_cast<const char*>(skeleton->Node(uint32_t(i)));
    for (int t = 0; t < 4; t++) {
      if (std::strcmp(kTireNodes[t], node) == 0) {
        game::MatrixCopy(g, &car->tire_matrices[t], skeleton->MatrixAt(uint32_t(i)));  // Matrix::Copy
      }
    }
  }

  f->turn = Identity();
  f->turned = f->turn;
  game::MatrixRotationY(g, &f->turn, double(-1.57079637f));  // Matrix::RotateY by the float at 0x82002A2C
  game::MatrixMultiply(g, &f->turned, &f->turned, &f->turn);  // Matrix::Multiply
  g.ctx.fpscr.disableFlushMode();  // Float math as the recompiled code's.
  const float scale = 0.1f;  // The float at 0x82001F94.
  for (int t = 0; t < 4; t++) {
    Vector& v = car->tire_positions[t];
    v = car->tire_matrices[t].position;
    v.w = 1.0f;
    v.x = v.x * scale;
    v.y = v.y * scale;
    v.z = v.z * scale;
  }
  for (Vector& v : car->tire_positions) {
    game::VectorTransform(g, &v, &f->turned, &v);  // Vector::Transform
  }
  for (Vector& v : car->tire_positions) {
    v.w = 0.0f;
  }
  for (int i = 0; i < 6; i++) {
    game::ModelLoad(g, &loads.parts[i].model, EntryOf(file, 2 + uint32_t(i)), 0);
  }
  FreeSlot(g, &loads.head.node_slot);
  loads.head.node_slot.state = kArrived;
}

// --- Cockpit and traffic car texture binds ---

// The binds' frames (1,168 and 1,184 bytes).
struct NameFrame {
  uint8_t unknown_0[80];
  char name[1088];
};
GUEST_OFFSET(NameFrame, name, 80);

constexpr uint32_t kNumberedFormat = 0x82004F84;  // "%s%s%d"
constexpr uint32_t kInteriorOn = 0x82004FE8;      // "_inte_on"
constexpr uint32_t kInteriorOnNumbered = 0x82004FDC;  // "_inte_on_0"
constexpr uint32_t kBodyNumbered = 0x8200508C;    // "_ex_0"
constexpr int32_t kBlocksWithInteriorTexture = 18;

uint32_t GetTexture(Guest& g, XPR* xpr, int32_t record) {
  return game::XprGetTexture(xpr, record);  // XPR::GetTexture
}

// Cockpit::BindTextures: false while loading. Only car blocks below 18 get an interior
// texture (+3504 and each part's +452).
bool BindCockpitTextures(Guest& g, CockpitObject* cockpit) {
  guest::StackFrame frame(g.ctx, 1168);
  NameFrame* f = At<NameFrame>(frame.Local(0));
  CockpitLoads& loads = cockpit->loads;
  for (const LoadSlot& slot : loads.part_slots) {
    if (slot.state == LoadSlot::kLoading) {
      return false;
    }
  }
  for (const LoadSlot& slot : loads.model.body_slots) {
    if (slot.state == LoadSlot::kLoading) {
      return false;
    }
  }
  if (loads.model.node_slot.state == LoadSlot::kLoading) {
    return false;
  }
  int32_t record = -1;
  const int32_t variant = cockpit->record.interior_variant;
  const int32_t block = cockpit->head.car_model->record.unknown_0;
  const uint32_t name = game::tables::kCarModelNameList[uint32_t(block)];  // the block's name
  if (variant == 0) {
    game::crt::Sprintf(g, f->name, kTextureFormat, name, kInteriorOn, variant);  // sprintf
  } else {
    game::crt::Sprintf(g, f->name, kNumberedFormat, name, kInteriorOnNumbered, variant);
  }
  const int32_t files_block = int32_t(game::ModelAssetBlock(uint32_t(block)));  // an addon car's: its base's
  if (files_block < kBlocksWithInteriorTexture) {
    record = FindByName(&loads.model.xprs[0], f->name);
    cockpit->texture = GetTexture(g, &loads.model.xprs[0], record);
  }
  for (PartModel& part : loads.parts) {
    part.model.texture_provider.address = guest::AddressOf(&loads.model.texture_providers[0]);
    if (files_block < kBlocksWithInteriorTexture) {
      part.unknown_452[0] = GetTexture(g, &loads.model.xprs[0], record);
    }
  }
  return true;
}

// TrafficCar::BindTextures: false while loading. A variant is record +160 above 0.
bool BindTrafficTextures(Guest& g, TrafficCarObject* car) {
  guest::StackFrame frame(g.ctx, 1184);
  NameFrame* f = At<NameFrame>(frame.Local(0));
  TrafficLoads& loads = car->loads;
  if (loads.head.node_slot.state == LoadSlot::kLoading) {
    return false;
  }
  for (PartModel& part : loads.parts) {
    part.model.texture_provider.address = guest::AddressOf(&loads.lists[0]);
    game::ModelSetVinylTextures(&part, loads.head.sheet.header, 0);
    const int32_t variant = int32_t(uint32_t(car->record.unknown_160[0]));
    if (!(variant > 0) || car->body_texture == -1) {
      continue;
    }
    const uint32_t name =
        *guest::Element<guest::u32_be>(kCarNames, uint32_t(car->record.unknown_0));
    game::crt::Sprintf(g, f->name, kNumberedFormat, name, kBodyNumbered, variant);  // sprintf
    const int32_t record = FindByName(&loads.xprs[0], f->name);
    car->variant_texture = record;
    if (record == -1) {
      continue;
    }
    part.unknown_452[2] = GetTexture(g, &loads.xprs[0], record);
    part.unknown_436 = car->body_texture;
  }
  return true;
}

// --- XPR records by name ---

char Upper(char c) { return c >= 'a' && c <= 'z' ? char(c - 32) : c; }

// NameMatches: case-insensitive, same length; '*' on either side matches any character.
bool NameMatches(const char* a, const char* b) {
  const int32_t length = int32_t(std::strlen(a));
  if (length != int32_t(std::strlen(b))) {
    return false;
  }
  for (int32_t i = 0; i < length; i++) {
    const char x = Upper(a[i]), y = Upper(b[i]);
    if (x != '*' && y != '*' && x != y) {
      return false;
    }
  }
  return true;
}

// XPR::RecordName: 0 past the count.
uint32_t RecordName(XPR* xpr, uint32_t index) {
  if (index >= xpr->record_count) {
    return 0;
  }
  return guest::Element<game::XprResource>(xpr->records, index)->name.address;
}

uint32_t RecordCount(XPR* xpr) { return xpr->records == 0 ? 0 : uint32_t(xpr->record_count); }

// XPR::FindByName: -1 for none.
int32_t FindByName(XPR* xpr, const char* name) {
  const uint32_t count = RecordCount(xpr);
  for (uint32_t i = 0; i < count; i++) {
    if (NameMatches(name, At<char>(RecordName(xpr, i)))) {
      return int32_t(i);
    }
  }
  return -1;
}

}  // namespace

namespace game {

uint32_t CarModelSelectedTexture(Guest& g, CarModel* model) { return SelectedTexture(g, model); }

void CarModelReset(Guest& g, CarModel* model) { ResetCarModel(g, model); }

uint32_t CarPartsPart(CarParts* parts, int32_t kind, uint32_t base, uint32_t choice) {
  return CarPart(parts, kind, base, choice);
}

// CarParts::WalkMaterials
void CarPartsWalkMaterials(Guest& g, CarParts* parts) {
  for (int i = 0; i < parts->PartCount(); i++) {
    if (Arrived(parts->loads.slots[i])) {
      PartWalkMaterials(g, &parts->loads.parts[i]);
    }
  }
}

bool CarPartsIsLoaded(CarParts* parts) { return CarPartsLoaded(parts); }

void CarPartsApplyPalette(Guest& g, CarParts* parts) {
  ApplyPalettes(g, parts->loads.slots, parts->loads.parts, parts->PartCount());
}

void CockpitApplyPalette(Guest& g, CockpitObject* cockpit) {
  ApplyPalettes(g, cockpit->loads.part_slots, cockpit->loads.parts, 6);
}

void InteriorApplyPalette(Guest& g, InteriorObject* interior) {
  ApplyPalettes(g, interior->part_slots, interior->parts, 6);
}

void TrafficCarApplyPalette(Guest& g, TrafficCarObject* car) {
  ApplyPalettes(g, car->loads.part_slots, car->loads.parts, 6);
}

void CarPartsSetPaint(Guest& g, CarParts* parts, const PartPaint& paint) {
  SetPaints(g, parts->loads.slots, parts->loads.parts, parts->PartCount(), paint);
}

void CockpitSetPaint(Guest& g, CockpitObject* cockpit, const PartPaint& paint) {
  SetPaints(g, cockpit->loads.part_slots, cockpit->loads.parts, 6, paint);
}

void InteriorSetPaint(Guest& g, InteriorObject* interior, const PartPaint& paint) {
  SetPaints(g, interior->part_slots, interior->parts, 6, paint);
}

bool InteriorIsLoaded(Guest& g, InteriorObject* interior) { return InteriorLoaded(g, interior); }

bool CockpitBindTextures(Guest& g, CockpitObject* cockpit) {
  return BindCockpitTextures(g, cockpit);
}

bool TrafficCarBindTextures(Guest& g, TrafficCarObject* car) {
  return BindTrafficTextures(g, car);
}

int32_t XprFindByName(XPR* xpr, const char* name) { return FindByName(xpr, name); }

void ScenePoolsCreateA(Guest& g, ScenePoolSet* set, const CarSceneRecord* record) {
  CreatePools(g, set, record);
}

// ScenePools::MakeA: the set is kept at [0x826B2B20].
void ScenePoolsMakeA(Guest& g) {
  const uint32_t set = AllocPages(g, uint32_t(sizeof(ScenePoolSet)));
  *At<guest::u32_be>(kFirstSet) = set;
  At<ScenePoolSet>(set)->unknown_4 = 0;
}

// ModelPoint::Find: the node's matrix, position scaled by 0.1, turned a quarter about y.
// +144 gets the position, +80 the inverse.
bool FindPointByNode(Guest& g, game::PointRecord* record, game::PartModel* model) {
  guest::StackFrame frame(g.ctx, 368);
  FindPointFrame* f = At<FindPointFrame>(frame.Local(0));
  Matrix* matrix = At<Matrix>(guest::AddressOf(&record->points[0]));
  record->unknown_228 = -1;
  record->unknown_0 = 0;
  record->unknown_8 = 0;
  record->unknown_4 = 0;
  f->scratch = Identity();
  renderer::Memcpy(g, guest::AddressOf(matrix), guest::AddressOf(&f->scratch),
                   uint32_t(sizeof(Matrix)));  // memcpy
  if (model->model.header_count_1 == 0) {
    return false;  // No skeleton.
  }
  f->scratch = Identity();
  f->turned = f->scratch;
  game::MatrixRotationY(g, &f->turn, double(-1.57079637f));  // Matrix::RotateY by the float at 0x82002A2C
  game::MatrixMultiply(g, &f->turned, &f->turned, &f->turn);  // Matrix::Multiply

  game::Skeleton* skeleton = At<game::Skeleton>(guest::AddressOf(model->model.skeleton));
  game::SkeletonResetPose(g, skeleton);
  game::SkeletonLocalMatrices(g, skeleton);
  game::SkeletonUpdateMatrices(g, skeleton);
  const int32_t count = int32_t(game::SkeletonNodeCount(skeleton));
  int32_t node = 0;
  for (; node < count; node++) {
    const char* name = reinterpret_cast<const char*>(skeleton->Node(uint32_t(node)));
    if (NameMatches(name, record->node)) {
      break;
    }
  }
  if (node >= count) {
    return false;
  }

  record->unknown_4 = guest::AddressOf(model);
  record->unknown_0 = guest::AddressOf(skeleton);
  game::MatrixCopy(g, matrix, skeleton->MatrixAt(uint32_t(node)));  // Matrix::Copy
  f->scratch.right.w = 1.0f;
  f->scratch.up.w = 1.0f;
  f->scratch.forward.w = 1.0f;
  f->scratch.position.w = 1.0f;
  g.ctx.fpscr.disableFlushMode();  // Float math as the recompiled code's.
  const float scale = 0.1f;  // The float at 0x82001F94.
  matrix->position.x = matrix->position.x * scale;
  matrix->position.y = matrix->position.y * scale;
  matrix->position.z = matrix->position.z * scale;
  game::MatrixMultiply(g, &f->scratch, matrix, &f->turned);
  game::MatrixCopy(g, matrix, &f->scratch);
  record->points[8] = record->points[3];
  game::MatrixInverse(g, guest::At<game::Matrix>(guest::AddressOf(&record->points[4])), matrix);
  record->unknown_224 = node;
  return true;
}

PoolNode* PoolNodeConstruct(PoolNode* node, PoolNodeList* list) {
  ConstructNode(node, list);
  return node;
}

PoolNode* PoolNodeDestroy(PoolNode* node) {
  DestroyNode(node);
  return node;
}

void AllocScenePages(Guest& g, u32_be* where, uint32_t size) { *where = AllocPages(g, size); }

void ScenePoolsReleaseA(Guest& g, ScenePoolSet* set, uint32_t pool, uint32_t index) {
  PoolNodeList* list = guest::Element<PoolNodeList>(guest::AddressOf(set->lists), pool);
  const uint32_t object = guest::AddressOf(game::ListAt(list, int32_t(index)));
  static PPCFunc* const releases[] = {sub_820D41A8, sub_820D69B0, sub_820D5EE0, sub_820D72A8,
                                      sub_820D66D0, sub_820D8B30, sub_820D7840};
  g.ctx.r3.u64 = object;  // r3 back: the object, or what its release leaves.
  if (object == 0) {
    return;  // No such object (the original would write at guest address 16).
  }
  if (pool < std::size(releases)) {
    g.Call(releases[pool], object);
  }
  At<ScenePoolObjectHeader>(object)->state = 0;
}

bool ModelNameMatches(const char* a, const char* b) { return NameMatches(a, b); }

}  // namespace game

// PoolNode::PoolNode: r3 the node, r4 its list. Returns the node.
extern "C" GUEST_FUNC(sub_82579600) {
  SBX_SCENE_LOADERS_FALLBACK(sub_82579600)
  game::PoolNodeConstruct(At<PoolNode>(ctx.r3.u32), At<PoolNodeList>(ctx.r4.u32));
}

// PoolNode::~PoolNode: r3 the node, returned.
extern "C" GUEST_FUNC(sub_82579678) {
  SBX_SCENE_LOADERS_FALLBACK(sub_82579678)
  game::PoolNodeDestroy(At<PoolNode>(ctx.r3.u32));
}

// Scene pages: r3 where to keep them, r4 their size (VirtualAlloc).
extern "C" GUEST_FUNC(sub_820D0710) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D0710)
  game::AllocScenePages(g, At<guest::u32_be>(ctx.r3.u32), ctx.r4.u32);
}

// ScenePools::MakeA
extern "C" GUEST_FUNC(sub_820C3A50) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820C3A50)
  game::ScenePoolsMakeA(g);
}

// ScenePools::CreateA: r3 the first set, r4 the car scene's record.
extern "C" GUEST_FUNC(sub_820C3DE8) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820C3DE8)
  game::ScenePoolsCreateA(g, At<ScenePoolSet>(ctx.r3.u32), At<CarSceneRecord>(ctx.r4.u32));
}

// ScenePools::ReleaseA: r3 the first set, r4 a pool, r5 an index.
extern "C" GUEST_FUNC(sub_820C4298) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820C4298)
  game::ScenePoolsReleaseA(g, At<ScenePoolSet>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// Object constructors: r3 the object (returned), r4 its pool's list.
#define SBX_SCENE_OBJECT_CONSTRUCTOR(name, Type, construct)                    \
  extern "C" GUEST_FUNC(name) {                                                \
    SBX_SCENE_LOADERS_FALLBACK(name)                                           \
    const uint32_t object = ctx.r3.u32;                                        \
    construct(g, At<Type>(object), At<PoolNodeList>(ctx.r4.u32));              \
    ctx.r3.u64 = object;                                                       \
  }

// Destructors: r3 the object, returned.
#define SBX_SCENE_OBJECT_DESTRUCTOR(name, Type, destroy) \
  extern "C" GUEST_FUNC(name) {                          \
    SBX_SCENE_LOADERS_FALLBACK(name)                     \
    const uint32_t object = ctx.r3.u32;                  \
    destroy(g, At<Type>(object));                        \
    ctx.r3.u64 = object;                                 \
  }

// Deleting destructors: r3 the object (returned), r4 flags; bit 0 frees it.
#define SBX_SCENE_OBJECT_DELETING_DESTRUCTOR(name, Type, destroy) \
  extern "C" GUEST_FUNC(name) {                                   \
    SBX_SCENE_LOADERS_FALLBACK(name)                              \
    const uint32_t object = ctx.r3.u32, flags = ctx.r4.u32;       \
    destroy(g, At<Type>(object));                                 \
    if ((flags & 1) != 0) {                                       \
      OperatorDelete(g, object);                                  \
    }                                                             \
    ctx.r3.u64 = object;                                          \
  }

// CarModel::CarModel, CarParts::CarParts, Cockpit::Cockpit,
// Interior::Interior, Pool4Object::Pool4Object, Wheels::Wheels,
// TrafficCar::TrafficCar.
SBX_SCENE_OBJECT_CONSTRUCTOR(sub_820D5538, CarModel, ConstructCarModel)
SBX_SCENE_OBJECT_CONSTRUCTOR(sub_820D70D8, CarParts, ConstructCarParts)
SBX_SCENE_OBJECT_CONSTRUCTOR(sub_820D6048, CockpitObject, ConstructCockpit)
SBX_SCENE_OBJECT_CONSTRUCTOR(sub_820D7568, InteriorObject, ConstructInterior)
SBX_SCENE_OBJECT_CONSTRUCTOR(sub_820D6720, Pool4Object, ConstructPool4Object)
SBX_SCENE_OBJECT_CONSTRUCTOR(sub_820D9238, Wheels, ConstructWheels)
SBX_SCENE_OBJECT_CONSTRUCTOR(sub_820D85C0, TrafficCarObject, ConstructTrafficCar)

SBX_SCENE_OBJECT_DESTRUCTOR(sub_820D43F0, CarModel, DestroyCarModel)
SBX_SCENE_OBJECT_DELETING_DESTRUCTOR(sub_820D5630, CarModel, DestroyCarModel)
SBX_SCENE_OBJECT_DESTRUCTOR(sub_820D6CE8, CarParts, DestroyCarParts)
SBX_SCENE_OBJECT_DELETING_DESTRUCTOR(sub_820D7170, CarParts, DestroyCarParts)
SBX_SCENE_OBJECT_DESTRUCTOR(sub_820D6178, CockpitObject, DestroyCockpit)
SBX_SCENE_OBJECT_DELETING_DESTRUCTOR(sub_820D6448, CockpitObject, DestroyCockpit)
SBX_SCENE_OBJECT_DESTRUCTOR(sub_820D7388, InteriorObject, DestroyInterior)
SBX_SCENE_OBJECT_DELETING_DESTRUCTOR(sub_820D7610, InteriorObject, DestroyInterior)
SBX_SCENE_OBJECT_DESTRUCTOR(sub_820D6780, Pool4Object, DestroyPool4Object)
SBX_SCENE_OBJECT_DELETING_DESTRUCTOR(sub_820D6870, Pool4Object, DestroyPool4Object)
SBX_SCENE_OBJECT_DESTRUCTOR(sub_820D8D80, Wheels, DestroyWheels)
SBX_SCENE_OBJECT_DELETING_DESTRUCTOR(sub_820D92B0, Wheels, DestroyWheels)
SBX_SCENE_OBJECT_DESTRUCTOR(sub_820D7B40, TrafficCarObject, DestroyTrafficCar)
SBX_SCENE_OBJECT_DELETING_DESTRUCTOR(sub_820D8670, TrafficCarObject, DestroyTrafficCar)

// Cockpit::Release, Interior::Release, TrafficCar::Release and
// TrafficCar::Reset: r3 the object.
extern "C" GUEST_FUNC(sub_820D5EE0) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D5EE0)
  ReleaseCockpit(g, At<CockpitObject>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820D72A8) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D72A8)
  ReleaseInterior(g, At<InteriorObject>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820D7840) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D7840)
  ReleaseTrafficCar(g, At<TrafficCarObject>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820D7760) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D7760)
  ResetTrafficCar(g, At<TrafficCarObject>(ctx.r3.u32));
}

// WheelsLoads::Reset: r3 the loads.
extern "C" GUEST_FUNC(sub_820D8760) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D8760)
  ResetWheelsLoads(g, At<WheelsLoads>(ctx.r3.u32));
}

// CarModel::Reset: r3 the car model.
extern "C" GUEST_FUNC(sub_820D3B38) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D3B38)
  game::CarModelReset(g, At<CarModel>(ctx.r3.u32));
}

// CarModelLoads::Reset: r3 the loads (a car model's +3728).
extern "C" GUEST_FUNC(sub_820D37F8) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D37F8)
  ResetCarBodyLoads(g, At<game::CarBodyLoads>(ctx.r3.u32));
}

// Interior::OnPartLoaded: r3 the request, r6 the interior.
extern "C" GUEST_FUNC(sub_820D7228) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D7228)
  InteriorPartLoaded(g, At<InteriorObject>(ctx.r6.u32), ctx.r3.u32);
}

// Wheels::OnPartLoaded: r3 the request, r4 its buffer, r6 the wheels.
extern "C" GUEST_FUNC(sub_820D89E8) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D89E8)
  const uint32_t request = ctx.r3.u32, buffer = ctx.r4.u32;
  WheelsPartLoaded(g, At<Wheels>(ctx.r6.u32), request, buffer);
}

// CarModel::SelectedTexture: r3 the car model.
extern "C" GUEST_FUNC(sub_820D4228) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D4228)
  ctx.r3.u64 = game::CarModelSelectedTexture(g, At<CarModel>(ctx.r3.u32));
}

// CarParts::IsLoaded: r3 the parts.
extern "C" GUEST_FUNC(sub_820D6F08) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D6F08)
  ctx.r3.u64 = game::CarPartsIsLoaded(At<CarParts>(ctx.r3.u32)) ? 1 : 0;
}

// CarParts::SlotOf: r4 the kind (above 15: r3 as it is), r5 the base, r6
// the choice.
extern "C" GUEST_FUNC(sub_820D69F8) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D69F8)
  const uint32_t kind = ctx.r4.u32;
  if (kind > 15) {
    return;
  }
  ctx.r3.u64 = PartSlot(kind, ctx.r5.u32, ctx.r6.u32);
}

// CarParts::Part: r3 the parts, r4 the kind, r5 and r6 as SlotOf's.
extern "C" GUEST_FUNC(sub_820D6AC0) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D6AC0)
  CarParts* parts = At<CarParts>(ctx.r3.u32);
  ctx.r3.u64 = game::CarPartsPart(parts, int32_t(ctx.r4.u32), ctx.r5.u32, ctx.r6.u32);
}

// CarParts::WalkMaterials and its part step: r3 the parts (or a part).
extern "C" GUEST_FUNC(sub_820D6B68) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D6B68)
  game::CarPartsWalkMaterials(g, At<CarParts>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820D1EB8) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D1EB8)
  PartWalkMaterials(g, At<PartModel>(ctx.r3.u32));
}

// ApplyPalette walks: r3 the car parts, cockpit, interior or traffic car.
extern "C" GUEST_FUNC(sub_820D6BD0) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D6BD0)
  game::CarPartsApplyPalette(g, At<CarParts>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820D5C70) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D5C70)
  game::CockpitApplyPalette(g, At<CockpitObject>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820D7340) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D7340)
  game::InteriorApplyPalette(g, At<InteriorObject>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820D78A8) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D78A8)
  game::TrafficCarApplyPalette(g, At<TrafficCarObject>(ctx.r3.u32));
}

// SetPaint walks: r3 the car parts, cockpit or interior; r4-r9 the paint.
extern "C" GUEST_FUNC(sub_820D7038) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D7038)
  game::CarPartsSetPaint(g, At<CarParts>(ctx.r3.u32), PaintArguments(ctx));
}

extern "C" GUEST_FUNC(sub_820D5FD0) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D5FD0)
  game::CockpitSetPaint(g, At<CockpitObject>(ctx.r3.u32), PaintArguments(ctx));
}

extern "C" GUEST_FUNC(sub_820D74F0) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D74F0)
  game::InteriorSetPaint(g, At<InteriorObject>(ctx.r3.u32), PaintArguments(ctx));
}

// Interior::IsLoaded: r3 the interior.
extern "C" GUEST_FUNC(sub_820D7440) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D7440)
  ctx.r3.u64 = game::InteriorIsLoaded(g, At<InteriorObject>(ctx.r3.u32)) ? 1 : 0;
}

// Accessories::AllLoaded: r3 the accessories' set.
extern "C" GUEST_FUNC(sub_820F0668) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820F0668)
  ctx.r3.u64 = AccessoriesLoaded(At<Accessories>(ctx.r3.u32)) ? 1 : 0;
}

// XPR::RecordName: r3 the XPR, r4 the record.
extern "C" GUEST_FUNC(sub_8257C858) {
  SBX_SCENE_LOADERS_FALLBACK(sub_8257C858)
  ctx.r3.u64 = RecordName(At<XPR>(ctx.r3.u32), ctx.r4.u32);
}

// XPR::FindByName: r3 the XPR, r4 the name.
extern "C" GUEST_FUNC(sub_820D0768) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D0768)
  const char* name = At<char>(ctx.r4.u32);
  ctx.r3.s64 = game::XprFindByName(At<XPR>(ctx.r3.u32), name);
}

// ModelPoint::Find: r3 the point record, r4 the part model.
extern "C" GUEST_FUNC(sub_820D0090) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D0090)
  game::PointRecord* record = At<game::PointRecord>(ctx.r3.u32);
  game::PartModel* model = At<game::PartModel>(ctx.r4.u32);
  ctx.r3.u64 = FindPointByNode(g, record, model) ? 1 : 0;
}

// Cockpit::OnFileLoaded: r3 the request, r4 its buffer, r6 the cockpit.
extern "C" GUEST_FUNC(sub_820D61D0) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D61D0)
  const uint32_t request = ctx.r3.u32, buffer = ctx.r4.u32;
  CockpitFileLoaded(g, At<CockpitObject>(ctx.r6.u32), request, buffer);
}

// TrafficCar::OnFileLoaded: r3 the request, r6 the traffic car.
extern "C" GUEST_FUNC(sub_820D80E0) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D80E0)
  const uint32_t request = ctx.r3.u32;
  TrafficFileLoaded(g, At<TrafficCarObject>(ctx.r6.u32), request);
}

// Cockpit::BindTextures and TrafficCar::BindTextures: r3 the object.
extern "C" GUEST_FUNC(sub_820D5DB0) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D5DB0)
  ctx.r3.u64 = game::CockpitBindTextures(g, At<CockpitObject>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_820D79E8) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D79E8)
  ctx.r3.u64 = game::TrafficCarBindTextures(g, At<TrafficCarObject>(ctx.r3.u32)) ? 1 : 0;
}

// NameMatches: r3 and r4 the names.
extern "C" GUEST_FUNC(sub_820CE5C0) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820CE5C0)
  ctx.r3.u64 = game::ModelNameMatches(At<char>(ctx.r3.u32), At<char>(ctx.r4.u32)) ? 1 : 0;
}

// PoolObject's deleting destructor: as a pool node.
extern "C" GUEST_FUNC(sub_820D37A0) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D37A0)
  const uint32_t object = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  *At<guest::u32_be>(object) = kPoolObjectVtable;
  DestroyNode(At<PoolNode>(object));
  if ((flags & 1) != 0) {
    game::memory::OperatorDelete(g, object);  // operator delete
  }
  ctx.r3.u64 = object;
}

// sub_820D69F8's split-off case: r5 back in r3.
extern "C" GUEST_FUNC(sub_820D6A28) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D6A28)
  ctx.r3.u64 = ctx.r5.u64;
}

// --- The paint palette ---

namespace {

// PaintPalette's entries (0x826B4DF0, 16 of 64 bytes; PartModel::ApplyPalette
// reads them): three colors as hue, saturation, value and 1, then three
// floats (the material's +80). The last word of each is left as it is.
struct PaintPaletteEntry {
  game::Vector colors[3];
  guest::f32_be floats[3];
  uint8_t unknown_60[4];
};
GUEST_SIZE(PaintPaletteEntry, 64);

constexpr uint32_t kPaintPalette = 0x826B4DF0;
constexpr uint32_t kCarSceneHolder = 0x826B2B24;  // Holds the car scene.

struct PaintPaletteValues {
  float colors[3][4];
  float floats[3];
};

// The game's values (from its read-only data), by entry.
constexpr PaintPaletteValues kPaintPaletteValues[16] = {
    {{{1.0f, 0.016667f, 0.0f, 1.0f}, {1.0f, 0.016667f, 0.0f, 1.0f}, {0.2f, 0.160133f, 0.16f, 1.0f}}, {0.5f, 0.5f, 0.5f}},
    {{{0.0f, 0.0f, 0.5f, 1.0f}, {0.0f, 0.0f, 0.5f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}}, {2.0f, 1.0f, 0.49668f}},
    {{{1.0f, 0.01667f, 0.0f, 1.0f}, {1.0f, 0.01667f, 0.0f, 1.0f}, {0.2f, 0.160133f, 0.16f, 1.0f}}, {0.3f, 0.5f, 0.5f}},
    {{{0.0f, 0.0f, 0.921875f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}}, {0.0f, 0.0f, 0.703125f}},
    {{{0.0f, 0.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}}, {0.0f, 0.578125f, 0.640625f}},
    {{{0.0f, 0.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 0.1f, 1.0f}, {0.2f, 0.160133f, 0.16f, 1.0f}}, {22.3f, 3.0f, 1.0f}},
    {{{0.0f, 0.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}}, {0.0f, 0.0f, 0.8f}},
    {{{1.0f, 0.016667f, 0.0f, 1.0f}, {1.0f, 0.016667f, 0.0f, 1.0f}, {0.2f, 0.160133f, 0.16f, 1.0f}}, {0.3f, 0.5f, 0.5f}},
    {{{1.0f, 0.016667f, 0.0f, 1.0f}, {1.0f, 0.016667f, 0.0f, 1.0f}, {0.2f, 0.160133f, 0.16f, 1.0f}}, {0.3f, 0.5f, 0.5f}},
    {{{0.0f, 0.0f, 0.1f, 1.0f}, {0.0f, 0.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}}, {100.0f, 0.0f, 0.8f}},
    {{{0.0f, 0.0f, 0.375f, 1.0f}, {0.0f, 0.0f, 0.546875f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}}, {24.0f, 0.578125f, 0.8f}},
    {{{0.0f, 0.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 0.05098f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}}, {2.0f, 3.0f, 0.49558f}},
    {{{0.0f, 0.0f, 1.0f, 1.0f}, {0.0f, 0.0f, 0.05098f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}}, {54.0f, 0.25f, 0.49558f}},
    {{{105.00004f, 0.09375f, 0.671875f, 1.0f}, {115.0f, 0.125f, 0.25f, 1.0f}, {0.199987f, 0.160133f, 0.16f, 1.0f}}, {18.0f, 20.0f, 0.8f}},
    {{{0.0f, 0.0f, 0.828125f, 1.0f}, {0.0f, 0.0f, 0.5f, 1.0f}, {0.0f, 0.0f, 0.0f, 1.0f}}, {10.0f, 0.90625f, 0.503125f}},
    {{{1.0f, 0.01667f, 0.0f, 1.0f}, {1.0f, 0.01667f, 0.0f, 1.0f}, {0.2f, 0.160133f, 0.16f, 1.0f}}, {0.3f, 0.5f, 0.5f}},
};

}  // namespace

namespace game {

// PaintPalette::Init (sub_820D1F78): with a car scene, the palette's 16
// entries set; in a race (model set nonzero) entries 11 and 13 have a
// smaller second float and entry 14 a larger third.
void PaintPaletteInit() {
  const uint32_t scene = *At<u32_be>(kCarSceneHolder);
  if (scene == 0) {
    return;
  }
  for (int i = 0; i < 16; i++) {
    PaintPaletteEntry& entry = guest::Element<PaintPaletteEntry>(kPaintPalette, uint32_t(i))[0];
    const PaintPaletteValues& values = kPaintPaletteValues[i];
    for (int c = 0; c < 3; c++) {
      entry.colors[c] = Vector{values.colors[c][0], values.colors[c][1], values.colors[c][2],
                               values.colors[c][3]};
    }
    for (int f = 0; f < 3; f++) {
      entry.floats[f] = values.floats[f];
    }
  }
  const bool race = At<CarScene>(scene)->model_set != 0;
  if (race) {
    PaintPaletteEntry* entries = At<PaintPaletteEntry>(kPaintPalette);
    entries[11].floats[1] = 1.2f;
    entries[13].floats[1] = 7.0f;
    entries[14].floats[2] = 0.6f;
  }
}

}  // namespace game

// PaintPalette::Init
extern "C" GUEST_FUNC(sub_820D1F78) {
  SBX_SCENE_LOADERS_FALLBACK(sub_820D1F78)
  (void)g;
  game::PaintPaletteInit();
}
