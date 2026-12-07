// A save (129,200 bytes, from operator new), as far as its resets show it.
// The "kind N" notes are event condition kinds.

#pragma once

#include "game/guest_types.h"

namespace game {

using guest::f32_be;
using guest::i16_be;
using guest::i32_be;
using guest::u16_be;
using guest::u32_be;

// One of the 15 records the stats keep (48 bytes).
struct StatRecord {
  u32_be unknown_0[3];
  f32_be unknown_12;
  u32_be unknown_16[2];
  i32_be unknown_24[3];  // -1 once reset.
  u32_be unknown_36[2];
  uint8_t unknown_44[4];
};
GUEST_SIZE(StatRecord, 48);

struct StatRecords {
  StatRecord records[15];
  u32_be unknown_720;
};
GUEST_SIZE(StatRecords, 724);

// Frames at 30 a second.
struct PlayTime {
  u32_be hours;
  uint8_t minutes;
  uint8_t seconds;
  uint8_t frames;
  uint8_t unknown_7;
};
GUEST_SIZE(PlayTime, 8);

struct StatPair {
  f32_be unknown_0;
  u32_be unknown_4;
};

// A mode's race count and what follows it.
struct StatModeCount {
  i16_be races;
  uint8_t unknown_2[12];
};
GUEST_SIZE(StatModeCount, 14);

// The save's stats (6,044 bytes at +48).
struct SaveStats {
  uint8_t unknown_0[12];
  i16_be wins;        // Kind 8.
  uint8_t unknown_14[6];
  i16_be race_count;  // Kind 7.
  i16_be race_count_22;  // Kind 6.
  uint8_t day_block[4836];  // The career's records by day (DayBlock::BestStreak).
  f32_be distance_4860;  // km, added when a race is left (SaveData::AddDistance; kind 39).
  uint8_t unknown_4864[24];
  f32_be unknown_4888[2];
  u32_be unknown_4896;
  uint8_t unknown_4900[48];
  StatRecords records;
  uint8_t unknown_5672[124];
  StatModeCount modes[3];  // SaveStats::CountMode.
  // Races per route (Race::SetUp: routes 14 to 19 count as 0 to 5); [12] is kind 30.
  i16_be route_races[14];
  uint8_t unknown_5866[14];
  StatPair pairs_5880[9];
  uint8_t unknown_5952[4];
  u32_be unknown_5956;  // 1 once reset.
  uint8_t unknown_5960[16];
  f32_be unknown_5976;  // A best or a sum (kind 11).
  uint8_t unknown_5980[4];
  f32_be unknown_5984;  // Kind 15, truncated.
  uint8_t unknown_5988[4];
  f32_be distance_5992;  // km, added with distance_4860.
  u32_be unknown_5996;  // A best time in ticks (kind 16).
  uint8_t unknown_6000[4];
  i16_be unknown_6004;  // Kind 27.
  i16_be unknown_6006;  // Kind 28 (probably the cars sold).
  u32_be unknown_6008;  // 3 once reset.
  u16_be mode_streak;  // Races in a row in the last event's mode (RaceEvent::SetMode).
  uint8_t unknown_6014[18];
  PlayTime play_time;  // PlayTime::Add's total.
  u32_be play_clock_mark;  // The play clock ([0x826B5870]) at the last PlayTime::Add.
};
GUEST_OFFSET(SaveStats, wins, 12);
GUEST_OFFSET(SaveStats, race_count, 20);
GUEST_OFFSET(SaveStats, day_block, 24);
GUEST_OFFSET(SaveStats, distance_4860, 4860);
GUEST_OFFSET(SaveStats, unknown_4896, 4896);
GUEST_OFFSET(SaveStats, records, 4948);
GUEST_OFFSET(SaveStats, pairs_5880, 5880);
GUEST_OFFSET(SaveStats, modes, 5796);
GUEST_OFFSET(SaveStats, route_races, 5838);
GUEST_OFFSET(SaveStats, unknown_5956, 5956);
GUEST_OFFSET(SaveStats, unknown_5976, 5976);
GUEST_OFFSET(SaveStats, unknown_5984, 5984);
GUEST_OFFSET(SaveStats, distance_5992, 5992);
GUEST_OFFSET(SaveStats, unknown_5996, 5996);
GUEST_OFFSET(SaveStats, unknown_6004, 6004);
GUEST_OFFSET(SaveStats, unknown_6008, 6008);
GUEST_OFFSET(SaveStats, mode_streak, 6012);
GUEST_OFFSET(SaveStats, play_time, 6032);
GUEST_OFFSET(SaveStats, play_clock_mark, 6040);
GUEST_SIZE(SaveStats, 6044);

// The save's record of one data-table item (opponent). Races against it are
// +0, wins and +4 summed.
struct ItemResult {
  u16_be unknown_0;
  i16_be wins;  // 1 for a run-ending item won once (RaceStates' run end checks it).
  i16_be unknown_4;
  i16_be unknown_6;  // Probably the rival's wins (kind 24).
  uint8_t unknown_8[4];
};
GUEST_SIZE(ItemResult, 12);

struct SaveEntry {
  u32_be unknown_0;  // 6 once cleared.
  u16_be unknown_4;
  uint8_t unknown_6;  // 1 once cleared.
  uint8_t unknown_7;
};
GUEST_SIZE(SaveEntry, 8);

// As FixedList (game/fixed_list.h).
struct SaveListIndex {
  struct Node {
    i16_be next;
    i16_be slot;
  };

