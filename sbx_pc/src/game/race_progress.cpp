// Race progress (--native_race_states): the per-racer checks the race tick
// runs (route, time, laps, hits, finish, SP, item, rank) and their set-up.

#include "game/race_states.h"

#include "base/settings.h"
#include "game/data_tables.h"
#include "game/physics.h"
#include "game/race_world.h"
#include "game/track_route.h"
#include "game/vehicle.h"

#include <bit>
#include <cmath>
#include <climits>

#include <simde/x86/sse4.1.h>

SBX_SETTING_DECLARE(bool, native_race_states);

namespace game::race_states {

using guest::AddressOf;
using guest::At;
using guest::Guest;
using track_route::Place;
using track_route::Route;
using track_route::Section;

namespace {

// Values from the image's read-only data.
constexpr float kZero = 0.0f;                // 0x82000A24
constexpr float kOne = 1.0f;                 // 0x82000A20
constexpr float kMilliseconds = 1000.0f;     // 0x82001BD4
constexpr float kKilometers = 0.001f;        // 0x820029B0
constexpr float kCarHitDamage = 10.0f;       // 0x82001FB0
constexpr float kTrackHitDamage = 40.0f;     // 0x82001F88
constexpr float kHardHitSpeed = 230.0f;      // 0x8200974C
constexpr float kDrainGapMost = 200.0f;      // 0x82009740
constexpr float kDrainGapLeast = 50.0f;      // 0x82002534
constexpr float kDrainPerMeter = 28.0f;      // 0x82009788
constexpr float kDrainScale = 0.006666666828095913f;  // 0x820084D0
constexpr float kDrainBase = 4.0f;           // 0x820021B8
// Writable, read each time.
constexpr uint32_t kTickSeconds = 0x82609304;
constexpr int32_t kFullSp = 12000;
constexpr int32_t kHitHold = 15;  // ticks
constexpr uint32_t kMostHits = 999;
constexpr uint32_t kMostHitDamage = 500;


constexpr uint32_t kStageTimeChecks = 0x1 | ProgressChecks::kRank;
constexpr uint32_t kStageCourseChecks = ProgressChecks::kTime | 0x2 | ProgressChecks::kFinish |
                                        0x400 | ProgressChecks::kLaps;
constexpr uint32_t kBattleChecks = ProgressChecks::kDrainSp | 0x1;
constexpr uint32_t kBattleRacerChecks = ProgressChecks::kTime | ProgressChecks::kDamage | 0x400;

const Route* TheRoute() { return At<Route>(track_route::kRoute); }
const Section* SectionOf(int32_t number) { return TheRoute()->SectionAt(uint16_t(number)); }

RaceData* TheRaceData() { return At<RaceData>(*At<u32_be>(kRaceData)); }

// The game's scalar float math runs with flush-to-zero off.
void ScalarFloats(Guest& g) { g.ctx.fpscr.disableFlushMode(); }

// fmadds: rounded once.
float MulAdd(float a, float b, float c) {
  return float(std::fma(double(a), double(b), double(c)));
}

// fctiwz and fctidz as the recompiled code makes them.
int32_t TruncateToInt(double value) {
  if (std::isnan(value)) {
    return INT32_MIN;
  }
  if (value >= double(INT_MAX)) {
    return INT_MAX;
  }
  return simde_mm_cvttsd_si32(simde_mm_set_sd(value));
}
int64_t TruncateToInt64(double value) {
  if (std::isnan(value)) {
    return INT64_MIN;
  }
  if (value > double(LLONG_MAX)) {
    return LLONG_MAX;
  }
  return simde_mm_cvttsd_si64(simde_mm_set_sd(value));
}

// A float the recompiled code loads and stores again unchanged: on the PC
// its signaling NaN comes back quiet.
float Reloaded(float value) {
  if (std::isnan(value)) {
    return std::bit_cast<float>(std::bit_cast<uint32_t>(value) | 0x00400000u);
  }
  return value;
}

// vmsum3fp: flush-to-zero on, lanes in its order.
float SquaredLength(Guest& g, float x, float y, float z) {
  g.ctx.fpscr.enableFlushModeUnconditional();
  const simde__m128 v = simde_mm_set_ps(x, y, z, 1.0f);
  const float squared = simde_mm_cvtss_f32(simde_mm_dp_ps(v, v, 0xEF));
  g.ctx.fpscr.disableFlushModeUnconditional();
  return squared;
}

float CenterDistance(Guest& g, const track_route::Point3& from, const track_route::Point3& to) {
  const float dx = from.x - to.x;
  const float dy = from.y - to.y;
  const float dz = from.z - to.z;
  return std::sqrt(SquaredLength(g, dx, dy, dz));
}

// Time::Pack
uint32_t PackTime(Guest& g, int32_t milliseconds) {
  return g.Call(sub_82101850, milliseconds);
}

int32_t Racers(const RaceProgress* progress) { return int32_t(progress->entry.unknown_0); }

Place CarPlace(const Vehicle* vehicle) {
  return Place{int16_t(vehicle->route_position.section), int16_t(vehicle->route_position.slice)};
}

// Per racer when the race entry's +3912 is set, else the first. By guest
// address, as the original's arithmetic.
LapRecord* LapsOf(RaceProgress* progress, RaceEntryPart& result) {
  const uint32_t lap = progress->entry.unknown_3912 != 0 ? uint32_t(result.lap) : 0;
  return guest::Element<LapRecord>(AddressOf(result.laps), lap);
}

Vehicle* RacerVehicle(const ProgressEntry& slot) { return VehicleGet(slot.racer->vehicle); }

// Vehicle::GetSpeedKmh (recompiled)
double SpeedKmh(Guest& g, Vehicle* vehicle) {
  g.Call(sub_820BFF60, vehicle);
  return g.ctx.f1.f64;
}

bool LinksAheadTo(const Section* section, int32_t target) {
  for (int link = Section::kForward; link < Section::kForward + 3; link++) {
    if (section->links[link].section == target) {
      return true;
    }
  }
  return false;
}

}  // namespace

int32_t TimeMilliseconds(uint32_t time) {
  const int32_t total = int32_t((((time >> 16) & 0x7FFF) * 60 + ((time >> 10) & 0x3F)) * 1000 +
                                (time & 0x3FF));
  return (time & 0x80000000u) ? -total : total;
}

uint32_t TimeAdd(Guest& g, uint32_t a, uint32_t b) {
  return PackTime(g, TimeMilliseconds(a) + TimeMilliseconds(b));
}

uint32_t TimeSub(Guest& g, uint32_t a, uint32_t b) {
  return PackTime(g, TimeMilliseconds(a) - TimeMilliseconds(b));
}

bool TimeLess(uint32_t a, uint32_t b) { return TimeMilliseconds(a) < TimeMilliseconds(b); }
bool TimeGreater(uint32_t a, uint32_t b) { return TimeMilliseconds(a) > TimeMilliseconds(b); }

// `section`, else the first link beside it, that links ahead to `target`; else -1.
int32_t SectionBefore(int32_t section, int32_t target) {
  const Section* from = SectionOf(section);
  if (LinksAheadTo(from, target)) {
    return section;
  }
  for (int link = Section::kLeft; link < Section::kLeft + 4; link++) {
    const int32_t beside = from->links[link].section;
    if (beside != -1 && LinksAheadTo(SectionOf(beside), target)) {
      return beside;
    }
  }
  return -1;
}

bool SectionBeside(int32_t section, int32_t target) {
  if (section == target) {
    return true;
  }
  const Section* from = SectionOf(section);
  for (int link = Section::kLeft; link < Section::kLeft + 4; link++) {
    if (from->links[link].section == target) {
      return true;
    }
  }
  return false;
}

// Whether a link ahead of `from`, or one beside that, is a link ahead of
// `to`. Gives both links, or -1 and -1.
bool SectionsJoin(int32_t from, int32_t to, int32_t* link, int32_t* joined) {
  const Section* a = SectionOf(from);
  const Section* b = SectionOf(to);
  for (int i = Section::kForward; i < Section::kForward + 3; i++) {
    const int32_t ahead = a->links[i].section;
    if (ahead == -1) {
      break;
    }
    const Section* next = SectionOf(ahead);
    for (int j = Section::kLeft; j < Section::kLeft + 4; j++) {
      const int32_t beside = next->links[j].section;
      if (beside == -1) {
        continue;
      }
      for (int k = Section::kForward; k < Section::kForward + 3; k++) {
        const int32_t to_ahead = b->links[k].section;
        if (to_ahead == -1) {
          break;
        }
        if (ahead == to_ahead || beside == to_ahead) {
          *link = ahead;
          *joined = to_ahead;
          return true;
        }
      }
    }
  }
  *link = -1;
  *joined = -1;
  return false;
}

bool PlaceNotAfter(const Place& a, const Place& b) {
  return a.section < b.section || (a.section == b.section && a.slice <= b.slice);
}

// RoutePosition::MapToSection: onto a neighboring section. Plain sections of
// equal length, or ones sharing a link back, keep the slice (false when it's
// off `section`); otherwise matched by distance from the section's end.
bool MapToSection(Guest& g, int32_t section, Place* place) {
  const uint16_t at = uint16_t(place->section);
  if (int16_t(at) == section) {
    return true;
  }
  const Section* target = SectionOf(section);
  const Section* from = SectionOf(at);
  const bool special = target->Kind() == 4 || from->Kind() == 4 || target->Kind() == 1 ||
                       from->Kind() == 1;
  if (!special && uint16_t(from->slice_count) == uint16_t(target->slice_count)) {
    place->section = int16_t(section);
    return true;
  }
  for (int i = Section::kBack; i < Section::kBack + 3; i++) {
    const int32_t back = target->links[i].section;
    if (back == -1) {
      continue;
    }
    for (int j = Section::kBack; j < Section::kBack + 3; j++) {
      const int32_t from_back = from->links[j].section;
      if (from_back != -1 && back == from_back) {
        if (place->slice < target->slice_count) {
          place->section = int16_t(section);
          return true;
        }
        return false;
      }
    }
  }

  ScalarFloats(g);
  float behind = kZero;
  int16_t slice = int16_t(uint16_t(from->slice_count) - 1);
  track_route::Point3 center = from->SliceAt(slice).center;
  while (slice != place->slice) {
    slice = int16_t(slice - 1);
    const track_route::Point3 next = from->SliceAt(slice).center;
    behind = CenterDistance(g, center, next) + behind;
    center = next;
  }
  float mapped = kZero;
  slice = int16_t(uint16_t(target->slice_count) - 1);
  center = target->SliceAt(slice).center;
  while (slice != 0 && mapped < behind) {
    slice = int16_t(slice - 1);
    const track_route::Point3 next = target->SliceAt(slice).center;
    mapped = CenterDistance(g, center, next) + mapped;
    center = next;
  }
  place->section = int16_t(section);
  place->slice = slice;
  return true;
}

RaceProgress* CreateProgress(Guest& g) {
  const uint32_t block = g.Call(sub_8258C000, uint32_t(sizeof(RaceProgress)));  // operator new
  RaceProgress* progress = At<RaceProgress>(block);
  if (progress != nullptr) {
    for (RaceEntryPart& result : progress->entry.parts) {
      result.unknown_792 = kZero;
      result.unknown_796 = 0;
    }
  }
  *At<u32_be>(kRaceProgress) = block;
  return progress;
}

// RaceProgress::Reset
void ResetProgress(Guest& g, RaceProgress* progress) {
  g.Call(sub_821020F0, &progress->entry);  // RaceEntry::Reset
  for (ProgressEntry& slot : progress->entries) {
    slot.car_hit_hold = 0;
    slot.track_hit_hold = 0;
    slot.racer.address = 0;
    slot.section_count = 0;
    slot.unknown_528 = 2;
    slot.start.section = -1;
    slot.start.slice = -1;
  }
  for (ProgressHalfwords* list : {&progress->race_sections, &progress->path}) {
    for (auto& value : list->values) {
      value = -1;
    }
    list->count = 0;
  }
  progress->length = 0.0f;
  for (f32_be& distance : progress->lap_distances) {
    distance = 0.0f;
  }
  progress->stage_checks = 0;
  progress->racer_checks = 0;
  progress->unknown_7228 = 0;
  progress->item = 0xFFFFFFFFu;
  progress->track_damage = 1.0f;
  progress->car_damage = 1.0f;
}

// Stage types 1 and 3 are course races, 0 and 2 battles.
void SetChecks(RaceProgress* progress, int32_t kind, uint32_t stage_type, uint32_t stage_word) {
  progress->StageType() = int32_t(stage_type);
  progress->stage_checks = 0;
  progress->racer_checks = 0;
  if (stage_type == 1 || stage_type == 3) {
    progress->stage_checks = kStageTimeChecks;
    progress->racer_checks = kStageCourseChecks;
  } else if (stage_type == 0 || stage_type == 2) {
    if (kind == int32_t(game::RaceData::kPlayCareer) && stage_word != 0) {
      progress->stage_checks = ProgressChecks::kItem;
    }
    progress->stage_checks = progress->stage_checks | kBattleChecks;
    progress->racer_checks = kBattleRacerChecks;
  }
}

// After a stage: a held racer restarts and the stage flags are cleared.
void ReleaseRacers(Guest& g, RaceProgress* progress) {
  for (ProgressEntry& slot : progress->entries) {
    RaceRacer* racer = slot.racer;
    if (racer == nullptr) {
      continue;
    }
    if (racer->flags & RacerFlags::kHeld) {
      racer->flags |= RacerFlags::kRestart;
    }
    racer->flags &= ~RacerFlags::kHeld2;
    racer->flags &= ~RacerFlags::kHeld;
    racer->flags &= ~RacerFlags::kInStage;
    racer->flags &= ~RacerFlags::kOut;
    racer->flags &= ~RacerFlags::kItem;
  }
  g.Call(sub_8216F838, *At<u32_be>(kRaceRacers));  // RaceManager::Refresh
}

// RaceProgress::TickFraction: takes off the part of the tick past the line.
void TickFraction(Guest& g, RaceProgress* progress, int32_t racer, uint32_t* time) {
  Vehicle* vehicle = RacerVehicle(progress->entries[racer]);
  ScalarFloats(g);
  const float along = vehicle->track_state.along;
  const float per_tick = VehicleDistancePerFrame(g, vehicle);
  if (per_tick == kZero) {
    return;
  }
  const float past = (kOne - along / per_tick) * float(*At<f32_be>(kTickSeconds));
  const int32_t milliseconds = TruncateToInt(past * kMilliseconds);
  *time = PackTime(g, TimeMilliseconds(*time) - milliseconds);
}

// RaceProgress::FollowRoute: driving stats, the passed-section lists and the
// distance along the route. Leaving the route or a full list ends the race
// (reason 3).
RaceCheck FollowRoute(Guest& g, RaceProgress* progress, int32_t racer) {
  ProgressEntry& slot = progress->entries[racer];
  RaceEntryPart& result = progress->Result(racer);
  Vehicle* vehicle = RacerVehicle(slot);
  const CarInput input = *At<CarInput>(*guest::Element<u32_be>(kCarInputs, slot.racer->vehicle & 0xFF));
  if (input.brake != 0 || input.handbrake != 0) {
    result.braked = 1;
  }
  if (vehicle->dynamics.nitrous_on != 0) {
    result.nitrous_ticks += 1;
  }
  g.ctx.f1.f64 = SpeedKmh(g, vehicle);
  g.Call(sub_821017E8, &result.unknown_792, 0u, 1u);  // RunningMean::Add
  ScalarFloats(g);
  double top = Reloaded(result.top_speed);
  if (result.top_speed < SpeedKmh(g, vehicle)) {
    top = SpeedKmh(g, vehicle);
  }
  result.top_speed = float(top);
  const float per_tick = VehicleDistancePerFrame(g, vehicle);
  result.distance = MulAdd(per_tick, kKilometers, result.distance);

  Place place = CarPlace(vehicle);
  int16_t car_section = place.section;
  const int32_t count = slot.section_count;
  const int32_t last = slot.Section(count - 1);
  bool moved = true;
  const auto off_route = [] { return RaceCheck{1, 3}; };
  if (SectionBeside(car_section, last)) {
    if (!MapToSection(g, last, &place)) {
      const int32_t index = slot.section_count - 1;
      if (index >= ProgressEntry::kSections) {
        return off_route();
      }
      slot.Section(index) = place.section;
    }
    car_section = place.section;
  } else if (const int32_t before = SectionBefore(last, car_section); before != -1) {
    if (before != last && count - 1 < ProgressEntry::kSections) {
      slot.Section(count - 1) = int16_t(before);
    }
    if (slot.section_count >= ProgressEntry::kSections) {
      return off_route();
    }
    slot.Section(slot.section_count) = car_section;
    slot.section_count = slot.section_count + 1;
    ProgressHalfwords& race = progress->race_sections;
    const int32_t race_count = race.count;
    if (race_count < slot.section_count) {
      // The first racer this far.
      if (race_count >= ProgressEntry::kSections) {
        return off_route();
      }
      race.Value(race_count) = car_section;
      race.count = race.count + 1;
    } else {
      // Must match the race's section here: same, beside or joined.
      const int32_t index = slot.section_count - 1;
      const int32_t race_section = race.Value(index == -1 ? race_count - 1 : index);
      int32_t link = 0;
      int32_t joined = 0;
      if (!SectionBeside(race_section, car_section) &&
          !SectionsJoin(race_section, car_section, &link, &joined)) {
        return off_route();
      }
    }
  } else {
    // Back along the list.
    moved = false;
    for (int32_t index = count - 1; index >= 0; index--) {
      const int32_t listed = slot.Section(index);
      if (car_section == listed) {
        slot.section_count = index + 1;
        moved = true;
        break;
      }
      if (SectionBeside(car_section, listed)) {
        const bool mapped = MapToSection(g, listed, &place);
        car_section = place.section;
        if (!mapped) {
          if (index >= ProgressEntry::kSections) {
            return off_route();
          }
          slot.Section(index) = car_section;
        }
        slot.section_count = index + 1;
        moved = true;
        break;
      }
      if (const int32_t before = SectionBefore(listed, car_section); before != -1) {
        if (index < ProgressEntry::kSections) {
          slot.Section(index) = int16_t(before);
        }
        if (index + 1 >= ProgressEntry::kSections) {
          return off_route();
        }
        slot.Section(index + 1) = car_section;
        if (slot.section_count != index + 2) {
          slot.section_count = index + 2;
        }
        moved = true;
        break;
      }
    }
    // None found: no distance (the debug print is empty in this build).
  }

  // Still before the start slice.
  if (slot.section_count == 1 && car_section == progress->start.section &&
      place.slice < progress->start.slice) {
    moved = false;
  }
  if (moved) {
    result.route_distance = vehicle->track_state.along;
    Place from = progress->start;
    from.section = slot.sections[0];
    const float path = track_route::PathDistance(g, TheRoute(), from, place, slot.sections,
                                                 slot.section_count);
    ScalarFloats(g);
    result.route_distance = path + result.route_distance;
    if (!(result.route_distance < kZero)) {
      return {};
    }
  }
  result.route_distance = kZero;
  return {};
}

// RaceProgress::CountTime
RaceCheck CountTime(Guest& g, RaceProgress* progress, int32_t racer) {
  // By guest address, as the original's arithmetic.
  const uint32_t parts = AddressOf(progress) + uint32_t(offsetof(RaceProgress, entry.parts));
  RaceEntryPart* result = guest::Element<RaceEntryPart>(parts, uint32_t(racer));
  result->time_count += 1;
  result->time = g.Call(sub_821018B0, uint32_t(result->time_count));  // RaceTime::FromTicks
  return {};
}

// RaceProgress::CheckLap: at or past the next lap's place, and that far along
// the race's route.
RaceCheck CheckLap(Guest& g, RaceProgress* progress, int32_t racer) {
  Vehicle* vehicle = RacerVehicle(progress->entries[racer]);
  Place place = CarPlace(vehicle);
  // CourseRoutes::Get builds the route on the guest stack; copied as the original.
  guest::StackFrame frame(g.ctx, 480);
  const uint32_t made = frame.Local(288);
  const uint32_t route = frame.Local(96);
  const uint32_t copied = g.Call(sub_821000A0, made, int32_t(progress->Route().course));
  g.Call(sub_8258CB90, route, copied, 184u);  // memcpy
  RaceEntryPart& result = progress->Result(racer);
  LapRecord& laps = *LapsOf(progress, result);
  const uint32_t next = laps.count + 1;
  // Pairs::At: (-1, -1) past the fifth.
  const Place lap_place =
      int32_t(next) < 5 ? *guest::Element<Place>(route, next) : Place{int16_t(-1), int16_t(-1)};
  if (lap_place.section == -1 || !SectionBeside(lap_place.section, place.section)) {
    return {};
  }
  MapToSection(g, lap_place.section, &place);
  if (!PlaceNotAfter(lap_place, place)) {
    return {};
  }
  ScalarFloats(g);
  if (*guest::Element<f32_be>(AddressOf(progress->lap_distances), next) > result.route_distance) {
    return {};
  }
  uint32_t time = result.time;
  const uint32_t times = AddressOf(laps.times);
  for (uint32_t lap = 0; lap < laps.count; lap++) {
    time = TimeSub(g, time, *guest::Element<u32_be>(times, lap));
  }
  TickFraction(g, progress, racer, &time);
  *guest::Element<u32_be>(times, laps.count) = time;
  laps.count = laps.count + 1;
  return {};
}

// RaceProgress::CountHits: the lap's hit count goes up once a hit's hold runs out.
RaceCheck CountHits(Guest& g, RaceProgress* progress, int32_t racer) {
  ProgressEntry& slot = progress->entries[racer];
  RaceEntryPart& result = progress->Result(racer);
  Vehicle* vehicle = RacerVehicle(slot);
  LapRecord& laps = *LapsOf(progress, result);
  ScalarFloats(g);
  const auto count = [&](uint32_t touched, i32_be& hold, u32_be& lap_hits, u32_be& hits) {
    if (vehicle->contact_flags & touched) {
      if (!(vehicle->track_state.speed_kmh < kHardHitSpeed)) {
        result.hit_hard = 1;
      }
      if (hold == 0) {
        hold = kHitHold;
      }
    }
    if (hold > 0) {
      hold = hold - 1;
      if (hold <= 0 && (progress->racer_checks & ProgressChecks::kLapHits) != 0) {
        if (int32_t(lap_hits) < int32_t(kMostHits)) {
          lap_hits += 1;
        }
        hits = lap_hits;
      }
    }
  };
  count(Vehicle::kTouchedTrack, slot.track_hit_hold, laps.track_hits, result.track_hits);
  count(Vehicle::kTouchedObject, slot.car_hit_hold, laps.car_hits, result.car_hits);
  return {};
}

// RaceProgress::CheckFinish: reason 1 for the player's car, else 2.
RaceCheck CheckFinish(Guest& g, RaceProgress* progress, int32_t racer) {
  Vehicle* vehicle = RacerVehicle(progress->entries[racer]);
  Place place = CarPlace(vehicle);
  const Place& finish = progress->Route().last;
  if (!SectionBeside(finish.section, place.section)) {
    return {};
  }
  MapToSection(g, finish.section, &place);
  if (!PlaceNotAfter(finish, place)) {
    return {};
  }
  RaceEntryPart& result = progress->Result(racer);
  ScalarFloats(g);
  if (progress->length > result.route_distance) {
    return {};
  }
  uint32_t time = result.time;
  TickFraction(g, progress, racer, &time);
  result.time = time;
  return {1, (vehicle->in_world & 0x1) ? 1u : 2u};
}

// RaceProgress::Damage: battle hit SP loss. A CPU car only loses SP above a
// quarter of its start; car hits only count above 3,000 SP.
RaceCheck Damage(Guest& g, RaceProgress* progress, int32_t racer) {
  Vehicle* vehicle = RacerVehicle(progress->entries[racer]);
  RaceEntryPart& result = progress->Result(racer);
  if ((vehicle->in_world & 0x81) == 0 &&
      int32_t(uint32_t(result.unknown_788) * 25u) / 100 > int32_t(result.unknown_784)) {
    return {};
  }
  uint32_t damage = 0;
  const Contact* contact = At<Contact>(vehicle->dynamics.collision_object->contacts);
  if (contact != nullptr) {
    ScalarFloats(g);
    if (ContactObject(contact) != nullptr) {
      if (int32_t(result.unknown_784) > 3000) {
        damage = uint32_t(TruncateToInt64(progress->car_damage * kCarHitDamage));
      }
    } else {
      damage = uint32_t(TruncateToInt64(progress->track_damage * kTrackHitDamage));
    }
    float cost = float(double(uint64_t(damage)));
    const float strength = contact->strength;
    if (cost < cost * strength * kKilometers) {
      cost = cost * contact->strength * kKilometers;
    }
    damage = uint32_t(TruncateToInt64(cost));
  }
  uint32_t lost = damage << 1;
  if (lost > kMostHitDamage) {
    lost = kMostHitDamage;
  }
  const int32_t left = int32_t(uint32_t(result.unknown_784) - lost);
  result.unknown_784 = uint32_t(left > 0 ? left : 0);
  return {};
}

// RaceProgress::DrainSp: the car behind loses SP by the gap, only between the
// player (0x1) and a rival (0x2 or 0x80). Ends: first human out (3 if the
// second is too, else 2), second human or every rival out (1).
RaceCheck DrainSp(Guest& g, RaceProgress* progress) {
  for (int32_t a = 0; a < Racers(progress); a++) {
    ProgressEntry& slot = progress->entries[a];
    RaceEntryPart& behind = progress->Result(a);
    const Vehicle* car = RacerVehicle(slot);
    for (int32_t b = 0; b < Racers(progress); b++) {
      if (a == b) {
        continue;
      }
      const Vehicle* other = RacerVehicle(progress->entries[b]);
      RaceEntryPart& ahead = progress->Result(b);
      if (int32_t(ahead.unknown_784) <= 0) {
        continue;
      }
      ScalarFloats(g);
      const float from = behind.route_distance;
      const float to = ahead.route_distance;
      if (!(from < to)) {
        continue;
      }
      const uint32_t mine = car->in_world;
      const uint32_t theirs = other->in_world;
      const bool rivals = ((mine & 0x1) && (theirs & 0x2)) || ((mine & 0x80) && (theirs & 0x1)) ||
                          ((mine & 0x1) && (theirs & 0x80)) || ((mine & 0x2) && (theirs & 0x1));
      if (!rivals) {
        continue;
      }
      float gap = to - from;
      if (gap > kDrainGapMost) {
        gap = kDrainGapMost;
      }
      if (!(gap > kDrainGapLeast)) {
        continue;
      }
      const int32_t base = TruncateToInt(MulAdd((gap - kDrainGapLeast) * kDrainPerMeter, kDrainScale,
                                                kDrainBase));
      int32_t scaled;
      switch (uint32_t(slot.unknown_528)) {
        case 0: scaled = base * 6; break;
        case 1: scaled = base * 5; break;
        case 2: scaled = base * 4; break;
        case 3: scaled = base * 3; break;
        default: scaled = base * 2; break;
      }
      const int32_t drain = scaled / 4;
      const int32_t left = int32_t(behind.unknown_784) - drain;
      behind.unknown_784 = uint32_t(left > 0 ? left : 0);
    }
  }

  // The debug SP prints are empty in this build.
  int32_t first_human = kFullSp;
  int32_t second_human = kFullSp;
  int32_t out = 0;
  for (int32_t k = 0; k < Racers(progress); k++) {
    RaceRacer* manager_racer = progress->entries[k].racer;
    const RaceEntryPart& result = progress->Result(k);
    if (manager_racer->flags & RacerFlags::kFirstHuman) {
      first_human = int32_t(result.unknown_784);
    } else if (manager_racer->flags & RacerFlags::kSecondHuman) {
      second_human = int32_t(result.unknown_784);
    }
    if (int32_t(result.unknown_784) <= 0) {
      out++;
      manager_racer->flags |= RacerFlags::kOut;
    }
  }
  if (first_human == 0) {
    return {1, second_human == 0 ? 3u : 2u};
  }
  if (second_human == 0 || out >= Racers(progress) - 1) {
    return {1, 1};
  }
  return {};
}

// RaceProgress::CheckItem: a rival's kind-1 item fires at half SP or less.
RaceCheck CheckItem(Guest& g, RaceProgress* progress) {
  if (TheRaceData()->play_mode != game::RaceData::kPlayCareer) {
    return {};
  }
  for (int32_t k = 0; k < Racers(progress); k++) {
    const Vehicle* vehicle = RacerVehicle(progress->entries[k]);
    if ((vehicle->in_world & 0x2) == 0) {
      continue;
    }
    const RaceEntryPart& result = progress->Result(k);
    const RacerRecord& record = *guest::Element<RacerRecord>(
        AddressOf(TheRaceData()->racers.records), result.unknown_0);
    const int32_t item = record.unknown_3912;
    if (item == -1) {
      continue;
    }
    const ItemRecord* data = At<ItemRecord>(g.Call(sub_821172E0, item));  // DataTables::Item
    if (data->race_kind != 1) {
      continue;
    }
    if (int32_t(uint32_t(result.unknown_784) * 100u) / kFullSp <= 50) {
      for (i32_be& listed : progress->records) {
        listed = -1;
      }
      progress->records[0] = record.unknown_3912;
      return {9, 4};
    }
  }
  return {};
}


namespace {

// Flag 0x4.
const RaceRacer* FirstHuman(const RaceProgress* progress) {
  for (const ProgressEntry& slot : progress->entries) {
    const RaceRacer* racer = slot.racer;
    if (racer != nullptr && (racer->flags & RacerFlags::kFirstHuman) != 0) {
      return racer;
    }
  }
  return nullptr;
}

void SetStarts(RaceProgress* progress) {
  for (int32_t k = 0; k < Racers(progress); k++) {
    progress->entries[k].start = progress->start;
  }
}

// To every slot's list and the race's, while each has room.
void AppendToLists(RaceStates* states, int16_t section) {
  for (int k = 0; k < RaceProgress::kSlots; k++) {
    ProgressEntry& slot = states->progress->entries[k];
    if (slot.racer.address == 0 || slot.section_count >= ProgressEntry::kSections) {
      continue;
    }
    slot.Section(slot.section_count) = section;
    slot.section_count = slot.section_count + 1;
  }
  ProgressHalfwords& race = states->progress->race_sections;
  if (race.count < ProgressEntry::kSections) {
    race.Value(race.count) = section;
    race.count = race.count + 1;
  }
}

}  // namespace

// RaceProgress::StartRoute: battles start at the first human car, course
// stages at the course route's first place.
void StartRoute(Guest& g, RaceStates* states) {
  const int32_t type = states->progress->StageType();
  if (type != 3 && type != 1) {
    if (const RaceRacer* human = FirstHuman(states->progress)) {
      states->progress->start = CarPlace(VehicleGet(human->vehicle));
      SetStarts(states->progress);
    }
    AppendToLists(states, states->progress->start.section);
    if (states->progress->StageType() == 1) {
      RouteDistance(g, states->progress, states->progress->Route().course);
    }
    return;
  }
  {
    // CourseRoutes::Get builds the route on the stack; copied first.
    guest::StackFrame frame(g.ctx, 496);
    const uint32_t made = frame.Local(288);
    const uint32_t route = frame.Local(96);
    const uint32_t copied =
        g.Call(sub_821000A0, made, int32_t(states->progress->Route().course));  // CourseRoutes::Get
    g.Call(sub_8258CB90, route, copied, 184u);  // memcpy
    states->progress->start = *At<Place>(route);
  }
  SetStarts(states->progress);
  RouteDistance(g, states->progress, states->progress->Route().course);
  int16_t human_section = -1;
  if (const RaceRacer* human = FirstHuman(states->progress)) {
    human_section = int16_t(VehicleGet(human->vehicle)->route_position.section);
  }
  // Up to the human car's section or one beside it.
  const int32_t count = states->progress->path.count;
  for (int32_t found = 0; found < count; found++) {
    const int32_t section = states->progress->path.Value(found);
    if (human_section == section || SectionBeside(human_section, section)) {
      for (int32_t e = 0; e <= found; e++) {
        AppendToLists(states, states->progress->path.Value(e));
      }
      return;
    }
  }
}


// RaceProgress::RouteDistance helpers

namespace {

// Routes 0 to 5 follow any of three branches; 6 and 7 one at a time, in
// order. 255 is compared like the others.
constexpr uint8_t kRouteBranches[6][3] = {
    {2, 6, 255}, {1, 5, 255}, {4, 5, 14}, {3, 6, 13}, {11, 1, 255}, {12, 1, 255}};
constexpr uint8_t kRouteBranchOrder[2][14] = {
    {14, 4, 2, 12, 12, 2, 11, 11, 2, 4, 14, 255, 255, 255},
    {3, 1, 11, 11, 1, 12, 12, 1, 3, 3, 13, 8, 3, 255}};
constexpr int kLinksAhead[] = {Section::kForward, Section::kForward + 1, Section::kForward + 2};
constexpr int kLinksBeside[] = {Section::kLeft, Section::kLeft + 1, Section::kLeft + 2,
                                Section::kLeft + 3};

// A plain road (kinds 0 and 5) of the branch.
bool OnBranch(int16_t number, uint8_t branch) {
  const Section* section = SectionOf(number);
  return section->branch == branch && (section->Kind() == 0 || section->Kind() == 5);
}

void Extend(ProgressHalfwords& path, int16_t section) {
  path.count = path.count + 1;
  path.Value(path.count) = section;
}

// Pairs::Last: the place before the first of section -1. A start of -1 reads
// the word before the route, as the original does.
Place LastPlace(const CourseRouteEntry& route) {
  const uint32_t places = AddressOf(route.places);
  for (int k = 0; k < 5; k++) {
    if (uint16_t(route.places[k].section) == 0xFFFF) {
      return *guest::Element<Place>(places, uint32_t(k - 1));
    }
  }
  return route.places[4];
}

// Routes 0 to 5: links ahead first, then beside.
void WalkBranches(ProgressHalfwords& path, int32_t course_route, int16_t end) {
  const uint8_t* branches = kRouteBranches[course_route];
  bool reached = false;
  while (!reached) {
    const Section* at = SectionOf(path.Value(path.count));
    bool found = false;
    for (const int* links : {&kLinksAhead[0], &kLinksBeside[0]}) {
      const int count = links == kLinksAhead ? 3 : 4;
      for (int i = 0; i < count && !found; i++) {
        const int16_t next = at->links[links[i]].section;
        if (next == -1) {
          continue;
        }
        for (int b = 0; b < 3; b++) {
          if (OnBranch(next, branches[b])) {
            found = true;
            break;
          }
        }
        if (found) {
          reached = reached || next == end;
          Extend(path, next);
        }
      }
      if (found) {
        break;
      }
    }
  }
}

// Routes 6 and 7: a link to the next branch moves the order on, else the
// current branch.
void WalkBranchOrder(ProgressHalfwords& path, int32_t course_route, int16_t end) {
  const uint8_t* order = kRouteBranchOrder[course_route - 6];
  int place = 0;
  bool reached = false;
  while (!reached) {
    const Section* at = SectionOf(path.Value(path.count));
    const int next_place = place + 1;
    int tried = next_place < 14 ? next_place : 13;
    int16_t found = -1;
    for (;;) {
      const uint8_t branch = order[tried];
      for (const int* links : {&kLinksAhead[0], &kLinksBeside[0]}) {
        const int count = links == kLinksAhead ? 3 : 4;
        for (int i = 0; i < count; i++) {
          const int16_t next = at->links[links[i]].section;
          if (next != -1 && OnBranch(next, branch)) {
            found = next;
            break;
          }
        }
        if (found != -1) {
          break;
        }
      }
      if (found != -1) {
        break;
      }
      tried = place;
    }
    reached = reached || found == end;
    if (tried == next_place) {
      place = tried;
    }
    Extend(path, found);
  }
}

// Route 8, a loop.
void WalkLoop(ProgressHalfwords& path, int16_t end) {
  bool reached = false;
  while (!reached) {
    const Section* at = SectionOf(path.Value(path.count));
    for (int link : kLinksAhead) {
      const int16_t next = at->links[link].section;
      if (next != -1) {
        reached = reached || next == end;
        Extend(path, next);
        break;
      }
    }
  }
}

// Routes 11 on: the route's own section list. Reached through a link beside,
// that section replaces the step in the path and the list.
void WalkList(ProgressHalfwords& path, CourseRouteEntry* route, int16_t end) {
  bool reached = false;
  while (!reached) {
    const int32_t count = path.count;
    const int32_t target = *guest::Element<i32_be>(AddressOf(route->sections), uint32_t(count + 1));
    const Section* at = SectionOf(path.Value(count));
    bool ahead = false;
    for (int link : kLinksAhead) {
      const int16_t next = at->links[link].section;
      if (next != -1 && next == target) {
        ahead = true;
        break;
      }
    }
    if (ahead) {
      reached = reached || target == end;
      Extend(path, int16_t(target));
      continue;
    }
    for (int side : kLinksBeside) {
      const int16_t beside = at->links[side].section;
      if (beside == -1) {
        continue;
      }
      const Section* by = SectionOf(beside);
      bool joined = false;
      for (int link : kLinksAhead) {
        const int16_t next = by->links[link].section;
        if (next != -1 && next == target) {
          joined = true;
          break;
        }
      }
      if (joined) {
        reached = reached || target == end;
        path.Value(path.count) = beside;
        *guest::Element<i32_be>(AddressOf(route->sections), uint32_t(path.count)) = int32_t(beside);
        Extend(path, int16_t(target));
        break;
      }
    }
  }
}

}  // namespace

// RaceProgress::RouteDistance: the path, the race length and each lap's.
// Routes 9 and 10 have the start alone. A route that never reaches the finish
// loops forever, as the original.
void RouteDistance(Guest& g, RaceProgress* progress, int32_t course_route) {
  guest::StackFrame frame(g.ctx, 656);
  const uint32_t made = frame.Local(368);
  const uint32_t copy = frame.Local(176);
  g.Call(sub_8258CB90, copy, g.Call(sub_821000A0, made, course_route), uint32_t(sizeof(CourseRouteEntry)));  // CourseRoutes::Get, memcpy
  CourseRouteEntry* route = At<CourseRouteEntry>(copy);
  const Place start = route->places[0];
  const int16_t end = LastPlace(*route).section;
  ProgressHalfwords& path = progress->path;
  path.count = 0;
  path.values[0] = start.section;
  const bool loop_kind = course_route == 8 || course_route == 9 || course_route == 10;
  if (loop_kind) {
    if (course_route == 8) {
      WalkLoop(path, end);
      path.count = path.count + 1;
    } else {
      path.count = 1;
    }
  } else {
    if (course_route == 6 || course_route == 7) {
      WalkBranchOrder(path, course_route, end);
    } else if (uint32_t(course_route) <= 5) {
      WalkBranches(path, course_route, end);
    } else {
      WalkList(path, route, end);
    }
    path.count = path.count + 1;
  }
  const Place finish = LastPlace(*route);
  progress->length = track_route::PathDistance(g, TheRoute(), start, finish, path.values, path.count);
  for (int lap = 1; lap < 5; lap++) {
    const Place at = route->places[lap];
    int32_t length = path.count;
    if (loop_kind) {
      if (at.section == -1) {
        break;
      }
      if (at.section == path.values[0] &&
          (at.section != finish.section || at.slice != finish.slice)) {
        length = 1;
      }
    } else if (uint16_t(at.section) == 0xFFFF) {
      break;
    }
    progress->lap_distances[lap] = track_route::PathDistance(g, TheRoute(), start, at, path.values, length);
  }
}

// RaceProgress::Rank: the sorted list is on the guest stack; its nodes link
// by guest address.
void Rank(Guest& g, RaceProgress* progress) {
  guest::StackFrame frame(g.ctx, 1728);
  SortedList* list = At<SortedList>(frame.Local(80));
  list->Clear();
  for (int32_t k = 0; k < Racers(progress); k++) {
    RaceEntryPart& result = progress->Result(k);
    SortedListInsert(g, *list, AddressOf(&result), double(float(result.route_distance)));
  }
  // Last place first.
  int32_t place = Racers(progress) - 1;
  for (const SortedList::Node* node = list->smallest; node != nullptr; node = node->larger) {
    At<RaceEntryPart>(node->value)->place = place;
    place--;
  }
}

}  // namespace game::race_states

