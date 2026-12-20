// The game's stats views as leaderboards on an online service (EOS): which
// stat keeps each written property, which leaderboard ranks each view, and
// the read results the game gets back, laid out as the Xbox's
// XUSER_STATS_READ_RESULTS. Plain data in and out (no guest memory, no SDK),
// so it can be tested without the network (tests/online/stats_boards_test.cpp).
// The list of stats and leaderboards is in docs/online.md, "Leaderboards".

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace sbx::online::stats {

// How a stat combines what is ingested (the service's aggregations).
enum class Aggregation { kMin, kMax, kSum, kLatest };
const char* AggregationName(Aggregation aggregation);

// Xbox Live: XUSER_DATA_TYPE_*.
constexpr uint8_t kInt32 = 1;
constexpr uint8_t kInt64 = 2;
constexpr uint8_t kNull = 0xFF;

// The time attack's longest time (60 minutes, ms): its rating is the time
// left of it, so a better time rates higher.
constexpr int64_t kTimeLimit = 3600000;

// A stat kept for a view: the property written for it and the column it
// answers (0: none; it gives the rating).
struct StatDef {
  std::string name;
  uint32_t property = 0;
  Aggregation aggregation = Aggregation::kSum;
  uint16_t column = 0;
  uint8_t type = kInt64;
};

// A view (an Xbox Live leaderboard) and the leaderboard that ranks it.
struct BoardDef {
  uint32_t view = 0;
  std::string leaderboard;
  size_t ranked = 0;               // the stat the leaderboard ranks, in `stats`
  bool lower_first = false;        // the lowest score ranks first (a time)
  bool rating_time_left = false;   // rating = kTimeLimit - score, else the score
  bool best_row_only = false;      // the other stats only go with a better score
  std::vector<StatDef> stats;

  const StatDef& RankedStat() const { return stats[ranked]; }
  const StatDef* ForColumn(uint16_t column) const;
  bool Better(int32_t score, int32_t than) const {
    return lower_first ? score < than : score > than;
  }
};

// The view's board, or null for a view kept nowhere (the skill view).
const BoardDef* FindBoard(uint32_t view);
const std::vector<BoardDef>& AllBoards();

// --- Writes ---

// A property written with the stats (Xbox Live: XUSER_PROPERTY), its value
// widened.
struct Property {
  uint32_t id = 0;
  int64_t value = 0;
};
struct Ingest {
  std::string stat;
  int32_t amount = 0;
};
// What a view's write ingests. `best`: the player's best score known on
// the board (for best_row_only).
std::vector<Ingest> PlanIngest(const BoardDef& board, const std::vector<Property>& properties,
                               std::optional<int32_t> best);

// --- Reads ---

// A leaderboard record: the service's user id, rank (from 1), score and
// display name.
struct Entry {
  std::string user;
  uint32_t rank = 0;
  int32_t score = 0;
  std::string name;
};
// Stat values by user, then by stat name.
using Scores = std::map<std::string, std::map<std::string, int32_t>>;

// Records in rank order, ranks from 1 (a service giving them from 0 is
// moved up).
void SortRanks(std::vector<Entry>& entries);
// The local player's score put on the board when it beats theirs there (or
// they aren't there yet): what was just written may not have reached the
// service's board. Ranks are counted again after.
void MergeLocalBest(const BoardDef& board, std::vector<Entry>& entries, const std::string& user,
                    const std::string& name, int32_t score);
// Up to `rows` records from `first_rank`.
std::vector<Entry> PageByRank(const std::vector<Entry>& entries, uint32_t first_rank,
                              uint32_t rows);
// Up to `rows` records holding `user`: from rank 1 when the user is in the
// first `rows`, else with the user in the middle. None when the user isn't
// on the board.
std::vector<Entry> PageAroundUser(const std::vector<Entry>& entries, const std::string& user,
                                  uint32_t rows);

// A column's value as the game reads it; kNull for none.
struct Value {
  uint16_t column = 0;
  uint8_t type = kNull;
  int64_t value = 0;
};
// An XUSER_STATS_ROW.
struct Row {
  uint64_t xuid = 0;
  uint32_t rank = 0;
  int64_t rating = 0;
  std::string name;  // cut to 15 characters
  std::vector<Value> columns;
};
// An XUSER_STATS_VIEW: `total` the board's rows in all.
struct View {
  uint32_t view = 0;
  uint32_t total = 0;
  std::vector<Row> rows;
};

// A row for `user` (empty: unknown to the service) with `columns`: the
// record (null if the user isn't on the board) and the other stats from
// `scores`. A user without a record but with the ranked stat in `scores`
// gets its value (rank 0).
Row MakeRow(const BoardDef& board, const std::vector<uint16_t>& columns, uint64_t xuid,
            const std::string& user, const Entry* entry, const Scores& scores);
// A row without stats: the columns null.
Row EmptyRow(const std::vector<uint16_t>& columns, uint64_t xuid, const std::string& name);

// An Xbox-style user id (online, 0x0009...) for a service user id: the same
// on every PC.
uint64_t XuidForUser(const std::string& user);

// --- The results record ---

constexpr uint32_t kResultsHeaderSize = 8;  // XUSER_STATS_READ_RESULTS
constexpr uint32_t kViewSize = 16;          // XUSER_STATS_VIEW
constexpr uint32_t kRowSize = 48;           // XUSER_STATS_ROW
constexpr uint32_t kColumnSize = 24;        // XUSER_STATS_COLUMN

// The room the views take: the header, the views, each view's rows after
// them, each row's columns after its view's rows.
uint32_t ResultsSize(const std::vector<View>& views);
// The room for `rows` rows of `column_counts` columns a view.
uint32_t ResultsSize(const std::vector<uint32_t>& column_counts, uint32_t rows);
// Writes the views at `out`, which is guest address `address` (pointers in
// the record are guest addresses; everything big-endian).
void WriteResults(uint8_t* out, uint32_t address, const std::vector<View>& views);

}  // namespace sbx::online::stats
