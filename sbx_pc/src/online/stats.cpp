// The game's Live stats reads and arbitration, answered with empty but
// well-formed results. Signed in to Live, the game asks for its time-attack
// rankings when it opens a lobby (sub_82149B80 -> sub_82147E38), on the
// ranking screens and for ranked matches. The system answers with success and
// writes nothing (offline_answers.h); the game never checks, sizes a buffer
// from stack garbage, and reads a view through a null pointer at guest 0x8.
//
// TODO: real leaderboards over EOS stats.

#include "online/offline_answers.h"
#include "online/online.h"

#include "guest.h"
#include "hooks/guest_call.h"
#include "hooks/native_calls.h"

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace sbx::online;

constexpr uint32_t kFirstHandle = 0xFE530000;  // ours: not a kernel handle
constexpr uint32_t kSpecSize = 136;            // XUSER_STATS_SPEC
constexpr uint32_t kViewSize = 16;             // XUSER_STATS_VIEW
constexpr uint32_t kResultsHeader = 8;         // XUSER_STATS_READ_RESULTS
constexpr uint32_t kMaxSpecs = 64;
constexpr uint32_t kRowSize = 48;      // XUSER_STATS_ROW (sub_82147B08 steps rows by 48)
constexpr uint32_t kColumnSize = 24;   // XUSER_STATS_COLUMN: id, then XUSER_DATA at +8
constexpr uint8_t kDataNull = 0xFF;    // XUSER_DATA_TYPE_NULL

struct StatsEnumerator {
  std::vector<uint32_t> views;  // the view ID of each spec
  bool returned = false;        // results handed out once, then "no more"
};

std::map<uint32_t, StatsEnumerator> g_enumerators;
uint32_t g_next_handle = kFirstHandle;

std::vector<uint32_t> LoadViewIds(uint8_t* base, uint32_t specs, uint32_t count) {
  std::vector<uint32_t> views;
  for (uint32_t i = 0; specs && i < count && i < kMaxSpecs; ++i) {
    views.push_back(guest::LoadU32(base, specs + i * kSpecSize));
  }
  return views;
}

uint32_t ResultsSize(size_t views) { return kResultsHeader + uint32_t(views) * kViewSize; }

// XUSER_STATS_READ_RESULTS { views, pViews } and its views, no rows.
void StoreEmptyResults(uint8_t* base, uint32_t results, const std::vector<uint32_t>& views) {
  guest::StoreU32(base, results, uint32_t(views.size()));
  guest::StoreU32(base, results + 4, views.empty() ? 0 : results + kResultsHeader);
  for (size_t i = 0; i < views.size(); ++i) {
    const uint32_t view = results + kResultsHeader + uint32_t(i) * kViewSize;
    guest::StoreU32(base, view + 0, views[i]);  // dwViewId
    guest::StoreU32(base, view + 4, 0);         // dwTotalViewRows
    guest::StoreU32(base, view + 8, 0);         // dwNumRows
    guest::StoreU32(base, view + 12, 0);        // pRows
  }
}

// Completes an XOVERLAPPED as the system would, setting its event if any.
void CompleteOverlapped(PPCContext& ctx, uint8_t* base, uint32_t overlapped, uint32_t result,
                        uint32_t items, uint32_t return_address) {
  if (!overlapped) return;
  guest::StoreU32(base, overlapped + 0, result);  // InternalLow
  guest::StoreU32(base, overlapped + 4, items);   // InternalHigh
  guest::StoreU32(base, overlapped + 24, 0);      // dwExtendedError
  const uint32_t event = guest::LoadU32(base, overlapped + 12);
  if (event) {
    guest_call::InFrame(ctx, base, 112, return_address, [&](uint32_t) {
      ctx.r3.u64 = event;
      sub_8259F898(ctx, base);  // SetEvent
    });
  }
}

