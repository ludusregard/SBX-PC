// Soft tick sync for online races (tick_sync.h).

#include "online/tick_sync.h"

#include "online/online.h"

#include "guest.h"
#include "subtick/frame_pacer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

namespace sbx::online {

namespace {

using Clock = std::chrono::steady_clock;

constexpr uint32_t kCounter = 0x826B7130;  // u64: this PC's race state counter
constexpr uint8_t kRaceStateType = 12;
constexpr size_t kPeerCounterAt = 3;       // in the message: u16 size, u8 type, ...
constexpr size_t kEchoCounterAt = 11;

constexpr double kTicksPerSecond = 30.0;
constexpr double kCorrectionTicks = 90.0;  // a gap is closed over about 3 s
constexpr double kMaxRateChange = 0.10;
constexpr double kDeadband = 0.75;         // ticks
constexpr double kSmoothing = 0.05;        // per message: about 1 s at 30 a second
constexpr auto kRateCheck = std::chrono::seconds(2);
constexpr auto kBaselineTime = std::chrono::seconds(2);

struct State {
  bool racing = false;
  bool host = false;
  // Rate check: the peer's counter should advance about 30 a second.
  bool first_seen = false;
  uint64_t first_peer = 0;
  Clock::time_point first_time{};
  bool rate_ok = false;
  bool rate_failed = false;
  // The offset at the start of the race, and its smoothed value now.
  std::vector<double> baseline_samples;
  Clock::time_point baseline_until{};
  bool have_baseline = false;
  double baseline = 0;
  double smoothed = 0;
  double rtt = 0;
  float rate = 1.0f;
  long logged_gap = 0;
  Clock::time_point last_log{};
};

State g;

uint64_t ReadU64(const uint8_t* p) {
  uint64_t value = 0;
  for (int i = 0; i < 8; ++i) value = (value << 8) | p[i];
  return value;
}

// Our counter, from guest memory (read twice against a torn read).
uint64_t OurCounter(uint8_t* base) {
  for (;;) {
    const uint32_t high = guest::LoadU32(base, kCounter);
    const uint32_t low = guest::LoadU32(base, kCounter + 4);
    if (guest::LoadU32(base, kCounter) == high) return (uint64_t(high) << 32) | low;
  }
}

void SetRate(float rate) {
  g.rate = rate;
  subtick::GetFramePacer().SetTickRate(rate);
}

}  // namespace

void TickSync_SetRacing(bool racing, bool host) {
  if (racing == g.racing && host == g.host) return;
  g = State{};
  g.racing = racing;
  g.host = host;
  SetRate(1.0f);
  if (racing) Log("tick sync: race started, {}", host ? "this PC hosts (the clock)" : "following the host");
}

bool TickSync_Racing() {
  return g.racing;
}

void TickSync_OnReceived(uint8_t* base, const uint8_t* data, size_t size) {
  if (!g.racing || size < kEchoCounterAt + 8 || data[2] != kRaceStateType) return;
  const auto now = Clock::now();
  const uint64_t peer = ReadU64(data + kPeerCounterAt);
  const uint64_t echo = ReadU64(data + kEchoCounterAt);
  const uint64_t ours = OurCounter(base);

  // Does the peer's counter count ticks?
  if (!g.first_seen) {
    g.first_seen = true;
    g.first_peer = peer;
    g.first_time = now;
    return;
  }
  if (!g.rate_ok) {
    if (g.rate_failed || now - g.first_time < kRateCheck) return;
    const double seconds = std::chrono::duration<double>(now - g.first_time).count();
    const double per_second = double(int64_t(peer - g.first_peer)) / seconds;
    if (per_second < 25.0 || per_second > 35.0) {
      g.rate_failed = true;
      Log("tick sync: the peer's counter moved {:.1f} a second, not a tick count: off for this "
          "race (peer {}, ours {}, echo {})",
          per_second, peer, ours, echo);
      return;
    }
    g.rate_ok = true;
    g.baseline_until = now + kBaselineTime;
    Log("tick sync: the peer's counter counts ticks ({:.1f} a second)", per_second);
  }

  // The round trip, in ticks, if the echo is our counter as the peer last
  // saw it.
  const int64_t trip = int64_t(ours - echo);
  if (echo != 0 && trip >= 0 && trip <= 90) g.rtt += (double(trip) - g.rtt) * 0.1;

  // Where the host is now, against where we are: positive, we're behind.
  const double offset = double(int64_t(peer - ours)) + g.rtt / 2.0;
  if (!g.have_baseline) {
    g.baseline_samples.push_back(offset);
    if (now < g.baseline_until) return;
    auto& samples = g.baseline_samples;
    std::nth_element(samples.begin(), samples.begin() + samples.size() / 2, samples.end());
    g.baseline = samples[samples.size() / 2];
    g.have_baseline = true;
    Log("tick sync: start offset {:.1f} ticks, round trip {:.1f} ticks", g.baseline, g.rtt);
    return;
  }
  g.smoothed += (offset - g.baseline - g.smoothed) * kSmoothing;

  float rate = 1.0f;
  if (!g.host && std::fabs(g.smoothed) > kDeadband) {
    rate = float(1.0 + std::clamp(g.smoothed / kCorrectionTicks, -kMaxRateChange, kMaxRateChange));
  }
  if (rate != g.rate) SetRate(rate);

  // A line when the gap changes by a whole tick, at most one a second.
  const long gap = std::lround(g.smoothed);
  if (gap != g.logged_gap && now - g.last_log >= std::chrono::seconds(1)) {
    g.logged_gap = gap;
    g.last_log = now;
    Log("tick sync: {} {} tick(s) {} the host's (round trip {:.1f}), tick rate {:.3f}",
        g.host ? "the peer is" : "this PC is", std::labs(gap),
        (g.host ? -gap : gap) > 0 ? "behind" : "ahead of", g.rtt, rate);
  }
}

}  // namespace sbx::online
