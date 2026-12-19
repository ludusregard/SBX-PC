// The replayed render commands (--native_device): the handlers of the
// command table at 0x8264EB40, which the render queue's chain walker runs for
// each command of a replayed chunk. Each gets the command's items, their
// count and a second argument, and returns how many 16-byte slots the items
// took. They set the graphics device's state through renderer::device's
// calls (device_calls.h: the device answers them, or with --device_compare
// the library does and the device compares its state at each draw) and draw
// through the graphics library as the game does.
//
// renderer/replay_hooks.cpp wraps each handler (the renderer's command
// hooks) and calls these. Default off until frames are compared.

#include "game/model.h"
#include "game/render_queue.h"
#include "hooks/native_calls.h"
#include "renderer/device.h"
#include "renderer/device_calls.h"
#include "renderer/device_object.h"

#include "base/settings.h"

#include <cstddef>
#include <cstdint>

SBX_SETTING_BOOL(native_device, false, "Overrides", "Renderer",
                 "Render commands: the replay's handlers through SBX's device API.");

namespace game {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;
using guest::i16_be;
using guest::StackFrame;
using guest::u16_be;
namespace device = renderer::device;
namespace calls = renderer::device::calls;

bool On() { return SBX_GET(native_device); }

// The graphics device the replay draws with.
constexpr uint32_t kDevice = 0x8296E1F0;
// What command 34 saves and 35 puts back (SavedTargets).
constexpr uint32_t kSavedTargets = 0x8296E1C0;
// The objects the replay frees afterwards (a PointerVector).
constexpr uint32_t kReleased = 0x8296E1EC;
// The render queue's drawer, its parameters and its render targets.
constexpr uint32_t kDrawer = 0x82973018;
constexpr uint32_t kDrawerParameters = 0x8297301C;
constexpr uint32_t kRenderTargets = 0x82973020;
// "unknown constant type" (a debug print).
constexpr uint32_t kConstantTypeWarning = 0x82069944;
constexpr float kByteToUnit = 1.0f / 255.0f;  // 0x820021C0

uint32_t Device() { return *At<u32_be>(kDevice); }

using GuestViewport = renderer::device::DeviceViewport;
using GuestRect = renderer::device::DeviceRect;

// Command 34's save: the viewport, render targets 0-3 and the depth surface.
struct SavedTargets {
  GuestViewport viewport;
  u32_be render_targets[4];
  u32_be depth_stencil;
};
GUEST_SIZE(SavedTargets, 44);

// --- Items: one per command slot unless noted ---

struct StateItem {
  u32_be state;
  u32_be value;
  uint8_t unknown_8[8];
};
GUEST_SIZE(StateItem, 16);

// [index, object]: blend controls, textures, render targets.
struct IndexedItem {
  u32_be index;
  u32_be object;
  uint8_t unknown_8[8];
};
GUEST_SIZE(IndexedItem, 16);

// [object]: shaders, declarations, index buffers, depth surfaces, releases.
struct ObjectItem {
  u32_be object;
  uint8_t unknown_4[12];
};
GUEST_SIZE(ObjectItem, 16);

struct DrawerShadersItem {
  u32_be primitive_type;
  u32_be vertex_shader;
  u32_be pixel_shader;
  uint8_t unknown_12[4];
};
GUEST_SIZE(DrawerShadersItem, 16);

struct DrawItem {
  u32_be type;
  u32_be start;
  u32_be primitives;
  uint8_t unknown_12[4];
};
GUEST_SIZE(DrawItem, 16);

// 12 bytes an item.
struct IndexedDrawItem {
  u32_be type;
  u32_be starts;  // The base vertex in the high half, the start index in the low.
  u32_be primitives;
};
GUEST_SIZE(IndexedDrawItem, 12);

struct ReleasedObjectItem {
  uint8_t unknown_0[4];
  u32_be object;
  u32_be kind;
  uint8_t unknown_12[4];
};
GUEST_SIZE(ReleasedObjectItem, 16);

// 32 bytes an item.
struct InlineIndexedDrawItem {
  u32_be type;
  u32_be min_index;
  u32_be vertex_count;
  u32_be index_count;
  u32_be index_format;  // 1: 16-bit indices.
  u32_be stride;
  u32_be indices;
  u32_be vertices;
};
GUEST_SIZE(InlineIndexedDrawItem, 32);

struct CallbackItem {
  uint8_t unknown_0[4];
  u32_be object;
  uint8_t unknown_8[8];
};
GUEST_SIZE(CallbackItem, 16);

struct ViewportItem {
  u16_be x;
  u16_be y;
  u16_be width;
  u16_be height;
  guest::f32_be min_z;
  guest::f32_be max_z;
};
GUEST_SIZE(ViewportItem, 16);

// 8 bytes an item.
struct ScissorItem {
  i16_be left;
  i16_be top;
  i16_be right;
  i16_be bottom;
};
GUEST_SIZE(ScissorItem, 8);

struct TilingItem {
  u32_be flags;
  u32_be count;
  u32_be rects;
  uint8_t unknown_12[4];
};
GUEST_SIZE(TilingItem, 16);

struct EndTilingItem {
  u32_be flags;
  u32_be destination;
  uint8_t unknown_8[8];
};
GUEST_SIZE(EndTilingItem, 16);

// Slots a command's items take: their bytes rounded up to 16.
uint32_t Slots(uint32_t bytes) { return (bytes + 15) >> 4; }

// --- States and resources ---

// 1: render states, through the device's setter for each.
uint32_t SetRenderStates(Guest& g, const StateItem* items, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    const uint32_t state = items[i].state;
    const uint32_t value = items[i].value;
    calls::SetRenderState(g, Device(), state, value);
  }
  return count;
}

