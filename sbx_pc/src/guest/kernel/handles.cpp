// SBX's handle table (handles.h).

#include "guest/kernel/handles.h"

#include "guest/kernel/objects.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <unordered_map>

namespace guest::kernel::handles {

namespace {

struct Entry {
  ObjectRef object;
  uint32_t count = 0;
};

// By handle slot.
std::vector<Entry>& Table() {
  static std::vector<Entry> table;
  return table;
}

// Every object whose guest side is still there, by its guest address.
std::unordered_map<uint32_t, ObjectRef>& Listed() {
  static std::unordered_map<uint32_t, ObjectRef> listed;
  return listed;
}

// Names (lower case) to the handle they were given with.
std::map<std::string, uint32_t>& Names() {
  static std::map<std::string, uint32_t> names;
  return names;
}

std::string Folded(const std::string& name) {
  std::string folded = name;
  for (char& c : folded) {
    c = char(std::tolower(static_cast<unsigned char>(c)));
  }
  return folded;
}

uint32_t SlotOf(uint32_t handle) { return (handle - kFirstHandle) >> 2; }

// ReXGlue's table has room for 16,384 handles from the start (it never needed
// more) and closes a dead handle with room in it as if it were live: the
// count goes below 0 until the slot is used again. SBX's answer for a dead
// handle in either range is the same.
constexpr uint32_t kSdkTableSlots = 16384;
constexpr uint32_t kSdkFirstHandle = 0xF8000000;

bool HasRoomLocked(uint32_t handle) {
  if (IsSbxHandle(handle)) {
    return SlotOf(handle) < std::max<size_t>(kSdkTableSlots, Table().size());
  }
  return handle >= kSdkFirstHandle && handle < kSdkFirstHandle + 4 * kSdkTableSlots;
}

Entry* EntryLocked(uint32_t handle) {
  if (!IsSbxHandle(handle)) {
    return nullptr;
  }
  std::vector<Entry>& table = Table();
  const uint32_t slot = SlotOf(handle);
  if (slot >= table.size() || !table[slot].object) {
    return nullptr;
  }
  return &table[slot];
}

// The handle goes: off the object's list, its name with it.
void RemoveEntryLocked(Entry& entry, uint32_t handle) {
  ObjectRef object = std::move(entry.object);
  entry = {};
  std::vector<uint32_t>& list = object->handles;
  list.erase(std::remove(list.begin(), list.end(), handle), list.end());
  if (!object->name.empty()) {
    Names().erase(Folded(object->name));
  }
  FreeIfUnusedLocked(object);
}

void ReleaseLocked(uint32_t handle) {
  if (Entry* entry = EntryLocked(handle)) {
    if (--entry->count == 0) {
      RemoveEntryLocked(*entry, handle);
    }
  }
}

}  // namespace

std::mutex& Lock() {
  static std::mutex lock;
  return lock;
}

bool IsSbxHandle(uint32_t handle) {
  return handle >= kFirstHandle && handle < kFirstHandle + kHandleRange;
}

uint32_t AddLocked(const ObjectRef& object) {
  std::vector<Entry>& table = Table();
  size_t slot = 0;
  while (slot < table.size() && table[slot].object) {
    ++slot;
  }
  if (slot == table.size()) {
    table.emplace_back();
  }
  table[slot].object = object;
  table[slot].count = 1;
  const uint32_t handle = kFirstHandle + uint32_t(slot) * 4;
  object->handles.push_back(handle);
  if (object->object != 0) {
    Listed()[object->object] = object;
  }
  return handle;
}

ObjectRef FindLocked(uint32_t handle) {
  Entry* entry = EntryLocked(handle);
  return entry != nullptr ? entry->object : nullptr;
}

ObjectRef Find(uint32_t handle) {
  std::lock_guard lock(Lock());
  return FindLocked(handle);
}

ObjectRef FromGuestObject(uint32_t object) {
  if (object == 0) {
    return nullptr;
  }
  std::lock_guard lock(Lock());
  auto found = Listed().find(object);
  return found != Listed().end() ? found->second : nullptr;
}

uint32_t Release(uint32_t handle) {
  std::lock_guard lock(Lock());
  if (EntryLocked(handle) == nullptr) {
    return HasRoomLocked(handle) ? kStatusSuccess : kStatusInvalidHandle;
  }
  ReleaseLocked(handle);
  return kStatusSuccess;
}

uint32_t Duplicate(uint32_t handle, uint32_t* new_handle) {
  std::lock_guard lock(Lock());
  Entry* entry = EntryLocked(handle);
  if (entry == nullptr) {
    return kStatusInvalidHandle;
  }
  const ObjectRef object = entry->object;
  *new_handle = AddLocked(object);
  return kStatusSuccess;
}

uint32_t Remove(uint32_t handle) {
  std::lock_guard lock(Lock());
  Entry* entry = EntryLocked(handle);
  if (entry == nullptr) {
    return kStatusInvalidHandle;
  }
  RemoveEntryLocked(*entry, handle);
  return kStatusSuccess;
}

void Retain(Object& object) {
  std::lock_guard lock(Lock());
  if (!object.handles.empty()) {
    if (Entry* entry = EntryLocked(object.handles.front())) {
      entry->count++;
    }
  }
}

void Unretain(Object& object) {
  std::lock_guard lock(Lock());
  if (!object.handles.empty()) {
    ReleaseLocked(object.handles.front());
  }
}

void FreeIfUnusedLocked(const ObjectRef& object) {
  if (!object->handles.empty() || object->uses != 0 || object->Busy() || object->object == 0) {
    return;
  }
  Listed().erase(object->object);
  object->FreeGuestSide();
  object->object = 0;
}

Use::Use(ObjectRef object) : object_(std::move(object)) {
  std::lock_guard lock(Lock());
  object_->uses++;
}

Use::~Use() {
  std::lock_guard lock(Lock());
  object_->uses--;
  FreeIfUnusedLocked(object_);
}

ObjectRef FindNamed(const std::string& name, Kind kind) {
  std::lock_guard lock(Lock());
  auto found = Names().find(Folded(name));
  if (found == Names().end()) {
    return nullptr;
  }
  ObjectRef object = FindLocked(found->second);
  return object != nullptr && object->kind == kind ? object : nullptr;
}

void NameLocked(const ObjectRef& object, const std::string& name) {
  if (name.empty() || object->handles.empty()) {
    return;
  }
  object->name = name;
  Names().emplace(Folded(name), object->handles.front());
}

}  // namespace guest::kernel::handles