// XUserCreateStatsEnumeratorByRank (rank start) / ByXuid (pivot XUID):
// (title, rank or XUID, rows, spec count, specs, size*, handle*).
void CreateStatsEnumerator(PPCContext& ctx, uint8_t* base) {
  const uint32_t size_out = ctx.r8.u32;
  const uint32_t handle_out = ctx.r9.u32;
  if (!size_out || !handle_out) {
    ctx.r3.u64 = 0x80070057;  // E_INVALIDARG
    return;
  }
  std::lock_guard hold(Lock());
  StatsEnumerator enumerator;
  enumerator.views = LoadViewIds(base, ctx.r7.u32, ctx.r6.u32);
  const uint32_t handle = g_next_handle++;
  guest::StoreU32(base, size_out, ResultsSize(enumerator.views.size()));
  guest::StoreU32(base, handle_out, handle);
  Log("stats: leaderboard read ({} view(s), empty)", enumerator.views.size());
  g_enumerators.emplace(handle, std::move(enumerator));
  ctx.r3.u64 = 0;
}

}  // namespace

// With online off, the system's answer alone.
#define SBX_ONLINE_OFF_ANSWER(answer) \
  if (!Enabled()) {                   \
    offline::answer(ctx, base);       \
    return;                           \
  }

// XUserCreateStatsEnumeratorByRank
extern "C" REX_FUNC(sub_82292BE8) {
  REX_FUNC_PROLOGUE();
  SBX_ONLINE_OFF_ANSWER(AnswerCreateStatsEnumerator);
  CreateStatsEnumerator(ctx, base);
}

// XUserCreateStatsEnumeratorByXuid
extern "C" REX_FUNC(sub_82292C48) {
  REX_FUNC_PROLOGUE();
  SBX_ONLINE_OFF_ANSWER(AnswerCreateStatsEnumeratorByXuid);
  CreateStatsEnumerator(ctx, base);
}

// XEnumerate(handle, buffer, size, items*, overlapped): our stats handles only.
extern "C" REX_FUNC(sub_82293778) {
  REX_FUNC_PROLOGUE();
  if (!Enabled() || (ctx.r3.u32 & 0xFFFF0000) != kFirstHandle) {
    hooks::NativeFiles_Enumerate(ctx, base);
    return;
  }
  std::lock_guard hold(Lock());
  const auto it = g_enumerators.find(ctx.r3.u32);
  const uint32_t buffer = ctx.r4.u32;
  const uint32_t size = ctx.r5.u32;
  const uint32_t items_out = ctx.r6.u32;
  const uint32_t overlapped = ctx.r7.u32;
  constexpr uint32_t kNoMoreFiles = 18;  // ERROR_NO_MORE_FILES
  constexpr uint32_t kIoPending = 997;

  uint32_t result = kNoMoreFiles;
  uint32_t items = 0;
  if (it != g_enumerators.end() && !it->second.returned && buffer &&
      size >= ResultsSize(it->second.views.size())) {
    StoreEmptyResults(base, buffer, it->second.views);
    it->second.returned = true;
    result = 0;
    items = 1;
  }
  if (items_out) guest::StoreU32(base, items_out, items);
  if (overlapped) {
    CompleteOverlapped(ctx, base, overlapped, result, items, 0x82293790);
    ctx.r3.u64 = kIoPending;
  } else {
    ctx.r3.u64 = result;
  }
}

