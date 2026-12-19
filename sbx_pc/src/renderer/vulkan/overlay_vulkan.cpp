#include "renderer/vulkan/overlay_vulkan.h"

#include "base/log.h"

#define IMGUI_IMPL_VULKAN_NO_PROTOTYPES
#include <imgui.h>
#include <imgui_impl_vulkan.h>

#include <algorithm>

namespace renderer::overlay::vulkan {
namespace {

bool g_ready = false;
VkFormat g_format = VK_FORMAT_UNDEFINED;
VkInstance g_instance = VK_NULL_HANDLE;

PFN_vkVoidFunction LoadVulkanFunction(const char* name, void*) {
  return vk::GetInstanceProcAddr()(g_instance, name);
}

void CheckResult(VkResult result) {
  if (result != VK_SUCCESS) {
    SBX_LOG_ERROR("renderer: overlay: Vulkan error {}", int(result));
  }
}

ImGui_ImplVulkan_PipelineInfo PipelineInfo() {
  ImGui_ImplVulkan_PipelineInfo info{};
  info.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
  info.PipelineRenderingCreateInfo = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
  info.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
  info.PipelineRenderingCreateInfo.pColorAttachmentFormats = &g_format;
  return info;
}

}  // namespace

bool Init(const InitInfo& info) {
  g_instance = info.instance;
  g_format = info.format;
  if (!BeginInit(info.window, Backend::kVulkan)) {
    return false;
  }
  if (!ImGui_ImplVulkan_LoadFunctions(info.api_version, LoadVulkanFunction)) {
    SBX_LOG_ERROR("renderer: overlay: Vulkan functions missing");
    EndInit(false);
    return false;
  }
  ImGui_ImplVulkan_InitInfo init{};
  init.ApiVersion = info.api_version;
  init.Instance = info.instance;
  init.PhysicalDevice = info.physical_device;
  init.Device = info.device;
  init.QueueFamily = info.queue_family;
  init.Queue = info.queue;
  // One set per texture: the font atlas and every achievement picture.
  init.DescriptorPoolSize = 256;
  // Its vertex buffers rotate over ImageCount frames: keep it above our
  // frames in flight, whatever the swapchain holds.
  init.MinImageCount = 2;
  init.ImageCount = std::max(info.image_count, 4u);
  init.UseDynamicRendering = true;
  init.PipelineInfoMain = PipelineInfo();
  init.CheckVkResultFn = CheckResult;
  if (!ImGui_ImplVulkan_Init(&init)) {
    SBX_LOG_ERROR("renderer: overlay: the Vulkan back-end didn't start");
    EndInit(false);
    return false;
  }
  g_ready = true;
  EndInit(true);
  return true;
}

void Shutdown() {
  if (!g_ready) {
    return;
  }
  EndBackend();
  ImGui_ImplVulkan_Shutdown();
  g_ready = false;
  g_format = VK_FORMAT_UNDEFINED;
}

void OnSwapchain(VkFormat format, uint32_t) {
  if (!g_ready || format == g_format) {
    return;
  }
  g_format = format;
  ImGui_ImplVulkan_PipelineInfo info = PipelineInfo();
  ImGui_ImplVulkan_CreateMainPipeline(&info);
}

void Draw(VkCommandBuffer commands, VkImageView view, VkExtent2D extent, const FrameInfo& frame) {
  if (!g_ready) {
    return;
  }
  ImDrawData* data = BuildFrame(frame, [] { ImGui_ImplVulkan_NewFrame(); });
  if (!data) {
    return;
  }
  VkRenderingAttachmentInfo attachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  attachment.imageView = view;
  attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingInfo rendering{VK_STRUCTURE_TYPE_RENDERING_INFO};
  rendering.renderArea = {{0, 0}, extent};
  rendering.layerCount = 1;
  rendering.colorAttachmentCount = 1;
  rendering.pColorAttachments = &attachment;
  vk::vkCmdBeginRendering(commands, &rendering);
  ImGui_ImplVulkan_RenderDrawData(data, commands);
  vk::vkCmdEndRendering(commands);
}

}  // namespace renderer::overlay::vulkan
