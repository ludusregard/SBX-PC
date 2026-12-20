// The video output: the game library's owner of the
// GPU device. It sets up the display (the device at 1280 x 720, two front
// buffers, the viewport and the title-safe area), locks the device around
// other threads' use, presents a frame into the next front buffer, and
// counts the vertical blanks. The device's own calls stay with the
// graphics library (each named by what the video output asks of it).

#include "base/float_convert.h"
#include "base/settings.h"
#include "game/archive.h"
#include "game/memory.h"
#include "game/platform_objects.h"
#include "game/race_camera.h"
#include "game/video_output.h"
#include "guest/kernel/video.h"
#include "renderer/device_calls.h"
#include "renderer/device_create.h"
#include "renderer/device_calls.h"
#include "renderer/device_link.h"
#include "renderer/device_present.h"
#include "renderer/device_resources.h"
#include "renderer/replay_hooks.h"
#include "renderer/resource_hooks.h"
#include "subtick/renderer_hooks.h"

#include <cmath>
#include <cstring>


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
  SemaphoreInit(g, At<GuestSemaphore>(DeviceLock(output)));  // Semaphore::Semaphore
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
  SemaphoreDestruct(g, At<GuestSemaphore>(DeviceLock(output)));  // Semaphore::~Semaphore
}

// Makes the device; 0 when it can't. `mode` picks the aspect word.
uint32_t VideoOutputSetUpDisplay(Guest& g, VideoOutput* output, uint32_t mode) {
  guest::StackFrame frame(g.ctx, kSetUpFrame);
  std::memset(output->video_mode, 0, sizeof(output->video_mode));
  guest::kernel::WriteVideoMode(guest::AddressOf(output->video_mode));  // XGetVideoMode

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
      memory::AllocatePhysicalInRange(g, kRingPrimaryBytes, 0, -1, 0, kReadWriteProtect);
  const uint32_t secondary =
      memory::AllocatePhysicalInRange(g, kRingSecondaryBytes, 0, -1, 0, kWriteCombineProtect);
  parameters->ring_flags = 0;
  parameters->ring_primary = primary;
  parameters->ring_segment_count = kRingSegments;
  parameters->ring_secondary = secondary;
  parameters->ring_primary_size = kRingPrimaryBytes;
  parameters->ring_secondary_size = kRingSecondaryBytes;

  // Direct3D_CreateDevice: adapter 0, the hardware device, no window or flags.
  if (int32_t(renderer::device::create::CreateDevice(g, 0, 1, 0, 0, guest::AddressOf(parameters),
                                                     AddressOf(&output->device))) < 0) {
    output->device = 0;
    return 0;
  }

  const uint32_t width = parameters->back_buffer_width;
  const uint32_t height = parameters->back_buffer_height;
  output->width = int32_t(width);
  output->height = int32_t(height);
  // The two front buffers (CreateTexture: one level, render target usage).
  output->front_buffers[0] =
      renderer::device::CreateTextureOfType(g, width, height, 1, 1, 0, kFrontBufferFormat, 0, 3);
  output->front_buffers[1] =
      renderer::device::CreateTextureOfType(g, width, height, 1, 1, 0, kFrontBufferFormat, 0, 3);
  renderer::device::calls::SetRenderState(g, uint32_t(output->device), 44, 6);

  DeviceViewport* viewport = At<DeviceViewport>(frame.Local(kViewportLocal));
  viewport->x = 0;
  viewport->y = 0;
  viewport->width = width;
  viewport->height = height;
  viewport->min_z = 0.0f;  // 0x82000A24
  viewport->max_z = 1.0f;  // 0x82000A20
  renderer::device::calls::SetViewport(g, uint32_t(output->device), guest::AddressOf(viewport));  // SetViewport

  // The device's start-up states.
  renderer::device::calls::SetRenderState(g, uint32_t(output->device), 312, 1);  // Render state 312
  renderer::device::calls::SetRenderState(g, uint32_t(output->device), 316u, 1);
  renderer::device::calls::SetRenderState(g, uint32_t(output->device), 320, 1);  // sub_8229FC50
  renderer::device::calls::SetRenderState(g, uint32_t(output->device), 324, 1);
  renderer::device::calls::SetRenderState(g, uint32_t(output->device), 216, 0);
  renderer::device::calls::SetRenderState(g, uint32_t(output->device), 220, 0);  // Render state 220
  renderer::device::calls::SetRenderState(g, uint32_t(output->device), 224u, 0);
  renderer::device::link::SetVerticalBlankCallback(uint32_t(output->device), kVblankCallback);  // SetVerticalBlankCallback

  SetSafeArea(output);
  return output->device;
}

