// SBX's achievements (see achievements.h).

#include "system/achievements.h"

#include "base/launch.h"
#include "base/log.h"
#include "base/paths.h"
#include "base/settings.h"
#include "game/files.h"
#include "hooks/patch_loader.h"
#include "hooks/toc_xml.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <sstream>
#include <system_error>

SBX_SETTING_BOOL(achievement_popups, true, "Game", "Achievements",
                 "A pop-up when an achievement unlocks.");

namespace sbx::achievements {
namespace {

constexpr size_t kMostPopups = 32;

struct State {
  std::mutex lock;
  std::filesystem::path data_root;
  std::filesystem::path unlock_root;
  bool read = false;
  std::vector<Achievement> list;
  Texts secret;
  std::map<uint32_t, uint64_t> unlocked;  // id -> file time
  std::deque<Achievement> popups;
};

State& Get() {
  static State state;
  return state;
}

// Now as a Windows file time: 100 ns steps since 1601.
uint64_t Now() {
  using namespace std::chrono;
  const auto steps =
      duration_cast<duration<int64_t, std::ratio<1, 10'000'000>>>(system_clock::now().time_since_epoch());
  constexpr uint64_t kFrom1601 = 116'444'736'000'000'000ULL;
  return uint64_t(steps.count()) + kFrom1601;
}

std::filesystem::path UnlocksFile(const std::filesystem::path& root) {
  return root / "achievements" / std::format("{:08X}.toml", kTitleId);
}

std::string ReadText(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// The launcher's language codes for SBX's language setting's.
std::string ListLanguage() {
  std::string code = patch_loader::ActiveLanguage();
  for (char& c : code) {
    c = char(std::tolower(static_cast<unsigned char>(c)));
  }
  if (code == "jp") return "ja";
  if (code == "esp") return "es";
  return code;
}

// The language pack's achievement texts (ADDON_DATA/LANGUAGE/ACHIEVEMENTS.xml);
// empty if there are none.
std::string ReadPack(const std::filesystem::path& root) {
  const std::filesystem::path addon =
      toc_xml::Resolve(sbx::launch::LayerParent(root, "ADDON_DATA"), "ADDON_DATA");
  if (addon.empty()) {
    return {};
  }
  const std::filesystem::path file = toc_xml::Resolve(addon, "LANGUAGE/ACHIEVEMENTS.xml");
  return file.empty() ? std::string() : toc_xml::Read(file);
}

// The list from ACHIEVEMENTS/SBX, else ACHIEVEMENTS/ITC, with the language
// pack's texts over it.
std::vector<Achievement> ReadList(const std::filesystem::path& root, const std::string& pack) {
  std::vector<Achievement> list;
  std::string list_text;
  for (const char* build : {"SBX", "ITC"}) {
    const std::filesystem::path folder = toc_xml::Resolve(root, std::string("ACHIEVEMENTS/") + build);
    if (folder.empty()) {
      continue;
    }
    const std::filesystem::path file = toc_xml::FileIn(folder, "achievements.xml");
    if (!file.empty()) {
      list_text = toc_xml::Read(file);
      list = ParseList(list_text, ListLanguage(), folder);
      break;
    }
  }
  if (list.empty()) {
    SBX_LOG_WARN("achievements: no ACHIEVEMENTS/SBX/achievements.xml (the launcher writes it); "
                 "no pictures{}",
                 pack.empty() ? ", and unlocks are kept without names" : "");
  }
  if (!pack.empty()) {
    MergeTexts(list, list_text, pack, ListLanguage());
  }
  return list;
}

// Written to a temporary file, then put in place of the old one.
void Save(const State& state) {
  const std::filesystem::path file = UnlocksFile(state.unlock_root);
  std::error_code ec;
  std::filesystem::create_directories(file.parent_path(), ec);
  if (ec) {
    SBX_LOG_WARN("achievements: can't make {}: {}", file.parent_path().string(), ec.message());
    return;
  }
  std::filesystem::path temporary = file;
  temporary += ".tmp";
  {
    std::ofstream out(temporary, std::ios::binary);
    if (!out) {
      SBX_LOG_WARN("achievements: can't write {}", temporary.string());
      return;
    }
    out << UnlocksText({state.unlocked.begin(), state.unlocked.end()});
  }
  std::filesystem::remove(file, ec);
  ec.clear();
  std::filesystem::rename(temporary, file, ec);
  if (ec) {
    SBX_LOG_WARN("achievements: can't replace {}: {}", file.string(), ec.message());
  }
}

void ReadAll(State& state) {
  if (state.read) {
    return;
  }
  state.read = true;
  if (state.data_root.empty()) {
    state.data_root = patch_loader::GameDataRoot();
  }
  if (state.unlock_root.empty()) {
    state.unlock_root = !paths::ProfileFolder().empty() ? paths::ProfileFolder()
                                                        : game::files::ContentRoot();
  }
  const std::string pack = ReadPack(state.data_root);
  state.list = ReadList(state.data_root, pack);
  state.secret = ParseSecret(pack, ListLanguage());
  const uint64_t now = Now();
  std::error_code ec;
  const std::filesystem::path file = UnlocksFile(state.unlock_root);
  if (std::filesystem::exists(file, ec)) {
    for (const auto& [id, time] : ParseUnlocks(ReadText(file), now)) {
      state.unlocked.emplace(id, time);
    }
  }
  // Unlocks kept elsewhere are taken in (the files stay): earlier SBX builds
  // kept them under the game data root, and with a profile the SDK's own
  // achievements (when they're the SDK's) write them in the save folder.
  for (const std::filesystem::path& root : {state.data_root, game::files::ContentRoot()}) {
    const std::filesystem::path earlier = UnlocksFile(root);
    if (root.empty() || earlier == file || !std::filesystem::exists(earlier, ec)) {
      continue;
    }
    bool added = false;
    for (const auto& [id, time] : ParseUnlocks(ReadText(earlier), now)) {
      added |= state.unlocked.emplace(id, time).second;
    }
    if (added) {
      SBX_LOG_INFO("achievements: unlocks from {} added to {}", earlier.string(), file.string());
      Save(state);
    }
  }
}

}  // namespace

void SetDataRoot(const std::filesystem::path& root) {
  State& state = Get();
  std::lock_guard hold(state.lock);
  state.data_root = root;
}

void SetUnlockRoot(const std::filesystem::path& root) {
  State& state = Get();
  std::lock_guard hold(state.lock);
  state.unlock_root = root;
}

bool Unlock(uint32_t id) {
  if (id == 0) {
    return false;
  }
  State& state = Get();
  Achievement unlocked;
  {
    std::lock_guard hold(state.lock);
    ReadAll(state);
    if (!state.unlocked.emplace(id, Now()).second) {
      return false;
    }
    Save(state);
    const auto it = std::find_if(state.list.begin(), state.list.end(),
                                 [&](const Achievement& a) { return a.id == id; });
    if (it != state.list.end()) {
      unlocked = *it;
    }
    unlocked.id = id;
    if (unlocked.name.empty()) {
      unlocked.name = std::format("#{}", id);
    }
    if (SBX_GET(achievement_popups) && state.popups.size() < kMostPopups) {
      state.popups.push_back(unlocked);
    }
  }
  SBX_LOG_INFO("achievements: unlocked {} ({})", id, unlocked.name);
  return true;
}

bool IsUnlocked(uint32_t id) { return UnlockTime(id) != 0; }

uint64_t UnlockTime(uint32_t id) {
  State& state = Get();
  std::lock_guard hold(state.lock);
  ReadAll(state);
  const auto it = state.unlocked.find(id);
  return it != state.unlocked.end() ? it->second : 0;
}

std::vector<Achievement> List() {
  State& state = Get();
  std::lock_guard hold(state.lock);
  ReadAll(state);
  return state.list;
}

Texts SecretTexts() {
  State& state = Get();
  std::lock_guard hold(state.lock);
  ReadAll(state);
  return state.secret;
}

std::optional<Achievement> Find(uint32_t id) {
  for (Achievement& a : List()) {
    if (a.id == id) {
      return std::move(a);
    }
  }
  return std::nullopt;
}

std::optional<Achievement> TakePopup() {
  State& state = Get();
  std::lock_guard hold(state.lock);
  if (state.popups.empty()) {
    return std::nullopt;
  }
  Achievement next = std::move(state.popups.front());
  state.popups.pop_front();
  return next;
}

int64_t UnixSeconds(uint64_t file_time) {
  constexpr uint64_t kFrom1601 = 116'444'736'000'000'000ULL;
  return file_time > kFrom1601 ? int64_t((file_time - kFrom1601) / 10'000'000) : 0;
}

std::string UnlocksText(const std::vector<std::pair<uint32_t, uint64_t>>& unlocks) {
  std::string text = "# Achievement unlock state - managed by ReXGlue runtime\n\n";
  for (const auto& [id, time] : unlocks) {
    text += std::format("[unlocked.{}]\nfiletime = {}\n\n", id, time);
  }
  return text;
}

std::vector<std::pair<uint32_t, uint64_t>> ParseUnlocks(const std::string& text, uint64_t now) {
  std::vector<std::pair<uint32_t, uint64_t>> out;
  auto trim = [](std::string s) {
    const size_t a = s.find_first_not_of(" \t\r");
    const size_t b = s.find_last_not_of(" \t\r");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
  };
  std::istringstream lines(text);
  std::string line;
  bool in_list = false;
  while (std::getline(lines, line)) {
    line = trim(line.substr(0, line.find('#')));
    if (line.empty()) {
      continue;
    }
    const bool list_start = line.rfind("unlocked", 0) == 0 && line.find('=') != std::string::npos &&
                            line.find('[') != std::string::npos;
    if (in_list || list_start) {
      // The older form: unlocked = [1, 2, 3], perhaps over several lines.
      std::string values = in_list ? line : line.substr(line.find('[') + 1);
      in_list = values.find(']') == std::string::npos;
      std::replace(values.begin(), values.end(), ',', ' ');
      std::replace(values.begin(), values.end(), ']', ' ');
      std::istringstream numbers(values);
      std::string number;
      while (numbers >> number) {
        const uint32_t id = uint32_t(std::strtoul(number.c_str(), nullptr, 0));
        if (id != 0) {
          out.emplace_back(id, now);
        }
      }
      continue;
    }
    if (line.rfind("[unlocked.", 0) == 0 && line.back() == ']') {
      const uint32_t id = uint32_t(std::strtoul(line.c_str() + 10, nullptr, 10));
      out.emplace_back(id, now);  // Its time follows.
      continue;
    }
    if (!out.empty() && line.rfind("filetime", 0) == 0 && line.find('=') != std::string::npos) {
      const uint64_t time = std::strtoull(trim(line.substr(line.find('=') + 1)).c_str(), nullptr, 10);
      out.back().second = time != 0 ? time : now;
    }
  }
  return out;
}

std::vector<Achievement> ParseList(const std::string& text, const std::string& language,
                                   const std::filesystem::path& folder) {
  std::vector<Achievement> out;
  const std::vector<toc_xml::Element> root = toc_xml::Elements(text, "Achievements");
  if (root.empty()) {
    return out;
  }
  const std::string fallback = toc_xml::Attribute(root[0].head, "Language");
  for (const toc_xml::Element& e : toc_xml::Elements(root[0].body, "Achievement")) {
    Achievement a;
    a.id = uint32_t(std::strtoul(toc_xml::Attribute(e.head, "Id").c_str(), nullptr, 0));
    a.points = uint32_t(std::strtoul(toc_xml::Attribute(e.head, "Points").c_str(), nullptr, 0));
    a.flags = uint32_t(std::strtoul(toc_xml::Attribute(e.head, "Flags").c_str(), nullptr, 0));
    const std::string image = toc_xml::Attribute(e.head, "Image");
    if (!image.empty()) {
      a.picture = toc_xml::FileIn(folder, image);
    }
    const std::vector<toc_xml::Element> texts = toc_xml::Elements(e.body, "Text");
    const toc_xml::Element* chosen = nullptr;
    for (const std::string& want : {language, fallback}) {
      for (const toc_xml::Element& t : texts) {
        if (!chosen && !want.empty() && toc_xml::Attribute(t.head, "Language") == want) {
          chosen = &t;
        }
      }
    }
    if (!chosen && !texts.empty()) {
      chosen = &texts[0];
    }
    if (chosen) {
      a.name = toc_xml::Attribute(chosen->head, "Name");
      a.description = toc_xml::Attribute(chosen->head, "Description");
      a.locked_description = toc_xml::Attribute(chosen->head, "Locked");
    }
    a.hidden = (a.flags & 0x8) == 0;
    if (a.id != 0) {
      out.push_back(std::move(a));
    }
  }
  return out;
}

namespace {

// An achievement's <Text> in exactly `language`, by id, from a list's text.
std::map<uint32_t, toc_xml::Element> TextsIn(const std::string& text, const std::string& language) {
  std::map<uint32_t, toc_xml::Element> out;
  const std::vector<toc_xml::Element> root = toc_xml::Elements(text, "Achievements");
  if (root.empty() || language.empty()) {
    return out;
  }
  for (const toc_xml::Element& e : toc_xml::Elements(root[0].body, "Achievement")) {
    const uint32_t id = uint32_t(std::strtoul(toc_xml::Attribute(e.head, "Id").c_str(), nullptr, 0));
    for (const toc_xml::Element& t : toc_xml::Elements(e.body, "Text")) {
      if (toc_xml::Attribute(t.head, "Language") == language) {
        out.emplace(id, t);
        break;
      }
    }
  }
  return out;
}

std::string DefaultLanguage(const std::string& text) {
  const std::vector<toc_xml::Element> root = toc_xml::Elements(text, "Achievements");
  return root.empty() ? std::string() : toc_xml::Attribute(root[0].head, "Language");
}

}  // namespace

void MergeTexts(std::vector<Achievement>& list, const std::string& list_text,
                const std::string& pack_text, const std::string& language) {
  const auto pack_wanted = TextsIn(pack_text, language);
  const auto list_wanted = TextsIn(list_text, language);
  const auto pack_default = TextsIn(pack_text, DefaultLanguage(pack_text));
  auto set = [](Achievement& a, const toc_xml::Element& t) {
    a.name = toc_xml::Attribute(t.head, "Name");
    a.description = toc_xml::Attribute(t.head, "Description");
    a.locked_description = toc_xml::Attribute(t.head, "Locked");
  };
  for (Achievement& a : list) {
    if (const auto it = pack_wanted.find(a.id); it != pack_wanted.end()) {
      set(a, it->second);
    } else if (list_wanted.contains(a.id)) {
      // The disc's own text in the language (ParseList's pick).
    } else if (const auto def = pack_default.find(a.id); def != pack_default.end()) {
      set(a, def->second);
    }
  }
  // Achievements only the pack names (no install): texts, points and flags.
  for (Achievement& extra : ParseList(pack_text, language, {})) {
    if (std::none_of(list.begin(), list.end(), [&](const Achievement& a) { return a.id == extra.id; })) {
      list.push_back(std::move(extra));
    }
  }
}

Texts ParseSecret(const std::string& pack_text, const std::string& language) {
  Texts out{"Secret achievement", "Keep playing to unlock this achievement."};
  const std::vector<toc_xml::Element> root = toc_xml::Elements(pack_text, "Achievements");
  if (root.empty()) {
    return out;
  }
  const std::vector<toc_xml::Element> secret = toc_xml::Elements(root[0].body, "Secret");
  if (secret.empty()) {
    return out;
  }
  const std::vector<toc_xml::Element> texts = toc_xml::Elements(secret[0].body, "Text");
  const toc_xml::Element* chosen = nullptr;
  for (const std::string& want : {language, DefaultLanguage(pack_text)}) {
    for (const toc_xml::Element& t : texts) {
      if (!chosen && !want.empty() && toc_xml::Attribute(t.head, "Language") == want) {
        chosen = &t;
      }
    }
  }
  if (!chosen && !texts.empty()) {
    chosen = &texts[0];
  }
  if (chosen) {
    out.name = toc_xml::Attribute(chosen->head, "Name");
    out.description = toc_xml::Attribute(chosen->head, "Description");
  }
  return out;
}

void ResetForTest() {
  State& state = Get();
  std::lock_guard hold(state.lock);
  state.read = false;
  state.data_root.clear();
  state.unlock_root.clear();
  state.list.clear();
  state.secret = {};
  state.unlocked.clear();
  state.popups.clear();
}

}  // namespace sbx::achievements
