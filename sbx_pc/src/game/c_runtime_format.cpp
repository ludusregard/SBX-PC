// The C runtime's formatted output: the printf core
// (_output_l) and the string formatters over it (sprintf, vsprintf,
// _vsnprintf, printf), the character writers and the stream buffer flush,
// and the float-to-text conversion behind %e, %f, %g and %a.
//
// The core runs the library's own state machine over the format (its class
// and state table in the image) with its quirks kept: a conversion it doesn't
// know prints the last conversion's text again, the width and precision
// pad as the library pads. Floats get the library's digits: the double
// widened to 80 bits and converted in its 12-byte arithmetic
// (c_runtime_long_double.cpp), then rounded and laid out as it lays them out.

#include "game/c_runtime.h"

#include "base/settings.h"
#include "game/memory.h"
#include "game/start_up.h"
#include "game/threads.h"
#include "game/vehicle.h"
#include "game/xapi.h"
#include "renderer/buffers.h"

#include <climits>
#include <cstring>


namespace game::crt {

using guest::At;
using guest::i32_be;
using guest::u16_be;
using guest::u32_be;

namespace {


// The format's character classes and the state machine (0x82070340): a byte per character
// from ' ' to 'x' (its class in the low four bits), and by class and state the next state
// in the high four bits.
constexpr uint32_t kFormatTable = 0x82070340;
// "(null)" and L"(null)" for a null string argument.
constexpr uint32_t kNullText = 0x8207032C;
constexpr uint32_t kNullWideText = 0x8207031C;
// The C locale's information (__initiallocinfo).
constexpr uint32_t kLocaleInfo = 0x8265BA18;
// The standard streams (__iob): stdout and stderr follow stdin.
constexpr uint32_t kStandardOutput = kStandardStreamTable + 32;
constexpr uint32_t kStandardError = kStandardStreamTable + 64;
// The file handles' table (__pioinfo, 32 entries of 44 bytes a block) and the entry a bad
// handle reads (__badioinfo).
constexpr uint32_t kHandleBlocks = 0x8297A660;
constexpr uint32_t kBadHandleInfo = 0x8265BCA0;
// %n is allowed when the cookie and its copy agree (_get_printf_count_output).
constexpr uint32_t kCountOutputSetting = 0x8265BBE0, kSecurityCookie = 0x829735CC;

constexpr int32_t kErrnoInvalid = 22, kErrnoBadFile = 9, kErrnoRange = 34, kErrnoIllegalSequence = 42;

// The format flags.
enum FormatFlags : uint32_t {
  kSign = 0x1,           // +
  kSignSpace = 0x2,      // ' '
  kLeft = 0x4,           // -
  kLeadingZeros = 0x8,   // 0
  kLong = 0x10,          // l
  kShort = 0x20,         // h
  kSigned = 0x40,        // a signed conversion
  kAlternate = 0x80,     // #
  kNegative = 0x100,
  kForceOctal = 0x200,
  kWide = 0x800,         // w, or %C and %S
  kLongLong = 0x1000,    // ll
  kInt64 = 0x8000,       // I64
};

// The states of the format's state machine.
enum FormatState { kNormal, kPercent, kFlag, kWidth, kDot, kPrecision, kSize, kType };

void SetErrno(Guest& g, int32_t code) { *At<u32_be>(ErrnoAddress(g)) = uint32_t(code); }

// The next argument of a va_list: each takes an 8-byte slot; a 32-bit one sits in the
// slot's low word.
struct Arguments {
  uint32_t next;
  uint32_t Slot() {
    const uint32_t slot = next;
    next += 8;
    return slot;
  }
  uint32_t Word() { return *At<u32_be>(Slot() + 4); }
  uint64_t Doubleword() { return guest::be<uint64_t>(*At<guest::be<uint64_t>>(Slot())); }
};

}  // namespace

int32_t StreamFile(Guest& g, Stream* stream) {
  if (stream == nullptr) {
    SetErrno(g, kErrnoInvalid);
    InvalidParameter(g);
    return -1;
  }
  return stream->file;
}

const HandleInfo& HandleInfoOf(int32_t handle) {
  if (handle == -1 || handle == -2) {
    return *At<HandleInfo>(kBadHandleInfo);
  }
  return At<HandleInfo>(*At<u32_be>(kHandleBlocks + uint32_t(handle >> 5) * 4))[handle & 31];
}

bool IsLeadByte(uint8_t c) {
  const uint32_t ctype = *At<u32_be>(*At<u32_be>(kLocaleInfo) + 200);
  return (*At<u16_be>(ctype + c * 2u) & 0x8000) != 0;
}

namespace {

// A file handle's text-mode byte: nonzero for a stream _output_l won't write.
uint8_t HandleTextMode(Guest& g, Stream* stream) {
  return HandleInfoOf(StreamFile(g, stream)).text_mode;
}

}  // namespace

void InvalidParameter(Guest& g) {
  const uint32_t handler = *At<u32_be>(0x8297A760);
  if (handler != 0) {
    g.CallAddress(handler, 0u, 0u, 0u, 0u, 0u);
    return;
  }
  *At<u32_be>(0x8297A64C) = 0;  // _crt_debugger_hook(2)
  ::guest::Trap(g.ctx, g.base, 22);
}

bool PrintCountAllowed() {
  return (*At<u32_be>(kCountOutputSetting) | 1) == *At<u32_be>(kSecurityCookie);
}

int FlushBuffer(Guest& g, int ch, Stream* stream) {
  const int32_t handle = StreamFile(g, stream);
  const uint32_t flags = stream->flags;
  const auto fail = [&]() {
    stream->flags = stream->flags | kStreamError;
    return -1;
  };
  if ((flags & (kStreamWrite | kStreamReadWrite)) == 0) {
    SetErrno(g, kErrnoBadFile);
    return fail();
  }
  if (flags & kStreamString) {
    SetErrno(g, kErrnoRange);
    return fail();
  }
  // A stream that was reading switches to writing at its end.
  if (flags & kStreamRead) {
    stream->count = 0;
    if ((flags & kStreamEnd) == 0) {
      return fail();
    }
    stream->ptr = uint32_t(stream->base);
    stream->flags = flags & ~kStreamRead;
  }
  stream->count = 0;
  stream->flags = (stream->flags & ~kStreamEnd) | kStreamWrite;
  if ((stream->flags & (kStreamNoBuffer | kStreamOwnBuffer | kStreamUserBuffer)) == 0) {
    const uint32_t address = guest::AddressOf(stream);
    const bool standard = address == kStandardOutput || address == kStandardError;
    if (!standard || !game::DebugSwitchOff()) {  // _isatty: always 0
      game::crt::GiveStreamBuffer(g, stream);  // _getbuf
    }
  }
  // The character goes out through a word in guest memory (the library writes its first byte
  // when the stream has no buffer).
  guest::StackFrame frame(g.ctx, 128);
  const uint32_t ch_word = frame.Local(80);
  *At<u32_be>(ch_word) = uint32_t(ch);
  int32_t to_write, written = 0;
  if (stream->flags & (kStreamOwnBuffer | kStreamUserBuffer)) {
    const uint32_t buffer = stream->base;
    to_write = int32_t(uint32_t(stream->ptr) - buffer);
    stream->count = stream->buffer_size - 1;
    stream->ptr = buffer + 1;
    if (to_write > 0) {
      written = int32_t(crt::Write(g, handle, buffer, to_write));  // _write
    } else {
      // Appending: to the end of the file first.
      if (HandleInfoOf(handle).flags & 0x20) {
        // _lseeki64(handle, 0, SEEK_END); -1 on an error (its low word checked: the console's
        // files are under 4 GB).
        if (crt::SeekHandle(g, handle, 0u, 2u) == 0xFFFFFFFFu) {
          return fail();
        }
      }
    }
    *At<uint8_t>(buffer) = uint8_t(ch);
  } else {
    to_write = 1;
    written = int32_t(crt::Write(g, handle, ch_word, 1u));  // _write
  }
  if (written != to_write) {
    return fail();
  }
  return ch & 0xFF;
}

void WriteChar(Guest& g, int ch, Stream* stream, int32_t* written) {
  if ((stream->flags & kStreamString) && stream->base == 0u) {
    // Counting only (_vscprintf).
    (*written)++;
    return;
  }
  int result;
  stream->count = stream->count - 1;
  if (stream->count >= 0) {
    *At<uint8_t>(stream->ptr) = uint8_t(ch);
    stream->ptr = stream->ptr + 1;
    result = ch & 0xFF;
  } else {
    result = FlushBuffer(g, int8_t(ch), stream);
  }
  if (result == -1) {
    *written = -1;
  } else {
    (*written)++;
  }
}

void WriteChars(Guest& g, uint32_t text, int32_t length, Stream* stream, int32_t* written) {
  if ((stream->flags & kStreamString) && stream->base == 0u) {
    *written += length;
    return;
  }
  while (length > 0) {
    length--;
    WriteChar(g, *At<uint8_t>(text), stream, written);
    text++;
    if (*written == -1) {
      // A character with no multibyte form prints as '?'; any other error stops.
      if (int32_t(*At<u32_be>(ErrnoAddress(g))) != kErrnoIllegalSequence) {
        return;
      }
      WriteChar(g, '?', stream, written);
    }
  }
}

namespace {

// _output_l's frame: the buffers callees see.
constexpr uint32_t kTextLengthWord = 84;   // wctomb_s's count for %lc
constexpr uint32_t kPrefix = 88;           // the sign or "0x"
constexpr uint32_t kWideCount = 112;       // wctomb_s's count for a wide string
constexpr uint32_t kWideBytes = 116;       // and its bytes
constexpr uint32_t kTextBuffer = 144;      // 512 bytes: a conversion's text
constexpr uint32_t kTextBufferLast = 655;  // where the digits are built, last to first
constexpr int32_t kTextBufferSize = 512;
constexpr uint32_t kDebugBuffer = 656;     // 512 bytes: stdout's and stderr's text
constexpr uint32_t kOutputFrame = 1328;

// The digits of a whole number, last to first, before `end`; returns the first.
uint32_t WriteDigits(uint64_t number, uint32_t radix, int32_t precision, uint32_t hex_offset,
                     uint32_t end) {
  uint32_t at = end;
  while (precision-- > 0 || number != 0) {
    const uint32_t digit = uint32_t(number % radix);
    number /= radix;
    uint32_t c = digit + '0';
    if (int32_t(c) > '9') {
      c += hex_offset;
    }
    *At<uint8_t>(at) = uint8_t(c);
    at--;
  }
  return at + 1;
}

}  // namespace

int32_t FormatOutput(Guest& g, Stream* stream, uint32_t format, uint32_t arguments) {
  const auto invalid = [&]() {
    SetErrno(g, kErrnoInvalid);
    InvalidParameter(g);
    return -1;
  };
  if (stream == nullptr) {
    return invalid();
  }
  if ((stream->flags & kStreamString) == 0) {
    // A file stream in a text or wide mode isn't written here.
    if ((HandleTextMode(g, stream) & 0xFE) != 0 || (HandleTextMode(g, stream) & 1) != 0) {
      return invalid();
    }
  }
  if (format == 0) {
    return invalid();
  }
  guest::StackFrame frame(g.ctx, kOutputFrame);
  const uint32_t address = guest::AddressOf(stream);
  if (address == kStandardOutput || address == kStandardError) {
    // stdout and stderr go to the debugger's output, at most 511 characters.
    const uint32_t buffer = frame.Local(kDebugBuffer);
    int32_t length = FormatToBufferCounted(g, buffer, 512, format, arguments);
    if (length == -1) {
      length = 511;
      At<uint8_t>(buffer)[511] = 0;
    }
    game::xapi::OutputDebugText(g, buffer);  // OutputDebugStringA
    return length;
  }

  Arguments args{arguments};
  const uint8_t* table = At<uint8_t>(kFormatTable);
  const uint32_t prefix = frame.Local(kPrefix);
  uint32_t flags = 0;
  int32_t precision = -1, width = 0, prefix_length = 0, hex_offset = 0;
  bool no_output = false, wide_text = false, capital_exponent = false;
  int32_t written = 0;  // the characters written, -1 after an error
  int32_t text_length = 0;
  uint32_t text = 0;    // the conversion's text (guest address)
  uint32_t heap_buffer = 0;
  int state = kNormal;

  uint8_t ch = *At<uint8_t>(format);
  while (ch != 0) {
    format++;
    if (written < 0) {
      break;
    }
    const int c = int8_t(ch);
    const uint32_t char_class = (c >= ' ' && c <= 'x') ? table[c - ' '] & 0xF : 0;
    state = int8_t(table[char_class * 8 + uint32_t(state)]) >> 4;
    bool convert = false;
    switch (state) {
      case kNormal:
        wide_text = false;
        if (IsLeadByte(ch)) {
          WriteChar(g, c, stream, &written);
          ch = *At<uint8_t>(format);
          format++;
          if (ch == 0) {
            return invalid();
          }
        }
        WriteChar(g, int8_t(ch), stream, &written);
        break;
      case kPercent:
        flags = 0;
        precision = -1;
        capital_exponent = false;
        wide_text = false;
        no_output = false;
        width = 0;
        prefix_length = 0;
        break;
      case kFlag:
        switch (c) {
          case ' ': flags |= kSignSpace; break;
          case '#': flags |= kAlternate; break;
          case '+': flags |= kSign; break;
          case '-': flags |= kLeft; break;
          case '0': flags |= kLeadingZeros; break;
        }
        break;
      case kWidth:
        if (c == '*') {
          width = int32_t(args.Word());
          if (width < 0) {
            flags |= kLeft;
            width = -width;
          }
        } else {
          width = width * 10 + c - '0';
        }
        break;
      case kDot:
        precision = 0;
        break;
      case kPrecision:
        if (c == '*') {
          precision = int32_t(args.Word());
          if (precision < 0) {
            precision = -1;
          }
        } else {
          precision = precision * 10 + c - '0';
        }
        break;
      case kSize:
        if (c == 'I') {
          const uint8_t next = At<uint8_t>(format)[0], after = At<uint8_t>(format)[1];
          if (next == '6' && after == '4') {
            format += 2;
            flags |= kInt64;
          } else if (next == '3' && after == '2') {
            format += 2;
            flags &= ~kInt64;
          } else if (next != 'd' && next != 'i' && next != 'o' && next != 'u' && next != 'x' &&
                     next != 'X') {
            // Not a size: 'I' prints as itself.
            state = kNormal;
            wide_text = false;
            if (IsLeadByte(ch)) {
              WriteChar(g, c, stream, &written);
              ch = *At<uint8_t>(format);
              format++;
              if (ch == 0) {
                return invalid();
              }
            }
            WriteChar(g, int8_t(ch), stream, &written);
          }
        } else if (c == 'h') {
          flags |= kShort;
        } else if (c == 'l') {
          if (*At<uint8_t>(format) == 'l') {
            format++;
            flags |= kLongLong;
          } else {
            flags |= kLong;
          }
        } else if (c == 'w') {
          flags |= kWide;
        }
        break;
      case kType:
        convert = true;
        break;
      default:
        break;
    }

    if (convert) {
      int c_type = c;
      bool format_number = false;
      uint32_t radix = 10;
      switch (c_type) {
        case 'C':
          if ((flags & (kShort | kLong | kWide)) == 0) {
            flags |= kWide;
          }
          [[fallthrough]];
        case 'c': {
          const uint32_t slot = args.Slot();
          const uint32_t buffer = frame.Local(kTextBuffer);
          if (flags & (kLong | kWide)) {
            const uint16_t wide = At<u16_be>(slot)[3];  // the slot's low halfword
            *At<u32_be>(frame.Local(kTextLengthWord)) = uint32_t(text_length);
            if (game::crt::WideCharToByte(g, frame.Local(kTextLengthWord), buffer, 512u, wide) != 0) {
              no_output = true;  // wctomb_s
            }
            text_length = int32_t(*At<u32_be>(frame.Local(kTextLengthWord)));
          } else {
            *At<uint8_t>(buffer) = uint8_t(At<u32_be>(slot)[1]);  // the slot's low word
            text_length = 1;
          }
          text = buffer;
          break;
        }
        case 'Z': {
          // A counted string (ANSI_STRING or UNICODE_STRING).
          const CountedString* counted = At<CountedString>(args.Word());
          if (counted == nullptr || counted->text == 0u) {
            text = kNullText;
            text_length = int32_t(std::strlen(At<char>(text)));
          } else {
            text = counted->text;
            if (flags & kWide) {
              text_length = int16_t(counted->length) / 2;
              wide_text = true;
            } else {
              text_length = int16_t(counted->length);
              wide_text = false;
            }
          }
          break;
        }
        case 'S':
          if ((flags & (kShort | kLong | kWide)) == 0) {
            flags |= kWide;
          }
          [[fallthrough]];
        case 's': {
          int32_t most = precision == -1 ? INT_MAX : precision;
          text = args.Word();
          if (flags & (kLong | kWide)) {
            if (text == 0) {
              text = kNullWideText;
            }
            wide_text = true;
            uint32_t at = text;
            while (most != 0) {
              const uint16_t w = *At<u16_be>(at);
              most--;
              if (w == 0) {
                break;
              }
              at += 2;
            }
            text_length = int32_t(at - text) >> 1;
          } else {
            if (text == 0) {
              text = kNullText;
            }
            uint32_t at = text;
            while (most != 0) {
              const uint8_t b = *At<uint8_t>(at);
              most--;
              if (b == 0) {
                break;
              }
              at++;
            }
            text_length = int32_t(at - text);
          }
          break;
        }
        case 'n': {
          const uint32_t target = args.Word();
          if (!PrintCountAllowed()) {
            return invalid();
          }
          if (flags & kShort) {
            *At<guest::be<uint16_t>>(target) = uint16_t(written);
          } else {
            *At<u32_be>(target) = uint32_t(written);
          }
          no_output = true;
          break;
        }
        case 'E':
        case 'G':
        case 'A':
          capital_exponent = true;
          c_type += 'a' - 'A';
          [[fallthrough]];
        case 'e':
        case 'f':
        case 'g':
        case 'a': {
          flags |= kSigned;
          text = frame.Local(kTextBuffer);
          int32_t buffer_size = kTextBufferSize;
          if (precision < 0) {
            precision = 6;
          } else if (precision == 0) {
            if (int8_t(c_type) == 'g') {
              precision = 1;
            }
          } else {
            if (precision > 512) {
              precision = 512;
            }
            if (precision > 163) {
              // A long precision gets a buffer from the heap.
              heap_buffer = memory::Malloc(g, uint32_t(precision + 349));
              if (heap_buffer != 0) {
                text = heap_buffer;
                buffer_size = precision + 349;
              } else {
                precision = 163;
              }
            }
          }
          const uint64_t value = args.Doubleword();
          const int32_t type = int8_t(c_type);
          ConvertFloat(g, value, text, uint32_t(buffer_size), type, precision, capital_exponent);
          const bool alternate = (flags & kAlternate) != 0;
          if (alternate && precision == 0) {
            ForceDecimalPoint(text);
          }
          if (type == 'g' && !alternate) {
            CropZeros(text);
          }
          if (*At<uint8_t>(text) == '-') {
            flags |= kNegative;
            text++;
          }
          text_length = int32_t(std::strlen(At<char>(text)));
          break;
        }
        case 'd':
        case 'i':
          flags |= kSigned;
          [[fallthrough]];
        case 'u':
          radix = 10;
          format_number = true;
          break;
        case 'p':
          precision = 8;
          [[fallthrough]];
        case 'X':
        case 'x':
          hex_offset = c_type == 'x' ? 39 : 7;  // to 'a' or 'A' after '9'
          radix = 16;
          if (flags & kAlternate) {
            *At<uint8_t>(prefix) = '0';
            At<uint8_t>(prefix)[1] = uint8_t(hex_offset + 81);  // 'x' or 'X'
            prefix_length = 2;
          }
          format_number = true;
          break;
        case 'o':
          radix = 8;
          if (flags & kAlternate) {
            flags |= kForceOctal;
          }
          format_number = true;
          break;
        default:
          // Not a conversion: the last text goes out again.
          break;
      }

      if (format_number) {
        uint64_t number;
        if (flags & (kInt64 | kLongLong)) {
          number = args.Doubleword();
        } else if (flags & kShort) {
          const uint32_t word = args.Word();
          number = (flags & kSigned) ? uint64_t(int64_t(int16_t(word))) : uint64_t(word & 0xFFFF);
        } else {
          const uint32_t word = args.Word();
          number = (flags & kSigned) ? uint64_t(int64_t(int32_t(word))) : uint64_t(word);
        }
        if ((flags & kSigned) && int64_t(number) < 0) {
          number = uint64_t(-int64_t(number));
          flags |= kNegative;
        }
        if ((flags & (kInt64 | kLongLong)) == 0) {
          number &= 0xFFFFFFFFull;
        }
        if (precision < 0) {
          precision = 1;
        } else {
          flags &= ~kLeadingZeros;
          if (precision > 512) {
            precision = 512;
          }
        }
        if (number == 0) {
          prefix_length = 0;
        }
        const uint32_t end = frame.Local(kTextBufferLast);
        text = WriteDigits(number, radix, precision, uint32_t(hex_offset), end);
        text_length = int32_t(end + 1 - text);
        if (flags & kForceOctal) {
          if (text_length == 0 || *At<uint8_t>(text) != '0') {
            text--;
            *At<uint8_t>(text) = '0';
            text_length++;
          }
        }
      }

      if (!no_output) {
        if (flags & kSigned) {
          if (flags & kNegative) {
            *At<uint8_t>(prefix) = '-';
            prefix_length = 1;
          } else if (flags & kSign) {
            *At<uint8_t>(prefix) = '+';
            prefix_length = 1;
          } else if (flags & kSignSpace) {
            *At<uint8_t>(prefix) = ' ';
            prefix_length = 1;
          }
        }
        const int32_t padding = width - text_length - prefix_length;
        if ((flags & (kLeft | kLeadingZeros)) == 0) {
          for (int32_t i = padding; i > 0; i--) {
            WriteChar(g, ' ', stream, &written);
            if (written == -1) {
              break;
            }
          }
        }
        WriteChars(g, prefix, prefix_length, stream, &written);
        if ((flags & kLeadingZeros) && (flags & kLeft) == 0) {
          for (int32_t i = padding; i > 0; i--) {
            WriteChar(g, '0', stream, &written);
            if (written == -1) {
              break;
            }
          }
        }
        if (wide_text && text_length > 0) {
          uint32_t at = text;
          for (int32_t left = text_length; left != 0;) {
            const uint16_t w = *At<u16_be>(at);
            left--;
            at += 2;
            if (game::crt::WideCharToByte(g, frame.Local(kWideCount), frame.Local(kWideBytes), 6u, w) != 0 ||
                *At<u32_be>(frame.Local(kWideCount)) == 0u) {  // wctomb_s
              written = -1;
              break;
            }
            WriteChars(g, frame.Local(kWideBytes), int32_t(*At<u32_be>(frame.Local(kWideCount))),
                       stream, &written);
          }
        } else {
          WriteChars(g, text, text_length, stream, &written);
        }
        if (written >= 0 && (flags & kLeft)) {
          for (int32_t i = padding; i > 0; i--) {
            WriteChar(g, ' ', stream, &written);
            if (written == -1) {
              break;
            }
          }
        }
      }
      if (heap_buffer != 0) {
        memory::Free(g, heap_buffer);
        heap_buffer = 0;
      }
    }
    ch = *At<uint8_t>(format);
  }
  return written;
}

namespace {

// A string stream over `buffer` for at most `room` characters (sprintf's FILE).
int32_t FormatToString(Guest& g, uint32_t buffer, int32_t room, uint32_t format,
                       uint32_t arguments) {
  guest::StackFrame frame(g.ctx, 144);
  Stream* stream = At<Stream>(frame.Local(80));
  stream->ptr = buffer;
  stream->count = room;
  stream->base = buffer;
  stream->flags = kStreamWrite | kStreamString;
  const int32_t length = FormatOutput(g, stream, format, arguments);
  if (buffer == 0) {
    return length;
  }
  // The terminator, through the flush when the buffer is full.
  stream->count = stream->count - 1;
  if (stream->count >= 0) {
    *At<uint8_t>(stream->ptr) = 0;
  } else {
    FlushBuffer(g, 0, stream);
  }
  return length;
}

}  // namespace

int32_t FormatToBuffer(Guest& g, uint32_t buffer, uint32_t format, uint32_t arguments) {
  if (format == 0 || buffer == 0) {
    SetErrno(g, kErrnoInvalid);
    InvalidParameter(g);
    return -1;
  }
  return FormatToString(g, buffer, INT_MAX, format, arguments);
}

int32_t FormatToBufferCounted(Guest& g, uint32_t buffer, uint32_t size, uint32_t format,
                              uint32_t arguments) {
  if (format == 0 || (size != 0 && buffer == 0)) {
    SetErrno(g, kErrnoInvalid);
    InvalidParameter(g);
    return -1;
  }
  return FormatToString(g, buffer, size > uint32_t(INT_MAX) ? INT_MAX : int32_t(size), format,
                        arguments);
}


// Wide output

int32_t ByteToWide(uint32_t destination, uint32_t source, uint32_t count) {
  if (source == 0 || count == 0) {
    return 0;
  }
  const uint8_t b = *At<uint8_t>(source);
  if (b == 0) {
    if (destination != 0) {
      *At<u16_be>(destination) = 0;
    }
    return 0;
  }
  if (destination != 0) {
    *At<u16_be>(destination) = b;
  }
  return 1;
}

uint32_t MostBytesPerChar() { return *At<u32_be>(*At<u32_be>(kLocaleInfo) + 172); }

void WriteWideChar(Guest& g, uint16_t ch, Stream* stream, int32_t* written) {
  if ((stream->flags & kStreamString) && stream->base == 0u) {
    (*written)++;
    return;
  }
  uint32_t result;
  const uint32_t address = guest::AddressOf(stream);
  if (address == kStandardOutput || address == kStandardError || (stream->flags & kStreamString) == 0) {
    result = crt::PutWideChar(g, ch, stream);  // _putwc_nolock: the file and debugger paths
  } else {
    stream->count = stream->count - 2;
    if (stream->count >= 0) {
      *At<u16_be>(stream->ptr) = ch;
      stream->ptr = stream->ptr + 2;
      result = ch;
    } else {
      result = crt::FlushWideBuffer(g, ch, stream);  // _flswbuf
    }
  }
  if ((result & 0xFFFF) == 0xFFFF) {
    *written = -1;
  } else {
    (*written)++;
  }
}

namespace {

// Wide characters from `text` (the library's loop: a character it can't write turns into
// '?', any other error stops).
void WriteWideChars(Guest& g, uint32_t text, int32_t length, Stream* stream, int32_t* written,
                    bool* stopped) {
  if ((stream->flags & kStreamString) && stream->base == 0u) {
    *written += length;
    return;
  }
  for (int32_t left = length; left > 0;) {
    const uint16_t ch = *At<u16_be>(text);
    left--;
    WriteWideChar(g, ch, stream, written);
    text += 2;
    if (*written == -1) {
      if (int32_t(*At<u32_be>(ErrnoAddress(g))) != kErrnoIllegalSequence) {
        *stopped = true;
        return;
      }
      WriteWideChar(g, '?', stream, written);
    }
  }
}

// _woutput_l's frame.
constexpr uint32_t kWideOneChar = 84;     // a converted character
constexpr uint32_t kNarrowChar = 86;      // %hc's byte and its terminator
constexpr uint32_t kWidePrefix = 88;      // the sign or "0x", wide
constexpr uint32_t kWideTextBuffer = 128;  // 512 bytes
constexpr uint32_t kWideDigitsLast = 639;
constexpr uint32_t kWideDebugBuffer = 1152;  // 512 wide characters
constexpr uint32_t kWideOutputFrame = 2336;

}  // namespace

int32_t FormatWideOutput(Guest& g, Stream* stream, uint32_t format, uint32_t arguments) {
  const auto invalid = [&]() {
    SetErrno(g, kErrnoInvalid);
    InvalidParameter(g);
    return -1;
  };
  if (stream == nullptr || format == 0) {
    return invalid();
  }
  guest::StackFrame frame(g.ctx, kWideOutputFrame);
  const uint32_t address = guest::AddressOf(stream);
  if (address == kStandardOutput || address == kStandardError) {
    // stdout and stderr go to the debugger's output, at most 511 characters.
    const uint32_t buffer = frame.Local(kWideDebugBuffer);
    int32_t length = FormatWideToBufferCounted(g, buffer, 512, format, arguments);
    if (length == -1) {
      length = 511;
      At<u16_be>(buffer)[511] = 0;
    }
    game::xapi::OutputDebugWideText(g, buffer);  // OutputDebugStringW
    return length;
  }

  Arguments args{arguments};
  const uint8_t* table = At<uint8_t>(kFormatTable);
  const uint32_t prefix = frame.Local(kWidePrefix);
  uint32_t flags = 0;
  int32_t precision = -1, width = 0, prefix_length = 0, hex_offset = 0;
  bool no_output = false, wide_text = false, capital_exponent = false;
  int32_t written = 0;
  int32_t text_length = 0;
  uint32_t text = 0;
  uint32_t heap_buffer = 0;
  int state = kNormal;

  uint16_t ch = *At<u16_be>(format);
  while (ch != 0) {
    format += 2;
    if (written < 0) {
      break;
    }
    const uint32_t char_class = (ch >= ' ' && ch <= 'x') ? table[ch - ' '] & 0xF : 0;
    state = int8_t(table[char_class * 8 + uint32_t(state)]) >> 4;
    bool convert = false;
    const auto write_normal = [&]() {
      wide_text = true;
      WriteWideChar(g, ch, stream, &written);
    };
    switch (state) {
      case kNormal:
        write_normal();
        break;
      case kPercent:
        capital_exponent = false;
        no_output = false;
        width = 0;
        prefix_length = 0;
        flags = 0;
        precision = -1;
        wide_text = false;
        break;
      case kFlag:
        switch (ch) {
          case ' ': flags |= kSignSpace; break;
          case '#': flags |= kAlternate; break;
          case '+': flags |= kSign; break;
          case '-': flags |= kLeft; break;
          case '0': flags |= kLeadingZeros; break;
        }
        break;
      case kWidth:
        if (ch == '*') {
          width = int32_t(args.Word());
          if (width < 0) {
            flags |= kLeft;
            width = -width;
          }
        } else {
          width = width * 10 + ch - '0';
        }
        break;
      case kDot:
        precision = 0;
        break;
      case kPrecision:
        if (ch == '*') {
          precision = int32_t(args.Word());
          if (precision < 0) {
            precision = -1;
          }
        } else {
          precision = precision * 10 + ch - '0';
        }
        break;
      case kSize:
        if (ch == 'I') {
          const uint16_t next = At<u16_be>(format)[0], after = At<u16_be>(format)[1];
          if (next == '6' && after == '4') {
            format += 4;
            flags |= kInt64;
          } else if (next == '3' && after == '2') {
            format += 4;
            flags &= ~kInt64;
          } else if (next != 'd' && next != 'i' && next != 'o' && next != 'u' && next != 'x' &&
                     next != 'X') {
            state = kNormal;
            write_normal();
          }
        } else if (ch == 'h') {
          flags |= kShort;
        } else if (ch == 'l') {
          if (*At<u16_be>(format) == 'l') {
            format += 2;
            flags |= kLongLong;
          } else {
            flags |= kLong;
          }
        } else if (ch == 'w') {
          flags |= kWide;
        }
        break;
      case kType:
        convert = true;
        break;
      default:
        break;
    }

    if (convert) {
      uint32_t c_type = ch;
      bool format_number = false;
      uint32_t radix = 10;
      switch (c_type) {
        case 'C':
          if ((flags & (kShort | kLong | kWide)) == 0) {
            flags |= kShort;  // %C in a wide format is a narrow character
          }
          [[fallthrough]];
        case 'c': {
          text_length = 1;
          wide_text = true;
          const uint16_t value = uint16_t(args.Word());
          *At<u16_be>(frame.Local(kWideOneChar)) = value;
          const uint32_t buffer = frame.Local(kWideTextBuffer);
          if (flags & kShort) {
            *At<uint8_t>(frame.Local(kNarrowChar)) = uint8_t(value);
            *At<uint8_t>(frame.Local(kNarrowChar) + 1) = 0;
            if (ByteToWide(buffer, frame.Local(kNarrowChar), MostBytesPerChar()) < 0) {
              no_output = true;
            }
          } else {
            *At<u16_be>(buffer) = value;
          }
          text = buffer;
          break;
        }
        case 'Z': {
          const CountedString* counted = At<CountedString>(args.Word());
          if (counted == nullptr || counted->text == 0u) {
            text = kNullText;
            text_length = int32_t(std::strlen(At<char>(text)));
          } else {
            text = counted->text;
            if (flags & kWide) {
              text_length = int16_t(counted->length) / 2;
              wide_text = true;
            } else {
              text_length = int16_t(counted->length);
              wide_text = false;
            }
          }
          break;
        }
        case 'S':
          if ((flags & (kShort | kLong | kWide)) == 0) {
            flags |= kShort;  // %S in a wide format is a narrow string
          }
          [[fallthrough]];
        case 's': {
          const int32_t most = precision == -1 ? INT_MAX : precision;
          text = args.Word();
          if (flags & kShort) {
            // A narrow string: its length in characters, a lead byte taking two bytes.
            if (text == 0) {
              text = kNullText;
            }
            text_length = 0;
            if (most > 0) {
              uint32_t at = text;
              do {
                const uint8_t b = *At<uint8_t>(at);
                if (b == 0) {
                  break;
                }
                if (IsLeadByte(b)) {
                  at++;
                }
                text_length++;
                at++;
              } while (text_length < most);
            }
          } else {
            if (text == 0) {
              text = kNullWideText;
            }
            wide_text = true;
            uint32_t at = text;
            for (int32_t left = most; left != 0;) {
              const uint16_t w = *At<u16_be>(at);
              left--;
              if (w == 0) {
                break;
              }
              at += 2;
            }
            text_length = int32_t(at - text) >> 1;
          }
          break;
        }
        case 'n': {
          const uint32_t target = args.Word();
          if (!PrintCountAllowed()) {
            return invalid();
          }
          if (flags & kShort) {
            *At<guest::be<uint16_t>>(target) = uint16_t(written);
          } else {
            *At<u32_be>(target) = uint32_t(written);
          }
          no_output = true;
          break;
        }
        case 'E':
        case 'G':
        case 'A':
          capital_exponent = true;
          c_type = (c_type + 32) & 0xFFFF;
          [[fallthrough]];
        case 'e':
        case 'f':
        case 'g':
        case 'a': {
          flags |= kSigned;
          text = frame.Local(kWideTextBuffer);
          int32_t buffer_size = kTextBufferSize;
          if (precision < 0) {
            precision = 6;
          } else if (precision == 0) {
            if (c_type == 'g') {
              precision = 1;
            }
          } else {
            if (precision > 512) {
              precision = 512;
            }
            if (precision > 163) {
              heap_buffer = memory::Malloc(g, uint32_t(precision + 349));
              if (heap_buffer != 0) {
                text = heap_buffer;
                buffer_size = precision + 349;
              } else {
                precision = 163;
              }
            }
          }
          const uint64_t value = args.Doubleword();
          ConvertFloat(g, value, text, uint32_t(buffer_size), int32_t(int8_t(c_type)), precision,
                       capital_exponent);
          const bool alternate = (flags & kAlternate) != 0;
          if (alternate && precision == 0) {
            ForceDecimalPoint(text);
          }
          if (c_type == 'g' && !alternate) {
            CropZeros(text);
          }
          if (*At<uint8_t>(text) == '-') {
            flags |= kNegative;
            text++;
          }
          text_length = int32_t(std::strlen(At<char>(text)));
          break;
        }
        case 'd':
        case 'i':
          flags |= kSigned;
          [[fallthrough]];
        case 'u':
          radix = 10;
          format_number = true;
          break;
        case 'p':
          precision = 8;
          [[fallthrough]];
        case 'X':
        case 'x':
          hex_offset = c_type == 'x' ? 39 : 7;
          radix = 16;
          if (flags & kAlternate) {
            *At<u16_be>(prefix) = '0';
            At<u16_be>(prefix)[1] = uint16_t(hex_offset + 81);
            prefix_length = 2;
          }
          format_number = true;
          break;
        case 'o':
          radix = 8;
          if (flags & kAlternate) {
            flags |= kForceOctal;
          }
          format_number = true;
          break;
        default:
          break;
      }

      if (format_number) {
        uint64_t number;
        if (flags & (kInt64 | kLongLong)) {
          number = args.Doubleword();
        } else if (flags & kShort) {
          const uint32_t word = args.Word();
          number = (flags & kSigned) ? uint64_t(int64_t(int16_t(word))) : uint64_t(word & 0xFFFF);
        } else {
          const uint32_t word = args.Word();
          number = (flags & kSigned) ? uint64_t(int64_t(int32_t(word))) : uint64_t(word);
        }
        if ((flags & kSigned) && int64_t(number) < 0) {
          number = uint64_t(-int64_t(number));
          flags |= kNegative;
        }
        if ((flags & (kInt64 | kLongLong)) == 0) {
          number &= 0xFFFFFFFFull;
        }
        if (precision < 0) {
          precision = 1;
        } else {
          flags &= ~kLeadingZeros;
          if (precision > 512) {
            precision = 512;
          }
        }
        if (number == 0) {
          prefix_length = 0;
        }
        const uint32_t end = frame.Local(kWideDigitsLast);
        text = WriteDigits(number, radix, precision, uint32_t(hex_offset), end);
        text_length = int32_t(end + 1 - text);
        if (flags & kForceOctal) {
          if (text_length == 0 || *At<uint8_t>(text) != '0') {
            text--;
            *At<uint8_t>(text) = '0';
            text_length++;
          }
        }
      }

      if (!no_output) {
        if (flags & kSigned) {
          if (flags & kNegative) {
            *At<u16_be>(prefix) = '-';
            prefix_length = 1;
          } else if (flags & kSign) {
            *At<u16_be>(prefix) = '+';
            prefix_length = 1;
          } else if (flags & kSignSpace) {
            *At<u16_be>(prefix) = ' ';
            prefix_length = 1;
          }
        }
        const int32_t padding = width - text_length - prefix_length;
        if ((flags & (kLeft | kLeadingZeros)) == 0) {
          for (int32_t i = padding; i > 0; i--) {
            WriteWideChar(g, ' ', stream, &written);
            if (written == -1) {
              break;
            }
          }
        }
        bool stopped = false;
        WriteWideChars(g, prefix, prefix_length, stream, &written, &stopped);
        if ((flags & kLeadingZeros) && (flags & kLeft) == 0) {
          for (int32_t i = padding; i > 0; i--) {
            WriteWideChar(g, '0', stream, &written);
            if (written == -1) {
              break;
            }
          }
        }
        stopped = false;
        if (!wide_text && text_length > 0) {
          // Narrow text, a character at a time.
          uint32_t at = text;
          for (int32_t left = text_length; left > 0;) {
            left--;
            const int32_t used = ByteToWide(frame.Local(kWideOneChar), at, MostBytesPerChar());
            if (used <= 0) {
              written = -1;
              break;
            }
            WriteWideChar(g, *At<u16_be>(frame.Local(kWideOneChar)), stream, &written);
            at += uint32_t(used);
          }
        } else {
          WriteWideChars(g, text, text_length, stream, &written, &stopped);
        }
        if (!stopped && written >= 0 && (flags & kLeft)) {
          for (int32_t i = padding; i > 0; i--) {
            WriteWideChar(g, ' ', stream, &written);
            if (written == -1) {
              break;
            }
          }
        }
      }
      if (heap_buffer != 0) {
        memory::Free(g, heap_buffer);
        heap_buffer = 0;
      }
    }
    ch = *At<u16_be>(format);
  }
  return written;
}

namespace {

// A wide string stream over `buffer` for `room` bytes; two zero bytes end the text.
int32_t FormatWideToString(Guest& g, uint32_t buffer, int32_t room, uint32_t format,
                           uint32_t arguments) {
  guest::StackFrame frame(g.ctx, 144);
  Stream* stream = At<Stream>(frame.Local(80));
  stream->ptr = buffer;
  stream->count = room;
  stream->base = buffer;
  stream->flags = kStreamWrite | kStreamString;
  const int32_t length = FormatWideOutput(g, stream, format, arguments);
  if (buffer == 0) {
    return length;
  }
  stream->count = stream->count - 1;
  if (stream->count >= 0) {
    *At<uint8_t>(stream->ptr) = 0;
    stream->ptr = stream->ptr + 1;
  } else {
    FlushBuffer(g, 0, stream);
  }
  stream->count = stream->count - 1;
  if (stream->count >= 0) {
    *At<uint8_t>(stream->ptr) = 0;
  } else {
    FlushBuffer(g, 0, stream);
  }
  return length;
}

}  // namespace

int32_t FormatWideToBuffer(Guest& g, uint32_t buffer, uint32_t format, uint32_t arguments) {
  if (format == 0 || buffer == 0) {
    SetErrno(g, kErrnoInvalid);
    InvalidParameter(g);
    return -1;
  }
  return FormatWideToString(g, buffer, INT_MAX, format, arguments);
}

int32_t FormatWideToBufferCounted(Guest& g, uint32_t buffer, uint32_t count, uint32_t format,
                                  uint32_t arguments) {
  if (format == 0 || (count != 0 && buffer == 0)) {
    SetErrno(g, kErrnoInvalid);
    InvalidParameter(g);
    return -1;
  }
  return FormatWideToString(g, buffer, count > 0x3FFFFFFFu ? INT_MAX : int32_t(count * 2), format,
                            arguments);
}


// Float to text: the double widened to 80 bits, its decimal digits in the
// library's 12-byte arithmetic ($I10_OUTPUT), rounded to the precision
// (_fptostr), then laid out as %e, %f, %g or %a text.

namespace {

// The C locale's conversion data (__lconv): its first field is the decimal point's string.
constexpr uint32_t kLocaleConversions = 0x8265BD0C;
// The C locale's information, for its character classes.
constexpr uint32_t kInitialLocaleInfo = 0x8265B938;
// "1#QNAN", "1#INF", "1#IND", "1#SNAN"
constexpr uint32_t kQuietNaNText = 0x82071300, kInfinityText = 0x82071308,
                   kIndefiniteText = 0x82071310, kSignalingNaNText = 0x82071318;
// "e+000"
constexpr uint32_t kExponentTemplate = 0x8206FDF0;
// _outputformat: bit 0 prints exponents with two digits where the third is a leading zero.
constexpr uint32_t kOutputFormat = 0x829737B8;
constexpr uint32_t kNoLimit = 0xFFFFFFFF;
// The most digits $I10_OUTPUT produces.
constexpr int32_t kMostDigits = 21;

// memcpy, wrapped (renderer/buffers.cpp).
void CopyBytes(Guest& g, uint32_t destination, uint32_t source, uint32_t size) {
  renderer::Memcpy(g, destination, source, size);
}

// _invoke_watson: the library's fatal error, for a strcpy_s that failed.
void FatalError(Guest& g) { crt::InvokeWatson(g); }

// errno set, the invalid parameter handler called, the code returned.
int32_t InvalidArgument(Guest& g, int32_t code) {
  SetErrno(g, code);
  InvalidParameter(g);
  return code;
}

uint8_t& Byte(uint32_t address) { return *At<uint8_t>(address); }

uint32_t Length(uint32_t text) { return uint32_t(std::strlen(At<char>(text))); }

// memmove of a string and its terminator one or more places along.
void ShiftString(Guest& g, uint32_t to, uint32_t from) {
  MoveMemory(g, to, from, Length(from) + 1);
}

uint32_t IsMinus(int32_t sign) { return sign == '-' ? 1 : 0; }

// tolower for ASCII.
int32_t ToLowerAscii(int32_t c) { return uint32_t(c) - 'A' <= 25u ? c + 32 : c; }

// The fixed digits text of a zero result: "0" with the sign.
int32_t ZeroDigits(DecimalDigits* digits, uint16_t sign) {
  digits->exponent = 0;
  digits->sign = sign != 0 ? '-' : ' ';
  digits->length = 1;
  digits->digits[0] = '0';
  digits->digits[1] = 0;
  return 1;
}

}  // namespace

char DecimalPoint() {
  return *At<char>(*At<u32_be>(*At<u32_be>(kLocaleConversions)));
}

uint16_t CharacterClass(uint32_t c) {
  // The index wraps as a guest address does (isdigit(-1) reads the word before the table).
  const uint32_t table = At<LocaleInfo>(kInitialLocaleInfo)->character_types;
  return *At<u16_be>(table + (c << 1));
}

LongDouble DoubleToLongDouble(uint64_t bits) {
  LongDouble result;
  const uint16_t sign = uint16_t(bits >> 48) & 0x8000;
  const uint32_t exponent = uint32_t(bits >> 52) & 0x7FF;
  const uint32_t fraction_high = uint32_t(bits >> 32) & 0xFFFFF;
  const uint32_t fraction_low = uint32_t(bits);
  uint16_t wide_exponent;
  uint32_t leading_bit = 0x80000000;
  if (exponent == 0) {
    if (fraction_high == 0 && fraction_low == 0) {
      result.sign_exponent = sign;
      return result;
    }
    // A denormal: no leading bit; normalized below.
    wide_exponent = uint16_t(exponent + 0x3C01);
    leading_bit = 0;
  } else if (exponent == 0x7FF) {
    wide_exponent = 0x7FFF;
  } else {
    wide_exponent = uint16_t(exponent + 0x3C00);
  }
  result.high = (fraction_low >> 21) | (fraction_high << 11) | leading_bit;
  result.low = fraction_low << 11;
  while ((result.high & 0x80000000) == 0) {
    wide_exponent--;
    result.high = (result.high << 1) | (result.low >> 31);
    result.low <<= 1;
  }
  result.sign_exponent = uint16_t(sign | wide_exponent);
  return result;
}

int32_t LongDoubleDigits(Guest& g, LongDouble value, int32_t count, bool fixed, uint32_t out) {
  DecimalDigits* digits = At<DecimalDigits>(out);
  // The original's frame: the number at +88 and the copies at +152 the library makes with
  // memcpy.
  guest::StackFrame frame(g.ctx, 320);
  const uint32_t number_copy = frame.Local(88);
  const uint32_t scratch = frame.Local(152);
  constexpr LongDouble12 kOneTenth = {{0x3FFB, 0xCCCC, 0xCCCC, 0xCCCC, 0xCCCC, 0xCCCC}};

  const uint16_t exponent = value.sign_exponent & 0x7FFF;
  const uint16_t sign = value.sign_exponent & 0x8000;
  digits->sign = sign != 0 ? '-' : ' ';
  if (exponent == 0 && value.high == 0 && value.low == 0) {
    return ZeroDigits(digits, sign);
  }
  if (exponent == 0x7FFF) {
    // Infinities and NaNs: their names, with a positive exponent so they print.
    digits->exponent = 1;
    uint32_t text;
    int8_t length;
    if (value.high == 0x80000000 && value.low == 0) {
      text = kInfinityText;
      length = 5;
    } else if (sign != 0 && value.high == 0xC0000000 && value.low == 0) {
      text = kIndefiniteText;
      length = 5;
    } else if ((value.high & 0x40000000) != 0) {
      text = kQuietNaNText;
      length = 6;
    } else {
      text = kSignalingNaNText;
      length = 6;
    }
    if (CopyStringChecked(g, out + 4, 22, text) != 0) {
      FatalError(g);
    }
    digits->length = length;
    return 0;
  }

  // An estimate of the decimal exponent from the binary one (log10(2) in fixed point), one
  // too small at most.
  const uint32_t top_byte = value.high >> 24;
  const int32_t estimate = int32_t(exponent * 0x4D10u + (top_byte * 2 + (exponent >> 8)) * 0x4Du -
                                   0x134312F4u);
  int16_t decimal_exponent = int16_t(estimate >> 16);

  // Scale the value into [0.1, 1).
  LongDouble12 number;
  number.words[0] = exponent;
  number.SetPair(1, value.high);
  number.SetPair(3, value.low);
  MultiplyByPowerOfTen(g, number, -decimal_exponent, scratch);
  if (number.words[0] >= 0x3FFF) {
    decimal_exponent = int16_t(decimal_exponent + 1);
    Multiply(number, kOneTenth);
  }
  digits->exponent = decimal_exponent;

  if (fixed) {
    count += decimal_exponent;
    if (count <= 0) {
      return ZeroDigits(digits, sign);
    }
  }
  if (count > kMostDigits) {
    count = kMostDigits;
  }

  // The fraction as a fixed-point number with the binary point below the top byte, so
  // each multiplication by ten carries the next digit into that byte.
  const int32_t shift = int32_t(number.words[0]) - 0x3FFE;
  number.words[0] = 0;
  for (int i = 0; i < 8; i++) {
    number.ShiftLeft();
  }
  if (shift < 0) {
    const uint8_t places = uint8_t(-shift);
    for (int i = 0; i < places; i++) {
      number.ShiftRight();
    }
  }

  const uint32_t first = out + 4;
  uint32_t end = first;
  for (int32_t left = count + 1; left > 0; left--) {
    number.Store(number_copy);
    CopyBytes(g, scratch, number_copy, 12);
    const LongDouble12 copy = LongDouble12::Load(scratch);
    number.ShiftLeft();
    number.ShiftLeft();
    number.Add(copy);
    number.ShiftLeft();
    Byte(end++) = uint8_t((number.words[0] >> 8) + '0');
    number.words[0] &= 0x00FF;
  }

  // Round on the extra digit.
  uint32_t last = end - 2;
  if (int8_t(Byte(end - 1)) >= '5') {
    while (last >= first && Byte(last) == '9') {
      Byte(last) = '0';
      last--;
    }
    if (last < first) {
      digits->exponent = int16_t(digits->exponent + 1);
      last++;
    }
    Byte(last)++;
  } else {
    // Trailing zeros dropped; all zeros is a zero.
    while (last >= first && Byte(last) == '0') {
      last--;
    }
    if (last < first) {
      return ZeroDigits(digits, sign);
    }
  }
  digits->length = int8_t(last - out - 3);
  Byte(first + uint32_t(int32_t(digits->length))) = 0;
  return 1;
}

FloatDigits DoubleDigits(Guest& g, uint64_t bits, uint32_t text, uint32_t size) {
  guest::StackFrame frame(g.ctx, 160);
  const uint32_t decimal = frame.Local(96);
  FloatDigits result;
  result.valid = LongDoubleDigits(g, DoubleToLongDouble(bits), 17, false, decimal);
  const DecimalDigits* digits = At<DecimalDigits>(decimal);
  result.sign = int8_t(digits->sign);
  result.decimal_point = int16_t(digits->exponent);
  if (CopyStringChecked(g, text, size, decimal + 4) != 0) {
    FatalError(g);
  }
  result.mantissa = text;
  return result;
}

int32_t RoundDigits(Guest& g, uint32_t buffer, uint32_t size, int32_t digits, FloatDigits& value) {
  uint32_t mantissa = value.mantissa;
  if (buffer == 0 || size == 0) {
    return InvalidArgument(g, kErrnoInvalid);
  }
  Byte(buffer) = 0;
  if (size <= uint32_t((digits > 0 ? digits : 0) + 1)) {
    return InvalidArgument(g, kErrnoRange);
  }
  // A leading '0' takes a carry out of the first digit.
  uint32_t p = buffer;
  Byte(p++) = '0';
  for (; digits > 0; digits--) {
    const uint8_t c = Byte(mantissa);
    if (c != 0) {
      mantissa++;
    }
    Byte(p++) = c != 0 ? c : '0';
  }
  Byte(p) = 0;
  if (digits >= 0 && int8_t(Byte(mantissa)) >= '5') {
    p--;
    while (Byte(p) == '9') {
      Byte(p--) = '0';
    }
    Byte(p)++;
  }
  if (Byte(buffer) == '1') {
    value.decimal_point++;
  } else {
    ShiftString(g, buffer, buffer + 1);
  }
  return 0;
}

namespace {

// _cftoe2_l: the rounded digits laid out as d.ddde+xxx. `general` for %g's use, where the
// digits sit one place further left.
int32_t LayOutExponential(Guest& g, uint32_t buffer, uint32_t size, int32_t precision,
                          bool capitals, const FloatDigits& value, bool general) {
  if (buffer == 0 || size == 0) {
    return InvalidArgument(g, kErrnoInvalid);
  }
  if (size <= uint32_t((precision > 0 ? precision : 0) + 9)) {
    return InvalidArgument(g, kErrnoRange);
  }
  if (general) {
    const uint32_t digits = buffer + IsMinus(value.sign);
    if (precision > 0) {
      ShiftString(g, digits + 1, digits);
    }
  }
  uint32_t p = buffer;
  if (value.sign == '-') {
    Byte(p++) = '-';
  }
  if (precision > 0) {
    // The first digit, then the decimal point.
    Byte(p) = Byte(p + 1);
    p++;
    Byte(p) = uint8_t(DecimalPoint());
  }
  p += (general ? 0 : 1) + uint32_t(precision);
  const uint32_t room = size == kNoLimit ? kNoLimit : size - (p - buffer);
  if (CopyStringChecked(g, p, room, kExponentTemplate) != 0) {
    FatalError(g);
  }
  const uint32_t exponent_digits = p + 2;
  if (capitals) {
    Byte(p) = 'E';
  }
  if (Byte(value.mantissa) != '0') {
    int32_t exponent = value.decimal_point - 1;
    if (exponent < 0) {
      exponent = -exponent;
      Byte(p + 1) = '-';
    }
    if (exponent >= 100) {
      Byte(p + 2) = uint8_t(Byte(p + 2) + exponent / 100);
      exponent %= 100;
    }
    if (exponent >= 10) {
      Byte(p + 3) = uint8_t(Byte(p + 3) + exponent / 10);
      exponent %= 10;
    }
    Byte(p + 4) = uint8_t(Byte(p + 4) + exponent);
  }
  if ((*At<u32_be>(kOutputFormat) & 1) != 0 && Byte(exponent_digits) == '0') {
    MoveMemory(g, exponent_digits, exponent_digits + 1, 3);
  }
  return 0;
}

// _cftof2_l: the rounded digits laid out as ddd.ddd.
int32_t LayOutFixed(Guest& g, uint32_t buffer, uint32_t size, int32_t precision,
                    const FloatDigits& value, bool general) {
  const int32_t magnitude = value.decimal_point - 1;
  if (buffer == 0 || size == 0) {
    return InvalidArgument(g, kErrnoInvalid);
  }
  if (general && magnitude == precision) {
    const uint32_t end = buffer + IsMinus(value.sign) + uint32_t(magnitude);
    Byte(end) = '0';
    Byte(end + 1) = 0;
  }
  uint32_t p = buffer;
  if (value.sign == '-') {
    Byte(p++) = '-';
  }
  if (value.decimal_point <= 0) {
    // A leading zero before the point.
    ShiftString(g, p + 1, p);
    Byte(p++) = '0';
  } else {
    p += uint32_t(value.decimal_point);
  }
  if (precision > 0) {
    ShiftString(g, p + 1, p);
    Byte(p++) = uint8_t(DecimalPoint());
    if (value.decimal_point < 0) {
      // Zeros between the point and the first digit.
      int32_t zeros = -value.decimal_point;
      if (!general && precision < zeros) {
        zeros = precision;
      }
      if (zeros != 0) {
        ShiftString(g, p + uint32_t(zeros), p);
      }
      FillMemory(p, '0', uint32_t(zeros));
    }
  }
  return 0;
}

}  // namespace

int32_t FormatExponential(Guest& g, uint64_t bits, uint32_t buffer, uint32_t size,
                          int32_t precision, bool capitals) {
  guest::StackFrame frame(g.ctx, 176);
  FloatDigits value = DoubleDigits(g, bits, frame.Local(96), 22);
  if (buffer == 0 || size == 0) {
    return InvalidArgument(g, kErrnoInvalid);
  }
  const uint32_t skip = IsMinus(value.sign) + (precision > 0 ? 1 : 0);
  const uint32_t room = size == kNoLimit ? kNoLimit : size - skip;
  const int32_t error = RoundDigits(g, buffer + skip, room, precision + 1, value);
  if (error != 0) {
    Byte(buffer) = 0;
    return error;
  }
  return LayOutExponential(g, buffer, size, precision, capitals, value, false);
}

int32_t FormatFixed(Guest& g, uint64_t bits, uint32_t buffer, uint32_t size, int32_t precision) {
  guest::StackFrame frame(g.ctx, 160);
  FloatDigits value = DoubleDigits(g, bits, frame.Local(96), 22);
  if (buffer == 0 || size == 0) {
    return InvalidArgument(g, kErrnoInvalid);
  }
  const uint32_t room = size == kNoLimit ? kNoLimit : size - IsMinus(value.sign);
  const int32_t error = RoundDigits(g, buffer + IsMinus(value.sign), room,
                                    value.decimal_point + precision, value);
  if (error != 0) {
    Byte(buffer) = 0;
    return error;
  }
  return LayOutFixed(g, buffer, size, precision, value, false);
}

int32_t FormatGeneral(Guest& g, uint64_t bits, uint32_t buffer, uint32_t size,
                      int32_t precision, bool capitals) {
  guest::StackFrame frame(g.ctx, 192);
  FloatDigits value = DoubleDigits(g, bits, frame.Local(96), 22);
  if (buffer == 0 || size == 0) {
    return InvalidArgument(g, kErrnoInvalid);
  }
  const int32_t magnitude = value.decimal_point - 1;
  const uint32_t digits = buffer + IsMinus(value.sign);
  const uint32_t room = size == kNoLimit ? kNoLimit : size - IsMinus(value.sign);
  const int32_t error = RoundDigits(g, digits, room, precision, value);
  if (error != 0) {
    Byte(buffer) = 0;
    return error;
  }
  const int32_t rounded_magnitude = value.decimal_point - 1;
  const bool carried = magnitude < rounded_magnitude;
  if (rounded_magnitude < -4 || rounded_magnitude >= precision) {
    return LayOutExponential(g, buffer, size, precision, capitals, value, true);
  }
  if (carried) {
    // Rounding carried into a new digit: the last one goes.
    uint32_t p = digits;
    while (Byte(p++) != 0) {
    }
    Byte(p - 2) = 0;
  }
  return LayOutFixed(g, buffer, size, precision, value, true);
}

int32_t FormatHexadecimal(Guest& g, uint64_t bits, uint32_t buffer, uint32_t size,
                          int32_t precision, bool capitals) {
  // The library reads the double through bit fields declared for a machine that allocates
  // them from the low bit: here the sign is bit 0, the exponent bits 1-11 and the fraction
  // the top 52 bits. The text follows those fields.
  const uint32_t field_sign = uint32_t(bits & 1);
  const uint32_t field_exponent = uint32_t(bits >> 1) & 0x7FF;
  const uint64_t field_fraction = bits >> 12;
  const uint8_t letter_offset = uint8_t((capitals ? 'A' : 'a') - ':');
  const uint8_t x_letter = capitals ? 'X' : 'x';
  const uint8_t p_letter = capitals ? 'P' : 'p';

  if (precision < 0) {
    precision = 0;
  }
  if (buffer == 0 || size == 0) {
    return InvalidArgument(g, kErrnoInvalid);
  }
  Byte(buffer) = 0;
  if (size <= uint32_t(precision + 11)) {
    return InvalidArgument(g, kErrnoRange);
  }
  if (field_exponent == 0x7FF) {
    // Infinities and NaNs as %e prints them, with 0x before and p for the e.
    const uint32_t room = size == kNoLimit ? kNoLimit : size - 2;
    const int32_t error = FormatExponential(g, bits, buffer + 2, room, precision, false);
    if (error != 0) {
      Byte(buffer) = 0;
      return error;
    }
    uint32_t p = buffer;
    if (Byte(buffer + 2) == '-') {
      Byte(p++) = '-';
    }
    Byte(p) = '0';
    Byte(p + 1) = x_letter;
    const uint32_t e = FindLastChar(p + 2, 'e');
    if (e != 0) {
      Byte(e) = p_letter;
      Byte(e + 3) = 0;
    }
    return 0;
  }

  uint32_t p = buffer;
  if (field_sign != 0) {
    Byte(p++) = '-';
  }
  Byte(p) = '0';
  Byte(p + 1) = x_letter;
  p += 2;
  int32_t bias = 1023;
  if (field_exponent == 0) {
    Byte(p++) = '0';
    bias = field_fraction == 0 ? 0 : 1022;
  } else {
    Byte(p++) = '1';
  }
  const uint32_t point = p;
  uint32_t q = p + 1;
  Byte(point) = precision == 0 ? 0 : uint8_t(DecimalPoint());

  if (field_fraction != 0) {
    // Hex digits of the fraction from the top, four bits at a time.
    uint64_t mask = uint64_t(0xF) << 48;
    int16_t shift = 48;
    while (precision > 0) {
      uint16_t digit = uint16_t(uint16_t((field_fraction & mask) >> shift) + '0');
      if (digit > '9') {
        digit = uint16_t(digit + letter_offset);
      }
      Byte(q++) = uint8_t(digit);
      mask >>= 4;
      precision--;
      shift = int16_t(shift - 4);
      if (shift < 0) {
        break;
      }
    }
    // Round up on the next digit above 8.
    if (shift >= 0 && uint16_t((field_fraction & mask) >> shift) > 8) {
      uint32_t r = q - 1;
      while (Byte(r) == 'f' || Byte(r) == 'F') {
        Byte(r--) = '0';
      }
      if (r == point) {
        Byte(r - 1)++;
      } else if (Byte(r) == '9') {
        Byte(r) = uint8_t(letter_offset + ':');
      } else {
        Byte(r)++;
      }
    }
  }
  if (precision > 0) {
    for (int32_t i = 0; i < precision; i++) {
      Byte(q + uint32_t(i)) = '0';
    }
    q += uint32_t(precision);
  }
  if (Byte(point) == 0) {
    q = point;
  }
  Byte(q) = p_letter;
  int64_t exponent = int64_t(field_exponent) - bias;
  uint32_t s = q + 1;
  if (exponent >= 0) {
    Byte(s) = '+';
  } else {
    exponent = -exponent;
    Byte(s) = '-';
  }
  s++;
  const uint32_t start = s;
  Byte(s) = '0';
  if (exponent >= 1000) {
    Byte(s++) = uint8_t(exponent / 1000 + '0');
    exponent %= 1000;
  }
  if (s != start || exponent >= 100) {
    Byte(s++) = uint8_t(exponent / 100 + '0');
    exponent %= 100;
  }
  if (s != start || exponent >= 10) {
    Byte(s++) = uint8_t(exponent / 10 + '0');
    exponent %= 10;
  }
  Byte(s) = uint8_t(exponent + '0');
  Byte(s + 1) = 0;
  return 0;
}

int32_t ConvertFloat(Guest& g, uint64_t bits, uint32_t buffer, uint32_t size, int32_t format,
                     int32_t precision, bool capitals) {
  if (format == 'e' || format == 'E') {
    return FormatExponential(g, bits, buffer, size, precision, capitals);
  }
  if (format == 'f') {
    return FormatFixed(g, bits, buffer, size, precision);
  }
  if (format == 'a' || format == 'A') {
    return FormatHexadecimal(g, bits, buffer, size, precision, capitals);
  }
  return FormatGeneral(g, bits, buffer, size, precision, capitals);
}

void ForceDecimalPoint(uint32_t text) {
  uint32_t p = text;
  if (ToLowerAscii(int8_t(Byte(p))) != 'e') {
    do {
      p++;
    } while ((CharacterClass(Byte(p)) & kDigitClass) != 0);
  }
  if (ToLowerAscii(int8_t(Byte(p))) == 'x') {
    p += 2;
  }
  // The point goes in, the rest moves one place along.
  uint8_t carry = Byte(p);
  Byte(p) = uint8_t(DecimalPoint());
  for (uint32_t q = p + 1;; q++) {
    const uint8_t next = Byte(q);
    Byte(q) = carry;
    if (carry == 0) {
      break;
    }
    carry = next;
  }
}

void CropZeros(uint32_t text) {
  const char point = DecimalPoint();
  uint32_t p = text;
  while (Byte(p) != 0 && int8_t(Byte(p)) != point) {
    p++;
  }
  if (Byte(p) == 0) {
    return;
  }
  uint32_t q = p + 1;
  while (Byte(q) != 0 && Byte(q) != 'e' && Byte(q) != 'E') {
    q++;
  }
  const uint32_t exponent = q;
  do {
    q--;
  } while (Byte(q) == '0');
  if (Byte(q) == uint8_t(point)) {
    q--;
  }
  // The exponent (or the end) moves down after the last digit kept.
  uint32_t from = exponent;
  uint8_t c;
  do {
    c = Byte(from++);
    Byte(++q) = c;
  } while (c != 0);
}

bool IsNotNegative(Guest& g, uint64_t bits) {
  g.ctx.fpscr.disableFlushMode();
  return !(std::bit_cast<double>(bits) < 0.0);
}

int32_t FormatToBufferFromWords(Guest& g, uint32_t buffer, uint32_t format, const uint64_t* words,
                                int count) {
  const uint32_t home = g.ctx.r1.u32 + 32;
  for (int i = 0; i < count; i++) {
    *guest::At<guest::be<uint64_t>>(home + i * 8) = words[i];
  }
  return FormatToBuffer(g, buffer, format, home);
}

}  // namespace game::crt

