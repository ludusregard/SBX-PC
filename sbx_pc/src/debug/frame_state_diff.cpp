#include "debug/frame_state_diff.h"

#include "base/settings.h"
#include "game/app.h"
#include "game/cameras.h"
#include "game/course_scenery.h"
#include "game/guest_types.h"
#include "game/post_effect_objects.h"
#include "game/scene.h"
#include "game/screen_objects.h"
#include "guest.h"
#include "subtick/game_messages.h"
#include "base/log.h"


#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fstream>
#include <sstream>
#endif

SBX_SETTING_BOOL(find_per_frame_state, false, "Logging", "Debugging",
                 "Finds game state advanced by render-only passes, and the code doing it.");
SBX_SETTING_INT(find_per_frame_state_interval_ms, 2000, "Logging", "Debugging",
                "Sampling interval for find_per_frame_state; 0 samples every pass.");
SBX_SETTING_STRING(watch_addresses, "", "Logging", "Debugging",
                   "Guest addresses (hex, comma-separated) to watch from the start.");
SBX_SETTING_BOOL(find_any_steps, false, "Logging", "Debugging",
                 "Look for any steady step, not only timer steps.");
SBX_SETTING_BOOL(find_countdowns, false, "Logging", "Debugging", "Look for values counting down.");

namespace debug {

namespace {

// 0x9xxxxxxx mirrors the image at 0x8xxxxxxx, so only addresses below
// 0x90000000 are scanned.
constexpr uint64_t kGuestScanEnd = 0x90000000;
// Small values, likely timers, are watched first, then by address.
constexpr size_t kMaxWatched = 2000;
constexpr uint32_t kSmallValue = 1000;

struct Range {
  uint32_t start;
  uint32_t size;
};

// The guest's committed, writable memory.
std::vector<Range> ReadableGuestRanges(uint8_t* base) {
  std::vector<Range> ranges;
  uint64_t guest_start = reinterpret_cast<uint64_t>(base);
  uint64_t guest_end = guest_start + kGuestScanEnd;
  auto add = [&](uint64_t start, uint64_t end) {
    start = std::max(start, guest_start);
    end = std::min(end, guest_end);
    if (end <= start) {
      return;
    }
    uint32_t s = uint32_t(start - guest_start);
    uint32_t n = uint32_t(end - start);
    if (!ranges.empty() && uint64_t(ranges.back().start) + ranges.back().size == s) {
      ranges.back().size += n;
    } else {
      ranges.push_back({s, n});
    }
  };
#ifdef _WIN32
  constexpr DWORD kWritable =
      PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
  uint64_t address = guest_start;
  while (address < guest_end) {
    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(reinterpret_cast<void*>(address), &info, sizeof(info)) == 0) {
      break;
    }
    uint64_t region_start = reinterpret_cast<uint64_t>(info.BaseAddress);
    uint64_t region_end = region_start + info.RegionSize;
    if (info.State == MEM_COMMIT && (info.Protect & kWritable) &&
        !(info.Protect & (PAGE_GUARD | PAGE_NOACCESS))) {
      add(region_start, region_end);
    }
    if (region_end <= address) {
      break;
    }
    address = region_end;
  }
#else
  std::ifstream maps("/proc/self/maps");
  std::string line;
  while (std::getline(maps, line)) {
    std::istringstream fields(line);
    std::string span, perms;
    fields >> span >> perms;
    if (perms.size() < 2 || perms[0] != 'r' || perms[1] != 'w') {
      continue;
    }
    uint64_t start = std::stoull(span.substr(0, span.find('-')), nullptr, 16);
    uint64_t end = std::stoull(span.substr(span.find('-') + 1), nullptr, 16);
    add(start, end);
  }
#endif
  return ranges;
}

float AsFloat(uint32_t bits) {
  float f;
  std::memcpy(&f, &bits, 4);
  return f;
}

// A float in 0..10 going down by a small step, or a small integer down by one.
const char* CountdownStep(uint32_t before, uint32_t after) {
  float a = AsFloat(before), b = AsFloat(after);
  if (std::isfinite(a) && std::isfinite(b) && a > 0 && a <= 10 && b < a && a - b < 0.5f &&
      a - b > 1e-4f) {
    return "float";
  }
  if (int64_t(before) - int64_t(after) == 1 && before <= 300) {
    return "int";
  }
  return nullptr;
}

// A float by less than 1, or a small integer by up to 4. Sets `step`.
const char* AnyStep(uint32_t before, uint32_t after, double& step) {
  float a = AsFloat(before), b = AsFloat(after);
  auto plain = [](float f) { return f == 0 || (std::abs(f) >= 1e-6f && std::abs(f) < 1e5f); };
  if (plain(a) && plain(b) && a != b && std::abs(b - a) < 1) {
    step = double(b) - double(a);
    return "float";
  }
  int64_t di = int64_t(after) - int64_t(before);
  if (di != 0 && di >= -4 && di <= 4 && before < 100000 && after < 100000) {
    step = double(di);
    return "int";
  }
  return nullptr;
}

// A frame timer: a float by +-1/30 or +-1/60 s, or a small integer by +-1.
const char* TimerStep(uint32_t before, uint32_t after) {
  if (SBX_GET(find_countdowns)) {
    return CountdownStep(before, after);
  }
  float a = AsFloat(before), b = AsFloat(after);
  if (std::isfinite(a) && std::isfinite(b) && a != b) {
    float d = std::abs(b - a);
    if (std::abs(d - 1.0f / 30) < 1e-5f || std::abs(d - 1.0f / 60) < 1e-5f) {
      return "float";
    }
  }
  int64_t di = int64_t(after) - int64_t(before);
  if ((di == 1 || di == -1) && before < 100000 && after < 100000) {
    return "int";
  }
  return nullptr;
}

class FrameStateDiff {
 public:
  void OnPassStart(uint8_t* base, bool render_only, bool in_race) {
    if (!SBX_GET(find_per_frame_state)) {
      return;
    }
    if (snapshot_taken_) {
      Compare(base);
      snapshot_taken_ = false;
    }
    LogForcedValues(base);
    render_only_ = render_only;
    before_.clear();
    auto now = std::chrono::steady_clock::now();
    bool sample = render_only &&
                  now - last_snapshot_ >=
                      std::chrono::milliseconds(SBX_GET(find_per_frame_state_interval_ms));
    if (sample) {
      last_snapshot_ = now;
      ranges_ = ReadableGuestRanges(base);
      snapshot_.clear();
      for (const Range& r : ranges_) {
        snapshot_.insert(snapshot_.end(), base + r.start, base + r.start + r.size);
      }
      snapshot_taken_ = true;
    }
    LogChanges(false);
  }

