// Native archive: Archive::Init and Shutdown, TOC lookups,
// Archive::Load, the request queue, UCL unpacking and the loader thread.
//
// The queue's state stays in guest memory (ArchiveState, ArchiveQueue): the
// still-recompiled loose read and semaphores share its slots and lock.

#include "game/archive.h"

#include "base/launch.h"
#include "base/load_counts.h"
#include "base/settings.h"
#include "game/app.h"
#include "game/critical_section.h"
#include "game/memory.h"
#include "game/platform_objects.h"
#include "game/std_types.h"
#include "game/threads.h"
#include "game/toc_remap.h"
#include "game/ucl.h"
#include "hooks/create_file.h"
#include "base/log.h"
#include "game/app_start_up.h"
#include "game/file_layer.h"
#include "game/files.h"
#include "hooks/patch_loader.h"
#include "launcher/loose_data.h"
#include "renderer/buffers.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

SBX_SETTING_BOOL(log_archive, false, "Logging", "Debugging",
                 "Each archive load: id, source, size and timings.");
SBX_SETTING_INT(archive_shared_buffer_kb, game::kGameSharedBufferSize / 1024, "Game", "Patches",
                "Car and scenery load buffer in KiB, for mods with bigger files. Minimum 12800.",
                sbx::kRestart);
SBX_SETTING_BOOL(itc_map, false, "Game", "ITC",
                 "Races and the parking areas load Import Tuner Challenge's map (its course archive) in place of "
                 "Shutokou Battle X's. Applies at the next start. Course records are then kept beside the save, "
                 "not in it, and the times aren't ranked online.",
                 sbx::kRestart);
SBX_SETTING_REQUIRES(itc_map, "DATA/BUILD/TXR/ITC_BUILD_CRS.DAT",
                     "needs Import Tuner Challenge installed with the launcher (its course archive).");
SBX_SETTING_DECLARE(bool, loose_data);  // hooks/patch_loader.cpp

namespace {

std::filesystem::path g_data_root;

void RequireGameData();

// The archive's .DAT, removed after its loose folder was unpacked whole
// (launcher/loose_data.h, PACKED_REMOVED.txt), when `path` is that file and
// it's gone. The loose folder then serves every id it had data for.
bool DatRemoved(const std::filesystem::path& path, bool crs) {
  const std::filesystem::path removed = launcher::loose::RemovedDat(g_data_root, crs);
  std::error_code ec;
  return !removed.empty() && removed == path && !std::filesystem::exists(path, ec);
}

// Files served from host memory (ServeFromHost), read by the loader thread.
std::mutex g_host_files_mutex;
std::unordered_map<uint32_t, std::shared_ptr<const std::vector<uint8_t>>> g_host_files;

std::shared_ptr<const std::vector<uint8_t>> HostFile(uint32_t id) {
  std::lock_guard lock(g_host_files_mutex);
  auto it = g_host_files.find(id);
  return it != g_host_files.end() ? it->second : nullptr;
}

}  // namespace

namespace game {

// With the native archive the game's data is checked here, at start-up: the
// game can't run without it.
void SetArchiveDataRoot(const std::filesystem::path& root) {
  g_data_root = root;
  RequireGameData();
}

// Worked out once, at the first course archive open: the launcher's
// --course-source wins; else itc_map when the other disc's courses are
// installed; else SBX's (or whichever disc's courses are there).
const std::string& CourseSource() {
  static const std::string source = [] {
    const std::string& launched = sbx::launch::Get().course_source;
    const bool wanted = SBX_GET(itc_map);
    if (!launched.empty()) {
      if (wanted && launched != "itc") {
        SBX_LOG_INFO("archive: itc_map is on, but the launcher picked the {} courses", launched);
      }
      return launched;
    }
    if (!wanted) {
      return std::string();
    }
    if (!SBX_SETTING(itc_map).available()) {
      SBX_LOG_WARN("archive: itc_map is on, but Import Tuner Challenge's courses aren't installed: SBX's map loads");
      return std::string();
    }
    SBX_LOG_INFO("archive: itc_map: the courses come from Import Tuner Challenge's archive");
    return std::string("itc");
  }();
  return source;
}

std::filesystem::path CourseFile(const std::filesystem::path& folder, const std::string& name) {
  const bool itc = CourseSource() == "itc";
  std::error_code error;
  for (const char* prefix : {itc ? "ITC" : "SBX", itc ? "SBX" : "ITC"}) {
    const std::filesystem::path path = folder / (std::string(prefix) + "_" + name);
    if (std::filesystem::exists(path, error)) {
      return path;
    }
  }
  return folder / name;
}

bool CoursesFromOtherDisc() {
  return !g_data_root.empty() &&
         CourseFile(g_data_root / "DATA" / "BUILD" / "TXR", "BUILD_CRS.DAT").filename().string().starts_with("ITC_");
}

}  // namespace game

namespace {

using game::ArchiveQueue;
using game::ArchiveState;
using game::GuestSemaphore;
using game::kFirstCrsId;
using game::kFirstNewFileId;
using game::List;
using game::ListNode;
using game::LoadRequest;
using game::LooseFile;
using game::RequestSlot;
using game::TocEntry;
using game::TocHeader;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::u32_be;

constexpr uint32_t kArchiveState = 0x82694DE4;
constexpr uint32_t kArchiveQueue = 0x826AA748;
constexpr uint32_t kLooseFiles = 0x825F0AB0;

constexpr uint32_t kListNodeVtable = 0x82000A40;
constexpr uint32_t kListVtable = 0x820125F0;

constexpr uint32_t kLoadFlags =
    LoadRequest::kCancelable | LoadRequest::kUnknown20 | LoadRequest::kIntoDestination;

ArchiveState& State() { return *At<ArchiveState>(kArchiveState); }
ArchiveQueue& Queue() { return *At<ArchiveQueue>(kArchiveQueue); }

// The new files' TOC (ArchiveAddNewFiles), in guest memory as the game's
// two are; 0 without new files.
uint32_t g_new_files_toc = 0;

uint32_t TocFor(uint32_t id) {
  if (id < kFirstCrsId) {
    return State().build_toc;
  }
  return id < kFirstNewFileId ? uint32_t(State().crs_toc) : g_new_files_toc;
}

// The id within its archive.
uint32_t IndexIn(uint32_t id) {
  if (id < kFirstCrsId) {
    return id;
  }
  return id < kFirstNewFileId ? id - kFirstCrsId : id - kFirstNewFileId;
}

// Stock ids as the game reads them, unchecked; a new file's id past the new
// files has none.
TocEntry* EntryFor(uint32_t id) {
  const uint32_t toc = TocFor(id);
  if (id >= kFirstNewFileId && (toc == 0 || IndexIn(id) >= At<TocHeader>(toc)->count)) {
    return nullptr;
  }
  return guest::Element<TocEntry>(toc + uint32_t(sizeof(TocHeader)), IndexIn(id));
}

// The list

bool Append(List& list, ListNode* node) {
  if (node == nullptr) {
    return false;
  }
  if (ListNode* tail = At<ListNode>(list.tail)) {
    tail->next = AddressOf(node);
  } else {
    list.head = AddressOf(node);
  }
  node->next = 0;
  list.tail = AddressOf(node);
  list.count += 1;
  return true;
}

bool Remove(List& list, ListNode* node) {
  if (node == nullptr) {
    return false;
  }
  ListNode* previous = nullptr;
  ListNode* at = At<ListNode>(list.head);
  while (at != nullptr && at != node) {
    previous = at;
    at = At<ListNode>(at->next);
  }
  if (at == nullptr) {
    return false;
  }
  // The removed node keeps its link, so a walk standing on it can go on.
  if (previous != nullptr) {
    previous->next = at->next;
  }
  if (At<ListNode>(list.head) == at) {
    list.head = at->next;
  }
  if (At<ListNode>(list.tail) == at) {
    list.tail = AddressOf(previous);
  }
  list.count -= 1;
  return true;
}

// List::DeleteNodes (sub_822926C8)
void DeleteNodes(Guest& g, uint32_t node, bool delete_nodes) {
  while (node != 0) {
    ListNode* at = At<ListNode>(node);
    node = at->next;
    if (delete_nodes) {
      g.CallVirtual(at, guest::kDeletingDestructorSlot, 1);
    }
  }
}

// List::Clear (sub_82292730)
void Clear(Guest& g, List& list) {
  DeleteNodes(g, list.head, list.deletes_nodes != 0);
  list.count = 0;
  list.head = 0;
  list.tail = 0;
}

// List::~List (sub_82292778)
void DestroyList(Guest& g, List& list) {
  list.vtable = kListVtable;
  Clear(g, list);
}

// A deleting destructor's flag (bit 0).
void DeleteIf(Guest& g, void* object, uint32_t flags) {
  if ((flags & 1) != 0) {
    game::memory::OperatorDelete(g, object);  // operator delete
  }
}

// The queue

// A semaphore is a kernel event and a count under a lock: Wait blocks on
// the event while the count is 0 or less, then takes one.

// Semaphore::Init (sub_82577E70)
void InitSemaphore(Guest& g, GuestSemaphore& semaphore) {
  game::EventCreate(g, At<game::GameEvent>(AddressOf(&semaphore)));  // Event::Event
  game::CriticalSectionInit(g, AddressOf(&semaphore.lock));
  semaphore.count = 1;
  semaphore.unknown_36 = 1;
}

// Semaphore::Wait (sub_82577EF0)
void Wait(Guest& g, GuestSemaphore& semaphore) {
  const uint32_t lock = AddressOf(&semaphore.lock);
  game::CriticalSectionEnter(g, lock);
  while (semaphore.count <= 0) {
    game::kernel::LeaveCriticalSection(g, lock);  // LeaveCriticalSection
    // The timeout (-1, none) is a word on the original's frame.
    guest::StackFrame frame(g.ctx, 128);
    *At<u32_be>(frame.Local(80)) = 0xFFFFFFFFu;
    game::EventWait(g, At<game::GameEvent>(AddressOf(&semaphore)), At<guest::u32_be>(frame.Local(80)));  // Event::Wait
    game::CriticalSectionEnter(g, lock);
  }
  semaphore.count = semaphore.count - 1;
  game::kernel::LeaveCriticalSection(g, lock);
}

// Semaphore::Signal (sub_82577F68)
void Signal(Guest& g, GuestSemaphore& semaphore) {
  const uint32_t lock = AddressOf(&semaphore.lock);
  game::CriticalSectionEnter(g, lock);
  semaphore.count = semaphore.count + 1;
  game::kernel::LeaveCriticalSection(g, lock);  // LeaveCriticalSection
  game::EventSignal(g, At<game::GameEvent>(AddressOf(&semaphore)));  // Event::Set
}

class QueueLock {
 public:
  explicit QueueLock(Guest& g) : g_(g) { Wait(g_, Queue().lock); }
  ~QueueLock() { Signal(g_, Queue().lock); }
  QueueLock(const QueueLock&) = delete;
  QueueLock& operator=(const QueueLock&) = delete;

