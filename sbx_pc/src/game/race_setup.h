// Race set-up records: car records, stages, the course record and the race data.

#pragma once

#include "game/car_spec.h"
#include "game/guest_types.h"
#include "game/track_route.h"

namespace game {

struct SaveData;  // game/save_data.h

using guest::f32_be;
using guest::i16_be;
using guest::i32_be;
using guest::ptr;
using guest::u16_be;
using guest::u32_be;

struct Decal {
  f32_be scale[2];
  f32_be unknown_8[3];
  u16_be unknown_20;
  uint8_t unknown_22;
  uint8_t unknown_23;
  i32_be image;
  u32_be unknown_28;  // 1: flipped (the build's scale was below 0).
};
GUEST_SIZE(Decal, 32);
GUEST_OFFSET(Decal, image, 24);

struct DecalBuild {
  f32_be scale_x;  // Below 0: mirrored.
  f32_be scale_y;
  f32_be unknown_8[3];
  u32_be unknown_20;  // Low halfword: Decal::unknown_20.
  u32_be unknown_24;  // Low byte: Decal::unknown_22.
  u32_be unknown_28;  // Low byte: Decal::unknown_23.
  i32_be image;
};
GUEST_SIZE(DecalBuild, 36);

// A rival's or saved car, as Car::FromBuild reads it.
struct CarBuild {
  struct Slot {
    u32_be unknown_0;
    u32_be unknown_4;
    i32_be values[3];
  };
  static constexpr int kDecalGroups = 12;

