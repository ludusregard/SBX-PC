// The tables from the install and the image's sources (see tables.h).

#include "system/tables.h"

#include "base/launch.h"
#include "base/log.h"
#include "base/settings.h"
#include "game/car_registry.h"
#include "hooks/packages.h"
#include "launcher/engine_tables.h"
#include "launcher/game_data.h"
#include "launcher/paths.h"
#include "launcher/table_dump.h"
#include "launcher/xml.h"
#include "system/content_arena.h"
#include "system/image_layout.h"

#include <algorithm>
#include <atomic>
#include <format>
#include <map>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>

SBX_SETTING_STRING(sbx_image_source, "image", "Overrides", "System",
                   "Where the game's image data comes from: image (SBX.image and the tables over it) or "
                   "tables (SBX's layout and the table files only).",
                   sbx::kRestart);

namespace sbx::tables {
namespace {

// The first 20 names, and how many more (the schema has thousands of tables).
std::string Names(const std::vector<std::string>& list) {
  constexpr size_t kMost = 20;
  std::string text;
  for (size_t i = 0; i < list.size() && i < kMost; ++i) {
    text += (i ? ", " : "") + list[i];
  }
  if (list.size() > kMost) {
    text += std::format(" and {} more", list.size() - kMost);
  }
  return text;
}

// Each table's file text ("" when there's none), and the tables without one.
// An engine table without one reads as its stock rows (not missing).
std::vector<std::string> ReadTexts(const std::vector<launcher::TableSchema>& schema,
                                   const std::filesystem::path& folder, std::vector<std::string>& missing) {
  std::vector<std::string> texts(schema.size());
  for (size_t i = 0; i < schema.size(); ++i) {
    const std::filesystem::path file = folder / launcher::PathFromUtf8(schema[i].name + ".xml");
    if (schema[i].engine) {
      std::error_code ec;
      if (std::filesystem::exists(file, ec) && !launcher::xml::ReadFile(file, texts[i])) {
        texts[i].clear();
      }
      continue;
    }
    if (schema[i].Address(launcher::kImageBuild) == 0) {
      continue;
    }
    if (!launcher::xml::ReadFile(file, texts[i]) || texts[i].empty()) {
      texts[i].clear();
      missing.push_back(schema[i].name);
    }
  }
  return texts;
}

// Which image bytes a source wrote, for the coverage log.
class Written {
 public:
  explicit Written(uint32_t base, uint32_t size) : base_(base), bits_(size, false) {}
  void Mark(uint32_t address, size_t size) {
    for (size_t i = 0; i < size && address - base_ + i < bits_.size(); ++i) {
      bits_[address - base_ + i] = true;
    }
  }
  size_t Count(uint32_t address, uint32_t size) const {
    size_t n = 0;
    for (uint32_t i = 0; i < size && address - base_ + i < bits_.size(); ++i) {
      n += bits_[address - base_ + i];
    }
    return n;
  }

