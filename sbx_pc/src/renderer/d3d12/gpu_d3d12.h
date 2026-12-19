// The GPU layer (gpu/gpu.h) on Direct3D 12. Binding sets are ranges of one
// shader-visible descriptor heap, uniform buffers are root SRVs, and texture
// states are tracked per subresource as commands are recorded.
// docs/renderer.md

#pragma once

#include "renderer/d3d/shader_cross.h"
#include "renderer/gpu/gpu.h"

#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <array>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace renderer::gpu::d3d12 {

using Microsoft::WRL::ComPtr;

class D3D12Device;
class Dxc;

// The resource, view and depth-stencil formats of a format.
DXGI_FORMAT ResourceFormat(Format format);
DXGI_FORMAT ViewFormat(Format format, uint32_t aspect);
DXGI_FORMAT TargetFormat(Format format);
D3D12_RESOURCE_STATES ToD3D12(Layout layout);

// CPU-only descriptors of one heap type: the views' own, copied into binding
// sets as they're written.
class DescriptorAllocator {
 public:
  void Init(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type);
  D3D12_CPU_DESCRIPTOR_HANDLE Allocate();
  void Free(D3D12_CPU_DESCRIPTOR_HANDLE handle);

 private:
  static constexpr uint32_t kPerHeap = 1024;
  ID3D12Device* device_ = nullptr;
  D3D12_DESCRIPTOR_HEAP_TYPE type_{};
  uint32_t increment_ = 0;
  std::vector<ComPtr<ID3D12DescriptorHeap>> heaps_;
  std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> free_;
  std::mutex mutex_;
};

class D3D12Buffer final : public Buffer {
 public:
  ComPtr<ID3D12Resource> resource;
  D3D12_GPU_VIRTUAL_ADDRESS address = 0;
  bool uav = false;  // made for unordered access
  friend class D3D12Device;
};

class D3D12Texture final : public Texture {
 public:
  ComPtr<ID3D12Resource> resource;
  // Each subresource's state as recorded so far (mip + layer * mips, then
  // the stencil plane's after the depth plane's).
  std::vector<D3D12_RESOURCE_STATES> states;
  uint32_t planes = 1;
  uint32_t subresources() const { return uint32_t(states.size()); }
  uint32_t Subresource(uint32_t mip, uint32_t layer, uint32_t plane) const {
    return mip + layer * desc_.mips + plane * desc_.mips * desc_.layers;
  }
  friend class D3D12Device;
  friend Texture* WrapResource(ID3D12Resource* resource, const TextureDesc& desc,
                               D3D12_RESOURCE_STATES state);
};

// A swapchain buffer as a texture; the presenter releases it, not the device.
Texture* WrapResource(ID3D12Resource* resource, const TextureDesc& desc,
                      D3D12_RESOURCE_STATES state);

class D3D12TextureView final : public TextureView {
 public:
  D3D12_CPU_DESCRIPTOR_HANDLE srv{}, uav{}, rtv{}, dsv{};
  bool has_srv = false, has_uav = false, has_rtv = false, has_dsv = false;
  friend class D3D12Device;
};

class D3D12Sampler final : public Sampler {
 public:
  D3D12_SAMPLER_DESC desc{};
  uint32_t id = 0;  // unique for the device's life
};

class D3D12Shader final : public Shader {
 public:
  std::vector<uint32_t> spirv;
  uint64_t hash = 0;  // of the SPIR-V and the stage
  std::string name;
  // Made when a pipeline first needs it: never while the disk cache has
  // every DXIL it needs.
  std::unique_ptr<d3d::HlslShader> hlsl;
  std::mutex hlsl_mutex;
  // Any thread.
  const d3d::HlslShader& Hlsl();
  friend class D3D12Device;
};

// Where a binding is in its set's tables.
struct BindingSlot {
  BindingDesc desc;
  bool read_only = false;  // a storage buffer read as an SRV
  uint32_t table = UINT32_MAX;    // first descriptor in the SRV/UAV table
  uint32_t sampler = UINT32_MAX;  // first in the sampler table
  uint32_t dynamic = UINT32_MAX;  // index among the set's dynamic buffers
};

class D3D12BindingLayout final : public BindingLayout {
 public:
  std::vector<BindingSlot> slots;  // in binding order
  uint32_t table_size = 0, sampler_count = 0, dynamic_count = 0;
  const BindingSlot* Find(uint32_t binding) const;
  friend class D3D12Device;
};

class D3D12PipelineLayout final : public PipelineLayout {
 public:
  ComPtr<ID3D12RootSignature> root;
  std::vector<D3D12BindingLayout*> sets;
  // Root parameters: per set, its table, sampler table and first root SRV
  // (UINT32_MAX: none), then the push constants and the vertex info.
  struct SetParams {
    uint32_t table = UINT32_MAX, samplers = UINT32_MAX, dynamic = UINT32_MAX;
  };
  std::vector<SetParams> set_params;
  uint32_t push_param = UINT32_MAX, push_size = 0;
  uint32_t vertex_info_param = UINT32_MAX;
};

