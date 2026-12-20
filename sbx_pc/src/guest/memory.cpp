// SBX's guest memory (memory.h).

#include "guest/memory.h"

#include "base/log.h"

#include <algorithm>
#include <atomic>
#include <climits>
#include <cstring>
#include <memory>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace guest {

namespace {

constexpr uint32_t kHostPage = 0x1000;

// The views: guest range (inclusive) and where each starts in the mapping.
struct View {
  uint64_t first;
  uint64_t last;
  uint64_t offset;
  bool physical;  // backed from the start
};
constexpr View kViews[9] = {
    {0x00000000, 0x3FFFFFFF, 0x000000000ull, false},  // virtual, 4 KB pages
    {0x40000000, 0x7EFFFFFF, 0x040000000ull, false},  // virtual, 64 KB pages
    {0x7F000000, 0x7FFFFFFF, 0x100000000ull, true},   // GPU write-back
    {0x80000000, 0x8FFFFFFF, 0x080000000ull, false},  // the image, 64 KB pages
    {0x90000000, 0x9FFFFFFF, 0x080000000ull, false},  // the image, 4 KB pages
    {0xA0000000, 0xBFFFFFFF, 0x100000000ull, true},   // physical, 64 KB pages
    {0xC0000000, 0xDFFFFFFF, 0x100000000ull, true},   // physical, 16 MB pages
    {0xE0000000, 0xFFFFFFFF, 0x100001000ull, true},   // physical from 4 KB in, 4 KB pages
    {0x100000000ull, 0x11FFFFFFFull, 0x100000000ull, true},  // physical memory itself
};

// Up to a multiple of `step`; 0 counts as one step (a request for nothing gets
// a page).
uint32_t RoundUp(uint32_t value, uint32_t step) {
  return value == 0 ? step : (value + step - 1) / step * step;
}

// Up to a power of two (0 stays 0).
uint32_t Align(uint32_t value, uint32_t alignment) {
  return (value + alignment - 1) & ~(alignment - 1);
}

uint32_t Log2(uint32_t value) {
  uint32_t shift = 0;
  while ((1u << shift) < value) {
    ++shift;
  }
  return shift;
}

// The host's step for placing views.
uint32_t MappingGranularity() {
#ifdef _WIN32
  SYSTEM_INFO info;
  GetSystemInfo(&info);
  return uint32_t(info.dwAllocationGranularity);
#else
  return uint32_t(sysconf(_SC_PAGESIZE));
#endif
}

uint32_t HostPageSize() {
#ifdef _WIN32
  SYSTEM_INFO info;
  GetSystemInfo(&info);
  return uint32_t(info.dwPageSize);
#else
  return uint32_t(sysconf(_SC_PAGESIZE));
#endif
}

std::atomic<bool> g_host_protection{true};

// The thread stacks' range (game/memory_page_ops.h): its guard pages keep
// their no access with the host protections off.
constexpr uint32_t kStackRangeBegin = 0x70000000;
constexpr uint32_t kStackRangeEnd = 0x7F000000;

#ifdef _WIN32
DWORD HostAccess(uint32_t protect) {
  if ((protect & kProtectWrite) != 0) {
    return PAGE_READWRITE;
  }
  return (protect & kProtectRead) != 0 ? PAGE_READONLY : PAGE_NOACCESS;
}
#else
int HostAccess(uint32_t protect) {
  if ((protect & kProtectWrite) != 0) {
    return PROT_READ | PROT_WRITE;
  }
  return (protect & kProtectRead) != 0 ? PROT_READ : PROT_NONE;
}
#endif

}  // namespace

// --- PageHeap ---

void PageHeap::Initialize(Memory* memory, uint8_t* host, HeapKind kind, uint32_t base,
                          uint32_t size, uint32_t page_size, PageHeap* parent,
                          uint32_t host_offset) {
  memory_ = memory;
  host_ = host;
  kind_ = kind;
  base_ = base;
  size_ = size;
  page_size_ = page_size;
  page_shift_ = Log2(page_size);
  host_offset_ = host_offset;
  parent_ = parent;
  pages_.assign(size / page_size, Page{});
  unreserved_pages_ = uint32_t(pages_.size());
}

