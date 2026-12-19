// The tables from the install over the image map (see tables.h).

#include "system/tables.h"

#include "base/launch.h"
#include "base/log.h"
#include "base/settings.h"
#include "launcher/game_data.h"
#include "launcher/paths.h"
#include "launcher/table_dump.h"
#include "launcher/xml.h"

#include <atomic>
#include <string>
#include <system_error>
#include <vector>

SBX_SETTING_BOOL(sbx_tables, true, "Overrides", "System",
                 "The game's tables from the install (ASSETS/TABLES/SBX): edited tables change the game",
                 sbx::kRestart);

namespace sbx::tables {
namespace {

// The schema ships next to the engine, in the game folder.
std::filesystem::path SchemaFile(const std::filesystem::path& assets) {
  const std::filesystem::path& root = sbx::launch::Get().game_root;
  return (root.empty() ? assets.parent_path() : root) / "TABLES.xml";
}

}  // namespace

void ApplyTo(launcher::ImageMap& map, const std::filesystem::path& assets) {
  // The image is mapped once or twice (the image map copy, then SBX's memory):
  // the same result each time, logged once.
  static std::atomic<bool> logged{false};
  const bool log = !logged.exchange(true);
  if (!SBX_GET(sbx_tables)) {
    if (log) {
      SBX_LOG_INFO("tables: sbx_tables is off: the image's own values");
    }
    return;
  }
  const std::filesystem::path folder = assets / launcher::PathFromUtf8(launcher::kImageTablesFolder);
  std::error_code ec;
  if (!std::filesystem::is_directory(folder, ec)) {
    if (log) {
      SBX_LOG_WARN("tables: no {}: the image's own values (run sbx --dump-tables)", folder.string());
    }
    return;
  }
  std::vector<launcher::TableSchema> schema;
  std::string error;
  const std::filesystem::path schema_file = SchemaFile(assets);
  if (!launcher::ReadTableSchema(schema_file, schema, error)) {
    if (log) {
      SBX_LOG_WARN("tables: {}: the image's own values",
                   error.empty() ? "no " + schema_file.string() : error);
    }
    return;
  }
  size_t loaded = 0;
  std::vector<std::string> missing, failed, edited;
  for (const launcher::TableSchema& table : schema) {
    const uint32_t address = table.Address(launcher::kImageBuild);
    if (address == 0) {
      continue;
    }
    std::vector<uint8_t> image(table.Bytes());
    if (!launcher::ReadImageBytes(map, address, image)) {
      failed.push_back(table.name);
      if (log) {
        SBX_LOG_ERROR("tables: {} ({:08X}, {} bytes) isn't in the image's sections", table.name, address,
                      image.size());
      }
      continue;
    }
    const std::filesystem::path file = folder / launcher::PathFromUtf8(table.name + ".xml");
    std::string text;
    if (!launcher::xml::ReadFile(file, text)) {
      missing.push_back(table.name);
      continue;
    }
    std::vector<uint8_t> bytes = image;
    if (!launcher::ReadTable(table, text, bytes, error)) {
      failed.push_back(table.name);
      if (log) {
        SBX_LOG_ERROR("tables: {}: {}: the image's values kept", file.string(), error);
      }
      continue;
    }
    launcher::WriteImageBytes(map, address, bytes);
    ++loaded;
    size_t changed = 0;
    for (size_t i = 0; i < bytes.size(); ++i) {
      changed += bytes[i] != image[i];
    }
    if (changed != 0) {
      edited.push_back(table.name);
      if (log) {
        SBX_LOG_INFO("tables: {} at {:08X}: {} bytes differ from the image's", table.name, address, changed);
      }
    }
  }
  if (!log) {
    return;
  }
  auto names = [](const std::vector<std::string>& list) {
    std::string text;
    for (const std::string& name : list) {
      text += (text.empty() ? "" : ", ") + name;
    }
    return text;
  };
  SBX_LOG_INFO("tables: {} of {} loaded from {} ({} edited{}{})", loaded, schema.size(), folder.string(),
               edited.size(), edited.empty() ? "" : ": ", names(edited));
  if (!missing.empty()) {
    SBX_LOG_WARN("tables: not installed, the image's values used: {} (run sbx --dump-tables)", names(missing));
  }
  if (!failed.empty()) {
    SBX_LOG_WARN("tables: left out: {}", names(failed));
  }
}

}  // namespace sbx::tables