// XUserReadStats(title, XUID count, XUIDs, spec count, specs, size*,
// results*, overlapped): the wrapper checks the size and completes the
// request; we write the results. Each player asked about gets a row even with
// no stats: sub_82147B08 reads row 0's first two columns as doubles and uses
// its own defaults when both are 0.
extern "C" REX_FUNC(sub_82292B00) {
  REX_FUNC_PROLOGUE();
  SBX_ONLINE_OFF_ANSWER(AnswerReadStats);
  const uint32_t xuid_count = std::min<uint32_t>(ctx.r4.u32, 64);
  const uint32_t xuids = ctx.r5.u32;
  const uint32_t spec_count = std::min<uint32_t>(ctx.r6.u32, kMaxSpecs);
  const uint32_t specs = ctx.r7.u32;
  const uint32_t size_address = ctx.r8.u32;
  const uint32_t results = ctx.r9.u32;
  const uint32_t room = size_address ? guest::LoadU32(base, size_address) : 0;
  const uint32_t caller = uint32_t(ctx.lr);
  offline::AnswerReadStats(ctx, base);
  const uint32_t result = ctx.r3.u32;
  if ((result != 0 && result != 997) || !results || !specs) return;

  // Rows after the views, each row's columns after all the rows.
  uint32_t needed = ResultsSize(spec_count);
  for (uint32_t v = 0; v < spec_count; ++v) {
    const uint32_t columns = std::min<uint32_t>(guest::LoadU32(base, specs + v * kSpecSize + 4), 64);
    needed += xuid_count * (kRowSize + columns * kColumnSize);
  }
  if (needed > room) return;
  for (uint32_t b = 0; b + 4 <= needed; b += 4) guest::StoreU32(base, results + b, 0);

  std::lock_guard hold(Lock());
  const uint64_t local_xuid = LocalXuid();
  guest::StoreU32(base, results + 0, spec_count);
  guest::StoreU32(base, results + 4, spec_count ? results + kResultsHeader : 0);
  uint32_t next = results + ResultsSize(spec_count);
  for (uint32_t v = 0; v < spec_count; ++v) {
    const uint32_t spec = specs + v * kSpecSize;
    const uint32_t columns = std::min<uint32_t>(guest::LoadU32(base, spec + 4), 64);
    const uint32_t view = results + kResultsHeader + v * kViewSize;
    const uint32_t rows = next;
    next += xuid_count * kRowSize;
    guest::StoreU32(base, view + 0, guest::LoadU32(base, spec));  // dwViewId
    guest::StoreU32(base, view + 4, 0);                           // dwTotalViewRows
    guest::StoreU32(base, view + 8, xuid_count);                  // dwNumRows
    guest::StoreU32(base, view + 12, xuid_count ? rows : 0);      // pRows
    for (uint32_t r = 0; r < xuid_count; ++r) {
      const uint32_t row = rows + r * kRowSize;
      const uint32_t high = xuids ? guest::LoadU32(base, xuids + r * 8) : 0;
      const uint32_t low = xuids ? guest::LoadU32(base, xuids + r * 8 + 4) : 0;
      guest::StoreU32(base, row + 0, high);  // xuid
      guest::StoreU32(base, row + 4, low);
      // dwRank (+8) and i64Rating (+16) stay 0.
      if ((uint64_t(high) << 32 | low) == local_xuid) {
        const std::string& name = LocalName();
        for (size_t i = 0; i < name.size() && i < 15; ++i) {
          guest::StoreU8(base, row + 24 + uint32_t(i), uint8_t(name[i]));  // szGamertag
        }
      }
      guest::StoreU32(base, row + 40, columns);                  // dwNumColumns
      guest::StoreU32(base, row + 44, columns ? next : 0);       // pColumns
      for (uint32_t c = 0; c < columns; ++c) {
        const uint32_t column = next + c * kColumnSize;
        guest::StoreU16(base, column + 0, guest::LoadU16(base, spec + 8 + c * 2));  // wColumnId
        guest::StoreU8(base, column + 8, kDataNull);  // XUSER_DATA: no value
      }
      next += columns * kColumnSize;
    }
  }
  // Callers: sub_82147B08 (a lobby's ranking), sub_8228FDE8 and
  // sub_82290148 (the time-record service: its state 6 reads, then state 9
  // waits on the results screen, sub_8221B5C0, for the flag at +232).
  Log("stats: read ({} player(s), {} view(s), no stats yet, from {:08X})", xuid_count,
      spec_count, caller);
}

// XSessionArbitrationRegister(session, flags, nonce, size*, results*,
// overlapped): this PC as the only registrant.
extern "C" REX_FUNC(sub_8255C208) {
  REX_FUNC_PROLOGUE();
  SBX_ONLINE_OFF_ANSWER(AnswerRegisterArbitration);
  const uint32_t size_address = ctx.r6.u32;
  const uint32_t results = ctx.r7.u32;
  offline::AnswerRegisterArbitration(ctx, base);
  const uint32_t result = ctx.r3.u32;
  if ((result != 0 && result != 997) || !results || !size_address ||
      guest::LoadU32(base, size_address) < 40) {
    return;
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
}
