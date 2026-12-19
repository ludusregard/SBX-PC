// SBX's achievements: the unlocks the game writes, kept in a TOML file of the
// same form and place as ReXGlue's (so unlocks carry over), with names,
// descriptions and pictures from the achievements list the launcher writes at
// install time (ASSETS/ACHIEVEMENTS/<SBX|ITC>/achievements.xml and its PNGs).
// The language pack's ADDON_DATA/LANGUAGE/ACHIEVEMENTS.xml (same form) gives
// the texts in more languages: its text in the chosen language first, then
// the disc's, then the pack's default language, then the disc's own.
// Each unlock queues a pop-up for the overlay (renderer/overlay_system.cpp),
// which also lists them all (F4's Achievements tab).
//
// Any thread. The list and the unlocks are read on first use.

#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace sbx::achievements {

struct Achievement {
  uint32_t id = 0;
  uint32_t points = 0;
  uint32_t flags = 0;
  std::string name;
  std::string description;
  std::string locked_description;
  std::filesystem::path picture;  // Empty if there's none.
  // Not shown before it unlocks (no "shown locked" flag, 0x8): its texts are
  // SecretTexts() until then.
  bool hidden = false;
};

struct Texts {
  std::string name, description;
};

// Where the list is: the game data root (ACHIEVEMENTS/...). Set before first
// use; the archive's data root if not.
void SetDataRoot(const std::filesystem::path& root);
// Where the unlocks are: <root>/achievements/<title id>.toml, as ReXGlue keeps
// them in its user data folder. Set before first use; if not, the profile's
// folder (base/paths.h), else the saves' folder (game::files::ContentRoot).
void SetUnlockRoot(const std::filesystem::path& root);

// The game's title id (the unlock file's name).
constexpr uint32_t kTitleId = 0x474507D1;

// Records `id` as unlocked now and queues its pop-up, the first time. False
// if it already was, or the id is 0.
bool Unlock(uint32_t id);

bool IsUnlocked(uint32_t id);
// 0 if not unlocked: Windows file time (100 ns since 1601).
uint64_t UnlockTime(uint32_t id);

std::vector<Achievement> List();
// What a hidden achievement shows until it unlocks, in the chosen language.
Texts SecretTexts();
std::optional<Achievement> Find(uint32_t id);

// The overlay: the oldest unlock not yet shown as a pop-up (its entry from
// the list, or one with only its id). At most 32 wait.
std::optional<Achievement> TakePopup();

// Windows file time as Unix seconds.
int64_t UnixSeconds(uint64_t file_time);

// The unlocks file's text for these unlocks (id, file time), as ReXGlue writes it.
std::string UnlocksText(const std::vector<std::pair<uint32_t, uint64_t>>& unlocks);
// The unlocks in a file's text: ReXGlue's tables ([unlocked.<id>] filetime =
// <time>) or its older list (unlocked = [ids], taken as unlocked at `now`).
std::vector<std::pair<uint32_t, uint64_t>> ParseUnlocks(const std::string& text, uint64_t now);
// The achievements in an achievements.xml's text, texts in `language` (else
// the file's default language, else the first given); pictures in `folder`.
std::vector<Achievement> ParseList(const std::string& text, const std::string& language,
                                   const std::filesystem::path& folder);
// The language pack's texts (an ACHIEVEMENTS.xml's text) put over `list` by the
// order above; its achievements `list` lacks are added (without pictures).
void MergeTexts(std::vector<Achievement>& list, const std::string& list_text,
                const std::string& pack_text, const std::string& language);
// A pack's <Secret> texts in `language` (else its default language, else the
// first); English if it has none.
Texts ParseSecret(const std::string& pack_text, const std::string& language);

// Tests only: forgets what was read and the roots, so the next call reads the
// files again.
void ResetForTest();

}  // namespace sbx::achievements
