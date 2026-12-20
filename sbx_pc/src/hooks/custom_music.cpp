// Custom music: when the game picks its music, a roll decides whether a track
// from ADDON_DATA/CUSTOM_MUSIC/<CATEGORY>/ plays in its place. The swap happens
// where the music's XMA is decoded (src/hooks/xma.cpp). See docs/custom_music.md.
//
// Every music change goes through Bgm::Load (sub_82106540, r4 the bank's
// name); its return address (passed by its native callers) gives the category:
//
//   (menu)    0x82107B38  sub_82107A38: the front end's BGM_SYSTEM, which
//                         holds four songs (below) and is loaded once
//   ROAMING   0x82173D80  Music::PlayRoaming (sub_82173C70): bgm_tmp_06, or
//                         one of bgm_tmp_07, 01, 15, 05, 10 at random
//   BATTLE    0x8217424C  Music::PlayRequested (sub_821741B8), a battle with
//                         no special music: bgm_tmp_07, 01 or 15
//             0x8217427C  rival class 1: bgm_tmp_10
//             0x821742AC  rival class 2: bgm_tmp_05
//   BOSS      0x821742DC  rival class 3 (other ids): bgm_tmp_03
//             0x8217430C  rival class 3 (383-390) or 4: bgm_tmp_09
//             0x8217433C  rival class 3 (392-397) or 4 (391): bgm_tmp_17
//             0x8217436C  rival 398: bgm_tmp_11
//             0x8217439C  rival class 5: bgm_tmp_16
//   (race)    0x82174C84  sub_82174AD0: bgm_tmp_14 if the race was won, else
//                         bgm_tmp_08 (entry 11 or 12 of the table at
//                         0x82609334), so RACE_WIN or RACE_LOSE by the name
//   RACE_WIN  0x82262678  sub_822624F0: bgm_tmp_14
//   RACE_LOSE 0x822626B0  the same: bgm_tmp_08
//
// Never replaced: the music select (0x821B8788, sub_821B8580: the player's
// own pick) and SB_SYSTEM_SE at boot (0x82110280, sub_82110180). The roll uses
// our own random numbers so the game's stay as they were, for replays.

#include "hooks/custom_music.h"

#include "audio/music/library.h"
#include "audio/music/track.h"
#include "base/launch.h"
#include "base/settings.h"
#include "game/game_modes.h"
#include "guest.h"

#include "base/log.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <vector>

SBX_SETTING_BOOL(custom_music, true, "Game", "Audio",
                 "Plays tracks from ADDON_DATA/CUSTOM_MUSIC. Experimental.");
SBX_SETTING_DOUBLE(new_music_roll, 0.0, "Game", "Audio",
                   "Chance (0-1) a custom track plays, where metadata.xml sets none.");
SBX_SETTING_BOOL(custom_music_shuffle, true, "Game", "Audio",
                 "Plays another track instead of looping.");
SBX_SETTING_BOOL(custom_music_playlist, true, "Game", "Audio",
                 "Every track in a folder plays once before any repeats.");
SBX_SETTING_BOOL(custom_music_log, false, "Logging", "Audio", "Music loads and track starts.");
SBX_SETTING_BOOL(custom_music_adaptive_volume, true, "Game", "Audio",
                 "Matches each track's loudness to the game's music.");

