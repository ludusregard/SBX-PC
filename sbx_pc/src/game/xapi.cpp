// The rest of the system library: the vector memory copy and
// fill, text conversion and comparison, the clocks, local time and the time
// zone, the memory status, debug output and the debug monitor's
// notifications. Kernel calls go through threads_system.cpp.

#include "game/xapi.h"
#include "game/c_runtime.h"

#include "base/integer_ops.h"
#include "base/log.h"
#include "base/settings.h"
#include "game/c_runtime.h"
#include "game/files.h"
#include "game/save_interface.h"
#include "game/threads.h"
#include "online/sessions.h"

#include <cstring>
#include <string_view>


namespace game::xapi {

namespace {

using files::SystemOverlapped;
using guest::At;
using guest::Guest;
using guest::StackFrame;
using guest::u16_be;
using guest::u32_be;
using i64_be = guest::be<int64_t>;


// A word of guest memory (address 0 included, as the original reads it).
u32_be& Word(uint32_t address) { return *reinterpret_cast<u32_be*>(guest::Host(address)); }

uint8_t* Bytes(uint32_t address) { return guest::Host(address); }

// --- The vector copy and fill ---

// XMemCpy's step for the short copy's last bytes (1), and XMemSet's step
// between its 16-byte stores (16): writable words the code reads.
constexpr uint32_t kCopyByteStep = 0x82628258;
constexpr uint32_t kFillBlockStep = 0x8262825C;

constexpr uint32_t kLine = 128;

// One load-then-store step of the vector copy: `length` bytes read, then
// written (what overlapping ranges see).
void CopyStep(uint32_t to, uint32_t from, uint32_t length) {
  uint8_t chunk[kLine];
  std::memcpy(chunk, Bytes(from), length);
  std::memcpy(Bytes(to), chunk, length);
}

// The cache line zeroing ahead of the stores (only seen where the ranges
// overlap).
void ZeroLine(uint32_t address) { std::memset(Bytes(address & ~(kLine - 1)), 0, kLine); }

// A 16-byte store of the fill (at the 16 bytes holding `address`).
void FillBlock(uint32_t address, uint8_t value) { std::memset(Bytes(address & ~15u), value, 16); }

bool Overlap(uint32_t to, uint32_t from, uint32_t count) {
  return uint64_t(to) < uint64_t(from) + count && uint64_t(from) < uint64_t(to) + count;
}

}  // namespace

// The copy's 128-byte lines from an unaligned source (`to` on a line).
// Gives where `to` ended.
uint32_t CopyLines(uint32_t to, uint32_t from, uint32_t count) {
  while (count >= kLine) {
    if (count >= 2 * kLine) {
      ZeroLine(to + kLine);
    }
    CopyStep(to, from, kLine);
    from += kLine;
    to += kLine;
    count -= kLine;
  }
  return to;
}

uint32_t CopyMemory(Guest& g, uint32_t to, uint32_t from, uint32_t count) {
  const bool overlap = Overlap(to, from, count);
  uint32_t d = to;
  uint32_t s = from;
  uint32_t left = count;

  if (count < 16) {
    if (!overlap && Word(kCopyByteStep) == 1) {
      std::memcpy(Bytes(to), Bytes(from), count);
      return to;
    }
    if (count >= 8 && (from & 7) == 0) {
      CopyStep(d, s, 8);
      d += 8;
      s += 8;
      left -= 8;
    }
    if ((s & 3) == 0 && left >= 4) {
      const uint32_t bytes = left / 4 * 4;
      game::crt::CopyForward(d, s, bytes);  // memcpy
      d += bytes;
      s += bytes;
      left -= bytes;
    }
    if (left != 0) {
      const uint32_t step = Word(kCopyByteStep);
      do {
        *Bytes(d++) = *Bytes(s++);
        left -= step;
      } while (left != 0);
    }
    return to;
  }

  // The lines zeroed ahead lie inside the destination, all written after.
  if (!overlap) {
    std::memcpy(Bytes(to), Bytes(from), count);
    return to;
  }

  // Up to 16-byte alignment of the destination, then to its 128-byte line.
  const uint32_t head = (0u - to) & 15;
  uint32_t blocks_to_line = ((0u - to) >> 4) & 7;
  if (head != 0) {
    CopyStep(d, s, head);
    d += head;
    s += head;
    left -= head;
  }
  if (left / 16 < blocks_to_line) {
    blocks_to_line = left / 16;
  }
  const uint32_t line_bytes = (left - blocks_to_line * 16) & ~(kLine - 1);
  if (line_bytes != 0) {
    ZeroLine(d + kLine - 1);
  }
  for (uint32_t i = 0; i < blocks_to_line; i++) {
    CopyStep(d, s, 16);
    d += 16;
    s += 16;
  }
  left -= blocks_to_line * 16;

  if ((s & 15) != 0) {
    CopyLines(d, s, line_bytes);
    d += line_bytes;
    s += line_bytes;
    left -= line_bytes;
  } else {
    while (left >= kLine) {
      if (left > 2 * kLine) {
        ZeroLine(d + kLine);
      }
      CopyStep(d, s, 16);
      CopyStep(d + 16, s + 16, kLine - 16);
      d += kLine;
      s += kLine;
      left -= kLine;
    }
  }
  while (left >= 16) {
    CopyStep(d, s, 16);
    d += 16;
    s += 16;
    left -= 16;
  }
  if (left != 0) {
    CopyStep(d, s, left);
  }
  return to;
}

uint32_t FillMemory(uint32_t to, uint32_t value, uint32_t count) {
  const uint8_t byte = uint8_t(value);
  if (count < 16) {
    std::memset(Bytes(to), byte, count);
    return to;
  }
  const uint32_t step = Word(kFillBlockStep);
  if (step == 16) {
    std::memset(Bytes(to), byte, count);
    return to;
  }

  // Another step: the stores land where the original's do.
  uint32_t p = to;
  uint32_t left = count;
  const uint32_t head = (0u - to) & 15;
  uint32_t blocks_to_line = ((0u - to) >> 4) & 7;
  if (head != 0) {
    std::memset(Bytes(to), byte, head);
    left -= head;
    p = to + head;
  }
  if (left / 16 < blocks_to_line) {
    blocks_to_line = left / 16;
  }
  for (uint32_t i = 0; i < blocks_to_line; i++) {
    FillBlock(p, byte);
    p += step;
  }
  const uint32_t after_blocks = left - blocks_to_line * 16;
  const uint32_t lines = after_blocks / kLine;
  if (byte == 0) {
    for (uint32_t i = 0; i < lines; i++) {
      ZeroLine(p);
      p += kLine;
    }
  } else {
    const uint32_t ahead = lines < 4 ? lines : 4;
    for (uint32_t i = 0; i < ahead; i++) {
      ZeroLine(p + i * kLine);
    }
    for (uint32_t i = 0; i < lines; i++) {
      if (i + 4 < lines) {
        ZeroLine(p + 4 * kLine);
      }
      for (uint32_t offset = 0; offset < kLine; offset += 16) {
        FillBlock(p + offset, byte);
      }
      p += kLine;
    }
  }
  uint32_t rest = after_blocks - lines * kLine;
  for (uint32_t i = rest / 16; i != 0; i--) {
    FillBlock(p, byte);
    rest -= 16;
    p += step;
  }
  // The last store ends at p + rest, from the 16 bytes it falls in.
  const uint32_t end = p + rest;
  std::memset(Bytes(end & ~15u), byte, end & 15);
  return to;
}

// --- Clocks ---

namespace {

// The import slot of the kernel's time stamp bundle; its +16 counts
// milliseconds.
constexpr uint32_t kTimeStampBundleSlot = 0x8200083C;
constexpr uint32_t kTickCount = 16;

}  // namespace

uint32_t TickCount() { return Word(Word(kTimeStampBundleSlot) + kTickCount); }

// QueryPerformanceFrequency: 1.
uint32_t PerformanceFrequency(Guest& g, i64_be* frequency) {
  *frequency = int64_t(kernel::PerformanceFrequency(g));
  return 1;
}

// QueryPerformanceCounter: the time base; 1.
uint32_t PerformanceCounter(i64_be* counter) {
  *counter = int64_t(kernel::TimeBase());
  return 1;
}

// --- Memory status ---

// GlobalMemoryStatus: the title's physical pages and virtual space.
void MemoryStatusOf(Guest& g, MemoryStatus* status) {
  constexpr uint32_t kPageShift = 12;
  StackFrame frame(g.ctx, 208);
  MemoryStatistics* statistics = At<MemoryStatistics>(frame.Local(80));
  statistics->size = uint32_t(sizeof(MemoryStatistics));
  kernel::QueryMemoryStatistics(g, guest::AddressOf(statistics));
  status->size = uint32_t(sizeof(MemoryStatus));
  status->load = 0;
  status->total_page_file = 0;
  status->available_page_file = 0;
  status->total_physical = statistics->total_pages << kPageShift;
  status->available_physical = statistics->available_pages << kPageShift;
  status->total_virtual = statistics->title_total_virtual;
  status->available_virtual =
      statistics->title_total_virtual - statistics->title_reserved_virtual;
}

// XContentCalculateSize: the space a package of `data_bytes` in `folders`
// folders takes on a device (its blocks, their hash tables and the header).
uint64_t ContentSize(uint32_t data_bytes, uint32_t folders) {
  constexpr uint32_t kBlocksPerTable = 170;
  const uint32_t folder_bytes = ((folders << 6) + 4159) << 1 & 0xFFFFE000u;
  const uint32_t blocks = (folder_bytes + ((data_bytes + 4095) & 0xFFFFF000u)) >> 12;
  const uint32_t tables = (blocks + kBlocksPerTable - 1) / kBlocksPerTable;
  const uint32_t tables2 = tables > 1 ? (tables + kBlocksPerTable - 1) / kBlocksPerTable : 0;
  const uint32_t tables3 = tables2 > 1 ? (tables2 + kBlocksPerTable - 1) / kBlocksPerTable : 0;
  const uint32_t total = (tables + tables2 + tables3) * 2 + blocks;
  return (uint64_t(total) + 10) << 12;
}

// --- Debug output and the debug monitor ---

namespace {

// A string when a wide string couldn't be made 8-bit.
constexpr uint32_t kConversionFailedText = 0x820021B0;

using game::kernel::GraphicsMonitorRoutine;

}  // namespace

// Notification 37 (three words, handed on by address) and 38 (one word):
// the monitor's answer, 0 with none.
uint32_t NotifyMonitor37(Guest& g, uint32_t first, uint32_t second, uint32_t third) {
  StackFrame frame(g.ctx, 112);
  u32_be* words = At<u32_be>(frame.Local(80));
  words[0] = first;
  words[1] = second;
  words[2] = third;
  const uint32_t routine = GraphicsMonitorRoutine();
  if (routine == 0) {
    return 0;
  }
  return g.CallAddress(routine, 37u, frame.Local(80));
}

uint32_t NotifyMonitor38(Guest& g, uint32_t value) {
  const uint32_t routine = GraphicsMonitorRoutine();
  if (routine == 0) {
    return 0;
  }
  return g.CallAddress(routine, 38u, value);
}

// Notification 39 to the debug monitor: the value tagged, then the float.
void NotifyMonitor39(Guest& g, uint32_t value, float number) {
  constexpr uint32_t kTag = 0x02200000;
  uint32_t debug = Word(Word(kernel::kDebugMonitorSlot));
  if (debug != 0) {
    g.CallAddress(Word(debug + kernel::kDebugMonitorRoutine), 39u, value | kTag);
    debug = Word(Word(kernel::kDebugMonitorSlot));
  }
  if (debug != 0) {
    g.CallAddress(Word(debug + kernel::kDebugMonitorRoutine), 39u,
                  std::bit_cast<uint32_t>(number));
  }
}

// The debug print service: the text goes to our log.
void DebugPrint(uint32_t text, uint32_t length) {
  SBX_LOG_DEBUG("debug print: {}",
                std::string_view(reinterpret_cast<const char*>(Bytes(text)), length));
}

// OutputDebugStringA.
void OutputDebugText(Guest& g, uint32_t text) {
  StackFrame frame(g.ctx, 96);
  CountedString* string = At<CountedString>(frame.Local(80));
  string->length = 0;
  string->capacity = 0;
  string->text = 0;
  kernel::InitString(g, guest::AddressOf(string), text);
  DebugPrint(string->text, string->length);
}

// OutputDebugStringW: made 8-bit first.
void OutputDebugWideText(Guest& g, uint32_t text) {
  StackFrame frame(g.ctx, 112);
  kernel::InitWideString(g, frame.Local(88), text);
  const uint32_t status = kernel::WideStringToString(g, frame.Local(80), frame.Local(88), 1);
  CountedString* string = At<CountedString>(frame.Local(80));
  if (kernel::Failed(status)) {
    string->text = kConversionFailedText;
  }
  OutputDebugText(g, string->text);
  if (!kernel::Failed(status)) {
    kernel::FreeString(g, frame.Local(80));
  }
}

// --- Text ---

namespace {

constexpr uint32_t kUtf8 = 65001;
constexpr uint32_t kErrorInsufficientBuffer = 122;
constexpr uint32_t kErrorInvalidParameter = 87;

uint32_t TextLength(uint32_t text) {
  return uint32_t(std::strlen(reinterpret_cast<const char*>(Bytes(text))));
}

// The UTF-8 decoder's tables and limits: writable words the code reads.
constexpr uint32_t kUtf8Offsets = 0x82628720;        // 6 words by trailing count
constexpr uint32_t kUtf8TrailingBytes = 0x82628738;  // 256 bytes by lead byte
constexpr uint32_t kReplacementCharacter = 0x82628700;
constexpr uint32_t kMaxSingleUnit = 0x82628704;
constexpr uint32_t kMaxCodePoint = 0x82628708;
constexpr uint32_t kSurrogateShift = 0x8262870C;
constexpr uint32_t kSurrogateBase = 0x82628710;
constexpr uint32_t kSurrogateMask = 0x82628714;
constexpr uint32_t kHighSurrogateStart = 0x82628718;
constexpr uint32_t kLowSurrogateStart = 0x8262871C;

}  // namespace

// UTF-8 to UTF-16 (MultiByteToWideChar's code page 65001): the units the
// text makes (`length` -1 for up to the terminator), written while they fit
// in `capacity` (0 only counts); 0 with the last error 122 when they don't.
uint32_t Utf8ToWide(Guest& g, uint32_t text, int32_t length, uint32_t wide, int32_t capacity) {
  if (length == -1) {
    length = int32_t(TextLength(text) + 1);
  }
  int32_t count = 0;
  if (length > 0) {
    uint32_t p = text;
    int32_t consumed = 0;
    do {
      const uint8_t lead = *Bytes(p);
      const uint32_t trailing = uint16_t(int16_t(int8_t(*Bytes(kUtf8TrailingBytes + lead))));
      if (int32_t(trailing - text + p) > length) {
        break;
      }
      uint32_t ch = 0;
      // The lead and trailing bytes, six bits a step (as the reference decoder).
      switch (trailing) {
        case 5:
          p++;
          consumed++;
          ch = uint32_t(lead) << 6;
          [[fallthrough]];
        case 4:
          ch = (ch + *Bytes(p++)) << 6;
          consumed++;
          [[fallthrough]];
        case 3:
          ch = (ch + *Bytes(p++)) << 6;
          consumed++;
          [[fallthrough]];
        case 2:
          ch = (ch + *Bytes(p++)) << 6;
          consumed++;
          [[fallthrough]];
        case 1:
          ch = (ch + *Bytes(p++)) << 6;
          consumed++;
          [[fallthrough]];
        case 0:
          ch += *Bytes(p++);
          consumed++;
          break;
        default:
          break;
      }
      ch -= Word(kUtf8Offsets + trailing * 4);
      if (ch <= Word(kMaxSingleUnit)) {
        if (++count <= capacity) {
          At<u16_be>(wide)[0] = uint16_t(ch);
          wide += 2;
        }
      } else if (ch > Word(kMaxCodePoint)) {
        if (++count <= capacity) {
          At<u16_be>(wide)[0] = uint16_t(Word(kReplacementCharacter));
          wide += 2;
        }
      } else {
        ch -= Word(kSurrogateBase);
        const int32_t high = count + 1;
        if (high <= capacity) {
          At<u16_be>(wide)[0] = uint16_t(base::ShiftRight(ch, Word(kSurrogateShift)) + Word(kHighSurrogateStart));
          wide += 2;
        }
        count = high + 1;
        if (count <= capacity) {
          At<u16_be>(wide)[0] = uint16_t((Word(kSurrogateMask) & ch) + Word(kLowSurrogateStart));
          wide += 2;
        }
      }
    } while (consumed < length);
  }
  if (capacity != 0 && capacity < count) {
    threads::SetLastError(g, kErrorInsufficientBuffer);
    return 0;
  }
  return uint32_t(count);
}

// UTF-16 to UTF-8 (WideCharToMultiByte's code page 65001), one to three
// bytes a unit (surrogates are encoded on their own): the bytes the text
// makes, written while they fit in `capacity` and `text` isn't 0; 0 with
// the last error 122 when they don't fit.
uint32_t WideToUtf8(Guest& g, uint32_t wide, int32_t length, uint32_t text, int32_t capacity) {
  if (length == -1) {
    length = game::crt::Wcslen(guest::At<guest::u16_be>(wide)) + 1;  // wcslen
  }
  int32_t count = 0;
  if (length > 0) {
    do {
      const uint32_t unit = *At<u16_be>(wide);
      if (unit <= 0x7F) {
        if (++count <= capacity && text != 0) {
          *Bytes(text++) = uint8_t(unit);
        }
      } else {
        int32_t next = count + 1;
        if (unit <= 0x7FF) {
          if (next <= capacity && text != 0) {
            *Bytes(text++) = uint8_t(0xC0 | (unit >> 6 & 0x1F));
          }
        } else {
          if (next <= capacity && text != 0) {
            *Bytes(text++) = uint8_t(0xE0 | (unit >> 12 & 0x0F));
          }
          next++;
          if (next <= capacity && text != 0) {
            *Bytes(text++) = uint8_t(0x80 | (unit >> 6 & 0x3F));
          }
        }
        count = next + 1;
        if (count <= capacity && text != 0) {
          *Bytes(text++) = uint8_t(0x80 | (unit & 0x3F));
        }
      }
      wide += 2;
    } while (--length != 0);
  }
  if (capacity != 0 && capacity < count) {
    threads::SetLastError(g, kErrorInsufficientBuffer);
    return 0;
  }
  return uint32_t(count);
}

// MultiByteToWideChar: the units written (or needed, for capacity 0); 0
// with the last error set.
uint32_t MultiByteToWideChar(Guest& g, uint32_t code_page, uint32_t text, int32_t length,
                             uint32_t wide, int32_t capacity) {
  if (code_page == kUtf8) {
    return Utf8ToWide(g, text, length, wide, capacity);
  }
  const int32_t units = length == -1 ? int32_t(TextLength(text) + 1) : length;
  if (capacity == 0) {
    return uint32_t(units);
  }
  if (units < 0 || capacity < units) {
    threads::SetLastError(g, kErrorInsufficientBuffer);
    return 0;
  }
  const uint32_t status =
      kernel::MultiByteToWide(g, wide, uint32_t(capacity) * 2, 0, text, uint32_t(units));
  if (!kernel::Failed(status)) {
    return uint32_t(units);
  }
  threads::SetLastErrorFromStatus(g, status);
  return 0;
}

// WideCharToMultiByte: the bytes written (or needed, for capacity 0); 0
// with the last error set. No default character is ever used.
uint32_t WideCharToMultiByte(Guest& g, uint32_t code_page, uint32_t wide, int32_t length,
                             uint32_t text, int32_t capacity, u32_be* used_default) {
  if (used_default != nullptr) {
    *used_default = 0;
  }
  if (code_page == kUtf8) {
    return WideToUtf8(g, wide, length, text, capacity);
  }
  const int32_t units = length == -1 ? game::crt::Wcslen(guest::At<guest::u16_be>(wide)) + 1  // wcslen
                                     : length;
  if (capacity == 0) {
    return uint32_t(units);
  }
  if (units < 0 || capacity < units) {
    threads::SetLastError(g, kErrorInsufficientBuffer);
    return 0;
  }
  const uint32_t status =
      kernel::WideToMultiByte(g, text, uint32_t(capacity), 0, wide, uint32_t(units) * 2);
  if (!kernel::Failed(status)) {
    return uint32_t(units);
  }
  threads::SetLastErrorFromStatus(g, status);
  return 0;
}

namespace {

// CompareStringA's sort weights by byte, and its answers for texts that
// differ only in weights it passes over: writable words the code reads.
constexpr uint32_t kSortWeights = 0x82628290;
constexpr uint32_t kTieAnswers = 0x82628690;

constexpr uint32_t kIgnoreCase = 0x1;
constexpr uint32_t kIgnoreSymbols = 0x4;
constexpr uint32_t kStringSort = 0x1000;

// A weight's kinds.
constexpr uint32_t kPunctuation = 0x10000;  // Sorted after the rest (word sort)
constexpr uint32_t kSymbol = 0x20000;
constexpr uint32_t kUpperCase = 0x100000;
constexpr uint32_t kLowerCaseWeight = 0x80000;

constexpr uint32_t kLess = 1;
constexpr uint32_t kGreater = 3;

}  // namespace

// CompareStringA (no locale): 1 less, 2 equal, 3 greater; 0 with the last
// error 87 for a null text or a length below -1. Lengths -1 for up to the
// terminator.
uint32_t CompareText(Guest& g, uint32_t flags, uint32_t first, int32_t first_length,
                     uint32_t second, int32_t second_length) {
  const bool ignore_case = (flags & kIgnoreCase) != 0;
  const bool word_sort = (flags & kStringSort) == 0;
  const bool ignore_symbols = (flags & kIgnoreSymbols) != 0;
  if (first == 0 || second == 0 || first_length < -1 || second_length < -1) {
    threads::SetLastError(g, kErrorInvalidParameter);
    return 0;
  }
  // Which way the punctuation passed over leans, for texts otherwise equal.
  uint32_t tie = 0;
  while (first_length != 0) {
    if (second_length == 0) {
      return first_length != 0 ? kLess : kGreater;
    }
    const uint8_t a = *Bytes(first);
    const uint8_t b = *Bytes(second);
    if (a == 0 && b == 0) {
      return Word(kTieAnswers + tie * 4);
    }
    if (a == 0) {
      return kLess;
    }
    if (b == 0) {
      return kGreater;
    }
    uint32_t weight_a = Word(kSortWeights + a * 4u);
    uint32_t weight_b = Word(kSortWeights + b * 4u);
    bool skip_first = false;
    bool skip_second = false;
    bool compare = true;
    if (word_sort && (weight_a & kPunctuation) != 0) {
      if ((weight_b & kPunctuation) != 0) {
        if (weight_a < weight_b) {
          tie = 7;
        } else if (weight_a > weight_b) {
          tie = 11;
        }
        compare = false;
      } else {
        tie = (tie == 0 ? 4 : tie) | 1;
        skip_first = true;
      }
    } else if (word_sort && (weight_b & kPunctuation) != 0) {
      tie = (tie == 0 ? 8 : tie) | 2;
      skip_second = true;
    } else if (ignore_symbols && (weight_a & kSymbol) != 0) {
      skip_first = true;
    } else if (ignore_symbols && (weight_b & kSymbol) != 0) {
      skip_second = true;
    }
    if (skip_first) {
      first_length--;
      first++;
      continue;
    }
    if (skip_second) {
      second++;
      second_length--;
      continue;
    }
    if (compare) {
      if (ignore_case) {
        if ((weight_a & kUpperCase) != 0) {
          weight_a = (a + 32u) | kLowerCaseWeight;
        }
        if ((weight_b & kUpperCase) != 0) {
          weight_b = (b + 32u) | kLowerCaseWeight;
        }
      }
      if (weight_a < weight_b) {
        return kLess;
      }
      if (weight_a > weight_b) {
        return kGreater;
      }
    }
    second_length--;
    second++;
    first_length--;
    first++;
  }
  if (second_length == 0) {
    return Word(kTieAnswers + tie * 4);
  }
  return kGreater;
}

// lstrcmpiA: CompareStringA ignoring case less 2, with the C runtime's
// compare when that fails.
int32_t CompareTextIgnoringCase(Guest& g, uint32_t first, uint32_t second) {
  const uint32_t compared = CompareText(g, kIgnoreCase, first, -1, second, -1);
  if (compared != 0) {
    return int32_t(compared) - 2;
  }
  if (first == 0) {
    return second != 0 ? -1 : 0;
  }
  if (second == 0) {
    return 1;
  }
  return int32_t(game::crt::CompareNoCase(first, second));  // _stricmp
}

// --- Time ---

namespace {

// Minutes as 100 ns steps (the minutes times 60 kept to 32 bits, as the
// original's).
int64_t MinutesToTicks(uint32_t minutes) { return int64_t(int32_t(minutes * 60)) * 10000000; }

LocalTime* LocalTimeAt(uint8_t* bytes) { return reinterpret_cast<LocalTime*>(bytes); }

}  // namespace

// FileTimeToSystemTime: 1.
uint32_t FileTimeToLocalTime(Guest& g, const i64_be* time, LocalTime* out) {
  StackFrame frame(g.ctx, 128);
  *At<i64_be>(frame.Local(80)) = int64_t(*time);
  kernel::TimeToFields(g, frame.Local(80), frame.Local(96));
  const TimeFields* fields = At<TimeFields>(frame.Local(96));
  out->year = fields->year;
  out->month = fields->month;
  out->day = fields->day;
  out->day_of_week = fields->weekday;
  out->hour = fields->hour;
  out->minute = fields->minute;
  out->second = fields->second;
  out->millisecond = fields->millisecond;
  return 1;
}

// SystemTimeToFileTime: 1, or 0 with the last error set for a date that
// isn't one. The fields' weekday is left as the stack held it (the kernel
// doesn't read it).
uint32_t LocalTimeToFileTime(Guest& g, const LocalTime* time, i64_be* out) {
  StackFrame frame(g.ctx, 128);
  TimeFields* fields = At<TimeFields>(frame.Local(96));
  fields->year = time->year;
  fields->month = time->month;
  fields->day = time->day;
  fields->hour = time->hour;
  fields->minute = time->minute;
  fields->second = time->second;
  fields->millisecond = time->millisecond;
  if (uint8_t(kernel::FieldsToTime(g, frame.Local(96), frame.Local(80))) == 0) {
    threads::SetLastErrorFromStatus(g, kernel::kStatusInvalidParameter);
    return 0;
  }
  *out = int64_t(*At<i64_be>(frame.Local(80)));
  return 1;
}

// GetCutoverTime: when the zone's change `change` (a date, or the Nth
// weekday of a month) next comes at or after `now`, in `cutover` (UTC as
// the zone gives it). With `this_year` the rule is taken in now's year.
bool CutoverTime(Guest& g, const LocalTime* change, i64_be* cutover, const i64_be* now,
                 uint32_t this_year) {
  StackFrame frame(g.ctx, 256);
  LocalTime* today = LocalTimeAt(Bytes(frame.Local(112)));
  FileTimeToLocalTime(g, now, today);

  if (change->year != 0) {
    if (LocalTimeToFileTime(g, change, cutover) == 0) {
      return false;
    }
    return int64_t(*cutover) >= int64_t(*now);
  }

  const int16_t week = int16_t(uint16_t(change->day));  // 5: the last
  if (week > 5 || week == 0) {
    return false;
  }
  const uint16_t month = change->month;
  const int16_t weekday = int16_t(uint16_t(change->day_of_week));
  // Whether this year's change may already have passed (it's this month).
  bool may_have_passed = false;
  int16_t year;
  if ((this_year & 0xFF) == 0) {
    if (int16_t(month) < int32_t(uint16_t(today->month))) {
      year = int16_t(today->year + 1);
    } else {
      year = int16_t(uint16_t(today->year));
      may_have_passed = int16_t(month) == int32_t(uint16_t(today->month));
    }
  } else {
    year = int16_t(uint16_t(today->year));
  }

  TimeFields* fields = At<TimeFields>(frame.Local(96));
  TimeFields* found = At<TimeFields>(frame.Local(128));
  i64_be* time = At<i64_be>(frame.Local(80));
  const uint32_t fields_address = frame.Local(96);
  const uint32_t found_address = frame.Local(128);
  const uint32_t time_address = frame.Local(80);
  // The month's first day at the change's hour.
  auto first_of_month = [&] {
    fields->year = uint16_t(year);
    fields->month = month;
    fields->day = 1;
    fields->weekday = 0;
    fields->hour = change->hour;
    fields->minute = change->minute;
    fields->second = change->second;
    fields->millisecond = change->millisecond;
  };
  first_of_month();
  if (uint8_t(kernel::FieldsToTime(g, fields_address, time_address)) == 0) {
    return false;
  }
  for (;;) {
    // The first such weekday, then a week on for each week after the first
    // while the month has it.
    kernel::TimeToFields(g, time_address, found_address);
    const int16_t first_weekday = int16_t(uint16_t(found->weekday));
    uint16_t day;
    if (first_weekday > weekday) {
      day = uint16_t(weekday - first_weekday + int16_t(uint16_t(fields->day)) + 7);
    } else if (first_weekday < weekday) {
      day = uint16_t(weekday - first_weekday + uint16_t(fields->day));
    } else {
      day = fields->day;
    }
    if (week > 1) {
      uint16_t next = day;
      int16_t weeks = 1;
      for (;;) {
        fields->day = uint16_t(next + 7);
        if (uint8_t(kernel::FieldsToTime(g, fields_address, time_address)) == 0) {
          break;
        }
        kernel::TimeToFields(g, time_address, found_address);
        weeks++;
        day = found->day;
        if (weeks >= week) {
          break;
        }
        next = fields->day;
      }
    }
    fields->day = day;
    if (uint8_t(kernel::FieldsToTime(g, fields_address, time_address)) == 0) {
      return false;
    }
    const int64_t result = *time;
    bool passed = false;
    if (may_have_passed) {
      const int32_t change_day = int16_t(uint16_t(fields->day));
      const int32_t today_day = uint16_t(today->day);
      passed = change_day < today_day || (change_day == today_day && result < int64_t(*now));
    }
    if (!passed) {
      *cutover = result;
      return true;
    }
    // This year's has passed: next year's.
    year = int16_t(year + 1);
    first_of_month();
    may_have_passed = false;
    if (uint8_t(kernel::FieldsToTime(g, fields_address, time_address)) == 0) {
      return false;
    }
  }
}

// The console's time zone settings into `zone`, and whether daylight time is
// on: 0, or the error the settings gave.
uint32_t ReadTimeZoneSettings(Guest& g, TimeZoneInformation* zone, u32_be* daylight_on) {
  constexpr uint32_t kUserSettings = 3;
  StackFrame frame(g.ctx, 160);
  const uint32_t size = frame.Local(80);
  *At<u16_be>(size) = 0;
  for (uint32_t offset = 92; offset <= 104; offset += 4) {
    *At<u32_be>(frame.Local(offset)) = 0;
  }
  // Each setting is 4 bytes at the frame's offset.
  auto read = [&](uint32_t setting, uint32_t offset) {
    return kernel::GetConfigSetting(g, kUserSettings, setting, frame.Local(offset), 4, size);
  };
  auto bytes_at = [&](uint32_t offset) { return Bytes(frame.Local(offset)); };
  // A zone name: four 8-bit letters.
  auto set_name = [&](u16_be* name, uint32_t offset) {
    for (int i = 0; i < 4; i++) {
      name[i] = bytes_at(offset)[i];
    }
    name[4] = 0;
  };
  // A change date: month, week, weekday and hour.
  auto set_date = [&](uint8_t* date, uint32_t offset) {
    game::crt::FillMemory(guest::AddressOf(date), 0u, 16u);  // memset
    LocalTime* change = LocalTimeAt(date);
    change->month = bytes_at(offset)[0];
    change->day = bytes_at(offset)[1];
    change->day_of_week = bytes_at(offset)[2];
    change->hour = bytes_at(offset)[3];
  };

  uint32_t status = read(1, 92);
  if (kernel::Failed(status)) {
    return kernel::StatusToError(g, status);
  }
  zone->bias = int32_t(*At<u32_be>(frame.Local(92)));
  if (kernel::Failed(status = read(2, 108))) {
    return kernel::StatusToError(g, status);
  }
  set_name(zone->standard_name, 108);
  if (kernel::Failed(status = read(3, 112))) {
    return kernel::StatusToError(g, status);
  }
  set_name(zone->daylight_name, 112);
  if (kernel::Failed(status = read(4, 84))) {
    return kernel::StatusToError(g, status);
  }
  set_date(zone->standard_date, 84);
  if (kernel::Failed(status = read(5, 88))) {
    return kernel::StatusToError(g, status);
  }
  set_date(zone->daylight_date, 88);
  if (kernel::Failed(status = read(6, 96))) {
    return kernel::StatusToError(g, status);
  }
  zone->standard_bias = int32_t(*At<u32_be>(frame.Local(96)));
  if (kernel::Failed(status = read(7, 100))) {
    return kernel::StatusToError(g, status);
  }
  zone->daylight_bias = int32_t(*At<u32_be>(frame.Local(100)));
  if (daylight_on != nullptr) {
    if (kernel::Failed(status = read(12, 104))) {
      return kernel::StatusToError(g, status);
    }
    // Bit 1 set turns daylight time off.
    *daylight_on = (*At<u32_be>(frame.Local(104)) & 2) == 0 ? 1 : 0;
  }
  return 0;
}

// GetTimeZoneInformation: 0 unknown (no changes), 1 standard time, 2
// daylight time; -1 with the last error set when the settings can't be read.
uint32_t TimeZoneInfo(Guest& g, TimeZoneInformation* zone) {
  constexpr uint32_t kUnknown = 0, kStandard = 1, kDaylight = 2;
  StackFrame frame(g.ctx, 144);
  const uint32_t error = ReadTimeZoneSettings(g, zone, At<u32_be>(frame.Local(80)));
  if (error != 0) {
    threads::SetLastError(g, error);
    return 0xFFFFFFFF;
  }
  if (*At<u32_be>(frame.Local(80)) == 0) {
    zone->standard_bias = 0;
    game::crt::FillMemory(guest::AddressOf(zone->standard_date), 0u, 16u);  // memset
    zone->daylight_bias = 0;
    game::crt::FillMemory(guest::AddressOf(zone->daylight_date), 0u, 16u);  // memset
    game::crt::FillMemory(guest::AddressOf(zone->daylight_name), 0u, 64u);  // memset
  }
  i64_be* now = At<i64_be>(frame.Local(88));
  kernel::QuerySystemTime(g, frame.Local(88));
  const LocalTime* standard = LocalTimeAt(zone->standard_date);
  const LocalTime* daylight = LocalTimeAt(zone->daylight_date);
  if (standard->month == 0 || daylight->month == 0) {
    return kUnknown;
  }
  i64_be* standard_change = At<i64_be>(frame.Local(104));
  i64_be* daylight_change = At<i64_be>(frame.Local(96));
  if (!CutoverTime(g, standard, standard_change, now, 1) ||
      !CutoverTime(g, daylight, daylight_change, now, 1)) {
    return kUnknown;
  }
  // Both changes in UTC: daylight time starts at standard time's offset,
  // standard time at daylight time's.
  const int64_t bias = MinutesToTicks(uint32_t(int32_t(zone->bias)));
  const int64_t daylight_starts = int64_t(*daylight_change) +
                                  MinutesToTicks(uint32_t(int32_t(zone->standard_bias))) + bias;
  const int64_t standard_starts = int64_t(*standard_change) +
                                  MinutesToTicks(uint32_t(int32_t(zone->daylight_bias))) + bias;
  const int64_t time = *now;
  if (daylight_starts < standard_starts) {
    return time < daylight_starts || time >= standard_starts ? kStandard : kDaylight;
  }
  return time < standard_starts || time >= daylight_starts ? kDaylight : kStandard;
}

// The minutes from local time to UTC now, as 100 ns steps.
void TimeZoneBias(Guest& g, i64_be* bias) {
  StackFrame frame(g.ctx, 272);
  TimeZoneInformation* zone = At<TimeZoneInformation>(frame.Local(80));
  const uint32_t kind = TimeZoneInfo(g, zone);
  const uint32_t zone_bias = uint32_t(int32_t(zone->bias));
  uint32_t minutes = 0;
  if (kind == 0) {
    minutes = zone_bias;
  } else if (kind == 1) {
    minutes = zone_bias + uint32_t(int32_t(zone->standard_bias));
  } else if (kind == 2) {
    minutes = zone_bias + uint32_t(int32_t(zone->daylight_bias));
  }
  *bias = MinutesToTicks(minutes);
}

// GetLocalTime.
void LocalTimeNow(Guest& g, LocalTime* out) {
  StackFrame frame(g.ctx, 144);
  kernel::QuerySystemTime(g, frame.Local(80));
  TimeZoneBias(g, At<i64_be>(frame.Local(88)));
  *At<i64_be>(frame.Local(96)) =
      int64_t(*At<i64_be>(frame.Local(80))) - int64_t(*At<i64_be>(frame.Local(88)));
  kernel::TimeToFields(g, frame.Local(96), frame.Local(112));
  const TimeFields* fields = At<TimeFields>(frame.Local(112));
  out->year = fields->year;
  out->month = fields->month;
  out->day_of_week = fields->weekday;
  out->day = fields->day;
  out->hour = fields->hour;
  out->minute = fields->minute;
  out->second = fields->second;
  out->millisecond = fields->millisecond;
}

// --- Files and the rest ---

// GetFileSize: the size's low word (its high word in `high`), or -1 with the
// last error set (0 when the size's low word is -1).
uint32_t FileSize(Guest& g, uint32_t file, u32_be* high) {
  StackFrame frame(g.ctx, 112);
  if (game::files::GetFileSizeEx(g, file, frame.Local(80)) == 0) {
    return 0xFFFFFFFF;
  }
  if (high != nullptr) {
    *high = *At<u32_be>(frame.Local(80));
  }
  if (*At<u32_be>(frame.Local(84)) == 0xFFFFFFFF) {
    threads::SetLastError(g, 0);
  }
  return *At<u32_be>(frame.Local(84));
}

// ReadFileEx's completion, run at the thread's next alertable wait: the
// game's routine with the read's error and bytes.
void CompleteRead(Guest& g, uint32_t routine, uint32_t io_status) {
  const uint32_t status = *At<u32_be>(io_status);
  uint32_t error = 0;
  uint32_t bytes;
  if ((status & 0xC0000000) == 0xC0000000) {
    error = kernel::StatusToError(g, status);
    bytes = 0;
  } else {
    bytes = At<u32_be>(io_status)[1];
  }
  g.CallAddress(routine, error, bytes, io_status);
}

}  // namespace game::xapi

