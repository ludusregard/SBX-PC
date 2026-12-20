// The C runtime's extended-precision arithmetic: the
// 12-byte floats the library converts doubles to text and text to doubles
// with. A value is a sign and 15-bit exponent word, then an 80-bit fraction
// with its leading bit explicit; the multiply keeps the top 96 bits of the
// product and rounds to nearest-even on the lowest 16 of them, as the
// library does, so every conversion gives the console's digits.

#include "game/c_runtime.h"
#include "renderer/buffers.h"

namespace game::crt {

using guest::At;
using guest::u16_be;

namespace {

// Bits of the sign and exponent word.
constexpr uint16_t kSignBit = 0x8000;
constexpr uint16_t kExponentMask = 0x7FFF;
// The exponent bias, and the products' exponents that overflow or underflow to zero.
constexpr uint16_t kBias = 0x3FFE;
constexpr uint16_t kLargestProductExponent = 0xBFFD;
constexpr uint16_t kSmallestProductExponent = 0x3FBF;

// The tables of powers of ten in the 12-byte form (_pow10pos, _pow10neg): 10^1..10^7,
// 10^8..10^56 by 8, 10^64..10^448 by 64, then 10^512 and up; and the same for 10^-n.
constexpr uint32_t kPowersOfTen = 0x8265C238;
constexpr uint32_t kNegativePowersOfTen = 0x8265C398;
constexpr uint32_t kPowerEntrySize = 12;

// memcpy, wrapped (renderer/buffers.cpp).
void CopyBytes(Guest& g, uint32_t destination, uint32_t source, uint32_t size) {
  renderer::Memcpy(g, destination, source, size);
}

void SetOverflow(LongDouble12& x, uint16_t sign) {
  x = {};
  x.words[0] = sign != 0 ? 0xFFFF : 0x7FFF;
  x.words[1] = 0x8000;
}

// A 32-bit add into a word pair of `words`, the carry added to the word above.
void AddWithCarry(uint16_t* words, int first, uint32_t value) {
  const uint32_t before = (uint32_t(words[first]) << 16) | words[first + 1];
  const uint32_t sum = before + value;
  words[first] = uint16_t(sum >> 16);
  words[first + 1] = uint16_t(sum);
  if (sum < before || sum < value) {
    words[first - 1]++;
  }
}

}  // namespace

uint32_t LongDouble12::Pair(int first) const {
  return (uint32_t(words[first]) << 16) | words[first + 1];
}

void LongDouble12::SetPair(int first, uint32_t value) {
  words[first] = uint16_t(value >> 16);
  words[first + 1] = uint16_t(value);
}

LongDouble12 LongDouble12::Load(uint32_t address) {
  LongDouble12 x;
  const u16_be* in = At<u16_be>(address);
  for (int i = 0; i < 6; i++) {
    x.words[i] = in[i];
  }
  return x;
}

void LongDouble12::Store(uint32_t address) const {
  u16_be* out = At<u16_be>(address);
  for (int i = 0; i < 6; i++) {
    out[i] = words[i];
  }
}

void LongDouble12::ShiftLeft() {
  for (int i = 0; i < 5; i++) {
    words[i] = uint16_t((words[i] << 1) | (words[i + 1] >> 15));
  }
  words[5] = uint16_t(words[5] << 1);
}

void LongDouble12::ShiftRight() {
  for (int i = 5; i > 0; i--) {
    words[i] = uint16_t((words[i] >> 1) | (words[i - 1] << 15));
  }
  words[0] = uint16_t(words[0] >> 1);
}

void LongDouble12::Add(const LongDouble12& y) {
  // Low pair, middle pair, high pair; a carry out of the low pair ripples through the middle.
  uint32_t low = Pair(4), middle = Pair(2), high = Pair(0);
  const uint32_t low_sum = low + y.Pair(4);
  if (low_sum < low || low_sum < y.Pair(4)) {
    const uint32_t middle_plus = middle + 1;
    if (middle_plus < middle || middle_plus < 1) {
      high++;
    }
    middle = middle_plus;
  }
  const uint32_t middle_sum = middle + y.Pair(2);
  if (middle_sum < middle || middle_sum < y.Pair(2)) {
    high++;
  }
  high += y.Pair(0);
  SetPair(0, high);
  SetPair(2, middle_sum);
  SetPair(4, low_sum);
}

// __ld12mul
void Multiply(LongDouble12& x, const LongDouble12& y) {
  const uint16_t sign = (x.words[0] ^ y.words[0]) & kSignBit;
  const uint16_t x_exponent = x.words[0] & kExponentMask;
  const uint16_t y_exponent = y.words[0] & kExponentMask;
  uint16_t exponent = uint16_t(x_exponent + y_exponent);
  if (x_exponent >= kExponentMask || y_exponent >= kExponentMask ||
      exponent > kLargestProductExponent) {
    SetOverflow(x, sign);
    return;
  }
  if (exponent <= kSmallestProductExponent) {
    x = {};
    return;
  }
  // A zero exponent is a denormal's (or zero's): one more than the field says.
  if (x_exponent == 0) {
    exponent++;
    if ((x.Pair(0) & 0x7FFFFFFF) == 0 && x.Pair(2) == 0 && x.Pair(4) == 0) {
      x.words[0] = 0;
      return;
    }
  }
  if (y_exponent == 0) {
    exponent++;
    if ((y.Pair(0) & 0x7FFFFFFF) == 0 && y.Pair(2) == 0 && y.Pair(4) == 0) {
      x = {};
      return;
    }
  }

  // The top 96 bits of the fractions' product, a column of 16-bit products at a time from
  // the lowest one kept. product[0] is the word above them: the product fits in 96 bits, so
  // no carry reaches it.
  uint16_t product_words[7] = {};
  uint16_t* product = product_words + 1;
  for (int column = 0; column < 5; column++) {
    for (int j = 0; j < 5 - column; j++) {
      AddWithCarry(product, 4 - column, uint32_t(y.words[1 + j]) * x.words[5 - column - j]);
    }
  }
  LongDouble12 result;
  for (int i = 0; i < 6; i++) {
    result.words[i] = product[i];
  }
  exponent = uint16_t(exponent - kBias);

  // Normalize: shift left until the leading bit is set, while the exponent stays positive.
  while (int16_t(exponent) > 0 && (result.words[0] & 0x8000) == 0) {
    result.ShiftLeft();
    exponent--;
  }
  // Too small for a normal number: shift right into a denormal, keeping a sticky bit of
  // what falls off.
  if (int16_t(exponent) <= 0) {
    exponent--;
    if (int16_t(exponent) < 0) {
      int sticky = 0;
      while (int16_t(exponent) < 0) {
        if ((result.words[5] & 1) != 0) {
          sticky++;
        }
        result.ShiftRight();
        exponent++;
      }
      if (sticky != 0) {
        result.words[5] |= 1;
      }
    }
  }
  // Round to nearest-even on the lowest word.
  if (result.words[5] > 0x8000 || (result.Pair(4) & 0x1FFFF) == 0x18000) {
    if (result.Pair(3) == 0xFFFFFFFF) {
      result.SetPair(3, 0);
      if (result.Pair(1) == 0xFFFFFFFF) {
        result.SetPair(1, 0);
        if (result.words[0] == 0xFFFF) {
          result.words[0] = 0x8000;
          exponent++;
        } else {
          result.words[0]++;
        }
      } else {
        result.SetPair(1, result.Pair(1) + 1);
      }
    } else {
      result.SetPair(3, result.Pair(3) + 1);
    }
  }
  if (exponent >= kExponentMask) {
    SetOverflow(x, sign);
    return;
  }
  x.words[0] = uint16_t(sign | exponent);
  for (int i = 1; i < 6; i++) {
    x.words[i] = result.words[i - 1];
  }
}

// __multtenpow12 (with its rounding of the inexact table entries): x times 10^power, the
// power taken three bits at a time from the tables. `scratch` is 12 bytes of guest memory
// for the entry's adjusted copy.
void MultiplyByPowerOfTen(Guest& g, LongDouble12& x, int32_t power, uint32_t scratch) {
  if (power == 0) {
    return;
  }
  uint32_t table = kPowersOfTen;
  if (power < 0) {
    power = -power;
    table = kNegativePowersOfTen;
  }
  // Each group of the table holds seven entries (1..7 times its step).
  uint32_t group = table - 8 * kPowerEntrySize;
  while (power != 0) {
    const int32_t digit = power & 7;
    group += 7 * kPowerEntrySize;
    power >>= 3;
    if (digit == 0) {
      continue;
    }
    const uint32_t entry = group + uint32_t(digit) * kPowerEntrySize;
    LongDouble12 factor = LongDouble12::Load(entry);
    // An entry rounded up in the table is taken one unit lower.
    if (factor.words[5] >= 0x8000) {
      CopyBytes(g, scratch, entry, 12);
      factor = LongDouble12::Load(scratch);
      factor.SetPair(3, factor.Pair(3) - 1);
    }
    Multiply(x, factor);
  }
}

}  // namespace game::crt
