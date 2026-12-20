// Native career records: the play time mark, the win streak
// getters, the last results' means, the day log's sums, the result counters, today's
// opponents, the stats' wins, losses and outcome 3, the running means, the save's
// location and item bits, and the career stage.

#include <bit>
#include <climits>
#include <cmath>
#include <cstddef>
#include <vector>

#include "base/integer_ops.h"
#include "base/settings.h"
#include "game/career.h"
#include "game/data_tables.h"
#include "game/guest_types.h"
#include "game/race_event.h"
#include "game/race_setup.h"
#include "game/race_world.h"
#include "game/save_data.h"


namespace {

using guest::At;
using guest::Guest;
using guest::u16_be;
using guest::u32_be;

constexpr uint32_t kPlayClock = 0x826B5870;  // Writable.

using game::DayResults;



using game::DayLog;
using game::ItemRecord;
using game::RaceOpponent;
using game::ResultCounter;
using game::ResultRecord;
using game::RunningMean;
using game::SaveData;
using game::SaveStats;
using game::StatRecords;
using guest::f32_be;
using guest::i16_be;
using guest::i32_be;

constexpr int32_t kMaxCount = 9999;
constexpr int32_t kMaxPoints = 9999999;

// A bit in a set of words, the word picked by the bit's number (unchecked).
void SetBit(u32_be* words, int32_t bit) {
  *guest::Element<u32_be>(guest::AddressOf(words), uint32_t(bit >> 5)) |= 1u << (bit & 31);
}
bool BitSet(u32_be* words, int32_t bit) {
  return (*guest::Element<u32_be>(guest::AddressOf(words), uint32_t(bit >> 5)) &
          (1u << (bit & 31))) != 0;
}

void CountUp(i16_be& count) {
  if (count < kMaxCount) {
    count = int16_t(count + 1);
  }
}

// The last results' records, unchecked past the 15.
ResultRecord& Result(StatRecords* results, int32_t i) {
  return *guest::Element<ResultRecord>(guest::AddressOf(results->results), uint32_t(i));
}

}  // namespace

