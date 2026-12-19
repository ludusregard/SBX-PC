// Private to the passes*.cpp files: Passes::State, the types and constants its
// parts share (renderer::passes), and their shared helpers' declarations.

#pragma once

#include "renderer/passes.h"
#include "renderer/frame_dump.h"
#include "renderer/kept_frame.h"
#include "renderer/pipeline_list.h"
#include "renderer/upscaler.h"
#include "renderer/buffers.h"
#include "renderer/gpu_memory.h"
#include "guest.h"
#include "renderer/material_names.h"
#include "renderer/renderer.h"
#include "renderer/shaders.h"
#include "renderer/device.h"
#include "renderer/state.h"
#include "renderer/frame_timings.h"
#include "base/hash.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <map>
#include <mutex>
#include <span>
#include <cstdlib>
#include <string>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// XeGTAO.h's clamp asserts.
#include <cassert>
#include "renderer/shaders/xegtao/XeGTAO.h"

namespace renderer {

namespace reg = guest_gpu::reg;

// The device API (device.h): with --device_draws_from_api the state it knows
// is read from it (LibraryWord, MergeRegisters, CopyFloatConstants).
namespace device_api = renderer::device;

namespace passes {

// Every depth surface (24_8 and 24_8_FLOAT) is drawn as this.
constexpr gpu::Format kDepthFormat = gpu::Format::kD32FloatS8Uint;

// The shown main view: pitch 1040, 2x MSAA, 7e3 drawn as RGBA16F; width and
// height below are its viewport.
constexpr uint32_t kMainViewPitch = 1040;
// The glow's history cross-fade: last frame's 256x144 glow over this
// frame's downsample.
constexpr uint64_t kGlowCrossFade = 0xE0D070FB58A4EA03ull;
constexpr uint32_t kMainViewWidth = 1024, kMainViewHeight = 576;
// What's shown is copied into an image of this size.
constexpr uint32_t kShownWidth = 1280, kShownHeight = 720;
constexpr gpu::Format kShownFormat = gpu::Format::kR16G16B16A16Float;

// Device fields: the bound surfaces (render targets 0-3, then depth).
constexpr uint32_t kDeviceDepthStencil = 12328;

// Tick replay: the device words an entry of the kept frame read (render
// targets 0-3, depth, shaders, declaration, index buffer, scissor), used
// instead of the device's while the entry runs again (DrawKept).
constexpr uint32_t kKeptDeviceWords[] = {
    kDeviceRenderTarget0,  kDeviceRenderTarget0 + 4, kDeviceRenderTarget0 + 8,
    kDeviceRenderTarget0 + 12, kDeviceDepthStencil,  kDeviceVertexShader,
    kDevicePixelShader,    kDeviceVertexDeclaration, kDeviceIndexBuffer,
    kDeviceScissorEnable,  kDeviceScissorRect,       kDeviceScissorRect + 4,
    kDeviceScissorRect + 8, kDeviceScissorRect + 12};
constexpr uint32_t kKeptDeviceWordCount = uint32_t(std::size(kKeptDeviceWords));
// The scissor's enable, then its rectangle (left, top, right, bottom).
constexpr uint32_t kKeptScissorWords = 9;
static_assert(kKeptDeviceWords[kKeptScissorWords] == kDeviceScissorEnable &&
              kKeptDeviceWords[kKeptScissorWords + 1] == kDeviceScissorRect);
// The words that name objects (surfaces, shaders, declaration, indices).
constexpr uint32_t kKeptObjectWords = 9;

// A surface object's words: +24 RB_SURFACE_INFO (pitch bits 0-13, MSAA bits
// 16-17), +28 RB_COLOR_INFO or RB_DEPTH_INFO (EDRAM base bits 0-11, format
// bits 16-19).
struct Surface {
  uint32_t pitch, msaa, edram_base, format;
};

constexpr uint32_t kDepthStencilAspects = gpu::kAspectDepth | gpu::kAspectStencil;

// Fixed descriptor ranges of the constant buffers (set 1), so one set per
// frame serves every draw through dynamic offsets.
constexpr uint32_t kFloatConstantsRange = 256 * 16;
constexpr uint32_t kBoolLoopConstantsRange = 40 * 4;
constexpr uint32_t kFetchConstantsRange = 32 * 6 * 4;

// Past guest memory, each mirror holds our own data read like guest memory:
// built-in index buffers, then the frame's inline vertices (the translator
// doesn't mask the fetch address).
constexpr uint32_t kBuiltinPrimitives = 4096;
// Rectangle lists as two-triangle strips (kRectangleListAsTriangleStrip):
// 32-bit, rectangle << 2 | corner, with restarts between rectangles.
constexpr uint32_t kRectangleIndices = kPhysicalMemorySize;
constexpr uint32_t RectangleIndexCount(uint32_t rectangles) {
  return 4 * rectangles + (std::max(rectangles, 1u) - 1);
}
// Quad lists as triangle lists, 32-bit: (v0, v1, v2), (v0, v2, v3) a quad.
constexpr uint32_t kQuadIndices = kRectangleIndices + 4 * RectangleIndexCount(kBuiltinPrimitives);
constexpr uint32_t kInlineVertices = kQuadIndices + 4 * 6 * kBuiltinPrimitives;
constexpr uint32_t kInlineVerticesSize = 32u << 20;
// Then triangle fans as lists, rewritten each frame, for back ends without
// DeviceCaps::triangle_fans (D3D12).
constexpr uint32_t kFanIndices = kInlineVertices + kInlineVerticesSize;
constexpr uint32_t kFanIndicesSize = 4u << 20;
constexpr uint64_t kMirrorSize = uint64_t(kFanIndices) + kFanIndicesSize;

// An inline draw's vertices: fetch constant 95 (stream 0), which
// BeginVertices (sub_825A31A0) writes into the command buffer instead of the
// shadow, with 93 and 94 as [1, 0] and VGT_INDX_OFFSET 0; endianness 8-in-32.
constexpr uint32_t kInlineFetchConstant = 95;

// A draw: command 18's item (an indexed draw) or an inline one.
struct DrawCall {
  uint32_t type;
  // Command 18: base vertex << 16 | start index, and primitive count.
  uint32_t base_start = 0, primitive_count = 0;
  // Inline vertices: their count, copied to vertex_address in the mirror.
  bool inline_vertices = false;
  uint32_t vertex_count = 0, vertex_address = 0, vertex_stride = 0;
};

// Zeroed before filling, so it can be compared as bytes.
struct PipelineKey {
  gpu::Shader* vertex;
  gpu::Shader* pixel;
  gpu::PipelineLayout* layout;
  // Each field one 32-bit word (the enums too), as kPipelineStateWords.
  gpu::Topology topology;
  uint32_t primitive_restart;
  uint32_t cull_mode, front_clockwise;  // cull_mode: gpu::CullMode bits
  uint32_t z_enable, z_write;
  gpu::CompareOp z_func;
  uint32_t blend_enable;
  gpu::BlendFactor src_color, dst_color;
  gpu::BlendOp color_op;
  gpu::BlendFactor src_alpha, dst_alpha;
  gpu::BlendOp alpha_op;
  uint32_t write_mask;
  // color_format: kUndefined for none.
  gpu::Format color_format;
  uint32_t depth;
  gpu::SampleCount samples;
  // View targets (--ao): 1 if color attachments 1 and 2 exist, the
  // normals' write mask (0xF for opaque draws of shaders that write them),
  // the light's, and the pixel shader's specialization bits: XE_LIGHT (the
  // draw only adds light) and kKeyNoAlphaTest.
  uint32_t normals, normals_mask, light_mask, light;

  bool operator==(const PipelineKey&) const = default;
};
// Hashed and compared as a whole: no padding.
static_assert(sizeof(PipelineKey) == 3 * sizeof(void*) + 22 * sizeof(uint32_t));
// PipelineKey::light's bits: XE_LIGHT; XE_NO_ALPHA_TEST (the alpha test
// always passes and the shader has the constant: no discard, early depth).
// In that word so the pipeline list's records keep their size.
constexpr uint32_t kKeyLight = 1;
constexpr uint32_t kKeyNoAlphaTest = 2;
struct PipelineKeyHash {
  size_t operator()(const PipelineKey& key) const {
    return size_t(base::Hash64(&key, sizeof(key)));
  }
};
// The key's words after its handles, as pipeline_list.h keeps them (the
// handles are made again each session).
constexpr uint32_t kPipelineStateWords = 22;
static_assert(offsetof(PipelineKey, light) ==
              offsetof(PipelineKey, topology) + 4 * (kPipelineStateWords - 1));
// The view targets' formats: the normals (.x the normal packed 11_11_10, .y
// its fragment's view distance; shaders/materials/normals_out.glsl) and the
// light (the color's units; xe_color_output).
constexpr gpu::Format kNormalsFormat = gpu::Format::kR32G32Uint;
constexpr gpu::Format kLightFormat = gpu::Format::kR16G16B16A16Float;

struct HandlePairHash {
  size_t operator()(const std::pair<gpu::BindingLayout*, gpu::BindingLayout*>& key) const {
    return std::hash<const void*>()(key.first) ^
           (std::hash<const void*>()(key.second) * 0x9E3779B97F4A7C15ull);
  }
};

// Texture descriptor sets by contents: open-addressed, kept across frames
// (Passes::State::BeginTextureSets says until when) and its storage kept
// when cleared, so lookups don't allocate.
class FrameSetCache {
 public:
  // Returns the set slot for the key (words), and whether it was added.
  // `serial`: the frame adding it; `made` gets the frame that did.
  std::pair<gpu::BindingSet**, bool> FindOrAdd(const uint64_t* words, uint32_t count,
                                               uint64_t serial = 0, uint64_t* made = nullptr) {
    if (entries_.size() * 2 >= table_.size()) {
      Grow();
    }
    uint64_t hash = base::Hash64(words, count * sizeof(uint64_t));
    size_t mask = table_.size() - 1;
    for (size_t i = size_t(hash) & mask;; i = (i + 1) & mask) {
      int32_t index = table_[i];
      if (index < 0) {
        table_[i] = int32_t(entries_.size());
        entries_.push_back({hash, uint32_t(words_.size()), count, nullptr, serial});
        words_.insert(words_.end(), words, words + count);
        if (made) {
          *made = serial;
        }
        return {&entries_.back().set, true};
      }
      Entry& e = entries_[index];
      if (e.hash == hash && e.count == count &&
          std::equal(words, words + count, words_.begin() + e.offset)) {
        if (made) {
          *made = e.serial;
        }
        return {&e.set, false};
      }
    }
  }

  void Clear() {
    entries_.clear();
    words_.clear();
    std::fill(table_.begin(), table_.end(), -1);
  }
  size_t size() const { return entries_.size(); }

 private:
  struct Entry {
    uint64_t hash;
    uint32_t offset, count;
    gpu::BindingSet* set;
    uint64_t serial;
  };

  void Grow() {
    table_.assign(std::max<size_t>(table_.size() * 2, 8192), -1);
    size_t mask = table_.size() - 1;
    for (size_t k = 0; k < entries_.size(); k++) {
      size_t i = size_t(entries_[k].hash) & mask;
      while (table_[i] >= 0) {
        i = (i + 1) & mask;
      }
      table_[i] = int32_t(k);
    }
  }

  std::vector<int32_t> table_;
  std::vector<Entry> entries_;
  std::vector<uint64_t> words_;
};

// This frame's constant blocks by contents, so a block equal to one placed
// earlier (not only the draw before's) points at it. The bytes are kept
// here: the ring is write-combined memory, slow to read back. Forgotten when
// the frame or the constant block in use changes.
class ConstantDedupe {
 public:
  // The offset of an equal block bound with the same range, or UINT32_MAX;
  // `hash` is Add's.
  uint32_t Find(const uint8_t* bytes, uint32_t size, uint32_t range, uint64_t& hash) const {
    hash = base::Hash64(bytes, size, range);
    if (table_.empty()) {
      return UINT32_MAX;
    }
    const size_t mask = table_.size() - 1;
    for (size_t i = size_t(hash) & mask;; i = (i + 1) & mask) {
      const int32_t index = table_[i];
      if (index < 0) {
        return UINT32_MAX;
      }
      const Entry& e = entries_[index];
      if (e.hash == hash && e.size == size && e.range == range &&
          !std::memcmp(bytes_.data() + e.bytes, bytes, size)) {
        return e.offset;
      }
    }
  }
  void Add(const uint8_t* bytes, uint32_t size, uint32_t range, uint64_t hash, uint32_t offset) {
    if (entries_.size() >= kMaxEntries || bytes_.size() + size > kMaxBytes) {
      return;
    }
    if ((entries_.size() + 1) * 2 > table_.size()) {
      Grow();
    }
    const size_t mask = table_.size() - 1;
    size_t i = size_t(hash) & mask;
    while (table_[i] >= 0) {
      i = (i + 1) & mask;
    }
    table_[i] = int32_t(entries_.size());
    entries_.push_back({hash, uint32_t(bytes_.size()), size, range, offset});
    bytes_.insert(bytes_.end(), bytes, bytes + size);
  }
  void Clear() {
    if (!entries_.empty()) {
      entries_.clear();
      bytes_.clear();
      std::fill(table_.begin(), table_.end(), -1);
    }
  }