// The access the host gives a guest range: the guest's, or with the host
// protections off read and write (outside the stack range).
static uint32_t HostProtect(uint32_t address, uint32_t protect) {
  if (g_host_protection.load(std::memory_order_relaxed) ||
      (address >= kStackRangeBegin && address < kStackRangeEnd)) {
    return protect;
  }
  return kProtectRead | kProtectWrite;
}

uint8_t* PageHeap::HostPage(uint32_t page) const {
  return host_ + base_ + host_offset_ + (uint64_t(page) << page_shift_);
}

bool PageHeap::CommitHost(uint32_t first_page, uint32_t page_count, uint32_t protect) {
  protect = HostProtect(base_ + (first_page << page_shift_), protect);
  uint8_t* start = HostPage(first_page);
  const size_t bytes = size_t(page_count) << page_shift_;
#ifdef _WIN32
  if (VirtualAlloc(start, bytes, MEM_COMMIT, HostAccess(protect)) == nullptr) {
    return false;
  }
  // Released pages keep their host access, and a commit over committed pages
  // isn't counted on to change it: the asked-for access, as mprotect gives.
  DWORD old = 0;
  return VirtualProtect(start, bytes, HostAccess(protect), &old) != 0;
#else
  if (mprotect(start, bytes, HostAccess(protect)) != 0) {
    return false;
  }
  // The image's two views are one set of pages: committed in one, the other
  // view sees them too (as a section's commit is seen through all its views).
  if (kind_ == HeapKind::kImage) {
    const uint32_t alias = base_ == 0x80000000u ? 0x10000000u : uint32_t(-0x10000000);
    mprotect(start + int64_t(int32_t(alias)), bytes, PROT_READ | PROT_WRITE);
  }
  return true;
#endif
}

bool PageHeap::ProtectHost(uint32_t first_page, uint32_t page_count, uint32_t protect) {
  protect = HostProtect(base_ + (first_page << page_shift_), protect);
  uint8_t* start = HostPage(first_page);
  const size_t bytes = size_t(page_count) << page_shift_;
#ifdef _WIN32
  DWORD old = 0;
  return VirtualProtect(start, bytes, HostAccess(protect), &old) != 0;
#else
  return mprotect(start, bytes, HostAccess(protect)) == 0;
#endif
}

bool PageHeap::Alloc(uint32_t size, uint32_t alignment, uint32_t type, uint32_t protect,
                     bool top_down, uint32_t* out_address) {
  *out_address = 0;
  size = RoundUp(size, page_size_);
  alignment = RoundUp(alignment, page_size_);
  if (parent_ != nullptr) {
    // Physical views always go top-down: their table's parent fills from the
    // bottom for nothing, and the views never meet.
    std::lock_guard hold(lock_);
    uint32_t physical = 0;
    if (!parent_->AllocRange(GetPhysicalAddress(base_), GetPhysicalAddress(base_ + (size_ - 1)),
                             size, alignment, type, protect, true, &physical)) {
      SBX_LOG_ERROR("memory: no physical memory for 0x{:X} bytes in the 0x{:08X} view", size,
                    base_);
      return false;
    }
    const uint32_t address = base_ + physical - GetPhysicalAddress(base_);
    if (!AllocFixedHere(address, size, alignment, type, protect)) {
      return false;
    }
    *out_address = address;
    return true;
  }
  // The top of each virtual table is kept for thread stacks (0x3xxxxxxx for
  // the system's, 0x7xxxxxxx for the title's).
  uint32_t kept = 0;
  if (kind_ == HeapKind::kVirtual) {
    kept = page_size_ == 0x10000 ? 0x0F000000u : 0x10000000u;
  }
  return AllocRangeHere(base_, base_ + (size_ - 1) - kept, size, alignment, type, protect,
                        top_down, out_address);
}

bool PageHeap::AllocSystem(uint32_t size, uint32_t alignment, uint32_t type, uint32_t protect,
                           bool top_down, uint32_t* out_address) {
  if (parent_ != nullptr) {
    return Alloc(size, alignment, type, protect, top_down, out_address);
  }
  *out_address = 0;
  size = RoundUp(size, page_size_);
  alignment = RoundUp(alignment, page_size_);
  uint32_t low = base_;
  if (kind_ == HeapKind::kVirtual) {
    low = base_ + size_ - 0x10000000u;
  }
  return AllocRangeHere(low, base_ + (size_ - 1), size, alignment, type, protect, top_down,
                        out_address);
}

