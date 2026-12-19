// F3's render timings: the render thread's CPU time in the draw path's steps
// (zones), and the GPU's time by section from timestamps. Gathered only
// while F3 shows them (its advanced and verbose views, or the F4 panels);
// otherwise a zone or a section costs one predictable branch. Render thread
// only. docs/renderer.md

#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <iterator>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64)
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <x86intrin.h>
#endif
#define SBX_TIMINGS_TSC 1
#endif

#include "renderer/gpu/gpu.h"

namespace renderer::timings {

// ---- CPU zones ----

// kDraws is the whole draw path (each draw command's register read and
// draws); the others are steps inside it.
enum Zone : uint32_t { kDraws, kConstants, kTextures, kPipelines, kSubmit, kZoneCount };
inline constexpr const char* kZoneNames[kZoneCount] = {"draws", "constants", "textures",
                                                       "pipelines", "submit"};

// Counted always (on rare paths): texture sets made and found from earlier
// frames, the set cache dropped, constant blocks written and shared within
// the frame (found by contents, not the draw before's).
enum Counter : uint32_t {
  kSetsMade,
  kSetsKept,
  kSetCacheDrops,
  kConstantsWritten,
  kConstantsShared,
  kCounterCount
};

struct CpuZones {
  bool on = false;  // set at the frame's start only
  uint64_t ticks[kZoneCount] = {};
  uint64_t counts[kCounterCount] = {};
};
inline CpuZones g_cpu;

// The CPU's time stamp counter (steady_clock's nanoseconds where there's none).
inline uint64_t Ticks() {
#if defined(SBX_TIMINGS_TSC)
  return __rdtsc();
#else
  return uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
#endif
}

class ZoneScope {
 public:
  explicit ZoneScope(Zone zone) : zone_(zone), start_(g_cpu.on ? Ticks() : 0) {}
  ~ZoneScope() {
    if (start_) {
      g_cpu.ticks[zone_] += Ticks() - start_;
    }
  }
  ZoneScope(const ZoneScope&) = delete;
  ZoneScope& operator=(const ZoneScope&) = delete;

 private:
  Zone zone_;
  uint64_t start_;
};

// ---- GPU sections ----

// The time between two stamps goes to the innermost section open then;
// kGame is the rest of the frame (the game's draws, resolves and clears).
enum Section : uint8_t {
  kGame,
  kMotion,
  kAo,
  kSsgi,
  kUpscaler,
  kAntiAliasing,
  kPost,
  kOutput,
  kPresent,
  kSectionCount
};
inline constexpr const char* kSectionNames[kSectionCount] = {
    "game", "motion", "AO", "SSGI", "upscaler", "AA", "post", "output", "present"};

// Timestamps per frame in flight, read back when the frame's slot comes
// round again (its fence waited on).
class GpuTimer {
 public:
  static constexpr uint32_t kStamps = 64;

  void Init(gpu::Device* device, uint32_t frames) {
    device_ = device;
    slots_.assign(frames, {});
    for (Slot& slot : slots_) {
      slot.pool = device->CreateTimestampPool(kStamps);
      if (!slot.pool) {
        Shutdown();
        return;
      }
    }
  }
  // With the GPU idle.
  void Shutdown() {
    for (Slot& slot : slots_) {
      if (slot.pool) {
        device_->Destroy(slot.pool);
      }
    }
    slots_.clear();
    recording_ = false;
  }
  bool available() const { return !slots_.empty(); }
  bool recording() const { return recording_; }

  // After the slot's fence: its last frame's ms by section and in all into
  // `section_ms` and `total_ms` (false if it had none). Then this frame's
  // first stamp, if `on`.
  bool BeginFrame(gpu::CommandList* list, uint32_t frame, bool on, double* section_ms,
                  double& total_ms) {
    recording_ = false;
    if (frame >= slots_.size()) {
      return false;
    }
    Slot& slot = slots_[frame];
    bool read = false;
    if (slot.ended && slot.written >= 2 &&
        device_->ReadTimestamps(slot.pool, 0, slot.written, ticks_)) {
      const double ms_per_tick = slot.pool->period_ns() / 1e6;
      for (uint32_t i = 0; i + 1 < slot.written; i++) {
        const uint64_t a = ticks_[i], b = ticks_[i + 1];
        section_ms[slot.after[i]] += b > a ? double(b - a) * ms_per_tick : 0.0;
      }
      const uint64_t first = ticks_[0], last = ticks_[slot.written - 1];
      total_ms += last > first ? double(last - first) * ms_per_tick : 0.0;
      read = true;
    }
    slot.written = 0;
    slot.ended = false;
    current_ = &slot;
    depth_ = 0;
    if (on) {
      list->ResetTimestamps(slot.pool, 0, kStamps);
      recording_ = true;
      Stamp(list, kGame);
    }
    return read;
  }
  // The time until the next stamp goes to `section`.
  void Push(gpu::CommandList* list, Section section) {
    if (depth_ < kDepth) {
      stack_[depth_] = section;
    }
    depth_++;
    Stamp(list, section);
  }
  void Pop(gpu::CommandList* list) {
    depth_ = depth_ ? depth_ - 1 : 0;
    Stamp(list, depth_ ? stack_[std::min(depth_, kDepth) - 1] : kGame);
  }
  // The frame's last stamp, before its list ends.
  void EndFrame(gpu::CommandList* list) {
    if (!recording_) {
      return;
    }
    Stamp(list, kGame, true);
    list->ResolveTimestamps(current_->pool, 0, current_->written);
    current_->ended = true;
    recording_ = false;
  }

