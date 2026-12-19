#include "base/launch.h"
#include "base/text.h"
#include "movies/movie.h"

#include "guest.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <optional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "base/log.h"
#include "base/settings.h"
#include "hooks/patch_loader.h"
#include "movies/player.h"
#include "renderer/renderer.h"
#include "renderer/state.h"

SBX_SETTING_DECLARE(bool, skip_cutscenes);  // hooks/title_screen.cpp
SBX_SETTING_STRING(movie_language, "", "Game", "Language", "");

namespace movies::movie {

namespace {

// Play and Release run on the main thread, RenderFrame on the render thread,
// which keeps its own reference while it draws (the original's Release waited
// for the frame on the device lock).
std::mutex g_mutex;
std::filesystem::path g_data_root;
std::map<uint32_t, std::shared_ptr<Player>> g_players;

std::shared_ptr<Player> PlayerOf(uint32_t movie) {
  std::lock_guard<std::mutex> lock(g_mutex);
  auto it = g_players.find(movie);
  return it == g_players.end() ? nullptr : it->second;
}

bool CommandDone(uint8_t* base, uint32_t movie) {
  return guest::LoadU32(base, movie + kCommandStatus) == kCommandDone;
}

void SetState(uint8_t* base, uint32_t movie, uint32_t state) {
  guest::StoreU32(base, movie + kState, state);
}

std::string GuestString(uint8_t* base, uint32_t address, uint32_t max) {
  std::string s;
  for (uint32_t i = 0; address && i < max; i++) {
    char c = char(guest::LoadU8(base, address + i));
    if (!c) {
      break;
    }
    s += c;
  }
  return s;
}

// A "game:\"-relative or bare game path under the data root; nothing for another device.
std::optional<std::filesystem::path> HostPath(const std::string& game_path) {
  std::string relative = game_path;
  const std::string kGame = "game:\\";
  if (relative.size() >= kGame.size() &&
      std::equal(kGame.begin(), kGame.end(), relative.begin(),
                 [](char a, char b) { return std::tolower(a) == std::tolower(b); })) {
    relative = relative.substr(kGame.size());
  }
  if (relative.find(':') != std::string::npos || g_data_root.empty()) {
    return std::nullopt;
  }
  std::replace(relative.begin(), relative.end(), '\\', '/');
  std::filesystem::path file = g_data_root / relative;
  // An install keeps each disc's movies under its prefix (SBX_OPENING.wmv).
  file = sbx::launch::PerSourceFile(file.parent_path(), file.filename().string());
  std::error_code error;
  if (!std::filesystem::is_regular_file(file, error)) {
    return std::nullopt;
  }
  return file;
}

using base::Upper;

}  // namespace

std::string Language() {
  std::string language = SBX_GET(movie_language);
  if (language.empty()) {
    language = patch_loader::ActiveLanguage();
  }
  return Upper(language) == "DISC" ? std::string() : language;
}

namespace {

// ADDON_DATA/LANGUAGE/<language>/MOVIE/<stem>.* (any case), or empty.
std::filesystem::path FindIn(const std::filesystem::path& data_root, const std::string& language,
                             const std::string& stem) {
  std::error_code error;
  std::filesystem::path folder = sbx::launch::LayerParent(data_root, "ADDON_DATA");
  for (const std::string& part : {std::string("ADDON_DATA"), std::string("LANGUAGE"), language,
                                  std::string("MOVIE")}) {
    std::filesystem::path next;
    for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
      if (entry.is_directory(error) && Upper(entry.path().filename().string()) == Upper(part)) {
        next = entry.path();
        break;
      }
    }
    if (next.empty()) {
      return {};
    }
    folder = next;
  }
  std::vector<std::filesystem::path> found;
  for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
    if (entry.is_regular_file(error) &&
        Upper(entry.path().stem().string()) == Upper(stem)) {
      found.push_back(entry.path());
    }
  }
  if (found.empty()) {
    return {};
  }
  std::sort(found.begin(), found.end());
  return found.front();
}

}  // namespace

// The language's movie, else the JP folder's (the disc's movies re-encoded:
// a language without its own stage or credits movies uses those), else
// empty for the disc's.
std::filesystem::path FindLocalized(const std::filesystem::path& data_root,
                                    const std::string& stem) {
  std::string language = Language();
  if (language.empty() || data_root.empty()) {
    return {};
  }
  std::filesystem::path found = FindIn(data_root, language, stem);
  if (found.empty() && Upper(language) != "JP") {
    found = FindIn(data_root, "JP", stem);
  }
  return found;
}

