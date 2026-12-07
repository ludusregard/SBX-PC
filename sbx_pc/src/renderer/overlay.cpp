// ImGui itself lives in the SDK's runtime DLL (rexruntime); the SDL3 and
// API back-ends are built into the game. The SDK makes no ImGui context of
// its own, so this one is the only one in use.

#include "renderer/overlay.h"

#include "base/settings.h"
#include "base/log.h"
#include "base/settings_file.h"
#include "renderer/debug_camera.h"
#include "renderer/generated_overlay_font.h"
#include "renderer/gpu_memory.h"
#include "renderer/system_stats.h"
#include "renderer/window.h"
#include "hooks/patch_loader.h"
#include "online/regions.h"

SBX_SETTING_DECLARE(int32_t, render_scale);       // renderer/renderer.cpp
SBX_SETTING_DECLARE(std::string, anti_aliasing);  // renderer/renderer.cpp
SBX_SETTING_DECLARE(bool, span_displays);         // renderer/window.cpp
SBX_SETTING_DECLARE(bool, ao);                    // renderer/renderer.cpp

#include <imgui.h>
#include <imgui_impl_sdl3.h>

#include <fmt/format.h>
#include <rex/cvar.h>

SBX_SETTING_STRING(hud, "off", "Graphics", "Debugging", "");

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <tuple>
#include <cstdlib>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace renderer::overlay {
namespace {

std::atomic<bool> g_panels{false};
std::atomic<uint32_t> g_max_samples{8};  // SetMaxSamples  // F4: settings and renderer
// F3: --hud.
enum class HudMode { kOff, kSimple, kAdvanced, kVerbose };
constexpr const char* kHudModes[] = {"off", "simple", "advanced", "verbose"};
HudMode CurrentHud() {
  const std::string& value = SBX_GET(hud);
  for (int i = 0; i < 4; i++) {
    if (value == kHudModes[i]) {
      return HudMode(i);
    }
  }
  return value == "true" || value == "1" ? HudMode::kSimple : HudMode::kOff;
}
std::atomic<bool> g_shader_ids{false};
bool g_frame_dump_requested = false;  // the Renderer tab's button (render thread)

// For SDL's text input while the panels are shown.
std::atomic<SDL_Window*> g_window{nullptr};
SDL_Window* g_init_window = nullptr;  // BeginInit's, until EndInit(true)

// Text events point at SDL's temporary memory, so their text is copied.
struct QueuedEvent {
  SDL_Event event;
  std::string text;
};
std::mutex g_queue_mutex;
std::vector<QueuedEvent> g_queue;
constexpr size_t kMaxQueued = 1024;

// Render thread.
bool g_ready = false;
bool g_platform_ready = false;  // the context and the SDL back-end
SDL_Window* g_platform_window = nullptr;  // the SDL back-end's
bool g_ready_once = false;
bool g_panels_were_shown = false;

char g_search[128] = "";
// The lows need many frames.
constexpr size_t kHistory = 1000;
constexpr size_t kGraphFrames = 240;
std::array<float, kHistory> g_frame_ms{};
size_t g_frame_ms_next = 0;

// #cdeb43.
constexpr ImVec4 kAccent{0.804f, 0.922f, 0.263f, 1.0f};
constexpr ImVec4 kWarning{1.0f, 0.75f, 0.3f, 1.0f};
constexpr ImVec4 kError{1.0f, 0.4f, 0.35f, 1.0f};

// Only settings changed in this menu are saved, so launch-option values
// aren't written unless changed here.
std::set<std::string> g_changed;
// ReXGlue's init-only cvars: saved and used from the next start.
std::map<std::string, std::string> g_next_start;
// --width and --height as typed, until "Apply resolution".
std::map<std::string, int, std::less<>> g_typed_size;
bool g_unsaved = false;
std::string g_save_status;
bool g_save_failed = false;

// Unlisted tabs come after these.
constexpr std::array<const char*, 6> kTabs = {"Graphics", "Game",    "Overrides",
                                              "Logging",  "ReXGlue", "Renderer"};

// Notify: set from any thread.
std::mutex g_notice_mutex;
std::string g_notice;
std::chrono::steady_clock::time_point g_notice_until{};
constexpr auto kNoticeTime = std::chrono::seconds(3);

bool NoticeShown() {
  std::lock_guard lock(g_notice_mutex);
  return !g_notice.empty() && std::chrono::steady_clock::now() < g_notice_until;
}

// 0 for events not tied to a window (gamepads and the like).
SDL_WindowID EventWindow(const SDL_Event& event) {
  switch (event.type) {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
      return event.key.windowID;
    case SDL_EVENT_TEXT_INPUT:
      return event.text.windowID;
    case SDL_EVENT_TEXT_EDITING:
      return event.edit.windowID;
    case SDL_EVENT_MOUSE_MOTION:
      return event.motion.windowID;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
      return event.button.windowID;
    case SDL_EVENT_MOUSE_WHEEL:
      return event.wheel.windowID;
    default:
      if (event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST) {
        return event.window.windowID;
      }
      return 0;
  }
}

std::string Lower(std::string text) {
  for (char& c : text) {
    c = char(std::tolower(static_cast<unsigned char>(c)));
  }
  return text;
}

// The title bar stays dark.
void ApplyAccent(ImGuiStyle& style) {
  // ImGui's dark theme's blues go to greys first.
  for (ImVec4& shade : style.Colors) {
    if (shade.z > shade.x + 0.05f && shade.z > shade.y) {
      const float grey = (shade.x + shade.y + shade.z) / 3.0f;
      shade = ImVec4(grey, grey, grey, shade.w);
    }
  }
  auto grey = [&style](ImGuiCol which, float value, float alpha) {
    style.Colors[which] = ImVec4(value, value, value, alpha);
  };
  grey(ImGuiCol_FrameBg, 0.14f, 0.6f);
  grey(ImGuiCol_FrameBgHovered, 0.22f, 0.6f);
  grey(ImGuiCol_FrameBgActive, 0.28f, 0.7f);
  grey(ImGuiCol_Tab, 0.13f, 0.9f);
  grey(ImGuiCol_TabDimmed, 0.10f, 0.8f);
  auto tint = [&style](ImGuiCol which, float alpha) {
    style.Colors[which] = ImVec4(kAccent.x, kAccent.y, kAccent.z, std::min(alpha * 1.5f, 1.0f));
  };
  tint(ImGuiCol_ResizeGrip, 0.2f);
  tint(ImGuiCol_CheckMark, 1.0f);
  tint(ImGuiCol_SliderGrab, 0.8f);
  tint(ImGuiCol_SliderGrabActive, 1.0f);
  tint(ImGuiCol_Button, 0.25f);
  tint(ImGuiCol_ButtonHovered, 0.45f);
  tint(ImGuiCol_ButtonActive, 0.65f);
  tint(ImGuiCol_Header, 0.3f);
  tint(ImGuiCol_HeaderHovered, 0.45f);
  tint(ImGuiCol_HeaderActive, 0.6f);
  tint(ImGuiCol_SeparatorHovered, 0.6f);
  tint(ImGuiCol_SeparatorActive, 0.9f);
  tint(ImGuiCol_ResizeGripHovered, 0.6f);
  tint(ImGuiCol_ResizeGripActive, 0.9f);
  tint(ImGuiCol_TabHovered, 0.55f);
  tint(ImGuiCol_TabSelected, 0.45f);
  tint(ImGuiCol_TabSelectedOverline, 1.0f);
  tint(ImGuiCol_TabDimmedSelected, 0.3f);
  tint(ImGuiCol_TabDimmedSelectedOverline, 0.6f);
  tint(ImGuiCol_PlotLines, 1.0f);
  tint(ImGuiCol_PlotLinesHovered, 1.0f);
  tint(ImGuiCol_PlotHistogram, 0.8f);
  tint(ImGuiCol_PlotHistogramHovered, 1.0f);
  tint(ImGuiCol_TextSelectedBg, 0.35f);
  tint(ImGuiCol_NavCursor, 0.8f);
  tint(ImGuiCol_DragDropTarget, 0.9f);
  style.Colors[ImGuiCol_TitleBgActive] =
      ImVec4(kAccent.x * 0.2f, kAccent.y * 0.2f, kAccent.z * 0.2f, 1.0f);
}

// In window units; the scale is applied on top.
constexpr float kFontSize = 15.0f;

bool LoadFont(ImGuiIO& io, float size) {
  ImFontConfig config;
  config.FontDataOwnedByAtlas = false;  // the built-in data isn't ImGui's to free

  if (ImFont* font = io.Fonts->AddFontFromMemoryTTF(
          const_cast<uint8_t*>(k_overlay_font),
          int(k_overlay_font_size), size, &config)) {
    io.FontDefault = font;
    return true;
  }

  SBX_LOG_WARN("renderer: overlay: the built-in font didn't load; ImGui's built-in font");
  return false;
}

struct Place {
  std::string tab;
  std::string group;
};

// One of our settings (base/settings.h) or one of ReXGlue's cvars.
struct Row {
  sbx::SettingBase* ours = nullptr;
  const rex::cvar::FlagEntry* sdk = nullptr;
  Place place;
};

std::string_view RowName(const Row& row) {
  return row.ours ? row.ours->name() : std::string_view(row.sdk->name);
}

std::string_view RowDescription(const Row& row) {
  return row.ours ? row.ours->description() : std::string_view(row.sdk->description);
}

std::string RowDefault(const Row& row) {
  return row.ours ? row.ours->DefaultText() : row.sdk->default_value;
}

std::string RowValue(const Row& row) {
  if (row.ours) {
    return row.ours->ValueText();
  }
  return row.sdk->getter ? row.sdk->getter() : std::string();
}

// ReXGlue cvars our code reads, shown with ours. The rest go in the ReXGlue tab.
const std::map<std::string, Place, std::less<>>& SdkPlaces() {
  static const std::map<std::string, Place, std::less<>> kPlaces = {
      {"fullscreen", {"Graphics", "Window"}},
      {"audio_maxqframes", {"Game", "Audio"}},
      {"audio_mute", {"Game", "Audio"}},
      {"half_pixel_offset", {"Renderer", "Renderer"}},
      {"dump_shaders", {"Logging", "Renderer"}},
      {"log_bgm", {"Logging", "Game"}},
  };
  return kPlaces;
}

// ReXGlue cvars read once at startup whose lifecycle doesn't say so.
const std::set<std::string, std::less<>>& SdkStartOnly() {
  static const std::set<std::string, std::less<>> kStartOnly = {
      "gpu_plugin", "overlay_font"};
  return kStartOnly;
}

Place PlaceSdkFlag(const rex::cvar::FlagEntry& entry) {
  if (auto it = SdkPlaces().find(entry.name); it != SdkPlaces().end()) {
    return it->second;
  }
  // Parts our renderer and audio replace: these change nothing, so hidden.
  static const std::set<std::string> kUnused = {
      "UI/Window", "Display",    "UI/Presenter", "UI/Vulkan", "UI/D3D12",
      "GPU",       "GPU/Vulkan", "GPU/D3D12",    "GPU/Shader", "Audio",
  };
  if (kUnused.count(entry.category)) {
    return {};
  }
  if (entry.category == "SBX") {
    // Ours, still defined through the SDK.
    return {"Game", "Other"};
  }
  return {"ReXGlue", entry.category};
}

// Ours, then ReXGlue's. Commands and SDK cvars named like ours are left out.
std::vector<Row> AllRows() {
  std::vector<Row> rows;
  for (sbx::SettingBase* setting : sbx::settings::All()) {
    Row& row = rows.emplace_back();
    row.ours = setting;
    row.place = {std::string(setting->group()), std::string(setting->subgroup())};
    if (row.place.tab.empty()) {
      row.place = {"Game", "Other"};
    }
    if (row.place.group.empty()) {
      row.place.group = "Other";
    }
  }
  for (const rex::cvar::FlagEntry& entry : rex::cvar::GetRegistry()) {
    if (entry.type == rex::cvar::FlagType::Command || sbx::settings::Find(entry.name)) {
      continue;
    }
    Place place = PlaceSdkFlag(entry);
    if (place.tab.empty()) {
      continue;
    }
    Row& row = rows.emplace_back();
    row.sdk = &entry;
    row.place = std::move(place);
  }
  return rows;
}

bool AppliesOnRestart(const Row& row) {
  if (row.ours) {
    return row.ours->restart();
  }
  return SdkStartOnly().count(row.sdk->name) ||
         row.sdk->lifecycle == rex::cvar::Lifecycle::kRequiresRestart ||
         row.sdk->lifecycle == rex::cvar::Lifecycle::kInitOnly;
}

bool InitOnly(const Row& row) {
  return row.sdk && row.sdk->lifecycle == rex::cvar::Lifecycle::kInitOnly;
}

// Launch options win over the file.
bool FromLaunchOption(const Row& row) {
  if (row.ours) {
    sbx::SettingSource source = row.ours->source();
    return source == sbx::SettingSource::kCommandLine ||
           source == sbx::SettingSource::kEnvironment;
  }
  using rex::cvar::Source;
  return row.sdk->source == Source::kCommandLine || row.sdk->source == Source::kEnvironment;
}

// Init-only SDK cvars keep it for the next start; the rest are set now.
void Apply(const Row& row, const std::string& value) {
  std::string name(RowName(row));
  if (row.ours) {
    if (!row.ours->SetText(value, sbx::SettingSource::kRuntime)) {
      SBX_LOG_WARN("settings: {} = {} wasn't accepted", name, value);
      return;
    }
  } else if (InitOnly(row)) {
    std::string current = row.sdk->getter ? row.sdk->getter() : std::string();
    if (value == current) {
      g_next_start.erase(name);
    } else {
      g_next_start[name] = value;
    }
  } else if (!rex::cvar::SetFlagByName(name, value)) {
    SBX_LOG_WARN("settings: {} = {} wasn't accepted", name, value);
    return;
  }
  g_changed.insert(name);
  g_unsaved = true;
}

enum class Editor { kBool, kInt, kNumber, kText };

Editor EditorFor(const Row& row) {
  if (row.ours) {
    switch (row.ours->type()) {
      case sbx::SettingType::kBool:
        return Editor::kBool;
      case sbx::SettingType::kInt:
        return Editor::kInt;
      case sbx::SettingType::kFloat:
      case sbx::SettingType::kDouble:
        return Editor::kNumber;
      case sbx::SettingType::kString:
        return Editor::kText;
    }
    return Editor::kText;
  }
  using rex::cvar::FlagType;
  switch (row.sdk->type) {
    case FlagType::Boolean:
      return Editor::kBool;
    case FlagType::Int32:
    case FlagType::Int64:
    case FlagType::Uint32:
    case FlagType::Uint64:
      return Editor::kInt;
    case FlagType::Double:
      return Editor::kNumber;
    default:
      return Editor::kText;
  }
}

// Values this build can't use are shown but not selectable.
struct Choice {
  std::string value, label;
  bool enabled = true;
};
std::vector<Choice> FixedChoices(const std::string& name) {
  if (name == "renderer_api") {
    return {{"vulkan", "Vulkan", gpu::HasBackend(gpu::Api::kVulkan)},
            {"d3d12", "D3D12", gpu::HasBackend(gpu::Api::kD3D12)}};
  }
  if (name == "vsync") {
    return {{"off", "Off"},
            {"fast", "Fast"},
            {"double", "Double-buffered"},
            {"triple", "Triple-buffered"},
            {"adaptive", "Adaptive"}};
  }
  if (name == "hud") {
    return {{"off", "Off"}, {"simple", "Simple"}, {"advanced", "Advanced"}, {"verbose", "Verbose"}};
  }
  if (name == "online_backend") {
    return {{"eos", "EOS (internet)"}, {"lan", "LAN"}, {"off", "Off"}};
  }
  if (name == "aspect_ratio") {
    return {{"auto", "Auto"},   {"4:3", "4:3"},   {"16:10", "16:10"}, {"16:9", "16:9"},
            {"21:9", "21:9"},   {"32:9", "32:9"}, {"48:9", "48:9"}};
  }
  if (name == "ao_method") {
    return {{"cortao", "CORTAO"}, {"xegtao", "XeGTAO"}};
  }
  if (name == "tone_mapping") {
    return {{"off", "Off"}, {"gt7", "GT7"}};
  }
  if (name == "anti_aliasing") {
    return {{"off", "Off"},   {"msaa", "MSAA"},          {"cmaa2", "CMAA2"},
            {"fxaa", "FXAA"}, {"dlaa", "DLAA"},          {"fsr", "FSR Native AA"},
            {"xess", "XeSS Native AA"}};
  }
  if (name == "upscaler") {
    return {{"dlss", "DLSS"}, {"fsr", "FSR"}, {"xess", "XeSS"}};
  }
  if (name == "msaa") {
    // Past what the GPU takes for the 3D views' formats: greyed out.
    const uint32_t most = g_max_samples.load();
    return {{"game", "Original"},
            {"2x", "2x", most >= 2},
            {"4x", "4x", most >= 4},
            {"8x", "8x", most >= 8},
            {"16x", "16x", most >= 16}};
  }
  // The game's buffers: their size at each multiple.
  struct GameBuffer {
    const char* name;
    uint32_t width, height;
  };
  static constexpr GameBuffer kGameBuffers[] = {{"shadow_quality", 1024, 1024},
                                                {"reflection_quality", 256, 256},
                                                {"projected_texture_quality", 512, 512},
                                                {"mirror_quality", 512, 128}};
  for (const GameBuffer& buffer : kGameBuffers) {
    if (name != buffer.name) {
      continue;
    }
    std::vector<Choice> choices = {{"auto", "Auto (resolution)"}};
    for (uint32_t times : {1u, 2u, 4u}) {
      const uint32_t width = buffer.width * times;
      const uint32_t height = buffer.height * times;
      choices.push_back({fmt::format("{}x", times),
                         width == height ? fmt::format("{}x ({})", times, width)
                                         : fmt::format("{}x ({}x{})", times, width, height)});
    }
    return choices;
  }
  if (name == "anisotropic_filtering") {
    return {{"off", "Off"}, {"2x", "2x"}, {"4x", "4x"}, {"8x", "8x"}, {"16x", "16x"}};
  }
  if (name == "xbox_gamma") {
    return {{"off", "Off"}, {"hdtv", "HDTV"}, {"power", "Power"}};
  }
  return {};
}

void FlagRow(const Row& row) {
  const std::string name(RowName(row));
  bool restart = AppliesOnRestart(row);
  bool init_only = InitOnly(row);
  auto next = g_next_start.find(name);
  bool pending = next != g_next_start.end();
  ImGui::PushID(name.c_str());
  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  if (restart) {
    ImGui::TextColored(kWarning, "%s%s", name.c_str(),
                       pending    ? " (next start)"
                       : init_only ? " (startup only)"
                                   : " (restart)");
  } else {
    ImGui::TextUnformatted(name.c_str());
  }
  if (ImGui::IsItemHovered()) {
    std::string tip(RowDescription(row));
    if (!tip.empty()) {
      tip += "\n";
    }
    tip += "Default: " + RowDefault(row);
    if (FromLaunchOption(row)) {
      tip += "\nSet by a launch option, which wins over the settings file.";
    }
    if (init_only) {
      tip += "\nRead once at startup: a change here is saved for the next start.";
    }
    tip += "\nRight-click to reset.";
    ImGui::SetTooltip("%s", tip.c_str());
  }
  if (ImGui::BeginPopupContextItem("reset")) {
    if (ImGui::MenuItem("Reset to default")) {
      g_typed_size.erase(name);
      Apply(row, RowDefault(row));
    }
    ImGui::EndPopup();
  }
  ImGui::TableNextColumn();
  ImGui::SetNextItemWidth(-1.0f);
  std::string value = pending ? next->second : RowValue(row);
  // At 100% render scale the upscaler isn't used (--anti_aliasing is);
  // otherwise --anti_aliasing isn't. --msaa only with MSAA.
  const bool native_scale = SBX_GET(render_scale) == 100;
  const bool msaa_used = native_scale && SBX_GET(anti_aliasing) == "msaa";
  ImGui::BeginDisabled(row.ours && ((name == "upscaler" && native_scale) ||
                                    (name == "anti_aliasing" && !native_scale) ||
                                    (name == "msaa" && !msaa_used) ||
                                    (name == "ssgi" && !SBX_GET(ao)) ||
                                    (name == "span_displays" && !SpanningSupported()) ||
                                    ((name == "bezel_width" || name == "display_angle") &&
                                     (!SBX_GET(span_displays) || !SpanningSupported()))));
  switch (EditorFor(row)) {
    case Editor::kBool: {
      bool on = value == "true" || value == "1";
      if (ImGui::Checkbox("##v", &on)) {
        Apply(row, on ? "true" : "false");
      }
      break;
    }
    case Editor::kInt: {
      int number = std::atoi(value.c_str());
      // online/regions.h
      if (row.ours && name == "online_region") {
        std::string shown = value + " (no flag)";
        for (const sbx::online::Region& region : sbx::online::kRegions) {
          if (region.code == number) {
            shown = region.name;
          }
        }
        if (ImGui::BeginCombo("##v", shown.c_str())) {
          for (const sbx::online::Region& region : sbx::online::kRegions) {
            if (ImGui::Selectable(region.name, region.code == number)) {
              Apply(row, std::to_string(region.code));
            }
          }
          ImGui::EndCombo();
        }
        break;
      }
      // window.cpp: 0 the main display, then SDL's order from 1.
      if (row.ours && name == "display") {
        const std::vector<std::string> names = DisplayNames();
        auto label = [&](int index) {
          return index == 0 ? std::string("Main")
                 : index <= int(names.size()) ? fmt::format("{}: {}", index, names[index - 1])
                                              : fmt::format("{} (not connected)", index);
        };
        if (ImGui::BeginCombo("##v", label(number).c_str())) {
          for (int index = 0; index <= int(names.size()); index++) {
            if (ImGui::Selectable(label(index).c_str(), index == number)) {
              Apply(row, std::to_string(index));
            }
          }
          ImGui::EndCombo();
        }
        break;
      }
      // renderer.cpp: applied as the slider is let go (each change remakes
      // the views' targets).
      if (row.ours && name == "render_scale") {
        static int dragged = 0;
        static bool dragging = false;
        if (!dragging) {
          dragged = number;
        }
        ImGui::SliderInt("##v", &dragged, 25, 200, "%d%%");
        dragging = ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit()) {
          Apply(row, std::to_string(dragged));
        }
        break;
      }
      // window.cpp: typed first, applied together by the button under height.
      if (row.ours && (name == "width" || name == "height")) {
        auto typed = g_typed_size.find(name);
        int shown = typed != g_typed_size.end() ? typed->second : number;
        if (ImGui::InputInt("##v", &shown, 0, 0)) {
          g_typed_size[name] = std::max(shown, 0);
        }
        break;
      }
      if (ImGui::InputInt("##v", &number, 1, 10, ImGuiInputTextFlags_EnterReturnsTrue)) {
        if (row.sdk && row.sdk->constraints.min) {
          number = std::max(number, int(*row.sdk->constraints.min));
        }
        if (row.sdk && row.sdk->constraints.max) {
          number = std::min(number, int(*row.sdk->constraints.max));
        }
        Apply(row, std::to_string(number));
      }
      break;
    }
    case Editor::kNumber: {
      double number = std::atof(value.c_str());
      if (ImGui::InputDouble("##v", &number, 0.0, 0.0, "%.4f",
                             ImGuiInputTextFlags_EnterReturnsTrue)) {
        Apply(row, std::to_string(number));
      }
      break;
    }
    case Editor::kText: {
      // See src/movies/movie.cpp.
      if (row.ours && name == "movie_language") {
        std::vector<std::pair<std::string, std::string>> options;  // value, label
        options.push_back({"", "Same as the game's language"});
        for (const patch_loader::Language& language : patch_loader::Languages()) {
          options.push_back({language.code, language.name + " (" + language.code + ")"});
        }
        options.push_back({"DISC", "The disc's movies"});
        std::string shown = value;
        for (const auto& [option, label] : options) {
          if (option == value) {
            shown = label;
          }
        }
        if (ImGui::BeginCombo("##v", shown.c_str())) {
          for (const auto& [option, label] : options) {
            if (ImGui::Selectable(label.c_str(), option == value)) {
              Apply(row, option);
            }
          }
          ImGui::EndCombo();
        }
        break;
      }
      // Folders in ADDON_DATA/LANGUAGE/, by their language.xml names.
      if (row.ours && name == "language") {
        std::vector<std::pair<std::string, std::string>> options;  // value, label
        options.push_back({"", "Automatic (EN if found, else JP)"});
        bool has_jp = false;
        for (const patch_loader::Language& language : patch_loader::Languages()) {
          options.push_back({language.code, language.name + " (" + language.code + ")"});
          has_jp |= language.code == "JP" || language.code == "jp";
        }
        if (!has_jp) {
          options.push_back({"JP", "Japanese (JP, the disc's)"});
        }
        std::string shown = value;
        for (const auto& [option, label] : options) {
          if (option == value) {
            shown = label;
          }
        }
        if (ImGui::BeginCombo("##v", shown.c_str())) {
          for (const auto& [option, label] : options) {
            if (ImGui::Selectable(label.c_str(), option == value)) {
              Apply(row, option);
            }
          }
          ImGui::EndCombo();
        }
        break;
      }
      if (row.ours) {
        std::vector<Choice> options = FixedChoices(name);
        if (!options.empty()) {
          std::string shown = value;
          for (const Choice& option : options) {
            if (option.value == value) {
              shown = option.label;
            }
          }
          if (ImGui::BeginCombo("##v", shown.c_str())) {
            for (const Choice& option : options) {
              ImGui::BeginDisabled(!option.enabled);
              if (ImGui::Selectable(option.label.c_str(), option.value == value)) {
                Apply(row, option.value);
              }
              ImGui::EndDisabled();
            }
            ImGui::EndCombo();
          }
          break;
        }
      }
      if (row.sdk && !row.sdk->constraints.allowed_values.empty()) {
        if (ImGui::BeginCombo("##v", value.c_str())) {
          for (const std::string& option : row.sdk->constraints.allowed_values) {
            if (ImGui::Selectable(option.c_str(), option == value)) {
              Apply(row, option);
            }
          }
          ImGui::EndCombo();
        }
        break;
      }
      // Strings and float settings kept as text: applied on Enter.
      char buffer[256];
      std::snprintf(buffer, sizeof(buffer), "%s", value.c_str());
      if (ImGui::InputText("##v", buffer, sizeof(buffer), ImGuiInputTextFlags_EnterReturnsTrue)) {
        Apply(row, buffer);
      }
      break;
    }
  }
  ImGui::EndDisabled();
  if (row.ours && name == "height") {
    // Both at once: one renderer reload.
    bool changed = false;
    for (const auto& [typed_name, typed] : g_typed_size) {
      if (const sbx::SettingBase* setting = sbx::settings::Find(typed_name)) {
        changed |= std::to_string(typed) != setting->ValueText();
      }
    }
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TableNextColumn();
    ImGui::BeginDisabled(!changed);
    if (ImGui::Button("Apply resolution", ImVec2(-1.0f, 0.0f))) {
      for (const Row& other : AllRows()) {
        auto typed = g_typed_size.find(RowName(other));
        if (other.ours && typed != g_typed_size.end()) {
          Apply(other, std::to_string(typed->second));
        }
      }
      g_typed_size.clear();
    }
    ImGui::EndDisabled();
  }
  ImGui::PopID();
}

