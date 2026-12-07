// AMD FSR upscaling through the FSR SDK's signed loader DLLs
// (thirdparty/fsr, SBX_HAS_FSR; Windows), loaded when first asked for:
// native anti-aliasing and upscaling, on Vulkan (FSR 3.1) and D3D12 (FSR 4 on
// the GPUs that have it, else 3.1). See upscaler.h and docs/renderer.md.
// amd_fidelityfx_loader_{vk,dx12}.dll and amd_fidelityfx_upscaler_{vk,dx12}.dll
// go next to the exe. The D3D12 parts are in upscaler_fsr_dx12.cpp: the SDK's
// Vulkan and D3D12 headers can't be included together.

#include "renderer/upscaler.h"

#include "base/log.h"
#include "renderer/vulkan/gpu_vulkan.h"
#include "renderer/upscaler_fsr_dx12.h"

#include <ffx_api.h>
#include <ffx_api_types.h>
#include <vk/ffx_api_vk.h>
#include <ffx_upscale.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace renderer {

namespace {

struct FfxLibrary {
  bool loaded = false;
  PfnFfxCreateContext CreateContext = nullptr;
  PfnFfxDestroyContext DestroyContext = nullptr;
  PfnFfxQuery Query = nullptr;
  PfnFfxDispatch Dispatch = nullptr;
};

// The API's loader, one per back end.
FfxLibrary& Library(gpu::Api api) {
  static FfxLibrary libraries[2];
  static bool tried[2] = {};
  const int i = api == gpu::Api::kVulkan ? 0 : 1;
  FfxLibrary& library = libraries[i];
  if (tried[i]) {
    return library;
  }
  tried[i] = true;
  const char* name = i == 0 ? "amd_fidelityfx_loader_vk.dll" : "amd_fidelityfx_loader_dx12.dll";
  void* module = LoadUpscalerLibrary(name);
  if (!module) {
    SBX_LOG_INFO("renderer: fsr: {} isn't next to the exe; FSR off on {}", name,
                 gpu::ApiName(api));
    return library;
  }
  library.CreateContext =
      reinterpret_cast<PfnFfxCreateContext>(UpscalerSymbol(module, "ffxCreateContext"));
  library.DestroyContext =
      reinterpret_cast<PfnFfxDestroyContext>(UpscalerSymbol(module, "ffxDestroyContext"));
  library.Query = reinterpret_cast<PfnFfxQuery>(UpscalerSymbol(module, "ffxQuery"));
  library.Dispatch = reinterpret_cast<PfnFfxDispatch>(UpscalerSymbol(module, "ffxDispatch"));
  library.loaded =
      library.CreateContext && library.DestroyContext && library.Query && library.Dispatch;
  if (!library.loaded) {
    SBX_LOG_WARN("renderer: fsr: {} is missing functions; FSR off", name);
  }
  return library;
}

const char* ResultText(ffxReturnCode_t result) {
  switch (result) {
    case FFX_API_RETURN_OK: return "ok";
    case FFX_API_RETURN_ERROR: return "error";
    case FFX_API_RETURN_ERROR_UNKNOWN_DESCTYPE: return "unknown description type";
    case FFX_API_RETURN_ERROR_RUNTIME_ERROR: return "runtime error";
    case FFX_API_RETURN_NO_PROVIDER: return "no provider (the upscaler DLL missing?)";
    case FFX_API_RETURN_ERROR_MEMORY: return "out of memory";
    case FFX_API_RETURN_ERROR_PARAMETER: return "invalid parameter";
    case FFX_API_RETURN_PROVIDER_NO_SUPPORT_NEW_DESCTYPE: return "provider too old";
    default: return "unknown";
  }
}

void Message(uint32_t type, const wchar_t* message) {
  std::string text;
  for (; message && *message; message++) {
    text += *message < 0x80 ? char(*message) : '?';
  }
  if (type == FFX_API_MESSAGE_TYPE_ERROR) {
    SBX_LOG_ERROR("renderer: fsr: {}", text);
  } else {
    SBX_LOG_WARN("renderer: fsr: {}", text);
  }
}

constexpr const char* kNames[5] = {"native AA", "quality", "balanced", "performance",
                                   "ultra performance"};

class Fsr final : public Upscaler {
 public:
  explicit Fsr(gpu::Device* device) : device_(device), api_(device->caps().api) {}
  ~Fsr() override { Release(); }

  const char* name() const override { return "AMD FSR"; }

  bool Init() { return Library(api_).loaded; }

