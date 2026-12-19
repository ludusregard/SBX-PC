// The images the game's surfaces are drawn into: targets, clears, resolves
// and tiling, movie frames, and the resolved history (the glow, feedback) that
// frames between ticks save and put back.

#include "renderer/passes_state.h"

#include "base/log.h"
#include "base/settings.h"

#include "renderer/generated_movie_frag.h"
#include "renderer/generated_resolve_frag.h"
#include "renderer/generated_resolve_ms_frag.h"
#include "renderer/generated_resolve_vert.h"

#include <format>

SBX_SETTING_DECLARE(bool, native_renderer_log_details);  // renderer/renderer.cpp
SBX_SETTING_DECLARE(bool, tick_replay_reflection_map);  // renderer/passes.cpp
SBX_SETTING_DECLARE(bool, cas);  // renderer/passes.cpp

namespace renderer {

namespace {

// EDRAM: 2048 tiles of 80x16 samples at 32 bits a sample.
constexpr uint32_t kEdramTiles = 2048;

// How a color format is drawn. 7e3 and its high-precision blending variant
// (render states 308-320 switch them) share one; fixed-point -32..32 formats
// are drawn as floats.
gpu::Format ColorFormat(uint32_t format) {
  switch (guest_gpu::ColorRenderTargetFormat(format)) {
    case guest_gpu::ColorRenderTargetFormat::k_8_8_8_8:
    case guest_gpu::ColorRenderTargetFormat::k_8_8_8_8_GAMMA:
      return gpu::Format::kR8G8B8A8Unorm;
    case guest_gpu::ColorRenderTargetFormat::k_2_10_10_10:
    case guest_gpu::ColorRenderTargetFormat::k_2_10_10_10_AS_10_10_10_10:
      return gpu::Format::kA2B10G10R10Unorm;
    case guest_gpu::ColorRenderTargetFormat::k_2_10_10_10_FLOAT:
    case guest_gpu::ColorRenderTargetFormat::k_2_10_10_10_FLOAT_AS_16_16_16_16:
    case guest_gpu::ColorRenderTargetFormat::k_16_16_16_16:
    case guest_gpu::ColorRenderTargetFormat::k_16_16_16_16_FLOAT:
      return gpu::Format::kR16G16B16A16Float;
    case guest_gpu::ColorRenderTargetFormat::k_16_16:
    case guest_gpu::ColorRenderTargetFormat::k_16_16_FLOAT:
      return gpu::Format::kR16G16Float;
    case guest_gpu::ColorRenderTargetFormat::k_32_FLOAT:
      return gpu::Format::kR32Float;
    case guest_gpu::ColorRenderTargetFormat::k_32_32_FLOAT:
      return gpu::Format::kR32G32Float;
    default:
      return gpu::Format::kUndefined;
  }
}

// --msaa: the samples of the surfaces the game draws with MSAA (the 3D
// views); 0 the game's own (2x races, 4x garage and mirror), 1 one sample.
// The guest's MSAA mode still lays out EDRAM and tells the views apart.
// Changed between frames (Passes::set_msaa remakes those targets).
uint32_t g_msaa_samples = 0;

// An image of the surface's pitch, as tall as the EDRAM from its base holds.
gpu::Extent2D SurfaceExtent(const Surface& surface, bool depth) {
  uint32_t samples_x = surface.msaa == 2 ? 2 : 1, samples_y = surface.msaa ? 2 : 1;
  bool wide = !depth && guest_gpu::IsColorRenderTargetFormat64bpp(
                            guest_gpu::ColorRenderTargetFormat(surface.format));
  uint32_t tiles_across = std::max((surface.pitch * samples_x + 79) / 80, 1u) * (wide ? 2 : 1);
  uint32_t tile_rows = (kEdramTiles - std::min(surface.edram_base, kEdramTiles - 1)) / tiles_across;
  uint32_t height = tile_rows * 16 / samples_y;
  return {std::max(surface.pitch, 1u), std::clamp(height, 16u, 4096u)};
}

// Resolve draws a frame can make (a descriptor set each).
constexpr uint32_t kResolvesPerFrame = 256;

}  // namespace

namespace passes {

Surface ReadSurface(uint8_t* base, uint32_t object) {
  uint32_t surface_info = ObjectWord(base, object, 24);
  uint32_t info = ObjectWord(base, object, 28);
  return {surface_info & 0x3FFF, (surface_info >> 16) & 3, info & 0xFFF, (info >> 16) & 0xF};
}

gpu::SampleCount SampleCount(uint32_t msaa) {
  if (msaa == 0) {
    return gpu::SampleCount::k1;
  }
  if (g_msaa_samples == 0) {
    return msaa == 2 ? gpu::SampleCount::k4 : gpu::SampleCount::k2;
  }
  return gpu::SampleCount(g_msaa_samples);
}

// Waits for everything before.
void Transition(gpu::CommandList* commands, gpu::Texture* image, uint32_t aspect,
                gpu::Layout& layout, gpu::Layout wanted) {
  commands->Transition(image, aspect, layout, wanted);
}

}  // namespace passes

bool Passes::State::CreateImage(Image& out, gpu::TextureType type, gpu::ViewType view_type,
                                gpu::Format format, gpu::Extent3D extent, uint32_t layers,
                                uint32_t usage, uint32_t aspect, bool cube_compatible,
                                gpu::SampleCount samples, uint32_t mip_levels) {
  gpu::TextureDesc info;
  info.cube_compatible = cube_compatible;
  info.type = type;
  info.format = format;
  info.extent = extent;
  info.mips = mip_levels;
  info.layers = layers;
  info.samples = samples;
  info.usage = usage;
  out.image = gpu_device->CreateTexture(info);
  if (!out.image) {
    return false;
  }
  gpu_memory::Allocated(gpu_memory::Kind::kImage, out.image->allocated());
  gpu::TextureViewDesc view;
  view.type = view_type;
  view.format = format;
  view.aspect = aspect;
  view.mips = mip_levels;
  view.layers = layers;
  out.view = gpu_device->CreateView(out.image, view);
  return out.view != nullptr;
}

void Passes::State::EndRendering(gpu::CommandList* commands) {
  if (rendering) {
    commands->EndRendering();
    rendering = false;
  }
}

void Passes::State::BeginRendering(gpu::CommandList* commands, Target* color, Target* depth,
                                   NormalsTarget* normals) {
  if (rendering && bound_color == color && bound_depth == depth &&
      bound_normals == (normals != nullptr)) {
    return;
  }
  EndRendering(commands);
  gpu::RenderingDesc info;
  gpu::Extent2D extent{UINT32_MAX, UINT32_MAX};
  if (color) {
    Transition(commands, color->image.image, color->aspects(), color->layout,
               gpu::Layout::kColorTarget);
    info.colors[0].view = color->image.view;
    info.colors[0].load = gpu::LoadOp::kLoad;
    info.color_count = 1;
    extent = color->extent;
    if (normals) {
      // View targets, cleared at their first rendering of the frame.
      Transition(commands, normals->image.image, gpu::kAspectColor, normals->layout,
                 gpu::Layout::kColorTarget);
      Transition(commands, normals->light.image, gpu::kAspectColor, normals->light_layout,
                 gpu::Layout::kColorTarget);
      const gpu::LoadOp load =
          normals->cleared_frame == frame_serial ? gpu::LoadOp::kLoad : gpu::LoadOp::kClear;
      gpu::TextureView* const views[2] = {normals->image.view, normals->light.view};
      for (uint32_t i = 0; i < 2; i++) {
        gpu::ColorAttachment& n = info.colors[1 + i];
        n.view = views[i];
        n.load = load;
      }
      normals->cleared_frame = frame_serial;
      info.color_count = 3;
    }
  }
  if (depth) {
    Transition(commands, depth->image.image, depth->aspects(), depth->layout,
               gpu::Layout::kDepthTarget);
    info.depth.view = depth->image.view;
    info.depth.load = gpu::LoadOp::kLoad;
    extent = {std::min(extent.width, depth->extent.width),
              std::min(extent.height, depth->extent.height)};
  }
  info.area = {{0, 0}, extent};
  commands->BeginRendering(info);
  bound_color = color;
  bound_depth = depth;
  bound_normals = normals != nullptr;
  render_extent = extent;
  rendering = true;
}

Target* Passes::State::GetTarget(gpu::CommandList* commands, uint8_t* base, uint32_t object,
                                 bool depth) {
  Surface surface = ReadSurface(base, object);
  gpu::Format format = depth ? kDepthFormat : ColorFormat(surface.format);
  if (format == gpu::Format::kUndefined || !surface.pitch) {
    return nullptr;
  }
  // Surfaces drawn while tiling get targets of their own, as large as the
  // tiles together (their EDRAM wouldn't hold them).
  // Upscaling: the upscaled views' render-size targets are others than
  // their full-size ones (RenderSized).
  const bool render_res = RenderSized() && IsUpscaledSurface(surface);
  std::array<uint32_t, 7> key{uint32_t(depth), surface.edram_base, surface.pitch, surface.msaa,
                              uint32_t(format), tiling ? 1u : 0u, render_res ? 1u : 0u};
  // The bound surfaces change rarely within a pass: the last answer for
  // color or depth first.
  LastTarget& last = last_targets[depth ? 1 : 0];
  if (last.valid && last.key == key) {
    return last.target;
  }
  auto [it, added] = targets.try_emplace(key);
  Target& t = it->second;
  if (!added) {
    last = {key, t.image.image ? &t : nullptr, true};
    return last.target;
  }
  t.depth = depth;
  t.surface = surface;
  t.format = format;
  // The upscaler's full-size targets: one sample (its output, and what the
  // frame draws after it); the render-size ones take --msaa's.
  t.upscale_full = upscale && !render_res && IsUpscaledSurface(surface);
  t.samples = t.upscale_full ? gpu::SampleCount::k1 : SampleCount(surface.msaa);
  t.guest_extent = SurfaceExtent(surface, depth);
  if (tiling) {
    t.guest_extent = {std::max(t.guest_extent.width, tiling_extent.width),
                      std::max(t.guest_extent.height, tiling_extent.height)};
  }
  t.screen = !IsMainViewSurface(surface) && surface.pitch == kShownWidth;
  t.render_res = render_res;
  t.scale = render_res && IsMainViewSurface(surface) ? main_view_render_scale
            : render_res                                ? Scale2{scale * upscale_ratio,
                                                                 scale * upscale_ratio}
            : IsMainViewSurface(surface)                ? main_view_scale
            : t.screen                                  ? screen_scale
                                                        : Scale2{scale, scale};
  // The game's small buffers: --shadow_quality and the others, a multiple
  // of their own size instead of the resolution's scale, 4096 a side at most.
  if (const float quality = BufferQuality(surface); quality > 0.0f && !t.screen) {
    const float largest = float(std::max(t.guest_extent.width, t.guest_extent.height));
    const float times = largest > 0.0f ? std::min(quality, 4096.0f / largest) : quality;
    t.scale = {times, times};
  }
  t.extent = ScaledBy(t.guest_extent, t.scale);
  uint32_t usage = gpu::kTextureSampled | gpu::kTextureCopySource | gpu::kTextureCopyDest |
                   (depth ? gpu::kTextureDepthTarget : gpu::kTextureColorTarget);
  // An upscaled view's full size, one sample: the upscaler writes it.
  if (!depth && !render_res && t.samples == gpu::SampleCount::k1 &&
      (IsMainViewSurface(surface) || (tiling && surface.msaa == 2))) {
    usage |= gpu::kTextureStorage;
  }
  if (!CreateImage(t.image, gpu::TextureType::k2D, gpu::ViewType::k2D, format,
                   {t.extent.width, t.extent.height, 1}, 1, usage, t.aspects(), 0, t.samples)) {
    SBX_LOG_ERROR("renderer: couldn't create a {}x{} target", t.extent.width,
                  t.extent.height);
    t.image = {};
    return nullptr;
  }
  t.sample_view = t.image.view;
  if (depth) {
    gpu::TextureViewDesc view;
    view.type = gpu::ViewType::k2D;
    view.format = format;
    view.aspect = gpu::kAspectDepth;
    view.mips = 1;
    view.layers = 1;
    t.sample_view = gpu_device->CreateView(t.image.image, view);
  }
  SBX_LOG_INFO_IF(native_renderer_log_details,
                  "renderer: {} target: EDRAM base {}, pitch {}, MSAA {}, format {}; {}x{}{} "
                  "({}x{} drawn)",
                  depth ? "depth" : "color", surface.edram_base, surface.pitch, surface.msaa,
                  surface.format, t.guest_extent.width, t.guest_extent.height,
                  tiling ? " (tiled)" : "", t.extent.width, t.extent.height);
  stats.targets++;
  ClearValue initial{};
  initial.depth_stencil = {1.0f, 0};
  if (!depth) {
    initial.color = {{0.0f, 0.0f, 0.0f, 0.0f}};
  }
  ClearTarget(commands, t, initial);
  return &t;
}

// At another aspect: the HUD and screens' draws into the frame keep 16:9 in
// its middle; a draw sampling a stretched texture (the 3D view resolved, the
// game's post effects, the garage view, a copy of the frame) fills the frame
// as the texture does. Everything else is placed by its target's scale.
void Passes::State::ClearOutsideHud(gpu::CommandList* commands, Target& target,
                                    gpu::Extent2D extent) {
  if (!UiTarget(target) || target.wide_content) {
    return;
  }
  const int32_t width = int32_t(std::min(extent.width, target.extent.width));
  const int32_t height = int32_t(std::min(extent.height, target.extent.height));
  const int32_t left = std::clamp(int32_t(std::lround(ui_offset[0])), 0, width);
  const int32_t top = std::clamp(int32_t(std::lround(ui_offset[1])), 0, height);
  const int32_t right =
      std::clamp(int32_t(std::lround(ui_offset[0] + kShownWidth * ui_scale)), left, width);
  const int32_t bottom =
      std::clamp(int32_t(std::lround(ui_offset[1] + kShownHeight * ui_scale)), top, height);
  const gpu::Rect2D bars[4] = {{{0, 0}, {uint32_t(left), uint32_t(height)}},
                               {{right, 0}, {uint32_t(width - right), uint32_t(height)}},
                               {{left, 0}, {uint32_t(right - left), uint32_t(top)}},
                               {{left, bottom}, {uint32_t(right - left), uint32_t(height - bottom)}}};
  EndRendering(commands);
  for (const gpu::Rect2D& bar : bars) {
    if (!bar.extent.width || !bar.extent.height) {
      continue;
    }
    Transition(commands, target.image.image, target.aspects(), target.layout,
               gpu::Layout::kColorTarget);
    gpu::RenderingDesc info;
    info.area = bar;
    info.color_count = 1;
    info.colors[0].view = target.image.view;
    info.colors[0].load = gpu::LoadOp::kClear;
    info.colors[0].clear[3] = 1.0f;
    commands->BeginRendering(info);
    commands->EndRendering();
  }
  recorded.valid = false;
}

void Passes::State::ClearTarget(gpu::CommandList* commands, Target& target, const ClearValue& value,
                                uint32_t aspects) {
  EndRendering(commands);
  if (!target.depth) {
    target.wide_content = false;
  }
  Transition(commands, target.image.image, target.aspects(), target.layout, gpu::Layout::kCopyDest);
  gpu::ClearRange range{aspects ? aspects : target.aspects(), 0, 1, 0, 1};
  if (target.depth) {
    commands->ClearDepthStencilTexture(target.image.image, gpu::Layout::kCopyDest,
                                       value.depth_stencil.depth, value.depth_stencil.stencil,
                                       range);
  } else {
    commands->ClearColorTexture(target.image.image, gpu::Layout::kCopyDest, value.color.float32,
                                range);
  }
}

bool Passes::State::CreateResolveResources() {
  resolve_set_layout =
      MakeBindingLayout({{0, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel}});
  if (!resolve_set_layout) {
    return false;
  }
  resolve_layout = MakePipelineLayout({resolve_set_layout}, {gpu::kStagePixel, 0, 20});
  if (!resolve_layout) {
    return false;
  }
  resolve_vertex = MakeShader(gpu::kStageVertex, k_resolve_vert, sizeof(k_resolve_vert));
  resolve_pixel = MakeShader(gpu::kStagePixel, k_resolve_frag, sizeof(k_resolve_frag));
  resolve_pixel_ms = MakeShader(gpu::kStagePixel, k_resolve_ms_frag, sizeof(k_resolve_ms_frag));
  if (!resolve_vertex || !resolve_pixel || !resolve_pixel_ms) {
    return false;
  }
  gpu::SamplerDesc sampler_info;
  sampler_info.address_u = sampler_info.address_v = sampler_info.address_w =
      gpu::AddressMode::kClampToEdge;
  resolve_sampler = gpu_device->CreateSampler(sampler_info);
  if (!resolve_sampler) {
    return false;
  }
  resolve_pools.resize(frames_in_flight);
  for (gpu::BindingPool*& pool : resolve_pools) {
    pool = MakePool(kResolvesPerFrame,
                    {{gpu::BindingType::kCombinedTextureSampler, kResolvesPerFrame}});
    if (!pool) {
      return false;
    }
  }
  return true;
}

void Passes::State::FreeImage(Image& image) {
  gpu::DestroyAndClear(gpu_device, image.view);
  if (image.image) {
    gpu_memory::Freed(gpu_memory::Kind::kImage, image.image->allocated());
  }
  gpu::DestroyAndClear(gpu_device, image.image);
}

void Passes::State::FreeBuffer(gpu::Buffer*& buffer) {
  if (buffer) {
    gpu_memory::Freed(gpu_memory::Kind::kOther, buffer->allocated());
  }
  gpu::DestroyAndClear(gpu_device, buffer);
}

// An AA view back to unmade (its sets point at its main view's samples).
void Passes::State::ResetAaView(AaView& view) {
  Cmaa2& c = view.cmaa;
  for (Image* image : {&c.input, &c.output, &c.edges, &c.heads}) {
    FreeImage(*image);
  }
  for (gpu::Buffer*& buffer : c.buffers) {
    FreeBuffer(buffer);
  }
  for (auto& [bits, pipelines] : c.by_threshold) {
    for (gpu::Pipeline*& pipeline : pipelines) {
      gpu::DestroyAndClear(gpu_device, pipeline);
    }
  }
  for (gpu::Shader*& module : c.modules) {
    gpu::DestroyAndClear(gpu_device, module);
  }
  gpu::DestroyAndClear(gpu_device, c.pool);
  gpu::DestroyAndClear(gpu_device, c.layout);
  gpu::DestroyAndClear(gpu_device, c.set_layout);
  c = Cmaa2{};
  Fxaa& f = view.fxaa;
  FreeImage(f.input);
  gpu::DestroyAndClear(gpu_device, f.pipeline);
  gpu::DestroyAndClear(gpu_device, f.pixel);
  gpu::DestroyAndClear(gpu_device, f.pool);
  gpu::DestroyAndClear(gpu_device, f.sampler);
  f = Fxaa{};
  AaShared& a = view.shared;
  gpu::DestroyAndClear(gpu_device, a.in_pipeline);
  gpu::DestroyAndClear(gpu_device, a.out_pipeline);
  gpu::DestroyAndClear(gpu_device, a.in_pixel);
  gpu::DestroyAndClear(gpu_device, a.out_pixel);
  gpu::DestroyAndClear(gpu_device, a.pool);
  a = AaShared{};
}

// --msaa changed between frames. The targets the game draws with MSAA (the
// 3D views) whose sample count differs are dropped once the GPU is idle, with
// what was made for them: their normals and light targets, the AA, final
// passes and frame blend drawing into their samples, and XeGTAO's sets on
// their views. The next draws make them again; what they held is lost for
// the frame (the 3D views are drawn again each frame).
void Passes::State::RemakeMultisampledTargets() {
  const size_t dropped = DropTargets([&](const Target& t) {
    return t.surface.msaa != 0 && !t.upscale_full &&
           (!t.image.image || t.samples != SampleCount(t.surface.msaa));
  });
  if (dropped) {
    SBX_LOG_INFO("renderer: msaa: {} targets made again", dropped);
  }
}

size_t Passes::State::DropTargets(const std::function<bool(const Target&)>& drop) {
  std::vector<const Target*> dropped;
  for (const auto& [key, t] : targets) {
    if (drop(t)) {
      dropped.push_back(&t);
    }
  }
  if (dropped.empty()) {
    return 0;
  }
  gpu_device->WaitIdle();
  auto is_dropped = [&](const Target* t) {
    return std::find(dropped.begin(), dropped.end(), t) != dropped.end();
  };
  for (auto it = normals_targets.begin(); it != normals_targets.end();) {
    if (is_dropped(it->first)) {
      FreeImage(it->second.image);
      FreeImage(it->second.light);
      it = normals_targets.erase(it);
    } else {
      ++it;
    }
  }
  for (auto it = tiled_aa.begin(); it != tiled_aa.end();) {
    if (is_dropped(it->first)) {
      ResetAaView(it->second);
      it = tiled_aa.erase(it);
    } else {
      ++it;
    }
  }
  ResetAaView(race_aa);
  FreeFinalPasses(final_passes);
  for (auto it = tiled_final.begin(); it != tiled_final.end();) {
    if (is_dropped(it->first)) {
      FreeFinalPasses(it->second);
      it = tiled_final.erase(it);
    } else {
      ++it;
    }
  }
  {
    FrameBlend& b = frame_blend;
    FreeImage(b.ring);
    gpu::DestroyAndClear(gpu_device, b.pipeline);
    gpu::DestroyAndClear(gpu_device, b.pixel);
    gpu::DestroyAndClear(gpu_device, b.pool);
    FrameBlend kept;  // the settings stay
    kept.shutter = b.shutter;
    kept.strength = b.strength;
    kept.inner = b.inner;
    kept.outer = b.outer;
    b = kept;
  }
  for (XeGtao& x : xegtaos) {
    for (gpu::BindingPool* pool : {x.depth_pool, x.merge_pool, x.apply_pool}) {
      if (pool) {
        gpu_device->ResetPool(pool);
      }
    }
    x.depth_sets.clear();
    x.merge_sets.clear();
    x.apply_light_sets.clear();
  }
  for (Target** pointer : {&bound_color, &bound_depth, &main_view, &front, &last_front,
                           &final_color_target}) {
    if (is_dropped(*pointer)) {
      *pointer = nullptr;
    }
  }
  if (is_dropped(id_target)) {
    id_target = nullptr;
  }
  for (auto it = targets.begin(); it != targets.end();) {
    Target& t = it->second;
    if (!is_dropped(&t)) {
      ++it;
      continue;
    }
    if (t.sample_view != t.image.view) {
      gpu::DestroyAndClear(gpu_device, t.sample_view);
    }
    FreeImage(t.image);
    it = targets.erase(it);
  }
  for (LastTarget& last : last_targets) {
    last.valid = false;
  }
  recorded.valid = false;
  return dropped.size();
}

gpu::Pipeline* Passes::State::GetResolvePipeline(gpu::Format format, bool multisample) {
  auto [it, added] = resolve_pipelines.try_emplace({format, multisample}, nullptr);
  if (!added) {
    return it->second;
  }
  it->second = MakeFullscreenPipeline(multisample ? resolve_pixel_ms : resolve_pixel,
                                      resolve_layout, format, gpu::SampleCount::k1);
  if (!it->second) {
    SBX_LOG_ERROR("renderer: couldn't create a resolve pipeline for format {}",
                  gpu::FormatName(format));
  }
  return it->second;
}

gpu::Pipeline* Passes::State::MakeFullscreenPipeline(gpu::Shader* pixel,
                                                     gpu::PipelineLayout* layout,
                                                     gpu::Format format, gpu::SampleCount samples,
                                                     uint32_t count, const gpu::Format* formats,
                                                     const gpu::BlendState* blending) {
  if (!formats) {
    formats = &format;
    count = 1;
  }
  gpu::GraphicsPipelineDesc info;
  info.layout = layout;
  info.vertex.shader = resolve_vertex;
  info.pixel.shader = pixel;
  info.topology = gpu::Topology::kTriangleList;
  info.cull = gpu::CullMode::kNone;
  info.samples = samples;
  info.color_count = count;
  for (uint32_t i = 0; i < count; i++) {
    info.color_formats[i] = formats[i];
    info.blend[i] = blending ? *blending : gpu::BlendState{};
  }
  info.dynamic_bias_and_blend = false;
  return gpu_device->CreateGraphicsPipeline(info);
}

bool Passes::State::ResolveInto(gpu::CommandList* commands, uint8_t* base, Target& source,
                                uint32_t destination, const int32_t* rect, const int32_t* point,
                                uint32_t flags) {
  // The destination texture's fetch constant (+28..+48), addresses made
  // physical as SetTexture does.
  uint32_t fetch[6];
  for (uint32_t k = 0; k < 6; k++) {
    fetch[k] = DestinationWord(base, destination, k);
  }
  fetch[1] = (fetch[1] & 0xFFFu) | GpuPhysicalAddress(fetch[1] & 0xFFFFF000u);
  fetch[5] = (fetch[5] & 0xFFFu) | GpuPhysicalAddress(fetch[5] & 0xFFFFF000u);
  return ResolveFetch(commands, base, source, fetch, rect, point, flags);
}

bool Passes::State::ResolveFetch(gpu::CommandList* commands, uint8_t* base, Target& source,
                                 const uint32_t fetch[6], const int32_t* rect,
                                 const int32_t* point, uint32_t flags) {
  boxed = aspect < 1.0f && !Renderer_ReplayingInRace();
  TextureCache::ResolveDestination dest;
  const Scale2 drawn_scale = BoxedOr(source);
  if (!textures.GetResolveDestination(fetch, drawn_scale, dest)) {
    return false;
  }
  if (kept_recording_on && !drawing_kept && !glow_history.ours && !dest.fresh &&
      sampled_pages.count(PageOf(fetch)) &&
      std::find(feedback_recording.begin(), feedback_recording.end(), PageOf(fetch)) ==
          feedback_recording.end()) {
    // The paint's reflection map, sampled before it's drawn (the paint reads
    // the last frame's): it's drawn whole again each frame between (through
    // its moved camera), so the next frame samples that redraw, as the game
    // does at the frame rate; stepped as a history, every frame between
    // would sample the tick's map.
    if (source.surface.pitch == kReflectionPitch && source.surface.msaa == 2 &&
        SBX_GET(tick_replay_reflection_map)) {
      kept_counts.reflection_feedback++;
    } else {
      NoteFeedback(fetch, drawn_scale, dest);
    }
  }
  textures.SetResolvedWide(fetch, drawn_scale.Stretched() || source.wide_content);
  // Source rectangle (left, top, right, bottom) and destination point.
  int32_t left = 0, top = 0, right = int32_t(dest.width), bottom = int32_t(dest.height);
  if (rect) {
    left = rect[0];
    top = rect[1];
    right = rect[2];
    bottom = rect[3];
  }
  int32_t x = point ? point[0] : 0, y = point ? point[1] : 0;
  left = std::max(left, 0);
  top = std::max(top, 0);
  right = std::min(right, int32_t(source.guest_extent.width));
  bottom = std::min(bottom, int32_t(source.guest_extent.height));
  int32_t width = std::min(right - left, int32_t(dest.width) - x);
  int32_t height = std::min(bottom - top, int32_t(dest.height) - y);
  uint64_t log_key = uint64_t(reinterpret_cast<uintptr_t>(&source)) * 31 + (fetch[1] >> 12);
  if (logged_resolves.insert(log_key).second) {
    SBX_LOG_INFO_IF(native_renderer_log_details,
                    "renderer: resolve from {} target (EDRAM base {}, pitch {}, MSAA {}, "
                    "format {}) rect {},{}-{},{} to {:08X} at {},{}, flags {:08X}",
                    source.depth ? "depth" : "color", source.surface.edram_base,
                    source.surface.pitch, source.surface.msaa, source.surface.format, left, top, right,
                    bottom, fetch[1] & 0xFFFFF000u, x, y, flags);
  }
  if (width <= 0 || height <= 0 || x < 0 || y < 0) {
    return false;
  }
  // Host pixels: each edge scaled and rounded the same way in source and
  // destination so the copy stays one to one.
  // Letterboxed (boxed), the frame's screens are in its 16:9 middle: copied
  // from there.
  Mapping from;
  from.scale = drawn_scale;
  if (boxed && UiTarget(source)) {
    from.offset[0] = ui_offset[0];
    from.offset[1] = ui_offset[1];
  }
  const Scale2 dest_scale = dest.scale;
  int32_t host_x = ScaledBy(x, dest_scale.x), host_y = ScaledBy(y, dest_scale.y);
  int32_t host_left = from.RoundX(left), host_top = from.RoundY(top);
  int32_t host_width =
      std::min({ScaledBy(x + width, dest_scale.x) - host_x, from.RoundX(left + width) - host_left,
                int32_t(dest.host_width) - host_x, int32_t(source.extent.width) - host_left});
  int32_t host_height =
      std::min({ScaledBy(y + height, dest_scale.y) - host_y, from.RoundY(top + height) - host_top,
                int32_t(dest.host_height) - host_y, int32_t(source.extent.height) - host_top});
  if (host_width <= 0 || host_height <= 0) {
    return false;
  }
  gpu::Pipeline* pipeline = GetResolvePipeline(dest.format, source.samples != gpu::SampleCount::k1);
  if (!pipeline) {
    return false;
  }
  gpu::BindingSet* set;
  set = gpu_device->AllocateSet(resolve_pools[frame], resolve_set_layout);
  if (!set) {
    return false;
  }
  gpu::Layout read_layout = source.depth ? gpu::Layout::kDepthRead : gpu::Layout::kShaderRead;
  Write({TextureWrite(set, 0, source.sample_view, gpu::BindingType::kCombinedTextureSampler,
                      resolve_sampler, read_layout)});

  EndRendering(commands);
  Transition(commands, source.image.image, source.aspects(), source.layout, read_layout);
  gpu::Layout dest_layout = dest.fresh ? gpu::Layout::kUndefined : gpu::Layout::kShaderRead;
  Transition(commands, dest.image, gpu::kAspectColor, dest_layout, gpu::Layout::kColorTarget);
  gpu::Rect2D area{{host_x, host_y}, {uint32_t(host_width), uint32_t(host_height)}};
  gpu::RenderingDesc info;
  info.area = area;
  info.color_count = 1;
  info.colors[0].view = dest.view;
  info.colors[0].load = gpu::LoadOp::kLoad;
  commands->BeginRendering(info);
  gpu::Viewport viewport{float(host_x),      float(host_y), float(host_width),
                         float(host_height), 0.0f,          1.0f};
  commands->SetViewport(viewport);
  commands->SetScissor(area);
  commands->BindPipeline(pipeline);
  commands->BindSets(gpu::BindPoint::kGraphics, resolve_layout, 0, {&set, 1});
  // Exponent bias: flags bits 26-31, signed (likely; 0xF4000000 is -3 on the
  // main view's HDR copies).
  // Red/blue swapped as the library's Resolve sets RB_COPY_DEST_INFO
  // copy_dest_swap: when the destination swizzle takes X from a component
  // other than the first (bits 1-3 of fetch word 3).
  bool swap = !source.depth && ((fetch[3] >> 1) & 7) != 0;
  struct {
    int32_t offset[2];
    int32_t samples;
    float scale;
    int32_t swap_red_blue;
  } constants{{host_left - host_x, host_top - host_y},
              source.depth ? 1 : int32_t(source.samples),
              std::ldexp(1.0f, int32_t(flags) >> 26), swap ? 1 : 0};
  commands->PushConstants(resolve_layout, gpu::kStagePixel, 0, sizeof(constants), &constants);
  commands->Draw(3, 1, 0, 0);
  commands->EndRendering();
  recorded.valid = false;
  Transition(commands, dest.image, gpu::kAspectColor, dest_layout, gpu::Layout::kShaderRead);
  Resolved& resolved = frame_resolves.emplace_back();
  resolved = {dest.image, {dest.host_width, dest.host_height}, fetch[1] & 0xFFFFF000u,
              fetch[1] & 0x3F, flags, dest.format};
  std::copy(fetch, fetch + 6, resolved.fetch);
  if (!glow_history.ours &&
      (resolved.address & 0x1FFFF000u) == (glow_history.fetch[1] & 0x1FFFF000u)) {
    if (Renderer_ReplayingLogicList()) {
      glow_history.flags = flags;
    } else {
      glow_history.image = nullptr;  // the game wrote it this frame itself: kept
    }
  }
  if (log_glow && dest.width == 256 && dest.height == 144 && !(flags & 0x100)) {
    uint32_t address = resolved.address & 0x1FFFF000u;
    glow_frame.addresses.push_back(address);
    if (address == glow_frame.cross_fade_texture) {
      // The texture the cross-fade reads: the history.
      glow_frame.history_resolves++;
      glow_frame.history_address = address;
    }
  }
  return true;
}

bool Passes::State::CreateMovieResources(gpu::Extent2D extent) {
  if (!movie_layout) {
    constexpr gpu::BindingType kCombined = gpu::BindingType::kCombinedTextureSampler;
    movie_set_layout = MakeBindingLayout({{0, kCombined, 1, gpu::kStagePixel},
                                          {1, kCombined, 1, gpu::kStagePixel},
                                          {2, kCombined, 1, gpu::kStagePixel}});
    movie_layout = movie_set_layout
                       ? MakePipelineLayout({movie_set_layout}, {gpu::kStagePixel, 0, 16})
                       : nullptr;
    movie_pixel = MakeShader(gpu::kStagePixel, k_movie_frag, sizeof(k_movie_frag));
    // Bilinear, as the movie library's sampler states.
    gpu::SamplerDesc sampler_info;
    sampler_info.mag = sampler_info.min = gpu::Filter::kLinear;
    sampler_info.address_u = sampler_info.address_v = sampler_info.address_w =
        gpu::AddressMode::kClampToEdge;
    movie_sampler = gpu_device->CreateSampler(sampler_info);
    movie_pool = MakePool(frames_in_flight, {{kCombined, 3 * frames_in_flight}});
    if (!movie_set_layout || !movie_layout || !movie_pixel || !movie_sampler || !movie_pool) {
      return false;
    }
  }
  // A new size: the game's movies are all 1280x720, but the intro movie
  // (INTRO.mp4, 854x480) plays first. The pool holds one set per frame in
  // flight, so the old sets go back to it (and the old planes are freed)
  // before the new ones; else AllocateSet fails and every later movie is
  // black.
  if (!movie_uploads.empty()) {
    gpu_device->WaitIdle();
    for (MovieUpload& upload : movie_uploads) {
      for (Image& plane : upload.planes) {
        if (plane.view) {
          gpu_device->Destroy(plane.view);
        }
        if (plane.image) {
          gpu_memory::Freed(gpu_memory::Kind::kImage, plane.image->allocated());
          gpu_device->Destroy(plane.image);
        }
      }
      if (upload.staging) {
        gpu_memory::Freed(gpu_memory::Kind::kOther, upload.staging->allocated());
        gpu_device->Destroy(upload.staging);
      }
    }
    gpu_device->ResetPool(movie_pool);
  }
  movie_uploads.assign(frames_in_flight, {});
  movie_extent = extent;
  const gpu::Extent2D sizes[3] = {
      extent, {extent.width / 2, extent.height / 2}, {extent.width / 2, extent.height / 2}};
  const uint64_t staging_size = uint64_t(extent.width) * extent.height * 3 / 2;
  for (MovieUpload& upload : movie_uploads) {
    for (uint32_t i = 0; i < 3; i++) {
      if (!CreateImage(upload.planes[i], gpu::TextureType::k2D, gpu::ViewType::k2D,
                       gpu::Format::kR8Unorm, {sizes[i].width, sizes[i].height, 1}, 1,
                       gpu::kTextureSampled | gpu::kTextureCopyDest, gpu::kAspectColor, 0,
                       gpu::SampleCount::k1)) {
        return false;
      }
    }
    upload.staging = gpu_device->CreateBuffer(
        {staging_size, gpu::kBufferCopySource, gpu::Memory::kUpload, "movie staging"});
    if (!upload.staging) {
      return false;
    }
    upload.mapped = upload.staging->mapped();
    gpu_memory::Allocated(gpu_memory::Kind::kOther, upload.staging->allocated());
    upload.set = gpu_device->AllocateSet(movie_pool, movie_set_layout);
    if (!upload.set) {
      return false;
    }
    Write({CombinedWrite(upload.set, 0, upload.planes[0].view, movie_sampler),
           CombinedWrite(upload.set, 1, upload.planes[1].view, movie_sampler),
           CombinedWrite(upload.set, 2, upload.planes[2].view, movie_sampler)});
  }
  return true;
}

gpu::Pipeline* Passes::State::GetMoviePipeline(gpu::Format format, gpu::SampleCount samples) {
  auto [it, added] = movie_pipelines.try_emplace({format, samples}, nullptr);
  if (added) {
    it->second = MakeFullscreenPipeline(movie_pixel, movie_layout, format, samples);
    if (!it->second) {
      SBX_LOG_ERROR("renderer: couldn't create a movie pipeline for format {}",
                    gpu::FormatName(format));
    }
  }
  return it->second;
}

void Passes::DrawMovie(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                       const MoviePlanes& planes) {
  State& s = *state_;
  if (s.keeper.recording()) {
    s.keeper.OnEvent(KeptEventKind::kMovie, {device, planes.width, planes.height});
  }
  if (s.movie_failed || !planes.width || !planes.height) {
    return;
  }
  if (planes.width != s.movie_extent.width || planes.height != s.movie_extent.height) {
    if (!s.CreateMovieResources({planes.width, planes.height})) {
      SBX_LOG_ERROR("renderer: couldn't make the movies' resources; movies aren't drawn");
      s.movie_failed = true;
      return;
    }
    SBX_LOG_INFO_IF(native_renderer_log_details,
                    "renderer: movies drawn from {}x{} planes", planes.width, planes.height);
  }
  uint32_t object = DeviceWord(base, device, kDeviceRenderTarget0);
  Target* target = object ? s.GetTarget(commands, base, object, false) : nullptr;
  if (!target) {
    return;
  }
  gpu::Pipeline* pipeline = s.GetMoviePipeline(target->format, target->samples);
  if (!pipeline) {
    return;
  }
  State::MovieUpload& upload = s.movie_uploads[s.frame];
  const gpu::Extent2D sizes[3] = {{planes.width, planes.height},
                                  {planes.width / 2, planes.height / 2},
                                  {planes.width / 2, planes.height / 2}};
  const uint8_t* sources[3] = {planes.y, planes.u, planes.v};
  uint64_t offsets[3];
  uint64_t offset = 0;
  for (uint32_t i = 0; i < 3; i++) {
    offsets[i] = offset;
    uint64_t bytes = uint64_t(sizes[i].width) * sizes[i].height;
    std::memcpy(upload.mapped + offset, sources[i], bytes);
    offset += bytes;
  }
  s.EndRendering(commands);
  for (uint32_t i = 0; i < 3; i++) {
    Transition(commands, upload.planes[i].image, gpu::kAspectColor, upload.layouts[i],
               gpu::Layout::kCopyDest);
    gpu::BufferTextureCopy copy;
    copy.buffer_offset = offsets[i];
    copy.subresource = {gpu::kAspectColor, 0, 0, 1};
    copy.extent = {sizes[i].width, sizes[i].height, 1};
    commands->CopyBufferToTexture(upload.staging, upload.planes[i].image, gpu::Layout::kCopyDest,
                                  {&copy, 1});
    Transition(commands, upload.planes[i].image, gpu::kAspectColor, upload.layouts[i],
               gpu::Layout::kShaderRead);
  }
  // The movie library's rectangle: the target's top-left 1280x720 guest
  // pixels (the frame's 16:9 middle at another aspect).
  s.boxed = s.aspect < 1.0f && !Renderer_ReplayingInRace();
  const State::Mapping mapping = s.DrawMapping(*target, State::DrawShape{});
  const int32_t left = mapping.RoundX(0), top = mapping.RoundY(0);
  int32_t width = std::min(mapping.RoundX(1280) - left, int32_t(target->extent.width) - left);
  int32_t height = std::min(mapping.RoundY(720) - top, int32_t(target->extent.height) - top);
  if (width <= 0 || height <= 0) {
    return;
  }
  Transition(commands, target->image.image, target->aspects(), target->layout,
             gpu::Layout::kColorTarget);
  gpu::Rect2D area{{left, top}, {uint32_t(width), uint32_t(height)}};
  gpu::RenderingDesc info;
  info.area = area;
  info.color_count = 1;
  info.colors[0].view = target->image.view;
  info.colors[0].load = gpu::LoadOp::kLoad;
  commands->BeginRendering(info);
  gpu::Viewport viewport{float(left), float(top), float(width), float(height), 0.0f, 1.0f};
  commands->SetViewport(viewport);
  commands->SetScissor(area);
  commands->BindPipeline(pipeline);
  commands->BindSets(gpu::BindPoint::kGraphics, s.movie_layout, 0, {&upload.set, 1});
  float constants[4] = {float(left), float(top), float(width), float(height)};
  commands->PushConstants(s.movie_layout, gpu::kStagePixel, 0, sizeof(constants), constants);
  commands->Draw(3, 1, 0, 0);
  commands->EndRendering();
  s.recorded.valid = false;
  s.stats.movie_draws++;
}

void Passes::AfterClear(gpu::CommandList* commands, uint8_t* base, uint32_t payload,
                        uint32_t arg1) {
  State& s = *state_;
  if (s.keeper.recording()) {
    s.keeper.OnEvent(KeptEventKind::kClear, {payload, arg1});
  }
  uint32_t device = guest::LoadU32(base, kDevicePointer);
  // Command 26's item (280 bytes): +4 rect count (rects from +12), +8 flags
  // (bits 0-3 render targets 0-3, 0x10 Z, 0x20 stencil), +268 color
  // (D3DCOLOR), +272 Z, +276 stencil. Rects are ignored: the whole target
  // is cleared.
  for (uint32_t i = 0; i < arg1; i++) {
    uint32_t item = payload + 280 * i;
    uint32_t flags = guest::LoadU32(base, item + 8);
    s.stats.clears++;
    if (guest::LoadU32(base, item + 4)) {
      s.stats.clear_rects++;
    }
    const uint32_t color = guest::LoadU32(base, item + 268);
    const uint32_t z = guest::LoadU32(base, item + 272);
    const uint32_t stencil = guest::LoadU32(base, item + 276);
    if (s.kept_recording_on) {
      State::KeptEntry& entry = s.RecordKeptEntry(KeptEventKind::kClear, base, device);
      entry.args = {flags, color, z, stencil};
    }
    s.ClearItem(commands, base, device, flags, color, z, stencil);
  }
}

void Passes::State::ClearItem(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                              uint32_t flags, uint32_t color, uint32_t z, uint32_t stencil) {
  State& s = *this;
  if (flags & 0xF) {
    ClearValue value{};
    value.color = {{float((color >> 16) & 0xFF) / 255.0f, float((color >> 8) & 0xFF) / 255.0f,
                    float(color & 0xFF) / 255.0f, float(color >> 24) / 255.0f}};
    if (flags & 0xE) {
      s.stats.extra_targets++;
    }
    if (uint32_t object = DeviceWord(base, device, kDeviceRenderTarget0); object && (flags & 1)) {
      if (Target* target = s.GetTarget(commands, base, object, false)) {
        s.ClearTarget(commands, *target, value);
      }
    }
  }
  if (flags & 0x30) {
    uint32_t object = DeviceWord(base, device, kDeviceDepthStencil);
    Target* target = object ? s.GetTarget(commands, base, object, true) : nullptr;
    if (target) {
      ClearValue value{};
      std::memcpy(&value.depth_stencil.depth, &z, 4);
      value.depth_stencil.stencil = stencil & 0xFF;
      s.ClearTarget(
          commands, *target, value,
          ((flags & 0x10) ? gpu::kAspectDepth : 0) | ((flags & 0x20) ? gpu::kAspectStencil : 0));
    }
  }
}

void Passes::AfterResolve(gpu::CommandList* commands, uint8_t* base, uint32_t payload,
                          uint32_t arg1) {
  State& s = *state_;
  if (s.keeper.recording()) {
    s.keeper.OnEvent(KeptEventKind::kResolve, {payload, arg1});
  }
  uint32_t device = guest::LoadU32(base, kDevicePointer);
  // Command 25's item (68 bytes); its flags are State::Resolve's.
  for (uint32_t i = 0; i < arg1; i++) {
    uint32_t item = payload + 68 * i;
    const uint32_t fields = guest::LoadU32(base, item);
    const uint32_t decoded[13] = {
        fields,
        guest::LoadU32(base, item + 4),  // flags
        guest::LoadU32(base, item + 8),  // rect
        guest::LoadU32(base, item + 12),
        guest::LoadU32(base, item + 16),
        guest::LoadU32(base, item + 20),
        (fields & 2) ? guest::LoadU32(base, item + 24) : 0,  // destination
        guest::LoadU32(base, item + 28),  // point
        guest::LoadU32(base, item + 32),
        uint32_t(guest::LoadU32(base, item + 36) || guest::LoadU32(base, item + 40)),
        guest::LoadU32(base, item + 44),  // the clear color's 4 bytes
        guest::LoadU32(base, item + 48),  // Z
        guest::LoadU32(base, item + 52),  // stencil
    };
    if (s.kept_recording_on) {
      State::KeptEntry& entry = s.RecordKeptEntry(KeptEventKind::kResolve, base, device);
      std::copy(std::begin(decoded), std::end(decoded), entry.args.begin());
      s.KeepDestination(entry, base, decoded[6]);
    }
    s.ResolveItem(commands, base, device, decoded);
  }
}

void Passes::State::ResolveItem(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                                const uint32_t* f) {
  const uint32_t fields = f[0];
  int32_t rect[4], point[2];
  for (uint32_t k = 0; k < 4; k++) {
    rect[k] = int32_t(f[2 + k]);
  }
  point[0] = int32_t(f[7]);
  point[1] = int32_t(f[8]);
  // The clear color's 4 bytes, as floats.
  float color[4] = {};
  for (uint32_t c = 0; (fields & 8) && c < 4; c++) {
    color[c] = float((f[10] >> (24 - 8 * c)) & 0xFF) / 255.0f;
  }
  float clear_z;
  std::memcpy(&clear_z, &f[11], 4);
  Resolve(commands, base, device, f[1], (fields & 1) ? rect : nullptr, f[6],
          (fields & 4) ? point : nullptr, f[9] != 0, color, clear_z, f[12], true);
}

void Passes::State::Resolve(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                            uint32_t flags, const int32_t* rect, uint32_t destination,
                            const int32_t* point, bool level_or_slice, const float* clear_color,
                            float clear_z, uint32_t clear_stencil, bool apply_clears) {
  // Flags as the XDK's D3DRESOLVE ones, likely: bits 0-1 render target, 0x4
  // depth instead, 0x100 then clear the render target, 0x200 clear depth
  // and stencil, bits 26-31 exponent bias.
  constexpr uint32_t kKnownFlags = 0xFC000000u | 0x300 | 0x7;
  if (flags & ~kKnownFlags) {
    stats.resolve_unknown_flags++;
    stats.resolve_flags_sample = flags;
  }
  bool from_depth = flags & 4;
  uint32_t color_object = DeviceWord(base, device, kDeviceRenderTarget0 + 4 * (flags & 3));
  uint32_t depth_object = DeviceWord(base, device, kDeviceDepthStencil);
  uint32_t source_object = from_depth ? depth_object : color_object;
  Target* source = source_object ? GetTarget(commands, base, source_object, from_depth) : nullptr;
  if (source && !from_depth && destination && source->surface.msaa == 2 &&
      source->surface.pitch == kMirrorPitch) {
    mirror_texture = GpuPhysicalAddress(DestinationWord(base, destination, 1) &
                                        0xFFFFF000u);  // its fetch constant's word 1
  }
  if (source && !from_depth && IsMainViewSurface(source->surface) &&
      source->format == gpu::Format::kR16G16B16A16Float) {
    // The main view's color: in a race, its first resolve is the opaque
    // scene (read by the transparent draws), its second the whole scene, read
    // by the post-processing. CMAA2 goes before that one by default, so the
    // post-processing reads the anti-aliased scene.
    ++main_view_resolves;
    if (main_view_resolves == kXeGtaoRaceResolve) {
      if (xegtaos[kRaceView].enabled) {
        XeGTAOAtResolve(commands, base, device, *source, kRaceView);
      } else if (MotionWanted(kRaceView)) {
        BuildDepthMotion(commands, base, device, kRaceView);
      }
      if (upscale) {
        // The whole scene, before the post-processing reads it. With DLSS
        // the resolve (and the rest of the frame) takes the full-size view.
        source = ApplyUpscaler(commands, base, color_object, *source, kRaceView);
      }
    }
    if (source == final_color_target) {
      // The game's final color is in: the tone mapping and CAS before it's shown.
      final_color_target = nullptr;
      ApplyFinalPasses(commands, final_passes, *source, MainViewDrawn(*source), 1.0f);
      ShowAaDebug(commands, *source, MainViewDrawn(*source));
    }
    if (main_view_resolves == cmaa2_at) {
      // Its drawn part; HDR stored at 8x (the resolves' exponent bias -3).
      const gpu::Extent2D extent = MainViewDrawn(*source);
      if (!upscale) {
        ApplyAntiAliasing(commands, race_aa, *source, extent, 0.125f);
      }
      if (frame_blend.strength > 0) {
        ApplyFrameBlend(commands, *source);
      }
    }
  }
  // --ao_mirror: the rear-view mirror's view, at its resolve.
  if (source && !from_depth && xegtaos[kMirrorView].enabled &&
      ViewOf(*source) == kMirrorView) {
    XeGTAOAtResolve(commands, base, device, *source, kMirrorView);
  }
  if (record_draws) {
    frame_dump::Resolve& r = dump_frame.resolves.emplace_back();
    r.after_draws = uint32_t(dump_frame.draws.size());
    r.flags = flags;
    r.from_depth = from_depth;
    if (source) {
      r.pitch = source->surface.pitch;
      r.msaa = source->surface.msaa;
      r.edram_base = source->surface.edram_base;
      r.surface_format = source->surface.format;
    }
    if (rect) {
      r.has_rect = true;
      std::copy(rect, rect + 4, r.rect.begin());
    }
    r.destination = destination;
    if (destination) {
      r.destination_address = GpuPhysicalAddress(DestinationWord(base, destination, 1) &
                                                 0xFFFFF000u);  // its fetch constant's word 1
    }
    r.main_view_resolve = source && !from_depth && IsMainViewSurface(source->surface) &&
                                  source->format == gpu::Format::kR16G16B16A16Float
                              ? main_view_resolves
                              : 0;
  }
  if (source && destination && !level_or_slice &&
      ResolveInto(commands, base, *source, destination, rect, point, flags)) {
    stats.resolves++;
  } else {
    stats.resolves_skipped++;
  }
  if (!apply_clears) {
    return;
  }
  // After upscaling, the target cleared is the full-size one; the next
  // frame draws into its render-size twin, cleared with it.
  auto clear = [&](Target& target, const ClearValue& value) {
    ClearTarget(commands, target, value);
    if (target.render_res || !upscaled || !IsUpscaledSurface(target.surface)) {
      return;
    }
    const std::array<uint32_t, 7> key{uint32_t(target.depth), target.surface.edram_base,
                                      target.surface.pitch,   target.surface.msaa,
                                      uint32_t(target.format), tiling ? 1u : 0u, 1u};
    if (auto it = targets.find(key); it != targets.end() && it->second.image.image) {
      ClearTarget(commands, it->second, value);
    }
  };
  if ((flags & 0x100) && color_object) {
    if (Target* target = GetTarget(commands, base, color_object, false)) {
      ClearValue value{};
      for (uint32_t c = 0; clear_color && c < 4; c++) {
        value.color.float32[c] = clear_color[c];
      }
      clear(*target, value);
    }
  }
  if ((flags & 0x200) && depth_object) {
    if (Target* target = GetTarget(commands, base, depth_object, true)) {
      ClearValue value{};
      value.depth_stencil.depth = clear_z;
      value.depth_stencil.stencil = clear_stencil & 0xFF;
      clear(*target, value);
    }
  }
}

void Passes::BeginTiling(gpu::CommandList* commands, uint8_t* base, uint32_t payload) {
  State& s = *state_;
  if (s.keeper.recording()) {
    s.keeper.OnEvent(KeptEventKind::kBeginTiling, {payload});
  }
  uint32_t device = guest::LoadU32(base, kDevicePointer);
  // Command 32's item (16 bytes): +0 flags, +4 tile count, +8 the tiles'
  // rectangles (16 bytes each: left, top, right, bottom). BeginTiling's
  // clear color and Z are the float at 0x82000A24, stencil 0.
  uint32_t flags = guest::LoadU32(base, payload);
  uint32_t count = guest::LoadU32(base, payload + 4);
  uint32_t rects = guest::LoadU32(base, payload + 8);
  uint32_t width = 0, height = 0;
  std::string tiles;
  for (uint32_t i = 0; rects && i < count && i < 16; i++) {
    int32_t r[4];
    for (uint32_t k = 0; k < 4; k++) {
      r[k] = int32_t(guest::LoadU32(base, rects + 16 * i + 4 * k));
    }
    width = std::max(width, uint32_t(std::max(r[2], 0)));
    height = std::max(height, uint32_t(std::max(r[3], 0)));
    tiles += std::format(" {},{}-{},{}", r[0], r[1], r[2], r[3]);
  }
  uint32_t clear_bits = guest::LoadU32(base, 0x82000A24);
  float clear;
  std::memcpy(&clear, &clear_bits, 4);
  if (s.logged_tilings.insert(uint64_t(rects) << 32 | count).second) {
    SBX_LOG_INFO_IF(native_renderer_log_details,
                    "renderer: begin tiling: flags {:X}, {} tiles:{}; clear color and Z {}",
                    flags, count, tiles, clear);
  }
  if (s.kept_recording_on) {
    State::KeptEntry& entry = s.RecordKeptEntry(KeptEventKind::kBeginTiling, base, device);
    entry.args = {width, height, clear_bits};
  }
  s.BeginTilingWith(commands, base, device, width, height, clear);
}

void Passes::State::BeginTilingWith(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                                    uint32_t width, uint32_t height, float clear) {
  State& s = *this;
  s.EndRendering(commands);
  s.tiling = true;
  s.tiling_extent = {std::min(width, 8192u), std::min(height, 8192u)};
  s.stats.tilings++;
  // Each tile starts cleared to these.
  if (uint32_t object = DeviceWord(base, device, kDeviceRenderTarget0)) {
    if (Target* target = s.GetTarget(commands, base, object, false)) {
      ClearValue value{};
      value.color = {{clear, clear, clear, clear}};
      s.ClearTarget(commands, *target, value);
    }
  }
  if (uint32_t object = DeviceWord(base, device, kDeviceDepthStencil)) {
    if (Target* target = s.GetTarget(commands, base, object, true)) {
      ClearValue value{};
      value.depth_stencil = {clear, 0};
      s.ClearTarget(commands, *target, value);
    }
  }
}

void Passes::TiledResolve(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                          uint32_t flags, uint32_t rect_address, uint32_t destination,
                          uint32_t point_address, uint32_t clear_color_address, float clear_z,
                          uint32_t tile, uint32_t tiles) {
  State& s = *state_;
  if (s.keeper.recording()) {
    s.keeper.OnEvent(KeptEventKind::kTiledResolve,
                     {device, flags, rect_address, destination, point_address, clear_color_address,
                      std::bit_cast<uint32_t>(clear_z), tile, tiles});
  }
  int32_t rect[4] = {}, point[2] = {};
  for (uint32_t k = 0; rect_address && k < 4; k++) {
    rect[k] = int32_t(guest::LoadU32(base, rect_address + 4 * k));
  }
  for (uint32_t k = 0; point_address && k < 2; k++) {
    point[k] = int32_t(guest::LoadU32(base, point_address + 4 * k));
  }
  float color[4] = {};
  for (uint32_t c = 0; clear_color_address && c < 4; c++) {
    uint32_t bits = guest::LoadU32(base, clear_color_address + 4 * c);
    std::memcpy(&color[c], &bits, 4);
  }
  if (s.logged_tiled_resolves.insert(uint64_t(destination) << 8 | tile).second) {
    SBX_LOG_INFO_IF(native_renderer_log_details,
                    "renderer: tiled resolve {} of {}: flags {:08X}, rect {},{}-{},{}, to "
                    "{:08X} at {},{}",
                    tile + 1, tiles, flags, rect_address ? rect[0] : -1, rect_address ? rect[1] : -1,
                    rect_address ? rect[2] : -1, rect_address ? rect[3] : -1, destination,
                    point_address ? point[0] : -1, point_address ? point[1] : -1);
  }
  if (s.kept_recording_on) {
    State::KeptEntry& entry = s.RecordKeptEntry(KeptEventKind::kTiledResolve, base, device);
    entry.args = {flags,
                  rect_address != 0,
                  uint32_t(rect[0]),
                  uint32_t(rect[1]),
                  uint32_t(rect[2]),
                  uint32_t(rect[3]),
                  destination,
                  point_address != 0,
                  uint32_t(point[0]),
                  uint32_t(point[1]),
                  std::bit_cast<uint32_t>(color[0]),
                  std::bit_cast<uint32_t>(color[1]),
                  std::bit_cast<uint32_t>(color[2]),
                  std::bit_cast<uint32_t>(color[3]),
                  std::bit_cast<uint32_t>(clear_z),
                  tile,
                  tiles};
    s.KeepDestination(entry, base, destination);
  }
  s.TiledResolveWith(commands, base, device, flags, rect_address ? rect : nullptr, destination,
                     point_address ? point : nullptr, color, clear_z, tile, tiles);
}

void Passes::State::TiledResolveWith(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                                     uint32_t flags, const int32_t* rect, uint32_t destination,
                                     const int32_t* point, const float* color, float clear_z,
                                     uint32_t tile, uint32_t tiles) {
  State& s = *this;
  // The garage's view (and the menus' car views: pitch 1280, 4x MSAA, 7e3)
  // is drawn whole, so AO and anti-aliasing run once before its first tile
  // is resolved, at the resolve's exponent bias.
  if (tile == 0 && !(flags & 4) && s.xegtaos[State::kMenuView].enabled) {
    uint32_t object = DeviceWord(base, device, kDeviceRenderTarget0 + 4 * (flags & 3));
    Target* source = object ? s.GetTarget(commands, base, object, false) : nullptr;
    if (source && s.ViewOf(*source) == State::kMenuView) {
      s.XeGTAOAtResolve(commands, base, device, *source, State::kMenuView);
    }
  }
  if (tile == 0 && !(flags & 4) && (s.cmaa2 || s.fxaa || s.upscale || s.aa_debug)) {
    uint32_t object = DeviceWord(base, device, kDeviceRenderTarget0 + 4 * (flags & 3));
    Target* source = object ? s.GetTarget(commands, base, object, false) : nullptr;
    if (source && source->surface.msaa == 2 &&  // the guest's 4x, whatever --msaa draws
        source->format == gpu::Format::kR16G16B16A16Float) {
      if (s.upscale && !s.upscaled) {
        // The upscaler, as on the race view; the tiles are then resolved
        // from the full-size target it wrote (GetTarget after `upscaled`).
        if (s.ViewOf(*source) == State::kMenuView) {
          s.BuildDepthMotion(commands, base, device, State::kMenuView);
        }
        s.ApplyUpscaler(commands, base, object, *source, State::kMenuView);
      } else if (!s.upscale) {
        auto [it, added] = s.tiled_aa.try_emplace(source);
        if (added) {
          it->second.name = "garage view";
        }
        const float exposure = std::ldexp(1.0f, int32_t(flags) >> 26);
        s.ApplyAntiAliasing(commands, it->second, *source, source->extent, exposure);
      }
    }
  }
  // The tone mapping, CAS and HDR scene, as on the race's view: after the
  // AO and anti-aliasing (and the upscaler, whose full-size target the tiles
  // are resolved from), on the part drawn.
  if (tile == 0 && !(flags & 4) && (s.tone_mapping || SBX_GET(cas))) {
    uint32_t object = DeviceWord(base, device, kDeviceRenderTarget0 + 4 * (flags & 3));
    Target* source = object ? s.GetTarget(commands, base, object, false) : nullptr;
    if (source && s.IsGarageViewSurface(source->surface) &&
        source->format == gpu::Format::kR16G16B16A16Float) {
      const gpu::Extent2D drawn = State::ScaledBy(s.tiling_extent, source->scale);
      const gpu::Extent2D extent{std::min(drawn.width, source->extent.width),
                                 std::min(drawn.height, source->extent.height)};
      State::FinalPasses& f = s.tiled_final[source];
      if (f.tried && !(f.extent == extent)) {
        s.gpu_device->WaitIdle();  // a new tiling size: made again
        s.FreeFinalPasses(f);
      }
      s.ApplyFinalPasses(commands, f, *source, extent, std::ldexp(1.0f, int32_t(flags) >> 26));
    }
  }
  // --aa_debug on the tiled view (the garage, the menus' car views), as the
  // race shows it on its final color: tiled views never reach the race's
  // spot, and their front buffer may not either.
  if (tile == 0 && !(flags & 4) && s.aa_debug) {
    uint32_t object = DeviceWord(base, device, kDeviceRenderTarget0 + 4 * (flags & 3));
    Target* source = object ? s.GetTarget(commands, base, object, false) : nullptr;
    if (source && source->surface.msaa == 2 &&
        source->format == gpu::Format::kR16G16B16A16Float) {
      s.ShowAaDebug(commands, *source, source->extent);
    }
  }
  // The library clears the target between tiles; the whole surface is
  // drawn at once here, so only the last tile's clears are made.
  s.Resolve(commands, base, device, flags, rect, destination, point, false, color, clear_z, 0,
            tile + 1 >= tiles);
  s.stats.tiled_resolves++;
}

void Passes::EndTiling() {
  if (state_->keeper.recording()) {
    state_->keeper.OnEvent(KeptEventKind::kEndTiling, {});
  }
  if (state_->kept_recording_on) {
    state_->RecordKeptEntry(KeptEventKind::kEndTiling, state_->guest_base,
                            guest::LoadU32(state_->guest_base, kDevicePointer));
  }
  state_->tiling = false;
}

void Passes::FrontBufferResolve(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                                uint32_t front_buffer) {
  State& s = *state_;
  if (s.keeper.recording()) {
    s.keeper.OnEvent(KeptEventKind::kFrontBufferResolve, {device, front_buffer});
  }
  // The front buffer's size, from its fetch constant's word 2 (2D: width - 1
  // in bits 0-12, height - 1 in bits 13-25).
  const uint32_t size = front_buffer ? guest::LoadU32(base, front_buffer + 28 + 8) : 0;
  if (s.kept_recording_on) {
    State::KeptEntry& entry = s.RecordKeptEntry(KeptEventKind::kFrontBufferResolve, base, device);
    entry.args = {size};
  }
  s.FrontBufferResolveWith(commands, base, device, size);
  uint32_t object = DeviceWord(base, device, kDeviceRenderTarget0);
  if (!s.logged_front) {
    s.logged_front = true;
    Surface surface = object ? ReadSurface(base, object) : Surface{};
    uint32_t format = front_buffer ? guest::LoadU32(base, front_buffer + 28 + 4) & 0x3F : 0;
    SBX_LOG_INFO_IF(native_renderer_log_details,
                    "renderer: front buffer resolve: device {:08X} (ours {:08X}), render "
                    "target 0 {:08X} (pitch {}, MSAA {}, format {}, EDRAM base {}), into {:08X}: "
                    "{}x{} format {}",
                    device, guest::LoadU32(base, kDevicePointer), object, surface.pitch, surface.msaa,
                    surface.format, surface.edram_base, front_buffer, s.front_extent.width,
                    s.front_extent.height, format);
  }
}

void Passes::State::FrontBufferResolveWith(gpu::CommandList* commands, uint8_t* base,
                                           uint32_t device, uint32_t size) {
  State& s = *this;
  uint32_t object = DeviceWord(base, device, kDeviceRenderTarget0);
  Target* target = object ? s.GetTarget(commands, base, object, false) : nullptr;
  s.front_extent = {(size & 0x1FFF) + 1, ((size >> 13) & 0x1FFF) + 1};
  s.front = target;
  if (target) {
    s.last_front = target;
    // --aa_debug where the race's final color didn't take it (the garage):
    // the whole finished picture, before it's shown.
    s.ShowAaDebug(commands, *target,
                  {std::min(s.front_extent.width, target->extent.width),
                   std::min(s.front_extent.height, target->extent.height)});
  }
}

void Passes::State::NoteFeedback(const uint32_t fetch[6], Scale2 scale,
                                 const TextureCache::ResolveDestination& dest) {
  const uint32_t page = PageOf(fetch);
  Feedback& f = feedback[page];
  const gpu::Extent2D extent{dest.host_width, dest.host_height};
  if (!f.output.image || f.extent.width != extent.width || f.extent.height != extent.height ||
      f.format != dest.format) {
    FreeImage(f.output);
    f.output_made = false;
    constexpr uint32_t kUsage =
        gpu::kTextureSampled | gpu::kTextureCopySource | gpu::kTextureCopyDest;
    if (!CreateImage(f.output, gpu::TextureType::k2D, gpu::ViewType::k2D, dest.format,
                     {extent.width, extent.height, 1}, 1, kUsage, gpu::kAspectColor)) {
      FreeImage(f.output);
      feedback.erase(page);
      return;
    }
    f.extent = extent;
    f.format = dest.format;
  }
  std::copy(fetch, fetch + 6, f.fetch.begin());
  f.scale = scale;
  f.image = dest.image;
  f.started = false;
  feedback_recording.push_back(page);
}

void Passes::State::BeginFeedback(gpu::CommandList* commands) {
  for (uint32_t page : feedback_run) {
    auto it = feedback.find(page);
    if (it == feedback.end()) {
      continue;
    }
    Feedback& f = it->second;
    f.started = false;
    TextureCache::ResolveDestination dest;
    // The same image still, holding the tick's result: kept to put back.
    if (!textures.IsResolved(f.fetch.data()) ||
        !textures.GetResolveDestination(f.fetch.data(), f.scale, dest) || dest.fresh ||
        dest.image != f.image || dest.host_width != f.extent.width ||
        dest.host_height != f.extent.height || dest.format != f.format) {
      continue;
    }
    EndRendering(commands);
    CopyWhole(commands, dest.image, f.output.image, !f.output_made, f.extent);
    f.output_made = true;
    f.started = true;
    kept_counts.feedback++;
  }
}

void Passes::State::EndFeedback(gpu::CommandList* commands) {
  for (uint32_t page : feedback_run) {
    auto it = feedback.find(page);
    if (it == feedback.end() || !it->second.started) {
      continue;
    }
    Feedback& f = it->second;
    f.started = false;
    TextureCache::ResolveDestination dest;
    if (!textures.IsResolved(f.fetch.data()) ||
        !textures.GetResolveDestination(f.fetch.data(), f.scale, dest) || dest.fresh ||
        dest.image != f.image) {
      continue;
    }
    EndRendering(commands);
    CopyWhole(commands, f.output.image, dest.image, false, f.extent);
  }
}

void Passes::State::CopyWhole(gpu::CommandList* commands, gpu::Texture* from, gpu::Texture* to,
                              bool to_fresh, gpu::Extent2D extent) {
  gpu::Layout from_layout = gpu::Layout::kShaderRead;
  gpu::Layout to_layout = to_fresh ? gpu::Layout::kUndefined : gpu::Layout::kShaderRead;
  Transition(commands, from, gpu::kAspectColor, from_layout, gpu::Layout::kCopySource);
  Transition(commands, to, gpu::kAspectColor, to_layout, gpu::Layout::kCopyDest);
  gpu::TextureCopy copy;
  copy.src = copy.dst = {gpu::kAspectColor, 0, 0, 1};
  copy.extent = {extent.width, extent.height, 1};
  commands->CopyTexture(from, gpu::Layout::kCopySource, to, gpu::Layout::kCopyDest, {&copy, 1});
  Transition(commands, from, gpu::kAspectColor, from_layout, gpu::Layout::kShaderRead);
  Transition(commands, to, gpu::kAspectColor, to_layout, gpu::Layout::kShaderRead);
}

void Passes::State::UpdateGlowHistory(gpu::CommandList* commands, uint8_t* base) {
  GlowHistory& g = glow_history;
  g.pending = false;
  // Once a frame, and only for a history the ticks resolve into.
  if (g.image || !textures.IsResolved(g.fetch)) {
    return;
  }
  Target* source = GetTarget(commands, base, g.target, false);
  if (!source) {
    return;
  }
  const Scale2 scale = BoxedOr(*source);
  TextureCache::ResolveDestination dest;
  if (!textures.GetResolveDestination(g.fetch, scale, dest)) {
    return;
  }
  if (dest.fresh) {
    // Made just now (another scale than the ticks'): filled, nothing to keep.
    g.ours = true;
    ResolveFetch(commands, base, *source, g.fetch, nullptr, nullptr, g.flags);
    g.ours = false;
    return;
  }
  const gpu::Extent2D extent{dest.host_width, dest.host_height};
  if (!g.saved.image || g.extent.width != extent.width || g.extent.height != extent.height ||
      g.format != dest.format) {
    FreeImage(g.saved);
    if (!CreateImage(g.saved, gpu::TextureType::k2D, gpu::ViewType::k2D, dest.format,
                     {extent.width, extent.height, 1}, 1,
                     gpu::kTextureSampled | gpu::kTextureCopySource | gpu::kTextureCopyDest,
                     gpu::kAspectColor)) {
      return;
    }
    g.extent = extent;
    g.format = dest.format;
  }
  EndRendering(commands);
  CopyGlowHistory(commands, dest.image, g.saved.image, extent, false);
  g.image = dest.image;
  g.scale = scale;
  g.ours = true;
  if (!ResolveFetch(commands, base, *source, g.fetch, nullptr, nullptr, g.flags)) {
    g.image = nullptr;  // unchanged: nothing to put back
  }
  g.ours = false;
}

void Passes::State::RestoreGlowHistory(gpu::CommandList* commands) {
  GlowHistory& g = glow_history;
  g.pending = false;
  gpu::Texture* image = g.image;
  g.image = nullptr;
  TextureCache::ResolveDestination dest;
  // The same image still (not remade during the frame).
  if (!image || !textures.IsResolved(g.fetch) ||
      !textures.GetResolveDestination(g.fetch, g.scale, dest) || dest.image != image) {
    return;
  }
  EndRendering(commands);
  CopyGlowHistory(commands, image, g.saved.image, g.extent, true);
}

void Passes::State::CopyGlowHistory(gpu::CommandList* commands, gpu::Texture* history,
                                    gpu::Texture* saved, gpu::Extent2D extent, bool put_back) {
  gpu::Layout history_layout = gpu::Layout::kShaderRead;
  gpu::Layout saved_layout = put_back ? gpu::Layout::kCopyDest : gpu::Layout::kUndefined;
  Transition(commands, history, gpu::kAspectColor, history_layout,
             put_back ? gpu::Layout::kCopyDest : gpu::Layout::kCopySource);
  Transition(commands, saved, gpu::kAspectColor, saved_layout,
             put_back ? gpu::Layout::kCopySource : gpu::Layout::kCopyDest);
  gpu::TextureCopy copy;
  copy.src = copy.dst = {gpu::kAspectColor, 0, 0, 1};
  copy.extent = {extent.width, extent.height, 1};
  commands->CopyTexture(put_back ? saved : history, gpu::Layout::kCopySource,
                        put_back ? history : saved, gpu::Layout::kCopyDest, {&copy, 1});
  Transition(commands, history, gpu::kAspectColor, history_layout, gpu::Layout::kShaderRead);
  Transition(commands, saved, gpu::kAspectColor, saved_layout, gpu::Layout::kCopyDest);
}

void Passes::set_msaa(uint32_t samples) {
  State& s = *state_;
  // 1, 2, 4, 8 or 16, at most what the GPU takes; 0 the game's.
  if (samples != 0) {
    samples = std::min(std::bit_floor(std::clamp(samples, 1u, 16u)),
                       std::max(s.gpu_device->caps().max_samples, 1u));
  }
  if (samples == g_msaa_samples) {
    return;
  }
  g_msaa_samples = samples;
  SBX_LOG_INFO("renderer: msaa: the 3D views drawn with {}",
               samples == 0 ? std::string("the game's MSAA (2x race, 4x garage)")
               : samples == 1 ? std::string("one sample")
                              : std::format("{}x MSAA", samples));
  s.RemakeMultisampledTargets();
}

}  // namespace renderer
