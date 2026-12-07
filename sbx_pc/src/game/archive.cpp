// Native archive (--native_archive): Archive::Init and Shutdown, TOC lookups,
// Archive::Load, the request queue, UCL unpacking and the loader thread.
//
// The queue's state stays in guest memory (ArchiveState, ArchiveQueue): the
// still-recompiled loose read and semaphores share its slots and lock.

#include "game/archive.h"

#include "base/settings.h"
#include "game/app.h"
#include "game/ucl.h"
#include "hooks/native_calls.h"

#include <rex/logging.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <fstream>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

SBX_SETTING_BOOL(native_archive, true, "Overrides", "Data and Saves",
                 "Archive loads, request queue and loader thread.");
SBX_SETTING_BOOL(log_archive, false, "Logging", "Debugging",
                 "Each archive load: id, source, size and timings.");
SBX_SETTING_INT(archive_shared_buffer_kb, game::kGameSharedBufferSize / 1024, "Game", "Patches",
                "Car and scenery load buffer in KiB, for mods with bigger files. Minimum 12800. "
                "Needs native_archive.", sbx::kRestart);

namespace {

std::filesystem::path g_data_root;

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

bool NativeArchive() { return SBX_GET(native_archive); }

void SetArchiveDataRoot(const std::filesystem::path& root) { g_data_root = root; }

}  // namespace game

namespace {

using game::ArchiveQueue;
using game::ArchiveState;
using game::GuestSemaphore;
using game::kFirstCrsId;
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

uint32_t TocFor(uint32_t id) {
  return id < kFirstCrsId ? State().build_toc : State().crs_toc;
}

TocEntry& EntryFor(uint32_t id) {
  const uint32_t index = id < kFirstCrsId ? id : id - kFirstCrsId;
  return *guest::Element<TocEntry>(TocFor(id) + uint32_t(sizeof(TocHeader)), index);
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
      g.CallVirtual(at, 0, 1u);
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
    g.Call(sub_8258C868, object);  // operator delete
  }
}

// The queue

void Wait(Guest& g, GuestSemaphore& semaphore) { g.Call(sub_82577EF0, &semaphore); }
void Signal(Guest& g, GuestSemaphore& semaphore) { g.Call(sub_82577F68, &semaphore); }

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
    Wait(g, Queue().idle);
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
    return OpenOne(build, build_size, folder / "BUILD.DAT") &&
           OpenOne(crs, crs_size, folder / "BUILD_CRS.DAT");
  }

  static bool OpenOne(std::ifstream& file, uint64_t& size, const std::filesystem::path& path) {
    std::error_code error;
    size = std::filesystem::file_size(path, error);
    if (error) {
      REXLOG_ERROR("archive: can't open {}: {}", path.string(), error.message());
      return false;
    }
    file.open(path, std::ios::binary);
    if (!file) {
      REXLOG_ERROR("archive: can't open {}", path.string());
      return false;
    }
    return true;
  }

  // Cut short at the file's end. Returns the bytes read, or -1.
  int64_t Read(uint32_t id, uint64_t offset, uint8_t* to, uint64_t size) {
    std::ifstream& file = id < kFirstCrsId ? build : crs;
    const uint64_t file_size = id < kFirstCrsId ? build_size : crs_size;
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
  REXLOG_ERROR("archive: id {} ({} bytes) doesn't fit the shared load buffer ({} bytes from "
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
    g.Call(sub_8258CB90, to, ring, part);  // memcpy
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
    REXLOG_ERROR("archive: reading id {} ({} bytes at {}) failed", uint32_t(request.id),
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
        REXLOG_ERROR("archive: id {} didn't unpack to its {} bytes", uint32_t(request.id),
                     uint32_t(request.size));
      }
    } else {
      // The game's read also writes the rest of the last sector; nothing
      // reads it.
      const size_t size = std::min<size_t>(uint32_t(request.size), read.size);
      if (size < uint32_t(request.size)) {
        REXLOG_ERROR("archive: id {}: {} of its {} bytes read", uint32_t(request.id), size,
                     uint32_t(request.size));
      }
      std::memcpy(destination, read.bytes.get(), size);
    }
  }
  times.unpack_ms = MillisecondsSince(start);
}

