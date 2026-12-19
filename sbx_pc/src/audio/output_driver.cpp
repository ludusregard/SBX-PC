// The audio output's side of the kernel (output_driver.h).
//
// The render driver imports: XAudio's driver object (native_audio.cpp) and
// XAudio's mixer (the category volume calls) reach them. With the setting on
// SBX answers each as ReXGlue v0.10.0 does (xboxkrnl_audio.cpp): the same
// statuses, handles (0x41550000 + the client's index) and words written. Two
// cases differ, where ReXGlue's answer isn't defined: a handle that names no
// client (ReXGlue dereferences a null driver) logs once and answers success,
// and a ninth client (ReXGlue indexes before its table) is refused with
// STATUS_UNSUCCESSFUL. With the setting off ReXGlue answers, found once by
// name (the kernel imports' way, guest/kernel/imports.h).

#include "audio/output_driver.h"

#include "audio/output.h"
#include "base/log.h"
#include "base/settings.h"

#ifdef SBX_KERNEL_IMPORTS
#include "game/memory.h"
#include "guest.h"
#include "guest/kernel/handles.h"
#include "guest/kernel/imports.h"
#include "guest/kernel/thread_link.h"
#include "guest/kernel/threads.h"
#ifdef SBX_OWN_MAIN
#include "guest/memory.h"
#endif
#include "system/call_table.h"

#include <rex/system/xmemory.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <thread>
#endif

#ifdef SBX_KERNEL_IMPORTS

SBX_SETTING_BOOL(sbx_audio_output, false, "Overrides", "System",
                 "SBX's audio output answers the render driver calls (no SDK audio system, no "
                 "SDK XMA decoder); with sbx_kernel_threads its mixer runs on a guest thread of "
                 "SBX's.",
                 sbx::kRestart);

namespace audio::driver {
namespace {

constexpr uint32_t kStatusSuccess = 0;
constexpr uint32_t kStatusUnsuccessful = 0xC0000001;
constexpr uint32_t kInvalidArgument = 0x80070057;  // E_INVALIDARG

// The SDK's audio thread had a 128 KB stack.
constexpr uint32_t kMixerStackSize = 128 * 1024;

// The guest thread's handle, released at the end.
std::atomic<uint32_t> mixer_thread_handle{0};

void NoteUnknownHandle(const char* call, uint32_t handle) {
  static std::atomic<bool> noted{false};
  if (!noted.exchange(true)) {
    SBX_LOG_WARN("native audio: {} for driver handle {:08X}, which names no client", call,
                 handle);
  }
}

// A client's mixer, through SBX's call table where it has the address, else
// ReXGlue's function table.
void CallMixer(PPCContext& ctx, uint8_t* base, uint32_t callback, uint32_t argument_word) {
  ctx.r3.u64 = argument_word;
  if (const sbx::call_table::Entry* entry = sbx::call_table::Find(callback)) {
    entry->function(ctx, base);
    return;
  }
  if (PPCFunc* function = guest::kernel::thread_link::SdkFunction(callback)) {
    function(ctx, base);
    return;
  }
  SBX_LOG_ERROR("native audio: the mixer at 0x{:08X} has no function; the game can't go on",
                callback);
  std::abort();
}

bool StartMixerThread() {
  namespace threads = guest::kernel::threads;
  threads::CreateParameters parameters;
#ifdef SBX_OWN_MAIN
  parameters.base = guest::SbxMemory()->base();
#else
  parameters.base = game::memory::GuestMemory()->virtual_membase();
#endif
  parameters.stack_size = kMixerStackSize;
  parameters.host_entry = [](PPCContext& ctx, uint8_t* base) {
    Output::Get().RunMixer([&](uint32_t callback, uint32_t argument_word) {
      CallMixer(ctx, base, callback, argument_word);
    });
    ctx.r3.u64 = 0;
  };
  const threads::Created created = threads::Create(parameters);
  if (created.status != kStatusSuccess) {
    SBX_LOG_ERROR("native audio: the mixer's guest thread wasn't made (status {:08X})",
                  created.status);
    return false;
  }
  mixer_thread_handle.store(created.handle);
  SBX_LOG_INFO("native audio: the mixer runs on guest thread {}", created.thread_id);
  return true;
}

}  // namespace

bool On() {
  static const bool on = [] {
    const bool value = SBX_GET(sbx_audio_output);
    if (value) {
      SBX_LOG_INFO("native audio: SBX's output answers the render driver calls");
    }
    return value;
  }();
  return on;
}

bool MixerOnGuestThread() {
  static const bool on_guest_thread = [] {
    if (!On()) {
      return false;
    }
    if (!guest::kernel::threads::On()) {
      SBX_LOG_INFO("native audio: sbx_kernel_threads is off; the mixer runs on the SDK's thread");
      return false;
    }
    return true;
  }();
  return on_guest_thread;
}

uint32_t RegisterClient(uint32_t callback, uint32_t callback_argument, uint32_t* handle) {
  if (callback == 0) {
    return kInvalidArgument;
  }
  const int index = Output::Get().Register(callback, callback_argument);
  if (index < 0) {
    return kStatusUnsuccessful;
  }
  *handle = kHandleBase | uint32_t(index);
  return kStatusSuccess;
}

uint32_t UnregisterClient(uint32_t handle) {
  if (!Output::Get().Unregister(handle & 0xFFFF)) {
    NoteUnknownHandle("unregister", handle);
  }
  return kStatusSuccess;
}

uint32_t SubmitFrame(uint32_t handle, uint32_t samples) {
  if (!Output::Get().Submit(handle & 0xFFFF, samples)) {
    NoteUnknownHandle("a frame", handle);
  }
  return kStatusSuccess;
}

uint32_t VoiceCategoryVolumeChangeMask(uint32_t, uint32_t* mask) {
  // ReXGlue sleeps a microsecond here (XAudio's mixer asks every frame).
  std::this_thread::sleep_for(std::chrono::microseconds(1));
  *mask = 0;
  return kStatusSuccess;
}

float VoiceCategoryVolume(uint32_t) { return 1.0f; }

void OpenWithGuestThread() { Output::Get().Open(StartMixerThread); }

void CloseGuestThread() {
  if (!Output::Get().Close(std::chrono::milliseconds(500))) {
    // An SBX thread can't be ended from outside; the process ends with it.
    SBX_LOG_WARN("native audio: the mixer didn't return within 500 ms; left running");
  }
  if (const uint32_t handle = mixer_thread_handle.exchange(0)) {
    guest::kernel::handles::Release(handle);
  }
  Output::Get().UnregisterAll();
}

}  // namespace audio::driver

