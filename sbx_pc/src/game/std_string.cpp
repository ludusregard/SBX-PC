// The C++ library's narrow string (game/std_types.h, String): storage,
// assign, append, constructors, and the game's find and replace-all.
// operator new/delete, memcpy_s, memmove_s and the length/range errors stay
// recompiled.

#include "base/settings.h"
#include "game/c_runtime.h"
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
void MemmoveS(Guest& g, char* to, uint32_t room, const char* from, uint32_t count) {
  g.Call(sub_8258CAC8, to, room, from, count);
}
void ThrowRangeError(Guest& g) { sub_8258C2D8(g.ctx, g.base); }

// string::erase: `count` bytes from `at`, clipped to the end. Past the end throws
// out_of_range.
String* StringErase(Guest& g, String* string, uint32_t at, uint32_t count) {
  if (string->length < at) {
    ThrowRangeError(g);
  }
  const uint32_t after = string->length - at;
  if (after < count) {
    count = after;
  }
  if (count != 0) {
    char* text = string->Text();
    g.Call(sub_8258CAC8, text + at, string->capacity - at, text + at + count,
           after - count);  // memmove_s
    string->SetLength(string->length - count);
  }
  return string;
}

void EraseText(Guest& g, String* string, uint32_t at, int32_t count) {
  StringErase(g, string, at, uint32_t(count));
}

// Called through their overrides so the flag and any hook still apply.
char* Allocate(Guest& g, uint32_t bytes) { return At<char>(g.Call(sub_82091378, bytes, 0u)); }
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

// string::append(other, at, count): `count` bytes of `other` from `at`, clipped to its
// end. `other` may be the string itself: its text is found after the growth.
String* StringAppendFrom(Guest& g, String* string, String* other, uint32_t at,
                         uint32_t count) {
  if (other->length < at) {
    ThrowRangeError(g);
  }
  const uint32_t after = other->length - at;
  if (after < count) {
    count = after;
  }
  const uint32_t length = string->length;
  if (kToEnd - length <= count || length + count < length) {
    ThrowLengthError(g);
  }
  if (count != 0) {
    const uint32_t new_length = string->length + count;
    if (Grow(g, string, new_length)) {
      const char* from = other->Text() + at;
      MemcpyS(g, string->Text() + string->length, string->capacity - string->length, from,
              count);
      string->SetLength(new_length);
    }
  }
  return string;
}

// string::replace(at, count, other, other_at, other_count): `count` bytes
// from `at` (clipped to the end) become `other_count` bytes of `other` from
// `other_at` (clipped to its end). `other` may be the string itself: the
// overlapping cases move the text in the order that keeps the source intact.
String* StringReplaceFrom(Guest& g, String* string, uint32_t at, uint32_t count, String* other,
                          uint32_t other_at, uint32_t other_count) {
  if (string->length < at || other->length < other_at) {
    ThrowRangeError(g);
  }
  const uint32_t length = string->length;
  if (length - at < count) {
    count = length - at;
  }
  if (other->length - other_at < other_count) {
    other_count = other->length - other_at;
  }
  if (!(~other_count > length - count)) {
    ThrowLengthError(g);
  }
  const uint32_t old_length = string->length;
  const uint32_t tail = old_length - at - count;  // The bytes after the replaced ones.
  const uint32_t new_length = old_length - count + other_count;
  if (old_length < new_length) {
    Grow(g, string, new_length);
  }
  // Where the tail goes and where it is; the room is to the capacity.
  auto move_tail = [&] {
    char* text = string->Text();
    MemmoveS(g, text + at + other_count, string->capacity - at - other_count, text + at + count, tail);
  };
  if (string != other) {
    move_tail();
    char* text = string->Text();
    MemcpyS(g, text + at, string->capacity - at, other->Text() + other_at, other_count);
  } else if (other_count <= count) {
    // Shrinking in place: the replacement first, then the tail.
    char* text = string->Text();
    MemmoveS(g, text + at, string->capacity - at, text + other_at, other_count);
    move_tail();
  } else if (other_at <= at) {
    // Growing, the replacement before the hole: the tail first.
    move_tail();
    char* text = string->Text();
    MemmoveS(g, text + at, string->capacity - at, text + other_at, other_count);
  } else if (at + count <= other_at) {
    // Growing, the replacement after the hole: it moved with the tail.
    move_tail();
    char* text = string->Text();
    MemmoveS(g, text + at, string->capacity - at, text + other_at + other_count - count, other_count);
  } else {
    // Growing, the replacement starting inside the hole: its front part
    // first, then the tail, then the rest from where it moved to.
    char* text = string->Text();
    MemmoveS(g, text + at, string->capacity - at, text + other_at, count);
    move_tail();
    text = string->Text();
    MemmoveS(g, text + at + count, string->capacity - at - count, text + other_at + other_count,
             other_count - count);
  }
  string->SetLength(new_length);
  return string;
}

