// SBX's guest memory (--sbx_memory, the cut's step 5): the console's 4 GB
// address space as one host file mapping seen through nine views, and the
// page tables that decide what is reserved, committed and protected in each.
//
// The views are the ones the generated code, the renderer and the audio layer
// expect (the same guest addresses as ReXGlue's memory, so a host pointer is
// still `base + address`, plus 4 KB from 0xE0000000 where the host maps in
// 64 KB steps):
//   0x00000000-0x3FFFFFFF  virtual memory, 4 KB pages
//   0x40000000-0x7EFFFFFF  virtual memory, 64 KB pages
//   0x7F000000-0x7FFFFFFF  the first 16 MB of physical memory (GPU write-back)
//   0x80000000-0x8FFFFFFF  the image, 64 KB pages
//   0x90000000-0x9FFFFFFF  the same bytes again, 4 KB pages
//   0xA0000000-0xBFFFFFFF  physical memory, 64 KB pages
//   0xC0000000-0xDFFFFFFF  physical memory, 16 MB pages
//   0xE0000000-0xFFFFFFFF  physical memory from 4 KB in, 4 KB pages
//   base + 4 GB            the 512 MB of physical memory itself (the renderer
//                          reads GPU resources here by physical address)
//
// Each page-size range has a page table (PageHeap) with the console's
// placement: a region is found bottom-up or top-down in steps of its
// alignment, the physical views take their pages from the one physical table
// (top-down, so their regions never collide), and the top 256 MB of the
// 4 KB range is the system's (thread stacks of the system and the kernel's
// own blocks). Virtual and image pages are inaccessible until committed;
// physical pages are always backed (the GPU reads them at any time), as on
// ReXGlue's memory under Windows. A released or decommitted page keeps its
// host access, as there.

#pragma once

#include <cstdint>
#include <mutex>
#include <vector>

namespace guest {

// A page's state (bits).
enum PageState : uint32_t {
  kPageReserved = 1u << 0,
  kPageCommitted = 1u << 1,
};

// A page's protection (bits). No bits is no access.
enum PageProtect : uint32_t {
  kProtectNoAccess = 0,
  kProtectRead = 1u << 0,
  kProtectWrite = 1u << 1,
  kProtectNoCache = 1u << 2,
  kProtectWriteCombine = 1u << 3,
};

enum class HeapKind : uint8_t {
  kVirtual,   // VirtualAlloc's pages
  kImage,     // the image's views
  kPhysical,  // a view of physical memory, or physical memory itself
};

// One region's description (as NtQueryVirtualMemory gives it).
struct RegionInfo {
  uint32_t base_address = 0;        // the address asked about
  uint32_t allocation_base = 0;     // where its region starts
  uint32_t allocation_protect = 0;  // the region's protection when it was made
  uint32_t allocation_size = 0;     // the region's size
  uint32_t region_size = 0;         // bytes from the address with the same state and protection
  uint32_t state = 0;               // PageState bits, 0 when free
  uint32_t protect = 0;             // PageProtect bits now
};

class Memory;

// One view's page table.
class PageHeap {
 public:
  // `host` is where guest address 0 of this table's addresses is in host
  // memory (the mapping's base, or 4 GB on for physical memory itself);
  // `host_offset` the extra the host's mapping step adds (0x1000 for the
  // 0xE0000000 view where views go in 64 KB steps). A physical view takes
  // its pages from `parent`.
  void Initialize(Memory* memory, uint8_t* host, HeapKind kind, uint32_t base, uint32_t size,
                  uint32_t page_size, PageHeap* parent = nullptr, uint32_t host_offset = 0);

  HeapKind kind() const { return kind_; }
  uint32_t heap_base() const { return base_; }
  uint32_t heap_size() const { return size_; }
  uint32_t page_size() const { return page_size_; }
  uint32_t total_page_count() const { return uint32_t(pages_.size()); }
  uint32_t unreserved_page_count() const { return unreserved_pages_; }
  uint32_t reserved_page_count() const { return total_page_count() - unreserved_page_count(); }

  // Anywhere in the table, below the top 256 MB of a virtual table (kept for
  // stacks; 240 MB for the 64 KB table). Physical views always go top-down.
  bool Alloc(uint32_t size, uint32_t alignment, uint32_t type, uint32_t protect, bool top_down,
             uint32_t* out_address);
  // In the system's part: a virtual table's top 256 MB, anywhere for others.
  bool AllocSystem(uint32_t size, uint32_t alignment, uint32_t type, uint32_t protect,
                   bool top_down, uint32_t* out_address);
  // At `address`. A reserve needs every page free; a commit may cover pages
  // already committed (and reserves pages that weren't).
  bool AllocFixed(uint32_t address, uint32_t size, uint32_t alignment, uint32_t type,
                  uint32_t protect);
  // Between two addresses (both inclusive): the first fit from the bottom, or
  // from the top.
  bool AllocRange(uint32_t low, uint32_t high, uint32_t size, uint32_t alignment, uint32_t type,
                  uint32_t protect, bool top_down, uint32_t* out_address);
  bool Decommit(uint32_t address, uint32_t size);
  // `address` must start a region; the whole region goes.
  bool Release(uint32_t address, uint32_t* out_size = nullptr);
  // Every page must be committed and in one region.
  bool Protect(uint32_t address, uint32_t size, uint32_t protect, uint32_t* old_protect = nullptr);

