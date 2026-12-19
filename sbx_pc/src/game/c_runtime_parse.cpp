// The C runtime's number parsing (--native_c_runtime): text to the library's
// 12-byte float (__strgtold12), its digits to binary (__mtold12), the 12-byte
// float rounded to a double or a float (_ld12tod, _ld12tof), and atof's
// helpers the scanf core assigns %f with (_atodbl, _atoflt, _fassign). Each
// gives the console's bits: the same digit limits, exponent clamps, powers
// of ten and roundings as the library.

#include "base/integer_ops.h"
#include "game/c_runtime.h"

#include "base/settings.h"
#include "game/memory.h"

#include <type_traits>
#include <vector>

SBX_SETTING_DECLARE(bool, native_c_runtime);

namespace game::crt {

using guest::At;
using guest::i32_be;
using guest::u32_be;

namespace {

constexpr int32_t kErrnoInvalid = 22;
// The C locale's conversion data (__lconv): its first field is the decimal point's string.
constexpr uint32_t kLocaleConversions = 0x8265BD0C;
// The locale the converters hand the parser (the global locale pointer's address).
constexpr uint32_t kGlobalLocale = 0x8265BA18;
// The binary formats' descriptions (largest and smallest exponent, precision in bits,
// exponent width, total width, bias) for double and float.
constexpr uint32_t kDoubleFormat = 0x8265C204;
constexpr uint32_t kFloatFormat = 0x8265C21C;

// The parser keeps at most this many significant digits (the next one rounds the last) and
// clamps decimal exponents beyond this.
constexpr uint32_t kMostDigits = 24;
constexpr int32_t kLargestExponent = 5200;

uint8_t& Byte(uint32_t address) { return *At<uint8_t>(address); }

// memcpy, wrapped (renderer/buffers.cpp).
void CopyBytes(Guest& g, uint32_t destination, uint32_t source, uint32_t size) {
  g.Call(sub_8258CB90, destination, source, size);
}

bool IsDigit(int8_t c) { return c >= '0' && c <= '9'; }
bool IsNonZeroDigit(int8_t c) { return c >= '1' && c <= '9'; }
bool IsExponentLetter(int8_t c) { return c == 'D' || c == 'E' || c == 'd' || c == 'e'; }

}  // namespace

// __mtold12
void DigitsToLongDouble12(Guest& g, const int8_t* digits, uint32_t count, uint32_t result) {
  // The original's frame: the copy memcpy makes each step at +80.
  guest::StackFrame frame(g.ctx, 144);
  const uint32_t copy_address = frame.Local(80);
  uint16_t exponent = 0x3FFE + 80;
  LongDouble12 x;
  x.Store(result);
  for (; count > 0; count--, digits++) {
    // x = x * 10 + digit
    CopyBytes(g, copy_address, result, 12);
    const LongDouble12 copy = LongDouble12::Load(copy_address);
    x.ShiftLeft();
    x.ShiftLeft();
    x.Add(copy);
    x.ShiftLeft();
    const uint32_t digit = uint32_t(int32_t(*digits));
    const uint32_t low = x.Pair(4) + digit;
    if (low < x.Pair(4) || low < digit) {
      const uint32_t middle = x.Pair(2) + 1;
      if (middle == 0) {
        x.SetPair(0, x.Pair(0) + 1);
      }
      x.SetPair(2, middle);
    }
    x.SetPair(4, low);
    x.Store(result);
  }
  // Normalize: 16 bits at a time until the top pair holds bits, then bit by bit until the
  // fraction's leading bit is set.
  while (x.Pair(0) == 0) {
    x.SetPair(0, x.Pair(2) >> 16);
    x.SetPair(2, (x.Pair(2) << 16) | (x.Pair(4) >> 16));
    x.SetPair(4, x.Pair(4) << 16);
    exponent = uint16_t(exponent - 16);
  }
  while ((x.words[1] & 0x8000) == 0) {
    x.ShiftLeft();
    exponent--;
  }
  x.words[0] = exponent;
  x.Store(result);
}

namespace {

// The parser's states.
enum class ParseState {
  kStart,
  kLeadingZero,
  kSign,
  kWholeDigits,
  kFractionDigits,
  kPointFirst,  // a decimal point before any digit
  kExponentStart,
  kExponentSign,
  kExponentLeadingZero,
  kExponentDigits,
  kDone,
  kImplicitExponentSign,  // a sign straight after the digits (an exponent without its E)
};

}  // namespace

// __strgtold12_l
bool TextToLongDouble12(Guest& g, uint32_t text, bool keep_rounding_word, int32_t scale,
                        int32_t decimal_shift, bool implicit_exponent, uint32_t locale,
                        ParsedLongDouble& parsed) {
  if (locale == 0) {
    *At<u32_be>(ErrnoAddress(g)) = uint32_t(kErrnoInvalid);
    InvalidParameter(g);
    return false;
  }
  // The original's frame: the number at +96 and the table entry copy at +112.
  guest::StackFrame frame(g.ctx, 288);
  const uint32_t number_address = frame.Local(96);
  const uint32_t scratch = frame.Local(112);

  int8_t digits[kMostDigits + 1] = {};
  uint32_t count = 0;
  int32_t digit_exponent = 0;  // the power of ten of the digits kept
  int32_t exponent = 0;
  int32_t exponent_sign = 1;
  uint16_t sign = 0;
  bool found_digit = false, found_point = false, found_exponent = false;

  uint32_t p = text;
  while (Byte(p) == ' ' || Byte(p) == '\t' || Byte(p) == '\n' || Byte(p) == '\r') {
    p++;
  }
  // Where the number ends if what follows doesn't parse (the start, then an exponent's E).
  uint32_t fallback = text;
  const uint32_t conversions = *At<u32_be>(kLocaleConversions);
  auto point = [&] { return int8_t(Byte(*At<u32_be>(conversions))); };

  ParseState state = ParseState::kStart;
  while (state != ParseState::kDone) {
    int8_t c = int8_t(Byte(p++));
    switch (state) {
      case ParseState::kStart:
        if (IsNonZeroDigit(c)) {
          state = ParseState::kWholeDigits;
          p--;
        } else if (c == point()) {
          state = ParseState::kPointFirst;
        } else if (c == '+') {
          state = ParseState::kSign;
          sign = 0;
        } else if (c == '-') {
          state = ParseState::kSign;
          sign = 0x8000;
        } else if (c == '0') {
          state = ParseState::kLeadingZero;
        } else {
          p--;
          state = ParseState::kDone;
        }
        break;
      case ParseState::kLeadingZero:
        found_digit = true;
        if (IsNonZeroDigit(c)) {
          state = ParseState::kWholeDigits;
          p--;
        } else if (c == point()) {
          state = ParseState::kFractionDigits;
        } else if (c == '+' || c == '-') {
          p--;
          state = ParseState::kImplicitExponentSign;
        } else if (c == '0') {
          state = ParseState::kLeadingZero;
        } else if (IsExponentLetter(c)) {
          state = ParseState::kExponentStart;
        } else {
          p--;
          state = ParseState::kDone;
        }
        break;
      case ParseState::kSign:
        if (IsNonZeroDigit(c)) {
          state = ParseState::kWholeDigits;
          p--;
        } else if (c == point()) {
          state = ParseState::kPointFirst;
        } else if (c == '0') {
          state = ParseState::kLeadingZero;
        } else {
          p = fallback;
          state = ParseState::kDone;
        }
        break;
      case ParseState::kWholeDigits:
        found_digit = true;
        for (; IsDigit(c); c = int8_t(Byte(p++))) {
          if (count < kMostDigits + 1) {
            digits[count++] = int8_t(c - '0');
          } else {
            digit_exponent++;
          }
        }
        if (c == point()) {
          state = ParseState::kFractionDigits;
        } else if (c == '+' || c == '-') {
          p--;
          state = ParseState::kImplicitExponentSign;
        } else if (IsExponentLetter(c)) {
          state = ParseState::kExponentStart;
        } else {
          p--;
          state = ParseState::kDone;
        }
        break;
      case ParseState::kFractionDigits:
        found_digit = true;
        found_point = true;
        if (count == 0) {
          // Zeros straight after the point only move the exponent.
          while (c == '0') {
            digit_exponent--;
            c = int8_t(Byte(p++));
          }
        }
        for (; IsDigit(c); c = int8_t(Byte(p++))) {
          if (count < kMostDigits + 1) {
            digits[count++] = int8_t(c - '0');
            digit_exponent--;
          }
        }
        if (c == '+' || c == '-') {
          p--;
          state = ParseState::kImplicitExponentSign;
        } else if (IsExponentLetter(c)) {
          state = ParseState::kExponentStart;
        } else {
          p--;
          state = ParseState::kDone;
        }
        break;
      case ParseState::kPointFirst:
        found_point = true;
        if (IsDigit(c)) {
          state = ParseState::kFractionDigits;
          p--;
        } else {
          p = fallback;
          state = ParseState::kDone;
        }
        break;
      case ParseState::kExponentStart:
        fallback = p - 2;  // the E
        if (IsNonZeroDigit(c)) {
          state = ParseState::kExponentDigits;
          p--;
        } else if (c == '+') {
          state = ParseState::kExponentSign;
        } else if (c == '-') {
          state = ParseState::kExponentSign;
          exponent_sign = -1;
        } else if (c == '0') {
          state = ParseState::kExponentLeadingZero;
        } else {
          p = fallback;
          state = ParseState::kDone;
        }
        break;
      case ParseState::kExponentSign:
        if (IsNonZeroDigit(c)) {
          state = ParseState::kExponentDigits;
          p--;
        } else if (c == '0') {
          state = ParseState::kExponentLeadingZero;
        } else {
          p = fallback;
          state = ParseState::kDone;
        }
        break;
      case ParseState::kExponentLeadingZero:
        found_exponent = true;
        while (c == '0') {
          c = int8_t(Byte(p++));
        }
        state = IsNonZeroDigit(c) ? ParseState::kExponentDigits : ParseState::kDone;
        p--;
        break;
      case ParseState::kExponentDigits:
        found_exponent = true;
        exponent = 0;
        for (; IsDigit(c); c = int8_t(Byte(p++))) {
          exponent = exponent * 10 + c - '0';
          if (exponent > kLargestExponent) {
            exponent = kLargestExponent + 1;
            break;
          }
        }
        while (IsDigit(c)) {
          c = int8_t(Byte(p++));
        }
        p--;
        state = ParseState::kDone;
        break;
      case ParseState::kImplicitExponentSign:
        if (!implicit_exponent) {
          p--;
          state = ParseState::kDone;
        } else {
          fallback = p - 1;
          if (c == '+') {
            state = ParseState::kExponentSign;
          } else if (c == '-') {
            state = ParseState::kExponentSign;
            exponent_sign = -1;
          } else {
            p = fallback;
            state = ParseState::kDone;
          }
        }
        break;
      case ParseState::kDone:
        break;
    }
  }
  parsed.end = p;

  LongDouble12 value;
  parsed.flags = 0;
  if (!found_digit) {
    parsed.flags = 4;
  } else {
    if (count > kMostDigits) {
      // The digit after the last one kept rounds it.
      if (digits[kMostDigits - 1] >= 5) {
        digits[kMostDigits - 1]++;
      }
      count = kMostDigits;
      digit_exponent++;
    }
    if (count != 0) {
      while (digits[count - 1] == 0) {
        count--;
        digit_exponent++;
      }
      DigitsToLongDouble12(g, digits, count, number_address);
      if (exponent_sign < 0) {
        exponent = -exponent;
      }
      exponent += digit_exponent;
      if (!found_exponent) {
        exponent += scale;
      }
      if (!found_point) {
        exponent -= decimal_shift;
      }
      if (exponent > kLargestExponent) {
        value.words[0] = 0x7FFF;
        value.SetPair(1, 0x80000000);
        parsed.flags = 2;
      } else if (exponent < -kLargestExponent) {
        parsed.flags = 1;
      } else {
        value = LongDouble12::Load(number_address);
        if (exponent != 0) {
          if (!keep_rounding_word) {
            value.words[5] = 0;
          }
          MultiplyByPowerOfTen(g, value, exponent, scratch);
        }
      }
    }
  }
  value.words[0] |= sign;
  parsed.value = value;
  return true;
}

namespace {

// A binary float format (FpFormatDescriptor).
struct BinaryFormat {
  i32_be largest_exponent;   // reserved for infinities
  i32_be smallest_exponent;  // reserved for denormals
  i32_be precision;          // fraction bits with the leading one
  i32_be exponent_width;
  i32_be width;
  i32_be bias;
};
GUEST_SIZE(BinaryFormat, 24);

using base::ShiftLeft;
using base::ShiftRight;

// The fraction the conversion rounds: 96 bits, the leading bit at the top of word 0.
using Fraction = uint32_t[3];

// _IncMan: one added at bit `bit` (from the top); whether it carried out of the top.
bool IncrementFraction(Fraction& fraction, int32_t bit) {
  const int32_t word = bit / 32;
  const uint32_t addend = ShiftLeft(1, uint32_t(31 - (bit - word * 32)));
  const uint32_t before = fraction[word];
  fraction[word] = before + addend;
  bool carry = fraction[word] < before || fraction[word] < addend;
  for (int32_t i = word - 1; i >= 0 && carry; i--) {
    fraction[i]++;
    carry = fraction[i] == 0;
  }
  return carry;
}

// _RoundMan: rounded up to `precision` bits when the bit after them is set and some bit
// below that is too (an exact half stays down); the bits below the rounding bit cleared.
// Whether the rounding carried out of the top.
bool RoundFraction(Fraction& fraction, int32_t precision) {
  const int32_t word = precision / 32;
  const uint32_t position = uint32_t(31 - (precision - word * 32));
  bool carry = false;
  if ((fraction[word] & ShiftLeft(1, position)) != 0) {
    bool below = (fraction[word] & ~ShiftLeft(0xFFFFFFFF, position)) != 0;
    for (int32_t i = word + 1; !below && i < 3; i++) {
      below = fraction[i] != 0;
    }
    if (below) {
      carry = IncrementFraction(fraction, precision - 1);
    }
  }
  fraction[word] &= ShiftLeft(0xFFFFFFFF, position);
  for (int32_t i = word + 1; i < 3; i++) {
    fraction[i] = 0;
  }
  return carry;
}

// _ShrMan: the 96 bits shifted right.
void ShiftFractionRight(Fraction& fraction, int32_t count) {
  const int32_t words = count / 32;
  const uint32_t bits = uint32_t(count - words * 32);
  uint32_t carry = 0;
  for (int i = 0; i < 3; i++) {
    const uint32_t word = fraction[i];
    const uint32_t low = word & ~ShiftLeft(0xFFFFFFFF, bits);
    fraction[i] = ShiftRight(word, bits) | carry;
    carry = ShiftLeft(low, 32 - bits);
  }
  for (int32_t i = 2; i >= 0; i--) {
    fraction[i] = i >= words ? fraction[i - words] : 0;
  }
}

}  // namespace

// _ld12cvt
BinaryResult LongDouble12ToBinary(const LongDouble12& x, uint32_t format_address) {
  const BinaryFormat& format = *At<BinaryFormat>(format_address);
  const int32_t precision = format.precision;
  const int32_t exponent_width = format.exponent_width;
  const uint16_t sign = x.words[0] & 0x8000;
  int32_t exponent = int32_t(x.words[0] & 0x7FFF) - 0x3FFF;
  Fraction fraction = {x.Pair(1), x.Pair(3), uint32_t(x.words[5]) << 16};
  BinaryResult result;
  int32_t biased_exponent = 0;
  if (exponent == -0x3FFF) {
    // Zero, or a denormal (flushed to zero).
    if (fraction[0] != 0 || fraction[1] != 0 || fraction[2] != 0) {
      fraction[0] = fraction[1] = fraction[2] = 0;
      result.status = kConvertedUnderflow;
    }
  } else {
    Fraction saved = {fraction[0], fraction[1], fraction[2]};
    const int32_t unrounded_exponent = exponent;
    if (RoundFraction(fraction, precision)) {
      exponent++;
    }
    if (exponent < format.smallest_exponent - precision) {
      // Too small even for a denormal.
      fraction[0] = fraction[1] = fraction[2] = 0;
      result.status = kConvertedUnderflow;
    } else if (exponent <= format.smallest_exponent) {
      // A denormal: the unrounded fraction shifted down, rounded again, then made room for
      // the sign and exponent.
      fraction[0] = saved[0];
      fraction[1] = saved[1];
      fraction[2] = saved[2];
      ShiftFractionRight(fraction, format.smallest_exponent - unrounded_exponent);
      RoundFraction(fraction, precision);
      ShiftFractionRight(fraction, exponent_width + 1);
      result.status = kConvertedUnderflow;
    } else if (exponent >= format.largest_exponent) {
      // Infinity.
      fraction[0] = 0x80000000;
      fraction[1] = fraction[2] = 0;
      ShiftFractionRight(fraction, exponent_width);
      biased_exponent = format.bias + format.largest_exponent;
      result.status = kConvertedOverflow;
    } else {
      biased_exponent = format.bias + exponent;
      fraction[0] &= 0x7FFFFFFF;  // the leading bit is implied
      ShiftFractionRight(fraction, exponent_width);
    }
  }
  result.high = ShiftLeft(uint32_t(biased_exponent), uint32_t(31 - exponent_width)) |
                (sign != 0 ? 0x80000000 : 0) | fraction[0];
  result.low = fraction[1];
  result.width = format.width;
  return result;
}

namespace {

// _atodbl_l and _atoflt_l: the text parsed and converted; 0, 3 (_OVERFLOW) or 4 (_UNDERFLOW).
int32_t TextToBinary(Guest& g, uint32_t text, uint32_t format, BinaryResult& result) {
  ParsedLongDouble parsed;
  // The parser always gets a locale here, so it always fills `parsed`.
  TextToLongDouble12(g, text, false, 0, 0, false, kGlobalLocale, parsed);
  result = LongDouble12ToBinary(parsed.value, format);
  if ((parsed.flags & 3) == 0) {
    if (result.status == kConvertedOverflow) {
      return 3;
    }
    return result.status == kConvertedUnderflow ? 4 : 0;
  }
  if ((parsed.flags & 1) != 0) {
    return 4;
  }
  return (parsed.flags & 2) != 0 ? 3 : 0;
}

}  // namespace

int32_t TextToDouble(Guest& g, uint32_t text, uint64_t& bits) {
  BinaryResult result;
  const int32_t status = TextToBinary(g, text, kDoubleFormat, result);
  bits = (uint64_t(result.high) << 32) | result.low;
  return status;
}

int32_t TextToFloat(Guest& g, uint32_t text, uint32_t& bits) {
  BinaryResult result;
  const int32_t status = TextToBinary(g, text, kFloatFormat, result);
  bits = result.high;
  return status;
}

// _fassign_l
int32_t AssignFloat(Guest& g, bool is_double, uint32_t destination, uint32_t text) {
  if (is_double) {
    uint64_t bits;
    const int32_t status = TextToDouble(g, text, bits);
    *At<guest::be<uint64_t>>(destination) = bits;
    return status;
  }
  uint32_t bits;
  const int32_t status = TextToFloat(g, text, bits);
  *At<u32_be>(destination) = bits;
  return status;
}

// The scanf core and the stream reads it makes.

namespace {

constexpr int32_t kErrnoNoMemory = 12;
constexpr int32_t kEndOfFile = -1;
// The C locale's information (__ptlocinfo, a pointer to a LocaleInfo).
constexpr uint32_t kLocaleInfoPointer = 0x8265BA18;
// The float text's buffer on the stack, before it moves to the heap.
constexpr uint32_t kStackTextSize = 350;
constexpr uint32_t kStreamFromDevice = 0x2000, kStreamSetBuffer = 0x400;

void Fail(Guest& g, int32_t code) {
  *At<u32_be>(ErrnoAddress(g)) = uint32_t(code);
  InvalidParameter(g);
}

bool IsSpace(uint8_t c) { return (CharacterClass(c) & kSpaceClass) != 0; }
bool IsDigitClass(uint8_t c) { return (CharacterClass(c) & kDigitClass) != 0; }
bool IsHexDigitClass(uint8_t c) { return (CharacterClass(c) & kHexDigitClass) != 0; }

// The scanf core's decimal point: its locale's conversion data's first character.
uint8_t ScanDecimalPoint() {
  const LocaleInfo* info = At<LocaleInfo>(*At<u32_be>(kLocaleInfoPointer));
  return Byte(*At<u32_be>(info->conversions));
}

}  // namespace

int32_t FillBuffer(Guest& g, Stream* stream) {
  if (stream == nullptr) {
    Fail(g, kErrnoInvalid);
    return kEndOfFile;
  }
  uint32_t flags = stream->flags;
  if ((flags & (kStreamRead | kStreamWrite | kStreamReadWrite)) == 0 ||
      (flags & kStreamString) != 0) {
    return kEndOfFile;
  }
  if ((flags & kStreamWrite) != 0) {
    stream->flags = flags | kStreamError;
    return kEndOfFile;
  }
  flags |= kStreamRead;
  stream->flags = flags;
  if ((flags & (kStreamNoBuffer | kStreamOwnBuffer | kStreamUserBuffer)) == 0) {
    g.Call(sub_8259A200, stream);  // _getbuf
  } else {
    stream->ptr = stream->base;
  }
  const int32_t handle = StreamFile(g, stream);
  const int32_t got = int32_t(g.Call(sub_8259E1E8, handle, stream->base, stream->buffer_size));  // _read
  stream->count = got;
  if (got == 0 || got == -1) {
    stream->count = 0;
    stream->flags = stream->flags | (got == 0 ? kStreamEnd : kStreamError);
    return kEndOfFile;
  }
  if ((stream->flags & (kStreamWrite | kStreamReadWrite)) == 0 &&
      (HandleInfoOf(StreamFile(g, stream)).flags & 0x82) == 0x82) {
    stream->flags = stream->flags | kStreamFromDevice;
  }
  if (stream->buffer_size == 512 && (stream->flags & kStreamOwnBuffer) != 0 &&
      (stream->flags & kStreamSetBuffer) == 0) {
    stream->buffer_size = 4096;
  }
  stream->count = stream->count - 1;
  const uint32_t p = stream->ptr;
  stream->ptr = p + 1;
  return Byte(p);
}

int32_t UngetChar(Guest& g, int32_t ch, Stream* stream) {
  if ((stream->flags & kStreamString) == 0 &&
      HandleInfoOf(StreamFile(g, stream)).text_mode != 0) {
    Fail(g, kErrnoInvalid);
    return kEndOfFile;
  }
  if (ch == kEndOfFile) {
    return kEndOfFile;
  }
  const uint32_t flags = stream->flags;
  if ((flags & kStreamRead) == 0 &&
      ((flags & kStreamReadWrite) == 0 || (flags & kStreamWrite) != 0)) {
    return kEndOfFile;
  }
  if (stream->base == 0) {
    g.Call(sub_8259A200, stream);  // _getbuf
  }
  if (stream->ptr == stream->base) {
    if (stream->count != 0) {
      return kEndOfFile;
    }
    stream->ptr = stream->ptr + 1;
  }
  stream->ptr = stream->ptr - 1;
  if ((stream->flags & kStreamString) != 0) {
    // A string can't be written: the character must be the one already there.
    if (int8_t(Byte(stream->ptr)) != int8_t(ch)) {
      stream->ptr = stream->ptr + 1;
      return kEndOfFile;
    }
  } else {
    Byte(stream->ptr) = uint8_t(ch);
  }
  stream->flags = (stream->flags | kStreamRead) & ~kStreamEnd;
  stream->count = stream->count + 1;
  return ch & 0xFF;
}

uint32_t Recalloc(Guest& g, uint32_t block, uint32_t count, uint32_t size) {
  if (count != 0 && 0xFFFFF000u / count < size) {
    Fail(g, kErrnoNoMemory);
    return 0;
  }
  return memory::Realloc(g, block, count * size);
}

bool GrowScanText(Guest& g, uint32_t used, uint32_t& size, uint32_t& text, uint32_t stack_text,
                  int32_t& on_heap) {
  if (used != size) {
    return true;
  }
  if (text == stack_text) {
    text = memory::Calloc(g, size, 2);
    if (text == 0) {
      return false;
    }
    on_heap = 1;
    CopyBytes(g, text, stack_text, size);
  } else {
    const uint32_t block = Recalloc(g, text, size, 2);
    if (block == 0) {
      return false;
    }
    text = block;
  }
  size <<= 1;
  return true;
}

namespace {

// The scanf core's reads: a character (_inc) and one put back (_un_inc).
struct ScanReader {
  Guest& g;
  Stream* stream;

