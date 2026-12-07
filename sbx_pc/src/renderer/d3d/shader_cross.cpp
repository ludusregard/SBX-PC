#include "renderer/d3d/shader_cross.h"

#include "renderer/gpu/gpu.h"

#include <spirv_hlsl.hpp>

#include <fmt/format.h>

#include <bit>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace renderer::gpu::d3d {
namespace {

spv::ExecutionModel ModelOf(uint32_t stage) {
  if (stage & kStageVertex) {
    return spv::ExecutionModelVertex;
  }
  if (stage & kStagePixel) {
    return spv::ExecutionModelFragment;
  }
  return spv::ExecutionModelGLCompute;
}

uint32_t ArrayCount(const spirv_cross::SPIRType& type) {
  if (type.array.empty()) {
    return 1;
  }
  return type.array_size_literal[0] ? type.array[0] : 0;
}

// Moves the SV_Position member to the top of `name` (SPIRV_Cross_Output or
// SPIRV_Cross_Input).
std::string PositionFirst(const std::string& source, const char* name) {
  const std::string head = std::string("struct ") + name + "\n{\n";
  const size_t begin = source.find(head);
  if (begin == std::string::npos) {
    return source;
  }
  const size_t body = begin + head.size();
  const size_t end = source.find("};", body);
  const size_t at = source.find(": SV_Position;", body);
  if (end == std::string::npos || at == std::string::npos || at > end) {
    return source;
  }
  const size_t line_begin = source.rfind('\n', at) + 1;
  const size_t line_end = source.find('\n', at) + 1;
  std::string result = source;
  const std::string line = result.substr(line_begin, line_end - line_begin);
  result.erase(line_begin, line_end - line_begin);
  result.insert(body, line);
  return result;
}

struct Member {
  std::string modifiers, type, name, semantic;  // semantic: the name without its index
  uint32_t index = 0, count = 1;                // the semantic's index; array size
};

// The members of `struct <name> { ... };` in SPIRV-Cross's output.
bool FindStruct(const std::string& source, const std::string& name, std::vector<Member>& members,
                size_t& begin, size_t& end) {
  const std::string head = "struct " + name + "\n{\n";
  begin = source.find(head);
  if (begin == std::string::npos) {
    return false;
  }
  end = source.find("};", begin);
  if (end == std::string::npos) {
    return false;
  }
  end += 2;
  // Each member's line: [modifiers] type name[count] : SEMANTICn;
  std::istringstream body(source.substr(begin + head.size(), end - begin - head.size()));
  std::string line;
  while (std::getline(body, line)) {
    const size_t colon = line.rfind(':');
    const size_t semi = line.rfind(';');
    if (colon == std::string::npos || semi == std::string::npos || semi < colon) {
      continue;
    }
    std::istringstream left(line.substr(0, colon));
    std::vector<std::string> words;
    for (std::string word; left >> word;) {
      words.push_back(word);
    }
    std::istringstream right(line.substr(colon + 1, semi - colon - 1));
    std::string semantic;
    right >> semantic;
    if (words.size() < 2 || semantic.empty()) {
      continue;
    }
    Member& member = members.emplace_back();
    std::string name = words.back();
    if (const size_t bracket = name.find('['); bracket != std::string::npos) {
      member.count = uint32_t(std::strtoul(name.c_str() + bracket + 1, nullptr, 10));
      name.resize(bracket);
    }
    member.name = name;
    member.type = words[words.size() - 2];
    for (size_t i = 0; i + 2 < words.size(); i++) {
      member.modifiers += words[i] + " ";
    }
    size_t digits = semantic.size();
    while (digits > 0 && std::isdigit(static_cast<unsigned char>(semantic[digits - 1]))) {
      digits--;
    }
    member.semantic = semantic.substr(0, digits);
    member.index = digits < semantic.size()
                       ? uint32_t(std::strtoul(semantic.c_str() + digits, nullptr, 10))
                       : 0;
  }
  return true;
}

bool IsRasterizerValue(const std::string& semantic) {
  return semantic == "SV_IsFrontFace" || semantic == "SV_SampleIndex" ||
         semantic == "SV_PrimitiveID" || semantic == "SV_Coverage" ||
         semantic == "SV_InnerCoverage";
}

std::string Semantic(const Member& member) {
  // SV_ values are written without an index when it's 0 (SV_Position).
  if (member.semantic.rfind("SV_", 0) == 0 && member.index == 0 &&
      member.semantic != "SV_ClipDistance" && member.semantic != "SV_CullDistance" &&
      member.semantic != "SV_Target") {
    return member.semantic;
  }
  return member.semantic + std::to_string(member.index);
}

}  // namespace

