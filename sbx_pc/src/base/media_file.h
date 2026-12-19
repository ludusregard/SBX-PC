// A file as FFmpeg reads it: our FFmpeg has no file protocol, so a file goes
// in through callbacks (avio_alloc_context) with 64-bit positions. Header only.

#pragma once

extern "C" {
#include <libavformat/avio.h>
#include <libavutil/error.h>
}

#include <cstdint>
#include <cstdio>
#include <filesystem>

namespace base::media_file {

inline int SeekTo(FILE* file, int64_t offset, int whence) {
#ifdef _WIN32
  return _fseeki64(file, offset, whence);
#else
  return fseeko(file, offset, whence);
#endif
}

inline int64_t Position(FILE* file) {
#ifdef _WIN32
  return _ftelli64(file);
#else
  return ftello(file);
#endif
}

inline FILE* Open(const std::filesystem::path& path) {
#ifdef _WIN32
  return _wfopen(path.c_str(), L"rb");
#else
  return std::fopen(path.c_str(), "rb");
#endif
}

// avio_alloc_context's callbacks; `opaque` is the FILE*.
inline int Read(void* opaque, uint8_t* buffer, int size) {
  size_t read = std::fread(buffer, 1, size_t(size), static_cast<FILE*>(opaque));
  return read ? int(read) : AVERROR_EOF;
}

inline int64_t Seek(void* opaque, int64_t offset, int whence) {
  FILE* file = static_cast<FILE*>(opaque);
  if (whence == AVSEEK_SIZE) {
    int64_t at = Position(file);
    SeekTo(file, 0, SEEK_END);
    int64_t size = Position(file);
    SeekTo(file, at, SEEK_SET);
    return size;
  }
  return SeekTo(file, offset, whence & ~AVSEEK_FORCE) == 0 ? Position(file) : -1;
}

}  // namespace base::media_file
