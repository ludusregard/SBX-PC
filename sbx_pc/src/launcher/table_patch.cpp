// Table patches in mod packages (see table_patch.h).

#include "launcher/table_patch.h"

#include "launcher/xml.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <map>
#include <optional>

namespace launcher {

namespace {

std::optional<uint32_t> Index(const std::string& text) {
  uint32_t n = 0;
  const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), n);
  if (text.empty() || ec != std::errc() || end != text.data() + text.size()) {
    return std::nullopt;
  }
  return n;
}

// The attribute names of an element's head, in order.
std::vector<std::string> AttributeNames(const std::string& head) {
  std::vector<std::string> names;
  for (size_t p = 0; (p = head.find("=\"", p)) != std::string::npos;) {
    size_t start = p;
    while (start > 0 && !std::isspace(static_cast<unsigned char>(head[start - 1]))) {
      --start;
    }
    names.push_back(head.substr(start, p - start));
    const size_t close = head.find('"', p + 2);
    if (close == std::string::npos) {
      break;
    }
    p = close + 1;
  }
  return names;
}

const TableField* FieldNamed(const TableSchema& t, const std::string& name) {
  const auto it = std::find_if(t.fields.begin(), t.fields.end(), [&](const TableField& f) { return f.name == name; });
  return it == t.fields.end() ? nullptr : &*it;
}

// A file's <Table> element.
std::optional<xml::Element> Root(const std::string& text) {
  std::vector<xml::Element> root = xml::Elements(text, "Table");
  return root.empty() ? std::nullopt : std::optional(std::move(root[0]));
}

// A dumped rows table's row whose key field has `key`; nullopt (with `error`)
// when none or several have it.
std::optional<uint32_t> RowByKey(const TableSchema& t, const std::string& dump, const std::string& key,
                                 std::string& error) {
  const auto root = Root(dump);
  std::optional<uint32_t> found;
  uint32_t row = 0;
  for (const xml::Element& r : xml::Elements(root ? root->body : std::string(), "Row")) {
    if (r.head.find(" " + t.key + "=\"") != std::string::npos && xml::Attribute(r.head, t.key) == key) {
      if (found) {
        error = "rows " + std::to_string(*found) + " and " + std::to_string(row) + " both have " + t.key + " " + key;
        return std::nullopt;
      }
      found = row;
    }
    ++row;
  }
  if (!found) {
    error = "no stock row has " + t.key + " " + key;
  }
  return found;
}

size_t StringCount(const std::string& dump) {
  const auto root = Root(dump);
  return root ? xml::Elements(root->body, "String").size() : 0;
}

std::string Where(const TableSchema& t, const TableEdit& e) {
  if (t.constants()) {
    return "constant " + e.field;
  }
  if (t.strings()) {
    return "string " + std::to_string(e.row);
  }
  if (!t.typed()) {
    return "byte " + std::to_string(e.row);
  }
  if (!e.key.empty()) {
    return "row " + t.key + " " + e.key + " " + e.field;
  }
  if (e.appended) {
    return "added row " + std::to_string(e.row) + " " + e.field;
  }
  return "row " + std::to_string(e.row) + " " + e.field;
}

}  // namespace

bool IsTableDump(const std::string& text) {
  const auto root = Root(text);
  return root && xml::Attribute(root->head, "Mode") != "patch";
}

