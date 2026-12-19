// The SDK's log file taken over, its lines forwarded, settings handed on to
// its cvars, and its cvars listed for the F4 menu (log_sdk.h).

#include "base/log_sdk.h"

#include <memory>
#include <string>
#include <string_view>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/logging/sink.h>
#include <spdlog/sinks/base_sink.h>
#include <spdlog/sinks/rotating_file_sink.h>

#include "base/log.h"

namespace base {

namespace {

// SBX settings that were the SDK's cvars of the same name. The SDK still
// reads these while it's linked, so each value is handed on.
constexpr std::string_view kHandedOver[] = {
    "fullscreen",
    "log_level",
    "half_pixel_offset",
    "audio_maxqframes",
    "audio_mute",
    // The console settings (src/guest/kernel/helpers.cpp).
    "user_language",
    "user_country",
    // Input (src/input/pads.cpp).
    "mnk_mode",
    "mnk_mouse",
    "mnk_sensitivity",
    "guide_button",
    "hid_mappings_file",
    "keybind_a",
    "keybind_b",
    "keybind_x",
    "keybind_y",
    "keybind_left_trigger",
    "keybind_right_trigger",
    "keybind_left_shoulder",
    "keybind_right_shoulder",
    "keybind_lstick_up",
    "keybind_lstick_down",
    "keybind_lstick_left",
    "keybind_lstick_right",
    "keybind_lstick_press",
    "keybind_rstick_up",
    "keybind_rstick_down",
    "keybind_rstick_left",
    "keybind_rstick_right",
    "keybind_rstick_press",
    "keybind_dpad_up",
    "keybind_dpad_down",
    "keybind_dpad_left",
    "keybind_dpad_right",
    "keybind_back",
    "keybind_start",
    "keybind_guide",
};

bool HandedOver(std::string_view name) {
  for (std::string_view handed : kHandedOver) {
    if (handed == name) {
      return true;
    }
  }
  return false;
}

bool SdkHas(std::string_view name) {
  for (const rex::cvar::FlagEntry& entry : rex::cvar::GetRegistry()) {
    if (entry.name == name) {
      return true;
    }
  }
  return false;
}

void HandOn(const sbx::SettingBase& setting) {
  if (!HandedOver(setting.name()) || !SdkHas(setting.name())) {
    return;
  }
  const std::string name(setting.name());
  if (!rex::cvar::SetFlagByName(name, setting.ValueText())) {
    SBX_LOG_WARN("settings: the SDK didn't take {} = {}", name, setting.ValueText());
  }
}

LogLevel FromSpdlog(spdlog::level::level_enum level) {
  switch (level) {
    case spdlog::level::trace:
    case spdlog::level::debug: return LogLevel::kDebug;
    case spdlog::level::info: return LogLevel::kInfo;
    case spdlog::level::warn: return LogLevel::kWarn;
    default: return LogLevel::kError;
  }
}

// The SDK's loggers filter by its log_level, which is ours handed on.
class ForwardSink : public spdlog::sinks::base_sink<spdlog::details::null_mutex> {
 protected:
  void sink_it_(const spdlog::details::log_msg& msg) override {
    const LogLevel level = FromSpdlog(msg.level);
    if (!LogEnabled(level)) {
      return;
    }
    WriteLogLine(level, std::string_view(msg.logger_name.data(), msg.logger_name.size()),
                 std::string_view(msg.payload.data(), msg.payload.size()));
  }
  void flush_() override {}
};

sbx::SettingType TypeOf(rex::cvar::FlagType type) {
  switch (type) {
    case rex::cvar::FlagType::Boolean:
      return sbx::SettingType::kBool;
    case rex::cvar::FlagType::Int32:
    case rex::cvar::FlagType::Int64:
    case rex::cvar::FlagType::Uint32:
    case rex::cvar::FlagType::Uint64:
      return sbx::SettingType::kInt;
    case rex::cvar::FlagType::Double:
      return sbx::SettingType::kDouble;
    default:
      return sbx::SettingType::kString;
  }
}

sbx::SettingSource SourceOf(rex::cvar::Source source) {
  switch (source) {
    case rex::cvar::Source::kConfig:
      return sbx::SettingSource::kConfig;
    case rex::cvar::Source::kEnvironment:
      return sbx::SettingSource::kEnvironment;
    case rex::cvar::Source::kCommandLine:
      return sbx::SettingSource::kCommandLine;
    case rex::cvar::Source::kRuntime:
      return sbx::SettingSource::kRuntime;
    default:
      return sbx::SettingSource::kDefault;
  }
}

}  // namespace

void TakeOverSdkLogFile() {
  std::shared_ptr<spdlog::sinks::rotating_file_sink_mt> sdk_file;
  if (auto core = rex::GetLogger(rex::log::core())) {
    for (const auto& sink : core->sinks()) {
      if (auto file = std::dynamic_pointer_cast<spdlog::sinks::rotating_file_sink_mt>(sink)) {
        sdk_file = file;
      }
    }
  }
  if (!sdk_file) {
    // Without the SDK's file there's no name to take: our lines go nowhere.
    StartLogFile("", "off");
    return;
  }
  // Removed and turned off: a category the SDK registers later (such as "sys")
  // still gets the file sink. The SDK keeps the file open, unused.
  sdk_file->set_level(spdlog::level::off);
  rex::RemoveSink(sdk_file);
  rex::AddSink(std::make_shared<ForwardSink>());
  StartLogFile(sdk_file->filename(), LogLevelName());
}

void HandSettingsToSdk() {
  static bool done = false;
  if (done) {
    return;
  }
  done = true;
  for (const sbx::SettingBase* setting : sbx::settings::All()) {
    HandOn(*setting);
  }
  sbx::settings::AddChangeListener([](const sbx::SettingBase& setting) {
    if (setting.name() == "log_level") {
      SetLogLevel(setting.ValueText());
    }
    HandOn(setting);
  });
}

std::vector<SdkFlag> SdkFlags() {
  std::vector<SdkFlag> flags;
  for (const rex::cvar::FlagEntry& entry : rex::cvar::GetRegistry()) {
    if (entry.type == rex::cvar::FlagType::Command) {
      continue;
    }
    SdkFlag& flag = flags.emplace_back();
    flag.name = entry.name;
    flag.category = entry.category;
    flag.description = entry.description;
    flag.default_value = entry.default_value;
    flag.type = TypeOf(entry.type);
    flag.source = SourceOf(entry.source);
    flag.restart = entry.lifecycle == rex::cvar::Lifecycle::kRequiresRestart ||
                   entry.lifecycle == rex::cvar::Lifecycle::kInitOnly;
    flag.init_only = entry.lifecycle == rex::cvar::Lifecycle::kInitOnly;
    flag.min = entry.constraints.min;
    flag.max = entry.constraints.max;
    flag.allowed = entry.constraints.allowed_values;
    flag.value = entry.getter;
  }
  return flags;
}

bool SetSdkFlag(const std::string& name, const std::string& value) {
  return rex::cvar::SetFlagByName(name, value);
}

}  // namespace base
