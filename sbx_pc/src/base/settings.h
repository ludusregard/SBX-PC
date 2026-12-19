// SBX's own settings, each with a name, default, F4 menu place, description
// and whether it applies live or after a restart. Define one at file scope in
// one .cpp (SBX_SETTING_BOOL and friends); read it from any thread with SBX_GET,
// one relaxed atomic load.
//
// Priority, rising: default, sbx.toml, SBX_<NAME> environment variables (the
// old REX_<NAME> still read, with a warning), the command line, the F4 menu.
// A source never replaces a value a higher one set. These are not ReXGlue
// cvars: main.cpp filters them off the command line before ReXGlue's parser
// sees it, and base/log_sdk.cpp hands the value of one named like a ReXGlue
// cvar on to the SDK. See docs/native-code.md.

#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace sbx {

enum class SettingType : uint8_t { kBool, kInt, kFloat, kDouble, kString };

// When a change takes effect.
enum class Applies : uint8_t {
  kLive,     // read every time it's used
  kRestart,  // read once, at startup or first use
};
inline constexpr Applies kLive = Applies::kLive;
inline constexpr Applies kRestart = Applies::kRestart;

// Where a setting's value came from, in rising priority.
enum class SettingSource : uint8_t {
  kDefault,
  kConfig,       // sbx.toml
  kEnvironment,  // SBX_<NAME> (or the old REX_<NAME>)
  kCommandLine,  // --name=value
  kRuntime,      // the F4 menu or code
};

class SettingBase {
 public:
  SettingBase(const SettingBase&) = delete;
  SettingBase& operator=(const SettingBase&) = delete;

  std::string_view name() const { return name_; }
  std::string_view group() const { return group_; }        // the F4 tab, e.g. "Overrides"
  std::string_view subgroup() const { return subgroup_; }  // its group in the tab, e.g. "Race"
  std::string_view description() const { return description_; }
  SettingType type() const { return type_; }
  bool restart() const { return applies_ == Applies::kRestart; }
  SettingSource source() const { return source_.load(std::memory_order_relaxed); }

  // A file the setting needs, relative to the game data folder
  // (SBX_SETTING_REQUIRES). Without it the setting is grayed out in the menus
  // and the code reading it treats it as off.
  std::string_view required_file() const { return required_file_; }
  std::string_view required_text() const { return required_text_; }
  bool available() const;
  void SetRequirement(std::string_view file, std::string_view text) {
    required_file_ = file;
    required_text_ = text;
  }

  virtual std::string ValueText() const = 0;
  virtual std::string DefaultText() const = 0;
  bool IsDefault() const { return ValueText() == DefaultText(); }

  // False if `text` doesn't parse. A value that loses to a higher source is
  // skipped and still returns true.
  virtual bool SetText(std::string_view text, SettingSource source) = 0;

  void ResetToDefault() { SetText(DefaultText(), SettingSource::kRuntime); }

 protected:
  constexpr SettingBase(SettingType type, std::string_view name, std::string_view group,
                        std::string_view subgroup, std::string_view description, Applies applies)
      : name_(name),
        group_(group),
        subgroup_(subgroup),
        description_(description),
        type_(type),
        applies_(applies) {}
  ~SettingBase() = default;

  // Records `source` if it may replace the current value. Write lock held.
  bool Accept(SettingSource source);

 private:
  std::string_view name_;
  std::string_view group_;
  std::string_view subgroup_;
  std::string_view description_;
  SettingType type_;
  Applies applies_;
  std::atomic<SettingSource> source_{SettingSource::kDefault};
  std::string_view required_file_;
  std::string_view required_text_;
};

namespace settings_detail {
// Booleans take true/false, 1/0, yes/no and on/off, any case.
bool ParseBool(std::string_view text, bool& out);
bool ParseInt(std::string_view text, int32_t& out);
bool ParseDouble(std::string_view text, double& out);
std::string DoubleText(double value);
// Serializes writes (reads take no lock).
void LockWrites();
void UnlockWrites();
// Call after the lock is released.
void NotifyChanged(const SettingBase& setting);
}  // namespace settings_detail

template <typename T>
class Setting final : public SettingBase {
  static_assert(std::is_same_v<T, bool> || std::is_same_v<T, int32_t> ||
                    std::is_same_v<T, float> || std::is_same_v<T, double>,
                "a setting is bool, int32_t, float, double or std::string");

 public:
  constexpr Setting(std::string_view name, T default_value, std::string_view group,
                    std::string_view subgroup, std::string_view description,
                    Applies applies = Applies::kLive)
      : SettingBase(TypeOf(), name, group, subgroup, description, applies),
        default_(default_value),
        value_(default_value) {}

  T Get() const { return value_.load(std::memory_order_relaxed); }
  T Default() const { return default_; }

  // Skipped if a higher source already set it.
  void Set(T value, SettingSource source = SettingSource::kRuntime) {
    settings_detail::LockWrites();
    bool changed = false;
    if (Accept(source)) {
      changed = value_.exchange(value, std::memory_order_relaxed) != value;
    }
    settings_detail::UnlockWrites();
    if (changed) {
      settings_detail::NotifyChanged(*this);
    }
  }

  std::string ValueText() const override { return Text(Get()); }
  std::string DefaultText() const override { return Text(default_); }

  bool SetText(std::string_view text, SettingSource source) override {
    T value{};
    if constexpr (std::is_same_v<T, bool>) {
      if (!settings_detail::ParseBool(text, value)) return false;
    } else if constexpr (std::is_same_v<T, int32_t>) {
      if (!settings_detail::ParseInt(text, value)) return false;
    } else {
      double number = 0;
      if (!settings_detail::ParseDouble(text, number)) return false;
      value = T(number);
    }
    Set(value, source);
    return true;
  }

