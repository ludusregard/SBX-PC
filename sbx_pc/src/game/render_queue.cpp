// The render queue (--native_render_queue): its pass lists, adding chunks,
// the frame's replay (each bucket sorted by key, then by order added) and the
// chunk chain walker with the single-command handlers (the table at
// 0x8264EAA8). The handlers' state calls go through renderer::device's
// calls (renderer/device_calls.h: the device's answers with --native_device,
// the graphics library's without); their draws, resolves and clears and the
// replayed commands (the table at 0x8264EB40, wrapped by
// renderer/replay_hooks.cpp) stay calls into the graphics library, and with
// --native_device the single commands' draws tell renderer::device too
// (game/render_commands.cpp). Nothing is kept between calls.

#include "game/render_queue.h"

#include "base/log.h"
#include "base/settings.h"
#include "game/model.h"
#include "hooks/native_calls.h"
#include "renderer/device.h"
#include "renderer/device_calls.h"
#include "subtick/tick_tags.h"
#include "subtick/ui_samples.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

SBX_SETTING_BOOL(native_render_queue, true, "Overrides", "Scene",
                 "Render queue: chunk sorting, replay and single commands.");
SBX_SETTING_BOOL(render_queue_fast_sort, true, "Overrides", "Scene",
                 "Render queue: sort each bucket with one host sort by key, then order added "
                 "(the same order as the original's quicksort, which is quadratic on keys added "
                 "in order).");
SBX_SETTING_DECLARE(bool, native_device);

namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;
using guest::StackFrame;

namespace device = renderer::device;
namespace calls = renderer::device::calls;

// Tick replay: the objects a list releases while its frames between ticks
// are still to be drawn (they draw with its objects) are let go as the next
// list starts rendering instead. `resource`: Resource::Release, else the
// release list's delete.
struct HeldRelease {
  uint32_t object;
  bool resource;
};
std::vector<HeldRelease> g_held_releases;

bool HoldReleases() {
  const std::shared_ptr<const subtick::TickListInfo> info = subtick::TickTags_Replaying();
  return info && info->between_ticks;
}

bool On() { return SBX_GET(native_render_queue); }
// The single commands tell the device what they set (render_commands.cpp's flag).
bool TellDevice() { return SBX_GET(native_device); }

// The graphics device the replay draws with ([kDevice]; set for the replay).
constexpr uint32_t kDevice = 0x8296E1F0;
// The objects the replay frees afterwards (the state's PointerVector).
constexpr uint32_t kReleased = 0x8296E1EC;
// The replay's sort buffer: a bucket's items (QueuedChunk addresses).
constexpr uint32_t kSortItems = 0x8296E1F8;
// The state's drawer, its parameters and its render targets, for the handlers.
constexpr uint32_t kDrawer = 0x82973018;
constexpr uint32_t kDrawerParameters = 0x8297301C;
constexpr uint32_t kRenderTargets = 0x82973020;
// PrimitiveDecl::Init's declaration and its flag.
constexpr uint32_t kPrimitiveDeclaration = 0x82973028;
constexpr uint32_t kPrimitiveDeclarationReady = 0x8297303C;
// The command handler tables (writable: read each time).
constexpr uint32_t kSingleHandlers = 0x8264EAA8;
constexpr uint32_t kCommandHandlers = 0x8264EB40;

// The sort keys' getters: a QueuedChunk's key and its sequence.
constexpr uint32_t kKeyGetter = 0x825741C0;
constexpr uint32_t kSequenceGetter = 0x825741C8;

// "warning!!! : call OT::Add( %x, %u, %f )\n" and the bad constant type's message.
constexpr uint32_t kAddWarning = 0x82069918;
constexpr uint32_t kConstantTypeWarning = 0x82069944;
// The primitive vertex declaration's elements.
constexpr uint32_t kPrimitiveElements = 0x82069994;

constexpr uint32_t kLastBucket = 2056;
constexpr float kKeyMax = 10000.0f;    // 0x820027CC
constexpr float kKeyMin = -10000.0f;   // 0x82001BF8
constexpr float kSequenceStep = 0.1f;  // 0x82001F94
constexpr float kByteToUnit = 1.0f / 255.0f;  // 0x820021C0
constexpr uint32_t kSlotBytes = 16;
constexpr uint32_t kEndCommand = 36;

uint32_t Device() { return *At<u32_be>(kDevice); }

RenderQueueState* State(RenderQueue* queue) { return At<RenderQueueState>(queue->state); }

// --- Pass lists ---

// PassList::Clear (sub_82574748)
void PassListClear(PassList* list) {
  for (uint32_t i = 0; i < list->bucket_count; i++) {
    PassBucket* bucket = Element<PassBucket>(list->buckets, i);
    bucket->first = 0;
    bucket->last = 0;
  }
  list->used = 0;
  list->unknown_28 = 0;
  list->walk = 0;
}

// PassList::Add (sub_82574798): false when the bucket is out of range or the list full.
bool PassListAdd(PassList* list, const QueuedChunk& item, uint32_t bucket_index) {
  if (bucket_index >= list->bucket_count || list->used >= list->capacity) {
    return false;
  }
  PassBucket* bucket = Element<PassBucket>(list->buckets, bucket_index);
  PassEntry* entry = Element<PassEntry>(list->entries, list->used);
  entry->next = 0;
  entry->item.key = item.key;
  entry->item.sequence = item.sequence;
  entry->item.chunk = item.chunk;
  if (bucket->first == 0) {
    bucket->first = AddressOf(entry);
  } else {
    At<PassEntry>(bucket->last)->next = AddressOf(entry);
  }
  bucket->last = AddressOf(entry);
  bucket->unknown_12 += 1;
  list->used += 1;
  return true;
}

// PassList::PassList (sub_82576620): each bucket linked to the next.
void PassListConstruct(Guest& g, PassList* list, uint32_t capacity, uint32_t bucket_count) {
  list->capacity = capacity;
  list->vtable = PassList::kVtable;
  list->used = 0;
  list->walk_done = 1;
  list->bucket_count = bucket_count;
  // An oversized count asks for 0xFFFFFFFF bytes (operator new[] fails), as the original.
  list->entries = g.Call(sub_8258C0C0,  // operator new[]
                         capacity <= 0x0CCCCCCCu ? capacity * uint32_t(sizeof(PassEntry)) : ~0u);
  list->buckets = g.Call(sub_8258C0C0,
                         bucket_count <= 0x0FFFFFFFu ? bucket_count * uint32_t(sizeof(PassBucket)) : ~0u);
  PassListClear(list);
  for (uint32_t i = 0; i + 1 < list->bucket_count; i++) {
    PassBucket* bucket = Element<PassBucket>(list->buckets, i);
    bucket->next_bucket = AddressOf(bucket + 1);
    bucket->unknown_12 = 0;
  }
  PassBucket* last = Element<PassBucket>(list->buckets, list->bucket_count - 1);
  last->next_bucket = 0;
  last->unknown_12 = 0;
}