// 2: sampler states.
uint32_t SetSamplerStates(Guest& g, const SamplerStateItem* items, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    calls::SetSamplerState(g, Device(), items[i].sampler, items[i].state, items[i].value);
  }
  return count;
}

// 3: blend controls [render target, value].
uint32_t SetBlendControls(Guest& g, const IndexedItem* items, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    calls::SetBlendControl(g, Device(), items[i].index, items[i].object);
  }
  return count;
}

// 4: textures [sampler, texture].
uint32_t SetTextures(Guest& g, const IndexedItem* items, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    calls::SetTexture(g, Device(), items[i].index, items[i].object);
  }
  return count;
}

// 7: shader constants, the items their data. `packed`: the stage (0
// vertex, 1 pixel) in the top byte, the kind next (0 integer, 1 float, 2
// boolean, 3 not used), then the first register. Returns 0 for another stage.
uint32_t SetShaderConstants(Guest& g, uint32_t data, uint32_t count, uint32_t packed) {
  const int32_t stage = int32_t(packed) >> 24;
  if (stage != 0 && stage != 1) {
    return 0;
  }
  const uint32_t kind = uint32_t(int32_t(packed << 8) >> 24);
  const uint32_t first = (packed >> 8) & 0xFF;
  const device::Stage device_stage = stage == 0 ? device::Stage::kVertex : device::Stage::kPixel;
  switch (kind) {
    case 0:
      calls::SetIntConstants(g, Device(), device_stage, first, data, count);
      break;
    case 1:
      calls::SetFloatConstants(g, Device(), device_stage, first, data, count);
      break;
    case 2:
      calls::SetBoolConstants(g, Device(), device_stage, first, data, count);
      break;
    case 3:
      g.Call(sub_82293CB8, kConstantTypeWarning, count, packed);  // A debug print
      break;
    default:
      break;
  }
  return count;
}

// 8: vertex shaders.
uint32_t SetVertexShaders(Guest& g, const ObjectItem* items, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    calls::SetVertexShader(g, Device(), items[i].object);
  }
  return count;
}

// 9: pixel shaders.
uint32_t SetPixelShaders(Guest& g, const ObjectItem* items, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    calls::SetPixelShader(g, Device(), items[i].object);
  }
  return count;
}

// 10: vertex declarations.
uint32_t SetVertexDeclarations(Guest& g, const ObjectItem* items, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    calls::SetVertexDeclaration(g, Device(), items[i].object);
  }
  return count;
}

// 11: stream sources [stream, buffer, offset, stride].
uint32_t SetStreamSources(Guest& g, const StreamItem* items, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    const StreamItem& item = items[i];
    calls::SetStreamSource(g, Device(), item.stream, item.buffer, item.offset, item.stride);
  }
  return count;
}

// 12: index buffers.
uint32_t SetIndexBuffers(Guest& g, const ObjectItem* items, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    calls::SetIndices(g, Device(), items[i].object);
  }
  return count;
}

