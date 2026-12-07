// DLSS through NVIDIA's NGX (thirdparty/dlss, SBX_HAS_DLSS): DLAA and DLSS
// upscaling, on Vulkan and D3D12. See upscaler.h and
// docs/renderer.md. NGX is the driver's: the static library finds it, and
// nvngx_dlss.dll (libnvidia-ngx-dlss.so) goes next to the exe.

#include "renderer/upscaler.h"

#include "base/log.h"
#include "renderer/vulkan/gpu_vulkan.h"
#ifdef SBX_HAS_D3D12
#include "renderer/d3d12/gpu_d3d12.h"
#endif

#include <algorithm>

#include <nvsdk_ngx.h>
#include <nvsdk_ngx_helpers.h>
#include <nvsdk_ngx_helpers_vk.h>
#include <nvsdk_ngx_vk.h>
#ifdef SBX_HAS_D3D12
#include <nvsdk_ngx_helpers_d3d.h>
#endif

#include <fmt/format.h>

#include <filesystem>
#include <string>
#include <vector>

namespace renderer {

namespace {

// NGX's project ID for a custom engine: any GUID-like string, ours alone.
constexpr char kProjectId[] = "5b1d6c2e-9a47-4f3e-8d21-7c0e4b9a6f13";
constexpr char kEngineVersion[] = "1.0";

std::string ResultText(NVSDK_NGX_Result result) {
  const wchar_t* text = GetNGXResultAsString(result);
  std::string out;
  for (; text && *text; text++) {
    out += *text < 0x80 ? char(*text) : '?';
  }
  return fmt::format("{} (0x{:08X})", out, uint32_t(result));
}

// NGX's logs go to the folder it's given.
std::wstring DataPath() {
  std::error_code error;
  std::filesystem::path path = std::filesystem::current_path(error);
  return error ? std::wstring(L".") : path.wstring();
}

class Dlss final : public Upscaler {
 public:
  explicit Dlss(gpu::Device* device) : device_(device), api_(device->caps().api) {}
  ~Dlss() override {
    if (!initialized_) {
      return;
    }
    device_->WaitIdle();
    if (api_ == gpu::Api::kVulkan) {
      if (feature_) {
        NVSDK_NGX_VULKAN_ReleaseFeature(feature_);
      }
      if (parameters_) {
        NVSDK_NGX_VULKAN_DestroyParameters(parameters_);
      }
      NVSDK_NGX_VULKAN_Shutdown1(vk_device_);
    }
#ifdef SBX_HAS_D3D12
    if (api_ == gpu::Api::kD3D12) {
      if (feature_) {
        NVSDK_NGX_D3D12_ReleaseFeature(feature_);
      }
      if (parameters_) {
        NVSDK_NGX_D3D12_DestroyParameters(parameters_);
      }
      NVSDK_NGX_D3D12_Shutdown1(d3d12_device_);
    }
#endif
  }

  const char* name() const override { return "NVIDIA DLSS"; }

  // NGX up and DLSS available on this GPU and driver.
  bool Init() {
    const std::wstring path = DataPath();
    NVSDK_NGX_Result result = NVSDK_NGX_Result_Fail;
    if (api_ == gpu::Api::kVulkan) {
      const DeviceContext& c = static_cast<gpu::vulkan::VulkanDevice*>(device_)->context();
      vk_device_ = c.device;
      result = NVSDK_NGX_VULKAN_Init_with_ProjectID(
          kProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM, kEngineVersion, path.c_str(), c.instance,
          c.physical_device, c.device, c.get_instance_proc_addr, vk::vkGetDeviceProcAddr);
      if (NVSDK_NGX_SUCCEED(result)) {
        initialized_ = true;
        result = NVSDK_NGX_VULKAN_GetCapabilityParameters(&parameters_);
      }
    }
#ifdef SBX_HAS_D3D12
    if (api_ == gpu::Api::kD3D12) {
      d3d12_device_ = static_cast<gpu::d3d12::D3D12Device*>(device_)->device();
      result = NVSDK_NGX_D3D12_Init_with_ProjectID(kProjectId, NVSDK_NGX_ENGINE_TYPE_CUSTOM,
                                                   kEngineVersion, path.c_str(), d3d12_device_);
      if (NVSDK_NGX_SUCCEED(result)) {
        initialized_ = true;
        result = NVSDK_NGX_D3D12_GetCapabilityParameters(&parameters_);
      }
    }
#endif
    if (NVSDK_NGX_FAILED(result) || !parameters_) {
      SBX_LOG_WARN("renderer: dlss: NGX didn't start on {}: {}", gpu::ApiName(api_),
                   ResultText(result));
      return false;
    }
    int available = 0, needs_driver = 0;
    unsigned int driver_major = 0, driver_minor = 0;
    NVSDK_NGX_Parameter_GetI(parameters_, NVSDK_NGX_Parameter_SuperSampling_Available, &available);
    NVSDK_NGX_Parameter_GetI(parameters_, NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver,
                             &needs_driver);
    if (needs_driver) {
      NVSDK_NGX_Parameter_GetUI(parameters_,
                                NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMajor,
                                &driver_major);
      NVSDK_NGX_Parameter_GetUI(parameters_,
                                NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMinor,
                                &driver_minor);
      SBX_LOG_WARN("renderer: dlss: needs NVIDIA driver {}.{} or newer", driver_major,
                   driver_minor);
      return false;
    }
    if (!available) {
      int code = 0;
      NVSDK_NGX_Parameter_GetI(parameters_, NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult,
                               &code);
      SBX_LOG_WARN("renderer: dlss: not available on this GPU: {}",
                   ResultText(NVSDK_NGX_Result(code)));
      return false;
    }
    return true;
  }

