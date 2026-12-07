// XMA packet parsing: 2 KB packets, each a 32-bit big-endian header followed by
// frames; a frame starts with its 15-bit length in bits and decodes to 512
// samples a channel. SBX's audio library has no frame walk of its own.

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

namespace audio::xma {

constexpr size_t kPacketSize = 2048;
constexpr uint32_t kSamplesPerFrame = 512;
constexpr uint32_t kSamplesPerSubframe = 128;

struct PacketHeader {
  uint32_t frame_count;      // frames starting in this packet (top 6 bits)
  uint32_t first_frame_bit;  // bit offset of the first frame from the packet's start
  bool has_frame_start;      // false when no frame starts here (offset 0x7FFF)
  uint32_t packets_to_skip;  // packets of other streams after this one (low 8 bits)
};

PacketHeader ReadPacketHeader(const uint8_t* packet);

// Frames in a single-stream buffer of whole packets, found by walking them
// (SBX's banks are XMA1-style: no frame count in the headers).
uint32_t CountFrames(const uint8_t* data, size_t size);

// Unused: relies on XMA2 header frame counts, which SBX's banks lack. The bit
// offset of the frame holding `sample` in `stream`; 0 past the end.
uint32_t BitOffsetOfSample(const uint8_t* data, uint32_t size, uint32_t stream, uint32_t sample);

// The index of the frame starting at absolute `bit`, if one does. Stream 0 only.
std::optional<uint32_t> FrameAtBitOffset(const uint8_t* data, uint32_t size, uint32_t stream,
                                         uint32_t bit);

}  // namespace audio::xma