  bool QueryRegionInfo(uint32_t address, RegionInfo* out);
  // The region's size (0 for a free page).
  bool QuerySize(uint32_t address, uint32_t* out_size);
  bool QueryProtect(uint32_t address, uint32_t* out_protect);
  // The page's entry without the table's lock (the crash log's look at a
  // fault); false outside the table.
  bool PeekRegionInfo(uint32_t address, RegionInfo* out) const;

  // A physical view's address in physical memory.
  uint32_t GetPhysicalAddress(uint32_t address) const;

  // Forgets every region (the image's table, before the image is mapped).
  void Reset();

 private:
  struct Page {
    uint32_t region_start = 0;  // the region's first page
    uint32_t region_pages = 0;
    uint8_t allocation_protect = 0;
    uint8_t protect = 0;
    uint8_t state = 0;
  };

  bool AllocFixedHere(uint32_t address, uint32_t size, uint32_t alignment, uint32_t type,
                      uint32_t protect);
  bool AllocRangeHere(uint32_t low, uint32_t high, uint32_t size, uint32_t alignment,
                      uint32_t type, uint32_t protect, bool top_down, uint32_t* out_address);
  bool DecommitHere(uint32_t address, uint32_t size);
  bool ReleaseHere(uint32_t address, uint32_t* out_size);
  void RestoreViewAccess(uint32_t first_page, uint32_t page_count);
  bool ProtectHere(uint32_t address, uint32_t size, uint32_t protect, uint32_t* old_protect);
  // The host's side of a commit and of a protection change.
  bool CommitHost(uint32_t first_page, uint32_t page_count, uint32_t protect);
  bool ProtectHost(uint32_t first_page, uint32_t page_count, uint32_t protect);
  uint8_t* HostPage(uint32_t page) const;

  Memory* memory_ = nullptr;
  uint8_t* host_ = nullptr;
  HeapKind kind_ = HeapKind::kVirtual;
  uint32_t base_ = 0;
  uint32_t size_ = 0;
  uint32_t page_size_ = 0;
  uint32_t page_shift_ = 0;
  uint32_t host_offset_ = 0;
  PageHeap* parent_ = nullptr;
  uint32_t unreserved_pages_ = 0;
  std::vector<Page> pages_;
  std::recursive_mutex lock_;
};

class Memory {
 public:
  Memory() = default;
  Memory(const Memory&) = delete;
  Memory& operator=(const Memory&) = delete;
  ~Memory();

  // Makes the mapping and its views, then the tables with what the console
  // reserves at start: page 0's 64 KB (no access), the last 64 KB of
  // physical memory, the GPU write-back's 16 MB at 0xC0000000 and 3.25 MB
  // at the top of the 64 KB physical view.
  bool Initialize();

  // Where guest address 0 is in host memory: the `base` every guest call
  // takes.
  uint8_t* base() const { return base_; }
  // Physical memory itself.
  uint8_t* physical_base() const { return base_ + kPhysicalOffset; }

  // A guest address in host memory (the 0xE0000000 view's extra 4 KB in).
  uint8_t* Translate(uint32_t address) const {
    return base_ + address + (address >= 0xE0000000u ? host_offset_e0_ : 0u);
  }
  // A host pointer back to its guest address (0 outside the views).
  uint32_t HostToGuest(const void* host) const;

  // The table an address is in (null between the tables and at the very top).
  PageHeap* LookupHeap(uint32_t address);
  // The table for virtual or physical pages of a size.
  PageHeap* LookupHeapByType(bool physical, uint32_t page_size);
  PageHeap* physical_heap() { return &physical_; }

  // A physical view's address in physical memory, 0xFFFFFFFF for others.
  uint32_t GetPhysicalAddress(uint32_t address);

  // The kernel's own blocks: committed, zeroed, read-write; from the top
  // 256 MB of the 4 KB virtual table, or physical 4 KB pages.
  uint32_t SystemHeapAlloc(uint32_t size, uint32_t alignment = 0x20, bool physical = false);
  void SystemHeapFree(uint32_t address);

  void Zero(uint32_t address, uint32_t size);
  void Fill(uint32_t address, uint32_t size, uint8_t value);

  // Physical page use over the 4 KB, 64 KB and 16 MB views (MmQueryStatistics).
  struct PhysicalPages {
    uint32_t used = 0;
    uint32_t reserved_bytes = 0;
  };
  PhysicalPages PhysicalPageUse();

  static constexpr uint64_t kPhysicalOffset = 0x100000000ull;
  static constexpr uint32_t kPhysicalSize = 0x20000000u;

 private:
  bool MapViews(uint8_t* at);
  void UnmapViews();

  uint8_t* base_ = nullptr;
  uint32_t host_offset_e0_ = 0;
  uint64_t mapping_size_ = 0;
#ifdef _WIN32
  void* mapping_ = nullptr;
#else
  int mapping_ = -1;
#endif
  uint8_t* views_[9] = {};

  PageHeap v00000000_;
  PageHeap v40000000_;
  PageHeap v80000000_;
  PageHeap v90000000_;
  PageHeap vA0000000_;
  PageHeap vC0000000_;
  PageHeap vE0000000_;
  PageHeap physical_;
};

// SBX's memory when --sbx_memory is on and the game's memory has been made
// (title.cpp makes it before the game starts); null otherwise.
Memory* SbxMemory();
// Makes it (once). False when the mapping can't be made.
bool MakeSbxMemory();
// Whether the guest's page protections are applied to the host pages (set
// before MakeSbxMemory). Off, every committed page reads and writes on the
// host (the tables still answer the guest's protections), except page 0 and
// the thread stacks' guard pages.
void SetHostProtection(bool on);

}  // namespace guest
