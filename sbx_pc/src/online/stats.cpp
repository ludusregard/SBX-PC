// The game's Live stats: its reads (XUserReadStats, the stats enumerators and
// XEnumerate on them), its writes (XSessionWriteStats) and arbitration.
// Signed in to Live, the game reads its rankings when it opens a lobby
// (sub_82149B80 -> sub_82147E38), on the ranking screens, around a time
// attack and for ranked matches, and writes a race's or a time's stats.
//
// With a back-end that keeps stats (EOS) and online_stats on, the writes go
// to its stats and the reads are answered from its leaderboards
// (stats_boards.h has which stat and leaderboard each view uses), completing
// the caller's XOVERLAPPED later from the pump. Otherwise the reads get empty
// but well-formed results and the writes go nowhere: the system answered
// with success and wrote nothing (offline_answers.h), and the game, which
// never checks, would read a view through a null pointer at guest 0x8.

#include "online/stats.h"

#include "online/offline_answers.h"
#include "online/online.h"
#include "online/stats_boards.h"

#include "base/log.h"
#include "base/settings.h"
#include "game/files.h"
#include "game/part_catalog.h"
#include "game/threads.h"
#include "hooks/packages.h"
#include "hooks/unlock_cut_cars.h"
#include "launcher/car_addons.h"
#include "game/archive.h"
#include "system/system_ui.h"
#include "guest.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

SBX_SETTING_BOOL(online_stats, true, "Online", "General",
                 "Leaderboards and time records through EOS. Off: they come back empty.");

