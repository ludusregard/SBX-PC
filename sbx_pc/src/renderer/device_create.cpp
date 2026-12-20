// renderer::device's creation and release (device_create.h): CreateDevice and
// the device's Release with what they set up and tear down, written as the
// library writes them.

#include "renderer/device_create.h"
#include "renderer/device_calls.h"
#include "game/xapi.h"

#include "game/memory.h"
#include "renderer/buffers.h"
#include "renderer/device_link.h"
#include "renderer/device_object.h"
#include "renderer/device_present.h"
#include "renderer/device_resources.h"

#include "base/settings.h"
#include "game/c_runtime.h"
#include "game/threads.h"
#include "guest/kernel/imports.h"
#include "guest/kernel/objects.h"
#include "guest/kernel/sync.h"
#include "guest/kernel/video.h"
#include "renderer/device_calls.h"
#include "renderer/draw_packets.h"
#include "renderer/gpu_link.h"
#include "renderer/resource_hooks.h"

#include <algorithm>
#include <bit>
#include <cstddef>

namespace renderer::device {
namespace create {
namespace {

using guest::AddressOf;
using guest::At;
using guest::StackFrame;
using link::CommandWriter;
using u16_be = guest::u16_be;

DeviceObject& Device(uint32_t device) { return *At<DeviceObject>(device); }
u32_be& Word(uint32_t address) { return *At<u32_be>(address); }

// --- The library's constants and words ---

constexpr uint32_t kOutOfMemory = 0x8007000E;  // E_OUTOFMEMORY
// CreateDevice's device type that records commands into a buffer.
constexpr uint32_t kRecordingDevice = 2;
constexpr uint32_t kDeviceBytes = sizeof(DeviceObject);
constexpr uint32_t kDeviceAlignment = 128;

// The creation flags: no tiling workers; the processors the workers run on
// (bits 24-29, a bit each); the default, processor 2.
constexpr uint32_t kNoTilingWorkers = 0x100;
constexpr uint32_t kWorkerProcessors = 0x3F000000;
constexpr uint32_t kDefaultWorkerProcessor = 0x04000000;
constexpr uint32_t kFirstWorkerProcessor = 0x01000000;

// XMemAlloc and XMemFree's attributes (the library's).
constexpr uint32_t kDeviceAttributes = 0x24800000;       // the device; a block's record
constexpr uint32_t kPhysicalAttributes = 0xB5800000;     // the spare buffer, the primary ring
constexpr uint32_t kPhysicalFreeAttributes = 0xB1800000;
constexpr uint32_t kRingAttributes = 0x87800000;         // | 0x30000000 below 512 KB
constexpr uint32_t kSmallRingAttributes = 0x30000000;
constexpr uint32_t kSmallRingBytes = 0x80000;
constexpr uint32_t kProgressBlockAttributes = 0xA5800000;
constexpr uint32_t kInterruptBlockAttributes = 0x95800000;
constexpr uint32_t kProgressBlockBytes = 96;
constexpr uint32_t kInterruptBlockBytes = 32;
// The progress block's word the GPU writes its ring read position into.
constexpr uint32_t kProgressReadPosition = 60;
// The progress block's word the kernel's system command buffer marks.
constexpr uint32_t kProgressSystemMark = 8;

// The spare buffer (the commands' room when the ring has none).
constexpr uint32_t kSpareBytes = 4800;
constexpr uint32_t kSegmentReserve = 160;

// The ring's defaults: the primary ring 32 KB, the ring 2 MB in 32 segments.
constexpr uint32_t kDefaultPrimaryBytes = 0x8000;
constexpr uint32_t kDefaultRingBytes = 0x200000;
constexpr uint32_t kDefaultSegments = 32;
// The ring's last word, and the GPU commands' filler.
constexpr uint32_t kBadFood = 0x0BADF00D;
// The first fence.
constexpr uint32_t kFirstFence = 3;
// The ring position's pass bits.
constexpr uint32_t kWrapBits = 3;
// The largest read position write-back size (as a power of two).
constexpr uint32_t kMaxWriteBackShift = 19;

// The image's import slots of the kernel's variables: the global device and
// the graphics monitor's routine (threads.h has the debug monitor's).
constexpr uint32_t kDevicePointerSlot = 0x820007A0;
// The debug monitor's record: +32 the graphics record (its first word its
// size, +4/+8 and +24/+28 where the device's words are).
constexpr uint32_t kMonitorGraphicsRecord = 32;
constexpr uint32_t kGraphicsRecordShortSize = 8;

// The library's words.
constexpr uint32_t kDeviceWordSource = 0x82628E30;  // copied into the device's unknown_10880
// The render and sampler states' tables: getter, setter and default each.
constexpr uint32_t kRenderStateTable = 0x82628848;
constexpr uint32_t kSamplerStateTable = 0x82628CD8;
// The title terminate notification's registration (its routine 0x822A9B78).
constexpr uint32_t kTerminateRegistration = 0x82629000;
// Nonzero when the GPU's start-up training failed (the GPU link's first
// segment then waits for the GPU).
constexpr uint32_t kTrainingFailed = 0x82955D2C;
// The start-up commands' words the library keeps.
constexpr uint32_t kStartupWord1 = 0x82955D4C;  // nonzero: register 0xC85 gets it
constexpr uint32_t kStartupWord2 = 0x82955D50;
constexpr uint32_t kStartupWord3 = 0x82955D54;
// Cleared as the monitor's callbacks are registered.
constexpr uint32_t kMonitorWord = 0x82956274;
// The time base's 1 (read-only, 0x82000A20).
constexpr float kOne = 1.0f;

// Read-only image data: the failed training's message; the primary ring's
// start-up record's eight words; the texture coordinates' sizes (a byte per
// FVF size code) and their declaration types (a word per size in bytes).
constexpr uint32_t kTrainingFailedText = 0x82013BF0;
constexpr uint32_t kPrimaryStartWords = 0x82013254;
constexpr uint32_t kTexCoordSizes = 0x820133B0;
// The engines' start-up tables (handed to the kernel).
constexpr uint32_t kEngineTable1 = 0x820142A0;
constexpr uint32_t kEngineTable2 = 0x82014720;
constexpr uint32_t kEngineInitWord = 0x0A4E0000;

// The library's functions handed on as addresses.
constexpr uint32_t kRingAllocator = 0x8229BAD8;
constexpr uint32_t kInterruptCallback = 0x8229B878;  // never called: SBX's kernel has no GPU interrupt
constexpr uint32_t kEnginesCallback = 0x822A9B58;
constexpr uint32_t kTilingWorkerThread = 0x822B1678;
// The graphics monitor's callbacks (only the monitor calls them; SBX has none).
constexpr uint32_t kMonitorCallback28 = 0x822ADB10;
constexpr uint32_t kMonitorCallback47 = 0x822AE4A0;

// The GPU's engine registers the engines' callback writes.
constexpr uint32_t kEngineRegister1 = 0x7FC83214;
constexpr uint32_t kEngineRegister2 = 0x7FC83408;

// The front buffer's formats: an A8R8G8B8 front buffer is made X8R8G8B8, and
// both kept little-endian (the kernel's scan-out reads them so).
constexpr uint32_t kFrontBufferDefault = 0x28280106;
constexpr uint32_t kFrontBufferWithAlpha = 0x28280186;
constexpr uint32_t kFrontBuffer10Bit = 0x282801B6;
constexpr uint32_t kFrontBuffer10BitNoAlpha = 0x28280136;
constexpr uint32_t kFrontBufferBigEndian = 0x18280106;
constexpr uint32_t kFrontBuffer10BitBigEndian = 0x18280136;

// Flag 0x20 at +10929: the presentation is set up (InitPresentation).
constexpr uint8_t kPresentationMade = 0x20;

// FVF codes.
namespace fvf {
constexpr uint32_t kPositionMask = 0x400E;
constexpr uint32_t kXyz = 0x2, kXyzRhw = 0x4, kXyzB1 = 0x6, kXyzB2 = 0x8, kXyzB3 = 0xA;
constexpr uint32_t kXyzB4 = 0xC, kXyzB5 = 0xE, kXyzW = 0x4002;
constexpr uint32_t kNormal = 0x10, kPointSize = 0x20, kDiffuse = 0x40, kSpecular = 0x80;
constexpr uint32_t kLastBetaUByte4 = 0x1000, kLastBetaColor = 0x8000;
}  // namespace fvf
// Vertex declaration types.
namespace decl_type {
constexpr uint32_t kFloat1 = 0x2C83A4, kFloat2 = 0x2C23A5, kFloat3 = 0x2A23B9;
constexpr uint32_t kFloat4 = 0x1A23A6, kColor = 0x182886, kUByte4 = 0x1A2286;
constexpr uint32_t kUnused = 0xFFFFFFFF;
}  // namespace decl_type
// Vertex element usages.
namespace usage {
constexpr uint8_t kPosition = 0, kBlendWeight = 1, kBlendIndices = 2, kNormal = 3;
constexpr uint8_t kPointSize = 4, kTexCoord = 5, kColor = 10;
}  // namespace usage
constexpr uint32_t kFvfStart = fvf::kXyz;
constexpr uint32_t kFvfDeclarationKind = 5;  // ResourceKind::kVertexDeclaration
// The other-state dirty flags SetFVF sets (the declaration and the streams).
constexpr uint64_t kFvfDirty = other_state::kVertexShader | other_state::kVertexFetch;

// GPU command words.
constexpr uint32_t kWaitUntilRegister = 0x000005C8;
constexpr uint32_t kWaitUntilIdle = 0x00020000;
constexpr uint32_t kWorkerFenceWrite = 0xC0025800;  // three words: kind 3, address, value
constexpr uint32_t kWorkerFenceKind = 3;
// What InitGpuState writes: register 0xD01, two constant writes (an index
// and a value each), register 0xC85 (once or twice) and register 0x57C.
constexpr uint32_t kRegisterD01 = 0x00000D01;
constexpr uint32_t kRegisterD01Value = 0x04000000;
constexpr uint32_t kSetConstant = 0xC0022100;
constexpr uint32_t kRegisterC85 = 0x00000C85;
constexpr uint32_t kRegisterC85Value = 15;
constexpr uint32_t kRegister57C = 0x0000057C;
constexpr uint32_t kConstantMarkBits = 0x80010000;
// What InitRing writes after the primary ring's record.
constexpr uint32_t kRingStartWords[] = {0x00000D02, 0x00010800, 0x00030A02, 0xC0100000,
                                        0x07F00000, 0xC0000000, 0x00100000, 477};
constexpr uint32_t kRingStartTail1 = 476;
constexpr uint32_t kRingStartTail2 = 0x00020033;
constexpr uint32_t kContextRegister = 0x00000D04;
// The primary ring's start-up record (19 words).
constexpr uint32_t kPrimaryStartHeader = 0xC0114800;
constexpr uint32_t kPrimaryStartCount = 1023;
constexpr uint32_t kPrimaryStartWords2 = 0x00010800;
constexpr uint32_t kPrimaryStartWords3 = 7;
constexpr uint32_t kPrimaryStartRecordWords = 19;

// The tiling workers: six, their fences in the locked cache's lines (128
// bytes each from 0x7F000000), 32 KB of the cache each.
constexpr uint32_t kTilingWorkers = 6;
constexpr uint32_t kWorkerFenceBase = 0x7F000000;
constexpr uint32_t kWorkerFenceStep = 128;
constexpr uint32_t kWorkerFenceGpuOffset = 0x41000000;
constexpr uint32_t kWorkerFenceGpuBits = 2;
constexpr uint32_t kWorkerCacheBytes = 0x8000;
constexpr uint32_t kWorkerStackBytes = 0x8000;
constexpr uint32_t kWorkerThreadFlags = 0x80;  // with the processor's bit in 24-31
constexpr uint32_t kWorkerPriority = 17;
constexpr uint32_t kLinkListEnd = 0xC0000000;
constexpr uint32_t kLockedCache = 0x7F100000;
// The worker's wait: 30 ms (relative, 100 ns steps); the timeout status.
constexpr int64_t kWorkerWait = -300000;
constexpr uint32_t kStatusTimeout = 258;

// Kernel user setting 10 of category 3 (four bytes).
constexpr uint32_t kUserCategory = 3;
constexpr uint32_t kUserSetting10 = 10;

// The monitor's notifications.
constexpr uint32_t kNotifyRegister28 = 28;
constexpr uint32_t kNotifyRegister47 = 47;
constexpr uint32_t kNotifyRelease28 = 28;
constexpr uint32_t kNotifyRelease48 = 48;

// The library's entry points still called as such: the GPU link's wrapped
// segment end, the tiling job (wrapped), Swap and the video mode code.
uint32_t EndSegment(Guest& g, uint32_t device) {
  return renderer::EndCommandSegment(g, device);  // GpuLink::EndSegment (wrapped)
}
void Free(Guest& g, uint32_t block, uint32_t attributes) {
  game::memory::FreeByAttributes(g, block, attributes);  // XMemFree
}
uint32_t Allocate(Guest& g, uint32_t bytes, uint32_t attributes) {
  return game::memory::AllocateByAttributes(g, bytes, attributes);  // XMemAlloc
}

// The command write position with room for a few words (the segment ended
// first when past its limit).
CommandWriter Commands(Guest& g, uint32_t device) {
  DeviceObject& d = Device(device);
  uint32_t write = d.command_write;
  if (write > d.command_limit) {
    write = EndSegment(g, device);
  }
  return CommandWriter(write);
}

using game::kernel::GraphicsMonitorRoutine;

// The debug monitor's routine, 0 for none.
uint32_t DebugMonitorRoutine() {
  const uint32_t debug = Word(Word(game::kernel::kDebugMonitorSlot));
  return debug == 0 ? 0 : uint32_t(Word(debug + game::kernel::kDebugMonitorRoutine));
}

// The debug monitor's graphics record, 0 for none.
uint32_t MonitorGraphicsRecord() {
  const uint32_t debug = Word(Word(game::kernel::kDebugMonitorSlot));
  return debug == 0 ? 0 : uint32_t(Word(debug + kMonitorGraphicsRecord));
}

// A kernel event made in place (notification, not signaled, no waiters).
void InitEvent(uint8_t* event) {
  auto& header = *reinterpret_cast<guest::kernel::DispatcherHeader*>(event);
  header.type = guest::kernel::kNotificationEvent;
  header.signal_state = 0;
  const uint32_t list = AddressOf(&header.wait_list_next);
  header.wait_list_next = list;
  header.wait_list_previous = list;
}

// The device holding a GPU link block.
DeviceObject& DeviceOfLink(uint32_t link) {
  return Device(link - uint32_t(offsetof(DeviceObject, link)));
}

// The highest set bit's index (31 - leading zeros; all ones for 0).
uint32_t HighestBit(uint32_t value) { return 31u - uint32_t(std::countl_zero(value)); }

// --- Memory ---

// The device's memory: a block `alignment` larger, its start kept in the
// word before the aligned address.
uint32_t AllocateAligned(Guest& g, uint32_t bytes, uint32_t alignment) {
  const uint32_t block = Allocate(g, bytes + alignment, kDeviceAttributes);
  if (block == 0) {
    return 0;
  }
  const uint32_t aligned = (block + alignment + 3) & ~(alignment - 1);
  Word(aligned - 4) = block;
  return aligned;
}

uint32_t AllocateAlignedZeroed(Guest& g, uint32_t bytes, uint32_t alignment) {
  const uint32_t block = AllocateAligned(g, bytes, alignment);
  if (block != 0) {
    game::crt::FillMemory(block, 0, bytes);
  }
  return block;
}

// A block the device holds (the words at its counter_blocks; nothing makes
// them in SBX): a reference count, its memory and the fence it waits for.
struct DeviceBlock {
  u32_be reference_count;
  u32_be memory;
  u32_be unknown_8;
  u32_be fence;
};
GUEST_OFFSET(DeviceBlock, fence, 12);

// A chain of blocks (the device's unknown_20208; nothing makes them in SBX).
struct DeviceChain {
  uint8_t unknown_0[8];
  u32_be memory;
  u32_be next;
};
GUEST_OFFSET(DeviceChain, next, 12);

// Waits for the GPU to pass a block's fence (reason 6).
void WaitForBlockFence(Guest& g, uint32_t fence) {
  link::WaitForFence(g, link::LibraryDevice(), fence, 6);
}

uint32_t ReleaseBlock(Guest& g, uint32_t address) {
  DeviceBlock& block = *At<DeviceBlock>(address);
  const uint32_t count = block.reference_count - 1;
  block.reference_count = count;
  if (count != 0) {
    return count;
  }
  if (block.fence != 0) {
    WaitForBlockFence(g, block.fence);
  }
  Free(g, block.memory, kPhysicalFreeAttributes);
  Free(g, address, kDeviceAttributes);
  return 0;
}

void FreeChain(Guest& g, uint32_t address) {
  if (address == 0) {
    return;
  }
  DeviceChain& chain = *At<DeviceChain>(address);
  FreeChain(g, chain.next);
  const uint32_t memory = chain.memory;
  chain.next = 0;
  Free(g, memory, kPhysicalFreeAttributes);
  Free(g, address, kDeviceAttributes);
}

// --- The GPU's state at creation ---

// The device's register words and fetch constants as the GPU starts, every
// dirty mask set, and the start-up commands.
void InitGpuState(Guest& g, uint32_t device) {
  DeviceObject& d = Device(device);
  d.deferred_flush_end = 0;
  d.deferred_flush_start = 0xFFFFFFFF;
  // The texture fetch constants' kind bits cleared, the vertex fetch
  // constants' set to 1.
  for (uint32_t sampler = 0; sampler < 26; sampler++) {
    d.fetch_constants[sampler][0] = d.fetch_constants[sampler][0] & ~3u;
  }
  u32_be* vertex_fetch = &d.fetch_constants[26][0];
  for (uint32_t i = 0; i < 18; i++) {
    vertex_fetch[2 * i] = (vertex_fetch[2 * i] & ~3u) | 1;
  }
  d.Register(0x2282) = 8;
  d.Register(0x200F) = 0x20002000;
  d.Register(0x2288) = 14;
  d.Register(0x2307) = 0x000FF000;
  d.Register(0x2316) = 14;
  d.Register(0x2308) = 0x000FF100;
  d.Register(0x2100) = 0x00FFFFFF;
  d.Register(0x2208) = 4;
  d.Register(0x2302) = 4;
  d.Register(0x2204) = d.Register(0x2204) | 0x80000;
  d.Register(0x2205) = d.Register(0x2205) | 0x10000;
  d.Register(0x2317) = 16;
  d.Register(0x2324) = 2;
  d.vertex_constants_dirty = ~0ull;
  d.pixel_constants_dirty = ~0ull;
  d.shader_state_dirty = ~0ull;
  d.render_state_dirty = ~0ull;
  d.other_state_dirty = ~0ull;
  d.backend_control = 14;

  CommandWriter commands = Commands(g, device);
  commands.Put(kRegisterD01);
  commands.Put(kRegisterD01Value);
  commands.Put(kSetConstant);
  commands.Put(129);
  commands.Put(0xFFFFFFFF);
  commands.Put(Word(kStartupWord2) | kConstantMarkBits);
  commands.Put(kSetConstant);
  commands.Put(130);
  commands.Put(0xFFFFFFFF);
  commands.Put(Word(kStartupWord3));
  commands.Put(kRegisterC85);
  commands.Put(kRegisterC85Value);
  if (Word(kStartupWord1) != 0) {
    commands.Put(kRegisterC85);
    commands.Put(Word(kStartupWord1));
  }
  commands.Put(kRegister57C);
  commands.Put(kBadFood);
  d.command_write = commands.at();
}

// --- The FVF declaration ---

// An element of the FVF's declaration (the pad byte isn't written).
void PutElement(VertexElement& element, uint16_t offset, uint32_t type, uint8_t element_usage,
                uint8_t usage_index = 0) {
  element.stream = 0;
  element.offset = offset;
  element.type = type;
  element.method = 0;
  element.usage = element_usage;
  element.usage_index = usage_index;
}

// The declaration a flexible vertex format describes, into the device's
// own: its elements in the FVF's order, the element count. `stack_byte` is
// the end element's last byte (the library builds that element on its stack
// and never writes the byte).
void FVFToDeclaration(uint32_t format, DeviceObject& d, uint8_t stack_byte) {
  VertexElement* element = d.fvf_elements;
  uint32_t count = 0;
  uint16_t offset = 0;
  const bool ubyte4_indices = (format & fvf::kLastBetaUByte4) != 0;
  const bool color_indices = (format & fvf::kLastBetaColor) != 0;
  // The position, then the blend weights (as one element of 1-4 floats) and
  // the indices the last beta gives.
  auto position = [&] { PutElement(*element++, 0, decl_type::kFloat3, usage::kPosition); };
  auto weights = [&](uint32_t type) {
    PutElement(*element++, 12, type, usage::kBlendWeight);
  };
  auto indices = [&](uint16_t at, uint32_t type) {
    PutElement(*element++, at, type, usage::kBlendIndices);
  };
  switch (format & fvf::kPositionMask) {
    case fvf::kXyz:
      position();
      count = 1, offset = 12;
      break;
    case fvf::kXyzW:
      PutElement(*element++, 0, decl_type::kFloat4, usage::kPosition);
      count = 1, offset = 16;
      break;
    case fvf::kXyzB1:
      position();
      if (ubyte4_indices) {
        indices(12, decl_type::kUByte4);
      } else if (color_indices) {
        indices(12, decl_type::kColor);
      } else {
        weights(decl_type::kFloat1);
      }
      count = 2, offset = 16;
      break;
    case fvf::kXyzB2:
      position();
      if (ubyte4_indices || color_indices) {
        weights(ubyte4_indices ? decl_type::kFloat1 : decl_type::kColor);
        indices(16, decl_type::kUByte4);
        count = 3;
      } else {
        weights(decl_type::kFloat2);
        count = 2;
      }
      offset = 20;
      break;
    case fvf::kXyzB3:
      position();
      if (ubyte4_indices) {
        weights(decl_type::kFloat2);
        indices(20, decl_type::kUByte4);
        count = 3;
      } else if (color_indices) {
        weights(decl_type::kFloat2);
        indices(20, decl_type::kColor);
        count = 3;
      } else {
        weights(decl_type::kFloat3);
        count = 2;
      }
      offset = 24;
      break;
    case fvf::kXyzB4:
      position();
      if (ubyte4_indices) {
        weights(decl_type::kFloat3);
        indices(24, decl_type::kUByte4);
        count = 3;
      } else if (color_indices) {
        weights(decl_type::kFloat3);
        indices(24, decl_type::kColor);
        count = 3;
      } else {
        weights(decl_type::kFloat4);
        count = 2;
      }
      offset = 28;
      break;
    case fvf::kXyzB5:
      // Four weights, then the fifth as indices (the library gives a fifth
      // float weight the indices' usage too).
      position();
      weights(decl_type::kFloat4);
      indices(28, ubyte4_indices  ? decl_type::kUByte4
                  : color_indices ? decl_type::kColor
                                  : decl_type::kFloat1);
      count = 3, offset = 32;
      break;
    default:
      break;  // XYZRHW and none: no position
  }
  if (format & fvf::kNormal) {
    PutElement(*element++, offset, decl_type::kFloat3, usage::kNormal);
    count++, offset += 12;
  }
  if (format & fvf::kPointSize) {
    PutElement(*element++, offset, decl_type::kFloat1, usage::kPointSize);
    count++, offset += 4;
  }
  if (format & fvf::kDiffuse) {
    PutElement(*element++, offset, decl_type::kColor, usage::kColor);
    count++, offset += 4;
  }
  if (format & fvf::kSpecular) {
    PutElement(*element++, offset, decl_type::kColor, usage::kColor, 1);
    count++, offset += 4;
  }
  // The texture coordinates: a size code each (two bits from bit 16).
  const uint32_t texcoords = (format >> 8) & 0xF;
  uint32_t sizes = format >> 16;
  for (uint32_t i = 0; i < texcoords; i++, sizes >>= 2) {
    const uint32_t bytes = *At<uint8_t>(kTexCoordSizes + (sizes & 3)) & ~3u;
    const uint32_t type = Word(kTexCoordSizes + bytes);
    PutElement(*element++, offset, type, usage::kTexCoord, uint8_t(i));
    offset = uint16_t(offset + bytes);
  }
  count += texcoords;
  // The end: stream 0xFF, type unused, the rest 0 but its last byte.
  u32_be* end = reinterpret_cast<u32_be*>(element);
  end[0] = 0x00FF0000;
  end[1] = decl_type::kUnused;
  end[2] = stack_byte;
  d.fvf_declaration.element_count = count;
  d.fvf_declaration.last_stream = 0;
  d.fvf_declaration.id = 0;
}

void SetFVF(Guest& g, uint32_t device, uint32_t format) {
  // The library's frame: the declaration's end element is built below it.
  StackFrame frame(g.ctx, 96);
  DeviceObject& d = Device(device);
  d.fvf = format;
  const uint8_t stack_byte = *At<uint8_t>(g.ctx.r1.u32 - 53);
  FVFToDeclaration(format, d, stack_byte);
  d.vertex_declaration = AddressOf(&d.fvf_declaration);
  d.other_state_dirty |= kFvfDirty;
}

// The render and sampler states' tables in the library's data.
struct StateTableEntry {
  u32_be getter;
  u32_be setter;
  u32_be default_value;
};
GUEST_SIZE(StateTableEntry, 12);
constexpr uint32_t kRenderStates = 97;
constexpr uint32_t kSamplerStates = 20;
constexpr uint32_t kSamplers = 26;

// The render and sampler states' setters and getters copied into the device,
// each state set to its default, the textures unbound, the device's FVF
// declaration, and the shader register split.
void SetDefaultStates(Guest& g, uint32_t device) {
  StackFrame frame(g.ctx, 144);  // the library's (SetFVF's frame sits below it)
  DeviceObject& d = Device(device);
  const uint32_t interval = d.present_interval;
  const StateTableEntry* render_states = At<StateTableEntry>(kRenderStateTable);
  for (uint32_t i = 0; i < kRenderStates; i++) {
    d.render_state_setters[i] = render_states[i].setter;
    d.render_state_getters[i] = render_states[i].getter;
    g.CallAddress(d.render_state_setters[i], device, uint32_t(render_states[i].default_value));
  }
  const StateTableEntry* sampler_states = At<StateTableEntry>(kSamplerStateTable);
  for (uint32_t sampler = 0; sampler < kSamplers; sampler++) {
    for (uint32_t i = 0; i < kSamplerStates; i++) {
      d.sampler_state_setters[i] = sampler_states[i].setter;
      d.sampler_state_getters[i] = sampler_states[i].getter;
      g.CallAddress(d.sampler_state_setters[i], device, sampler,
                    uint32_t(sampler_states[i].default_value));
    }
    renderer::device::calls::SetTexture(g, device, sampler, 0u);  // SetTexture
  }
  d.fvf_declaration.reference_count = 1;
  d.fvf_declaration.flags = kFvfDeclarationKind;
  present::SetBackendControl(g, device, 2);  // the render backend's mode bits
  SetFVF(g, device, kFvfStart);
  calls::SetRenderState(g, device, 380u, interval);  // SetPresentInterval
  if ((d.flags & device_flags::kRecording) == 0) {
    renderer::device::present::SetShaderGprAllocation(g, device, 0u, 0u, 0u);  // SetShaderGprAllocation
  }
}

// --- The GPU link's ring ---

// The ring's start: waits until idle, register 0xD04 cleared.
void WriteIdleReset(Guest& g, uint32_t device) {
  CommandWriter commands = Commands(g, device);
  commands.Put(kWaitUntilRegister);
  commands.Put(kWaitUntilIdle);
  commands.Put(kContextRegister);
  commands.Put(0);
  Device(device).command_write = commands.at();
}

// The ring set up from the presentation parameters' ring words (null: only
// the old ring let go, at the release): the primary ring and the ring
// (allocated when not given), the progress and interrupt blocks, the kernel
// told, the primary ring's start-up record and the ring's first commands.
// 0, or E_OUTOFMEMORY.
uint32_t InitRing(Guest& g, uint32_t device, const PresentParameters* parameters) {
  StackFrame frame(g.ctx, 320);
  DeviceObject& d = Device(device);
  if (d.current_fence != 0) {
    link::FinishCommands(g, device);  // BlockUntilIdle
  }
  // The data cache flush over the old ring (sub_822A95C8, nothing on the PC).
  Free(g, d.allocated_primary_ring, kPhysicalFreeAttributes);
  Free(g, d.allocated_ring, kPhysicalFreeAttributes);
  d.allocated_primary_ring = 0;
  d.allocated_ring = 0;
  d.command_write = 0;
  d.command_end = 0;
  guest::kernel::SetSystemCommandBufferMark(0u);  // VdSetSystemCommandBufferGpuIdentifierAddress
  Free(g, d.interrupt_block, kPhysicalFreeAttributes);
  Free(g, d.progress_block, kPhysicalFreeAttributes);
  if (parameters == nullptr) {
    return 0;
  }

  uint32_t primary_bytes = parameters->ring_primary_size;
  uint32_t primary = parameters->ring_primary;
  uint32_t ring_bytes = parameters->ring_secondary_size;
  uint32_t ring = parameters->ring_secondary;
  uint32_t segments = parameters->ring_segment_count;
  if (primary_bytes == 0) {
    primary_bytes = kDefaultPrimaryBytes;
  }
  if (ring_bytes == 0) {
    ring_bytes = kDefaultRingBytes;
  }
  if (segments == 0) {
    segments = kDefaultSegments;
  }
  const uint32_t segment_bytes = ring_bytes / segments;
  if (primary == 0) {
    primary = Allocate(g, primary_bytes, kPhysicalAttributes);
    d.allocated_primary_ring = primary;
  }
  if (ring == 0) {
    const uint32_t attributes =
        kRingAttributes | (ring_bytes < kSmallRingBytes ? kSmallRingAttributes : 0);
    ring = Allocate(g, ring_bytes, attributes);
    d.allocated_ring = ring;
  }
  if (primary == 0 || ring == 0) {
    return kOutOfMemory;
  }
  d.progress_block = Allocate(g, kProgressBlockBytes, kProgressBlockAttributes);
  if (d.progress_block == 0) {
    return kOutOfMemory;
  }
  d.interrupt_block = Allocate(g, kInterruptBlockBytes, kInterruptBlockAttributes);
  if (d.interrupt_block == 0) {
    return kOutOfMemory;
  }
  game::crt::FillMemory(d.progress_block, 0, kProgressBlockBytes);
  game::crt::FillMemory(d.interrupt_block, 0, kInterruptBlockBytes);

  // The kernel told where the rings are.
  const uint32_t physical = guest::kernel::PhysicalAddress(primary);
  guest::kernel::InitializeRingBuffer(physical, HighestBit(primary_bytes) - 3);
  const uint32_t write_back_shift = std::min(HighestBit(primary_bytes >> 9), kMaxWriteBackShift);
  guest::kernel::SetRingReadPositionWriteBack(  // VdEnableRingBufferRPtrWriteBack
      link::GpuAddress(d.progress_block + kProgressReadPosition), write_back_shift);

  const uint32_t ring_words = ring_bytes / 4;
  const uint32_t segment_end = ring + (segment_bytes & ~3u);
  const uint32_t ring_last = ring + ring_words * 4 - 4;
  Word(ring_last) = kBadFood;
  d.ring.data_budget = ring_words;
  d.primary_ring = primary;
  d.ring.start = ring;
  d.ring.low_end = ring;
  d.ring.end = ring_last;
  d.ring.segment_start = ring;
  d.ring.segment_min_bytes = segment_bytes;
  d.primary_mask = primary_bytes / 4 - 1;
  Word(d.progress_block + kProgressReadPosition) = 0;
  d.link.primary_write = 0;
  d.command_write = ring - 4;
  d.command_end = segment_end;
  d.command_limit = segment_end - kSegmentReserve;
  d.ring.data_end = 0;
  if (d.current_fence == 0) {
    d.current_fence = kFirstFence;
  }
  // The progress block: the fence the GPU passed and its ring position.
  Word(d.progress_block) = d.current_fence - 2;
  Word(d.progress_block + 4) = (d.ring.wraps & kWrapBits) | d.command_write;
  guest::kernel::SetSystemCommandBufferMark(d.progress_block + kProgressSystemMark);

  // The primary ring's start-up record (19 words), handed to the kernel and
  // written into the primary ring.
  u32_be* record = At<u32_be>(frame.Local(80));
  record[0] = kPrimaryStartHeader;
  record[1] = kPrimaryStartCount;
  record[2] = 0;
  record[3] = 0;
  const u32_be* start_words = At<u32_be>(kPrimaryStartWords);
  for (uint32_t i = 0; i < 8; i++) {
    record[4 + i] = start_words[i];
  }
  record[12] = kPrimaryStartWords2;
  record[13] = kPrimaryStartWords3;
  for (uint32_t i = 14; i < kPrimaryStartRecordWords; i++) {
    record[i] = 0;
  }
  guest::kernel::NoOperation();  // the kernel's no-op routine, called with the record
  link::WritePrimary(g, device, frame.Local(80), kPrimaryStartRecordWords);

  // The ring's first commands.
  CommandWriter commands = Commands(g, device);
  for (uint32_t word : kRingStartWords) {
    commands.Put(word);
  }
  commands.Put(link::GpuAddress(d.interrupt_block));
  commands.Put(kRingStartTail1);
  commands.Put(kRingStartTail2);
  d.command_write = commands.at();
  WriteIdleReset(g, device);
  return 0;
}

// --- The tiling workers ---

// The worker threads (none with kNoTilingWorkers): a worker for each
// processor the creation flags name, its fence write in the ring, its event
// and thread. 0 when a thread couldn't be made.
uint32_t CreateTilingWorkers(Guest& g, uint32_t device) {
  DeviceObject& d = Device(device);
  if (d.creation_flags & kNoTilingWorkers) {
    return 1;
  }
  LinkState& state = d.link;
  state.unknown_4 = d.primary_ring;
  state.unknown_12 = d.primary_mask;
  state.spin_lock = 0;
  state.end_mark = kLinkListEnd;
  state.l2_base = kLockedCache;
  InitEvent(state.event);
  uint32_t cache_offset = 0;
  for (uint32_t processor = 0; processor < kTilingWorkers; processor++) {
    if ((d.creation_flags & (kFirstWorkerProcessor << processor)) == 0) {
      continue;
    }
    const uint32_t fence_word = kWorkerFenceBase + processor * kWorkerFenceStep;
    d.worker_processor = processor;
    TilingWorker& worker = d.workers[processor];
    worker.processor = processor;
    worker.link = AddressOf(&d.link);
    worker.work = d.link.l2_base + cache_offset;
    cache_offset += kWorkerCacheBytes;
    worker.fence_gpu_address = (fence_word + kWorkerFenceGpuOffset) | kWorkerFenceGpuBits;
    worker.fence_word = fence_word;
    worker.fence_value = worker.work;
    worker.unknown_20 = d.link.l2_base + cache_offset;
    // The worker's fence written as the ring starts.
    CommandWriter commands = Commands(g, device);
    commands.Put(kWorkerFenceWrite);
    commands.Put(kWorkerFenceKind);
    commands.Put(worker.fence_gpu_address);
    commands.Put((worker.fence_flags & 3u) | (worker.fence_value & ~3u));
    d.command_write = commands.at();
    InitEvent(worker.event);
    const uint32_t status = game::kernel::CreateThread(
        g, AddressOf(&worker.thread), kWorkerStackBytes, AddressOf(&worker.thread_id), 0,
        kTilingWorkerThread, AddressOf(&worker), kWorkerThreadFlags | ((1u << processor) << 24));
    if (game::kernel::Failed(status)) {
      return 0;
    }
    guest::kernel::SetThreadBasePriority(uint32_t(worker.thread), kWorkerPriority,
                                         game::kernel::Caller(g));
  }
  return 1;
}

// The workers told to end (their link's primary ring word cleared, their
// events set), then waited for.
void StopTilingWorkers(Guest& g, uint32_t device) {
  DeviceObject& d = Device(device);
  d.link.unknown_4 = 0;
  for (TilingWorker& worker : d.workers) {
    if (worker.thread != 0) {
      guest::kernel::SetEvent(AddressOf(worker.event));
    }
  }
  for (TilingWorker& worker : d.workers) {
    if (worker.thread != 0) {
      guest::kernel::WaitForObject(uint32_t(worker.thread), 0u, 0u, game::kernel::Caller(g));
    }
  }
}

// --- The presentation ---

// The front buffer's format as the device keeps it (little-endian, without
// alpha).
uint32_t FrontBufferFormat(uint32_t format) {
  if (format == 0 || format == kFrontBufferWithAlpha) {
    return kFrontBufferDefault;
  }
  if (format == kFrontBuffer10Bit) {
    return kFrontBuffer10BitNoAlpha;
  }
  return format;
}

// The video mode and the buffers the parameters ask for (the front buffer
// texture, the back buffer and the depth surface, bound), the parameters'
// copy, and the scaler set for the display (the video mode code). 0 when a
// buffer couldn't be made.
uint32_t InitPresentation(Guest& g, uint32_t device, uint32_t parameters_address) {
  StackFrame frame(g.ctx, 208);
  DeviceObject& d = Device(device);
  const PresentParameters& parameters = *At<PresentParameters>(parameters_address);
  const uint32_t width = parameters.back_buffer_width;
  const uint32_t height = parameters.back_buffer_height;
  const uint32_t multisample = parameters.multisample_type;
  const uint32_t depth_format = parameters.depth_stencil_format;
  const uint32_t back_format = parameters.back_buffer_format;
  uint32_t front_format = FrontBufferFormat(parameters.front_buffer_format);

  const uint32_t mode_address = frame.Local(80);
  guest::kernel::WriteVideoMode(mode_address);  // VdQueryVideoMode
  const guest::kernel::VideoMode& mode = *At<guest::kernel::VideoMode>(mode_address);
  d.display_width = mode.width;
  d.display_height = mode.height;
  d.display_fill_width = mode.width;
  d.display_color_format = parameters.front_buffer_color_space;

  if (parameters.no_auto_front_buffer == 0) {
    // CreateTexture: one level, render target usage, the default pool.
    const uint32_t texture =
        renderer::device::CreateTextureOfType(g, width, height, 1u, 1u, 0u, front_format, 0u, 3u);
    if (texture == 0) {
      return 0;
    }
    d.auto_front_buffer = texture;
  }
  if (parameters.no_auto_back_buffer == 0) {
    // CreateSurface
    const uint32_t surface =
        renderer::device::CreateSurface(g, width, height, back_format, multisample, 0u);
    if (surface == 0) {
      return 0;
    }
    d.auto_back_buffer = surface;
    renderer::device::calls::SetRenderTarget(g, device, 0u, surface);  // SetRenderTarget
  }
  if (parameters.auto_depth_stencil != 0) {
    // CreateSurface
    const uint32_t surface =
        renderer::device::CreateSurface(g, width, height, depth_format, multisample, 0u);
    if (surface == 0) {
      return 0;
    }
    d.auto_depth_stencil = surface;
    renderer::device::calls::SetDepthStencil(g, device, surface);  // SetDepthStencilSurface
  }
  renderer::Memcpy(g, AddressOf(&d.back_buffer_width), parameters_address,
         uint32_t(sizeof(PresentParameters)));  // memcpy (wrapped)
  if (front_format == kFrontBufferBigEndian) {
    front_format = kFrontBufferDefault;
  } else if (front_format == kFrontBuffer10BitBigEndian) {
    front_format = kFrontBuffer10BitNoAlpha;
  }
  d.front_buffer_format = front_format;
  // The scaler for the display (the video mode code, D11's).
  renderer::device::present::SetVideoScaler(g, device,
                                            parameters_address + uint32_t(offsetof(PresentParameters, unknown_96)));
  d.flags_10929 |= kPresentationMade;
  return 1;
}

// The buffers CreateDevice made let go (unbound first when commands were
// written).
void ReleasePresentation(Guest& g, uint32_t device) {
  DeviceObject& d = Device(device);
  if (d.command_write != 0) {
    renderer::device::calls::SetDepthStencil(g, device, 0u);  // SetDepthStencilSurface
    for (uint32_t target = 0; target < 4; target++) {
      renderer::device::calls::SetRenderTarget(g, device, target, 0u);  // SetRenderTarget
    }
    link::FinishCommands(g, device);  // BlockUntilIdle
  }
  for (u32_be* buffer : {&d.auto_front_buffer, &d.auto_back_buffer, &d.auto_depth_stencil}) {
    if (*buffer != 0) {
      renderer::device::Release(g, At<ResourceHeader>(uint32_t(*buffer)));  // Resource::Release
      *buffer = 0;
    }
  }
}

// --- The kernel and the monitor ---

// The engines started and the kernel's callbacks registered.
uint32_t InitEngines(Guest& g, uint32_t device) {
  guest::kernel::InitializeEngines(kEngineInitWord, kEnginesCallback, 0u, kEngineTable1,
                                   kEngineTable2);  // VdInitializeEngines
  guest::kernel::RegisterTitleTerminateNotification(kTerminateRegistration, true);
  guest::kernel::SetGraphicsInterruptCallback(kInterruptCallback, device);
  return 1;
}

// The graphics monitor's callbacks registered (when there is a monitor).
void RegisterMonitorCallbacks(Guest& g) {
  StackFrame frame(g.ctx, 112);
  if (const uint32_t routine = GraphicsMonitorRoutine(); routine != 0) {
    g.CallAddress(routine, kNotifyRegister28, kMonitorCallback28);
  }
  u32_be* record = At<u32_be>(frame.Local(80));
  record[0] = 2;
  record[1] = kMonitorCallback47;
  Word(kMonitorWord) = 0;
  if (const uint32_t routine = GraphicsMonitorRoutine(); routine != 0) {
    g.CallAddress(routine, kNotifyRegister47, frame.Local(80));
  }
}

// The device's words the debug monitor's graphics record points at (0s to
// take them back).
void SetMonitorRecord(uint32_t first, uint32_t second, uint32_t third, uint32_t fourth) {
  const uint32_t record = MonitorGraphicsRecord();
  if (record == 0) {
    return;
  }
  if (Word(record) > kGraphicsRecordShortSize) {
    Word(record + 4) = first;
    Word(record + 8) = second;
  }
  Word(record + 24) = third;
  Word(record + 28) = fourth;
}

// --- Creation ---

// What every device starts with: one reference, the library's word, the
// owning thread, the spare buffer. 0 without the spare buffer.
uint32_t InitCommon(Guest& g, uint32_t device) {
  DeviceObject& d = Device(device);
  d.reference_count = 1;
  d.unknown_10880 = uint64_t(*At<u64_be>(kDeviceWordSource));
  d.owner_thread = game::threads::CurrentThreadId(g);  // GetCurrentThreadId
  d.unknown_10892 = 0;
  const uint32_t spare = Allocate(g, kSpareBytes, kPhysicalAttributes);
  d.spare_commands = spare;
  return spare != 0 ? 1 : 0;
}

// The commands go to the spare buffer (a recording device's, or out of
// memory).
void UseSpareCommands(DeviceObject& d) {
  const uint32_t spare = d.spare_commands;
  d.command_write = spare;
  d.command_end = spare + kSpareBytes;
  d.command_limit = spare + kSpareBytes - kSegmentReserve;
  d.flags_10929 |= device_flags_10929::kOutOfMemory;
}

uint32_t InitRecordingDevice(Guest& g, uint32_t device) {
  StackFrame frame(g.ctx, 96);
  if (!InitCommon(g, device)) {
    return 0;
  }
  DeviceObject& d = Device(device);
  UseSpareCommands(d);
  d.unknown_20196 = 0xFFFFFFFF;
  d.unknown_20200 = 0xFFFFFFFF;
  d.ring.data_budget = 0xFFFFFFFF;
  InitGpuState(g, device);
  SetDefaultStates(g, device);
  return 1;
}

uint32_t InitDevice(Guest& g, uint32_t device, uint32_t parameters_address) {
  StackFrame frame(g.ctx, 128);
  if (!InitCommon(g, device)) {
    return 0;
  }
  DeviceObject& d = Device(device);
  Word(Word(kDevicePointerSlot)) = device;
  *At<u16_be>(frame.Local(80)) = 0;
  if (game::kernel::Failed(guest::kernel::GetConfigSetting(
          kUserCategory, kUserSetting10, AddressOf(&d.unknown_15352), 4, frame.Local(80)))) {
    return 0;
  }
  guest::kernel::InitializeCriticalSection(AddressOf(d.present_lock));
  d.ring_allocator_object = device;
  d.ring_allocator = kRingAllocator;
  d.flags_10930 |= device_flags_10930::kRingWrapped;
  if (!InitEngines(g, device)) {
    return 0;
  }
  const PresentParameters* parameters = At<PresentParameters>(parameters_address);
  if (InitRing(g, device, parameters) != 0) {
    return 0;
  }
  if (!CreateTilingWorkers(g, device)) {
    return 0;
  }
  d.unknown_20196 = 0xFFFFFFFF;
  d.unknown_20200 = 0xFFFFFFFF;
  InitGpuState(g, device);
  if (!InitPresentation(g, device, parameters_address)) {
    return 0;
  }
  SetDefaultStates(g, device);
  Free(g, 0, kPhysicalFreeAttributes);
  SetMonitorRecord(AddressOf(&d.monitor_flags), AddressOf(&d.monitor_answer),
                   AddressOf(&d.present_count), AddressOf(&d.present_ticks));
  EndSegment(g, device);

  // The time base's frequency and step.
  const uint32_t frequency_address = frame.Local(88);
  game::xapi::PerformanceFrequency(g, At<guest::be<int64_t>>(frequency_address));  // QueryPerformanceFrequency
  const int64_t frequency = int64_t(uint64_t(*At<u64_be>(frequency_address)));
  const float ticks = float(double(frequency));
  d.time_base_frequency = ticks;
  d.time_base_scale = kOne / ticks;

  RegisterMonitorCallbacks(g);
  renderer::device::present::RetrainEdram(g, device, 1u, 1u);  // the EDRAM retrained (D11's, shared with Swap)
  renderer::device::present::ResetDrawState(g, device, 0u);  // the state sent again (D11's, shared with Swap)

  u32_be& failed = Word(kTrainingFailed);
  if (failed == 0) {
    failed = guest::kernel::HsioTrainingSucceeded() == 0 ? 1 : 0;  // VdIsHSIOTrainingSucceeded
    if (failed == 0) {
      return 1;
    }
  }
  // The library's debug print (sub_822A9688 formats the text into 260 bytes
  // first: it has no fields).
  guest::kernel::DebugPrint(kTrainingFailedText);
  return 1;
}

// --- Release ---

// Everything bound let go but the device's own buffers.
void UnbindAll(Guest& g, uint32_t device) {
  DeviceObject& d = Device(device);
  for (uint32_t target = 0; target < 4; target++) {
    if (d.render_targets[target] != d.auto_back_buffer) {
      renderer::device::calls::SetRenderTarget(g, device, target, 0u);  // SetRenderTarget
    }
  }
  if (d.depth_stencil != d.auto_depth_stencil) {
    renderer::device::calls::SetDepthStencil(g, device, 0u);  // SetDepthStencilSurface
  }
  renderer::device::calls::SetVertexShader(g, device, 0u);  // SetVertexShader
  renderer::device::calls::SetPixelShader(g, device, 0u);  // SetPixelShader
  renderer::device::calls::SetVertexDeclaration(g, device, 0u);  // SetVertexDeclaration
  renderer::device::calls::SetIndices(g, device, 0u);  // SetIndices
  for (uint32_t stream = 0; stream < 16; stream++) {
    renderer::device::calls::SetStreamSource(g, device, stream, 0u, 0u, 4u);  // SetStreamSource
  }
  for (uint32_t sampler = 0; sampler < kSamplers; sampler++) {
    renderer::device::calls::SetTexture(g, device, sampler, 0u);  // SetTexture
  }
}

void Shutdown(Guest& g, uint32_t device) {
  DeviceObject& d = Device(device);
  if (d.command_write != 0) {
    UnbindAll(g, device);
  }
  if ((d.flags & device_flags::kRecording) == 0) {
    if (d.command_write != 0) {
      link::FinishCommands(g, device);  // BlockUntilIdle
    }
    for (u32_be& block : d.counter_blocks) {
      if (block != 0) {
        ReleaseBlock(g, block);
      }
    }
    if (const uint32_t routine = DebugMonitorRoutine(); routine != 0) {
      g.CallAddress(routine, kNotifyRelease28, 0u);
    }
    if (const uint32_t routine = DebugMonitorRoutine(); routine != 0) {
      g.CallAddress(routine, kNotifyRelease48, 2u);
    }
    guest::kernel::SetSystemCommandBufferMark(0u);
    ReleasePresentation(g, device);
    StopTilingWorkers(g, device);
    SetMonitorRecord(0, 0, 0, 0);
    guest::kernel::SetGraphicsInterruptCallback(0u, 0u);
    InitRing(g, device, nullptr);
    Word(Word(kDevicePointerSlot)) = 0;
    guest::kernel::RegisterTitleTerminateNotification(kTerminateRegistration, false);
    guest::kernel::ShutdownEngines();  // VdShutdownEngines
  }
  if (const uint32_t spare = d.spare_commands; spare != 0) {
    Free(g, spare, kPhysicalFreeAttributes);
  }
  if (const uint32_t chain = d.unknown_20208; chain != 0) {
    FreeChain(g, chain);
  }
}

}  // namespace

uint32_t CreateDevice(Guest& g, uint32_t, uint32_t type, uint32_t, uint32_t flags,
                      uint32_t parameters, uint32_t device_out) {
  StackFrame frame(g.ctx, 128);
  Word(device_out) = 0;
  const uint32_t device = AllocateAlignedZeroed(g, kDeviceBytes, kDeviceAlignment);
  if (device == 0) {
    return kOutOfMemory;
  }
  DeviceObject& d = Device(device);
  uint32_t made;
  if (type == kRecordingDevice) {
    d.flags |= device_flags::kRecording;
    UseSpareCommands(d);
    made = InitRecordingDevice(g, device);
  } else {
    if ((flags & kNoTilingWorkers) == 0 && (flags & kWorkerProcessors) == 0) {
      flags |= kDefaultWorkerProcessor;
    }
    d.creation_flags = flags;
    made = InitDevice(g, device, parameters);
  }
  if (made == 0) {
    Release(g, device);
    return kOutOfMemory;
  }
  Word(device_out) = device;
  return 0;
}

uint32_t Release(Guest& g, uint32_t device) {
  DeviceObject& d = Device(device);
  if (d.reference_count != 1) {
    d.reference_count = d.reference_count - 1;
    return d.reference_count;
  }
  Shutdown(g, device);
  Free(g, Word(device - 4), kDeviceAttributes);
  return 0;
}

void TilingWorkerMain(Guest& g, uint32_t worker_address) {
  StackFrame frame(g.ctx, 160);
  TilingWorker& worker = *At<TilingWorker>(worker_address);
  const uint32_t event = AddressOf(worker.event);
  for (;;) {
    // The worker of the tiling interrupt's processor waits 30 ms at a time;
    // the others until their event is set.
    const uint32_t timeout_address = frame.Local(80);
    *At<u64_be>(timeout_address) = uint64_t(kWorkerWait);
    const DeviceObject& link_device = DeviceOfLink(worker.link);
    const uint32_t timeout =
        worker.processor == link_device.worker_processor ? timeout_address : 0;
    while (guest::kernel::WaitForObject(event, 0u, timeout, game::kernel::Caller(g)) ==
           kStatusTimeout) {
      // Timed out: present again if the device asks for it.
      const uint32_t device = link::LibraryDevice();
      DeviceObject& d = Device(device);
      guest::kernel::EnterCriticalSection(game::kernel::CurrentProcessor(g),
                                          AddressOf(d.present_lock));
      if (d.flags_10930 & device_flags_10930::kPresentAgain) {
        present::WaitForPresentInterval(g, device);
        renderer::device::present::Swap(g, device, AddressOf(d.front_buffer_header), 0u);  // Swap (D11's)
      }
      guest::kernel::LeaveCriticalSection(AddressOf(d.present_lock));
    }
    guest::kernel::ResetEvent(event);
    if (link_device.link.unknown_4 == 0) {
      return;  // the device is shutting down
    }
    renderer::RunTilingWorkerJob(g, worker_address);  // TilingWorker::RunJob (wrapped)
  }
}

void InitEnginesCallback() {
  *At<u32_be>(kEngineRegister1) = 7;
  *At<u32_be>(kEngineRegister2) = 2048;
}

void TerminateNotification(Guest& g, uint32_t registration) {
  guest::kernel::RegisterTitleTerminateNotification(registration, false);
  guest::kernel::ShutdownEngines();  // VdShutdownEngines
}

}  // namespace create
}  // namespace renderer::device

