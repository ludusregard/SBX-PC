// The C runtime's string and memory functions: memset,
// memmove and its checked forms, the second memcpy, the string copies and
// compares, bsearch, _snscanf's set-up and the stack probe. Each keeps the
// library's behavior: what an overlapping copy leaves, what a short buffer
// gets, the errno codes and the invalid-parameter handler's call.

#include "game/c_runtime.h"

#include "base/settings.h"
#include "renderer/buffers.h"

#include <climits>
#include <cstring>


namespace game::crt {

using guest::At;
using guest::u16_be;
using guest::u32_be;

namespace {

constexpr int32_t kErrnoInvalid = 22, kErrnoRange = 34;

// errno set and the invalid-parameter handler called; the code back.
int32_t Fail(Guest& g, int32_t code) {
  *At<u32_be>(game::crt::ErrnoAddress(g)) = uint32_t(code);  // _errno
  InvalidParameter(g);
  return code;
}

uint8_t& Byte(uint32_t address) { return *At<uint8_t>(address); }

int32_t LowerAscii(int32_t c) { return c >= 'A' && c <= 'Z' ? c | 0x20 : c; }

// A range inside one stretch of host memory (guest memory from 0xE0000000 may sit apart).
bool Contiguous(uint32_t address, uint32_t size) {
  const uint64_t end = uint64_t(address) + size;
  return end <= 0x100000000ull && (address >= 0xE0000000u || end <= 0xE0000000u);
}

bool Overlap(uint32_t a, uint32_t b, uint32_t size) {
  return (a < b ? b - a : a - b) < size;
}

}  // namespace

uint32_t FillMemory(uint32_t destination, uint8_t value, uint32_t size) {
  if (Contiguous(destination, size)) {
    std::memset(guest::Host(destination), value, size);
    return destination;
  }
  for (uint32_t i = 0; i < size; i++) {
    Byte(destination + i) = value;
  }
  return destination;
}

uint32_t CopyForward(uint32_t destination, uint32_t source, uint32_t size) {
  if (Contiguous(destination, size) && Contiguous(source, size) &&
      !Overlap(destination, source, size)) {
    std::memcpy(guest::Host(destination), guest::Host(source), size);
    return destination;
  }
  // Bytes until the destination is word-aligned, then words (each read whole before it's
  // written, which decides what an overlapping copy leaves), then the last bytes.
  uint32_t to = destination, from = source;
  while ((to & 3) != 0 && size != 0) {
    Byte(to++) = Byte(from++);
    size--;
  }
  for (uint32_t words = size >> 2; words != 0; words--) {
    const uint8_t b0 = Byte(from), b1 = Byte(from + 1), b2 = Byte(from + 2), b3 = Byte(from + 3);
    Byte(to) = b0;
    Byte(to + 1) = b1;
    Byte(to + 2) = b2;
    Byte(to + 3) = b3;
    to += 4;
    from += 4;
  }
  for (uint32_t left = size & 3; left != 0; left--) {
    Byte(to++) = Byte(from++);
  }
  return destination;
}

uint32_t MoveMemory(Guest& g, uint32_t destination, uint32_t source, uint32_t size) {
  if (destination == source) {
    return destination;
  }
  if (int32_t(destination) < int32_t(source)) {
    return renderer::Memcpy(g, destination, source, size);  // memcpy (wrapped)
  }
  // From the end down: safe for a destination above the source.
  if (Contiguous(destination, size) && Contiguous(source, size)) {
    std::memmove(guest::Host(destination), guest::Host(source), size);
    return destination;
  }
  uint32_t to = destination + size, from = source + size;
  while ((to & 3) != 0 && size != 0) {
    Byte(--to) = Byte(--from);
    size--;
  }
  for (uint32_t words = size >> 2; words != 0; words--) {
    to -= 4;
    from -= 4;
    const uint8_t b0 = Byte(from), b1 = Byte(from + 1), b2 = Byte(from + 2), b3 = Byte(from + 3);
    Byte(to) = b0;
    Byte(to + 1) = b1;
    Byte(to + 2) = b2;
    Byte(to + 3) = b3;
  }
  for (uint32_t left = size & 3; left != 0; left--) {
    Byte(--to) = Byte(--from);
  }
  return destination;
}

int32_t CopyMemoryChecked(Guest& g, uint32_t destination, uint32_t room, uint32_t source,
                          uint32_t size) {
  if (size == 0) {
    return 0;
  }
  if (destination == 0) {
    return Fail(g, kErrnoInvalid);
  }
  if (source != 0 && room >= size) {
    renderer::Memcpy(g, destination, source, size);  // memcpy (wrapped)
    return 0;
  }
  FillMemory(destination, 0, room);
  if (source == 0) {
    return Fail(g, kErrnoInvalid);
  }
  if (room >= size) {
    return kErrnoInvalid;
  }
  return Fail(g, kErrnoRange);
}

int32_t MoveMemoryChecked(Guest& g, uint32_t destination, uint32_t room, uint32_t source,
                          uint32_t size) {
  if (size == 0) {
    return 0;
  }
  if (destination == 0 || source == 0) {
    return Fail(g, kErrnoInvalid);
  }
  if (room < size) {
    return Fail(g, kErrnoRange);
  }
  MoveMemory(g, destination, source, size);
  return 0;
}

uint32_t CopyWideString(uint32_t destination, uint32_t source) {
  uint32_t to = destination;
  uint16_t c;
  do {
    c = *At<u16_be>(source);
    source += 2;
    *At<u16_be>(to) = c;
    to += 2;
  } while (c != 0);
  return destination;
}

uint32_t CopyStringCounted(uint32_t destination, uint32_t source, uint32_t count) {
  uint32_t to = destination;
  while (count != 0) {
    const uint8_t c = Byte(source++);
    Byte(to++) = c;
    if (c == 0) {
      // The rest of the count padded with zeros.
      for (uint32_t left = count - 1; left != 0; left--) {
        Byte(to++) = 0;
      }
      break;
    }
    count--;
  }
  return destination;
}

int32_t CopyStringChecked(Guest& g, uint32_t destination, uint32_t room, uint32_t source) {
  if (destination == 0 || room == 0) {
    return Fail(g, kErrnoInvalid);
  }
  if (source == 0) {
    Byte(destination) = 0;
    return Fail(g, kErrnoInvalid);
  }
  uint32_t to = destination;
  for (;;) {
    const uint8_t c = Byte(source++);
    Byte(to++) = c;
    if (c == 0 || --room == 0) {
      break;
    }
  }
  if (room == 0) {
    Byte(destination) = 0;
    return Fail(g, kErrnoRange);
  }
  return 0;
}

int32_t CopyWideStringChecked(Guest& g, uint32_t destination, uint32_t room, uint32_t source) {
  if (destination == 0 || room == 0) {
    return Fail(g, kErrnoInvalid);
  }
  if (source == 0) {
    *At<u16_be>(destination) = 0;
    return Fail(g, kErrnoInvalid);
  }
  uint32_t to = destination;
  for (;;) {
    const uint16_t c = *At<u16_be>(source);
    source += 2;
    *At<u16_be>(to) = c;
    to += 2;
    if (c == 0 || --room == 0) {
      break;
    }
  }
  if (room == 0) {
    *At<u16_be>(destination) = 0;
    return Fail(g, kErrnoRange);
  }
  return 0;
}

uint32_t FindLastChar(uint32_t text, int32_t c) {
  if (c == 0) {
    while (Byte(text) != 0) {
      text++;
    }
    return text;
  }
  uint32_t found = 0;
  for (uint32_t at = text;; at++) {
    const int32_t b = Byte(at);
    if (b == c) {
      found = at;
    } else if (b == 0) {
      return found;
    }
  }
}

uint32_t FindString(uint32_t text, uint32_t pattern) {
  if (Byte(pattern) == 0) {
    return text;
  }
  for (uint32_t start = text; int8_t(Byte(start)) != 0; start++) {
    uint32_t p = pattern, t = start;
    while (int8_t(Byte(t)) != 0 && int8_t(Byte(p)) != 0 && int8_t(Byte(t)) == int8_t(Byte(p))) {
      t++;
      p++;
    }
    if (Byte(p) == 0) {
      return start;
    }
  }
  return 0;
}

int32_t CompareNoCase(uint32_t a, uint32_t b) {
  for (;;) {
    const int32_t x = Byte(a++), y = Byte(b++);
    int32_t difference = x - y;
    if (y == 0) {
      return difference;
    }
    if (difference != 0) {
      difference = LowerAscii(x) - LowerAscii(y);
      if (difference != 0) {
        return difference;
      }
    }
  }
}

int32_t CompareCounted(uint32_t a, uint32_t b, uint32_t count) {
  if (int32_t(count) <= 0) {
    return 0;
  }
  for (;;) {
    const int32_t x = Byte(a++), y = Byte(b++);
    const int32_t difference = x - y;
    if (--count == 0 || x == 0 || difference != 0) {
      return difference;
    }
  }
}

uint32_t BinarySearch(Guest& g, uint32_t key, uint32_t base, uint32_t count, uint32_t width,
                      uint32_t compare) {
  uint32_t low = base, high = base + (count - 1) * width;
  if ((base == 0 && count != 0) || width == 0 || compare == 0) {
    Fail(g, kErrnoInvalid);
    return 0;
  }
  if (low > high) {
    return 0;
  }
  uint32_t n = count;
  while (n >> 1 != 0) {
    const uint32_t half = n >> 1;
    const bool odd = (n & 1) != 0;
    const uint32_t middle = low + (odd ? half : half - 1) * width;
    const int32_t result = int32_t(g.CallAddress(compare, key, middle));
    if (result == 0) {
      return middle;
    }
    if (result < 0) {
      high = middle - width;
      n = odd ? half : half - 1;
    } else {
      low = middle + width;
      n = half;
    }
    if (low > high) {
      return 0;
    }
  }
  if (n == 0) {
    return 0;
  }
  return int32_t(g.CallAddress(compare, key, low)) == 0 ? low : 0;
}

int32_t ScanString(Guest& g, uint32_t scanner, uint32_t text, uint32_t count, uint32_t format,
                   uint32_t locale, uint32_t arguments) {
  if (text == 0 || format == 0) {
    Fail(g, kErrnoInvalid);
    return -1;
  }
  guest::StackFrame frame(g.ctx, 128);
  Stream* stream = At<Stream>(frame.Local(80));
  stream->ptr = text;
  stream->base = text;
  stream->flags = kStreamString | kStreamOwnBuffer | kStreamRead;
  stream->count = int32_t(count > uint32_t(INT_MAX) ? uint32_t(INT_MAX) : count);
  if (scanner == kScanCore) {
    return ScanFormat(g, stream, format, arguments);
  }
  return int32_t(g.CallAddress(scanner, stream, format, locale, arguments));
}

}  // namespace game::crt

