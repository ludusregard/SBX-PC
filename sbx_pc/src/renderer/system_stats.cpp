#include "renderer/system_stats.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>

#if defined(_WIN32)
#include <windows.h>

#include <dxgi1_4.h>
#include <psapi.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

namespace renderer::system_stats {
namespace {

std::mutex g_mutex;
Stats g_stats;
std::once_flag g_started;

// NVML, loaded if the driver has it.

using NvmlDevice = void*;
struct NvmlUtilization {
  unsigned int gpu, memory;
};
struct NvmlMemory {
  unsigned long long total, free, used;
};
struct Nvml {
  bool ready = false;
  NvmlDevice device = nullptr;
  int (*get_utilization)(NvmlDevice, NvmlUtilization*) = nullptr;
  int (*get_temperature)(NvmlDevice, int, unsigned int*) = nullptr;
  int (*get_clock)(NvmlDevice, int, unsigned int*) = nullptr;
  int (*get_power)(NvmlDevice, unsigned int*) = nullptr;
  int (*get_memory)(NvmlDevice, NvmlMemory*) = nullptr;
  int (*get_fan)(NvmlDevice, unsigned int*) = nullptr;
  std::string name;
};

void* LoadSymbol(void* library, const char* name) {
#if defined(_WIN32)
  return reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(library), name));
#else
  return dlsym(library, name);
#endif
}

Nvml LoadNvml() {
  Nvml nvml;
#if defined(_WIN32)
  void* library = LoadLibraryW(L"nvml.dll");
  if (!library) {
    library = LoadLibraryW(L"C:\\Program Files\\NVIDIA Corporation\\NVSMI\\nvml.dll");
  }
#else
  void* library = dlopen("libnvidia-ml.so.1", RTLD_NOW);
#endif
  if (!library) {
    return nvml;
  }
  auto init = reinterpret_cast<int (*)()>(LoadSymbol(library, "nvmlInit_v2"));
  auto get_device = reinterpret_cast<int (*)(unsigned int, NvmlDevice*)>(
      LoadSymbol(library, "nvmlDeviceGetHandleByIndex_v2"));
  auto get_name = reinterpret_cast<int (*)(NvmlDevice, char*, unsigned int)>(
      LoadSymbol(library, "nvmlDeviceGetName"));
  nvml.get_utilization = reinterpret_cast<int (*)(NvmlDevice, NvmlUtilization*)>(
      LoadSymbol(library, "nvmlDeviceGetUtilizationRates"));
  nvml.get_temperature = reinterpret_cast<int (*)(NvmlDevice, int, unsigned int*)>(
      LoadSymbol(library, "nvmlDeviceGetTemperature"));
  nvml.get_clock = reinterpret_cast<int (*)(NvmlDevice, int, unsigned int*)>(
      LoadSymbol(library, "nvmlDeviceGetClockInfo"));
  nvml.get_power =
      reinterpret_cast<int (*)(NvmlDevice, unsigned int*)>(LoadSymbol(library, "nvmlDeviceGetPowerUsage"));
  nvml.get_memory =
      reinterpret_cast<int (*)(NvmlDevice, NvmlMemory*)>(LoadSymbol(library, "nvmlDeviceGetMemoryInfo"));
  nvml.get_fan =
      reinterpret_cast<int (*)(NvmlDevice, unsigned int*)>(LoadSymbol(library, "nvmlDeviceGetFanSpeed"));
  if (!init || !get_device || init() != 0 || get_device(0, &nvml.device) != 0) {
    return nvml;
  }
  char name[96] = {};
  if (get_name && get_name(nvml.device, name, sizeof(name)) == 0) {
    nvml.name = name;
  }
  nvml.ready = true;
  return nvml;
}

