#include "renderer/d3d12/overlay_d3d12.h"

#include "renderer/d3d12/gpu_d3d12.h"

#include "base/log.h"

#include <imgui.h>
#include <imgui_impl_dx12.h>

namespace renderer::overlay::d3d12 {
namespace {

bool g_ready = false;

// ImGui's textures (the font atlas) get descriptors in the device's heap,
// which the frame's command list has set.
void AllocateDescriptor(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE* cpu,
                        D3D12_GPU_DESCRIPTOR_HANDLE* gpu) {
  auto* device = static_cast<gpu::d3d12::D3D12Device*>(info->UserData);
  const uint32_t index = device->AllocateViewRange(1);
  *cpu = device->ViewCpu(index);
  *gpu = device->ViewGpu(index);
}

void FreeDescriptor(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE cpu,
                    D3D12_GPU_DESCRIPTOR_HANDLE) {
  auto* device = static_cast<gpu::d3d12::D3D12Device*>(info->UserData);
  const D3D12_CPU_DESCRIPTOR_HANDLE start = device->ViewCpu(0);
  const D3D12_CPU_DESCRIPTOR_HANDLE next = device->ViewCpu(1);
  device->FreeViewRange(uint32_t((cpu.ptr - start.ptr) / (next.ptr - start.ptr)), 1);
}

}  // namespace

bool Init(SDL_Window* window, gpu::d3d12::D3D12Device* device, DXGI_FORMAT format,
          uint32_t frames_in_flight) {
  if (!BeginInit(window, Backend::kD3D12)) {
    return false;
  }
  ImGui_ImplDX12_InitInfo init;
  init.Device = device->device();
  init.CommandQueue = device->queue();
  init.NumFramesInFlight = int(frames_in_flight);
  init.RTVFormat = format;
  init.DSVFormat = DXGI_FORMAT_UNKNOWN;
  init.UserData = device;
  init.SrvDescriptorHeap = device->view_heap();
  init.SrvDescriptorAllocFn = AllocateDescriptor;
  init.SrvDescriptorFreeFn = FreeDescriptor;
  if (!ImGui_ImplDX12_Init(&init)) {
    SBX_LOG_ERROR("renderer: overlay: the D3D12 back-end didn't start");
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
  ImGui_ImplDX12_Shutdown();
  g_ready = false;
}

void Draw(ID3D12GraphicsCommandList* list, D3D12_CPU_DESCRIPTOR_HANDLE target,
          gpu::Extent2D extent, const FrameInfo& frame) {
  if (!g_ready) {
    return;
  }
  ImDrawData* data = BuildFrame(frame, [] { ImGui_ImplDX12_NewFrame(); });
  if (!data) {
    return;
  }
  list->OMSetRenderTargets(1, &target, FALSE, nullptr);
  const D3D12_VIEWPORT viewport{0, 0, float(extent.width), float(extent.height), 0, 1};
  list->RSSetViewports(1, &viewport);
  ImGui_ImplDX12_RenderDrawData(data, list);
}

}  // namespace renderer::overlay::d3d12