  int32_t Get() {
    stream->count = stream->count - 1;
    if (stream->count >= 0) {
      const uint32_t p = stream->ptr;
      stream->ptr = p + 1;
      return Byte(p);
    }
    return FillBuffer(g, stream);
  }
  void Unget(int32_t ch) {
    if (ch != kEndOfFile) {
      UngetChar(g, ch, stream);
    }
  }
};

// The variable arguments: 8-byte slots, a pointer in a slot's low word.
struct ScanArguments {
  uint32_t next;
  uint32_t Pointer() {
    const uint32_t slot = (next + 7) & ~7u;
    next = slot + 8;
    return At<u32_be>(slot)[1];
  }
};

}  // namespace

int32_t ScanFormat(Guest& g, Stream* stream, uint32_t format, uint32_t arguments) {
  // The original's frame: the float text at +176 (memcpy copies it), the wide character and
  // its bytes at +96 and +112 (mbtowc's).
  guest::StackFrame frame(g.ctx, 688);
  const uint32_t stack_text = frame.Local(176);
  const uint32_t wide_char = frame.Local(96);
  const uint32_t char_bytes = frame.Local(112);
  uint32_t text = stack_text;
  uint32_t text_size = kStackTextSize;
  int32_t text_on_heap = 0;
  *At<guest::u16_be>(wide_char) = 0;

  if (format == 0 || stream == nullptr ||
      ((stream->flags & kStreamString) == 0 &&
       HandleInfoOf(StreamFile(g, stream)).text_mode != 0)) {
    Fail(g, kErrnoInvalid);
    return -1;
  }

  ScanReader input{g, stream};
  ScanArguments args{arguments};
  int32_t ch = 0;
  int32_t assigned = 0;
  int32_t char_count = 0;
  uint8_t matched = 0;
  uint64_t number64 = 0;
  uint32_t f = format;

  auto finish = [&]() {
    if (text_on_heap == 1) {
      memory::Free(g, text);
    }
    if (ch == kEndOfFile && assigned == 0 && matched == 0) {
      return -1;
    }
    return assigned;
  };

  if (Byte(f) == 0) {
    return assigned;
  }
  while (true) {
    if (IsSpace(Byte(f))) {
      // White space in the format matches any amount of it in the input.
      int32_t c;
      do {
        char_count++;
        c = input.Get();
      } while (c != kEndOfFile && IsSpace(uint8_t(c)));
      char_count--;
      input.Unget(c);
      do {
        f++;
      } while (IsSpace(Byte(f)));
      if (Byte(f) == 0) {
        return finish();
      }
      continue;
    }

    if (Byte(f) != '%') {
      // A literal character (two for a lead byte) must match.
      char_count++;
      ch = input.Get();
      if (Byte(f++) != ch) {
        input.Unget(ch);
        return finish();
      }
      if (IsLeadByte(uint8_t(ch))) {
        const int32_t second = input.Get();
        if (Byte(f++) != second) {
          input.Unget(second);
          input.Unget(ch);
          return finish();
        }
      }
    } else {
      // A conversion: flags, width and size first.
      uint32_t number = 0;
      uint8_t previous = 0;
      int32_t started = 0;
      int32_t width_set = 0;
      int32_t width = 0;
      int8_t reject = 0;
      bool negative = false;
      int8_t suppress = 0;
      int8_t prefix_done = 0;
      bool wide_output = false;
      int8_t wide = 0;
      int8_t size_long = 1;
      int32_t is_64_bit = 0;
      do {
        f++;
        const uint8_t c = Byte(f);
        if (IsDigitClass(c)) {
          width = width * 10 + c - '0';
          width_set++;
          continue;
        }
        switch (c) {
          case 'F':
          case 'N':
            break;
          case '*':
            suppress++;
            break;
          case 'I':
            if (Byte(f + 1) == '6' && Byte(f + 2) == '4') {
              f += 2;
              is_64_bit++;
              number64 = 0;
            } else if (Byte(f + 1) == '3' && Byte(f + 2) == '2') {
              f += 2;
            } else if (Byte(f + 1) != 'd' && Byte(f + 1) != 'i' && Byte(f + 1) != 'o' &&
                       Byte(f + 1) != 'x' && Byte(f + 1) != 'X') {
              prefix_done++;
            }
            break;
          case 'L':
            size_long++;
            break;
          case 'h':
            size_long--;
            wide--;
            break;
          case 'l':
            if (Byte(f + 1) == 'l') {
              f++;
              is_64_bit++;
              number64 = 0;
            } else {
              size_long++;
              wide++;
            }
            break;
          case 'w':
            wide++;
            break;
          default:
            prefix_done++;
            break;
        }
      } while (prefix_done == 0);

      const bool suppressed = suppress != 0;
      uint32_t saved_next = args.next;
      uint32_t pointer = 0;
      if (!suppressed) {
        saved_next = args.next;
        pointer = args.Pointer();
      }
      int8_t stop = 0;
      if (wide == 0) {
        wide = (Byte(f) == 'S' || Byte(f) == 'C') ? 1 : -1;
      }
      int32_t type = Byte(f) | 0x20;
      if (type != 'n') {
        if (type == 'c' || type == '{') {
          char_count++;
          ch = input.Get();
        } else {
          do {
            char_count++;
            ch = input.Get();
          } while (ch != kEndOfFile && IsSpace(uint8_t(ch)));
        }
        if (ch == kEndOfFile) {
          return finish();
        }
      }
      if (width_set != 0 && width == 0) {
        input.Unget(ch);
        return finish();
      }

      enum class Kind { kText, kNumber, kFloat, kCount, kOther } kind = Kind::kOther;
      uint8_t scan_set[32] = {};
      switch (type) {
        case 'c':
          if (width_set == 0) {
            width_set = 1;
            width++;
          }
          wide_output = wide > 0;
          kind = Kind::kText;
          break;
        case 's':
          wide_output = wide > 0;
          kind = Kind::kText;
          break;
        case '{': {
          // %[...]: the scan set, a bit per character; a leading ^ rejects it.
          wide_output = wide > 0;
          uint32_t s = f + 1;
          if (Byte(s) == '^') {
            s++;
            reject = -1;
          }
          if (Byte(s) == ']') {
            previous = ']';
            s++;
            scan_set[']' >> 3] = 1 << (']' & 7);
          }
          while (Byte(s) != ']') {
            const uint8_t c = Byte(s++);
            if (c == '-' && previous != 0 && Byte(s) != ']') {
              const uint8_t next = Byte(s++);
              const uint8_t low = previous < next ? previous : next;
              const uint8_t high = previous < next ? next : previous;
              for (uint8_t x = low; x <= high; x++) {
                scan_set[x >> 3] |= uint8_t(1 << (x & 7));
              }
              previous = 0;
            } else {
              scan_set[c >> 3] |= uint8_t(1 << (c & 7));
              previous = c;
            }
          }
          if (Byte(s) == 0) {
            return finish();
          }
          f = s;
          kind = Kind::kText;
          break;
        }
        case 'i':
          type = 'd';
          [[fallthrough]];
        case 'x': {
          bool sign_read = false;
          if (ch == '-') {
            negative = true;
            sign_read = true;
          } else if (ch == '+') {
            sign_read = true;
          }
          if (sign_read) {
            if (--width == 0 && width_set != 0) {
              stop = 1;
            } else {
              char_count++;
              ch = input.Get();
            }
          }
          if (ch == '0') {
            // A 0x prefix makes it hex; a leading 0 alone makes %i octal.
            char_count++;
            ch = input.Get();
            if (int8_t(ch) == 'x' || int8_t(ch) == 'X') {
              char_count++;
              ch = input.Get();
              if (width_set != 0) {
                width -= 2;
                if (width < 1) {
                  stop++;
                }
              }
              type = 'x';
            } else {
              started = 1;
              if (type == 'x') {
                char_count--;
                input.Unget(ch);
                ch = '0';
              } else {
                if (width_set != 0 && --width == 0) {
                  stop++;
                }
                type = 'o';
              }
            }
          }
          kind = Kind::kNumber;
          break;
        }
        case 'p':
          size_long = 1;
          [[fallthrough]];
        case 'd':
        case 'o':
        case 'u': {
          if (ch == '-' || ch == '+') {
            if (ch == '-') {
              negative = true;
            }
            if (--width == 0 && width_set != 0) {
              stop = 1;
            } else {
              char_count++;
              ch = input.Get();
            }
          }
          kind = Kind::kNumber;
          break;
        }
        case 'e':
        case 'f':
        case 'g':
          kind = Kind::kFloat;
          break;
        case 'n':
          kind = Kind::kCount;
          break;
        default:
          break;
      }

      bool assign = false;
      switch (kind) {
        case Kind::kText: {
          // %c, %s and %[: characters into the buffer (wide ones with %lc, %ls).
          uint32_t start = pointer;
          uint32_t out = pointer;
          char_count--;
          input.Unget(ch);
          while (true) {
            if (width_set != 0 && width-- == 0) {
              break;
            }
            char_count++;
            ch = input.Get();
            bool accept = false;
            if (ch != kEndOfFile) {
              if (type == 'c') {
                accept = true;
              } else if (type == 's') {
                accept = !((ch >= 9 && ch <= 13) || ch == ' ');
              } else if (type == '{') {
                accept = ((int8_t(scan_set[ch >> 3]) ^ reject) & (1 << (ch & 7))) != 0;
              }
            }
            if (!accept) {
              char_count--;
              input.Unget(ch);
              break;
            }
            if (suppressed) {
              start++;
              continue;
            }
            if (wide_output) {
              Byte(char_bytes) = uint8_t(ch);
              if (IsLeadByte(uint8_t(ch))) {
                char_count++;
                Byte(char_bytes + 1) = uint8_t(input.Get());
              }
              *At<guest::u16_be>(wide_char) = '?';
              ByteToWide(wide_char, char_bytes, MostBytesPerChar());
              *At<guest::u16_be>(out) = *At<guest::u16_be>(wide_char);
              out += 2;
            } else {
              Byte(out++) = uint8_t(ch);
            }
            pointer = out;
          }
          if (start == out) {
            return finish();
          }
          if (!suppressed) {
            assigned++;
            if (type != 'c') {
              if (wide_output) {
                *At<guest::u16_be>(pointer) = 0;
              } else {
                Byte(pointer) = 0;
              }
            }
          }
          break;
        }
        case Kind::kNumber: {
          // Digits in the type's base until one doesn't fit or the width runs out.
          auto scan_digits = [&](auto& value) {
            while (stop == 0) {
              const uint8_t c = uint8_t(ch);
              if (type == 'x' || type == 'p') {
                if (IsHexDigitClass(c)) {
                  value <<= 4;
                  if (!IsDigitClass(c)) {
                    ch = int32_t(uint32_t(ch) & ~0x20u) - 7;
                  }
                } else {
                  stop++;
                }
              } else if (IsDigitClass(c)) {
                if (type == 'o') {
                  if (ch >= '8') {
                    stop++;
                  } else {
                    value <<= 3;
                  }
                } else {
                  value *= 10;
                }
              } else {
                stop++;
              }
              if (stop == 0) {
                started++;
                value += std::remove_reference_t<decltype(value)>(int64_t(int32_t(ch - '0')));
                if (width_set != 0 && --width == 0) {
                  stop = 1;
                } else {
                  char_count++;
                  ch = input.Get();
                }
              } else {
                char_count--;
                input.Unget(ch);
              }
            }
          };
          if (is_64_bit != 0) {
            scan_digits(number64);
            if (negative) {
              number64 = 0 - number64;
            }
          } else {
            scan_digits(number);
            if (negative) {
              number = 0 - number;
            }
          }
          if (type == 'F') {
            started = 0;
          }
          if (started == 0) {
            return finish();
          }
          if (!suppressed) {
            assigned++;
            assign = true;
          }
          break;
        }
        case Kind::kCount:
          number = uint32_t(char_count);
          assign = !suppressed && PrintCountAllowed();
          break;
        case Kind::kFloat: {
          // The number's text is gathered, then converted by _fassign.
          uint32_t used = 0;
          if (ch == '-' || ch == '+') {
            if (ch == '-') {
              Byte(text) = '-';
              used = 1;
            }
            width--;
            char_count++;
            ch = input.Get();
          }
          if (width_set == 0) {
            width = -1;
          }
          auto append = [&](uint8_t c) {
            Byte(text + used) = c;
            used++;
            return GrowScanText(g, used, text_size, text, stack_text, text_on_heap);
          };
          while (IsDigitClass(uint8_t(ch))) {
            if (width-- == 0) {
              break;
            }
            started++;
            if (!append(uint8_t(ch))) {
              return finish();
            }
            char_count++;
            ch = input.Get();
          }
          const uint8_t point = ScanDecimalPoint();
          if (int8_t(point) == int8_t(ch) && width-- != 0) {
            char_count++;
            ch = input.Get();
            if (!append(point)) {
              return finish();
            }
            while (IsDigitClass(uint8_t(ch))) {
              if (width-- == 0) {
                break;
              }
              started++;
              if (!append(uint8_t(ch))) {
                return finish();
              }
              char_count++;
              ch = input.Get();
            }
          }
          if (started != 0 && (ch == 'e' || ch == 'E') && width != 0) {
            int32_t exponent_width = width - 1;
            if (!append('e')) {
              return finish();
            }
            char_count++;
            ch = input.Get();
            if (ch == '-' || ch == '+') {
              if (ch == '-' && !append('-')) {
                return finish();
              }
              if (exponent_width-- == 0) {
                exponent_width = 0;
              } else {
                char_count++;
                ch = input.Get();
              }
            }
            while (IsDigitClass(uint8_t(ch))) {
              if (exponent_width-- == 0) {
                break;
              }
              started++;
              if (!append(uint8_t(ch))) {
                return finish();
              }
              char_count++;
              ch = input.Get();
            }
          }
          char_count--;
          input.Unget(ch);
          if (started == 0) {
            return finish();
          }
          if (!suppressed) {
            assigned++;
            Byte(text + used) = 0;
            AssignFloat(g, size_long != 1, pointer, text);
          }
          break;
        }
        case Kind::kOther:
          // Anything else (%%) matches itself.
          if (Byte(f) != ch) {
            input.Unget(ch);
            return finish();
          }
          matched--;
          if (!suppressed) {
            args.next = saved_next;
          }
          break;
      }
      if (assign) {
        if (is_64_bit != 0) {
          *At<guest::be<uint64_t>>(pointer) = number64;
        } else if (size_long != 0) {
          *At<u32_be>(pointer) = number;
        } else {
          *At<guest::u16_be>(pointer) = uint16_t(number);
        }
      }
      matched++;
      f++;
    }

    if (ch == kEndOfFile && !(Byte(f) == '%' && Byte(f + 1) == 'n')) {
      return finish();
    }
    if (Byte(f) == 0) {
      return finish();
    }
  }
}

}  // namespace game::crt

