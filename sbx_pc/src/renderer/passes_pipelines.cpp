// What a draw binds: each frame's constant blocks, texture sets, layouts and
// pipelines, with the driver's cache and the pipelines warmed up at start.

#include "renderer/passes_state.h"

#include "renderer/frame_costs.h"
#include "base/log.h"
#include "renderer/disk_cache.h"
#include "base/settings.h"

#include <SDL3/SDL.h>

#include <atomic>
#include <cstdio>
#include <memory>
#include <thread>
#include <format>

SBX_SETTING_DECLARE(bool, native_renderer_log_details);  // renderer/renderer.cpp
SBX_SETTING_BOOL(native_renderer_no_alpha_test_pipelines, true, "Renderer", "Caching",
                 "Draws without an alpha test use pipelines without its discard (early depth).");

namespace renderer {

namespace {

// Per frame in flight: draw constants in blocks of this size (about 7,000
// draws); a frame that fills its blocks gets another, kept for later frames.
constexpr uint64_t kConstantBlockSize = 64u << 20;

void SetPipelineStateWords(PipelineKey& key, const std::vector<uint32_t>& words) {
  std::memcpy(&key.topology, words.data(), 4 * kPipelineStateWords);
}

// Texture descriptor sets (sets 2 and 3) per pool; the set cache takes
// another when one fills (BeginTextureSets).
constexpr uint32_t kTextureSetsPerPool = 8192;
constexpr uint32_t kTextureDescriptorsPerPool = 32768;

}  // namespace

namespace passes {

std::vector<uint32_t> PipelineStateWords(const PipelineKey& key) {
  std::vector<uint32_t> words(kPipelineStateWords);
  std::memcpy(words.data(), &key.topology, 4 * kPipelineStateWords);
  return words;
}

}  // namespace passes

bool Passes::State::CreateRings() {
  rings.resize(frames_in_flight);
  // As many texture set pools to start with as frames in flight.
  for (uint32_t i = 0; i < frames_in_flight; i++) {
    gpu::BindingPool* pool = CreateTexturePool();
    if (!pool) {
      return false;
    }
    free_set_pools.push_back(pool);
  }
  return true;
}

gpu::BindingPool* Passes::State::CreateTexturePool() {
  gpu::BindingPoolDesc pool_info;
  pool_info.max_sets = kTextureSetsPerPool;
  pool_info.sizes = {{gpu::BindingType::kSampledTexture, kTextureDescriptorsPerPool},
                     {gpu::BindingType::kSampler, kTextureDescriptorsPerPool}};
  gpu::BindingPool* pool = gpu_device->CreateBindingPool(pool_info);
  if (pool) {
    gpu_memory::Created(gpu_memory::Object::kDescriptorPool);
  }
  return pool;
}

void Passes::State::BeginTextureSets() {
  // Pools dropped a full ring of frames ago: every frame that used them is
  // done (each frame's start waits for its slot's last use).
  size_t kept = 0;
  for (RetiredSetPools& r : retired_set_pools) {
    if (r.frame_serial + frames_in_flight <= frame_serial) {
      for (gpu::BindingPool* pool : r.pools) {
        gpu_device->ResetPool(pool);
        free_set_pools.push_back(pool);
      }
    } else {
      retired_set_pools[kept++] = std::move(r);
    }
  }
  retired_set_pools.resize(kept);
  // The texture cache destroyed views (retired frames ago): sets may hold
  // them, and a new view may get one's address, so none is found again.
  const uint64_t destroyed = textures.views_destroyed();
  if (!keep_texture_sets || destroyed != set_views_destroyed ||
      texture_sets.size() > kKeptSets) {
    DropTextureSets();
  }
  set_views_destroyed = destroyed;
}

void Passes::State::DropTextureSets() {
  if (keep_texture_sets && texture_sets.size()) {
    timings::g_cpu.counts[timings::kSetCacheDrops]++;
  }
  texture_sets.Clear();
  for (LastTextureSet& last : last_texture_sets) {
    last.set = nullptr;
  }
  if (!set_pools.empty()) {
    retired_set_pools.push_back({frame_serial, std::move(set_pools)});
    set_pools.clear();
  }
}

gpu::BindingSet* Passes::State::AllocateTextureSet(gpu::BindingLayout* layout) {
  if (!set_pools.empty()) {
    if (gpu::BindingSet* set = gpu_device->AllocateSet(set_pools.back(), layout)) {
      return set;
    }
  }
  // The pool in use is full: a free one, or a new one.
  gpu::BindingPool* pool = nullptr;
  if (!free_set_pools.empty()) {
    pool = free_set_pools.back();
    free_set_pools.pop_back();
  } else {
    pool = CreateTexturePool();
    if (!pool) {
      return nullptr;
    }
    SBX_LOG_INFO_IF(native_renderer_log_details,
                    "renderer: texture sets: pool {} made ({} sets each)",
                    set_pools.size() + free_set_pools.size() + 1, kTextureSetsPerPool);
  }
  set_pools.push_back(pool);
  return gpu_device->AllocateSet(pool, layout);
}

// Called once constants_layout exists (CreateDescriptors).
bool Passes::State::CreateConstantBlock(Ring& ring) {
  ConstantBlock block;
  block.buffer = gpu_device->CreateBuffer(
      {kConstantBlockSize, gpu::kBufferUniform, gpu::Memory::kUpload, "draw constants"});
  if (!block.buffer) {
    return false;
  }
  block.mapped = block.buffer->mapped();
  gpu_memory::Allocated(gpu_memory::Kind::kConstants, block.buffer->allocated());
  gpu::BindingPoolDesc pool_info;
  pool_info.max_sets = 1;
  pool_info.sizes = {{gpu::BindingType::kUniformBufferDynamic, 5}};
  block.pool = gpu_device->CreateBindingPool(pool_info);
  if (!block.pool) {
    return false;
  }
  gpu_memory::Created(gpu_memory::Object::kDescriptorPool);
  block.set = gpu_device->AllocateSet(block.pool, constants_layout);
  if (!block.set) {
    return false;
  }
  const uint32_t ranges[5] = {uint32_t(sizeof(ShaderSystemConstants)),
                              kFloatConstantsRange, kFloatConstantsRange,
                              kBoolLoopConstantsRange, kFetchConstantsRange};
  gpu::BindingWrite writes[5];
  for (uint32_t i = 0; i < 5; i++) {
    writes[i].set = block.set;
    writes[i].binding = i;
    writes[i].type = gpu::BindingType::kUniformBufferDynamic;
    writes[i].buffer = block.buffer;
    writes[i].offset = 0;
    writes[i].range = ranges[i];
  }
  gpu_device->WriteBindings(writes);
  ring.blocks.push_back(block);
  return true;
}

bool Passes::State::CreateDescriptors() {
  gpu::BindingPoolDesc pool_info;
  pool_info.max_sets = frames_in_flight;
  pool_info.sizes = {{gpu::BindingType::kStorageBuffer, frames_in_flight}};
  pool = gpu_device->CreateBindingPool(pool_info);
  if (!pool) {
    return false;
  }
  constexpr uint32_t kBoth = gpu::kStageVertex | gpu::kStagePixel;

  // Set 0: guest memory. Read only: D3D12 reads it through a shader resource
  // view (it's in upload memory).
  const gpu::BindingDesc shared{0, gpu::BindingType::kStorageBuffer, 1, kBoth, true};
  shared_memory_layout = gpu_device->CreateBindingLayout({&shared, 1});
  if (!shared_memory_layout) {
    return false;
  }
  // Set 1: system, vertex float, pixel float, bool/loop and fetch constants.
  gpu::BindingDesc constants[5];
  for (uint32_t i = 0; i < 5; i++) {
    constants[i] = {i, gpu::BindingType::kUniformBufferDynamic, 1, kBoth};
  }
  constants_layout = gpu_device->CreateBindingLayout(constants);
  if (!constants_layout) {
    return false;
  }

  for (GuestMirror& mirror : mirrors) {
    mirror.set = gpu_device->AllocateSet(pool, shared_memory_layout);
    if (!mirror.set) {
      return false;
    }
    gpu::BindingWrite write;
    write.set = mirror.set;
    write.binding = 0;
    write.type = gpu::BindingType::kStorageBuffer;
    write.buffer = mirror.drawn();
    gpu_device->WriteBindings({&write, 1});
  }

  for (Ring& ring : rings) {
    if (!CreateConstantBlock(ring)) {
      return false;
    }
  }

  gpu::SamplerDesc sampler_info;
  sampler_info.mag = gpu::Filter::kLinear;
  sampler_info.min = gpu::Filter::kLinear;
  sampler_info.address_u = sampler_info.address_v = sampler_info.address_w =
      gpu::AddressMode::kRepeat;
  sampler_info.max_lod = gpu::SamplerDesc::kNoLodClamp;
  sampler = gpu_device->CreateSampler(sampler_info);
  return sampler != nullptr;
}

bool Passes::State::CreateDummyTextures() {
  constexpr uint32_t kUsage = gpu::kTextureSampled | gpu::kTextureCopyDest;
  for (auto* set : {&dummy_2d_array, &zero_2d_array}) {
    Image& array = set[0];
    Image& volume = set == &dummy_2d_array ? dummy_3d : zero_3d;
    Image& cube = set == &dummy_2d_array ? dummy_cube : zero_cube;
    if (!CreateImage(array, gpu::TextureType::k2D, gpu::ViewType::k2DArray,
                     gpu::Format::kR8G8B8A8Unorm, {1, 1, 1}, 1, kUsage, gpu::kAspectColor) ||
        !CreateImage(volume, gpu::TextureType::k3D, gpu::ViewType::k3D, gpu::Format::kR8G8B8A8Unorm,
                     {1, 1, 1}, 1, kUsage, gpu::kAspectColor) ||
        !CreateImage(cube, gpu::TextureType::k2D, gpu::ViewType::kCube, gpu::Format::kR8G8B8A8Unorm,
                     {1, 1, 1}, 6, kUsage, gpu::kAspectColor, true)) {
      return false;
    }
  }
  // Cleared to white or zero once, left readable.
  gpu::CommandList* commands = gpu_device->BeginImmediate();
  const float white[4] = {1.0f, 1.0f, 1.0f, 1.0f}, zero[4] = {};
  struct ToClear {
    gpu::Texture* image;
    uint32_t layers;
    const float* value;
  };
  for (auto [image, layers, value] :
       {ToClear{dummy_2d_array.image, 1, white}, ToClear{dummy_3d.image, 1, white},
        ToClear{dummy_cube.image, 6, white}, ToClear{zero_2d_array.image, 1, zero},
        ToClear{zero_3d.image, 1, zero}, ToClear{zero_cube.image, 6, zero}}) {
    gpu::TextureBarrier barrier;
    barrier.texture = image;
    barrier.src_access = gpu::kAccessNone;
    barrier.dst_access = gpu::kAccessTransferWrite;
    barrier.old_layout = gpu::Layout::kUndefined;
    barrier.new_layout = gpu::Layout::kCopyDest;
    barrier.mips = 1;
    barrier.layers = layers;
    commands->Barrier(gpu::kSyncTop, gpu::kSyncTransfer, {&barrier, 1});
    gpu::ClearRange range{gpu::kAspectColor, 0, 1, 0, layers};
    commands->ClearColorTexture(image, gpu::Layout::kCopyDest, value, range);
    barrier.src_access = gpu::kAccessTransferWrite;
    barrier.dst_access = gpu::kAccessShaderRead;
    barrier.old_layout = gpu::Layout::kCopyDest;
    barrier.new_layout = gpu::Layout::kShaderRead;
    commands->Barrier(gpu::kSyncTransfer, gpu::kSyncVertexShader | gpu::kSyncPixelShader,
                      {&barrier, 1});
  }
  gpu_device->SubmitImmediate(commands);
  return true;
}

gpu::BindingLayout* Passes::State::GetTextureLayout(const TranslatedShader* shader,
                                                    uint32_t stage) {
  // Kept on the shader (shaders are never freed, and have one stage).
  gpu::BindingLayout** cached = nullptr;
  if (shader) {
    cached = &shader->texture_layout;
    if (*cached) {
      return *cached;
    }
  }
  // Keyed by stage, the image types and the sampler count.
  std::string key(1, char(stage));
  if (shader) {
    for (const ShaderTexture& texture : shader->textures) {
      key += char('0' + uint32_t(texture.view_type));
    }
    key += ':' + std::to_string(shader->samplers.size());
  }
  gpu::BindingLayout*& layout = texture_layouts[key];
  if (layout) {
    if (cached) {
      *cached = layout;
    }
    return layout;
  }
  std::vector<gpu::BindingDesc> bindings;
  if (shader) {
    for (uint32_t i = 0; i < shader->textures.size(); i++) {
      bindings.push_back({i, gpu::BindingType::kSampledTexture, 1, stage});
    }
    for (uint32_t i = 0; i < shader->samplers.size(); i++) {
      bindings.push_back(
          {uint32_t(shader->textures.size() + i), gpu::BindingType::kSampler, 1, stage});
    }
  }
  layout = gpu_device->CreateBindingLayout(bindings);
  if (cached) {
    *cached = layout;
  }
  return layout;
}

gpu::BindingSet* Passes::State::GetTextureSet(uint8_t* base, const TranslatedShader* shader,
                                              gpu::BindingLayout* layout, uint32_t stage) {
  LastTextureSet& last = last_texture_sets[stage];
  const uint32_t* fetch = &regs.values[reg::kFetchConstants];
  if (kept_recording_on && shader) {
    for (const ShaderTexture& texture : shader->textures) {
      sampled_pages.insert(PageOf(fetch + 6 * texture.fetch_constant));
    }
  }
  uint64_t generation = textures.generation();
  uint64_t sampler_generation = textures.sampler_generation();
  if (reuse_texture_sets && last.set && last.shader == shader && last.layout == layout &&
      last.generation == generation && last.sampler_generation == sampler_generation) {
    bool same = true;
    for (uint32_t mask = last.fetch_mask; mask && same; mask &= mask - 1) {
      uint32_t i = 6 * uint32_t(std::countr_zero(mask));
      same = !std::memcmp(last.fetch + i, fetch + i, 24);
    }
    if (same) {
      return last.set;
    }
  }
  uint64_t unkept = textures.unkept_answers();
  gpu::BindingSet* set = BuildTextureSet(base, shader, layout);
  if (shader != last.shader) {
    last.shader = shader;
    last.fetch_mask = 0;
    if (shader) {
      for (const ShaderTexture& texture : shader->textures) {
        last.fetch_mask |= 1u << (texture.fetch_constant & 31);
      }
      for (const ShaderSampler& sampler : shader->samplers) {
        last.fetch_mask |= 1u << (sampler.fetch_constant & 31);
      }
    }
  }
  last.layout = layout;
  last.generation = generation;
  last.sampler_generation = sampler_generation;
  for (uint32_t mask = last.fetch_mask; mask; mask &= mask - 1) {
    uint32_t i = 6 * uint32_t(std::countr_zero(mask));
    std::memcpy(last.fetch + i, fetch + i, 24);
  }
  last.set = textures.unkept_answers() == unkept && !(hide_cubes && shader) ? set : nullptr;
  return set;
}

gpu::BindingSet* Passes::State::BuildTextureSet(uint8_t* base, const TranslatedShader* shader,
                                                gpu::BindingLayout* layout) {
  // Placeholders for what can't be had.
  size_t texture_count = shader ? shader->textures.size() : 0;
  size_t sampler_count = shader ? shader->samplers.size() : 0;
  // A 3D surface's material takes the surface filtering (anisotropy, mip bias).
  const bool surface = shader && InfoOf(*shader).family != kOtherShader;
  std::vector<SetBinding>& infos = set_infos;
  infos.assign(texture_count + sampler_count, {});
  for (size_t i = 0; i < texture_count; i++) {
    const ShaderTexture& texture = shader->textures[i];
    const uint32_t* fetch =
        &regs.values[reg::kFetchConstants + 6 * texture.fetch_constant];
    // The translator binds a signed and an unsigned view of each texture:
    // both get the unsigned one, as this game's textures have no signed
    // components (logged if they do).
    size_t same = 0;
    while (same < i && (shader->textures[same].fetch_constant != texture.fetch_constant ||
                        shader->textures[same].view_type != texture.view_type)) {
      same++;
    }
    if (same < i) {
      // Field by field: a whole copy's 8-byte read stalled on the 4-byte
      // store of the layout just made.
      infos[i] = {nullptr, infos[same].view, gpu::Layout::kShaderRead};
      continue;
    }
    // Counts texture cache requests, not the copies above.
    if (log_texture_bindings) {
      uint32_t extra[4] = {uint32_t(texture.view_type), 0, 0, 0};
      CountBinding(true, texture.fetch_constant, fetch, extra);
    }
    gpu::TextureView* view =
        hide_cubes && texture.view_type == gpu::ViewType::kCube
            ? nullptr
            : textures.GetView(base, fetch, texture.view_type, texture.fetch_constant);
    bool mismatched = false;
    if (uint64_t total = textures.mismatched_total(); total != mismatched_seen) {
      mismatched = true;
      mismatched_seen = total;
    }
    // Which shaders sample a texture of another dimension than declared.
    if (mismatched && mismatch_lines.size() < 20 && base::InfoLogEnabled()) {
      std::string key = std::format(
          "{} shader {:016X} fetch constant {} declares view type {}; texture {:08X} format {} "
          "dimension {} {}x{}",
          shader->stage == ShaderStage::kVertex ? "vertex" : "pixel", shader->hash,
          texture.fetch_constant, int(texture.view_type), fetch[1] & 0xFFFFF000u, fetch[1] & 0x3F,
          (fetch[5] >> 9) & 3, (fetch[2] & 0x1FFF) + 1, ((fetch[2] >> 13) & 0x1FFF) + 1);
      if (mismatch_lines.insert(key).second) {
        SBX_LOG_INFO_IF(native_renderer_log_details,
                        "renderer: dimension mismatch: {} (frame {})", key, frames);
      }
    }
    if (!view && mismatched) {
      view = texture.view_type == gpu::ViewType::k3D     ? zero_3d.view
             : texture.view_type == gpu::ViewType::kCube ? zero_cube.view
                                                         : zero_2d_array.view;
    } else if (!view) {
      view = texture.view_type == gpu::ViewType::k3D     ? dummy_3d.view
             : texture.view_type == gpu::ViewType::kCube ? dummy_cube.view
                                                         : dummy_2d_array.view;
    }
    infos[i] = {nullptr, view, gpu::Layout::kShaderRead};
  }
  for (size_t i = 0; i < sampler_count; i++) {
    const ShaderSampler& binding = shader->samplers[i];
    const uint32_t* fetch =
        &regs.values[reg::kFetchConstants + 6 * binding.fetch_constant];
    if (log_texture_bindings) {
      uint32_t extra[4] = {binding.mag_filter, binding.min_filter, binding.mip_filter,
                           binding.aniso_filter};
      CountBinding(false, binding.fetch_constant, fetch, extra);
    }
    gpu::Sampler* texture_sampler =
        textures.GetSampler(fetch, {binding.fetch_constant, binding.mag_filter, binding.min_filter,
                                    binding.mip_filter, binding.aniso_filter, surface});
    infos[texture_count + i] = {texture_sampler ? texture_sampler : sampler, nullptr,
                                gpu::Layout::kUndefined};
  }

  // One set per distinct contents a frame, keyed by fields, not the structs'
  // padded bytes.
  std::vector<uint64_t>& key = set_key;
  key.clear();
  key.push_back(uint64_t(reinterpret_cast<uintptr_t>(layout)));
  for (const SetBinding& info : infos) {
    key.push_back(uint64_t(reinterpret_cast<uintptr_t>(info.sampler)));
    key.push_back(uint64_t(reinterpret_cast<uintptr_t>(info.view)));
    key.push_back(uint64_t(info.layout));
  }
  uint64_t made = 0;
  auto [set, added] =
      texture_sets.FindOrAdd(key.data(), uint32_t(key.size()), frame_serial, &made);
  if (log_texture_bindings) {
    binding_counts.sets++;
    binding_counts.sets_found += !added;
  }
  if (!added) {
    // Lookups answered by a set made in an earlier frame.
    timings::g_cpu.counts[timings::kSetsKept] += made != frame_serial;
    return *set;
  }
  timings::g_cpu.counts[timings::kSetsMade]++;
  *set = AllocateTextureSet(layout);
  if (!*set) {
    DropTextureSets();  // not found again as an empty slot
    return nullptr;
  }
  std::vector<gpu::BindingWrite>& writes = set_writes;
  writes.assign(infos.size(), {});
  for (size_t i = 0; i < infos.size(); i++) {
    writes[i].set = *set;
    writes[i].binding = uint32_t(i);
    if (i < texture_count) {
      writes[i].type = gpu::BindingType::kSampledTexture;
      writes[i].view = infos[i].view;
    } else {
      writes[i].type = gpu::BindingType::kSampler;
      writes[i].sampler = infos[i].sampler;
    }
  }
  if (!writes.empty()) {
    gpu_device->WriteBindings(writes);
  }
  return *set;
}

gpu::PipelineLayout* Passes::State::GetPipelineLayout(gpu::BindingLayout* vertex,
                                                      gpu::BindingLayout* pixel) {
  if (last_pipeline_layout && last_layout_sets[0] == vertex && last_layout_sets[1] == pixel) {
    return last_pipeline_layout;
  }
  gpu::PipelineLayout*& layout = pipeline_layouts[{vertex, pixel}];
  if (!layout) {
    gpu::BindingLayout* sets[4] = {shared_memory_layout, constants_layout, vertex, pixel};
    layout = gpu_device->CreatePipelineLayout(sets);
    // The same with the ID pass's push constant (its sets stay compatible).
    id_layouts[layout] = gpu_device->CreatePipelineLayout(sets, {gpu::kStagePixel, 0, 4});
  }
  last_layout_sets[0] = vertex;
  last_layout_sets[1] = pixel;
  last_pipeline_layout = layout;
  return layout;
}

gpu::Shader* Passes::State::GetModule(TranslatedShader* shader) {
  if (!shader) {
    return nullptr;
  }
  if (!shader->module) {
    shader->module = gpu_device->CreateShader(
        shader->stage == ShaderStage::kVertex ? gpu::kStageVertex : gpu::kStagePixel,
        shader->spirv.data(), shader->spirv.size());
  }
  return shader->module;
}

namespace {

// Any thread (the warm-up's worker too). Null if it can't be made.
gpu::Pipeline* CreateDrawPipeline(gpu::Device* device, const PipelineKey& key) {
  gpu::GraphicsPipelineDesc info;
  info.layout = key.layout;
  info.vertex.shader = key.vertex;
  // XE_LIGHT (constant 900; shaders/game/xe_interface.glsl): the draw only
  // adds light. XE_NO_ALPHA_TEST (902): no alpha test, so no discard; given
  // only when set, so other pipelines keep their D3D12 DXIL cache keys.
  const gpu::Specialization pixel_constants[] = {{900, (key.light & kKeyLight) ? 1u : 0u},
                                                 {902, 1u}};
  info.pixel.shader = key.pixel;
  info.pixel.specializations = {pixel_constants, (key.light & kKeyNoAlphaTest) ? 2u : 1u};
  info.topology = key.topology;
  info.primitive_restart = key.primitive_restart;
  info.cull = gpu::CullMode(key.cull_mode);
  info.front_clockwise = key.front_clockwise;
  info.line_width = g_line_width;
  info.line_target[0] = g_line_target[0];
  info.line_target[1] = g_line_target[1];
  info.samples = key.samples;
  info.depth_test = key.z_enable;
  info.depth_write = key.z_write;
  info.depth_compare = key.z_func;  // Xenos' order is the layer's (Vulkan's)
  gpu::BlendState attachment;
  attachment.enable = key.blend_enable;
  attachment.src_color = gpu::BlendFactor(key.src_color);
  attachment.dst_color = gpu::BlendFactor(key.dst_color);
  attachment.color_op = gpu::BlendOp(key.color_op);
  attachment.src_alpha = gpu::BlendFactor(key.src_alpha);
  attachment.dst_alpha = gpu::BlendFactor(key.dst_alpha);
  attachment.alpha_op = gpu::BlendOp(key.alpha_op);
  attachment.write_mask = key.write_mask;
  // View targets: normals never blended; light blended like the color.
  info.blend[0] = attachment;
  info.blend[1] = {};
  info.blend[1].write_mask = key.normals_mask;
  info.blend[2] = attachment;
  info.blend[2].write_mask = key.light_mask;
  bool has_color = key.color_format != gpu::Format::kUndefined;
  info.color_count = has_color ? (key.normals ? 3 : 1) : 0;
  info.color_formats[0] = key.color_format;
  info.color_formats[1] = kNormalsFormat;
  info.color_formats[2] = kLightFormat;
  // Depth bias is set per draw.
  info.depth_bias = key.depth;
  info.depth_format = key.depth ? kDepthFormat : gpu::Format::kUndefined;
  return device->CreateGraphicsPipeline(info);
}

}  // namespace

namespace passes {

// The game's lines (the garage's power and torque graphs) are one pixel
// wide at 720p; drawn as wide as the resolution scale where the GPU has wide
// lines. Set once by Passes::Init, before any pipeline.
float g_line_width = 1.0f;
float g_line_target[2] = {};  // the frame's size in pixels (D3D12's wide lines)

}  // namespace passes

gpu::Pipeline* Passes::State::GetPipeline(const PipelineKey& key, bool* made) {
  if (made) {
    *made = false;
  }
  auto found = pipelines.find(key);
  if (found != pipelines.end()) {
    return found->second;
  }
  // The warm-up may have just made it.
  if (!warm_done || warm_taken < warm_queued) {
    TakeWarmPipelines();
    found = pipelines.find(key);
    if (found != pipelines.end()) {
      return found->second;
    }
  }
  ScopedCost cost(g_frame_costs.pipeline_ns);
  g_frame_costs.pipelines++;
  gpu::Pipeline* pipeline = CreateDrawPipeline(gpu_device, key);
  pipelines.emplace(key, pipeline);
  if (pipeline) {
    stats.pipelines++;
    gpu_memory::Created(gpu_memory::Object::kPipeline);
    if (made) {
      *made = true;
    }
  }
  return pipeline;
}

bool Passes::State::Reserve(uint64_t size, uint32_t& offset, uint8_t*& data) {
  uint64_t alignment =
      std::max<uint64_t>(gpu_device->caps().min_uniform_buffer_offset_alignment, 16);
  uint64_t start = (ring_offset + alignment - 1) / alignment * alignment;
  if (start + size > kConstantBlockSize) {
    return false;
  }
  ring_offset = start + size;
  offset = uint32_t(start);
  data = constant_block().mapped + start;
  return true;
}

bool Passes::State::ReserveDrawConstants() {
  uint64_t alignment =
      std::max<uint64_t>(gpu_device->caps().min_uniform_buffer_offset_alignment, 16);
  constexpr uint64_t kDrawConstants = sizeof(ShaderSystemConstants) +
                                      2 * kFloatConstantsRange + kBoolLoopConstantsRange +
                                      kFetchConstantsRange;
  if (ring_offset + kDrawConstants + 5 * alignment <= kConstantBlockSize) {
    return true;
  }
  Ring& ring = rings[frame];
  if (ring.block + 1 == ring.blocks.size()) {
    if (!CreateConstantBlock(ring)) {
      return false;
    }
    SBX_LOG_INFO_IF(native_renderer_log_details,
                    "renderer: frame {} constants: block {} added ({} MB each)", frame,
                    ring.blocks.size(), kConstantBlockSize >> 20);
  }
  ring.block++;
  ring_offset = 0;
  std::fill(std::begin(last_constants.valid), std::end(last_constants.valid), false);
  constant_dedupe.Clear();  // its offsets are the last block's
  return true;
}

bool Passes::State::PlaceConstants(uint32_t block, const void* bytes, uint32_t size,
                                   uint32_t range, uint32_t& offset, bool copied, bool same) {
  LastConstants& last = last_constants;
  uint8_t* copy = last.bytes[block];
  if (!copied) {
    same = last.valid[block] && last.sizes[block] == size && !std::memcmp(copy, bytes, size);
  }
  // (A block with nothing to read can point anywhere.)
  if (reuse_constants && last.valid[block] &&
      (size == 0 || (same && last.sizes[block] == size))) {
    offset = last.offsets[block];
    stats.constants_reused[block]++;
    return true;
  }
  // The same bytes placed earlier this frame, by another draw: shared.
  uint64_t hash = 0;
  const bool dedupe = dedupe_constants && reuse_constants && size > 0 && dedupe_block[block];
  if (dedupe) {
    const uint8_t* source = copied ? copy : static_cast<const uint8_t*>(bytes);
    dedupe_tries[block]++;
    if (const uint32_t found = constant_dedupe.Find(source, size, range, hash);
        found != UINT32_MAX) {
      dedupe_hits[block]++;
      if (!copied) {
        std::memcpy(copy, bytes, size);
      }
      offset = found;
      last.valid[block] = true;
      last.offsets[block] = offset;
      last.sizes[block] = size;
      timings::g_cpu.counts[timings::kConstantsShared]++;
      return true;
    }
  }
  uint8_t* data;
  if (!Reserve(range, offset, data)) {
    last.valid[block] = false;
    return false;
  }
  if (!copied) {
    std::memcpy(copy, bytes, size);
  }
  std::memcpy(data, copy, size);
  last.valid[block] = true;
  last.offsets[block] = offset;
  last.sizes[block] = size;
  stats.constant_bytes += size;
  if (dedupe) {
    constant_dedupe.Add(copy, size, range, hash, offset);
  }
  timings::g_cpu.counts[timings::kConstantsWritten]++;
  return true;
}

void Passes::State::BeginConstantDedupe() {
  constant_dedupe.Clear();
  for (uint32_t b = 0; b < 5; b++) {
    if (dedupe_tries[b] >= 32) {
      dedupe_block[b] = dedupe_hits[b] * 10 >= dedupe_tries[b];
    }
    if (frame_serial % 64 == 0) {
      dedupe_block[b] = true;  // looked at again
    }
    dedupe_tries[b] = dedupe_hits[b] = 0;
  }
}

void Passes::State::StartPipelineWarmUp() {
  // Shaders, modules and layouts on the render thread (quick: ports and the
  // shader disk cache); only the pipelines on the worker.
  auto start = std::chrono::steady_clock::now();
  std::vector<PipelineKey> keys;
  uint32_t missing = 0;
  for (const PipelineRecord& r : pipeline_list.records()) {
    const std::vector<uint8_t>* vertex_ucode = pipeline_list.Microcode(r.vertex_hash);
    const std::vector<uint8_t>* pixel_ucode =
        r.pixel_hash ? pipeline_list.Microcode(r.pixel_hash) : nullptr;
    if (!vertex_ucode || (r.pixel_hash && !pixel_ucode)) {
      missing++;
      continue;
    }
    ShaderCache::Interface interface;
    interface.interpolator_mask = r.interpolator_mask;
    interface.param_gen_interpolator = r.param_gen_interpolator;
    interface.param_gen_point = r.param_gen_point;
    interface.rectangle_list = r.rectangle_list;
    TranslatedShader* vertex =
        shaders->Get(ShaderStage::kVertex, vertex_ucode->data(), uint32_t(vertex_ucode->size()),
                     r.vertex_hash, r.vertex_num_reg, interface);
    TranslatedShader* pixel =
        pixel_ucode ? shaders->Get(ShaderStage::kPixel, pixel_ucode->data(),
                                   uint32_t(pixel_ucode->size()), r.pixel_hash, r.pixel_num_reg,
                                   interface)
                    : nullptr;
    if (!vertex || (pixel_ucode && !pixel)) {
      missing++;
      continue;
    }
    gpu::BindingLayout* vertex_layout = GetTextureLayout(vertex, gpu::kStageVertex);
    gpu::BindingLayout* pixel_layout = GetTextureLayout(pixel, gpu::kStagePixel);
    if (!vertex_layout || !pixel_layout) {
      missing++;
      continue;
    }
    // Filled as Draw fills it.
    PipelineKey key;
    std::memset(&key, 0, sizeof(key));
    key.vertex = GetModule(vertex);
    key.pixel = GetModule(pixel);
    key.layout = GetPipelineLayout(vertex_layout, pixel_layout);
    SetPipelineStateWords(key, r.state);
    if (!key.vertex || (pixel && !key.pixel) || !key.layout || pipelines.count(key)) {
      continue;
    }
    keys.push_back(key);
  }
  double prepare_ms =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  SBX_LOG_INFO("renderer: pipeline warm-up: {} pipelines to make ({} of the list's {} "
               "without their shaders), shaders ready in {:.0f} ms",
               keys.size(), missing, pipeline_list.records().size(), prepare_ms);
  if (keys.empty()) {
    return;
  }
  warm_queued = uint32_t(keys.size());
  warm_done = false;
  warm_start = std::chrono::steady_clock::now();
  // Modules and layouts live as long as the renderer; the driver
  // synchronizes the pipeline cache (D3D12: the DXC compiles run side by
  // side, one compiler each). Workers: the hardware threads but two (the
  // game's main and render threads), at least one; each takes the next key.
  const uint32_t threads = std::max(std::thread::hardware_concurrency(), 3u) - 2;
  const uint32_t workers = std::min<uint32_t>(threads, uint32_t(keys.size()));
  auto shared = std::make_shared<const std::vector<PipelineKey>>(std::move(keys));
  auto next = std::make_shared<std::atomic<size_t>>(0);
  warm_workers = workers;
  SBX_LOG_INFO_IF(native_renderer_log_details, "renderer: pipeline warm-up: {} workers",
                  workers);
  for (uint32_t w = 0; w < workers; w++) {
    std::thread([this, shared, next] {
      // Below the game's threads: the menu's first frames often come while
      // the warm-up still runs.
      SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_LOW);
      for (size_t i; !warm_stop && (i = next->fetch_add(1)) < shared->size();) {
        const PipelineKey& key = (*shared)[i];
        gpu::Pipeline* pipeline = CreateDrawPipeline(gpu_device, key);
        std::lock_guard lock(warm_mutex);
        warm_ready.emplace_back(key, pipeline);
      }
      // The last worker out ends the warm-up.
      if (warm_workers.fetch_sub(1) == 1) {
        warm_done = true;
      }
    }).detach();
  }
}

