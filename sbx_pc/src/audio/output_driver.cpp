// The audio output's side of the kernel (output_driver.h).
//
// The render driver imports: XAudio's driver object and XAudio's mixer (the
// category volume calls) reach them. The answers: statuses, handles
// (0x41550000 + the client's index) and the words written as the console's
// kernel gives them; a handle that names no client logs once and answers
// success, and a ninth client is refused with STATUS_UNSUCCESSFUL.

#include "audio/output_driver.h"

#include "audio/output.h"
#include "base/log.h"

#include "game/guest_types.h"
#include "game/memory.h"
#include "guest.h"
#include "guest/kernel/handles.h"
#include "guest/kernel/imports.h"
#include "guest/kernel/thread_link.h"
#include "guest/kernel/threads.h"
#include "guest/memory.h"
#include "system/call_table.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <thread>

namespace audio::driver {
namespace {

constexpr uint32_t kStatusSuccess = 0;
constexpr uint32_t kStatusUnsuccessful = 0xC0000001;
constexpr uint32_t kInvalidArgument = 0x80070057;  // E_INVALIDARG

// The mixer thread's stack: 128 KB.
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

// A client's mixer (an indirect call), through SBX's call table.
void CallMixer(guest::Guest& g, uint32_t callback, uint32_t argument_word) {
  if (const sbx::call_table::Entry* entry = sbx::call_table::Find(callback)) {
    g.SetArguments(argument_word);
    entry->function(g.ctx, g.base);
    return;
  }
  SBX_LOG_ERROR("native audio: the mixer at 0x{:08X} has no function; the game can't go on",
                callback);
  std::abort();
}

bool StartMixerThread() {
  namespace threads = guest::kernel::threads;
  threads::CreateParameters parameters;
  parameters.base = guest::SbxMemory()->base();
  parameters.stack_size = kMixerStackSize;
  parameters.host_entry = [](PPCContext& ctx, uint8_t* base) {
    guest::Guest g(ctx, base);
    Output::Get().RunMixer([&](uint32_t callback, uint32_t argument_word) {
      CallMixer(g, callback, argument_word);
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
  // A microsecond's sleep: XAudio's mixer asks every frame.
  std::this_thread::sleep_for(std::chrono::microseconds(1));
  *mask = 0;
  return kStatusSuccess;
}

float VoiceCategoryVolume(uint32_t) { return 1.0f; }

void OpenWithGuestThread() { Output::Get().Open(StartMixerThread); }

}  // namespace audio::driver