 private:
  Guest& g_;
};

// RequestSlot::kFree finds a free slot.
RequestSlot* FindSlot(int32_t serial) {
  for (RequestSlot& slot : State().slots) {
    if (slot.serial == serial) {
      return &slot;
    }
  }
  return nullptr;
}

void ClearLoaderFields(RequestSlot& slot) {
  slot.dat_offset = 0;
  slot.sectors = 0;
  slot.loose_offset = 0;
  slot.read_size = 0;
  slot.size = 0;
  slot.data = 0;
  std::memset(slot.unknown_80, 0, sizeof(slot.unknown_80));
  slot.chained = 0;
  slot.destination = 0;
}

// Returns the serial, or -1 when every slot is taken.
int32_t QueueRequest(Guest& g, const LoadRequest& request) {
  QueueLock lock(g);
  RequestSlot* slot = FindSlot(RequestSlot::kFree);
  if (slot == nullptr) {
    return -1;
  }
  // Wake the loader if it's idle: nothing queued and no wake pending.
  ArchiveQueue& queue = Queue();
  if (queue.requests.head == 0 && queue.work.count == 0) {
    Signal(g, queue.work);
  }

  const int32_t serial = State().next_serial;
  slot->serial = serial;
  slot->request = request;
  ClearLoaderFields(*slot);
  slot->state = RequestSlot::kWaiting;
  // Serials wrap to 0 at 0x7FFFFFFF.
  State().next_serial = (serial + 1 < 0x7FFFFFFF) ? serial + 1 : 0;
  Append(queue.requests, &slot->node);
  return serial;
}

// Archive::WaitIdle
void WaitIdle(Guest& g) {
  {
    QueueLock lock(g);
    if (Queue().requests.count != 0) {
      State().idle_wanted = 1;
    }
  }
  if (State().idle_wanted != 0) {
    const auto start = std::chrono::steady_clock::now();
    Wait(g, Queue().idle);
    if (base::load_counts::On()) {
      base::load_counts::g_idle_wait_us.fetch_add(
          base::load_counts::Microseconds(std::chrono::steady_clock::now() - start),
          std::memory_order_relaxed);
    }
  }
}

// The loader thread
//
// DAT reads run on a host reader thread into host memory, so the next
// request is read while the current one is unpacked and its callback runs.
// Compressed entries have no size limit (the game used a 5 MB staging ring).
// Loose files go through the game's file class on the loader thread.
//
// Kept as the game has it: callbacks run on the loader thread, one per
// request, in queue order. The next request is marked started (Archive::Cancel
// then refuses it) at the game's point: before the current callback when the
// current one is compressed, after it otherwise. A read ahead of that point
// is host-only and dropped if the request is cancelled.

constexpr uint32_t kSectorSize = 2048;
// The serial of the request whose callback ran last (no reader found).
constexpr uint32_t kCallbackSerial = 0x825F0A8C;

using Clock = std::chrono::steady_clock;

double MillisecondsSince(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// BUILD.DAT and BUILD_CRS.DAT on the host.
struct DatFiles {
  std::ifstream build;
  std::ifstream crs;
  uint64_t build_size = 0;
  uint64_t crs_size = 0;

  bool Open() {
    const std::filesystem::path folder = g_data_root / "DATA" / "BUILD" / "TXR";
    return OpenOne(build, build_size, folder / "BUILD.DAT", false) &&
           OpenOne(crs, crs_size, game::CourseFile(folder, "BUILD_CRS.DAT"), true);
  }

  // A removed archive (DatRemoved) opens as empty: every read of it fails.
  static bool OpenOne(std::ifstream& file, uint64_t& size, const std::filesystem::path& path, bool is_crs) {
    if (DatRemoved(path, is_crs)) {
      size = 0;
      return true;
    }
    std::error_code error;
    size = std::filesystem::file_size(path, error);
    if (error) {
      SBX_LOG_ERROR("archive: can't open {}: {}", path.string(), error.message());
      return false;
    }
    file.open(path, std::ios::binary);
    if (!file) {
      SBX_LOG_ERROR("archive: can't open {}", path.string());
      return false;
    }
    return true;
  }

  // Cut short at the file's end. Returns the bytes read, or -1.
  int64_t Read(uint32_t id, uint64_t offset, uint8_t* to, uint64_t size) {
    std::ifstream& file = id < kFirstCrsId ? build : crs;
    const uint64_t file_size = id < kFirstCrsId ? build_size : crs_size;
    if (!file.is_open()) {
      SBX_LOG_ERROR("archive: id {}: its .DAT was removed after the unpack and DATA's loose folder doesn't serve "
                    "it; repair from the disc",
                    id);
      return -1;
    }
    if (offset > file_size) {
      return -1;
    }
    size = std::min(size, file_size - offset);
    file.clear();
    file.seekg(std::streamoff(offset));
    file.read(reinterpret_cast<char*>(to), std::streamsize(size));
    return file ? int64_t(size) : -1;
  }
};

// A DAT read covers whole sectors of the stored size, as the game reads.
uint32_t ReadSize(const LoadRequest& request) {
  return (request.flags & LoadRequest::kCompressed) != 0 ? uint32_t(request.stored_size)
                                                          : uint32_t(request.size);
}

uint32_t SectorsToRead(const LoadRequest& request) {
  return uint32_t((uint64_t(ReadSize(request)) + kSectorSize - 1) / kSectorSize);
}

uint32_t DatOffset(const LoadRequest& request) {
  return (request.flags & LoadRequest::kFromDat) != 0 ? uint32_t(request.offset) : 0;
}

struct DatRead {
  // A buffer that grew past this is freed once its request is done.
  static constexpr size_t kKeptCapacity = 16 * 1024 * 1024;

  RequestSlot* slot = nullptr;
  int32_t serial = RequestSlot::kFree;
  uint32_t id = 0;
  uint32_t offset = 0;
  uint64_t length = 0;  // Whole sectors.

  std::unique_ptr<uint8_t[]> bytes;
  size_t capacity = 0;
  size_t size = 0;  // Bytes read.
  bool ok = false;
  double read_ms = 0;

  void Prepare(RequestSlot& for_slot) {
    slot = &for_slot;
    serial = for_slot.serial;
    id = for_slot.request.id;
    offset = DatOffset(for_slot.request);
    length = uint64_t(SectorsToRead(for_slot.request)) * kSectorSize;
    if (capacity < length) {
      // A failed allocation (an absurd size from a broken TOC) fails the read.
      bytes.reset(new (std::nothrow) uint8_t[length]);
      capacity = bytes ? length : 0;
    }
    size = 0;
    ok = false;
    read_ms = 0;
  }

  // The same request, still queued under the same serial.
  bool IsFor(const RequestSlot& for_slot) const {
    return slot == &for_slot && serial == for_slot.serial && id == for_slot.request.id &&
           offset == DatOffset(for_slot.request) &&
           length == uint64_t(SectorsToRead(for_slot.request)) * kSectorSize;
  }

  void Release() {
    slot = nullptr;
    serial = RequestSlot::kFree;
    if (capacity > kKeptCapacity) {
      bytes.reset();
      capacity = 0;
    }
  }
};

// One read at a time.
class DatReader {
 public:
  explicit DatReader(DatFiles& dats) : dats_(dats) {
    // It lives as long as the loader thread, which never returns.
    std::thread([this] { Run(); }).detach();
  }

  // The reader must be idle: the loader has at most one read in flight.
  void Start(DatRead& read) {
    std::lock_guard lock(mutex_);
    job_ = &read;
    busy_ = true;
    wake_.notify_all();
  }

  void Finish() {
    std::unique_lock lock(mutex_);
    wake_.wait(lock, [this] { return !busy_; });
  }

 private:
  void Run() {
    for (;;) {
      DatRead* read;
      {
        std::unique_lock lock(mutex_);
        wake_.wait(lock, [this] { return job_ != nullptr; });
        read = job_;
        job_ = nullptr;
      }
      const auto start = Clock::now();
      const int64_t got = read->capacity >= read->length
                              ? dats_.Read(read->id, read->offset, read->bytes.get(), read->length)
                              : -1;
      read->ok = got >= 0;
      read->size = got >= 0 ? size_t(got) : 0;
      read->read_ms = MillisecondsSince(start);
      {
        std::lock_guard lock(mutex_);
        busy_ = false;
      }
      wake_.notify_all();
    }
  }

  DatFiles& dats_;
  std::mutex mutex_;
  std::condition_variable wake_;
  DatRead* job_ = nullptr;
  bool busy_ = false;
};

struct Loader {
  DatFiles dats;
  std::unique_ptr<DatReader> reader;
  DatRead reads[2];  // The current request's and the next one's.
};

bool FromDat(const RequestSlot& slot) {
  return (slot.request.flags & LoadRequest::kLooseFile) == 0;
}

bool Compressed(const RequestSlot& slot) {
  return (slot.request.flags & LoadRequest::kCompressed) != 0;
}

// Whether the game starts `next` before `current` is unpacked and delivered.
bool StartsEarly(const RequestSlot& current, const RequestSlot& next) {
  const uint32_t current_flags = current.request.flags;
  const uint32_t next_flags = next.request.flags;
  if ((current_flags & LoadRequest::kCompressed) == 0) {
    return false;
  }
  if ((current_flags & next_flags & LoadRequest::kUnknown1) != 0) {
    return false;
  }
  if ((next_flags & LoadRequest::kCompressed) == 0 &&
      (current_flags & next_flags & LoadRequest::kIntoDestination) != 0 &&
      next.request.destination == current.request.destination) {
    return false;
  }
  return true;
}

// The first request the loader hasn't started, or nullptr. Under the lock.
RequestSlot* FirstWaiting() {
  RequestSlot* slot = At<RequestSlot>(Queue().requests.head);
  while (slot != nullptr && slot->state != RequestSlot::kWaiting) {
    slot = At<RequestSlot>(slot->node.next);
  }
  return slot;
}

// The next waiting request, marked started so Archive::Cancel leaves it.
// With `current`, only when StartsEarly allows it.
RequestSlot* StartNext(Guest& g, const RequestSlot* current = nullptr) {
  QueueLock lock(g);
  RequestSlot* slot = FirstWaiting();
  if (slot == nullptr || (current != nullptr && !StartsEarly(*current, *slot))) {
    return nullptr;
  }
  // Use up a wake left by Archive::Queue, as the game's picker does (never
  // blocks: the count isn't 0).
  if (Queue().work.count != 0) {
    Wait(g, Queue().work);
  }

  const LoadRequest& request = slot->request;
  const uint32_t flags = request.flags;
  ClearLoaderFields(*slot);
  slot->state = (flags & LoadRequest::kLooseFile) != 0 ? 7 : 5;  // The game's read steps.
  slot->dat_offset = DatOffset(request);
  if ((flags & LoadRequest::kLooseOffset) != 0) {
    slot->loose_offset = request.loose_offset;
  }
  slot->size = request.size;
  slot->read_size = ReadSize(request);
  slot->sectors = SectorsToRead(request);
  // The data goes straight to the destination (the game stages compressed
  // data in its ring).
  slot->data = request.destination;
  if ((flags & LoadRequest::kCompressed) != 0) {
    slot->destination = request.destination;
  }
  return slot;
}

// What to read ahead.
RequestSlot* PeekNext(Guest& g) {
  QueueLock lock(g);
  return FirstWaiting();
}

// The room left in the shared load buffer (the set b and c bodies go in
// with no size check); no limit elsewhere.
uint64_t RoomAt(uint32_t destination) {
  const ArchiveState& state = State();
  const uint32_t buffer = state.shared_buffer;
  const uint32_t size = state.shared_buffer_size;
  if (buffer == 0 || destination < buffer || destination - buffer >= size) {
    return UINT64_MAX;
  }
  return uint64_t(size) - (destination - buffer);
}

// A load that doesn't fit isn't written, but its callback still runs: the
// game has no failed-load path but the dirty-disc screen, and a truncated XPR
// would point past the buffer.
bool Fits(const RequestSlot& slot) {
  const uint64_t room = RoomAt(slot.request.destination);
  if (uint64_t(slot.request.size) <= room) {
    return true;
  }
  SBX_LOG_ERROR("archive: id {} ({} bytes) doesn't fit the shared load buffer ({} bytes from "
                "{:08X}); not loaded. A bigger --archive_shared_buffer_kb makes room",
                uint32_t(slot.request.id), uint32_t(slot.request.size), room,
                uint32_t(slot.request.destination));
  return false;
}

// Stored UCL blocks go through the game's memcpy, which the renderer watches
// for copies into GPU memory. The source must be guest memory, so it's staged
// in the game's staging ring.
void CopyStoredBlock(Guest& g, uint8_t* to, const uint8_t* from, size_t size) {
  const ArchiveState& state = State();
  const uint32_t ring = state.staging_halves[0];
  const uint32_t ring_size = 2 * uint32_t(state.staging_half_size);
  if (ring == 0 || ring_size == 0) {
    std::memcpy(to, from, size);
    return;
  }
  while (size != 0) {
    const uint32_t part = uint32_t(std::min<size_t>(size, ring_size));
    std::memcpy(At<uint8_t>(ring), from, part);
    renderer::Memcpy(g, AddressOf(to), ring, part);  // memcpy
    to += part;
    from += part;
    size -= part;
  }
}

// For --log_archive.
struct LoadTimes {
  double read_ms = 0;
  double waited_ms = 0;
  double unpack_ms = 0;  // Or the copy.
  double callback_ms = 0;
};

// Unpacks or copies a finished DAT read into the destination.
void Deliver(Guest& g, RequestSlot& slot, const DatRead& read, LoadTimes& times) {
  const LoadRequest& request = slot.request;
  const auto start = Clock::now();
  if (!read.ok) {
    SBX_LOG_ERROR("archive: reading id {} ({} bytes at {}) failed", uint32_t(request.id),
                  read.length, read.offset);
  } else if (Fits(slot)) {
    uint8_t* destination = At<uint8_t>(request.destination);
    if (Compressed(slot)) {
      const size_t stream_length = ucl::StreamLength(read.bytes.get(), read.size);
      const bool ok = stream_length != 0 &&
                      ucl::Unpack({read.bytes.get(), stream_length},
                                  {destination, uint32_t(request.size)},
                                  [&g](uint8_t* to, const uint8_t* from, size_t size) {
                                    CopyStoredBlock(g, to, from, size);
                                  });
      if (!ok) {
        SBX_LOG_ERROR("archive: id {} didn't unpack to its {} bytes", uint32_t(request.id),
                      uint32_t(request.size));
      }
    } else {
      // The game's read also writes the rest of the last sector; nothing
      // reads it.
      const size_t size = std::min<size_t>(uint32_t(request.size), read.size);
      if (size < uint32_t(request.size)) {
        SBX_LOG_ERROR("archive: id {}: {} of its {} bytes read", uint32_t(request.id), size,
                      uint32_t(request.size));
      }
      std::memcpy(destination, read.bytes.get(), size);
    }
  }
  times.unpack_ms = MillisecondsSince(start);
}

// Callers' holds (ArchiveCallbackHold).
std::mutex g_hold_mutex;
std::condition_variable g_hold_released;
int g_holds = 0;

// Waits until no caller is between Archive::Load and writing its request's
// serial or state.
void WaitForHolds() {
  std::unique_lock lock(g_hold_mutex);
  g_hold_released.wait(lock, [] { return g_holds == 0; });
}

// Runs the callback and frees the slot.
void FinishRequest(Guest& g, RequestSlot& slot) {
  const LoadRequest& request = slot.request;
  if ((request.flags & LoadRequest::kHasCallback) != 0) {
    WaitForHolds();
    *At<u32_be>(kCallbackSerial) = uint32_t(slot.serial);
    g.CallAddress(request.callback, uint32_t(slot.serial), uint32_t(slot.data),
                  uint32_t(request.size), uint32_t(request.context));
  }
  QueueLock lock(g);
  Remove(Queue().requests, &slot.node);
  slot.serial = RequestSlot::kFree;
  slot.state = RequestSlot::kWaiting;
  slot.request.flags = 0;
}

void LogLoad(const RequestSlot& slot, const LoadTimes& times) {
  const uint32_t id = slot.request.id;
  if (!FromDat(slot)) {
    SBX_LOG_INFO("archive: id {} from a loose file, {} bytes: read {:.2f} ms (on the loader "
                 "thread), callback {:.2f} ms",
                 id, uint32_t(slot.request.size), times.read_ms, times.callback_ms);
    return;
  }
  // The loader only waited for the part the previous delivery didn't cover.
  const double overlapped = std::max(0.0, times.read_ms - times.waited_ms);
  SBX_LOG_INFO("archive: id {} from {}, {} bytes{}: read {:.2f} ms ({:.2f} ms waited for, "
               "{:.2f} ms overlapped), {} {:.2f} ms, callback {:.2f} ms",
               id, id < kFirstCrsId ? "BUILD.DAT" : "BUILD_CRS.DAT", uint32_t(slot.request.size),
               Compressed(slot) ? " (compressed)" : "", times.read_ms, times.waited_ms,
               overlapped, Compressed(slot) ? "unpack" : "copy", times.unpack_ms,
               times.callback_ms);
}

// Loads queued requests in order until none is waiting.
void LoadQueued(Guest& g, Loader& loader) {
  DatRead* current_read = &loader.reads[0];
  DatRead* ahead = &loader.reads[1];  // The next request's read, when started.
  RequestSlot* slot = StartNext(g);
  while (slot != nullptr) {
    LoadTimes times;
    const bool from_dat = FromDat(*slot);

    // Use the read started ahead, or start one now.
    if (ahead->slot != nullptr && !(from_dat && ahead->IsFor(*slot))) {
      loader.reader->Finish();  // Not this request's (it was cancelled): dropped.
      ahead->Release();
    }
    const auto wait_start = Clock::now();
    if (from_dat) {
      if (ahead->slot != nullptr) {
        std::swap(current_read, ahead);
      } else {
        current_read->Prepare(*slot);
        loader.reader->Start(*current_read);
      }
      loader.reader->Finish();
      times.waited_ms = MillisecondsSince(wait_start);
      times.read_ms = current_read->read_ms;
    } else {
      // The game's loose read signals read_done, taken back here as the
      // game's loader does.
      if (Compressed(*slot)) {
        SBX_LOG_ERROR("archive: id {} is a compressed loose file; not supported",
                      uint32_t(slot->request.id));
      } else if (slot->request.loose_path == 0) {
        // An id with no entry (ArchiveLoad logged it): nothing to read.
      } else if (auto host = HostFile(slot->request.id)) {
        // A texture library XPR built at start-up: copied as the loose read
        // would.
        if (Fits(*slot)) {
          const uint64_t from = std::min<uint64_t>(uint32_t(slot->loose_offset), host->size());
          const uint64_t size = std::min<uint64_t>(uint32_t(slot->read_size), host->size() - from);
          std::memcpy(At<uint8_t>(slot->data), host->data() + from, size_t(size));
        }
      } else if (Fits(*slot)) {
        ArchiveReadLooseFile(g, slot);  // the loose read
        Wait(g, Queue().read_done);
      }
      times.waited_ms = MillisecondsSince(wait_start);
      times.read_ms = times.waited_ms;
    }

    // Read the next request during this delivery; mark it started only
    // where the game would.
    if (RequestSlot* following = PeekNext(g); following != nullptr && FromDat(*following)) {
      ahead->Prepare(*following);
      loader.reader->Start(*ahead);
    }
    RequestSlot* next = StartNext(g, slot);

    if (from_dat) {
      Deliver(g, *slot, *current_read, times);
      current_read->Release();
    }
    const auto callback_start = Clock::now();
    const RequestSlot finished = *slot;  // For the log, once the slot is free.
    FinishRequest(g, *slot);
    times.callback_ms = MillisecondsSince(callback_start);
    base::load_counts::AddFile(uint32_t(finished.request.size), times.waited_ms,
                               times.callback_ms);
    if (SBX_GET(log_archive)) {
      LogLoad(finished, times);
    }

    slot = next != nullptr ? next : StartNext(g);
  }
  if (ahead->slot != nullptr) {
    loader.reader->Finish();
    ahead->Release();
  }
}

[[noreturn]] void RunLoader(Guest& g, Loader& loader) {
  for (;;) {
    Wait(g, Queue().work);
    LoadQueued(g, loader);
    // Archive::WaitIdle.
    if (State().idle_wanted != 0) {
      State().idle_wanted = 0;
      Signal(g, Queue().idle);
    }
  }
}

}  // namespace

namespace game {

uint32_t FindLooseFile(uint32_t id) {
  // The original also reads a second table after 23,009 entries; the table
  // ends long before that.
  for (const LooseFile* file = At<LooseFile>(kLooseFiles); file->path != 0; file++) {
    if (file->id == id) {
      return file->path;
    }
  }
  return 0;
}

bool ReadOriginal(uint32_t id, std::vector<uint8_t>& out, std::string& error) {
  const uint32_t toc = TocFor(id);
  if (id >= kFirstNewFileId || !toc || IndexIn(id) >= At<TocHeader>(toc)->count) {
    error = "not an id of the archives";
    return false;
  }
  const TocEntry& entry = *EntryFor(id);
  const uint32_t stored = entry.stored_size, unpacked = entry.unpacked_size;
  if (entry.start_sector == 0) {
    error = stored ? "a loose file on the disc" : "an empty entry";
    return false;
  }
  const std::filesystem::path folder = g_data_root / "DATA" / "BUILD" / "TXR";
  const std::filesystem::path dat = id < kFirstCrsId
                                        ? folder / "BUILD.DAT"
                                        : game::CourseFile(folder, "BUILD_CRS.DAT");
  if (DatRemoved(dat, id >= kFirstCrsId)) {
    error = dat.filename().string() + " was removed after the unpack";
    return false;
  }
  std::ifstream in(dat, std::ios::binary);
  std::vector<uint8_t> bytes(stored);
  in.seekg(std::streamoff(uint64_t(uint32_t(entry.start_sector)) * 2048));
  in.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size()));
  if (!in) {
    error = "can't read it from " + dat.filename().string();
    return false;
  }
  if (unpacked == 0) {
    out = std::move(bytes);
    return true;
  }
  out.assign(unpacked, 0);
  const size_t length = ucl::StreamLength(bytes.data(), bytes.size());
  if (length == 0 || !ucl::Unpack({bytes.data(), length}, {out.data(), out.size()})) {
    error = "it doesn't unpack";
    return false;
  }
  return true;
}

