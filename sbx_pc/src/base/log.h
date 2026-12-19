// Our log: std::format lines written to the log file by a writer thread
// (error lines at once, by their caller), at the level of the log_level
// setting (log.cpp). While ReXGlue is
// linked it names and opens the file and its own lines are forwarded into
// ours (log_sdk.cpp); nothing here uses the SDK.

#pragma once

#include <atomic>
#include <format>
#include <string>
#include <string_view>
#include <utility>

namespace base {

enum class LogLevel : int { kDebug, kInfo, kWarn, kError, kOff };

namespace log_detail {
// Everything is kept until the file opens and the level is known.
inline std::atomic<int> min_level{int(LogLevel::kDebug)};
}  // namespace log_detail

inline bool LogEnabled(LogLevel level) {
  return int(level) >= log_detail::min_level.load(std::memory_order_relaxed);
}

// Off in releases (log_level = "off"); log-only diagnostics skip their work then.
inline bool InfoLogEnabled() { return LogEnabled(LogLevel::kInfo); }

// "[time] [level] [category] [t<thread>] text". Not filtered: callers check
// LogEnabled first.
void WriteLogLine(LogLevel level, std::string_view category, std::string_view text);

// Opens the log file for appending, sets the level from log_level's names
// (trace, debug, info, warn, error, critical, off) and writes the lines kept
// so far that pass it. Opens nothing when off.
void StartLogFile(const std::string& path, std::string_view level);

// Writes and flushes the lines still queued. Called at exit; call it before
// ending the process without exit (std::_Exit) after info or warning lines.
void FlushLog();

// A change of log_level once the file is open; "off" stops the lines, a level
// set after starting off opens nothing.
void SetLogLevel(std::string_view level);

// The log_level setting's value.
const std::string& LogLevelName();

template <typename... Args>
void Log(LogLevel level, std::format_string<Args...> format, Args&&... args) {
  WriteLogLine(level, "sbx", std::format(format, std::forward<Args>(args)...));
}

}  // namespace base

// The arguments are only evaluated when the level is on.
#define SBX_LOG_AT_(level, ...)                 \
  do {                                          \
    if (::base::LogEnabled(level))              \
      ::base::Log(level, __VA_ARGS__);          \
  } while (0)
#define SBX_LOG_DEBUG(...) SBX_LOG_AT_(::base::LogLevel::kDebug, __VA_ARGS__)
#define SBX_LOG_INFO(...) SBX_LOG_AT_(::base::LogLevel::kInfo, __VA_ARGS__)
#define SBX_LOG_WARN(...) SBX_LOG_AT_(::base::LogLevel::kWarn, __VA_ARGS__)
#define SBX_LOG_ERROR(...) SBX_LOG_AT_(::base::LogLevel::kError, __VA_ARGS__)

// An info line logged only while bool setting `flag` is on (as for SBX_GET),
// for diagnostics enabled from F4's Logging tab.
#define SBX_LOG_INFO_IF(flag, ...) \
  do {                             \
    if (SBX_GET(flag))             \
      SBX_LOG_INFO(__VA_ARGS__);   \
  } while (0)

namespace base::log_detail {
// Set while --run_harnesses runs, so ITC_NATIVE_RUNNING can tell a harness's
// call from the game's.
inline thread_local bool in_harness = false;
}  // namespace base::log_detail

namespace base {
struct InHarnessScope {
  InHarnessScope() { log_detail::in_harness = true; }
  ~InHarnessScope() { log_detail::in_harness = false; }
};
}  // namespace base

// Logs the first time the game, and a harness, runs a native function; one
// relaxed load a call after that.
#define ITC_NATIVE_RUNNING(name)                                          \
  do {                                                                    \
    static std::atomic<bool> itc_native_ran_[2] = {false, false};         \
    const bool itc_harness_ = ::base::log_detail::in_harness;             \
    if (!itc_native_ran_[itc_harness_].load(std::memory_order_relaxed) && \
        !itc_native_ran_[itc_harness_].exchange(true,                     \
                                                std::memory_order_relaxed)) \
      SBX_LOG_INFO("native running ({}): {}",                             \
                   itc_harness_ ? "harness" : "game", name);              \
  } while (0)