// Takes the device for this thread (with the video output's lock).
uint32_t VideoOutputLockDevice(Guest& g, VideoOutput* output) {
  SemaphoreAcquire(g, At<GuestSemaphore>(DeviceLock(output)));  // Semaphore::Acquire
  renderer::device::link::AcquireThreadOwnership(g, uint32_t(output->device));  // AcquireThreadOwnership
  return output->device;
}

// Gives the device back and clears the caller's copy.
void VideoOutputUnlockDevice(Guest& g, VideoOutput* output, u32_be* device) {
  renderer::device::link::ReleaseThreadOwnership(uint32_t(*device));  // ReleaseThreadOwnership
  *device = 0;
  SemaphoreRelease(g, At<GuestSemaphore>(DeviceLock(output)));  // Semaphore::Release
}

// Every texture sampler, vertex stream, the indices and the shaders unbound.
void VideoOutputUnbindAll(Guest& g, VideoOutput* output) {
  for (int32_t i = 0; i < int32_t(kTextureSamplers); i++) {
    renderer::device::calls::SetTexture(g, uint32_t(output->device), i, 0);  // SetTexture
  }
  for (int32_t i = 0; i < int32_t(kVertexStreams); i++) {
    renderer::device::calls::SetStreamSource(g, uint32_t(output->device), i, 0, 0, 0);  // SetStreamSource
  }
  renderer::device::calls::SetIndices(g, uint32_t(output->device), 0);  // SetIndices
  renderer::device::calls::SetPixelShader(g, uint32_t(output->device), 0);  // SetPixelShader
  renderer::device::calls::SetVertexShader(g, uint32_t(output->device), 0);  // SetVertexShader
}

// The device and the front buffers let go (under the device's lock, not given back).
void VideoOutputRelease(Guest& g, VideoOutput* output) {
  SemaphoreAcquire(g, At<GuestSemaphore>(DeviceLock(output)));  // Semaphore::Acquire
  renderer::device::link::AcquireThreadOwnership(g, uint32_t(output->device));  // AcquireThreadOwnership
  const uint32_t device = output->device;
  VideoOutputUnbindAll(g, output);
  for (int32_t i = 0; i < int32_t(kRenderTargets); i++) {
    renderer::device::calls::SetRenderTarget(g, device, uint32_t(i), 0);  // SetRenderTarget
  }
  renderer::device::calls::SetDepthStencil(g, device, 0);  // SetDepthStencilSurface
  renderer::device::Release(
      g, At<renderer::device::ResourceHeader>(uint32_t(output->front_buffers[0])));  // Release
  renderer::device::Release(
      g, At<renderer::device::ResourceHeader>(uint32_t(output->front_buffers[1])));
  renderer::device::create::Release(g, device);  // the device's Release
}

// The frame resolved and swapped into the next front buffer after the vertical blank.
void VideoOutputPresent(Guest& g, VideoOutput* output) {
  renderer::device::present::SetShaderGprAllocation(g, uint32_t(output->device), 0, 0, 0);  // Device::SetShaderGprAllocation
  subtick::WaitForVblank(g, guest::AddressOf(output));  // VideoOutput::WaitForVblank (wrapped by subtick)
  const u32_be* buffers = output->front_buffers;
  renderer::device::present::Swap(g, uint32_t(output->device),
                                  uint32_t(buffers[output->front_buffer]), 0);  // Swap
  output->front_buffer = output->front_buffer == 0 ? 1 : 0;
}

// VideoOutput::ResetState (sub_825734F8): Device::SetShaderGprAllocation
// (sub_822A6008, the shader register split) with (0, 32, 96): 32 vertex, 96
// pixel; and the vertical blanks since the start counted from 0.
void VideoOutputResetState(Guest& g, VideoOutput* output) {
  renderer::device::present::SetShaderGprAllocation(g, uint32_t(output->device), 0u, 32u, 96u);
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
  renderer::Resolve(g, uint32_t(output->device), 0u, 0u, texture, 0u, 0u, 0u, 0u,
                    double(kClearDepth));  // Device::Resolve (f1 the clear depth)
}

uint32_t VideoOutputFrontBuffer(const DisplaySettings* output) {
  const u32_be* buffers = output->front_buffers;
  return buffers[output->front_buffer];
}

void VideoOutputFlipFrontBuffer(DisplaySettings* output) {
  output->front_buffer = output->front_buffer == 0 ? 1 : 0;
}

}  // namespace game

