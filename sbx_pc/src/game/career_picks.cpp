// Native career picks (--native_career): the save's pick (Career::PickNext)
// and the five ways it is made: from the selected garage car's prize sticker,
// from a special sticker, from the last results and the day log, and the two
// entries by the stats' levels.

#include <climits>
#include <cstdint>
#include <cstring>

#include "base/integer_ops.h"
#include "base/settings.h"
#include "game/career.h"
#include "game/data_tables.h"
#include "game/guest_types.h"
#include "game/race_setup.h"
#include "game/save_data.h"

SBX_SETTING_DECLARE(bool, native_career);

namespace {

using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::u32_be;

bool On() { return SBX_GET(native_career); }

}  // namespace

namespace game {

namespace {

// Kinds of a pick's entries.
constexpr uint32_t kStatsFirstKind = 0;   // Numbered by PickFirstFromStats.
constexpr uint32_t kResultsKind = 1;      // A temporary first entry (PickFromRecords).
constexpr uint32_t kStatsSecondKind = 2;  // Numbered by PickSecondFromStats.
constexpr uint32_t kSecondSpecialKind = 3;
constexpr uint32_t kSpecialKind = 5;
constexpr uint32_t kBlankKind = 6;

// A table of 15 thresholds, one a level.
constexpr int32_t kLevels = 15;

// The save's pick and the one before it (the save's +8 and +28).
CareerPick* CurrentPick(SaveData* save) { return At<CareerPick>(AddressOf(&save->unknown_8)); }
CareerPick* LastPick(SaveData* save) { return At<CareerPick>(AddressOf(&save->unknown_28)); }

void SetBlank(SaveEntry& entry) {
  entry.unknown_0 = kBlankKind;
  entry.unknown_4 = 0;
  entry.unknown_6 = 1;
}

// Level 0 and both entries blank.
void ClearPick(CareerPick* pick) {
  pick->level = 0;
  SetBlank(pick->first);
  SetBlank(pick->second);
}

// Cleared, then a special first entry.
void SetSpecial(CareerPick* pick, int32_t number) {
  ClearPick(pick);
  pick->first.unknown_0 = kSpecialKind;
  pick->first.unknown_4 = uint16_t(number);
}

void SetEntry(SaveEntry& entry, uint32_t kind, int32_t number) {
  entry.unknown_0 = kind;
  entry.unknown_4 = uint16_t(number);
}

// 100 x `part` / the races counted (race_count_22).
int32_t PercentOfRaces(const SaveStats& stats, int32_t part) {
  return base::Divide(part * 100, int32_t(stats.race_count_22));
}

int32_t ItemCount() {
  return int32_t(At<DataTables>(*At<u32_be>(kDataTables))->item_count);
}

// The selected garage car copied onto `car` (built by Car::Init first), as the
// sticker picks do on their frames.
void CopySelectedCar(Guest& g, SaveData* save, Car* car) {
  race_setup::InitCar(g, car);
  g.Call(sub_8258CB90, car, &save->garage.Selected(), uint32_t(SavedCar::kCarBytes));  // memcpy
}

// The image of the car's only prize sticker, -1 when it has none or more than
// one kind: its decals are searched group by group, each copied to `copy` (a
// decal on the frame) first.
int32_t SoleStickerImage(Guest& g, Car* car, Decal* copy) {
  if (CountPrizeStickers(car->decals_288, -1) != 1) {
    return -1;
  }
  for (uint32_t group = 0; group < 8; group++) {
    for (int32_t slot = 0; slot < 5; slot++) {
      g.Call(sub_8258CB90, copy, DecalAt(car->decals_288, group, slot), uint32_t(sizeof(Decal)));  // memcpy
      if (IsPrizeSticker(copy)) {
        return copy->image;
      }
    }
  }
  return -1;
}

}  // namespace

// Pick::FromStickerRival (sub_821156D0): when the selected garage car carries
// exactly one prize sticker and the kind 2 item of that sticker's category
// (image - 61) races the same car: a special pick numbered category + 17.
bool PickFromStickerRival(Guest& g, SaveData* save, CareerPick* pick) {
  if (uint16_t(save->garage.list.count) == 0) {
    return false;
  }
  // The original's frame: a decal copy at +80, item copies at +112, the car at
  // +3120.
  guest::StackFrame frame(g.ctx, 7088);
  Car* car = At<Car>(frame.Local(3120));
  CopySelectedCar(g, save, car);
  const int32_t image = SoleStickerImage(g, car, At<Decal>(frame.Local(80)));
  if (image == -1) {
    return false;
  }
  const int32_t category = image - 61;
  uint32_t rival_car = 0;
  ItemRecord* copy = At<ItemRecord>(frame.Local(112));
  for (int32_t id = 0; id < ItemCount(); id++) {
    g.Call(sub_8258CB90, copy, DataItem(id), uint32_t(sizeof(ItemRecord)));  // memcpy
    if (uint8_t(copy->kind) == 2 && copy->category == category) {
      rival_car = copy->build.car_id;
      break;
    }
  }
  if (rival_car != car->car_id) {
    return false;
  }
  SetSpecial(pick, category + 17);
  return true;
}

// Pick::FromStatsFirst (sub_82110C18): the first entry (kind 0) numbered by
// the highest level below `level` some stat reaches: level, +15, +30, +45,
// +60 or +75 by which stat.
bool PickFirstFromStats(SaveData* save, CareerPick* pick, int32_t level) {
  // Met when the stat is below the threshold.
  static constexpr float kPair4Below[kLevels] = {3.4f, 3.2f, 3.0f,   2.9f,  2.8f,
                                                 2.75f, 2.7f, 2.65f, 2.625f, 2.6f,
                                                 2.575f, 2.55f, 2.525f, 2.51f, 2.5f};
  // Met when the stat reaches the threshold.
  static constexpr float kPair4AtLeast[kLevels] = {3.8f, 4.0f, 4.2f, 4.4f, 4.6f, 4.8f, 5.0f, 5.3f,
                                                   5.6f, 5.9f, 6.2f, 6.5f, 7.0f, 7.5f, 8.0f};
  static constexpr float kPair3AtLeast[kLevels] = {150.0f, 155.0f, 160.0f, 165.0f, 170.0f,
                                                   175.0f, 180.0f, 185.0f, 190.0f, 195.0f,
                                                   200.0f, 205.0f, 210.0f, 215.0f, 220.0f};
  static constexpr int32_t kStat18PercentAtLeast[kLevels] = {10, 11, 12, 13, 14, 15, 16, 17,
                                                             18, 19, 20, 21, 22, 23, 24};
  static constexpr float kPair5AtLeast[kLevels] = {5.0f,  10.0f, 15.0f, 20.0f, 25.0f,
                                                   30.0f, 35.0f, 40.0f, 45.0f, 50.0f,
                                                   55.0f, 60.0f, 65.0f, 70.0f, 75.0f};
  static constexpr int32_t kBestStreakAtLeast[kLevels] = {5,  7,  9,  11, 13, 15, 18, 21,
                                                          24, 27, 30, 33, 37, 41, 45};
  const SaveStats& stats = save->stats;
  for (int32_t i = level - 1; i >= 0; i--) {
    int32_t number = -1;
    if (kPair4Below[i] > stats.pairs_5880[4].unknown_0) {
      number = i;
    } else if (kPair4AtLeast[i] <= stats.pairs_5880[4].unknown_0) {
      number = i + 15;
    } else if (kPair3AtLeast[i] <= stats.pairs_5880[3].unknown_0) {
      number = i + 30;
    } else if (kStat18PercentAtLeast[i] <= PercentOfRaces(stats, stats.unknown_18)) {
      number = i + 45;
    } else if (kPair5AtLeast[i] <= stats.pairs_5880[5].unknown_0) {
      number = i + 60;
    } else if (kBestStreakAtLeast[i] <= stats.unknown_5968) {
      number = i + 75;
    }
    if (number != -1) {
      SetEntry(pick->first, kStatsFirstKind, number);
      return true;
    }
  }
  return false;
}

// Pick::FromStatsSecond (sub_821110B0): the second entry (kind 2) as
// PickFirstFromStats, from other stats.
bool PickSecondFromStats(SaveData* save, CareerPick* pick, int32_t level) {
  // Met when the stat is below the threshold.
  static constexpr float kPair1Below[kLevels] = {4.0f, 3.6f, 3.2f, 2.8f, 2.5f, 2.2f, 2.0f, 1.8f,
                                                 1.6f, 1.5f, 1.4f, 1.3f, 1.2f, 1.1f, 1.0f};
  static constexpr float kPair0Below[kLevels] = {3.5f, 3.2f, 2.9f, 2.7f, 2.5f, 2.3f, 2.1f, 1.9f,
                                                 1.7f, 1.5f, 1.4f, 1.3f, 1.2f, 1.1f, 1.0f};
  // Met when the stat reaches the threshold.
  static constexpr float kWinPercentAtLeast[kLevels] = {60.0f, 64.0f, 68.0f, 72.0f, 76.0f,
                                                        80.0f, 82.0f, 84.0f, 86.0f, 88.0f,
                                                        90.0f, 92.0f, 93.0f, 94.0f, 95.0f};
  static constexpr float kPairAtLeast[kLevels] = {5.0f, 5.5f, 6.0f,  6.5f,  7.0f,  7.5f,  8.0f, 9.0f,
                                                  10.0f, 11.0f, 12.0f, 14.0f, 16.0f, 18.0f, 20.0f};
  static constexpr float kDistanceAtLeast[kLevels] = {100.0f,  300.0f,  500.0f,  700.0f,  1000.0f,
                                                      1300.0f, 1600.0f, 1900.0f, 2200.0f, 2600.0f,
                                                      3000.0f, 3500.0f, 4000.0f, 4500.0f, 5500.0f};
  const SaveStats& stats = save->stats;
  for (int32_t i = level - 1; i >= 0; i--) {
    const float pair1 = stats.pairs_5880[1].unknown_0;
    const float pair0 = stats.pairs_5880[0].unknown_0;
    int32_t number = -1;
    if (kPair1Below[i] > pair1) {
      number = i;
    } else if (kPair0Below[i] > pair0) {
      number = i + 15;
    } else if (kWinPercentAtLeast[i] <= float(PercentOfRaces(stats, stats.wins))) {
      number = i + 30;
    } else if (kPairAtLeast[i] <= pair1) {
      number = i + 45;
    } else if (kPairAtLeast[i] <= pair0) {
      number = i + 60;
    } else if (kDistanceAtLeast[i] <= stats.distance_5992) {
      number = i + 75;
    }
    if (number != -1) {
      SetEntry(pick->second, kStatsSecondKind, number);
      return true;
    }
  }
  return false;
}

namespace {

// A first entry for PickSecondFromStats to try on the frame (`temp`): kind 1
// `number`, the second entry blank, level 0. The pick takes it whole (with its
// padding as the frame held it) when a second entry was found.
bool TrySecondWith(SaveData* save, CareerPick* pick, CareerPick* temp, int32_t number,
                   int32_t level) {
  temp->level = 0;
  temp->first.unknown_0 = kResultsKind;
  temp->first.unknown_4 = uint16_t(number);
  temp->first.unknown_6 = 1;
  temp->second.unknown_0 = kBlankKind;
  temp->second.unknown_4 = 0;
  temp->second.unknown_6 = 1;
  if (!PickSecondFromStats(save, temp, level)) {
    return false;
  }
  ClearPick(pick);
  std::memcpy(pick, temp, sizeof(CareerPick));
  return true;
}

}  // namespace

// Pick::FromSpecialSticker (sub_82115888): the pick cleared; then, when the
// selected garage car carries exactly one prize sticker, image 131 on car 12
// or image 124 on car 21: a special pick by the wins (65 to 70), or (wins of
// 200 to 299) the second entry 5 or 4 with a first entry by the stats.
bool PickFromSpecialSticker(Guest& g, SaveData* save, CareerPick* pick, int32_t level) {
  ClearPick(pick);
  if (uint16_t(save->garage.list.count) == 0) {
    return false;
  }
  // The original's frame: a decal copy at +80 (the pick it tries later goes
  // over it), the car at +112.
  guest::StackFrame frame(g.ctx, 4096);
  Car* car = At<Car>(frame.Local(112));
  CopySelectedCar(g, save, car);
  const int32_t image = SoleStickerImage(g, car, At<Decal>(frame.Local(80)));
  bool is_131;
  if (image == 131 && car->car_id == 12) {
    is_131 = true;
  } else if (image == 124 && car->car_id == 21) {
    is_131 = false;
  } else {
    return false;
  }
  const int32_t wins = save->stats.wins;
  if (wins < save->stats.unknown_14) {
    SetSpecial(pick, is_131 ? 68 : 65);
    return true;
  }
  if (wins < 200) {
    SetSpecial(pick, is_131 ? 69 : 66);
    return true;
  }
  if (wins >= 300) {
    SetSpecial(pick, is_131 ? 70 : 67);
    return true;
  }
  CareerPick* temp = At<CareerPick>(frame.Local(80));
  temp->level = 0;
  temp->first.unknown_0 = kBlankKind;
  temp->first.unknown_4 = 0;
  temp->first.unknown_6 = 1;
  temp->second.unknown_0 = kSecondSpecialKind;
  temp->second.unknown_4 = uint16_t(is_131 ? 5 : 4);
  temp->second.unknown_6 = 1;
  if (!PickFirstFromStats(save, temp, level)) {
    return false;
  }
  ClearPick(pick);
  std::memcpy(pick, temp, sizeof(CareerPick));
  return true;
}

// Pick::FromRecords (sub_821121F0): with a full day log (10) and full last
// results (15), the first test met in order gives a special pick (0 to 16), or
// a first entry 0 to 3 that PickSecondFromStats completes.
bool PickFromRecords(Guest& g, SaveData* save, CareerPick* pick, int32_t level) {
  constexpr float kTen = 10.0f;          // 0x82001FB0
  constexpr float kPairMin = 25.0f;      // 0x82007FCC
  constexpr float kPair8Over = 30.0f;    // 0x82000D54
  constexpr float kWord8Sum = 15.0f;     // 0x820029A8
  constexpr float kPair0Min = 40.0f;     // 0x82001F88
  constexpr float kFloat8Most = 120.0f;  // 0x82002C18
  constexpr float kPair1Min = 22.0f;     // 0x8200823C
  constexpr float kPair0Min10 = 34.0f;   // 0x82008238
  constexpr float kRacesSumMost = 1.0f;  // 0x82000A20
  constexpr float kDistanceMin = 1300.0f;  // 0x820081F4
  constexpr float kPair6Min = 50.0f;     // 0x82002534
  constexpr float kPair7Min = 20.0f;     // 0x82002520

  SaveStats& stats = save->stats;
  StatRecords* results = &stats.records;
  DayLog* log = &stats.day_log;
  if (log->count != 10 || results->count != 15) {
    return false;
  }
  // The original's frame: the first entry PickSecondFromStats tries sits at +80.
  guest::StackFrame frame(g.ctx, 176);
  CareerPick* temp = At<CareerPick>(frame.Local(80));

  if (stats.unknown_6000 != 0 && uint16_t(stats.wins) == 0) {
    SetSpecial(pick, 0);
    return true;
  }
  if (PercentOfRaces(stats, stats.wins) >= 95) {
    const float word4 = ResultsMeanWord4(g, results);
    const float sum = ResultsMeanWord0(g, results) + word4;
    if (!(sum >= kTen) && ProgressTablesDoneAtLeast(g, save, 80)) {
      SetSpecial(pick, 1);
      return true;
    }
  }
  const int32_t wins = stats.wins;
  if (wins >= 400 && PercentOfRaces(stats, wins) >= 90 &&
      int16_t(uint16_t(stats.win_streak)) >= 45) {
    SetSpecial(pick, 2);
    return true;
  }
  if (stats.race_count_22 >= 400 && PercentOfRaces(stats, wins) >= 88 &&
      PercentOfRaces(stats, stats.unknown_18) <= 15 && !(DayLogSumRaces(g, log) < kTen)) {
    SetSpecial(pick, 3);
    return true;
  }
  if (PercentOfRaces(stats, wins) >= 90 && !(stats.pairs_5880[1].unknown_0 < kPairMin) &&
      (ResultsAllWord40Are(results, 6) || ResultsAllWord40Are(results, 19) ||
       ResultsAllWord40Are(results, 16))) {
    SetSpecial(pick, 4);
    return true;
  }
  if (!(stats.pairs_5880[8].unknown_0 <= kPair8Over)) {
    SetSpecial(pick, 5);
    return true;
  }
  const int32_t count = results->count;  // 15 here.
  int32_t sum_44 = 0;
  for (int32_t i = 0; i < count; i++) {
    sum_44 += results->results[i].unknown_44;
  }
  if (sum_44 >= 8) {
    SetSpecial(pick, 6);
    return true;
  }
  bool quiet_days = true;  // The newest three days: over 10 and no races.
  for (int i = 0; i < 3 && quiet_days; i++) {
    quiet_days = !(log->days[i].unknown_4 <= kTen) && log->days[i].races == 0;
  }
  if (quiet_days) {
    SetSpecial(pick, 7);
    return true;
  }
  if (!(DayLogSumWord8(g, log) < kWord8Sum) && !(stats.pairs_5880[1].unknown_0 < kPairMin) &&
      !(stats.pairs_5880[0].unknown_0 < kPair0Min)) {
    SetSpecial(pick, 8);
    return true;
  }
  if (ItemsAllWon(g, save)) {
    SetSpecial(pick, 9);
    return true;
  }
  if (!(ResultsMeanFloat8(g, results) > kFloat8Most) &&
      !(stats.pairs_5880[1].unknown_0 < kPair1Min) &&
      !(stats.pairs_5880[0].unknown_0 < kPair0Min10)) {
    SetSpecial(pick, 10);
    return true;
  }
  if (!(ResultsWonPercent(g, results) >= kTen)) {
    SetSpecial(pick, 11);
    return true;
  }
  if (int16_t(uint16_t(stats.loss_streak)) >= 10) {
    SetSpecial(pick, 12);
    return true;
  }
  if (!(DayLogSumRaces(g, log) > kRacesSumMost) && !(stats.distance_5992 < kDistanceMin) &&
      stats.days_closed > 20) {
    SetSpecial(pick, 13);
    return true;
  }

  // Races where the player braked: none tries first entry 0; else all of
  // course variant 0, 1 or 2 try 1, 2 or 3.
  int32_t braked = 0;
  for (int32_t i = 0; i < count; i++) {
    if (results->results[i].braked != 0) {
      braked++;
    }
  }
  if (braked == 0) {
    return TrySecondWith(save, pick, temp, 0, level);
  }
  for (int32_t variant = 0; variant < 3; variant++) {
    if (ResultsAllCourseVariantAre(results, variant)) {
      return TrySecondWith(save, pick, temp, variant + 1, level);
    }
  }
  // These keep the rest of the pick.
  if (ResultsAnyRepeated(results, 10)) {
    SetEntry(pick->first, kSpecialKind, 14);
    return true;
  }
  if (!(stats.pairs_5880[6].unknown_0 < kPair6Min)) {
    SetEntry(pick->first, kSpecialKind, 15);
    return true;
  }
  if (!(stats.pairs_5880[7].unknown_0 < kPair7Min)) {
    SetEntry(pick->first, kSpecialKind, 16);
    return true;
  }
  return false;
}

// Career::PickNext (sub_82115B30)
void CareerPickNext(Guest& g, SaveData* save, bool check_garage_car) {
  // Races counted for each level.
  static constexpr int32_t kLevelRaces[kLevels] = {10,  20,  30,  50,  70,  90,  110, 140,
                                                   170, 200, 240, 280, 320, 360, 400};
  const int32_t races = save->stats.race_count_22;
  if (races < 15 || save->day < 3) {
    return;
  }
  // The original's frame: the pick worked on sits at +80.
  guest::StackFrame frame(g.ctx, 224);
  CareerPick* pick = At<CareerPick>(frame.Local(80));
  CareerPick* current = CurrentPick(save);
  CareerPick* last = LastPick(save);
  std::memcpy(pick, current, sizeof(CareerPick));
  const bool special = PickIsSpecial(current->first, current->second);
  int32_t level = 0;
  while (level < kLevels && races >= kLevelRaces[level]) {
    level++;
  }

  bool made = false;
  if (check_garage_car) {
    if (PickFromStickerRival(g, save, pick) || PickFromSpecialSticker(g, save, pick, level)) {
      if (!special) {
        std::memcpy(last, current, sizeof(CareerPick));
      }
      made = true;
    }
  } else if (special) {
    made = true;  // A special pick stays.
  }
  if (!made && !PickFromRecords(g, save, pick, level)) {
    PickFirstFromStats(save, pick, level);
    PickSecondFromStats(save, pick, level);
  }

  // The same entries as the pick before: that one back whole. Otherwise each
  // entry changed from the current pick gets a random flag.
  if (last->first.unknown_0 == pick->first.unknown_0 &&
      last->first.unknown_4 == pick->first.unknown_4 &&
      last->second.unknown_0 == pick->second.unknown_0 &&
      last->second.unknown_4 == pick->second.unknown_4) {
    std::memcpy(pick, last, sizeof(CareerPick));
  } else {
    if (current->first.unknown_0 != pick->first.unknown_0 ||
        current->first.unknown_4 != pick->first.unknown_4) {
      pick->first.unknown_6 = int32_t(g.Call(sub_82290FA8)) % 2 != 0 ? 1 : 0;  // rand
    }
    if (current->second.unknown_0 != pick->second.unknown_0 ||
        current->second.unknown_4 != pick->second.unknown_4) {
      pick->second.unknown_6 = int32_t(g.Call(sub_82290FA8)) % 2 != 0 ? 1 : 0;  // rand
    }
  }
  pick->level = uint8_t(level);
  std::memcpy(current, pick, sizeof(CareerPick));
}

}  // namespace game

