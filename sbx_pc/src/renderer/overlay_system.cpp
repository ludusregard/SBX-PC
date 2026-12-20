// The overlay's system side (overlay_system.h): the system dialogs, the
// achievements' pop-ups and F4's Achievements tab. Render thread.

#include "renderer/overlay_system.h"

#include "base/imgui_style.h"
#include "base/log.h"
#include "input/pads.h"
#include "system/achievements.h"
#include "system/system_ui.h"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace renderer::overlay::system {
namespace {

using Clock = std::chrono::steady_clock;
namespace achievements = sbx::achievements;
namespace system_ui = sbx::system_ui;

constexpr ImVec4 kAccent = base::kImGuiAccent;
constexpr auto kPopupTime = std::chrono::seconds(5);
constexpr auto kPopupFade = std::chrono::milliseconds(500);
// A stick past this counts as a D-pad press in a dialog.
constexpr int16_t kStickPress = 16000;

// --- Pictures ---

// The achievements' pictures as ImGui textures (the back-end uploads them,
// again after a renderer switch). Kept for the run.
struct Picture {
  ImTextureData* texture = nullptr;
  bool failed = false;
};
std::map<std::string, Picture> g_pictures;

ImTextureData* PictureOf(const std::filesystem::path& path) {
  if (path.empty() ||
      (ImGui::GetIO().BackendFlags & ImGuiBackendFlags_RendererHasTextures) == 0) {
    return nullptr;
  }
  const std::u8string name = path.u8string();
  Picture& picture = g_pictures[std::string(name.begin(), name.end())];
  if (picture.texture != nullptr || picture.failed) {
    return picture.texture;
  }
  picture.failed = true;
  SDL_Surface* loaded = SDL_LoadPNG(reinterpret_cast<const char*>(name.c_str()));
  if (loaded == nullptr) {
    SBX_LOG_WARN("achievements: can't read {}: {}", path.string(), SDL_GetError());
    return nullptr;
  }
  SDL_Surface* pixels = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32);
  SDL_DestroySurface(loaded);
  if (pixels == nullptr) {
    SBX_LOG_WARN("achievements: can't convert {}: {}", path.string(), SDL_GetError());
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

// The picture at `size`, dimmed when locked; a blank square if there's none.
void DrawPicture(const std::filesystem::path& path, float size, bool unlocked) {
  if (ImTextureData* texture = PictureOf(path)) {
    const ImVec4 tint = unlocked ? ImVec4(1, 1, 1, 1) : ImVec4(0.45f, 0.45f, 0.45f, 0.8f);
    ImGui::ImageWithBg(texture->GetTexRef(), ImVec2(size, size), ImVec2(0, 0), ImVec2(1, 1),
                       ImVec4(0, 0, 0, 0), tint);
    return;
  }
  ImGui::Dummy(ImVec2(size, size));
}

// --- Pop-ups ---

struct Popup {
  bool active = false;
  achievements::Achievement achievement;
  Clock::time_point start;
};
Popup g_popup;

void UpdatePopup() {
  const Clock::time_point now = Clock::now();
  if (g_popup.active && now - g_popup.start >= kPopupTime) {
    g_popup.active = false;
  }
  if (!g_popup.active) {
    if (std::optional<achievements::Achievement> next = achievements::TakePopup()) {
      g_popup.achievement = std::move(*next);
      g_popup.start = now;
      g_popup.active = true;
    }
  }
}

void DrawPopup() {
  if (!g_popup.active) {
    return;
  }
  const auto left = kPopupTime - (Clock::now() - g_popup.start);
  const float alpha =
      left < kPopupFade ? std::max(0.0f, std::chrono::duration<float>(left).count() /
                                             std::chrono::duration<float>(kPopupFade).count())
                        : 1.0f;
  const ImGuiViewport* viewport = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
                                 viewport->WorkPos.y + viewport->WorkSize.y * 0.9f),
                          ImGuiCond_Always, ImVec2(0.5f, 1.0f));
  ImGui::SetNextWindowBgAlpha(0.85f * alpha);
  ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
  if (ImGui::Begin("##achievement", nullptr,
                   ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                       ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs)) {
    const achievements::Achievement& a = g_popup.achievement;
    DrawPicture(a.picture, ImGui::GetFontSize() * 3.0f, true);
    ImGui::SameLine();
    ImGui::BeginGroup();
    ImGui::TextColored(kAccent, "Achievement unlocked");
    ImGui::TextUnformatted(a.name.c_str());
    if (a.points != 0) {
      ImGui::TextDisabled("%u points", a.points);
    }
    ImGui::EndGroup();
  }
  ImGui::End();
  ImGui::PopStyleVar();
}

// --- Notices (system_ui::ShowNotice), drawn like the pop-ups, above them ---

struct NoticeShown {
  bool active = false;
  system_ui::Notice notice;
  Clock::time_point start;
};
NoticeShown g_notice;

