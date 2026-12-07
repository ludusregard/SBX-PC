// The D3D12 back end's shaders: the renderer's SPIR-V as HLSL through
// SPIRV-Cross, then compiled by DXC. Uniform buffers become ByteAddressBuffers,
// push constants b0, base vertex/instance b1, and Y is flipped in the vertex
// shader. See docs/renderer.md.

#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace renderer::gpu::d3d {

// A resource the shader declares, by the register it's in.
enum class ResourceKind : uint32_t {
  kTexture,              // t
  kSampler,              // s
  kCombined,             // t and s
  kStorageTexture,       // u
  kUniformBuffer,        // t: a read-only raw buffer
  kStorageBufferRead,    // t
  kStorageBufferWrite,   // u
};

struct ShaderResource {
  uint32_t set = 0, binding = 0;
  ResourceKind kind = ResourceKind::kTexture;
  uint32_t count = 1;  // array size; 0: unsized
};

struct HlslShader {
  std::string source;  // empty if the shader couldn't be translated
  std::string error;
  uint32_t stage = 0;  // gpu::ShaderStageBits
  std::vector<ShaderResource> resources;
  uint32_t push_constant_size = 0;  // bytes, b0
  bool vertex_info = false;         // reads the base vertex or instance (b1)
};

HlslShader SpirvToHlsl(const uint32_t* spirv, size_t words, uint32_t stage, uint32_t shader_model);

// A pixel shader's HLSL with its inputs declared exactly as the vertex
// shader's outputs, so both sides' registers match as D3D requires. An
// input no output writes reads 0. Unchanged if either struct isn't found.
std::string LinkPixelInputs(const std::string& pixel, const std::string& vertex);

// D3D has no wide lines: a geometry shader (DXC, gs_6_0) drawing each of the
// vertex shader's lines as a quad `width` pixels wide over a target of
// `target` pixels. Empty if the vertex shader's output struct isn't found.
std::string WideLineGeometryShader(const std::string& vertex, float width, const float target[2]);

// The DXC or FXC target for a stage ("vs_6_0", "ps_5_0").
std::string ShaderProfile(uint32_t stage, uint32_t shader_model);

// Defines for the specialization constants (SPIRV_CROSS_CONSTANT_ID_n).
struct Define {
  std::string name, value;
};
// SPIRV-Cross's defines for specialization constants (id, value pairs). A
// float constant's value, its bits, is written as a float literal (the SPIR-V
// says which constants are floats): HLSL would take the bits' integer.
std::vector<Define> SpecializationDefines(const uint32_t* ids_and_values, size_t count,
                                          std::span<const uint32_t> spirv);

}  // namespace renderer::gpu::d3d
