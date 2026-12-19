// The video output (--native_platform_objects): the game library's owner of the
// GPU device. It sets up the display (the device at 1280 x 720, two front
// buffers, the viewport and the title-safe area), locks the device around
// other threads' use, presents a frame into the next front buffer, and
// counts the vertical blanks. The device's own calls stay with the
// graphics library (each named by what the video output asks of it).

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/platform_objects.h"
#include "game/race_camera.h"
#include "game/video_output.h"
#include "hooks/native_calls.h"
#include "renderer/device_create.h"

#include <cmath>
#include <cstring>

SBX_SETTING_DECLARE(bool, native_platform_objects);

namespace game {

namespace {

using guest::At;
using guest::Guest;
using guest::i32_be;
using guest::u32_be;

using VideoOutput = DisplaySettings;

constexpr uint32_t kVideoOutputVtable = 0x820698D8;
constexpr uint32_t kVblankCallback = 0x82573070;  // OnVblank, below.

// [each] a word: the vertical blanks counted, a second count the
// constructor clears, and the event signaled on each.
constexpr uint32_t kVblankCount = 0x8296E18C;
constexpr uint32_t kVblankCountSinceStart = 0x8296E190;
constexpr uint32_t kVblankEvent = 0x8296E194;

// The device's present parameters (the video output's +16).
using renderer::device::PresentParameters;

constexpr uint32_t kBackBufferFormat = 0x18280186;
constexpr uint32_t kDepthStencilFormat = 0x1A220197;
constexpr uint32_t kFrontBufferFormat = 0x28280106;
constexpr uint32_t kSwapDiscard = 1;
constexpr uint32_t kPresentImmediate = 0x80000000;
constexpr uint32_t kRingPrimaryBytes = 0x10000;
constexpr uint32_t kRingSecondaryBytes = 0x100000;
constexpr uint32_t kRingSegments = 256;
constexpr uint32_t kReadWriteProtect = 0x404;              // PAGE_READWRITE | PAGE_NOCACHE
constexpr uint32_t kWriteCombineProtect = 0x20000404;      // and write-combined
constexpr uint32_t kDisplayWidth = 1280;
constexpr uint32_t kDisplayHeight = 720;

// The viewport record (on SetUpDisplay's frame, +112 of 192).
struct DeviceViewport {
  u32_be x;
  u32_be y;
  u32_be width;
  u32_be height;
  guest::f32_be min_z;
  guest::f32_be max_z;
};
GUEST_SIZE(DeviceViewport, 24);
constexpr uint32_t kSetUpFrame = 192;
constexpr uint32_t kViewportLocal = 112;

constexpr float kSafeStart = 0.05f;  // 0x820021C4
constexpr float kSafeEnd = 0.95f;    // 0x82002A0C

constexpr uint32_t kTextureSamplers = 16;
constexpr uint32_t kVertexStreams = 4;
constexpr uint32_t kRenderTargets = 4;

PresentParameters* Parameters(VideoOutput* output) {
  return reinterpret_cast<PresentParameters*>(output->present_parameters);
}

uint32_t DeviceLock(VideoOutput* output) { return guest::AddressOf(output->device_lock); }

using base::TruncateToInt32;

// The aspect word from SetUpDisplay's mode: other modes leave it.
void SetAspect(VideoOutput* output, uint32_t mode) {
  switch (mode) {
    case 0:
    case 1:
      output->aspect = 1;
      break;
    case 2:
      output->aspect = 2;
      break;
    case 4:
      output->aspect = 3;
      break;
    case 0x80000000:
      output->aspect = 0;
      break;
    default:
      break;
  }
}

// The title-safe area: 5% to 95% of each side.
void SetSafeArea(VideoOutput* output) {
  const float width = float(double(uint32_t(Parameters(output)->back_buffer_width)));
  const float height = float(double(uint32_t(Parameters(output)->back_buffer_height)));
  const int32_t x0 = TruncateToInt32(width * kSafeStart);
  const int32_t x1 = TruncateToInt32(width * kSafeEnd);
  const int32_t y0 = TruncateToInt32(height * kSafeStart);
  const int32_t y1 = TruncateToInt32(height * kSafeEnd);
  const int32_t left = x0 < x1 ? x0 : x1;
  const int32_t right = x0 < x1 ? x1 : x0;
  const int32_t top = y0 < y1 ? y0 : y1;
  const int32_t bottom = y0 < y1 ? y1 : y0;
  output->safe_left = left;
  output->safe_top = top;
  output->safe_width = right - left;
  output->safe_height = bottom - top;
}

}  // namespace

VideoOutput* VideoOutputConstruct(Guest& g, VideoOutput* output) {
  output->vtable = kVideoOutputVtable;
  g.Call(sub_82577E70, DeviceLock(output));  // Semaphore::Semaphore
  output->device = 0;
  std::memset(output->unknown_144, 0, sizeof(output->unknown_144));
  output->front_buffer = 0;
  output->front_buffers[0] = 0;
  output->front_buffers[1] = 0;
  std::memset(output->unknown_280, 0, sizeof(output->unknown_280));
  output->clear_color[0] = 0;
  output->clear_color[1] = 0;
  output->clear_color[2] = 0;
  output->clear_color[3] = 255;
  output->width = 0;
  output->height = 0;
  *At<u32_be>(kVblankCountSinceStart) = 0;
  output->unknown_292 = 0;
  return output;
}

void VideoOutputDestroy(Guest& g, VideoOutput* output) {
  output->vtable = kVideoOutputVtable;
  g.Call(sub_82577EB8, DeviceLock(output));  // Semaphore::~Semaphore
}

// Makes the device; 0 when it can't. `mode` picks the aspect word.
uint32_t VideoOutputSetUpDisplay(Guest& g, VideoOutput* output, uint32_t mode) {
  guest::StackFrame frame(g.ctx, kSetUpFrame);
  std::memset(output->video_mode, 0, sizeof(output->video_mode));
  g.Call(__imp__XGetVideoMode, guest::AddressOf(output->video_mode));  // the system import

  PresentParameters* parameters = Parameters(output);
  std::memset(parameters, 0, sizeof(PresentParameters));
  parameters->back_buffer_width = kDisplayWidth;
  parameters->back_buffer_count = 0;
  parameters->multisample_type = 0;
  parameters->auto_depth_stencil = 1;
  parameters->swap_effect = kSwapDiscard;
  parameters->back_buffer_format = kBackBufferFormat;
  parameters->depth_stencil_format = kDepthStencilFormat;
  parameters->no_auto_front_buffer = 1;
  parameters->presentation_interval = kPresentImmediate;
  parameters->back_buffer_height = kDisplayHeight;
  SetAspect(output, mode);

  const uint32_t primary =  // XPhysicalAllocEx
      g.Call(sub_82293F98, kRingPrimaryBytes, 0, -1, 0, kReadWriteProtect);
  const uint32_t secondary =
      g.Call(sub_82293F98, kRingSecondaryBytes, 0, -1, 0, kWriteCombineProtect);
  parameters->ring_flags = 0;
  parameters->ring_primary = primary;
  parameters->ring_segment_count = kRingSegments;
  parameters->ring_secondary = secondary;
  parameters->ring_primary_size = kRingPrimaryBytes;
  parameters->ring_secondary_size = kRingSecondaryBytes;

  // Direct3D_CreateDevice: adapter 0, the hardware device, no window or flags.
  if (int32_t(g.Call(sub_8229B510, 0, 1, 0, 0, parameters, &output->device)) < 0) {
    output->device = 0;
    return 0;
  }

  const uint32_t width = parameters->back_buffer_width;
  const uint32_t height = parameters->back_buffer_height;
  output->width = int32_t(width);
  output->height = int32_t(height);
  // The two front buffers (CreateTexture: one level, render target usage).
  output->front_buffers[0] = g.Call(sub_822A32F0, width, height, 1, 1, 0, kFrontBufferFormat, 0, 3);
  output->front_buffers[1] = g.Call(sub_822A32F0, width, height, 1, 1, 0, kFrontBufferFormat, 0, 3);
  g.Call(sub_8229EF50, uint32_t(output->device), 6);

  DeviceViewport* viewport = At<DeviceViewport>(frame.Local(kViewportLocal));
  viewport->x = 0;
  viewport->y = 0;
  viewport->width = width;
  viewport->height = height;
  viewport->min_z = 0.0f;  // 0x82000A24
  viewport->max_z = 1.0f;  // 0x82000A20
  g.Call(sub_822A0B78, uint32_t(output->device), viewport);  // SetViewport

  // The device's start-up states.
  g.Call(sub_8229FAF0, uint32_t(output->device), 1);
  g.Call(sub_8229FBA0, uint32_t(output->device), 1);
  g.Call(sub_8229FC50, uint32_t(output->device), 1);
  g.Call(sub_8229FD00, uint32_t(output->device), 1);
  g.Call(sub_8229F530, uint32_t(output->device), 0);
  g.Call(sub_8229F570, uint32_t(output->device), 0);
  g.Call(sub_8229F5B0, uint32_t(output->device), 0);
  g.Call(sub_8229B420, uint32_t(output->device), kVblankCallback);  // SetVerticalBlankCallback

  SetSafeArea(output);
  return output->device;
}

// Takes the device for this thread (with the video output's lock).
uint32_t VideoOutputLockDevice(Guest& g, VideoOutput* output) {
  g.Call(sub_82577EF0, DeviceLock(output));  // Semaphore::Acquire
  g.Call(sub_8229B3D0, uint32_t(output->device));  // AcquireThreadOwnership
  return output->device;
}

// Gives the device back and clears the caller's copy.
void VideoOutputUnlockDevice(Guest& g, VideoOutput* output, u32_be* device) {
  g.Call(sub_8229B410, uint32_t(*device));  // ReleaseThreadOwnership
  *device = 0;
  g.Call(sub_82577F68, DeviceLock(output));  // Semaphore::Release
}

// Every texture sampler, vertex stream, the indices and the shaders unbound.
void VideoOutputUnbindAll(Guest& g, VideoOutput* output) {
  for (int32_t i = 0; i < int32_t(kTextureSamplers); i++) {
    g.Call(sub_822A35F0, uint32_t(output->device), i, 0);  // SetTexture
  }
  for (int32_t i = 0; i < int32_t(kVertexStreams); i++) {
    g.Call(sub_822A0DE8, uint32_t(output->device), i, 0, 0, 0);  // SetStreamSource
  }
  g.Call(sub_822A0F10, uint32_t(output->device), 0);  // SetIndices
  g.Call(sub_822A5BB8, uint32_t(output->device), 0);  // SetVertexShader
  g.Call(sub_822A5F00, uint32_t(output->device), 0);  // SetPixelShader
}

// The device and the front buffers let go (under the device's lock, not given back).
void VideoOutputRelease(Guest& g, VideoOutput* output) {
  g.Call(sub_82577EF0, DeviceLock(output));  // Semaphore::Acquire
  g.Call(sub_8229B3D0, uint32_t(output->device));  // AcquireThreadOwnership
  const uint32_t device = output->device;
  VideoOutputUnbindAll(g, output);
  for (int32_t i = 0; i < int32_t(kRenderTargets); i++) {
    g.Call(sub_822A1928, device, i, 0);  // SetRenderTarget
  }
  g.Call(sub_822A1710, device, 0);  // SetDepthStencilSurface
  g.Call(sub_822A3DB8, uint32_t(output->front_buffers[0]));  // Release
  g.Call(sub_822A3DB8, uint32_t(output->front_buffers[1]));
  g.Call(sub_8229B378, device);  // the device's Release
}

// The frame resolved and swapped into the next front buffer after the vertical blank.
void VideoOutputPresent(Guest& g, VideoOutput* output) {
  g.Call(sub_822A6008, uint32_t(output->device), 0, 0, 0);  // Device::SetShaderGprAllocation
  g.Call(sub_82573638, output);  // VideoOutput::WaitForVblank (wrapped by subtick)
  const u32_be* buffers = output->front_buffers;
  g.Call(sub_8229DEC8, uint32_t(output->device), uint32_t(buffers[output->front_buffer]), 0);  // Swap
  output->front_buffer = output->front_buffer == 0 ? 1 : 0;
}

// VideoOutput::ResetState (sub_825734F8): Device::SetShaderGprAllocation
// (sub_822A6008, the shader register split) with (0, 32, 96): 32 vertex, 96
// pixel; and the vertical blanks since the start counted from 0.
void VideoOutputResetState(Guest& g, VideoOutput* output) {
  g.Call(sub_822A6008, uint32_t(output->device), 0u, 32u, 96u);
  *At<u32_be>(kVblankCountSinceStart) = 0;
}

// VideoOutput::ResolveFrontBuffer (sub_82573538): render target 0 resolved
// into the front buffer texture presented next, outside any command. The
// resolve's stack arguments at +92 and +100 are 0 on the original's
// 112-byte frame (its +84 is never written).
void VideoOutputResolveFrontBuffer(Guest& g, VideoOutput* output) {
  constexpr float kClearDepth = 0.0f;  // 0x82000A24
  guest::StackFrame frame(g.ctx, 112);
  *At<u32_be>(frame.Local(92)) = 0;
  *At<u32_be>(frame.Local(100)) = 0;
  const uint32_t texture = output->front_buffers[uint32_t(output->front_buffer)];
  g.ctx.f1.f64 = double(kClearDepth);
  g.Call(sub_822AC858, uint32_t(output->device), 0u, 0u, texture, 0u, 0u, 0u,
         0u);  // Device::Resolve (f1 the clear depth)
}

}  // namespace game

