// Native course scenery: the scenery manager's
// lifetime, its object pools, the streamed area and model lists, the course
// set and area loads, the texture animations, Scenery::Update and the
// scenery draws. See docs/game_data.md.
//
// TextureAnimations::Advance (sub_820F1038) keeps subtick's override, and
// Scenery::Draw the frame state diff's wrapper (debug/frame_state_diff.cpp);
// both call ours in place of the recompiled function.

#include "game/course_scenery.h"
#include "base/log.h"
#include "game/command_list.h"
#include "base/log.h"
#include "base/settings.h"
#include "debug/frame_state_diff.h"
#include "game/archive.h"
#include "game/course_options.h"
#include "game/course_tables.h"
#include "game/data_file.h"
#include "game/data_tables.h"
#include "game/matrix_math.h"
#include "game/memory.h"
#include "game/model.h"
#include "game/part_draws.h"
#include "game/race_camera.h"
#include "game/race_states.h"
#include "game/render_services.h"
#include "game/save_data.h"
#include "game/scene_models.h"
#include "game/vector_unit.h"
#include "game/vehicle.h"
#include "game/xapi.h"
#include "game/sprites.h"
#include "hooks/texture_library.h"
#include "renderer/buffers.h"
#include "subtick/per_frame_logic.h"
#include "subtick/game_messages.h"
#include "subtick/tick_tags.h"

#include <simde/x86/sse4.1.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

SBX_SETTING_INT(draw_distance, 0, "Graphics", "Game",
                "How far the course is drawn, in meters (100 to 5000). 0: as the game does, its 16 "
                "nearest models (some 800 m of highway). Farther takes memory and frame rate. A "
                "course with a distance of its own keeps it.");

