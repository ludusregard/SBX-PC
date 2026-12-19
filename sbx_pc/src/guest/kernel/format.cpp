// The kernel's printf engine (format.h).

#include "guest/kernel/format.h"

#include "game/guest_types.h"

#include <algorithm>
#include <bit>
#include <climits>
#include <cstring>
#include <iomanip>
#include <sstream>

namespace guest::kernel::format {

Arguments Arguments::Variadic(const PPCContext& ctx, uint32_t first) {
  Arguments arguments;
  arguments.ctx_ = &ctx;
  arguments.index_ = first;
  return arguments;
}

Arguments Arguments::List(uint32_t address) {
  Arguments arguments;
  arguments.list_ = address;
  return arguments;
}

uint64_t Arguments::Next64() {
  const uint32_t index = index_++;
  if (!ctx_) {
    return *At<be<uint64_t>>(list_ + 8 * index);
  }
  const PPCRegister* registers[] = {&ctx_->r3, &ctx_->r4, &ctx_->r5, &ctx_->r6,
                                    &ctx_->r7, &ctx_->r8, &ctx_->r9, &ctx_->r10};
  if (index < 8) {
    return registers[index]->u64;
  }
  return *At<be<uint64_t>>(ctx_->r1.u32 + 0x54 + (index - 8) * 8);
}

namespace {

enum Flag : uint32_t {
  kLeftJustify = 1 << 0,
  kLeadingZeros = 1 << 1,
  kPlus = 1 << 2,
  kSpace = 1 << 3,
  kNegative = 1 << 4,
  kAlternate = 1 << 5,  // '#'
  kShort = 1 << 6,
  kLong = 1 << 7,
  kLongLong = 1 << 8,
  kWide = 1 << 9,
  kSigned = 1 << 10,
  kForceLeadingZero = 1 << 11,
  kInvertWide = 1 << 12,  // %C and %S: the other width than the format's
};

// Where the parser is between characters.
enum class State { kText, kStart, kFlags, kWidth, kPrecisionStart, kPrecision, kSize, kType };

// The format text: 8-bit characters, or 16-bit big-endian ones.
template <typename Unit>
class Input {
 public:
  explicit Input(uint32_t address) : address_(address) {}

  // The next character, staying on the terminator once there.
  uint16_t Get() {
    const uint16_t c = Peek(0);
    if (c) {
      address_ += sizeof(Unit);
    }
    return c;
  }

  uint16_t Peek(int32_t offset) const {
    const uint32_t at = address_ + uint32_t(offset) * uint32_t(sizeof(Unit));
    if constexpr (sizeof(Unit) == 1) {
      return *At<uint8_t>(at);
    } else {
      return *At<u16_be>(at);
    }
  }

  void Skip(int32_t count) {
    while (count-- > 0 && Get()) {
    }
  }

