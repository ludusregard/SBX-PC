// DXC compiles the D3D12 back end's HLSL (d3d/shader_cross.h) to DXIL.
// dxcompiler.dll and dxil.dll load from the executable's folder; the build
// copies them from thirdparty/dxc. docs/renderer.md, docs/build_run.md

#pragma once

#include "renderer/d3d/shader_cross.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace renderer::gpu::d3d12 {

class Dxc {
 public:
  Dxc();
  ~Dxc();
  // Returns false, with the error logged, if DXC can't be loaded.
  bool Init();
  // `profile` is e.g. "ps_6_0". Any thread. Returns false with `error` set on
  // failure.
  bool Compile(const std::string& source, const std::string& profile,
               std::span<const d3d::Define> defines, std::vector<uint8_t>& dxil,
               std::string& error, const char* entry = "main");
  // The DLL's version, for the disk cache's keys.
  const std::string& version() const { return version_; }

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  std::string version_;
};

}  // namespace renderer::gpu::d3d12
