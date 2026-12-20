#include "launcher/game_data.h"

#include "launcher/image_map.h"
#include "launcher/table_dump.h"
#include "launcher/xdbf.h"
#include "launcher/xml.h"

#include <cstdio>

namespace launcher {

namespace {

std::string Hex(uint32_t v) {
  char text[16];
  std::snprintf(text, sizeof(text), "%X", v);
  return text;
}

void AddAchievements(const GameResources& resources, const std::string& folder,
                     std::vector<WrittenFile>& out) {
  std::string xml = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n";
  xml += "<!-- From the player's own disc at install time (the game's executable). -->\n";
  xml += "<Achievements" + xml::Attr("Language", LanguageCode(resources.default_language)) + ">\n";
  for (const Achievement& a : resources.achievements) {
    xml += "  <Achievement" + xml::Attr("Id", std::to_string(a.id)) +
           xml::Attr("Points", std::to_string(a.points)) +
           xml::Attr("Image", std::to_string(a.image) + ".png") +
           xml::Attr("Flags", "0x" + Hex(a.flags)) + ">\n";
    for (const auto& [language, strings] : resources.strings) {
      auto text = [&](uint16_t id) {
        const auto it = strings.find(id);
        return it == strings.end() ? std::string() : it->second;
      };
      xml += "    <Text" + xml::Attr("Language", LanguageCode(language)) +
             xml::Attr("Name", text(a.name_string)) +
             xml::Attr("Description", text(a.description_string)) +
             xml::Attr("Locked", text(a.locked_string)) + " />\n";
    }
    xml += "  </Achievement>\n";
  }
  xml += "</Achievements>\n";
  out.push_back({folder + "/achievements.xml", std::vector<uint8_t>(xml.begin(), xml.end()), ""});
  for (const auto& [id, png] : resources.images) {
    const std::string name = id == 0x8000 ? "title.png" : std::to_string(id) + ".png";
    out.push_back({folder + "/" + name, png, ""});
  }
}

}  // namespace

std::string ImageMapFile(const KnownBuild& build) {
  return build.id == kImageBuild ? std::string(kImageMapFile) : "IMAGE/" + std::string(build.prefix) + ".image";
}

std::filesystem::path ImageTranslationPath(const std::filesystem::path& content, const KnownBuild& build) {
  return content / "REMAP" / (std::string(build.id) + "_image_map.tsv");
}

bool ImageMapFromExecutable(std::span<const uint8_t> file, const XexImage& image, const KnownBuild& build,
                            const ImageTranslation* translation, ImageMap& map, std::string& error) {
  if (build.id == kImageBuild) {
    return ImageMapFromSbx(file, image, build.image_digest, map, error);
  }
  if (!translation) {
    error = "no install table for " + std::string(build.name);
    return false;
  }
  if (!ImageMapFromTranslation(image, *translation, map, error)) {
    error = "the install table for " + std::string(build.name) + ": " + error;
    return false;
  }
  return true;
}

bool GameDataFromExecutable(std::span<const uint8_t> file, const KnownBuild& build,
                            const GameDataOptions& options, std::vector<WrittenFile>& out,
                            std::string& error) {
  XexImage image;
  std::vector<XexResource> resources;
  if (!LoadXexImage(file, image, error) || !ReadXexResources(file, resources, error)) {
    error = "default.xex: " + error;
    return false;
  }
  // The achievements are each disc's own.
  for (const XexResource& r : resources) {
    if (!image.Contains(r.address, r.size)) {
      continue;
    }
    GameResources game;
    if (ReadXdbf({image.data.data() + (r.address - image.base), r.size}, game, error)) {
      AddAchievements(game, "ACHIEVEMENTS/" + std::string(build.prefix), out);
      break;
    }
  }
  if (!options.image) {
    return true;
  }
  // Another disc without its install table: its own image data, and SBX's
  // tables through TABLES.xml's builds for it (all or nothing).
  const bool own_layout = build.id != kImageBuild && !options.translation;
  ImageMap map;
  if (own_layout ? !ImageMapFromSbx(file, image, build.image_digest, map, error)
                 : !ImageMapFromExecutable(file, image, build, options.translation, map, error)) {
    return false;
  }
  const size_t first = out.size();
  out.push_back({own_layout ? ImageMapFile(build) : std::string(kImageMapFile), WriteImageMap(map), ""});
  if (!DumpTables(map, own_layout ? build.id : kImageBuild, std::string(kImageTablesFolder), out, error)) {
    return false;
  }
  for (size_t i = first; i < out.size(); ++i) {
    out[i].group = kImageGroup;
  }
  return true;
}

bool ExtractGameData(Source& source, const KnownBuild& build, const GameDataOptions& options,
                     std::vector<WrittenFile>& out, std::string& error) {
  const SourceFile* xex = source.Find("default.xex");
  if (!xex) {
    error = "the " + std::string(source.Kind()) + " has no default.xex";
    return false;
  }
  std::vector<uint8_t> file(xex->size);
  if (!source.Read(*xex, 0, file)) {
    error = "can't read default.xex from the " + std::string(source.Kind());
    return false;
  }
  return GameDataFromExecutable(file, build, options, out, error);
}

}  // namespace launcher