namespace {

using game::RaceCheck;
using game::RaceProgress;
using guest::At;
using guest::Guest;
using guest::u32_be;
namespace rs = game::race_states;

void StoreCheck(PPCContext& ctx, uint32_t out, RaceCheck check) {
  u32_be* words = At<u32_be>(out);
  words[0] = check.ended;
  words[1] = check.reason;
  ctx.r3.u64 = out;
}

}  // namespace

#define SBX_RACE_PROGRESS_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                   \
  if (!SBX_GET(native_race_states)) {    \
    __imp__##name(ctx, base);            \
    return;                              \
  }                                      \
  Guest g(ctx, base);

// Time::Add: [r3] + [r4].
extern "C" REX_FUNC(sub_820FF5A8) {
  SBX_RACE_PROGRESS_FALLBACK(sub_820FF5A8)
  ctx.r3.u64 = rs::TimeAdd(g, *At<u32_be>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32));
}

// Time::Sub: [r3] - [r4].
extern "C" REX_FUNC(sub_821600F8) {
  SBX_RACE_PROGRESS_FALLBACK(sub_821600F8)
  ctx.r3.u64 = rs::TimeSub(g, *At<u32_be>(ctx.r3.u32), *At<u32_be>(ctx.r4.u32));
}

// Time::Clamp: 0 to 99:59.999, the words at 0x820068BC and 0x820068C0.
extern "C" REX_FUNC(sub_820FF8E0) {
  SBX_RACE_PROGRESS_FALLBACK(sub_820FF8E0)
  const uint32_t time = ctx.r3.u32;
  const uint32_t least = *At<u32_be>(0x820068BC);
  const uint32_t most = *At<u32_be>(0x820068C0);
  ctx.r3.u64 = rs::TimeLess(time, least) ? least : rs::TimeGreater(time, most) ? most : time;
}

