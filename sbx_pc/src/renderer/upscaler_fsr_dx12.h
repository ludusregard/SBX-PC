// FSR's D3D12 parts (upscaler_fsr_dx12.cpp). The FSR SDK's Vulkan and D3D12
// headers (vk/ffx_api_vk.h, dx12/ffx_api_dx12.h) define the same allocator
// typedefs differently, so they can't share a file: upscaler_fsr.cpp includes
// the Vulkan one, upscaler_fsr_dx12.cpp the D3D12 one.

#pragma once

#include <ffx_api.h>
#include <ffx_api_types.h>
#include <ffx_upscale.h>

#include "renderer/gpu/gpu.h"

namespace renderer::fsr_dx12 {

// Makes `context` on the D3D12 device: `create` with a D3D12 back end chained
// on, through the D3D12 loader's ffxCreateContext.
ffxReturnCode_t CreateContext(PfnFfxCreateContext create_context, ffxContext* context,
                              ffxCreateContextDescUpscale& create, gpu::Device* device);

// A D3D12 texture as FSR's resource, in `state`.
FfxApiResource Resource(gpu::Texture* texture, uint32_t state);

}  // namespace renderer::fsr_dx12