bool PageHeap::AllocFixed(uint32_t address, uint32_t size, uint32_t alignment, uint32_t type,
                          uint32_t protect) {
  if (parent_ == nullptr) {
    return AllocFixedHere(address, size, alignment, type, protect);
  }
  size = RoundUp(size, page_size_);
  alignment = RoundUp(alignment, page_size_);
  std::lock_guard hold(lock_);
  const uint32_t physical = GetPhysicalAddress(address);
  if (!parent_->AllocFixed(physical, size, alignment, type, protect)) {
    return false;
  }
  return AllocFixedHere(base_ + physical - GetPhysicalAddress(base_), size, page_size_, type,
                        protect);
}

bool PageHeap::AllocFixedHere(uint32_t address, uint32_t size, uint32_t alignment, uint32_t type,
                              uint32_t protect) {
  alignment = RoundUp(alignment, page_size_);
  if (address % alignment != 0) {
    if (address % page_size_ != 0) {
      SBX_LOG_ERROR("memory: 0x{:08X} isn't on a page of the 0x{:08X} table", address, base_);
      return false;
    }
    // A fixed address can only promise its page.
    alignment = page_size_;
  }
  size = Align(size, alignment);
  const uint32_t count = RoundUp(size, page_size_) >> page_shift_;
  const uint32_t first = (address - base_) >> page_shift_;
  const uint32_t last = first + count - 1;
  if (first >= pages_.size() || last >= pages_.size()) {
    SBX_LOG_ERROR("memory: 0x{:X} bytes at 0x{:08X} are outside the 0x{:08X} table", size,
                  address, base_);
    return false;
  }
  std::lock_guard hold(lock_);
  for (uint32_t page = first; page <= last; ++page) {
    const uint32_t state = pages_[page].state;
    if (type == kPageReserved && state != 0) {
      return false;  // reserving pages already reserved
    }
    if (type == kPageCommitted && (state & kPageReserved) == 0) {
      type |= kPageReserved;  // a commit reserves what it needs
      break;
    }
  }
  if (type != kPageReserved && !CommitHost(first, count, protect)) {
    SBX_LOG_ERROR("memory: the host refused 0x{:X} bytes at 0x{:08X}", size, address);
    return false;
  }
  for (uint32_t page = first; page <= last; ++page) {
    Page& entry = pages_[page];
    if ((type & kPageReserved) != 0) {
      if (entry.state == 0) {
        --unreserved_pages_;
      }
      entry.region_start = first;
      entry.region_pages = count;
    }
    entry.allocation_protect = uint8_t(protect);
    entry.protect = uint8_t(protect);
    entry.state = uint8_t(kPageReserved | type);
  }
  return true;
}

bool PageHeap::AllocRange(uint32_t low, uint32_t high, uint32_t size, uint32_t alignment,
                          uint32_t type, uint32_t protect, bool top_down, uint32_t* out_address) {
  if (parent_ == nullptr) {
    return AllocRangeHere(low, high, size, alignment, type, protect, top_down, out_address);
  }
  *out_address = 0;
  size = RoundUp(size, page_size_);
  alignment = RoundUp(alignment, page_size_);
  std::lock_guard hold(lock_);
  low = std::max(base_, low);
  high = std::min(base_ + (size_ - 1), high);
  uint32_t physical = 0;
  if (!parent_->AllocRange(GetPhysicalAddress(low), GetPhysicalAddress(high), size, alignment,
                           type, protect, top_down, &physical)) {
    return false;
  }
  const uint32_t address = base_ + physical - GetPhysicalAddress(base_);
  if (!AllocFixedHere(address, size, page_size_, type, protect)) {
    return false;
  }
  *out_address = address;
  return true;
}