// Runs the callback and frees the slot.
void FinishRequest(Guest& g, RequestSlot& slot) {
  const LoadRequest& request = slot.request;
  if ((request.flags & LoadRequest::kHasCallback) != 0) {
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
    REXLOG_INFO("archive: id {} from a loose file, {} bytes: read {:.2f} ms (on the loader "
                "thread), callback {:.2f} ms",
                id, uint32_t(slot.request.size), times.read_ms, times.callback_ms);
    return;
  }
  // The loader only waited for the part the previous delivery didn't cover.
  const double overlapped = std::max(0.0, times.read_ms - times.waited_ms);
  REXLOG_INFO("archive: id {} from {}, {} bytes{}: read {:.2f} ms ({:.2f} ms waited for, "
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
        REXLOG_ERROR("archive: id {} is a compressed loose file; not supported",
                     uint32_t(slot->request.id));
      } else if (auto host = HostFile(slot->request.id)) {
        // A texture library XPR built at start-up: copied as the loose read
        // would.
        if (Fits(*slot)) {
          const uint64_t from = std::min<uint64_t>(uint32_t(slot->loose_offset), host->size());
          const uint64_t size = std::min<uint64_t>(uint32_t(slot->read_size), host->size() - from);
          std::memcpy(At<uint8_t>(slot->data), host->data() + from, size_t(size));
        }
      } else if (Fits(*slot)) {
        g.Call(sub_8209E0E0, slot);  // the loose read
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
  if (!toc || (id < kFirstCrsId ? id : id - kFirstCrsId) >= At<TocHeader>(toc)->count) {
    error = "not an id of the archives";
    return false;
  }
  const TocEntry& entry = EntryFor(id);
  const uint32_t stored = entry.stored_size, unpacked = entry.unpacked_size;
  if (entry.start_sector == 0) {
    error = stored ? "a loose file on the disc" : "an empty entry";
    return false;
  }
  const std::filesystem::path dat = g_data_root / "DATA" / "BUILD" / "TXR" /
                                    (id < kFirstCrsId ? "BUILD.DAT" : "BUILD_CRS.DAT");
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

void ServeFromHost(uint32_t id, std::shared_ptr<const std::vector<uint8_t>> bytes) {
  std::lock_guard lock(g_host_files_mutex);
  g_host_files[id] = std::move(bytes);
}

}  // namespace game

#define SBX_ARCHIVE_FALLBACK(name)     \
  REX_FUNC_PROLOGUE();                 \
  if (!game::NativeArchive()) {        \
    __imp__##name(ctx, base);          \
    return;                            \
  }                                    \
  Guest g(ctx, base);

// The list

// ListNode::ListNode
extern "C" REX_FUNC(sub_822925A8) {
  SBX_ARCHIVE_FALLBACK(sub_822925A8)
  ListNode* node = At<ListNode>(ctx.r3.u32);
  node->next = ctx.r4.u32;
  node->vtable = kListNodeVtable;
}

// List::List: r4 whether it deletes its nodes.
extern "C" REX_FUNC(sub_822925C0) {
  SBX_ARCHIVE_FALLBACK(sub_822925C0)
  List* list = At<List>(ctx.r3.u32);
  list->deletes_nodes = ctx.r4.u32;
  list->vtable = kListVtable;
  list->count = 0;
  list->head = 0;
  list->tail = 0;
}

// List::Append
extern "C" REX_FUNC(sub_822925E8) {
  SBX_ARCHIVE_FALLBACK(sub_822925E8)
  ctx.r3.u64 = Append(*At<List>(ctx.r3.u32), At<ListNode>(ctx.r4.u32)) ? 1 : 0;
}

// List::Remove
extern "C" REX_FUNC(sub_82292640) {
  SBX_ARCHIVE_FALLBACK(sub_82292640)
  ctx.r3.u64 = Remove(*At<List>(ctx.r3.u32), At<ListNode>(ctx.r4.u32)) ? 1 : 0;
}

// List::DeleteNodes
extern "C" REX_FUNC(sub_822926C8) {
  SBX_ARCHIVE_FALLBACK(sub_822926C8)
  DeleteNodes(g, ctx.r3.u32, ctx.r4.u32 != 0);
}

// List::Clear
extern "C" REX_FUNC(sub_82292730) {
  SBX_ARCHIVE_FALLBACK(sub_82292730)
  Clear(g, *At<List>(ctx.r3.u32));
}

// List::~List, also the request queue's.
extern "C" REX_FUNC(sub_82292778) {
  SBX_ARCHIVE_FALLBACK(sub_82292778)
  DestroyList(g, *At<List>(ctx.r3.u32));
}

// List::~List (deleting)
extern "C" REX_FUNC(sub_82292788) {
  SBX_ARCHIVE_FALLBACK(sub_82292788)
  const uint32_t list = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestroyList(g, *At<List>(list));
  DeleteIf(g, At<List>(list), flags);
  ctx.r3.u64 = list;
}

// RequestQueue::~RequestQueue (deleting)
extern "C" REX_FUNC(sub_8209D9A8) {
  SBX_ARCHIVE_FALLBACK(sub_8209D9A8)
  const uint32_t queue = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  DestroyList(g, *At<List>(queue));
  DeleteIf(g, At<List>(queue), flags);
  ctx.r3.u64 = queue;
}

// ListNode::~ListNode
extern "C" REX_FUNC(sub_822426A0) {
  SBX_ARCHIVE_FALLBACK(sub_822426A0)
  At<ListNode>(ctx.r3.u32)->vtable = kListNodeVtable;
}

// RequestSlot::~RequestSlot (deleting)
extern "C" REX_FUNC(sub_82238758) {
  SBX_ARCHIVE_FALLBACK(sub_82238758)
  const uint32_t slot = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  At<ListNode>(slot)->vtable = kListNodeVtable;
  DeleteIf(g, At<ListNode>(slot), flags);
  ctx.r3.u64 = slot;
}

// The archive's exit handlers.
extern "C" REX_FUNC(sub_825C0058) {
  SBX_ARCHIVE_FALLBACK(sub_825C0058)
  DestroyList(g, Queue().requests);
}
extern "C" REX_FUNC(sub_825C00D8) {
  SBX_ARCHIVE_FALLBACK(sub_825C00D8)
  for (uint32_t i = ArchiveState::kSlotCount; i-- > 0;) {
    State().slots[i].node.vtable = kListNodeVtable;
  }
}

// The semaphores

namespace {

// Semaphore::~Semaphore (sub_82577EB8). sub_821611F0 is empty;
// sub_825738F0 closes the handle unless -1.
void DestroySemaphore(Guest& g, GuestSemaphore& semaphore) {
  g.Call(sub_821611F0, &semaphore.unknown_4);
  g.Call(sub_825738F0, &semaphore);
}

}  // namespace

// Semaphore::~Semaphore
extern "C" REX_FUNC(sub_82577EB8) {
  SBX_ARCHIVE_FALLBACK(sub_82577EB8)
  DestroySemaphore(g, *At<GuestSemaphore>(ctx.r3.u32));
}

// The queue semaphores' exit handlers.
extern "C" REX_FUNC(sub_825C0068) {
  SBX_ARCHIVE_FALLBACK(sub_825C0068)
  DestroySemaphore(g, Queue().lock);
}
extern "C" REX_FUNC(sub_825C0078) {
  SBX_ARCHIVE_FALLBACK(sub_825C0078)
  DestroySemaphore(g, Queue().idle);
}
extern "C" REX_FUNC(sub_825C0088) {
  SBX_ARCHIVE_FALLBACK(sub_825C0088)
  DestroySemaphore(g, Queue().work);
}
extern "C" REX_FUNC(sub_825C0098) {
  SBX_ARCHIVE_FALLBACK(sub_825C0098)
  DestroySemaphore(g, Queue().read_done);
}

// The TOCs

// Archive::GetToc
extern "C" REX_FUNC(sub_8209D988) {
  SBX_ARCHIVE_FALLBACK(sub_8209D988)
  ctx.r3.u64 = TocFor(ctx.r3.u32);
}

// Archive::GetSize
extern "C" REX_FUNC(sub_820A0860) {
  SBX_ARCHIVE_FALLBACK(sub_820A0860)
  const TocEntry& entry = EntryFor(ctx.r3.u32);
  ctx.r3.u64 = entry.unpacked_size != 0 ? uint32_t(entry.unpacked_size)
                                        : uint32_t(entry.stored_size);
}

// Loading

// Archive::Load: r7 (loose file offset) and r8 (size override) are 0 in play.
// Returns the serial, or -1 when the queue is full.
extern "C" REX_FUNC(sub_8209DF80) {
  SBX_ARCHIVE_FALLBACK(sub_8209DF80)
  const uint32_t id = ctx.r3.u32;
  const uint32_t destination = ctx.r4.u32;
  const uint32_t callback = ctx.r5.u32;
  const uint32_t context = ctx.r6.u32;
  const uint32_t loose_offset = ctx.r7.u32;
  const uint32_t size_override = ctx.r8.u32;

  const TocEntry& entry = EntryFor(id);
  const bool compressed = entry.unpacked_size != 0;

  LoadRequest request;
  request.id = id;
  // The patch loader's files come first (its wrapper of FindLooseFile).
  request.loose_path = g.Call(sub_8209D9F8, id, 0u);  // Archive::FindLooseFile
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
  flags |= request.loose_path != 0 ? LoadRequest::kLooseFile : LoadRequest::kFromDat;
  if (callback != 0) {
    flags |= LoadRequest::kHasCallback;
  }
  if (loose_offset != 0) {
    flags |= LoadRequest::kLooseOffset;
  }
  request.flags = flags;

  ctx.r3.u64 = uint64_t(int64_t(QueueRequest(g, request)));
}

// Archive::Queue
extern "C" REX_FUNC(sub_8209DD38) {
  SBX_ARCHIVE_FALLBACK(sub_8209DD38)
  ctx.r3.u64 = uint64_t(int64_t(QueueRequest(g, *At<LoadRequest>(ctx.r3.u32))));
}

// Archive::FindSlot
extern "C" REX_FUNC(sub_8209D938) {
  SBX_ARCHIVE_FALLBACK(sub_8209D938)
  ctx.r3.u64 = AddressOf(FindSlot(int32_t(ctx.r3.u32)));
}

// Archive::Cancel: 1 also when there's no such request; 0 once loading.
extern "C" REX_FUNC(sub_8209DC40) {
  SBX_ARCHIVE_FALLBACK(sub_8209DC40)
  const int32_t serial = int32_t(ctx.r3.u32);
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
  ctx.r3.u64 = cancelled ? 1 : 0;
}

// Archive::CancelQueued
extern "C" REX_FUNC(sub_8209DCB0) {
  SBX_ARCHIVE_FALLBACK(sub_8209DCB0)
  const bool wait = ctx.r3.u32 != 0;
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

// Archive::QueueLength: queued or loading.
extern "C" REX_FUNC(sub_8209D8D0) {
  SBX_ARCHIVE_FALLBACK(sub_8209D8D0)
  uint32_t count;
  {
    QueueLock lock(g);
    count = Queue().requests.count;
  }
  ctx.r3.u64 = count;
}

// Archive::WaitIdle
extern "C" REX_FUNC(sub_8209D850) {
  SBX_ARCHIVE_FALLBACK(sub_8209D850)
  WaitIdle(g);
}

// Unpacking

// Ucl::Unpack: stored blocks go through the game's memcpy, which the renderer
// watches for copies into GPU memory.
extern "C" REX_FUNC(sub_82292050) {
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
                    g.Call(sub_8258CB90, to, from, uint32_t(size));  // memcpy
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
uint32_t TocFileSize(const char* name) {
  std::error_code error;
  const uint64_t size =
      std::filesystem::file_size(g_data_root / "DATA" / "BUILD" / "TXR" / name, error);
  return error || size < sizeof(TocHeader) || size > 0x10000000 ? 0 : uint32_t(size);
}

bool ReadTocFile(const char* name, uint32_t to, uint32_t size) {
  std::ifstream file(g_data_root / "DATA" / "BUILD" / "TXR" / name, std::ios::binary);
  file.read(reinterpret_cast<char*>(At<uint8_t>(to)), std::streamsize(size));
  return bool(file);
}

uint32_t VirtualAlloc(Guest& g, uint32_t size, uint32_t type) {
  return g.Call(sub_82292DD8, 0u, size, type, kPageReadWrite);
}

void VirtualFree(Guest& g, uint32_t address, uint32_t size) {
  g.Call(sub_82292D70, address, size, kMemDecommit);
}

// Opened for the game's own loader and closed by Archive::Shutdown.
uint32_t OpenDat(Guest& g, uint32_t path) {
  const uint32_t handle = g.Call(sub_82292F48, path, kGenericRead, 1u, 0u, kOpenExisting,
                                 kOverlappedNoBuffering, 0u);  // CreateFile
  if (int32_t(handle) == -1) {
    g.Call(sub_8209AD48);  // the read error (the dirty-disc screen)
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
    REXLOG_ERROR("archive: no room for a {} KiB shared load buffer; the game's {} KiB",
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
    REXLOG_INFO("archive: shared load buffer: {} KiB at {:08X} (the game's is {} KiB)",
                got / 1024, buffer, game_size / 1024);
  }
}

// Archive::Init: the TOC buffers are sized from the TOC files, not the xex's
// counts. False when the TOC files can't be read.
bool Init(Guest& g, uint32_t runner, uint32_t shared_size) {
  const uint32_t build_size = TocFileSize("BUILD.TOC");
  const uint32_t crs_size = TocFileSize("BUILD_CRS.TOC");
  if (build_size == 0 || crs_size == 0) {
    REXLOG_ERROR("archive: the .TOC files can't be read; the game's Archive::Init runs");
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
    REXLOG_INFO("archive: TOC sizes from the files: {} and {} bytes", build_size, crs_size);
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
    REXLOG_ERROR("archive: reading the .TOC files failed");
  }

  *At<u32_be>(kBuildDatHandle) = OpenDat(g, kBuildDatPath);
  *At<u32_be>(kCrsDatHandle) = OpenDat(g, kCrsDatPath);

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
  for (uint32_t handle : {kBuildDatHandle, kCrsDatHandle}) {
    if (g.Call(sub_82292860, uint32_t(*At<u32_be>(handle))) == 0) {  // CloseHandle
      g.Call(sub_8209AD48);  // the read error
    }
  }
  VirtualFree(g, state.build_toc, state.build_toc_size);
  VirtualFree(g, state.crs_toc, state.crs_toc_size);
}

}  // namespace

// Archive::Init (sub_8209E348), called from the patch loader's wrapper, which
// applies the TOC overrides after it.
void hooks::NativeArchive_Init(PPCContext& ctx, uint8_t* base) {
  if (game::NativeArchive() && !g_data_root.empty()) {
    Guest g(ctx, base);
    if (Init(g, ctx.r3.u32, ctx.r4.u32)) {
      return;
    }
  }
  __imp__sub_8209E348(ctx, base);
}

// Archive::Shutdown
extern "C" REX_FUNC(sub_8209D4D0) {
  SBX_ARCHIVE_FALLBACK(sub_8209D4D0)
  Shutdown(g);
}

// The loader thread

// The loader thread's body: never returns. The game's runs if the DAT files
// don't open on the host.
extern "C" REX_FUNC(sub_8209E250) {
  REX_FUNC_PROLOGUE();
  // Never destroyed: the reader thread waits on it until the process ends.
  static Loader& loader = *new Loader;
  if (!game::NativeArchive() || g_data_root.empty() || !loader.dats.Open()) {
    if (game::NativeArchive()) {
      REXLOG_ERROR("archive: the .DAT files didn't open; the game's loader runs instead");
    }
    __imp__sub_8209E250(ctx, base);
    return;
  }
  loader.reader = std::make_unique<DatReader>(loader.dats);
  Guest g(ctx, base);
  RunLoader(g, loader);
}

// The loader thread's functor

// ThreadCall::Invoke (slot 1)
extern "C" REX_FUNC(sub_8209DEA0) {
  SBX_ARCHIVE_FALLBACK(sub_8209DEA0)
  const ThreadCall* call = At<ThreadCall>(ctx.r3.u32);
  ctx.r3.u64 = g.CallAddress(call->function, ctx.r4.u32);
}

// ThreadCall::Clone (slot 2)
extern "C" REX_FUNC(sub_8209E088) {
  SBX_ARCHIVE_FALLBACK(sub_8209E088)
  const uint32_t from = ctx.r3.u32;
  ThreadCall* copy = At<ThreadCall>(g.Call(sub_8258C000, uint32_t(sizeof(ThreadCall))));  // operator new
  if (copy != nullptr) {
    copy->vtable = ThreadCall::kVtable;
    copy->function = At<ThreadCall>(from)->function;
  }
  ctx.r3.u64 = AddressOf(copy);
}
