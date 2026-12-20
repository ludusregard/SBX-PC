# Native game code

SBX PC runs the whole game as its own C++. Nothing is recompiled: every
function the game runs is a function in `sbx_pc/src/`, and the program has
its own `main()`, kernel, memory, image map and call table. This doc is how
that code is organized and how to work in it. The rules for writing it
(style, stack words, float math, naming) are in
`docs/native-code-rules.md`; names and addresses of the game's functions are
in `docs/functions.md`.

## Layout of `src/`

| Folder | What's there |
|---|---|
| `app/` | `main.cpp`: SBX's entry point (settings, log, SDL, the title in guest memory, the audio output, the game's main guest thread, the SDL event loop) |
| `base/` | Settings (`settings.h`), the settings file, the log (lines queued for a writer thread that writes them in batches; error lines written at once by their caller; `log_async`, Logging > Debugging, on), paths, launch options, version |
| `guest.h`, `guest/` | Guest memory and registers: `context.h` (the register context, the float mode, the memory macros), `memory.h` (the 4 GB address space and its page tables), `functions.h` (declarations of every `GUEST_FUNC`) |
| `guest/kernel/` | The kernel and system imports the game calls (below) |
| `game/` | The game's own code: one or more files per subsystem, typed structs in the headers |
| `system/` | SBX's system services: the call table, the image map, the installed tables, notifications, system dialogs, achievements |
| `hooks/` | SBX's own features layered on the game: the patch loader, custom music, autosave, the intro movie, the cut cars, the fixes |
| `subtick/` | Frames between the game's ticks (`docs/functions.md`, "Subtick") |
| `renderer/` | The renderer (`docs/renderer.md`) and the game's graphics device |
| `audio/` | The audio output, XMA decoding, the cue runtime, the car voice mixer, custom music (`docs/audio.md`) |
| `input/` | Pads and keyboard over SDL |
| `online/` | LAN and EOS online play (`docs/online.md`) |
| `movies/` | The FFmpeg movie player |
| `debug/` | The crash log and the per-frame state finder |
| `launcher/` | The launcher and installer (a separate program; `docs/launcher.md`) |

## Guest memory and typed structs

The game's data still lives in guest memory in the Xbox layout: big-endian,
32-bit guest addresses, at `base + address`. Guest memory
(`guest/memory.h`, `guest::Memory`) is one 4 GB host mapping seen through
the console's views (virtual 4 KB and 64 KB pages, the image at
`0x80000000`, physical memory at `0xA0000000`, `0xC0000000` and
`0xE0000000`), plus the 512 MB of physical memory itself after it, where the
renderer reads GPU resources. On Windows the `0xE0000000` view sits 4 KB
further on in host memory, so a host pointer is always made with
`GUEST_RAW_ADDR` (or `guest::Host`, `At<T>`), never `base + address` by hand.

`src/game/guest_types.h` is the shared layer for typed access:

| Piece | What it is |
|---|---|
| `be<T>` (`u16_be`, `i16_be`, `u32_be`, `i32_be`, `f32_be`) | A big-endian field that reads and writes as a normal value |
| `ptr<T>` | A 4-byte guest pointer field, used like a `T*` |
| `u32_le` | A field the game's data files keep little-endian |
| `At<T>(address)`, `Element<T>(table, index)`, `AddressOf(p)` | A host pointer from a guest address (0 gives `nullptr`), and back |
| `GUEST_SIZE`, `GUEST_OFFSET` | Compile-time checks of a struct's layout |

The structs are in `src/game/*.h` (`math.h` Vector and Matrix,
`std_types.h` String and PtrList, `vehicle.h`, `physics.h`, `collision.h`,
`menu.h`, `model.h`, and one header per subsystem), laid out byte for byte
as the game's, with `unknown_<offset>` members for what isn't worked out.
One type per game object: extend the existing struct rather than adding a
second view. `src/guest.h` has the untyped helpers (`LoadU32`, `StoreU32`,
`CopyU32s`, `CopyFloats`, `StoreU32s`; the copies split at `0xE0000000`).

Read-only image data below `0x82074000` may be written as literals; data at
or above it is writable and is read from guest memory
(`docs/native-code-rules.md`).