// The overrides

#define SBX_CRT_FORMAT_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();              \
  Guest g(ctx, base);

using game::crt::Guest;
using game::crt::Stream;
using guest::At;
using guest::i32_be;
namespace crt = game::crt;

// sprintf: r5 to r10 stored to the caller's home slots as the original does, so the va_list
// runs on into the caller's stack arguments.
extern "C" GUEST_FUNC(sub_8258ED70) {
  SBX_CRT_FORMAT_FALLBACK(sub_8258ED70)
  const uint64_t words[] = {ctx.r5.u64, ctx.r6.u64, ctx.r7.u64, ctx.r8.u64, ctx.r9.u64, ctx.r10.u64};
  ctx.r3.s64 = crt::FormatToBufferFromWords(g, ctx.r3.u32, ctx.r4.u32, words, 6);
}

// vsprintf
extern "C" GUEST_FUNC(sub_8258C930) {
  SBX_CRT_FORMAT_FALLBACK(sub_8258C930)
  ctx.r3.s64 = crt::FormatToBuffer(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// _vsprintf_l
extern "C" GUEST_FUNC(sub_8258C870) {
  SBX_CRT_FORMAT_FALLBACK(sub_8258C870)
  ctx.r3.s64 = crt::FormatToBuffer(g, ctx.r3.u32, ctx.r4.u32, ctx.r6.u32);
}

// _vsnprintf_l
extern "C" GUEST_FUNC(sub_82590980) {
  SBX_CRT_FORMAT_FALLBACK(sub_82590980)
  ctx.r3.s64 = crt::FormatToBufferCounted(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r7.u32);
}

// _output_l
extern "C" GUEST_FUNC(sub_82594BA8) {
  SBX_CRT_FORMAT_FALLBACK(sub_82594BA8)
  ctx.r3.s64 = crt::FormatOutput(g, At<Stream>(ctx.r3.u32), ctx.r4.u32, ctx.r6.u32);
}

// write_char: the count at [r5].
extern "C" GUEST_FUNC(sub_82594A78) {
  SBX_CRT_FORMAT_FALLBACK(sub_82594A78)
  i32_be* count = At<i32_be>(ctx.r5.u32);
  int32_t written = *count;
  crt::WriteChar(g, ctx.r3.s32, At<Stream>(ctx.r4.u32), &written);
  *count = written;
}

// write_multi_char: the count at [r6].
extern "C" GUEST_FUNC(sub_82594B10) {
  SBX_CRT_FORMAT_FALLBACK(sub_82594B10)
  i32_be* count = At<i32_be>(ctx.r6.u32);
  int32_t written = *count;
  crt::WriteChars(g, ctx.r3.u32, ctx.r4.s32, At<Stream>(ctx.r5.u32), &written);
  *count = written;
}

// _flsbuf
extern "C" GUEST_FUNC(sub_825948A0) {
  SBX_CRT_FORMAT_FALLBACK(sub_825948A0)
  ctx.r3.s64 = crt::FlushBuffer(g, ctx.r3.s32, At<Stream>(ctx.r4.u32));
}

// _invalid_parameter
extern "C" GUEST_FUNC(sub_82595740) {
  SBX_CRT_FORMAT_FALLBACK(sub_82595740)
  crt::InvalidParameter(g);
}

// _get_printf_count_output
extern "C" GUEST_FUNC(sub_82592100) {
  SBX_CRT_FORMAT_FALLBACK(sub_82592100)
  ctx.r3.u64 = crt::PrintCountAllowed() ? 1 : 0;
}

// __iob_func: the standard streams.
extern "C" GUEST_FUNC(sub_82592F38) {
  SBX_CRT_FORMAT_FALLBACK(sub_82592F38)
  ctx.r3.u64 = crt::kStandardStreamTable;
}

// _fileno
extern "C" GUEST_FUNC(sub_825968F8) {
  SBX_CRT_FORMAT_FALLBACK(sub_825968F8)
  ctx.r3.s64 = crt::StreamFile(g, At<Stream>(ctx.r3.u32));
}

// _woutput_l
extern "C" GUEST_FUNC(sub_82596E40) {
  SBX_CRT_FORMAT_FALLBACK(sub_82596E40)
  ctx.r3.s64 = crt::FormatWideOutput(g, At<Stream>(ctx.r3.u32), ctx.r4.u32, ctx.r6.u32);
}

// The wide write_char: the count at [r5].
extern "C" GUEST_FUNC(sub_82596DD8) {
  SBX_CRT_FORMAT_FALLBACK(sub_82596DD8)
  i32_be* count = At<i32_be>(ctx.r5.u32);
  int32_t written = *count;
  crt::WriteWideChar(g, uint16_t(ctx.r3.u32), At<Stream>(ctx.r4.u32), &written);
  *count = written;
}

// _vswprintf_l
extern "C" GUEST_FUNC(sub_8258F320) {
  SBX_CRT_FORMAT_FALLBACK(sub_8258F320)
  ctx.r3.s64 = crt::FormatWideToBuffer(g, ctx.r3.u32, ctx.r4.u32, ctx.r6.u32);
}

// vswprintf (no count)
extern "C" GUEST_FUNC(sub_8258F420) {
  SBX_CRT_FORMAT_FALLBACK(sub_8258F420)
  ctx.r3.s64 = crt::FormatWideToBuffer(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// _vsnwprintf_l
extern "C" GUEST_FUNC(sub_8259D7F0) {
  SBX_CRT_FORMAT_FALLBACK(sub_8259D7F0)
  ctx.r3.s64 = crt::FormatWideToBufferCounted(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r7.u32);
}

// _vsnwprintf
extern "C" GUEST_FUNC(sub_8259D928) {
  SBX_CRT_FORMAT_FALLBACK(sub_8259D928)
  ctx.r3.s64 = crt::FormatWideToBufferCounted(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// mbtowc in the C locale
extern "C" GUEST_FUNC(sub_8259D938) {
  SBX_CRT_FORMAT_FALLBACK(sub_8259D938)
  ctx.r3.s64 = crt::ByteToWide(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// Float to text

namespace {

crt::FloatDigits LoadFloatDigits(uint32_t address) {
  const i32_be* fields = At<i32_be>(address);
  crt::FloatDigits value;
  value.sign = fields[0];
  value.decimal_point = fields[1];
  value.valid = fields[2];
  value.mantissa = uint32_t(int32_t(fields[3]));
  return value;
}

void StoreFloatDigits(uint32_t address, const crt::FloatDigits& value) {
  i32_be* fields = At<i32_be>(address);
  fields[0] = value.sign;
  fields[1] = value.decimal_point;
  fields[2] = value.valid;
  fields[3] = int32_t(value.mantissa);
}

uint64_t LoadDouble(uint32_t address) { return *At<guest::be<uint64_t>>(address); }

}  // namespace

// ___dtold: r3 the 10-byte result, r4 the double.
extern "C" GUEST_FUNC(sub_8259BDE8) {
  SBX_CRT_FORMAT_FALLBACK(sub_8259BDE8)
  const crt::LongDouble value = crt::DoubleToLongDouble(LoadDouble(ctx.r4.u32));
  guest::u16_be* words = At<guest::u16_be>(ctx.r3.u32);  // 10 bytes, 2-byte aligned
  words[0] = value.sign_exponent;
  words[1] = uint16_t(value.high >> 16);
  words[2] = uint16_t(value.high);
  words[3] = uint16_t(value.low >> 16);
  words[4] = uint16_t(value.low);
}

// $I10_OUTPUT: the 10-byte value by value in r3 (its first 8 bytes) and r4's top 16 bits.
extern "C" GUEST_FUNC(sub_8259E5B8) {
  SBX_CRT_FORMAT_FALLBACK(sub_8259E5B8)
  crt::LongDouble value;
  value.sign_exponent = uint16_t(ctx.r3.u64 >> 48);
  value.high = uint32_t(ctx.r3.u64 >> 16);
  value.low = (uint32_t(ctx.r3.u64) << 16) | uint32_t(ctx.r4.u64 >> 48);
  ctx.r3.s64 = crt::LongDoubleDigits(g, value, ctx.r5.s32, (ctx.r6.u32 & 1) != 0, ctx.r7.u32);
}

// _fltout2: the double in r3, the _strflt at r4 (returned), the text buffer and its size.
extern "C" GUEST_FUNC(sub_8259BEC8) {
  SBX_CRT_FORMAT_FALLBACK(sub_8259BEC8)
  const uint32_t result = ctx.r4.u32;
  StoreFloatDigits(result, crt::DoubleDigits(g, ctx.r3.u64, ctx.r5.u32, ctx.r6.u32));
  ctx.r3.u64 = result;
}

// _fptostr: r6 the _strflt (its decimal point updated).
extern "C" GUEST_FUNC(sub_8259BC58) {
  SBX_CRT_FORMAT_FALLBACK(sub_8259BC58)
  const uint32_t digits = ctx.r6.u32;
  crt::FloatDigits value = LoadFloatDigits(digits);
  const int32_t result = crt::RoundDigits(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.s32, value);
  At<i32_be>(digits)[1] = value.decimal_point;
  ctx.r3.s64 = result;
}

// _cftoe2_l: r7 the _strflt, r8 the %g flag.
extern "C" GUEST_FUNC(sub_825939A0) {
  SBX_CRT_FORMAT_FALLBACK(sub_825939A0)
  ctx.r3.s64 = crt::LayOutExponential(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.s32, ctx.r6.u32 != 0,
                                      LoadFloatDigits(ctx.r7.u32), int8_t(ctx.r8.u8) != 0);
}

// _cftof2_l: r6 the _strflt, r7 the %g flag.
extern "C" GUEST_FUNC(sub_82594180) {
  SBX_CRT_FORMAT_FALLBACK(sub_82594180)
  ctx.r3.s64 = crt::LayOutFixed(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.s32,
                                LoadFloatDigits(ctx.r6.u32), int8_t(ctx.r7.u8) != 0);
}

// _cftoe_l: r3 the double's address.
extern "C" GUEST_FUNC(sub_82593C20) {
  SBX_CRT_FORMAT_FALLBACK(sub_82593C20)
  ctx.r3.s64 = crt::FormatExponential(g, LoadDouble(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32,
                                      ctx.r6.s32, ctx.r7.u32 != 0);
}

// _cftof_l
extern "C" GUEST_FUNC(sub_82594358) {
  SBX_CRT_FORMAT_FALLBACK(sub_82594358)
  ctx.r3.s64 = crt::FormatFixed(g, LoadDouble(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.r6.s32);
}

// _cftog_l
extern "C" GUEST_FUNC(sub_82594448) {
  SBX_CRT_FORMAT_FALLBACK(sub_82594448)
  ctx.r3.s64 = crt::FormatGeneral(g, LoadDouble(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32,
                                  ctx.r6.s32, ctx.r7.u32 != 0);
}

// _cftoa_l
extern "C" GUEST_FUNC(sub_82593D38) {
  SBX_CRT_FORMAT_FALLBACK(sub_82593D38)
  ctx.r3.s64 = crt::FormatHexadecimal(g, LoadDouble(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32,
                                      ctx.r6.s32, ctx.r7.u32 != 0);
}

// _cfltcvt_l: r6 the format letter, r7 the precision, r8 capitals.
extern "C" GUEST_FUNC(sub_82594598) {
  SBX_CRT_FORMAT_FALLBACK(sub_82594598)
  ctx.r3.s64 = crt::ConvertFloat(g, LoadDouble(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.r6.s32,
                                 ctx.r7.s32, ctx.r8.u32 != 0);
}

// _cfltcvt
extern "C" GUEST_FUNC(sub_825945E8) {
  SBX_CRT_FORMAT_FALLBACK(sub_825945E8)
  ctx.r3.s64 = crt::ConvertFloat(g, LoadDouble(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.r6.s32,
                                 ctx.r7.s32, ctx.r8.u32 != 0);
}

// _forcdecpt_l
extern "C" GUEST_FUNC(sub_825937B0) {
  SBX_CRT_FORMAT_FALLBACK(sub_825937B0)
  crt::ForceDecimalPoint(ctx.r3.u32);
}

// _forcdecpt
extern "C" GUEST_FUNC(sub_82593990) {
  SBX_CRT_FORMAT_FALLBACK(sub_82593990)
  crt::ForceDecimalPoint(ctx.r3.u32);
}

// _cropzeros_l
extern "C" GUEST_FUNC(sub_82593850) {
  SBX_CRT_FORMAT_FALLBACK(sub_82593850)
  crt::CropZeros(ctx.r3.u32);
}

// _cropzeros
extern "C" GUEST_FUNC(sub_82593998) {
  SBX_CRT_FORMAT_FALLBACK(sub_82593998)
  crt::CropZeros(ctx.r3.u32);
}

// _positive: r3 the double's address.
extern "C" GUEST_FUNC(sub_82593908) {
  SBX_CRT_FORMAT_FALLBACK(sub_82593908)
  ctx.r3.u64 = crt::IsNotNegative(g, LoadDouble(ctx.r3.u32)) ? 1 : 0;
}
