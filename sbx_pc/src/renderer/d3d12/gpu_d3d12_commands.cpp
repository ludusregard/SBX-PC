// The D3D12 command list (gpu_d3d12.h).

#include "renderer/d3d12/gpu_d3d12.h"

#include "base/log.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace renderer::gpu::d3d12 {
namespace {

constexpr uint64_t kChunkSize = 4 << 20;
constexpr uint32_t kDescriptorBlock = 256;

const D3D12_RESOURCE_STATES kWriteStates = D3D12_RESOURCE_STATES(
    D3D12_RESOURCE_STATE_RENDER_TARGET | D3D12_RESOURCE_STATE_UNORDERED_ACCESS |
    D3D12_RESOURCE_STATE_DEPTH_WRITE | D3D12_RESOURCE_STATE_COPY_DEST |
    D3D12_RESOURCE_STATE_RESOLVE_DEST | D3D12_RESOURCE_STATE_STREAM_OUT);
const D3D12_RESOURCE_STATES kShaderRead = D3D12_RESOURCE_STATES(
    D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

// ID3D12GraphicsCommandList9, for RSSetDepthBias. The Windows SDK headers
// the build takes (10.0.22621) don't declare it: the method is called by
// its place in the interface (after IUnknown's, ID3D12Object's,
// ID3D12DeviceChild's and ID3D12GraphicsCommandList1-8's methods).
constexpr GUID kIidGraphicsCommandList9 = {
    0x34ed2808, 0xffe6, 0x4c2b, {0xb1, 0x1a, 0xca, 0xbd, 0x2b, 0x0c, 0x59, 0xe1}};
constexpr size_t kRSSetDepthBiasSlot = 82;
using RSSetDepthBiasFn = void(STDMETHODCALLTYPE*)(IUnknown* list, FLOAT depth_bias,
                                                   FLOAT depth_bias_clamp,
                                                   FLOAT slope_scaled_depth_bias);

bool IsRead(D3D12_RESOURCE_STATES state) {
  return state != D3D12_RESOURCE_STATE_COMMON && !(state & kWriteStates);
}

uint64_t AlignUp(uint64_t value, uint64_t alignment) {
  return (value + alignment - 1) / alignment * alignment;
}

// A format's blocks: 4x4 compressed, else a pixel; the bytes of one in the
// given aspect (a depth-stencil format's planes are copied apart).
struct Blocks {
  uint32_t width, height, bytes;
};
Blocks BlocksOf(Format format, uint32_t aspect) {
  if (IsBlockCompressed(format)) {
    return {4, 4, BytesPerBlock(format)};
  }
  if (format == Format::kD32FloatS8Uint) {
    return {1, 1, (aspect & kAspectDepth) ? 4u : 1u};
  }
  return {1, 1, BytesPerBlock(format)};
}

uint32_t PlaneOf(uint32_t aspect) {
  return (aspect & kAspectStencil) && !(aspect & kAspectDepth) ? 1 : 0;
}

}  // namespace

bool D3D12CommandList::Init() {
  ID3D12Device* device = device_->device();
  if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                            IID_PPV_ARGS(&allocator_))) ||
      FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator_.Get(),
                                       nullptr, IID_PPV_ARGS(&list_)))) {
    SBX_LOG_ERROR("renderer: D3D12: can't make a command list");
    return false;
  }
  list_->Close();
  list_.As(&list1_);
  if (FAILED(list_->QueryInterface(kIidGraphicsCommandList9,
                                   reinterpret_cast<void**>(list9_.GetAddressOf())))) {
    list9_.Reset();
  }
  return true;
}

void D3D12CommandList::SetDynamicDepthBias(float constant, float clamp, float slope) {
  if (!list9_) {
    return;
  }
  void** table = *reinterpret_cast<void***>(list9_.Get());
  reinterpret_cast<RSSetDepthBiasFn>(table[kRSSetDepthBiasSlot])(list9_.Get(), constant, clamp,
                                                                  slope);
}

void D3D12CommandList::Recycle() {
  // Readbacks the caller's rows didn't fit D3D12's: copied out now.
  for (const Readback& r : readbacks_) {
    void* mapped = nullptr;
    D3D12_RANGE range{0, SIZE_T(r.staging_offset + uint64_t(r.staging_slice_pitch) * r.slices)};
    if (FAILED(r.staging->Map(0, &range, &mapped))) {
      continue;
    }
    const auto* source = static_cast<const uint8_t*>(mapped) + r.staging_offset;
    for (uint32_t slice = 0; slice < r.slices; slice++) {
      for (uint32_t row = 0; row < r.rows; row++) {
        std::memcpy(r.destination + size_t(slice) * r.slice_pitch + size_t(row) * r.pitch,
                    source + size_t(slice) * r.staging_slice_pitch +
                        size_t(row) * r.staging_pitch,
                    r.pitch);
      }
    }
    D3D12_RANGE none{0, 0};
    r.staging->Unmap(0, &none);
  }
  readbacks_.clear();
  for (Chunk& chunk : chunks_) {
    chunk.used = 0;
  }
  descriptors_used_ = 0;
  allocator_->Reset();
}

void D3D12CommandList::Begin() {
  list_->Reset(allocator_.Get(), nullptr);
  ID3D12DescriptorHeap* heaps[] = {device_->view_heap(), device_->sampler_heap()};
  list_->SetDescriptorHeaps(2, heaps);
  open_ = true;
  buffer_states_.clear();
  bound_[0] = {};
  bound_[1] = {};
  pipeline_ = compute_pipeline_ = applied_pipeline_ = nullptr;
  applied_state_ = nullptr;
  topology_ = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
  vertex_info_[0] = INT32_MIN;
  rendering_ = false;
  blend_applied_ = false;
  bias_applied_ = false;
}

void* D3D12CommandList::BeginNative() {
  FlushBarriers();
  return list_.Get();
}

// The library may have set other heaps, a root signature, pipeline state and
// topology: all set again by the next draw or dispatch.
void D3D12CommandList::EndNative() {
  ID3D12DescriptorHeap* heaps[] = {device_->view_heap(), device_->sampler_heap()};
  list_->SetDescriptorHeaps(2, heaps);
  bound_[0] = {};
  bound_[1] = {};
  pipeline_ = compute_pipeline_ = applied_pipeline_ = nullptr;
  applied_state_ = nullptr;
  topology_ = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
  vertex_info_[0] = INT32_MIN;
  blend_applied_ = false;
  bias_applied_ = false;
}

void D3D12CommandList::End() {
  FlushBarriers();
  list_->Close();
  open_ = false;
}