 private:
  static constexpr size_t kMaxEntries = 1u << 15;
  static constexpr size_t kMaxBytes = 16u << 20;
  struct Entry {
    uint64_t hash;
    uint32_t bytes, size, range, offset;
  };
  void Grow() {
    table_.assign(std::max<size_t>(table_.size() * 2, 4096), -1);
    const size_t mask = table_.size() - 1;
    for (size_t k = 0; k < entries_.size(); k++) {
      size_t i = size_t(entries_[k].hash) & mask;
      while (table_[i] >= 0) {
        i = (i + 1) & mask;
      }
      table_[i] = int32_t(k);
    }
  }
  std::vector<int32_t> table_;
  std::vector<Entry> entries_;
  std::vector<uint8_t> bytes_;
};

// A clear's color, or depth and stencil.
struct ClearValue {
  struct {
    float float32[4];
  } color{};
  struct {
    float depth;
    uint32_t stencil;
  } depth_stencil{};
};

struct Image {
  gpu::Texture* image = nullptr;
  gpu::TextureView* view = nullptr;
};

// A surface's image: drawn while it's bound, and resolved from.
struct Target {
  bool depth;
  Surface surface;
  gpu::Format format;
  gpu::SampleCount samples;
  gpu::Extent2D guest_extent;  // the surface's, in the guest's pixels
  gpu::Extent2D extent;        // the image's: guest_extent times scale
  Scale2 scale;
  // The frame's size (pitch 1280, so also the menus' 3D views): stretched to
  // the frame's aspect. Draws into one without MSAA (the frame, the screens'
  // own targets) place the HUD and screens in its 16:9 middle instead
  // (Passes::State::DrawMapping).
  bool screen = false;
  // A race main view surface's render-size target (DLSS; State::RenderSized).
  bool render_res = false;
  bool upscale_full = false;  // an upscaled view's full-size target (one sample)
  // At another aspect: drawn from the 3D view's shape since its last clear
  // (a stretched texture sampled, as the bloom's targets are), so what's
  // resolved from it is too.
  bool wide_content = false;
  Image image;               // view: for drawing (depth and stencil)
  gpu::TextureView* sample_view;  // for resolving (depth only, for depth)
  gpu::Layout layout = gpu::Layout::kUndefined;
  uint32_t aspects() const { return depth ? kDepthStencilAspects : gpu::kAspectColor; }
};

// IndexRange's results by address, count and format. Index data is written
// only by the library's memcpy, so a result holds while Buffers_NewestWrite
// says the range wasn't written since its scan (asked once a frame per
// range). Open-addressed, emptied when it fills.
class IndexRangeCache {
 public:
  struct Entry {
    uint64_t key;  // see Key; 0 for an empty slot
    uint64_t sequence;  // Buffers_Sequence when scanned
    uint64_t frame;     // last frame it was found unwritten
    uint32_t low, high;
  };

  static uint64_t Key(uint32_t address, uint32_t count, bool index_32bit, uint32_t endian,
                      bool skip_restart) {
    // A draw's count is far below 2^28, leaving room for the format; the
    // address is a physical one (below 2^29), so a key is never 0.
    return (uint64_t(address | 0x80000000u) << 32) | (count & 0x0FFFFFFFu) |
           (uint64_t(index_32bit) << 28) | (uint64_t(endian & 3) << 29) |
           (uint64_t(skip_restart) << 31);
  }

  // The entry for `key`, or an empty slot (key 0).
  Entry& Find(uint64_t key) {
    if (size_ * 2 >= slots_.size()) {
      Reset(slots_.size() < kMaxSlots ? slots_.size() * 2 : slots_.size());
    }
    size_t mask = slots_.size() - 1;
    size_t i = (key * 0x9E3779B97F4A7C15ull) >> shift_;
    while (slots_[i].key && slots_[i].key != key) {
      i = (i + 1) & mask;
    }
    return slots_[i];
  }

  void Added() { size_++; }

 private:
  static constexpr size_t kMaxSlots = size_t(1) << 16;
  void Reset(size_t slots) {
    slots = std::max<size_t>(slots, 4096);
    shift_ = 64 - std::countr_zero(slots);
    slots_.assign(slots, Entry{});
    size_ = 0;
  }
  std::vector<Entry> slots_;
  size_t size_ = 0;
  uint32_t shift_ = 64;
};

// The translations, how they connect, and the microcode hashes (for
// diagnostics).
struct ShaderLookup {
  TranslatedShader* vertex = nullptr;
  TranslatedShader* pixel = nullptr;
  ShaderCache::Interface interface;
  uint64_t vertex_hash = 0, pixel_hash = 0;
};

// Shader lookups keyed by what the draw reads from the shader objects instead
// of the microcode hash: both objects, microcode address and size, the id the
// vertex shader is patched for and the bound declaration's, and the registers
// and flags the interface depends on. The game's Direct3D changes a vertex
// shader only by patching it, which changes that id. Translations are never
// freed. Open-addressed, at most half full, never emptied (~600 keys).
class ShaderLookupTable {
 public:
  struct Key {
    uint32_t words[12];
    bool operator==(const Key& other) const {
      return std::memcmp(words, other.words, sizeof(words)) == 0;
    }
  };

  const ShaderLookup* Find(const Key& key) const {
    if (slots_.empty()) {
      return nullptr;
    }
    size_t mask = slots_.size() - 1;
    for (size_t i = HashOf(key) & mask;; i = (i + 1) & mask) {
      const Slot& slot = slots_[i];
      if (!slot.used) {
        return nullptr;
      }
      if (slot.key == key) {
        return &slot.value;
      }
    }
  }

  // After Find returned null.
  void Add(const Key& key, const ShaderLookup& value) {
    if ((size_ + 1) * 2 > slots_.size()) {
      Grow();
    }
    Place(key, value);
    size_++;
  }

 private:
  struct Slot {
    Key key;
    bool used;
    ShaderLookup value;
  };
  static size_t HashOf(const Key& key) {
    uint64_t h = 0;
    for (int i = 0; i < 12; i += 2) {
      uint64_t word;
      std::memcpy(&word, &key.words[i], 8);
      h = (h ^ word) * 0x9E3779B97F4A7C15ull;
    }
    // MurmurHash3's finalizer: multiplying only carries bits upward.
    h ^= h >> 33;
    h *= 0xFF51AFD7ED558CCDull;
    h ^= h >> 33;
    h *= 0xC4CEB9FE1A85EC53ull;
    h ^= h >> 33;
    return size_t(h);
  }
  void Place(const Key& key, const ShaderLookup& value) {
    size_t mask = slots_.size() - 1;
    size_t i = HashOf(key) & mask;
    while (slots_[i].used) {
      i = (i + 1) & mask;
    }
    slots_[i] = {key, true, value};
  }
  void Grow() {
    std::vector<Slot> old = std::move(slots_);
    slots_.assign(std::max<size_t>(old.size() * 2, 1024), Slot{});
    for (const Slot& slot : old) {
      if (slot.used) {
        Place(slot.key, slot.value);
      }
    }
  }
  std::vector<Slot> slots_;
  size_t size_ = 0;
};

// Shared helpers, under the file that defines them.

// passes_mirror.cpp
std::pair<uint32_t, uint32_t> IndexRange(const uint8_t* data, uint32_t count, bool index_32bit,
                                         uint32_t endian, bool skip_restart);

// passes_pipelines.cpp
std::vector<uint32_t> PipelineStateWords(const PipelineKey& key);
extern float g_line_width;
extern float g_line_target[2];

// passes_targets.cpp
Surface ReadSurface(uint8_t* base, uint32_t object);
gpu::SampleCount SampleCount(uint32_t msaa);
void Transition(gpu::CommandList* commands, gpu::Texture* image, uint32_t aspect,
                gpu::Layout& layout, gpu::Layout wanted);

// passes_kept.cpp
extern const LoadedVertexShader* g_kept_vertex_copy;
extern const LoadedVertexShader* g_kept_vertex_snapshot;
struct KeptMotion;
uint32_t DeviceWord(uint8_t* base, uint32_t device, uint32_t offset);
uint32_t ObjectWord(uint8_t* base, uint32_t object, uint32_t offset);

}  // namespace passes
using namespace passes;

// --tick_replay_light_lag_fix: a tick frame's light slot values noted on the
// tick before (the game's one-tick lag) -> this tick's, by value. Pixel
// registers: places and beams; vertex: the light slots' projectors' rows.
struct LightLag {
  struct Key {
    uint32_t bits[4];
    bool operator==(const Key&) const = default;
  };
  struct KeyHash {
    size_t operator()(const Key& k) const {
      uint64_t h = 0xCBF29CE484222325ull;
      for (uint32_t b : k.bits) {
        h = (h ^ b) * 0x100000001B3ull;
      }
      return size_t(h);
    }
  };
  std::unordered_map<Key, std::array<float, 4>, KeyHash> pixel, vertex;
  uint64_t replaced = 0;  // registers, since the last log
  // Since the last log: tick before's values left unpaired (no note of this
  // tick at the same place in the list, of the same kind and car) and
  // dropped as paired two ways; such a register keeps its value on the tick
  // frame, and so on the frames between drawn from it.
  uint64_t unpaired = 0, two_ways = 0;
  bool active = false;
};

// passes_kept.cpp
void BuildLightLag(LightLag& lag, const subtick::TickListInfo* info);
bool FixLightLag(LightLag& lag, uint32_t stage, uint32_t first, uint32_t count, uint32_t* values);

struct Passes::State {
  gpu::Device* gpu_device = nullptr;
  uint32_t frames_in_flight = 0;

  // Resolution scale of every target and resolve destination; guest pixel
  // positions (viewports, scissors, resolve rectangles) are scaled and
  // rounded. Shaders stay unscaled: none reads the pixel position or fetches
  // in texels.
  float scale = 1.0f;
  // --aspect_ratio over 16:9. Away from 1, the frame-sized targets (pitch
  // 1280) and the 3D view are stretched: wider by it, or taller below 16:9.
  // The game's projection is widened to match (subtick/car_transforms.cpp),
  // so the 3D view shows more; the HUD and the screens keep 16:9, at
  // ui_scale and ui_offset (guest frame pixels to host).
  float aspect = 1.0f;
  Scale2 screen_scale;
  float ui_scale = 1.0f;
  float ui_offset[2] = {0.0f, 0.0f};
  // Away from 1 (scale or aspect), the 3D view (1024x576, upscaled by the
  // game to 1280x720) and the textures it's resolved into are drawn 1.25
  // times larger again, so the game's upscale becomes a 1:1 copy.
  Scale2 main_view_scale;
  static int32_t ScaledBy(int32_t guest, float by) { return int32_t(std::lround(guest * by)); }
  static uint32_t ScaledBy(uint32_t guest, float by) {
    return uint32_t(std::lround(guest * by));
  }
  static gpu::Extent2D ScaledBy(gpu::Extent2D guest, Scale2 by) {
    return {std::max(ScaledBy(guest.width, by.x), 1u), std::max(ScaledBy(guest.height, by.y), 1u)};
  }
  // Guest pixels to host in a draw: scaled, then offset (the HUD's 16:9 box).
  struct Mapping {
    Scale2 scale;
    float offset[2] = {0.0f, 0.0f};
    float X(float guest) const { return guest * scale.x + offset[0]; }
    float Y(float guest) const { return guest * scale.y + offset[1]; }
    int32_t RoundX(int32_t guest) const { return int32_t(std::lround(X(float(guest)))); }
    int32_t RoundY(int32_t guest) const { return int32_t(std::lround(Y(float(guest)))); }
  };
  // What DrawMapping goes by, at another aspect.
  struct DrawShape {
    bool samples_wide = false;  // a texture of the 3D view's shape (ResolvedWide)
    bool textured = false;
    bool screen_space = false;  // a screen-space vertex shader, or pixel coordinates
    bool ui_library = false;    // the UI library's quads and texts (the HUD, the screens)
    bool full_frame = false;    // inline vertices covering the whole frame
    bool has_center = false;    // inline vertices: their middle, guest pixels
    float center_x = 0.0f, center_y = 0.0f;
  };
  // Below 16:9 in races: the HUD goes to the frame's
  // edges: its top third to the top, its bottom third to the bottom, and the
  // middle third's sides to the nearer edge (the minimap's name under it).
  // What's in the middle across (a countdown, a message) stays. Not on a
  // screen drawn over the race (a loading screen: `screen_frame`).
  bool anchor_hud = false;
  // This frame has a full-frame UI draw (a loading screen's backdrop).
  bool screen_frame = false;
  void AnchorToEdge(Mapping& mapping, const DrawShape& shape, float guest_width,
                    float guest_height) const {
    if (!anchor_hud || boxed || screen_frame || !shape.has_center || mapping.offset[1] <= 0.0f) {
      return;
    }
    bool up = shape.center_y < guest_height / 3.0f;
    bool down = shape.center_y > guest_height * 2.0f / 3.0f;
    if (!up && !down && std::abs(shape.center_x - guest_width * 0.5f) > guest_width / 8.0f) {
      up = shape.center_y < guest_height * 0.5f;
      down = !up;
    }
    if (up) {
      mapping.offset[1] = 0.0f;
    } else if (down) {
      mapping.offset[1] *= 2.0f;
    }
  }
  DrawShape ShapeOf(const DrawCall& call, const TranslatedShader* vertex,
                    const TranslatedShader* pixel) const;
  // How a draw into `target` is placed: by the target's scale, or for the
  // HUD and screens in a frame-sized target the 16:9 box. A draw sampling a
  // stretched texture (the 3D view, the frame) and a full-frame fade are
  // stretched with the frame; a screen-space picture in a stretched 3D target
  // (a backdrop, the bumper view's mirror) keeps its shape in its middle.
  Mapping DrawMapping(const Target& target, const DrawShape& shape) const;
  // Below 16:9 outside races (the menus, the parking area): the frame is drawn
  // 16:9 in its middle, letterboxed (`boxed`, set at each draw). The 3D view
  // and frame-sized targets are drawn at one scale then, from their corner.
  bool boxed = false;
  Scale2 BoxedOr(const Target& target) const {
    if (!boxed) {
      return target.scale;
    }
    if (IsMainViewSurface(target.surface)) {
      return main_view_boxed_scale;
    }
    return target.screen ? Scale2{ui_scale, ui_scale} : target.scale;
  }
  Scale2 main_view_boxed_scale;
  // At another aspect, a frame with nothing of the 3D view's shape drawn
  // (the menus' screens, loading): black outside the 16:9 box, as the game
  // only draws inside it. `extent`: the frame's host pixels.
  void ClearOutsideHud(gpu::CommandList* commands, Target& target, gpu::Extent2D extent);
  bool UiTarget(const Target& target) const {
    return aspect != 1.0f && target.screen && !target.depth &&
           (target.samples == gpu::SampleCount::k1 || &target == last_front);
  }
  static bool IsMainViewSurface(const Surface& surface) {
    return surface.pitch == kMainViewPitch && surface.msaa == 1;
  }
  // What's shown and the main view's drawn part, scaled.
  gpu::Extent2D shown_extent{kShownWidth, kShownHeight};
  gpu::Extent2D main_view_extent{kMainViewWidth, kMainViewHeight};