namespace {
using game::SceneryUpdate;
using game::SceneryStartLoad;
using game::ScenerySetup;
using game::SceneryIsLoaded;
using game::SceneryDestroy;
using game::SceneryCreate;

using game::Animation;
using game::AnimationSet;
using game::AreaLights;
using game::AreaModel;
using game::CourseArea;
using game::CourseParts;
using game::CourseSceneryRecord;
using game::CourseSet;
using game::DataFile;
using game::DrawRange;
using game::Model;
using game::ModelList;
using game::PointList;
using game::ObjectPools;
using game::PoolData;
using game::PoolDescriptor;
using game::PoolEntry;
using game::PoolObject;
using game::SceneryArea;
using game::SceneryConfiguration;
using game::SceneryItem;
using game::SceneryKey;
using game::SceneryList;
using game::SceneryManager;
using game::SceneryModel;
using game::SceneryPoolObject;
using game::XPR;
using guest::At;
using guest::Guest;
using guest::i32_be;
using guest::u32_be;


constexpr uint32_t kPoolObjectVtable = 0x82006820;
constexpr uint32_t kPool0Vtable = 0x82006724;
constexpr uint32_t kPool1Vtable = 0x82006730;
constexpr uint32_t kAreaLightsVtable = 0x82006744;
constexpr uint32_t kAreaModelVtable = 0x82006750;
constexpr uint32_t kCourseSetVtable = 0x8200675C;

// Archive callbacks and the pools' factory.
constexpr uint32_t kAreaLightsOnLoaded = 0x820F1AC0;
constexpr uint32_t kAreaModelOnLoaded = 0x820F1B78;
constexpr uint32_t kCourseSetOnLoaded = 0x820F2148;
constexpr uint32_t kMakePoolObject = 0x820F24C8;
constexpr uint32_t kOnPoolDataRead = 0x820FB8A0;

// The manager's two pointers (Scenery::Init's and Scenery::Create's).
constexpr uint32_t kSceneryGlobal = 0x826B51F4;
constexpr uint32_t kCreatedManager = 0x826B51FC;
constexpr uint32_t kPhysicalBytes = 0x826B51F8;
constexpr uint32_t kSharedBufferSize = 0x82694E10;
constexpr uint32_t kSharedBuffer = 0x82694E14;

constexpr uint32_t kPageReadWrite = 4;
constexpr uint32_t kPoolAlignment = 64;

// Pools 0 and 1 exist by the configuration's flags.
constexpr uint32_t kCourseSetPool = 2;
constexpr uint32_t kAreaLightsPool = 3;
constexpr uint32_t kAreaModelPool = 4;
constexpr uint32_t kPoolCount = 5;

// Archive queue length at which the lists stop asking for more.
constexpr uint32_t kLoadAllQueueLimit = 480;
constexpr uint32_t kStreamQueueLimit = 960;

constexpr uint32_t kMaxModelsAtOnce = 16;
// With a draw distance (--draw_distance, COURSE.xml): all SceneryArea::models has room for.
constexpr uint32_t kMostModels = 64;

SceneryManager* Manager() { return At<SceneryManager>(*At<u32_be>(kSceneryGlobal)); }

uint32_t AlignUp(uint32_t value, uint32_t alignment) {
  return (value + alignment - 1) & ~(alignment - 1);
}

uint32_t AssetSize(Guest& g, int32_t asset) { return game::ArchiveAssetSize(asset); }
uint32_t QueueLength(Guest& g) { return game::ArchiveQueueLength(g); }
void ArchiveLoad(Guest& g, int32_t asset, uint32_t destination, uint32_t callback,
                 uint32_t context) {
  game::ArchiveLoad(g, asset, destination, callback, context, 0u, 0u);
}
void Memcpy(Guest& g, uint32_t destination, uint32_t source, uint32_t size) {
  renderer::Memcpy(g, destination, source, size);
}
void ClearMemory(Guest& g, uint32_t address, uint32_t size) {
  game::xapi::FillMemory(address, 0u, size);  // XMemSet
}

// --- Pool objects ---

bool FlagsSet(const PoolObject* object, uint32_t bits) { return (object->flags & bits) == bits; }

bool InUse(const PoolObject* object) { return (object->flags & PoolObject::kInUse) != 0; }
bool IsLoaded(const PoolObject* object) { return FlagsSet(object, PoolObject::kLoaded); }
bool IsVisible(const PoolObject* object) {
  return FlagsSet(object, PoolObject::kLoaded | PoolObject::kVisible);
}
bool IsExpiring(const PoolObject* object) {
  return FlagsSet(object, PoolObject::kLoaded | PoolObject::kExpiring);
}

// Visible and expiring are exclusive, and only set once loaded. An unchanged
// word isn't stored: the loader thread's MarkLoaded may change it meanwhile
// (hiding an object that is still loading), and storing the old word back
// would leave the object loading for good.
void SetFlag(PoolObject* object, uint32_t bit, bool on) {
  const uint32_t old_flags = object->flags;
  uint32_t flags = old_flags;
  if (!on) {
    flags &= ~bit;
  } else {
    if ((flags & PoolObject::kLoaded) != PoolObject::kLoaded) {
      return;
    }
    flags = (flags & ~uint32_t(PoolObject::kVisible | PoolObject::kExpiring)) | bit;
  }
  if (flags != old_flags) {
    object->flags = flags;
  }
}
void SetVisible(PoolObject* object, bool on) { SetFlag(object, PoolObject::kVisible, on); }
void SetExpiring(PoolObject* object, bool on) { SetFlag(object, PoolObject::kExpiring, on); }

void ClearLoadFlags(PoolObject* object) { object->flags &= ~uint32_t(PoolObject::kLoadFlags); }

void MarkLoaded(PoolObject* object) {
  object->flags = (object->flags & ~uint32_t(PoolObject::kLoading)) | PoolObject::kDataLoaded;
}

void ResetObject(PoolObject* object) {
  object->flags = 0;
  object->countdown = -1;
  object->data.used = 0;
}

// PoolObject::AllocData
uint32_t AllocData(PoolData* data, uint32_t size) {
  const uint32_t used = data->used;
  data->used = AlignUp(size, kPoolAlignment) + used;
  return used + data->start;
}

// PoolObject::PoolObject
void ConstructPoolObject(PoolObject* object, uint32_t own_size, uint32_t data_size,
                         uint32_t index) {
  const uint32_t start = guest::AddressOf(object) + own_size;
  object->vtable = kPoolObjectVtable;
  object->data.size = data_size;
  object->data.start = start;
  object->unknown_28 = 0;
  object->index = index;
  object->data_end = start + data_size;
  ResetObject(object);
}

// Vtable slot 0 (Key); the size comes back in a guest frame word.
uint32_t KeyOf(Guest& g, PoolObject* object, uint32_t* size) {
  guest::StackFrame frame(g.ctx, 112);
  const uint32_t size_at = frame.Local(80);
  *At<u32_be>(size_at) = 0;
  const uint32_t key = g.CallVirtual(object, 0, size_at);
  *size = *At<u32_be>(size_at);
  return key;
}

// PoolObject::SetKey
void SetKey(Guest& g, PoolObject* object, uint32_t source) {
  uint32_t size;
  const uint32_t key = KeyOf(g, object, &size);
  if (size != 0 && key != 0) {
    Memcpy(g, key, source, size);
  }
}

// PoolObject::KeyEquals: true for a class with no key.
bool KeyEquals(Guest& g, PoolObject* object, uint32_t source) {
  uint32_t size;
  const uint32_t key = KeyOf(g, object, &size);
  if (size == 0 || key == 0) {
    return true;
  }
  const uint8_t* mine = At<uint8_t>(key);
  const uint8_t* theirs = At<uint8_t>(source);
  for (uint32_t i = 0; i < size; i++) {
    if (mine[i] != theirs[i]) {
      return false;
    }
  }
  return true;
}

// --- The pools ---

// No bounds check.
uint32_t PoolObjectAddress(ObjectPools* pools, uint32_t pool, uint32_t index) {
  const PoolEntry* entry = pools->Pool(pool);
  return (entry->data_size + entry->object_size) * index + entry->objects;
}

PoolObject* ObjectAt(ObjectPools* pools, uint32_t pool, uint32_t index) {
  return At<PoolObject>(PoolObjectAddress(pools, pool, index));
}

// ObjectPools::Acquire: -1 when none is free.
int32_t Acquire(Guest& g, ObjectPools* pools, uint32_t pool, uint32_t key) {
  PoolEntry* entry = pools->Pool(pool);
  PoolObject* object = entry->heads.free_list;
  if (object == nullptr) {
    return -1;
  }
  object->countdown = -1;
  object->flags |= PoolObject::kInUse;
  SetKey(g, object, key);

  PoolObject* next_free = object->next;
  entry->heads.free_list = next_free;
  if (next_free != nullptr) {
    next_free->previous = nullptr;
  }
  PoolObject* first_used = entry->heads.used_list;
  if (first_used == nullptr) {
    object->next = nullptr;
    object->previous = nullptr;
  } else {
    object->next = first_used;
    object->previous = first_used->previous;
    first_used->previous = object;
  }
  entry->heads.used_list = object;
  return int32_t(uint32_t(object->index));
}

// ObjectPools::Find
int32_t Find(Guest& g, ObjectPools* pools, uint32_t pool, uint32_t key) {
  for (PoolObject* object = pools->Pool(pool)->heads.used_list; object != nullptr;
       object = object->next) {
    if (InUse(object) && KeyEquals(g, object, key)) {
      return int32_t(uint32_t(object->index));
    }
  }
  return -1;
}

// ObjectPools::Load: vtable slot 1.
uint32_t LoadObject(Guest& g, ObjectPools* pools, uint32_t pool, uint32_t index) {
  const uint32_t object = PoolObjectAddress(pools, pool, index);
  if (object != 0) {
    g.CallVirtual(At<PoolObject>(object), 1);
  }
  return object;
}

// ObjectPools::Release: vtable slot 2 resets it. Returns the next used object.
uint32_t Release(Guest& g, ObjectPools* pools, uint32_t pool, uint32_t index) {
  PoolEntry* entry = pools->Pool(pool);
  PoolObject* object = ObjectAt(pools, pool, index);
  const uint32_t following = object->next.address;
  g.CallVirtual(object, 2);

  PoolObject* previous = object->previous;
  PoolObject* next = object->next;
  if (previous != nullptr) {
    previous->next = next;
  } else {
    entry->heads.used_list = next;
  }
  if (next != nullptr) {
    next->previous = previous;
  }
  PoolObject* first_free = entry->heads.free_list;
  object->previous = nullptr;
  object->next = first_free;
  if (first_free != nullptr) {
    first_free->previous = object;
  }
  entry->heads.free_list = object;
  return following;
}

// ObjectPools::Init: one physical block holds the pool records, then each
// pool's objects and data.
void InitPools(Guest& g, ObjectPools* pools, int32_t count, const PoolDescriptor* descriptors) {
  const uint32_t records_size = AlignUp(uint32_t(count) * uint32_t(sizeof(PoolEntry)),
                                        kPoolAlignment);
  uint32_t total = records_size;
  for (int32_t i = 0; i < count; i++) {
    const PoolDescriptor& d = descriptors[i];
    total += AlignUp(d.object_size, kPoolAlignment) * d.object_count +
             AlignUp(d.data_size, kPoolAlignment) * d.data_count;
  }
  const uint32_t block = game::memory::AllocatePhysical(g, total, -1, kPoolAlignment, kPageReadWrite);
  pools->count = count;
  pools->pools = block;

  uint32_t next_address = block + records_size;
  for (int32_t i = 0; i < count; i++) {
    const PoolDescriptor& d = descriptors[i];
    const uint32_t object_size = AlignUp(d.object_size, kPoolAlignment);
    const uint32_t data_size = AlignUp(d.data_size, kPoolAlignment);
    PoolEntry* entry = pools->Pool(uint32_t(i));
    entry->objects = next_address;
    entry->object_count = int32_t(uint32_t(d.object_count));
    entry->object_size = object_size;
    entry->data_size = data_size;

    PoolObject* previous = nullptr;
    uint32_t address = next_address;
    for (int32_t j = 0; j < entry->object_count; j++) {
      const uint32_t factory = d.factory;
      if (factory != 0) {
        address = g.CallAddress(factory, uint32_t(i), address, object_size, data_size, j);
      } else {
        ConstructPoolObject(At<PoolObject>(address), object_size, data_size, uint32_t(j));
      }
      PoolObject* object = At<PoolObject>(address);
      object->previous = previous;
      previous = object;
      address = object->next.address;
    }
    if (previous != nullptr) {
      previous->next = nullptr;
    }
    entry->heads.used_list = nullptr;
    entry->heads.free_list = At<PoolObject>(entry->objects);
    next_address += d.data_count * data_size + d.object_count * object_size;
  }
}

// ObjectPools::Shutdown
void ShutdownPools(Guest& g, ObjectPools* pools) {
  for (int32_t i = 0; i < pools->count; i++) {
    for (int32_t j = 0; j < pools->Pool(uint32_t(i))->object_count; j++) {
      const uint32_t object = PoolObjectAddress(pools, uint32_t(i), uint32_t(j));
      if (object != 0) {
        g.CallVirtual(At<PoolObject>(object), 2);
      }
    }
  }
  const uint32_t block = pools->pools;
  if (block != 0) {
    game::memory::FreePhysical(block);  // XPhysicalFree
    pools->count = 0;
    pools->pools = 0;
  }
}

// --- The scenery's physical memory ---

// Scenery::AllocPhysical
uint32_t AllocPhysical(Guest& g, uint32_t size) {
  const uint32_t block = game::memory::AllocatePhysical(g, size, -1, 0u, kPageReadWrite);
  *At<u32_be>(kPhysicalBytes) += game::memory::PhysicalRegionSize(block);  // its allocated size
  return block;
}

// Scenery::FreePhysical
void FreePhysical(Guest& g, uint32_t block) {
  *At<u32_be>(kPhysicalBytes) -= game::memory::PhysicalRegionSize(block);
  game::memory::FreePhysical(block);
}

// --- The draw distance ---

// With a draw distance more models than the game's 16 are kept, a few more
// at a time while there's memory to spare: they differ in size (up to 12 MB),
// and what else a race needs isn't known ahead.
struct DistanceState {
  uint32_t kept = kMaxModelsAtOnce;
  uint32_t updates = 0;
  bool short_of_memory = false;
  bool logged = false;
};
DistanceState g_distance;

// In meters; 0 for the game's own rule.
float DrawDistance() {
  const float course = game::CourseDrawDistance();
  const float distance = course > 0.0f ? course : float(SBX_GET(draw_distance));
  return distance > 0.0f ? std::clamp(distance, 100.0f, 5000.0f) : 0.0f;
}

uint32_t KeptModels(const SceneryManager* manager, float draw_distance) {
  return std::min(uint32_t(manager->model_counts[1]),
                  draw_distance > 0.0f ? g_distance.kept : kMaxModelsAtOnce);
}

uint32_t FreePhysicalMegabytes(Guest& g) {
  guest::StackFrame frame(g.ctx, 128);
  game::MemoryStatus* status = At<game::MemoryStatus>(frame.Local(80));
  g.Call(sub_822927E0, status);  // GlobalMemoryStatus
  return status->available_physical >> 20;
}

// Each update, with the models listed and asked for: whether to keep more or
// fewer from the next one on.
void UpdateKeptModels(Guest& g, const SceneryManager* manager, float draw_distance, uint32_t listed,
                      bool all_loaded) {
  constexpr uint32_t kEvery = 4, kMore = 2, kFewer = 4;
  constexpr uint32_t kSpare = 112, kLeast = 64;  // Megabytes free.
  DistanceState& state = g_distance;
  if (++state.updates % kEvery != 0) {
    return;
  }
  const uint32_t most = manager->model_counts[1];
  const bool wants_more = listed > state.kept && state.kept < most;
  if (state.kept <= kMaxModelsAtOnce && !wants_more) {
    return;
  }
  const uint32_t free = FreePhysicalMegabytes(g);
  if (free < kLeast && state.kept > kMaxModelsAtOnce) {
    state.kept = std::max(state.kept - std::min(state.kept, kFewer), kMaxModelsAtOnce);
  } else if (wants_more && all_loaded && free >= kSpare) {
    state.kept = std::min(state.kept + kMore, most);
  }
  const bool short_of_memory = wants_more && free < kSpare;
  if (all_loaded && (!state.logged || short_of_memory != state.short_of_memory) &&
      (!wants_more || short_of_memory)) {
    state.logged = true;
    state.short_of_memory = short_of_memory;
    SBX_LOG_INFO("scenery: draw distance {} m: {} of {} models within it kept, {} MB free{}",
                 draw_distance, std::min(listed, state.kept), listed, free,
                 short_of_memory ? " (no memory for more)" : "");
  }
}

// --- The lists ---

// SceneryList::Clear.
void ListClear(SceneryList* list) {
  list->done() = 0;
  list->count() = 0;
}

// SceneryList::Add: no check for a full list.
void ListAdd(SceneryList* list, double distance, uint32_t area, uint32_t model, uint32_t mask) {
  const uint32_t count = list->count();
  for (uint32_t i = count; i != 0; i--) {
    SceneryItem* item = list->ItemAt(i - 1);
    if (area == item->area && model == item->model) {
      const float nearest = item->distance;
      item->distance = nearest > distance ? float(distance) : nearest;
      item->mask |= mask;
      return;
    }
  }
  SceneryItem* item = list->Item(count);
  *list->ItemSlot(count) = guest::AddressOf(item);
  item->distance = float(distance);
  item->mask = mask;
  item->area = uint16_t(area);
  item->model = uint16_t(model);
  list->count() = count + 1;
}

// SceneryList::Sort: the game's quicksort, nearest first.
void ListSort(SceneryList* list, int32_t first, int32_t last) {
  for (;;) {
    const float pivot = list->ItemAt(uint32_t((first + last) / 2))->distance;
    int32_t low = first, high = last;
    for (;;) {
      while (list->ItemAt(uint32_t(low))->distance < pivot) {
        low++;
      }
      while (list->ItemAt(uint32_t(high))->distance > pivot) {
        high--;
      }
      if (!(low < high)) {
        break;
      }
      const uint32_t swap = *list->ItemSlot(uint32_t(high));
      *list->ItemSlot(uint32_t(high)) = uint32_t(*list->ItemSlot(uint32_t(low)));
      *list->ItemSlot(uint32_t(low)) = swap;
      low++;
      high--;
    }
    if (first < low - 1) {
      ListSort(list, first, low - 1);
    }
    if (!(last > high + 1)) {
      return;
    }
    first = high + 1;
  }
}

void ItemArrived(SceneryItem* item, PoolObject* object) {
  item->object = object;
  SetExpiring(object, false);
  SetVisible(item->object, false);
}

// SceneryList::LoadAll: true when all are done.
bool ListLoadAll(Guest& g, SceneryManager* manager, SceneryList* list) {
  const uint32_t pool = list->pool;
  const uint32_t queued = QueueLength(g);
  for (uint32_t i = list->done(); i < list->count(); i++) {
    SceneryItem* item = list->ItemAt(i);
    item->object = nullptr;
    for (uint32_t k = 0; k < list->key_count; k++) {
      SceneryKey* key = list->Key(k);
      if (key->area != item->area || key->model != item->model) {
        continue;
      }
      if (key->object == nullptr && queued < kLoadAllQueueLimit) {
        const int32_t index = Acquire(g, &manager->pools, pool, guest::AddressOf(&item->area));
        key->object = At<PoolObject>(LoadObject(g, &manager->pools, pool, uint32_t(index)));
        manager->last_pool = int32_t(pool);
        manager->last_index = index;
      }
      if (key->object != nullptr) {
        ItemArrived(item, key->object);
        list->done() += 1;
      }
      break;
    }
  }
  return list->done() == list->count();
}

// SceneryList::Stream: true when all are done.
bool ListStream(Guest& g, SceneryManager* manager, SceneryList* list) {
  const uint32_t pool = list->pool;
  const uint32_t queued = QueueLength(g);
  // The models' pool has more objects than are to be loaded at once.
  uint32_t room = UINT32_MAX;
  if (pool == kAreaModelPool) {
    room = KeptModels(manager, DrawDistance());
    for (const PoolObject* o = manager->pools.Pool(pool)->heads.used_list; o != nullptr && room != 0;
         o = o->next) {
      room--;
    }
  }
  for (uint32_t i = 0; i < list->count(); i++) {
    SceneryItem* item = list->ItemAt(i);
    const uint32_t key = guest::AddressOf(&item->area);
    int32_t index = Find(g, &manager->pools, pool, key);
    if (index < 0 && queued < kStreamQueueLimit && room != 0) {
      index = Acquire(g, &manager->pools, pool, key);
      if (index >= 0) {
        room--;
        LoadObject(g, &manager->pools, pool, uint32_t(index));
        manager->last_pool = int32_t(pool);
        manager->last_index = index;
      }
    }
    if (index < 0) {
      item->object = nullptr;
      continue;
    }
    ItemArrived(item, ObjectAt(&manager->pools, pool, uint32_t(index)));
  }
  return list->done() == list->count();
}

// SceneryList::ReleaseUnused: unseen objects expire after two more updates.
void ListReleaseUnused(Guest& g, SceneryManager* manager, SceneryList* list) {
  const uint32_t pool = list->pool;
  PoolObject* object = manager->pools.Pool(pool)->heads.used_list;
  while (object != nullptr) {
    if (!IsLoaded(object) || IsVisible(object)) {
      SetVisible(object, false);
    } else if (!IsExpiring(object)) {
      SetExpiring(object, true);
      object->countdown = 2;
    } else if (object->countdown > 0) {
      object->countdown -= 1;
    } else {
      object = At<PoolObject>(Release(g, &manager->pools, pool, object->index));
      continue;
    }
    object = object->next;
  }
}

// --- The configuration ---

// SceneryConfig::ModelAsset: -1 past the last model or area.
int32_t ModelAsset(const SceneryConfiguration* config, uint32_t area, uint32_t model) {
  CourseSceneryRecord* course = config->course;
  if (area >= course->area_count) {
    return -1;
  }
  const CourseArea* entry = course->Area(area);
  const uint32_t first = uint32_t(entry->first_model), last = uint32_t(entry->last_model);
  if (first <= last && model <= last - first) {
    return int32_t(first + model);
  }
  return -1;
}

// -1 past the last area. Courses keep at most kMostAreas areas (SBX's limit:
// the stock courses have five).
int32_t AreaLightsAsset(const SceneryConfiguration* config, uint32_t area) {
  CourseSceneryRecord* course = config->course;
  if (area >= game::courses::kMostAreas && area < course->area_count) {
    static bool logged = false;
    if (!logged) {
      logged = true;
      SBX_LOG_WARN("scenery: the course has {} areas; only the first {} are used", uint32_t(course->area_count),
                   game::courses::kMostAreas);
    }
    return -1;
  }
  return area < course->area_count ? int32_t(course->Area(area)->lights) : -1;
}

// -1 past the last area.
int32_t AreaModelCount(const SceneryConfiguration* config, uint32_t area) {
  CourseSceneryRecord* course = config->course;
  if (area >= course->area_count) {
    return -1;
  }
  const CourseArea* entry = course->Area(area);
  return entry->last_model - entry->first_model + 1;
}

// Mode 0 loads everything at once, so sizes add up; else the largest.
void AddSize(const SceneryConfiguration* config, int32_t& total, uint32_t size) {
  if (config->mode == 0) {
    total += int32_t(size);
  } else if (total < int32_t(size)) {
    total = int32_t(size);
  }
}

// Scenery::PoolSizes: areas count up to the first without lights.
void PoolSizes(Guest& g, u32_be area_counts[2], u32_be model_counts[2], u32_be sizes[kPoolCount],
               const SceneryConfiguration* config) {
  sizes[0] = AssetSize(g, *config->pool0_asset);
  sizes[1] = 0;

  // Course set: set file 2.
  int32_t course_set = 0;
  const int32_t set_file = config->course->set_file_2;
  if (set_file >= 0) {
    course_set += int32_t(AssetSize(g, set_file));
  }
  sizes[2] = uint32_t(course_set);

  int32_t lights = 0;
  uint32_t areas = 0;
  for (int32_t asset; (asset = AreaLightsAsset(config, areas)) >= 0; areas++) {
    AddSize(config, lights, AssetSize(g, asset));
  }
  area_counts[0] = areas;
  area_counts[1] = areas;
  sizes[3] = uint32_t(lights);

  int32_t models = 0;
  uint32_t model_count = 0;
  for (uint32_t area = 0; AreaLightsAsset(config, area) >= 0; area++) {
    const int32_t count = AreaModelCount(config, area);
    for (int32_t model = 0; model < count; model++) {
      const int32_t asset = ModelAsset(config, area, uint32_t(model));
      if (asset >= 0) {
        AddSize(config, models, AssetSize(g, asset));
        model_count++;
      }
    }
  }
  model_counts[0] = model_count;
  model_counts[1] = std::min(model_count, kMostModels);  // The game's: 16 (KeptModels).
  sizes[4] = uint32_t(models);
}

// --- The scenery manager ---

// Scenery::Init
void InitManager(SceneryManager* manager) {
  *At<u32_be>(kSceneryGlobal) = guest::AddressOf(manager);
  manager->unknown_52 = 0;
  manager->unknown_56 = 0;
  for (uint8_t& byte : manager->unknown_60) {
    byte = 0;
  }
  for (int i = 0; i < 2; i++) {
    manager->area_counts[i] = 0;
    manager->model_counts[i] = 0;
  }
  manager->pool0_object = nullptr;
  manager->course_set = nullptr;
  manager->pool0_block = 0;
  manager->model_buffer = 0;
  std::memset(&manager->areas, 0, sizeof(SceneryList));
  std::memset(&manager->models, 0, sizeof(SceneryList));
  manager->last_pool = -1;
  manager->last_index = -1;
  manager->loading = 0;
}


void SetupList(Guest& g, SceneryList* list, uint32_t pool, uint32_t count) {
  list->done() = 0;
  list->count() = 0;
  list->key_count = count;
  list->pool = pool;
  list->by_distance = AllocPhysical(g, count * uint32_t(sizeof(u32_be)));
  list->items = AllocPhysical(g, count * uint32_t(sizeof(SceneryItem)));
  list->keys = AllocPhysical(g, count * uint32_t(sizeof(SceneryKey)));
  ClearMemory(g, list->items, count * uint32_t(sizeof(SceneryItem)));
  ClearMemory(g, list->keys, count * uint32_t(sizeof(SceneryKey)));
}

// Scenery::SetupPools: pool 4's data is the archive's shared load buffer
// when that fits the largest model, else none.
void SetupPools(Guest& g, SceneryManager* manager, uint32_t configuration) {
  g_distance = {};
  *At<u32_be>(kPhysicalBytes) = 0;
  manager->pool0_block_size = 0;
  manager->pool0_block = 0;
  SceneryConfiguration* config = &manager->config;
  Memcpy(g, guest::AddressOf(config), configuration, uint32_t(sizeof(SceneryConfiguration)));
  if (config->mode == 2 && config->last_view == 0) {
    config->mode = *config->mode_2_with_one_view;
  }

  u32_be sizes[kPoolCount];
  PoolSizes(g, manager->area_counts, manager->model_counts, sizes, config);

  SetupList(g, &manager->areas, kAreaLightsPool, manager->area_counts[0]);
  SetupList(g, &manager->models, kAreaModelPool, manager->model_counts[0]);

  uint32_t area_keys = 0, model_keys = 0;
  for (uint32_t area = 0; area_keys < manager->areas.key_count; area++) {
    const int32_t lights = AreaLightsAsset(config, area);
    if (lights < 0) {
      continue;
    }
    SceneryKey* key = manager->areas.Key(area_keys++);
    key->model = 0;
    key->asset = lights;
    key->area = uint16_t(area);
    const int32_t count = AreaModelCount(config, area);
    for (int32_t model = 0; model < count; model++) {
      const int32_t asset = ModelAsset(config, area, uint32_t(model));
      if (asset >= 0) {
        SceneryKey* model_key = manager->models.Key(model_keys++);
        model_key->area = uint16_t(area);
        model_key->model = uint16_t(model);
        model_key->asset = asset;
      }
    }
  }

  // A pool the configuration leaves out keeps the previous pool's sizes and
  // counts, as the original does.
  PoolDescriptor descriptors[kPoolCount];
  uint32_t object_size = 0, object_count = 0, data_count = 0;
  const bool all_at_once = config->mode == 0;
  for (uint32_t pool = 0; pool < kPoolCount; pool++) {
    switch (pool) {
      case 0:
        if (config->has_pool0 != 0) {
          manager->pool0_block_size = sizes[0];
          object_size = 60;
          object_count = 1;
          data_count = 0;
          manager->pool0_block = AllocPhysical(g, sizes[0]);
          sizes[0] = 0;
        }
        break;
      case 1:
        if (config->has_pool1 != 0) {
          object_size = 60;
          object_count = 0;
          data_count = 0;
        }
        break;
      case kCourseSetPool:
        object_size = 3824;
        object_count = 1;
        data_count = 1;
        break;
      case kAreaLightsPool:
        object_size = 88;
        object_count = all_at_once ? manager->area_counts[0] : manager->area_counts[1];
        data_count = all_at_once ? 1 : object_count;
        break;
      case kAreaModelPool: {
        object_size = 560;
        object_count = all_at_once ? manager->model_counts[0] : manager->model_counts[1];
        data_count = all_at_once ? 1 : object_count;
        const bool fits = !(*At<u32_be>(kSharedBufferSize) < sizes[4]);
        sizes[4] = 0;
        manager->model_buffer = fits ? uint32_t(*At<u32_be>(kSharedBuffer)) : 0u;
        break;
      }
    }
    PoolDescriptor& d = descriptors[pool];
    d.index = pool;
    d.object_size = object_size;
    d.data_size = sizes[pool];
    d.object_count = object_count;
    d.data_count = data_count;
    d.factory = kMakePoolObject;
  }
  InitPools(g, &manager->pools, int32_t(kPoolCount), descriptors);
  manager->loading = 0;
}


int32_t AcquireAndLoad(Guest& g, SceneryManager* manager, uint32_t pool) {
  const int32_t index = Acquire(g, &manager->pools, pool, 0);
  LoadObject(g, &manager->pools, pool, uint32_t(index));
  return index;
}



void FreeIfSet(Guest& g, uint32_t block) {
  if (block != 0) {
    FreePhysical(g, block);
  }
}

void ReleaseList(Guest& g, SceneryList* list) {
  FreeIfSet(g, list->keys);
  FreeIfSet(g, list->items);
  FreeIfSet(g, list->by_distance);
  ClearMemory(g, guest::AddressOf(list), uint32_t(sizeof(SceneryList)));
}

// Scenery::UnloadPools
void UnloadPools(Guest& g, SceneryManager* manager) {
  ShutdownPools(g, &manager->pools);
  manager->model_buffer = 0;
  manager->pool0_block_size = 0;
  if (manager->pool0_block != 0) {
    FreePhysical(g, manager->pool0_block);
    manager->pool0_block = 0;
  }
  ReleaseList(g, &manager->models);
  ReleaseList(g, &manager->areas);
}

// Scenery::Unload
void Unload(Guest& g, SceneryManager* manager) {
  if (manager->visible_areas != 0) {
    FreePhysical(g, manager->visible_areas);
    manager->visible_areas = 0;
  }
  UnloadPools(g, manager);
}


// --- The course set ---

void InitModelList(ModelList* list) {
  list->models.Reset();
  list->count = 0;
}

void InitLists(CourseParts* parts) {
  InitModelList(&parts->list_464);
  InitModelList(&parts->list_1000);
  for (ModelList& list : parts->lists_1532) {
    InitModelList(&list);
  }
  InitModelList(&parts->point_list.list);
  parts->point_list.animations = 0;
  parts->point_list.texture_provider = 0;
  parts->point_list.first_group = 0;
  parts->point_list.point_buffer_count = 0;
}

// CourseSet::InitParts
void InitParts(Guest& g, CourseParts* parts) {
  game::XprConstruct(&parts->xpr);
  game::ModelConstruct(g, &parts->model);
  InitLists(parts);
}

// CourseSet::CourseSet
void ConstructCourseSet(Guest& g, CourseSet* set, uint32_t own_size, uint32_t data_size,
                        uint32_t index) {
  ConstructPoolObject(&set->object, own_size, data_size, index);
  set->object.vtable = kCourseSetVtable;
  InitParts(g, &set->parts);
  set->set_files[0] = 0;
  set->set_files[1] = 0;
  set->parts.area_file = 0;
  set->parts.animations = nullptr;
  set->parts.light_groups = 0;
  InitLists(&set->parts);
}

// CourseSet::Load: set file 1 gets a block of its own, set file 2 the
// object's data; the last one calls back CourseSet::OnLoaded.
void LoadCourseSet(Guest& g, CourseSet* set) {
  const CourseSceneryRecord* course = Manager()->config.course;
  game::LoadCourseOptions(course->set_file_2);
  ClearLoadFlags(&set->object);
  set->parts.area_file = 0;
  set->parts.animations = nullptr;

  const int32_t assets[2] = {course->set_file_1, course->set_file_2};
  int last = 0;
  for (int i = 0; i < 2; i++) {
    if (assets[i] < 0) {
      set->set_files[i] = 0;
      continue;
    }
    last = i;
    const uint32_t size = AssetSize(g, assets[i]);
    set->set_files[i] = i == 0 ? AllocPhysical(g, size) : AllocData(&set->object.data, size);
  }
  for (int i = 0; i < 2; i++) {
    if (assets[i] >= 0) {
      ArchiveLoad(g, assets[i], set->set_files[i], i == last ? kCourseSetOnLoaded : 0u,
                  guest::AddressOf(set));
    }
  }
}

// 0 also for no container.
uint32_t EntryOf(uint32_t file, uint32_t index, bool skip_empty) {
  if (file == 0) {
    return 0;
  }
  return guest::AddressOf(At<DataFile>(file)->Entry(index, skip_empty));
}

// CourseSet::Parse: set file 1 (0 the XPR, 1 the model, 2 to 6 model lists,
// 7 a point list) and set file 2 (0 the areas, 1 the texture animations, 2
// the light groups).
void ParseCourseSet(Guest& g, CourseSet* set) {
  const uint32_t file_1 = set->set_files[0];
  if (const uint32_t xpr = EntryOf(file_1, 0, true); xpr != 0) {
    game::XprConstruct(&set->parts.xpr);
    texture_library::CreateXpr(g, &set->parts.xpr, xpr);  // XPR::Create (wrapped)
  }
  if (const uint32_t model = EntryOf(file_1, 1, true); model != 0) {
    game::ModelConstruct(g, &set->parts.model);
    game::ModelLoad(g, &set->parts.model, EntryOf(model, 0, false), 0);
  }
  ModelList* lists[] = {&set->parts.list_464, &set->parts.list_1000, &set->parts.lists_1532[0],
                        &set->parts.lists_1532[1], &set->parts.lists_1532[2]};
  for (uint32_t i = 0; i < 5; i++) {
    if (const uint32_t entry = EntryOf(file_1, 2 + i, true); entry != 0) {
      game::ModelListLoad(g, lists[i], At<DataFile>(entry));
    }
  }
  if (const uint32_t entry = EntryOf(file_1, 7, true); entry != 0) {
    game::PointListLoad(g, &set->parts.point_list, At<DataFile>(entry));
  }

  const uint32_t file_2 = set->set_files[1];
  if (const uint32_t areas = EntryOf(file_2, 0, true); areas != 0) {
    set->parts.area_file = areas;
  }
  if (const uint32_t animations = EntryOf(file_2, 1, true); animations != 0) {
    set->parts.animations = At<AnimationSet>(animations);
  }
  if (const uint32_t groups = EntryOf(file_2, 2, true); groups != 0) {
    set->parts.light_groups = groups;
  }
}

// CourseSet::OnLoaded
void CourseSetLoaded(Guest& g, CourseSet* set) {
  ParseCourseSet(g, set);
  FreePhysical(g, set->set_files[0]);
  MarkLoaded(&set->object);
}

// CourseSet::Reset
void ResetCourseSet(Guest& g, CourseSet* set) {
  game::XprFree(g, &set->parts.xpr);
  game::ModelRelease(g, &set->parts.model);
  game::ModelListRelease(g, &set->parts.list_464);
  game::ModelListRelease(g, &set->parts.list_1000);
  for (ModelList& list : set->parts.lists_1532) {
    game::ModelListRelease(g, &list);
  }
  game::ModelListRelease(g, &set->parts.point_list.list);
  ResetObject(&set->object);
}

// --- The areas' lights and models ---

int32_t KeyAsset(SceneryList* list, uint16_t area, uint16_t model) {
  for (uint32_t i = 0; i < list->key_count; i++) {
    const SceneryKey* key = list->Key(i);
    if (key->area == area && key->model == model) {
      return key->asset;
    }
  }
  return -1;
}

uint16_t KeyArea(const u32_be& key) { return uint16_t(uint32_t(key) >> 16); }
uint16_t KeyModel(const u32_be& key) { return uint16_t(uint32_t(key)); }

// AreaLights::Load
void LoadAreaLights(Guest& g, AreaLights* lights) {
  SceneryManager* manager = Manager();
  ClearLoadFlags(&lights->object);
  lights->light_set = 0;
  const int32_t asset = KeyAsset(&manager->areas, KeyArea(lights->key), KeyModel(lights->key));
  const uint32_t data = AllocData(&lights->object.data, AssetSize(g, asset));
  ArchiveLoad(g, asset, data, kAreaLightsOnLoaded, guest::AddressOf(lights));
}

// AreaLights::Parse
void ParseAreaLights(AreaLights* lights) {
  if (const uint32_t set = EntryOf(lights->object.data.start, 0, true); set != 0) {
    lights->light_set = set;
  }
}

// AreaModel::AreaModel
void ConstructAreaModel(Guest& g, AreaModel* area, uint32_t own_size, uint32_t data_size,
                        uint32_t index) {
  ConstructPoolObject(&area->object, own_size, data_size, index);
  area->object.vtable = kAreaModelVtable;
  game::ModelConstruct(g, &area->model.model);
  area->model.model.vtable = SceneryModel::kVtable;
  game::XprConstruct(&area->xpr);
  area->links.model = nullptr;
  area->links.xpr = nullptr;
}

// AreaModel::Load
void LoadAreaModel(Guest& g, AreaModel* area) {
  SceneryManager* manager = Manager();
  ClearLoadFlags(&area->object);
  area->links.model = nullptr;
  area->links.xpr = nullptr;
  const int32_t asset = KeyAsset(&manager->models, KeyArea(area->key), KeyModel(area->key));
  ArchiveLoad(g, asset, manager->model_buffer, kAreaModelOnLoaded, guest::AddressOf(area));
}

// AreaModel::Parse: entry 0 is the model, entry 1 the XPR.
void ParseAreaModel(Guest& g, AreaModel* area) {
  const uint32_t buffer = Manager()->model_buffer;
  const uint32_t model = EntryOf(buffer, 0, true);
  const uint32_t xpr = EntryOf(buffer, 1, true);
  if (model != 0) {
    game::ModelLoad(g, &area->model.model, model, 0);
    area->links.model = &area->model;
  } else {
    area->links.model = nullptr;
  }
  if (xpr != 0) {
    texture_library::CreateXpr(g, &area->xpr, xpr);  // XPR::Create (wrapped)
    area->links.xpr = &area->xpr;
  } else {
    area->links.xpr = nullptr;
  }
}

// AreaModel::Reset
void ResetAreaModel(Guest& g, AreaModel* area) {
  if (area->links.model != nullptr) {
    game::ModelRelease(g, &area->links.model->model);
    area->links.model = nullptr;
  }
  if (area->links.xpr != nullptr) {
    game::XprFree(g, area->links.xpr);
    area->links.xpr = nullptr;
  }
  ResetObject(&area->object);
}

// Scenery::MakePoolObject: the pools' factory.
void MakePoolObject(Guest& g, uint32_t pool, uint32_t address, uint32_t own_size,
                    uint32_t data_size, uint32_t index) {
  if (address == 0) {
    return;
  }
  switch (pool) {
    case 0:
    case 1: {
      SceneryPoolObject* object = At<SceneryPoolObject>(address);
      ConstructPoolObject(&object->object, own_size, data_size, index);
      object->object.vtable = pool == 0 ? kPool0Vtable : kPool1Vtable;
      object->unknown_56 = 0;
      break;
    }
    case kCourseSetPool:
      ConstructCourseSet(g, At<CourseSet>(address), own_size, data_size, index);
      break;
    case kAreaLightsPool: {
      AreaLights* lights = At<AreaLights>(address);
      ConstructPoolObject(&lights->object, own_size, data_size, index);
      lights->object.vtable = kAreaLightsVtable;
      game::XprConstruct(&lights->parts.xpr);
      break;
    }
    case kAreaModelPool:
      ConstructAreaModel(g, At<AreaModel>(address), own_size, data_size, index);
      break;
  }
}

// --- Texture animations ---

// Animation::Advance
void AdvanceAnimation(Animation* a) {
  if (a->frame > a->last_frame) {
    a->frame = 0;
    a->key = 0;
  }
  const int32_t next = a->key + 1;
  if (next < a->key_count && !(a->frame < *a->KeyFrame(next))) {
    a->key = next;
  }
  a->frame += 1;
}

// AnimationSet::Advance
void AdvanceAnimations(AnimationSet* set) {
  for (int32_t i = 0; i < int32_t(uint32_t(set->count)); i++) {
    AdvanceAnimation(set->Entry(uint32_t(i)));
  }
}

// --- What the cameras see (Scenery::Update, every update) ---

constexpr uint32_t kPassRecords = 0x825F2F08;
constexpr int kPassRecordCount = 14;

// The collects' constants: how far past the far distance an area
// (0x820029F8) or a model (0x82002534) may be, 0x82001BDC and 0x82002A70.
constexpr float kAreaMargin = 70.0f;
constexpr float kModelMargin = 50.0f;
constexpr float kHalf = 0.5f;
constexpr float kFarthest = 3.40282347e+38f;

game::Viewport* ViewportAt(uint32_t view) {
  return At<game::Viewports>(*At<u32_be>(game::kViewports))->players[view];
}

// The mask bits of `player`'s enabled camera passes.
uint32_t PassMask(int32_t player) {
  uint32_t mask = 0;
  for (int i = 0; i < kPassRecordCount; i++) {
    const game::ScenePassRecord* record = guest::Element<game::ScenePassRecord>(kPassRecords, uint32_t(i));
    if (player == record->player &&
        guest::Element<game::CameraPass>(game::kCameraPasses, uint32_t(int32_t(record->pass)))->enabled != 0) {
      mask |= record->mask;
    }
  }
  return mask;
}

// Corners 0 and 2 are the least and greatest x and z.
bool Inside(float x, float z, const game::Vector* corners) {
  return !(x < corners[0].x) && !(x > corners[2].x) && !(z < corners[0].z) && !(z > corners[2].z);
}

// From a place to the box itself (the game goes by its corners, which a long
// model beside the camera can have far away).
float BoxDistance(float x, float z, const game::Vector* corners) {
  const float dx = std::max({float(corners[0].x) - x, x - float(corners[2].x), 0.0f});
  const float dz = std::max({float(corners[0].z) - z, z - float(corners[2].z), 0.0f});
  return std::sqrt(dx * dx + dz * dz);
}

float CornerDistance(const game::Vector& corner, float x, float z) {
  const float dx = corner.x - x;
  const float dz = corner.z - z;
  return std::sqrt(float(std::fma(dz, dz, dx * dx)));
}

// The collects' frames: the corners are copied in at +80.
struct CornersFrame {
  uint8_t unknown_0[80];
  game::Vector corners[4];
};
GUEST_OFFSET(CornersFrame, corners, 80);

// Scalar float math runs without flush-to-zero; recompiled vector code
// turns it on.
void ScalarFloats(Guest& g) { g.ctx.fpscr.disableFlushMode(); }

game::Vector* CopyCorners(Guest& g, CornersFrame* f, const game::Vector* corners) {
  for (game::Vector& corner : f->corners) {
    corner.w = 1.0f;
  }
  Memcpy(g, guest::AddressOf(f->corners), guest::AddressOf(corners), uint32_t(sizeof(f->corners)));
  ScalarFloats(g);
  return f->corners;
}

game::SceneryAreaEntry* AreaEntry(SceneryManager* manager, uint32_t area) {
  const uint32_t file = manager->course_set->parts.area_file;
  return At<game::SceneryAreaEntry>(guest::AddressOf(At<DataFile>(file)->Entry(area, false)));
}

// Scenery::CollectAreas: an area's distance is 0 with the eye inside it,
// half the far distance when the eye moved that far one of four ways is
// inside, else the nearest corner.
void CollectAreas(Guest& g, SceneryManager* manager, uint32_t view, game::Viewport* viewport) {
  guest::StackFrame frame(g.ctx, 288);
  CornersFrame* f = At<CornersFrame>(frame.Local(0));
  ScalarFloats(g);
  const float far = viewport->views[0].unknown_72;
  const float limit = far + kAreaMargin;
  const uint32_t file = manager->course_set->parts.area_file;
  const uint32_t count = At<DataFile>(file)->count;
  for (uint32_t area = 0; area < count; area++) {
    game::SceneryAreaEntry* entry = AreaEntry(manager, area);
    float nearest = kFarthest;
    const game::Vector* corners = CopyCorners(g, f, entry->corners);
    const float x = viewport->eye.x;
    if (Inside(x, viewport->eye.z, corners)) {
      nearest = 0.0f;
    } else {
      const float z = viewport->eye.z;
      const float half = far * kHalf;
      for (int k = 0; k < 4; k++) {
        const float moved_x = x + ((k & 1) != 0 ? half : -half);
        const float moved_z = z + ((k & 2) != 0 ? half : -half);
        if (Inside(moved_x, moved_z, corners)) {
          nearest = half;
          break;
        }
        const float d = CornerDistance(corners[k], x, z);
        if (!(d > nearest)) {
          nearest = d;
        }
      }
    }
    if (limit < nearest) {
      continue;
    }
    ListAdd(&manager->areas, nearest, area, 0, PassMask(int32_t(view)));
  }
}

// Scenery::CollectModels. With a draw distance, the models within it.
void CollectModels(Guest& g, SceneryManager* manager, uint32_t view, game::Viewport* viewport) {
  guest::StackFrame frame(g.ctx, 320);
  CornersFrame* f = At<CornersFrame>(frame.Local(0));
  ScalarFloats(g);
  const float draw_distance = DrawDistance();
  const float limit =
      draw_distance > 0.0f ? draw_distance : viewport->views[0].unknown_72 + kModelMargin;
  SceneryList* areas = &manager->areas;
  for (uint32_t i = 0; i < areas->count(); i++) {
    const uint16_t area = areas->ItemAt(i)->area;
    game::SceneryAreaEntry* entry = AreaEntry(manager, area);
    if (entry == nullptr) {
      continue;  // (The original reads guest address 0 as the count.)
    }
    for (uint32_t m = 0, n = entry->model_count; m < n; m++) {
      game::SceneryModelBounds* bounds = entry->Model(m);
      const uint32_t model = bounds->model;
      float nearest = kFarthest;
      const game::Vector* corners = CopyCorners(g, f, bounds->corners);
      const float x = viewport->eye.x, z = viewport->eye.z;
      for (int k = 0; k < 4; k++) {
        const float d = CornerDistance(corners[k], x, z);
        if (!(d > nearest)) {
          nearest = d;
        }
      }
      if (draw_distance > 0.0f) {
        nearest = BoxDistance(x, z, corners);
      }
      if (limit < nearest) {
        continue;
      }
      if (Inside(x, z, corners)) {
        nearest = 0.0f;
      }
      const uint32_t mask = PassMask(int32_t(view));
      if (mask != 0) {
        ListAdd(&manager->models, nearest, area, model, mask);
      }
    }
  }
}

// Scenery::LimitLargeModels: when more models are listed than are kept,
// large ones kept past the 6th (11th with two views) swap with the next
// listed one that isn't large. Large is a model number from a per-area
// threshold: SceneryAreas' (the stock five for every place, as the
// original's table; an area past the rows has no large models).
void LimitLargeModels(SceneryManager* manager, uint32_t keep) {
  SceneryList* list = &manager->models;
  const uint32_t count = list->count();
  const uint32_t allowed = manager->config.last_view == 1 ? 10 : 5;
  if (!(count > keep) || keep == 0) {
    return;
  }
  // The thresholds of this course's place, read once a call.
  const int32_t place = game::courses::PlaceOfRecord(uint32_t(manager->config.course.address));
  std::vector<uint32_t> large_from;
  auto large = [&](const SceneryItem* item) {
    const uint32_t area = uint32_t(item->area);
    while (large_from.size() <= area) {
      large_from.push_back(game::courses::LargeModelsFrom(place, uint32_t(large_from.size())));
    }
    return !(large_from[area] > uint32_t(item->model));
  };
  uint32_t larges = 0;
  for (uint32_t i = 0; i < keep; i++) {
    if (!large(list->ItemAt(i))) {
      continue;
    }
    if (!(allowed < larges)) {
      larges++;
      continue;
    }
    for (uint32_t j = i + 1; j < count - 1; j++) {
      if (!large(list->ItemAt(j))) {
        const uint32_t swap = *list->ItemSlot(j);
        *list->ItemSlot(j) = uint32_t(*list->ItemSlot(i));
        *list->ItemSlot(i) = swap;
        break;
      }
    }
  }
}

void SortAndCut(SceneryList* list, uint32_t keep, SceneryManager* manager, bool limit_large) {
  const uint32_t count = list->count();
  if (!(count > 1)) {
    return;
  }
  ListSort(list, 0, int32_t(count - 1));
  if (limit_large) {
    LimitLargeModels(manager, keep);
  }
  if (list->count() > keep) {
    list->count() = keep;
  }
}


// --- Scenery::DrawArea (each pass, each visible area) ---

void RecordHeadlightProjectors(Guest& g, game::SceneryDrawPass* pass);

// Draw keys the model draws read.
constexpr uint32_t kDrawKind = 0x8296DD68;    // 163 for the scenery.
constexpr uint32_t kDrawKey = 0x8296DD6C;
constexpr uint32_t kDrawKey2 = 0x8296DD60;
constexpr uint32_t kDepthKey2 = 0x8296DD58;
constexpr uint32_t kDepthKey = 0x8296DD5C;
constexpr uint32_t kSceneView = 0x8264EA00;   // A Matrix: the pass's view.
constexpr uint32_t kSceneryDrawKind = 163;
constexpr uint32_t kLightsBit = 0x400;  // Pass mask bit: draw the areas' lights.

// DrawArea's frame; the world matrix is the identity.
struct DrawAreaFrame {
  uint8_t unknown_0[80];
  game::Matrix scratch;
  game::Matrix view_projection;
  game::Matrix world;
  uint8_t unknown_272[128];
};
GUEST_OFFSET(DrawAreaFrame, view_projection, 144);
GUEST_OFFSET(DrawAreaFrame, world, 208);
GUEST_SIZE(DrawAreaFrame, 400);

// CameraPass::type: 0 to 2 are the main passes, 10, 13 and 16 shadow passes.
bool IsShadowPass(int32_t kind) { return kind == 10 || kind == 13 || kind == 16; }

// PostEffects::Get's result; a pass is skipped while +52 is set.
struct PostEffectHead {
  uint8_t unknown_0[52];
  u32_be unknown_52;
};

// The depth pass after a main pass's colors, for post effects 3, 7 and 11.
void DrawAfterDepth(Guest& g, game::Model* model, DrawAreaFrame* f, int32_t kind) {
  static constexpr struct {
    int32_t kind;
    uint32_t effect, key;
  } kDepths[] = {{0, 3, 116}, {1, 7, 116}, {2, 11, 119}};
  for (const auto& depth : kDepths) {
    if (kind != depth.kind) {
      continue;
    }
    const PostEffectHead* effect =
        At<PostEffectHead>(debug::GetPostEffect(g, depth.effect));  // PostEffects::Get
    if (effect == nullptr || effect->unknown_52 != 0) {
      continue;
    }
    *At<u32_be>(kDepthKey) = depth.key;
    *At<u32_be>(kDepthKey2) = depth.key;
    for (int32_t shape = 0; shape < int32_t(uint32_t(model->shape_count)); shape++) {
      game::ModelDrawShapeDepth(g, model, &f->view_projection, &f->world, uint32_t(shape), 0, 0, 1);
    }
  }
}

// The shadows of a ported course's cutouts (SceneryDrawCutoutDepth), with the
// textures where the main passes have them.
void DrawCutoutShadows(Guest& g, SceneryManager* manager, SceneryModel* model, XPR* xpr,
                       DrawAreaFrame* f) {
  CourseSet* set = manager->course_set;
  uint32_t slot = 1;
  if (set->parts.animations.address != 0) {
    g.CallVirtual(&manager->textures, game::XPRList::kSetSlot, 1, &set->parts.xpr);  // TextureProvider::Set
    slot = 2;
  }
  g.CallVirtual(&manager->textures, game::XPRList::kSetSlot, slot, xpr);
  model->model.texture_provider = &manager->textures;
  for (int32_t shape = 0; shape < int32_t(uint32_t(model->model.shape_count)); shape++) {
    game::SceneryDrawCutoutDepth(g, model, &f->view_projection, &f->world, uint32_t(shape));
  }
}

// Scenery::DrawArea: the course set's XPR takes texture slot 1 while it has
// animations, the model's own XPR the next.
void DrawArea(Guest& g, SceneryManager* manager, game::SceneryDrawPass* pass, SceneryArea* area) {
  guest::StackFrame frame(g.ctx, 400);
  DrawAreaFrame* f = At<DrawAreaFrame>(frame.Local(0));
  CourseSet* set = manager->course_set;
  if ((pass->mask & manager->pass_mask & area->mask) == 0) {
    return;
  }
  RecordHeadlightProjectors(g, pass);
  game::CameraPass* camera = guest::Element<game::CameraPass>(game::kCameraPasses, uint32_t(int32_t(pass->camera_pass)));
  f->view_projection.right.w = 1.0f;
  f->view_projection.up.w = 1.0f;
  f->view_projection.forward.w = 1.0f;
  f->view_projection.position.w = 1.0f;
  f->scratch.right = {1.0f, 0.0f, 0.0f, 0.0f};
  f->scratch.up = {0.0f, 1.0f, 0.0f, 0.0f};
  f->scratch.forward = {0.0f, 0.0f, 1.0f, 0.0f};
  f->scratch.position = {0.0f, 0.0f, 0.0f, 1.0f};
  f->world = f->scratch;
  game::MatrixCopy(g, &f->view_projection, &camera->view_projection);  // Matrix::Copy
  *At<u32_be>(kDrawKind) = kSceneryDrawKind;
  *At<u32_be>(kDrawKey) = pass->key;
  *At<u32_be>(kDrawKey2) = pass->key_2;
  game::MatrixCopy(g, At<game::Matrix>(kSceneView), &camera->view);  // Matrix::Copy

  for (uint32_t i = 0, count = area->model_count; i < count; i++) {
    AreaModel* area_model = At<AreaModel>(area->models[i]);
    if (IsShadowPass(camera->type)) {
      *At<u32_be>(kDepthKey2) = pass->key_2;
      *At<u32_be>(kDepthKey) = pass->key;
      SceneryModel* model = area_model->links.model;
      if (model == nullptr) {
        continue;
      }
      for (int32_t shape = 0; shape < int32_t(uint32_t(model->model.shape_count)); shape++) {
        game::ModelDrawShapeDepth(g, &model->model, &f->view_projection, &f->world, uint32_t(shape),
                                  0, 1, 1);
      }
      if (area_model->links.xpr != nullptr) {
        DrawCutoutShadows(g, manager, model, area_model->links.xpr, f);
      }
      continue;
    }
    const uint32_t animations = set->parts.animations.address;
    SceneryModel* model = area_model->links.model;
    if (model == nullptr) {
      continue;  // (The original draws through guest address 0.)
    }
    uint32_t slot = 1;
    game::SceneryModelResetDrawState(model);
    if (animations != 0) {
      g.CallVirtual(&manager->textures, game::XPRList::kSetSlot, 1, &set->parts.xpr);  // TextureProvider::Set
      slot = 2;
    }
    model->animations = animations;
    if (area_model->links.xpr != nullptr) {
      g.CallVirtual(&manager->textures, game::XPRList::kSetSlot, slot, area_model->links.xpr);
    }
    model->model.texture_provider = &manager->textures;
    const int32_t pass_kind = camera->type;
    const uint32_t main_view = pass_kind == 0 ? 1 : 0;
    const uint32_t flags = (pass_kind == 0 || pass_kind == 1 || pass_kind == 2) ? 0 : 28;
    for (int32_t shape = 0; shape < int32_t(uint32_t(model->model.shape_count)); shape++) {
      game::SceneryModelDrawShape(g, model, &f->view_projection, &f->world, uint32_t(shape),
                                  main_view, nullptr, nullptr, flags);
    }
    DrawAfterDepth(g, &model->model, f, camera->type);
  }

  if ((manager->pass_mask & kLightsBit) == 0 || IsShadowPass(camera->type)) {
    return;
  }
  const uint32_t light_set = area->lights->light_set;
  if (light_set == 0) {
    return;
  }
  game::SetBillboardPass(pass, pass->camera, pass->key_2);
  DataFile* groups = At<DataFile>(light_set);
  for (uint32_t i = 0; i < groups->count; i++) {
    const uint32_t group = guest::AddressOf(groups->Entry(i, false));
    game::LightGroupsDraw(g, guest::AddressOf(pass), group, guest::AddressOf(&set->parts.xpr),
                          set->parts.animations.address);
  }
}

// --- Scenery::DrawSetLists (each pass) ---

// For the point lists' light setting.
constexpr uint32_t kRaceProgressHolder = 0x826C7D90;

// DrawSetLists' frame; the world matrix is the identity.
struct DrawSetListsFrame {
  uint8_t unknown_0[80];
  game::Matrix world;
  DrawRange range_c;
  DrawRange range_b;
  DrawRange range_a;
  game::Matrix view_projection;
  uint8_t unknown_256[128];
};
GUEST_OFFSET(DrawSetListsFrame, world, 80);
GUEST_OFFSET(DrawSetListsFrame, range_c, 144);
GUEST_OFFSET(DrawSetListsFrame, range_b, 160);
GUEST_OFFSET(DrawSetListsFrame, range_a, 176);
GUEST_OFFSET(DrawSetListsFrame, view_projection, 192);
GUEST_SIZE(DrawSetListsFrame, 384);

using game::Identity;

// Before each list.
void ResetSetListsMatrices(Guest& g, DrawSetListsFrame* f, game::CameraPass* camera) {
  f->world = Identity();
  Memcpy(g, guest::AddressOf(&f->view_projection), guest::AddressOf(&camera->view_projection),
         uint32_t(sizeof(game::Matrix)));
}

SceneryModel* ListModel(ModelList* list, uint32_t index) {
  return At<SceneryModel>(*list->models.ItemAtPosition(index));
}

// The range constants are from 0x820027CC and 0x820067DC.
void DrawListModel(Guest& g, SceneryManager* manager, uint32_t animations, SceneryModel* model,
                   DrawSetListsFrame* f, DrawRange* range, bool reset) {
  if (reset) {
    game::SceneryModelResetDrawState(model);
  }
  model->model.texture_provider = &manager->textures;
  model->animations = animations;
  range->near = 10000.0f;
  range->far = 50000.0f;
  range->unknown_8 = 0.0f;
  range->unknown_12 = 0.0f;
  game::SceneryModelDrawShape(g, model, &f->view_projection, &f->world, 0, 0, nullptr, range, 0);
}

// Scenery::DrawSetLists
void DrawSetLists(Guest& g, SceneryManager* manager, game::SceneryDrawPass* pass) {
  guest::StackFrame frame(g.ctx, 384);
  DrawSetListsFrame* f = At<DrawSetListsFrame>(frame.Local(0));
  CourseSet* set = manager->course_set;
  CourseParts& parts = set->parts;
  game::CameraPass* camera =
      guest::Element<game::CameraPass>(game::kCameraPasses, uint32_t(int32_t(pass->camera_pass)));
  for (game::Matrix* m : {&f->world, &f->view_projection}) {
    m->right.w = 1.0f;
    m->up.w = 1.0f;
    m->forward.w = 1.0f;
    m->position.w = 1.0f;
  }
  const uint32_t animations = parts.animations.address;
  g.CallVirtual(&manager->textures, game::XPRList::kSetSlot, 1, &parts.xpr);  // TextureProvider::Set
  *At<u32_be>(kDrawKey) = pass->key;
  *At<u32_be>(kDrawKey2) = pass->key_2;
  game::MatrixCopy(g, At<game::Matrix>(kSceneView), &camera->view);  // Matrix::Copy

  ModelList* all = &parts.lists_1532[0];
  ResetSetListsMatrices(g, f, camera);
  for (int32_t i = 0; i < all->count; i++) {
    DrawListModel(g, manager, animations, ListModel(all, uint32_t(i)), f, &f->range_a, false);
  }

  ModelList* b = &parts.lists_1532[1];
  ResetSetListsMatrices(g, f, camera);
  for (int32_t i = 0; i < b->count; i++) {
    if (game::ModelListIsBEntryOn(uint32_t(i))) {
      DrawListModel(g, manager, animations, ListModel(b, uint32_t(i)), f, &f->range_b, true);
    }
  }

  ModelList* c = &parts.lists_1532[2];
  if (c->count > 0) {
    ResetSetListsMatrices(g, f, camera);
    for (int32_t i = 0; i < c->count; i++) {
      if (game::ModelListIsCEntryOn(g, uint32_t(i))) {
        DrawListModel(g, manager, animations, ListModel(c, uint32_t(i)), f, &f->range_c, true);
      }
    }
  }

  PointList* points = &parts.point_list;
  if (points->point_buffer_count > 0) {
    ResetSetListsMatrices(g, f, camera);
    for (int32_t i = 0; i < points->point_buffer_count; i++) {
      if (!game::PointListIsEntryOn(i)) {
        continue;
      }
      game::RaceProgress* progress = At<game::RaceProgress>(*At<u32_be>(kRaceProgressHolder));
      game::RaceLightSettings* lights =
          At<game::RaceLightSettings>(guest::AddressOf(&progress->entry));
      points->texture_provider = guest::AddressOf(&manager->textures);
      points->animations = animations;
      points->first_group =
          guest::Element<game::RaceLightSetting>(guest::AddressOf(lights->settings),
                                                 uint32_t(int32_t(lights->current)))->value;
      game::PointListDraw(g, points, uint32_t(i), guest::AddressOf(camera));
    }
  }
}

// --- Scenery::RecordHeadlightProjectors (each area drawn, each pass) ---

constexpr uint32_t kCarScene = 0x826B2B24;      // Holds the car scene.
// The headlights' eight slots in six arrays.
constexpr uint32_t kLightPositions = 0x8296DE40;
constexpr uint32_t kLightBeams = 0x8296DEC0;
constexpr uint32_t kLightColors = 0x8296DF40;
constexpr uint32_t kLightColors2 = 0x8296DFC0;
constexpr uint32_t kLightDirections = 0x8296E040;
constexpr uint32_t kLightExtras = 0x8296E0C0;
constexpr int kLightSlots = 8;
constexpr int kProjectorSlots = 5;
constexpr uint32_t kSceneViewCenter = 0x8264EA60;  // A Vector.
constexpr uint32_t kSceneEye = 0x8264EA40;         // A Vector.
constexpr int32_t kMirrorPass = 2;  // Its headlights 0 and 1 trade slots.
// The projector's near distance and the reach (0x82001F94, 0x82002F88).
constexpr float kProjectorNear = 0.1f;
constexpr float kProjectorFar = 300.0f;
// Render queue keys.
constexpr uint32_t kProjectorKeyMirror = 371;
constexpr uint32_t kProjectorKey = 150;

// RecordHeadlightProjectors' frame, at the original's offsets.
struct HeadlightsFrame {
  uint8_t unknown_0[80];
  game::Vector away;       // The beam's direction, negated.
  game::Vector direction;  // `away` normalized.
  game::Vector position;   // The lamp in world space.
  game::Vector up;         // Turned by each car's matrix in turn.
  game::Vector beam;       // In world space.
  game::Vector color;
  game::Vector color_2;
  game::Vector target;
  game::Vector lamp_offset;
  game::Vector beam_shape;
  game::Vector extra;
  game::Matrix transform;  // The car's; position row cleared after the lamp's.
  game::Vector car_beam;  // Scene model's beam (sub_820DA790).
  game::Matrix projector;
  game::Vector out_400;
  game::Vector out_416;
  game::Vector out_432;
  uint8_t unknown_448[192];
};
GUEST_OFFSET(HeadlightsFrame, away, 80);
GUEST_OFFSET(HeadlightsFrame, beam, 144);
GUEST_OFFSET(HeadlightsFrame, target, 192);
GUEST_OFFSET(HeadlightsFrame, transform, 256);
GUEST_OFFSET(HeadlightsFrame, car_beam, 320);
GUEST_OFFSET(HeadlightsFrame, projector, 336);
GUEST_OFFSET(HeadlightsFrame, out_400, 400);
GUEST_SIZE(HeadlightsFrame, 640);

game::Vector* Slot(uint32_t array, int slot) { return guest::Element<game::Vector>(array, uint32_t(slot)); }

void SetVector(game::Vector& v, float x, float y, float z, float w) {
  v.x = x;
  v.y = y;
  v.z = z;
  v.w = w;
}

// The vector unit's normalize, flush-to-zero turned on and left on; 0 stays 0.
game::Vector NormalizeVector(Guest& g, const game::Vector& v) {
  g.ctx.fpscr.enableFlushModeUnconditional();
  return game::vu::Normalized(v);
}

void Transform(Guest& g, game::Vector* out, game::Matrix* m, game::Vector* v) {
  game::VectorTransform(g, out, m, v);  // Vector::Transform
}

// The original fetches it before every command list call.
uint32_t Commands(Guest& g) {
  const uint32_t manager = *At<u32_be>(game::kRenderManager);
  const uint32_t device = g.CallVirtual(At<uint8_t>(manager), game::RenderManagerSlots::kScene);
  return g.CallVirtual(At<uint8_t>(device), game::RenderSceneSlots::kCommandList);
}

struct CommandHeader5 {
  uint8_t unknown_0[2];
  guest::u16_be kind;
  u32_be unknown_4;
};
struct VertexConstantCommand {
  u32_be command;  // 7
  u32_be count;    // 4
  u32_be target;   // The matrix's four vertex constants.
};
struct EndCommand {
  u32_be command;  // 36
  u32_be unknown_4;
  u32_be unknown_8;
};

// A light slot for tick replay: carried by its car, so the frames between
// ticks move it with the car in every draw that takes it.
void NoteLightVector(const game::Vector& v, const game::Vector& light, bool point) {
  const float value[4] = {v.x, v.y, v.z, v.w};
  const float place[3] = {light.x, light.y, light.z};
  subtick::TickTags_NoteLightVector(value, place, point);
}

void RecordProjector(Guest& g, HeadlightsFrame* f, game::CarSceneHeadlights* scene, int slot,
                     int32_t camera_pass) {
  ScalarFloats(g);
  f->projector.right.w = 1.0f;
  f->projector.up.w = 1.0f;
  f->projector.forward.w = 1.0f;
  f->projector.position.w = 1.0f;
  f->target.x = f->position.x - f->direction.x;
  f->target.y = f->position.y - f->direction.y;
  f->target.z = f->position.z - f->direction.z;
  f->target.w = 1.0f;
  game::ProjectorBuild(g, &f->projector, &f->position, &f->target, &f->up, double(float(scene->extra.w)), 1.0,
                       double(kProjectorNear), double(kProjectorFar));
  {
    const game::Vector* rows[4] = {&f->projector.right, &f->projector.up, &f->projector.forward,
                                   &f->projector.position};
    float values[16];
    for (int r = 0; r < 4; r++) {
      values[4 * r] = rows[r]->x;
      values[4 * r + 1] = rows[r]->y;
      values[4 * r + 2] = rows[r]->z;
      values[4 * r + 3] = rows[r]->w;
    }
    const float place[3] = {f->position.x, f->position.y, f->position.z};
    subtick::TickTags_NoteLightProjector(values, place);
  }

  game::CommandListOpenChunk(g, At<game::CommandList>(Commands(g)));  // CommandList::OpenChunk
  CommandHeader5* header = At<CommandHeader5>(game::CommandListTake(g, At<game::CommandList>(Commands(g)), 1u));  // CommandList::AllocateSlots
  header->unknown_4 = 0;
  header->kind = 5;
  VertexConstantCommand* constants =
      At<VertexConstantCommand>(game::CommandListTake(g, At<game::CommandList>(Commands(g)), 1u));
  constants->command = 7;
  constants->count = 4;
  constants->target = ((uint32_t(slot) << 10) + 0x7700) | 0x10000 | 4;
  const uint32_t matrix = game::CommandListTakeBytes(g, At<game::CommandList>(Commands(g)), 64u, 0u);  // CommandList::Allocate
  game::MatrixCopy(g, At<game::Matrix>(matrix), &f->projector);                          // Matrix::Copy
  EndCommand* end = At<EndCommand>(game::CommandListTake(g, At<game::CommandList>(Commands(g)), 1u));
  end->unknown_4 = 0;
  end->unknown_8 = 0;
  end->command = 36;
  game::CommandListCloseChunk(At<game::CommandList>(Commands(g)));  // CommandList::CloseChunk

  const uint32_t manager = *At<u32_be>(game::kRenderManager);
  const uint32_t device = g.CallVirtual(At<uint8_t>(manager), game::RenderManagerSlots::kScene);
  const uint32_t queue = g.CallVirtual(At<uint8_t>(device), game::RenderSceneSlots::kRenderQueue);
  g.ctx.f1.f64 = 0.0;
  g.CallVirtual(At<uint8_t>(queue), game::RenderQueueSlots::kSubmit, header,
                camera_pass == kMirrorPass ? kProjectorKeyMirror : kProjectorKey);
}

// The last RecordHeadlightProjectors call with a player car: its main loop
// pass and camera pass (PrewriteLightSlots repeats its slot order).
uint64_t g_slots_pass = ~0ull;
int32_t g_slots_camera_pass = 0;

// The headlights' eight slots from each car model's pose, as `camera_pass`
// orders them; with `record` the first five slots' projectors recorded and
// the slots noted for tick replay.
void WriteHeadlightSlots(Guest& g, HeadlightsFrame* f, int32_t camera_pass, bool record) {
  game::CarSceneHeadlights* scene = At<game::CarSceneHeadlights>(*At<u32_be>(kCarScene));
  ScalarFloats(g);
  SetVector(f->direction, 0.0f, 0.0f, 0.0f, 0.0f);
  SetVector(f->away, 0.0f, 0.0f, 0.0f, 0.0f);
  for (int slot = 0; slot < kLightSlots; slot++) {
    *Slot(kLightColors, slot) = f->direction;
    *Slot(kLightColors2, slot) = f->away;
  }
  f->lamp_offset = scene->lamp_offset;
  SetVector(f->up, 0.0f, 1.0f, 0.0f, 0.0f);
  f->position.w = 1.0f;
  f->beam.w = 1.0f;
  const int32_t count = scene->model_count < kLightSlots ? int32_t(scene->model_count) : kLightSlots;
  int next_slot = 0;
  for (uint32_t i = 0; i < uint32_t(count); i++) {
    const uint32_t list = guest::AddressOf(&At<game::CarSceneHeadlights>(*At<u32_be>(kCarScene))->models);
    game::SceneModel* model = At<game::SceneModel>(guest::AddressOf(game::ListAt(guest::At<game::PoolNodeList>(list), int32_t(i))));  // List::At
    if (model == nullptr || model->state != 3 || model->car_model == nullptr) {
      continue;
    }
    const uint32_t kind = model->record.kind;
    if (kind != 2 && kind != 1) {
      continue;
    }
    game::SceneModelBeam(&f->car_beam, model);  // SceneModel::BeamDirection
    int slot = next_slot++;
    if (slot >= kLightSlots) {
      break;
    }
    if (uint32_t(camera_pass) == uint32_t(kMirrorPass)) {
      slot = slot == 0 ? 1 : slot == 1 ? 0 : slot;
    }
    Memcpy(g, guest::AddressOf(&f->transform), guest::AddressOf(&model->transform), 64);
    Transform(g, &f->position, &f->transform, &f->lamp_offset);
    SetVector(f->transform.position, 0.0f, 0.0f, 0.0f, 0.0f);  // Directions: no translation.
    Transform(g, &f->beam, &f->transform, &f->car_beam);
    Transform(g, &f->up, &f->transform, &f->up);
    ScalarFloats(g);
    SetVector(f->away, -f->beam.x, -f->beam.y, -f->beam.z, -f->beam.w);
    f->extra = scene->extra;
    f->direction = NormalizeVector(g, f->away);
    f->beam_shape = *game::SceneModelBeamShape(&f->out_400, model);  // the beam shape
    const game::Vector* color = game::SceneModelBeamColor(&f->out_416, model);
    ScalarFloats(g);
    f->color.w = 1.0f;
    f->color.x = color->x * scene->color_scale.x;
    f->color.y = scene->color_scale.y * color->y;
    f->color.z = scene->color_scale.z * color->z;
    const game::Vector* color_2 = game::SceneModelBeamColor(&f->out_432, model);
    ScalarFloats(g);
    f->color_2.x = scene->color_scale_2.x * color_2->x;
    f->color_2.y = scene->color_scale_2.y * color_2->y;
    f->color_2.z = scene->color_scale_2.z * color_2->z;
    f->color_2.w = 1.0f;
    *Slot(kLightPositions, slot) = f->position;
    *Slot(kLightColors, slot) = f->color;
    *Slot(kLightDirections, slot) = f->direction;
    *Slot(kLightColors2, slot) = f->color_2;
    *Slot(kLightExtras, slot) = f->extra;
    *Slot(kLightBeams, slot) = f->beam_shape;
    if (!record) {
      continue;
    }
    NoteLightVector(f->position, f->position, true);
    NoteLightVector(f->direction, f->position, false);
    if (slot < kProjectorSlots) {
      RecordProjector(g, f, scene, slot, camera_pass);
    }
  }
}

// Scenery::RecordHeadlightProjectors: only the first five slots get a
// projector.
void RecordHeadlightProjectors(Guest& g, game::SceneryDrawPass* pass) {
  guest::StackFrame frame(g.ctx, 640);
  HeadlightsFrame* f = At<HeadlightsFrame>(frame.Local(0));
  game::CameraPass* camera =
      guest::Element<game::CameraPass>(game::kCameraPasses, uint32_t(int32_t(pass->camera_pass)));
  pass->camera = guest::AddressOf(camera);
  game::CameraPassSetFromViewport(g, camera, pass->player, pass->viewport_view);
  if (game::VehicleGet(0) != nullptr) {
    WriteHeadlightSlots(g, f, int32_t(pass->camera_pass), true);
    g_slots_pass = subtick::GameMessages_PassNumber();
    g_slots_camera_pass = int32_t(pass->camera_pass);
    game::CarSceneHeadlights* scene = At<game::CarSceneHeadlights>(*At<u32_be>(kCarScene));
    *At<game::Vector>(kSceneViewCenter) = scene->view_center;
  }
  *At<u32_be>(kDrawKey) = pass->key;
  *At<u32_be>(kDrawKey2) = pass->key_2;
  *At<game::Vector>(kSceneEye) = At<game::CameraPass>(pass->camera)->eye;
}

// --- Scenery::Draw (each pass) ---

// The draw's pass records: the sky (3), the set's own models (3), the areas
// (10), the set lists (3, also the areas' second round and the light
// groups'), the minimap (1).
struct ScenePassRecord24 {
  i32_be player;
  i32_be viewport_view;
  i32_be camera_pass;
  u32_be key;
  u32_be key_2;
  u32_be mask;
};
GUEST_SIZE(ScenePassRecord24, 24);
constexpr uint32_t kSkyPasses = 0x825F2FE8;
constexpr uint32_t kSetModelPasses = 0x825F3030;
constexpr uint32_t kAreaPasses = 0x825F3078;
constexpr uint32_t kSetPasses = 0x825F3168;
constexpr uint32_t kMinimapPass = 0x825F31B0;
constexpr uint32_t kNoTextureAnimations = 0x4000;  // The manager's pass mask bits.
constexpr uint32_t kDrawSky = 0x10;
constexpr uint32_t kDrawSetModels = 0x20;
// RecordClear's arguments for the minimap's pass. Its color and depth are
// camera pass 19's +564 and +572.
constexpr uint32_t kClearKey = 103;
constexpr uint32_t kClearFlags = 49;
constexpr uint32_t kClearColor = game::kCameraPasses + 11812;
constexpr uint32_t kClearDepth = game::kCameraPasses + 11820;

// Scenery::Draw's frame; `pass` is what its callees get.
struct SceneryDrawFrame {
  uint8_t unknown_0[80];
  game::SceneryDrawPass pass;
  uint8_t unknown_116[12];
  game::Matrix identity;
  DrawRange sky_range;
  game::Matrix sky_world;
  game::Matrix set_world;
  game::Matrix sky_view_projection;
  game::Matrix set_view_projection;
  uint8_t unknown_464[176];
};
GUEST_OFFSET(SceneryDrawFrame, pass, 80);
GUEST_OFFSET(SceneryDrawFrame, identity, 128);
GUEST_OFFSET(SceneryDrawFrame, sky_range, 192);
GUEST_OFFSET(SceneryDrawFrame, sky_world, 208);
GUEST_OFFSET(SceneryDrawFrame, set_world, 272);
GUEST_OFFSET(SceneryDrawFrame, sky_view_projection, 336);
GUEST_OFFSET(SceneryDrawFrame, set_view_projection, 400);
GUEST_SIZE(SceneryDrawFrame, 640);

const ScenePassRecord24* PassRecord(uint32_t table, int index) {
  return guest::Element<ScenePassRecord24>(table, uint32_t(index));
}

game::CameraPass* CameraPassOf(int32_t index) {
  return guest::Element<game::CameraPass>(game::kCameraPasses, uint32_t(index));
}

void SetPass(game::SceneryDrawPass& pass, const ScenePassRecord24* record) {
  pass.player = record->player;
  pass.viewport_view = record->viewport_view;
  pass.camera_pass = record->camera_pass;
  pass.key = record->key;
  pass.key_2 = record->key_2;
  pass.mask = record->mask;
}

void SetRowsW(game::Matrix& m, float w) {
  m.right.w = w;
  m.up.w = w;
  m.forward.w = w;
  m.position.w = w;
}

void SetPassView(Guest& g, SceneryManager* manager, game::SceneryDrawPass& pass, game::CameraPass* camera) {
  g.CallVirtual(&manager->textures, game::XPRList::kSetSlot, 1, &manager->course_set->parts.xpr);  // TextureProvider::Set
  *At<u32_be>(kDrawKey) = pass.key;
  *At<u32_be>(kDrawKey2) = pass.key_2;
  game::MatrixCopy(g, At<game::Matrix>(kSceneView), &camera->view);  // Matrix::Copy
}

// The sky is the set's model, centered on the camera's eye.
void DrawSky(Guest& g, SceneryManager* manager, SceneryDrawFrame* f) {
  CourseSet* set = manager->course_set;
  for (int i = 0; i < 3; i++) {
    const ScenePassRecord24* record = PassRecord(kSkyPasses, i);
    game::CameraPass* camera = CameraPassOf(record->camera_pass);
    if (camera->enabled == 0) {
      continue;
    }
    SetRowsW(f->sky_world, 1.0f);
    SetRowsW(f->sky_view_projection, 1.0f);
    game::Model* model = &set->parts.model;
    SetPass(f->pass, record);
    RecordHeadlightProjectors(g, &f->pass);
    f->identity = Identity();
    f->sky_world = f->identity;
    f->sky_world.position.x = camera->eye.x;
    f->sky_world.position.y = camera->eye.y;
    f->sky_world.position.z = camera->eye.z;
    game::MatrixCopy(g, &f->sky_view_projection, &camera->view_projection);  // Matrix::Copy
    SetPassView(g, manager, f->pass, camera);
    model->texture_provider = &manager->textures;
    for (int32_t shape = 0; shape < int32_t(uint32_t(model->shape_count)); shape++) {
      f->sky_range.near = 5000.0f;  // The float at 0x82001FA4.
      f->sky_range.far = 50000.0f;
      f->sky_range.unknown_8 = 0.0f;
      f->sky_range.unknown_12 = 0.0f;
      game::ModelDrawShape(g, model, &f->sky_view_projection, &f->sky_world, uint32_t(shape), 0,
                           nullptr, &f->sky_range);
    }
  }
}

// The set's own models within the view's far distance (first mesh +236).
void DrawSetModels(Guest& g, SceneryManager* manager, SceneryDrawFrame* f) {
  CourseSet* set = manager->course_set;
  ModelList* list = &set->parts.list_464;
  for (int i = 0; i < 3; i++) {
    const ScenePassRecord24* record = PassRecord(kSetModelPasses, i);
    game::CameraPass* camera = CameraPassOf(record->camera_pass);
    if (camera->enabled == 0) {
      continue;
    }
    SetRowsW(f->set_world, 1.0f);
    SetRowsW(f->set_view_projection, 1.0f);
    SetPass(f->pass, record);
    RecordHeadlightProjectors(g, &f->pass);
    f->identity = Identity();
    f->set_world = f->identity;
    game::MatrixCopy(g, &f->set_view_projection, &camera->view_projection);  // Matrix::Copy
    SetPassView(g, manager, f->pass, camera);
    for (int32_t m = 0; m < list->count; m++) {
      SceneryModel* model = ListModel(list, uint32_t(m));
      game::SceneryModelResetDrawState(model);
      game::Viewport* viewport = ViewportAt(uint32_t(int32_t(record->player)));
      const float far = viewport->views[uint32_t(int32_t(record->viewport_view))].unknown_72;
      ScalarFloats(g);
      const float reach = model->model.MeshAt(0)->unknown_236;
      if (reach > far) {
        continue;
      }
      model->model.texture_provider = &manager->textures;
      game::SceneryModelDrawShape(g, model, &f->set_view_projection, &f->set_world, 0, 0, nullptr,
                                  nullptr, 0);
    }
  }
}

void DrawAreas(Guest& g, SceneryManager* manager, SceneryDrawFrame* f, uint32_t table, int passes) {
  for (uint32_t a = 0; a < manager->visible_area_count; a++) {
    SceneryArea* area = manager->VisibleArea(a);
    if (area->model_count == 0) {
      continue;
    }
    for (int i = 0; i < passes; i++) {
      const ScenePassRecord24* record = PassRecord(table, i);
      if (CameraPassOf(record->camera_pass)->enabled == 0) {
        continue;
      }
      SetPass(f->pass, record);
      DrawArea(g, manager, &f->pass, area);
    }
  }
}

// Scenery::Draw
void DrawScenery(Guest& g, SceneryManager* manager) {
  guest::StackFrame frame(g.ctx, 640);
  SceneryDrawFrame* f = At<SceneryDrawFrame>(frame.Local(0));
  CourseSet* set = manager->course_set;
  g.CallVirtual(&manager->textures, game::XPRList::kResetSlot);
  if ((~uint32_t(manager->pass_mask) & kNoTextureAnimations) != 0) {
    subtick::PerFrameLogic_AdvanceTextureAnimations(
        g, guest::AddressOf(set));  // TextureAnimations::Advance
    for (uint32_t a = 0; a < manager->visible_area_count; a++) {
      SceneryArea* area = manager->VisibleArea(a);
      for (uint32_t m = 0; m < area->model_count; m++) {
        subtick::PerFrameLogic_AnimateModel(
            g, AddressOf(At<AreaModel>(area->models[m])->links.model));  // Model::Animate (wrapped)
      }
    }
  }
  g.CallVirtual(&manager->textures, game::XPRList::kSetSlot, 0, &set->parts.xpr);  // TextureProvider::Set
  if ((manager->pass_mask & kDrawSky) != 0) {
    DrawSky(g, manager, f);
  }
  if ((manager->pass_mask & kDrawSetModels) != 0) {
    DrawSetModels(g, manager, f);
  }
  DrawAreas(g, manager, f, kAreaPasses, 10);
  DrawAreas(g, manager, f, kSetPasses, 3);
  for (int i = 0; i < 3; i++) {
    const ScenePassRecord24* record = PassRecord(kSetPasses, i);
    if (CameraPassOf(record->camera_pass)->enabled == 0) {
      continue;
    }
    SetPass(f->pass, record);
    DrawSetLists(g, manager, &f->pass);
  }
  if ((manager->pass_mask & kLightsBit) != 0) {
    for (int i = 0; i < 3; i++) {
      const ScenePassRecord24* record = PassRecord(kSetPasses, i);
      game::CameraPass* camera = CameraPassOf(record->camera_pass);
      if (camera->enabled == 0 ||
          IsShadowPass(camera->type)) {
        continue;
      }
      const uint32_t groups = set->parts.light_groups;
      if (groups == 0) {
        continue;
      }
      SetPass(f->pass, record);
      RecordHeadlightProjectors(g, &f->pass);
      game::SetBillboardPass(&f->pass, f->pass.camera, f->pass.key_2);
      DataFile* file = At<DataFile>(groups);
      for (uint32_t k = 0; k < file->count; k++) {
        const uint32_t group = guest::AddressOf(file->Entry(k, false));
        game::LightGroupsDraw(g, guest::AddressOf(&f->pass), group,
                              guest::AddressOf(&set->parts.xpr), set->parts.animations.address);
      }
    }
  }
  const ScenePassRecord24* minimap = PassRecord(kMinimapPass, 0);
  if (CameraPassOf(minimap->camera_pass)->enabled != 0) {
    game::CommandListRecordClear(g, kClearKey, kClearFlags, *At<u32_be>(kClearColor),
                                 *At<u32_be>(kClearDepth));
    SetPass(f->pass, minimap);
    RecordHeadlightProjectors(g, &f->pass);
    subtick::PerFrameLogic_DrawMinimap(g, guest::AddressOf(manager),
                                       guest::AddressOf(&f->pass));  // Minimap::Draw
  }
}

}  // namespace

