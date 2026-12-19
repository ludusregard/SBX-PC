// The GPU layer: a Vulkan-shaped API with neutral names that the renderer's
// shared parts draw with. Each backend implements Device and CommandList.
// Enums saved in PipelineKey (Topology, CullMode, CompareOp, BlendFactor,
// BlendOp) use Vulkan's numbers, which are also Xenos's: don't renumber them.
// docs/renderer.md

#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace renderer::gpu {

enum class Api : uint32_t { kVulkan, kD3D12 };
const char* ApiName(Api api);
// The renderer_api setting's API; Vulkan when it's empty, unknown or not in
// this build.
Api SelectedApi();
// Vulkan always; D3D12 only in Windows builds.
bool HasBackend(Api api);

// ---- Plain values ----

struct Extent2D {
  uint32_t width = 0, height = 0;
  bool operator==(const Extent2D&) const = default;
};
struct Extent3D {
  uint32_t width = 0, height = 0, depth = 1;
  bool operator==(const Extent3D&) const = default;
};
struct Offset2D {
  int32_t x = 0, y = 0;
};
struct Offset3D {
  int32_t x = 0, y = 0, z = 0;
};
struct Rect2D {
  Offset2D offset;
  Extent2D extent;
};
struct Viewport {
  float x = 0, y = 0, width = 0, height = 0, min_depth = 0, max_depth = 1;
};

enum class Format : uint32_t {
  kUndefined,
  kR8Unorm,
  kR8G8Unorm,
  kR8G8B8A8Unorm,
  kB8G8R8A8Unorm,
  kA2B10G10R10Unorm,  // Vulkan's A2B10G10R10_UNORM_PACK32: DXGI R10G10B10A2_UNORM
  kR16Unorm,
  kR16G16Unorm,
  kR16G16B16A16Unorm,
  kR16Float,
  kR16G16Float,
  kR16G16B16A16Float,
  kR32Float,
  kR32G32Float,
  kR32G32B32A32Float,
  kR32Uint,
  kR32G32Uint,
  kD32FloatS8Uint,
  kBC1,  // RGBA
  kBC2,
  kBC3,
  kBC5,
  kBC7,
  kCount
};
bool IsBlockCompressed(Format format);
bool IsDepth(Format format);
// Bytes per pixel, or per 4x4 block for the compressed formats.
uint32_t BytesPerBlock(Format format);
// The DXGI_FORMAT number; 0 if none.
uint32_t DxgiFormat(Format format);
// The same for the DX10 header of the DDS dumps: 0 for formats not written
// as DDS.
uint32_t DdsDxgiFormat(Format format);
const char* FormatName(Format format);

enum class SampleCount : uint32_t { k1 = 1, k2 = 2, k4 = 4, k8 = 8, k16 = 16 };

enum AspectBits : uint32_t { kAspectColor = 1, kAspectDepth = 2, kAspectStencil = 4 };
constexpr uint32_t kAspectDepthStencil = kAspectDepth | kAspectStencil;

// Image layouts (Vulkan), resource states (D3D12).
enum class Layout : uint32_t {
  kUndefined,
  kGeneral,  // storage image reads and writes
  kColorTarget,
  kDepthTarget,
  kDepthRead,
  kShaderRead,
  kCopySource,
  kCopyDest,
  kPresent,
};

// Pipeline stages and memory accesses for explicit barriers; the backends
// that don't need them ignore them. kAll with kAccessAll waits for
// everything before (the renderer's usual Transition).
enum SyncBits : uint32_t {
  kSyncTop = 1 << 0,
  kSyncDrawIndirect = 1 << 1,
  kSyncVertexShader = 1 << 2,
  kSyncPixelShader = 1 << 3,
  kSyncColorOutput = 1 << 4,
  kSyncComputeShader = 1 << 5,
  kSyncTransfer = 1 << 6,
  kSyncBottom = 1 << 7,
  kSyncAll = 1 << 8,
};
enum AccessBits : uint32_t {
  kAccessNone = 0,
  kAccessIndirectRead = 1 << 0,
  kAccessShaderRead = 1 << 1,
  kAccessShaderWrite = 1 << 2,
  kAccessColorRead = 1 << 3,
  kAccessColorWrite = 1 << 4,
  kAccessTransferRead = 1 << 5,
  kAccessTransferWrite = 1 << 6,
  kAccessMemoryRead = 1 << 7,
  kAccessMemoryWrite = 1 << 8,
};
constexpr uint32_t kAccessAll = kAccessMemoryRead | kAccessMemoryWrite;