// 20: each resource released (none for 0).
uint32_t ReleaseResources(Guest& g, const ObjectItem* items, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    if (items[i].object != 0) {
      g.Call(sub_822A3DB8, uint32_t(items[i].object));  // Resource::Release
    }
  }
  return count;
}

// 22: each object asked whether it's still in use (slot 2); one no longer in
// use of kind 1 is told (slot 1), goes on the release list and is told again (slot 3).
uint32_t ReleaseObjects(Guest& g, ReleasedObjectItem* items, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    ReleasedObjectItem& item = items[i];
    const uint32_t busy = g.CallVirtual(At<void>(item.object), 2) & 0xFF;
    if (busy == 0 && item.kind == 1) {
      g.CallVirtual(At<void>(item.object), 1);
      PointersPushBack(g, At<PointerVector>(*At<u32_be>(kReleased)), item.object);
      g.CallVirtual(At<void>(item.object), 3);
    }
  }
  return count;
}

// --- Render targets, viewport, scissor ---

// 23: render targets [index, surface].
uint32_t SetRenderTargets(Guest& g, const IndexedItem* items, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    calls::SetRenderTarget(g, Device(), items[i].index, items[i].object);
  }
  return count;
}

// 24: depth stencil surfaces.
uint32_t SetDepthStencils(Guest& g, const ObjectItem* items, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    calls::SetDepthStencil(g, Device(), items[i].object);
  }
  return count;
}

void SetRenderTarget(Guest& g, uint32_t index, uint32_t surface) {
  calls::SetRenderTarget(g, Device(), index, surface);
}

void SetDepthStencil(Guest& g, uint32_t surface) {
  calls::SetDepthStencil(g, Device(), surface);
}

// 29: render targets 0-3 (bits 0-3) and the depth surface (bit 7) put back
// from the queue's saved set, a mask an item (4 bytes each).
uint32_t RestoreTargets(Guest& g, const u32_be* masks, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    for (uint32_t target = 0; target < 4; target++) {
      if (masks[i] & (1u << target)) {
        SetRenderTarget(g, target, At<u32_be>(*At<u32_be>(kRenderTargets))[target]);
      }
    }
    if (masks[i] & 0x80) {
      SetDepthStencil(g, At<u32_be>(*At<u32_be>(kRenderTargets))[4]);
    }
  }
  return count;
}

// 30: the viewport, passed to the library from the original's frame.
uint32_t SetViewports(Guest& g, const ViewportItem* items, uint32_t count) {
  StackFrame frame(g.ctx, 144);
  GuestViewport* viewport = At<GuestViewport>(frame.Local(80));
  for (uint32_t i = 0; i < count; i++) {
    viewport->x = uint32_t(items[i].x);
    viewport->y = uint32_t(items[i].y);
    viewport->width = uint32_t(items[i].width);
    viewport->height = uint32_t(items[i].height);
    viewport->min_z = float(items[i].min_z);
    viewport->max_z = float(items[i].max_z);
    calls::SetViewport(g, Device(), AddressOf(viewport));
  }
  return count;
}

// 31: scissor rectangles (8 bytes each): the scissor on, then the rectangle.
uint32_t SetScissorRects(Guest& g, const ScissorItem* items, uint32_t count) {
  StackFrame frame(g.ctx, 144);
  GuestRect* rect = At<GuestRect>(frame.Local(80));
  for (uint32_t i = 0; i < count; i++) {
    rect->left = int32_t(items[i].left);
    rect->top = int32_t(items[i].top);
    rect->right = int32_t(items[i].right);
    rect->bottom = int32_t(items[i].bottom);
    calls::SetScissorEnable(g, Device(), 1);
    calls::SetScissorRect(g, Device(), AddressOf(rect));
  }
  return count;
}

// 34: the viewport, render targets and depth surface saved (each target
// referenced again by the library's getters). Returns the count.
uint32_t SaveTargets(Guest& g, uint32_t count) {
  SavedTargets* saved = At<SavedTargets>(kSavedTargets);
  calls::GetViewport(g, Device(), AddressOf(&saved->viewport));
  for (uint32_t i = 0; i < 4; i++) {
    saved->render_targets[i] = calls::GetRenderTarget(g, Device(), i);
  }
  saved->depth_stencil = calls::GetDepthStencil(g, Device());
  return count;
}

