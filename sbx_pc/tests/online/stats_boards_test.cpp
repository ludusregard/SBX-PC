// online/stats_boards.cpp without the network: the views' stats and
// leaderboards, what a write ingests, and fake EOS leaderboard records and
// user scores turned into the game's read results, checked byte by byte as
// the game reads them (XUSER_STATS_READ_RESULTS, big-endian, guest pointers).
//
//   clang++ -std=c++20 -I sbx_pc/src sbx_pc/tests/online/stats_boards_test.cpp \
//       sbx_pc/src/online/stats_boards.cpp -o stats_boards_test && ./stats_boards_test

#include "online/stats_boards.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace stats = sbx::online::stats;

namespace {

int g_failures = 0;

void Check(bool ok, const std::string& what) {
  std::printf("  %s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
  if (!ok) ++g_failures;
}

// The results as the game reads them: guest addresses into `buffer`.
struct Reader {
  const std::vector<uint8_t>& buffer;
  uint32_t address;

  uint32_t At(uint32_t guest) const { return guest - address; }
  uint16_t U16(uint32_t guest) const {
    const uint32_t o = At(guest);
    return uint16_t(buffer[o] << 8 | buffer[o + 1]);
  }
  uint32_t U32(uint32_t guest) const {
    const uint32_t o = At(guest);
    return uint32_t(buffer[o]) << 24 | uint32_t(buffer[o + 1]) << 16 |
           uint32_t(buffer[o + 2]) << 8 | buffer[o + 3];
  }
  uint64_t U64(uint32_t guest) const { return uint64_t(U32(guest)) << 32 | U32(guest + 4); }
  uint8_t U8(uint32_t guest) const { return buffer[At(guest)]; }
  std::string Name(uint32_t guest) const {
    return std::string(reinterpret_cast<const char*>(&buffer[At(guest)]));
  }
};

const std::string kLocal = "0002aaaaaaaaaaaaaaaaaaaaaaaaaaaa";
const std::string kOther = "0002bbbbbbbbbbbbbbbbbbbbbbbbbbbb";
const std::string kThird = "0002cccccccccccccccccccccccccccc";

void TestBoards() {
  std::printf("boards\n");
  for (uint32_t view = 1; view <= 16; ++view) {
    const stats::BoardDef* board = stats::FindBoard(view);
    if (!board) {
      Check(false, "time board " + std::to_string(view));
      continue;
    }
    const std::string v = "V" + std::to_string(view);
    if (view == 1) {
      Check(board->leaderboard == "V1" && board->RankedStat().name == "V1_C1" &&
                board->RankedStat().aggregation == stats::Aggregation::kMin && board->lower_first,
            "view 1: leaderboard V1 on V1_C1 (MIN, lowest first)");
      Check(board->ForColumn(2)->name == "V1_C2" && board->ForColumn(3)->name == "V1_C3" &&
                board->ForColumn(2)->aggregation == stats::Aggregation::kLatest,
            "view 1: columns 2 and 3 in V1_C2, V1_C3 (LATEST)");
    }
    if (board->leaderboard != v) Check(false, "view " + v + " leaderboard name");
  }
  const stats::BoardDef* races = stats::FindBoard(18);
  Check(races && races->leaderboard == "V18" && races->RankedStat().name == "V18_R" &&
            !races->lower_first && races->ForColumn(1)->name == "V18_C1",
        "view 18: leaderboard V18 on V18_R, highest first");
  Check(!stats::FindBoard(0xFFFF0000) && !stats::FindBoard(17) && !stats::FindBoard(0),
        "the skill view and others aren't kept");
}

void TestIngest() {
  std::printf("writes\n");
  const stats::BoardDef& board = *stats::FindBoard(3);
  // As OnlineMatch::WriteStats writes them: time, time left, region, car.
  const std::vector<stats::Property> time_attack = {
      {0x20000006, 95123}, {0x20000009, 3600000 - 95123}, {0x1000000B, 53}, {0x1000000C, 41}};
  auto plan = stats::PlanIngest(board, time_attack, std::nullopt);
  Check(plan.size() == 3 && plan[0].stat == "V3_C1" && plan[0].amount == 95123 &&
            plan[1].stat == "V3_C2" && plan[1].amount == 53 && plan[2].stat == "V3_C3" &&
            plan[2].amount == 41,
        "first time: time, region and car (the time left isn't kept)");
  plan = stats::PlanIngest(board, time_attack, 90000);
  Check(plan.size() == 1 && plan[0].stat == "V3_C1", "a slower time: the time alone");
  plan = stats::PlanIngest(board, time_attack, 99000);
  Check(plan.size() == 3, "a better time: the whole row");

  // As Network::WriteStats writes the race view.
  const std::vector<stats::Property> race = {
      {0x20000005, 1}, {0x20000004, 1}, {0x20000008, 120}, {0x1000000B, 103}};
  plan = stats::PlanIngest(*stats::FindBoard(18), race, 5);
  Check(plan.size() == 4 && plan[0].stat == "V18_C1" && plan[0].amount == 1 &&
            plan[1].stat == "V18_C2" && plan[3].stat == "V18_R" && plan[3].amount == 120,
        "a race: wins, races, region, points");
  plan = stats::PlanIngest(board, {{0x20000006, int64_t(1) << 40}}, std::nullopt);
  Check(plan.size() == 1 && plan[0].amount == 0x7FFFFFFF, "a value past 32 bits is clamped");
}

void TestPages() {
  std::printf("pages\n");
  const stats::BoardDef& board = *stats::FindBoard(1);
  // EOS records out of order with ranks from 0.
  std::vector<stats::Entry> entries = {
      {kThird, 2, 70000, "Third"}, {kOther, 0, 50000, "Other"}, {"0002dd", 1, 60000, "D"}};
  stats::SortRanks(entries);
  Check(entries[0].user == kOther && entries[0].rank == 1 && entries[2].rank == 3,
        "records sorted, ranks from 1");

  // The player's time written this run, not on the board yet.
  stats::MergeLocalBest(board, entries, kLocal, "Me", 55000);
  Check(entries.size() == 4 && entries[1].user == kLocal && entries[1].rank == 2 &&
            entries[3].rank == 4,
        "a newer best goes in at its place, ranks counted again");
  stats::MergeLocalBest(board, entries, kLocal, "Me", 65000);
  Check(entries[1].user == kLocal && entries[1].score == 55000, "a worse one changes nothing");

  std::vector<stats::Entry> many;
  for (uint32_t i = 0; i < 300; ++i) {
    many.push_back({"u" + std::to_string(i), i + 1, int32_t(1000 + i), ""});
  }
  auto page = stats::PageByRank(many, 1, 100);
  Check(page.size() == 100 && page.front().rank == 1 && page.back().rank == 100, "by rank from 1");
  page = stats::PageByRank(many, 251, 100);
  Check(page.size() == 50 && page.front().rank == 251, "by rank near the end");
  page = stats::PageAroundUser(many, "u40", 100);
  Check(page.size() == 100 && page.front().rank == 1, "around a player in the first page: from 1");
  page = stats::PageAroundUser(many, "u150", 100);
  Check(page.size() == 100 && page.front().rank == 101 && page[50].user == "u150",
        "around a player further down: in the middle");
  page = stats::PageAroundUser(many, "u290", 100);
  Check(page.size() == 100 && page.back().rank == 300, "around a player near the end");
  Check(stats::PageAroundUser(many, "nobody", 100).empty(), "a player not on the board: none");
}

// Fake EOS answers for a ranking screen's read (board 5, columns 1 to 3)
// through to the bytes the game reads.
void TestResults() {
  std::printf("results\n");
  const stats::BoardDef& board = *stats::FindBoard(5);
  const std::vector<uint16_t> columns = {1, 2, 3};
  std::vector<stats::Entry> entries = {{kOther, 1, 61234, "AVeryLongDisplayName"},
                                       {kLocal, 2, 62000, "Me"}};
  stats::Scores scores;
  scores[kOther]["V5_C2"] = 103;
  scores[kOther]["V5_C3"] = 17;
  scores[kLocal]["V5_C2"] = 53;  // no car stat for this one

  stats::View view;
  view.view = 5;
  view.total = 2;
  for (const stats::Entry& e : entries) {
    view.rows.push_back(
        stats::MakeRow(board, columns, stats::XuidForUser(e.user), e.user, &e, scores));
  }
  const std::vector<stats::View> views = {view};
  const uint32_t size = stats::ResultsSize(views);
  Check(size == 8 + 16 + 2 * (48 + 3 * 24), "size: header, view, rows, columns");
  Check(stats::ResultsSize({3}, 100) == 8 + 16 + 100 * (48 + 72), "an enumerator's size");

  const uint32_t address = 0x40001000;
  std::vector<uint8_t> buffer(size + 16, 0xCD);
  stats::WriteResults(buffer.data(), address, views);
  const Reader r{buffer, address};
  Check(r.U32(address) == 1 && r.U32(address + 4) == address + 8, "dwNumViews, pViews");
  const uint32_t v = address + 8;
  Check(r.U32(v) == 5 && r.U32(v + 4) == 2 && r.U32(v + 8) == 2 && r.U32(v + 12) == address + 24,
        "the view: id, total, rows, pRows");
  const uint32_t row0 = r.U32(v + 12);
  const uint32_t row1 = row0 + 48;
  Check(r.U64(row0) == stats::XuidForUser(kOther) && (r.U64(row0) >> 48) == 0x0009,
        "row 0: an online XUID from the EOS user");
  Check(r.U32(row0 + 8) == 1 && r.U64(row0 + 16) == uint64_t(3600000 - 61234),
        "row 0: rank 1, rating the time left");
  Check(r.Name(row0 + 24) == "AVeryLongDispla" && r.U8(row0 + 39) == 0,
        "row 0: the display name cut to 15 characters");
  Check(r.U32(row0 + 40) == 3 && r.U32(row0 + 44) == address + 24 + 96, "row 0: columns after the rows");
  const uint32_t c0 = r.U32(row0 + 44);
  // The ranking screen's reads: the time as a 64-bit value, region and car
  // as the first word.
  Check(r.U16(c0) == 1 && r.U8(c0 + 8) == stats::kInt64 && r.U64(c0 + 16) == 61234,
        "column 1: the time, int64");
  Check(r.U16(c0 + 24) == 2 && r.U8(c0 + 32) == stats::kInt32 && r.U32(c0 + 40) == 103 &&
            r.U32(c0 + 44) == 0,
        "column 2: the region, int32 in the first word");
  Check(r.U16(c0 + 48) == 3 && r.U32(c0 + 64) == 17, "column 3: the car");
  const uint32_t c1 = r.U32(row1 + 44);
  Check(c1 == c0 + 72 && r.U32(row1 + 8) == 2 && r.Name(row1 + 24) == "Me", "row 1");
  Check(r.U8(c1 + 48 + 8) == stats::kNull && r.U64(c1 + 48 + 16) == 0,
        "a stat the service didn't have: null");
  Check(buffer[size] == 0xCD, "nothing written past the results");
}

// XUserReadStats of given players: one on the board's top, one only in the
// user scores, one the service doesn't know.
void TestUserRows() {
  std::printf("players' rows\n");
  const stats::BoardDef& board = *stats::FindBoard(2);
  const std::vector<uint16_t> columns = {1, 2, 3};
  stats::Scores scores;
  scores[kLocal]["V2_C1"] = 80000;
  scores[kLocal]["V2_C3"] = 9;
  const stats::Row mine = stats::MakeRow(board, columns, 77, kLocal, nullptr, scores);
  Check(mine.rank == 0 && mine.rating == 3600000 - 80000 && mine.columns[0].value == 80000 &&
            mine.columns[1].type == stats::kNull && mine.columns[2].value == 9,
        "off the top: rank 0, the time from the user scores");
  const stats::Row unknown = stats::EmptyRow(columns, 0x0009000000000123ull, "");
  Check(unknown.rank == 0 && unknown.columns.size() == 3 &&
            unknown.columns[2].type == stats::kNull && unknown.columns[2].column == 3,
        "unknown to the service: the columns null");
  const stats::Row skill = stats::MakeRow(board, {63, 64}, 1, kLocal, nullptr, scores);
  Check(skill.columns[0].type == stats::kNull && skill.columns[1].type == stats::kNull,
        "columns the board doesn't keep: null");

  // Two views, as the size the game's buffer gets.
  stats::View a{2, 0, {mine, unknown}};
  stats::View b{0xFFFF0000, 0, {stats::EmptyRow({63, 64}, 77, "Me")}};
  std::vector<uint8_t> buffer(stats::ResultsSize({a, b}));
  stats::WriteResults(buffer.data(), 0x40000000, {a, b});
  const Reader r{buffer, 0x40000000};
  const uint32_t second = 0x40000000 + 8 + 16;
  const uint32_t rows = r.U32(second + 12);
  Check(r.U32(0x40000000) == 2 && r.U32(second) == 0xFFFF0000 &&
            rows == 0x40000000 + 8 + 32 + 2 * 48 + 2 * 72,
        "a second view's rows after the first's columns");
  Check(r.U32(rows + 40) == 2 && r.U32(rows + 44) == rows + 48 &&
            r.U32(rows + 44) + 48 == 0x40000000 + buffer.size(),
        "its columns last, the buffer filled exactly");
}

}  // namespace

int main() {
  TestBoards();
  TestIngest();
  TestPages();
  TestResults();
  TestUserRows();
  std::printf("%s (%d failed)\n", g_failures ? "FAILED" : "all passed", g_failures);
  return g_failures ? 1 : 0;
}