// ---- Resources ----

enum class Memory : uint32_t {
  kDevice,    // GPU only
  kUpload,    // CPU writes, GPU reads; mapped while it lives (coherent)
  kReadback,  // GPU writes, CPU reads; mapped while it lives
};

enum BufferUsageBits : uint32_t {
  kBufferUniform = 1 << 0,
  kBufferStorage = 1 << 1,
  kBufferIndex = 1 << 2,
  kBufferIndirect = 1 << 3,
  kBufferCopySource = 1 << 4,
  kBufferCopyDest = 1 << 5,
};

struct BufferDesc {
  uint64_t size = 0;
  uint32_t usage = 0;
  Memory memory = Memory::kDevice;
  const char* name = nullptr;
};

class Buffer {
 public:
  virtual ~Buffer() = default;
  uint64_t size() const { return size_; }
  // The memory it took (at least size()), for gpu_memory's counts.
  uint64_t allocated() const { return allocated_; }
  Memory memory() const { return memory_; }
  // kUpload and kReadback: the mapped bytes; null for kDevice.
  uint8_t* mapped() const { return mapped_; }

 protected:
  uint64_t size_ = 0, allocated_ = 0;
  Memory memory_ = Memory::kDevice;
  uint8_t* mapped_ = nullptr;
};

enum class TextureType : uint32_t { k2D, k3D };
enum class ViewType : uint32_t { k2D, k2DArray, k3D, kCube };

enum TextureUsageBits : uint32_t {
  kTextureSampled = 1 << 0,
  kTextureStorage = 1 << 1,
  kTextureColorTarget = 1 << 2,
  kTextureDepthTarget = 1 << 3,
  kTextureCopySource = 1 << 4,
  kTextureCopyDest = 1 << 5,
};

struct TextureDesc {
  TextureType type = TextureType::k2D;
  Format format = Format::kUndefined;
  Extent3D extent;
  uint32_t layers = 1;
  uint32_t mips = 1;
  SampleCount samples = SampleCount::k1;
  uint32_t usage = 0;
  bool cube_compatible = false;
  const char* name = nullptr;
};

class Texture {
 public:
  virtual ~Texture() = default;
  const TextureDesc& desc() const { return desc_; }
  uint64_t allocated() const { return allocated_; }

 protected:
  TextureDesc desc_;
  uint64_t allocated_ = 0;
};

enum class Swizzle : uint8_t { kIdentity, kZero, kOne, kR, kG, kB, kA };

struct TextureViewDesc {
  ViewType type = ViewType::k2D;
  Format format = Format::kUndefined;  // undefined: the texture's
  uint32_t aspect = kAspectColor;
  uint32_t base_mip = 0, mips = UINT32_MAX;      // UINT32_MAX: to the last
  uint32_t base_layer = 0, layers = UINT32_MAX;  // UINT32_MAX: to the last
  Swizzle swizzle[4] = {};                       // per component (r, g, b, a)
};

class TextureView {
 public:
  virtual ~TextureView() = default;
  Texture* texture() const { return texture_; }
  const TextureViewDesc& desc() const { return desc_; }

 protected:
  Texture* texture_ = nullptr;
  TextureViewDesc desc_;
};

enum class Filter : uint32_t { kNearest, kLinear };
enum class MipFilter : uint32_t { kNearest, kLinear };
enum class AddressMode : uint32_t {
  kRepeat,
  kMirroredRepeat,
  kClampToEdge,
  kClampToBorder,
  kMirrorClampToEdge,
};
enum class BorderColor : uint32_t { kTransparentBlack, kOpaqueBlack, kOpaqueWhite };

