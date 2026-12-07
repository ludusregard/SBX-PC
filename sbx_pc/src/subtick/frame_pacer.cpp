#include "subtick/frame_pacer.h"

#include "base/settings.h"

#include <algorithm>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

SBX_SETTING_INT(max_fps, 0, "Graphics", "Game/Frame Rate", "0: unlimited. Needs subtick.");

namespace subtick {

namespace {

#ifdef _WIN32
// Windows sleeps round up to the system timer (often 15.6 ms): use a
// high-resolution waitable timer until 1 ms before, then spin.
void SleepUntil(FramePacer::Clock::time_point until) {
  constexpr auto kSpin = std::chrono::milliseconds(1);
  thread_local HANDLE timer = CreateWaitableTimerExW(
      nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
  auto sleep = until - FramePacer::Clock::now() - kSpin;
  if (timer && sleep > FramePacer::Clock::duration::zero()) {
    LARGE_INTEGER due;
    // Relative, 100 ns units.
    due.QuadPart = -std::chrono::duration_cast<std::chrono::nanoseconds>(sleep).count() / 100;
    if (SetWaitableTimerEx(timer, &due, 0, nullptr, nullptr, nullptr, 0)) {
      WaitForSingleObject(timer, INFINITE);
    }
  }
  while (FramePacer::Clock::now() < until) {
    YieldProcessor();
  }
}
#else
void SleepUntil(FramePacer::Clock::time_point until) {
  std::this_thread::sleep_until(until);
}
#endif

}  // namespace

void FramePacer::OnFrameStarted() {
  last_frame_ = Clock::now();
  frame_progress_ = paused_ ? paused_progress_ : TickProgress();
}

void FramePacer::SetPaused(bool paused) {
  if (paused == paused_) {
    return;
  }
  const Clock::time_point now = Clock::now();
  if (paused) {
    paused_progress_ = TickProgress();
  } else {
    // The tick in progress goes on from where it was held.
    last_tick_ = now - std::chrono::duration_cast<Clock::duration>(period_ * paused_progress_);
    next_tick_ = last_tick_ + period_;
  }
  paused_ = paused;
}

void FramePacer::WaitForPausedFrame() {
  SleepUntil(last_frame_ + FramePeriod());
}

bool FramePacer::WaitForNextFrame() {
  // A due tick goes first: after a long frame the frame slot lies in the past
  // and would otherwise hold ticks back on slow machines.
  if (Clock::now() >= next_tick_) {
    return false;
  }
  Clock::time_point next_frame = last_frame_ + FramePeriod();
  if (next_frame >= next_tick_) {
    SleepUntil(next_tick_);
    return false;
  }
  SleepUntil(next_frame);
  return true;
}

void FramePacer::WaitForNextTick() {
  SleepUntil(next_tick_);
}

void FramePacer::OnTickReleased() {
  Clock::time_point now = Clock::now();
  // 30 Hz, or a little off it while an online race steers the rate.
  const float rate = std::clamp(tick_rate_.load(std::memory_order_relaxed), 0.5f, 2.0f);
  period_ = std::chrono::duration_cast<Clock::duration>(kTickPeriod / rate);
  // Stay on the grid, but restart it rather than rush ticks after falling a
  // whole tick behind (a loading screen).
  Clock::time_point next = next_tick_ + period_;
  if (next < now) {
    next = now + period_;
  }
  // Nor run ahead: ticks released without waiting would push the next one
  // that many periods away.
  if (next > now + period_) {
    next = now + period_;
  }
  // Progress counts from when the tick was due, so a late release doesn't
  // stretch the interval.
  last_tick_ = std::min(now, next_tick_);
  ticks_released_++;
  next_tick_ = next;
}

float FramePacer::TickProgress() const {
  auto elapsed = Clock::now() - last_tick_;
  return std::clamp(float(elapsed.count()) / float(period_.count()), 0.0f, 1.0f);
}

FramePacer::Clock::duration FramePacer::FramePeriod() const {
  int max_fps = SBX_GET(max_fps);
  if (max_fps <= 0) {
    return Clock::duration::zero();
  }
  return std::chrono::duration_cast<Clock::duration>(std::chrono::seconds(1)) / max_fps;
}

FramePacer& GetFramePacer() {
  static FramePacer pacer;
  return pacer;
}

}  // namespace subtick
