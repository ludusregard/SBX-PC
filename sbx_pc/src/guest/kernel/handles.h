// SBX's handle table (--sbx_kernel_threads, --sbx_kernel_handles): one table
// for every kernel object the game makes (its threads, events and timers),
// with handles in SBX's own range, counted as ReXGlue's object table counts
// them:
// - a handle has a count; NtClose takes one off and the handle goes at 0;
// - a reference (ObReferenceObjectByHandle, a running thread's own) counts on
//   the object's first handle;
// - NtDuplicateObject adds a handle; DUPLICATE_CLOSE_SOURCE removes the
//   source whatever its count;
// - a named object's name goes with any of its handles;
// - the object's guest side goes once it has no handle left and nothing uses
//   it (a running thread, a wait under way, a timer firing).
//
// The objects are the game's: their guest side (the object header and the
// kernel object) is in guest memory, where SBX's waits read their state.

#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace guest::kernel::handles {

// SBX's handles: from here in steps of 4 (ReXGlue's start at 0xF8000000).
constexpr uint32_t kFirstHandle = 0xF3000000;
constexpr uint32_t kHandleRange = 0x00100000;
// The pseudo handles: the current process (no object) and thread.
constexpr uint32_t kCurrentProcessHandle = 0xFFFFFFFF;
constexpr uint32_t kCurrentThreadHandle = 0xFFFFFFFE;

enum class Kind : uint8_t { kThread, kEvent, kTimer };

// Something the table holds.
struct Object : std::enable_shared_from_this<Object> {
  explicit Object(Kind object_kind) : kind(object_kind) {}
  virtual ~Object() = default;

  const Kind kind;
  // The guest object (after its header), 0 once its guest side is gone.
  uint32_t object = 0;
  // Under Lock(): its handles, first first; its name (events), empty for
  // none; the calls using its guest side now.
  std::vector<uint32_t> handles;
  std::string name;
  uint32_t uses = 0;

  // Under Lock(): whether something besides handles and uses keeps the guest
  // side (a thread whose host thread runs).
  virtual bool Busy() const { return false; }
  // Under Lock(), once nothing keeps it: frees the guest side.
  virtual void FreeGuestSide() = 0;
};
using ObjectRef = std::shared_ptr<Object>;

// Every count and list here changes under this lock.
std::mutex& Lock();

// Whether the handle is in SBX's range (live or not).
bool IsSbxHandle(uint32_t handle);

// Under Lock(): a new handle to `object` with a count of 1; the object is
// listed by its guest address.
uint32_t AddLocked(const ObjectRef& object);

// The object behind one of SBX's live handles (the pseudo handles aren't
// translated here), null otherwise.
ObjectRef Find(uint32_t handle);
ObjectRef FindLocked(uint32_t handle);
// The object whose guest side is at `object`, null when it isn't SBX's.
ObjectRef FromGuestObject(uint32_t object);

// NtClose: one count off the handle. A dead handle is ReXGlue's answer for
// one: success where its table has room for the slot (the first 16,384 of
// either range), STATUS_INVALID_HANDLE elsewhere.
uint32_t Release(uint32_t handle);
// NtDuplicateObject: a new handle to the same object at `new_handle`.
uint32_t Duplicate(uint32_t handle, uint32_t* new_handle);
// DUPLICATE_CLOSE_SOURCE: the handle goes whatever its count.
uint32_t Remove(uint32_t handle);
// A reference: one count on the object's first handle, and its release.
void Retain(Object& object);
void Unretain(Object& object);

// Under Lock(): frees the guest side and unlists the object once nothing
// keeps it.
void FreeIfUnusedLocked(const ObjectRef& object);

// A call using an object's guest side (a wait): it isn't freed meanwhile.
class Use {
 public:
  explicit Use(ObjectRef object);
  ~Use();
  Use(const Use&) = delete;
  Use& operator=(const Use&) = delete;

 private:
  ObjectRef object_;
};

// Named objects, compared without regard to case. FindNamed gives the live
// object of `kind` the name maps to (null for none, or one of another kind);
// Name names the object (not when the name is taken).
ObjectRef FindNamed(const std::string& name, Kind kind);
void NameLocked(const ObjectRef& object, const std::string& name);

}  // namespace guest::kernel::handles
