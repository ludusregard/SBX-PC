// The kernel's printf engine (sprintf, _vsnprintf, vswprintf, DbgPrint), with
// the answers the game was tested against, quirks included (a %n leaves the
// next character read as a conversion type; an unknown type prints only its
// padding).

#pragma once

#include "guest.h"

#include <cstdint>
#include <string>

namespace guest::kernel::format {

// Where the values for the conversions come from.
class Arguments {
 public:
  // A va_list: 8 bytes each from `address`.
  static Arguments List(uint32_t address);
  // Values from native code: `count` of them at `values` (0 past the end),
  // kept alive by the caller.
  static Arguments Values(const uint64_t* values, uint32_t count);

  uint64_t Next64();
  uint32_t Next32() { return uint32_t(Next64()); }

 private:
  bool from_values_ = false;
  const uint64_t* values_ = nullptr;
  uint32_t value_count_ = 0;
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
