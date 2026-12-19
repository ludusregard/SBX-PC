// The D3D12 device (gpu_d3d12.h); the command list is in
// gpu_d3d12_commands.cpp.

#include "renderer/d3d12/gpu_d3d12.h"

#include "renderer/d3d12/dxc.h"
#include "renderer/disk_cache.h"

#include "base/log.h"
#include "base/settings.h"

#include "base/hash.h"


#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <memory>

SBX_SETTING_BOOL(native_renderer_d3d12_dynamic_depth_bias, true, "Renderer", "Caching",
                 "D3D12: depth bias set per draw where the GPU allows, not one pipeline per "
                 "bias value.");

namespace renderer::gpu::d3d12 {
namespace {

// Newer than some SDK headers (MinGW's): D3D12_FEATURE_D3D12_OPTIONS8.
constexpr D3D12_FEATURE kFeatureOptions8 = D3D12_FEATURE(36);
struct FeatureOptions8 {
  BOOL unaligned_block_textures = FALSE;
};
// D3D12_FEATURE_D3D12_OPTIONS13 and its blend factors (Agility SDK 1.608).
constexpr D3D12_FEATURE kFeatureOptions13 = D3D12_FEATURE(42);
struct FeatureOptions13 {
  BOOL unrestricted_buffer_texture_copy_pitch = FALSE;
  BOOL unrestricted_vertex_element_alignment = FALSE;
  BOOL inverted_viewport_height_flips_y = FALSE;
  BOOL inverted_viewport_depth_flips_z = FALSE;
  BOOL texture_copy_between_dimensions = FALSE;
  BOOL alpha_blend_factor = FALSE;
};
constexpr D3D12_BLEND kBlendAlphaFactor = D3D12_BLEND(20);
constexpr D3D12_BLEND kBlendInvAlphaFactor = D3D12_BLEND(21);
// D3D12_FEATURE_D3D12_OPTIONS16 (Agility SDK 1.608): depth bias set on the
// command list (ID3D12GraphicsCommandList9::RSSetDepthBias) for pipelines
// made with D3D12_PIPELINE_STATE_FLAG_DYNAMIC_DEPTH_BIAS.
constexpr D3D12_FEATURE kFeatureOptions16 = D3D12_FEATURE(45);
struct FeatureOptions16 {
  BOOL dynamic_depth_bias = FALSE;
  BOOL gpu_upload_heap = FALSE;
};
// D3D12_PIPELINE_STATE_FLAG_DYNAMIC_DEPTH_BIAS.
constexpr UINT kPipelineDynamicDepthBias = 0x4;

// Scaled BlitTexture and the presenter: one triangle over the target region.
// Root constants are the source's UV origin and size.
constexpr char kBlitSource[] = R"(
cbuffer Region : register(b0) { float2 uv_origin; float2 uv_size; };
Texture2D<float4> source : register(t0);
SamplerState point_sampler : register(s0);
SamplerState linear_sampler : register(s1);
struct Out { float4 position : SV_Position; float2 uv : TEXCOORD0; };
Out vs_main(uint id : SV_VertexID) {
  Out o;
  float2 corner = float2((id << 1) & 2, id & 2);
  o.position = float4(corner * float2(2, -2) + float2(-1, 1), 0, 1);
  o.uv = uv_origin + corner * uv_size;
  return o;
}
cbuffer Filter : register(b1) { uint use_linear; };
float4 ps_main(Out i) : SV_Target {
  return use_linear ? source.SampleLevel(linear_sampler, i.uv, 0)
                    : source.SampleLevel(point_sampler, i.uv, 0);
}
)";

// `alpha_factor`: the device has D3D12_BLEND_ALPHA_FACTOR.
D3D12_BLEND ToD3D12(BlendFactor factor, bool alpha, bool alpha_factor) {
  switch (factor) {
    case BlendFactor::kZero: return D3D12_BLEND_ZERO;
    case BlendFactor::kOne: return D3D12_BLEND_ONE;
    case BlendFactor::kSrcColor: return alpha ? D3D12_BLEND_SRC_ALPHA : D3D12_BLEND_SRC_COLOR;
    case BlendFactor::kOneMinusSrcColor:
      return alpha ? D3D12_BLEND_INV_SRC_ALPHA : D3D12_BLEND_INV_SRC_COLOR;
    case BlendFactor::kDstColor: return alpha ? D3D12_BLEND_DEST_ALPHA : D3D12_BLEND_DEST_COLOR;
    case BlendFactor::kOneMinusDstColor:
      return alpha ? D3D12_BLEND_INV_DEST_ALPHA : D3D12_BLEND_INV_DEST_COLOR;
    case BlendFactor::kSrcAlpha: return D3D12_BLEND_SRC_ALPHA;
    case BlendFactor::kOneMinusSrcAlpha: return D3D12_BLEND_INV_SRC_ALPHA;
    case BlendFactor::kDstAlpha: return D3D12_BLEND_DEST_ALPHA;
    case BlendFactor::kOneMinusDstAlpha: return D3D12_BLEND_INV_DEST_ALPHA;
    // Without ALPHA_FACTOR the constant alpha is the blend factor given as
    // (a, a, a, a) (D3D12Pipeline::alpha_constant).
    case BlendFactor::kConstantColor: return D3D12_BLEND_BLEND_FACTOR;
    case BlendFactor::kConstantAlpha:
      return !alpha && alpha_factor ? kBlendAlphaFactor : D3D12_BLEND_BLEND_FACTOR;
    case BlendFactor::kOneMinusConstantColor: return D3D12_BLEND_INV_BLEND_FACTOR;
    case BlendFactor::kOneMinusConstantAlpha:
      return !alpha && alpha_factor ? kBlendInvAlphaFactor : D3D12_BLEND_INV_BLEND_FACTOR;
    case BlendFactor::kSrcAlphaSaturate: return D3D12_BLEND_SRC_ALPHA_SAT;
  }
  return D3D12_BLEND_ONE;
}

D3D12_TEXTURE_ADDRESS_MODE ToD3D12(AddressMode mode) {
  switch (mode) {
    case AddressMode::kRepeat: return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    case AddressMode::kMirroredRepeat: return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
    case AddressMode::kClampToEdge: return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    case AddressMode::kClampToBorder: return D3D12_TEXTURE_ADDRESS_MODE_BORDER;
    case AddressMode::kMirrorClampToEdge: return D3D12_TEXTURE_ADDRESS_MODE_MIRROR_ONCE;
  }
  return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
}

UINT ToD3D12(Swizzle swizzle, UINT identity) {
  switch (swizzle) {
    case Swizzle::kIdentity: return identity;
    case Swizzle::kZero: return D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_0;
    case Swizzle::kOne: return D3D12_SHADER_COMPONENT_MAPPING_FORCE_VALUE_1;
    default: return UINT(swizzle) - UINT(Swizzle::kR);
  }
}

bool IsRenderable(Format format) {
  return !IsBlockCompressed(format) && !IsDepth(format) && format != Format::kUndefined;
}

D3D12_HEAP_PROPERTIES HeapProperties(D3D12_HEAP_TYPE type) {
  D3D12_HEAP_PROPERTIES heap{};
  heap.Type = type;
  return heap;
}

// Cached upload memory, for staging the CPU reads back to repack rows.
D3D12_HEAP_PROPERTIES CachedUploadHeap() {
  D3D12_HEAP_PROPERTIES heap{};
  heap.Type = D3D12_HEAP_TYPE_CUSTOM;
  heap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_WRITE_BACK;
  heap.MemoryPoolPreference = D3D12_MEMORY_POOL_L0;
  return heap;
}

std::string Narrow(const wchar_t* text) {
  std::string out;
  for (; *text; text++) {
    out += *text < 128 ? char(*text) : '?';
  }
  return out;
}

}  // namespace

DXGI_FORMAT ResourceFormat(Format format) {
  if (format == Format::kD32FloatS8Uint) {
    return DXGI_FORMAT_R32G8X24_TYPELESS;  // its planes read as depth or stencil
  }
  return DXGI_FORMAT(DxgiFormat(format));
}

DXGI_FORMAT ViewFormat(Format format, uint32_t aspect) {
  if (format == Format::kD32FloatS8Uint) {
    return (aspect & kAspectDepth) ? DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS
                                   : DXGI_FORMAT_X32_TYPELESS_G8X24_UINT;
  }
  return DXGI_FORMAT(DxgiFormat(format));
}

DXGI_FORMAT TargetFormat(Format format) {
  if (format == Format::kD32FloatS8Uint) {
    return DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
  }
  return DXGI_FORMAT(DxgiFormat(format));
}

D3D12_RESOURCE_STATES ToD3D12(Layout layout) {
  switch (layout) {
    case Layout::kUndefined: return D3D12_RESOURCE_STATE_COMMON;
    case Layout::kGeneral: return D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    case Layout::kColorTarget: return D3D12_RESOURCE_STATE_RENDER_TARGET;
    case Layout::kDepthTarget: return D3D12_RESOURCE_STATE_DEPTH_WRITE;
    case Layout::kDepthRead:
      return D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
             D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    case Layout::kShaderRead:
      return D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
             D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    case Layout::kCopySource: return D3D12_RESOURCE_STATE_COPY_SOURCE;
    case Layout::kCopyDest: return D3D12_RESOURCE_STATE_COPY_DEST;
    case Layout::kPresent: return D3D12_RESOURCE_STATE_PRESENT;
  }
  return D3D12_RESOURCE_STATE_COMMON;
}

