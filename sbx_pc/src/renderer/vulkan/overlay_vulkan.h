// The overlay's Vulkan drawer: ImGui's Vulkan back-end, recording the shared
// overlay's panels (renderer/overlay.h) onto the swapchain image.

#pragma once

#include "renderer/overlay.h"
#include "renderer/vulkan/vulkan_functions.h"

namespace renderer::overlay::vulkan {

struct InitInfo {
  SDL_Window* window = nullptr;
  uint32_t api_version = 0;
  VkInstance instance = VK_NULL_HANDLE;
  VkPhysicalDevice physical_device = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  uint32_t queue_family = 0;
  VkQueue queue = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;  // the swapchain's
  uint32_t image_count = 2;               // the swapchain's
};

// Render thread, once the device and swapchain exist. On false the renderer
// carries on without the overlay.
bool Init(const InitInfo& info);
// Before the device goes (a renderer switch, or the end).
void Shutdown();

// Render thread, when the swapchain is made again.
void OnSwapchain(VkFormat format, uint32_t image_count);

// Render thread. `view` is in COLOR_ATTACHMENT_OPTIMAL.
void Draw(VkCommandBuffer commands, VkImageView view, VkExtent2D extent, const FrameInfo& frame);

}  // namespace renderer::overlay::vulkan