// 35: what 34 saved put back.
uint32_t RestoreSaved(Guest& g, uint32_t count) {
  SavedTargets* saved = At<SavedTargets>(kSavedTargets);
  for (uint32_t i = 0; i < 4; i++) {
    SetRenderTarget(g, i, saved->render_targets[i]);
  }
  SetDepthStencil(g, saved->depth_stencil);
  calls::SetViewport(g, Device(), AddressOf(&saved->viewport));
  return count;
}

// --- Resolve, clear, tiling ---

// 25: EDRAM resolved into textures. The clear color (bytes to 0-1), the
// last two arguments and their place on the stack are the original's frame's.
uint32_t Resolve(Guest& g, ResolveItem* items, uint32_t count) {
  StackFrame frame(g.ctx, 224);
  guest::f32_be* color = At<guest::f32_be>(frame.Local(144));
  for (uint32_t i = 0; i < count; i++) {
    ResolveItem& item = items[i];
    for (uint32_t c = 0; c < 4; c++) {
      color[c] = float(item.clear_color[c]) * kByteToUnit;
    }
    const uint32_t flags = item.flags;
    *At<u32_be>(frame.Local(100)) = (flags & 16) != 0 ? AddressOf(&item.color_format) : 0;
    *At<u32_be>(frame.Local(92)) = uint32_t(item.unknown_52);
    g.ctx.f1.f64 = double(float(item.clear_z));
    g.Call(sub_822AC858, Device(), uint32_t(item.resolve_flags),
           (flags & 1) != 0 ? AddressOf(&item.source_rect) : 0u,
           (flags & 2) != 0 ? uint32_t(item.texture) : 0u,
           (flags & 4) != 0 ? AddressOf(item.point) : 0u, uint32_t(item.level),
           uint32_t(item.slice), (flags & 8) != 0 ? AddressOf(color) : 0u);  // Device::Resolve
  }
  return Slots(count * uint32_t(sizeof(ResolveItem)));
}

// 26: clears (flags, color, Z, stencil; the rectangles when given).
uint32_t Clear(Guest& g, ClearItem* items, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    ClearItem& item = items[i];
    const uint32_t rects = item.rect_count != 0 ? AddressOf(item.rects) : 0u;
    // Z in f1 (its slot, r8, isn't set), the stencil in r9, r10 0.
    g.ctx.f1.f64 = double(float(item.z));
    g.ctx.r9.u64 = uint32_t(item.stencil);
    g.ctx.r10.u64 = 0;
    g.Call(sub_8229DB38, Device(), uint32_t(item.rect_count), rects, uint32_t(item.flags),
           uint32_t(item.color));  // Device::Clear
  }
  return Slots(count * uint32_t(sizeof(ClearItem)));
}

// 32: predicated tiling begun (the same item each time), cleared to 0.
uint32_t BeginTiling(Guest& g, const TilingItem* item, uint32_t count) {
  StackFrame frame(g.ctx, 144);
  guest::f32_be* color = At<guest::f32_be>(frame.Local(80));
  for (uint32_t c = 0; c < 4; c++) {
    color[c] = 0.0f;  // 0x82000A24
  }
  for (uint32_t i = 0; i < count; i++) {
    // Z in f1 (its slot, r8, isn't set), the stencil in r9.
    g.ctx.f1.f64 = 0.0;
    g.ctx.r9.u64 = 0;
    g.Call(sub_825A4460, Device(), uint32_t(item->flags), uint32_t(item->count),
           uint32_t(item->rects), color);  // Device::BeginTiling
    device::BeginTiling();
  }
  return count;
}

// 33: tiling ended (the same item each time): each tile resolved into the destination.
uint32_t EndTiling(Guest& g, const EndTilingItem* item, uint32_t count) {
  StackFrame frame(g.ctx, 144);
  guest::f32_be* color = At<guest::f32_be>(frame.Local(80));
  for (uint32_t c = 0; c < 4; c++) {
    color[c] = 0.0f;  // 0x82000A24
  }
  for (uint32_t i = 0; i < count; i++) {
    // Z in f1 (its slot, r8, isn't set), then r9 and r10.
    g.ctx.f1.f64 = 0.0;
    g.ctx.r9.u64 = 0;
    g.ctx.r10.u64 = 0;
    g.Call(sub_825A47F0, Device(), uint32_t(item->flags), 0u, uint32_t(item->destination),
           color);  // Device::EndTiling
    device::EndTiling();
  }
  return count;
}

