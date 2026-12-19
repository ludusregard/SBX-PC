// MenuList: a menu's rows stepped by the player's buttons (--native_race_screens).
// The list keeps the row picked relative to the first row shown, skips rows
// that aren't enabled, and scrolls the rows shown to keep it in view.

#include "base/settings.h"
#include "game/input.h"
#include "game/menu.h"
#include "game/race_screens.h"

SBX_SETTING_DECLARE(bool, native_race_screens);

namespace game {
namespace {

using guest::At;
using guest::Element;
using guest::Guest;

bool On() { return SBX_GET(native_race_screens); }

// The action of the start button; 166 is read by the car dealer's list.
constexpr uint32_t kMenuStart = 152;
constexpr uint32_t kMenuAction166 = 166;

ActionMapperEntry* ListMapper(const MenuList* list) {
  const uint32_t index = *Element<u32_be>(kPlayerEntryIndex, list->unknown_60);
  return Element<ActionMapperEntry>(kMapperEntries, index);
}

// One question to the list player's mapper; false while it is blocked.
bool Ask(Guest& g, ActionMapperEntry* entry, uint32_t slot, uint32_t action) {
  if (entry->disabled == 1) {
    return false;
  }
  return (g.CallVirtual(entry->mapper.get(), slot, action) & 0xFF) != 0;
}

// Pressed this tick, and the list didn't move this tick.
bool PressedStill(Guest& g, const MenuList* list, uint32_t action) {
  if (!Ask(g, ListMapper(list), ActionMapperSlots::kPressed, action)) {
    return false;
  }
  return list->unknown_24[0] == 0;
}

int32_t Signed(const u32_be& word) { return int32_t(uint32_t(word)); }

bool Enabled(const MenuList* list, int32_t row) {
  return *Element<u32_be>(list->enabled, uint32_t(row)) != 0;
}

// The first row shown moved to keep `row` in view, then held within the list.
void ScrollTo(MenuList* list, int32_t row) {
  const int32_t shown = Signed(list->shown);
  const int32_t top = Signed(list->unknown_4[0]);
  if (row >= top + shown) {
    list->unknown_4[0] = uint32_t(row - shown + 1);
  } else if (top > row) {
    list->unknown_4[0] = uint32_t(row);
  }
  const int32_t last_top = Signed(list->count) - shown;
  if (Signed(list->unknown_4[0]) > last_top) {
    list->unknown_4[0] = uint32_t(last_top);
  } else if (Signed(list->unknown_4[0]) < 0) {
    list->unknown_4[0] = 0;
  }
}

// Up: the nearest enabled row above; on a wrapping list without one, the
// lowest enabled row below the list's end. The search from the end starts at
// the word past the last row, as the game's does.
int32_t StepUp(const MenuList* list, int32_t row) {
  for (int32_t i = row - 1; i >= 0; i--) {
    if (Enabled(list, i)) {
      return i;
    }
  }
  if (list->unknown_64 != 0) {
    for (int32_t i = Signed(list->count); i > row; i--) {
      if (Enabled(list, i)) {
        return i;
      }
    }
  }
  return row;
}

// Down: the nearest enabled row below; on a wrapping list without one, the
// first enabled row from the top.
int32_t StepDown(const MenuList* list, int32_t row) {
  for (int32_t i = row + 1; i < Signed(list->count); i++) {
    if (Enabled(list, i)) {
      return i;
    }
  }
  if (list->unknown_64 != 0) {
    for (int32_t i = 0; i < row; i++) {
      if (Enabled(list, i)) {
        return i;
      }
    }
  }
  return row;
}

void SetMoved(MenuList* list, int32_t row) {
  const int32_t before = Signed(list->selection);
  const int32_t now = row - Signed(list->unknown_4[0]);
  list->unknown_24[0] = 0;
  list->previous_selection = uint32_t(before);
  list->selection = uint32_t(now);
  if (now > before) {
    list->unknown_24[0] = 1;
  } else if (now < before) {
    list->unknown_24[0] = uint32_t(-1);
  }
}

}  // namespace

// The list's first row shown held within the list and the selection kept in
// view. `reset` keeps the selection as the previous one (no move); else the
// move is set from the previous selection.
void MenuListFit(MenuList* list, bool reset) {
  const int32_t count = Signed(list->count);
  const int32_t shown = Signed(list->shown);
  const int32_t old_selection = Signed(list->selection);
  const int32_t last_top = count - shown;
  int32_t top = Signed(list->unknown_4[0]);
  int32_t row = top + old_selection;
  const int32_t highest_top = last_top < 0 ? 0 : last_top;
  if (highest_top < top) {
    top = highest_top;
  }
  list->unknown_4[0] = uint32_t(top);
  // Past an end: the other end on a wrapping list (the end is the row count).
  if (list->unknown_64 != 0) {
    if (row < 0) {
      row = count;
    } else if (row > count) {
      row = 0;
    }
  } else {
    if (row < 0) {
      row = 0;
    } else if (row > count) {
      row = count;
    }
  }
  if (row >= shown + top) {
    list->unknown_4[0] = uint32_t(row - shown + 1);
  } else if (top > row) {
    list->unknown_4[0] = uint32_t(row);
  }
  if (Signed(list->unknown_4[0]) > last_top) {
    list->unknown_4[0] = uint32_t(last_top);
  } else if (Signed(list->unknown_4[0]) < 0) {
    list->unknown_4[0] = 0;
  }
  const int32_t new_top = Signed(list->unknown_4[0]);
  const int32_t selection = row - new_top;
  list->selection = uint32_t(selection);
  if (reset) {
    list->unknown_4[1] = uint32_t(new_top);
    list->previous_selection = uint32_t(selection);
    list->unknown_24[0] = 0;
    return;
  }
  list->previous_selection = uint32_t(old_selection);
  const int32_t moved = selection - old_selection;
  list->unknown_24[0] = moved > 0 ? 1u : moved < 0 ? uint32_t(-1) : 0u;
}

bool MenuListAccepted(Guest& g, const MenuList* list) {
  return PressedStill(g, list, list->unknown_36[4]);
}

bool MenuListCancelled(Guest& g, const MenuList* list) {
  return PressedStill(g, list, list->unknown_36[5]);
}

bool MenuListStartPressed(Guest& g, const MenuList* list) {
  return PressedStill(g, list, kMenuStart);
}

bool MenuListPressed166(Guest& g, const MenuList* list) {
  return PressedStill(g, list, kMenuAction166);
}

// A direction's action fired; each direction counts its alternate button too.
bool MenuListFired(Guest& g, const MenuList* list, uint32_t action) {
  ActionMapperEntry* entry = ListMapper(list);
  uint32_t first = action, alternate = 0;
  switch (action) {
    case kMenuDown:
    case kMenuDownAlternate:
      first = kMenuDown, alternate = kMenuDownAlternate;
      break;
    case kMenuUp:
    case kMenuUpAlternate:
      first = kMenuUp, alternate = kMenuUpAlternate;
      break;
    case kMenuLeft:
    case kMenuLeftAlternate:
      first = kMenuLeft, alternate = kMenuLeftAlternate;
      break;
    case kMenuRight:
    case kMenuRightAlternate:
      first = kMenuRight, alternate = kMenuRightAlternate;
      break;
  }
  if (alternate != 0 && Ask(g, entry, ActionMapperSlots::kFired, first)) {
    return true;
  }
  return Ask(g, entry, ActionMapperSlots::kFired, alternate != 0 ? alternate : first);
}

// Once a tick: left or right sets the side (unknown_24[1]); else up or down
// moves to the next enabled row (wrapping, unknown_32 set) and scrolls.
void MenuListUpdate(Guest& g, MenuList* list) {
  int32_t top = Signed(list->count) - Signed(list->shown);
  if (top < 0) {
    top = 0;
  }
  if (top >= Signed(list->unknown_4[0])) {
    top = Signed(list->unknown_4[0]);
  }
  const int32_t start = Signed(list->selection) + top;
  int32_t row = start;
  list->unknown_4[0] = uint32_t(top);
  list->unknown_4[1] = uint32_t(top);
  list->unknown_24[1] = 0;
  list->unknown_32 = 0;

  if (MenuListFired(g, list, list->unknown_36[2])) {
    list->unknown_24[1] = uint32_t(-1);
  } else if (MenuListFired(g, list, list->unknown_36[3])) {
    list->unknown_24[1] = 1;
  } else if (MenuListFired(g, list, list->unknown_36[1])) {
    row = StepUp(list, row);
    ScrollTo(list, row);
    if (row > start) {
      list->unknown_32 = 1;
    }
  } else if (MenuListFired(g, list, list->unknown_36[0])) {
    row = StepDown(list, row);
    ScrollTo(list, row);
    if (row < start) {
      list->unknown_32 = 1;
    }
  }
  SetMoved(list, row);
}

}  // namespace game

