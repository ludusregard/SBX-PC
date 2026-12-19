// Front end menu types (docs/menus.md).

#pragma once

#include "game/guest_types.h"
#include "game/input.h"

namespace game {

using guest::i32_be;
using guest::u32_be;

// A menu screen's row cursor, stepped once a tick.
struct MenuCursor {
  i32_be row;
  i32_be previous_row;
  i32_be moved;         // 1 down, -1 up, 0 none.
  i32_be first_row;
  i32_be last_row;
  i32_be wraps;                 // Past either end goes to the other.
  i32_be up_down_locked;
  i32_be left_right_step_rows;
  i32_be shoulders_step_rows;
  i32_be side;                  // Left (-1) or right (1) asked this tick.
  i32_be wrapped;               // This tick.
  u32_be unknown_44;
  u32_be unknown_48;
  u32_be unknown_52;
  u32_be unknown_56;
  u32_be unknown_60;  // 8 from the race menu's Start and the options' categories.
  u32_be player;
};
GUEST_SIZE(MenuCursor, 68);
GUEST_OFFSET(MenuCursor, player, 64);

// Action mapper IDs.
enum MenuAction : uint32_t {
  kMenuUp = 153,
  kMenuDown = 154,
  kMenuLeft = 155,
  kMenuRight = 156,
  kMenuCancel = 158,
  kMenuAccept = 159,
  kMenuLeftShoulder = 161,
  kMenuRightShoulder = 162,
  kMenuUpAlternate = 167,
  kMenuDownAlternate = 168,
  kMenuLeftAlternate = 169,
  kMenuRightAlternate = 170,
};

// The players' mappers (ActionMapperEntry, input.h).
constexpr uint32_t kMapperEntries = kActionMappers;  // One per player.
constexpr int kPlayers = kMappers;
constexpr uint32_t kPlayerEntryIndex = kPlayerControllers;

// The cursor set up for rows 0 to `last_row`, on row 0, for player 0.
void ResetCursor(MenuCursor* cursor, int32_t last_row, int32_t wraps = 1);
// The menu player's mapper, and its answer to `action` (`slot` an
// ActionMapperSlots); false while its buttons are blocked.
ActionMapperEntry* PlayerMapper();
bool MapperReads(guest::Guest& g, const ActionMapperEntry* entry, uint32_t slot, uint32_t action);

// MenuCursor::Update (sub_82184468) and Pressed (sub_821843C8)
int32_t MenuCursorUpdate(guest::Guest& g, MenuCursor* cursor);
bool MenuCursorPressed(guest::Guest& g, const MenuCursor* cursor, uint32_t action);

}  // namespace game