// string::replace(at, count, text, text_count). Text inside the string
// itself goes through the string version.
String* StringReplace(Guest& g, String* string, uint32_t at, uint32_t count, const char* text,
                      uint32_t text_count) {
  if (string->Contains(text)) {
    return StringReplaceFrom(g, string, at, count, string, uint32_t(text - string->Text()), text_count);
  }
  if (string->length < at) {
    ThrowRangeError(g);
  }
  const uint32_t length = string->length;
  if (length - at < count) {
    count = length - at;
  }
  if (!(~text_count > length - count)) {
    ThrowLengthError(g);
  }
  const uint32_t tail = string->length - at - count;
  auto move_tail = [&] {
    char* own = string->Text();
    MemmoveS(g, own + at + text_count, string->capacity - at - text_count, own + at + count, tail);
  };
  // Shrinking: the tail moves before the string's size changes.
  if (text_count < count) {
    move_tail();
  }
  if (text_count == 0 && count == 0) {
    return string;
  }
  const uint32_t new_length = text_count - count + string->length;
  if (Grow(g, string, new_length)) {
    if (count < text_count) {
      move_tail();
    }
    char* own = string->Text();
    MemcpyS(g, own + at, string->capacity - at, text, text_count);
    string->SetLength(new_length);
  }
  return string;
}

}  // namespace

