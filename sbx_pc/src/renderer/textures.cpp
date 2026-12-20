#include "renderer/textures.h"
#include "renderer/frame_costs.h"

#include "renderer/buffers.h"
#include "renderer/gpu_memory.h"
#include "renderer/host_textures.h"
#include "renderer/replaced_textures.h"
#include "renderer/state.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <bit>
#include <cmath>
#include <cstring>
#include <map>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "renderer/gpu_defs.h"
#include "base/hash.h"
#include "base/log.h"
#include "base/settings.h"

#include <emmintrin.h>
#if defined(__SSSE3__)
#include <tmmintrin.h>
#include <format>
#endif

SBX_SETTING_DECLARE(bool, native_renderer_log_details);  // renderer/renderer.cpp
SBX_SETTING_DECLARE(bool, log_texture_library);  // hooks/texture_library.cpp
SBX_SETTING_BOOL(native_renderer_log_texture_writes, false, "Logging", "Renderer",
                 "Code writing texture memory.");

SBX_SETTING_DECLARE(bool, log_gpu_memory);
SBX_SETTING_BOOL(native_renderer_cache_texture_bindings, true, "Renderer", "Caching",
                 "Caches texture views and samplers by fetch constant.");

namespace renderer {

namespace {
// Races left (TextureCache_RaceLeft), counted on the main thread.
std::atomic<uint64_t> g_races_left{0};
}  // namespace


namespace {

// Per frame in flight: texture data on its way into images. A frame that
// needs more defers the rest to the next frames (placeholders meanwhile).
constexpr uint64_t kStagingSize = 64u << 20;

uint32_t Log2Ceil(uint32_t v) {
  return v <= 1 ? 0 : 32 - std::countl_zero(v - 1);
}
uint32_t NextPow2(uint32_t v) {
  return 1u << Log2Ceil(v);
}
uint32_t Align(uint32_t v, uint32_t a) {
  return (v + a - 1) / a * a;
}
uint32_t DivideUp(uint32_t v, uint32_t d) {
  return (v + d - 1) / d;
}

enum class Conversion { kNone, k4444To8888 };

// A guest format as stored (blocks) and the host format it's loaded as.
struct Format {
  gpu::Format format;
  uint32_t block_width, block_height, bytes_per_block;
  // Components the format has; the last is repeated into the missing ones
  // before the fetch constant's swizzle.
  uint32_t components;
  Conversion conversion = Conversion::kNone;
};

// The formats this game's textures use, and some neighbors. Packed formats
// store X in the lowest bits, as Vulkan's PACK formats named from A down to R do.
bool GetFormat(guest_gpu::TextureFormat guest, Format& out) {
  using F = guest_gpu::TextureFormat;
  switch (guest) {
    case F::k_8:
      out = {gpu::Format::kR8Unorm, 1, 1, 1, 1};
      return true;
    case F::k_8_8:
      out = {gpu::Format::kR8G8Unorm, 1, 1, 2, 2};
      return true;
    case F::k_8_8_8_8:
    case F::k_8_8_8_8_AS_16_16_16_16:
      out = {gpu::Format::kR8G8B8A8Unorm, 1, 1, 4, 4};
      return true;
    case F::k_2_10_10_10:
    case F::k_2_10_10_10_AS_16_16_16_16:
      out = {gpu::Format::kA2B10G10R10Unorm, 1, 1, 4, 4};
      return true;
    case F::k_4_4_4_4:
      out = {gpu::Format::kR8G8B8A8Unorm, 1, 1, 2, 4, Conversion::k4444To8888};
      return true;
    case F::k_DXT1:
    case F::k_DXT1_AS_16_16_16_16:
      out = {gpu::Format::kBC1, 4, 4, 8, 4};
      return true;
    case F::k_DXT2_3:
    case F::k_DXT2_3_AS_16_16_16_16:
      out = {gpu::Format::kBC2, 4, 4, 16, 4};
      return true;
    case F::k_DXT4_5:
    case F::k_DXT4_5_AS_16_16_16_16:
      out = {gpu::Format::kBC3, 4, 4, 16, 4};
      return true;
    case F::k_DXN:
      out = {gpu::Format::kBC5, 4, 4, 16, 2};
      return true;
    case F::k_16:
      out = {gpu::Format::kR16Unorm, 1, 1, 2, 1};
      return true;
    case F::k_16_16:
      out = {gpu::Format::kR16G16Unorm, 1, 1, 4, 2};
      return true;
    case F::k_16_16_16_16:
      out = {gpu::Format::kR16G16B16A16Unorm, 1, 1, 8, 4};
      return true;
    case F::k_16_FLOAT:
      out = {gpu::Format::kR16Float, 1, 1, 2, 1};
      return true;
    case F::k_16_16_FLOAT:
      out = {gpu::Format::kR16G16Float, 1, 1, 4, 2};
      return true;
    case F::k_16_16_16_16_FLOAT:
      out = {gpu::Format::kR16G16B16A16Float, 1, 1, 8, 4};
      return true;
    case F::k_32_FLOAT:
      out = {gpu::Format::kR32Float, 1, 1, 4, 1};
      return true;
    case F::k_32_32_FLOAT:
      out = {gpu::Format::kR32G32Float, 1, 1, 8, 2};
      return true;
    case F::k_32_32_32_32_FLOAT:
      out = {gpu::Format::kR32G32B32A32Float, 1, 1, 16, 4};
      return true;
    default:
      return false;  // depth (24_8), YUV, 10_11_11, 5_6_5 and others: not yet
  }
}

guest_gpu::TextureFetch ToFetch(const uint32_t words[6]) {
  guest_gpu::TextureFetch fetch;
  std::memcpy(&fetch, words, sizeof(fetch));
  return fetch;
}

// A 2D, stacked or cube texture's size and level addresses from the fetch
// constant, as the SDK's GetSubresourcesFromFetchConstant reads it.
struct Layout {
  uint32_t width, height, layers;
  uint32_t base_address, mip_address;  // physical; 0 when absent
  uint32_t min_level, max_level;
  uint32_t pitch_texels;               // the base level's row pitch
  uint32_t packed_level = UINT32_MAX;  // the first level in the mip tail
  bool tiled;
  bool cube;
};

bool GetLayout(const guest_gpu::TextureFetch& fetch, Layout& out) {
  switch (fetch.dimension) {
    case guest_gpu::DataDimension::k2DOrStacked:
      out.layers = fetch.stacked ? fetch.size_2d.stack_depth + 1 : 1;
      out.cube = false;
      break;
    case guest_gpu::DataDimension::kCube:
      out.layers = 6;
      out.cube = true;
      break;
    default:
      return false;  // 1D and 3D: not yet
  }
  out.width = fetch.size_2d.width + 1;
  out.height = fetch.size_2d.height + 1;
  out.tiled = fetch.tiled;
  out.pitch_texels = fetch.pitch << 5;
  uint32_t size_max_level = 31 - std::countl_zero(std::max(out.width, out.height));
  uint32_t base_page = fetch.base_address & 0x1FFFF;
  uint32_t mip_page = fetch.mip_address & 0x1FFFF;
  uint32_t min_level = 0, max_level = 0;
  if (mip_page) {
    min_level = std::min(uint32_t(fetch.mip_min_level), size_max_level);
    max_level = std::max(std::min(uint32_t(fetch.mip_max_level), size_max_level), min_level);
  }
  if (max_level) {
    if (!base_page) {
      min_level = std::max(min_level, 1u);
    }
    if (min_level) {
      base_page = 0;
    }
  } else {
    mip_page = 0;
  }
  if (!base_page && !mip_page) {
    return false;
  }
  out.base_address = base_page << 12;
  out.mip_address = mip_page << 12;
  out.min_level = min_level;
  out.max_level = max_level;
  if (fetch.packed_mips) {
    uint32_t log2_size = Log2Ceil(std::min(out.width, out.height));
    out.packed_level = log2_size > 4 ? log2_size - 4 : 0;
  }
  return true;
}

// Where a level packed into the mip tail sits in the tail's 32x32 tile, in
// blocks (the SDK's GetPackedMipOffset, for 2D): the tail of a wide texture
// is laid out downwards then rightwards, of a tall or square one the other
// way round.
void PackedMipOffset(const Layout& layout, const Format& format, uint32_t level, uint32_t& x,
                     uint32_t& y) {
  uint32_t log2_width = Log2Ceil(layout.width), log2_height = Log2Ceil(layout.height);
  uint32_t log2_size = std::min(log2_width, log2_height);
  uint32_t packed_base = log2_size > 4 ? log2_size - 4 : 0;
  uint32_t packed = level - packed_base;
  bool wide = log2_width > log2_height;
  x = y = 0;
  if (packed < 3) {
    (wide ? y : x) = 16 >> packed;
  } else {
    uint32_t offset = (1u << ((wide ? log2_width : log2_height) - packed_base)) >> (packed - 2);
    (wide ? x : y) = offset;
  }
  x /= format.block_width;
  y /= format.block_height;
}

// The 360's tiled layout of 2D textures: offset in bytes of block (x, y),
// pitch in blocks (the SDK's GetTiledOffset2D).
uint32_t TiledOffset2D(uint32_t x, uint32_t y, uint32_t pitch, uint32_t bytes_per_block_log2) {
  pitch = Align(pitch, 32);
  uint32_t macro = ((x >> 5) + (y >> 5) * (pitch >> 5)) << (bytes_per_block_log2 + 7);
  uint32_t micro = ((x & 7) + ((y & 0xE) << 2)) << bytes_per_block_log2;
  uint32_t offset = macro + ((micro & ~0xFu) << 1) + (micro & 0xF) + ((y & 1) << 4);
  return ((offset & ~0x1FFu) << 3) + ((y & 16) << 7) + ((offset & 0x1C0) << 2) +
         (((((y & 8) >> 2) + (x >> 3)) & 3) << 6) + (offset & 0x3F);
}

// Where a level's data is stored. The base has the fetch constant's pitch;
// mips are padded as levels of a power-of-two texture; every level's rows
// and row count are padded to 32 blocks, array layers to 4 KB. Mips follow
// each other from the mip address, and the levels from the packed level on
// share the packed level's storage, each at its offset in the tail.
struct Placement {
  uint32_t address;
  uint32_t pitch_blocks, row_pitch_bytes, layer_stride;
  uint32_t x, y;  // offset in blocks
};

Placement Place(const Layout& layout, const Format& format, uint32_t level) {
  Placement p{};
  auto strides = [&](uint32_t stored, bool base) {
    uint32_t pitch_texels =
        base ? layout.pitch_texels : std::max(NextPow2(layout.width) >> stored, 1u);
    uint32_t rows_texels = base ? layout.height : std::max(NextPow2(layout.height) >> stored, 1u);
    p.pitch_blocks = Align(DivideUp(pitch_texels, format.block_width), 32);
    p.row_pitch_bytes = p.pitch_blocks * format.bytes_per_block;
    if (!layout.tiled && !base) {
      p.row_pitch_bytes = Align(p.row_pitch_bytes, 256);
    }
    uint32_t rows = Align(DivideUp(rows_texels, format.block_height), 32);
    p.layer_stride = Align(p.row_pitch_bytes * rows, 4096);
  };
  uint32_t stored = std::min(level, layout.packed_level);
  if (level == 0) {
    p.address = layout.base_address;
    strides(0, true);
  } else {
    p.address = layout.mip_address;
    for (uint32_t s = 1; s < stored; s++) {
      strides(s, false);
      p.address += p.layer_stride * layout.layers;
    }
    strides(stored, false);
  }
  if (level >= layout.packed_level) {
    PackedMipOffset(layout, format, level, p.x, p.y);
  }
  return p;
}

// Where a level's data ends (physical): a tiled level fills whole 32x32
// block tiles, so its last layer's storage; an untiled one ends with its
// last row's data, as the padding after it can hold other data (an untiled
// 300x150 texture's padding rows change every tick).
uint32_t LevelEnd(const Layout& layout, const Format& format, uint32_t level) {
  Placement p = Place(layout, format, level);
  uint32_t last_layer = p.address + (layout.layers - 1) * p.layer_stride;
  if (layout.tiled) {
    return last_layer + p.layer_stride;
  }
  uint32_t width_blocks = DivideUp(std::max(layout.width >> level, 1u), format.block_width);
  uint32_t height_blocks = DivideUp(std::max(layout.height >> level, 1u), format.block_height);
  return last_layer + (p.y + height_blocks - 1) * p.row_pitch_bytes +
         (p.x + width_blocks) * format.bytes_per_block;
}

void SwapEndian(uint8_t* data, size_t size, guest_gpu::Endian endian) {
  size_t i = 0;
#if defined(__SSSE3__)
  // 16 bytes a shuffle; the scalar loops below finish the tail.
  __m128i shuffle;
  switch (endian) {
    case guest_gpu::Endian::k8in16:
      shuffle = _mm_setr_epi8(1, 0, 3, 2, 5, 4, 7, 6, 9, 8, 11, 10, 13, 12, 15, 14);
      break;
    case guest_gpu::Endian::k8in32:
      shuffle = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
      break;
    case guest_gpu::Endian::k16in32:
      shuffle = _mm_setr_epi8(2, 3, 0, 1, 6, 7, 4, 5, 10, 11, 8, 9, 14, 15, 12, 13);
      break;
    default:
      return;
  }
  for (; i + 16 <= size; i += 16) {
    __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data + i));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(data + i), _mm_shuffle_epi8(v, shuffle));
  }