  void Before(uint8_t* base) {
    if (!SBX_GET(find_per_frame_state) || !render_only_) {
      return;
    }
    AddForcedWatches();
    if (watched_.empty()) {
      return;
    }
    std::vector<uint32_t> values(watched_.size());
    for (size_t i = 0; i < watched_.size(); i++) {
      values[i] = guest::LoadU32(base, watched_[i]);
    }
    before_.push_back(std::move(values));
  }

  void After(uint8_t* base, const char* kind, uint32_t id) {
    if (!SBX_GET(find_per_frame_state) || !render_only_ || before_.empty()) {
      return;
    }
    std::vector<uint32_t> values = std::move(before_.back());
    before_.pop_back();
    for (size_t i = 0; i < values.size(); i++) {
      uint32_t now = guest::LoadU32(base, watched_[i]);
      if (now != values[i]) {
        changes_[{std::string(kind), id, watched_[i]}]++;
        if (forced_.count(watched_[i]) && logged_values_ < kMaxLoggedValues) {
          logged_values_++;
          SBX_LOG_INFO("per-frame state: pass {} {} {:08X} wrote {:08X}: {} -> {}",
                       subtick::GameMessages_PassNumber(), kind, id, watched_[i], values[i], now);
        }
      }
    }
  }

 private:
  void Compare(uint8_t* base) {
    // Compared as stored (big-endian), converted only for the timer test.
    size_t offset = 0;
    int found = 0;
    std::string sample;
    std::vector<uint32_t> stepped_now;
    for (const Range& r : ranges_) {
      const uint8_t* now = base + r.start;
      const uint8_t* then = snapshot_.data() + offset;
      for (uint32_t i = 0; i + 4 <= r.size; i += 4) {
        if (std::memcmp(now + i, then + i, 4) == 0) {
          continue;
        }
        uint32_t address = r.start + i;
        uint32_t stored;
        std::memcpy(&stored, then + i, 4);
        uint32_t before = __builtin_bswap32(stored);
        uint32_t after = guest::LoadU32(base, address);
        const char* step;
        if (SBX_GET(find_any_steps)) {
          // Only a step equal to an earlier sample's: a steady rate, not a
          // buffer being rewritten.
          double change = 0;
          step = AnyStep(before, after, change);
          if (!step) {
            continue;
          }
          auto last = last_step_.find(address);
          bool steady = last != last_step_.end() &&
                        std::abs(last->second - change) <= 0.01 * std::abs(change);
          last_step_[address] = change;
          if (!steady) {
            continue;
          }
        } else {
          step = TimerStep(before, after);
          if (!step) {
            continue;
          }
        }
        found++;
        if (sample.size() < 3000) {
          sample += std::string(step) == "float"
                        ? std::format(" {:08X}:{}->{}", address, AsFloat(before), AsFloat(after))
                        : std::format(" {:08X}:{}->{}", address, before, after);
        }
        stepped_now.push_back(address);
      }
      offset += r.size;
    }
    SBX_LOG_INFO("per-frame state: pass {}: {} words stepped like timers over a render-only "
                 "pass:{}",
                 subtick::GameMessages_PassNumber(), found, sample);
    // Watch words that stepped in more than one sample, not one-off changes.
    for (uint32_t address : stepped_now) {
      hits_[address]++;
    }
    watched_.clear();
    forced_added_ = false;
    for (int pick = 0; pick < 2; pick++) {
      for (const auto& [address, hits] : hits_) {
        bool small = guest::LoadU32(base, address) < kSmallValue;
        if (hits >= 2 && small == (pick == 0) && watched_.size() < kMaxWatched) {
          watched_.push_back(address);
        }
      }
    }
    if (hits_.size() > 200000) {
      hits_.clear();
    }
    if (last_step_.size() > 2000000) {
      last_step_.clear();
    }
  }