// PassList::~PassList, deleting (sub_82576730)
void PassListDestruct(Guest& g, PassList* list, uint32_t flags) {
  list->vtable = PassList::kVtable;
  g.Call(sub_8258C940, list->entries);  // operator delete[]
  g.Call(sub_8258C940, list->buckets);
  if (flags & 1) {
    g.Call(sub_8258C868, list);  // operator delete
  }
}

// --- Sorting ---

// A NaN key sorts as +inf, last in its bucket. The original hangs on one:
// SortBucket's runs of equal keys never take a NaN (it isn't equal to
// itself), so the run is empty and the walk never moves on. Other keys are
// unchanged.
float SortableKey(float key) {
  return std::isnan(key) ? std::numeric_limits<float>::infinity() : key;
}

// A sort item's key: the queue's two getters are read directly, any other
// getter is called.
double SortKey(Guest& g, uint32_t getter, uint32_t item) {
  if (getter == kKeyGetter) {
    return SortableKey(At<QueuedChunk>(item)->key);
  }
  if (getter == kSequenceGetter) {
    return At<QueuedChunk>(item)->sequence;
  }
  g.CallAddress(getter, item);
  return g.ctx.f1.f64;
}

void Swap(u32_be* items, int32_t a, int32_t b) {
  const u32_be held = items[a];
  items[a] = items[b];
  items[b] = held;
}

// RenderQueue::Partition (sub_82574848): around the last item; returns its new place.
int32_t Partition(Guest& g, uint32_t items_address, int32_t low, int32_t high, uint32_t getter) {
  u32_be* items = At<u32_be>(items_address);
  const uint32_t pivot = items[high];
  int32_t left = low - 1;
  int32_t right = high;
  for (;;) {
    const double pivot_key = SortKey(g, getter, pivot);
    do {
      left++;
    } while (SortKey(g, getter, items[left]) < pivot_key);
    for (;;) {
      right--;
      if (left >= right) {
        Swap(items, left, high);
        return left;
      }
      if (!(pivot_key < SortKey(g, getter, items[right]))) {
        break;
      }
    }
    Swap(items, right, left);
  }
}

// RenderQueue::QuickSort (sub_82576798)
void QuickSort(Guest& g, uint32_t items, int32_t low, int32_t high, uint32_t getter) {
  while (low < high) {
    const int32_t middle = Partition(g, items, low, high, getter);
    QuickSort(g, items, low, middle - 1, getter);
    low = middle + 1;
  }
}

// The replay's sort of `count` items, as the original's first step and two halves.
void SortItems(Guest& g, uint32_t items, uint32_t count, uint32_t getter) {
  const int32_t high = int32_t(count) - 1;
  if (high <= 0) {
    return;
  }
  const int32_t middle = Partition(g, items, 0, high, getter);
  QuickSort(g, items, 0, middle - 1, getter);
  QuickSort(g, items, middle + 1, high, getter);
}

// --- The queue ---

PassList* Recording(RenderQueue* queue) {
  return At<PassList>(queue->passes[State(queue)->replaying == 0 ? 1 : 0]);
}

PassList* Replaying(RenderQueue* queue) {
  const uint32_t index = State(queue)->replaying;
  return At<PassList>(*At<u32_be>(AddressOf(queue->passes) + index * 4));
}

// RenderQueue::Init (sub_82574910): the drawer set up; the device's render targets kept.
void Init(Guest& g, RenderQueue* queue, uint32_t device) {
  g.CallVirtual(&State(queue)->drawer, PrimitiveDrawerSlots::kSetUp, device);
  for (uint32_t i = 0; i < 4; i++) {
    u32_be* target = &State(queue)->render_targets[i];
    *target = calls::GetRenderTarget(g, device, i);
  }
  u32_be* depth_stencil = &State(queue)->depth_stencil;
  *depth_stencil = calls::GetDepthStencil(g, device);
}

// RenderQueue::ClearRecording (sub_82574988)
void ClearRecording(Guest& g, RenderQueue* queue) {
  PassListClear(At<PassList>(g.CallVirtual(queue, RenderQueueClassSlots::kRecording)));
  State(queue)->sequence = 0.0f;
}

// RenderQueue::Add (sub_825749D8), the game's OT::Add: the chunk into the
// recording list's bucket with its key and the next order. Returns what the
// original leaves in r3. `caller` is only for the NaN key's log.
uint32_t Add(Guest& g, RenderQueue* queue, uint32_t chunk, uint32_t bucket, double key,
             uint32_t caller) {
  uint32_t result = AddressOf(queue);
  if (bucket > kLastBucket || key > double(kKeyMax) || key < double(kKeyMin)) {
    // DebugPrintf spills its arguments into its caller's frame: the original's.
    StackFrame frame(g.ctx, 144);
    g.ctx.f1.f64 = key;
    result = g.Call(sub_82586A00, kAddWarning, chunk, bucket, std::bit_cast<uint64_t>(key));  // DebugPrintf
  }
  if (chunk == 0) {
    return result;
  }
  if (subtick::UiSamples_Sampling()) {
    return 1;  // tick replay's UI samples draw nowhere (subtick/ui_samples.h)
  }
  // Tick replay: the chunk's owner, and its first slot's object (a recorded
  // world x view-projection chunk when that slot holds constants).
  constexpr uint16_t kConstantsSlot = 3;  // CommandChunkHeader::kConstants
  const uint32_t first_object =
      uint16_t(*At<guest::u16_be>(chunk + 2)) == kConstantsSlot ? uint32_t(*At<u32_be>(chunk + 4)) : 0;
  subtick::TickTags_NoteChunk(chunk, first_object);
  if (std::isnan(key)) {
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true)) {
      SBX_LOG_WARN("render queue: chunk {:08X} (first object {:08X}) added to bucket {} with a "
                   "NaN key by the caller returning to {:08X}; it sorts last in its bucket "
                   "(logged once)",
                   chunk, first_object, bucket, caller);
    }
  }
  QueuedChunk item;
  item.chunk = chunk;
  item.key = float(key);
  item.sequence = State(queue)->sequence;
  const uint32_t list = g.CallVirtual(queue, RenderQueueClassSlots::kRecording);
  const uint32_t added = PassListAdd(At<PassList>(list), item, bucket) ? 1 : 0;
  RenderQueueState* state = State(queue);
  state->sequence = float(state->sequence) + kSequenceStep;
  return added;
}

// Collects a bucket's chunks into the sort buffer through the list's walk.
uint32_t CollectBucket(PassList* list, const PassBucket* bucket) {
  list->unknown_28 = 0;
  list->walk = 0;
  list->walk_done = 1;
  if (bucket->first != 0) {
    list->walk = bucket->first;
    list->walk_done = 0;
  }
  uint32_t count = 0;
  if (list->walk_done != 0) {
    return 0;
  }
  while (list->walk_done == 0) {
    PassEntry* entry = At<PassEntry>(list->walk);
    *Element<u32_be>(kSortItems, count) = AddressOf(&entry->item);
    count++;
    list->walk = entry->next;
    if (entry->next == 0) {
      list->walk_done = 1;
    }
  }
  return count;
}

