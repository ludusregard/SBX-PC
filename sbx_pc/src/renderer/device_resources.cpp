// renderer::device's resource calls (device_resources.h): the graphics
// library's texture, surface, vertex buffer and vertex declaration objects,
// their layout arithmetic, the reference counts and destruction, the
// texture queries and locks, GPU tile memory, the device's records and the
// compares with the library.

#include "renderer/device_resources.h"

#include "base/integer_ops.h"
#include "renderer/device_link.h"
#include "renderer/device_object.h"

#include "game/c_runtime.h"
#include "game/shader_objects.h"
#include "game/threads.h"

#include "base/log.h"
#include "base/settings.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <format>


SBX_SETTING_DECLARE(bool, device_compare);  // renderer/device.cpp

namespace renderer::device {
namespace {

using guest::At;

// XMemAlloc and XMemFree (game/heap.cpp; through the calls so its own
// setting chooses which heap). The attributes are the library's.
constexpr uint32_t kHeaderAttributes = 0x64800000;      // a texture's or surface's header
constexpr uint32_t kDeclarationAttributes = 0x24800000;  // a declaration; frees a header
constexpr uint32_t kTextureMemory = 0x8C800000;          // | write-combined or cached
constexpr uint32_t kTextureMemoryFree = 0xB1800000;

// Per format (its low six bits), in the image's read-only data.
struct FormatInfo {
  uint8_t surface_bits;  // low nibble: a surface's color format bits
  uint8_t bits_per_texel;
};
static_assert(sizeof(FormatInfo) == 2);
constexpr uint32_t kFormatTable = 0x82013188;
// Set once the hi-stencil memory belongs to a depth surface.
constexpr uint32_t kHiStencilTaken = 0x82955D30;
// GPU tile memory: 2,048 tiles of 5,120 bytes.
constexpr uint32_t kTileMemoryTiles = 2048;
constexpr uint32_t kTileBytes = 5120;
// The surface formats that are depth stencil buffers (24-bit integer and
// float depth), and the one made as format 7.
constexpr uint32_t kDepthFormat = 22, kDepthFloatFormat = 23, kFormat54 = 54;

uint32_t Allocate(Guest& g, uint32_t bytes, uint32_t attributes) {
  return g.Call(sub_82295118, bytes, attributes);  // XMemAlloc
}
void Free(Guest& g, uint32_t block, uint32_t attributes) {
  g.Call(sub_822951B0, block, attributes);  // XMemFree
}
void CopyGuest(Guest& g, uint32_t to, uint32_t from, uint32_t bytes) {
  g.Call(sub_8258CB90, to, from, bytes);  // memcpy (wrapped: the buffer mirror's writes)
}

// 1 << amount as the GPU code shifts: 0 from 32 on (the amount's low six
// bits).
uint32_t PowerOfTwo(uint32_t amount) {
  amount &= 63;
  return amount >= 32 ? 0 : 1u << amount;
}

// The bits needed for values below `value` (the base two logarithm rounded
// up for value >= 1), plus `extra`, as the library counts them.
uint32_t LevelBits(uint32_t value, uint32_t extra) {
  return extra - uint32_t(std::countl_zero(value - 1)) + 32;
}

uint32_t BitsPerTexel(uint32_t format) {
  return guest::Element<FormatInfo>(kFormatTable, format)->bits_per_texel;
}
uint32_t SurfaceColorBits(uint32_t format) {
  return guest::Element<FormatInfo>(kFormatTable, format)->surface_bits & 0xF;
}

uint32_t Divide(uint32_t a, uint32_t b) { return b != 0 ? a / b : 0; }

// --- The device's records ---

std::mutex g_records_lock;
std::unordered_map<uint32_t, ResourceRecord> g_records;

void Record(uint32_t object, ResourceKind kind, uint32_t words) {
  ResourceRecord record;
  record.kind = kind;
  for (uint32_t i = 0; i < words; i++) {
    record.words[i] = *guest::Element<u32_be>(object, i);
  }
  std::lock_guard lock(g_records_lock);
  g_records[object] = record;
}

void Forget(uint32_t object) {
  std::lock_guard lock(g_records_lock);
  g_records.erase(object);
}

// --- Compares ---

std::atomic<uint64_t> g_resources_compared{0}, g_resources_differing{0}, g_resource_lines{0};
constexpr uint64_t kMostLogged = 200;

// Logs the first word of `count` that differs (the device's at `ours`, the
// library's at `library`, both guest memory or host copies in guest order).
void CompareWords(const char* what, uint32_t object, const uint8_t* ours, const uint8_t* library,
                  uint32_t count, const std::string& extra = {}) {
  g_resources_compared++;
  for (uint32_t i = 0; i < count; i++) {
    uint32_t a, b;
    std::memcpy(&a, ours + 4 * i, 4);
    std::memcpy(&b, library + 4 * i, 4);
    if (a != b) {
      g_resources_differing++;
      if (g_resource_lines++ < kMostLogged) {
        SBX_LOG_INFO("renderer: device: {} {:08X} differs at +{}: device {:08X}, library {:08X}{}",
                     what, object, 4 * i, std::byteswap(a), std::byteswap(b), extra);
      }
      return;
    }
  }
  if (!extra.empty()) {
    g_resources_differing++;
    if (g_resource_lines++ < kMostLogged) {
      SBX_LOG_INFO("renderer: device: {} {:08X} differs:{}", what, object, extra);
    }
  }
}

// " name: device X, library Y" when they differ.
void CompareValue(std::string& extra, const char* name, uint32_t ours, uint32_t library) {
  if (ours != library) {
    extra += std::format(" {}: device {:08X}, library {:08X}", name, ours, library);
  }
}

}  // namespace

// --- Texture layout ---

FormatBlock BlockOf(uint32_t format) {
  if (format > 44) {
    if (format == 49 || (format > 50 && format <= 53) || (format > 57 && format <= 61)) {
      return {4, 4};
    }
    return {1, 1};
  }
  if (format == 44 || format == 39) {
    return {4, 1};
  }
  if (format == 11 || format == 12 || format == 40) {
    return {2, 1};
  }
  if (format >= 18 && format <= 20) {
    return {4, 4};
  }
  return {1, 1};
}

uint32_t TextureLevelCount(uint32_t width, uint32_t height, uint32_t depth, uint32_t border) {
  const uint32_t edges = 2 * border;
  const uint32_t depth_inside = depth - edges;
  uint32_t largest = int32_t(depth_inside) > 1 ? depth_inside : 1;
  largest = std::max(height - edges, largest);
  largest = std::max(width - edges, largest);
  return 32 - uint32_t(std::countl_zero(largest));
}

uint32_t TextureLevelBytes(uint32_t& width, uint32_t& height, uint32_t& depth,
                           uint32_t bits_per_texel, uint32_t format, uint32_t dimension,
                           uint32_t linear) {
  const uint32_t depth_tile = dimension == 2 ? 4 : 1;
  const FormatBlock block = BlockOf(format);
  // Tiled textures are padded to 32 blocks across; linear ones to 256 bytes
  // a row (at least 32 blocks).
  uint32_t row_blocks = 32;
  if (linear == 0) {
    const uint32_t per_256 = Divide(256, (block.width * block.height * bits_per_texel) >> 3);
    if (per_256 >= 32) {
      row_blocks = per_256;
    }
  }
  const uint32_t width_tile = block.width * row_blocks;
  width = (width + width_tile - 1) & ~(width_tile - 1);
  const uint32_t height_tile = block.height * 32;
  height = (height + height_tile - 1) & ~(height_tile - 1);
  depth = (depth + depth_tile - 1) & ~(depth_tile - 1);
  const uint32_t slice = ((width * bits_per_texel) >> 3) * height;
  if (dimension == 2) {
    return (depth * slice + 4095) & ~4095u;
  }
  return ((slice + 4095) & ~4095u) * depth;
}

TextureSizes TextureLayout(uint32_t width, uint32_t height, uint32_t depth, uint32_t levels,
                           uint32_t format, uint32_t dimension, uint32_t linear,
                           uint32_t packed_mips, uint32_t border, uint32_t pitch_bytes) {
  // A 2D array (dimension 1 with depth) or a cube: each slice is laid out
  // alone and the slices follow each other.
  const bool array = dimension == 1 && depth > 1;
  const bool slices = array || dimension == 3;
  uint32_t slice_depth = slices ? 1 : depth;
  const uint32_t bits = BitsPerTexel(format);
  const uint32_t edges = 2 * border;
  const uint32_t inner_width = width - edges, inner_height = height - edges;
  uint32_t width_bits = LevelBits(inner_width, border);
  uint32_t height_bits = LevelBits(inner_height, border);
  uint32_t inner_depth = 1, depth_bits = 0;
  if (dimension == 2) {
    inner_depth = slice_depth - edges;
    depth_bits = LevelBits(inner_depth, border);
  }

  // The base level: at its power-of-two size when its mips are packed into
  // it and it's small, else at its own size (or the given pitch).
  uint32_t level_width = PowerOfTwo(width_bits);
  uint32_t level_height = PowerOfTwo(height_bits);
  uint32_t level_depth = PowerOfTwo(depth_bits);
  if (!((level_width <= 16 || level_height <= 16) && packed_mips != 0)) {
    level_width = pitch_bytes == 0 ? width : Divide(pitch_bytes * 8, bits);
    level_height = height;
    level_depth = slice_depth;
  }
  TextureLevelBytes(level_width, level_height, level_depth, bits, format, dimension, linear);
  TextureSizes sizes;
  sizes.levels = levels;
  sizes.pitch = level_width;
  const uint32_t row_bytes = pitch_bytes != 0 ? pitch_bytes : (level_width * bits) >> 3;

  if (linear == 0 && !slices && dimension != 2) {
    if (dimension == 1 && levels == 1 && packed_mips == 0 && border == 0) {
      // A single plain 2D level: just its rows of blocks.
      const uint32_t block_height = BlockOf(format).height;
      sizes.base_bytes = ((block_height + height - 1) & ~(block_height - 1)) * row_bytes;
      return sizes;
    }
    sizes.base_bytes = row_bytes * level_depth * level_height;
  } else {
    if (dimension == 2) {
      sizes.base_bytes = (row_bytes * level_depth * level_height + 4095) & ~4095u;
    } else {
      sizes.base_bytes = ((row_bytes * level_height + 4095) & ~4095u) * level_depth;
    }
    if (slices) {
      sizes.base_bytes *= depth;
    }
  }

  if (levels != 0 && levels <= 1) {
    return sizes;
  }
  // The mip levels, each half the last; packed mips stop where they fit in
  // the base level's tile (16 texels: four bits).
  const uint32_t largest = std::max(inner_width, std::max(inner_height, inner_depth));
  if (levels == 0) {
    sizes.levels = 32 - uint32_t(std::countl_zero(largest));
  }
  constexpr uint32_t kPackedTailBits = 4;
  for (uint32_t left = sizes.levels - 1; left != 0; left--) {
    if (packed_mips != 0 && (width_bits <= kPackedTailBits || height_bits <= kPackedTailBits)) {
      break;
    }
    if (width_bits != 0) {
      width_bits--;
    }
    if (height_bits != 0) {
      height_bits--;
    }
    if (slice_depth > 1) {
      slice_depth >>= 1;
    }
    uint32_t mip_width = PowerOfTwo(width_bits), mip_height = PowerOfTwo(height_bits);
    uint32_t mip_depth = slice_depth;
    sizes.mip_bytes +=
        TextureLevelBytes(mip_width, mip_height, mip_depth, bits, format, dimension, linear);
  }
  if (slices) {
    // An array's slices are padded to a multiple of four.
    const uint32_t step = array ? 4 : 1;
    sizes.mip_bytes *= (depth + step - 1) & ~(step - 1);
  }
  return sizes;
}

bool TextureTypeKnown(uint32_t type) {
  return type == resource_type::kTexture || (type >= resource_type::kVolumeTexture &&
                                             type <= resource_type::kLineTexture);
}

TextureSizes SetTextureHeader(TextureHeader* header, const TextureDescription& d) {
  uint32_t dimension = 1;  // 2D (also an array)
  if (d.type == resource_type::kVolumeTexture) {
    dimension = 2;
  } else if (d.type == resource_type::kCubeTexture) {
    dimension = 3;
  } else if (d.type == resource_type::kLineTexture) {
    dimension = 0;
  }
  uint32_t levels = d.levels;
  if (levels == 0) {
    const uint32_t depth = d.type == resource_type::kVolumeTexture ? d.depth : 1;
    levels = TextureLevelCount(d.width, d.height, depth, d.border);
  }
  uint32_t packed = d.packed_mips;
  if (packed == 2) {
    packed = levels > 1 ? 1 : 0;
  }
  const uint32_t format = d.format;
  const TextureSizes sizes = TextureLayout(d.width, d.height, d.depth, levels, format & 63,
                                           dimension, (format >> 8) & 1, packed, d.border,
                                           d.pitch_bytes);

  uint32_t flags = kFlagMadeByDevice | uint32_t(ResourceKind::kTexture);
  if (d.usage & 4) {
    flags |= 0x00200000;
  }
  if (d.usage & 0x200) {
    flags |= 0x00400000;
  }
  header->base_flush = kFlushRangeEmpty;
  header->mip_flush = kFlushRangeEmpty;
  header->flags = flags;
  header->fence = 0;
  header->reference_count = 1;

  // Word 2: the size less one (and less the border), by dimension.
  const uint32_t inner = 2 * d.border + 1;
  const uint32_t width = d.width - inner, height = d.height - inner;
  switch (dimension) {
    case 0:
      header->fetch[2] = (header->fetch[2] & 0xFF000000) | (width & 0x00FFFFFF);
      break;
    case 1:
    case 3:
      header->fetch[2] = ((height << 13) & 0x03FFE000) | ((d.depth - 1) << 26) | (width & 0x1FFF);
      break;
    case 2:
      header->fetch[2] = ((height << 11) & 0x003FF800) | ((d.depth - inner) << 22) |
                         (width & 0x7FF);
      break;
  }

  const uint32_t array_texture = d.type == resource_type::kArrayTexture ? 1 : 0;
  header->fetch[0] = 2 | (((format >> 9) & 0xFF) << 2) | (header->fetch[0] & 0x003FFC00) |
                     (((sizes.pitch >> 5) & 0x1FF) << 22) | (((format >> 8) & 1) << 31);
  header->fetch[1] = (header->fetch[1] & 0xFFFFFB00) | (format & 63) |
                     (((format >> 6) & 3) << 6) | (array_texture << 10);
  header->fetch[3] = (header->fetch[3] & 0x7FF80000) | ((format >> 17) & 0x1FFF) |
                     ((d.exponent_bias & 0x3F) << 13) | ((d.border & 1) << 31);
  header->fetch[4] = (header->fetch[4] & ~0x3C0u) | (((levels - 1) << 6) & 0x3C0);
  header->fetch[5] = (header->fetch[5] & ~0xE00u) | ((dimension & 3) << 9) | ((packed & 1) << 11);
  return sizes;
}

uint32_t CreateTexture(Guest& g, const TextureDescription& description) {
  const uint32_t object = Allocate(g, sizeof(TextureHeader), kHeaderAttributes);
  if (object == 0) {
    return 0;
  }
  TextureHeader* header = At<TextureHeader>(object);
  uint8_t before[sizeof(TextureHeader)];
  std::memcpy(before, header, sizeof before);
  TextureDescription d = description;
  d.packed_mips = 2;
  d.border = 0;
  d.exponent_bias = 0;
  d.pitch_bytes = 0;
  const TextureSizes sizes = SetTextureHeader(header, d);
  if (CompareOn()) {
    CompareTextureHeader(g, object, d, sizes, before);
  }

  // Write-combined memory unless the usage asks for cached.
  const uint32_t memory = kTextureMemory | (((d.usage & 4) != 0 ? 2u : 3u) << 28);
  const uint32_t base = Allocate(g, sizes.base_bytes, memory);
  if (base == 0) {
    Free(g, object, kDeclarationAttributes);
    return 0;
  }
  uint32_t mips = 0;
  if (sizes.mip_bytes != 0) {
    mips = Allocate(g, sizes.mip_bytes, memory);
    if (mips == 0) {
      Free(g, object, kDeclarationAttributes);
      Free(g, base, kTextureMemoryFree);
      return 0;
    }
  }
  header = At<TextureHeader>(object);
  header->fetch[1] = (base & 0xFFFFF000) | (header->fetch[1] & 0xFFF);
  header->fetch[5] = (mips & 0xFFFFF000) | (header->fetch[5] & 0xFFF);
  Record(object, ResourceKind::kTexture, 13);
  return object;
}

uint32_t FillTextureHeader(Guest& g, const TextureDescription& d,
                           const TextureHeaderPlacement& placement) {
  // The pitch in blocks for a single level (or a 1x1 or a bordered 3x3x3
  // one); 0 for the rest.
  const FormatBlock block = BlockOf(d.format & 63);
  const bool single = d.levels == 1 ||
                      (d.levels == 0 && ((d.width == 1 && d.height == 1 && d.depth == 1 &&
                                          d.border == 0) ||
                                         (d.width == 3 && d.height == 3 && d.depth == 3 &&
                                          d.border != 0)));
  uint32_t pitch_blocks = 0;
  if (single && d.type == resource_type::kTexture) {
    pitch_blocks = Divide(d.pitch_bytes, block.height);
  }

  // The header is built on the stack (the library's frame) and copied out.
  guest::StackFrame frame(g.ctx, 272);
  const uint32_t local = frame.Local(144);
  TextureHeader* header = At<TextureHeader>(local);
  std::memset(header, 0, sizeof(TextureHeader));
  TextureDescription with_pitch = d;
  with_pitch.pitch_bytes = pitch_blocks;
  const TextureSizes sizes = SetTextureHeader(header, with_pitch);

  header->reference_count = 1;
  uint32_t flags = uint32_t(ResourceKind::kTexture);
  if (d.usage & 4) {
    flags |= 0x00200000;
  }
  if (d.usage & 0x200) {
    flags |= 0x00400000;
  }
  header->flags = flags;
  header->fetch[1] = (placement.base_address & 0xFFFFF000) | (header->fetch[1] & 0xFFF);
  header->base_flush = kFlushRangeEmpty;
  header->mip_flush = kFlushRangeEmpty;

  uint32_t base_bytes = sizes.base_bytes;
  if (sizes.mip_bytes != 0) {
    if (placement.mip_address == 0xFFFFFFFF) {
      // Right after the base level, on its page.
      base_bytes = (sizes.base_bytes + 4095) & ~4095u;
      header->fetch[5] =
          ((base_bytes + placement.base_address) & 0xFFFFF000) | (header->fetch[5] & 0xFFF);
    } else {
      header->fetch[5] = (header->fetch[5] & 0xFFF) | (placement.mip_address & 0xFFFFF000);
    }
  } else {
    header->fetch[5] = header->fetch[5] & 0xFFF;
  }
  if (placement.base_bytes_out != 0) {
    *At<u32_be>(placement.base_bytes_out) = base_bytes;
  }
  if (placement.mip_bytes_out != 0) {
    *At<u32_be>(placement.mip_bytes_out) = sizes.mip_bytes;
  }
  uint8_t made[sizeof(TextureHeader)];
  std::memcpy(made, header, sizeof made);
  if (placement.header != 0) {
    CopyGuest(g, placement.header, local, sizeof(TextureHeader));
    Record(placement.header, ResourceKind::kTexture, 13);
  }
  const uint32_t total = base_bytes + sizes.mip_bytes;
  if (CompareOn()) {
    CompareFilledTextureHeader(g, d, placement, total, made);
  }
  return total;
}

void FillVertexBufferHeader(VertexBufferHeader* header, uint32_t length, uint32_t usage,
                            uint32_t offset) {
  const uint32_t object = guest::AddressOf(header);
  game::crt::FillMemory(object, 0, sizeof(VertexBufferHeader));
  uint32_t flags = uint32_t(ResourceKind::kVertexBuffer);
  if (usage & 4) {
    flags |= 0x00200000;
  }
  if (usage & 0x200) {
    flags |= 0x00400000;
  }
  header->flags = flags;
  header->reference_count = 1;
  header->base_flush = kFlushRangeEmpty;
  header->address = offset | 3;
  header->size = (length & 0x03FFFFFC) | 2;
  Record(object, ResourceKind::kVertexBuffer, 8);
}

uint32_t CreateVertexDeclaration(Guest& g, uint32_t elements) {
  // Count the elements and note the streams they read.
  uint8_t streams_used[256] = {};
  uint32_t count = 0, last_stream = 0;
  for (const VertexElement* element = At<VertexElement>(elements); element->stream != 0xFF;
       element++) {
    const uint32_t stream = element->stream;
    last_stream = std::max(last_stream, stream);
    streams_used[stream] = 0xFF;
    count++;
  }
  const uint32_t element_bytes = count * sizeof(VertexElement);
  const uint32_t object =
      Allocate(g, element_bytes + sizeof(VertexDeclarationHeader) + 4, kDeclarationAttributes);
  if (object == 0) {
    return 0;
  }
  game::crt::FillMemory(object, 0, sizeof(VertexDeclarationHeader) + 4);
  VertexDeclarationHeader* header = At<VertexDeclarationHeader>(object);
  header->element_count = count;
  header->last_stream = last_stream;
  header->id = 0;
  header->reference_count = 1;
  header->flags = kFlagMadeByDevice | uint32_t(ResourceKind::kVertexDeclaration);
  header->base_flush = kFlushRangeEmpty;
  std::memcpy(header->streams_used, streams_used, sizeof header->streams_used);
  CopyGuest(g, object + sizeof(VertexDeclarationHeader), elements, element_bytes);
  Record(object, ResourceKind::kVertexDeclaration, 13);
  return object;
}

SurfaceSizes SetSurfaceHeader(Guest& g, SurfaceHeader* header, uint32_t width, uint32_t height,
                              uint32_t format, uint32_t multisample,
                              const SurfaceParameters* parameters) {
  uint32_t kind = format & 63;
  const bool depth = kind == kDepthFormat || kind == kDepthFloatFormat;
  if (kind == kFormat54) {
    kind = 7;
  }
  header->reference_count = 1;
  header->flags = uint32_t(ResourceKind::kSurface);
  header->base_flush = kFlushRangeEmpty;
  SurfaceSizes sizes;
  sizes.tiles = g.Call(sub_8209AE88, width, height, format,
                       multisample);  // Surface::EdramTiles (game/app_start_up.cpp)
  if (depth) {
    // Hi-stencil: a bit per 32x16 block of samples (multisampling doubles
    // the height, and at 4x the width too).
    const uint32_t samples_wide = multisample == 2 ? width * 2 : width;
    const uint32_t samples_high = int32_t(multisample) >= 1 ? height * 2 : height;
    sizes.hi_stencil_tiles = (((samples_wide + 31) >> 5) * ((samples_high + 15) >> 4)) & 0x7FFFFF;
  }

  uint32_t base = 0, exponent_bias = 0;
  uint32_t hi_stencil_base = 0xFFFFFFFF;  // none
  if (parameters != nullptr) {
    base = parameters->base;
    hi_stencil_base = parameters->hi_stencil_base;
    exponent_bias = parameters->color_exponent_bias;
  } else if (depth && *At<u32_be>(kHiStencilTaken) == 0) {
    hi_stencil_base = 0;
  }

  // The tile row: 80 pixels wide (40 at 4x multisampling), the width padded
  // to 32 (16).
  uint32_t row_pixels, padded_width;
  if (multisample == 0 || multisample == 1) {
    row_pixels = Divide(width + 79, 80) * 80;
    padded_width = (width + 31) & ~31u;
  } else {
    row_pixels = Divide(width + 39, 40) * 40;
    padded_width = (width + 15) & ~15u;
  }
  const uint32_t mode = (multisample & 3) | (padded_width << 2);
  header->format = format;
  header->surface_info = (mode << 16) | (row_pixels & 0x3FFF);
  header->size = (header->size & 7) | ((width - 1) << 18) | (((height - 1) << 3) & 0x0003FFF8);

  const uint32_t color_bits = SurfaceColorBits(kind);
  if (depth) {
    header->info = ((color_bits & 1) << 16) | (base & 0xFFF);
    if (hi_stencil_base == 0xFFFFFFFF) {
      header->hi_stencil = 0;
    } else {
      const uint32_t not_integer = kind != kDepthFormat ? 1 : 0;
      header->hi_stencil = 1 | ((not_integer | ((hi_stencil_base << 13) & 0xFFFFE000)) << 4);
    }
  } else {
    uint32_t bits = color_bits;
    // A plain 8-bit unsigned RGBA format with no color bits is marked 1.
    if (bits == 0 && (format & 0x20000) == 0 && (format & 0x600) == 0x600 &&
        (format & 0x1800) == 0x1800 && (format & 0x6000) == 0x6000 && (format & 0x18000) == 0) {
      bits = 1;
    }
    bits = (bits & ~0x3F0u) | ((exponent_bias << 4) & 0x3F0);
    header->info = (std::rotl(bits, 16) & 0x03FF0000) | (base & 0xFFF);
  }
  header->tile_bytes = sizes.tiles * kTileBytes;
  return sizes;
}

uint32_t CreateSurface(Guest& g, uint32_t width, uint32_t height, uint32_t format,
                       uint32_t multisample, uint32_t parameters) {
  const uint32_t object = Allocate(g, sizeof(SurfaceHeader), kHeaderAttributes);
  if (object == 0) {
    return 0;
  }
  uint8_t before[sizeof(SurfaceHeader)];
  std::memcpy(before, At<SurfaceHeader>(object), sizeof before);
  const SurfaceSizes sizes = SetSurfaceHeader(g, At<SurfaceHeader>(object), width, height, format,
                                              multisample, At<SurfaceParameters>(parameters));
  if (CompareOn()) {
    CompareSurfaceHeader(g, object, width, height, format, multisample, parameters, sizes, before);
  }
  SurfaceHeader* header = At<SurfaceHeader>(object);
  header->flags = header->flags | kFlagMadeByDevice;
  if (parameters == 0) {
    // Its own tile memory.
    const uint32_t kind = header->format & 63;
    const bool depth = kind == kDepthFormat || kind == kDepthFloatFormat;
    u32_be base_out;
    if (!AllocateTiles(g, sizes.tiles, &base_out)) {
      Free(g, object, kDeclarationAttributes);
      return 0;
    }
    const uint32_t base = base_out;
    if (base + sizes.tiles > kTileMemoryTiles) {
      FreeTiles(g, base, sizes.tiles);
      Free(g, object, kDeclarationAttributes);
      return 0;
    }
    header = At<SurfaceHeader>(object);
    header->flags = header->flags | kFlagTileMemory;
    header->info = (header->info & 0xFFFFF000) | (base & 0xFFF);
    // The first depth surface made this way takes the hi-stencil memory.
    if (depth && *At<u32_be>(kHiStencilTaken) == 0) {
      *At<u32_be>(kHiStencilTaken) = 1;
      header->hi_stencil = header->hi_stencil & 0x1FFFF;
    }
  }
  Record(object, ResourceKind::kSurface, 12);
  return object;
}

uint32_t ResourceType(const ResourceHeader* resource) {
  const uint32_t flags = resource->flags;
  const uint32_t kind = flags & kResourceKindMask;
  if (kind == uint32_t(ResourceKind::kTexture)) {
    const TextureHeader* texture = static_cast<const TextureHeader*>(resource);
    switch ((texture->fetch[5] >> 9) & 3) {
      case 3:
        return resource_type::kCubeTexture;
      case 2:
        return resource_type::kVolumeTexture;
      case 0:
        return resource_type::kLineTexture;
      default:
        return (texture->fetch[1] & 0x400) != 0 ? resource_type::kArrayTexture : kind;
    }
  }
  if (kind == uint32_t(ResourceKind::kSurface) && (flags & kFlagChildSurface) != 0) {
    // A surface of a texture's level: the texture's dimension is 2D.
    const uint32_t texture = static_cast<const SurfaceHeader*>(resource)->surface_info;
    const TextureHeader* parent = At<TextureHeader>(texture);
    if ((parent->fetch[5] & 0x600) == 0x400) {
      return resource_type::kTextureSurface;
    }
  }
  return kind;
}

namespace {
// A surface of a texture's level keeps its texture at +24.
ResourceHeader* ParentTexture(ResourceHeader* resource) {
  const uint32_t flags = resource->flags;
  if ((flags & kResourceKindMask) == uint32_t(ResourceKind::kSurface) &&
      (flags & kFlagChildSurface) != 0) {
    return At<ResourceHeader>(static_cast<SurfaceHeader*>(resource)->surface_info);
  }
  return nullptr;
}
}  // namespace

uint32_t AddRef(ResourceHeader* resource) {
  if (resource->reference_count == 0) {
    if (ResourceHeader* parent = ParentTexture(resource)) {
      AddRef(parent);
    }
  }
  resource->reference_count = resource->reference_count + 1;
  return resource->reference_count;
}

uint32_t Release(Guest& g, ResourceHeader* resource) {
  if (resource->reference_count != 1) {
    resource->reference_count = resource->reference_count - 1;
    return resource->reference_count;
  }
  if (ResourceHeader* parent = ParentTexture(resource)) {
    Release(g, parent);
  }
  const uint32_t object = guest::AddressOf(resource);
  Forget(object);
  Destroy(g, resource);
  return 0;
}

// --- Destroying resources ---

namespace {


// Holds the address of the library's device pointer (set when the image is
// loaded).
constexpr uint32_t kDevicePointerSlot = 0x820007A0;
// The tile memory allocator's map, made at the first allocation.
constexpr uint32_t kTileMemoryMap = 0x82956278;
constexpr uint32_t kTileMemoryMapAttributes = 0x64800000;
constexpr uint32_t kTileMemoryMapTiles = 6144;
constexpr uint32_t kTileMemoryEndMarker = 0x55555555;

uint32_t LibraryDeviceAddress() {
  return *At<u32_be>(*At<u32_be>(kDevicePointerSlot));
}

// Waits until the GPU is past `fence` (the library's wait; the reason is
// what it counts the wait under).
void WaitForFence(Guest& g, uint32_t device, uint32_t fence, uint32_t reason,
                  ResourceHeader* resource) {
  (void)resource;
  link::WaitForFence(g, device, fence, reason);
}

// The GPU's address for a CPU address (memory from 0xE0000000 sits 4 KB on).
uint32_t GpuAddress(uint32_t address) {
  return ((((address >> 20) & 0xFFF) + 512) & 0x1000) + (address & 0x1FFFFFFF);
}

// Adds to a guest word in one step; returns the word before.
uint32_t AtomicAdd(u32_be* word, uint32_t value) {
  uint32_t seen = __atomic_load_n(&word->raw, __ATOMIC_SEQ_CST);
  while (!__atomic_compare_exchange_n(&word->raw, &seen,
                                      std::byteswap(std::byteswap(seen) + value), false,
                                      __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
  }
  return std::byteswap(seen);
}

using base::ShiftRight;

uint32_t AtLeastOne(uint32_t value) { return value > 1 ? value : 1; }

// The row bytes of a level from the fetch constant's pitch (32-texel units).
uint32_t PitchRowBytes(uint32_t fetch0, uint32_t bits) {
  return (((fetch0 >> 22) & 0x1FF) * bits << 2) & 0x1FFFFFFC;
}

}  // namespace

void Destroy(Guest& g, ResourceHeader* resource) {
  const uint32_t device = LibraryDeviceAddress();
  const uint32_t flags = resource->flags;
  const uint32_t object = guest::AddressOf(resource);
  auto wait = [&](uint32_t reason) {
    const uint32_t fence = resource->fence;
    if (fence != 0 && device != 0) {
      WaitForFence(g, device, fence, reason, resource);
    }
  };
  switch (ResourceKind(flags & kResourceKindMask)) {
    case ResourceKind::kVertexBuffer:
      wait(9);
      Free(g, static_cast<VertexBufferHeader*>(resource)->address & ~3u, kTextureMemoryFree);
      break;
    case ResourceKind::kIndexBuffer:
      wait(11);
      Free(g, static_cast<DataResourceHeader*>(resource)->data, kTextureMemoryFree);
      break;
    case ResourceKind::kTexture: {
      wait(13);
      const TextureHeader* texture = static_cast<TextureHeader*>(resource);
      const uint32_t base = texture->fetch[1] & 0xFFFFF000;
      const uint32_t mips = texture->fetch[5] & 0xFFFFF000;
      Free(g, base, kTextureMemoryFree);
      Free(g, mips, kTextureMemoryFree);
      break;
    }
    case ResourceKind::kSurface:
      // A surface of a texture's level owns nothing.
      if ((flags & kFlagChildSurface) == 0) {
        const SurfaceHeader* surface = static_cast<SurfaceHeader*>(resource);
        if ((flags & kFlagTileMemory) != 0) {
          FreeTiles(g, surface->info & 0xFFF, surface->tile_bytes / kTileBytes);
        }
        // The surface held the hi-stencil memory.
        if ((surface->hi_stencil & 1) != 0) {
          *At<u32_be>(kHiStencilTaken) = 0;
        }
      }
      break;
    case ResourceKind::kVertexDeclaration:
      break;
    case ResourceKind::kVertexShader:
      wait(7);
      Free(g, At<game::VertexShader>(object)->code, kTextureMemoryFree);
      break;
    case ResourceKind::kPixelShader:
      wait(8);
      Free(g, At<game::PixelShader>(object)->code, kTextureMemoryFree);
      break;
    case ResourceKind::kConstantBuffer:
      wait(17);
      Free(g, static_cast<DataResourceHeader*>(resource)->data, kTextureMemoryFree);
      break;
    case ResourceKind::kCommandBuffer: {
      wait(15);
      // The original flushes the CPU's data cache over the buffer's ranges
      // first: nothing to do on the PC.
      const CommandBufferHeader* buffer = static_cast<CommandBufferHeader*>(resource);
      if (buffer->memory != 0) {
        Free(g, buffer->memory, kTextureMemoryFree);
      } else {
        g.CallAddress(buffer->free_callback, uint32_t(buffer->free_context));
      }
      break;
    }
    default:
      break;
  }
  Free(g, object, kDeclarationAttributes);
}

// --- Texture queries ---

TextureSize TextureDimensions(const TextureHeader* texture) {
  const uint32_t size = texture->fetch[2];
  const uint32_t add = 2 * (texture->fetch[3] >> 31) + 1;  // less one, less the border
  TextureSize out;
  switch ((texture->fetch[5] >> 9) & 3) {
    case 0:
      out.width = (size & 0x00FFFFFF) + add;
      out.height = 1;
      out.depth = 1;
      break;
    case 2:
      out.width = (size & 0x7FF) + add;
      out.height = ((size >> 11) & 0x7FF) + add;
      out.depth = ((size >> 22) & 0x3FF) + add;
      break;
    default:
      out.width = (size & 0x1FFF) + add;
      out.height = ((size >> 13) & 0x1FFF) + add;
      out.depth = 1;
      break;
  }
  return out;
}

uint32_t TextureFormat(const TextureHeader* texture) {
  // The fields SetTextureHeader spread over the fetch constant, gathered
  // back: the swizzle (word 3), the sign bits and linear bit (word 0), the
  // endianness and format (word 1).
  const uint32_t f0 = texture->fetch[0], f1 = texture->fetch[1], f3 = texture->fetch[3];
  uint32_t v = ((f3 >> 7) & 0x38) | ((f3 >> 7) & 7);
  v = (v << 3) | ((f3 >> 4) & 7);
  v = (v << 3) | ((f3 >> 1) & 7);
  v = (v << 1) | (f3 & 1);
  v = (v << 2) | ((f0 >> 8) & 3);
  v = (v << 2) | ((f0 >> 6) & 3);
  v = (v << 2) | ((f0 >> 4) & 3);
  v = (v << 2) | ((f0 >> 2) & 3);
  v = (v << 1) | (f0 >> 31);
  v = (v << 2) | ((f1 >> 6) & 3);
  return (v << 6) | (f1 & 63);
}

LevelLayout TextureLevelLayout(const TextureHeader* texture, uint32_t level) {
  const uint32_t format = texture->fetch[1] & 63;
  const uint32_t bits = BitsPerTexel(format);
  const uint32_t type = ResourceType(texture);
  const TextureSize size = TextureDimensions(texture);
  LevelLayout out;
  out.width = size.width;
  out.height = size.height;
  out.depth = size.depth;
  // The level's size padded to the GPU's tiles.
  uint32_t width, height, depth;
  if (type == resource_type::kSurface) {
    const uint32_t f0 = texture->fetch[0];
    width = size.width;
    height = size.height;
    depth = size.depth;
    out.row_bytes = PitchRowBytes(f0, bits);
    TextureLevelBytes(width, height, depth, bits, format, (texture->fetch[5] >> 9) & 3, f0 >> 31);
  } else {
    const uint32_t border = texture->fetch[3] >> 31;
    const uint32_t edges = 2 * border;
    const uint32_t f5 = texture->fetch[5];
    const uint32_t dimension = (f5 >> 9) & 3;
    const bool packed = (f5 & 0x800) != 0;
    const uint32_t width_bits = LevelBits(size.width - edges, border);
    const uint32_t height_bits = LevelBits(size.height - edges, border);
    const uint32_t pow_width = PowerOfTwo(width_bits);
    const uint32_t pow_height = PowerOfTwo(height_bits);
    const uint32_t pow_depth =
        dimension == 2 ? PowerOfTwo(LevelBits(size.depth - edges, border)) : 1;
    if (level == 0) {
      // The base level: at its power-of-two size when its mips are packed
      // into it and it's small.
      width = pow_width;
      height = pow_height;
      depth = pow_depth;
      if (!((pow_width <= 16 || pow_height <= 16) && packed)) {
        width = size.width;
        height = size.height;
        depth = size.depth;
      }
      const uint32_t f0 = texture->fetch[0];
      const uint32_t linear = f0 >> 31;
      TextureLevelBytes(width, height, depth, bits, format, dimension, linear);
      if (linear == 0 && (texture->fetch[1] & 0x400) == 0 && !packed && dimension == 1 &&
          (texture->fetch[4] & 0x3C0) == 0 && border == 0) {
        // A single plain 2D level: its rows of blocks.
        const uint32_t block_height = BlockOf(texture->fetch[1] & 63).height;
        height = (block_height + size.height - 1) & ~(block_height - 1);
      }
      out.row_bytes = PitchRowBytes(f0, bits);
    } else {
      out.width = AtLeastOne(ShiftRight(size.width - edges, level)) + edges;
      out.height = AtLeastOne(ShiftRight(size.height - edges, level)) + edges;
      out.depth = dimension == 2 ? AtLeastOne(ShiftRight(size.depth - edges, level)) + edges : 1;
      if (packed) {
        // Levels in the packed tail are laid out as its first.
        const int32_t smaller = std::min(int32_t(width_bits), int32_t(height_bits));
        const uint32_t tail = smaller - 4 > 0 ? uint32_t(smaller - 4) : 0;
        if (level >= tail) {
          level = tail;
        }
      }
      width = AtLeastOne(ShiftRight(pow_width, level));
      height = AtLeastOne(ShiftRight(pow_height, level));
      depth = AtLeastOne(ShiftRight(pow_depth, level));
      TextureLevelBytes(width, height, depth, bits, format, dimension, texture->fetch[0] >> 31);
      out.row_bytes = (width * bits) >> 3;
    }
  }
  out.bytes = out.row_bytes * height;
  // Page-rounded, except tiled 2D textures' first two levels and 2D layouts.
  const bool tiled = (texture->fetch[0] & 0x80000000) == 0;
  if (!(tiled && level <= 1 &&
        (type == resource_type::kTexture || type == resource_type::kLineTexture))) {
    if ((texture->fetch[5] & 0x600) != 0x400) {
      out.bytes = (out.bytes + 4095) & ~4095u;
    }
  }
  return out;
}

void DescribeTextureLevel(const TextureHeader* texture, uint32_t level,
                          SurfaceDescription* description) {
  const LevelLayout layout = TextureLevelLayout(texture, level);
  description->format = TextureFormat(texture);
  description->type = ResourceType(texture);
  description->usage = 0;
  description->pool = 0;
  description->multisample_quality = 0;
  description->width = layout.width;
  description->height = layout.height;
  description->multisample = 0;
}

void DescribeSurface(const SurfaceHeader* surface, SurfaceDescription* description) {
  if ((surface->flags & kFlagChildSurface) != 0) {
    DescribeTextureLevel(At<TextureHeader>(surface->surface_info), surface->info >> 28,
                         description);
  } else {
    description->usage = 0;
    description->pool = 0;
    description->multisample_quality = 0;
    description->format = surface->format;
    description->width = ((surface->size >> 18) & 0x3FFF) + 1;
    description->height = ((surface->size >> 3) & 0x7FFF) + 1;
    description->multisample = (surface->surface_info >> 16) & 3;
  }
  description->type = resource_type::kSurface;
}

PackedMipPlace PackedMipOffset(uint32_t tail_level, uint32_t width, uint32_t height,
                               uint32_t depth, uint32_t row_bytes, uint32_t slice_bytes,
                               uint32_t format) {
  const uint32_t bits = BitsPerTexel(format);
  const FormatBlock block = BlockOf(format);
  const uint32_t width_bits = 32 - uint32_t(std::countl_zero(width - 1));
  const uint32_t height_bits = 32 - uint32_t(std::countl_zero(height - 1));
  const uint32_t depth_bits = 32 - uint32_t(std::countl_zero(depth - 1));
  const uint32_t sizes[2] = {PowerOfTwo(width_bits), PowerOfTwo(height_bits)};
  // The tail runs along the longer side: its first three levels at 16, 8 and
  // 4 texels across it, the rest along the other side, then in slices.
  uint32_t texels[2] = {0, 0};  // across, down
  uint32_t slice = 0;
  uint32_t side = height_bits < width_bits ? 1 : 0;
  if (tail_level < 3) {
    texels[side] = 16u >> tail_level;
  } else {
    side ^= 1;
    texels[side] = ShiftRight(sizes[side], tail_level - 2);
    if (texels[side] < 4) {
      const uint32_t slices = depth_bits - tail_level;
      slice = (slices > 1 ? slices : 1) * 4;
    }
  }
  PackedMipPlace place;
  place.blocks_across = texels[0] / block.width;
  place.blocks_down = texels[1] / block.height;
  place.slice = slice;
  place.offset =
      ((block.width * bits * texels[0]) >> 3) + texels[1] * row_bytes + slice * slice_bytes;
  return place;
}

LevelPlace TextureLevelPlace(const TextureHeader* texture, uint32_t face, uint32_t level) {
  const uint32_t bits = BitsPerTexel(texture->fetch[1] & 63);
  const uint32_t border = texture->fetch[3] >> 31;
  const uint32_t edges = 2 * border;
  const uint32_t dimension = (texture->fetch[5] >> 9) & 3;
  const uint32_t linear = texture->fetch[0] >> 31;
  const TextureSize size = TextureDimensions(texture);
  LevelPlace place;
  place.width = size.width;
  place.height = size.height;
  place.depth = size.depth;
  const uint32_t pow_width = PowerOfTwo(LevelBits(size.width - edges, border));
  uint32_t rows = PowerOfTwo(LevelBits(size.height - edges, border));
  uint32_t slices = dimension == 2 ? PowerOfTwo(LevelBits(size.depth - edges, border)) : 1;
  const bool packed = (pow_width <= 16 || rows <= 16) && (texture->fetch[5] & 0x800) != 0;
  // The base level and a packed tail start at the base address; the other
  // levels after the mip address.
  uint32_t address =
      ((level != 0 && !packed) ? texture->fetch[5] : texture->fetch[1]) & 0xFFFFF000;
  uint32_t row_bytes = 0;
  if (level == 0 && !packed) {
    const uint32_t f5 = texture->fetch[5], f1 = texture->fetch[1];
    const uint32_t level_dimension = (f5 >> 9) & 3;
    const uint32_t format = f1 & 63;
    uint32_t width = size.width, height = size.height, depth = size.depth;
    TextureLevelBytes(width, height, depth, bits, format, level_dimension, linear);
    const uint32_t f0 = texture->fetch[0];
    if ((f0 & 0x80000000) == 0 && (f1 & 0x400) == 0 && (f5 & 0x800) == 0 &&
        level_dimension == 1 && (texture->fetch[4] & 0x3C0) == 0 &&
        (texture->fetch[3] & 0x80000000) == 0) {
      // A single plain 2D level: its rows of blocks.
      const uint32_t block_height = BlockOf(format).height;
      rows = (block_height + size.height - 1) & ~(block_height - 1);
    } else {
      rows = height;
    }
    slices = depth;
    row_bytes = dimension == 0 ? (width * bits) >> 3 : PitchRowBytes(f0, bits);
  } else {
    place.width = AtLeastOne(ShiftRight(size.width - edges, level)) + edges;
    place.height = AtLeastOne(ShiftRight(size.height - edges, level)) + edges;
    place.depth =
        dimension == 2 ? AtLeastOne(ShiftRight(size.depth - edges, level)) + edges : 1;
    // A cube's faces and an array's slices (padded to four) each hold every
    // level.
    uint32_t faces = 1;
    const uint32_t type = ResourceType(texture);
    if (type == resource_type::kCubeTexture || type == resource_type::kArrayTexture) {
      const uint32_t step = PowerOfTwo(((texture->fetch[1] >> 10) & 1) * 2);
      faces = (((texture->fetch[2] >> 26) & 63) + step) & ~(step - 1);
    }
    // Each level's size as a power of two (in bits); a packed texture's
    // walk starts at the base level.
    uint32_t width_log = 31 - uint32_t(std::countl_zero(pow_width));
    uint32_t height_log = 31 - uint32_t(std::countl_zero(rows));
    uint32_t depth_log = 31 - uint32_t(std::countl_zero(slices));
    int32_t remaining;
    if (packed) {
      remaining = int32_t(level);
      width_log++;
      height_log++;
      depth_log++;
    } else {
      remaining = int32_t(level) - 1;
    }
    const uint32_t f5 = texture->fetch[5];
    const uint32_t level_dimension = (f5 >> 9) & 3;
    const uint32_t level_linear = texture->fetch[0] >> 31;
    const uint32_t format = texture->fetch[1] & 63;
    // remaining < 0 only for levels from 2^31 on (the original then reads a
    // stack word it never wrote); the row bytes stay 0.
    while (remaining >= 0) {
      if (width_log != 0) {
        width_log--;
      }
      if (height_log != 0) {
        height_log--;
      }
      if (depth_log != 0) {
        depth_log--;
      }
      const uint32_t width = PowerOfTwo(width_log), height = PowerOfTwo(height_log);
      uint32_t padded_width = width, padded_height = height, padded_depth = PowerOfTwo(depth_log);
      TextureLevelBytes(padded_width, padded_height, padded_depth, bits, format, level_dimension,
                        level_linear);
      row_bytes = (padded_width * bits) >> 3;
      rows = padded_height;
      if ((width <= 16 || height <= 16) && (f5 & 0x800) != 0) {
        // In the packed tail: the levels from here share one tile.
        place.tail_offset = PackedMipOffset(uint32_t(remaining), width, height,
                                            PowerOfTwo(depth_log), row_bytes, row_bytes * rows,
                                            format)
                                .offset;
        slices = padded_depth;
        address += place.tail_offset;
        break;
      }
      slices = padded_depth;
      if (remaining > 0) {
        // Step over this level (each face's).
        const uint32_t bytes = level_dimension != 2
                                   ? ((row_bytes * rows + 4095) & ~4095u) * slices
                                   : (row_bytes * slices * rows + 4095) & ~4095u;
        address += bytes * faces;
      }
      remaining--;
    }
  }
  const uint32_t slice_bytes = row_bytes * rows;
  const uint32_t slice_pages = (slice_bytes + 4095) & ~4095u;
  place.address = slice_pages * face + address;
  place.row_bytes = row_bytes;
  if ((texture->fetch[5] & 0x600) != 0x400) {
    place.slice_bytes = slice_pages;
    place.level_bytes = slice_pages * slices;
  } else {
    // 2D: the slices packed, the level page-rounded.
    place.slice_bytes = slice_bytes;
    place.level_bytes = (slice_bytes * slices + 4095) & ~4095u;
  }
  return place;
}

uint32_t TextureSurfaceLevel(Guest& g, uint32_t texture, uint32_t level) {
  // (The original works out the level's place first and doesn't use it.)
  const uint32_t object = Allocate(g, sizeof(SurfaceHeader), kHeaderAttributes);
  if (object == 0) {
    return 0;
  }
  TextureHeader* parent = At<TextureHeader>(texture);
  SurfaceHeader* surface = At<SurfaceHeader>(object);
  surface->surface_info = texture;
  surface->flags = kFlagChildSurface | kFlagMadeByDevice | uint32_t(ResourceKind::kSurface) |
                   (parent->flags & kFlagCachedMemory);
  surface->reference_count = 1;
  surface->base_flush = kFlushRangeEmpty;
  // The level (face 0); the low bits as allocated.
  surface->info = (surface->info & 0x003FFFFF) | ((level & 0xF) << 28);
  AddRef(parent);
  Record(object, ResourceKind::kSurface, 12);
  return object;
}

// --- Locks ---

namespace {

// The record's lock count (the device's own count of the object's locks).
void CountLock(uint32_t object, int32_t change) {
  std::lock_guard lock(g_records_lock);
  const auto it = g_records.find(object);
  if (it != g_records.end()) {
    it->second.locks = uint32_t(int32_t(it->second.locks) + change);
  }
}

}  // namespace

void WidenDeferredFlush(uint32_t range, uint32_t start, uint32_t end) {
  // Both words in one 64-bit step: the end (first word) only grows, the
  // start (second word) only shrinks.
  uint64_t* both = reinterpret_cast<uint64_t*>(guest::Host(range));
  uint64_t seen = __atomic_load_n(both, __ATOMIC_SEQ_CST);
  for (;;) {
    const uint64_t value = std::byteswap(seen);
    const uint32_t old_end = uint32_t(value >> 32), old_start = uint32_t(value);
    const uint32_t new_start = start < old_start ? start : old_start;
    const uint32_t new_end = end > old_end ? end : old_end;
    const uint64_t widened = std::byteswap((uint64_t(new_end) << 32) | new_start);
    if (__atomic_compare_exchange_n(both, &seen, widened, false, __ATOMIC_SEQ_CST,
                                    __ATOMIC_SEQ_CST)) {
      return;
    }
  }
}

uint32_t Lock(Guest& g, ResourceHeader* resource, uint32_t wait_reason, uint32_t level,
              uint32_t base_address, uint32_t mip_address, uint32_t address, uint32_t bytes,
              uint32_t flags, uint32_t command_word) {
  // Wait for the GPU's use (a surface of a texture's level: the texture's).
  const uint32_t first = resource->flags;
  const ResourceHeader* fenced = resource;
  if ((first & kResourceKindMask) == uint32_t(ResourceKind::kSurface) &&
      (first & kFlagChildSurface) != 0) {
    if (const uint32_t parent = static_cast<SurfaceHeader*>(resource)->surface_info; parent != 0) {
      fenced = At<ResourceHeader>(parent);
    }
  }
  const uint32_t fence =
      (flags & (kLockReadOnly | kLockReadFence)) != 0 ? fenced->read_fence : fenced->fence;
  if (fence != 0) {
    WaitForFence(g, LibraryDeviceAddress(), fence, wait_reason, resource);
  }

  if ((flags & (kLockNoGpuFlush | kLockReadOnly)) == 0) {
    // Flush the GPU's caches over the range: the commands go in the
    // device's command buffer, or the range waits for the device's thread.
    DeviceObject* device = At<DeviceObject>(LibraryDeviceAddress());
    const uint32_t start = GpuAddress(address);
    const uint32_t end = start + bytes;
    const uint32_t thread = g.Call(sub_8259F4D0);  // GetCurrentThreadId
    if (device->owner_thread != thread) {
      WidenDeferredFlush(guest::AddressOf(&device->deferred_flush_end), start, end);
    } else {
      uint32_t write = device->command_write;
      if (write > device->command_limit) {
        write = g.Call(sub_8229C8D8, device);  // ends the command segment (renderer/draw_packets.cpp)
      }
      const uint32_t first_page = start & 0xFFFFF000;
      // The coherency registers' size and base, then a wait until the flush
      // is done.
      const uint32_t commands[] = {0x00000A31, command_word, 0x00010A2F,
                                   ((end + 4095) & 0xFFFFF000) - first_page, first_page,
                                   0xC0043C00, 3, 0x00000A31, 0, 0x80000000, 8};
      for (const uint32_t word : commands) {
        write += 4;
        *At<u32_be>(write) = word;
      }
      device->command_write = write;
    }
  }

  if ((flags & kLockReadOnly) != 0 || (resource->flags & kFlagCachedMemory) != 0) {
    if ((flags & kLockNoFlushRange) == 0) {
      // Widen the flush range by the lines written.
      uint32_t offset;
      u32_be* range;
      if (level != 0 && mip_address != 0) {
        offset = address - mip_address;
        range = &static_cast<TextureHeader*>(resource)->mip_flush;
      } else {
        offset = address - base_address;
        range = &resource->base_flush;
      }
      const uint32_t first_line = offset >> 7;
      const uint32_t end_line = (offset + bytes + 127) >> 7;
      const uint32_t word = *range;
      const uint32_t old_end = word & 0xFFFF, old_first = word >> 16;
      const uint32_t new_end = end_line > old_end ? end_line : old_end;
      const uint32_t new_first = first_line < old_first ? first_line : old_first;
      *range = (new_first << 16) | new_end;
    }
    if ((flags & kLockReadOnly) != 0) {
      // Read through the cached view of the memory.
      address = GpuAddress(address) + 0xC0000000;
    }
  }
  AtomicAdd(&resource->flags, kOneLock);
  CountLock(guest::AddressOf(resource), 1);
  return address;
}

uint32_t Unlock(ResourceHeader* resource, uint32_t base_address, uint32_t mip_address) {
  const uint32_t before = AtomicAdd(&resource->flags, uint32_t(-int32_t(kOneLock)));
  uint32_t answer = guest::AddressOf(resource);
  if ((before & kLockCountMask) == kOneLock) {
    // The last lock: the CPU's data cache is flushed over the ranges written
    // (nothing to do on the PC; the original's flush call leaves the range's
    // start in its answer) and the ranges emptied.
    auto empty = [&](u32_be* range, uint32_t from) {
      const uint32_t word = *range;
      if (word == kFlushRangeEmpty) {
        return;
      }
      *range = kFlushRangeEmpty;
      if ((resource->flags & kFlagCachedMemory) == 0) {
        from = GpuAddress(from) - 0x40000000;
      }
      answer = ((word >> 16) << 7) + from;
    };
    empty(&resource->base_flush, base_address);
    if (mip_address != 0) {
      empty(&static_cast<TextureHeader*>(resource)->mip_flush, mip_address);
    }
  }
  __atomic_thread_fence(__ATOMIC_SEQ_CST);
  CountLock(guest::AddressOf(resource), -1);
  return answer;
}

LockedLevel LockTextureLevel(Guest& g, TextureHeader* texture, uint32_t face, uint32_t level,
                             uint32_t flags) {
  const LevelPlace place = TextureLevelPlace(texture, face, level);
  LockedLevel locked;
  locked.address = place.address;
  locked.slice_bytes = place.slice_bytes;
  locked.tail_offset = place.tail_offset;
  // The pitch counts rows of blocks.
  locked.pitch = place.row_bytes * BlockOf(texture->fetch[1] & 63).height;
  constexpr uint32_t kTextureLockWait = 14;
  constexpr uint32_t kTextureFlushCommand = 0x02000000;
  locked.lock_answer = Lock(g, texture, kTextureLockWait, level, texture->fetch[1] & 0xFFFFF000,
                            texture->fetch[5] & 0xFFFFF000, place.address - place.tail_offset,
                            place.level_bytes, flags, kTextureFlushCommand);
  locked.address = place.tail_offset + locked.lock_answer;
  return locked;
}

uint32_t LockTextureRect(Guest& g, TextureHeader* texture, uint32_t face, uint32_t level,
                         LockedRect* locked, const LockArea* area, uint32_t flags) {
  const LockedLevel level_lock = LockTextureLevel(g, texture, face, level, flags);
  uint32_t bits = level_lock.address;
  if (area != nullptr) {
    const uint32_t texel_bits = BitsPerTexel(texture->fetch[1] & 63);
    bits = ((texel_bits * area->left) >> 3) + area->top * level_lock.pitch + level_lock.address;
  }
  locked->pitch = level_lock.pitch;
  locked->bits = bits;
  return level_lock.lock_answer;
}

uint32_t LockSurfaceRect(Guest& g, SurfaceHeader* surface, LockedRect* locked,
                         const LockArea* area, uint32_t flags) {
  const uint32_t info = surface->info;
  return LockTextureRect(g, At<TextureHeader>(surface->surface_info), (info >> 22) & 63,
                         info >> 28, locked, area, flags);
}

uint32_t UnlockSurfaceRect(SurfaceHeader* surface) {
  TextureHeader* texture = At<TextureHeader>(surface->surface_info);
  return Unlock(texture, texture->fetch[1] & 0xFFFFF000, texture->fetch[5] & 0xFFFFF000);
}

// --- GPU tile memory ---

bool AllocateTiles(Guest& g, uint32_t count, u32_be* base_out) {
  u32_be* slot = At<u32_be>(kTileMemoryMap);
  uint32_t map = *slot;
  if (map == 0) {
    // The first allocation makes the map; a thread that loses the race to
    // install it frees its own.
    const uint32_t made = Allocate(g, sizeof(TileMemoryMap), kTileMemoryMapAttributes);
    if (made == 0) {
      return false;
    }
    g.Call(__imp__RtlInitializeCriticalSection, made);
    TileMemoryMap* fresh = At<TileMemoryMap>(made);
    fresh->free_tiles = kTileMemoryMapTiles;
    fresh->end_marker = kTileMemoryEndMarker;
    uint32_t expected = 0;
    if (__atomic_compare_exchange_n(&slot->raw, &expected, std::byteswap(made), false,
                                    __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
      map = made;
    } else {
      Free(g, made, kTileMemoryMapAttributes);
      map = *slot;
    }
  }
  game::kernel::EnterCriticalSection(g, map);
  TileMemoryMap* tiles = At<TileMemoryMap>(map);
  uint32_t base = 0xFFFFFFFF;
  if (count <= tiles->free_tiles) {
    // The smallest free run that holds them (the first of equals).
    u32_be position = 0;
    uint32_t best_start = 0, best_length = 0xFFFFFFFF;
    for (uint32_t length = NextFreeTiles(map, &position); length != 0;
         length = NextFreeTiles(map, &position)) {
      if (length >= count && length < best_length) {
        best_start = position;
        best_length = length;
      }
      position = position + length;
    }
    if (best_length != 0xFFFFFFFF) {
      tiles->free_tiles = tiles->free_tiles - count;
      MarkTiles(map, best_start, best_start + count, true);
      base = best_start;
    }
  }
  game::kernel::LeaveCriticalSection(g, map);
  *base_out = base;
  return base != 0xFFFFFFFF;
}

void FreeTiles(Guest& g, uint32_t base, uint32_t count) {
  const uint32_t map = *At<u32_be>(kTileMemoryMap);
  game::kernel::EnterCriticalSection(g, map);
  TileMemoryMap* tiles = At<TileMemoryMap>(map);
  tiles->free_tiles = count + tiles->free_tiles;
  MarkTiles(map, base, base + count, false);
  game::kernel::LeaveCriticalSection(g, map);
}

uint32_t NextFreeTiles(uint32_t map, u32_be* position) {
  // Word addresses: the scans stop at the end marker (its pattern is never
  // all used nor all free).
  const uint32_t words = map + uint32_t(offsetof(TileMemoryMap, used));
  const uint32_t end = map + uint32_t(offsetof(TileMemoryMap, end_marker));
  auto word_at = [](uint32_t at) -> uint32_t { return *At<u32_be>(at); };
  const uint32_t from = *position;
  uint32_t at = words + ((from >> 3) & 0x1FFFFFFC);
  if (at == end) {
    return 0;
  }
  // The first free tile from the position.
  uint32_t word = word_at(at);
  uint32_t first = uint32_t(std::countl_zero((0xFFFFFFFFu >> (from & 31)) & ~word));
  if (first == 32) {
    do {
      at += 4;
      word = word_at(at);
    } while (word == 0xFFFFFFFF);
    if (at == end) {
      return 0;
    }
    first = uint32_t(std::countl_zero(~word));
  }
  // The first used tile after it.
  uint32_t stop_at = at;
  uint32_t last = uint32_t(std::countl_zero((0xFFFFFFFFu >> first) & word));
  if (last == 32) {
    stop_at = at + 4;
    while (word_at(stop_at) == 0) {
      stop_at += 4;
    }
    last = stop_at == end ? 0 : uint32_t(std::countl_zero(word_at(stop_at)));
  }
  const uint32_t start = (uint32_t(int32_t(at - words) >> 2) << 5) + first;
  const uint32_t stop = (uint32_t(int32_t(stop_at - words) >> 2) << 5) + last;
  *position = start;
  return stop - start;
}

void MarkTiles(uint32_t map, uint32_t start, uint32_t end, bool used) {
  const uint32_t words = map + uint32_t(offsetof(TileMemoryMap, used));
  uint32_t at = words + 4 * (start >> 5);
  const uint32_t last = words + 4 * (end >> 5);
  const uint32_t from_start = 0xFFFFFFFFu >> (start & 31);  // the bits from start on
  const uint32_t from_end = 0xFFFFFFFFu >> (end & 31);      // the bits from end on
  u32_be* word = At<u32_be>(at);
  if ((start >> 5) == (end >> 5)) {
    const uint32_t bits = from_start & ~from_end;
    *word = used ? (*word | bits) : (*word & ~bits);
    return;
  }
  *word = used ? (*word | from_start) : (*word & ~from_start);
  for (at += 4; at < last; at += 4) {
    *At<u32_be>(at) = used ? 0xFFFFFFFF : 0;
  }
  word = At<u32_be>(at);
  *word = used ? (*word | ~from_end) : (*word & from_end);
}

bool FindResource(uint32_t object, ResourceRecord& record) {
  std::lock_guard lock(g_records_lock);
  const auto it = g_records.find(object);
  if (it == g_records.end()) {
    return false;
  }
  record = it->second;
  return true;
}

uint32_t ResourceCount() {
  std::lock_guard lock(g_records_lock);
  return uint32_t(g_records.size());
}

// --- Compares ---

bool CompareOn() { return SBX_GET(device_compare); }

void TakeResourceCounts(uint64_t& compared, uint64_t& differing) {
  compared = g_resources_compared.exchange(0);
  differing = g_resources_differing.exchange(0);
}

void CompareTextureHeader(Guest& g, uint32_t header, const TextureDescription& d,
                          const TextureSizes& sizes, const uint8_t before[52]) {
  // TextureHeader::Set on a copy of the header as it was, its stack
  // arguments and answers in the frame.
  guest::StackFrame frame(g.ctx, 256);
  const uint32_t copy = frame.Local(128), base_out = frame.Local(184), mip_out = frame.Local(188);
  std::memcpy(At<uint8_t>(copy), before, sizeof(TextureHeader));
  *At<u32_be>(frame.Local(84)) = d.border;
  *At<u32_be>(frame.Local(92)) = d.exponent_bias;
  *At<u32_be>(frame.Local(100)) = d.pitch_bytes;
  *At<u32_be>(frame.Local(108)) = copy;
  *At<u32_be>(frame.Local(116)) = base_out;
  *At<u32_be>(frame.Local(124)) = mip_out;
  // The library's own, with --device_compare only. reach: unused with native_device
  g.Call(__imp__sub_822A2BF0, d.type, d.width, d.height, d.depth, d.levels, d.usage, d.format,
         d.packed_mips);
  std::string extra;
  CompareValue(extra, "base bytes", sizes.base_bytes, *At<u32_be>(base_out));
  CompareValue(extra, "mip bytes", sizes.mip_bytes, *At<u32_be>(mip_out));
  CompareWords("texture header", header, At<uint8_t>(header), At<uint8_t>(copy), 13, extra);
}

void CompareFilledTextureHeader(Guest& g, const TextureDescription& d,
                                const TextureHeaderPlacement& placement, uint32_t total,
                                const uint8_t* header_written) {
  // XGSetTextureHeaderEx into scratch answers.
  guest::StackFrame frame(g.ctx, 208);
  const uint32_t copy = frame.Local(144), base_out = frame.Local(196), mip_out = frame.Local(200);
  *At<u32_be>(frame.Local(84)) = d.exponent_bias;
  *At<u32_be>(frame.Local(92)) = placement.base_address;
  *At<u32_be>(frame.Local(100)) = placement.mip_address;
  *At<u32_be>(frame.Local(108)) = d.pitch_bytes;
  *At<u32_be>(frame.Local(116)) = d.type;
  *At<u32_be>(frame.Local(124)) = copy;
  *At<u32_be>(frame.Local(132)) = base_out;
  *At<u32_be>(frame.Local(140)) = mip_out;
  // The library's own, with --device_compare only.
  const uint32_t library_total =
      g.Call(__imp__sub_82354858, d.width, d.height, d.depth, d.levels, d.usage, d.format,  // reach: unused with native_device
             d.packed_mips, d.border);
  std::string extra;
  CompareValue(extra, "total bytes", total, library_total);
  if (placement.base_bytes_out != 0) {
    CompareValue(extra, "base bytes", *At<u32_be>(placement.base_bytes_out), *At<u32_be>(base_out));
  }
  if (placement.mip_bytes_out != 0) {
    CompareValue(extra, "mip bytes", *At<u32_be>(placement.mip_bytes_out), *At<u32_be>(mip_out));
  }
  CompareWords("texture header (made in place)", placement.header, header_written,
               At<uint8_t>(copy), 13, extra);
}

void CompareVertexBufferHeader(Guest& g, uint32_t header, uint32_t length, uint32_t usage,
                               uint32_t offset) {
  guest::StackFrame frame(g.ctx, 128);
  const uint32_t copy = frame.Local(80);
  // The library's own, with --device_compare only.
  // reach: unused with native_device
  g.Call(__imp__sub_823547C8, length, usage, 0u, offset, copy);
  CompareWords("vertex buffer header", header, At<uint8_t>(header), At<uint8_t>(copy), 8);
}

void CompareSurfaceHeader(Guest& g, uint32_t header, uint32_t width, uint32_t height,
                          uint32_t format, uint32_t multisample, uint32_t parameters,
                          const SurfaceSizes& sizes, const uint8_t before[48]) {
  guest::StackFrame frame(g.ctx, 144);
  const uint32_t copy = frame.Local(80), tiles_out = frame.Local(128),
                 hi_stencil_out = frame.Local(132);
  std::memcpy(At<uint8_t>(copy), before, sizeof(SurfaceHeader));
  // The library's own, with --device_compare only. reach: unused with native_device
  g.Call(__imp__sub_822A2EF8, width, height, format, multisample, parameters, copy, tiles_out,
         hi_stencil_out);
  std::string extra;
  CompareValue(extra, "tiles", sizes.tiles, *At<u32_be>(tiles_out));
  CompareValue(extra, "hi-stencil tiles", sizes.hi_stencil_tiles, *At<u32_be>(hi_stencil_out));
  CompareWords("surface header", header, At<uint8_t>(header), At<uint8_t>(copy), 12, extra);
}

void CompareTextureLevelDescription(Guest& g, uint32_t texture, uint32_t level,
                                    const SurfaceDescription& ours) {
  guest::StackFrame frame(g.ctx, 128);
  const uint32_t copy = frame.Local(80);
  // The library's own, with --device_compare only. reach: unused with native_device
  g.Call(__imp__sub_822A2548, texture, level, copy);
  CompareWords("texture level description", texture,
               reinterpret_cast<const uint8_t*>(&ours), At<uint8_t>(copy), 8);
}

void CompareSurfaceDescription(Guest& g, uint32_t surface, const SurfaceDescription& ours) {
  guest::StackFrame frame(g.ctx, 128);
  const uint32_t copy = frame.Local(80);
  // The library's own, with --device_compare only. reach: unused with native_device
  g.Call(__imp__sub_822A3538, surface, copy);
  CompareWords("surface description", surface, reinterpret_cast<const uint8_t*>(&ours),
               At<uint8_t>(copy), 8);
}

void CompareTextureLevelPlace(Guest& g, uint32_t texture, uint32_t face, uint32_t level,
                              const LevelPlace& ours) {
  // The library's answers in the frame: five by registers, three through
  // its stack arguments.
  guest::StackFrame frame(g.ctx, 176);
  const uint32_t answers = frame.Local(112);
  *At<u32_be>(frame.Local(84)) = answers + 20;
  *At<u32_be>(frame.Local(92)) = answers + 24;
  *At<u32_be>(frame.Local(100)) = answers + 28;
  // The library's own, with --device_compare only. reach: unused with native_device
  g.Call(__imp__sub_822A25D8, texture, face, level, answers, answers + 4, answers + 8,
         answers + 12, answers + 16);
  const u32_be words[8] = {ours.row_bytes,   ours.slice_bytes, ours.level_bytes,
                           ours.tail_offset, ours.width,       ours.height,
                           ours.depth,       ours.address};
  CompareWords("texture level place", texture, reinterpret_cast<const uint8_t*>(words),
               At<uint8_t>(answers), 8);
}

void CompareLocks(uint32_t object) {
  ResourceRecord record;
  if (!FindResource(object, record)) {
    return;
  }
  const uint32_t locks = (*At<u32_be>(object) & kLockCountMask) / kOneLock;
  std::string extra;
  CompareValue(extra, "locks", record.locks, locks);
  const uint32_t none = 0;
  CompareWords("lock count", object, reinterpret_cast<const uint8_t*>(&none),
               reinterpret_cast<const uint8_t*>(&none), 1, extra);
}

}  // namespace renderer::device
