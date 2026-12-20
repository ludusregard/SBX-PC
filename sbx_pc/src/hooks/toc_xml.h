// XML helpers for the TOC files, shared by the languages and the texture
// library (the archive folders' TOCs are read by launcher/overlay_files.h). Every TOC read is named from a master (BUILD.xml, BUILD_CRS.xml,
// ADDON.xml); none is searched for. See docs/game_data.md.

#pragma once


#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <utility>
#include <vector>
#include "base/log.h"
#include "base/text.h"
#include "base/xml_attribute.h"
#include "launcher/overlay_files.h"

namespace toc_xml {

using base::Upper;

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

using base::xml::Attribute;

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
  return launcher::overlay::Resolve(dir, std::move(relative));
}

inline std::filesystem::path FileIn(const std::filesystem::path& dir, const std::string& name) {
  return launcher::overlay::FileIn(dir, name);
}

// `first` and the TOCs it names, recursively: depth first, each once, every
// path under the naming file's folder. Problems are logged.
inline std::vector<std::filesystem::path> Tree(const std::filesystem::path& root,
                                              const std::filesystem::path& first,
                                              const std::string& label) {
  std::vector<std::string> warnings;
  std::vector<std::filesystem::path> out = launcher::overlay::TocTree(root, first, label, warnings);
  for (const std::string& w : warnings) {
    SBX_LOG_WARN("toc: {}", w);
  }
  return out;
}

}  // namespace toc_xml