using guest::At;
using guest::Guest;

#define SBX_MENU_LIST_FALLBACK(name) \
  REX_FUNC_PROLOGUE();               \
  if (!game::On()) {                 \
    __imp__##name(ctx, base);        \
    return;                          \
  }                                  \
  Guest g(ctx, base);

// MenuList::Fit: r4 nonzero resets the move.
extern "C" REX_FUNC(sub_822099D8) {
  SBX_MENU_LIST_FALLBACK(sub_822099D8)
  game::MenuListFit(At<game::MenuList>(ctx.r3.u32), ctx.r4.u32 != 0);
}

// MenuList::Accepted, Cancelled, StartPressed and Pressed166: r3 = 1 or 0.
extern "C" REX_FUNC(sub_82209AE8) {
  SBX_MENU_LIST_FALLBACK(sub_82209AE8)
  ctx.r3.u64 = game::MenuListAccepted(g, At<game::MenuList>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82209B78) {
  SBX_MENU_LIST_FALLBACK(sub_82209B78)
  ctx.r3.u64 = game::MenuListCancelled(g, At<game::MenuList>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82209C08) {
  SBX_MENU_LIST_FALLBACK(sub_82209C08)
  ctx.r3.u64 = game::MenuListStartPressed(g, At<game::MenuList>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82209D28) {
  SBX_MENU_LIST_FALLBACK(sub_82209D28)
  ctx.r3.u64 = game::MenuListPressed166(g, At<game::MenuList>(ctx.r3.u32)) ? 1 : 0;
}

// MenuList::Fired: r4 the action.
extern "C" REX_FUNC(sub_82209DB8) {
  SBX_MENU_LIST_FALLBACK(sub_82209DB8)
  ctx.r3.u64 = game::MenuListFired(g, At<game::MenuList>(ctx.r3.u32), ctx.r4.u32) ? 1 : 0;
}

// MenuList::Update: r3 = -1.
extern "C" REX_FUNC(sub_82209F78) {
  SBX_MENU_LIST_FALLBACK(sub_82209F78)
  game::MenuListUpdate(g, At<game::MenuList>(ctx.r3.u32));
  ctx.r3.u64 = uint64_t(int64_t(-1));
}
