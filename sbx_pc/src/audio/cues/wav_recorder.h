// Writes the audio output's frames to a WAV file as they're mixed: 6 channels
// (front left, front right, center, low frequency, back left, back right),
// 32-bit float, 48 kHz, so two runs of the same scene can be compared
// (--audio_record; tools/audio_ab.py). Host code, any thread (one at a time).

#pragma once

#include <cstdint>
#include <cstdio>
#include <string>

namespace audio::cues {

class WAVRecorder {
 public:
  WAVRecorder() = default;
  ~WAVRecorder();
  WAVRecorder(const WAVRecorder&) = delete;
  WAVRecorder& operator=(const WAVRecorder&) = delete;

  bool Open(const std::string& path);
  // One frame: 6 channels of 256 samples, one channel after another
  // (big-endian floats when `big_endian`, as the game's mixer gives them).
  void WriteFrame(const void* frame, bool big_endian);
  // Writes the sizes into the header (also done every second of audio, so a
  // run that doesn't end cleanly leaves a readable file) and closes.
  void Close();
  bool is_open() const { return file_ != nullptr; }
  uint64_t frames_written() const { return frames_; }

 private:
  void WriteSizes();

  std::FILE* file_ = nullptr;
  uint64_t frames_ = 0;
};

}  // namespace audio::cues