namespace {

using namespace sbx::online;
namespace boards = sbx::online::stats;

constexpr uint32_t kCarColumn = 0x1000000C;  // A time board's car (int32).

constexpr uint32_t kFirstHandle = 0xFE530000;  // ours: not a kernel handle
constexpr uint32_t kSpecSize = 136;            // XUSER_STATS_SPEC
constexpr uint32_t kSessionViewSize = 12;      // XSESSION_VIEW_PROPERTIES
constexpr uint32_t kPropertySize = 24;         // XUSER_PROPERTY
constexpr uint32_t kMaxSpecs = 64;
constexpr uint32_t kMaxColumns = 64;
constexpr uint32_t kMaxUsers = 64;
constexpr uint32_t kMaxRows = 1000;            // EOS's leaderboards hold the top 1000
constexpr uint32_t kIoPending = 997;
constexpr uint32_t kNoMoreFiles = 18;          // ERROR_NO_MORE_FILES

// Every stats read of the game keeps its results' buffer at this word and
// frees it from there (network.cpp, online_requests.cpp): a buffer no longer
// there has been freed, so a late answer isn't written into it.
constexpr uint32_t kGameResultsWord = 0x826B65A0;

uint8_t* Base() { return guest::memory_base; }
uint32_t Load32(uint32_t address) { return guest::LoadU32(Base(), address); }
void Store32(uint32_t address, uint32_t value) { guest::StoreU32(Base(), address, value); }

// A view asked for: its id and columns (XUSER_STATS_SPEC).
struct Spec {
  uint32_t view = 0;
  std::vector<uint16_t> columns;
};

std::vector<Spec> LoadSpecs(uint32_t specs, uint32_t count) {
  std::vector<Spec> loaded;
  for (uint32_t i = 0; specs && i < count && i < kMaxSpecs; ++i) {
    const uint32_t spec = specs + i * kSpecSize;
    Spec s;
    s.view = Load32(spec);
    const uint32_t columns = std::min(Load32(spec + 4), kMaxColumns);
    for (uint32_t c = 0; c < columns; ++c) s.columns.push_back(guest::LoadU16(Base(), spec + 8 + c * 2));
    loaded.push_back(std::move(s));
  }
  return loaded;
}

std::vector<uint32_t> ColumnCounts(const std::vector<Spec>& specs) {
  std::vector<uint32_t> counts;
  for (const Spec& s : specs) counts.push_back(uint32_t(s.columns.size()));
  return counts;
}

// The rows a read asks for: a board's page by rank or around a player, or
// the given players' rows.
struct ReadAsk {
  enum class Kind { kByRank, kAroundUser, kUsers };
  Kind kind = Kind::kByRank;
  uint32_t first_rank = 1;
  uint32_t rows = 0;
  uint64_t pivot = 0;
  std::vector<uint64_t> xuids;
};

struct StatsEnumerator {
  std::vector<Spec> specs;
  ReadAsk ask;
  bool served = false;    // sized for the service's rows
  bool returned = false;  // results handed out once, then "no more"
};

std::map<uint32_t, StatsEnumerator> g_enumerators;
uint32_t g_next_handle = kFirstHandle;

// --- Reads answered from the service ---

// A row's player: the XUID the game knows, the service's user id (empty:
// unknown to it) and the board's record of them, if any.
struct RowSource {
  uint64_t xuid = 0;
  std::string user;
  std::optional<boards::Entry> entry;
};

struct PendingRead {
  uint32_t results = 0;
  uint32_t room = 0;
  uint32_t overlapped = 0;
  uint32_t items = 0;  // the record's count: 1 for XEnumerate
  std::vector<Spec> specs;
  ReadAsk ask;
  std::vector<boards::View> views;
  std::vector<std::vector<RowSource>> sources;
  std::vector<bool> local_newer;  // the player's own best is newer than the board's
  size_t remaining = 0;
};

std::map<uint64_t, PendingRead> g_reads;
uint64_t g_next_read = 1;

// The service users the reads have met, by the XUIDs the game was given.
std::map<uint64_t, std::string> g_users;

// The player's best on each board this run (its score and the other stats
// written with it), from the writes and the reads.
struct LocalBest {
  int32_t score = 0;
  std::map<std::string, int32_t> stats;
};
std::map<uint32_t, LocalBest> g_best;

std::set<std::string> g_missing;  // leaderboards that couldn't be read (logged once)

// The back-end's stats, when it keeps them, online_stats is on and the
// player is logged in.
StatsService* Service() {
  if (!SBX_GET(online_stats)) return nullptr;
  StatsService* service = GetLink().Stats();
  return service && !service->LocalUser().empty() ? service : nullptr;
}

uint64_t XuidOf(const std::string& user, const std::string& local) {
  const uint64_t xuid = user == local ? LocalXuid() : boards::XuidForUser(user);
  g_users[xuid] = user;
  return xuid;
}

std::string UserOf(uint64_t xuid, const std::string& local) {
  if (xuid == LocalXuid()) return local;
  const auto it = g_users.find(xuid);
  return it != g_users.end() ? it->second : std::string();
}

// A read can wait for the service when the caller gave a record to complete
// and nothing to signal: the game polls the record (it never gives an event
// or a completion routine for these).
bool CanWait(uint32_t overlapped) {
  return overlapped && Load32(overlapped + 12) == 0 && Load32(overlapped + 16) == 0;
}

// The header written when the read starts, checked again before the answer.
uint32_t ViewsAddress(const PendingRead& read) {
  return read.specs.empty() ? 0 : read.results + boards::kResultsHeaderSize;
}

void Complete(uint64_t id) {
  auto node = g_reads.extract(id);
  if (node.empty()) return;
  PendingRead& read = node.mapped();
  if (Load32(read.overlapped) != kIoPending || Load32(read.results) != read.specs.size() ||
      Load32(read.results + 4) != ViewsAddress(read) || Load32(kGameResultsWord) != read.results) {
    SBX_LOG_DEBUG("online: stats: a read's answer dropped (the game moved on)");
    return;
  }
  if (boards::ResultsSize(read.views) > read.room) {
    SBX_LOG_DEBUG("online: stats: a read's rows don't fit its {} bytes; none given", read.room);
    for (boards::View& view : read.views) view.rows.clear();
  }
  boards::WriteResults(guest::Host(read.results), read.results, read.views);
  for (const boards::View& view : read.views) {
    SBX_LOG_DEBUG("online: stats: view {} read: {} row(s) of {}", view.view, view.rows.size(),
                  view.total);
  }
  Store32(read.overlapped + 24, 0);           // dwExtendedError
  Store32(read.overlapped + 4, read.items);   // InternalHigh
  std::atomic_thread_fence(std::memory_order_release);
  Store32(read.overlapped + 0, 0);            // InternalLow: done (the game polls it)
}

// A view without the service's answer: no rows, or the players' rows
// without stats.
boards::View EmptyView(const Spec& spec, const ReadAsk& ask) {
  boards::View view;
  view.view = spec.view;
  if (ask.kind == ReadAsk::Kind::kUsers) {
    for (const uint64_t xuid : ask.xuids) {
      view.rows.push_back(
          boards::EmptyRow(spec.columns, xuid, xuid == LocalXuid() ? LocalName() : std::string()));
    }
  }
  return view;
}

void FinishView(uint64_t id, size_t index, boards::View view) {
  const auto it = g_reads.find(id);
  if (it == g_reads.end()) return;
  it->second.views[index] = std::move(view);
  if (--it->second.remaining == 0) Complete(id);
}

void BuildView(uint64_t id, size_t index, boards::Scores scores) {
  const auto it = g_reads.find(id);
  if (it == g_reads.end()) return;
  PendingRead& read = it->second;
  const Spec& spec = read.specs[index];
  const boards::BoardDef& board = *boards::FindBoard(spec.view);
  StatsService* service = Service();
  const std::string local = service ? service->LocalUser() : std::string();
  const auto best = g_best.find(spec.view);
  if (!local.empty() && board.best_row_only && best != g_best.end()) {
    if (read.local_newer[index]) {
      for (const auto& [stat, value] : best->second.stats) scores[local][stat] = value;
    } else if (const auto mine = scores.find(local); mine != scores.end()) {
      best->second.stats = mine->second;  // the board's own best
    }
  }
  boards::View view = std::move(read.views[index]);
  for (const RowSource& source : read.sources[index]) {
    boards::Row row = source.user.empty()
                          ? boards::EmptyRow(spec.columns, source.xuid, std::string())
                          : boards::MakeRow(board, spec.columns, source.xuid, source.user,
                                            source.entry ? &*source.entry : nullptr, scores);
    if (row.name.empty() && source.xuid == LocalXuid()) row.name = LocalName().substr(0, 15);
    view.rows.push_back(std::move(row));
  }
  FinishView(id, index, std::move(view));
}

void OnRanks(uint64_t id, size_t index, bool ok, std::vector<boards::Entry> entries) {
  const auto it = g_reads.find(id);
  if (it == g_reads.end()) return;
  PendingRead& read = it->second;
  const Spec& spec = read.specs[index];
  const boards::BoardDef& board = *boards::FindBoard(spec.view);
  StatsService* service = Service();
  if (!service) {
    FinishView(id, index, EmptyView(spec, read.ask));
    return;
  }
  if (!ok && g_missing.insert(board.leaderboard).second) {
    SBX_LOG_DEBUG("online: stats: leaderboard {} can't be read (not defined on EOS?); "
                  "its reads come back empty",
                  board.leaderboard);
  }
  const std::string local = service->LocalUser();
  boards::SortRanks(entries);

  // On a board of best scores, the player's own best: the board's when it's
  // as good, else the one written this run (the board may not have it yet).
  if (ok && board.best_row_only) {
    const auto mine = std::find_if(entries.begin(), entries.end(),
                                   [&](const boards::Entry& e) { return e.user == local; });
    const auto best = g_best.find(spec.view);
    if (mine != entries.end() &&
        (best == g_best.end() || !board.Better(best->second.score, mine->score))) {
      g_best.insert_or_assign(spec.view, LocalBest{mine->score, {}});
    } else if (best != g_best.end()) {
      read.local_newer[index] = true;
      boards::MergeLocalBest(board, entries, local, LocalName(), best->second.score);
    }
  }

  std::vector<RowSource>& sources = read.sources[index];
  const auto add_entries = [&](const std::vector<boards::Entry>& page) {
    for (const boards::Entry& e : page) sources.push_back({XuidOf(e.user, local), e.user, e});
  };
  switch (read.ask.kind) {
    case ReadAsk::Kind::kByRank:
      add_entries(boards::PageByRank(entries, read.ask.first_rank, read.ask.rows));
      break;
    case ReadAsk::Kind::kAroundUser: {
      const std::string pivot = UserOf(read.ask.pivot, local);
      if (!pivot.empty()) add_entries(boards::PageAroundUser(entries, pivot, read.ask.rows));
      break;
    }
    case ReadAsk::Kind::kUsers:
      for (const uint64_t xuid : read.ask.xuids) {
        RowSource source{xuid, UserOf(xuid, local), std::nullopt};
        for (const boards::Entry& e : entries) {
          if (!source.user.empty() && e.user == source.user) source.entry = e;
        }
        sources.push_back(std::move(source));
      }
      break;
  }
  read.views[index].view = spec.view;
  read.views[index].total = uint32_t(entries.size());

  // The stats beyond the records: the other columns, and the ranked one of
  // a player not on the board's top.
  std::vector<StatsService::StatQuery> queries;
  const auto want = [&](const boards::StatDef& stat) {
    for (const auto& q : queries) {
      if (q.name == stat.name) return;
    }
    queries.push_back({stat.name, stat.aggregation});
  };
  std::vector<std::string> users;
  for (const RowSource& source : sources) {
    if (source.user.empty()) continue;
    if (std::find(users.begin(), users.end(), source.user) == users.end()) users.push_back(source.user);
    if (!source.entry) want(board.RankedStat());
  }
  for (const uint16_t column : spec.columns) {
    if (const boards::StatDef* stat = board.ForColumn(column); stat && stat != &board.RankedStat()) {
      want(*stat);
    }
  }
  if (!ok || users.empty() || queries.empty()) {
    BuildView(id, index, {});
    return;
  }
  service->QueryScores(users, queries, [id, index](bool scores_ok, boards::Scores scores) {
    BuildView(id, index, scores_ok ? std::move(scores) : boards::Scores{});
  });
}

void StartView(uint64_t id, size_t index) {
  const auto it = g_reads.find(id);
  if (it == g_reads.end()) return;
  const Spec& spec = it->second.specs[index];
  const boards::BoardDef* board = boards::FindBoard(spec.view);
  StatsService* service = Service();
  if (!board || !service) {
    if (!board) SBX_LOG_DEBUG("online: stats: view {:08X} isn't kept; answered empty", spec.view);
    FinishView(id, index, EmptyView(spec, it->second.ask));
    return;
  }
  service->QueryRanks(board->leaderboard, [id, index](bool ok, std::vector<boards::Entry> entries) {
    OnRanks(id, index, ok, std::move(entries));
  });
}

// Starts a read: its header written, its record pending (997) until each
// view's answer is in. A newer read on the same record or buffer replaces an
// older one.
uint32_t StartRead(PendingRead read) {
  for (auto it = g_reads.begin(); it != g_reads.end();) {
    const bool replaced =
        it->second.overlapped == read.overlapped || it->second.results == read.results;
    it = replaced ? g_reads.erase(it) : std::next(it);
  }
  Store32(read.results + 0, uint32_t(read.specs.size()));  // dwNumViews
  Store32(read.results + 4, ViewsAddress(read));           // pViews
  for (size_t i = 0; i < read.specs.size(); ++i) {
    const uint32_t view = read.results + boards::kResultsHeaderSize + uint32_t(i) * boards::kViewSize;
    Store32(view + 0, read.specs[i].view);
    Store32(view + 4, 0);
    Store32(view + 8, 0);
    Store32(view + 12, 0);
  }
  Store32(read.overlapped + 0, kIoPending);                   // InternalLow
  Store32(read.overlapped + 4, 0);                            // InternalHigh
  Store32(read.overlapped + 8, game::files::CurrentThreadHandle());
  Store32(read.overlapped + 24, 0);                           // dwExtendedError

  const uint64_t id = g_next_read++;
  const size_t count = read.specs.size();
  read.views.resize(count);
  read.sources.resize(count);
  read.local_newer.assign(count, false);
  read.remaining = count;
  g_reads.emplace(id, std::move(read));
  if (count == 0) Complete(id);
  for (size_t i = 0; i < count; ++i) StartView(id, i);
  return kIoPending;
}

// --- The empty answers (no service) ---

std::vector<boards::View> EmptyViews(const std::vector<Spec>& specs, const ReadAsk& ask) {
  std::vector<boards::View> views;
  for (const Spec& spec : specs) views.push_back(EmptyView(spec, ask));
  return views;
}

// Completes an XOVERLAPPED as the system would, setting its event if any.
void CompleteOverlapped(guest::Guest& g, uint32_t overlapped, uint32_t result, uint32_t items) {
  if (!overlapped) return;
  Store32(overlapped + 0, result);  // InternalLow
  Store32(overlapped + 4, items);   // InternalHigh
  Store32(overlapped + 24, 0);      // dwExtendedError
  const uint32_t event = Load32(overlapped + 12);
  if (event) {
    game::threads::SetEvent(g, event);
  }
}

// XUserCreateStatsEnumeratorByRank (rank start) / ByXuid (pivot XUID): the
// spec count and specs, where the results' size and the handle go.
uint32_t CreateStatsEnumerator(ReadAsk ask, uint32_t spec_count, uint32_t specs,
                               uint32_t size_out, uint32_t handle_out) {
  if (!size_out || !handle_out) {
    return 0x80070057;  // E_INVALIDARG
  }
  std::lock_guard hold(Lock());
  StatsEnumerator enumerator;
  enumerator.specs = LoadSpecs(specs, spec_count);
  ask.rows = std::min(ask.rows, kMaxRows);
  enumerator.ask = ask;
  enumerator.served = Service() != nullptr;
  // With the service, room for the rows asked for (as Live sizes it);
  // without, for the empty views alone.
  const uint32_t size = enumerator.served
                            ? boards::ResultsSize(ColumnCounts(enumerator.specs), ask.rows)
                            : boards::ResultsSize(EmptyViews(enumerator.specs, ask));
  const uint32_t handle = g_next_handle++;
  Store32(size_out, size);
  Store32(handle_out, handle);
  if (ask.kind == ReadAsk::Kind::kByRank) {
    SBX_LOG_DEBUG("online: stats: enumerator {:08X}: {} view(s), {} row(s) from rank {}", handle,
                  enumerator.specs.size(), ask.rows, ask.first_rank);
  } else {
    SBX_LOG_DEBUG("online: stats: enumerator {:08X}: {} view(s), {} row(s) around {:016X}",
                  handle, enumerator.specs.size(), ask.rows, ask.pivot);
  }
  Log("stats: leaderboard read ({} view(s){})", enumerator.specs.size(),
      enumerator.served ? "" : ", empty");
  g_enumerators.emplace(handle, std::move(enumerator));
  return 0;
}

}  // namespace