// --- The library's entry points ---

namespace {

namespace create = renderer::device::create;

}  // namespace

#define SBX_DEVICE_CREATE_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                 \
  guest::Guest g(ctx, base);

// Direct3D::CreateDevice: r3 the adapter, r4 the device type, r5 the focus
// window, r6 the flags, r7 the presentation parameters, r8 where the device
// goes.
extern "C" GUEST_FUNC(sub_8229B510) {
  SBX_DEVICE_CREATE_FALLBACK(sub_8229B510)
  ctx.r3.u64 = create::CreateDevice(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                    ctx.r7.u32, ctx.r8.u32);
}

// The device's Release: r3 the device.
extern "C" GUEST_FUNC(sub_8229B378) {
  SBX_DEVICE_CREATE_FALLBACK(sub_8229B378)
  ctx.r3.u64 = create::Release(g, ctx.r3.u32);
}

// The tiling worker's thread: r3 its TilingWorker.
extern "C" GUEST_FUNC(sub_822B1678) {
  SBX_DEVICE_CREATE_FALLBACK(sub_822B1678)
  create::TilingWorkerMain(g, ctx.r3.u32);
}

// The engines' start-up callback (VdInitializeEngines').
extern "C" GUEST_FUNC(sub_822A9B58) {
  SBX_DEVICE_CREATE_FALLBACK(sub_822A9B58)
  (void)g;
  create::InitEnginesCallback();
}

// The title's terminate notification: r3 its registration.
extern "C" GUEST_FUNC(sub_822A9B78) {
  SBX_DEVICE_CREATE_FALLBACK(sub_822A9B78)
  create::TerminateNotification(g, ctx.r3.u32);
}