#endif
  switch (endian) {
    case guest_gpu::Endian::k8in16:
      for (; i + 2 <= size; i += 2) {
        std::swap(data[i], data[i + 1]);
      }
      break;
    case guest_gpu::Endian::k8in32:
      for (; i + 4 <= size; i += 4) {
        std::swap(data[i], data[i + 3]);
        std::swap(data[i + 1], data[i + 2]);
      }
      break;
    case guest_gpu::Endian::k16in32:
      for (; i + 4 <= size; i += 4) {
        std::swap(data[i], data[i + 2]);
        std::swap(data[i + 1], data[i + 3]);
      }
      break;
    default:
      break;
  }
}

// A row of a tiled level, gathered: blocks [x, x + count) of row y. The
// tiled layout keeps runs of 16 bytes contiguous (8 for 1-byte blocks: the
// micro tile's 8 columns), aligned in x, so whole runs are copied at once
// rather than block by block.
void GatherTiledRow(uint8_t* out, const uint8_t* base, uint32_t layer_address, uint32_t x,
                    uint32_t y, uint32_t count, uint32_t pitch_blocks,
                    uint32_t bytes_per_block_log2) {
  uint32_t run_blocks_log2 = bytes_per_block_log2 ? 4 - std::min(bytes_per_block_log2, 4u) : 3;
  uint32_t run_blocks = 1u << run_blocks_log2;
  uint32_t end = x + count;
  while (x < end) {
    uint32_t address =
        layer_address + TiledOffset2D(x, y, pitch_blocks, bytes_per_block_log2);
    uint32_t n = std::min(run_blocks - (x & (run_blocks - 1)), end - x);
    uint32_t bytes = n << bytes_per_block_log2;
    if (address + bytes <= kPhysicalMemorySize) {
      const uint8_t* in = PhysicalHostAddress(const_cast<uint8_t*>(base), address);
      if (bytes == 16) {
        std::memcpy(out, in, 16);
      } else if (bytes == 8) {
        std::memcpy(out, in, 8);
      } else {
        std::memcpy(out, in, bytes);
      }
    }
    out += bytes;
    x += n;
  }
}

// The bytes a block takes once loaded (4444 is widened to 8888).
uint32_t OutBytesPerBlock(const Format& f) {
  return f.conversion == Conversion::k4444To8888 ? 4 : f.bytes_per_block;
}

// One level of one layer of a texture from guest memory, untiled,
// byte-swapped and converted into the host format's blocks, rows packed:
// width_blocks x height_blocks x OutBytesPerBlock bytes at `out`.
void ReadSubresource(const uint8_t* base, const Layout& l, const Format& f,
                     guest_gpu::Endian endian, uint32_t level, uint32_t layer, uint8_t* out) {
  uint32_t out_bytes_per_block = OutBytesPerBlock(f);
  uint32_t bytes_per_block_log2 = std::countr_zero(f.bytes_per_block);
  Placement p = Place(l, f, level);
  uint32_t width_blocks = DivideUp(std::max(l.width >> level, 1u), f.block_width);
  uint32_t height_blocks = DivideUp(std::max(l.height >> level, 1u), f.block_height);
  uint32_t row_bytes = width_blocks * f.bytes_per_block;
  thread_local std::vector<uint8_t> row;  // kept, as uploads read many rows
  row.resize(row_bytes);
  uint32_t layer_address = p.address + layer * p.layer_stride;
  for (uint32_t y = 0; y < height_blocks; y++) {
    if (l.tiled) {
      GatherTiledRow(row.data(), base, layer_address, p.x, y + p.y, width_blocks, p.pitch_blocks,
                     bytes_per_block_log2);
    } else {
      uint32_t address = layer_address + (y + p.y) * p.row_pitch_bytes + p.x * f.bytes_per_block;
      if (address + row_bytes <= kPhysicalMemorySize) {
        std::memcpy(row.data(), PhysicalHostAddress(const_cast<uint8_t*>(base), address),
                    row_bytes);
      }
    }
    SwapEndian(row.data(), row_bytes, endian);
    uint8_t* out_row = out + size_t(y) * width_blocks * out_bytes_per_block;
    if (f.conversion == Conversion::k4444To8888) {
      for (uint32_t x = 0; x < width_blocks; x++) {
        uint16_t v;
        std::memcpy(&v, row.data() + 2 * x, 2);
        for (uint32_t c = 0; c < 4; c++) {
          out_row[4 * x + c] = uint8_t(((v >> (4 * c)) & 0xF) * 17);
        }
      }
    } else {
      std::memcpy(out_row, row.data(), row_bytes);
    }
  }
}

// What identifies a texture's data in the fetch constant: pitch and tiling;
// format, endianness, stacking and base address; size; mip levels;
// dimension, packing and mip address. Not the swizzle, signs or sampling.
using TextureKey = std::array<uint32_t, 6>;
TextureKey KeyOf(const uint32_t fetch[6]) {
  return {fetch[0] & 0xFFC00000u, fetch[1] & 0xFFFFF4FFu, fetch[2], 0, fetch[4] & 0x3FCu,
          fetch[5] & 0xFFFFFE00u};
}

// GetView's and GetSampler's answers keyed by the fetch constant's 6 words
// plus the view type or packed filter overrides. An entry holds while its
// generation is current; nearly every call repeats an earlier one.
//
// The key is two 16-byte halves built in registers: assembled on the stack
// and reloaded with 16-byte loads, store forwarding failed and that cost
// most of the lookup.
class BindingTable {
 public:
  struct Key {
    __m128i low, high;  // words 0-3; words 4-5, the extra word and 0

    Key(const uint32_t words[6], uint32_t extra)
        : low(_mm_loadu_si128(reinterpret_cast<const __m128i*>(words))),
          high(_mm_unpacklo_epi64(
              _mm_loadl_epi64(reinterpret_cast<const __m128i*>(words + 4)),
              _mm_cvtsi32_si128(int(extra)))) {}
    Key() : low(_mm_setzero_si128()), high(_mm_setzero_si128()) {}
    bool operator==(const Key& other) const {
      __m128i differ = _mm_or_si128(_mm_xor_si128(low, other.low), _mm_xor_si128(high, other.high));
      return _mm_movemask_epi8(_mm_cmpeq_epi8(differ, _mm_setzero_si128())) == 0xFFFF;
    }
  };
  struct Entry {
    Key key;
    bool used;
    uint64_t value;       // the handle
    uint64_t generation;  // UINT64_MAX: not to be kept
  };

  // The key's entry, added unfilled (generation UINT64_MAX) if new. Valid
  // until the next call.
  Entry& Find(const Key& key) {
    if (used_ * 2 >= entries_.size()) {
      Grow();
    }
    size_t mask = entries_.size() - 1;
    for (size_t i = HashOf(key) & mask;; i = (i + 1) & mask) {
      Entry& e = entries_[i];
      if (!e.used) {
        e = {key, true, 0, UINT64_MAX};
        used_++;
        return e;
      }
      if (e.key == key) {
        return e;
      }
    }
  }

 private:
  static size_t HashOf(const Key& key) {
    uint64_t words[4] = {uint64_t(_mm_cvtsi128_si64(key.low)),
                         uint64_t(_mm_cvtsi128_si64(_mm_unpackhi_epi64(key.low, key.low))),
                         uint64_t(_mm_cvtsi128_si64(key.high)),
                         uint64_t(_mm_cvtsi128_si64(_mm_unpackhi_epi64(key.high, key.high)))};
    uint64_t h = 0;
    for (uint64_t word : words) {
      h = (h ^ word) * 0x9E3779B97F4A7C15ull;
    }
    // Multiplying carries bits only upward and the address is in a word's
    // high half, so mix down (MurmurHash3's finalizer) or the index barely
    // depends on it (6-10 probes a lookup, not ~1).
    h ^= h >> 33;
    h *= 0xFF51AFD7ED558CCDull;
    h ^= h >> 33;
    h *= 0xC4CEB9FE1A85EC53ull;
    h ^= h >> 33;
    return size_t(h);
  }
  void Grow() {
    std::vector<Entry> old = std::move(entries_);
    entries_.assign(std::max<size_t>(old.size() * 2, 4096), Entry{});
    size_t mask = entries_.size() - 1;
    for (const Entry& e : old) {
      if (!e.used) {
        continue;
      }
      size_t i = HashOf(e.key) & mask;
      while (entries_[i].used) {
        i = (i + 1) & mask;
      }
      entries_[i] = e;
    }
  }
  std::vector<Entry> entries_;
  size_t used_ = 0;
};

}  // namespace