void SampleNvml(const Nvml& nvml, Stats& s) {
  if (!nvml.ready) {
    return;
  }
  s.gpu_name = nvml.name;
  NvmlUtilization use{};
  if (nvml.get_utilization && nvml.get_utilization(nvml.device, &use) == 0) {
    s.gpu_load = float(use.gpu);
    s.gpu_memory_load = float(use.memory);
  }
  unsigned int value = 0;
  if (nvml.get_temperature && nvml.get_temperature(nvml.device, 0, &value) == 0) {
    s.gpu_temperature = int(value);
  }
  if (nvml.get_clock && nvml.get_clock(nvml.device, 0, &value) == 0) {  // graphics
    s.gpu_clock = value;
  }
  if (nvml.get_clock && nvml.get_clock(nvml.device, 2, &value) == 0) {  // memory
    s.memory_clock = value;
  }
  if (nvml.get_power && nvml.get_power(nvml.device, &value) == 0) {  // milliwatts
    s.gpu_power = value / 1000.0f;
  }
  if (nvml.get_fan && nvml.get_fan(nvml.device, &value) == 0) {
    s.fan = int(value);
  }
  NvmlMemory memory{};
  if (nvml.get_memory && nvml.get_memory(nvml.device, &memory) == 0) {
    s.vram_total = memory.total;
    s.vram_used = memory.used;
  }
}

// CPU and memory.

#if defined(_WIN32)

uint64_t Ticks(const FILETIME& time) {
  return (uint64_t(time.dwHighDateTime) << 32) | time.dwLowDateTime;
}

std::string CpuName() {
  char name[128] = {};
  DWORD size = sizeof(name);
  if (RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                   "ProcessorNameString", RRF_RT_REG_SZ, nullptr, name, &size) != ERROR_SUCCESS) {
    return {};
  }
  std::string text = name;
  while (!text.empty() && text.back() == ' ') {
    text.pop_back();
  }
  return text;
}

struct CpuSampler {
  uint64_t idle = 0, total = 0, process = 0;
  std::chrono::steady_clock::time_point at;
  void Sample(Stats& s) {
    FILETIME idle_time, kernel, user, created, exited, process_kernel, process_user;
    if (!GetSystemTimes(&idle_time, &kernel, &user) ||
        !GetProcessTimes(GetCurrentProcess(), &created, &exited, &process_kernel,
                         &process_user)) {
      return;
    }
    const uint64_t now_idle = Ticks(idle_time);
    const uint64_t now_total = Ticks(kernel) + Ticks(user);  // kernel includes idle
    const uint64_t now_process = Ticks(process_kernel) + Ticks(process_user);
    if (total && now_total > total) {
      const double span = double(now_total - total);
      s.cpu_system = float(100.0 * (1.0 - double(now_idle - idle) / span));
      s.cpu_process = float(100.0 * double(now_process - process) / span);
    }
    idle = now_idle;
    total = now_total;
    process = now_process;
  }
};

void SampleMemory(Stats& s) {
  MEMORYSTATUSEX status{sizeof(status)};
  if (GlobalMemoryStatusEx(&status)) {
    s.ram_total = status.ullTotalPhys;
    s.ram_used = status.ullTotalPhys - status.ullAvailPhys;
  }
  PROCESS_MEMORY_COUNTERS counters{};
  if (K32GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters))) {
    s.ram_process = counters.WorkingSetSize;
  }
}

// Our video memory on the first GPU (DXGI, any vendor).
struct DxgiSampler {
  IDXGIAdapter3* adapter = nullptr;
  bool tried = false;
  void Sample(Stats& s) {
    if (!tried) {
      tried = true;
      HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
      auto create = dxgi ? reinterpret_cast<HRESULT(WINAPI*)(REFIID, void**)>(
                               reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory1")))
                         : nullptr;
      IDXGIFactory1* factory = nullptr;
      if (create && SUCCEEDED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) {
        IDXGIAdapter1* adapter1 = nullptr;
        for (UINT i = 0; factory->EnumAdapters1(i, &adapter1) != DXGI_ERROR_NOT_FOUND; i++) {
          DXGI_ADAPTER_DESC1 desc;
          adapter1->GetDesc1(&desc);
          if (!(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) &&
              SUCCEEDED(adapter1->QueryInterface(__uuidof(IDXGIAdapter3),
                                                 reinterpret_cast<void**>(&adapter)))) {
            adapter1->Release();
            break;
          }
          adapter1->Release();
        }
        factory->Release();
      }
    }
    DXGI_QUERY_VIDEO_MEMORY_INFO info{};
    if (adapter &&
        SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info))) {
      s.vram_process = info.CurrentUsage;
      s.vram_budget = info.Budget;
    }
  }
};