  Node nodes[50];
  i16_be free_head;
  i16_be unknown_free;
  i16_be head;
  i16_be unknown_head;
  i16_be count;
};

// A button per action.
struct ControlMap {
  u32_be buttons[15];
};
GUEST_SIZE(ControlMap, 60);

struct SaveOptions {
  u32_be unknown_0[6];  // 1 by default.
  u32_be camera_view;   // Starting view: 0 hood, 1 cockpit, 2 chase (default).
  uint8_t unknown_28[2];  // 15 by default.
  uint8_t unknown_30[2];
  u32_be unknown_32;
  union {
    uint8_t unknown_36[6];
    uint8_t feels[2][3];  // Per player: steering, throttle, brake feel (CarInput).
  };
  uint8_t unknown_42[2];
  ControlMap maps[4];
};
GUEST_OFFSET(SaveOptions, maps, 44);
GUEST_SIZE(SaveOptions, 284);

struct CourseRecords {
  u32_be unknown_0[4];
  u16_be unknown_16[2];
  uint8_t records[22][408];  // Each reset by sub_82105E20.
};
GUEST_SIZE(CourseRecords, 8996);

// traffic is 0 or 1.
struct CourseKey {
  i32_be course;
  i32_be traffic;
};
GUEST_SIZE(CourseKey, 8);

// CourseRecords::Of (sub_82105D88): the key isn't checked.
inline uint8_t* CourseRecordOf(const CourseRecords& records, const CourseKey& key) {
  const uint32_t index = uint32_t(key.course) * 2 + uint32_t(key.traffic);
  return guest::Element<uint8_t[408]>(guest::AddressOf(records.records), index)[0];
}

// A garage car: the first 1,880 bytes are a car object's, copied over a fresh
// car to rebuild it.
struct SavedCar {
  static constexpr uint32_t kCarBytes = 1880;

  uint8_t car[kCarBytes];
  uint8_t unknown_1880[8];
  f32_be distance;  // km (SaveData::AddDistance).
  uint8_t unknown_1892[72];
};
GUEST_SIZE(SavedCar, 1964);

// SaveData + 6120.
struct SaveGarage {
  static constexpr int kCars = 50;

  SaveListIndex list;
  uint8_t unknown_210[2];
  SavedCar cars[kCars];
  u32_be unknown_98412;  // 50 in a new game.
  u32_be selected;       // Place in the list, from its head.

  // Unchecked.
  SavedCar& CarAt(uint32_t place) const {
    using Node = SaveListIndex::Node;
    const uint32_t first = guest::AddressOf(list.nodes);
    const Node* node = guest::Element<Node>(first, uint32_t(int32_t(list.head)));
    for (uint32_t n = place; n != 0; n--) {
      node = guest::Element<Node>(first, uint32_t(int32_t(node->next)));
    }
    return *guest::Element<SavedCar>(guest::AddressOf(cars), uint32_t(int32_t(node->slot)));
  }
  SavedCar& Selected() const { return CarAt(selected); }
};
GUEST_OFFSET(SaveGarage, cars, 212);
GUEST_OFFSET(SaveGarage, unknown_98412, 98412);
GUEST_OFFSET(SaveGarage, selected, 98416);
GUEST_SIZE(SaveGarage, 98420);

struct SaveData {
  static constexpr uint32_t kBytes = 129200;