ArchiveCallbackHold::ArchiveCallbackHold() {
  std::lock_guard lock(g_hold_mutex);
  g_holds++;
}

ArchiveCallbackHold::~ArchiveCallbackHold() {
  std::lock_guard lock(g_hold_mutex);
  if (--g_holds == 0) {
    g_hold_released.notify_all();
  }
}

TocEntry* ArchiveEntry(uint32_t id) { return EntryFor(id); }

void ArchiveAddNewFiles(Guest& g, uint32_t count) {
  if (count == 0 || g_new_files_toc != 0) {
    return;
  }
  const uint32_t size = (count + 1) * uint32_t(sizeof(TocEntry));
  const uint32_t toc = memory::OperatorNew(g, size);  // operator new; never freed
  if (toc == 0) {
    SBX_LOG_ERROR("archive: no memory for the {} new files' TOC; they aren't served", count);
    return;
  }
  std::memset(At<uint8_t>(toc), 0, size);
  At<TocHeader>(toc)->count = count;
  g_new_files_toc = toc;
}

void ServeFromHost(uint32_t id, std::shared_ptr<const std::vector<uint8_t>> bytes) {
  std::lock_guard lock(g_host_files_mutex);
  g_host_files[id] = std::move(bytes);
}

}  // namespace game

#define SBX_ARCHIVE_FALLBACK(name)     \
  GUEST_FUNC_PROLOGUE();               \
  Guest g(ctx, base);

