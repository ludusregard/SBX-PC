// The kernel's printf engine (sprintf, _vsnprintf, vswprintf, DbgPrint) for
// --sbx_kernel_helpers, giving what ReXGlue's kernel gives: the game was
// tested against those answers, quirks included (a %n leaves the next
// character read as a conversion type; an unknown type prints only its
// padding).

#pragma once

#include "guest.h"

#include <cstdint>
#include <string>

namespace guest::kernel::format {

// Where the values for the conversions come from.
class Arguments {
 public:
  // A variadic call's: the registers from `first` (0 is r3), then the
  // caller's stack, 8 bytes each from r1 + 0x54.
  static Arguments Variadic(const PPCContext& ctx, uint32_t first);
  // A va_list: 8 bytes each from `address`.
  static Arguments List(uint32_t address);

  uint64_t Next64();
  uint32_t Next32() { return uint32_t(Next64()); }

 private:
  const PPCContext* ctx_ = nullptr;
  uint32_t list_ = 0;
  uint32_t index_ = 0;
};

// Formats the 8-bit text at `format` into `out`: the characters written, or
// -1 when a character doesn't fit in 8 bits (out then holds what came
// before) or the format ends inside a conversion.
int32_t Format(uint32_t format, Arguments& arguments, std::string& out);
// The same for 16-bit text (big-endian in guest memory; `out` in host order).
int32_t FormatWide(uint32_t format, Arguments& arguments, std::u16string& out);

}  // namespace guest::kernel::format
