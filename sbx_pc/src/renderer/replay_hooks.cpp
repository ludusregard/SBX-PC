// The render command handlers (the table at 0x8264EB40), wrapped to pass
// each command to the renderer. The handlers themselves are
// game/render_commands.cpp's (the recompiled ones with it off).

#include "renderer/replay_hooks.h"

#include "game/render_commands.h"
#include "game/render_queue.h"
#include "game/video_output.h"
#include "guest.h"
#include "renderer/device.h"
#include "renderer/device_draws.h"
#include "renderer/device_resolves.h"
#include "renderer/renderer.h"
#include "renderer/state.h"

#include "base/log.h"
#include "base/settings.h"
#include "hooks/intro_movie.h"

#include <set>
#include <utility>

SBX_SETTING_DECLARE(bool, native_renderer_log_details);  // renderer/renderer.cpp

// Ids 0, 36 and 37 aren't wrapped: they're a two-instruction stub that
// isn't a function of its own.
#define REPLAY_COUNTED_HANDLER(address, id, name)                                     \
  extern "C" GUEST_FUNC(sub_##address) {                                              \
    GUEST_FUNC_PROLOGUE();                                                            \
    uint32_t payload = ctx.r3.u32, arg1 = ctx.r4.u32, arg2 = ctx.r5.u32;              \
    renderer::Renderer_OnCommand(base, id, payload, arg1, arg2);                      \
    uint32_t outer_command = renderer::g_current_command;                             \
    renderer::g_current_command = id;                                                 \
    renderer::g_command_serial++;                                                     \
    guest::Guest g(ctx, base);                                                        \
    ctx.r3.u64 = game::RenderCommand##name(g, payload, arg1, arg2);                   \
    renderer::g_current_command = outer_command;                                      \
    renderer::Renderer_AfterCommand(base, id, payload, arg1, arg2);                   \
  }

// The library's vertex shader patcher, counted so the renderer can tell
// whether a draw's library call patched the microcode.
namespace renderer {
uint32_t g_vertex_shader_patches = 0;
uint32_t g_last_patch[3] = {};
LoadedVertexShader g_loaded_vertex_shader;
uint32_t g_current_command = 0;
uint32_t g_command_serial = 0;
}

// When the GPU may still be using a vertex shader's microcode, the library
// can't patch it in place: sub_822AB600 copies it into the command buffer
// (IM_LOAD_IMMEDIATE) and patches the copy, leaving the object's microcode
// (+48) and the id it's patched for (+24) as they were. The GPU then runs
// the copy until the shader is loaded again, so the patched copy is kept
// for the renderer.
void renderer::PatchVertexShader(guest::Guest& g, uint32_t object, uint32_t microcode,
                                 uint32_t declaration, uint32_t strides) {
  uint8_t* base = g.base;
  bool copy = microcode != guest::LoadU32(base, object + 48);
  renderer::g_vertex_shader_patches++;
  renderer::g_last_patch[0] = object;
  renderer::g_last_patch[1] = declaration;
  renderer::g_last_patch[2] = declaration ? guest::LoadU32(base, declaration + 48) : 0;
  renderer::device::calls::PatchVertexShader(object, microcode, declaration, strides);
  if (copy) {
    renderer::LoadedVertexShader& loaded = renderer::g_loaded_vertex_shader;
    loaded.object = object;
    loaded.declaration_id = declaration ? guest::LoadU32(base, declaration + 48) : 0;
    uint32_t size = guest::LoadU32(base, object + 600);
    loaded.microcode.assign(base + microcode, base + microcode + size);
  } else {
    renderer::g_loaded_vertex_shader.object = 0;  // the object's own, patched in place
  }
}

