// reach: file unused with native_shaders, native_gpu_defs
// What the renderer still takes from the SDK until ReXGlue is cut, and only
// with a flag off: the SDK's shader translator for microcode without a port
// (--native_shaders off, or --native_shaders_off), and the SDK's microcode
// analysis and draw state in the place of SBX's (--native_gpu_defs off,
// compared with SBX's). The cut removes this file; its declarations are at
// the callers, marked.

#include <cstring>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>

#include <rex/graphics/pipeline/shader/spirv.h>
#include <rex/graphics/pipeline/shader/spirv_translator.h>
#include <rex/graphics/register_file.h>
#include <rex/graphics/registers.h>
#include <rex/graphics/util/draw.h>
#include <rex/graphics/xenos.h>
#include <rex/string/buffer.h>

#include "base/log.h"
#include "base/settings.h"
#include "renderer/gpu_defs.h"
#include "renderer/microcode.h"
#include "renderer/shaders.h"

// The SDK's translator reads this GPU setting; empty here, so translated
// shaders aren't dumped.
std::string& FLAGS_dump_shaders_storage_() {
  static std::string dump_shaders;
  return dump_shaders;
}

namespace renderer {

namespace sdk = rex::graphics;

static_assert(sizeof(guest_gpu::RegisterFile) == sizeof(sdk::RegisterFile));

namespace {

const sdk::RegisterFile& SdkRegisters(const guest_gpu::RegisterFile& regs) {
  return *reinterpret_cast<const sdk::RegisterFile*>(&regs);
}

sdk::SpirvShaderTranslator::Features TranslatorFeatures(const ShaderFeatures& ours) {
  // Only what our device enables; the rest is off (no memory export, no
  // fragment shader interlock: render targets are ordinary attachments).
  sdk::SpirvShaderTranslator::Features features(false);
  features.spirv_version = spv::Spv_1_5;
  features.max_storage_buffer_range = ours.max_storage_buffer_range;
  features.full_draw_index_uint32 = true;
  features.clip_distance = ours.clip_distance;
  features.cull_distance = ours.cull_distance;
  features.image_view_format_swizzle = true;
  features.demote_to_helper_invocation = ours.demote_to_helper_invocation;
  return features;
}

struct ShaderKeyHash {
  size_t operator()(const std::pair<ShaderStage, uint64_t>& key) const {
    return size_t(key.second ^ uint64_t(key.first));
  }
};

}  // namespace

struct SdkShaders {
  explicit SdkShaders(const ShaderFeatures& features)
      : translator(TranslatorFeatures(features), false, false, false) {}
  sdk::SpirvShaderTranslator translator;
  rex::string::StringBuffer disassembly;
  std::unordered_map<std::pair<ShaderStage, uint64_t>, std::unique_ptr<sdk::SpirvShader>,
                     ShaderKeyHash>
      shaders;

