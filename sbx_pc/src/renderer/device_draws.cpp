// renderer::device's draws (device_draws.h): what the library's draw calls
// write outside their GPU commands, written as the library writes it.

#include "renderer/device_draws.h"

#include "game/shader_objects.h"
#include "renderer/buffers.h"
#include "renderer/device_calls.h"
#include "renderer/device_link.h"
#include "renderer/device_object.h"
#include "renderer/device_resources.h"
#include "renderer/replay_hooks.h"
#include "renderer/state.h"

#include <algorithm>
#include <cstring>
#include <utility>
#include <vector>

namespace renderer::device {
namespace calls {
namespace {

using game::VertexShader;
using game::VertexShaderInfo;
using guest::AddressOf;
using guest::At;

// The register words the draws write.
constexpr uint32_t kRegister200D = 0x200D;  // 0x1000 in the depth-only output mode, else 0
constexpr uint32_t kProgramControl = 0x2180, kContextMisc = 0x2181;
constexpr uint32_t kInterpolatorControl = 0x2182;
constexpr uint32_t kDepthControl = 0x2200, kColorControl = 0x2202, kHiStencil = 0x2203;
constexpr uint32_t kOutputModeRegister = 0x2208;  // bits 0-2 the output mode
constexpr uint32_t kColorAndDepth = 4, kDepthOnly = 5;

// Shader code is in instructions of three words.
constexpr uint32_t kInstructionBytes = 12;

// The bool and loop constants' bit in the shader state dirty mask.
constexpr uint64_t kConstantsBit = 1ull << 31;

// The fetch constant word of stream 0's address: the streams' vertex fetch
// constants are the last words of fetch constants 26-31, two words a stream
// from the top (stream 0 the last two of 31).
constexpr uint32_t kStream0Fetch = 31 * kFetchConstantWords + 4;

// The bytes of a vertex element per data format (its low six bits), read from
// the image's table.
constexpr uint32_t kFormatBytesTable = 0x82013C60;
// The id the next declaration a vertex shader is patched for gets (writable:
// read and written in guest memory).
constexpr uint32_t kNextDeclarationId = 0x82955D5C;

DeviceObject& Device(uint32_t device) { return *At<DeviceObject>(device); }

// An object at a guest address as the library reads it (no address check:
// the library reads the shaders and declaration the device holds without one).
template <typename T>
T& Object(uint32_t address) {
  return *reinterpret_cast<T*>(guest::Host(address));
}

uint32_t Word(uint32_t address) { return Object<u32_be>(address); }

// A shader object's copy of its file's header follows its fields (both kinds
// have the same header): the code's size and the info block's offset.
uint32_t CodeBytes(uint32_t header) { return Object<game::ShaderFile>(header).code_bytes; }
uint32_t InfoAddress(uint32_t header) {
  return header + Object<game::VertexShaderHeader>(header).info_offset;
}

// The 16 stream strides as two 64-bit words, for the library's compares.
uint64_t StrideWord(const uint8_t* strides, uint32_t half) {
  uint64_t word;
  std::memcpy(&word, strides + 8 * half, 8);
  return word;
}

// --- The vertex fetch constants ---

// The vertex fetch constants of the streams the declaration reads, from each
// bound buffer's address and size and the stream's offset (streams without a
// buffer keep theirs). Then the vertex shader is patched again when the
// strides aren't those it was loaded with.
void MakeVertexFetch(DeviceObject& d) {
  if (d.vertex_declaration == 0) {
    return;
  }
  const uint32_t last_stream = Object<VertexDeclarationHeader>(d.vertex_declaration).last_stream;
  u32_be* words = &d.fetch_constants[0][0] + kStream0Fetch;
  // The game's declarations read streams 0-15.
  for (uint32_t stream = 0; stream <= last_stream && stream < kStreams; stream++) {
    const DeviceStream& source = d.streams[stream];
    if (source.buffer == 0) {
      continue;
    }
    const VertexBufferHeader& buffer = Object<VertexBufferHeader>(source.buffer);
    const uint32_t address = buffer.address + source.offset;
    const uint32_t size = buffer.size - source.offset;
    words[-2 * int32_t(stream)] = GpuPhysicalAddress(address);
    words[1 - 2 * int32_t(stream)] = (size & ~0x30000000u) | 0x10000000u;
    // Three streams to a fetch constant.
    d.shader_state_dirty |= 1ull << (63 - (31 - stream / 3));
  }
  if (StrideWord(d.loaded_strides, 0) != StrideWord(d.stream_strides, 0) ||
      StrideWord(d.loaded_strides, 1) != StrideWord(d.stream_strides, 1)) {
    d.other_state_dirty |= other_state::kVertexShader;
  }
}

// An inline draw's stride (in words, put in stream 0's place for the shader
// load): the vertex shader is patched again when it isn't the one loaded; the
// streams' fetch constants aren't made (the inline draw has its own).
void NoteInlineStride(DeviceObject& d, uint32_t stride_words) {
  if (stride_words != d.loaded_strides[0]) {
    d.other_state_dirty |= other_state::kVertexShader;
  }
  d.other_state_dirty &= ~other_state::kVertexFetch;
}

// --- The output mode and hi-Z ---

}  // namespace

// No pixel shader: depth only.
void SetDepthOnlyMode(DeviceObject& d) {
  d.Register(kOutputModeRegister) = (d.Register(kOutputModeRegister) & ~7u) | kDepthOnly;
  d.Register(kRegister200D) = 0x1000;
  MarkDirty(d, kRegister200D);
  MarkDirty(d, kOutputModeRegister);
}

namespace {

// A pixel shader again: color and depth.
void SetColorAndDepthMode(DeviceObject& d) {
  d.Register(kOutputModeRegister) = (d.Register(kOutputModeRegister) & ~7u) | kColorAndDepth;
  d.Register(kRegister200D) = 0;
  MarkDirty(d, kRegister200D);
  MarkDirty(d, kOutputModeRegister);
}

// The depth test's function (the depth control's bits 4-6).
uint32_t DepthFunction(DeviceObject& d) { return (d.Register(kDepthControl) >> 4) & 7; }

// Whether the hi-Z test can stay on: depth testing (bit 1) with hi-Z on (the
// hi-stencil word's bit 0), no pixels killed by the pixel shader, a depth
// function that keeps hi-Z's sense (bit 4 of the hi-stencil word: reversed),
// and, with stencil on (bit 0), the stencil fail and depth fail operations
// keep (front bits 11-13 and 17-19, back 23-25 and 29-31 with two-sided
// stencil, bit 7).
bool HiZTestAllowed(DeviceObject& d, bool pixel_kill) {
  const uint32_t depth = d.Register(kDepthControl);
  const uint32_t hi_stencil = d.Register(kHiStencil);
  const uint32_t function = DepthFunction(d);
  const bool function_ok = (hi_stencil & 0x10) == 0
                               ? function == 1 || function == 3 || function == 2
                               : function == 4 || function == 6 || function == 2;
  bool allowed = (depth & 2) != 0 && !pixel_kill && (hi_stencil & 1) != 0 && function_ok;
  if ((depth & 1) == 0) {
    return allowed;
  }
  allowed = allowed && (depth & 0x3800) == 0 && (depth & 0xE0000) == 0;
  if ((depth & 0x80) == 0) {
    return allowed;
  }
  return allowed && (depth & 0x03800000) == 0 && (depth & 0xE0000000) == 0;
}

// Whether the depth test turns hi-Z off for the next draws: depth testing
// and writing on with a function that hi-Z doesn't keep up with.
bool HiZTurnedOff(DeviceObject& d) {
  const uint32_t depth = d.Register(kDepthControl);
  if ((depth & 2) == 0 || (depth & 4) == 0) {
    return false;
  }
  const uint32_t function = DepthFunction(d);
  if (function == 7 || function == 5) {
    return true;
  }
  if ((d.Register(kHiStencil) & 0x10) != 0) {
    return function == 1 || function == 3;
  }
  return function == 4 || function == 6;
}

// --- The vertex shader's outputs remapped to the pixel shader's inputs ---

// The export instruction a vertex shader output the pixel shader doesn't read
// gets (writes nothing used).
constexpr uint32_t kUnusedExport[3] = {0xC8000000, 0, 0x02000000};

// The words listing an output's export instructions (each: the instruction's
// index in bits 0-11, bit 12 on the last).
uint32_t ExportList(uint32_t vertex_info, uint32_t output_word) {
  const VertexShaderInfo& info = Object<VertexShaderInfo>(vertex_info);
  const uint32_t outputs = (info.interpolators >> 5) & 0x1F;
  return vertex_info + 4 * (((output_word >> 16) & 0xFFF) + outputs + info.fetch_offset +
                            info.fetch_count + 10);
}

void WriteUnusedExports(uint32_t vertex_info, uint32_t code, uint32_t output_word) {
  for (uint32_t at = ExportList(vertex_info, output_word);; at += 4) {
    const uint32_t entry = Word(at);
    u32_be* instruction = At<u32_be>(code + kInstructionBytes * (entry & 0xFFF));
    for (uint32_t i = 0; i < 3; i++) {
      instruction[i] = kUnusedExport[i];
    }
    if (Word(at) & 0x1000) {
      return;
    }
  }
}

// The vertex shader's outputs matched with the pixel shader's inputs (in
// code, a copy of the microcode): outputs no input reads export nothing used,
// and each read output exports to the register the input reads. The program
// control word gets the pixel shader's register count.
void RemapInterpolators(uint32_t vertex_info, uint32_t code, uint32_t& program,
                        uint32_t pixel_info) {
  const VertexShaderInfo& vertex = Object<VertexShaderInfo>(vertex_info);
  if (((vertex.program_control >> 24) & 7) == 7 || (vertex.interpolators & 0x40000) != 0) {
    return;
  }
  if (pixel_info != 0 && (Object<PixelShaderInfo>(pixel_info).interpolators & 0x20000) != 0) {
    return;
  }
  const uint32_t outputs = (vertex.interpolators >> 5) & 0x1F;
  uint32_t output_at = vertex_info + 4 * (vertex.fetch_offset + vertex.fetch_count + 10);
  uint32_t inputs = 0, input_at = 0, registers = 0;
  if (pixel_info != 0) {
    const uint32_t interpolators = Object<PixelShaderInfo>(pixel_info).interpolators;
    input_at = pixel_info + uint32_t(sizeof(PixelShaderInfo));
    registers = interpolators & 0x1F;
    if (registers != 0) {
      registers--;
    }
    inputs = (interpolators >> 5) & 0x1F;
  }
  uint32_t output = 0;
  for (uint32_t i = 0; i < inputs; i++, input_at += 4, output_at += 4, output++) {
    // Outputs below the input's register: no input reads them.
    const uint32_t input_register = Word(input_at) & 0xFF;
    for (; output < outputs; output++, output_at += 4) {
      const uint32_t output_word = Word(output_at);
      if ((output_word & 0xFF) >= input_register) {
        break;
      }
      WriteUnusedExports(vertex_info, code, output_word);
    }
    // This output to the input's export register.
    const uint32_t output_word = Word(output_at);
    const uint32_t target = (Word(input_at) >> 8) & 0xF;
    if (((output_word >> 8) & 0xF) == target) {
      continue;
    }
    for (uint32_t at = ExportList(vertex_info, output_word);; at += 4) {
      u32_be& instruction = *At<u32_be>(code + kInstructionBytes * (Word(at) & 0xFFF));
      instruction = (instruction & ~0xFu) | ((Word(input_at) >> 8) & 0xF);
      if (Word(at) & 0x1000) {
        break;
      }
    }
  }
  // The outputs past the last input: unused.
  for (; output < outputs; output++, output_at += 4) {
    WriteUnusedExports(vertex_info, code, Word(output_at));
  }
  program = (program & ~0x00F00000u) | ((registers << 20) & 0x00F00000u);
}

// --- The shader load ---

// Whether the GPU may still be running the shader's code: its fence not yet
// passed.
bool GpuMayUse(const DeviceObject& d, uint32_t shader) {
  const uint32_t fence = Object<ResourceHeader>(shader).fence;
  if (fence == 0) {
    return false;
  }
  const uint32_t current = d.current_fence;
  return current - fence < current - Word(d.progress_block);
}

// The vertex shader loaded as a copy in the command buffer (the GPU may still
// be running its own code, or its outputs are remapped to the pixel shader's
// inputs), patched for the declaration there. `program`: the vertex shader's
// program control word, given the pixel shader's register count when remapped.
void LoadVertexShaderCopy(Guest& g, uint32_t device, bool remap, uint32_t& program,
                          uint32_t vertex_info, uint32_t pixel_info) {
  DeviceObject& d = Device(device);
  const uint32_t shader = d.vertex_shader, declaration = d.vertex_declaration;
  const VertexShader& vertex = Object<VertexShader>(shader);
  const uint32_t bytes = CodeBytes(shader + uint32_t(sizeof(VertexShader)));
  const uint32_t words = bytes >> 2;
  // Room for the copy as an immediate shader load (the GPU link's): the
  // command write pointer's place, the load's three words following it.
  const uint32_t room = link::CommandRoom(g, device, words + 3);
  if (room == 0) {
    return;
  }
  u32_be* load = At<u32_be>(room) + 1;
  load[0] = 0xC0002B00u | (((words + 1) << 16) & 0x3FFF0000u);
  load[1] = 0;
  load[2] = words & 0x3FFF;
  const uint32_t copy = AddressOf(load + 3);
  // The code through its cached view (the physical address + 0xC0000000).
  const uint32_t source = GpuPhysicalAddress(vertex.code) + 0xC0000000u;
  renderer::Memcpy(g, copy, source, bytes);  // memcpy (wrapped)
  // (The library flushes the source's data cache lines here: nothing on the PC.)
  if (remap) {
    RemapInterpolators(vertex_info, copy, program, pixel_info);
  }
  d.flags_10929 = uint8_t((d.flags_10929 & ~device_flags_10929::kRemappedCopy) |
                          (remap ? device_flags_10929::kRemappedCopy : 0));
  renderer::PatchVertexShader(g, shader, copy, declaration, AddressOf(d.stream_strides));  // PatchVertexShader (wrapped: the renderer keeps the copy)
  std::memcpy(d.loaded_strides, d.stream_strides, sizeof d.loaded_strides);
  d.command_write = copy + 4 * (words - 1);  // the copy's last word
}

// Whether the vertex shader's code has to be patched for the declaration: it
// was patched for another one, or for other strides of the streams the
// declaration reads.
bool NeedsPatch(const DeviceObject& d, const VertexShader& vertex, uint32_t declaration) {
  const VertexDeclarationHeader& header = Object<VertexDeclarationHeader>(declaration);
  if (uint32_t(vertex.unknown_24) != header.id) {
    return true;
  }
  for (uint32_t half = 0; half < 2; half++) {
    const uint64_t used = StrideWord(header.streams_used, half);
    if ((StrideWord(d.stream_strides, half) ^ StrideWord(vertex.patched_strides, half)) & used) {
      return true;
    }
  }
  return false;
}

// The vertex shader's own code patched for the declaration.
void PatchInPlace(Guest& g, DeviceObject& d, uint32_t shader, uint32_t declaration) {
  VertexShader& vertex = Object<VertexShader>(shader);
  renderer::PatchVertexShader(g, shader, uint32_t(vertex.code), declaration,
                              AddressOf(d.stream_strides));  // PatchVertexShader (wrapped)
  // (The library flushes the code's data cache lines here: nothing on the PC.)
  VertexDeclarationHeader& header = Object<VertexDeclarationHeader>(declaration);
  if (header.id == 0) {
    // The next id, skipping 0 and 0xFFFFFFFF.
    u32_be& next = *At<u32_be>(kNextDeclarationId);
    uint32_t id;
    do {
      id = next + 1;
      next = id;
    } while (id + 1 < 2);
    header.id = id;
  }
  vertex.unknown_24 = int32_t(uint32_t(header.id));
  std::memcpy(vertex.patched_strides, d.stream_strides, sizeof vertex.patched_strides);
}

// The shaders loaded for the draw: the vertex shader (patched for the
// declaration and strides, as a copy when the GPU may still run its code or
// its outputs are remapped), the pixel shader, the program words (registers
// 0x2180-0x2182), the output mode and hi-Z.
void LoadShaders(Guest& g, uint32_t device) {
  DeviceObject& d = Device(device);
  const uint32_t vertex_shader = d.vertex_shader, pixel_shader = d.pixel_shader;
  const uint32_t declaration = d.vertex_declaration;
  const uint32_t vertex_info = InfoAddress(vertex_shader + uint32_t(sizeof(VertexShader)));
  const VertexShaderInfo& vertex = Object<VertexShaderInfo>(vertex_info);
  const uint32_t pixel_info =
      pixel_shader != 0 ? InfoAddress(pixel_shader + uint32_t(sizeof(game::PixelShader))) : 0;
  uint32_t program = vertex.program_control, misc = vertex.context_misc;
  const bool remap = pixel_info != 0 ? ((Object<PixelShaderInfo>(pixel_info).interpolators ^
                                         vertex.interpolators) & 0x7FFFF) != 0
                                     : (vertex.interpolators & 0x1F) != 0;

  // The vertex shader.
  if ((d.flags_10929 & device_flags_10929::kRemappedCopy) != 0 || remap) {
    LoadVertexShaderCopy(g, device, remap, program, vertex_info, pixel_info);
  } else if ((d.other_state_dirty & other_state::kVertexShader) != 0) {
    const bool patch =
        declaration != 0 && NeedsPatch(d, Object<VertexShader>(vertex_shader), declaration);
    if (patch && ((d.flags & device_flags::kRecording) != 0 || GpuMayUse(d, vertex_shader))) {
      LoadVertexShaderCopy(g, device, false, program, vertex_info, pixel_info);
    } else {
      if (patch) {
        PatchInPlace(g, d, vertex_shader, declaration);
      }
      LetGo(g, device, vertex_shader);
      std::memcpy(d.loaded_strides, d.stream_strides, sizeof d.loaded_strides);
    }
  }

  // The pixel shader, or the depth-only output mode without one.
  if (pixel_info == 0) {
    if ((d.Register(kOutputModeRegister) & 7) != kDepthOnly) {
      SetDepthOnlyMode(d);
    }
  } else {
    const PixelShaderInfo& pixel = Object<PixelShaderInfo>(pixel_info);
    program |= pixel.program_control;
    misc |= pixel.context_misc;
    if ((program & 0x70000000) > 0x10000000) {
      d.flags_10930 |= 0x20;
    }
    if ((d.other_state_dirty & other_state::kPixelShader) != 0) {
      LetGo(g, device, pixel_shader);
      d.Register(kInterpolatorControl) = uint32_t(pixel.interpolator_control);
      MarkDirty(d, kProgramControl);
      MarkDirty(d, kContextMisc);
      MarkDirty(d, kInterpolatorControl);
      if ((d.Register(kOutputModeRegister) & 7) == kDepthOnly) {
        SetColorAndDepthMode(d);
      }
    }
  }
  d.Register(kProgramControl) = program;
  d.Register(kContextMisc) = misc;
  MarkDirty(d, kProgramControl);
  MarkDirty(d, kContextMisc);

  // Hi-Z, after a depth surface or pixel shader change: on when the surface
  // has it and depth testing is on, its test when HiZTestAllowed.
  if ((d.other_state_dirty & other_state::kDepthSurface) != 0) {
    const bool pixel_kill =
        pixel_info != 0 && ((Object<PixelShaderInfo>(pixel_info).program_control >> 27) & 1) != 0;
    uint32_t hi_stencil = d.Register(kHiStencil) & ~1u;
    hi_stencil |= (d.flags_10930 >> 7) & (d.Register(kDepthControl) >> 1) & 1;
    d.Register(kHiStencil) = hi_stencil;
    hi_stencil = (hi_stencil & ~2u) | (HiZTestAllowed(d, pixel_kill) ? 2 : 0);
    d.Register(kHiStencil) = hi_stencil;
    if ((hi_stencil & 2) != 0) {
      d.flags_10929 &= uint8_t(~device_flags_10929::kHiZOff);
    } else if (HiZTurnedOff(d)) {
      d.flags_10929 |= device_flags_10929::kHiZOff;
    }
    MarkDirty(d, kHiStencil);
  }

  // The output mode, sent by the library itself here in this mode: depth
  // only without a pixel shader writing color.
  if ((d.flags & device_flags::kSendOutputMode) != 0) {
    d.render_state_dirty &= ~(1ull << 29);  // register 0x2208: sent
    uint32_t mode = d.Register(kOutputModeRegister) & 7;
    if (pixel_info == 0 || ((d.Register(kColorControl) & 8) == 0 &&
                            (Object<PixelShaderInfo>(pixel_info).flags & 0x30) == 0)) {
      mode = kDepthOnly;
    }
    d.output_mode = mode;
  }
}

// --- The state a draw sends ---

// What a draw sends before drawing: the vertex fetch constants and the
// shaders when they changed, then every changed register word (the renderer
// is told which: state.cpp reads them at the draw), the dirty masks cleared.
void SendState(Guest& g, uint32_t device) {
  DeviceObject& d = Device(device);
  if (d.other_state_dirty != 0) {
    if ((d.other_state_dirty & other_state::kVertexFetch) != 0) {
      MakeVertexFetch(d);
    }
    if ((d.other_state_dirty & other_state::kShaderLoad) != 0) {
      LoadShaders(g, device);
    }
  }
  if ((d.shader_state_dirty & kConstantsBit) != 0) {
    d.unknown_11696 = 0xFFFFFFFFFF000000ull;
  }
  MarkDeviceDirty(d.shader_state_dirty, d.render_state_dirty, d.other_state_dirty);
  d.other_state_dirty = 0;
  d.vertex_constants_dirty = 0;
  d.pixel_constants_dirty = 0;
  d.shader_state_dirty = 0;
  d.render_state_dirty = 0;
}

// --- Predicated draws (tiling) ---

// The words the GPU sets for each tile (whether the draw touches it) start
// out as this.
constexpr uint32_t kPredicateUnset = 0xF00D;
constexpr uint32_t kRecordBytes = 16;

// The library's draw commands each cover at most 65535 vertices or indices,
// a longer draw split by its primitive type's entry in the image's table:
// each part a multiple of `multiple`, the next part repeating `repeated` of
// the last ones (strips and fans).
struct PrimitiveSplit {
  u32_be multiple;
  u32_be repeated;
};
GUEST_SIZE(PrimitiveSplit, 8);
constexpr uint32_t kPrimitiveSplits = 0x82000940;
constexpr uint32_t kMaxDrawCount = 0xFFFF;

bool Predicated(uint32_t device) {
  return (Device(device).flags & device_flags::kTilingTargets) != 0;
}

// A predicated draw's record: where its command is (only the GPU reads it:
// the device writes no commands, so where the library's would be) and the
// predicate words.
void RecordPredicatedDraw(Guest& g, uint32_t device, uint32_t command) {
  DeviceObject& d = Device(device);
  uint32_t record = d.predicated_draws.write;
  if (record + kRecordBytes > d.predicated_draws.end) {
    record = link::NextListBlock(g, AddressOf(&d.predicated_draws));  // the next block
  }
  u32_be* words = At<u32_be>(record);
  words[0] = command;
  words[1] = kPredicateUnset;
  words[2] = kPredicateUnset;
  words[3] = kPredicateUnset;
  d.predicated_draws.write = record + kRecordBytes;
}

// A record for each part of a draw of `count` vertices or indices. The
// library's draw command is its third word: where the command write pointer
// stands + 8.
void RecordPredicatedParts(Guest& g, uint32_t device, uint32_t type, uint32_t count) {
  const PrimitiveSplit& split = *guest::Element<PrimitiveSplit>(kPrimitiveSplits, type);
  for (;;) {
    uint32_t part = count;
    if (count > kMaxDrawCount) {
      if (split.multiple == 0) {
        return;  // the library traps (no game primitive type has 0)
      }
      part = ((kMaxDrawCount / split.multiple) & ~1u) * split.multiple;
    }
    RecordPredicatedDraw(g, device, Device(device).command_write + 8);
    const uint32_t remaining = count - part;
    if (remaining == 0) {
      return;
    }
    count = remaining + split.repeated;
  }
}

// An inline draw's: its draw command follows the 13 words loading its fetch
// constants.
void RecordPredicatedInlineDraw(Guest& g, uint32_t device) {
  RecordPredicatedDraw(g, device, Device(device).command_write + 52);
}

// An inline draw's state: its stride in stream 0's place for the shader load,
// the streams' vertex fetch constants made again at the next draw.
void SendInlineState(Guest& g, uint32_t device, uint32_t stride) {
  DeviceObject& d = Device(device);
  const uint8_t stream_0_stride = d.stream_strides[0];
  d.stream_strides[0] = uint8_t(stride >> 2);
  NoteInlineStride(d, stride >> 2);
  SendState(g, device);
  d.stream_strides[0] = stream_0_stride;
  d.other_state_dirty |= other_state::kVertexFetch;
}

// --- PatchVertexShader's steps ---

// A vertex fetch instruction (three words): 0 the fetch constant (bits 20-24)
// and which of its three streams (25-26), the prefetch count (27-29); 1 the
// destination swizzle (0-11: 3 bits a component; 0-3 a source component, 4
// zero, 5 one, 7 kept), the format (12-13, 16-21), bit 30 a mini-fetch (reads
// what the previous fetch prefetched); 2 the stride in words (0-7), the
// offset in words (8-30).
struct FetchInstruction {
  uint32_t words[3];
};

// The fetch constant and stream (by the library's numbering, 95 - stream:
// fetch constant 31's third word pair is stream 0) in bits 20-26.
uint32_t FetchSlotBits(uint32_t stream) {
  const uint32_t slot = 95 - stream;
  return ((slot / 3) << 20) | ((slot % 3) << 25);
}

// The destination swizzle remapped through the element type's component
// order: `sources` holds a 3-bit field per source component (x at bits
// 13-15, then 10-12, 7-9, 4-6).
uint32_t RemapSwizzle(uint32_t swizzle, uint32_t sources) {
  uint32_t out = 0;
  for (uint32_t c = 0; c < 4; c++) {
    const uint32_t select = (swizzle >> (3 * c)) & 7;
    uint32_t value;
    if (select < 4) {
      value = (sources >> (13 - 3 * select)) & 7;
    } else {
      static constexpr uint32_t kConstants[4] = {4, 5, 4, 7};  // 6 reads as 0
      value = kConstants[select - 4];
    }
    out |= value << (3 * c);
  }
  return out;
}

// The fetch for an element: its stream's slot, offset, stride and format, its
// components as the type orders them (a type with bits 6-7 = 1 swaps x and y,
// z and w).
FetchInstruction FetchForElement(const FetchInstruction& original, const VertexElement& element,
                                 uint32_t strides) {
  const uint32_t type = element.type;
  uint32_t sources = 0;
  for (uint32_t c = 0; c < 4; c++) {
    uint32_t source = (type >> (10 + 3 * c)) & 7;
    if ((type & 0xC0) == 0x40 && source <= 3) {
      source ^= 1;
    }
    sources |= source << (13 - 3 * c);
  }
  const uint32_t stream = element.stream;
  FetchInstruction fetch;
  fetch.words[0] = (original.words[0] & ~0x3FF00000u) | FetchSlotBits(stream);
  const uint32_t format = ((type & 0x3F) << 16) | ((type & 0x300) << 4);
  const uint32_t word_1 = (original.words[1] & 0xBFC0CFFFu) | format;
  fetch.words[1] = (word_1 & ~0xFFFu) | RemapSwizzle(word_1 & 0xFFF, sources);
  const uint32_t stride = Object<uint8_t>(strides + stream);
  fetch.words[2] = (original.words[2] & 0x80000000u) | ((uint32_t(element.offset) << 6) & 0x7FFFFF00u) |
                   stride;
  return fetch;
}

// A fetch no element feeds: (0, 0, 0, 1) from stream 0's slot.
FetchInstruction FetchWithoutElement(const FetchInstruction& original, uint32_t strides) {
  constexpr uint32_t kZeroZeroZeroOne = (4u << 13) | (4u << 10) | (4u << 7) | (5u << 4);
  FetchInstruction fetch;
  fetch.words[0] = (original.words[0] & ~0x3FF00000u) | (95u << 20);
  const uint32_t word_1 = (original.words[1] & 0xBFC6CFFFu) | 0x60000u;
  fetch.words[1] = (word_1 & ~0xFFFu) | RemapSwizzle(word_1 & 0xFFF, kZeroZeroZeroOne);
  fetch.words[2] = (original.words[2] & 0x80000000u) | Object<uint8_t>(strides);
  return fetch;
}

// A fetch's slot as the sort orders them: the fetch constant * 4 + stream.
uint32_t SlotKey(const FetchInstruction& fetch) {
  return (((fetch.words[0] >> 20) & 0x1F) << 2) | ((fetch.words[0] >> 25) & 3);
}
// The offset field, sign-extended from bit 30.
int32_t FetchOffset(const FetchInstruction& fetch) {
  return int32_t(fetch.words[2] << 1) >> 9;
}
uint32_t FormatBytes(const FetchInstruction& fetch) {
  return Object<uint8_t>(kFormatBytesTable + ((fetch.words[1] >> 16) & 0x3F));
}

// The order within a group: positive when `a` goes after `b`. By slot from the
// highest (the slot of a marked last fetch last), then by offset, then by
// size.
int32_t CompareFetches(const FetchInstruction& a, const FetchInstruction& b, int32_t last_key) {
  const int32_t key_a = int32_t(SlotKey(a)), key_b = int32_t(SlotKey(b));
  if (key_a != key_b) {
    if (key_a == last_key) {
      return 1;
    }
    if (key_b == last_key) {
      return -1;
    }
    return key_b - key_a;
  }
  if (const int32_t offsets = FetchOffset(a) - FetchOffset(b); offsets != 0) {
    return offsets;
  }
  return int32_t(FormatBytes(a)) - int32_t(FormatBytes(b));
}

// A group of fetches (fetches[first, first + count)): sorted, then each fetch
// from the same slot within 8 words of an earlier one made a mini-fetch of
// it (the earlier one prefetching enough words).
void MergeGroup(FetchInstruction* group, uint32_t count, bool last_marked) {
  // With the last fetch marked, it stays last and its slot's fetches go
  // after the others.
  const uint32_t sorted = last_marked ? count - 1 : count;
  const int32_t last_key = last_marked ? int32_t(SlotKey(group[count - 1])) : -1;
  const uint32_t passes = sorted - 1;
  for (uint32_t i = 0; i < passes; i++) {
    for (uint32_t j = i + 1; j < sorted; j++) {
      if (CompareFetches(group[i], group[j], last_key) > 0) {
        std::swap(group[i], group[j]);
      }
    }
  }
  FetchInstruction* first = &group[0];
  for (uint32_t k = 1; k < count; k++) {
    FetchInstruction& fetch = group[k];
    if (SlotKey(*first) == SlotKey(fetch)) {
      const uint32_t first_offset = uint32_t(FetchOffset(*first));
      const uint32_t offset = uint32_t(FetchOffset(fetch));
      const uint32_t span = FormatBytes(fetch) - first_offset + offset;
      if (first_offset <= offset && span <= 8) {
        const uint32_t prefetch = std::max((first->words[0] >> 27) & 7, span - 1);
        first->words[0] = (first->words[0] & ~0x38000000u) | ((prefetch << 27) & 0x38000000u);
        fetch.words[1] |= 0x40000000u;
        continue;
      }
    }
    first = &fetch;
  }
}

}  // namespace

// --- PatchVertexShader ---

void PatchVertexShader(uint32_t shader, uint32_t code, uint32_t declaration, uint32_t strides) {
  const VertexShader& vertex = Object<VertexShader>(shader);
  const uint32_t count = vertex.fetch_count;
  const VertexDeclarationHeader& header = Object<VertexDeclarationHeader>(declaration);
  const uint32_t element_count = header.element_count;
  const uint32_t elements = declaration + uint32_t(sizeof(VertexDeclarationHeader));
  const uint32_t fetch_words = AddressOf(vertex.fetches);
  const uint32_t originals = AddressOf(vertex.constants);

  // Each fetch from its element (by usage and usage index), or (0, 0, 0, 1).
  std::vector<FetchInstruction> fetches(count);
  for (uint32_t i = 0; i < count; i++) {
    const uint32_t fetch_word = Word(fetch_words + 4 * i);
    const uint32_t usage = (fetch_word >> 12) & 0xF, usage_index = (fetch_word >> 16) & 0xF;
    FetchInstruction original;
    for (uint32_t w = 0; w < 3; w++) {
      original.words[w] = Word(originals + kInstructionBytes * i + 4 * w);
    }
    const VertexElement* found = nullptr;
    for (uint32_t e = 0; e < element_count; e++) {
      const VertexElement& element =
          Object<VertexElement>(elements + uint32_t(sizeof(VertexElement)) * e);
      if (element.usage == usage && element.usage_index == usage_index) {
        found = &element;
        break;
      }
    }
    fetches[i] = found != nullptr ? FetchForElement(original, *found, strides)
                                   : FetchWithoutElement(original, strides);
  }

  // Groups of fetches: from one marked fetch word (bits 20-21) to the next.
  uint32_t at = 0;
  while (at < count) {
    while (at < count && (Word(fetch_words + 4 * at) & 0x300000) == 0) {
      at++;
    }
    uint32_t end = at + 1;
    while (end < count && (Word(fetch_words + 4 * end) & 0x300000) == 0) {
      end++;
    }
    if (end >= count) {
      break;
    }
    const bool last_marked = (Word(fetch_words + 4 * end) & 0x300000) == 0x300000;
    MergeGroup(&fetches[at], end - at + 1, last_marked);
    at = end + 1;
  }

  // Into the code, each at its instruction.
  for (uint32_t i = 0; i < count; i++) {
    u32_be* instruction =
        At<u32_be>(code + kInstructionBytes * (Word(fetch_words + 4 * i) & 0xFFF));
    for (uint32_t w = 0; w < 3; w++) {
      instruction[w] = fetches[i].words[w];
    }
  }
}

// --- The draws ---

// The first vertex and the start index and base vertex only go in the GPU
// commands.
void DrawVertices(Guest& g, uint32_t device, uint32_t type, uint32_t start, uint32_t count) {
  (void)start;
  SendState(g, device);
  if (Predicated(device)) {
    RecordPredicatedParts(g, device, type, count);
  }
}

void DrawIndexedVertices(Guest& g, uint32_t device, uint32_t type, int32_t base_vertex,
                         uint32_t start_index, uint32_t count) {
  (void)base_vertex;
  (void)start_index;
  SendState(g, device);
  if (Predicated(device)) {
    RecordPredicatedParts(g, device, type, count);
  }
}

// The primitive type and lowest index only go in the GPU commands.
uint32_t BeginVertices(Guest& g, uint32_t device, uint32_t type, uint32_t count,
                       uint32_t stride) {
  (void)type;
  const uint32_t words = (count * stride) >> 2;
  SendInlineState(g, device, stride);
  // Room for the vertices (the GPU link's).
  const uint32_t vertices = link::Room(g, device, words, 16);
  if (vertices == 0) {
    return 0;
  }
  if (Predicated(device)) {
    RecordPredicatedInlineDraw(g, device);
  }
  DeviceObject& d = Device(device);
  d.inline_end = d.command_write;
  d.inline_vertices = vertices;
  d.inline_vertex_words = words;
  return vertices;
}

uint32_t BeginIndexedVertices(Guest& g, uint32_t device, uint32_t type, uint32_t min_index,
                              uint32_t vertex_count, uint32_t index_count,
                              uint32_t index_format, uint32_t stride, uint32_t index_out,
                              uint32_t vertex_out) {
  (void)type;
  (void)min_index;
  const uint32_t vertex_words = (vertex_count * stride) >> 2;
  const uint32_t index_words = (index_format & 4) != 0 ? index_count : (index_count + 1) >> 1;
  SendInlineState(g, device, stride);
  // Room for the vertices and the indices (the GPU link's).
  const uint32_t vertices = link::Room(g, device, vertex_words, 16);
  const uint32_t indices = link::Room(g, device, index_words, 16);
  if (vertices == 0 || indices == 0) {
    *At<u32_be>(index_out) = 0;
    *At<u32_be>(vertex_out) = 0;
    return 0x8007000E;  // out of memory
  }
  if (Predicated(device)) {
    RecordPredicatedInlineDraw(g, device);
  }
  DeviceObject& d = Device(device);
  d.inline_end = d.command_write;
  d.inline_vertices = vertices;
  d.inline_indices = indices;
  d.inline_vertex_words = vertex_words;
  d.inline_index_words = index_words;
  *At<u32_be>(vertex_out) = vertices;
  *At<u32_be>(index_out) = indices;
  return 0;
}

void EndVertices(Guest& g, uint32_t device) {
  (void)g;
  DeviceObject& d = Device(device);
  d.command_write = uint32_t(d.inline_end);
}

}  // namespace calls
}  // namespace renderer::device