  // Mirrors of guest physical memory at the same offsets: the shaders'
  // storage buffer (set 0) and the index buffer. The driver won't import
  // guest memory (a shared memory-file mapping), so draws' index and vertex
  // ranges are copied in once a frame. One per frame in flight, so copies
  // don't overwrite vertices the GPU is still drawing.
  struct GuestMirror {
    gpu::Buffer* buffer = nullptr;  // host-visible: the CPU writes here
    uint8_t* mapped = nullptr;
    // With device_mirror: the copy in GPU memory that draws read, updated
    // from `buffer` by copies at the start of each frame's submission (the
    // texture uploads' list) for the ranges written since (`dirty`).
    gpu::Buffer* device = nullptr;
    std::vector<std::pair<uint64_t, uint64_t>> dirty;  // [start, end)
    gpu::BindingSet* set = nullptr;
    // address << 32 | size: Buffers_Sequence when copied.
    std::unordered_map<uint64_t, uint64_t> copied;
    // What draws bind.
    gpu::Buffer* drawn() const { return device ? device : buffer; }
    // Every CPU write into `mapped` goes through here.
    void Written(uint64_t start, uint64_t size) {
      if (!device || !size) {
        return;
      }
      if (!dirty.empty() && start >= dirty.back().first && start <= dirty.back().second) {
        dirty.back().second = std::max(dirty.back().second, start + size);
      } else {
        dirty.emplace_back(start, start + size);
      }
    }
  };
  std::vector<GuestMirror> mirrors;
  // With mirror_by_tick (two mirrors): draws read the front mirror, swapped
  // only as a logic pass's list starts replaying; memcpy's writes go at frame
  // starts to the other mirror, which no frame in flight reads. Inline
  // vertices get a part of their region per frame slot.
  bool mirror_by_tick = false, mirror_to_both = false;
  uint8_t* guest_base = nullptr;
  uint32_t front_mirror = 0;
  std::vector<std::pair<uint32_t, uint32_t>> mirror_pending[2], mirror_taken;
  // Writes the front mirror hasn't had, sorted by start (for diagnostics).
  std::vector<std::pair<uint32_t, uint32_t>> front_missing;
  uint32_t front_missing_longest = 0;
  struct MirrorByTickStats {
    uint64_t frames = 0, swaps = 0, writes = 0, bytes = 0;
    uint64_t stale[2] = {}, stale_bytes[2] = {};  // [render-only list]
    uint64_t stale_lines = 200;
  } by_tick;
  GuestMirror& draw_mirror() { return mirrors[mirror_by_tick ? front_mirror : frame]; }
  // Whether draws pass their ranges to Mirror: always, except with
  // mirror_by_tick and no mirror diagnostics.
  bool MirrorPerDraw() const {
    return !mirror_by_tick || check_mirror || check_mirror_frames || check_late_writes ||
           check_clobbers || verify_mirror || log_index_ranges ||
           Buffers_Logging() || Buffers_LogPhysicalWrites();
  }
  uint32_t inline_slot_size() const {
    return mirror_by_tick ? kInlineVerticesSize / frames_in_flight : kInlineVerticesSize;
  }
  void MirrorByTickFrameStart(uint8_t* base);
  // device_mirror: the frame's copies into the GPU-memory mirrors, recorded
  // into `uploads` (submitted before the frame), and a barrier after them.
  void CopyMirrorsToDevice(gpu::CommandList* uploads);
  uint64_t device_mirror_bytes = 0, device_mirror_copies = 0;  // since last logged
  std::vector<gpu::BufferCopy> mirror_copies;  // CopyMirrorsToDevice's
  std::unordered_set<uint64_t> mirrored;  // address << 32 | size, this frame
  uint32_t inline_offset = 0;  // this frame's inline vertices so far
  uint32_t fan_slot_size() const {
    return mirror_by_tick ? kFanIndicesSize / frames_in_flight : kFanIndicesSize;
  }
  uint32_t fan_offset = 0;  // this frame's fans as lists so far
  // A triangle fan's `count` indices (at `index_address`, or 0..count-1 for
  // inline vertices) as a list in the mirror, restarts ending a fan. Sets
  // `start` and the type; returns the index count, 0 if it doesn't fit.
  uint32_t FanToList(uint8_t* base, bool inline_vertices, bool index_32bit,
                     uint32_t index_address, uint32_t count, bool restart, uint64_t& start,
                     gpu::IndexType& type);
  // check_mirror: each range's hash when copied, to find ranges that change
  // within a frame.
  bool check_mirror = false;
  // watch_draws: each main view draw's inputs, to log what changes between
  // frames when the camera stands still.
  bool watch_draws = false;
  // The draw ID pass (record_draws): each main view draw redrawn after the
  // frame, writing its recorded_draws number into an R32_UINT image.
  struct IdDraw {
    uint32_t number;
    gpu::Shader* vertex;
    gpu::PipelineLayout* layout;
    gpu::BindingSet* sets[4];
    uint32_t offsets[5];
    gpu::Viewport viewport;
    gpu::Rect2D scissor;
    uint64_t index_offset;
    gpu::IndexType index_type;
    uint32_t index_count;
    PipelineKey key;
    float bias_constant, bias_slope;
  };
  std::vector<IdDraw> id_draws;
  std::unordered_map<gpu::PipelineLayout*, gpu::PipelineLayout*> id_layouts;
  std::unordered_map<PipelineKey, gpu::Pipeline*, PipelineKeyHash> id_pipelines;
  gpu::Shader* id_pixel = nullptr;
  Image id_image, id_depth;
  bool id_drawn = false;  // this frame, for the dump
  // The first 3D view drawn this frame (race, garage, shops or parking
  // area), and its drawn part. The images are the shown extent.
  const Target* id_target = nullptr;
  gpu::Extent2D id_extent{};
  gpu::Pipeline* GetIdPipeline(const IdDraw& draw);
  void DrawIds(gpu::CommandList* commands);
  // --shader_id_view: the ID pass every frame with IDs from shader hashes (or
  // draws), drawn over the frame in each ID's color. The legend: this frame's
  // IDs, and the last frame's for the overlay.
  int32_t id_view = 0;
  uint32_t id_view_draw = 0;  // draws given an ID this frame
  std::vector<Passes::ShaderIdEntry> id_legend_frame, id_legend;
  std::unordered_map<uint32_t, size_t> id_legend_index;
  // This frame's materials by pixel shader and texture addresses, and each
  // one's ID (its name's hash).
  std::unordered_map<uint64_t, std::pair<material_names::Material, uint32_t>> id_materials;
  const std::pair<material_names::Material, uint32_t>& MaterialOf(uint8_t* base,
                                                                   const TranslatedShader* pixel);
  gpu::BindingLayout* id_view_set_layout = nullptr;
  gpu::PipelineLayout* id_view_layout = nullptr;
  gpu::BindingPool* id_view_pool = nullptr;
  gpu::BindingSet* id_view_set = nullptr;
  gpu::Shader* id_view_pixel = nullptr;
  bool id_view_failed = false;
  std::map<std::pair<gpu::Format, gpu::SampleCount>, gpu::Pipeline*> id_view_pipelines;
  bool CreateIdImages();
  bool CreateIdViewResources();
  void DrawShaderIdView(gpu::CommandList* commands, Target& target, gpu::Extent2D extent);
  uint64_t watch_pixel_shader = 0;  // only its draws, if set
  bool hide_cubes = false;
  uint64_t mismatched_seen = 0;
  std::unordered_set<std::string> mismatch_lines;
  bool no_index_clamp = false;  // debugging aid
  // Pixel shaders given PsParamGen (a bit per interpolator), and each one's
  // interpolator masks (bits 16-31: with SQ_PROGRAM_CNTL's param_gen set).
  std::map<uint64_t, uint32_t> param_gen_by_shader;
  std::map<uint64_t, uint64_t> interpolators_by_shader;  // placeholders for cube maps (debugging aid)
  // The two maps above are only logged, and cost two shader hashes a draw.
  bool collect_interfaces = true;
  struct WatchedDraw {
    uint64_t frame = 0;
    std::vector<uint32_t> system, vertex_floats, pixel_floats, bool_loop, fetch;
    std::string key;
  };
  std::map<std::tuple<uint64_t, uint64_t, uint32_t, uint32_t, uint32_t>, WatchedDraw> watched;
  std::map<std::tuple<uint64_t, uint64_t, uint32_t, uint32_t>, uint32_t> watched_this_frame;
  uint64_t watched_changes = 0, watched_draws = 0;
  std::vector<std::string> watch_lines;
  void WatchDraw(const TranslatedShader* vertex, const TranslatedShader* pixel,
                 uint32_t index_address, uint32_t primitive_count, const PipelineKey& key,
                 const uint32_t* system, const uint32_t* vertex_floats,
                 const uint32_t* pixel_floats, const uint32_t* bool_loop, const uint32_t* fetch);
  std::unordered_map<uint64_t, uint64_t> mirrored_hashes;
  // check_mirror_frames: each range's hash when last copied, and how often
  // it changed since the last log.
  bool check_mirror_frames = false;
  // Debugging aids: copy every range every frame; compare ranges not copied
  // with guest memory.
  bool copy_all = false, verify_mirror = false;
  // Don't record state calls that repeat what the command buffer holds.
  bool skip_repeated_state = true;
  // check_late_writes: this frame's copied ranges and hashes, to find ranges
  // written after we copied them.
  bool check_late_writes = false;
  struct CopiedRange {
    uint32_t address, size;
    uint64_t hash;
    bool index;
    uint64_t vertex_shader;
  };
  std::vector<CopiedRange> copied_ranges;
  uint64_t current_vertex_shader = 0, current_pixel_shader = 0;
  uint32_t vertex_shader_patches = 0;  // g_vertex_shader_patches at the last draw
  std::vector<std::string> declaration_lines;
  // check_clobbers: this frame's copied ranges by start, to find copies that
  // change bytes an earlier draw's copy put in the mirror (the GPU draws the
  // whole frame after its copies, so that draw gets the new bytes). Counted
  // per pair of shaders, earlier draw's first.
  bool check_clobbers = false;
  struct ClobberRange {
    uint32_t end;
    bool index;
    uint64_t vertex_shader, pixel_shader;
  };
  std::multimap<uint32_t, ClobberRange> clobber_ranges;
  uint32_t clobber_longest = 0;
  uint64_t clobbers = 0, clobbered_bytes = 0, clobber_copies = 0;
  std::map<std::array<uint64_t, 4>, uint64_t> clobbers_by_shaders;
  std::string clobber_sample;
  uint8_t* last_base = nullptr;
  uint64_t late_written = 0, late_checked = 0;
  std::map<uint64_t, uint64_t> late_by_shader;  // vertex shader: count
  std::string late_sample;
  struct RangeHistory {
    uint64_t hash;
    uint32_t changes;
    bool index;
  };
  std::unordered_map<uint64_t, RangeHistory> range_history;
  // check_mirror_frames, per frame: bytes copied that differ from the last
  // copy, bytes never copied before, and what copying only each draw's
  // lowest to highest vertex would copy.
  uint64_t mirror_frames = 0, mirror_changed_bytes = 0, mirror_new_bytes = 0,
           mirror_vertex_bytes = 0, used_vertex_bytes = 0;
  std::unordered_set<uint64_t> used_mirrored;
  IndexRangeCache index_cache;
  bool cache_index_ranges = true;
  // DrawIndexRange's Buffers_NewestWrite answer (kNewestUnknown if it didn't
  // ask), for Mirror.
  uint64_t draw_index_newest = kNewestUnknown;
  // IndexRange's result, from index_cache when it holds.
  std::pair<uint32_t, uint32_t> DrawIndexRange(uint8_t* base, uint32_t address, uint32_t count,
                                               bool index_32bit, uint32_t endian,
                                               bool skip_restart);
  // log_index_ranges: each draw's index range as last scanned, to see how
  // often a scan could be reused and whether it would match.
  bool log_index_ranges = false;
  struct IndexRangeSeen {
    uint64_t sequence;  // Buffers_Sequence when scanned
    uint32_t low, high;
    uint64_t frame;  // mirror_frames when last seen
  };
  std::unordered_map<uint64_t, IndexRangeSeen> index_ranges_seen;
  struct IndexRangeCounts {
    uint64_t frames = 0, scans = 0, indices = 0, first = 0, same_frame = 0, written = 0,
             unchanged = 0, unchanged_indices = 0, mismatched = 0, distinct = 0,
             mirror_calls = 0, mirror_repeats = 0, newest_asked = 0, nothing_taken = 0,
             writes = 0;
    uint64_t frame_sequence = 0;  // Buffers_Sequence at the frame's start
    uint32_t mismatch_sample[6] = {};  // address, count, cached low/high, scanned low/high
  } index_range_counts;
  void CountIndexRange(uint32_t address, uint32_t count, bool index_32bit, uint32_t endian,
                       bool skip_restart, uint32_t low, uint32_t high);
  // log_texture_bindings: how much texture binding repeats (see
  // TakeTextureBindings).
  bool log_texture_bindings = false;
  struct TextureBindingCounts {
    uint64_t frames = 0, draws = 0, draws_textured = 0, draws_same = 0, draws_same_words = 0,
             vertex_same = 0, pixel_same = 0, views = 0, view_same_slot = 0,
             view_same_slot_words = 0, view_seen = 0, samplers = 0, sampler_same_slot = 0,
             sampler_seen = 0, sets = 0, sets_found = 0;
    uint64_t generation = 0;  // the texture cache's when last taken
  } binding_counts;
  struct LastBinding {
    uint32_t words[10];  // the fetch constant, then the view type or overrides
    uint64_t generation;
    bool valid;
  };
  LastBinding last_view[32] = {}, last_sampler[32] = {};
  std::unordered_map<uint64_t, uint64_t> views_seen;  // by key hash: generation
  std::unordered_set<uint64_t> samplers_seen;
  struct LastDraw {
    const TranslatedShader* vertex = nullptr;
    const TranslatedShader* pixel = nullptr;
    uint64_t generation = 0;
    uint32_t fetch[192] = {};
    bool valid = false;
  } last_draw;
  void CountBinding(bool view, uint32_t slot, const uint32_t* fetch, const uint32_t extra[4]);
  void CountDrawBindings(const TranslatedShader* vertex, const TranslatedShader* pixel);
  // log_shader_lookups: how much of the shader lookup repeats, and keys
  // whose microcode now hashes differently (stale), split by whether a
  // g_vertex_shader_patches patch came between (see TakeShaderLookups).
  bool log_shader_lookups = false;
  struct ShaderKey {
    uint32_t object, microcode, size, patched_for, declaration_id, copy;
  };
  struct ShaderSeen {
    uint64_t hash;
    uint32_t patches;  // g_vertex_shader_patches when last seen
  };
  std::unordered_map<uint64_t, ShaderSeen> shaders_seen[2];  // by key hash; vertex, pixel
  std::unordered_set<uint64_t> lookups_seen;  // whole lookups' key hashes
  struct ShaderLookupCounts {
    uint64_t frames = 0, draws = 0, copies = 0, lookup_same = 0, lookup_seen = 0;
    uint64_t same[2] = {}, seen[2] = {}, stale[2] = {}, stale_patched[2] = {};
    ShaderKey stale_sample[2] = {};
    uint64_t stale_hashes[2][2] = {};  // the sample's hash before and now
    uint32_t patches = 0;  // g_vertex_shader_patches when last taken
  } lookup_counts;
  struct LastLookup {
    uint64_t key[2], lookup;
    bool valid;
  } last_lookup = {};
  void CountShaderLookup(const ShaderKey keys[2], const uint64_t hashes[2],
                         uint32_t program_control, uint32_t context_misc, bool point,
                         bool rectangle_list);
  void LogGlow();
  // The glow on frames without a tick: the game copies the cross-faded glow
  // into its history texture only on ticks, so on render-only frames the star
  // blurs after it would read the last tick's glow. After a render-only
  // frame's cross-fade the glow is copied into the history for that frame;
  // the tick's history is saved first and put back at the frame's end, so it
  // still advances once a tick.
  struct GlowHistory {
    bool pending = false;  // the draw in progress was the cross-fade
    uint32_t fetch[6] = {};  // the history's fetch constant
    uint32_t target = 0;     // the cross-fade's render target object
    uint32_t flags = 0xF4000000u;  // the ticks' history resolve (exponent bias -3)
    bool ours = false;             // the resolve in progress is this one
    gpu::Texture* image = nullptr;  // the history's image, while it holds this frame's
    Scale2 scale;                   // its scale
    Image saved;                    // its tick contents
    gpu::Extent2D extent{};
    gpu::Format format{};
  } glow_history;
  void UpdateGlowHistory(gpu::CommandList* commands, uint8_t* base);
  void RestoreGlowHistory(gpu::CommandList* commands);
  // Between the history (kept in kShaderRead) and the saved copy (kept in
  // kCopyDest): saved into the copy, or put back from it.
  void CopyGlowHistory(gpu::CommandList* commands, gpu::Texture* history, gpu::Texture* saved,
                       gpu::Extent2D extent, bool put_back);
  // Tick replay (on): resolve destinations the tick frame read before it
  // wrote them (feedback: last frame's picture for the nitrous blur, eye
  // adaptation, the glow's history). A frame between steps the effect once
  // from the tick's result (the frame shown before it), then puts the tick's
  // result back at its end, so the history still steps once a tick and is
  // never older than the last frame shown (starting from the tick's own
  // input showed a tick-old picture, lights a tick behind, every frame
  // between).
  struct Feedback {
    std::array<uint32_t, 6> fetch{};
    Scale2 scale;
    gpu::Texture* image = nullptr;  // the destination's image when noted
    gpu::Extent2D extent{};
    gpu::Format format{};
    Image output;              // the tick's result, put back after a frame between
    bool output_made = false;  // output holds contents (its layout is kShaderRead)
    bool started = false;      // this frame between saved the tick's result
  };
  std::unordered_map<uint32_t, Feedback> feedback;  // by page
  std::vector<uint32_t> feedback_recording, feedback_run;  // pages
  std::unordered_set<uint32_t> sampled_pages;  // read by this tick frame's draws so far
  static uint32_t PageOf(const uint32_t fetch[6]) { return (fetch[1] >> 12) & 0x1FFFFu; }
  void NoteFeedback(const uint32_t fetch[6], Scale2 scale,
                    const TextureCache::ResolveDestination& dest);
  void BeginFeedback(gpu::CommandList* commands);
  void EndFeedback(gpu::CommandList* commands);
  // A whole-image copy between two kShaderRead images (`to` from undefined
  // when `to_fresh`).
  void CopyWhole(gpu::CommandList* commands, gpu::Texture* from, gpu::Texture* to, bool to_fresh,
                 gpu::Extent2D extent);
  // Debugging aids: skip this pixel shader's draws; record_draws describes
  // each draw in a dump.
  uint64_t skip_pixel_shader = 0;
  bool skip_motion_blur = false;  // --motion_blur=false
  bool hide_hud = false;          // the debug camera's H
  // The screens aren't drawn at their own 1280x720 (set in Init).
  bool menu_texture_filtering = false;
  bool record_draws = false;
  // log_glow: per frame, the kGlowCrossFade draws and the texture they
  // read, and 256x144 resolves without a clear (the history written back);
  // logged once a second.
  bool log_glow = false;
  struct GlowFrame {
    uint32_t cross_fades = 0, history_resolves = 0, cross_fade_texture = 0,
             history_address = 0;
    std::vector<uint32_t> addresses;  // the 256x144 resolves without a clear
    std::string constants;  // the cross-fade's pixel float constants
  } glow_frame;
  std::array<std::string, 2> glow_addresses;  // an example frame's, by kind
  std::array<std::string, 2> glow_constants;  // the last cross-fade's, by kind
  struct GlowCounts {
    uint64_t frames = 0, cross_fades = 0, history_resolves = 0, reads_history = 0;
  };
  std::array<GlowCounts, 2> glow_counts{};  // render-only, logic
  std::string glow_pattern;
  std::chrono::steady_clock::time_point glow_last_log{};
  frame_dump::Frame dump_frame;  // record_draws
  // Tick replay: the frame recorded, the tick's kept (renderer/kept_frame.h).
  FrameKeeper keeper;
  SubtickCheck subtick_check;  // --log_subtick (tick replay off)
  // Tick replay (on): what each entry of a tick's frame read, so the frames
  // between ticks run it again (DrawKept): draws with their device words,
  // the registers changed since the last draw and inline vertices; the other
  // entries with their arguments decoded.
  struct KeptEntry {
    KeptEventKind kind = KeptEventKind::kDraw;
    uint32_t device = 0;
    uint32_t words = 0;  // first of kKeptDeviceWordCount in KeptRun::words
    uint32_t deltas_first = 0, deltas_count = 0;
    int32_t draw = -1;         // the keeper's draw (none: not drawn)
    int32_t vertex_copy = -1;  // the library's patched vertex shader then
    int32_t vertex_snapshot = -1;  // the object's microcode as patched in place then
    DrawCall call{};
    uint32_t bytes_first = 0, bytes_count = 0;  // inline vertices
    std::array<uint32_t, 20> args{};
    // A resolve's destination texture's fetch constant as the tick read it.
    bool destination_kept = false;
    std::array<uint32_t, 6> destination_fetch{};
    // The objects' words the tick read (kKeptObjectOffsets) and, for a draw,
    // the shaders it resolved: frames between never read shader objects,
    // declarations or microcode (the game frees, reuses and patches them).
    std::array<uint32_t, 6> object_words{};
    bool shaders_kept = false;
    ShaderLookup shaders;
  };
  struct KeptRun {
    bool valid = false;
    uint64_t frame_serial = 0;
    uint32_t mirror = 0;          // the front mirror it read
    std::vector<uint32_t> start;  // kept_registers at the frame's start
    std::vector<KeptEntry> entries;
    std::vector<uint32_t> words;
    std::vector<std::pair<uint32_t, uint32_t>> deltas;  // kept_registers index, value
    std::vector<uint8_t> bytes;
    std::vector<LoadedVertexShader> vertex_copies;
    std::vector<LoadedVertexShader> vertex_snapshots;
    std::unordered_map<uint64_t, int32_t> snapshot_index;  // object << 32 | declaration id
    void Clear() {
      valid = false;
      start.clear();
      entries.clear();
      words.clear();
      deltas.clear();
      bytes.clear();
      vertex_copies.clear();
      vertex_snapshots.clear();
      snapshot_index.clear();
    }
  };
  KeptRun kept_recording, kept_run;
  bool kept_recording_on = false;  // this frame fills kept_recording
  bool drawing_kept = false;       // this frame runs kept_run
  LightLag light_lag;  // --tick_replay_light_lag_fix
  int32_t kept_shader_entry = -1;  // the tick's entry whose draw is running
  const KeptEntry* kept_draw_entry = nullptr;  // the kept draw running again
  // --log_tick_replay: where frames between took their shaders and objects.
  struct KeptSourceCounts {
    uint64_t draws = 0, shaders_recorded = 0, shaders_missing = 0, objects_changed = 0;
  } kept_source_counts;
  std::chrono::steady_clock::time_point kept_source_since{};
  std::vector<uint32_t> kept_registers;  // every register ReadState writes
  std::vector<uint32_t> kept_shadow;     // their values at the last entry recorded
  // A kept draw run again: its float constants, packed as Draw packs them.
  const float* kept_constants[2] = {};
  uint32_t kept_constant_count[2] = {};
  std::vector<float> kept_vertex, kept_pixel;
  std::vector<uint8_t> kept_inline;
  // While a kept resolve runs again: its destination's fetch constant as the
  // tick read it. The game may point the texture object elsewhere since (a
  // texture it swaps each tick), while the draws sample the tick's.
  const uint32_t* kept_destination_fetch = nullptr;
  uint32_t DestinationWord(uint8_t* base, uint32_t destination, uint32_t k) const {
    return kept_destination_fetch ? kept_destination_fetch[k]
                                  : guest::LoadU32(base, destination + 28 + 4 * k);
  }
  void KeepDestination(KeptEntry& entry, uint8_t* base, uint32_t destination) {
    if (destination) {
      entry.destination_kept = true;
      for (uint32_t k = 0; k < 6; k++) {
        entry.destination_fetch[k] = guest::LoadU32(base, destination + 28 + 4 * k);
      }
    }
  }
  KeptEntry& RecordKeptEntry(KeptEventKind kind, uint8_t* base, uint32_t device);
  void RecordKeptRegisters(KeptEntry& entry, uint8_t* base);
  // --log_tick_replay: what the frames between ticks did with their draws.
  struct KeptCounts {
    uint64_t frames = 0, draws = 0, world = 0, car = 0, camera_centered = 0, not_moved = 0,
             other_view = 0, other_target_moved = 0, car_other_target = 0, projector_car = 0,
             headlight_car = 0, headlight_scenery = 0, vertex_copies = 0,
             vertex_snapshots = 0, declaration_mismatches = 0, feedback = 0, glow_weights = 0,
             reflection_feedback = 0;
  } kept_counts;
  std::chrono::steady_clock::time_point kept_counts_since{};
  void LogKeptCounts();
  void LogKeptSources(uint8_t* base, const KeptRun& run);
  // --tick_replay_self_test: once a kept frame, a slice of its draws worked
  // out at the tick's own point and compared with what the tick frame drew,
  // from the entry after the last slice's.
  uint64_t self_test_serial = 0;
  size_t self_test_next = 0;
  void SelfTestKept(const KeptFrame& kept, const KeptRun& run, float amount);
  // --log_tick_replay's smoothness check: this frame between is captured
  // (KeptPatches_CaptureBetween), and the registers MoveNotedConstants
  // matched to the tick before's light notes, per draw.
  bool capture_between = false;
  std::vector<uint32_t> kept_behind;
  // The checks' time on frames between (self-test and capture), for the
  // timing line.
  std::chrono::steady_clock::duration check_time{}, check_most{};
  void DrawKeptEntry(gpu::CommandList* commands, uint8_t* base, const KeptFrame& kept,
                     const KeptEntry& entry, const KeptMotion& motion, float amount);
  // The entries other than draws, as recorded or run again.
  void ClearItem(gpu::CommandList* commands, uint8_t* base, uint32_t device, uint32_t flags,
                 uint32_t color, uint32_t z, uint32_t stencil);
  // fields, flags, rect (4), destination, point (2), level or slice, clear
  // color bytes, Z, stencil (command 25's item).
  void ResolveItem(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                   const uint32_t* fields);
  void BeginTilingWith(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                       uint32_t width, uint32_t height, float clear);
  void TiledResolveWith(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                        uint32_t flags, const int32_t* rect, uint32_t destination,
                        const int32_t* point, const float* clear_color, float clear_z,
                        uint32_t tile, uint32_t tiles);
  void FrontBufferResolveWith(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                              uint32_t size);
  // The pixel shaders drawn into the main view this frame and the last.
  std::vector<uint64_t> frame_pixel_shaders, last_pixel_shaders;

