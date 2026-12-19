#include "subtick/frame_pacer.h"

#include "base/log.h"
#include "base/settings.h"
#include "subtick/tick_tags.h"

#include <algorithm>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

SBX_SETTING_INT(max_fps, -1, "Graphics", "Game/Frame Rate",
                "-1 by default; 0: unlimited; -1: the display's refresh rate (none with vsync "
                "double or triple, which waits for the display itself). Needs subtick.");
SBX_SETTING_BOOL(even_frame_pace, true, "Graphics", "Game/Frame Rate",
                 "Frames between ticks are blended for when they're shown, not when they "
                 "start: even motion when frames don't divide a tick evenly (75, 144 Hz) or "
                 "the game runs behind. With a frame rate limit (max_fps, or vsync off or "
                 "fast) or vsync double or triple. Needs subtick.");
SBX_SETTING_BOOL(vblank_pacing, true, "Graphics", "Game/Frame Rate",
                 "With vsync fast and max_fps -1: frames start in step with the display's "
                 "refreshes, so each refresh shows one new frame, none dropped or shown twice. "
                 "Windows. Needs subtick.");

SBX_SETTING_DECLARE(bool, log_tick_replay);  // renderer/kept_frame.cpp

namespace subtick {

namespace {

// MainStats are kept only for tick replay's log (its timing line).
bool MainStatsWanted() {
  return SBX_GET(log_tick_replay) && TickReplay_Mode() != TickReplayMode::kOff;
}

#ifdef _WIN32
// Windows sleeps round up to the system timer (often 15.6 ms): use a
// high-resolution waitable timer until 1 ms before, then spin.
void SleepPrecisely(FramePacer::Clock::time_point until) {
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
void SleepPrecisely(FramePacer::Clock::time_point until) {
  std::this_thread::sleep_until(until);
}
#endif

}  // namespace

void FramePacer::SleepUntil(Clock::time_point until) {
  SleepPrecisely(until);
}

void FramePacer::Publish() {
  published_period_.store(period_.count(), std::memory_order_release);
  published_next_tick_.store(next_tick_.time_since_epoch().count(), std::memory_order_release);
  published_paused_.store(paused_, std::memory_order_release);
}

void FramePacer::OnFrameStarted() {
  last_frame_ = Clock::now();
  // F3: the wait since the last hand-over; this pass's work starts.
  if (pass_handed_ != Clock::time_point{}) {
    pass_sums_.waits++;
    pass_sums_.wait += last_frame_ - pass_handed_;
    last_wait_ms_.store(
        float(std::chrono::duration<double, std::milli>(last_frame_ - pass_handed_).count()),
        std::memory_order_relaxed);
    pass_handed_ = {};
  }
  pass_started_ = last_frame_;
  pass_draw_ = {};
  render_only_pass_ = render_only_next_;
  render_only_next_ = false;
  if (paused_) {
    frame_progress_ = paused_progress_;
    return;
  }
  // The tick's frame is shown now, at this pass's kick.
  if (tick_shown_pending_) {
    tick_shown_pending_ = false;
    tick_shown_ = last_frame_;
  }
  if (tick_pass_next_) {
    tick_pass_next_ = false;
    frame_progress_ = TickProgress();
    tick_frame_progress_ = frame_progress_;
    tick_shown_pending_ = true;
    tick_shown_ = {};
    return;
  }
  frame_progress_ = render_only_pass_ ? ShownProgress() : TickProgress();
}

// A render-only pass's frame is shown when the next pass starts: a frame
// period on, or at the next tick if that comes first, or once the pass is
// done if it runs longer. Its progress is the tick frame's plus the time
// between the two being shown, so each frame moves as far as the time it's
// on screen. Blended for its start instead, the last frame before a tick
// that comes sooner than a frame period (75 or 144 Hz) moved too far, and a
// slow pass after a long tick showed its frame late for its progress. When
// the passes keep up and the frames divide the tick, this is TickProgress().
//
// With vsync double or triple and no limit, the present's wait spaces the
// passes a refresh apart: the frame is shown a refresh on, and the next
// pass, a tick's too, can't start before that refresh either. So too with
// slots on the display's refreshes (VblankSlot), measured.
float FramePacer::ShownProgress() const {
  Clock::duration frame = FramePeriod();
  bool present_paced = frame <= Clock::duration::zero();
  if (present_paced) {
    const float refresh = display_refresh_.load(std::memory_order_relaxed);
    if (display_waits_.load(std::memory_order_relaxed) && refresh > 0.0f) {
      frame = std::chrono::duration_cast<Clock::duration>(
          std::chrono::duration<double>(1.0 / refresh));
    }
  }
  if (vblank_paced_) {
    frame = Clock::duration(vblank_period_.load(std::memory_order_relaxed));
    present_paced = true;
  }
  if (!SBX_GET(even_frame_pace) || frame <= Clock::duration::zero() ||
      tick_shown_ == Clock::time_point{}) {
    return TickProgress();
  }
  Clock::time_point shown = last_frame_ + frame;
  if (shown >= next_tick_ && !present_paced) {
    shown = next_tick_;  // WaitForNextFrame's rule: the tick goes first
  }
  shown = std::max(shown, last_frame_ + render_only_busy_);
  const float progress = tick_frame_progress_ + float((shown - tick_shown_).count()) /
                                                    float(period_.count());
  return std::clamp(progress, 0.0f, 1.0f);
}

void FramePacer::SetPaused(bool paused) {
  if (paused == paused_) {
    return;
  }
  tick_shown_ = {};
  tick_shown_pending_ = false;
  const Clock::time_point now = Clock::now();
  if (paused) {
    paused_progress_ = TickProgress();
  } else {
    // The tick in progress goes on from where it was held.
    last_tick_ = now - std::chrono::duration_cast<Clock::duration>(period_ * paused_progress_);
    next_tick_ = last_tick_ + period_;
  }
  paused_ = paused;
  Publish();
}

void FramePacer::WaitForPausedFrame() {
  SleepUntil(last_frame_ + FramePeriod());
}

bool FramePacer::WaitForNextFrame() {
  // How long a render-only pass keeps the main thread (its work and the wait
  // for the frame in flight): when the next pass can start at the earliest.
  if (render_only_pass_) {
    const Clock::duration busy = std::min(Clock::now() - last_frame_, period_);
    render_only_busy_ += (busy - render_only_busy_) / 8;
  }
  // On the display's refreshes: every pass starts at a slot, a tick's at the
  // first slot at or after it's due. Released up to a refresh late, its
  // progress still counts from when it was due (OnTickReleased).
  Clock::time_point slot;
  Clock::duration refresh;
  const bool wanted = vblank_wanted_.load(std::memory_order_relaxed) &&
                      !display_waits_.load(std::memory_order_relaxed) &&
                      SBX_GET(max_fps) < 0 && SBX_GET(vblank_pacing);
  vblank_paced_ = wanted && VblankSlot(last_frame_, slot, refresh);
  // Logged when it starts, and when it stops after having started (the
  // vblank clock logs why it gives none).
  if (wanted && vblank_logged_ != int(vblank_paced_) && (vblank_paced_ || vblank_logged_ == 1)) {
    vblank_logged_ = int(vblank_paced_);
    static int lines = 0;
    if (lines++ < 8) {
      if (vblank_paced_) {
        SBX_LOG_INFO("frame pacing: frames start in step with the display's refreshes "
                     "({:.3f} ms apart, measured)",
                     std::chrono::duration<double, std::milli>(refresh).count());
      } else {
        SBX_LOG_INFO("frame pacing: no refresh times from the display; frames keep the "
                     "pacer's own clock");
      }
    }
  }
  if (vblank_paced_) {
    const bool tick = slot >= next_tick_ || Clock::now() >= next_tick_;
    SleepUntil(slot);
    if (tick) {
      return false;
    }
    render_only_next_ = true;
    return true;
  }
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
  render_only_next_ = true;
  return true;
}

void FramePacer::WaitForNextTick() {
  SleepUntil(next_tick_);
}

void FramePacer::OnTickReleased() {
  Clock::time_point now = Clock::now();
  const bool stats = MainStatsWanted();
  if (stats && ticks_released_ > 0) {
    const Clock::duration late = now - next_tick_;
    std::lock_guard lock(main_stats_mutex_);
    if (late > std::chrono::milliseconds(1)) {
      main_stats_.late++;
      main_stats_.late_sum += late;
      main_stats_.late_most = std::max(main_stats_.late_most, late);
    }
  }
  released_at_ = now;
  awaiting_hand_over_ = stats;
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
  tick_pass_next_ = true;
  ticks_released_++;
  next_tick_ = next;
  Publish();
}

float FramePacer::TickProgress() const {
  auto elapsed = Clock::now() - last_tick_;
  return std::clamp(float(elapsed.count()) / float(period_.count()), 0.0f, 1.0f);
}

bool FramePacer::VblankSlot(Clock::time_point last, Clock::time_point& slot,
                            Clock::duration& period) const {
  const int64_t p = vblank_period_.load(std::memory_order_relaxed);
  const int64_t at = vblank_at_.load(std::memory_order_acquire);
  if (p <= 0 || at == 0) {
    return false;
  }
  period = Clock::duration(p);
  const Clock::time_point vblank{Clock::duration(at)};
  // Stale: the clock stopped (the display asleep, the thread gone).
  const Clock::time_point now = Clock::now();
  if (now - vblank > period * 8 || vblank - now > period * 2) {
    return false;
  }
  // Started a kick-to-present ahead of a quarter refresh past a refresh:
  // shown at the next one, with most of a refresh to spare either way.
  int64_t offset = (p / 4 - present_lead_.load(std::memory_order_relaxed)) % p;
  if (offset < 0) {
    offset += p;
  }
  const Clock::time_point first = vblank + Clock::duration(offset);
  // At least half a refresh after the last start: one frame a refresh.
  const int64_t from = (last + period / 2 - first).count();
  const int64_t n = from <= 0 ? -(-from / p) : (from + p - 1) / p;
  slot = first + Clock::duration(n * p);
  return true;
}

void FramePacer::OnPresented(Clock::time_point at) {
  const Clock::time_point kick = LastKick();
  if (kick.time_since_epoch().count() == 0 || at <= kick ||
      at - kick > std::chrono::milliseconds(100)) {
    return;
  }
  const int64_t sample = (at - kick).count();
  const int64_t lead = present_lead_.load(std::memory_order_relaxed);
  present_lead_.store(lead == 0 ? sample : lead + (sample - lead) / 8,
                      std::memory_order_relaxed);
}

FramePacer::Clock::duration FramePacer::FramePeriod() const {
  int max_fps = SBX_GET(max_fps);
  if (max_fps < 0) {
    // Auto: the display's rate, unless the present already waits for it.
    const float refresh = display_refresh_.load(std::memory_order_relaxed);
    if (display_waits_.load(std::memory_order_relaxed) || refresh <= 0.0f) {
      return Clock::duration::zero();
    }
    return std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / refresh));
  }
  if (max_fps == 0) {
    return Clock::duration::zero();
  }
  return std::chrono::duration_cast<Clock::duration>(std::chrono::seconds(1)) / max_fps;
}

