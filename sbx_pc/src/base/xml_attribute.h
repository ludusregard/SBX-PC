// Reading an attribute of an XML element's head, for the game's TOC files
// (hooks/toc_xml.h) and the launcher's own (launcher/xml.h). Header only.

#pragma once

#include <cctype>
#include <cstring>
#include <string>
#include <utility>

namespace base::xml {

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

}  // namespace base::xml
