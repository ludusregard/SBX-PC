#include "renderer/hitch_log.h"

#include "base/load_counts.h"
#include "base/log.h"
#include "base/settings.h"
#include "subtick/frame_pacer.h"

#include <algorithm>
#include <format>

SBX_SETTING_BOOL(log_hitches, false, "Logging", "Renderer",
                 "A line for each frame much longer than those before it (hitch_factor, "
                 "hitch_ms), with what the frame did.");
SBX_SETTING_DOUBLE(hitch_factor, 2.5, "Logging", "Renderer",
                   "log_hitches: a frame this many times the median of the last 128 (and 2 ms "
                   "over it).");
SBX_SETTING_INT(hitch_ms, 50, "Logging", "Renderer", "log_hitches: and any frame this long (ms).");

namespace renderer {

namespace {

constexpr uint32_t kLinesPerSecond = 10;

double Ms(std::chrono::steady_clock::duration time) {
  return std::chrono::duration<double, std::milli>(time).count();
}

double Mb(uint64_t bytes) { return double(bytes) / 1048576.0; }

template <typename T>
T Take(std::atomic<T>& counter) {
  return counter.exchange(0, std::memory_order_relaxed);
}

}  // namespace

bool HitchLog::On() { return SBX_GET(log_hitches); }

double HitchLog::Median() const {
  const uint32_t n = std::min(history_count_, kHistory);
  std::array<float, kHistory> sorted = history_;
  std::nth_element(sorted.begin(), sorted.begin() + n / 2, sorted.begin() + n);
  return sorted[n / 2];
}

void HitchLog::OnFrame(const Frame& frame, const timings::CpuZones& cpu, const FrameCosts& costs,
                       uint32_t slot, bool gpu_timed) {
  namespace loads = base::load_counts;
  const bool on = On();
  if (on != was_on_) {
    was_on_ = on;
    loads::g_on.store(on, std::memory_order_relaxed);
    history_count_ = 0;
    last_end_ = {};
    pending_ = {};
  }
  if (!on) {
    return;
  }
  // The game's loads since the last frame.
  const uint32_t files = Take(loads::g_files);
  const uint64_t file_bytes = Take(loads::g_file_bytes);
  const uint64_t file_wait_us = Take(loads::g_file_wait_us);
  const uint64_t callback_us = Take(loads::g_callback_us);
  const uint64_t idle_wait_us = Take(loads::g_idle_wait_us);
  const uint32_t sound_banks = Take(loads::g_sound_banks);

  const uint64_t ticks = timings::Ticks();
  if (calibrated_at_ == Clock::time_point{}) {
    calibrated_at_ = frame.end;
    calibrated_ticks_ = ticks;
  }
  if (last_end_ == Clock::time_point{}) {
    last_end_ = frame.end;
    return;
  }
  const double frame_ms = Ms(frame.end - last_end_);
  const double list_wait_ms = std::max(0.0, Ms(frame.start - last_end_));
  last_end_ = frame.end;
  const double median = history_count_ ? Median() : frame_ms;
  history_[history_count_++ % kHistory] = float(frame_ms);
  const bool hitch = frame_ms >= double(SBX_GET(hitch_ms)) ||
                     (history_count_ > 30 && frame_ms >= SBX_GET(hitch_factor) * median &&
                      frame_ms - median >= 2.0);
  if (!hitch) {
    return;
  }
  if (frame.end - window_start_ >= std::chrono::seconds(1)) {
    window_start_ = frame.end;
    window_lines_ = 0;
  }
  if (window_lines_ >= kLinesPerSecond) {
    skipped_++;
    return;
  }
  window_lines_++;

  const subtick::FramePacer::LastPass pass = subtick::GetFramePacer().LatestPass();
  std::string line = std::format(
      "renderer: hitch: {:.1f} ms frame (median {:.1f}; {} list, {} draws{}); render thread: "
      "{:.1f} ms waiting for the list, {:.1f} for the GPU, {:.1f} work, {:.1f} present; main "
      "thread's last pass ({}): {:.1f} ms (its draw step {:.1f}), then {:.1f} waiting",
      frame_ms, median, frame.tick_list ? "a tick's" : "a render-only pass's", frame.draws,
      frame.presented ? "" : ", not presented", list_wait_ms, Ms(frame.gpu_wait),
      std::max(0.0, Ms(frame.present_start - frame.start - frame.gpu_wait)),
      Ms(frame.end - frame.present_start), pass.tick ? "a tick" : "render-only", pass.work_ms,
      pass.draw_ms, pass.wait_ms);
  if (cpu.on) {
    const double seconds = std::chrono::duration<double>(frame.end - calibrated_at_).count();
    if (ticks > calibrated_ticks_ && seconds > 0.25) {
      const double ms_per_tick = seconds * 1000.0 / double(ticks - calibrated_ticks_);
      line += "; zones:";
      for (uint32_t z = 0; z < timings::kZoneCount; z++) {
        line += std::format(" {} {:.1f}", timings::kZoneNames[z],
                            double(cpu.ticks[z]) * ms_per_tick);
      }
    }
  }
  line += std::format(
      "; made: {} pipelines ({:.1f} ms), {} shaders translated ({:.1f} ms), {} textures, {} "
      "uploaded ({:.1f} MB, {:.1f} ms; hashing {:.1f} ms, write marks {:.1f} ms), {} redraws "
      "taken ({:.1f} ms), {} texture sets; mirrors: {:.1f} MB copied in, {:.1f} MB to GPU "
      "memory in {} copies",
      costs.pipelines, costs.pipeline_ns / 1e6, costs.shaders, costs.shader_ns / 1e6,
      costs.texture_creates, costs.textures, Mb(costs.texture_bytes), costs.texture_ns / 1e6,
      costs.hash_ns / 1e6, costs.mark_ns / 1e6, costs.redraws, costs.redraw_ns / 1e6,
      cpu.counts[timings::kSetsMade],
      Mb(costs.mirror_bytes), Mb(costs.mirror_gpu_bytes), costs.mirror_gpu_copies);
  line += std::format(
      "; loads: {} files ({:.1f} MB; the loader waited {:.1f} ms for reads, callbacks {:.1f} "
      "ms), {} sound banks, the game waited {:.1f} ms for its loads",
      files, Mb(file_bytes), file_wait_us / 1000.0, callback_us / 1000.0, sound_banks,
      idle_wait_us / 1000.0);
  if (skipped_) {
    line += std::format(" ({} more hitches not logged)", skipped_);
    skipped_ = 0;
  }
  // The GPU's times come with this slot's next wait, two frames on.
  if (gpu_timed && slot < kSlots) {
    if (!pending_[slot].empty()) {
      SBX_LOG_INFO("{}", pending_[slot]);
    }
    pending_[slot] = std::move(line);
  } else {
    SBX_LOG_INFO("{}; GPU not timed", line);
  }
}

void HitchLog::OnGpuTimes(uint32_t slot, bool read, const double* section_ms, double total_ms) {
  if (slot >= kSlots || pending_[slot].empty()) {
    return;
  }
  std::string line = std::move(pending_[slot]);
  pending_[slot].clear();
  if (!read) {
    SBX_LOG_INFO("{}; GPU not timed", line);
    return;
  }
  line += std::format("; GPU {:.1f} ms (", total_ms);
  bool first = true;
  for (uint32_t s = 0; s < timings::kSectionCount; s++) {
    if (section_ms[s] >= 0.05) {
      line += std::format("{}{} {:.1f}", first ? "" : ", ", timings::kSectionNames[s],
                          section_ms[s]);
      first = false;
    }
  }
  line += ")";
  SBX_LOG_INFO("{}", line);
}

}  // namespace renderer