struct SamplerDesc {
  Filter mag = Filter::kNearest, min = Filter::kNearest;
  MipFilter mip = MipFilter::kNearest;
  AddressMode address_u = AddressMode::kRepeat, address_v = AddressMode::kRepeat,
              address_w = AddressMode::kRepeat;
  float mip_lod_bias = 0;
  float max_anisotropy = 0;  // 0 or 1: off
  float min_lod = 0;
  float max_lod = 0;                             // kNoLodClamp: every level
  static constexpr float kNoLodClamp = 1000.0f;  // Vulkan's VK_LOD_CLAMP_NONE
  BorderColor border = BorderColor::kTransparentBlack;
};

class Sampler {
 public:
  virtual ~Sampler() = default;
};

// ---- Shaders and pipelines ----

enum ShaderStageBits : uint32_t {
  kStageVertex = 1 << 0,
  kStagePixel = 1 << 1,
  kStageCompute = 1 << 2,
};

// A shader from SPIR-V; D3D12 cross-compiles it (shader_cross.h). The words
// are copied.
class Shader {
 public:
  virtual ~Shader() = default;
  uint32_t stage() const { return stage_; }

 protected:
  uint32_t stage_ = 0;
};

// A specialization constant's value for a pipeline: bools and ints as
// 32-bit words, floats as their bits.
struct Specialization {
  uint32_t id = 0;
  uint32_t value = 0;
};

enum class BindingType : uint32_t {
  kSampledTexture,
  kSampler,
  kCombinedTextureSampler,  // GLSL's sampler2D: on D3D a texture and a sampler register each
  kStorageTexture,
  kUniformBufferDynamic,  // the offset is given when the set is bound
  kStorageBuffer,
};

struct BindingDesc {
  uint32_t binding = 0;
  BindingType type = BindingType::kSampledTexture;
  uint32_t count = 1;
  uint32_t stages = 0;
  // kStorageBuffer: the shaders only read it (GLSL's readonly). D3D reads
  // it through a shader resource view: one in upload memory (the guest
  // memory's mirror) can't be an unordered access view.
  bool read_only = false;
};

class BindingLayout {
 public:
  virtual ~BindingLayout() = default;
  const std::vector<BindingDesc>& bindings() const { return bindings_; }

 protected:
  std::vector<BindingDesc> bindings_;
};

struct PushConstantRange {
  uint32_t stages = 0;
  uint32_t offset = 0;
  uint32_t size = 0;  // 0: none; at most 128 bytes
};

class PipelineLayout {
 public:
  virtual ~PipelineLayout() = default;
};

// How many bindings of each type a pool holds, and how many sets.
struct BindingPoolDesc {
  uint32_t max_sets = 0;
  struct Size {
    BindingType type;
    uint32_t count;
  };
  std::vector<Size> sizes;
};

class BindingPool {
 public:
  virtual ~BindingPool() = default;
};

// An opaque handle: never deleted, only given back by ResetPool.
class BindingSet;

// One binding (or array element) written into a set.
struct BindingWrite {
  BindingSet* set = nullptr;
  uint32_t binding = 0;
  uint32_t element = 0;
  BindingType type = BindingType::kSampledTexture;
  TextureView* view = nullptr;  // textures; kStorageTexture: a view of one mip
  // A sampled texture's layout: kShaderRead, or kDepthRead / kGeneral when
  // read in place. Storage textures are always kGeneral.
  Layout layout = Layout::kShaderRead;
  Sampler* sampler = nullptr;  // samplers, combined
  Buffer* buffer = nullptr;    // buffers
  uint64_t offset = 0;
  uint64_t range = UINT64_MAX;  // UINT64_MAX: to the end
};

// Topology, CullMode, CompareOp, BlendFactor and BlendOp: Vulkan's numbers.
enum class Topology : uint32_t {
  kPointList = 0,
  kLineList = 1,
  kLineStrip = 2,
  kTriangleList = 3,
  kTriangleStrip = 4,
  kTriangleFan = 5,  // D3D12 draws fans through an index list
};
enum class CullMode : uint32_t { kNone = 0, kFront = 1, kBack = 2 };
enum class CompareOp : uint32_t {
  kNever = 0,
  kLess = 1,
  kEqual = 2,
  kLessOrEqual = 3,
  kGreater = 4,
  kNotEqual = 5,
  kGreaterOrEqual = 6,
  kAlways = 7,
};
enum class BlendFactor : uint32_t {
  kZero = 0,
  kOne = 1,
  kSrcColor = 2,
  kOneMinusSrcColor = 3,
  kDstColor = 4,
  kOneMinusDstColor = 5,
  kSrcAlpha = 6,
  kOneMinusSrcAlpha = 7,
  kDstAlpha = 8,
  kOneMinusDstAlpha = 9,
  kConstantColor = 10,
  kOneMinusConstantColor = 11,
  kConstantAlpha = 12,
  kOneMinusConstantAlpha = 13,
  kSrcAlphaSaturate = 14,
};
enum class BlendOp : uint32_t {
  kAdd = 0,
  kSubtract = 1,
  kReverseSubtract = 2,
  kMin = 3,
  kMax = 4,
};
enum ColorWriteBits : uint32_t {
  kWriteR = 1,
  kWriteG = 2,
  kWriteB = 4,
  kWriteA = 8,
  kWriteAll = 15,
};

