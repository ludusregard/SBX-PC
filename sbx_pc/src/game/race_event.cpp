// Race event (--native_race_event): the opponents a career race offers.
// RaceEvent::Make sorts the 400 data-table items that fit the mode and level
// into per-location pools by unlock state, capped, then copies them into ten
// groups. EventCondition::Met tests one of 68 condition kinds. Car kinds
// (31-38, 40-60, 63) read the garage's selected car in the front end, else
// mostly the first racer's car.

#include "game/race_event.h"

#include <cmath>
#include <cstddef>

#include "base/settings.h"
#include "game/car_spec.h"
#include "game/race_setup.h"
#include "game/track_route.h"
#include "game/vehicle.h"

SBX_SETTING_BOOL(native_race_event, true, "Overrides", "Race", "Career race opponents.");

namespace game::race_event {
namespace {

using guest::AddressOf;
using guest::At;
using guest::Guest;
using track_route::Place;
using track_route::Route;

// Read-only tables.
constexpr uint32_t kLocationGroups = 0x82008CBC;  // i16 per location: its group.
constexpr uint32_t kModeIds = 0x82008CD0;         // u32 per mode (kind 26).
constexpr uint32_t kKind25Word = 0x82008CDC;
constexpr uint32_t kModeMasks = 0x82008D3C;       // u32 per mode: the items' mode bit.
constexpr uint32_t kGroupCaps = 0x82008D48;       // i16 per group 0-3.
constexpr uint32_t kGroupMinLevels = 0x82008D50;  // u8 per group: level it opens at.

constexpr int kItems = int(DataTables::kItemCount);
constexpr int kNoDay = 999;  // From this day on every day test is met.
constexpr int kOtherGroupCap = 6;
constexpr int kFirstLevelCap = 8;  // Groups 0-3 cap at level 0.
constexpr int kSectionRivalKind = 65;
constexpr float kBehindMeters = 40.0f;
constexpr float kFirstBackMeters = -200.0f;
constexpr float kSpacingMeters = 2000.0f;

// VirtualAlloc / VirtualFree flags.
constexpr uint32_t kMemCommit = 0x1000;
constexpr uint32_t kPageReadWrite = 4;
constexpr uint32_t kMemRelease = 0x8000;

SaveData* Save(Guest& g) { return At<SaveData>(g.Call(sub_82105790, 0u)); }  // SaveData::Of

ItemRecord* Item(Guest& g, int32_t id) {
  return At<ItemRecord>(g.Call(sub_821172E0, id));  // DataTables::Item
}

int16_t LocationGroup(int32_t location) {
  return *At<i16_be>(kLocationGroups + uint32_t(location) * 2);
}

// Integer division as the 360 does it: divide by 0 gives 0.
int32_t Divide(int32_t a, int32_t b) {
  if (b == 0 || (a == INT32_MIN && b == -1)) {
    return 0;
  }
  return a / b;
}

// fctiwz: NaN and values below the range give INT_MIN, above it INT_MAX.
int32_t Truncate(double value) {
  if (std::isnan(value) || value <= double(INT32_MIN)) {
    return INT32_MIN;
  }
  if (value >= double(INT32_MAX)) {
    return INT32_MAX;
  }
  return int32_t(value);
}

// The game's 32-bit shift: 32..63 gives 0, then sign-extended to 64 bits.
uint64_t CategoryBit32(int32_t category) {
  const uint32_t shift = uint32_t(category) & 63;
  const uint32_t bit = shift < 32 ? 1u << shift : 0u;
  return uint64_t(int64_t(int32_t(bit)));
}

// The 64-bit shift: 64..127 gives 0.
uint64_t CategoryBit64(int32_t category) {
  const uint32_t shift = uint32_t(category) & 127;
  return shift < 64 ? uint64_t(1) << shift : 0;
}

int CountCategories(uint64_t mask) {
  int count = 0;
  for (int i = 0; i < 48; i++) {
    if ((mask >> i & 1) != 0) {
      count++;
    }
  }
  return count;
}

// Races against an item: the three counts summed.
int16_t RacesAgainst(const ItemResult& result) {
  return int16_t(uint16_t(result.unknown_0) + uint16_t(result.wins) + uint16_t(result.unknown_4));
}

bool AtLeastEach(const EventCondition* c, int32_t value) {
  for (const i32_be& arg : c->args) {
    if (arg >= 0 && value < arg) {
      return false;
    }
  }
  return true;
}

bool OneOf(const EventCondition* c, int32_t value) {
  for (const i32_be& arg : c->args) {
    if (arg >= 0 && value == arg) {
      return true;
    }
  }
  return false;
}

void Push(EventIdList& list, int16_t id) {
  list.ids[int16_t(list.count)] = id;
  list.count = int16_t(uint16_t(list.count) + 1);
}

void Swap(EventGroupEntry& a, EventGroupEntry& b) {
  const EventGroupEntry saved = a;
  a.item_id = b.item_id;
  a.list_index = b.list_index;
  b = saved;
}

// A found racer that counts as owned goes kBehindMeters behind `place`.
void PutBehind(Guest& g, Place* racer, const Place* place) {
  Route* route = At<Route>(track_route::kRoute);
  racer->section = place->section;
  racer->slice = place->slice;
  g.ctx.fpscr.disableFlushMode();
  const float behind = kBehindMeters / float(route->file->slice_length);
  racer->slice = int16_t(uint16_t(racer->slice) - uint16_t(Truncate(double(behind))));
  track_route::Normalize(route, racer, nullptr);
}

}  // namespace

bool On() { return SBX_GET(native_race_event); }

// --- Conditions ---

// Kind 1: day at least every argument. From kNoDay always met.
int32_t DayAtLeast(Guest& g, const EventCondition* c) {
  const int32_t day = Save(g)->day;
  if (day >= kNoDay) {
    return c->answer;
  }
  return AtLeastEach(c, day) ? 1 : 0;
}

// Kind 2: day % 7 is one of the arguments.
int32_t Weekday(Guest& g, const EventCondition* c) {
  const int32_t day = Save(g)->day;
  if (day >= kNoDay) {
    return c->answer;
  }
  return OneOf(c, day - day / 7 * 7) ? 1 : 0;
}

// Kind 3: day divisible by every argument.
int32_t DayDivisible(Guest& g, const EventCondition* c) {
  const int32_t day = Save(g)->day;
  if (day >= kNoDay) {
    return c->answer;
  }
  for (const i32_be& arg : c->args) {
    if (arg >= 0 && day - Divide(day, arg) * arg != 0) {
      return 0;
    }
  }
  return 1;
}

// Kind 4: a decimal digit of the day is one of the arguments.
int32_t DayDigit(Guest& g, const EventCondition* c) {
  int32_t day = Save(g)->day;
  if (day >= kNoDay) {
    return c->answer;
  }
  do {
    if (OneOf(c, day - day / 10 * 10)) {
      return 1;
    }
    day /= 10;
  } while (day >= 1);
  return 0;
}

// Kind 5: the day's digit sum is one of the arguments.
int32_t DayDigitSum(Guest& g, const EventCondition* c) {
  int32_t day = Save(g)->day;
  if (day >= kNoDay) {
    return c->answer;
  }
  int32_t sum = 0;
  do {
    sum += day - day / 10 * 10;
    day /= 10;
  } while (day >= 1);
  return OneOf(c, sum) ? 1 : 0;
}

// Kinds 6, 7, 8, 27, 28, 30: a save count at least every argument.
int32_t RaceCount22AtLeast(Guest& g, const EventCondition* c) {
  return AtLeastEach(c, Save(g)->stats.race_count_22) ? 1 : 0;
}
int32_t RaceCountAtLeast(Guest& g, const EventCondition* c) {
  return AtLeastEach(c, Save(g)->stats.race_count) ? 1 : 0;
}
int32_t WinsAtLeast(Guest& g, const EventCondition* c) {
  return AtLeastEach(c, Save(g)->stats.wins) ? 1 : 0;
}
int32_t Count6004AtLeast(Guest& g, const EventCondition* c) {
  return AtLeastEach(c, Save(g)->stats.unknown_6004) ? 1 : 0;
}
int32_t Count6006AtLeast(Guest& g, const EventCondition* c) {
  return AtLeastEach(c, Save(g)->stats.unknown_6006) ? 1 : 0;
}
int32_t Count5862AtLeast(Guest& g, const EventCondition* c) {
  return AtLeastEach(c, Save(g)->stats.route_races[12]) ? 1 : 0;
}

// Categories whose items are all won.
uint64_t WonCategoryMask(Guest& g) {
  SaveData* save = Save(g);
  uint64_t mask = ~uint64_t(0);
  for (int i = 0; i < kItems; i++) {
    if (save->item_results[i].wins == 0) {
      mask &= ~CategoryBit32(Item(g, i)->category);
    }
  }
  return mask;
}

// Kind 9: count of fully won categories.
int32_t WonCategoryCount(Guest& g, const EventCondition* c) {
  return AtLeastEach(c, CountCategories(WonCategoryMask(g))) ? 1 : 0;
}

// Kind 10: money; save +6116 is probably in thousands.
int32_t MoneyAtLeast(Guest& g, const EventCondition* c) {
  return AtLeastEach(c, int32_t(uint32_t(Save(g)->unknown_6116) * 1000u)) ? 1 : 0;
}

// EventCondition::FloatAtLeast
int32_t FloatAtLeast(Guest& g, const EventCondition* c, float value) {
  g.ctx.fpscr.disableFlushMode();
  for (const i32_be& arg : c->args) {
    if (arg >= 0 && value < float(double(int32_t(arg)))) {
      return 0;
    }
  }
  return 1;
}

// Kinds 11, 12, 39: save floats.
int32_t Float5976AtLeast(Guest& g, const EventCondition* c) {
  SaveData* save = Save(g);
  g.ctx.fpscr.disableFlushMode();
  return FloatAtLeast(g, c, save->stats.unknown_5976);
}
int32_t MeanAtLeast(Guest& g, const EventCondition* c) {
  SaveData* save = Save(g);
  g.ctx.fpscr.disableFlushMode();
  return FloatAtLeast(g, c, save->stats.pairs_5880[3].unknown_0);
}
int32_t DayFloatAtLeast(Guest& g, const EventCondition* c) {
  SaveData* save = Save(g);
  g.ctx.fpscr.disableFlushMode();
  return FloatAtLeast(g, c, save->stats.distance_4860);
}

// Kind 13: every argument item raced.
int32_t RacedAll(Guest& g, const EventCondition* c) {
  Save(g);
  for (const i32_be& arg : c->args) {
    if (arg >= 0 && RacesAgainst(Save(g)->item_results[arg]) <= 0) {
      return 0;
    }
  }
  return 1;
}

// Kind 14: item args[0] raced at least args[1] times.
int32_t RacedCount(Guest& g, const EventCondition* c) {
  if (c->args[0] < 0 || c->args[1] <= 0) {
    return 1;
  }
  const ItemResult& result = Save(g)->item_results[c->args[0]];
  return RacesAgainst(result) >= c->args[1] ? 1 : 0;
}

// Kind 15: save float +5984, truncated.
int32_t Truncated5984AtLeast(Guest& g, const EventCondition* c) {
  SaveData* save = Save(g);
  g.ctx.fpscr.disableFlushMode();
  return AtLeastEach(c, Truncate(double(float(save->stats.unknown_5984)))) ? 1 : 0;
}

// Kind 16: best time in whole seconds.
int32_t BestTimeAtLeast(Guest& g, const EventCondition* c) {
  const uint32_t time = g.Call(sub_821018B0, uint32_t(Save(g)->stats.unknown_5996));  // RaceTime::FromTicks
  const int32_t minutes = int32_t(time >> 16 & 0x7FFF);
  const int32_t seconds = int32_t(time >> 10 & 63);
  return AtLeastEach(c, minutes * 60 + seconds) ? 1 : 0;
}

// Kind 17: every argument item won.
int32_t WonAll(Guest& g, const EventCondition* c) {
  SaveData* save = Save(g);
  for (const i32_be& arg : c->args) {
    if (arg >= 0 && uint16_t(save->item_results[arg].wins) == 0) {
      return 0;
    }
  }
  return 1;
}

// Kind 18: item args[0] won at least args[1] times.
int32_t WinCount(Guest& g, const EventCondition* c) {
  if (c->args[0] < 0 || c->args[1] <= 0) {
    return 1;
  }
  return Save(g)->item_results[c->args[0]].wins >= c->args[1] ? 1 : 0;
}

// Kind 19: every argument is a fully won category. With the 32-bit shift,
// 32..47 never pass.
int32_t WonCategories(Guest& g, const EventCondition* c) {
  const uint64_t mask = WonCategoryMask(g);
  for (const i32_be& arg : c->args) {
    if (uint32_t(int32_t(arg)) < 48 && (CategoryBit32(arg) & mask) == 0) {
      return 0;
    }
  }
  return 1;
}

// Kind 20: count of items 383..391 won.
int32_t WonSpecialItems(Guest& g, const EventCondition* c) {
  constexpr int kFirst = 383, kLast = 391;
  SaveData* save = Save(g);
  int32_t won = 0;
  for (int id = kFirst; id <= kLast; id++) {
    if (uint16_t(save->item_results[id].wins) != 0) {
      won++;
    }
  }
  return AtLeastEach(c, won) ? 1 : 0;
}

// EventCondition::CategoryMask: categories where every item is at the level,
// in the location's group, in one of the modes and won.
uint64_t CategoryMask(Guest& g, uint16_t level, int32_t location, int32_t modes) {
  SaveData* save = Save(g);
  const int16_t group = LocationGroup(location);
  uint64_t mask = ~uint64_t(0);
  for (int i = 0; i < kItems; i++) {
    const ItemRecord* item = Item(g, i);
    const bool full = level == uint16_t(item->unlock.level) &&
                      group == LocationGroup(item->location) &&
                      (int32_t(item->unlock.mode_mask) & modes) != 0 &&
                      uint16_t(save->item_results[i].wins) != 0;
    if (!full) {
      mask &= ~CategoryBit64(item->category);
    }
  }
  return mask;
}

// Kind 21: args[0] location, args[1] modes, args[2] full categories needed.
int32_t FullCategories(Guest& g, const EventCondition* c, const i16_be* level) {
  if (c->args[0] < 0 || c->args[1] < 0 || c->args[2] <= 0) {
    return 1;
  }
  const uint64_t mask = CategoryMask(g, uint16_t(*level), c->args[0], c->args[1]);
  return CountCategories(mask) >= c->args[2] ? 1 : 0;
}

// Kind 22: kind 21 over all three modes; args[1] categories needed.
int32_t FullCategoriesAnyMode(Guest& g, const EventCondition* c, const i16_be* level) {
  constexpr int32_t kAllModes = 7;
  if (c->args[0] < 0 || c->args[1] < 0) {
    return 1;
  }
  const uint64_t mask = CategoryMask(g, uint16_t(*level), c->args[0], kAllModes);
  return CountCategories(mask) >= c->args[1] ? 1 : 0;
}

// Kind 23: every item of location group args[0] at or under the level is
// won, except item kinds 1 and 3..5.
int32_t LocationCleared(Guest& g, const EventCondition* c, const i16_be* level) {
  SaveData* save = Save(g);
  if (c->args[0] < 0) {
    return 1;
  }
  for (int i = 0; i < kItems; i++) {
    const ItemRecord* item = Item(g, i);
    if (c->args[0] != LocationGroup(item->location) || *level < item->unlock.level ||
        uint16_t(save->item_results[i].wins) != 0) {
      continue;
    }
    const int32_t kind = item->kind;
    if (kind != 1 && uint32_t(kind - 3) > 2) {
      return 0;
    }
  }
  return 1;
}

// Kind 24: item args[0] record +6 (probably the rival's wins).
int32_t Record6AtLeast(Guest& g, const EventCondition* c) {
  if (c->args[0] < 0 || c->args[1] <= 0) {
    return 1;
  }
  return Save(g)->item_results[c->args[0]].unknown_6 >= c->args[1] ? 1 : 0;
}

// Kind 25: a read-only word (0) is one of the arguments.
int32_t Kind25(Guest& g, const EventCondition* c) {
  Save(g);  // The original works out the stats' largest mode count here and drops it.
  return OneOf(c, *At<i32_be>(kKind25Word)) ? 1 : 0;
}

// Kind 26: event mode args[0] raced args[1] times in a row.
int32_t ModeStreak(Guest&, const EventCondition* c) {
  const RaceEvent* event = Current();
  if (event == nullptr || c->args[0] < 0 || c->args[1] <= 0) {
    return 1;
  }
  const int32_t mode = *At<i32_be>(kModeIds + uint32_t(int32_t(event->mode)) * 4);
  return c->args[0] == mode && event->mode_streak >= c->args[1] ? 1 : 0;
}

// Kind 62: garage car count, unsigned.
int32_t GarageCountAtLeast(Guest& g, const EventCondition* c) {
  const uint32_t count = uint32_t(int32_t(Save(g)->garage.list.count));
  for (const i32_be& arg : c->args) {
    if (arg >= 0 && count < uint32_t(int32_t(arg))) {
      return 0;
    }
  }
  return 1;
}

// --- Car tests (kinds 31-38, 40-60, 63) ---

// A SavedCar's first kCarBytes are a Car.
const SavedCar* SelectedSavedCar(Guest& g) { return &Save(g)->garage.Selected(); }
const Car* AsCar(const SavedCar* saved) { return At<Car>(AddressOf(saved->car)); }
const Car* GarageCar(Guest& g) { return AsCar(SelectedSavedCar(g)); }

// The first racer's car, or null without race data.
const Car* RaceCar() {
  const RaceData* race = At<RaceData>(*At<u32_be>(kRaceDataPointer));
  return race != nullptr ? &race->racers.records[0].car : nullptr;
}

const Car* TestedCar(Guest& g) { return CarParamsLoaded() ? GarageCar(g) : RaceCar(); }

// Garage car: Params::GetCarSpec. Race car: its working copy (Car::GetSpecSheet).
struct TestedCarSpec {
  const Car* car;
  const SpecBlock2* spec;
};
TestedCarSpec TestedWithSpec(Guest& g) {
  if (CarParamsLoaded()) {
    const Car* car = GarageCar(g);
    const CarSpec* spec = CarSpecOf(car->car_id);
    return {car, spec != nullptr ? &spec->block2 : nullptr};
  }
  const Car* car = RaceCar();
  return {car, car != nullptr ? &car->setup.block2 : nullptr};
}
const SpecBlock2* TestedSpec(Guest& g) { return TestedWithSpec(g).spec; }

// Kind 31
int32_t CarIdOneOf(Guest& g, const EventCondition* c) {
  const Car* car = TestedCar(g);
  return car != nullptr && OneOf(c, int32_t(uint32_t(car->car_id))) ? 1 : 0;
}

// Kinds 32, 34..37: spec sheet tests.
int32_t SpecByte129OneOf(Guest& g, const EventCondition* c) {
  const SpecBlock2* spec = TestedSpec(g);
  return spec != nullptr && OneOf(c, spec->unknown_129) ? 1 : 0;
}
int32_t EngineType7(Guest& g, const EventCondition*) {
  const SpecBlock2* spec = TestedSpec(g);
  return spec != nullptr && spec->engine_type == 7 ? 1 : 0;
}
int32_t UsesCar0Parts(Guest& g, const EventCondition*) {
  const SpecBlock2* spec = TestedSpec(g);
  return spec != nullptr && int8_t(spec->uses_car0_parts) == 1 ? 1 : 0;
}
int32_t ModelYear1990s(Guest& g, const EventCondition*) {
  const SpecBlock2* spec = TestedSpec(g);
  return spec != nullptr && spec->model_year >= 1990u && spec->model_year < 2000u ? 1 : 0;
}
int32_t Spec92Is4(Guest& g, const EventCondition*) {
  const SpecBlock2* spec = TestedSpec(g);
  return spec != nullptr && spec->unknown_92 == 4u && spec->unknown_96 == 0u ? 1 : 0;
}

// Kind 33
int32_t HasFlag(Guest& g, const EventCondition*) {
  const Car* car = TestedCar(g);
  return car != nullptr && car->setup.has_flag == 1u ? 1 : 0;
}

// Kind 38: kilometers.
int32_t DistanceAtLeast(Guest& g, const EventCondition* c) {
  return FloatAtLeast(g, c, SelectedSavedCar(g)->distance);
}

// Kind 40: peak power, from a car rebuilt on the guest stack.
int32_t MostPowerAtLeast(Guest& g, const EventCondition* c) {
  constexpr uint32_t kFrameBytes = 5088;
  constexpr uint32_t kCurveAt = 80, kCarAt = 1152;
  const SavedCar* saved = SelectedSavedCar(g);
  guest::StackFrame frame(g.ctx, kFrameBytes);
  PowerCurve* curve = At<PowerCurve>(frame.Local(kCurveAt));
  Car* car = At<Car>(frame.Local(kCarAt));
  race_setup::InitCar(g, car);
  g.Call(sub_8258CB90, car, saved->car, SavedCar::kCarBytes);  // memcpy (wrapped by the renderer)
  RefreshCar(g, *car);
  PowerCurveFromStage(g, curve, &car->setup.engine);
  PowerCurveShift(g, curve, 0);
  return FloatAtLeast(g, c, curve->most_power);
}

// The tuning levels kinds 41 and 42 test.
bool EachTuningLevel(const CarSetup& setup, bool (*test)(int32_t, int32_t), int32_t value) {
  const int32_t levels[] = {setup.engine_stage,       setup.intake_level,       setup.computer_level,
                            setup.nitrous_level,      setup.transmission_level, setup.drivetrain_level,
                            setup.suspension_level,   setup.brake_level,        setup.differential_level,
                            setup.weight_level,       int32_t(uint32_t(setup.front_tire_grade)),
                            int32_t(uint32_t(setup.rear_tire_grade))};
  for (const int32_t level : levels) {
    if (!test(level, value)) {
      return false;
    }
  }
  return true;
}

// Kind 41: no tuning. Kind 42: every level at least args[0].
int32_t NoTuning(Guest& g, const EventCondition*) {
  const Car* car = TestedCar(g);
  return car != nullptr &&
                 EachTuningLevel(car->setup, [](int32_t level, int32_t) { return level == 0; }, 0)
             ? 1
             : 0;
}
int32_t TuningAtLeast(Guest& g, const EventCondition* c) {
  const Car* car = TestedCar(g);
  const int32_t least = c->args[0];
  return car != nullptr && least >= 0 &&
                 EachTuningLevel(car->setup, [](int32_t level, int32_t at) { return level >= at; }, least)
             ? 1
             : 0;
}

// Kinds 43, 44
int32_t WeightLevelAtLeast(Guest& g, const EventCondition* c) {
  const Car* car = TestedCar(g);
  return car != nullptr && AtLeastEach(c, car->setup.weight_level) ? 1 : 0;
}
int32_t ComputerLevelAtLeast(Guest& g, const EventCondition* c) {
  const Car* car = TestedCar(g);
  return car != nullptr && AtLeastEach(c, car->setup.computer_level) ? 1 : 0;
}

// Kinds 45..47
int32_t AeroLevel8Set(Guest& g, const EventCondition*) {
  const Car* car = TestedCar(g);
  return car != nullptr && car->setup.aero_levels[8] != 0 ? 1 : 0;
}
int32_t Setup148Set(Guest& g, const EventCondition*) {
  const Car* car = TestedCar(g);
  return car != nullptr && car->setup.unknown_140[2] != 0u ? 1 : 0;
}
int32_t Setup144Set(Guest& g, const EventCondition*) {
  const Car* car = TestedCar(g);
  return car != nullptr && car->setup.unknown_140[1] != 0u ? 1 : 0;
}

// Kind 48: any aero part fitted; level 5 is not counted.
int32_t AnyAeroPart(Guest& g, const EventCondition*) {
  const Car* car = TestedCar(g);
  if (car == nullptr) {
    return 0;
  }
  for (int i = 0; i < 10; i++) {
    if (i != 5 && car->setup.aero_levels[i] != 0) {
      return 1;
    }
  }
  return 0;
}

// Kind 49: aero level 3 set; with spec +120 set any level >= 0 counts.
int32_t AeroLevel3(Guest& g, const EventCondition*) {
  const TestedCarSpec tested = TestedWithSpec(g);
  if (tested.spec == nullptr || tested.car == nullptr) {
    return 0;
  }
  const int32_t level = tested.car->setup.aero_levels[3];
  return (tested.spec->unknown_120 != 0u ? level >= 0 : level != 0) ? 1 : 0;
}

// Kind 50: stock tires.
int32_t StockTires(Guest& g, const EventCondition*) {
  const Car* car = TestedCar(g);
  if (car == nullptr) {
    return 0;
  }
  const CarSetup& setup = car->setup;
  return setup.front_tire_type == 0 && setup.front_tire_grade == 0u && setup.rear_tire_type == 0 &&
                 setup.rear_tire_grade == 0u
             ? 1
             : 0;
}

// Kind 51
int32_t MixedWheels(Guest& g, const EventCondition*) {
  const Car* car = TestedCar(g);
  return car != nullptr && car->setup.front_wheel != car->setup.rear_wheel ? 1 : 0;
}

// Kind 52
int32_t HasNitrous(Guest& g, const EventCondition*) {
  const Car* car = TestedCar(g);
  return car != nullptr && car->setup.nitrous_level != 0 ? 1 : 0;
}

// Kind 53
int32_t TuningSlotSet(Guest& g, const EventCondition*) {
  const Car* car = TestedCar(g);
  if (car == nullptr) {
    return 0;
  }
  for (const TuningSlot& slot : car->setup.slots_176) {
    const int32_t value = int32_t(uint32_t(slot.unknown_8));
    if (value > 0 && value < 5) {
      return 1;
    }
  }
  return 0;
}

// Kind 54: the garage car has any of its first six decals.
int32_t HasDecal96(Guest& g, const EventCondition*) {
  const Car* car = GarageCar(g);
  for (int i = 0; i < 3; i++) {
    if (car->decals_96[i].image >= 0 || car->decals_96[i + 3].image >= 0) {
      return 1;
    }
  }
  return 0;
}

// Kind 55
int32_t AeroLevel5Is1Or2(Guest& g, const EventCondition*) {
  const Car* car = TestedCar(g);
  if (car == nullptr) {
    return 0;
  }
  const int32_t level = car->setup.aero_levels[5];
  return level == 1 || level == 2 ? 1 : 0;
}

// Kinds 56..60: garage car tests.
int32_t SlotSet(Guest& g, const EventCondition*) {
  const Car* car = GarageCar(g);
  for (const CarSlot& slot : car->slots) {
    if (slot.unknown_0 != 0u) {
      return 1;
    }
  }
  return 0;
}
int32_t HasDecalImage101(Guest& g, const EventCondition*) {
  constexpr int32_t kImage = 101;
  const Car* car = GarageCar(g);
  for (const Decal& decal : car->decals_288) {
    if (decal.image == kImage) {
      return 1;
    }
  }
  return 0;
}
int32_t OptionByte1Is70(Guest& g, const EventCondition*) {
  return int8_t(GarageCar(g)->options.bytes[1]) == 70 ? 1 : 0;
}
int32_t OptionBytesCount(Guest& g, const EventCondition* c) {
  const Car* car = GarageCar(g);
  const int32_t value = c->args[0];
  const int32_t least = c->args[1];
  if (uint32_t(value) > 9 || least <= 0) {
    return 0;
  }
  int32_t count = 0;
  for (int i = 6; i < 10; i++) {
    if (int8_t(car->options.bytes[i]) == value) {
      count++;
    }
  }
  for (int i = 2; i < 5; i++) {
    if (int8_t(car->options.bytes[i]) == value) {
      count++;
    }
  }
  return count >= least ? 1 : 0;
}
int32_t Levels16And17AtMostMinus5(Guest& g, const EventCondition*) {
  const Car* car = GarageCar(g);
  return int8_t(car->settings.levels[16]) <= -5 && int8_t(car->settings.levels[17]) <= -5 ? 1 : 0;
}

// Kind 63: most garage cars of one model.
int32_t SameModelAtLeast(Guest& g, const EventCondition* c) {
  const SaveGarage& garage = Save(g)->garage;
  const int32_t count = garage.list.count;
  int32_t most = 0;
  for (int32_t i = 0; i < count; i++) {
    const int32_t id = int32_t(uint32_t(AsCar(&garage.CarAt(uint32_t(i)))->car_id));
    if (id < 0) {
      continue;
    }
    int32_t same = 0;
    for (int32_t j = 0; j < count; j++) {
      if (int32_t(uint32_t(AsCar(&garage.CarAt(uint32_t(j)))->car_id)) == id) {
        same++;
      }
    }
    if (same > most) {
      most = same;
    }
  }
  return AtLeastEach(c, most) ? 1 : 0;
}

// Kind 65, section rival: a best streak of 3+ today and the player on both
// stretches of one of the event's pairs.
int32_t SectionRivalReady(Guest& g, const EventCondition*) {
  SaveData* save = Save(g);
  const int16_t best = int16_t(g.Call(sub_821104B0, save->stats.day_block));  // DayBlock::BestStreak
  if (best < 3) {
    return 0;
  }
  const RaceEvent* event = Current();
  if ((event->on_stretch[2] != 0 && event->on_stretch[3] != 0) ||
      (event->on_stretch[0] != 0 && event->on_stretch[1] != 0)) {
    return 1;
  }
  return 0;
}

// EventCondition::Met: kind 0 and unknown kinds are met, 67 never; 61 is
// always true.
int32_t Met(Guest& g, const EventCondition* c, const i16_be* level) {
  const int32_t kind = c->kind;
  if (uint32_t(kind) > 67) {
    return 1;
  }
  int32_t result;
  switch (kind) {
    case 0: return 1;
    case 1: result = DayAtLeast(g, c); break;
    case 2: result = Weekday(g, c); break;
    case 3: result = DayDivisible(g, c); break;
    case 4: result = DayDigit(g, c); break;
    case 5: result = DayDigitSum(g, c); break;
    case 6: result = RaceCount22AtLeast(g, c); break;
    case 7: result = RaceCountAtLeast(g, c); break;
    case 8: result = WinsAtLeast(g, c); break;
    case 9: result = WonCategoryCount(g, c); break;
    case 10: result = MoneyAtLeast(g, c); break;
    case 11: result = Float5976AtLeast(g, c); break;
    case 12: result = MeanAtLeast(g, c); break;
    case 13: result = RacedAll(g, c); break;
    case 14: result = RacedCount(g, c); break;
    case 15: result = Truncated5984AtLeast(g, c); break;
    case 16: result = BestTimeAtLeast(g, c); break;
    case 17: result = WonAll(g, c); break;
    case 18: result = WinCount(g, c); break;
    case 19: result = WonCategories(g, c); break;
    case 20: result = WonSpecialItems(g, c); break;
    case 21: result = FullCategories(g, c, level); break;
    case 22: result = FullCategoriesAnyMode(g, c, level); break;
    case 23: result = LocationCleared(g, c, level); break;
    case 24: result = Record6AtLeast(g, c); break;
    case 25: result = Kind25(g, c); break;
    case 26: result = ModeStreak(g, c); break;
    case 27: result = Count6004AtLeast(g, c); break;
    case 28: result = Count6006AtLeast(g, c); break;
    case 29: {  // At location 6.
      const RaceEvent* event = Current();
      result = event != nullptr && event->location == 6 ? 1 : 0;
      break;
    }
    case 30: result = Count5862AtLeast(g, c); break;
    case 31: result = CarIdOneOf(g, c); break;
    case 32: result = SpecByte129OneOf(g, c); break;
    case 33: result = HasFlag(g, c); break;
    case 34: result = EngineType7(g, c); break;
    case 35: result = UsesCar0Parts(g, c); break;
    case 36: result = ModelYear1990s(g, c); break;
    case 37: result = Spec92Is4(g, c); break;
    case 38: result = DistanceAtLeast(g, c); break;
    case 39: result = DayFloatAtLeast(g, c); break;
    case 40: result = MostPowerAtLeast(g, c); break;
    case 41: result = NoTuning(g, c); break;
    case 42: result = TuningAtLeast(g, c); break;
    case 43: result = WeightLevelAtLeast(g, c); break;
    case 44: result = ComputerLevelAtLeast(g, c); break;
    case 45: result = AeroLevel8Set(g, c); break;
    case 46: result = Setup148Set(g, c); break;
    case 47: result = Setup144Set(g, c); break;
    case 48: result = AnyAeroPart(g, c); break;
    case 49: result = AeroLevel3(g, c); break;
    case 50: result = StockTires(g, c); break;
    case 51: result = MixedWheels(g, c); break;
    case 52: result = HasNitrous(g, c); break;
    case 53: result = TuningSlotSet(g, c); break;
    case 54: result = HasDecal96(g, c); break;
    case 55: result = AeroLevel5Is1Or2(g, c); break;
    case 56: result = SlotSet(g, c); break;
    case 57: result = HasDecalImage101(g, c); break;
    case 58: result = OptionByte1Is70(g, c); break;
    case 59: result = OptionBytesCount(g, c); break;
    case 60: result = Levels16And17AtMostMinus5(g, c); break;
    case 61: result = 1; break;
    case 62: result = GarageCountAtLeast(g, c); break;
    case 63: result = SameModelAtLeast(g, c); break;
    case 64:
      result = int32_t(Save(g)->bits_109596[11] >> 5 & 1);
      break;
    case 65: result = SectionRivalReady(g, c); break;
    case 66:
      result = int8_t(Save(g)->options.unknown_28[0]) <= 0 ? 1 : 0;
      break;
    default: return 0;  // 67.
  }
  return result == c->answer ? 1 : 0;
}

// EventCondition::State: 1 met, 2 can still come true during play, 0 never.
int32_t ConditionState(Guest& g, const EventCondition* c, const i16_be* level) {
  if (Met(g, c, level) != 0) {
    return 1;
  }
  const int32_t kind = c->kind;
  if (kind < 6) {
    return 0;
  }
  if (kind <= 21) {
    return 2;
  }
  if (kind == 22) {
    return 0;
  }
  if (kind <= 24 || kind == kSectionRivalKind) {
    return 2;
  }
  return kind == 67 ? 1 : 0;
}

// --- Unlocks ---

// Unlock::All
int32_t UnlockAll(Guest& g, const ItemUnlock* unlock) {
  int32_t result = 1;
  for (const EventCondition& c : unlock->conditions) {
    const int32_t state = ConditionState(g, &c, &unlock->level);
    if (state == 0) {
      return 0;
    }
    if (state == 2) {
      result = 2;
    }
  }
  return result;
}

// Unlock::Any
int32_t UnlockAny(Guest& g, const ItemUnlock* unlock) {
  int32_t result = 0;
  for (const EventCondition& c : unlock->conditions) {
    const int32_t state = ConditionState(g, &c, &unlock->level);
    if (state == 1) {
      return 1;
    }
    if (state == 2) {
      result = 2;
    }
  }
  return result;
}

int32_t UnlockConditions(Guest& g, const ItemUnlock* unlock) {
  return unlock->any != 0 ? UnlockAny(g, unlock) : UnlockAll(g, unlock);
}

// Unlock::HasSectionCondition
bool HasSectionCondition(const ItemUnlock* unlock) {
  for (const EventCondition& c : unlock->conditions) {
    if (uint16_t(c.kind) == kSectionRivalKind) {
      return true;
    }
  }
  return false;
}

// Unlock::StateKind2: stays "coming" while an unwon kind 0 item of its
// category isn't one of its rivals.
int32_t UnlockStateKind2(Guest& g, const ItemRecord* item) {
  SaveData* save = Save(g);
  for (int i = 0; i < kItems; i++) {
    const ItemRecord* other = Item(g, i);
    if (uint8_t(item->category) != uint8_t(other->category) || other->kind != 0 ||
        uint16_t(save->item_results[i].wins) != 0) {
      continue;
    }
    bool rival = false;
    for (const i16_be& id : item->rivals) {
      if (id == i) {
        rival = true;
        break;
      }
    }
    if (rival) {
      continue;
    }
    const int32_t state = UnlockConditions(g, &item->unlock);
    return state == 1 ? 2 : state;
  }
  return UnlockConditions(g, &item->unlock);
}

// Unlock::StateKind5: stays "coming" while any unwon item isn't kind 5.
int32_t UnlockStateKind5(Guest& g, const ItemRecord* item) {
  SaveData* save = Save(g);
  for (int i = 0; i < kItems; i++) {
    if (save->item_results[i].wins != 0) {
      continue;
    }
    if (uint8_t(Item(g, i)->kind) != 5) {
      const int32_t state = UnlockConditions(g, &item->unlock);
      return state == 1 ? 2 : state;
    }
  }
  return UnlockConditions(g, &item->unlock);
}

// Unlock::State: 0 locked, 1 open, 2 coming.
int32_t UnlockState(Guest& g, const ItemRecord* item) {
  switch (item->kind) {
    case 2: return UnlockStateKind2(g, item);
    case 5: return UnlockStateKind5(g, item);
    default: return UnlockConditions(g, &item->unlock);
  }
}

// Items::Beaten: race kind 3 items also need their rivals' rivals.
bool ItemBeaten(Guest& g, const ItemResult* results, int32_t id) {
  if (uint16_t(results[id].wins) == 0) {
    return false;
  }
  const ItemRecord* item = Item(g, id);
  for (const i16_be& rival : item->rivals) {
    if (rival < 0) {
      continue;
    }
    if (uint16_t(results[rival].wins) == 0) {
      return false;
    }
    if (item->race_kind == 3 && !ItemBeaten(g, results, rival)) {
      return false;
    }
  }
  return true;
}

// Items::Available
int32_t ItemAvailable(Guest& g, uint32_t id) {
  const ItemRecord* item = At<ItemRecord>(g.Call(sub_821172E0, id));  // DataTables::Item
  if (item->unlock.listed == 2) {
    return 0;
  }
  return Met(g, &item->available, &item->unlock.level);
}

// --- Event ---

RaceEvent* Current() { return At<RaceEvent>(*At<u32_be>(kRaceEvent)); }

uint32_t Count() { return uint16_t(Current()->count); }

int32_t FirstOwned(Guest& g, const RaceEvent* event) {
  SaveData* save = Save(g);
  for (int k = 0; k < event->count; k++) {
    const RaceEventEntry& entry = event->list[k];
    if (entry.found == 0) {
      continue;
    }
    const ItemRecord* item = Item(g, entry.item_id);
    if (item->counts_owned == 1 && RacesAgainst(save->item_results[item->id]) <= 0) {
      return item->id;
    }
  }
  return -1;
}

int32_t CurrentFirstOwned(Guest& g) {
  const RaceEvent* event = Current();
  return event != nullptr ? FirstOwned(g, event) : -1;
}

// RaceEvent::RaceEvent
void Construct(RaceEvent* event) {
  for (EventGroup& group : event->groups) {
    group.entries = nullptr;
    group.locked_entries = nullptr;
  }
  event->list = nullptr;
}

// RaceEvent::SetMode
void SetMode(Guest& g, RaceEvent* event, const i32_be* mode, const i32_be* location) {
  SaveData* save = Save(g);
  event->mode = int16_t(int32_t(*mode));
  event->location = int16_t(int32_t(*location));
  uint16_t streak = 1;
  if (int32_t(save->stats.unknown_6008) == *mode) {
    streak = uint16_t(save->stats.mode_streak + 1);
  }
  event->mode_streak = int16_t(streak);
}

// RaceEvent::FindRacer: 0 not found, 2 found and counts as owned, else 1.
int32_t FindRacer(Guest& g, RaceEventEntry* entry, Place** place) {
  const ItemRecord* item = Item(g, entry->item_id);
  RaceRacers* racers = At<RaceRacers>(*At<u32_be>(kRaceRacers));
  if (racers == nullptr) {
    return 0;
  }
  const uint32_t records = *At<u32_be>(kRaceDataPointer) + uint32_t(offsetof(RaceData, racers));
  const int32_t count = racers->entry_count;
  for (int k = 0; k < count; k++) {
    RaceRacer& slot = racers->entries[k];
    const uint32_t record = records + uint32_t(int32_t(slot.record)) * uint32_t(sizeof(RacerRecord));
    if (record == 0 || At<RacerRecord>(record)->unknown_3912 != item->id) {
      continue;
    }
    entry->found = 1;
    *place = &slot.place;
    if (item->counts_owned == 1) {
      return 2;
    }
    slot.flags &= ~RaceRacer::kFlag20;
    return 1;
  }
  return 0;
}

// RaceEvent::GroupItem: locations 4..9 only, else item 0.
uint32_t GroupItem(Guest& g, const RaceEvent* event, const i32_be* location, const i32_be* index) {
  int32_t id = 0;
  const int32_t loc = *location;
  if (uint32_t(loc - 4) <= 5) {
    const EventGroup& group = event->groups[loc];
    const int32_t i = *index;
    if (i >= 0 && i < group.open) {
      id = group.entries[i].item_id;
    }
  }
  return g.Call(sub_821172E0, id);  // DataTables::Item
}

// RaceEvent::SectionRival: places the first open section-rival item behind
// `place`. Returns its item id, else -1.
int32_t SectionRival(Guest& g, RaceEvent* event, const Place* place) {
  if (event->section_rival_waiting == 0) {
    return -1;
  }
  if (!((event->on_stretch[2] != 0 && event->on_stretch[3] != 0) ||
        (event->on_stretch[0] != 0 && event->on_stretch[1] != 0))) {
    return -1;
  }
  for (int k = 0; k < event->count; k++) {
    RaceEventEntry* entry = &event->list[k];
    if (entry->found != 0) {
      continue;
    }
    const ItemRecord* item = Item(g, entry->item_id);
    if (item->unlock.listed != 1 || !HasSectionCondition(&item->unlock) ||
        UnlockState(g, item) != 1) {
      continue;
    }
    Place* racer_place = nullptr;
    FindRacer(g, entry, &racer_place);
    if (racer_place != nullptr) {
      PutBehind(g, racer_place, place);
    }
    return entry->item_id;
  }
  return -1;
}

int32_t SectionRivalCurrent(Guest& g, const Place* place) {
  RaceEvent* event = Current();
  return event != nullptr ? SectionRival(g, event, place) : -1;
}

// RaceEvent::PlaceUnlocked: places items unlocked since the event was made.
// Owned ones go behind `place`; the rest start kFirstBackMeters back on the
// main road, kSpacingMeters apart. Returns RaceEvent::FirstOwned.
int32_t PlaceUnlocked(Guest& g, RaceEvent* event, const Place* place, const i32_be* place_them) {
  Route* route = At<Route>(track_route::kRoute);
  Place next = *place;
  uint16_t spacing = 0;
  if (*place_them != 0) {
    g.ctx.fpscr.disableFlushMode();
    const float per_meter = 1.0f / float(route->file->slice_length);
    const float back = per_meter * kFirstBackMeters;
    const float apart = per_meter * kSpacingMeters;
    next.slice = int16_t(uint16_t(next.slice) - uint16_t(Truncate(double(back))));
    spacing = uint16_t(Truncate(double(apart)));
    track_route::ToMainRoad(route, &next, true);
  }
  for (int k = 0; k < event->count; k++) {
    RaceEventEntry* entry = &event->list[k];
    if (entry->found != 0) {
      continue;
    }
    const ItemRecord* item = Item(g, entry->item_id);
    if (item->unlock.listed != 1 || UnlockState(g, item) != 1) {
      continue;
    }
    Place* racer_place = nullptr;
    const int32_t found = FindRacer(g, entry, &racer_place);
    if (*place_them == 0 || racer_place == nullptr) {
      continue;
    }
    if (found == 1) {
      // sub_8213BDF8 reads the location from a guest frame.
      guest::StackFrame frame(g.ctx, 112);
      i32_be* location = At<i32_be>(frame.Local(88));
      *location = item->location;
      const uint32_t masks = g.Call(sub_8213BDF8, location);
      next.slice = int16_t(uint16_t(next.slice) + spacing);
      *racer_place = next;
      track_route::Normalize(route, racer_place, At<u32_be>(masks));
    } else if (found == 2) {
      PutBehind(g, racer_place, place);
    }
  }
  return FirstOwned(g, event);
}

int32_t PlaceUnlockedCurrent(Guest& g, const Place* place, const i32_be* place_them) {
  RaceEvent* event = Current();
  return event != nullptr ? PlaceUnlocked(g, event, place, place_them) : -1;
}

// --- Groups ---

// EventGroup::Alloc
bool AllocGroup(Guest& g, EventGroup* group) {
  const int32_t n = group->locked + group->open;
  if (n <= 0) {
    return true;
  }
  const uint32_t block = g.Call(sub_82292DD8, 0u, uint32_t(n) * 4, kMemCommit, kPageReadWrite);  // VirtualAlloc
  group->entries.address = block;
  if (block == 0) {
    return false;
  }
  group->locked_entries.address = block + uint32_t(int32_t(group->open)) * 4;
  return true;
}

// EventGroup::Free
void FreeGroup(Guest& g, EventGroup* group) {
  if (group->entries.address == 0u) {
    return;
  }
  g.Call(sub_82292D70, group->entries.address, 0u, kMemRelease);  // VirtualFree
  group->entries = nullptr;
  group->locked_entries = nullptr;
}

// RaceEvent::Alloc
bool AllocEvent(Guest& g, RaceEvent* event) {
  const int32_t n = event->listed_locked + event->listed_open;
  if (n > 0) {
    const uint32_t list = g.Call(sub_82292DD8, 0u, uint32_t(n) * uint32_t(sizeof(RaceEventEntry)),
                                 kMemCommit, kPageReadWrite);  // VirtualAlloc
    event->list.address = list;
    if (list == 0) {
      return false;
    }
  }
  for (EventGroup& group : event->groups) {
    if (!AllocGroup(g, &group)) {
      return false;
    }
  }
  return true;
}

// RaceEvent::Free
void FreeEvent(Guest& g, RaceEvent* event) {
  if (event->list.address != 0u) {
    g.Call(sub_82292D70, event->list.address, 0u, kMemRelease);  // VirtualFree
    event->list = nullptr;
  }
  for (EventGroup& group : event->groups) {
    FreeGroup(g, &group);
  }
}

// EventGroup::PromoteFlagged: found locked entries join the open part.
void PromoteFlagged(Guest& g, EventGroup* group, const RaceEventEntry* list) {
  Save(g);
  int16_t moved = 0;
  for (int i = 0; i < group->locked; i++) {
    EventGroupEntry* entries = group->locked_entries;
    if (list[entries[i].list_index].found != 0) {
      moved++;
      continue;
    }
    for (int j = i + 1; j < group->locked; j++) {
      if (list[entries[j].list_index].found != 0) {
        Swap(entries[i], entries[j]);
        moved++;
        break;
      }
    }
  }
  if (moved > 0) {
    group->open = int16_t(uint16_t(group->open) + uint16_t(moved));
    group->locked = int16_t(uint16_t(group->locked) - uint16_t(moved));
    group->locked_entries.address = group->locked_entries.address + uint32_t(moved) * 4;
  }
}

// Order: kind (higher first), then sort key, then id.
struct SortKey {
  int16_t kind, sort_key, id;
};
bool GoesBefore(const SortKey& current, const ItemRecord* other, int16_t other_id) {
  if (current.kind > other->kind) {
    return false;
  }
  if (current.kind != other->kind) {
    return true;
  }
  if (current.sort_key < other->sort_key) {
    return false;
  }
  if (current.sort_key != other->sort_key) {
    return true;
  }
  return !(current.id < other_id);
}

// EventGroup::SortOpen: unbeaten entries first, sorted.
void SortOpen(Guest& g, EventGroup* group) {
  const ItemResult* results = Save(g)->item_results;
  int unbeaten = 0;
  for (int i = 0; i < group->open; i++) {
    if (!ItemBeaten(g, results, group->entries[i].item_id)) {
      unbeaten++;
      continue;
    }
    for (int j = i + 1; j < group->open; j++) {
      if (!ItemBeaten(g, results, group->entries[j].item_id)) {
        Swap(group->entries[i], group->entries[j]);
        unbeaten++;
        break;
      }
    }
  }
  for (int i = 0; i < unbeaten; i++) {
    const ItemRecord* item = Item(g, group->entries[i].item_id);
    SortKey first{item->kind, item->sort_key, int16_t(group->entries[i].item_id)};
    for (int j = i + 1; j < unbeaten; j++) {
      const int16_t other_id = group->entries[j].item_id;
      const ItemRecord* other = Item(g, other_id);
      if (GoesBefore(first, other, other_id)) {
        first = {other->kind, other->sort_key, other_id};
        Swap(group->entries[i], group->entries[j]);
      }
    }
  }
}

// EventGroup::PromoteUnlocked: with 6+ open, a newly open entry swaps with
// an open one from the end; else it's appended.
void PromoteUnlocked(Guest& g, EventGroup* group) {
  int promoted = 0;
  int16_t moved = 0;
  for (int i = 0; i < group->locked; i++) {
    EventGroupEntry* entry = &group->locked_entries[i];
    if (entry->item_id < 0) {
      continue;
    }
    const ItemRecord* item = Item(g, entry->item_id);
    if (item->unlock.listed != 1 || UnlockState(g, item) != 1) {
      continue;
    }
    const int32_t open = group->open;
    if (open >= 6) {
      if (promoted >= open) {
        continue;
      }
      promoted++;
      Swap(*entry, group->entries[open - promoted]);
      group->locked_entries[i].list_index = -1;
      continue;
    }
    const EventGroupEntry saved = *entry;
    for (int k = i - 1; k >= 0; k--) {
      EventGroupEntry* entries = group->locked_entries;
      entries[k + 1].item_id = entries[k].item_id;
      entries[k + 1].list_index = entries[k].list_index;
    }
    group->entries[group->open] = saved;
    moved++;
    promoted++;
    group->open = int16_t(uint16_t(group->open) + 1);
  }
  if (moved > 0) {
    group->locked = int16_t(uint16_t(group->locked) - uint16_t(moved));
    group->locked_entries.address = group->locked_entries.address + uint32_t(moved) * 4;
  }
  if (promoted > 0) {
    SortOpen(g, group);
  }
}

// RaceEvent::Refresh: returns RaceEvent::FirstOwned.
int32_t Refresh(Guest& g, RaceEvent* event) {
  for (int k = 0; k < event->count; k++) {
    RaceEventEntry* entry = &event->list[k];
    if (entry->found != 0) {
      continue;
    }
    const ItemRecord* item = Item(g, entry->item_id);
    if (item->unlock.listed == 1 && UnlockState(g, item) == 1) {
      entry->found = 1;
    }
  }
  for (int i = 0; i < RaceEvent::kListedGroups; i++) {
    PromoteFlagged(g, &event->groups[i], event->list);
    SortOpen(g, &event->groups[i]);
  }
  return FirstOwned(g, event);
}

int32_t RefreshCurrent(Guest& g) {
  RaceEvent* event = Current();
  return event != nullptr ? Refresh(g, event) : 0;
}

// RaceEvent::UpdateLocation
void UpdateLocation(Guest& g, const i32_be* location) {
  RaceEvent* event = Current();
  if (event == nullptr) {
    return;
  }
  EventGroup* group = &event->groups[int32_t(*location)];
  SortOpen(g, group);
  PromoteUnlocked(g, group);
}

// --- Pools ---

// EventPools::AddRivalsOf: recursive for race kind 3 items.
void AddRivalsOf(Guest& g, EventPools* pools, int32_t id) {
  const ItemRecord* item = Item(g, id);
  if (item->race_kind != 3) {
    return;
  }
  for (const i16_be& rival : item->rivals) {
    if (rival < 0) {
      continue;
    }
    Push(pools->locked, rival);
    AddRivalsOf(g, pools, rival);
  }
}

// EventPools::AddRivals
void AddRivals(Guest& g, EventPools* pools, const ItemRecord* item) {
  for (const i16_be& rival : item->rivals) {
    if (rival < 0) {
      continue;
    }
    Push(pools->locked, rival);
    if (item->race_kind == 3) {
      AddRivalsOf(g, pools, rival);
    }
  }
}

// EventPools::AddItem
void AddItem(Guest& g, EventPools* pools, const ItemRecord* item, const ItemResult* results) {
  if (item->unlock.listed == 2) {
    return;
  }
  const int32_t state = UnlockState(g, item);
  if (state == 1) {
    Push(ItemBeaten(g, results, item->id) ? pools->won : pools->open, item->id);
  } else if (state == 2 && item->unlock.listed == 1) {
    Push(pools->locked, item->id);
    AddRivals(g, pools, item);
  }
}

// EventPools::Trim: open items sorted first; won items shuffled to fill the cap.
void TrimPools(Guest& g, EventPools* pools, const i16_be* cap) {
  const int16_t open = pools->open.count;
  pools->kept = int16_t(uint16_t(open) + uint16_t(pools->won.count));
  if (pools->kept > *cap) {
    pools->kept = *cap;
  }
  const int16_t sorted = open > pools->kept ? int16_t(pools->kept) : open;
  for (int i = 0; i < sorted; i++) {
    i16_be& id = pools->open.ids[i];
    const ItemRecord* item = Item(g, id);
    SortKey first{item->kind, item->sort_key, int16_t(id)};
    for (int j = i + 1; j < pools->open.count; j++) {
      const int16_t other_id = pools->open.ids[j];
      const ItemRecord* other = Item(g, other_id);
      if (GoesBefore(first, other, other_id)) {
        id = other_id;
        pools->open.ids[j] = first.id;
        first = {other->kind, other->sort_key, other_id};
      }
    }
  }
  const int32_t rest = pools->kept - pools->open.count;
  if (rest > 0) {
    const int32_t won = pools->won.count;
    const int32_t shuffled = won > rest ? rest : won;
    if (won > 1) {
      for (int k = 0; k < shuffled; k++) {
        const int32_t r = int32_t(g.Call(sub_82290FA8));  // rand
        const int32_t pick = r - Divide(r, won) * won;
        if (k != pick) {
          const int16_t a = pools->won.ids[k];
          const int16_t b = pools->won.ids[pick];
          pools->won.ids[pick] = a;
          pools->won.ids[k] = b;
        }
      }
    }
    pools->won.count = int16_t(rest);
  } else {
    pools->open.count = pools->kept;
    pools->won.count = 0;
  }
  for (int k = 0; k < pools->open.count; k++) {
    AddRivals(g, pools, Item(g, pools->open.ids[k]));
  }
  for (int k = 0; k < pools->won.count; k++) {
    AddRivals(g, pools, Item(g, pools->won.ids[k]));
  }
}

// EventPools::CopyIds
void CopyIds(const EventIdList* ids, EventGroupEntry* out, RaceEventEntry* list, i32_be* index,
             int32_t found) {
  for (int k = 0; k < ids->count; k++) {
    out[k].item_id = ids->ids[k];
    out[k].list_index = int16_t(int32_t(*index));
    RaceEventEntry& entry = list[int32_t(*index)];
    entry.item_id = int32_t(ids->ids[k]);
    entry.start.section = -1;
    entry.start.slice = -1;
    entry.found = found;
    *index = *index + 1;
  }
}

// EventPools::ToGroup: locations 0..3, also into the event's list.
void ToGroup(const EventPools* pools, EventGroup* group, RaceEventEntry* list, i32_be* index) {
  CopyIds(&pools->open, group->entries, list, index, 1);
  CopyIds(&pools->won, &group->entries[pools->open.count], list, index, 1);
  CopyIds(&pools->locked, group->locked_entries, list, index, 0);
}

// EventPools::ToGroupNoList: locations 4..9.
void ToGroupNoList(const EventPools* pools, EventGroup* group, i32_be* index) {
  auto copy = [index](const EventIdList& ids, EventGroupEntry* out) {
    for (int k = 0; k < ids.count; k++) {
      out[k].item_id = ids.ids[k];
      out[k].list_index = int16_t(int32_t(*index));
      *index = *index + 1;
    }
  };
  copy(pools->open, group->entries);
  copy(pools->won, &group->entries[pools->open.count]);
  copy(pools->locked, group->locked_entries);
}

// RaceEvent::Init: career level from sub_82112120. Returns false when an
// allocation fails.
bool Init(Guest& g, RaceEvent* event, const i32_be* mode, const i32_be* location,
          i32_be* first_owned) {
  SaveData* save = Save(g);
  ItemResult* results = save->item_results;
  const uint32_t level = g.Call(sub_82112120);
  const int32_t modes = *At<i32_be>(kModeMasks + uint32_t(int32_t(*mode)) * 4);
  int32_t max_level;
  if (level < 2) {
    max_level = 1;
  } else if (level < 4) {
    max_level = 2;
  } else if (level == 4) {
    max_level = 3;
  } else {
    max_level = 4;
  }
  FreeEvent(g, event);
  g.Call(sub_8258C950, event, 0u, uint32_t(sizeof(RaceEvent)));  // memset
  SetMode(g, event, mode, location);
  constexpr uint32_t kBlockBytes = RaceEvent::kGroups * sizeof(EventPools);
  const uint32_t block = g.Call(sub_8258C0C0, kBlockBytes);  // malloc
  if (block == 0) {
    return false;
  }
  g.Call(sub_8258C950, block, 0u, kBlockBytes);  // memset
  EventPools* pools = At<EventPools>(block);
  for (int i = 0; i < kItems; i++) {
    const ItemRecord* item = Item(g, i);
    if ((int32_t(item->unlock.mode_mask) & modes) != 0 && item->unlock.level <= max_level) {
      AddItem(g, &pools[int32_t(item->location)], item, results);
    }
  }
  for (int i = 0; i < RaceEvent::kGroups; i++) {
    EventPools& pool = pools[i];
    EventGroup& group = event->groups[i];
    if (*At<int8_t>(kGroupMinLevels + i) > int32_t(level)) {
      pool.open.count = 0;
      pool.won.count = 0;
      pool.locked.count = 0;
      pool.kept = 0;
      continue;
    }
    const bool listed = i < RaceEvent::kListedGroups;
    i16_be cap;
    if (listed) {
      cap = *At<i16_be>(kGroupCaps + i * 2);
      if (level == 0 && cap > kFirstLevelCap) {
        cap = int16_t(kFirstLevelCap);
      }
    } else {
      cap = int16_t(kOtherGroupCap);
    }
    TrimPools(g, &pool, &cap);
    group.open = int16_t(uint16_t(pool.open.count) + uint16_t(pool.won.count));
    group.locked = pool.locked.count;
    i16_be& open_sum = listed ? event->listed_open : event->other_open;
    i16_be& locked_sum = listed ? event->listed_locked : event->other_locked;
    open_sum = int16_t(uint16_t(open_sum) + uint16_t(group.open));
    locked_sum = int16_t(uint16_t(locked_sum) + uint16_t(group.locked));
  }
  event->count = int16_t(uint16_t(event->listed_locked) + uint16_t(event->listed_open));
  if (!AllocEvent(g, event)) {
    g.Call(sub_8258C940, block);  // free
    return false;
  }
  i32_be index = 0;
  for (int i = 0; i < RaceEvent::kListedGroups; i++) {
    ToGroup(&pools[i], &event->groups[i], event->list, &index);
  }
  index = 0;
  for (int i = RaceEvent::kListedGroups; i < RaceEvent::kGroups; i++) {
    ToGroupNoList(&pools[i], &event->groups[i], &index);
  }
  event->section_rival_waiting = 0;
  for (int k = 0; k < event->count; k++) {
    const RaceEventEntry& entry = event->list[k];
    if (entry.found != 0) {
      continue;
    }
    if (HasSectionCondition(&Item(g, entry.item_id)->unlock)) {
      event->on_stretch[2] = 0;
      event->on_stretch[3] = 0;
      event->on_stretch[0] = 0;
      event->on_stretch[1] = 0;
      event->section_rival_waiting = 1;
      break;
    }
  }
  *first_owned = FirstOwned(g, event);
  g.Call(sub_8258C940, block);  // free
  return true;
}

// RaceEvent::Destroy
void Destroy(Guest& g) {
  u32_be* pointer = At<u32_be>(kRaceEvent);
  if (*pointer == 0u) {
    return;
  }
  FreeEvent(g, At<RaceEvent>(*pointer));
  RaceEvent* event = At<RaceEvent>(*pointer);
  if (event != nullptr) {
    FreeEvent(g, event);          // ~RaceEvent.
    g.Call(sub_8258C868, event);  // operator delete
  }
  *pointer = 0;
}

// RaceEvent::Make: fails while the data tables are loading.
bool Make(Guest& g, const i32_be* mode, const i32_be* location, i32_be* first_owned) {
  if (g.Call(sub_821172C0) != 0) {  // DataTables::Loading
    return false;
  }
  u32_be* pointer = At<u32_be>(kRaceEvent);
  if (*pointer == 0u) {
    const uint32_t block = g.Call(sub_8258C000, uint32_t(sizeof(RaceEvent)));  // operator new
    if (block != 0) {
      Construct(At<RaceEvent>(block));
    }
    *pointer = block;
    if (block == 0) {
      return false;
    }
  }
  Init(g, At<RaceEvent>(*pointer), mode, location, first_owned);
  return true;
}

}  // namespace game::race_event

