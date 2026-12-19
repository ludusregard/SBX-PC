// The graphics library's state entry points (the render and sampler state
// setters of its tables, the blend controls, textures, shaders and
// declarations, streams and indices, shader constants, render targets and the
// depth surface, the viewport and scissor, and their getters), answered by
// renderer::device (device_calls.h) with --native_device; the recompiled
// library with it off. With --device_compare the library's own code answers
// and the device is told the same (it compares its state at each draw). The
// adapters only take the arguments: r3 the device, then the call's own.

#include "renderer/device_calls.h"
#include "renderer/device_object.h"

#include "base/settings.h"

SBX_SETTING_DECLARE(bool, native_device);   // game/render_commands.cpp
SBX_SETTING_DECLARE(bool, device_compare);  // renderer/device.cpp

namespace {

namespace calls = renderer::device::calls;
namespace device = renderer::device;
using renderer::device::Stage;

bool On() { return SBX_GET(native_device); }

}  // namespace

#define SBX_DEVICE_STATE_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                  \
  if (!On()) {                          \
    __imp__##name(ctx, base);           \
    return;                             \
  }                                     \
  guest::Guest g(ctx, base);

// With --device_compare: the library's code, then the device told (`tell`,
// from the arguments taken before the call).
#define SBX_DEVICE_STATE_COMPARE(name, tell) \
  if (SBX_GET(device_compare)) {             \
    __imp__##name(ctx, base);                \
    tell;                                    \
    return;                                  \
  }

// --- Render and sampler states: the setters of the library's tables (0x82628848,
// 0x82628CD8), by state ---

