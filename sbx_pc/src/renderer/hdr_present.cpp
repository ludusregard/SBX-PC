#include "renderer/hdr_present.h"

#include "renderer/generated_hdr_overlay_frag.h"
#include "renderer/generated_resolve_vert.h"
#include "renderer/window.h"

#include "base/log.h"
#include "base/settings.h"

#include <algorithm>
#include <vector>

SBX_SETTING_DECLARE(int32_t, hdr_paper_white);  // renderer/passes.cpp
SBX_SETTING_DECLARE(int32_t, hdr_peak_nits);    // renderer/passes.cpp

namespace renderer {

float HdrPaperWhite() {
  return float(std::clamp<int32_t>(SBX_GET(hdr_paper_white), 80, 1000));
}

float HdrPeakNits(float display) {
  const int32_t setting = SBX_GET(hdr_peak_nits);
  if (setting > 0) {
    return float(std::clamp<int32_t>(setting, 250, 10000));
  }
  return display > 0.0f ? std::clamp(display, 250.0f, 10000.0f) : 1000.0f;
}

HdrMetadata CurrentHdrMetadata(float display) {
  HdrMetadata metadata;
  metadata.max_nits = metadata.max_content = HdrPeakNits(display);
  metadata.max_frame_average = std::min(HdrPaperWhite(), metadata.max_nits);
  return metadata;
}

bool HdrOverlay::Make(gpu::Extent2D window) {
  Free();
  extent_ = window;
  gpu::TextureDesc desc;
  desc.extent = {window.width, window.height, 1};
  desc.format = gpu::Format::kR16G16B16A16Float;
  desc.usage = gpu::kTextureColorTarget | gpu::kTextureCopySource | gpu::kTextureCopyDest;
  desc.name = "hdr overlay frame";
  frame_ = device_->CreateTexture(desc);
  desc.format = gpu::Format::kR8G8B8A8Unorm;
  desc.usage = gpu::kTextureColorTarget | gpu::kTextureSampled;
  desc.name = "hdr overlay layer";
  layer_ = device_->CreateTexture(desc);
  if (!frame_ || !layer_) {
    return false;
  }
  frame_view_ = device_->CreateView(frame_, {});
  layer_view_ = device_->CreateView(layer_, {});
  frame_layout_ = layer_layout_ = gpu::Layout::kUndefined;
  if (!pipeline_) {
    const gpu::BindingDesc binding{0, gpu::BindingType::kCombinedTextureSampler, 1,
                                   gpu::kStagePixel};
    set_layout_ = device_->CreateBindingLayout({&binding, 1});
    layout_ = set_layout_ ? device_->CreatePipelineLayout({&set_layout_, 1},
                                                          {gpu::kStagePixel, 0, 16})
                          : nullptr;
    vertex_ = device_->CreateShader(gpu::kStageVertex, k_resolve_vert,
                                    sizeof(k_resolve_vert) / 4, "resolve.vert");
    pixel_ = device_->CreateShader(gpu::kStagePixel, k_hdr_overlay_frag,
                                   sizeof(k_hdr_overlay_frag) / 4, "hdr_overlay.frag");
    gpu::SamplerDesc nearest;
    nearest.address_u = nearest.address_v = nearest.address_w = gpu::AddressMode::kClampToEdge;
    sampler_ = device_->CreateSampler(nearest);
    if (!layout_ || !vertex_ || !pixel_ || !sampler_) {
      return false;
    }
    gpu::GraphicsPipelineDesc info;
    info.layout = layout_;
    info.vertex.shader = vertex_;
    info.pixel.shader = pixel_;
    info.color_count = 1;
    info.color_formats[0] = gpu::Format::kR16G16B16A16Float;
    gpu::BlendState& blend = info.blend[0];
    blend.enable = true;
    blend.src_color = blend.src_alpha = gpu::BlendFactor::kOne;
    blend.dst_color = blend.dst_alpha = gpu::BlendFactor::kOneMinusSrcAlpha;
    info.dynamic_bias_and_blend = false;
    info.name = "hdr overlay";
    pipeline_ = device_->CreateGraphicsPipeline(info);
    gpu::BindingPoolDesc pool;
    pool.max_sets = 1;
    pool.sizes = {{gpu::BindingType::kCombinedTextureSampler, 1}};
    pool_ = device_->CreateBindingPool(pool);
    if (!pipeline_ || !pool_) {
      return false;
    }
  }
  device_->ResetPool(pool_);
  set_ = device_->AllocateSet(pool_, set_layout_);
  if (!frame_view_ || !layer_view_ || !set_) {
    return false;
  }
  gpu::BindingWrite write;
  write.set = set_;
  write.type = gpu::BindingType::kCombinedTextureSampler;
  write.view = layer_view_;
  write.sampler = sampler_;
  device_->WriteBindings({&write, 1});
  return true;
}

bool HdrOverlay::Begin(gpu::Device* device, gpu::CommandList* commands, gpu::Texture* shown,
                       gpu::Extent2D source, gpu::Extent2D window) {
  if (failed_ || !shown || !window.width || !window.height) {
    return false;
  }
  if (device_ != device || !(extent_ == window)) {
    if (device_ && device_ != device) {
      Shutdown();
    }
    device_ = device;
    if (!Make(window)) {
      SBX_LOG_ERROR("renderer: hdr: the overlay's layer can't be made; drawn as it was");
      failed_ = true;
      Free();
      return false;
    }
  }
  // The frame fitted into the window's size, as the presenter would.
  bool bars = false;
  const std::vector<gpu::TextureBlit> blits = PresentBlits(source, window, bars);
  commands->Transition(frame_, gpu::kAspectColor, frame_layout_, gpu::Layout::kCopyDest);
  if (bars) {
    const float black[4] = {0, 0, 0, 1};
    commands->ClearColorTexture(frame_, gpu::Layout::kCopyDest, black, {});
  }
  commands->BlitTexture(shown, gpu::Layout::kCopySource, frame_, gpu::Layout::kCopyDest, blits,
                        gpu::Filter::kLinear);
  commands->Transition(layer_, gpu::kAspectColor, layer_layout_, gpu::Layout::kColorTarget);
  gpu::RenderingDesc clear;
  clear.area = {{0, 0}, window};
  clear.color_count = 1;
  clear.colors[0].view = layer_view_;
  clear.colors[0].load = gpu::LoadOp::kClear;  // transparent
  commands->BeginRendering(clear);
  commands->EndRendering();
  return true;
}

gpu::Texture* HdrOverlay::End(gpu::CommandList* commands, float paper_white) {
  commands->Transition(layer_, gpu::kAspectColor, layer_layout_, gpu::Layout::kShaderRead);
  commands->Transition(frame_, gpu::kAspectColor, frame_layout_, gpu::Layout::kColorTarget);
  gpu::RenderingDesc info;
  info.area = {{0, 0}, extent_};
  info.color_count = 1;
  info.colors[0].view = frame_view_;
  info.colors[0].load = gpu::LoadOp::kLoad;
  commands->BeginRendering(info);
  commands->SetViewport({0.0f, 0.0f, float(extent_.width), float(extent_.height), 0.0f, 1.0f});
  commands->SetScissor({{0, 0}, extent_});
  commands->BindPipeline(pipeline_);
  commands->BindSets(gpu::BindPoint::kGraphics, layout_, 0, {&set_, 1});
  const float constants[4] = {paper_white, 0, 0, 0};
  commands->PushConstants(layout_, gpu::kStagePixel, 0, sizeof(constants), constants);
  commands->Draw(3, 1, 0, 0);
  commands->EndRendering();
  commands->Transition(frame_, gpu::kAspectColor, frame_layout_, gpu::Layout::kCopySource);
  return frame_;
}

void HdrOverlay::Free() {
  if (!device_) {
    return;
  }
  for (gpu::TextureView** view : {&frame_view_, &layer_view_}) {
    if (*view) {
      device_->Destroy(*view);
      *view = nullptr;
    }
  }
  for (gpu::Texture** texture : {&frame_, &layer_}) {
    if (*texture) {
      device_->Destroy(*texture);
      *texture = nullptr;
    }
  }
  extent_ = {};
}

void HdrOverlay::Shutdown() {
  if (!device_) {
    return;
  }
  Free();
  if (pipeline_) device_->Destroy(pipeline_);
  if (pool_) device_->Destroy(pool_);
  if (layout_) device_->Destroy(layout_);
  if (set_layout_) device_->Destroy(set_layout_);
  if (vertex_) device_->Destroy(vertex_);
  if (pixel_) device_->Destroy(pixel_);
  if (sampler_) device_->Destroy(sampler_);
  pipeline_ = nullptr;
  pool_ = nullptr;
  layout_ = nullptr;
  set_layout_ = nullptr;
  vertex_ = pixel_ = nullptr;
  sampler_ = nullptr;
  set_ = nullptr;
  device_ = nullptr;
  failed_ = false;
}

}  // namespace renderer
