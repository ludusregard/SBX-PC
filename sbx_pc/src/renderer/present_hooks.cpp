// The graphics library's present path (device_present.h), answered by
// renderer::device: the shader register split, the present interval's wait
// and its callback, Swap and the display mode, gamma, scaler and statistics
// code under it, whose GPU commands are written as the library writes them.
// The adapters
// only take the arguments: r3 the device (the callback's argument), then the
// call's own.

#include "renderer/device_present.h"

#include "base/settings.h"


namespace {

namespace present = renderer::device::present;


}  // namespace

#define SBX_DEVICE_PRESENT_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                  \
  guest::Guest g(ctx, base);

// SetShaderGprAllocation: r4 the mode, r5 the vertex shaders' registers, r6
// the pixel shaders'.
extern "C" GUEST_FUNC(sub_822A6008) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  present::SetShaderGprAllocation(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// The present interval's wait.
extern "C" GUEST_FUNC(sub_8229DD58) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  present::WaitForPresentInterval(g, ctx.r3.u32);
}

// Its interrupt callback: r3 the interval and threshold.
extern "C" GUEST_FUNC(sub_8229DCC8) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  present::PresentIntervalReached(g, ctx.r3.u32);
}

// --- Swap (D11) ---

// Swap: r4 the front buffer texture, r5 the scaler parameters (0 for none).
extern "C" GUEST_FUNC(sub_8229DEC8) {
  SBX_DEVICE_PRESENT_FALLBACK(sub_8229DEC8)
  present::Swap(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// The draw state set again: r4 nonzero keeps the tile masks.
extern "C" GUEST_FUNC(sub_822A1268) {
  SBX_DEVICE_PRESENT_FALLBACK(sub_822A1268)
  present::ResetDrawState(g, ctx.r3.u32, ctx.r4.u32);
}

// The render backend's control bits: r4 the value.
extern "C" GUEST_FUNC(sub_822991F8) {
  SBX_DEVICE_PRESENT_FALLBACK(sub_822991F8)
  present::SetBackendControl(g, ctx.r3.u32, ctx.r4.u32);
}

// EDRAM retraining: r4 the kernel's index, r5 the worker first.
extern "C" GUEST_FUNC(sub_822AEA78) {
  SBX_DEVICE_PRESENT_FALLBACK(sub_822AEA78)
  ctx.r3.u64 = present::RetrainEdram(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// A video mode's scaler: r4 the scaler parameters.
extern "C" GUEST_FUNC(sub_822B09D8) {
  SBX_DEVICE_PRESENT_FALLBACK(sub_822B09D8)
  present::SetVideoScaler(g, ctx.r3.u32, ctx.r4.u32);
}

// --- The capture recorder's virtual functions (a graphics monitor's capture) ---

// Release: r4 the flags (bit 0 deletes the object). Returns the recorder.
extern "C" GUEST_FUNC(sub_822B26F0) {
  SBX_DEVICE_PRESENT_FALLBACK(sub_822B26F0)
  ctx.r3.u64 = present::ReleaseCaptureRecorder(g, ctx.r3.u32, ctx.r4.u32);
}

// Finish: r4 (the front buffer's fetch constant) isn't read.
extern "C" GUEST_FUNC(sub_822B24B0) {
  SBX_DEVICE_PRESENT_FALLBACK(sub_822B24B0)
  ctx.r3.u64 = present::FinishCaptureRecorder(g, ctx.r3.u32);
}

// Start: r4 the progress block's GPU address. r3 is left as it came.
extern "C" GUEST_FUNC(sub_822B1BA0) {
  SBX_DEVICE_PRESENT_FALLBACK(sub_822B1BA0)
  present::StartCaptureRecorder(ctx.r3.u32, ctx.r4.u32);
}