  // Targets by surface (color or depth, EDRAM base, pitch, samples, format),
  // and the bound ones.
  std::map<std::array<uint32_t, 7>, Target> targets;
  // GetTarget's last answer for color [0] and depth [1] (null: one that
  // couldn't be made); forgotten when targets are dropped.
  struct LastTarget {
    std::array<uint32_t, 7> key{};
    Target* target = nullptr;
    bool valid = false;
  } last_targets[2];
  Target* bound_color = nullptr;
  Target* bound_depth = nullptr;
  bool bound_normals = false;  // the color's normals target attached too
  gpu::Extent2D render_extent{};
  bool rendering = false;
  Target* main_view = nullptr;  // drawn into this frame
  // Resolved to the front buffer this frame, and the front buffer's size.
  Target* front = nullptr;
  Target* last_front = nullptr;  // in any frame so far
  gpu::Extent2D front_extent{};
  bool logged_front = false;
  std::unordered_set<uint64_t> logged_tilings, logged_tiled_resolves;

  // What's shown, and this frame's resolve destinations.
  Image shown;
  gpu::Layout shown_layout = gpu::Layout::kUndefined;
  // --xbox_gamma: a gamma table (xbox_gamma_table.h) applied to `shown` in
  // place (gamma.comp).
  const uint16_t* gamma_values = nullptr;
  gpu::Buffer* gamma_table = nullptr;
  gpu::BindingLayout* gamma_set_layout = nullptr;
  gpu::PipelineLayout* gamma_layout = nullptr;
  gpu::Pipeline* gamma_pipeline = nullptr;
  gpu::BindingPool* gamma_pool = nullptr;
  gpu::BindingSet* gamma_set = nullptr;
  bool gamma_ready = false;  // the table has been uploaded
  bool CreateGammaResources();
  void ApplyGamma(gpu::CommandList* commands);
  // --anti_aliasing=cmaa2 (generated_cmaa2.h) on the main view, before its
  // cmaa2_at-th color resolve of a frame.
  bool cmaa2 = false;
  // At the whole scene (kXeGtaoRaceResolve), before the post-processing.
  static constexpr uint32_t cmaa2_at = 2;
  // --cmaa2_threshold, taken each frame (Cmaa2 keeps pipelines per value).
  float cmaa2_threshold = 0.05f;
  uint32_t main_view_resolves = 0;  // this frame's, of the main view's color
  // GPU physical address the rear-view mirror (kMirrorPitch) is resolved to;
  // the side and interior mirrors sample it and take no AO.
  uint32_t mirror_texture = 0;
  std::unordered_set<uint32_t> logged_main_view_resolves;
  struct AaView;
  struct Cmaa2 {
    bool tried = false, ready = false, control_cleared = false;
    gpu::Extent2D extent{};
    // output starts as a copy of input: only changed pixels are written.
    // heads: the blend item list heads.
    Image input, output, edges, heads;
    gpu::Layout input_layout = gpu::Layout::kUndefined, output_layout = gpu::Layout::kUndefined,
                edges_layout = gpu::Layout::kUndefined, heads_layout = gpu::Layout::kUndefined;
    // Shape candidates, blend locations, blend items, control, indirect
    // dispatch arguments (bindings 3, 4, 5, 7, 8).
    std::array<gpu::Buffer*, 5> buffers{};
    gpu::BindingLayout* set_layout = nullptr;
    gpu::PipelineLayout* layout = nullptr;
    // Edges, dispatch arguments, process candidates, deferred apply: the
    // current threshold's, from by_threshold (by the float's bits).
    std::array<gpu::Pipeline*, 4> pipelines{};
    std::array<gpu::Shader*, 4> modules{};
    std::map<uint32_t, std::array<gpu::Pipeline*, 4>> by_threshold;
    uint32_t threshold_bits = 0;
    bool has_threshold = false;
    gpu::BindingPool* pool = nullptr;
    gpu::BindingSet* set = nullptr;
    // Writes output back into every sample of the main view.
    gpu::BindingSet* copy_set = nullptr;
  };
  bool CreateCmaa2Resources(AaView& v, const Target& main, gpu::Extent2D extent);
  // The pipelines for --cmaa2_threshold's value (made on first use).
  bool UseCmaa2Threshold(Cmaa2& c);
  void ApplyCmaa2(gpu::CommandList* commands, AaView& v, Target& main, gpu::Extent2D extent,
                  float exposure);
  // --anti_aliasing=fxaa (shaders/fxaa.frag), at the same resolve.
  bool fxaa = false;
  // --anti_aliasing=dlaa, fsr or xess, or --upscaler at a --render_scale
  // other than 100: that upscaler (upscaler.h) on the race view at
  // kXeGtaoRaceResolve and on the garage's view before its first tile is
  // resolved, with the draws before it jittered (a Halton 2,3 pattern) and
  // the depth and motion built for it. At 100% it keeps the view's size;
  // otherwise the view is drawn at upscale_ratio of it (its render-size
  // targets, render_res) and upscaled into the full-size target the rest of
  // the frame takes (`upscaled`).
  bool upscale = false;
  UpscalerKind upscaler_kind = UpscalerKind::kDlss;
  // 0 the view's own size (native), 1-4 quality, balanced, performance,
  // ultra performance; upscale_ratio the render size's share of each side.
  uint32_t upscale_quality = 0;
  float upscale_ratio = 1.0f;
  Scale2 main_view_render_scale;   // main_view_scale times upscale_ratio
  // This frame's view is upscaled already: its draws are no longer
  // jittered, and its targets are the full-size ones.
  bool upscaled = false;
  // The garage's view (and the menus' car views): the guest's 4x surfaces
  // drawn while tiling, outside races.
  bool IsGarageViewSurface(const Surface& surface) const {
    return tiling && surface.msaa == 2 && !Renderer_ReplayingInRace();
  }
  // Surfaces the upscaler's view is drawn into: the race's main view, the
  // garage's view.
  bool IsUpscaledSurface(const Surface& surface) const {
    return (IsMainViewSurface(surface) && Renderer_ReplayingInRace()) ||
           IsGarageViewSurface(surface);
  }
  float frame_ms = 16.7f;  // since the last frame (FSR)
  std::chrono::steady_clock::time_point last_frame_start{};
  uint32_t JitterPhases() const {
    return std::max(8u, uint32_t(std::lround(8.0f / (upscale_ratio * upscale_ratio))));
  }
  // A main view target's drawn part (1024x576 at its scale).
  gpu::Extent2D MainViewDrawn(const Target& t) const {
    const gpu::Extent2D drawn = ScaledBy(gpu::Extent2D{kMainViewWidth, kMainViewHeight}, t.scale);
    return {std::min(drawn.width, t.extent.width), std::min(drawn.height, t.extent.height)};
  }
  // Whether the upscaled views' draws now go to render-size targets.
  bool RenderSized() const { return upscale && !upscaled; }
  void SetUpscalerKind(UpscalerKind kind);
  void SetUpscaleRatio(float ratio);
  std::unique_ptr<Upscaler> upscaler;
  bool upscaler_tried = false;
  Image upscale_output;  // the 3D view's format, for unordered access
  gpu::Layout upscale_output_layout = gpu::Layout::kUndefined;
  gpu::Format upscale_output_format = gpu::Format::kUndefined;
  gpu::Extent2D upscale_extent{};
  // --aa_debug for any method, in two halves: where the anti-aliasing ran,
  // how much it changed each pixel into a mask (aa_debug.frag); after the
  // post-processing, the mask drawn in red over the view (aa_debug_show.frag),
  // so the bloom and the rest never read it. `before` (and its layout and
  // drawn part): the view before the anti-aliasing, single-sampled, already
  // tonemapped if `before_toned` (CMAA2's and FXAA's input); null for MSAA
  // alone (its samples against their average). `target`'s `extent` is after.
  void MakeAaMask(gpu::CommandList* commands, Image* before, gpu::Layout* before_layout,
                  gpu::Extent2D before_size, gpu::Extent2D before_extent, bool before_toned,
                  Target& target, gpu::Extent2D extent, float exposure);
  // The mask over `target`'s `extent` (the whole view, whatever its size),
  // once a frame: the race at its final color, else the front buffer.
  void ShowAaDebug(gpu::CommandList* commands, Target& target, gpu::Extent2D extent);
  struct AaDebug {
    bool tried = false, ready = false;
    gpu::BindingLayout* diff_set_layout = nullptr;
    gpu::PipelineLayout *diff_layout = nullptr, *show_layout = nullptr;
    gpu::Shader *diff_pixel = nullptr, *ms_pixel = nullptr, *show_pixel = nullptr;
    gpu::Sampler* linear = nullptr;
    std::vector<gpu::BindingPool*> pools;  // per frame in flight
    std::vector<uint64_t> pool_frames;     // frame_serial each was last reset in
    gpu::Pipeline *diff = nullptr, *ms = nullptr;
    std::map<std::pair<gpu::Format, gpu::SampleCount>, gpu::Pipeline*> show;
    Image mask;  // R16 float, the anti-aliased view's drawn size
    gpu::Layout layout = gpu::Layout::kUndefined;
    gpu::Extent2D extent{};
    uint64_t mask_frame = ~0ull, shown_frame = ~0ull;  // frame_serial
  } aa_debug_state;
  bool CreateAaDebugResources();
  // The view's MSAA resolved, the upscaler's input.
  Image upscale_input;
  gpu::Layout upscale_input_layout = gpu::Layout::kUndefined;
  gpu::Format upscale_input_format = gpu::Format::kUndefined;
  gpu::Extent2D upscale_input_extent{};
  bool MakeUpscaleImage(Image& image, gpu::Layout& layout, gpu::Extent2D& made,
                        gpu::Format& made_format, gpu::Extent2D extent, gpu::Format format);
  bool logged_upscale_skip = false;
  uint32_t jitter_index = 0;
  float jitter[2] = {};  // this frame's, in pixels (x right, y down)
  // Whether this frame's upscaled view draws are jittered (set at
  // BeginFrame): the upscaler ran last frame, so this one has its view too.
  bool jittered = false;
  uint64_t upscaled_frame = 0;  // frame_serial when the upscaler last ran
  // Whether `view` builds its depth and motion: for the AO, or the upscaler.
  bool MotionWanted(uint32_t view) const;
  bool aa_debug = false;
  struct Fxaa {
    bool tried = false, ready = false;
    gpu::Extent2D extent{};
    Image input;
    gpu::Layout input_layout = gpu::Layout::kUndefined;
    gpu::Sampler* sampler = nullptr;  // linear: FXAA reads between pixels
    gpu::BindingPool* pool = nullptr;
    gpu::BindingSet* set = nullptr;
    gpu::Shader* pixel = nullptr;
    gpu::Pipeline* pipeline = nullptr;
  };
  bool CreateFxaaResources(AaView& v, const Target& main, gpu::Extent2D extent);
  // The 3D view's last passes: --tone_mapping (shaders/tone_mapping.frag,
  // with exposure.comp for --auto_exposure), then --cas (shaders/cas.frag,
  // FidelityFX CAS), then with --hdr the HDR scene (hdr_tone.frag). The race's
  // main view at its resolve right after the game's final color (ps
  // C5EDA6DC536A2095; final_color_target); the menus' 3D view (garage,
  // parking area) before its first tile is resolved, after the AO and
  // anti-aliasing, its values taken at the resolve's exponent bias. The view
  // is resolved into `input`, tone mapped into `toned` (or straight back when
  // CAS is off), and sharpened back into the view's samples, so the frame
  // and HUD take it as the game's own.
  Target* final_color_target = nullptr;
  bool tone_mapping = false;  // --tone_mapping=gt7, taken each frame
  struct FinalPasses {
    bool tried = false, ready = false;
    gpu::Extent2D extent{};
    Image input, toned;
    gpu::Layout input_layout = gpu::Layout::kUndefined, toned_layout = gpu::Layout::kUndefined;
    gpu::Buffer* exposure = nullptr;  // exposure.comp's state (16 bytes)
    bool exposure_cleared = false;
    gpu::BindingLayout *tone_set_layout = nullptr, *exposure_set_layout = nullptr;
    gpu::PipelineLayout *tone_layout = nullptr, *exposure_layout = nullptr;
    gpu::BindingPool* pool = nullptr;
    // input or toned for CAS; input and the exposure for both.
    gpu::BindingSet *cas_input_set = nullptr, *cas_toned_set = nullptr;
    gpu::BindingSet *tone_set = nullptr, *exposure_set = nullptr;
    gpu::Pipeline* cas_pipeline = nullptr;            // into the view's samples
    gpu::Pipeline* tone_into_view = nullptr;          // into the view's samples
    gpu::Pipeline* tone_into_toned = nullptr;         // into `toned`
    gpu::Pipeline* exposure_pipeline = nullptr;
    std::chrono::steady_clock::time_point last_exposure{};
    // --hdr: the scene tone mapped for the display (`scene`) and the SDR
    // result kept (`sdr`, the view's stored values, `sdr_scale` to the
    // game's), with hdr_gain.frag's set over them.
    bool hdr_tried = false, hdr_ready = false;
    gpu::Format sdr_format = gpu::Format::kUndefined;  // the view's
    Image scene, sdr;
    gpu::Layout scene_layout = gpu::Layout::kUndefined, sdr_layout = gpu::Layout::kUndefined;
    gpu::PipelineLayout* hdr_tone_layout = nullptr;
    gpu::Pipeline* hdr_tone = nullptr;
    gpu::BindingPool* hdr_pool = nullptr;
    gpu::BindingSet* gain_set = nullptr;
    float sdr_scale = 1.0f;
  };
  FinalPasses final_passes;  // the race's main view
  // The menus' 3D views' passes, one per target (targets are never freed).
  std::map<const Target*, FinalPasses> tiled_final;
  bool CreateFinalPasses(FinalPasses& f, const Target& main, gpu::Extent2D extent);
  void FreeFinalPasses(FinalPasses& f);
  // --hdr (the swapchain scRGB): at the end of the frame a gain over the
  // frame where it still shows this frame's 3D view (hdr_gain.frag, before
  // the Xbox gamma, from the view's FinalPasses), and the frame to scRGB at
  // the paper white times the gain (hdr_encode.frag, into `out`, what's
  // shown). Where no view is shown (menus, movies) everything at paper white.
  struct Hdr {
    bool on = false;
    float display_peak = 0.0f;  // the presenter's, 0 unknown
    bool shared_tried = false, shared_ready = false, out_tried = false, out_ready = false;
    Image gain, out;
    gpu::Layout gain_layout = gpu::Layout::kUndefined, out_layout = gpu::Layout::kUndefined;
    gpu::BindingLayout *gain_set_layout = nullptr, *encode_set_layout = nullptr;
    gpu::PipelineLayout *gain_layout_ = nullptr, *encode_layout = nullptr;
    gpu::Pipeline *gain_pipeline = nullptr, *encode = nullptr;
    gpu::BindingPool* out_pool = nullptr;
    gpu::BindingSet* encode_set = nullptr;
    gpu::Sampler* linear = nullptr;
    gpu::Shader* tone_pixel = nullptr;
    const FinalPasses* scene = nullptr;  // this frame's view, at scene_frame
    uint64_t scene_frame = ~0ull;        // frame_serial
  } hdr;
  // --display_angle: the frame for the window's turned displays
  // (display_angle.frag), into `out` at the window's size.
  struct DisplayAngle {
    bool tried = false, ready = false;
    Image out;
    gpu::Layout out_layout = gpu::Layout::kUndefined;
    gpu::Extent2D extent{};
    gpu::Format format = gpu::Format::kUndefined;
    gpu::BindingLayout* set_layout = nullptr;
    gpu::PipelineLayout* layout = nullptr;
    gpu::Pipeline* pipeline = nullptr;
    gpu::BindingPool* pool = nullptr;
    gpu::BindingSet* set = nullptr;  // the frame it reads
    gpu::Sampler* linear = nullptr;
    uint64_t frame = ~0ull;  // frame_serial it was drawn in
  } display_angle;
  bool CreateDisplayAngle(gpu::Extent2D window, gpu::Format format, Image& source);
  bool CreateHdrShared();
  bool CreateHdrScene(FinalPasses& f, gpu::Extent2D extent);
  bool CreateHdrOutput();
  void ApplyHdrScene(gpu::CommandList* commands, FinalPasses& f, Target& main,
                     gpu::Extent2D extent, float input_scale);
  void ApplyHdrOutput(gpu::CommandList* commands, gpu::Extent2D extent, bool before_gamma);
  // `input_scale`: the view's stored values to the game's (the menus' views'
  // resolve bias; 1 in races).
  void ApplyFinalPasses(gpu::CommandList* commands, FinalPasses& f, Target& main,
                        gpu::Extent2D extent, float input_scale);
  // Both passes' input and output (shaders/aa_in.frag, aa_out.frag): the main
  // view's samples tonemapped into 0..1 and averaged, and the result drawn
  // back with the tonemap undone.
  struct AaShared {
    bool tried = false, ready = false;
    gpu::BindingPool* pool = nullptr;
    gpu::BindingSet* main_set = nullptr;  // the main view, multisampled
    gpu::Shader *in_pixel = nullptr, *out_pixel = nullptr;
    gpu::Pipeline* in_pipeline = nullptr;   // into one sample
    gpu::Pipeline* out_pipeline = nullptr;  // into the main view's samples
  };
  // One view's anti-aliasing (sizes and sample counts differ). The race's
  // main view (pitch 1040, 2x MSAA, HDR at 8x) at its cmaa2_at-th color
  // resolve; the garage and menu car views (pitch 1280, 4x MSAA, tiled,
  // unscaled) before the first tile is resolved.
  struct AaView {
    const char* name = "";
    Cmaa2 cmaa;
    Fxaa fxaa;
    AaShared shared;
  };
  AaView race_aa{"main view"};
  // The tiled views', by target (targets are never freed).
  std::map<const Target*, AaView> tiled_aa;
  bool CreateAaShared(AaView& v, const Target& main);
  // The first pass's tonemapped input this time (for --aa_debug), or null.
  Image* aa_before = nullptr;
  // CMAA2, then FXAA, on `main`'s top-left `extent`, tonemapped into 0..1
  // after scaling by `exposure`.
  void ApplyAntiAliasing(gpu::CommandList* commands, AaView& v, Target& main, gpu::Extent2D extent,
                         float exposure);
  // --blur_frame_blend (shaders/frame_blend.frag), after the anti-aliasing: the
  // main view's frames from the last shutter (a time, so frame-rate
  // independent) are averaged from a ring and drawn back, away from the center.
  struct FrameBlend {
    static constexpr uint32_t kSamples = 16;  // ring layers: the most frames in a shutter
    float shutter = 1.0f / 30.0f;  // seconds
    float strength = 0.0f;  // the full blur's share (0-1): 0 off
    float inner = 0.3f, outer = 0.9f;
    bool tried = false, ready = false;
    gpu::Extent2D extent{};
    Image ring;  // a 2D array, a layer a rendered frame
    gpu::Layout ring_layout = gpu::Layout::kUndefined;
    gpu::BindingPool* pool = nullptr;
    gpu::BindingSet* set = nullptr;
    gpu::Shader* pixel = nullptr;
    gpu::Pipeline* pipeline = nullptr;
    uint32_t next = 0, count = 0;  // the next layer written; layers filled
    double stamp[kSamples] = {};    // when each layer was rendered (seconds)
    uint64_t last_frame = 0;        // frame_serial when it last ran
  } frame_blend;
  uint64_t frame_serial = 0;  // BeginFrame counts frames
  // The 3D views XeGTAO works on: the race's main view (pitch 1040, 2x MSAA),
  // the menus' 3D view (garage, shops, parking area: pitch 1280, 4x MSAA,
  // tiled), and the rear-view mirror.
  enum ViewKind : uint32_t { kRaceView, kMenuView, kMirrorView, kViewKinds };
  static constexpr const char* kViewNames[kViewKinds] = {"race view", "menu view",
                                                         "mirror view"};
  // The rear-view mirror in races (--ao_mirror): pitch 520, 4x MSAA,
  // 8_8_8_8, resolved at 512x128.
  static constexpr uint32_t kMirrorPitch = 520;
  static constexpr gpu::Extent2D kMirrorExtent{512, 128};
  // The game's other small buffers, by their EDRAM pitch (as frame dumps
  // show them): the light-space maps (1024x1024, one sample: the shadow
  // map's depth, a second depth map and a 1024x1024 color map); the
  // projected texture (512x512 8_8_8_8, sharing its depth with the motion
  // blur's 512x288 velocity); the paint reflection map (256x256, 4x MSAA).
  static constexpr uint32_t kLightMapPitch = 1040, kProjectedPitch = 560,
                            kReflectionPitch = 280;
  // --shadow_quality, --reflection_quality, --projected_texture_quality,
  // --mirror_quality, read at Init: a buffer's scale over its own size (1x,
  // 2x, 4x), or 0 for the resolution's (auto).
  struct BufferQualities {
    float light_maps = 0.0f, projected = 0.0f, reflection = 0.0f, mirror = 0.0f;
  } buffer_quality;
  float BufferQuality(const Surface& surface) const {
    if (surface.pitch == kLightMapPitch && surface.msaa == 0) {
      return buffer_quality.light_maps;
    }
    if (surface.pitch == kProjectedPitch && surface.msaa == 0) {
      return buffer_quality.projected;
    }
    if (surface.pitch == kReflectionPitch && surface.msaa == 2) {
      return buffer_quality.reflection;
    }
    if (surface.pitch == kMirrorPitch && surface.msaa == 2) {
      return buffer_quality.mirror;
    }
    return 0.0f;
  }
  // View, projection and view-projection (row-vector matrices), or null
  // where the view has none this frame.
  struct ViewCamera {
    const float* view = nullptr;
    const float* projection = nullptr;
    const float* view_projection = nullptr;
  };
  ViewCamera CameraOf(ViewKind view);
  // The list's camera, taken once a frame (Renderer_ReplayingCamera).
  ListCamera frame_camera;
  uint64_t frame_camera_serial = ~0ull;
  const ListCamera& FrameCamera();
  // --reset_effects_on_camera_cut: on a cut, the camera motion, XeGTAO's
  // history, the frame blend ring and the eye adaptation start again.
  uint64_t last_cut_serial = 0;
  bool has_cut_serial = false;
  bool camera_cut = false;
  bool CameraCutFrame() {
    FrameCamera();
    return camera_cut;
  }
  // Which view `color` is drawn as (kViewKinds: neither).
  ViewKind ViewOf(const Target& color);
  // XeGTAO's depth and motion (shaders/depth_motion.frag), once a frame per
  // 3D view where XeGTAO runs: depth, view distance and motion vectors from
  // this and last frame's camera, or a moving object's (ObjectMotion; none
  // across a cut), kept past the frame.
  struct DepthMotion {
    bool tried = false, ready = false;
    gpu::Extent2D extent{};
    Image depth, velocity;  // R32G32F (depth, view distance); R16G16F (UV per frame)
    Image upscale_depth;    // R32F (depth), for the upscaler
    gpu::Layout depth_layout = gpu::Layout::kUndefined;
    gpu::Layout velocity_layout = gpu::Layout::kUndefined;
    gpu::Layout upscale_depth_layout = gpu::Layout::kUndefined;
    // The object motion's IDs (R32G32_UINT: draw number, depth) and their
    // depth target, made on first use.
    Image ids, ids_depth;
    gpu::Layout ids_layout = gpu::Layout::kUndefined;
    gpu::Layout ids_depth_layout = gpu::Layout::kUndefined;
    bool ids_tried = false, ids_ready = false;
    uint64_t ids_frame = 0;  // frame_serial when last drawn
    gpu::BindingLayout* build_set_layout = nullptr;
    gpu::PipelineLayout* build_layout = nullptr;
    gpu::Shader *build_pixel = nullptr, *build_pixel_ms = nullptr;
    gpu::Pipeline *build_pipeline = nullptr, *build_pipeline_ms = nullptr;
    uint64_t built_frame = 0;  // frame_serial when last built
    // Last built frame's view-projection.
    float previous[16] = {};
    bool has_previous = false;
    // Last built frame's view and projection, for XeGTAO.
    float view[16] = {};
    float projection[16] = {};
    bool logged_no_camera = false, logged_no_depth = false, logged_extent = false;
    bool logged_singular = false, logged_no_set = false;
  };
  // The race view's color resolve XeGTAO runs at: the second, after the cars
  // (the first follows only the opaque scenery).
  static constexpr uint32_t kXeGtaoRaceResolve = 2;
  DepthMotion depth_motions[kViewKinds];
  bool CreateDepthMotionResources(DepthMotion& d, gpu::Extent2D extent);
  void BuildDepthMotion(gpu::CommandList* commands, uint8_t* base, uint32_t device, ViewKind view);
  // Object motion: each opaque draw of the race or menu view whose vertex
  // shader takes matWVPVS (c0-c3, as every model shader does) is matched to
  // last drawn frame's same draw: its mesh (vertex shader, vertex fetches,
  // indices) and, among draws of one mesh (wheels, the same car twice), the
  // nearest matrix. Its reprojection (this frame's matrix inverted, then
  // last frame's) goes in a buffer, and the draw is drawn again after the
  // scene into the view's ID target (shaders/object_ids.frag: its number and
  // depth). depth_motion.frag moves the pixel's point with its draw's
  // reprojection where that surface is the one seen. Static scenery's is
  // the camera's; a draw without a match keeps the camera's motion.
  struct ObjectDraw {
    uint32_t number;  // its reprojection's index this frame
    gpu::Shader* vertex;
    gpu::PipelineLayout* layout;
    gpu::BindingSet* sets[4];
    uint32_t offsets[5];
    gpu::Viewport viewport;
    gpu::Rect2D scissor;
    uint64_t index_offset;
    gpu::IndexType index_type;
    uint32_t index_count;
    PipelineKey key;
    float bias_constant, bias_slope;
  };
  struct ObjectMatrix {
    float matrix[16];
    bool matched = false;
  };
  // Reprojections a frame (64 bytes each).
  static constexpr uint32_t kMaxObjectDraws = 16384;
  struct ObjectMotion {
    gpu::Shader* pixel = nullptr;
    std::unordered_map<PipelineKey, gpu::Pipeline*, PipelineKeyHash> pipelines;
    std::vector<ObjectDraw> draws[kViewKinds];  // this frame's
    uint32_t numbers = 0;                       // reprojections written this frame
    // Per frame in flight: the reprojections (upload memory), and a pool for
    // depth_motion.frag's sets.
    std::vector<gpu::Buffer*> buffers;
    std::vector<gpu::BindingPool*> pools;
    bool made = false, failed = false;
    Image none;  // 1x1 R32G32_UINT for views without IDs
    gpu::Layout none_layout = gpu::Layout::kUndefined;
    // Each draw's matrix by view and mesh, this frame's and last frame's.
    std::unordered_map<uint64_t, std::vector<ObjectMatrix>> current, previous;
    uint64_t current_frame = 0;  // frame_serial of `current`
    // Counts since the last summary line (LogObjectMotion).
    struct Counts {
      uint64_t frames = 0, draws = 0, matched = 0, unmatched = 0, cut = 0, fresh = 0;
      uint64_t drawn = 0, not_drawn = 0, no_pipeline = 0, full = 0;
    } counts;
    uint32_t summaries = 0;
    bool logged_pipeline = false;
  } object_motion;
  bool MakeObjectMotion();
  void LogObjectMotion();
  void RecordObjectMotion(ViewKind view, const TranslatedShader& vertex, const uint32_t* fetch,
                          uint64_t index_address, bool index_32bit, uint32_t index_count,
                          const PipelineKey& key, gpu::BindingSet* const sets[4],
                          const uint32_t offsets[5], const gpu::Viewport& viewport,
                          const gpu::Rect2D& scissor, float bias_constant, float bias_slope);
  // Draws `view`'s object IDs at its depth and motion's extent; false if none.
  bool DrawObjectMotion(gpu::CommandList* commands, ViewKind view);
  // --ao (shaders/xegtao/, compiled by shaders/compile_xegtao.py), on each 3D
  // view after BuildDepthMotion and every 3D draw, before the anti-aliasing
  // and post-processing: applied as color * ao + light * (1 - ao). See
  // docs/renderer.md.
  struct XeGtao {
    bool enabled = false;
    int32_t quality = 2;  // 0 low, 1 medium, 2 high, 3 ultra
    int32_t denoise = 2;  // passes: 0 none (one pass still writes the final term), 3 soft
    float radius = 0.75f;  // view space, the game's units (meters)
    float strength = 1.0f;
    int32_t debug = 0;    // 0 off; shaders/xegtao/xegtao_debug.frag's modes
    float temporal = 0.05f;  // each frame's share of the history (1: none)
    // light: draws that only add light go to the light target so the AO
    // doesn't darken them. plane_bias (meters): samples this close over the
    // center's tangent plane don't occlude (compile_xegtao.py's patch), fading
    // in up to twice that. 0.1 clears the parking areas' road markings, 4-8 cm
    // over the ground (BUILD_CRS 1244, Yoyogi's mj_* decals).
    static constexpr bool light = true;
    static constexpr bool alpha_depth = true;
    static constexpr float plane_bias = 0.1f;
    // How far (relative) the history's view distance may be from the one this
    // point had last frame (the motion's .b) and still be the same point. Was
    // 0.15 against this frame's distance, which let the ground just uncovered
    // behind a car take the car's history (a trail at 60 fps).
    static constexpr float kHistoryDepthTolerance = 0.05f;
    bool tried = false, ready = false;
    gpu::Extent2D extent{};
    static constexpr uint32_t kDepthMips = XE_GTAO_DEPTH_MIP_LEVELS;
    // depth R32F (kDepthMips MIPs), normals R32UI (11_11_10), edges R32F,
    // ao R32UI (ping-ponged by denoise). All kept in GENERAL.
    Image depth, normals, edges, ao[2];
    // The AO's depth (R32F; shaders/xegtao/xegtao_depth.comp), read at binding 1
    // in place of the view's depth: with a normals target, its view distances
    // over it. Sets by the normals target's view (null: none).
    Image ao_depth;
    // R8, 1 where the AO isn't applied (mirror surfaces); read by the history pass.
    Image no_ao;
    gpu::BindingLayout* depth_set_layout = nullptr;
    gpu::PipelineLayout* depth_layout = nullptr;
    gpu::Pipeline *depth_pipeline = nullptr, *depth_pipeline_normals = nullptr,
                  *depth_pipeline_normals_ms = nullptr;
    gpu::BindingPool* depth_pool = nullptr;
    std::map<gpu::TextureView*, gpu::BindingSet*> depth_sets;
    // RGBA16F visibility, view distance, frames (xegtao_temporal.comp): read one,
    // write the other.
    Image history[2];
    uint32_t history_read = 0;
    uint64_t history_frame = 0;  // frame_serial when last written
    uint32_t noise_frame = 0;    // XeGTAO's NoiseIndex, with a history
    std::array<gpu::TextureView*, kDepthMips> depth_mip_views{};
    bool layouts_set = false;
    gpu::Sampler* sampler = nullptr;  // point, clamped, every MIP
    gpu::BindingLayout* set_layout = nullptr;
    gpu::PipelineLayout* layout = nullptr;
    gpu::BindingPool* pool = nullptr;
    // sets[i]: the denoise reads ao[i] and writes ao[1 - i]; the main pass
    // writes ao[0] in both.
    gpu::BindingSet* sets[2] = {};
    // The history pass: temporal_sets[i][j] reads ao[i] and history[j],
    // writes history[1 - j].
    gpu::BindingLayout* temporal_set_layout = nullptr;
    gpu::PipelineLayout* temporal_layout = nullptr;
    gpu::Pipeline* temporal_pipeline = nullptr;
    gpu::BindingSet* temporal_sets[2][2] = {};
    gpu::BindingSet* debug_sets[2] = {};  // history[i]
    // Prefilter, normals, main low/medium/high/ultra, denoise, last denoise.
    std::array<gpu::Pipeline*, 8> pipelines{};
    gpu::Shader *apply_pixel = nullptr, *debug_pixel = nullptr;
    gpu::BindingLayout* debug_set_layout = nullptr;
    gpu::PipelineLayout* debug_layout = nullptr;
    // Apply: by target format, samples and multisampled light target.
    std::map<std::tuple<gpu::Format, gpu::SampleCount, bool>, gpu::Pipeline*> apply_pipelines;
    std::map<std::pair<gpu::Format, gpu::SampleCount>, gpu::Pipeline*> debug_pipelines;
    uint32_t final_ao = 0;      // which ao[] the last frame ended in
    uint64_t applied_frame = 0;  // frame_serial when it last ran
    // --ao_method=cortao: CORTAO's prepass, main pass (one per quality: 4,
    // 8, 16, 32 samples) and filter, writing ao[0] then ao[1] in place of
    // XeGTAO's main pass and denoise (shaders/cortao/sbx_cortao_*.comp).
    static constexpr uint32_t kCortaoMips = 6;
    static constexpr float kCortaoRadius = 0.5f;  // its share of --ao_radius
    bool cortao_tried = false, cortao_ready = false, cortao_table_loaded = false;
    Image cortao_packed;  // R32UI, kCortaoMips MIPs: view z and a packed normal
    std::array<gpu::TextureView*, kCortaoMips> cortao_mip_views{};
    gpu::Buffer* cortao_table = nullptr;  // generated_cortao_tables.h
    gpu::Sampler* cortao_sampler = nullptr;  // point, clamped, every MIP
    gpu::BindingLayout *cortao_prepass_set_layout = nullptr, *cortao_main_set_layout = nullptr,
                       *cortao_filter_set_layout = nullptr;
    gpu::PipelineLayout *cortao_prepass_layout = nullptr, *cortao_main_layout = nullptr,
                        *cortao_filter_layout = nullptr;
    gpu::BindingPool* cortao_pool = nullptr;
    gpu::BindingSet *cortao_prepass_set = nullptr, *cortao_main_set = nullptr,
                    *cortao_filter_set = nullptr;
    gpu::Pipeline *cortao_prepass = nullptr, *cortao_filter = nullptr;
    std::array<gpu::Pipeline*, 4> cortao_main{};
    uint32_t cortao_seed = 0;
    bool logged_no_depth_motion = false;
    // Material normals merged over those from depth (xegtao_normals.comp);
    // a set by the normals target's view.
    static constexpr bool material_normals = true;
    gpu::BindingLayout* merge_set_layout = nullptr;
    gpu::PipelineLayout* merge_layout = nullptr;
    gpu::Pipeline *merge_pipeline = nullptr, *merge_pipeline_ms = nullptr;
    gpu::BindingPool* merge_pool = nullptr;
    std::map<gpu::TextureView*, gpu::BindingSet*> merge_sets;
    bool logged_normals = false;
    // xegtao_apply.frag: the history and the light target (or a black
    // texel), 4 bytes of push constants; sets by history and light target.
    gpu::BindingLayout* apply_set_layout = nullptr;
    gpu::PipelineLayout* apply_layout = nullptr;
    gpu::Shader* apply_pixel_ms = nullptr;
    gpu::BindingPool* apply_pool = nullptr;
    std::map<std::pair<uint32_t, gpu::TextureView*>, gpu::BindingSet*> apply_light_sets;
    // --ssgi (shaders/ssgi/): the view before the AO kept (`ssgi_radiance`),
    // a half-size bounce traced over the AO's depth and normals, its
    // history, then added after the AO.
    static constexpr float kSsgiRadius = 3.0f;  // meters
    // The physical amount; more only adds noise.
    static constexpr float kSsgiStrength = 1.0f;
    bool ssgi_tried = false, ssgi_ready = false, ssgi_layouts_set = false;
    Image ssgi_radiance, ssgi_bounce, ssgi_history[2];
    gpu::Layout ssgi_radiance_layout = gpu::Layout::kUndefined;
    gpu::Extent2D ssgi_half{};
    uint32_t ssgi_read = 0, ssgi_noise = 0;
    uint64_t ssgi_frame = 0;  // frame_serial when the history was last written
    gpu::Sampler* ssgi_linear = nullptr;
    gpu::BindingLayout *ssgi_trace_set_layout = nullptr, *ssgi_temporal_set_layout = nullptr,
                       *ssgi_apply_set_layout = nullptr;
    gpu::PipelineLayout *ssgi_trace_layout = nullptr, *ssgi_temporal_layout = nullptr,
                        *ssgi_apply_layout = nullptr;
    gpu::Pipeline *ssgi_trace = nullptr, *ssgi_temporal = nullptr;
    gpu::Shader* ssgi_apply_pixel = nullptr;
    std::map<std::pair<gpu::Format, gpu::SampleCount>, gpu::Pipeline*> ssgi_apply, ssgi_debug;
    gpu::BindingPool* ssgi_pool = nullptr;
    gpu::BindingSet *ssgi_trace_set = nullptr, *ssgi_temporal_sets[2] = {},
                    *ssgi_apply_sets[2] = {};
  };
  XeGtao xegtaos[kViewKinds];
  // A black 1x1 light target, for the apply without one.
  Image no_light;
  bool no_light_ready = false;
  bool CreateXeGTAOResources(ViewKind view, gpu::Extent2D extent);
  bool CreateSsgiResources(ViewKind view, const Target& main);
  // Before the AO's apply: the bounce traced and blended into its history.
  bool TraceSsgi(gpu::CommandList* commands, Target& main, ViewKind view,
                 const float ndc_to_view[4]);
  // After it: the bounce added to the view.
  void ApplySsgi(gpu::CommandList* commands, Target& main, ViewKind view);
  // A view's depth and motion, or AO, back to unmade (made again at the
  // next frame's size).
  void ReleaseDepthMotion(ViewKind view);
  void ReleaseXeGtao(ViewKind view);
  // The target the resolve takes from then: `main`, or when upscaling the
  // full-size one it was upscaled into.
  Target* ApplyUpscaler(gpu::CommandList* commands, uint8_t* base, uint32_t color_object,
                        Target& main, ViewKind view);
  // Once a frame: at the race view's resolve kXeGtaoRaceResolve, the menu
  // view's first tiled resolve.
  void XeGTAOAtResolve(gpu::CommandList* commands, uint8_t* base, uint32_t device, Target& main,
                       ViewKind view);
  void ApplyXeGTAO(gpu::CommandList* commands, Target& main, ViewKind view);
  bool CreateCortaoResources(ViewKind view);
  // CORTAO into x.ao[1] (x.final_ao), from XeGTAO's depth and normals.
  // `power`: XeGTAO's FinalValuePower, for the same contrast.
  void RunCortao(gpu::CommandList* commands, ViewKind view, const float tan_half_fov[2],
                 float power);
  bool cortao = false;  // --ao_method=cortao, taken each frame
  // The normals target's smooth normals (world space) over XeGTAO's from
  // depth (its view space), where a draw wrote one. False if it didn't run.
  struct NormalsTarget;
  bool MergeNormals(gpu::CommandList* commands, ViewKind view, NormalsTarget& normals, uint32_t w,
                    uint32_t h, float tan_half_x, float tan_half_y);
  // Over `target`'s top-left `extent`.
  void DrawXeGTAODebug(gpu::CommandList* commands, Target& target, gpu::Extent2D extent);
  // View targets (--ao): a 3D view's color target gets two attachments
  // of ours, same size and samples, cleared at its first rendering each
  // frame; the game never sees them. Attachment 1 normals (R32G32_UINT: view
  // distance and smooth normal), attachment 2 light (RGBA16F, blended like
  // the color: what additive draws added, which the AO leaves alone). See
  // docs/renderer.md.
  struct NormalsTarget {
    bool ready = false;
    Image image, light;
    gpu::Layout layout = gpu::Layout::kUndefined;
    gpu::Layout light_layout = gpu::Layout::kUndefined;
    gpu::SampleCount samples = gpu::SampleCount::k1;
    uint64_t cleared_frame = ~0ull;
  };
  std::map<const Target*, NormalsTarget> normals_targets;
  // `color`'s normals target if it has one (made on first use), else null.
  NormalsTarget* NormalsFor(const Target* color);
  // --msaa changed: drops the targets the game draws with MSAA whose sample
  // count differs, and what was made for them (RemakeMultisampledTargets).
  void RemakeMultisampledTargets();
  // Drops the targets `drop` picks once the GPU is idle, and what was made
  // for them; the next draws make them again. Their count.
  size_t DropTargets(const std::function<bool(const Target&)>& drop);
  void FreeImage(Image& image);
  void FreeBuffer(gpu::Buffer*& buffer);
  void ResetAaView(AaView& view);
  // A pixel shader as the view targets see it, from its SPIR-V: whether it
  // writes the normals (location 1) and light (location 2, XE_LIGHT constant
  // 900), and its family (SBX_FAMILY constant 901).
  enum ShaderFamily : uint32_t {
    kOtherShader,
    kModelLit,
    kModelUnlit,
    kCourse,
    kModelGlass,  // any shader the AO looks through (SBX_FAMILY 4)
    // SBX_FAMILY 5, lit.frag with SBX_GLASS_WHEN_BLENDED: glass in blended
    // draws (the garage's translucent layer over the car), solid otherwise.
    kModelLitGlassWhenBlended,
  };
  struct ShaderInfo {
    bool writes_normal = false, writes_light = false;
    ShaderFamily family = kOtherShader;
  };
  std::unordered_map<const TranslatedShader*, ShaderInfo> shader_infos;
  const ShaderInfo& InfoOf(const TranslatedShader& shader);
  bool CreateFrameBlendResources(const Target& main, gpu::Extent2D extent);
  void ApplyFrameBlend(gpu::CommandList* commands, Target& main);
  // Draws the main view's tonemapped average into `image` (left in
  // SHADER_READ_ONLY_OPTIMAL).
  void DrawAaInput(gpu::CommandList* commands, AaView& v, Target& main, Image& image,
                   gpu::Layout& layout, gpu::Extent2D extent, float exposure);
  // A full-screen draw into every sample of the main view. `layout` replaces
  // resolve_layout if given.
  void DrawIntoMainView(gpu::CommandList* commands, Target& main, gpu::Extent2D extent,
                        gpu::Pipeline* pipeline, gpu::BindingSet* set, const void* push,
                        uint32_t push_size, gpu::PipelineLayout* layout = nullptr);
  // The black 1x1 light target (no_light), cleared on `commands`.
  bool MakeNoLight(gpu::CommandList* commands);
  void ApplyFxaa(gpu::CommandList* commands, AaView& v, Target& main, gpu::Extent2D extent,
                 float exposure);
  struct Resolved {
    gpu::Texture* image;
    gpu::Extent2D extent;
    uint32_t address, format, flags;
    gpu::Format host_format;
    uint32_t fetch[6];  // the destination's fetch constant, addresses physical
  };
  std::vector<Resolved> frame_resolves;
  uint64_t frames = 0;
  size_t last_frame_resolves = 0;

