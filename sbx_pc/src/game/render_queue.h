// The render queue (the game's ordering table): chunks of recorded commands
// queued with a sort key into one of 2,057 buckets of a pass list, two pass
// lists traded each frame (one recording, one replayed), and the replay that
// sorts each bucket and runs its chunks' commands.

#pragma once

#include "game/guest_types.h"
#include "game/model_animation.h"
#include "game/render_services.h"

#include <cstddef>
#include <cstdint>

namespace game {

using guest::f32_be;
using guest::u32_be;

// A chunk on the queue with its sort key and the order it was added in.
struct QueuedChunk {
  u32_be chunk;
  f32_be key;
  f32_be sequence;
};
GUEST_SIZE(QueuedChunk, 12);

struct PassEntry {
  u32_be next;
  QueuedChunk item;
  uint8_t unknown_16[4];
};
GUEST_SIZE(PassEntry, 20);

struct PassBucket {
  u32_be first;
  u32_be last;
  u32_be next_bucket;
  u32_be unknown_12;
};
GUEST_SIZE(PassBucket, 16);

// PassList::PassList (sub_82576620); one virtual, the deleting destructor.
struct PassList {
  static constexpr uint32_t kVtable = 0x82069968;

  u32_be vtable;
  uint8_t walk_done;  // Set when the replay's walk of a bucket reaches its end.
  uint8_t unknown_5[3];
  u32_be capacity;  // Entries.
  u32_be bucket_count;
  u32_be used;
  u32_be entries;  // PassEntry[capacity]
  u32_be buckets;  // PassBucket[bucket_count]
  u32_be unknown_28;
  u32_be walk;  // The entry the replay's walk is at.
};
GUEST_SIZE(PassList, 36);
GUEST_OFFSET(PassList, capacity, 8);
GUEST_OFFSET(PassList, entries, 20);
GUEST_OFFSET(PassList, walk, 32);

// What the queue's primitive drawer draws next (commands 5, 6, 13 and 14 set it).
struct DrawerParameters {
  u32_be primitive_type;
  u32_be vertex_shader;  // PrimitiveDrawer::SetShaders' choices.
  u32_be pixel_shader;
  u32_be vertices;
  u32_be vertex_count;
  u32_be indices;
  u32_be index_count;
  u32_be indices_32_bit;
};
GUEST_SIZE(DrawerParameters, 32);

// The queue's primitive drawer (PrimitiveDrawer, model_animation.h): its virtuals.
struct PrimitiveDrawerSlots {
  static constexpr uint32_t kSetUp = 0;        // Init (device)
  static constexpr uint32_t kRelease = 1;      // The declaration and shaders released.
  static constexpr uint32_t kSetShaders = 2;   // (device, vertex shader, pixel shader)
  static constexpr uint32_t kDraw = 3;         // (device, type, vertices, count)
  static constexpr uint32_t kDrawIndexed = 4;  // (device, type, vertices, count, indices, count, format)
};

// Per primitive type: vertices = per_primitive * count + extra (0x82000940).
struct PrimitiveVertexCount {
  u32_be per_primitive;
  u32_be extra;
};
GUEST_SIZE(PrimitiveVertexCount, 8);
constexpr uint32_t kPrimitiveVertexCounts = 0x82000940;

// The vertices `primitives` primitives of the type take.
inline uint32_t VertexCount(uint32_t type, uint32_t primitives) {
  const PrimitiveVertexCount* counts =
      guest::Element<PrimitiveVertexCount>(kPrimitiveVertexCounts, type);
  return counts->per_primitive * primitives + counts->extra;
}

// The graphics library's device: its tables of render and sampler state
// setters, one word per state, indexed by the state's byte offset (filled
// from the table at 0x82628848 when the device is made).
struct GraphicsDeviceSetters {
  uint8_t unknown_0[96];
  u32_be render_state_setters[97];
  u32_be sampler_state_setters[1];
};
GUEST_OFFSET(GraphicsDeviceSetters, render_state_setters, 96);
GUEST_OFFSET(GraphicsDeviceSetters, sampler_state_setters, 484);

// Computed on the guest address: the device may be 0 in a test.
inline uint32_t RenderStateSetter(uint32_t device, uint32_t state) {
  return *guest::At<u32_be>(
      device + uint32_t(offsetof(GraphicsDeviceSetters, render_state_setters)) + state);
}
inline uint32_t SamplerStateSetter(uint32_t device, uint32_t state) {
  return *guest::At<u32_be>(
      device + uint32_t(offsetof(GraphicsDeviceSetters, sampler_state_setters)) + state);
}

// The queue's state block (88 bytes).
struct RenderQueueState {
  u32_be replaying;  // 0 or 1: which pass list is replayed.
  PrimitiveDrawer drawer;
  DrawerParameters drawer_parameters;
  u32_be unknown_44;  // Render's second argument.
  u32_be render_targets[4];
  u32_be depth_stencil;
  u32_be released_allocator;  // A PointerVector of objects freed after the replay.
  u32_be released_first;
  u32_be released_last;
  u32_be released_end;
  f32_be sequence;  // The next chunk's order; up by 0.1 each.
};
GUEST_SIZE(RenderQueueState, 88);
GUEST_OFFSET(RenderQueueState, drawer, 4);
GUEST_OFFSET(RenderQueueState, drawer_parameters, 12);
GUEST_OFFSET(RenderQueueState, render_targets, 48);
GUEST_OFFSET(RenderQueueState, released_allocator, 68);
GUEST_OFFSET(RenderQueueState, sequence, 84);

// RenderQueue::RenderQueue (sub_82576E60).
struct RenderQueue {
  static constexpr uint32_t kVtable = 0x8206996C;