  bool Evaluate(gpu::CommandList* commands, const UpscalerFrame& f) override {
    if (failed_) {
      return false;
    }
    const bool remake = !feature_ || f.render.width != render_.width ||
                        f.render.height != render_.height ||
                        f.output_extent.width != output_.width ||
                        f.output_extent.height != output_.height ||
                        f.depth_inverted != depth_inverted_ || f.quality != quality_;
    void* native = commands->BeginNative();
    bool ok = true;
    if (remake) {
      ok = Create(native, f);
    }
    if (ok) {
      ok = Run(native, f, remake);
    }
    commands->EndNative();
    if (!ok) {
      failed_ = true;
    }
    return ok;
  }

 private:
  bool Create(void* native, const UpscalerFrame& f) {
    if (feature_) {
      device_->WaitIdle();
      if (api_ == gpu::Api::kVulkan) {
        NVSDK_NGX_VULKAN_ReleaseFeature(feature_);
      }
#ifdef SBX_HAS_D3D12
      if (api_ == gpu::Api::kD3D12) {
        NVSDK_NGX_D3D12_ReleaseFeature(feature_);
      }
#endif
      feature_ = nullptr;
    }
    NVSDK_NGX_DLSS_Create_Params create{};
    create.Feature.InWidth = f.render.width;
    create.Feature.InHeight = f.render.height;
    create.Feature.InTargetWidth = f.output_extent.width;
    create.Feature.InTargetHeight = f.output_extent.height;
    static constexpr NVSDK_NGX_PerfQuality_Value kQualities[5] = {
        NVSDK_NGX_PerfQuality_Value_DLAA, NVSDK_NGX_PerfQuality_Value_MaxQuality,
        NVSDK_NGX_PerfQuality_Value_Balanced, NVSDK_NGX_PerfQuality_Value_MaxPerf,
        NVSDK_NGX_PerfQuality_Value_UltraPerformance};
    static constexpr const char* kNames[5] = {"DLAA", "quality", "balanced", "performance",
                                              "ultra performance"};
    const uint32_t quality = std::min(f.quality, 4u);
    create.Feature.InPerfQualityValue = kQualities[quality];
    // HDR color (the 3D view, before the game's post), motion at the render
    // size without jitter, DLSS's own exposure.
    create.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR |
                                  NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
                                  NVSDK_NGX_DLSS_Feature_Flags_AutoExposure |
                                  (f.depth_inverted ? NVSDK_NGX_DLSS_Feature_Flags_DepthInverted
                                                    : 0);
    NVSDK_NGX_Result result = NVSDK_NGX_Result_Fail;
    if (api_ == gpu::Api::kVulkan) {
      result = NGX_VULKAN_CREATE_DLSS_EXT(static_cast<VkCommandBuffer>(native), 1, 1, &feature_,
                                          parameters_, &create);
    }
#ifdef SBX_HAS_D3D12
    if (api_ == gpu::Api::kD3D12) {
      result = NGX_D3D12_CREATE_DLSS_EXT(static_cast<ID3D12GraphicsCommandList*>(native), 1, 1,
                                         &feature_, parameters_, &create);
    }
#endif
    if (NVSDK_NGX_FAILED(result) || !feature_) {
      SBX_LOG_ERROR("renderer: dlss: couldn't make DLSS ({}) {}x{} to {}x{}: {}; off",
                    kNames[quality], f.render.width, f.render.height, f.output_extent.width,
                    f.output_extent.height, ResultText(result));
      feature_ = nullptr;
      return false;
    }
    render_ = f.render;
    output_ = f.output_extent;
    depth_inverted_ = f.depth_inverted;
    quality_ = f.quality;
    SBX_LOG_INFO("renderer: dlss: {} at {}x{} to {}x{}", kNames[quality], f.render.width,
                 f.render.height, f.output_extent.width, f.output_extent.height);
    return true;
  }