// --- Hooks ---

namespace {

using guest::At;
using guest::Guest;
using guest::i16_be;
using guest::i32_be;
namespace ev = game::race_event;
using game::EventCondition;
using game::EventGroup;
using game::EventPools;
using game::ItemRecord;
using game::ItemResult;
using game::ItemUnlock;
using game::RaceEvent;
using game::RaceEventEntry;
using game::track_route::Place;

const EventCondition* ConditionIn(const PPCRegister& r) { return At<EventCondition>(r.u32); }
RaceEvent* EventIn(const PPCRegister& r) { return At<RaceEvent>(r.u32); }

}  // namespace

#define SBX_RACE_EVENT_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                \
  if (!ev::On()) {                    \
    __imp__##name(ctx, base);         \
    return;                           \
  }                                   \
  Guest g(ctx, base);

// Conditions: r3 the condition, r4 &the item's level for kinds 21-23, Met
// and State. Return r3.
#define SBX_CONDITION(address, function)               \
  extern "C" REX_FUNC(address) {                       \
    SBX_RACE_EVENT_FALLBACK(address)                   \
    ctx.r3.s64 = ev::function(g, ConditionIn(ctx.r3)); \
  }
#define SBX_CONDITION_LEVEL(address, function)                                 \
  extern "C" REX_FUNC(address) {                                               \
    SBX_RACE_EVENT_FALLBACK(address)                                           \
    ctx.r3.s64 = ev::function(g, ConditionIn(ctx.r3), At<i16_be>(ctx.r4.u32)); \
  }

