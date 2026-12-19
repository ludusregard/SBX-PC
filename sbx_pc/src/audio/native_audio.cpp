// The game's render driver and the audio output's place in the SDK's runtime.
//
// XAudio hands each mixed frame to its render driver object, whose three
// functions are here: Register sub_8244D0A0, Submit sub_8244D128 (with the
// buffer's description, sub_82448738), Destroy sub_8244D188. SBX's output
// (audio/output.h) plays the frames.
//
// - --sbx_audio_output on (audio/output_driver.h): the driver's functions are
//   the game's own, in C++, calling the render driver imports as SBX answers
//   them (exact to ReXGlue's answers). No SDK audio system and no SDK XMA
//   decoder: the runtime holds only a hook that opens and closes the output.
//   With --sbx_kernel_threads the mixer runs on a guest thread of SBX's, else
//   on the SDK's host thread through the SDK's dispatch.
// - Off: as before, an SDK audio system (SbxAudioSystem) owns the output: the
//   SDK's XMA decoder set up and shut down (it has nothing to do: XMA is
//   SBX's), the mixer on the SDK's host thread, and the driver's functions
//   calling the output directly with handles of SBX's own (0x5342xxxx).
//
// When the game's XAudio isn't started (--native_audio_cars with the cues and
// voice chat native), SBX's own client makes every frame (StartHostOutput).
// See docs/audio.md, "XAudio and the output".

#include "audio/native_audio.h"

#include "audio/output.h"
#include "audio/output_driver.h"
#include "base/log.h"
#include "game/guest_types.h"

#include "guest.h"

#include <rex/audio/audio_driver.h>
#include <rex/audio/audio_system.h>
#include <rex/audio/xma/decoder.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xthread.h>
#include <rex/thread.h>

#include <chrono>
#include <memory>

namespace native_audio {
namespace {

using rex::X_STATUS;
using guest::u32_be;

// --- The render driver object ---

// The library's driver object (its vtables at +0 and +4: the client
// interface the mixer calls).
struct RenderDriver {
  u32_be vtable;
  u32_be client_vtable;
  u32_be unknown_8;
  u32_be callback_argument;  // the mixer callback's argument
  u32_be handle;             // the render driver handle, 0 when none
};
GUEST_OFFSET(RenderDriver, client_vtable, 4);
GUEST_OFFSET(RenderDriver, callback_argument, 12);
GUEST_OFFSET(RenderDriver, handle, 16);

// The driver's vtables as Destroy leaves them (read-only image data).
// reach: unused with native_audio_cars, native_audio_runtime, native_voice (only from sub_8244D188)
constexpr uint32_t kRenderDriverVtable = 0x820478FC;
// reach: unused with native_audio_cars, native_audio_runtime, native_voice (only from sub_8244D188)
constexpr uint32_t kRenderDriverClientVtable = 0x820478E0;
// reach: unused with native_audio_cars, native_audio_runtime, native_voice (only from sub_8244D188)
constexpr uint32_t kDriverClientBaseVtable = 0x82047590;

// A mixed buffer: the library hands its interface, 8 bytes into the object.
struct MixBuffer {
  u32_be unknown_0[5];
  u32_be format[2];  // copied out by its description
  u32_be samples;    // the frame's samples (guest)
};
GUEST_OFFSET(MixBuffer, format, 20);
GUEST_OFFSET(MixBuffer, samples, 28);
constexpr uint32_t kMixBufferInterface = 8;

// What sub_82448738 copies out of a buffer (a record in guest memory).
struct MixBufferDescription {
  u32_be format[2];
  u32_be samples;
};
GUEST_SIZE(MixBufferDescription, 12);

// --- The SDK's host thread for the mixer ---

// The mixer on a host thread the SDK's kernel makes, calling the game's mixer
// through the SDK's dispatch.
class SdkMixerThread {
 public:
  void Start(rex::system::KernelState* kernel_state,
             rex::runtime::FunctionDispatcher* function_dispatcher) {
    thread_ = rex::system::object_ref<rex::system::XHostThread>(new rex::system::XHostThread(
        kernel_state, 128 * 1024, 0, [this, function_dispatcher]() {
          auto* thread_state = thread_->thread_state();
          audio::Output::Get().RunMixer([&](uint32_t callback, uint32_t argument_word) {
            uint64_t args[] = {argument_word};
            function_dispatcher->Execute(thread_state, callback, args, 1);
          });
          return 0;
        }));
    thread_->set_name("SBX Audio");
    thread_->Create();
  }