namespace game {

// string::_Tidy: back to in-place text, keeping `keep` bytes; `built` frees the block.
void StringTidy(Guest& g, String* string, bool built, uint32_t keep) {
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

}  // namespace game

// string::_Tidy
extern "C" REX_FUNC(sub_820913F0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820913F0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  game::StringTidy(g, At<String>(ctx.r3.u32), (ctx.r4.u32 & 0xFF) != 0, ctx.r5.u32);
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
  game::StringTidy(g, string, true, 0);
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
    game::StringTidy(g, string, true, std::min<uint32_t>(wanted, string->length));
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
    StringErase(g, string, 0, at);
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
    ctx.r3.u64 = AddressOf(StringAppendFrom(g, string, string, uint32_t(text - string->Text()), count));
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
  game::StringTidy(g, string, false, 0);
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
  game::StringTidy(g, string, false, 0);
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
  game::StringTidy(g, string, false, 0);
  Assign(g, string, other, at, count);
  ctx.r3.u64 = AddressOf(string);
}

namespace {

// The wildcard search's special pattern bytes.
constexpr int8_t kAtStart = 2;  // Matches only at the text's start.
constexpr int8_t kAtEnd = 3;    // Matches only at the text's end.
constexpr int8_t kAnyRun = '*';
constexpr int8_t kAnyOne = '?';

// By guest address (address 0 is read as memory, as the original reads it).
uint8_t ByteAt(uint32_t address) { return *guest::Host(address); }

// The game's wildcard search (String::Find's matcher) over guest text: '?'
// matches one character, '*' a run (a '?' or '*' straight after it folds into
// it), kAtStart and kAtEnd anchor the match. Each start in the text is tried
// in turn. A '*' takes characters until the one after the current matches
// the pattern's next byte. Returns the match's address, 0 for none; position
// and length (either may be null) get its offset from the text and its
// length. Running off the text with a '?' or a plain character stops the
// whole search.
uint32_t WildcardSearch(uint32_t text, uint32_t pattern, u32_be* position, u32_be* length) {
  if (text == 0) {
    return 0;
  }
  const int8_t first = int8_t(ByteAt(pattern));
  uint32_t start = text;
  for (;;) {
    if (first == kAtStart && start != text) {
      return 0;
    }
    uint32_t at = start;
    uint32_t p = pattern;
    uint32_t match_first = 0;  // The first and last characters matched.
    uint32_t match_last = 0;
    do {
      const int8_t c = int8_t(ByteAt(p));
      if (c == 0) {
        break;
      }
      if (c == kAtStart) {
        p++;
        continue;
      }
      if (c == kAtEnd) {
        if (ByteAt(at) != 0) {
          start = 0;  // Not at the end: no match anywhere.
          match_first = 0;
          match_last = 0;
        }
        break;
      }
      if (c == kAnyRun) {
        uint32_t folded = 0;
        while (int8_t(ByteAt(p + 1 + folded)) == kAnyOne ||
               int8_t(ByteAt(p + 1 + folded)) == kAnyRun) {
          folded++;
        }
        const uint32_t next = p + folded + 1;
        if (ByteAt(at) == 0) {
          // The text ran out under the run: a match if nothing but an end
          // anchor follows it, else no match anywhere.
          const int8_t after = int8_t(ByteAt(next));
          if (after != 0 && after != kAtEnd) {
            start = 0;
            match_first = 0;
            match_last = 0;
          }
          break;
        }
        if (ByteAt(next) == ByteAt(at + 1)) {
          match_last = at;
          at++;
          p = next;
        } else {
          if (match_first == 0) {
            match_first = at;
          }
          match_last = at;
          at++;
        }
        continue;
      }
      const uint8_t character = ByteAt(at);
      if (character == 0) {
        return 0;
      }
      if (c != kAnyOne && c != int8_t(character)) {
        match_first = 0;
        match_last = 0;
        break;
      }
      if (match_first == 0) {
        match_first = at;
      }
      match_last = at;
      p++;
      at++;
    } while (p != 0);
    if (match_first != 0 && match_last != 0) {
      if (position != nullptr) {
        *position = match_first - text;
      }
      if (length != nullptr) {
        *length = match_last - match_first + 1;
      }
      return match_first;
    }
    if (start == 0) {
      return 0;
    }
    start++;
    if (start == 0) {
      return 0;
    }
  }
}

// String::Find: the wildcard search from `start`; the position counts from the
// start of the text.
uint32_t StringFind(String* string, uint32_t pattern, u32_be* position, u32_be* length,
                    uint32_t start) {
  if (string->length == 0) {
    return 0;
  }
  const uint32_t found =
      WildcardSearch(AddressOf(string->Text()) + start, pattern, position, length);
  if (found != 0 && position != nullptr) {
    *position += start;
  }
  return found;
}

}  // namespace

// String::WildcardSearch: r3 the text, r4 the pattern, r5 (may be 0) and r6
// (may be 0) get the match's position and length.
extern "C" REX_FUNC(sub_82577FC0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_82577FC0(ctx, base);
    return;
  }
  [[maybe_unused]] Guest g(ctx, base);
  ctx.r3.u64 = WildcardSearch(ctx.r3.u32, ctx.r4.u32, At<u32_be>(ctx.r5.u32), At<u32_be>(ctx.r6.u32));
}

// String::Find: r4 the pattern, r5 (may be 0) and r6 get the match's position
// and length, r7 is where to start.
extern "C" REX_FUNC(sub_825781F0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_825781F0(ctx, base);
    return;
  }
  [[maybe_unused]] Guest g(ctx, base);
  ctx.r3.u64 = StringFind(At<String>(ctx.r3.u32), ctx.r4.u32, At<u32_be>(ctx.r5.u32),
                          At<u32_be>(ctx.r6.u32), ctx.r7.u32);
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

  u32_be position = 0;
  u32_be length = 0;

  uint32_t start = 0;
  // String::Find, then string::replace(pos, count, text, text length).
  while (StringFind(string, AddressOf(pattern), &position, &length, start) != 0) {
    const uint32_t at = position;
    StringReplace(g, string, at, length, replacement, replacement_length);
    start = at + replacement_length;
    position = start;
    if (!all && --matches_left == 0) {
      break;
    }
  }
  ctx.r3.u64 = AddressOf(string->Text());
}