SBX_CONDITION(sub_8213ED60, DayAtLeast)
SBX_CONDITION(sub_8213EDE0, Weekday)
SBX_CONDITION(sub_8213E708, DayDivisible)
SBX_CONDITION(sub_8213EE70, DayDigit)
SBX_CONDITION(sub_8213EF10, DayDigitSum)
SBX_CONDITION(sub_8213F020, RaceCount22AtLeast)
SBX_CONDITION(sub_8213F090, RaceCountAtLeast)
SBX_CONDITION(sub_8213F100, WinsAtLeast)
SBX_CONDITION(sub_8213F170, WonCategoryCount)
SBX_CONDITION(sub_8213EFB0, MoneyAtLeast)
SBX_CONDITION(sub_8213F240, Float5976AtLeast)
SBX_CONDITION(sub_8213F288, MeanAtLeast)
SBX_CONDITION(sub_8213E7A0, RacedAll)
SBX_CONDITION(sub_8213E840, RacedCount)
SBX_CONDITION(sub_8213F2D0, Truncated5984AtLeast)
SBX_CONDITION(sub_8213F350, BestTimeAtLeast)
SBX_CONDITION(sub_8213E8D0, WonAll)
SBX_CONDITION(sub_8213E950, WinCount)
SBX_CONDITION(sub_8213F3D0, WonCategories)
SBX_CONDITION(sub_8213F488, WonSpecialItems)
SBX_CONDITION_LEVEL(sub_8213F578, FullCategories)
SBX_CONDITION_LEVEL(sub_8213F620, FullCategoriesAnyMode)
SBX_CONDITION_LEVEL(sub_8213E9D0, LocationCleared)
SBX_CONDITION(sub_8213EA90, Record6AtLeast)
SBX_CONDITION(sub_8213F6C0, Kind25)
SBX_CONDITION(sub_8213EB10, ModeStreak)
SBX_CONDITION(sub_8213F760, Count6004AtLeast)
SBX_CONDITION(sub_8213F7D0, Count6006AtLeast)
SBX_CONDITION(sub_8213F840, Count5862AtLeast)
SBX_CONDITION(sub_8213F8B0, DayFloatAtLeast)
SBX_CONDITION(sub_8213F8F8, GarageCountAtLeast)
SBX_CONDITION(sub_8213EB98, SectionRivalReady)
SBX_CONDITION(sub_8213F968, CarIdOneOf)
SBX_CONDITION(sub_8213FA60, SpecByte129OneOf)
SBX_CONDITION(sub_8213FB50, HasFlag)
SBX_CONDITION(sub_8213FBF0, EngineType7)
SBX_CONDITION(sub_8213FCB0, UsesCar0Parts)
SBX_CONDITION(sub_8213FD70, ModelYear1990s)
SBX_CONDITION(sub_8213FE30, Spec92Is4)
SBX_CONDITION(sub_8213FEF8, DistanceAtLeast)
SBX_CONDITION(sub_8213FF70, MostPowerAtLeast)
SBX_CONDITION(sub_82140040, NoTuning)
SBX_CONDITION(sub_82140160, TuningAtLeast)
SBX_CONDITION(sub_82140298, WeightLevelAtLeast)
SBX_CONDITION(sub_82140368, ComputerLevelAtLeast)
SBX_CONDITION(sub_82140438, AeroLevel8Set)
SBX_CONDITION(sub_821404D8, Setup148Set)
SBX_CONDITION(sub_82140578, Setup144Set)
SBX_CONDITION(sub_82140618, AnyAeroPart)
SBX_CONDITION(sub_82140718, AeroLevel3)
SBX_CONDITION(sub_82140810, StockTires)
SBX_CONDITION(sub_821408D0, MixedWheels)
SBX_CONDITION(sub_82140978, HasNitrous)
SBX_CONDITION(sub_82140A18, TuningSlotSet)
SBX_CONDITION(sub_82140AE0, HasDecal96)
SBX_CONDITION(sub_82140B88, AeroLevel5Is1Or2)
SBX_CONDITION(sub_82140C30, SlotSet)
SBX_CONDITION(sub_82140CC8, HasDecalImage101)
SBX_CONDITION(sub_82140E60, OptionByte1Is70)
SBX_CONDITION(sub_82140EE8, OptionBytesCount)
SBX_CONDITION(sub_82140FD8, Levels16And17AtMostMinus5)
SBX_CONDITION(sub_82141068, SameModelAtLeast)
SBX_CONDITION_LEVEL(sub_821411B0, Met)
SBX_CONDITION_LEVEL(sub_82141588, ConditionState)