// AnimationSet::FindByTexture: -1 for none. Skips animations without keys,
// where the original reads guest address 4.
int32_t game::FindAnimationByTexture(AnimationSet* set, uint32_t texture) {
  const int32_t count = int32_t(uint32_t(set->count));
  for (int32_t i = 0; i < count; i++) {
    Animation* animation = set->Entry(uint32_t(i));
    if (animation->key_count > 0 && *animation->Texture() == texture) {
      return i;
    }
  }
  return -1;
}

#define SBX_COURSE_SCENERY_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                  \
  Guest g(ctx, base);

// --- Pool objects ---

namespace game {

void SceneryUnload(Guest& g, SceneryManager* manager) { ::Unload(g, manager); }

// The race's cars draw (CarScene::DrawObjects) before Scenery::Draw writes
// the headlights' slots, so their shaders took the last frame's slots: the
// lights a frame behind the cars. Written again first, from this frame's
// poses and in the last pass's order (the mirror's trades 0 and 1), only
// after a pass whose scenery wrote them. Tick replay keeps its own handling.
void SceneryPrewriteLightSlots(Guest& g) {
  constexpr uint32_t kCarSceneTearingDown = 4;  // CarScene +0
  if (subtick::TickReplay_Mode() != subtick::TickReplayMode::kOff ||
      g_slots_pass + 1 != subtick::GameMessages_PassNumber() || VehicleGet(0) == nullptr) {
    return;
  }
  const uint32_t scene = *At<u32_be>(kCarScene);
  if (scene == 0 || *At<u32_be>(scene) == kCarSceneTearingDown) {
    return;
  }
  guest::StackFrame frame(g.ctx, uint32_t(sizeof(HeadlightsFrame)));
  WriteHeadlightSlots(g, At<HeadlightsFrame>(frame.Local(0)), g_slots_camera_pass, false);
}

// Scenery::Create
void SceneryCreate(Guest& g) {
  const uint32_t address = AllocPhysical(g, uint32_t(sizeof(SceneryManager)));
  SceneryManager* manager = At<SceneryManager>(address);
  *At<u32_be>(kCreatedManager) = address;
  manager->unknown_200[0] = 192.0f;
  manager->pass_mask = 0x38435;
  manager->unknown_200[1] = 72.0f;
  manager->unknown_200[2] = 256.0f;
  manager->unknown_200[3] = 64.0f;
  manager->visible_areas = 0;
  game::XprListConstruct(g, &manager->textures, -1);
  InitManager(manager);
}

// Scenery::Destroy
void SceneryDestroy(Guest& g) {
  *At<u32_be>(kSceneryGlobal) = 0;
  FreePhysical(g, *At<u32_be>(kCreatedManager));
  *At<u32_be>(kCreatedManager) = 0;
}

// Scenery::IsLoaded: also waits for the object last asked for.
bool SceneryIsLoaded(Guest& g, SceneryManager* manager) {
  if (manager->loading != 0) {
    if (!ListLoadAll(g, manager, &manager->areas) || !ListLoadAll(g, manager, &manager->models)) {
      return false;
    }
  }
  if (manager->last_pool < 0 || manager->last_index < 0) {
    return false;
  }
  PoolObject* object = ObjectAt(&manager->pools, uint32_t(int32_t(manager->last_pool)),
                                uint32_t(int32_t(manager->last_index)));
  if (object == nullptr || (InUse(object) && !IsLoaded(object))) {
    return false;
  }
  manager->loading = 0;
  return true;
}

// Scenery::Setup: returns the visible-area records' block.
uint32_t ScenerySetup(Guest& g, SceneryManager* manager, uint32_t configuration) {
  SetupPools(g, manager, configuration);
  const uint32_t areas = manager->area_counts[0];
  const uint32_t models = manager->model_counts[0];
  manager->visible_area_count = 0;
  manager->visible_area_capacity = areas;
  const uint32_t block = AllocPhysical(g, areas * uint32_t(sizeof(SceneryArea)));
  manager->visible_areas = block;
  for (uint32_t i = 0; i < manager->visible_area_capacity; i++) {
    SceneryArea* area = manager->VisibleArea(i);
    area->model_count = 0;
    area->model_capacity = models;
  }
  return block;
}

// Scenery::StartLoad: in mode 0 both lists get every key for IsLoaded to
// load.
void SceneryStartLoad(Guest& g, SceneryManager* manager) {
  int32_t index = AcquireAndLoad(g, manager, kCourseSetPool);
  manager->course_set =
      At<CourseSet>(PoolObjectAddress(&manager->pools, kCourseSetPool, uint32_t(index)));
  manager->last_index = index;
  manager->last_pool = int32_t(kCourseSetPool);
  if (manager->config.mode == 0) {
    ListClear(&manager->areas);
    ListClear(&manager->models);
    for (SceneryList* list : {&manager->areas, &manager->models}) {
      for (uint32_t i = 0; i < list->key_count; i++) {
        const SceneryKey* key = list->Key(i);
        ListAdd(list, 0.0, key->area, key->model, 0);
      }
    }
  }
  if (manager->config.has_pool0 != 0) {
    index = AcquireAndLoad(g, manager, 0);
    manager->pool0_object = ObjectAt(&manager->pools, 0, uint32_t(index));
    manager->last_pool = 0;
    manager->last_index = index;
  }
  manager->loading = 1;
}

// Scenery::Update: visible models are limited to viewport 0's far distance.
void SceneryUpdate(Guest& g, SceneryManager* manager) {
  game::ApplyCourseMapZoom();
  const float far = ViewportAt(0)->views[0].unknown_72;
  for (int i = 0; i < kPassRecordCount; i++) {
    const game::ScenePassRecord* record = guest::Element<game::ScenePassRecord>(kPassRecords, uint32_t(i));
    game::CameraPass* pass = guest::Element<game::CameraPass>(game::kCameraPasses, uint32_t(int32_t(record->pass)));
    if (pass->enabled != 0) {
      game::CameraPassSetFromViewport(g, pass, record->player, record->view);
    }
  }
  ListClear(&manager->areas);
  ListClear(&manager->models);
  for (int32_t view = 0; view < manager->config.last_view + 1; view++) {
    CollectAreas(g, manager, uint32_t(view), ViewportAt(uint32_t(view)));
  }
  SortAndCut(&manager->areas, manager->area_counts[1], manager, false);
  for (int32_t view = 0; view < manager->config.last_view + 1; view++) {
    CollectModels(g, manager, uint32_t(view), ViewportAt(uint32_t(view)));
  }
  const bool all_at_once = manager->config.mode == 0;
  const float draw_distance = DrawDistance();
  const uint32_t listed = manager->models.count();
  // Which models are large is told by their numbers on the game's courses, to
  // save memory: with a draw distance that's watched itself.
  SortAndCut(&manager->models, KeptModels(manager, draw_distance), manager, !(draw_distance > 0.0f));
  if (all_at_once) {
    ListLoadAll(g, manager, &manager->areas);
    ListLoadAll(g, manager, &manager->models);
  } else {
    ListStream(g, manager, &manager->areas);
    const bool all_loaded = ListStream(g, manager, &manager->models);
    if (draw_distance > 0.0f) {
      UpdateKeptModels(g, manager, draw_distance, listed, all_loaded);
    }
  }

  ScalarFloats(g);
  manager->visible_area_count = 0;
  for (uint32_t i = 0; i < manager->areas.count(); i++) {
    SceneryArea* visible = manager->VisibleArea(manager->visible_area_count);
    SceneryItem* area = manager->areas.ItemAt(i);
    PoolObject* lights = area->object;
    if (lights == nullptr || !IsLoaded(lights) || area->mask == 0) {
      continue;
    }
    visible->mask = area->mask;
    visible->model_count = 0;
    visible->lights = At<AreaLights>(guest::AddressOf(area->object.get()));
    for (uint32_t j = 0, models = manager->models.count(); j < models; j++) {
      SceneryItem* model = manager->models.ItemAt(j);
      if (model->mask == 0) {
        continue;
      }
      if (far < model->distance) {
        break;
      }
      if (model->area != area->area || model->object == nullptr || !IsLoaded(model->object)) {
        continue;
      }
      SetVisible(model->object, true);
      visible->models[visible->model_count] = model->object.address;
      visible->model_count += 1;
    }
    if (visible->model_count != 0) {
      SetVisible(area->object, true);
      manager->visible_area_count += 1;
    }
  }
  if (!all_at_once) {
    ListReleaseUnused(g, manager, &manager->areas);
    ListReleaseUnused(g, manager, &manager->models);
  }
}

// PoolObject::Load: the archive's file 0 read after the data's used bytes
// (the used count grows by its size, 64-aligned).
void LoadPoolObject(Guest& g, PoolObject* object) {
  const uint32_t size = ArchiveAssetSize(0);
  const uint32_t destination = object->data.start + object->data.used;
  object->data.used = object->data.used + AlignUp(size, kPoolAlignment);
  ClearLoadFlags(object);
  ArchiveLoad(g, 0, destination, kOnPoolDataRead, guest::AddressOf(object), 0u, 0u);
}

// Pool 0's object's Load: its data is the manager's pool 0 block.
void LoadPool0Object(Guest& g, SceneryPoolObject* object) {
  SceneryManager* manager = Manager();
  ClearLoadFlags(&object->object);
  object->unknown_56 = manager->pool0_block;
  ArchiveLoad(g, *manager->config.pool0_asset, manager->pool0_block, kOnPoolDataRead,
              guest::AddressOf(object), 0u, 0u);
}

}  // namespace game

