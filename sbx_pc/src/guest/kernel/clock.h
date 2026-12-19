// SBX's clock for the kernel's answers: the console's system time (100 ns
// steps since 1601) and its timeouts.
//
// The system time is the host's at SBX's start plus the host's steady clock
// since, so it never jumps when the host's clock is set. The processor's time
// base (mftb, QueryPerformanceCounter) is ReXGlue's clock while ReXGlue's
// runtime is made; in the build with SBX's own main() (CMake SBX_OWN_MAIN) it
// is TimeBase, which the recompiled code's mftb reads too.

#pragma once

#include <chrono>
#include <cstdint>

namespace guest::kernel::clock {

// The console's time base rate (KeQueryPerformanceFrequency).
constexpr uint64_t kTimeBaseFrequency = 50'000'000;

// 100 ns steps since January 1, 1601 (KeQuerySystemTime).
uint64_t SystemTime();

// The processor's time base: kTimeBaseFrequency steps since SBX's clock
// started, on the host's steady clock.
uint64_t TimeBase();

// When a kernel timeout ends on the host's steady clock: negative is relative
// (100 ns steps), positive an absolute system time, 0 now.
std::chrono::steady_clock::time_point Deadline(int64_t timeout);

}  // namespace guest::kernel::clock