// The overrides

#define SBX_CRT_PARSE_FALLBACK(name) \
  REX_FUNC_PROLOGUE();               \
  if (!SBX_GET(native_c_runtime)) {  \
    __imp__##name(ctx, base);        \
    return;                          \
  }                                  \
  Guest g(ctx, base);

using game::crt::Guest;
using guest::At;
namespace crt = game::crt;

namespace {

void StoreLongDouble12(uint32_t address, const crt::LongDouble12& value) { value.Store(address); }

// A conversion's result words: both for a 64-bit format, the first for a 32-bit one.
void StoreBinary(uint32_t address, const crt::BinaryResult& result) {
  if (result.width == 64) {
    At<guest::u32_be>(address)[1] = result.low;
    At<guest::u32_be>(address)[0] = result.high;
  } else if (result.width == 32) {
    At<guest::u32_be>(address)[0] = result.high;
  }
}

}  // namespace

// __mtold12: r3 the digits (0-9 a byte), r4 their count, r5 the result.
extern "C" REX_FUNC(sub_8259D980) {
  SBX_CRT_PARSE_FALLBACK(sub_8259D980)
  const uint32_t count = ctx.r4.u32;
  std::vector<int8_t> digits(count);
  for (uint32_t i = 0; i < count; i++) {
    digits[i] = int8_t(*At<uint8_t>(ctx.r3.u32 + i));
  }
  crt::DigitsToLongDouble12(g, digits.data(), count, ctx.r5.u32);
}