// --- DescriptorAllocator ---

void DescriptorAllocator::Init(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type) {
  device_ = device;
  type_ = type;
  increment_ = device->GetDescriptorHandleIncrementSize(type);
}

D3D12_CPU_DESCRIPTOR_HANDLE DescriptorAllocator::Allocate() {
  std::lock_guard lock(mutex_);
  if (free_.empty()) {
    D3D12_DESCRIPTOR_HEAP_DESC desc{};
    desc.Type = type_;
    desc.NumDescriptors = kPerHeap;
    ComPtr<ID3D12DescriptorHeap> heap;
    if (FAILED(device_->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap)))) {
      SBX_LOG_ERROR("renderer: D3D12: can't make a descriptor heap");
      return {};
    }
    D3D12_CPU_DESCRIPTOR_HANDLE start = heap->GetCPUDescriptorHandleForHeapStart();
    for (uint32_t i = kPerHeap; i-- > 0;) {
      free_.push_back({start.ptr + size_t(i) * increment_});
    }
    heaps_.push_back(std::move(heap));
  }
  D3D12_CPU_DESCRIPTOR_HANDLE handle = free_.back();
  free_.pop_back();
  return handle;
}

void DescriptorAllocator::Free(D3D12_CPU_DESCRIPTOR_HANDLE handle) {
  if (handle.ptr) {
    std::lock_guard lock(mutex_);
    free_.push_back(handle);
  }
}

// --- Wrapped resources ---

Texture* WrapResource(ID3D12Resource* resource, const TextureDesc& desc,
                      D3D12_RESOURCE_STATES state) {
  auto* texture = new D3D12Texture;
  texture->resource = resource;
  texture->desc_ = desc;
  texture->states.assign(desc.mips * desc.layers, state);
  return texture;
}

const BindingSlot* D3D12BindingLayout::Find(uint32_t binding) const {
  for (const BindingSlot& slot : slots) {
    if (slot.desc.binding == binding) {
      return &slot;
    }
  }
  return nullptr;
}

// --- Device ---

D3D12Device::D3D12Device() = default;

D3D12Device::~D3D12Device() {
  WaitIdle();
  immediate_.reset();
  CollectGarbage();
  if (fence_event_) {
    CloseHandle(fence_event_);
  }
}

bool D3D12Device::Init(IDXGIFactory4* factory, bool debug_layer) {
  if (debug_layer) {
    ComPtr<ID3D12Debug> debug;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) {
      debug->EnableDebugLayer();
      SBX_LOG_INFO("renderer: D3D12: debug layer on");
    } else {
      SBX_LOG_WARN("renderer: D3D12: no debug layer (Graphics Tools not installed)");
    }
  }
  // A high-performance GPU first, then any that isn't the software one.
  ComPtr<IDXGIFactory6> factory6;
  factory->QueryInterface(IID_PPV_ARGS(&factory6));
  for (UINT i = 0;; i++) {
    ComPtr<IDXGIAdapter1> adapter;
    HRESULT result =
        factory6 ? factory6->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                        IID_PPV_ARGS(&adapter))
                 : factory->EnumAdapters1(i, &adapter);
    if (result == DXGI_ERROR_NOT_FOUND) {
      break;
    }
    if (FAILED(result)) {
      continue;
    }
    DXGI_ADAPTER_DESC1 desc;
    adapter->GetDesc1(&desc);
    if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) {
      continue;
    }
    if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0,
                                    IID_PPV_ARGS(&device_)))) {
      adapter_ = adapter;
      caps_.adapter_name = Narrow(desc.Description);
      caps_.vendor_id = desc.VendorId;
      caps_.device_id = desc.DeviceId;
      break;
    }
  }
  if (!device_) {
    SBX_LOG_ERROR("renderer: D3D12: no GPU with Direct3D 12");
    return false;
  }
  SBX_LOG_INFO("renderer: D3D12: using {}", caps_.adapter_name);
  if (debug_layer) {
    // Messages go to the log (LogMessages), not only a debugger.
    if (SUCCEEDED(device_.As(&info_queue_))) {
      info_queue_->SetMuteDebugOutput(FALSE);
      // Not problems here: clears without an optimized clear value, and
      // pipelines whose pixel shader writes a target the pass doesn't have.
      D3D12_MESSAGE_ID quiet[] = {
          D3D12_MESSAGE_ID_CLEARRENDERTARGETVIEW_MISMATCHINGCLEARVALUE,
          D3D12_MESSAGE_ID_CLEARDEPTHSTENCILVIEW_MISMATCHINGCLEARVALUE,
          D3D12_MESSAGE_ID_CREATEGRAPHICSPIPELINESTATE_RENDERTARGETVIEW_NOT_SET,
      };
      D3D12_INFO_QUEUE_FILTER filter{};
      filter.DenyList.NumIDs = UINT(std::size(quiet));
      filter.DenyList.pIDList = quiet;
      info_queue_->PushStorageFilter(&filter);
    }
  }

  D3D12_COMMAND_QUEUE_DESC queue_desc{};
  queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
  if (FAILED(device_->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue_))) ||
      FAILED(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)))) {
    SBX_LOG_ERROR("renderer: D3D12: can't make the queue");
    return false;
  }
  fence_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);

  D3D12_DESCRIPTOR_HEAP_DESC heap{};
  heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
  heap.NumDescriptors = kViewHeapSize;
  heap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
  if (FAILED(device_->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&view_heap_)))) {
    SBX_LOG_ERROR("renderer: D3D12: can't make the descriptor heap");
    return false;
  }
  heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
  heap.NumDescriptors = kSamplerHeapSize;
  if (FAILED(device_->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&sampler_heap_)))) {
    SBX_LOG_ERROR("renderer: D3D12: can't make the sampler heap");
    return false;
  }
  view_increment_ =
      device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  sampler_increment_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
  view_free_.push_back({0, kViewHeapSize});
  views_.Init(device_.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  rtvs_.Init(device_.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
  dsvs_.Init(device_.Get(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV);

  D3D12_INDIRECT_ARGUMENT_DESC argument{};
  argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
  D3D12_COMMAND_SIGNATURE_DESC signature{};
  signature.ByteStride = sizeof(D3D12_DISPATCH_ARGUMENTS);
  signature.NumArgumentDescs = 1;
  signature.pArgumentDescs = &argument;
  device_->CreateCommandSignature(&signature, nullptr, IID_PPV_ARGS(&dispatch_signature_));

  FeatureOptions8 options8;
  if (SUCCEEDED(device_->CheckFeatureSupport(kFeatureOptions8, &options8, sizeof(options8)))) {
    unaligned_block_textures_ = options8.unaligned_block_textures;
  }
  FeatureOptions13 options13;
  if (SUCCEEDED(device_->CheckFeatureSupport(kFeatureOptions13, &options13, sizeof(options13)))) {
    alpha_blend_factor_ = options13.alpha_blend_factor;
  }
  FeatureOptions16 options16;
  if (SBX_GET(native_renderer_d3d12_dynamic_depth_bias) &&
      SUCCEEDED(device_->CheckFeatureSupport(kFeatureOptions16, &options16, sizeof(options16)))) {
    dynamic_depth_bias_ = options16.dynamic_depth_bias;
  }

  caps_.api = Api::kD3D12;
  caps_.max_storage_buffer_range = 1ull << 31;
  caps_.min_uniform_buffer_offset_alignment = 256;
  caps_.clip_distance = caps_.cull_distance = true;
  caps_.demote_to_helper_invocation = true;
  caps_.sampler_anisotropy = true;
  caps_.max_sampler_anisotropy = 16.0f;
  caps_.sampler_mirror_clamp_to_edge = true;
  caps_.wide_lines = true;  // a geometry shader (DoCreateGraphicsPipeline)
  caps_.max_line_width = 16.0f;
  caps_.triangle_fans = false;
  // The most samples the 3D views' formats all take (4 is required of 11.0).
  caps_.max_samples = 4;
  for (uint32_t samples : {8u, 16u}) {
    bool all = true;
    for (DXGI_FORMAT format : {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R32G32_UINT,
                               DXGI_FORMAT_D32_FLOAT_S8X24_UINT, DXGI_FORMAT_R8G8B8A8_UNORM}) {
      D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS levels{};
      levels.Format = format;
      levels.SampleCount = samples;
      all = all &&
            SUCCEEDED(device_->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS,
                                                   &levels, sizeof(levels))) &&
            levels.NumQualityLevels > 0;
    }
    if (!all) {
      break;
    }
    caps_.max_samples = samples;
  }

  dxc_ = std::make_unique<Dxc>();
  if (!dxc_->Init()) {
    return false;
  }
  immediate_ = std::make_unique<D3D12CommandList>(this);
  if (!immediate_->Init() || !InitBlit()) {
    return false;
  }
  if (dynamic_depth_bias_ && !immediate_->has_list9()) {
    dynamic_depth_bias_ = false;  // the feature without the list's method
  }
  SBX_LOG_INFO("renderer: D3D12: depth bias {}",
               dynamic_depth_bias_ ? "set per draw (dynamic)"
                                   : "in the pipelines (one per bias value)");
  return true;
}

bool D3D12Device::InitBlit() {
  std::string error;
  if (!dxc_->Compile(kBlitSource, "vs_6_0", {}, blit_vs_, error, "vs_main")) {
    SBX_LOG_ERROR("renderer: D3D12: the blit's vertex shader: {}", error);
    return false;
  }
  if (!dxc_->Compile(kBlitSource, "ps_6_0", {}, blit_ps_, error, "ps_main")) {
    SBX_LOG_ERROR("renderer: D3D12: the blit's pixel shader: {}", error);
    return false;
  }
  D3D12_DESCRIPTOR_RANGE range{};
  range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
  range.NumDescriptors = 1;
  D3D12_ROOT_PARAMETER params[3]{};
  params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
  params[0].Constants = {0, 0, 4};
  params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
  params[1].DescriptorTable = {1, &range};
  params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
  params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
  params[2].Constants = {1, 0, 1};
  D3D12_STATIC_SAMPLER_DESC samplers[2]{};
  for (uint32_t i = 0; i < 2; i++) {
    samplers[i].Filter = i ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_MIN_MAG_MIP_POINT;
    samplers[i].AddressU = samplers[i].AddressV = samplers[i].AddressW =
        D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    samplers[i].MaxLOD = D3D12_FLOAT32_MAX;
    samplers[i].ShaderRegister = i;
    samplers[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
  }
  D3D12_ROOT_SIGNATURE_DESC desc{};
  desc.NumParameters = 3;
  desc.pParameters = params;
  desc.NumStaticSamplers = 2;
  desc.pStaticSamplers = samplers;
  ComPtr<ID3DBlob> blob, errors;
  if (FAILED(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)) ||
      FAILED(device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                          IID_PPV_ARGS(&blit_root_)))) {
    SBX_LOG_ERROR("renderer: D3D12: the blit's root signature");
    return false;
  }
  return true;
}