void FlagTable(const std::vector<const Row*>& rows) {
  if (!ImGui::BeginTable("flags", 2,
                         ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV |
                             ImGuiTableFlags_SizingStretchProp)) {
    return;
  }
  ImGui::TableSetupColumn("Setting", ImGuiTableColumnFlags_WidthStretch, 0.55f);
  ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 0.45f);
  for (const Row* row : rows) {
    FlagRow(*row);
  }
  ImGui::EndTable();
}

using Groups = std::map<std::string, std::vector<const Row*>>;

std::map<std::string, Groups> Layout(const std::vector<Row>& rows) {
  std::map<std::string, Groups> tabs;
  for (const Row& row : rows) {
    tabs[row.place.tab][row.place.group].push_back(&row);
  }
  // These go first in their group.
  static const std::map<std::string, int, std::less<>> kFirst = {{"width", 0}, {"height", 1}};
  auto rank = [](const Row* row) {
    auto it = kFirst.find(RowName(*row));
    return it != kFirst.end() ? it->second : int(kFirst.size());
  };
  for (auto& [tab, groups] : tabs) {
    for (auto& [group, group_rows] : groups) {
      std::sort(group_rows.begin(), group_rows.end(), [&](const Row* a, const Row* b) {
        return std::pair(rank(a), RowName(*a)) < std::pair(rank(b), RowName(*b));
      });
    }
  }
  return tabs;
}