// The calls below: with online off, the system's answer alone
// (offline_answers.h).

// XUserCreateStatsEnumeratorByRank
uint32_t sbx::online::UserCreateStatsEnumeratorByRank(guest::Guest& g, uint32_t title,
                                                      uint32_t rank, uint32_t rows,
                                                      uint32_t spec_count, uint32_t specs,
                                                      uint32_t size_out, uint32_t handle_out) {
  if (!Enabled()) {
    return offline::CreateStatsEnumerator(title);
  }
  ReadAsk ask;
  ask.kind = ReadAsk::Kind::kByRank;
  ask.first_rank = std::max<uint32_t>(rank, 1);
  ask.rows = rows;
  return CreateStatsEnumerator(ask, spec_count, specs, size_out, handle_out);
}

extern "C" GUEST_FUNC(sub_82292BE8) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = sbx::online::UserCreateStatsEnumeratorByRank(
      g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, ctx.r9.u32);
}

// XUserCreateStatsEnumeratorByXuid
uint32_t sbx::online::UserCreateStatsEnumeratorByXuid(guest::Guest& g, uint32_t title,
                                                      uint64_t xuid, uint32_t rows,
                                                      uint32_t spec_count, uint32_t specs,
                                                      uint32_t size_out, uint32_t handle_out) {
  if (!Enabled()) {
    return offline::CreateStatsEnumerator(title);
  }
  ReadAsk ask;
  ask.kind = ReadAsk::Kind::kAroundUser;
  ask.pivot = xuid;
  ask.rows = rows;
  return CreateStatsEnumerator(ask, spec_count, specs, size_out, handle_out);
}

