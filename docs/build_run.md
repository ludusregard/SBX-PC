# Build and run

## Requirements

- Windows 10 or 11, or Linux, on a 64-bit x86 CPU with SSE4.2.
- git, clang 19 or newer (`clang`/`clang++` on `PATH`; on Linux, 20 or
  newer, below), CMake 3.25 or newer, Ninja, Python 3. Known to work: clang
  22.1.7 targeting MSVC 19.51, CMake 4.3.3, Ninja. The SDK's own CI uses
  older clang, so new-compiler errors in third-party code are possible;
  check the log first.
- Clone with its submodules (`rexglue-sdk`, FFmpeg, xxHash, SPIRV-Cross).
- FFmpeg is upstream n9.0.2 (`sbx_pc/thirdparty/FFmpeg`), built by
  `sbx_pc/cmake/ffmpeg.cmake` from the pre-made configs in
  `sbx_pc/thirdparty/ffmpeg-config/<platform>/` (configure never runs in the
  build). It's trimmed to what the game uses: the asf demuxer with
  wmv3/wmav2 for the game's movies, xma2 for XMA sounds, ogg/flac/mp3/wav
  with their decoders and libswresample for custom music, and mov with
  hevc/h264/ac3/aac for loose MP4 movies. To add a component, run
  configure (n9.0.2, Linux) with the old and new options and carry the
  difference to both platforms (the options are in each `config.h`'s
  `FFMPEG_CONFIGURATION`). It's static with hidden symbols, and its targets
  are named `sbx_*`, so it stays apart from the SDK's own FFmpeg in
  `rexruntime`.
- The game files in `assets/` (the user's copy, not committed): the
  manifest reads the retail `assets/default.xex`; the Python tools need the
  decrypted copy, `assets/default.xex.decrypt`. Both builds need
  `default.xex`, since codegen reruns whenever its inputs change.
- The D3D12 backend, on Windows:
  - Windows SDK 10.0.22621 or later (`d3d12.h`, `dxgi1_6.h`,
    `d3dcompiler.h`): https://developer.microsoft.com/windows/downloads/windows-sdk/
  - DXC (DirectXShaderCompiler) release archive, for `dxcompiler.dll`,
    `dxil.dll` and `dxcapi.h`, extracted into `sbx_pc/thirdparty/dxc/`
    (git-ignored, like `eos_sdk`):
    https://github.com/microsoft/DirectXShaderCompiler/releases (v1.9.2607,
    July 2026, or newer). The build copies the two DLLs next to `sbx_pc.exe`.
  - SPIRV-Cross: the submodule at `sbx_pc/thirdparty/SPIRV-Cross`
    (`git submodule update --init sbx_pc/thirdparty/SPIRV-Cross`), tag
    `vulkan-sdk-1.4.350.1`.
  - Optional, for debugging: Windows' "Graphics Tools" optional feature
    (the D3D debug layers) and PIX: https://devblogs.microsoft.com/pix/download/
  - Not needed: the D3D12 Agility SDK.

  Without SPIRV-Cross or DXC in `thirdparty/`, CMake builds without the
  D3D12 backend (its configure log says which); `SBX_HAS_D3D12` is defined
  when it finds both.
- The Vulkan SDK isn't needed to build: the Vulkan headers are the SDK's
  own (`rexglue-sdk/thirdparty/vulkan-headers`). Recompiling the shaders
  (`sbx_pc/src/renderer/shaders/compile*.py`, `compile.sh`) needs its
  `glslangValidator` and `spirv-opt`.
- Online play over the internet needs the EOS SDK at build time:
  `docs/online.md`, "Building with EOS". Without it, SBX builds without the
  EOS backend.

## Windows

From `sbx_pc/`:

```bat
python tools\fix_symlink_stubs.py   rem after a fresh clone or a submodule update
codegen.bat           rem configure, build rexglue, recompile the XEX, configure again
build.bat             rem out\build\win-amd64-relwithdebinfo\, the test install, then the Linux build in WSL
run.bat               rem the launcher in the test install (set up from a disc image, then play)
run.bat --log_level=debug   rem the same; options go to the launcher
cleanup.bat           rem the repo's leftovers (Python caches, patch rejects, the runs' logs and settings); asks first
py build_release.py   rem release\sbx-v<version>-*: Windows .zip, Linux .tar.gz, assets .zip
```

- `fix_symlink_stubs.py` replaces the SDK's symlink stubs with real files
  (`docs/codegen.md`, "Symlink stubs on Windows").
