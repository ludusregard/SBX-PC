// The GPU layer (renderer/gpu/gpu.h) on Vulkan, and how the Vulkan-only parts
// (the swapchain, the overlay's ImGui back-end) reach the handles.

#pragma once

#include <mutex>

#include "renderer/gpu/gpu.h"
#include "renderer/vulkan/device_context.h"
#include "renderer/vulkan/vulkan_functions.h"

namespace renderer::gpu::vulkan {

VkFormat ToVk(Format format);
Format FromVk(VkFormat format);
VkImageLayout ToVk(Layout layout);
VkImageAspectFlags AspectToVk(uint32_t aspect);
VkSampleCountFlagBits ToVk(SampleCount samples);

class VulkanBuffer final : public Buffer {
 public:
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  friend class VulkanDevice;
};

class VulkanTexture final : public Texture {
 public:
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;  // null: not ours (a swapchain image)
  friend class VulkanDevice;
  friend Texture* WrapImage(VkImage image, const TextureDesc& desc);
};

class VulkanTextureView final : public TextureView {
 public:
  VkImageView view = VK_NULL_HANDLE;
  friend class VulkanDevice;
};

class VulkanSampler final : public Sampler {
 public:
  VkSampler sampler = VK_NULL_HANDLE;
};

class VulkanShader final : public Shader {
 public:
  VkShaderModule module = VK_NULL_HANDLE;
  friend class VulkanDevice;
};

class VulkanBindingLayout final : public BindingLayout {
 public:
  VkDescriptorSetLayout layout = VK_NULL_HANDLE;
  friend class VulkanDevice;
};

class VulkanPipelineLayout final : public PipelineLayout {
 public:
  VkPipelineLayout layout = VK_NULL_HANDLE;
};

class VulkanPipeline final : public Pipeline {
 public:
  VkPipeline pipeline = VK_NULL_HANDLE;
  friend class VulkanDevice;
};

class VulkanBindingPool final : public BindingPool {
 public:
  VkDescriptorPool pool = VK_NULL_HANDLE;
};

class VulkanTimestampPool final : public TimestampPool {
 public:
  VkQueryPool pool = VK_NULL_HANDLE;
  uint64_t mask = ~0ull;  // the queue's valid timestamp bits
  friend class VulkanDevice;
};

// A BindingSet* is the VkDescriptorSet.
inline VkDescriptorSet ToVk(BindingSet* set) {
  return reinterpret_cast<VkDescriptorSet>(set);
}
inline BindingSet* FromVk(VkDescriptorSet set) {
  return reinterpret_cast<BindingSet*>(set);
}

inline VkImage ImageOf(Texture* texture) {
  return texture ? static_cast<VulkanTexture*>(texture)->image : VK_NULL_HANDLE;
}
inline VkImageView ViewOf(TextureView* view) {
  return view ? static_cast<VulkanTextureView*>(view)->view : VK_NULL_HANDLE;
}
inline VkBuffer BufferOf(Buffer* buffer) {
  return buffer ? static_cast<VulkanBuffer*>(buffer)->buffer : VK_NULL_HANDLE;
}
inline VkSampler SamplerOf(Sampler* sampler) {
  return sampler ? static_cast<VulkanSampler*>(sampler)->sampler : VK_NULL_HANDLE;
}
inline VkPipelineLayout LayoutOf(PipelineLayout* layout) {
  return layout ? static_cast<VulkanPipelineLayout*>(layout)->layout : VK_NULL_HANDLE;
}

// An image that isn't ours (a swapchain image) as a Texture, for copies and
// barriers; delete frees the wrapper, not the image.
Texture* WrapImage(VkImage image, const TextureDesc& desc);

// A frame's (or an upload's) command buffer as a CommandList. The renderer
// owns the buffer; set() points it at the one being recorded.
class VulkanCommandList final : public CommandList {
 public:
  VulkanCommandList() = default;
  explicit VulkanCommandList(VkCommandBuffer commands) : commands_(commands) {}
  void set(VkCommandBuffer commands) { commands_ = commands; }
  VkCommandBuffer commands() const { return commands_; }

  void Begin() override;
  void End() override;

