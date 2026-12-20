#include "renderer/shaders.h"
#include "renderer/passes.h"
#include "renderer/disk_cache.h"
#include "renderer/frame_costs.h"
#include "renderer/shader_ports.h"

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <format>
#include <map>
#include <sstream>
#include <string>
#include <tuple>
#include <unordered_map>
#include "base/hash.h"
#include "base/log.h"
#include "base/settings.h"
#include "renderer/microcode.h"

SBX_SETTING_STRING(native_renderer_log_shader_ucode, "", "Logging", "Renderer",
                   "Logs this shader's microcode (hex).");
SBX_SETTING_INT(motion_blur_quality, 1, "Graphics", "Enhancements/Post-Process",
                "Samples as a multiple of the game's (1-8).");
SBX_SETTING_INT(bloom_quality, 1, "Graphics", "Enhancements/Post-Process",
                "Samples as a multiple of the game's (1-8).");
SBX_SETTING_INT(dof_quality, 1, "Graphics", "Enhancements/Post-Process",
                "Depth of field samples: 1 the game's, up to 8.");
SBX_SETTING_DECLARE(std::string, shadow_quality);  // renderer/passes.cpp

namespace renderer {

// The ports read the system constants at these offsets
// (tools/shader_port/xe_interface.glsl); keep both in step.
static_assert(offsetof(ShaderSystemConstants, flags) == 0);
static_assert(offsetof(ShaderSystemConstants, vertex_index_load_address) == 4);
static_assert(offsetof(ShaderSystemConstants, vertex_index_endian) == 8);
static_assert(offsetof(ShaderSystemConstants, line_loop_closing_index) == 12);
static_assert(offsetof(ShaderSystemConstants, vertex_base_index) == 16);
static_assert(offsetof(ShaderSystemConstants, ndc_scale) == 124);
static_assert(offsetof(ShaderSystemConstants, point_vertex_diameter_min) == 136);
static_assert(offsetof(ShaderSystemConstants, point_vertex_diameter_max) == 152);
static_assert(offsetof(ShaderSystemConstants, ndc_offset) == 140);
static_assert(offsetof(ShaderSystemConstants, point_constant_diameter) == 156);
static_assert(offsetof(ShaderSystemConstants, point_screen_diameter_to_ndc_radius) == 164);
static_assert(offsetof(ShaderSystemConstants, textures_resolution_scaled) == 172);
static_assert(offsetof(ShaderSystemConstants, texture_swizzled_signs) == 176);
static_assert(offsetof(ShaderSystemConstants, alpha_test_reference) == 272);
static_assert(offsetof(ShaderSystemConstants, alpha_to_mask) == 276);
static_assert(offsetof(ShaderSystemConstants, color_exp_bias) == 288);
static_assert(offsetof(ShaderSystemConstants, vertex_index_min) == 496);
static_assert(offsetof(ShaderSystemConstants, vertex_index_max) == 500);
static_assert(kShaderFlagComputeOrPrimitiveVertexIndexLoad == 1u << 1);
static_assert(kShaderFlagXYDividedByW == 1u << 8);
static_assert(kShaderFlagAlphaPassIfLessShift == 16);
static_assert(kShaderFlagConvertColor0ToGamma == 1u << 19);

namespace {

// Unordered keys: ordered maps of tuples cost ~3% of the render thread.
// The microcode hash is already well mixed.
struct TranslationKeyHash {
  size_t operator()(
      const std::tuple<ShaderStage, uint64_t, uint32_t, uint32_t, uint32_t, bool, bool>& key) const {
    auto [stage, hash, num_reg, interpolators, param_gen, point, rectangle] = key;
    uint64_t rest = uint64_t(num_reg) | (uint64_t(interpolators) << 8) |
                    (uint64_t(param_gen) << 24) | (uint64_t(point) << 40) |
                    (uint64_t(rectangle) << 41) | (uint64_t(stage) << 42);
    return size_t(hash ^ (rest * 0x9E3779B97F4A7C15ull));
  }
};
struct ShaderKeyHash {
  size_t operator()(const std::pair<ShaderStage, uint64_t>& key) const {
    return size_t(key.second ^ uint64_t(key.first));
  }
};

using TranslationKey = std::tuple<ShaderStage, uint64_t, uint32_t, uint32_t, uint32_t, bool, bool>;

// How a vertex and a pixel shader connect depends on both microcodes and
// two registers.
struct InterfaceKey {
  uint64_t vertex_hash, pixel_hash;
  uint32_t program_cntl, context_misc;
  bool operator==(const InterfaceKey&) const = default;
};
struct InterfaceKeyHash {
  size_t operator()(const InterfaceKey& key) const {
    return size_t(key.vertex_hash ^ (key.pixel_hash * 0x9E3779B97F4A7C15ull) ^
                  (uint64_t(key.program_cntl) << 32 | key.context_misc));
  }
};

// Disk cache records: kind, size, key then value. Bump kDiskVersion when a
// translation's output changes (the SDK's translator, the modification in
// ShaderCache::Get, TranslatedShader's fields).
constexpr uint32_t kDiskMagic = 0x53435449;  // "ITCS"
constexpr uint32_t kDiskVersion = 1;
enum DiskRecord : uint32_t { kDiskTranslation = 1, kDiskInterface = 2 };

class DiskWriter {
 public:
  void U32(uint32_t v) { Bytes(&v, sizeof(v)); }
  void U64(uint64_t v) { Bytes(&v, sizeof(v)); }
  void Bytes(const void* data, size_t size) {
    auto* p = static_cast<const uint8_t*>(data);
    bytes.insert(bytes.end(), p, p + size);
  }
  std::vector<uint8_t> bytes;
};

class DiskReader {
 public:
  DiskReader(const uint8_t* data, size_t size) : p_(data), end_(data + size) {}
  uint32_t U32() { uint32_t v = 0; Bytes(&v, sizeof(v)); return v; }
  uint64_t U64() { uint64_t v = 0; Bytes(&v, sizeof(v)); return v; }
  void Bytes(void* out, size_t size) {
    if (size_t(end_ - p_) < size) {
      ok_ = false;
      return;
    }
    std::memcpy(out, p_, size);
    p_ += size;
  }
  // A count of items of `item_size` bytes still to come, or 0 if it can't be.
  uint32_t Count(size_t item_size) {
    uint32_t n = U32();
    if (n > size_t(end_ - p_) / item_size) {
      ok_ = false;
      return 0;
    }
    return n;
  }
  bool ok() const { return ok_; }
  bool done() const { return p_ == end_; }

