// The data tables: twelve assets loaded once at boot into one block, their
// entries byte-swapped in place once loaded, then read by index all through
// the game (the item records, asset 94, are what the shop, the parts lists
// and the battle music read). The table object is at [0x826B5980].

#pragma once

#include "game/guest_types.h"
#include "game/race_setup.h"

namespace game {

using guest::i16_be;
using guest::i32_be;
using guest::u16_be;
using guest::u32_be;

// One test of an item's unlock (EventCondition::Met, race_event.cpp): a kind
// (0 to 67) over the save data, the garage's car or the race event, with up
// to four arguments (below 0 unused), and the answer wanted.
struct EventCondition {
  i16_be answer;
  i16_be kind;
  i32_be args[4];
};
GUEST_SIZE(EventCondition, 20);

// An item's unlock block (+40): the modes and level it's raced in, and its
// two conditions, met both or either.
struct ItemUnlock {
  i16_be mode_mask;  // A bit a mode (the race event's mode table).
  i16_be level;
  uint8_t unknown_4[2];
  uint8_t listed;  // 1 listed in the event while locked, 2 never.
  uint8_t any;     // 0 both conditions, else either.
  EventCondition conditions[2];
};
GUEST_SIZE(ItemUnlock, 48);
GUEST_OFFSET(ItemUnlock, conditions, 8);

// An item record (asset 94; 400 of them): an opponent, its unlock and its
// car's build.
struct ItemRecord {
  i16_be id;
  uint8_t unknown_2[32];
  int8_t category;  // 0 to 47: the unlock tests count its bit.
  int8_t kind;      // 2 waits on its category's kind 0 items, 5 on every other item; 3 to 5 end a career run.
  // 0 to 9: its race event group. Also the lane a stage's added rivals start
  // in, and an AI driver's branch kind (AiPath::BranchMasksFor; with
  // location_offset, its preferred sections' list).
  int8_t location;
  int8_t sort_key;  // Sorts after the kind.
  uint8_t unknown_38[2];
  ItemUnlock unlock;
  // 1: a rival uses it at half its SP (RaceProgress::CheckItem); 1 and 3:
  // the race start's camera looks at its car first; 3: its rivals' rivals
  // are followed too; 4 or 5: an AI driver follows its preferred sections.
  i16_be race_kind;
  int8_t location_offset;
  uint8_t counts_owned;  // 1: counts for RaceEvent::FirstOwned.
  i16_be rivals[3];      // Item ids (added to the next stage); -1 ends.
  uint8_t unknown_98[2];
  EventCondition available;  // Items::Available's test.
  uint8_t ai_skill[40];  // An AI driver's skill source (AiSkillSource, game/ai_drivers.h).
  CarBuild build;        // Its car (Car::FromBuild).
  uint8_t unknown_2968[36];
};
GUEST_SIZE(ItemRecord, 3004);
GUEST_OFFSET(ItemRecord, build, 160);
GUEST_OFFSET(ItemRecord, category, 34);
GUEST_OFFSET(ItemRecord, location, 36);
GUEST_OFFSET(ItemRecord, unlock, 40);
GUEST_OFFSET(ItemRecord, race_kind, 88);
GUEST_OFFSET(ItemRecord, location_offset, 90);
GUEST_OFFSET(ItemRecord, rivals, 92);
GUEST_OFFSET(ItemRecord, available, 100);
GUEST_OFFSET(ItemRecord, ai_skill, 120);

// Asset 95's entries: a list ending at an entry whose first word is -1.
struct DataEntry20 {
  i32_be key_0;
  u32_be unknown_4;
  i32_be key_8;
  u32_be unknown_12[2];
};
GUEST_SIZE(DataEntry20, 20);

// Asset 96's entries: a list ending at an entry whose second word is -1.
struct DataEntry40 {
  u32_be unknown_0;
  i32_be end;
  u32_be unknown_8[8];
};
GUEST_SIZE(DataEntry40, 40);

// The eight 56-byte tables' entries: each list ends at an entry whose first
// word is -1.
struct DataEntry56 {
  i32_be first;
  u32_be unknown_4[13];
};
GUEST_SIZE(DataEntry56, 56);

// The table object (64 bytes).
struct DataTables {
  static constexpr uint32_t kItemCount = 400;

  u32_be serial;  // The last load's.
  u32_be loads_pending;
  u32_be item_count;
  u32_be block;  // All twelve tables, one after another.
  u32_be items;
  u32_be tables_56[8];  // Their asset ids at 0x82606BEC.
  u32_be table_20;      // Asset 95.
  u32_be table_40;      // Asset 96.
  u32_be table_84;      // Asset 84.
};
GUEST_SIZE(DataTables, 64);
GUEST_OFFSET(DataTables, items, 16);
GUEST_OFFSET(DataTables, table_20, 52);
constexpr uint32_t kDataTables = 0x826B5980;  // Holds the table object's address.

// DataTables::Item (sub_821172E0): an item's record by id (unchecked).
inline ItemRecord* DataItem(int32_t id) {
  const DataTables* tables = guest::At<DataTables>(*guest::At<u32_be>(kDataTables));
  return guest::Element<ItemRecord>(tables->items, uint32_t(id));
}

// DataTables::Init (sub_82116F18) and DataTables::Load (sub_821173A8)
// (data_tables.cpp), from the boot's set-up: the table object and its
// block made, then the twelve tables loaded into it.
void InitDataTables(guest::Guest& g);
void LoadDataTables(guest::Guest& g);
DataTables* TheDataTables();

// The lookups (unchecked): ItemRecords::Item (sub_82116F10), DataTables::Entry56
// (sub_821172F8: `table` 0 to 7), Entry20 and Entry40 (sub_82117378,
// sub_82117390), and Find20 (sub_82117318: the first entry with both keys,
// or -1).
ItemRecord* ItemRecordOf(uint32_t item);
DataEntry56* DataTableEntry56(uint32_t table, uint32_t entry);
DataEntry20* DataTableEntry20(uint32_t entry);
DataEntry40* DataTableEntry40(uint32_t entry);
int32_t FindDataEntry20(int32_t key_8, int32_t key_0);

}  // namespace game
