// The archives: BUILD.DAT and BUILD_CRS.DAT with their TOCs. Archive::Load
// queues a request; the loader thread reads it (DAT or loose file), unpacks
// it (UCL) and runs its callback. See docs/game_data.md.
//
// Ids from kFirstCrsId are in BUILD_CRS, at id - kFirstCrsId in its TOC; ids
// from kFirstNewFileId are mod packages' new files, in a third TOC SBX makes
// (ArchiveAddNewFiles), all of them loose files. docs/modding.md, "New files".

#pragma once

#include "game/guest_types.h"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace game {

using guest::i32_be;
using guest::u32_be;

constexpr uint32_t kFirstCrsId = 23009;
constexpr uint32_t kFirstNewFileId = 24368;  // BUILD_CRS's 1,359 ids end before it

// The TOCs

struct TocEntry {
  u32_be start_sector;   // 2,048-byte sectors into the .DAT; 0 for a loose file.
  u32_be stored_size;
  u32_be unpacked_size;  // 0 for an asset stored as it is.
  uint8_t unknown_12[4];  // Always 0 in both TOCs.
};
GUEST_SIZE(TocEntry, 16);

// A TOC: this header, then one entry per id.
struct TocHeader {
  u32_be count;
  uint8_t unknown_4[8];
  u32_be dat_size;  // The .DAT's size in bytes.
};
GUEST_SIZE(TocHeader, 16);


// The request queue

// The game's singly linked list.
struct ListNode {
  u32_be vtable;
  u32_be next;
};
GUEST_SIZE(ListNode, 8);

struct List {
  u32_be vtable;
  u32_be deletes_nodes;  // Whether the list deletes its nodes when cleared.
  u32_be count;
  u32_be head;
  u32_be tail;
};
GUEST_SIZE(List, 20);

// Built by Archive::Load and copied into a slot.
struct LoadRequest {
  static constexpr uint32_t kUnknown1 = 0x1;  // Never set by Archive::Load.
  static constexpr uint32_t kIntoDestination = 0x4;  // Read into `destination`.
  static constexpr uint32_t kUnknown20 = 0x20;
  static constexpr uint32_t kLooseOffset = 0x80;  // Set when `loose_offset` was given.
  static constexpr uint32_t kCompressed = 0x100;
  static constexpr uint32_t kLooseFile = 0x200;
  static constexpr uint32_t kFromDat = 0x800;
  static constexpr uint32_t kHasCallback = 0x2000;
  static constexpr uint32_t kCancelable = 0x4000;  // Archive::CancelQueued may drop it.

  u32_be flags;
  u32_be id;
  u32_be loose_path;  // The file's path (a guest string), or 0.
  u32_be offset;      // Bytes into the .DAT.
  u32_be loose_offset;  // Bytes into a loose file to start at (Archive::Load's r7; 0 in play).
  u32_be size;         // Bytes to end up with: unpacked, when compressed.
  u32_be stored_size;  // Bytes to read, when compressed; else 0.
  u32_be destination;
  u32_be context;   // Passed to the callback.
  u32_be callback;  // A guest function, or 0.
};
GUEST_SIZE(LoadRequest, 40);

// One of the request slots.
struct RequestSlot {
  static constexpr int32_t kFree = -1;
  static constexpr int32_t kWaiting = 0;  // Queued, not started by the loader.

  ListNode node;
  i32_be serial;  // kFree when the slot is free.
  LoadRequest request;
  i32_be state;  // kWaiting, else the loader's step for it.
  // The loader's working fields.
  u32_be dat_offset;    // Bytes into the .DAT.
  u32_be sectors;       // read_size in 2,048-byte sectors, rounded up.
  u32_be loose_offset;  // Bytes into the loose file.
  u32_be read_size;     // Bytes to read: the stored size.
  u32_be size;          // Bytes the asset ends up as.
  u32_be data;          // Where it's read to (the destination, or a staging buffer).
  uint8_t unknown_80[4];
  u32_be chained;       // The compressed request being unpacked meanwhile.
  u32_be destination;   // A compressed request's destination, while `data` stages it.
};
GUEST_SIZE(RequestSlot, 92);
GUEST_OFFSET(RequestSlot, request, 12);
GUEST_OFFSET(RequestSlot, state, 52);
GUEST_OFFSET(RequestSlot, data, 76);
GUEST_OFFSET(RequestSlot, destination, 88);

// The game's counting semaphore. Waited on and signaled through the game's
// functions; only the count is read here.
struct GuestSemaphore {
  u32_be handle;  // The kernel's (-1 none): closed by its destructor.
  uint8_t lock[28];  // A critical section around the count.
  i32_be count;
  u32_be unknown_36;  // 1 from Init.
};
GUEST_SIZE(GuestSemaphore, 40);

// The archive's globals at 0x82694DE4.
struct ArchiveState {
  static constexpr uint32_t kSlotCount = 960;

  i32_be next_serial;
  u32_be idle_wanted;  // The loader signals `idle` once the queue drains.
  // The game's staging ring for compressed reads. The native loader uses it
  // only to hand stored UCL blocks to the game's memcpy.
  u32_be staging_half_size;  // 5 MB: each half of the staging ring.
  u32_be staging_count;       // Picks the staging ring's half for the next read.
  u32_be staging_halves[2];
  u32_be staging_in_use;
  u32_be build_toc;       // BUILD.TOC, read whole.
  u32_be build_toc_size;
  u32_be crs_toc;         // BUILD_CRS.TOC.
  u32_be crs_toc_size;
  // The car and scenery load buffer: kGameSharedBufferSize in the game,
  // --archive_shared_buffer_kb with the native Init.
  u32_be shared_buffer_size;
  u32_be shared_buffer;
  uint8_t unknown_52[48];
  RequestSlot slots[kSlotCount];
};
GUEST_OFFSET(ArchiveState, build_toc, 0x1C);
GUEST_OFFSET(ArchiveState, shared_buffer, 0x30);
GUEST_OFFSET(ArchiveState, slots, 0x64);
GUEST_SIZE(ArchiveState, 0x64 + 960 * 92);