void SetDataRoot(const std::filesystem::path& root) {
  g_data_root = root;
}

void Play(uint8_t* base, uint32_t movie, uint32_t path) {
  // As strncpy: the path, then zeros to kPathBytes.
  std::string name = GuestString(base, path, kPathBytes);
  for (uint32_t i = 0; i < kPathBytes; i++) {
    guest::StoreU8(base, movie + kPath + i, i < name.size() ? uint8_t(name[i]) : 0);
  }
  std::shared_ptr<Player> player;
  if (SBX_GET(skip_cutscenes)) {
    // No player, as for a missing file: it ends at once.
    SBX_LOG_INFO("movies: {} skipped (--skip_cutscenes)", name);
  } else {
    std::string stem = name.substr(name.find_last_of("\\/") + 1);
    stem = stem.substr(0, stem.find('.'));
    if (std::filesystem::path localized = FindLocalized(g_data_root, stem); !localized.empty()) {
      std::string error;
      player = Player::Open(localized, &error);
      if (player) {
        SBX_LOG_INFO("movies: {} played from {} ({})", name, localized.string(),
                     player->Codecs());
      } else {
        SBX_LOG_ERROR("movies: {} {}; the disc's plays", localized.string(), error);
      }
    }
    if (!player) {
      std::string error = "isn't in the game's data";
      if (auto file = HostPath(name)) {
        player = Player::Open(*file, &error);
      }
      if (player) {
        SBX_LOG_INFO("movies: {} opened{}", name, player->HasSound() ? "" : " (no sound)");
      } else {
        SBX_LOG_ERROR("movies: {} {}; it ends at once", name, error);
      }
    }
  }
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_players[movie] = player;
  }
  guest::StoreU32(base, movie + kCommandStatus, kCommandDone);
  SetState(base, movie, kLoaded);
}

void Start(uint8_t* base, uint32_t movie) {
  if (!CommandDone(base, movie) || GetState(base, movie) == kNone) {
    return;
  }
  SetState(base, movie, kPlaying);
  if (std::shared_ptr<Player> player = PlayerOf(movie)) {
    player->Start();
    SetSounding(player.get());
  }
}

void Stop(uint8_t* base, uint32_t movie) {
  uint32_t state = GetState(base, movie);
  if (!CommandDone(base, movie) || (state != kPlaying && state != kPaused)) {
    return;
  }
  SetState(base, movie, kLoaded);
  if (std::shared_ptr<Player> player = PlayerOf(movie)) {
    player->Pause();
    SetSounding(nullptr);
  }
}

void Pause(uint8_t* base, uint32_t movie) {
  if (!CommandDone(base, movie) || GetState(base, movie) != kPlaying) {
    return;
  }
  SetState(base, movie, kPaused);
  if (std::shared_ptr<Player> player = PlayerOf(movie)) {
    player->Pause();
  }
}

void Resume(uint8_t* base, uint32_t movie) {
  if (!CommandDone(base, movie) || GetState(base, movie) != kPaused) {
    return;
  }
  SetState(base, movie, kPlaying);
  if (std::shared_ptr<Player> player = PlayerOf(movie)) {
    player->Resume();
  }
}

uint32_t GetState(uint8_t* base, uint32_t movie) {
  return guest::LoadU32(base, movie + kState);
}

void Release(uint8_t* base, uint32_t movie) {
  if (!CommandDone(base, movie) || GetState(base, movie) == kPlaying) {
    return;
  }
  std::shared_ptr<Player> player;
  {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto it = g_players.find(movie);
    if (it == g_players.end()) {
      return;
    }
    player = std::move(it->second);
    g_players.erase(it);
  }
  SetSounding(nullptr);
}

void RenderFrame(uint8_t* base, uint32_t movie) {
  std::shared_ptr<Player> player = PlayerOf(movie);
  if (!player) {
    // Not opened: it ends at once.
    SetState(base, movie, kLoaded);
    return;
  }
  if (const Frame* frame = player->CurrentFrame()) {
    renderer::Renderer_DrawMovie(base, guest::LoadU32(base, renderer::kDevicePointer), frame->width,
                               frame->height, frame->y.data(), frame->u.data(),
                               frame->v.data());
  }
  if (player->Ended()) {
    SetState(base, movie, kLoaded);
  }
}

}  // namespace movies::movie
