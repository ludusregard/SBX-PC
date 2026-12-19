// The video imports the game's graphics library calls (Vd*), answered by SBX
// in the build with SBX's own main() (CMake SBX_OWN_MAIN), where ReXGlue's
// kernel isn't made. Each answer is what ReXGlue's kernel gave with no GPU of
// its own (SBX's renderer draws from the game's commands): the display is the
// console's 1280 x 720 at 60 Hz (video.h), the engine, interrupt and ring
// buffer calls change nothing, and the swap writes its packet into the ring as
// ReXGlue's did.

#include "base/log.h"
#include "game/guest_types.h"
#include "guest.h"
#include "guest/kernel/video.h"
#include "guest/memory.h"

#include <atomic>
#include <cstdint>
#include <cstring>

namespace guest::kernel {

namespace {

// The display gamma: BT.709 (a TV's); the power is for kind 3.
constexpr uint32_t kGammaKind = 2;
constexpr float kGammaPower = 2.22222233f;

// VdQueryVideoFlags' bits.
constexpr uint32_t kFlagWidescreen = 1;
constexpr uint32_t kFlagWidth1024 = 2;
constexpr uint32_t kFlagWidth1920 = 4;

// What VdGetSystemCommandBuffer hands out: 0x94 zero bytes with a mark in the
// first word, and a second mark.
constexpr uint32_t kSystemCommandBufferBytes = 0x94;
constexpr uint32_t kSystemCommandBufferMark = 0xBEEF0000;
constexpr uint32_t kSystemCommandBufferMark2 = 0xBEEF0001;

// The scaler's command buffer: no-op words, as many as asked for.
constexpr uint32_t kScalerNoOperation = 0x80000000;

// The swap's packet in the ring: the front buffer's texture fetch constant
// (6 words to the first fetch register), then a swap command with the front
// buffer's physical address and size; the rest of its 64 words no-ops.
constexpr uint32_t kSwapWords = 64;
constexpr uint32_t kFetchRegister = 0x4800;  // SHADER_CONSTANT_FETCH_00_0
constexpr uint32_t kFetchWords = 6;
constexpr uint32_t kSwapOpcode = 0x64;
constexpr uint32_t kSwapSignature = 0x53574150;  // "SWAP"
constexpr uint32_t kSwapArguments = 4;
constexpr uint32_t kNoOperation = 2u << 30;
// The fetch constant's second word holds the base address's top 20 bits.
constexpr uint32_t kFetchAddressMask = 0xFFFFF000;

constexpr uint32_t RegisterWrite(uint32_t index, uint32_t count) {
  return ((count - 1) & 0x3FFF) << 16 | (index & 0x7FFF);
}
constexpr uint32_t Command(uint32_t opcode, uint32_t count) {
  return 3u << 30 | ((count - 1) & 0x3FFF) << 16 | (opcode & 0x7F) << 8;
}

// Persisting the display hands out 64 bytes of 16 MB physical pages with no
// access (the game frees them with MmFreePhysicalMemory).
constexpr uint32_t kPersistBytes = 64;
constexpr uint32_t kPersistAlignment = 32;
constexpr uint32_t kSixteenMegabytePages = 16 * 1024 * 1024;

u32_be& Word(uint32_t address) { return *At<u32_be>(address); }

// The arguments past the eighth are on the caller's stack.
uint32_t StackArgument(const PPCContext& ctx, uint32_t index) {
  return Word(ctx.r1.u32 + 0x54 + (index - 8) * 8);
}

void GetDisplayGamma(uint32_t kind, uint32_t power) {
  Word(kind) = kGammaKind;
  *At<f32_be>(power) = kGammaPower;
}

void GetDisplayInformation(uint32_t address) {
  std::memset(Host(address), 0, sizeof(DisplayInformation));
  DisplayInformation* info = At<DisplayInformation>(address);
  info->front_buffer_width = uint16_t(kVideoWidth);
  info->front_buffer_height = uint16_t(kVideoHeight);
  info->scaler_source_right = kVideoWidth;
  info->scaler_source_bottom = kVideoHeight;
  info->scaled_output_width = kVideoWidth;
  info->scaled_output_height = kVideoHeight;
  info->horizontal_filter_type = 1;
  info->vertical_filter_type = 1;
  info->overscan_left = uint16_t(kVideoWidth / 4);
  info->overscan_top = uint16_t(kVideoHeight / 4);
  info->overscan_right = uint16_t(kVideoWidth / 4);
  info->overscan_bottom = uint16_t(kVideoHeight / 4);
  info->display_width = uint16_t(kVideoWidth);
  info->display_height = uint16_t(kVideoHeight);
  info->display_refresh_rate = kVideoRefreshRate;
  info->actual_display_width = uint16_t(kVideoWidth);
}

uint32_t QueryVideoFlags() {
  uint32_t flags = 0;
  flags |= kVideoWidth * 3 >= kVideoHeight * 4 ? kFlagWidescreen : 0;
  flags |= kVideoWidth >= 1024 ? kFlagWidth1024 : 0;
  flags |= kVideoWidth >= 1920 ? kFlagWidth1920 : 0;
  return flags;
}

void GetSystemCommandBuffer(uint32_t buffer, uint32_t second) {
  std::memset(Host(buffer), 0, kSystemCommandBufferBytes);
  Word(buffer) = kSystemCommandBufferMark;
  Word(second) = kSystemCommandBufferMark2;
}

uint32_t InitializeScalerCommandBuffer(uint32_t destination, uint32_t count) {
  for (uint32_t i = 0; i < count; ++i) {
    Word(destination + 4 * i) = kScalerNoOperation;
  }
  return count;
}

uint32_t PersistDisplay(uint32_t handed) {
  if (handed != 0) {
    uint32_t address = 0;
    SbxMemory()
        ->LookupHeapByType(true, kSixteenMegabytePages)
        ->Alloc(kPersistBytes, kPersistAlignment, kPageReserved | kPageCommitted,
                kProtectNoAccess, false, &address);
    Word(handed) = address;
  }
  return 1;
}

// VdSwap: the ring's packet for the front buffer, its fetch constant
// pointing at physical memory.
void Swap(uint32_t ring, uint32_t fetch, uint32_t width, uint32_t height) {
  uint32_t fetch_words[kFetchWords];
  for (uint32_t i = 0; i < kFetchWords; ++i) {
    fetch_words[i] = Word(fetch + 4 * i);
  }
  const uint32_t front_buffer = fetch_words[1] & kFetchAddressMask;
  const uint32_t physical = SbxMemory()->GetPhysicalAddress(front_buffer);
  if (physical == 0xFFFFFFFFu) {
    SBX_LOG_ERROR("video: VdSwap: the front buffer 0x{:08X} isn't in physical memory",
                  front_buffer);
    return;
  }
  fetch_words[1] = (fetch_words[1] & ~kFetchAddressMask) | (physical & kFetchAddressMask);
  std::memset(Host(ring), 0, kSwapWords * 4);
  uint32_t at = ring;
  auto put = [&at](uint32_t word) {
    Word(at) = word;
    at += 4;
  };
  put(RegisterWrite(kFetchRegister, kFetchWords));
  for (uint32_t word : fetch_words) {
    put(word);
  }
  put(Command(kSwapOpcode, kSwapArguments));
  put(kSwapSignature);
  put(physical);
  put(Word(width));
  put(Word(height));
  while (at < ring + kSwapWords * 4) {
    put(kNoOperation);
  }
}

}  // namespace

}  // namespace guest::kernel

