// What the installer takes from the game's executable at install time: the
// achievements (texts and pictures), the image map and the tables on the
// schema. The executable itself isn't kept.
//
//   <content>/ACHIEVEMENTS/<PREFIX>/achievements.xml, title.png, <image>.png
//   <content>/IMAGE/SBX.image                 SBX's image data (image_map.h)
//   <content>/TABLES/SBX/<table>.xml          dumped from the image map
//
// The image map and the tables are SBX's whichever disc they come from: from
// Import Tuner Challenge's executable they're built through its install table
// (image_translation.h), so an install from either disc runs the same. They're
// kept once (group "image"), from the disc that comes first.

#pragma once

#include "launcher/image_translation.h"
#include "launcher/known_builds.h"
#include "launcher/source.h"
#include "launcher/xex_loader.h"

#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace launcher {

struct WrittenFile {
  std::string path;  // in the content folder, '/'-separated
  std::vector<uint8_t> data;
  std::string group;  // files kept once: "image"
};

// The build whose layout the image map and the tables have.
inline constexpr std::string_view kImageBuild = "sbx";
inline constexpr std::string_view kImageMapFile = "IMAGE/SBX.image";
inline constexpr std::string_view kImageTablesFolder = "TABLES/SBX";
inline constexpr std::string_view kImageGroup = "image";

// The install table a build other than kImageBuild needs:
// <content>/REMAP/<id>_image_map.tsv.
std::filesystem::path ImageTranslationPath(const std::filesystem::path& content, const KnownBuild& build);

struct GameDataOptions {
  bool image = true;  // the image map and the tables too
  const ImageTranslation* translation = nullptr;  // the build's install table (none for SBX's)
};

// The files the build's executable gives; false with `error` if it can't be
// read or loaded.
bool ExtractGameData(Source& source, const KnownBuild& build, const GameDataOptions& options,
                     std::vector<WrittenFile>& out, std::string& error);

// The same from the executable's bytes (the whole default.xex).
bool GameDataFromExecutable(std::span<const uint8_t> file, const KnownBuild& build,
                            const GameDataOptions& options, std::vector<WrittenFile>& out,
                            std::string& error);

// SBX's image map from a disc's executable (`file`, and `image` loaded from
// it): its own image for SBX, built through `translation` for another disc.
bool ImageMapFromExecutable(std::span<const uint8_t> file, const XexImage& image, const KnownBuild& build,
                            const ImageTranslation* translation, ImageMap& map, std::string& error);

}  // namespace launcher
