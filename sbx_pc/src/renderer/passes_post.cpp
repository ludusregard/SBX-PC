// SBX's own passes over the finished 3D view and frame: anti-aliasing and the
// upscalers, tone mapping, CAS, HDR, the frame blend, the Xbox gamma and the
// turned displays.

#include "renderer/passes_state.h"

#include "base/log.h"
#include "renderer/hdr_present.h"
#include "renderer/window.h"
#include "base/settings.h"

#include "renderer/generated_cmaa2.h"
#include "renderer/generated_aa_in_frag.h"
#include "renderer/generated_aa_in_ms_frag.h"
#include "renderer/generated_aa_out_frag.h"
#include "renderer/generated_frame_blend_frag.h"
#include "renderer/generated_cas_frag.h"
#include "renderer/generated_exposure_comp.h"
#include "renderer/generated_tone_mapping_frag.h"
#include "renderer/generated_fxaa_frag.h"
#include "renderer/generated_gamma_comp.h"
#include "renderer/generated_aa_debug_frag.h"
#include "renderer/generated_aa_debug_ms_frag.h"
#include "renderer/generated_aa_debug_show_frag.h"
#include "renderer/generated_display_angle_frag.h"
#include "renderer/generated_hdr_encode_frag.h"
#include "renderer/generated_hdr_gain_frag.h"
#include "renderer/generated_hdr_tone_frag.h"

SBX_SETTING_DECLARE(bool, native_renderer_log_details);  // renderer/renderer.cpp
SBX_SETTING_DECLARE(std::string, xbox_gamma);  // renderer/passes.cpp
SBX_SETTING_DECLARE(bool, cas);  // renderer/passes.cpp
SBX_SETTING_DECLARE(double, cas_sharpness);  // renderer/passes.cpp
SBX_SETTING_DECLARE(double, tone_mapping_exposure);  // renderer/passes.cpp
SBX_SETTING_DECLARE(bool, auto_exposure);  // renderer/passes.cpp
SBX_SETTING_DECLARE(double, auto_exposure_key);  // renderer/passes.cpp
SBX_SETTING_DECLARE(double, auto_exposure_range);  // renderer/passes.cpp
SBX_SETTING_DECLARE(double, auto_exposure_low);  // renderer/passes.cpp
SBX_SETTING_DECLARE(double, auto_exposure_high);  // renderer/passes.cpp
SBX_SETTING_DECLARE(double, auto_exposure_speed);  // renderer/passes.cpp