HlslShader SpirvToHlsl(const uint32_t* spirv, size_t words, uint32_t stage,
                       uint32_t shader_model) {
  HlslShader result;
  result.stage = stage;
  try {
    spirv_cross::CompilerHLSL compiler(spirv, words);
    const spv::ExecutionModel model = ModelOf(stage);
    spirv_cross::ShaderResources resources = compiler.get_shader_resources();
    auto add = [&](const spirv_cross::Resource& resource, ResourceKind kind) {
      ShaderResource& entry = result.resources.emplace_back();
      entry.set = compiler.get_decoration(resource.id, spv::DecorationDescriptorSet);
      entry.binding = compiler.get_decoration(resource.id, spv::DecorationBinding);
      entry.kind = kind;
      entry.count = ArrayCount(compiler.get_type(resource.type_id));
    };
    // As read-only storage buffers, SPIRV-Cross declares a ByteAddressBuffer.
    for (const spirv_cross::Resource& resource : resources.uniform_buffers) {
      const uint32_t block = resource.base_type_id;
      compiler.unset_decoration(block, spv::DecorationBlock);
      compiler.set_decoration(block, spv::DecorationBufferBlock);
      const spirv_cross::SPIRType& type = compiler.get_type(block);
      for (uint32_t member = 0; member < uint32_t(type.member_types.size()); member++) {
        compiler.set_member_decoration(block, member, spv::DecorationNonWritable);
      }
      compiler.set_decoration(resource.id, spv::DecorationNonWritable);
      add(resource, ResourceKind::kUniformBuffer);
    }
    for (const spirv_cross::Resource& resource : resources.storage_buffers) {
      const spirv_cross::Bitset flags = compiler.get_buffer_block_flags(resource.id);
      add(resource, flags.get(spv::DecorationNonWritable) ? ResourceKind::kStorageBufferRead
                                                          : ResourceKind::kStorageBufferWrite);
    }
    for (const spirv_cross::Resource& resource : resources.separate_images) {
      add(resource, ResourceKind::kTexture);
    }
    for (const spirv_cross::Resource& resource : resources.separate_samplers) {
      add(resource, ResourceKind::kSampler);
    }
    for (const spirv_cross::Resource& resource : resources.sampled_images) {
      add(resource, ResourceKind::kCombined);
    }
    for (const spirv_cross::Resource& resource : resources.storage_images) {
      add(resource, ResourceKind::kStorageTexture);
    }
    for (const spirv_cross::Resource& resource : resources.push_constant_buffers) {
      result.push_constant_size = uint32_t(
          compiler.get_declared_struct_size(compiler.get_type(resource.base_type_id)));
    }

    // Registers: the binding in its set's space.
    if (shader_model >= 51) {
      for (const ShaderResource& entry : result.resources) {
        spirv_cross::HLSLResourceBinding binding;
        binding.stage = model;
        binding.desc_set = entry.set;
        binding.binding = entry.binding;
        binding.srv = binding.uav = binding.sampler = binding.cbv = {entry.set, entry.binding};
        compiler.add_hlsl_resource_binding(binding);
      }
    }
    spirv_cross::HLSLResourceBinding push;
    push.stage = model;
    push.desc_set = spirv_cross::ResourceBindingPushConstantDescriptorSet;
    push.binding = spirv_cross::ResourceBindingPushConstantBinding;
    push.cbv = {0, 0};
    compiler.add_hlsl_resource_binding(push);

    spirv_cross::CompilerHLSL::Options options;
    options.shader_model = shader_model;
    // gl_VertexIndex and gl_InstanceIndex count from the draw's first
    // vertex and instance, which D3D's SV_VertexID and SV_InstanceID don't:
    // the back end draws from 0 and gives them in b1.
    options.support_nonzero_base_vertex_base_instance = true;
    compiler.set_hlsl_options(options);
    spirv_cross::CompilerGLSL::Options common = compiler.get_common_options();
    common.vertex.flip_vert_y = true;
    compiler.set_common_options(common);
    result.source = compiler.compile();
    // D3D wants the position in the same register on both sides, and DXC
    // places it by declaration order.
    if (stage & kStageVertex) {
      result.source = PositionFirst(result.source, "SPIRV_Cross_Output");
    } else if (stage & kStagePixel) {
      result.source = PositionFirst(result.source, "SPIRV_Cross_Input");
    }
    // SPIRV-Cross leaves SPIRV_Cross_VertexInfo's register to the compiler.
    const std::string vertex_info = "cbuffer SPIRV_Cross_VertexInfo";
    if (size_t at = result.source.find(vertex_info); at != std::string::npos) {
      result.source.insert(at + vertex_info.size(),
                           shader_model >= 51 ? " : register(b1, space0)" : " : register(b1)");
      result.vertex_info = true;
    }
  } catch (const std::exception& error) {
    result.source.clear();
    result.error = error.what();
  }
  return result;
}