  f32_be ratio_steps[7];  // Final drive and gears 1 to 6: x (1 + 0.05 x step).
  u32_be levels[23];      // In the build's order.
  u32_be engine_stage;
  u32_be intake_level;
  u32_be computer_level;
  u32_be unknown_132;
  u32_be nitrous_level;
  u32_be transmission_level;
  u32_be drivetrain_level;
  u32_be suspension_level;
  u32_be brake_level;
  u32_be unknown_156;
  u32_be differential_level;
  u32_be differential_type;
  u32_be weight_level;
  u32_be front_tire_grade;
  u32_be front_tire_type;
  u32_be rear_tire_grade;
  u32_be rear_tire_type;
  u32_be aero_levels[11];  // The car's, but for 4 and 5 swapped.
  i32_be front_wheel;      // Model x 10 + wheel.
  u32_be front_inch_up;
  i32_be rear_wheel;
  u32_be rear_inch_up;
  u32_be unknown_248;
  u32_be unknown_252;
  u32_be unknown_256;
  u32_be unknown_260[3];
  uint8_t unknown_272[60];
  Slot slots[3];
  DecalBuild decals[6];
  DecalBuild decal_groups[kDecalGroups][5];  // Eight of them go to the car's 40 decals.
  u32_be options[4];  // CarOptions, as words.
  u32_be car_id;
  i32_be unknown_2788;
  u32_be unknown_2792;
  u32_be unknown_2796;
  u32_be unknown_2800;
  u32_be unknown_2804;
};
GUEST_SIZE(CarBuild, 2808);
GUEST_OFFSET(CarBuild, levels, 28);
GUEST_OFFSET(CarBuild, engine_stage, 120);
GUEST_OFFSET(CarBuild, aero_levels, 188);
GUEST_OFFSET(CarBuild, front_wheel, 232);
GUEST_OFFSET(CarBuild, unknown_260, 260);
GUEST_OFFSET(CarBuild, slots, 332);
GUEST_OFFSET(CarBuild, decals, 392);
GUEST_OFFSET(CarBuild, decal_groups, 608);
GUEST_OFFSET(CarBuild, options, 2768);
GUEST_OFFSET(CarBuild, car_id, 2784);

// Car +16.
struct CarSettings {
  u16_be unknown_0[9];
  uint8_t unknown_18[2];
  f32_be final_drive;
  f32_be gear_ratios[8];  // Forward gears.
  uint8_t levels[23];  // +56: 2, 2, 2, 2, 3, 7, then 0s, 10 and 0 after a reset.
  uint8_t unknown_79;
};
GUEST_SIZE(CarSettings, 80);
GUEST_OFFSET(CarSettings, levels, 56);

// Car +1568.
struct CarOptions {
  uint8_t bytes[11];
  uint8_t unknown_11;
  u32_be unknown_12;
};
GUEST_SIZE(CarOptions, 16);

struct CarSlot {
  u32_be unknown_0;
  u32_be unknown_4;
  f32_be values[3];
};
GUEST_SIZE(CarSlot, 20);

// Five of these follow a car's tuning levels: (1, 0, 0) after a reset.
struct TuningSlot {
  u32_be unknown_0;
  u32_be unknown_4;
  u32_be unknown_8;
};
GUEST_SIZE(TuningSlot, 12);

// The settings and the working spec copy Car::Refresh builds from them
// (cleared by sub_820CD3B8).
struct CarSetup {
  u32_be unknown_0;
  u32_be has_flag;  // CarTuning::Reset's flag from the spec's byte.
  i32_be engine_stage;
  u32_be has_flag_copy;  // has_flag == 1.
  i32_be intake_level;  // Torque; with the engine stage, engine heat (VehicleStatus::Update).
  u32_be unknown_20;
  i32_be computer_level;  // Torque curve; 3 or more sets backfire_on.
  i32_be nitrous_level;  // 0 to 6. The car data's set-up also adds rear mass by it, maybe as the exhaust level.
  i32_be transmission_level;  // Shortens the shifts.
  i32_be drivetrain_level;
  i32_be suspension_level;  // Stiffens the springs.
  u32_be unknown_44;
  i32_be brake_level;
  i32_be differential_type;
  i32_be differential_level;
  i32_be weight_level;  // Lowers the car and its mass.
  i32_be front_tire_type;
  u32_be front_tire_grade;
  i32_be rear_tire_type;
  u32_be rear_tire_grade;
  i32_be front_wheel;  // 0: the stock wheel.
  i32_be front_inch_up;
  i32_be rear_wheel;
  i32_be rear_inch_up;
  i32_be aero_levels[11];
  u32_be unknown_140[3];
  u32_be unknown_152;  // Set: 10 kg off the front.
  u32_be unknown_156[3];
  u32_be unknown_168;  // 3 after a reset.
  u32_be unknown_172;
  TuningSlot slots_176[5];  // (1, 0, 0) after a reset.
  uint8_t unknown_236[8];
  SpecBlock2 block2;
  uint8_t unknown_584[12];
  SpecBlock1 block1;
  EngineStage engine;
  Tire front_tire;
  Tire rear_tire;
  SpecWheel front_wheel_record;
  SpecWheel rear_wheel_record;
  SpecPaints paints;
  AeroPart aero_parts[6];  // Tables 74 to 77, 78 or 79 by aero level 5, 80.
  AeroPart36 body_kits[2];  // Tables 81 and 82.
  f32_be front_width_change;  // From the inch-ups.
  f32_be rear_width_change;
  uint8_t unknown_2240[4];
};
GUEST_SIZE(CarSetup, 2244);
GUEST_OFFSET(CarSetup, engine_stage, 8);
GUEST_OFFSET(CarSetup, intake_level, 16);
GUEST_OFFSET(CarSetup, nitrous_level, 28);
GUEST_OFFSET(CarSetup, front_tire_type, 64);
GUEST_OFFSET(CarSetup, aero_levels, 96);
GUEST_OFFSET(CarSetup, unknown_168, 168);
GUEST_OFFSET(CarSetup, slots_176, 176);
GUEST_OFFSET(CarSetup, block2, 244);
GUEST_OFFSET(CarSetup, block1, 596);
GUEST_OFFSET(CarSetup, engine, 1236);
GUEST_OFFSET(CarSetup, front_tire, 1440);
GUEST_OFFSET(CarSetup, front_wheel_record, 1624);
GUEST_OFFSET(CarSetup, paints, 1720);
GUEST_OFFSET(CarSetup, aero_parts, 1992);
GUEST_OFFSET(CarSetup, body_kits, 2160);
GUEST_OFFSET(CarSetup, front_width_change, 2232);

// Read by Vehicle::SetupFromCar.
struct Car {
  u16_be unknown_0;
  u16_be unknown_2;
  i16_be unknown_4;
  u16_be unknown_6;
  u16_be unknown_8;
  uint8_t unknown_10;
  uint8_t unknown_11;
  u32_be car_id;  // Params::GetCarSpec
  CarSettings settings;
  Decal decals_96[6];
  Decal decals_288[40];
  CarOptions options;
  CarSlot slots[3];
  CarSetup setup;
  u32_be unknown_3888;  // 0x8: no collisions with other cars (Racers::CarsCollide).
  u32_be unknown_3892;
};
GUEST_OFFSET(Car, settings, 16);
GUEST_OFFSET(Car, decals_96, 96);
GUEST_OFFSET(Car, decals_288, 288);
GUEST_OFFSET(Car, options, 1568);
GUEST_OFFSET(Car, slots, 1584);
GUEST_OFFSET(Car, setup, 1644);
GUEST_OFFSET(Car, unknown_3888, 3888);
GUEST_SIZE(Car, 3896);

struct RacerRecord {
  Car car;
  uint8_t unknown_3896[8];
  track_route::Place start;  // Racers::SetStart; -1, -1 from Init.
  f32_be start_speed;        // km/h
  i32_be unknown_3912;
  i32_be unknown_3916;
  f32_be unknown_3920;
  u32_be unknown_3924;
  uint8_t unknown_3928[8];
};
GUEST_SIZE(RacerRecord, 3936);
GUEST_OFFSET(RacerRecord, start, 3904);
GUEST_OFFSET(RacerRecord, start_speed, 3908);
GUEST_OFFSET(RacerRecord, unknown_3920, 3920);

struct Racers {
  static constexpr int kRecords = 113;