namespace renderer {

bool Passes::State::CreateGammaResources() {
  gamma_table = MakeBuffer(256 * sizeof(uint32_t), gpu::kBufferStorage | gpu::kBufferCopyDest);
  if (!gamma_table) {
    return false;
  }
  gamma_set_layout =
      MakeBindingLayout({{0, gpu::BindingType::kStorageTexture, 1, gpu::kStageCompute},
                         {1, gpu::BindingType::kStorageBuffer, 1, gpu::kStageCompute, true}});
  if (!gamma_set_layout) {
    return false;
  }
  gamma_layout = MakePipelineLayout({gamma_set_layout}, {gpu::kStageCompute, 0, 8});
  if (!gamma_layout) {
    return false;
  }
  gamma_pool =
      MakePool(1, {{gpu::BindingType::kStorageTexture, 1}, {gpu::BindingType::kStorageBuffer, 1}});
  if (!gamma_pool) {
    return false;
  }
  gamma_set = gpu_device->AllocateSet(gamma_pool, gamma_set_layout);
  if (!gamma_set) {
    return false;
  }
  // `shown` lives as long as the set, so the set is written once.
  Write({TextureWrite(gamma_set, 0, shown.view, gpu::BindingType::kStorageTexture),
         BufferWrite(gamma_set, 1, gamma_table)});
  gpu::Shader* module = MakeShader(gpu::kStageCompute, k_gamma_comp, sizeof(k_gamma_comp));
  if (!module) {
    return false;
  }
  gamma_pipeline = MakeCompute(module, gamma_layout);
  gpu_device->Destroy(module);
  if (!gamma_pipeline) {
    return false;
  }
  SBX_LOG_INFO("renderer: --xbox_gamma={}: the Xbox 360's gamma table for that display is "
               "applied to the frame",
               SBX_GET(xbox_gamma));
  return true;
}

void Passes::State::ApplyGamma(gpu::CommandList* commands) {
  if (!gamma_ready) {  // the first frame: the table into its buffer
    uint32_t table[256];
    std::copy(gamma_values, gamma_values + 256, table);
    commands->UpdateBuffer(gamma_table, 0, sizeof(table), table);
    commands->Barrier(gpu::kSyncTransfer, gpu::kSyncComputeShader, {}, gpu::kAccessTransferWrite,
                      gpu::kAccessShaderRead);
    gamma_ready = true;
  }
  Transition(commands, shown.image, gpu::kAspectColor, shown_layout, gpu::Layout::kGeneral);
  commands->BindPipeline(gamma_pipeline);
  commands->BindSets(gpu::BindPoint::kCompute, gamma_layout, 0, {&gamma_set, 1});
  int32_t extent[2] = {int32_t(shown_extent.width), int32_t(shown_extent.height)};
  commands->PushConstants(gamma_layout, gpu::kStageCompute, 0, sizeof(extent), extent);
  commands->Dispatch((shown_extent.width + 7) / 8, (shown_extent.height + 7) / 8, 1);
}

// CMAA2 (generated_cmaa2.h, shaders/compile_cmaa2.py), made on first use at the
// main view's size. Runs on tonemapped input: blending raw HDR values leaves
// the blends invisible (an edge against a bright pixel stays bright).
bool Passes::State::CreateCmaa2Resources(AaView& v, const Target& main, gpu::Extent2D extent) {
  Cmaa2& c = v.cmaa;
  c.extent = extent;
  const uint32_t w = extent.width, h = extent.height;
  constexpr uint32_t kTransfer = gpu::kTextureCopySource | gpu::kTextureCopyDest;
  if (!CreateAaShared(v, main) ||
      !CreateImage(c.input, gpu::TextureType::k2D, gpu::ViewType::k2D, main.format, {w, h, 1}, 1,
                   gpu::kTextureSampled | gpu::kTextureColorTarget | kTransfer, gpu::kAspectColor,
                   0, gpu::SampleCount::k1) ||
      !CreateImage(c.output, gpu::TextureType::k2D, gpu::ViewType::k2D, main.format, {w, h, 1}, 1,
                   gpu::kTextureSampled | gpu::kTextureStorage | kTransfer, gpu::kAspectColor, 0,
                   gpu::SampleCount::k1) ||
      // Two pixels' 4-bit edges a texel (CMAA_PACK_SINGLE_SAMPLE_EDGE_TO_HALF_WIDTH).
      !CreateImage(c.edges, gpu::TextureType::k2D, gpu::ViewType::k2D, gpu::Format::kR32Uint,
                   {(w + 1) / 2, h, 1}, 1, gpu::kTextureStorage, gpu::kAspectColor, 0,
                   gpu::SampleCount::k1) ||
      !CreateImage(c.heads, gpu::TextureType::k2D, gpu::ViewType::k2D, gpu::Format::kR32Uint,
                   {(w + 1) / 2, (h + 1) / 2, 1}, 1, gpu::kTextureStorage, gpu::kAspectColor, 0,
                   gpu::SampleCount::k1)) {
    return false;
  }
  // As Intel's sample sizes them (vaCMAA2.cpp).
  const uint64_t pixels = uint64_t(w) * h;
  const uint64_t sizes[5] = {std::max<uint64_t>(pixels / 4, 1) * 4,  // shape candidates (uint)
                             std::max<uint64_t>((pixels + 3) / 6, 1) * 4,  // blend locations (uint)
                             std::max<uint64_t>(pixels / 2, 1) * 8,        // blend items (uint2)
                             16 * 4,                                       // control
                             4 * 4};                                       // indirect arguments
  for (uint32_t i = 0; i < 5; i++) {
    c.buffers[i] = MakeBuffer(
        sizes[i], gpu::kBufferStorage | gpu::kBufferCopyDest | (i == 4 ? gpu::kBufferIndirect : 0));
    if (!c.buffers[i]) {
      return false;
    }
  }

  // Set 0 (compile_cmaa2.py's bindings): 0 input, 1 output, 2 edges,
  // 3-5 the lists, 6 heads, 7 control, 8 indirect arguments.
  gpu::BindingDesc bindings[9];
  for (uint32_t i = 0; i < 9; i++) {
    gpu::BindingType type = gpu::BindingType::kStorageBuffer;
    if (i == 0) {
      type = gpu::BindingType::kSampledTexture;
    } else if (i == 1 || i == 2 || i == 6) {
      type = gpu::BindingType::kStorageTexture;
    }
    bindings[i] = {i, type, 1, gpu::kStageCompute};
  }
  c.set_layout = gpu_device->CreateBindingLayout(bindings);
  if (!c.set_layout) {
    return false;
  }
  c.layout = MakePipelineLayout({c.set_layout});
  if (!c.layout) {
    return false;
  }
  c.pool = MakePool(2, {{gpu::BindingType::kSampledTexture, 1},
                        {gpu::BindingType::kStorageTexture, 3},
                        {gpu::BindingType::kStorageBuffer, 5},
                        {gpu::BindingType::kCombinedTextureSampler, 1}});
  if (!c.pool) {
    return false;
  }
  c.set = gpu_device->AllocateSet(c.pool, c.set_layout);
  c.copy_set = gpu_device->AllocateSet(c.pool, resolve_set_layout);
  if (!c.set || !c.copy_set) {
    return false;
  }
  // The images and buffers live as long as the sets: written once.
  std::vector<gpu::BindingWrite> writes = {
      TextureWrite(c.set, 0, c.input.view),
      TextureWrite(c.set, 1, c.output.view, gpu::BindingType::kStorageTexture),
      TextureWrite(c.set, 2, c.edges.view, gpu::BindingType::kStorageTexture),
      TextureWrite(c.set, 6, c.heads.view, gpu::BindingType::kStorageTexture)};
  const uint32_t buffer_bindings[5] = {3, 4, 5, 7, 8};
  for (uint32_t i = 0; i < 5; i++) {
    writes.push_back(BufferWrite(c.set, buffer_bindings[i], c.buffers[i]));
  }
  writes.push_back(TextureWrite(c.copy_set, 0, c.output.view,
                                gpu::BindingType::kCombinedTextureSampler, resolve_sampler));
  gpu_device->WriteBindings(writes);

  struct Kernel {
    const uint32_t* code;
    size_t size;
  };
  const Kernel kernels[4] = {{k_cmaa2_edges, sizeof(k_cmaa2_edges)},
                             {k_cmaa2_dispatch_args, sizeof(k_cmaa2_dispatch_args)},
                             {k_cmaa2_process_candidates, sizeof(k_cmaa2_process_candidates)},
                             {k_cmaa2_deferred_apply, sizeof(k_cmaa2_deferred_apply)}};
  for (uint32_t i = 0; i < 4; i++) {
    c.modules[i] = MakeShader(gpu::kStageCompute, kernels[i].code, kernels[i].size);
    if (!c.modules[i]) {
      return false;
    }
  }
  return UseCmaa2Threshold(c);
}

bool Passes::State::UseCmaa2Threshold(Cmaa2& c) {
  const uint32_t bits = std::bit_cast<uint32_t>(cmaa2_threshold);
  if (c.has_threshold && c.threshold_bits == bits) {
    return true;
  }
  auto [it, added] = c.by_threshold.try_emplace(bits);
  if (added) {
    // Specialization constant 0: the edge threshold (compile_cmaa2.py).
    const gpu::Specialization threshold{0, bits};
    for (uint32_t i = 0; i < 4; i++) {
      it->second[i] = MakeCompute(c.modules[i], c.layout, {&threshold, 1});
    }
  }
  for (gpu::Pipeline* pipeline : it->second) {
    if (!pipeline) {
      return false;
    }
  }
  c.pipelines = it->second;
  c.threshold_bits = bits;
  c.has_threshold = true;
  return true;
}

void Passes::State::ApplyCmaa2(gpu::CommandList* commands, AaView& v, Target& main,
                               gpu::Extent2D extent, float exposure) {
  Cmaa2& c = v.cmaa;
  if (!c.tried) {
    c.tried = true;
    c.ready = CreateCmaa2Resources(v, main, extent);
    if (c.ready) {
      SBX_LOG_INFO_IF(native_renderer_log_details,
                      "renderer: cmaa2: the {} ({}x{}, {} samples) is anti-aliased before "
                      "it's resolved, edge threshold {}, exposure {}",
                      v.name, extent.width, extent.height, int(main.samples), cmaa2_threshold,
                      exposure);
    } else {
      SBX_LOG_ERROR("renderer: cmaa2: couldn't create the {}'s resources; off there",
                    v.name);
    }
  }
  if (!c.ready || extent.width != c.extent.width || extent.height != c.extent.height ||
      !UseCmaa2Threshold(c)) {
    return;
  }
  const uint32_t w = extent.width, h = extent.height;
  EndRendering(commands);

  DrawAaInput(commands, v, main, c.input, c.input_layout, extent, exposure);
  aa_before = &c.input;
  Transition(commands, c.input.image, gpu::kAspectColor, c.input_layout, gpu::Layout::kCopySource);
  Transition(commands, c.output.image, gpu::kAspectColor, c.output_layout, gpu::Layout::kCopyDest);
  gpu::TextureCopy copy;
  copy.src = copy.dst = {gpu::kAspectColor, 0, 0, 1};
  copy.extent = {w, h, 1};
  commands->CopyTexture(c.input.image, gpu::Layout::kCopySource, c.output.image,
                        gpu::Layout::kCopyDest, {&copy, 1});
  if (!c.control_cleared) {  // the kernels clear its counters after that
    commands->FillBuffer(c.buffers[3], 0, UINT64_MAX, 0);
    c.control_cleared = true;
  }
  Transition(commands, c.input.image, gpu::kAspectColor, c.input_layout, gpu::Layout::kShaderRead);
  Transition(commands, c.output.image, gpu::kAspectColor, c.output_layout, gpu::Layout::kGeneral);
  Transition(commands, c.edges.image, gpu::kAspectColor, c.edges_layout, gpu::Layout::kGeneral);
  Transition(commands, c.heads.image, gpu::kAspectColor, c.heads_layout, gpu::Layout::kGeneral);
  // Between kernels: their writes (buffers and images) visible to the next
  // one's reads, and to the indirect dispatches' arguments.
  auto barrier = [&] {
    commands->Barrier(gpu::kSyncComputeShader | gpu::kSyncTransfer,
                      gpu::kSyncComputeShader | gpu::kSyncDrawIndirect, {},
                      gpu::kAccessShaderWrite | gpu::kAccessTransferWrite,
                      gpu::kAccessShaderRead | gpu::kAccessShaderWrite | gpu::kAccessIndirectRead);
  };
  commands->BindSets(gpu::BindPoint::kCompute, c.layout, 0, {&c.set, 1});
  // Edges: 16x16 threads of 2x2 pixels a group, the outer ring overlapping
  // the next group's (CMAA2_CS_OUTPUT_KERNEL_SIZE 14).
  constexpr uint32_t kEdgesPixelsPerGroup = (16 - 2) * 2;
  commands->BindPipeline(c.pipelines[0]);
  commands->Dispatch((w + kEdgesPixelsPerGroup - 1) / kEdgesPixelsPerGroup,
                     (h + kEdgesPixelsPerGroup - 1) / kEdgesPixelsPerGroup, 1);
  barrier();
  commands->BindPipeline(c.pipelines[1]);
  commands->Dispatch(2, 1, 1);  // the candidates' dispatch
  barrier();
  commands->BindPipeline(c.pipelines[2]);
  commands->DispatchIndirect(c.buffers[4], 0);
  barrier();
  commands->BindPipeline(c.pipelines[1]);
  commands->Dispatch(1, 2, 1);  // the apply's dispatch (and counters cleared)
  barrier();
  commands->BindPipeline(c.pipelines[3]);
  commands->DispatchIndirect(c.buffers[4], 0);

  // Transition's barriers wait for all commands.
  Transition(commands, c.output.image, gpu::kAspectColor, c.output_layout,
             gpu::Layout::kShaderRead);
  DrawIntoMainView(commands, main, extent, v.shared.out_pipeline, c.copy_set, &exposure,
                   sizeof(exposure));
}

bool Passes::State::CreateFxaaResources(AaView& v, const Target& main, gpu::Extent2D extent) {
  Fxaa& f = v.fxaa;
  f.extent = extent;
  if (!CreateAaShared(v, main) || !CreateImage(f.input, gpu::TextureType::k2D, gpu::ViewType::k2D,
                                               main.format, {extent.width, extent.height, 1}, 1,
                                               gpu::kTextureSampled | gpu::kTextureColorTarget,
                                               gpu::kAspectColor, 0, gpu::SampleCount::k1)) {
    return false;
  }
  gpu::SamplerDesc sampler_info;
  sampler_info.mag = sampler_info.min = gpu::Filter::kLinear;
  sampler_info.address_u = sampler_info.address_v = sampler_info.address_w =
      gpu::AddressMode::kClampToEdge;
  f.sampler = gpu_device->CreateSampler(sampler_info);
  if (!f.sampler) {
    return false;
  }
  f.pool = MakePool(1, {{gpu::BindingType::kCombinedTextureSampler, 1}});
  if (!f.pool) {
    return false;
  }
  f.set = gpu_device->AllocateSet(f.pool, resolve_set_layout);
  if (!f.set) {
    return false;
  }
  Write(
      {TextureWrite(f.set, 0, f.input.view, gpu::BindingType::kCombinedTextureSampler, f.sampler)});
  f.pixel = MakeShader(gpu::kStagePixel, k_fxaa_frag, sizeof(k_fxaa_frag));
  if (!f.pixel) {
    return false;
  }
  // The resolve's layout: its 20 bytes of push constants hold FXAA's texel size.
  f.pipeline = MakeFullscreenPipeline(f.pixel, resolve_layout, main.format, main.samples);
  return f.pipeline != nullptr;
}

void Passes::State::ApplyFxaa(gpu::CommandList* commands, AaView& v, Target& main,
                              gpu::Extent2D extent, float exposure) {
  Fxaa& f = v.fxaa;
  if (!f.tried) {
    f.tried = true;
    f.ready = CreateFxaaResources(v, main, extent);
    if (f.ready) {
      SBX_LOG_INFO_IF(native_renderer_log_details,
                      "renderer: fxaa: the {} ({}x{}, {} samples) is anti-aliased before "
                      "it's resolved, exposure {}",
                      v.name, extent.width, extent.height, int(main.samples), exposure);
    } else {
      SBX_LOG_ERROR("renderer: fxaa: couldn't create the {}'s resources; off there",
                    v.name);
    }
  }
  if (!f.ready || extent.width != f.extent.width || extent.height != f.extent.height) {
    return;
  }
  EndRendering(commands);
  DrawAaInput(commands, v, main, f.input, f.input_layout, extent, exposure);
  if (!aa_before) {
    aa_before = &f.input;
  }
  struct {
    float texel[2];
    int32_t debug;
    float exposure;
  } constants{{1.0f / float(extent.width), 1.0f / float(extent.height)}, 0, exposure};
  DrawIntoMainView(commands, main, extent, f.pipeline, f.set, &constants, sizeof(constants));
}

void Passes::State::ApplyAntiAliasing(gpu::CommandList* commands, AaView& v, Target& main,
                                      gpu::Extent2D extent, float exposure) {
  timings::GpuScope timed(commands, timings::kAntiAliasing);  // F3
  aa_before = nullptr;
  if (cmaa2) {
    ApplyCmaa2(commands, v, main, extent, exposure);
  }
  if (fxaa) {
    ApplyFxaa(commands, v, main, extent, exposure);
  }
  if (!aa_debug) {
    return;
  }
  if (aa_before) {
    // Its layout: CMAA2's or FXAA's, whichever input it is.
    gpu::Layout* layout =
        aa_before == &v.cmaa.input ? &v.cmaa.input_layout : &v.fxaa.input_layout;
    MakeAaMask(commands, aa_before, layout, extent, extent, true, main, extent, exposure);
  } else if (main.samples != gpu::SampleCount::k1) {
    MakeAaMask(commands, nullptr, nullptr, {}, {}, false, main, extent, exposure);
  }
}

// The temporal anti-aliasing and upscaling (--anti_aliasing=dlaa, fsr or
// xess, or a --render_scale other than 100) on the race view at
// kXeGtaoRaceResolve and on the garage's view before its first tile is
// resolved, from its color, the depth and motion (built just before) and
// this frame's jitter. The view is drawn into render-size targets (any MSAA
// resolved first); the upscaler writes the full-size target, which the
// resolve and the rest of the frame then take (`upscaled`). Above 100% it
// runs at the render size and its output is scaled down into the full-size
// target.
Target* Passes::State::ApplyUpscaler(gpu::CommandList* commands, uint8_t* base,
                                     uint32_t color_object, Target& main, ViewKind view) {
  timings::GpuScope timed(commands, timings::kUpscaler);  // F3
  upscaled = true;
  if (!main.render_res) {
    return &main;  // the frame it was turned on in
  }
  Target* full = GetTarget(commands, base, color_object, false);
  if (!full || full == &main) {
    return &main;
  }
  if (!upscaler_tried) {
    upscaler_tried = true;
    upscaler = CreateUpscaler(upscaler_kind, gpu_device);
    if (upscaler) {
      SBX_LOG_INFO("renderer: upscaler: {} on the race and garage views", upscaler->name());
    } else {
      SBX_LOG_WARN("renderer: upscaler: {} isn't available (see the lines before); the views "
                   "drawn without anti-aliasing",
                   UpscalerName(upscaler_kind));
    }
  }
  const bool race = view == kRaceView;
  // The drawn parts.
  auto drawn = [&](const Target& t) { return race ? MainViewDrawn(t) : t.extent; };
  const gpu::Extent2D extent = drawn(main), output_extent = drawn(*full);
  EndRendering(commands);

  // One sample: the view itself, or its MSAA resolved into upscale_input.
  Image* input = &main.image;
  gpu::Layout* input_layout = &main.layout;
  if (main.samples != gpu::SampleCount::k1) {
    if (!MakeUpscaleImage(upscale_input, upscale_input_layout, upscale_input_extent,
                          upscale_input_format, main.extent, main.format)) {
      return full;
    }
    Transition(commands, main.image.image, gpu::kAspectColor, main.layout,
               gpu::Layout::kCopySource);
    Transition(commands, upscale_input.image, gpu::kAspectColor, upscale_input_layout,
               gpu::Layout::kCopyDest);
    gpu::TextureCopy region;
    region.src = region.dst = {gpu::kAspectColor, 0, 0, 1};
    region.extent = {extent.width, extent.height, 1};
    commands->ResolveTexture(main.image.image, gpu::Layout::kCopySource, upscale_input.image,
                             gpu::Layout::kCopyDest, region.src, region.dst, region.src_offset,
                             region.dst_offset, region.extent);
    input = &upscale_input;
    input_layout = &upscale_input_layout;
  }
  // `from` (its drawn part `size`) stretched into the full-size target.
  auto stretch = [&](Image& from, gpu::Layout& from_layout, gpu::Extent2D size) {
    Transition(commands, from.image, gpu::kAspectColor, from_layout, gpu::Layout::kCopySource);
    Transition(commands, full->image.image, gpu::kAspectColor, full->layout,
               gpu::Layout::kCopyDest);
    gpu::TextureBlit blit;
    blit.src_offsets[1] = {int32_t(size.width), int32_t(size.height), 1};
    blit.dst_offsets[1] = {int32_t(output_extent.width), int32_t(output_extent.height), 1};
    commands->BlitTexture(from.image, gpu::Layout::kCopySource, full->image.image,
                          gpu::Layout::kCopyDest, {&blit, 1}, gpu::Filter::kLinear);
  };
  auto finish = [&] {
    recorded.valid = false;
    if (aa_debug) {
      MakeAaMask(commands, input, input_layout,
                 input == &upscale_input ? upscale_input_extent : main.extent, extent, false,
                 *full, output_extent, race ? 0.125f : 1.0f);
    }
    return full;
  };

  const DepthMotion& g = depth_motions[view];
  const char* skip = !upscaler                                   ? nullptr
                     : !g.ready || g.built_frame != frame_serial ? "no depth and motion"
                     : g.extent.width != extent.width || g.extent.height != extent.height
                         ? "the depth and motion's size differs"
                         : nullptr;
  if (!upscaler || skip) {
    if (skip && !logged_upscale_skip) {
      logged_upscale_skip = true;
      SBX_LOG_WARN("renderer: upscaler: a {} frame skipped: {} (logged once)", kViewNames[view],
                   skip);
    }
    stretch(*input, *input_layout, extent);
    return finish();
  }
  // Up to 100%: into the full-size target. Above: into upscale_output at the
  // render size, then scaled down.
  const bool supersampled = upscale_ratio > 1.0f;
  UpscalerFrame::Resource output;
  if (supersampled) {
    if (!MakeUpscaleImage(upscale_output, upscale_output_layout, upscale_extent,
                          upscale_output_format, extent, main.format)) {
      stretch(*input, *input_layout, extent);
      return finish();
    }
    Transition(commands, upscale_output.image, gpu::kAspectColor, upscale_output_layout,
               gpu::Layout::kGeneral);
    output = {upscale_output.image, upscale_output.view, main.format, upscale_extent};
  } else {
    Transition(commands, full->image.image, gpu::kAspectColor, full->layout,
               gpu::Layout::kGeneral);
    output = {full->image.image, full->image.view, full->format, full->extent};
  }
  Transition(commands, input->image, gpu::kAspectColor, *input_layout,
             gpu::Layout::kShaderRead);
  UpscalerFrame f;
  f.color = {input->image, input->view, main.format, main.extent};
  f.depth = {g.upscale_depth.image, g.upscale_depth.view, gpu::Format::kR32Float, g.extent};
  f.motion = {g.velocity.image, g.velocity.view, gpu::Format::kR16G16B16A16Float, g.extent};
  f.output = output;
  f.render = extent;
  f.output_extent = supersampled ? extent : output_extent;
  f.quality = supersampled ? 0 : upscale_quality;
  f.jitter[0] = jittered ? jitter[0] : 0.0f;
  f.jitter[1] = jittered ? jitter[1] : 0.0f;
  // The motion is now minus last frame in UV; the upscalers take last frame
  // minus now in render pixels.
  f.motion_scale[0] = -float(extent.width);
  f.motion_scale[1] = -float(extent.height);
  f.reset = CameraCutFrame();
  // The game's depth is reversed (greater tests): near is 1.
  f.depth_inverted = true;
  // The camera (FSR): row-vector projection, depth = A + B / z.
  if (const ViewCamera camera = CameraOf(view); camera.projection) {
    const float* p = camera.projection;
    if (p[5] != 0.0f) {
      f.fov_y = 2.0f * std::atan(1.0f / std::fabs(p[5]));
    }
    if (p[11] != 0.0f) {
      const float a = p[10] / p[11], b = p[14] / p[11];
      const float at_one = a != 1.0f ? std::fabs(b / (1.0f - a)) : INFINITY;
      const float at_zero = a != 0.0f ? std::fabs(b / a) : INFINITY;
      f.camera_near = std::max(std::min(at_one, at_zero), 1e-4f);
      f.camera_far = std::max(at_one, at_zero);
    }
  }
  f.frame_ms = frame_ms;
  if (!upscaler->Evaluate(commands, f)) {
    stretch(*input, *input_layout, extent);  // (logged by the upscaler)
    return finish();
  }
  upscaled_frame = frame_serial;
  if (supersampled) {
    // A linear blit: a box filter at 200%.
    stretch(upscale_output, upscale_output_layout, extent);
  }
  return finish();
}

bool Passes::State::CreateAaDebugResources() {
  AaDebug& d = aa_debug_state;
  d.diff_set_layout =
      MakeBindingLayout({{0, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel},
                         {1, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel}});
  if (!d.diff_set_layout) {
    return false;
  }
  d.diff_layout = MakePipelineLayout({d.diff_set_layout}, {gpu::kStagePixel, 0, 20});
  // aa_debug_show.frag's constants: 20 bytes (D3D12 refuses a pipeline whose
  // shader reads past its layout's root constants).
  d.show_layout = MakePipelineLayout({resolve_set_layout}, {gpu::kStagePixel, 0, 20});
  d.diff_pixel = MakeShader(gpu::kStagePixel, k_aa_debug_frag, sizeof(k_aa_debug_frag));
  d.ms_pixel = MakeShader(gpu::kStagePixel, k_aa_debug_ms_frag, sizeof(k_aa_debug_ms_frag));
  d.show_pixel =
      MakeShader(gpu::kStagePixel, k_aa_debug_show_frag, sizeof(k_aa_debug_show_frag));
  gpu::SamplerDesc linear;
  linear.mag = linear.min = gpu::Filter::kLinear;
  linear.address_u = linear.address_v = linear.address_w = gpu::AddressMode::kClampToEdge;
  d.linear = gpu_device->CreateSampler(linear);
  if (!d.diff_layout || !d.show_layout || !d.diff_pixel || !d.ms_pixel || !d.show_pixel ||
      !d.linear) {
    return false;
  }
  d.diff = MakeFullscreenPipeline(d.diff_pixel, d.diff_layout, gpu::Format::kR16Float,
                                  gpu::SampleCount::k1);
  d.ms = MakeFullscreenPipeline(d.ms_pixel, d.diff_layout, gpu::Format::kR16Float,
                                gpu::SampleCount::k1);
  if (!d.diff || !d.ms) {
    return false;
  }
  d.pools.resize(frames_in_flight);
  d.pool_frames.assign(frames_in_flight, ~0ull);
  for (gpu::BindingPool*& pool : d.pools) {
    pool = MakePool(8, {{gpu::BindingType::kCombinedTextureSampler, 16}});
    if (!pool) {
      return false;
    }
  }
  return true;
}

void Passes::State::MakeAaMask(gpu::CommandList* commands, Image* before,
                               gpu::Layout* before_layout, gpu::Extent2D before_size,
                               gpu::Extent2D before_extent, bool before_toned, Target& target,
                               gpu::Extent2D extent, float exposure) {
  AaDebug& d = aa_debug_state;
  if (!d.tried) {
    d.tried = true;
    d.ready = CreateAaDebugResources();
    if (!d.ready) {
      SBX_LOG_ERROR("renderer: aa_debug: couldn't make its resources; off");
    }
  }
  // Before against after reads `target` as one sample.
  if (!d.ready || !extent.width || !extent.height ||
      (before && target.samples != gpu::SampleCount::k1)) {
    return;
  }
  EndRendering(commands);
  if (!d.mask.image || d.extent.width != extent.width || d.extent.height != extent.height) {
    if (d.mask.image) {
      gpu_device->WaitIdle();
      FreeImage(d.mask);
    }
    d.extent = extent;
    d.layout = gpu::Layout::kUndefined;
    if (!CreateImage(d.mask, gpu::TextureType::k2D, gpu::ViewType::k2D, gpu::Format::kR16Float,
                     {extent.width, extent.height, 1}, 1,
                     gpu::kTextureSampled | gpu::kTextureColorTarget, gpu::kAspectColor)) {
      d.mask = {};
      d.extent = {};
      return;
    }
  }
  gpu::BindingPool* pool = d.pools[frame];
  if (d.pool_frames[frame] != frame_serial) {
    gpu_device->ResetPool(pool);
    d.pool_frames[frame] = frame_serial;
  }
  const bool ms = !before;
  gpu::BindingSet* set = gpu_device->AllocateSet(pool, d.diff_set_layout);
  if (!set) {
    return;
  }
  Transition(commands, target.image.image, gpu::kAspectColor, target.layout,
             gpu::Layout::kShaderRead);
  struct {
    float before_scale[2];
    float exposure;
    int32_t before_toned;
    float pad;
  } constants{{0.0f, 0.0f}, exposure, before_toned ? 1 : 0, 0.0f};
  if (ms) {
    // The MS variant reads binding 0 only; binding 1 gets the same view.
    Write({CombinedWrite(set, 0, target.image.view, resolve_sampler),
           CombinedWrite(set, 1, target.image.view, resolve_sampler)});
  } else {
    Transition(commands, before->image, gpu::kAspectColor, *before_layout,
               gpu::Layout::kShaderRead);
    constants.before_scale[0] =
        float(before_extent.width) / (float(extent.width) * float(before_size.width));
    constants.before_scale[1] =
        float(before_extent.height) / (float(extent.height) * float(before_size.height));
    Write({CombinedWrite(set, 0, before->view, d.linear),
           CombinedWrite(set, 1, target.image.view, resolve_sampler)});
  }
  Transition(commands, d.mask.image, gpu::kAspectColor, d.layout, gpu::Layout::kColorTarget);
  gpu::Rect2D area{{0, 0}, extent};
  gpu::RenderingDesc info;
  info.area = area;
  info.color_count = 1;
  info.colors[0].view = d.mask.view;
  info.colors[0].load = gpu::LoadOp::kDontCare;
  commands->BeginRendering(info);
  commands->SetViewport({0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f});
  commands->SetScissor(area);
  commands->BindPipeline(ms ? d.ms : d.diff);
  commands->BindSets(gpu::BindPoint::kGraphics, d.diff_layout, 0, {&set, 1});
  commands->PushConstants(d.diff_layout, gpu::kStagePixel, 0, sizeof(constants), &constants);
  commands->Draw(3, 1, 0, 0);
  commands->EndRendering();
  recorded.valid = false;
  Transition(commands, d.mask.image, gpu::kAspectColor, d.layout, gpu::Layout::kShaderRead);
  d.mask_frame = frame_serial;
}

void Passes::State::ShowAaDebug(gpu::CommandList* commands, Target& target,
                                gpu::Extent2D extent) {
  AaDebug& d = aa_debug_state;
  if (!aa_debug || !d.ready || d.mask_frame != frame_serial || d.shown_frame == frame_serial ||
      !extent.width || !extent.height) {
    return;
  }
  gpu::Pipeline*& pipeline = d.show[{target.format, target.samples}];
  if (!pipeline) {
    gpu::BlendState blend;
    blend.enable = true;
    blend.src_color = gpu::BlendFactor::kSrcAlpha;
    blend.dst_color = gpu::BlendFactor::kOneMinusSrcAlpha;
    blend.src_alpha = gpu::BlendFactor::kZero;
    blend.dst_alpha = gpu::BlendFactor::kOne;
    pipeline = MakeFullscreenPipeline(d.show_pixel, d.show_layout, target.format,
                                      target.samples, 1, nullptr, &blend);
    if (!pipeline) {
      return;
    }
  }
  gpu::BindingSet* set = gpu_device->AllocateSet(d.pools[frame], resolve_set_layout);
  if (!set) {
    return;
  }
  d.shown_frame = frame_serial;
  Write({CombinedWrite(set, 0, d.mask.view, d.linear)});
  struct {
    float texel[2];
    float gain;
    float pad[2];
  } constants{{1.0f / float(extent.width), 1.0f / float(extent.height)}, 6.0f, {}};
  DrawIntoMainView(commands, target, extent, pipeline, set, &constants, sizeof(constants),
                   d.show_layout);
}

// A render-size image for the upscaler (made again when its size or format
// changes); false (logged) if it can't be made.
bool Passes::State::MakeUpscaleImage(Image& image, gpu::Layout& layout, gpu::Extent2D& made,
                                     gpu::Format& made_format, gpu::Extent2D extent,
                                     gpu::Format format) {
  if (image.image && made.width == extent.width && made.height == extent.height &&
      made_format == format) {
    return true;
  }
  if (image.image) {
    gpu_device->WaitIdle();
    FreeImage(image);
  }
  made = extent;
  made_format = format;
  layout = gpu::Layout::kUndefined;
  if (!CreateImage(image, gpu::TextureType::k2D, gpu::ViewType::k2D, format,
                   {extent.width, extent.height, 1}, 1,
                   gpu::kTextureStorage | gpu::kTextureSampled | gpu::kTextureCopySource |
                       gpu::kTextureCopyDest,
                   gpu::kAspectColor)) {
    SBX_LOG_ERROR("renderer: upscaler: couldn't make a {}x{} image", extent.width,
                  extent.height);
    image = {};
    return false;
  }
  return true;
}

// The upscaler changed between DLSS, FSR and XeSS: the next view upscaled
// makes the new one.
void Passes::State::SetUpscalerKind(UpscalerKind kind) {
  if (kind == upscaler_kind) {
    return;
  }
  upscaler_kind = kind;
  if (upscaler) {
    gpu_device->WaitIdle();
    upscaler.reset();
  }
  upscaler_tried = false;
  logged_upscale_skip = false;
}

bool Passes::State::CreateFinalPasses(FinalPasses& f, const Target& main, gpu::Extent2D extent) {
  f.extent = extent;
  constexpr uint32_t kUsage =
      gpu::kTextureSampled | gpu::kTextureColorTarget | gpu::kTextureCopyDest;
  if (!CreateImage(f.input, gpu::TextureType::k2D, gpu::ViewType::k2D, main.format,
                   {extent.width, extent.height, 1}, 1, kUsage, gpu::kAspectColor, 0,
                   gpu::SampleCount::k1) ||
      !CreateImage(f.toned, gpu::TextureType::k2D, gpu::ViewType::k2D, main.format,
                   {extent.width, extent.height, 1}, 1, kUsage, gpu::kAspectColor, 0,
                   gpu::SampleCount::k1)) {
    return false;
  }
  f.exposure = MakeBuffer(16, gpu::kBufferStorage | gpu::kBufferCopyDest);
  if (!f.exposure) {
    return false;
  }
  f.tone_set_layout = MakeBindingLayout(
      {{0, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel},
       {1, gpu::BindingType::kStorageBuffer, 1, gpu::kStagePixel, true}});
  f.exposure_set_layout = MakeBindingLayout(
      {{0, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStageCompute},
       {1, gpu::BindingType::kStorageBuffer, 1, gpu::kStageCompute}});
  if (!f.tone_set_layout || !f.exposure_set_layout) {
    return false;
  }
  f.tone_layout = MakePipelineLayout({f.tone_set_layout}, {gpu::kStagePixel, 0, 16});
  f.exposure_layout = MakePipelineLayout({f.exposure_set_layout}, {gpu::kStageCompute, 0, 48});
  f.pool = MakePool(4, {{gpu::BindingType::kCombinedTextureSampler, 4},
                        {gpu::BindingType::kStorageBuffer, 2}});
  if (!f.tone_layout || !f.exposure_layout || !f.pool) {
    return false;
  }
  f.cas_input_set = gpu_device->AllocateSet(f.pool, resolve_set_layout);
  f.cas_toned_set = gpu_device->AllocateSet(f.pool, resolve_set_layout);
  f.tone_set = gpu_device->AllocateSet(f.pool, f.tone_set_layout);
  f.exposure_set = gpu_device->AllocateSet(f.pool, f.exposure_set_layout);
  if (!f.cas_input_set || !f.cas_toned_set || !f.tone_set || !f.exposure_set) {
    return false;
  }
  Write({CombinedWrite(f.cas_input_set, 0, f.input.view, resolve_sampler),
         CombinedWrite(f.cas_toned_set, 0, f.toned.view, resolve_sampler),
         CombinedWrite(f.tone_set, 0, f.input.view, resolve_sampler),
         BufferWrite(f.tone_set, 1, f.exposure),
         CombinedWrite(f.exposure_set, 0, f.input.view, resolve_sampler),
         BufferWrite(f.exposure_set, 1, f.exposure)});
  gpu::Shader* cas_pixel = MakeShader(gpu::kStagePixel, k_cas_frag, sizeof(k_cas_frag));
  gpu::Shader* tone_pixel =
      MakeShader(gpu::kStagePixel, k_tone_mapping_frag, sizeof(k_tone_mapping_frag));
  gpu::Shader* exposure = MakeShader(gpu::kStageCompute, k_exposure_comp, sizeof(k_exposure_comp));
  if (!cas_pixel || !tone_pixel || !exposure) {
    return false;
  }
  // The resolve's layout: its push constants hold CAS's origin, peak and scales.
  f.cas_pipeline = MakeFullscreenPipeline(cas_pixel, resolve_layout, main.format, main.samples);
  f.tone_into_view = MakeFullscreenPipeline(tone_pixel, f.tone_layout, main.format, main.samples);
  f.tone_into_toned =
      MakeFullscreenPipeline(tone_pixel, f.tone_layout, main.format, gpu::SampleCount::k1);
  f.exposure_pipeline = MakeCompute(exposure, f.exposure_layout);
  gpu_device->Destroy(exposure);
  return f.cas_pipeline && f.tone_into_view && f.tone_into_toned && f.exposure_pipeline;
}

void Passes::State::ApplyFinalPasses(gpu::CommandList* commands, FinalPasses& f, Target& main,
                                     gpu::Extent2D extent, float input_scale) {
  timings::GpuScope timed(commands, timings::kPost);  // F3
  const bool cas = SBX_GET(cas);
  const bool tone = tone_mapping;
  if (!cas && !tone) {
    return;
  }
  if (!f.tried) {
    f.tried = true;
    f.ready = CreateFinalPasses(f, main, extent);
    if (f.ready) {
      SBX_LOG_INFO_IF(native_renderer_log_details,
                      "renderer: tone mapping and CAS on the {} ({}x{}, {} samples)",
                      &f == &final_passes ? "race view" : "menu view", extent.width,
                      extent.height, int(main.samples));
    } else {
      SBX_LOG_ERROR("renderer: couldn't create the tone mapping and CAS passes; off");
    }
  }
  if (!f.ready || extent.width != f.extent.width || extent.height != f.extent.height) {
    return;
  }
  EndRendering(commands);
  // The view into `input`.
  Transition(commands, main.image.image, gpu::kAspectColor, main.layout, gpu::Layout::kCopySource);
  Transition(commands, f.input.image, gpu::kAspectColor, f.input_layout, gpu::Layout::kCopyDest);
  gpu::TextureCopy copy;
  copy.src = {gpu::kAspectColor, 0, 0, 1};
  copy.dst = {gpu::kAspectColor, 0, 0, 1};
  copy.extent = {extent.width, extent.height, 1};
  if (main.samples == gpu::SampleCount::k1) {
    commands->CopyTexture(main.image.image, gpu::Layout::kCopySource, f.input.image,
                          gpu::Layout::kCopyDest, {&copy, 1});
  } else {
    commands->ResolveTexture(main.image.image, gpu::Layout::kCopySource, f.input.image,
                             gpu::Layout::kCopyDest, copy.src, copy.dst, copy.src_offset,
                             copy.dst_offset, copy.extent);
  }
  Transition(commands, f.input.image, gpu::kAspectColor, f.input_layout, gpu::Layout::kShaderRead);
  const gpu::Rect2D area{{0, 0}, extent};
  const gpu::Viewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
  if (tone) {
    if (!f.exposure_cleared) {
      const float initial[4] = {1.0f, 0.0f, 0.0f, 0.0f};  // exposure 1, no frames yet
      commands->UpdateBuffer(f.exposure, 0, sizeof(initial), initial);
      commands->Barrier(gpu::kSyncTransfer, gpu::kSyncComputeShader | gpu::kSyncPixelShader, {},
                        gpu::kAccessTransferWrite, gpu::kAccessShaderRead | gpu::kAccessShaderWrite);
      f.exposure_cleared = true;
    }
    const bool use_auto = SBX_GET(auto_exposure);
    if (use_auto) {
      const auto now = std::chrono::steady_clock::now();
      float dt = f.last_exposure.time_since_epoch().count() == 0
                     ? 0.0f
                     : std::chrono::duration<float>(now - f.last_exposure).count();
      f.last_exposure = now;
      const float speed = float(SBX_GET(auto_exposure_speed));
      struct {
        int32_t extent[2];
        float low, high, key_log2, range, up_rate, down_rate, dt;
        int32_t snap;
        float scale, pad;
      } constants{{int32_t(extent.width), int32_t(extent.height)},
                  std::clamp(float(SBX_GET(auto_exposure_low)), 0.0f, 1.0f),
                  std::clamp(float(SBX_GET(auto_exposure_high)), 0.0f, 1.0f),
                  std::log2(std::max(float(SBX_GET(auto_exposure_key)), 1e-4f)),
                  std::max(float(SBX_GET(auto_exposure_range)), 0.0f),
                  speed,
                  speed * 0.5f,
                  std::min(dt, 0.25f),
                  CameraCutFrame() || dt == 0.0f ? 1 : 0,
                  input_scale,
                  0.0f};
      static_assert(sizeof(constants) == 48);
      commands->BindPipeline(f.exposure_pipeline);
      commands->BindSets(gpu::BindPoint::kCompute, f.exposure_layout, 0, {&f.exposure_set, 1});
      commands->PushConstants(f.exposure_layout, gpu::kStageCompute, 0, sizeof(constants),
                              &constants);
      commands->Dispatch(1, 1, 1);
      commands->Barrier(gpu::kSyncComputeShader, gpu::kSyncPixelShader, {},
                        gpu::kAccessShaderWrite, gpu::kAccessShaderRead);
    } else {
      f.last_exposure = {};
    }
    // Into `toned` (the game's values) when CAS follows, else straight back
    // into the view (its stored values).
    struct {
      float exposure;
      int32_t use_auto;
      float input_scale, output_scale;
    } constants{std::exp2(float(SBX_GET(tone_mapping_exposure))), use_auto ? 1 : 0, input_scale,
                cas ? 1.0f : 1.0f / input_scale};
    gpu::RenderingDesc info;
    info.area = area;
    info.color_count = 1;
    if (cas) {
      Transition(commands, f.toned.image, gpu::kAspectColor, f.toned_layout,
                 gpu::Layout::kColorTarget);
      info.colors[0].view = f.toned.view;
      info.colors[0].load = gpu::LoadOp::kDontCare;
    } else {
      Transition(commands, main.image.image, gpu::kAspectColor, main.layout,
                 gpu::Layout::kColorTarget);
      info.colors[0].view = main.image.view;
      info.colors[0].load = gpu::LoadOp::kLoad;
    }
    commands->BeginRendering(info);
    commands->SetViewport(viewport);
    commands->SetScissor(area);
    commands->BindPipeline(cas ? f.tone_into_toned : f.tone_into_view);
    commands->BindSets(gpu::BindPoint::kGraphics, f.tone_layout, 0, {&f.tone_set, 1});
    commands->PushConstants(f.tone_layout, gpu::kStagePixel, 0, sizeof(constants), &constants);
    commands->Draw(3, 1, 0, 0);
    commands->EndRendering();
    recorded.valid = false;
    if (cas) {
      Transition(commands, f.toned.image, gpu::kAspectColor, f.toned_layout,
                 gpu::Layout::kShaderRead);
    }
  }
  if (cas) {
    // CasSetup's const1.x.
    const float sharpness = std::clamp(float(SBX_GET(cas_sharpness)), 0.0f, 1.0f);
    struct {
      int32_t origin[2];
      float peak;
      float input_scale, output_scale;
    } constants{{0, 0}, -1.0f / (8.0f + (5.0f - 8.0f) * sharpness), tone ? 1.0f : input_scale,
                1.0f / input_scale};
    DrawIntoMainView(commands, main, extent, f.cas_pipeline,
                     tone ? f.cas_toned_set : f.cas_input_set, &constants, sizeof(constants));
  }
  if (hdr.on && tone) {
    ApplyHdrScene(commands, f, main, extent, input_scale);
  }
}

void Passes::State::FreeFinalPasses(FinalPasses& f) {
  for (Image* image : {&f.input, &f.toned, &f.scene, &f.sdr}) {
    FreeImage(*image);
  }
  FreeBuffer(f.exposure);
  for (gpu::Pipeline** pipeline : {&f.cas_pipeline, &f.tone_into_view, &f.tone_into_toned,
                                   &f.exposure_pipeline, &f.hdr_tone}) {
    gpu::DestroyAndClear(gpu_device, *pipeline);
  }
  gpu::DestroyAndClear(gpu_device, f.pool);
  gpu::DestroyAndClear(gpu_device, f.hdr_pool);
  gpu::DestroyAndClear(gpu_device, f.tone_layout);
  gpu::DestroyAndClear(gpu_device, f.exposure_layout);
  gpu::DestroyAndClear(gpu_device, f.hdr_tone_layout);
  gpu::DestroyAndClear(gpu_device, f.tone_set_layout);
  gpu::DestroyAndClear(gpu_device, f.exposure_set_layout);
  if (hdr.scene == &f) {
    hdr.scene = nullptr;
  }
  f = FinalPasses{};
}

bool Passes::State::CreateHdrShared() {
  Hdr& h = hdr;
  gpu::SamplerDesc linear;
  linear.mag = linear.min = gpu::Filter::kLinear;
  linear.address_u = linear.address_v = linear.address_w = gpu::AddressMode::kClampToEdge;
  h.linear = gpu_device->CreateSampler(linear);
  h.gain_set_layout =
      MakeBindingLayout({{0, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel},
                         {1, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel},
                         {2, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel}});
  if (!h.linear || !h.gain_set_layout) {
    return false;
  }
  h.gain_layout_ = MakePipelineLayout({h.gain_set_layout}, {gpu::kStagePixel, 0, 16});
  gpu::Shader* gain = MakeShader(gpu::kStagePixel, k_hdr_gain_frag, sizeof(k_hdr_gain_frag));
  h.tone_pixel = MakeShader(gpu::kStagePixel, k_hdr_tone_frag, sizeof(k_hdr_tone_frag));
  if (!h.gain_layout_ || !gain || !h.tone_pixel) {
    return false;
  }
  h.gain_pipeline = MakeFullscreenPipeline(gain, h.gain_layout_,
                                           gpu::Format::kR16G16B16A16Float, gpu::SampleCount::k1);
  return h.gain_pipeline != nullptr;
}

bool Passes::State::CreateHdrScene(FinalPasses& f, gpu::Extent2D extent) {
  Hdr& h = hdr;
  if (!h.shared_tried) {
    h.shared_tried = true;
    h.shared_ready = CreateHdrShared();
  }
  if (!h.shared_ready) {
    return false;
  }
  constexpr uint32_t kUsage =
      gpu::kTextureSampled | gpu::kTextureColorTarget | gpu::kTextureCopyDest;
  if (!CreateImage(f.scene, gpu::TextureType::k2D, gpu::ViewType::k2D,
                   gpu::Format::kR16G16B16A16Float, {extent.width, extent.height, 1}, 1, kUsage,
                   gpu::kAspectColor, 0, gpu::SampleCount::k1) ||
      !CreateImage(f.sdr, gpu::TextureType::k2D, gpu::ViewType::k2D, f.sdr_format,
                   {extent.width, extent.height, 1}, 1, kUsage, gpu::kAspectColor, 0,
                   gpu::SampleCount::k1)) {
    return false;
  }
  f.hdr_tone_layout = MakePipelineLayout({f.tone_set_layout}, {gpu::kStagePixel, 0, 32});
  f.hdr_pool = MakePool(1, {{gpu::BindingType::kCombinedTextureSampler, 3}});
  if (!f.hdr_tone_layout || !f.hdr_pool) {
    return false;
  }
  f.gain_set = gpu_device->AllocateSet(f.hdr_pool, h.gain_set_layout);
  if (!f.gain_set) {
    return false;
  }
  Write({CombinedWrite(f.gain_set, 0, shown.view, resolve_sampler),
         CombinedWrite(f.gain_set, 1, f.sdr.view, h.linear),
         CombinedWrite(f.gain_set, 2, f.scene.view, h.linear)});
  f.hdr_tone = MakeFullscreenPipeline(h.tone_pixel, f.hdr_tone_layout,
                                      gpu::Format::kR16G16B16A16Float, gpu::SampleCount::k1);
  return f.hdr_tone != nullptr;
}

void Passes::State::ApplyHdrScene(gpu::CommandList* commands, FinalPasses& f, Target& main,
                                  gpu::Extent2D extent, float input_scale) {
  if (!f.hdr_tried) {
    f.hdr_tried = true;
    f.sdr_format = main.format;
    f.hdr_ready = CreateHdrScene(f, extent);
    if (!f.hdr_ready) {
      SBX_LOG_ERROR("renderer: hdr: couldn't make the scene's resources; the 3D view at paper "
                    "white");
    }
  }
  if (!f.hdr_ready || main.format != f.sdr_format) {
    return;
  }
  EndRendering(commands);
  // The SDR result (after the tone mapping and CAS) into `sdr`.
  Transition(commands, main.image.image, gpu::kAspectColor, main.layout, gpu::Layout::kCopySource);
  Transition(commands, f.sdr.image, gpu::kAspectColor, f.sdr_layout, gpu::Layout::kCopyDest);
  gpu::TextureCopy copy;
  copy.src = copy.dst = {gpu::kAspectColor, 0, 0, 1};
  copy.extent = {extent.width, extent.height, 1};
  if (main.samples == gpu::SampleCount::k1) {
    commands->CopyTexture(main.image.image, gpu::Layout::kCopySource, f.sdr.image,
                          gpu::Layout::kCopyDest, {&copy, 1});
  } else {
    commands->ResolveTexture(main.image.image, gpu::Layout::kCopySource, f.sdr.image,
                             gpu::Layout::kCopyDest, copy.src, copy.dst, copy.src_offset,
                             copy.dst_offset, copy.extent);
  }
  Transition(commands, f.sdr.image, gpu::kAspectColor, f.sdr_layout, gpu::Layout::kShaderRead);
  f.sdr_scale = input_scale;
  // The scene (`f.input`, before the SDR tone mapping) into `scene`.
  Transition(commands, f.scene.image, gpu::kAspectColor, f.scene_layout,
             gpu::Layout::kColorTarget);
  const gpu::Rect2D area{{0, 0}, extent};
  gpu::RenderingDesc info;
  info.area = area;
  info.color_count = 1;
  info.colors[0].view = f.scene.view;
  info.colors[0].load = gpu::LoadOp::kDontCare;
  commands->BeginRendering(info);
  commands->SetViewport({0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f});
  commands->SetScissor(area);
  struct {
    float exposure;
    int32_t use_auto;
    float paper_white, peak;
    float input_scale, pad[3];
  } constants{std::exp2(float(SBX_GET(tone_mapping_exposure))),
              SBX_GET(auto_exposure) ? 1 : 0,
              HdrPaperWhite(),
              HdrPeakNits(hdr.display_peak),
              input_scale,
              {}};
  static_assert(sizeof(constants) == 32);
  commands->BindPipeline(f.hdr_tone);
  commands->BindSets(gpu::BindPoint::kGraphics, f.hdr_tone_layout, 0, {&f.tone_set, 1});
  commands->PushConstants(f.hdr_tone_layout, gpu::kStagePixel, 0, sizeof(constants), &constants);
  commands->Draw(3, 1, 0, 0);
  commands->EndRendering();
  recorded.valid = false;
  Transition(commands, f.scene.image, gpu::kAspectColor, f.scene_layout,
             gpu::Layout::kShaderRead);
  hdr.scene = &f;
  hdr.scene_frame = frame_serial;
}

bool Passes::State::CreateHdrOutput() {
  Hdr& h = hdr;
  if (!h.shared_tried) {
    h.shared_tried = true;
    h.shared_ready = CreateHdrShared();
  }
  if (!h.shared_ready) {
    return false;
  }
  constexpr uint32_t kUsage = gpu::kTextureSampled | gpu::kTextureColorTarget;
  if (!CreateImage(h.gain, gpu::TextureType::k2D, gpu::ViewType::k2D,
                   gpu::Format::kR16G16B16A16Float,
                   {shown_extent.width, shown_extent.height, 1}, 1, kUsage, gpu::kAspectColor, 0,
                   gpu::SampleCount::k1) ||
      !CreateImage(h.out, gpu::TextureType::k2D, gpu::ViewType::k2D,
                   gpu::Format::kR16G16B16A16Float,
                   {shown_extent.width, shown_extent.height, 1}, 1,
                   kUsage | gpu::kTextureCopySource, gpu::kAspectColor, 0,
                   gpu::SampleCount::k1)) {
    return false;
  }
  h.encode_set_layout =
      MakeBindingLayout({{0, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel},
                         {1, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel}});
  if (!h.encode_set_layout) {
    return false;
  }
  h.encode_layout = MakePipelineLayout({h.encode_set_layout}, {gpu::kStagePixel, 0, 16});
  h.out_pool = MakePool(1, {{gpu::BindingType::kCombinedTextureSampler, 2}});
  if (!h.encode_layout || !h.out_pool) {
    return false;
  }
  h.encode_set = gpu_device->AllocateSet(h.out_pool, h.encode_set_layout);
  gpu::Shader* encode =
      MakeShader(gpu::kStagePixel, k_hdr_encode_frag, sizeof(k_hdr_encode_frag));
  if (!h.encode_set || !encode) {
    return false;
  }
  Write({CombinedWrite(h.encode_set, 0, shown.view, resolve_sampler),
         CombinedWrite(h.encode_set, 1, h.gain.view, resolve_sampler)});
  h.encode = MakeFullscreenPipeline(encode, h.encode_layout, gpu::Format::kR16G16B16A16Float,
                                    gpu::SampleCount::k1);
  return h.encode != nullptr;
}

// `before_gamma`: the gain (only with this frame's HDR scene); after it, the
// frame into `out`.
void Passes::State::ApplyHdrOutput(gpu::CommandList* commands, gpu::Extent2D extent,
                                   bool before_gamma) {
  Hdr& h = hdr;
  if (!h.out_tried) {
    h.out_tried = true;
    h.out_ready = CreateHdrOutput();
    if (!h.out_ready) {
      SBX_LOG_ERROR("renderer: hdr: couldn't make its resources; the frame isn't converted");
    }
  }
  const FinalPasses* scene = h.scene && h.scene_frame == frame_serial ? h.scene : nullptr;
  if (!h.out_ready || (before_gamma && !scene)) {
    return;
  }
  EndRendering(commands);
  Transition(commands, shown.image, gpu::kAspectColor, shown_layout, gpu::Layout::kShaderRead);
  Image& target = before_gamma ? h.gain : h.out;
  gpu::Layout& target_layout = before_gamma ? h.gain_layout : h.out_layout;
  Transition(commands, target.image, gpu::kAspectColor, target_layout,
             gpu::Layout::kColorTarget);
  const gpu::Rect2D area{{0, 0}, shown_extent};
  gpu::RenderingDesc info;
  info.area = area;
  info.color_count = 1;
  info.colors[0].view = target.view;
  info.colors[0].load = gpu::LoadOp::kClear;  // black outside the drawn part
  commands->BeginRendering(info);
  commands->SetViewport({0.0f, 0.0f, float(shown_extent.width), float(shown_extent.height),
                         0.0f, 1.0f});
  commands->SetScissor({{0, 0}, extent});
  const float paper_white = HdrPaperWhite();
  if (before_gamma) {
    struct {
      float texel[2];
      float paper_white, sdr_scale;
    } constants{{1.0f / float(extent.width), 1.0f / float(extent.height)}, paper_white,
                scene->sdr_scale};
    commands->BindPipeline(h.gain_pipeline);
    gpu::BindingSet* set = scene->gain_set;
    commands->BindSets(gpu::BindPoint::kGraphics, h.gain_layout_, 0, {&set, 1});
    commands->PushConstants(h.gain_layout_, gpu::kStagePixel, 0, sizeof(constants), &constants);
  } else {
    struct {
      float paper_white;
      int32_t use_gain;
      float pad[2];
    } constants{paper_white, scene ? 1 : 0, {}};
    commands->BindPipeline(h.encode);
    commands->BindSets(gpu::BindPoint::kGraphics, h.encode_layout, 0, {&h.encode_set, 1});
    commands->PushConstants(h.encode_layout, gpu::kStagePixel, 0, sizeof(constants),
                            &constants);
  }
  commands->Draw(3, 1, 0, 0);
  commands->EndRendering();
  recorded.valid = false;
  Transition(commands, target.image, gpu::kAspectColor, target_layout,
             before_gamma ? gpu::Layout::kShaderRead : gpu::Layout::kCopySource);
}

bool Passes::State::CreateAaShared(AaView& v, const Target& main) {
  AaShared& a = v.shared;
  if (a.tried) {
    return a.ready;
  }
  a.tried = true;
  a.pool = MakePool(1, {{gpu::BindingType::kCombinedTextureSampler, 1}});
  if (!a.pool) {
    return false;
  }
  a.main_set = gpu_device->AllocateSet(a.pool, resolve_set_layout);
  if (!a.main_set) {
    return false;
  }
  // The main view's target lives as long as the renderer: written once.
  Write({CombinedWrite(a.main_set, 0, main.sample_view, resolve_sampler)});
  auto module = [&](const uint32_t* code, size_t code_size, gpu::Shader*& out) {
    out = MakeShader(gpu::kStagePixel, code, code_size);
    return out != nullptr;
  };
  // The input reads the view's samples, or its one sample (--msaa=false).
  const bool multisample = main.samples != gpu::SampleCount::k1;
  if (!(multisample ? module(k_aa_in_ms_frag, sizeof(k_aa_in_ms_frag), a.in_pixel)
                    : module(k_aa_in_frag, sizeof(k_aa_in_frag), a.in_pixel)) ||
      !module(k_aa_out_frag, sizeof(k_aa_out_frag), a.out_pixel)) {
    return false;
  }
  a.in_pipeline =
      MakeFullscreenPipeline(a.in_pixel, resolve_layout, main.format, gpu::SampleCount::k1);
  a.out_pipeline = MakeFullscreenPipeline(a.out_pixel, resolve_layout, main.format, main.samples);
  a.ready = a.in_pipeline && a.out_pipeline;
  return a.ready;
}

void Passes::State::DrawAaInput(gpu::CommandList* commands, AaView& v, Target& main, Image& image,
                                gpu::Layout& layout, gpu::Extent2D extent, float exposure) {
  EndRendering(commands);
  Transition(commands, main.image.image, gpu::kAspectColor, main.layout, gpu::Layout::kShaderRead);
  Transition(commands, image.image, gpu::kAspectColor, layout, gpu::Layout::kColorTarget);
  gpu::Rect2D area{{0, 0}, extent};
  gpu::RenderingDesc info;
  info.area = area;
  info.color_count = 1;
  info.colors[0].view = image.view;
  info.colors[0].load = gpu::LoadOp::kDontCare;
  commands->BeginRendering(info);
  gpu::Viewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
  commands->SetViewport(viewport);
  commands->SetScissor(area);
  commands->BindPipeline(v.shared.in_pipeline);
  commands->BindSets(gpu::BindPoint::kGraphics, resolve_layout, 0, {&v.shared.main_set, 1});
  commands->PushConstants(resolve_layout, gpu::kStagePixel, 0, sizeof(exposure), &exposure);
  commands->Draw(3, 1, 0, 0);
  commands->EndRendering();
  recorded.valid = false;
  Transition(commands, image.image, gpu::kAspectColor, layout, gpu::Layout::kShaderRead);
}

void Passes::State::DrawIntoMainView(gpu::CommandList* commands, Target& main, gpu::Extent2D extent,
                                     gpu::Pipeline* pipeline, gpu::BindingSet* set,
                                     const void* push, uint32_t push_size,
                                     gpu::PipelineLayout* layout) {
  if (!layout) {
    layout = resolve_layout;
  }
  EndRendering(commands);
  Transition(commands, main.image.image, gpu::kAspectColor, main.layout, gpu::Layout::kColorTarget);
  gpu::Rect2D area{{0, 0}, extent};
  gpu::RenderingDesc info;
  info.area = area;
  info.color_count = 1;
  info.colors[0].view = main.image.view;
  info.colors[0].load = gpu::LoadOp::kLoad;
  commands->BeginRendering(info);
  gpu::Viewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
  commands->SetViewport(viewport);
  commands->SetScissor(area);
  commands->BindPipeline(pipeline);
  commands->BindSets(gpu::BindPoint::kGraphics, layout, 0, {&set, 1});
  if (push_size) {
    commands->PushConstants(layout, gpu::kStagePixel, 0, push_size, push);
  }
  commands->Draw(3, 1, 0, 0);
  commands->EndRendering();
  recorded.valid = false;
}

bool Passes::State::CreateFrameBlendResources(const Target& main, gpu::Extent2D extent) {
  FrameBlend& b = frame_blend;
  b.extent = extent;
  if (!CreateImage(b.ring, gpu::TextureType::k2D, gpu::ViewType::k2DArray, main.format,
                   {extent.width, extent.height, 1}, FrameBlend::kSamples,
                   gpu::kTextureSampled | gpu::kTextureCopyDest, gpu::kAspectColor, 0,
                   gpu::SampleCount::k1)) {
    return false;
  }
  b.pool = MakePool(1, {{gpu::BindingType::kCombinedTextureSampler, 1}});
  if (!b.pool) {
    return false;
  }
  b.set = gpu_device->AllocateSet(b.pool, resolve_set_layout);
  if (!b.set) {
    return false;
  }
  Write({CombinedWrite(b.set, 0, b.ring.view, resolve_sampler)});
  b.pixel = MakeShader(gpu::kStagePixel, k_frame_blend_frag, sizeof(k_frame_blend_frag));
  if (!b.pixel) {
    return false;
  }
  b.pipeline = MakeFullscreenPipeline(b.pixel, resolve_layout, main.format, main.samples);
  return b.pipeline != nullptr;
}

void Passes::State::ApplyFrameBlend(gpu::CommandList* commands, Target& main) {
  timings::GpuScope timed(commands, timings::kPost);  // F3
  FrameBlend& b = frame_blend;
  const gpu::Extent2D extent = MainViewDrawn(main);
  if (!b.tried) {
    b.tried = true;
    b.ready = CreateFrameBlendResources(main, extent);
    if (b.ready) {
      SBX_LOG_INFO_IF(native_renderer_log_details,
                      "renderer: blur_frame_blend: the main view ({}x{}) blended over a {} s "
                      "shutter (up to {} frames), away from the center, before its color resolve {} "
                      "of a frame",
                      extent.width, extent.height, b.shutter, FrameBlend::kSamples, cmaa2_at);
    } else {
      SBX_LOG_ERROR("renderer: blur_frame_blend: couldn't create its resources; off");
    }
  }
  if (!b.ready || extent.width != b.extent.width || extent.height != b.extent.height) {
    return;
  }
  // A frame without the main view in between, or a camera cut: restart the ring.
  if (b.last_frame + 1 != frame_serial || CameraCutFrame()) {
    b.count = 0;
  }
  b.last_frame = frame_serial;
  const uint32_t current = b.next;
  b.next = (b.next + 1) % FrameBlend::kSamples;
  b.count = std::min(b.count + 1, FrameBlend::kSamples);
  const double now = std::chrono::duration<double>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
  b.stamp[current] = now;
  // The newest frame and those rendered within the last `shutter` seconds.
  uint32_t window = 1;
  while (window < b.count) {
    const uint32_t slot = (current + FrameBlend::kSamples - window) % FrameBlend::kSamples;
    if (now - b.stamp[slot] > b.shutter) {
      break;
    }
    ++window;
  }

  // Into the ring's newest layer untonemapped: the shutter adds light linearly.
  EndRendering(commands);
  Transition(commands, main.image.image, gpu::kAspectColor, main.layout, gpu::Layout::kCopySource);
  Transition(commands, b.ring.image, gpu::kAspectColor, b.ring_layout, gpu::Layout::kCopyDest);
  if (main.samples == gpu::SampleCount::k1) {  // --msaa=false: a copy
    gpu::TextureCopy copy;
    copy.src = {gpu::kAspectColor, 0, 0, 1};
    copy.dst = {gpu::kAspectColor, 0, current, 1};
    copy.extent = {extent.width, extent.height, 1};
    commands->CopyTexture(main.image.image, gpu::Layout::kCopySource, b.ring.image,
                          gpu::Layout::kCopyDest, {&copy, 1});
  } else {
    gpu::TextureCopy resolve;  // a resolve's region
    resolve.src = {gpu::kAspectColor, 0, 0, 1};
    resolve.dst = {gpu::kAspectColor, 0, current, 1};
    resolve.extent = {extent.width, extent.height, 1};
    commands->ResolveTexture(main.image.image, gpu::Layout::kCopySource, b.ring.image,
                             gpu::Layout::kCopyDest, resolve.src, resolve.dst, resolve.src_offset,
                             resolve.dst_offset, resolve.extent);
  }
  Transition(commands, b.ring.image, gpu::kAspectColor, b.ring_layout, gpu::Layout::kShaderRead);
  struct {
    int32_t current;
    int32_t count;
    float inner, outer, strength;
  } constants{int32_t(current), int32_t(window), b.inner, b.outer, b.strength};
  DrawIntoMainView(commands, main, extent, b.pipeline, b.set, &constants, sizeof(constants));
}

// --render_scale changed (or native AA to upscaling and back): the race main
// view's render-size targets dropped (the next draws make them at the new
// size), and the race view's depth and motion and AO, sized to them.
void Passes::State::SetUpscaleRatio(float ratio) {
  ratio = std::clamp(ratio, 0.25f, 2.0f);
  const Scale2 render_scale{main_view_scale.x * ratio, main_view_scale.y * ratio};
  if (ratio == upscale_ratio && render_scale == main_view_render_scale) {
    return;
  }
  upscale_ratio = ratio;
  main_view_render_scale = render_scale;
  gpu_device->WaitIdle();
  DropTargets([](const Target& t) { return t.render_res; });
  for (ViewKind view : {kRaceView, kMenuView}) {
    ReleaseDepthMotion(view);
    ReleaseXeGtao(view);
  }
  logged_upscale_skip = false;
  jitter_index = 0;
  const gpu::Extent2D drawn =
      ScaledBy(gpu::Extent2D{kMainViewWidth, kMainViewHeight}, main_view_render_scale);
  SBX_LOG_INFO("renderer: upscaler: the race view drawn at {}x{} ({:.0f}% a side; the "
               "garage's at the same share)",
               drawn.width, drawn.height, ratio * 100.0f);
}

void Passes::set_frame_blend(float strength, float inner, float outer, float shutter) {
  State::FrameBlend& b = state_->frame_blend;
  b.strength = std::clamp(strength, 0.0f, 1.0f);
  b.inner = inner;
  b.outer = outer;
  b.shutter = std::clamp(shutter, 1e-4f, 1.0f);
}

void Passes::set_anti_aliasing(bool cmaa2, bool fxaa, int32_t upscaler, float render_ratio,
                               bool debug, float cmaa2_threshold) {
  State& s = *state_;
  const bool upscale = upscaler >= 0 && upscaler <= 2;
  if (upscale != s.upscale && s.gpu_device) {
    // The views' targets change shape (render-size and one-sample full-size
    // ones, or back): made again at their next draws.
    s.gpu_device->WaitIdle();
    s.DropTargets([&](const Target& t) {
      return t.render_res || t.upscale_full || State::IsMainViewSurface(t.surface) ||
             t.surface.msaa == 2;
    });
    for (State::ViewKind view : {State::kRaceView, State::kMenuView}) {
      s.ReleaseDepthMotion(view);
      s.ReleaseXeGtao(view);
    }
  }
  if (upscale && s.gpu_device) {
    s.SetUpscalerKind(UpscalerKind(upscaler));
  } else if (upscale) {
    s.upscaler_kind = UpscalerKind(upscaler);
  }
  s.upscale = upscale;
  const float ratio = upscale ? std::clamp(render_ratio, 0.25f, 2.0f) : 1.0f;
  // The upscalers' nearest preset (their ratios: 67%, 58%, 50%, 33%); native
  // at 100% and above.
  s.upscale_quality = ratio >= 0.999f ? 0
                      : ratio >= 0.62f ? 1
                      : ratio >= 0.54f ? 2
                      : ratio >= 0.42f ? 3
                                       : 4;
  if (s.gpu_device) {
    s.SetUpscaleRatio(ratio);
  } else {
    s.upscale_ratio = ratio;
  }
  state_->aa_debug = debug;
  state_->cmaa2_threshold = cmaa2_threshold;
  state_->cmaa2 = cmaa2;
  state_->fxaa = fxaa;
}

bool Passes::State::CreateDisplayAngle(gpu::Extent2D window, gpu::Format format, Image& source) {
  DisplayAngle& a = display_angle;
  if (a.out.image) {
    gpu_device->WaitIdle();
    FreeImage(a.out);
  }
  a.out_layout = gpu::Layout::kUndefined;
  a.extent = window;
  a.format = format;
  if (!CreateImage(a.out, gpu::TextureType::k2D, gpu::ViewType::k2D, format,
                   {window.width, window.height, 1}, 1,
                   gpu::kTextureColorTarget | gpu::kTextureCopySource, gpu::kAspectColor, 0,
                   gpu::SampleCount::k1)) {
    return false;
  }
  if (!a.pipeline) {
    gpu::SamplerDesc linear;
    linear.mag = linear.min = gpu::Filter::kLinear;
    linear.address_u = linear.address_v = linear.address_w = gpu::AddressMode::kClampToEdge;
    a.linear = gpu_device->CreateSampler(linear);
    a.set_layout =
        MakeBindingLayout({{0, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel}});
    if (!a.linear || !a.set_layout) {
      return false;
    }
    a.layout = MakePipelineLayout({a.set_layout}, {gpu::kStagePixel, 0, 48});
    a.pool = MakePool(1, {{gpu::BindingType::kCombinedTextureSampler, 1}});
    gpu::Shader* pixel =
        MakeShader(gpu::kStagePixel, k_display_angle_frag, sizeof(k_display_angle_frag));
    if (!a.layout || !a.pool || !pixel) {
      return false;
    }
    a.pipeline = MakeFullscreenPipeline(pixel, a.layout, format, gpu::SampleCount::k1);
    if (!a.pipeline) {
      return false;
    }
  }
  gpu_device->ResetPool(a.pool);
  a.set = gpu_device->AllocateSet(a.pool, a.set_layout);
  if (!a.set) {
    return false;
  }
  Write({CombinedWrite(a.set, 0, source.view, a.linear)});
  return true;
}

gpu::Extent2D Passes::ApplyDisplayAngle(gpu::CommandList* commands, gpu::Extent2D extent,
                                        gpu::Extent2D window) {
  State& s = *state_;
  // The eye's distance comes from this frame's projection (P11); the
  // frame's shape was made with the one seen before the renderer started.
  const ListCamera& camera = s.FrameCamera();
  const float p11 = camera.valid ? std::abs(camera.projection[5]) : 0.0f;
  NoteViewProjectionScale(p11);
  const AngledLayout layout = CurrentAngledLayout(window, p11);
  if (!layout.On() || !extent.width || !extent.height) {
    return extent;
  }
  State::DisplayAngle& a = s.display_angle;
  const bool hdr_out = s.hdr.on && s.hdr.out_ready;
  Image& source = hdr_out ? s.hdr.out : s.shown;
  gpu::Layout& source_layout = hdr_out ? s.hdr.out_layout : s.shown_layout;
  const gpu::Format format = hdr_out ? gpu::Format::kR16G16B16A16Float : kShownFormat;
  if (!a.tried || !(a.extent == window) || a.format != format) {
    if (a.tried && a.format != format) {
      gpu::DestroyAndClear(s.gpu_device, a.pipeline);  // made for the other format
    }
    a.tried = true;
    a.ready = s.CreateDisplayAngle(window, format, source);
    if (!a.ready) {
      SBX_LOG_ERROR("renderer: display angle: couldn't make its resources; shown flat");
    }
  }
  if (!a.ready) {
    return extent;
  }
  s.EndRendering(commands);
  Transition(commands, source.image, gpu::kAspectColor, source_layout, gpu::Layout::kShaderRead);
  Transition(commands, a.out.image, gpu::kAspectColor, a.out_layout, gpu::Layout::kColorTarget);
  gpu::RenderingDesc info;
  info.area = {{0, 0}, window};
  info.color_count = 1;
  info.colors[0].view = a.out.view;
  info.colors[0].load = gpu::LoadOp::kClear;  // black behind the bezels
  commands->BeginRendering(info);
  commands->BindPipeline(a.pipeline);
  commands->BindSets(gpu::BindPoint::kGraphics, a.layout, 0, {&a.set, 1});
  // The frame may cover only part of `source`: the share it covers.
  const float used_x = float(extent.width) / float(s.shown_extent.width);
  const float used_y = float(extent.height) / float(s.shown_extent.height);
  for (const AngledDisplay& d : layout.displays) {
    struct {
      float origin[2], direction[2];
      float inner, outward, eye, half_width, height, middle;
      float used[2];
    } constants{{d.origin[0], d.origin[1]},
                {d.direction[0], d.direction[1]},
                d.left ? float(d.x + d.width) : float(d.x),
                d.left ? -1.0f : 1.0f,
                layout.eye,
                layout.half_width,
                layout.height,
                float(window.height) * 0.5f,
                {used_x, used_y}};
    static_assert(sizeof(constants) == 48);
    const gpu::Rect2D rect{{int32_t(d.x), 0}, {d.width, window.height}};
    commands->SetViewport({0.0f, 0.0f, float(window.width), float(window.height), 0.0f, 1.0f});
    commands->SetScissor(rect);
    commands->PushConstants(a.layout, gpu::kStagePixel, 0, sizeof(constants), &constants);
    commands->Draw(3, 1, 0, 0);
  }
  commands->EndRendering();
  s.recorded.valid = false;
  Transition(commands, a.out.image, gpu::kAspectColor, a.out_layout, gpu::Layout::kCopySource);
  a.frame = s.frame_serial;
  return window;
}

void Passes::set_hdr(bool on, float display_peak) {
  state_->hdr.on = on;
  state_->hdr.display_peak = display_peak;
}

}  // namespace renderer
