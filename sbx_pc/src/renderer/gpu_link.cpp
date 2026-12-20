// The graphics library's kick and progress block. No GPU gets the kick: its
// buffers are walked here and only their effects outside the GPU are made,
// so the library sees everything done at once. The renderer draws from the
// command list replay instead. The library's interrupt callback (sub_8229B878)
// is never registered; Interrupt() calls the callback block itself.

#include "renderer/gpu_link.h"

#include "guest.h"
#include "renderer/device_link.h"
#include "renderer/renderer.h"
#include "renderer/state.h"

#include "base/log.h"
#include "base/settings.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <string>
#include <format>


SBX_SETTING_DECLARE(bool, native_renderer_log_stats);    // renderer/renderer.cpp
SBX_SETTING_BOOL(native_renderer_log_gpu, false, "Logging", "Renderer",
                 "Library-to-GPU effects and GPU progress.");

namespace renderer {
namespace {

using Clock = std::chrono::steady_clock;

// Device fields (see the kick, sub_8229BDA8).
constexpr uint32_t kDeviceProgressBlock = 10896;  // pointer; the GPU writes into it
constexpr uint32_t kDeviceCallbackBlock = 10900;  // the interrupt callback's
constexpr uint32_t kDeviceCommandPosition = 10908;
constexpr uint32_t kDeviceFlags = 10929;
constexpr uint8_t kDeviceFlagsOtherPath = 0x4;  // the kick takes another path
constexpr uint32_t kDevicePrimaryWrite = 10940;
constexpr uint32_t kDevicePendingKicks = 10988;
constexpr uint32_t kDeviceVblankCount = 15336;
// Inserted by sub_822B1888 at EndTiling's end; wakes the CPU 2 worker that
// submits deferred kicks.
constexpr uint32_t kDeferredKickWorkerCallback = 0x822B1748;

const char* OpcodeName(uint32_t opcode) {
  switch (opcode) {
    case 0x10: return "NOP";
    case 0x21: return "REG_RMW";
    case 0x22: return "DRAW_INDX";
    case 0x23: return "VIZ_QUERY";
    case 0x25: return "SET_STATE";
    case 0x27: return "IM_LOAD";
    case 0x2B: return "IM_LOAD_IMMEDIATE";
    case 0x2C: return "IM_STORE";
    case 0x2D: return "SET_CONSTANT";
    case 0x2E: return "LOAD_CONSTANT_CONTEXT";
    case 0x2F: return "LOAD_ALU_CONSTANT";
    case 0x36: return "DRAW_INDX_2";
    case 0x37: return "INDIRECT_BUFFER_PFD";
    case 0x3B: return "INVALIDATE_STATE";
    case 0x3C: return "WAIT_REG_MEM";
    case 0x3D: return "MEM_WRITE";
    case 0x3E: return "REG_TO_MEM";
    case 0x3F: return "INDIRECT_BUFFER";
    case 0x44: return "COND_EXEC";
    case 0x45: return "COND_WRITE";
    case 0x46: return "EVENT_WRITE";
    case 0x48: return "ME_INIT";
    case 0x4F: return "MEM_WRITE_CNTR";
    case 0x54: return "INTERRUPT";
    case 0x55: return "SET_CONSTANT2";
    case 0x56: return "SET_SHADER_CONSTANTS";
    case 0x58: return "EVENT_WRITE_SHD";
    case 0x59: return "EVENT_WRITE_CFL";
    case 0x5A: return "EVENT_WRITE_EXT";
    case 0x5B: return "EVENT_WRITE_ZPD";
    case 0x5E: return "CONTEXT_UPDATE";
    case 0x64: return "XE_SWAP";
    default: return "?";
  }
}

// Packets whose effects reach past the GPU's own state (or that wait).
bool HasOutsideEffect(uint32_t opcode) {
  switch (opcode) {
    case 0x23: case 0x2C: case 0x3C: case 0x3D: case 0x3E: case 0x45: case 0x46: case 0x4F:
    case 0x54: case 0x58: case 0x59: case 0x5A: case 0x5B: case 0x64: case 0x21:
      return true;
    default:
      return false;
  }
}

struct Stats {
  uint64_t kicks = 0, kicks_other_path = 0, buffers = 0, words = 0, unreadable = 0;
  std::map<uint32_t, uint64_t> opcodes;              // type-3 opcode: count
  std::map<uint32_t, std::string> opcode_samples;    // opcode: an example's words
  std::map<uint32_t, uint64_t> registers;            // non-context register: writes
  std::map<uint32_t, uint32_t> register_values;      // its last value
} g_stats;
std::mutex g_mutex;
Clock::time_point g_last_log = Clock::now();
// Kick traces: the first ones, a burst every 10 s, and rare packets.
uint32_t g_trace_kicks = 60;
Clock::time_point g_last_trace = Clock::now();
uint32_t g_rare_traces = 300;
bool g_rare = false;  // the walk met a rare packet
std::atomic<int> g_tiling_logs{400};  // see sub_822B1888

uint32_t ReadPhysical(uint8_t* base, uint32_t physical) {
  const uint8_t* p = PhysicalHostAddress(base, physical & 0x1FFFFFFCu);
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

std::string Words(uint8_t* base, uint32_t address, uint32_t count) {
  std::string out;
  for (uint32_t i = 0; i < count && i < 8; i++) {
    out += std::format("{}{:08X}", i ? " " : "", ReadPhysical(base, address + 4 * i));
  }
  return out;
}

// Size in words, as INDIRECT_BUFFER takes it. Recurses into indirect buffers.
void WalkBuffer(uint8_t* base, uint32_t address, uint32_t size, int depth, std::string* trace) {
  Stats& s = g_stats;
  s.buffers++;
  s.words += size;
  address &= 0x1FFFFFFFu;
  if (size > 0x100000 || address + 4 * size > kPhysicalMemorySize) {
    s.unreadable++;
    return;
  }
  uint32_t i = 0;
  while (i < size) {
    uint32_t header = ReadPhysical(base, address + 4 * i);
    uint32_t type = header >> 30;
    if (type == 0) {
      uint32_t count = ((header >> 16) & 0x3FFF) + 1;
      uint32_t first = header & 0x7FFF;
      bool one_register = (header >> 15) & 1;
      for (uint32_t k = 0; k < count; k++) {
        uint32_t reg = one_register ? first : first + k;
        if (reg < 0x2000) {
          // Scratch registers (written back to memory) and their set-up.
          g_rare |= (reg >= 0x578 && reg <= 0x57F) || reg == 0x1DC || reg == 0x1DD;
          s.registers[reg]++;
          s.register_values[reg] = ReadPhysical(base, address + 4 * (i + 1 + k));
          if (trace) {
            *trace += std::format(" [reg {:04X}={:08X}]", reg, s.register_values[reg]);
          }
        }
      }
      i += 1 + count;
    } else if (type == 1) {
      uint32_t regs[2] = {header & 0x7FF, (header >> 11) & 0x7FF};
      for (uint32_t k = 0; k < 2; k++) {
        if (regs[k] < 0x2000) {
          s.registers[regs[k]]++;
          s.register_values[regs[k]] = ReadPhysical(base, address + 4 * (i + 1 + k));
        }
      }
      i += 3;
    } else if (type == 2) {
      i += 1;
    } else {
      uint32_t opcode = (header >> 8) & 0x7F;
      uint32_t count = ((header >> 16) & 0x3FFF) + 1;
      s.opcodes[opcode]++;
      uint32_t payload = address + 4 * (i + 1);
      if (HasOutsideEffect(opcode)) {
        // All but the fences, the coherency waits, cache events and swaps.
        g_rare |= opcode != 0x58 && opcode != 0x3C && opcode != 0x46 && opcode != 0x64;
        s.opcode_samples[opcode] = Words(base, payload, count);
        if (trace) {
          *trace += std::format(" [{} {}]", OpcodeName(opcode), Words(base, payload, count));
        }
      }
      if ((opcode == 0x3F || opcode == 0x37) && depth < 4) {
        WalkBuffer(base, ReadPhysical(base, payload), ReadPhysical(base, payload + 4) & 0xFFFFF,
                   depth + 1, trace);
      }
      i += 1 + count;
    }
  }
}

std::string ProgressBlock(uint8_t* base, uint32_t device) {
  uint32_t block = guest::LoadU32(base, device + kDeviceProgressBlock);
  if (!block) {
    return "no progress block";
  }
  return std::format("block {:08X}: +0 {:08X} +4 {:08X} +8 {:08X} +60 {:08X}; command position "
                     "{:08X}, primary write {:08X}, pending kicks {}, vblanks {}",
                     block, guest::LoadU32(base, block), guest::LoadU32(base, block + 4),
                     guest::LoadU32(base, block + 8), guest::LoadU32(base, block + 60),
                     guest::LoadU32(base, device + kDeviceCommandPosition),
                     guest::LoadU32(base, device + kDevicePrimaryWrite),
                     guest::LoadU32(base, device + kDevicePendingKicks),
                     guest::LoadU32(base, device + kDeviceVblankCount));
}

void LogStats(uint8_t* base, uint32_t device) {
  Stats& s = g_stats;
  std::string opcodes;
  for (auto& [opcode, count] : s.opcodes) {
    opcodes += std::format(" {}({:02X})={}", OpcodeName(opcode), opcode, count);
  }
  SBX_LOG_INFO("renderer: gpu: {} kicks ({} by the other path), {} buffers, {} words "
               "({} unreadable); type-3 packets:{}",
               s.kicks, s.kicks_other_path, s.buffers, s.words, s.unreadable, opcodes);
  for (auto& [opcode, sample] : s.opcode_samples) {
    SBX_LOG_INFO("renderer: gpu: e.g. {} {}", OpcodeName(opcode), sample);
  }
  std::string registers;
  for (auto& [reg, count] : s.registers) {
    registers += std::format(" {:04X}={} (last {:08X})", reg, count, s.register_values[reg]);
  }
  SBX_LOG_INFO("renderer: gpu: register writes below 0x2000:{}", registers);
  SBX_LOG_INFO("renderer: gpu: {}", ProgressBlock(base, device));
  s = Stats{};
}


// Exclusive mode: the GPU's effects outside itself, as the SDK's
// command_processor.cpp makes them.
struct Effects {
  // Non-context registers, as last written.
  std::array<uint32_t, 0x2000> registers{};
  uint64_t fences = 0, scratch_writes = 0, memory_writes = 0, interrupts = 0, callbacks = 0,
           kicks = 0, words = 0, worker_wakes_skipped = 0;
  std::map<uint32_t, uint64_t> unhandled;  // opcode: count
  // Latest changes of progress block +4 (the GPU's ring position) and the
  // packet that made each, for the ring wait's log.
  struct ProgressWrite {
    uint32_t packet = 0, header = 0, value = 0;
  };
  std::array<ProgressWrite, 8> progress_writes{};
  uint32_t next_progress_write = 0;
} g_effects;

void StorePhysical(uint8_t* base, uint32_t address, uint32_t value) {
  // Endianness in the address's low bits as the GPU takes it; the game uses
  // 8-in-32 (2), the guest's own order. 0 (none) stores it little-endian.
  uint32_t endian = address & 3;
  uint8_t* p = PhysicalHostAddress(base, address & 0x1FFFFFFCu);
  if (endian == 0) {
    p[0] = uint8_t(value); p[1] = uint8_t(value >> 8);
    p[2] = uint8_t(value >> 16); p[3] = uint8_t(value >> 24);
    return;
  }
  if (endian == 1) {  // 8-in-16
    value = ((value & 0xFF00FF00u) >> 8) | ((value & 0x00FF00FFu) << 8);
    value = (value >> 16) | (value << 16);
  } else if (endian == 3) {  // 16-in-32
    value = (value >> 16) | (value << 16);
  }
  p[0] = uint8_t(value >> 24); p[1] = uint8_t(value >> 16);
  p[2] = uint8_t(value >> 8); p[3] = uint8_t(value);
}

uint32_t LoadPhysical(uint8_t* base, uint32_t address) {
  uint32_t value = ReadPhysical(base, address);  // big-endian, i.e. 8-in-32
  uint32_t endian = address & 3;
  if (endian == 0) {
    value = __builtin_bswap32(value);
  } else if (endian == 1) {
    value = (value >> 16) | (value << 16);
    value = ((value & 0xFF00FF00u) >> 8) | ((value & 0x00FF00FFu) << 8);
  } else if (endian == 3) {
    value = (value >> 16) | (value << 16);
  }
  return value;
}

void WriteRegister(uint8_t* base, uint32_t reg, uint32_t value) {
  Effects& e = g_effects;
  if (reg >= 0x2000) {
    return;  // context registers: the GPU's own state
  }
  e.registers[reg] = value;
  // The scratch registers write back to memory where SCRATCH_UMSK says so.
  if (reg >= 0x578 && reg <= 0x57F && (e.registers[0x1DC] >> (reg - 0x578)) & 1) {
    StorePhysical(base, (e.registers[0x1DD] + 4 * (reg - 0x578)) | 2, value);
    e.scratch_writes++;
  }
}

bool Compare(uint32_t function, uint32_t value, uint32_t reference) {
  switch (function & 7) {
    case 1: return value < reference;
    case 2: return value <= reference;
    case 3: return value == reference;
    case 4: return value != reference;
    case 5: return value >= reference;
    case 6: return value > reference;
    case 7: return true;
    default: return false;
  }
}

// INTERRUPT on the CPUs in `mask`, as sub_8229B878 (source 1) does: call
// callback block +16 (scratch 4) with +20 (scratch 5) unless 0BADF00D, then
// clear the CPU's bit in +0. PCR +268 is set to the packet's CPU for the call:
// sub_822B1748 wakes that CPU's worker, and using the caller's CPU hung
// loading screens.
void Interrupt(guest::Guest& g, uint32_t device, uint32_t mask) {
  uint8_t* base = g.base;
  PPCContext& ctx = g.ctx;
  Effects& e = g_effects;
  uint32_t block = guest::LoadU32(base, device + kDeviceCallbackBlock);
  for (uint32_t cpu = 0; cpu < 6; cpu++) {
    if (!(mask & (1u << cpu)) || !block) {
      continue;
    }
    e.interrupts++;
    uint32_t function = guest::LoadU32(base, block + 16);
    if (function == kDeferredKickWorkerCallback) {
      // No deferred kicks exist (see sub_8229C1F8).
      e.worker_wakes_skipped++;
    } else if (function == 0x0BADF00D) {
      SBX_LOG_ERROR("renderer: gpu: interrupt with no callback (0BADF00D)");
    } else if (function) {
      e.callbacks++;
      uint32_t own_cpu = guest::LoadU8(base, ctx.r13.u32 + 268);
      SBX_LOG_INFO("renderer: gpu: interrupt on cpu {} (the kicking thread's is {}): "
                   "calling {:08X}({:08X})",
                   cpu, own_cpu, function, guest::LoadU32(base, block + 20));
      PPCContext saved = ctx;
      guest::StoreU8(base, ctx.r13.u32 + 268, uint8_t(cpu));
      g.CallAddress(function, guest::LoadU32(base, block + 20));
      ctx = saved;
      guest::StoreU8(base, ctx.r13.u32 + 268, uint8_t(own_cpu));
    }
    guest::StoreU32(base, block, guest::LoadU32(base, block) & ~(1u << cpu) & 0x3F);
  }
}

void ApplyBuffer(guest::Guest& g, uint32_t device, uint32_t address, uint32_t size, int depth) {
  uint8_t* base = g.base;
  Effects& e = g_effects;
  e.words += size;
  address &= 0x1FFFFFFFu;
  if (size > 0x100000 || address + 4 * size > kPhysicalMemorySize) {
    SBX_LOG_ERROR("renderer: gpu: buffer {:08X} of {} words out of memory", address, size);
    return;
  }
  auto word = [&](uint32_t i) { return ReadPhysical(base, address + 4 * i); };
  // Which packet moves the progress block's +4: checked before each packet.
  const uint32_t block = guest::LoadU32(base, device + kDeviceProgressBlock);
  uint32_t progress = block ? guest::LoadU32(base, block + 4) : 0;
  uint32_t last_packet = 0, last_header = 0;
  auto note_progress = [&]() {
    if (!block) {
      return;
    }
    const uint32_t now = guest::LoadU32(base, block + 4);
    if (now != progress) {
      e.progress_writes[e.next_progress_write++ % e.progress_writes.size()] = {
          last_packet, last_header, now};
      progress = now;
    }
  };
  uint32_t i = 0;
  while (i < size) {
    note_progress();
    uint32_t header = word(i);
    last_packet = address + 4 * i;
    last_header = header;
    uint32_t type = header >> 30;
    if (type == 0) {
      uint32_t count = ((header >> 16) & 0x3FFF) + 1;
      uint32_t first = header & 0x7FFF;
      if (first < 0x2000) {
        bool one_register = (header >> 15) & 1;
        for (uint32_t k = 0; k < count; k++) {
          WriteRegister(base, one_register ? first : first + k, word(i + 1 + k));
        }
      }
      i += 1 + count;
      continue;
    }
    if (type == 1) {
      WriteRegister(base, header & 0x7FF, word(i + 1));
      WriteRegister(base, (header >> 11) & 0x7FF, word(i + 2));
      i += 3;
      continue;
    }
    if (type == 2) {
      i += 1;
      continue;
    }
    uint32_t opcode = (header >> 8) & 0x7F;
    uint32_t count = ((header >> 16) & 0x3FFF) + 1;
    uint32_t p = i + 1;
    switch (opcode) {
      case 0x3F:  // INDIRECT_BUFFER
      case 0x37:  // INDIRECT_BUFFER_PFD
        if (depth < 4) {
          ApplyBuffer(g, device, word(p), word(p + 1) & 0xFFFFF, depth + 1);
        }
        break;
      case 0x58: {  // EVENT_WRITE_SHD: the fences
        uint32_t initiator = word(p);
        // Bit 31 writes the GPU's swap and vblank counter instead (not seen).
        if (initiator >> 31) {
          e.unhandled[0x158]++;
        }
        StorePhysical(base, word(p + 1), word(p + 2));
        e.fences++;
        break;
      }
      case 0x3D:  // MEM_WRITE
        for (uint32_t k = 1; k < count; k++) {
          StorePhysical(base, word(p) + 4 * (k - 1), word(p + k));
        }
        e.memory_writes++;
        break;
      case 0x3E: {  // REG_TO_MEM
        uint32_t reg = word(p);
        StorePhysical(base, word(p + 1), reg < 0x2000 ? e.registers[reg] : 0);
        e.memory_writes++;
        break;
      }
      case 0x21: {  // REG_RMW
        uint32_t info = word(p), reg = info & 0x1FFF;
        if (reg < 0x2000) {
          uint32_t and_mask = word(p + 1), or_mask = word(p + 2);
          uint32_t value = e.registers[reg];
          value &= (info >> 31) ? e.registers[and_mask & 0x1FFF] : and_mask;
          value |= ((info >> 30) & 1) ? e.registers[or_mask & 0x1FFF] : or_mask;
          WriteRegister(base, reg, value);
        }
        break;
      }
      case 0x45: {  // COND_WRITE
        uint32_t info = word(p), poll = word(p + 1);
        uint32_t value = (info & 0x10) ? LoadPhysical(base, poll)
                                       : poll < 0x2000 ? e.registers[poll] : 0;
        if (Compare(info, value & word(p + 3), word(p + 2))) {
          if (info & 0x100) {
            StorePhysical(base, word(p + 4), word(p + 5));
            e.memory_writes++;
          } else {
            WriteRegister(base, word(p + 4), word(p + 5));
          }
        }
        break;
      }
      case 0x54:  // INTERRUPT
        Interrupt(g, device, word(p));
        break;
      // No effect outside the GPU.
      case 0x3C:  // WAIT_REG_MEM
      case 0x64:  // XE_SWAP
        break;
      case 0x46:  // EVENT_WRITE
        if (count > 1) {
          e.unhandled[opcode]++;
        }
        break;
      case 0x23: case 0x2C: case 0x4F: case 0x59: case 0x5A: case 0x5B:
        e.unhandled[opcode]++;  // queries, extents and the like: not seen yet
        break;
      default:
        break;
    }
    i += 1 + count;
  }
  note_progress();
}

void LogEffects() {
  Effects& e = g_effects;
  std::string unhandled;
  for (auto& [opcode, count] : e.unhandled) {
    unhandled += std::format(" {}({:02X})={}", OpcodeName(opcode & 0xFF), opcode, count);
  }
  SBX_LOG_INFO_IF(native_renderer_log_stats,
                  "renderer: exclusive: {} kicks ({} words) made by us: {} fences, {} scratch "
                  "write-backs, {} memory writes, {} interrupts ({} callbacks, {} deferred kick "
                  "worker wakes skipped); unhandled:{}",
                  e.kicks, e.words, e.fences, e.scratch_writes, e.memory_writes, e.interrupts,
                  e.callbacks, e.worker_wakes_skipped, unhandled.empty() ? " none" : unhandled);
  e.kicks = e.words = e.fences = e.scratch_writes = e.memory_writes = e.interrupts = e.callbacks =
      e.worker_wakes_skipped = 0;
  e.unhandled.clear();
}
}  // namespace
}  // namespace renderer

// RingWait (sub_8229B600: r3 device, r4 ring address, r5 segment), called by
// the ring allocator (sub_8229BAD8), polls (sub_8229B2A0) until progress
// block +4 passes the room it wants. A wait over 2 s is logged once.
//
// The allocator's own wait (from 8229BBD0) is skipped: everything kicked is
// already done, so the room is free. Waiting could hang: after the ring
// wraps, the room can be just past the latest fence, which only a later kick
// from this same thread would report.
namespace renderer {
namespace {

struct KickRecord {
  uint32_t address = 0, size = 0, lr = 0, cpu = 0, progress = 0;  // progress: block +4 after
};
std::mutex g_kicks_mutex;
std::array<KickRecord, 16> g_recent_kicks;
uint32_t g_next_kick = 0;

// The CPU the calling thread runs on (its PCR's +268).
uint32_t Cpu(guest::Guest& g) {
  return guest::LoadU8(g.base, g.ctx.r13.u32 + 268);
}

void RecordKick(guest::Guest& g, uint32_t device, uint32_t address, uint32_t size,
                uint32_t caller) {
  uint8_t* base = g.base;
  uint32_t block = guest::LoadU32(base, device + kDeviceProgressBlock);
  std::lock_guard lock(g_kicks_mutex);
  g_recent_kicks[g_next_kick++ % g_recent_kicks.size()] = {
      address, size, caller, Cpu(g), block ? guest::LoadU32(base, block + 4) : 0};
}

std::string RecentKicks() {
  std::lock_guard lock(g_kicks_mutex);
  std::string out;
  const uint32_t count = std::min<uint32_t>(g_next_kick, g_recent_kicks.size());
  for (uint32_t i = 0; i < count; i++) {
    const KickRecord& k = g_recent_kicks[(g_next_kick - count + i) % g_recent_kicks.size()];
    out += std::format(" [{:08X} {} words, lr {:08X}, cpu {}, +4 after {:08X}]", k.address,
                       k.size, k.lr, k.cpu, k.progress);
  }
  return out;
}

struct RingWait {
  bool active = false, logged = false;
  uint32_t device = 0, address = 0, segment = 0, caller = 0;
  Clock::time_point start;
};
thread_local RingWait g_ring_wait;

std::string TailWords(uint8_t* base, uint32_t address, uint32_t size, uint32_t count) {
  std::string out;
  address &= 0x1FFFFFFFu;
  if (size > 0x100000 || address + 4 * size > kPhysicalMemorySize) {
    return "unreadable";
  }
  for (uint32_t i = size > count ? size - count : 0; i < size; i++) {
    out += std::format("{}{:08X}", out.empty() ? "" : " ", ReadPhysical(base, address + 4 * i));
  }
  return out;
}

void LogRingWait(uint8_t* base, const RingWait& w, double seconds) {
  auto field = [&](uint32_t offset) { return guest::LoadU32(base, w.device + offset); };
  SBX_LOG_ERROR("renderer: gpu: ring wait for {:.1f} s (from {:08X}): address {:08X}, "
                "segment {}; {}; ring 13724 {:08X} 13728 {:08X} 13736 {:08X} 13740 {:08X} "
                "13744 {:08X} 13748 {:08X} 13752 {:08X} 13756 {:08X}; 13184 {:08X} 13188 "
                "{:08X}; flags {:02X}; {} kicks, {} fences, {} scratch writes; latest kicks:{}",
                seconds, w.caller, w.address, w.segment, ProgressBlock(base, w.device),
                field(13724), field(13728), field(13736), field(13740), field(13744),
                field(13748), field(13752), field(13756), field(13184), field(13188),
                guest::LoadU8(base, w.device + kDeviceFlags), g_effects.kicks, g_effects.fences,
                g_effects.scratch_writes, RecentKicks());
  std::string writes;
  const Effects& e = g_effects;
  const uint32_t count = std::min<uint32_t>(e.next_progress_write, e.progress_writes.size());
  for (uint32_t i = 0; i < count; i++) {
    const auto& write =
        e.progress_writes[(e.next_progress_write - count + i) % e.progress_writes.size()];
    writes += std::format(" [{:08X} by packet {:08X} at {:08X}]", write.value, write.header,
                          write.packet);
  }
  SBX_LOG_ERROR("renderer: gpu: ring wait: the latest progress (+4) writes:{}", writes);
  std::lock_guard lock(g_kicks_mutex);
  for (uint32_t back = 1; back <= 4 && back <= g_next_kick; back++) {
    const KickRecord& k = g_recent_kicks[(g_next_kick - back) % g_recent_kicks.size()];
    SBX_LOG_ERROR("renderer: gpu: ring wait: kick {:08X} ({} words) ends: {}", k.address,
                  k.size, TailWords(base, k.address, k.size, 24));
  }
}

}  // namespace
}  // namespace renderer

// The ring wait, logged; the ring allocator's own wait (its return address
// `caller` 0x8229BBD0) skipped.
void renderer::WaitForRing(guest::Guest& g, uint32_t device, uint32_t end, uint32_t pass,
                           uint32_t caller) {
  constexpr uint32_t kRingAllocatorWait = 0x8229BBD0;  // sub_8229BAD8's call
  if (caller == kRingAllocatorWait) {
    return;
  }
  g_ring_wait = {true, false, device, end, pass, caller, Clock::now()};
  renderer::device::link::RingWait(g, device, end, pass);
  if (g_ring_wait.logged) {
    const double seconds =
        std::chrono::duration<double>(Clock::now() - g_ring_wait.start).count();
    SBX_LOG_ERROR("renderer: gpu: ring wait ended after {:.1f} s; {}", seconds,
                  ProgressBlock(g.base, g_ring_wait.device));
  }
  g_ring_wait.active = false;
}

extern "C" GUEST_FUNC(sub_8229B600) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  renderer::WaitForRing(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, uint32_t(ctx.lr));
}

