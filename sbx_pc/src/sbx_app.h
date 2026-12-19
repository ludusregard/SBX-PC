// SBX PC's rex::ReXApp: paths, settings, audio and renderer setup.

#pragma once

#include <rex/rex_app.h>
#include <rex/runtime.h>

#include "audio/native_audio.h"
#include "base/launch.h"
#include "base/log.h"
#include "base/log_sdk.h"
#include "base/paths.h"
#include "base/settings.h"
#include "base/settings_file.h"
#include "debug/measure.h"
#include "game/archive.h"
#include "game/tables.h"
#include "hooks/custom_music.h"
#include "hooks/intro_movie.h"
#include "hooks/patch_loader.h"
#include "input/pads.h"
#include "system/call_table.h"
#include "system/image_map.h"
#ifdef SBX_KERNEL_IMPORTS
#include "guest/kernel/title.h"
#endif
#ifdef SBX_RENDERER
#include "movies/movie.h"
#include "renderer/app_window.h"
#endif

SBX_SETTING_DECLARE(bool, sbx_input);  // input/pads.cpp

class SbxApp : public rex::ReXApp {
 public:
  using rex::ReXApp::ReXApp;

  static std::unique_ptr<rex::ui::WindowedApp> Create(
      rex::ui::WindowedAppContext& ctx) {
    return std::unique_ptr<SbxApp>(new SbxApp(ctx, "Shutokou Battle X",
        PPCImageConfig));
  }

  // Settings live in sbx.toml next to sbx.exe (the SDK would name it after the
  // window title). Ours are read here; the SDK reads its cvars from the same
  // file right after.
  // The launcher's --assets and --settings (base/launch.h) take their place;
  // with --profile the profile's settings are read over them and its save
  // folder is the user data root (base/paths.h).
  void OnConfigurePaths(rex::PathConfig& paths) override {
    const sbx::launch::Options& launch = sbx::launch::Get();
    if (!launch.assets.empty()) {
      paths.game_data_root = launch.assets;
    } else if (paths.game_data_root.empty()) {
        paths.game_data_root =
            rex::filesystem::GetExecutableFolder() / "assets";
    }
    paths.config_path = launch.settings.empty()
                            ? rex::filesystem::GetExecutableFolder() / "sbx.toml"
                            : launch.settings;
    settings_file::SetPath(paths.config_path);
    settings_file::SetProfilePath(sbx::paths::ProfileSettingsFile());
    if (std::filesystem::path saves = sbx::paths::ProfileSaveFolder(); !saves.empty()) {
      paths.user_data_root = saves;
      sbx::paths::MarkProfileInUse();
    }
    if (!sbx::settings::LaunchOptionsApplied()) {
      // main.cpp's filter didn't run (no -Wl,--wrap=main).
      SBX_LOG_ERROR("settings: launch options weren't read (the command line wasn't filtered)");
    }
    settings_file::Load();
    // Settings that were the SDK's cvars: the SDK reads the file next and
    // keeps these values.
    base::HandSettingsToSdk();
  }

  // Our own audio output replaces the SDK's render driver and Audio Worker;
  // with --sbx_input SBX's input replaces its input system.
  void OnPreSetup(rex::RuntimeConfig& config) override {
    native_audio::Configure(config);
    if (SBX_GET(sbx_input)) {
      config.input_factory = nullptr;
    }
  }

  // The .DAT archives, PATCH_DATA, ADDON_DATA and movies are all read from the
  // game data root. The intro movie reads A and Start from the input system.
  void OnPostSetup() override {
    input::Start();
    measure::Start();
    game::SetArchiveDataRoot(game_data_root());
    game::tables::SetRoot(game_data_root());
    patch_loader::SetGameDataRoot(game_data_root());
    custom_music::SetGameDataRoot(game_data_root());
#ifdef SBX_RENDERER
    movies::movie::SetDataRoot(game_data_root());
    hooks::IntroMovie_Setup(game_data_root(), runtime()->input_system());
#endif
  }

  // default.xex is loaded and the SDK's function table is full; the game
  // hasn't started. The call table check (--check_call_table), the image
  // map (--sbx_image_map) and SBX's own memory with the title in it
  // (--sbx_memory) are made here.
  void OnPostLoadXexImage() override {
    sbx::call_table::CheckAgainstSdk();
    sbx::image_map::OnImageLoaded(game_data_root());
#ifdef SBX_KERNEL_IMPORTS
    guest::kernel::title::Start(game_data_root());
#endif
  }

#ifdef SBX_RENDERER
  // The renderer draws in its own window; the SDK's is hidden and gets its events.
  bool SetupPresentation() override {
    if (!rex::ReXApp::SetupPresentation()) {
      return false;
    }
    renderer::AppWindow_SetSdkWindow(window());
    return true;
  }

  // Our log takes over the file the SDK just opened.
  void OnPostInitLogging() override { base::TakeOverSdkLogFile(); }
#endif
};