 private:
  static constexpr uint32_t kDepth = 8;
  struct Slot {
    gpu::TimestampPool* pool = nullptr;
    uint32_t written = 0;
    bool ended = false;
    Section after[kStamps] = {};  // what the time after each stamp goes to
  };
  void Stamp(gpu::CommandList* list, Section after, bool last = false) {
    // The last slot is kept for EndFrame's.
    if (!recording_ || current_->written + (last ? 0 : 1) >= kStamps) {
      return;
    }
    current_->after[current_->written] = after;
    list->WriteTimestamp(current_->pool, current_->written++);
  }
  gpu::Device* device_ = nullptr;
  std::vector<Slot> slots_;
  Slot* current_ = nullptr;
  bool recording_ = false;
  Section stack_[kDepth] = {};
  uint32_t depth_ = 0;
  uint64_t ticks_[kStamps] = {};
};

// The renderer's timer while it records this frame's stamps, else null.
inline GpuTimer* g_gpu = nullptr;

class GpuScope {
 public:
  GpuScope(gpu::CommandList* list, Section section) : list_(g_gpu ? list : nullptr) {
    if (list_) {
      g_gpu->Push(list_, section);
    }
  }
  ~GpuScope() {
    if (list_ && g_gpu) {
      g_gpu->Pop(list_);
    }
  }
  GpuScope(const GpuScope&) = delete;
  GpuScope& operator=(const GpuScope&) = delete;

 private:
  gpu::CommandList* list_;
};

// ---- What F3 shows ----

// Averages over half a second: ms a frame (CPU zones and GPU sections) and
// counts a frame. Negative: not measured.
struct Shown {
  float cpu_ms[kZoneCount] = {-1, -1, -1, -1, -1};
  float gpu_total_ms = -1;
  float gpu_ms[kSectionCount] = {};
  float counts[kCounterCount] = {};
};

class Sums {
 public:
  // Once a frame: the frame's zones (then cleared), and its GPU times if a
  // slot was read.
  void AddFrame(CpuZones& cpu, bool gpu_read, const double* section_ms, double total_ms) {
    frames_++;
    if (cpu.on) {
      cpu_frames_++;
      for (uint32_t z = 0; z < kZoneCount; z++) {
        ticks_[z] += cpu.ticks[z];
      }
    }
    for (uint32_t c = 0; c < kCounterCount; c++) {
      counts_[c] += cpu.counts[c];
    }
    std::fill(std::begin(cpu.ticks), std::end(cpu.ticks), 0);
    std::fill(std::begin(cpu.counts), std::end(cpu.counts), 0);
    if (gpu_read) {
      gpu_frames_++;
      gpu_total_ += total_ms;
      for (uint32_t s = 0; s < kSectionCount; s++) {
        gpu_[s] += section_ms[s];
      }
    }
  }
  // Every half second: the averages into `out`; false between.
  bool Take(Shown& out) {
    const auto now = std::chrono::steady_clock::now();
    const uint64_t ticks = Ticks();
    if (since_.time_since_epoch().count() == 0) {
      Restart(now, ticks);
      return false;
    }
    if (now - since_ < std::chrono::milliseconds(500)) {
      return false;
    }
    out = {};
    const double ns = double(std::chrono::duration_cast<std::chrono::nanoseconds>(now - since_)
                                 .count());
    const double ms_per_tick = ticks > ticks_since_ ? ns / double(ticks - ticks_since_) / 1e6 : 0;
    if (cpu_frames_ && ms_per_tick > 0) {
      for (uint32_t z = 0; z < kZoneCount; z++) {
        out.cpu_ms[z] = float(double(ticks_[z]) * ms_per_tick / double(cpu_frames_));
      }
    }
    if (gpu_frames_) {
      out.gpu_total_ms = float(gpu_total_ / double(gpu_frames_));
      for (uint32_t s = 0; s < kSectionCount; s++) {
        out.gpu_ms[s] = float(gpu_[s] / double(gpu_frames_));
      }
    }
    if (frames_) {
      for (uint32_t c = 0; c < kCounterCount; c++) {
        out.counts[c] = float(double(counts_[c]) / double(frames_));
      }
    }
    Restart(now, ticks);
    return true;
  }

 private:
  void Restart(std::chrono::steady_clock::time_point now, uint64_t ticks) {
    *this = {};
    since_ = now;
    ticks_since_ = ticks;
  }
  std::chrono::steady_clock::time_point since_{};
  uint64_t ticks_since_ = 0;
  uint64_t frames_ = 0, cpu_frames_ = 0, gpu_frames_ = 0;
  uint64_t ticks_[kZoneCount] = {};
  uint64_t counts_[kCounterCount] = {};
  double gpu_[kSectionCount] = {};
  double gpu_total_ = 0;
};

}  // namespace renderer::timings