// The imports: arguments from the guest registers, answers in r3 (calls with
// no answer leave r3 as it was, as ReXGlue's do).

#define SBX_VIDEO_IMPORT(name) \
  extern "C" void __imp__##name([[maybe_unused]] PPCContext& __restrict ctx, \
                                [[maybe_unused]] uint8_t* base)

namespace kernel = ::guest::kernel;

SBX_VIDEO_IMPORT(VdGetCurrentDisplayGamma) { kernel::GetDisplayGamma(ctx.r3.u32, ctx.r4.u32); }
SBX_VIDEO_IMPORT(VdGetCurrentDisplayInformation) { kernel::GetDisplayInformation(ctx.r3.u32); }
SBX_VIDEO_IMPORT(VdQueryVideoMode) { kernel::WriteVideoMode(ctx.r3.u32); }
SBX_VIDEO_IMPORT(VdQueryVideoFlags) { ctx.r3.u64 = kernel::QueryVideoFlags(); }
SBX_VIDEO_IMPORT(VdSetDisplayMode) { ctx.r3.u64 = 0; }
SBX_VIDEO_IMPORT(VdInitializeEngines) { ctx.r3.u64 = 1; }
SBX_VIDEO_IMPORT(VdShutdownEngines) {}
SBX_VIDEO_IMPORT(VdEnableDisableClockGating) { ctx.r3.u64 = 0; }
// No GPU of the kernel's: nothing interrupts, the ring isn't read.
SBX_VIDEO_IMPORT(VdSetGraphicsInterruptCallback) {}
SBX_VIDEO_IMPORT(VdInitializeRingBuffer) {}
SBX_VIDEO_IMPORT(VdEnableRingBufferRPtrWriteBack) {}
SBX_VIDEO_IMPORT(VdGetSystemCommandBuffer) {
  kernel::GetSystemCommandBuffer(ctx.r3.u32, ctx.r4.u32);
}
SBX_VIDEO_IMPORT(VdSetSystemCommandBufferGpuIdentifierAddress) {}
// (source xy, source size, output xy, output size, front buffer size, filters
// and their parameters, then on the stack: the destination and its word count).
SBX_VIDEO_IMPORT(VdInitializeScalerCommandBuffer) {
  ctx.r3.u64 = kernel::InitializeScalerCommandBuffer(kernel::StackArgument(ctx, 10),
                                                     kernel::StackArgument(ctx, 11));
}
SBX_VIDEO_IMPORT(VdCallGraphicsNotificationRoutines) { ctx.r3.u64 = 0; }
SBX_VIDEO_IMPORT(VdIsHSIOTrainingSucceeded) { ctx.r3.u64 = 1; }
SBX_VIDEO_IMPORT(VdPersistDisplay) { ctx.r3.u64 = kernel::PersistDisplay(ctx.r4.u32); }
SBX_VIDEO_IMPORT(VdRetrainEDRAMWorker) { ctx.r3.u64 = 0; }
SBX_VIDEO_IMPORT(VdRetrainEDRAM) { ctx.r3.u64 = 0; }
// (ring, fetch constant, write-back, system command buffer and its mark,
// front buffer address word, format word, color space word, width word,
// height word).
SBX_VIDEO_IMPORT(VdSwap) {
  kernel::Swap(ctx.r3.u32, ctx.r4.u32, kernel::StackArgument(ctx, 8),
               kernel::StackArgument(ctx, 9));
}
