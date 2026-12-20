// Native career progress: the item tests the day's end runs,
// the 56-byte entries' tests, the picks, the prize stickers and the items'
// result tallies.

#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "base/integer_ops.h"
#include "base/settings.h"
#include "game/car_registry.h"
#include "game/c_runtime.h"
#include "game/career.h"
#include "game/car_spec.h"
#include "game/course_scenery.h"
#include "game/data_tables.h"
#include "game/guest_types.h"
#include "game/race_event.h"
#include "game/race_overlays.h"
#include "game/race_setup.h"
#include "game/race_world.h"
#include "game/save_data.h"
#include "renderer/buffers.h"


namespace {

using guest::AddressOf;
using guest::At;
using guest::Element;
using guest::Guest;
using guest::StackFrame;


}  // namespace

namespace game {

// --- The item tests ---

namespace {

ItemResult& ResultOf(SaveData* save, int32_t id) {
  return *Element<ItemResult>(AddressOf(save->item_results), uint32_t(id));
}

// A bit in a set of words in the save (unchecked; the bit's number picks the
// word).
guest::u32_be* WordOf(const void* bits, int32_t bit) {
  return Element<guest::u32_be>(AddressOf(bits), uint32_t(bit >> 5));
}
bool BitOf(const void* bits, int32_t bit) { return (*WordOf(bits, bit) & (1u << (bit & 31))) != 0; }
void SetBitOf(void* bits, int32_t bit) { *WordOf(bits, bit) |= 1u << (bit & 31); }

// Counts are signed halfwords, at most 999.
template <typename Count>
void CountUpTo999(Count& count) {
  const int32_t next = int32_t(int16_t(count)) + 1;
  count = int16_t(next < 999 ? next : 999);
}

// Whether some item of the level, the location and the kind was won.
bool AnyItemWon(uint16_t level, uint8_t location, uint8_t kind) {
  SaveData* save = SaveDataOf(0);
  for (int32_t id = 0; id < int32_t(DataTables::kItemCount); id++) {
    const ItemRecord* item = DataItem(id);
    if (uint16_t(item->unlock.level) == level && uint8_t(item->location) == location &&
        uint8_t(item->kind) == kind && ResultOf(save, id).wins != 0) {
      return true;
    }
  }
  return false;
}

constexpr int32_t kAnyLevel = -1;

// Whether every item of the level (any level for kAnyLevel) and the kind was
// won.
bool AllItemsWon(int32_t level, uint8_t kind) {
  SaveData* save = SaveDataOf(0);
  for (int32_t id = 0; id < int32_t(DataTables::kItemCount); id++) {
    const ItemRecord* item = DataItem(id);
    const bool counted = (level == kAnyLevel || uint16_t(item->unlock.level) == level) &&
                         uint8_t(item->kind) == kind;
    if (counted && ResultOf(save, id).wins == 0) {
      return false;
    }
  }
  return true;
}

}  // namespace

// Items::AllWon (sub_82110AB0): every item won once, but the kind 5 items and
// the level 4 kind 4 ones; never while the stats' +6000 is set. Each item is
// copied onto the original's 3,120-byte frame (+80) to read it.
bool ItemsAllWon(Guest& g, SaveData* save) {
  if (save->stats.unknown_6000 != 0) {
    return false;
  }
  StackFrame frame(g.ctx, 3120);
  const ItemRecord* copy = At<ItemRecord>(frame.Local(80));
  for (int32_t id = 0; id < int32_t(DataTables::kItemCount); id++) {
    renderer::Memcpy(g, AddressOf(copy), AddressOf(DataItem(id)), uint32_t(sizeof(ItemRecord)));  // memcpy
    const bool skipped =
        copy->kind == 5 || (copy->kind == 4 && uint16_t(copy->unlock.level) == 4);
    if (!skipped && ResultOf(save, id).wins == 0) {
      return false;
    }
  }
  return true;
}

// Items::Level1Kind3Won (sub_82111710): a level 1 kind 3 item of location 0
// won.
bool ItemsLevel1Kind3Won() { return AnyItemWon(1, 0, 3); }
// Items::Level2Kind3Won (sub_821117A8): a level 2 kind 3 item of location 1
// won.
bool ItemsLevel2Kind3Won() { return AnyItemWon(2, 1, 3); }
// Items::AllLevel1Kind3Won (sub_82111840)
bool ItemsAllLevel1Kind3Won() { return AllItemsWon(1, 3); }
// Items::AllLevel2Kind4Won (sub_821118D0)
bool ItemsAllLevel2Kind4Won() { return AllItemsWon(2, 4); }
// Items::AllLevel3Kind4Won (sub_82111960)
bool ItemsAllLevel3Kind4Won() { return AllItemsWon(3, 4); }
// Items::AllKind5Won (sub_821119F0)
bool ItemsAllKind5Won() { return AllItemsWon(kAnyLevel, 5); }

// --- 56-byte entries ---

namespace {

// The entry's second word: which routes, race modes and career stages it is
// for.
uint32_t AllowBits(const DataEntry56* entry) { return entry->unknown_4[0]; }

constexpr uint32_t kModeBits = 0x380;    // Bits 7 to 9: modes 0, 1 and the rest.
constexpr uint32_t kStageBits = 0x7C00;  // Bits 10 to 14: stages 0 to 4.

}  // namespace

// Entry56::Allows (sub_82111B38). With check_route, routes 14 to 19 need bits 0
// to 5 and route 48 bit 6 (other routes pass). An entry with any mode bit
// needs the mode's (mode 3 passes); one with any stage bit needs the stage's
// (stage 4 reads stage 3's bit). With no stage bits the answer is whether a
// route or mode bit was met.
bool Entry56Allows(const DataEntry56* entry, uint32_t mode, int32_t route, int32_t stage,
                   bool check_route) {
  if (entry->first == 4) {
    return false;
  }
  bool met = false;
  if (check_route) {
    uint32_t route_bit = 0;
    if (route == 48) {
      route_bit = 0x40;
    } else if (uint32_t(route - 14) <= 5) {
      route_bit = 1u << (route - 14);
    }
    if (route_bit != 0) {
      if ((AllowBits(entry) & route_bit) == 0) {
        return false;
      }
      met = true;
    }
  }
  const uint32_t bits = AllowBits(entry);
  if ((bits & kModeBits) != 0 && mode != 3) {
    const uint32_t mode_bit = mode == 0 ? 0x80 : mode == 1 ? 0x100 : 0x200;
    if ((bits & mode_bit) == 0) {
      return false;
    }
    met = true;
  }
  if ((bits & kStageBits) == 0) {
    return met;
  }
  const uint32_t stage_bit = stage == 4 ? 0x2000 : base::Bit(uint32_t(stage + 10));
  return (bits & stage_bit) != 0;
}

// --- Conditions ---

namespace {

int32_t ItemCount() {
  return int32_t(guest::At<DataTables>(*At<guest::u32_be>(kDataTables))->item_count);
}

// The save's bit `n` from its +117172 (unchecked).
bool SaveBitSet(SaveData* save, int32_t n) { return BitOf(save->unknown_117172, n); }

uint32_t EntryMark(SaveData* save, int32_t table, int32_t n) {
  return *Element<guest::u32_be>(AddressOf(save->entry_marks[table]), uint32_t(n));
}

int32_t Weekday(const SaveData* save) { return save->day % 7; }

enum class ItemsCounted { kKinds3To5, kKind2, kAll };

// The items won, of the kinds, of the stage bits' levels (when any are
// given). Each item is copied onto the original's frame (+80) to read it.
int32_t CountItemsWon(Guest& g, SaveData* save, uint32_t frame_at, ItemsCounted which,
                      uint32_t stage_bits) {
  const bool by_level = (stage_bits & kStageBits) != 0;
  const ItemRecord* copy = At<ItemRecord>(frame_at);
  int32_t won = 0;
  for (int32_t id = 0; id < ItemCount(); id++) {
    renderer::Memcpy(g, AddressOf(copy), AddressOf(DataItem(id)), uint32_t(sizeof(ItemRecord)));  // memcpy
    if (which == ItemsCounted::kKinds3To5 && copy->kind != 3 && copy->kind != 4 &&
        copy->kind != 5) {
      continue;
    }
    if (which == ItemsCounted::kKind2 && uint8_t(copy->kind) != 2) {
      continue;
    }
    if (by_level &&
        (base::Bit(uint32_t(int32_t(copy->unlock.level) + 9)) & stage_bits) == 0) {
      continue;
    }
    if (ResultOf(save, id).wins != 0) {
      won++;
    }
  }
  return won;
}

}  // namespace

bool CareerConditionMet(Guest& g, const CareerCondition* condition, int32_t source,
                        uint32_t stage_bits) {
  StackFrame frame(g.ctx, 3168);
  SaveData* save = SaveDataOf(0);
  const uint32_t kind = uint32_t(int32_t(condition->kind));
  if (kind > 9) {
    return false;
  }
  const int32_t n = condition->arg;
  if (n < 0) {
    return false;
  }
  switch (kind) {
    case 0:  // The item won.
      return ResultOf(save, n).wins > 0;
    case 1:  // The item never won.
      return ResultOf(save, n).wins == 0;
    case 2: {  // The item never raced.
      const ItemResult& result = ResultOf(save, n);
      return result.wins == 0 && result.unknown_0 == 0 && result.unknown_4 == 0;
    }
    case 3:  // A weekday after the argument's.
      return Weekday(save) > n;
    case 4:  // A weekday before it.
      return Weekday(save) < n;
    case 5:  // The save's bit set, or the entry mark at 2.
      if (source == -1 || uint32_t(source) >= 8) {
        return false;
      }
      return source == 0 ? SaveBitSet(save, n) : EntryMark(save, 5, n) == 2;
    case 6:  // The save's bit clear, or the entry mark not at 2.
      if (source == -1 || uint32_t(source) >= 8) {
        return false;
      }
      return source == 0 ? !SaveBitSet(save, n) : EntryMark(save, 6, n) != 2;
    case 7:  // At least `n` items of kinds 3 to 5 won.
      return CountItemsWon(g, save, frame.Local(80), ItemsCounted::kKinds3To5, stage_bits) >= n;
    case 8:  // Of kind 2.
      return CountItemsWon(g, save, frame.Local(80), ItemsCounted::kKind2, stage_bits) >= n;
    default:  // 9: of any kind.
      return CountItemsWon(g, save, frame.Local(80), ItemsCounted::kAll, stage_bits) >= n;
  }
}

// --- Rewards ---

namespace {

// A bit given: whether it is new (below 0 counts as new; nothing set).
bool GrantBit(void* bits, int32_t bit) {
  const bool fresh = bit < 0 || !BitOf(bits, bit);
  if (bit >= 0) {
    SetBitOf(bits, bit);
  }
  return fresh;
}
void SetBitIfValid(void* bits, int32_t bit) {
  if (bit >= 0) {
    SetBitOf(bits, bit);
  }
}

// The record notices' table for a reward (the hub shows them).
constexpr uint32_t kRewardNoticeTable = 8;

void PushRewardNotice(SaveData* save, int32_t entry) {
  SaveUnlock* notice = Element<SaveUnlock>(AddressOf(save->record_notices),
                                           uint32_t(save->record_notice_count));
  notice->shown = 0;
  notice->table = kRewardNoticeTable;
  notice->entry = entry;
  save->record_notice_count = save->record_notice_count + 1;
}

// The part kinds' first bits in the save's part unlock bits (+104552), by
// reward kind 0 to 37 (-1: not a part kind).
constexpr int16_t kPartFirstBit[38] = {
    0,   20,  34,  41,  48,  55,  62,  69,  76,  80,  84,  88,  95,  95,  95,  95,  108, 119, 130,
    141, 152, 170, 174, 178, 182, -1,  189, 389, 391, 395, 400, 404, 410, 415, 420, 425, 430, 435};

}  // namespace

// Rewards::Grant (sub_82114D88): the notice's bit set in the save's +119872
// (`notice` 0 or more); then the reward: kinds 0 to 37 a part's bit (`arg`
// from its kind's first bit; kinds 0, 1, 12 to 15 and 20 set more bits after
// it; 25 the fixed bits 187 and 188), 38 a car (arg's bit in the car unlock
// bits), 39 only the notice, 40 and 41 a bit in +104672 or +104700. A new bit
// (or kind 39) adds a record notice of table 8 for `notice`.
void RewardsGrant(SaveData* save, int32_t notice, uint32_t kind, int32_t arg) {
  if (notice >= 0) {
    SetBitOf(save->unknown_119872, notice);
  }
  if (kind > 41) {
    return;
  }
  void* parts = save->unknown_104552;
  bool fresh = false;
  switch (kind) {
    case 25:
      fresh = !BitOf(parts, 187);
      SetBitOf(parts, 187);
      SetBitOf(parts, 188);
      break;
    case 38:  // A car: only a new one is noted. An addon car's unlock is kept by key.
      if (IsAddonCar(arg)) {
        if (CarUnlocked(save, arg)) {
          return;
        }
        UnlockCar(save, arg);
        fresh = true;
        break;
      }
      if (arg >= 0 && BitOf(&save->car_unlocks, arg)) {
        return;
      }
      SetBitIfValid(&save->car_unlocks, arg);
      fresh = true;
      break;
    case 39:
      fresh = true;
      break;
    case 40:
      fresh = GrantBit(save->unknown_104672, arg);
      break;
    case 41:
      fresh = GrantBit(save->unknown_104700, arg);
      break;
    default:
      fresh = GrantBit(parts, arg + kPartFirstBit[kind]);
      if (kind == 0) {
        SetBitIfValid(parts, arg + 10);
      } else if (kind == 1) {
        SetBitIfValid(parts, arg + 27);
      } else if (kind >= 12 && kind <= 15) {
        SetBitIfValid(parts, arg + 99);
        SetBitIfValid(parts, arg + 103);
      } else if (kind == 20) {
        SetBitIfValid(parts, arg + 158);
      }
      break;
  }
  if (fresh) {
    PushRewardNotice(save, notice);
  }
}

// --- Picks ---

// Pick::IsSpecial (sub_82111538): the pick's first entry of kind 5 with a
// number from 17 to 70, or (when the first isn't kind 5) its second of kind 3
// with a number 4 or 5.
bool PickIsSpecial(const SaveEntry& first, const SaveEntry& second) {
  if (first.unknown_0 == 5) {
    const int16_t number = int16_t(uint16_t(first.unknown_4));
    return number >= 17 && number < 71;
  }
  if (second.unknown_0 == 3) {
    const int16_t number = int16_t(uint16_t(second.unknown_4));
    return number >= 4 && number < 6;
  }
  return false;
}

// Career::AddRivalWin (sub_82111650): a win over the rival item `id` (none
// for -1): the stats' races and the mode's rival wins (at most 9,999 each),
// the item's rival wins (at most 999). The original also builds the item's
// opponent record (ItemResults::Ref) and never reads it.
void CareerAddRivalWin(SaveData* save, int32_t id) {
  if (id == -1) {
    return;
  }
  SaveStats* stats = &save->stats;
  StatModeCount* mode = Element<StatModeCount>(AddressOf(stats->modes), uint32_t(save->mode));
  if (stats->race_count < 9999) {
    stats->race_count = int16_t(stats->race_count + 1);
  }
  if (mode->rival_wins < 9999) {
    mode->rival_wins = int16_t(mode->rival_wins + 1);
  }
  CountUpTo999(ResultOf(save, id).unknown_6);
}

// Career::PickFromCar (sub_82115E40): the pick made from the selected garage
// car: kind 4 with its option byte 1, then kind 3 with its car id's remainder
// by 4; then copied to the save's second pick (+28).
void CareerPickFromCar(SaveData* save) {
  const Car* car = At<Car>(AddressOf(save->garage.Selected().car));
  save->entries_12[0].unknown_0 = 4;
  save->entries_12[0].unknown_4 = uint16_t(int16_t(int8_t(car->options.bytes[1])));
  save->entries_12[0].unknown_6 = 1;
  save->entries_12[1].unknown_0 = 3;
  save->entries_12[1].unknown_4 = uint16_t(int16_t(int32_t(uint32_t(car->car_id)) % 4));
  save->entries_12[1].unknown_6 = 1;
  save->unknown_8 = 0;
  // The 20 bytes from +8 (the pick) to +28.
  std::memcpy(&save->unknown_28, &save->unknown_8, 20);
}

// --- Cars ---

// Car::SpecValue (sub_821103D8): the value in the car's spec.
uint32_t CarSpecValue(const Car* car) { return CarSpecOf(car->car_id)->block2.value; }

// --- Prize stickers ---

// The car's 40 decals as eight groups of five slots.
constexpr int32_t kDecalGroups = 8;
constexpr int32_t kDecalSlots = 5;
// Images 61 to 198 are the prize stickers.
constexpr int32_t kFirstPrizeSticker = 61;
constexpr int32_t kPrizeStickers = 138;

// Decal::IsPrizeSticker (sub_820CC228)
bool IsPrizeSticker(const Decal* decal) {
  return decal->image >= kFirstPrizeSticker &&
         decal->image < kFirstPrizeSticker + kPrizeStickers;
}

// Decals::At (sub_820CC448): a group's decal by slot (slots past 4 read slot
// 4); for a group past 7, the decals themselves.
Decal* DecalAt(Decal* decals, uint32_t group, int32_t slot) {
  if (group >= uint32_t(kDecalGroups)) {
    return decals;
  }
  const int32_t clamped = slot < kDecalSlots ? slot : kDecalSlots - 1;
  return Element<Decal>(AddressOf(decals), uint32_t(int32_t(group) * kDecalSlots + clamped));
}

// Decals::CountPrizeStickers (sub_820CC520): the different prize stickers on
// the decals, every slot for -1, else the slot in each group (past 4 slot 4).
int32_t CountPrizeStickers(const Decal* decals, int32_t slot) {
  bool seen[kPrizeStickers] = {};
  auto note = [&](const Decal* decal) {
    if (IsPrizeSticker(decal)) {
      seen[decal->image - kFirstPrizeSticker] = true;
    }
  };
  Decal* first = const_cast<Decal*>(decals);
  for (int32_t group = 0; group < kDecalGroups; group++) {
    if (slot == -1) {
      for (int32_t s = 0; s < kDecalSlots; s++) {
        note(DecalAt(first, uint32_t(group), s));
      }
    } else {
      note(DecalAt(first, uint32_t(group), slot));
    }
  }
  int32_t count = 0;
  for (bool s : seen) {
    count += s ? 1 : 0;
  }
  return count;
}

// --- The items' result tallies ---

namespace {

// ItemResults::Ref (sub_820F2988, shared, recompiled): the opponent record of
// an item, built on the caller's frame.
const RaceOpponent* OpponentRecord(Guest& g, uint32_t out, SaveData* save, int32_t id) {
  ItemResultsRef(g, At<RaceOpponent>(out), save, id);
  return At<RaceOpponent>(out);
}

}  // namespace

// ItemResults::AddOutcome3, AddLoss and AddWin (sub_82114BD8, sub_82114C68,
// sub_82114CF8): the stats' result against the item in the save's mode, then
// the item's own tally (at most 999). The opponent record sits on the
// original's 128-byte frame (+80).
void ItemResultsAddOutcome3(Guest& g, SaveData* save, int32_t id) {
  StackFrame frame(g.ctx, 128);
  StatsAddOutcome3(&save->stats, OpponentRecord(g, frame.Local(80), save, id), int32_t(save->mode));
  CountUpTo999(ResultOf(save, id).unknown_4);
}
void ItemResultsAddLoss(Guest& g, SaveData* save, int32_t id) {
  StackFrame frame(g.ctx, 128);
  StatsAddLoss(&save->stats, OpponentRecord(g, frame.Local(80), save, id), int32_t(save->mode));
  CountUpTo999(ResultOf(save, id).unknown_0);  // The losses against it.
}
void ItemResultsAddWin(Guest& g, SaveData* save, int32_t id) {
  StackFrame frame(g.ctx, 128);
  StatsAddWin(&save->stats, OpponentRecord(g, frame.Local(80), save, id), int32_t(save->mode));
  CountUpTo999(ResultOf(save, id).wins);
}

// --- The last results and the day log ---

namespace {

ResultRecord* ResultAt(StatRecords* results, int32_t i) {
  return Element<ResultRecord>(AddressOf(results->results), uint32_t(i));
}

}  // namespace

// Results::AllCourseVariantAre (sub_821106C0): a full set of 15 whose course
// variants are all `variant`.
bool ResultsAllCourseVariantAre(StatRecords* results, int32_t variant) {
  const int32_t count = results->count;
  for (int32_t i = 0; i < count; i++) {
    if (ResultAt(results, i)->course_variant != variant) {
      return false;
    }
  }
  return count == 15;
}

// ResultRecord::Fill (sub_821107C0): from the race's last entry (the
// player's): its first part's hits, mean, braking and +964, its other parts'
// +4, whether it won, the racer's car and the race's course variant.
void ResultRecordFill(ResultRecord* record, RaceData* race) {
  const RaceEntry* entry = RaceEntriesAt(&race->entries, -1);
  const RaceEntryPart& part = entry->parts[0];
  record->track_hits = int32_t(uint32_t(part.track_hits));
  record->car_hits = int32_t(uint32_t(part.car_hits));
  record->unknown_8 = part.unknown_792;
  record->unknown_12 = part.unknown_796;
  // The part's first word is its racer's record.
  const RacerRecord* racer =
      Element<RacerRecord>(AddressOf(race->racers.records), uint32_t(part.unknown_0));
  record->car_id = int32_t(uint32_t(racer->car.car_id));
  record->won = entry->unknown_3924 == 1 ? 1 : 0;
  for (int32_t i = 0; i < 3; i++) {
    record->unknown_20[i] = int32_t(uint32_t(entry->parts[i + 1].unknown_4));
  }
  record->unknown_44 = int16_t(uint16_t(part.unknown_964));
  record->braked = part.braked;
  record->course_variant = race->course_variant;
}

// Results::Push (sub_82111F58): the records moved down one (the 15th dropped),
// the race's result filled in first; at most 15 counted.
void ResultsPush(Guest& g, StatRecords* results, RaceData* race) {
  for (int32_t i = 14; i > 0; i--) {
    renderer::Memcpy(g, AddressOf(ResultAt(results, i)), AddressOf(ResultAt(results, i - 1)),
           uint32_t(sizeof(ResultRecord)));  // memcpy
  }
  ResultRecordFill(ResultAt(results, 0), race);
  if (results->count < 15) {
    results->count = results->count + 1;
  }
}

// DayLog::Push (sub_82111FB8): the days moved down one (the tenth dropped),
// the stats' day first: its races, the distance and its +18; at most 10
// counted.
void DayLogPush(DayLog* log, const SaveStats* stats) {
  for (int32_t i = 9; i > 0; i--) {
    log->days[i] = log->days[i - 1];
  }
  log->days[0].races = int16_t(stats->day_block.races);
  log->days[0].unknown_4 = stats->distance_4860;
  log->days[0].unknown_8 = int16_t(stats->day_block.unknown_18);
  if (log->count < 10) {
    log->count = log->count + 1;
  }
}

// Stats::StartDay (sub_82112018): the week cleared unless `keep_week`; the day
// logged, then its records, distance, streaks and day sums cleared.
void StatsStartDay(Guest& g, SaveStats* stats, bool keep_week) {
  if (!keep_week) {
    game::crt::FillMemory(guest::AddressOf(&stats->week), 0u, uint32_t(sizeof(ResultCounter)));  // memset
    stats->unknown_4888[0] = 0.0f;
    stats->unknown_4888[1] = 0.0f;
    stats->unknown_4896 = 0;
    stats->unknown_4900 = 0;
    stats->unknown_4912 = 0;
    stats->unknown_4908 = 0;
    stats->week_kind1_wins = 0;
    stats->unknown_4918 = 0;
    stats->week_kind4_losses = 0;
    stats->week_kind5_losses = 0;
  }
  DayLogPush(&stats->day_log, stats);
  // The day block up to its streaks.
  game::crt::FillMemory(guest::AddressOf(&stats->day_block), 0u, uint32_t(offsetof(DayResults, win_streak)));  // memset
  stats->distance_4860 = 0.0f;
  stats->day_block.best_streak = 0;
  stats->day_block.win_streak = 0;
  stats->day_block.unknown_4832 = 0;
  stats->win_streak = 0;
  stats->loss_streak = 0;
  stats->unknown_5960 = 0;
  stats->unknown_5964 = 0;
  stats->unknown_5952 = 0;
  stats->unknown_5956 = 1;
}

namespace {

// One value folded into a mean as a mean of its own (RunningMean::Add then
// Merge), built at `record` (the callers' frames' +80, as the originals).
void FoldIntoMean(Guest& g, StatPair* pair, float value, uint32_t record) {
  RunningMean* one = At<RunningMean>(record);
  one->mean = 0.0f;
  one->count = 0;
  race_setup::RunningMeanAdd(g, one, double(value), 1);
  RunningMeanMerge(g, At<RunningMean>(AddressOf(pair)), one->mean, one->count);
}

}  // namespace

// Stats::CloseDay (sub_821139E8): a day counted (at most 9,999) and the day's
// three values folded into the stats' means.
void StatsCloseDay(Guest& g, SaveStats* stats) {
  StackFrame frame(g.ctx, 128);  // The original's frame: the mean at +80, Merge's spill.
  if (stats->days_closed < 9999) {
    stats->days_closed = int16_t(stats->days_closed + 1);
  }
  FoldIntoMean(g, &stats->pairs_5880[7], float(int32_t(stats->unknown_5960)), frame.Local(80));
  FoldIntoMean(g, &stats->pairs_5880[8], float(int32_t(stats->unknown_5964)), frame.Local(80));
  const int32_t hundredths = int32_t(uint32_t(int32_t(stats->unknown_5952)) * 100u);
  FoldIntoMean(g, &stats->pairs_5880[6],
               float(base::Divide(hundredths, int32_t(uint32_t(stats->unknown_5956)))), frame.Local(80));
}

// --- A race's result ---

namespace {

constexpr float kNitrousUsed = 100.0f;           // 0x82002A10
constexpr float kPerTwelveThousand = 1.0f / 12000.0f;  // 0x82008240
constexpr float kMetersToKm = 0.001f;             // 0x820029B0

// The race modes whose results count (2 and 3).
bool ResultsCount(const RaceData* race) { return uint32_t(race->race_mode) - 2 <= 1; }

}  // namespace

// Stats::AddRaceResult (sub_82115310): for races of modes 2 and 3, the
// player's entry (the last) and its first part go into the week's and the
// stats' records and means and the last results; then each opponent item in
// the entry's parts gets the win, loss or outcome 3. Beating a kind 5 item
// sets the stats' +6000. Items are copied onto the original's 3,184-byte
// frame (+96) to read them.
void StatsAddRaceResult(Guest& g, SaveData* save, RaceData* race) {
  StackFrame frame(g.ctx, 3184);
  const RaceEntry* entry = RaceEntriesAt(&race->entries, -1);
  const RaceEntryPart& part = entry->parts[0];
  SaveStats* stats = &save->stats;
  if (ResultsCount(race)) {
    stats->unknown_4900 = part.hit_hard;
    stats->unknown_4912 = stats->unknown_4912 + part.track_hits;
    stats->unknown_4908 = stats->unknown_4908 + part.car_hits;
    const float top_speed = part.top_speed;
    const float week_best = stats->unknown_4888[0];
    stats->unknown_4888[0] = week_best >= top_speed ? week_best : top_speed;
    const float best = stats->unknown_5976;
    stats->unknown_5976 = best < top_speed ? top_speed : best;

    StatsMergeMeans(g, stats, part.unknown_792, int32_t(uint32_t(part.unknown_796)));
    FoldIntoMean(g, &stats->pairs_5880[0], float(int32_t(uint32_t(part.track_hits))),
                 frame.Local(80));
    FoldIntoMean(g, &stats->pairs_5880[1], float(int32_t(uint32_t(part.car_hits))),
                 frame.Local(80));
    FoldIntoMean(g, &stats->pairs_5880[4], part.distance, frame.Local(80));
    stats->distance_5988 = float(part.distance) + float(stats->distance_5988);
    FoldIntoMean(g, &stats->pairs_5880[5], part.nitrous_ticks != 0 ? kNitrousUsed : 0.0f,
                 frame.Local(80));
    if (stats->unknown_5996 < part.time_count) {
      stats->unknown_5996 = part.time_count;
    }
    ResultsPush(g, &stats->records, race);

    if (race->stages.StageAt(-1).unknown_0 == 0) {
      const float value = entry->unknown_3920 == 3
                              ? 0.0f
                              : float(int32_t(uint32_t(part.unknown_784))) * kPerTwelveThousand;
      FoldIntoMean(g, &stats->pairs_5880[2], value, frame.Local(80));
      const float scaled = part.route_distance * kMetersToKm;
      const float best_5980 = stats->unknown_5980;
      stats->unknown_5980 = best_5980 < scaled ? scaled : best_5980;
      const float best_5984 = stats->unknown_5984;
      stats->unknown_5984 = best_5984 < scaled ? scaled : best_5984;
    }
  }
  if (!ResultsCount(race)) {
    return;
  }
  const ItemRecord* copy = At<ItemRecord>(frame.Local(96));
  for (const RaceEntryPart& racer : entry->parts) {
    const int32_t id = int32_t(uint32_t(racer.unknown_4));  // The opponent's item, -1 none.
    if (id == -1) {
      continue;
    }
    if (entry->unknown_3924 == 1) {
      ItemResultsAddWin(g, save, id);
      renderer::Memcpy(g, AddressOf(copy), AddressOf(DataItem(id)), uint32_t(sizeof(ItemRecord)));  // memcpy
      if (uint8_t(copy->kind) == 5) {
        stats->unknown_6000 = 1;
      }
    } else if (entry->unknown_3924 == 3) {
      ItemResultsAddOutcome3(g, save, id);
    } else {
      ItemResultsAddLoss(g, save, id);
      if (entry->unknown_3920 == 3) {
        StatModeCount* mode = Element<StatModeCount>(AddressOf(stats->modes), uint32_t(save->mode));
        if (stats->unknown_18 < 9999) {
          stats->unknown_18 = int16_t(stats->unknown_18 + 1);
        }
        if (mode->unknown_8 < 9999) {
          mode->unknown_8 = int16_t(mode->unknown_8 + 1);
        }
      }
    }
  }
}

// --- The day's end ---

namespace {

// DataTables::Entry56 (sub_821172F8): a 56-byte table's entry.
const DataEntry56* Entry56(Guest& g, int32_t table, int32_t entry) {
  return DataTableEntry56(table, entry);
}

}  // namespace

// Progress::TablesDoneAtLeast (sub_82110B58): whether the entries of the
// 56-byte tables 2 to 7 marked done (2) make at least `percent` of them.
bool ProgressTablesDoneAtLeast(Guest& g, SaveData* save, int32_t percent) {
  int32_t done = 0;
  int32_t total = 0;
  for (int32_t table = 2; table < 8; table++) {
    for (int32_t entry = 0; Entry56(g, table, entry)->first != -1; entry++) {
      total++;
      if (EntryMark(save, table, entry) == 2) {
        done++;
      }
    }
  }
  return base::Divide(int32_t(uint32_t(done) * 100u), total) >= percent;
}

// --- Unlocks and rewards ---

namespace {

// Up to three conditions (a kind or an argument of -1 ends the list): met
// when one is met, or with `needs_all` when all are. An empty list: `none_met`.
// `source` is Condition::Test's (the entry's table for the event's lists).
bool ConditionsMet(Guest& g, const CareerCondition* conditions, bool needs_all, int32_t source,
                   uint32_t stage_bits, bool none_met) {
  for (int i = 0; i < 3; i++) {
    const CareerCondition* condition = &conditions[i];
    if (condition->kind == -1 || condition->arg == -1) {
      return i == 0 ? none_met : needs_all;
    }
    const bool met = CareerConditionMet(g, condition, source, stage_bits);
    if (met && !needs_all) {
      return true;
    }
    if (!met && needs_all) {
      return false;
    }
  }
  return needs_all;
}

// An entry's conditions: three pairs at +24, all needed when +20 is nonzero.
const CareerCondition* EntryConditions(const DataEntry56* entry) {
  return At<CareerCondition>(AddressOf(&entry->unknown_4[5]));
}
bool EntryNeedsAll(const DataEntry56* entry) { return entry->unknown_4[4] != 0; }

// Table 0's entry `n` unlocked (the save's +117172 bits) and listed for
// today's event.
void UnlockForEvent(SaveData* save, int32_t n) {
  SetBitOf(save->unknown_117172, n);
  SaveUnlock* unlock =
      Element<SaveUnlock>(AddressOf(save->unlocks), uint32_t(save->unknown_117168));
  unlock->shown = 0;
  unlock->table = 0;
  unlock->entry = n;
  save->unknown_117168 = save->unknown_117168 + 1;
}

// The table 0 entries not unlocked yet (the save's +117172 bits; first word 4
// never) that `allows` passes and whose conditions are met (their +20 nonzero:
// all three; an empty list is met) are unlocked and listed for today's event.
template <typename Allows>
void UnlockTable0(Guest& g, SaveData* save, Allows allows) {
  for (int32_t n = 0;; n++) {
    const DataEntry56* entry = Entry56(g, 0, n);
    if (entry->first == -1) {
      return;
    }
    if (entry->first == 4 || BitOf(save->unknown_117172, n) || !allows(entry)) {
      continue;
    }
    const CareerCondition* conditions = At<CareerCondition>(AddressOf(&entry->unknown_4[5]));
    if (!ConditionsMet(g, conditions, entry->unknown_4[4] != 0, 0, 0, true)) {
      continue;
    }
    UnlockForEvent(save, n);
  }
}

// The rewards (asset 96's entries, up to one whose first condition's kind is
// -1) not granted yet (the save's +119872 bits) whose conditions are met (+12
// nonzero: all three; an empty list never; the entry's first word limits the
// item counts' levels) are granted: kind +4, argument +8.
void GrantRewards(Guest& g, SaveData* save) {
  for (int32_t n = 0;; n++) {
    const DataEntry40* reward = DataTableEntry40(n);  // DataTables::Entry40
    const CareerCondition* conditions = At<CareerCondition>(AddressOf(&reward->unknown_8[2]));
    if (conditions[0].kind == -1) {
      return;
    }
    if (BitOf(save->unknown_119872, n)) {
      continue;
    }
    if (ConditionsMet(g, conditions, reward->unknown_8[1] != 0, 0, reward->unknown_0, false)) {
      RewardsGrant(save, n, uint32_t(int32_t(reward->end)), int32_t(uint32_t(reward->unknown_8[0])));
    }
  }
}

}  // namespace

// Progress::CheckUnlocks (sub_82116418): the table 0 entries for the career
// stage unlocked (allow bit 0x40; with any of the stage bits 10 to 14, the
// stage's, stage 4 testing stage 3's as Entry56::Allows does), then the
// rewards granted.
void ProgressCheckUnlocks(Guest& g, SaveData* save) {
  UnlockTable0(g, save, [&](const DataEntry56* entry) {
    const uint32_t stage = CareerStage(save);
    const uint32_t bits = AllowBits(entry);
    if ((bits & 0x40) == 0) {
      return false;
    }
    if ((bits & kStageBits) == 0) {
      return true;
    }
    if (stage == 4) {
      return (bits & 0x2000) != 0;
    }
    return (bits & (1u << (stage + 10))) != 0;
  });
  GrantRewards(g, save);
}

// Progress::AfterRace (sub_821166F0): the race's free run counts and two of
// its words added to the stats; the table 0 entries for the route, the race
// mode and the stage unlocked; the rewards granted; then the first career flag
// not set yet (SaveData::FirstUnsetFlag) is set when its items are won, with
// the locations it opens. Returns the event that brings (2 to 8), or -1.
int32_t ProgressAfterRace(Guest& g, SaveData* save) {
  constexpr uint32_t kNoRoute = 48;
  RaceData* race = At<RaceData>(*At<u32_be>(kRaceDataPointer));
  SaveStats& stats = save->stats;
  stats.unknown_5952 = int32_t(uint32_t(stats.unknown_5952) + race->free_run_slow_ticks);
  stats.unknown_5956 = uint32_t(stats.unknown_5956) + race->free_run_ticks;
  stats.unknown_5960 = int32_t(uint32_t(stats.unknown_5960) + race->unknown_827864[0]);
  stats.unknown_5964 = int32_t(uint32_t(int32_t(race->unknown_827864[1]) / 50) + uint32_t(stats.unknown_5964));

  // The route the entries are tested for: the next event's, else (none) the
  // last one's when the race's camera flag 0x10 is set.
  int32_t route = int32_t(save->unknown_6112);
  if (route == int32_t(kNoRoute)) {
    route = (race->camera_flags & 0x10) != 0 ? int32_t(save->unknown_6108) : int32_t(kNoRoute);
  }
  UnlockTable0(g, save, [&](const DataEntry56* entry) {
    return Entry56Allows(entry, save->mode, route, int32_t(CareerStage(save)), true);
  });
  GrantRewards(g, save);

  int32_t event = -1;
  switch (uint32_t(SaveDataFirstUnsetFlag(*save))) {
    case 0:
      if (ItemsLevel1Kind3Won()) {
        save->bits_6092 = save->bits_6092 | 1u;
        for (int32_t location : {4, 19, 20}) {
          LocationsUnlock(save, location);
        }
        for (int32_t location : {12, 18}) {
          LocationsUnlock2(save, location);
        }
        event = 2;
      }
      break;
    case 1:
      if (ItemsAllLevel1Kind3Won()) {
        save->bits_6092 = save->bits_6092 | 2u;
        for (int32_t location : {2, 3, 15, 16, 17, 18}) {
          LocationsUnlock(save, location);
        }
        for (int32_t location : {4, 5, 6, 7, 16, 17}) {
          LocationsUnlock2(save, location);
        }
        event = 3;
      }
      break;
    case 2:
      if (ItemsLevel2Kind3Won()) {
        save->bits_6092 = save->bits_6092 | 4u;
        for (int32_t location : {5, 21, 22}) {
          LocationsUnlock(save, location);
        }
        for (int32_t location : {13, 19}) {
          LocationsUnlock2(save, location);
        }
        event = 4;
      }
      break;
    case 3:
      if (ItemsAllLevel2Kind4Won()) {
        save->bits_6092 = save->bits_6092 | 8u;
        event = 5;
      }
      break;
    case 4:
      if (ItemsAllLevel3Kind4Won()) {
        save->bits_6092 = save->bits_6092 | 16u;
        event = 6;
      }
      break;
    case 5:
      if (ItemsAllKind5Won()) {
        save->bits_6092 = save->bits_6092 | 32u;
        event = 8;
      }
      break;
    default:
      break;
  }

  // The next event's route becomes the last one's.
  if (save->unknown_6112 != kNoRoute) {
    save->unknown_6108 = save->unknown_6112;
    save->unknown_6112 = kNoRoute;
  }
  return event;
}

// Career::NextDay (sub_82116C58): the day counted, each garage car a day
// older, the save's +109592 cleared, the day closed, the next pick made
// (Career::PickNext) and the next day started (the week kept but
// on every seventh day).
void CareerNextDay(Guest& g, SaveData* save) {
  StackFrame frame(g.ctx, 112);  // The original's frame, where Stats::CloseDay's sits below.
  save->day = save->day + 1;
  for (uint32_t i = 0; i < uint32_t(int32_t(save->garage.list.count)); i++) {
    SavedCar& car = save->garage.CarAt(i);
    car.days_owned = car.days_owned + 1;
  }
  save->unknown_109592 = 0;
  StatsCloseDay(g, &save->stats);
  CareerPickNext(g, save, false);
  StatsStartDay(g, &save->stats, save->day % 7 != 0);
}

// --- The event's set up ---

namespace {

constexpr int32_t kFirstLocationRoute = 14;  // Routes 14 to 19: the six locations.
constexpr int32_t kLocationCount = 6;
constexpr int32_t kKindCount = 13;           // Entries' first words 0 to 12.
constexpr int32_t kFoundPerCell = 192;
constexpr int32_t kListedPerLocation = 8;

// An entry found for a location's list: its table and number.
struct FoundEntry {
  i32_be table;
  i32_be entry;
};
GUEST_SIZE(FoundEntry, 8);

// Career::SetUpEvent's frame (the original's 121,200 bytes, records at its
// offsets).
struct SetUpEventFrame {
  uint8_t linkage[80];
  u32_be route_mask[2];  // Routes 14 to 19; +80 becomes Event::Make's -1.
  uint8_t unknown_88[8];
  i32_be picks_per_kind[kKindCount];  // How many of each kind a list takes.
  uint8_t unknown_148[12];
  i32_be found_counts[kKindCount][kLocationCount];
  uint8_t unknown_472[8];
  i32_be taken[200];  // The found entries already listed (one kind, one location).
  FoundEntry found[kKindCount][kLocationCount][kFoundPerCell];
  uint8_t unknown_121088[112];
};
GUEST_SIZE(SetUpEventFrame, 121200);
GUEST_OFFSET(SetUpEventFrame, route_mask, 80);
GUEST_OFFSET(SetUpEventFrame, picks_per_kind, 96);
GUEST_OFFSET(SetUpEventFrame, found_counts, 160);
GUEST_OFFSET(SetUpEventFrame, taken, 480);
GUEST_OFFSET(SetUpEventFrame, found, 1280);

// The caller's parameter area, where the original keeps its mode and route
// (Event::Make reads them through pointers).
struct SetUpEventParameters {
  uint8_t unknown_0[28];
  i32_be mode;
  uint8_t unknown_32[4];
  i32_be route;
};
GUEST_OFFSET(SetUpEventParameters, mode, 28);
GUEST_OFFSET(SetUpEventParameters, route, 36);
GUEST_SIZE(SetUpEventParameters, 40);

// Word `n` of a frame table, indexed without bounds as the game does.
i32_be* FrameWord(const void* table, int32_t n) {
  return Element<i32_be>(AddressOf(table), uint32_t(n));
}

// An entry marked done (2) is left off the lists, but for first words 3 and
// 5 and up.
bool HiddenFromLists(SaveData* save, int32_t table, int32_t n, int32_t first) {
  if (EntryMark(save, table, n) != 2) {
    return false;
  }
  return first == 0 || first == 1 || first == 2 || first == 4;
}

// The entry added to its kind's found list for the location.
void AddFound(SetUpEventFrame* frame, int32_t first, int32_t route, int32_t table, int32_t n) {
  const int32_t cell = int32_t(uint32_t(first) * 6u + uint32_t(route - kFirstLocationRoute));
  i32_be* count = FrameWord(frame->found_counts, cell);
  const int32_t index = int32_t(uint32_t(cell) * uint32_t(kFoundPerCell) + uint32_t(int32_t(*count)));
  *count = int32_t(*count) + 1;
  FoundEntry* found = Element<FoundEntry>(AddressOf(frame->found), uint32_t(index));
  found->table = table;
  found->entry = n;
}

// The table 0 entries not unlocked yet that today's mode and route allow
// (entries with the 0x40 bit and no route bits never) whose conditions are
// met: unlocked and listed for the event.
void UnlockForRoute(Guest& g, SaveData* save) {
  for (int32_t n = 0;; n++) {
    if (BitOf(save->unknown_117172, n)) {
      continue;
    }
    const DataEntry56* entry = Entry56(g, 0, n);
    if (entry->first == -1) {
      return;
    }
    const uint32_t bits = AllowBits(entry);
    if ((bits & 0x40) != 0 && (bits & 0x3F) == 0) {
      continue;
    }
    if (!Entry56Allows(entry, save->mode, int32_t(save->unknown_6108), int32_t(CareerStage(save)),
                       true)) {
      continue;
    }
    if (ConditionsMet(g, EntryConditions(entry), EntryNeedsAll(entry), 0, 0, true)) {
      UnlockForEvent(save, n);
    }
  }
}

// Table 1's entries for each location: those not hidden that the mode, the
// location's route and the stage allow and whose conditions are met.
void FindTable1Entries(Guest& g, SaveData* save, SetUpEventFrame* frame) {
  for (int32_t route = kFirstLocationRoute; route < kFirstLocationRoute + kLocationCount; route++) {
    int32_t n = 0;
    for (const DataEntry56* entry = Entry56(g, 1, 0); entry->first != -1;
         entry = Entry56(g, 1, ++n)) {
      if (HiddenFromLists(save, 1, n, entry->first)) {
        continue;
      }
      if (!Entry56Allows(entry, save->mode, route, int32_t(CareerStage(save)), true)) {
        continue;
      }
      if (ConditionsMet(g, EntryConditions(entry), EntryNeedsAll(entry), 1, 0, true)) {
        AddFound(frame, entry->first, route, 1, n);
      }
    }
  }
}

// Tables 2 to 7, one per location: the entries not hidden (first word 4
// never) that the mode and the stage allow (an entry needs a mode or stage
// bit met) and whose conditions are met (tested with the table's number).
void FindLocationTableEntries(Guest& g, SaveData* save, SetUpEventFrame* frame) {
  for (int32_t route = kFirstLocationRoute; route < kFirstLocationRoute + kLocationCount; route++) {
    const int32_t table = route - 12;
    int32_t n = 0;
    for (const DataEntry56* entry = Entry56(g, table, 0); entry->first != -1;
         entry = Entry56(g, table, ++n)) {
      if (HiddenFromLists(save, table, n, entry->first)) {
        continue;
      }
      if (!Entry56Allows(entry, save->mode, route, int32_t(CareerStage(save)), false)) {
        continue;
      }
      if (ConditionsMet(g, EntryConditions(entry), EntryNeedsAll(entry), table, 0, true)) {
        AddFound(frame, entry->first, route, table, n);
      }
    }
  }
}

// Each location's list: up to eight entries, by kind (first word 0: 2, 1: 4,
// 2: 2, 3: 8, the rest 1, each at most as many as were found), drawn at
// random (rand) from the kind's found entries without repeats.
void FillLocationLists(Guest& g, SaveData* save, SetUpEventFrame* frame) {
  static constexpr int32_t kPicksPerKind[kKindCount] = {2, 4, 2, 8};
  for (int32_t kind = 0; kind < kKindCount; kind++) {
    frame->picks_per_kind[kind] = kPicksPerKind[kind];
  }
  for (int32_t location = 0; location < kLocationCount; location++) {
    SaveLocationRecord& list = save->locations[location];
    int32_t listed = 0;
    for (int32_t kind = 0; kind < kKindCount; kind++) {
      const int32_t found = frame->found_counts[kind][location];
      if (found == 0) {
        continue;
      }
      const int32_t limit = frame->picks_per_kind[kind];
      const int32_t picks = found > limit ? limit : found;
      for (i32_be& taken : frame->taken) {
        taken = 0;
      }
      // At least one is drawn (the count is tested after each draw).
      int32_t drawn = 0;
      while (listed < kListedPerLocation) {
        int32_t pick;
        do {
          pick = game::Random() % found;  // rand
        } while (*FrameWord(frame->taken, pick) != 0);
        *FrameWord(frame->taken, pick) = 1;
        const FoundEntry* entry = Element<FoundEntry>(
            AddressOf(frame->found[kind][location]), uint32_t(pick));
        SaveLocationEntry* slot =
            Element<SaveLocationEntry>(AddressOf(list.entries), uint32_t(list.count));
        slot->unknown_0 = 0;
        slot->table = uint32_t(int32_t(entry->table));
        slot->entry = entry->entry;
        list.count = list.count + 1;
        drawn++;
        listed++;
        if (drawn >= picks) {
          break;
        }
      }
    }
  }
}

}  // namespace

// Career::SetUpEvent (sub_821143B8): today's mode and route kept (the next
// route none, 48), the race data reset; on day 1 nothing more. For a location
// route (14 to 19) the table 0 entries it allows are unlocked; then each
// location's list is drawn from tables 1 and 2 to 7 and the event made
// (Event::Make).
void CareerSetUpEvent(Guest& g, SaveData* save, int32_t mode, int32_t route) {
  constexpr uint32_t kNoRoute = 48;
  guest::StackFrame stack(g.ctx, uint32_t(sizeof(SetUpEventFrame)));
  SetUpEventFrame* frame = At<SetUpEventFrame>(stack.Local(0));
  const uint32_t caller_frame = stack.Local(uint32_t(sizeof(SetUpEventFrame)));
  *At<u32_be>(stack.Local(0)) = caller_frame;  // The back chain, as the original links it.
  SetUpEventParameters* parameters = At<SetUpEventParameters>(caller_frame);
  parameters->mode = mode;
  parameters->route = route;
  frame->route_mask[0] = 0x000FC000;  // Bits 14 to 19.
  frame->route_mask[1] = 0;

  save->mode = uint32_t(mode);
  save->unknown_6108 = uint32_t(route);
  save->unknown_6112 = kNoRoute;
  game::race_setup::ResetRaceData(g);  // RaceData::Reset
  if (save->day == 1) {
    return;
  }

  const int32_t kept_route = parameters->route;
  if (kept_route >= 0 && BitOf(frame->route_mask, kept_route)) {
    UnlockForRoute(g, save);
  }
  for (int32_t location = 0; location < kLocationCount; location++) {
    save->locations[location].count = 0;
    for (int32_t kind = 0; kind < kKindCount; kind++) {
      frame->found_counts[kind][location] = 0;
    }
  }
  FindTable1Entries(g, save, frame);
  FindLocationTableEntries(g, save, frame);
  FillLocationLists(g, save, frame);

  frame->route_mask[0] = 0xFFFFFFFF;
  race_event::Make(g, At<guest::i32_be>(AddressOf(&parameters->mode)),
                   At<guest::i32_be>(AddressOf(&parameters->route)),
                   At<guest::i32_be>(AddressOf(frame->route_mask)));  // Event::Make
}

}  // namespace game

