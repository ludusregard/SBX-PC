// XeSS super resolution through Intel's libxess.dll (thirdparty/xess,
// SBX_HAS_XESS; Windows), loaded when first asked for: native
// anti-aliasing and upscaling, on Vulkan and D3D12. See upscaler.h and
// docs/renderer.md. libxess.dll goes next to the exe.

#include "renderer/upscaler.h"

#include "base/log.h"
#include "renderer/vulkan/gpu_vulkan.h"
#ifdef SBX_HAS_D3D12
#include "renderer/d3d12/gpu_d3d12.h"
#endif

#include <xess/xess.h>
#include <xess/xess_vk.h>
#ifdef SBX_HAS_D3D12
#include <xess/xess_d3d12.h>
#endif

#include <algorithm>
#include <mutex>
#include <type_traits>

namespace renderer {

namespace {

// libxess.dll's functions, loaded once.
struct XessLibrary {
  bool loaded = false;
  // The Vulkan device was made without what XeSS asks for.
  bool vulkan_unavailable = false;
  decltype(&xessGetVersion) GetVersion = nullptr;
  decltype(&xessDestroyContext) DestroyContext = nullptr;
  decltype(&xessSetVelocityScale) SetVelocityScale = nullptr;
  decltype(&xessIsOptimalDriver) IsOptimalDriver = nullptr;
  decltype(&xessVKGetRequiredInstanceExtensions) VKGetRequiredInstanceExtensions = nullptr;
  decltype(&xessVKGetRequiredDeviceExtensions) VKGetRequiredDeviceExtensions = nullptr;
  decltype(&xessVKGetRequiredDeviceFeatures) VKGetRequiredDeviceFeatures = nullptr;
  decltype(&xessVKCreateContext) VKCreateContext = nullptr;
  decltype(&xessVKInit) VKInit = nullptr;
  decltype(&xessVKExecute) VKExecute = nullptr;
#ifdef SBX_HAS_D3D12
  decltype(&xessD3D12CreateContext) D3D12CreateContext = nullptr;
  decltype(&xessD3D12Init) D3D12Init = nullptr;
  decltype(&xessD3D12Execute) D3D12Execute = nullptr;
#endif
};

XessLibrary& Library() {
  static XessLibrary library;
  static std::once_flag once;
  std::call_once(once, [] {
    void* module = LoadUpscalerLibrary("libxess.dll");
    if (!module) {
      SBX_LOG_INFO("renderer: xess: libxess.dll isn't next to the exe; XeSS off");
      return;
    }
    auto get = [&](auto& function, const char* name) {
      function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(
          UpscalerSymbol(module, name));
      return function != nullptr;
    };
    bool ok = get(library.GetVersion, "xessGetVersion") &&
              get(library.DestroyContext, "xessDestroyContext") &&
              get(library.SetVelocityScale, "xessSetVelocityScale") &&
              get(library.IsOptimalDriver, "xessIsOptimalDriver") &&
              get(library.VKGetRequiredInstanceExtensions,
                  "xessVKGetRequiredInstanceExtensions") &&
              get(library.VKGetRequiredDeviceExtensions, "xessVKGetRequiredDeviceExtensions") &&
              get(library.VKGetRequiredDeviceFeatures, "xessVKGetRequiredDeviceFeatures") &&
              get(library.VKCreateContext, "xessVKCreateContext") &&
              get(library.VKInit, "xessVKInit") && get(library.VKExecute, "xessVKExecute");
#ifdef SBX_HAS_D3D12
    ok = ok && get(library.D3D12CreateContext, "xessD3D12CreateContext") &&
         get(library.D3D12Init, "xessD3D12Init") && get(library.D3D12Execute, "xessD3D12Execute");
#endif
    if (!ok) {
      SBX_LOG_WARN("renderer: xess: libxess.dll is missing functions (too old?); XeSS off");
      return;
    }
    xess_version_t version{};
    library.GetVersion(&version);
    SBX_LOG_INFO("renderer: xess: libxess.dll {}.{}.{}", version.major, version.minor,
                 version.patch);
    library.loaded = true;
  });
  return library;
}

const char* ResultText(xess_result_t result) {
  switch (result) {
    case XESS_RESULT_SUCCESS: return "success";
    case XESS_RESULT_WARNING_NONEXISTING_FOLDER: return "no such folder";
    case XESS_RESULT_WARNING_OLD_DRIVER: return "old driver";
    case XESS_RESULT_ERROR_UNSUPPORTED_DEVICE: return "unsupported GPU";
    case XESS_RESULT_ERROR_UNSUPPORTED_DRIVER: return "unsupported driver";
    case XESS_RESULT_ERROR_UNINITIALIZED: return "not initialized";
    case XESS_RESULT_ERROR_INVALID_ARGUMENT: return "invalid argument";
    case XESS_RESULT_ERROR_DEVICE_OUT_OF_MEMORY: return "out of GPU memory";
    case XESS_RESULT_ERROR_DEVICE: return "device error";
    case XESS_RESULT_ERROR_NOT_IMPLEMENTED: return "not implemented";
    case XESS_RESULT_ERROR_INVALID_CONTEXT: return "invalid context";
    case XESS_RESULT_ERROR_OPERATION_IN_PROGRESS: return "operation in progress";
    case XESS_RESULT_ERROR_UNSUPPORTED: return "unsupported";
    case XESS_RESULT_ERROR_CANT_LOAD_LIBRARY: return "can't load a library";
    case XESS_RESULT_ERROR_WRONG_CALL_ORDER: return "wrong call order";
    default: return "unknown error";
  }
}

constexpr const char* kNames[5] = {"native AA", "quality", "balanced", "performance",
                                   "ultra performance"};

class Xess final : public Upscaler {
 public:
  explicit Xess(gpu::Device* device) : device_(device), api_(device->caps().api) {}
  ~Xess() override {
    if (context_) {
      device_->WaitIdle();
      Library().DestroyContext(context_);
    }
  }