struct BlendState {
  bool enable = false;
  BlendFactor src_color = BlendFactor::kOne, dst_color = BlendFactor::kZero;
  BlendOp color_op = BlendOp::kAdd;
  BlendFactor src_alpha = BlendFactor::kOne, dst_alpha = BlendFactor::kZero;
  BlendOp alpha_op = BlendOp::kAdd;
  uint32_t write_mask = kWriteAll;
};

struct ShaderStage {
  Shader* shader = nullptr;
  std::span<const Specialization> specializations;
};

constexpr uint32_t kMaxColorTargets = 4;

// Viewport and scissor are always set per draw (CommandList); depth bias
// and blend constants too, with dynamic_bias_and_blend, when depth_bias / a
// blend uses them.
struct GraphicsPipelineDesc {
  PipelineLayout* layout = nullptr;
  ShaderStage vertex, pixel;  // pixel.shader null: depth only
  Topology topology = Topology::kTriangleList;
  bool primitive_restart = false;
  CullMode cull = CullMode::kNone;
  bool front_clockwise = false;
  float line_width = 1.0f;  // more than 1 only with DeviceCaps::wide_lines
  // The target's size in pixels the lines are drawn for (D3D12 draws wide
  // lines as quads, from it); 0: unknown, one pixel.
  float line_target[2] = {};
  bool depth_bias = false;
  SampleCount samples = SampleCount::k1;
  bool depth_test = false, depth_write = false;
  CompareOp depth_compare = CompareOp::kAlways;
  uint32_t color_count = 0;
  Format color_formats[kMaxColorTargets] = {};
  BlendState blend[kMaxColorTargets];
  Format depth_format = Format::kUndefined;  // with stencil if it has one
  // Depth bias and blend constants set per draw (else fixed at 0).
  bool dynamic_bias_and_blend = true;
  const char* name = nullptr;
};

struct ComputePipelineDesc {
  PipelineLayout* layout = nullptr;
  ShaderStage compute;
  const char* name = nullptr;
};

class Pipeline {
 public:
  virtual ~Pipeline() = default;
  bool compute() const { return compute_; }

 protected:
  bool compute_ = false;
};

// ---- GPU timing ----

// Timestamp slots: command lists write the GPU's clock into them, and the
// device reads them once the lists' submission is done.
class TimestampPool {
 public:
  virtual ~TimestampPool() = default;
  uint32_t count() const { return count_; }
  // Nanoseconds per tick.
  double period_ns() const { return period_ns_; }

 protected:
  uint32_t count_ = 0;
  double period_ns_ = 0;
};

// ---- Commands ----

enum class LoadOp : uint32_t { kLoad, kClear, kDontCare };

struct ColorAttachment {
  TextureView* view = nullptr;
  LoadOp load = LoadOp::kLoad;
  float clear[4] = {};
  // For integer formats: clear_uint instead of clear.
  bool clear_is_uint = false;
  uint32_t clear_uint[4] = {};
};
struct DepthAttachment {
  TextureView* view = nullptr;  // depth and stencil
  LoadOp load = LoadOp::kLoad;
  bool store = true;  // false: the contents aren't needed after the rendering
  float clear_depth = 0;
  uint32_t clear_stencil = 0;
};
struct RenderingDesc {
  Rect2D area;
  uint32_t color_count = 0;
  ColorAttachment colors[kMaxColorTargets];
  DepthAttachment depth;  // view null: none
};