// EventCondition::FloatAtLeast: r3 the condition, r4 &the float.
extern "C" REX_FUNC(sub_8213ED08) {
  SBX_RACE_EVENT_FALLBACK(sub_8213ED08)
  ctx.r3.s64 = ev::FloatAtLeast(g, ConditionIn(ctx.r3), *At<guest::f32_be>(ctx.r4.u32));
}

// EventCondition::CategoryMask: r3 &a level (halfword), r4 &a location, r5
// &a mode mask. Returns the 64-bit mask.
extern "C" REX_FUNC(sub_8213EC48) {
  SBX_RACE_EVENT_FALLBACK(sub_8213EC48)
  ctx.r3.u64 = ev::CategoryMask(g, *At<guest::u16_be>(ctx.r3.u32), *At<i32_be>(ctx.r4.u32),
                                *At<i32_be>(ctx.r5.u32));
}

// The unlocks: r3 the unlock block (an item's +40) or the item.
extern "C" REX_FUNC(sub_82141608) {  // Unlock::All
  SBX_RACE_EVENT_FALLBACK(sub_82141608)
  ctx.r3.s64 = ev::UnlockAll(g, At<ItemUnlock>(ctx.r3.u32));
}
extern "C" REX_FUNC(sub_82141668) {  // Unlock::Any
  SBX_RACE_EVENT_FALLBACK(sub_82141668)
  ctx.r3.s64 = ev::UnlockAny(g, At<ItemUnlock>(ctx.r3.u32));
}
extern "C" REX_FUNC(sub_8213EC10) {  // Unlock::HasSectionCondition
  SBX_RACE_EVENT_FALLBACK(sub_8213EC10)
  ctx.r3.s64 = ev::HasSectionCondition(At<ItemUnlock>(ctx.r3.u32)) ? 1 : 0;
}
extern "C" REX_FUNC(sub_821416C8) {  // Unlock::StateKind2
  SBX_RACE_EVENT_FALLBACK(sub_821416C8)
  ctx.r3.s64 = ev::UnlockStateKind2(g, At<ItemRecord>(ctx.r3.u32));
}
extern "C" REX_FUNC(sub_821417A0) {  // Unlock::StateKind5
  SBX_RACE_EVENT_FALLBACK(sub_821417A0)
  ctx.r3.s64 = ev::UnlockStateKind5(g, At<ItemRecord>(ctx.r3.u32));
}
extern "C" REX_FUNC(sub_82141848) {  // Unlock::State
  SBX_RACE_EVENT_FALLBACK(sub_82141848)
  ctx.r3.s64 = ev::UnlockState(g, At<ItemRecord>(ctx.r3.u32));
}

