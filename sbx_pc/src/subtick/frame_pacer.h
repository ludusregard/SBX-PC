// Decides when frames are drawn and when game logic may tick (--subtick):
// ticks on a steady 30 Hz clock, frames in between up to --max_fps.
// Host-only, no guest state.

#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

namespace subtick {

class FramePacer {
 public:
  using Clock = std::chrono::steady_clock;

  static constexpr int kTicksPerSecond = 30;
  static constexpr Clock::duration kTickPeriod =
      std::chrono::duration_cast<Clock::duration>(std::chrono::seconds(1)) / kTicksPerSecond;

  void OnFrameStarted();

  // Returns false if the next tick is due before the next frame.
  bool WaitForNextFrame();

  void WaitForNextTick();

  void OnTickReleased();

  // The debug camera's pause: no ticks, frames at --max_fps with the
  // progress between ticks held; on resume the tick clock picks up from it.
  void SetPaused(bool paused);
  bool paused() const { return paused_; }
  void WaitForPausedFrame();

  uint64_t TicksReleased() const { return ticks_released_; }

  // Any thread: the tick rate as a factor of 30 Hz (1 the default). Online
  // races steer it a little to keep this PC's ticks in step with the host's
  // (online/tick_sync.cpp).
  void SetTickRate(float rate) { tick_rate_ = rate; }

  // 0 to 1 between the last tick and the next.
  float TickProgress() const;

  // TickProgress() at OnFrameStarted. Everything blended for one frame uses
  // it, so cars and camera agree: a logic pass builds its camera early in
  // Update and draws the cars ~10 ms later.
  float FrameProgress() const { return frame_progress_; }

 private:
  Clock::duration FramePeriod() const;

  Clock::time_point next_tick_{};
  Clock::time_point last_tick_{};
  Clock::time_point last_frame_{};
  uint64_t ticks_released_ = 0;
  std::atomic<float> tick_rate_{1.0f};
  Clock::duration period_ = kTickPeriod;  // the current tick's
  float frame_progress_ = 0;
  bool paused_ = false;
  float paused_progress_ = 0;
};

FramePacer& GetFramePacer();

}  // namespace subtick
