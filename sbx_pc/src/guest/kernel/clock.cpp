// SBX's clock for the kernel's answers (clock.h).

#include "guest/kernel/clock.h"

#include <algorithm>

namespace guest::kernel::clock {

namespace {

using Steps = std::chrono::duration<int64_t, std::ratio<1, 10'000'000>>;

// Seconds from January 1, 1601 to January 1, 1970.
constexpr int64_t kSecondsTo1970 = 11'644'473'600;

struct Start {
  std::chrono::steady_clock::time_point steady = std::chrono::steady_clock::now();
  uint64_t system_time =
      uint64_t(std::chrono::duration_cast<Steps>(
                   std::chrono::system_clock::now().time_since_epoch())
                   .count() +
               kSecondsTo1970 * 10'000'000);
};

const Start& StartTime() {
  static const Start start;
  return start;
}

}  // namespace

uint64_t SystemTime() {
  const Start& start = StartTime();
  const auto elapsed = std::chrono::duration_cast<Steps>(std::chrono::steady_clock::now() -
                                                         start.steady);
  return start.system_time + uint64_t(elapsed.count());
}

uint64_t TimeBase() {
  // The start first: the first call makes it.
  const auto start = StartTime().steady;
  const auto elapsed = std::chrono::steady_clock::now() - start;
  const auto nanoseconds = std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count();
  // 50 MHz: 20 ns a step.
  constexpr int64_t kNanosecondsPerStep = 1'000'000'000 / int64_t(kTimeBaseFrequency);
  return uint64_t(nanoseconds / kNanosecondsPerStep);
}

std::chrono::steady_clock::time_point Deadline(int64_t timeout) {
  // Longer waits than a year are as good as endless (and stay clear of the
  // host clock's limits).
  constexpr int64_t kLongest = 365LL * 24 * 3600 * 10'000'000;
  const auto now = std::chrono::steady_clock::now();
  int64_t remaining = 0;
  if (timeout < 0) {
    remaining = timeout < -kLongest ? kLongest : -timeout;
  } else if (timeout > 0) {
    remaining = std::min(timeout - int64_t(SystemTime()), kLongest);
  }
  return remaining > 0 ? now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                   Steps(remaining))
                       : now;
}

}  // namespace guest::kernel::clock
