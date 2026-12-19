// The GPU layer on Vulkan (gpu_vulkan.h).

#include "renderer/vulkan/gpu_vulkan.h"

#include <algorithm>
#include <cstring>
#include <vector>

#include "base/log.h"

namespace renderer::gpu::vulkan {

// ---- Conversions ----

VkFormat ToVk(Format format) {
  switch (format) {
    case Format::kUndefined:
      return VK_FORMAT_UNDEFINED;
    case Format::kR8Unorm:
      return VK_FORMAT_R8_UNORM;
    case Format::kR8G8Unorm:
      return VK_FORMAT_R8G8_UNORM;
    case Format::kR8G8B8A8Unorm:
      return VK_FORMAT_R8G8B8A8_UNORM;
    case Format::kB8G8R8A8Unorm:
      return VK_FORMAT_B8G8R8A8_UNORM;
    case Format::kA2B10G10R10Unorm:
      return VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    case Format::kR16Unorm:
      return VK_FORMAT_R16_UNORM;
    case Format::kR16G16Unorm:
      return VK_FORMAT_R16G16_UNORM;
    case Format::kR16G16B16A16Unorm:
      return VK_FORMAT_R16G16B16A16_UNORM;
    case Format::kR16Float:
      return VK_FORMAT_R16_SFLOAT;
    case Format::kR16G16Float:
      return VK_FORMAT_R16G16_SFLOAT;
    case Format::kR16G16B16A16Float:
      return VK_FORMAT_R16G16B16A16_SFLOAT;
    case Format::kR32Float:
      return VK_FORMAT_R32_SFLOAT;
    case Format::kR32G32Float:
      return VK_FORMAT_R32G32_SFLOAT;
    case Format::kR32G32B32A32Float:
      return VK_FORMAT_R32G32B32A32_SFLOAT;
    case Format::kR32Uint:
      return VK_FORMAT_R32_UINT;
    case Format::kR32G32Uint:
      return VK_FORMAT_R32G32_UINT;
    case Format::kD32FloatS8Uint:
      return VK_FORMAT_D32_SFLOAT_S8_UINT;
    case Format::kBC1:
      return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
    case Format::kBC2:
      return VK_FORMAT_BC2_UNORM_BLOCK;
    case Format::kBC3:
      return VK_FORMAT_BC3_UNORM_BLOCK;
    case Format::kBC5:
      return VK_FORMAT_BC5_UNORM_BLOCK;
    case Format::kBC7:
      return VK_FORMAT_BC7_UNORM_BLOCK;
    case Format::kCount:
      break;
  }
  return VK_FORMAT_UNDEFINED;
}

Format FromVk(VkFormat format) {
  for (uint32_t i = 0; i < uint32_t(Format::kCount); i++) {
    if (ToVk(Format(i)) == format) {
      return Format(i);
    }
  }
  return Format::kUndefined;
}

VkImageLayout ToVk(Layout layout) {
  switch (layout) {
    case Layout::kUndefined:
      return VK_IMAGE_LAYOUT_UNDEFINED;
    case Layout::kGeneral:
      return VK_IMAGE_LAYOUT_GENERAL;
    case Layout::kColorTarget:
      return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    case Layout::kDepthTarget:
      return VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    case Layout::kDepthRead:
      return VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    case Layout::kShaderRead:
      return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    case Layout::kCopySource:
      return VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    case Layout::kCopyDest:
      return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    case Layout::kPresent:
      return VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
  }
  return VK_IMAGE_LAYOUT_UNDEFINED;
}

VkImageAspectFlags AspectToVk(uint32_t aspect) {
  VkImageAspectFlags out = 0;
  if (aspect & kAspectColor)
    out |= VK_IMAGE_ASPECT_COLOR_BIT;
  if (aspect & kAspectDepth)
    out |= VK_IMAGE_ASPECT_DEPTH_BIT;
  if (aspect & kAspectStencil)
    out |= VK_IMAGE_ASPECT_STENCIL_BIT;
  return out;
}

VkSampleCountFlagBits ToVk(SampleCount samples) {
  switch (samples) {
    case SampleCount::k1:
      return VK_SAMPLE_COUNT_1_BIT;
    case SampleCount::k2:
      return VK_SAMPLE_COUNT_2_BIT;
    case SampleCount::k4:
      return VK_SAMPLE_COUNT_4_BIT;
    case SampleCount::k8:
      return VK_SAMPLE_COUNT_8_BIT;
    case SampleCount::k16:
      return VK_SAMPLE_COUNT_16_BIT;
  }
  return VK_SAMPLE_COUNT_1_BIT;
}

namespace {

VkShaderStageFlags StagesToVk(uint32_t stages) {
  VkShaderStageFlags out = 0;
  if (stages & kStageVertex)
    out |= VK_SHADER_STAGE_VERTEX_BIT;
  if (stages & kStagePixel)
    out |= VK_SHADER_STAGE_FRAGMENT_BIT;
  if (stages & kStageCompute)
    out |= VK_SHADER_STAGE_COMPUTE_BIT;
  return out;
}

VkPipelineStageFlags SyncToVk(uint32_t sync) {
  VkPipelineStageFlags out = 0;
  if (sync & kSyncTop)
    out |= VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
  if (sync & kSyncDrawIndirect)
    out |= VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT;
  if (sync & kSyncVertexShader)
    out |= VK_PIPELINE_STAGE_VERTEX_SHADER_BIT;
  if (sync & kSyncPixelShader)
    out |= VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
  if (sync & kSyncColorOutput)
    out |= VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  if (sync & kSyncComputeShader)
    out |= VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  if (sync & kSyncTransfer)
    out |= VK_PIPELINE_STAGE_TRANSFER_BIT;
  if (sync & kSyncBottom)
    out |= VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
  if (sync & kSyncAll)
    out |= VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
  return out;
}

VkAccessFlags AccessToVk(uint32_t access) {
  VkAccessFlags out = 0;
  if (access & kAccessIndirectRead)
    out |= VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
  if (access & kAccessShaderRead)
    out |= VK_ACCESS_SHADER_READ_BIT;
  if (access & kAccessShaderWrite)
    out |= VK_ACCESS_SHADER_WRITE_BIT;
  if (access & kAccessColorRead)
    out |= VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
  if (access & kAccessColorWrite)
    out |= VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  if (access & kAccessTransferRead)
    out |= VK_ACCESS_TRANSFER_READ_BIT;
  if (access & kAccessTransferWrite)
    out |= VK_ACCESS_TRANSFER_WRITE_BIT;
  if (access & kAccessMemoryRead)
    out |= VK_ACCESS_MEMORY_READ_BIT;
  if (access & kAccessMemoryWrite)
    out |= VK_ACCESS_MEMORY_WRITE_BIT;
  return out;
}

VkDescriptorType BindingToVk(BindingType type) {
  switch (type) {
    case BindingType::kSampledTexture:
      return VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    case BindingType::kSampler:
      return VK_DESCRIPTOR_TYPE_SAMPLER;
    case BindingType::kCombinedTextureSampler:
      return VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    case BindingType::kStorageTexture:
      return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    case BindingType::kUniformBufferDynamic:
      return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    case BindingType::kStorageBuffer:
      return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
  }
  return VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
}

VkImageViewType ViewToVk(ViewType type) {
  switch (type) {
    case ViewType::k2D:
      return VK_IMAGE_VIEW_TYPE_2D;
    case ViewType::k2DArray:
      return VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    case ViewType::k3D:
      return VK_IMAGE_VIEW_TYPE_3D;
    case ViewType::kCube:
      return VK_IMAGE_VIEW_TYPE_CUBE;
  }
  return VK_IMAGE_VIEW_TYPE_2D;
}

VkComponentSwizzle SwizzleToVk(Swizzle swizzle) {
  switch (swizzle) {
    case Swizzle::kIdentity:
      return VK_COMPONENT_SWIZZLE_IDENTITY;
    case Swizzle::kZero:
      return VK_COMPONENT_SWIZZLE_ZERO;
    case Swizzle::kOne:
      return VK_COMPONENT_SWIZZLE_ONE;
    case Swizzle::kR:
      return VK_COMPONENT_SWIZZLE_R;
    case Swizzle::kG:
      return VK_COMPONENT_SWIZZLE_G;
    case Swizzle::kB:
      return VK_COMPONENT_SWIZZLE_B;
    case Swizzle::kA:
      return VK_COMPONENT_SWIZZLE_A;
  }
  return VK_COMPONENT_SWIZZLE_IDENTITY;
}

VkSamplerAddressMode AddressToVk(AddressMode mode) {
  switch (mode) {
    case AddressMode::kRepeat:
      return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    case AddressMode::kMirroredRepeat:
      return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case AddressMode::kClampToEdge:
      return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    case AddressMode::kClampToBorder:
      return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    case AddressMode::kMirrorClampToEdge:
      return VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE;
  }
  return VK_SAMPLER_ADDRESS_MODE_REPEAT;
}

VkBorderColor BorderToVk(BorderColor color) {
  switch (color) {
    case BorderColor::kTransparentBlack:
      return VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    case BorderColor::kOpaqueBlack:
      return VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
    case BorderColor::kOpaqueWhite:
      return VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
  }
  return VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
}

VkAttachmentLoadOp LoadToVk(LoadOp load) {
  switch (load) {
    case LoadOp::kLoad:
      return VK_ATTACHMENT_LOAD_OP_LOAD;
    case LoadOp::kClear:
      return VK_ATTACHMENT_LOAD_OP_CLEAR;
    case LoadOp::kDontCare:
      return VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  }
  return VK_ATTACHMENT_LOAD_OP_LOAD;
}

VkImageSubresourceLayers SubresourceToVk(const TextureSubresource& s) {
  return {AspectToVk(s.aspect), s.mip, s.base_layer, s.layers};
}

VkImageSubresourceRange RangeToVk(uint32_t aspect, uint32_t base_mip, uint32_t mips,
                                  uint32_t base_layer, uint32_t layers) {
  return {AspectToVk(aspect), base_mip, mips == UINT32_MAX ? VK_REMAINING_MIP_LEVELS : mips,
          base_layer, layers == UINT32_MAX ? VK_REMAINING_ARRAY_LAYERS : layers};
}

VkBufferImageCopy CopyToVk(const BufferTextureCopy& r) {
  VkBufferImageCopy out{};
  out.bufferOffset = r.buffer_offset;
  out.bufferRowLength = r.buffer_row_pixels;
  out.bufferImageHeight = r.buffer_image_rows;
  out.imageSubresource = SubresourceToVk(r.subresource);
  out.imageOffset = {r.offset.x, r.offset.y, r.offset.z};
  out.imageExtent = {r.extent.width, r.extent.height, r.extent.depth};
  return out;
}

// Specialization constants as one VkSpecializationInfo (4 bytes each).
struct SpecializationData {
  std::vector<VkSpecializationMapEntry> entries;
  std::vector<uint32_t> values;
  VkSpecializationInfo info{};
  const VkSpecializationInfo* Make(std::span<const Specialization> constants) {
    if (constants.empty()) {
      return nullptr;
    }
    entries.clear();
    values.clear();
    for (const Specialization& c : constants) {
      entries.push_back({c.id, uint32_t(values.size() * 4), 4});
      values.push_back(c.value);
    }
    info = {uint32_t(entries.size()), entries.data(), values.size() * 4, values.data()};
    return &info;
  }
};

}  // namespace

Texture* WrapImage(VkImage image, const TextureDesc& desc) {
  auto* texture = new VulkanTexture;
  texture->image = image;
  texture->desc_ = desc;
  return texture;
}

// ---- Commands ----

void VulkanCommandList::Begin() {
  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  vk::vkBeginCommandBuffer(commands_, &begin);
}

void VulkanCommandList::End() {
  vk::vkEndCommandBuffer(commands_);
}

void VulkanCommandList::BeginRendering(const RenderingDesc& desc) {
  VkRenderingAttachmentInfo colors[kMaxColorTargets];
  for (uint32_t i = 0; i < desc.color_count; i++) {
    const ColorAttachment& c = desc.colors[i];
    VkRenderingAttachmentInfo& a = colors[i];
    a = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    a.imageView = ViewOf(c.view);
    a.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    a.loadOp = LoadToVk(c.load);
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    if (c.clear_is_uint) {
      std::memcpy(a.clearValue.color.uint32, c.clear_uint, sizeof(c.clear_uint));
    } else {
      std::memcpy(a.clearValue.color.float32, c.clear, sizeof(c.clear));
    }
  }
  VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
  info.renderArea = {{desc.area.offset.x, desc.area.offset.y},
                     {desc.area.extent.width, desc.area.extent.height}};
  info.layerCount = 1;
  info.colorAttachmentCount = desc.color_count;
  info.pColorAttachments = desc.color_count ? colors : nullptr;
  if (desc.depth.view) {
    depth.imageView = ViewOf(desc.depth.view);
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth.loadOp = LoadToVk(desc.depth.load);
    depth.storeOp =
        desc.depth.store ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth.clearValue.depthStencil = {desc.depth.clear_depth, desc.depth.clear_stencil};
    info.pDepthAttachment = &depth;
    info.pStencilAttachment = &depth;
  }
  vk::vkCmdBeginRendering(commands_, &info);
}

void VulkanCommandList::EndRendering() {
  vk::vkCmdEndRendering(commands_);
}

void VulkanCommandList::BindPipeline(Pipeline* pipeline) {
  auto* p = static_cast<VulkanPipeline*>(pipeline);
  vk::vkCmdBindPipeline(
      commands_, p->compute() ? VK_PIPELINE_BIND_POINT_COMPUTE : VK_PIPELINE_BIND_POINT_GRAPHICS,
      p->pipeline);
}

void VulkanCommandList::BindSets(BindPoint point, PipelineLayout* layout, uint32_t first,
                                 std::span<BindingSet* const> sets,
                                 std::span<const uint32_t> dynamic_offsets) {
  VkDescriptorSet vk_sets[8];
  const uint32_t count = uint32_t(std::min<size_t>(sets.size(), 8));
  for (uint32_t i = 0; i < count; i++) {
    vk_sets[i] = ToVk(sets[i]);
  }
  vk::vkCmdBindDescriptorSets(commands_,
                              point == BindPoint::kCompute ? VK_PIPELINE_BIND_POINT_COMPUTE
                                                           : VK_PIPELINE_BIND_POINT_GRAPHICS,
                              LayoutOf(layout), first, count, vk_sets,
                              uint32_t(dynamic_offsets.size()),
                              dynamic_offsets.empty() ? nullptr : dynamic_offsets.data());
}

void VulkanCommandList::PushConstants(PipelineLayout* layout, uint32_t stages, uint32_t offset,
                                      uint32_t size, const void* data) {
  vk::vkCmdPushConstants(commands_, LayoutOf(layout), StagesToVk(stages), offset, size, data);
}

void VulkanCommandList::SetViewport(const Viewport& v) {
  VkViewport viewport{v.x, v.y, v.width, v.height, v.min_depth, v.max_depth};
  vk::vkCmdSetViewport(commands_, 0, 1, &viewport);
}

void VulkanCommandList::SetScissor(const Rect2D& s) {
  VkRect2D scissor{{s.offset.x, s.offset.y}, {s.extent.width, s.extent.height}};
  vk::vkCmdSetScissor(commands_, 0, 1, &scissor);
}

void VulkanCommandList::SetDepthBias(float constant, float clamp, float slope) {
  vk::vkCmdSetDepthBias(commands_, constant, clamp, slope);
}

void VulkanCommandList::SetBlendConstants(const float constants[4]) {
  vk::vkCmdSetBlendConstants(commands_, constants);
}

void VulkanCommandList::BindIndexBuffer(Buffer* buffer, uint64_t offset, IndexType type) {
  vk::vkCmdBindIndexBuffer(
      commands_, BufferOf(buffer), offset,
      type == IndexType::kUint16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
}

void VulkanCommandList::Draw(uint32_t vertices, uint32_t instances, uint32_t first_vertex,
                             uint32_t first_instance) {
  vk::vkCmdDraw(commands_, vertices, instances, first_vertex, first_instance);
}

void VulkanCommandList::DrawIndexed(uint32_t indices, uint32_t instances, uint32_t first_index,
                                    int32_t vertex_offset, uint32_t first_instance) {
  vk::vkCmdDrawIndexed(commands_, indices, instances, first_index, vertex_offset, first_instance);
}

void VulkanCommandList::Dispatch(uint32_t x, uint32_t y, uint32_t z) {
  vk::vkCmdDispatch(commands_, x, y, z);
}

void VulkanCommandList::DispatchIndirect(Buffer* buffer, uint64_t offset) {
  vk::vkCmdDispatchIndirect(commands_, BufferOf(buffer), offset);
}

void VulkanCommandList::Barrier(uint32_t src_sync, uint32_t dst_sync,
                                std::span<const TextureBarrier> textures,
                                uint32_t memory_src_access, uint32_t memory_dst_access) {
  std::vector<VkImageMemoryBarrier> barriers;
  barriers.reserve(textures.size());
  for (const TextureBarrier& t : textures) {
    VkImageMemoryBarrier& b = barriers.emplace_back();
    b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = AccessToVk(t.src_access);
    b.dstAccessMask = AccessToVk(t.dst_access);
    b.oldLayout = ToVk(t.old_layout);
    b.newLayout = ToVk(t.new_layout);
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = ImageOf(t.texture);
    b.subresourceRange = RangeToVk(t.aspect, t.base_mip, t.mips, t.base_layer, t.layers);
  }
  VkMemoryBarrier memory{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  memory.srcAccessMask = AccessToVk(memory_src_access);
  memory.dstAccessMask = AccessToVk(memory_dst_access);
  const bool has_memory = memory_src_access || memory_dst_access;
  vk::vkCmdPipelineBarrier(commands_, SyncToVk(src_sync), SyncToVk(dst_sync), 0, has_memory ? 1 : 0,
                           has_memory ? &memory : nullptr, 0, nullptr, uint32_t(barriers.size()),
                           barriers.empty() ? nullptr : barriers.data());
}

void VulkanCommandList::CopyBufferToTexture(Buffer* buffer, Texture* texture, Layout layout,
                                            std::span<const BufferTextureCopy> regions) {
  std::vector<VkBufferImageCopy> copies;
  copies.reserve(regions.size());
  for (const BufferTextureCopy& r : regions) {
    copies.push_back(CopyToVk(r));
  }
  vk::vkCmdCopyBufferToImage(commands_, BufferOf(buffer), ImageOf(texture), ToVk(layout),
                             uint32_t(copies.size()), copies.data());
}

void VulkanCommandList::CopyTextureToBuffer(Texture* texture, Layout layout, Buffer* buffer,
                                            std::span<const BufferTextureCopy> regions) {
  std::vector<VkBufferImageCopy> copies;
  copies.reserve(regions.size());
  for (const BufferTextureCopy& r : regions) {
    copies.push_back(CopyToVk(r));
  }
  vk::vkCmdCopyImageToBuffer(commands_, ImageOf(texture), ToVk(layout), BufferOf(buffer),
                             uint32_t(copies.size()), copies.data());
}

void VulkanCommandList::CopyTexture(Texture* src, Layout src_layout, Texture* dst,
                                    Layout dst_layout, std::span<const TextureCopy> regions) {
  std::vector<VkImageCopy> copies;
  copies.reserve(regions.size());
  for (const TextureCopy& r : regions) {
    VkImageCopy& c = copies.emplace_back();
    c.srcSubresource = SubresourceToVk(r.src);
    c.dstSubresource = SubresourceToVk(r.dst);
    c.srcOffset = {r.src_offset.x, r.src_offset.y, r.src_offset.z};
    c.dstOffset = {r.dst_offset.x, r.dst_offset.y, r.dst_offset.z};
    c.extent = {r.extent.width, r.extent.height, r.extent.depth};
  }
  vk::vkCmdCopyImage(commands_, ImageOf(src), ToVk(src_layout), ImageOf(dst), ToVk(dst_layout),
                     uint32_t(copies.size()), copies.data());
}

void VulkanCommandList::BlitTexture(Texture* src, Layout src_layout, Texture* dst,
                                    Layout dst_layout, std::span<const TextureBlit> regions,
                                    Filter filter) {
  std::vector<VkImageBlit> blits;
  blits.reserve(regions.size());
  for (const TextureBlit& r : regions) {
    VkImageBlit& b = blits.emplace_back();
    b.srcSubresource = SubresourceToVk(r.src);
    b.dstSubresource = SubresourceToVk(r.dst);
    for (int i = 0; i < 2; i++) {
      b.srcOffsets[i] = {r.src_offsets[i].x, r.src_offsets[i].y, r.src_offsets[i].z};
      b.dstOffsets[i] = {r.dst_offsets[i].x, r.dst_offsets[i].y, r.dst_offsets[i].z};
    }
  }
  vk::vkCmdBlitImage(commands_, ImageOf(src), ToVk(src_layout), ImageOf(dst), ToVk(dst_layout),
                     uint32_t(blits.size()), blits.data(),
                     filter == Filter::kLinear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST);
}

void VulkanCommandList::ResolveTexture(Texture* src, Layout src_layout, Texture* dst,
                                       Layout dst_layout, const TextureSubresource& src_sub,
                                       const TextureSubresource& dst_sub, Offset3D src_offset,
                                       Offset3D dst_offset, Extent3D extent) {
  VkImageResolve region{};
  region.srcSubresource = SubresourceToVk(src_sub);
  region.dstSubresource = SubresourceToVk(dst_sub);
  region.srcOffset = {src_offset.x, src_offset.y, src_offset.z};
  region.dstOffset = {dst_offset.x, dst_offset.y, dst_offset.z};
  region.extent = {extent.width, extent.height, extent.depth};
  vk::vkCmdResolveImage(commands_, ImageOf(src), ToVk(src_layout), ImageOf(dst), ToVk(dst_layout),
                        1, &region);
}

void VulkanCommandList::ClearColorTexture(Texture* texture, Layout layout, const float color[4],
                                          const ClearRange& range) {
  VkClearColorValue value;
  std::memcpy(value.float32, color, sizeof(value.float32));
  VkImageSubresourceRange r =
      RangeToVk(range.aspect, range.base_mip, range.mips, range.base_layer, range.layers);
  vk::vkCmdClearColorImage(commands_, ImageOf(texture), ToVk(layout), &value, 1, &r);
}

void VulkanCommandList::ClearDepthStencilTexture(Texture* texture, Layout layout, float depth,
                                                 uint32_t stencil, const ClearRange& range) {
  VkClearDepthStencilValue value{depth, stencil};
  VkImageSubresourceRange r =
      RangeToVk(range.aspect, range.base_mip, range.mips, range.base_layer, range.layers);
  vk::vkCmdClearDepthStencilImage(commands_, ImageOf(texture), ToVk(layout), &value, 1, &r);
}

void VulkanCommandList::UpdateBuffer(Buffer* buffer, uint64_t offset, uint64_t size,
                                     const void* data) {
  vk::vkCmdUpdateBuffer(commands_, BufferOf(buffer), offset, size, data);
}

void VulkanCommandList::CopyBuffer(Buffer* src, Buffer* dst, std::span<const BufferCopy> regions) {
  if (regions.empty()) {
    return;
  }
  std::vector<VkBufferCopy> copies;
  copies.reserve(regions.size());
  for (const BufferCopy& region : regions) {
    copies.push_back({region.src_offset, region.dst_offset, region.size});
  }
  vk::vkCmdCopyBuffer(commands_, BufferOf(src), BufferOf(dst), uint32_t(copies.size()),
                      copies.data());
}

void VulkanCommandList::FillBuffer(Buffer* buffer, uint64_t offset, uint64_t size, uint32_t value) {
  vk::vkCmdFillBuffer(commands_, BufferOf(buffer), offset,
                      size == UINT64_MAX ? VK_WHOLE_SIZE : size, value);
}

// ---- The device ----

void VulkanCommandList::ResetTimestamps(TimestampPool* pool, uint32_t first, uint32_t count) {
  vk::vkCmdResetQueryPool(commands_, static_cast<VulkanTimestampPool*>(pool)->pool, first, count);
}

void VulkanCommandList::WriteTimestamp(TimestampPool* pool, uint32_t index) {
  vk::vkCmdWriteTimestamp(commands_, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                          static_cast<VulkanTimestampPool*>(pool)->pool, index);
}

VulkanDevice::VulkanDevice(const DeviceContext& context) : context_(context) {
  vk::vkGetPhysicalDeviceMemoryProperties(context.physical_device, &memory_properties_);
  VkPhysicalDeviceProperties properties;
  vk::vkGetPhysicalDeviceProperties(context.physical_device, &properties);
  caps_.api = Api::kVulkan;
  caps_.adapter_name = properties.deviceName;
  caps_.vendor_id = context.vendor_id;
  caps_.device_id = context.device_id;
  caps_.max_storage_buffer_range = context.max_storage_buffer_range;
  caps_.min_uniform_buffer_offset_alignment = context.min_uniform_buffer_offset_alignment;
  caps_.clip_distance = context.clip_distance;
  caps_.cull_distance = context.cull_distance;
  caps_.demote_to_helper_invocation = context.demote_to_helper_invocation;
  caps_.sampler_anisotropy = context.sampler_anisotropy;
  caps_.sampler_mirror_clamp_to_edge = context.sampler_mirror_clamp_to_edge;
  caps_.max_sampler_anisotropy = context.max_sampler_anisotropy;
  caps_.wide_lines = context.wide_lines;
  caps_.max_line_width = context.max_line_width;
  caps_.triangle_fans = true;
  {
    const VkPhysicalDeviceLimits& l = properties.limits;
    const VkSampleCountFlags counts =
        l.framebufferColorSampleCounts & l.framebufferDepthSampleCounts &
        l.framebufferStencilSampleCounts & l.sampledImageColorSampleCounts &
        l.sampledImageIntegerSampleCounts & l.sampledImageDepthSampleCounts;
    caps_.max_samples = (counts & VK_SAMPLE_COUNT_16_BIT)  ? 16
                        : (counts & VK_SAMPLE_COUNT_8_BIT) ? 8
                        : (counts & VK_SAMPLE_COUNT_4_BIT) ? 4
                        : (counts & VK_SAMPLE_COUNT_2_BIT) ? 2
                                                           : 1;
  }
  VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  pool_info.queueFamilyIndex = context.queue_family;
  vk::vkCreateCommandPool(context.device, &pool_info, nullptr, &immediate_pool_);
  // GPU timing, where the queue's family keeps timestamps.
  uint32_t families = 0;
  vk::vkGetPhysicalDeviceQueueFamilyProperties(context.physical_device, &families, nullptr);
  std::vector<VkQueueFamilyProperties> family_properties(families);
  vk::vkGetPhysicalDeviceQueueFamilyProperties(context.physical_device, &families,
                                               family_properties.data());
  if (context.queue_family < families && properties.limits.timestampPeriod > 0) {
    timestamp_bits_ = family_properties[context.queue_family].timestampValidBits;
    timestamp_period_ = timestamp_bits_ ? double(properties.limits.timestampPeriod) : 0.0;
  }
}

VulkanDevice::~VulkanDevice() {
  if (immediate_pool_) {
    vk::vkDestroyCommandPool(context_.device, immediate_pool_, nullptr);
  }
  if (pipeline_cache_) {
    vk::vkDestroyPipelineCache(context_.device, pipeline_cache_, nullptr);
  }
}

uint32_t VulkanDevice::FindMemoryType(uint32_t type_bits, VkMemoryPropertyFlags wanted) const {
  for (uint32_t i = 0; i < memory_properties_.memoryTypeCount; i++) {
    if ((type_bits & (1u << i)) &&
        (memory_properties_.memoryTypes[i].propertyFlags & wanted) == wanted) {
      return i;
    }
  }
  return UINT32_MAX;
}

Buffer* VulkanDevice::DoCreateBuffer(const BufferDesc& desc) {
  VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  info.size = desc.size;
  if (desc.usage & kBufferUniform)
    info.usage |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
  if (desc.usage & kBufferStorage)
    info.usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
  if (desc.usage & kBufferIndex)
    info.usage |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
  if (desc.usage & kBufferIndirect)
    info.usage |= VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
  if (desc.usage & kBufferCopySource)
    info.usage |= VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  if (desc.usage & kBufferCopyDest)
    info.usage |= VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  auto* buffer = new VulkanBuffer;
  if (vk::vkCreateBuffer(context_.device, &info, nullptr, &buffer->buffer) != VK_SUCCESS) {
    delete buffer;
    return nullptr;
  }
  VkMemoryRequirements requirements;
  vk::vkGetBufferMemoryRequirements(context_.device, buffer->buffer, &requirements);
  const VkMemoryPropertyFlags wanted =
      desc.memory == Memory::kDevice
          ? VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
          : VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  alloc.allocationSize = requirements.size;
  alloc.memoryTypeIndex = FindMemoryType(requirements.memoryTypeBits, wanted);
  if (alloc.memoryTypeIndex == UINT32_MAX ||
      vk::vkAllocateMemory(context_.device, &alloc, nullptr, &buffer->memory) != VK_SUCCESS) {
    vk::vkDestroyBuffer(context_.device, buffer->buffer, nullptr);
    delete buffer;
    return nullptr;
  }
  void* mapped = nullptr;
  if (vk::vkBindBufferMemory(context_.device, buffer->buffer, buffer->memory, 0) != VK_SUCCESS ||
      (desc.memory != Memory::kDevice &&
       vk::vkMapMemory(context_.device, buffer->memory, 0, VK_WHOLE_SIZE, 0, &mapped) !=
           VK_SUCCESS)) {
    vk::vkDestroyBuffer(context_.device, buffer->buffer, nullptr);
    vk::vkFreeMemory(context_.device, buffer->memory, nullptr);
    delete buffer;
    return nullptr;
  }
  buffer->size_ = desc.size;
  buffer->allocated_ = alloc.allocationSize;
  buffer->memory_ = desc.memory;
  buffer->mapped_ = static_cast<uint8_t*>(mapped);
  return buffer;
}

Texture* VulkanDevice::DoCreateTexture(const TextureDesc& desc) {
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.flags = desc.cube_compatible ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
  info.imageType = desc.type == TextureType::k3D ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
  info.format = ToVk(desc.format);
  info.extent = {desc.extent.width, desc.extent.height, desc.extent.depth};
  info.mipLevels = desc.mips;
  info.arrayLayers = desc.layers;
  info.samples = ToVk(desc.samples);
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  if (desc.usage & kTextureSampled)
    info.usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
  if (desc.usage & kTextureStorage)
    info.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
  if (desc.usage & kTextureColorTarget)
    info.usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
  if (desc.usage & kTextureDepthTarget)
    info.usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
  if (desc.usage & kTextureCopySource)
    info.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  if (desc.usage & kTextureCopyDest)
    info.usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  auto* texture = new VulkanTexture;
  if (vk::vkCreateImage(context_.device, &info, nullptr, &texture->image) != VK_SUCCESS) {
    delete texture;
    return nullptr;
  }
  VkMemoryRequirements requirements;
  vk::vkGetImageMemoryRequirements(context_.device, texture->image, &requirements);
  VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  alloc.allocationSize = requirements.size;
  alloc.memoryTypeIndex =
      FindMemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (alloc.memoryTypeIndex == UINT32_MAX ||
      vk::vkAllocateMemory(context_.device, &alloc, nullptr, &texture->memory) != VK_SUCCESS ||
      vk::vkBindImageMemory(context_.device, texture->image, texture->memory, 0) != VK_SUCCESS) {
    vk::vkDestroyImage(context_.device, texture->image, nullptr);
    if (texture->memory) {
      vk::vkFreeMemory(context_.device, texture->memory, nullptr);
    }
    delete texture;
    return nullptr;
  }
  texture->desc_ = desc;
  texture->allocated_ = alloc.allocationSize;
  return texture;
}

TextureView* VulkanDevice::DoCreateView(Texture* texture, const TextureViewDesc& desc) {
  const TextureDesc& t = texture->desc();
  VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  info.image = ImageOf(texture);
  info.viewType = ViewToVk(desc.type);
  info.format = ToVk(desc.format == Format::kUndefined ? t.format : desc.format);
  info.components = {SwizzleToVk(desc.swizzle[0]), SwizzleToVk(desc.swizzle[1]),
                     SwizzleToVk(desc.swizzle[2]), SwizzleToVk(desc.swizzle[3])};
  info.subresourceRange = RangeToVk(
      desc.aspect, desc.base_mip, desc.mips == UINT32_MAX ? t.mips - desc.base_mip : desc.mips,
      desc.base_layer, desc.layers == UINT32_MAX ? t.layers - desc.base_layer : desc.layers);
  auto* view = new VulkanTextureView;
  if (vk::vkCreateImageView(context_.device, &info, nullptr, &view->view) != VK_SUCCESS) {
    delete view;
    return nullptr;
  }
  view->texture_ = texture;
  view->desc_ = desc;
  return view;
}

Sampler* VulkanDevice::DoCreateSampler(const SamplerDesc& desc) {
  VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  info.magFilter = desc.mag == Filter::kLinear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
  info.minFilter = desc.min == Filter::kLinear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
  info.mipmapMode = desc.mip == MipFilter::kLinear ? VK_SAMPLER_MIPMAP_MODE_LINEAR
                                                   : VK_SAMPLER_MIPMAP_MODE_NEAREST;
  info.addressModeU = AddressToVk(desc.address_u);
  info.addressModeV = AddressToVk(desc.address_v);
  info.addressModeW = AddressToVk(desc.address_w);
  info.mipLodBias = desc.mip_lod_bias;
  info.anisotropyEnable = desc.max_anisotropy > 1.0f;
  info.maxAnisotropy = info.anisotropyEnable ? desc.max_anisotropy : 0.0f;
  info.minLod = desc.min_lod;
  info.maxLod = desc.max_lod;
  info.borderColor = BorderToVk(desc.border);
  auto* sampler = new VulkanSampler;
  if (vk::vkCreateSampler(context_.device, &info, nullptr, &sampler->sampler) != VK_SUCCESS) {
    delete sampler;
    return nullptr;
  }
  return sampler;
}

Shader* VulkanDevice::DoCreateShader(uint32_t stage, const uint32_t* spirv, size_t words,
                                   const char*) {
  VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  info.codeSize = words * 4;
  info.pCode = spirv;
  auto* shader = new VulkanShader;
  if (vk::vkCreateShaderModule(context_.device, &info, nullptr, &shader->module) != VK_SUCCESS) {
    delete shader;
    return nullptr;
  }
  shader->stage_ = stage;
  return shader;
}

BindingLayout* VulkanDevice::DoCreateBindingLayout(std::span<const BindingDesc> bindings) {
  std::vector<VkDescriptorSetLayoutBinding> vk_bindings;
  vk_bindings.reserve(bindings.size());
  for (const BindingDesc& b : bindings) {
    vk_bindings.push_back({b.binding, BindingToVk(b.type), b.count, StagesToVk(b.stages), nullptr});
  }
  VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  info.bindingCount = uint32_t(vk_bindings.size());
  info.pBindings = vk_bindings.data();
  auto* layout = new VulkanBindingLayout;
  if (vk::vkCreateDescriptorSetLayout(context_.device, &info, nullptr, &layout->layout) !=
      VK_SUCCESS) {
    delete layout;
    return nullptr;
  }
  layout->bindings_.assign(bindings.begin(), bindings.end());
  return layout;
}

PipelineLayout* VulkanDevice::DoCreatePipelineLayout(std::span<BindingLayout* const> sets,
                                                   const PushConstantRange& push) {
  std::vector<VkDescriptorSetLayout> layouts;
  for (BindingLayout* set : sets) {
    layouts.push_back(set ? static_cast<VulkanBindingLayout*>(set)->layout : VK_NULL_HANDLE);
  }
  VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  info.setLayoutCount = uint32_t(layouts.size());
  info.pSetLayouts = layouts.data();
  VkPushConstantRange range{StagesToVk(push.stages), push.offset, push.size};
  if (push.size) {
    info.pushConstantRangeCount = 1;
    info.pPushConstantRanges = &range;
  }
  auto* layout = new VulkanPipelineLayout;
  if (vk::vkCreatePipelineLayout(context_.device, &info, nullptr, &layout->layout) != VK_SUCCESS) {
    delete layout;
    return nullptr;
  }
  return layout;
}

Pipeline* VulkanDevice::DoCreateGraphicsPipeline(const GraphicsPipelineDesc& desc) {
  SpecializationData vertex_constants, pixel_constants;
  VkPipelineShaderStageCreateInfo stages[2] = {};
  uint32_t stage_count = 0;
  stages[stage_count] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
  stages[stage_count].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[stage_count].module = static_cast<VulkanShader*>(desc.vertex.shader)->module;
  stages[stage_count].pSpecializationInfo = vertex_constants.Make(desc.vertex.specializations);
  stages[stage_count++].pName = "main";
  if (desc.pixel.shader) {
    stages[stage_count] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    stages[stage_count].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[stage_count].module = static_cast<VulkanShader*>(desc.pixel.shader)->module;
    stages[stage_count].pSpecializationInfo = pixel_constants.Make(desc.pixel.specializations);
    stages[stage_count++].pName = "main";
  }
  VkPipelineVertexInputStateCreateInfo vertex_input{
      VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  VkPipelineInputAssemblyStateCreateInfo input_assembly{
      VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  input_assembly.topology = VkPrimitiveTopology(desc.topology);
  input_assembly.primitiveRestartEnable = desc.primitive_restart;
  VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  viewport.viewportCount = 1;
  viewport.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo raster{
      VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  raster.polygonMode = VK_POLYGON_MODE_FILL;
  raster.cullMode = VkCullModeFlags(desc.cull);
  raster.frontFace =
      desc.front_clockwise ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
  raster.lineWidth = desc.line_width;
  raster.depthBiasEnable = desc.depth_bias;
  VkPipelineMultisampleStateCreateInfo multisample{
      VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  multisample.rasterizationSamples = ToVk(desc.samples);
  VkPipelineDepthStencilStateCreateInfo depth{
      VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  depth.depthTestEnable = desc.depth_test;
  depth.depthWriteEnable = desc.depth_write;
  depth.depthCompareOp = VkCompareOp(desc.depth_compare);
  VkPipelineColorBlendAttachmentState attachments[kMaxColorTargets] = {};
  VkFormat color_formats[kMaxColorTargets] = {};
  for (uint32_t i = 0; i < desc.color_count; i++) {
    const BlendState& b = desc.blend[i];
    VkPipelineColorBlendAttachmentState& a = attachments[i];
    a.blendEnable = b.enable;
    a.srcColorBlendFactor = VkBlendFactor(b.src_color);
    a.dstColorBlendFactor = VkBlendFactor(b.dst_color);
    a.colorBlendOp = VkBlendOp(b.color_op);
    a.srcAlphaBlendFactor = VkBlendFactor(b.src_alpha);
    a.dstAlphaBlendFactor = VkBlendFactor(b.dst_alpha);
    a.alphaBlendOp = VkBlendOp(b.alpha_op);
    a.colorWriteMask = b.write_mask;
    color_formats[i] = ToVk(desc.color_formats[i]);
  }
  VkPipelineColorBlendStateCreateInfo blend{
      VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  blend.attachmentCount = desc.color_count;
  blend.pAttachments = attachments;
  VkDynamicState dynamic_states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
                                     VK_DYNAMIC_STATE_DEPTH_BIAS, VK_DYNAMIC_STATE_BLEND_CONSTANTS};
  VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dynamic.dynamicStateCount = desc.dynamic_bias_and_blend ? 4 : 2;
  dynamic.pDynamicStates = dynamic_states;
  VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
  rendering.colorAttachmentCount = desc.color_count;
  rendering.pColorAttachmentFormats = color_formats;
  rendering.depthAttachmentFormat = ToVk(desc.depth_format);
  rendering.stencilAttachmentFormat = desc.depth_format == Format::kD32FloatS8Uint
                                          ? rendering.depthAttachmentFormat
                                          : VK_FORMAT_UNDEFINED;
  VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  info.pNext = &rendering;
  info.stageCount = stage_count;
  info.pStages = stages;
  info.pVertexInputState = &vertex_input;
  info.pInputAssemblyState = &input_assembly;
  info.pViewportState = &viewport;
  info.pRasterizationState = &raster;
  info.pMultisampleState = &multisample;
  info.pDepthStencilState = &depth;
  info.pColorBlendState = &blend;
  info.pDynamicState = &dynamic;
  info.layout = LayoutOf(desc.layout);
  auto* pipeline = new VulkanPipeline;
  if (VkResult result = vk::vkCreateGraphicsPipelines(context_.device, pipeline_cache_, 1, &info,
                                                      nullptr, &pipeline->pipeline);
      result != VK_SUCCESS) {
    SBX_LOG_ERROR("renderer: vkCreateGraphicsPipelines{}{}: {}", desc.name ? " " : "",
                  desc.name ? desc.name : "", int(result));
    delete pipeline;
    return nullptr;
  }
  return pipeline;
}

Pipeline* VulkanDevice::DoCreateComputePipeline(const ComputePipelineDesc& desc) {
  SpecializationData constants;
  VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  info.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
  info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  info.stage.module = static_cast<VulkanShader*>(desc.compute.shader)->module;
  info.stage.pName = "main";
  info.stage.pSpecializationInfo = constants.Make(desc.compute.specializations);
  info.layout = LayoutOf(desc.layout);
  auto* pipeline = new VulkanPipeline;
  if (VkResult result = vk::vkCreateComputePipelines(context_.device, pipeline_cache_, 1, &info,
                                                     nullptr, &pipeline->pipeline);
      result != VK_SUCCESS) {
    SBX_LOG_ERROR("renderer: vkCreateComputePipelines{}{}: {}", desc.name ? " " : "",
                  desc.name ? desc.name : "", int(result));
    delete pipeline;
    return nullptr;
  }
  pipeline->compute_ = true;
  return pipeline;
}

BindingPool* VulkanDevice::DoCreateBindingPool(const BindingPoolDesc& desc) {
  std::vector<VkDescriptorPoolSize> sizes;
  for (const BindingPoolDesc::Size& s : desc.sizes) {
    sizes.push_back({BindingToVk(s.type), s.count});
  }
  VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  info.maxSets = desc.max_sets;
  info.poolSizeCount = uint32_t(sizes.size());
  info.pPoolSizes = sizes.data();
  auto* pool = new VulkanBindingPool;
  if (vk::vkCreateDescriptorPool(context_.device, &info, nullptr, &pool->pool) != VK_SUCCESS) {
    delete pool;
    return nullptr;
  }
  return pool;
}

BindingSet* VulkanDevice::AllocateSet(BindingPool* pool, BindingLayout* layout) {
  VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  info.descriptorPool = static_cast<VulkanBindingPool*>(pool)->pool;
  info.descriptorSetCount = 1;
  VkDescriptorSetLayout set_layout = static_cast<VulkanBindingLayout*>(layout)->layout;
  info.pSetLayouts = &set_layout;
  VkDescriptorSet set = VK_NULL_HANDLE;
  if (vk::vkAllocateDescriptorSets(context_.device, &info, &set) != VK_SUCCESS) {
    return nullptr;
  }
  return FromVk(set);
}

void VulkanDevice::ResetPool(BindingPool* pool) {
  vk::vkResetDescriptorPool(context_.device, static_cast<VulkanBindingPool*>(pool)->pool, 0);
}

void VulkanDevice::WriteBindings(std::span<const BindingWrite> writes) {
  // Usually a few dozen (a draw's textures): on the stack when they fit.
  constexpr size_t kInline = 64;
  VkWriteDescriptorSet inline_writes[kInline];
  VkDescriptorImageInfo inline_images[kInline];
  VkDescriptorBufferInfo inline_buffers[kInline];
  std::vector<VkWriteDescriptorSet> heap_writes;
  std::vector<VkDescriptorImageInfo> heap_images;
  std::vector<VkDescriptorBufferInfo> heap_buffers;
  VkWriteDescriptorSet* vk_writes = inline_writes;
  VkDescriptorImageInfo* images = inline_images;
  VkDescriptorBufferInfo* buffers = inline_buffers;
  if (writes.size() > kInline) {
    heap_writes.resize(writes.size());
    heap_images.resize(writes.size());
    heap_buffers.resize(writes.size());
    vk_writes = heap_writes.data();
    images = heap_images.data();
    buffers = heap_buffers.data();
  }
  for (size_t i = 0; i < writes.size(); i++) {
    const BindingWrite& w = writes[i];
    VkWriteDescriptorSet& out = vk_writes[i];
    out = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    out.dstSet = ToVk(w.set);
    out.dstBinding = w.binding;
    out.dstArrayElement = w.element;
    out.descriptorCount = 1;
    out.descriptorType = BindingToVk(w.type);
    switch (w.type) {
      case BindingType::kSampledTexture:
        images[i] = {VK_NULL_HANDLE, ViewOf(w.view), ToVk(w.layout)};
        out.pImageInfo = &images[i];
        break;
      case BindingType::kCombinedTextureSampler:
        images[i] = {SamplerOf(w.sampler), ViewOf(w.view), ToVk(w.layout)};
        out.pImageInfo = &images[i];
        break;
      case BindingType::kSampler:
        images[i] = {SamplerOf(w.sampler), VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
        out.pImageInfo = &images[i];
        break;
      case BindingType::kStorageTexture:
        images[i] = {VK_NULL_HANDLE, ViewOf(w.view), VK_IMAGE_LAYOUT_GENERAL};
        out.pImageInfo = &images[i];
        break;
      case BindingType::kUniformBufferDynamic:
      case BindingType::kStorageBuffer:
        buffers[i] = {BufferOf(w.buffer), w.offset,
                      w.range == UINT64_MAX ? VK_WHOLE_SIZE : w.range};
        out.pBufferInfo = &buffers[i];
        break;
    }
  }
  vk::vkUpdateDescriptorSets(context_.device, uint32_t(writes.size()), vk_writes, 0, nullptr);
}

void VulkanDevice::DoDestroy(Buffer* buffer) {
  if (!buffer)
    return;
  auto* b = static_cast<VulkanBuffer*>(buffer);
  vk::vkDestroyBuffer(context_.device, b->buffer, nullptr);
  vk::vkFreeMemory(context_.device, b->memory, nullptr);
  delete b;
}

void VulkanDevice::DoDestroy(Texture* texture) {
  if (!texture)
    return;
  auto* t = static_cast<VulkanTexture*>(texture);
  if (t->memory) {
    vk::vkDestroyImage(context_.device, t->image, nullptr);
    vk::vkFreeMemory(context_.device, t->memory, nullptr);
  }
  delete t;
}

void VulkanDevice::DoDestroy(TextureView* view) {
  if (!view)
    return;
  auto* v = static_cast<VulkanTextureView*>(view);
  vk::vkDestroyImageView(context_.device, v->view, nullptr);
  delete v;
}

void VulkanDevice::DoDestroy(Sampler* sampler) {
  if (!sampler)
    return;
  auto* s = static_cast<VulkanSampler*>(sampler);
  vk::vkDestroySampler(context_.device, s->sampler, nullptr);
  delete s;
}

void VulkanDevice::DoDestroy(Shader* shader) {
  if (!shader)
    return;
  auto* s = static_cast<VulkanShader*>(shader);
  vk::vkDestroyShaderModule(context_.device, s->module, nullptr);
  delete s;
}

void VulkanDevice::DoDestroy(BindingLayout* layout) {
  if (!layout)
    return;
  auto* l = static_cast<VulkanBindingLayout*>(layout);
  vk::vkDestroyDescriptorSetLayout(context_.device, l->layout, nullptr);
  delete l;
}

void VulkanDevice::DoDestroy(PipelineLayout* layout) {
  if (!layout)
    return;
  auto* l = static_cast<VulkanPipelineLayout*>(layout);
  vk::vkDestroyPipelineLayout(context_.device, l->layout, nullptr);
  delete l;
}

void VulkanDevice::DoDestroy(Pipeline* pipeline) {
  if (!pipeline)
    return;
  auto* p = static_cast<VulkanPipeline*>(pipeline);
  vk::vkDestroyPipeline(context_.device, p->pipeline, nullptr);
  delete p;
}

void VulkanDevice::DoDestroy(BindingPool* pool) {
  if (!pool)
    return;
  auto* p = static_cast<VulkanBindingPool*>(pool);
  vk::vkDestroyDescriptorPool(context_.device, p->pool, nullptr);
  delete p;
}

bool VulkanDevice::LoadPipelineCache(const std::vector<uint8_t>& data) {
  // Only this device and driver's data (the header says whose it is).
  VkPipelineCacheHeaderVersionOne header{};
  bool matches = data.size() >= sizeof(header);
  if (matches) {
    std::memcpy(&header, data.data(), sizeof(header));
    matches = header.headerSize >= sizeof(header) &&
              header.headerVersion == VK_PIPELINE_CACHE_HEADER_VERSION_ONE &&
              header.vendorID == context_.vendor_id && header.deviceID == context_.device_id &&
              std::equal(std::begin(header.pipelineCacheUUID), std::end(header.pipelineCacheUUID),
                         context_.pipeline_cache_uuid.begin());
  }
  VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
  if (matches) {
    info.initialDataSize = data.size();
    info.pInitialData = data.data();
  }
  if (vk::vkCreatePipelineCache(context_.device, &info, nullptr, &pipeline_cache_) != VK_SUCCESS) {
    pipeline_cache_ = VK_NULL_HANDLE;
  }
  return matches;
}

std::vector<uint8_t> VulkanDevice::PipelineCacheData() {
  std::vector<uint8_t> data;
  size_t size = 0;
  if (!pipeline_cache_ ||
      vk::vkGetPipelineCacheData(context_.device, pipeline_cache_, &size, nullptr) != VK_SUCCESS) {
    return data;
  }
  data.resize(size);
  if (vk::vkGetPipelineCacheData(context_.device, pipeline_cache_, &size, data.data()) !=
      VK_SUCCESS) {
    data.clear();
  }
  data.resize(size);
  return data;
}

CommandList* VulkanDevice::DoCreateCommandList() {
  auto* list = new VulkanCommandList;
  VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  pool_info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
  pool_info.queueFamilyIndex = context_.queue_family;
  if (vk::vkCreateCommandPool(context_.device, &pool_info, nullptr, &list->pool_) != VK_SUCCESS) {
    delete list;
    return nullptr;
  }
  VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  alloc.commandPool = list->pool_;
  alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  alloc.commandBufferCount = 1;
  if (vk::vkAllocateCommandBuffers(context_.device, &alloc, &list->commands_) != VK_SUCCESS) {
    vk::vkDestroyCommandPool(context_.device, list->pool_, nullptr);
    delete list;
    return nullptr;
  }
  return list;
}

void VulkanDevice::ResetCommandList(CommandList* commands) {
  auto* list = static_cast<VulkanCommandList*>(commands);
  if (list->pool_) {
    vk::vkResetCommandPool(context_.device, list->pool_, 0);
  } else {
    vk::vkResetCommandBuffer(list->commands_, 0);
  }
}

void VulkanDevice::DoDestroy(CommandList* commands) {
  auto* list = static_cast<VulkanCommandList*>(commands);
  if (list && list->pool_) {
    vk::vkDestroyCommandPool(context_.device, list->pool_, nullptr);
  }
  delete list;
}

CommandList* VulkanDevice::BeginImmediate() {
  immediate_mutex_.lock();
  VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  alloc.commandPool = immediate_pool_;
  alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  alloc.commandBufferCount = 1;
  VkCommandBuffer commands = VK_NULL_HANDLE;
  vk::vkAllocateCommandBuffers(context_.device, &alloc, &commands);
  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  vk::vkBeginCommandBuffer(commands, &begin);
  immediate_.set(commands);
  return &immediate_;
}

void VulkanDevice::SubmitImmediate(CommandList* list) {
  VkCommandBuffer commands = CommandsOf(list);
  vk::vkEndCommandBuffer(commands);
  VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &commands;
  vk::vkQueueSubmit(context_.queue, 1, &submit, VK_NULL_HANDLE);
  vk::vkQueueWaitIdle(context_.queue);
  vk::vkResetCommandPool(context_.device, immediate_pool_, 0);
  immediate_.set(VK_NULL_HANDLE);
  immediate_mutex_.unlock();
}

TimestampPool* VulkanDevice::DoCreateTimestampPool(uint32_t count) {
  if (timestamp_period_ <= 0 || count == 0) {
    return nullptr;
  }
  VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
  info.queryType = VK_QUERY_TYPE_TIMESTAMP;
  info.queryCount = count;
  VkQueryPool pool = VK_NULL_HANDLE;
  if (vk::vkCreateQueryPool(device(), &info, nullptr, &pool) != VK_SUCCESS) {
    return nullptr;
  }
  auto* out = new VulkanTimestampPool;
  out->pool = pool;
  out->count_ = count;
  out->period_ns_ = timestamp_period_;
  out->mask = timestamp_bits_ >= 64 ? ~0ull : (1ull << timestamp_bits_) - 1;
  return out;
}

void VulkanDevice::DoDestroy(TimestampPool* pool) {
  if (auto* p = static_cast<VulkanTimestampPool*>(pool)) {
    vk::vkDestroyQueryPool(device(), p->pool, nullptr);
    delete p;
  }
}

bool VulkanDevice::ReadTimestamps(TimestampPool* pool, uint32_t first, uint32_t count,
                                  uint64_t* ticks) {
  auto* p = static_cast<VulkanTimestampPool*>(pool);
  if (!p || count == 0 || first + count > p->count()) {
    return false;
  }
  // Not waited for: the caller reads after the lists' fence.
  if (vk::vkGetQueryPoolResults(device(), p->pool, first, count, count * sizeof(uint64_t), ticks,
                                sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) {
    return false;
  }
  for (uint32_t i = 0; i < count; i++) {
    ticks[i] &= p->mask;
  }
  return true;
}

void VulkanDevice::WaitIdle() {
  vk::vkDeviceWaitIdle(context_.device);
}

}  // namespace renderer::gpu::vulkan
