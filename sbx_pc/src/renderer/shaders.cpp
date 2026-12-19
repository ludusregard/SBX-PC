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
SBX_SETTING_BOOL(
    native_shaders, true, "Overrides", "Other", "The game's shaders ported to GLSL.");
SBX_SETTING_INT(motion_blur_quality, 1, "Graphics", "Enhancements/Post-Process",
                "Samples as a multiple of the game's (1-8).");
SBX_SETTING_INT(bloom_quality, 1, "Graphics", "Enhancements/Post-Process",
                "Samples as a multiple of the game's (1-8).");
SBX_SETTING_INT(dof_quality, 1, "Graphics", "Enhancements/Post-Process",
                "Depth of field samples: 1 the game's, up to 8.");
SBX_SETTING_DECLARE(std::string, shadow_quality);  // renderer/passes.cpp
// reach: unused with native_shaders
SBX_SETTING_STRING(native_shaders_off, "", "Overrides", "Other",
                   "Shaders (hex, comma-separated) to keep translating.");
SBX_SETTING_BOOL(native_gpu_defs, true, "Overrides", "Other",
                 "SBX's reading of shader microcode and of the draw's viewport, depth and color "
                 "writes. Off: the SDK's, with a log line where SBX's differs.");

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

// The SDK's translator and microcode analysis (renderer/sdk_gpu.cpp), for
// microcode without a port and --native_gpu_defs off, until the cut.
// reach: unused with native_shaders, native_gpu_defs
struct SdkShaders;
// reach: unused with native_shaders, native_gpu_defs
SdkShaders* CreateSdkShaders(const ShaderFeatures& features);
// reach: unused with native_shaders, native_gpu_defs
void DestroySdkShaders(SdkShaders* shaders);
// reach: unused with native_gpu_defs
MicrocodeInfo SdkMicrocodeInfo(SdkShaders& shaders, ShaderStage stage, const uint8_t* ucode,
                               uint32_t size_bytes, uint64_t hash);
// reach: unused with native_shaders
bool SdkTranslate(SdkShaders& shaders, ShaderStage stage, const uint8_t* ucode,
                  uint32_t size_bytes, uint64_t hash, uint32_t num_reg,
                  const ShaderCache::Interface& interface, TranslatedShader& result);

namespace {

// --native_shaders_off, parsed once.
// reach: unused with native_shaders
bool PortTurnedOff(uint64_t hash) {
  static const std::vector<uint64_t> off = [] {
    std::vector<uint64_t> hashes;
    std::stringstream list(SBX_GET(native_shaders_off));
    std::string item;
    while (std::getline(list, item, ',')) {
      if (!item.empty()) {
        hashes.push_back(std::strtoull(item.c_str(), nullptr, 16));
      }
    }
    return hashes;
  }();
  return std::find(off.begin(), off.end(), hash) != off.end();
}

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

void WriteTranslationKey(DiskWriter& w, const TranslationKey& key) {
  auto [stage, hash, num_reg, interpolators, param_gen, point, rectangle] = key;
  w.U32(uint32_t(stage));
  w.U64(hash);
  w.U32(num_reg);
  w.U32(interpolators);
  w.U32(param_gen);
  w.U32(point);
  w.U32(rectangle);
}

TranslationKey ReadTranslationKey(DiskReader& r) {
  auto stage = ShaderStage(r.U32());
  uint64_t hash = r.U64();
  uint32_t num_reg = r.U32(), interpolators = r.U32(), param_gen = r.U32();
  bool point = r.U32() != 0, rectangle = r.U32() != 0;
  return {stage, hash, num_reg, interpolators, param_gen, point, rectangle};
}

void WriteTranslation(DiskWriter& w, const TranslatedShader& t) {
  w.U32(uint32_t(t.spirv.size()));
  w.Bytes(t.spirv.data(), t.spirv.size() * 4);
  for (uint64_t bits : t.float_constants) {
    w.U64(bits);
  }
  for (uint32_t bits : t.vertex_fetch_constants) {
    w.U32(bits);
  }
  w.U32(uint32_t(t.textures.size()));
  for (const ShaderTexture& texture : t.textures) {
    w.U32(texture.fetch_constant);
    w.U32(uint32_t(texture.view_type));
    w.U32(texture.is_signed);
  }
  w.U32(uint32_t(t.samplers.size()));
  for (const ShaderSampler& sampler : t.samplers) {
    w.U32(sampler.fetch_constant);
    w.U32(sampler.mag_filter);
    w.U32(sampler.min_filter);
    w.U32(sampler.mip_filter);
    w.U32(sampler.aniso_filter);
  }
  w.U32(uint32_t(t.vertex_strides.size()));
  for (const auto& [fetch_constant, stride] : t.vertex_strides) {
    w.U32(fetch_constant);
    w.U32(stride);
  }
  w.U32(t.writes_color_targets);
}

bool ReadTranslation(DiskReader& r, TranslatedShader& t) {
  t.spirv.resize(r.Count(4));
  r.Bytes(t.spirv.data(), t.spirv.size() * 4);
  for (uint64_t& bits : t.float_constants) {
    bits = r.U64();
  }
  for (uint32_t& bits : t.vertex_fetch_constants) {
    bits = r.U32();
  }
  t.textures.resize(r.Count(12));
  for (ShaderTexture& texture : t.textures) {
    texture.fetch_constant = r.U32();
    texture.view_type = gpu::ViewType(r.U32());
    texture.is_signed = r.U32() != 0;
  }
  t.samplers.resize(r.Count(20));
  for (ShaderSampler& sampler : t.samplers) {
    sampler.fetch_constant = r.U32();
    sampler.mag_filter = r.U32();
    sampler.min_filter = r.U32();
    sampler.mip_filter = r.U32();
    sampler.aniso_filter = r.U32();
  }
  t.vertex_strides.resize(r.Count(8));
  for (auto& [fetch_constant, stride] : t.vertex_strides) {
    fetch_constant = r.U32();
    stride = r.U32();
  }
  t.writes_color_targets = r.U32();
  return r.ok() && r.done() && !t.spirv.empty();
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

  // The SDK's translator and analysis, made on first use.
  // reach: unused with native_shaders, native_gpu_defs
  SdkShaders* sdk = nullptr;

  ~State() {
    if (disk) {
      std::fclose(disk);
    }
    // reach: unused with native_shaders, native_gpu_defs
    DestroySdkShaders(sdk);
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
      if (!SBX_GET(native_gpu_defs)) {
        it->second = SdkInfo(stage, ucode, size_bytes, hash, it->second);
      }
    }
    return it->second;
  }

