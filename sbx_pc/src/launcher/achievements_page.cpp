#include "launcher/achievements_page.h"

#include "base/system_language.h"
#include "launcher/text.h"
#include "launcher/xml.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <system_error>

#include <SDL3/SDL.h>
#include <cstring>
#include <ctime>

#include "imgui.h"
#include "imgui_internal.h"  // RegisterUserTexture

namespace launcher {

using text::L;

namespace {

std::string Lower(std::string s) {
  for (char& c : s) {
    c = char(std::tolower(static_cast<unsigned char>(c)));
  }
  return s;
}

// `relative` under `dir`, each part matched without case; empty if missing.
std::filesystem::path Find(const std::filesystem::path& dir, const std::string& relative) {
  std::filesystem::path at = dir;
  std::istringstream parts(relative);
  std::string part;
  std::error_code ec;
  while (std::getline(parts, part, '/')) {
    if (std::filesystem::exists(at / part, ec)) {
      at /= part;
      continue;
    }
    bool found = false;
    for (const auto& entry : std::filesystem::directory_iterator(at, ec)) {
      if (Lower(entry.path().filename().string()) == Lower(part)) {
        at = entry.path();
        found = true;
        break;
      }
    }
    if (!found) {
      return {};
    }
  }
  return at;
}

std::string DefaultLanguage(const std::string& text) {
  const std::vector<xml::Element> root = xml::Elements(text, "Achievements");
  return root.empty() ? std::string() : xml::Attribute(root[0].head, "Language");
}

// The <Text> in `language` (exactly), else null.
const xml::Element* TextIn(const std::vector<xml::Element>& texts, const std::string& language) {
  for (const xml::Element& t : texts) {
    if (!language.empty() && xml::Attribute(t.head, "Language") == language) {
      return &t;
    }
  }
  return nullptr;
}

struct Entry {
  AchievementRow row;
  std::vector<xml::Element> texts;
};

std::map<uint32_t, Entry> Entries(const std::string& text, const std::filesystem::path& folder) {
  std::map<uint32_t, Entry> out;
  const std::vector<xml::Element> root = xml::Elements(text, "Achievements");
  if (root.empty()) {
    return out;
  }
  for (const xml::Element& e : xml::Elements(root[0].body, "Achievement")) {
    Entry entry;
    entry.row.id = uint32_t(std::strtoul(xml::Attribute(e.head, "Id").c_str(), nullptr, 0));
    entry.row.points = uint32_t(std::strtoul(xml::Attribute(e.head, "Points").c_str(), nullptr, 0));
    entry.row.flags = uint32_t(std::strtoul(xml::Attribute(e.head, "Flags").c_str(), nullptr, 0));
    const std::string image = xml::Attribute(e.head, "Image");
    if (!image.empty() && !folder.empty()) {
      entry.row.picture = Find(folder, image);
    }
    entry.texts = xml::Elements(e.body, "Text");
    if (entry.row.id != 0) {
      out[entry.row.id] = std::move(entry);
    }
  }
  return out;
}

void SetText(AchievementRow& row, const xml::Element& t) {
  row.name = xml::Attribute(t.head, "Name");
  row.description = xml::Attribute(t.head, "Description");
  row.locked = xml::Attribute(t.head, "Locked");
}

// The profile's unlocks: system/achievements.cpp's ParseUnlocks ([unlocked.<id>]
// tables with a filetime, or the older unlocked = [ids] list).
std::map<uint32_t, uint64_t> ReadUnlocks(const std::filesystem::path& file) {
  std::map<uint32_t, uint64_t> out;
  if (file.empty()) {
    return out;
  }
  std::ifstream in(file, std::ios::binary);
  std::string line;
  uint32_t current = 0;
  bool in_list = false;
  while (std::getline(in, line)) {
    line = line.substr(0, line.find('#'));
    const size_t a = line.find_first_not_of(" \t\r");
    const size_t b = line.find_last_not_of(" \t\r");
    if (a == std::string::npos) {
      continue;
    }
    line = line.substr(a, b - a + 1);
    if (in_list || (line.rfind("unlocked", 0) == 0 && line.find('=') != std::string::npos &&
                    line.find('[') != std::string::npos)) {
      std::string values = in_list ? line : line.substr(line.find('[') + 1);
      in_list = values.find(']') == std::string::npos;
      std::replace(values.begin(), values.end(), ',', ' ');
      std::replace(values.begin(), values.end(), ']', ' ');
      std::istringstream numbers(values);
      std::string number;
      while (numbers >> number) {
        if (const uint32_t id = uint32_t(std::strtoul(number.c_str(), nullptr, 0))) {
          out.emplace(id, 1);  // no time kept
        }
      }
      continue;
    }
    if (line.rfind("[unlocked.", 0) == 0 && line.back() == ']') {
      current = uint32_t(std::strtoul(line.c_str() + 10, nullptr, 10));
      if (current != 0) {
        out.emplace(current, 1);
      }
      continue;
    }
    if (current != 0 && line.rfind("filetime", 0) == 0 && line.find('=') != std::string::npos) {
      const uint64_t time = std::strtoull(line.c_str() + line.find('=') + 1, nullptr, 10);
      out[current] = time != 0 ? time : 1;
    }
  }
  return out;
}

}  // namespace

std::string AchievementLanguage(const std::string& language_setting) {
  const std::string code = Lower(language_setting);
  if (code.empty()) return sbx::SystemLanguage() == "JP" ? "ja" : "en";
  if (code == "en") return "en";
  if (code == "jp") return "ja";
  if (code == "esp") return "es";
  return code;
}

AchievementList ReadAchievements(const std::filesystem::path& content, const std::filesystem::path& addon,
                                 const std::filesystem::path& unlocks, const std::string& language) {
  AchievementList out;
  std::string list_text, pack_text;
  std::map<uint32_t, Entry> list, pack;
  for (const char* build : {"SBX", "ITC"}) {
    const std::filesystem::path folder = Find(content, std::string("ACHIEVEMENTS/") + build);
    const std::filesystem::path file = folder.empty() ? folder : Find(folder, "achievements.xml");
    if (!file.empty() && xml::ReadFile(file, list_text)) {
      list = Entries(list_text, folder);
      out.installed = !list.empty();
      break;
    }
  }
  const std::filesystem::path pack_file = addon.empty() ? addon : Find(addon, "LANGUAGE/ACHIEVEMENTS.xml");
  if (!pack_file.empty() && xml::ReadFile(pack_file, pack_text)) {
    pack = Entries(pack_text, {});
  }
  // As system/achievements.cpp: the pack in the language, the disc's in it,
  // the pack's default, the disc's default, else its first.
  const std::string list_default = DefaultLanguage(list_text), pack_default = DefaultLanguage(pack_text);
  std::set<uint32_t> ids;
  for (const auto& [id, e] : list) ids.insert(id);
  for (const auto& [id, e] : pack) ids.insert(id);
  for (const uint32_t id : ids) {
    const auto l = list.find(id);
    const auto p = pack.find(id);
    AchievementRow row = l != list.end() ? l->second.row : p->second.row;
    const xml::Element* chosen = nullptr;
    if (p != pack.end()) chosen = TextIn(p->second.texts, language);
    if (!chosen && l != list.end()) chosen = TextIn(l->second.texts, language);
    if (!chosen && p != pack.end()) chosen = TextIn(p->second.texts, pack_default);
    if (!chosen && l != list.end()) chosen = TextIn(l->second.texts, list_default);
    if (!chosen && l != list.end() && !l->second.texts.empty()) chosen = &l->second.texts[0];
    if (chosen) {
      SetText(row, *chosen);
    }
    out.rows.push_back(std::move(row));
  }
  // The pack's text for a hidden achievement.
  const std::vector<xml::Element> root = xml::Elements(pack_text, "Achievements");
  if (!root.empty()) {
    const std::vector<xml::Element> secret = xml::Elements(root[0].body, "Secret");
    if (!secret.empty()) {
      const std::vector<xml::Element> texts = xml::Elements(secret[0].body, "Text");
      const xml::Element* t = TextIn(texts, language);
      if (!t) t = TextIn(texts, pack_default);
      if (!t && !texts.empty()) t = &texts[0];
      if (t) {
        out.secret_name = xml::Attribute(t->head, "Name");
        out.secret_description = xml::Attribute(t->head, "Description");
      }
    }
  }
  const std::map<uint32_t, uint64_t> unlocked = ReadUnlocks(unlocks);
  for (AchievementRow& row : out.rows) {
    if (const auto it = unlocked.find(row.id); it != unlocked.end()) {
      row.unlocked = it->second;
    }
  }
  return out;
}

namespace {

struct Picture {
  ImTextureData* texture = nullptr;
  bool failed = false;
};

ImTextureData* PictureOf(const std::filesystem::path& path) {
  static std::map<std::string, Picture> pictures;
  if (path.empty() || (ImGui::GetIO().BackendFlags & ImGuiBackendFlags_RendererHasTextures) == 0) {
    return nullptr;
  }
  const std::u8string name = path.u8string();
  Picture& picture = pictures[std::string(name.begin(), name.end())];
  if (picture.texture != nullptr || picture.failed) {
    return picture.texture;
  }
  picture.failed = true;
  SDL_Surface* loaded = SDL_LoadPNG(reinterpret_cast<const char*>(name.c_str()));
  if (loaded == nullptr) {
    return nullptr;
  }
  SDL_Surface* pixels = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32);
  SDL_DestroySurface(loaded);
  if (pixels == nullptr) {
    return nullptr;
  }
  ImTextureData* texture = IM_NEW(ImTextureData)();
  texture->Create(ImTextureFormat_RGBA32, pixels->w, pixels->h);
  for (int y = 0; y < pixels->h; y++) {
    std::memcpy(texture->GetPixelsAt(0, y),
                static_cast<const uint8_t*>(pixels->pixels) + size_t(y) * size_t(pixels->pitch),
                size_t(pixels->w) * 4);
  }
  SDL_DestroySurface(pixels);
  texture->SetStatus(ImTextureStatus_WantCreate);
  ImGui::RegisterUserTexture(texture);
  picture.texture = texture;
  picture.failed = false;
  return texture;
}

// A Windows file time as a local date; empty for an unlock without one.
std::string Day(uint64_t file_time) {
  constexpr uint64_t kFrom1601 = 116'444'736'000'000'000ULL;
  if (file_time <= kFrom1601) {
    return {};
  }
  const std::time_t seconds = std::time_t((file_time - kFrom1601) / 10'000'000);
  std::tm local{};
#ifdef _WIN32
  localtime_s(&local, &seconds);
#else
  localtime_r(&seconds, &local);
#endif
  char text[16];
  std::strftime(text, sizeof(text), "%Y-%m-%d", &local);
  return text;
}

}  // namespace