#define SBX_CAREER_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();          \
  Guest g(ctx, base);

using namespace game;

// The item tests: r3 the save (Items::AllWon only).
extern "C" GUEST_FUNC(sub_82110AB0) {  // Items::AllWon
  SBX_CAREER_FALLBACK(sub_82110AB0)
  ctx.r3.u64 = ItemsAllWon(g, At<SaveData>(ctx.r3.u32)) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82111710) {  // Items::Level1Kind3Won
  SBX_CAREER_FALLBACK(sub_82111710)
  ctx.r3.u64 = ItemsLevel1Kind3Won() ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_821117A8) {  // Items::Level2Kind3Won
  SBX_CAREER_FALLBACK(sub_821117A8)
  ctx.r3.u64 = ItemsLevel2Kind3Won() ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82111840) {  // Items::AllLevel1Kind3Won
  SBX_CAREER_FALLBACK(sub_82111840)
  ctx.r3.u64 = ItemsAllLevel1Kind3Won() ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_821118D0) {  // Items::AllLevel2Kind4Won
  SBX_CAREER_FALLBACK(sub_821118D0)
  ctx.r3.u64 = ItemsAllLevel2Kind4Won() ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82111960) {  // Items::AllLevel3Kind4Won
  SBX_CAREER_FALLBACK(sub_82111960)
  ctx.r3.u64 = ItemsAllLevel3Kind4Won() ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_821119F0) {  // Items::AllKind5Won
  SBX_CAREER_FALLBACK(sub_821119F0)
  ctx.r3.u64 = ItemsAllKind5Won() ? 1 : 0;
}