  void BeginRendering(const RenderingDesc& desc) override;
  void EndRendering() override;
  void BindPipeline(Pipeline* pipeline) override;
  void BindSets(BindPoint point, PipelineLayout* layout, uint32_t first,
                std::span<BindingSet* const> sets,
                std::span<const uint32_t> dynamic_offsets) override;
  void PushConstants(PipelineLayout* layout, uint32_t stages, uint32_t offset, uint32_t size,
                     const void* data) override;
  void SetViewport(const Viewport& viewport) override;
  void SetScissor(const Rect2D& scissor) override;
  void SetDepthBias(float constant, float clamp, float slope) override;
  void SetBlendConstants(const float constants[4]) override;
  void BindIndexBuffer(Buffer* buffer, uint64_t offset, IndexType type) override;
  void Draw(uint32_t vertices, uint32_t instances, uint32_t first_vertex,
            uint32_t first_instance) override;
  void DrawIndexed(uint32_t indices, uint32_t instances, uint32_t first_index,
                   int32_t vertex_offset, uint32_t first_instance) override;
  void Dispatch(uint32_t x, uint32_t y, uint32_t z) override;
  void DispatchIndirect(Buffer* buffer, uint64_t offset) override;
  void Barrier(uint32_t src_sync, uint32_t dst_sync, std::span<const TextureBarrier> textures,
               uint32_t memory_src_access, uint32_t memory_dst_access) override;
  void CopyBufferToTexture(Buffer* buffer, Texture* texture, Layout layout,
                           std::span<const BufferTextureCopy> regions) override;
  void CopyTextureToBuffer(Texture* texture, Layout layout, Buffer* buffer,
                           std::span<const BufferTextureCopy> regions) override;
  void CopyTexture(Texture* src, Layout src_layout, Texture* dst, Layout dst_layout,
                   std::span<const TextureCopy> regions) override;
  void BlitTexture(Texture* src, Layout src_layout, Texture* dst, Layout dst_layout,
                   std::span<const TextureBlit> regions, Filter filter) override;
  void ResolveTexture(Texture* src, Layout src_layout, Texture* dst, Layout dst_layout,
                      const TextureSubresource& src_sub, const TextureSubresource& dst_sub,
                      Offset3D src_offset, Offset3D dst_offset, Extent3D extent) override;
  void ClearColorTexture(Texture* texture, Layout layout, const float color[4],
                         const ClearRange& range) override;
  void ClearDepthStencilTexture(Texture* texture, Layout layout, float depth, uint32_t stencil,
                                const ClearRange& range) override;
  void UpdateBuffer(Buffer* buffer, uint64_t offset, uint64_t size, const void* data) override;
  void CopyBuffer(Buffer* src, Buffer* dst, std::span<const BufferCopy> regions) override;
  void FillBuffer(Buffer* buffer, uint64_t offset, uint64_t size, uint32_t value) override;
  void ResetTimestamps(TimestampPool* pool, uint32_t first, uint32_t count) override;
  void WriteTimestamp(TimestampPool* pool, uint32_t index) override;
  void* BeginNative() override { return commands_; }
  void EndNative() override {}  // nothing bound is kept here

 private:
  VkCommandBuffer commands_ = VK_NULL_HANDLE;
  VkCommandPool pool_ = VK_NULL_HANDLE;  // CreateCommandList's own
  friend class VulkanDevice;
};

inline VkCommandBuffer CommandsOf(CommandList* commands) {
  return static_cast<VulkanCommandList*>(commands)->commands();
}

// Wraps the device renderer.cpp made (it owns the instance, device, queue
// and swapchain).
class VulkanDevice final : public Device {
 public:
  explicit VulkanDevice(const DeviceContext& context);
  ~VulkanDevice() override;

  const DeviceContext& context() const { return context_; }
  VkDevice device() const { return context_.device; }
  VkPipelineCache pipeline_cache() const { return pipeline_cache_; }

  Buffer* DoCreateBuffer(const BufferDesc& desc) override;
  Texture* DoCreateTexture(const TextureDesc& desc) override;
  TextureView* DoCreateView(Texture* texture, const TextureViewDesc& desc) override;
  Sampler* DoCreateSampler(const SamplerDesc& desc) override;
  Shader* DoCreateShader(uint32_t stage, const uint32_t* spirv, size_t words,
                       const char* name) override;
  BindingLayout* DoCreateBindingLayout(std::span<const BindingDesc> bindings) override;
  PipelineLayout* DoCreatePipelineLayout(std::span<BindingLayout* const> sets,
                                       const PushConstantRange& push) override;
  Pipeline* DoCreateGraphicsPipeline(const GraphicsPipelineDesc& desc) override;
  Pipeline* DoCreateComputePipeline(const ComputePipelineDesc& desc) override;
  BindingPool* DoCreateBindingPool(const BindingPoolDesc& desc) override;
  BindingSet* AllocateSet(BindingPool* pool, BindingLayout* layout) override;
  void ResetPool(BindingPool* pool) override;
  void WriteBindings(std::span<const BindingWrite> writes) override;

  void DoDestroy(Buffer* buffer) override;
  void DoDestroy(Texture* texture) override;
  void DoDestroy(TextureView* view) override;
  void DoDestroy(Sampler* sampler) override;
  void DoDestroy(Shader* shader) override;
  void DoDestroy(BindingLayout* layout) override;
  void DoDestroy(PipelineLayout* layout) override;
  void DoDestroy(Pipeline* pipeline) override;
  void DoDestroy(BindingPool* pool) override;

  bool LoadPipelineCache(const std::vector<uint8_t>& data) override;
  std::vector<uint8_t> PipelineCacheData() override;

  CommandList* DoCreateCommandList() override;
  void ResetCommandList(CommandList* commands) override;
  void DoDestroy(CommandList* commands) override;
  CommandList* BeginImmediate() override;
  void SubmitImmediate(CommandList* commands) override;
  void WaitIdle() override;

  TimestampPool* DoCreateTimestampPool(uint32_t count) override;
  void DoDestroy(TimestampPool* pool) override;
  bool ReadTimestamps(TimestampPool* pool, uint32_t first, uint32_t count,
                      uint64_t* ticks) override;

 private:
  uint32_t FindMemoryType(uint32_t type_bits, VkMemoryPropertyFlags wanted) const;

  DeviceContext context_;
  VkPhysicalDeviceMemoryProperties memory_properties_{};
  VkPipelineCache pipeline_cache_ = VK_NULL_HANDLE;
  // GPU timing: ns per tick (0: none) and the queue's valid bits.
  double timestamp_period_ = 0;
  uint32_t timestamp_bits_ = 0;
  std::mutex immediate_mutex_;
  VkCommandPool immediate_pool_ = VK_NULL_HANDLE;
  VulkanCommandList immediate_;
};

}  // namespace renderer::gpu::vulkan