enum class BindPoint : uint32_t { kGraphics, kCompute };
enum class IndexType : uint32_t { kUint16, kUint32 };

struct TextureBarrier {
  Texture* texture = nullptr;
  uint32_t aspect = kAspectColor;
  Layout old_layout = Layout::kUndefined, new_layout = Layout::kUndefined;
  uint32_t src_access = kAccessAll, dst_access = kAccessAll;
  uint32_t base_mip = 0, mips = UINT32_MAX;
  uint32_t base_layer = 0, layers = UINT32_MAX;
};

struct TextureSubresource {
  uint32_t aspect = kAspectColor;
  uint32_t mip = 0;
  uint32_t base_layer = 0, layers = 1;
};

struct BufferTextureCopy {
  uint64_t buffer_offset = 0;
  uint32_t buffer_row_pixels = 0;  // 0: tightly packed (as Vulkan's bufferRowLength)
  uint32_t buffer_image_rows = 0;  // 0: tightly packed (bufferImageHeight)
  TextureSubresource subresource;
  Offset3D offset;
  Extent3D extent;
};

struct TextureCopy {
  TextureSubresource src, dst;
  Offset3D src_offset, dst_offset;
  Extent3D extent;
};

struct TextureBlit {
  TextureSubresource src, dst;
  Offset3D src_offsets[2], dst_offsets[2];
};

struct BufferCopy {
  uint64_t src_offset = 0, dst_offset = 0, size = 0;
};

struct ClearRange {
  uint32_t aspect = kAspectColor;
  uint32_t base_mip = 0, mips = UINT32_MAX;
  uint32_t base_layer = 0, layers = UINT32_MAX;
};

class CommandList {
 public:
  virtual ~CommandList() = default;

  // Recording: Begin after the list's last submission is done (the
  // device's ResetCommandList), End before it's submitted.
  virtual void Begin() = 0;
  virtual void End() = 0;

  virtual void BeginRendering(const RenderingDesc& desc) = 0;
  virtual void EndRendering() = 0;

  virtual void BindPipeline(Pipeline* pipeline) = 0;
  virtual void BindSets(BindPoint point, PipelineLayout* layout, uint32_t first,
                        std::span<BindingSet* const> sets,
                        std::span<const uint32_t> dynamic_offsets = {}) = 0;
  virtual void PushConstants(PipelineLayout* layout, uint32_t stages, uint32_t offset,
                             uint32_t size, const void* data) = 0;

  virtual void SetViewport(const Viewport& viewport) = 0;
  virtual void SetScissor(const Rect2D& scissor) = 0;
  virtual void SetDepthBias(float constant, float clamp, float slope) = 0;
  virtual void SetBlendConstants(const float constants[4]) = 0;

  virtual void BindIndexBuffer(Buffer* buffer, uint64_t offset, IndexType type) = 0;
  virtual void Draw(uint32_t vertices, uint32_t instances, uint32_t first_vertex,
                    uint32_t first_instance) = 0;
  virtual void DrawIndexed(uint32_t indices, uint32_t instances, uint32_t first_index,
                           int32_t vertex_offset, uint32_t first_instance) = 0;
  virtual void Dispatch(uint32_t x, uint32_t y, uint32_t z) = 0;
  virtual void DispatchIndirect(Buffer* buffer, uint64_t offset) = 0;

  // Waits for `src` accesses in `src_sync` stages before `dst` ones in
  // `dst_sync`, changing the textures' layouts.
  virtual void Barrier(uint32_t src_sync, uint32_t dst_sync,
                       std::span<const TextureBarrier> textures, uint32_t memory_src_access = 0,
                       uint32_t memory_dst_access = 0) = 0;
  // Changes a texture's layout (`layout`, updated), waiting for everything
  // before; nothing if it's in it already.
  void Transition(Texture* texture, uint32_t aspect, Layout& layout, Layout wanted);