// Graphics > Debugging: the debug camera (debug_camera.h), F6 too.
void DebugCameraButton() {
  const bool on = debug_camera::Active();
  if (ImGui::Button(on ? "Resume game (F6)" : "Pause and debug camera (F6)",
                    ImVec2(-1.0f, 0.0f))) {
    debug_camera::RequestToggle();
  }
  if (on) {
    ImGui::TextDisabled("WASD, Q/E, right mouse to look, Shift/Ctrl, Z/C roll, wheel FOV, H HUD");
  }
}

// A group "Section/Part" is a part nested in its section; a section's own
// rows come first. The Graphics tab's sections in this order, others after.
void GroupedFlags(const std::string& tab, const Groups& groups) {
  static const std::vector<std::string> kGraphicsOrder = {
      "Window", "Graphics API", "Renderer", "Enhancements", "Game", "Debugging"};
  struct Section {
    std::vector<const Row*> rows;
    std::vector<std::pair<std::string, const std::vector<const Row*>*>> parts;
  };
  std::map<std::string, Section> sections;
  for (const auto& [group, rows] : groups) {
    const size_t slash = group.find('/');
    Section& section = sections[group.substr(0, slash)];
    if (slash == std::string::npos) {
      section.rows = rows;
    } else {
      section.parts.emplace_back(group.substr(slash + 1), &rows);
    }
  }
  std::vector<std::string> order;
  if (tab == "Graphics") {
    for (const std::string& name : kGraphicsOrder) {
      if (sections.count(name)) {
        order.push_back(name);
      }
    }
  }
  for (const auto& [name, section] : sections) {
    if (std::find(order.begin(), order.end(), name) == order.end()) {
      order.push_back(name);
    }
  }
  ImGui::PushID(tab.c_str());
  for (const std::string& name : order) {
    const Section& section = sections[name];
    ImGui::PushID(name.c_str());
    if (ImGui::CollapsingHeader(name.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
      if (!section.rows.empty()) {
        FlagTable(section.rows);
      }
      if (tab == "Graphics" && name == "Debugging") {
        DebugCameraButton();
      }
      for (const auto& [part, rows] : section.parts) {
        ImGui::PushID(part.c_str());
        if (ImGui::TreeNodeEx(part.c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
          FlagTable(*rows);
          ImGui::TreePop();
        }
        ImGui::PopID();
      }
    }
    ImGui::PopID();
  }
  ImGui::PopID();
}

void SearchResults(const std::vector<Row>& rows, const std::string& search) {
  std::vector<const Row*> found;
  for (const Row& row : rows) {
    if (Lower(std::string(RowName(row))).find(search) != std::string::npos ||
        Lower(std::string(RowDescription(row))).find(search) != std::string::npos) {
      found.push_back(&row);
    }
  }
  std::sort(found.begin(), found.end(),
            [](const Row* a, const Row* b) { return RowName(*a) < RowName(*b); });
  ImGui::Text("%zu settings match", found.size());
  FlagTable(found);
}

void SaveSettings() {
  std::vector<settings_file::Entry> entries;
  bool restart = false;
  for (const Row& row : AllRows()) {
    std::string name(RowName(row));
    if (!g_changed.count(name)) {
      continue;
    }
    auto next = g_next_start.find(name);
    std::string value = next != g_next_start.end() ? next->second : RowValue(row);
    settings_file::Entry& saved = entries.emplace_back();
    saved.name = name;
    saved.value = row.ours ? settings_file::TOMLValue(row.ours->type(), value)
                           : settings_file::TOMLValue(row.sdk->type, value);
    saved.is_default = value == RowDefault(row);
    std::string group = row.place.group;
    for (size_t at = group.find('/'); at != std::string::npos; at = group.find('/', at + 3)) {
      group.replace(at, 1, " / ");
    }
    saved.section = row.place.tab + " / " + group;
    restart |= AppliesOnRestart(row);
  }
  std::string file = settings_file::Path().filename().string();
  std::string error;
  if (!settings_file::Save(entries, error)) {
    SBX_LOG_ERROR("settings: {}", error);
    g_save_status = "Not saved: " + error;
    g_save_failed = true;
    return;
  }
  g_unsaved = false;
  g_save_failed = false;
  g_save_status = entries.empty() ? "Nothing changed to save"
                                  : "Saved to " + file +
                                        (restart ? " (marked settings apply after a restart)" : "");
}

void SaveBar() {
  std::string file = settings_file::Path().filename().string();
  if (ImGui::Button("Save")) {
    SaveSettings();
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Writes the settings changed here to %s next to sbx.exe,\n"
                      "loaded at every start. Launch options still win over it.",
                      file.c_str());
  }
  ImGui::SameLine();
  if (g_unsaved) {
    ImGui::TextColored(kAccent, "Unsaved changes");
  } else if (!g_save_status.empty()) {
    if (g_save_failed) {
      ImGui::TextColored(kError, "%s", g_save_status.c_str());
    } else {
      ImGui::TextDisabled("%s", g_save_status.c_str());
    }
  } else {
    ImGui::TextDisabled("Settings file: %s", file.c_str());
  }
}

float AverageFrameMs() {
  float sum = 0;
  int count = 0;
  for (float ms : g_frame_ms) {
    if (ms > 0) {
      sum += ms;
      count++;
    }
  }
  return count ? sum / count : 0.0f;
}


// Newest last.
std::vector<float> RecentFrameMs(size_t count) {
  std::vector<float> out;
  out.reserve(count);
  for (size_t i = 0; i < kHistory && out.size() < count; i++) {
    const float ms = g_frame_ms[(g_frame_ms_next + kHistory - 1 - i) % kHistory];
    if (ms <= 0) {
      break;
    }
    out.push_back(ms);
  }
  std::reverse(out.begin(), out.end());
  return out;
}

struct FrameStats {
  float fps = 0, average_ms = 0, low1 = 0, low01 = 0, min_ms = 0, max_ms = 0;
};

// Lows: the frame rate of the slowest 1% and 0.1% of frames.
FrameStats ComputeFrameStats() {
  FrameStats s;
  std::vector<float> ms = RecentFrameMs(kHistory);
  if (ms.empty()) {
    return s;
  }
  double sum = 0;
  for (float v : ms) {
    sum += v;
  }
  s.average_ms = float(sum / ms.size());
  s.fps = s.average_ms > 0 ? 1000.0f / s.average_ms : 0;
  std::sort(ms.begin(), ms.end(), std::greater<float>());
  auto low = [&](double fraction) {
    const size_t count = std::max<size_t>(1, size_t(ms.size() * fraction));
    double worst = 0;
    for (size_t i = 0; i < count; i++) {
      worst += ms[i];
    }
    worst /= count;
    return worst > 0 ? float(1000.0 / worst) : 0.0f;
  };
  s.low1 = low(0.01);
  s.low01 = low(0.001);
  s.max_ms = ms.front();
  s.min_ms = ms.back();
  return s;
}

std::string Bytes(uint64_t bytes) {
  char text[32];
  if (bytes >= (1ull << 30)) {
    std::snprintf(text, sizeof(text), "%.1f GB", bytes / double(1ull << 30));
  } else {
    std::snprintf(text, sizeof(text), "%.0f MB", bytes / double(1ull << 20));
  }
  return text;
}

constexpr ImVec4 kHudLabel{0.55f, 0.85f, 1.0f, 1.0f};
constexpr ImVec4 kHudDim{0.7f, 0.7f, 0.7f, 1.0f};

void HudLabel(const char* label) {
  ImGui::TableNextRow();
  ImGui::TableNextColumn();
  ImGui::TextColored(kHudLabel, "%s", label);
  ImGui::TableNextColumn();
}

void HudPercent(float percent) {
  if (percent < 0) {
    ImGui::TextColored(kHudDim, "--");
    return;
  }
  const ImVec4 color = percent >= 95 ? kError : percent >= 80 ? kWarning : ImVec4(1, 1, 1, 1);
  ImGui::TextColored(color, "%3.0f%%", percent);
}

// Also used by the Renderer tab.
void StatsTable(const FrameInfo& frame, HudMode mode, const FrameStats& f) {
  const system_stats::Stats s = system_stats::Get();
  if (ImGui::BeginTable("##hud_rows", 2, ImGuiTableFlags_SizingFixedFit)) {
    if (mode == HudMode::kVerbose) {
      HudLabel("Renderer");
      ImGui::Text("%s  %s", frame.api ? frame.api : "", frame.adapter.c_str());
      HudLabel("Display");
      ImGui::Text("%ux%u drawn in %ux%u, vsync %s", frame.source.width, frame.source.height,
                  frame.window.width, frame.window.height, frame.vsync ? frame.vsync : "");
    }
    HudLabel("FPS");
    ImGui::Text("%.0f", f.fps);
    ImGui::SameLine();
    ImGui::TextColored(kHudDim, " 1%% low %.0f  0.1%% low %.0f", f.low1, f.low01);
    HudLabel("Frame");
    ImGui::Text("%.2f ms", f.average_ms);
    if (mode == HudMode::kVerbose) {
      ImGui::SameLine();
      ImGui::TextColored(kHudDim, " min %.2f  max %.2f", f.min_ms, f.max_ms);
    }
    HudLabel("CPU");
    HudPercent(s.cpu_system);
    if (mode == HudMode::kVerbose) {
      ImGui::SameLine();
      ImGui::TextColored(kHudDim, " game %.0f%%  %u threads", std::max(s.cpu_process, 0.0f),
                         s.cpu_threads);
    }
    HudLabel("GPU");
    HudPercent(s.gpu_load);
    if (mode == HudMode::kVerbose) {
      if (s.gpu_clock) {
        ImGui::SameLine();
        ImGui::Text(" %u MHz", s.gpu_clock);
      }
      if (s.gpu_temperature >= 0) {
        ImGui::SameLine();
        ImGui::TextColored(s.gpu_temperature >= 85 ? kWarning : ImVec4(1, 1, 1, 1), " %d C",
                           s.gpu_temperature);
      }
      if (s.gpu_power >= 0) {
        ImGui::SameLine();
        ImGui::Text(" %.0f W", s.gpu_power);
      }
      if (s.fan >= 0) {
        ImGui::SameLine();
        ImGui::TextColored(kHudDim, " fan %d%%", s.fan);
      }
      HudLabel("VRAM");
      if (s.vram_total) {
        ImGui::Text("%s / %s", Bytes(s.vram_used).c_str(), Bytes(s.vram_total).c_str());
        ImGui::SameLine();
      }
      if (s.vram_process) {
        ImGui::TextColored(kHudDim, " game %s", Bytes(s.vram_process).c_str());
        if (s.memory_clock) {
          ImGui::SameLine();
        }
      }
      if (s.memory_clock) {
        ImGui::TextColored(kHudDim, " %u MHz", s.memory_clock);
      }
      if (!s.vram_total && !s.vram_process && !s.memory_clock) {
        ImGui::TextColored(kHudDim, "--");
      }
      HudLabel("RAM");
      if (s.ram_total) {
        ImGui::Text("%s / %s", Bytes(s.ram_used).c_str(), Bytes(s.ram_total).c_str());
        ImGui::SameLine();
        ImGui::TextColored(kHudDim, " game %s", Bytes(s.ram_process).c_str());
      } else {
        ImGui::TextColored(kHudDim, "--");
      }
      HudLabel("Work");
      ImGui::Text("%u draws, %u commands", frame.draws, frame.commands);
      if (!s.cpu_name.empty()) {
        HudLabel("CPU");
        ImGui::TextColored(kHudDim, "%s", s.cpu_name.c_str());
      }
      if (!s.gpu_name.empty()) {
        HudLabel("GPU");
        ImGui::TextColored(kHudDim, "%s", s.gpu_name.c_str());
      }
    }
    ImGui::EndTable();
  }
}

void Hud(const FrameInfo& frame, HudMode mode) {
  const ImGuiViewport* viewport = ImGui::GetMainViewport();
  float pad = ImGui::GetFontSize() * 0.6f;
  ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - pad,
                                 viewport->WorkPos.y + pad),
                          ImGuiCond_Always, ImVec2(1.0f, 0.0f));
  ImGui::SetNextWindowBgAlpha(mode == HudMode::kSimple ? 0.6f : 0.7f);
  if (!ImGui::Begin("##hud", nullptr,
                    ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs)) {
    ImGui::End();
    return;
  }
  const FrameStats f = ComputeFrameStats();
  if (mode == HudMode::kSimple) {
    ImGui::Text("%.0f fps  %.2f ms", f.fps, f.average_ms);
    ImGui::End();
    return;
  }
  const float em = ImGui::GetFontSize();
  StatsTable(frame, mode, f);
  std::vector<float> graph = RecentFrameMs(kGraphFrames);
  if (!graph.empty()) {
    const float most = *std::max_element(graph.begin(), graph.end());
    ImGui::PlotLines("##hud_graph", graph.data(), int(graph.size()), 0, nullptr, 0.0f,
                     std::max(most, f.average_ms * 2.0f) * 1.1f,
                     ImVec2(em * (mode == HudMode::kVerbose ? 18 : 14), em * 3));
  }
  ImGui::End();
}

