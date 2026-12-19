// Shift-JIS to Unicode (--native_text_encoding): the C runtime's mbtowc
// table lookup the font code uses for the game's Japanese text. Nothing is
// kept between calls.

#include "base/settings.h"
#include "game/guest_types.h"

#include <cstdint>

SBX_SETTING_BOOL(native_text_encoding, true, "Overrides", "Runtime",
                 "Shift-JIS to Unicode conversion.");

namespace game {
namespace {

using guest::Element;
using guest::Guest;
using guest::u16_be;

bool On() { return SBX_GET(native_text_encoding); }

// JIS X 0208 rows 1 to 94, 94 characters each, as Unicode (0x82069C58).
constexpr uint32_t kJisToUnicode = 0x82069C58;

bool InRange(uint32_t value, uint32_t low, uint32_t high) { return value - low <= high - low; }

// sub_82581C50: `lead` 0 for a single byte. Single bytes are ASCII except
// 0x5C (yen) and 0x7E (overline), and the half-width katakana A1 to DF; a
// pair is turned into JIS row and cell and looked up. 0 for anything else.
uint16_t ShiftJisToUnicode(uint32_t lead, uint32_t trail) {
  if (lead == 0) {
    if (trail < 128) {
      if (trail == 92) {
        return 165;
      }
      if (trail == 126) {
        return 8254;
      }
      return uint16_t(trail);
    }
    if (InRange(trail, 161, 223)) {
      return uint16_t(trail + 0xFF61 - 161);
    }
    return 0;
  }
  const bool low_lead = lead >= 129 && lead <= 159;
  if (!low_lead && !InRange(lead, 224, 252)) {
    return 0;
  }
  if (trail < 64 || trail == 127 || trail > 252) {
    return 0;
  }
  uint32_t jis = 0;
  if ((low_lead || InRange(lead, 224, 239)) && trail >= 64) {
    const uint32_t lead_base = lead > 159 ? 353 : 225;
    if (trail < 159) {
      const uint32_t row = 2 * lead - lead_base;
      jis = (row << 8) | (trail - (trail > 127 ? 32 : 31));
    } else {
      const uint32_t row = 2 * lead - lead_base + 1;
      jis = (row << 8) | (trail - 126);
    }
  }
  const uint32_t row = (jis >> 8) & 0xFF;
  const uint32_t cell = jis & 0xFF;
  if (!InRange(row, 33, 126) || !InRange(cell, 33, 126)) {
    return 0;
  }
  return *Element<u16_be>(kJisToUnicode, row * 94 + cell - 3135);
}

}  // namespace
}  // namespace game

using namespace game;

#define SBX_TEXT_ENCODING_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                   \
  if (!On()) {                           \
    __imp__##name(ctx, base);            \
    return;                              \
  }                                      \
  Guest g(ctx, base);                    \
  (void)g;

// r3 the lead byte (0 for one byte), r4 the trail.
extern "C" REX_FUNC(sub_82581C50) {
  SBX_TEXT_ENCODING_FALLBACK(sub_82581C50)
  ctx.r3.u64 = ShiftJisToUnicode(ctx.r3.u32, ctx.r4.u32);
}

// r3 the two bytes as one code (lead in bits 8 to 15).
extern "C" REX_FUNC(sub_82581DD0) {
  SBX_TEXT_ENCODING_FALLBACK(sub_82581DD0)
  const uint32_t code = ctx.r3.u32;
  ctx.r3.u64 = ShiftJisToUnicode((code >> 8) & 0xFF, code & 0xFF);
}
