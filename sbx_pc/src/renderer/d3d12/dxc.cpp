#include "renderer/d3d12/dxc.h"

#include "base/log.h"
#include "helpers/executable.h"

#include <windows.h>

#include <unknwn.h>


#include <filesystem>
#include <mutex>
#include <format>
#include <vector>

namespace renderer::gpu::d3d12 {
namespace {

// The parts of dxcapi.h used here, declared without its __uuidof machinery
// (so MinGW's headers do too); the GUIDs are dxcapi.h's.
struct DxcBuffer {
  const void* ptr;
  size_t size;
  UINT encoding;
};
constexpr UINT kUtf8 = 65001;

struct IDxcBlob : public IUnknown {
  virtual void* STDMETHODCALLTYPE GetBufferPointer() = 0;
  virtual SIZE_T STDMETHODCALLTYPE GetBufferSize() = 0;
};
struct IDxcBlobEncoding : public IDxcBlob {
  virtual HRESULT STDMETHODCALLTYPE GetEncoding(BOOL* known, UINT32* code_page) = 0;
};
struct IDxcOperationResult : public IUnknown {
  virtual HRESULT STDMETHODCALLTYPE GetStatus(HRESULT* status) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetResult(IDxcBlob** result) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetErrorBuffer(IDxcBlobEncoding** errors) = 0;
};
struct IDxcCompiler3 : public IUnknown {
  virtual HRESULT STDMETHODCALLTYPE Compile(const DxcBuffer* source, LPCWSTR* arguments,
                                            UINT32 argument_count, IUnknown* include_handler,
                                            REFIID riid, void** result) = 0;
  virtual HRESULT STDMETHODCALLTYPE Disassemble(const DxcBuffer* object, REFIID riid,
                                                void** result) = 0;
};
struct IDxcVersionInfo : public IUnknown {
  virtual HRESULT STDMETHODCALLTYPE GetVersion(UINT32* major, UINT32* minor) = 0;
  virtual HRESULT STDMETHODCALLTYPE GetFlags(UINT32* flags) = 0;
};

constexpr GUID kClsidCompiler = {
    0x73e22d93, 0xe6ce, 0x47f3, {0xb5, 0xbf, 0xf0, 0x66, 0x4f, 0x39, 0xc1, 0xb0}};
constexpr GUID kIidCompiler3 = {
    0x228b4687, 0x5a6a, 0x4730, {0x90, 0x0c, 0x97, 0x02, 0xb2, 0x20, 0x3f, 0x54}};
constexpr GUID kIidOperationResult = {
    0xcedb484a, 0xd4e9, 0x445a, {0xb9, 0x91, 0xca, 0x21, 0xca, 0x15, 0x7d, 0xc2}};
constexpr GUID kIidVersionInfo = {
    0xb04f5b50, 0x2059, 0x4f12, {0xa8, 0xff, 0xa1, 0xe0, 0xcd, 0xe1, 0xcc, 0x7e}};

using CreateInstanceFn = HRESULT(WINAPI*)(REFCLSID, REFIID, void**);

std::wstring Widen(const std::string& text) {
  std::wstring wide(text.size(), L'\0');
  for (size_t i = 0; i < text.size(); i++) {
    wide[i] = wchar_t(static_cast<unsigned char>(text[i]));  // ASCII names and values
  }
  return wide;
}

}  // namespace

struct Dxc::Impl {
  HMODULE module = nullptr;
  CreateInstanceFn create = nullptr;
  // Compilers not compiling. A compiler runs one compile at a time, so each
  // compile takes one (made when none is free: the pipeline warm-up's
  // workers compile side by side) and gives it back.
  std::vector<IDxcCompiler3*> idle;
  std::mutex mutex;  // idle
  ~Impl() {
    for (IDxcCompiler3* compiler : idle) {
      compiler->Release();
    }
    if (module) {
      FreeLibrary(module);
    }
  }
};

Dxc::Dxc() : impl_(std::make_unique<Impl>()) {}
Dxc::~Dxc() = default;

bool Dxc::Init() {
  std::error_code error;
  std::filesystem::path folder = helpers::ExecutableFolder(error);
  // dxil.dll is loaded by dxcompiler.dll, from the same folder.
  impl_->module = LoadLibraryW((folder / L"dxcompiler.dll").c_str());
  if (!impl_->module) {
    SBX_LOG_ERROR("renderer: D3D12: dxcompiler.dll isn't next to the executable");
    return false;
  }
  auto create = reinterpret_cast<CreateInstanceFn>(
      reinterpret_cast<void*>(GetProcAddress(impl_->module, "DxcCreateInstance")));
  IDxcCompiler3* compiler = nullptr;
  if (!create ||
      FAILED(create(kClsidCompiler, kIidCompiler3, reinterpret_cast<void**>(&compiler)))) {
    SBX_LOG_ERROR("renderer: D3D12: dxcompiler.dll: no compiler");
    return false;
  }
  impl_->create = create;
  impl_->idle.push_back(compiler);
  version_ = "dxc";
  IDxcVersionInfo* info = nullptr;
  if (SUCCEEDED(compiler->QueryInterface(kIidVersionInfo, reinterpret_cast<void**>(&info)))) {
    UINT32 major = 0, minor = 0;
    info->GetVersion(&major, &minor);
    version_ = std::format("dxc {}.{}", major, minor);
    info->Release();
  }
  if (!std::filesystem::exists(folder / L"dxil.dll", error)) {
    SBX_LOG_WARN("renderer: D3D12: dxil.dll isn't next to the executable: shaders "
                 "won't be signed, and D3D12 refuses unsigned shaders outside developer mode");
  }
  SBX_LOG_INFO("renderer: D3D12: {}", version_);
  return true;
}

bool Dxc::Compile(const std::string& source, const std::string& profile,
                  std::span<const d3d::Define> defines, std::vector<uint8_t>& dxil,
                  std::string& error, const char* entry) {
  std::vector<std::wstring> strings = {L"-E", Widen(entry), L"-T", Widen(profile), L"-O3",
                                       L"-Qstrip_debug", L"-Qstrip_reflect"};
  for (const d3d::Define& define : defines) {
    strings.push_back(L"-D");
    strings.push_back(Widen(define.name + "=" + define.value));
  }
  std::vector<LPCWSTR> arguments;
  for (const std::wstring& string : strings) {
    arguments.push_back(string.c_str());
  }
  DxcBuffer buffer{source.data(), source.size(), kUtf8};
  IDxcCompiler3* compiler = nullptr;
  {
    std::lock_guard lock(impl_->mutex);
    if (!impl_->idle.empty()) {
      compiler = impl_->idle.back();
      impl_->idle.pop_back();
    }
  }
  if (!compiler && (!impl_->create ||
                    FAILED(impl_->create(kClsidCompiler, kIidCompiler3,
                                         reinterpret_cast<void**>(&compiler))))) {
    error = "DXC: no compiler";
    return false;
  }
  IDxcOperationResult* result = nullptr;
  const HRESULT ran = compiler->Compile(&buffer, arguments.data(), UINT32(arguments.size()),
                                        nullptr, kIidOperationResult,
                                        reinterpret_cast<void**>(&result));
  {
    std::lock_guard lock(impl_->mutex);
    impl_->idle.push_back(compiler);
  }
  if (FAILED(ran) || !result) {
    error = "DXC failed to run";
    return false;
  }
  HRESULT status = E_FAIL;
  result->GetStatus(&status);
  bool ok = SUCCEEDED(status);
  if (ok) {
    IDxcBlob* blob = nullptr;
    if (SUCCEEDED(result->GetResult(&blob)) && blob) {
      const auto* bytes = static_cast<const uint8_t*>(blob->GetBufferPointer());
      dxil.assign(bytes, bytes + blob->GetBufferSize());
      blob->Release();
    } else {
      ok = false;
    }
  }
  if (!ok) {
    IDxcBlobEncoding* errors = nullptr;
    if (SUCCEEDED(result->GetErrorBuffer(&errors)) && errors) {
      error.assign(static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize());
      errors->Release();
    }
  }
  result->Release();
  return ok && !dxil.empty();
}

}  // namespace renderer::gpu::d3d12