struct TextureCache::State {
  uint64_t mismatched_total = 0;
  gpu::Device* device = nullptr;

  struct Frame {
    gpu::Buffer* staging = nullptr;
    uint8_t* staging_mapped = nullptr;
    gpu::CommandList* uploads = nullptr;
  };
  std::vector<Frame> frames;
  uint32_t frame = 0;
  uint64_t frame_number = 0;
  uint64_t staging_used = 0;
  bool recording = false;

  struct Texture {
    TextureKey key{};
    uint32_t fetch_words[6] = {};  // a resolve destination's (ResolveSeeds)
    Layout layout{};
    Format format{};
    guest_gpu::Endian endian = guest_gpu::Endian::kNone;
    gpu::Texture* image = nullptr;
    uint64_t memory_size = 0;
    // With --log_gpu_memory: the second (State::now_s) it was last looked up
    // (with --native_renderer_cache_texture_bindings=false, last drawn).
    uint32_t last_drawn_s = 0;
    uint32_t levels = 0;
    bool loaded = false;
    // The library's memcpy wrote its memory since it was loaded: reload.
    bool changed = false;
    // With verify_every_frame_: its memory's hash when loaded or last
    // checked, and when that was.
    uint64_t hash = 0;
    uint64_t verified_frame = 0;
    uint64_t loaded_frame = 0;
    // The guest memory it's read from: base and mips (address, size).
    std::array<std::pair<uint32_t, uint32_t>, 2> ranges{};
    // A texture library redraw used in place of the guest's: the image is
    // made from it, and the guest memory only tells when the game texture is
    // gone. An 8888 game texture is stored B, G, R and its swizzle corrects
    // that, so for the redraw's R, G, B the swizzle's first and third swap.
    std::shared_ptr<const replaced::Entry> replacement;
    std::shared_ptr<const replaced::Image> replacement_image;
    bool swap_red_blue = false;
    std::unordered_map<uint32_t, gpu::TextureView*> views;  // by swizzle
    // A resolve destination: drawn into, never loaded.
    bool resolved = false;
    uint32_t guest_format = 0;
    uint32_t host_width = 0, host_height = 0;  // the image's (scaled)
    Scale2 scale;
    bool wide = false;  // SetResolvedWide
    gpu::TextureView* attachment_view = nullptr;
    // A resolve destination's last resolve (GetResolveDestination).
    std::chrono::steady_clock::time_point last_resolved{};
  };
  std::map<TextureKey, Texture> textures;
  // Loaded textures' ranges by start address (longest_range bounds the
  // overlap search), and memcpy's writes taken this frame.
  std::multimap<uint32_t, std::pair<uint32_t, Texture*>> by_address;
  uint32_t longest_range = 0;
  std::vector<std::pair<uint32_t, uint32_t>> new_writes;
  void MarkWritten();
  // Resolve destinations by base address (page) and the scale they're
  // drawn at (ResolveKey): one image per scale, for an address resolved
  // into from targets of different scales (the menus' frame and the race's
  // 3D view share one); draws sample the one written last (`current`).
  std::unordered_map<uint64_t, Texture> resolved;
  std::unordered_map<uint32_t, Texture*> current;
  // When MarkWritten last took the writes (a write it takes is newer).
  std::chrono::steady_clock::time_point writes_taken{};
  static uint64_t ResolveKey(uint32_t page, Scale2 scale) {
    const uint64_t mixed = uint64_t(std::bit_cast<uint32_t>(scale.x)) * 0x9E3779B97F4A7C15ull ^
                           std::bit_cast<uint32_t>(scale.y);
    return mixed << 17 | page;  // the page is 17 bits
  }
  std::unordered_map<uint64_t, gpu::Sampler*> samplers;
  BindingTable view_answers, sampler_answers;
  // Each fetch constant's last answer, copied with its generation so an
  // answer not kept never matches.
  static std::array<BindingTable::Entry, 32> Unfilled() {
    std::array<BindingTable::Entry, 32> entries{};
    for (BindingTable::Entry& e : entries) {
      e.generation = UINT64_MAX;
    }
    return entries;
  }
  std::array<BindingTable::Entry, 32> last_views = Unfilled(), last_samplers = Unfilled();
  Stats stats;

  // --native_renderer_log_texture_writes: who wrote textures' memory.
  struct WriteStats {
    uint64_t first = 0, first_bytes = 0, covered = 0, partly = 0, uncovered = 0,
             uncovered_bytes = 0;
    std::map<uint32_t, uint64_t> first_callers;
    // Textures changed without a recorded write (found by verify_every_frame_):
    // address: changes, and a description.
    std::map<uint32_t, std::pair<uint64_t, std::string>> unrecorded_by;
  } writes;
  // Textures changed without a recorded write: their memory when last
  // checked, to log which bytes changed.
  std::unordered_map<uint32_t, std::vector<uint8_t>> write_snapshots;

  // Textures freed after a race: destroyed once the frames that may still
  // use them are done (RetireLoaded, DestroyRetired).
  struct Retired {
    uint64_t frame_number;
    gpu_memory::Kind kind;
    gpu::Texture* image;
    uint64_t memory_size;
    std::vector<gpu::TextureView*> views;
  };
  std::vector<Retired> retired;
  void Retire(const Texture& t);
  void RetireOverwritten(const Texture& t);
  void RetireResolveDestination(uint64_t key);
  void RetireMovedResolveDestinations(const Texture& t);
  static std::pair<uint32_t, uint32_t> ResolveRange(const Texture& t);
  void RetireLoaded();
  // Drops a loaded texture so it's made again with or without its redraw.
  void Forget(Texture& t);
  uint64_t replacement_generation = 0;
  uint64_t host_generation = 0;  // host_textures::Generation()
  void DestroyRetired();
  uint64_t views_destroyed = 0;  // DestroyRetired's destroys (TextureCache::views_destroyed)

  // --log_gpu_memory: seconds since start, and what new textures
  // overlapped, logged every 5 s.
  bool log_memory = false;
  std::chrono::steady_clock::time_point start_time = std::chrono::steady_clock::now();
  uint32_t now_s = 0, logged_s = 0;
  struct Overlaps {
    uint64_t created = 0, overlapping = 0, old = 0, old_changed = 0, old_bytes = 0;
    uint64_t freed = 0, freed_bytes = 0;
  } overlaps;
  void NoteOverlaps(const Texture& t);
  void LogAges();
  uint32_t write_lines = 200;
  std::chrono::steady_clock::time_point writes_logged = std::chrono::steady_clock::now();
  void LogFirstLoad(const Texture& t);
  void LogUnrecordedChange(uint8_t* base, const Texture& t);
  void LogWriteSummary();

  bool CreateTexture(Texture& texture);
  uint64_t Hash(uint8_t* base, const Texture& texture) const;
  gpu::TextureView* GetSwizzledView(Texture& texture, uint32_t swizzle, gpu::ViewType natural);
  bool Upload(uint8_t* base, Texture& texture);
  bool UploadReplacement(Texture& texture);
  gpu::CommandList* Uploads();
};

std::string WriteCallers(const std::map<uint32_t, uint64_t>& callers) {
  std::string text;
  for (auto& [caller, count] : callers) {
    text += std::format(" {:08X}={}", caller, count);
  }
  return text.empty() ? " none" : text;
}

// A texture loaded for the first time: what the library's memcpy wrote
// into its memory.
void TextureCache::State::LogFirstLoad(const Texture& t) {
  uint64_t size = 0, bytes = 0;
  uint32_t first_caller = 0;
  for (const auto& [address, range_size] : t.ranges) {
    if (!range_size) {
      continue;
    }
    Buffers_Coverage c = Buffers_CoverageOf(address, range_size);
    size += range_size;
    bytes += c.bytes;
    if (c.bytes && !first_caller) {
      first_caller = c.first_caller;
    }
  }
  uint32_t address = t.layout.base_address ? t.layout.base_address : t.layout.mip_address;
  WriteStats& w = writes;
  w.first++;
  w.first_bytes += size;
  if (bytes >= size) {
    w.covered++;
  } else if (bytes) {
    w.partly++;
  } else {
    w.uncovered++;
    w.uncovered_bytes += size;
  }
  if (bytes) {
    w.first_callers[first_caller]++;
  }
  if (bytes < size && write_lines) {
    write_lines--;
    SBX_LOG_INFO("renderer: texture writes: {:08X} ({}x{}, {} bytes) first loaded with "
                 "{} bytes written by memcpy{}",
                 address, t.layout.width, t.layout.height, size, bytes,
                 bytes ? std::format(" (first from {:08X})", first_caller) : std::string());
  }
}

// A texture whose memory changed with no write recorded: which bytes of its
// first range changed since the last such change.
void TextureCache::State::LogUnrecordedChange(uint8_t* base, const Texture& t) {
  uint32_t address = t.layout.base_address ? t.layout.base_address : t.layout.mip_address;
  auto& [count, text] = writes.unrecorded_by[address];
  if (!count++) {
    text = std::format("{}x{} format {} levels {}-{}", t.layout.width, t.layout.height,
                       gpu::FormatName(t.format.format), t.layout.min_level, t.layout.max_level);
  }
  auto [start, range_size] = t.ranges[0].second ? t.ranges[0] : t.ranges[1];
  const uint8_t* now = PhysicalHostAddress(base, start);
  std::vector<uint8_t>& was = write_snapshots[address];
  if (was.size() == range_size && write_lines) {
    uint32_t first = UINT32_MAX, last = 0, changed = 0;
    for (uint32_t i = 0; i < range_size; i++) {
      if (now[i] != was[i]) {
        first = std::min(first, i);
        last = i;
        changed++;
      }
    }
    write_lines--;
    SBX_LOG_INFO("renderer: texture writes: {:08X}: {} bytes changed, offsets {}-{}",
                 address, changed, first, last);
  }
  was.assign(now, now + range_size);
}