// SortBucket's order in one host sort by (key, sequence). The original's
// order is fully decided when no two items share both (equal keys, equal
// sequences): keys rise, and each run of equal keys rises by sequence.
// Sequences are unique within a list (0.1 steps from 0), so that's every
// real list; otherwise (or with a NaN sequence) this returns false with the
// items untouched and the original's quicksort decides. O(n log n), where the
// original's last-item pivot takes n^2/2 key reads on keys added in order.
bool SortBucketFast(uint32_t count) {
  struct Entry {
    float key;
    float sequence;
    uint32_t item;
  };
  thread_local std::vector<Entry> entries;
  entries.clear();
  entries.reserve(count);
  const u32_be* items = At<u32_be>(kSortItems);
  for (uint32_t i = 0; i < count; i++) {
    const uint32_t item = items[i];
    const QueuedChunk* queued = At<QueuedChunk>(item);
    const float sequence = queued->sequence;
    if (std::isnan(sequence)) {
      return false;
    }
    entries.push_back({SortableKey(queued->key), sequence, item});
  }
  std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
    if (a.key != b.key) {
      return a.key < b.key;
    }
    return a.sequence < b.sequence;
  });
  for (uint32_t i = 1; i < count; i++) {
    if (entries[i].key == entries[i - 1].key && entries[i].sequence == entries[i - 1].sequence) {
      return false;
    }
  }
  u32_be* out = At<u32_be>(kSortItems);
  for (uint32_t i = 0; i < count; i++) {
    out[i] = entries[i].item;
  }
  return true;
}

// A bucket's items sorted by key, then each run of equal keys by order added.
void SortBucket(Guest& g, uint32_t count) {
  if (count > 1 && SBX_GET(render_queue_fast_sort) && SortBucketFast(count)) {
    return;
  }
  SortItems(g, kSortItems, count, kKeyGetter);
  for (uint32_t i = 0; i < count;) {
    const float key = SortableKey(At<QueuedChunk>(*Element<u32_be>(kSortItems, i))->key);
    uint32_t run = 0;
    while (i + run < count &&
           SortableKey(At<QueuedChunk>(*Element<u32_be>(kSortItems, i + run))->key) == key) {
      run++;
    }
    SortItems(g, kSortItems + i * 4, run, kSequenceGetter);
    i += run;
  }
}

// RenderQueue::Render (sub_82576AB8): the replaying list's buckets in order,
// each sorted and its chunks run; then the objects queued for release freed.
void Render(Guest& g, RenderQueue* queue, uint32_t device, uint32_t value) {
  *At<u32_be>(kDevice) = device;
  {
    RenderQueueState* state = State(queue);
    state->unknown_44 = value;
    state->drawer_parameters.vertices = 0;
    state->drawer_parameters.vertex_count = 0;
    state->drawer_parameters.indices = 0;
    state->drawer_parameters.index_count = 0;
    *At<u32_be>(kDrawer) = AddressOf(&state->drawer);
    *At<u32_be>(kReleased) = AddressOf(&state->released_allocator);
    *At<u32_be>(kDrawerParameters) = AddressOf(&state->drawer_parameters);
    *At<u32_be>(kRenderTargets) = AddressOf(&state->render_targets);
    PointersClear(reinterpret_cast<PointerVector*>(&state->released_allocator));
  }
  // The last list's held releases (its frames between ticks are done).
  if (!g_held_releases.empty()) {
    std::vector<HeldRelease> held;
    held.swap(g_held_releases);
    for (const HeldRelease& release : held) {
      if (release.resource) {
        g.Call(sub_822A3DB8, release.object);  // Resource::Release
      } else {
        g.CallVirtual(At<void>(release.object), guest::kDeletingDestructorSlot, 1u);
      }
    }
  }

  PassList* list = At<PassList>(g.CallVirtual(queue, RenderQueueClassSlots::kReplaying));
  const uint32_t bucket_count = list->bucket_count;
  const uint32_t buckets = list->buckets;
  for (uint32_t b = 0; b < bucket_count; b++) {
    const uint32_t count = CollectBucket(list, Element<PassBucket>(buckets, b));
    if (count == 0) {
      continue;
    }
    SortBucket(g, count);
    for (uint32_t i = 0; i < count; i++) {
      const uint32_t chunk = At<QueuedChunk>(*Element<u32_be>(kSortItems, i))->chunk;
      subtick::TickTags_ChunkBegin(chunk);  // tick replay: its draws' owner
      RenderQueueRunChain(g, queue, chunk);
      subtick::TickTags_ChunkEnd();
    }
  }

  const uint32_t released_count = At<PointerVector>(*At<u32_be>(kReleased))->Size();
  for (uint32_t i = 0; i < released_count; i++) {
    PointerVector* released = At<PointerVector>(*At<u32_be>(kReleased));
    if (released->first == 0 || released->Size() <= i) {
      g.Call(sub_82579AD8);  // std::_Xran (throws)
    }
    u32_be* item = At<u32_be>(released->first + i * 4);
    if (*item != 0) {
      if (HoldReleases()) {
        g_held_releases.push_back({uint32_t(*item), false});
      } else {
        subtick::TickTags_NoteReleased(*item);  // tick replay: not drawn again
        g.CallVirtual(At<void>(*item), guest::kDeletingDestructorSlot, 1u);
      }
      *item = 0;
    }
  }
  *At<u32_be>(kDevice) = 0;
}

// RenderQueue::RenderQueue (sub_82576E60): the state, two pass lists of
// 4,096 entries (here 16,384, for --draw_distance: what doesn't fit isn't
// drawn) and 1,024 buckets, both cleared.
void Construct(Guest& g, RenderQueue* queue) {
  queue->vtable = RenderQueue::kVtable;
  RenderQueueState* state = At<RenderQueueState>(g.Call(sub_8258C000, 88u));  // operator new
  if (state != nullptr) {
    g.Call(sub_82586A60, &state->drawer);  // PrimitiveDrawer::PrimitiveDrawer
    state->released_first = 0;
    state->released_last = 0;
    state->released_end = 0;
  }
  queue->state = AddressOf(state);
  for (uint32_t i = 0; i < 2; i++) {
    PassList* list = At<PassList>(g.Call(sub_8258C000, uint32_t(sizeof(PassList))));
    if (list != nullptr) {
      PassListConstruct(g, list, 16384, 1024);
    }
    queue->passes[i] = AddressOf(list);
  }
  PassListClear(At<PassList>(queue->passes[0]));
  PassListClear(At<PassList>(queue->passes[1]));
  state = State(queue);
  state->replaying = 0;
  state->sequence = 0.0f;
  for (uint32_t i = 0; i < 4; i++) {
    State(queue)->render_targets[i] = 0;
  }
  State(queue)->depth_stencil = 0;
}

