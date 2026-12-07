// The C++ library's narrow string (game/std_types.h, String): storage,
// assign, append, constructors, and the game's find and replace-all.
// operator new/delete, memcpy_s, erase, append from a string, replace, the
// wildcard search and the length/range errors stay recompiled.

#include "base/settings.h"
#include "game/std_types.h"

#include <algorithm>
#include <cstring>

SBX_SETTING_BOOL(native_std_string, true, "Overrides", "Runtime", "std::string.");

namespace {

using game::String;
using guest::AddressOf;
using guest::At;
using guest::u32_be;
using guest::Guest;

constexpr uint32_t kToEnd = 0xFFFFFFFF;  // npos

bool On() { return SBX_GET(native_std_string); }

void OperatorDelete(Guest& g, void* block) { g.Call(sub_8258C868, block); }
void MemcpyS(Guest& g, char* to, uint32_t room, const char* from, uint32_t count) {
  g.Call(sub_8258C9F0, to, room, from, count);
}
void ThrowLengthError(Guest& g) { sub_8258C1A0(g.ctx, g.base); }
void ThrowRangeError(Guest& g) { sub_8258C2D8(g.ctx, g.base); }
void EraseText(Guest& g, String* string, uint32_t at, int32_t count) {
  g.Call(sub_82091460, string, at, count);
}

// Called through their overrides so the flag and any hook still apply.
char* Allocate(Guest& g, uint32_t bytes) { return At<char>(g.Call(sub_82091378, bytes, 0u)); }
void Tidy(Guest& g, String* string, bool built, uint32_t keep) {
  g.Call(sub_820913F0, string, built, keep);
}
void Reallocate(Guest& g, String* string, uint32_t capacity, uint32_t keep) {
  g.Call(sub_82091520, string, capacity, keep);
}
bool Grow(Guest& g, String* string, uint32_t length, bool trim = false) {
  return (g.Call(sub_82091608, string, length, trim) & 0xFF) != 0;
}
void Assign(Guest& g, String* string, String* other, uint32_t at, uint32_t count) {
  g.Call(sub_820917E8, string, other, at, count);
}
void Assign(Guest& g, String* string, const char* text, uint32_t count) {
  g.Call(sub_820918D0, string, text, count);
}

}  // namespace

// string::_Tidy
extern "C" REX_FUNC(sub_820913F0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820913F0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  String* string = At<String>(ctx.r3.u32);
  const bool built = (ctx.r4.u32 & 0xFF) != 0;
  const uint32_t keep = ctx.r5.u32;
  if (built && string->HasBlock()) {
    char* block = string->block;
    if (keep != 0) {
      MemcpyS(g, string->in_place, String::kInPlaceBytes, block, keep);
    }
    OperatorDelete(g, block);
  }
  string->capacity = String::kInPlaceBytes - 1;
  string->SetLength(keep);
}

// allocator<char>::allocate
extern "C" REX_FUNC(sub_82091378) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_82091378(ctx, base);
    return;
  }
  sub_8258C000(ctx, base);
}

// string::_Copy
extern "C" REX_FUNC(sub_82091520) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_82091520(ctx, base);
    return;
  }
  Guest g(ctx, base);
  String* string = At<String>(ctx.r3.u32);
  const uint32_t wanted = ctx.r4.u32, keep = ctx.r5.u32;
  uint32_t capacity = wanted | 15;
  if (capacity > String::kMaxLength) {
    capacity = wanted;
  } else {
    const uint32_t old = string->capacity;
    if (capacity / 3 < old / 2 && old <= String::kMaxLength - old / 2) {
      capacity = old + old / 2;
    }
  }
  char* block = Allocate(g, capacity + 1);
  if (keep != 0) {
    MemcpyS(g, block, capacity + 1, string->Text(), keep);
  }
  Tidy(g, string, true, 0);
  string->capacity = capacity;
  string->block = block;
  string->SetLength(keep);
}

// string::_Grow
extern "C" REX_FUNC(sub_82091608) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_82091608(ctx, base);
    return;
  }
  Guest g(ctx, base);
  String* string = At<String>(ctx.r3.u32);
  const uint32_t wanted = ctx.r4.u32;
  const bool trim = (ctx.r5.u32 & 0xFF) != 0;
  if (wanted > String::kMaxLength) {
    ThrowLengthError(g);
  }
  if (string->capacity < wanted) {
    Reallocate(g, string, wanted, string->length);
  } else if (trim && wanted < String::kInPlaceBytes) {
    Tidy(g, string, true, std::min<uint32_t>(wanted, string->length));
  } else if (wanted == 0) {
    string->SetLength(0);
  }
  ctx.r3.u64 = wanted != 0;
}

// string::assign(const string&, pos, count)
extern "C" REX_FUNC(sub_820917E8) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820917E8(ctx, base);
    return;
  }
  Guest g(ctx, base);
  String* string = At<String>(ctx.r3.u32);
  String* other = At<String>(ctx.r4.u32);
  const uint32_t at = ctx.r5.u32, asked = ctx.r6.u32;
  if (other->length < at) {
    ThrowRangeError(g);
  }
  const uint32_t count = std::min<uint32_t>(asked, other->length - at);
  if (string == other) {
    // A part of itself: drop the tail, then the head.
    EraseText(g, string, at + count, -1);
    g.Call(sub_82091460, string, 0u, at);
  } else if (Grow(g, string, count)) {
    MemcpyS(g, string->Text(), string->capacity, other->Text() + at, count);
    string->SetLength(count);
  }
  ctx.r3.u64 = AddressOf(string);
}

