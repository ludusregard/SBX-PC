// The game's tables from the install: the files the launcher dumped from the
// player's executable into ASSETS/TABLES/SBX (launcher/table_dump.h has the
// format), and where the engine's image data comes from.
//
// sbx_image_source (restart):
//   image   (the default) the image map file the launcher wrote
//           (ASSETS/IMAGE/SBX.image) with the table files written over it
//           (ApplyTo). A missing folder, schema or table file is logged and
//           the image's values stay; a file that doesn't read is logged and
//           left out.
//   tables  no image map file: zero fill, the layout and address constants
//           SBX holds (system/image_layout.h) and every table file
//           (BuildImage), the unnamed remainder tables included: the same
//           bytes as the image map file (tools/derex/image_coverage.py checks
//           it). The engine refuses to start when TABLES.xml or a table it
//           lists is missing or doesn't read.
//
// Either way every reader of the image sees the files' values, so an edited
// table changes the game; unedited files hold the image's own values. The
// layout comes from TABLES.xml in the game folder (shipped with the engine).
// The loaded mod packages' table patches are merged over the files first
// (hooks/packages.h), in both modes. Rows a file adds to a growable table
// (launcher/table_dump.h, "Growable tables") go to extension blocks in the
// content arena (system/content_arena.h); FindPlace tells the table refs
// (game/table_refs.h) where each growable table's rows are.

#pragma once

#include "launcher/image_map.h"

#include <cstdint>
#include <filesystem>
#include <string_view>

namespace sbx::tables {

// sbx_image_source is "tables".
bool FromTables();

// TABLES.xml (in the game folder, else beside `assets`) and the folder of the
// dumped tables (`assets`/TABLES/SBX).
std::filesystem::path SchemaFile(const std::filesystem::path& assets);
std::filesystem::path TablesFolder(const std::filesystem::path& assets);

// The image mode: the table files over the image map file's data. `assets` is
// the installed content folder. Called by each path that maps the image
// (guest/kernel/title.cpp); logs on the first call.
void ApplyTo(launcher::ImageMap& map, const std::filesystem::path& assets);

// The tables mode: the image map made from SBX's layout and address constants
// and the table files. False (logged) when the schema or a table file is
// missing or doesn't read.
bool BuildImage(launcher::ImageMap& map, const std::filesystem::path& assets);

// Where a growable table's rows are in guest memory: the stock rows in the
// image and the added rows' block in the content arena (TABLES.xml's layout).
struct TablePlace {
  uint32_t address = 0;  // the stock rows
  uint32_t count = 0;
  uint32_t stride = 0;
  uint32_t split = 0;          // the second part's first row (0: none)
  uint32_t fallback = 0;       // the row an index past the rows reads
  bool fallback_past = false;  // or what follows the stock rows, as the original
  uint32_t extension = 0;      // the added rows (0: none)
  uint32_t added = 0;
};

// Null when TABLES.xml has no such growable table (or wasn't read).
const TablePlace* FindPlace(std::string_view name);

}  // namespace sbx::tables