  // Stops the mixer; the thread is ended when it doesn't return in time.
  void Stop() {
    const auto wait = std::chrono::milliseconds(500);
    const bool returned = audio::Output::Get().Close(wait);
    if (thread_) {
      rex::thread::Thread* host_thread = thread_->thread();
      const bool exited = returned && host_thread &&
                          rex::thread::Wait(host_thread, false, wait) ==
                              rex::thread::WaitResult::kSuccess;
      if (!exited) {
        SBX_LOG_WARN("native audio: thread didn't exit within 500 ms; terminating");
        thread_->Terminate(0);
      }
      thread_.reset();
    }
    audio::Output::Get().UnregisterAll();
  }

 private:
  rex::system::object_ref<rex::system::XHostThread> thread_;
};

// --- Setting off: the SDK's audio system ---

// Driver handles SBX gives the game with the setting off (kept at its driver
// object's handle).
constexpr uint32_t kSbxHandleBase = 0x53420000;  // 'SB'

class SbxAudioSystem;
SbxAudioSystem* g_system = nullptr;

class SbxAudioSystem : public rex::audio::AudioSystem {
 public:
  explicit SbxAudioSystem(rex::runtime::FunctionDispatcher* function_dispatcher)
      : AudioSystem(function_dispatcher) {}

  ~SbxAudioSystem() override {
    if (g_system == this) {
      g_system = nullptr;
    }
  }

  static std::unique_ptr<rex::system::IAudioSystem> Create(
      rex::runtime::FunctionDispatcher* function_dispatcher) {
    return std::make_unique<SbxAudioSystem>(function_dispatcher);
  }

  // The SDK's XMA decoder as the base class sets it up, and our thread in
  // place of its Audio Worker.
  X_STATUS Setup(rex::system::KernelState* kernel_state) override {
    X_STATUS result = xma_decoder_->Setup(kernel_state);
    if (result) {
      return result;
    }
    audio::Output::Get().Open();
    thread_.Start(kernel_state, function_dispatcher());
    g_system = this;
    running_ = true;
    return X_STATUS_SUCCESS;
  }

  void Shutdown() override {
    if (!running_) {
      return;
    }
    running_ = false;
    // The XMA decoder first, as the SDK does: its worker can stall in FFmpeg.
    if (xma_decoder_) {
      xma_decoder_->Shutdown();
    }
    thread_.Stop();
  }

 protected:
  // Not used: the game's driver object calls the output, not the kernel's
  // XAudioRegisterRenderDriverClient.
  X_STATUS CreateDriver(size_t index, rex::thread::Semaphore*,
                        rex::audio::AudioDriver**) override {
    SBX_LOG_ERROR("native audio: the SDK's render driver was asked for (client {})", index);
    return X_STATUS_NOT_IMPLEMENTED;
  }
  void DestroyDriver(rex::audio::AudioDriver*) override {}

 private:
  bool running_ = false;
  SdkMixerThread thread_;
};

bool IsSbxHandle(uint32_t handle) { return (handle & 0xFFFF0000) == kSbxHandleBase; }

void UnregisterSbxHandle(uint32_t handle) {
  if (!IsSbxHandle(handle) || (handle & 0xFFFF) >= audio::kOutputClients) {
    SBX_LOG_ERROR("native audio: unregistering unknown driver handle {:08X}", handle);
    return;
  }
  audio::Output::Get().Unregister(handle & 0xFFFF);
}

// AudioRenderDriver::Register with the setting off: the output directly,
// with SBX's handles. 0 (S_OK), or E_FAIL when the client didn't open.
uint32_t RegisterSbxClient(RenderDriver* driver, uint32_t callback) {
  if (driver->handle != 0) {
    UnregisterSbxHandle(driver->handle);
    driver->handle = 0;
  }
  if (callback == 0) {
    return 0;
  }
  const int index = audio::Output::Get().Register(callback, driver->callback_argument);
  driver->handle = index >= 0 ? (kSbxHandleBase | uint32_t(index)) : 0;
  return driver->handle != 0 ? 0 : 0x80004005;  // E_FAIL
}

// --- Setting on: the output's hook in the runtime ---

// The runtime's audio slot, holding nothing of the SDK's audio: it opens the
// output when the runtime starts and closes it when the runtime ends. Goes
// with the runtime (the cut's step 6).
class OutputHook : public rex::system::IAudioSystem {
 public:
  explicit OutputHook(rex::runtime::FunctionDispatcher* function_dispatcher)
      : function_dispatcher_(function_dispatcher) {}