// The list

// ListNode::ListNode
void game::ConstructListNode(ListNode* node, uint32_t next) {
  node->next = next;
  node->vtable = kListNodeVtable;
}

extern "C" GUEST_FUNC(sub_822925A8) {
  SBX_ARCHIVE_FALLBACK(sub_822925A8)
  game::ConstructListNode(At<ListNode>(ctx.r3.u32), ctx.r4.u32);
}

// List::List: whether it deletes its nodes.
void game::ConstructList(List* list, uint32_t deletes_nodes) {
  list->deletes_nodes = deletes_nodes;
  list->vtable = kListVtable;
  list->count = 0;
  list->head = 0;
  list->tail = 0;
}

extern "C" GUEST_FUNC(sub_822925C0) {
  SBX_ARCHIVE_FALLBACK(sub_822925C0)
  game::ConstructList(At<List>(ctx.r3.u32), ctx.r4.u32);
}

// List::Append
extern "C" GUEST_FUNC(sub_822925E8) {
  SBX_ARCHIVE_FALLBACK(sub_822925E8)
  ctx.r3.u64 = Append(*At<List>(ctx.r3.u32), At<ListNode>(ctx.r4.u32)) ? 1 : 0;
}

// List::Remove
extern "C" GUEST_FUNC(sub_82292640) {
  SBX_ARCHIVE_FALLBACK(sub_82292640)
  ctx.r3.u64 = Remove(*At<List>(ctx.r3.u32), At<ListNode>(ctx.r4.u32)) ? 1 : 0;
}

