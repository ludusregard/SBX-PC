// The mod packages the engine loads: the folders of ADDON_DATA with a MOD.xml,
// the ones the mod list enables, checked and ordered as launcher/mods.h says
// (the launcher's Mods tab runs the same checks). Their archive files and
// redraws go through the overlay after PATCH_DATA's (hooks/patch_loader.cpp),
// their table patches over the dumped tables before the image is made
// (system/tables.cpp). docs/modding.md.
//
// The gameplay fingerprint: a hash of what decides how a race plays, for a
// later check that two players (or a replay) run the same game: the merged
// bytes of every table TABLES.xml marks Gameplay="true" (added rows too), the files served
// for the gameplay archive ids (mods::GameplayArchiveId), from PATCH_DATA or a
// package, and the new files marked gameplay (by key: Gameplay="true", or
// under GAMEPLAY/ in an <Assets> folder). A served file whose hash the shipped
// baseline STOCK_HASHES.tsv expects (the disc's or SBX's fix,
// launcher/loose_data.h), or an unchanged unpacked stock file in DATA, isn't
// counted: it's what the packed archives give. Logged at Archive::Init; the
// leaderboards rank only while it equals the baseline (GameplayBaseline).

#pragma once

#include "hooks/overlay.h"
#include "launcher/image_map.h"
#include "launcher/mods.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace packages {

// The first call reads the packages in `assets`' ADDON_DATA layer and the mod
// list (--mod-list, else mods.xml beside the settings file), checks them
// against TABLES.xml and the dumped tables and logs the report; later calls
// return the same. With --mods off none load.
const launcher::mods::ModSet& Prepare(const std::filesystem::path& assets);

// The loaded packages' table patches merged, in load order, over `texts` (each
// table's file text, empty when it has none). A patched table without a file
// gets its values from `map`. Both image sources call it before loading the
// texts; `log`: the merges are logged (the image may be mapped twice).
void PatchTables(const std::filesystem::path& assets, const std::vector<launcher::TableSchema>& schema,
                 std::vector<std::string>& texts, const launcher::ImageMap& map, bool log);

// The fingerprint's two halves: the gameplay tables' bytes in `map` (after
// the tables are loaded) with their added rows (`extensions`), and the files
// the overlay serves for gameplay ids. The second logs the fingerprint.
void HashGameplayTables(const std::vector<launcher::TableSchema>& schema, const launcher::ImageMap& map,
                        const launcher::TableExtensionArea& extensions);
void HashGameplayArchive(const std::filesystem::path& data_root, const std::vector<overlay::File>& files);

// parked_parts.xml beside the mod list (launcher/part_addons.h).
std::filesystem::path ParkedListFile();
// forget_parked.xml beside it: the player's Forget (launcher/part_addons.h).
std::filesystem::path ForgetListFile();

// 0 until both halves are in.
uint64_t GameplayFingerprint();

// The fingerprint equals the stock + PATCH_DATA baseline: patches on, no
// package changing a gameplay table or file (the installed table files are
// the baseline's tables). The addon cars' own rows aren't counted (they
// change only addon cars). The leaderboards rank only then
// (launcher/car_addons.h, RankedRun).
bool GameplayBaseline();

}  // namespace packages