 private:
  const uint8_t* p_;
  const uint8_t* end_;
  bool ok_ = true;
};


TranslationKey ReadTranslationKey(DiskReader& r) {
  auto stage = ShaderStage(r.U32());
  uint64_t hash = r.U64();
  uint32_t num_reg = r.U32(), interpolators = r.U32(), param_gen = r.U32();
  bool point = r.U32() != 0, rectangle = r.U32() != 0;
  return {stage, hash, num_reg, interpolators, param_gen, point, rectangle};
}



}  // namespace

struct ShaderCache::State {
  explicit State(const ShaderFeatures& features)
      : features(features) {
    post_quality.motion_blur = uint32_t(std::clamp(int(SBX_GET(motion_blur_quality)), 1, 8));
    post_quality.bloom = uint32_t(std::clamp(int(SBX_GET(bloom_quality)), 1, 8));
    post_quality.dof = uint32_t(std::clamp(int(SBX_GET(dof_quality)), 1, 8));
    post_quality.shadow_filter = GameBufferTimes(SBX_GET(shadow_quality)) > 1;
  }
  ShaderFeatures features;
  // Read as the cache is made: a shader made from its port is kept for the
  // cache's life (a renderer reload makes a new cache).
  PostQuality post_quality;
  bool ucode_logged = false;  // --native_renderer_log_shader_ucode
  // By stage, microcode hash, register count and interface.
  std::unordered_map<TranslationKey, std::unique_ptr<TranslatedShader>, TranslationKeyHash>
      translations;
  // Once per vertex/pixel shader pair.
  std::unordered_map<InterfaceKey, Interface, InterfaceKeyHash> interfaces;

  // Earlier sessions' translations not used yet, as stored.
  std::unordered_map<TranslationKey, std::vector<uint8_t>, TranslationKeyHash> stored;
  std::FILE* disk = nullptr;

  ~State() {
    if (disk) {
      std::fclose(disk);
    }
  }

  // The header: what translations depend on besides their keys.
  void WriteHeader(DiskWriter& w) const {
    w.U32(kDiskMagic);
    w.U32(kDiskVersion);
    w.U32(features.max_storage_buffer_range);
    w.U32(uint32_t(features.clip_distance) | uint32_t(features.cull_distance) << 1 |
          uint32_t(features.demote_to_helper_invocation) << 2);
  }

  void Append(DiskRecord kind, const DiskWriter& record) {
    if (!disk) {
      return;
    }
    uint32_t head[2] = {uint32_t(kind), uint32_t(record.bytes.size())};
    if (std::fwrite(head, sizeof(head), 1, disk) != 1 ||
        std::fwrite(record.bytes.data(), record.bytes.size(), 1, disk) != 1 ||
        std::fflush(disk) != 0) {
      SBX_LOG_WARN("renderer: shader disk cache: write failed; not writing more");
      std::fclose(disk);
      disk = nullptr;
    }
  }
  // What each shader's microcode reads and writes, by stage and hash.
  std::unordered_map<std::pair<ShaderStage, uint64_t>, MicrocodeInfo, ShaderKeyHash> infos;

