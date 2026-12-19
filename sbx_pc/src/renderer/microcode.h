// What a game shader's microcode reads and writes, for binding its port and
// connecting a vertex shader to a pixel shader: the constants it reads, its
// vertex fetches, the registers it uses, and its exports.

#pragma once

#include <array>
#include <cstdint>
#include <utility>
#include <vector>

#include "renderer/gpu_defs.h"

namespace renderer {

struct MicrocodeInfo {
  // A bit per float constant read (c0-c255); all of them when one is read
  // through an address register.
  std::array<uint64_t, 4> float_constants{};
  // A bit per vertex fetch constant read (0-95).
  std::array<uint32_t, 3> vertex_fetch_constants{};
  // Each vertex buffer fetched from (fetch constant, stride in words), in
  // order of first use.
  std::vector<std::pair<uint32_t, uint32_t>> vertex_strides;
  // Bits per export written: interpolators (vertex shaders), color targets
  // (pixel shaders).
  uint32_t writes_interpolators = 0;
  uint32_t writes_color_targets = 0;
  // One past the highest temporary register named directly, and whether any
  // is indexed (then SQ_PROGRAM_CNTL's count matters).
  uint32_t register_bound = 0;
  bool registers_indexed = false;
};

// Big-endian microcode.
MicrocodeInfo AnalyzeMicrocode(bool pixel_shader, const uint8_t* ucode, uint32_t size_bytes);

// The interpolators a pixel shader takes from the vertex shader, and in
// param_gen the one PsParamGen writes (UINT32_MAX: none).
uint32_t PixelShaderInterpolatorMask(const MicrocodeInfo& pixel_shader,
                                     guest_gpu::ProgramControl program_control,
                                     guest_gpu::ContextMisc context_misc, uint32_t& param_gen);

}  // namespace renderer
