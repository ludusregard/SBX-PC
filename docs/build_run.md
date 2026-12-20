# Build and run

## Requirements

- Windows 10 or 11, or Linux, on a 64-bit x86 CPU with SSE4.2.
- git, clang 19 or newer (`clang`/`clang++` on `PATH`; on Linux, 20 or
  newer, below), CMake 3.25 or newer, Ninja, Python 3 (the build runs
  `tools/derex/call_table.py`). Known to work: clang 22.1.7 targeting MSVC
  19.51, CMake 4.3.3, Ninja.
- Clone with its submodules. The engine builds with these from
  `sbx_pc/thirdparty/` (`cmake/thirdparty.cmake` stops at configure if one
  is missing): SDL (static), Dear ImGui, Vulkan-Headers, xxHash and simde;
  plus FFmpeg, SPIRV-Cross (D3D12), bc7enc, and for the launcher zstd and
  libmspack. The four added when ReXGlue was taken out, at the versions
  the SDK used:

  ```powershell
  git submodule add https://github.com/libsdl-org/SDL sbx_pc/thirdparty/SDL
  git -C sbx_pc/thirdparty/SDL checkout 8bf3b7215ad9fc3deb583c6a3a37c6c67f2e24e4
  git submodule add https://github.com/ocornut/imgui.git sbx_pc/thirdparty/imgui
  git -C sbx_pc/thirdparty/imgui checkout 6d910d5487d11ca567b61c7824b0c78c569d62f0
  git submodule add https://github.com/KhronosGroup/Vulkan-Headers.git sbx_pc/thirdparty/Vulkan-Headers
  git -C sbx_pc/thirdparty/Vulkan-Headers checkout e3b1eec08173d6b825cd3ac88c885a63b621504a
  git submodule add https://github.com/simd-everywhere/simde.git sbx_pc/thirdparty/simde
  git -C sbx_pc/thirdparty/simde checkout 71fd833d9666141edcd1d3c109a80e228303d8d7
  ```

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
  are named `sbx_*`.
- The game files: the engine runs from an install the launcher makes from
  the player's disc (`docs/launcher.md`); it reads the image map there,
  never `default.xex`. The Python tools need the decrypted executable,
  `assets/default.xex.decrypt`.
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
- The Vulkan SDK isn't needed to build: the headers are
  `sbx_pc/thirdparty/Vulkan-Headers`, and Vulkan is loaded at run time.
  Recompiling the shaders (`sbx_pc/src/renderer/shaders/compile*.py`,
  `compile.sh`) needs its `glslangValidator` and `spirv-opt`.
- DLSS, FSR and XeSS need their SDKs in `thirdparty/dlss`, `fsr` and
  `xess` (FSR and XeSS on Windows only; `docs/renderer.md`); without one
  SBX builds without it.
- Online play over the internet needs the EOS SDK at build time:
  `docs/online.md`, "Building with EOS". Without it, SBX builds without the
  EOS backend.

## Windows

From `sbx_pc/`:

```bat
build.bat             rem out\build\win-amd64-relwithdebinfo\, the test install, then the Linux build in WSL
run.bat               rem the launcher in the test install (set up from a disc image, then play)
run.bat --log_level=debug   rem the same; options go to the launcher
cleanup.bat           rem the repo's leftovers (Python caches, patch rejects, the runs' logs and settings); asks first
py build_release.py   rem release\sbx-v<version>-*: Windows .zip, Linux .tar.gz, assets .zip
```

- `build.bat [preset]` (default `win-amd64-relwithdebinfo`) configures
  every time, builds Windows, then Linux (see "Linux" below). The Linux half
  runs only if the Windows build succeeded; `SBX_NO_LINUX=1` skips it.
- The build generates SBX's call table (`tools/derex/call_table.py`, into
  the build folder) from `src/` whenever a source changes; it's rewritten
  only when the table changes (`docs/native-code.md`, "The call table").