// Entry56::Allows: r3 the entry, r4 the mode, r5 the route, r6 the stage, r7
// nonzero to test the route.
extern "C" GUEST_FUNC(sub_82111B38) {
  SBX_CAREER_FALLBACK(sub_82111B38)
  ctx.r3.u64 = Entry56Allows(At<DataEntry56>(ctx.r3.u32), ctx.r4.u32, ctx.r5.s32, ctx.r6.s32,
                             ctx.r7.u32 != 0)
                   ? 1
                   : 0;
}

// Pick::IsSpecial: the 20-byte pick by value: its first word and first entry
// in r3, its second entry in r4, its last word in r5's upper half.
extern "C" GUEST_FUNC(sub_82111538) {
  SBX_CAREER_FALLBACK(sub_82111538)
  SaveEntry first{};
  SaveEntry second{};
  first.unknown_0 = uint32_t(ctx.r3.u64);
  first.unknown_4 = uint16_t(ctx.r4.u64 >> 48);
  second.unknown_0 = uint32_t(ctx.r4.u64);
  second.unknown_4 = uint16_t(ctx.r5.u64 >> 48);
  ctx.r3.u64 = PickIsSpecial(first, second) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_821103D8) {  // Car::SpecValue: r3 the car
  SBX_CAREER_FALLBACK(sub_821103D8)
  ctx.r3.u64 = CarSpecValue(At<Car>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_820CC228) {  // Decal::IsPrizeSticker
  SBX_CAREER_FALLBACK(sub_820CC228)
  ctx.r3.u64 = IsPrizeSticker(At<Decal>(ctx.r3.u32)) ? 1 : 0;
}

// Decals::At: r3 the decals, r4 the group, r5 the slot.
extern "C" GUEST_FUNC(sub_820CC448) {
  SBX_CAREER_FALLBACK(sub_820CC448)
  ctx.r3.u64 = AddressOf(DecalAt(At<Decal>(ctx.r3.u32), ctx.r4.u32, ctx.r5.s32));
}

// Decals::At for group 0 (r4 unread).
extern "C" GUEST_FUNC(sub_820CC478) {
  SBX_CAREER_FALLBACK(sub_820CC478)
  ctx.r3.u64 = AddressOf(DecalAt(At<Decal>(ctx.r3.u32), 0, ctx.r5.s32));
}

// Decals::CountPrizeStickers: r4 the slot, -1 for all.
extern "C" GUEST_FUNC(sub_820CC520) {
  SBX_CAREER_FALLBACK(sub_820CC520)
  ctx.r3.s64 = CountPrizeStickers(At<Decal>(ctx.r3.u32), ctx.r4.s32);
}

// The items' tallies: r3 the save, r4 the item.
extern "C" GUEST_FUNC(sub_82114BD8) {  // ItemResults::AddOutcome3
  SBX_CAREER_FALLBACK(sub_82114BD8)
  ItemResultsAddOutcome3(g, At<SaveData>(ctx.r3.u32), ctx.r4.s32);
}

extern "C" GUEST_FUNC(sub_82114C68) {  // ItemResults::AddLoss
  SBX_CAREER_FALLBACK(sub_82114C68)
  ItemResultsAddLoss(g, At<SaveData>(ctx.r3.u32), ctx.r4.s32);
}

extern "C" GUEST_FUNC(sub_82114CF8) {  // ItemResults::AddWin
  SBX_CAREER_FALLBACK(sub_82114CF8)
  ItemResultsAddWin(g, At<SaveData>(ctx.r3.u32), ctx.r4.s32);
}

// Results::AllCourseVariantAre: r3 the records, r4 the variant.
extern "C" GUEST_FUNC(sub_821106C0) {
  SBX_CAREER_FALLBACK(sub_821106C0)
  ctx.r3.u64 = ResultsAllCourseVariantAre(At<StatRecords>(ctx.r3.u32), ctx.r4.s32) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_821107C0) {  // ResultRecord::Fill: r3 the record, r4 the race data
  SBX_CAREER_FALLBACK(sub_821107C0)
  ResultRecordFill(At<ResultRecord>(ctx.r3.u32), At<RaceData>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82111F58) {  // Results::Push: r3 the records, r4 the race data
  SBX_CAREER_FALLBACK(sub_82111F58)
  ResultsPush(g, At<StatRecords>(ctx.r3.u32), At<RaceData>(ctx.r4.u32));
}

// DayLog::Push: r3 the log, r4 the stats' day block (+24).
extern "C" GUEST_FUNC(sub_82111FB8) {
  SBX_CAREER_FALLBACK(sub_82111FB8)
  DayLogPush(At<DayLog>(ctx.r3.u32),
             At<SaveStats>(ctx.r4.u32 - uint32_t(offsetof(SaveStats, day_block))));
}

extern "C" GUEST_FUNC(sub_82112018) {  // Stats::StartDay: r3 the stats, r4 nonzero keeps the week
  SBX_CAREER_FALLBACK(sub_82112018)
  StatsStartDay(g, At<SaveStats>(ctx.r3.u32), ctx.r4.u32 != 0);
}

extern "C" GUEST_FUNC(sub_821139E8) {  // Stats::CloseDay: r3 the stats
  SBX_CAREER_FALLBACK(sub_821139E8)
  StatsCloseDay(g, At<SaveStats>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82115310) {  // Stats::AddRaceResult: r3 the save, r4 the race data
  SBX_CAREER_FALLBACK(sub_82115310)
  StatsAddRaceResult(g, At<SaveData>(ctx.r3.u32), At<RaceData>(ctx.r4.u32));
}

// Condition::Test: r3 the condition, r4 the source, r5 the stage bits.
extern "C" GUEST_FUNC(sub_82112AA0) {
  SBX_CAREER_FALLBACK(sub_82112AA0)
  ctx.r3.u64 = CareerConditionMet(g, At<CareerCondition>(ctx.r3.u32), ctx.r4.s32, ctx.r5.u32) ? 1 : 0;
}

// Rewards::Grant: r3 the save, r4 the notice's entry, r5 the kind, r6 the
// argument.
extern "C" GUEST_FUNC(sub_82114D88) {
  SBX_CAREER_FALLBACK(sub_82114D88)
  RewardsGrant(At<SaveData>(ctx.r3.u32), ctx.r4.s32, ctx.r5.u32, ctx.r6.s32);
}

extern "C" GUEST_FUNC(sub_82111650) {  // Career::AddRivalWin: r3 the save, r4 the item
  SBX_CAREER_FALLBACK(sub_82111650)
  CareerAddRivalWin(At<SaveData>(ctx.r3.u32), ctx.r4.s32);
}

extern "C" GUEST_FUNC(sub_82115E40) {  // Career::PickFromCar: r3 the save
  SBX_CAREER_FALLBACK(sub_82115E40)
  CareerPickFromCar(At<SaveData>(ctx.r3.u32));
}

// Progress::TablesDoneAtLeast: r3 the save, r4 the percent.
extern "C" GUEST_FUNC(sub_82110B58) {
  SBX_CAREER_FALLBACK(sub_82110B58)
  ctx.r3.u64 = ProgressTablesDoneAtLeast(g, At<SaveData>(ctx.r3.u32), ctx.r4.s32) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82116C58) {  // Career::NextDay: r3 the save
  SBX_CAREER_FALLBACK(sub_82116C58)
  CareerNextDay(g, At<SaveData>(ctx.r3.u32));
}

// Progress::CheckUnlocks: r3 the save; returns 0.
extern "C" GUEST_FUNC(sub_82116418) {
  SBX_CAREER_FALLBACK(sub_82116418)
  ProgressCheckUnlocks(g, At<SaveData>(ctx.r3.u32));
  ctx.r3.u64 = 0;
}

// Progress::AfterRace: r3 the save; returns the event (-1 none).
extern "C" GUEST_FUNC(sub_821166F0) {
  SBX_CAREER_FALLBACK(sub_821166F0)
  ctx.r3.s64 = ProgressAfterRace(g, At<SaveData>(ctx.r3.u32));
}

// Career::SetUpEvent: r3 the save, r4 the mode, r5 the route.
extern "C" GUEST_FUNC(sub_821143B8) {
  SBX_CAREER_FALLBACK(sub_821143B8)
  CareerSetUpEvent(g, At<SaveData>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32);
}