**Growable tables.** The per-car and per-block tables mods can add rows to
(`Grow="extend"` in TABLES.xml: the tachometer faces, the editors' layouts,
the paint records, cockpit points, model names, camera presets, stock tires
and wheels, body kits, aero sets, openings, engine sound records; the list
is in `docs/game_data.md`, "Tables in the executable") are read only through
their refs, `game::tables::kTachFaces` and so on (`src/game/table_refs.h`):
`kTachFaces[car_id]` gives the row (a typed `const Row&`), `Address(i)` its
guest address, `Count()` the stock and added rows. An index below the stock
count is the stock row, from it on the added row in the content arena
(`src/system/content_arena.h`, the top 16 MB of the 4 KB pages, reserved
before the title is mapped), past those the table's fallback row (logged once
per call site). The stock addresses and counts come from TABLES.xml at boot
(`sbx::tables::FindPlace`). Never write a literal address inside one of
these tables outside `table_refs.cpp`; `check_constants.py --grow` (below)
fails on it.

## Functions: typed entry points and adapters

Every function of the game is a plain C++ function with normal parameters
and a normal return value, declared in its subsystem's header, usually in
`namespace game`:

```cpp
// game/menu_sounds.h
void PlayMenuCue(guest::Guest& g, uint32_t cue_index);
```

Native code calls these directly. No native-to-native call goes through the
guest registers.

**Adapters.** A function the game can reach by address (a vtable slot, a
callback, a function table, a thread start, a queued call) also has a
`GUEST_FUNC` adapter named after its address. The adapter is the only place
that reads registers or sets r3/f1:

```cpp
extern "C" GUEST_FUNC(sub_82110318) {
  GUEST_FUNC_PROLOGUE();
  Guest g(ctx, base);
  game::PlayMenuCue(g, ctx.r3.u32);
}
```

Arguments come in r3 onward (floats in f1 onward, as the callers'
doubles); the result goes in r3 or f1. Several files define many adapters
at once through macros (`SBX_TITLE_TRANSITION`, `SBX_SAVE_PAGE` and the
like); those count as `GUEST_FUNC`s too.

**The call table.** `src/system/call_table.h` maps each guest address to
its adapter. It's generated at build time by `tools/derex/call_table.py`
(run by CMake into the build folder, `call_table_entries.cpp`), from every `GUEST_FUNC(sub_X)` in `src/` (not
`src/launcher/`) and every macro that defines one, with names from
`docs/functions.md`. It is used only for calls by address:
`guest::CallIndirect` (`GUEST_CALL_INDIRECT`, `Guest::CallAddress`,
`Guest::CallVirtual`), thread starts, queued calls, the audio mixer's
callback. An address with no entry logs `call to <address> (<name>) from
<caller>: no native function` and stops. Code paths SBX knows never run end
in `guest::NoNativeFunction(ctx, "sub_X")`, which logs the function, its
caller and r3-r5 and stops.

`src/guest/functions.h` declares every `GUEST_FUNC(sub_X)` symbol, for code
that names an adapter (a table of adapters called through `g.Call`).
`python tools/derex/call_table.py --declarations src/guest/functions.h`
writes it from the same scan as the table; run it after adding a function.

### `guest::Guest`, `StackFrame`, `ReturnAddress`

These are for the places where native code still deals with the guest's
calling convention or stack. Use them only there.

- **`guest::Guest g`** (`guest_types.h`) holds the calling thread's
  register context and `base`. A typed function takes `Guest& g` when it,
  or something it calls, needs the context: an indirect call
  (`g.CallAddress(address, args...)`, `g.CallVirtual(object, slot,
  args...)`, or `g.Call(adapter, args...)` through a table of adapters), a
  guest stack record, or a kernel call that reads the thread's processor
  block. `Call`, `CallAddress` and `CallVirtual` set r3 onward (pointers as
  guest addresses, signed values sign-extended) and nothing else; set
  `g.ctx.f1` first for a float argument. `kDeletingDestructorSlot` (0) is
  every guest class's deleting destructor.
