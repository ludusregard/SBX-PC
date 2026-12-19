// Crash logging: what ends the program without a log line of its own
// (abort(), std::terminate() and an uncaught C++ exception, and on Windows a
// hardware exception such as an access violation) logs its reason and the
// native call stack first. The recompiled code's frames show as sub_XXXXXXXX,
// the guest function they are. An access violation in guest memory also logs
// that page's state in SBX's page table and the host's.

#pragma once

namespace debug::crash_log {

// Once, early in main().
void Install();

}  // namespace debug::crash_log
