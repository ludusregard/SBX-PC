// SBX's guest register context and the guest function and memory macros: what
// every native adapter (GUEST_FUNC) reads its arguments from and writes its
// results to. It holds the registers the native code uses, under the names the
// recompiled code gave them (r0-r31, f0-f31, v0-v31, lr, ctr and the float
// mode), so the adapters read as they did. Guest memory is big-endian at
// 32-bit addresses from `base` (guest/memory.h), with the physical view from
// 0xE0000000 4 KB further on where the host maps in 64 KB steps (Windows).

#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

// The native vector code is written with simde's names (sbx_pc/thirdparty/simde).
#include <simde/x86/sse4.1.h>

#if defined(__x86_64__) || defined(_M_X64)
#include <xmmintrin.h>
#else
#error "SBX PC's float mode is written for x86-64"
#endif

namespace guest {

// A general or floating-point register.
union Register {
  int8_t s8;
  uint8_t u8;
  int16_t s16;
  uint16_t u16;
  int32_t s32;
  uint32_t u32;
  int64_t s64;
  uint64_t u64;
  float f32;
  double f64;
};

// A vector register.
union alignas(16) VectorRegister {
  int8_t s8[16];
  uint8_t u8[16];
  int16_t s16[8];
  uint16_t u16[8];
  int32_t s32[4];
  uint32_t u32[4];
  int64_t s64[2];
  uint64_t u64[2];
  float f32[4];
  double f64[2];
};

// The guest's float mode on the host's (MXCSR): rounding and flush-to-zero.
// `csr` is the mode this context last set; the Flush calls switch only when it
// differs, as the recompiled code's did.
struct FloatMode {
  static constexpr uint32_t kRoundShift = 13;
  static constexpr uint32_t kRoundMask = 3u << kRoundShift;
  static constexpr uint32_t kFlushMask = 0x8000u | 0x0040u;  // flush to zero, denormals are zero
  static constexpr uint32_t kExceptionsMasked = 0x1F80u;
  // The guest's rounding (0 nearest, 1 toward zero, 2 up, 3 down) as the host's, and back.
  static constexpr uint32_t kGuestToHost[4] = {0u << kRoundShift, 3u << kRoundShift, 2u << kRoundShift,
                                               1u << kRoundShift};
  static constexpr uint32_t kHostToGuest[4] = {0, 3, 2, 1};

  uint32_t csr;

  static uint32_t getcsr() noexcept { return _mm_getcsr(); }
  static void setcsr(uint32_t value) noexcept { _mm_setcsr(value); }

  // The host's mode with every float exception masked (a new thread's).
  void InitHost() noexcept {
    csr = getcsr() | kExceptionsMasked;
    setcsr(csr);
  }

  // The rounding mode, read from the host.
  uint32_t loadFromHost() noexcept {
    csr = getcsr();
    return kHostToGuest[(csr & kRoundMask) >> kRoundShift];
  }

  // Sets the guest's rounding mode.
  void storeFromGuest(uint32_t mode) noexcept {
    csr = (csr & ~kRoundMask) | kGuestToHost[mode & 3];
    setcsr(csr);
  }

  void enableFlushModeUnconditional() noexcept {
    csr |= kFlushMask;
    setcsr(csr);
  }

  void disableFlushModeUnconditional() noexcept {
    csr &= ~kFlushMask;
    setcsr(csr);
  }

  void enableFlushMode() noexcept {
    if ((csr & kFlushMask) != kFlushMask) [[unlikely]] {
      csr |= kFlushMask;
      setcsr(csr);
    }
  }