void Passes::State::TakeWarmPipelines() {
  std::vector<std::pair<PipelineKey, gpu::Pipeline*>> ready;
  {
    std::lock_guard lock(warm_mutex);
    ready.swap(warm_ready);
  }
  for (const auto& [key, pipeline] : ready) {
    warm_taken++;
    if (!pipeline) {
      continue;
    }
    auto [it, added] = pipelines.try_emplace(key, pipeline);
    if (added) {
      stats.pipelines++;
      gpu_memory::Created(gpu_memory::Object::kPipeline);
    } else {
      // A draw needed it first and made it itself.
      warm_duplicates++;
      gpu_device->Destroy(pipeline);
    }
  }
  if (!ready.empty() && warm_done && warm_taken == warm_queued) {
    SBX_LOG_INFO("renderer: pipeline warm-up: {} pipelines made in {:.0f} ms ({} were "
                 "needed by draws first)",
                 warm_queued,
                 std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() -
                                                           warm_start)
                     .count(),
                 warm_duplicates);
  }
}

void Passes::State::OpenPipelineCache() {
  std::vector<uint8_t> data;
  if (!pipeline_cache_file.empty()) {
    if (std::FILE* in = OpenFile(pipeline_cache_file, "rb")) {
      uint8_t buffer[65536];
      while (size_t n = std::fread(buffer, 1, sizeof(buffer), in)) {
        data.insert(data.end(), buffer, buffer + n);
      }
      std::fclose(in);
    }
  }
  // The device rejects another device's or driver's data.
  const bool matches = gpu_device->LoadPipelineCache(data);
  pipeline_cache_open = true;
  pipeline_cache_saved = std::chrono::steady_clock::now();
  if (!pipeline_cache_file.empty()) {
    SBX_LOG_INFO("renderer: pipeline disk cache {}: {}", pipeline_cache_file.string(),
                 matches        ? std::format("{} KB loaded", data.size() / 1024)
                 : data.empty() ? std::string("new")
                               : std::string("another device's or driver's; starting over"));
  }
}