  RacerRecord records[kRecords];
  // [0] the racer count (Racers::Add's next record); [1] added by
  // Race::AddRacer (2 with play mode 6: the cockpit camera may take the second
  // car model); [2] set: Racers::SetStart adds the 16 traffic records and the
  // course record key is 0.
  u32_be unknown_444768[4];

  // Racers::IndexOf (sub_820FFB48): by unknown_3912.
  int32_t IndexOf(int32_t id) const {
    for (int32_t i = 0; i < kRecords; i++) {
      if (int32_t(records[i].unknown_3912) == id) {
        return i;
      }
    }
    return -1;
  }
};
GUEST_SIZE(Racers, 444784);

// A course record's block is a copy of the best one.
struct LapRecord {
  u32_be times[15];  // Time words.
  u32_be count;
  u32_be unknown_64;
  u32_be track_hits;  // Hard hits, 999 at most.
  u32_be car_hits;    // Hard hits by other cars.
};
GUEST_SIZE(LapRecord, 76);
GUEST_OFFSET(LapRecord, count, 60);
GUEST_OFFSET(LapRecord, track_hits, 68);

// `next` is -1 after the last.
struct CourseSlot {
  i16_be next;
  u16_be index;
};
GUEST_SIZE(CourseSlot, 4);

// A race's result.
struct CourseEntry {
  u32_be words[5];
  u32_be times[2];  // Time words; their sum is the total.
};
GUEST_SIZE(CourseEntry, 28);

struct CourseRecord {
  CourseSlot slots[10];
  u16_be unknown_40;
  i16_be unknown_42;
  i16_be unknown_44;
  i16_be unknown_46;
  u16_be unknown_48;
  uint8_t unknown_50[2];
  CourseEntry entries[10];  // By slot index.
  LapRecord block;
};
GUEST_SIZE(CourseRecord, 408);
GUEST_OFFSET(CourseRecord, entries, 52);
GUEST_OFFSET(CourseRecord, block, 332);

// unknown_0 is the racer id; -1 ends the list.
struct StagePair {
  i32_be unknown_0;
  u32_be unknown_4;
};
GUEST_SIZE(StagePair, 8);

struct Stage {
  u32_be unknown_0;  // Type.
  u32_be unknown_4;
  u32_be unknown_8;
  uint8_t unknown_12[12];
  u32_be unknown_24[4];  // A CourseRoute (Stages::SetRoute).
  uint8_t unknown_40[4];
  StagePair pairs[4];
  u32_be unknown_76;
};
GUEST_SIZE(Stage, 80);
GUEST_OFFSET(Stage, unknown_24, 24);
GUEST_OFFSET(Stage, pairs, 44);

struct Stages {
  Stage stages[10];
  u32_be unknown_800;
  u32_be unknown_804;  // The current stage.
  u32_be unknown_808;
  CourseRecord course;
  u32_be camera_flags;  // RaceData::camera_flags; kept by Stages::Clear.

