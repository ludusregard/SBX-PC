// The content arena: a guest range SBX reserves for content it adds to the
// game, outside the image and never the game's heap. For now the growable
// tables' added rows (launcher/table_dump.h, "Growable tables"): the tables
// lay their extension blocks out here while the image map is made (before
// guest memory exists), and Map puts them in guest memory before the title is
// mapped (guest/kernel/title.cpp). Blocks are read-write, in the Xbox layout
// and byte order, so the game's typed structs read them like the image's rows.
//
// The range is the top 16 MB of the 4 KB virtual pages (0x3F000000-0x3FFFFFFF):
// the system's part of that range, which the game's own allocations never use
// and the kernel's blocks fill from the bottom.

#pragma once

#include <cstdint>
#include <vector>

namespace guest {
class Memory;
}

namespace sbx::content_arena {

inline constexpr uint32_t kBase = 0x3F000000;
inline constexpr uint32_t kSize = 0x01000000;

struct Block {
  uint32_t address = 0;
  std::vector<uint8_t> bytes;
};

// The blocks to put in the arena (replacing any set before: the image may be
// made twice, the same each time).
void SetBlocks(std::vector<Block> blocks);

// Reserves the range in `memory`, commits the pages the blocks use and copies
// them in. False (logged) when the range can't be had.
bool Map(guest::Memory& memory);

// Room for content made once the game runs (the overlay's served paths):
// `size` zeroed bytes from the gap between the blocks below the arena's
// middle and the ones above it, committed read-write in SBX's memory. 0 when
// the arena isn't mapped or the gap is full (the caller falls back).
uint32_t AllocateLate(uint32_t size);

}  // namespace sbx::content_arena