  void disableFlushMode() noexcept {
    if ((csr & kFlushMask) != 0) [[unlikely]] {
      csr &= ~kFlushMask;
      setcsr(csr);
    }
  }
};

struct alignas(64) Context {
  Register r0, r1, r2, r3, r4, r5, r6, r7, r8, r9, r10, r11, r12, r13, r14, r15;
  Register r16, r17, r18, r19, r20, r21, r22, r23, r24, r25, r26, r27, r28, r29, r30, r31;
  Register f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15;
  Register f16, f17, f18, f19, f20, f21, f22, f23, f24, f25, f26, f27, f28, f29, f30, f31;
  VectorRegister v0, v1, v2, v3, v4, v5, v6, v7, v8, v9, v10, v11, v12, v13, v14, v15;
  VectorRegister v16, v17, v18, v19, v20, v21, v22, v23, v24, v25, v26, v27, v28, v29, v30, v31;
  uint64_t lr;
  Register ctr;
  FloatMode fpscr;
};

// A native function for a guest address: the call table's entries.
using Function = void(Context& ctx, uint8_t* base);

// The function SBX has for `address` (the call table), or null.
Function* FindFunction(uint32_t address);

// Calls the function at a guest address (a callback, a vtable entry, a thread
// start); an address with no native function logs where the call came from
// and stops.
void CallIndirect(Context& ctx, uint8_t* base, uint32_t address);

// A recompiled function nothing ported, reached: logs it, where it was called
// from and its first arguments, and stops. Its return type lets it stand in
// any expression.
[[noreturn]] uint32_t NoNativeFunction(Context& ctx, std::string_view function);

// The game's trap instruction (tw/td): type 20 and 26 log the message at r3
// (r4 bytes), 25 does nothing, the rest log a warning; the game goes on.
void Trap(Context& ctx, uint8_t* base, uint32_t type);

}  // namespace guest

using PPCContext = guest::Context;
using PPCRegister = guest::Register;
using PPCFunc = guest::Function;

#define GUEST_FUNC(name) void name([[maybe_unused]] PPCContext& __restrict ctx, uint8_t* base)
#define GUEST_EXTERN(name) extern "C" GUEST_FUNC(name)

#if defined(__clang__)
#define GUEST_FUNC_PROLOGUE() __builtin_assume(((size_t)base & 0x1F) == 0)
#else
#define GUEST_FUNC_PROLOGUE() ((void)0)
#endif

// The game's image and code (the image map's sections).
#define GUEST_IMAGE_BASE 0x82000000ull
#define GUEST_IMAGE_SIZE 0x9B0000ull
#define GUEST_CODE_BASE 0x82090000ull
#define GUEST_CODE_SIZE 0x551834ull
// The import thunks after the code (the old function table reserved room for them).
#define GUEST_THUNK_RESERVE_SIZE 0x10000ull

#if defined(_WIN32)
#define GUEST_PHYS_HOST_OFFSET(address) (((uint32_t)(address) >= 0xE0000000u) ? 0x1000u : 0u)
#else
#define GUEST_PHYS_HOST_OFFSET(address) 0u
#endif

#define GUEST_RAW_ADDR(address) (base + (uint32_t)(address) + GUEST_PHYS_HOST_OFFSET(address))

#define GUEST_LOAD_U8(address) (*(volatile uint8_t*)GUEST_RAW_ADDR(address))
#define GUEST_LOAD_U16(address) __builtin_bswap16(*(volatile uint16_t*)GUEST_RAW_ADDR(address))
#define GUEST_LOAD_U32(address) __builtin_bswap32(*(volatile uint32_t*)GUEST_RAW_ADDR(address))
#define GUEST_LOAD_U64(address) __builtin_bswap64(*(volatile uint64_t*)GUEST_RAW_ADDR(address))
#define GUEST_STORE_U8(address, value) (*(volatile uint8_t*)GUEST_RAW_ADDR(address) = (value))
#define GUEST_STORE_U16(address, value) \
  (*(volatile uint16_t*)GUEST_RAW_ADDR(address) = __builtin_bswap16(value))
#define GUEST_STORE_U32(address, value) \
  (*(volatile uint32_t*)GUEST_RAW_ADDR(address) = __builtin_bswap32(value))
#define GUEST_STORE_U64(address, value) \
  (*(volatile uint64_t*)GUEST_RAW_ADDR(address) = __builtin_bswap64(value))

#define GUEST_CALL_INDIRECT(address) ::guest::CallIndirect(ctx, base, (address))