namespace {

using game::DisplaySettings;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::u32_be;

}  // namespace

#define SBX_VIDEO_OUTPUT_FALLBACK(name)      \
  GUEST_FUNC_PROLOGUE();                     \
  Guest g(ctx, base);

// The video output's calls: r3 the video output.

// VideoOutput::ResetState
extern "C" GUEST_FUNC(sub_825734F8) {
  SBX_VIDEO_OUTPUT_FALLBACK(sub_825734F8)
  game::VideoOutputResetState(g, At<DisplaySettings>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_825736A8) {  // VideoOutput::VideoOutput
  SBX_VIDEO_OUTPUT_FALLBACK(sub_825736A8)
  ctx.r3.u64 = AddressOf(game::VideoOutputConstruct(g, At<DisplaySettings>(ctx.r3.u32)));
}

extern "C" GUEST_FUNC(sub_82573028) {  // VideoOutput::~VideoOutput
  SBX_VIDEO_OUTPUT_FALLBACK(sub_82573028)
  game::VideoOutputDestroy(g, At<DisplaySettings>(ctx.r3.u32));
}

// Slot 0, the deleting destructor: r4 the flags.
extern "C" GUEST_FUNC(sub_825730A0) {
  SBX_VIDEO_OUTPUT_FALLBACK(sub_825730A0)
  const uint32_t output = ctx.r3.u32;
  const uint32_t flags = ctx.r4.u32;
  game::VideoOutputDestroy(g, At<DisplaySettings>(output));
  if ((flags & 1) != 0) {
    game::memory::OperatorDelete(g, output);  // operator delete
  }
  ctx.r3.u64 = output;
}

// VideoOutput::SetUpDisplay: r6 the mode; the device, or 0.
extern "C" GUEST_FUNC(sub_82573100) {
  SBX_VIDEO_OUTPUT_FALLBACK(sub_82573100)
  ctx.r3.u64 = game::VideoOutputSetUpDisplay(g, At<DisplaySettings>(ctx.r3.u32), ctx.r6.u32);
}

extern "C" GUEST_FUNC(sub_82573468) {  // VideoOutput::LockDevice
  SBX_VIDEO_OUTPUT_FALLBACK(sub_82573468)
  ctx.r3.u64 = game::VideoOutputLockDevice(g, At<DisplaySettings>(ctx.r3.u32));
}

// VideoOutput::UnlockDevice: r4 the caller's device word.
extern "C" GUEST_FUNC(sub_825734A8) {
  SBX_VIDEO_OUTPUT_FALLBACK(sub_825734A8)
  game::VideoOutputUnlockDevice(g, At<DisplaySettings>(ctx.r3.u32), At<u32_be>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82573598) {  // VideoOutput::UnbindAll
  SBX_VIDEO_OUTPUT_FALLBACK(sub_82573598)
  game::VideoOutputUnbindAll(g, At<DisplaySettings>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82573738) {  // VideoOutput::Release
  SBX_VIDEO_OUTPUT_FALLBACK(sub_82573738)
  game::VideoOutputRelease(g, At<DisplaySettings>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_825737E8) {  // VideoOutput::Present
  SBX_VIDEO_OUTPUT_FALLBACK(sub_825737E8)
  game::VideoOutputPresent(g, At<DisplaySettings>(ctx.r3.u32));
}

// VideoOutput::FrontBuffer: the front buffer presented next.
extern "C" GUEST_FUNC(sub_82573040) {
  SBX_VIDEO_OUTPUT_FALLBACK(sub_82573040)
  ctx.r3.u64 = game::VideoOutputFrontBuffer(At<DisplaySettings>(ctx.r3.u32));
}

// VideoOutput::FlipFrontBuffer
extern "C" GUEST_FUNC(sub_82573058) {
  SBX_VIDEO_OUTPUT_FALLBACK(sub_82573058)
  game::VideoOutputFlipFrontBuffer(At<DisplaySettings>(ctx.r3.u32));
}

// VideoOutput::OnVblank, the device's vertical blank callback: both counts
// up, the vertical blank event signaled.
extern "C" GUEST_FUNC(sub_82573070) {
  SBX_VIDEO_OUTPUT_FALLBACK(sub_82573070)
  *At<u32_be>(game::kVblankCount) += 1;
  *At<u32_be>(game::kVblankCountSinceStart) += 1;
  ctx.r3.u64 = game::EventSignal(g, At<game::GameEvent>(game::kVblankEvent));
}
