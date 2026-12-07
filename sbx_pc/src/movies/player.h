// A movie played through our own FFmpeg in place of the game's movie library:
// the game's WMV files and loose MP4 movies such as the intro. Decoded on its
// own thread a little ahead of a clock, to YUV 4:2:0 8-bit planes and 48 kHz
// stereo sound.

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace movies {

// Y plane at width x height, chroma planes at half size, rows unpadded.
struct Frame {
  int64_t time_us = 0;      // from the movie's start
  int64_t duration_us = 0;
  uint32_t width = 0, height = 0;
  std::vector<uint8_t> y, u, v;
};

class Player {
 public:
  // Null if the file can't be read or has no decodable video; why in `error`.
  static std::unique_ptr<Player> Open(const std::filesystem::path& path,
                                      std::string* error = nullptr);
  ~Player();
  Player(const Player&) = delete;
  Player& operator=(const Player&) = delete;

  bool HasSound() const;
  // For the log, e.g. "hevc and ac3".
  std::string Codecs() const;

  // The clock: stopped until Start, held while paused.
  void Start();
  void Pause();
  void Resume();

  // The frame due now (the first before Start), or null when none is decoded
  // yet. Valid until the next call. Any thread, but one at a time.
  const Frame* CurrentFrame();

  bool Ended();

  // Adds the next `samples` interleaved stereo samples to `out` while the
  // clock runs; silence where the decoder is behind. Audio thread only.
  void MixAudio(float* out, size_t samples);

 private:
  struct Impl;
  explicit Player(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

// The movie whose sound goes to our audio output while it plays.
void SetSounding(Player* player);
// Audio thread: MixAudio on the sounding movie.
void MixSoundingAudio(float* out, size_t samples);

}  // namespace movies