// PoolObject::Reset: r3 the object, returned.
extern "C" GUEST_FUNC(sub_820FB8B8) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820FB8B8)
  ResetObject(At<PoolObject>(ctx.r3.u32));
}

// PoolObject::AllocData: r3 the object's data, r4 bytes.
extern "C" GUEST_FUNC(sub_820FB798) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820FB798)
  ctx.r3.u64 = AllocData(At<PoolData>(ctx.r3.u32), ctx.r4.u32);
}

// PoolObject::InUse, IsLoaded, IsVisible, IsExpiring: r3 the object.
extern "C" GUEST_FUNC(sub_820FB7C0) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820FB7C0)
  ctx.r3.u64 = InUse(At<PoolObject>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_820FB7D0) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820FB7D0)
  ctx.r3.u64 = IsLoaded(At<PoolObject>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_820FB7E8) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820FB7E8)
  ctx.r3.u64 = IsVisible(At<PoolObject>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_820FB800) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820FB800)
  ctx.r3.u64 = IsExpiring(At<PoolObject>(ctx.r3.u32)) ? 1 : 0;
}

// PoolObject::SetVisible and SetExpiring: r3 the object, r4 on (low word
// not 0).
extern "C" GUEST_FUNC(sub_820FB818) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820FB818)
  SetVisible(At<PoolObject>(ctx.r3.u32), ctx.r4.u32 != 0);
}