  // reach: unused with native_shaders, native_gpu_defs
  SdkShaders& Sdk() {
    if (!sdk) {
      sdk = CreateSdkShaders(features);
    }
    return *sdk;
  }

  // The SDK's analysis in the place of ours, logged where they differ.
  // reach: unused with native_gpu_defs
  MicrocodeInfo SdkInfo(ShaderStage stage, const uint8_t* ucode, uint32_t size_bytes,
                        uint64_t hash, const MicrocodeInfo& ours) {
    MicrocodeInfo theirs = SdkMicrocodeInfo(Sdk(), stage, ucode, size_bytes, hash);
    if (theirs.float_constants != ours.float_constants ||
        theirs.vertex_fetch_constants != ours.vertex_fetch_constants ||
        theirs.vertex_strides != ours.vertex_strides ||
        theirs.writes_interpolators != ours.writes_interpolators ||
        theirs.writes_color_targets != ours.writes_color_targets ||
        theirs.register_bound != ours.register_bound ||
        theirs.registers_indexed != ours.registers_indexed) {
      SBX_LOG_WARN("renderer: gpu_defs: {} shader {:016X}: SBX's microcode analysis differs "
                   "from the SDK's (registers {}/{}, interpolators {:X}/{:X}, colors {:X}/{:X})",
                   stage == ShaderStage::kVertex ? "vertex" : "pixel", hash, ours.register_bound,
                   theirs.register_bound, ours.writes_interpolators, theirs.writes_interpolators,
                   ours.writes_color_targets, theirs.writes_color_targets);
    }
    return theirs;
  }

  // Microcode without a port: the SDK's translator.
  // reach: unused with native_shaders
  TranslatedShader* Translate(const TranslationKey& key, ShaderStage stage, const uint8_t* ucode,
                              uint32_t size_bytes, uint64_t hash, uint32_t num_reg,
                              const Interface& interface, uint32_t& translated, uint32_t& failed,
                              uint32_t& loaded) {
    // From an earlier session (disk_cache.h).
    if (auto it = stored.find(key); it != stored.end()) {
      auto shader = std::make_unique<TranslatedShader>();
      shader->stage = stage;
      shader->hash = hash;
      DiskReader r(it->second.data(), it->second.size());
      bool read = ReadTranslation(r, *shader);
      stored.erase(it);
      if (read) {
        loaded++;
        auto& result = translations[key];
        result = std::move(shader);
        return result.get();
      }
      SBX_LOG_WARN("renderer: shader disk cache: bad record for {:016X}; translating", hash);
    }
    ScopedCost cost(g_frame_costs.shader_ns);
    g_frame_costs.shaders++;
    const char* stage_name = stage == ShaderStage::kVertex ? "vertex" : "pixel";
    SBX_LOG_DEBUG("renderer: translating {} shader {:016X}, {} bytes, num_reg {}", stage_name,
                  hash, size_bytes, num_reg);
    auto& result = translations[key];
    result = std::make_unique<TranslatedShader>();
    result->stage = stage;
    result->hash = hash;
    if (!SdkTranslate(Sdk(), stage, ucode, size_bytes, hash, num_reg, interface, *result)) {
      failed++;
      result->spirv.clear();
      return nullptr;
    }
    translated++;
    DiskWriter record;
    WriteTranslationKey(record, key);
    WriteTranslation(record, *result);
    Append(kDiskTranslation, record);
    SBX_LOG_DEBUG("renderer: translated {} shader {:016X}: {} SPIR-V words", stage_name, hash,
                  result->spirv.size());
    return result.get();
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
  if (SBX_GET(native_shaders) && !interface.param_gen_point &&
      (stage == ShaderStage::kPixel ||
       state_->features.max_storage_buffer_range >= 512u * 1024 * 1024)) {
    const GamePort* port = FindGamePort(stage, ucode, size_bytes, hash);
    // reach: unused with native_shaders
    if (port && (PortTurnedOff(hash) || PortTurnedOff(port->hash))) {
      port = nullptr;
    }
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
  // reach: unused with native_shaders
  if (TranslatedShader* translated = state_->Translate(key, stage, ucode, size_bytes, hash, num_reg,
                                                       interface, translated_, failed_,
                                                       from_disk_)) {
    return translated;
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
