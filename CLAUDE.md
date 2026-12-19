# Working on this repo

SBX PC: a native PC port of Shutoko Battle X (Xbox 360) for Windows and
Linux, in `sbx_pc/`. It started as a static recompilation on ReXGlue
(`rexglue-sdk/`, submodule pinned to v0.10.0; SDK changes go in
`patches/rexglue-sdk/`), and the game is being rewritten as native C++
subsystem by subsystem.

## Docs

Read the relevant doc before making changes; update it as you learn. This
is the full index.

- `docs/status.md`: what works, fixes and features (with their settings),
  what's not done. Check when a task depends on it; update when one changes.
- `docs/build_run.md`: requirements, building and running on Windows and
  Linux, logs, the settings file, releases, the game data in the repo.
- `docs/codegen.md`: how the code is generated, the scan's rules, working
  with generated code, and the Windows build's symlink stubs. Check for
  codegen or build problems; update when either changes.
- `docs/functions.md`: known functions, addresses, data, overrides, and the
  timing systems (fixed time step, subtick, 60 Hz tick notes). Check
  before naming, hooking or overriding a function; add every function or
  address worked out, and a row for every override (run
  `sbx_pc/tools/check_function_statuses.py` after adding or removing
  one).
- `docs/native-code-rules.md`: rules for writing new code for the project,
  check before writing any game related code whether hook or native.
- `docs/native-code.md`: the game's subsystems rewritten as our C++, one
  `--native_<name>` flag each, and the SDK under the game. Check before
  writing native code; add each subsystem's row and test notes.
- `docs/renderer.md`: the renderer: Vulkan and D3D12 backends on SBX's GPU
  layer, hooks into the game, pipeline warm-up, frame dumps, XeGTAO, the
  post effects SBX adds, the F4 overlay, and SBX's Xbox D3D library
  revision. Check before work on the renderer or a backend.
- `docs/shaders.md`: the game's shaders as GLSL (the ports and the
  hand-written shaders the renderer uses, `--native_shaders`, on by
  default). Check before changing a shader or how they're loaded.
- `docs/part_shaders.md`: the shaders the part files carry (the cars' and
  course objects' materials), for the mod tools.
- `docs/game_data.md`: archives, how they load, patch data, data formats
  (fonts, menu screens), the texture library, saves. Check before work on file loading, assets or
  mods; add every format detail worked out.
- `docs/courses.md`: inside the course files (route, AI corners, collision
  mesh, set files, time of day), what's code rather than data, and what
  mods can change. Check before work on courses or the AI.
- `docs/menus.md`: the front end's screens, cursors and menu messages: the
  System and pause menus, the garage menus, the autosave, and the boot up
  to the title screen (splash, intro movie, the movie player).
- `docs/audio.md`: XACT and XAudio, the sound banks, and the code that
  loads them. Check before work on sound; add what's worked out.
- `docs/custom_music.md`: custom music (tracks from
  `ADDON_DATA/CUSTOM_MUSIC/` in the place of the game's), how to use it and
  how it works. Check before changing it or the XMA layer.
- `docs/online.md`: LAN and EOS online play, building with EOS, how SBX
  answers the game's Live and socket calls. Check before work on online
  play.
- `docs/modding-plan.md`: the plan for mod support (the addon loader,
  adding cars) and the built Languages layout (`ADDON.xml`, language and
  font folders). Check before work on mod loading or new content.
- `docs/cut_car_wheels.md`: suggested stock tire sizes and wheel
  positions for the cut cars. Check before changing their wheels or specs.
- `docs/porting-from-itc.md`: how SBX relates to ITC-Recomp (Import Tuner
  Challenge, the US release), matching its functions to SBX, what came
  from it, the last reviewed ITC-Recomp commit and the check procedure.
  Check before porting anything from it.
- `docs/itc_to_sbx_functions.tsv`: ITC-Recomp to SBX function matches
  (data for `port_addrs.py`, not a doc).
- `assets/ADDON_DATA/README.md`: what goes in `ADDON_DATA/`.
- `docs/launcher.md`: the launcher: installing from a disc, profiles, the
  settings tabs, its command line and tests. Check before changing it.
- `sbx_pc/tools/README.md`: the tools in `sbx_pc/tools/`.
- The data tools (car specs workbook, cut car wheels, the font upscaler,
  the Blender add-on and its format code, `blender_plugin/sbx_formats/`)
  are in their own repo, sbxr_tools
  (https://github.com/ludusregard/sbxr_tools). Paths written
  `sbxr_tools/...` in these docs are in that repo. Check its README before
  writing a new data tool, and its `blender_plugin/README.md` and `PLAN.md`
  before work on the add-on or part writing.

## Session start

ITC-Recomp checks are sidelined; don't check it at session start. The
procedure, for when the user asks: `docs/porting-from-itc.md`, "Checking
ITC for changes".

# Development rules

- **Native game code:** Before writing or modifying anything in `src/game/`, read `docs/native-code.md` and `docs/native-code-rules.md` following their requirements.
- **ITC-Recomp:** Never edit or commit anything in the ITC-Recomp checkout. Never port functionality without the user's explicit approval.
- **Repository operations:** Git operations are performed manually by the user. Do not fetch, pull, checkout, reset, stash, commit, push, create branches, or modify Git history. Read-only inspection is permitted when necessary.
- **File operations:** Never delete files or directories. Ask the user to handle deletions manually. Do not use commands or scripts that implicitly remove or overwrite existing files.
- **Uncommitted work:** Never revert, discard, or overwrite existing user changes.
- **External files:** Only search inside this repository. Ask the user for the location of anything outside it.
- **Machine-specific paths:** Never put drive letters, user folders, or machine-specific ITC-Recomp locations in code, documentation, or configuration. Use repository-relative paths.
- **Logging:** Find problems using logs, not guesses. Add appropriate logging, have the user run the game, inspect the resulting logs, and fix what they show.
- **Agents and automation:** Ask before starting background agents or scheduled tasks.
- **Git branches and releases:** Ask before creating branches, pushing to `main`, or pushing tags. All Git operations remain user-controlled.

# Project conventions

- SBX's own conventions for code, layout and naming are in `docs/native-code-rules.md`.
- Documentation and comments describe SBX on its own terms. Reference ITC-Recomp only when the origin of something matters.
- Use American English (color, gray).
- SBX is a Japanese game: text in its data that isn't ASCII is most likely Shift-JIS (code page 932); the string tables are UTF-16 BE. Try Shift-JIS before treating bytes as unknown (`docs/game_data.md`, "Text encodings").
- Keep code, comments, documentation, and commit messages plain, concise, and readable.
- Never use `-march=native`.