bool PageHeap::AllocRangeHere(uint32_t low, uint32_t high, uint32_t size, uint32_t alignment,
                              uint32_t type, uint32_t protect, bool top_down,
                              uint32_t* out_address) {
  *out_address = 0;
  alignment = RoundUp(alignment, page_size_);
  const uint32_t count = RoundUp(size, page_size_) >> page_shift_;
  low = std::max(base_, Align(low, alignment));
  high = std::min(base_ + (size_ - 1), Align(high, alignment));
  if (high < low) {
    return false;
  }
  const uint32_t last_index = uint32_t(pages_.size()) - 1;
  const uint32_t low_page = std::min(last_index, (low - base_) >> page_shift_);
  const uint32_t high_page = std::min(last_index, (high - base_) >> page_shift_);
  if (high_page < low_page) {
    return false;
  }
  if (count == 0 || count > high_page - low_page + 1) {
    return false;
  }

  std::lock_guard hold(lock_);
  // Each candidate starts on the alignment; the first run of free pages long
  // enough wins. A taken page moves the search past it.
  const uint32_t stride = alignment >> page_shift_;
  const uint32_t highest_start = high_page + 1 - count;
  uint32_t found = UINT_MAX;
  if (top_down) {
    int64_t start = highest_start - highest_start % stride;
    while (start >= int64_t(low_page)) {
      if (pages_[size_t(start)].state != 0) {
        start -= stride;
        continue;
      }
      bool taken = false;
      for (uint32_t page = uint32_t(start); page < uint32_t(start) + count; ++page) {
        if (pages_[page].state != 0) {
          taken = true;
          if (count > page) {
            start = -1;  // no room below
          } else {
            start = page - count;
            start -= start % stride;
          }
          break;
        }
      }
      if (!taken) {
        found = uint32_t(start);
        break;
      }
    }
  } else {
    uint32_t start = low_page;
    while (start <= highest_start) {
      if (pages_[start].state != 0) {
        start += stride;
        continue;
      }
      bool taken = false;
      for (uint32_t page = start; page < start + count; ++page) {
        if (pages_[page].state != 0) {
          taken = true;
          start = RoundUp(page + 1, stride);
          break;
        }
      }
      if (!taken) {
        found = start;
        break;
      }
    }
  }
  if (found == UINT_MAX) {
    SBX_LOG_ERROR("memory: no room for 0x{:X} bytes in the 0x{:08X} table", size, base_);
    return false;
  }
  if (type != kPageReserved && !CommitHost(found, count, protect)) {
    SBX_LOG_ERROR("memory: the host refused 0x{:X} bytes at 0x{:08X}", size,
                  base_ + (found << page_shift_));
    return false;
  }
  for (uint32_t page = found; page < found + count; ++page) {
    Page& entry = pages_[page];
    if (entry.state == 0) {
      --unreserved_pages_;
    }
    entry.region_start = found;
    entry.region_pages = count;
    entry.allocation_protect = uint8_t(protect);
    entry.protect = uint8_t(protect);
    entry.state = uint8_t(kPageReserved | type);
  }
  *out_address = base_ + (found << page_shift_);
  return true;
}

bool PageHeap::Decommit(uint32_t address, uint32_t size) {
  if (parent_ != nullptr) {
    std::lock_guard hold(lock_);
    if (!parent_->Decommit(GetPhysicalAddress(address), size)) {
      return false;
    }
  }
  return DecommitHere(address, size);
}

bool PageHeap::DecommitHere(uint32_t address, uint32_t size) {
  const uint32_t count = RoundUp(size, page_size_) >> page_shift_;
  const uint32_t last_index = uint32_t(pages_.size()) - 1;
  const uint32_t start = (address - base_) >> page_shift_;
  const uint32_t first = std::min(last_index, start);
  const uint32_t last = std::min(last_index, start + count - 1);
  std::lock_guard hold(lock_);
  // The pages keep their host access: a mapped page can't be given back.
  for (uint32_t page = first; page <= last; ++page) {
    pages_[page].state &= uint8_t(~kPageCommitted);
  }
  RestoreViewAccess(first, last - first + 1);
  return true;
}

bool PageHeap::Release(uint32_t address, uint32_t* out_size) {
  if (parent_ != nullptr) {
    std::lock_guard hold(lock_);
    if (!parent_->Release(GetPhysicalAddress(address), out_size)) {
      return false;
    }
  }
  return ReleaseHere(address, out_size);
}