namespace {

// Not a category itself: each BGM_SYSTEM song has its own (MenuSong).
constexpr const char* kMenuBank = "MENU";
// RACE_WIN or RACE_LOSE by the bank's name.
constexpr const char* kRaceEnd = "RACE_END";
// Bgm::Load's list of bank names (BGM_SYSTEM and bgm_tmp_01-17).
constexpr uint32_t kBankNames = 0x820069B0;

struct CallSite {
  uint32_t return_address;
  const char* category;
};

constexpr CallSite kCallSites[] = {
    {0x82107B38, kMenuBank},   {0x82173D80, "ROAMING"},   {0x8217424C, "BATTLE"},
    {0x8217427C, "BATTLE"},    {0x821742AC, "BATTLE"},    {0x821742DC, "BOSS"},
    {0x8217430C, "BOSS"},      {0x8217433C, "BOSS"},      {0x8217436C, "BOSS"},
    {0x8217439C, "BOSS"},      {0x82174C84, kRaceEnd},    {0x82262678, "RACE_WIN"},
    {0x822626B0, "RACE_LOSE"},
};

// BGM_SYSTEM's four songs, from the disc's BGM_SYSTEM.xwb: CRC-32 of the first
// 2048 bytes, the wave's length, the category. The game starts them by cue
// without loading the bank again, so each start rolls for itself.
struct MenuSong {
  uint32_t crc;
  uint32_t size;
  const char* category;
};
constexpr MenuSong kMenuSongs[] = {
    {0xE3A47B25, 0x1BD000, "MENU_COURSE"},   // wave 0
    {0xE66C2C17, 0x0BA800, "MENU_MAIN"},     // wave 1
    {0xC448EE59, 0x18F800, "MENU_GENERAL"},  // wave 2
    {0x4FEB9978, 0x12B000, "MENU_STORY"},    // wave 3
};

const std::vector<std::string> kCategories = {"MENU_COURSE", "MENU_MAIN", "MENU_GENERAL",
                                              "MENU_STORY",  "ROAMING",   "BATTLE",
                                              "BOSS",        "RACE_WIN",  "RACE_LOSE"};

uint32_t Crc32(const uint8_t* data, size_t size) {
  uint32_t crc = 0xFFFFFFFF;
  for (size_t i = 0; i < size; i++) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; bit++) {
      crc = (crc >> 1) ^ (0xEDB88320 & (0 - (crc & 1)));
    }
  }
  return ~crc;
}

// Index into kMenuSongs, or -1. By its first bytes, else by its length.
int MenuSong(const uint8_t* data, uint32_t size, uint32_t* crc_out) {
  const uint32_t crc = data ? Crc32(data, std::min<uint32_t>(size, 2048)) : 0;
  *crc_out = crc;
  for (int i = 0; i < 4; i++) {
    if (kMenuSongs[i].crc == crc) {
      return i;
    }
  }
  for (int i = 0; i < 4; i++) {
    if (kMenuSongs[i].size == size) {
      return i;
    }
  }
  return -1;
}

const char* CategoryOf(uint32_t return_address) {
  for (const auto& site : kCallSites) {
    if (site.return_address == return_address) {
      return site.category;
    }
  }
  return nullptr;
}

std::string Fixed2(double v) {
  char text[32];
  std::snprintf(text, sizeof(text), "%.2f", v);
  return text;
}

std::mutex g_mutex;
audio::music::Library g_library;
// Mixed seed so no two runs start the same even where random_device is weak.
std::mt19937 MakeRandom() {
  const auto wall = std::chrono::system_clock::now().time_since_epoch().count();
  const auto steady = std::chrono::steady_clock::now().time_since_epoch().count();
  int local = 0;
  std::random_device device;
  std::seed_seq seed{device(),
                     device(),
                     uint32_t(wall),
                     uint32_t(uint64_t(wall) >> 32),
                     uint32_t(steady),
                     uint32_t(uint64_t(steady) >> 32),
                     uint32_t(reinterpret_cast<uintptr_t>(&local))};
  return std::mt19937(seed);
}
std::mt19937 g_random = MakeRandom();
// For the shuffle.
std::string g_category;
// The last Bgm::Load's choice (none: the game's music), and its track not yet
// taken by a starting sound.
std::optional<audio::music::Choice> g_current;
std::unique_ptr<audio::music::Track> g_pending;
uint32_t g_input = 0;  // the XMA input of the sound that took it
bool g_menu_bank = false;  // BGM_SYSTEM is the loaded bank: each sound rolls as it starts
// Playlist: each category's tracks played this round (for the whole session).
std::map<std::string, std::vector<std::filesystem::path>> g_played;