class D3D12Pipeline final : public Pipeline {
 public:
  D3D12PipelineLayout* layout = nullptr;
  // Graphics: one variant per depth bias and index type it's drawn with,
  // since D3D12 bakes them into the pipeline.
  D3D12_GRAPHICS_PIPELINE_STATE_DESC graphics{};
  std::vector<uint8_t> vs, ps, gs;  // the DXIL graphics points into (gs: wide lines)
  D3D_PRIMITIVE_TOPOLOGY topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
  bool depth_bias = false, primitive_restart = false;
  // Depth bias set on the command list (D3D12Device::dynamic_depth_bias):
  // the variants differ only by the strip cut.
  bool dynamic_bias = false;
  // The color blend reads only the constant's alpha, on a device without
  // D3D12_BLEND_ALPHA_FACTOR: the blend factor is set as (a, a, a, a).
  bool alpha_constant = false;
  struct Variant {
    float constant, clamp, slope;
    uint32_t cut;
    ComPtr<ID3D12PipelineState> state;
  };
  std::vector<Variant> variants;
  uint32_t last_variant = 0;  // GraphicsState's last answer
  ComPtr<ID3D12PipelineState> state;  // compute, or graphics without variants
  std::string name;
  friend class D3D12Device;
};

class D3D12TimestampPool final : public TimestampPool {
 public:
  ComPtr<ID3D12QueryHeap> heap;
  ComPtr<ID3D12Resource> readback;  // ResolveTimestamps' copies, mapped
  const uint64_t* mapped = nullptr;
  friend class D3D12Device;
};

class D3D12BindingSet;

class D3D12BindingPool final : public BindingPool {
 public:
  uint32_t first = 0, size = 0, used = 0;  // in the shader-visible heap
  uint32_t max_sets = 0;
  std::vector<std::unique_ptr<D3D12BindingSet>> sets;
  uint32_t sets_used = 0;
};

class D3D12BindingSet {
 public:
  D3D12BindingLayout* layout = nullptr;
  uint32_t table = 0;  // first descriptor in the shader-visible heap
  std::vector<D3D12Sampler*> samplers;
  struct Dynamic {
    D3D12Buffer* buffer = nullptr;
    uint64_t offset = 0;
  };
  std::vector<Dynamic> dynamic;
  // Device-memory buffers in the table, for their states at each draw.
  struct Storage {
    D3D12Buffer* buffer = nullptr;
    bool write = false;
  };
  std::vector<Storage> storage;
  // The sampler table for `samplers`, and the sampler heap's generation it
  // was found in (the heap is emptied when it fills).
  uint32_t sampler_table = 0, sampler_generation = 0;
};

class D3D12CommandList final : public CommandList {
 public:
  explicit D3D12CommandList(D3D12Device* device) : device_(device) {}
  bool Init();
  ID3D12GraphicsCommandList* list() const { return list_.Get(); }
  // ID3D12GraphicsCommandList9 (RSSetDepthBias) is there.
  bool has_list9() const { return list9_ != nullptr; }
  // The GPU is done with what was recorded: the allocator, upload memory
  // and descriptors can be used again; readbacks are copied out.
  void Recycle();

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
  void* BeginNative() override;
  void EndNative() override;
  void WriteTimestamp(TimestampPool* pool, uint32_t index) override;
  void ResolveTimestamps(TimestampPool* pool, uint32_t first, uint32_t count) override;

  // Readback copies to finish once the GPU is done (Recycle).
  struct Readback {
    ID3D12Resource* staging;  // the list's upload ring's readback chunk
    uint64_t staging_offset;
    uint32_t staging_pitch;
    uint8_t* destination;
    uint32_t pitch, rows, slices, slice_pitch, staging_slice_pitch;
  };

 private:
  friend class D3D12Device;
  struct Upload {
    ID3D12Resource* resource = nullptr;
    uint64_t offset = 0;
    uint8_t* data = nullptr;
    D3D12_GPU_VIRTUAL_ADDRESS address = 0;
  };
  // `size` bytes of upload (or readback) memory for this list, aligned.
  Upload Allocate(uint64_t size, uint64_t alignment, bool readback = false);
  // Shader-visible descriptors for this list's own draws (blits).
  uint32_t AllocateDescriptors(uint32_t count);