extern "C" GUEST_FUNC(sub_822AB028) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  renderer::PatchVertexShader(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// Inline vertex draws (DrawPrimitiveUP, command 19; the helper object's,
// command 15): BeginVertices (sub_825A31A0: device, primitive type, vertex
// count, stride) returns where the caller copies the vertices; End
// (sub_825A3AE0) follows the copy, so the renderer draws them then.
namespace {
struct PendingInline {
  bool pending = false;
  uint32_t type, count, stride, data, caller;
} g_pending_inline;
// Library calls that draw or resolve made outside a replayed command (e.g.
// the front buffer resolve), logged once per function and caller.
std::set<std::pair<uint32_t, uint32_t>> g_logged_outside;
void LogOutside(const char* what, uint32_t function, uint32_t caller, uint32_t command) {
  if (!g_logged_outside.insert({function, caller}).second) {
    return;
  }
  SBX_LOG_INFO_IF(native_renderer_log_details,
                  "renderer: {} ({:08X}) called from {:08X} in command {}{}", what, function,
                  caller, command, command ? "" : " (outside the command list)");
}
}  // namespace

uint32_t renderer::BeginVertices(guest::Guest& g, uint32_t device, uint32_t type, uint32_t count,
                                 uint32_t stride, uint32_t caller) {
  const uint32_t room = device::calls::BeginVertices(g, device, type, count, stride);
  g_pending_inline = {room != 0, type, count, stride, room, caller};
  return room;
}

extern "C" GUEST_FUNC(sub_825A31A0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = renderer::BeginVertices(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                       uint32_t(ctx.lr));
}

void renderer::EndVertices(guest::Guest& g, uint32_t device) {
  uint8_t* base = g.base;
  PendingInline draw = g_pending_inline;
  g_pending_inline.pending = false;
  if (draw.pending) {
    uint32_t command = renderer::g_current_command;
    if (command == 15 || command == 19) {
      renderer::Renderer_InlineDraw(base, draw.type, draw.count, draw.stride, draw.data);
    } else {
      LogOutside("an inline vertex draw, not drawn, BeginVertices", 0x825A31A0, draw.caller,
                 command);
    }
  }
  device::calls::EndVertices(g, device);
}

extern "C" GUEST_FUNC(sub_825A3AE0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  renderer::EndVertices(g, ctx.r3.u32);
}

REPLAY_COUNTED_HANDLER(82575740, 1, SetRenderStates)
REPLAY_COUNTED_HANDLER(825757A0, 2, SetSamplerStates)
REPLAY_COUNTED_HANDLER(82575800, 3, SetBlendControls)
REPLAY_COUNTED_HANDLER(82575850, 4, SetTextures)
REPLAY_COUNTED_HANDLER(82574608, 5, SetDrawerVertices)
REPLAY_COUNTED_HANDLER(82574630, 6, SetDrawerIndices)
REPLAY_COUNTED_HANDLER(825758A0, 7, SetShaderConstants)
REPLAY_COUNTED_HANDLER(82575A58, 8, SetVertexShaders)
REPLAY_COUNTED_HANDLER(82575AA8, 9, SetPixelShaders)
REPLAY_COUNTED_HANDLER(82575AF8, 10, SetVertexDeclarations)
REPLAY_COUNTED_HANDLER(82575B48, 11, SetStreamSources)
REPLAY_COUNTED_HANDLER(82575BA0, 12, SetIndexBuffers)
REPLAY_COUNTED_HANDLER(82574668, 13, SetUpDrawer)  // also 14: one handler
REPLAY_COUNTED_HANDLER(82575BF0, 15, DrawerDraw)
REPLAY_COUNTED_HANDLER(82575C98, 16, DrawerDrawIndexed)
REPLAY_COUNTED_HANDLER(82575D50, 17, DrawVertices)
REPLAY_COUNTED_HANDLER(82575DC8, 18, DrawIndexedVertices)
REPLAY_COUNTED_HANDLER(82575E48, 19, DrawPrimitivesUp)
REPLAY_COUNTED_HANDLER(82575EC0, 20, ReleaseResources)
REPLAY_COUNTED_HANDLER(825746E0, 21, Skip)
REPLAY_COUNTED_HANDLER(82577018, 22, ReleaseObjects)
REPLAY_COUNTED_HANDLER(82575F10, 23, SetRenderTargets)
REPLAY_COUNTED_HANDLER(82575F60, 24, SetDepthStencils)
REPLAY_COUNTED_HANDLER(82575FB0, 25, Resolve)
REPLAY_COUNTED_HANDLER(82576108, 26, Clear)
REPLAY_COUNTED_HANDLER(82576180, 27, DrawIndexedPrimitivesUp)
REPLAY_COUNTED_HANDLER(825746F0, 28, RunCallbacks)
REPLAY_COUNTED_HANDLER(82576250, 29, RestoreTargets)
REPLAY_COUNTED_HANDLER(82576348, 30, SetViewports)
REPLAY_COUNTED_HANDLER(825763C8, 31, SetScissorRects)
REPLAY_COUNTED_HANDLER(82576450, 32, BeginTiling)
REPLAY_COUNTED_HANDLER(825764D0, 33, EndTiling)
REPLAY_COUNTED_HANDLER(82576550, 34, SaveTargets)
REPLAY_COUNTED_HANDLER(825765B8, 35, RestoreSaved)


// The chain walker (sub_82574AA8) also has items of single commands, a
// slot each ([id, arguments]), dispatched by sub_82574238 through a second
// table at 0x8264EAA8 with the same ids. In a race only 5, 7, 13 and 15
// come this way (the minimap's player triangle). 15 is marked as command 15
// so the renderer draws its inline vertices; the others reach the device's
// shadow, which the renderer reads anyway.
extern "C" GUEST_FUNC(sub_82575148) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  uint32_t outer_command = renderer::g_current_command;
  renderer::g_current_command = 15;
  ctx.r3.u64 = game::DrawerDrawVertices(g);
  renderer::g_current_command = outer_command;
}

// The frame's end: sub_82573538(video output) resolves render target 0 into
// one of two front buffer textures (video output + 4 * (68 + *(+268))),
// outside command 25. The intro movie (hooks/intro_movie.cpp) is drawn
// over render target 0 first.
void renderer::ResolveFrontBuffer(guest::Guest& g, uint32_t video_output) {
  uint8_t* base = g.base;
  uint32_t front_buffer =
      guest::LoadU32(base, video_output + 4 * (68 + guest::LoadU32(base, video_output + 268)));
  uint32_t device = guest::LoadU32(base, video_output + 140);
  hooks::IntroMovie_Draw(base, device);
  renderer::Renderer_FrontBufferResolve(base, device, front_buffer);
  game::VideoOutputResolveFrontBuffer(g, guest::At<game::DisplaySettings>(video_output));
  renderer::device::EndFrame();
}

