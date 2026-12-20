// Mod packages: every folder in ADDON_DATA other than the built-in addons
// (LANGUAGE, FONTS, CUSTOM_MUSIC and the folders ADDON.xml names) is a
// package with a manifest, MOD.xml:
//
//   <Mod Id="z33_tires" Name="Z33 tires" Version="1.0" Author="someone">
//     <Description>Wider tires for the Z33.</Description>
//     <Requires Id="tire_pack"/>    must be enabled; loads before this one
//     <After Id="other_mod"/>       loads before this one when it's enabled
//     <Conflicts Id="z33_alt"/>     this one doesn't load while that one does
//     <Build Path="BUILD"/>         archive files and texture redraws, laid out like
//     <BuildCrs Path="BUILD_CRS"/>  PATCH_DATA/BUILD and BUILD_CRS (master
//                                   TOCs BUILD.xml and BUILD_CRS.xml)
//     <Tables Path="TABLES"/>       table patches, <Table>.xml each (table_patch.h)
//     <Asset Key="MYCAR.body" Path="CARS/MYCAR/body.bin"/>   a new file, by key
//     <Assets Path="NEW"/>          every file in it a new file, its key the path in it
//     <Strings Path="STRINGS"/>     new text by key, <language code>.xml each
//     <Car Key="ECLI_GSX" Base="ECLI" Path="CARS/ECLI_GSX/CAR.xml"/>   an addon car (car_addons.h)
//     <Parts Car="Z33" Path="CARS/Z33/PARTS.xml"/>   parts for a car (part_addons.h)
//     <Wheels Path="WHEELS.xml"/>                    wheels for every car (part_addons.h, "Wheels")
//   </Mod>
//
// New files and new text are named by key; the loader gives them ids
// (AssignNewContent): new files the archive ids from kFirstNewFileId (past
// BUILD_CRS), new text the string ids from kFirstNewStringId (past the stock
// strings), in order of the package that first gives each key (by its Id),
// then the key.
//
// Load order: the disc, PATCH_DATA, then the enabled packages in the mod list's
// order (a package moves after the ones it Requires or loads After); for an
// archive id, a texture or a table field the last one loaded wins. Conflicts
// between packages are allowed and listed. The mod list is mods.xml beside the
// PC's settings (the launcher's Mods tab writes it; the engine takes
// --mod-list):
//
//   <Mods>
//     <Mod Id="tire_pack"/>
//     <Mod Id="z33_tires"/>
//     <Mod Id="z33_alt" Enabled="false"/>   kept in the list, not loaded
//   </Mods>
//
// A package with an error (its manifest, a missing requirement, a conflict
// it declares, a table patch that doesn't fit the schema) doesn't load at
// all; the reasons are on the package. The engine and the launcher's Mods tab
// and --validate-mods run the same checks (Resolve). docs/modding.md.

#pragma once

#include "launcher/car_addons.h"
#include "launcher/manifests.h"
#include "launcher/overlay_files.h"
#include "launcher/part_addons.h"
#include "launcher/table_patch.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace launcher::mods {

inline constexpr char kManifestFile[] = "MOD.xml";
inline constexpr char kListFile[] = "mods.xml";

// An <Asset> line of MOD.xml.
struct AssetLine {
  std::string key, path;
  bool gameplay = false;  // Gameplay="true": in the gameplay fingerprint
};

struct Manifest {
  std::string id, name, version, description, author;
  std::vector<std::string> needs, after, conflicts;  // Requires, After, Conflicts
  std::string build, build_crs, tables;  // folders in the package ("" none)
  std::vector<AssetLine> assets;
  std::string assets_folder, strings;    // <Assets>, <Strings> folders ("" none)
};

// Keys of new files and new text: 1-128 letters, digits, '_', '-', '.' or '/'.
bool ValidKey(const std::string& key);

// A new file a package gives.
struct NewFile {
  std::string key;
  std::filesystem::path file;  // on disk
  std::string relative;        // from the package, '/'
  std::string guest_path;      // under game:\ (backslashes), as the overlay serves it
  uint32_t size = 0;
  bool gameplay = false;       // Gameplay="true", or under GAMEPLAY/ in the <Assets> folder
};

// A string of a package's STRINGS/<language>.xml.
struct NewString {
  std::string key;
  std::string language;  // upper case: EN, JP...
  std::u16string text;
};

// STRINGS/<language>.xml's text: <String Key="...">text</String> lines (XML
// escapes and character references such as &#xFFD6; undone). False with
// `errors` for a bad key, a key given twice or text that isn't UTF-8.
bool ParseStrings(const std::string& text, const std::string& language, const std::string& file,
                  std::vector<NewString>& out, std::vector<std::string>& errors);

// MOD.xml's text. False with `errors` when it isn't a manifest a package
// can load with (no Id, a bad Id, a requirement without an Id).
bool ParseManifest(const std::string& text, Manifest& manifest, std::vector<std::string>& errors);

struct Package {
  std::string folder_name;     // ADDON_DATA/<folder_name>
  std::filesystem::path folder;
  Manifest manifest;
  std::filesystem::path build_dir, build_crs_dir, tables_dir;  // empty: none
  std::string build_guest, build_crs_guest;  // the folders under game:\ (backslashes)
  overlay::FolderScan build, build_crs;      // their archive files and TOCs
  std::vector<TablePatch> table_patches;
  std::filesystem::path assets_dir, strings_dir;  // empty: none
  std::vector<NewFile> new_files;      // by key
  std::vector<NewString> new_strings;  // by language, then as the files list them
  std::vector<cars::CarDef> cars;  // its addon cars, CAR.xml read
  std::vector<parts::PartDef> parts;        // its addon parts, PARTS.xml read (levels assigned by the engine)
  std::vector<parts::StockEdit> part_edits; // its stock part changes per car (<Stock>)
  std::vector<parts::WheelBrandDef> wheel_brands;  // its addon wheel brands (WHEELS.xml <Brand>)
  bool enabled = false;  // the mod list enables it
  bool active = false;   // enabled, and it loads
  std::vector<std::string> errors;  // why it doesn't load
  std::vector<std::string> notes;   // its conflicts, its place in the order, warnings
};

