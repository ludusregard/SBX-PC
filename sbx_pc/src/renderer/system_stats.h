// CPU, memory and GPU load for the F3 overlay. GPU details from NVML
// (NVIDIA only); our video memory from DXGI on Windows. Sampled twice a
// second on its own thread.

#pragma once

#include <cstdint>
#include <string>

namespace renderer::system_stats {

struct Stats {
  bool valid = false;  // at least one sample taken
  // Busy share of all cores, machine and ours (-1: unknown).
  std::string cpu_name;
  uint32_t cpu_threads = 0;
  float cpu_system = -1, cpu_process = -1;
  // Bytes (0: unknown).
  uint64_t ram_total = 0, ram_used = 0, ram_process = 0;
  // NVML only (-1 or 0: unknown).
  std::string gpu_name;
  float gpu_load = -1, gpu_memory_load = -1;
  int gpu_temperature = -1;  // Celsius
  uint32_t gpu_clock = 0, memory_clock = 0;  // MHz
  float gpu_power = -1;                      // watts
  int fan = -1;                              // percent
  uint64_t vram_total = 0, vram_used = 0;    // the whole GPU's
  uint64_t vram_process = 0, vram_budget = 0;  // ours, and what Windows lets us have
};

// Any thread. The sampler starts on the first call.
Stats Get();

}  // namespace renderer::system_stats