bool PageHeap::ReleaseHere(uint32_t address, uint32_t* out_size) {
  std::lock_guard hold(lock_);
  const uint32_t first = (address - base_) >> page_shift_;
  if (first >= pages_.size()) {
    return false;
  }
  const Page entry = pages_[first];
  if (entry.state == 0 || entry.region_start != first) {
    return false;  // free, or not a region's start
  }
  if (base_ == 0 && first == 0) {
    return false;  // page 0 stays
  }
  if (out_size != nullptr) {
    *out_size = entry.region_pages << page_shift_;
  }
  // The pages keep their host access (released memory may still be read by
  // the GPU, as on ReXGlue's memory).
  const uint32_t last = first + entry.region_pages - 1;
  for (uint32_t page = first; page <= last && page < pages_.size(); ++page) {
    pages_[page] = Page{};
    ++unreserved_pages_;
  }
  RestoreViewAccess(first, std::min<uint32_t>(last, uint32_t(pages_.size()) - 1) - first + 1);
  return true;
}

// Physical pages given back read and write again, in physical memory itself
// and in a view. On the console every view sees all of physical memory; a protection is the region's, not
// the pages'. Kept, a no-access region's protection (VdPersistDisplay's block,
// 16 MB pages) would make the pages unreadable through this view for the next
// owner that made them through another view and reads them here (a texture
// locked read-only reads through the 0xC0000000 view).
void PageHeap::RestoreViewAccess(uint32_t first_page, uint32_t page_count) {
  if (kind_ != HeapKind::kPhysical || page_count == 0) {
    return;
  }
  ProtectHost(first_page, page_count, kProtectRead | kProtectWrite);
}

bool PageHeap::Protect(uint32_t address, uint32_t size, uint32_t protect, uint32_t* old_protect) {
  if (parent_ != nullptr) {
    std::lock_guard hold(lock_);
    if (!parent_->Protect(GetPhysicalAddress(address), size, protect, old_protect)) {
      return false;
    }
    return ProtectHere(address, size, protect, nullptr);
  }
  return ProtectHere(address, size, protect, old_protect);
}

bool PageHeap::ProtectHere(uint32_t address, uint32_t size, uint32_t protect,
                           uint32_t* old_protect) {
  if (size == 0) {
    return false;
  }
  const uint32_t first = (address - base_) >> page_shift_;
  if (first >= pages_.size()) {
    return false;
  }
  const uint32_t last = uint32_t((uint64_t(address) + size - 1 - base_) >> page_shift_);
  if (last >= pages_.size()) {
    return false;
  }
  std::lock_guard hold(lock_);
  const uint32_t region = pages_[first].region_start;
  for (uint32_t page = first; page <= last; ++page) {
    if (pages_[page].region_start != region || (pages_[page].state & kPageCommitted) == 0) {
      return false;  // across regions, or not committed
    }
  }
  if (old_protect != nullptr) {
    // What the host held: read and write only.
    *old_protect = pages_[first].protect & (kProtectRead | kProtectWrite);
  }
  if (!ProtectHost(first, last - first + 1, protect)) {
    SBX_LOG_ERROR("memory: the host refused a protection change at 0x{:08X}", address);
    return false;
  }
  for (uint32_t page = first; page <= last; ++page) {
    pages_[page].protect = uint8_t(protect);
  }
  return true;
}

bool PageHeap::QueryRegionInfo(uint32_t address, RegionInfo* out) {
  const uint32_t first = (address - base_) >> page_shift_;
  if (first > pages_.size()) {
    return false;
  }
  std::lock_guard hold(lock_);
  *out = RegionInfo{};
  out->base_address = address;
  if (first == pages_.size()) {
    return true;
  }
  const Page start = pages_[first];
  if (start.state != 0) {
    out->allocation_base = base_ + (start.region_start << page_shift_);
    out->allocation_protect = start.allocation_protect;
    out->allocation_size = start.region_pages << page_shift_;
    out->state = start.state;
    out->protect = start.protect;
    // The run from here with the same region, state and protection.
    for (uint32_t page = first; page < start.region_start + start.region_pages; ++page) {
      const Page& entry = pages_[page];
      if (entry.region_start != start.region_start || entry.state != start.state ||
          entry.protect != start.protect) {
        break;
      }
      out->region_size += page_size_;
    }
  } else {
    for (uint32_t page = first; page < pages_.size() && pages_[page].state == 0; ++page) {
      out->region_size += page_size_;
    }
  }
  return true;
}

