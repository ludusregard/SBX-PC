// The game's shaders ported to GLSL (src/renderer/shaders/game, made by
// tools/shader_port; docs/shaders.md): lookup by microcode and fitting a
// port to a draw. Descriptors are in the translator's order.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "renderer/shaders.h"

namespace renderer {

struct GamePortTexture {
  uint32_t fetch_constant;
  bool cube;  // else a 2D array (1D and 2D textures)
  bool is_signed;
};

struct GamePortSampler {
  uint32_t fetch_constant;
  uint32_t mag_filter, min_filter, mip_filter, aniso_filter;
};

struct GamePort {
  ShaderStage stage;
  // Pixel: MicrocodeHash. Vertex: the file's microcode hashed with each
  // vertex fetch's layout (its fetch constant, format, stride and offset)
  // zeroed, since the game patches the fetches for the vertex declaration in
  // use.
  uint64_t hash;
  uint32_t microcode_words;
  const uint32_t* spirv;
  size_t spirv_words;
  const char* found_in;  // where tools/shader_port found it first
  // Instruction indices (words 3n to 3n+2 of the microcode).
  std::array<uint16_t, 16> vertex_fetches;
  uint32_t vertex_fetch_count;
  // Each vertex fetch's first two words as in the file.
  std::array<std::array<uint32_t, 2>, 16> vertex_fetch_words;
  std::array<GamePortTexture, 32> textures;
  uint32_t texture_count;
  std::array<GamePortSampler, 16> samplers;
  uint32_t sampler_count;
};

// Big-endian microcode. Null if no port.
const GamePort* FindGamePort(ShaderStage stage, const uint8_t* ucode, uint32_t size_bytes,
                             uint64_t hash);

// For each of the port's vertex fetches, the patched microcode's instruction
// that does it: the game sorts the fetches, so they can change places. False
// if the microcode isn't the port's.
bool MatchVertexFetches(const GamePort& port, const uint8_t* ucode, uint32_t size_bytes,
                        std::array<uint16_t, 16>& instructions);

// Sample multipliers for the hand-written post effects (1: the game's), and
// the shadow map's filtering (--shadow_quality 2x or 4x).
struct PostQuality {
  uint32_t motion_blur = 1;
  uint32_t bloom = 1;
  uint32_t dof = 1;
  bool shadow_filter = false;
};

// The port's SPIR-V fitted to a draw, with vertex fetch fields from the
// patched microcode. False if it can't be made.
bool MakeFromPort(const GamePort& port, const uint8_t* ucode, uint32_t size_bytes,
                  uint32_t interpolator_mask, uint32_t param_gen_interpolator,
                  bool rectangle_list, TranslatedShader& shader,
                  const PostQuality& post_quality = {});

uint32_t GamePortCount();

}  // namespace renderer