// Items::Beaten: r3 the save's item results, r4 &an item id (halfword).
extern "C" REX_FUNC(sub_82141EB0) {
  SBX_RACE_EVENT_FALLBACK(sub_82141EB0)
  ctx.r3.s64 = ev::ItemBeaten(g, At<ItemResult>(ctx.r3.u32), *At<i16_be>(ctx.r4.u32)) ? 1 : 0;
}

// Items::Available: r3 an item id.
extern "C" REX_FUNC(sub_82141F50) {
  SBX_RACE_EVENT_FALLBACK(sub_82141F50)
  ctx.r3.s64 = ev::ItemAvailable(g, ctx.r3.u32);
}

extern "C" REX_FUNC(sub_82141E70) {  // RaceEvent::Current
  SBX_RACE_EVENT_FALLBACK(sub_82141E70)
  ctx.r3.u64 = guest::AddressOf(ev::Current());
}
extern "C" REX_FUNC(sub_82141E80) {  // RaceEvent::Count
  SBX_RACE_EVENT_FALLBACK(sub_82141E80)
  ctx.r3.u64 = ev::Count();
}
extern "C" REX_FUNC(sub_82141A28) {  // RaceEvent::FirstOwned: r3 the event.
  SBX_RACE_EVENT_FALLBACK(sub_82141A28)
  ctx.r3.s64 = ev::FirstOwned(g, EventIn(ctx.r3));
}
extern "C" REX_FUNC(sub_82141E50) {  // RaceEvent::CurrentFirstOwned
  SBX_RACE_EVENT_FALLBACK(sub_82141E50)
  ctx.r3.s64 = ev::CurrentFirstOwned(g);
}