// RoutePosition::NotAfter
extern "C" REX_FUNC(sub_82160170) {
  SBX_RACE_PROGRESS_FALLBACK(sub_82160170)
  ctx.r3.u64 = rs::PlaceNotAfter(*At<game::track_route::Place>(ctx.r3.u32),
                                 *At<game::track_route::Place>(ctx.r4.u32))
                   ? 1
                   : 0;
}

// RouteSections::Before
extern "C" REX_FUNC(sub_82160D18) {
  SBX_RACE_PROGRESS_FALLBACK(sub_82160D18)
  ctx.r3.u64 = uint64_t(int64_t(rs::SectionBefore(int32_t(ctx.r3.u32), int32_t(ctx.r4.u32))));
}

// RouteSections::Beside
extern "C" REX_FUNC(sub_82160E20) {
  SBX_RACE_PROGRESS_FALLBACK(sub_82160E20)
  ctx.r3.u64 = rs::SectionBeside(int32_t(ctx.r3.u32), int32_t(ctx.r4.u32)) ? 1 : 0;
}

// RouteSections::Join: r5 and r6 the links out.
extern "C" REX_FUNC(sub_82160EA8) {
  SBX_RACE_PROGRESS_FALLBACK(sub_82160EA8)
  int32_t link = 0;
  int32_t joined = 0;
  const bool found = rs::SectionsJoin(int32_t(ctx.r3.u32), int32_t(ctx.r4.u32), &link, &joined);
  *At<guest::i32_be>(ctx.r5.u32) = link;
  *At<guest::i32_be>(ctx.r6.u32) = joined;
  ctx.r3.u64 = found ? 1 : 0;
}

