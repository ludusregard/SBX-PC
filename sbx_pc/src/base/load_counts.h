// What the game's loads did, counted for the renderer's hitch log
// (--log_hitches, renderer/hitch_log.cpp), which takes the counts each
// frame. Any thread; nothing is counted while the log is off.

#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

namespace base::load_counts {

inline std::atomic<bool> g_on{false};
inline std::atomic<uint32_t> g_files{0};
inline std::atomic<uint64_t> g_file_bytes{0};
inline std::atomic<uint64_t> g_file_wait_us{0};    // the loader thread's reads
inline std::atomic<uint64_t> g_callback_us{0};     // the requests' callbacks
inline std::atomic<uint64_t> g_idle_wait_us{0};    // the game waiting for its loads
inline std::atomic<uint32_t> g_sound_banks{0};

inline bool On() { return g_on.load(std::memory_order_relaxed); }

inline uint64_t Microseconds(std::chrono::steady_clock::duration time) {
  return uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(time).count());
}

// An archive request delivered.
inline void AddFile(uint64_t bytes, double read_ms, double callback_ms) {
  if (On()) {
    g_files.fetch_add(1, std::memory_order_relaxed);
    g_file_bytes.fetch_add(bytes, std::memory_order_relaxed);
    g_file_wait_us.fetch_add(uint64_t(read_ms * 1000.0), std::memory_order_relaxed);
    g_callback_us.fetch_add(uint64_t(callback_ms * 1000.0), std::memory_order_relaxed);
  }
}

}  // namespace base::load_counts
