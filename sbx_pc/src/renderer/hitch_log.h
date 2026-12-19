// --log_hitches: one log line for each frame much longer than those before
// it, with what that frame did: the render thread's steps, the main
// thread's pass, F3's CPU zones and GPU sections, and the work counted in
// it (pipelines, shaders, textures, texture sets, mirror copies, the game's
// file loads and sound banks, and the waits). Render thread only; off, it
// costs a setting read a frame. docs/renderer.md, "Hitch log".

#pragma once

#include "renderer/frame_costs.h"
#include "renderer/frame_timings.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <string>

namespace renderer {

class HitchLog {
 public:
  using Clock = std::chrono::steady_clock;

  // Any thread: --log_hitches.
  static bool On();

  // What the render thread saw of one frame.
  struct Frame {
    Clock::time_point start;          // its first command (BeginFrame)
    Clock::duration gpu_wait{};       // BeginFrame's wait for the frame in flight
    Clock::time_point present_start;  // the presenter's call
    Clock::time_point end;            // its return
    uint32_t draws = 0;
    bool presented = false;
    bool tick_list = false;  // a tick's list, else a render-only pass's
  };

  // Render thread, after the present. `cpu`: the frame's zones and counts,
  // taken before F3's sums clear them. `slot`: its frame in flight, whose
  // GPU times come with OnGpuTimes; `gpu_timed`: they were recorded.
  void OnFrame(const Frame& frame, const timings::CpuZones& cpu, const FrameCosts& costs,
               uint32_t slot, bool gpu_timed);
  // Render thread, once BeginFrame waited for `slot`: its last frame's GPU
  // times (`read` false: none). A line waiting for them is logged.
  void OnGpuTimes(uint32_t slot, bool read, const double* section_ms, double total_ms);

 private:
  static constexpr uint32_t kSlots = 4;
  static constexpr uint32_t kHistory = 128;
  double Median() const;

  std::array<float, kHistory> history_{};
  uint32_t history_count_ = 0;
  Clock::time_point last_end_{};
  // CPU zone ticks to ms (frame_timings.h Ticks): from two readings apart.
  Clock::time_point calibrated_at_{};
  uint64_t calibrated_ticks_ = 0;
  // Lines waiting for their frame's GPU times.
  std::array<std::string, kSlots> pending_;
  // At most kLinesPerSecond lines; the rest counted into the next.
  Clock::time_point window_start_{};
  uint32_t window_lines_ = 0, skipped_ = 0;
  bool was_on_ = false;
};

}  // namespace renderer
