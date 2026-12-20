// The audio output's side of the kernel (output_driver.cpp): the five render
// driver imports XAudio calls, answered by SBX's output, and the output's
// mixer on a guest thread of SBX's kernel. No native code calls the render
// driver answers now: the game's XAudio isn't started (SBX's cues, cars and
// voice chat drive the output).

#pragma once

#include <cstdint>

namespace audio::driver {

// The handles the render driver calls give and take: the client's index in
// the low half.
constexpr uint32_t kHandleBase = 0x41550000;

// XAudioRegisterRenderDriverClient: a client for the mixer `callback` with
// its argument; the handle in `handle` on success. A status.
uint32_t RegisterClient(uint32_t callback, uint32_t callback_argument, uint32_t* handle);
// XAudioUnregisterRenderDriverClient. A status (always success).
uint32_t UnregisterClient(uint32_t handle);
// XAudioSubmitRenderDriverFrame: the client's mixed frame at `samples`
// (guest). A status (always success).
uint32_t SubmitFrame(uint32_t handle, uint32_t samples);
// XAudioGetVoiceCategoryVolumeChangeMask: no category's volume changes
// (the mask is 0). A status (always success).
uint32_t VoiceCategoryVolumeChangeMask(uint32_t handle, uint32_t* mask);
// XAudioGetVoiceCategoryVolume: every category at full volume.
float VoiceCategoryVolume(uint32_t category);

// Opens the output (app/main.cpp); the mixer's guest thread starts at the
// first registration.
void OpenWithGuestThread();

}  // namespace audio::driver