// RaceEvent::RaceEvent: r3 the event. Returns it.
extern "C" REX_FUNC(sub_821418A8) {
  SBX_RACE_EVENT_FALLBACK(sub_821418A8)
  ev::Construct(EventIn(ctx.r3));
}

// RaceEvent::SetMode: r3 the event, r4 &the mode, r5 &the location.
extern "C" REX_FUNC(sub_821418F0) {
  SBX_RACE_EVENT_FALLBACK(sub_821418F0)
  ev::SetMode(g, EventIn(ctx.r3), At<i32_be>(ctx.r4.u32), At<i32_be>(ctx.r5.u32));
}

// RaceEvent::FindRacer: r3 a list entry, r4 &the place pointer out (set
// when found).
extern "C" REX_FUNC(sub_82141950) {
  SBX_RACE_EVENT_FALLBACK(sub_82141950)
  Place* place = nullptr;
  const int32_t found = ev::FindRacer(g, At<RaceEventEntry>(ctx.r3.u32), &place);
  if (place != nullptr) {
    *At<guest::u32_be>(ctx.r4.u32) = guest::AddressOf(place);
  }
  ctx.r3.s64 = found;
}

// RaceEvent::GroupItem: r3 the event, r4 &a location, r5 &an index.
// Returns the item.
extern "C" REX_FUNC(sub_82141B48) {
  SBX_RACE_EVENT_FALLBACK(sub_82141B48)
  ctx.r3.u64 = ev::GroupItem(g, EventIn(ctx.r3), At<i32_be>(ctx.r4.u32), At<i32_be>(ctx.r5.u32));
}

