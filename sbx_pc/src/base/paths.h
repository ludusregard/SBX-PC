// The player's profile folder (the launcher's --profile): its settings file,
// its saves and its achievements. Without --profile every one is empty and
// the engine uses the paths it always has (sbx.toml next to the engine, the
// saves and unlocks in app::UserDataRoot's default folder).
//
//   <profile>/sbx.toml        the player's settings (base/settings_scope.h),
//                             read over the PC's
//   <profile>/saves/          the saves
//   <profile>/achievements/   the unlocks (system/achievements.h)
//   <profile>/.in_use         this process's id while it runs (the launcher
//                             doesn't change a profile in use)

#pragma once

#include <filesystem>

namespace sbx::paths {

// The --profile folder, absolute; empty without one.
const std::filesystem::path& ProfileFolder();

// ProfileFolder()/sbx.toml; empty without a profile.
std::filesystem::path ProfileSettingsFile();

// ProfileFolder()/saves; empty without a profile.
std::filesystem::path ProfileSaveFolder();

// Writes ProfileFolder()/.in_use with this process's id; nothing without a
// profile. ReleaseProfile, or a normal exit, removes it; a file left by a
// crash names a process that's gone, which the launcher takes as free.
void MarkProfileInUse();
void ReleaseProfile();

}  // namespace sbx::paths