  // States.
  void Require(D3D12Texture* texture, uint32_t subresource, D3D12_RESOURCE_STATES state);
  void RequireRange(D3D12Texture* texture, uint32_t aspect, uint32_t base_mip, uint32_t mips,
                    uint32_t base_layer, uint32_t layers, D3D12_RESOURCE_STATES state);
  void Require(D3D12Buffer* buffer, D3D12_RESOURCE_STATES state);
  void FlushBarriers();
  void UavBarrier(ID3D12Resource* resource);
  void RequireBoundBuffers(BindPoint point);

  // Sets the layout's root signature if it isn't (and everything bound
  // again); true if it did.
  bool UseLayout(BindPoint point, D3D12PipelineLayout* layout);
  void ApplyRoot(BindPoint point);
  void ApplySet(BindPoint point, uint32_t index);
  void BindGraphicsState();
  void ApplyBlendFactor();
  void SetVertexInfo(int32_t base_vertex, uint32_t base_instance);
  void ClearTarget(D3D12Texture* texture, Layout layout, const ClearRange& range,
                   const float color[4], bool depth, float depth_value, uint32_t stencil);
  void DrawBlit(D3D12Texture* src, D3D12Texture* dst, const TextureBlit& region, Filter filter);

  D3D12Device* device_;
  ComPtr<ID3D12CommandAllocator> allocator_;
  ComPtr<ID3D12GraphicsCommandList> list_;
  ComPtr<ID3D12GraphicsCommandList1> list1_;  // ResolveSubresourceRegion
  ComPtr<IUnknown> list9_;  // ID3D12GraphicsCommandList9: RSSetDepthBias (SetDynamicDepthBias)
  void SetDynamicDepthBias(float constant, float clamp, float slope);
  bool open_ = false;
  std::vector<D3D12_RESOURCE_BARRIER> barriers_;
  struct BufferState {
    D3D12_RESOURCE_STATES state;
    bool promoted_read;  // reached from COMMON by reads only: more reads add up
  };
  std::unordered_map<D3D12Buffer*, BufferState> buffer_states_;

  // Bound state, applied again when the root signature changes.
  struct Bound {
    D3D12PipelineLayout* layout = nullptr;  // the root signature set
    std::array<D3D12BindingSet*, 8> sets{};
    std::array<std::vector<uint32_t>, 8> offsets;
    std::array<uint32_t, 32> push{};
    uint32_t push_size = 0;
  };
  Bound bound_[2];
  D3D12Pipeline* pipeline_ = nullptr;          // graphics
  D3D12Pipeline* compute_pipeline_ = nullptr;
  D3D12Pipeline* applied_pipeline_ = nullptr;
  D3D12_VIEWPORT viewport_{};
  D3D12_RECT scissor_{};
  ID3D12PipelineState* applied_state_ = nullptr;
  float bias_[3] = {};
  // What RSSetDepthBias last got; invalid after Begin, EndNative and a
  // pipeline state change.
  float applied_bias_[3] = {};
  bool bias_applied_ = false;
  // SetBlendConstants' values and what OMSetBlendFactor last got (per
  // pipeline: D3D12Pipeline::alpha_constant).
  float blend_[4] = {};
  float applied_blend_[4] = {};
  bool blend_applied_ = false;
  IndexType index_type_ = IndexType::kUint16;
  int32_t vertex_info_[2] = {INT32_MIN, 0};
  bool rendering_ = false;
  D3D_PRIMITIVE_TOPOLOGY topology_ = D3D_PRIMITIVE_TOPOLOGY_UNDEFINED;

  // Memory the list writes for the GPU, in chunks used again on Recycle.
  struct Chunk {
    ComPtr<ID3D12Resource> resource;
    uint8_t* data = nullptr;
    uint64_t size = 0, used = 0;
    bool readback = false;
  };
  std::vector<Chunk> chunks_;
  std::vector<Readback> readbacks_;
  uint32_t descriptors_first_ = UINT32_MAX, descriptors_used_ = 0;  // shader-visible
};

class D3D12Device final : public Device {
 public:
  D3D12Device();
  ~D3D12Device() override;
  // Prefers a high-performance adapter.
  bool Init(IDXGIFactory4* factory, bool debug_layer);

  ID3D12Device* device() const { return device_.Get(); }
  ID3D12CommandQueue* queue() const { return queue_.Get(); }
  IDXGIAdapter1* adapter() const { return adapter_.Get(); }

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

  // One ExecuteCommandLists per list, so buffers start each in COMMON.
  // Returns the fence value that marks them done.
  uint64_t Submit(std::span<CommandList* const> lists);
  void WaitFor(uint64_t fence_value);
  // Released once the GPU is past everything submitted so far.
  void Defer(ComPtr<IUnknown> object);

