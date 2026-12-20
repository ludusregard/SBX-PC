// The mod packages the engine loads, their table patches and the gameplay
// fingerprint (see packages.h).

#include "hooks/packages.h"

#include "base/hash.h"
#include "base/launch.h"
#include "base/log.h"
#include "base/settings.h"
#include "base/settings_file.h"
#include "game/car_registry.h"
#include "game/part_catalog.h"
#include "hooks/new_content.h"
#include "launcher/game_data.h"
#include "launcher/loose_data.h"
#include "launcher/paths.h"
#include "launcher/xml.h"
#include "system/tables.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>

SBX_SETTING_DECLARE(bool, patches);  // hooks/patch_loader.cpp

SBX_SETTING_BOOL(mods, true, "Game", "Patches",
                 "The mod packages in ADDON_DATA the mod list enables (the launcher's Mods tab).", sbx::kRestart);

namespace packages {

namespace {

std::once_flag g_once;
launcher::mods::ModSet g_set;

std::mutex g_fingerprint_mutex;
uint64_t g_tables_hash = 0, g_archive_hash = 0;
bool g_have_tables = false, g_have_archive = false;
// The stock + PATCH_DATA baseline's halves: the gameplay tables as the
// installed table files have them (no package's patches) and PATCH_DATA's
// gameplay files alone. The table files before the packages' patches, kept
// when a package patches a gameplay table (their hash is made then).
uint64_t g_baseline_tables = 0, g_baseline_archive = 0;
bool g_packages_patch_gameplay = false;
std::vector<std::string> g_base_texts;

// The gameplay tables' bytes as the fingerprint hashes them: each table's
// name, its rows and its added rows but the car registry's (those change
// addon cars only, which never rank). An engine table's rows are its block's.
uint64_t HashTables(const std::vector<launcher::TableSchema>& schema, const launcher::ImageMap& map,
                    const launcher::TableExtensionArea* extensions, size_t* count, size_t* bytes) {
  std::vector<uint8_t> all;
  size_t tables = 0;
  for (const launcher::TableSchema& t : schema) {
    std::vector<uint8_t> rows;
    if (!t.gameplay || (!t.engine && !launcher::ReadTableBytes(t, launcher::kImageBuild, map, rows))) {
      continue;
    }
    all.insert(all.end(), t.name.begin(), t.name.end());
    all.push_back(0);
    all.insert(all.end(), rows.begin(), rows.end());
    for (const launcher::TableExtension& e : extensions ? extensions->blocks : std::vector<launcher::TableExtension>{}) {
      if (e.table == t.name) {
        const size_t mine = size_t(game::car_registry::RowsIn(t.name)) * t.stride;
        all.insert(all.end(), e.bytes.begin(), e.bytes.end() - std::min(mine, e.bytes.size()));
      }
    }
    ++tables;
  }
  if (count) *count = tables;
  if (bytes) *bytes = all.size();
  return base::Hash64(all.data(), all.size());
}

std::filesystem::path ModListFile() {
  const std::filesystem::path& given = sbx::launch::Get().mod_list;
  if (!given.empty()) {
    return given;
  }
  return settings_file::Path().parent_path() / launcher::mods::kListFile;
}

void Load(const std::filesystem::path& assets) {
  const std::filesystem::path addon_data = sbx::launch::LayerParent(assets, "ADDON_DATA") / "ADDON_DATA";
  std::vector<launcher::mods::Package> found = launcher::mods::FindPackages(addon_data);
  if (!SBX_GET(mods)) {
    if (!found.empty()) {
      SBX_LOG_INFO("packages: --mods is off: none of the {} packages in ADDON_DATA load", found.size());
    }
    return;
  }
  const std::filesystem::path list_file = ModListFile();
  std::vector<launcher::mods::ListEntry> list;
  std::string error;
  if (!launcher::mods::ReadModList(list_file, list, error)) {
    SBX_LOG_ERROR("packages: {}; no package loads", error);
    list.clear();
  }
  // The tables the patches are checked against.
  std::vector<launcher::TableSchema> schema;
  launcher::mods::TableContext tables;
  if (launcher::ReadTableSchema(sbx::tables::SchemaFile(assets), schema, error)) {
    tables.schema = &schema;
    tables.tables_folder = sbx::tables::TablesFolder(assets);
  }
  g_set = launcher::mods::Resolve(std::move(found), list, tables);
  game::car_registry::Build(g_set);
  game::part_catalog::Build(g_set);
  if (g_set.packages.empty()) {
    return;
  }
  SBX_LOG_INFO("packages: {} in ADDON_DATA, {} load (mod list {})", g_set.packages.size(), g_set.order.size(),
               launcher::Utf8(list_file));
  for (const std::string& line : launcher::mods::Report(g_set)) {
    if (line.starts_with("   error") || line.starts_with("conflict") || line.starts_with("not loaded") ||
        line.starts_with("disabled (broken)") || line.starts_with(launcher::mods::kListFile)) {
      SBX_LOG_WARN("packages: {}", line);
    } else {
      SBX_LOG_INFO("packages: {}", line);
    }
  }
}

std::string Hex16(uint64_t v) {
  char text[20];
  std::snprintf(text, sizeof(text), "%016llX", static_cast<unsigned long long>(v));
  return text;
}

void LogFingerprint() {
  if (g_have_tables && g_have_archive) {
    const uint64_t parts = game::part_catalog::StockChangesHash();
    const uint64_t halves[3] = {g_tables_hash, g_archive_hash, parts};
    SBX_LOG_INFO("packages: gameplay fingerprint {} (tables {}, archive {}, stock part changes {})",
                 Hex16(base::Hash64(halves, parts ? sizeof(halves) : 2 * sizeof(uint64_t))), Hex16(g_tables_hash),
                 Hex16(g_archive_hash), Hex16(parts));
  }
}

}  // namespace

const launcher::mods::ModSet& Prepare(const std::filesystem::path& assets) {
  std::call_once(g_once, [&] { Load(assets); });
  return g_set;
}

void PatchTables(const std::filesystem::path& assets, const std::vector<launcher::TableSchema>& schema,
                 std::vector<std::string>& texts, const launcher::ImageMap& map, bool log) {
  const launcher::mods::ModSet& set = Prepare(assets);
  // Each table's patches, in load order, then the addon cars' rows (the
  // registry reads them as the tables' last rows).
  std::map<std::string, std::vector<const launcher::TablePatch*>> by_table;
  for (size_t index : set.order) {
    for (const launcher::TablePatch& patch : set.packages[index].table_patches) {
      by_table[patch.table].push_back(&patch);
    }
  }
  bool gameplay = false;
  for (const launcher::TableSchema& t : schema) {
    gameplay = gameplay || (t.gameplay && by_table.count(t.name));
  }
  {
    std::lock_guard lock(g_fingerprint_mutex);
    g_packages_patch_gameplay = gameplay;
    g_base_texts.clear();
    if (gameplay) {
      g_base_texts = texts;
    }
  }
  const std::vector<launcher::TablePatch> car_rows = game::car_registry::TablePatches(schema);
  for (const launcher::TablePatch& patch : car_rows) {
    by_table[patch.table].push_back(&patch);
  }
  for (size_t i = 0; i < schema.size() && !by_table.empty(); ++i) {
    const launcher::TableSchema& t = schema[i];
    const auto it = by_table.find(t.name);
    if (it == by_table.end()) {
      continue;
    }
    std::string base = texts[i];
    if (base.empty()) {
      // No file (the image's values, or an engine table's stock rows): the
      // base is those bytes.
      std::vector<uint8_t> bytes;
      if (!launcher::ReadTableBytes(t, launcher::kImageBuild, map, bytes)) {
        if (log) {
          SBX_LOG_ERROR("packages: table {} isn't in the image; its patches aren't applied", t.name);
        }
        continue;
      }
      base = launcher::WriteTable(t, launcher::kImageBuild, t.Address(launcher::kImageBuild), bytes);
      std::lock_guard lock(g_fingerprint_mutex);
      if (!g_base_texts.empty()) {
        g_base_texts[i] = base;  // the baseline loads it too
      }
    }
    std::string merged, error;
    std::vector<launcher::TableConflict> conflicts;  // Prepare's report lists them
    std::vector<std::string> problems;
    if (!launcher::MergeTablePatches(t, base, it->second, merged, conflicts, problems, error)) {
      if (log) {
        SBX_LOG_ERROR("packages: table {}: {}; its patches aren't applied", t.name, error);
      }
      continue;
    }
    if (log) {
      for (const std::string& p : problems) {
        SBX_LOG_WARN("packages: {}", p);
      }
      SBX_LOG_INFO("packages: table {}: {} patches merged", t.name, it->second.size());
    }
    texts[i] = std::move(merged);
  }
}

void HashGameplayTables(const std::vector<launcher::TableSchema>& schema, const launcher::ImageMap& map,
                        const launcher::TableExtensionArea& extensions) {
  {
    std::lock_guard lock(g_fingerprint_mutex);
    if (g_have_tables) {
      return;  // the image is mapped once or twice: the same bytes
    }
  }
  size_t count = 0, bytes = 0;
  const uint64_t hash = HashTables(schema, map, &extensions, &count, &bytes);
  // The baseline: the same with no package's patches. Only when a package
  // patches a gameplay table is it different: the table files loaded again,
  // without the patches, over a copy of the image.
  uint64_t baseline = hash;
  std::vector<std::string> base_texts;
  {
    std::lock_guard lock(g_fingerprint_mutex);
    base_texts = std::move(g_base_texts);
    g_base_texts.clear();
  }
  if (!base_texts.empty()) {
    launcher::ImageMap copy = map;
    launcher::TableExtensionArea area{extensions.address, extensions.size, {}};
    launcher::LoadTables(schema, launcher::kImageBuild, base_texts, copy, &area);
    baseline = HashTables(schema, copy, &area, nullptr, nullptr);
  }
  std::lock_guard lock(g_fingerprint_mutex);
  g_tables_hash = hash;
  g_baseline_tables = baseline;
  g_have_tables = true;
  SBX_LOG_INFO("packages: {} gameplay tables hashed ({} bytes){}", count, bytes,
               hash == baseline ? "" : "; a package changes them (the leaderboards don't rank)");
  LogFingerprint();
}

void HashGameplayArchive(const std::filesystem::path& data_root, const std::vector<overlay::File>& files) {
  // The expected hashes (STOCK_HASHES.tsv beside TABLES.xml: the disc's and
  // SBX's fixes) and DATA's unpacked files as the launcher left them.
  std::map<uint32_t, std::vector<uint64_t>> expected;
  std::string error;
  const std::filesystem::path expected_file =
      sbx::tables::SchemaFile(data_root).parent_path() / launcher::PathFromUtf8(launcher::loose::kStockHashesFile);
  if (!launcher::loose::ReadStockHashes(expected_file, expected, error)) {
    SBX_LOG_ERROR("packages: {}; the gameplay baseline is PATCH_DATA's files", error);
  }
  std::map<uint32_t, launcher::loose::Listed> unpacked;
  for (const bool crs : {false, true}) {
    std::vector<launcher::loose::Listed> list;
    const std::filesystem::path list_file =
        launcher::loose::LooseFolder(data_root, crs) / launcher::PathFromUtf8(launcher::loose::kListFile);
    std::error_code ec;
    if (std::filesystem::is_regular_file(list_file, ec) && launcher::loose::ReadList(list_file, list, error)) {
      for (launcher::loose::Listed& l : list) {
        unpacked.emplace(l.id, std::move(l));
      }
    }
  }
  auto is_expected = [&](uint32_t id, uint64_t hash) {
    const auto it = expected.find(id);
    return it != expected.end() && std::find(it->second.begin(), it->second.end(), hash) != it->second.end();
  };
  // A file the baseline expects isn't counted (the packed archives' bytes
  // aren't either, so a loose install and a packed one hash the same). With
  // no expected list, PATCH_DATA's files are the baseline, counted.
  std::vector<uint64_t> words, baseline;
  size_t count = 0, stock = 0;
  for (const overlay::File& f : files) {
    // A new file goes by its key: its id depends on the other packages.
    const new_content::AssetIds::Entry* added = new_content::Assets().Find(f.id);
    if (added ? !added->gameplay : !launcher::mods::GameplayArchiveId(f.id)) {
      continue;
    }
    const std::filesystem::path on_disk = overlay::OnDisk(data_root, f.path);
    uint64_t hash = 0;
    const launcher::loose::Listed* listed =
        f.source == "DATA" ? launcher::loose::Unchanged(unpacked, f.id, on_disk) : nullptr;
    if (listed) {
      hash = listed->hash;
    } else {
      std::ifstream in(on_disk, std::ios::binary);
      const std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      hash = in.is_open() ? base::Hash64(bytes.data(), bytes.size()) : base::Hash64(f.path.data(), f.path.size());
    }
    if (!added) {
      const auto stock_file = unpacked.find(f.id);
      const bool unpacked_stock = f.source == "DATA" && stock_file != unpacked.end() && stock_file->second.hash == hash;
      // An unpacked stock file the list doesn't name is stock by LOOSE.tsv.
      if (is_expected(f.id, hash) || (unpacked_stock && !expected.count(f.id))) {
        ++stock;
        continue;
      }
    }
    const uint64_t key = added ? base::Hash64(added->key.data(), added->key.size()) : f.id;
    words.push_back(key);
    words.push_back(hash);
    if (!added && f.source == "PATCH_DATA" && expected.empty()) {
      baseline.push_back(key);
      baseline.push_back(hash);
    }
    ++count;
  }
  std::lock_guard lock(g_fingerprint_mutex);
  g_archive_hash = base::Hash64(words.data(), words.size() * sizeof(uint64_t));
  g_baseline_archive = base::Hash64(baseline.data(), baseline.size() * sizeof(uint64_t));
  g_have_archive = true;
  SBX_LOG_INFO("packages: {} gameplay archive files counted, {} as the baseline expects ({}){}", count, stock,
               expected.empty() ? "no STOCK_HASHES.tsv: PATCH_DATA's are the baseline" : "STOCK_HASHES.tsv",
               g_archive_hash == g_baseline_archive ? "" : "; they differ from it (the leaderboards don't rank)");
  LogFingerprint();
}

bool GameplayBaseline() {
  if (!SBX_GET(patches)) {
    return false;  // SBX's patched specs are the baseline
  }
  std::lock_guard lock(g_fingerprint_mutex);
  return g_have_tables && g_have_archive && g_tables_hash == g_baseline_tables && g_archive_hash == g_baseline_archive &&
         game::part_catalog::StockChangesHash() == 0;
}

std::filesystem::path ParkedListFile() { return ModListFile().parent_path() / launcher::parts::kParkedFile; }

std::filesystem::path ForgetListFile() { return ModListFile().parent_path() / launcher::parts::kForgetFile; }

uint64_t GameplayFingerprint() {
  std::lock_guard lock(g_fingerprint_mutex);
  if (!g_have_tables || !g_have_archive) {
    return 0;
  }
  // The per-car stock part changes (<Stock> in a package's PARTS.xml) count when there are any.
  const uint64_t parts = game::part_catalog::StockChangesHash();
  const uint64_t halves[3] = {g_tables_hash, g_archive_hash, parts};
  return base::Hash64(halves, parts ? sizeof(halves) : 2 * sizeof(uint64_t));
}

}  // namespace packages