// RoutePosition::MapToSection
extern "C" REX_FUNC(sub_82161800) {
  SBX_RACE_PROGRESS_FALLBACK(sub_82161800)
  ctx.r3.u64 =
      rs::MapToSection(g, int32_t(ctx.r3.u32), At<game::track_route::Place>(ctx.r4.u32)) ? 1 : 0;
}

// RaceProgress::Create: stored at [0x826C7D90].
extern "C" REX_FUNC(sub_82167748) {
  SBX_RACE_PROGRESS_FALLBACK(sub_82167748)
  ctx.r3.u64 = guest::AddressOf(rs::CreateProgress(g));
}

// RaceProgress::Reset
extern "C" REX_FUNC(sub_821627B0) {
  SBX_RACE_PROGRESS_FALLBACK(sub_821627B0)
  rs::ResetProgress(g, At<RaceProgress>(ctx.r3.u32));
}

// RaceProgress::SetChecks: r6 the stage's word +4.
extern "C" REX_FUNC(sub_82162888) {
  SBX_RACE_PROGRESS_FALLBACK(sub_82162888)
  rs::SetChecks(At<RaceProgress>(ctx.r3.u32), int32_t(ctx.r4.u32), ctx.r5.u32, ctx.r6.u32);
}

// RaceProgress::ReleaseRacers
extern "C" REX_FUNC(sub_82161310) {
  SBX_RACE_PROGRESS_FALLBACK(sub_82161310)
  rs::ReleaseRacers(g, At<RaceProgress>(ctx.r3.u32));
}

