// New files and new text from the mod packages (see new_content.h).

#include "hooks/new_content.h"

#include "base/log.h"
#include "base/settings.h"
#include "game/archive.h"
#include "game/memory.h"
#include "game/strings.h"
#include "guest.h"

SBX_SETTING_DECLARE(bool, log_patch_loads);  // hooks/patch_loader.cpp

namespace new_content {

namespace {

namespace mods = launcher::mods;

AssetIds g_assets;
StringIds g_strings;

// The end of the stock strings (StringIdBounds' last word).
uint32_t StockStringEnd() {
  return uint32_t(guest::At<guest::i32_be>(game::kStringFileFirstIds)[game::StringTable::kFiles]);
}

}  // namespace

std::optional<uint32_t> AssetIds::IdOf(std::string_view key) const {
  const auto it = ids_.find(key);
  return it != ids_.end() ? std::optional(it->second) : std::nullopt;
}

const AssetIds::Entry* AssetIds::Find(uint32_t id) const {
  if (id < game::kFirstNewFileId || id - game::kFirstNewFileId >= entries_.size()) {
    return nullptr;
  }
  return &entries_[id - game::kFirstNewFileId];
}

std::optional<uint32_t> StringIds::IdOf(std::string_view key) const {
  const auto it = ids_.find(key);
  return it != ids_.end() ? std::optional(it->second) : std::nullopt;
}

uint32_t StringIds::Text(uint32_t id) const {
  if (id < mods::kFirstNewStringId || id - mods::kFirstNewStringId >= texts_.size()) {
    return 0;
  }
  return texts_[id - mods::kFirstNewStringId];
}

const AssetIds& Assets() { return g_assets; }

const StringIds& Strings() { return g_strings; }

void Prepare(guest::Guest& g, const mods::ModSet& set, const std::string& language,
             std::vector<overlay::File>& files) {
  static_assert(mods::kFirstNewFileId == game::kFirstNewFileId);
  const mods::NewContent content = mods::AssignNewContent(set);

  // New files: a TOC entry each, served by the overlay like a replaced id.
  game::ArchiveAddNewFiles(g, uint32_t(content.files.size()));
  for (const mods::AssignedFile& f : content.files) {
    const std::string& package = set.packages[f.package].manifest.id;
    g_assets.entries_.push_back({f.file.key, f.id, package, f.file.file, f.file.gameplay});
    g_assets.ids_.emplace(f.file.key, f.id);
    files.push_back({f.id, f.file.size, f.file.guest_path, package});
    SBX_LOG_INFO_IF(log_patch_loads, "packages: new file {}: id {}, {} ({})", f.file.key, f.id, f.file.relative,
                    package);
  }

  // New text: past the stock strings, which Strings::Get serves as before.
  const std::string shown = language.empty() ? "JP" : language;
  if (!content.strings.empty() && StockStringEnd() > mods::kFirstNewStringId) {
    SBX_LOG_ERROR("packages: the stock strings end at {}, past the new text's first id {}; no new text",
                  StockStringEnd(), mods::kFirstNewStringId);
  } else if (!content.strings.empty()) {
    std::vector<std::u16string> texts;
    uint32_t bytes = 0;
    for (const mods::AssignedString& s : content.strings) {
      texts.push_back(mods::StringText(s, shown));
      bytes += uint32_t(texts.back().size() + 1) * 2;
    }
    // One block from the game's operator new, never freed: the game keeps
    // the pointers Strings::Get returns.
    uint32_t at = game::memory::OperatorNew(g, bytes);
    if (at == 0) {
      SBX_LOG_ERROR("packages: no memory for the new text ({} bytes)", bytes);
    } else {
      for (size_t i = 0; i < texts.size(); ++i) {
        g_strings.ids_.emplace(content.strings[i].key, content.strings[i].id);
        g_strings.texts_.push_back(at);
        for (char16_t c : texts[i]) {
          guest::StoreU16(g.base, at, uint16_t(c));
          at += 2;
        }
        guest::StoreU16(g.base, at, 0);
        at += 2;
      }
    }
  }
  if (!content.files.empty() || !content.strings.empty()) {
    SBX_LOG_INFO("packages: {} new files (ids {}+), {} new strings (ids {}+, in {})", content.files.size(),
                 game::kFirstNewFileId, g_strings.Count(), mods::kFirstNewStringId, shown);
  }
}

}  // namespace new_content