namespace {

using game::files::SystemOverlapped;
using guest::At;
using guest::Guest;
using guest::u32_be;
using i64_be = guest::be<int64_t>;
namespace xapi = game::xapi;

}  // namespace

#define SBX_XAPI_FALLBACK(name)        \
  GUEST_FUNC_PROLOGUE();               \
  [[maybe_unused]] Guest g(ctx, base);

// XMemCpy
extern "C" GUEST_FUNC(sub_822932D0) {
  SBX_XAPI_FALLBACK(sub_822932D0)
  ctx.r3.u64 = xapi::CopyMemory(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// XMemCpy's line copy (r3 where to, r4 from, r5 the bytes); gives where it ended
extern "C" GUEST_FUNC(sub_82294A00) {
  SBX_XAPI_FALLBACK(sub_82294A00)
  ctx.r3.u64 = xapi::CopyLines(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// XMemSet
extern "C" GUEST_FUNC(sub_82293CF8) {
  SBX_XAPI_FALLBACK(sub_82293CF8)
  ctx.r3.u64 = xapi::FillMemory(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// GetTickCount
extern "C" GUEST_FUNC(sub_82293130) {
  SBX_XAPI_FALLBACK(sub_82293130)
  ctx.r3.u64 = xapi::TickCount();
}

// QueryPerformanceFrequency
extern "C" GUEST_FUNC(sub_8259F4E0) {
  SBX_XAPI_FALLBACK(sub_8259F4E0)
  ctx.r3.u64 = xapi::PerformanceFrequency(g, At<i64_be>(ctx.r3.u32));
}

// QueryPerformanceCounter
extern "C" GUEST_FUNC(sub_8259F788) {
  SBX_XAPI_FALLBACK(sub_8259F788)
  ctx.r3.u64 = xapi::PerformanceCounter(At<i64_be>(ctx.r3.u32));
}

// GetSystemTimeAsFileTime
extern "C" GUEST_FUNC(sub_8259F700) {
  SBX_XAPI_FALLBACK(sub_8259F700)
  game::kernel::QuerySystemTime(g, ctx.r3.u32);
}

// GlobalMemoryStatus
extern "C" GUEST_FUNC(sub_822927E0) {
  SBX_XAPI_FALLBACK(sub_822927E0)
  xapi::MemoryStatusOf(g, At<game::MemoryStatus>(ctx.r3.u32));
}

// XContentCalculateSize (r3 the data's bytes, r4 the folders)
extern "C" GUEST_FUNC(sub_82293660) {
  SBX_XAPI_FALLBACK(sub_82293660)
  ctx.r3.u64 = xapi::ContentSize(ctx.r3.u32, ctx.r4.u32);
}

// XUserSetContext. Xbox Live: XUserSetContextEx with no request.
uint32_t xapi::SetUserContext(Guest& g, uint32_t user, uint32_t id, uint32_t value) {
  return sbx::online::UserSetContext(g, user, id, value, 0u);
}
extern "C" GUEST_FUNC(sub_822929B0) {
  SBX_XAPI_FALLBACK(sub_822929B0)
  ctx.r3.u64 = xapi::SetUserContext(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// XUserSetProperty. Xbox Live: XUserSetPropertyEx with no request.
uint32_t xapi::SetUserProperty(Guest& g, uint32_t user, uint32_t id, uint32_t size, uint32_t value) {
  return sbx::online::UserSetProperty(g, user, id, size, value, 0u);
}
extern "C" GUEST_FUNC(sub_82292A58) {
  SBX_XAPI_FALLBACK(sub_82292A58)
  ctx.r3.u64 = xapi::SetUserProperty(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// ReadFileEx's completion (r3 the game's routine, r4 the read's status)
extern "C" GUEST_FUNC(sub_82292E28) {
  SBX_XAPI_FALLBACK(sub_82292E28)
  xapi::CompleteRead(g, ctx.r3.u32, ctx.r4.u32);
}

// GetFileSize
extern "C" GUEST_FUNC(sub_82294028) {
  SBX_XAPI_FALLBACK(sub_82294028)
  ctx.r3.u64 = xapi::FileSize(g, ctx.r3.u32, At<u32_be>(ctx.r4.u32));
}

// lstrcpyW: the C runtime's wcscpy
uint32_t xapi::CopyWideText(uint32_t to, uint32_t from) { return crt::CopyWideString(to, from); }
extern "C" GUEST_FUNC(sub_82293790) {
  SBX_XAPI_FALLBACK(sub_82293790)
  ctx.r3.u64 = xapi::CopyWideText(ctx.r3.u32, ctx.r4.u32);
}

// CompareStringA (r3 the flags, then the texts and their lengths)
extern "C" GUEST_FUNC(sub_82294B20) {
  SBX_XAPI_FALLBACK(sub_82294B20)
  ctx.r3.u64 = xapi::CompareText(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.s32, ctx.r6.u32, ctx.r7.s32);
}

// lstrcmpiA
extern "C" GUEST_FUNC(sub_82293C28) {
  SBX_XAPI_FALLBACK(sub_82293C28)
  ctx.r3.s64 = xapi::CompareTextIgnoringCase(g, ctx.r3.u32, ctx.r4.u32);
}

// MultiByteToWideChar (r4 the flags, unused)
extern "C" GUEST_FUNC(sub_82294090) {
  SBX_XAPI_FALLBACK(sub_82294090)
  ctx.r3.u64 = xapi::MultiByteToWideChar(g, ctx.r3.u32, ctx.r5.u32, ctx.r6.s32, ctx.r7.u32,
                                         ctx.r8.s32);
}

// MultiByteToWideChar's UTF-8 (r3 the text, r4 its length, r5 where to, r6 the capacity)
extern "C" GUEST_FUNC(sub_82294D60) {
  SBX_XAPI_FALLBACK(sub_82294D60)
  ctx.r3.u64 = xapi::Utf8ToWide(g, ctx.r3.u32, ctx.r4.s32, ctx.r5.u32, ctx.r6.s32);
}

// WideCharToMultiByte (r4 the flags and r9 the default character, unused)
extern "C" GUEST_FUNC(sub_82294168) {
  SBX_XAPI_FALLBACK(sub_82294168)
  ctx.r3.u64 = xapi::WideCharToMultiByte(g, ctx.r3.u32, ctx.r5.u32, ctx.r6.s32, ctx.r7.u32,
                                         ctx.r8.s32, At<u32_be>(ctx.r10.u32));
}

// WideCharToMultiByte's UTF-8 (r3 the text, r4 its length, r5 where to, r6 the capacity)
extern "C" GUEST_FUNC(sub_82294F60) {
  SBX_XAPI_FALLBACK(sub_82294F60)
  ctx.r3.u64 = xapi::WideToUtf8(g, ctx.r3.u32, ctx.r4.s32, ctx.r5.u32, ctx.r6.s32);
}

// swprintf: the arguments after the format go to the caller's parameter
// words, where the formatter reads them (the rest are on the stack after).
extern "C" GUEST_FUNC(sub_822942B8) {
  SBX_XAPI_FALLBACK(sub_822942B8)
  const uint64_t arguments[] = {ctx.r5.u64, ctx.r6.u64, ctx.r7.u64,
                                ctx.r8.u64, ctx.r9.u64, ctx.r10.u64};
  const uint32_t list = ctx.r1.u32 + 32;
  for (uint32_t i = 0; i < 6; i++) {
    At<guest::be<uint64_t>>(list)[i] = arguments[i];
  }
  ctx.r3.u64 = game::kernel::FormatWide(g, ctx.r3.u32, ctx.r4.u32, list);
}

// GetLocalTime
extern "C" GUEST_FUNC(sub_82294300) {
  SBX_XAPI_FALLBACK(sub_82294300)
  xapi::LocalTimeNow(g, At<game::LocalTime>(ctx.r3.u32));
}

// GetTimeZoneBias (r3 where the 64-bit bias goes)
extern "C" GUEST_FUNC(sub_82295098) {
  SBX_XAPI_FALLBACK(sub_82295098)
  xapi::TimeZoneBias(g, At<i64_be>(ctx.r3.u32));
}

// GetTimeZoneInformation
extern "C" GUEST_FUNC(sub_822957E8) {
  SBX_XAPI_FALLBACK(sub_822957E8)
  ctx.r3.u64 = xapi::TimeZoneInfo(g, At<game::TimeZoneInformation>(ctx.r3.u32));
}

// ReadTimeZoneSettings (r3 the zone, r4 where daylight time's switch goes, or 0)
extern "C" GUEST_FUNC(sub_82298E60) {
  SBX_XAPI_FALLBACK(sub_82298E60)
  ctx.r3.u64 = xapi::ReadTimeZoneSettings(g, At<game::TimeZoneInformation>(ctx.r3.u32),
                                          At<u32_be>(ctx.r4.u32));
}

// GetCutoverTime (r3 the change, r4 where the time goes, r5 now, r6 this year only)
extern "C" GUEST_FUNC(sub_82298C08) {
  SBX_XAPI_FALLBACK(sub_82298C08)
  ctx.r3.u64 = xapi::CutoverTime(g, At<game::LocalTime>(ctx.r3.u32), At<i64_be>(ctx.r4.u32),
                                 At<i64_be>(ctx.r5.u32), ctx.r6.u32)
                   ? 1
                   : 0;
}

// SystemTimeToFileTime
extern "C" GUEST_FUNC(sub_822990A0) {
  SBX_XAPI_FALLBACK(sub_822990A0)
  ctx.r3.u64 = xapi::LocalTimeToFileTime(g, At<game::LocalTime>(ctx.r3.u32),
                                         At<i64_be>(ctx.r4.u32));
}

// FileTimeToSystemTime
extern "C" GUEST_FUNC(sub_82299140) {
  SBX_XAPI_FALLBACK(sub_82299140)
  ctx.r3.u64 = xapi::FileTimeToLocalTime(g, At<i64_be>(ctx.r3.u32),
                                         At<game::LocalTime>(ctx.r4.u32));
}

// OutputDebugStringA
extern "C" GUEST_FUNC(sub_82293CB8) {
  SBX_XAPI_FALLBACK(sub_82293CB8)
  xapi::OutputDebugText(g, ctx.r3.u32);
}

// The debug print of a counted string (r3 the string)
extern "C" GUEST_FUNC(sub_82294CF0) {
  SBX_XAPI_FALLBACK(sub_82294CF0)
  const game::CountedString* string = At<game::CountedString>(ctx.r3.u32);
  xapi::DebugPrint(string->text, string->length);
}

// The debug print service (r3 the text, r4 its length)
extern "C" GUEST_FUNC(sub_822957E0) {
  SBX_XAPI_FALLBACK(sub_822957E0)
  xapi::DebugPrint(ctx.r3.u32, ctx.r4.u32 & 0xFFFF);
}

// OutputDebugStringW
extern "C" GUEST_FUNC(sub_8259FCA0) {
  SBX_XAPI_FALLBACK(sub_8259FCA0)
  xapi::OutputDebugWideText(g, ctx.r3.u32);
}

// The graphics monitor's notification 37 (three words)
extern "C" GUEST_FUNC(sub_8259F518) {
  SBX_XAPI_FALLBACK(sub_8259F518)
  ctx.r3.u64 = xapi::NotifyMonitor37(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// The graphics monitor's notification 38 (one word)
extern "C" GUEST_FUNC(sub_8259F5A0) {
  SBX_XAPI_FALLBACK(sub_8259F5A0)
  ctx.r3.u64 = xapi::NotifyMonitor38(g, ctx.r3.u32);
}

// The debug monitor's notification 39 (r3 a word, f1 a float)
extern "C" GUEST_FUNC(sub_8259F618) {
  SBX_XAPI_FALLBACK(sub_8259F618)
  xapi::NotifyMonitor39(g, ctx.r3.u32, float(ctx.f1.f64));
}
