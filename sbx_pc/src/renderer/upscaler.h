// Temporal upscalers (DLSS, FSR, XeSS) behind one interface, on the GPU
// layer's native handles. See docs/renderer.md.

#pragma once

#include <memory>
#include <vector>

#include "renderer/gpu/gpu.h"

namespace renderer {

// One frame's inputs and output. Inputs in kShaderRead, the output in
// kGeneral (made with kTextureStorage); left in those layouts.
struct UpscalerFrame {
  struct Resource {
    gpu::Texture* texture = nullptr;
    gpu::TextureView* view = nullptr;
    gpu::Format format = gpu::Format::kUndefined;
    gpu::Extent2D size{};  // the whole image (the parts used: render, output_extent)
  };
  Resource color;   // the scene, jittered
  Resource depth;   // one channel, as drawn
  Resource motion;  // two channels, times motion_scale: last frame minus now, in pixels
  Resource output;
  gpu::Extent2D render{}, output_extent{};
  float jitter[2] = {};  // this frame's offset, in render pixels (x right, y down)
  float motion_scale[2] = {1.0f, 1.0f};
  bool reset = false;           // a camera cut: no history
  bool depth_inverted = false;  // near is 1
  // 0 the output's size (native anti-aliasing); 1-4 quality, balanced,
  // performance, ultra performance (render smaller than output).
  uint32_t quality = 0;
  // The camera, for those that ask (FSR): distances in the game's units.
  float camera_near = 0.1f, camera_far = 10000.0f, fov_y = 1.0f;
  float frame_ms = 16.7f;
};

class Upscaler {
 public:
  virtual ~Upscaler() = default;
  virtual const char* name() const = 0;
  // Records the upscale into `commands`; false (logged) if it failed.
  virtual bool Evaluate(gpu::CommandList* commands, const UpscalerFrame& frame) = 0;
};

enum class UpscalerKind { kDlss, kFsr, kXess };
const char* UpscalerName(UpscalerKind kind);

// Null, with the reason logged, where the kind isn't built or available.
std::unique_ptr<Upscaler> CreateUpscaler(UpscalerKind kind, gpu::Device* device);

// Vulkan: what the upscalers ask of the instance and device, to enable
// where they're there (presenter_vulkan.cpp). The device's features: the
// chain at `features` (a VkPhysicalDeviceFeatures2) patched in place.
std::vector<const char*> UpscalerVulkanInstanceExtensions();
std::vector<const char*> UpscalerVulkanDeviceExtensions(void* instance, void* physical_device);
void UpscalerVulkanDeviceFeatures(void* instance, void* physical_device, void* features);
// The device was made without what XeSS asked for (it failed with it).
void UpscalerVulkanWithoutXess();

// Each, where built (upscaler_*.cpp).
#ifdef SBX_HAS_DLSS
std::unique_ptr<Upscaler> CreateDlss(gpu::Device* device);
std::vector<const char*> DlssVulkanInstanceExtensions();
std::vector<const char*> DlssVulkanDeviceExtensions();
#endif
#ifdef SBX_HAS_FSR
std::unique_ptr<Upscaler> CreateFsr(gpu::Device* device);
#endif
#ifdef SBX_HAS_XESS
std::unique_ptr<Upscaler> CreateXess(gpu::Device* device);
std::vector<const char*> XessVulkanInstanceExtensions();
std::vector<const char*> XessVulkanDeviceExtensions(void* instance, void* physical_device);
void XessVulkanDeviceFeatures(void* instance, void* physical_device, void* features);
void XessVulkanUnavailable();
#endif

// A DLL next to the exe, or in the search path (FSR, XeSS). Null if absent.
void* LoadUpscalerLibrary(const char* name);
void* UpscalerSymbol(void* library, const char* name);

}  // namespace renderer