void PerformanceTab(const FrameInfo& frame) {
  const FrameStats f = ComputeFrameStats();
  StatsTable(frame, HudMode::kVerbose, f);
  float most = *std::max_element(g_frame_ms.begin(), g_frame_ms.end());
  ImGui::PlotLines("##frame_ms", g_frame_ms.data(), int(kHistory), int(g_frame_ms_next),
                   "frame time (ms)", 0.0f, std::max(most, 1.0f) * 1.1f,
                   ImVec2(-1.0f, ImGui::GetFontSize() * 6));
  if (ImGui::Button("Dump this frame")) {
    g_frame_dump_requested = true;
  }
  if (ImGui::IsItemHovered()) {
    ImGui::SetTooltip("Writes the next frame's draws, textures and images to a new folder in\n"
                      "render_frame_dump.");
  }
  ImGui::SeparatorText("GPU memory");
  ImGui::TextWrapped("%s", gpu_memory::Describe().c_str());
}

// Shown with the panels closed too, so screenshots have it.
void ShaderIdLegend(const FrameInfo& frame) {
  const ImGuiViewport* viewport = ImGui::GetMainViewport();
  float pad = ImGui::GetFontSize() * 0.6f;
  ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + pad,
                                 viewport->WorkPos.y + viewport->WorkSize.y - pad),
                          ImGuiCond_Always, ImVec2(0.0f, 1.0f));
  ImGui::SetNextWindowBgAlpha(0.75f);
  if (ImGui::Begin("##shader_ids", nullptr,
                   ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                       ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs)) {
    static const char* const kModes[] = {"", "pixel shader", "draw", "vertex shader"};
    const int mode = std::clamp(frame.shader_id_view, 0, 3);
    ImGui::Text("Shader IDs by %s: %zu", kModes[mode], frame.shader_ids.size());
    constexpr size_t kShown = 40;
    const float swatch = ImGui::GetFontSize();
    for (size_t i = 0; i < frame.shader_ids.size() && i < kShown; i++) {
      const ShaderId& id = frame.shader_ids[i];
      ImGui::ColorButton("##swatch", ImVec4(id.color[0], id.color[1], id.color[2], 1.0f),
                         ImGuiColorEditFlags_NoTooltip, ImVec2(swatch, swatch));
      ImGui::SameLine();
      ImGui::Text("ps %016llX  vs %016llX  %u draw%s",
                  static_cast<unsigned long long>(id.pixel_shader),
                  static_cast<unsigned long long>(id.vertex_shader), id.draws,
                  id.draws == 1 ? "" : "s");
    }
    if (frame.shader_ids.size() > kShown) {
      ImGui::TextDisabled("... %zu more", frame.shader_ids.size() - kShown);
    }
  }
  ImGui::End();
}