// The wait's poll: 1 to keep waiting.
uint32_t renderer::PollGpuWait(guest::Guest& g, uint32_t wait) {
  const uint32_t keep_waiting =
      renderer::device::link::PollWait(g, *guest::At<renderer::device::GpuWait>(wait)) ? 1 : 0;
  RingWait& w = g_ring_wait;
  if (w.active && !w.logged) {
    const double seconds = std::chrono::duration<double>(Clock::now() - w.start).count();
    if (seconds >= 2.0) {
      w.logged = true;
      LogRingWait(g.base, w, seconds);
    }
  }
  return keep_waiting;
}

// r3 the wait's state.
extern "C" GUEST_FUNC(sub_8229B2A0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = renderer::PollGpuWait(g, ctx.r3.u32);
}

// The kick: `count` (size in words, address) pairs at `pairs`.
void renderer::KickGpu(guest::Guest& g, uint32_t device, uint32_t pairs, uint32_t count,
                       uint32_t caller) {
  uint8_t* base = g.base;
  if (SBX_GET(native_renderer_log_gpu)) {
    std::lock_guard lock(g_mutex);
    Stats& s = g_stats;
    s.kicks++;
    bool other_path = guest::LoadU8(base, device + kDeviceFlags) & kDeviceFlagsOtherPath;
    s.kicks_other_path += other_path;
    auto now = Clock::now();
    if (!g_trace_kicks && now - g_last_trace >= std::chrono::seconds(10)) {
      g_trace_kicks = 40;
      g_last_trace = now;
    }
    g_rare = false;
    for (uint32_t i = 0; i < count; i++) {
      WalkBuffer(base, guest::LoadU32(base, pairs + 8 * i + 4),
                 guest::LoadU32(base, pairs + 8 * i), 0, nullptr);
    }
    bool rare = g_rare && g_rare_traces;
    if (g_trace_kicks || rare) {
      g_rare_traces -= rare;
      // Walked again for the trace (stats count it twice; it's rare).
      std::string trace;
      for (uint32_t i = 0; i < count; i++) {
        uint32_t size = guest::LoadU32(base, pairs + 8 * i);
        uint32_t address = guest::LoadU32(base, pairs + 8 * i + 4);
        trace += std::format(" buffer {:08X} {} words:", address, size);
        WalkBuffer(base, address, size, 0, &trace);
      }
      g_trace_kicks -= g_trace_kicks != 0;
      SBX_LOG_INFO("renderer: gpu: kick (from {:08X}{}): {};{}", caller,
                   other_path ? ", other path" : "", ProgressBlock(base, device), trace);
    }
    if (now - g_last_log >= std::chrono::seconds(5)) {
      g_last_log = now;
      LogStats(base, device);
    }
  }
  g_effects.kicks++;
  if (uint32_t cpu = Cpu(g); cpu != 1 && SBX_GET(native_renderer_log_gpu) && g_tiling_logs > 0) {
    g_tiling_logs--;
    std::string buffers;
    for (uint32_t i = 0; i < count; i++) {
      buffers += std::format(" {:08X} ({} words)", guest::LoadU32(base, pairs + 8 * i + 4),
                             guest::LoadU32(base, pairs + 8 * i));
    }
    SBX_LOG_INFO("renderer: tiling: kick on cpu {} (from {:08X}):{}", cpu, caller, buffers);
  }
  for (uint32_t i = 0; i < count; i++) {
    const uint32_t address = guest::LoadU32(base, pairs + 8 * i + 4);
    const uint32_t size = guest::LoadU32(base, pairs + 8 * i);
    ApplyBuffer(g, device, address, size, 0);
    RecordKick(g, device, address, size, caller);
  }
  static Clock::time_point last_log = Clock::now();
  if (auto now = Clock::now(); now - last_log >= std::chrono::seconds(5)) {
    last_log = now;
    LogEffects();
  }
}

