// A save (129,200 bytes, from operator new), as far as its resets show it.
// The "kind N" notes are event condition kinds.

#pragma once

#include "game/guest_types.h"

namespace game {

struct MenuList;  // race_screens.h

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

// One of the last results (ResultRecord::Fill): the player's entry's first
// part, its other parts' +4, and the race's.
struct ResultRecord {
  i32_be track_hits;
  i32_be car_hits;
  f32_be unknown_8;  // With unknown_12, the part's RunningMean (+792).
  u32_be unknown_12;
  u32_be won;
  i32_be unknown_20[3];
  u32_be braked;
  i32_be course_variant;  // The race data's.
  i32_be car_id;          // The racer's car.
  i32_be unknown_44;      // The part's +964, sign-extended.
};
GUEST_SIZE(ResultRecord, 48);

// The last results: a count (up to 15), then the records, newest first.
struct StatRecords {
  union {
    struct {  // Old view (Stats::Reset's): the same bytes from +0.
      StatRecord records[15];
      u32_be unknown_720;
    };
    struct {
      i32_be count;
      ResultRecord results[15];
    };
  };
};
GUEST_OFFSET(StatRecords, results, 4);
GUEST_SIZE(StatRecords, 724);

// The last ten days (DayLog::Push): a count, then a record a day, newest first.
struct DayLog {
  struct Day {
    i32_be races;
    f32_be unknown_4;
    i32_be unknown_8;
  };
  i32_be count;
  Day days[10];
};
GUEST_SIZE(DayLog, 124);

// A results counter (24 bytes): bit sets of the item kinds met by a first win, a first
// loss and a first outcome 3 (indexed from each set by the kind, unchecked), then the
// counts (at most 9,999).
struct ResultCounter {
  u32_be won_kinds;
  u32_be lost_kinds;
  u32_be outcome3_kinds;
  i16_be wins;
  i16_be losses;
  i16_be outcome3;
  uint8_t unknown_18[4];
  i16_be races;
};
GUEST_OFFSET(ResultCounter, wins, 12);
GUEST_OFFSET(ResultCounter, races, 22);
GUEST_SIZE(ResultCounter, 24);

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
  i16_be wins;  // Stats::AddWin, AddLoss and AddOutcome3 (at most 9,999).
  i16_be losses;
  i16_be outcome3;
  i16_be unknown_8;  // Losses whose entry's +3920 is 3 (Stats::AddRaceResult; at most 9,999).
  i16_be results;  // Every result counted.
  i16_be rival_wins;  // Career::AddRivalWin (at most 9,999).
};
GUEST_SIZE(StatModeCount, 14);

// The career's records of the day (SaveStats::day_block): its counts, then
// its streaks (DayResults::WinStreak, BestStreak and Word4832 read them).
struct DayResults {
  uint8_t unknown_0[12];
  i16_be wins;
  i16_be unknown_14;
  i16_be unknown_16;
  i16_be unknown_18;  // The day log's +8.
  uint8_t unknown_20[2];
  i16_be races;
  // The items raced today (Opponents::AddWin) and each item's tally by id.
  i32_be opponents[400];
  u32_be opponent_count;
  struct Tally {
    i16_be losses;
    i16_be wins;
    i16_be outcome3;  // At most 999 each.
    uint8_t unknown_6[2];
  } tallies[400];
  u16_be win_streak;
  u16_be best_streak;
  u32_be unknown_4832;
};
GUEST_OFFSET(DayResults, wins, 12);
GUEST_OFFSET(DayResults, races, 22);
GUEST_OFFSET(DayResults, opponent_count, 1624);
GUEST_OFFSET(DayResults, tallies, 1628);
GUEST_OFFSET(DayResults, win_streak, 4828);
GUEST_SIZE(DayResults, 4836);

// An unlock made on the career day: a 56-byte data entry, shown once.
struct SaveUnlock {
  u32_be shown;
  u32_be table;  // DataTables::Entry56's table and entry.
  i32_be entry;
};
GUEST_SIZE(SaveUnlock, 12);