// --- Draws ---

// 17: DrawVertices.
uint32_t DrawVertices(Guest& g, const DrawItem* items, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    const uint32_t type = items[i].type;
    g.Call(sub_825A3B00, Device(), type, uint32_t(items[i].start),
           VertexCount(type, items[i].primitives));  // Device::DrawVertices
    device::Draw(g.base, device::DrawKind::kVertices, 17);
  }
  return count;
}

// 18: DrawIndexedVertices.
uint32_t DrawIndexedVertices(Guest& g, const IndexedDrawItem* items, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    const uint32_t type = items[i].type;
    const uint32_t starts = items[i].starts;
    g.Call(sub_825A3ED0, Device(), type, int32_t(starts) >> 16, starts & 0xFFFF,
           VertexCount(type, items[i].primitives));  // Device::DrawIndexedVertices
    device::Draw(g.base, device::DrawKind::kIndexed, 18);
  }
  return count;
}

// 19: DrawPrimitiveUP: BeginVertices gives where the vertices go.
uint32_t DrawPrimitivesUp(Guest& g, const InlineDrawItem* items, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    const InlineDrawItem& item = items[i];
    const uint32_t to = g.Call(sub_825A31A0, Device(), uint32_t(item.type), uint32_t(item.count),
                               uint32_t(item.stride));  // Device::BeginVertices
    if (to != 0) {
      g.Call(sub_8258CB90, to, uint32_t(item.vertices),
             uint32_t(item.stride) * uint32_t(item.count));  // memcpy (wrapped)
      g.Call(sub_825A3AE0, Device());  // Device::EndVertices
      device::Draw(g.base, device::DrawKind::kInlineVertices, 19);
    }
  }
  return count;
}

// 27: DrawIndexedPrimitiveUP: BeginIndexedVertices gives (in the original's
// frame) where the indices and vertices go.
uint32_t DrawIndexedPrimitivesUp(Guest& g, const InlineIndexedDrawItem* items, uint32_t count) {
  StackFrame frame(g.ctx, 160);
  const uint32_t index_to = frame.Local(96);
  const uint32_t vertex_to = frame.Local(100);
  for (uint32_t i = 0; i < count; i++) {
    const InlineIndexedDrawItem& item = items[i];
    *At<u32_be>(index_to) = 0;
    *At<u32_be>(vertex_to) = 0;
    *At<u32_be>(frame.Local(84)) = vertex_to;  // The ninth argument, on the stack.
    const uint32_t failed =
        g.Call(sub_825A35F0, Device(), uint32_t(item.type), uint32_t(item.min_index),
               uint32_t(item.vertex_count), uint32_t(item.index_count), uint32_t(item.index_format),
               uint32_t(item.stride), index_to);  // Device::BeginIndexedVertices
    if (failed == 0) {
      const uint32_t index_size = item.index_format == 1 ? 2 : 4;
      g.Call(sub_8258CB90, uint32_t(*At<u32_be>(index_to)), uint32_t(item.indices),
             item.index_count * index_size);  // memcpy (wrapped)
      g.Call(sub_8258CB90, uint32_t(*At<u32_be>(vertex_to)), uint32_t(item.vertices),
             item.stride * item.vertex_count);
      g.Call(sub_825A3AE0, Device());  // Device::EndVertices
      device::Draw(g.base, device::DrawKind::kInlineIndexed, 27);
    }
  }
  return Slots(count * uint32_t(sizeof(InlineIndexedDrawItem)));
}

// --- The render queue's primitive drawer ---

DrawerParameters* Parameters() { return At<DrawerParameters>(*At<u32_be>(kDrawerParameters)); }
void* Drawer() { return At<void>(*At<u32_be>(kDrawer)); }

// 5: the drawer's vertices (24 bytes each) are the items.
uint32_t SetDrawerVertices(uint32_t vertices, uint32_t count) {
  DrawerParameters* parameters = Parameters();
  parameters->vertices = vertices;
  parameters->vertex_count = count;
  return Slots(count * 24);
}

