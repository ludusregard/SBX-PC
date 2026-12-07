// XML helpers for the TOC files, shared by the patch loader and the texture
// library. Every TOC read is named from a master (BUILD.xml, BUILD_CRS.xml,
// ADDON.xml); none is searched for. See docs/game_data.md.

#pragma once

#include <rex/logging.h>

#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace toc_xml {

inline std::string Upper(std::string text) {
  for (char& c : text) {
    c = char(std::toupper(static_cast<unsigned char>(c)));
  }
  return text;
}

// A file's text with its comments taken out (empty if it can't be read).
inline std::string Read(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  for (size_t c; (c = text.find("<!--")) != std::string::npos;) {
    const size_t e = text.find("-->", c);
    text.erase(c, e == std::string::npos ? std::string::npos : e + 3 - c);
  }
  return text;
}

// Unescaped; empty if missing.
inline std::string Attribute(const std::string& element, const std::string& name) {
  for (size_t at = 0; (at = element.find(name + "=\"", at)) != std::string::npos;
       at += name.size()) {
    if (at > 0 && !std::isspace(static_cast<unsigned char>(element[at - 1]))) {
      continue;
    }
    const size_t start = at + name.size() + 2;
    const size_t end = element.find('"', start);
    if (end == std::string::npos) {
      return {};
    }
    std::string value = element.substr(start, end - start);
    const std::pair<const char*, char> escapes[] = {
        {"&quot;", '"'}, {"&apos;", '\''}, {"&lt;", '<'}, {"&gt;", '>'}, {"&amp;", '&'}};
    for (const auto& [code, c] : escapes) {
      for (size_t p; (p = value.find(code)) != std::string::npos;) {
        value.replace(p, std::strlen(code), 1, c);
      }
    }
    return value;
  }
  return {};
}

// `head`: from `<` to `>`. `body`: up to `</tag>`, empty if self-closed.
struct Element {
  std::string head, body;
};

// Outermost first; nested matches stay in the body.
inline std::vector<Element> Elements(const std::string& text, const std::string& tag) {
  std::vector<Element> out;
  for (size_t at = 0; (at = text.find("<" + tag, at)) != std::string::npos;) {
    const size_t after_at = at + 1 + tag.size();
    const char after = after_at < text.size() ? text[after_at] : '>';
    if (!std::isspace(static_cast<unsigned char>(after)) && after != '>' && after != '/') {
      at = after_at;
      continue;  // a longer name (<Bitmaps ...)
    }
    const size_t close = text.find('>', at);
    if (close == std::string::npos) {
      break;
    }
    Element e;
    e.head = text.substr(at, close - at);
    at = close + 1;
    if (e.head.empty() || e.head.back() != '/') {
      const size_t end = text.find("</" + tag, at);
      e.body = text.substr(at, (end == std::string::npos ? text.size() : end) - at);
      at = end == std::string::npos ? text.size() : end;
    }
    out.push_back(std::move(e));
  }
  return out;
}

// Each part matched without case (Linux tells them apart). Empty if missing
// or it would leave `dir`.
inline std::filesystem::path Resolve(const std::filesystem::path& dir, std::string relative) {
  for (char& c : relative) {
    if (c == '\\') {
      c = '/';
    }
  }
  if (relative.empty() || relative[0] == '/' || relative.find(':') != std::string::npos) {
    return {};
  }
  std::filesystem::path path = dir;
  size_t start = 0;
  while (start < relative.size()) {
    size_t end = relative.find('/', start);
    if (end == std::string::npos) {
      end = relative.size();
    }
    const std::string part = relative.substr(start, end - start);
    start = end + 1;
    if (part.empty() || part == ".") {
      continue;
    }
    if (part == "..") {
      return {};
    }
    std::error_code ec;
    if (std::filesystem::exists(path / part, ec)) {
      path /= part;
      continue;
    }
    std::filesystem::path found;
    std::filesystem::directory_iterator it(path, ec), stop;
    for (; !ec && it != stop; it.increment(ec)) {
      if (Upper(it->path().filename().string()) == Upper(part)) {
        found = it->path();
        break;
      }
    }
    if (found.empty()) {
      return {};
    }
    path = found;
  }
  return path;
}

inline std::filesystem::path FileIn(const std::filesystem::path& dir, const std::string& name) {
  std::filesystem::path p = Resolve(dir, name);
  std::error_code ec;
  return !p.empty() && std::filesystem::is_regular_file(p, ec) ? p : std::filesystem::path{};
}

// `first` and the TOCs it names, recursively: depth first, each once, every
// path under the naming file's folder.
inline std::vector<std::filesystem::path> Tree(const std::filesystem::path& root,
                                              const std::filesystem::path& first,
                                              const std::string& label) {
  std::vector<std::filesystem::path> out;
  std::set<std::filesystem::path> seen;
  auto shown = [&](const std::filesystem::path& p) {
    return label + "/" + p.lexically_relative(root).generic_string();
  };
  auto visit = [&](auto& self, const std::filesystem::path& file, int depth) -> void {
    std::error_code ec;
    const std::filesystem::path key = std::filesystem::weakly_canonical(file, ec);
    if (!seen.insert(ec ? file : key).second) {
      return;
    }
    out.push_back(file);
    if (depth >= 16) {
      REXLOG_WARN("toc: {}: TOCs nested 16 deep; the ones it names aren't read", shown(file));
      return;
    }
    for (const Element& e : Elements(Read(file), "Toc")) {
      const std::string path = Attribute(e.head, "Path");
      const std::filesystem::path next = FileIn(file.parent_path(), path);
      if (next.empty()) {
        REXLOG_WARN("toc: {}: <Toc Path=\"{}\"> isn't a file in its folder; skipped",
                    shown(file), path);
        continue;
      }
      self(self, next, depth + 1);
    }
  };
  if (!first.empty()) {
    visit(visit, first, 0);
  }
  return out;
}

}  // namespace toc_xml