std::string LinkPixelInputs(const std::string& pixel, const std::string& vertex) {
  std::vector<Member> outputs, inputs;
  size_t vs_begin, vs_end, ps_begin, ps_end;
  if (!FindStruct(vertex, "SPIRV_Cross_Output", outputs, vs_begin, vs_end) ||
      !FindStruct(pixel, "SPIRV_Cross_Input", inputs, ps_begin, ps_end)) {
    return pixel;
  }
  std::string body = "struct SPIRV_Cross_Input\n{\n";
  std::vector<std::pair<std::string, std::string>> renames;  // input name, expression
  std::vector<std::string> dropped;
  std::vector<bool> used(inputs.size(), false);
  for (size_t o = 0; o < outputs.size(); o++) {
    const Member& output = outputs[o];
    std::string name = "_vs_" + std::to_string(o);
    std::string modifiers;
    for (size_t i = 0; i < inputs.size(); i++) {
      const Member& input = inputs[i];
      if (input.semantic != output.semantic || input.index < output.index ||
          input.index >= output.index + output.count) {
        continue;
      }
      used[i] = true;
      modifiers = input.modifiers;
      if (output.count == 1 && input.count == 1) {
        name = input.name;  // nothing to rename
      } else if (input.count == 1) {
        renames.push_back(
            {input.name, name + "[" + std::to_string(input.index - output.index) + "]"});
      } else if (input.index == output.index && input.count == output.count) {
        renames.push_back({input.name, name});
      } else {
        dropped.push_back(input.name);  // a part of an array: not seen in our shaders
      }
    }
    if (modifiers.empty() && output.type.rfind("float", 0) != 0 &&
        output.type.rfind("half", 0) != 0) {
      modifiers = "nointerpolation ";  // integers aren't interpolated
    }
    body += "    " + modifiers + output.type + " " + name +
            (output.count > 1 ? "[" + std::to_string(output.count) + "]" : std::string()) + " : " +
            Semantic(output) + ";\n";
  }
  for (size_t i = 0; i < inputs.size(); i++) {
    if (used[i]) {
      continue;
    }
    const Member& input = inputs[i];
    if (IsRasterizerValue(input.semantic)) {
      body += "    " + input.modifiers + input.type + " " + input.name +
              (input.count > 1 ? "[" + std::to_string(input.count) + "]" : std::string()) +
              " : " + Semantic(input) + ";\n";
    } else {
      dropped.push_back(input.name);  // not written: reads 0 (undefined on Vulkan)
    }
  }
  body += "};";
  std::string result = pixel.substr(0, ps_begin) + body + pixel.substr(ps_end);
  // `stage_input.<name>` as a whole word (_97 isn't _977).
  auto find_use = [&](const std::string& name, size_t from) {
    const std::string use = "stage_input." + name;
    for (size_t at = result.find(use, from); at != std::string::npos;
         at = result.find(use, at + 1)) {
      const size_t after = at + use.size();
      if (after >= result.size() ||
          !(std::isalnum(static_cast<unsigned char>(result[after])) || result[after] == '_')) {
        return at;
      }
    }
    return std::string::npos;
  };
  for (const auto& [from, to] : renames) {
    for (size_t at = find_use(from, 0); at != std::string::npos; at = find_use(from, at)) {
      result.replace(at, std::string("stage_input." + from).size(), "stage_input." + to);
    }
  }
  for (const std::string& name : dropped) {
    for (size_t at = find_use(name, 0); at != std::string::npos; at = find_use(name, 0)) {
      const size_t line_begin = result.rfind('\n', at) + 1;
      const size_t line_end = result.find('\n', at);
      result.erase(line_begin, line_end == std::string::npos ? std::string::npos
                                                            : line_end - line_begin + 1);
    }
  }
  return result;
}