// The category's playlist round, or nullptr with the playlist off. Lock held.
std::vector<std::filesystem::path>* Played(const std::string& category) {
  return SBX_GET(custom_music_playlist) ? &g_played[category] : nullptr;
}

std::string GuestString(uint8_t* base, uint32_t address, uint32_t max) {
  std::string s;
  for (uint32_t i = 0; address && i < max; i++) {
    const char c = char(guest::LoadU8(base, address + i));
    if (!c) {
      break;
    }
    s += c;
  }
  return s;
}

std::unique_ptr<audio::music::Track> Open(const audio::music::Choice& choice) {
  std::string error;
  auto track = audio::music::Track::Open(choice.path, &error);
  if (!track) {
    SBX_LOG_ERROR("custom_music: {} {}; the game's music plays", choice.name, error);
    return nullptr;
  }
  track->SetRegion(choice.loop_in, choice.loop_out);
  track->SetGain(choice.gain);
  return track;
}

// kBankNames: 18 strings, 12 bytes apart.
uint32_t BankNameAddress(uint8_t* base, const std::string& name) {
  for (uint32_t i = 0; i < 18; i++) {
    const uint32_t address = kBankNames + i * 12;
    if (audio::music::SameName(GuestString(base, address, 12), name)) {
      return address;
    }
  }
  return 0;
}

// A menu folder can only list BGM_SYSTEM: its four songs share one bank.
bool ValidGame(const std::string& category, const std::string& name) {
  if (category.starts_with("MENU_")) {
    return audio::music::SameName(name, "BGM_SYSTEM");
  }
  for (int i = 1; i <= 17; i++) {
    char bank[16];
    std::snprintf(bank, sizeof(bank), "bgm_tmp_%02d", i);
    if (audio::music::SameName(name, bank)) {
      return true;
    }
  }
  return false;
}

// Returns the guest address of another bank's name to load instead, or 0.
// The open is under the lock on purpose: a music sound starting meanwhile
// (TakeTrack, audio thread) waits for it rather than playing the game's track.
uint32_t Choose(uint8_t* base, uint32_t from, const std::string& bank) {
  std::lock_guard lock(g_mutex);
  g_current.reset();
  g_pending.reset();
  g_input = 0;
  g_category.clear();
  g_menu_bank = false;
  const char* category = CategoryOf(from);
  if (category && std::strcmp(category, kRaceEnd) == 0) {
    category = audio::music::SameName(bank, "bgm_tmp_14") ? "RACE_WIN" : "RACE_LOSE";
  }
  if (!category) {
    SBX_LOG_INFO_IF(custom_music_log,
                    "custom_music: {} (from {:08X}): not a category; the game's", bank, from);
    return 0;
  }
  if (!SBX_GET(custom_music)) {
    SBX_LOG_INFO_IF(custom_music_log,
                    "custom_music: {} (from {:08X}, {}): off; the game's", bank, from, category);
    return 0;
  }
  if (std::strcmp(category, kMenuBank) == 0) {
    g_menu_bank = true;
    SBX_LOG_INFO_IF(custom_music_log,
                    "custom_music: {} (from {:08X}): the menu bank; each of its songs rolls as it "
                    "starts",
                    bank, from);
    return 0;
  }
  const double chance = g_library.Chance(category, SBX_GET(new_music_roll));
  const double roll = std::uniform_real_distribution<double>(0.0, 1.0)(g_random);
  std::string rolled =
      chance > 0 ? "rolled " + Fixed2(roll) + ", chance " + Fixed2(chance)
                 : std::string("nothing to pick, or no chance set");
  std::optional<audio::music::Choice> choice;
  if (chance > 0 && roll < chance) {
    choice = g_library.Pick(category, g_random, nullptr, Played(category));
  } else if (g_library.GameWeight(category, bank) > 0) {
    SBX_LOG_INFO_IF(custom_music_log,
                    "custom_music: {} (from {:08X}, {}): the game's ({})", bank, from, category,
                    rolled);
    return 0;
  } else {
    // The game's pick is blocked: another song of the folder.
    auto other = g_library.PickSubstitute(category, bank, g_random, Played(category));
    if (!other) {
      SBX_LOG_INFO_IF(custom_music_log,
                      "custom_music: {} (from {:08X}, {}): blocked, but nothing else can play; "
                      "it plays",
                      bank, from, category);
      return 0;
    }
    if (!other->custom) {
      const uint32_t address = BankNameAddress(base, other->game);
      if (!address) {
        SBX_LOG_ERROR("custom_music: {} isn't in Bgm::Load's list; {} plays", other->game, bank);
        return 0;
      }
      SBX_LOG_INFO_IF(custom_music_log,
                      "custom_music: {} (from {:08X}, {}): blocked; the game's {} instead", bank,
                      from, category, other->game);
      return address;
    }
    choice = std::move(other->custom);
    rolled = "blocked";
  }
  if (!choice) {
    return 0;
  }
  g_pending = Open(*choice);
  if (!g_pending) {
    return 0;
  }
  SBX_LOG_INFO_IF(custom_music_log,
                  "custom_music: {} (from {:08X}, {}): {} instead ({})", bank, from, category,
                  choice->name, rolled);
  g_current = std::move(choice);
  g_category = category;
  return 0;
}

