// Float conversions with a result for every value, where C++ leaves NaN and
// out-of-range values undefined. Header only.

#pragma once

#include <bit>
#include <cstdint>

namespace base {

// Toward zero, held at the type's ends; a NaN gives the lowest value. A float
// argument widens exactly.
inline int32_t TruncateToInt32(double value) {
  if (!(value > -2147483649.0)) {
    return INT32_MIN;  // NaN too.
  }
  return value >= 2147483648.0 ? INT32_MAX : int32_t(value);
}

// The same to 64 bits, as the console's fctidz: 2^63 and up give the highest
// value. (The generated code gives 2^63 itself the lowest: its range check
// misses it and the x86 conversion answers 0x8000000000000000.)
inline int64_t TruncateToInt64(double value) {
  constexpr double kTwoTo63 = 9223372036854775808.0;
  if (value >= kTwoTo63) {
    return INT64_MAX;
  }
  if (!(value >= -kTwoTo63)) {
    return INT64_MIN;  // NaN too.
  }
  return int64_t(value);
}

// A float's bits with a signaling NaN made quiet, every other value kept.
inline uint32_t QuietNaNWord(uint32_t bits) {
  return (bits & 0x7FFFFFFFu) > 0x7F800000u ? bits | 0x00400000u : bits;
}

inline float QuietNaN(float value) {
  return std::bit_cast<float>(QuietNaNWord(std::bit_cast<uint32_t>(value)));
}

}  // namespace base