std::string WideLineGeometryShader(const std::string& vertex, float width, const float target[2]) {
  std::vector<Member> outputs;
  size_t begin, end;
  if (!FindStruct(vertex, "SPIRV_Cross_Output", outputs, begin, end) || target[0] <= 0.0f ||
      target[1] <= 0.0f) {
    return {};
  }
  std::string position;
  for (const Member& output : outputs) {
    if (output.semantic == "SV_Position") {
      position = output.name;
    }
  }
  if (position.empty()) {
    return {};
  }
  // The quad's half width in clip space per axis: width / 2 pixels.
  const std::string half = fmt::format("float2({:.9g}, {:.9g})", width / target[0],
                                       width / target[1]);
  return vertex.substr(begin, end - begin) + fmt::format(R"(

[maxvertexcount(4)]
void main(line SPIRV_Cross_Output v[2], inout TriangleStream<SPIRV_Cross_Output> quad)
{{
    const float2 half_width = {0};
    float4 a = v[0].{1};
    float4 b = v[1].{1};
    // The line's direction in pixels, its normal back in clip space.
    float2 along = (b.xy / b.w - a.xy / a.w) / half_width;
    float length_along = length(along);
    float2 normal = length_along > 1e-6 ? float2(-along.y, along.x) / length_along : float2(0, 1);
    float2 offset = normal * half_width;
    SPIRV_Cross_Output o = v[0];
    o.{1} = float4(a.xy + offset * a.w, a.zw);
    quad.Append(o);
    o.{1} = float4(a.xy - offset * a.w, a.zw);
    quad.Append(o);
    o = v[1];
    o.{1} = float4(b.xy + offset * b.w, b.zw);
    quad.Append(o);
    o.{1} = float4(b.xy - offset * b.w, b.zw);
    quad.Append(o);
}}
)",
                                                          half, position);
}

std::string ShaderProfile(uint32_t stage, uint32_t shader_model) {
  const char* kind = (stage & kStageVertex) ? "vs" : (stage & kStagePixel) ? "ps" : "cs";
  return fmt::format("{}_{}_{}", kind, shader_model / 10, shader_model % 10);
}

std::vector<Define> SpecializationDefines(const uint32_t* ids_and_values, size_t count,
                                          std::span<const uint32_t> spirv) {
  // The SpecIds of float constants: OpDecorate SpecId (71, 1) on an
  // OpSpecConstant (50) whose type is an OpTypeFloat (22).
  std::unordered_map<uint32_t, uint32_t> spec_ids;  // result id -> SpecId
  std::unordered_set<uint32_t> float_types, float_spec_ids;
  std::vector<std::pair<uint32_t, uint32_t>> constants;  // type, result id
  for (size_t at = 5; at < spirv.size();) {
    const uint32_t words = spirv[at] >> 16, opcode = spirv[at] & 0xFFFF;
    if (words == 0 || at + words > spirv.size()) {
      break;
    }
    if (opcode == 71 && words >= 4 && spirv[at + 2] == 1) {
      spec_ids[spirv[at + 1]] = spirv[at + 3];
    } else if (opcode == 22 && words >= 2) {
      float_types.insert(spirv[at + 1]);
    } else if (opcode == 50 && words >= 3) {
      constants.emplace_back(spirv[at + 1], spirv[at + 2]);
    }
    at += words;
  }
  for (const auto& [type, id] : constants) {
    auto it = spec_ids.find(id);
    if (it != spec_ids.end() && float_types.count(type)) {
      float_spec_ids.insert(it->second);
    }
  }
  std::vector<Define> defines;
  for (size_t i = 0; i + 1 < count; i += 2) {
    const uint32_t id = ids_and_values[i], value = ids_and_values[i + 1];
    std::string text;
    if (float_spec_ids.count(id)) {
      const float f = std::bit_cast<float>(value);
      text = std::isfinite(f) ? fmt::format("{:.9g}", f) : fmt::format("asfloat({}u)", value);
    } else {
      text = fmt::format("{}", value);
    }
    defines.push_back({fmt::format("SPIRV_CROSS_CONSTANT_ID_{}", id), text});
  }
  return defines;
}

}  // namespace renderer::gpu::d3d