  X_STATUS Setup(rex::system::KernelState* kernel_state) override {
    if (audio::driver::MixerOnGuestThread()) {
      audio::driver::OpenWithGuestThread();
    } else {
      audio::Output::Get().Open();
      sdk_thread_ = std::make_unique<SdkMixerThread>();
      sdk_thread_->Start(kernel_state, function_dispatcher_);
    }
    running_ = true;
    return X_STATUS_SUCCESS;
  }

  void Shutdown() override {
    if (!running_) {
      return;
    }
    running_ = false;
    if (sdk_thread_) {
      sdk_thread_->Stop();
      sdk_thread_.reset();
    } else {
      audio::driver::CloseGuestThread();
    }
  }

 private:
  rex::runtime::FunctionDispatcher* function_dispatcher_;
  std::unique_ptr<SdkMixerThread> sdk_thread_;
  bool running_ = false;
};

// --- The render driver's functions (setting on) ---

// sub_82448738: a buffer's description from its interface (0 reads the
// object at 0, as the library does). Always succeeds.
MixBufferDescription DescribeMixBuffer(uint32_t buffer) {
  const uint32_t object = buffer != 0 ? buffer - kMixBufferInterface : 0;
  const MixBuffer* mix = reinterpret_cast<const MixBuffer*>(guest::Host(object));
  MixBufferDescription description;
  description.format[0] = mix->format[0];
  description.format[1] = mix->format[1];
  description.samples = mix->samples;
  return description;
}

// AudioRenderDriver::Register (sub_8244D0A0): the client the driver had goes,
// then a new one for `callback` (none for 0). The render driver calls' status.
uint32_t RegisterDriverClient(RenderDriver* driver, uint32_t callback) {
  uint32_t status = 0;
  if (driver->handle != 0) {
    status = audio::driver::UnregisterClient(driver->handle);
    if (int32_t(status) < 0) {
      return status;
    }
    driver->handle = 0;
  }
  if (callback != 0) {
    uint32_t handle = 0;
    status = audio::driver::RegisterClient(callback, driver->callback_argument, &handle);
    if (status == 0) {
      driver->handle = handle;
    }
  }
  return status;
}

// AudioRenderDriver::Submit (sub_8244D128): the buffer's frame to the client.
uint32_t SubmitDriverFrame(const RenderDriver* driver, uint32_t buffer) {
  const MixBufferDescription description = DescribeMixBuffer(buffer);
  return audio::driver::SubmitFrame(driver->handle, description.samples);
}

// AudioRenderDriver::Destroy (sub_8244D188): the client goes; the client
// interface's vtable is left as its base class's.
void DestroyDriver(RenderDriver* driver) {
  driver->vtable = kRenderDriverVtable;
  driver->client_vtable = kRenderDriverClientVtable;
  if (driver->handle != 0 && int32_t(audio::driver::UnregisterClient(driver->handle)) >= 0) {
    driver->handle = 0;
  }
  driver->client_vtable = kDriverClientBaseVtable;
}

}  // namespace

void Configure(rex::RuntimeConfig& config) {
  if (audio::driver::On()) {
    config.audio_factory = [](rex::runtime::FunctionDispatcher* function_dispatcher)
        -> std::unique_ptr<rex::system::IAudioSystem> {
      return std::make_unique<OutputHook>(function_dispatcher);
    };
    return;
  }
  config.audio_factory = REX_AUDIO_BACKEND(SbxAudioSystem);
}

bool StartHostOutput() { return audio::Output::Get().StartHostOutput(); }

}  // namespace native_audio