#define SBX_CAREER_FALLBACK(name) \
  REX_FUNC_PROLOGUE();            \
  if (!On()) {                    \
    __imp__##name(ctx, base);     \
    return;                       \
  }                               \
  Guest g(ctx, base);

using namespace game;

// Career::PickNext: r3 the save, r4 nonzero to check the garage car first.
extern "C" REX_FUNC(sub_82115B30) {
  SBX_CAREER_FALLBACK(sub_82115B30)
  CareerPickNext(g, At<SaveData>(ctx.r3.u32), ctx.r4.u32 != 0);
}

// The pick makers: r3 the save, r4 the pick, r5 the level; r3 set when made.
extern "C" REX_FUNC(sub_821156D0) {
  SBX_CAREER_FALLBACK(sub_821156D0)
  ctx.r3.u64 = PickFromStickerRival(g, At<SaveData>(ctx.r3.u32), At<CareerPick>(ctx.r4.u32)) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82115888) {
  SBX_CAREER_FALLBACK(sub_82115888)
  ctx.r3.u64 = PickFromSpecialSticker(g, At<SaveData>(ctx.r3.u32), At<CareerPick>(ctx.r4.u32),
                                      ctx.r5.s32)
                   ? 1
                   : 0;
}

extern "C" REX_FUNC(sub_821121F0) {
  SBX_CAREER_FALLBACK(sub_821121F0)
  ctx.r3.u64 =
      PickFromRecords(g, At<SaveData>(ctx.r3.u32), At<CareerPick>(ctx.r4.u32), ctx.r5.s32) ? 1 : 0;
}

extern "C" REX_FUNC(sub_82110C18) {
  SBX_CAREER_FALLBACK(sub_82110C18)
  ctx.r3.u64 = PickFirstFromStats(At<SaveData>(ctx.r3.u32), At<CareerPick>(ctx.r4.u32), ctx.r5.s32) ? 1 : 0;
}

extern "C" REX_FUNC(sub_821110B0) {
  SBX_CAREER_FALLBACK(sub_821110B0)
  ctx.r3.u64 = PickSecondFromStats(At<SaveData>(ctx.r3.u32), At<CareerPick>(ctx.r4.u32), ctx.r5.s32) ? 1 : 0;
}