  virtual void CopyBufferToTexture(Buffer* buffer, Texture* texture, Layout layout,
                                   std::span<const BufferTextureCopy> regions) = 0;
  virtual void CopyTextureToBuffer(Texture* texture, Layout layout, Buffer* buffer,
                                   std::span<const BufferTextureCopy> regions) = 0;
  virtual void CopyTexture(Texture* src, Layout src_layout, Texture* dst, Layout dst_layout,
                           std::span<const TextureCopy> regions) = 0;
  // Scaled copies: Vulkan blits, a draw on D3D12.
  virtual void BlitTexture(Texture* src, Layout src_layout, Texture* dst, Layout dst_layout,
                           std::span<const TextureBlit> regions, Filter filter) = 0;
  // Multisampled to one sample (color).
  virtual void ResolveTexture(Texture* src, Layout src_layout, Texture* dst, Layout dst_layout,
                              const TextureSubresource& src_sub, const TextureSubresource& dst_sub,
                              Offset3D src_offset, Offset3D dst_offset, Extent3D extent) = 0;
  virtual void ClearColorTexture(Texture* texture, Layout layout, const float color[4],
                                 const ClearRange& range) = 0;
  virtual void ClearDepthStencilTexture(Texture* texture, Layout layout, float depth,
                                        uint32_t stencil, const ClearRange& range) = 0;
  virtual void UpdateBuffer(Buffer* buffer, uint64_t offset, uint64_t size, const void* data) = 0;
  // Buffer to buffer (kBufferCopySource to kBufferCopyDest). Later reads
  // need a barrier from kAccessTransferWrite (D3D12: the destination is left
  // in its common state, for the next list to promote).
  virtual void CopyBuffer(Buffer* src, Buffer* dst, std::span<const BufferCopy> regions) = 0;
  virtual void FillBuffer(Buffer* buffer, uint64_t offset, uint64_t size, uint32_t value) = 0;

  // GPU timing. Reset before the slots are written in a list (not inside
  // BeginRendering); a slot gets the time the GPU finished everything before
  // it; Resolve after the list's last write (D3D12 copies them out then).
  virtual void ResetTimestamps(TimestampPool* pool, uint32_t first, uint32_t count) {}
  virtual void WriteTimestamp(TimestampPool* pool, uint32_t index) {}
  virtual void ResolveTimestamps(TimestampPool* pool, uint32_t first, uint32_t count) {}

  // Work recorded straight into the API's list by another library (the
  // upscalers' SDKs). BeginNative records the barriers asked for so far and
  // returns the list (VkCommandBuffer, ID3D12GraphicsCommandList*); after
  // the library is done, EndNative forgets what was bound, which it may
  // have changed. Not inside BeginRendering.
  virtual void* BeginNative() = 0;
  virtual void EndNative() = 0;
};

// ---- The device ----

struct DeviceCaps {
  Api api = Api::kVulkan;
  std::string adapter_name;
  uint32_t vendor_id = 0, device_id = 0;
  uint64_t max_storage_buffer_range = 0;
  uint32_t min_uniform_buffer_offset_alignment = 256;
  bool clip_distance = false, cull_distance = false, demote_to_helper_invocation = false;
  bool sampler_anisotropy = false, sampler_mirror_clamp_to_edge = false;
  float max_sampler_anisotropy = 1.0f;
  bool wide_lines = false;
  float max_line_width = 1.0f;
  bool triangle_fans = true;  // false: draw fans as indexed lists
  // The most samples a color target (16F and 32_32 uint), a depth-stencil
  // target, and their sampled views all take: 1, 2, 4 or 8.
  uint32_t max_samples = 4;
};

class Device {
 public:
  virtual ~Device() = default;
  const DeviceCaps& caps() const { return caps_; }

