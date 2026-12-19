// The Vulkan back end's device, swapchain and frame loop (presenter.h).

#include "renderer/hdr_present.h"
#include "renderer/presenter.h"
#include "renderer/upscaler.h"

#include "renderer/overlay.h"
#include "renderer/vulkan/device_context.h"
#include "renderer/vulkan/gpu_vulkan.h"
#include "renderer/vulkan/overlay_vulkan.h"
#include "renderer/vulkan/vulkan_functions.h"
#include "renderer/window.h"

#include "base/log.h"
#include "base/settings.h"

#include <SDL3/SDL_vulkan.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <format>

SBX_SETTING_DECLARE(bool, hdr);  // renderer/renderer.cpp

namespace renderer {
namespace {

constexpr uint32_t kMaxFramesInFlight = 2;

class VulkanPresenter final : public Presenter {
 public:
  explicit VulkanPresenter(bool validation) : validation_(validation) {}
  // A renderer switch (or the end): everything, the device's leftovers
  // (what the passes didn't release one by one) included.
  ~VulkanPresenter() override {
    if (device_) {
      vk::vkDeviceWaitIdle(device_);
      overlay::vulkan::Shutdown();
      hdr_overlay_.Shutdown();
      if (gpu_device_) {
        gpu_device_->DestroyLeftovers();
      }
      for (Frame& frame : frames_) {
        if (frame.done) {
          vk::vkDestroyFence(device_, frame.done, nullptr);
        }
        if (frame.image_ready) {
          vk::vkDestroySemaphore(device_, frame.image_ready, nullptr);
        }
        if (frame.pool) {
          vk::vkDestroyCommandPool(device_, frame.pool, nullptr);
        }
      }
      DestroySwapchain();
      gpu_device_.reset();
      vk::vkDestroyDevice(device_, nullptr);
    }
    if (surface_) {
      vk::vkDestroySurfaceKHR(instance_, surface_, nullptr);
    }
    if (instance_) {
      vk::vkDestroyInstance(instance_, nullptr);
    }
  }

  SDL_WindowFlags WindowFlags() const override { return SDL_WINDOW_VULKAN; }
  std::string OnWindowCreated(SDL_Window* window) override;
  bool Init(SDL_Window* window, uint32_t frames_in_flight) override;
  void InitOverlay() override;
  gpu::Device* device() override { return gpu_device_.get(); }
  gpu::Extent2D extent() const override {
    return {swapchain_extent_.width, swapchain_extent_.height};
  }
  bool hdr() const override { return hdr_; }
  gpu::CommandList* BeginFrame(uint32_t frame, bool serialize) override;
  bool EndFrame(uint32_t frame, gpu::Texture* shown, gpu::Extent2D shown_extent,
                gpu::CommandList* uploads, const overlay::FrameInfo& overlay_frame) override;
  void WaitIdle() override { vk::vkQueueWaitIdle(queue_); }
  bool device_lost() const override { return device_lost_; }

 private:
  bool CreateDevice();
  bool CreateSwapchain();
  void DestroySwapchain();
  // --hdr: VK_EXT_hdr_metadata, where the driver has it, when the settings
  // change.
  void UpdateHdrMetadata();

  bool validation_ = false;
  bool device_lost_ = false;
  uint64_t lost_submits_ = 0;
  SDL_Window* window_ = nullptr;
  VkInstance instance_ = VK_NULL_HANDLE;
  PFN_vkGetInstanceProcAddr get_instance_proc_addr_ = nullptr;
  VkSurfaceKHR surface_ = VK_NULL_HANDLE;
  VkPhysicalDevice physical_device_ = VK_NULL_HANDLE;
  VkDevice device_ = VK_NULL_HANDLE;
  uint32_t queue_family_ = 0;
  VkQueue queue_ = VK_NULL_HANDLE;

  VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
  VkFormat swapchain_format_ = VK_FORMAT_UNDEFINED;
  bool hdr_ = false;  // FP16 scRGB
  // --hdr: ImGui draws into the 8-bit layer (HdrOverlay).
  VkFormat OverlayFormat() const { return hdr_ ? VK_FORMAT_R8G8B8A8_UNORM : swapchain_format_; }
  HdrOverlay hdr_overlay_;
  bool hdr_metadata_extension_ = false;
  PFN_vkSetHdrMetadataEXT set_hdr_metadata_ = nullptr;
  HdrMetadata metadata_{};
  bool metadata_set_ = false;
  VkExtent2D swapchain_extent_{};
  std::vector<VkImage> swapchain_images_;
  std::vector<VkImageView> swapchain_views_;  // for the overlay's drawing
  std::vector<VkSemaphore> render_done_;  // one per swapchain image
  bool swapchain_stale_ = false;
  VSync vsync_ = VSync::kFast;  // the swapchain's present mode's

  struct Frame {
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer commands = VK_NULL_HANDLE;
    gpu::vulkan::VulkanCommandList list;  // wraps commands for the shared passes
    VkFence done = VK_NULL_HANDLE;
    VkSemaphore image_ready = VK_NULL_HANDLE;
  };
  std::array<Frame, kMaxFramesInFlight> frames_{};

  DeviceContext context_{};
  std::unique_ptr<gpu::vulkan::VulkanDevice> gpu_device_;
};

// Main thread: the Vulkan instance and the window's surface.
std::string VulkanPresenter::OnWindowCreated(SDL_Window* window) {
  auto finish = [](std::string error) { return error; };
  auto get_instance_proc_addr =
      reinterpret_cast<PFN_vkGetInstanceProcAddr>(SDL_Vulkan_GetVkGetInstanceProcAddr());
  if (!get_instance_proc_addr || !vk::LoadGlobal(get_instance_proc_addr)) {
    return finish(std::format("no Vulkan loader: {}", SDL_GetError()));
  }
  get_instance_proc_addr_ = get_instance_proc_addr;
  Uint32 extension_count = 0;
  const char* const* sdl_extensions = SDL_Vulkan_GetInstanceExtensions(&extension_count);
  std::vector<const char*> extensions(sdl_extensions, sdl_extensions + extension_count);
  // The upscalers' (upscaler.h), where the loader has them.
  {
    uint32_t count = 0;
    vk::vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> available(count);
    vk::vkEnumerateInstanceExtensionProperties(nullptr, &count, available.data());
    std::vector<const char*> wanted = UpscalerVulkanInstanceExtensions();
    wanted.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);  // --hdr
    for (const char* name : wanted) {
      const bool there = std::any_of(available.begin(), available.end(), [&](const auto& e) {
        return std::string_view(e.extensionName) == name;
      });
      const bool added = std::any_of(extensions.begin(), extensions.end(), [&](const char* e) {
        return std::string_view(e) == name;
      });
      if (there && !added) {
        extensions.push_back(name);
      }
    }
  }
  uint32_t api_version = VK_API_VERSION_1_1;
  vk::vkEnumerateInstanceVersion(&api_version);
  VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
  app.pApplicationName = "SBX PC";
  app.apiVersion = std::min<uint32_t>(api_version, VK_API_VERSION_1_3);
  const char* validation_layer = "VK_LAYER_KHRONOS_validation";
  VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
  info.pApplicationInfo = &app;
  info.enabledExtensionCount = uint32_t(extensions.size());
  info.ppEnabledExtensionNames = extensions.data();
  if (validation_) {
    info.enabledLayerCount = 1;
    info.ppEnabledLayerNames = &validation_layer;
  }
  VkResult result = vk::vkCreateInstance(&info, nullptr, &instance_);
  if (result == VK_ERROR_LAYER_NOT_PRESENT) {
    SBX_LOG_WARN("renderer: validation layer not installed, continuing without it");
    info.enabledLayerCount = 0;
    result = vk::vkCreateInstance(&info, nullptr, &instance_);
  }
  if (result != VK_SUCCESS) {
    return finish(std::format("vkCreateInstance: {}", int(result)));
  }
  if (!vk::LoadInstance(instance_)) {
    return finish("missing instance functions");
  }
  if (!SDL_Vulkan_CreateSurface(window, instance_, nullptr, &surface_)) {
    return finish(std::format("SDL_Vulkan_CreateSurface: {}", SDL_GetError()));
  }
  return {};
}

bool VulkanPresenter::CreateDevice() {
  uint32_t count = 0;
  vk::vkEnumeratePhysicalDevices(instance_, &count, nullptr);
  std::vector<VkPhysicalDevice> devices(count);
  vk::vkEnumeratePhysicalDevices(instance_, &count, devices.data());
  // A queue that draws and presents; discrete GPUs first.
  int best_score = -1;
  for (VkPhysicalDevice candidate : devices) {
    VkPhysicalDeviceProperties properties;
    vk::vkGetPhysicalDeviceProperties(candidate, &properties);
    uint32_t family_count = 0;
    vk::vkGetPhysicalDeviceQueueFamilyProperties(candidate, &family_count, nullptr);
    std::vector<VkQueueFamilyProperties> families(family_count);
    vk::vkGetPhysicalDeviceQueueFamilyProperties(candidate, &family_count, families.data());
    for (uint32_t i = 0; i < family_count; i++) {
      VkBool32 present = VK_FALSE;
      vk::vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface_, &present);
      if (!(families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) || !present) {
        continue;
      }
      int score = properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 2 : 1;
      if (score > best_score) {
        best_score = score;
        physical_device_ = candidate;
        queue_family_ = i;
      }
      break;
    }
  }
  if (!physical_device_) {
    SBX_LOG_ERROR("renderer: no GPU can draw to the window");
    return false;
  }
  VkPhysicalDeviceProperties properties;
  vk::vkGetPhysicalDeviceProperties(physical_device_, &properties);
  SBX_LOG_INFO("renderer: using {}", properties.deviceName);

