// The career's records and progress: the stats' results
// (career.cpp), the item tests, the picks, the day's end and the garage
// (career_progress.cpp, career_garage.cpp).

#pragma once

#include "game/data_tables.h"
#include "game/guest_types.h"
#include "game/race_setup.h"
#include "game/save_data.h"

namespace game {

// --- career.cpp ---

// Stats::AddWin, AddLoss and AddOutcome3 (sub_82113B08, sub_82113C08, sub_82113CA0).
void StatsAddWin(SaveStats* stats, const RaceOpponent* opponent, int32_t mode);
void StatsAddLoss(SaveStats* stats, const RaceOpponent* opponent, int32_t mode);
void StatsAddOutcome3(SaveStats* stats, const RaceOpponent* opponent, int32_t mode);
// Stage::Of (sub_82112188): the career stage (0 to 4).
uint32_t CareerStage(const SaveData* save);
// Stats::AddPoints (sub_82110A88): at most 9,999,999.
void StatsAddPoints(SaveStats* stats, int32_t amount);
// Bits24::SetAll (sub_821129F0)
void Bits24SetAll(guest::u32_be* bits);
// ItemFlags::Set (sub_821129B0): only for player 0 (the flag 0).
void ItemFlagsSet(SaveData* save, int32_t flag, int32_t item);
// PlayTime::Mark (sub_82111598): the play clock kept in the save's stats.
void PlayTimeMark(SaveData* save);
// DayResults::WinStreak, Word4832 and AddWord4832 (sub_821104A8,
// sub_821104C8, sub_821104B8).
uint16_t DayResultsWinStreak(const DayResults* day);
uint32_t DayResultsWord4832(const DayResults* day);
void DayResultsAddWord4832(DayResults* day, uint32_t amount);
// Career::EventQuery (sub_821115A8): -1 when `none` is nonzero, else the race
// event's answer.
uint32_t CareerEventQuery(guest::Guest& g, SaveData* save, uint32_t none);
// RunningMean::MergeTwo (sub_821120D8): into the stats' two race means.
void StatsMergeMeans(guest::Guest& g, SaveStats* stats, float other_mean, int32_t other_count);
// RunningMean::Merge (sub_82111C40): another mean and its count folded in.
void RunningMeanMerge(guest::Guest& g, RunningMean* mean, float other_mean, int32_t other_count);
// Locations::Unlock and Unlock2 (sub_82111CB0, sub_82111D28): a location's
// bit in the save's +104728 or +104736 bits.
void LocationsUnlock(SaveData* save, int32_t location);
void LocationsUnlock2(SaveData* save, int32_t location);
// Results::MeanWord0, MeanWord4, MeanFloat8 and WonPercent (sub_821104D0,
// sub_82110538, sub_821105A0, sub_821105F8) over the last results.
float ResultsMeanWord0(guest::Guest& g, StatRecords* results);
float ResultsMeanWord4(guest::Guest& g, StatRecords* results);
float ResultsMeanFloat8(guest::Guest& g, StatRecords* results);
float ResultsWonPercent(guest::Guest& g, StatRecords* results);
// Results::AllWord40Are (sub_82110678): a full set of 15 all of car `value`.
bool ResultsAllWord40Are(StatRecords* results, int32_t value);
// Results::AnyRepeated (sub_82110708)
bool ResultsAnyRepeated(StatRecords* results, int32_t times);
// DayLog::SumRaces and SumWord8 (sub_82110898, sub_821108E0): days 1 to 9,
// times 0.1.
float DayLogSumRaces(guest::Guest& g, DayLog* log);
float DayLogSumWord8(guest::Guest& g, DayLog* log);

// --- career_progress.cpp ---

// A career condition (Condition::Test): a 56-byte entry's lists hold them in
// pairs of words; kind -1 ends a list.
struct CareerCondition {
  i32_be kind;  // 0 to 9.
  i32_be arg;   // An item id, a weekday or a count; below 0 never met.
};
GUEST_SIZE(CareerCondition, 8);

// Condition::Test (sub_82112AA0). `source` picks where kinds 5 and 6 look (-1
// none, 0 the save's bits, 1 to 7 the entry marks); `stage_bits` (the bits
// 10 to 14 of a 56-byte entry's allow bits) limits the item counts to
// those levels.
bool CareerConditionMet(guest::Guest& g, const CareerCondition* condition, int32_t source,
                        uint32_t stage_bits);

// A 56-byte data entry's tests (Entry56::Allows, sub_82111B38): its first word
// 4 never; else its bits for the route, the race mode and the career stage.
bool Entry56Allows(const DataEntry56* entry, uint32_t mode, int32_t route, int32_t stage,
                   bool check_route);

// Car::SpecValue (sub_821103D8): the value in the car's spec.
uint32_t CarSpecValue(const Car* car);

// Items::AllWon (sub_82110AB0)
bool ItemsAllWon(guest::Guest& g, SaveData* save);
// Results::AllCourseVariantAre (sub_821106C0)
bool ResultsAllCourseVariantAre(StatRecords* results, int32_t variant);
// Progress::TablesDoneAtLeast (sub_82110B58)
bool ProgressTablesDoneAtLeast(guest::Guest& g, SaveData* save, int32_t percent);
// Pick::IsSpecial (sub_82111538)
bool PickIsSpecial(const SaveEntry& first, const SaveEntry& second);
// Decal::IsPrizeSticker (sub_820CC228), Decals::At (sub_820CC448) and
// Decals::CountPrizeStickers (sub_820CC520).
bool IsPrizeSticker(const Decal* decal);
Decal* DecalAt(Decal* decals, uint32_t group, int32_t slot);
int32_t CountPrizeStickers(const Decal* decals, int32_t slot);

// Progress::CheckUnlocks (sub_82116418) and Progress::AfterRace
// (sub_821166F0): the table 0 entries unlocked and the rewards granted;
// AfterRace also counts the race and sets the next career flag whose items are
// won, returning the event it brings (2 to 8) or -1.
void ProgressCheckUnlocks(guest::Guest& g, SaveData* save);
int32_t ProgressAfterRace(guest::Guest& g, SaveData* save);
// Career::AddRivalWin (sub_82111650, `id` -1 for none), Career::PickFromCar
// (sub_82115E40), Career::NextDay (sub_82116C58) and Stats::AddRaceResult
// (sub_82115310).
void CareerAddRivalWin(SaveData* save, int32_t id);
void CareerPickFromCar(SaveData* save);
void CareerNextDay(guest::Guest& g, SaveData* save);
void StatsAddRaceResult(guest::Guest& g, SaveData* save, RaceData* race);

// --- career_picks.cpp ---

// The save's pick (its +8; the one before at +28; the car dealer copies it as
// the player's name record): a level and two entries. An entry's kind 6 with
// number 0 and flag (+6) 1 is blank; a first entry of kind 5 is a special pick.
struct CareerPick {
  uint8_t level;  // 0 to 15, from the races counted (Career::PickNext).
  uint8_t unknown_1[3];
  SaveEntry first;   // Kind 0 (by the stats), 4 or 5 (special).
  SaveEntry second;  // Kind 2 (by the stats), 3 or 6.
};
GUEST_SIZE(CareerPick, 20);
GUEST_OFFSET(CareerPick, first, 4);
GUEST_OFFSET(CareerPick, second, 12);

// Career::PickNext (sub_82115B30): the save's pick made again once 15 races
// are counted from day 3; with `check_garage_car` (the car screens pass 1) it first
// tries the selected garage car's prize sticker.
void CareerPickNext(guest::Guest& g, SaveData* save, bool check_garage_car);
void CareerSetUpEvent(guest::Guest& g, SaveData* save, int32_t mode, int32_t route);

// --- career_garage.cpp ---

// Garage::Remove (sub_82116D48) and Garage::Sell (sub_82116EF0), by place in
// the list.
void GarageRemove(SaveData* save, uint32_t place);
void GarageSell(SaveData* save, uint32_t place);
// Car::SetModelAndClass (sub_82110400): a garage car set to stock `car_id`,
// with its class and value.
void CarSetModelAndClass(guest::Guest& g, SavedCar* saved, uint32_t car_id);
// Garage::Add (sub_82116E48): a copy of `car` added at the end of the garage.
void GarageAdd(guest::Guest& g, SaveData* save, SavedCar* car);

}  // namespace game
