// Decides when frames are drawn and when game logic may tick (--subtick):
// ticks on a steady 30 Hz clock, frames in between up to --max_fps.
// Host-only, no guest state.

#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>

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

  // Any thread (the renderer): the display's refresh rate in Hz, whether
  // presenting waits for it (vsync double or triple), and whether frames may
  // be started in step with its refreshes (vsync fast, --vblank_pacing). For
  // --max_fps=-1.
  void SetDisplay(float refresh_hz, bool present_waits, bool vblank_wanted = false) {
    display_refresh_.store(refresh_hz, std::memory_order_relaxed);
    display_waits_.store(present_waits, std::memory_order_relaxed);
    vblank_wanted_.store(vblank_wanted, std::memory_order_relaxed);
  }

  // Any thread (renderer/vblank_clock.cpp): the display's last refresh, as
  // a steady estimate, and the measured time between refreshes.
  void NoteVblank(Clock::time_point at, Clock::duration period) {
    vblank_period_.store(period.count(), std::memory_order_relaxed);
    vblank_at_.store(at.time_since_epoch().count(), std::memory_order_release);
  }
  // Render thread: a frame was presented (its present call returned), for
  // the time from a pass's kick to its present.
  void OnPresented(Clock::time_point at);

  // The hitch log (renderer/hitch_log.cpp): the last pass's work (its start
  // to its list's hand-over), its Draw message, whether it was a tick's,
  // and the wait before the pass after it started (ms).
  struct LastPass {
    float work_ms = 0, draw_ms = 0, wait_ms = 0;
    bool tick = false;
  };
  // Any thread.
  LastPass LatestPass() const {
    LastPass pass;
    pass.work_ms = last_work_ms_.load(std::memory_order_relaxed);
    pass.draw_ms = last_draw_ms_.load(std::memory_order_relaxed);
    pass.wait_ms = last_wait_ms_.load(std::memory_order_relaxed);
    pass.tick = last_tick_pass_.load(std::memory_order_relaxed);
    return pass;
  }

  // 0 to 1 between the last tick and the next.
  float TickProgress() const;

  // TickProgress() at OnFrameStarted. Everything blended for one frame uses
  // it, so cars and camera agree: a logic pass builds its camera early in
  // Update and draws the cars ~10 ms later. With --even_frame_pace, a
  // render-only pass's is taken for when its frame will be shown instead
  // (ShownProgress).
  float FrameProgress() const { return frame_progress_; }

  // Any thread: the time between frames (--max_fps; zero for none).
  Clock::duration FramePeriod() const;
  // Any thread (tick replay's frames between ticks): the current tick's
  // length, when the next tick is due, and whether the debug camera holds
  // the ticks.
  Clock::duration TickPeriodNow() const {
    return Clock::duration(published_period_.load(std::memory_order_acquire));
  }
  Clock::time_point NextTickDue() const {
    return Clock::time_point(Clock::duration(published_next_tick_.load(std::memory_order_acquire)));
  }
  bool PausedNow() const { return published_paused_.load(std::memory_order_acquire); }

  // Any thread: sleeps until `until` (a high-resolution timer, then a spin).
  static void SleepUntil(Clock::time_point until);

  // Tick replay's log (--log_tick_replay): the main thread's side of the
  // ticks, summed until taken. Kept only with that log on and tick replay on
  // or check.
  struct MainStats {
    uint64_t ticks = 0, late = 0;
    Clock::duration late_sum{}, late_most{};    // released after the tick was due
    Clock::duration logic_sum{}, logic_most{};  // the release to the list's hand-over
    Clock::duration wait_sum{}, wait_most{};    // the hand-over to the kick (the last frame's wait)
  };
  // Main thread: a pass's list handed to the render thread (`logic_pass`:
  // a tick's, else a render-only pass's); the frame's kick.
  void OnListHandedOver(bool logic_pass);
  void OnFrameKicked();
  // Any thread.
  MainStats TakeMainStats();
  Clock::time_point LastKick() const {
    return Clock::time_point(Clock::duration(last_kick_.load(std::memory_order_acquire)));
  }

  // F3's main thread times, in milliseconds a pass, averaged over half a
  // second: a pass's work (from its start to its list's hand-over) and its
  // Draw message (the draw step), ticks apart from frames between ticks
  // (render-only passes), and the wait from a hand-over to the next pass's
  // start (the frame in flight, the pacing). Passes a second of each.
  struct PassTimes {
    float tick_ms = 0, tick_draw_ms = 0, ticks = 0;
    float between_ms = 0, between_draw_ms = 0, between = 0;
    float wait_ms = 0;
  };
  // Main thread: a Draw message's time (GameMessages::Dispatch).
  void AddDrawTime(Clock::duration time) { pass_draw_ += time; }
  // Any thread.
  PassTimes LatestPassTimes() const;

 private:
  void Publish();
  float ShownProgress() const;
  // With vsync fast and the display's rate (--vblank_pacing): the first
  // slot at least half a refresh after the pass started at `last`, placed
  // so the frame started there is presented a quarter of a refresh after a
  // refresh (one new frame each refresh, each shown a refresh after the
  // last); and the refresh period. False without fresh refresh times
  // (renderer/vblank_clock.cpp, Windows only).
  bool VblankSlot(Clock::time_point last, Clock::time_point& slot,
                  Clock::duration& period) const;

  Clock::time_point next_tick_{};
  Clock::time_point last_tick_{};
  Clock::time_point last_frame_{};
  uint64_t ticks_released_ = 0;
  std::atomic<float> tick_rate_{1.0f};
  std::atomic<float> display_refresh_{0.0f};
  std::atomic<bool> display_waits_{false};
  std::atomic<bool> vblank_wanted_{false};
  std::atomic<int64_t> vblank_at_{0}, vblank_period_{0};
  // A pass's kick to its frame's present (average, ns).
  std::atomic<int64_t> present_lead_{0};
  bool vblank_paced_ = false;   // the last slot was placed by VblankSlot
  int vblank_logged_ = -1;      // the pacing last logged (0: own clock, 1: refreshes)
  std::atomic<float> last_work_ms_{0}, last_draw_ms_{0}, last_wait_ms_{0};
  std::atomic<bool> last_tick_pass_{false};
  Clock::duration period_ = kTickPeriod;  // the current tick's
  float frame_progress_ = 0;
  // ShownProgress' bookkeeping (main thread). A pass's frame is drawn and
  // shown once the next pass starts (FrameDriver::StartFrame's kick).
  bool render_only_next_ = false;   // WaitForNextFrame picked a render-only pass
  bool render_only_pass_ = false;   // the pass running is one
  bool tick_pass_next_ = false;     // OnTickReleased: the coming pass is the tick's
  bool tick_shown_pending_ = false; // the tick's frame is shown at the next start
  Clock::time_point tick_shown_{};  // when the last tick's frame was shown
  float tick_frame_progress_ = 0;   // its FrameProgress
  Clock::duration render_only_busy_{};  // a render-only pass's start to its end (average)
  bool paused_ = false;
  float paused_progress_ = 0;
  std::atomic<int64_t> published_period_{kTickPeriod.count()};
  std::atomic<int64_t> published_next_tick_{0};
  std::atomic<bool> published_paused_{false};
  // MainStats' bookkeeping (main thread), the sums under the mutex.
  Clock::time_point released_at_{}, handed_at_{};
  bool awaiting_hand_over_ = false, awaiting_kick_ = false;
  std::mutex main_stats_mutex_;
  MainStats main_stats_;
  std::atomic<int64_t> last_kick_{0};
  // PassTimes' sums (main thread) and the last averages (under the mutex).
  struct PassSums {
    uint64_t ticks = 0, between = 0, waits = 0;
    Clock::duration tick{}, tick_draw{}, between_work{}, between_draw{}, wait{};
  };
  PassSums pass_sums_;
  Clock::time_point pass_started_{}, pass_handed_{}, pass_sums_since_{};
  Clock::duration pass_draw_{};
  mutable std::mutex pass_times_mutex_;
  PassTimes pass_times_;
};

FramePacer& GetFramePacer();

// Main thread, right after the frame's kick to the render thread
// (FrameDriver::StartFrame): tick replay's wait for the next tick, moved
// there from the pass's end so each tick's list is drawn as soon as it
// exists. Does nothing unless the last pass asked for it.
void FramePacer_AfterFrameKick();

}  // namespace subtick