  // -1: the current one. Unchecked, as the game.
  Stage& StageAt(int32_t index) {
    const uint32_t i = index == -1 ? uint32_t(unknown_804) : uint32_t(index);
    return *guest::Element<Stage>(guest::AddressOf(stages), i);
  }
  // Stages::IsType2Or3 (sub_820FFD80).
  bool IsType2Or3(int32_t index) {
    const uint32_t type = StageAt(index).unknown_0;
    return type == 2 || type == 3;
  }
  // Stages::HasRacer (sub_820FFE48)
  bool HasRacer(int32_t racer, int32_t index) {
    for (const StagePair& pair : StageAt(index).pairs) {
      if (pair.unknown_0 == -1) {
        return false;
      }
      if (pair.unknown_0 == racer) {
        return true;
      }
    }
    return false;
  }
  // Stages::SetType (sub_820FFBA0): index -1 appends; type 4 is none.
  void SetType(int32_t type, int32_t index) {
    if (type == 4) {
      return;
    }
    if (index == -1) {
      guest::Element<Stage>(guest::AddressOf(stages), unknown_800)->unknown_0 = type;
      unknown_800 = unknown_800 + 1;
    } else {
      guest::Element<Stage>(guest::AddressOf(stages), uint32_t(index))->unknown_0 = type;
    }
  }
};
GUEST_SIZE(Stages, 1224);
GUEST_OFFSET(Stages, course, 812);

struct RaceEntryPart {
  u32_be unknown_0;
  u32_be unknown_4;
  i32_be place;  // 0 is the leader.
  u32_be time_count;  // Ticks.
  u32_be time;        // Time word.
  LapRecord laps[10];
  u32_be nitrous_ticks;
  u32_be unknown_784;
  u32_be unknown_788;
  f32_be unknown_792;  // With unknown_796, a RunningMean.
  u32_be unknown_796;
  f32_be top_speed;  // km/h
  u32_be hit_hard;
  u32_be track_hits;  // Copied from the lap.
  u32_be car_hits;
  f32_be distance;  // km
  f32_be unknown_820;
  f32_be route_distance;  // Along the race's route.
  f32_be unknown_828;
  u32_be lap;  // The lap record in use when laps count by racer.
  uint8_t unknown_836[128];
  u16_be unknown_964;
  uint8_t unknown_966[2];
  u32_be braked;  // Brake or handbrake used.
};
GUEST_SIZE(RaceEntryPart, 972);
GUEST_OFFSET(RaceEntryPart, unknown_4, 4);
GUEST_OFFSET(RaceEntryPart, time_count, 12);
GUEST_OFFSET(RaceEntryPart, laps, 20);
GUEST_OFFSET(RaceEntryPart, nitrous_ticks, 780);
GUEST_OFFSET(RaceEntryPart, unknown_784, 784);
GUEST_OFFSET(RaceEntryPart, top_speed, 800);
GUEST_OFFSET(RaceEntryPart, route_distance, 824);
GUEST_OFFSET(RaceEntryPart, lap, 832);
GUEST_OFFSET(RaceEntryPart, unknown_964, 964);
GUEST_OFFSET(RaceEntryPart, braked, 968);

struct RaceEntry {
  u32_be unknown_0;
  RaceEntryPart parts[4];
  uint8_t unknown_3892[16];  // A CourseRoute, reset by Route::Reset (sub_82101B18).
  u32_be unknown_3908;
  u32_be unknown_3912;
  i32_be wall_mode;  // Progress entry: 1 or 3 keeps walls of kinds 16-41 in race mode 5.
  u32_be unknown_3920;
  u32_be unknown_3924;
  uint8_t unknown_3928[4];
  u32_be clock_ticks;  // Progress entry: the race clock.
};
GUEST_SIZE(RaceEntry, 3936);
GUEST_OFFSET(RaceEntry, unknown_3892, 3892);
GUEST_OFFSET(RaceEntry, wall_mode, 3916);
GUEST_OFFSET(RaceEntry, unknown_3908, 3908);
GUEST_OFFSET(RaceEntry, clock_ticks, 3932);

struct RaceEntries {
  static constexpr int kEntries = 97;

