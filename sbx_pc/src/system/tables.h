// The game's tables from the install (--sbx_tables, on by default): the files
// the launcher dumped from the player's executable into ASSETS/TABLES/SBX
// (launcher/table_dump.h has the format), written over the image map before
// the game maps it. Every reader of the image, native or recompiled, then sees
// the files' values, so an edited table changes the game. Unedited files hold
// the image's own values and change nothing.
//
// The layout comes from TABLES.xml in the game folder (shipped with the
// engine). A missing folder, schema or table file is logged and the image's
// values stay; a file that doesn't read is logged and left out.

#pragma once

#include "launcher/image_map.h"

#include <filesystem>

namespace sbx::tables {

// `assets` is the installed content folder. Called by each path that maps the
// image (system/image_map.cpp, guest/kernel/title.cpp); logs on the first call.
void ApplyTo(launcher::ImageMap& map, const std::filesystem::path& assets);

}  // namespace sbx::tables