void Notice() {
  std::string text;
  {
    std::lock_guard lock(g_notice_mutex);
    if (g_notice.empty() || std::chrono::steady_clock::now() >= g_notice_until) {
      return;
    }
    text = g_notice;
  }
  const ImGuiViewport* viewport = ImGui::GetMainViewport();
  float pad = ImGui::GetFontSize() * 0.6f;
  ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
                                 viewport->WorkPos.y + pad),
                          ImGuiCond_Always, ImVec2(0.5f, 0.0f));
  ImGui::SetNextWindowBgAlpha(0.7f);
  if (ImGui::Begin("##notice", nullptr,
                   ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                       ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs)) {
    ImGui::TextUnformatted(text.c_str());
  }
  ImGui::End();
}

void Panels(const FrameInfo& frame) {
  const ImGuiViewport* viewport = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.05f,
                                 viewport->WorkPos.y + viewport->WorkSize.y * 0.08f),
                          ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x * 0.45f, viewport->WorkSize.y * 0.7f),
                           ImGuiCond_FirstUseEver);
  ImGui::SetNextWindowBgAlpha(0.9f);
  if (ImGui::Begin("SBX (F4 to close)")) {
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##search", "search every setting", g_search, sizeof(g_search));
    ImGui::TextDisabled("Changes apply at once, except those marked; Enter applies a text field.");
    SaveBar();
    std::string search = Lower(g_search);
    std::vector<Row> rows = AllRows();
    if (!search.empty()) {
      SearchResults(rows, search);
    } else if (ImGui::BeginTabBar("tabs")) {
      std::map<std::string, Groups> layout = Layout(rows);
      for (const char* tab : kTabs) {
        if (ImGui::BeginTabItem(tab)) {
          GroupedFlags(tab, layout[tab]);
          ImGui::EndTabItem();
        }
      }
      for (const auto& [tab, groups] : layout) {
        if (std::find_if(kTabs.begin(), kTabs.end(), [&](const char* listed) {
              return tab == listed;
            }) == kTabs.end() &&
            ImGui::BeginTabItem(tab.c_str())) {
          GroupedFlags(tab, groups);
          ImGui::EndTabItem();
        }
      }
      if (ImGui::BeginTabItem("Performance")) {
        PerformanceTab(frame);
        ImGui::EndTabItem();
      }
      ImGui::EndTabBar();
    }
  }
  ImGui::End();
}

}  // namespace

