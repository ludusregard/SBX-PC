// The content arena (see content_arena.h).

#include "system/content_arena.h"

#include "base/log.h"
#include "guest/memory.h"

#include <algorithm>
#include <cstring>
#include <mutex>

namespace sbx::content_arena {

namespace {

std::mutex g_mutex;
std::vector<Block> g_blocks;
bool g_mapped = false;
// The late allocations' next address and end (AllocateLate), set by Map.
uint32_t g_late_next = 0, g_late_end = 0;

}  // namespace

void SetBlocks(std::vector<Block> blocks) {
  std::lock_guard lock(g_mutex);
  g_blocks = std::move(blocks);
}

bool Map(guest::Memory& memory) {
  std::lock_guard lock(g_mutex);
  guest::PageHeap* heap = memory.LookupHeap(kBase);
  if (heap == nullptr || !heap->AllocFixed(kBase, kSize, heap->page_size(), guest::kPageReserved,
                                           guest::kProtectNoAccess)) {
    SBX_LOG_ERROR("memory: couldn't reserve the content arena at 0x{:08X}", kBase);
    return false;
  }
  const uint32_t page = heap->page_size();
  size_t bytes = 0;
  for (const Block& b : g_blocks) {
    if (b.bytes.empty()) {
      continue;
    }
    if (b.address < kBase || b.address + b.bytes.size() > uint64_t(kBase) + kSize) {
      SBX_LOG_ERROR("memory: a content block at 0x{:08X} ({} bytes) is outside the arena", b.address,
                    b.bytes.size());
      return false;
    }
    const uint32_t first = b.address / page * page;
    const uint32_t end = uint32_t((uint64_t(b.address) + b.bytes.size() + page - 1) / page * page);
    if (!heap->AllocFixed(first, end - first, page, guest::kPageCommitted,
                          guest::kProtectRead | guest::kProtectWrite)) {
      SBX_LOG_ERROR("memory: couldn't commit the content arena's pages at 0x{:08X}", first);
      return false;
    }
    std::memcpy(memory.Translate(b.address), b.bytes.data(), b.bytes.size());
    bytes += b.bytes.size();
  }
  if (!g_blocks.empty()) {
    SBX_LOG_INFO("memory: content arena at 0x{:08X}: {} blocks, {} bytes", kBase, g_blocks.size(), bytes);
  }
  // The gap the late allocations use: after the blocks that start below the
  // middle (the tables'), up to the first block above it (the car registry's).
  const uint32_t middle = kBase + kSize / 2;
  uint32_t low = kBase, high = uint32_t(uint64_t(kBase) + kSize);
  for (const Block& b : g_blocks) {
    if (b.bytes.empty()) {
      continue;
    }
    if (b.address < middle) {
      low = std::max(low, uint32_t(b.address + b.bytes.size()));
    } else {
      high = std::min(high, b.address);
    }
  }
  g_late_next = (low + page - 1) / page * page;
  g_late_end = high / page * page;
  g_mapped = true;
  return true;
}

uint32_t AllocateLate(uint32_t size) {
  std::lock_guard lock(g_mutex);
  guest::Memory* memory = guest::SbxMemory();
  if (!g_mapped || memory == nullptr || size == 0) {
    return 0;
  }
  guest::PageHeap* heap = memory->LookupHeap(kBase);
  if (heap == nullptr) {
    return 0;
  }
  const uint32_t page = heap->page_size();
  const uint32_t pages = (size + page - 1) / page * page;
  if (g_late_next >= g_late_end || pages > g_late_end - g_late_next) {
    SBX_LOG_WARN("memory: the content arena has no room for {} more bytes", size);
    return 0;
  }
  const uint32_t address = g_late_next;
  if (!heap->AllocFixed(address, pages, page, guest::kPageCommitted, guest::kProtectRead | guest::kProtectWrite)) {
    SBX_LOG_ERROR("memory: couldn't commit the content arena's pages at 0x{:08X}", address);
    return 0;
  }
  std::memset(memory->Translate(address), 0, pages);
  g_late_next += pages;
  return address;
}

}  // namespace sbx::content_arena
