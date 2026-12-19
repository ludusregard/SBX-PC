// Diagnostics: time a frame spent on occasional work (texture loads, shader
// and pipeline creation, guest memory copied for the GPU). Render thread
// only; logged (the long frame and hitch lines) and reset each present.

#pragma once

#include <chrono>
#include <cstdint>

#include "base/log.h"

namespace renderer {

struct FrameCosts {
  int64_t texture_ns = 0;
  uint32_t textures = 0;
  uint64_t texture_bytes = 0;
  int64_t hash_ns = 0;  // hashing textures' memory (first loads and rechecks)
  int64_t mark_ns = 0;  // marking textures memcpy wrote
  int64_t shader_ns = 0;
  uint32_t shaders = 0;
  int64_t pipeline_ns = 0;
  uint32_t pipelines = 0;
  uint32_t texture_creates = 0;   // GPU textures made
  int64_t redraw_ns = 0;          // texture library redraws taken (read, unless read ahead)
  uint32_t redraws = 0;
  uint64_t mirror_bytes = 0;      // guest memory copied into the mirrors
  uint64_t mirror_gpu_bytes = 0;  // mirror ranges copied to GPU memory
  uint32_t mirror_gpu_copies = 0;
};

inline FrameCosts g_frame_costs;

// Times only when info logging is on (nothing else reads it).
class ScopedCost {
 public:
  explicit ScopedCost(int64_t& ns) : ns_(ns), timed_(base::InfoLogEnabled()) {
    if (timed_) {
      start_ = std::chrono::steady_clock::now();
    }
  }
  ~ScopedCost() {
    if (timed_) {
      ns_ += std::chrono::duration_cast<std::chrono::nanoseconds>(
                 std::chrono::steady_clock::now() - start_)
                 .count();
    }
  }

 private:
  int64_t& ns_;
  bool timed_;
  std::chrono::steady_clock::time_point start_;
};

}  // namespace renderer
