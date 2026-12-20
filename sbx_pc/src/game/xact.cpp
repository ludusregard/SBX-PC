// XACT object constructors, destructors and small getters in C++.

#include "game/xact.h"

#include "base/settings.h"
#include "game/guest_types.h"
#include "game/race_screens.h"

namespace {

using guest::AddressOf;
using guest::At;
using guest::f32_be;
using guest::Guest;
using guest::i16_be;
using guest::u16_be;
using guest::u32_be;

// The wave entry the game reads directly (its getters at the end).
struct XACTWaveEntry {
  u32_be unknown_0;
  uint8_t unknown_4[20];
  u32_be play_length;
  u32_be loop_start;
  u32_be loop_length;
};

// The objects the shared getter at the end reads (XACT's and the game's
// framework interface): the word at +88.
struct WordAt88Object {
  uint8_t unknown_0[88];
  u32_be word;
};
GUEST_OFFSET(WordAt88Object, word, 88);

}  // namespace

#define SBX_XACT_FALLBACK(name)   \
  GUEST_FUNC_PROLOGUE();          \
  Guest g(ctx, base);

// XACTWaveEntry::XACTWaveEntry
void game::ConstructXactWaveEntry(void* entry) {
  static_cast<XACTWaveEntry*>(entry)->unknown_0 = 0;
}

extern "C" GUEST_FUNC(sub_82587918) {
  SBX_XACT_FALLBACK(sub_82587918)
  game::ConstructXactWaveEntry(At<XACTWaveEntry>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8209A2C8) {  // XACTWaveEntry::GetPlayLength
  SBX_XACT_FALLBACK(sub_8209A2C8)
  ctx.r3.u64 = At<XACTWaveEntry>(ctx.r3.u32)->play_length;
}

extern "C" GUEST_FUNC(sub_820A88D0) {  // XACTWaveEntry::GetLoopStart
  SBX_XACT_FALLBACK(sub_820A88D0)
  ctx.r3.u64 = At<XACTWaveEntry>(ctx.r3.u32)->loop_start;
}

extern "C" GUEST_FUNC(sub_82370758) {  // XACTWaveEntry::GetLoopLength
  SBX_XACT_FALLBACK(sub_82370758)
  ctx.r3.u64 = At<XACTWaveEntry>(ctx.r3.u32)->loop_length;
}

// MenuList::GetPreviousSelection (shared): the word at +20.
uint32_t game::MenuListPreviousSelection(const MenuList* list) { return list->previous_selection; }

extern "C" GUEST_FUNC(sub_8242B820) {
  SBX_XACT_FALLBACK(sub_8242B820)
  ctx.r3.u64 = game::MenuListPreviousSelection(At<game::MenuList>(ctx.r3.u32));
}

// The word at +88: a getter XACT shares with the game (slot 10 of the
// framework's interface at 0x82000B00).
extern "C" GUEST_FUNC(sub_825BD008) {
  SBX_XACT_FALLBACK(sub_825BD008)
  ctx.r3.u64 = At<WordAt88Object>(ctx.r3.u32)->word;
}