  // What's made here is tracked until destroyed, so a back-end switch can
  // destroy what's left (DestroyLeftovers) instead of each owner doing so.
  Buffer* CreateBuffer(const BufferDesc& desc) {
    return Track(DoCreateBuffer(desc), Kind::kBuffer);
  }
  Texture* CreateTexture(const TextureDesc& desc) {
    return Track(DoCreateTexture(desc), Kind::kTexture);
  }
  TextureView* CreateView(Texture* texture, const TextureViewDesc& desc) {
    return Track(DoCreateView(texture, desc), Kind::kView);
  }
  Sampler* CreateSampler(const SamplerDesc& desc) {
    return Track(DoCreateSampler(desc), Kind::kSampler);
  }
  // `words` SPIR-V words; null if it can't be made.
  Shader* CreateShader(uint32_t stage, const uint32_t* spirv, size_t words,
                       const char* name = nullptr) {
    return Track(DoCreateShader(stage, spirv, words, name), Kind::kShader);
  }
  BindingLayout* CreateBindingLayout(std::span<const BindingDesc> bindings) {
    return Track(DoCreateBindingLayout(bindings), Kind::kBindingLayout);
  }
  PipelineLayout* CreatePipelineLayout(std::span<BindingLayout* const> sets,
                                       const PushConstantRange& push = {}) {
    return Track(DoCreatePipelineLayout(sets, push), Kind::kPipelineLayout);
  }
  // Any thread (the pipeline warm-up makes them on a worker).
  Pipeline* CreateGraphicsPipeline(const GraphicsPipelineDesc& desc) {
    return Track(DoCreateGraphicsPipeline(desc), Kind::kPipeline);
  }
  Pipeline* CreateComputePipeline(const ComputePipelineDesc& desc) {
    return Track(DoCreateComputePipeline(desc), Kind::kPipeline);
  }
  BindingPool* CreateBindingPool(const BindingPoolDesc& desc) {
    return Track(DoCreateBindingPool(desc), Kind::kBindingPool);
  }
  // Null when the pool is full.
  virtual BindingSet* AllocateSet(BindingPool* pool, BindingLayout* layout) = 0;
  // Frees every set the pool gave out.
  virtual void ResetPool(BindingPool* pool) = 0;
  virtual void WriteBindings(std::span<const BindingWrite> writes) = 0;

  // Right away: the caller makes sure the GPU is done with it.
  void Destroy(Buffer* buffer) { Untrack(buffer), DoDestroy(buffer); }
  void Destroy(Texture* texture) { Untrack(texture), DoDestroy(texture); }
  void Destroy(TextureView* view) { Untrack(view), DoDestroy(view); }
  void Destroy(Sampler* sampler) { Untrack(sampler), DoDestroy(sampler); }
  void Destroy(Shader* shader) { Untrack(shader), DoDestroy(shader); }
  void Destroy(BindingLayout* layout) { Untrack(layout), DoDestroy(layout); }
  void Destroy(PipelineLayout* layout) { Untrack(layout), DoDestroy(layout); }
  void Destroy(Pipeline* pipeline) { Untrack(pipeline), DoDestroy(pipeline); }
  void Destroy(BindingPool* pool) { Untrack(pool), DoDestroy(pool); }

  // The pipeline cache (the driver's, or the shader cache on D3D12). Load
  // returns false, ignored, if the data isn't this device and driver's.
  // Once, before any pipeline.
  virtual bool LoadPipelineCache(const std::vector<uint8_t>& data) = 0;
  virtual std::vector<uint8_t> PipelineCacheData() = 0;

  // A command list the caller records and hands to the frame's submission;
  // Reset before each Begin.
  CommandList* CreateCommandList() { return Track(DoCreateCommandList(), Kind::kCommandList); }
  virtual void ResetCommandList(CommandList* commands) = 0;
  void Destroy(CommandList* commands) { Untrack(commands), DoDestroy(commands); }

  // `count` timestamp slots; null where the device or its queue can't time.
  TimestampPool* CreateTimestampPool(uint32_t count) {
    return Track(DoCreateTimestampPool(count), Kind::kTimestampPool);
  }
  void Destroy(TimestampPool* pool) { Untrack(pool), DoDestroy(pool); }
  // Slots [first, first + count) in ticks, once the lists that wrote them
  // are done (and resolved them). False if any isn't there.
  virtual bool ReadTimestamps(TimestampPool* pool, uint32_t first, uint32_t count,
                              uint64_t* ticks) {
    return false;
  }

  // Recorded, submitted and waited for at once (start-up uploads).
  virtual CommandList* BeginImmediate() = 0;
  virtual void SubmitImmediate(CommandList* commands) = 0;
  virtual void WaitIdle() = 0;

