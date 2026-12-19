// The graphics library's device creation and release, answered by
// renderer::device (--native_device): CreateDevice with everything it sets up
// (the device object, the GPU link's ring and the GPU's first commands, the
// tiling workers' threads, the back buffer, depth surface and front buffer,
// the default render and sampler states, the device's own vertex
// declaration) and the device's Release with the shutdown under it.
//
// Every guest word the library writes is written the same, the GPU commands
// of the start-up included. The state calls, the resource calls and the GPU
// link's segment end go through the library's entry points (so
// --device_compare runs the library's there); Swap, the video mode code and
// the state reset after tiling (pack D11's) stay calls into the library.
//
// The game reaches these through the library's entry points (the adapters at
// the end of device_create.cpp).

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace renderer::device {

using guest::Guest;
using guest::u32_be;

// The presentation parameters the game hands CreateDevice (124 bytes; the
// device keeps a copy, DeviceObject::present_parameters).
struct PresentParameters {
  u32_be back_buffer_width;
  u32_be back_buffer_height;
  u32_be back_buffer_format;
  u32_be back_buffer_count;
  u32_be multisample_type;
  u32_be multisample_quality;
  u32_be swap_effect;
  u32_be window;
  u32_be windowed;
  u32_be auto_depth_stencil;
  u32_be depth_stencil_format;
  u32_be flags;
  u32_be refresh_rate;
  u32_be presentation_interval;
  u32_be no_auto_back_buffer;
  u32_be no_auto_front_buffer;
  u32_be front_buffer_format;
  u32_be front_buffer_color_space;
  // The command ring buffer's (0: the library's defaults, memory it
  // allocates).
  u32_be ring_flags;
  u32_be ring_primary_size;
  u32_be ring_primary;
  u32_be ring_secondary_size;
  u32_be ring_secondary;
  u32_be ring_segment_count;
  uint8_t unknown_96[28];  // the video mode code's (the scaler)
};
GUEST_SIZE(PresentParameters, 124);
GUEST_OFFSET(PresentParameters, ring_flags, 72);
GUEST_OFFSET(PresentParameters, unknown_96, 96);

namespace create {

// Direct3D::CreateDevice: `type` 2 makes a device that records commands into
// a buffer (no GPU link), any other the hardware device. The device's
// address goes into `device_out` (0 on failure). 0, or E_OUTOFMEMORY.
uint32_t CreateDevice(Guest& g, uint32_t adapter, uint32_t type, uint32_t focus_window,
                      uint32_t flags, uint32_t parameters, uint32_t device_out);

// The device's Release: the last reference shuts it down and frees it (0),
// else the references left.
uint32_t Release(Guest& g, uint32_t device);

// The tiling worker's thread (`worker` its TilingWorker): waits for its
// event and runs each job; the worker of the processor the tiling interrupt
// goes to presents again after a 30 ms wait while the device asks for it.
void TilingWorkerMain(Guest& g, uint32_t worker);

// The GPU engines' start-up callback and the title's terminate notification
// the library hands the kernel (SBX's kernel calls neither).
void InitEnginesCallback();
void TerminateNotification(Guest& g, uint32_t registration);

}  // namespace create
}  // namespace renderer::device