D3D12CommandList::Upload D3D12CommandList::Allocate(uint64_t size, uint64_t alignment,
                                                     bool readback) {
  for (Chunk& chunk : chunks_) {
    if (chunk.readback != readback) {
      continue;
    }
    const uint64_t at = AlignUp(chunk.used, alignment);
    if (at + size <= chunk.size) {
      chunk.used = at + size;
      return {chunk.resource.Get(), at, chunk.data ? chunk.data + at : nullptr,
              chunk.resource->GetGPUVirtualAddress() + at};
    }
  }
  Chunk chunk;
  chunk.size = std::max(kChunkSize, AlignUp(size, 65536));
  chunk.readback = readback;
  D3D12_HEAP_PROPERTIES heap{};
  heap.Type = readback ? D3D12_HEAP_TYPE_READBACK : D3D12_HEAP_TYPE_UPLOAD;
  D3D12_RESOURCE_DESC desc{};
  desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
  desc.Width = chunk.size;
  desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
  desc.SampleDesc.Count = 1;
  desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
  if (FAILED(device_->device()->CreateCommittedResource(
          &heap, D3D12_HEAP_FLAG_NONE, &desc,
          readback ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
          IID_PPV_ARGS(&chunk.resource)))) {
    SBX_LOG_ERROR("renderer: D3D12: can't make {} MB of upload memory", chunk.size >> 20);
    return {};
  }
  if (!readback) {
    void* mapped = nullptr;
    D3D12_RANGE none{0, 0};
    chunk.resource->Map(0, &none, &mapped);
    chunk.data = static_cast<uint8_t*>(mapped);
  }
  chunk.used = size;
  chunks_.push_back(std::move(chunk));
  Chunk& made = chunks_.back();
  return {made.resource.Get(), 0, made.data, made.resource->GetGPUVirtualAddress()};
}

uint32_t D3D12CommandList::AllocateDescriptors(uint32_t count) {
  if (descriptors_first_ == UINT32_MAX || descriptors_used_ + count > kDescriptorBlock) {
    if (descriptors_first_ == UINT32_MAX) {
      descriptors_first_ = device_->AllocateViewRange(kDescriptorBlock);
    }
    if (descriptors_used_ + count > kDescriptorBlock) {
      // The oldest blits' descriptors are overwritten and those blits come
      // out wrong; the block is far more than a frame uses.
      descriptors_used_ = 0;
    }
  }
  const uint32_t first = descriptors_first_ + descriptors_used_;
  descriptors_used_ += count;
  return first;
}

// --- States ---

void D3D12CommandList::Require(D3D12Texture* texture, uint32_t subresource,
                               D3D12_RESOURCE_STATES state) {
  D3D12_RESOURCE_STATES& current = texture->states[subresource];
  if (current == state) {
    return;
  }
  if (IsRead(current) && IsRead(state) && (state & ~current) == 0) {
    return;  // already readable that way (a depth read state is also sampled)
  }
  // A pending transition is retargeted, or dropped if back where it started.
  for (size_t i = 0; i < barriers_.size(); i++) {
    D3D12_RESOURCE_BARRIER& pending = barriers_[i];
    if (pending.Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION &&
        pending.Transition.pResource == texture->resource.Get() &&
        pending.Transition.Subresource == subresource) {
      if (pending.Transition.StateBefore == state) {
        barriers_.erase(barriers_.begin() + i);
      } else {
        pending.Transition.StateAfter = state;
      }
      current = state;
      return;
    }
  }
  D3D12_RESOURCE_BARRIER& barrier = barriers_.emplace_back();
  barrier = {};
  barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  barrier.Transition.pResource = texture->resource.Get();
  barrier.Transition.Subresource = subresource;
  barrier.Transition.StateBefore = current;
  barrier.Transition.StateAfter = state;
  current = state;
}

void D3D12CommandList::RequireRange(D3D12Texture* texture, uint32_t aspect, uint32_t base_mip,
                                    uint32_t mips, uint32_t base_layer, uint32_t layers,
                                    D3D12_RESOURCE_STATES state) {
  const TextureDesc& desc = texture->desc();
  mips = mips == UINT32_MAX ? desc.mips - base_mip : mips;
  layers = layers == UINT32_MAX ? desc.layers - base_layer : layers;
  layers = std::min(layers, desc.layers - std::min(base_layer, desc.layers));
  for (uint32_t plane = 0; plane < texture->planes; plane++) {
    if (texture->planes == 2 && !(aspect & (plane ? kAspectStencil : kAspectDepth))) {
      continue;
    }
    for (uint32_t layer = base_layer; layer < base_layer + layers; layer++) {
      for (uint32_t mip = base_mip; mip < base_mip + mips && mip < desc.mips; mip++) {
        Require(texture, texture->Subresource(mip, layer, plane), state);
      }
    }
  }
}

void D3D12CommandList::Require(D3D12Buffer* buffer, D3D12_RESOURCE_STATES state) {
  if (!buffer || buffer->memory() != Memory::kDevice) {
    return;  // upload and readback memory stay in theirs
  }
  // Buffers start each command list in COMMON (they decay to it after
  // each ExecuteCommandLists, and CopyBuffer leaves its destination there),
  // from where any use promotes them. Read promotions add up (an index
  // buffer also read by shaders: the guest memory mirror in device memory),
  // so reads in any order need no barrier.
  auto [entry, added] =
      buffer_states_.try_emplace(buffer, BufferState{D3D12_RESOURCE_STATE_COMMON, false});
  D3D12_RESOURCE_STATES& current = entry->second.state;
  bool& promoted = entry->second.promoted_read;
  if (current == state) {
    return;
  }
  if (current == D3D12_RESOURCE_STATE_COMMON) {
    current = state;
    promoted = IsRead(state);
    return;
  }
  if (IsRead(current) && IsRead(state)) {
    if ((state & ~current) == 0) {
      return;
    }
    if (promoted) {
      current = D3D12_RESOURCE_STATES(current | state);
      return;
    }
    state = D3D12_RESOURCE_STATES(current | state);  // one transition for both
  }
  D3D12_RESOURCE_BARRIER& barrier = barriers_.emplace_back();
  barrier = {};
  barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  barrier.Transition.pResource = buffer->resource.Get();
  barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
  barrier.Transition.StateBefore = current;
  barrier.Transition.StateAfter = state;
  current = state;
  promoted = false;
}

void D3D12CommandList::UavBarrier(ID3D12Resource* resource) {
  D3D12_RESOURCE_BARRIER& barrier = barriers_.emplace_back();
  barrier = {};
  barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
  barrier.UAV.pResource = resource;
}

void D3D12CommandList::FlushBarriers() {
  if (!barriers_.empty()) {
    list_->ResourceBarrier(UINT(barriers_.size()), barriers_.data());
    barriers_.clear();
  }
}

void D3D12CommandList::RequireBoundBuffers(BindPoint point) {
  const Bound& bound = bound_[uint32_t(point)];
  for (D3D12BindingSet* set : bound.sets) {
    if (!set) {
      continue;
    }
    for (const D3D12BindingSet::Storage& storage : set->storage) {
      Require(storage.buffer, storage.write ? D3D12_RESOURCE_STATE_UNORDERED_ACCESS : kShaderRead);
    }
  }
}

