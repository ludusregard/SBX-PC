// Which settings file a setting is kept in: the player's profile (their
// preferences: controls, gameplay features, camera, HUD, music and
// mix) or the PC's (language, graphics, display, window, performance, audio device,
// paths, mods, network setup, logging, debugging, overrides). The PC's
// sbx.toml holds every setting and is the default a profile's value
// overrides. Decided here only, by F4 tab and group with a few per-setting
// exceptions. Header only: the launcher reads it through --engine-info.

#pragma once

#include <string_view>

namespace sbx::settings {

inline bool ProfileScoped(std::string_view tab, std::string_view group, std::string_view name) {
  // The PC's, though their group is the player's: the audio device's queue
  // depth, the controller mappings file, the online backend and socket setup,
  // the game's language (one for every profile).
  if (name == "audio_maxqframes" || name == "hid_mappings_file" || name == "language" || name == "online_backend" ||
      name == "online_socket_fixes") {
    return false;
  }
  // The player's, though their group is the PC's: the camera's field of
  // view and how steering input is sampled.
  if (name == "camera_fov" || name == "subtick_input" || name == "subtick_input_sensitivity") {
    return true;
  }
  if (tab == "Game") {
    return group == "Title" || group == "Cars" || group == "Saves" || group == "Language" ||
           group == "Audio" || group == "Achievements";
  }
  if (tab == "Online") {
    return group == "General";  // the name and region
  }
  if (tab == "ReXGlue") {
    // Input and its subgroups (key binds); the console's language and country.
    return group == "Input" || group.starts_with("Input/") || group == "Kernel";
  }
  return false;
}

}  // namespace sbx::settings