bool ReadTablePatch(const std::vector<TableSchema>& schema, const std::string& name, const std::string& text,
                    const std::string& base, TablePatch& patch, std::vector<std::string>& errors) {
  const size_t errors_before = errors.size();
  bool adds_rows = false;  // a row added with no field set changes something too
  patch.table = name;
  patch.text = text;
  patch.edits.clear();
  auto fail = [&](const std::string& what) { errors.push_back(patch.file + ": " + what); };
  const auto table = std::find_if(schema.begin(), schema.end(), [&](const TableSchema& s) { return s.name == name; });
  if (table == schema.end()) {
    fail("TABLES.xml has no table " + name);
    return false;
  }
  const TableSchema& t = *table;
  const auto root = Root(text);
  if (!root) {
    fail("no <Table Name=\"" + name + "\" Mode=\"patch\"> element");
    return false;
  }
  if (xml::Attribute(root->head, "Mode") != "patch") {
    fail("a dumped table, not a patch: list only the values that change (sbx --diff-tables writes patches)");
    return false;
  }
  if (xml::Attribute(root->head, "Name") != name) {
    fail("Name=\"" + xml::Attribute(root->head, "Name") + "\", but the file is named for " + name);
    return false;
  }
  const bool have_base = !base.empty() && Root(base);
  auto check = [&](const TableField* f, const std::string& value, const std::string& where) {
    std::string error;
    if (!CheckTableValue(t, f, value, schema, error)) {
      fail(where + ": " + error);
    }
  };

  if (t.constants()) {
    for (const xml::Element& c : xml::Elements(root->body, "Constant")) {
      TableEdit e;
      e.field = xml::Attribute(c.head, "Name");
      e.value = xml::Attribute(c.head, "Value");
      const TableField* f = FieldNamed(t, e.field);
      if (!f) {
        fail(name + " has no constant \"" + e.field + "\"");
        continue;
      }
      check(f, e.value, "constant " + e.field);
      patch.edits.push_back(std::move(e));
    }
  } else if (t.strings()) {
    const size_t count = have_base ? StringCount(base) : 0;
    for (const xml::Element& s : xml::Elements(root->body, "String")) {
      TableEdit e;
      const std::string index = xml::Attribute(s.head, "Index");
      const auto n = Index(index);
      if (!n || (have_base && *n > count)) {
        fail("<String Index=\"" + index + "\">: not a string of " + name +
             (have_base ? " (it has " + std::to_string(count) + "; " + std::to_string(count) + " appends one)" : ""));
        continue;
      }
      e.row = *n;
      e.value = xml::Attribute(s.head, "Value");
      check(nullptr, e.value, "string " + index);
      patch.edits.push_back(std::move(e));
    }
  } else if (!t.typed()) {
    for (const xml::Element& b : xml::Elements(root->body, "Bytes")) {
      const std::string offset = xml::Attribute(b.head, "Offset");
      std::string digits;
      for (char c : b.body) {
        if (!std::isspace(static_cast<unsigned char>(c))) {
          digits += c;
        }
      }
      const auto at = Index(offset);
      const bool hex = digits.size() % 2 == 0 && std::all_of(digits.begin(), digits.end(), [](char c) {
        return std::isxdigit(static_cast<unsigned char>(c)) != 0;
      });
      if (!at || !hex || uint64_t(*at) + digits.size() / 2 > t.size) {
        fail("<Bytes Offset=\"" + offset + "\">: not hex bytes inside " + name + "'s " + std::to_string(t.size));
        continue;
      }
      for (size_t i = 0; i < digits.size(); i += 2) {
        TableEdit e;
        e.row = *at + uint32_t(i / 2);
        e.value = digits.substr(i, 2);
        patch.edits.push_back(std::move(e));
      }
    }
  } else {
    uint32_t appended = 0;
    for (const xml::Element& r : xml::Elements(root->body, "Row")) {
      const bool has_key = r.head.find(" Key=\"") != std::string::npos;
      const std::string index = xml::Attribute(r.head, "Index");
      const std::string key = xml::Attribute(r.head, "Key");
      uint32_t row = 0;
      std::string where, row_key;
      if (has_key) {
        if (t.key.empty()) {
          fail("<Row Key=\"" + key + "\">: " + name + " has no Key field (name rows by Index)");
          continue;
        }
        where = "row " + t.key + " " + key;
        if (have_base) {
          std::string error;
          const auto found = RowByKey(t, base, key, error);
          if (!found) {
            fail("<Row Key=\"" + key + "\">: " + error);
            continue;
          }
          row = *found;
        } else {
          row_key = key;
        }
      } else if (index.empty() && xml::Attribute(r.head, "Add") == "true") {
        // Appended: its row is known only at the merge.
        if (!t.grow) {
          fail("<Row Add=\"true\">: rows can be added only to a growable table (Grow=\"extend\" in TABLES.xml)");
          continue;
        }
        row = appended++;
        where = "added row " + std::to_string(row);
      } else {
        const auto n = Index(index);
        if (!n || (*n >= t.count && !t.grow)) {
          fail("<Row Index=\"" + index + "\">: " + name + " has rows 0-" + std::to_string(t.count - 1) +
               " (rows can be added only to a growable table, Grow=\"extend\" in TABLES.xml)");
          continue;
        }
        row = *n;
        where = "row " + index;
        adds_rows = adds_rows || *n >= t.count;
      }
      const bool appends = index.empty() && !has_key;
      adds_rows = adds_rows || appends;
      for (const std::string& attribute : AttributeNames(r.head)) {
        if (attribute == "Index" || attribute == "Key" || attribute == "Add" || attribute == "From") {
          continue;
        }
        const TableField* f = FieldNamed(t, attribute);
        if (!f) {
          fail(where + ": " + name + " has no field \"" + attribute + "\"");
          continue;
        }
        TableEdit e;
        e.row = row;
        e.key = row_key;
        e.field = attribute;
        e.value = xml::Attribute(r.head, attribute);
        e.appended = appends;
        check(f, e.value, where);
        patch.edits.push_back(std::move(e));
      }
    }
  }
  if (patch.edits.empty() && !adds_rows && errors.size() == errors_before) {
    fail("changes nothing");
  }
  // With the player's dump it must apply (strings that still fit, one row per key).
  if (have_base && errors.size() == errors_before) {
    std::string merged, error;
    if (!ApplyTablePatch(t, base, text, merged, error)) {
      fail(error);
    }
  }
  return errors.size() == errors_before;
}

