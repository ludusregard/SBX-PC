// The render command handlers (the table at 0x8264EB40), wrapped to pass
// each command to the renderer. The handlers themselves are
// game/render_commands.cpp's (--native_device; the recompiled ones with it off).

#include "guest.h"
#include "hooks/native_calls.h"
#include "renderer/device.h"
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
#define REPLAY_COUNTED_HANDLER(address, id, name)                                       \
  extern "C" REX_FUNC(sub_##address) {                                              \
    REX_FUNC_PROLOGUE();                                                            \
    uint32_t payload = ctx.r3.u32, arg1 = ctx.r4.u32, arg2 = ctx.r5.u32;           \
    renderer::Renderer_OnCommand(base, id, payload, arg1, arg2);                      \
    uint32_t outer_command = renderer::g_current_command;                             \
    renderer::g_current_command = id;                                                 \
    renderer::g_command_serial++;                                                     \
    hooks::NativeDevice_##name(ctx, base);                                          \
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
extern "C" REX_FUNC(sub_822AB028) {
  REX_FUNC_PROLOGUE();
  uint32_t object = ctx.r3.u32, microcode = ctx.r4.u32, declaration = ctx.r5.u32;
  bool copy = microcode != guest::LoadU32(base, object + 48);
  renderer::g_vertex_shader_patches++;
  renderer::g_last_patch[0] = object;
  renderer::g_last_patch[1] = declaration;
  renderer::g_last_patch[2] = declaration ? guest::LoadU32(base, declaration + 48) : 0;
  hooks::NativeDeviceDraws_PatchVertexShader(ctx, base);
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

extern "C" REX_FUNC(sub_825A31A0) {
  REX_FUNC_PROLOGUE();
  uint32_t type = ctx.r4.u32, count = ctx.r5.u32, stride = ctx.r6.u32;
  uint32_t caller = uint32_t(ctx.lr);
  hooks::NativeDeviceDraws_BeginVertices(ctx, base);
  g_pending_inline = {ctx.r3.u32 != 0, type, count, stride, ctx.r3.u32, caller};
}

extern "C" REX_FUNC(sub_825A3AE0) {
  REX_FUNC_PROLOGUE();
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
  hooks::NativeDeviceDraws_EndVertices(ctx, base);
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
extern "C" REX_FUNC(sub_82575148) {
  REX_FUNC_PROLOGUE();
  uint32_t outer_command = renderer::g_current_command;
  renderer::g_current_command = 15;
  hooks::NativeRenderQueue_DrawerDrawVertices(ctx, base);
  renderer::g_current_command = outer_command;
}

// The frame's end: sub_82573538(video output) resolves render target 0 into
// one of two front buffer textures (video output + 4 * (68 + *(+268))),
// outside command 25. The intro movie (hooks/intro_movie.cpp) is drawn
// over render target 0 first.
extern "C" REX_FUNC(sub_82573538) {
  REX_FUNC_PROLOGUE();
  uint32_t video_output = ctx.r3.u32;
  uint32_t front_buffer =
      guest::LoadU32(base, video_output + 4 * (68 + guest::LoadU32(base, video_output + 268)));
  uint32_t device = guest::LoadU32(base, video_output + 140);
  hooks::IntroMovie_Draw(base, device);
  renderer::Renderer_FrontBufferResolve(base, device, front_buffer);
  hooks::NativePlatformObjects_ResolveFrontBuffer(ctx, base);
  renderer::device::EndFrame();
}

// Logged when called outside the commands known to make them (17, 27).
#define LOG_OUTSIDE_WRAPPER(address, what, expected, native)                          \
  extern "C" REX_FUNC(sub_##address) {                                                \
    REX_FUNC_PROLOGUE();                                                              \
    if (renderer::g_current_command != (expected)) {                                    \
      LogOutside(what, 0x##address, uint32_t(ctx.lr), renderer::g_current_command);     \
    }                                                                                 \
    hooks::native(ctx, base);                                                         \
  }
LOG_OUTSIDE_WRAPPER(825A3B00, "DrawVertices", 17, NativeDeviceDraws_DrawVertices)
LOG_OUTSIDE_WRAPPER(825A35F0, "BeginIndexedVertices", 27, NativeDeviceDraws_BeginIndexedVertices)

// DrawIndexedVertices: the device's (draw_hooks.cpp); with the flag off, in
// exclusive mode without its packets (see draw_packets.cpp).
extern "C" REX_FUNC(sub_825A3ED0) {
  REX_FUNC_PROLOGUE();
  if (renderer::g_current_command != 18) {
    LogOutside("DrawIndexedVertices", 0x825A3ED0, uint32_t(ctx.lr), renderer::g_current_command);
  }
  hooks::NativeDeviceDraws_DrawIndexedVertices(ctx, base);
}

// The library's Resolve (r3 device, r4 flags, r5 source rect, r6
// destination texture, r7 destination point, r8 level, r9 slice, r10 clear
// color as 4 floats, f1 clear Z). Command 25's are handled from its items;
// command 33 (EndTiling) makes one per tile (count at device +12772),
// passed on here.
extern "C" REX_FUNC(sub_822AC858) {
  REX_FUNC_PROLOGUE();
  static uint32_t serial = 0, tile = 0;
  uint32_t command = renderer::g_current_command;
  if (command == 33) {
    if (serial != renderer::g_command_serial) {
      serial = renderer::g_command_serial;
      tile = 0;
    }
    uint32_t device = ctx.r3.u32;
    renderer::Renderer_TiledResolve(base, device, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
                                  ctx.r10.u32, float(ctx.f1.f64), tile++,
                                  guest::LoadU32(base, device + 12772) /* tile count */);
  } else if (command != 25) {
    LogOutside("Resolve", 0x822AC858, uint32_t(ctx.lr), command);
  }
  hooks::NativeDeviceResolves_Resolve(ctx, base);
}
