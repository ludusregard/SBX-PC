// One XMA sound decoded with FFmpeg's xma2 decoder into 16-bit big-endian
// interleaved samples, read by position; a loop is a jump of the position.
// Takes host pointers; src/hooks/xma.cpp translates guest addresses.
// SBX's banks have no frame counts, so samples go into a growing buffer and
// start/loop bit offsets are resolved once the data up to them is fed.
// Decoding stays only a little ahead of reading, as the 360's small output
// ring did, and a packet whose first 16 bytes are zero is waited for.

#pragma once

#include <cstdint>
#include <memory>
#include <vector>

namespace audio::xma {

class Stream {
 public:
  Stream();
  ~Stream();
  Stream(const Stream&) = delete;
  Stream& operator=(const Stream&) = delete;

  // `data` is the game's XMA data (stream 0).
  bool Begin(const uint8_t* data, uint32_t size, uint32_t channels, uint32_t sample_rate);
  void End();
  bool active() const { return data_ != nullptr; }

  // Playback starts at the frame at `bit`, after `skip_subframes` 128-sample subframes.
  void SetStart(uint32_t bit, uint32_t skip_subframes);
  // Loops from the frame at `start_bit` to the frame at `end_bit` (through
  // `end_subframe`), `count` times; 255 is forever.
  void SetLoop(uint32_t start_bit, uint32_t end_bit, uint32_t skip_subframes,
               uint32_t end_subframe, uint32_t count);

  // Decodes until `ahead` samples past the position are ready, the data
  // ends, or the next packet isn't loaded yet.
  void DecodeAhead(uint32_t ahead);

  // Samples readable in one go from the position, and in all (past a loop
  // jump too), at most `cap`.
  uint32_t Contiguous(uint32_t cap) const;
  uint32_t Ready(uint32_t cap) const;
  // Takes up to Contiguous samples; at the loop end, the position jumps back.
  uint32_t Consume(uint32_t count);
  const uint8_t* SamplesAt(uint32_t position) const {
    return pcm_.data() + size_t(position) * channels_ * 2;
  }
  uint32_t position() const { return position_; }
  bool playing() const;

  uint32_t channels() const { return channels_; }
  uint32_t loop_start() const { return loop_start_; }
  uint32_t loop_end() const { return loop_end_; }
  uint32_t decoded() const { return decoded_; }
  uint32_t total() const { return total_; }
  // Packets fed to the decoder, and waits for unloaded packets.
  uint32_t fed_packets() const;
  uint32_t waits() const { return waits_; }

 private:
  // Timeline samples (frames x 512) to decoded samples: the decoder drops the first 64.
  static uint32_t ToDecoded(uint32_t timeline);
  void Drain();
  uint32_t Limit() const;
  uint32_t LoopEnd() const;
  void ResolvePoints();

  struct Decoder;
  std::unique_ptr<Decoder> decoder_;
  const uint8_t* data_ = nullptr;
  uint32_t size_ = 0;
  uint32_t channels_ = 0;
  std::vector<uint8_t> pcm_;
  uint32_t fed_ = 0;  // bytes of data given to the decoder
  bool flushed_ = false;
  uint32_t decoded_ = 0;  // samples a channel in pcm_
  uint32_t total_ = UINT32_MAX;  // samples a channel once all is decoded
  uint32_t position_ = 0;
  uint32_t waits_ = 0;
  // Bit offsets as given, until resolved.
  bool start_pending_ = false;
  uint32_t start_bit_ = 0, start_skip_ = 0;
  bool loop_pending_ = false;
  uint32_t loop_start_bit_ = 0, loop_end_bit_ = 0, loop_skip_ = 0, loop_end_subframe_ = 0,
           loop_count_ = 0;
  uint32_t loop_start_ = 0;
  uint32_t loop_end_ = 0;
  uint32_t loops_left_ = 0;
};

}  // namespace audio::xma