// r4 the value.
#define SBX_RENDER_STATE_ENTRY(state, address)                                     \
  extern "C" REX_FUNC(sub_##address) {                                             \
    SBX_DEVICE_STATE_FALLBACK(sub_##address)                                       \
    const uint32_t value = ctx.r4.u32;                                             \
    SBX_DEVICE_STATE_COMPARE(sub_##address, device::SetRenderState(state, value))  \
    calls::SetRenderState(g, ctx.r3.u32, state, value);                            \
  }
// 0-36 share an empty function and 200 is SetScissorEnable (below).
SBX_RENDER_STATE_ENTRY(40, 8229EEC8)
SBX_RENDER_STATE_ENTRY(44, 8229EF50)
SBX_RENDER_STATE_ENTRY(48, 8229EF18)
SBX_RENDER_STATE_ENTRY(52, 8229E820)
SBX_RENDER_STATE_ENTRY(56, 8229E7E8)
SBX_RENDER_STATE_ENTRY(60, 8229E898)
SBX_RENDER_STATE_ENTRY(64, 8229EC60)
SBX_RENDER_STATE_ENTRY(68, 8229EDA8)
SBX_RENDER_STATE_ENTRY(72, 8229E9C8)
SBX_RENDER_STATE_ENTRY(76, 8229EA60)
SBX_RENDER_STATE_ENTRY(80, 8229E930)
SBX_RENDER_STATE_ENTRY(84, 8229EB70)
SBX_RENDER_STATE_ENTRY(88, 8229EBE8)
SBX_RENDER_STATE_ENTRY(92, 8229EAF8)
SBX_RENDER_STATE_ENTRY(96, 8229E858)
SBX_RENDER_STATE_ENTRY(100, 8229ED00)
SBX_RENDER_STATE_ENTRY(104, 8229ED70)
SBX_RENDER_STATE_ENTRY(108, 8229EF90)
SBX_RENDER_STATE_ENTRY(112, 8229EFE0)
SBX_RENDER_STATE_ENTRY(116, 8229F058)
SBX_RENDER_STATE_ENTRY(120, 8229F098)
SBX_RENDER_STATE_ENTRY(124, 8229F0D8)
SBX_RENDER_STATE_ENTRY(128, 8229F020)
SBX_RENDER_STATE_ENTRY(132, 8229F200)
SBX_RENDER_STATE_ENTRY(136, 8229F228)
SBX_RENDER_STATE_ENTRY(140, 8229F250)
SBX_RENDER_STATE_ENTRY(144, 8229F148)
SBX_RENDER_STATE_ENTRY(148, 8229F188)
SBX_RENDER_STATE_ENTRY(152, 8229F1C8)
SBX_RENDER_STATE_ENTRY(156, 8229F110)
SBX_RENDER_STATE_ENTRY(160, 8229F278)
SBX_RENDER_STATE_ENTRY(164, 8229F2A0)
SBX_RENDER_STATE_ENTRY(168, 8229F2C8)
SBX_RENDER_STATE_ENTRY(172, 8229F2F0)
SBX_RENDER_STATE_ENTRY(176, 8229F600)
SBX_RENDER_STATE_ENTRY(180, 8229F658)
SBX_RENDER_STATE_ENTRY(184, 8229F5F0)
SBX_RENDER_STATE_ENTRY(188, 8229F6A8)
SBX_RENDER_STATE_ENTRY(192, 8229F490)
SBX_RENDER_STATE_ENTRY(196, 8229F4C8)
SBX_RENDER_STATE_ENTRY(204, 8229F330)
SBX_RENDER_STATE_ENTRY(208, 8229F3F0)
SBX_RENDER_STATE_ENTRY(212, 8229F4F0)
SBX_RENDER_STATE_ENTRY(216, 8229F530)
SBX_RENDER_STATE_ENTRY(220, 8229F570)
SBX_RENDER_STATE_ENTRY(224, 8229F5B0)
SBX_RENDER_STATE_ENTRY(228, 8229FA78)
SBX_RENDER_STATE_ENTRY(232, 8229FE10)
SBX_RENDER_STATE_ENTRY(236, 8229FDB0)
SBX_RENDER_STATE_ENTRY(240, 8229FDE0)
SBX_RENDER_STATE_ENTRY(244, 8229F6F8)
SBX_RENDER_STATE_ENTRY(248, 8229F720)
SBX_RENDER_STATE_ENTRY(252, 8229F750)
SBX_RENDER_STATE_ENTRY(256, 8229F780)
SBX_RENDER_STATE_ENTRY(260, 8229F7B0)
SBX_RENDER_STATE_ENTRY(264, 8229F7E0)
SBX_RENDER_STATE_ENTRY(268, 8229F810)
SBX_RENDER_STATE_ENTRY(272, 8229F840)
SBX_RENDER_STATE_ENTRY(276, 8229F868)
SBX_RENDER_STATE_ENTRY(280, 8229F890)
SBX_RENDER_STATE_ENTRY(284, 8229F8C0)
SBX_RENDER_STATE_ENTRY(288, 8229F8F0)
SBX_RENDER_STATE_ENTRY(292, 8229F920)
SBX_RENDER_STATE_ENTRY(296, 8229F950)
SBX_RENDER_STATE_ENTRY(300, 8229F980)
SBX_RENDER_STATE_ENTRY(304, 8229F9B0)
SBX_RENDER_STATE_ENTRY(308, 8229FA98)
SBX_RENDER_STATE_ENTRY(312, 8229FAF0)
SBX_RENDER_STATE_ENTRY(316, 8229FBA0)
SBX_RENDER_STATE_ENTRY(320, 8229FC50)
SBX_RENDER_STATE_ENTRY(324, 8229FD00)
SBX_RENDER_STATE_ENTRY(328, 8229FE40)
SBX_RENDER_STATE_ENTRY(332, 8229FE78)
SBX_RENDER_STATE_ENTRY(336, 8229FEB0)
SBX_RENDER_STATE_ENTRY(340, 8229FED8)
SBX_RENDER_STATE_ENTRY(344, 8229FF10)
SBX_RENDER_STATE_ENTRY(348, 8229FF50)
SBX_RENDER_STATE_ENTRY(352, 8229FF80)
SBX_RENDER_STATE_ENTRY(356, 8229FFB0)
SBX_RENDER_STATE_ENTRY(360, 8229FFE0)
SBX_RENDER_STATE_ENTRY(364, 822A0010)
SBX_RENDER_STATE_ENTRY(368, 822A0048)
SBX_RENDER_STATE_ENTRY(372, 822A0080)
SBX_RENDER_STATE_ENTRY(376, 822A00B8)
SBX_RENDER_STATE_ENTRY(380, 822A00E0)
SBX_RENDER_STATE_ENTRY(384, 822A00F0)

// r4 the sampler, r5 the value.
#define SBX_SAMPLER_STATE_ENTRY(state, address)                                    \
  extern "C" REX_FUNC(sub_##address) {                                             \
    SBX_DEVICE_STATE_FALLBACK(sub_##address)                                       \
    const uint32_t sampler = ctx.r4.u32, value = ctx.r5.u32;                       \
    SBX_DEVICE_STATE_COMPARE(sub_##address,                                        \
                             device::SetSamplerState(base, sampler, state, value)) \
    calls::SetSamplerState(g, ctx.r3.u32, sampler, state, value);                  \
  }
SBX_SAMPLER_STATE_ENTRY(0, 822A0828)
SBX_SAMPLER_STATE_ENTRY(4, 822A0878)
SBX_SAMPLER_STATE_ENTRY(8, 822A08C8)
SBX_SAMPLER_STATE_ENTRY(12, 822A07C0)
SBX_SAMPLER_STATE_ENTRY(16, 822A02A0)
SBX_SAMPLER_STATE_ENTRY(20, 822A0110)
SBX_SAMPLER_STATE_ENTRY(24, 822A0428)
SBX_SAMPLER_STATE_ENTRY(28, 822A0630)
SBX_SAMPLER_STATE_ENTRY(32, 822A06D0)
SBX_SAMPLER_STATE_ENTRY(36, 822A0510)
SBX_SAMPLER_STATE_ENTRY(40, 822A0398)
SBX_SAMPLER_STATE_ENTRY(44, 822A0208)
SBX_SAMPLER_STATE_ENTRY(48, 822A0478)
SBX_SAMPLER_STATE_ENTRY(52, 822A0748)
SBX_SAMPLER_STATE_ENTRY(56, 822A0918)
SBX_SAMPLER_STATE_ENTRY(60, 822A0588)
SBX_SAMPLER_STATE_ENTRY(64, 822A0968)
SBX_SAMPLER_STATE_ENTRY(68, 822A09B8)
SBX_SAMPLER_STATE_ENTRY(72, 822A0A08)
SBX_SAMPLER_STATE_ENTRY(76, 822A0A58)

// Render state 308's getter (the primitive drawer's toggle).
extern "C" REX_FUNC(sub_8229FAE0) {
  SBX_DEVICE_STATE_FALLBACK(sub_8229FAE0)
  SBX_DEVICE_STATE_COMPARE(sub_8229FAE0, )
  ctx.r3.u64 = calls::ViewportEnable(g, ctx.r3.u32);
}

// --- The device's state calls ---

// SetScissorEnable (render state 200): r4 the value.
extern "C" REX_FUNC(sub_822A13F0) {
  SBX_DEVICE_STATE_FALLBACK(sub_822A13F0)
  const uint32_t enable = ctx.r4.u32;
  SBX_DEVICE_STATE_COMPARE(sub_822A13F0, device::SetScissorEnable(enable != 0))
  calls::SetScissorEnable(g, ctx.r3.u32, enable);
}

// SetScissorRect: r4 the rectangle.
extern "C" REX_FUNC(sub_822A0AB0) {
  SBX_DEVICE_STATE_FALLBACK(sub_822A0AB0)
  const renderer::device::DeviceRect* rect = guest::At<renderer::device::DeviceRect>(ctx.r4.u32);
  const device::ScissorRect given = {rect->left, rect->top, rect->right, rect->bottom};
  SBX_DEVICE_STATE_COMPARE(sub_822A0AB0, device::SetScissorRect(given))
  calls::SetScissorRect(g, ctx.r3.u32, ctx.r4.u32);
}

// SetBlendControl: r4 the render target, r5 the value.
extern "C" REX_FUNC(sub_822A1210) {
  SBX_DEVICE_STATE_FALLBACK(sub_822A1210)
  const uint32_t target = ctx.r4.u32, value = ctx.r5.u32;
  SBX_DEVICE_STATE_COMPARE(sub_822A1210, device::SetBlendControl(target, value))
  calls::SetBlendControl(g, ctx.r3.u32, target, value);
}

// SetTexture: r4 the sampler, r5 the texture.
extern "C" REX_FUNC(sub_822A35F0) {
  SBX_DEVICE_STATE_FALLBACK(sub_822A35F0)
  const uint32_t sampler = ctx.r4.u32, texture = ctx.r5.u32;
  SBX_DEVICE_STATE_COMPARE(sub_822A35F0, device::SetTexture(base, sampler, texture))
  calls::SetTexture(g, ctx.r3.u32, sampler, texture);
}

// SetVertexShader, SetPixelShader, SetVertexDeclaration: r4 the object.
extern "C" REX_FUNC(sub_822A5F00) {
  SBX_DEVICE_STATE_FALLBACK(sub_822A5F00)
  const uint32_t shader = ctx.r4.u32;
  SBX_DEVICE_STATE_COMPARE(sub_822A5F00, device::SetVertexShader(shader))
  calls::SetVertexShader(g, ctx.r3.u32, shader);
}
extern "C" REX_FUNC(sub_822A5BB8) {
  SBX_DEVICE_STATE_FALLBACK(sub_822A5BB8)
  const uint32_t shader = ctx.r4.u32;
  SBX_DEVICE_STATE_COMPARE(sub_822A5BB8, device::SetPixelShader(shader))
  calls::SetPixelShader(g, ctx.r3.u32, shader);
}
extern "C" REX_FUNC(sub_822A5F08) {
  SBX_DEVICE_STATE_FALLBACK(sub_822A5F08)
  const uint32_t declaration = ctx.r4.u32;
  SBX_DEVICE_STATE_COMPARE(sub_822A5F08, device::SetVertexDeclaration(declaration))
  calls::SetVertexDeclaration(g, ctx.r3.u32, declaration);
}

// SetStreamSource: r4 the stream, r5 the buffer, r6 the offset, r7 the stride.
extern "C" REX_FUNC(sub_822A0DE8) {
  SBX_DEVICE_STATE_FALLBACK(sub_822A0DE8)
  const uint32_t stream = ctx.r4.u32, buffer = ctx.r5.u32, offset = ctx.r6.u32;
  const uint32_t stride = ctx.r7.u32;
  SBX_DEVICE_STATE_COMPARE(sub_822A0DE8, device::SetStreamSource(stream, buffer, offset, stride))
  calls::SetStreamSource(g, ctx.r3.u32, stream, buffer, offset, stride);
}

// SetIndices: r4 the index buffer.
extern "C" REX_FUNC(sub_822A0F10) {
  SBX_DEVICE_STATE_FALLBACK(sub_822A0F10)
  const uint32_t buffer = ctx.r4.u32;
  SBX_DEVICE_STATE_COMPARE(sub_822A0F10, device::SetIndices(buffer))
  calls::SetIndices(g, ctx.r3.u32, buffer);
}

// The shader constant setters: r4 the first register, r5 the data, r6 the
// count.
#define SBX_CONSTANTS_ENTRY(address, setter, stage)                                  \
  extern "C" REX_FUNC(sub_##address) {                                               \
    SBX_DEVICE_STATE_FALLBACK(sub_##address)                                         \
    const uint32_t first = ctx.r4.u32, data = ctx.r5.u32, count = ctx.r6.u32;        \
    SBX_DEVICE_STATE_COMPARE(sub_##address,                                          \
                             device::setter(stage, first, base + data, count))       \
    calls::setter(g, ctx.r3.u32, stage, first, data, count);                         \
  }
SBX_CONSTANTS_ENTRY(822A5728, SetFloatConstants, Stage::kVertex)
SBX_CONSTANTS_ENTRY(822A5870, SetFloatConstants, Stage::kPixel)
SBX_CONSTANTS_ENTRY(822A5A68, SetIntConstants, Stage::kVertex)
SBX_CONSTANTS_ENTRY(822A5AB8, SetIntConstants, Stage::kPixel)
SBX_CONSTANTS_ENTRY(822A59B8, SetBoolConstants, Stage::kVertex)
SBX_CONSTANTS_ENTRY(822A5A10, SetBoolConstants, Stage::kPixel)

// SetRenderTarget (822A1928 branches to 822A1400, which the library's own
// code also calls): r4 the index, r5 the surface.
#define SBX_RENDER_TARGET_ENTRY(address)                                           \
  extern "C" REX_FUNC(sub_##address) {                                             \
    SBX_DEVICE_STATE_FALLBACK(sub_##address)                                       \
    const uint32_t index = ctx.r4.u32, surface = ctx.r5.u32;                       \
    SBX_DEVICE_STATE_COMPARE(sub_##address, device::SetRenderTarget(index, surface)) \
    calls::SetRenderTarget(g, ctx.r3.u32, index, surface);                         \
  }
SBX_RENDER_TARGET_ENTRY(822A1928)
SBX_RENDER_TARGET_ENTRY(822A1400)

// SetDepthStencilSurface: r4 the surface.
extern "C" REX_FUNC(sub_822A1710) {
  SBX_DEVICE_STATE_FALLBACK(sub_822A1710)
  const uint32_t surface = ctx.r4.u32;
  SBX_DEVICE_STATE_COMPARE(sub_822A1710, device::SetDepthStencil(surface))
  calls::SetDepthStencil(g, ctx.r3.u32, surface);
}

// SetViewport and GetViewport: r4 the viewport.
extern "C" REX_FUNC(sub_822A0B78) {
  SBX_DEVICE_STATE_FALLBACK(sub_822A0B78)
  const renderer::device::DeviceViewport* given =
      guest::At<renderer::device::DeviceViewport>(ctx.r4.u32);
  const device::Viewport viewport = {given->x,      given->y,     given->width,
                                     given->height, given->min_z, given->max_z};
  SBX_DEVICE_STATE_COMPARE(sub_822A0B78, device::SetViewport(base, viewport))
  calls::SetViewport(g, ctx.r3.u32, ctx.r4.u32);
}
extern "C" REX_FUNC(sub_822A0DD0) {
  SBX_DEVICE_STATE_FALLBACK(sub_822A0DD0)
  SBX_DEVICE_STATE_COMPARE(sub_822A0DD0, )
  calls::GetViewport(g, ctx.r3.u32, ctx.r4.u32);
}

// GetRenderTarget (r4 the index) and GetDepthStencilSurface: the surface,
// referenced once more.
extern "C" REX_FUNC(sub_822A0FA0) {
  SBX_DEVICE_STATE_FALLBACK(sub_822A0FA0)
  SBX_DEVICE_STATE_COMPARE(sub_822A0FA0, )
  ctx.r3.u64 = calls::GetRenderTarget(g, ctx.r3.u32, ctx.r4.u32);
}
extern "C" REX_FUNC(sub_822A0FE8) {
  SBX_DEVICE_STATE_FALLBACK(sub_822A0FE8)
  SBX_DEVICE_STATE_COMPARE(sub_822A0FE8, )
  ctx.r3.u64 = calls::GetDepthStencil(g, ctx.r3.u32);
}