  // Logs --watch_addresses changes once a pass with the pass type, so a word
  // stepped outside every wrapped handler still shows.
  void LogForcedValues(uint8_t* base) {
    AddForcedWatches();
    for (uint32_t address : forced_) {
      uint32_t value = guest::LoadU32(base, address);
      auto last = forced_last_.find(address);
      if (last != forced_last_.end() && last->second != value) {
        SBX_LOG_INFO("per-frame state: pass {} ({}): {:08X} {} -> {} (float {} -> {})",
                     subtick::GameMessages_PassNumber(), render_only_ ? "render-only" : "logic",
                     address, last->second, value, AsFloat(last->second), AsFloat(value));
      }
      forced_last_[address] = value;
    }
  }

  // Every 2 s (or now): the code that changed watched words since the last log.
  void LogChanges(bool now_please) {
    auto now = std::chrono::steady_clock::now();
    if ((!now_please && now - last_log_ < std::chrono::seconds(2)) || changes_.empty()) {
      return;
    }
    last_log_ = now;
    logged_values_ = 0;
    for (const auto& [key, n] : changes_) {
      SBX_LOG_INFO("per-frame state: {} {:08X} changed {:08X} ({} times)", std::get<0>(key),
                   std::get<1>(key), std::get<2>(key), n);
    }
    changes_.clear();
  }