  // A dump being read back: the images' data, one after another.
  struct Dumped {
    std::string name;
    gpu::Format format;
    gpu::Extent2D extent;
    uint64_t offset;
    std::vector<uint8_t> cpu;  // if not empty, the data (not in the buffer)
  };
  std::vector<Dumped> dumped;
  gpu::Buffer* dump_buffer = nullptr;
  void RecordDump(gpu::CommandList* commands, gpu::Extent2D shown_extent, const std::string& prefix,
                  bool with_resolves);
  void DumpGuestResolves();
  bool logged_extra_targets = false;

  // Resolves: our own shaders sampling the source target; pipelines by
  // destination format and multisampling.
  gpu::BindingLayout* resolve_set_layout = nullptr;
  gpu::PipelineLayout* resolve_layout = nullptr;
  gpu::Shader *resolve_vertex = nullptr, *resolve_pixel = nullptr, *resolve_pixel_ms = nullptr;
  gpu::Sampler* resolve_sampler = nullptr;
  std::map<std::pair<gpu::Format, bool>, gpu::Pipeline*> resolve_pipelines;
  std::vector<gpu::BindingPool*> resolve_pools;  // per frame in flight
  std::unordered_set<uint64_t> logged_resolves;  // source and destination pairs

  // Movie frames: own pixel shader, the resolve's vertex shader. Per frame in
  // flight, the three planes and their upload buffer, made at the first frame.
  struct MovieUpload {
    Image planes[3];
    gpu::Layout layouts[3] = {gpu::Layout::kUndefined, gpu::Layout::kUndefined,
                              gpu::Layout::kUndefined};
    gpu::Buffer* staging = nullptr;
    uint8_t* mapped = nullptr;
    gpu::BindingSet* set = nullptr;
  };
  std::vector<MovieUpload> movie_uploads;
  gpu::Extent2D movie_extent{};
  bool movie_failed = false;
  gpu::BindingLayout* movie_set_layout = nullptr;
  gpu::PipelineLayout* movie_layout = nullptr;
  gpu::BindingPool* movie_pool = nullptr;
  gpu::Shader* movie_pixel = nullptr;
  gpu::Sampler* movie_sampler = nullptr;
  std::map<std::pair<gpu::Format, gpu::SampleCount>, gpu::Pipeline*> movie_pipelines;