// 6: the drawer's indices (32-bit with `wide` set) are the items.
uint32_t SetDrawerIndices(uint32_t indices, uint32_t count, uint32_t wide) {
  DrawerParameters* parameters = Parameters();
  parameters->indices = indices;
  parameters->index_count = count;
  parameters->indices_32_bit = wide;
  return Slots(count * (wide != 0 ? 4 : 2));
}

// 13 and 14: the drawer's primitive type and shaders, then its SetShaders.
uint32_t SetUpDrawer(Guest& g, const DrawerShadersItem* items, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    DrawerParameters* parameters = Parameters();
    parameters->vertex_shader = uint32_t(items[i].vertex_shader);
    parameters->pixel_shader = uint32_t(items[i].pixel_shader);
    parameters->primitive_type = uint32_t(items[i].primitive_type);
    g.CallVirtual(Drawer(), PrimitiveDrawerSlots::kSetShaders, Device(),
                  uint32_t(items[i].vertex_shader), uint32_t(items[i].pixel_shader));
  }
  return count;
}

// 15: the drawer's draw, once per count, with the render state toggle off
// unless vertex shader 1 is chosen; on again afterwards.
uint32_t DrawerDraw(Guest& g, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    if (Parameters()->vertex_count == 0) {
      continue;
    }
    calls::ViewportEnable(g, Device());  // the toggle's state (not used)
    const uint32_t viewport = Parameters()->vertex_shader == 1 ? 0u : 1u;
    calls::SetRenderState(g, Device(), device::render_state::kViewportEnable, viewport);
    const DrawerParameters* parameters = Parameters();
    g.CallVirtual(Drawer(), PrimitiveDrawerSlots::kDraw, Device(), uint32_t(parameters->primitive_type),
                  uint32_t(parameters->vertices), uint32_t(parameters->vertex_count));
    calls::SetRenderState(g, Device(), device::render_state::kViewportEnable, 1);
    device::Draw(g.base, device::DrawKind::kInlineVertices, 15);
  }
  return count;
}

// 16: the drawer's indexed draw, once per count; the toggle put back.
uint32_t DrawerDrawIndexed(Guest& g, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    if (Parameters()->vertex_count == 0) {
      continue;
    }
    const uint32_t saved = calls::ViewportEnable(g, Device());  // the toggle's state
    const uint32_t viewport = Parameters()->vertex_shader == 1 ? 0u : 1u;
    calls::SetRenderState(g, Device(), device::render_state::kViewportEnable, viewport);
    const DrawerParameters* parameters = Parameters();
    g.CallVirtual(Drawer(), PrimitiveDrawerSlots::kDrawIndexed, Device(),
                  uint32_t(parameters->primitive_type), uint32_t(parameters->vertices),
                  uint32_t(parameters->vertex_count), uint32_t(parameters->indices),
                  uint32_t(parameters->index_count), uint32_t(parameters->indices_32_bit));
    calls::SetRenderState(g, Device(), device::render_state::kViewportEnable, saved);
    device::Draw(g.base, device::DrawKind::kInlineIndexed, 16);
  }
  return count;
}

// 28: callbacks: each object's virtual 0 with the device (the boot movies' frame).
uint32_t RunCallbacks(Guest& g, const CallbackItem* items, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    g.CallVirtual(At<void>(items[i].object), 0, Device());
    device::ForgetAll();  // a callback sets what it likes
  }
  return count;
}

}  // namespace
}  // namespace game

using namespace game;

// Each handler: r3 the items, r4 their count, r5 the second argument; r3
// back the slots used. With the flag off the recompiled handler runs.
#define SBX_RENDER_COMMAND(address, name, call)                \
  void hooks::NativeDevice_##name(PPCContext& ctx, uint8_t* base) { \
    if (!On()) {                                                \
      __imp__sub_##address(ctx, base);                          \
      return;                                                   \
    }                                                           \
    Guest g(ctx, base);                                         \
    const uint32_t items = ctx.r3.u32;                          \
    const uint32_t count = ctx.r4.u32;                          \
    const uint32_t argument = ctx.r5.u32;                       \
    (void)items;                                                \
    (void)argument;                                             \
    ctx.r3.u64 = (call);                                        \
  }