extern "C" GUEST_FUNC(sub_82292C48) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = sbx::online::UserCreateStatsEnumeratorByXuid(
      g, ctx.r3.u32, ctx.r4.u64, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, ctx.r9.u32);
}

// XEnumerate(handle, buffer, size, items*, overlapped): our stats handles
// only; the rest are the file layer's. The first call gives the read (one
// XUSER_STATS_READ_RESULTS), later ones "no more".
uint32_t sbx::online::Enumerate(guest::Guest& g, uint32_t handle, uint32_t buffer, uint32_t size,
                                uint32_t items_out, uint32_t overlapped) {
  if (!Enabled() || (handle & 0xFFFF0000) != kFirstHandle) {
    return game::files::Enumerate(g, handle, buffer, size, items_out, overlapped);
  }
  std::lock_guard hold(Lock());
  const auto it = g_enumerators.find(handle);

  if (it != g_enumerators.end() && !it->second.returned && buffer && it->second.served &&
      CanWait(overlapped) && Service() &&
      size >= boards::ResultsSize(ColumnCounts(it->second.specs), it->second.ask.rows)) {
    it->second.returned = true;
    if (items_out) Store32(items_out, 0);
    PendingRead read;
    read.results = buffer;
    read.room = size;
    read.overlapped = overlapped;
    read.items = 1;
    read.specs = it->second.specs;
    read.ask = it->second.ask;
    return StartRead(std::move(read));
  }

  uint32_t result = kNoMoreFiles;
  uint32_t items = 0;
  if (it != g_enumerators.end() && !it->second.returned && buffer) {
    const std::vector<boards::View> views = EmptyViews(it->second.specs, it->second.ask);
    if (size >= boards::ResultsSize(views)) {
      boards::WriteResults(guest::Host(buffer), buffer, views);
      it->second.returned = true;
      result = 0;
      items = 1;
    }
  }
  if (items_out) Store32(items_out, items);
  if (overlapped) {
    CompleteOverlapped(g, overlapped, result, items);
    return kIoPending;
  }
  return result;
}