// r3 device, r4 pairs of (size in words, address), r5 pair count.
extern "C" GUEST_FUNC(sub_8229BDA8) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  renderer::KickGpu(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, uint32_t(ctx.lr));
}

// Tiling's worker, logging only: EndTiling (sub_825A47F0) -> sub_822B1888
// inserts sub_822B1748, which wakes CPU 2's worker (sub_822B1678), which runs
// sub_822B1450.
namespace renderer {
namespace {
bool TilingLog() {
  return SBX_GET(native_renderer_log_gpu) && g_tiling_logs.fetch_sub(1) > 0;
}
}  // namespace
}  // namespace renderer

// The tiling kick: 1 when out of memory.
uint32_t renderer::KickTiling(guest::Guest& g, uint32_t device, uint32_t tiles,
                              uint32_t processors, uint32_t caller) {
  if (renderer::TilingLog()) {
    SBX_LOG_INFO("renderer: tiling: insert worker callback (822B1888) on cpu {}: r4 {:08X} "
                 "r5 {:08X}, from {:08X}",
                 renderer::Cpu(g), tiles, processors, caller);
  }
  return renderer::device::link::KickTiling(g, device, tiles, processors);
}

extern "C" GUEST_FUNC(sub_822B1888) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = renderer::KickTiling(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, uint32_t(ctx.lr));
}