  bool Run(void* native, const UpscalerFrame& f, bool fresh) {
    NVSDK_NGX_Result result = NVSDK_NGX_Result_Fail;
    if (api_ == gpu::Api::kVulkan) {
      auto resource = [](const UpscalerFrame::Resource& r, gpu::Extent2D extent, bool write) {
        VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        return NVSDK_NGX_Create_ImageView_Resource_VK(
            gpu::vulkan::ViewOf(r.view), gpu::vulkan::ImageOf(r.texture), range,
            gpu::vulkan::ToVk(r.format), extent.width, extent.height, write);
      };
      NVSDK_NGX_Resource_VK color = resource(f.color, f.render, false);
      NVSDK_NGX_Resource_VK depth = resource(f.depth, f.render, false);
      NVSDK_NGX_Resource_VK motion = resource(f.motion, f.render, false);
      NVSDK_NGX_Resource_VK output = resource(f.output, f.output_extent, true);
      NVSDK_NGX_VK_DLSS_Eval_Params eval{};
      eval.Feature.pInColor = &color;
      eval.Feature.pInOutput = &output;
      eval.pInDepth = &depth;
      eval.pInMotionVectors = &motion;
      eval.InJitterOffsetX = f.jitter[0];
      eval.InJitterOffsetY = f.jitter[1];
      eval.InRenderSubrectDimensions = {f.render.width, f.render.height};
      eval.InReset = f.reset || fresh ? 1 : 0;
      eval.InMVScaleX = f.motion_scale[0];
      eval.InMVScaleY = f.motion_scale[1];
      result = NGX_VULKAN_EVALUATE_DLSS_EXT(static_cast<VkCommandBuffer>(native), feature_,
                                            parameters_, &eval);
    }
#ifdef SBX_HAS_D3D12
    if (api_ == gpu::Api::kD3D12) {
      auto resource = [](const UpscalerFrame::Resource& r) {
        return static_cast<gpu::d3d12::D3D12Texture*>(r.texture)->resource.Get();
      };
      NVSDK_NGX_D3D12_DLSS_Eval_Params eval{};
      eval.Feature.pInColor = resource(f.color);
      eval.Feature.pInOutput = resource(f.output);
      eval.pInDepth = resource(f.depth);
      eval.pInMotionVectors = resource(f.motion);
      eval.InJitterOffsetX = f.jitter[0];
      eval.InJitterOffsetY = f.jitter[1];
      eval.InRenderSubrectDimensions = {f.render.width, f.render.height};
      eval.InReset = f.reset || fresh ? 1 : 0;
      eval.InMVScaleX = f.motion_scale[0];
      eval.InMVScaleY = f.motion_scale[1];
      result = NGX_D3D12_EVALUATE_DLSS_EXT(static_cast<ID3D12GraphicsCommandList*>(native),
                                           feature_, parameters_, &eval);
    }
#endif
    if (NVSDK_NGX_FAILED(result)) {
      SBX_LOG_ERROR("renderer: dlss: failed: {}; off", ResultText(result));
      return false;
    }
    return true;
  }

  gpu::Device* device_;
  gpu::Api api_;
  bool initialized_ = false, failed_ = false;
  NVSDK_NGX_Parameter* parameters_ = nullptr;
  NVSDK_NGX_Handle* feature_ = nullptr;
  gpu::Extent2D render_{}, output_{};
  bool depth_inverted_ = false;
  uint32_t quality_ = 0;
  VkDevice vk_device_ = VK_NULL_HANDLE;
#ifdef SBX_HAS_D3D12
  ID3D12Device* d3d12_device_ = nullptr;
#endif
};

// NGX's lists of the Vulkan extensions it needs (its older query: the newer
// one needs an instance, and the instance's extensions come first).
struct VulkanExtensions {
  std::vector<const char*> instance, device;
  VulkanExtensions() {
    unsigned int instance_count = 0, device_count = 0;
    const char** instance_names = nullptr;
    const char** device_names = nullptr;
    const NVSDK_NGX_Result result = NVSDK_NGX_VULKAN_RequiredExtensions(
        &instance_count, &instance_names, &device_count, &device_names);
    if (NVSDK_NGX_FAILED(result)) {
      SBX_LOG_WARN("renderer: dlss: NGX gave no Vulkan extensions: {}", ResultText(result));
      return;
    }
    instance.assign(instance_names, instance_names + instance_count);
    device.assign(device_names, device_names + device_count);
  }
};

const VulkanExtensions& Extensions() {
  static const VulkanExtensions extensions;
  return extensions;
}

}  // namespace

std::unique_ptr<Upscaler> CreateDlss(gpu::Device* device) {
  auto dlss = std::make_unique<Dlss>(device);
  if (!dlss->Init()) {
    return nullptr;
  }
  return dlss;
}

std::vector<const char*> DlssVulkanInstanceExtensions() {
  return Extensions().instance;
}

std::vector<const char*> DlssVulkanDeviceExtensions() {
  return Extensions().device;
}

}  // namespace renderer