namespace {

using game::DisplaySettings;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::u32_be;

}  // namespace

#define SBX_VIDEO_OUTPUT_FALLBACK(name)  \
  REX_FUNC_PROLOGUE();                   \
  if (!SBX_GET(native_platform_objects)) {   \
    __imp__##name(ctx, base);            \
    return;                              \
  }                                      \
  Guest g(ctx, base);

// The video output's calls: r3 the video output.

// VideoOutput::ResetState
extern "C" REX_FUNC(sub_825734F8) {
  SBX_VIDEO_OUTPUT_FALLBACK(sub_825734F8)
  game::VideoOutputResetState(g, At<DisplaySettings>(ctx.r3.u32));
}

// VideoOutput::ResolveFrontBuffer: called from src/renderer/replay_hooks.cpp's
// wrapper.
void hooks::NativePlatformObjects_ResolveFrontBuffer(PPCContext& ctx, uint8_t* base) {
  if (!SBX_GET(native_platform_objects)) {
    __imp__sub_82573538(ctx, base);
    return;
  }
  Guest g(ctx, base);
  game::VideoOutputResolveFrontBuffer(g, At<DisplaySettings>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_825736A8) {  // VideoOutput::VideoOutput
  SBX_VIDEO_OUTPUT_FALLBACK(sub_825736A8)
  ctx.r3.u64 = AddressOf(game::VideoOutputConstruct(g, At<DisplaySettings>(ctx.r3.u32)));
}

extern "C" REX_FUNC(sub_82573028) {  // VideoOutput::~VideoOutput
  SBX_VIDEO_OUTPUT_FALLBACK(sub_82573028)
  game::VideoOutputDestroy(g, At<DisplaySettings>(ctx.r3.u32));
}

// Slot 0, the deleting destructor: r4 the flags.
extern "C" REX_FUNC(sub_825730A0) {
  SBX_VIDEO_OUTPUT_FALLBACK(sub_825730A0)
  const uint32_t output = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  game::VideoOutputDestroy(g, At<DisplaySettings>(output));
  if ((flags & 1) != 0) {
    g.Call(sub_8258C868, output);  // operator delete
  }
  ctx.r3.u64 = output;
}

// VideoOutput::SetUpDisplay: r6 the mode; the device, or 0.
extern "C" REX_FUNC(sub_82573100) {
  SBX_VIDEO_OUTPUT_FALLBACK(sub_82573100)
  ctx.r3.u64 = game::VideoOutputSetUpDisplay(g, At<DisplaySettings>(ctx.r3.u32), ctx.r6.u32);
}

extern "C" REX_FUNC(sub_82573468) {  // VideoOutput::LockDevice
  SBX_VIDEO_OUTPUT_FALLBACK(sub_82573468)
  ctx.r3.u64 = game::VideoOutputLockDevice(g, At<DisplaySettings>(ctx.r3.u32));
}

// VideoOutput::UnlockDevice: r4 the caller's device word.
extern "C" REX_FUNC(sub_825734A8) {
  SBX_VIDEO_OUTPUT_FALLBACK(sub_825734A8)
  game::VideoOutputUnlockDevice(g, At<DisplaySettings>(ctx.r3.u32), At<u32_be>(ctx.r4.u32));
}

extern "C" REX_FUNC(sub_82573598) {  // VideoOutput::UnbindAll
  SBX_VIDEO_OUTPUT_FALLBACK(sub_82573598)
  game::VideoOutputUnbindAll(g, At<DisplaySettings>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82573738) {  // VideoOutput::Release
  SBX_VIDEO_OUTPUT_FALLBACK(sub_82573738)
  game::VideoOutputRelease(g, At<DisplaySettings>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_825737E8) {  // VideoOutput::Present
  SBX_VIDEO_OUTPUT_FALLBACK(sub_825737E8)
  game::VideoOutputPresent(g, At<DisplaySettings>(ctx.r3.u32));
}

// VideoOutput::FrontBuffer: the front buffer presented next.
extern "C" REX_FUNC(sub_82573040) {
  SBX_VIDEO_OUTPUT_FALLBACK(sub_82573040)
  const DisplaySettings* output = At<DisplaySettings>(ctx.r3.u32);
  const u32_be* buffers = output->front_buffers;
  ctx.r3.u64 = buffers[output->front_buffer];
}

// VideoOutput::FlipFrontBuffer
extern "C" REX_FUNC(sub_82573058) {
  SBX_VIDEO_OUTPUT_FALLBACK(sub_82573058)
  DisplaySettings* output = At<DisplaySettings>(ctx.r3.u32);
  output->front_buffer = output->front_buffer == 0 ? 1 : 0;
}

// VideoOutput::OnVblank, the device's vertical blank callback: both counts
// up, the vertical blank event signaled.
extern "C" REX_FUNC(sub_82573070) {
  SBX_VIDEO_OUTPUT_FALLBACK(sub_82573070)
  *At<u32_be>(game::kVblankCount) += 1;
  *At<u32_be>(game::kVblankCountSinceStart) += 1;
  ctx.r3.u64 = game::EventSignal(g, At<game::GameEvent>(game::kVblankEvent));
}