  // Dynamic rendering is core in Vulkan 1.3.
  if (properties.apiVersion < VK_API_VERSION_1_3) {
    SBX_LOG_ERROR("renderer: needs Vulkan 1.3");
    return false;
  }

  // The optional features the shaders can use, where the GPU has them.
  VkPhysicalDeviceVulkan13Features supported13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
  VkPhysicalDeviceVulkan12Features supported12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
  supported13.pNext = &supported12;
  VkPhysicalDeviceFeatures2 supported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
  supported.pNext = &supported13;
  vk::vkGetPhysicalDeviceFeatures2(physical_device_, &supported);
  if (!supported13.dynamicRendering) {
    SBX_LOG_ERROR("renderer: needs dynamic rendering");
    return false;
  }
  VkPhysicalDeviceVulkan13Features enabled13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
  enabled13.dynamicRendering = VK_TRUE;
  enabled13.shaderDemoteToHelperInvocation = supported13.shaderDemoteToHelperInvocation;
  // Out-of-bounds image reads give 0 and writes are dropped, as in D3D:
  // CMAA2's kernels read and write past the image edges.
  enabled13.robustImageAccess = supported13.robustImageAccess;
  VkPhysicalDeviceVulkan12Features enabled12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
  enabled12.samplerMirrorClampToEdge = supported12.samplerMirrorClampToEdge;
  enabled13.pNext = &enabled12;
  VkPhysicalDeviceFeatures2 enabled{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
  enabled.pNext = &enabled13;
  enabled.features.shaderClipDistance = supported.features.shaderClipDistance;
  enabled.features.shaderCullDistance = supported.features.shaderCullDistance;
  enabled.features.fullDrawIndexUint32 = supported.features.fullDrawIndexUint32;
  enabled.features.independentBlend = supported.features.independentBlend;
  enabled.features.samplerAnisotropy = supported.features.samplerAnisotropy;
  enabled.features.imageCubeArray = supported.features.imageCubeArray;
  enabled.features.wideLines = supported.features.wideLines;

  float priority = 1.0f;
  VkDeviceQueueCreateInfo queue_info{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
  queue_info.queueFamilyIndex = queue_family_;
  queue_info.queueCount = 1;
  queue_info.pQueuePriorities = &priority;
  // Ours, then the upscalers' (upscaler.h) where the GPU has them, and the
  // features XeSS asks for. If the device can't be made with XeSS's, it's
  // made without them (XeSS then off on Vulkan).
  const VkPhysicalDeviceFeatures2 ours = enabled;
  const VkPhysicalDeviceVulkan13Features ours13 = enabled13;
  const VkPhysicalDeviceVulkan12Features ours12 = enabled12;
  // --hdr: the display's metadata, where the driver takes it.
  {
    uint32_t count = 0;
    vk::vkEnumerateDeviceExtensionProperties(physical_device_, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> available(count);
    vk::vkEnumerateDeviceExtensionProperties(physical_device_, nullptr, &count, available.data());
    hdr_metadata_extension_ =
        SBX_GET(hdr) && std::any_of(available.begin(), available.end(), [](const auto& e) {
          return std::string_view(e.extensionName) == VK_EXT_HDR_METADATA_EXTENSION_NAME;
        });
  }
  auto make = [&](bool upscalers) {
    std::vector<const char*> extensions = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    if (hdr_metadata_extension_) {
      extensions.push_back(VK_EXT_HDR_METADATA_EXTENSION_NAME);
    }
    enabled = ours;
    enabled13 = ours13;
    enabled12 = ours12;
    enabled.pNext = &enabled13;
    enabled13.pNext = &enabled12;
    if (upscalers) {
      uint32_t count = 0;
      vk::vkEnumerateDeviceExtensionProperties(physical_device_, nullptr, &count, nullptr);
      std::vector<VkExtensionProperties> available(count);
      vk::vkEnumerateDeviceExtensionProperties(physical_device_, nullptr, &count,
                                               available.data());
      for (const char* name : UpscalerVulkanDeviceExtensions(instance_, physical_device_)) {
        const bool there = std::any_of(available.begin(), available.end(), [&](const auto& e) {
          return std::string_view(e.extensionName) == name;
        });
        const bool added = std::any_of(extensions.begin(), extensions.end(),
                                       [&](const char* e) { return std::string_view(e) == name; });
        if (there && !added) {
          extensions.push_back(name);
        }
      }
      UpscalerVulkanDeviceFeatures(instance_, physical_device_, &enabled);
    }
    VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    info.pNext = &enabled;
    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &queue_info;
    info.enabledExtensionCount = uint32_t(extensions.size());
    info.ppEnabledExtensionNames = extensions.data();
    return vk::vkCreateDevice(physical_device_, &info, nullptr, &device_);
  };
  VkResult result = make(true);
  if (result != VK_SUCCESS) {
    SBX_LOG_WARN("renderer: vkCreateDevice with XeSS's extensions and features: {}; made "
                 "without them",
                 int(result));
    UpscalerVulkanWithoutXess();
    result = make(true);
  }
  if (result != VK_SUCCESS) {
    SBX_LOG_WARN("renderer: vkCreateDevice with DLSS's extensions: {}; made without them",
                 int(result));
    result = make(false);
  }
  if (result != VK_SUCCESS) {
    SBX_LOG_ERROR("renderer: vkCreateDevice: {}", int(result));
    return false;
  }
  if (!vk::LoadDevice(device_)) {
    return false;
  }
  if (hdr_metadata_extension_) {
    set_hdr_metadata_ = reinterpret_cast<PFN_vkSetHdrMetadataEXT>(
        get_instance_proc_addr_(instance_, "vkSetHdrMetadataEXT"));
  }
  vk::vkGetDeviceQueue(device_, queue_family_, 0, &queue_);

  context_.instance = instance_;
  context_.get_instance_proc_addr = get_instance_proc_addr_;
  context_.physical_device = physical_device_;
  context_.device = device_;
  context_.queue_family = queue_family_;
  context_.queue = queue_;
  context_.max_storage_buffer_range = properties.limits.maxStorageBufferRange;
  context_.min_uniform_buffer_offset_alignment =
      uint32_t(properties.limits.minUniformBufferOffsetAlignment);
  context_.clip_distance = enabled.features.shaderClipDistance;
  context_.cull_distance = enabled.features.shaderCullDistance;
  context_.demote_to_helper_invocation = enabled13.shaderDemoteToHelperInvocation;
  context_.sampler_anisotropy = enabled.features.samplerAnisotropy;
  context_.max_sampler_anisotropy = properties.limits.maxSamplerAnisotropy;
  context_.wide_lines = enabled.features.wideLines;
  context_.max_line_width = properties.limits.lineWidthRange[1];
  context_.vendor_id = properties.vendorID;
  context_.device_id = properties.deviceID;
  std::copy(std::begin(properties.pipelineCacheUUID), std::end(properties.pipelineCacheUUID),
            context_.pipeline_cache_uuid.begin());
  context_.sampler_mirror_clamp_to_edge = enabled12.samplerMirrorClampToEdge;

  for (Frame& frame : frames_) {
    VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool_info.queueFamilyIndex = queue_family_;
    vk::vkCreateCommandPool(device_, &pool_info, nullptr, &frame.pool);
    VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    alloc.commandPool = frame.pool;
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandBufferCount = 1;
    vk::vkAllocateCommandBuffers(device_, &alloc, &frame.commands);
    VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fence_info.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    vk::vkCreateFence(device_, &fence_info, nullptr, &frame.done);
    VkSemaphoreCreateInfo semaphore_info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    vk::vkCreateSemaphore(device_, &semaphore_info, nullptr, &frame.image_ready);
  }
  return true;
}

bool VulkanPresenter::CreateSwapchain() {
  VkSurfaceCapabilitiesKHR caps;
  vk::vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_device_, surface_, &caps);
  VkExtent2D extent = caps.currentExtent;
  if (extent.width == UINT32_MAX) {
    // The window system leaves the size to us (Wayland).
    gpu::Extent2D size = WindowSize();
    int width = int(size.width), height = int(size.height);
    SDL_GetWindowSizeInPixels(window_, &width, &height);
    extent = {std::clamp<uint32_t>(width, caps.minImageExtent.width, caps.maxImageExtent.width),
              std::clamp<uint32_t>(height, caps.minImageExtent.height,
                                   caps.maxImageExtent.height)};
  }
  if (extent.width == 0 || extent.height == 0) {
    return false;  // minimized
  }

  uint32_t count = 0;
  vk::vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device_, surface_, &count, nullptr);
  std::vector<VkSurfaceFormatKHR> formats(count);
  vk::vkGetPhysicalDeviceSurfaceFormatsKHR(physical_device_, surface_, &count, formats.data());
  VkSurfaceFormatKHR format = formats[0];
  for (const VkSurfaceFormatKHR& candidate : formats) {
    if (candidate.format == VK_FORMAT_B8G8R8A8_UNORM ||
        candidate.format == VK_FORMAT_R8G8B8A8_UNORM) {
      format = candidate;
      break;
    }
  }
  // --hdr: FP16 in scRGB, where the surface offers it.
  hdr_ = false;
  if (SBX_GET(hdr)) {
    for (const VkSurfaceFormatKHR& candidate : formats) {
      if (candidate.format == VK_FORMAT_R16G16B16A16_SFLOAT &&
          candidate.colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT) {
        format = candidate;
        hdr_ = true;
        break;
      }
    }
    static bool logged = false;
    if (!logged) {
      logged = true;
      if (hdr_) {
        SBX_LOG_INFO("renderer: Vulkan: HDR: an FP16 scRGB swapchain");
      } else {
        SBX_LOG_WARN("renderer: Vulkan: --hdr: the display offers no FP16 scRGB (is Windows' "
                     "HDR on?); SDR");
      }
    }
  }
  // --vsync: FIFO, mailbox (no wait, no tearing) or immediate. Each falls
  // back to the next available; FIFO always is.
  vk::vkGetPhysicalDeviceSurfacePresentModesKHR(physical_device_, surface_, &count, nullptr);
  std::vector<VkPresentModeKHR> modes(count);
  vk::vkGetPhysicalDeviceSurfacePresentModesKHR(physical_device_, surface_, &count, modes.data());
  vsync_ = VSyncMode();
  std::vector<VkPresentModeKHR> wanted_modes;
  if (vsync_ == VSync::kFast) {
    wanted_modes = {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR};
  } else if (vsync_ == VSync::kOff) {
    wanted_modes = {VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR};
  } else if (vsync_ == VSync::kAdaptive) {
    wanted_modes = {VK_PRESENT_MODE_FIFO_RELAXED_KHR};
  }
  VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
  for (VkPresentModeKHR wanted : wanted_modes) {
    if (std::find(modes.begin(), modes.end(), wanted) != modes.end()) {
      mode = wanted;
      break;
    }
  }

  VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
  info.surface = surface_;
  info.minImageCount = std::max(caps.minImageCount, VSyncBuffers(vsync_));
  if (caps.maxImageCount) {
    info.minImageCount = std::min(info.minImageCount, caps.maxImageCount);
  }
  info.imageFormat = format.format;
  info.imageColorSpace = format.colorSpace;
  info.imageExtent = extent;
  info.imageArrayLayers = 1;
  info.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
  info.preTransform = caps.currentTransform;
  info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
  info.presentMode = mode;
  info.clipped = VK_TRUE;
  info.oldSwapchain = swapchain_;
  VkSwapchainKHR swapchain;
  if (VkResult result = vk::vkCreateSwapchainKHR(device_, &info, nullptr, &swapchain);
      result != VK_SUCCESS) {
    SBX_LOG_ERROR("renderer: vkCreateSwapchainKHR: {}", int(result));
    return false;
  }
  DestroySwapchain();
  swapchain_ = swapchain;
  swapchain_format_ = format.format;
  swapchain_extent_ = extent;
  vk::vkGetSwapchainImagesKHR(device_, swapchain_, &count, nullptr);
  swapchain_images_.resize(count);
  vk::vkGetSwapchainImagesKHR(device_, swapchain_, &count, swapchain_images_.data());
  swapchain_views_.assign(count, VK_NULL_HANDLE);
  for (uint32_t i = 0; i < count; i++) {
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = swapchain_images_[i];
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = format.format;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vk::vkCreateImageView(device_, &view, nullptr, &swapchain_views_[i]);
  }
  overlay::vulkan::OnSwapchain(OverlayFormat(), count);
  metadata_set_ = false;
  UpdateHdrMetadata();
  render_done_.resize(count);
  for (VkSemaphore& semaphore : render_done_) {
    VkSemaphoreCreateInfo semaphore_info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    vk::vkCreateSemaphore(device_, &semaphore_info, nullptr, &semaphore);
  }
  swapchain_stale_ = false;
  SBX_LOG_INFO("renderer: swapchain {}x{}, {} images, present mode {}", extent.width,
               extent.height, count, int(mode));
  return true;
}

void VulkanPresenter::DestroySwapchain() {
  if (!swapchain_) {
    return;
  }
  vk::vkDeviceWaitIdle(device_);
  for (VkSemaphore semaphore : render_done_) {
    vk::vkDestroySemaphore(device_, semaphore, nullptr);
  }
  render_done_.clear();
  for (VkImageView view : swapchain_views_) {
    if (view) {
      vk::vkDestroyImageView(device_, view, nullptr);
    }
  }
  swapchain_views_.clear();
  swapchain_images_.clear();
  vk::vkDestroySwapchainKHR(device_, swapchain_, nullptr);
  swapchain_ = VK_NULL_HANDLE;
}

void VulkanPresenter::UpdateHdrMetadata() {
  if (!hdr_ || !set_hdr_metadata_ || !swapchain_) {
    return;
  }
  const HdrMetadata metadata = CurrentHdrMetadata(0.0f);
  if (metadata_set_ && metadata == metadata_) {
    return;
  }
  metadata_ = metadata;
  metadata_set_ = true;
  VkHdrMetadataEXT info{VK_STRUCTURE_TYPE_HDR_METADATA_EXT};
  info.displayPrimaryRed = {metadata.red[0], metadata.red[1]};
  info.displayPrimaryGreen = {metadata.green[0], metadata.green[1]};
  info.displayPrimaryBlue = {metadata.blue[0], metadata.blue[1]};
  info.whitePoint = {metadata.white[0], metadata.white[1]};
  info.maxLuminance = metadata.max_nits;
  info.minLuminance = metadata.min_nits;
  info.maxContentLightLevel = metadata.max_content;
  info.maxFrameAverageLightLevel = metadata.max_frame_average;
  set_hdr_metadata_(device_, 1, &swapchain_, &info);
}

bool VulkanPresenter::Init(SDL_Window* window, uint32_t frames_in_flight) {
  window_ = window;
  if (frames_in_flight > kMaxFramesInFlight) {
    SBX_LOG_ERROR("renderer: Vulkan: {} frames in flight, at most {}", frames_in_flight,
                  kMaxFramesInFlight);
    return false;
  }
  if (!CreateDevice() || !CreateSwapchain()) {
    return false;
  }
  gpu_device_ = std::make_unique<gpu::vulkan::VulkanDevice>(context_);
  return true;
}

void VulkanPresenter::InitOverlay() {
  overlay::vulkan::InitInfo overlay_info;
  overlay_info.window = window_;
  overlay_info.api_version = VK_API_VERSION_1_3;
  overlay_info.instance = instance_;
  overlay_info.physical_device = physical_device_;
  overlay_info.device = device_;
  overlay_info.queue_family = queue_family_;
  overlay_info.queue = queue_;
  overlay_info.format = OverlayFormat();
  overlay_info.image_count = uint32_t(swapchain_images_.size());
  overlay::vulkan::Init(overlay_info);
}

gpu::CommandList* VulkanPresenter::BeginFrame(uint32_t index, bool serialize) {
  Frame& frame = frames_[index];
  vk::vkWaitForFences(device_, 1, &frame.done, VK_TRUE, UINT64_MAX);
  if (serialize) {
    vk::vkQueueWaitIdle(queue_);
  }
  vk::vkResetCommandBuffer(frame.commands, 0);
  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  vk::vkBeginCommandBuffer(frame.commands, &begin);
  frame.list.set(frame.commands);
  return &frame.list;
}

bool VulkanPresenter::EndFrame(uint32_t index, gpu::Texture* shown, gpu::Extent2D shown_extent,
                               gpu::CommandList* uploads,
                               const overlay::FrameInfo& overlay_frame) {
  Frame& frame = frames_[index];
  VkCommandBuffer commands = frame.commands;
  VkExtent2D source{shown_extent.width, shown_extent.height};

  // Copy what's shown onto a swapchain image, if one can be had now.
  bool acquired = false;
  uint32_t image_index = 0;
  if (TakeWindowResized() || VSyncMode() != vsync_) {
    swapchain_stale_ = true;  // a new size or present mode
  }
  if ((!swapchain_stale_ && swapchain_) || CreateSwapchain()) {
    VkResult result = vk::vkAcquireNextImageKHR(device_, swapchain_, 100'000'000,
                                                frame.image_ready, VK_NULL_HANDLE, &image_index);
    if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) {
      acquired = true;
      swapchain_stale_ = result == VK_SUBOPTIMAL_KHR;  // present it, recreate next frame
    } else if (result == VK_ERROR_OUT_OF_DATE_KHR) {
      swapchain_stale_ = true;
    } else if (result != VK_TIMEOUT && result != VK_NOT_READY) {
      SBX_LOG_ERROR("renderer: vkAcquireNextImageKHR: {}", int(result));
    }
  }
  // --hdr: the overlay at the paper white, blended over the frame first.
  bool overlay_drawn = false;
  if (acquired && hdr_) {
    UpdateHdrMetadata();  // the settings may have changed
  }
  if (acquired && hdr_ && overlay::Visible() &&
      hdr_overlay_.Begin(gpu_device_.get(), &frame.list, shown, shown_extent,
                         {swapchain_extent_.width, swapchain_extent_.height})) {
    frame.list.BeginNative();
    overlay::vulkan::Draw(commands, gpu::vulkan::ViewOf(hdr_overlay_.layer_view()),
                          swapchain_extent_, overlay_frame);
    frame.list.EndNative();
    shown = hdr_overlay_.End(&frame.list, HdrPaperWhite());
    source = swapchain_extent_;
    overlay_drawn = true;
  }
  if (acquired) {
    VkImage image = swapchain_images_[image_index];
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vk::vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                             &barrier);
    // The frame keeps its shape: black bars where the window's differs (and
    // behind spanned displays' bezels).
    bool bars = false;
    std::vector<VkImageBlit> blits;
    std::vector<gpu::TextureBlit> pieces;
    if (overlay_drawn) {  // the window's size already
      gpu::TextureBlit& whole = pieces.emplace_back();
      whole.src_offsets[1] = whole.dst_offsets[1] = {int32_t(source.width),
                                                     int32_t(source.height), 1};
    } else {
      pieces = PresentBlits({source.width, source.height},
                            {swapchain_extent_.width, swapchain_extent_.height}, bars);
    }
    for (const gpu::TextureBlit& piece : pieces) {
      VkImageBlit& blit = blits.emplace_back();
      blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      for (int i = 0; i < 2; i++) {
        blit.srcOffsets[i] = {piece.src_offsets[i].x, piece.src_offsets[i].y,
                              piece.src_offsets[i].z};
        blit.dstOffsets[i] = {piece.dst_offsets[i].x, piece.dst_offsets[i].y,
                              piece.dst_offsets[i].z};
      }
    }
    if (bars) {
      VkClearColorValue black{{0.0f, 0.0f, 0.0f, 1.0f}};
      VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      vk::vkCmdClearColorImage(commands, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1,
                               &range);
      barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      barrier.oldLayout = barrier.newLayout;
      vk::vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT,
                               VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                               &barrier);
    }
    vk::vkCmdBlitImage(commands, gpu::vulkan::ImageOf(shown),
                       VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, uint32_t(blits.size()),
                       blits.data(), VK_FILTER_LINEAR);
    if (overlay::Visible() && !overlay_drawn && !hdr_ && swapchain_views_[image_index]) {
      // The overlay over the frame, at the window's resolution.
      barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      barrier.dstAccessMask =
          VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
      barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      barrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      vk::vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT,
                               VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0,
                               nullptr, 1, &barrier);
      overlay::vulkan::Draw(commands, swapchain_views_[image_index], swapchain_extent_,
                            overlay_frame);
      barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
      barrier.dstAccessMask = 0;
      barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
      barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
      vk::vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                               VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1,
                               &barrier);
    } else {
      barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      barrier.dstAccessMask = 0;
      barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
      vk::vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT,
                               VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1,
                               &barrier);
    }
  }
  FrameEnding(&frame.list);
  vk::vkEndCommandBuffer(commands);

  vk::vkResetFences(device_, 1, &frame.done);
  VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
  VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  if (acquired) {
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &frame.image_ready;
    submit.pWaitDstStageMask = &wait_stage;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &render_done_[image_index];
  }
  // Texture uploads first, then the frame.
  VkCommandBuffer command_buffers[2];
  submit.commandBufferCount = 0;
  if (uploads) {
    command_buffers[submit.commandBufferCount++] = gpu::vulkan::CommandsOf(uploads);
  }
  command_buffers[submit.commandBufferCount++] = commands;
  submit.pCommandBuffers = command_buffers;
  if (VkResult result = vk::vkQueueSubmit(queue_, 1, &submit, frame.done); result != VK_SUCCESS) {
    // The device lost: logged once (the renderer makes it again), not every frame.
    if (result == VK_ERROR_DEVICE_LOST) {
      if (!device_lost_) {
        SBX_LOG_ERROR("renderer: the GPU device was lost (vkQueueSubmit: VK_ERROR_DEVICE_LOST)");
      }
      device_lost_ = true;
      lost_submits_++;
    } else {
      SBX_LOG_ERROR("renderer: vkQueueSubmit: {}", int(result));
    }
  }
  if (acquired) {
    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &render_done_[image_index];
    present.swapchainCount = 1;
    present.pSwapchains = &swapchain_;
    present.pImageIndices = &image_index;
    VkResult result = vk::vkQueuePresentKHR(queue_, &present);
    if (result == VK_ERROR_DEVICE_LOST) {
      device_lost_ = true;
    }
    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
      swapchain_stale_ = true;
    }
    return true;
  }
  return false;
}

}  // namespace

std::unique_ptr<Presenter> MakeVulkanPresenter(bool validation) {
  return std::make_unique<VulkanPresenter>(validation);
}

}  // namespace renderer