// The save's stats (6,044 bytes at +48).
struct SaveStats {
  uint8_t unknown_0[12];
  i16_be wins;        // Kind 8.
  i16_be unknown_14;
  i16_be unknown_16;
  i16_be unknown_18;  // Losses whose entry's +3920 is 3, every mode.
  i16_be race_count;  // Kind 7.
  i16_be race_count_22;  // Kind 6.
  DayResults day_block;  // The career's records of the day.
  f32_be distance_4860;  // km, added when a race is left (SaveData::AddDistance; kind 39).
  ResultCounter week;  // The week's results (Stats::StartDay clears it on day 0).
  f32_be unknown_4888[2];
  u32_be unknown_4896;
  u32_be unknown_4900;
  uint8_t unknown_4904[4];
  u32_be unknown_4908;
  u32_be unknown_4912;
  i16_be week_kind1_wins;    // Stats::AddWin
  i16_be unknown_4918;
  i16_be week_kind4_losses;  // WeekCounter::AddLoss
  i16_be week_kind5_losses;
  ResultCounter counter_4924;
  StatRecords records;
  DayLog day_log;
  StatModeCount modes[3];  // SaveStats::CountMode.
  // Races per route (Race::SetUp: routes 14 to 19 count as 0 to 5); [12] is kind 30.
  i16_be route_races[14];
  uint8_t unknown_5866[14];
  StatPair pairs_5880[9];
  i32_be unknown_5952;  // Over unknown_5956, in hundredths: the day's mean (Stats::CloseDay).
  u32_be unknown_5956;  // 1 once reset.
  i32_be unknown_5960;  // The day's; folded into pairs_5880[7] (Stats::CloseDay).
  i32_be unknown_5964;  // Into pairs_5880[8].
  i16_be unknown_5968;  // The best win streak.
  u16_be win_streak;
  u16_be loss_streak;
  uint8_t unknown_5974[2];
  f32_be unknown_5976;  // A best or a sum (kind 11).
  f32_be unknown_5980;  // The longest route distance, km (Stats::AddRaceResult).
  f32_be unknown_5984;  // Kind 15, truncated.
  f32_be distance_5988;  // km: every counted race's (Stats::AddRaceResult).
  f32_be distance_5992;  // km, added with distance_4860.
  u32_be unknown_5996;  // A best time in ticks (kind 16).
  u32_be unknown_6000;  // Set: Items::AllWon is false.
  i16_be unknown_6004;  // Kind 27.
  i16_be unknown_6006;  // Kind 28 (probably the cars sold).
  u32_be unknown_6008;  // 3 once reset.
  u16_be mode_streak;  // Races in a row in the last event's mode (RaceEvent::SetMode).
  uint8_t unknown_6014[10];
  i32_be points;  // At most 9,999,999 (Stats::AddPoints; probably the money earned); the player record's last count.
  // Stats::CloseDay (at most 9,999); cleared when a location list entry of tables 2 to 7 is
  // chosen.
  i16_be days_closed;
  uint8_t unknown_6030[2];
  PlayTime play_time;  // PlayTime::Add's total.
  u32_be play_clock_mark;  // The play clock ([0x826B5870]) at the last PlayTime::Add.
};
GUEST_OFFSET(SaveStats, wins, 12);
GUEST_OFFSET(SaveStats, race_count, 20);
GUEST_OFFSET(SaveStats, day_block, 24);
GUEST_OFFSET(SaveStats, distance_4860, 4860);
GUEST_OFFSET(SaveStats, unknown_4896, 4896);
GUEST_OFFSET(SaveStats, week, 4864);
GUEST_OFFSET(SaveStats, week_kind4_losses, 4920);
GUEST_OFFSET(SaveStats, counter_4924, 4924);
GUEST_OFFSET(SaveStats, win_streak, 5970);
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
GUEST_OFFSET(SaveStats, day_log, 5672);
GUEST_OFFSET(SaveStats, points, 6024);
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
  u32_be build_state;  // Kept by the build screen (BuildScreen::SaveBuildStates).
};
GUEST_SIZE(ItemResult, 12);