  u32_be vtable;
  u32_be state;      // RenderQueueState
  u32_be passes[2];  // PassList
};
GUEST_SIZE(RenderQueue, 16);

// The queue's virtuals (RenderQueueSlots::kSubmit is kAdd).
struct RenderQueueClassSlots {
  static constexpr uint32_t kInit = 0;
  static constexpr uint32_t kReleaseDrawer = 1;
  static constexpr uint32_t kClearRecording = 2;
  static constexpr uint32_t kAdd = 4;
  static constexpr uint32_t kRender = 5;
  static constexpr uint32_t kFlip = 6;
  static constexpr uint32_t kRecording = 7;
  static constexpr uint32_t kReplaying = 8;
  static constexpr uint32_t kDeletingDestructor = 9;
};

// Chunk kinds (a chunk's halfword at +2).
enum ChunkKind : int32_t {
  kChunkSingles = 0,
  kChunkInline = 1,
  kChunkInlineLinked = 2,
  kChunkOutOfLine = 3,
  kChunkOutOfLineLast = 4,
  kChunkInlineLast = 5,
  kChunkEnd = 6,
};

// Runs a chain of chunks from `chunk` (ChunkChain::Run, sub_82574AA8).
void RenderQueueRunChain(guest::Guest& g, RenderQueue* queue, uint32_t chunk);

// RenderQueue::RenderQueue and ~RenderQueue (sub_82576E60, sub_82576938).
void RenderQueueConstruct(guest::Guest& g, RenderQueue* queue);
void RenderQueueDestruct(guest::Guest& g, RenderQueue* queue);
// PrimitiveDecl::Init (sub_825770D8): the primitive vertex declaration made.
void PrimitiveDeclInit(guest::Guest& g);

// The single commands' 15 (sub_82575148, the helper object's draw): the
// drawer's draw of its vertices. Returns 0, the slots used after it. Called
// from src/renderer/replay_hooks.cpp's wrapper.
uint32_t DrawerDrawVertices(guest::Guest& g);

}  // namespace game