// string::erase(at, count) and string::append(other, at, count). Return r3.
extern "C" REX_FUNC(sub_82091460) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_82091460(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = AddressOf(StringErase(g, At<String>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32));
}

extern "C" REX_FUNC(sub_820A6E18) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820A6E18(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = AddressOf(StringAppendFrom(g, At<String>(ctx.r3.u32), At<String>(ctx.r4.u32),
                                          ctx.r5.u32, ctx.r6.u32));
}

// String::compare(pos, n, text, count): r3 the string, r4 pos, r5 n, r6 the
// text, r7 its count. A pos past the end raises the range error first (the
// original's call) and goes on.
namespace {
int64_t StringCompare(Guest& g, String* string, uint32_t pos, uint32_t n, uint32_t text,
                      uint32_t count) {
  guest::StackFrame frame(g.ctx, 128);  // The original's.
  if (string->length < pos) {
    ThrowRangeError(g);
  }
  const uint32_t left = uint32_t(string->length) - pos;
  if (left < n) {
    n = left;
  }
  const uint32_t length = n < count ? n : count;
  const uint8_t* a = reinterpret_cast<const uint8_t*>(string->Text()) + pos;
  const uint8_t* b = At<uint8_t>(text);
  int64_t difference = 0;
  for (uint32_t i = 0; i < length; i++) {
    difference = int64_t(a[i]) - int64_t(b[i]);
    if (difference != 0) {
      return difference;
    }
  }
  if (n < count) {
    return -1;
  }
  return count != n ? 1 : 0;
}
}  // namespace

extern "C" REX_FUNC(sub_820A6CE0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820A6CE0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = uint64_t(StringCompare(g, At<String>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                      ctx.r7.u32));
}

// --- The C++ library's exceptions ---

namespace {

// std::exception (vtable 0x82000CD0; 0x82000CDC for one that raises itself),
// logic_error with its message as a string (0x82000CE8), and the length and
// range errors over it (0x82000CF4). Slot 0 the deleting destructor, 1
// what(), 2 _Doraise.
struct Exception {
  static constexpr uint32_t kVtable = 0x82000CD0;
  static constexpr uint32_t kDoRaiseSlot = 2;

  u32_be vtable;
  u32_be what;  // "unknown exception" for logic_error.
};
GUEST_SIZE(Exception, 8);

struct LogicError {
  static constexpr uint32_t kVtable = 0x82000CE8;
  static constexpr uint32_t kRangeErrorVtable = 0x82000CF4;
  static constexpr uint32_t kUnknownMessage = 0x82000D04;  // "unknown exception"