  u32_be unknown_0;  // 1 for a new game.
  u32_be unknown_4;
  uint8_t unknown_8;
  uint8_t unknown_9[3];
  SaveEntry entries_12[2];
  uint8_t unknown_28;
  uint8_t unknown_29[3];
  SaveEntry entries_32[2];
  SaveStats stats;
  u32_be bits_6092;  // Bits 0 to 5 read by SaveData::FirstUnsetFlag.
  uint8_t unknown_6096[4];
  i32_be day;  // Career day (999+: every day test met; 1: rolling start, RaceStates::StageLoadTick).
  u32_be mode;  // Race mode (SaveStats::CountMode; the race data's course_variant).
  u32_be unknown_6108;
  u32_be unknown_6112;
  u32_be unknown_6116;  // Probably the money, in thousands (kind 10).
  SaveGarage garage;
  u32_be car_unlocks;  // The first word of the car unlock bits.
  uint8_t unknown_104544[8];
  uint8_t unknown_104552[60];
  u32_be unknown_104612[15];
  uint8_t unknown_104672[28];
  uint8_t unknown_104700[28];
  u32_be unknown_104728;
  uint8_t unknown_104732[4];
  u32_be unknown_104736;
  u32_be unknown_104740;
  uint8_t unknown_104744[8];
  ItemResult item_results[400];  // By data-table item id.
  uint8_t unknown_109552[44];
  u32_be bits_109596[13];  // BitSet400.
  uint8_t unknown_109648[4];
  u32_be unknown_109652;
  uint8_t unknown_109656[7512];
  u32_be unknown_117168;  // Nonzero: RaceMode::ModeAfterRace stays in the race unless flags 0x8/0x10.
  uint8_t unknown_117172[2728];
  i32_be unknown_119900;  // The career's next event kind (RaceMode::ModeAfterRace).
  uint8_t unknown_119904[4];
  CourseRecords course_records;
  uint8_t unknown_128904[12];  // Set up by sub_82105B48.
  SaveOptions options;
};
GUEST_OFFSET(SaveData, stats, 48);
GUEST_OFFSET(SaveData, day, 6100);
GUEST_OFFSET(SaveData, mode, 6104);
GUEST_OFFSET(SaveData, unknown_6108, 6108);
GUEST_OFFSET(SaveData, unknown_6116, 6116);
GUEST_OFFSET(SaveData, garage, 6120);
GUEST_OFFSET(SaveData, car_unlocks, 104540);
GUEST_OFFSET(SaveData, unknown_104552, 104552);
GUEST_OFFSET(SaveData, unknown_104612, 104612);
GUEST_OFFSET(SaveData, unknown_104672, 104672);
GUEST_OFFSET(SaveData, unknown_104700, 104700);
GUEST_OFFSET(SaveData, unknown_104728, 104728);
GUEST_OFFSET(SaveData, item_results, 104752);
GUEST_OFFSET(SaveData, bits_109596, 109596);
GUEST_OFFSET(SaveData, unknown_109652, 109652);
GUEST_OFFSET(SaveData, unknown_117168, 117168);
GUEST_OFFSET(SaveData, unknown_119900, 119900);
GUEST_OFFSET(SaveData, course_records, 119908);
GUEST_OFFSET(SaveData, options, 128916);
GUEST_SIZE(SaveData, SaveData::kBytes);
constexpr uint32_t kSaveDataSlots = 0x826B5838;  // A save data address per player.

// SaveData::Of (sub_82105790)
inline SaveData* SaveDataOf(uint32_t player) {
  return guest::At<SaveData>(*guest::Element<u32_be>(kSaveDataSlots, player));
}

// The two-player save block (slot 1): each player's SaveData up to its course
// records, then one set of options.
struct TwoPlayerSave {
  static constexpr uint32_t kPlayerBytes = offsetof(SaveData, course_records);

  uint8_t players[2][kPlayerBytes];
  SaveOptions options;
};
GUEST_OFFSET(TwoPlayerSave, options, 239816);
GUEST_SIZE(TwoPlayerSave, 240100);

// For the boot's set-up and unload (data_load.cpp).

// SaveData::Create (sub_82105938): a new game's defaults in `slot`.
void CreateSave(guest::Guest& g, uint32_t slot);

// SaveData::Teardown (sub_821057F8, probably): frees the boot objects.
void TearDownBootObjects(guest::Guest& g);

}  // namespace game
