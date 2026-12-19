#include "game/tables.h"

#include "hooks/toc_xml.h"
#include "base/log.h"


#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <system_error>

namespace game::tables {

namespace {

std::filesystem::path g_root;
std::mutex g_mutex;
std::map<std::string, std::unique_ptr<Table>, std::less<>> g_tables;

int Hex(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  return -1;
}

}  // namespace

double Table::Number(size_t row, std::string_view column, size_t index) const {
  if (row >= rows.size()) {
    return 0;
  }
  for (size_t c = 0; c < columns.size(); ++c) {
    if (columns[c] != column) {
      continue;
    }
    std::istringstream in(rows[row][c]);
    double value = 0;
    for (size_t i = 0; i <= index; ++i) {
      if (!(in >> value)) {
        return 0;
      }
    }
    return value;
  }
  return 0;
}

bool Parse(const std::string& text, Table& table, std::string& error) {
  const size_t head = text.find("<Table");
  if (head == std::string::npos) {
    error = "no <Table>";
    return false;
  }
  const std::string element = text.substr(head, text.find('>', head) - head);
  table.name = toc_xml::Attribute(element, "Name");
  table.build = toc_xml::Attribute(element, "Build");
  for (size_t at = head; (at = text.find("<Bytes>", at)) != std::string::npos;) {
    at += 7;
    const size_t end = text.find("</Bytes>", at);
    if (end == std::string::npos || (end - at) % 2) {
      error = "a <Bytes> line doesn't read";
      return false;
    }
    for (size_t i = at; i < end; i += 2) {
      const int hi = Hex(text[i]), lo = Hex(text[i + 1]);
      if (hi < 0 || lo < 0) {
        error = "a <Bytes> line doesn't read";
        return false;
      }
      table.bytes.push_back(uint8_t(hi << 4 | lo));
    }
  }
  for (size_t at = head; (at = text.find("<Row", at)) != std::string::npos; ++at) {
    const std::string row = text.substr(at, text.find('>', at) - at);
    if (table.columns.empty()) {
      // The first row names the columns, in order.
      for (size_t p = 4; (p = row.find("=\"", p)) != std::string::npos; p += 2) {
        size_t s = row.rfind(' ', p);
        table.columns.push_back(row.substr(s + 1, p - s - 1));
      }
    }
    std::vector<std::string> values;
    for (const std::string& c : table.columns) {
      values.push_back(toc_xml::Attribute(row, c));
    }
    table.rows.push_back(std::move(values));
  }
  return true;
}

void SetRoot(const std::filesystem::path& assets) {
  std::lock_guard lock(g_mutex);
  g_root = assets / "TABLES";
  g_tables.clear();
}

const Table* Find(std::string_view name) {
  std::lock_guard lock(g_mutex);
  if (auto it = g_tables.find(name); it != g_tables.end()) {
    return it->second.get();
  }
  std::unique_ptr<Table> table;
  std::error_code ec;
  for (const char* prefix : {"SBX", "ITC"}) {
    const auto file = g_root / prefix / (std::string(name) + ".xml");
    if (!std::filesystem::exists(file, ec)) {
      continue;
    }
    table = std::make_unique<Table>();
    std::string error;
    if (!Parse(toc_xml::Read(file), *table, error)) {
      SBX_LOG_ERROR("tables: {}: {}", file.string(), error);
      table.reset();
    }
    break;
  }
  if (!table) {
    SBX_LOG_ERROR("tables: {} isn't installed (run the launcher's install or repair)", name);
  }
  const Table* found = table.get();
  g_tables.emplace(std::string(name), std::move(table));
  return found;
}

}  // namespace game::tables