// RenderQueue::~RenderQueue (sub_82576938)
void Destruct(Guest& g, RenderQueue* queue) {
  queue->vtable = RenderQueue::kVtable;
  for (uint32_t i = 0; i < 2; i++) {
    if (queue->passes[i] != 0) {
      g.CallVirtual(At<void>(queue->passes[i]), guest::kDeletingDestructorSlot, 1u);
    }
  }
  RenderQueueState* state = State(queue);
  if (state == nullptr) {
    return;
  }
  if (state->released_first != 0) {
    g.Call(sub_8258C868, state->released_first);  // operator delete
  }
  state->released_first = 0;
  state->released_last = 0;
  state->released_end = 0;
  g.Call(sub_82586AA8, &state->drawer);  // PrimitiveDrawer::~PrimitiveDrawer
  g.Call(sub_8258C868, state);
}

// --- The chunk chain ---

// One command: [id, two arguments, -], its data from the next slot.
struct CommandHeader {
  u32_be id;
  u32_be argument_1;
  u32_be argument_2;
  uint8_t unknown_12[4];
};
GUEST_SIZE(CommandHeader, 16);

// Runs commands from `at` to the end command; returns the end command's address.
uint32_t RunCommands(Guest& g, uint32_t at) {
  for (;;) {
    const CommandHeader* command = At<CommandHeader>(at);
    if (int32_t(uint32_t(command->id)) == int32_t(kEndCommand)) {
      return at;
    }
    const uint32_t handler = *Element<u32_be>(kCommandHandlers, command->id);
    const uint32_t extra =
        g.CallAddress(handler, at + kSlotBytes, uint32_t(command->argument_1),
                      uint32_t(command->argument_2));
    at += (extra + 1) * kSlotBytes;
  }
}

// ChunkChain::RunSingles (sub_82574238): each slot's handler from the single
// table returns how many more slots it used. Ends the chain.
void RunSingles(Guest& g, uint32_t chunk) {
  const uint32_t count = At<CommandChunkHeader>(chunk)->count;
  for (uint32_t i = 0; i < count;) {
    const uint32_t slot = chunk + (i + 1) * kSlotBytes;
    const uint32_t handler = *Element<u32_be>(kSingleHandlers, *At<u32_be>(slot));
    i += g.CallAddress(handler, slot) + 1;
  }
}

// Each chunk kind's run (sub_82574238 to sub_82574470); returns the next chunk or 0.
uint32_t RunChunk(Guest& g, int32_t kind, uint32_t chunk) {
  const CommandChunkHeader* header = At<CommandChunkHeader>(chunk);
  switch (kind) {
    case kChunkSingles:
      RunSingles(g, chunk);
      return 0;
    case kChunkInline:  // The next chunk follows the end command.
      return RunCommands(g, chunk + kSlotBytes) + kSlotBytes;
    case kChunkInlineLinked:
      RunCommands(g, chunk + kSlotBytes);
      return At<CommandChunkHeader>(chunk)->link;
    case kChunkOutOfLine:  // The next chunk follows the header.
      RunCommands(g, header->link);
      return chunk + kSlotBytes;
    case kChunkOutOfLineLast:
      RunCommands(g, header->link);
      return 0;
    case kChunkInlineLast:
      RunCommands(g, chunk + kSlotBytes);
      return 0;
    default:
      return 0;
  }
}

// --- Single commands (the table at 0x8264EAA8) ---

// A single command's slot: the id, a count or arguments, then its data.
struct SingleCommand {
  u32_be id;
  u32_be count;
  u32_be word_8;
  u32_be word_12;
};
GUEST_SIZE(SingleCommand, 16);

// Two words a data slot.
struct CommandPair {
  u32_be first;
  u32_be second;
  uint8_t unknown_8[8];
};
GUEST_SIZE(CommandPair, 16);

// The data that follows a command's slot.
template <typename T>
T* CommandData(SingleCommand* command) {
  return At<T>(AddressOf(command) + uint32_t(sizeof(SingleCommand)));
}

CommandPair* Pairs(SingleCommand* command) { return CommandData<CommandPair>(command); }

// 1: render states, through the device's setter for each state.
uint32_t SetRenderStates(Guest& g, SingleCommand* command) {
  CommandPair* pairs = Pairs(command);
  for (uint32_t left = command->count; left != 0; left--, pairs++) {
    calls::SetRenderState(g, Device(), pairs->first, pairs->second);
  }
  return command->count;
}

// 2: sampler states [sampler, state, value], through the device's setter for each state.
uint32_t SetSamplerStates(Guest& g, SingleCommand* command) {
  SamplerStateItem* states = CommandData<SamplerStateItem>(command);
  for (uint32_t i = 0; i < command->count; i++) {
    calls::SetSamplerState(g, Device(), states[i].sampler, states[i].state, states[i].value);
  }
  return command->count;
}

// A command of [a, b] pairs, each passed to a device call.
template <typename Call>
uint32_t ForEachPair(SingleCommand* command, Call call) {
  CommandPair* pairs = Pairs(command);
  for (uint32_t i = 0; i < command->count; i++) {
    call(Device(), pairs[i]);
  }
  return command->count;
}

// 7: shader constants. Word 4 the shader (0 vertex, 1 pixel), word 8 the
// type (0 integer, 1 float, 2 boolean, 4 booleans as a bit mask), byte 12
// the first register, byte 13 the count; the data follows.
uint32_t SetShaderConstants(Guest& g, SingleCommand* command) {
  struct ConstantsHeader {
    u32_be id;
    u32_be shader;
    u32_be type;
    uint8_t first;
    uint8_t count;
    uint8_t unknown_14[2];
  };
  const ConstantsHeader* header = reinterpret_cast<const ConstantsHeader*>(command);
  const uint32_t data = AddressOf(CommandData<uint8_t>(command));
  if (header->shader > 1) {
    return 0;
  }
  const device::Stage stage = header->shader == 0 ? device::Stage::kVertex : device::Stage::kPixel;
  const uint32_t first = header->first;
  const uint32_t count = header->count;
  switch (uint32_t(header->type)) {
    case 0:
      calls::SetIntConstants(g, Device(), stage, first, data, count);
      break;
    case 1:
      calls::SetFloatConstants(g, Device(), stage, first, data, count);
      break;
    case 2:
      calls::SetBoolConstants(g, Device(), stage, first, data, count);
      break;
    case 3:
      g.ctx.r5.u64 = data;  // Left from the other types' calls; the print reads it.
      g.Call(sub_82293CB8, kConstantTypeWarning);  // A debug print
      break;
    case 4: {
      // Booleans: a bit mask and a count, set as one word each from the original's frame.
      StackFrame frame(g.ctx, 224);
      struct BooleanConstants {
        u32_be bits;
        u32_be count;
      };
      const BooleanConstants* booleans = At<BooleanConstants>(data);
      const uint32_t bits = booleans->bits;
      const uint32_t words = booleans->count;
      for (uint32_t i = 0; i < words; i++) {
        const uint32_t shift = i & 63;  // A shift of 32 or more gives 0.
        const uint32_t mask = shift < 32 ? 1u << shift : 0;
        *At<u32_be>(frame.Local(80) + i * 4) = (bits & mask) != 0 ? 1 : 0;
      }
      calls::SetBoolConstants(g, Device(), stage, first, frame.Local(80), words);
      break;
    }
    default:
      break;
  }
  return count;
}