ID3D12PipelineState* D3D12Device::BlitState(DXGI_FORMAT format) {
  std::lock_guard lock(blit_mutex_);
  ComPtr<ID3D12PipelineState>& state = blit_states_[format];
  if (!state) {
    D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
    desc.pRootSignature = blit_root_.Get();
    desc.VS = {blit_vs_.data(), blit_vs_.size()};
    desc.PS = {blit_ps_.data(), blit_ps_.size()};
    desc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    desc.SampleMask = UINT_MAX;
    desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    desc.RasterizerState.DepthClipEnable = TRUE;
    desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    desc.NumRenderTargets = 1;
    desc.RTVFormats[0] = format;
    desc.SampleDesc.Count = 1;
    if (FAILED(device_->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&state)))) {
      SBX_LOG_ERROR("renderer: D3D12: the blit's pipeline for format {}", int(format));
      return nullptr;
    }
  }
  return state.Get();
}

Buffer* D3D12Device::DoCreateBuffer(const BufferDesc& desc) {
  auto* buffer = new D3D12Buffer;
  buffer->size_ = desc.size;
  buffer->memory_ = desc.memory;
  const uint64_t size = std::max<uint64_t>((desc.size + 255) & ~uint64_t(255), 256);
  D3D12_RESOURCE_DESC resource{};
  resource.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
  resource.Width = size;
  resource.Height = resource.DepthOrArraySize = resource.MipLevels = 1;
  resource.SampleDesc.Count = 1;
  resource.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
  D3D12_HEAP_PROPERTIES heap{};
  D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
  switch (desc.memory) {
    case Memory::kDevice:
      heap = HeapProperties(D3D12_HEAP_TYPE_DEFAULT);
      if (desc.usage & kBufferStorage) {
        resource.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        buffer->uav = true;
      }
      break;
    case Memory::kUpload:
      // Copy staging is read by the CPU when rows are repacked. Its custom
      // heap takes no initial state, so it starts in COMMON.
      heap = desc.usage == kBufferCopySource ? CachedUploadHeap()
                                             : HeapProperties(D3D12_HEAP_TYPE_UPLOAD);
      state = desc.usage == kBufferCopySource ? D3D12_RESOURCE_STATE_COMMON
                                              : D3D12_RESOURCE_STATE_GENERIC_READ;
      break;
    case Memory::kReadback:
      heap = HeapProperties(D3D12_HEAP_TYPE_READBACK);
      state = D3D12_RESOURCE_STATE_COPY_DEST;
      break;
  }
  if (FAILED(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &resource, state,
                                              nullptr, IID_PPV_ARGS(&buffer->resource)))) {
    SBX_LOG_ERROR("renderer: D3D12: buffer of {} bytes{}: can't be made", desc.size,
                  desc.name ? std::format(" ({})", desc.name) : "");
    delete buffer;
    return nullptr;
  }
  buffer->allocated_ = size;
  buffer->address = buffer->resource->GetGPUVirtualAddress();
  if (desc.memory != Memory::kDevice) {
    void* mapped = nullptr;
    D3D12_RANGE none{0, 0};
    buffer->resource->Map(0, desc.memory == Memory::kReadback ? nullptr : &none, &mapped);
    buffer->mapped_ = static_cast<uint8_t*>(mapped);
  }
  return buffer;
}

Texture* D3D12Device::DoCreateTexture(const TextureDesc& desc) {
  auto* texture = new D3D12Texture;
  texture->desc_ = desc;
  D3D12_RESOURCE_DESC resource{};
  resource.Dimension = desc.type == TextureType::k3D ? D3D12_RESOURCE_DIMENSION_TEXTURE3D
                                                     : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
  resource.Width = desc.extent.width;
  resource.Height = desc.extent.height;
  resource.DepthOrArraySize =
      UINT16(desc.type == TextureType::k3D ? desc.extent.depth : desc.layers);
  resource.MipLevels = UINT16(desc.mips);
  resource.Format = ResourceFormat(desc.format);
  resource.SampleDesc.Count = UINT(desc.samples);
  resource.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
  if (IsBlockCompressed(desc.format) && !unaligned_block_textures_ &&
      ((desc.extent.width | desc.extent.height) & 3)) {
    // The top level of a block-compressed texture is whole blocks unless
    // the GPU says otherwise: the copies fill the part used.
    resource.Width = (resource.Width + 3) & ~UINT64(3);
    resource.Height = (resource.Height + 3) & ~UINT(3);
    static bool logged = false;
    if (!logged) {
      logged = true;
      SBX_LOG_WARN("renderer: D3D12: the GPU wants whole blocks: block-compressed "
                   "textures of other sizes are made larger");
    }
  }
  if ((desc.usage & kTextureColorTarget) ||
      ((desc.usage & kTextureCopyDest) && IsRenderable(desc.format))) {
    resource.Flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;  // and for clears
  }
  if (desc.usage & kTextureDepthTarget) {
    resource.Flags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
  }
  if (desc.usage & kTextureStorage) {
    resource.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
  }
  D3D12_HEAP_PROPERTIES heap = HeapProperties(D3D12_HEAP_TYPE_DEFAULT);
  if (FAILED(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &resource,
                                              D3D12_RESOURCE_STATE_COMMON, nullptr,
                                              IID_PPV_ARGS(&texture->resource)))) {
    delete texture;
    return nullptr;
  }
  texture->allocated_ = device_->GetResourceAllocationInfo(0, 1, &resource).SizeInBytes;
  texture->planes = desc.format == Format::kD32FloatS8Uint ? 2 : 1;
  const uint32_t layers = desc.type == TextureType::k3D ? 1 : desc.layers;
  texture->desc_.layers = layers;
  texture->states.assign(desc.mips * layers * texture->planes, D3D12_RESOURCE_STATE_COMMON);
  if (desc.name) {
    wchar_t name[128];
    std::swprintf(name, 128, L"%hs", desc.name);
    texture->resource->SetName(name);
  }
  return texture;
}