// RaceEvent::SectionRival: r3 the event, r4 a place.
extern "C" REX_FUNC(sub_82141B98) {
  SBX_RACE_EVENT_FALLBACK(sub_82141B98)
  ctx.r3.s64 = ev::SectionRival(g, EventIn(ctx.r3), At<Place>(ctx.r4.u32));
}
extern "C" REX_FUNC(sub_82141E28) {  // RaceEvent::SectionRivalCurrent: r3 a place.
  SBX_RACE_EVENT_FALLBACK(sub_82141E28)
  ctx.r3.s64 = ev::SectionRivalCurrent(g, At<Place>(ctx.r3.u32));
}

// RaceEvent::PlaceUnlocked: r3 the event, r4 a place, r5 &place them.
extern "C" REX_FUNC(sub_821420C8) {
  SBX_RACE_EVENT_FALLBACK(sub_821420C8)
  ctx.r3.s64 = ev::PlaceUnlocked(g, EventIn(ctx.r3), At<Place>(ctx.r4.u32), At<i32_be>(ctx.r5.u32));
}
extern "C" REX_FUNC(sub_82142C60) {  // RaceEvent::PlaceUnlockedCurrent: r3 a place, r4 &place them.
  SBX_RACE_EVENT_FALLBACK(sub_82142C60)
  ctx.r3.s64 = ev::PlaceUnlockedCurrent(g, At<Place>(ctx.r3.u32), At<i32_be>(ctx.r4.u32));
}