// 5: the drawer's vertices (24 bytes each) follow; returns their slots.
uint32_t SetDrawerVertices(SingleCommand* command) {
  DrawerParameters* parameters = At<DrawerParameters>(*At<u32_be>(kDrawerParameters));
  const uint32_t count = command->count;
  parameters->vertices = AddressOf(CommandData<uint8_t>(command));
  parameters->vertex_count = count;
  return (count * 24 + 15) >> 4;
}

// 6: the drawer's indices (32-bit when word 8 is set) follow; returns their slots.
uint32_t SetDrawerIndices(SingleCommand* command) {
  DrawerParameters* parameters = At<DrawerParameters>(*At<u32_be>(kDrawerParameters));
  const uint32_t count = command->count;
  const uint32_t wide = command->word_8;
  parameters->indices = AddressOf(CommandData<uint8_t>(command));
  parameters->index_count = count;
  parameters->indices_32_bit = wide;
  return (count * (wide != 0 ? 4 : 2) + 15) >> 4;
}

// 13 and 14: the drawer's primitive type and shaders, then its SetShaders.
uint32_t SetUpDrawer(Guest& g, SingleCommand* command) {
  DrawerParameters* parameters = At<DrawerParameters>(*At<u32_be>(kDrawerParameters));
  const uint32_t drawer = *At<u32_be>(kDrawer);
  const uint32_t device = Device();
  parameters->primitive_type = uint32_t(command->count);
  parameters->vertex_shader = uint32_t(command->word_8);
  parameters->pixel_shader = uint32_t(command->word_12);
  g.CallVirtual(At<void>(drawer), PrimitiveDrawerSlots::kSetShaders, device, uint32_t(command->word_8),
                uint32_t(command->word_12));
  return 0;
}

// 16: the drawer's indexed draw; the render state toggle off unless vertex
// shader 1 is chosen, and the stream and texture 0 unset afterwards.
uint32_t DrawerDraw(Guest& g) {
  const DrawerParameters* parameters = At<DrawerParameters>(*At<u32_be>(kDrawerParameters));
  if (parameters->vertex_count == 0) {
    return 0;
  }
  const uint32_t saved = calls::ViewportEnable(g, Device());  // the toggle's state
  parameters = At<DrawerParameters>(*At<u32_be>(kDrawerParameters));
  const uint32_t viewport = parameters->vertex_shader == 1 ? 0u : 1u;
  calls::SetRenderState(g, Device(), device::render_state::kViewportEnable, viewport);
  parameters = At<DrawerParameters>(*At<u32_be>(kDrawerParameters));
  void* drawer = At<void>(*At<u32_be>(kDrawer));
  g.CallVirtual(drawer, PrimitiveDrawerSlots::kDrawIndexed, Device(), uint32_t(parameters->primitive_type),
                uint32_t(parameters->vertices), uint32_t(parameters->vertex_count),
                uint32_t(parameters->indices), uint32_t(parameters->index_count),
                uint32_t(parameters->indices_32_bit));
  if (TellDevice()) {
    device::Draw(g.base, device::DrawKind::kInlineIndexed, 16, true);
  }
  calls::SetStreamSource(g, Device(), 0, 0, 0, 0);
  calls::SetTexture(g, Device(), 0, 0);
  calls::SetRenderState(g, Device(), device::render_state::kViewportEnable, saved);
  return 0;
}

// The second table's 15 (sub_82575148): the drawer's draw of its vertices
// (no indices), with the toggle and unsets as DrawerDraw's.
uint32_t DrawerDrawVertices(Guest& g) {
  const DrawerParameters* parameters = At<DrawerParameters>(*At<u32_be>(kDrawerParameters));
  if (parameters->vertex_count == 0) {
    return 0;
  }
  const uint32_t saved = calls::ViewportEnable(g, Device());  // the toggle's state
  parameters = At<DrawerParameters>(*At<u32_be>(kDrawerParameters));
  const uint32_t viewport = parameters->vertex_shader == 1 ? 0u : 1u;
  calls::SetRenderState(g, Device(), device::render_state::kViewportEnable, viewport);
  parameters = At<DrawerParameters>(*At<u32_be>(kDrawerParameters));
  void* drawer = At<void>(*At<u32_be>(kDrawer));
  g.CallVirtual(drawer, PrimitiveDrawerSlots::kDraw, Device(), uint32_t(parameters->primitive_type),
                uint32_t(parameters->vertices), uint32_t(parameters->vertex_count));
  if (TellDevice()) {
    device::Draw(g.base, device::DrawKind::kInlineVertices, 15, true);
  }
  calls::SetStreamSource(g, Device(), 0, 0, 0, 0);
  calls::SetTexture(g, Device(), 0, 0);
  calls::SetRenderState(g, Device(), device::render_state::kViewportEnable, saved);
  return 0;
}

// 17: DrawVertices (type, start, primitive count).
uint32_t DrawVertices(Guest& g, SingleCommand* command) {
  const uint32_t type = command->count;
  const uint32_t start = command->word_8;
  const uint32_t vertices = VertexCount(type, command->word_12);
  g.Call(sub_825A3B00, Device(), type, start, vertices);  // Device::DrawVertices
  if (TellDevice()) {
    device::Draw(g.base, device::DrawKind::kVertices, 17, true);
  }
  return 0;
}

// 18: DrawIndexedVertices (type, base vertex in the high half and start in
// the low half, primitive count).
uint32_t DrawIndexedVertices(Guest& g, SingleCommand* command) {
  const uint32_t type = command->count;
  const uint32_t starts = command->word_8;
  const uint32_t vertices = VertexCount(type, command->word_12);
  g.Call(sub_825A3ED0, Device(), type, int32_t(starts) >> 16, starts & 0xFFFF,
         vertices);  // Device::DrawIndexedVertices
  if (TellDevice()) {
    device::Draw(g.base, device::DrawKind::kIndexed, 18, true);
  }
  return 0;
}

