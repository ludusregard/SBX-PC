// Helpers for hand-written code that works with guest (Xbox 360) state.
//
// Guest memory is big-endian and addressed by 32-bit guest pointers relative
// to `base`. Guest functions are SBX's native adapters, named sub_XXXXXXXX
// after their address, with arguments in ctx registers as the PowerPC ABI
// expects (guest/context.h; their declarations: guest/functions.h).

#pragma once

#include "guest/functions.h"

#include <bit>
#include <cstdint>
#include <cstring>

#if defined(__SSSE3__)
#include <tmmintrin.h>
#endif

namespace guest {

inline uint8_t LoadU8(uint8_t* base, uint32_t address) {
  return GUEST_LOAD_U8(address);
}

inline void StoreU8(uint8_t* base, uint32_t address, uint8_t value) {
  GUEST_STORE_U8(address, value);
}

inline uint16_t LoadU16(uint8_t* base, uint32_t address) {
  return GUEST_LOAD_U16(address);
}

inline void StoreU16(uint8_t* base, uint32_t address, uint16_t value) {
  GUEST_STORE_U16(address, value);
}

inline uint32_t LoadU32(uint8_t* base, uint32_t address) {
  return GUEST_LOAD_U32(address);
}

inline void StoreU32(uint8_t* base, uint32_t address, uint32_t value) {
  GUEST_STORE_U32(address, value);
}

#if defined(__SSSE3__)
// Byte-swaps each of a vector's four words. Hand-written: the compiler left
// the loops below scalar once inlined.
inline __m128i SwapVector(__m128i v) {
  const __m128i kReverse = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
  return _mm_shuffle_epi8(v, kReverse);
}
#endif

// Vector part of a word byte-swap; returns how many words it swapped.
inline uint32_t SwapWords(const uint8_t* in, uint8_t* out, uint32_t count) {
  uint32_t i = 0;
#if defined(__SSSE3__)
  for (; i + 4 <= count; i += 4) {
    __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(in + 4 * size_t(i)));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(out + 4 * size_t(i)), SwapVector(v));
  }
#endif
  return i;
}

// Byte-swaps count words into out; returns whether any differed from what out held.
inline bool SwapU32s(const uint8_t* in, uint32_t* out, uint32_t count) {
  uint32_t differ = 0;
  uint32_t i = 0;
#if defined(__SSSE3__)
  __m128i differ_vector = _mm_setzero_si128();
  for (; i + 4 <= count; i += 4) {
    __m128i v = SwapVector(_mm_loadu_si128(reinterpret_cast<const __m128i*>(in + 4 * size_t(i))));
    __m128i* o = reinterpret_cast<__m128i*>(out + i);
    differ_vector = _mm_or_si128(differ_vector, _mm_xor_si128(_mm_loadu_si128(o), v));
    _mm_storeu_si128(o, v);
  }
  differ = uint32_t(_mm_movemask_epi8(_mm_cmpeq_epi8(differ_vector, _mm_setzero_si128())) != 0xFFFF);
#endif
  for (; i < count; i++) {
    uint32_t value;
    std::memcpy(&value, in + 4 * i, 4);
    value = __builtin_bswap32(value);
    differ |= out[i] ^ value;
    out[i] = value;
  }
  return differ != 0;
}

// Copies count guest words into out in host order; returns whether any differed.
// The host offset changes at 0xE0000000 (by each word's start, as in LoadU32),
// so a range crossing it is copied in two parts.
inline bool CopyU32s(uint8_t* base, uint32_t address, uint32_t* out, uint32_t count) {
  constexpr uint32_t kOffsetChange = 0xE0000000u;
  if (count && address < kOffsetChange &&
      uint64_t(address) + 4 * uint64_t(count - 1) >= kOffsetChange) {
    uint32_t below = (kOffsetChange - address + 3) / 4;
    bool differ = SwapU32s(GUEST_RAW_ADDR(address), out, below);
    uint32_t rest = address + 4 * below;
    return SwapU32s(GUEST_RAW_ADDR(rest), out + below, count - below) || differ;
  }
  return SwapU32s(GUEST_RAW_ADDR(address), out, count);
}

// CopyU32s for floats (no comparison).
inline void SwapFloats(const uint8_t* in, float* out, uint32_t count) {
  for (uint32_t i = SwapWords(in, reinterpret_cast<uint8_t*>(out), count); i < count; i++) {
    uint32_t value;
    std::memcpy(&value, in + 4 * i, 4);
    out[i] = std::bit_cast<float>(__builtin_bswap32(value));
  }
}

inline void CopyFloats(uint8_t* base, uint32_t address, float* out, uint32_t count) {
  constexpr uint32_t kOffsetChange = 0xE0000000u;
  if (count && address < kOffsetChange &&
      uint64_t(address) + 4 * uint64_t(count - 1) >= kOffsetChange) {
    uint32_t below = (kOffsetChange - address + 3) / 4;
    SwapFloats(GUEST_RAW_ADDR(address), out, below);
    uint32_t rest = address + 4 * below;
    SwapFloats(GUEST_RAW_ADDR(rest), out + below, count - below);
    return;
  }
  SwapFloats(GUEST_RAW_ADDR(address), out, count);
}

inline void SwapStoreU32s(uint8_t* out, const uint8_t* in, uint32_t count) {
  for (uint32_t i = SwapWords(in, out, count); i < count; i++) {
    uint32_t value;
    std::memcpy(&value, in + 4 * i, 4);
    value = __builtin_bswap32(value);
    std::memcpy(out + 4 * i, &value, 4);
  }
}

// Stores count host-order words to guest memory. Split at 0xE0000000 as CopyU32s.
inline void StoreU32s(uint8_t* base, uint32_t address, const void* words, uint32_t count) {
  const uint8_t* in = static_cast<const uint8_t*>(words);
  constexpr uint32_t kOffsetChange = 0xE0000000u;
  if (count && address < kOffsetChange &&
      uint64_t(address) + 4 * uint64_t(count - 1) >= kOffsetChange) {
    uint32_t below = (kOffsetChange - address + 3) / 4;
    SwapStoreU32s(GUEST_RAW_ADDR(address), in, below);
    uint32_t rest = address + 4 * below;
    SwapStoreU32s(GUEST_RAW_ADDR(rest), in + 4 * below, count - below);
    return;
  }
  SwapStoreU32s(GUEST_RAW_ADDR(address), in, count);
}

inline float LoadFloat(uint8_t* base, uint32_t address) {
  return std::bit_cast<float>(GUEST_LOAD_U32(address));
}

inline void StoreFloat(uint8_t* base, uint32_t address, float value) {
  GUEST_STORE_U32(address, std::bit_cast<uint32_t>(value));
}

// Reserves guest stack space for the object's lifetime, for guest functions
// that take pointers to locals.
class StackFrame {
 public:
  StackFrame(PPCContext& ctx, uint32_t size) : ctx_(ctx), size_(size) {
    ctx_.r1.u32 -= size_;
  }
  ~StackFrame() { ctx_.r1.u32 += size_; }
  StackFrame(const StackFrame&) = delete;
  StackFrame& operator=(const StackFrame&) = delete;

  // Offsets below 80 are the callee's linkage area, so locals start at 80.
  uint32_t Local(uint32_t offset) const { return ctx_.r1.u32 + offset; }

 private:
  PPCContext& ctx_;
  uint32_t size_;
};

}  // namespace guest