using native_audio::g_system;
using native_audio::RenderDriver;

// AudioRenderDriver::Register (sub_8244D0A0): r3 = the driver, r4 = the
// mixer callback (0 only unregisters). The driver's four functions run only
// inside XAudio, not started with the cues, the cars and voice chat SBX's.
extern "C" REX_FUNC(sub_8244D0A0) {  // reach: unused with native_audio_cars, native_audio_runtime, native_voice
  REX_FUNC_PROLOGUE();
  RenderDriver* driver = guest::At<RenderDriver>(ctx.r3.u32);
  if (audio::driver::On()) {
    ctx.r3.u64 = native_audio::RegisterDriverClient(driver, ctx.r4.u32);
    return;
  }
  if (!g_system) {
    __imp__sub_8244D0A0(ctx, base);
    return;
  }
  ctx.r3.u64 = native_audio::RegisterSbxClient(driver, ctx.r4.u32);
}

// AudioRenderDriver::Submit (sub_8244D128): r3 = the driver, r4 = the mixed
// buffer.
extern "C" REX_FUNC(sub_8244D128) {  // reach: unused with native_audio_cars, native_audio_runtime, native_voice
  REX_FUNC_PROLOGUE();
  const RenderDriver* driver = guest::At<RenderDriver>(ctx.r3.u32);
  if (audio::driver::On()) {
    ctx.r3.u64 = native_audio::SubmitDriverFrame(driver, ctx.r4.u32);
    return;
  }
  if (!g_system) {
    __imp__sub_8244D128(ctx, base);
    return;
  }
  // Setting off, as before: the buffer's description (sub_82448738) on the
  // original's frame.
  guest::StackFrame frame(ctx, 112);
  ctx.r3.u64 = ctx.r4.u64;
  ctx.r4.u64 = frame.Local(80);
  sub_82448738(ctx, base);
  if (ctx.r3.s32 < 0) {
    return;
  }
  const uint32_t handle = driver->handle;
  if (!native_audio::IsSbxHandle(handle) || (handle & 0xFFFF) >= audio::kOutputClients) {
    SBX_LOG_ERROR("native audio: frame for unknown driver handle {:08X}", handle);
  } else {
    const auto* description = guest::At<native_audio::MixBufferDescription>(frame.Local(80));
    audio::Output::Get().Submit(handle & 0xFFFF, description->samples);
  }
  ctx.r3.u64 = 0;
}

// AudioRenderDriver::Destroy (sub_8244D188): r3 = the driver, returned.
extern "C" REX_FUNC(sub_8244D188) {  // reach: unused with native_audio_cars, native_audio_runtime, native_voice
  REX_FUNC_PROLOGUE();
  RenderDriver* driver = guest::At<RenderDriver>(ctx.r3.u32);
  if (audio::driver::On()) {
    native_audio::DestroyDriver(driver);
    return;
  }
  // Setting off: clears SBX's handle first so the original doesn't pass it
  // to XAudioUnregisterRenderDriverClient.
  if (g_system && native_audio::IsSbxHandle(driver->handle)) {
    native_audio::UnregisterSbxHandle(driver->handle);
    driver->handle = 0;
  }
  __imp__sub_8244D188(ctx, base);
}

// XAudio's buffer description (sub_82448738): r3 = the buffer's interface,
// r4 = the description out. Reached from the render driver's Submit and
// XAudio's effects.
extern "C" REX_FUNC(sub_82448738) {  // reach: unused with native_audio_cars, native_audio_runtime, native_voice
  REX_FUNC_PROLOGUE();
  if (!audio::driver::On()) {
    __imp__sub_82448738(ctx, base);
    return;
  }
  *guest::At<native_audio::MixBufferDescription>(ctx.r4.u32) =
      native_audio::DescribeMixBuffer(ctx.r3.u32);
  ctx.r3.u64 = 0;
}