 private:
  uint32_t base_;
  std::vector<bool> bits_;
};

bool PutWords(launcher::ImageMap& map, uint32_t address, const uint32_t* words, size_t count) {
  std::vector<uint8_t> bytes(count * 4);
  for (size_t i = 0; i < count; ++i) {
    for (int k = 0; k < 4; ++k) {
      bytes[i * 4 + k] = uint8_t(words[i] >> (24 - 8 * k));
    }
  }
  return launcher::WriteImageBytes(map, address, bytes);
}

std::mutex g_places_mutex;
std::map<std::string, TablePlace, std::less<>> g_places;

// The growable tables' and the engine tables' places, and their blocks for
// the content arena. An engine table the schema doesn't have (or that didn't
// load) gets its stock rows after the rest: its readers have no other rows.
void Publish(const std::vector<launcher::TableSchema>& schema, launcher::TableExtensionArea area, bool log) {
  std::vector<content_arena::Block> blocks;
  std::lock_guard lock(g_places_mutex);
  uint32_t used = content_arena::kBase;
  for (const launcher::TableExtension& e : area.blocks) {
    used = std::max(used, (e.address + uint32_t(e.bytes.size()) + 15) / 16 * 16);
  }
  for (const launcher::EngineTable& stock : launcher::EngineTables()) {
    const bool loaded = std::any_of(area.blocks.begin(), area.blocks.end(),
                                    [&](const launcher::TableExtension& e) { return e.table == stock.name; });
    if (!loaded) {
      launcher::TableExtension block{std::string(stock.name), used, 0, stock.count, stock.stock()};
      used += (uint32_t(block.bytes.size()) + 15) / 16 * 16;
      area.blocks.push_back(std::move(block));
      if (log) {
        SBX_LOG_WARN("tables: {}: not in TABLES.xml or not loaded; SBX's stock rows are used", stock.name);
      }
    }
  }
  for (const launcher::TableSchema& t : schema) {
    if (!t.grow || t.strings() || t.engine) {
      continue;
    }
    TablePlace& place = g_places[t.name];
    place = {t.Address(launcher::kImageBuild), t.count, t.stride, t.split, t.fallback, t.fallback_past, 0, 0};
    for (const launcher::TableExtension& e : area.blocks) {
      if (e.table == t.name) {
        place.extension = e.address;
        place.added = e.added;
      }
    }
  }
  // An engine table's rows are all in its block: the stock ones, then the
  // added ones.
  for (const launcher::EngineTable& stock : launcher::EngineTables()) {
    const launcher::TableSchema* t = nullptr;
    for (const launcher::TableSchema& s : schema) {
      t = s.engine && s.name == stock.name ? &s : t;
    }
    for (const launcher::TableExtension& e : area.blocks) {
      if (e.table == stock.name) {
        g_places[e.table] = {e.address, e.stock, stock.stride, 0, t ? t->fallback : 0, false,
                             e.added ? e.address + e.stock * stock.stride : 0, e.added};
      }
    }
  }
  for (const launcher::TableExtension& e : area.blocks) {
    blocks.push_back({e.address, e.bytes});
    used = std::max(used, e.address + uint32_t(e.bytes.size()));
    if (log && e.stock == 0) {
      SBX_LOG_INFO("tables: {}: {} added rows at {:08X} ({} bytes)", e.table, e.added, e.address, e.bytes.size());
    }
  }
  // The car registry's block (addon specs, the save's and a replay's copies)
  // at the arena's end, filled in once the game runs.
  if (const uint32_t bytes = game::car_registry::ArenaBytes()) {
    const uint32_t address = (content_arena::kBase + content_arena::kSize - bytes) / 0x1000 * 0x1000;
    if (address < used) {
      game::car_registry::SetArenaAddress(0);
      if (log) {
        SBX_LOG_ERROR("tables: the content arena has no room for the addon cars ({} bytes)", bytes);
      }
    } else {
      blocks.push_back({address, std::vector<uint8_t>(bytes, 0)});
      game::car_registry::SetArenaAddress(address);
    }
  }
  content_arena::SetBlocks(std::move(blocks));
}

launcher::TableExtensionArea ArenaArea() { return {content_arena::kBase, content_arena::kSize, {}}; }

// What of the extents the game reads (image_layout's list) the sources wrote.
void LogCoverage(const Written& written) {
  namespace layout = sbx::image_layout;
  size_t whole = 0, partly = 0, none = 0, total = 0, unwritten = 0;
  std::vector<const layout::Extent*> empty;
  for (size_t i = 0; i < layout::kExtentCount; ++i) {
    const layout::Extent& e = layout::kExtents[i];
    const size_t n = written.Count(e.address, e.size);
    total += e.size;
    unwritten += e.size - n;
    if (n == e.size) {
      ++whole;
    } else if (n == 0) {
      ++none;
      empty.push_back(&e);
    } else {
      ++partly;
    }
  }
  SBX_LOG_INFO("image: the game reads {} extents ({} bytes): {} written whole, {} partly, {} not at all; {} "
               "bytes no source writes are zeros (tools/derex/image_coverage.py checks them against an "
               "image)",
               layout::kExtentCount, total, whole, partly, none, unwritten);
  std::sort(empty.begin(), empty.end(), [](auto* a, auto* b) { return a->size > b->size; });
  std::string largest;
  for (size_t i = 0; i < empty.size() && i < 10; ++i) {
    largest += std::format("{}{} ({:08X}, {})", i ? ", " : "", empty[i]->name, empty[i]->address, empty[i]->size);
  }
  if (!largest.empty()) {
    SBX_LOG_INFO("image: the largest extents no source writes: {}", largest);
  }
}

}  // namespace

bool FromTables() { return SBX_GET(sbx_image_source) == "tables"; }

// The schema ships next to the engine, in the game folder.
std::filesystem::path SchemaFile(const std::filesystem::path& assets) {
  const std::filesystem::path& root = sbx::launch::Get().game_root;
  return (root.empty() ? assets.parent_path() : root) / "TABLES.xml";
}

std::filesystem::path TablesFolder(const std::filesystem::path& assets) {
  return assets / launcher::PathFromUtf8(launcher::kImageTablesFolder);
}

void ApplyTo(launcher::ImageMap& map, const std::filesystem::path& assets) {
  // The image is mapped once or twice (the image map copy, then SBX's memory):
  // the same result each time, logged once.
  static std::atomic<bool> logged{false};
  const bool log = !logged.exchange(true);
  const std::filesystem::path folder = TablesFolder(assets);
  std::error_code ec;
  if (!std::filesystem::is_directory(folder, ec) && log) {
    SBX_LOG_WARN("tables: no {}: the image's own values (run sbx --dump-tables)", folder.string());
  }
  std::vector<launcher::TableSchema> schema;
  std::string error;
  const std::filesystem::path schema_file = SchemaFile(assets);
  if (!launcher::ReadTableSchema(schema_file, schema, error)) {
    if (log) {
      SBX_LOG_WARN("tables: {}: the image's own values",
                   error.empty() ? "no " + schema_file.string() : error);
    }
    Publish({}, ArenaArea(), log);
    return;
  }
  std::vector<std::string> missing, failed, edited;
  std::vector<std::string> texts = ReadTexts(schema, folder, missing);
  packages::PatchTables(assets, schema, texts, map, log);
  launcher::TableExtensionArea area = ArenaArea();
  const std::vector<launcher::TableLoad> loads =
      launcher::LoadTables(schema, launcher::kImageBuild, texts, map, &area);
  Publish(schema, area, log);
  packages::HashGameplayTables(schema, map, area);
  size_t loaded = 0;
  for (size_t i = 0; i < schema.size(); ++i) {
    const launcher::TableLoad& load = loads[i];
    loaded += load.loaded;
    if (!load.error.empty()) {
      failed.push_back(schema[i].name);
      if (log) {
        SBX_LOG_ERROR("tables: {}: {}: the image's values kept", schema[i].name, load.error);
      }
    } else if (load.changed != 0) {
      edited.push_back(schema[i].name);
      if (log && schema[i].engine) {
        SBX_LOG_INFO("tables: {} (SBX's own): {} bytes differ from its stock rows", schema[i].name, load.changed);
      } else if (log) {
        SBX_LOG_INFO("tables: {} at {:08X}: {} bytes differ from the image's", schema[i].name,
                     schema[i].Address(launcher::kImageBuild), load.changed);
      }
    }
  }
  if (!log) {
    return;
  }
  SBX_LOG_INFO("tables: {} of {} loaded from {} ({} edited{}{})", loaded, schema.size(), folder.string(),
               edited.size(), edited.empty() ? "" : ": ", Names(edited));
  if (!missing.empty()) {
    SBX_LOG_WARN("tables: not installed, the image's values used: {} (run sbx --dump-tables)", Names(missing));
  }
  if (!failed.empty()) {
    SBX_LOG_WARN("tables: left out: {}", Names(failed));
  }
}

bool BuildImage(launcher::ImageMap& map, const std::filesystem::path& assets) {
  namespace layout = sbx::image_layout;
  map = {};
  map.base = layout::kImageBase;
  map.image_size = layout::kImageSize;
  map.entry = layout::kEntryPoint;
  map.stack_size = layout::kStackSize;
  for (size_t i = 0; i < layout::kSectionCount; ++i) {
    const layout::Section& s = layout::kSections[i];
    map.sections.push_back({s.name, s.start, s.size, s.writable, {}});
  }
  for (size_t i = 0; i < layout::kFieldCount; ++i) {
    const layout::Field& f = layout::kFields[i];
    map.fields.push_back({f.key, std::vector<uint8_t>(f.bytes, f.bytes + f.size)});
  }
  Written written(map.base, map.image_size);
  // The import slots hold their records, as the loader leaves them.
  for (size_t i = 0; i < layout::kImportCount; ++i) {
    const layout::Import& import = layout::kImports[i];
    map.imports.push_back({import.library, import.slot, import.thunk, import.record});
    if (!PutWords(map, import.slot, &import.record, 1)) {
      SBX_LOG_ERROR("image: the import slot {:08X} isn't in the image's sections", import.slot);
      return false;
    }
    written.Mark(import.slot, 4);
  }
  size_t words = 0;
  for (size_t i = 0; i < layout::kWordsCount; ++i) {
    const layout::Words& run = layout::kWords[i];
    if (!PutWords(map, run.address, run.words, run.count)) {
      SBX_LOG_ERROR("image: the address constants at {:08X} aren't in the image's sections", run.address);
      return false;
    }
    written.Mark(run.address, run.count * 4);
    words += run.count;
  }

  // Every table the schema lists, over the rest.
  const std::filesystem::path folder = TablesFolder(assets);
  const std::filesystem::path schema_file = SchemaFile(assets);
  std::vector<launcher::TableSchema> schema;
  std::string error;
  if (!launcher::ReadTableSchema(schema_file, schema, error)) {
    SBX_LOG_ERROR("image: sbx_image_source is tables and {}; the game can't start without it",
                  error.empty() ? "there's no " + schema_file.string() : error);
    return false;
  }
  std::vector<std::string> missing, failed;
  std::vector<std::string> texts = ReadTexts(schema, folder, missing);
  if (!missing.empty()) {
    SBX_LOG_ERROR("image: sbx_image_source is tables and {} of {} tables aren't in {}: {}. Run sbx "
                  "--dump-tables (or set sbx_image_source = image).",
                  missing.size(), schema.size(), folder.string(), Names(missing));
    return false;
  }
  packages::PatchTables(assets, schema, texts, map, true);
  launcher::TableExtensionArea area = ArenaArea();
  const std::vector<launcher::TableLoad> loads =
      launcher::LoadTables(schema, launcher::kImageBuild, texts, map, &area);
  Publish(schema, area, true);
  size_t table_bytes = 0;
  for (size_t i = 0; i < schema.size(); ++i) {
    if (!loads[i].error.empty()) {
      SBX_LOG_ERROR("image: table {}: {}", schema[i].name, loads[i].error);
      failed.push_back(schema[i].name);
      continue;
    }
    for (const launcher::TableSpan& s : schema[i].WrittenSpans(launcher::kImageBuild)) {
      written.Mark(s.address, s.size);
      table_bytes += s.size;
    }
  }
  if (!failed.empty()) {
    SBX_LOG_ERROR("image: sbx_image_source is tables and these tables don't read: {}. Fix or dump them again "
                  "(sbx --dump-tables).",
                  Names(failed));
    return false;
  }
  packages::HashGameplayTables(schema, map, area);
  SBX_LOG_INFO("image: made from SBX's sources: {} sections, {} import slots, {} address constants, {} tables "
               "({} bytes) from {}",
               map.sections.size(), map.imports.size(), words, schema.size(), table_bytes, folder.string());
  LogCoverage(written);
  return true;
}

const TablePlace* FindPlace(std::string_view name) {
  std::lock_guard lock(g_places_mutex);
  const auto it = g_places.find(name);
  return it == g_places.end() ? nullptr : &it->second;
}

}  // namespace sbx::tables