extern "C" GUEST_FUNC(sub_82573538) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  renderer::ResolveFrontBuffer(g, ctx.r3.u32);
}

// BeginIndexedVertices, DrawVertices and DrawIndexedVertices are logged when
// called outside the commands known to make them (27, 17, 18).
uint32_t renderer::BeginIndexedVertices(guest::Guest& g, uint32_t device, uint32_t type,
                                        uint32_t min_index, uint32_t vertex_count,
                                        uint32_t index_count, uint32_t index_format,
                                        uint32_t stride, uint32_t index_out, uint32_t vertex_out,
                                        uint32_t caller) {
  if (renderer::g_current_command != 27) {
    LogOutside("BeginIndexedVertices", 0x825A35F0, caller, renderer::g_current_command);
  }
  return device::calls::BeginIndexedVertices(g, device, type, min_index, vertex_count, index_count,
                                             index_format, stride, index_out, vertex_out);
}

// r3 to r10 the first eight arguments; the ninth (where the vertices' room
// goes) on the caller's stack.
extern "C" GUEST_FUNC(sub_825A35F0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = renderer::BeginIndexedVertices(
      g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, ctx.r9.u32,
      ctx.r10.u32, guest::LoadU32(base, ctx.r1.u32 + 84), uint32_t(ctx.lr));
}

void renderer::DrawVertices(guest::Guest& g, uint32_t device, uint32_t type, uint32_t start,
                            uint32_t count, uint32_t caller) {
  if (renderer::g_current_command != 17) {
    LogOutside("DrawVertices", 0x825A3B00, caller, renderer::g_current_command);
  }
  device::calls::DrawVertices(g, device, type, start, count);
}

extern "C" GUEST_FUNC(sub_825A3B00) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  renderer::DrawVertices(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, uint32_t(ctx.lr));
}

// DrawIndexedVertices: the device's (device_draws.cpp); with the flag off, in
// exclusive mode without its packets (see draw_packets.cpp).
void renderer::DrawIndexedVertices(guest::Guest& g, uint32_t device, uint32_t type,
                                   int32_t base_index, uint32_t start, uint32_t count,
                                   uint32_t caller) {
  if (renderer::g_current_command != 18) {
    LogOutside("DrawIndexedVertices", 0x825A3ED0, caller, renderer::g_current_command);
  }
  device::calls::DrawIndexedVertices(g, device, type, base_index, start, count);
}

extern "C" GUEST_FUNC(sub_825A3ED0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  renderer::DrawIndexedVertices(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.s32, ctx.r6.u32, ctx.r7.u32,
                                uint32_t(ctx.lr));
}

// The library's Resolve (r3 device, r4 flags, r5 source rect, r6
// destination texture, r7 destination point, r8 level, r9 slice, r10 clear
// color as 4 floats, f1 clear Z). Command 25's are handled from its items;
// command 33 (EndTiling) makes one per tile (count at device +12772),
// passed on here.
void renderer::Resolve(guest::Guest& g, uint32_t device, uint32_t flags, uint32_t source_rect,
                       uint32_t destination, uint32_t destination_point, uint32_t level,
                       uint32_t slice, uint32_t clear_color, double clear_z, uint32_t caller) {
  uint8_t* base = g.base;
  static uint32_t serial = 0, tile = 0;
  uint32_t command = renderer::g_current_command;
  if (command == 33) {
    if (serial != renderer::g_command_serial) {
      serial = renderer::g_command_serial;
      tile = 0;
    }
    renderer::Renderer_TiledResolve(base, device, flags, source_rect, destination,
                                  destination_point, clear_color, float(clear_z), tile++,
                                  guest::LoadU32(base, device + 12772) /* tile count */);
  } else if (command != 25) {
    LogOutside("Resolve", 0x822AC858, caller, command);
  }
  // The clear stencil and formats are on the caller's stack (+92, +100).
  device::calls::ResolveCall call;
  call.flags = flags;
  call.source_rect = source_rect;
  call.destination = destination;
  call.point = destination_point;
  call.level = level;
  call.slice = slice;
  call.clear_color = clear_color;
  call.clear_z = clear_z;
  call.clear_stencil = guest::LoadU32(base, g.ctx.r1.u32 + 92);
  call.clear_formats = guest::LoadU32(base, g.ctx.r1.u32 + 100);
  device::calls::Resolve(g, device, call);
}

// The clear stencil and parameters stay on the caller's stack, read there.
extern "C" GUEST_FUNC(sub_822AC858) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  renderer::Resolve(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32,
                    ctx.r9.u32, ctx.r10.u32, ctx.f1.f64, uint32_t(ctx.lr));
}