  // Made on first use.
  sdk::SpirvShader* Analyzed(ShaderStage stage, const uint8_t* ucode, uint32_t size_bytes,
                             uint64_t hash) {
    auto& shader = shaders[{stage, hash}];
    if (!shader) {
      std::vector<uint32_t> words(size_bytes / 4);
      std::memcpy(words.data(), ucode, words.size() * 4);
      shader = std::make_unique<sdk::SpirvShader>(
          stage == ShaderStage::kVertex ? sdk::xenos::ShaderType::kVertex
                                        : sdk::xenos::ShaderType::kPixel,
          hash, words.data(), words.size(), std::endian::big);
      shader->AnalyzeUcode(disassembly);
    }
    return shader.get();
  }
};

SdkShaders* CreateSdkShaders(const ShaderFeatures& features) {
  return new SdkShaders(features);
}

void DestroySdkShaders(SdkShaders* shaders) {
  delete shaders;
}

MicrocodeInfo SdkMicrocodeInfo(SdkShaders& shaders, ShaderStage stage, const uint8_t* ucode,
                               uint32_t size_bytes, uint64_t hash) {
  sdk::SpirvShader* shader = shaders.Analyzed(stage, ucode, size_bytes, hash);
  MicrocodeInfo info;
  const auto& constants = shader->constant_register_map();
  for (uint32_t i = 0; i < 4; i++) {
    info.float_constants[i] = constants.float_bitmap[i];
  }
  for (uint32_t i = 0; i < 3; i++) {
    info.vertex_fetch_constants[i] = constants.vertex_fetch_bitmap[i];
  }
  for (const auto& binding : shader->vertex_bindings()) {
    info.vertex_strides.emplace_back(binding.fetch_constant, binding.stride_words);
  }
  info.writes_interpolators = shader->writes_interpolators();
  info.writes_color_targets = shader->writes_color_targets();
  info.register_bound = shader->register_static_address_bound();
  info.registers_indexed = shader->uses_register_dynamic_addressing();
  return info;
}

bool SdkTranslate(SdkShaders& shaders, ShaderStage stage, const uint8_t* ucode,
                  uint32_t size_bytes, uint64_t hash, uint32_t num_reg,
                  const ShaderCache::Interface& interface, TranslatedShader& result) {
  const char* stage_name = stage == ShaderStage::kVertex ? "vertex" : "pixel";
  sdk::SpirvShader* shader = shaders.Analyzed(stage, ucode, size_bytes, hash);
  uint32_t registers = shader->GetDynamicAddressableRegisterCount(num_reg);
  // As the SDK's pipeline cache sets it, minus centroid sampling and the
  // depth modes for now.
  sdk::SpirvShaderTranslator::Modification modification(
      stage == ShaderStage::kVertex
          ? shaders.translator.GetDefaultVertexShaderModification(registers)
          : shaders.translator.GetDefaultPixelShaderModification(registers));
  if (stage == ShaderStage::kVertex) {
    modification.vertex.interpolator_mask = interface.interpolator_mask;
    if (interface.rectangle_list) {
      modification.vertex.host_vertex_shader_type =
          sdk::Shader::HostVertexShaderType::kRectangleListAsTriangleStrip;
    }
  } else {
    modification.pixel.interpolator_mask = interface.interpolator_mask;
    if (interface.param_gen_interpolator < 16) {
      modification.pixel.param_gen_enable = 1;
      modification.pixel.param_gen_interpolator = interface.param_gen_interpolator;
      modification.pixel.param_gen_point = interface.param_gen_point;
    }
  }
  sdk::Shader::Translation* translation = shader->GetOrCreateTranslation(modification.value);
  if (!translation->is_translated() && !shaders.translator.TranslateAnalyzedShader(*translation)) {
    SBX_LOG_ERROR("renderer: couldn't translate {} shader {:016X}", stage_name, hash);
    return false;
  }
  if (!translation->is_valid()) {
    SBX_LOG_ERROR("renderer: {} shader {:016X} is invalid", stage_name, hash);
    return false;
  }
  const std::vector<uint8_t>& binary = translation->translated_binary();
  result.spirv.resize(binary.size() / 4);
  std::memcpy(result.spirv.data(), binary.data(), result.spirv.size() * 4);
  const auto& constants = shader->constant_register_map();
  for (uint32_t i = 0; i < 4; i++) {
    result.float_constants[i] = constants.float_bitmap[i];
  }
  for (uint32_t i = 0; i < 3; i++) {
    result.vertex_fetch_constants[i] = constants.vertex_fetch_bitmap[i];
  }
  // As the translator declares them: 1D and 2D as 2D arrays, 3D (or
  // stacked) as 3D, cube as cube.
  for (const auto& binding : shader->GetTextureBindingsAfterTranslation()) {
    gpu::ViewType view_type = gpu::ViewType::k2DArray;
    if (binding.dimension == sdk::xenos::FetchOpDimension::k3DOrStacked) {
      view_type = gpu::ViewType::k3D;
    } else if (binding.dimension == sdk::xenos::FetchOpDimension::kCube) {
      view_type = gpu::ViewType::kCube;
    }
    result.textures.push_back({binding.fetch_constant, view_type, bool(binding.is_signed)});
  }
  for (const auto& binding : shader->GetSamplerBindingsAfterTranslation()) {
    result.samplers.push_back({binding.fetch_constant, uint32_t(binding.mag_filter),
                               uint32_t(binding.min_filter), uint32_t(binding.mip_filter),
                               uint32_t(binding.aniso_filter)});
  }
  result.writes_color_targets = shader->writes_color_targets();
  for (const auto& binding : shader->vertex_bindings()) {
    result.vertex_strides.emplace_back(binding.fetch_constant, binding.stride_words);
  }
  return true;
}

guest_gpu::DepthControl SdkNormalizedDepthControl(const guest_gpu::RegisterFile& regs) {
  guest_gpu::DepthControl result;
  result.value = sdk::draw_util::GetNormalizedDepthControl(SdkRegisters(regs)).value;
  return result;
}

// The SDK reads its own half_pixel_offset cvar.
guest_gpu::HostViewport SdkHostViewport(const guest_gpu::RegisterFile& regs) {
  const sdk::reg::RB_DEPTHCONTROL sdk_depth =
      sdk::draw_util::GetNormalizedDepthControl(SdkRegisters(regs));
  sdk::draw_util::ViewportInfo info;
  sdk::draw_util::GetHostViewportInfo(SdkRegisters(regs), 1, 1, false, 8192, 8192, true,
                                      sdk_depth, false, false, false, info);
  guest_gpu::HostViewport result;
  for (uint32_t i = 0; i < 2; i++) {
    result.xy_offset[i] = info.xy_offset[i];
    result.xy_extent[i] = info.xy_extent[i];
  }
  result.z_min = info.z_min;
  result.z_max = info.z_max;
  for (uint32_t i = 0; i < 3; i++) {
    result.ndc_scale[i] = info.ndc_scale[i];
    result.ndc_offset[i] = info.ndc_offset[i];
  }
  return result;
}

void SdkPreferredFacePolygonOffset(const guest_gpu::RegisterFile& regs, bool primitive_polygonal,
                                   float& scale, float& offset) {
  sdk::draw_util::GetPreferredFacePolygonOffset(SdkRegisters(regs), primitive_polygonal, scale,
                                                offset);
}

uint32_t SdkNormalizedColorMask(const guest_gpu::RegisterFile& regs,
                                uint32_t pixel_shader_writes_color_targets) {
  return sdk::draw_util::GetNormalizedColorMask(SdkRegisters(regs),
                                                pixel_shader_writes_color_targets);
}

}  // namespace renderer