extern "C" GUEST_FUNC(sub_820FB848) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820FB848)
  SetExpiring(At<PoolObject>(ctx.r3.u32), ctx.r4.u32 != 0);
}

// PoolObject::Load (vtable 0x82006820 slot 1): the archive's file 0 read
// into the object's data after what it holds; ends in OnPoolDataRead.
extern "C" GUEST_FUNC(sub_820FBA38) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820FBA38)
  LoadPoolObject(g, At<PoolObject>(ctx.r3.u32));
}

// PoolObject::OnDataRead: the archive's callback, r6 the object.
extern "C" GUEST_FUNC(sub_820FB8A0) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820FB8A0)
  MarkLoaded(At<PoolObject>(ctx.r6.u32));
}

// Pool 0's object's Load (vtable 0x82006724 slot 1): the pool 0 asset read
// into the manager's pool 0 block.
extern "C" GUEST_FUNC(sub_820F0F28) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F0F28)
  LoadPool0Object(g, At<SceneryPoolObject>(ctx.r3.u32));
}

// Pool 1's object's Load (vtable 0x82006730 slot 1): nothing to read.
extern "C" GUEST_FUNC(sub_820F0F90) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F0F90)
  PoolObject* object = At<PoolObject>(ctx.r3.u32);
  ClearLoadFlags(object);
  MarkLoaded(object);
}

