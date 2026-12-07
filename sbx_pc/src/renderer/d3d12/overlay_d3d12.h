// The overlay's D3D12 drawer: ImGui's DX12 back-end, recording the shared
// overlay's panels (renderer/overlay.h) onto the swapchain buffer.

#pragma once

#include "renderer/overlay.h"

#include <d3d12.h>

namespace renderer::gpu::d3d12 {
class D3D12Device;
}

namespace renderer::overlay::d3d12 {

// Render thread, once the device and swapchain exist. On false the renderer
// carries on without the overlay.
bool Init(SDL_Window* window, gpu::d3d12::D3D12Device* device, DXGI_FORMAT format,
          uint32_t frames_in_flight);
// Before the device goes (a renderer switch, or the end).
void Shutdown();

// Render thread. `target` is in RENDER_TARGET. Leaves ImGui's root signature
// and pipeline bound on the list.
void Draw(ID3D12GraphicsCommandList* list, D3D12_CPU_DESCRIPTOR_HANDLE target,
          gpu::Extent2D extent, const FrameInfo& frame);

}  // namespace renderer::overlay::d3d12