void D3D12CommandList::Barrier(uint32_t, uint32_t, std::span<const TextureBarrier> textures,
                               uint32_t memory_src_access, uint32_t) {
  bool global_uav = (memory_src_access & (kAccessShaderWrite | kAccessMemoryWrite)) != 0;
  for (const TextureBarrier& t : textures) {
    auto* texture = static_cast<D3D12Texture*>(t.texture);
    if (!texture) {
      continue;
    }
    if (t.new_layout == Layout::kGeneral && t.old_layout == Layout::kGeneral) {
      UavBarrier(texture->resource.Get());  // storage writes, then reads or writes
      continue;
    }
    if (t.new_layout == Layout::kUndefined) {
      continue;
    }
    RequireRange(texture, t.aspect, t.base_mip, t.mips, t.base_layer, t.layers,
                 ToD3D12(t.new_layout));
  }
  if (global_uav) {
    UavBarrier(nullptr);
  }
}

// --- Rendering ---

void D3D12CommandList::BeginRendering(const RenderingDesc& desc) {
  D3D12_CPU_DESCRIPTOR_HANDLE colors[kMaxColorTargets];
  for (uint32_t i = 0; i < desc.color_count; i++) {
    auto* view = static_cast<D3D12TextureView*>(desc.colors[i].view);
    const TextureViewDesc& v = view->desc();
    RequireRange(static_cast<D3D12Texture*>(view->texture()), kAspectColor, v.base_mip, 1,
                 v.base_layer, v.layers, D3D12_RESOURCE_STATE_RENDER_TARGET);
    colors[i] = view->rtv;
  }
  auto* depth = static_cast<D3D12TextureView*>(desc.depth.view);
  if (depth) {
    const TextureViewDesc& v = depth->desc();
    RequireRange(static_cast<D3D12Texture*>(depth->texture()), kAspectDepthStencil, v.base_mip, 1,
                 v.base_layer, v.layers, D3D12_RESOURCE_STATE_DEPTH_WRITE);
  }
  FlushBarriers();
  list_->OMSetRenderTargets(desc.color_count, colors, FALSE, depth ? &depth->dsv : nullptr);
  const D3D12_RECT area{desc.area.offset.x, desc.area.offset.y,
                        LONG(desc.area.offset.x + int32_t(desc.area.extent.width)),
                        LONG(desc.area.offset.y + int32_t(desc.area.extent.height))};
  for (uint32_t i = 0; i < desc.color_count; i++) {
    const ColorAttachment& color = desc.colors[i];
    if (color.load == LoadOp::kClear) {
      float value[4];
      for (int c = 0; c < 4; c++) {
        value[c] = color.clear_is_uint ? float(color.clear_uint[c]) : color.clear[c];
      }
      list_->ClearRenderTargetView(colors[i], value, 1, &area);
    }
  }
  if (depth && desc.depth.load == LoadOp::kClear) {
    D3D12_CLEAR_FLAGS flags = D3D12_CLEAR_FLAG_DEPTH;
    if (depth->texture()->desc().format == Format::kD32FloatS8Uint) {
      flags |= D3D12_CLEAR_FLAG_STENCIL;
    }
    list_->ClearDepthStencilView(depth->dsv, flags, desc.depth.clear_depth,
                                 UINT8(desc.depth.clear_stencil), 1, &area);
  }
  rendering_ = true;
}

void D3D12CommandList::EndRendering() {
  rendering_ = false;
}

// --- Binding ---

bool D3D12CommandList::UseLayout(BindPoint point, D3D12PipelineLayout* layout) {
  Bound& bound = bound_[uint32_t(point)];
  if (bound.layout == layout) {
    return false;
  }
  bound.layout = layout;
  ApplyRoot(point);
  return true;
}

void D3D12CommandList::ApplySet(BindPoint point, uint32_t i) {
  Bound& bound = bound_[uint32_t(point)];
  D3D12PipelineLayout* layout = bound.layout;
  D3D12BindingSet* set = i < bound.sets.size() ? bound.sets[i] : nullptr;
  // Applied only when set i's layout matches, as with Vulkan's compatible layouts.
  if (!set || i >= layout->sets.size() || set->layout != layout->sets[i]) {
    return;
  }
  const bool compute = point == BindPoint::kCompute;
  const D3D12PipelineLayout::SetParams& p = layout->set_params[i];
  auto table = [&](uint32_t param, D3D12_GPU_DESCRIPTOR_HANDLE handle) {
    if (compute) {
      list_->SetComputeRootDescriptorTable(param, handle);
    } else {
      list_->SetGraphicsRootDescriptorTable(param, handle);
    }
  };
  if (p.table != UINT32_MAX) {
    table(p.table, device_->ViewGpu(set->table));
  }
  if (p.samplers != UINT32_MAX) {
    table(p.samplers, device_->SamplerGpu(device_->SamplerTable(*set)));
  }
  if (p.dynamic != UINT32_MAX) {
    const std::vector<uint32_t>& offsets = bound.offsets[i];
    for (size_t d = 0; d < set->dynamic.size(); d++) {
      const D3D12BindingSet::Dynamic& dynamic = set->dynamic[d];
      if (!dynamic.buffer) {
        continue;
      }
      const D3D12_GPU_VIRTUAL_ADDRESS address =
          dynamic.buffer->address + dynamic.offset + (d < offsets.size() ? offsets[d] : 0);
      if (compute) {
        list_->SetComputeRootShaderResourceView(p.dynamic + UINT(d), address);
      } else {
        list_->SetGraphicsRootShaderResourceView(p.dynamic + UINT(d), address);
      }
    }
  }
}

void D3D12CommandList::ApplyRoot(BindPoint point) {
  Bound& bound = bound_[uint32_t(point)];
  D3D12PipelineLayout* layout = bound.layout;
  const bool compute = point == BindPoint::kCompute;
  if (compute) {
    list_->SetComputeRootSignature(layout->root.Get());
  } else {
    list_->SetGraphicsRootSignature(layout->root.Get());
    vertex_info_[0] = INT32_MIN;
  }
  for (uint32_t i = 0; i < uint32_t(layout->sets.size()); i++) {
    ApplySet(point, i);
  }
  if (layout->push_param != UINT32_MAX && bound.push_size) {
    const UINT count = std::min((bound.push_size + 3) / 4, (layout->push_size + 3) / 4);
    if (compute) {
      list_->SetComputeRoot32BitConstants(layout->push_param, count, bound.push.data(), 0);
    } else {
      list_->SetGraphicsRoot32BitConstants(layout->push_param, count, bound.push.data(), 0);
    }
  }
}

void D3D12CommandList::BindPipeline(Pipeline* base) {
  auto* pipeline = static_cast<D3D12Pipeline*>(base);
  const BindPoint point = pipeline->compute() ? BindPoint::kCompute : BindPoint::kGraphics;
  UseLayout(point, pipeline->layout);
  if (pipeline->compute()) {
    compute_pipeline_ = pipeline;
    list_->SetPipelineState(pipeline->state.Get());
    applied_state_ = pipeline->state.Get();
  } else {
    pipeline_ = pipeline;
  }
}