// ItemResults::Ref: the record filled for the save's item `id`. Returns the
// record.
game::RaceOpponent* game::ItemResultsRef(Guest& g, RaceOpponent* ref, const SaveData* save,
                                         int32_t id) {
  // The save's item results, by guest address (an id past the array wraps
  // as the original's does).
  const uint32_t results = guest::AddressOf(save) + uint32_t(offsetof(SaveData, item_results));
  ref->id = id;
  ref->item = guest::AddressOf(game::ItemRecordOf(uint32_t(id)));  // ItemRecords::Item
  ref->record.address = results + uint32_t(id) * uint32_t(sizeof(ItemResult));
  return ref;
}

extern "C" GUEST_FUNC(sub_820F2988) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F2988)
  ctx.r3.u64 = guest::AddressOf(game::ItemResultsRef(
      g, At<game::RaceOpponent>(ctx.r3.u32), At<game::SaveData>(ctx.r4.u32), int32_t(ctx.r5.u32)));
}

// Empty functions (no caller found).
extern "C" GUEST_FUNC(sub_820F0F20) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F0F20)
}

extern "C" GUEST_FUNC(sub_820F1048) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F1048)
}

// PoolObject::ClearLoadFlags and MarkLoaded.
extern "C" GUEST_FUNC(sub_820FB878) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820FB878)
  ClearLoadFlags(At<PoolObject>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820FB888) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820FB888)
  MarkLoaded(At<PoolObject>(ctx.r3.u32));
}