  struct ConstantBlock {
    gpu::Buffer* buffer = nullptr;
    uint8_t* mapped = nullptr;
    gpu::BindingPool* pool = nullptr;
    gpu::BindingSet* set = nullptr;
  };
  struct Ring {
    std::vector<ConstantBlock> blocks;
    size_t block = 0;  // the one in use this frame
  };
  std::vector<Ring> rings;
  uint32_t frame = 0;
  uint64_t ring_offset = 0;  // in the block in use

  gpu::BindingPool* pool = nullptr;
  gpu::BindingLayout* shared_memory_layout = nullptr;
  gpu::BindingLayout* constants_layout = nullptr;

  // White 1x1 placeholders of each declared type for textures not had yet.
  TextureCache textures;
  Image dummy_2d_array, dummy_3d, dummy_cube;
  // Transparent black ones for a texture of another dimension than the
  // shader declares (the plugin binds a null descriptor, which reads zero).
  Image zero_2d_array, zero_3d, zero_cube;
  gpu::Sampler* sampler = nullptr;
  std::unordered_map<std::string, gpu::BindingLayout*> texture_layouts;  // by bindings
  // Texture sets by contents, kept across frames (keep_texture_sets) in
  // their own pools: dropped when the texture cache destroys a view (a set
  // may hold it, and a new view may get its address) or past kKeptSets,
  // their pools reset once the frames that used them are done. Off: dropped
  // every frame.
  FrameSetCache texture_sets;
  bool keep_texture_sets = true;
  static constexpr size_t kKeptSets = 16384;
  std::vector<gpu::BindingPool*> set_pools;  // the cache's; the last one filled
  struct RetiredSetPools {
    uint64_t frame_serial;  // dropped in this frame (it may have used them)
    std::vector<gpu::BindingPool*> pools;
  };
  std::vector<RetiredSetPools> retired_set_pools;
  std::vector<gpu::BindingPool*> free_set_pools;  // reset, for the next sets
  uint64_t set_views_destroyed = 0;  // textures.views_destroyed() the sets were made under
  // At the frame's start, after the texture cache's.
  void BeginTextureSets();
  void DropTextureSets();
  // A set from the cache's pools (another taken or made when full).
  gpu::BindingSet* AllocateTextureSet(gpu::BindingLayout* layout);
  // GetTextureSet's buffers, kept to avoid allocating every draw.
  struct SetBinding {
    gpu::Sampler* sampler;
    gpu::TextureView* view;
    gpu::Layout layout;
  };
  std::vector<SetBinding> set_infos;
  std::vector<uint64_t> set_key;
  std::vector<gpu::BindingWrite> set_writes;
  std::unordered_map<std::pair<gpu::BindingLayout*, gpu::BindingLayout*>, gpu::PipelineLayout*,
                     HandlePairHash>
      pipeline_layouts;
  std::unordered_map<PipelineKey, gpu::Pipeline*, PipelineKeyHash> pipelines;
  // The last draw's pipeline and pipeline layout (neither is ever dropped).
  PipelineKey last_pipeline_key{};
  gpu::Pipeline* last_pipeline = nullptr;
  gpu::BindingLayout* last_layout_sets[2] = {};
  gpu::PipelineLayout* last_pipeline_layout = nullptr;