#else

std::string CpuName() {
  std::ifstream file("/proc/cpuinfo");
  std::string line;
  while (std::getline(file, line)) {
    if (line.rfind("model name", 0) == 0) {
      const size_t colon = line.find(':');
      return colon == std::string::npos ? std::string() : line.substr(colon + 2);
    }
  }
  return {};
}

struct CpuSampler {
  uint64_t idle = 0, total = 0, process = 0;
  void Sample(Stats& s) {
    std::ifstream stat("/proc/stat");
    std::string cpu;
    uint64_t user = 0, nice = 0, system = 0, now_idle = 0, iowait = 0, irq = 0, softirq = 0,
             steal = 0;
    stat >> cpu >> user >> nice >> system >> now_idle >> iowait >> irq >> softirq >> steal;
    const uint64_t idle_all = now_idle + iowait;
    const uint64_t now_total = user + nice + system + idle_all + irq + softirq + steal;
    // Ours: utime and stime, fields 14 and 15 of /proc/self/stat, in the
    // same clock ticks.
    std::ifstream self("/proc/self/stat");
    std::string text((std::istreambuf_iterator<char>(self)), {});
    uint64_t now_process = 0;
    if (const size_t paren = text.rfind(')'); paren != std::string::npos) {
      std::istringstream fields(text.substr(paren + 2));
      std::string field;
      uint64_t utime = 0, stime = 0;
      for (int i = 3; i <= 15 && fields >> field; i++) {
        if (i == 14) utime = std::strtoull(field.c_str(), nullptr, 10);
        if (i == 15) stime = std::strtoull(field.c_str(), nullptr, 10);
      }
      now_process = utime + stime;
    }
    if (total && now_total > total) {
      const double span = double(now_total - total);
      s.cpu_system = float(100.0 * (1.0 - double(idle_all - idle) / span));
      s.cpu_process = float(100.0 * double(now_process - process) / span);
    }
    idle = idle_all;
    total = now_total;
    process = now_process;
  }
};

void SampleMemory(Stats& s) {
  std::ifstream meminfo("/proc/meminfo");
  std::string key;
  uint64_t value = 0, total = 0, available = 0;
  std::string unit;
  while (meminfo >> key >> value >> unit) {
    if (key == "MemTotal:") total = value * 1024;
    if (key == "MemAvailable:") available = value * 1024;
  }
  s.ram_total = total;
  s.ram_used = total > available ? total - available : 0;
  std::ifstream status("/proc/self/status");
  std::string line;
  while (std::getline(status, line)) {
    if (line.rfind("VmRSS:", 0) == 0) {
      s.ram_process = std::strtoull(line.c_str() + 6, nullptr, 10) * 1024;
    }
  }
}

struct DxgiSampler {
  void Sample(Stats&) {}
};

#endif

void Sampler() {
  Stats s;
  s.cpu_name = CpuName();
  s.cpu_threads = std::thread::hardware_concurrency();
  const Nvml nvml = LoadNvml();
  CpuSampler cpu;
  DxgiSampler dxgi;
  for (;;) {
    cpu.Sample(s);
    SampleMemory(s);
    SampleNvml(nvml, s);
    dxgi.Sample(s);
    s.valid = s.cpu_system >= 0;
    {
      std::lock_guard lock(g_mutex);
      g_stats = s;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
  }
}

}  // namespace

Stats Get() {
  std::call_once(g_started, [] { std::thread(Sampler).detach(); });
  std::lock_guard lock(g_mutex);
  return g_stats;
}

}  // namespace renderer::system_stats