  RaceEntry entries[kEntries];
  u32_be unknown_381792;
  u32_be unknown_381796;
};
GUEST_SIZE(RaceEntries, 381800);

// RaceData +4, Stage +24, RaceEntry +3892.
struct CourseRoute {
  i32_be course;
  i32_be route;
  track_route::Place first;
  track_route::Place last;
};
GUEST_SIZE(CourseRoute, 16);

// CourseRoutes::Get (sub_821000A0): start, up to four lap places, finish
// (the last before section -1). `sections`: routes 0 to 7 the places'
// sections, routes 11 on the path after the start (-1 ends). unknown_180:
// 5,400, 8,000, 4,000 or 12,000 for routes 0 to 7 in pairs, else 2,000;
// nothing reads it. A row of the CourseRoutes table (game/course_tables.h).
struct CourseRouteEntry {
  static constexpr int kSections = 40;

  track_route::Place places[5];
  i32_be sections[kSections];
  f32_be unknown_180;
};
GUEST_SIZE(CourseRouteEntry, 184);
GUEST_OFFSET(CourseRouteEntry, sections, 20);
GUEST_OFFSET(CourseRouteEntry, unknown_180, 180);

// `count` is by weight.
struct RunningMean {
  f32_be mean;
  i32_be count;
};
GUEST_SIZE(RunningMean, 8);

// RaceRacers' records, from +4.
struct RaceRacer {
  static constexpr uint32_t kEntry = 0x1;        // RaceManager::AddRacers
  static constexpr uint32_t kTraffic = 0x2;
  static constexpr uint32_t kHuman = 0x4;        // First player.
  static constexpr uint32_t kSecondHuman = 0x8;
  static constexpr uint32_t kStage = 0x10;       // Placed at its record's start.
  static constexpr uint32_t kRestart = 0x20;     // Record's 0x100; the race event clears it
                                                 // when it finds its racer.
  static constexpr uint32_t kFlag20 = kRestart;
  static constexpr uint32_t kActive = 0x40;      // Has a vehicle.
  static constexpr uint32_t kOut = 0x80;
  static constexpr uint32_t kReset = 0x200;      // Vehicle set up or reset.
  static constexpr uint32_t kItem = 0x400;       // Sorted after the humans.
  static constexpr uint32_t kFlag800 = 0x800;

  u32_be flags;
  i32_be unknown_4;  // Entry index (traffic: model 0 to 15); -1 when made (traffic 0).
  track_route::Place place;
  f32_be unseen_ticks;  // Without a vehicle: ticks since the place last moved a slice.
  u32_be traffic_pick;  // Running model pick, 42 at most.
  u32_be vehicle;  // Vehicle::Get handle, or 0xFFFFFFFF.
  i32_be record;   // RaceData racer record index.
};
GUEST_OFFSET(RaceRacer, place, 8);
GUEST_OFFSET(RaceRacer, vehicle, 20);
GUEST_OFFSET(RaceRacer, record, 24);
GUEST_SIZE(RaceRacer, 28);

// The racers' manager at [0x826C7D9C].
struct RaceRacers {
  static constexpr int kMax = 7;  // Racers with a vehicle.
  static constexpr int kEntries = 100;  // 97 racer records, then three traffic cars.
  static constexpr int kRecordEntries = 97;
  static constexpr int kSections = 300;

