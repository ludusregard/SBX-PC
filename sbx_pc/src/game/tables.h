// The tables the launcher dumps from the player's executable at install time
// (ASSETS\TABLES\<SBX|ITC>\<name>.xml, schema in TABLES.xml). Native code reads
// a table here once its readers are all native; nothing from the executable is
// compiled into SBX. SBX's dump is used when installed, else ITC's.

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace game::tables {

struct Table {
  std::string name;
  std::string build;            // "sbx" or "itc"
  std::vector<uint8_t> bytes;   // a raw table: the image's bytes (big-endian)
  std::vector<std::string> columns;            // a typed table: its fields
  std::vector<std::vector<std::string>> rows;  // values as written ("1 2" for a field with a count)

  bool typed() const { return !columns.empty(); }
  // A typed table's value; 0 when the row or column doesn't exist.
  double Number(size_t row, std::string_view column, size_t index = 0) const;
};

// Where the dumps are: <assets>\TABLES (set at boot, like the archive's root).
void SetRoot(const std::filesystem::path& assets);

// The table, read on first use; null (logged once) when it isn't installed.
const Table* Find(std::string_view name);

// Parses one dumped table's text (exposed for the tests).
bool Parse(const std::string& text, Table& table, std::string& error);

}  // namespace game::tables