- **`guest::StackFrame frame(g.ctx, size)`** (`guest.h`) reserves guest
  stack for its lifetime; `frame.Local(offset)` gives an address (offsets
  from 80; below is the callee's linkage area). Use it when a record must
  be in guest memory (its address is stored or handed to an indirect
  callee), and to keep the original's stack words where its callees build
  records with words they never write (the stack-words rule in
  `docs/native-code-rules.md`). Otherwise use host locals.
- **`guest::ReturnAddress from(g, address)`** sets lr for the calls made
  while it lives, for an indirect callee that tells its callers apart by
  the return address. Hooks reached by typed calls take the caller's
  return address as a parameter instead (`custom_music::LoadBgm`,
  `hooks::SaveGameWrite`): pass the original's return address there.
- `hooks/guest_call.h` (`guest_call::InFrame`) pushes a guest frame with
  its back chain, sets the return address and runs a call inside it, for
  calls that need to sit in the original's frame.

## Wrappers: subtick, hooks, debug, renderer

Some of the game's functions are wrapped by SBX code that watches,
reorders or skips them: `src/subtick/` (render-only passes, frame pacing,
camera cuts), `src/hooks/` (autosave, custom music, the patch loader, the
intro movie), `src/debug/frame_state_diff.cpp` (the per-frame state
finder) and the renderer's `*_hooks.cpp`. A wrapper owns the address's
adapter and has a typed entry point of its own, which calls the game's
typed function. Native callers call the wrapper's entry, not the game's
function, so the wrapper runs:

```cpp
subtick::DispatchGameMessages(g, AddressOf(mode->mode.dispatcher()));  // GameMessages::Dispatch (wrapped)
```

Before calling a function directly, search `src/` for its address: if
`subtick/`, `hooks/`, `debug/` or `renderer/` defines its adapter, call
that file's entry point.

## The kernel's imports

`src/guest/kernel/` answers every kernel and system import the game uses.
Each answer is a plain function (`imports.h`, `sync.h`, `threads.h`,
`handles.h`, `video.h`): it takes the import's arguments as plain values
(guest addresses for records and out words), the calling thread's
processor block where the import reads r13 (`game::kernel::CurrentProcessor`)
and, for an import that can stop the game, the return address to log
(`game::kernel::Caller`). The system library's wrappers
(`src/game/threads_system.cpp`, `xapi.cpp`) call them.

There are no `__imp__<Name>` adapters: nothing can reach one (the game's
import thunks aren't in the call table), and native code calls the plain
functions, the video ones (`Vd*`) in `video.h` included.

| File | What |
|---|---|
| `helpers.cpp`, `helper_imports.cpp`, `format.cpp`, `clock.cpp`, `status_errors.inc` | Time, the `Rtl*` string and time helpers, status to error codes, the console settings (`user_language`, `user_country`), memory statistics, `DbgPrint` and the `sprintf` family, the video mode, the return to the dashboard |
| `sync.cpp`, `objects.h` | Critical sections, events and semaphores in guest memory, spin locks, the interrupt level, waits, delays. The guest words are the state, as on the console; the host side only puts waiters to sleep |
| `tls.cpp` | The thread local slots (a read may go one slot past the end, a write stops there) |
| `threads.cpp`, `thread_imports.cpp`, `thread_link.cpp` | Every thread the game makes: a host thread with a guest stack (guard pages, filled with `0xBE`), a processor block (r13) and a thread object in guest memory; queued calls at alertable waits; suspension, priority, processor. The start routine runs through the call table |
| `handles.cpp`, `event_imports.cpp` | One handle table for every kernel object the game makes (threads, events, timers), handles from `0xF3000000` in steps of 4 |
| `system_imports.cpp` | The XAM content and enumeration calls the game can reach; the rest, and the file calls for devices the file layer doesn't serve, log and stop |
| `memory_imports.cpp`, `memory_link.cpp`, `title.cpp` | The memory calls (virtual and physical pages, queries, the image header's fields) on `guest::Memory`; the title made in guest memory before the game starts (the image from the image map, the kernel variables the image imports, the process records) |
| `video_imports.cpp` (`video.h`) | `Vd*`: the answers of a console with no GPU work of its own (the renderer draws from the game's command lists) |

### Who answers what

| Area | Imports | Answered by | State |
|---|---|---|---|
| Kernel | threads, sync, TLS, handles, memory, `Rtl*`, time, `Dbg*`, `KeBugCheck*`, `HalReturnToFirmware` | `src/guest/kernel/` | Complete |
| Video | `Vd*` (20), `XGetVideoMode` | `video_imports.cpp`, `helper_imports.cpp` | Complete |
| Audio | `XAudio*` render driver (5); XMA contexts | `audio/output_driver.cpp`; `hooks/xma.cpp` | Complete |
| Locale, settings | `ExGetXConfigSetting`, `XGetLanguage` (the `language` setting's code, else `user_language`) | `helpers.cpp`, `helper_imports.cpp` | Complete |
| Input | `XamInput*` | `game/input.cpp` on `input/pads.cpp` | Complete; neutral while a system dialog is open and until let go |
| Notifications | listeners, `XNotifyGetNext` | `game/system_library.cpp`, `system_events.cpp` on `system/notifications.cpp` | Complete |
| System screens | sign-in, message box, disc error, profile card, friends, player review | `game/system_library.cpp` on `system/system_ui.cpp` (dialogs drawn by `renderer/overlay_system.cpp`) | Message box and disc error: overlay dialogs. Sign-in: one profile always signed in (a dialog when an online profile is asked for with online play off). Profile card: F4's Online tab. Friends, player review: nothing to show |
| Saves | content create, close, delete, enumerate, device data, the device selector | `game/content_packages.cpp`, `files.cpp` (std::filesystem); the devices from the storage back-end, `system/storage/` (`storage_backend`, `docs/storage.md`) | Complete; `hdd` (default): the hard drive picked with no UI |
| Achievements | XGI's write | `game/system_library.cpp` on `system/achievements.cpp` | `achievements/474507D1.toml` in the profile's folder, else in the saves folder; pop-ups and F4's Achievements tab |
| Profile | sign-in state, name, XUID, privileges, profile settings, friends | `online/offline_answers.cpp`; online: `online/sessions.cpp` | One local profile: the launcher profile's name, else the PC's user name |
| Stats, presence | XGI's context, property, stats reads, writes and enumerators | `offline_answers.cpp`; online: `online/stats.cpp` (EOS: `stats_boards.cpp`) | Offline: accepted, nothing kept, no rows; EOS: EOS Stats and Leaderboards |
| Sessions, storage, invites | `XamSession*`, `XMsgInProcessCall`, `XamAlloc`, `XamFree` | `offline_answers.cpp`; online: `online/sessions.cpp` | Online play through LAN or EOS |
| Network | `NetDll_*` (16) | `online/sockets.cpp` (LAN/EOS, else the offline answers) | Complete |
| Voice | `XamVoice*` | `game/voice.cpp` | A null voice engine |
| Title | `XamLoaderTerminateTitle` (the process ends), launch, module and privilege calls | `thread_imports.cpp`; the callers native | Complete |

The system's request thread (`game/system_library.cpp`) is a guest thread
made at the first system dialog that has a request record. A message box
with one returns 997 at once; the request thread sends the system UI
notification, waits 100 ms, shows the dialog and waits for the player,
writes the button, completes the record (0, or 1223 when the player backs
out), queues the completion routine to the asking thread, waits 100 ms and
sends the system UI closed. In a dialog: left/right (D-pad, left stick,
arrow keys, Tab) pick a button; A, Enter or Space press it; B or Escape
back out; the mouse works too. A dialog the overlay stops drawing for 5
seconds is answered with its focused button.

## Start-up

`app/main.cpp` reads the settings, opens the log, starts SDL's video, then
`guest::kernel::title::Start` makes guest memory and loads the title from
the image map (`ASSETS/IMAGE/SBX.image`, made by the launcher from the
player's disc; `system/image_map.h`). The installed tables
(`ASSETS/TABLES/SBX`, `system/tables.h`) are written over the image before
the game maps it. `default.xex` isn't read at run time. An image map from
an older launcher (no thread local slots) is refused: install the game
again. Then the audio output opens, and SBX's main guest thread runs the
C runtime's start-up and `main` (`game::start_up::RunGame`,
`game/start_up.cpp`). The SDL event loop stays on the program's main
thread; closing the window or the title ending ends the process without a
teardown.

## Subsystems

Where each part of the game is. Types are in the `.h` of the same name
unless noted. `docs/functions.md` lists the functions of each, grouped by
the same names.

### Runtime, memory, system library

| Subsystem | Files | What's there |
|---|---|---|
| Start-up | `start_up.cpp`, `c_runtime_init.cpp`, `static_init.cpp`, `c_runtime_start.cpp` | The C runtime's start-up and static initializers. Four initializers stay with their owners (strings and font, data load x2, car makers) and six destructors with the archive; the table calls them by address |
| C runtime | `c_runtime*.cpp` (math, format, parse, strings, long double, exit), `library_leftovers.cpp` | The C runtime by family. `memcpy` copies forward in the library's word sizes and order, so overlapping copies give the console's bytes; with `memcpy_host_copy` (Overrides > System, on) a copy whose ranges don't overlap, or whose destination is below its source, is one host memmove (the same bytes; each range inside one memory view, two views only when they can't alias), about 4x faster for large copies. The matrix helpers leave flush to zero on, as the library does |
| C++ library | `std_list.cpp`, `std_string.cpp`, `std_types.h` | List of pointers and string over the game's `operator new`/`delete`; the library's exceptions |
| Memory | `heap.cpp`, `memory_pages.cpp`, `memory_system.cpp`, `allocators.cpp`, `memory.h`, `memory_page_ops.h` | The process heap in guest memory: 16-byte header and alignment as the original's, `HeapSize` the size asked for; classes of 16 bytes to 1 KB, then four per doubling to 16 KB, from 4 MB chunks with a free list each; larger blocks on pages of their own; one lock. Physical pages come from the view their page size picks, aligned by physical address, and are zeroed; virtual commits are zeroed unless `MEM_NOZERO` |
| Threads | `threads.cpp`, `threads_system.cpp` | The system library's threads and sync over the kernel. Records the kernel reads or fills sit in the original's stack frames at the original's offsets. The processor block is read through r13 in `threads_system.cpp` only |
| System library | `xapi.cpp`, `platform_objects.cpp`, `video_output.cpp` | `XMemCpy`/`XMemSet` (one host copy for separate ranges; overlapping ranges or another step word take the original's steps), the stopwatch, events, the video output. Tables in writable data are read from guest memory |
| System services | `system_library.cpp`, `system_events.cpp`; `src/system/` | Notifications, sign-in, dialogs, achievements (above) |
| Text encoding | `text_encoding.cpp` | Shift-JIS to Unicode for the font code |
| Framework | `framework.cpp`, `app.h` | `main`, the run loop, the frame driver, the worker pool and job queue, the handler maps and request vectors. The getters are shared by the linker across classes, so they're named by offset |
| App | `app_start_up.cpp`, `app_states.cpp` | `App::App`, start-up and shut-down, `App::Update` (Start/Back toggle, messages, requests), the state stack |
| Modes | `game_modes.cpp`, `mode_tick.cpp`, `boot_mode.cpp` | The state machines (transitions as tables added in order by `game::AddTransitionsOnFrame`, handlers named by guest address; the race machines share `RaceState` and `RaceMessage`), `GameMessages::Dispatch` and `Modes::Tick` (both wrapped by `subtick/`), screen fades, the boot mode |

### Files, data, saves

| Subsystem | Files | What's there |
|---|---|---|
| Files | `files.cpp`, `files_system.cpp`, `content_packages.cpp` | The game's file calls over host files with SBX's own handles; overlapped I/O finishes before the call returns. Saves as content packages under `<user data root>/B13EBABEBABEBABE/474507D1/00000001/<name>/` |
| File layer | `file_layer.cpp` | The game's file classes (File, AsyncFile, GameFile), Path and GamePath |
| Archive | `archive.cpp`, `ucl.cpp`, `toc_remap.cpp` | The DATs: TOCs read from the `.TOC` files, loads, the request queue, loose files (through the patch loader's wrapper); `toc_remap.cpp` reads another disc's main archive in SBX's order |
| Data files | `data_file.cpp`, `data_load.cpp`, `data_tables.cpp`, `tables.cpp` | Container entries; the boot data; the item records (3,004 bytes) and the 11 tables loaded with them (swaps swap the integer, keeping a signaling NaN's bits); `tables.cpp` reads the tables installed from the executable (`ASSETS/TABLES`) |
| Image data | `src/system/tables.cpp` (`BuildImage`, `ApplyTo`), `src/system/image_constants.cpp` (generated by `tools/derex/image_constants.py`; `image_layout.h`), called from `guest/kernel/title.cpp` | `sbx_image_source`: `image` (default) maps `ASSETS/IMAGE/SBX.image` with the table files over it; `tables` builds the image with no image file from zero fill, the layout and address constants and every table file in TABLES.xml, and refuses to start if one is missing. `tools/derex/image_coverage.py` is the check (the built image equal to SBX.image in every data section, which TABLES.xml's unnamed remainder makes it); `docs/game_data.md`, "Running from the tables" |
| Car specs | `car_specs.cpp`, `car_spec.h` | The car parameter tables (assets 72-83) and `Car::Refresh`. The car's settings from +1652 on. `Tire::InchUp` subtracts the 0.5 inch of rim width from 175 mm up |
| Strings and font | `strings_and_font.cpp`, `strings.h` | The string table (2,256 bytes, counts at +2188), `Strings::FormatV` (frame 2,752 bytes, its 2,048-byte text cleared at the start and before `0xFFD7`, `0xFFD3`, `0xFFD2`), the font (8,400 bytes: spacings +8256/+8260, colors +8336, shaders from +8368) |
| Saves | `save_data.cpp`, `save_interface.cpp`, `users_and_save_slots.cpp` | Save defaults, slots, the two-player block (240,100 bytes, two parts of 119,908), the save devices and layer. The replay buffer is 1,334,880 bytes and the game data 129,200 |
| Shader compiles | `shader_compile.cpp` | `D3DXCompileShader` answered from `src/graphics/compiled_shaders.h`; a source not in the table logs an error and returns `E_FAIL` |

### Race

| Subsystem | Files | What's there |
|---|---|---|
| Race states | `race_states.cpp`, `race_progress.cpp`, `race_end.cpp` | The race mode's machine (states 3 to 37). Time clamp 0 to 99:59.999; a hard hit at 230.0 (against the vehicle's +6160); the SP drain is (gap - 50) x 28 x 0.00667 + 4; the tick length read at `0x82609304` |
| Race flow, setup, event | `race_flow.cpp`, `race_setup.cpp`, `race_event.cpp`, `race_loading.cpp` | The flow's handlers and its 53 transitions, the racers' records and stages, the career race's opponents and unlocks, the course set-up and loading screens |
| Race world | `race_world.cpp`, `racer_controllers.cpp`, `ai_drivers.cpp` | The racers' manager and streaming (near, cruise, two players), the cars' input records and replay recording, the AI drivers |
| Race scene | `race_scene.cpp`, `race_update.cpp`, `scenery_lists.cpp` | The race scene at `[0x826C7D7C]`, its machine, lights, per-tick car updates, the course set's model lists |
| HUD and overlays | `race_hud.cpp`, `race_hud_object.cpp`, `race_hud_machine.h`, `minimap.cpp`, `sprites.cpp`, `track_zones.cpp`, `race_overlays.cpp`, `race_overlay_deletes.cpp`, `race_overlay_vectors.cpp`, `screen_objects.cpp`, `uv_maps.cpp` | The race HUD, the route zones (70 zones from one table, `kZoneRanges`, built at their original stack places), overlays (markers, trails, smoke, sparks), the speed effect (strength at +52, UvMap at +76096) |
| Race screens | `race_screens.cpp`, `menu_list.cpp`, `pause_menu.cpp`, `split_pause_menu.cpp`, `race_dialog.cpp`, `race_menu.cpp`, `race_results.cpp`, `race_result_screens.cpp`, `career_results.cpp`, `after_race_menu.cpp`, `power_graph.cpp`, `spec_sheet_pages.cpp`, `kind6_menu.cpp` | Pause and after-race menus, results, the power graph, the spec sheet. Records the originals build on their stacks are built in their guest frames at the same offsets |
| Replays | `replay_snapshots.cpp`, `replay_theater.cpp` | Race snapshots (bodies, parts, track positions, vehicle records), the replay theater |
| Track | `track_route.cpp`, `track_collision.cpp`, `race_mode_zones.cpp` | The route (object at `0x826B57F0`), the track's collision (a mesh section index of -1 reads the word before the section table, as the original), race mode 2's camera zones |
| Career | `career*.cpp` | The career's records, progress, garage and picks |

### Cars and physics

| Subsystem | Files | What's there |
|---|---|---|
| Physics | `car_physics.cpp`, `vehicle_setup.cpp`, `rigid_body.cpp`, `collision_world.cpp`, `vehicle_step.cpp`, `physics.h` | The whole car physics, drive mode 2 (Skyline GT-R, Impreza) included. `SetupFromCar`, `ApplyTuning` and `ApplySettings` build their tuning tables on the original's frames, so a level past a table reads what the original reads |
| Vehicle | `vehicle.cpp`, `vehicle_accessors.cpp`, `vehicle.h` | `Vehicle::Tick`, input, status, the accessors |
| Collision | `collision.cpp` | Shapes and the pair solver. Box float copies keep the bits |
| Car registry | `car_registry.cpp` (`hooks/car_sidecar.cpp`, `hooks/online_cars.cpp`) | Addon cars: their ids and specs, and the accessors every car id and model block goes through (`CarSpecOf`, `CarModelBlock`, `CarString`, `CarModelAsset`, `IsCarId`, `ForEachCarId`...; `docs/car_ids.md`, "Status") |
| Car models | `car_models.cpp`, `car_makers.cpp`, `stand_models.cpp`, `vinyl_sheet.cpp` | Model loads (asset ids: sets a 892/890, b 11062/11060, c 19927/19925; tires 581/583, calipers 886; emblems 167-187), garage cars (save records 1,964 bytes), the garage stand's car, the vinyl sheet (BC7 on the host at `sheet_resolution`; until it's made the game's DXT5 is drawn) |
| Car sounds | `car_sounds.cpp` | The seven car audio objects and their voices. Voice records on the original's frames (AddVoice 512 bytes, `CarSounds::Init` 368) |

### Scene and models

| Subsystem | Files | What's there |
|---|---|---|
| Scene | `scene.cpp`, `scene_loaders.cpp`, `scene_loads.h`, `scene_models.cpp`, `load_poll.cpp`, `second_set.cpp`, `wheel_setups.cpp`, `morph.cpp`, `scene_points.h` | Scene set-up and pools, scene models (flags at +5028 to +5104), load polling, part point tables (name tables from `0x825F25A4` are writable, read live) |
| Models | `models.cpp`, `model_animation.cpp`, `skinning.cpp`, `model.h` | Model load (weights rounded as the game rounds them), meshes, XPR lists, animation |
| Materials and draws | `material_passes.cpp`, `part_draws.cpp`, `shader_objects.cpp`, `post_effect_objects.cpp`, `render_queue.cpp`, `render_commands.cpp`, `command_list.cpp` | Part materials and draws, shader objects (vertex microcode with a `0x0BADF00D` word after each), post effects' objects, the render queue (each bucket sorted by one host sort with `render_queue_fast_sort`, Overrides > Scene, on: the original's order), the replayed render commands (`docs/renderer.md`) |
| Course | `course_scenery.cpp`, `lights.cpp` | Scenery streaming and draws; `Lights::FindNearest` (four lights at a time) |
| Cameras | `cameras.cpp`, `camera_modes.cpp`, `camera_projection.cpp`, `race_camera.cpp` | The camera class and 21 camera passes, the race camera's modes (chase, hood, cockpit, TV, scripted) |
| Accessories | `accessories.cpp` | Interior accessories (the 36-byte AccessoryFile) |

### Front end and menus

| Subsystem | Files | What's there |
|---|---|---|
| Front end | `title_screen.cpp`, `save_screen.cpp`, `options_screen.cpp`, `options_pages.cpp`, `options_page_input.cpp`, `options_page_steps.cpp`, `options_load_save.cpp`, `controller_options.cpp`, `user_info_screen.cpp`, `achievements.cpp`, `front_end_movies.cpp`, `front_end_helpers.cpp`, `front_end_car_draw.cpp` | Title, save, options and user info screens |
| Menu screens | `screen_constructors.cpp`, `screen_movie_handlers.cpp`, `menu_helpers.cpp`, `menu_sounds.cpp` | The type 6 and 7 menus' 41 screen constructors, cursors, menu sounds |
| Garage menus | `type2_modes.cpp`, `type2_dialog.cpp`, `type2_hub.cpp`, `type2_screens.cpp` | Type 2 (garage), 5 (parking area) and 10 (replay theater) modes |
| Car screens | `car_list.cpp`, `car_dealer.cpp`, `garage_screen.cpp`, `rival_list.cpp`, `location_screen.cpp`, `car_screens.h` | Car lists, the dealer, the garage, rivals, locations |
| Type 6/7 and 8 | `type67_*.cpp`, `type8_*.cpp` | The type 6 and 7 modes; the two-player type 8 mode (never made in play: the main menu's split screen item is off) |
| Tuning | `tuning_screen.cpp`, `tuning_machine.cpp`, `tuning_commands.cpp`, `tuning_tables.cpp`, `tuning_pages.cpp`, `tuning_menu_pages.cpp`, `tuning_menu_input.cpp`, `car_settings*.cpp`, `sticker_editor.cpp`, `vinyl_editor.cpp` | The tuning shop, car settings, the sticker and vinyl editors |
| UI movies | `ui_movies.cpp`, `ui_movie_draw.cpp`, `ui_movie_nodes.cpp`, `ui_movie_text.cpp`, `movie_player.cpp` | The UI movies and the game side of the movie player |

### Audio, input, online

| Subsystem | Files | What's there |
|---|---|---|
| Sound layer | `sound_cues.cpp`, `sound_layer.h`, `race_sounds.cpp`, `xact_runtime.cpp`, `xact.cpp`, `xaudio.cpp` | The AudioManager and SBX's cue runtime in XACT's place (`docs/audio.md`). The settings job's result word is the constructor's frame word at 180, so the constructor and Create keep their frames |
| Car voices | `car_voices.cpp`, `positional_audio.cpp` | XAudio's voice calls for the cars on SBX's mixer; X3DAudio ported. XAudio itself isn't started |
| Voice | `voice.cpp` | A null voice engine (its talkers in its guest block) |
| Input | `input.cpp`, `action_mappers.cpp`, `input.h` | The input manager and pads, the four action mappers |
| Network | `network.cpp`, `online_*.cpp`, `type12_*.cpp` | The game's network layer (messages built on the original's frames: 1,392 bytes for most sends, 2,704 for the join request, 4,384 for the join answer) and the online screens |

## Static checks

Run from `sbx_pc/`. The ones that compare with the original code read
`generated/default/` (the old generated code, kept in the repository as
data for the tools; it isn't built) and cache what they parse in the temp
folder.

- `python tools/derex/check_constants.py [--all] [--out FILE]`: every
  `constexpr uint32_t k... = 0x82xxxxxx` in `src/` against the addresses
  the original code builds (`--image`, default
  `../assets/default.xex.decrypt`). Missing ones are listed with built
  addresses one hex digit away.
- `python tools/derex/check_constants.py --grow`: fails (exit 1) on any
  literal address inside a growable table's rows (TABLES.xml's
  `Grow="extend"`) outside `src/game/table_refs.cpp`: those tables are read
  through their refs. Needs no generated code.
- `python tools/derex/check_call_args.py [--out FILE]`: each
  `g.Call(sub_X, ...)` that passes fewer words than `sub_X` reads (few
  calls are left in that form).
- `python tools/derex/call_table.py --list` prints every address SBX
  defines and where; the build writes the table itself.
- `python tools/check_function_statuses.py`: the Status column of
  `docs/functions.md` against the adapters in `src/` (call_table.py's
  scan).

`check_constants.py` and `check_function_statuses.py` find SBX's
definitions with `call_table.py`'s scan (`GUEST_FUNC(sub_X)` and the
macros that define one). The reach check (`reach.py`) went with the
recompiled code: nothing is recompiled, so a call to an address with no
adapter shows at run time ("no native function").

## Adding or changing a function

1. Look the function up in `docs/functions.md` and search `src/` for its
   address: if an adapter exists, the function is already native; change
   it there.
2. Read the original: Ghidra, or the old generated code in
   `generated/default` with the tools in `tools/native_gen/` (an
   instruction viewer, the registers a function reads, a symbolic runner;
   its README). ITC-Recomp's C++ can be read as a reference
   (`docs/porting-from-itc.md`); offsets and constants come from SBX's
   code.
3. Write it as a typed function in its subsystem's file, declared in the
   header, following `docs/native-code-rules.md`.
4. Callers call it directly (or the wrapper's entry point, if a wrapper
   owns the address).
5. If anything reaches the address indirectly (a vtable, a callback, a
   table, a thread), add its `GUEST_FUNC` adapter. The next build puts it
   in the call table. If another file names the adapter, declare it in
   `src/guest/functions.h`.
6. Add or update its row in `docs/functions.md`.
7. Build, and play what it touches (below).

When changing a function that has an adapter, keep the adapter's register
contract (arguments, r3 or f1) for its indirect callers.

## Play tests

Play testing is the check. What to play after changing each area:

- **Boot and front end:** boot through the logo movies to the title (skip
  one), every main menu row and back, the career menu, the attract race
  after 20 idle seconds, the options' save and load pages, the save
  screen (device chosen, save, quit, reload, overwrite, delete a replay;
  an existing save still loads).
- **Garage and tuning:** the garage list, a car's actions, the dealer
  (buying, refusals, spec sheet), the tuning shop (every category, buying
  and equipping parts, wheel pages, light kits, paint), the car settings
  (each page at both bounds, apply, reset, test run), the sticker and
  vinyl editors, the parking area and locations.
- **Race:** rolling and standing starts, laps, the finish, a rival battle
  won and lost, the results, the next stage of a career run, a quit from
  the pause menu (every pause page), a free run with traffic long enough
  for cars to stream in and out, a night race past lit stretches, each
  camera view, split screen if reachable.
- **Physics and replays:** a race on several cars (surfaces, walls,
  contacts, a reset after a crash), then its replay from start to end: the
  cars must follow the same lines. A replay recorded on the Xbox 360 played
  back must not drift.
- **Audio:** menu effects and music, the volume options, a race's music and
  its pause, engine pitch with rpm and throttle, tire squeal, impacts, a
  tunnel (the reverb), traffic passing (`docs/audio.md`).
- **Online:** host and join a LAN or EOS lobby from a second PC, a race, a
  rematch, leaving (`docs/online.md`).
- **Long session (memory, files):** the career's garage menus, several
  races on different courses, the replay theater, back to the title and
  into another race.