// RaceProgress::TickFraction
extern "C" REX_FUNC(sub_82160FE8) {
  SBX_RACE_PROGRESS_FALLBACK(sub_82160FE8)
  u32_be* word = At<u32_be>(ctx.r5.u32);
  uint32_t time = *word;
  rs::TickFraction(g, At<RaceProgress>(ctx.r3.u32), int32_t(ctx.r4.u32), &time);
  *word = time;
}

// Per-racer checks: r3 the two-word answer, r4 the progress, r5 the racer.
#define SBX_RACER_CHECK(address, function)                                                  \
  extern "C" REX_FUNC(address) {                                                            \
    SBX_RACE_PROGRESS_FALLBACK(address)                                                     \
    const uint32_t out = ctx.r3.u32;                                                        \
    StoreCheck(ctx, out, function(g, At<RaceProgress>(ctx.r4.u32), int32_t(ctx.r5.u32))); \
  }
SBX_RACER_CHECK(sub_82161B20, rs::FollowRoute)  // RaceProgress::FollowRoute
SBX_RACER_CHECK(sub_82160CB0, rs::CountTime)    // RaceProgress::CountTime
SBX_RACER_CHECK(sub_82161F60, rs::CheckLap)     // RaceProgress::CheckLap
SBX_RACER_CHECK(sub_82162DD8, rs::CountHits)    // RaceProgress::CountHits
SBX_RACER_CHECK(sub_82162CE8, rs::CheckFinish)  // RaceProgress::CheckFinish
SBX_RACER_CHECK(sub_821620F8, rs::Damage)       // RaceProgress::Damage
#undef SBX_RACER_CHECK

