// New files and new text from the mod packages, by key (launcher/mods.h,
// AssignNewContent). At Archive::Init the new files get archive ids from
// game::kFirstNewFileId, served as loose files through the overlay, and the
// new strings get string ids from kFirstNewStringId, which Strings::Get
// serves in the chosen language (else English, else the key). Read-only once
// Archive::Init is done. docs/modding.md, "New files" and "New text".

#pragma once

#include "hooks/overlay.h"
#include "launcher/mods.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace guest {
struct Guest;
}

namespace new_content {

class AssetIds {
 public:
  struct Entry {
    std::string key;
    uint32_t id = 0;
    std::string package;  // the Id of the package served
    std::filesystem::path file;
    bool gameplay = false;
  };

  std::optional<uint32_t> IdOf(std::string_view key) const;
  // The entry for a new file's id, or nullptr.
  const Entry* Find(uint32_t id) const;
  const std::vector<Entry>& All() const { return entries_; }

 private:
  friend void Prepare(guest::Guest&, const launcher::mods::ModSet&, const std::string&,
                      std::vector<overlay::File>&);
  std::vector<Entry> entries_;  // by id
  std::map<std::string, uint32_t, std::less<>> ids_;
};

class StringIds {
 public:
  std::optional<uint32_t> IdOf(std::string_view key) const;
  // A new string's text in guest memory (UTF-16, big-endian), 0 for an id
  // that isn't one.
  uint32_t Text(uint32_t id) const;
  size_t Count() const { return texts_.size(); }

 private:
  friend void Prepare(guest::Guest&, const launcher::mods::ModSet&, const std::string&,
                      std::vector<overlay::File>&);
  std::map<std::string, uint32_t, std::less<>> ids_;
  std::vector<uint32_t> texts_;  // by id - kFirstNewStringId
};

const AssetIds& Assets();
const StringIds& Strings();

// Once, in Archive::Init, after the overlay's files are collected: the new
// files' TOC made and their files added to `files`; the new strings in
// `language` (a code, else the disc's, JP) put in guest memory.
void Prepare(guest::Guest& g, const launcher::mods::ModSet& set, const std::string& language,
             std::vector<overlay::File>& files);

}  // namespace new_content