extern "C" GUEST_FUNC(sub_822B1748) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  if (renderer::TilingLog()) {
    SBX_LOG_INFO("renderer: tiling: callback 822B1748({:08X}) on cpu {}", ctx.r3.u32,
                 renderer::Cpu(g));
  }
  ctx.r3.u64 = renderer::device::link::WakeTilingWorker(g, ctx.r3.u32);
}

// The tiling worker's job.
void renderer::RunTilingWorkerJob(guest::Guest& g, uint32_t block) {
  uint8_t* base = g.base;
  bool log = renderer::TilingLog();
  uint32_t state = log ? guest::LoadU32(base, block) : 0;
  if (log) {
    SBX_LOG_INFO("renderer: tiling: worker job 822B1450({:08X}) on cpu {}: +0 {:08X} +4 "
                 "{:08X}; state +4 {:08X} +396 {:08X}",
                 block, renderer::Cpu(g), state, guest::LoadU32(base, block + 4),
                 state ? guest::LoadU32(base, state + 4) : 0,
                 state ? guest::LoadU32(base, state + 396) : 0);
  }
  renderer::device::link::RunTilingJob(g, block);
  if (log) {
    SBX_LOG_INFO("renderer: tiling: worker job done on cpu {}: state +4 {:08X} +396 {:08X}",
                 renderer::Cpu(g), state ? guest::LoadU32(base, state + 4) : 0,
                 state ? guest::LoadU32(base, state + 396) : 0);
  }
}