// Called with the lock held.
std::unique_ptr<audio::music::Track> RollMenuSong(uint32_t input, const uint8_t* data,
                                                  uint32_t size) {
  g_current.reset();
  g_pending.reset();
  g_category.clear();
  g_input = 0;
  uint32_t crc = 0;
  const int song = MenuSong(data, size, &crc);
  if (song < 0) {
    SBX_LOG_INFO_IF(custom_music_log,
                    "custom_music: a stereo sound in the menu bank ({:08X}, {} bytes, CRC {:08X}) "
                    "isn't one of its four songs; the game's",
                    input, size, crc);
    return nullptr;
  }
  const char* category = kMenuSongs[song].category;
  const double chance = g_library.Chance(category, SBX_GET(new_music_roll));
  const double roll = std::uniform_real_distribution<double>(0.0, 1.0)(g_random);
  std::string rolled =
      chance > 0 ? "rolled " + Fixed2(roll) + ", chance " + Fixed2(chance)
                 : std::string("nothing to pick, or no chance set");
  std::optional<audio::music::Choice> choice;
  if (chance > 0 && roll < chance) {
    choice = g_library.Pick(category, g_random, nullptr, Played(category));
  } else if (g_library.GameWeight(category, "BGM_SYSTEM") > 0) {
    SBX_LOG_INFO_IF(custom_music_log,
                    "custom_music: menu song {} ({}): the game's ({})", song, category, rolled);
    return nullptr;
  } else {
    // Blocked: one of the folder's tracks (no other game song can play here).
    auto other = g_library.PickSubstitute(category, "BGM_SYSTEM", g_random, Played(category));
    if (!other || !other->custom) {
      SBX_LOG_INFO_IF(custom_music_log,
                      "custom_music: menu song {} ({}): blocked, but the folder has no tracks; it "
                      "plays",
                      song, category);
      return nullptr;
    }
    choice = std::move(other->custom);
    rolled = "blocked";
  }
  if (!choice) {
    return nullptr;
  }
  auto track = Open(*choice);
  if (!track) {
    return nullptr;
  }
  SBX_LOG_INFO_IF(custom_music_log,
                  "custom_music: menu song {} ({}): {} instead ({})", song, category, choice->name,
                  rolled);
  g_current = std::move(choice);
  g_category = category;
  g_input = input;
  return track;
}

}  // namespace

