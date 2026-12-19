// What SBX's log and settings still share with ReXGlue while it is linked;
// nothing else in base/ uses the SDK, and this file goes at the cut.
//
// - The SDK names and opens the log file (logs/<app>_<n>.log); ours takes it
//   over and the SDK's own lines are forwarded into ours.
// - Settings that were ReXGlue cvars (fullscreen, log_level, the audio and
//   input ones) are SBX's now, with the same names; their values are handed
//   on to the SDK's cvars, which the SDK still reads while linked.
// - The F4 menu's ReXGlue tab lists the SDK's other cvars through here.

#pragma once

#include "base/settings.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace base {

// Call after the SDK opened its log file.
void TakeOverSdkLogFile();

// Sets each handed-over SDK cvar from the SBX setting of its name, now and on
// every change. Call once after the settings file is read and before the SDK
// reads its own (SbxApp::OnConfigurePaths).
void HandSettingsToSdk();

// One of the SDK's cvars, for the F4 menu.
struct SdkFlag {
  std::string name;
  std::string category;
  std::string description;
  std::string default_value;
  sbx::SettingType type = sbx::SettingType::kString;
  sbx::SettingSource source = sbx::SettingSource::kDefault;
  bool restart = false;    // applies after a restart
  bool init_only = false;  // can only be set before the SDK finishes starting
  std::optional<double> min, max;    // numbers' range
  std::vector<std::string> allowed;  // a string's values, if listed
  std::function<std::string()> value;
};

// The SDK's cvars, commands left out, in its registration order.
std::vector<SdkFlag> SdkFlags();

// False if the SDK rejects the value.
bool SetSdkFlag(const std::string& name, const std::string& value);

}  // namespace base