// The keys (each class's vtable slot 0): the key's size into [r4], its
// address in r3. PoolObject::Key (shared): none.
extern "C" GUEST_FUNC(sub_824A7668) {
  SBX_COURSE_SCENERY_FALLBACK(sub_824A7668)
  *At<u32_be>(ctx.r4.u32) = 0;
  ctx.r3.u64 = 0;
}

// AreaLights::Key
extern "C" GUEST_FUNC(sub_820F1AB0) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F1AB0)
  *At<u32_be>(ctx.r4.u32) = uint32_t(sizeof(u32_be));
  ctx.r3.u64 = guest::AddressOf(&At<AreaLights>(ctx.r3.u32)->key);
}

// AreaModel::Key
extern "C" GUEST_FUNC(sub_820F1B68) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F1B68)
  *At<u32_be>(ctx.r4.u32) = uint32_t(sizeof(u32_be));
  ctx.r3.u64 = guest::AddressOf(&At<AreaModel>(ctx.r3.u32)->key);
}

// PoolObject::PoolObject: r3 the object, r4 its own size, r5 the data's
// size, r6 its index.
extern "C" GUEST_FUNC(sub_820FB9F0) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820FB9F0)
  ConstructPoolObject(At<PoolObject>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// PoolObject::SetKey: r4 the key's source.
extern "C" GUEST_FUNC(sub_820FB8D0) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820FB8D0)
  SetKey(g, At<PoolObject>(ctx.r3.u32), ctx.r4.u32);
}

// PoolObject::KeyEquals: r4 the key to compare with; 1 or 0.
extern "C" GUEST_FUNC(sub_820FB930) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820FB930)
  const uint32_t source = ctx.r4.u32;
  ctx.r3.u64 = KeyEquals(g, At<PoolObject>(ctx.r3.u32), source) ? 1 : 0;
}

// --- The pools: r3 the pool set, r4 a pool ---

// ObjectPools::Pool: r4's record.
extern "C" GUEST_FUNC(sub_820FB9E0) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820FB9E0)
  ctx.r3.u64 = guest::AddressOf(At<ObjectPools>(ctx.r3.u32)->Pool(ctx.r4.u32));
}

// ObjectPools::Object: pool r4's object r5.
extern "C" GUEST_FUNC(sub_820FBFB8) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820FBFB8)
  ctx.r3.u64 = PoolObjectAddress(At<ObjectPools>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// ObjectPools::Load: pool r4's object r5; returns it.
extern "C" GUEST_FUNC(sub_820FBEA0) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820FBEA0)
  ctx.r3.u64 = LoadObject(g, At<ObjectPools>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// ObjectPools::Acquire: r5 the key's source; the object's index, or -1.
extern "C" GUEST_FUNC(sub_820FBDD8) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820FBDD8)
  const uint32_t pool = ctx.r4.u32, key = ctx.r5.u32;
  ctx.r3.s64 = Acquire(g, At<ObjectPools>(ctx.r3.u32), pool, key);
}