// 19: DrawPrimitiveUP: type, vertex count and stride (halfwords), the vertices' address.
uint32_t DrawPrimitiveUP(Guest& g, SingleCommand* command) {
  struct DrawUp {
    u32_be id;
    u32_be type;
    guest::u16_be count;
    guest::u16_be stride;
    u32_be vertices;
  };
  const DrawUp* draw = reinterpret_cast<const DrawUp*>(command);
  const uint32_t to = g.Call(sub_825A31A0, Device(), uint32_t(draw->type), uint32_t(draw->count),
                             uint32_t(draw->stride));  // Device::BeginVertices
  if (to != 0) {
    g.Call(sub_8258CB90, to, uint32_t(draw->vertices),
           uint32_t(draw->stride) * uint32_t(draw->count));  // memcpy (wrapped)
    g.Call(sub_825A3AE0, Device());  // Device::EndVertices
    if (TellDevice()) {
      device::Draw(g.base, device::DrawKind::kInlineVertices, 19, true);
    }
  }
  return 0;
}

// 20: each resource released.
uint32_t ReleaseResources(Guest& g, SingleCommand* command) {
  CommandPair* pairs = Pairs(command);
  for (uint32_t i = 0; i < command->count; i++) {
    if (pairs[i].first != 0) {
      if (HoldReleases()) {
        g_held_releases.push_back({uint32_t(pairs[i].first), true});
        continue;
      }
      subtick::TickTags_NoteReleased(uint32_t(pairs[i].first));  // tick replay: not drawn again
      g.Call(sub_822A3DB8, uint32_t(pairs[i].first));  // Resource::Release
    }
  }
  return command->count;
}

// 22: each [-, object, kind] released; an object no longer in use of kind 1
// goes on the release list, then is told so.
uint32_t ReleaseObjects(Guest& g, SingleCommand* command) {
  struct ReleasedObject {
    u32_be unknown_0;
    u32_be object;
    u32_be kind;
    uint8_t unknown_12[4];
  };
  for (uint32_t i = 0; i < command->count; i++) {
    ReleasedObject* entry = CommandData<ReleasedObject>(command) + i;
    g.CallVirtual(At<void>(entry->object), 1);
    const uint32_t busy = g.CallVirtual(At<void>(entry->object), 2) & 0xFF;
    if (busy == 0 && entry->kind == 1) {
      PointersPushBack(g, At<PointerVector>(*At<u32_be>(kReleased)), entry->object);
      g.CallVirtual(At<void>(entry->object), 3);
    }
  }
  return command->count;
}

// 25: Device::Resolve. Word 0 of the data holds which of its optional
// arguments are given (1 the source rect, 2 the destination, 4 the point,
// 8 the clear color as four bytes, 16 the last stack argument).
uint32_t Resolve(Guest& g, SingleCommand* command) {
  struct ResolveData {
    u32_be flags;
    u32_be resolve_flags;
    uint8_t source_rect[16];
    u32_be destination;
    uint8_t point[8];
    u32_be unknown_36;
    u32_be unknown_40;
    uint8_t clear_color[4];
    f32_be clear_z;
    u32_be unknown_52;
    uint8_t unknown_56[8];
  };
  static_assert(offsetof(ResolveData, clear_color) == 44 && offsetof(ResolveData, unknown_56) == 56);
  ResolveData* data = CommandData<ResolveData>(command);
  // The stack arguments and the clear color sit in the original's frame.
  StackFrame frame(g.ctx, 208);
  const uint32_t color = frame.Local(144);
  for (uint32_t i = 0; i < 4; i++) {
    *At<f32_be>(color + i * 4) = float(data->clear_color[i]) * kByteToUnit;
  }
  const uint32_t flags = data->flags;
  *At<u32_be>(frame.Local(100)) = (flags & 16) != 0 ? AddressOf(&data->unknown_56) : 0;
  *At<u32_be>(frame.Local(92)) = uint32_t(data->unknown_52);
  g.ctx.f1.f64 = double(float(data->clear_z));
  g.Call(sub_822AC858, Device(), uint32_t(data->resolve_flags),
         (flags & 1) != 0 ? AddressOf(data->source_rect) : 0u,
         (flags & 2) != 0 ? uint32_t(data->destination) : 0u,
         (flags & 4) != 0 ? AddressOf(data->point) : 0u, uint32_t(data->unknown_36),
         uint32_t(data->unknown_40),
         (flags & 8) != 0 ? color : 0u);  // Device::Resolve (wrapped)
  return command->count;
}

// 26: Device::Clear (flags, color, z, stencil).
uint32_t Clear(Guest& g, SingleCommand* command) {
  struct ClearData {
    uint8_t unknown_16[4];
    u32_be flags;
    uint8_t unknown_24[16];
    u32_be color;
    f32_be z;
    u32_be stencil;
  };
  const ClearData* data = CommandData<ClearData>(command);
  g.ctx.f1.f64 = double(float(data->z));
  g.ctx.r9.u64 = uint32_t(data->stencil);
  g.ctx.r10.u64 = 0;
  g.Call(sub_8229DB38, Device(), 0u, 0u, uint32_t(data->flags), uint32_t(data->color));  // Device::Clear
  return command->count;
}

// 27: DrawIndexedPrimitiveUP: Begin gives where the indices (16 or 32-bit)
// and vertices go; they're copied in and the draw ended.
uint32_t DrawIndexedPrimitiveUP(Guest& g, SingleCommand* command) {
  struct DrawIndexedUp {
    u32_be type;
    u32_be base_vertex;
    u32_be vertex_count;
    u32_be index_count;
    u32_be index_format;  // 1 for 16-bit.
    u32_be stride;
    u32_be indices;
    u32_be vertices;
  };
  const DrawIndexedUp* draw = CommandData<DrawIndexedUp>(command);
  StackFrame frame(g.ctx, 144);
  const uint32_t index_to = frame.Local(96);
  const uint32_t vertex_to = frame.Local(100);
  *At<u32_be>(frame.Local(84)) = vertex_to;  // The ninth argument, on the stack.
  *At<u32_be>(index_to) = 0;
  *At<u32_be>(vertex_to) = 0;
  const uint32_t failed = g.Call(sub_825A35F0, Device(), uint32_t(draw->type),
                                 uint32_t(draw->base_vertex), uint32_t(draw->vertex_count),
                                 uint32_t(draw->index_count), uint32_t(draw->index_format),
                                 uint32_t(draw->stride), index_to);  // Device::BeginIndexedVertices
  if (failed == 0) {
    const uint32_t index_size = draw->index_format == 1 ? 2 : 4;
    g.Call(sub_8258CB90, uint32_t(*At<u32_be>(index_to)), uint32_t(draw->indices),
           draw->index_count * index_size);  // memcpy (wrapped)
    g.Call(sub_8258CB90, uint32_t(*At<u32_be>(vertex_to)), uint32_t(draw->vertices),
           draw->vertex_count * draw->stride);
    g.Call(sub_825A3AE0, Device());  // Device::EndVertices
    if (TellDevice()) {
      device::Draw(g.base, device::DrawKind::kInlineIndexed, 27, true);
    }
  }
  return command->count;
}