  uint8_t unknown_0[4];
  RaceRacer entries[kEntries];
  i32_be unknown_2804[16];  // Each traffic model's racer record; -1 when made.
  ptr<RaceRacer> racers[kMax];
  u32_be vehicle_slots[kMax];  // 0 free, 0xFFFFFFFF freed, else ticks in use.
  i32_be count;  // Race::RacerCount.
  i32_be entry_count;
  i32_be opponents_with_vehicle;
  i32_be traffic_with_vehicle;
  i32_be traffic_allowed;
  i32_be unknown_2944;  // Set count of unknown_2804.
  i32_be traffic_ticks;  // Since the last traffic car got a vehicle.
  // RaceManager::BuildNeighbors: each section's number, then its neighbors.
  i32_be neighbor_lists[kSections][kSections];
  i32_be neighbor_counts[kSections];
};
GUEST_SIZE(RaceRacers, 364152);
GUEST_OFFSET(RaceRacers, neighbor_counts, 362952);
GUEST_OFFSET(RaceRacers, entries, 4);
GUEST_OFFSET(RaceRacers, vehicle_slots, 2896);
GUEST_OFFSET(RaceRacers, traffic_ticks, 2948);
GUEST_OFFSET(RaceRacers, racers, 2868);
GUEST_OFFSET(RaceRacers, count, 2924);
GUEST_OFFSET(RaceRacers, entry_count, 2928);
constexpr uint32_t kRaceRacers = 0x826C7D9C;  // Holds the manager's address.

// Race::RacerCount (sub_8216E4A0)
inline int32_t RaceRacerCount() { return guest::At<RaceRacers>(*guest::At<u32_be>(kRaceRacers))->count; }

// [it] the race data (RaceData::Create).
constexpr uint32_t kRaceDataPointer = 0x826B580C;

namespace race_setup {

// Car::Init (sub_820CD378)
void InitCar(guest::Guest& g, Car* car);
// Car::SetModel (sub_820CD648): stock settings and a random license plate.
void SetModel(guest::Guest& g, Car* car, uint32_t car_id);
// Car::FromBuild (sub_820CDA98)
void FromBuild(guest::Guest& g, Car* car, const CarBuild* build);
// Decal::SetScaleX (sub_820CC1F0).
void SetDecalScaleX(Decal* decal, float scale);
// Stages::SetWord4 (sub_820FFBD8): stage -1 is the one being built.
void StagesSetWord4(Stages* stages, uint32_t value, int32_t stage);
// Stages::AddRacer (sub_820FFC08)
void StagesAddRacer(Stages* stages, int32_t racer, uint32_t word, int32_t stage);
// CourseRoutes::Get (sub_821000A0): `index` 0 to courses::RouteCount() - 1.
CourseRouteEntry CourseRouteOf(int32_t index);
// Race::SetUpRival (sub_82112F00): `course` 48 is by the rival's location.
// Without `make_records` the existing records are found (flagged 0x800).
int32_t SetUpRival(guest::Guest& g, int32_t course, int32_t id, bool make_records);
// Stages::Clear (sub_82101A50): keeps camera_flags.
void ClearStages(guest::Guest& g, Stages* stages);
// RunningMean::Add (sub_821017E8), Time::Pack (sub_82101850) and
// RaceEntry::Reset (sub_821020F0).
void RunningMeanAdd(guest::Guest& g, RunningMean* mean, double value, int32_t weight);
uint32_t PackTime(int32_t ms);
void ResetEntry(guest::Guest& g, RaceEntry* entry);
// Car::Clear (sub_820CD590)
void ClearCar(guest::Guest& g, Car* car);
// Race::SetUp (sub_82115F18): a career race; `rival` -1 for none.
void SetUp(guest::Guest& g, SaveData* save, int32_t rival);
// RacerRecord::Init (sub_820FF958) and CourseRecord::Reset (sub_82105E20).
void InitRecord(guest::Guest& g, RacerRecord* record);
void ResetCourse(guest::Guest& g, CourseRecord* course);
// Race::AddRacer (sub_82101910): the car as the next racer, `distance` and
// `word` its record's +3920 and +3924 (flush-to-zero off first, as the game's
// call does). Returns the racer's index.
int32_t RaceAddRacer(guest::Guest& g, Car* car, uint32_t extra, float distance, uint32_t word);
// Race::AddStage (sub_82101978), Race::SetRoute (sub_82101EC0) and
// Stages::SetRoute (sub_82102018).
void AddStage(uint32_t type);
void RaceSetRoute(guest::Guest& g, int32_t course, int32_t number);
void StagesSetRoute(guest::Guest& g, Stages* stages, int32_t course, int32_t number, int32_t stage);
// Stages::Next (sub_82101A90): on to the next stage (true), or past the last
// the stages reset (false).
bool StagesNext(guest::Guest& g, Stages* stages);
// Race::PlaceRacers (sub_821021D0) and RaceData::Reset (sub_82102330).
void PlaceRacers(guest::Guest& g);
void ResetRaceData(guest::Guest& g);
// CourseRoutes::Get (sub_821000A0): the entry copied to `out` (returned),
// with the original's frame and spills (see race_setup.cpp).
CourseRouteEntry* CourseRoutesGet(guest::Guest& g, uint32_t out, int32_t index);

}  // namespace race_setup
struct RaceData {
  // play_mode values (0, 2 and 3 not identified).
  static constexpr uint32_t kPlayCareer = 1;
  static constexpr uint32_t kPlaySplitScreen = 4;
  static constexpr uint32_t kPlayReplay = 5;      // set by sub_82105398 (Replay Theater, rankings)
  static constexpr uint32_t kPlaySystemLink = 6;  // two consoles

