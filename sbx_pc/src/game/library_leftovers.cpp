// The last library functions the game still ran recompiled with every other
// setting on (--native_library_leftovers): the C runtime's memcpy (for its
// wrapper, renderer/buffers.cpp), the graphics library's matrix multiply and
// transpose, the movie library's release call, and the small getters and a
// destructor the linker shares between the libraries' classes and the game's
// (one copy each, reached through the game's vtables).

#include "game/library_leftovers.h"

#include "base/settings.h"
#include "hooks/native_calls.h"

#include <bit>
#include <cstring>
#include <iterator>

#include <simde/x86/sse4.1.h>

SBX_SETTING_BOOL(native_library_leftovers, true, "Overrides", "System",
                 "The C runtime's memcpy, the graphics library's matrix multiply and transpose, "
                 "the heap's failure paths and the last shared getters.");
SBX_SETTING_BOOL(memcpy_host_copy, true, "Overrides", "System",
                 "The C runtime's memcpy as one host copy where it gives the same bytes "
                 "(ranges that don't overlap, or the destination below the source); off: "
                 "the original's 8-byte word copy for every call.");

namespace game::library {

namespace {

using guest::At;
using guest::Guest;
using guest::Host;
using guest::u32_be;

// --- memcpy ---

void CopyBytes(uint32_t to, uint32_t from, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    *Host(to + i) = *Host(from + i);
  }
}

// One word of `bytes` (4 or 8), read whole before it is written.
template <uint32_t bytes>
void CopyWord(uint32_t to, uint32_t from) {
  uint8_t word[bytes];
  std::memcpy(word, Host(from), bytes);
  std::memcpy(Host(to), word, bytes);
}

template <uint32_t bytes>
void CopyWords(uint32_t& to, uint32_t& from, uint32_t count) {
  for (uint32_t i = 0; i < count; i++) {
    CopyWord<bytes>(to, from);
    to += bytes;
    from += bytes;
  }
}

// A 128-byte block in 8-byte words: each word is read three words ahead of
// its write, as the library's unrolled loop does.
void CopyBlockOf8(uint32_t to, uint32_t from) {
  uint8_t words[16][8];
  for (uint32_t k = 0; k < 3; k++) {
    std::memcpy(words[k], Host(from + 8 * k), 8);
  }
  for (uint32_t k = 0; k < 13; k++) {
    std::memcpy(Host(to + 8 * k), words[k], 8);
    std::memcpy(words[k + 3], Host(from + 8 * (k + 3)), 8);
  }
  for (uint32_t k = 13; k < 16; k++) {
    std::memcpy(Host(to + 8 * k), words[k], 8);
  }
}

// A 128-byte block in 4-byte words, 16 bytes at a time: three words read,
// the first written, the fourth read, then the other three written.
void CopyBlockOf4(uint32_t to, uint32_t from) {
  for (uint32_t i = 0; i < 128; i += 16) {
    uint8_t words[4][4];
    for (uint32_t k = 0; k < 3; k++) {
      std::memcpy(words[k], Host(from + i + 4 * k), 4);
    }
    std::memcpy(Host(to + i), words[0], 4);
    std::memcpy(words[3], Host(from + i + 12), 4);
    for (uint32_t k = 1; k < 4; k++) {
      std::memcpy(Host(to + i + 4 * k), words[k], 4);
    }
  }
}

// The destination's bytes up to its next 128-byte line, in `bytes` words.
template <uint32_t bytes>
void AlignToLine(uint32_t& to, uint32_t& from, uint32_t& count) {
  const uint32_t into_line = to & 127;
  if (into_line != 0) {
    const uint32_t lead = 128 - into_line;
    count -= lead;
    CopyWords<bytes>(to, from, lead / bytes);
  }
}

// The guest memory views (guest/memory.h): host memory follows guest
// addresses inside one view. The image's two views alias each other, and so
// do the physical ones (and the GPU write-back range).
uint32_t ViewOf(uint32_t address) {
  constexpr uint32_t kViewStarts[] = {0x40000000, 0x7F000000, 0x80000000, 0x90000000,
                                      0xA0000000, 0xC0000000, 0xE0000000};
  uint32_t view = 0;
  while (view < std::size(kViewStarts) && address >= kViewStarts[view]) {
    view++;
  }
  return view;
}

uint32_t BackingOf(uint32_t view) {
  constexpr uint32_t kBacking[] = {0, 1, 3, 2, 2, 3, 3, 3};  // 2 the image, 3 physical
  return kBacking[view];
}

// The copy as one host memmove when it gives the word copy's bytes: the
// ranges don't overlap, or the destination is below the source (a forward
// copy then reads each byte before it is overwritten). Both ranges must sit
// in one view each, in the same view or in views that can't alias.
bool CopyOnHost(uint32_t to, uint32_t from, uint32_t count) {
  if (count == 0 || uint64_t(to) + count > 0x100000000ull ||
      uint64_t(from) + count > 0x100000000ull) {
    return false;
  }
  const uint32_t to_view = ViewOf(to);
  const uint32_t from_view = ViewOf(from);
  if (ViewOf(to + count - 1) != to_view || ViewOf(from + count - 1) != from_view) {
    return false;
  }
  if (to_view == from_view) {
    if (to > from && to - from < count) {
      return false;  // overlapping, destination above: the word copy repeats bytes
    }
  } else if (BackingOf(to_view) == BackingOf(from_view)) {
    return false;
  }
  std::memmove(Host(to), Host(from), count);
  return true;
}

}  // namespace

