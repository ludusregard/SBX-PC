# Status

The state of the tree (2026-12-11, after ReXGlue was taken out): one line
per feature or fix, with its setting and the doc that explains it. Update
this when a fix, feature or plan changes.

## Working

- The whole game as SBX's own C++: no recompiled code, no ReXGlue; SBX's
  own `main()`, kernel, memory, image map and call table
  ([native-code.md](native-code.md), rules in
  [native-code-rules.md](native-code-rules.md)). The old `native_*` and
  `sbx_*` settings are retired (accepted with a warning for one release).
- Windows and Linux builds: `build.bat`/`build.sh`, `run.bat`/`run.sh`
  ([build_run.md](build_run.md)).
- Vinyl sheet in BC7 on the host at `sheet_resolution` (1x/2x/4x) (not yet
  checked in play).
- Renderer: Vulkan (the default) and D3D12 (Windows), `renderer_api`;
  it, the window's size and fullscreen switch without a restart; spanning
  several displays with bezel width and turned side displays
  (`--span_displays`, `--bezel_width`, `--display_angle`; experimental,
  untested on Linux: X11 only, off on Wayland)
  ([renderer.md](renderer.md), "Switching without a restart", "Resolution
  and aspect ratio").
- The game's shaders as SBX's GLSL ports; a shader with no port logs once
  and its draws are skipped ([shaders.md](shaders.md)).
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
  unlocks kept in the same file as before ([native-code.md](native-code.md),
  "Who answers what").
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
- Subtick: frames between the game's 30 Hz ticks, `--subtick` (on),
  `--max_fps`, `--subtick_input` ([functions.md](functions.md), "Subtick").
- Storage devices as a back-end, `storage_backend` (`hdd`: one hard drive,
  picked with no UI, the saves in the save folder; restart)
  ([storage.md](storage.md)).
- Online play on a LAN or over the internet through EOS, `online_backend`
  (`off`, `lan`, `eos`; restart) ([online.md](online.md)).
- Leaderboards and time records through EOS Stats and Leaderboards,
  `online_stats` (on, per profile; needs the stats and leaderboards made on
  Epic's side; not yet tried against EOS) ([online.md](online.md),
  "Leaderboards and time records").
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
  `--patches` (on) ([game_data.md](game_data.md), "Patch
  data").
- Mod packages: `ADDON_DATA/<package>/MOD.xml` with archive files, redraws
  and table patches, the mod list (`mods.xml`, the launcher's Mods tab),
  load order and conflicts, `sbx --validate-mods`, the gameplay
  fingerprint (the leaderboards rank only at the stock + PATCH_DATA
  baseline), `--mods` (on) ([modding.md](modding.md)).
- Growable tables: table patches can add rows to the per-car and per-block
  tables; the rows go to extension blocks in SBX's content arena and the
  native readers go through refs (`src/game/table_refs.h`)
  ([modding.md](modding.md), "Adding rows").
- New files and new text by key: a package's `<Asset>` lines, `<Assets>`
  folder and `STRINGS/<language>.xml` get archive ids from 24368 and string
  ids from 8192, served by `Archive::Load` and `Strings::Get`
  (`Assets().IdOf(key)`, `Strings().IdOf(key)` in `hooks/new_content.h`);
  addon cars' names and model files use them ([modding.md](modding.md),
  "New files" and "New text").
- Addon cars (milestone 6; not yet play tested): packages add cars by key
  with their own spec, aero records, table rows, names and model files
  (else their base car's); the sidecar save, replay key files, online key
  messages, leaderboards for stock cars only ([modding.md](modding.md),
  "Adding a car"; [car_ids.md](car_ids.md), "Status").
- Addon parts (milestone 7; not yet play tested): packages add parts per car
  by key (performance and aero kinds, gameplay or cosmetic, effect rows,
  engine stage records, data points on the torque curve, aero records,
  models at free places), shown in the tuning shop after the stock rows;
  the stock parts' effects are SBX's own tables (`PartEngine` to
  `PartWeight`); the sidecar save keeps addon parts by key, the stock save
  only stock levels; what can't load is parked and listed, never deleted
  ([modding.md](modding.md), "Adding parts"; [parts.md](parts.md), "Status
  (M7)").
- Addon wheels (not yet play tested): every car's, numbered past 178, in
  the wheel shop's brand lists after the stock wheels (up to 512 a brand;
  packages add brands), owned per save in the sidecar; the brands, the
  inch-ups per car and the wheels' physics numbers are SBX's own tables
  (`WheelBrands`, `CarInchUps`, `TuningConstants`) ([wheels.md](wheels.md)).
- Parts lists past ten rows scroll; parked entries can be forgotten from the
  launcher's Mods tab ([parts.md](parts.md), "Parked parts", "Shop and menus").
- Car lists past 128 cars (64 for the online pick): the entries past the
  game's table in an SBX extension, so addon cars are never left out
  ([car_ids.md](car_ids.md), "Car lists past their room").
- Loose game data (not yet play tested): the launcher unpacks the archives
  into named folders (`DATA/BUILD`, the courses into `DATA/BUILD_CRS` when
  asked) with its own code, checks and restores them; the engine serves them
  under `PATCH_DATA`, which moved to `PATCH_DATA/BUILD` and `BUILD_CRS` (the
  old layout still read); the leaderboards' baseline can be a shipped list
  of expected hashes (`STOCK_HASHES.tsv`); set-up unpacks the main archive
  by default and an unpacked archive's `.DAT` is removed once its folder is
  whole, unless kept as a backup ([loose_layout.md](loose_layout.md)).
- Course tables (milestone 11, steps 1-3; not yet play tested): the races,
  their start positions and walks and what each place has are SBX's own
  tables (`Source="engine"`), read through `game/course_tables.h`; packages
  patch them and add races on the stock map; local records for courses the
  save has no slots for and for edited stock races; added races in the time
  attack's list; course layouts, point lists, walls, area thresholds (up to
  1,024 areas), track zones, TV zone forks, free run camera zones and parking
  area entries are tables too; the debug settings `debug_course_map` (load a
  course as the free run's map) and `debug_time_attack_course`
  ([courses.md](courses.md), "The course tables").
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
  once; [functions.md](functions.md), `RenderQueue::Render`).

## Not done yet

- Native game code: the game's data still lives in guest memory in the
  Xbox layout, read through typed structs; the image's data (tables,
  strings, vtables) as C++ data is still to do
  ([native-code.md](native-code.md)).
- Native drawing: a scene description from native code instead of
  replaying the game's Xbox graphics command lists.
- Online: ghosts, invites, voice and the rest of
  [online.md](online.md), "Not done yet".
- Not yet tested: camera cuts on the game's own switches
  (`--subtick_camera_cuts`) and the effects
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
- Not yet run on GitHub: the CI build ([build_run.md](build_run.md), "CI").