  // Made on first use.
  const MicrocodeInfo& Info(ShaderStage stage, const uint8_t* ucode, uint32_t size_bytes,
                            uint64_t hash) {
    auto [it, made] = infos.try_emplace({stage, hash});
    if (made) {
      it->second = AnalyzeMicrocode(stage == ShaderStage::kPixel, ucode, size_bytes);
    }
    return it->second;
  }

};

uint64_t MicrocodeHash(const uint8_t* ucode, uint32_t size_bytes) {
  return base::Hash64(ucode, size_bytes);
}

void ShaderCache::OpenDiskCache(const std::filesystem::path& file) {
  State& s = *state_;
  std::vector<uint8_t> data;
  if (std::FILE* in = OpenFile(file, "rb")) {
    uint8_t buffer[65536];
    while (size_t n = std::fread(buffer, 1, sizeof(buffer), in)) {
      data.insert(data.end(), buffer, buffer + n);
    }
    std::fclose(in);
  }
  DiskWriter header;
  s.WriteHeader(header);
  // Keep up to the last whole record if the header matches: the game exits
  // without warning, so a record may be cut short.
  size_t keep = 0;
  uint32_t translations = 0, interfaces = 0;
  if (data.size() >= header.bytes.size() &&
      std::equal(header.bytes.begin(), header.bytes.end(), data.begin())) {
    keep = header.bytes.size();
    while (data.size() - keep >= 8) {
      uint32_t kind, size;
      std::memcpy(&kind, &data[keep], 4);
      std::memcpy(&size, &data[keep + 4], 4);
      if (size > data.size() - keep - 8) {
        break;
      }
      DiskReader r(&data[keep + 8], size);
      if (kind == kDiskTranslation) {
        TranslationKey key = ReadTranslationKey(r);
        size_t key_size = 32;
        if (!r.ok()) {
          break;
        }
        const uint8_t* value = &data[keep + 8 + key_size];
        s.stored[key].assign(value, value + (size - key_size));
        translations++;
      } else if (kind == kDiskInterface) {
        InterfaceKey key{r.U64(), r.U64(), r.U32(), r.U32()};
        Interface interface;
        interface.interpolator_mask = r.U32();
        interface.param_gen_interpolator = r.U32();
        if (!r.ok() || !r.done()) {
          break;
        }
        s.interfaces[key] = interface;
        interfaces++;
      } else {
        break;
      }
      keep += 8 + size;
    }
  }
  std::error_code error;
  if (keep == 0) {
    s.disk = OpenFile(file, "wb");
    if (s.disk && (std::fwrite(header.bytes.data(), header.bytes.size(), 1, s.disk) != 1 ||
                   std::fflush(s.disk) != 0)) {
      std::fclose(s.disk);
      s.disk = nullptr;
    }
  } else {
    if (keep < data.size()) {
      std::filesystem::resize_file(file, keep, error);
    }
    s.disk = error ? nullptr : OpenFile(file, "ab");
  }
  if (!s.disk) {
    SBX_LOG_WARN("renderer: shader disk cache: can't write {}", file.string());
  }
  SBX_LOG_INFO("renderer: shader disk cache {}: {} translations and {} interfaces loaded{}",
               file.string(), translations, interfaces,
               keep == 0 && !data.empty() ? " (old or other device's file replaced)" : "");
}

ShaderCache::ShaderCache(const ShaderFeatures& features)
    : state_(std::make_unique<State>(features)) {}
ShaderCache::~ShaderCache() = default;

ShaderCache::Interface ShaderCache::GetInterface(const uint8_t* vertex_ucode,
                                                 uint32_t vertex_size_bytes,
                                                 uint64_t vertex_hash,
                                                 const uint8_t* pixel_ucode,
                                                 uint32_t pixel_size_bytes,
                                                 uint64_t pixel_hash,
                                                 uint32_t sq_program_cntl,
                                                 uint32_t sq_context_misc) {
  // The interpolators both use, minus the PsParamGen one.
  Interface result;
  if (!pixel_ucode) {
    return result;
  }
  InterfaceKey key{vertex_hash, pixel_hash, sq_program_cntl, sq_context_misc};
  if (auto it = state_->interfaces.find(key); it != state_->interfaces.end()) {
    return it->second;
  }
  const MicrocodeInfo& vertex =
      state_->Info(ShaderStage::kVertex, vertex_ucode, vertex_size_bytes, vertex_hash);
  const MicrocodeInfo& pixel =
      state_->Info(ShaderStage::kPixel, pixel_ucode, pixel_size_bytes, pixel_hash);
  guest_gpu::ProgramControl program_cntl;
  program_cntl.value = sq_program_cntl;
  guest_gpu::ContextMisc context_misc;
  context_misc.value = sq_context_misc;
  uint32_t param_gen = UINT32_MAX;
  result.interpolator_mask =
      vertex.writes_interpolators &
      PixelShaderInterpolatorMask(pixel, program_cntl, context_misc, param_gen);
  result.param_gen_interpolator = param_gen;
  state_->interfaces[key] = result;
  DiskWriter record;
  record.U64(key.vertex_hash);
  record.U64(key.pixel_hash);
  record.U32(key.program_cntl);
  record.U32(key.context_misc);
  record.U32(result.interpolator_mask);
  record.U32(result.param_gen_interpolator);
  state_->Append(kDiskInterface, record);
  return result;
}

TranslatedShader* ShaderCache::Get(ShaderStage stage, const uint8_t* ucode, uint32_t size_bytes,
                                   uint64_t hash, uint32_t num_reg, const Interface& interface) {
  auto key = std::make_tuple(stage, hash, num_reg, interface.interpolator_mask,
                             interface.param_gen_interpolator, interface.param_gen_point,
                             stage == ShaderStage::kVertex && interface.rectangle_list);
  if (auto it = state_->translations.find(key); it != state_->translations.end()) {
    return it->second->spirv.empty() ? nullptr : it->second.get();
  }
  if (const std::string& logged = SBX_GET(native_renderer_log_shader_ucode);
      !logged.empty() && std::strtoull(logged.c_str(), nullptr, 16) == hash &&
      !state_->ucode_logged) {
    state_->ucode_logged = true;
    // The words as in memory, an instruction (three words) a line.
    std::string words;
    for (uint32_t i = 0; i + 4 <= size_bytes; i += 4) {
      const uint32_t word = uint32_t(ucode[i]) << 24 | uint32_t(ucode[i + 1]) << 16 |
                            uint32_t(ucode[i + 2]) << 8 | ucode[i + 3];
      words += std::format("{:08X}{}", word, (i / 4) % 3 == 2 ? "\n" : " ");
    }
    SBX_LOG_INFO("renderer: shader {:016X}'s microcode:\n{}", hash, words);
  }
  // Ports aren't disk cached: fitting one is quick. Ported vertex shaders
  // need guest memory as one 512 MB buffer, and no port makes point sprite
  // coordinates.
  if (!interface.param_gen_point && (stage == ShaderStage::kPixel ||
       state_->features.max_storage_buffer_range >= 512u * 1024 * 1024)) {
    const GamePort* port = FindGamePort(stage, ucode, size_bytes, hash);
    if (port) {
      auto shader = std::make_unique<TranslatedShader>();
      shader->stage = stage;
      shader->hash = hash;
      shader->port_hash = port->hash;
      const PostQuality& post_quality = state_->post_quality;
      if (MakeFromPort(*port, ucode, size_bytes, interface.interpolator_mask,
                       interface.param_gen_interpolator,
                       stage == ShaderStage::kVertex && interface.rectangle_list, *shader,
                       post_quality)) {
        // What the microcode reads.
        const MicrocodeInfo& info = state_->Info(stage, ucode, size_bytes, hash);
        shader->float_constants = info.float_constants;
        shader->vertex_fetch_constants = info.vertex_fetch_constants;
        shader->vertex_strides = info.vertex_strides;
        shader->writes_color_targets = info.writes_color_targets;
        ported_++;
        SBX_LOG_DEBUG("renderer: {} shader {:016X} from its port ({})",
                      stage == ShaderStage::kVertex ? "vertex" : "pixel", hash, port->found_in);
        auto& result = state_->translations[key];
        result = std::move(shader);
        return result.get();
      }
      SBX_LOG_WARN("renderer: couldn't fit the port of shader {:016X}", hash);
    }
  }
  // No shader for this microcode (a mod's, say): its draws
  // are skipped.
  auto& entry = state_->translations[key];
  if (!entry) {
    entry = std::make_unique<TranslatedShader>();
    entry->stage = stage;
    entry->hash = hash;
    failed_++;
    SBX_LOG_WARN("renderer: no port for {} shader {:016X}; its draws are skipped",
                 stage == ShaderStage::kVertex ? "vertex" : "pixel", hash);
  }
  return nullptr;
}

}  // namespace renderer
