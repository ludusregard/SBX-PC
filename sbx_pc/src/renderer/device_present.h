// The graphics library's present path, answered by renderer::device
// (--native_device): the shader register split and the state reset the
// present makes (SetShaderGprAllocation), and the wait for the present
// interval (its GPU wait and interrupt, and the interrupt's callback that
// tells the GPU when the display reaches the present's line).
//
// As with the device's draws, clears and resolves, the device writes what the
// library writes outside its GPU commands (the split, the dirty masks, the
// data rooms its draws take) and writes no draw commands: the renderer draws
// from the replayed command list. The present interval's wait is the GPU
// link's: its wait and interrupt commands are written as the library writes
// them, and the GPU link's kick (renderer/gpu_link.cpp) makes their effects,
// calling the interrupt's callback.
//
// Swap (D11) writes the GPU commands of the present as the library does:
// the kernel's swap packet, the display surface address, the gamma ramp, the
// scaler and the display's update lock, the segment's end; the GPU link's
// kick makes their effects as before.
//
// The game's calls reach these through the library's entry points
// (renderer/present_hooks.cpp).

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace renderer::device {

struct DeviceObject;

namespace present {

using guest::Guest;

// SetShaderGprAllocation: how the shader processors' registers are split
// between vertex and pixel shaders (0 and 0: 64 each), then the draw state
// set again for the GPU (ResetGpuState). `mode` isn't read.
void SetShaderGprAllocation(Guest& g, uint32_t device, uint32_t mode, uint32_t vertex_registers,
                            uint32_t pixel_registers);

// The draw state after the split: the waiting registers sent, the state the
// library's two small draws leave (their shaders, constant 0, the output
// mode and the registers they set) marked to be sent again, and those draws'
// vertex rooms taken and cleared. The scissor is set to 16 x 16 for the
// draws and back when the screen scissor didn't already cover that.
void ResetGpuState(Guest& g, uint32_t device);

// The wait for the present interval (before Swap): unless the interval is
// immediate or nothing was presented yet, the GPU waits until the
// interrupt's callback (PresentIntervalReached) releases it. The flag the
// next Swap reads (device_flags_10929::kIntervalWaited) is set.
void WaitForPresentInterval(Guest& g, uint32_t device);

// The interrupt's callback: `argument` holds the interval in vertical blanks
// (bits 16-31) and the present threshold (bits 0-15, the percent of the
// display's lines past which the present waits for the next blank).
void PresentIntervalReached(Guest& g, uint32_t argument);

// Where the display is: its line and its line count.
struct DisplayPosition {
  uint32_t line = 0;
  uint32_t lines = 0;
};
DisplayPosition CurrentDisplayPosition();

// --- Swap ---

// Swap: shows `front_buffer` (a texture) at the next vertical blank. The
// front buffer's header is kept, the kernel's swap packet written into the
// command buffer (none while a capture runs), the display mode, gamma ramp
// and scaler sent when they changed, the display's surface address set, the
// segment ended and the next begun, the present's statistics kept and the
// draw state set again (ResetDrawState). `scaler` (0 for none) is the
// scaler's parameters.
void Swap(Guest& g, uint32_t device, uint32_t front_buffer, uint32_t scaler);

// The draw state every present and the start-up set again: unless
// `keep_tiles`, the tile masks cleared and the render backend's control
// word sent; then the scissor, the six clip planes and every dirty mark.
void ResetDrawState(Guest& g, uint32_t device, uint32_t keep_tiles);

// A clip plane (four floats) kept and sent.
void SetClipPlane(Guest& g, uint32_t device, uint32_t index, uint32_t plane);

// The render backend's control bits 12-13 set and sent.
void SetBackendControl(Guest& g, uint32_t device, uint32_t value);

// The GPU writes 0xDEADBEEF to `address` (a time stamp's word) when it gets
// there.
void WriteStampMarker(Guest& g, uint32_t device, uint32_t address);

// EDRAM retraining (the kernel's VdRetrainEDRAM, its commands written into
// the command buffer until it's done), under the calibration lock; with
// `worker`, the kernel's worker first. Returns 1.
uint32_t RetrainEdram(Guest& g, uint32_t device, uint32_t index, uint32_t worker);

// The present's statistics (the present count and time) and a debug
// monitor's requests (the performance counters, a capture), then the
// graphics monitor told (notification 46).
void PresentStatistics(Guest& g, uint32_t device);

// A capture's state at the present (started, saved, or a GPU hang's dump),
// and the monitor notification 46.
void CaptureStep(Guest& g, uint32_t device);

// The performance counters' clocks: with `counters_on` 1 the clocks' gating
// is turned off so the counters count; with 0 it's turned on again and its
// registers set back.
void SetCounterClocks(Guest& g, uint32_t device, uint32_t counters_on);

// --- Display mode, gamma and scaler ---

// The display mode from the present parameters (and, with `set_gamma`, the
// gamma ramp for the front buffer's format), then the display's size and
// color format read back from the kernel.
void SetDisplayMode(Guest& g, uint32_t device, uint32_t parameters, uint32_t set_gamma);

// The gamma ramp's commands for the front buffer format `format` (the 10-bit
// float one takes the piece form); `ramp` 0 for the identity ramp, corrected
// for the display.
void SendGamma(Guest& g, uint32_t device, uint32_t format, uint32_t ramp);

// A gamma ramp (or its piece form), corrected for the display, kept and sent
// when it differs from the one the display has.
void SetGammaRamp(Guest& g, uint32_t device, uint32_t ramp);
void SetGammaRampPwl(Guest& g, uint32_t device, uint32_t ramp);

// A video mode's scaler parameters (28 bytes) kept as the settings the next
// Swap sends, and the graphics notification routines told.
void SetVideoScaler(Guest& g, uint32_t device, uint32_t parameters);

// The scaler's settings worked out (the display's defaults in place of 0s)
// into `out`.
void WorkOutScaler(Guest& g, uint32_t device, uint32_t width, uint32_t height,
                   uint32_t settings, uint32_t out);

// The scaler's commands for `settings` and a front buffer of width x height.
void SendScaler(Guest& g, uint32_t device, uint32_t width, uint32_t height, uint32_t settings);

// --- The capture recorder (a graphics monitor's capture; none in SBX) ---

// The recorder's virtual functions, called by the present's capture steps.
// Release (slot 4): its vtable set again, the monitor's blocks it holds freed
// (the graphics monitor's free routine), the object deleted when `flags` bit
// 0 is set. Returns the recorder.
uint32_t ReleaseCaptureRecorder(Guest& g, uint32_t recorder, uint32_t flags);
// Finish (slot 9): unless a capture is recording, E_FAIL; else the recording
// flag cleared, the monitor told the capture ended (an empty notification)
// and the records' second words cleared; E_OUTOFMEMORY when the recorder
// failed on the way, else 0.
uint32_t FinishCaptureRecorder(Guest& g, uint32_t recorder);
// Start (slot 10): the progress block's GPU address kept, the counters
// cleared, the state flags (bits 26-31) cleared.
void StartCaptureRecorder(uint32_t recorder, uint32_t progress_block);

}  // namespace present
}  // namespace renderer::device