void Passes::State::MaybeSavePipelineCache() {
  size_t made = pipelines.size() + resolve_pipelines.size() + id_pipelines.size();
  auto now = std::chrono::steady_clock::now();
  if (!pipeline_cache_open || pipeline_cache_file.empty() ||
      made == pipeline_cache_saved_pipelines ||
      now - pipeline_cache_saved < std::chrono::seconds(10)) {
    return;
  }
  pipeline_cache_saved_pipelines = made;
  pipeline_cache_saved = now;
  SavePipelineCache();
}

void Passes::State::SavePipelineCache() {
  if (!pipeline_cache_open || pipeline_cache_file.empty()) {
    return;
  }
  std::lock_guard lock(pipeline_cache_save_mutex);
  std::vector<uint8_t> data = gpu_device->PipelineCacheData();
  const size_t size = data.size();
  if (data.empty()) {
    return;
  }
  // Written aside and renamed over, so an exit mid-write leaves the old file.
  std::filesystem::path temporary = pipeline_cache_file;
  temporary += ".tmp";
  std::FILE* out = OpenFile(temporary, "wb");
  bool written = out && std::fwrite(data.data(), 1, size, out) == size;
  if (out) {
    written = std::fclose(out) == 0 && written;
  }
  std::error_code error;
  if (written) {
    std::filesystem::rename(temporary, pipeline_cache_file, error);
  }
  if (!written || error) {
    SBX_LOG_WARN("renderer: pipeline disk cache: couldn't write {}",
                 pipeline_cache_file.string());
  }
}

}  // namespace renderer
