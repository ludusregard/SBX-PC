// UCL NRV2B decompression with 32-bit little-endian bit words, in uclpack's
// stream layout. Host memory only, so the game and the mod tools share it.
// Stream format: docs/game_data.md.

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>

namespace ucl {

enum class BlockStatus {
  kOk,                // The input was consumed exactly.
  kInputOverrun,      // The input ran out mid-block.
  kInputNotConsumed,  // The block ended before the input did.
  kOutputOverrun,     // The block would write past `out`.
};

struct BlockResult {
  BlockStatus status;
  size_t written;
  size_t read;
};

BlockResult UnpackBlock(std::span<const uint8_t> in, std::span<uint8_t> out);

// Includes the header and end marker; 0 when max_length ends before the stream does.
size_t StreamLength(const uint8_t* stream, size_t max_length);

// Copies stored blocks (default std::memcpy). The game copies through its memcpy,
// which the renderer watches.
using CopyFunction = std::function<void(uint8_t* to, const uint8_t* from, size_t size)>;

// True when the blocks add up to exactly out.size() bytes; never writes past it.
bool Unpack(std::span<const uint8_t> stream, std::span<uint8_t> out,
            const CopyFunction& copy = nullptr);

}  // namespace ucl