- After the build, `build.bat` lays out the test install
  `out\install\<preset>\` as the launcher expects it (`docs/launcher.md`,
  "Layout"): `sbx.exe` at its root; `SBX\` with `sbx_pc.exe`, every DLL,
  `eos\`, `TABLES.xml`, `itc_corrections\` and `game.xml`; `SBX\PATCH_DATA`, `SBX\ADDON_DATA`
  and `SBX\ASSETS\REMAP` are junctions to the repo's `assets` folders, so
  edits show without copying. Every build deletes the last runs' `sbx.toml`,
  `logs\` and `frame_dumps\` there and in the build folder (the shader
  caches stay). The disc install (`SBX\ASSETS`, `install.xml`) is kept;
  `SBX_FRESH_INSTALL=1` deletes it too, to test setting up again.
- `run.bat` opens the launcher there (`SBX_PRESET` picks another build;
  options go to the launcher, e.g. `--verify`). The engine runs only from an
  install: it reads the installed image map (`ASSETS/IMAGE/SBX.image`). An
  install made by an older launcher (no thread-slot field in the image map)
  is refused: install the game again.
- The renderer is the one the `renderer_api` setting picks: Vulkan by
  default, or D3D12 (next start; `docs/renderer.md`).
- The version is `kVersion` in `src/base/version.h`.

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
  checkout through `/mnt/<drive>`, which is slower than the Windows build.
- Each build has its own `out/build/<preset>/` folder.
- The compiler is the newest `clang-<version>` (20 or later) found, else a
  plain `clang` if it's 20 or later.
- `build.sh` lays out `out/install/<preset>/` as `build.bat` does, with
  symbolic links in place of the junctions and the `.so` files beside
  `sbx_pc`. `build.bat` hands `SBX_FRESH_INSTALL` on to it. On a drive that
  ignores case (a Windows drive seen from WSL) the launcher `sbx` and the
  folder `SBX` can't both exist, so there the test install goes in
  `~/sbx_pc_install/<preset>/` instead (`run.sh` finds it).
- `run.sh` opens the launcher there (`SBX_PRESET` picks another build).

## Logs

- Build logs, overwritten each run: `sbx_pc/out/build.log`,
  `out/build_linux.log`. On a failure the scripts show the last lines and
  every "error" line, and `build.bat` waits for a key (`SBX_NOPAUSE=1`
  skips that).
- The game's logs go to `logs/` next to `sbx_pc.exe` (in the test install,
  `SBX\logs\`). A writer thread writes them in batches (error lines at
  once, so a crash's lines are in the file); `--log_async=false` writes and
  flushes each line on the thread logging it.
- The user runs the game: they play, quit, and say what they saw.

## Settings

`sbx.toml` next to `sbx_pc.exe`, flat `name = value` lines loaded at every
start. Priority, rising: the default, `sbx.toml`, `SBX_<NAME>` environment
variables, the command line (`--name=value`, `--name value`, `--no-name`
for a boolean), the F4 menu. No `[sections]`.

- Settings are `sbx::Setting`s (`src/base/settings.h`): defined with
  `SBX_SETTING_BOOL/INT/FLOAT/DOUBLE/STRING(name, default, "Tab", "Group",
  "description"[, sbx::kRestart])` at file scope, declared elsewhere with
  `SBX_SETTING_DECLARE(type, name)`, read with `SBX_GET(name)`. The tab and
  group place it in F4. `sbx::kRestart` marks one that applies at the next
  start; the rest apply at once. `SBX_SETTING_REQUIRES(name, "file", "why")`
  after the definition names a file under the game data it needs: without it
  the setting is grayed out in F4 (and in the launcher, from the engine info's
  `Requires`), the tooltip says why, and the code reading it treats it as off
  (`SettingBase::available()`).
- The old `REX_<NAME>` environment variables are still read, with a
  warning, for this release.
- Retired settings: the `native_*` flags, the `sbx_*` swap settings and the
  measure and check settings of the ReXGlue build are gone; SBX always runs
  as with them on (`sbx_image_map` as `"on"`). Their names are listed in
  `src/base/retired_settings.inc`: in `sbx.toml`, the environment or on the
  command line they're accepted and ignored with a warning, for one release.
  Remove them from settings files.
- Arguments that aren't settings are logged as not ours and ignored.
- The engine's sources compile with a precompiled header of standard
  headers (`src/precompiled.h`, `-DSBX_PCH=OFF` without it). It holds
  standard headers only, so each source still includes what it uses.
- F4's Save button writes the settings changed in the menu into the file,
  keeping its other lines and comments (`src/base/settings_file.cpp`).
  Restart-only settings changed in F4 are saved for the next start.
- With the launcher's `--profile=<folder>` the profile's `sbx.toml` is read
  over this one for the player's settings (controls, gameplay, camera,
  music, online name and region; not the language; `src/base/settings_scope.h`),
  F4 saves those there, and the saves and unlocks go in the profile's
  `saves/` and `achievements/` (`src/base/paths.h`; `docs/launcher.md`,
  "Profiles"). Without it (`run.bat`, `run.sh`) everything is as above.
- `run.bat`/`run.sh` make the test install's `SBX\sbx.toml` when it's
  missing, which is after every build.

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
  language's `UNITS/IMPERIAL` TOC (always read; swapped as soon as `units` changes). `units` is the one
  setting (`speedometer_mph` retired).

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

- `sbx-v<version>-win-amd64.zip`: the launcher `sbx.exe` at the root
  (SDL is linked in statically); `SBX/` with `sbx_pc.exe`, the DLLs, `game.xml`, a starting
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

## CI

`.github/workflows/ci.yml` runs on every push and pull request (and by
hand, `workflow_dispatch`). It needs no game data and no secrets, and
fetches only from GitHub and the package managers.

- Checks (Ubuntu): `bash -n` on every `.sh`, every `.py` compiled, the
  presets parse, `tools/derex/call_table.py` on `src/`,
  `check_constants.py` and `check_call_args.py` (on `generated/`), and
  `check_function_statuses.py` as a report (it doesn't fail the run).
- Linux: `linux-amd64-relwithdebinfo` with clang 20 from Ubuntu 24.04 and
  SDL's X11, Wayland and audio headers; Windows:
  `win-amd64-relwithdebinfo` with clang (19 or newer) against the MSVC
  libraries, and DXC's latest release from GitHub for the D3D12 back end
  (Vulkan only if the download fails). Both cache with ccache and run
  `ctest` (the launcher tests, `tests/launcher/`).
- The SDKs that aren't in Git (EOS, DLSS, FSR, XeSS) are left out, as on
  any build without them.
- Artifacts, kept 7 days: `sbx-win-amd64` and `sbx-linux-amd64` (a
  `.tar.gz`, to keep the executable bits) in the release's layout, program
  only: the launcher at the root, `SBX/` with the engine, its DLLs or `.so`
  files, `TABLES.xml`, `itc_corrections/` and `game.xml`. The debug info is apart:
  `sbx-win-amd64-pdb`, `sbx-linux-amd64-debug`.
- Not run: `tests/online/socket_fixes_test.cpp` (its "before" half sends a
  datagram to a public address).

## Game data in the repo

- `assets/PATCH_DATA/BUILD/` is the Restored patch's archive
  files. The patch loader reads them at boot; `--patches=false`
  runs the game without them (and without the languages) (`docs/game_data.md`, "Patch data").
- `assets/ADDON_DATA/` is new content: custom music
  (`docs/custom_music.md`), languages and fonts (`ADDON.xml`;
  `assets/ADDON_DATA/README.md`).
- `sbx_pc/generated/` is the code ReXGlue's codegen made, kept as data for
  the tools (`tools/derex/`, `tools/native_gen/`); it isn't built.
