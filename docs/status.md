# Status

The state of `main` (2026-12-05): one line per feature or fix, with its
setting and the doc that explains it. Update this when a fix, feature or
plan changes.

## Working

- Vinyl sheet in BC7 at `sheet_resolution` (1x/2x/4x) with `--native_vinyl_sheet` (off until checked in play).

- Windows and Linux builds: `build.bat`/`build.sh`, `run.bat`/`run.sh`
  ([build_run.md](build_run.md)). Codegen is clean: 15,962 functions, no
  unresolved branches or calls ([codegen.md](codegen.md)).
- Renderer: Vulkan (the default) and D3D12 (Windows), `renderer_api`;
  it, the window's size and fullscreen switch without a restart; spanning
  several displays with bezel width and turned side displays
  (`--span_displays`, `--bezel_width`, `--display_angle`; experimental,
  untested on Linux: X11 only, off on Wayland)
  ([renderer.md](renderer.md), "Switching without a restart", "Resolution
  and aspect ratio").
- The game's shaders as SBX's GLSL, `--native_shaders` (on)
  ([shaders.md](shaders.md)).
- Movies through SBX's FFmpeg player: the game's WMV, and MP4 for loose
  movies ([menus.md](menus.md), "The movie player").
- SBX's own audio output and XMA decoding, always on
  ([audio.md](audio.md), "XAudio and the output").
- HDR output (`--hdr`, scRGB; `--hdr_peak_nits` 0 the display's,
  `--hdr_paper_white`; HDR10 metadata): the 3D view in HDR in races, the
  garage and the parking area, the rest (the F3/F4 overlay too) at paper
  white ([renderer.md](renderer.md), "Post effects SBX adds").
- The game's small buffers at higher resolution: `--shadow_quality`
  (filtered shadows above 1x), `--reflection_quality`,
  `--projected_texture_quality`, `--mirror_quality` (auto, 1x-4x)
  ([renderer.md](renderer.md), "Resolution and aspect ratio").
- Depth of field samples, `--dof_quality` (1-8) ([shaders.md](shaders.md),
  "Post effects").
- Debug camera with the game paused: F6 or Graphics > Debugging
  ([renderer.md](renderer.md), "Debug camera").
- System dialogs in the overlay (the game's message boxes, the disc error,
  online play being off), answered with the pad, keyboard or mouse; the
  achievements' pop-ups (`--achievement_popups`) and F4's Achievements tab,
  unlocks kept where ReXGlue kept them ([native-code.md](native-code.md),
  "The system's answers (own-main audit)").
- Anti-aliasing: one of MSAA (`--msaa`: original, 2x, 4x, 8x, 16x), CMAA2
  (`--cmaa2_threshold`), FXAA, DLAA, FSR Native AA or XeSS Native AA
  (`--anti_aliasing`); or a render scale of 25-200% through DLSS, FSR or
  XeSS (`--render_scale`, `--upscaler`) on the race and garage views;
  `--aa_debug` (red, drawn after the post-processing) for all of them;
  all without a restart ([renderer.md](renderer.md),
  "Post effects SBX adds").
- Frame blending motion blur away from the screen's center,
  `--blur_frame_blend` (off; with `--subtick` and a high `--max_fps`)
  ([renderer.md](renderer.md), "Post effects SBX adds").
- One-bounce diffuse light (SSGI), `--ssgi` (off; with `--ao`)
  ([renderer.md](renderer.md), "XeGTAO and the G-buffer").
- Ambient occlusion (CORTAO or XeGTAO), `--ao` (off)
  ([renderer.md](renderer.md), "XeGTAO and the G-buffer").
- Pipeline warm-up against the first-draw stutter,
  `--native_renderer_warm_pipelines` ([renderer.md](renderer.md),
  "Pipeline warm-up").
- Frame dumps: F4, Performance tab, "Dump this frame"
  ([renderer.md](renderer.md), "Frame dumps").
- F4 settings overlay; its Save button writes `sbx.toml`
  ([renderer.md](renderer.md), "F4 overlay"; [build_run.md](build_run.md),
  "Settings").
- Native game code: the game's subsystems as SBX's C++ in `src/game/`,
  each behind a `--native_<name>` flag (all on)
  ([native-code.md](native-code.md), rules in
  [native-code-rules.md](native-code-rules.md)).
- Subtick: frames between the game's 30 Hz ticks, `--subtick` (on),
  `--max_fps`, `--subtick_input` ([functions.md](functions.md), "Subtick").
- Hitch log: a line for each long frame with what it did, `--log_hitches`
  (off), `--hitch_factor`, `--hitch_ms` ([renderer.md](renderer.md), "Hitch
  log").
- Online play on a LAN or over the internet through EOS, `online_backend`
  (`off`, `lan`, `eos`; restart) ([online.md](online.md)).
- The game's own sockets with online off as the Xbox's (system link),
  `online_socket_fixes` (off; untested in a race) ([online.md](online.md),
  "Sockets with online off").
- Languages: `--language` picks one of the languages `ADDON.xml` names,
  with its fonts ([modding-plan.md](modding-plan.md), "Languages").
- Autosave at the garage top, `--autosave` (off), `--log_autosave`
  ([menus.md](menus.md), "The autosave").
- The cut cars (ECLI, S30, L86, T86) offered from a new game's start,
  `--unlock_cut_cars` (on); their prices are still 999999
  ([functions.md](functions.md), `SaveData::NewGame`;
  [game_data.md](game_data.md), car specs +104).
- The cut cars' own stock wheels and inch-ups, `--cut_car_wheels` and
  `--cut_car_steelies` (both on) ([cut_car_wheels.md](cut_car_wheels.md)).
- Patch loader: archive entries from loose files in `assets/PATCH_DATA/`,
  `--enable_mods_patches` (on) ([game_data.md](game_data.md), "Patch
  data").
- Custom music from `assets/ADDON_DATA/CUSTOM_MUSIC/`, `--custom_music`
  (on) and its settings ([custom_music.md](custom_music.md)).
- The game keeps its 30 Hz tick; findings for a 60 Hz upgrade are in
  [functions.md](functions.md), "60 Hz tick notes".
- The data tools (the .DAT Explorer, the car specs workbook, the cut car
  wheel baselines, the Blender add-on) are in the sbxr_tools repo.

## Fixes

- The black screen after quest races: the post-race check waits 1 cycle
  instead of 60 (`kPostRaceCheckCycles`, a hidden setting)
  ([functions.md](functions.md), `PostRace::Check`).
- The race-end music cut off with `--subtick`: the screen fades step once a
  tick ([functions.md](functions.md), "Subtick", "Screen fades and the race
  exit").
- A menu bitmap showing an old frame ([renderer.md](renderer.md),
  "Resolve destinations").
- Loads that never finish (a black screen entering a race, a car that never
  shows on the stand): a load could end before its caller marked it as
  loading ([game_data.md](game_data.md), "How the game loads an entry").
- The rival list's stand shows the rival cars' vinyls and stickers
  (`--rival_list_decals`, on): their decals are reloaded once the model has
  loaded; the original never draws them ([menus.md](menus.md), "The rival
  list's stand").
- A NaN render queue key no longer hangs the frame (it sorts last; logged
  once), and a semaphore released past its limit is logged once
  ([functions.md](functions.md), `RenderQueue::Render`;
  [native-code.md](native-code.md), `sbx_kernel_sync`).
- Uneven motion with vsync fast at the display's rate: frames start on the
  display's refreshes, `--vblank_pacing` (on; Windows)
  ([renderer.md](renderer.md), "Frame pacing").
- Hitches entering the menus and races from the texture library: its
  redraws are read from disk on a worker as the game loads their textures,
  `--prefetch_redraws` (on) ([game_data.md](game_data.md), "Texture
  library").

## Not done yet

- Native game code: the logic each subsystem left recompiled (the
  physics' step and solver, collision, the race's ticks, cameras, UI movie
  and font drawing), the held folders (heap, command list, sprites, the
  kernel calls), the next refactor step (real signatures, direct
  native-to-native calls instead of `Guest::Call`), and the xex's data
  (tables, strings, vtables) as C++ data, toward running without the xex
  ([native-code.md](native-code.md)).
- XACT as native code ([audio.md](audio.md), "Replacing it") and the
  SDK's kernel calls ([native-code.md](native-code.md), "The SDK under the
  game").
- Native drawing: a scene description from native code instead of
  replaying the game's Xbox graphics command lists.
- Online: leaderboards, invites, voice and the rest of
  [online.md](online.md), "Not done yet".
- Not yet tested: camera cuts on the game's own switches
  (`--subtick_camera_cuts`, with `--native_race_camera`) and the effects
  restarting on a cut (`--reset_effects_on_camera_cut`); the garage's
  presets and race camera mode 3 aren't reported yet
  ([functions.md](functions.md), "Subtick"; [renderer.md](renderer.md),
  "XeGTAO and the G-buffer").
- Not yet tested: the intro movie's freeze (`--intro_movie` plays),
  `--skip_cutscenes` skipping the intro (it skips the game's movies), and
  `--skip_splash` ([menus.md](menus.md), "Boot, title and the intro
  movie").
- Fast-forwarding the title's intro, and an A or Start "hurry" of the
  logos: dropped as janky, to come back once more of the front end is
  known.
- Not yet tested: cutscene languages, `--movie_language`
  ([game_data.md](game_data.md), "Loose files").
- Not yet tested: menu texture filtering, automatic whenever the frame
  isn't 1280x720 ([shaders.md](shaders.md), "Menu texture filtering").
- Not yet tested in game: the texture library
  ([game_data.md](game_data.md), "Texture library").
- Not yet tested in game: wheel spin, steering and suspension between
  ticks (`--subtick_wheels`, [functions.md](functions.md), "Subtick").
- `--camera_fov` limited to racing: it changes the replay and cinematic
  cameras too ([functions.md](functions.md), "Subtick").
- A CI build.