 private:
  uint32_t address_;
};

// The output: 8-bit text refuses characters past 0xFF.
bool Put(std::string& out, uint16_t c) {
  if (c >= 0x100) {
    return false;
  }
  out.push_back(char(c));
  return true;
}

bool Put(std::u16string& out, uint16_t c) {
  out.push_back(char16_t(c));
  return true;
}

// A floating point conversion's digits, as the C++ library's streams give them.
std::string FloatText(double value, int32_t precision, uint16_t type, uint32_t flags) {
  if (precision < 0) {
    precision = 6;
  } else if (precision == 0 && type == 'g') {
    precision = 1;
  }
  std::ostringstream text;
  text << std::setprecision(precision);
  if (type == 'f') {
    text << std::fixed;
  } else if (type == 'e' || type == 'E') {
    text << std::scientific;
  } else if (type == 'a' || type == 'A') {
    text << std::hexfloat;
  } else if (type == 'g' || type == 'G') {
    text << std::defaultfloat;
  }
  if (type == 'E' || type == 'G' || type == 'A') {
    text << std::uppercase;
  }
  if (flags & kAlternate) {
    text << std::showpoint;
  }
  text << value;
  return text.str();
}

template <typename Unit, typename Out>
int32_t Run(uint32_t format, Arguments& arguments, Out& out, bool wide_format) {
  Input<Unit> input(format);
  int32_t count = 0;

  State state = State::kText;
  uint32_t flags = 0;
  int32_t width = 0;
  int32_t precision = -1;

  for (uint16_t c = input.Get();; c = input.Get()) {
    if (state == State::kText) {
      if (!c) {
        return count;
      }
      if (c != '%') {
        if (!Put(out, c)) {
          return -1;
        }
        ++count;
        continue;
      }
      state = State::kStart;
      c = input.Get();
    }
    if (!c) {
      return -1;  // The format ended inside a conversion.
    }

    // What the conversion prints: 8-bit text, 16-bit host-order text, or
    // 16-bit guest text (big-endian).
    std::string narrow;
    std::u16string wide;
    uint32_t guest_text = 0;
    int32_t length = 0;
    enum class Text { kNarrow, kWide, kGuestNarrow, kGuestWide } text = Text::kNarrow;
    std::string prefix;

    // The parse, one character per pass; a pass that only reads a flag,
    // width, precision or size goes on to the next character.
    if (state == State::kStart) {
      if (c == '%') {
        state = State::kText;
        if (!Put(out, c)) {
          return -1;
        }
        ++count;
        continue;
      }
      state = State::kFlags;
      flags = 0;
      width = 0;
      precision = -1;
    }
    if (state == State::kFlags) {
      switch (c) {
        case '-': flags |= kLeftJustify; continue;
        case '+': flags |= kPlus; continue;
        case '0': flags |= kLeadingZeros; continue;
        case ' ': flags |= kSpace; continue;
        case '#': flags |= kAlternate; continue;
        default: state = State::kWidth;
      }
    }
    if (state == State::kWidth) {
      if (c == '*') {
        width = int32_t(arguments.Next32());
        if (width < 0) {
          flags |= kLeftJustify;
          width = -width;
        }
        state = State::kPrecisionStart;
        continue;
      }
      if (c >= '0' && c <= '9') {
        width = width * 10 + (c - '0');
        continue;
      }
      state = State::kPrecisionStart;
    }
    if (state == State::kPrecisionStart) {
      if (c == '.') {
        state = State::kPrecision;
        precision = 0;
        continue;
      }
      state = State::kSize;
    } else if (state == State::kPrecision) {
      if (c == '*') {
        precision = int32_t(arguments.Next32());
        if (precision < 0) {
          precision = -1;
        }
        state = State::kSize;
        continue;
      }
      if (c >= '0' && c <= '9') {
        precision = precision * 10 + (c - '0');
        continue;
      }
      state = State::kSize;
    }
    if (state == State::kSize) {
      if (c == 'l') {
        if (input.Peek(0) == 'l') {
          input.Skip(1);
          flags |= kLongLong;
        } else {
          flags |= kLong;
        }
        state = State::kType;
        continue;
      }
      if (c == 'L') {
        state = State::kType;
        continue;
      }
      if (c == 'h') {
        flags |= kShort;
        state = State::kType;
        continue;
      }
      if (c == 'w') {
        flags |= kWide;
        state = State::kType;
        continue;
      }
      if (c == 'I') {
        if (input.Peek(0) == '6' && input.Peek(1) == '4') {
          input.Skip(2);
          flags |= kLongLong;
        } else if (input.Peek(0) == '3' && input.Peek(1) == '2') {
          input.Skip(2);
        }
        state = State::kType;
        continue;
      }
    }

    // The type. A %c or %s's width: l or w wide, h narrow, else the
    // format's own (C and S the other).
    auto is_wide = [&] {
      if (flags & (kLong | kWide)) {
        return true;
      }
      if (flags & kShort) {
        return false;
      }
      return ((flags & kInvertWide) != 0) != wide_format;
    };
    const char* digits = nullptr;
    uint32_t radix = 0;
    switch (c) {
      case 'C':
        flags |= kInvertWide;
        [[fallthrough]];
      case 'c': {
        const bool wide_char = is_wide();
        const uint32_t value = arguments.Next32();
        if (!wide_char) {
          narrow.push_back(char(uint8_t(value)));
          text = Text::kNarrow;
        } else {
          wide.push_back(char16_t(uint16_t(value)));
          text = Text::kWide;
        }
        length = 1;
        break;
      }
      case 'd':
      case 'i':
        flags |= kSigned;
        digits = "0123456789";
        radix = 10;
        break;
      case 'o':
        digits = "01234567";
        radix = 8;
        if (flags & kAlternate) {
          flags |= kForceLeadingZero;
        }
        break;
      case 'u':
        digits = "0123456789";
        radix = 10;
        break;
      case 'x':
      case 'X':
        digits = c == 'x' ? "0123456789abcdef" : "0123456789ABCDEF";
        radix = 16;
        if (flags & kAlternate) {
          prefix = c == 'x' ? "0x" : "0X";
        }
        break;
      case 'p':
        digits = "0123456789ABCDEF";
        radix = 16;
        precision = 8;
        flags = (flags & ~(kLongLong | kShort)) | kLong;
        break;
      case 'e':
      case 'E':
      case 'f':
      case 'g':
      case 'G':
      case 'a':
      case 'A': {
        flags |= kSigned;
        double value = std::bit_cast<double>(arguments.Next64());
        if (value < 0) {
          value = -value;
          flags |= kNegative;
        }
        narrow = FloatText(value, precision, c, flags);
        length = int32_t(narrow.size());
        text = Text::kNarrow;
        break;
      }
      case 'n': {
        // Stores the count so far. The parser stays where it is (at the
        // size or the type), so the next character is read as one
        // (ReXGlue's engine does so).
        const uint32_t address = arguments.Next32();
        if (flags & kShort) {
          *At<u16_be>(address) = uint16_t(count);
        } else {
          *At<u32_be>(address) = uint32_t(count);
        }
        continue;
      }
      case 'S':
        flags |= kInvertWide;
        [[fallthrough]];
      case 's': {
        const uint32_t address = arguments.Next32();
        int32_t cap = precision < 0 ? INT32_MAX : precision;
        if (address == 0) {
          narrow = "(null)";
          length = std::min(int32_t(narrow.size()), cap);
          text = Text::kNarrow;
        } else {
          const bool wide_text = is_wide();
          length = 0;
          if (!wide_text) {
            for (uint32_t at = address; cap > 0 && *At<uint8_t>(at); ++at, --cap) {
              ++length;
            }
          } else {
            for (uint32_t at = address; cap > 0 && *At<u16_be>(at) != 0; at += 2, --cap) {
              ++length;
            }
          }
          guest_text = address;
          text = wide_text ? Text::kGuestWide : Text::kGuestNarrow;
        }
        break;
      }
      default:
        // Unknown (and %Z): nothing but the padding.
        break;
    }

    if (radix != 0) {
      int64_t value;
      if (flags & kLongLong) {
        value = int64_t(arguments.Next64());
      } else if (flags & kLong) {
        value = int32_t(arguments.Next32());
      } else if (flags & kShort) {
        value = int16_t(arguments.Next32());
      } else {
        value = int32_t(arguments.Next32());
      }
      int32_t places = precision >= 0 ? std::min(precision, 512) : 1;
      uint64_t magnitude = uint64_t(value);
      if ((flags & kSigned) && value < 0) {
        magnitude = 0 - magnitude;
        flags |= kNegative;
      }
      if (!(flags & kLongLong)) {
        magnitude &= 0xFFFFFFFF;
      }
      if (magnitude == 0) {
        prefix.clear();
      }
      std::string reversed;
      while (places-- > 0 || magnitude != 0) {
        reversed.push_back(digits[magnitude % radix]);
        magnitude /= radix;
      }
      if ((flags & kForceLeadingZero) && (reversed.empty() || reversed.back() != '0')) {
        reversed.push_back('0');
      }
      narrow.assign(reversed.rbegin(), reversed.rend());
      length = int32_t(narrow.size());
      text = Text::kNarrow;
    }

    if (flags & kSigned) {
      if (flags & kNegative) {
        prefix = "-";
      } else if (flags & kPlus) {
        prefix = "+";
      } else if (flags & kSpace) {
        prefix = " ";
      }
    }

    int32_t padding = width - length - int32_t(prefix.size());
    if (!(flags & (kLeftJustify | kLeadingZeros)) && padding > 0) {
      count += padding;
      for (int32_t i = 0; i < padding; ++i) {
        if (!Put(out, ' ')) {
          return -1;
        }
      }
    }
    count += int32_t(prefix.size());
    for (char p : prefix) {
      if (!Put(out, uint8_t(p))) {
        return -1;
      }
    }
    if ((flags & kLeadingZeros) && !(flags & kLeftJustify) && padding > 0) {
      count += padding;
      for (int32_t i = 0; i < padding; ++i) {
        if (!Put(out, '0')) {
          return -1;
        }
      }
    }
    for (int32_t i = 0; i < length; ++i) {
      uint16_t unit = 0;
      switch (text) {
        case Text::kNarrow: unit = uint8_t(narrow[i]); break;
        case Text::kWide: unit = uint16_t(wide[i]); break;
        case Text::kGuestNarrow: unit = *At<uint8_t>(guest_text + i); break;
        case Text::kGuestWide: unit = *At<u16_be>(guest_text + 2 * i); break;
      }
      if (!Put(out, unit)) {
        return -1;
      }
    }
    count += length;
    if ((flags & kLeftJustify) && padding > 0) {
      count += padding;
      for (int32_t i = 0; i < padding; ++i) {
        if (!Put(out, ' ')) {
          return -1;
        }
      }
    }
    state = State::kText;
  }
}

}  // namespace

int32_t Format(uint32_t format, Arguments& arguments, std::string& out) {
  return Run<uint8_t>(format, arguments, out, false);
}

int32_t FormatWide(uint32_t format, Arguments& arguments, std::u16string& out) {
  return Run<uint16_t>(format, arguments, out, true);
}

}  // namespace guest::kernel::format