bool PageHeap::PeekRegionInfo(uint32_t address, RegionInfo* out) const {
  const uint32_t page = (address - base_) >> page_shift_;
  if (page >= pages_.size()) {
    return false;
  }
  const Page& entry = pages_[page];
  *out = RegionInfo{};
  out->base_address = address;
  out->state = entry.state;
  out->protect = entry.protect;
  if (entry.state != 0) {
    out->allocation_base = base_ + (entry.region_start << page_shift_);
    out->allocation_protect = entry.allocation_protect;
    out->allocation_size = entry.region_pages << page_shift_;
  }
  return true;
}

bool PageHeap::QuerySize(uint32_t address, uint32_t* out_size) {
  const uint32_t page = (address - base_) >> page_shift_;
  if (page >= pages_.size()) {
    *out_size = 0;
    return page == pages_.size();
  }
  std::lock_guard hold(lock_);
  *out_size = pages_[page].region_pages << page_shift_;
  return true;
}

bool PageHeap::QueryProtect(uint32_t address, uint32_t* out_protect) {
  const uint32_t page = (address - base_) >> page_shift_;
  if (page >= pages_.size()) {
    *out_protect = 0;
    return page == pages_.size();
  }
  std::lock_guard hold(lock_);
  *out_protect = pages_[page].protect;
  return true;
}

uint32_t PageHeap::GetPhysicalAddress(uint32_t address) const {
  uint32_t physical = address - base_;
  if (base_ >= 0xE0000000u) {
    physical += 0x1000;  // the 4 KB view starts 4 KB into physical memory
  }
  return physical;
}

void PageHeap::Reset() {
  std::lock_guard hold(lock_);
  std::fill(pages_.begin(), pages_.end(), Page{});
  unreserved_pages_ = uint32_t(pages_.size());
}

// --- Memory ---

Memory::~Memory() {
  UnmapViews();
#ifdef _WIN32
  if (mapping_ != nullptr) {
    CloseHandle(mapping_);
  }
#else
  if (mapping_ >= 0) {
    close(mapping_);
  }
#endif
}

bool Memory::MapViews(uint8_t* at) {
  const uint64_t granularity_mask = ~uint64_t(MappingGranularity() - 1);
  for (size_t n = 0; n < std::size(kViews); ++n) {
    const View& view = kViews[n];
    const uint64_t bytes = view.last - view.first + 1;
    const uint64_t offset = view.offset & granularity_mask;
#ifdef _WIN32
    void* mapped = MapViewOfFileEx(mapping_, FILE_MAP_ALL_ACCESS, DWORD(offset >> 32),
                                   DWORD(offset), SIZE_T(bytes), at + view.first);
    if (mapped != at + view.first) {
      if (mapped != nullptr) {
        UnmapViewOfFile(mapped);
      }
      UnmapViews();
      return false;
    }
#else
    // Inside SBX's own reservation: replacing it is the point.
    void* mapped = mmap(at + view.first, size_t(bytes), view.physical ? PROT_READ | PROT_WRITE : PROT_NONE,
                        MAP_SHARED | MAP_FIXED, mapping_, off_t(offset));
    if (mapped == MAP_FAILED) {
      UnmapViews();
      return false;
    }
#endif
    views_[n] = at + view.first;
  }
  return true;
}

void Memory::UnmapViews() {
  for (size_t n = 0; n < std::size(kViews); ++n) {
    if (views_[n] == nullptr) {
      continue;
    }
#ifdef _WIN32
    UnmapViewOfFile(views_[n]);
#else
    munmap(views_[n], size_t(kViews[n].last - kViews[n].first + 1));
#endif
    views_[n] = nullptr;
  }
}