// The archive's queue and its semaphores, at 0x826AA748.
struct ArchiveQueue {
  GuestSemaphore read_done;  // Signaled when a read has finished.
  GuestSemaphore idle;  // Archive::WaitIdle waits here.
  GuestSemaphore work;  // The loader waits here for requests.
  GuestSemaphore lock;  // Held around every change to the queue and slots.
  List requests;        // RequestSlots, oldest first.
};
GUEST_SIZE(ArchiveQueue, 180);

// The loose files' table (id, path) at 0x825F0AB0; a path of 0 ends it.
struct LooseFile {
  u32_be id;
  u32_be path;
};
GUEST_SIZE(LooseFile, 8);


// The game's size for the shared load buffer (Archive::Init's r4, from
// sub_821066D0).
constexpr uint32_t kGameSharedBufferSize = 0xC80000;

// The game's files (assets/). Set once at start-up.
void SetArchiveDataRoot(const std::filesystem::path& root);

// The course archive's file `name` (BUILD_CRS.DAT or .TOC) in `folder`, under
// the course source's prefix: the launcher's choice, else itc_map's, falling
// back to the other disc's and the plain name. Fixed for the session.
std::filesystem::path CourseFile(const std::filesystem::path& folder, const std::string& name);

// Whether this session's courses are the other disc's (Import Tuner
// Challenge's): records then stay beside the save and times aren't ranked.
bool CoursesFromOtherDisc();

// Archive::FindLooseFile's walk (sub_8209D9F8): 0 for none. The patch
// loader's wrapper checks its own files first.
uint32_t FindLooseFile(uint32_t id);

// An id's original bytes from the DAT, unpacked. Call after Archive::Init
// reads the TOCs and before the patch loader changes them, with a
// guest::Guest live. False for a loose or empty entry or a failed read.
bool ReadOriginal(uint32_t id, std::vector<uint8_t>& out, std::string& error);

// Called at Archive::Init: the native loader serves `id` from these bytes
// when its TOC entry is a loose file.
void ServeFromHost(uint32_t id, std::shared_ptr<const std::vector<uint8_t>> bytes);

// Held by a caller of Archive::Load from the call until it has written what
// the request's callback reads (the serial, a loading state). The game writes
// those after the call; a load from memory or a fast drive can finish first,
// and then the callback finds no request and the load never ends. While any
// hold is taken, the native loader keeps finished requests' callbacks back.
// Holds nest; keep them short and never wait for a load inside one.
class ArchiveCallbackHold {
 public:
  ArchiveCallbackHold();
  ~ArchiveCallbackHold();
  ArchiveCallbackHold(const ArchiveCallbackHold&) = delete;
  ArchiveCallbackHold& operator=(const ArchiveCallbackHold&) = delete;
};

// The game's calls (archive.cpp; the adapters of their guest addresses call these).

// ListNode::ListNode, List::List.
void ConstructListNode(ListNode* node, uint32_t next);
// ListNode::~ListNode, also NodeBase's and other classes' on it (a vtable first).
void DestructListNode(void* object);
void ConstructList(List* list, uint32_t deletes_nodes);

// Semaphore::Init (returns the semaphore), Acquire, Release, ~Semaphore.
GuestSemaphore* SemaphoreInit(guest::Guest& g, GuestSemaphore* semaphore);
void SemaphoreAcquire(guest::Guest& g, GuestSemaphore* semaphore);
void SemaphoreRelease(guest::Guest& g, GuestSemaphore* semaphore);
void SemaphoreDestruct(guest::Guest& g, GuestSemaphore* semaphore);

// Archive::Init (sub_8209E348), from the patch loader's wrapper. A TOC that
// can't be read ends the game.
void ArchiveInit(guest::Guest& g, uint32_t worker_pool, uint32_t shared_size);
// Archive::GetToc: the TOC an id is in (0 for a new file's without new files).
uint32_t ArchiveToc(uint32_t id);
// An id's TOC entry; nullptr for a new file's id no package gives. A stock id
// isn't checked, as the game doesn't.
TocEntry* ArchiveEntry(uint32_t id);
// The new files' TOC, `count` empty entries from kFirstNewFileId; the
// overlay then serves each (hooks/overlay.h). Once, in Archive::Init.
void ArchiveAddNewFiles(guest::Guest& g, uint32_t count);
// Archive::GetSize: the asset's bytes (unpacked); 0 for no entry.
uint32_t ArchiveAssetSize(uint32_t id);
// Archive::Load: the callback (a guest function, or 0) gets the context.
// loose_offset and size_override are 0 in play. Returns the serial, or -1
// when the queue is full.
int32_t ArchiveLoad(guest::Guest& g, uint32_t id, uint32_t destination, uint32_t callback,
                    uint32_t context, uint32_t loose_offset, uint32_t size_override);
// Archive::Cancel: true also when there's no such request; false once loading.
bool ArchiveCancel(guest::Guest& g, int32_t serial);
// Archive::CancelQueued: drops the cancelable requests not started.
void ArchiveCancelQueued(guest::Guest& g, bool wait);
// Archive::QueueLength: queued or loading.
uint32_t ArchiveQueueLength(guest::Guest& g);
void ArchiveWaitIdle(guest::Guest& g);
void ArchiveShutdown(guest::Guest& g);
// The loader's read of a loose file.
void ArchiveReadLooseFile(guest::Guest& g, RequestSlot* slot);

}  // namespace game