void TextureCache::State::LogWriteSummary() {
  auto now = std::chrono::steady_clock::now();
  if (now - writes_logged < std::chrono::seconds(5)) {
    return;
  }
  writes_logged = now;
  WriteStats& w = writes;
  SBX_LOG_INFO("renderer: texture writes: {} first loads ({:.1f} MB): {} written wholly by "
               "memcpy, {} partly, {} not at all ({:.1f} MB); by first writer:{}",
               w.first, w.first_bytes / 1048576.0, w.covered, w.partly, w.uncovered,
               w.uncovered_bytes / 1048576.0, WriteCallers(w.first_callers));
  for (auto& [address, entry] : w.unrecorded_by) {
    SBX_LOG_INFO("renderer: texture writes: {:08X} ({}) changed {} times without a "
                 "recorded write",
                 address, entry.second, entry.first);
  }
  w = WriteStats{};
}

bool TextureCache::State::CreateTexture(Texture& t) {
  const Layout& l = t.layout;
  const replaced::Image* full = t.replacement_image.get();
  t.levels = t.resolved ? 1 : full ? full->levels : l.max_level + 1;
  gpu::TextureDesc desc;
  desc.cube_compatible = l.cube;
  desc.format = full ? full->format : t.format.format;
  desc.extent = t.resolved ? gpu::Extent3D{t.host_width, t.host_height, 1}
                : full     ? gpu::Extent3D{full->width, full->height, 1}
                           : gpu::Extent3D{l.width, l.height, 1};
  desc.mips = t.levels;
  desc.layers = l.layers;
  desc.usage = t.resolved
                   ? gpu::kTextureSampled | gpu::kTextureColorTarget | gpu::kTextureCopySource |
                         gpu::kTextureCopyDest  // the glow history put back (passes*.cpp)
                   : gpu::kTextureSampled | gpu::kTextureCopyDest;
  t.image = device->CreateTexture(desc);
  g_frame_costs.texture_creates++;
  if (!t.image) {
    SBX_LOG_ERROR("renderer: texture {}x{} format {}: can't be made", l.width, l.height,
                  gpu::FormatName(t.format.format));
    return false;
  }
  t.memory_size = t.image->allocated();
  gpu_memory::Allocated(t.resolved ? gpu_memory::Kind::kResolved : gpu_memory::Kind::kTexture,
                        t.memory_size);

  if (t.resolved) {
    gpu::TextureViewDesc view;
    view.type = gpu::ViewType::k2D;
    view.format = t.format.format;
    view.mips = 1;
    view.layers = 1;
    t.attachment_view = device->CreateView(t.image, view);
    if (!t.attachment_view) {
      return false;
    }
    gpu_memory::Created(gpu_memory::Object::kImageView);
    stats.textures++;
    return true;
  }

  // The memory read: the base level, and the mips up to the furthest one's end.
  const Layout& layout = t.layout;
  if (layout.base_address) {
    t.ranges[0] = {layout.base_address, LevelEnd(layout, t.format, 0) - layout.base_address};
  }
  if (layout.mip_address && layout.max_level) {
    uint32_t end = layout.mip_address;
    for (uint32_t level = 1; level <= layout.max_level; level++) {
      end = std::max(end, LevelEnd(layout, t.format, level));
    }
    t.ranges[1] = {layout.mip_address, end - layout.mip_address};
  }
  for (auto& [address, size] : t.ranges) {
    if (address >= kPhysicalMemorySize) {
      size = 0;
    } else {
      size = std::min(size, kPhysicalMemorySize - address);
    }
  }
  if (full) {
    // The ranges above are the game texture's; from here the full-size
    // texture's format.
    t.format = {full->format, full->block_width, full->block_height, full->bytes_per_block, 4};
  }
  stats.textures++;
  return true;
}

uint64_t TextureCache::State::Hash(uint8_t* base, const Texture& t) const {
  ScopedCost cost(g_frame_costs.hash_ns);
  uint64_t hash = 0;
  for (const auto& [address, size] : t.ranges) {
    if (size) {
      hash = base::Hash64(PhysicalHostAddress(base, address), size, hash);
    }
  }
  return hash;
}

gpu::CommandList* TextureCache::State::Uploads() {
  Frame& f = frames[frame];
  if (!recording) {
    f.uploads->Begin();
    recording = true;
  }
  return f.uploads;
}

bool TextureCache::State::Upload(uint8_t* base, Texture& t) {
  if (t.replacement_image) {
    return UploadReplacement(t);
  }
  const Layout& l = t.layout;
  const Format& f = t.format;
  uint32_t out_bytes_per_block = OutBytesPerBlock(f);
  uint32_t first_level = l.base_address ? 0 : 1;

  // The whole texture must fit in staging at once.
  uint64_t needed = 0;
  for (uint32_t level = first_level; level <= l.max_level; level++) {
    uint32_t w = DivideUp(std::max(l.width >> level, 1u), f.block_width);
    uint32_t h = DivideUp(std::max(l.height >> level, 1u), f.block_height);
    needed += Align(w * h * out_bytes_per_block, 16) * uint64_t(l.layers);
  }
  if (staging_used + needed > kStagingSize) {
    stats.deferred++;
    return false;
  }
  ScopedCost cost(g_frame_costs.texture_ns);
  g_frame_costs.textures++;
  g_frame_costs.texture_bytes += needed;

  Frame& frame_data = frames[frame];
  std::vector<gpu::BufferTextureCopy> copies;
  for (uint32_t level = first_level; level <= l.max_level; level++) {
    uint32_t level_width = std::max(l.width >> level, 1u);
    uint32_t level_height = std::max(l.height >> level, 1u);
    uint32_t width_blocks = DivideUp(level_width, f.block_width);
    uint32_t height_blocks = DivideUp(level_height, f.block_height);
    for (uint32_t layer = 0; layer < l.layers; layer++) {
      ReadSubresource(base, l, f, t.endian, level, layer, frame_data.staging_mapped + staging_used);
      gpu::BufferTextureCopy copy;
      copy.buffer_offset = staging_used;
      copy.buffer_row_pixels = width_blocks * f.block_width;
      copy.buffer_image_rows = height_blocks * f.block_height;
      copy.subresource = {gpu::kAspectColor, level, layer, 1};
      copy.extent = {level_width, level_height, 1};
      copies.push_back(copy);
      staging_used += Align(width_blocks * height_blocks * out_bytes_per_block, 16);
    }
  }

  gpu::CommandList* commands = Uploads();
  gpu::TextureBarrier barrier;
  barrier.texture = t.image;
  barrier.src_access = gpu::kAccessNone;
  barrier.dst_access = gpu::kAccessTransferWrite;
  barrier.old_layout = t.loaded ? gpu::Layout::kShaderRead : gpu::Layout::kUndefined;
  barrier.new_layout = gpu::Layout::kCopyDest;
  barrier.mips = t.levels;
  barrier.layers = l.layers;
  commands->Barrier(t.loaded ? gpu::kSyncVertexShader | gpu::kSyncPixelShader : gpu::kSyncTop,
                    gpu::kSyncTransfer, {&barrier, 1});
  commands->CopyBufferToTexture(frame_data.staging, t.image, gpu::Layout::kCopyDest, copies);
  barrier.src_access = gpu::kAccessTransferWrite;
  barrier.dst_access = gpu::kAccessShaderRead;
  barrier.old_layout = gpu::Layout::kCopyDest;
  barrier.new_layout = gpu::Layout::kShaderRead;
  commands->Barrier(gpu::kSyncTransfer, gpu::kSyncVertexShader | gpu::kSyncPixelShader,
                    {&barrier, 1});
  stats.loaded_bytes += needed;
  (t.loaded ? stats.reloaded : stats.loaded)++;
  t.loaded = true;
  return true;
}

// A redraw into its image, all its levels at once.
bool TextureCache::State::UploadReplacement(Texture& t) {
  const replaced::Image& full = *t.replacement_image;
  uint64_t needed = 0;
  for (size_t size : full.level_sizes) {
    needed += Align(uint32_t(size), 16);
  }
  if (staging_used + needed > kStagingSize) {
    stats.deferred++;
    return false;
  }
  ScopedCost cost(g_frame_costs.texture_ns);
  g_frame_costs.textures++;
  g_frame_costs.texture_bytes += needed;
  Frame& frame_data = frames[frame];
  std::vector<gpu::BufferTextureCopy> copies;
  for (uint32_t level = 0; level < full.levels; level++) {
    std::memcpy(frame_data.staging_mapped + staging_used,
                full.data.data() + full.level_offsets[level], full.level_sizes[level]);
    gpu::BufferTextureCopy copy;
    copy.buffer_offset = staging_used;
    copy.subresource = {gpu::kAspectColor, level, 0, 1};
    copy.extent = {std::max(full.width >> level, 1u), std::max(full.height >> level, 1u), 1};
    copies.push_back(copy);
    staging_used += Align(uint32_t(full.level_sizes[level]), 16);
  }
  gpu::CommandList* commands = Uploads();
  gpu::TextureBarrier barrier;
  barrier.texture = t.image;
  barrier.src_access = gpu::kAccessNone;
  barrier.dst_access = gpu::kAccessTransferWrite;
  barrier.old_layout = gpu::Layout::kUndefined;
  barrier.new_layout = gpu::Layout::kCopyDest;
  barrier.mips = t.levels;
  barrier.layers = 1;
  commands->Barrier(gpu::kSyncTop, gpu::kSyncTransfer, {&barrier, 1});
  commands->CopyBufferToTexture(frame_data.staging, t.image, gpu::Layout::kCopyDest, copies);
  barrier.src_access = gpu::kAccessTransferWrite;
  barrier.dst_access = gpu::kAccessShaderRead;
  barrier.old_layout = gpu::Layout::kCopyDest;
  barrier.new_layout = gpu::Layout::kShaderRead;
  commands->Barrier(gpu::kSyncTransfer, gpu::kSyncVertexShader | gpu::kSyncPixelShader,
                    {&barrier, 1});
  stats.loaded_bytes += needed;
  stats.loaded++;
  t.loaded = true;
  return true;
}

void TextureCache::State::Forget(Texture& t) {
  Retire(t);
  for (const auto& [address, size] : t.ranges) {
    if (!size) {
      continue;
    }
    auto [first, last] = by_address.equal_range(address);
    for (auto it = first; it != last;) {
      it = it->second.second == &t ? by_address.erase(it) : std::next(it);
    }
  }
  write_snapshots.erase(t.layout.base_address ? t.layout.base_address : t.layout.mip_address);
  TextureKey key = t.key;  // not a reference into the node erased
  textures.erase(key);
}