// 28: a callback object's virtual 0 with the device.
uint32_t Callback(Guest& g, SingleCommand* command) {
  g.CallVirtual(At<void>(command->count), 0, Device());
  if (TellDevice()) {
    device::ForgetAll();  // a callback sets what it likes
  }
  return 0;
}

// PrimitiveDecl::Init (sub_825770D8)
void PrimitiveDeclarationInit(Guest& g) {
  *At<u32_be>(kPrimitiveDeclaration) =
      g.Call(sub_822A5F28, kPrimitiveElements);  // CreateVertexDeclaration
  *At<u32_be>(kPrimitiveDeclarationReady) = 1;
}

}  // namespace

void RenderQueueRunChain(Guest& g, RenderQueue* /*queue*/, uint32_t chunk) {
  while (chunk != 0) {
    const int32_t kind = int16_t(At<CommandChunkHeader>(chunk)->kind);
    if (uint32_t(kind) > uint32_t(kChunkEnd)) {
      continue;  // The original spins here on a bad kind.
    }
    if (kind == kChunkEnd) {
      return;
    }
    chunk = RunChunk(g, kind, chunk);
  }
}

}  // namespace game

using namespace game;

#define SBX_RENDER_QUEUE_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                  \
  if (!On()) {                          \
    __imp__##name(ctx, base);           \
    return;                             \
  }                                     \
  Guest g(ctx, base);

