// The upscalers' shared parts: which one, the Vulkan extensions and
// features they ask for, and loading their libraries. See upscaler.h.

#include "renderer/upscaler.h"

#include "base/log.h"

#include <algorithm>
#include <string>
#include <string_view>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace renderer {

const char* UpscalerName(UpscalerKind kind) {
  switch (kind) {
    case UpscalerKind::kDlss: return "DLSS";
    case UpscalerKind::kFsr: return "FSR";
    case UpscalerKind::kXess: return "XeSS";
  }
  return "?";
}

std::unique_ptr<Upscaler> CreateUpscaler(UpscalerKind kind, gpu::Device* device) {
  switch (kind) {
    case UpscalerKind::kDlss:
#ifdef SBX_HAS_DLSS
      return CreateDlss(device);
#else
      break;
#endif
    case UpscalerKind::kFsr:
#ifdef SBX_HAS_FSR
      return CreateFsr(device);
#else
      break;
#endif
    case UpscalerKind::kXess:
#ifdef SBX_HAS_XESS
      return CreateXess(device);
#else
      break;
#endif
  }
  SBX_LOG_WARN("renderer: upscaler: {} isn't in this build (its SDK wasn't in thirdparty/)",
               UpscalerName(kind));
  return nullptr;
}

namespace {

void AddOnce(std::vector<const char*>& to, const std::vector<const char*>& names) {
  for (const char* name : names) {
    if (std::none_of(to.begin(), to.end(),
                     [&](const char* e) { return std::string_view(e) == name; })) {
      to.push_back(name);
    }
  }
}

}  // namespace

std::vector<const char*> UpscalerVulkanInstanceExtensions() {
  std::vector<const char*> out;
#ifdef SBX_HAS_DLSS
  AddOnce(out, DlssVulkanInstanceExtensions());
#endif
#ifdef SBX_HAS_XESS
  AddOnce(out, XessVulkanInstanceExtensions());
#endif
  return out;
}

std::vector<const char*> UpscalerVulkanDeviceExtensions(void* instance, void* physical_device) {
  std::vector<const char*> out;
#ifdef SBX_HAS_DLSS
  AddOnce(out, DlssVulkanDeviceExtensions());
#endif
#ifdef SBX_HAS_XESS
  AddOnce(out, XessVulkanDeviceExtensions(instance, physical_device));
#endif
  (void)instance;
  (void)physical_device;
  return out;
}

void UpscalerVulkanDeviceFeatures(void* instance, void* physical_device, void* features) {
#ifdef SBX_HAS_XESS
  XessVulkanDeviceFeatures(instance, physical_device, features);
#endif
  (void)instance;
  (void)physical_device;
  (void)features;
}

void UpscalerVulkanWithoutXess() {
#ifdef SBX_HAS_XESS
  XessVulkanUnavailable();
#endif
}

void* LoadUpscalerLibrary(const char* name) {
#ifdef _WIN32
  // Next to the exe first, then the usual search.
  wchar_t exe[MAX_PATH];
  DWORD length = GetModuleFileNameW(nullptr, exe, MAX_PATH);
  if (length > 0 && length < MAX_PATH) {
    std::wstring path(exe, length);
    path.resize(path.find_last_of(L"\\/") + 1);
    for (const char* c = name; *c; c++) {
      path += wchar_t(*c);
    }
    if (HMODULE module = LoadLibraryW(path.c_str())) {
      return module;
    }
  }
  return LoadLibraryA(name);
#else
  (void)name;
  return nullptr;
#endif
}

void* UpscalerSymbol(void* library, const char* name) {
#ifdef _WIN32
  return library ? reinterpret_cast<void*>(GetProcAddress(HMODULE(library), name)) : nullptr;
#else
  (void)library;
  (void)name;
  return nullptr;
#endif
}

}  // namespace renderer