TextureView* D3D12Device::DoCreateView(Texture* base, const TextureViewDesc& desc) {
  auto* texture = static_cast<D3D12Texture*>(base);
  auto* view = new D3D12TextureView;
  view->texture_ = texture;
  view->desc_ = desc;
  const TextureDesc& t = texture->desc();
  const Format format = desc.format == Format::kUndefined ? t.format : desc.format;
  const uint32_t mips = desc.mips == UINT32_MAX ? t.mips - desc.base_mip : desc.mips;
  const uint32_t layers = desc.layers == UINT32_MAX ? t.layers - desc.base_layer : desc.layers;
  const bool multisampled = t.samples != SampleCount::k1;
  const bool depth = IsDepth(format);

  if ((t.usage & kTextureSampled) || (t.usage & kTextureCopySource && !depth)) {
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = ViewFormat(format, desc.aspect);
    srv.Shader4ComponentMapping = D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(
        ToD3D12(desc.swizzle[0], 0), ToD3D12(desc.swizzle[1], 1), ToD3D12(desc.swizzle[2], 2),
        ToD3D12(desc.swizzle[3], 3));
    const UINT plane = depth && !(desc.aspect & kAspectDepth) ? 1 : 0;
    switch (desc.type) {
      case ViewType::k3D:
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
        srv.Texture3D = {desc.base_mip, mips, 0.0f};
        break;
      case ViewType::kCube:
        if (layers > 6) {
          srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBEARRAY;
          srv.TextureCubeArray = {desc.base_mip, mips, desc.base_layer, layers / 6, 0.0f};
        } else {
          srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
          srv.TextureCube = {desc.base_mip, mips, 0.0f};
        }
        break;
      case ViewType::k2D:
      case ViewType::k2DArray:
        if (multisampled) {
          if (desc.type == ViewType::k2D && desc.base_layer == 0) {
            srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS;
          } else {
            srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMSARRAY;
            srv.Texture2DMSArray = {desc.base_layer, layers};
          }
        } else if (desc.type == ViewType::k2D && desc.base_layer == 0) {
          srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
          srv.Texture2D = {desc.base_mip, mips, plane, 0.0f};
        } else {
          srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
          srv.Texture2DArray = {desc.base_mip, mips, desc.base_layer, layers, plane, 0.0f};
        }
        break;
    }
    view->srv = views_.Allocate();
    device_->CreateShaderResourceView(texture->resource.Get(), &srv, view->srv);
    view->has_srv = true;
  }
  if ((t.usage & kTextureStorage) && mips == 1) {
    D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
    uav.Format = ViewFormat(format, desc.aspect);
    if (t.type == TextureType::k3D) {
      uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
      uav.Texture3D = {desc.base_mip, 0, UINT(-1)};
    } else if (layers > 1 || desc.base_layer) {
      uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
      uav.Texture2DArray = {desc.base_mip, desc.base_layer, layers, 0};
    } else {
      uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
      uav.Texture2D = {desc.base_mip, 0};
    }
    view->uav = views_.Allocate();
    device_->CreateUnorderedAccessView(texture->resource.Get(), nullptr, &uav, view->uav);
    view->has_uav = true;
  }
  if ((t.usage & kTextureColorTarget) && !depth) {
    D3D12_RENDER_TARGET_VIEW_DESC rtv{};
    rtv.Format = TargetFormat(format);
    if (t.type == TextureType::k3D) {
      rtv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE3D;
      rtv.Texture3D = {desc.base_mip, desc.base_layer, layers};
    } else if (multisampled) {
      rtv.ViewDimension = layers > 1 || desc.base_layer ? D3D12_RTV_DIMENSION_TEXTURE2DMSARRAY
                                                        : D3D12_RTV_DIMENSION_TEXTURE2DMS;
      rtv.Texture2DMSArray = {desc.base_layer, layers};
    } else if (layers > 1 || desc.base_layer) {
      rtv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
      rtv.Texture2DArray = {desc.base_mip, desc.base_layer, layers, 0};
    } else {
      rtv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
      rtv.Texture2D = {desc.base_mip, 0};
    }
    view->rtv = rtvs_.Allocate();
    device_->CreateRenderTargetView(texture->resource.Get(), &rtv, view->rtv);
    view->has_rtv = true;
  }
  if ((t.usage & kTextureDepthTarget) && depth) {
    D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
    dsv.Format = TargetFormat(format);
    if (multisampled) {
      dsv.ViewDimension = layers > 1 || desc.base_layer ? D3D12_DSV_DIMENSION_TEXTURE2DMSARRAY
                                                        : D3D12_DSV_DIMENSION_TEXTURE2DMS;
      dsv.Texture2DMSArray = {desc.base_layer, layers};
    } else if (layers > 1 || desc.base_layer) {
      dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY;
      dsv.Texture2DArray = {desc.base_mip, desc.base_layer, layers};
    } else {
      dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
      dsv.Texture2D = {desc.base_mip};
    }
    view->dsv = dsvs_.Allocate();
    device_->CreateDepthStencilView(texture->resource.Get(), &dsv, view->dsv);
    view->has_dsv = true;
  }
  return view;
}

Sampler* D3D12Device::DoCreateSampler(const SamplerDesc& desc) {
  auto* sampler = new D3D12Sampler;
  D3D12_SAMPLER_DESC& d = sampler->desc;
  if (desc.max_anisotropy > 1.0f) {
    d.Filter = D3D12_FILTER_ANISOTROPIC;
    d.MaxAnisotropy = UINT(std::min(desc.max_anisotropy, 16.0f));
  } else {
    d.Filter = D3D12_FILTER((desc.min == Filter::kLinear ? 0x10 : 0) |
                            (desc.mag == Filter::kLinear ? 0x4 : 0) |
                            (desc.mip == MipFilter::kLinear ? 0x1 : 0));
    d.MaxAnisotropy = 1;
  }
  d.AddressU = ToD3D12(desc.address_u);
  d.AddressV = ToD3D12(desc.address_v);
  d.AddressW = ToD3D12(desc.address_w);
  d.MipLODBias = desc.mip_lod_bias;
  d.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
  const float border = desc.border == BorderColor::kOpaqueWhite ? 1.0f : 0.0f;
  const float border_alpha = desc.border == BorderColor::kTransparentBlack ? 0.0f : 1.0f;
  d.BorderColor[0] = d.BorderColor[1] = d.BorderColor[2] = border;
  d.BorderColor[3] = border_alpha;
  d.MinLOD = desc.min_lod;
  d.MaxLOD = desc.max_lod >= SamplerDesc::kNoLodClamp ? D3D12_FLOAT32_MAX : desc.max_lod;
  std::lock_guard lock(view_heap_mutex_);
  sampler->id = next_sampler_id_++;
  return sampler;
}

Shader* D3D12Device::DoCreateShader(uint32_t stage, const uint32_t* spirv, size_t words,
                                  const char* name) {
  auto* shader = new D3D12Shader;
  shader->stage_ = stage;
  shader->spirv.assign(spirv, spirv + words);
  shader->hash = base::Hash64(spirv, words * 4) ^ (uint64_t(stage) << 56);
  shader->name = name ? name : std::format("{:016X}", shader->hash);
  return shader;
}

BindingLayout* D3D12Device::DoCreateBindingLayout(std::span<const BindingDesc> bindings) {
  auto* layout = new D3D12BindingLayout;
  layout->bindings_.assign(bindings.begin(), bindings.end());
  std::vector<BindingDesc> sorted(bindings.begin(), bindings.end());
  std::sort(sorted.begin(), sorted.end(),
            [](const BindingDesc& a, const BindingDesc& b) { return a.binding < b.binding; });
  for (const BindingDesc& desc : sorted) {
    BindingSlot& slot = layout->slots.emplace_back();
    slot.desc = desc;
    slot.read_only = desc.read_only;
    switch (desc.type) {
      case BindingType::kSampledTexture:
      case BindingType::kStorageTexture:
      case BindingType::kStorageBuffer:
        slot.table = layout->table_size;
        layout->table_size += desc.count;
        break;
      case BindingType::kSampler:
        slot.sampler = layout->sampler_count;
        layout->sampler_count += desc.count;
        break;
      case BindingType::kCombinedTextureSampler:
        slot.table = layout->table_size;
        layout->table_size += desc.count;
        slot.sampler = layout->sampler_count;
        layout->sampler_count += desc.count;
        break;
      case BindingType::kUniformBufferDynamic:
        slot.dynamic = layout->dynamic_count;
        layout->dynamic_count += desc.count;
        break;
    }
  }
  return layout;
}

PipelineLayout* D3D12Device::DoCreatePipelineLayout(std::span<BindingLayout* const> sets,
                                                  const PushConstantRange& push) {
  auto* layout = new D3D12PipelineLayout;
  std::vector<D3D12_ROOT_PARAMETER> params;
  std::vector<std::vector<D3D12_DESCRIPTOR_RANGE>> ranges(sets.size() * 2);
  uint32_t dwords = 0;
  for (size_t s = 0; s < sets.size(); s++) {
    auto* set = static_cast<D3D12BindingLayout*>(sets[s]);
    layout->sets.push_back(set);
    D3D12PipelineLayout::SetParams& p = layout->set_params.emplace_back();
    if (!set) {
      continue;
    }
    std::vector<D3D12_DESCRIPTOR_RANGE>& views = ranges[s * 2];
    std::vector<D3D12_DESCRIPTOR_RANGE>& samplers = ranges[s * 2 + 1];
    for (const BindingSlot& slot : set->slots) {
      D3D12_DESCRIPTOR_RANGE range{};
      range.NumDescriptors = slot.desc.count;
      range.BaseShaderRegister = slot.desc.binding;
      range.RegisterSpace = UINT(s);
      if (slot.table != UINT32_MAX) {
        const bool uav = slot.desc.type == BindingType::kStorageTexture ||
                         (slot.desc.type == BindingType::kStorageBuffer && !slot.read_only);
        range.RangeType = uav ? D3D12_DESCRIPTOR_RANGE_TYPE_UAV : D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        range.OffsetInDescriptorsFromTableStart = slot.table;
        views.push_back(range);
      }
      if (slot.sampler != UINT32_MAX) {
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
        range.OffsetInDescriptorsFromTableStart = slot.sampler;
        samplers.push_back(range);
      }
    }
    if (!views.empty()) {
      p.table = uint32_t(params.size());
      D3D12_ROOT_PARAMETER& param = params.emplace_back();
      param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      param.DescriptorTable = {UINT(views.size()), views.data()};
      dwords += 1;
    }
    if (!samplers.empty()) {
      p.samplers = uint32_t(params.size());
      D3D12_ROOT_PARAMETER& param = params.emplace_back();
      param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      param.DescriptorTable = {UINT(samplers.size()), samplers.data()};
      dwords += 1;
    }
    for (const BindingSlot& slot : set->slots) {
      if (slot.dynamic == UINT32_MAX) {
        continue;
      }
      if (p.dynamic == UINT32_MAX) {
        p.dynamic = uint32_t(params.size());
      }
      for (uint32_t i = 0; i < slot.desc.count; i++) {
        D3D12_ROOT_PARAMETER& param = params.emplace_back();
        param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        param.Descriptor = {slot.desc.binding + i, UINT(s)};
        dwords += 2;
      }
    }
  }
  if (push.size) {
    layout->push_param = uint32_t(params.size());
    layout->push_size = push.offset + push.size;
    D3D12_ROOT_PARAMETER& param = params.emplace_back();
    param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    param.Constants = {0, 0, (layout->push_size + 3) / 4};
    dwords += param.Constants.Num32BitValues;
  }
  layout->vertex_info_param = uint32_t(params.size());
  D3D12_ROOT_PARAMETER& vertex_info = params.emplace_back();
  vertex_info.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
  vertex_info.Constants = {1, 0, 2};
  vertex_info.ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
  dwords += 2;
  if (dwords > 64) {
    SBX_LOG_ERROR("renderer: D3D12: a pipeline layout needs {} root DWORDs, past 64",
                  dwords);
    delete layout;
    return nullptr;
  }
  D3D12_ROOT_SIGNATURE_DESC desc{};
  desc.NumParameters = UINT(params.size());
  desc.pParameters = params.data();
  ComPtr<ID3DBlob> blob, errors;
  if (FAILED(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)) ||
      FAILED(device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                          IID_PPV_ARGS(&layout->root)))) {
    SBX_LOG_ERROR("renderer: D3D12: root signature: {}",
                  errors ? std::string(static_cast<const char*>(errors->GetBufferPointer()),
                                       errors->GetBufferSize())
                         : std::string("can't be made"));
    delete layout;
    return nullptr;
  }
  return layout;
}