  void AddForcedWatches() {
    if (forced_added_) {
      return;
    }
    forced_added_ = true;
    if (!forced_parsed_) {
      forced_parsed_ = true;
      std::string list = SBX_GET(watch_addresses);
      size_t start = 0;
      while (start < list.size()) {
        size_t end = list.find(',', start);
        std::string item =
            list.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (!item.empty()) {
          forced_.insert(uint32_t(std::stoul(item, nullptr, 16)));
        }
        if (end == std::string::npos) {
          break;
        }
        start = end + 1;
      }
    }
    for (uint32_t address : forced_) {
      if (std::find(watched_.begin(), watched_.end(), address) == watched_.end()) {
        watched_.insert(watched_.begin(), address);
      }
    }
  }

  // Logged --watch_addresses changes per 2 s, at most.
  static constexpr int kMaxLoggedValues = 200;
  int logged_values_ = 0;
  std::set<uint32_t> forced_;
  std::map<uint32_t, uint32_t> forced_last_;  // each forced word at the last pass start
  bool forced_added_ = false;
  bool forced_parsed_ = false;
  bool render_only_ = false;
  bool snapshot_taken_ = false;
  std::vector<Range> ranges_;
  std::vector<uint8_t> snapshot_;
  std::chrono::steady_clock::time_point last_snapshot_{}, last_log_{};
  std::vector<uint32_t> watched_;
  std::map<uint32_t, int> hits_;                    // sampled passes each word stepped in
  std::unordered_map<uint32_t, double> last_step_;  // --find_any_steps
  std::vector<std::vector<uint32_t>> before_;       // nested: messages within handlers
  std::map<std::tuple<std::string, uint32_t, uint32_t>, int> changes_;
};

FrameStateDiff& Get() {
  static FrameStateDiff diff;
  return diff;
}

}  // namespace

void FrameStateDiff_OnPassStart(uint8_t* base, bool render_only, bool in_race) {
  Get().OnPassStart(base, render_only, in_race);
}

void FrameStateDiff_Before(uint8_t* base) {
  Get().Before(base);
}

void FrameStateDiff_After(uint8_t* base, const char* kind, uint32_t id) {
  Get().After(base, kind, id);
}

}  // namespace debug

// TickHandler::Invoke (sub_8209A1C0): r3 = the app, r4 = the handler (vtable
// slot 1 is its tick; the target at +8).
extern "C" GUEST_FUNC(sub_8209A1C0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  const uint32_t loop = ctx.r3.u32;
  const uint32_t handler = ctx.r4.u32;
  if (!SBX_GET(find_per_frame_state)) {
    game::app::TickHandlerInvoke(g, loop, handler);
    return;
  }
  uint32_t target = guest::LoadU32(base, handler + 8);
  debug::FrameStateDiff_Before(base);
  game::app::TickHandlerInvoke(g, loop, handler);
  debug::FrameStateDiff_After(base, "tick handler", target);
}

namespace {

// A draw step part's native code, compared around when the setting is on (as
// the adapters above).
template <typename Run>
void WatchDrawStepPart(uint8_t* base, uint32_t address, Run run) {
  if (!SBX_GET(find_per_frame_state)) {
    run();
    return;
  }
  debug::FrameStateDiff_Before(base);
  run();
  debug::FrameStateDiff_After(base, "draw step part", address);
}

}  // namespace

// Race::DrawStep's parts, wrapped to name which one advances watched state;
// native callers come here as the adapters do. CameraPasses::EnableForView
// (sub_820AA160) and ::RecordBegins (sub_8209F998), CarScene::Update
// (sub_820C93A8).
void debug::FrameStateDiff_EnableCameraPassesForView(guest::Guest& g) {
  WatchDrawStepPart(g.base, 0x820AA160, [] { game::CameraPassesEnableForView(); });
}