// List::DeleteNodes
extern "C" GUEST_FUNC(sub_822926C8) {
  SBX_ARCHIVE_FALLBACK(sub_822926C8)
  DeleteNodes(g, ctx.r3.u32, ctx.r4.u32 != 0);
}

// List::Clear
extern "C" GUEST_FUNC(sub_82292730) {
  SBX_ARCHIVE_FALLBACK(sub_82292730)
  Clear(g, *At<List>(ctx.r3.u32));
}

// List::~List, also the request queue's.
extern "C" GUEST_FUNC(sub_82292778) {
  SBX_ARCHIVE_FALLBACK(sub_82292778)
  DestroyList(g, *At<List>(ctx.r3.u32));
}

// List::~List (deleting)
extern "C" GUEST_FUNC(sub_82292788) {
  SBX_ARCHIVE_FALLBACK(sub_82292788)
  const uint32_t list = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestroyList(g, *At<List>(list));
  DeleteIf(g, At<List>(list), flags);
  ctx.r3.u64 = list;
}

// RequestQueue::~RequestQueue (deleting)
extern "C" GUEST_FUNC(sub_8209D9A8) {
  SBX_ARCHIVE_FALLBACK(sub_8209D9A8)
  const uint32_t queue = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestroyList(g, *At<List>(queue));
  DeleteIf(g, At<List>(queue), flags);
  ctx.r3.u64 = queue;
}

// ListNode::~ListNode, also NodeBase's and other classes' on it: the
// object's vtable (its first word) set back to ListNode's.
void game::DestructListNode(void* object) {
  static_cast<ListNode*>(object)->vtable = kListNodeVtable;
}

extern "C" GUEST_FUNC(sub_822426A0) {
  SBX_ARCHIVE_FALLBACK(sub_822426A0)
  game::DestructListNode(At<ListNode>(ctx.r3.u32));
}

// RequestSlot::~RequestSlot (deleting)
extern "C" GUEST_FUNC(sub_82238758) {
  SBX_ARCHIVE_FALLBACK(sub_82238758)
  const uint32_t slot = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  At<ListNode>(slot)->vtable = kListNodeVtable;
  DeleteIf(g, At<ListNode>(slot), flags);
  ctx.r3.u64 = slot;
}

// The archive's exit handlers.
extern "C" GUEST_FUNC(sub_825C0058) {
  SBX_ARCHIVE_FALLBACK(sub_825C0058)
  DestroyList(g, Queue().requests);
}
extern "C" GUEST_FUNC(sub_825C00D8) {
  SBX_ARCHIVE_FALLBACK(sub_825C00D8)
  for (uint32_t i = ArchiveState::kSlotCount; i-- > 0;) {
    State().slots[i].node.vtable = kListNodeVtable;
  }
}

// The semaphores

namespace {

// Semaphore::~Semaphore (sub_82577EB8):
// sub_825738F0 closes the handle unless -1.
void DestroySemaphore(Guest& g, GuestSemaphore& semaphore) {
  game::EventClose(g, At<game::GameEvent>(AddressOf(&semaphore)));
}

}  // namespace

// Semaphore::Init: returns the semaphore.
GuestSemaphore* game::SemaphoreInit(Guest& g, GuestSemaphore* semaphore) {
  InitSemaphore(g, *semaphore);
  return semaphore;
}
void game::SemaphoreAcquire(Guest& g, GuestSemaphore* semaphore) { Wait(g, *semaphore); }
void game::SemaphoreRelease(Guest& g, GuestSemaphore* semaphore) { Signal(g, *semaphore); }
void game::SemaphoreDestruct(Guest& g, GuestSemaphore* semaphore) {
  DestroySemaphore(g, *semaphore);
}

extern "C" GUEST_FUNC(sub_82577E70) {
  SBX_ARCHIVE_FALLBACK(sub_82577E70)
  ctx.r3.u64 = AddressOf(game::SemaphoreInit(g, At<GuestSemaphore>(ctx.r3.u32)));
}