void FramePacer::OnListHandedOver(bool logic_pass) {
  // F3: the pass's work, summed by kind and published every half second.
  const Clock::time_point now = Clock::now();
  if (pass_started_ != Clock::time_point{}) {
    last_work_ms_.store(
        float(std::chrono::duration<double, std::milli>(now - pass_started_).count()),
        std::memory_order_relaxed);
    last_draw_ms_.store(float(std::chrono::duration<double, std::milli>(pass_draw_).count()),
                        std::memory_order_relaxed);
    last_tick_pass_.store(logic_pass, std::memory_order_relaxed);
    if (logic_pass) {
      pass_sums_.ticks++;
      pass_sums_.tick += now - pass_started_;
      pass_sums_.tick_draw += pass_draw_;
    } else {
      pass_sums_.between++;
      pass_sums_.between_work += now - pass_started_;
      pass_sums_.between_draw += pass_draw_;
    }
    pass_started_ = {};
    pass_handed_ = now;
  }
  pass_draw_ = {};
  if (pass_sums_since_ == Clock::time_point{}) {
    pass_sums_since_ = now;
  } else if (now - pass_sums_since_ >= std::chrono::milliseconds(500)) {
    const PassSums& p = pass_sums_;
    auto ms = [](Clock::duration sum, uint64_t count) {
      return count ? float(std::chrono::duration<double, std::milli>(sum).count() / double(count))
                   : 0.0f;
    };
    const float seconds = std::chrono::duration<float>(now - pass_sums_since_).count();
    PassTimes times;
    times.tick_ms = ms(p.tick, p.ticks);
    times.tick_draw_ms = ms(p.tick_draw, p.ticks);
    times.ticks = float(p.ticks) / seconds;
    times.between_ms = ms(p.between_work, p.between);
    times.between_draw_ms = ms(p.between_draw, p.between);
    times.between = float(p.between) / seconds;
    times.wait_ms = ms(p.wait, p.waits);
    {
      std::lock_guard lock(pass_times_mutex_);
      pass_times_ = times;
    }
    pass_sums_ = {};
    pass_sums_since_ = now;
  }
  if (!awaiting_hand_over_) {
    return;  // a render-only pass's list
  }
  awaiting_hand_over_ = false;
  handed_at_ = now;
  awaiting_kick_ = true;
  std::lock_guard lock(main_stats_mutex_);
  const Clock::duration logic = handed_at_ - released_at_;
  main_stats_.logic_sum += logic;
  main_stats_.logic_most = std::max(main_stats_.logic_most, logic);
}

void FramePacer::OnFrameKicked() {
  const Clock::time_point now = Clock::now();
  last_kick_.store(now.time_since_epoch().count(), std::memory_order_release);
  if (!awaiting_kick_) {
    return;
  }
  awaiting_kick_ = false;
  std::lock_guard lock(main_stats_mutex_);
  const Clock::duration wait = now - handed_at_;
  main_stats_.ticks++;
  main_stats_.wait_sum += wait;
  main_stats_.wait_most = std::max(main_stats_.wait_most, wait);
}

FramePacer::MainStats FramePacer::TakeMainStats() {
  std::lock_guard lock(main_stats_mutex_);
  MainStats stats = main_stats_;
  main_stats_ = {};
  return stats;
}

FramePacer::PassTimes FramePacer::LatestPassTimes() const {
  std::lock_guard lock(pass_times_mutex_);
  return pass_times_;
}

FramePacer& GetFramePacer() {
  static FramePacer pacer;
  return pacer;
}

}  // namespace subtick