  uint8_t unknown_0[4];
  i32_be course;      // 8 to 10 the second place; Race::CourseLayout maps it; walls of kinds 16-41 by it.
  i32_be rival_course;  // For a rival met on the road; 48: by the rival's location.
  uint8_t unknown_12[8];
  u32_be course_flags;  // Read by Race::CourseLayout in mode 2; 0x4, 0x8, 0x10, 0x20: walls of kinds 8 to 10.
  u32_be route_bits;    // Route lists 0-11, walls of kinds 50-61, the course set's +2124 list entries.
  uint8_t unknown_28[4];
  i32_be course_variant;  // Course index: place x 3 + variant.
  uint8_t unknown_36[12];
  Racers racers;
  // Stages::Copy (sub_820FFED8) reads them with play mode 6. The last word
  // is camera_flags.
  union {
    Stages stages;
    struct {
      uint8_t stages_head[1220];
      u32_be camera_flags;  // 0x80: TV cameras in the race camera's views; 0x20, 0x40: see race_mode.
    };
  };
  RaceEntries entries;
  u32_be free_run_ticks;       // Free run link tick; 1 after RaceData::Reset.
  u32_be free_run_slow_ticks;  // While the player's car is below 5 km/h.
  u32_be unknown_827864[3];    // 0 after RaceData::Reset.
  u32_be unknown_827876[3];
  u32_be play_mode;      // kPlayCareer, kPlaySplitScreen, kPlayReplay, kPlaySystemLink
  u32_be race_mode;  // 2: normal races; with camera_flags 0x20 or 0x40 RaceCamera::Update runs a step.
  uint8_t unknown_827896[8];
};
GUEST_SIZE(RaceData, 827904);
GUEST_OFFSET(RaceData, course, 4);
GUEST_OFFSET(RaceData, rival_course, 8);
GUEST_OFFSET(RaceData, route_bits, 24);
GUEST_OFFSET(RaceData, course_variant, 32);
GUEST_OFFSET(RaceData, racers, 48);
GUEST_OFFSET(RaceData, stages, 444832);
GUEST_OFFSET(RaceData, camera_flags, 446052);
GUEST_OFFSET(RaceData, entries, 446056);
GUEST_OFFSET(RaceData, play_mode, 827888);
GUEST_OFFSET(RaceData, unknown_827876, 827876);

uint32_t RaceDataConstruct(guest::Guest& g, game::RaceData* data);  // sub_82102340
void RaceEntriesAdd(guest::Guest& g, RaceEntries* entries, uint32_t from);
RaceEntry* RaceEntriesAt(RaceEntries* entries, int32_t index);
void RaceEntryAddPart(RaceEntry* entry, uint32_t a, uint32_t b);
game::StagePair* StagePairAt(Stage* stage, int32_t n);
bool StagesHasNext(const Stages* stages);
void StagesCopy(guest::Guest& g, Stage* out, Stages* stages, int32_t index);  // sub_820FFED8
uint32_t StagesType(Stages* stages, int32_t index);  // Stages::Type (sub_820FFD38): -1 the current stage
uint32_t StagesWord808(const Stages* stages);         // sub_820FFDB8
void StagesSetWord808(Stages* stages, uint32_t word);  // sub_820FFC00
// RaceData::SetWord59618 and SetWord5961C (sub_820FFA68, sub_820FFA88; 0 left
// alone) and SetCourseVariant (sub_820FFAB8), on the race data.
void RaceDataSetWord59618(uint32_t word);
void RaceDataSetWord5961C(uint32_t word);
void RaceDataSetCourseVariant(int32_t variant);
// Pairs::Last (sub_82100000): the place before the first unused one (0xFFFF)
// of five, or the last.
void RoutePlacesLast(track_route::Place* out, const track_route::Place* places);

}  // namespace game