  // Destroys everything made here and not destroyed yet (after WaitIdle),
  // pipelines first and buffers last. Returns how many.
  size_t DestroyLeftovers() {
    std::unordered_map<void*, Kind> live;
    {
      std::lock_guard lock(live_mutex_);
      live.swap(live_);
    }
    for (int k = 0; k <= int(Kind::kCommandList); k++) {
      for (const auto& [object, kind] : live) {
        if (int(kind) != k) {
          continue;
        }
        switch (kind) {
          case Kind::kPipeline: DoDestroy(static_cast<Pipeline*>(object)); break;
          case Kind::kPipelineLayout: DoDestroy(static_cast<PipelineLayout*>(object)); break;
          case Kind::kBindingLayout: DoDestroy(static_cast<BindingLayout*>(object)); break;
          case Kind::kBindingPool: DoDestroy(static_cast<BindingPool*>(object)); break;
          case Kind::kTimestampPool: DoDestroy(static_cast<TimestampPool*>(object)); break;
          case Kind::kView: DoDestroy(static_cast<TextureView*>(object)); break;
          case Kind::kSampler: DoDestroy(static_cast<Sampler*>(object)); break;
          case Kind::kShader: DoDestroy(static_cast<Shader*>(object)); break;
          case Kind::kTexture: DoDestroy(static_cast<Texture*>(object)); break;
          case Kind::kBuffer: DoDestroy(static_cast<Buffer*>(object)); break;
          case Kind::kCommandList: DoDestroy(static_cast<CommandList*>(object)); break;
        }
      }
    }
    return live.size();
  }

 protected:
  virtual Buffer* DoCreateBuffer(const BufferDesc& desc) = 0;
  virtual Texture* DoCreateTexture(const TextureDesc& desc) = 0;
  virtual TextureView* DoCreateView(Texture* texture, const TextureViewDesc& desc) = 0;
  virtual Sampler* DoCreateSampler(const SamplerDesc& desc) = 0;
  virtual Shader* DoCreateShader(uint32_t stage, const uint32_t* spirv, size_t words,
                                 const char* name) = 0;
  virtual BindingLayout* DoCreateBindingLayout(std::span<const BindingDesc> bindings) = 0;
  virtual PipelineLayout* DoCreatePipelineLayout(std::span<BindingLayout* const> sets,
                                                 const PushConstantRange& push) = 0;
  virtual Pipeline* DoCreateGraphicsPipeline(const GraphicsPipelineDesc& desc) = 0;
  virtual Pipeline* DoCreateComputePipeline(const ComputePipelineDesc& desc) = 0;
  virtual BindingPool* DoCreateBindingPool(const BindingPoolDesc& desc) = 0;
  virtual CommandList* DoCreateCommandList() = 0;
  virtual TimestampPool* DoCreateTimestampPool(uint32_t count) { return nullptr; }
  virtual void DoDestroy(TimestampPool* pool) { delete pool; }
  virtual void DoDestroy(Buffer* buffer) = 0;
  virtual void DoDestroy(Texture* texture) = 0;
  virtual void DoDestroy(TextureView* view) = 0;
  virtual void DoDestroy(Sampler* sampler) = 0;
  virtual void DoDestroy(Shader* shader) = 0;
  virtual void DoDestroy(BindingLayout* layout) = 0;
  virtual void DoDestroy(PipelineLayout* layout) = 0;
  virtual void DoDestroy(Pipeline* pipeline) = 0;
  virtual void DoDestroy(BindingPool* pool) = 0;
  virtual void DoDestroy(CommandList* commands) = 0;

  DeviceCaps caps_;

 private:
  // DestroyLeftovers' order.
  enum class Kind : uint8_t {
    kPipeline,
    kPipelineLayout,
    kBindingLayout,
    kBindingPool,
    kTimestampPool,
    kView,
    kSampler,
    kShader,
    kTexture,
    kBuffer,
    kCommandList,
  };
  template <typename T>
  T* Track(T* object, Kind kind) {
    if (object) {
      std::lock_guard lock(live_mutex_);
      live_[object] = kind;
    }
    return object;
  }
  void Untrack(void* object) {
    if (object) {
      std::lock_guard lock(live_mutex_);
      live_.erase(object);
    }
  }
  std::mutex live_mutex_;
  std::unordered_map<void*, Kind> live_;
};

template <typename T>
void DestroyAndClear(Device* device, T*& object) {
  if (object) {
    device->Destroy(object);
    object = nullptr;
  }
}

}  // namespace renderer::gpu