// The second table's 15 (the helper object's draw): r3 its slot (not read);
// r3 back 0, the slots used after it. Called from
// src/renderer/replay_hooks.cpp's wrapper.
void hooks::NativeRenderQueue_DrawerDrawVertices(PPCContext& ctx, uint8_t* base) {
  if (!On()) {
    __imp__sub_82575148(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = DrawerDrawVertices(g);
}

// --- The queue's virtuals ---

// RenderQueue::Init (slot 0): r4 the device.
extern "C" REX_FUNC(sub_82574910) {
  SBX_RENDER_QUEUE_FALLBACK(sub_82574910)
  Init(g, At<RenderQueue>(ctx.r3.u32), ctx.r4.u32);
}

// Slot 1: the drawer's Release, with the caller's other registers as they are.
extern "C" REX_FUNC(sub_825741D0) {
  SBX_RENDER_QUEUE_FALLBACK(sub_825741D0)
  RenderQueue* queue = At<RenderQueue>(ctx.r3.u32);
  void* drawer = &State(queue)->drawer;
  g.CallVirtual(drawer, PrimitiveDrawerSlots::kRelease);
}

// RenderQueue::ClearRecording (slot 2)
extern "C" REX_FUNC(sub_82574988) {
  SBX_RENDER_QUEUE_FALLBACK(sub_82574988)
  ClearRecording(g, At<RenderQueue>(ctx.r3.u32));
}

// RenderQueue::Add (slot 4): r4 the chunk, r5 the bucket, f1 the key.
extern "C" REX_FUNC(sub_825749D8) {
  SBX_RENDER_QUEUE_FALLBACK(sub_825749D8)
  ctx.r3.u64 = Add(g, At<RenderQueue>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.f1.f64,
                   uint32_t(ctx.lr));
}

// RenderQueue::Render (slot 5): r4 the device.
extern "C" REX_FUNC(sub_82576AB8) {
  SBX_RENDER_QUEUE_FALLBACK(sub_82576AB8)
  Render(g, At<RenderQueue>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32);
}

// RenderQueue::Flip (slot 6)
extern "C" REX_FUNC(sub_825741E8) {
  SBX_RENDER_QUEUE_FALLBACK(sub_825741E8)
  RenderQueueState* state = State(At<RenderQueue>(ctx.r3.u32));
  state->replaying = state->replaying == 0 ? 1 : 0;
}

// RenderQueue::Recording (slot 7)
extern "C" REX_FUNC(sub_82574200) {
  SBX_RENDER_QUEUE_FALLBACK(sub_82574200)
  ctx.r3.u64 = AddressOf(Recording(At<RenderQueue>(ctx.r3.u32)));
}

// RenderQueue::Replaying (slot 8)
extern "C" REX_FUNC(sub_82574220) {
  SBX_RENDER_QUEUE_FALLBACK(sub_82574220)
  ctx.r3.u64 = AddressOf(Replaying(At<RenderQueue>(ctx.r3.u32)));
}

// RenderQueue::RenderQueue
extern "C" REX_FUNC(sub_82576E60) {
  SBX_RENDER_QUEUE_FALLBACK(sub_82576E60)
  RenderQueue* queue = At<RenderQueue>(ctx.r3.u32);
  Construct(g, queue);
  ctx.r3.u64 = AddressOf(queue);
}

// RenderQueue::~RenderQueue
extern "C" REX_FUNC(sub_82576938) {
  SBX_RENDER_QUEUE_FALLBACK(sub_82576938)
  Destruct(g, At<RenderQueue>(ctx.r3.u32));
}

// RenderQueue's deleting destructor (slot 9): r4 the flags.
extern "C" REX_FUNC(sub_825769F8) {
  SBX_RENDER_QUEUE_FALLBACK(sub_825769F8)
  RenderQueue* queue = At<RenderQueue>(ctx.r3.u32);
  const uint32_t flags = ctx.r4.u32;
  Destruct(g, queue);
  if (flags & 1) {
    g.Call(sub_8258C868, queue);  // operator delete
  }
  ctx.r3.u64 = AddressOf(queue);
}

// --- Pass lists and sorting ---

extern "C" REX_FUNC(sub_82574748) {
  SBX_RENDER_QUEUE_FALLBACK(sub_82574748)
  PassListClear(At<PassList>(ctx.r3.u32));
}

// PassList::Add: r4 and r5 hold the QueuedChunk (chunk, key; sequence, -), r6 the bucket.
extern "C" REX_FUNC(sub_82574798) {
  SBX_RENDER_QUEUE_FALLBACK(sub_82574798)
  QueuedChunk item;
  item.chunk = uint32_t(ctx.r4.u64 >> 32);
  item.key = std::bit_cast<float>(uint32_t(ctx.r4.u64));
  item.sequence = std::bit_cast<float>(uint32_t(ctx.r5.u64 >> 32));
  ctx.r3.u64 = PassListAdd(At<PassList>(ctx.r3.u32), item, ctx.r6.u32) ? 1 : 0;
}

// PassList::PassList: r4 the capacity, r5 the bucket count.
extern "C" REX_FUNC(sub_82576620) {
  SBX_RENDER_QUEUE_FALLBACK(sub_82576620)
  PassList* list = At<PassList>(ctx.r3.u32);
  PassListConstruct(g, list, ctx.r4.u32, ctx.r5.u32);
  ctx.r3.u64 = AddressOf(list);
}

// PassList's deleting destructor
extern "C" REX_FUNC(sub_82576730) {
  SBX_RENDER_QUEUE_FALLBACK(sub_82576730)
  PassList* list = At<PassList>(ctx.r3.u32);
  PassListDestruct(g, list, ctx.r4.u32);
  ctx.r3.u64 = AddressOf(list);
}

// RenderQueue::Partition: r3 the items, r4 low, r5 high, r6 the key getter.
extern "C" REX_FUNC(sub_82574848) {
  SBX_RENDER_QUEUE_FALLBACK(sub_82574848)
  ctx.r3.u64 = uint64_t(int64_t(
      Partition(g, ctx.r3.u32, int32_t(ctx.r4.u32), int32_t(ctx.r5.u32), ctx.r6.u32)));
}

// RenderQueue::QuickSort: the same arguments.
extern "C" REX_FUNC(sub_82576798) {
  SBX_RENDER_QUEUE_FALLBACK(sub_82576798)
  QuickSort(g, ctx.r3.u32, int32_t(ctx.r4.u32), int32_t(ctx.r5.u32), ctx.r6.u32);
}

// QueuedChunk::Sequence (the sort's second key; f1)
extern "C" REX_FUNC(sub_825741C8) {
  SBX_RENDER_QUEUE_FALLBACK(sub_825741C8)
  ctx.f1.f64 = double(float(At<QueuedChunk>(ctx.r3.u32)->sequence));
}

// --- The chunk chain ---

// ChunkChain::Run: r4 the first chunk.
extern "C" REX_FUNC(sub_82574AA8) {
  SBX_RENDER_QUEUE_FALLBACK(sub_82574AA8)
  RenderQueueRunChain(g, At<RenderQueue>(ctx.r3.u32), ctx.r4.u32);
}

// The chunk kinds' runs: r4 the chunk; each returns the next chunk or 0.
#define SBX_CHUNK_RUN(name, kind)                  \
  extern "C" REX_FUNC(name) {                      \
    SBX_RENDER_QUEUE_FALLBACK(name)                \
    ctx.r3.u64 = RunChunk(g, kind, ctx.r4.u32);    \
  }
SBX_CHUNK_RUN(sub_82574238, kChunkSingles)
SBX_CHUNK_RUN(sub_825742A0, kChunkInline)
SBX_CHUNK_RUN(sub_82574320, kChunkInlineLinked)
SBX_CHUNK_RUN(sub_82574388, kChunkOutOfLine)
SBX_CHUNK_RUN(sub_825743F0, kChunkOutOfLineLast)
SBX_CHUNK_RUN(sub_82574470, kChunkInlineLast)

// --- Single commands: r3 the command's slot; r3 back the extra slots used ---

#define SBX_SINGLE(name, call)                             \
  extern "C" REX_FUNC(name) {                              \
    SBX_RENDER_QUEUE_FALLBACK(name)                        \
    SingleCommand* command = At<SingleCommand>(ctx.r3.u32); \
    (void)command;                                         \
    ctx.r3.u64 = (call);                                   \
  }

SBX_SINGLE(sub_82574B70, SetRenderStates(g, command))
SBX_SINGLE(sub_82574BD0, SetSamplerStates(g, command))
// 3: blend controls [render target, value].
SBX_SINGLE(sub_82574C38, ForEachPair(command, [&](uint32_t device, const CommandPair& pair) {
             calls::SetBlendControl(g, device, pair.first, pair.second);
           }))
// 4: textures [sampler, texture].
SBX_SINGLE(sub_82574C90, ForEachPair(command, [&](uint32_t device, const CommandPair& pair) {
             calls::SetTexture(g, device, pair.first, pair.second);
           }))
SBX_SINGLE(sub_825744F0, SetDrawerVertices(command))
SBX_SINGLE(sub_82574520, SetDrawerIndices(command))
SBX_SINGLE(sub_82574CE8, SetShaderConstants(g, command))
// 8: vertex shaders.
SBX_SINGLE(sub_82574F88, ForEachPair(command, [&](uint32_t device, const CommandPair& pair) {
             calls::SetVertexShader(g, device, pair.first);
           }))
// 9: pixel shaders.
SBX_SINGLE(sub_82574FE0, ForEachPair(command, [&](uint32_t device, const CommandPair& pair) {
             calls::SetPixelShader(g, device, pair.first);
           }))
// 10: vertex declarations.
SBX_SINGLE(sub_82575038, ForEachPair(command, [&](uint32_t device, const CommandPair& pair) {
             calls::SetVertexDeclaration(g, device, pair.first);
           }))
// 11: stream sources [stream, buffer, offset, stride].
SBX_SINGLE(sub_82575090, ForEachPair(command, [&](uint32_t device, const CommandPair& pair) {
             const u32_be* words = &pair.first;
             calls::SetStreamSource(g, device, words[0], words[1], words[2], words[3]);
           }))
// 12: index buffers.
SBX_SINGLE(sub_825750F0, ForEachPair(command, [&](uint32_t device, const CommandPair& pair) {
             calls::SetIndices(g, device, pair.first);
           }))
SBX_SINGLE(sub_82574560, SetUpDrawer(g, command))
SBX_SINGLE(sub_82575218, DrawerDraw(g))
SBX_SINGLE(sub_825752E0, DrawVertices(g, command))
SBX_SINGLE(sub_82575338, DrawIndexedVertices(g, command))
SBX_SINGLE(sub_82575398, DrawPrimitiveUP(g, command))
SBX_SINGLE(sub_82575408, ReleaseResources(g, command))
SBX_SINGLE(sub_82576F70, ReleaseObjects(g, command))
// 23: render targets [-, index, surface].
SBX_SINGLE(sub_82575460, ForEachPair(command, [&](uint32_t device, const CommandPair& pair) {
             const u32_be* words = &pair.first;
             calls::SetRenderTarget(g, device, words[1], words[2]);
           }))
// 24: depth stencil surfaces [-, surface].
SBX_SINGLE(sub_825754B8, ForEachPair(command, [&](uint32_t device, const CommandPair& pair) {
             calls::SetDepthStencil(g, device, pair.second);
           }))
SBX_SINGLE(sub_82575510, Resolve(g, command))
SBX_SINGLE(sub_82575638, Clear(g, command))
SBX_SINGLE(sub_82575690, DrawIndexedPrimitiveUP(g, command))
SBX_SINGLE(sub_825745C0, Callback(g, command))

// Returns its second argument: the replay table's no-op command (ids 0, 36
// and 37 of 0x8264EB40 return their first argument word) and other tables'
// folded copies.
extern "C" REX_FUNC(sub_82574600) {
  SBX_RENDER_QUEUE_FALLBACK(sub_82574600)
  (void)g;
  ctx.r3.u64 = ctx.r4.u64;
}

// PrimitiveDecl::Init: returns 1.
extern "C" REX_FUNC(sub_825770D8) {
  SBX_RENDER_QUEUE_FALLBACK(sub_825770D8)
  PrimitiveDeclarationInit(g);
  ctx.r3.u64 = 1;
}
