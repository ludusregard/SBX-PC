// Vulkan, loaded at runtime through SDL: no Vulkan library at build time,
// only the headers.

#pragma once

// No prototypes (Vulkan is loaded at run time) and the beta extensions:
// every Vulkan include in the build agrees (cmake/thirdparty.cmake defines
// them for the whole engine too).
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#ifndef VK_ENABLE_BETA_EXTENSIONS
#define VK_ENABLE_BETA_EXTENSIONS
#endif
#include <vulkan/vulkan.h>

#define NATIVE_VK_GLOBAL_FUNCTIONS(X) \
  X(vkCreateInstance)                 \
  X(vkEnumerateInstanceVersion)       \
  X(vkEnumerateInstanceExtensionProperties)

#define NATIVE_VK_INSTANCE_FUNCTIONS(X)        \
  X(vkDestroyInstance)                         \
  X(vkEnumeratePhysicalDevices)                \
  X(vkGetPhysicalDeviceProperties)             \
  X(vkGetPhysicalDeviceQueueFamilyProperties)  \
  X(vkGetPhysicalDeviceSurfaceSupportKHR)      \
  X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) \
  X(vkGetPhysicalDeviceSurfaceFormatsKHR)      \
  X(vkGetPhysicalDeviceSurfacePresentModesKHR) \
  X(vkCreateDevice)                            \
  X(vkGetDeviceProcAddr)                       \
  X(vkDestroySurfaceKHR)                       \
  X(vkGetPhysicalDeviceFeatures2)              \
  X(vkGetPhysicalDeviceProperties2)            \
  X(vkGetPhysicalDeviceMemoryProperties)       \
  X(vkEnumerateDeviceExtensionProperties)

#define NATIVE_VK_DEVICE_FUNCTIONS(X)  \
  X(vkCreatePipelineCache)             \
  X(vkDestroyPipelineCache)            \
  X(vkGetPipelineCacheData)            \
  X(vkDestroyDevice)                   \
  X(vkGetDeviceQueue)                  \
  X(vkDeviceWaitIdle)                  \
  X(vkCreateSwapchainKHR)              \
  X(vkDestroySwapchainKHR)             \
  X(vkGetSwapchainImagesKHR)           \
  X(vkAcquireNextImageKHR)             \
  X(vkQueuePresentKHR)                 \
  X(vkQueueSubmit)                     \
  X(vkCreateCommandPool)               \
  X(vkDestroyCommandPool)              \
  X(vkAllocateCommandBuffers)          \
  X(vkResetCommandBuffer)              \
  X(vkBeginCommandBuffer)              \
  X(vkEndCommandBuffer)                \
  X(vkCmdPipelineBarrier)              \
  X(vkCmdClearColorImage)              \
  X(vkCmdClearDepthStencilImage)       \
  X(vkCmdResolveImage)                 \
  X(vkCmdPushConstants)                \
  X(vkCmdDraw)                         \
  X(vkCreateFence)                     \
  X(vkDestroyFence)                    \
  X(vkWaitForFences)                   \
  X(vkResetFences)                     \
  X(vkCreateSemaphore)                 \
  X(vkDestroySemaphore)                \
  X(vkCreateBuffer)                    \
  X(vkDestroyBuffer)                   \
  X(vkGetBufferMemoryRequirements)     \
  X(vkBindBufferMemory)                \
  X(vkCreateImage)                     \
  X(vkDestroyImage)                    \
  X(vkGetImageMemoryRequirements)      \
  X(vkBindImageMemory)                 \
  X(vkCreateImageView)                 \
  X(vkDestroyImageView)                \
  X(vkAllocateMemory)                  \
  X(vkFreeMemory)                      \
  X(vkMapMemory)                       \
  X(vkCreateSampler)                   \
  X(vkCreateDescriptorSetLayout)       \
  X(vkCreatePipelineLayout)            \
  X(vkCreateDescriptorPool)            \
  X(vkAllocateDescriptorSets)          \
  X(vkUpdateDescriptorSets)            \
  X(vkCreateShaderModule)              \
  X(vkCreateGraphicsPipelines)         \
  X(vkDestroyPipeline)                 \
  X(vkCmdBeginRendering)               \
  X(vkCmdEndRendering)                 \
  X(vkCmdBindPipeline)                 \
  X(vkCmdBindDescriptorSets)           \
  X(vkCmdBindIndexBuffer)              \
  X(vkCmdDrawIndexed)                  \
  X(vkCmdSetViewport)                  \
  X(vkCmdSetScissor)                   \
  X(vkCmdSetDepthBias)                 \
  X(vkCmdSetBlendConstants)            \
  X(vkCmdBlitImage)                    \
  X(vkCmdCopyBufferToImage)            \
  X(vkCmdCopyImageToBuffer)            \
  X(vkQueueWaitIdle)                   \
  X(vkResetCommandPool)                \
  X(vkResetDescriptorPool)             \
  X(vkCreateComputePipelines)          \
  X(vkDestroyShaderModule)             \
  X(vkCmdDispatch)                     \
  X(vkCmdDispatchIndirect)             \
  X(vkCmdFillBuffer)                   \
  X(vkCmdCopyImage)                    \
  X(vkCmdUpdateBuffer)                 \
  X(vkCmdCopyBuffer)                   \
  X(vkDestroyDescriptorSetLayout)      \
  X(vkDestroyPipelineLayout)           \
  X(vkDestroyDescriptorPool)           \
  X(vkDestroySampler)                  \
  X(vkCreateQueryPool)                 \
  X(vkDestroyQueryPool)                \
  X(vkCmdResetQueryPool)               \
  X(vkCmdWriteTimestamp)               \
  X(vkGetQueryPoolResults)

namespace renderer::vk {

#define NATIVE_VK_DECLARE(name) extern PFN_##name name;
NATIVE_VK_GLOBAL_FUNCTIONS(NATIVE_VK_DECLARE)
NATIVE_VK_INSTANCE_FUNCTIONS(NATIVE_VK_DECLARE)
NATIVE_VK_DEVICE_FUNCTIONS(NATIVE_VK_DECLARE)
#undef NATIVE_VK_DECLARE

// Each returns false and logs if a function is missing.
bool LoadGlobal(PFN_vkGetInstanceProcAddr get_instance_proc_addr);
bool LoadInstance(VkInstance instance);
bool LoadDevice(VkDevice device);

// For code that loads its own functions (the overlay's ImGui back-end).
PFN_vkGetInstanceProcAddr GetInstanceProcAddr();

}  // namespace renderer::vk