namespace game {

// --- The last results ---

// Results::MeanWord0, MeanWord4 and MeanFloat8: the mean over the records (0.0 for
// none), summed in float.
template <typename Value>
float ResultsMean(Guest& g, StatRecords* results, Value value) {
  g.ctx.fpscr.disableFlushMode();
  const int32_t count = results->count;
  float sum = 0.0f;
  for (int32_t i = 0; i < count; i++) {
    sum = value(Result(results, i)) + sum;
  }
  if (count == 0) {
    return sum;
  }
  return sum / float(count);
}

float ResultsMeanWord0(Guest& g, StatRecords* results) {
  return ResultsMean(g, results, [](const ResultRecord& r) { return float(int32_t(r.track_hits)); });
}
float ResultsMeanWord4(Guest& g, StatRecords* results) {
  return ResultsMean(g, results, [](const ResultRecord& r) { return float(int32_t(r.car_hits)); });
}
float ResultsMeanFloat8(Guest& g, StatRecords* results) {
  return ResultsMean(g, results, [](const ResultRecord& r) { return float(r.unknown_8); });
}

// Results::WonPercent: 100 x the races won / the count, in whole percent.
float ResultsWonPercent(Guest& g, StatRecords* results) {
  const int32_t count = results->count;
  int32_t won = 0;
  for (int32_t i = 0; i < count; i++) {
    if (Result(results, i).won != 0) {
      won++;
    }
  }
  if (count == 0) {
    return 0.0f;
  }
  const int32_t hundredths = int32_t(uint32_t(won) * 100u);
  const int32_t percent = base::Divide(hundredths, count);
  g.ctx.fpscr.disableFlushMode();
  return float(double(int64_t(percent)));
}

// Results::AllWord40Are: a full set of 15 whose car ids are all `value`.
bool ResultsAllWord40Are(StatRecords* results, int32_t value) {
  const int32_t count = results->count;
  for (int32_t i = 0; i < count; i++) {
    if (Result(results, i).car_id != value) {
      return false;
    }
  }
  return count == 15;
}

// Results::AnyRepeated: whether some record's first word +20 comes up `times` times or
// more among the records after it. The game counts on its stack: the counts sit 15
// words after the values, so past 15 records the values run over the first counts.
bool ResultsAnyRepeated(StatRecords* results, int32_t times) {
  const int32_t count = results->count;
  const int32_t n = count > 0 ? count : 0;
  std::vector<int32_t> words(size_t(n) + 15, 0);
  int32_t* values = words.data();
  int32_t* counts = words.data() + 15;
  for (int32_t i = 0; i < n; i++) {
    const int32_t value = Result(results, i).unknown_20[0];
    for (int32_t j = 0; j < i; j++) {
      if (values[j] == value) {
        counts[j]++;
      }
    }
    values[i] = value;
    counts[i] = 0;
  }
  for (int32_t j = 0; j < n; j++) {
    if (counts[j] >= times) {
      return true;
    }
  }
  return false;
}

// --- The day log ---

// DayLog::SumRaces and SumWord8: days 1 to 9 (the newest left out), times 0.1.
template <typename Value>
float DayLogSum(Guest& g, DayLog* log, Value value) {
  g.ctx.fpscr.disableFlushMode();
  float sum = 0.0f;
  for (int i = 1; i < 10; i++) {
    sum = float(value(log->days[i])) + sum;
  }
  return sum * 0.1f;  // The float at 0x82001F94.
}

float DayLogSumRaces(Guest& g, DayLog* log) {
  return DayLogSum(g, log, [](const DayLog::Day& d) { return int32_t(d.races); });
}
float DayLogSumWord8(Guest& g, DayLog* log) {
  return DayLogSum(g, log, [](const DayLog::Day& d) { return int32_t(d.unknown_8); });
}

// --- Counters ---

// Counter::AddWin, AddLoss and AddOutcome3: the count up; the item's kind noted on a
// first win (loss, outcome 3) against it; the races up.
void CounterAdd(ResultCounter* counter, const RaceOpponent* opponent, i16_be& count,
                uint16_t record_count, u32_be* kinds) {
  CountUp(count);
  if (record_count == 0) {
    const int8_t kind = At<ItemRecord>(opponent->item)->kind;
    if (kind >= 0) {
      SetBit(kinds, kind);
    }
  }
  CountUp(counter->races);
}

void CounterAddWin(ResultCounter* counter, const RaceOpponent* opponent) {
  CounterAdd(counter, opponent, counter->wins, uint16_t(opponent->record->wins),
             &counter->won_kinds);
}
void CounterAddLoss(ResultCounter* counter, const RaceOpponent* opponent) {
  CounterAdd(counter, opponent, counter->losses, opponent->record->unknown_0,
             &counter->lost_kinds);
}
void CounterAddOutcome3(ResultCounter* counter, const RaceOpponent* opponent) {
  CounterAdd(counter, opponent, counter->outcome3, uint16_t(opponent->record->unknown_4),
             &counter->outcome3_kinds);
}

// WeekCounter::AddLoss: the loss, then the kind 4 and kind 5 losses of the week.
void WeekCounterAddLoss(SaveStats* stats, const RaceOpponent* opponent) {
  CounterAddLoss(&stats->week, opponent);
  switch (At<ItemRecord>(opponent->item)->kind) {
    case 4:
      CountUp(stats->week_kind4_losses);
      break;
    case 5:
      CountUp(stats->week_kind5_losses);
      break;
  }
}

// --- Today's opponents ---

// Opponents::AddWin, AddLoss and AddOutcome3: the day's counter, the item's tally (at
// most 999), and the item added to today's list when it isn't in it.
template <typename Add>
void OpponentsAdd(DayResults* day, const RaceOpponent* opponent, Add add,
                  i16_be DayResults::Tally::*field) {
  add(At<ResultCounter>(guest::AddressOf(day)), opponent);  // The day's first 24 bytes.
  const int32_t id = opponent->id;
  i16_be& count =
      guest::Element<DayResults::Tally>(guest::AddressOf(day->tallies), uint32_t(id))->*field;
  const int32_t raised = int32_t(count) + 1;
  count = int16_t(raised < 999 ? raised : 999);
  const uint32_t listed = day->opponent_count;
  for (uint32_t i = 0; i < listed; i++) {
    if (*guest::Element<i32_be>(guest::AddressOf(day->opponents), i) == id) {
      return;
    }
  }
  *guest::Element<i32_be>(guest::AddressOf(day->opponents), uint32_t(day->opponent_count)) = id;
  day->opponent_count = uint32_t(day->opponent_count) + 1;
}

void OpponentsAddWin(DayResults* day, const RaceOpponent* opponent) {
  OpponentsAdd(day, opponent, CounterAddWin, &DayResults::Tally::wins);
}
void OpponentsAddLoss(DayResults* day, const RaceOpponent* opponent) {
  OpponentsAdd(day, opponent, CounterAddLoss, &DayResults::Tally::losses);
}
void OpponentsAddOutcome3(DayResults* day, const RaceOpponent* opponent) {
  OpponentsAdd(day, opponent, CounterAddOutcome3, &DayResults::Tally::outcome3);
}

// --- Stats ---

// The stats' first 24 bytes are a counter of every result.
ResultCounter* AllResults(SaveStats* stats) { return At<ResultCounter>(guest::AddressOf(stats)); }

// The best streak kept (compared as signed halfwords).
template <typename Best>
void KeepBest(Best& best, u16_be streak) {
  if (int16_t(best) < int16_t(uint16_t(streak))) {
    best = uint16_t(streak);
  }
}

game::StatModeCount* ModeCounts(SaveStats* stats, int32_t mode) {
  return guest::Element<game::StatModeCount>(guest::AddressOf(stats->modes), uint32_t(mode));
}

void CountUpStreak(u16_be& count) {
  if (int16_t(uint16_t(count)) < kMaxCount) {
    count = uint16_t(count + 1);
  }
}

// Stats::AddWin: the counters, the win streaks and their bests, the week's kind 1 wins,
// today's opponents, the mode's counts.
void StatsAddWin(SaveStats* stats, const RaceOpponent* opponent, int32_t mode) {
  CounterAddWin(AllResults(stats), opponent);
  CountUpStreak(stats->win_streak);
  KeepBest(stats->unknown_5968, stats->win_streak);
  DayResults* day = &stats->day_block;
  CountUpStreak(day->win_streak);
  KeepBest(day->best_streak, day->win_streak);
  stats->loss_streak = 0;
  CounterAddWin(&stats->week, opponent);
  if (uint8_t(At<ItemRecord>(opponent->item)->kind) == 1) {
    ::CountUp(stats->week_kind1_wins);
  }
  OpponentsAddWin(day, opponent);
  CounterAddWin(&stats->counter_4924, opponent);
  game::StatModeCount* counts = ModeCounts(stats, mode);
  ::CountUp(counts->wins);
  ::CountUp(counts->results);
}

// Stats::AddLoss
void StatsAddLoss(SaveStats* stats, const RaceOpponent* opponent, int32_t mode) {
  CounterAddLoss(AllResults(stats), opponent);
  CountUpStreak(stats->loss_streak);
  stats->win_streak = 0;
  stats->day_block.win_streak = 0;
  WeekCounterAddLoss(stats, opponent);
  OpponentsAddLoss(&stats->day_block, opponent);
  CounterAddLoss(&stats->counter_4924, opponent);
  game::StatModeCount* counts = ModeCounts(stats, mode);
  ::CountUp(counts->losses);
  ::CountUp(counts->results);
}

// Stats::AddOutcome3: every streak ends.
void StatsAddOutcome3(SaveStats* stats, const RaceOpponent* opponent, int32_t mode) {
  CounterAddOutcome3(AllResults(stats), opponent);
  stats->win_streak = 0;
  stats->day_block.win_streak = 0;
  stats->loss_streak = 0;
  CounterAddOutcome3(&stats->week, opponent);
  OpponentsAddOutcome3(&stats->day_block, opponent);
  CounterAddOutcome3(&stats->counter_4924, opponent);
  game::StatModeCount* counts = ModeCounts(stats, mode);
  ::CountUp(counts->outcome3);
  ::CountUp(counts->results);
}

// Stats::AddPoints: at most 9,999,999.
void StatsAddPoints(SaveStats* stats, int32_t amount) {
  const int32_t points = int32_t(uint32_t(stats->points) + uint32_t(amount));
  stats->points = points > kMaxPoints ? kMaxPoints : points;
}

// RunningMean::Merge: the other mean and count folded in, unless the counts add to 0.
void RunningMeanMerge(Guest& g, RunningMean* mean, float other_mean, int32_t other_count) {
  // The game spills the by-value mean into its caller's parameter area.
  RunningMean* spill = At<RunningMean>(g.ctx.r1.u32 + 24);
  spill->mean = other_mean;
  spill->count = other_count;
  const int32_t old_count = mean->count;
  const int32_t count = int32_t(uint32_t(old_count) + uint32_t(other_count));
  if (count == 0) {
    return;
  }
  mean->count = count;
  g.ctx.fpscr.disableFlushMode();
  const float other_sum = float(other_count) * other_mean;
  const float sum = float(std::fma(double(float(old_count)), double(float(mean->mean)),
                                   double(other_sum)));
  mean->mean = sum / float(count);
}

// RunningMean::MergeTwo: into the stats' two race means.
void StatsMergeMeans(Guest& g, SaveStats* stats, float other_mean, int32_t other_count) {
  guest::StackFrame frame(g.ctx, 112);  // The original's frame: Merge spills into it.
  RunningMeanMerge(g, At<RunningMean>(guest::AddressOf(&stats->unknown_4888[1])), other_mean,
                   other_count);
  RunningMeanMerge(g, At<RunningMean>(guest::AddressOf(&stats->pairs_5880[3])), other_mean,
                   other_count);
}

// --- The save's bits ---

// Bits24::SetAll
void Bits24SetAll(u32_be* bits) {
  bits[0] = 0;
  for (int32_t bit = 0; bit < 24; bit++) {
    SetBit(bits, bit);
  }
}

// ItemFlags::Set: only for player 0 (the flag 0).
void ItemFlagsSet(SaveData* save, int32_t flag, int32_t item) {
  if (flag != 0 || item < 0) {
    return;
  }
  SetBit(save->bits_109596, item);
}

// Locations::Unlock and Unlock2: the location's bit set when it isn't.
void UnlockBit(u32_be* bits, int32_t location) {
  if (location < 0 || BitSet(bits, location)) {
    return;
  }
  SetBit(bits, location);
}
void LocationsUnlock(SaveData* save, int32_t location) {
  UnlockBit(&save->unknown_104728, location);
}
void LocationsUnlock2(SaveData* save, int32_t location) {
  UnlockBit(&save->unknown_104736, location);
}

// Stage::Of: the career stage (0 to 4) from the save's first unset flag; above 6 the
// flag as it is.
uint32_t CareerStage(const SaveData* save) {
  const uint32_t flag = uint32_t(SaveDataFirstUnsetFlag(*save));
  if (flag < 2) {
    return 0;
  }
  if (flag < 4) {
    return 1;
  }
  if (flag == 4) {
    return 2;
  }
  if (flag < 6) {
    return 3;
  }
  if (flag == 6) {
    return 4;
  }
  return flag;
}

}  // namespace game

