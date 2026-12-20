// The graphics library's shader files, the vertex and pixel shader objects
// made from them, and the shader pair tables.

#pragma once

#include "game/guest_types.h"

namespace game {

using guest::i32_be;
using guest::u32_be;

// The microcode follows the header. A vertex shader's magic has some of
// its low 7 bits set.
struct ShaderFile {
  u32_be magic;
  u32_be header_bytes;
  u32_be code_bytes;
};

// ShaderFile::Parse's record.
struct ShaderRecord {
  u32_be file;
  u32_be object_bytes;  // The object's fields and the file's header.
  u32_be code;
  u32_be code_bytes;
};
GUEST_SIZE(ShaderRecord, 16);

// A vertex shader's file header, as copied after its object.
struct VertexShaderHeader {
  uint8_t unknown_0[20];
  u32_be info_offset;
};

struct VertexShaderInfo {
  u32_be program_control;  // GPU register 0x2180's bits (with the pixel shader's)
  u32_be context_misc;     // register 0x2181's bits
  uint8_t unknown_8[8];
  // Bits 0-18 must match the pixel shader's, else the outputs are remapped
  // to its inputs: 0-4 a register count, 5-9 the output count, 18 set: never
  // remapped.
  u32_be interpolators;
  u32_be unknown_20;
  u32_be fetch_offset;  // In words, after 10.
  u32_be fetch_count;
  // The fetch words follow, then a word per output, then the outputs' lists
  // of export instructions.
};
GUEST_SIZE(VertexShaderInfo, 32);
GUEST_OFFSET(VertexShaderInfo, interpolators, 16);

struct FetchConstant {
  u32_be words[3];
};

struct VertexShader {
  static constexpr uint32_t kFlags = 6;

  u32_be flags;  // | 0x100000 once VertexShader::Create made it.
  u32_be unknown_4;
  uint8_t unknown_8[12];
  u32_be unknown_20;
  i32_be unknown_24;
  u32_be unknown_28;
  // The stream strides (as the device's, a byte a stream) the code was
  // patched for.
  uint8_t patched_strides[16];
  u32_be code;
  uint8_t unknown_52[8];
  u32_be fetch_count;
  uint8_t unknown_64[4];
  u32_be fetches[32];
  FetchConstant constants[33];  // Each fetch's, from the microcode.
  // The file's header follows.
};
GUEST_SIZE(VertexShader, 592);
GUEST_OFFSET(VertexShader, patched_strides, 32);
GUEST_OFFSET(VertexShader, code, 48);
GUEST_OFFSET(VertexShader, fetch_count, 60);
GUEST_OFFSET(VertexShader, fetches, 68);
GUEST_OFFSET(VertexShader, constants, 196);

struct PixelShader {
  static constexpr uint32_t kFlags = 7;

  u32_be flags;
  u32_be unknown_4;
  uint8_t unknown_8[12];
  u32_be unknown_20;
  u32_be code;
  uint8_t unknown_28[28];
  // The file's header follows.
};
GUEST_SIZE(PixelShader, 56);
GUEST_OFFSET(PixelShader, code, 24);

struct ShaderPairEntry {
  u32_be vertex;
  u32_be pixel;
  u32_be vertex_code;
  u32_be pixel_code;
};
GUEST_SIZE(ShaderPairEntry, 16);

// A pair in a model's shader section: the vertex file at +32, the pixel
// file after it, the next pair after that.
struct ShaderSectionPair {
  uint8_t unknown_0[4];
  u32_be vertex_bytes;
  u32_be pixel_bytes;
  uint8_t unknown_12[20];
};
GUEST_SIZE(ShaderSectionPair, 32);

struct ShaderSection {
  u32_be pair_count;
  uint8_t unknown_4[28];
  // The pairs follow.
};
GUEST_SIZE(ShaderSection, 32);

// Shaders::OnPairLoaded's context.
struct ShaderPairLoad {
  u32_be vertex_file;
  u32_be pixel_file;
  u32_be pair;
};
GUEST_SIZE(ShaderPairLoad, 12);

struct Model;

// Mesh::LoadShaders (sub_8257A620): the model's shader pairs from its
// shader section.
void MeshLoadShaders(guest::Guest& g, Model* model, const ShaderSection* section);

}  // namespace game
