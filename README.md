# Shutokō Battle X PC

A PC port of *Shutokō Battle X* (Xbox 360, 2006) for Windows and
Linux. It has [ReXGlue](https://github.com/rexglue/rexglue-sdk) roots,
but the game is being rewritten subsystem by subsystem for modding and extendability.
[ITC-Recomp](https://github.com/Spooky098529/ITC-Recomp), the recompilation
of the game's US release, *Import Tuner Challenge*, has been pulled at times to help
with progress.

This project was built with assistance of Claude with manual review and testing done by myself.
Much of the research into the game was being done by myself and the community prior to this project.

<img width="3840" height="2160" alt="image" src="https://github.com/user-attachments/assets/f149178a-bdee-4b87-b07a-75e82796e35c" />


## Features

- **Fix for the black screen after quest races** (always on).
- **Unlocked Frame Rate**: game logic is still 30 Hz but rendering is unlocked.
- **Unlocked Resolution**: Play in 4K! (aspect ratio is still forced 16:9)
- **Vulkan or D3D12**: Vulkan by default; D3D12 on Windows (F4, Graphics >
  Renderer, `renderer_api`; applies at the next start).
- **Online Play**: on a LAN, or over the internet through Epic Online
  Services (`online_backend` in `sbx.toml`; see [docs/online.md](docs/online.md)).
- **HD Menu Text** (more menu redraws in the works)
- **Texture Library**: the game's textures can be replaced by loose DDS
  files listed in a TOC, in `assets/PATCH_DATA/` or `assets/ADDON_DATA/`.
- **Languages**: pick the game's language with `--language` (the languages
  and their fonts are listed in `assets/ADDON_DATA/ADDON.xml`), and play
  each language's own cutscenes from `ADDON_DATA/LANGUAGE/<code>/MOVIE/`.
- **Additional Anti-Aliasing**: toggle options for CMAA2 and FXAA
- **Patch Loader**: game archive files are replaced by loose files in
  `assets/PATCH_DATA/` (on by default; `--enable_mods_patches=false` turns it off).
- **Custom Music Support**: add your own music to the game mix
- **Shutokō Battle X Restored** archive files, shipped in
  `assets/PATCH_DATA/BUILD/TXR/BUILD/`.
- **Cut Cars**: the ECLI, S30, L86 and T86 are offered from the start of a
  new game (`--unlock_cut_cars=false` turns it off), and come on their own
  stock wheels instead of AD00 rims: the ECLI its own, the L86, S30 and T86
  the LORRY's steel wheels (`--cut_car_steelies=false` gives them the
  BOSS00's wheels; `--cut_car_wheels=false` turns it all off).

## Requirements

- Windows 10 or 11, or Linux, on a 64-bit x86 CPU with SSE4.2.
- Your own copy of the game, extracted from a backup.

## Install

Build it from source (below), then run `py build_release.py` in `sbx_pc`
to package it in `sbx_pc\release\`: `sbx-v<version>-win-amd64.zip`,
`sbx-v<version>-linux-amd64.tar.gz` (when the Linux build exists) and
`sbx-v<version>-assets.zip`. The packages hold the program only, with no
game files. The game's files go in `assets/` (`default.xex` and `DATA/`);
`assets/PATCH_DATA/` (replacements) and `assets/ADDON_DATA/` (new content:
custom music, languages) are part of this repo.

## Settings

Press F4 in the game for the settings menu. Most changes apply at once (the
ones marked apply after a restart); **Save** writes them to `sbx.toml` next to
`sbx.exe`, loaded at every start. The file can also be edited by hand while
the game is closed: one setting per line, `name = value`. Options on the
command line win over it.

## Reporting problems

Play with `run.bat --log_level=debug`, then open an issue describing what you saw, and
attach the newest file from the `logs` folder. My messages are always open so don't
hesitate to shoot me a message on Discord or any socials if you have issues/feedback.

## Building from source

You need git, clang 19 or newer, CMake 3.25 or newer, Ninja and Python 3.
The D3D12 backend also needs the Windows SDK, DXC and the SPIRV-Cross
submodule; the Vulkan SDK is only needed to recompile shaders. Clone with
its submodules, then from `sbx_pc`:

```bat
python tools\fix_symlink_stubs.py
codegen.bat
build.bat
run.bat
```

On Linux, `./setup_linux.sh` once, then `./build.sh` and `./run.sh`.
`build.bat` also builds the Linux version in WSL. The full requirements,
the WSL build, logs and releases are in [docs/build_run.md](docs/build_run.md).

## Credits and links

- [Shutokō Battle X Restored](https://github.com/ludusregard/Shutoko-Battle-X-Restored):
  the English relocalization of the game.
- [GUT Archive Tools](https://github.com/igorciz777/GUTArchiveTools) by
  igorciz777: the extractor for Genki's GUT archives (`BUILD.DAT` and
  `.TOC`), used as a reference for the archive format.
- [Jake's TXR Resources and Research](https://github.com/JakeMR2/Jake-s-TXR-Resources-and-Research)
  by JakeMR2: Cheat Engine tables, ImHex patterns and notes on the earlier
  Tokyo Xtreme Racer and Kaido Battle games, which helped work out the car
  specs.
- [Shutokō Battle Discord](https://discord.gg/n4FvF3VkHQ): the series'
  community, for support and feedback.
- XboxKit (MIT): the `.hash` disc file lists the launcher checks installs
  against.
- The ZArchive format by Exzap (MIT-0): the `.zar` disc images the launcher reads.
- [zstd](https://github.com/facebook/zstd) (BSD), [libmspack](https://www.cabextract.org.uk/libmspack/)
  (LGPL 2.1, the LZX decoder) and [bc7enc_rdo](https://github.com/richgel999/bc7enc_rdo) (MIT or public
  domain, the vinyl sheet's BC7) in `sbx_pc/thirdparty/`.

## Documentation (This is written by LLMs primarily for LLMs)

- [docs/status.md](docs/status.md): what works now, fixes, and what's not
  done yet.
- [docs/build_run.md](docs/build_run.md): building, running, settings and
  releases.
- [docs/online.md](docs/online.md): playing online on a LAN or through EOS.
- [docs/custom_music.md](docs/custom_music.md): adding your own music.
- [docs/modding-plan.md](docs/modding-plan.md): mod support, and the
  language and font folders.
- [docs/game_data.md](docs/game_data.md): the game's data files, the patch
  data and the texture library.
- [docs/cut_car_wheels.md](docs/cut_car_wheels.md): stock wheel and tire
  baselines for the cut cars.
- [sbxr_tools](https://github.com/ludusregard/sbxr_tools): tools for
  editing the game's data files, and the Blender add-on for the game's car
  models.

The full index of the docs is in [CLAUDE.md](CLAUDE.md).
