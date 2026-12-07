// A back end's device, swapchain and frame loop: what renderer.cpp needs
// from Vulkan or D3D12 beyond gpu/gpu.h.

#pragma once

#include "renderer/gpu/gpu.h"

#include <SDL3/SDL.h>

#include <cstdint>
#include <memory>
#include <string>

namespace renderer {

namespace overlay {
struct FrameInfo;
}

class Presenter {
 public:
  virtual ~Presenter() = default;

  // OnWindowCreated runs on the main thread; returns an error, or empty.
  virtual SDL_WindowFlags WindowFlags() const { return 0; }
  virtual std::string OnWindowCreated(SDL_Window* window) { return {}; }

  // Render thread. False (logged) if the back end can't run.
  virtual bool Init(SDL_Window* window, uint32_t frames_in_flight) = 0;
  // After the shared passes are made. The renderer runs without the
  // overlay if this fails.
  virtual void InitOverlay() = 0;

  virtual gpu::Device* device() = 0;
  // 0 x 0 while there's no swapchain.
  virtual gpu::Extent2D extent() const = 0;

  // --hdr: the swapchain is scRGB (FP16, linear). Valid after Init.
  virtual bool hdr() const { return false; }
  // The display's peak brightness in nits, or 0 where the API can't tell
  // (Vulkan). Valid after Init.
  virtual float display_peak_nits() const { return 0.0f; }

  // Waits for the frame's last submission.
  virtual gpu::CommandList* BeginFrame(uint32_t frame, bool serialize) = 0;

  // `shown` is in Layout::kCopySource and scaled to fit, overlay on top.
  // `uploads` is submitted before the frame. Returns whether an image was
  // presented.
  virtual bool EndFrame(uint32_t frame, gpu::Texture* shown, gpu::Extent2D source,
                        gpu::CommandList* uploads, const overlay::FrameInfo& overlay_frame) = 0;

  // Before a dump reads the frame back.
  virtual void WaitIdle() = 0;
};

// See gpu::HasBackend.
std::unique_ptr<Presenter> MakeVulkanPresenter(bool validation);
#if defined(SBX_HAS_D3D12)
std::unique_ptr<Presenter> MakeD3D12Presenter(bool debug_layer);
#endif

}  // namespace renderer