extern "C" GUEST_FUNC(sub_82293778) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 =
      sbx::online::Enumerate(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
}

// XUserReadStats(title, XUID count, XUIDs, spec count, specs, size*,
// results, overlapped): the wrapper checks the size and completes the
// request; we write the results. Each player asked about gets a row even with
// no stats: sub_82147B08 reads row 0's first two columns as doubles and uses
// its own defaults when both are 0.
uint32_t sbx::online::UserReadStats(guest::Guest& g, uint32_t title, uint32_t user_count,
                                    uint32_t user_ids, uint32_t spec_count, uint32_t specs,
                                    uint32_t size_address, uint32_t results, uint32_t overlapped,
                                    uint32_t caller) {
  const auto* spec_records = guest::At<offline::StatsSpec>(specs);
  const auto* size = guest::At<guest::u32_be>(size_address);
  if (!Enabled()) {
    return offline::ReadStats(g, user_count, spec_count, spec_records,
                              guest::At<guest::u32_be>(size_address),
                              guest::At<offline::OverlappedRecord>(overlapped));
  }
  std::lock_guard hold(Lock());
  const uint32_t room = size ? uint32_t(*size) : 0;
  ReadAsk ask;
  ask.kind = ReadAsk::Kind::kUsers;
  for (uint32_t i = 0; user_ids && i < std::min(user_count, kMaxUsers); ++i) {
    ask.xuids.push_back(uint64_t(Load32(user_ids + i * 8)) << 32 | Load32(user_ids + i * 8 + 4));
  }
  const std::vector<Spec> loaded = LoadSpecs(specs, spec_count);

  // Callers: sub_82147B08 (a lobby's ranking), sub_8228FDE8 and
  // sub_82290148 (the time-record service: its state 6 reads, then state 9
  // waits on the results screen, sub_8221B5C0, for the flag at +232).
  if (results && specs && CanWait(overlapped) && Service()) {
    // The size check alone; the answer comes when the service's does.
    const uint32_t checked = offline::ReadStats(g, user_count, spec_count, spec_records,
                                                guest::At<guest::u32_be>(size_address), nullptr);
    if (checked != 0) return checked;
    SBX_LOG_DEBUG("online: stats: read ({} player(s), {} view(s), from {:08X})", ask.xuids.size(),
                  loaded.size(), caller);
    PendingRead read;
    read.results = results;
    read.room = room;
    read.overlapped = overlapped;
    read.specs = loaded;
    read.ask = std::move(ask);
    return StartRead(std::move(read));
  }

  const uint32_t result =
      offline::ReadStats(g, user_count, spec_count, spec_records,
                         guest::At<guest::u32_be>(size_address),
                         guest::At<offline::OverlappedRecord>(overlapped));
  if ((result != 0 && result != kIoPending) || !results || !specs) return result;
  const std::vector<boards::View> views = EmptyViews(loaded, ask);
  if (boards::ResultsSize(views) > room) return result;
  boards::WriteResults(guest::Host(results), results, views);
  Log("stats: read ({} player(s), {} view(s), no stats, from {:08X})", ask.xuids.size(),
      loaded.size(), caller);
  return result;
}