const d3d::HlslShader& D3D12Shader::Hlsl() {
  std::lock_guard lock(hlsl_mutex);
  if (!hlsl) {
    hlsl = std::make_unique<d3d::HlslShader>(
        d3d::SpirvToHlsl(spirv.data(), spirv.size(), stage(), 60));
  }
  return *hlsl;
}

void D3D12Device::LogMessages() {
  if (!info_queue_) {
    return;
  }
  std::lock_guard lock(messages_mutex_);  // pipelines are made on several threads
  const UINT64 count = info_queue_->GetNumStoredMessages();
  for (UINT64 i = 0; i < count; i++) {
    SIZE_T size = 0;
    info_queue_->GetMessage(i, nullptr, &size);
    std::vector<uint8_t> storage(size);
    auto* message = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
    if (FAILED(info_queue_->GetMessage(i, message, &size))) {
      continue;
    }
    const std::string_view text(message->pDescription, message->DescriptionByteLength
                                                            ? message->DescriptionByteLength - 1
                                                            : 0);
    if (message->Severity <= D3D12_MESSAGE_SEVERITY_ERROR) {
      SBX_LOG_ERROR("renderer: D3D12 debug layer: {}", text);
    } else if (message->Severity == D3D12_MESSAGE_SEVERITY_WARNING) {
      SBX_LOG_WARN("renderer: D3D12 debug layer: {}", text);
    }
  }
  info_queue_->ClearStoredMessages();
}

bool D3D12Device::CompileDxil(D3D12Shader& shader, std::span<const Specialization> specializations,
                              std::vector<uint8_t>& dxil, D3D12Shader* linked_vertex,
                              std::span<const Specialization> vertex_specializations) {
  std::vector<uint32_t> pairs;
  for (const Specialization& s : specializations) {
    pairs.push_back(s.id);
    pairs.push_back(s.value);
  }
  const std::vector<d3d::Define> defines =
      d3d::SpecializationDefines(pairs.data(), pairs.size(), shader.spirv);
  const std::string profile = d3d::ShaderProfile(shader.stage(), 60);
  // The disk cache's key: the SPIR-V, the values, the compiler, and this
  // translation's version (raise it when shader_cross.cpp changes output).
  constexpr uint32_t kTranslationVersion = 7;
  std::string key_text = std::format("{:016X} {} {} v{}", shader.hash, profile, dxc_->version(),
                                     kTranslationVersion);
  for (const d3d::Define& define : defines) {
    key_text += std::format(" {}={}", define.name, define.value);
  }
  if (linked_vertex) {
    key_text += std::format(" linked {:016X}", linked_vertex->hash);
    for (const Specialization& s : vertex_specializations) {
      key_text += std::format(" {}={}", s.id, s.value);
    }
  }
  const uint64_t key = base::Hash64(key_text.data(), key_text.size());
  // One compile per key at a time (the warm-up's workers share shaders):
  // a second asker waits for the first's DXIL, and only the first writes
  // the cache file.
  std::shared_ptr<DxilJob> job;
  bool first = false;
  {
    std::lock_guard lock(dxil_jobs_mutex_);
    std::shared_ptr<DxilJob>& slot = dxil_jobs_[key];
    if (!slot) {
      slot = std::make_shared<DxilJob>();
      first = true;
    }
    job = slot;
  }
  if (!first) {
    std::unique_lock lock(job->mutex);
    job->done_cv.wait(lock, [&] { return job->done; });
    if (job->ok) {
      dxil = job->dxil;
    }
    return job->ok;
  }
  const bool ok = LoadOrCompileDxil(shader, profile, defines, key, dxil, linked_vertex);
  {
    std::lock_guard lock(job->mutex);
    job->done = true;
    job->ok = ok;
    if (ok) {
      job->dxil = dxil;
    }
  }
  job->done_cv.notify_all();
  {
    std::lock_guard lock(dxil_jobs_mutex_);
    dxil_jobs_.erase(key);
  }
  return ok;
}

bool D3D12Device::LoadOrCompileDxil(D3D12Shader& shader, const std::string& profile,
                                    const std::vector<d3d::Define>& defines, uint64_t key,
                                    std::vector<uint8_t>& dxil, D3D12Shader* linked_vertex) {
  std::filesystem::path path;
  if (std::filesystem::path folder = DiskCacheDirectory(); !folder.empty()) {
    std::error_code error;
    std::filesystem::create_directories(folder / "dxil", error);
    path = folder / "dxil" / std::format("{:016X}.dxil", key);
    if (std::FILE* file = OpenFile(path, "rb")) {
      std::fseek(file, 0, SEEK_END);
      const long size = std::ftell(file);
      std::fseek(file, 0, SEEK_SET);
      dxil.resize(size > 0 ? size_t(size) : 0);
      const bool read = size > 0 && std::fread(dxil.data(), 1, dxil.size(), file) == dxil.size();
      std::fclose(file);
      if (read) {
        return true;
      }
    }
  }
  const d3d::HlslShader& hlsl = shader.Hlsl();
  if (hlsl.source.empty()) {
    SBX_LOG_ERROR("renderer: D3D12: shader {}: SPIR-V to HLSL: {}", shader.name,
                  hlsl.error);
    return false;
  }
  std::string source = hlsl.source;
  if (linked_vertex) {
    const d3d::HlslShader& vertex = linked_vertex->Hlsl();
    if (!vertex.source.empty()) {
      source = d3d::LinkPixelInputs(source, vertex.source);
    }
  }
  // With the debug layer: the HLSL kept beside the DXIL, to read.
  if (info_queue_ && !path.empty()) {
    std::filesystem::path hlsl_path = path;
    hlsl_path.replace_extension(".hlsl");
    if (std::FILE* file = OpenFile(hlsl_path, "wb")) {
      std::fwrite(source.data(), 1, source.size(), file);
      std::fclose(file);
    }
  }
  std::string error;
  if (!dxc_->Compile(source, profile, defines, dxil, error)) {
    SBX_LOG_ERROR("renderer: D3D12: shader {}: {}", shader.name, error);
    return false;
  }
  if (!path.empty()) {
    if (std::FILE* file = OpenFile(path, "wb")) {
      std::fwrite(dxil.data(), 1, dxil.size(), file);
      std::fclose(file);
    }
  }
  return true;
}

bool D3D12Device::CheckLayout(const D3D12Shader& shader, const D3D12PipelineLayout& layout) {
  if (!shader.hlsl || shader.hlsl->source.empty()) {
    return true;  // from the disk cache: checked when it was made
  }
  for (const d3d::ShaderResource& resource : shader.hlsl->resources) {
    const D3D12BindingLayout* set =
        resource.set < layout.sets.size() ? layout.sets[resource.set] : nullptr;
    const BindingSlot* slot = set ? set->Find(resource.binding) : nullptr;
    bool ok = slot != nullptr;
    if (ok) {
      switch (resource.kind) {
        case d3d::ResourceKind::kTexture:
          ok = slot->desc.type == BindingType::kSampledTexture;
          break;
        case d3d::ResourceKind::kSampler:
          ok = slot->desc.type == BindingType::kSampler;
          break;
        case d3d::ResourceKind::kCombined:
          ok = slot->desc.type == BindingType::kCombinedTextureSampler;
          break;
        case d3d::ResourceKind::kStorageTexture:
          ok = slot->desc.type == BindingType::kStorageTexture;
          break;
        case d3d::ResourceKind::kUniformBuffer:
          ok = slot->desc.type == BindingType::kUniformBufferDynamic;
          break;
        case d3d::ResourceKind::kStorageBufferRead:
          ok = slot->desc.type == BindingType::kStorageBuffer && slot->read_only;
          break;
        case d3d::ResourceKind::kStorageBufferWrite:
          ok = slot->desc.type == BindingType::kStorageBuffer && !slot->read_only;
          break;
      }
    }
    if (!ok) {
      SBX_LOG_ERROR("renderer: D3D12: shader {}: set {} binding {} isn't in the "
                    "pipeline layout as the shader declares it (kind {}; a read-only storage "
                    "buffer needs BindingDesc::read_only)",
                    shader.name, resource.set, resource.binding, int(resource.kind));
      return false;
    }
  }
  if (shader.hlsl->push_constant_size > layout.push_size) {
    SBX_LOG_ERROR("renderer: D3D12: shader {}: {} bytes of push constants, the layout {}",
                  shader.name, shader.hlsl->push_constant_size, layout.push_size);
    return false;
  }
  return true;
}