// RaceProgress::DrainSp
extern "C" REX_FUNC(sub_82162F70) {
  SBX_RACE_PROGRESS_FALLBACK(sub_82162F70)
  const uint32_t out = ctx.r3.u32;
  StoreCheck(ctx, out, rs::DrainSp(g, At<RaceProgress>(ctx.r4.u32)));
}

// RaceProgress::CheckItem
extern "C" REX_FUNC(sub_821632B8) {
  SBX_RACE_PROGRESS_FALLBACK(sub_821632B8)
  const uint32_t out = ctx.r3.u32;
  StoreCheck(ctx, out, rs::CheckItem(g, At<RaceProgress>(ctx.r4.u32)));
}

// RaceProgress::StartRoute
extern "C" REX_FUNC(sub_821614A0) {
  SBX_RACE_PROGRESS_FALLBACK(sub_821614A0)
  rs::StartRoute(g, At<game::RaceStates>(ctx.r3.u32));
}

// RaceProgress::RouteDistance
extern "C" REX_FUNC(sub_821601D8) {
  SBX_RACE_PROGRESS_FALLBACK(sub_821601D8)
  rs::RouteDistance(g, At<RaceProgress>(ctx.r3.u32), int32_t(ctx.r4.u32));
}

// RaceProgress::Rank
extern "C" REX_FUNC(sub_82160C28) {
  SBX_RACE_PROGRESS_FALLBACK(sub_82160C28)
  rs::Rank(g, At<RaceProgress>(ctx.r3.u32));
}