 private:
  static constexpr SettingType TypeOf() {
    if constexpr (std::is_same_v<T, bool>) {
      return SettingType::kBool;
    } else if constexpr (std::is_same_v<T, int32_t>) {
      return SettingType::kInt;
    } else if constexpr (std::is_same_v<T, float>) {
      return SettingType::kFloat;
    } else {
      return SettingType::kDouble;
    }
  }

  static std::string Text(T value) {
    if constexpr (std::is_same_v<T, bool>) {
      return value ? "true" : "false";
    } else if constexpr (std::is_same_v<T, int32_t>) {
      return std::to_string(value);
    } else {
      return settings_detail::DoubleText(double(value));
    }
  }

  T default_;
  std::atomic<T> value_;
};

// The value is an immutable string behind an atomic pointer, read without a
// lock or copy. Old strings are kept alive on change (changes are rare), so a
// reference never dangles.
template <>
class Setting<std::string> final : public SettingBase {
 public:
  constexpr Setting(std::string_view name, std::string_view default_value,
                    std::string_view group, std::string_view subgroup,
                    std::string_view description, Applies applies = Applies::kLive)
      : SettingBase(SettingType::kString, name, group, subgroup, description, applies),
        default_(default_value) {}

  const std::string& Get() const {
    if (const std::string* value = value_.load(std::memory_order_acquire)) {
      return *value;
    }
    return FirstValue();
  }
  std::string_view Default() const { return default_; }

  void Set(std::string_view value, SettingSource source = SettingSource::kRuntime);

  std::string ValueText() const override { return Get(); }
  std::string DefaultText() const override { return std::string(default_); }
  bool SetText(std::string_view text, SettingSource source) override {
    Set(text, source);
    return true;
  }

 private:
  const std::string& FirstValue() const;

  std::string_view default_;
  mutable std::atomic<const std::string*> value_{nullptr};
};

// Registers a setting during static initialization.
class SettingRegistrar {
 public:
  explicit SettingRegistrar(SettingBase& setting);
};

namespace settings {

// In registration order.
std::span<SettingBase* const> All();

SettingBase* Find(std::string_view name);

// The game data folder the settings' required files are under; until it's
// set, a setting with a requirement is unavailable.
void SetDataRoot(const std::filesystem::path& root);

// Called on the changing thread after a setting's value changes.
using ChangeListener = std::function<void(const SettingBase&)>;
void AddChangeListener(ChangeListener listener);

// Applies our settings from the command line (args[0] is the program) and
// returns the positions used, in order, so the caller can remove them.
// Accepts --name=value, --name value and, for booleans, --name and --no-name.
// Stops at a bare "--". A bad value is logged and its argument still taken.
std::vector<size_t> ApplyCommandLine(std::span<const std::string> args);

// SBX_<NAME> first, then the old REX_<NAME> with a warning. `lookup` is
// std::getenv unless a test passes its own.
void ApplyEnvironment(const std::function<const char*(const char*)>& lookup = {});

// The command line, then the environment. Called once, before ReXGlue sees
// the command line.
std::vector<size_t> ApplyLaunchOptions(std::span<const std::string> args);

bool LaunchOptionsApplied();

// SBX_ and the name in capitals.
std::string EnvironmentName(std::string_view name);

// The old name, REX_ and the name in capitals: read for one release.
std::string OldEnvironmentName(std::string_view name);

}  // namespace settings
}  // namespace sbx

// `group` and `subgroup` are the F4 tab and the group within it; a trailing
// sbx::kRestart marks a setting that applies at the next start.
#define SBX_SETTING_DEFINE_(type, name, default_val, group, subgroup, desc, ...)              \
  constinit ::sbx::Setting<type> sbx_setting_##name(#name, default_val, group, subgroup,      \
                                                    desc __VA_OPT__(, ) __VA_ARGS__);         \
  static ::sbx::SettingRegistrar sbx_setting_registrar_##name(sbx_setting_##name)

#define SBX_SETTING_BOOL(name, default_val, group, subgroup, desc, ...) \
  SBX_SETTING_DEFINE_(bool, name, default_val, group, subgroup, desc __VA_OPT__(, ) __VA_ARGS__)
#define SBX_SETTING_INT(name, default_val, group, subgroup, desc, ...)                    \
  SBX_SETTING_DEFINE_(int32_t, name, default_val, group, subgroup, desc __VA_OPT__(, ) \
                          __VA_ARGS__)
#define SBX_SETTING_FLOAT(name, default_val, group, subgroup, desc, ...) \
  SBX_SETTING_DEFINE_(float, name, default_val, group, subgroup, desc __VA_OPT__(, ) __VA_ARGS__)
#define SBX_SETTING_DOUBLE(name, default_val, group, subgroup, desc, ...)                \
  SBX_SETTING_DEFINE_(double, name, default_val, group, subgroup, desc __VA_OPT__(, ) \
                          __VA_ARGS__)
#define SBX_SETTING_STRING(name, default_val, group, subgroup, desc, ...)                     \
  SBX_SETTING_DEFINE_(std::string, name, default_val, group, subgroup, desc __VA_OPT__(, ) \
                          __VA_ARGS__)

// A file `name` needs, relative to the game data folder, and the text shown
// when it's missing (SettingBase::available); after the setting's definition.
#define SBX_SETTING_REQUIRES(name, file, text) \
  static const bool sbx_setting_requires_##name = (sbx_setting_##name.SetRequirement(file, text), true)

// For a setting defined in another file; at file scope.
#define SBX_SETTING_DECLARE(type, name) extern ::sbx::Setting<type> sbx_setting_##name

#define SBX_GET(name) (sbx_setting_##name.Get())

#define SBX_SETTING(name) (sbx_setting_##name)
