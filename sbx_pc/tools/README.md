# Tools

SBX's tools (which came from ITC-Recomp and how they changed:
`docs/porting-from-itc.md`, "Tool changes from ITC's"). Run with
`python <tool>` from `sbx_pc/`. Tools for the game's data files are in
the sbxr_tools repo (https://github.com/ludusregard/sbxr_tools).

| Tool | Use now? | What |
|---|---|---|
| `xex_image.py` | yes (new) | Loads an XEX (unencrypted; uncompressed or basic) or a flat dump as its memory image, with sections. Used by the others. |
| `xex_info.py` | yes (new) | Prints base, entry, title ID and sections. |
| `scan_ptrs.py` | yes | Function entry hints (see `docs/codegen.md`). Section ranges come from the image, `--toml` writes `sbx_functions.toml`, and candidates inside `.pdata` functions are dropped (`--keep-inside-pdata` for ITC's behavior). |
| `fix_symlink_stubs.py` | yes (new, Windows) | Replaces git symlink stubs (text files holding a path) in the repo and submodules with real files; the SDK's libmspack sources are all symlinks. Run it after a fresh clone or submodule update. |
| `match_funcs.py` | yes (new) | Matches functions between two generated trees (ITC -> SBX) by masked instructions, call graph, order and locality; writes a TSV. See `docs/porting-from-itc.md`. |
| `match_pins.tsv` | yes (new) | Hand-checked matches `match_funcs.py` applies first. |
| `derex/reach.py` | yes (new) | What still runs recompiled: a static call-target check over the tree (`--image`, `--off`, `--set`, `--replaced`). Reads `reach: unused with ...` and `reach: slots ...` markers in comments for what the code doesn't show (its docstring; checked, listed in reach.md). |
| `derex/call_table.py` | yes (new, build) | Writes SBX's call table (guest address -> native function) for `--check_call_table`; the build runs it. `--no-originals` (after the cut): only the entries, no generated code read. |
| `derex/table_inventory.py` | yes (new) | Every `.rdata`/`.data` address native code reads, with its C++ type, element size, count where the code shows it, extent and files, into `derex/table_inventory.tsv`, and a summary; checks `data/TABLES.xml` (the table schema, `docs/game_data.md`, "Tables in the executable") against it. Run from sbx_pc/ (`--image`, default `../assets/default.xex.decrypt`). |
| `derex/import_list.py` | yes (new) | Writes `src/debug/import_list.inc` (every import the generated code declares) for the measure build's import hooks. |
| `derex/cut.py` | at the cut (new) | Turns a copy of the tree into the tree without ReXGlue (the cut, C0's design section 7): flags and fallbacks folded away, `reach:` markers applied, leftover originals made logged stops, SBX's guest context and call table in generated/'s place, CMake without the SDK. Never run on the working tree. See "The cut" below. |
| `native_gen/gen_static_init.py` | yes (new) | Writes the regular rows of `src/game/static_init.cpp` (the static initializers that only register a destructor or store a scaled square) and their override lines from the image; `--update` rewrites the file in place. |
| `port_addrs.py` | yes (new) | Ports function, code and data addresses (e.g. everything in ITC's `docs/functions.md`) using the matches. |
| `port_native.py` | yes (new) | Rewrites another build's native C++ (ITC's `src/`) to SBX's addresses, for reading: rewrites every guest address through the matches and the data map, grades each (A exact to D unmatched), and summarizes per folder. See `docs/porting-from-itc.md`, "ITC's native layer". |
| `native_gen/` | yes (new) | Tools for writing the game's code as our own C++: an index of the generated code, an instruction viewer, a symbolic runner, table and copy generators, and checks (call arguments, constants, float compares). See `native_gen/README.md`. |
| `check_function_statuses.py` | yes | Checks the Status column of `docs/functions.md` against the overrides in `src/`; reports only. Run after changing either. |
| `prune.py` | yes | Drops hints implicated in "Unresolved branch" sites. |
| `pfm_to_png.py`, `rainbow_draws.py` | later | Written for ITC-Recomp's renderer dumps; not yet checked against SBX's frame dumps (which write `.pfm` images). |
| `frame_dump/describe.py` | yes (new) | Lists a frame dump's draws (F4, Performance tab, "Dump this frame") with the game's names for their shaders, constants and textures. See "Frame dumps" in `docs/renderer.md`. |
| `read_capture.py` | later | Reads `--capture_dir` state captures (ITC's `src/debug/state_capture.cpp`). |
| `profile_render_thread.sh` | later, Linux | `perf` profile of the render thread. |
| `fetch_vc_redist.py`, `xwin_case_links.py` | Linux cross-builds | For building Windows zips on Linux with xwin; not needed on Windows. |
| `audio_ab.py` | yes (new, needs numpy) | Compares two `--audio_record` recordings (the same scene with `--native_audio_runtime` off and on): levels, a null, third-octave bands; `mono` measures XACT's routing of a mono cue for `--audio_cue_mono_levels`. See `docs/audio.md`, "Comparing (A/B)". |

## The cut (`derex/cut.py`)

The cut is the one change that takes ReXGlue out (C0's design, section 7):
after it there is no generated code in the build, no SDK, and no
`--native_*` or `sbx_*` swap setting. `cut.py` makes it from a copy of the
tree, so it can be rehearsed as often as wanted; the result is reviewed as
a diff and built like any branch.

    cp -r <repo> <scratch>       # a copy: cut.py rewrites it in place
    python <scratch>/sbx_pc/tools/derex/cut.py --tree <scratch> --report <dir>

It refuses the tree it is itself in. Steps (each edit is in `cut.log`):

1. Build options: `#if`s on `SBX_OWN_MAIN` and `SBX_KERNEL_IMPORTS`
   resolved as defined, `SBX_MEASURE` as not; ReXGlue-only files removed
   (`REMOVED_FILES`: the SDK's app entry, ReXApp, the measure build, the
   SDK log bridge, the runtime stand-ins, and the files that were only
   SBX's half of a link to the SDK: `handle_link.*`, `native_audio.*`,
   `app_window.*`, `memory_sdk_space.h`) with their `#include`s.
2. Settings: each `--native_*` flag (F4 group Overrides) and `sbx_*` swap
   setting fixed on (`sbx_image_map` = on), the diagnostics that need
   ReXGlue fixed off (`DIAGNOSTICS`). Every `if` testing them is folded:
   a fallback (`if (!On()) { __imp__...; return; }`) goes, `if (On()) A
   else B` keeps A, `!On() || x` becomes `x`, inside the fallback macros
   too (they become the flag-free prologue). A file's `On()`/`NativeX()`
   helpers count as their flags, and so do the switches in
   `EXTRA_HELPERS` that read a setting once into state of their own.
   Code a now unconditional `return` leaves unreachable goes. The
   settings' definitions and declarations go; their names go to
   `src/base/retired_settings.inc`, which `base/settings.cpp` reads:
   accepted on the command line, in `sbx.toml` and the environment, and
   ignored with a warning, for one release (decision D4).
3. `reach: unused with ...` markers: what they mark is removed (a
   function, a declaration, a line, a namespace, a file with its CMake
   line); a marked call to an original becomes a stop. Markers on a
   constant or a namespace are applied last in their file, once their
   users have gone. `reach: target unused with ...` marks an address the
   code still hands on (a callback, a table) whose target doesn't run: the
   marker goes, the address stays.
4. Each `__imp__sub_X` left (an edge case nothing ported, D4) and each
   call to an import SBX doesn't answer becomes
   `guest::NoNativeFunction(ctx, "sub_X")`: logs the function, its caller
   and r3-r5, and stops.
5. The SDK halves of SBX's own files: the files in `REPLACED_FILES` take
   `cut_files/`'s copy, each only while the file is still the one the copy
   was written from (its source hash; a changed file is listed, not
   overwritten); the anchored edits in `cut_patches.py` (an anchor that no
   longer matches is reported, not guessed); each SDK import holder still
   called becomes `guest::kernel::Unanswered` (logs and stops);
   `SBX_KERNEL_IMPORT` loses its group argument; the settings that kept the
   SDK's F4 tab move to SBX's (`SETTING_PLACES`). Then `#include <rex/...>`
   dropped where nothing of the SDK is named any more; namespace-scope
   functions the cut left uncalled (called before it, not after) removed.
6. `cut_files/`: `src/guest/context.h` (SBX's register context, float
   mode and memory macros), the call table's run-time half
   (`src/system/call_table.*`: the dispatch for every call by address,
   `guest::CallIndirect`, `guest::NoNativeFunction`),
   `cmake/thirdparty.cmake` and `cmake/sbx_target.cmake`;
   `src/guest/functions.h` generated (a declaration for every function
   SBX defines). `REX_` macros renamed `GUEST_` (`GUEST_FUNC`,
   `GUEST_FUNC_PROLOGUE`, `GUEST_LOAD_U32`, ...).
7. `CMakeLists.txt` and `cmake/launcher.cmake` (`cut_cmake.py`): the SDK,
   its patches, generated/ and the build options out; the shader
   translator out (D5); SDL3, ImGui, Vulkan-Headers, xxHash and simde from
   `sbx_pc/thirdparty/`.
8. Checks, into `manual.md`: any `rex/` or `generated/` include left, any
   `sub_X` named that SBX doesn't define, any `__imp__` left, any removed
   setting still named, anything of the SDK named outside the renderer.

`--stop-after STEP` writes the tree as it stands after that step and stops:
a patch of step 5 is written against the tree after step 4.

`manual.md` is the list of what is left to do by hand before the cut can
be built; the dry run's (`out/C12`) is the current one. `generated/` stays
in the repository as data for the tools (D10).