Pipeline* D3D12Device::DoCreateGraphicsPipeline(const GraphicsPipelineDesc& desc) {
  auto* pipeline = new D3D12Pipeline;
  auto* layout = static_cast<D3D12PipelineLayout*>(desc.layout);
  pipeline->layout = layout;
  pipeline->name = desc.name ? desc.name : "";
  auto* vs = static_cast<D3D12Shader*>(desc.vertex.shader);
  auto* ps = static_cast<D3D12Shader*>(desc.pixel.shader);
  if (pipeline->name.empty() && vs) {
    pipeline->name = vs->name + (ps ? " + " + ps->name : std::string(" (depth only)"));
  }
  if (!vs || !CompileDxil(*vs, desc.vertex.specializations, pipeline->vs) ||
      !CheckLayout(*vs, *layout) ||
      (ps && (!CompileDxil(*ps, desc.pixel.specializations, pipeline->ps, vs,
                           desc.vertex.specializations) ||
              !CheckLayout(*ps, *layout)))) {
    delete pipeline;
    return nullptr;
  }
  D3D12_GRAPHICS_PIPELINE_STATE_DESC& d = pipeline->graphics;
  d.pRootSignature = layout->root.Get();
  d.VS = {pipeline->vs.data(), pipeline->vs.size()};
  if (ps) {
    d.PS = {pipeline->ps.data(), pipeline->ps.size()};
  }
  // Wide lines: a geometry shader draws each line as a quad.
  if ((desc.topology == Topology::kLineList || desc.topology == Topology::kLineStrip) &&
      desc.line_width > 1.0f) {
    const std::string source =
        d3d::WideLineGeometryShader(vs->Hlsl().source, desc.line_width, desc.line_target);
    std::string error;
    if (!source.empty() && dxc_->Compile(source, "gs_6_0", {}, pipeline->gs, error)) {
      d.GS = {pipeline->gs.data(), pipeline->gs.size()};
    } else {
      SBX_LOG_WARN("renderer: D3D12: pipeline {}: lines one pixel wide ({})", pipeline->name,
                   source.empty() ? "no vertex output to widen" : error);
      pipeline->gs.clear();
    }
  }
  d.BlendState.IndependentBlendEnable = TRUE;
  // The color equations' constant factors: constant alpha alone is the blend
  // factor given as (a, a, a, a) where ALPHA_FACTOR is missing.
  bool constant_color = false, constant_alpha = false;
  for (uint32_t i = 0; i < desc.color_count; i++) {
    const BlendState& b = desc.blend[i];
    for (BlendFactor factor : {b.src_color, b.dst_color}) {
      if (!b.enable) {
        break;
      }
      constant_color |= factor == BlendFactor::kConstantColor ||
                        factor == BlendFactor::kOneMinusConstantColor;
      constant_alpha |= factor == BlendFactor::kConstantAlpha ||
                        factor == BlendFactor::kOneMinusConstantAlpha;
    }
  }
  if (constant_alpha && !alpha_blend_factor_) {
    if (constant_color) {
      SBX_LOG_WARN("renderer: D3D12: pipeline {}: constant color and alpha factors together; "
                   "the alpha takes all four constants",
                   pipeline->name);
    } else {
      pipeline->alpha_constant = true;
    }
  }
  for (uint32_t i = 0; i < desc.color_count; i++) {
    const BlendState& b = desc.blend[i];
    D3D12_RENDER_TARGET_BLEND_DESC& t = d.BlendState.RenderTarget[i];
    // Integer targets (the ID pass's) can't blend on D3D12.
    const bool integer = desc.color_formats[i] == Format::kR32Uint ||
                         desc.color_formats[i] == Format::kR32G32Uint;
    t.BlendEnable = b.enable && !integer;
    t.SrcBlend = ToD3D12(b.src_color, false, alpha_blend_factor_);
    t.DestBlend = ToD3D12(b.dst_color, false, alpha_blend_factor_);
    t.BlendOp = D3D12_BLEND_OP(uint32_t(b.color_op) + 1);
    t.SrcBlendAlpha = ToD3D12(b.src_alpha, true, alpha_blend_factor_);
    t.DestBlendAlpha = ToD3D12(b.dst_alpha, true, alpha_blend_factor_);
    t.BlendOpAlpha = D3D12_BLEND_OP(uint32_t(b.alpha_op) + 1);
    t.LogicOp = D3D12_LOGIC_OP_NOOP;
    t.RenderTargetWriteMask = UINT8(b.write_mask);
    d.RTVFormats[i] = TargetFormat(desc.color_formats[i]);
  }
  d.NumRenderTargets = desc.color_count;
  d.SampleMask = UINT_MAX;
  D3D12_RASTERIZER_DESC& r = d.RasterizerState;
  r.FillMode = D3D12_FILL_MODE_SOLID;
  r.CullMode = D3D12_CULL_MODE(uint32_t(desc.cull) + 1);
  // The vertex shaders flip Y (shader_cross.h): the window's winding is
  // as on Vulkan, where clockwise is in the same (+Y down) coordinates.
  r.FrontCounterClockwise = !desc.front_clockwise;
  r.DepthClipEnable = TRUE;
  r.MultisampleEnable = desc.samples != SampleCount::k1;
  D3D12_DEPTH_STENCIL_DESC& z = d.DepthStencilState;
  // Vulkan writes depth only where it tests it; D3D12 likewise.
  z.DepthEnable = desc.depth_test;
  z.DepthWriteMask = desc.depth_write ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
  z.DepthFunc = D3D12_COMPARISON_FUNC(uint32_t(desc.depth_compare) + 1);
  d.DSVFormat = desc.depth_format == Format::kUndefined ? DXGI_FORMAT_UNKNOWN
                                                        : TargetFormat(desc.depth_format);
  d.SampleDesc.Count = UINT(desc.samples);
  switch (desc.topology) {
    case Topology::kPointList:
      d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT;
      pipeline->topology = D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
      break;
    case Topology::kLineList:
      d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
      pipeline->topology = D3D_PRIMITIVE_TOPOLOGY_LINELIST;
      break;
    case Topology::kLineStrip:
      d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
      pipeline->topology = D3D_PRIMITIVE_TOPOLOGY_LINESTRIP;
      break;
    case Topology::kTriangleStrip:
      d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
      pipeline->topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
      break;
    case Topology::kTriangleList:
    case Topology::kTriangleFan:  // drawn as a list (DeviceCaps::triangle_fans)
      d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
      pipeline->topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
      break;
  }
  pipeline->depth_bias = desc.depth_bias;
  pipeline->dynamic_bias = desc.depth_bias && dynamic_depth_bias_;
  pipeline->primitive_restart =
      desc.primitive_restart && (desc.topology == Topology::kTriangleStrip ||
                                 desc.topology == Topology::kLineStrip);
  const float no_bias[3] = {0, 0, 0};
  if (!GraphicsState(*pipeline, no_bias, pipeline->primitive_restart ? 0xFFFF : 0)) {
    delete pipeline;
    return nullptr;
  }
  return pipeline;
}