// __strgtold12_l: r3 the 12-byte result, r4 where the end goes, r5 the text, r6 keep the
// rounding word, r7 the scale, r8 the decimal shift, r9 an implicit E, r10 the locale.
extern "C" REX_FUNC(sub_82599128) {
  SBX_CRT_PARSE_FALLBACK(sub_82599128)
  const uint32_t result = ctx.r3.u32, end = ctx.r4.u32;
  crt::ParsedLongDouble parsed;
  if (!crt::TextToLongDouble12(g, ctx.r5.u32, ctx.r6.u32 != 0, ctx.r7.s32, ctx.r8.s32,
                               ctx.r9.u32 != 0, ctx.r10.u32, parsed)) {
    ctx.r3.u64 = 0;
    return;
  }
  *At<guest::u32_be>(end) = parsed.end;
  StoreLongDouble12(result, parsed.value);
  ctx.r3.s64 = parsed.flags;
}

// _ld12tod: r3 the 12-byte value, r4 the double.
extern "C" REX_FUNC(sub_8259C428) {
  SBX_CRT_PARSE_FALLBACK(sub_8259C428)
  const crt::BinaryResult result =
      crt::LongDouble12ToBinary(crt::LongDouble12::Load(ctx.r3.u32), 0x8265C204);
  StoreBinary(ctx.r4.u32, result);
  ctx.r3.s64 = result.status;
}