void UpdateNotice() {
  const Clock::time_point now = Clock::now();
  if (g_notice.active && now - g_notice.start >= kPopupTime) {
    g_notice.active = false;
  }
  if (!g_notice.active) {
    if (std::optional<system_ui::Notice> next = system_ui::TakeNotice()) {
      g_notice.notice = std::move(*next);
      g_notice.start = now;
      g_notice.active = true;
    }
  }
}

void DrawNotice() {
  if (!g_notice.active) {
    return;
  }
  const auto left = kPopupTime - (Clock::now() - g_notice.start);
  const float alpha =
      left < kPopupFade ? std::max(0.0f, std::chrono::duration<float>(left).count() /
                                             std::chrono::duration<float>(kPopupFade).count())
                        : 1.0f;
  const ImGuiViewport* viewport = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
                                 viewport->WorkPos.y + viewport->WorkSize.y * 0.75f),
                          ImGuiCond_Always, ImVec2(0.5f, 1.0f));
  ImGui::SetNextWindowBgAlpha(0.85f * alpha);
  ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(viewport->WorkSize.x * 0.6f, FLT_MAX));
  ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
  if (ImGui::Begin("##notice", nullptr,
                   ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                       ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs)) {
    ImGui::TextColored(kAccent, "%s", g_notice.notice.title.c_str());
    ImGui::PushTextWrapPos(viewport->WorkSize.x * 0.55f);
    ImGui::TextUnformatted(g_notice.notice.text.c_str());
    ImGui::PopTextWrapPos();
  }
  ImGui::End();
  ImGui::PopStyleVar();
}

// --- Dialogs ---

// The open dialog's selection and the pads' last buttons (presses are
// counted from the first frame it's drawn, so a button held then isn't one).
struct DialogInput {
  uint64_t id = 0;
  uint32_t selected = 0;
  uint16_t previous_buttons = 0;
  bool pad_seen = false;
};
DialogInput g_dialog;

uint16_t PadButtons(const input::Gamepad& pad) {
  uint16_t buttons = pad.buttons;
  if (pad.thumb_lx < -kStickPress) buttons |= input::kDpadLeft;
  if (pad.thumb_lx > kStickPress) buttons |= input::kDpadRight;
  if (pad.thumb_ly > kStickPress) buttons |= input::kDpadUp;
  if (pad.thumb_ly < -kStickPress) buttons |= input::kDpadDown;
  return buttons;
}

void DrawDialog() {
  const std::optional<system_ui::OpenDialog> open = system_ui::FrontDialog();
  if (!open) {
    g_dialog = {};
    return;
  }
  const system_ui::Dialog& dialog = open->dialog;
  const bool first = open->id != g_dialog.id;
  if (first) {
    g_dialog = {};
    g_dialog.id = open->id;
    g_dialog.selected = dialog.focus;
  }
  const uint32_t count = uint32_t(dialog.buttons.size());

  int move = 0;
  bool choose = false;
  bool cancel = false;
  if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) || ImGui::IsKeyPressed(ImGuiKey_UpArrow) ||
      (ImGui::IsKeyPressed(ImGuiKey_Tab) && ImGui::GetIO().KeyShift)) {
    move = -1;
  } else if (ImGui::IsKeyPressed(ImGuiKey_RightArrow) || ImGui::IsKeyPressed(ImGuiKey_DownArrow) ||
             ImGui::IsKeyPressed(ImGuiKey_Tab)) {
    move = 1;
  }
  if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) ||
      ImGui::IsKeyPressed(ImGuiKey_Space, false)) {
    choose = true;
  }
  if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
    cancel = true;
  }
  input::Gamepad pad;
  if (input::ReadForSystem(&pad)) {
    const uint16_t buttons = PadButtons(pad);
    const uint16_t pressed = g_dialog.pad_seen ? uint16_t(buttons & ~g_dialog.previous_buttons) : 0;
    g_dialog.previous_buttons = buttons;
    g_dialog.pad_seen = true;
    if ((pressed & (input::kDpadLeft | input::kDpadUp)) != 0) {
      move = -1;
    } else if ((pressed & (input::kDpadRight | input::kDpadDown)) != 0) {
      move = 1;
    }
    choose |= (pressed & input::kA) != 0;
    cancel |= (pressed & input::kB) != 0;
  }
  g_dialog.selected = uint32_t((int(g_dialog.selected) + move + int(count)) % int(count));

  const ImGuiViewport* viewport = ImGui::GetMainViewport();
  ImGui::GetBackgroundDrawList()->AddRectFilled(
      viewport->Pos, ImVec2(viewport->Pos.x + viewport->Size.x, viewport->Pos.y + viewport->Size.y),
      IM_COL32(0, 0, 0, 110));
  ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
                                 viewport->WorkPos.y + viewport->WorkSize.y * 0.5f),
                          ImGuiCond_Always, ImVec2(0.5f, 0.5f));
  ImGui::SetNextWindowSizeConstraints(ImVec2(viewport->WorkSize.x * 0.25f, 0),
                                      ImVec2(viewport->WorkSize.x * 0.6f, viewport->WorkSize.y * 0.8f));
  ImGui::SetNextWindowBgAlpha(0.95f);
  if (first) {
    ImGui::SetNextWindowFocus();
  }
  uint32_t choice = system_ui::kCancelled;
  bool answered = false;
  if (ImGui::Begin("##system_dialog", nullptr,
                   ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav |
                       ImGuiWindowFlags_NoMove)) {
    if (!dialog.title.empty()) {
      ImGui::TextColored(kAccent, "%s", dialog.title.c_str());
      ImGui::Separator();
    }
    ImGui::PushTextWrapPos(viewport->WorkSize.x * 0.55f);
    ImGui::TextUnformatted(dialog.text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    for (uint32_t i = 0; i < count; i++) {
      if (i != 0) {
        ImGui::SameLine();
      }
      const bool selected = i == g_dialog.selected;
      if (selected) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        ImGui::PushStyleColor(ImGuiCol_Border, kAccent);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
      }
      const std::string label = dialog.buttons[i] + "##" + std::to_string(i);
      if (ImGui::Button(label.c_str())) {
        choice = i;
        answered = true;
      }
      if (selected) {
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
      }
    }
  }
  ImGui::End();
  if (!answered && choose) {
    choice = g_dialog.selected;
    answered = true;
  }
  if (!answered && cancel && dialog.can_cancel) {
    choice = system_ui::kCancelled;
    answered = true;
  }
  if (answered) {
    system_ui::Answer(open->id, choice);
  }
}

