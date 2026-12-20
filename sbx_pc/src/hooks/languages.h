// The languages and font scripts ADDON_DATA/ADDON.xml names, served through
// the overlay: every id in a language or font folder is a language id, which
// no other layer serves (PATCH_DATA's and the packages' files for one are
// ignored); the chosen language's file is served, else the disc's.
// docs/modding-plan.md, "Languages".

#pragma once

#include "hooks/overlay.h"
#include "hooks/patch_loader.h"
#include "hooks/texture_library.h"

#include <filesystem>
#include <string>
#include <vector>

namespace languages {

// At Archive::Init: reads ADDON.xml under `data_root`'s ADDON_DATA layer,
// takes the language ids out of `files` and puts the chosen language's and
// its fonts' in. `redraws` gets the language's and the fonts' texture library
// sources, in priority order. Without ADDON.xml, languages are off.
void Apply(const std::filesystem::path& data_root, std::vector<overlay::File>& files,
           std::vector<texture_library::Source>& redraws);

// Any thread, after Archive::Init. Empty if there are none / languages are off.
std::vector<patch_loader::Language> List();
std::string Active();

}  // namespace languages
