// SBX PC's entry point when built with the CMake option SBX_OWN_MAIN (the
// cut's step 6, docs/native-code.md "SBX's own main()"): no ReXGlue app,
// runtime, kernel or function dispatcher is made. In order:
// - the launcher's options and our settings from the command line and the
//   environment, the settings file, the log;
// - the settings this build needs forced on (each logged): SBX's kernel,
//   memory, start-up, audio output, input and system answers;
// - SDL's video on this thread, whose event loop the renderer's window and
//   its work run on;
// - the guest: SBX's memory with the title from the image map
//   (ASSETS/IMAGE/SBX.image), the data roots, input, the audio output, then
//   SBX's main guest thread running the game's start-up and main;
// - the event loop: closing the window, or the title ending, ends the process
//   (as ReXGlue's app did: the renderer's caches saved, the log flushed, no
//   teardown).
// The ReXGlue library is still linked until the cut; what of it still runs is
// listed in docs/native-code.md.

#include "app/app.h"

#include "audio/output_driver.h"
#include "base/launch.h"
#include "base/log.h"
#include "base/paths.h"
#include "base/settings.h"
#include "base/settings_file.h"
#include "base/version.h"
#include "debug/crash_log.h"
#include "debug/measure.h"
#include "game/archive.h"
#include "game/start_up.h"
#include "game/tables.h"
#include "guest.h"
#include "guest/kernel/threads.h"
#include "guest/kernel/title.h"
#include "guest/memory.h"
#include "hooks/custom_music.h"
#include "hooks/intro_movie.h"
#include "hooks/patch_loader.h"
#include "input/pads.h"
#ifdef SBX_RENDERER
#include "movies/movie.h"
#include "renderer/renderer.h"
#endif

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#else
#include <pwd.h>
#include <unistd.h>
#endif

namespace app {

namespace {

// The name ReXGlue's app had: its user data folder and log files are named
// after it.
constexpr char kGameName[] = "Shutokou Battle X";

// What step 6 needs: every import, thread, handle and page the game uses
// answered by SBX, the main thread SBX's, the title in SBX's memory, the
// audio mixer on an SBX thread, SBX's input and the system calls ReXGlue's
// XAM answered.
struct Forced {
  const char* name;
  const char* value;
};
constexpr Forced kForced[] = {
    {"sbx_kernel_helpers", "true"}, {"sbx_kernel_sync", "true"},
    {"sbx_kernel_tls", "true"},     {"sbx_kernel_threads", "true"},
    {"sbx_kernel_handles", "true"}, {"native_files", "true"},
    {"sbx_start_up", "true"},       {"native_start_up", "true"},
    {"sbx_image_map", "on"},        {"sbx_memory", "true"},
    {"sbx_audio_output", "true"},   {"sbx_input", "true"},
    {"sbx_system_offline", "true"},
};

std::filesystem::path ExecutableFolder() {
  const char* folder = SDL_GetBasePath();
  if (folder == nullptr) {
    return std::filesystem::current_path();
  }
  return std::filesystem::path(reinterpret_cast<const char8_t*>(folder));
}

// logs/<name>_<n>.log, one past the highest number there (ReXGlue's names).
std::filesystem::path NextLogFile(const std::filesystem::path& folder) {
  std::error_code error;
  std::filesystem::create_directories(folder, error);
  const std::string prefix = std::string(kGameName) + "_";
  int highest = 0;
  for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
    if (!entry.is_regular_file()) {
      continue;
    }
    const std::string stem = entry.path().stem().string();
    if (!stem.starts_with(prefix)) {
      continue;
    }
    int number = 0;
    const char* begin = stem.data() + prefix.size();
    const char* end = stem.data() + stem.size();
    auto [at, parse] = std::from_chars(begin, end, number);
    if (parse == std::errc() && at == end && number > highest) {
      highest = number;
    }
  }
  return folder / std::format("{}_{:03d}.log", kGameName, highest + 1);
}

void ForceSettings() {
  for (const Forced& forced : kForced) {
    sbx::SettingBase* setting = sbx::settings::Find(forced.name);
    if (setting == nullptr) {
      SBX_LOG_ERROR("settings: {} isn't in this build; SBX's own main() needs it", forced.name);
      continue;
    }
    if (setting->ValueText() == forced.value) {
      continue;
    }
    setting->SetText(forced.value, sbx::SettingSource::kRuntime);
    SBX_LOG_INFO("settings: {} forced to {} (this build makes no ReXGlue runtime)", forced.name,
                 forced.value);
  }
}

[[noreturn]] void Fatal(const std::string& text) {
  SBX_LOG_ERROR("{}", text);
  SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, kGameName, text.c_str(), nullptr);
  sbx::paths::ReleaseProfile();
  std::_Exit(EXIT_FAILURE);
}

// The window closed or the title ended: the renderer's caches saved, then the
// process ends with no teardown (guest threads may still be running).
[[noreturn]] void End() {
  SBX_LOG_INFO("app: closing");
#ifdef SBX_RENDERER
  renderer::Renderer_OnExit();
#endif
  sbx::paths::ReleaseProfile();
  base::FlushLog();  // the writer thread's queue (std::_Exit runs no exit handlers)
  std::_Exit(EXIT_SUCCESS);
}