  bool Evaluate(gpu::CommandList* commands, const UpscalerFrame& f) override {
    if (failed_) {
      return false;
    }
    const bool remake = !context_ || f.output_extent.width != output_.width ||
                        f.output_extent.height != output_.height ||
                        f.depth_inverted != depth_inverted_ || f.quality != quality_ ||
                        Infinite(f) != infinite_;
    if (remake && !Create(f)) {
      failed_ = true;
      return false;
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
  static bool Infinite(const UpscalerFrame& f) { return !std::isfinite(f.camera_far); }

  void Release() {
    if (context_) {
      device_->WaitIdle();
      Library(api_).DestroyContext(&context_, nullptr);
      context_ = nullptr;
    }
  }

  bool Create(const UpscalerFrame& f) {
    Release();
    FfxLibrary& library = Library(api_);
    ffxCreateContextDescUpscale create{};
    create.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    // HDR color, motion at the render size without jitter, its own exposure.
    create.flags = FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE | FFX_UPSCALE_ENABLE_AUTO_EXPOSURE |
                   (f.depth_inverted ? FFX_UPSCALE_ENABLE_DEPTH_INVERTED : 0u) |
                   (Infinite(f) ? FFX_UPSCALE_ENABLE_DEPTH_INFINITE : 0u);
    // Any render size up to the output's.
    create.maxRenderSize = {f.output_extent.width, f.output_extent.height};
    create.maxUpscaleSize = {f.output_extent.width, f.output_extent.height};
    create.fpMessage = Message;
    ffxReturnCode_t result = FFX_API_RETURN_ERROR;
    if (api_ == gpu::Api::kVulkan) {
      const DeviceContext& c = static_cast<gpu::vulkan::VulkanDevice*>(device_)->context();
      ffxCreateBackendVKDesc backend{};
      backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
      backend.deviceContext.vkDevice = c.device;
      backend.deviceContext.vkPhysicalDevice = c.physical_device;
      backend.deviceContext.vkDeviceProcAddr = vk::vkGetDeviceProcAddr;
      create.header.pNext = &backend.header;
      result = library.CreateContext(&context_, &create.header, nullptr);
    }
#ifdef SBX_HAS_D3D12
    if (api_ == gpu::Api::kD3D12) {
      result = fsr_dx12::CreateContext(library.CreateContext, &context_, create, device_);
    }
#endif
    const uint32_t quality = std::min(f.quality, 4u);
    if (result != FFX_API_RETURN_OK || !context_) {
      SBX_LOG_ERROR("renderer: fsr: couldn't make FSR ({}) to {}x{} on {}: {}; off",
                    kNames[quality], f.output_extent.width, f.output_extent.height,
                    gpu::ApiName(api_), ResultText(result));
      context_ = nullptr;
      return false;
    }
    output_ = f.output_extent;
    depth_inverted_ = f.depth_inverted;
    quality_ = f.quality;
    infinite_ = Infinite(f);
    ffxQueryGetProviderVersion version{};
    version.header.type = FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION;
    library.Query(&context_, &version.header);
    SBX_LOG_INFO("renderer: fsr: {} ({}) at {}x{} to {}x{}",
                 version.versionName ? version.versionName : "FSR", kNames[quality],
                 f.render.width, f.render.height, f.output_extent.width, f.output_extent.height);
    return true;
  }

  bool Run(void* native, const UpscalerFrame& f, bool fresh) {
    ffxDispatchDescUpscale run{};
    run.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    run.commandList = native;
    const uint32_t read = FFX_API_RESOURCE_STATE_PIXEL_COMPUTE_READ;
    const uint32_t write = FFX_API_RESOURCE_STATE_UNORDERED_ACCESS;
    if (api_ == gpu::Api::kVulkan) {
      auto resource = [](const UpscalerFrame::Resource& r, uint32_t state, bool storage) {
        FfxApiResourceDescription d{};
        d.type = FFX_API_RESOURCE_TYPE_TEXTURE2D;
        d.format = ffxApiGetSurfaceFormatVK(gpu::vulkan::ToVk(r.format));
        d.width = r.size.width;
        d.height = r.size.height;
        d.depth = 1;
        d.mipCount = 1;
        d.flags = FFX_API_RESOURCE_FLAGS_NONE;
        d.usage = storage ? FFX_API_RESOURCE_USAGE_UAV : FFX_API_RESOURCE_USAGE_READ_ONLY;
        return ffxApiGetResourceVK(reinterpret_cast<void*>(gpu::vulkan::ImageOf(r.texture)), d,
                                   state);
      };
      run.color = resource(f.color, read, false);
      run.depth = resource(f.depth, read, false);
      run.motionVectors = resource(f.motion, read, false);
      run.output = resource(f.output, write, true);
    }
#ifdef SBX_HAS_D3D12
    if (api_ == gpu::Api::kD3D12) {
      auto resource = [](const UpscalerFrame::Resource& r, uint32_t state) {
        return fsr_dx12::Resource(r.texture, state);
      };
      run.color = resource(f.color, read);
      run.depth = resource(f.depth, read);
      run.motionVectors = resource(f.motion, read);
      run.output = resource(f.output, write);
    }
#endif
    run.jitterOffset = {f.jitter[0], f.jitter[1]};
    run.motionVectorScale = {f.motion_scale[0], f.motion_scale[1]};
    run.renderSize = {f.render.width, f.render.height};
    run.upscaleSize = {f.output_extent.width, f.output_extent.height};
    run.enableSharpening = false;  // --cas does that
    run.frameTimeDelta = f.frame_ms;
    run.preExposure = 1.0f;
    run.reset = f.reset || fresh;
    run.cameraNear = f.camera_near;
    run.cameraFar = std::isfinite(f.camera_far) ? f.camera_far : 1e6f;
    run.cameraFovAngleVertical = f.fov_y;
    run.viewSpaceToMetersFactor = 1.0f;
    const ffxReturnCode_t result = Library(api_).Dispatch(&context_, &run.header);
    if (result != FFX_API_RETURN_OK) {
      SBX_LOG_ERROR("renderer: fsr: failed: {}; off", ResultText(result));
      return false;
    }
    return true;
  }

  gpu::Device* device_;
  gpu::Api api_;
  ffxContext context_ = nullptr;
  bool failed_ = false;
  gpu::Extent2D output_{};
  bool depth_inverted_ = false, infinite_ = false;
  uint32_t quality_ = 0;
};

}  // namespace

std::unique_ptr<Upscaler> CreateFsr(gpu::Device* device) {
  auto fsr = std::make_unique<Fsr>(device);
  if (!fsr->Init()) {
    return nullptr;
  }
  return fsr;
}

}  // namespace renderer