  ID3D12DescriptorHeap* view_heap() const { return view_heap_.Get(); }
  ID3D12DescriptorHeap* sampler_heap() const { return sampler_heap_.Get(); }
  D3D12_CPU_DESCRIPTOR_HANDLE ViewCpu(uint32_t index) const;
  D3D12_GPU_DESCRIPTOR_HANDLE ViewGpu(uint32_t index) const;
  D3D12_GPU_DESCRIPTOR_HANDLE SamplerGpu(uint32_t index) const;
  uint32_t AllocateViewRange(uint32_t count);  // UINT32_MAX: full
  void FreeViewRange(uint32_t first, uint32_t count);
  // Made if new.
  uint32_t SamplerTable(D3D12BindingSet& set);
  ID3D12PipelineState* GraphicsState(D3D12Pipeline& pipeline, const float bias[3],
                                     uint32_t cut);
  ID3D12CommandSignature* dispatch_signature() const { return dispatch_signature_.Get(); }
  DescriptorAllocator& rtvs() { return rtvs_; }
  DescriptorAllocator& dsvs() { return dsvs_; }
  DescriptorAllocator& views() { return views_; }
  ID3D12PipelineState* BlitState(DXGI_FORMAT format);
  ID3D12RootSignature* blit_root() const { return blit_root_.Get(); }
  bool unaligned_block_textures() const { return unaligned_block_textures_; }
  bool dynamic_depth_bias() const { return dynamic_depth_bias_; }

 private:
  // `linked_vertex`: for a pixel shader, the vertex shader whose outputs
  // its inputs are declared as (d3d::LinkPixelInputs).
  bool CompileDxil(D3D12Shader& shader, std::span<const Specialization> specializations,
                   std::vector<uint8_t>& dxil, D3D12Shader* linked_vertex = nullptr,
                   std::span<const Specialization> vertex_specializations = {});
  // CompileDxil's work for a key no other thread is on: the disk cache, or
  // DXC (writing the cache).
  bool LoadOrCompileDxil(D3D12Shader& shader, const std::string& profile,
                         const std::vector<d3d::Define>& defines, uint64_t key,
                         std::vector<uint8_t>& dxil, D3D12Shader* linked_vertex);
  void LogMessages();
  bool CheckLayout(const D3D12Shader& shader, const D3D12PipelineLayout& layout);
  void CollectGarbage();
  bool InitBlit();

  ComPtr<IDXGIAdapter1> adapter_;
  ComPtr<ID3D12Device> device_;
  ComPtr<ID3D12InfoQueue> info_queue_;  // with the debug layer
  std::mutex messages_mutex_;           // LogMessages
  // CompileDxil's keys being compiled, and the DXIL once done.
  struct DxilJob {
    std::mutex mutex;
    std::condition_variable done_cv;
    bool done = false, ok = false;
    std::vector<uint8_t> dxil;
  };
  std::mutex dxil_jobs_mutex_;
  std::unordered_map<uint64_t, std::shared_ptr<DxilJob>> dxil_jobs_;
  ComPtr<ID3D12CommandQueue> queue_;
  ComPtr<ID3D12Fence> fence_;
  HANDLE fence_event_ = nullptr;
  uint64_t fence_value_ = 0;  // the last signaled
  std::mutex queue_mutex_;

  ComPtr<ID3D12DescriptorHeap> view_heap_, sampler_heap_;
  uint32_t view_increment_ = 0, sampler_increment_ = 0;
  static constexpr uint32_t kViewHeapSize = 1'000'000, kSamplerHeapSize = 2048;
  std::vector<std::pair<uint32_t, uint32_t>> view_free_;  // (first, count), by first
  std::mutex view_heap_mutex_;
  // Sampler tables by their samplers' ids.
  std::unordered_map<std::string, uint32_t> sampler_tables_;
  uint32_t sampler_used_ = 0, sampler_generation_ = 1;
  uint32_t next_sampler_id_ = 1;

  DescriptorAllocator views_, rtvs_, dsvs_;
  ComPtr<ID3D12CommandSignature> dispatch_signature_;
  std::unique_ptr<Dxc> dxc_;
  bool unaligned_block_textures_ = false;
  bool alpha_blend_factor_ = false;  // D3D12_BLEND_ALPHA_FACTOR (options 13)
  bool dynamic_depth_bias_ = false;  // options 16, and the list's RSSetDepthBias

  std::mutex immediate_mutex_;
  std::unique_ptr<D3D12CommandList> immediate_;

  // Released once the fence passes their value.
  std::deque<std::pair<uint64_t, ComPtr<IUnknown>>> garbage_;
  std::mutex garbage_mutex_;

  ComPtr<ID3D12RootSignature> blit_root_;
  std::unordered_map<DXGI_FORMAT, ComPtr<ID3D12PipelineState>> blit_states_;
  std::vector<uint8_t> blit_vs_, blit_ps_;
  std::mutex blit_mutex_;
};

}  // namespace renderer::gpu::d3d12
