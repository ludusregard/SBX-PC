// The audio output's side of the kernel (--sbx_audio_output, output_driver.cpp):
// the five render driver imports XAudio calls, answered by SBX's output as
// ReXGlue v0.10.0 answers them, and the output's mixer on a guest thread of
// SBX's kernel (with --sbx_kernel_threads). Built with SBX's kernel imports
// only (CMake SBX_KERNEL_IMPORTS); without them the setting is absent and
// On() is false.

#pragma once

#include <cstdint>

namespace audio::driver {

// --sbx_audio_output, read once.
bool On();
// On(), and SBX makes the game's threads: the mixer runs on SBX's guest
// thread, made at the first registration. Otherwise the SDK's host thread
// runs it (native_audio.cpp).
bool MixerOnGuestThread();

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

// The output's start and end with the setting on (native_audio.cpp's runtime
// hook calls them): opens the output (the guest thread starts at the first
// registration) and stops it, the thread's handle released.
void OpenWithGuestThread();
void CloseGuestThread();

}  // namespace audio::driver