bool Memory::Initialize() {
  if (HostPageSize() != kHostPage) {
    SBX_LOG_ERROR("memory: the host's pages are {} bytes; SBX's memory needs 4 KB pages",
                  HostPageSize());
    return false;
  }
  const uint32_t granularity = MappingGranularity();
  host_offset_e0_ = granularity > kHostPage ? 0x1000u : 0u;
  // The generated code adds 4 KB from 0xE0000000 on Windows only
  // (GUEST_PHYS_HOST_OFFSET): the views must agree.
#ifdef _WIN32
  if (host_offset_e0_ != 0x1000u) {
    SBX_LOG_ERROR("memory: views go in {}-byte steps; the game's code expects 64 KB", granularity);
    return false;
  }
#else
  if (host_offset_e0_ != 0) {
    SBX_LOG_ERROR("memory: views go in {}-byte steps; the game's code expects 4 KB", granularity);
    return false;
  }
#endif
  mapping_size_ = 0x120000000ull + granularity;

#ifdef _WIN32
  mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE | SEC_RESERVE,
                                DWORD(mapping_size_ >> 32), DWORD(mapping_size_), nullptr);
  if (mapping_ == nullptr) {
    SBX_LOG_ERROR("memory: couldn't make the 4.5 GB mapping (error {})", GetLastError());
    return false;
  }
  for (int n = 32; n < 64 && base_ == nullptr; ++n) {
    uint8_t* at = reinterpret_cast<uint8_t*>(1ull << n);
    if (MapViews(at)) {
      base_ = at;
    }
  }
#else
  mapping_ = memfd_create("sbx_guest_memory", MFD_CLOEXEC);
  if (mapping_ < 0 || ftruncate(mapping_, off_t(mapping_size_)) != 0) {
    SBX_LOG_ERROR("memory: couldn't make the 4.5 GB mapping");
    return false;
  }
  // A no-access reservation of the whole span first, then the views inside it.
  const size_t span = size_t(kViews[8].last + 1);
  for (int n = 32; n < 47 && base_ == nullptr; ++n) {
    uint8_t* hint = reinterpret_cast<uint8_t*>(1ull << n);
    void* reserved = mmap(hint, span, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (reserved == MAP_FAILED) {
      continue;
    }
    if (reserved != hint || !MapViews(hint)) {
      munmap(reserved, span);
      continue;
    }
    base_ = hint;
  }
#endif
  if (base_ == nullptr) {
    SBX_LOG_ERROR("memory: no free 4.5 GB of host address space for the views");
    return false;
  }
  SBX_LOG_INFO("memory: SBX's guest memory at 0x{:016X} (physical memory at 0x{:016X})",
               reinterpret_cast<uintptr_t>(base_), reinterpret_cast<uintptr_t>(physical_base()));

  v00000000_.Initialize(this, base_, HeapKind::kVirtual, 0x00000000, 0x40000000, 0x1000);
  v40000000_.Initialize(this, base_, HeapKind::kVirtual, 0x40000000, 0x3F000000, 0x10000);
  v80000000_.Initialize(this, base_, HeapKind::kImage, 0x80000000, 0x10000000, 0x10000);
  v90000000_.Initialize(this, base_, HeapKind::kImage, 0x90000000, 0x10000000, 0x1000);
  physical_.Initialize(this, physical_base(), HeapKind::kPhysical, 0x00000000, kPhysicalSize,
                       0x1000);
  vA0000000_.Initialize(this, base_, HeapKind::kPhysical, 0xA0000000, 0x20000000, 0x10000,
                        &physical_);
  vC0000000_.Initialize(this, base_, HeapKind::kPhysical, 0xC0000000, 0x20000000, 0x1000000,
                        &physical_);
  vE0000000_.Initialize(this, base_, HeapKind::kPhysical, 0xE0000000, 0x1FD00000, 0x1000,
                        &physical_, host_offset_e0_);

  // Page 0's 64 KB: a null pointer's reads and writes fault.
  if (!v00000000_.AllocFixed(0x00000000, 0x10000, 0x10000, kPageReserved | kPageCommitted,
                             kProtectNoAccess)) {
    return false;
  }
  // The last 64 KB of physical memory are the system's.
  physical_.AllocFixed(0x1FFF0000, 0x10000, 0x10000, kPageReserved, kProtectNoAccess);
  // The GPU's write-back: the first 16 MB of physical memory, also seen at
  // 0x7F000000.
  vC0000000_.AllocFixed(0xC0000000, 0x01000000, 32, kPageReserved | kPageCommitted,
                        kProtectRead | kProtectWrite);
#ifdef _WIN32
  // Physical memory is backed from the start: the GPU reads any of it.
  if (VirtualAlloc(physical_base(), kPhysicalSize, MEM_COMMIT, PAGE_READWRITE) == nullptr) {
    SBX_LOG_ERROR("memory: couldn't back physical memory (error {})", GetLastError());
    return false;
  }
#endif
  // 3.25 MB the console's kernel keeps at the top of the 64 KB physical view.
  uint32_t kept = 0;
  vA0000000_.Alloc(0x340000, 0x10000, kPageReserved, kProtectNoAccess, true, &kept);
  return true;
}