// The groups: r3 the group (r4 the event's list).
extern "C" REX_FUNC(sub_82141D30) {  // EventGroup::Alloc
  SBX_RACE_EVENT_FALLBACK(sub_82141D30)
  ctx.r3.s64 = ev::AllocGroup(g, At<EventGroup>(ctx.r3.u32)) ? 1 : 0;
}
extern "C" REX_FUNC(sub_82141CE0) {  // EventGroup::Free
  SBX_RACE_EVENT_FALLBACK(sub_82141CE0)
  ev::FreeGroup(g, At<EventGroup>(ctx.r3.u32));
}
extern "C" REX_FUNC(sub_821425F8) {  // EventGroup::PromoteFlagged
  SBX_RACE_EVENT_FALLBACK(sub_821425F8)
  ev::PromoteFlagged(g, At<EventGroup>(ctx.r3.u32), At<RaceEventEntry>(ctx.r4.u32));
}
extern "C" REX_FUNC(sub_82142750) {  // EventGroup::SortOpen
  SBX_RACE_EVENT_FALLBACK(sub_82142750)
  ev::SortOpen(g, At<EventGroup>(ctx.r3.u32));
}
extern "C" REX_FUNC(sub_82142918) {  // EventGroup::PromoteUnlocked
  SBX_RACE_EVENT_FALLBACK(sub_82142918)
  ev::PromoteUnlocked(g, At<EventGroup>(ctx.r3.u32));
}

// r3 the event.
extern "C" REX_FUNC(sub_82141FA8) {  // RaceEvent::Alloc
  SBX_RACE_EVENT_FALLBACK(sub_82141FA8)
  ctx.r3.s64 = ev::AllocEvent(g, EventIn(ctx.r3)) ? 1 : 0;
}
extern "C" REX_FUNC(sub_82142050) {  // RaceEvent::Free
  SBX_RACE_EVENT_FALLBACK(sub_82142050)
  ev::FreeEvent(g, EventIn(ctx.r3));
}
extern "C" REX_FUNC(sub_82142C88) {  // RaceEvent::Refresh
  SBX_RACE_EVENT_FALLBACK(sub_82142C88)
  ctx.r3.s64 = ev::Refresh(g, EventIn(ctx.r3));
}
extern "C" REX_FUNC(sub_821430A8) {  // RaceEvent::RefreshCurrent
  SBX_RACE_EVENT_FALLBACK(sub_821430A8)
  ctx.r3.s64 = ev::RefreshCurrent(g);
}
extern "C" REX_FUNC(sub_821430C8) {  // RaceEvent::UpdateLocation: r3 &a location.
  SBX_RACE_EVENT_FALLBACK(sub_821430C8)
  ev::UpdateLocation(g, At<i32_be>(ctx.r3.u32));
}

// The pools: r3 the pools.
extern "C" REX_FUNC(sub_82142A80) {  // EventPools::AddRivalsOf: r4 &an item id.
  SBX_RACE_EVENT_FALLBACK(sub_82142A80)
  ev::AddRivalsOf(g, At<EventPools>(ctx.r3.u32), *At<i16_be>(ctx.r4.u32));
}
extern "C" REX_FUNC(sub_82142DE0) {  // EventPools::AddRivals: r4 an item.
  SBX_RACE_EVENT_FALLBACK(sub_82142DE0)
  ev::AddRivals(g, At<EventPools>(ctx.r3.u32), At<ItemRecord>(ctx.r4.u32));
}
extern "C" REX_FUNC(sub_821432D8) {  // EventPools::AddItem: r4 an item, r6 the item results.
  SBX_RACE_EVENT_FALLBACK(sub_821432D8)
  ev::AddItem(g, At<EventPools>(ctx.r3.u32), At<ItemRecord>(ctx.r4.u32), At<ItemResult>(ctx.r6.u32));
}
extern "C" REX_FUNC(sub_82142E58) {  // EventPools::Trim: r4 &the cap.
  SBX_RACE_EVENT_FALLBACK(sub_82142E58)
  ev::TrimPools(g, At<EventPools>(ctx.r3.u32), At<i16_be>(ctx.r4.u32));
}
// EventPools::CopyIds: r3 an id list, r4 the entries out, r5 the event's
// list, r6 &the running index, r7 &found.
extern "C" REX_FUNC(sub_82141DA8) {
  SBX_RACE_EVENT_FALLBACK(sub_82141DA8)
  ev::CopyIds(At<game::EventIdList>(ctx.r3.u32), At<game::EventGroupEntry>(ctx.r4.u32),
              At<RaceEventEntry>(ctx.r5.u32), At<i32_be>(ctx.r6.u32), *At<i32_be>(ctx.r7.u32));
}
// EventPools::ToGroup: r4 a group, r5 the event's list, r6 &the index.
extern "C" REX_FUNC(sub_82142AF8) {
  SBX_RACE_EVENT_FALLBACK(sub_82142AF8)
  ev::ToGroup(At<EventPools>(ctx.r3.u32), At<EventGroup>(ctx.r4.u32),
              At<RaceEventEntry>(ctx.r5.u32), At<i32_be>(ctx.r6.u32));
}
// EventPools::ToGroupNoList: r4 a group, r5 &the index.
extern "C" REX_FUNC(sub_82142B60) {
  SBX_RACE_EVENT_FALLBACK(sub_82142B60)
  ev::ToGroupNoList(At<EventPools>(ctx.r3.u32), At<EventGroup>(ctx.r4.u32), At<i32_be>(ctx.r5.u32));
}

// RaceEvent::Init: r3 the event, r4 &the mode, r5 &the location, r6 &the
// first owned item out.
extern "C" REX_FUNC(sub_821433D8) {
  SBX_RACE_EVENT_FALLBACK(sub_821433D8)
  const bool made = ev::Init(g, EventIn(ctx.r3), At<i32_be>(ctx.r4.u32), At<i32_be>(ctx.r5.u32),
                             At<i32_be>(ctx.r6.u32));
  ctx.r3.s64 = made ? 1 : 0;
}
extern "C" REX_FUNC(sub_82143780) {  // RaceEvent::Destroy
  SBX_RACE_EVENT_FALLBACK(sub_82143780)
  ev::Destroy(g);
}
// RaceEvent::Make: r3 &the mode, r4 &the location, r5 &the first owned
// item out.
extern "C" REX_FUNC(sub_821437E8) {
  SBX_RACE_EVENT_FALLBACK(sub_821437E8)
  const bool made = ev::Make(g, At<i32_be>(ctx.r3.u32), At<i32_be>(ctx.r4.u32), At<i32_be>(ctx.r5.u32));
  ctx.r3.s64 = made ? 1 : 0;
}
