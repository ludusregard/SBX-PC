#include "launcher/identify.h"

#include "launcher/hashing.h"

#include <cstdio>
#include <vector>

namespace launcher {

namespace {

std::string Hex32(uint32_t value) {
  char text[16];
  std::snprintf(text, sizeof(text), "%08X", value);
  return text;
}

}  // namespace

std::string Sha256Of(Source& source, const SourceFile& file) {
  Sha256 hash;
  std::vector<uint8_t> buffer(1 << 20);
  for (uint64_t at = 0; at < file.size;) {
    const size_t take = size_t(std::min<uint64_t>(buffer.size(), file.size - at));
    if (!source.Read(file, at, {buffer.data(), take})) {
      return {};
    }
    hash.Update({buffer.data(), take});
    at += take;
  }
  return ToHex(hash.Finish());
}

bool Identify(Source& source, std::span<const KnownBuild> builds, Identified& out,
              std::string& error) {
  const SourceFile* xex = source.Find("default.xex");
  if (!xex) {
    error = "no default.xex in the " + std::string(source.Kind()) + ": not an Xbox 360 game";
    return false;
  }
  uint8_t first[16];
  if (xex->size < sizeof(first) || !source.Read(*xex, 0, first)) {
    error = "default.xex can't be read";
    return false;
  }
  const uint32_t header_size = XexHeaderSize(first);
  if (header_size == 0 || header_size > xex->size) {
    error = "default.xex isn't an Xbox 360 executable";
    return false;
  }
  std::vector<uint8_t> header(header_size);
  if (!source.Read(*xex, 0, header)) {
    error = "default.xex can't be read";
    return false;
  }
  XexIdentity id;
  if (!ReadXexIdentity(header, id, error)) {
    error = "default.xex: " + error;
    return false;
  }

  const KnownBuild* title_match = nullptr;
  for (const KnownBuild& build : builds) {
    if (build.title_id != id.title_id) {
      continue;
    }
    title_match = &build;
    if (build.media_id == id.media_id && build.image_digest == ToHex(id.image_digest)) {
      out.build = &build;
      break;
    }
  }
  if (!out.build) {
    if (title_match) {
      error = "default.xex is " + std::string(title_match->name) +
              ", but not a release this installer knows (a modified executable or a title update)";
    } else {
      error = "default.xex is title " + Hex32(id.title_id) +
              ": not Shutokou Battle X or Import Tuner Challenge";
    }
    return false;
  }

  for (const KnownFile& known : out.build->checked_files) {
    const SourceFile* file = source.Find(known.path);
    if (!file) {
      error = std::string(known.path) + " is missing";
      out.build = nullptr;
      return false;
    }
    if (file->size != known.size || Sha256Of(source, *file) != known.sha256) {
      error = std::string(known.path) + " doesn't match " + std::string(out.build->name) +
              "'s (modified or damaged)";
      out.build = nullptr;
      return false;
    }
  }
  out.executable = id;
  return true;
}

}  // namespace launcher