uint32_t Memory::HostToGuest(const void* host) const {
  const uint64_t offset = uint64_t(static_cast<const uint8_t*>(host) - base_);
  if (offset >= 0x100000000ull) {
    return 0;
  }
  if (offset >= 0xE0000000ull + host_offset_e0_) {
    return uint32_t(offset - host_offset_e0_);
  }
  return uint32_t(offset);
}

PageHeap* Memory::LookupHeap(uint32_t address) {
  if (address < 0x40000000) {
    return &v00000000_;
  }
  if (address < 0x7F000000) {
    return &v40000000_;
  }
  if (address < 0x80000000) {
    return nullptr;
  }
  if (address < 0x90000000) {
    return &v80000000_;
  }
  if (address < 0xA0000000) {
    return &v90000000_;
  }
  if (address < 0xC0000000) {
    return &vA0000000_;
  }
  if (address < 0xE0000000) {
    return &vC0000000_;
  }
  if (address < 0xFFD00000) {
    return &vE0000000_;
  }
  return nullptr;
}

PageHeap* Memory::LookupHeapByType(bool physical, uint32_t page_size) {
  if (physical) {
    if (page_size <= 0x1000) {
      return &vE0000000_;
    }
    return page_size <= 0x10000 ? &vA0000000_ : &vC0000000_;
  }
  return page_size <= 0x1000 ? &v00000000_ : &v40000000_;
}

uint32_t Memory::GetPhysicalAddress(uint32_t address) {
  PageHeap* heap = LookupHeap(address);
  if (heap == nullptr || heap->kind() != HeapKind::kPhysical) {
    return 0xFFFFFFFFu;
  }
  return heap->GetPhysicalAddress(address);
}

uint32_t Memory::SystemHeapAlloc(uint32_t size, uint32_t alignment, bool physical) {
  PageHeap* heap = LookupHeapByType(physical, 0x1000);
  uint32_t address = 0;
  if (!heap->AllocSystem(size, alignment, kPageReserved | kPageCommitted,
                         kProtectRead | kProtectWrite, false, &address)) {
    return 0;
  }
  Zero(address, size);
  return address;
}

void Memory::SystemHeapFree(uint32_t address) {
  if (address == 0) {
    return;
  }
  if (PageHeap* heap = LookupHeap(address)) {
    heap->Release(address);
  }
}

void Memory::Zero(uint32_t address, uint32_t size) { std::memset(Translate(address), 0, size); }

void Memory::Fill(uint32_t address, uint32_t size, uint8_t value) {
  std::memset(Translate(address), value, size);
}

Memory::PhysicalPages Memory::PhysicalPageUse() {
  PhysicalPages use;
  for (PageHeap* heap : {&vE0000000_, &vA0000000_, &vC0000000_}) {
    const uint32_t unreserved = heap->unreserved_page_count();
    use.used += ((heap->total_page_count() - unreserved) * heap->page_size()) / 0x1000;
    use.reserved_bytes += heap->reserved_page_count() * heap->page_size();
  }
  return use;
}

namespace {
// Never unmapped: guest threads (and the tick count's) may still run while
// the process ends.
std::atomic<Memory*> g_memory{nullptr};
std::once_flag g_made;
}  // namespace

Memory* SbxMemory() { return g_memory.load(std::memory_order_acquire); }

void SetHostProtection(bool on) { g_host_protection.store(on, std::memory_order_relaxed); }

bool MakeSbxMemory() {
  std::call_once(g_made, [] {
    auto* memory = new Memory();
    if (memory->Initialize()) {
      g_memory.store(memory, std::memory_order_release);
    } else {
      delete memory;
    }
  });
  return SbxMemory() != nullptr;
}

}  // namespace guest
