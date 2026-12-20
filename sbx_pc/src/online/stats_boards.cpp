// The game's stats views as leaderboards. See stats_boards.h.
//
// Which property goes in which column was worked out from the game's own
// reads and writes (game/network.cpp, game/online_requests.cpp, the ranking
// screens); the game's title data that defined the views on Xbox Live isn't
// in the repo.

#include "online/stats_boards.h"

#include <algorithm>
#include <limits>

namespace sbx::online::stats {

namespace {

// The written properties (Xbox Live: XUSER_PROPERTY ids).
constexpr uint32_t kTimeProperty = 0x20000006;    // the time attack's time (ms)
constexpr uint32_t kRegionProperty = 0x1000000B;  // the player's region
constexpr uint32_t kCarProperty = 0x1000000C;     // the time attack's car
constexpr uint32_t kWinsProperty = 0x20000004;    // a race: 1 for a win
constexpr uint32_t kRacesProperty = 0x20000005;   // a race: 1
constexpr uint32_t kPointsProperty = 0x20000008;  // a race's score

// The time attack's boards (views 1 to 16, a course each) and the online
// races' (view 18).
constexpr uint32_t kFirstTimeBoard = 1;
constexpr uint32_t kLastTimeBoard = 16;
constexpr uint32_t kRaceView = 18;

std::string ViewName(uint32_t view) { return "V" + std::to_string(view); }
std::string ColumnStat(uint32_t view, uint16_t column) {
  return ViewName(view) + "_C" + std::to_string(column);
}

std::vector<BoardDef> MakeBoards() {
  std::vector<BoardDef> boards;
  for (uint32_t view = kFirstTimeBoard; view <= kLastTimeBoard; ++view) {
    BoardDef board;
    board.view = view;
    board.leaderboard = ViewName(view);
    board.ranked = 0;
    board.lower_first = true;
    board.rating_time_left = true;
    board.best_row_only = true;
    board.stats = {
        {ColumnStat(view, 1), kTimeProperty, Aggregation::kMin, 1, kInt64},
        {ColumnStat(view, 2), kRegionProperty, Aggregation::kLatest, 2, kInt32},
        {ColumnStat(view, 3), kCarProperty, Aggregation::kLatest, 3, kInt32},
    };
    boards.push_back(std::move(board));
  }
  BoardDef races;
  races.view = kRaceView;
  races.leaderboard = ViewName(kRaceView);
  races.ranked = 3;
  races.stats = {
      {ColumnStat(kRaceView, 1), kWinsProperty, Aggregation::kSum, 1, kInt64},
      {ColumnStat(kRaceView, 2), kRacesProperty, Aggregation::kSum, 2, kInt64},
      {ColumnStat(kRaceView, 3), kRegionProperty, Aggregation::kLatest, 3, kInt32},
      {ViewName(kRaceView) + "_R", kPointsProperty, Aggregation::kSum, 0, kInt64},
  };
  boards.push_back(std::move(races));
  return boards;
}

int32_t ToStat(int64_t value) {
  return int32_t(std::clamp<int64_t>(value, std::numeric_limits<int32_t>::min(),
                                     std::numeric_limits<int32_t>::max()));
}

std::string ProfileName(const std::string& name) {
  std::string clean;
  for (const char c : name) {
    if (c >= 0x20 && c < 0x7F) clean += c;
    if (clean.size() == 15) break;
  }
  return clean;
}

void Store16(uint8_t* out, uint32_t offset, uint16_t value) {
  out[offset] = uint8_t(value >> 8);
  out[offset + 1] = uint8_t(value);
}
void Store32(uint8_t* out, uint32_t offset, uint32_t value) {
  for (int i = 0; i < 4; ++i) out[offset + i] = uint8_t(value >> (24 - 8 * i));
}
void Store64(uint8_t* out, uint32_t offset, uint64_t value) {
  Store32(out, offset, uint32_t(value >> 32));
  Store32(out, offset + 4, uint32_t(value));
}

}  // namespace

const char* AggregationName(Aggregation aggregation) {
  switch (aggregation) {
    case Aggregation::kMin: return "MIN";
    case Aggregation::kMax: return "MAX";
    case Aggregation::kSum: return "SUM";
    case Aggregation::kLatest: return "LATEST";
  }
  return "?";
}

const StatDef* BoardDef::ForColumn(uint16_t column) const {
  if (column == 0) return nullptr;
  for (const StatDef& stat : stats) {
    if (stat.column == column) return &stat;
  }
  return nullptr;
}

const std::vector<BoardDef>& AllBoards() {
  static const std::vector<BoardDef> boards = MakeBoards();
  return boards;
}

const BoardDef* FindBoard(uint32_t view) {
  for (const BoardDef& board : AllBoards()) {
    if (board.view == view) return &board;
  }
  return nullptr;
}

std::vector<Ingest> PlanIngest(const BoardDef& board, const std::vector<Property>& properties,
                               std::optional<int32_t> best) {
  const auto find = [&](uint32_t id) -> const Property* {
    for (const Property& p : properties) {
      if (p.id == id) return &p;
    }
    return nullptr;
  };
  const Property* ranked = find(board.RankedStat().property);
  bool whole_row = true;
  if (board.best_row_only && best && (!ranked || !board.Better(ToStat(ranked->value), *best))) {
    whole_row = false;  // not a better score: the row keeps the best one's columns
  }
  std::vector<Ingest> plan;
  for (size_t i = 0; i < board.stats.size(); ++i) {
    const Property* p = find(board.stats[i].property);
    if (!p || (!whole_row && i != board.ranked)) continue;
    plan.push_back({board.stats[i].name, ToStat(p->value)});
  }
  return plan;
}

void SortRanks(std::vector<Entry>& entries) {
  std::stable_sort(entries.begin(), entries.end(),
                   [](const Entry& a, const Entry& b) { return a.rank < b.rank; });
  if (!entries.empty() && entries.front().rank == 0) {
    for (Entry& e : entries) ++e.rank;
  }
}

void MergeLocalBest(const BoardDef& board, std::vector<Entry>& entries, const std::string& user,
                    const std::string& name, int32_t score) {
  if (user.empty()) return;
  std::string shown = name;
  const auto at = std::find_if(entries.begin(), entries.end(),
                               [&](const Entry& e) { return e.user == user; });
  if (at != entries.end()) {
    if (!board.Better(score, at->score)) return;
    if (!at->name.empty()) shown = at->name;
    entries.erase(at);
  }
  // After the records with an equal or better score.
  size_t index = 0;
  while (index < entries.size() && !board.Better(score, entries[index].score)) ++index;
  entries.insert(entries.begin() + index, Entry{user, 0, score, shown});
  for (size_t i = 0; i < entries.size(); ++i) entries[i].rank = uint32_t(i + 1);
}

std::vector<Entry> PageByRank(const std::vector<Entry>& entries, uint32_t first_rank,
                              uint32_t rows) {
  std::vector<Entry> page;
  for (const Entry& e : entries) {
    if (page.size() >= rows) break;
    if (e.rank >= first_rank) page.push_back(e);
  }
  return page;
}

std::vector<Entry> PageAroundUser(const std::vector<Entry>& entries, const std::string& user,
                                  uint32_t rows) {
  size_t index = 0;
  while (index < entries.size() && entries[index].user != user) ++index;
  if (index == entries.size() || rows == 0) return {};
  size_t first = 0;
  if (index >= rows) {
    first = index - rows / 2;
    if (first + rows > entries.size()) first = entries.size() > rows ? entries.size() - rows : 0;
  }
  const size_t end = std::min(entries.size(), first + rows);
  return std::vector<Entry>(entries.begin() + first, entries.begin() + end);
}

Row MakeRow(const BoardDef& board, const std::vector<uint16_t>& columns, uint64_t xuid,
            const std::string& user, const Entry* entry, const Scores& scores) {
  const auto user_scores = user.empty() ? scores.end() : scores.find(user);
  const auto stat_value = [&](const std::string& stat) -> std::optional<int32_t> {
    if (user_scores == scores.end()) return std::nullopt;
    const auto it = user_scores->second.find(stat);
    if (it == user_scores->second.end()) return std::nullopt;
    return it->second;
  };

  Row row;
  row.xuid = xuid;
  std::optional<int32_t> score;
  if (entry) {
    row.rank = entry->rank;
    row.name = ProfileName(entry->name);
    score = entry->score;
  } else {
    score = stat_value(board.RankedStat().name);
  }
  if (score) row.rating = board.rating_time_left ? kTimeLimit - *score : *score;
  for (const uint16_t id : columns) {
    Value value;
    value.column = id;
    const StatDef* stat = board.ForColumn(id);
    const std::optional<int32_t> found =
        !stat ? std::nullopt : (stat == &board.RankedStat() ? score : stat_value(stat->name));
    if (found) {
      value.type = stat->type;
      value.value = *found;
    }
    row.columns.push_back(value);
  }
  return row;
}

Row EmptyRow(const std::vector<uint16_t>& columns, uint64_t xuid, const std::string& name) {
  Row row;
  row.xuid = xuid;
  row.name = ProfileName(name);
  for (const uint16_t id : columns) row.columns.push_back(Value{id, kNull, 0});
  return row;
}

uint64_t XuidForUser(const std::string& user) {
  uint64_t hash = 0xCBF29CE484222325ull;  // FNV-1a
  for (const char c : user) hash = (hash ^ uint8_t(c)) * 0x100000001B3ull;
  return 0x0009000000000000ull | (hash & 0x0000FFFFFFFFFFFFull);
}

uint32_t ResultsSize(const std::vector<View>& views) {
  uint32_t size = kResultsHeaderSize + uint32_t(views.size()) * kViewSize;
  for (const View& view : views) {
    for (const Row& row : view.rows) size += kRowSize + uint32_t(row.columns.size()) * kColumnSize;
  }
  return size;
}

uint32_t ResultsSize(const std::vector<uint32_t>& column_counts, uint32_t rows) {
  uint32_t size = kResultsHeaderSize + uint32_t(column_counts.size()) * kViewSize;
  for (const uint32_t columns : column_counts) size += rows * (kRowSize + columns * kColumnSize);
  return size;
}

void WriteResults(uint8_t* out, uint32_t address, const std::vector<View>& views) {
  std::fill(out, out + ResultsSize(views), uint8_t(0));
  Store32(out, 0, uint32_t(views.size()));                                    // dwNumViews
  Store32(out, 4, views.empty() ? 0 : address + kResultsHeaderSize);           // pViews
  uint32_t next = kResultsHeaderSize + uint32_t(views.size()) * kViewSize;
  for (size_t v = 0; v < views.size(); ++v) {
    const View& view = views[v];
    const uint32_t at = kResultsHeaderSize + uint32_t(v) * kViewSize;
    const uint32_t rows = next;
    next += uint32_t(view.rows.size()) * kRowSize;
    Store32(out, at + 0, view.view);                                       // dwViewId
    Store32(out, at + 4, view.total);                                      // dwTotalViewRows
    Store32(out, at + 8, uint32_t(view.rows.size()));                      // dwNumRows
    Store32(out, at + 12, view.rows.empty() ? 0 : address + rows);         // pRows
    for (size_t r = 0; r < view.rows.size(); ++r) {
      const Row& row = view.rows[r];
      const uint32_t row_at = rows + uint32_t(r) * kRowSize;
      Store64(out, row_at + 0, row.xuid);                                  // xuid
      Store32(out, row_at + 8, row.rank);                                  // dwRank
      Store64(out, row_at + 16, uint64_t(row.rating));                     // i64Rating
      for (size_t i = 0; i < row.name.size() && i < 15; ++i) {
        out[row_at + 24 + i] = uint8_t(row.name[i]);                       // szGamertag
      }
      Store32(out, row_at + 40, uint32_t(row.columns.size()));             // dwNumColumns
      Store32(out, row_at + 44, row.columns.empty() ? 0 : address + next); // pColumns
      for (const Value& value : row.columns) {
        Store16(out, next + 0, value.column);  // wColumnId
        out[next + 8] = value.type;            // XUSER_DATA: type, then the value at +8
        if (value.type == kInt32) Store32(out, next + 16, uint32_t(int32_t(value.value)));
        if (value.type == kInt64) Store64(out, next + 16, uint64_t(value.value));
        next += kColumnSize;
      }
    }
  }
}

}  // namespace sbx::online::stats