- `build.bat [preset]` (default `win-amd64-relwithdebinfo`) configures
  every time, builds Windows, then Linux (see "Linux" below). The Linux half
  runs only if the Windows build succeeded; `SBX_NO_LINUX=1` skips it. It
  stops if there's no generated code yet (run `codegen.bat` first).
- After the build, `build.bat` lays out the test install
  `out\install\<preset>\` as the launcher expects it (`docs/launcher.md`,
  "Layout"): `sbx.exe` at its root; `SBX\` with `sbx_pc.exe`, every DLL,
  `eos\` and `game.xml`; `SBX\PATCH_DATA`, `SBX\ADDON_DATA` and
  `SBX\ASSETS\REMAP` are junctions to the repo's `assets` folders, so edits
  show without copying. Every build deletes the last runs' `sbx.toml`,
  `logs\` and `frame_dumps\` there and in the build folder (the shader
  caches stay). The disc install (`SBX\ASSETS`, `install.xml`) is kept;
  `SBX_FRESH_INSTALL=1` deletes it too, to test setting up again.
- `run.bat` opens the launcher there (`SBX_PRESET` picks another build;
  options go to the launcher, e.g. `--verify`). The engine runs only from an
  install: it's built with SBX's own `main()` (`SBX_OWN_MAIN`, "Settings"
  below), which reads the installed image map, never `default.xex`.
- The renderer is the one the `renderer_api` setting picks: Vulkan by
  default, or D3D12 (next start; `docs/renderer.md`).
- The SDK is configured with `REXGLUE_USE_VULKAN=ON` and
  `REXGLUE_USE_D3D12=OFF` (`CMakeLists.txt`): on Windows it defaults to
  D3D12, which leaves out the Vulkan headers. SBX's own D3D12 backend
  doesn't use the SDK's. SDL is a DLL on Windows
  (`patches/rexglue-sdk/0001-windows-sdl-dll.patch`), so the game and
  `rexruntime.dll` share one SDL, with SDL's Vulkan support on. The Xenos
  shader translator (to SPIR-V) is built from the SDK's sources into a
  static library of SBX's own, `sbx_xenos_shaders`, linked into `sbx`.
- The SDK patches in `patches/rexglue-sdk/` are applied by CMake, each
  skipped if already applied. The window title, `v<version>`, is set by
  `python set_build_number.py <version>` (from the repo root): it changes
  the title line in `0002-title.patch`, resets the SDK's
  `include/rex/version.h.in` and applies the patch again; then rebuild.

## Linux

From `sbx_pc/`, on Linux or in WSL:

```sh
./setup_linux.sh      # once (Ubuntu 24.04): clang 20, lld, CMake, Ninja, X11/Wayland/audio headers
./build.sh            # out/build/linux-amd64-relwithdebinfo/, then the test install
./run.sh              # the launcher in the test install
```

- `build.sh [preset]` takes the `linux-amd64-*` presets in
  `CMakePresets.json`. `build.bat <win preset>` runs it in WSL with the
  matching one (`win-amd64-debug` -> `linux-amd64-debug`); that needs WSL
  with Ubuntu 24.04 and `./setup_linux.sh` run once in it.
- WSL: the default distro, or `SBX_WSL_DISTRO=<name>`. It builds in the same
  checkout through `/mnt/<drive>`, which is slower than the Windows build;
  the first build compiles the SDK and generated code again for Linux.
- Both builds share `generated/`. Codegen writes only files whose content
  changed, and Linux and Windows codegen give the same output, so one build
  doesn't make the other recompile the generated code.
- Each build has its own `out/build/<preset>/` folder. The ninja
  depfile copies live there, so `generated/default/codegen.d` being
  rewritten with the other platform's paths does no harm.
- A Windows checkout seen from WSL belongs to another user, and git refuses
  to work in it. The build calls git (SDK patches, version string), so
  `build.sh` allows every directory through `GIT_CONFIG_*` environment
  variables for that run only; no git config is changed.
- Run `fix_symlink_stubs.py` on Windows first, as for the Windows build: it
  replaces the stubs both builds read (libmspack, o1heap).
- The compiler is the newest `clang-<version>` (20 or later) found, else a
  plain `clang` if it's 20 or later. clang 20 is what the SDK's Linux CI
  uses.
- `build.sh` lays out `out/install/<preset>/` as `build.bat` does, with
  symbolic links in place of the junctions and the `.so` files beside
  `sbx_pc`. `build.bat` hands `SBX_FRESH_INSTALL` on to it. On a drive that
  ignores case (a Windows drive seen from WSL) the launcher `sbx` and the
  folder `SBX` can't both exist, so there the test install goes in
  `~/sbx_pc_install/<preset>/` instead (`run.sh` finds it).
- `run.sh` opens the launcher there (`SBX_PRESET` picks another build).

## Logs

- Build logs, overwritten each run: `sbx_pc/out/codegen.log`,
  `out/build.log`, `out/build_linux.log`. On a failure the scripts show the
  last lines and every "error" line, and `codegen.bat`/`build.bat` wait for
  a key (`SBX_NOPAUSE=1` skips that).
- The game's logs go to `logs/` next to `sbx_pc.exe` (in the test install,
  `SBX\logs\`). A writer thread writes them in batches (error lines at
  once, so a crash's lines are in the file); `--log_async=false` writes and
  flushes each line on the thread logging it.
- The user runs the game: they play, quit, and say what they saw.

## Settings

`sbx.toml` next to `sbx_pc.exe`, flat `name = value` lines loaded at every
start (before `SBX_<NAME>` variables and the command line, which win over
it). No `[sections]`: the SDK reads `[Input]` + `mnk_mode` as
`Input_mnk_mode`.

- Our settings are `sbx::Setting`s (`src/base/settings.h`): defined with
  `SBX_SETTING_BOOL/INT/FLOAT/DOUBLE/STRING(name, default, "Tab", "Group",
  "description"[, sbx::kRestart])` at file scope, declared elsewhere with
  `SBX_SETTING_DECLARE(type, name)`, read with `SBX_GET(name)`. The tab and
  group place it in F4. `sbx::kRestart` marks one that applies at the next
  start; the rest apply at once. `SBX_SETTING_REQUIRES(name, "file", "why")`
  after the definition names a file under the game data it needs: without it
  the setting is grayed out in F4 (and in the launcher, from the engine info's
  `Requires`), the tooltip says why, and the code reading it treats it as off
  (`SettingBase::available()`).
- Our arguments are taken off the command line before ReXGlue sees it
  (Linux `--wrap=main`, Windows a `.CRT$XCY` initializer). The settings
  ReXGlue had as cvars (`fullscreen`, `log_level`, `audio_mute`,
  `audio_maxqframes`, the input binds) are SBX settings now, handed on to
  the SDK's cvars of the same name while it's linked (`src/base/log_sdk.*`).
- Environment variables: `SBX_<NAME>`; the old `REX_<NAME>` names are
  still read, with a warning, for this release.
- The cut's measures (`log_imports`, `log_originals`, `log_recompiled`)
  need a build configured with `-DSBX_MEASURE=ON`.
- The engine's sources compile with a precompiled header of standard
  headers (`src/precompiled.h`, `-DSBX_PCH=OFF` without it). It holds
  standard headers only, so each source still includes what it uses; the
  container check (`check.py`) builds without it unless given `--pch`.
- SBX's kernel imports (`--sbx_kernel_*`) are built unless
  `-DSBX_KERNEL_IMPORTS=OFF`: if a build with them can't start (ReXGlue's
  own answers not found by name), that option leaves the imports ReXGlue's.
- `SBX_OWN_MAIN` (on, also set in `CMakePresets.json` so older build
  folders follow) builds SBX's own `main()` (the cut's step 6: no ReXGlue
  app, runtime or kernel made, no `default.xex` read; needs
  `SBX_KERNEL_IMPORTS`, not with `SBX_MEASURE`). Install the game again with
  this version's launcher first (the image map gained the thread-slot field);
  an old install is refused. `-DSBX_OWN_MAIN=OFF` builds ReXGlue's app
  instead, which needs `default.xex` in the assets.
- F4's Save button writes the settings changed in the menu into the file,
  keeping its other lines and comments (`src/base/settings_file.cpp`).
  Restart-only settings changed in F4 are saved for the next start.
- With the launcher's `--profile=<folder>` the profile's `sbx.toml` is read
  over this one for the player's settings (controls, gameplay, camera,
  music, online name and region; not the language; `src/base/settings_scope.h`),
  F4 saves those there, and the saves and unlocks go in the profile's
  `saves/` and `achievements/` (`src/base/paths.h`; `docs/launcher.md`,
  "Profiles"). Without it (`run.bat`, `run.sh`)
  everything is as above.
- `run.bat`/`run.sh` make the test install's `SBX\sbx.toml` when it's
  missing, which is after every build: `fullscreen = true`,
  `mnk_mode = true`, `new_music_roll = 1` (`run.sh` also
  `skip_cutscenes = true`), every override that's off by default turned on
  (`native_*`, `sbx_*`) and `sbx_image_map = "on"`.

### ITC (F4: Game / ITC)

Optional behaviors from the sister game, each its own setting, all off:

- `brake_to_reverse`: brake held below 1 km/h without throttle backs up;
  backing up, throttle above 1 km/h brakes. Only the input record changes, so
  replays and online play stay exact. The reverse button still works.
- `disable_speed_cameras`: the free run's eight speed cameras (race mode 2,
  RaceModeZones; set off above 200 or 250 km/h at their spots) don't start:
  no red tint, no km/h-over entry in the race entry's factor list, and in the
  replays' TV view no fixed shot of the spot. A camera already set off runs
  to its end. Replays play the same either way (the cameras never change the
  driving; the TV view's shot only pauses playback around it). Online races
  aren't race mode 2, so they never had them. Needs `native_race_camera`.
- `speed_camera_shake`: the chase camera's target moves by up to 0.0173 in
  the view's right and up each tick, from 150 km/h, full at 250. A host
  generator (the game's rand is untouched), per tick, so frames between
  ticks blend it. Needs `native_camera_modes`.
- `replay_filters`: in replays and the attract race each TV camera shot
  takes a random look on the race's color filter (effect 2): none (the
  course's own values), black and white, bright or sepia, with the sister
  game's values. Visual only (a host generator). Needs `native_camera_modes`.
- `units` (metric / imperial; metric by default): imperial shows mph,
  miles, hp, lb-ft and lb: the race HUDs' speed and distance left, the
  speed camera's "over" figure, the user info speeds and mileage, the specs
  (dealer, garage, car list, spec sheet, power graph, tuning, the type 12
  car pick), the tuning screen's gear top speeds, and the language's text
  through unit tags (docs/game_data.md, "Unit tags"). Display only: replays
  and online play are unchanged. The car cockpit's gauges (needles and
  digital speed) stay km/h. The HUD's unit word is a picture, from the
  language's `UNITS/IMPERIAL` TOC (read at start). `speedometer_mph`, the
  old name, still works: on means imperial.

`pc_hotkeys` (on: F11 or Alt+Enter fullscreen, Ctrl+Q quit, exact modifiers,
not passed to the key binds) and `exclusive_fullscreen` (off: fullscreen sets
the display's mode, the closest to `--width`/`--height` if set) are in
Graphics / Window.

Mouse capture: `mnk_mode` with `mnk_mouse` holds the pointer (relative mode)
while the window has focus. It lets go while the F4 panels or a system
dialog are open (the cursor shows and the keys and mouse read neutral for the
game) and takes it back on the next read after they close.

## Releases

`py build_release.py [preset]` (default `win-amd64-relwithdebinfo`) asks for
a version and packages the program only, no game files, in
`sbx_pc/release/`, in the launcher's layout (`docs/launcher.md`, "Layout"):

- `sbx-v<version>-win-amd64.zip`: the launcher `sbx.exe` and `SDL3rd.dll`
  at the root; `SBX/` with `sbx_pc.exe`, the DLLs, `game.xml`, a starting
  `sbx.toml` (`online_backend = "eos"`, `online_log = true`), and `eos/config.ini` when the build has it (else a
  notice: online play falls back to LAN without the EOS runtime, and
  `online_backend = eos` won't work without the config).
- `sbx-v<version>-linux-amd64.tar.gz`, when the matching Linux build
  exists: the same with `sbx` at the root and `sbx_pc` and its `.so` files
  in `SBX/` (a tar keeps the executable bits). The Linux debug info is
  stripped in WSL; a failed strip leaves them unstripped.
- `sbx-v<version>-assets.zip`, to unpack over either: `SBX/PATCH_DATA/`,
  `SBX/ADDON_DATA/` and `SBX/ASSETS/REMAP/` (without `REMAP` only SBX discs
  install).

Then it refreshes the Windows test install in `release_test/sbx/` with
copies (not links), keeping its disc install (`SBX/ASSETS` but `REMAP`,
`SBX/install.xml`); the first time, open `sbx.exe` there and install from a
disc. The old flat layout's `assets/` folder there is left alone.

## Game data in the repo

- `assets/PATCH_DATA/BUILD/TXR/BUILD/` is the Restored patch's archive
  files. The patch loader reads them at boot; `--enable_mods_patches=false`
  runs the game without them (`docs/game_data.md`, "Patch data").
- `assets/ADDON_DATA/` is new content: custom music
  (`docs/custom_music.md`), languages and fonts (`ADDON.xml`;
  `assets/ADDON_DATA/README.md`).
- Working with the generated code and overriding functions:
  `docs/codegen.md`, "Working with generated code".
