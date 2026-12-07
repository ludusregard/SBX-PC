// --hdr at the presenters: the settings they share, and the F3/F4 overlay at
// the paper white (HdrOverlay). ImGui draws into an 8-bit
// layer at the window's size, which is then blended over the frame, decoded
// and scaled to the paper white, in a window-sized FP16 image the presenter
// copies to the scRGB swapchain as it is. Shared by both back ends.

#pragma once

#include "renderer/gpu/gpu.h"

namespace renderer {

class HdrOverlay {
 public:
  // Render thread. The frame (`shown`, in kCopySource, `source` of it)
  // fitted into a `window`-sized image and the layer cleared for ImGui, in
  // kColorTarget. False if it can't (the overlay then goes straight on the
  // swapchain).
  bool Begin(gpu::Device* device, gpu::CommandList* commands, gpu::Texture* shown,
             gpu::Extent2D source, gpu::Extent2D window);
  gpu::TextureView* layer_view() const { return layer_view_; }
  gpu::Texture* layer() const { return layer_; }
  // After ImGui: the layer blended over the frame. Returns the result, in
  // kCopySource, the window's size.
  gpu::Texture* End(gpu::CommandList* commands, float paper_white);
  // Before the device goes.
  void Shutdown();

 private:
  bool Make(gpu::Extent2D window);
  void Free();

  gpu::Device* device_ = nullptr;
  gpu::Extent2D extent_{};
  bool failed_ = false;
  gpu::Texture *frame_ = nullptr, *layer_ = nullptr;
  gpu::TextureView *frame_view_ = nullptr, *layer_view_ = nullptr;
  gpu::Layout frame_layout_ = gpu::Layout::kUndefined, layer_layout_ = gpu::Layout::kUndefined;
  gpu::Sampler* sampler_ = nullptr;
  gpu::BindingLayout* set_layout_ = nullptr;
  gpu::PipelineLayout* layout_ = nullptr;
  gpu::Shader *vertex_ = nullptr, *pixel_ = nullptr;
  gpu::Pipeline* pipeline_ = nullptr;
  gpu::BindingPool* pool_ = nullptr;
  gpu::BindingSet* set_ = nullptr;
};

// --hdr_paper_white, clamped as the passes take it.
float HdrPaperWhite();
// --hdr_peak_nits; 0: the display's (`display`, from the back end; 0 when it
// can't tell: 1000).
float HdrPeakNits(float display);
// HDR10 metadata for an scRGB frame: Rec.709 primaries, D65, the peak as
// the most and the paper white as the frame average.
struct HdrMetadata {
  float red[2] = {0.64f, 0.33f}, green[2] = {0.30f, 0.60f}, blue[2] = {0.15f, 0.06f};
  float white[2] = {0.3127f, 0.3290f};
  float max_nits = 1000.0f, min_nits = 0.001f;
  float max_content = 1000.0f, max_frame_average = 200.0f;
  bool operator==(const HdrMetadata&) const = default;
};
HdrMetadata CurrentHdrMetadata(float display);

}  // namespace renderer