SBX_RENDER_COMMAND(82575740, SetRenderStates, SetRenderStates(g, At<StateItem>(items), count))
SBX_RENDER_COMMAND(825757A0, SetSamplerStates, SetSamplerStates(g, At<SamplerStateItem>(items), count))
SBX_RENDER_COMMAND(82575800, SetBlendControls, SetBlendControls(g, At<IndexedItem>(items), count))
SBX_RENDER_COMMAND(82575850, SetTextures, SetTextures(g, At<IndexedItem>(items), count))
SBX_RENDER_COMMAND(82574608, SetDrawerVertices, SetDrawerVertices(items, count))
SBX_RENDER_COMMAND(82574630, SetDrawerIndices, SetDrawerIndices(items, count, argument))
SBX_RENDER_COMMAND(825758A0, SetShaderConstants, SetShaderConstants(g, items, count, argument))
SBX_RENDER_COMMAND(82575A58, SetVertexShaders, SetVertexShaders(g, At<ObjectItem>(items), count))
SBX_RENDER_COMMAND(82575AA8, SetPixelShaders, SetPixelShaders(g, At<ObjectItem>(items), count))
SBX_RENDER_COMMAND(82575AF8, SetVertexDeclarations, SetVertexDeclarations(g, At<ObjectItem>(items), count))
SBX_RENDER_COMMAND(82575B48, SetStreamSources, SetStreamSources(g, At<StreamItem>(items), count))
SBX_RENDER_COMMAND(82575BA0, SetIndexBuffers, SetIndexBuffers(g, At<ObjectItem>(items), count))
SBX_RENDER_COMMAND(82574668, SetUpDrawer, SetUpDrawer(g, At<DrawerShadersItem>(items), count))
SBX_RENDER_COMMAND(82575BF0, DrawerDraw, DrawerDraw(g, count))
SBX_RENDER_COMMAND(82575C98, DrawerDrawIndexed, DrawerDrawIndexed(g, count))
SBX_RENDER_COMMAND(82575D50, DrawVertices, DrawVertices(g, At<DrawItem>(items), count))
SBX_RENDER_COMMAND(82575DC8, DrawIndexedVertices, DrawIndexedVertices(g, At<IndexedDrawItem>(items), count))
SBX_RENDER_COMMAND(82575E48, DrawPrimitivesUp, DrawPrimitivesUp(g, At<InlineDrawItem>(items), count))
SBX_RENDER_COMMAND(82575EC0, ReleaseResources, ReleaseResources(g, At<ObjectItem>(items), count))
SBX_RENDER_COMMAND(825746E0, Skip, Slots(count))
SBX_RENDER_COMMAND(82577018, ReleaseObjects, ReleaseObjects(g, At<ReleasedObjectItem>(items), count))
SBX_RENDER_COMMAND(82575F10, SetRenderTargets, SetRenderTargets(g, At<IndexedItem>(items), count))
SBX_RENDER_COMMAND(82575F60, SetDepthStencils, SetDepthStencils(g, At<ObjectItem>(items), count))
SBX_RENDER_COMMAND(82575FB0, Resolve, Resolve(g, At<ResolveItem>(items), count))
SBX_RENDER_COMMAND(82576108, Clear, Clear(g, At<ClearItem>(items), count))
SBX_RENDER_COMMAND(82576180, DrawIndexedPrimitivesUp,
                   DrawIndexedPrimitivesUp(g, At<InlineIndexedDrawItem>(items), count))
SBX_RENDER_COMMAND(825746F0, RunCallbacks, RunCallbacks(g, At<CallbackItem>(items), count))
SBX_RENDER_COMMAND(82576250, RestoreTargets, RestoreTargets(g, At<u32_be>(items), count))
SBX_RENDER_COMMAND(82576348, SetViewports, SetViewports(g, At<ViewportItem>(items), count))
SBX_RENDER_COMMAND(825763C8, SetScissorRects, SetScissorRects(g, At<ScissorItem>(items), count))
SBX_RENDER_COMMAND(82576450, BeginTiling, BeginTiling(g, At<TilingItem>(items), count))
SBX_RENDER_COMMAND(825764D0, EndTiling, EndTiling(g, At<EndTilingItem>(items), count))
SBX_RENDER_COMMAND(82576550, SaveTargets, SaveTargets(g, count))
SBX_RENDER_COMMAND(825765B8, RestoreSaved, RestoreSaved(g, count))
