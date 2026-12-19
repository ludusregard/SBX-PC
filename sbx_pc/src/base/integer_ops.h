// Integer division and shifts with a result for every operand, where C++
// leaves some undefined. Header only.

#pragma once

#include <cstdint>

namespace base {

// a / b; 0 for a divisor of 0 and for INT32_MIN / -1.
inline int32_t Divide(int32_t a, int32_t b) {
  return b == 0 || (a == INT32_MIN && b == -1) ? 0 : a / b;
}

// Only the amount's low six bits count, and 32 to 63 give 0.
inline uint32_t ShiftLeft(uint32_t value, uint32_t amount) {
  amount &= 63;
  return amount < 32 ? value << amount : 0;
}
inline uint32_t ShiftRight(uint32_t value, uint32_t amount) {
  amount &= 63;
  return amount < 32 ? value >> amount : 0;
}

// Bit `index`, by ShiftLeft's rule.
inline uint32_t Bit(uint32_t index) { return ShiftLeft(1, index); }

}  // namespace base