namespace {

// See Texture::swap_red_blue.
uint32_t SwapRedBlue(uint32_t swizzle) {
  uint32_t out = 0;
  for (uint32_t i = 0; i < 4; i++) {
    uint32_t select = (swizzle >> (3 * i)) & 7;
    select = select == 0 ? 2 : select == 2 ? 0 : select;
    out |= select << (3 * i);
  }
  return out;
}

// Whether two registrations are the same game texture and redraw (a game
// texture can be registered again).
bool SameReplacement(const std::shared_ptr<const replaced::Entry>& a,
                 const std::shared_ptr<const replaced::Entry>& b) {
  if (!a || !b) {
    return a == b;
  }
  return a->page == b->page && a->data_hash == b->data_hash && a->file == b->file &&
         a->offset == b->offset;
}

// A redraw for the fetch constant: a host texture (host_textures.h), else
// the texture library's.
std::shared_ptr<const replaced::Entry> MatchRedraw(uint8_t* base, const uint32_t fetch[6]) {
  if (auto entry = host_textures::Match(base, fetch)) {
    return entry;
  }
  return replaced::Match(base, fetch);
}

std::shared_ptr<const replaced::Image> LoadRedraw(const replaced::Entry& entry) {
  if (auto image = host_textures::ImageOf(entry)) {
    return image;
  }
  return replaced::Load(entry);
}

}  // namespace

TextureCache::TextureCache() : state_(std::make_unique<State>()) {}
TextureCache::~TextureCache() = default;

bool TextureCache::Init(gpu::Device* device, uint32_t frames_in_flight) {
  State& s = *state_;
  s.device = device;
  s.frames.resize(frames_in_flight);
  for (State::Frame& f : s.frames) {
    f.staging = device->CreateBuffer(
        {kStagingSize, gpu::kBufferCopySource, gpu::Memory::kUpload, "texture staging"});
    if (!f.staging) {
      return false;
    }
    f.staging_mapped = f.staging->mapped();
    gpu_memory::Allocated(gpu_memory::Kind::kStaging, f.staging->allocated());
    f.uploads = device->CreateCommandList();
    if (!f.uploads) {
      return false;
    }
  }
  return true;
}

void TextureCache::BeginFrame(uint32_t frame_index) {
  State& s = *state_;
  s.frame = frame_index;
  s.frame_number++;
  s.staging_used = 0;
  s.recording = false;
  s.device->ResetCommandList(s.frames[frame_index].uploads);
  cache_bindings_ = SBX_GET(native_renderer_cache_texture_bindings);
  log_writes_ = SBX_GET(native_renderer_log_texture_writes);
  if (log_writes_) {
    s.LogWriteSummary();
  }
  s.DestroyRetired();
  // Tick replay's frames between ticks draw the tick's textures: the game's
  // writes since (the next tick's, maybe half done) wait for the next tick
  // frame.
  if (hold_writes_) {
    return;
  }
  s.log_memory = SBX_GET(log_gpu_memory);
  if (s.log_memory) {
    s.now_s = uint32_t(std::chrono::duration_cast<std::chrono::seconds>(
                           std::chrono::steady_clock::now() - s.start_time)
                           .count());
    if (s.now_s >= s.logged_s + 5) {
      s.logged_s = s.now_s;
      s.LogAges();
    }
  }
  if (uint64_t races = g_races_left.load(std::memory_order_relaxed); races != races_seen_) {
    races_seen_ = races;
    s.RetireLoaded();
    generation_++;  // answers and last texture sets hold their views
  }
  // Game textures registered, or redraws turned on or off: kept answers may
  // be stale. A change of the flag reloads every texture.
  if (uint64_t g = replaced::Generation(); g != s.replacement_generation) {
    bool enabled = replaced::Enabled();
    if (enabled != replacement_enabled_) {
      replacement_enabled_ = enabled;
      s.RetireLoaded();
    }
    s.replacement_generation = g;
    generation_++;
    sampler_generation_++;
  }
  // A texture already made from guest memory at a newly registered address
  // is made again, so it can be drawn from its redraw.
  std::vector<uint32_t> registered = replaced::TakeRegistered();
  if (!registered.empty()) {
    SBX_LOG_INFO_IF(log_texture_library,
                    "texture library: the texture cache sees {} game textures registered "
                    "(redraws {})",
                    registered.size(), replaced::Enabled() ? "on" : "off");
  }
  for (uint32_t page : registered) {
    std::vector<State::Texture*> found;
    for (auto& [key, t] : s.textures) {
      if (t.layout.base_address >> 12 == page && !t.replacement) {
        found.push_back(&t);
      }
    }
    for (State::Texture* t : found) {
      SBX_LOG_INFO_IF(log_texture_library,
                      "texture library: the texture at {:08X} ({}x{}) was made before its game texture was "
                      "registered; made again",
                      page << 12, t->layout.width, t->layout.height);
      s.Forget(*t);
      generation_++;
    }
  }
  // Redraws swapped (units changed): textures made at those pages, or drawn
  // from their entries, are made again with the redraw that now applies.
  std::vector<uint32_t> swapped = replaced::TakeSwapped();
  if (!swapped.empty()) {
    auto in = [&](uint32_t page) { return std::find(swapped.begin(), swapped.end(), page) != swapped.end(); };
    std::vector<State::Texture*> found;
    for (auto& [key, t] : s.textures) {
      if (in(t.layout.base_address >> 12) || (t.replacement && in(t.replacement->page))) {
        found.push_back(&t);
      }
    }
    for (State::Texture* t : found) {
      s.Forget(*t);
      generation_++;
    }
  }
  // Host textures made or dropped: kept answers may be stale, and textures
  // made at their pages are made again.
  if (uint64_t g = host_textures::Generation(); g != s.host_generation) {
    s.host_generation = g;
    generation_++;
    sampler_generation_++;
  }
  for (uint32_t page : host_textures::TakeChanged()) {
    std::vector<State::Texture*> found;
    for (auto& [key, t] : s.textures) {
      if (t.layout.base_address >> 12 == page) {
        found.push_back(&t);
      }
    }
    for (State::Texture* t : found) {
      s.Forget(*t);
      generation_++;
    }
  }
  uint64_t marked = s.stats.marked;
  s.MarkWritten();
  if (s.stats.marked != marked) {
    generation_++;
    events_.marked_frames++;
  }
}

// Textures a new one's memory overlaps (the old one is then likely dead).
void TextureCache::State::NoteOverlaps(const Texture& t) {
  overlaps.created++;
  std::vector<const Texture*> found;
  for (const auto& [start, size] : t.ranges) {
    if (!size) {
      continue;
    }
    uint32_t end = start + size;
    auto it = by_address.lower_bound(start > longest_range ? start - longest_range : 0);
    for (; it != by_address.end() && it->first < end; ++it) {
      const Texture* old = it->second.second;
      if (it->first + it->second.first > start &&
          std::find(found.begin(), found.end(), old) == found.end()) {
        found.push_back(old);
      }
    }
  }
  overlaps.overlapping += !found.empty();
  for (const Texture* old : found) {
    overlaps.old++;
    overlaps.old_changed += old->changed;
    overlaps.old_bytes += old->memory_size;
  }
}

// Textures held by time since last looked up, and the overlaps since the
// last log.
void TextureCache::State::LogAges() {
  static constexpr uint32_t kLimits[] = {1, 10, 30, 60, UINT32_MAX};
  static constexpr const char* kNames[] = {"<1 s", "1-10 s", "10-30 s", "30-60 s", ">60 s"};
  uint64_t counts[5] = {}, bytes[5] = {};
  for (const auto& [key, t] : textures) {
    uint32_t age = now_s - t.last_drawn_s;
    size_t i = 0;
    while (age >= kLimits[i]) {
      i++;
    }
    counts[i]++;
    bytes[i] += t.memory_size;
  }
  std::string ages;
  for (size_t i = 0; i < 5; i++) {
    ages += std::format("{}{} {} ({:.1f} MB)", i ? ", " : "", kNames[i], counts[i],
                        bytes[i] / 1048576.0);
  }
  SBX_LOG_INFO("renderer: textures by time since drawn: {}; new {}, {} overlapping "
               "held textures: {} of them ({} written since loaded, {:.1f} MB); overwritten "
               "freed {} ({:.1f} MB)",
               ages, overlaps.created, overlaps.overlapping, overlaps.old, overlaps.old_changed,
               overlaps.old_bytes / 1048576.0, overlaps.freed, overlaps.freed_bytes / 1048576.0);
  overlaps = {};
}

void TextureCache_RaceLeft() {
  g_races_left.fetch_add(1, std::memory_order_relaxed);
}

// Every texture loaded from guest memory (not resolve destinations) leaves
// the cache. Called before this frame's draws, so only earlier frames use them.
void TextureCache::State::RetireLoaded() {
  uint64_t bytes = 0;
  for (auto& [key, t] : textures) {
    bytes += t.memory_size;
    Retire(t);
  }
  if (log_memory) {
    SBX_LOG_INFO("renderer: a race ended: {} textures freed ({:.1f} MB)", textures.size(),
                 bytes / 1048576.0);
  }
  textures.clear();
  by_address.clear();
  longest_range = 0;
  write_snapshots.clear();
}

// Its image, memory and views are destroyed once the frames that may
// use them are done; the caller drops it from the maps.
void TextureCache::State::Retire(const Texture& t) {
  Retired r{frame_number,
            t.resolved ? gpu_memory::Kind::kResolved : gpu_memory::Kind::kTexture,
            t.image,
            t.memory_size,
            {}};
  for (const auto& [swizzle, view] : t.views) {
    if (view) {
      r.views.push_back(view);
    }
  }
  if (t.attachment_view) {
    r.views.push_back(t.attachment_view);
  }
  retired.push_back(std::move(r));
}

// A resolve destination leaves `resolved` (and `current`, if it's the one
// drawn from its address).
void TextureCache::State::RetireResolveDestination(uint64_t key) {
  auto it = resolved.find(key);
  uint32_t page = it->second.layout.base_address >> 12;
  if (auto c = current.find(page); c != current.end() && c->second == &it->second) {
    current.erase(c);
  }
  Retire(it->second);
  resolved.erase(it);
}

// The guest memory a resolve destination stands for: its size in 32x32
// tiles (the game's own spacing of them matches).
std::pair<uint32_t, uint32_t> TextureCache::State::ResolveRange(const Texture& t) {
  uint32_t width = (t.layout.width + 31) & ~31u, height = (t.layout.height + 31) & ~31u;
  return {t.layout.base_address, t.layout.base_address + width * height * t.format.bytes_per_block};
}

// Held resolve destinations at other addresses that a new one overlaps
// were moved by the game (its glow chain is reallocated per race), so they
// go. Not one resolved into in the last 2 s: that's a resolve into part of
// a bigger one.
void TextureCache::State::RetireMovedResolveDestinations(const Texture& t) {
  auto [start, end] = ResolveRange(t);
  auto now = std::chrono::steady_clock::now();
  std::vector<uint64_t> moved;
  for (const auto& [key, old] : resolved) {
    auto [old_start, old_end] = ResolveRange(old);
    if (old.layout.base_address != t.layout.base_address && old_start < end && start < old_end &&
        now - old.last_resolved >= std::chrono::seconds(2)) {
      if (log_memory) {
        SBX_LOG_INFO("renderer: resolve destination at {:08X} (format {} {}x{}) freed: "
                     "one made at {:08X} (format {} {}x{}) over its memory",
                     old.layout.base_address, old.guest_format, old.layout.width,
                     old.layout.height, t.layout.base_address, t.guest_format, t.layout.width,
                     t.layout.height);
      }
      moved.push_back(key);
    }
  }
  for (uint64_t key : moved) {
    RetireResolveDestination(key);
  }
}