void D3D12CommandList::BindSets(BindPoint point, PipelineLayout* layout_base, uint32_t first,
                                std::span<BindingSet* const> sets,
                                std::span<const uint32_t> dynamic_offsets) {
  auto* layout = static_cast<D3D12PipelineLayout*>(layout_base);
  Bound& bound = bound_[uint32_t(point)];
  size_t offset_index = 0;
  for (size_t i = 0; i < sets.size() && first + i < bound.sets.size(); i++) {
    auto* set = reinterpret_cast<D3D12BindingSet*>(sets[i]);
    bound.sets[first + i] = set;
    std::vector<uint32_t>& offsets = bound.offsets[first + i];
    offsets.clear();
    for (size_t d = 0; set && d < set->dynamic.size() && offset_index < dynamic_offsets.size();
         d++) {
      offsets.push_back(dynamic_offsets[offset_index++]);
    }
  }
  // All set again on a new root signature; on the same, these sets.
  if (!UseLayout(point, layout)) {
    for (size_t i = 0; i < sets.size(); i++) {
      ApplySet(point, first + uint32_t(i));
    }
  }
}

void D3D12CommandList::PushConstants(PipelineLayout* layout_base, uint32_t stages, uint32_t offset,
                                     uint32_t size, const void* data) {
  auto* layout = static_cast<D3D12PipelineLayout*>(layout_base);
  const BindPoint point = (stages & kStageCompute) ? BindPoint::kCompute : BindPoint::kGraphics;
  Bound& bound = bound_[uint32_t(point)];
  if (offset + size > sizeof(bound.push)) {
    return;
  }
  std::memcpy(reinterpret_cast<uint8_t*>(bound.push.data()) + offset, data, size);
  bound.push_size = std::max(bound.push_size, offset + size);
  if (UseLayout(point, layout)) {
    return;
  }
  if (layout->push_param == UINT32_MAX) {
    return;
  }
  const UINT count = (size + 3) / 4;
  const void* values = reinterpret_cast<const uint8_t*>(bound.push.data()) + offset;
  if (point == BindPoint::kCompute) {
    list_->SetComputeRoot32BitConstants(layout->push_param, count, values, offset / 4);
  } else {
    list_->SetGraphicsRoot32BitConstants(layout->push_param, count, values, offset / 4);
  }
}

void D3D12CommandList::SetViewport(const Viewport& v) {
  viewport_ = {v.x, v.y, v.width, v.height, v.min_depth, v.max_depth};
  list_->RSSetViewports(1, &viewport_);
}

void D3D12CommandList::SetScissor(const Rect2D& s) {
  scissor_ = {s.offset.x, s.offset.y, LONG(s.offset.x + int32_t(s.extent.width)),
              LONG(s.offset.y + int32_t(s.extent.height))};
  list_->RSSetScissorRects(1, &scissor_);
}

void D3D12CommandList::SetDepthBias(float constant, float clamp, float slope) {
  bias_[0] = constant;
  bias_[1] = clamp;
  bias_[2] = slope;
}

void D3D12CommandList::SetBlendConstants(const float constants[4]) {
  std::copy(constants, constants + 4, blend_);
  ApplyBlendFactor();
}

void D3D12CommandList::ApplyBlendFactor() {
  float factor[4] = {blend_[0], blend_[1], blend_[2], blend_[3]};
  if (pipeline_ && pipeline_->alpha_constant) {
    factor[0] = factor[1] = factor[2] = blend_[3];
  }
  if (blend_applied_ && std::equal(factor, factor + 4, applied_blend_)) {
    return;
  }
  list_->OMSetBlendFactor(factor);
  std::copy(factor, factor + 4, applied_blend_);
  blend_applied_ = true;
}

void D3D12CommandList::BindIndexBuffer(Buffer* base, uint64_t offset, IndexType type) {
  auto* buffer = static_cast<D3D12Buffer*>(base);
  Require(buffer, D3D12_RESOURCE_STATE_INDEX_BUFFER);
  const D3D12_INDEX_BUFFER_VIEW view{buffer->address + offset, UINT(buffer->size() - offset),
                                     type == IndexType::kUint16 ? DXGI_FORMAT_R16_UINT
                                                                : DXGI_FORMAT_R32_UINT};
  list_->IASetIndexBuffer(&view);
  index_type_ = type;
}

void D3D12CommandList::BindGraphicsState() {
  if (!pipeline_) {
    return;
  }
  UseLayout(BindPoint::kGraphics, pipeline_->layout);  // after a blit
  ID3D12PipelineState* state = device_->GraphicsState(
      *pipeline_, bias_, index_type_ == IndexType::kUint16 ? 0xFFFFu : 0xFFFFFFFFu);
  if (state && state != applied_state_) {
    list_->SetPipelineState(state);
    applied_state_ = state;
    bias_applied_ = false;  // set again with each dynamic-bias state
  }
  if (pipeline_->dynamic_bias) {
    // As the baked variants round the constant (D3D12_RASTERIZER_DESC's is
    // an integer).
    const float bias[3] = {float(std::lround(bias_[0])), bias_[1], bias_[2]};
    if (!bias_applied_ || !std::equal(bias, bias + 3, applied_bias_)) {
      SetDynamicDepthBias(bias[0], bias[1], bias[2]);
      std::copy(bias, bias + 3, applied_bias_);
      bias_applied_ = true;
    }
  }
  if (pipeline_->topology != topology_) {
    list_->IASetPrimitiveTopology(pipeline_->topology);
    topology_ = pipeline_->topology;
  }
  ApplyBlendFactor();
}

void D3D12CommandList::SetVertexInfo(int32_t base_vertex, uint32_t base_instance) {
  const D3D12PipelineLayout* layout = bound_[0].layout;
  if (!layout || layout->vertex_info_param == UINT32_MAX) {
    return;
  }
  if (vertex_info_[0] == base_vertex && vertex_info_[1] == int32_t(base_instance)) {
    return;
  }
  vertex_info_[0] = base_vertex;
  vertex_info_[1] = int32_t(base_instance);
  list_->SetGraphicsRoot32BitConstants(layout->vertex_info_param, 2, vertex_info_, 0);
}

// The shaders count vertices and instances from the draw's first (b1):
// D3D12 draws from 0, so its own numbering doesn't matter either way.
void D3D12CommandList::Draw(uint32_t vertices, uint32_t instances, uint32_t first_vertex,
                            uint32_t first_instance) {
  RequireBoundBuffers(BindPoint::kGraphics);
  FlushBarriers();
  BindGraphicsState();
  SetVertexInfo(int32_t(first_vertex), first_instance);
  list_->DrawInstanced(vertices, instances, 0, 0);
}

void D3D12CommandList::DrawIndexed(uint32_t indices, uint32_t instances, uint32_t first_index,
                                   int32_t vertex_offset, uint32_t first_instance) {
  RequireBoundBuffers(BindPoint::kGraphics);
  FlushBarriers();
  BindGraphicsState();
  SetVertexInfo(vertex_offset, first_instance);
  list_->DrawIndexedInstanced(indices, instances, first_index, 0, 0);
}