// _ld12tof
extern "C" REX_FUNC(sub_8259CB40) {
  SBX_CRT_PARSE_FALLBACK(sub_8259CB40)
  const crt::BinaryResult result =
      crt::LongDouble12ToBinary(crt::LongDouble12::Load(ctx.r3.u32), 0x8265C21C);
  StoreBinary(ctx.r4.u32, result);
  ctx.r3.s64 = result.status;
}

// _atodbl_l: r3 the double, r4 the text.
extern "C" REX_FUNC(sub_8259BB08) {
  SBX_CRT_PARSE_FALLBACK(sub_8259BB08)
  const uint32_t result = ctx.r3.u32;
  uint64_t bits;
  const int32_t status = crt::TextToDouble(g, ctx.r4.u32, bits);
  *At<guest::be<uint64_t>>(result) = bits;
  ctx.r3.s64 = status;
}

// _atoflt_l: r3 the float, r4 the text.
extern "C" REX_FUNC(sub_8259BBB0) {
  SBX_CRT_PARSE_FALLBACK(sub_8259BBB0)
  const uint32_t result = ctx.r3.u32;
  uint32_t bits;
  const int32_t status = crt::TextToFloat(g, ctx.r4.u32, bits);
  *At<guest::u32_be>(result) = bits;
  ctx.r3.s64 = status;
}