extern "C" GUEST_FUNC(sub_82292B00) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = sbx::online::UserReadStats(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                          ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32,
                                          uint32_t(ctx.lr));
}

// XSessionWriteStats(session, XUID, view count, views, overlapped): answered
// as the system did; with the service, the player's own views also go to
// its stats (a player client can't write another player's).
uint32_t sbx::online::SessionWriteStats(guest::Guest& g, uint32_t session, uint64_t user_id,
                                        uint32_t view_count, uint32_t views, uint32_t overlapped) {
  const uint32_t result =
      offline::WriteSessionStats(g, user_id, guest::At<offline::OverlappedRecord>(overlapped));
  if (!Enabled()) return result;
  std::lock_guard hold(Lock());
  StatsService* service = Service();
  if (!service || !views) return result;
  if (user_id != LocalXuid()) {
    SBX_LOG_DEBUG("online: stats: another player's stats ({:016X}) not written", user_id);
    return result;
  }
  for (uint32_t v = 0; v < std::min(view_count, kMaxSpecs); ++v) {
    const uint32_t view = views + v * kSessionViewSize;
    const uint32_t view_id = Load32(view);
    const boards::BoardDef* board = boards::FindBoard(view_id);
    if (!board) {
      SBX_LOG_DEBUG("online: stats: view {:08X} isn't kept; not written", view_id);
      continue;
    }
    std::vector<boards::Property> properties;
    const uint32_t count = std::min(Load32(view + 4), kMaxColumns);
    const uint32_t list = Load32(view + 8);
    for (uint32_t p = 0; list && p < count; ++p) {
      const uint32_t at = list + p * kPropertySize;
      const uint8_t type = guest::LoadU8(Base(), at + 8);
      boards::Property property;
      property.id = Load32(at);
      if (type == boards::kInt32) {
        property.value = int32_t(Load32(at + 16));
      } else if (type == boards::kInt64) {
        property.value = int64_t(uint64_t(Load32(at + 16)) << 32 | Load32(at + 20));
      } else {
        continue;
      }
      properties.push_back(property);
    }
    // Ranked only with stock gameplay (patches on, no gameplay mod) and, on a
    // time board, a stock car (a cut car only with unlock_cut_cars); else the
    // time stays on this PC (the game's own records) and a notice says why.
    int32_t car = 0;  // a board without a car column: the gameplay rule alone
    for (const boards::Property& p : properties) {
      if (p.id == kCarColumn) {
        car = int32_t(p.value);
      }
    }
    const launcher::cars::Ranked ranked =
        launcher::cars::RankedRun(car, hooks::CutCars_Unlocked(), packages::GameplayBaseline(),
                                  game::part_catalog::SelectedCarHasGameplayPart());
    if (game::CoursesFromOtherDisc()) {
      // The other disc's map (itc_map or the launcher's course pick).
      static constexpr const char* kOtherMap = "The courses are Import Tuner Challenge's map.";
      SBX_LOG_INFO("online: stats: view {} not written: {}", view_id, kOtherMap);
      sbx::system_ui::ShowNotice("Not ranked", kOtherMap);
      continue;
    }
    if (ranked != launcher::cars::Ranked::kYes) {
      SBX_LOG_INFO("online: stats: view {} not written (car {}): {}", view_id, car, launcher::cars::RankedReason(ranked));
      sbx::system_ui::ShowNotice("Not ranked", launcher::cars::RankedReason(ranked));
      continue;
    }
    const auto best = g_best.find(view_id);
    const std::vector<boards::Ingest> plan = boards::PlanIngest(
        *board, properties,
        best != g_best.end() ? std::optional<int32_t>(best->second.score) : std::nullopt);
    // A better (or first) score on a board that keeps the best row becomes
    // the player's best, with the stats written with it.
    for (const boards::Ingest& ingest : plan) {
      if (ingest.stat != board->RankedStat().name || !board->best_row_only) continue;
      if (best == g_best.end() || board->Better(ingest.amount, best->second.score)) {
        LocalBest mine{ingest.amount, {}};
        for (const boards::Ingest& other : plan) mine.stats[other.stat] = other.amount;
        g_best.insert_or_assign(view_id, std::move(mine));
      }
    }
    for (const boards::Ingest& ingest : plan) {
      SBX_LOG_DEBUG("online: stats: view {} {} += {}", view_id, ingest.stat, ingest.amount);
    }
    service->Ingest(plan);
  }
  return result;
}

