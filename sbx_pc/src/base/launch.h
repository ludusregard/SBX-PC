// What the launcher passes the engine. All optional: with none, the engine
// runs as before (assets next to the exe, sbx.toml next to the exe).
//
//   --game-root=DIR       the game folder (SBX\: game.xml, install.xml, ASSETS)
//   --assets=DIR          the disc's installed content (default GAME_ROOT\ASSETS)
//   --content=DIR         a content layer over the assets, lowest first
//                         (shipped patches, packs, addons in the player's order);
//                         repeatable
//   --settings=FILE       the settings file (default sbx.toml next to the exe)
//   --profile=DIR         the player's profile folder (saves, achievements)
//   --mod-list=FILE       the mod packages to load, in order (mods.xml beside the
//                         PC's settings; default: that file next to the settings
//                         file; launcher/mods.h)
//   --course-source=ID    whose course archives and movies to use: sbx or itc
//   --engine-info=FILE    writes the engine's name, version, schemas and every
//                         setting to FILE ("-": standard output) and exits

#pragma once

#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace sbx::launch {

struct Options {
  std::filesystem::path game_root;
  std::filesystem::path assets;
  std::vector<std::filesystem::path> content;
  std::filesystem::path settings;
  std::filesystem::path profile;
  std::filesystem::path mod_list;
  std::string course_source;  // "" = whatever the install has, SBX's first
};

const Options& Get();

// Takes the launch options off `args` (args[0] is the program) and returns the
// positions used, in order. Writes the engine info and exits when asked.
std::vector<size_t> Apply(std::span<const std::string> args);

// The engine info --engine-info writes (XML): <Engine> with a <Setting> per
// setting (name, type, default, F4 group and subgroup, label, description,
// restart, scope pc or profile, slider Min/Max, <Choice> values).
std::string EngineInfo();

// The file name to open for a per-source file: "<PREFIX>_<name>" in `folder`
// when the install has it (the course source's prefix first, then SBX's, then
// ITC's), else `name` itself (an unprefixed developer tree).
std::filesystem::path PerSourceFile(const std::filesystem::path& folder, const std::string& name);

// The folder that holds the content layer `name` (PATCH_DATA, ADDON_DATA): the
// parent of the --content folder with that name, else `data_root` (the layer
// inside the assets, as a developer tree has it).
std::filesystem::path LayerParent(const std::filesystem::path& data_root, std::string_view name);

}  // namespace sbx::launch