ID3D12PipelineState* D3D12Device::GraphicsState(D3D12Pipeline& pipeline, const float bias[3],
                                                uint32_t cut) {
  float constant = 0, clamp = 0, slope = 0;
  // Dynamic bias: the command list sets it (BindGraphicsState).
  if (pipeline.depth_bias && !pipeline.dynamic_bias) {
    constant = bias[0];
    clamp = bias[1];
    slope = bias[2];
  }
  if (!pipeline.primitive_restart) {
    cut = 0;
  }
  // The last variant first: draws in a row mostly use the same one.
  if (!pipeline.variants.empty()) {
    const D3D12Pipeline::Variant& last = pipeline.variants[pipeline.last_variant];
    if (last.constant == constant && last.clamp == clamp && last.slope == slope &&
        last.cut == cut) {
      return last.state.Get();
    }
  }
  for (size_t i = 0; i < pipeline.variants.size(); i++) {
    const D3D12Pipeline::Variant& variant = pipeline.variants[i];
    if (variant.constant == constant && variant.clamp == clamp && variant.slope == slope &&
        variant.cut == cut) {
      pipeline.last_variant = uint32_t(i);
      return variant.state.Get();
    }
  }
  D3D12_GRAPHICS_PIPELINE_STATE_DESC desc = pipeline.graphics;
  desc.RasterizerState.DepthBias = INT(std::lround(constant));
  desc.RasterizerState.DepthBiasClamp = clamp;
  desc.RasterizerState.SlopeScaledDepthBias = slope;
  desc.IBStripCutValue = cut == 0xFFFF       ? D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFF
                         : cut == 0xFFFFFFFF ? D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_0xFFFFFFFF
                                             : D3D12_INDEX_BUFFER_STRIP_CUT_VALUE_DISABLED;
  if (pipeline.dynamic_bias) {
    desc.Flags = D3D12_PIPELINE_STATE_FLAGS(UINT(desc.Flags) | kPipelineDynamicDepthBias);
  }
  ComPtr<ID3D12PipelineState> state;
  HRESULT result = device_->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&state));
  if (FAILED(result) && pipeline.dynamic_bias && pipeline.variants.empty()) {
    // Refused with the flag: this pipeline bakes its bias in (the first
    // variant is made on the thread that makes the pipeline, before any draw).
    SBX_LOG_WARN("renderer: D3D12: pipeline {}: dynamic depth bias refused ({:08X}); baked in",
                 pipeline.name, uint32_t(result));
    pipeline.dynamic_bias = false;
    constant = bias[0];
    clamp = bias[1];
    slope = bias[2];
    desc.Flags = pipeline.graphics.Flags;
    desc.RasterizerState.DepthBias = INT(std::lround(constant));
    desc.RasterizerState.DepthBiasClamp = clamp;
    desc.RasterizerState.SlopeScaledDepthBias = slope;
    result = device_->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&state));
  }
  if (FAILED(result)) {
    SBX_LOG_ERROR("renderer: D3D12: pipeline {}: can't be made ({:08X}){}", pipeline.name,
                  uint32_t(result),
                  info_queue_ ? "" : " (native_renderer_validation shows why)");
    LogMessages();
    return nullptr;
  }
  if (pipeline.variants.size() == 16) {
    SBX_LOG_WARN("renderer: D3D12: pipeline {}: 16 depth biases so far", pipeline.name);
  }
  pipeline.last_variant = uint32_t(pipeline.variants.size());
  pipeline.variants.push_back({constant, clamp, slope, cut, state});
  return state.Get();
}

Pipeline* D3D12Device::DoCreateComputePipeline(const ComputePipelineDesc& desc) {
  auto* pipeline = new D3D12Pipeline;
  pipeline->compute_ = true;
  auto* layout = static_cast<D3D12PipelineLayout*>(desc.layout);
  pipeline->layout = layout;
  pipeline->name = desc.name ? desc.name : "";
  auto* cs = static_cast<D3D12Shader*>(desc.compute.shader);
  if (pipeline->name.empty() && cs) {
    pipeline->name = cs->name;
  }
  if (!cs || !CompileDxil(*cs, desc.compute.specializations, pipeline->vs) ||
      !CheckLayout(*cs, *layout)) {
    delete pipeline;
    return nullptr;
  }
  D3D12_COMPUTE_PIPELINE_STATE_DESC d{};
  d.pRootSignature = layout->root.Get();
  d.CS = {pipeline->vs.data(), pipeline->vs.size()};
  if (FAILED(device_->CreateComputePipelineState(&d, IID_PPV_ARGS(&pipeline->state)))) {
    SBX_LOG_ERROR("renderer: D3D12: compute pipeline {}: can't be made", pipeline->name);
    LogMessages();
    delete pipeline;
    return nullptr;
  }
  return pipeline;
}

uint32_t D3D12Device::AllocateViewRange(uint32_t count) {
  std::lock_guard lock(view_heap_mutex_);
  for (size_t i = 0; i < view_free_.size(); i++) {
    auto& [first, size] = view_free_[i];
    if (size >= count) {
      const uint32_t start = first;
      first += count;
      size -= count;
      if (!size) {
        view_free_.erase(view_free_.begin() + i);
      }
      return start;
    }
  }
  return UINT32_MAX;
}

void D3D12Device::FreeViewRange(uint32_t first, uint32_t count) {
  if (!count || first == UINT32_MAX) {
    return;
  }
  std::lock_guard lock(view_heap_mutex_);
  auto at = std::lower_bound(view_free_.begin(), view_free_.end(), std::make_pair(first, 0u));
  at = view_free_.insert(at, {first, count});
  // Joined with its neighbors.
  if (at + 1 != view_free_.end() && at->first + at->second == (at + 1)->first) {
    at->second += (at + 1)->second;
    view_free_.erase(at + 1);
  }
  if (at != view_free_.begin() && (at - 1)->first + (at - 1)->second == at->first) {
    (at - 1)->second += at->second;
    view_free_.erase(at);
  }
}

D3D12_CPU_DESCRIPTOR_HANDLE D3D12Device::ViewCpu(uint32_t index) const {
  return {view_heap_->GetCPUDescriptorHandleForHeapStart().ptr + size_t(index) * view_increment_};
}

D3D12_GPU_DESCRIPTOR_HANDLE D3D12Device::ViewGpu(uint32_t index) const {
  return {view_heap_->GetGPUDescriptorHandleForHeapStart().ptr + uint64_t(index) * view_increment_};
}

D3D12_GPU_DESCRIPTOR_HANDLE D3D12Device::SamplerGpu(uint32_t index) const {
  return {sampler_heap_->GetGPUDescriptorHandleForHeapStart().ptr +
          uint64_t(index) * sampler_increment_};
}

uint32_t D3D12Device::SamplerTable(D3D12BindingSet& set) {
  std::lock_guard lock(view_heap_mutex_);
  if (set.sampler_generation == sampler_generation_) {
    return set.sampler_table;
  }
  std::string key(set.samplers.size() * 4, '\0');
  for (size_t i = 0; i < set.samplers.size(); i++) {
    const uint32_t id = set.samplers[i] ? set.samplers[i]->id : 0;
    std::memcpy(&key[i * 4], &id, 4);
  }
  auto found = sampler_tables_.find(key);
  if (found == sampler_tables_.end()) {
    const uint32_t count = uint32_t(set.samplers.size());
    if (sampler_used_ + count > kSamplerHeapSize) {
      // Full: started again. Tables already recorded this frame may now be
      // wrong for it; the next is right.
      SBX_LOG_WARN("renderer: D3D12: the sampler heap filled ({} tables): emptied",
                   sampler_tables_.size());
      sampler_tables_.clear();
      sampler_used_ = 0;
      sampler_generation_++;
    }
    const uint32_t first = sampler_used_;
    sampler_used_ += count;
    const D3D12_CPU_DESCRIPTOR_HANDLE start = sampler_heap_->GetCPUDescriptorHandleForHeapStart();
    for (uint32_t i = 0; i < count; i++) {
      D3D12_SAMPLER_DESC desc{};
      if (set.samplers[i]) {
        desc = set.samplers[i]->desc;
      } else {
        desc.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
        desc.AddressU = desc.AddressV = desc.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        desc.MaxLOD = D3D12_FLOAT32_MAX;
      }
      device_->CreateSampler(&desc, {start.ptr + size_t(first + i) * sampler_increment_});
    }
    found = sampler_tables_.emplace(std::move(key), first).first;
  }
  set.sampler_table = found->second;
  set.sampler_generation = sampler_generation_;
  return set.sampler_table;
}

BindingPool* D3D12Device::DoCreateBindingPool(const BindingPoolDesc& desc) {
  auto* pool = new D3D12BindingPool;
  for (const BindingPoolDesc::Size& size : desc.sizes) {
    if (size.type != BindingType::kSampler && size.type != BindingType::kUniformBufferDynamic) {
      pool->size += size.count;
    }
  }
  pool->max_sets = desc.max_sets;
  if (pool->size) {
    pool->first = AllocateViewRange(pool->size);
    if (pool->first == UINT32_MAX) {
      SBX_LOG_ERROR("renderer: D3D12: the descriptor heap is full ({} more wanted)",
                    pool->size);
      delete pool;
      return nullptr;
    }
  }
  return pool;
}

BindingSet* D3D12Device::AllocateSet(BindingPool* base, BindingLayout* layout_base) {
  auto* pool = static_cast<D3D12BindingPool*>(base);
  auto* layout = static_cast<D3D12BindingLayout*>(layout_base);
  if (pool->sets_used >= pool->max_sets || pool->used + layout->table_size > pool->size) {
    return nullptr;
  }
  if (pool->sets_used == pool->sets.size()) {
    pool->sets.push_back(std::make_unique<D3D12BindingSet>());
  }
  D3D12BindingSet* set = pool->sets[pool->sets_used++].get();
  set->layout = layout;
  set->table = pool->first + pool->used;
  pool->used += layout->table_size;
  set->samplers.assign(layout->sampler_count, nullptr);
  set->dynamic.assign(layout->dynamic_count, {});
  set->storage.clear();
  set->sampler_generation = 0;
  return reinterpret_cast<BindingSet*>(set);
}

void D3D12Device::ResetPool(BindingPool* base) {
  auto* pool = static_cast<D3D12BindingPool*>(base);
  pool->used = 0;
  pool->sets_used = 0;
}