// XStorageBuildServerPath(ByXuid)(user or XUID, facility, facility info,
// info size, item name, path, length*): the game asks per-title storage
// (facility 1) with the board id as the facility's info and no item name.
uint32_t sbx::online::StorageBuildServerPath(guest::Guest& g, uint64_t owner, uint32_t facility,
                                             uint32_t facility_info, uint32_t info_size,
                                             uint32_t item_name, uint32_t path,
                                             uint32_t length_address) {
  if (!Enabled()) return offline::BuildStoragePath();
  constexpr uint32_t kInsufficientBuffer = 122;
  if (!length_address) return offline::kInvalidParameter;
  const uint32_t board = facility_info && info_size >= 4 ? Load32(facility_info) : 0;
  char text[64];
  std::snprintf(text, sizeof(text), "sbx/%u/ghost/%u/%016llX", facility, board,
                static_cast<unsigned long long>(owner));
  const uint32_t length = uint32_t(std::strlen(text)) + 1;
  const uint32_t room = Load32(length_address);
  Store32(length_address, length);
  if (!path) return 0;
  if (room < length) return kInsufficientBuffer;
  for (uint32_t i = 0; i < length; ++i) guest::StoreU16(Base(), path + i * 2, uint8_t(text[i]));
  SBX_LOG_DEBUG("online: stats: ghost path {} (item {:08X})", text, item_name);
  return 0;
}

