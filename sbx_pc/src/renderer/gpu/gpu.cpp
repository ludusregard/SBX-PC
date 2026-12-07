// The GPU layer's shared helpers (gpu.h).

#include "renderer/gpu/gpu.h"

#include <cctype>
#include <string>

#include "base/log.h"
#include "base/settings.h"

SBX_SETTING_STRING(renderer_api, "vulkan", "Graphics", "Graphics API", "");

namespace renderer::gpu {

const char* ApiName(Api api) {
  switch (api) {
    case Api::kVulkan:
      return "Vulkan";
    case Api::kD3D12:
      return "D3D12";
  }
  return "?";
}

bool HasBackend(Api api) {
  switch (api) {
    case Api::kVulkan:
      return true;
    case Api::kD3D12:
#if defined(SBX_HAS_D3D12)
      return true;
#else
      return false;
#endif
  }
  return false;
}

Api SelectedApi() {
  std::string name = SBX_GET(renderer_api);
  for (char& c : name) {
    c = char(std::tolower(static_cast<unsigned char>(c)));
  }
  Api api = Api::kVulkan;
  if (name == "d3d12" || name == "dx12") {
    api = Api::kD3D12;
  } else if (!name.empty() && name != "vulkan") {
    SBX_LOG_WARN("renderer: --renderer_api={}: not vulkan or d3d12; Vulkan", name);
  }
  if (!HasBackend(api)) {
    SBX_LOG_WARN("renderer: --renderer_api={}: this build has no {} backend; Vulkan", name,
                 ApiName(api));
    api = Api::kVulkan;
  }
  return api;
}

namespace {
struct FormatInfo {
  const char* name;
  uint32_t bytes;  // per pixel, or per 4x4 block
  uint32_t dxgi;   // DXGI_FORMAT (dxgiformat.h)
  bool compressed, depth;
};
constexpr FormatInfo kFormats[] = {
    {"undefined", 0, 0, false, false},
    {"R8_UNORM", 1, 61, false, false},
    {"R8G8_UNORM", 2, 49, false, false},
    {"R8G8B8A8_UNORM", 4, 28, false, false},
    {"B8G8R8A8_UNORM", 4, 87, false, false},
    {"A2B10G10R10_UNORM", 4, 24, false, false},  // DXGI R10G10B10A2_UNORM
    {"R16_UNORM", 2, 56, false, false},
    {"R16G16_UNORM", 4, 35, false, false},
    {"R16G16B16A16_UNORM", 8, 11, false, false},
    {"R16_SFLOAT", 2, 54, false, false},
    {"R16G16_SFLOAT", 4, 34, false, false},
    {"R16G16B16A16_SFLOAT", 8, 10, false, false},
    {"R32_SFLOAT", 4, 41, false, false},
    {"R32G32_SFLOAT", 8, 16, false, false},
    {"R32G32B32A32_SFLOAT", 16, 2, false, false},
    {"R32_UINT", 4, 42, false, false},
    {"R32G32_UINT", 8, 17, false, false},
    {"D32_SFLOAT_S8_UINT", 8, 20, false, true},
    {"BC1", 8, 71, true, false},
    {"BC2", 16, 74, true, false},
    {"BC3", 16, 77, true, false},
    {"BC5", 16, 83, true, false},
    {"BC7", 16, 98, true, false},
};
static_assert(std::size(kFormats) == size_t(Format::kCount));

const FormatInfo& Info(Format format) {
  return kFormats[uint32_t(format) < uint32_t(Format::kCount) ? uint32_t(format) : 0];
}
}  // namespace

bool IsBlockCompressed(Format format) {
  return Info(format).compressed;
}
bool IsDepth(Format format) {
  return Info(format).depth;
}
uint32_t BytesPerBlock(Format format) {
  return Info(format).bytes;
}
const char* FormatName(Format format) {
  return Info(format).name;
}

uint32_t DxgiFormat(Format format) {
  return Info(format).dxgi;
}

uint32_t DdsDxgiFormat(Format format) {
  // The frame dumps never wrote B8G8R8A8 images as DDS: keep it so.
  return format == Format::kB8G8R8A8Unorm ? 0 : Info(format).dxgi;
}

void CommandList::Transition(Texture* texture, uint32_t aspect, Layout& layout, Layout wanted) {
  if (layout == wanted) {
    return;
  }
  TextureBarrier barrier;
  barrier.texture = texture;
  barrier.aspect = aspect;
  barrier.old_layout = layout;
  barrier.new_layout = wanted;
  Barrier(kSyncAll, kSyncAll, {&barrier, 1});
  layout = wanted;
}

}  // namespace renderer::gpu