  std::unique_ptr<ShaderCache> shaders;
  // The driver's pipeline cache (disk_cache.h): loaded at start, saved at
  // most every 10 s after new pipelines.
  bool pipeline_cache_open = false;
  std::filesystem::path pipeline_cache_file;
  size_t pipeline_cache_saved_pipelines = 0;
  std::chrono::steady_clock::time_point pipeline_cache_saved;
  void OpenPipelineCache();
  void MaybeSavePipelineCache();
  // Now, from any thread (the game closing).
  void SavePipelineCache();
  std::mutex pipeline_cache_save_mutex;
  // Pipelines earlier sessions drew with (pipeline_list.h), made at start on
  // worker threads (warm_*) and handed to the render thread as they're done.
  PipelineList pipeline_list;
  void StartPipelineWarmUp();
  void TakeWarmPipelines();
  std::mutex warm_mutex;
  std::vector<std::pair<PipelineKey, gpu::Pipeline*>> warm_ready;  // under warm_mutex
  std::atomic<bool> warm_stop{false};
  std::atomic<bool> warm_done{true};
  std::atomic<uint32_t> warm_workers{0};  // still running
  uint32_t warm_queued = 0, warm_taken = 0, warm_duplicates = 0;
  std::chrono::steady_clock::time_point warm_start;
  guest_gpu::RegisterFile regs;
  Stats stats;
  // The last draw's recorded state, to count repeats (stats.state_repeated).
  // Forgotten at frame start and after anything else that sets state.
  struct RecordedState {
    bool valid = false;
    gpu::Viewport viewport;
    gpu::Rect2D scissor;
    float bias[2];
    float blend_constants[4];
    gpu::Pipeline* pipeline;
    gpu::PipelineLayout* layout;
    gpu::BindingSet* sets[4];
    uint32_t offsets[5];  // the constants' dynamic offsets
    bool indexed;  // index buffer below bound
    gpu::Buffer* index_buffer;
    uint64_t index_offset;
    gpu::IndexType index_type;
  } recorded;
  // Each constant block's (system, vertex floats, pixel floats, bool/loop,
  // fetch) last bytes and where they went, so a draw with the same bytes
  // points at them (reuse_constants). Forgotten when the frame or block changes.
  struct LastConstants {
    bool valid[5] = {};
    uint32_t offsets[5];
    uint32_t sizes[5];  // bytes written
    alignas(16) uint8_t bytes[5][kFloatConstantsRange];
  } last_constants;
  bool reuse_constants = true;
  // Blocks equal to any placed earlier in the frame (dedupe_constants).
  // Hashing costs about what writing a block does, so a kind of block whose
  // lookups found under a tenth of the time last frame isn't looked up
  // (all are again every 64th frame).
  ConstantDedupe constant_dedupe;
  bool dedupe_constants = true;
  bool dedupe_block[5] = {true, true, true, true, true};
  uint32_t dedupe_tries[5] = {}, dedupe_hits[5] = {};
  void BeginConstantDedupe();
  // native_renderer_no_alpha_test_pipelines (each frame): kKeyNoAlphaTest.
  bool skip_always_alpha_test = true;
  bool log_constant_changes = false;
  bool log_register_reads = false;
  // Counted with log_register_reads.
  void ReadState(uint8_t* base, uint32_t device) {
    if (log_register_reads) {
      ReadRegisters(base, device, regs, stats.register_reads);
    } else {
      ReadRegisters(base, device, regs);
    }
    device_api::MergeRegisters(regs.values);
  }
  // Points offset at the block's bytes in the constant block in use: the
  // last copy if the same (reuse_constants), else a new one of range bytes.
  // With copied, the bytes are already in last_constants.bytes[block].
  bool PlaceConstants(uint32_t block, const void* bytes, uint32_t size, uint32_t range,
                      uint32_t& offset, bool copied = false, bool same = false);