  Exception base;
  String message;
};
GUEST_SIZE(LogicError, 36);
GUEST_OFFSET(LogicError, message, 8);

constexpr uint32_t kRaiseHandler = 0x82973468;  // std::_Raise_handler, 0 for none.

void Throw(Guest& g) { sub_8258C158(g.ctx, g.base); }  // _CxxThrowException of r3

// string::~string (sub_820915F8): its block freed.
void DestroyString(Guest& g, String* string) {
  guest::StackFrame frame(g.ctx, 112);  // _Tidy's, so the free's sits as it did.
  game::StringTidy(g, string, true, 0);
}

// string::string(const string&) (sub_820919D8)
String* CopyString(Guest& g, String* string, String* other) {
  guest::StackFrame frame(g.ctx, 112);
  game::StringTidy(g, string, false, 0);
  Assign(g, string, other, 0, kToEnd);
  return string;
}

// logic_error::logic_error(const string&) (sub_82091A30)
void ConstructLogicError(Guest& g, LogicError* error, String* message) {
  guest::StackFrame frame(g.ctx, 96);
  error->base.what = LogicError::kUnknownMessage;
  error->base.vtable = LogicError::kVtable;
  CopyString(g, &error->message, message);
}

// logic_error::~logic_error (sub_820916C0)
void DestroyLogicError(Guest& g, LogicError* error) {
  guest::StackFrame frame(g.ctx, 96);
  error->base.vtable = LogicError::kVtable;
  DestroyString(g, &error->message);
  error->base.vtable = Exception::kVtable;
}

uint32_t DeleteIfFlagged(Guest& g, void* object, uint32_t flags) {
  if ((flags & 1) != 0) {
    OperatorDelete(g, object);
  }
  return AddressOf(object);
}

// exception::_Raise (sub_820912C8): the raise handler if one is set, then
// _Doraise (slot 2), then thrown.
void RaiseException(Guest& g, Exception* exception) {
  guest::StackFrame frame(g.ctx, 96);
  const uint32_t handler = *At<u32_be>(kRaiseHandler);
  if (handler != 0) {
    g.CallAddress(handler, exception);
  }
  g.CallVirtual(exception, Exception::kDoRaiseSlot);
  g.Call(sub_8258C158, exception);  // _CxxThrowException
}

}  // namespace

#define SBX_STD_STRING_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                \
  if (!On()) {                        \
    __imp__##name(ctx, base);         \
    return;                           \
  }                                   \
  Guest g(ctx, base);

// exception::~exception
extern "C" REX_FUNC(sub_820912B8) {
  SBX_STD_STRING_FALLBACK(sub_820912B8)
  At<Exception>(ctx.r3.u32)->vtable = Exception::kVtable;
}

// exception::_Raise: r3 the exception.
extern "C" REX_FUNC(sub_820912C8) {
  SBX_STD_STRING_FALLBACK(sub_820912C8)
  RaiseException(g, At<Exception>(ctx.r3.u32));
}

// exception's deleting destructor (slot 0): r4 the flags.
extern "C" REX_FUNC(sub_82091328) {
  SBX_STD_STRING_FALLBACK(sub_82091328)
  Exception* exception = At<Exception>(ctx.r3.u32);
  const uint32_t flags = ctx.r4.u32;
  guest::StackFrame frame(g.ctx, 96);
  exception->vtable = Exception::kVtable;
  ctx.r3.u64 = DeleteIfFlagged(g, exception, flags);
}

// _Doraise (slot 2): throws the exception in r3.
extern "C" REX_FUNC(sub_82091370) {
  SBX_STD_STRING_FALLBACK(sub_82091370)
  Throw(g);
}

// string::~string
extern "C" REX_FUNC(sub_820915F8) {
  SBX_STD_STRING_FALLBACK(sub_820915F8)
  DestroyString(g, At<String>(ctx.r3.u32));
}

// logic_error::~logic_error, and the range error's (its vtable first).
extern "C" REX_FUNC(sub_820916C0) {
  SBX_STD_STRING_FALLBACK(sub_820916C0)
  DestroyLogicError(g, At<LogicError>(ctx.r3.u32));
}

extern "C" REX_FUNC(sub_82091780) {
  SBX_STD_STRING_FALLBACK(sub_82091780)
  LogicError* error = At<LogicError>(ctx.r3.u32);
  error->base.vtable = LogicError::kRangeErrorVtable;
  DestroyLogicError(g, error);
}

// logic_error::what (slot 1): the message's text.
extern "C" REX_FUNC(sub_82091710) {
  SBX_STD_STRING_FALLBACK(sub_82091710)
  ctx.r3.u64 = AddressOf(At<LogicError>(ctx.r3.u32)->message.Text());
}

// The deleting destructors (slot 0) of logic_error and the range error: r4
// the flags.
extern "C" REX_FUNC(sub_82091730) {
  SBX_STD_STRING_FALLBACK(sub_82091730)
  LogicError* error = At<LogicError>(ctx.r3.u32);
  const uint32_t flags = ctx.r4.u32;
  guest::StackFrame frame(g.ctx, 112);
  DestroyLogicError(g, error);
  ctx.r3.u64 = DeleteIfFlagged(g, error, flags);
}