// The library copies forward: bytes up to the destination's 8-byte boundary,
// then by the source's alignment 8-byte words, 4-byte words or bytes (four
// read and written as one word in the lines of the byte copy), in 128-byte
// lines from 128 bytes on. Overlapping copies keep the original's result.
void CopyMemory(uint32_t to, uint32_t from, uint32_t count) {
  if (SBX_GET(memcpy_host_copy) && CopyOnHost(to, from, count)) {
    return;
  }
  const uint32_t into_word = to & 7;
  if (into_word != 0) {
    const uint32_t lead = 8 - into_word;
    if (count <= lead) {
      CopyBytes(to, from, count);
      return;
    }
    count -= lead;
    CopyBytes(to, from, lead);
    to += lead;
    from += lead;
  }
  const uint32_t source_alignment = from & 7;
  if (source_alignment == 4) {
    if (count >= 128) {
      AlignToLine<4>(to, from, count);
      for (uint32_t line = 0; line < count >> 7; line++) {
        CopyBlockOf4(to, from);
        to += 128;
        from += 128;
      }
    }
    CopyWords<4>(to, from, (count >> 2) & 31);
    CopyBytes(to, from, count & 3);
    return;
  }
  if (source_alignment != 0) {
    if (count >= 128) {
      AlignToLine<1>(to, from, count);
      for (uint32_t line = 0; line < count >> 7; line++) {
        for (uint32_t i = 0; i < 128; i += 4) {
          CopyWord<4>(to + i, from + i);
        }
        to += 128;
        from += 128;
      }
    }
    CopyBytes(to, from, count & 127);
    return;
  }
  if (count >= 128) {
    AlignToLine<8>(to, from, count);
    for (uint32_t line = 0; line < count >> 7; line++) {
      CopyBlockOf8(to, from);
      to += 128;
      from += 128;
    }
  }
  CopyWords<8>(to, from, (count >> 3) & 15);
  CopyBytes(to, from, count & 7);
}

// --- The graphics library's matrices ---