// XSessionArbitrationRegister(session, flags, nonce, size*, results*,
// overlapped): this PC as the only registrant.
uint32_t sbx::online::SessionArbitrationRegister(guest::Guest& g, uint32_t session, uint32_t flags,
                                                 uint64_t nonce, uint32_t size_address,
                                                 uint32_t results, uint32_t overlapped) {
  uint8_t* base = g.base;
  const uint32_t result =
      offline::RegisterArbitration(g, guest::At<guest::u32_be>(size_address), results,
                                   guest::At<offline::OverlappedRecord>(overlapped));
  if (!Enabled()) return result;
  if ((result != 0 && result != 997) || !results || !size_address ||
      guest::LoadU32(base, size_address) < 40) {
    return result;
  }
  std::lock_guard hold(Lock());
  const uint32_t registrant = results + 8;   // XSESSION_REGISTRANT
  const uint32_t users = registrant + 24;    // its XUID array
  const uint64_t xuid = LocalXuid();
  guest::StoreU32(base, results + 0, 1);           // wNumRegistrants
  guest::StoreU32(base, results + 4, registrant);  // rgRegistrants
  guest::StoreU32(base, registrant + 0, 0xFA000000);                 // qwMachineID
  guest::StoreU32(base, registrant + 4, GetLink().LocalAddress());
  guest::StoreU32(base, registrant + 8, 1);       // bTrustworthiness
  guest::StoreU32(base, registrant + 12, 1);      // bNumUsers
  guest::StoreU32(base, registrant + 16, users);  // rgUsers
  guest::StoreU32(base, registrant + 20, 0);
  guest::StoreU32(base, users + 0, uint32_t(xuid >> 32));
  guest::StoreU32(base, users + 4, uint32_t(xuid));
  Log("arbitration: registered this PC");
  return result;
}

extern "C" GUEST_FUNC(sub_8255C208) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = sbx::online::SessionArbitrationRegister(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u64,
                                                       ctx.r6.u32, ctx.r7.u32, ctx.r8.u32);
}
