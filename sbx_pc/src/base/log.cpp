#include "base/log.h"

#include "base/settings.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <mutex>
#include <thread>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <unistd.h>
#endif

// The name and place ReXGlue's cvar had; log_sdk.cpp hands it on to the SDK.
SBX_SETTING_STRING(log_level, "info", "ReXGlue", "Log",
                   "Global log level: trace, debug, info, warn, error, critical, off");
SBX_SETTING_BOOL(log_async, true, "Logging", "Debugging",
                 "Write the log on a thread of its own (error lines at once, the rest in "
                 "batches); off: each line written and flushed by the thread logging it.");

namespace base {

namespace {

// Lines go to a queue that a writer thread writes and flushes, batch by
// batch, so no logging thread waits on the disk (a slow, network or scanned
// log folder made 100 ms+ hitches). Error lines are written at once on the
// caller's thread, after the lines queued before them, and flushed: a crash
// handler's lines reach the file before the process ends. FlushLog (and exit)
// write whatever is queued. log_async off: every line written and flushed
// by its caller, as before.
//
// Order: whoever writes takes `write_mutex` while still holding `mutex`, so
// batches reach the file in the order they left the queue.
//
// Never destroyed: the writer thread waits on it through exit.
struct State {
  std::mutex mutex;
  std::mutex write_mutex;
  std::condition_variable wake;  // lines queued
  std::condition_variable room;  // the queue below its limit
  std::FILE* file = nullptr;
  bool started = false;
  bool writer_running = false;
  bool exiting = false;  // after exit began: every line written by its caller
  std::vector<std::string> queued;
  // Lines from before StartLogFile, with their level.
  std::vector<std::pair<LogLevel, std::string>> early;
};
State& S() {
  static State* const state = new State;  // before any static initializer logs
  return *state;
}
constexpr size_t kMaxQueued = 8192;  // past it a caller waits for the writer

void WriteLines(const std::vector<std::string>& lines) {
  for (const std::string& line : lines) {
    std::fwrite(line.data(), 1, line.size(), S().file);
  }
}

void WriterLoop() {
  std::vector<std::string> batch;
  for (;;) {
    std::unique_lock lock(S().mutex);
    S().wake.wait(lock, [] { return !S().queued.empty(); });
    batch.swap(S().queued);
    S().room.notify_all();
    std::lock_guard write(S().write_mutex);
    lock.unlock();
    WriteLines(batch);
    std::fflush(S().file);
    batch.clear();
  }
}

// The queued lines and `line`, written and flushed now. `lock` holds `mutex`
// and is released before the write.
void WriteNow(std::unique_lock<std::mutex>& lock, const std::string& line) {
  std::vector<std::string> batch;
  batch.swap(S().queued);
  S().room.notify_all();
  std::lock_guard write(S().write_mutex);
  lock.unlock();
  WriteLines(batch);
  std::fwrite(line.data(), 1, line.size(), S().file);
  std::fflush(S().file);
}

uint32_t ThreadId() {
#ifdef _WIN32
  thread_local uint32_t id = GetCurrentThreadId();
#else
  thread_local uint32_t id = uint32_t(gettid());
#endif
  return id;
}

std::string_view LevelName(LogLevel level) {
  switch (level) {
    case LogLevel::kDebug: return "debug";
    case LogLevel::kInfo: return "info";
    case LogLevel::kWarn: return "warning";
    case LogLevel::kError: return "error";
    default: return "off";
  }
}

LogLevel ParseLevel(std::string_view name) {
  if (name == "trace" || name == "debug") return LogLevel::kDebug;
  if (name == "warn" || name == "warning") return LogLevel::kWarn;
  if (name == "error" || name == "err") return LogLevel::kError;
  // Nothing of ours logs at critical.
  if (name == "critical" || name == "off") return LogLevel::kOff;
  return LogLevel::kInfo;
}

}  // namespace

void WriteLogLine(LogLevel level, std::string_view category, std::string_view text) {
  auto now = std::chrono::system_clock::now();
  std::time_t seconds = std::chrono::system_clock::to_time_t(now);
  auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()) % 1000;
  std::tm local{};
#ifdef _WIN32
  localtime_s(&local, &seconds);
#else
  localtime_r(&seconds, &local);
#endif
  std::string line =
      std::format("[{:04}-{:02}-{:02} {:02}:{:02}:{:02}.{:03}] [{}] [{}] [t{}] {}\n",
                  local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour,
                  local.tm_min, local.tm_sec, ms.count(), LevelName(level), category,
                  ThreadId(), text);
  std::unique_lock lock(S().mutex);
  if (!S().started) {
    S().early.emplace_back(level, std::move(line));
    return;
  }
  if (!S().file) {
    return;
  }
  if (!S().writer_running || S().exiting || level >= LogLevel::kError || !SBX_GET(log_async)) {
    WriteNow(lock, line);
    return;
  }
  S().room.wait(lock, [] { return S().queued.size() < kMaxQueued; });
  S().queued.push_back(std::move(line));
  S().wake.notify_one();
}

void FlushLog() {
  std::unique_lock lock(S().mutex);
  if (!S().file) {
    return;
  }
  std::vector<std::string> batch;
  batch.swap(S().queued);
  S().room.notify_all();
  std::lock_guard write(S().write_mutex);
  lock.unlock();
  WriteLines(batch);
  std::fflush(S().file);
}

void StartLogFile(const std::string& path, std::string_view level_name) {
  LogLevel level = ParseLevel(level_name);
  std::unique_lock lock(S().mutex);
  if (S().started) {
    return;
  }
  S().started = true;
  log_detail::min_level.store(int(level), std::memory_order_relaxed);
  if (level == LogLevel::kOff) {
    S().early.clear();
    return;
  }
  S().file = std::fopen(path.c_str(), "ab");
  if (!S().file) {
    std::fprintf(stderr, "Can't open the log file %s\n", path.c_str());
    S().early.clear();
    return;
  }
  for (const auto& [line_level, line] : S().early) {
    if (line_level >= level) {
      std::fwrite(line.data(), 1, line.size(), S().file);
    }
  }
  std::fflush(S().file);
  S().early.clear();
  S().early.shrink_to_fit();
  // The writer is never stopped: at exit the queue is written by the exit
  // handler, and lines after it by their callers.
  std::thread(WriterLoop).detach();
  S().writer_running = true;
  std::atexit([] {
    {
      std::lock_guard exit_lock(S().mutex);
      S().exiting = true;
    }
    FlushLog();
  });
}

void SetLogLevel(std::string_view level_name) {
  log_detail::min_level.store(int(ParseLevel(level_name)), std::memory_order_relaxed);
}

const std::string& LogLevelName() {
  return SBX_GET(log_level);
}

}  // namespace base
