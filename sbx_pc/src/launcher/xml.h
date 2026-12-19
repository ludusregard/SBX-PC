// Small XML helpers for the launcher's own files (game.xml, install.xml). The
// same reading rules as src/hooks/toc_xml.h, without the engine's dependencies.

#pragma once

#include "base/xml_attribute.h"

#include <filesystem>
#include <string>
#include <vector>

namespace launcher::xml {

// A file's text with its comments taken out. False if it can't be read.
bool ReadFile(const std::filesystem::path& file, std::string& text);

// Written to a temporary file next to `file`, then moved over it.
bool WriteFile(const std::filesystem::path& file, const std::string& text, std::string& error);

using base::xml::Attribute;

// `name="value"` with the value escaped, and a leading space.
std::string Attr(const std::string& name, const std::string& value);

// `head`: from `<` to `>`. `body`: up to `</tag>`, empty if self-closed.
struct Element {
  std::string head, body;
};

// Outermost first; nested matches stay in the body.
std::vector<Element> Elements(const std::string& text, const std::string& tag);

}  // namespace launcher::xml