// The mod list (mods.xml): every package's id in the player's order, enabled or not.
struct ListEntry {
  std::string id;
  bool enabled = true;
};
// A missing file is an empty list (no package enabled).
bool ReadModList(const std::filesystem::path& file, std::vector<ListEntry>& list, std::string& error);
std::string WriteModList(const std::vector<ListEntry>& list);

// The folders of ADDON_DATA that are packages, by folder name, each with its
// manifest read and its archive folders scanned (errors on the package).
std::vector<Package> FindPackages(const std::filesystem::path& addon_data);

// What table patches are checked against: the schema (TABLES.xml) and the
// player's dumped tables (ASSETS/TABLES/SBX). Without a schema a package
// with table patches can't load.
struct TableContext {
  const std::vector<TableSchema>* schema = nullptr;
  std::filesystem::path tables_folder;
};

// Two packages giving the same thing; the second (loaded later) wins.
struct Conflict {
  std::string what;  // "archive id 72", "table CarTires row 12 front_rim", "redraw hash 0123..."
  std::string first, second;
};

struct ModSet {
  std::vector<Package> packages;  // the list's order, then the packages it doesn't name
  std::vector<size_t> order;      // the active packages in load order
  std::vector<Conflict> conflicts;
  std::vector<std::string> warnings;  // the list's own: ids no package has
};

// Puts the packages in the list's order, reads their table patches, then
// decides which load and in what order: Requires, Conflicts, a car key
// another loading package has (the later one in the list doesn't load), then
// the order with Requires and After (a cycle doesn't load), repeated until
// nothing changes. Lists the conflicts between the ones that load.
ModSet Resolve(std::vector<Package> found, const std::vector<ListEntry>& list, const TableContext& tables);

// Where a game's packages, mod list and tables are.
struct Paths {
  std::filesystem::path addon_data;     // ADDON_DATA
  std::filesystem::path list_file;      // mods.xml
  std::filesystem::path schema_file;    // TABLES.xml
  std::filesystem::path tables_folder;  // the dumped tables (ASSETS/TABLES/SBX)
};

// FindPackages, ReadModList and Resolve on a game's files, as the engine does
// at start. `schema` holds the schema read (empty without TABLES.xml);
// `error` says why the mod list didn't read (then no package is enabled).
ModSet Load(const Paths& paths, std::vector<TableSchema>& schema, std::string& error);

// The mod list for `set` as it stands (every package, enabled or not, in order).
std::vector<ListEntry> ListOf(const ModSet& set);

// What the engine logs and --validate-mods prints: each package with its
// state, errors and notes, then the conflicts.
std::vector<std::string> Report(const ModSet& set);

// New files and new text with their ids.
inline constexpr uint32_t kFirstNewFileId = overlay::kBuildCount + overlay::kBuildCrsCount;  // 24368
// The stock strings end at 7914 (StringIdBounds); the game looks a string id
// up by its low 16 bits.
inline constexpr uint32_t kFirstNewStringId = 8192;
inline constexpr uint32_t kStringIdEnd = 65536;

struct AssignedFile {
  uint32_t id = 0;
  size_t package = 0;  // the package served (the last loaded that gives the key), in ModSet::packages
  NewFile file;
};

struct AssignedString {
  std::string key;
  uint32_t id = 0;
  std::map<std::string, std::u16string> texts;  // by language: the last loaded package's
};

struct NewContent {
  std::vector<AssignedFile> files;      // by id
  std::vector<AssignedString> strings;  // by id
  std::vector<std::string> errors;      // keys left without an id (too many strings)

  std::optional<uint32_t> FileId(const std::string& key) const;
  std::optional<uint32_t> StringId(const std::string& key) const;
};

// The loading packages' new files and text with their ids: each key's place
// is the first loading package that gives it (sorted by package Id, then key),
// its content the last one's. The same set of packages gives the same ids.
NewContent AssignNewContent(const ModSet& set);

// A new string in `language`, else English, else its key.
std::u16string StringText(const AssignedString& string, const std::string& language);

// The lines --validate-mods prints for one package: its new files and
// strings with their ids (`content` from AssignNewContent on its set).
std::vector<std::string> NewContentLines(const ModSet& set, const NewContent& content, size_t package);

// The archive ids the gameplay fingerprint hashes: BUILD 72-96 (the parameter
// and data tables: car specs, parts, wheels) and every BUILD_CRS id (the
// courses: collision, routes, the AI's data; their textures too, until the
// course files are typed).
bool GameplayArchiveId(uint32_t id);

// The archive ids the language and font folders serve (ADDON.xml): a
// package's file for one is ignored, as PATCH_DATA's is.
std::vector<uint32_t> LanguageIds(const std::filesystem::path& addon_data);

// --validate-mods' checks beyond Resolve's, on one package: files that are
// the disc's own (by SHA-1 against the disc file lists, or XXH3-128 against
// install.xml's files), table files that are whole dumps or patch every
// field, archive files for language ids. Lines for the report.
std::vector<std::string> CheckContents(const Package& package, const InstallManifest* install,
                                       const std::vector<uint32_t>& language_ids,
                                       const std::vector<TableSchema>* schema);

}  // namespace launcher::mods
