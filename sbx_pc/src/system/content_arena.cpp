// The content arena (see content_arena.h).

#include "system/content_arena.h"

#include "base/log.h"
#include "guest/memory.h"

#include <cstring>
#include <mutex>

namespace sbx::content_arena {

namespace {

std::mutex g_mutex;
std::vector<Block> g_blocks;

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
  return true;
}

}  // namespace sbx::content_arena