// An opponent a result is counted against (Counter::AddWin's r4): its item id, its
// save record and its data-table item (ItemRecord).
struct RaceOpponent {
  i32_be id;
  guest::ptr<ItemResult> record;
  u32_be item;
};
GUEST_SIZE(RaceOpponent, 12);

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
  uint8_t music_volume;    // 0 to 15 (15 by default).
  uint8_t effects_volume;  // 0 to 15 (15 by default).
  uint8_t unknown_30[2];
  u32_be unknown_32;
  union {
    uint8_t unknown_36[6];
    uint8_t feels[2][3];  // Per player: steering, throttle, brake feel (CarInput).
  };
  uint8_t unknown_42[2];
  ControlMap maps[4];
};
GUEST_OFFSET(SaveOptions, music_volume, 28);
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
  u32_be unknown_1880;  // 3 kept by Car::SetModelAndClass; else the spec's block 2 +108.
  uint8_t unknown_1884[4];
  f32_be distance;  // km (SaveData::AddDistance).
  u32_be days_owned;  // Career::NextDay adds 1 a day.
  i32_be value;  // The tuning shop prices its parts as fractions of it (TuningScreen::SetPrices).
  // The parts bought for this car: one bit per part, numbered as the save's unlock bits
  // (TuningScreen::LoadOwnedParts).
  u32_be owned_parts[15];
  u32_be unknown_1960;  // The car settings' test run: 1 when its dialog was answered yes (the car's +3892).
};
GUEST_SIZE(SavedCar, 1964);
GUEST_OFFSET(SavedCar, value, 1896);
GUEST_OFFSET(SavedCar, owned_parts, 1900);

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

// A DataTables::Entry56 entry listed for a location (the location screen's
// list).
struct SaveLocationEntry {
  u32_be unknown_0;
  u32_be table;
  i32_be entry;
};
GUEST_SIZE(SaveLocationEntry, 12);

// A location's list (the location screen's page 1).
struct SaveLocationRecord {
  SaveLocationEntry entries[8];
  u32_be count;  // 0: the list can't be opened.
};
GUEST_SIZE(SaveLocationRecord, 100);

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
  u32_be more_car_unlocks[2];  // The car unlock bits' next two words.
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
  uint8_t unknown_109552[40];
  u32_be unknown_109592;  // Cleared by Career::NextDay.
  u32_be bits_109596[13];  // BitSet400.
  u32_be bits_109648;  // Bits 0 to 3 set by SaveData::NewGameKeepCars.
  u32_be unknown_109652;
  SaveLocationRecord locations[6];  // The location screen's lists, by location.
  u32_be entry_marks[8][192];  // By DataTables::Entry56 table and entry: 2 hides the list's mark.
  SaveUnlock unlocks[64];  // Made by the last career day, for today's event.
  u32_be unknown_117168;  // The unlocks' count (today's event clears it once shown).  // Nonzero: RaceMode::ModeAfterRace stays in the race unless flags 0x8/0x10.
  uint8_t unknown_117172[8];
  SaveUnlock record_notices[224];  // The hub's record notices (Type2Hub::NextNotice2).
  u32_be record_notice_count;
  uint8_t unknown_119872[28];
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
GUEST_OFFSET(SaveData, locations, 109656);
GUEST_OFFSET(SaveData, entry_marks, 110256);
GUEST_OFFSET(SaveData, unlocks, 116400);
GUEST_OFFSET(SaveData, unknown_117168, 117168);
GUEST_OFFSET(SaveData, record_notices, 117180);
GUEST_OFFSET(SaveData, record_notice_count, 119868);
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
void SaveDataDelete(guest::Guest& g, uint32_t slot);
void PlayersResetControllers();
// BootData::Load (sub_821067A0) and the static initializers of the replays
// at 0x826D8520 and 0x82816E50 (sub_825BF238, sub_825BF340).
void LoadBootData(guest::Guest& g);
void StaticInitReplay826D8520(guest::Guest& g);
void StaticInitReplay82816E50(guest::Guest& g);

// SaveData::NewGame and NewGameKeepCars (sub_82113FB0, sub_82114278),
// without the cut cars' unlocks (hooks/unlock_cut_cars.h's add them).
void SaveDataNewGame(guest::Guest& g, SaveData* save);
void SaveDataNewGameKeepCars(guest::Guest& g, SaveData* save);

// SaveData::ClearProgress (sub_82113D28)
void ClearProgress(SaveData& save);
// SaveData::TwoPlayerBlock (sub_821057E8): the two-player save block, or 0.
uint32_t TwoPlayerBlock();
// SaveData::CreateTwoPlayerBlock (sub_821058B0)
void CreateTwoPlayerBlock(guest::Guest& g);
// MenuList::Init (sub_82209868): `wraps` 1 when moves wrap past the ends;
// `actions` the down, up, left, right, accept and cancel actions. Reallocates
// the enabled flags, a word per entry.
void InitMenuList(guest::Guest& g, MenuList* list, uint32_t count, uint32_t shown, uint32_t wraps,
                  const uint32_t (&actions)[6]);
// TitleScreen::ResetPlayer (sub_8221F7A8)
void ResetTitlePlayer(guest::Guest& g);

}  // namespace game