extern "C" REX_FUNC(sub_82091790) {
  SBX_STD_STRING_FALLBACK(sub_82091790)
  LogicError* error = At<LogicError>(ctx.r3.u32);
  const uint32_t flags = ctx.r4.u32;
  guest::StackFrame frame(g.ctx, 112);
  error->base.vtable = LogicError::kRangeErrorVtable;
  DestroyLogicError(g, error);
  ctx.r3.u64 = DeleteIfFlagged(g, error, flags);
}

// string::string(const string&): r4 the string copied.
extern "C" REX_FUNC(sub_820919D8) {
  SBX_STD_STRING_FALLBACK(sub_820919D8)
  ctx.r3.u64 = AddressOf(CopyString(g, At<String>(ctx.r3.u32), At<String>(ctx.r4.u32)));
}

// logic_error::logic_error(const string&), and the range error's (its vtable
// last): r4 the message.
extern "C" REX_FUNC(sub_82091A30) {
  SBX_STD_STRING_FALLBACK(sub_82091A30)
  LogicError* error = At<LogicError>(ctx.r3.u32);
  ConstructLogicError(g, error, At<String>(ctx.r4.u32));
  ctx.r3.u64 = AddressOf(error);
}

extern "C" REX_FUNC(sub_82091A80) {
  SBX_STD_STRING_FALLBACK(sub_82091A80)
  LogicError* error = At<LogicError>(ctx.r3.u32);
  ConstructLogicError(g, error, At<String>(ctx.r4.u32));
  error->base.vtable = LogicError::kRangeErrorVtable;
  ctx.r3.u64 = AddressOf(error);
}

// --- Locale facets ---

namespace {

// A locale facet: its vtable and reference count (-1: never freed).
struct LocaleFacet {
  u32_be vtable;
  u32_be references;
};

// std::locale::facet::_Decref (sub_82578180): the count taken down under
// the locale lock; returns the facet once nothing refers to it, else 0.
// The lock's record is on the original's frame.
uint32_t FacetRelease(Guest& g, LocaleFacet* facet) {
  guest::StackFrame frame(g.ctx, 112);
  const uint32_t lock = frame.Local(80);
  game::crt::LockLibrary(g, lock, 0);  // std::_Lockit::_Lockit
  if (facet->references != 0 && facet->references < 0xFFFFFFFFu) {
    facet->references = facet->references - 1;
  }
  const uint32_t result = facet->references == 0 ? AddressOf(facet) : 0;
  game::crt::UnlockLibrary(g, lock);  // std::_Lockit::~_Lockit
  return result;
}

}  // namespace

extern "C" REX_FUNC(sub_82578180) {
  SBX_STD_STRING_FALLBACK(sub_82578180)
  ctx.r3.u64 = FacetRelease(g, At<LocaleFacet>(ctx.r3.u32));
}

#undef SBX_STD_STRING_FALLBACK

namespace {

// string == text (sub_820A6DB8): compare() over the whole string.
bool StringEquals(Guest& g, String* string, const char* text) {
  guest::StackFrame frame(g.ctx, 96);
  const uint32_t count = uint32_t(std::strlen(text));
  return uint32_t(StringCompare(g, string, 0, string->length, AddressOf(text), count)) == 0;
}

}  // namespace

// string == const char*: r4 the text.
extern "C" REX_FUNC(sub_820A6DB8) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820A6DB8(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = StringEquals(g, At<String>(ctx.r3.u32), At<char>(ctx.r4.u32));
}

// string::replace(at, count, other, other_at, other_count) and
// string::replace(at, count, text, text_count); r3 the string.
extern "C" REX_FUNC(sub_825782A0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_825782A0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = AddressOf(StringReplaceFrom(g, At<String>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, At<String>(ctx.r6.u32),
                                           ctx.r7.u32, ctx.r8.u32));
}

extern "C" REX_FUNC(sub_82578698) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_82578698(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = AddressOf(StringReplace(g, At<String>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, At<char>(ctx.r6.u32),
                                       ctx.r7.u32));
}
