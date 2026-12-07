// SBX PC's rex::ReXApp: paths, settings, audio and renderer setup.

#pragma once

#include <rex/rex_app.h>
#include <rex/runtime.h>

#include "audio/native_audio.h"
#include "base/log.h"
#include "base/settings.h"
#include "base/settings_file.h"
#include "game/archive.h"
#include "hooks/custom_music.h"
#include "hooks/intro_movie.h"
#include "hooks/patch_loader.h"
#ifdef SBX_RENDERER
#include "base/log_sdk.h"
#include "movies/movie.h"
#include "renderer/app_window.h"
#endif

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
  void OnConfigurePaths(rex::PathConfig& paths) override {
    if (paths.game_data_root.empty()) {
        paths.game_data_root =
            rex::filesystem::GetExecutableFolder() / "assets";
    }
    paths.config_path = rex::filesystem::GetExecutableFolder() / "sbx.toml";
    settings_file::SetPath(paths.config_path);
    if (!sbx::settings::LaunchOptionsApplied()) {
      // main.cpp's filter didn't run (no -Wl,--wrap=main).
      SBX_LOG_ERROR("settings: launch options weren't read (the command line wasn't filtered)");
    }
    settings_file::Load();
  }

  // Our own audio output replaces the SDK's render driver and Audio Worker.
  void OnPreSetup(rex::RuntimeConfig& config) override { native_audio::Configure(config); }

  // The .DAT archives, PATCH_DATA, ADDON_DATA and movies are all read from the
  // game data root. The intro movie reads A and Start from the input system.
  void OnPostSetup() override {
    game::SetArchiveDataRoot(game_data_root());
    patch_loader::SetGameDataRoot(game_data_root());
    custom_music::SetGameDataRoot(game_data_root());
#ifdef SBX_RENDERER
    movies::movie::SetDataRoot(game_data_root());
    hooks::IntroMovie_Setup(game_data_root(), runtime()->input_system());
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