bool EndsTheProgram(const SDL_Event& event) {
  return event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED;
}

}  // namespace

std::filesystem::path UserDataRoot() {
  // A profile's own save folder (the launcher's --profile).
  if (std::filesystem::path saves = sbx::paths::ProfileSaveFolder(); !saves.empty()) {
    return saves;
  }
#if defined(_WIN32)
  std::filesystem::path documents;
  PWSTR path = nullptr;
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, KF_FLAG_DEFAULT, nullptr, &path))) {
    documents = path;
  }
  CoTaskMemFree(path);
  return documents / kGameName;
#else
  if (const char* data = std::getenv("XDG_DATA_HOME")) {
    return std::filesystem::path(data) / kGameName;
  }
  if (const char* home = std::getenv("HOME")) {
    return std::filesystem::path(home) / ".local" / "share" / kGameName;
  }
  const passwd* user = getpwuid(getuid());
  return std::filesystem::path(user != nullptr ? user->pw_dir : ".") / ".local" / "share" /
         kGameName;
#endif
}

std::string WindowTitle() { return std::format("{} v{}", kGameName, sbx::kVersion); }

void Quit() {
  SDL_Event event{};
  event.type = SDL_EVENT_QUIT;
  SDL_PushEvent(&event);
}

}  // namespace app

int main(int argc, char* argv[]) {
  // The launcher's options, our settings from the command line and the
  // environment; nothing else reads the command line.
  const std::vector<std::string> args(argv, argv + argc);
  const std::vector<size_t> used = sbx::settings::ApplyLaunchOptions(args);
  const sbx::launch::Options& launch = sbx::launch::Get();
  const std::filesystem::path folder = app::ExecutableFolder();
  const std::filesystem::path assets = !launch.assets.empty() ? launch.assets : folder / "assets";
  settings_file::SetPath(launch.settings.empty() ? folder / "sbx.toml" : launch.settings);
  settings_file::SetProfilePath(sbx::paths::ProfileSettingsFile());
  settings_file::Load();
  base::StartLogFile(app::NextLogFile(folder / "logs").string(), base::LogLevelName());
  debug::crash_log::Install();
  sbx::settings::AddChangeListener([](const sbx::SettingBase& setting) {
    if (setting.name() == "log_level") {
      base::SetLogLevel(setting.ValueText());
    }
  });
  SBX_LOG_INFO("app: {} {} (SBX's own main()); assets {}, settings {}", sbx::kName,
               sbx::kVersion, assets.string(), settings_file::Path().string());
  if (!sbx::paths::ProfileFolder().empty()) {
    SBX_LOG_INFO("app: profile {}, saves in {}", sbx::paths::ProfileFolder().string(),
                 app::UserDataRoot().string());
    sbx::paths::MarkProfileInUse();
  }
  for (size_t i = 1, next = 0; i < args.size(); ++i) {
    if (next < used.size() && used[next] == i) {
      ++next;
      continue;
    }
    SBX_LOG_WARN("app: the argument '{}' isn't one of ours; ignored", args[i]);
  }
  app::ForceSettings();

#if defined(_WIN32)
  // Apartment-threaded COM on the main thread, as ReXGlue's app had it.
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
#endif
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    app::Fatal(std::format("SDL couldn't start its video: {}", SDL_GetError()));
  }
  SBX_LOG_INFO("app: SDL video driver {}", SDL_GetCurrentVideoDriver());
  if (!std::filesystem::is_directory(assets)) {
    app::Fatal(std::format("The game's files aren't there: {}", assets.string()));
  }

  // The title in SBX's memory, before anything touches guest memory.
  if (!guest::kernel::title::Start(assets)) {
    app::Fatal(std::format("The game's image couldn't be loaded from {} (see the log). Install "
                           "the game again with the launcher.",
                           (assets / "IMAGE").string()));
  }
  input::Start();
  measure::Start();
  sbx::settings::SetDataRoot(assets);  // the settings' required files
  game::SetArchiveDataRoot(assets);
  game::tables::SetRoot(assets);
  patch_loader::SetGameDataRoot(assets);
  custom_music::SetGameDataRoot(assets);
#ifdef SBX_RENDERER
  movies::movie::SetDataRoot(assets);
  hooks::IntroMovie_Setup(assets, nullptr);
#endif
  audio::driver::OpenWithGuestThread();

  namespace threads = guest::kernel::threads;
  const threads::Created main_thread =
      threads::StartMainThread(guest::SbxMemory()->base(), [](PPCContext& ctx, uint8_t* base) {
        guest::Guest g(ctx, base);
        game::start_up::RunGame(g);
      });
  if (main_thread.status != 0) {
    app::Fatal(std::format("SBX couldn't make the game's main thread (status 0x{:08X})",
                           main_thread.status));
  }
  SBX_LOG_INFO("app: the game runs on SBX's main thread (id {})", main_thread.thread_id);

  // The renderer makes its window and runs its window work on this thread
  // (SDL_RunOnMainThread runs as events are waited for).
  SDL_Event event;
  while (SDL_WaitEvent(&event)) {
    if (app::EndsTheProgram(event)) {
      app::End();
    }
  }
  app::Fatal(std::format("SDL's event loop stopped: {}", SDL_GetError()));
}
