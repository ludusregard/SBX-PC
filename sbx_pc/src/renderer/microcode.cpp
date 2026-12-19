// Reads a game shader's microcode for what the renderer needs to bind it
// (microcode.h). The program starts with control flow instructions, two in
// every three words, up to the first instruction an exec runs; each exec
// runs up to 6 ALU or fetch instructions of three words.

#include "renderer/microcode.h"

#include <algorithm>
#include <bit>
#include <cstring>

namespace renderer {

namespace {

uint32_t Bits(uint32_t word, uint32_t shift, uint32_t count) {
  return (word >> shift) & ((1u << count) - 1);
}

// Control flow opcodes that run instructions (exec, the conditional and
// predicated execs, with and without the end of the program).
bool IsExec(uint32_t opcode) {
  return (opcode >= 1 && opcode <= 6) || opcode == 13 || opcode == 14;
}

// How many vector operands each vector opcode reads (src1, src2, src3).
constexpr uint8_t kVectorOperands[32] = {
    2, 2, 2, 2, 2, 2, 2, 2,  // add mul max min seq sgt sge sne
    1, 1, 1,                 // frc trunc floor
    3, 3, 3, 3,              // mad cndeq cndge cndgt
    2, 2, 3, 2, 1,           // dp4 dp3 dp2add cube max4
    2, 2, 2, 2,              // setp_*_push
    2, 2, 2, 2,              // kill_*
    2, 2,                    // dst maxa
    0, 0,                    // unused
};

// How many operands each scalar opcode reads: 1 is src3 (a register or a
// constant), 2 a constant (src3) and a register named by other fields.
uint32_t ScalarOperands(uint32_t opcode) {
  if (opcode >= 42 && opcode <= 47) {
    return 2;  // mulsc, addsc, subsc
  }
  if (opcode == 33 || opcode == 41 || opcode >= 50) {
    return 0;  // setp_clr, retain_prev and unused numbers
  }
  return 1;
}

// Export numbers an ALU instruction writes instead of a register.
constexpr uint32_t kExportPixelColor0 = 0, kExportPixelColor3 = 3;
constexpr uint32_t kExportVertexInterpolator15 = 15;

struct Analysis {
  MicrocodeInfo info;
  bool float_constants_indexed = false;

  void Register(uint32_t index, bool indexed) {
    if (indexed) {
      info.registers_indexed = true;
    } else {
      info.register_bound = std::max(info.register_bound, index + 1);
    }
  }

  void FloatConstant(uint32_t index, bool addressed) {
    if (addressed) {
      float_constants_indexed = true;
    } else {
      info.float_constants[index >> 6] |= uint64_t(1) << (index & 63);
    }
  }

  // A fetch's destination: the components it writes, and those that take a
  // fetched value (not 0 or 1); the 3-bit selectors xyzw, 4 zero, 5 one, 6
  // zero, 7 keep.
  static void FetchDestination(uint32_t swizzle, uint32_t& written, uint32_t& fetched) {
    written = 0;
    fetched = 0;
    for (uint32_t i = 0; i < 4; i++) {
      const uint32_t select = Bits(swizzle, 3 * i, 3);
      if (select == 7) {
        continue;
      }
      written |= 1u << i;
      if (select < 4) {
        fetched |= 1u << select;
      }
    }
  }

  void VertexFetch(const uint32_t* words, const uint32_t*& last_full) {
    const bool mini = Bits(words[1], 30, 1);
    if (!mini) {
      last_full = words;
    }
    uint32_t written, fetched;
    FetchDestination(Bits(words[1], 0, 12), written, fetched);
    if (written) {
      Register(Bits(words[0], 12, 6), Bits(words[0], 18, 1));
    }
    // A mini fetch takes its source and buffer from the last full fetch.
    if (!mini) {
      Register(Bits(words[0], 5, 6), Bits(words[0], 11, 1));
      const uint32_t constant = Bits(words[0], 20, 5) * 3 + Bits(words[0], 25, 2);
      info.vertex_fetch_constants[constant >> 5] |= 1u << (constant & 31);
    }
    if (!fetched) {
      return;
    }
    // The buffer is named by the instruction's own fetch constant field, its
    // stride by the full fetch's.
    const uint32_t constant = Bits(words[0], 20, 5) * 3 + Bits(words[0], 25, 2);
    for (const auto& [known, stride] : info.vertex_strides) {
      if (known == constant) {
        return;
      }
    }
    const uint32_t stride = last_full ? Bits(last_full[2], 0, 8) : 0;
    info.vertex_strides.emplace_back(constant, stride);
  }