namespace {

// The caller's frame word at +20 holds the destination (the library keeps it
// there and reads it back for each store).
constexpr uint32_t kDestinationWord = 20;

u32_be& DestinationWord(Guest& g) {
  const guest::StackFrame caller(g.ctx, 0);  // the caller's frame, as the library finds it
  return *At<u32_be>(caller.Local(kDestinationWord));
}

// 16 bytes from an address of any alignment, as the library's two aligned
// loads and permute give them.
void LoadRow(uint8_t row[16], uint32_t address) { std::memcpy(row, Host(address), 16); }

float RowFloat(const uint8_t row[16], uint32_t element) {
  uint32_t bits = 0;
  for (uint32_t i = 0; i < 4; i++) {
    bits = (bits << 8) | row[4 * element + i];
  }
  return std::bit_cast<float>(bits);
}

void SetRowFloat(uint8_t row[16], uint32_t element, float value) {
  const uint32_t bits = std::bit_cast<uint32_t>(value);
  for (uint32_t i = 0; i < 4; i++) {
    row[4 * element + i] = uint8_t(bits >> (24 - 8 * i));
  }
}

// One row stored as the library stores it: the row turned by the
// destination's offset in its 16-byte line, then each of four words stored
// at its address rounded down to 4 (so a destination off a 4-byte boundary
// gets the turned bytes the console's store gives).
void StoreRow(Guest& g, const uint8_t row[16], uint32_t row_offset, bool first_from_register,
              uint32_t destination) {
  const uint32_t turn = destination & 15;
  for (uint32_t k = 0; k < 4; k++) {
    const uint32_t base = first_from_register && k == 0
                              ? destination
                              : uint32_t(DestinationWord(g));
    const uint32_t address = (base + row_offset + 4 * k) & ~3u;
    for (uint32_t j = 0; j < 4; j++) {
      *Host(address + j) = row[(address + j - turn) & 15];
    }
  }
}

// The vector unit's dot of four, its lanes in the unit's order.
float Dot4(const uint8_t a[16], const uint8_t b[16]) {
  const simde__m128 x = simde_mm_set_ps(RowFloat(a, 0), RowFloat(a, 1), RowFloat(a, 2), RowFloat(a, 3));
  const simde__m128 y = simde_mm_set_ps(RowFloat(b, 0), RowFloat(b, 1), RowFloat(b, 2), RowFloat(b, 3));
  return simde_mm_cvtss_f32(simde_mm_dp_ps(x, y, 0xFF));
}

}  // namespace

uint32_t MatrixMultiply(Guest& g, uint32_t out, uint32_t a, uint32_t b) {
  uint8_t a_rows[4][16], b_rows[4][16];
  for (uint32_t i = 0; i < 4; i++) {
    LoadRow(b_rows[i], b + 16 * i);
  }
  for (uint32_t i = 0; i < 4; i++) {
    LoadRow(a_rows[i], a + 16 * i);
  }
  DestinationWord(g) = out;
  uint8_t columns[4][16];
  for (uint32_t j = 0; j < 4; j++) {
    for (uint32_t k = 0; k < 4; k++) {
      std::memcpy(columns[j] + 4 * k, b_rows[k] + 4 * j, 4);
    }
  }
  g.ctx.fpscr.enableFlushMode();
  uint8_t product[4][16];
  for (uint32_t i = 0; i < 4; i++) {
    for (uint32_t j = 0; j < 4; j++) {
      SetRowFloat(product[i], j, Dot4(a_rows[i], columns[j]));
    }
  }
  for (uint32_t i = 0; i < 4; i++) {
    StoreRow(g, product[i], 16 * i, i == 0, out);
  }
  return DestinationWord(g);
}

uint32_t MatrixTranspose(Guest& g, uint32_t out, uint32_t m) {
  uint8_t rows[4][16];
  for (uint32_t i = 0; i < 4; i++) {
    LoadRow(rows[i], m + 16 * i);
  }
  DestinationWord(g) = out;
  uint8_t transposed[4][16];
  for (uint32_t j = 0; j < 4; j++) {
    for (uint32_t k = 0; k < 4; k++) {
      std::memcpy(transposed[j] + 4 * k, rows[k] + 4 * j, 4);
    }
  }
  for (uint32_t i = 0; i < 4; i++) {
    StoreRow(g, transposed[i], 16 * i, i == 0, out);
  }
  return DestinationWord(g);
}

bool On() { return SBX_GET(native_library_leftovers); }

}  // namespace game::library