bool PatchSetsEverything(const TableSchema& t, const TablePatch& patch) {
  if (t.constants()) {
    return t.fields.size() > 1 && patch.edits.size() >= t.fields.size();
  }
  if (t.strings()) {
    return false;
  }
  if (!t.typed()) {
    return t.size > 1 && patch.edits.size() >= t.size;
  }
  std::map<uint32_t, size_t> per_row;  // the stock rows'
  for (const TableEdit& e : patch.edits) {
    if (!e.appended && e.row < t.count) {
      ++per_row[e.row];
    }
  }
  return t.count > 1 && per_row.size() == t.count &&
         std::all_of(per_row.begin(), per_row.end(), [&](const auto& r) { return r.second >= t.fields.size(); });
}

bool MergeTablePatches(const TableSchema& t, const std::string& base, const std::vector<const TablePatch*>& patches,
                       std::string& merged, std::vector<TableConflict>& conflicts, std::vector<std::string>& problems,
                       std::string& error) {
  const auto root = Root(base);
  if (!root || xml::Attribute(root->head, "Name") != t.name) {
    error = "the dumped file isn't the table " + t.name;
    return false;
  }
  merged = base;
  std::map<std::string, std::pair<std::string, std::string>> set_by;  // where -> source, value
  for (const TablePatch* patch : patches) {
    std::string out, apply_error;
    if (!ApplyTablePatch(t, merged, patch->text, out, apply_error)) {
      problems.push_back(patch->file + ": " + apply_error + "; left out");
      continue;
    }
    merged = std::move(out);
    for (const TableEdit& e : patch->edits) {
      if (e.appended) {
        continue;  // each package's appended rows are its own
      }
      const auto [it, first] = set_by.try_emplace(Where(t, e), patch->source, e.value);
      if (!first) {
        if (it->second.first != patch->source && it->second.second != e.value) {
          conflicts.push_back({t.name, it->first, it->second.first, patch->source, it->second.second, e.value});
        }
        it->second = {patch->source, e.value};
      }
    }
  }
  return true;
}

}  // namespace launcher
