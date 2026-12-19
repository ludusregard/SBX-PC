// Looking into a frame: the shader ID view, draws watched between frames, frame
// dumps, the counts behind the --native_renderer_log_* settings, and the
// switches that hide or skip draws.

#include "renderer/passes_state.h"

#include "base/log.h"

#include "renderer/generated_id_frag.h"
#include "renderer/generated_shader_id_view_frag.h"

#include <cstdio>
#include <format>

namespace renderer {

void Passes::State::CountBinding(bool view, uint32_t slot, const uint32_t* fetch,
                                 const uint32_t extra[4]) {
  TextureBindingCounts& c = binding_counts;
  uint64_t generation = textures.generation();
  uint32_t words[10];
  std::memcpy(words, fetch, 24);
  std::memcpy(words + 6, extra, 16);
  LastBinding& last = (view ? last_view : last_sampler)[slot & 31];
  bool same_words = last.valid && !std::memcmp(last.words, words, sizeof(words));
  // Samplers don't depend on textures: no generation.
  bool same = same_words && (!view || last.generation == generation);
  std::memcpy(last.words, words, sizeof(words));
  last.generation = generation;
  last.valid = true;
  uint64_t hash = base::Hash64(words, sizeof(words));
  if (view) {
    c.views++;
    c.view_same_slot += same;
    c.view_same_slot_words += same_words;
    auto [it, added] = views_seen.try_emplace(hash, generation);
    c.view_seen += !added && it->second == generation;
    it->second = generation;
    if (views_seen.size() > (1u << 20)) {
      views_seen.clear();
    }
  } else {
    c.samplers++;
    c.sampler_same_slot += same;
    c.sampler_seen += !samplers_seen.insert(hash).second;
  }
}

void Passes::State::CountShaderLookup(const ShaderKey keys[2], const uint64_t hashes[2],
                                      uint32_t program_control, uint32_t context_misc,
                                      bool point, bool rectangle_list) {
  ShaderLookupCounts& c = lookup_counts;
  LastLookup& last = last_lookup;
  c.draws++;
  c.copies += keys[0].copy;
  uint64_t key_hashes[2];
  for (int stage = 0; stage < 2; stage++) {
    key_hashes[stage] = base::Hash64(&keys[stage], sizeof(ShaderKey));
    c.same[stage] += last.valid && last.key[stage] == key_hashes[stage];
    auto [it, added] =
        shaders_seen[stage].try_emplace(key_hashes[stage], ShaderSeen{hashes[stage], 0});
    if (!added) {
      c.seen[stage]++;
      if (it->second.hash != hashes[stage]) {
        bool patched = it->second.patches != g_vertex_shader_patches;
        c.stale[stage]++;
        c.stale_patched[stage] += patched;
        if (!patched && !c.stale_sample[stage].object) {
          c.stale_sample[stage] = keys[stage];
          c.stale_hashes[stage][0] = it->second.hash;
          c.stale_hashes[stage][1] = hashes[stage];
        }
        it->second.hash = hashes[stage];
      }
    }
    it->second.patches = g_vertex_shader_patches;
  }
  // The whole lookup: both stages' keys and what the interface depends on.
  uint64_t lookup[4] = {key_hashes[0], key_hashes[1],
                        uint64_t(program_control) << 32 | context_misc,
                        uint64_t(point) | uint64_t(rectangle_list) << 1};
  uint64_t lookup_hash = base::Hash64(lookup, sizeof(lookup));
  c.lookup_same += last.valid && last.lookup == lookup_hash;
  c.lookup_seen += !lookups_seen.insert(lookup_hash).second;
  last = {{key_hashes[0], key_hashes[1]}, lookup_hash, true};
}

void Passes::State::CountDrawBindings(const TranslatedShader* vertex,
                                      const TranslatedShader* pixel) {
  TextureBindingCounts& c = binding_counts;
  const uint32_t* fetch = &regs.values[reg::kFetchConstants];
  uint64_t generation = textures.generation();
  LastDraw& last = last_draw;
  auto stage_same = [&](const TranslatedShader* shader, const TranslatedShader* last_shader) {
    if (!last.valid || shader != last_shader) {
      return false;
    }
    if (!shader) {
      return true;
    }
    for (const ShaderTexture& texture : shader->textures) {
      uint32_t i = 6 * (texture.fetch_constant & 31);
      if (std::memcmp(last.fetch + i, fetch + i, 24)) {
        return false;
      }
    }
    for (const ShaderSampler& sampler : shader->samplers) {
      uint32_t i = 6 * (sampler.fetch_constant & 31);
      if (std::memcmp(last.fetch + i, fetch + i, 24)) {
        return false;
      }
    }
    return true;
  };
  bool vertex_same = stage_same(vertex, last.vertex);
  bool pixel_same = stage_same(pixel, last.pixel);
  bool same_generation = last.generation == generation;
  c.draws++;
  c.draws_textured += (vertex && (!vertex->textures.empty() || !vertex->samplers.empty())) ||
                      (pixel && (!pixel->textures.empty() || !pixel->samplers.empty()));
  c.draws_same_words += vertex_same && pixel_same;
  c.draws_same += vertex_same && pixel_same && same_generation;
  c.vertex_same += vertex_same && same_generation;
  c.pixel_same += pixel_same && same_generation;
  last.vertex = vertex;
  last.pixel = pixel;
  last.generation = generation;
  std::memcpy(last.fetch, fetch, sizeof(last.fetch));
  last.valid = true;
}

const std::pair<material_names::Material, uint32_t>& Passes::State::MaterialOf(
    uint8_t* base, const TranslatedShader* pixel) {
  // Samplers 0 to 2 are the material's textures; the environment, the
  // shadows and the projectors are past them.
  std::array<const uint32_t*, 3> fetches{};
  uint64_t key[4] = {pixel ? pixel->hash : 0};
  if (pixel) {
    for (const ShaderTexture& texture : pixel->textures) {
      const uint32_t n = texture.fetch_constant;
      if (n < 3) {
        fetches[n] = &regs.values[reg::kFetchConstants + 6 * n];
        key[1 + n] = uint64_t(fetches[n][1]) << 32 | fetches[n][2];
      }
    }
  }
  auto [at, added] = id_materials.try_emplace(base::Hash64(key, sizeof(key)));
  if (added) {
    auto& [material, id] = at->second;
    material = material_names::Describe(base, key[0], fetches);
    const uint64_t hash = base::Hash64(material.name.data(), material.name.size());
    id = uint32_t(hash ^ (hash >> 32));
  }
  return at->second;
}

gpu::Pipeline* Passes::State::GetIdPipeline(const IdDraw& draw) {
  PipelineKey key = draw.key;
  key.pixel = nullptr;
  key.blend_enable = key.write_mask = 0;
  key.src_color = key.dst_color = key.src_alpha = key.dst_alpha = gpu::BlendFactor(0);
  key.color_op = key.alpha_op = gpu::BlendOp(0);
  key.color_format = gpu::Format::kUndefined;
  key.samples = gpu::SampleCount(0);
  key.normals = key.normals_mask = key.light_mask = key.light = 0;
  auto [it, added] = id_pipelines.try_emplace(key, nullptr);
  if (!added) {
    return it->second;
  }
  if (!id_pixel) {
    id_pixel = MakeShader(gpu::kStagePixel, k_id_frag, sizeof(k_id_frag));
  }
  gpu::GraphicsPipelineDesc info;
  info.layout = id_layouts[draw.layout];
  info.vertex.shader = draw.vertex;
  info.pixel.shader = id_pixel;
  info.topology = key.topology;
  info.primitive_restart = key.primitive_restart;
  info.cull = gpu::CullMode(key.cull_mode);
  info.front_clockwise = key.front_clockwise;
  info.depth_bias = true;
  info.line_width = g_line_width;
  info.line_target[0] = g_line_target[0];
  info.line_target[1] = g_line_target[1];
  info.samples = gpu::SampleCount::k1;
  info.depth_test = key.z_enable;
  info.depth_write = key.z_write;
  info.depth_compare = key.z_func;
  info.color_count = 1;
  info.color_formats[0] = gpu::Format::kR32Uint;
  info.depth_format = kDepthFormat;
  it->second = gpu_device->CreateGraphicsPipeline(info);
  return it->second;
}

bool Passes::State::CreateIdImages() {
  if (id_image.image) {
    return true;
  }
  // The shown extent holds both the race's main view and the garage's.
  return CreateImage(id_image, gpu::TextureType::k2D, gpu::ViewType::k2D, gpu::Format::kR32Uint,
                     {shown_extent.width, shown_extent.height, 1}, 1,
                     gpu::kTextureColorTarget | gpu::kTextureCopySource | gpu::kTextureSampled,
                     gpu::kAspectColor) &&
         CreateImage(id_depth, gpu::TextureType::k2D, gpu::ViewType::k2D, kDepthFormat,
                     {shown_extent.width, shown_extent.height, 1}, 1, gpu::kTextureDepthTarget,
                     kDepthStencilAspects);
}

void Passes::State::DrawIds(gpu::CommandList* commands) {
  if (!CreateIdImages() || !id_extent.width || !id_extent.height) {
    return;
  }
  EndRendering(commands);
  gpu::Layout color_layout = gpu::Layout::kUndefined, depth_layout = gpu::Layout::kUndefined;
  Transition(commands, id_image.image, gpu::kAspectColor, color_layout, gpu::Layout::kColorTarget);
  Transition(commands, id_depth.image, kDepthStencilAspects, depth_layout,
             gpu::Layout::kDepthTarget);
  // Depth cleared to far: 0 for the game's reversed depth (greater tests).
  bool reversed = false;
  for (const IdDraw& draw : id_draws) {
    reversed |= draw.key.z_enable && (draw.key.z_func == gpu::CompareOp::kGreater ||
                                      draw.key.z_func == gpu::CompareOp::kGreaterOrEqual);
  }
  gpu::RenderingDesc info;
  info.area = {{0, 0}, id_extent};
  info.color_count = 1;
  info.colors[0].view = id_image.view;
  info.colors[0].load = gpu::LoadOp::kClear;
  info.colors[0].clear_is_uint = true;
  info.colors[0].clear_uint[0] = UINT32_MAX;
  info.depth.view = id_depth.view;
  info.depth.load = gpu::LoadOp::kClear;
  info.depth.store = false;
  info.depth.clear_depth = reversed ? 0.0f : 1.0f;
  commands->BeginRendering(info);
  for (const IdDraw& draw : id_draws) {
    gpu::Pipeline* pipeline = GetIdPipeline(draw);
    if (!pipeline) {
      continue;
    }
    gpu::Rect2D scissor = draw.scissor;
    scissor.extent.width = std::min<uint32_t>(
        scissor.extent.width,
        uint32_t(std::max(0, int32_t(id_extent.width) - scissor.offset.x)));
    scissor.extent.height = std::min<uint32_t>(
        scissor.extent.height,
        uint32_t(std::max(0, int32_t(id_extent.height) - scissor.offset.y)));
    commands->SetViewport(draw.viewport);
    commands->SetScissor(scissor);
    commands->SetDepthBias(draw.bias_constant, 0.0f, draw.bias_slope);
    commands->BindPipeline(pipeline);
    gpu::PipelineLayout* layout = id_layouts[draw.layout];
    commands->BindSets(gpu::BindPoint::kGraphics, layout, 0, {draw.sets, 4}, {draw.offsets, 5});
    commands->PushConstants(layout, gpu::kStagePixel, 0, 4, &draw.number);
    commands->BindIndexBuffer(draw_mirror().drawn(), draw.index_offset, draw.index_type);
    commands->DrawIndexed(draw.index_count, 1, 0, 0, 0);
  }
  commands->EndRendering();
  recorded.valid = false;
  Transition(commands, id_image.image, gpu::kAspectColor, color_layout, gpu::Layout::kCopySource);
  id_drawn = true;
}

bool Passes::State::CreateIdViewResources() {
  if (id_view_set) {
    return true;
  }
  if (id_view_failed) {
    return false;
  }
  id_view_failed = true;  // until it's all made
  id_view_set_layout =
      MakeBindingLayout({{0, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel}});
  if (!id_view_set_layout) {
    return false;
  }
  // Push constants: the frame's extent and the ID image's drawn part.
  id_view_layout = MakePipelineLayout({id_view_set_layout}, {gpu::kStagePixel, 0, 16});
  if (!id_view_layout) {
    return false;
  }
  id_view_pool = MakePool(1, {{gpu::BindingType::kCombinedTextureSampler, 1}});
  if (!id_view_pool) {
    return false;
  }
  gpu::BindingSet* set = gpu_device->AllocateSet(id_view_pool, id_view_set_layout);
  if (!set) {
    return false;
  }
  // The ID image lives as long as the set, so it's written once.
  Write({TextureWrite(set, 0, id_image.view, gpu::BindingType::kCombinedTextureSampler,
                      resolve_sampler, gpu::Layout::kShaderRead)});
  id_view_pixel =
      MakeShader(gpu::kStagePixel, k_shader_id_view_frag, sizeof(k_shader_id_view_frag));
  if (!id_view_pixel) {
    return false;
  }
  id_view_set = set;
  id_view_failed = false;
  return true;
}

// --shader_id_view: the ID pass drawn over the front buffer, each ID in its
// color, the frame showing through where no draw wrote.
void Passes::State::DrawShaderIdView(gpu::CommandList* commands, Target& target,
                                     gpu::Extent2D extent) {
  if (id_view <= 0 || id_draws.empty() || !CreateIdImages() || !CreateIdViewResources()) {
    return;
  }
  DrawIds(commands);
  if (!id_drawn) {
    return;
  }
  gpu::BlendState blending;
  blending.enable = true;
  blending.src_color = gpu::BlendFactor::kSrcAlpha;
  blending.dst_color = gpu::BlendFactor::kOneMinusSrcAlpha;
  blending.color_op = gpu::BlendOp::kAdd;
  blending.src_alpha = gpu::BlendFactor::kZero;
  blending.dst_alpha = gpu::BlendFactor::kOne;
  blending.alpha_op = gpu::BlendOp::kAdd;
  blending.write_mask = gpu::kWriteAll;
  auto [it, added] = id_view_pipelines.try_emplace({target.format, target.samples}, nullptr);
  if (added) {
    it->second = MakeFullscreenPipeline(id_view_pixel, id_view_layout, target.format,
                                        target.samples, 1, nullptr, &blending);
  }
  if (!it->second) {
    return;
  }
  // DrawIds leaves the ID image ready to copy; read here, then put back.
  gpu::Layout id_layout = gpu::Layout::kCopySource;
  Transition(commands, id_image.image, gpu::kAspectColor, id_layout, gpu::Layout::kShaderRead);
  Transition(commands, target.image.image, gpu::kAspectColor, target.layout,
             gpu::Layout::kColorTarget);
  gpu::Rect2D area{{0, 0}, extent};
  gpu::RenderingDesc info;
  info.area = area;
  info.color_count = 1;
  info.colors[0].view = target.image.view;
  info.colors[0].load = gpu::LoadOp::kLoad;
  commands->BeginRendering(info);
  gpu::Viewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
  commands->SetViewport(viewport);
  commands->SetScissor(area);
  commands->BindPipeline(it->second);
  commands->BindSets(gpu::BindPoint::kGraphics, id_view_layout, 0, {&id_view_set, 1});
  const float constants[4] = {float(extent.width), float(extent.height), float(id_extent.width),
                              float(id_extent.height)};
  commands->PushConstants(id_view_layout, gpu::kStagePixel, 0, sizeof(constants), constants);
  commands->Draw(3, 1, 0, 0);
  commands->EndRendering();
  recorded.valid = false;
  Transition(commands, id_image.image, gpu::kAspectColor, id_layout, gpu::Layout::kCopySource);
}

void Passes::State::LogGlow() {
  bool logic = Renderer_ReplayingLogicList();
  GlowCounts& counts = glow_counts[logic];
  counts.frames++;
  counts.cross_fades += glow_frame.cross_fades;
  counts.history_resolves += glow_frame.history_resolves;
  counts.reads_history += glow_frame.cross_fades && glow_frame.history_resolves &&
                          glow_frame.cross_fade_texture == glow_frame.history_address;
  if (glow_frame.cross_fades) {
    glow_constants[logic] = glow_frame.constants;
  }
  if (glow_addresses[logic].empty()) {
    for (uint32_t address : glow_frame.addresses) {
      glow_addresses[logic] += std::format("{:08X} ", address);
    }
  }
  // Per frame: L (logic) or r, then x if it cross-faded, h if it wrote the history.
  if (glow_pattern.size() < 120) {
    glow_pattern += logic ? 'L' : 'r';
    if (glow_frame.cross_fades) {
      glow_pattern += 'x';
    }
    if (glow_frame.history_resolves) {
      glow_pattern += 'h';
    }
    glow_pattern += ' ';
  }
  auto now = std::chrono::steady_clock::now();
  if (now - glow_last_log >= std::chrono::seconds(1)) {
    glow_last_log = now;
    SBX_LOG_INFO("renderer: glow: logic frames {} (cross-fades {}, history resolves {}, "
                 "reading the history {}), render-only frames {} ({}, {}, {}); last read "
                 "{:08X}, last history {:08X}; 256x144 resolves of a logic frame: {}, of a "
                 "render-only frame: {}; frames: {}",
                 glow_counts[1].frames, glow_counts[1].cross_fades,
                 glow_counts[1].history_resolves, glow_counts[1].reads_history,
                 glow_counts[0].frames, glow_counts[0].cross_fades,
                 glow_counts[0].history_resolves, glow_counts[0].reads_history,
                 glow_frame.cross_fade_texture, glow_frame.history_address, glow_addresses[1],
                 glow_addresses[0], glow_pattern);
    SBX_LOG_INFO("renderer: glow cross-fade constants: logic frame: {}render-only "
                 "frame: {}",
                 glow_constants[1], glow_constants[0]);
    glow_counts = {};
    glow_addresses = {};
    glow_pattern.clear();
  }
  glow_frame.cross_fades = glow_frame.history_resolves = 0;
  glow_frame.history_address = 0;
  glow_frame.addresses.clear();
}

void Passes::set_log_glow(bool log) {
  state_->log_glow = log;
}

void Passes::set_skip_pixel_shader(uint64_t hash) {
  state_->skip_pixel_shader = hash;
}

void Passes::set_record_draws(bool record) {
  state_->record_draws = record;
}

void Passes::set_shader_id_view(int mode) {
  state_->id_view = std::clamp(mode, 0, 4);
}

std::vector<Passes::ShaderIdEntry> Passes::shader_id_legend() const {
  return state_->id_view > 0 ? state_->id_legend : std::vector<ShaderIdEntry>{};
}

void Passes::ShaderIdColor(uint32_t id, float rgb[3]) {
  // Must match IdColor in shaders/shader_id_view.frag.
  uint32_t h = id;
  h ^= h >> 16;
  h *= 0x7FEB352Du;
  h ^= h >> 15;
  h *= 0x846CA68Bu;
  h ^= h >> 16;
  for (int i = 0; i < 3; i++) {
    rgb[i] = 0.2f + 0.8f * float((h >> (8 * i)) & 0xFFu) / 255.0f;
  }
}

void Passes::set_log_constant_changes(bool log) {
  state_->log_constant_changes = log;
}

void Passes::set_log_register_reads(bool log) {
  state_->log_register_reads = log;
}

void Passes::set_log_texture_bindings(bool log) {
  state_->log_texture_bindings = log;
}

std::string Passes::TakeTextureBindings() {
  State& s = *state_;
  State::TextureBindingCounts& c = s.binding_counts;
  TextureCache::GenerationEvents e = s.textures.TakeGenerationEvents();
  double frames = double(std::max<uint64_t>(c.frames, 1));
  auto share = [](uint64_t n, uint64_t of) { return 100.0 * double(n) / double(std::max<uint64_t>(of, 1)); };
  uint64_t generations = s.textures.generation() - c.generation;
  std::string text = std::format(
      "texture bindings: {:.1f} draws a frame ({:.1f} with textures or samplers), repeating the "
      "last draw's shaders and the fetch constants they read {:.1f}% ({:.1f}% ignoring "
      "generations; vertex stage {:.1f}%, pixel {:.1f}%); {:.1f} views a frame, the same as the "
      "fetch constant's last {:.1f}% ({:.1f}% ignoring generations), seen this generation "
      "{:.1f}%; {:.1f} samplers a frame, the same as the fetch constant's last {:.1f}%, seen "
      "before {:.1f}%; {:.1f} sets a frame, found this frame {:.1f}%; in {} frames, {} "
      "generations (frames with textures marked written {}, resolves changing an address's "
      "image {}), {} textures made",
      c.draws / frames, c.draws_textured / frames, share(c.draws_same, c.draws),
      share(c.draws_same_words, c.draws), share(c.vertex_same, c.draws),
      share(c.pixel_same, c.draws), c.views / frames, share(c.view_same_slot, c.views),
      share(c.view_same_slot_words, c.views), share(c.view_seen, c.views), c.samplers / frames,
      share(c.sampler_same_slot, c.samplers), share(c.sampler_seen, c.samplers), c.sets / frames,
      share(c.sets_found, c.sets), c.frames, generations, e.marked_frames,
      e.resolve_changes, e.created);
  c = {};
  c.generation = s.textures.generation();
  return text;
}

void Passes::set_log_shader_lookups(bool log) {
  state_->log_shader_lookups = log;
}

std::string Passes::TakeShaderLookups() {
  State& s = *state_;
  State::ShaderLookupCounts& c = s.lookup_counts;
  double frames = double(std::max<uint64_t>(c.frames, 1));
  auto share = [](uint64_t n, uint64_t of) { return 100.0 * double(n) / double(std::max<uint64_t>(of, 1)); };
  std::string text = std::format(
      "shader lookups: {:.1f} draws a frame ({:.1f} with the patched copy); the same keys as "
      "the last draw: vertex {:.1f}%, pixel {:.1f}%, whole lookup {:.1f}%; seen before: vertex "
      "{:.1f}%, pixel {:.1f}%, whole lookup {:.1f}%; stale (seen, microcode changed): vertex {} "
      "({} with a patch between), pixel {} ({} with a patch between); {} vertex shader patches; "
      "keys this session: vertex {}, pixel {}, whole lookups {}",
      c.draws / frames, c.copies / frames, share(c.same[0], c.draws), share(c.same[1], c.draws),
      share(c.lookup_same, c.draws), share(c.seen[0], c.draws), share(c.seen[1], c.draws),
      share(c.lookup_seen, c.draws), c.stale[0], c.stale_patched[0], c.stale[1],
      c.stale_patched[1], g_vertex_shader_patches - c.patches, s.shaders_seen[0].size(),
      s.shaders_seen[1].size(), s.lookups_seen.size());
  static const char* const kStage[2] = {"vertex", "pixel"};
  for (int stage = 0; stage < 2; stage++) {
    const State::ShaderKey& k = c.stale_sample[stage];
    if (k.object) {
      text += std::format(
          "; stale {} sample without a patch: object {:08X} microcode {:08X} size {} patched for "
          "{} declaration {} copy {}, hash {:016X} then {:016X}",
          kStage[stage], k.object, k.microcode, k.size, k.patched_for, k.declaration_id, k.copy,
          c.stale_hashes[stage][0], c.stale_hashes[stage][1]);
    }
  }
  c = {};
  c.patches = g_vertex_shader_patches;
  return text;
}

namespace {

// The float constant registers a shader reads, in packed order.
std::vector<uint32_t> FloatRegisters(const TranslatedShader* shader) {
  std::vector<uint32_t> registers;
  for (uint32_t i = 0; shader && i < 256; i++) {
    if (shader->float_constants[i >> 6] & (uint64_t(1) << (i & 63))) {
      registers.push_back(i);
    }
  }
  return registers;
}

// "name: word 3 a -> b, ..." for the words that differ (at most 4 shown).
std::string DescribeChange(const char* name, const std::vector<uint32_t>& before,
                           const std::vector<uint32_t>& after,
                           const std::vector<uint32_t>* float_registers) {
  std::string text;
  uint32_t shown = 0, changed = 0;
  for (size_t i = 0; i < before.size() && i < after.size(); i++) {
    if (before[i] == after[i]) {
      continue;
    }
    if (float_registers) {
      // The camera moves in its last digits even standing still: ignore
      // changes under 0.1%.
      float a, b;
      std::memcpy(&a, &before[i], 4);
      std::memcpy(&b, &after[i], 4);
      if (std::abs(a - b) <= 1e-3f * std::max(1.0f, std::abs(a))) {
        continue;
      }
    }
    changed++;
    if (shown++ < 4) {
      float a, b;
      std::memcpy(&a, &before[i], 4);
      std::memcpy(&b, &after[i], 4);
      if (float_registers) {
        text += std::format(" c{}.{} {:.4g}->{:.4g}", (*float_registers)[i / 4], "xyzw"[i % 4], a,
                            b);
      } else {
        text += std::format(" word {} {:08X}->{:08X}", i, before[i], after[i]);
      }
    }
  }
  return changed ? std::format("; {} ({} words):{}", name, changed, text) : std::string();
}

}  // namespace

void Passes::State::WatchDraw(const TranslatedShader* vertex, const TranslatedShader* pixel,
                              uint32_t index_address, uint32_t primitive_count,
                              const PipelineKey& key, const uint32_t* system,
                              const uint32_t* vertex_floats, const uint32_t* pixel_floats,
                              const uint32_t* bool_loop, const uint32_t* fetch) {
  uint64_t ps = pixel ? pixel->hash : 0;
  uint32_t occurrence =
      watched_this_frame[{vertex->hash, ps, index_address, primitive_count}]++;
  WatchedDraw now;
  now.frame = frames;
  now.system.assign(system, system + sizeof(ShaderSystemConstants) / 4);
  std::vector<uint32_t> vertex_registers = FloatRegisters(vertex);
  std::vector<uint32_t> pixel_registers = FloatRegisters(pixel);
  now.vertex_floats.assign(vertex_floats, vertex_floats + 4 * vertex_registers.size());
  now.pixel_floats.assign(pixel_floats, pixel_floats + 4 * pixel_registers.size());
  now.bool_loop.assign(bool_loop, bool_loop + kBoolLoopConstantsRange / 4);
  // Only the fetch constants the shaders read (the space is shared: texture
  // slot n is vertex buffers 3n-3n+2); unused ones are zeroed.
  now.fetch.assign(kFetchConstantsRange / 4, 0);
  for (const TranslatedShader* shader : {vertex, pixel}) {
    for (size_t i = 0; shader && i < shader->textures.size(); i++) {
      uint32_t slot = shader->textures[i].fetch_constant;
      std::copy(fetch + 6 * slot, fetch + 6 * slot + 6, now.fetch.begin() + 6 * slot);
    }
  }
  for (uint32_t k = 0; k < 96; k++) {
    if (vertex->vertex_fetch_constants[k >> 5] & (1u << (k & 31))) {
      std::copy(fetch + 2 * k, fetch + 2 * k + 2, now.fetch.begin() + 2 * k);
    }
  }
  now.key.assign(reinterpret_cast<const char*>(&key), sizeof(key));
  watched_draws++;
  WatchedDraw& last = watched[{vertex->hash, ps, index_address, primitive_count, occurrence}];
  if (last.frame + 1 == frames) {
    std::string change =
        DescribeChange("system", last.system, now.system, nullptr) +
        DescribeChange("vertex floats", last.vertex_floats, now.vertex_floats,
                       &vertex_registers) +
        DescribeChange("pixel floats", last.pixel_floats, now.pixel_floats, &pixel_registers) +
        DescribeChange("bool/loop", last.bool_loop, now.bool_loop, nullptr) +
        DescribeChange("fetch (used)", last.fetch, now.fetch, nullptr) +
        (last.key != now.key ? std::string("; pipeline") : std::string());
    if (!change.empty()) {
      watched_changes++;
      if (watch_lines.size() < (watch_pixel_shader ? 200u : 40u)) {
        watch_lines.push_back(std::format("vs {:016X} ps {:016X} indices {:08X} x{} #{}{}",
                                          vertex->hash, ps, index_address, primitive_count,
                                          occurrence, change));
      }
    }
  }
  last = std::move(now);
}

void Passes::set_verify_textures(bool every_frame) {
  state_->textures.set_verify_every_frame(every_frame);
}

void Passes::set_base_level_only(bool base_only) {
  state_->textures.set_base_level_only(base_only);
}

std::string Passes::TakeInterfaces() {
  State& s = *state_;
  std::string text;
  for (const auto& [hash, interpolators] : s.param_gen_by_shader) {
    text += std::format(" ps {:016X} param gen in {:04X};", hash, interpolators);
  }
  for (const auto& [hash, masks] : s.interpolators_by_shader) {
    text += std::format(" ps {:016X} interpolators {:08X};", hash, masks);
  }
  s.param_gen_by_shader.clear();
  s.interpolators_by_shader.clear();
  return text;
}

void Passes::set_no_index_clamp(bool off) {
  state_->no_index_clamp = off;
}

void Passes::set_hide_cubes(bool hide) {
  state_->hide_cubes = hide;
}

void Passes::set_watch_draws(bool watch, uint64_t pixel_shader) {
  state_->watch_draws = watch;
  state_->watch_pixel_shader = pixel_shader;
}

std::vector<std::string> Passes::TakeWatchLines(uint64_t& changes, uint64_t& draws) {
  State& s = *state_;
  changes = s.watched_changes;
  draws = s.watched_draws;
  s.watched_changes = s.watched_draws = 0;
  return std::exchange(s.watch_lines, {});
}

std::vector<std::string> Passes::TakeDeclarationLines() {
  return std::exchange(state_->declaration_lines, {});
}

void Passes::set_debug_hide(TextureCache::Hide hide, uint32_t value) {
  state_->textures.set_debug_hide(hide, value);
}

namespace {

uint32_t BytesPerPixel(gpu::Format format) {
  switch (format) {
    case gpu::Format::kR16G16B16A16Unorm:
    case gpu::Format::kR16G16B16A16Float:
    case gpu::Format::kR32G32Float:
    case gpu::Format::kR32G32Uint:
      return 8;
    case gpu::Format::kR32G32B32A32Float:
      return 16;
    case gpu::Format::kR8Unorm:
      return 1;
    case gpu::Format::kR8G8Unorm:
    case gpu::Format::kR16Unorm:
    case gpu::Format::kR16Float:
      return 2;
    default:
      return 4;
  }
}

float HalfToFloat(uint16_t h) {
  uint32_t sign = uint32_t(h >> 15) << 31, exponent = (h >> 10) & 0x1F, mantissa = h & 0x3FF;
  float value;
  if (exponent == 0) {
    value = std::ldexp(float(mantissa), -24);
  } else if (exponent == 31) {
    value = mantissa ? NAN : INFINITY;
  } else {
    value = std::ldexp(float(mantissa | 0x400), int(exponent) - 25);
  }
  return sign ? -value : value;
}

// A pixel as RGB floats (missing components 0).
void ToRgb(gpu::Format format, const uint8_t* p, float out[3]) {
  out[0] = out[1] = out[2] = 0.0f;
  uint16_t h[4];
  uint32_t w;
  float f;
  switch (format) {
    case gpu::Format::kR8G8B8A8Unorm:
      for (int c = 0; c < 3; c++) out[c] = p[c] / 255.0f;
      break;
    case gpu::Format::kA2B10G10R10Unorm:
      std::memcpy(&w, p, 4);
      for (int c = 0; c < 3; c++) out[c] = float((w >> (10 * c)) & 0x3FF) / 1023.0f;
      break;
    case gpu::Format::kR16G16B16A16Unorm:
      std::memcpy(h, p, 8);
      for (int c = 0; c < 3; c++) out[c] = h[c] / 65535.0f;
      break;
    case gpu::Format::kR16G16Unorm:
      std::memcpy(h, p, 4);
      for (int c = 0; c < 2; c++) out[c] = h[c] / 65535.0f;
      break;
    case gpu::Format::kR16G16B16A16Float:
      std::memcpy(h, p, 8);
      for (int c = 0; c < 3; c++) out[c] = HalfToFloat(h[c]);
      break;
    case gpu::Format::kR16G16Float:
      std::memcpy(h, p, 4);
      for (int c = 0; c < 2; c++) out[c] = HalfToFloat(h[c]);
      break;
    case gpu::Format::kR32Uint:
      std::memcpy(&w, p, 4);
      out[0] = out[1] = out[2] = w == UINT32_MAX ? -1.0f : float(w);
      break;
    case gpu::Format::kR32Float:
      std::memcpy(&f, p, 4);
      out[0] = out[1] = out[2] = f;
      break;
    case gpu::Format::kR32G32Float:
      std::memcpy(out, p, 8);
      break;
    case gpu::Format::kR32G32Uint:  // object IDs: the number (-1 none), the depth
      std::memcpy(&w, p, 4);
      out[0] = w == UINT32_MAX ? -1.0f : float(w);
      std::memcpy(&out[1], p + 4, 4);
      break;
    default:
      break;
  }
}

}  // namespace

void Passes::State::RecordDump(gpu::CommandList* commands, gpu::Extent2D shown_extent,
                               const std::string& prefix, bool with_resolves) {
  dumped.clear();
  uint64_t size = 0;
  auto add = [&](std::string name, gpu::Format format, gpu::Extent2D extent) {
    dumped.push_back({std::move(name), format, extent, size});
    size += (uint64_t(extent.width) * extent.height * BytesPerPixel(format) + 15) & ~15ull;
  };
  add(prefix, kShownFormat, shown_extent);
  std::vector<gpu::Texture*> images = {shown.image};
  for (size_t i = 0; with_resolves && i < frame_resolves.size(); i++) {
    const Resolved& r = frame_resolves[i];
    add(std::format("resolve_{:02}_{:08X}_format{}", i, r.address, r.format), r.host_format,
        r.extent);
    images.push_back(r.image);
  }
  // Each view's depth and motion built this frame (the merged velocity;
  // depth and view distance; the object IDs and their depth if drawn), all
  // in SHADER_READ_ONLY_OPTIMAL.
  for (uint32_t view = 0; view < kViewKinds; view++) {
    const DepthMotion& g = depth_motions[view];
    if (g.ready && g.built_frame == frame_serial) {
      const char* name = view == kRaceView ? "race" : view == kMenuView ? "menu" : "mirror";
      add(std::format("velocity_{}", name), gpu::Format::kR16G16B16A16Float, g.extent);
      images.push_back(g.velocity.image);
      add(std::format("depth_{}", name), gpu::Format::kR32G32Float, g.extent);
      images.push_back(g.depth.image);
      if (g.ids_ready && g.ids_frame == frame_serial) {
        add(std::format("object_ids_{}", name), gpu::Format::kR32G32Uint, g.extent);
        images.push_back(g.ids.image);
      }
    }
  }
  const size_t read_end = images.size();
  if (id_drawn) {
    add("draw_ids", gpu::Format::kR32Uint, id_extent);
    images.push_back(id_image.image);
  }
  dump_buffer =
      gpu_device->CreateBuffer({size, gpu::kBufferCopyDest, gpu::Memory::kReadback, "dump"});
  if (!dump_buffer) {
    dumped.clear();
    return;
  }
  for (size_t i = 0; i < dumped.size(); i++) {
    gpu::Texture* image = images[i];
    gpu::Layout layout = gpu::Layout::kShaderRead;
    bool resolve = i && i < read_end;  // in kShaderRead
    if (resolve) {
      Transition(commands, image, gpu::kAspectColor, layout, gpu::Layout::kCopySource);
    }
    gpu::BufferTextureCopy copy;
    copy.buffer_offset = dumped[i].offset;
    copy.subresource = {gpu::kAspectColor, 0, 0, 1};
    copy.extent = {dumped[i].extent.width, dumped[i].extent.height, 1};
    commands->CopyTextureToBuffer(image, gpu::Layout::kCopySource, dump_buffer, {&copy, 1});
    if (resolve) {
      Transition(commands, image, gpu::kAspectColor, layout, gpu::Layout::kShaderRead);
    }
  }
}

// Each of the frame's resolve destinations as guest memory holds it at the
// end of the frame (the last resolve to each address).
void Passes::State::DumpGuestResolves() {
  std::unordered_set<uint32_t> done;
  for (size_t i = frame_resolves.size(); i-- > 0;) {
    const Resolved& r = frame_resolves[i];
    if (!done.insert(r.address).second) {
      continue;
    }
    Dumped d;
    uint32_t width, height;
    if (!TextureCache::DecodeGuest(last_base, r.fetch, d.cpu, d.format, width, height)) {
      continue;
    }
    d.name = std::format("guest_resolve_{:02}_{:08X}_format{}", i, r.address, r.format);
    d.extent = {width, height};
    d.offset = 0;
    dumped.push_back(std::move(d));
  }
}

void Passes::WriteDump(const std::string& directory) {
  State& s = *state_;
  uint8_t* data = nullptr;
  if (!s.dumped.empty() && s.dump_buffer) {
    data = s.dump_buffer->mapped();
  }
  for (const State::Dumped& d : s.dumped) {
    std::string path = directory + "/" + d.name + ".pfm";
    FILE* file = std::fopen(path.c_str(), "wb");
    if (!file) {
      SBX_LOG_ERROR("renderer: couldn't write {}", path);
      continue;
    }
    // PFM: rows bottom to top, little-endian floats.
    std::fprintf(file, "PF\n%u %u\n-1.0\n", d.extent.width, d.extent.height);
    uint32_t bpp = BytesPerPixel(d.format);
    std::vector<float> row(size_t(d.extent.width) * 3);
    const uint8_t* source = d.cpu.empty() ? data + d.offset : d.cpu.data();
    for (uint32_t y = d.extent.height; y-- > 0;) {
      for (uint32_t x = 0; x < d.extent.width; x++) {
        ToRgb(d.format, source + (size_t(y) * d.extent.width + x) * bpp, &row[3 * x]);
      }
      std::fwrite(row.data(), sizeof(float), row.size(), file);
    }
    std::fclose(file);
  }
  SBX_LOG_INFO("renderer: dumped {} images into {}", s.dumped.size(), directory);
  if (!s.dump_frame.draws.empty() || !s.dump_frame.resolves.empty()) {
    // frame.json and the textures the frame read from guest memory.
    const uint8_t* guest = s.last_base;
    const TextureCache& textures = s.textures;
    frame_dump::Write(directory, s.dump_frame,
                      [&](const std::array<uint32_t, 6>& fetch, frame_dump::Image& out) {
                        if (textures.IsResolved(fetch.data())) {
                          out.resolved = true;
                          return false;
                        }
                        TextureCache::GuestImage image;
                        if (!guest || !TextureCache::ReadGuest(guest, fetch.data(), image)) {
                          return false;
                        }
                        out.dxgi_format = gpu::DdsDxgiFormat(image.format);
                        out.width = image.width;
                        out.height = image.height;
                        out.layers = image.layers;
                        out.levels = image.levels;
                        out.first_level = image.first_level;
                        out.cube = image.cube;
                        out.subresources = std::move(image.subresources);
                        return out.dxgi_format != 0;
                      });
    s.dump_frame = {};
  }
  gpu::DestroyAndClear(s.gpu_device, s.dump_buffer);
  s.dumped.clear();
}

}  // namespace renderer