extern "C" GUEST_FUNC(sub_822B1450) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  renderer::RunTilingWorkerJob(g, ctx.r3.u32);
}

// Deferred kick (sub_8229C1F8): `room` returned as is, `address` and `words`
// the buffer, `interrupts` the interrupts it will raise, `list` the deferred
// list (device +13036). Every kick completes at once here, so kick straight
// away and leave kDevicePendingKicks at 0. Delivering the interrupts instead
// races the worker against the render thread and hangs loading screens.
uint32_t renderer::KickDeferred(guest::Guest& g, uint32_t device, uint32_t room, uint32_t address,
                                uint32_t words, uint32_t interrupts, uint32_t list,
                                uint32_t caller) {
  guest::StackFrame frame(g.ctx, 96);
  uint32_t pair = frame.Local(80);
  guest::StoreU32(g.base, pair, words);
  guest::StoreU32(g.base, pair + 4, address);
  KickGpu(g, device, pair, 1, caller);
  return room;
}

// r3 device, r4 returned as is, r5 address, r6 size in words, r7 interrupts,
// r8 the deferred list.
extern "C" GUEST_FUNC(sub_8229C1F8) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = renderer::KickDeferred(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                      ctx.r7.u32, ctx.r8.u32, uint32_t(ctx.lr));
}