// string::assign(const char*, count)
extern "C" REX_FUNC(sub_820918D0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820918D0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  String* string = At<String>(ctx.r3.u32);
  const char* text = At<char>(ctx.r4.u32);
  const uint32_t count = ctx.r5.u32;
  if (string->Contains(text)) {
    Assign(g, string, string, uint32_t(text - string->Text()), count);
    return;
  }
  if (Grow(g, string, count)) {
    MemcpyS(g, string->Text(), string->capacity, text, count);
    string->SetLength(count);
  }
  ctx.r3.u64 = AddressOf(string);
}

// string::append(const char*, count)
extern "C" REX_FUNC(sub_820A6F18) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820A6F18(ctx, base);
    return;
  }
  Guest g(ctx, base);
  String* string = At<String>(ctx.r3.u32);
  const char* text = At<char>(ctx.r4.u32);
  const uint32_t count = ctx.r5.u32;
  if (string->Contains(text)) {
    // append(const string&, pos, count)
    g.Call(sub_820A6E18, string, string, uint32_t(text - string->Text()), count);
    return;
  }
  const uint32_t old_length = string->length;
  if (kToEnd - old_length <= count) {
    ThrowLengthError(g);
  }
  if (count != 0 && Grow(g, string, old_length + count)) {
    MemcpyS(g, string->Text() + old_length, string->capacity - old_length, text, count);
    string->SetLength(old_length + count);
  }
  ctx.r3.u64 = AddressOf(string);
}

// string::string()
extern "C" REX_FUNC(sub_82578268) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_82578268(ctx, base);
    return;
  }
  Guest g(ctx, base);
  String* string = At<String>(ctx.r3.u32);
  Tidy(g, string, false, 0);
  ctx.r3.u64 = AddressOf(string);
}

// string::string(const char*)
extern "C" REX_FUNC(sub_82091AD8) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_82091AD8(ctx, base);
    return;
  }
  Guest g(ctx, base);
  String* string = At<String>(ctx.r3.u32);
  const char* text = At<char>(ctx.r4.u32);
  Tidy(g, string, false, 0);
  Assign(g, string, text, uint32_t(std::strlen(text)));
  ctx.r3.u64 = AddressOf(string);
}

// string::string(const char*, const allocator&)
extern "C" REX_FUNC(sub_82578A50) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_82578A50(ctx, base);
    return;
  }
  const uint32_t string = ctx.r3.u32;
  sub_82091AD8(ctx, base);
  ctx.r3.u64 = string;
}

// string::string(const string&, pos, count)
extern "C" REX_FUNC(sub_825788C0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_825788C0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  String* string = At<String>(ctx.r3.u32);
  String* other = At<String>(ctx.r4.u32);
  const uint32_t at = ctx.r5.u32, count = ctx.r6.u32;
  Tidy(g, string, false, 0);
  Assign(g, string, other, at, count);
  ctx.r3.u64 = AddressOf(string);
}

// String::Find: r5 (may be 0) and r6 get the match's position and length,
// r7 is where to start. The position counts from the start of the text.
extern "C" REX_FUNC(sub_825781F0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_825781F0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  String* string = At<String>(ctx.r3.u32);
  const uint32_t start = ctx.r7.u32;
  if (string->length == 0) {
    ctx.r3.u64 = 0;
    return;
  }
  // The search takes r4 to r6 as they came.
  ctx.r3.u64 = AddressOf(string->Text() + start);
  sub_82577FC0(ctx, base);
  if (ctx.r3.u32 == 0) {
    return;
  }
  // The search leaves the position's address in r5; callers rely on it.
  if (u32_be* position = At<u32_be>(ctx.r5.u32)) {
    *position += start;
  }
}

// String::ReplaceAll: r6 is the most matches to replace, 0 for all.
extern "C" REX_FUNC(sub_82578908) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_82578908(ctx, base);
    return;
  }
  Guest g(ctx, base);
  String* string = At<String>(ctx.r3.u32);
  const char* pattern = At<char>(ctx.r4.u32);
  const char* replacement = At<char>(ctx.r5.u32);
  uint32_t matches_left = ctx.r6.u32;
  const bool all = matches_left == 0;
  const uint32_t replacement_length = uint32_t(std::strlen(replacement));

  guest::StackFrame frame(ctx, 144);
  u32_be* position = At<u32_be>(frame.Local(80));
  u32_be* length = At<u32_be>(frame.Local(84));
  *position = 0;
  *length = 0;

  uint32_t start = 0;
  // String::Find, then string::replace(pos, count, text, text length).
  while (g.Call(sub_825781F0, string, pattern, position, length, start) != 0) {
    const uint32_t at = *position;
    g.Call(sub_82578698, string, at, *length, replacement, replacement_length);
    start = at + replacement_length;
    *position = start;
    if (!all && --matches_left == 0) {
      break;
    }
  }
  ctx.r3.u64 = AddressOf(string->Text());
}