// _fassign_l: r3 nonzero for a double, r4 where it goes, r5 the text. r3 is left with the
// conversion's status, as the original leaves it.
extern "C" REX_FUNC(sub_82593928) {
  SBX_CRT_PARSE_FALLBACK(sub_82593928)
  ctx.r3.s64 = crt::AssignFloat(g, ctx.r3.u32 != 0, ctx.r4.u32, ctx.r5.u32);
}

// _fassign
extern "C" REX_FUNC(sub_82593988) {
  SBX_CRT_PARSE_FALLBACK(sub_82593988)
  ctx.r3.s64 = crt::AssignFloat(g, ctx.r3.u32 != 0, ctx.r4.u32, ctx.r5.u32);
}

// isdigit
extern "C" REX_FUNC(sub_82590BB0) {
  SBX_CRT_PARSE_FALLBACK(sub_82590BB0)
  ctx.r3.u64 = crt::CharacterClass(ctx.r3.u32) & crt::kDigitClass;
}

// isxdigit
extern "C" REX_FUNC(sub_82590BD0) {
  SBX_CRT_PARSE_FALLBACK(sub_82590BD0)
  ctx.r3.u64 = crt::CharacterClass(ctx.r3.u32) & crt::kHexDigitClass;
}

// isspace
extern "C" REX_FUNC(sub_82590BF0) {
  SBX_CRT_PARSE_FALLBACK(sub_82590BF0)
  ctx.r3.u64 = crt::CharacterClass(ctx.r3.u32) & crt::kSpaceClass;
}

