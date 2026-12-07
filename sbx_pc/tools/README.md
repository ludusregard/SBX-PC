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
