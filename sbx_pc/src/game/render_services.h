// The game's display and render manager (guest library objects) and their virtuals.

#pragma once

#include "game/guest_types.h"
#include "game/math.h"

#include <cstdint>

namespace game {

using guest::u32_be;

// [kDisplay]'s video output, then its display settings.
constexpr uint32_t kDisplay = 0x8265CD68;
struct DisplaySlots {
  static constexpr uint32_t kVideoOutput = 7;
};
struct VideoOutputSlots {
  static constexpr uint32_t kSettings = 3;  // Its DisplaySettings.
};

// The render manager's scene, its command list and render queue.
constexpr uint32_t kRenderManager = 0x826AA880;
struct RenderManagerSlots {
  static constexpr uint32_t kScene = 8;
};
struct RenderSceneSlots {
  static constexpr uint32_t kCommandList = 1;
  static constexpr uint32_t kRenderQueue = 2;
};
struct RenderQueueSlots {
  static constexpr uint32_t kSubmit = 4;  // A chunk with a sort key.
};

// A GPU buffer (a shader's code, a vertex buffer).
struct GpuBufferSlots {
  static constexpr uint32_t kRelease = 2;
  static constexpr uint32_t kPointer = 3;
};

// The command list's 16-byte slots.
struct CommandSlot {
  u32_be words[4];
};
GUEST_SIZE(CommandSlot, 16);

// A chunk's first slot: its kind (ChunkKind, render_queue.h), then the next chunk or its commands.
// Also a render queue entry's slot (the slots handed to the renderer).
struct CommandChunkHeader {
  static constexpr uint16_t kConstants = 3;  // kChunkOutOfLine
  static constexpr uint16_t kDraw = 4;       // kChunkOutOfLineLast

  guest::u16_be unknown_0;
  guest::u16_be kind;
  u32_be link;   // The next chunk (kind 2) or the commands (kinds 3 and 4).
  u32_be count;  // Kind 0: the single commands' slots (the chunk's less this one).
  u32_be unknown_12;
};
GUEST_SIZE(CommandChunkHeader, 16);

struct Command {
  u32_be command;
  u32_be count;
  u32_be argument;
  uint8_t unknown_12[4];
};
GUEST_SIZE(Command, 16);

// --- The commands' items, from the slot after the command ---

// Command 2's: a sampler state.
struct SamplerStateItem {
  u32_be sampler;
  u32_be state;
  u32_be value;
  uint8_t unknown_12[4];
};
GUEST_SIZE(SamplerStateItem, 16);

// Command 11's: a vertex stream's source.
struct StreamItem {
  u32_be stream;
  u32_be buffer;
  u32_be offset;
  u32_be stride;
};
GUEST_SIZE(StreamItem, 16);

// Command 19's, 12 bytes an item: a draw of vertices from memory.
struct InlineDrawItem {
  u32_be type;  // The primitive type: 4 a triangle list, 6 a strip.
  guest::u16_be count;
  guest::u16_be stride;
  u32_be vertices;
};
GUEST_SIZE(InlineDrawItem, 12);

// A vertex as the primitive drawer takes it (CommandList::AllocateVertices).
struct PrimitiveVertex {
  guest::f32_be x, y, z;
  u32_be color;  // ARGB.
  guest::f32_be u, v;  // Left unwritten for an untextured one.
};
GUEST_SIZE(PrimitiveVertex, 24);

struct CommandRect {
  u32_be left;
  u32_be top;
  u32_be right;
  u32_be bottom;
};
GUEST_SIZE(CommandRect, 16);

// Command 25's, 68 bytes an item (CommandList::AllocateResolve takes 80): a
// resolve of the bound surfaces into a texture.
struct ResolveItem {
  // Which optional arguments are given: bit 0 the source rectangle, 1 the
  // texture, 2 the point, 3 the clear color, 4 the formats.
  u32_be flags;
  u32_be resolve_flags;  // 768, 516, 4 or 0; a target's index from bit 26.
  CommandRect source_rect;
  u32_be texture;  // Resolved into.
  uint8_t point[8];
  u32_be level;
  u32_be slice;  // Or the cube map's face.
  uint8_t clear_color[4];
  guest::f32_be clear_z;
  u32_be unknown_52;
  u32_be color_format;
  u32_be target_index;
  u32_be depth_format;
};
GUEST_OFFSET(ResolveItem, texture, 24);
GUEST_OFFSET(ResolveItem, clear_color, 44);
GUEST_OFFSET(ResolveItem, clear_z, 48);
GUEST_OFFSET(ResolveItem, depth_format, 64);
GUEST_SIZE(ResolveItem, 68);

// Command 26's, 280 bytes an item: a clear of what's bound.
struct ClearItem {
  u32_be unknown_0;
  u32_be rect_count;  // 0: all of it.
  u32_be flags;       // 1, 48 or 49.
  CommandRect rects[16];
  u32_be color;
  guest::f32_be z;
  u32_be stencil;
};
GUEST_OFFSET(ClearItem, color, 268);
GUEST_SIZE(ClearItem, 280);

// Recorder::RecordObject's chunk: the draws sort by the object's
// world_view_projection.position.z.
struct RecordedObject {
  Command header;
  Matrix world_view_projection;
};
GUEST_OFFSET(RecordedObject, world_view_projection, 16);

// The scene's render target: 1024 x 576 surfaces, tile-sized surfaces and a 1280 x 720
// texture ([kSceneTarget]).
struct SceneTarget {
  u32_be color;       // In the depth surface's EDRAM tiles.
  u32_be depth;
  u32_be tile_color;  // In the tile depth surface's tiles.
  u32_be tile_depth;
  u32_be width;
  u32_be height;
  u32_be texture;
  u32_be mode;  // Set by Modes::SetSceneTargetMode.
};
GUEST_SIZE(SceneTarget, 32);
constexpr uint32_t kSceneTarget = 0x8265CD6C;

// Device::CreateSurface's parameters: where in EDRAM it goes.
struct SurfaceParameters {
  u32_be edram_tile;
  guest::i32_be unknown_4;
  u32_be unknown_8;
};
GUEST_SIZE(SurfaceParameters, 12);

}  // namespace game