// Held textures a new one overlaps that were written since loading are
// dead, so they go. Unwritten ones stay: two textures can read the same memory.
void TextureCache::State::RetireOverwritten(const Texture& t) {
  std::vector<Texture*> found;
  for (const auto& [start, size] : t.ranges) {
    if (!size) {
      continue;
    }
    uint32_t end = start + size;
    auto it = by_address.lower_bound(start > longest_range ? start - longest_range : 0);
    for (; it != by_address.end() && it->first < end; ++it) {
      Texture* old = it->second.second;
      if (it->first + it->second.first > start && old->changed &&
          std::find(found.begin(), found.end(), old) == found.end()) {
        found.push_back(old);
      }
    }
  }
  for (Texture* old : found) {
    overlaps.freed++;
    overlaps.freed_bytes += old->memory_size;
    Retire(*old);
    for (const auto& [address, size] : old->ranges) {
      if (!size) {
        continue;
      }
      auto [first, last] = by_address.equal_range(address);
      for (auto it = first; it != last;) {
        it = it->second.second == old ? by_address.erase(it) : std::next(it);
      }
    }
    TextureKey key = old->key;  // not a reference into the node erased
    textures.erase(key);
  }
}

// Each frame's start waits for its slot's last use, so a texture retired
// at frame N is unused once frame N + frames in flight starts.
void TextureCache::State::DestroyRetired() {
  if (retired.empty() || frame_number < retired.front().frame_number + frames.size()) {
    return;
  }
  auto due = std::partition_point(retired.begin(), retired.end(), [&](const Retired& r) {
    return frame_number >= r.frame_number + frames.size();
  });
  for (Retired& r : std::span(retired.begin(), due)) {
    views_destroyed += r.views.size();
    for (gpu::TextureView* view : r.views) {
      device->Destroy(view);
    }
    gpu_memory::Created(gpu_memory::Object::kImageView, -int64_t(r.views.size()));
    device->Destroy(r.image);
    gpu_memory::Freed(r.kind, r.memory_size);
  }
  retired.erase(retired.begin(), due);
}

uint64_t TextureCache::views_destroyed() const {
  return state_->views_destroyed;
}

TextureCache::GenerationEvents TextureCache::TakeGenerationEvents() {
  GenerationEvents events = events_;
  events_ = {};
  return events;
}

// Marks textures the library's memcpy wrote since the last frame for reload
// (the game writes texture memory only through it).
void TextureCache::State::MarkWritten() {
  new_writes.clear();
  Buffers_TakeNewWrites(new_writes);
  ScopedCost cost(g_frame_costs.mark_ns);
  stats.writes += new_writes.size();
  for (const auto& [start, end] : new_writes) {
    auto it = by_address.lower_bound(start > longest_range ? start - longest_range : 0);
    for (; it != by_address.end() && it->first < end; ++it) {
      auto& [size, texture] = it->second;
      if (it->first + size > start && !texture->changed) {
        texture->changed = true;
        stats.marked++;
      }
    }
  }
  // A write over the start of a resolve destination not resolved into since
  // the last take: the game freed it and put a texture there (a menu's
  // animation frame where the race's frame copy was), so draws sample guest
  // memory again. One resolved into since stays: it may have been written
  // and then resolved into within a frame.
  auto now = std::chrono::steady_clock::now();
  if (!current.empty()) {
    for (const auto& [start, end] : new_writes) {
      for (auto c = current.begin(); c != current.end();) {
        const Texture& t = *c->second;
        if (start <= t.layout.base_address && t.layout.base_address < end &&
            t.last_resolved < writes_taken) {
          if (log_memory) {
            SBX_LOG_INFO("renderer: resolve destination at {:08X} (format {} {}x{}) no "
                         "longer sampled: its memory was written",
                         t.layout.base_address, t.guest_format, t.layout.width, t.layout.height);
          }
          c = current.erase(c);
          stats.marked++;  // the answers kept for this address are asked again
        } else {
          ++c;
        }
      }
    }
  }
  writes_taken = now;
}

bool TextureCache::Holds(uint32_t start, uint32_t end) const {
  const State& s = *state_;
  auto it = s.by_address.lower_bound(start > s.longest_range ? start - s.longest_range : 0);
  for (; it != s.by_address.end() && it->first < end; ++it) {
    if (it->first + it->second.first > start) {
      return true;
    }
  }
  return false;
}

namespace {
template <typename Handle>
uint64_t HandleBits(Handle handle) {
  return uint64_t(reinterpret_cast<uintptr_t>(handle));
}
template <typename Handle>
Handle FromBits(uint64_t bits) {
  return reinterpret_cast<Handle>(uintptr_t(bits));
}
}  // namespace

gpu::TextureView* TextureCache::GetView(uint8_t* base, const uint32_t fetch_words[6],
                                        gpu::ViewType view_type, uint32_t fetch_constant) {
  bool cacheable;
  // Hashing every texture every frame needs every call.
  if (!cache_bindings_ || verify_every_frame_) {
    unkept_answers_++;
    return LookUpView(base, fetch_words, view_type, cacheable);
  }
  State& s = *state_;
  BindingTable::Key key(fetch_words, uint32_t(view_type));
  // Same as this fetch constant's last call (about 44% in a race): no hash.
  BindingTable::Entry& last = s.last_views[fetch_constant & 31];
  if (last.generation == generation_ && last.key == key) {
    return FromBits<gpu::TextureView*>(last.value);
  }
  BindingTable::Entry& e = s.view_answers.Find(key);
  if (e.generation != generation_) {
    gpu::TextureView* view = LookUpView(base, fetch_words, view_type, cacheable);
    e.value = HandleBits(view);
    // Not kept: nothing (a placeholder, maybe only until staging has room),
    // or a texture still to be reloaded.
    e.generation = cacheable && view ? generation_ : UINT64_MAX;
    unkept_answers_ += e.generation == UINT64_MAX;
  }
  last = e;
  return FromBits<gpu::TextureView*>(e.value);
}

uint64_t TextureCache::DistanceField(uint8_t* base, const uint32_t fetch_words[6]) {
  if (!replaced::HasDistanceFields()) {
    return 0;
  }
  State& s = *state_;
  auto it = s.textures.find(KeyOf(fetch_words));
  if (it != s.textures.end() && !it->second.changed) {
    const State::Texture& t = it->second;
    return t.replacement && t.replacement_image ? replaced::SpriteWords(*t.replacement) : 0;
  }
  // Not made yet, or to be made again: what LookUpView will use.
  auto entry = replaced::Match(base, fetch_words);
  if (!entry || entry->spread <= 0.0f || !replaced::Load(*entry)) {
    return 0;
  }
  return replaced::SpriteWords(*entry);
}