  void TextureFetch(const uint32_t* words) {
    const uint32_t opcode = Bits(words[0], 0, 5);
    bool has_destination;
    switch (opcode) {
      case 1:   // tfetch
      case 16:  // getBCF
      case 17:  // getCompTexLOD
      case 18:  // getGradients
      case 19:  // getWeights
        has_destination = true;
        break;
      case 24:  // setTexLOD
      case 25:  // setGradientH
      case 26:  // setGradientV
        has_destination = false;
        break;
      default:
        return;  // not an instruction
    }
    if (has_destination) {
      uint32_t written, fetched;
      FetchDestination(Bits(words[1], 0, 12), written, fetched);
      if (written) {
        Register(Bits(words[0], 12, 6), Bits(words[0], 18, 1));
      }
    }
    Register(Bits(words[0], 5, 6), Bits(words[0], 11, 1));
  }

  // An ALU result: to a register, or (export) to an interpolator or a color
  // target; other exports (position, memory, depth) don't matter here.
  void AluResult(bool pixel_shader, bool exported, uint32_t index, bool indexed, uint32_t mask) {
    if (!mask) {
      return;
    }
    if (!exported) {
      Register(index, indexed);
    } else if (pixel_shader) {
      if (index >= kExportPixelColor0 && index <= kExportPixelColor3) {
        info.writes_color_targets |= 1u << (index - kExportPixelColor0);
      }
    } else if (index <= kExportVertexInterpolator15) {
      info.writes_interpolators |= 1u << index;
    }
  }

  // ALU operand n (1-3): a register (bits 0-5, bit 6 indexed by the loop) or
  // a float constant.
  void AluOperand(const uint32_t* words, uint32_t n) {
    const uint32_t selects = Bits(words[2], 29, 3);  // src3, src2, src1
    const bool is_register = (selects >> (3 - n)) & 1;
    const uint32_t value = Bits(words[2], 8 * (3 - n), 8);
    if (is_register) {
      Register(value & 0x3F, (value & 0x40) != 0);
    } else {
      FloatConstant(value, ConstantAddressed(words, n));
    }
  }

  // Whether constant operand n is addressed: the first constant operand
  // takes one bit, the second another.
  static bool ConstantAddressed(const uint32_t* words, uint32_t n) {
    const bool first_addressed = Bits(words[1], 31, 1);
    const bool second_addressed = Bits(words[1], 30, 1);
    const bool src1_register = Bits(words[2], 31, 1);
    const bool src2_register = Bits(words[2], 30, 1);
    switch (n) {
      case 1:
        return first_addressed;
      case 2:
        return src1_register ? first_addressed : second_addressed;
      default:
        return src1_register && src2_register ? first_addressed : second_addressed;
    }
  }