namespace custom_music {

void SetGameDataRoot(const std::filesystem::path& root) {
  if (!SBX_GET(custom_music)) {
    SBX_LOG_INFO("custom_music: off (--custom_music=false)");
    return;
  }
  std::lock_guard lock(g_mutex);
  g_library.Scan(sbx::launch::LayerParent(root, "ADDON_DATA") / "ADDON_DATA" / "CUSTOM_MUSIC", kCategories,
                 [](audio::music::Library::Level level, const std::string& message) {
                   switch (level) {
                     case audio::music::Library::Level::kInfo:
                       SBX_LOG_INFO("custom_music: {}", message);
                       break;
                     case audio::music::Library::Level::kWarning:
                       SBX_LOG_WARN("custom_music: {}", message);
                       break;
                     case audio::music::Library::Level::kError:
                       SBX_LOG_ERROR("custom_music: {}", message);
                       break;
                   }
                 },
                 ValidGame, SBX_GET(custom_music_adaptive_volume));
  g_played.clear();
}

std::unique_ptr<audio::music::Track> TakeTrack(uint32_t input, const uint8_t* data, uint32_t size,
                                               uint32_t sample_rate, uint32_t channels,
                                               uint32_t ahead) {
  std::unique_ptr<audio::music::Track> track;
  std::string name;
  {
    std::lock_guard lock(g_mutex);
    if (g_menu_bank) {
      track = RollMenuSong(input, data, size);
      if (!track) {
        return nullptr;
      }
      name = g_current->name;
    } else if (!g_current) {
      return nullptr;
    } else {
      name = g_current->name;
      if (g_pending) {
        track = std::move(g_pending);
        g_input = input;
      } else if (input == g_input) {
        // The same music started again: the same track, from the start.
        track = Open(*g_current);
        if (track && Logging()) {
          SBX_LOG_INFO("custom_music: {} restarted", name);
        }
      } else {
        if (Logging()) {
          SBX_LOG_INFO("custom_music: another stereo sound ({:08X}) while {} plays; the game's",
                       input, name);
        }
        return nullptr;
      }
    }
  }
  if (!track) {
    return nullptr;
  }
  if (!track->Begin(sample_rate, channels, ahead)) {
    SBX_LOG_ERROR("custom_music: {} can't be decoded to {} Hz, {} channel(s); the game's music "
                  "plays",
                  name, sample_rate, channels);
    return nullptr;
  }
  if (Logging()) {
    SBX_LOG_INFO("custom_music: {} starts ({} Hz, {} channel(s))", name, sample_rate, channels);
  }
  return track;
}

std::unique_ptr<audio::music::Track> NextTrack(uint32_t sample_rate, uint32_t channels,
                                               uint32_t ahead) {
  if (!SBX_GET(custom_music_shuffle)) {
    return nullptr;
  }
  std::unique_ptr<audio::music::Track> track;
  std::string name;
  {
    std::lock_guard lock(g_mutex);
    if (!g_current || g_category.empty()) {
      return nullptr;
    }
    auto choice = g_library.Pick(g_category, g_random, &g_current->path, Played(g_category));
    if (!choice) {
      return nullptr;
    }
    track = Open(*choice);
    if (!track) {
      return nullptr;
    }
    name = choice->name;
    SBX_LOG_INFO("custom_music: {} ({}): {} ended; {} next", g_category,
                 SBX_GET(custom_music_playlist) ? "playlist" : "shuffle", g_current->name, name);
    g_current = std::move(choice);
  }
  if (!track->Begin(sample_rate, channels, ahead)) {
    SBX_LOG_ERROR("custom_music: {} can't be decoded to {} Hz, {} channel(s); looping instead",
                  name, sample_rate, channels);
    return nullptr;
  }
  return track;
}

bool Shuffle() {
  return SBX_GET(custom_music_shuffle);
}

bool Logging() {
  return SBX_GET(custom_music_log);
}

}  // namespace custom_music

// Bgm::Load (sub_82106540): r4 the bank's name, swapped when the game's pick is blocked.
uint32_t custom_music::LoadBgm(guest::Guest& g, uint32_t kind, uint32_t name, uint32_t flag,
                               uint32_t caller) {
  uint8_t* base = g.base;
  const uint32_t other = Choose(base, caller, GuestString(base, name, 32));
  if (other) {
    name = other;
  }
  return game::BgmLoadBanks(g, kind, name, flag);
}

extern "C" GUEST_FUNC(sub_82106540) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = custom_music::LoadBgm(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, uint32_t(ctx.lr));
}