bool BeginInit(SDL_Window* window, Backend backend) {
  g_init_window = window;
  // A renderer back-end switch: the context stays, and the SDL back-end too
  // unless the window is new; the drawer's back-end is started again.
  if (g_platform_ready) {
    if (window == g_platform_window) {
      return true;
    }
    ImGui_ImplSDL3_Shutdown();
    const bool platform = backend == Backend::kVulkan ? ImGui_ImplSDL3_InitForVulkan(window)
                                                      : ImGui_ImplSDL3_InitForD3D(window);
    if (!platform) {
      SBX_LOG_ERROR("renderer: overlay: the SDL back-end didn't start on the new window");
      g_platform_ready = false;
      return false;
    }
    ImGui::GetPlatformIO().Platform_SetImeDataFn = nullptr;
    ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_Manual, nullptr, 0);
    g_platform_window = window;
    return true;
  }
  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;  // no imgui.ini next to the game
  // The cursor is the game's; SDL's cursor calls belong on the main thread.
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NoMouseCursorChange;
  ImGui::StyleColorsDark();
  ApplyAccent(ImGui::GetStyle());
  if (LoadFont(io, kFontSize)) {
    ImGui::GetStyle().FontSizeBase = kFontSize;
  }
  // ImGui works in window units (points), drawn at the pixel density. At
  // least as large as at 1080 lines (a 4K screen at 100%).
  float density = SDL_GetWindowPixelDensity(window);
  float scale = SDL_GetWindowDisplayScale(window);
  scale = density > 0.0f && scale > 0.0f ? scale / density : 1.0f;
  int window_width = 0, window_height = 0;
  SDL_GetWindowSize(window, &window_width, &window_height);
  scale = std::max(scale, float(window_height) / 1080.0f);
  scale = std::max(scale, 1.0f);
  ImGuiStyle& style = ImGui::GetStyle();
  style.ScaleAllSizes(scale);
  style.FontScaleDpi = scale;

  const bool platform = backend == Backend::kVulkan ? ImGui_ImplSDL3_InitForVulkan(window)
                                                    : ImGui_ImplSDL3_InitForD3D(window);
  if (!platform) {
    SBX_LOG_ERROR("renderer: overlay: the SDL back-end didn't start");
    ImGui::DestroyContext();
    return false;
  }
  // Text input is turned on from the main thread (OnEvent); the controllers
  // are the game's.
  ImGui::GetPlatformIO().Platform_SetImeDataFn = nullptr;
  ImGui_ImplSDL3_SetGamepadMode(ImGui_ImplSDL3_GamepadMode_Manual, nullptr, 0);
  g_platform_ready = true;
  g_platform_window = window;
  return true;
}

