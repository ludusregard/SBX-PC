// FSR's D3D12 parts, apart from upscaler_fsr.cpp (see upscaler_fsr_dx12.h).
// Built with FSR; empty without the D3D12 back end.

#ifdef SBX_HAS_D3D12

#include "renderer/upscaler_fsr_dx12.h"

#include "renderer/d3d12/gpu_d3d12.h"

#include <dx12/ffx_api_dx12.h>

namespace renderer::fsr_dx12 {

ffxReturnCode_t CreateContext(PfnFfxCreateContext create_context, ffxContext* context,
                              ffxCreateContextDescUpscale& create, gpu::Device* device) {
  ffxCreateBackendDX12Desc backend{};
  backend.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12;
  backend.device = static_cast<gpu::d3d12::D3D12Device*>(device)->device();
  create.header.pNext = &backend.header;
  const ffxReturnCode_t result = create_context(context, &create.header, nullptr);
  create.header.pNext = nullptr;  // `backend` ends here
  return result;
}

FfxApiResource Resource(gpu::Texture* texture, uint32_t state) {
  return ffxApiGetResourceDX12(static_cast<gpu::d3d12::D3D12Texture*>(texture)->resource.Get(),
                               state);
}

}  // namespace renderer::fsr_dx12

#endif  // SBX_HAS_D3D12
