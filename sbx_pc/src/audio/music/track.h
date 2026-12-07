// One custom music file decoded with FFmpeg into 16-bit big-endian interleaved
// samples at the game voice's rate and channels. Replaces the XMA sound the
// game started and is read like audio::xma::Stream.
// Open is the slow part and runs on the game thread when the music is chosen.
// Decoded samples are kept so a loop needs no re-decode (about 11 MB a minute
// at 48 kHz stereo). Only this library sees FFmpeg's headers.

#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace audio::music {

struct FileInfo {
  double seconds = 0;  // 0 when the file doesn't say
  uint32_t sample_rate = 0;
  uint32_t channels = 0;
  std::string codec;
};

class Track {
 public:
  ~Track();
  Track(const Track&) = delete;
  Track& operator=(const Track&) = delete;

  // Reads the headers; nullopt if FFmpeg can't open it or it has no audio.
  static std::optional<FileInfo> Probe(const std::filesystem::path& path, std::string* error);

  static std::unique_ptr<Track> Open(const std::filesystem::path& path, std::string* error);

  // Decodes the whole file: integrated loudness (ITU-R BS.1770, gated) and
  // sample peak in dBFS; -200 for silence or under 400 ms.
  struct Loudness {
    double lufs = -200;
    double peak_db = -200;
  };
  static std::optional<Loudness> Measure(const std::filesystem::path& path, std::string* error);

  // Sets the voice's output format and decodes the first `ahead` samples.
  bool Begin(uint32_t sample_rate, uint32_t channels, uint32_t ahead);

  // Set before Begin; applied at conversion, so a chained track keeps its own.
  void SetGain(double gain) { gain_ = gain; }
  double gain() const { return gain_; }

  // Seconds; `end` 0 or past the end means the track's end.
  void SetRegion(double start, double end);
  // The game's XMA loop count: 0 plays once, 255 loops forever.
  void SetLoopCount(uint32_t count);
  // Where the track would loop, it plays to its end and goes on gaplessly to
  // the Chain track, ignoring the loop region. Cleared before the end, it loops.
  void SetShuffle(bool shuffle);
  bool shuffle() const { return shuffle_; }
  // A shuffling track decoded to its end with no next track yet.
  bool WantsNext() const;
  // `next` must be begun. It takes this one's place at the end, keeping the loop count.
  void Chain(std::unique_ptr<Track> next);

  void DecodeAhead(uint32_t ahead);

  // As audio::xma::Stream.
  uint32_t Contiguous(uint32_t cap) const;
  uint32_t Ready(uint32_t cap) const;
  uint32_t Consume(uint32_t count);
  const uint8_t* SamplesAt(uint32_t position) const {
    return pcm_.data() + size_t(position) * channels_ * 2;
  }
  uint32_t position() const { return position_; }
  // Also false on a decode error.
  bool playing() const;

  uint32_t decoded() const { return decoded_; }
  // UINT32_MAX until all is decoded.
  uint32_t total() const { return total_; }
  uint32_t loop_start() const { return loop_start_; }
  uint32_t loop_end() const { return LoopEnd(); }
  uint32_t loops_left() const { return loops_left_; }
  const std::filesystem::path& path() const { return path_; }

 private:
  struct Impl;
  explicit Track(std::unique_ptr<Impl> impl);
  void Convert(const uint8_t* const* data, int samples);
  void ResolveRegion();
  uint32_t LoopEnd() const;
  uint32_t Limit() const;
  void Adopt(Track& next);

  std::unique_ptr<Impl> impl_;
  std::filesystem::path path_;
  uint32_t channels_ = 0;
  uint32_t sample_rate_ = 0;
  std::vector<uint8_t> pcm_;
  uint32_t decoded_ = 0;
  uint32_t total_ = UINT32_MAX;
  uint32_t position_ = 0;
  bool finished_ = false;  // the decoder and resampler are drained
  bool failed_ = false;
  // Seconds, as given.
  double region_start_ = 0, region_end_ = 0;
  uint32_t loop_start_ = 0;
  uint32_t loop_end_ = UINT32_MAX;  // UINT32_MAX: the track's end
  uint32_t loops_left_ = 0;
  bool shuffle_ = false;
  double gain_ = 1.0;
  std::unique_ptr<Track> next_;
};

}  // namespace audio::music