  const char* name() const override { return "Intel XeSS"; }

  bool Init() {
    XessLibrary& x = Library();
    if (!x.loaded) {
      return false;
    }
    xess_result_t result = XESS_RESULT_ERROR_UNSUPPORTED;
    if (api_ == gpu::Api::kVulkan) {
      if (x.vulkan_unavailable) {
        SBX_LOG_WARN("renderer: xess: the Vulkan device was made without what XeSS asks for; "
                     "XeSS off on Vulkan");
        return false;
      }
      const DeviceContext& c = static_cast<gpu::vulkan::VulkanDevice*>(device_)->context();
      result = x.VKCreateContext(c.instance, c.physical_device, c.device, &context_);
    }
#ifdef SBX_HAS_D3D12
    if (api_ == gpu::Api::kD3D12) {
      result = x.D3D12CreateContext(static_cast<gpu::d3d12::D3D12Device*>(device_)->device(),
                                    &context_);
    }
#endif
    if (result != XESS_RESULT_SUCCESS || !context_) {
      SBX_LOG_WARN("renderer: xess: no context on {}: {}", gpu::ApiName(api_),
                   ResultText(result));
      context_ = nullptr;
      return false;
    }
    if (x.IsOptimalDriver(context_) == XESS_RESULT_WARNING_OLD_DRIVER) {
      SBX_LOG_WARN("renderer: xess: the GPU driver is older than XeSS recommends");
    }
    return true;
  }

  bool Evaluate(gpu::CommandList* commands, const UpscalerFrame& f) override {
    if (failed_) {
      return false;
    }
    const bool remake = !initialized_ || f.output_extent.width != output_.width ||
                        f.output_extent.height != output_.height ||
                        f.depth_inverted != depth_inverted_ || f.quality != quality_;
    if (remake && !Initialize(f)) {
      failed_ = true;
      return false;
    }
    if (f.motion_scale[0] != velocity_scale_[0] || f.motion_scale[1] != velocity_scale_[1]) {
      Library().SetVelocityScale(context_, f.motion_scale[0], f.motion_scale[1]);
      velocity_scale_[0] = f.motion_scale[0];
      velocity_scale_[1] = f.motion_scale[1];
    }
    void* native = commands->BeginNative();
    const bool ok = Run(native, f, remake);
    commands->EndNative();
    if (!ok) {
      failed_ = true;
    }
    return ok;
  }

 private:
  // Blocking: XeSS makes its resources and pipelines here.
  bool Initialize(const UpscalerFrame& f) {
    static constexpr xess_quality_settings_t kQualities[5] = {
        XESS_QUALITY_SETTING_AA, XESS_QUALITY_SETTING_QUALITY, XESS_QUALITY_SETTING_BALANCED,
        XESS_QUALITY_SETTING_PERFORMANCE, XESS_QUALITY_SETTING_ULTRA_PERFORMANCE};
    const uint32_t quality = std::min(f.quality, 4u);
    // HDR color, motion at the render size without jitter, its own exposure.
    const uint32_t flags = XESS_INIT_FLAG_ENABLE_AUTOEXPOSURE |
                           (f.depth_inverted ? XESS_INIT_FLAG_INVERTED_DEPTH : 0u);
    device_->WaitIdle();
    xess_result_t result = XESS_RESULT_ERROR_UNSUPPORTED;
    if (api_ == gpu::Api::kVulkan) {
      xess_vk_init_params_t init{};
      init.outputResolution = {f.output_extent.width, f.output_extent.height};
      init.qualitySetting = kQualities[quality];
      init.initFlags = flags;
      result = Library().VKInit(context_, &init);
    }
#ifdef SBX_HAS_D3D12
    if (api_ == gpu::Api::kD3D12) {
      xess_d3d12_init_params_t init{};
      init.outputResolution = {f.output_extent.width, f.output_extent.height};
      init.qualitySetting = kQualities[quality];
      init.initFlags = flags;
      result = Library().D3D12Init(context_, &init);
    }
#endif
    if (result != XESS_RESULT_SUCCESS) {
      SBX_LOG_ERROR("renderer: xess: couldn't start XeSS ({}) to {}x{}: {}; off",
                    kNames[quality], f.output_extent.width, f.output_extent.height,
                    ResultText(result));
      return false;
    }
    initialized_ = true;
    output_ = f.output_extent;
    depth_inverted_ = f.depth_inverted;
    quality_ = f.quality;
    velocity_scale_[0] = velocity_scale_[1] = 1.0f;  // XeSS's after an init
    Library().SetVelocityScale(context_, f.motion_scale[0], f.motion_scale[1]);
    velocity_scale_[0] = f.motion_scale[0];
    velocity_scale_[1] = f.motion_scale[1];
    SBX_LOG_INFO("renderer: xess: {} at {}x{} to {}x{}", kNames[quality], f.render.width,
                 f.render.height, f.output_extent.width, f.output_extent.height);
    return true;
  }

