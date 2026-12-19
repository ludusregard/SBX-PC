#include "audio/cues/wav_recorder.h"

#include "audio/cues/cue_runtime.h"

#include <algorithm>
#include <bit>
#include <cstring>

namespace audio::cues {

namespace {

constexpr uint32_t kHeaderBytes = 80;  // RIFF, WAVE, fmt (extensible, 40), fact, data
constexpr uint32_t kFrameBytes = kOutputChannels * kFrameSamples * 4;
constexpr uint64_t kSizesEvery = kOutputRate / kFrameSamples;  // about a second

void PutU16(uint8_t* at, uint16_t v) { at[0] = uint8_t(v); at[1] = uint8_t(v >> 8); }
void PutU32(uint8_t* at, uint32_t v) {
  PutU16(at, uint16_t(v));
  PutU16(at + 2, uint16_t(v >> 16));
}

}  // namespace

WAVRecorder::~WAVRecorder() { Close(); }

bool WAVRecorder::Open(const std::string& path) {
  Close();
  file_ = std::fopen(path.c_str(), "wb");
  if (file_ == nullptr) {
    return false;
  }
  frames_ = 0;
  WriteSizes();
  return true;
}

void WAVRecorder::WriteSizes() {
  const uint64_t data = frames_ * kFrameBytes;
  const uint32_t data32 = data > 0xFFFFFFFFull - kHeaderBytes ? 0xFFFFFFFFu - kHeaderBytes : uint32_t(data);
  uint8_t header[kHeaderBytes] = {};
  std::memcpy(header, "RIFF", 4);
  PutU32(header + 4, kHeaderBytes - 8 + data32);
  std::memcpy(header + 8, "WAVEfmt ", 8);
  PutU32(header + 16, 40);
  PutU16(header + 20, 0xFFFE);  // WAVE_FORMAT_EXTENSIBLE
  PutU16(header + 22, uint16_t(kOutputChannels));
  PutU32(header + 24, kOutputRate);
  PutU32(header + 28, kOutputRate * kOutputChannels * 4);
  PutU16(header + 32, uint16_t(kOutputChannels * 4));
  PutU16(header + 34, 32);
  PutU16(header + 36, 22);
  PutU16(header + 38, 32);
  PutU32(header + 40, 0x3F);  // FL FR FC LFE BL BR
  // KSDATAFORMAT_SUBTYPE_IEEE_FLOAT
  static const uint8_t kFloat[16] = {0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
                                     0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
  std::memcpy(header + 44, kFloat, 16);
  std::memcpy(header + 60, "fact", 4);
  PutU32(header + 64, 4);
  PutU32(header + 68, uint32_t(std::min<uint64_t>(frames_ * kFrameSamples, 0xFFFFFFFFu)));
  std::memcpy(header + 72, "data", 4);
  PutU32(header + 76, data32);
  const long end = std::ftell(file_);
  std::fseek(file_, 0, SEEK_SET);
  std::fwrite(header, 1, sizeof(header), file_);
  std::fseek(file_, end > long(kHeaderBytes) ? end : long(kHeaderBytes), SEEK_SET);
}

void WAVRecorder::WriteFrame(const void* frame, bool big_endian) {
  if (file_ == nullptr) {
    return;
  }
  // The frame is planar; WAV is interleaved little-endian.
  const uint8_t* bytes = static_cast<const uint8_t*>(frame);
  float out[kOutputChannels * kFrameSamples];
  for (uint32_t i = 0; i < kFrameSamples; i++) {
    for (uint32_t c = 0; c < kOutputChannels; c++) {
      const uint8_t* at = bytes + 4 * (c * kFrameSamples + i);
      uint32_t bits;
      std::memcpy(&bits, at, 4);
      if (big_endian) {
        bits = ReadWord(at);
      }
      out[i * kOutputChannels + c] = std::bit_cast<float>(bits);
    }
  }
  std::fwrite(out, sizeof(out), 1, file_);
  frames_++;
  if (frames_ % kSizesEvery == 0) {
    WriteSizes();
    std::fflush(file_);
  }
}

void WAVRecorder::Close() {
  if (file_ == nullptr) {
    return;
  }
  WriteSizes();
  std::fclose(file_);
  file_ = nullptr;
}

}  // namespace audio::cues