// An unlock's day (UTC), from its file time.
std::string Day(uint64_t file_time) {
  using namespace std::chrono;
  const sys_seconds when{seconds(achievements::UnixSeconds(file_time))};
  const year_month_day day{floor<days>(when)};
  return std::format("{:04}-{:02}-{:02}", int(day.year()), unsigned(day.month()),
                     unsigned(day.day()));
}

}  // namespace

bool Visible() {
  UpdatePopup();
  UpdateNotice();
  return g_popup.active || g_notice.active || system_ui::DialogOpen();
}

bool TakesInput() { return system_ui::DialogOpen(); }

void Draw() {
  DrawPopup();
  DrawNotice();
  DrawDialog();
}

void AchievementsTab() {
  const std::vector<achievements::Achievement> list = achievements::List();
  if (list.empty()) {
    ImGui::TextDisabled("No achievements list. Install the game with the launcher to get it.");
    return;
  }
  uint32_t unlocked_count = 0;
  uint32_t points = 0;
  uint32_t total_points = 0;
  std::vector<uint64_t> times;
  for (const achievements::Achievement& a : list) {
    times.push_back(achievements::UnlockTime(a.id));
    total_points += a.points;
    if (times.back() != 0) {
      unlocked_count++;
      points += a.points;
    }
  }
  ImGui::Text("%u of %zu unlocked, %u of %u points", unlocked_count, list.size(), points,
              total_points);
  const achievements::Texts secret = achievements::SecretTexts();
  const float picture = ImGui::GetFontSize() * 2.5f;
  if (!ImGui::BeginTable("achievements", 3,
                         ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
                             ImGuiTableFlags_ScrollY)) {
    return;
  }
  ImGui::TableSetupColumn("##picture", ImGuiTableColumnFlags_WidthFixed, picture);
  ImGui::TableSetupColumn("##text", ImGuiTableColumnFlags_WidthStretch);
  ImGui::TableSetupColumn("##points", ImGuiTableColumnFlags_WidthFixed,
                          ImGui::CalcTextSize("0000-00-00").x);
  for (size_t i = 0; i < list.size(); i++) {
    const achievements::Achievement& a = list[i];
    const bool unlocked = times[i] != 0;
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    const bool secret_now = !unlocked && a.hidden;
    DrawPicture(secret_now ? std::filesystem::path() : a.picture, picture, unlocked);
    ImGui::TableNextColumn();
    if (unlocked) {
      ImGui::TextColored(kAccent, "%s", a.name.c_str());
    } else {
      ImGui::TextUnformatted(secret_now ? secret.name.c_str() : a.name.c_str());
    }
    const std::string& text = secret_now ? secret.description
                              : unlocked || a.locked_description.empty() ? a.description
                                                                         : a.locked_description;
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
    ImGui::TableNextColumn();
    ImGui::Text("%u", a.points);
    if (unlocked) {
      ImGui::TextDisabled("%s", Day(times[i]).c_str());
    }
  }
  ImGui::EndTable();
}

}  // namespace renderer::overlay::system