void D3D12Device::WriteBindings(std::span<const BindingWrite> writes) {
  for (const BindingWrite& w : writes) {
    auto* set = reinterpret_cast<D3D12BindingSet*>(w.set);
    const BindingSlot* slot = set->layout->Find(w.binding);
    if (!slot) {
      continue;
    }
    switch (w.type) {
      case BindingType::kSampledTexture:
      case BindingType::kCombinedTextureSampler:
        if (auto* view = static_cast<D3D12TextureView*>(w.view); view && view->has_srv) {
          device_->CopyDescriptorsSimple(1, ViewCpu(set->table + slot->table + w.element),
                                         view->srv, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        }
        if (w.type == BindingType::kCombinedTextureSampler) {
          set->samplers[slot->sampler + w.element] = static_cast<D3D12Sampler*>(w.sampler);
          set->sampler_generation = 0;
        }
        break;
      case BindingType::kSampler:
        set->samplers[slot->sampler + w.element] = static_cast<D3D12Sampler*>(w.sampler);
        set->sampler_generation = 0;
        break;
      case BindingType::kStorageTexture:
        if (auto* view = static_cast<D3D12TextureView*>(w.view); view && view->has_uav) {
          device_->CopyDescriptorsSimple(1, ViewCpu(set->table + slot->table + w.element),
                                         view->uav, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        }
        break;
      case BindingType::kStorageBuffer: {
        auto* buffer = static_cast<D3D12Buffer*>(w.buffer);
        if (!buffer) {
          break;
        }
        const uint64_t range = w.range == UINT64_MAX ? buffer->size() - w.offset : w.range;
        const D3D12_CPU_DESCRIPTOR_HANDLE target = ViewCpu(set->table + slot->table + w.element);
        if (slot->read_only) {
          D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
          srv.Format = DXGI_FORMAT_R32_TYPELESS;
          srv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
          srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
          srv.Buffer.FirstElement = w.offset / 4;
          srv.Buffer.NumElements = UINT((range + 3) / 4);
          srv.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
          device_->CreateShaderResourceView(buffer->resource.Get(), &srv, target);
        } else {
          D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
          uav.Format = DXGI_FORMAT_R32_TYPELESS;
          uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
          uav.Buffer.FirstElement = w.offset / 4;
          uav.Buffer.NumElements = UINT((range + 3) / 4);
          uav.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
          device_->CreateUnorderedAccessView(buffer->resource.Get(), nullptr, &uav, target);
        }
        if (buffer->memory() == Memory::kDevice) {
          set->storage.push_back({buffer, !slot->read_only});
        }
        break;
      }
      case BindingType::kUniformBufferDynamic:
        set->dynamic[slot->dynamic + w.element] = {static_cast<D3D12Buffer*>(w.buffer), w.offset};
        break;
    }
  }
}

void D3D12Device::Defer(ComPtr<IUnknown> object) {
  if (!object) {
    return;
  }
  uint64_t value;
  {
    std::lock_guard lock(queue_mutex_);
    value = fence_value_ + 1;  // the next submission's: it may hold the last use
  }
  std::lock_guard lock(garbage_mutex_);
  garbage_.push_back({value, std::move(object)});
}

void D3D12Device::CollectGarbage() {
  const uint64_t done = fence_->GetCompletedValue();
  std::lock_guard lock(garbage_mutex_);
  while (!garbage_.empty() && garbage_.front().first <= done) {
    garbage_.pop_front();
  }
}

// Objects the GPU may still use are released once it's past them; the
// passes destroy only what they're done with, as on Vulkan.
void D3D12Device::DoDestroy(Buffer* buffer) {
  if (auto* b = static_cast<D3D12Buffer*>(buffer)) {
    Defer(std::move(b->resource));
    delete b;
  }
}

void D3D12Device::DoDestroy(Texture* texture) {
  if (auto* t = static_cast<D3D12Texture*>(texture)) {
    Defer(std::move(t->resource));
    delete t;
  }
}

void D3D12Device::DoDestroy(TextureView* view) {
  if (auto* v = static_cast<D3D12TextureView*>(view)) {
    // Descriptors are copied into the binding sets, so these can go now.
    if (v->has_srv) views_.Free(v->srv);
    if (v->has_uav) views_.Free(v->uav);
    if (v->has_rtv) rtvs_.Free(v->rtv);
    if (v->has_dsv) dsvs_.Free(v->dsv);
    delete v;
  }
}

void D3D12Device::DoDestroy(Sampler* sampler) {
  delete static_cast<D3D12Sampler*>(sampler);
}

void D3D12Device::DoDestroy(Shader* shader) {
  delete static_cast<D3D12Shader*>(shader);
}

void D3D12Device::DoDestroy(BindingLayout* layout) {
  delete static_cast<D3D12BindingLayout*>(layout);
}

void D3D12Device::DoDestroy(PipelineLayout* layout) {
  if (auto* l = static_cast<D3D12PipelineLayout*>(layout)) {
    Defer(std::move(l->root));
    delete l;
  }
}

void D3D12Device::DoDestroy(Pipeline* pipeline) {
  if (auto* p = static_cast<D3D12Pipeline*>(pipeline)) {
    Defer(std::move(p->state));
    for (D3D12Pipeline::Variant& variant : p->variants) {
      Defer(std::move(variant.state));
    }
    delete p;
  }
}

void D3D12Device::DoDestroy(BindingPool* pool) {
  if (auto* p = static_cast<D3D12BindingPool*>(pool)) {
    // The range is reused at once: the passes destroy pools when idle.
    FreeViewRange(p->first, p->size);
    delete p;
  }
}

// The DXIL is cached on disk (CompileDxil); the drivers keep their own.
bool D3D12Device::LoadPipelineCache(const std::vector<uint8_t>&) {
  return false;
}

std::vector<uint8_t> D3D12Device::PipelineCacheData() {
  return {};
}

CommandList* D3D12Device::DoCreateCommandList() {
  auto list = std::make_unique<D3D12CommandList>(this);
  if (!list->Init()) {
    return nullptr;
  }
  return list.release();
}

void D3D12Device::ResetCommandList(CommandList* commands) {
  static_cast<D3D12CommandList*>(commands)->Recycle();
}

void D3D12Device::DoDestroy(CommandList* commands) {
  delete static_cast<D3D12CommandList*>(commands);
}

CommandList* D3D12Device::BeginImmediate() {
  immediate_mutex_.lock();
  immediate_->Begin();
  return immediate_.get();
}

void D3D12Device::SubmitImmediate(CommandList* commands) {
  commands->End();
  CommandList* lists[] = {commands};
  WaitFor(Submit(lists));
  immediate_->Recycle();
  immediate_mutex_.unlock();
}

uint64_t D3D12Device::Submit(std::span<CommandList* const> lists) {
  std::lock_guard lock(queue_mutex_);
  for (CommandList* commands : lists) {
    ID3D12CommandList* list = static_cast<D3D12CommandList*>(commands)->list();
    queue_->ExecuteCommandLists(1, &list);
  }
  queue_->Signal(fence_.Get(), ++fence_value_);
  LogMessages();
  return fence_value_;
}

void D3D12Device::WaitFor(uint64_t value) {
  if (fence_->GetCompletedValue() < value) {
    fence_->SetEventOnCompletion(value, fence_event_);
    WaitForSingleObject(fence_event_, INFINITE);
  }
  CollectGarbage();
}

TimestampPool* D3D12Device::DoCreateTimestampPool(uint32_t count) {
  UINT64 frequency = 0;
  if (count == 0 || FAILED(queue_->GetTimestampFrequency(&frequency)) || frequency == 0) {
    return nullptr;
  }
  auto pool = std::make_unique<D3D12TimestampPool>();
  D3D12_QUERY_HEAP_DESC heap{};
  heap.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
  heap.Count = count;
  D3D12_RESOURCE_DESC resource{};
  resource.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
  resource.Width = std::max<uint64_t>((uint64_t(count) * 8 + 255) & ~uint64_t(255), 256);
  resource.Height = resource.DepthOrArraySize = resource.MipLevels = 1;
  resource.SampleDesc.Count = 1;
  resource.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
  const D3D12_HEAP_PROPERTIES readback = HeapProperties(D3D12_HEAP_TYPE_READBACK);
  void* mapped = nullptr;
  if (FAILED(device_->CreateQueryHeap(&heap, IID_PPV_ARGS(&pool->heap))) ||
      FAILED(device_->CreateCommittedResource(&readback, D3D12_HEAP_FLAG_NONE, &resource,
                                              D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                              IID_PPV_ARGS(&pool->readback))) ||
      FAILED(pool->readback->Map(0, nullptr, &mapped))) {
    return nullptr;
  }
  pool->mapped = static_cast<const uint64_t*>(mapped);
  pool->count_ = count;
  pool->period_ns_ = 1e9 / double(frequency);
  return pool.release();
}

void D3D12Device::DoDestroy(TimestampPool* pool) {
  delete static_cast<D3D12TimestampPool*>(pool);
}

bool D3D12Device::ReadTimestamps(TimestampPool* pool, uint32_t first, uint32_t count,
                                 uint64_t* ticks) {
  auto* p = static_cast<D3D12TimestampPool*>(pool);
  if (!p || !p->mapped || count == 0 || first + count > p->count()) {
    return false;
  }
  std::memcpy(ticks, p->mapped + first, count * sizeof(uint64_t));
  return true;
}

void D3D12Device::WaitIdle() {
  uint64_t value;
  {
    std::lock_guard lock(queue_mutex_);
    queue_->Signal(fence_.Get(), ++fence_value_);
    value = fence_value_;
  }
  WaitFor(value);
}

}  // namespace renderer::gpu::d3d12