gpu::TextureView* TextureCache::LookUpView(uint8_t* base, const uint32_t fetch_words[6],
                                           gpu::ViewType view_type, bool& cacheable) {
  State& s = *state_;
  cacheable = false;
  guest_gpu::TextureFetch fetch = ToFetch(fetch_words);
  if (fetch.type != guest_gpu::FetchConstantType::kTexture) {
    s.stats.unsupported++;
    return nullptr;
  }
  // A resolve destination at this address takes the place of guest memory.
  if (auto r = s.current.find(fetch.base_address & 0x1FFFF);
      r != s.current.end() && r->second->loaded) {
    State::Texture& t = *r->second;
    s.stats.resolved_hits++;
    if (debug_hide_ == Hide::kResolved ||
        (debug_hide_ == Hide::kResolvedAddress && debug_hide_value_ == t.layout.base_address)) {
      return nullptr;
    }
    if (t.guest_format != uint32_t(fetch.format) || t.layout.width != fetch.size_2d.width + 1u ||
        t.layout.height != fetch.size_2d.height + 1u) {
      s.stats.resolved_mismatched++;
    }
    if (view_type != gpu::ViewType::k2DArray) {
      s.stats.mismatched++;
      s.mismatched_total++;
      return nullptr;
    }
    cacheable = true;
    return s.GetSwizzledView(t, fetch.swizzle, gpu::ViewType::k2DArray);
  }

  if (debug_hide_ == Hide::kMemory ||
      (debug_hide_ == Hide::kMemoryFormat && debug_hide_value_ == uint32_t(fetch.format))) {
    return nullptr;
  }
  TextureKey key = KeyOf(fetch_words);
  auto it = s.textures.find(key);
  // Memory written: made again if that changes whether a redraw applies; a
  // redraw that still applies needs no reload. Not in a frame between ticks:
  // it draws what the tick drew.
  if (it != s.textures.end() && it->second.changed && !hold_writes_) {
    auto entry = MatchRedraw(base, fetch_words);
    if (!SameReplacement(entry, it->second.replacement)) {
      s.Forget(it->second);
      generation_++;
      it = s.textures.end();
    } else if (entry) {
      it->second.changed = false;
    }
  }
  if (it == s.textures.end()) {
    State::Texture t;
    if (!GetLayout(fetch, t.layout) || !GetFormat(fetch.format, t.format)) {
      s.stats.unsupported++;
      if (s.stats.unsupported_sample == UINT32_MAX) {
        s.stats.unsupported_sample = uint32_t(fetch.format) << 8 | uint32_t(fetch.dimension);
      }
      return nullptr;
    }
    t.endian = fetch.endianness;
    if (auto entry = MatchRedraw(base, fetch_words)) {
      std::shared_ptr<const replaced::Image> image;
      {
        ScopedCost cost(g_frame_costs.redraw_ns);
        g_frame_costs.redraws++;
        image = LoadRedraw(*entry);
      }
      uint64_t needed = 0;
      for (size_t size : image ? image->level_sizes : std::vector<size_t>{}) {
        needed += Align(uint32_t(size), 16);
      }
      if (needed > kStagingSize) {
        // Never fits in one frame's uploads: the game texture instead.
        SBX_LOG_WARN("texture library: {} ({:.1f} MB) is larger than the staging buffer ({} MB); the "
                     "game texture is drawn",
                     entry->name, needed / 1048576.0, kStagingSize >> 20);
        image = nullptr;
      }
      if (image) {
        t.replacement = std::move(entry);
        t.replacement_image = std::move(image);
        t.swap_red_blue = fetch.format == guest_gpu::TextureFormat::k_8_8_8_8 ||
                          fetch.format == guest_gpu::TextureFormat::k_8_8_8_8_AS_16_16_16_16;
      }
    }
    if (!s.CreateTexture(t)) {
      return nullptr;
    }
    if (t.format.block_width == 1) {
      // Uncompressed: few, and the likeliest to be decoded wrong.
      SBX_LOG_INFO_IF(native_renderer_log_details,
                      "renderer: texture at {:08X}: format {} {}x{}x{} levels {}-{}, endian "
                      "{}, tiled {}, pitch {}, signs {:02X}, swizzle {:03o}, exp adjust {}",
                      t.layout.base_address ? t.layout.base_address : t.layout.mip_address,
                      uint32_t(fetch.format), t.layout.width, t.layout.height, t.layout.layers,
                      t.layout.min_level, t.layout.max_level, uint32_t(t.endian), t.layout.tiled,
                      t.layout.pitch_texels, (fetch.dword_0 >> 2) & 0xFF, uint32_t(fetch.swizzle),
                      int32_t(fetch.exp_adjust));
    }
    if (s.log_memory) {
      s.NoteOverlaps(t);
    }
    size_t held = s.textures.size();
    s.RetireOverwritten(t);
    if (s.textures.size() != held) {
      generation_++;  // answers and last texture sets may hold their views
    }
    t.key = key;
    it = s.textures.emplace(key, std::move(t)).first;
    events_.created++;
    State::Texture& added = it->second;
    for (const auto& [address, size] : added.ranges) {
      if (size) {
        s.by_address.emplace(address, std::make_pair(size, &added));
        s.longest_range = std::max(s.longest_range, size);
      }
    }
  }
  State::Texture& t = it->second;
  gpu::ViewType natural = t.layout.cube ? gpu::ViewType::kCube : gpu::ViewType::k2DArray;
  if (view_type != natural) {
    // Counted in mismatched_total too: the caller binds a transparent black
    // texture for it, not the white placeholder for one not loaded yet.
    s.stats.mismatched++;
    s.mismatched_total++;
    if (s.stats.mismatched_sample == UINT32_MAX) {
      s.stats.mismatched_sample = uint32_t(view_type) << 16 | uint32_t(fetch.format) << 8 |
                                  uint32_t(fetch.dimension);
      s.stats.mismatched_width = t.layout.width;
      s.stats.mismatched_height = t.layout.height;
    }
    return nullptr;
  }

  // With verify_every_frame_, also hashed every frame and reloaded if it
  // changed without a recorded write.
  bool log_writes = log_writes_;
  if (!t.loaded) {
    if (verify_every_frame_) {
      t.hash = s.Hash(base, t);
      t.verified_frame = s.frame_number;
    }
    if (!s.Upload(base, t)) {
      return nullptr;
    }
    t.changed = false;
    t.loaded_frame = s.frame_number;
    if (log_writes) {
      s.LogFirstLoad(t);
    }
  } else if (t.changed && !hold_writes_) {
    // Not in a frame between ticks: a reload the tick put off (staging
    // full) would read the guest's memory as it is now, maybe the next
    // tick's writes; it keeps the old contents as the tick drew them.
    uint64_t hash = verify_every_frame_ ? s.Hash(base, t) : 0;
    if (s.Upload(base, t)) {  // else the old contents until it fits
      t.changed = false;
      t.hash = hash;
      t.verified_frame = s.frame_number;
    }
  } else if (verify_every_frame_ && !hold_writes_ && t.verified_frame != s.frame_number) {
    t.verified_frame = s.frame_number;
    if (uint64_t hash = s.Hash(base, t); hash != t.hash) {
      s.stats.unrecorded++;
      if (s.stats.unrecorded_sample == UINT32_MAX) {
        s.stats.unrecorded_sample =
            t.layout.base_address ? t.layout.base_address : t.layout.mip_address;
        s.stats.unrecorded_frames = uint32_t(s.frame_number - t.loaded_frame);
      }
      if (log_writes) {
        s.LogUnrecordedChange(base, t);
      }
      if (s.Upload(base, t)) {
        t.hash = hash;
      }
    }
  }

  cacheable = !t.changed;  // else staging was full: try again next call
  t.last_drawn_s = s.now_s;
  return s.GetSwizzledView(t, t.swap_red_blue ? SwapRedBlue(fetch.swizzle) : fetch.swizzle,
                           natural);
}

gpu::TextureView* TextureCache::State::GetSwizzledView(Texture& t, uint32_t swizzle,
                                                       gpu::ViewType natural) {
  gpu::TextureView*& view = t.views[swizzle];
  if (!view) {
    auto component = [&](uint32_t i) {
      uint32_t select = (swizzle >> (3 * i)) & 7;
      if (select == 4) {
        return gpu::Swizzle::kZero;
      }
      if (select >= 5) {
        return gpu::Swizzle::kOne;
      }
      return gpu::Swizzle(uint32_t(gpu::Swizzle::kR) + std::min(select, t.format.components - 1));
    };
    gpu::TextureViewDesc info;
    info.type = natural;
    info.format = t.format.format;
    info.swizzle[0] = component(0);
    info.swizzle[1] = component(1);
    info.swizzle[2] = component(2);
    info.swizzle[3] = component(3);
    info.mips = t.levels;
    info.layers = t.layout.layers;
    view = device->CreateView(t.image, info);
    if (view) {
      gpu_memory::Created(gpu_memory::Object::kImageView);
    }
  }
  return view;
}

bool TextureCache::GetResolveDestination(const uint32_t fetch_words[6], Scale2 scale,
                                         ResolveDestination& out) {
  State& s = *state_;
  guest_gpu::TextureFetch fetch = ToFetch(fetch_words);
  uint32_t page = fetch.base_address & 0x1FFFF;
  uint32_t width = fetch.size_2d.width + 1, height = fetch.size_2d.height + 1;
  uint64_t key = State::ResolveKey(page, scale);
  auto it = s.resolved.find(key);
  if (it != s.resolved.end() && (it->second.guest_format != uint32_t(fetch.format) ||
                                 it->second.layout.width != width ||
                                 it->second.layout.height != height)) {
    // Another texture at the same address: start over.
    SBX_LOG_WARN("renderer: resolve destination at {:08X} changed from format {} {}x{} "
                 "to format {} {}x{}",
                 page << 12, it->second.guest_format, it->second.layout.width,
                 it->second.layout.height, uint32_t(fetch.format), width, height);
    s.RetireResolveDestination(key);
    it = s.resolved.end();
  }
  if (it == s.resolved.end()) {
    State::Texture t;
    t.resolved = true;
    std::copy(fetch_words, fetch_words + 6, t.fetch_words);
    t.guest_format = uint32_t(fetch.format);
    if (fetch.format == guest_gpu::TextureFormat::k_24_8 ||
        fetch.format == guest_gpu::TextureFormat::k_24_8_FLOAT) {
      t.format = {gpu::Format::kR32Float, 1, 1, 4, 1};  // depth, as the translator samples it
    } else if (!GetFormat(fetch.format, t.format) || t.format.block_width != 1 ||
               t.format.conversion != Conversion::kNone) {
      return false;
    }
    t.layout.width = width;
    t.layout.height = height;
    t.scale = scale;
    t.host_width = std::max(uint32_t(std::lround(width * scale.x)), 1u);
    t.host_height = std::max(uint32_t(std::lround(height * scale.y)), 1u);
    t.layout.layers = 1;
    t.layout.base_address = page << 12;
    if (!s.CreateTexture(t)) {
      return false;
    }
    SBX_LOG_INFO_IF(
        native_renderer_log_details,
        "renderer: resolve destination at {:08X}: format {} {}x{} (host format {}, "
        "{}x{}, scale {})",
        page << 12, t.guest_format, width, height, gpu::FormatName(t.format.format), t.host_width,
        t.host_height, scale.x == scale.y ? std::format("{}", scale.x)
                                          : std::format("{}x{}", scale.x, scale.y));
    size_t held = s.resolved.size();
    s.RetireMovedResolveDestinations(t);
    if (s.resolved.size() != held) {
      generation_++;  // answers and last texture sets may hold their views
    }
    it = s.resolved.emplace(key, std::move(t)).first;
    events_.created++;
  }
  State::Texture& t = it->second;
  t.last_resolved = std::chrono::steady_clock::now();
  if (State::Texture*& current = s.current[page]; current != &t || !t.loaded) {
    current = &t;
    generation_++;
    events_.resolve_changes++;
  }
  out = {t.image,        t.attachment_view, t.format.format, width, height, t.host_width,
         t.host_height, t.scale,           !t.loaded};
  t.loaded = true;  // written by the caller
  return true;
}

std::vector<TextureCache::ResolveSeed> TextureCache::ResolveSeeds() const {
  std::vector<ResolveSeed> out;
  for (const auto& [key, t] : state_->resolved) {
    ResolveSeed& seed = out.emplace_back();
    std::copy(t.fetch_words, t.fetch_words + 6, seed.fetch);
    seed.scale = t.scale;
  }
  return out;
}

uint64_t TextureCache::mismatched_total() const {
  return state_->mismatched_total;
}

bool TextureCache::DecodeGuest(uint8_t* base, const uint32_t fetch_words[6],
                               std::vector<uint8_t>& out, gpu::Format& format, uint32_t& width,
                               uint32_t& height) {
  guest_gpu::TextureFetch fetch = ToFetch(fetch_words);
  Layout l;
  Format f;
  if (!GetLayout(fetch, l) || !l.base_address || !GetFormat(fetch.format, f) ||
      f.block_width != 1 || f.conversion != Conversion::kNone) {
    return false;
  }
  Placement p = Place(l, f, 0);
  uint32_t bytes_per_block_log2 = std::countr_zero(f.bytes_per_block);
  out.assign(size_t(l.width) * l.height * f.bytes_per_block, 0);
  for (uint32_t y = 0; y < l.height; y++) {
    uint8_t* row = out.data() + size_t(y) * l.width * f.bytes_per_block;
    for (uint32_t x = 0; x < l.width; x++) {
      uint32_t address =
          p.address + (l.tiled ? TiledOffset2D(x, y, p.pitch_blocks, bytes_per_block_log2)
                               : y * p.row_pitch_bytes + x * f.bytes_per_block);
      if (address + f.bytes_per_block <= kPhysicalMemorySize) {
        std::memcpy(row + x * f.bytes_per_block, PhysicalHostAddress(base, address),
                    f.bytes_per_block);
      }
    }
    SwapEndian(row, size_t(l.width) * f.bytes_per_block, fetch.endianness);
  }
  format = f.format;
  width = l.width;
  height = l.height;
  return true;
}

bool TextureCache::IsResolved(const uint32_t fetch_words[6]) const {
  const State& s = *state_;
  guest_gpu::TextureFetch fetch = ToFetch(fetch_words);
  auto r = s.current.find(fetch.base_address & 0x1FFFF);
  return r != s.current.end() && r->second->loaded;
}