  gpu::Shader* MakeShader(uint32_t stage, const uint32_t* code, size_t size_bytes) {
    return gpu_device->CreateShader(stage, code, size_bytes / 4);
  }
  gpu::BindingLayout* MakeBindingLayout(std::initializer_list<gpu::BindingDesc> bindings) {
    return gpu_device->CreateBindingLayout({bindings.begin(), bindings.size()});
  }
  gpu::PipelineLayout* MakePipelineLayout(std::initializer_list<gpu::BindingLayout*> sets,
                                          const gpu::PushConstantRange& push = {}) {
    return gpu_device->CreatePipelineLayout({sets.begin(), sets.size()}, push);
  }
  gpu::BindingPool* MakePool(uint32_t max_sets,
                             std::initializer_list<gpu::BindingPoolDesc::Size> sizes) {
    gpu::BindingPoolDesc desc;
    desc.max_sets = max_sets;
    desc.sizes.assign(sizes.begin(), sizes.end());
    return gpu_device->CreateBindingPool(desc);
  }
  gpu::Pipeline* MakeCompute(gpu::Shader* shader, gpu::PipelineLayout* layout,
                             std::span<const gpu::Specialization> constants = {}) {
    gpu::ComputePipelineDesc desc;
    desc.layout = layout;
    desc.compute = {shader, constants};
    return gpu_device->CreateComputePipeline(desc);
  }
  // Counted in gpu_memory as kOther.
  gpu::Buffer* MakeBuffer(uint64_t size, uint32_t usage) {
    gpu::Buffer* buffer = gpu_device->CreateBuffer({size, usage, gpu::Memory::kDevice});
    if (buffer) {
      gpu_memory::Allocated(gpu_memory::Kind::kOther, buffer->allocated());
    }
    return buffer;
  }
  static gpu::BindingWrite TextureWrite(gpu::BindingSet* set, uint32_t binding,
                                        gpu::TextureView* view,
                                        gpu::BindingType type = gpu::BindingType::kSampledTexture,
                                        gpu::Sampler* sampler = nullptr,
                                        gpu::Layout layout = gpu::Layout::kShaderRead) {
    gpu::BindingWrite w;
    w.set = set;
    w.binding = binding;
    w.type = type;
    w.view = view;
    w.sampler = sampler;
    w.layout = layout;
    return w;
  }
  static gpu::BindingWrite CombinedWrite(gpu::BindingSet* set, uint32_t binding,
                                         gpu::TextureView* view, gpu::Sampler* sampler,
                                         gpu::Layout layout = gpu::Layout::kShaderRead) {
    return TextureWrite(set, binding, view, gpu::BindingType::kCombinedTextureSampler, sampler,
                        layout);
  }
  static gpu::BindingWrite BufferWrite(gpu::BindingSet* set, uint32_t binding, gpu::Buffer* buffer,
                                       gpu::BindingType type = gpu::BindingType::kStorageBuffer) {
    gpu::BindingWrite w;
    w.set = set;
    w.binding = binding;
    w.type = type;
    w.buffer = buffer;
    return w;
  }
  void Write(std::initializer_list<gpu::BindingWrite> writes) {
    gpu_device->WriteBindings({writes.begin(), writes.size()});
  }

  bool CreateImage(Image& out, gpu::TextureType type, gpu::ViewType view_type, gpu::Format format,
                   gpu::Extent3D extent, uint32_t layers, uint32_t usage, uint32_t aspect,
                   bool cube_compatible = false, gpu::SampleCount samples = gpu::SampleCount::k1,
                   uint32_t mip_levels = 1);
  // The bound surface's target, made (and cleared) on first use; null if
  // its format isn't drawn.
  Target* GetTarget(gpu::CommandList* commands, uint8_t* base, uint32_t object, bool depth);
  // aspects: all if 0.
  void ClearTarget(gpu::CommandList* commands, Target& target, const ClearValue& value,
                   uint32_t aspects = 0);
  // rect: left, top, right, bottom (null: whole destination); point: x, y
  // (null: 0, 0).
  bool ResolveInto(gpu::CommandList* commands, uint8_t* base, Target& source, uint32_t destination,
                   const int32_t* rect, const int32_t* point, uint32_t flags);
  // The same into the texture of a fetch constant (physical addresses).
  bool ResolveFetch(gpu::CommandList* commands, uint8_t* base, Target& source,
                    const uint32_t fetch[6], const int32_t* rect, const int32_t* point,
                    uint32_t flags);
  // Resolve (sub_822AC858): flags as the XDK's D3DRESOLVE, from the bound
  // surfaces; then, if apply_clears, its clears (0x100 color, 0x200 depth
  // and stencil).
  void Resolve(gpu::CommandList* commands, uint8_t* base, uint32_t device, uint32_t flags,
               const int32_t* rect, uint32_t destination, const int32_t* point, bool level_or_slice,
               const float* clear_color, float clear_z, uint32_t clear_stencil, bool apply_clears);
  // Predicated tiling (commands 32 and 33): the surfaces are drawn whole, not tile by tile,
  // so targets made while tiling are as large as the tiles together.
  bool tiling = false;
  gpu::Extent2D tiling_extent{};
  bool CreateResolveResources();
  gpu::Pipeline* GetResolvePipeline(gpu::Format format, bool multisample);
  // The resolve's viewport-covering triangle with `pixel`, into one color
  // attachment or `count` of `formats`; `blending` for each (null: none).
  gpu::Pipeline* MakeFullscreenPipeline(gpu::Shader* pixel, gpu::PipelineLayout* layout,
                                        gpu::Format format, gpu::SampleCount samples,
                                        uint32_t count = 1, const gpu::Format* formats = nullptr,
                                        const gpu::BlendState* blending = nullptr);
  bool CreateMovieResources(gpu::Extent2D extent);
  gpu::Pipeline* GetMoviePipeline(gpu::Format format, gpu::SampleCount samples);
  void EndRendering(gpu::CommandList* commands);
  bool CreateGuestMemoryMirror();
  bool CreateGuestMemoryMirror(GuestMirror& mirror);
  // `newest`: Buffers_NewestWrite's answer for exactly this range if the
  // caller has just asked it (kNewestUnknown otherwise), to not ask twice.
  static constexpr uint64_t kNewestUnknown = ~uint64_t(0);
  void Mirror(uint8_t* base, uint32_t address, uint32_t size, bool index,
              uint64_t newest = kNewestUnknown);
  void CheckClobbers(uint8_t* base, uint32_t address, uint32_t size, bool index);
  bool CreateRings();
  bool CreateConstantBlock(Ring& ring);
  gpu::BindingPool* CreateTexturePool();
  // Moves to the next block (made if needed) when the one in use is full.
  bool ReserveDrawConstants();
  ConstantBlock& constant_block() { return rings[frame].blocks[rings[frame].block]; }
  bool CreateDescriptors();
  bool CreateDummyTextures();
  gpu::BindingLayout* GetTextureLayout(const TranslatedShader* shader, uint32_t stage);
  // stage: 0 vertex, 1 pixel. The stage's last set if nothing it was built
  // from changed (reuse_texture_sets), else BuildTextureSet's.
  gpu::BindingSet* GetTextureSet(uint8_t* base, const TranslatedShader* shader,
                                 gpu::BindingLayout* layout, uint32_t stage);
  gpu::BindingSet* BuildTextureSet(uint8_t* base, const TranslatedShader* shader,
                                   gpu::BindingLayout* layout);
  // Each stage's last texture set and what it was built from. Null: none to
  // reuse (forgotten each frame; not kept when built from an answer the
  // texture cache didn't keep, e.g. a placeholder).
  struct LastTextureSet {
    const TranslatedShader* shader = nullptr;
    gpu::BindingLayout* layout = nullptr;
    uint64_t generation = 0, sampler_generation = 0;
    uint32_t fetch_mask = 0;
    uint32_t fetch[32 * 6];
    gpu::BindingSet* set = nullptr;
  } last_texture_sets[2];
  bool reuse_texture_sets = true;
  // ShaderLookupTable, the last draw's lookup checked first.
  bool cache_shader_lookups = true;
  ShaderLookupTable shader_lookups;
  ShaderLookupTable::Key last_shader_key = {};
  ShaderLookup last_shader_lookup;
  bool last_shader_valid = false;
  gpu::PipelineLayout* GetPipelineLayout(gpu::BindingLayout* vertex, gpu::BindingLayout* pixel);
  gpu::Shader* GetModule(TranslatedShader* shader);
  // made: set when the pipeline was made by this call (else it was held).
  gpu::Pipeline* GetPipeline(const PipelineKey& key, bool* made = nullptr);
  bool Reserve(uint64_t size, uint32_t& offset, uint8_t*& data);
  // `normals`: NormalsFor(color), worked out by the draw.
  void BeginRendering(gpu::CommandList* commands, Target* color, Target* depth,
                      NormalsTarget* normals);
  void Draw(gpu::CommandList* commands, uint8_t* base, uint32_t device, const DrawCall& call);
  struct DrawWork;  // Draw's steps (passes_draw.cpp)
};

}  // namespace renderer
