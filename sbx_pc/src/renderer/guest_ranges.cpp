// Which parts of the guest's memory can be read (Passes::FillMirrors): pages
// the game never allocated aren't. See state.h.

#include "renderer/state.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#include <algorithm>

namespace renderer {

std::vector<std::pair<uint32_t, uint32_t>> ReadablePhysicalRanges(const uint8_t* start,
                                                                  uint32_t size) {
  std::vector<std::pair<uint32_t, uint32_t>> out;
  auto add = [&](uint32_t from, uint32_t to) {
    if (from >= to) {
      return;
    }
    if (!out.empty() && out.back().second == from) {
      out.back().second = to;
    } else {
      out.push_back({from, to});
    }
  };
#ifdef _WIN32
  for (uint32_t at = 0; at < size;) {
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(start + at, &info, sizeof(info))) {
      break;
    }
    const uintptr_t region_end = uintptr_t(info.BaseAddress) + info.RegionSize;
    const uint32_t end =
        uint32_t(std::min<uint64_t>(at + (region_end - uintptr_t(start + at)), size));
    const DWORD readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                           PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    if (info.State == MEM_COMMIT && (info.Protect & readable) &&
        !(info.Protect & (PAGE_GUARD | PAGE_NOACCESS))) {
      add(at, end);
    }
    if (end <= at) {
      break;
    }
    at = end;
  }
#else
  // A read through /proc/self/mem fails on what isn't readable instead of
  // faulting.
  const int mem = open("/proc/self/mem", O_RDONLY);
  if (mem < 0) {
    return out;
  }
  constexpr uint32_t kPiece = 64 * 1024;
  std::vector<uint8_t> probe(kPiece);
  for (uint32_t at = 0; at < size; at += kPiece) {
    const uint32_t length = std::min(kPiece, size - at);
    if (pread(mem, probe.data(), length, off_t(uintptr_t(start + at))) == ssize_t(length)) {
      add(at, at + length);
    }
  }
  close(mem);
#endif
  return out;
}

}  // namespace renderer