  bool Run(void* native, const UpscalerFrame& f, bool fresh) {
    xess_result_t result = XESS_RESULT_ERROR_UNSUPPORTED;
    if (api_ == gpu::Api::kVulkan) {
      auto info = [](const UpscalerFrame::Resource& r) {
        xess_vk_image_view_info out{};
        out.imageView = gpu::vulkan::ViewOf(r.view);
        out.image = gpu::vulkan::ImageOf(r.texture);
        out.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        out.format = gpu::vulkan::ToVk(r.format);
        out.width = r.size.width;
        out.height = r.size.height;
        return out;
      };
      xess_vk_execute_params_t run{};
      run.colorTexture = info(f.color);
      run.velocityTexture = info(f.motion);
      run.depthTexture = info(f.depth);
      run.outputTexture = info(f.output);
      run.jitterOffsetX = f.jitter[0];
      run.jitterOffsetY = f.jitter[1];
      run.exposureScale = 1.0f;
      run.resetHistory = f.reset || fresh ? 1 : 0;
      run.inputWidth = f.render.width;
      run.inputHeight = f.render.height;
      result = Library().VKExecute(context_, static_cast<VkCommandBuffer>(native), &run);
    }
#ifdef SBX_HAS_D3D12
    if (api_ == gpu::Api::kD3D12) {
      auto resource = [](const UpscalerFrame::Resource& r) {
        return static_cast<gpu::d3d12::D3D12Texture*>(r.texture)->resource.Get();
      };
      xess_d3d12_execute_params_t run{};
      run.pColorTexture = resource(f.color);
      run.pVelocityTexture = resource(f.motion);
      run.pDepthTexture = resource(f.depth);
      run.pOutputTexture = resource(f.output);
      run.jitterOffsetX = f.jitter[0];
      run.jitterOffsetY = f.jitter[1];
      run.exposureScale = 1.0f;
      run.resetHistory = f.reset || fresh ? 1 : 0;
      run.inputWidth = f.render.width;
      run.inputHeight = f.render.height;
      result = Library().D3D12Execute(context_, static_cast<ID3D12GraphicsCommandList*>(native),
                                      &run);
    }
#endif
    if (result != XESS_RESULT_SUCCESS) {
      SBX_LOG_ERROR("renderer: xess: failed: {}; off", ResultText(result));
      return false;
    }
    return true;
  }

  gpu::Device* device_;
  gpu::Api api_;
  xess_context_handle_t context_ = nullptr;
  bool initialized_ = false, failed_ = false;
  gpu::Extent2D output_{};
  bool depth_inverted_ = false;
  uint32_t quality_ = 0;
  float velocity_scale_[2] = {1.0f, 1.0f};
};

}  // namespace

std::unique_ptr<Upscaler> CreateXess(gpu::Device* device) {
  auto xess = std::make_unique<Xess>(device);
  if (!xess->Init()) {
    return nullptr;
  }
  return xess;
}

std::vector<const char*> XessVulkanInstanceExtensions() {
  XessLibrary& x = Library();
  if (!x.loaded) {
    return {};
  }
  uint32_t count = 0, api_version = 0;
  const char* const* names = nullptr;
  if (x.VKGetRequiredInstanceExtensions(&count, &names, &api_version) != XESS_RESULT_SUCCESS) {
    return {};
  }
  return {names, names + count};
}

std::vector<const char*> XessVulkanDeviceExtensions(void* instance, void* physical_device) {
  XessLibrary& x = Library();
  if (!x.loaded || x.vulkan_unavailable) {
    return {};
  }
  uint32_t count = 0;
  const char* const* names = nullptr;
  if (x.VKGetRequiredDeviceExtensions(VkInstance(instance), VkPhysicalDevice(physical_device),
                                      &count, &names) != XESS_RESULT_SUCCESS) {
    return {};
  }
  return {names, names + count};
}

void XessVulkanDeviceFeatures(void* instance, void* physical_device, void* features) {
  XessLibrary& x = Library();
  if (!x.loaded || x.vulkan_unavailable) {
    return;
  }
  void* chain = features;
  if (x.VKGetRequiredDeviceFeatures(VkInstance(instance), VkPhysicalDevice(physical_device),
                                    &chain) != XESS_RESULT_SUCCESS) {
    SBX_LOG_WARN("renderer: xess: no Vulkan device features from XeSS");
  }
}

void XessVulkanUnavailable() {
  Library().vulkan_unavailable = true;
}

}  // namespace renderer