// The overrides

#define SBX_CRT_STRINGS_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();               \
  Guest g(ctx, base);

using game::crt::Guest;
using guest::At;
namespace crt = game::crt;

// memset
extern "C" GUEST_FUNC(sub_8258C950) {
  SBX_CRT_STRINGS_FALLBACK(sub_8258C950)
  ctx.r3.u64 = crt::FillMemory(ctx.r3.u32, uint8_t(ctx.r4.u32), ctx.r5.u32);
}

// memcpy_s
extern "C" GUEST_FUNC(sub_8258C9F0) {
  SBX_CRT_STRINGS_FALLBACK(sub_8258C9F0)
  ctx.r3.s64 = crt::CopyMemoryChecked(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// memmove_s
extern "C" GUEST_FUNC(sub_8258CAC8) {
  SBX_CRT_STRINGS_FALLBACK(sub_8258CAC8)
  ctx.r3.s64 = crt::MoveMemoryChecked(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// memmove
extern "C" GUEST_FUNC(sub_82590230) {
  SBX_CRT_STRINGS_FALLBACK(sub_82590230)
  ctx.r3.u64 = crt::MoveMemory(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// memcpy (the second, unwrapped one)
extern "C" GUEST_FUNC(sub_8258CFB0) {
  SBX_CRT_STRINGS_FALLBACK(sub_8258CFB0)
  ctx.r3.u64 = crt::CopyForward(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// wcscpy
extern "C" GUEST_FUNC(sub_8258D6B0) {
  SBX_CRT_STRINGS_FALLBACK(sub_8258D6B0)
  ctx.r3.u64 = crt::CopyWideString(ctx.r3.u32, ctx.r4.u32);
}

// strncpy
extern "C" GUEST_FUNC(sub_8258D6D0) {
  SBX_CRT_STRINGS_FALLBACK(sub_8258D6D0)
  ctx.r3.u64 = crt::CopyStringCounted(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// toupper for ASCII
extern "C" GUEST_FUNC(sub_8258DEA0) {
  SBX_CRT_STRINGS_FALLBACK(sub_8258DEA0)
  if (ctx.r3.u32 - 'a' <= 25u) {
    ctx.r3.u64 -= 32;
  }
}

// tolower for ASCII
extern "C" GUEST_FUNC(sub_8258DEB8) {
  SBX_CRT_STRINGS_FALLBACK(sub_8258DEB8)
  if (ctx.r3.u32 - 'A' <= 25u) {
    ctx.r3.u64 += 32;
  }
}

// strrchr
extern "C" GUEST_FUNC(sub_8258DED0) {
  SBX_CRT_STRINGS_FALLBACK(sub_8258DED0)
  ctx.r3.u64 = crt::FindLastChar(ctx.r3.u32, ctx.r4.s32);
}

// strstr
extern "C" GUEST_FUNC(sub_8258F248) {
  SBX_CRT_STRINGS_FALLBACK(sub_8258F248)
  ctx.r3.u64 = crt::FindString(ctx.r3.u32, ctx.r4.u32);
}

// strcpy_s
extern "C" GUEST_FUNC(sub_8258F7D0) {
  SBX_CRT_STRINGS_FALLBACK(sub_8258F7D0)
  ctx.r3.s64 = crt::CopyStringChecked(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// wcscpy_s
extern "C" GUEST_FUNC(sub_8258F8B8) {
  SBX_CRT_STRINGS_FALLBACK(sub_8258F8B8)
  ctx.r3.s64 = crt::CopyWideStringChecked(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// _snscanf's body: a string stream for the scanner at r3.
extern "C" GUEST_FUNC(sub_8258F9A0) {
  SBX_CRT_STRINGS_FALLBACK(sub_8258F9A0)
  ctx.r3.s64 = crt::ScanString(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
                               ctx.r8.u32);
}

// _snscanf(text, count, format, ...): the first five arguments stored to the caller's home
// slots, as the original does, so the va_list runs on into the stack arguments.
int32_t crt::ScanText(Guest& g, uint32_t text, uint32_t count, uint32_t format,
                      const uint64_t (&arguments)[5]) {
  guest::be<uint64_t>* home = At<guest::be<uint64_t>>(g.ctx.r1.u32 + 40);
  for (int i = 0; i < 5; i++) {
    home[i] = arguments[i];
  }
  return ScanString(g, kScanCore, text, count, format, 0, g.ctx.r1.u32 + 40);
}
extern "C" GUEST_FUNC(sub_8258FA50) {
  SBX_CRT_STRINGS_FALLBACK(sub_8258FA50)
  ctx.r3.s64 = crt::ScanText(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32,
                             {ctx.r6.u64, ctx.r7.u64, ctx.r8.u64, ctx.r9.u64, ctx.r10.u64});
}

// _stricmp
extern "C" GUEST_FUNC(sub_8258FAF0) {
  SBX_CRT_STRINGS_FALLBACK(sub_8258FAF0)
  ctx.r3.s64 = crt::CompareNoCase(ctx.r3.u32, ctx.r4.u32);
}

// strncmp
extern "C" GUEST_FUNC(sub_82590930) {
  SBX_CRT_STRINGS_FALLBACK(sub_82590930)
  ctx.r3.s64 = crt::CompareCounted(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// bsearch
extern "C" GUEST_FUNC(sub_825923E8) {
  SBX_CRT_STRINGS_FALLBACK(sub_825923E8)
  ctx.r3.u64 = crt::BinarySearch(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
}

// __chkstk: touches each 4 KB page of the frame (r12 bytes) below the stack pointer, as the
// original reads them; r11 and r0 left as it leaves them.
extern "C" GUEST_FUNC(sub_8258F2D4) {
  SBX_CRT_STRINGS_FALLBACK(sub_8258F2D4)
  ctx.r11.s64 = -ctx.r12.s64;
  const int32_t pages = int32_t(ctx.r11.u32 + 4095) >> 12;
  ctx.r0.s64 = pages;
  if (pages <= 0) {
    return;
  }
  uint32_t at = ctx.r1.u32;
  for (int32_t i = 0; i < pages; i++) {
    at -= 4096;
    ctx.r0.u64 = *At<guest::u32_be>(at);
  }
  ctx.r11.u64 = at;
}
