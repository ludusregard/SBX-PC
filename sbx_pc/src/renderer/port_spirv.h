// Fits a ported game shader's SPIR-V to a draw by patching a copy: its
// specialization constants and interpolator locations. The pipeline then
// needs no VkSpecializationInfo.

#pragma once

#include <cstdint>
#include <utility>
#include <vector>

namespace renderer {

struct PortSpecialization {
  // (SpecId, value): a bool constant is true when its value isn't 0.
  std::vector<std::pair<uint32_t, uint32_t>> constants;
  // Interpolators both stages use, a bit each. One in the mask goes to its
  // index among the mask's bits (the translator's locations); one outside
  // it goes to 16 + n, unused.
  uint32_t interpolator_mask = 0;
  // Patch the vertex shader's outputs, else the pixel shader's inputs.
  bool vertex = false;
};

// Empty if the SPIR-V can't be read.
std::vector<uint32_t> SpecializePort(const uint32_t* spirv, size_t word_count,
                                     const PortSpecialization& specialization);

// Whether the SPIR-V has a specialization constant with this SpecId.
bool HasSpecId(const std::vector<uint32_t>& spirv, uint32_t spec_id);

}  // namespace renderer