extern "C" GUEST_FUNC(sub_82577EF0) {
  SBX_ARCHIVE_FALLBACK(sub_82577EF0)
  game::SemaphoreAcquire(g, At<GuestSemaphore>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82577F68) {
  SBX_ARCHIVE_FALLBACK(sub_82577F68)
  game::SemaphoreRelease(g, At<GuestSemaphore>(ctx.r3.u32));
}

// Semaphore::~Semaphore
extern "C" GUEST_FUNC(sub_82577EB8) {
  SBX_ARCHIVE_FALLBACK(sub_82577EB8)
  game::SemaphoreDestruct(g, At<GuestSemaphore>(ctx.r3.u32));
}

// The queue semaphores' exit handlers.
extern "C" GUEST_FUNC(sub_825C0068) {
  SBX_ARCHIVE_FALLBACK(sub_825C0068)
  DestroySemaphore(g, Queue().lock);
}
extern "C" GUEST_FUNC(sub_825C0078) {
  SBX_ARCHIVE_FALLBACK(sub_825C0078)
  DestroySemaphore(g, Queue().idle);
}
extern "C" GUEST_FUNC(sub_825C0088) {
  SBX_ARCHIVE_FALLBACK(sub_825C0088)
  DestroySemaphore(g, Queue().work);
}
extern "C" GUEST_FUNC(sub_825C0098) {
  SBX_ARCHIVE_FALLBACK(sub_825C0098)
  DestroySemaphore(g, Queue().read_done);
}

// The TOCs

// Archive::GetToc
uint32_t game::ArchiveToc(uint32_t id) { return TocFor(id); }

extern "C" GUEST_FUNC(sub_8209D988) {
  SBX_ARCHIVE_FALLBACK(sub_8209D988)
  ctx.r3.u64 = game::ArchiveToc(ctx.r3.u32);
}

// Archive::GetSize
uint32_t game::ArchiveAssetSize(uint32_t id) {
  const TocEntry* entry = EntryFor(id);
  if (entry == nullptr) {
    return 0;
  }
  return entry->unpacked_size != 0 ? uint32_t(entry->unpacked_size) : uint32_t(entry->stored_size);
}

extern "C" GUEST_FUNC(sub_820A0860) {
  SBX_ARCHIVE_FALLBACK(sub_820A0860)
  ctx.r3.u64 = game::ArchiveAssetSize(ctx.r3.u32);
}

// Loading

// Archive::Load: loose_offset and size_override are 0 in play.
// Returns the serial, or -1 when the queue is full.
int32_t game::ArchiveLoad(Guest& g, uint32_t id, uint32_t destination, uint32_t callback,
                          uint32_t context, uint32_t loose_offset, uint32_t size_override) {
  // A new file's id no package gives: an empty load, so its callback still runs.
  static const TocEntry kNoEntry{};
  const TocEntry* found = EntryFor(id);
  if (found == nullptr) {
    SBX_LOG_ERROR("archive: id {} is past the new files ({}); loaded as empty", id,
                  g_new_files_toc != 0 ? uint32_t(At<TocHeader>(g_new_files_toc)->count) : 0u);
  }
  const TocEntry& entry = found != nullptr ? *found : kNoEntry;
  const bool compressed = entry.unpacked_size != 0;

  LoadRequest request;
  request.id = id;
  // The patch loader's files come first (its wrapper of FindLooseFile).
  request.loose_path = found != nullptr ? patch_loader::FindLooseFile(id) : 0u;  // Archive::FindLooseFile
  request.offset = uint32_t(entry.start_sector) * 2048;
  request.loose_offset = loose_offset;
  if (compressed) {
    request.size = entry.unpacked_size;
    request.stored_size = entry.stored_size;
  } else {
    request.size = size_override != 0 ? size_override : uint32_t(entry.stored_size);
    request.stored_size = 0;
  }
  request.destination = destination;
  request.context = context;
  request.callback = callback;

  uint32_t flags = kLoadFlags;
  if (compressed) {
    flags |= LoadRequest::kCompressed;
  }
  flags |= request.loose_path != 0 || found == nullptr ? LoadRequest::kLooseFile : LoadRequest::kFromDat;
  if (callback != 0) {
    flags |= LoadRequest::kHasCallback;
  }
  if (loose_offset != 0) {
    flags |= LoadRequest::kLooseOffset;
  }
  request.flags = flags;

  return QueueRequest(g, request);
}

extern "C" GUEST_FUNC(sub_8209DF80) {
  SBX_ARCHIVE_FALLBACK(sub_8209DF80)
  ctx.r3.u64 = uint64_t(int64_t(game::ArchiveLoad(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                                  ctx.r7.u32, ctx.r8.u32)));
}

// Archive::Queue
extern "C" GUEST_FUNC(sub_8209DD38) {
  SBX_ARCHIVE_FALLBACK(sub_8209DD38)
  ctx.r3.u64 = uint64_t(int64_t(QueueRequest(g, *At<LoadRequest>(ctx.r3.u32))));
}

// Archive::FindSlot
extern "C" GUEST_FUNC(sub_8209D938) {
  SBX_ARCHIVE_FALLBACK(sub_8209D938)
  ctx.r3.u64 = AddressOf(FindSlot(int32_t(ctx.r3.u32)));
}

// Archive::Cancel: true also when there's no such request; false once loading.
bool game::ArchiveCancel(Guest& g, int32_t serial) {
  bool cancelled = true;
  {
    QueueLock lock(g);
    if (RequestSlot* slot = FindSlot(serial)) {
      if (slot->state == RequestSlot::kWaiting) {
        Remove(Queue().requests, &slot->node);
        slot->serial = RequestSlot::kFree;
      } else {
        cancelled = false;
      }
    }
  }
  return cancelled;
}

extern "C" GUEST_FUNC(sub_8209DC40) {
  SBX_ARCHIVE_FALLBACK(sub_8209DC40)
  ctx.r3.u64 = game::ArchiveCancel(g, int32_t(ctx.r3.u32)) ? 1 : 0;
}

// Archive::CancelQueued
void game::ArchiveCancelQueued(Guest& g, bool wait) {
  {
    QueueLock lock(g);
    List& requests = Queue().requests;
    for (RequestSlot* slot = At<RequestSlot>(requests.head); slot != nullptr;
         slot = At<RequestSlot>(slot->node.next)) {
      if (slot->state == RequestSlot::kWaiting &&
          (slot->request.flags & LoadRequest::kCancelable) != 0) {
        Remove(requests, &slot->node);
        slot->serial = RequestSlot::kFree;
      }
    }
  }
  if (wait) {
    WaitIdle(g);
  }
}

extern "C" GUEST_FUNC(sub_8209DCB0) {
  SBX_ARCHIVE_FALLBACK(sub_8209DCB0)
  game::ArchiveCancelQueued(g, ctx.r3.u32 != 0);
}

// Archive::QueueLength: queued or loading.
uint32_t game::ArchiveQueueLength(Guest& g) {
  QueueLock lock(g);
  return Queue().requests.count;
}

extern "C" GUEST_FUNC(sub_8209D8D0) {
  SBX_ARCHIVE_FALLBACK(sub_8209D8D0)
  ctx.r3.u64 = game::ArchiveQueueLength(g);
}

// Archive::WaitIdle
void game::ArchiveWaitIdle(Guest& g) { WaitIdle(g); }

extern "C" GUEST_FUNC(sub_8209D850) {
  SBX_ARCHIVE_FALLBACK(sub_8209D850)
  game::ArchiveWaitIdle(g);
}

// Unpacking

// Ucl::Unpack: stored blocks go through the game's memcpy, which the renderer
// watches for copies into GPU memory.
extern "C" GUEST_FUNC(sub_82292050) {
  SBX_ARCHIVE_FALLBACK(sub_82292050)
  uint8_t* destination = At<uint8_t>(ctx.r3.u32);
  const uint8_t* stream = At<uint8_t>(ctx.r4.u32);
  const uint32_t expected = ctx.r5.u32;

  // The stream's length isn't passed: its block headers give it.
  constexpr size_t kLongestStream = 64 * 1024 * 1024;
  const size_t length = ucl::StreamLength(stream, kLongestStream);
  const bool ok =
      length != 0 &&
      ucl::Unpack({stream, length}, {destination, expected},
                  [&g](uint8_t* to, const uint8_t* from, size_t size) {
                    renderer::Memcpy(g, AddressOf(to), AddressOf(from), uint32_t(size));  // memcpy
                  });
  ctx.r3.u64 = ok ? 1 : 0;
}

// Set-up and shut-down

namespace {

constexpr uint32_t kThreadRunner = 0x82694DE0;  // The object that starts the loader thread.
constexpr uint32_t kBuildCountCopy = 0x825F0A90;  // The xex's copies of the TOC headers.
constexpr uint32_t kCrsCountCopy = 0x825F0AA0;
constexpr uint32_t kBuildDatHandle = 0x825F0A84;
constexpr uint32_t kCrsDatHandle = 0x825F0A88;
constexpr uint32_t kLoaderFunctor = 0x825F0B30;
constexpr uint32_t kLoaderThread = 0x8209E250;  // The loader thread's body.
constexpr uint32_t kBuildDatPath = 0x82001DEC;  // "game:\DATA\BUILD\TXR\BUILD.DAT"
constexpr uint32_t kCrsDatPath = 0x82001DC8;    // "game:\DATA\BUILD\TXR\BUILD_CRS.DAT"

constexpr uint32_t kMemCommit = 0x1000;
constexpr uint32_t kMemCommitLargePages = 0x801000;
constexpr uint32_t kMemDecommit = 0x4000;
constexpr uint32_t kPageReadWrite = 4;
constexpr uint32_t kStagingSize = 0xA00000;  // Two 5 MB halves.
constexpr uint32_t kGenericRead = 0x80000000;
constexpr uint32_t kOpenExisting = 3;
constexpr uint32_t kOverlappedNoBuffering = 0x60000000;

// A function as a functor (slot 1 Invoke, slot 2 Clone): the loader thread's
// body.
struct ThreadCall {
  static constexpr uint32_t kVtable = 0x82001DB4;

  u32_be vtable;
  u32_be function;  // A guest function: called with the argument.
};
GUEST_SIZE(ThreadCall, 8);

// The job the thread runner starts the loader thread with.
struct LoaderFunctor {
  game::app::PoolJob job;
  ThreadCall call;
};
GUEST_OFFSET(LoaderFunctor, call, 24);

// A TOC's size from its file (the same as the xex's counts for the game's
// own files). 0 when it can't be read.
// The shipped TOC maps, in the content folder (assets\REMAP) beside PATCH_DATA
// and ADDON_DATA.
std::filesystem::path RemapFolder() { return g_data_root / "REMAP"; }

// A TOC as the game gets it: the course archive's under the course source's
// prefix, and the main archive in SBX's order (another disc's through its map).
// Read once; empty when it can't be read or mapped.
const std::vector<uint8_t>& TocFile(const char* name) {
  static std::vector<uint8_t> build, crs;
  static bool build_read = false, crs_read = false;
  const bool is_build = std::string_view(name) == "BUILD.TOC";
  std::vector<uint8_t>& toc = is_build ? build : crs;
  bool& read = is_build ? build_read : crs_read;
  if (read) {
    return toc;
  }
  read = true;
  const std::filesystem::path folder = g_data_root / "DATA" / "BUILD" / "TXR";
  const std::filesystem::path path =
      is_build ? folder / name : game::CourseFile(folder, name);
  std::ifstream file(path, std::ios::binary);
  toc.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
  if (toc.size() < sizeof(TocHeader) || toc.size() > 0x10000000) {
    toc.clear();
    return toc;
  }
  if (is_build) {
    std::string error;
    if (!game::toc_remap::ToSbxOrder(toc, game::toc_remap::LoadMaps(RemapFolder()), error)) {
      SBX_LOG_ERROR("archive: {}: {}", path.string(), error);
      toc.clear();
    } else if (toc.size() != std::filesystem::file_size(path)) {
      SBX_LOG_INFO("archive: {} read in SBX's order through its map", path.string());
    }
  }
  return toc;
}

uint32_t TocFileSize(const char* name) { return uint32_t(TocFile(name).size()); }

std::filesystem::path ArchiveFolder() { return g_data_root / "DATA" / "BUILD" / "TXR"; }

// The game can't run without its archives: the reason is logged and shown in
// a message box, and the process ends.
[[noreturn]] void GameDataError(const std::string& reason) {
  // Error lines are written and flushed at once (base/log.h).
  SBX_LOG_ERROR("archive: {}", reason);
  const std::string text =
      reason + "\n\nThe game data folder is the launcher's --assets (or assets beside sbx.exe).";
  SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Shutokou Battle X", text.c_str(), nullptr);
  std::fflush(nullptr);
  std::_Exit(1);
}

// The data root, both TOCs and both DATs (each failure's path is logged).
void RequireGameData() {
  if (g_data_root.empty()) {
    GameDataError("No game data folder is set.");
  }
  for (const char* name : {"BUILD.TOC", "BUILD_CRS.TOC"}) {
    if (TocFileSize(name) == 0) {
      GameDataError(std::string(name) + " can't be read in " + ArchiveFolder().string() + ".");
    }
  }
  DatFiles dats;
  if (!dats.Open()) {
    GameDataError("BUILD.DAT or BUILD_CRS.DAT can't be opened in " + ArchiveFolder().string() + ".");
  }
  const std::filesystem::path folder = ArchiveFolder();
  for (const bool crs : {false, true}) {
    const std::filesystem::path dat =
        crs ? game::CourseFile(folder, "BUILD_CRS.DAT") : folder / "BUILD.DAT";
    if (DatRemoved(dat, crs)) {
      if (!SBX_GET(loose_data)) {
        GameDataError(dat.filename().string() +
                      " was removed after the game data was unpacked, and loose_data is off. Turn loose_data on, "
                      "or repair the install from the disc.");
      }
      SBX_LOG_INFO("archive: {} was removed after the unpack: DATA/{} serves its ids", dat.filename().string(),
                   crs ? "BUILD_CRS" : "BUILD");
    }
  }
}

bool ReadTocFile(const char* name, uint32_t to, uint32_t size) {
  const std::vector<uint8_t>& toc = TocFile(name);
  if (toc.size() != size) {
    return false;
  }
  std::memcpy(At<uint8_t>(to), toc.data(), size);
  return true;
}

uint32_t VirtualAlloc(Guest& g, uint32_t size, uint32_t type) {
  return game::memory::AllocateVirtual(g, 0u, size, type, kPageReadWrite);
}

void VirtualFree(Guest& g, uint32_t address, uint32_t size) {
  game::memory::FreeVirtual(g, address, size, kMemDecommit);
}

// The course archive's path for the game's own open: the image's
// "game:\DATA\BUILD\TXR\BUILD_CRS.DAT", or the per-source name an install has,
// in a guest buffer allocated once.
uint32_t CrsDatPath(Guest& g) {
  const std::filesystem::path folder = g_data_root / "DATA" / "BUILD" / "TXR";
  const std::string name = game::CourseFile(folder, "BUILD_CRS.DAT").filename().string();
  if (name == "BUILD_CRS.DAT") {
    return kCrsDatPath;
  }
  static uint32_t path = 0;
  if (!path) {
    path = VirtualAlloc(g, 4096, kMemCommit);
  }
  const std::string text = "game:\\DATA\\BUILD\\TXR\\" + name;
  std::memcpy(At<char>(path), text.c_str(), text.size() + 1);
  return path;
}

// Opened for the game's own loader and closed by Archive::Shutdown.
uint32_t OpenDat(Guest& g, uint32_t path) {
  const uint32_t handle = hooks::CreateGuestFile(g, path, kGenericRead, 1u, 0u, kOpenExisting,
                                                 kOverlappedNoBuffering, 0u);  // CreateFile
  if (int32_t(handle) == -1) {
    game::ReportReadError(g);  // the read error (the dirty-disc screen)
  }
  return handle;
}

// The shared load buffer, allocated once at boot in 64 KB pages:
// --archive_shared_buffer_kb, never less than the game's size. Falls back to
// the game's size when the bigger one can't be allocated.
void AllocateSharedBuffer(Guest& g, uint32_t game_size) {
  ArchiveState& state = State();
  state.shared_buffer_size = 0;
  state.shared_buffer = 0;
  if (game_size == 0) {
    return;
  }
  const uint64_t wanted_kb = uint64_t(std::max(SBX_GET(archive_shared_buffer_kb), 0));
  const uint32_t size = uint32_t(std::clamp<uint64_t>(wanted_kb * 1024, game_size, 0x10000000));
  uint32_t buffer = VirtualAlloc(g, size, kMemCommitLargePages);
  uint32_t got = size;
  if (buffer == 0 && size != game_size) {
    SBX_LOG_ERROR("archive: no room for a {} KiB shared load buffer; the game's {} KiB",
                  size / 1024, game_size / 1024);
    buffer = VirtualAlloc(g, game_size, kMemCommitLargePages);
    got = game_size;
  }
  if (buffer == 0) {
    return;
  }
  state.shared_buffer = buffer;
  state.shared_buffer_size = got;
  if (got != game_size) {
    SBX_LOG_INFO("archive: shared load buffer: {} KiB at {:08X} (the game's is {} KiB)",
                 got / 1024, buffer, game_size / 1024);
  }
}

// Archive::Init: the TOC buffers are sized from the TOC files, not the xex's
// counts. False when the TOC files can't be read.
bool Init(Guest& g, uint32_t runner, uint32_t shared_size) {
  const uint32_t build_size = TocFileSize("BUILD.TOC");
  const uint32_t crs_size = TocFileSize("BUILD_CRS.TOC");
  if (build_size == 0 || crs_size == 0) {
    SBX_LOG_ERROR("archive: the .TOC files can't be read");
    return false;
  }

  // The original stores its never-written frame +116 into the functor. The
  // caller is recompiled, so this is the word the original would see.
  guest::StackFrame frame(g.ctx, 208);
  const uint32_t leftover = *At<u32_be>(frame.Local(116));

  ArchiveState& state = State();
  *At<u32_be>(kThreadRunner) = runner;
  state.build_toc_size = build_size;
  state.crs_toc_size = crs_size;
  if (build_size != (uint32_t(*At<u32_be>(kBuildCountCopy)) + 1) * 16 ||
      crs_size != (uint32_t(*At<u32_be>(kCrsCountCopy)) + 1) * 16) {
    SBX_LOG_INFO("archive: TOC sizes from the files: {} and {} bytes", build_size, crs_size);
  }

  LoaderFunctor& functor = *At<LoaderFunctor>(kLoaderFunctor);
  functor.job.unknown_8 = 0;
  functor.job.state = 0;
  functor.job.unknown_16 = 0;
  functor.job.unknown_17 = 1;
  functor.job.unknown_18 = 0;
  functor.job.result = leftover;
  functor.call.function = kLoaderThread;

  state.next_serial = 0;
  for (RequestSlot& slot : state.slots) {
    slot.serial = RequestSlot::kFree;
  }

  state.build_toc = VirtualAlloc(g, build_size, kMemCommit);
  state.crs_toc = VirtualAlloc(g, crs_size, kMemCommit);
  AllocateSharedBuffer(g, shared_size);

  state.staging_in_use = 0;
  *At<u32_be>(kCallbackSerial) = 0xFFFFFFFFu;
  state.staging_half_size = kStagingSize / 2;
  state.staging_count = 0;
  const uint32_t staging = VirtualAlloc(g, kStagingSize, kMemCommit);
  state.staging_halves[0] = staging;
  state.staging_halves[1] = staging + uint32_t(state.staging_half_size);
  state.idle_wanted = 0;

  // The semaphores start taken.
  Wait(g, Queue().read_done);
  Wait(g, Queue().work);
  Wait(g, Queue().idle);

  if (!ReadTocFile("BUILD.TOC", state.build_toc, build_size) ||
      !ReadTocFile("BUILD_CRS.TOC", state.crs_toc, crs_size)) {
    SBX_LOG_ERROR("archive: reading the .TOC files failed");
  }

  // A removed archive (DatRemoved) isn't opened: the loose folder serves it,
  // and the handle stays invalid (Shutdown doesn't close it).
  const std::filesystem::path folder = ArchiveFolder();
  *At<u32_be>(kBuildDatHandle) =
      DatRemoved(folder / "BUILD.DAT", false) ? 0xFFFFFFFFu : OpenDat(g, kBuildDatPath);
  *At<u32_be>(kCrsDatHandle) = DatRemoved(game::CourseFile(folder, "BUILD_CRS.DAT"), true)
                                   ? 0xFFFFFFFFu
                                   : OpenDat(g, CrsDatPath(g));

  // Start the loader thread.
  g.CallVirtual(At<uint8_t>(runner), 1, &functor, 1u);
  return true;
}

void Shutdown(Guest& g) {
  ArchiveState& state = State();
  if (state.shared_buffer != 0) {
    VirtualFree(g, state.shared_buffer, 0);
    state.shared_buffer = 0;
  }
  if (state.staging_half_size != 0) {
    VirtualFree(g, state.staging_halves[0], 0);
    state.staging_halves[0] = 0;
    state.staging_halves[1] = 0;
  }
  const std::filesystem::path folder = ArchiveFolder();
  for (uint32_t handle : {kBuildDatHandle, kCrsDatHandle}) {
    const bool crs = handle == kCrsDatHandle;
    if (DatRemoved(crs ? game::CourseFile(folder, "BUILD_CRS.DAT") : folder / "BUILD.DAT", crs)) {
      continue;  // never opened
    }
    if (game::files::CloseAnyHandle(g, uint32_t(*At<u32_be>(handle))) == 0) {  // CloseHandle
      game::ReportReadError(g);  // the read error
    }
  }
  VirtualFree(g, state.build_toc, state.build_toc_size);
  VirtualFree(g, state.crs_toc, state.crs_toc_size);
}

}  // namespace

// Archive::Init (sub_8209E348), called from the patch loader's wrapper, which
// applies the TOC overrides after it.
// The game data was checked at start-up; a TOC that can't be read now ends
// the game the same way.
void game::ArchiveInit(Guest& g, uint32_t worker_pool, uint32_t shared_size) {
  if (!Init(g, worker_pool, shared_size)) {
    GameDataError("BUILD.TOC or BUILD_CRS.TOC can't be read in " + ArchiveFolder().string() + ".");
  }
}

// Archive::Shutdown
void game::ArchiveShutdown(Guest& g) { Shutdown(g); }

extern "C" GUEST_FUNC(sub_8209D4D0) {
  SBX_ARCHIVE_FALLBACK(sub_8209D4D0)
  game::ArchiveShutdown(g);
}

// The loader thread

// The loader thread's body: never returns. DAT files that don't open (checked
// at start-up already) end the game.
extern "C" GUEST_FUNC(sub_8209E250) {
  GUEST_FUNC_PROLOGUE();
  // Never destroyed: the reader thread waits on it until the process ends.
  static Loader& loader = *new Loader;
  if (!loader.dats.Open()) {
    GameDataError("BUILD.DAT or BUILD_CRS.DAT can't be opened in " + ArchiveFolder().string() + ".");
  }
  loader.reader = std::make_unique<DatReader>(loader.dats);
  Guest g(ctx, base);
  RunLoader(g, loader);
}

// The loader thread's functor

// ThreadCall::Invoke (slot 1)
extern "C" GUEST_FUNC(sub_8209DEA0) {
  SBX_ARCHIVE_FALLBACK(sub_8209DEA0)
  const ThreadCall* call = At<ThreadCall>(ctx.r3.u32);
  ctx.r3.u64 = g.CallAddress(call->function, ctx.r4.u32);
}

// ThreadCall::Clone (slot 2)
extern "C" GUEST_FUNC(sub_8209E088) {
  SBX_ARCHIVE_FALLBACK(sub_8209E088)
  const uint32_t from = ctx.r3.u32;
  ThreadCall* copy =
      At<ThreadCall>(game::memory::OperatorNew(g, uint32_t(sizeof(ThreadCall))));  // operator new
  if (copy != nullptr) {
    copy->vtable = ThreadCall::kVtable;
    copy->function = At<ThreadCall>(from)->function;
  }
  ctx.r3.u64 = AddressOf(copy);
}

// --- The loose read ---

namespace {

// The loose file read (sub_8209E0E0): the slot's file name with '/' made
// '\', opened (GameFile and the strings on its 240-byte frame), sought to the
// slot's offset and read whole into its buffer; a failed open or read is the
// read error. Then read_done is signaled.
void ReadLooseFile(Guest& g, RequestSlot* slot) {
  constexpr uint32_t kOpenFlag = 80;
  constexpr uint32_t kOffsetLow = 84;
  constexpr uint32_t kOffsetHigh = 88;
  constexpr uint32_t kFile = 96;
  constexpr uint32_t kPath = 112;
  constexpr uint32_t kName = 144;
  constexpr uint32_t kFixed = 176;
  constexpr uint32_t kSlash = 0x82001DC0;      // "/"
  constexpr uint32_t kBackslash = 0x82001DC4;  // "\\"
  constexpr int32_t kToEnd = -1;  // npos
  guest::StackFrame frame(g.ctx, 240);
  const uint32_t file = frame.Local(kFile);
  const uint32_t path = frame.Local(kPath);
  game::GameFileConstruct(file);
  game::String* path_string = At<game::String>(path);
  game::String* name = At<game::String>(frame.Local(kName));
  game::String* fixed_string = At<game::String>(frame.Local(kFixed));
  game::ConstructEmptyString(g, path_string);                                  // string::string()
  game::ConstructString(g, name, At<char>(slot->request.loose_path));          // string::string(text)
  game::StringAssignFrom(g, path_string, name, 0u, kToEnd);                   // assign
  game::StringTidy(g, name, true, 0);
  const char* fixed = game::StringReplaceAll(g, path_string, At<char>(kSlash), At<char>(kBackslash), 0u);
  game::ConstructString(g, fixed_string, fixed);
  game::StringAssignFrom(g, path_string, fixed_string, 0u, kToEnd);
  game::StringTidy(g, fixed_string, true, 0);
  const char* text = At<game::String>(path)->Text();
  *At<uint8_t>(frame.Local(kOpenFlag)) = 1;
  if (uint8_t(game::GameFileOpenRead(g, file, AddressOf(text), frame.Local(kOpenFlag))) != 0) {
    *At<u32_be>(frame.Local(kOffsetLow)) = slot->loose_offset;
    *At<u32_be>(frame.Local(kOffsetHigh)) = 0;
    game::FileSeek(g, file, At<u32_be>(frame.Local(kOffsetLow)),
                   At<u32_be>(frame.Local(kOffsetHigh)));
    if (game::FileRead(g, file, uint32_t(slot->data), &slot->read_size) == 0) {  // File::ReadAll
      game::ReportReadError(g);
    }
    game::FileClose(g, file);
  } else {
    game::ReportReadError(g);
  }
  Signal(g, Queue().read_done);
  game::StringTidy(g, At<game::String>(path), true, 0);
  game::GameFileDestruct(file);  // GameFile::~GameFile
}

}  // namespace

// The loose read.
void game::ArchiveReadLooseFile(Guest& g, RequestSlot* slot) { ReadLooseFile(g, slot); }

extern "C" GUEST_FUNC(sub_8209E0E0) {
  SBX_ARCHIVE_FALLBACK(sub_8209E0E0)
  game::ArchiveReadLooseFile(g, At<RequestSlot>(ctx.r3.u32));
}

// Signals read_done (the original loader's).
extern "C" GUEST_FUNC(sub_8209D928) {
  SBX_ARCHIVE_FALLBACK(sub_8209D928)
  Signal(g, Queue().read_done);
}