#define SBX_CAREER_FALLBACK(name)   \
  GUEST_FUNC_PROLOGUE();            \
  Guest g(ctx, base);

// PlayTime::Mark
void game::PlayTimeMark(SaveData* save) {
  save->stats.play_clock_mark = *At<u32_be>(kPlayClock);
}

// Returns r3.
extern "C" GUEST_FUNC(sub_82111598) {
  SBX_CAREER_FALLBACK(sub_82111598)
  PlayTimeMark(At<SaveData>(ctx.r3.u32));
}

uint16_t game::DayResultsWinStreak(const DayResults* day) { return day->win_streak; }

extern "C" GUEST_FUNC(sub_821104A8) {  // DayResults::WinStreak
  SBX_CAREER_FALLBACK(sub_821104A8)
  ctx.r3.u64 = DayResultsWinStreak(At<DayResults>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_821104B0) {  // DayResults::BestStreak
  SBX_CAREER_FALLBACK(sub_821104B0)
  ctx.r3.u64 = At<DayResults>(ctx.r3.u32)->best_streak;
}

uint32_t game::DayResultsWord4832(const DayResults* day) { return day->unknown_4832; }

extern "C" GUEST_FUNC(sub_821104C8) {  // DayResults::Word4832
  SBX_CAREER_FALLBACK(sub_821104C8)
  ctx.r3.u64 = DayResultsWord4832(At<DayResults>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82110A80) {  // Stats::WinStreak
  SBX_CAREER_FALLBACK(sub_82110A80)
  ctx.r3.u64 = At<game::SaveStats>(ctx.r3.u32)->win_streak;
}

using namespace game;

// The last results: r3 the stats' records (+4948).
extern "C" GUEST_FUNC(sub_821104D0) {  // Results::MeanWord0
  SBX_CAREER_FALLBACK(sub_821104D0)
  ctx.f1.f64 = double(ResultsMeanWord0(g, At<StatRecords>(ctx.r3.u32)));
}

extern "C" GUEST_FUNC(sub_82110538) {  // Results::MeanWord4
  SBX_CAREER_FALLBACK(sub_82110538)
  ctx.f1.f64 = double(ResultsMeanWord4(g, At<StatRecords>(ctx.r3.u32)));
}

extern "C" GUEST_FUNC(sub_821105A0) {  // Results::MeanFloat8
  SBX_CAREER_FALLBACK(sub_821105A0)
  ctx.f1.f64 = double(ResultsMeanFloat8(g, At<StatRecords>(ctx.r3.u32)));
}

extern "C" GUEST_FUNC(sub_821105F8) {  // Results::WonPercent
  SBX_CAREER_FALLBACK(sub_821105F8)
  ctx.f1.f64 = double(ResultsWonPercent(g, At<StatRecords>(ctx.r3.u32)));
}

extern "C" GUEST_FUNC(sub_82110678) {  // Results::AllWord40Are: r4 the value
  SBX_CAREER_FALLBACK(sub_82110678)
  ctx.r3.u64 = ResultsAllWord40Are(At<StatRecords>(ctx.r3.u32), ctx.r4.s32) ? 1 : 0;
}

extern "C" GUEST_FUNC(sub_82110708) {  // Results::AnyRepeated: r4 the times
  SBX_CAREER_FALLBACK(sub_82110708)
  ctx.r3.u64 = ResultsAnyRepeated(At<StatRecords>(ctx.r3.u32), ctx.r4.s32) ? 1 : 0;
}

// The day log: r3 the stats' +5672.
extern "C" GUEST_FUNC(sub_82110898) {  // DayLog::SumRaces
  SBX_CAREER_FALLBACK(sub_82110898)
  ctx.f1.f64 = double(DayLogSumRaces(g, At<DayLog>(ctx.r3.u32)));
}

extern "C" GUEST_FUNC(sub_821108E0) {  // DayLog::SumWord8
  SBX_CAREER_FALLBACK(sub_821108E0)
  ctx.f1.f64 = double(DayLogSumWord8(g, At<DayLog>(ctx.r3.u32)));
}

// DayBlock::AddWord4832
void game::DayResultsAddWord4832(DayResults* day, uint32_t amount) {
  day->unknown_4832 = uint32_t(day->unknown_4832) + amount;
}

extern "C" GUEST_FUNC(sub_821104B8) {
  SBX_CAREER_FALLBACK(sub_821104B8)
  DayResultsAddWord4832(At<DayResults>(ctx.r3.u32), ctx.r4.u32);
}

// Counters: r3 the counter, r4 the opponent.
extern "C" GUEST_FUNC(sub_82111DA0) {  // Counter::AddWin
  SBX_CAREER_FALLBACK(sub_82111DA0)
  CounterAddWin(At<ResultCounter>(ctx.r3.u32), At<RaceOpponent>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82111E10) {  // Counter::AddLoss
  SBX_CAREER_FALLBACK(sub_82111E10)
  CounterAddLoss(At<ResultCounter>(ctx.r3.u32), At<RaceOpponent>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82111E80) {  // Counter::AddOutcome3
  SBX_CAREER_FALLBACK(sub_82111E80)
  CounterAddOutcome3(At<ResultCounter>(ctx.r3.u32), At<RaceOpponent>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82111EF0) {  // WeekCounter::AddLoss: r3 the stats' +4864
  SBX_CAREER_FALLBACK(sub_82111EF0)
  WeekCounterAddLoss(At<SaveStats>(ctx.r3.u32 - uint32_t(offsetof(SaveStats, week))),
                     At<RaceOpponent>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82110A88) {  // Stats::AddPoints: r4 the amount
  SBX_CAREER_FALLBACK(sub_82110A88)
  StatsAddPoints(At<SaveStats>(ctx.r3.u32), ctx.r4.s32);
}

// RunningMean::Merge: r4 the other mean (upper word, a float) and count (lower word).
extern "C" GUEST_FUNC(sub_82111C40) {
  SBX_CAREER_FALLBACK(sub_82111C40)
  RunningMeanMerge(g, At<RunningMean>(ctx.r3.u32), std::bit_cast<float>(uint32_t(ctx.r4.u64 >> 32)),
                   int32_t(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_821120D8) {  // RunningMean::MergeTwo: r3 the stats
  SBX_CAREER_FALLBACK(sub_821120D8)
  StatsMergeMeans(g, At<SaveStats>(ctx.r3.u32), std::bit_cast<float>(uint32_t(ctx.r4.u64 >> 32)),
                  int32_t(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_821129F0) {  // Bits24::SetAll
  SBX_CAREER_FALLBACK(sub_821129F0)
  Bits24SetAll(At<u32_be>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_821129B0) {  // ItemFlags::Set: r4 the flag, r5 the item
  SBX_CAREER_FALLBACK(sub_821129B0)
  ItemFlagsSet(At<SaveData>(ctx.r3.u32), ctx.r4.s32, ctx.r5.s32);
}

extern "C" GUEST_FUNC(sub_82111CB0) {  // Locations::Unlock: r4 the location
  SBX_CAREER_FALLBACK(sub_82111CB0)
  LocationsUnlock(At<SaveData>(ctx.r3.u32), ctx.r4.s32);
}

extern "C" GUEST_FUNC(sub_82111D28) {  // Locations::Unlock2
  SBX_CAREER_FALLBACK(sub_82111D28)
  LocationsUnlock2(At<SaveData>(ctx.r3.u32), ctx.r4.s32);
}

extern "C" GUEST_FUNC(sub_82112188) {  // Stage::Of
  SBX_CAREER_FALLBACK(sub_82112188)
  ctx.r3.u64 = CareerStage(At<SaveData>(ctx.r3.u32));
}

// Career::EventQuery: `none` nonzero gives -1, else the race event's answer
// (given the save and 0).
uint32_t game::CareerEventQuery(Guest& g, SaveData* save, uint32_t none) {
  if (none != 0) {
    return UINT32_MAX;
  }
  return uint32_t(race_event::RefreshCurrent(g));
}

extern "C" GUEST_FUNC(sub_821115A8) {
  SBX_CAREER_FALLBACK(sub_821115A8)
  if (ctx.r4.u32 != 0) {
    ctx.r3.s64 = -1;
    return;
  }
  ctx.r3.u64 = CareerEventQuery(g, At<SaveData>(ctx.r3.u32), 0);
}

// Today's opponents: r3 the day block (stats +24), r4 the opponent.
extern "C" GUEST_FUNC(sub_82113620) {  // Opponents::AddWin
  SBX_CAREER_FALLBACK(sub_82113620)
  OpponentsAddWin(At<DayResults>(ctx.r3.u32), At<RaceOpponent>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_821136D0) {  // Opponents::AddLoss
  SBX_CAREER_FALLBACK(sub_821136D0)
  OpponentsAddLoss(At<DayResults>(ctx.r3.u32), At<RaceOpponent>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_82113778) {  // Opponents::AddOutcome3
  SBX_CAREER_FALLBACK(sub_82113778)
  OpponentsAddOutcome3(At<DayResults>(ctx.r3.u32), At<RaceOpponent>(ctx.r4.u32));
}

// The stats' results: r3 the stats, r4 the opponent, r5 the mode.
extern "C" GUEST_FUNC(sub_82113B08) {  // Stats::AddWin
  SBX_CAREER_FALLBACK(sub_82113B08)
  StatsAddWin(At<SaveStats>(ctx.r3.u32), At<RaceOpponent>(ctx.r4.u32), ctx.r5.s32);
}

extern "C" GUEST_FUNC(sub_82113C08) {  // Stats::AddLoss
  SBX_CAREER_FALLBACK(sub_82113C08)
  StatsAddLoss(At<SaveStats>(ctx.r3.u32), At<RaceOpponent>(ctx.r4.u32), ctx.r5.s32);
}

extern "C" GUEST_FUNC(sub_82113CA0) {  // Stats::AddOutcome3
  SBX_CAREER_FALLBACK(sub_82113CA0)
  StatsAddOutcome3(At<SaveStats>(ctx.r3.u32), At<RaceOpponent>(ctx.r4.u32), ctx.r5.s32);
}