// --- The imports ---

namespace {

using audio::driver::On;

// XAudioRegisterRenderDriverClient(record, handle out): the record holds the
// mixer's address and its argument.
void RegisterAnswer(PPCContext& ctx, uint8_t* base) {
  const uint32_t record = ctx.r3.u32;
  const uint32_t handle_out = ctx.r4.u32;
  if (record == 0) {
    ctx.r3.u64 = audio::driver::kInvalidArgument;
    return;
  }
  uint32_t handle = 0;
  const uint32_t status = audio::driver::RegisterClient(
      guest::LoadU32(base, record), guest::LoadU32(base, record + 4), &handle);
  if (status == 0) {
    guest::StoreU32(base, handle_out, handle);
  }
  ctx.r3.u64 = status;
}

// XAudioUnregisterRenderDriverClient(handle).
void UnregisterAnswer(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = audio::driver::UnregisterClient(ctx.r3.u32);
}

// XAudioSubmitRenderDriverFrame(handle, samples).
void SubmitAnswer(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = audio::driver::SubmitFrame(ctx.r3.u32, ctx.r4.u32);
}

// XAudioGetVoiceCategoryVolumeChangeMask(handle, mask out).
void ChangeMaskAnswer(PPCContext& ctx, uint8_t* base) {
  uint32_t mask = 0;
  const uint32_t status = audio::driver::VoiceCategoryVolumeChangeMask(ctx.r3.u32, &mask);
  guest::StoreU32(base, ctx.r4.u32, mask);
  ctx.r3.u64 = status;
}

// XAudioGetVoiceCategoryVolume(category, volume out).
void CategoryVolumeAnswer(PPCContext& ctx, uint8_t* base) {
  guest::StoreFloat(base, ctx.r4.u32, audio::driver::VoiceCategoryVolume(ctx.r3.u32));
  ctx.r3.u64 = audio::driver::kStatusSuccess;
}

}  // namespace

// Defines __imp__<name>: SBX's answer with the setting on, ReXGlue's
// otherwise; the measure build counts the call first (as SBX_KERNEL_IMPORT).
#ifdef SBX_MEASURE
#define SBX_AUDIO_IMPORT(name, answer)                                               \
  extern "C" void __imp__##name(PPCContext& __restrict ctx, uint8_t* base) {         \
    static constinit ::measure::ImportEntry sbx_entry{#name};                        \
    ::guest::kernel::ImportFunction* sdk = ::measure::ImportCalled(sbx_entry, ctx);  \
    if (On()) {                                                                      \
      answer(ctx, base);                                                             \
      return;                                                                        \
    }                                                                                \
    sdk(ctx, base);                                                                  \
  }
#else
#define SBX_AUDIO_IMPORT(name, answer)                                         \
  extern "C" void __imp__##name(PPCContext& __restrict ctx, uint8_t* base) {   \
    static constinit ::guest::kernel::SdkImport sbx_sdk{#name};                \
    if (On()) {                                                                \
      answer(ctx, base);                                                       \
      return;                                                                  \
    }                                                                          \
    sbx_sdk.Get()(ctx, base);                                                  \
  }
#endif

SBX_AUDIO_IMPORT(XAudioRegisterRenderDriverClient, RegisterAnswer)
SBX_AUDIO_IMPORT(XAudioUnregisterRenderDriverClient, UnregisterAnswer)
SBX_AUDIO_IMPORT(XAudioSubmitRenderDriverFrame, SubmitAnswer)
SBX_AUDIO_IMPORT(XAudioGetVoiceCategoryVolumeChangeMask, ChangeMaskAnswer)
SBX_AUDIO_IMPORT(XAudioGetVoiceCategoryVolume, CategoryVolumeAnswer)

#else  // !SBX_KERNEL_IMPORTS

namespace audio::driver {

bool On() { return false; }
bool MixerOnGuestThread() { return false; }
uint32_t RegisterClient(uint32_t, uint32_t, uint32_t*) { return 0xC0000001; }
uint32_t UnregisterClient(uint32_t) { return 0; }
uint32_t SubmitFrame(uint32_t, uint32_t) { return 0; }
uint32_t VoiceCategoryVolumeChangeMask(uint32_t, uint32_t* mask) {
  *mask = 0;
  return 0;
}
float VoiceCategoryVolume(uint32_t) { return 1.0f; }
void OpenWithGuestThread() {}
void CloseGuestThread() {}

}  // namespace audio::driver

#endif  // SBX_KERNEL_IMPORTS