  void Alu(bool pixel_shader, const uint32_t* words) {
    const uint32_t vector_dest = Bits(words[0], 0, 6);
    const bool vector_dest_indexed = Bits(words[0], 6, 1);
    const uint32_t scalar_dest = Bits(words[0], 8, 6);
    const bool scalar_dest_indexed = Bits(words[0], 14, 1);
    const bool exported = Bits(words[0], 15, 1);
    const uint32_t vector_mask = Bits(words[0], 16, 4);
    const uint32_t scalar_mask = Bits(words[0], 20, 4);
    const uint32_t scalar_opcode = Bits(words[0], 26, 6);
    const uint32_t vector_opcode = Bits(words[2], 24, 5);

    if (exported) {
      // Both operations export to the vector destination; components both
      // write become 1, and with the scalar's indexed bit those neither
      // writes become 0.
      const uint32_t ones = vector_mask & scalar_mask;
      const uint32_t zeros = scalar_dest_indexed ? 0b1111 & ~(vector_mask | scalar_mask) : 0;
      AluResult(pixel_shader, true, vector_dest, false,
                (vector_mask & ~scalar_mask) | zeros | ones);
      AluResult(pixel_shader, true, vector_dest, false, scalar_mask & ~vector_mask);
    } else {
      AluResult(pixel_shader, false, vector_dest, vector_dest_indexed, vector_mask);
      AluResult(pixel_shader, false, scalar_dest, scalar_dest_indexed, scalar_mask);
    }

    for (uint32_t n = 1; n <= kVectorOperands[vector_opcode]; n++) {
      AluOperand(words, n);
    }
    switch (ScalarOperands(scalar_opcode)) {
      case 1:
        AluOperand(words, 3);
        break;
      case 2: {
        FloatConstant(Bits(words[2], 0, 8), ConstantAddressed(words, 3));
        const uint32_t src3_swizzle = Bits(words[1], 0, 8);
        const uint32_t temp = (scalar_opcode & 1) | (Bits(words[2], 29, 1) << 1) |
                              (src3_swizzle & 0x3C);
        Register(temp, false);
        break;
      }
      default:
        break;
    }
  }
};

}  // namespace

MicrocodeInfo AnalyzeMicrocode(bool pixel_shader, const uint8_t* ucode, uint32_t size_bytes) {
  std::vector<uint32_t> words(size_bytes / 4);
  for (size_t i = 0; i < words.size(); i++) {
    uint32_t big;
    std::memcpy(&big, ucode + 4 * i, 4);
    words[i] = std::byteswap(big);
  }
  const uint32_t word_count = uint32_t(words.size());

  // Control flow instruction n of a pair: two words, its opcode in the top
  // four bits of the second.
  auto control_flow = [&](uint32_t pair, uint32_t n, uint32_t& low, uint32_t& high) {
    const uint32_t* w = &words[3 * pair];
    if (n == 0) {
      low = w[0];
      high = w[1] & 0xFFFF;
    } else {
      low = (w[1] >> 16) | (w[2] << 16);
      high = w[2] >> 16;
    }
  };

  // The control flow ends where the first exec's instructions start.
  uint32_t pairs = word_count / 3;
  for (uint32_t pair = 0; pair < pairs; pair++) {
    for (uint32_t n = 0; n < 2; n++) {
      uint32_t low, high;
      control_flow(pair, n, low, high);
      if (IsExec(Bits(high, 12, 4))) {
        pairs = std::min(pairs, Bits(low, 0, 12));
      }
    }
  }

  Analysis analysis;
  const uint32_t* last_full_vertex_fetch = nullptr;
  for (uint32_t pair = 0; pair < pairs; pair++) {
    for (uint32_t n = 0; n < 2; n++) {
      uint32_t low, high;
      control_flow(pair, n, low, high);
      if (!IsExec(Bits(high, 12, 4))) {
        continue;
      }
      const uint32_t address = Bits(low, 0, 12);
      const uint32_t count = Bits(low, 12, 3);
      // Two bits an instruction: bit 0 fetch (else ALU), bit 1 serialize.
      uint32_t sequence = Bits(low, 16, 12);
      for (uint32_t i = address; i < address + count; i++, sequence >>= 2) {
        if (3 * i + 3 > word_count) {
          break;
        }
        const uint32_t* instruction = &words[3 * i];
        if (sequence & 1) {
          if (Bits(instruction[0], 0, 5) == 0) {
            analysis.VertexFetch(instruction, last_full_vertex_fetch);
          } else {
            analysis.TextureFetch(instruction);
          }
        } else {
          analysis.Alu(pixel_shader, instruction);
        }
      }
    }
  }
  if (analysis.float_constants_indexed) {
    analysis.info.float_constants.fill(~uint64_t(0));
  }
  return std::move(analysis.info);
}

uint32_t PixelShaderInterpolatorMask(const MicrocodeInfo& pixel_shader,
                                     guest_gpu::ProgramControl program_control,
                                     guest_gpu::ContextMisc context_misc, uint32_t& param_gen) {
  // Indexed registers: SQ_PROGRAM_CNTL's count, if more than those named.
  uint32_t registers = pixel_shader.register_bound;
  if (pixel_shader.registers_indexed) {
    registers = std::max(registers, uint32_t(program_control.ps_num_reg) + 1);
  }
  const uint32_t count = std::min(guest_gpu::kMaxInterpolators, registers);
  uint32_t mask = (1u << count) - 1;
  if (program_control.param_gen && context_misc.param_gen_pos < count) {
    mask &= ~(1u << context_misc.param_gen_pos);
    param_gen = uint32_t(context_misc.param_gen_pos);
  } else {
    param_gen = UINT32_MAX;
  }
  return mask;
}

}  // namespace renderer