bool TextureCache::ResolvedWide(const uint32_t fetch_words[6]) const {
  const State& s = *state_;
  guest_gpu::TextureFetch fetch = ToFetch(fetch_words);
  auto r = s.current.find(fetch.base_address & 0x1FFFF);
  return r != s.current.end() && r->second->loaded && r->second->wide;
}

void TextureCache::SetResolvedWide(const uint32_t fetch_words[6], bool wide) {
  State& s = *state_;
  guest_gpu::TextureFetch fetch = ToFetch(fetch_words);
  if (auto r = s.current.find(fetch.base_address & 0x1FFFF); r != s.current.end()) {
    r->second->wide = wide;
  }
}

bool TextureCache::ReadGuest(const uint8_t* base, const uint32_t fetch_words[6],
                             GuestImage& out) {
  guest_gpu::TextureFetch fetch = ToFetch(fetch_words);
  Layout l;
  Format f;
  if (!GetLayout(fetch, l) || !GetFormat(fetch.format, f)) {
    return false;
  }
  out.format = f.format;
  out.width = l.width;
  out.height = l.height;
  out.layers = l.layers;
  out.cube = l.cube;
  out.first_level = l.base_address ? 0 : 1;
  out.levels = l.max_level + 1 - out.first_level;
  out.subresources.clear();
  for (uint32_t level = out.first_level; level <= l.max_level; level++) {
    uint32_t width_blocks = DivideUp(std::max(l.width >> level, 1u), f.block_width);
    uint32_t height_blocks = DivideUp(std::max(l.height >> level, 1u), f.block_height);
    for (uint32_t layer = 0; layer < l.layers; layer++) {
      std::vector<uint8_t>& data = out.subresources.emplace_back(
          size_t(width_blocks) * height_blocks * OutBytesPerBlock(f));
      ReadSubresource(base, l, f, fetch.endianness, level, layer, data.data());
    }
  }
  return true;
}

gpu::Sampler* TextureCache::GetSampler(const uint32_t fetch_words[6],
                                       const SamplerOverrides& overrides) {
  if (!cache_bindings_) {
    unkept_answers_++;
    return LookUpSampler(fetch_words, overrides);
  }
  State& s = *state_;
  BindingTable::Key key(fetch_words, (overrides.mag_filter & 0xFF) |
                                         (overrides.min_filter & 0xFF) << 8 |
                                         (overrides.mip_filter & 0xFF) << 16 |
                                         (overrides.aniso_filter & 0x7F) << 24 |
                                         uint32_t(overrides.surface) << 31);
  BindingTable::Entry& last = s.last_samplers[overrides.fetch_constant & 31];
  if (last.generation == sampler_generation_ && last.key == key) {
    return FromBits<gpu::Sampler*>(last.value);
  }
  BindingTable::Entry& e = s.sampler_answers.Find(key);
  if (e.generation != sampler_generation_) {
    gpu::Sampler* sampler = LookUpSampler(fetch_words, overrides);
    e.value = HandleBits(sampler);
    e.generation = sampler ? sampler_generation_ : UINT64_MAX;
    unkept_answers_ += !sampler;
  }
  last = e;
  return FromBits<gpu::Sampler*>(e.value);
}

gpu::Sampler* TextureCache::LookUpSampler(const uint32_t fetch_words[6],
                                          const SamplerOverrides& overrides) {
  State& s = *state_;
  guest_gpu::TextureFetch fetch = ToFetch(fetch_words);
  auto pick = [](uint32_t override_value, uint32_t from_fetch, uint32_t use_fetch) {
    return override_value == use_fetch ? from_fetch : override_value;
  };
  uint32_t mag = pick(overrides.mag_filter, uint32_t(fetch.mag_filter), 3);
  uint32_t min = pick(overrides.min_filter, uint32_t(fetch.min_filter), 3);
  uint32_t mip = pick(overrides.mip_filter, uint32_t(fetch.mip_filter), 3);
  uint32_t aniso = pick(overrides.aniso_filter, uint32_t(fetch.aniso_filter), 7);
  // 3D surfaces: at least the set anisotropy (AnisoFilter: 2 is 2:1 up to 5
  // for 16:1) and the set mip bias.
  float lod_bias = 0.0f;
  if (overrides.surface) {
    if (surface_anisotropy_ > 1) {
      const uint32_t level = 1 + uint32_t(std::bit_width(std::min(surface_anisotropy_, 16u)) - 1);
      aniso = std::max(aniso, level);
    }
    lod_bias = std::clamp(surface_lod_bias_, -8.0f, 7.9375f);
  }
  if (!s.device->caps().sampler_anisotropy) {
    aniso = 0;
  }
  Layout layout;
  uint32_t min_level = 0, max_level = 0;
  if (GetLayout(fetch, layout)) {
    min_level = layout.min_level;
    max_level = layout.max_level;
  }
  // A redraw: its own levels (the game texture may have none, and the
  // redraw is minified more).
  if (auto entry = MatchRedraw(nullptr, fetch_words); entry && entry->levels > 1) {
    min_level = 0;
    max_level = entry->levels - 1;
    if (mip == uint32_t(guest_gpu::TextureFilter::kBaseMap)) {
      mip = 1;  // linear between levels
    }
  }
  if (mip == uint32_t(guest_gpu::TextureFilter::kBaseMap) || base_level_only_) {
    max_level = min_level;
  }
  uint32_t clamp[3] = {uint32_t(fetch.clamp_x), uint32_t(fetch.clamp_y), uint32_t(fetch.clamp_z)};
  if (fetch.dimension == guest_gpu::DataDimension::kCube) {
    clamp[0] = clamp[1] = clamp[2] = uint32_t(guest_gpu::ClampMode::kClampToEdge);
  }
  uint32_t border = uint32_t(fetch.border_color);
  uint64_t key = uint64_t(mag & 1) | uint64_t(min & 1) << 1 | uint64_t(mip & 3) << 2 |
                 uint64_t(aniso & 7) << 4 | uint64_t(clamp[0]) << 7 | uint64_t(clamp[1]) << 10 |
                 uint64_t(clamp[2]) << 13 | uint64_t(border) << 16 | uint64_t(min_level) << 18 |
                 uint64_t(max_level) << 22 | uint64_t(base_level_only_) << 30 |
                 uint64_t(uint8_t(int8_t(lod_bias * 16.0f))) << 32;
  gpu::Sampler*& sampler = s.samplers[key];
  if (sampler) {
    return sampler;
  }
  auto address_mode = [&](uint32_t mode) {
    switch (guest_gpu::ClampMode(mode)) {
      case guest_gpu::ClampMode::kRepeat:
        return gpu::AddressMode::kRepeat;
      case guest_gpu::ClampMode::kMirroredRepeat:
        return gpu::AddressMode::kMirroredRepeat;
      case guest_gpu::ClampMode::kClampToBorder:
        return gpu::AddressMode::kClampToBorder;
      case guest_gpu::ClampMode::kMirrorClampToEdge:
      case guest_gpu::ClampMode::kMirrorClampToHalfway:
      case guest_gpu::ClampMode::kMirrorClampToBorder:
        return s.device->caps().sampler_mirror_clamp_to_edge ? gpu::AddressMode::kMirrorClampToEdge
                                                             : gpu::AddressMode::kMirroredRepeat;
      default:
        return gpu::AddressMode::kClampToEdge;
    }
  };
  gpu::SamplerDesc info;
  bool anisotropic = aniso >= uint32_t(guest_gpu::AnisoFilter::kMax_2_1);
  info.mag = mag == 1 || anisotropic ? gpu::Filter::kLinear : gpu::Filter::kNearest;
  info.min = min == 1 || anisotropic ? gpu::Filter::kLinear : gpu::Filter::kNearest;
  info.mip = mip == 1 ? gpu::MipFilter::kLinear : gpu::MipFilter::kNearest;
  info.address_u = address_mode(clamp[0]);
  info.address_v = address_mode(clamp[1]);
  info.address_w = address_mode(clamp[2]);
  if (anisotropic) {
    info.max_anisotropy =
        std::min(float(1u << (aniso - 1)), s.device->caps().max_sampler_anisotropy);
  }
  info.min_lod = float(min_level);
  info.max_lod = float(max_level);
  info.mip_lod_bias = float(int8_t(lod_bias * 16.0f)) / 16.0f;
  info.border = border == 1   ? gpu::BorderColor::kOpaqueWhite
                : border == 0 ? gpu::BorderColor::kTransparentBlack
                              : gpu::BorderColor::kOpaqueBlack;
  sampler = s.device->CreateSampler(info);
  if (sampler) {
    s.stats.samplers++;
    gpu_memory::Created(gpu_memory::Object::kSampler);
  }
  return sampler;
}

uint8_t TextureCache::SwizzledSigns(const uint32_t fetch_words[6]) {
  // As the SDK's texture_util::SwizzleSigns: each result component's sign
  // after the swizzle; constant components take signed only if everything
  // else is signed.
  guest_gpu::TextureFetch fetch = ToFetch(fetch_words);
  uint8_t signs = 0, constant_mask = 0;
  bool any_signed = false, any_not_signed = false;
  for (uint32_t i = 0; i < 4; i++) {
    uint32_t select = (fetch.swizzle >> (3 * i)) & 7;
    if (select & 4) {
      constant_mask |= uint8_t(1) << (2 * i);
      continue;
    }
    uint32_t sign = (fetch.dword_0 >> (2 + 2 * select)) & 3;
    signs |= uint8_t(sign << (2 * i));
    (sign == uint32_t(guest_gpu::TextureSign::kSigned) ? any_signed : any_not_signed) = true;
  }
  uint32_t constants_sign = 0;
  if (constant_mask == 0b01010101) {
    if (((fetch.dword_0 >> 2) & 0xFF) == 0b01010101) {
      constants_sign = 1;
    }
  } else if (any_signed && !any_not_signed) {
    constants_sign = 1;
  }
  return uint8_t(signs | constants_sign * constant_mask);
}

gpu::CommandList* TextureCache::UploadCommands() {
  return state_->Uploads();
}

gpu::CommandList* TextureCache::EndUploads() {
  State& s = *state_;
  if (!s.recording) {
    return nullptr;
  }
  s.recording = false;
  gpu::CommandList* commands = s.frames[s.frame].uploads;
  commands->End();
  return commands;
}

TextureCache::Stats TextureCache::TakeStats() {
  Stats stats = state_->stats;
  uint32_t textures = stats.textures, samplers = stats.samplers;
  state_->stats = {};
  state_->stats.textures = textures;
  state_->stats.samplers = samplers;
  return stats;
}

}  // namespace renderer