namespace library = game::library;
using guest::u32_be;

namespace {

// Objects of the classes that share the getters: only the word read.
struct WordAt12Object {
  uint8_t unknown_0[12];
  u32_be word;
};
GUEST_OFFSET(WordAt12Object, word, 12);
struct WordAt220Object {
  uint8_t unknown_0[220];
  u32_be word;
};
GUEST_OFFSET(WordAt220Object, word, 220);

}  // namespace

// memcpy (sub_8258CB90), from its wrapper (renderer/buffers.cpp): r3 the
// destination, r4 the source, r5 the count; r3 given back as it came. The
// library keeps r3 in the word below the stack pointer and reads it back.
void hooks::NativeLibrary_Memcpy(PPCContext& ctx, uint8_t* base) {
  if (!library::On()) {
    __imp__sub_8258CB90(ctx, base);
    return;
  }
  guest::Guest g(ctx, base);
  const uint32_t saved = ctx.r1.u32 - 8;
  *guest::At<guest::be<uint64_t>>(saved) = ctx.r3.u64;
  library::CopyMemory(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
  ctx.r3.u64 = *guest::At<guest::be<uint64_t>>(saved);
}

#define SBX_LIBRARY_FALLBACK(name) \
  REX_FUNC_PROLOGUE();             \
  if (!library::On()) {            \
    __imp__##name(ctx, base);      \
    return;                        \
  }                                \
  guest::Guest g(ctx, base);

// The graphics library's matrix multiply: r3 = r4 x r5, any alignment.
extern "C" REX_FUNC(sub_822B36E0) {
  SBX_LIBRARY_FALLBACK(sub_822B36E0)
  ctx.r3.u64 = library::MatrixMultiply(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// The graphics library's transpose: r3 = r4 transposed.
extern "C" REX_FUNC(sub_822B38C0) {
  SBX_LIBRARY_FALLBACK(sub_822B38C0)
  ctx.r3.u64 = library::MatrixTranspose(g, ctx.r3.u32, ctx.r4.u32);
}

// The movie library's release: its player's slot 2, the call handed on.
extern "C" REX_FUNC(sub_82465EA8) {
  SBX_LIBRARY_FALLBACK(sub_82465EA8)
  constexpr uint32_t kReleaseSlot = 2;
  g.CallVirtual(guest::At<void>(ctx.r3.u32), kReleaseSlot);
}

// The shared getters. The word at +12 (File::Size and XmdFile::Count among
// its users).
extern "C" REX_FUNC(sub_822B8A88) {
  SBX_LIBRARY_FALLBACK(sub_822B8A88)
  ctx.r3.u64 = guest::At<WordAt12Object>(ctx.r3.u32)->word;
}

// The word at +220.
extern "C" REX_FUNC(sub_82473DF0) {
  SBX_LIBRARY_FALLBACK(sub_82473DF0)
  ctx.r3.u64 = guest::At<WordAt220Object>(ctx.r3.u32)->word;
}

// 2, as a constant answer (a type or kind slot).
extern "C" REX_FUNC(sub_82432A70) {
  SBX_LIBRARY_FALLBACK(sub_82432A70)
  (void)g;
  ctx.r3.u64 = 2;
}

// 4, as a constant answer.
extern "C" REX_FUNC(sub_8250D748) {
  SBX_LIBRARY_FALLBACK(sub_8250D748)
  (void)g;
  ctx.r3.u64 = 4;
}

// The deleting destructor of a class with no members of its own (vtable
// 0x82000AB8): r4 bit 0 frees it. Returns the object.
extern "C" REX_FUNC(sub_822B2CC0) {
  SBX_LIBRARY_FALLBACK(sub_822B2CC0)
  constexpr uint32_t kVtable = 0x82000AB8;
  const uint32_t object = ctx.r3.u32;
  *guest::At<u32_be>(object) = kVtable;
  if ((ctx.r4.u32 & 1) != 0) {
    g.Call(sub_8258C868, object);  // operator delete
  }
  ctx.r3.u64 = object;
}
