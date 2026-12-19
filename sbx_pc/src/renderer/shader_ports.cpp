#include "renderer/shader_ports.h"

#include <cstring>
#include <unordered_map>

#include "renderer/game_shader_ports.h"
#include "renderer/port_spirv.h"

namespace renderer {

namespace {

uint32_t Word(const uint8_t* ucode, uint32_t index) {
  const uint8_t* p = ucode + size_t(index) * 4;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

int32_t SignExtend(uint32_t value, int bits) {
  return int32_t(value << (32 - bits)) >> (32 - bits);
}

// The ports' specialization constants (tools/shader_port/ucode_to_glsl.py).
constexpr uint32_t kSpecInterpolatorMask = 0;   // pixel
constexpr uint32_t kSpecParamGenRegister = 1;   // pixel; -1 for none
constexpr uint32_t kSpecRectangleList = 2;      // vertex
constexpr uint32_t kSpecVertexFetches = 100;    // vertex: 10 a fetch, from 100 (7 used)
// The hand-written post effects' sample counts (shaders/post).
constexpr uint32_t kSpecMotionBlurQuality = 10;  // pixel
constexpr uint32_t kSpecBloomQuality = 11;       // pixel
constexpr uint32_t kSpecDofQuality = 12;         // pixel
// The material shaders' shadow map filtering (shaders/materials/common.glsl).
constexpr uint32_t kSpecShadowFilter = 13;  // pixel
// Pixel, set per pipeline (passes_pipelines.cpp), not here: XE_NO_ALPHA_TEST.
constexpr uint32_t kSpecNoAlphaTest = 902;

}  // namespace

uint32_t GamePortCount() { return uint32_t(std::size(kGamePorts)); }

bool MatchVertexFetches(const GamePort& port, const uint8_t* ucode, uint32_t size_bytes,
                        std::array<uint16_t, 16>& instructions) {
  if (port.microcode_words * 4 != size_bytes) {
    return false;
  }
  // What the game patches (PatchVertexShader, device_draws.cpp): the fetch
  // constant and the prefetch count; the format, the mini-fetch bit and where
  // each component comes from (but not which ones are written).
  constexpr uint32_t kPatched0 = 0x3FF00000, kPatched1 = 0x7FFFFFFF;
  auto written = [](uint32_t word_1) {
    uint32_t mask = 0;
    for (uint32_t c = 0; c < 4; c++) {
      mask |= uint32_t(((word_1 >> (3 * c)) & 7) != 7) << c;
    }
    return mask;
  };
  uint32_t taken = 0;
  for (uint32_t i = 0; i < port.vertex_fetch_count; i++) {
    const auto& file = port.vertex_fetch_words[i];
    uint32_t k = 0;
    for (; k < port.vertex_fetch_count; k++) {
      const uint32_t at = port.vertex_fetches[k] * 3u;
      const uint32_t w0 = Word(ucode, at), w1 = Word(ucode, at + 1);
      if (!((taken >> k) & 1) && ((w0 ^ file[0]) & ~kPatched0) == 0 &&
          ((w1 ^ file[1]) & ~kPatched1) == 0 && written(w1) == written(file[1])) {
        break;
      }
    }
    if (k == port.vertex_fetch_count) {
      return false;
    }
    taken |= 1u << k;
    instructions[i] = port.vertex_fetches[k];
  }
  // The rest of the microcode, with the fetches as the table's hash has them.
  std::vector<uint8_t> original(ucode, ucode + size_bytes);
  auto put = [&](uint32_t word, uint32_t value) {
    uint8_t* p = original.data() + size_t(word) * 4;
    p[0] = uint8_t(value >> 24);
    p[1] = uint8_t(value >> 16);
    p[2] = uint8_t(value >> 8);
    p[3] = uint8_t(value);
  };
  for (uint32_t i = 0; i < port.vertex_fetch_count; i++) {
    const uint32_t at = port.vertex_fetches[i] * 3u;
    put(at, port.vertex_fetch_words[i][0] & ~(0x7Fu << 20));
    put(at + 1, port.vertex_fetch_words[i][1] & ~(0x3FFFFu << 12));
    put(at + 2, 0);
  }
  return MicrocodeHash(original.data(), size_bytes) == port.hash;
}

const GamePort* FindGamePort(ShaderStage stage, const uint8_t* ucode, uint32_t size_bytes,
                             uint64_t hash) {
  for (const GamePort& port : kGamePorts) {
    if (port.stage != stage || port.microcode_words * 4 != size_bytes) {
      continue;
    }
    std::array<uint16_t, 16> instructions;
    if (stage == ShaderStage::kPixel ? port.hash == hash
                                     : MatchVertexFetches(port, ucode, size_bytes, instructions)) {
      return &port;
    }
  }
  return nullptr;
}

bool MakeFromPort(const GamePort& port, const uint8_t* ucode, uint32_t size_bytes,
                  uint32_t interpolator_mask, uint32_t param_gen_interpolator,
                  bool rectangle_list, TranslatedShader& shader,
                  const PostQuality& post_quality) {
  PortSpecialization specialization;
  specialization.vertex = port.stage == ShaderStage::kVertex;
  specialization.interpolator_mask = interpolator_mask & 0xFFFF;
  auto& constants = specialization.constants;
  if (specialization.vertex) {
    constants.push_back({kSpecRectangleList, rectangle_list ? 1u : 0u});
    // Each vertex fetch's fields as the game patched them.
    std::array<uint16_t, 16> instructions;
    if (!MatchVertexFetches(port, ucode, size_bytes, instructions)) {
      return false;
    }
    for (uint32_t i = 0; i < port.vertex_fetch_count; i++) {
      uint32_t at = instructions[i] * 3u;
      uint32_t w0 = Word(ucode, at), w1 = Word(ucode, at + 1), w2 = Word(ucode, at + 2);
      uint32_t fetch_constant = ((w0 >> 20) & 31) * 3 + ((w0 >> 25) & 3);
      uint32_t flags = ((w1 >> 12) & 1)          // signed
                       | ((w1 >> 13) & 1) << 1   // integer
                       | ((w1 >> 14) & 1) << 2   // signed values have no zero
                       | ((w1 >> 15) & 1) << 3;  // the index is rounded
      uint32_t base = kSpecVertexFetches + 10 * i;
      constants.push_back({base + 0, fetch_constant});
      constants.push_back({base + 1, uint32_t(SignExtend((w2 >> 8) & 0x7FFFFF, 23))});
      constants.push_back({base + 2, w2 & 0xFF});
      constants.push_back({base + 3, (w1 >> 16) & 63});
      constants.push_back({base + 4, flags});
      constants.push_back({base + 5, uint32_t(SignExtend((w1 >> 24) & 63, 6))});
      // Where the attribute's components come from: the patched swizzle, put
      // in the order of the file's, which the port applies itself. 4 is 0.
      uint32_t swizzle = 4u | 4u << 3 | 4u << 6 | 4u << 9;
      for (uint32_t c = 0; c < 4; c++) {
        const uint32_t from = (port.vertex_fetch_words[i][1] >> (3 * c)) & 7;
        if (from < 4) {
          swizzle = (swizzle & ~(7u << (3 * from))) | ((w1 >> (3 * c)) & 7) << (3 * from);
        }
      }
      constants.push_back({base + 6, swizzle});
    }
  } else {
    constants.push_back({kSpecInterpolatorMask, specialization.interpolator_mask});
    constants.push_back({kSpecParamGenRegister,
                         param_gen_interpolator < 16 ? param_gen_interpolator : 0xFFFFFFFFu});
    constants.push_back({kSpecMotionBlurQuality, post_quality.motion_blur});
    constants.push_back({kSpecBloomQuality, post_quality.bloom});
    constants.push_back({kSpecDofQuality, post_quality.dof});
    constants.push_back({kSpecShadowFilter, post_quality.shadow_filter ? 1u : 0u});
  }
  shader.spirv = SpecializePort(port.spirv, port.spirv_words, specialization);
  if (shader.spirv.empty()) {
    return false;
  }
  shader.alpha_test_constant =
      !specialization.vertex && HasSpecId(shader.spirv, kSpecNoAlphaTest);
  shader.textures.clear();
  for (uint32_t i = 0; i < port.texture_count; i++) {
    const GamePortTexture& t = port.textures[i];
    shader.textures.push_back({t.fetch_constant,
                               t.cube ? gpu::ViewType::kCube : gpu::ViewType::k2DArray,
                               t.is_signed});
  }
  shader.samplers.clear();
  for (uint32_t i = 0; i < port.sampler_count; i++) {
    const GamePortSampler& s = port.samplers[i];
    shader.samplers.push_back(
        {s.fetch_constant, s.mag_filter, s.min_filter, s.mip_filter, s.aniso_filter});
  }
  return true;
}

}  // namespace renderer
