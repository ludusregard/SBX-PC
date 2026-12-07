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
    July 2026, or newer). The build copies the two DLLs next to `sbx.exe`.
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
build.bat             rem out\build\win-amd64-relwithdebinfo\sbx.exe, then the Linux build in WSL
run.bat               rem the game, against ..\assets
run.bat --log_level=debug   rem the same, with debug logging
py build_release.py   rem release\sbx-v<version>-*: Windows .zip, Linux .tar.gz, assets .zip
```

- `fix_symlink_stubs.py` replaces the SDK's symlink stubs with real files
  (`docs/codegen.md`, "Symlink stubs on Windows").
- `build.bat [preset]` (default `win-amd64-relwithdebinfo`) configures
  every time, builds Windows, then Linux (see "Linux" below). The Linux half
  runs only if the Windows build succeeded; `SBX_NO_LINUX=1` skips it. It
  stops if there's no generated code yet (run `codegen.bat` first).
- `run.bat` runs `out\build\<preset>\sbx.exe` (`SBX_PRESET` picks another
  build) with `REX_GAME_DATA_ROOT` set to `..\assets`. Options given to it
  win over `sbx.toml` for that run.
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
./build.sh            # out/build/linux-amd64-relwithdebinfo/sbx
./run.sh              # the game, against ../assets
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
- `run.sh` runs `out/build/<preset>/sbx` (`SBX_PRESET` picks another build).

## Logs

- Build logs, overwritten each run: `sbx_pc/out/codegen.log`,
  `out/build.log`, `out/build_linux.log`. On a failure the scripts show the
  last lines and every "error" line, and `codegen.bat`/`build.bat` wait for
  a key (`SBX_NOPAUSE=1` skips that).
- The game's logs go to `logs/` next to `sbx.exe`.
- The user runs the game: they play, quit, and say what they saw.

## Settings

`sbx.toml` next to `sbx.exe`, flat `name = value` lines loaded at every
start (before `REX_<NAME>` variables and the command line, which win over
it). No `[sections]`: the SDK reads `[Input]` + `mnk_mode` as
`Input_mnk_mode`.

- Our settings are `sbx::Setting`s (`src/base/settings.h`): defined with
  `SBX_SETTING_BOOL/INT/FLOAT/DOUBLE/STRING(name, default, "Tab", "Group",
  "description"[, sbx::kRestart])` at file scope, declared elsewhere with
  `SBX_SETTING_DECLARE(type, name)`, read with `SBX_GET(name)`. The tab and
  group place it in F4. `sbx::kRestart` marks one that applies at the next
  start; the rest apply at once.
- Our arguments are taken off the command line before ReXGlue sees it
  (Linux `--wrap=main`, Windows a `.CRT$XCY` initializer). ReXGlue still
  reads the same file for its own cvars (`fullscreen`, `log_level`,
  `audio_mute`, the input binds) and defers our keys without a warning.
- F4's Save button writes the settings changed in the menu into the file,
  keeping its other lines and comments (`src/base/settings_file.cpp`).
  Restart-only settings changed in F4 are saved for the next start.
- `run.bat` and `run.sh` make the file on their first run, with the
  launcher defaults: `fullscreen = true`, `mnk_mode = true`,
  `new_music_roll = 1` (`run.sh` also `skip_cutscenes = true`).

## Releases

`py build_release.py [preset]` (default `win-amd64-relwithdebinfo`) asks for
a version and packages the program only, no game files, in
`sbx_pc/release/`:

- `sbx-v<version>-win-amd64.zip`: `sbx.exe` with the DLLs beside it, a
  plain `run.bat`, a starting `sbx.toml` (`online_backend = "eos"`,
  `online_log = true`, `online_name = ""`), and `eos/config.ini` when the
  build has it (else a notice: online play falls back to LAN without the
  EOS runtime, and `online_backend = eos` won't work without the config).
- `sbx-v<version>-linux-amd64.tar.gz`, when the matching Linux build
  exists: `sbx`, its `.so` files and `run.sh` (a tar keeps the executable
  bits). The Linux debug info is stripped in WSL (about 178 MB down to
  53 MB); a failed strip leaves them unstripped.
- `sbx-v<version>-assets.zip`: `PATCH_DATA/` and `ADDON_DATA/`.

Then it refreshes the Windows test install in `release_test/sbx/`, keeping
its game files (`data`, `$systemupdate`, `default.xex`).

## Game data in the repo

- `assets/PATCH_DATA/BUILD/TXR/BUILD/` is the Restored patch's archive
  files. The patch loader reads them at boot; `--enable_mods_patches=false`
  runs the game without them (`docs/game_data.md`, "Patch data").
- `assets/ADDON_DATA/` is new content: custom music
  (`docs/custom_music.md`), languages and fonts (`ADDON.xml`;
  `assets/ADDON_DATA/README.md`).
- Working with the generated code and overriding functions:
  `docs/codegen.md`, "Working with generated code".