void D3D12CommandList::Dispatch(uint32_t x, uint32_t y, uint32_t z) {
  RequireBoundBuffers(BindPoint::kCompute);
  FlushBarriers();
  if (compute_pipeline_ && applied_state_ != compute_pipeline_->state.Get()) {
    applied_state_ = compute_pipeline_->state.Get();
    list_->SetPipelineState(applied_state_);
  }
  list_->Dispatch(x, y, z);
}

void D3D12CommandList::DispatchIndirect(Buffer* base, uint64_t offset) {
  auto* buffer = static_cast<D3D12Buffer*>(base);
  RequireBoundBuffers(BindPoint::kCompute);
  Require(buffer, D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT);
  FlushBarriers();
  if (compute_pipeline_ && applied_state_ != compute_pipeline_->state.Get()) {
    applied_state_ = compute_pipeline_->state.Get();
    list_->SetPipelineState(applied_state_);
  }
  list_->ExecuteIndirect(device_->dispatch_signature(), 1, buffer->resource.Get(), offset, nullptr,
                         0);
}

// --- Copies ---

void D3D12CommandList::CopyBufferToTexture(Buffer* buffer_base, Texture* texture_base,
                                           Layout layout,
                                           std::span<const BufferTextureCopy> regions) {
  auto* buffer = static_cast<D3D12Buffer*>(buffer_base);
  auto* texture = static_cast<D3D12Texture*>(texture_base);
  const TextureDesc& desc = texture->desc();
  ID3D12Device* device = device_->device();
  Require(buffer, D3D12_RESOURCE_STATE_COPY_SOURCE);
  for (const BufferTextureCopy& region : regions) {
    RequireRange(texture, region.subresource.aspect, region.subresource.mip, 1,
                 region.subresource.base_layer, region.subresource.layers,
                 D3D12_RESOURCE_STATE_COPY_DEST);
  }
  FlushBarriers();
  for (const BufferTextureCopy& region : regions) {
    const Blocks blocks = BlocksOf(desc.format, region.subresource.aspect);
    const uint32_t width_blocks = (region.extent.width + blocks.width - 1) / blocks.width;
    const uint32_t rows = (region.extent.height + blocks.height - 1) / blocks.height;
    const uint32_t depth = std::max(region.extent.depth, 1u);
    const uint32_t row_pixels = region.buffer_row_pixels ? region.buffer_row_pixels
                                                         : region.extent.width;
    const uint32_t image_rows = region.buffer_image_rows ? region.buffer_image_rows
                                                         : region.extent.height;
    const uint32_t src_pitch = (row_pixels + blocks.width - 1) / blocks.width * blocks.bytes;
    const uint64_t src_slice =
        uint64_t(src_pitch) * ((image_rows + blocks.height - 1) / blocks.height);
    const uint32_t plane = PlaneOf(region.subresource.aspect);
    for (uint32_t l = 0; l < region.subresource.layers; l++) {
      const uint32_t subresource =
          texture->Subresource(region.subresource.mip, region.subresource.base_layer + l, plane);
      D3D12_RESOURCE_DESC resource_desc = texture->resource->GetDesc();
      D3D12_PLACED_SUBRESOURCE_FOOTPRINT natural;
      device->GetCopyableFootprints(&resource_desc, subresource, 1, 0, &natural, nullptr, nullptr,
                                    nullptr);
      D3D12_TEXTURE_COPY_LOCATION src{};
      src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
      src.PlacedFootprint.Footprint.Format = natural.Footprint.Format;
      src.PlacedFootprint.Footprint.Width = width_blocks * blocks.width;
      src.PlacedFootprint.Footprint.Height = rows * blocks.height;
      src.PlacedFootprint.Footprint.Depth = depth;
      const uint64_t offset = region.buffer_offset + uint64_t(l) * src_slice * depth;
      if (offset % D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT == 0 &&
          src_pitch % D3D12_TEXTURE_DATA_PITCH_ALIGNMENT == 0) {
        src.pResource = buffer->resource.Get();
        src.PlacedFootprint.Offset = offset;
        src.PlacedFootprint.Footprint.RowPitch = src_pitch;
      } else {
        // Rows repacked to D3D12's alignment (the staging is cached memory).
        if (!buffer->mapped()) {
          SBX_LOG_ERROR("renderer: D3D12: a copy from device memory with unaligned rows");
          continue;
        }
        const uint32_t pitch =
            uint32_t(AlignUp(uint64_t(width_blocks) * blocks.bytes, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT));
        const Upload upload = Allocate(uint64_t(pitch) * rows * depth,
                                       D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
        if (!upload.data) {
          continue;
        }
        for (uint32_t z = 0; z < depth; z++) {
          for (uint32_t row = 0; row < rows; row++) {
            std::memcpy(upload.data + (size_t(z) * rows + row) * pitch,
                        buffer->mapped() + offset + z * src_slice + size_t(row) * src_pitch,
                        size_t(width_blocks) * blocks.bytes);
          }
        }
        src.pResource = upload.resource;
        src.PlacedFootprint.Offset = upload.offset;
        src.PlacedFootprint.Footprint.RowPitch = pitch;
      }
      D3D12_TEXTURE_COPY_LOCATION dst{};
      dst.pResource = texture->resource.Get();
      dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      dst.SubresourceIndex = subresource;
      list_->CopyTextureRegion(&dst, UINT(region.offset.x), UINT(region.offset.y),
                               UINT(region.offset.z), &src, nullptr);
    }
  }
  if (layout != Layout::kCopyDest && layout != Layout::kUndefined) {
    for (const BufferTextureCopy& region : regions) {
      RequireRange(texture, region.subresource.aspect, region.subresource.mip, 1,
                   region.subresource.base_layer, region.subresource.layers, ToD3D12(layout));
    }
  }
}

void D3D12CommandList::CopyTextureToBuffer(Texture* texture_base, Layout layout,
                                           Buffer* buffer_base,
                                           std::span<const BufferTextureCopy> regions) {
  auto* buffer = static_cast<D3D12Buffer*>(buffer_base);
  auto* texture = static_cast<D3D12Texture*>(texture_base);
  const TextureDesc& desc = texture->desc();
  ID3D12Device* device = device_->device();
  Require(buffer, D3D12_RESOURCE_STATE_COPY_DEST);
  for (const BufferTextureCopy& region : regions) {
    RequireRange(texture, region.subresource.aspect, region.subresource.mip, 1,
                 region.subresource.base_layer, region.subresource.layers,
                 D3D12_RESOURCE_STATE_COPY_SOURCE);
  }
  FlushBarriers();
  for (const BufferTextureCopy& region : regions) {
    const Blocks blocks = BlocksOf(desc.format, region.subresource.aspect);
    const uint32_t width_blocks = (region.extent.width + blocks.width - 1) / blocks.width;
    const uint32_t rows = (region.extent.height + blocks.height - 1) / blocks.height;
    const uint32_t depth = std::max(region.extent.depth, 1u);
    const uint32_t row_pixels = region.buffer_row_pixels ? region.buffer_row_pixels
                                                         : region.extent.width;
    const uint32_t image_rows = region.buffer_image_rows ? region.buffer_image_rows
                                                         : region.extent.height;
    const uint32_t dst_pitch = (row_pixels + blocks.width - 1) / blocks.width * blocks.bytes;
    const uint64_t dst_slice =
        uint64_t(dst_pitch) * ((image_rows + blocks.height - 1) / blocks.height);
    const uint32_t plane = PlaneOf(region.subresource.aspect);
    for (uint32_t l = 0; l < region.subresource.layers; l++) {
      const uint32_t subresource =
          texture->Subresource(region.subresource.mip, region.subresource.base_layer + l, plane);
      D3D12_RESOURCE_DESC resource_desc = texture->resource->GetDesc();
      D3D12_PLACED_SUBRESOURCE_FOOTPRINT natural;
      device->GetCopyableFootprints(&resource_desc, subresource, 1, 0, &natural, nullptr, nullptr,
                                    nullptr);
      D3D12_TEXTURE_COPY_LOCATION dst{};
      dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
      dst.PlacedFootprint.Footprint.Format = natural.Footprint.Format;
      dst.PlacedFootprint.Footprint.Width = width_blocks * blocks.width;
      dst.PlacedFootprint.Footprint.Height = rows * blocks.height;
      dst.PlacedFootprint.Footprint.Depth = depth;
      const uint64_t offset = region.buffer_offset + uint64_t(l) * dst_slice * depth;
      if (offset % D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT == 0 &&
          dst_pitch % D3D12_TEXTURE_DATA_PITCH_ALIGNMENT == 0) {
        dst.pResource = buffer->resource.Get();
        dst.PlacedFootprint.Offset = offset;
        dst.PlacedFootprint.Footprint.RowPitch = dst_pitch;
      } else {
        if (!buffer->mapped()) {
          SBX_LOG_ERROR("renderer: D3D12: a readback to device memory with unaligned rows");
          continue;
        }
        const uint32_t pitch = uint32_t(
            AlignUp(uint64_t(width_blocks) * blocks.bytes, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT));
        const Upload staging = Allocate(uint64_t(pitch) * rows * depth,
                                        D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT, true);
        if (!staging.resource) {
          continue;
        }
        dst.pResource = staging.resource;
        dst.PlacedFootprint.Offset = staging.offset;
        dst.PlacedFootprint.Footprint.RowPitch = pitch;
        Readback& r = readbacks_.emplace_back();
        r.staging = staging.resource;
        r.staging_offset = staging.offset;
        r.staging_pitch = pitch;
        r.staging_slice_pitch = pitch * rows;
        r.destination = buffer->mapped() + offset;
        r.pitch = width_blocks * blocks.bytes;
        r.rows = rows;
        r.slices = depth;
        r.slice_pitch = uint32_t(dst_slice);
      }
      D3D12_TEXTURE_COPY_LOCATION src{};
      src.pResource = texture->resource.Get();
      src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      src.SubresourceIndex = subresource;
      const D3D12_BOX box{UINT(region.offset.x), UINT(region.offset.y), UINT(region.offset.z),
                          UINT(region.offset.x) + region.extent.width,
                          UINT(region.offset.y) + region.extent.height,
                          UINT(region.offset.z) + depth};
      list_->CopyTextureRegion(&dst, 0, 0, 0, &src, IsDepth(desc.format) ? nullptr : &box);
    }
  }
  if (layout != Layout::kCopySource && layout != Layout::kUndefined) {
    for (const BufferTextureCopy& region : regions) {
      RequireRange(texture, region.subresource.aspect, region.subresource.mip, 1,
                   region.subresource.base_layer, region.subresource.layers, ToD3D12(layout));
    }
  }
}

void D3D12CommandList::CopyTexture(Texture* src_base, Layout src_layout, Texture* dst_base,
                                   Layout dst_layout, std::span<const TextureCopy> regions) {
  auto* src = static_cast<D3D12Texture*>(src_base);
  auto* dst = static_cast<D3D12Texture*>(dst_base);
  for (const TextureCopy& r : regions) {
    RequireRange(src, r.src.aspect, r.src.mip, 1, r.src.base_layer, r.src.layers,
                 D3D12_RESOURCE_STATE_COPY_SOURCE);
    RequireRange(dst, r.dst.aspect, r.dst.mip, 1, r.dst.base_layer, r.dst.layers,
                 D3D12_RESOURCE_STATE_COPY_DEST);
  }
  FlushBarriers();
  const bool depth = IsDepth(src->desc().format);
  for (const TextureCopy& r : regions) {
    for (uint32_t l = 0; l < r.src.layers; l++) {
      D3D12_TEXTURE_COPY_LOCATION from{}, to{};
      from.pResource = src->resource.Get();
      from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      from.SubresourceIndex = src->Subresource(r.src.mip, r.src.base_layer + l, PlaneOf(r.src.aspect));
      to.pResource = dst->resource.Get();
      to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
      to.SubresourceIndex = dst->Subresource(r.dst.mip, r.dst.base_layer + l, PlaneOf(r.dst.aspect));
      const D3D12_BOX box{UINT(r.src_offset.x),
                          UINT(r.src_offset.y),
                          UINT(r.src_offset.z),
                          UINT(r.src_offset.x) + r.extent.width,
                          UINT(r.src_offset.y) + r.extent.height,
                          UINT(r.src_offset.z) + std::max(r.extent.depth, 1u)};
      // Depth is copied whole (D3D12 has no part of one).
      list_->CopyTextureRegion(&to, depth ? 0 : UINT(r.dst_offset.x),
                               depth ? 0 : UINT(r.dst_offset.y), depth ? 0 : UINT(r.dst_offset.z),
                               &from, depth ? nullptr : &box);
    }
  }
  for (const TextureCopy& r : regions) {
    if (src_layout != Layout::kCopySource && src_layout != Layout::kUndefined) {
      RequireRange(src, r.src.aspect, r.src.mip, 1, r.src.base_layer, r.src.layers,
                   ToD3D12(src_layout));
    }
    if (dst_layout != Layout::kCopyDest && dst_layout != Layout::kUndefined) {
      RequireRange(dst, r.dst.aspect, r.dst.mip, 1, r.dst.base_layer, r.dst.layers,
                   ToD3D12(dst_layout));
    }
  }
}

void D3D12CommandList::DrawBlit(D3D12Texture* src, D3D12Texture* dst, const TextureBlit& r,
                                Filter filter) {
  ID3D12PipelineState* state = device_->BlitState(TargetFormat(dst->desc().format));
  if (!state) {
    return;
  }
  ID3D12Device* device = device_->device();
  RequireRange(src, kAspectColor, r.src.mip, 1, r.src.base_layer, 1, kShaderRead);
  RequireRange(dst, kAspectColor, r.dst.mip, 1, r.dst.base_layer, 1,
               D3D12_RESOURCE_STATE_RENDER_TARGET);
  FlushBarriers();
  // The source's SRV in this list's descriptors; the target's RTV is read as
  // the call is recorded.
  const uint32_t descriptor = AllocateDescriptors(1);
  D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
  srv.Format = ViewFormat(src->desc().format, kAspectColor);
  srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
  srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
  srv.Texture2DArray = {r.src.mip, 1, r.src.base_layer, 1, 0, 0.0f};
  device->CreateShaderResourceView(src->resource.Get(), &srv, device_->ViewCpu(descriptor));
  D3D12_CPU_DESCRIPTOR_HANDLE rtv = device_->rtvs().Allocate();
  D3D12_RENDER_TARGET_VIEW_DESC rtv_desc{};
  rtv_desc.Format = TargetFormat(dst->desc().format);
  rtv_desc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
  rtv_desc.Texture2DArray = {r.dst.mip, r.dst.base_layer, 1, 0};
  device->CreateRenderTargetView(dst->resource.Get(), &rtv_desc, rtv);
  list_->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
  device_->rtvs().Free(rtv);  // read as the call is recorded

  const float width = float(std::max(src->desc().extent.width >> r.src.mip, 1u));
  const float height = float(std::max(src->desc().extent.height >> r.src.mip, 1u));
  float region[4] = {r.src_offsets[0].x / width, r.src_offsets[0].y / height,
                     (r.src_offsets[1].x - r.src_offsets[0].x) / width,
                     (r.src_offsets[1].y - r.src_offsets[0].y) / height};
  int32_t x0 = r.dst_offsets[0].x, x1 = r.dst_offsets[1].x;
  int32_t y0 = r.dst_offsets[0].y, y1 = r.dst_offsets[1].y;
  if (x1 < x0) {  // mirrored: the source read the other way
    std::swap(x0, x1);
    region[0] += region[2];
    region[2] = -region[2];
  }
  if (y1 < y0) {
    std::swap(y0, y1);
    region[1] += region[3];
    region[3] = -region[3];
  }
  list_->SetGraphicsRootSignature(device_->blit_root());
  list_->SetPipelineState(state);
  list_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  list_->SetGraphicsRoot32BitConstants(0, 4, region, 0);
  list_->SetGraphicsRootDescriptorTable(1, device_->ViewGpu(descriptor));
  const uint32_t use_linear = filter == Filter::kLinear;
  list_->SetGraphicsRoot32BitConstants(2, 1, &use_linear, 0);
  const D3D12_VIEWPORT viewport{float(x0), float(y0), float(x1 - x0), float(y1 - y0), 0, 1};
  const D3D12_RECT scissor{x0, y0, x1, y1};
  list_->RSSetViewports(1, &viewport);
  list_->RSSetScissorRects(1, &scissor);
  list_->DrawInstanced(3, 1, 0, 0);
  list_->RSSetViewports(1, &viewport_);
  list_->RSSetScissorRects(1, &scissor_);
  // The graphics state is set again by the next draw.
  bound_[uint32_t(BindPoint::kGraphics)].layout = nullptr;
  applied_state_ = nullptr;
  topology_ = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;
}

void D3D12CommandList::BlitTexture(Texture* src_base, Layout src_layout, Texture* dst_base,
                                   Layout dst_layout, std::span<const TextureBlit> regions,
                                   Filter filter) {
  auto* src = static_cast<D3D12Texture*>(src_base);
  auto* dst = static_cast<D3D12Texture*>(dst_base);
  for (const TextureBlit& r : regions) {
    const int32_t sw = r.src_offsets[1].x - r.src_offsets[0].x;
    const int32_t sh = r.src_offsets[1].y - r.src_offsets[0].y;
    const int32_t dw = r.dst_offsets[1].x - r.dst_offsets[0].x;
    const int32_t dh = r.dst_offsets[1].y - r.dst_offsets[0].y;
    if (sw == dw && sh == dh && sw > 0 && sh > 0 && src->desc().format == dst->desc().format) {
      // Not scaled: a copy.
      TextureCopy copy;
      copy.src = r.src;
      copy.dst = r.dst;
      copy.src_offset = r.src_offsets[0];
      copy.dst_offset = r.dst_offsets[0];
      copy.extent = {uint32_t(sw), uint32_t(sh), 1};
      CopyTexture(src, src_layout, dst, dst_layout, {&copy, 1});
      continue;
    }
    DrawBlit(src, dst, r, filter);
    if (src_layout != Layout::kUndefined) {
      RequireRange(src, kAspectColor, r.src.mip, 1, r.src.base_layer, 1, ToD3D12(src_layout));
    }
    if (dst_layout != Layout::kUndefined) {
      RequireRange(dst, kAspectColor, r.dst.mip, 1, r.dst.base_layer, 1, ToD3D12(dst_layout));
    }
  }
}

void D3D12CommandList::ResolveTexture(Texture* src_base, Layout src_layout, Texture* dst_base,
                                      Layout dst_layout, const TextureSubresource& src_sub,
                                      const TextureSubresource& dst_sub, Offset3D src_offset,
                                      Offset3D dst_offset, Extent3D extent) {
  auto* src = static_cast<D3D12Texture*>(src_base);
  auto* dst = static_cast<D3D12Texture*>(dst_base);
  RequireRange(src, kAspectColor, src_sub.mip, 1, src_sub.base_layer, 1,
               D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
  RequireRange(dst, kAspectColor, dst_sub.mip, 1, dst_sub.base_layer, 1,
               D3D12_RESOURCE_STATE_RESOLVE_DEST);
  FlushBarriers();
  const UINT src_index = src->Subresource(src_sub.mip, src_sub.base_layer, 0);
  const UINT dst_index = dst->Subresource(dst_sub.mip, dst_sub.base_layer, 0);
  const DXGI_FORMAT format = ViewFormat(src->desc().format, kAspectColor);
  const Extent3D& whole = src->desc().extent;
  if (!src_offset.x && !src_offset.y && !dst_offset.x && !dst_offset.y &&
      extent.width == whole.width && extent.height == whole.height &&
      dst->desc().extent.width == whole.width && dst->desc().extent.height == whole.height) {
    list_->ResolveSubresource(dst->resource.Get(), dst_index, src->resource.Get(), src_index,
                              format);
  } else if (list1_) {
    D3D12_RECT rect{src_offset.x, src_offset.y, LONG(src_offset.x + int32_t(extent.width)),
                    LONG(src_offset.y + int32_t(extent.height))};
    list1_->ResolveSubresourceRegion(dst->resource.Get(), dst_index, UINT(dst_offset.x),
                                     UINT(dst_offset.y), src->resource.Get(), src_index, &rect,
                                     format, D3D12_RESOLVE_MODE_AVERAGE);
  }
  if (src_layout != Layout::kUndefined) {
    RequireRange(src, kAspectColor, src_sub.mip, 1, src_sub.base_layer, 1, ToD3D12(src_layout));
  }
  if (dst_layout != Layout::kUndefined) {
    RequireRange(dst, kAspectColor, dst_sub.mip, 1, dst_sub.base_layer, 1, ToD3D12(dst_layout));
  }
}

void D3D12CommandList::ClearTarget(D3D12Texture* texture, Layout layout, const ClearRange& range,
                                   const float color[4], bool depth, float depth_value,
                                   uint32_t stencil) {
  const TextureDesc& desc = texture->desc();
  const uint32_t mips = range.mips == UINT32_MAX ? desc.mips - range.base_mip : range.mips;
  const uint32_t layers =
      range.layers == UINT32_MAX ? desc.layers - range.base_layer : range.layers;
  const D3D12_RESOURCE_DESC resource = texture->resource->GetDesc();
  if (!(resource.Flags & (depth ? D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL
                                : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET))) {
    static bool logged = false;
    if (!logged) {
      logged = true;
      SBX_LOG_WARN("renderer: D3D12: a clear of a {} texture isn't done",
                   FormatName(desc.format));
    }
    return;
  }
  RequireRange(texture, range.aspect, range.base_mip, mips, range.base_layer, layers,
               depth ? D3D12_RESOURCE_STATE_DEPTH_WRITE : D3D12_RESOURCE_STATE_RENDER_TARGET);
  FlushBarriers();
  ID3D12Device* device = device_->device();
  const bool is_3d = desc.type == TextureType::k3D;
  for (uint32_t mip = range.base_mip; mip < range.base_mip + mips; mip++) {
    for (uint32_t layer = range.base_layer; layer < range.base_layer + layers; layer++) {
      if (depth) {
        D3D12_CPU_DESCRIPTOR_HANDLE dsv = device_->dsvs().Allocate();
        D3D12_DEPTH_STENCIL_VIEW_DESC view{};
        view.Format = TargetFormat(desc.format);
        if (desc.samples != SampleCount::k1) {
          view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DMSARRAY;
          view.Texture2DMSArray = {layer, 1};
        } else {
          view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
          view.Texture2DArray = {mip, layer, 1};
        }
        device->CreateDepthStencilView(texture->resource.Get(), &view, dsv);
        D3D12_CLEAR_FLAGS flags{};
        if (range.aspect & kAspectDepth) flags |= D3D12_CLEAR_FLAG_DEPTH;
        if ((range.aspect & kAspectStencil) && texture->planes == 2) {
          flags |= D3D12_CLEAR_FLAG_STENCIL;
        }
        list_->ClearDepthStencilView(dsv, flags, depth_value, UINT8(stencil), 0, nullptr);
        device_->dsvs().Free(dsv);
      } else {
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = device_->rtvs().Allocate();
        D3D12_RENDER_TARGET_VIEW_DESC view{};
        view.Format = TargetFormat(desc.format);
        if (is_3d) {
          view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE3D;
          view.Texture3D = {mip, 0, UINT(-1)};
        } else if (desc.samples != SampleCount::k1) {
          view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DMSARRAY;
          view.Texture2DMSArray = {layer, 1};
        } else {
          view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
          view.Texture2DArray = {mip, layer, 1, 0};
        }
        device->CreateRenderTargetView(texture->resource.Get(), &view, rtv);
        list_->ClearRenderTargetView(rtv, color, 0, nullptr);
        device_->rtvs().Free(rtv);
      }
      if (is_3d) {
        break;  // the view held every slice
      }
    }
  }
  if (layout != Layout::kUndefined) {
    RequireRange(texture, range.aspect, range.base_mip, mips, range.base_layer, layers,
                 ToD3D12(layout));
  }
}

void D3D12CommandList::ClearColorTexture(Texture* texture, Layout layout, const float color[4],
                                         const ClearRange& range) {
  ClearTarget(static_cast<D3D12Texture*>(texture), layout, range, color, false, 0, 0);
}

void D3D12CommandList::ClearDepthStencilTexture(Texture* texture, Layout layout, float depth,
                                                uint32_t stencil, const ClearRange& range) {
  const float none[4] = {};
  ClearTarget(static_cast<D3D12Texture*>(texture), layout, range, none, true, depth, stencil);
}

void D3D12CommandList::UpdateBuffer(Buffer* base, uint64_t offset, uint64_t size,
                                    const void* data) {
  auto* buffer = static_cast<D3D12Buffer*>(base);
  const Upload upload = Allocate(size, 16);
  if (!upload.data) {
    return;
  }
  std::memcpy(upload.data, data, size);
  Require(buffer, D3D12_RESOURCE_STATE_COPY_DEST);
  FlushBarriers();
  list_->CopyBufferRegion(buffer->resource.Get(), offset, upload.resource, upload.offset, size);
}

void D3D12CommandList::WriteTimestamp(TimestampPool* pool, uint32_t index) {
  FlushBarriers();  // the work before includes the barriers asked for
  list_->EndQuery(static_cast<D3D12TimestampPool*>(pool)->heap.Get(),
                  D3D12_QUERY_TYPE_TIMESTAMP, index);
}

void D3D12CommandList::ResolveTimestamps(TimestampPool* pool, uint32_t first, uint32_t count) {
  auto* p = static_cast<D3D12TimestampPool*>(pool);
  FlushBarriers();
  list_->ResolveQueryData(p->heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, first, count,
                          p->readback.Get(), uint64_t(first) * 8);
}

void D3D12CommandList::CopyBuffer(Buffer* src_base, Buffer* dst_base,
                                  std::span<const BufferCopy> regions) {
  auto* src = static_cast<D3D12Buffer*>(src_base);
  auto* dst = static_cast<D3D12Buffer*>(dst_base);
  if (regions.empty()) {
    return;
  }
  Require(src, D3D12_RESOURCE_STATE_COPY_SOURCE);
  Require(dst, D3D12_RESOURCE_STATE_COPY_DEST);
  FlushBarriers();
  for (const BufferCopy& region : regions) {
    list_->CopyBufferRegion(dst->resource.Get(), region.dst_offset, src->resource.Get(),
                            region.src_offset, region.size);
  }
  // Back to COMMON, so a later list in the same submission (the frame after
  // its uploads) can promote it as Require assumes.
  if (dst->memory() == Memory::kDevice) {
    Require(dst, D3D12_RESOURCE_STATE_COMMON);
    FlushBarriers();
    buffer_states_.erase(dst);
  }
}

void D3D12CommandList::FillBuffer(Buffer* base, uint64_t offset, uint64_t size, uint32_t value) {
  auto* buffer = static_cast<D3D12Buffer*>(base);
  if (size == UINT64_MAX) {
    size = (buffer->size() - offset) & ~uint64_t(3);
  }
  const Upload upload = Allocate(size, 16);
  if (!upload.data) {
    return;
  }
  for (uint64_t i = 0; i + 4 <= size; i += 4) {
    std::memcpy(upload.data + i, &value, 4);
  }
  Require(buffer, D3D12_RESOURCE_STATE_COPY_DEST);
  FlushBarriers();
  list_->CopyBufferRegion(buffer->resource.Get(), offset, upload.resource, upload.offset, size);
}

}  // namespace renderer::gpu::d3d12