void debug::FrameStateDiff_RecordCameraPassBegins(guest::Guest& g) {
  WatchDrawStepPart(g.base, 0x8209F998, [&] { game::CameraPassesRecordBegins(g); });
}

void debug::FrameStateDiff_UpdateCarScene(guest::Guest& g) {
  WatchDrawStepPart(g.base, 0x820C93A8, [&] { game::CarSceneUpdate(g); });
}

extern "C" GUEST_FUNC(sub_820AA160) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  debug::FrameStateDiff_EnableCameraPassesForView(g);
}

extern "C" GUEST_FUNC(sub_8209F998) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  debug::FrameStateDiff_RecordCameraPassBegins(g);
}

extern "C" GUEST_FUNC(sub_820C93A8) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  debug::FrameStateDiff_UpdateCarScene(g);
}

// CarScene::DrawObjects (draws the cars): `view` 0, or the mirror's. Returns
// what the original leaves in r3.
uint32_t debug::FrameStateDiff_DrawCarScene(guest::Guest& g, uint32_t scene, uint32_t view) {
  uint32_t result = 0;
  WatchDrawStepPart(g.base, 0x820C5BA0, [&] {
    result = game::CarSceneDrawObjects(g, guest::At<game::CarScene>(scene),
                                       guest::At<game::Matrix>(view));
  });
  return result;
}

extern "C" GUEST_FUNC(sub_820C5BA0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = debug::FrameStateDiff_DrawCarScene(g, ctx.r3.u32, ctx.r4.u32);
}

// PostEffects::Record
void debug::FrameStateDiff_RecordPostEffects(guest::Guest& g) {
  WatchDrawStepPart(g.base, 0x82132438, [&] { game::PostEffectsRecord(g); });
}

extern "C" GUEST_FUNC(sub_82132438) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  debug::FrameStateDiff_RecordPostEffects(g);
}

void debug::RecordScreenObject(guest::Guest& g, uint32_t object) {
  WatchDrawStepPart(g.base, 0x8212F5D8,
                    [&] { game::ScreenObjectRecord(g, guest::At<game::ScreenObject>(object)); });
}

uint32_t debug::GetPostEffect(guest::Guest& g, uint32_t number) {
  uint32_t effect = 0;
  WatchDrawStepPart(g.base, 0x821325C0, [&] { effect = game::PostEffectsGet(number); });
  return effect;
}

extern "C" GUEST_FUNC(sub_8212F5D8) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  debug::RecordScreenObject(g, ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_821325C0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = debug::GetPostEffect(g, ctx.r3.u32);
}

// CameraPass::Disable (sub_820A0B40), per camera pass.
void debug::CameraPassDisable(guest::Guest& g, game::CameraPass* pass) {
  WatchDrawStepPart(g.base, 0x820A0B40, [&] { game::CameraPassDisable(pass); });
}

extern "C" GUEST_FUNC(sub_820A0B40) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  debug::CameraPassDisable(g, guest::At<game::CameraPass>(ctx.r3.u32));
}

// CameraPasses::RecordEnds (sub_8209F9F8)
void debug::CameraPassesRecordEnds(guest::Guest& g) {
  WatchDrawStepPart(g.base, 0x8209F9F8, [&] { game::CameraPassesRecordEnds(g); });
}

extern "C" GUEST_FUNC(sub_8209F9F8) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  debug::CameraPassesRecordEnds(g);
}

// Scenery::Draw (sub_820F5F48), native.
void debug::SceneryDraw(guest::Guest& g, game::SceneryManager* manager) {
  WatchDrawStepPart(g.base, 0x820F5F48, [&] { game::SceneryDraw(g, manager); });
}

extern "C" GUEST_FUNC(sub_820F5F48) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  debug::SceneryDraw(g, guest::At<game::SceneryManager>(ctx.r3.u32));
}