void SetMaxSamples(uint32_t samples) {
  g_max_samples = samples;
}

void EndBackend() {
  g_ready = false;
}

void EndInit(bool ready) {
  if (!ready) {
    g_ready = false;
    return;
  }
  if (g_ready_once) {
    g_ready = true;
    SBX_LOG_INFO("renderer: overlay ready again");
    return;
  }
  g_ready_once = true;
  g_window = g_init_window;
  g_ready = true;
  SBX_LOG_INFO("renderer: overlay ready (ImGui {}): F4 settings and renderer, F3 "
               "performance overlay",
               IMGUI_VERSION);
}

namespace {

// Main thread: also switches SDL's text input and the cursor.
void SetPanels(bool shown) {
  if (shown == g_panels.load()) {
    return;
  }
  g_panels = shown;
  if (SDL_Window* window = g_window.load()) {
    if (shown) {
      SDL_StartTextInput(window);
    } else {
      SDL_StopTextInput(window);
    }
  }
  static bool cursor_was_visible = true;
  if (shown) {
    cursor_was_visible = SDL_CursorVisible();
    SDL_ShowCursor();
  } else if (!cursor_was_visible) {
    SDL_HideCursor();
  }
}

}  // namespace

void OnEvent(const SDL_Event& event, SDL_WindowID our_window) {
  if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat &&
      event.key.windowID == our_window) {
    if (event.key.key == SDLK_F4) {
      SetPanels(!g_panels.load());
      return;
    }
    if (event.key.key == SDLK_F3) {
      const int next = (int(CurrentHud()) + 1) % 4;
      SBX_SETTING(hud).Set(kHudModes[next]);
      return;
    }
  }
  if (!g_panels || EventWindow(event) != our_window) {
    return;
  }
  std::lock_guard lock(g_queue_mutex);
  if (g_queue.size() >= kMaxQueued) {
    return;
  }
  QueuedEvent& queued = g_queue.emplace_back();
  queued.event = event;
  if (event.type == SDL_EVENT_TEXT_INPUT && event.text.text) {
    queued.text = event.text.text;
  } else if (event.type == SDL_EVENT_TEXT_EDITING && event.edit.text) {
    queued.text = event.edit.text;
  }
}