// The scanf core and its stream reads

// _input_l: r3 the stream, r4 the format, r6 the va_list.
extern "C" REX_FUNC(sub_82597A28) {
  SBX_CRT_PARSE_FALLBACK(sub_82597A28)
  ctx.r3.s64 = crt::ScanFormat(g, At<crt::Stream>(ctx.r3.u32), ctx.r4.u32, ctx.r6.u32);
}

// _filbuf
extern "C" REX_FUNC(sub_82599F00) {
  SBX_CRT_PARSE_FALLBACK(sub_82599F00)
  ctx.r3.s64 = crt::FillBuffer(g, At<crt::Stream>(ctx.r3.u32));
}

// _ungetc_nolock: r3 the character, r4 the stream.
extern "C" REX_FUNC(sub_82592508) {
  SBX_CRT_PARSE_FALLBACK(sub_82592508)
  ctx.r3.s64 = crt::UngetChar(g, ctx.r3.s32, At<crt::Stream>(ctx.r4.u32));
}

// _recalloc
extern "C" REX_FUNC(sub_82594738) {
  SBX_CRT_PARSE_FALLBACK(sub_82594738)
  ctx.r3.u64 = crt::Recalloc(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// The scanf core's float text growth: r3 the characters used, r4 the size, r5 the buffer,
// r6 the stack buffer, r7 the heap flag (the last three in memory).
extern "C" REX_FUNC(sub_82597988) {
  SBX_CRT_PARSE_FALLBACK(sub_82597988)
  guest::u32_be* size = At<guest::u32_be>(ctx.r4.u32);
  guest::u32_be* text = At<guest::u32_be>(ctx.r5.u32);
  guest::i32_be* on_heap = At<guest::i32_be>(ctx.r7.u32);
  uint32_t size_value = *size, text_value = *text;
  int32_t on_heap_value = *on_heap;
  const bool grown =
      crt::GrowScanText(g, ctx.r3.u32, size_value, text_value, ctx.r6.u32, on_heap_value);
  *size = size_value;
  *text = text_value;
  *on_heap = on_heap_value;
  ctx.r3.u64 = grown ? 1 : 0;
}

// isleadbyte: the class bit itself.
extern "C" REX_FUNC(sub_8259C308) {
  SBX_CRT_PARSE_FALLBACK(sub_8259C308)
  ctx.r3.u64 = crt::IsLeadByte(uint8_t(ctx.r3.u32)) ? 0x8000 : 0;
}