// ObjectPools::Find: r5 the key; the object's index, or -1.
extern "C" GUEST_FUNC(sub_820FBD50) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820FBD50)
  const uint32_t pool = ctx.r4.u32, key = ctx.r5.u32;
  ctx.r3.s64 = Find(g, At<ObjectPools>(ctx.r3.u32), pool, key);
}

// ObjectPools::Release: pool r4's object r5; returns the next used object.
extern "C" GUEST_FUNC(sub_820FBF08) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820FBF08)
  const uint32_t pool = ctx.r4.u32, index = ctx.r5.u32;
  ctx.r3.u64 = Release(g, At<ObjectPools>(ctx.r3.u32), pool, index);
}

// ObjectPools::Init: r4 the pool count, r5 their descriptors.
extern "C" GUEST_FUNC(sub_820FBAB8) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820FBAB8)
  ObjectPools* pools = At<ObjectPools>(ctx.r3.u32);
  const int32_t count = int32_t(ctx.r4.u32);
  const PoolDescriptor* descriptors = At<PoolDescriptor>(ctx.r5.u32);
  InitPools(g, pools, count, descriptors);
  ctx.r3.u64 = pools->pools;
}

// ObjectPools::Shutdown.
extern "C" GUEST_FUNC(sub_820FBC98) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820FBC98)
  ShutdownPools(g, At<ObjectPools>(ctx.r3.u32));
}

// Scenery::MakePoolObject: r3 the pool, r4 the object, r5 its own size, r6
// its data's, r7 its index; returns the object.
extern "C" GUEST_FUNC(sub_820F24C8) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F24C8)
  const uint32_t pool = ctx.r3.u32, object = ctx.r4.u32;
  MakePoolObject(g, pool, object, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
  ctx.r3.u64 = object;
}

// --- The lists: r3 the manager, r4 the list ---

// SceneryList::Clear.
extern "C" GUEST_FUNC(sub_820F1418) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F1418)
  ListClear(At<SceneryList>(ctx.r4.u32));
}

// SceneryList::Add: f1 the distance, r6 the area, r7 the model, r8 the
// mask.
extern "C" GUEST_FUNC(sub_820F1718) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F1718)
  ctx.fpscr.disableFlushMode();
  ListAdd(At<SceneryList>(ctx.r4.u32), ctx.f1.f64, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32);
}

// SceneryList::Sort: r5 the first item, r6 the last.
extern "C" GUEST_FUNC(sub_820F17C0) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F17C0)
  ctx.fpscr.disableFlushMode();
  ListSort(At<SceneryList>(ctx.r4.u32), int32_t(ctx.r5.u32), int32_t(ctx.r6.u32));
}

// SceneryList::LoadAll and Stream: 1 when all are in.
extern "C" GUEST_FUNC(sub_820F1428) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F1428)
  SceneryManager* manager = At<SceneryManager>(ctx.r3.u32);
  SceneryList* list = At<SceneryList>(ctx.r4.u32);
  ctx.r3.u64 = ListLoadAll(g, manager, list) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_820F1550) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F1550)
  SceneryManager* manager = At<SceneryManager>(ctx.r3.u32);
  SceneryList* list = At<SceneryList>(ctx.r4.u32);
  ctx.r3.u64 = ListStream(g, manager, list) ? 1 : 0;
}

// Scenery::DrawArea: r3 the manager, r4 the pass, r5 the visible area.
extern "C" GUEST_FUNC(sub_820F3A40) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F3A40)
  SceneryManager* manager = At<SceneryManager>(ctx.r3.u32);
  game::SceneryDrawPass* pass = At<game::SceneryDrawPass>(ctx.r4.u32);
  DrawArea(g, manager, pass, At<SceneryArea>(ctx.r5.u32));
}

// Scenery::DrawSetLists: r3 the manager, r4 the pass.
extern "C" GUEST_FUNC(sub_820F5178) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F5178)
  SceneryManager* manager = At<SceneryManager>(ctx.r3.u32);
  DrawSetLists(g, manager, At<game::SceneryDrawPass>(ctx.r4.u32));
}

// Scenery::RecordHeadlightProjectors: r4 the pass.
extern "C" GUEST_FUNC(sub_820F3398) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F3398)
  RecordHeadlightProjectors(g, At<game::SceneryDrawPass>(ctx.r4.u32));
}

// Scenery::Update: r3 the manager.
extern "C" GUEST_FUNC(sub_820F4428) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F4428)
  SceneryUpdate(g, At<SceneryManager>(ctx.r3.u32));
}

// Scenery::CollectAreas and CollectModels: r3 the manager, r4 the view (its
// player), r5 the viewport.
extern "C" GUEST_FUNC(sub_820F2F68) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F2F68)
  const uint32_t view = ctx.r4.u32;
  CollectAreas(g, At<SceneryManager>(ctx.r3.u32), view, At<game::Viewport>(ctx.r5.u32));
}

extern "C" GUEST_FUNC(sub_820F31A0) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F31A0)
  const uint32_t view = ctx.r4.u32;
  CollectModels(g, At<SceneryManager>(ctx.r3.u32), view, At<game::Viewport>(ctx.r5.u32));
}

// Scenery::LimitLargeModels: r3 the manager.
extern "C" GUEST_FUNC(sub_820F2A68) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F2A68)
  SceneryManager* manager = At<SceneryManager>(ctx.r3.u32);
  LimitLargeModels(manager, KeptModels(manager, DrawDistance()));
}

// SceneryList::ReleaseUnused.
extern "C" GUEST_FUNC(sub_820F1650) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F1650)
  SceneryManager* manager = At<SceneryManager>(ctx.r3.u32);
  ListReleaseUnused(g, manager, At<SceneryList>(ctx.r4.u32));
}

// --- The scenery manager ---

// SceneryConfig::ModelAsset: r3 the configuration, r4 the area, r5 the
// model: the model's asset, or -1.
extern "C" GUEST_FUNC(sub_820F13C0) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F13C0)
  const int32_t asset =
      ModelAsset(At<SceneryConfiguration>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
  ctx.r3.u64 = asset < 0 ? ~uint64_t(0) : uint64_t(uint32_t(asset));
}

// Scenery::PoolSizes: r3 the area counts, r4 the model counts, r5 the five
// sizes, r6 the configuration.
extern "C" GUEST_FUNC(sub_820F1EC0) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F1EC0)
  PoolSizes(g, At<u32_be>(ctx.r3.u32), At<u32_be>(ctx.r4.u32), At<u32_be>(ctx.r5.u32),
            At<SceneryConfiguration>(ctx.r6.u32));
}

// Scenery::AllocPhysical: r3 bytes; returns the block.
extern "C" GUEST_FUNC(sub_820F1320) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F1320)
  ctx.r3.u64 = AllocPhysical(g, ctx.r3.u32);
}

// Scenery::FreePhysical: r3 the block.
extern "C" GUEST_FUNC(sub_820F1378) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F1378)
  FreePhysical(g, ctx.r3.u32);
}

// Scenery::ClearGlobal: [0x826B51F4] cleared.
extern "C" GUEST_FUNC(sub_820F1310) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F1310)
  *At<u32_be>(kSceneryGlobal) = 0;
}

// Scenery::Init: r3 the manager.
extern "C" GUEST_FUNC(sub_820F11F0) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F11F0)
  InitManager(At<SceneryManager>(ctx.r3.u32));
}

// Scenery::Create. Its callers read the manager from [0x826B51FC].
extern "C" GUEST_FUNC(sub_820F2E58) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F2E58)
  SceneryCreate(g);
}

// Scenery::Setup: r3 the manager, r4 the configuration; returns the
// visible areas' block.
extern "C" GUEST_FUNC(sub_820F2EF0) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F2EF0)
  SceneryManager* manager = At<SceneryManager>(ctx.r3.u32);
  const uint32_t configuration = ctx.r4.u32;
  ctx.r3.u64 = ScenerySetup(g, manager, configuration);
}

// Scenery::SetupPools: r3 the manager, r4 the configuration.
extern "C" GUEST_FUNC(sub_820F25B0) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F25B0)
  SceneryManager* manager = At<SceneryManager>(ctx.r3.u32);
  SetupPools(g, manager, ctx.r4.u32);
}

// Scenery::StartLoad: r3 the manager.
extern "C" GUEST_FUNC(sub_820F1C90) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F1C90)
  SceneryStartLoad(g, At<SceneryManager>(ctx.r3.u32));
}

// Scenery::IsLoaded: r3 the manager; 1 once the course is in.
extern "C" GUEST_FUNC(sub_820F1DF8) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F1DF8)
  ctx.r3.u64 = SceneryIsLoaded(g, At<SceneryManager>(ctx.r3.u32)) ? 1 : 0;
}

// Scenery::Unload and UnloadPools: r3 the manager.
extern "C" GUEST_FUNC(sub_820F2A20) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F2A20)
  Unload(g, At<SceneryManager>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820F1BB0) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F1BB0)
  UnloadPools(g, At<SceneryManager>(ctx.r3.u32));
}

// Scenery::Destroy.
extern "C" GUEST_FUNC(sub_820F29E0) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F29E0)
  SceneryDestroy(g);
}

// --- The course set: r3 the set ---

// ModelList::Init: r3 the list, returned.
extern "C" GUEST_FUNC(sub_820F18B0) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F18B0)
  InitModelList(At<ModelList>(ctx.r3.u32));
}

// CourseSet::InitParts: r3 the parts, returned.
extern "C" GUEST_FUNC(sub_820F20C0) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F20C0)
  const uint32_t parts = ctx.r3.u32;
  InitParts(g, At<CourseParts>(parts));
  ctx.r3.u64 = parts;
}

// CourseSet::CourseSet: r4 its own size, r5 its data's, r6 its index;
// returns it.
extern "C" GUEST_FUNC(sub_820F2308) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F2308)
  const uint32_t set = ctx.r3.u32;
  ConstructCourseSet(g, At<CourseSet>(set), ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
  ctx.r3.u64 = set;
}

// CourseSet::Load
extern "C" GUEST_FUNC(sub_820F23B0) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F23B0)
  LoadCourseSet(g, At<CourseSet>(ctx.r3.u32));
}

// CourseSet::OnLoaded: the archive's callback, r6 the set.
extern "C" GUEST_FUNC(sub_820F2148) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F2148)
  CourseSetLoaded(g, At<CourseSet>(ctx.r6.u32));
}

// CourseSet::Parse.
extern "C" GUEST_FUNC(sub_820F1900) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F1900)
  ParseCourseSet(g, At<CourseSet>(ctx.r3.u32));
}

// CourseSet::Reset: returns the set.
extern "C" GUEST_FUNC(sub_820F0FC8) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F0FC8)
  const uint32_t set = ctx.r3.u32;
  ResetCourseSet(g, At<CourseSet>(set));
  ctx.r3.u64 = set;
}

// --- The areas' lights and models ---

// AreaLights::Load: r3 the lights.
extern "C" GUEST_FUNC(sub_820F2188) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F2188)
  LoadAreaLights(g, At<AreaLights>(ctx.r3.u32));
}

// AreaLights::OnLoaded: the archive's callback, r6 the lights.
extern "C" GUEST_FUNC(sub_820F1AC0) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F1AC0)
  AreaLights* lights = At<AreaLights>(ctx.r6.u32);
  ParseAreaLights(lights);
  MarkLoaded(&lights->object);
}

// AreaLights::Parse: r3 the lights.
extern "C" GUEST_FUNC(sub_820F1050) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F1050)
  ParseAreaLights(At<AreaLights>(ctx.r3.u32));
}

// AreaModel::AreaModel: r4 its own size, r5 its data's, r6 its index;
// returns it.
extern "C" GUEST_FUNC(sub_820F1AF8) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F1AF8)
  const uint32_t area = ctx.r3.u32;
  ConstructAreaModel(g, At<AreaModel>(area), ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
  ctx.r3.u64 = area;
}

// AreaModel::Load: r3 the area model.
extern "C" GUEST_FUNC(sub_820F2250) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F2250)
  LoadAreaModel(g, At<AreaModel>(ctx.r3.u32));
}

// AreaModel::OnLoaded: the archive's callback, r6 the area model.
extern "C" GUEST_FUNC(sub_820F1B78) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F1B78)
  AreaModel* area = At<AreaModel>(ctx.r6.u32);
  ParseAreaModel(g, area);
  MarkLoaded(&area->object);
}

// AreaModel::Parse: r3 the area model.
extern "C" GUEST_FUNC(sub_820F10E8) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F10E8)
  ParseAreaModel(g, At<AreaModel>(ctx.r3.u32));
}

// AreaModel::Reset: returns the area model.
extern "C" GUEST_FUNC(sub_820F1188) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F1188)
  const uint32_t area = ctx.r3.u32;
  ResetAreaModel(g, At<AreaModel>(area));
  ctx.r3.u64 = area;
}

// SceneryModel's deleting destructor (vtable slot 0): r3 the model, r4 the
// flags; returns it.
extern "C" GUEST_FUNC(sub_820F1098) {
  SBX_COURSE_SCENERY_FALLBACK(sub_820F1098)
  const uint32_t model = ctx.r3.u32, flags = ctx.r4.u32;
  game::ModelDestruct(g, At<Model>(model));
  if ((flags & 1) != 0) {
    game::memory::OperatorDelete(g, model);  // operator delete
  }
  ctx.r3.u64 = model;
}

// --- Texture animations ---

// Animation::Advance
extern "C" GUEST_FUNC(sub_82145350) {
  SBX_COURSE_SCENERY_FALLBACK(sub_82145350)
  AdvanceAnimation(At<Animation>(ctx.r3.u32));
}

// AnimationSet::Advance
extern "C" GUEST_FUNC(sub_821453B0) {
  SBX_COURSE_SCENERY_FALLBACK(sub_821453B0)
  AdvanceAnimations(At<AnimationSet>(ctx.r3.u32));
}

// AnimationSet::FindByTexture: r4 the texture.
extern "C" GUEST_FUNC(sub_821452C8) {
  SBX_COURSE_SCENERY_FALLBACK(sub_821452C8)
  ctx.r3.s64 = game::FindAnimationByTexture(At<AnimationSet>(ctx.r3.u32), ctx.r4.u32);
}

// Scenery::Draw (sub_820F5F48). Called from the frame state diff's wrapper
// (debug/frame_state_diff.cpp).
void game::SceneryDraw(Guest& g, SceneryManager* manager) { DrawScenery(g, manager); }

// TextureAnimations::Advance (sub_820F1038). Called from subtick's wrapper
// (subtick/per_frame_logic.cpp), which skips it on render-only passes.
void game::TextureAnimationsAdvance(CourseSet* set) {
  AnimationSet* animations = set->parts.animations;
  if (animations != nullptr) {
    AdvanceAnimations(animations);
  }
}