bool PanelsShown() {
  return g_panels.load();
}

bool Visible() {
  return g_ready &&
         (g_panels || CurrentHud() != HudMode::kOff || g_shader_ids || NoticeShown());
}

void OnFrame(const FrameInfo& frame) {
  g_frame_ms[g_frame_ms_next] = float(frame.frame_ms);
  g_frame_ms_next = (g_frame_ms_next + 1) % kHistory;
  g_shader_ids = !frame.shader_ids.empty();
}

ImDrawData* BuildFrame(const FrameInfo& frame, NewFrameFn new_frame) {
  if (!g_ready) {
    return nullptr;
  }
  bool panels = g_panels;
  const bool shader_ids = !frame.shader_ids.empty();
  const HudMode hud = CurrentHud();
  if (!panels && hud == HudMode::kOff && !shader_ids && !NoticeShown()) {
    return nullptr;
  }
  ImGuiIO& io = ImGui::GetIO();
  if (panels != g_panels_were_shown) {
    // Keys and buttons held when the panels closed don't stay down.
    io.ClearInputKeys();
    io.ClearInputMouse();
    g_panels_were_shown = panels;
  }
  std::vector<QueuedEvent> events;
  {
    std::lock_guard lock(g_queue_mutex);
    events.swap(g_queue);
  }
  for (QueuedEvent& queued : events) {
    if (queued.event.type == SDL_EVENT_TEXT_INPUT) {
      queued.event.text.text = queued.text.c_str();
    } else if (queued.event.type == SDL_EVENT_TEXT_EDITING) {
      queued.event.edit.text = queued.text.c_str();
    }
    if (panels) {
      ImGui_ImplSDL3_ProcessEvent(&queued.event);
    }
  }

  new_frame();
  ImGui_ImplSDL3_NewFrame();  // the window's size and pixel density
  ImGui::NewFrame();
  if (hud != HudMode::kOff) {
    Hud(frame, hud);
  }
  Notice();
  if (shader_ids) {
    ShaderIdLegend(frame);
  }
  if (panels) {
    Panels(frame);
  }
  ImGui::Render();
  ImDrawData* data = ImGui::GetDrawData();
  return data && data->CmdListsCount ? data : nullptr;
}

bool TakeFrameDumpRequest() {
  bool requested = g_frame_dump_requested;
  g_frame_dump_requested = false;
  return requested;
}

void Notify(const std::string& text) {
  std::lock_guard lock(g_notice_mutex);
  g_notice = text;
  g_notice_until = std::chrono::steady_clock::now() + kNoticeTime;
}

}  // namespace renderer::overlay