void DrawAchievements(const AchievementList& list, float bottom_reserve) {
  if (list.rows.empty()) {
    ImGui::TextDisabled("%s", L("No achievements: install the game to get its list."));
    return;
  }
  uint32_t count = 0, points = 0, total = 0;
  for (const AchievementRow& row : list.rows) {
    total += row.points;
    if (row.unlocked != 0) {
      count++;
      points += row.points;
    }
  }
  ImGui::Text(L("%u of %zu unlocked, %u of %u points"), count, list.rows.size(), points, total);
  if (!list.installed) {
    ImGui::SameLine();
    ImGui::TextDisabled("%s", L("(no pictures: install the game to get them)"));
  }
  const float size = ImGui::GetFontSize() * 2.5f;
  if (!ImGui::BeginTable("achievements", 3,
                         ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY,
                         ImVec2(0, -bottom_reserve))) {
    return;
  }
  ImGui::TableSetupColumn("##picture", ImGuiTableColumnFlags_WidthFixed, size);
  ImGui::TableSetupColumn("##text", ImGuiTableColumnFlags_WidthStretch);
  ImGui::TableSetupColumn("##points", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("0000-00-00").x);
  for (const AchievementRow& row : list.rows) {
    const bool unlocked = row.unlocked != 0;
    const bool secret = !unlocked && row.hidden();
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    if (ImTextureData* texture = secret ? nullptr : PictureOf(row.picture)) {
      const ImVec4 tint = unlocked ? ImVec4(1, 1, 1, 1) : ImVec4(0.45f, 0.45f, 0.45f, 0.8f);
      ImGui::ImageWithBg(texture->GetTexRef(), ImVec2(size, size), ImVec2(0, 0), ImVec2(1, 1),
                         ImVec4(0, 0, 0, 0), tint);
    } else {
      ImGui::Dummy(ImVec2(size, size));
    }
    ImGui::TableNextColumn();
    const std::string name = secret ? std::string(L(list.secret_name)) : row.name;
    if (unlocked) {
      ImGui::TextColored(ImVec4(0.45f, 0.8f, 1.0f, 1.0f), "%s", name.c_str());
    } else {
      ImGui::TextUnformatted(name.c_str());
    }
    const std::string text = secret ? std::string(L(list.secret_description))
                              : unlocked || row.locked.empty() ? row.description
                                                               : row.locked;
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
    ImGui::TableNextColumn();
    ImGui::Text("%u", row.points);
    if (unlocked) {
      ImGui::TextDisabled("%s", Day(row.unlocked).c_str());
    }
  }
  ImGui::EndTable();
}

}  // namespace launcher
