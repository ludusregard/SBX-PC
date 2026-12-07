# Native game code

The game's functions rewritten as our own C++, one subsystem at a time,
each behind its own `--native_<name>` flag. On the F4 menu they're the
Overrides tab, grouped by the subsystem's first word (Race, Cars, Scene,
Menus and UI, Data and Saves, Audio, Runtime): a flag's
`SBX_SETTING_BOOL(name, true, "Overrides", "<group>", ...)` places it
(`src/base/settings.h`, "Settings" in `docs/build_run.md`). The fixes that had a tab of their own
(later the Game tab's "Fixes: Race" and "Fixes: Interpolation") are proven, so their
settings are hidden: commented out where they're defined, each replaced by a constant
at its default, to bring back if a report needs one.
Every flag is on by default. With a flag off the recompiled
function runs,
so a flag can be turned on and off between runs to compare. Each
function has a row in `docs/functions.md`, "Native game code", and every
override in `src/` has a row in `docs/functions.md`
(`sbx_pc/tools/check_function_statuses.py` checks them).

Counted on 2026-11-18: 77 flags and 1,046 overrides in `src/`, batches 1-8
built and played. Most of what was native then was set-ups, resets,
copies, getters, tables and a few hot helpers (`Lights::FindNearest`,
`SceneModel::Update`, `Vehicle::UpdateTrackPositions`); the per-tick logic
(the vehicle step and tires, the collision solve, the race's ticks, UI
movie and font drawing), the heap, file I/O and XACT still ran recompiled.
The tables below are newer than these counts.

`build_screen` has no flag: its functions are the build screen's lists
and draws, none a plain set-up or getter.

What stays recompiled by rule, how stack words and float math are
handled, and where the code goes: `docs/native-code-rules.md`.

## How each one is made

1. For each function, SBX's generated code (`generated/default`) is read
   until it's understood: what object it works on, what each field is,
   what it calls and why. The tools in `tools/native_gen/` help (below).
2. The function is written as plain C++ over typed structs (below; the
   rules are in `docs/native-code-rules.md`): the game's object as a struct
   in `src/game/`, fields named or kept as `unknown_<offset>`, calls to
   recompiled code through `Guest::Call`.
3. Where it calls into a part of the game that's still recompiled (the
   heap, the C runtime's formatters, the save layer), ours calls the
   recompiled function.
4. It's compiled; then tested in play with the flag on and off ("Testing a
   subsystem").

ITC-Recomp's C++ for the same game can be read as a reference for what a
function does (`docs/porting-from-itc.md`, "ITC's native layer"). Nothing
of it is compiled in, and offsets and constants come from SBX's code.

State machines' set-ups are tables: each transition (state, message,
handler, next state) a named entry, added in order by
`game::AddTransitions` (`game_modes.h`), the handlers named guest
addresses; the race machines share `RaceState` and `RaceMessage`.

The tools in `tools/native_gen/` (its README) help with step 2: an
instruction viewer, the registers a function reads, a symbolic runner that
lists a function's stores and calls. Their generators (fill tables,
copies) made the older files; their output isn't committed any more.

`tools/native_gen/difftest` (Linux) runs an override beside the recompiled
function it replaces on random memory with stub callees and compares what
they did. It's optional: play testing is the check, and
difftest is for chasing a difference found in play. It can't run functions
that loop on what they read.

An address that already has an override of SBX's own (a wrapper that
watches, logs or reorders the call) keeps it: our C++ for the function is
in its subsystem's file, declared in `src/hooks/native_calls.h`, and the
wrapper calls it in place of the recompiled function.

## Typed game structs (`src/game/`)

The native game code is ordinary C++ over typed structs in `src/game/`;
`src/hooks/` keeps SBX's own features (the patch loader, custom music,
autosave, the fixes).

`src/game/guest_types.h` is the shared layer:

| Piece | What it is |
|---|---|
| `be<T>` (`u16_be`, `i16_be`, `u32_be`, `i32_be`, `f32_be`) | A big-endian field that reads and writes as a normal value |
| `ptr<T>` | A 4-byte guest pointer field, used like a `T*` |
| `At<T>(address)`, `Element<T>(table, index)`, `AddressOf(p)` | A host pointer from a guest address (0 gives `nullptr`), and back |
| `Guest g(ctx, base)` | `g.Call(sub_X, args...)`, `g.CallAddress`, `g.CallVirtual(object, slot, args...)`: arguments in r3 onward, nothing else touched |
| `ReturnAddress` | The return address callees see, for the calls a hook tells apart by it (custom music, autosave, subtick) |
| `GUEST_SIZE`, `GUEST_OFFSET` | Compile-time checks of a struct's layout |

The structs are in `src/game/*.h` (`math.h` Vector and Matrix,
`std_types.h` String and PtrList, `vehicle.h`, `collision.h`, `menu.h`,
`model.h`, and one header per subsystem converted since, such as
`race_overlays.h`, `scene_points.h` or `car_spec.h`), laid out byte for
byte as the game's, with `unknown_<offset>`
members for what isn't worked out. Each override is a thin adapter: the
flag's test, the registers read into typed pointers, a plain C++ function,
the result in r3. Which constants may be literals, and how `difftest` with
`SBX_IMAGE` set catches a wrong one: `docs/native-code-rules.md`, "Guest
memory and functions".

## The SDK under the game

The recompiled code runs on the ReXGlue SDK (`rexglue-sdk/`, patched from
`patches/rexglue-sdk/`). Native code takes the game off it from the
boundary inward: the game's own functions that call the SDK are made
native, and an SDK piece goes once nothing calls it. Writing Xbox kernel
calls with Xbox behavior (file handles, `KeWaitForSingleObject`, the handle
table, heaps) would be a second SDK, so that isn't done.

**The boundary rule.** While any recompiled function remains, data it
touches stays in guest memory in the Xbox layout (big-endian, 32-bit guest
pointers). So a native function comes in two levels:

1. **Native, guest data**: plain C++ that reads and writes guest memory
   (`src/guest.h`, `src/game/guest_types.h`), called from and calling
   recompiled code through `REX_FUNC` overrides. Every subsystem here is
   at this level.
2. **Native, native data**: real structs and pointers. Possible for a
   struct only when every function touching it is native.

Shared sync objects (a critical section in guest memory locked by both
native and recompiled code) keep one implementation for both, so threads
and sync stay the SDK's until the end. So do guest memory, the threads that
run recompiled code, the image load, `PPCContext` and the function table.
Native code carries its data as literals and arrays; once no recompiled code
reads the image, `default.xex` is no longer needed (the game's `DATA/`
still is). Players' saves must keep loading throughout.

**How an override is written.** One `extern "C" REX_FUNC(sub_XXXXXXXX)` per
function (search `src/` first: only one can exist; `docs/codegen.md`,
"Working with generated code"). The logic is a plain C++ function with
normal arguments; the override only reads the registers, calls it, stores
the results and sets r3. When the caller is made native later, it calls the
plain function directly and the adapter goes, so the `ctx` edge moves up
without rewriting the logic. The flag falls back to the recompiled version
(`__imp__sub_XXXXXXXX`) until that is dead. Checks: play testing, and where
it helps, both versions' results on the same inputs (`difftest`,
`src/debug/frame_state_diff.cpp`).

**What the game uses from the SDK:**

| Area | What | Where |
|---|---|---|
| Logging, settings | The log file: SBX's `SBX_LOG_*` (`src/base/log.h`) write `std::format` lines into the file the SDK names and opens, and the SDK's own lines are forwarded into it (`log_sdk.cpp`). The SDK's own cvars (`fullscreen`, `log_level`, `audio_mute`, `audio_maxqframes`, the input binds), read from `sbx.toml`; SBX's settings are its own (`src/base/settings.h`) | `src/base/` |
| App shell | `rex::ReXApp` (`SbxApp`, `src/sbx_app.h`), the command line, log files, paths | `src/sbx_app.h`, `src/main.cpp` |
| Renderer | The Xenos shader translator built from SDK sources (`sbx_xenos_shaders`), `rex::graphics::RegisterFile` (`src/renderer/state.h`, `passes.cpp`); SDL3 and Vulkan headers from the SDK's `thirdparty/` | `src/renderer/` (`docs/renderer.md`) |
| Graphics boundary | `Vd*` imports | SDK `src/kernel/` |
| Audio | `XAudio*`, `XMA*` imports (the render driver and XMA decoding are SBX's, `docs/audio.md`); SBX's mixer runs on an `XHostThread` | `src/audio/` |
| Input | SDL gamepads and the keyboard (`--mnk_mode`) through the SDK's input system; `XamInput*` | SDK `src/input/` |
| Files, saves | `Nt*File` and friends, `Ob*SymbolicLink`, `XamContent*` through the SDK's VFS and `--game_data_root` | SDK `src/filesystem/`, `src/kernel/` |
| System services | `Xam` UI, user, profile, sessions, voice, notifications, `XMsg*`, `XamLoader*`, `NetDll_*` (online: `docs/online.md`), `Xex*` | SDK `src/kernel/xam/` |
| Pure helpers | `Rtl*` strings, time, fills, `sprintf`, `vswprintf`, `KeQuery*`, `XGet*`, `DbgPrint` | SDK `src/kernel/` |
| Core | Guest memory (a 4 GB mapping plus the physical view), allocators (`NtAllocateVirtualMemory`, `Mm*`, `XamAlloc`), threads and sync (`ExCreateThread`, `Ke*`, `Rtl*CriticalSection`, events, waits, TLS, the handle table), the PCR, the XEX image load, `rex/ppc.h`, the function table | SDK `src/system/`, `src/kernel/`, `include/rex/` |
| Build | `generated/rexglue.cmake`, `patches/rexglue-sdk/`, `rexruntime`, third-party libraries through the SDK (SDL3, fmt, spdlog, glslang, imgui, cli11, tomlplusplus) | CMake, `build.bat`, `build.sh` |

Every game function that calls a kernel import directly, from
`sbx_pc/generated/default` (it prints `<function> <import>`):

```sh
awk '/DEFINE_REX_FUNC\(sub_/ {match($0,/sub_[0-9A-F]+/); f=substr($0,RSTART,RLENGTH)}
     /__imp__[A-Za-z]/ && !/__imp__sub_/ && !/DEFINE_REX_FUNC/ {
       match($0,/__imp__[A-Za-z][A-Za-z0-9_]+/); print f, substr($0,RSTART+7,RLENGTH-7)}' \
  sbx_recomp.*.cpp | sort -u
```

On 2026-11-29: 872 pairs, 431 distinct functions of the 15,962 recompiled.
Overrides in `src/` already replace some callers; check each with a search
before counting it as open. Making one native often means making its close
callers native too (a wrapper and the few functions using its handles): the
unit of work is a subsystem, not a function.

## Subsystems

| Flag | File | What | Notes |
|---|---|---|---|
| `native_menu_sounds` | `src/game/menu_sounds.cpp` | MenuSound::Play `sub_82110318`, Sound::Play `sub_82173710`, SoundOptions::SetEffectsVolume `sub_821B80C8` and SetMusicVolume `sub_821B8198`; the sound manager's calls stay recompiled | Sound::Play's slot call returns to `0x8217374C` |
| `native_data_files` | `src/game/data_file.cpp` | DataFile::GetEntry `sub_82292170` (the containers' entries: light sets, course and car data, the font) |  |
| `native_framework` | `src/game/framework.cpp` (types `src/game/app.h`) | main, RunFramework, App::Run and the run loop (its constructor, ForEachTickHandler, ForEachRequest, ApplyRequest, AddTickHandler, AddListener; TickHandler::Invoke `sub_8209A1C0` through the frame state diff's wrapper), the handler maps (std::map of delegates: constructor, head, nodes, iterators, rotations, Insert, InsertNode, ForEach), the request and message vectors (InsertN, Insert, PushBack, Erase, Clear, Allocate), the framework (constructor, Create, Init, Start, OnTick), its factories (users, save devices, worker pools, frame driver, scene, debug text, app), the frame start, the pool makers, the getters and thunks, DebugText::SetPosition, DebugFont::SetPosition, the framework holder's destructor, the requests' copy_backward. operator new/delete, the services' constructors stay recompiled; DebugText::DebugText is native (its job's result word 0, where the game leaves a frame word); the containers' error paths (too long, too many) run the originals |  |
| `native_car_specs` | `src/game/car_specs.cpp` (types in `src/game/car_spec.h`) | The car parameter tables (assets 72-83): Params::Init, Load and Free, the loads' callbacks and every byte swap, the getters, the aero parts; Car::Refresh `sub_820C47A8` with CopySpec, CopyAeroParts and Tire::InchUp `sub_820C44C8`. The archive, the heap and memcpy stay recompiled | The car struct's settings from +1652 on (engine stage, tires, inch-ups, wheels, aero levels); Car::Refresh and its callees are written from SBX's code. Tire::InchUp subtracts the 0.5 inch of rim width from 175 mm up (not below) |
| `native_menu_helpers` | `src/game/menu_helpers.cpp` | MenuCursor::Update `sub_82184468` and MenuCursor::Pressed `sub_821843C8` (`docs/menus.md`); the action mapper's slots stay recompiled |  |
| `native_race_hud` | `src/game/race_hud.cpp` | RaceHud::RunMovie `sub_82211F50` (which UI movie the race HUD runs by its state); the movies stay recompiled | RivalLogo::Draw `sub_8220F7B0` too, called from subtick's override (`src/hooks/native_calls.h`) |
| `native_data_tables` | `src/game/data_tables.cpp` | The data tables at `[0x826B5980]` (the item records, asset 94, and the 11 tables loaded with them): DataTables::Init and Load, the loads' callbacks and byte swaps (SwapWord `sub_820C9578` included), the lookups | The item records are 3,004 bytes. The swaps swap the integer (the 360's lfs/stfs keeps a signaling NaN's bits) |
| `native_file_layer` | `src/game/file_layer.cpp` | The file classes' constructors and destructors, deleting destructors included (File, AsyncFile, GameFile), GameFile's opens by name, AsyncFile::Detach, Path and GamePath (Path::Build `sub_82579250`, GamePath::SetGame and Set); opening and reading files stay recompiled |  |
| `native_track_zones` | `src/game/track_zones.cpp` | The HUD's route zones: each tick the fixed-size lists, RouteRange's tests, Zone::Update, TrackZones::Update and IsInside; once a race the set-up: TrackZones::Create `sub_8228BB70` (the owner made, the followed racer and its vehicle, Racers::Vehicle `sub_820C94B8`, the 70 zones listed), TrackZones::TrackZones, and the 70 zones' set-ups `sub_82289208`-`sub_8228BA88` as one routine (`SetUpZone`) over one table of every zone's ranges and the sections they take at forks (`kZoneRanges`, read from the set-ups' code and checked against the image) | Racers::Vehicle reads the racers at `[0x826C7D9C]` + 4 x (racer + 717). The set-ups build each range at their original stack place (frame 1184, 1200 or 1216, + 96) because the copy carries the list slots no range fills; those slots (never read) can still differ from the original's with the flag off (the originals' frames leave words there) |
| `native_race_scene` | `src/game/race_scene.cpp` | The race scene at `[0x826C7D7C]`: RaceScene::RaceScene, Create, Destroy, DestroyCars, UnloadScenery, Teardown; RaceLights::InitEntry and SetUp; Glows::SetParams `sub_8228C498` and RaceScene::SetEffectParams `sub_8228C9A8` (through the effects' vtables, so `--bloom` still applies); RaceSceneMachine::OnStart, OnSetUp, OnUpdate, OnDraw, OnEnd, TogglePause and Resume. RaceSceneMachine::Init (the scene made, its 11 transitions from a table; `RaceSceneMachine` is `game_modes.h`'s); RaceScene::LoadScenery, SetUp and Update (the screen objects made, the speed effect each tick); SetUpCars (wrapped by parking_area_wheels.cpp) stays recompiled; Car::TickUpdate is `native_race_update`'s. The scene's cars are `RaceSceneCar` records (its model, its `SceneModelRecord`, its pool 7 slot) in `race_scene.h` |  |
| `native_shader_objects` | `src/game/shader_objects.cpp` | The graphics library's shader objects: ShaderFile::Parse, the vertex and pixel shaders' Init, CopyHeader and Create, Mesh::LoadShaders `sub_8257A620`, Shaders::OnPairLoaded `sub_820A08B8`; the allocations, XMemCpy and memcpy stay recompiled | The object's size test masks 0x7F; VertexShader::Init's fetch words at +68 and constants at +196; the vertex microcode XMemAlloc'd 0xA5800000 with a 0x0BADF00D word after each microcode; the loaders' vertex microcode copied with XMemCpy and AllocPhysicalEx'd with flags 4 |
| `native_screen_objects` | `src/game/screen_objects.cpp` | The race's screen object: SetSpeed `sub_8212E928` (every tick), Start and Stop, Release, the destructor (Start, Stop and SetSpeed are plain functions in `screen_objects.h`, with the object's type). Its UvMap and UvColumn trees (the game's std::map, on its heap) and the rings' set-up stay recompiled | The strength at +52, the UvMap at +76096; SetSpeed calls `sub_8212E440` with 0.0 when the object is running and goes on |
| `native_scene_models` | `src/game/scene_models.cpp` | The scene models: ScenePools::SetUpB and the car scene's pools' set-ups (car model, parts, cockpit, interior, lights, traffic body), SceneModel::SetUp (its engine sounds), Build and ApplyRecord, the records' defaults and copies, the parts' links, the accessories' getter, the sound loads' callback, SceneModel::Update `sub_820D9E48` (every frame), the Apply steps, the first set's part loads (CarParts::Load and both sets, the lights' asset, TrafficCar::Load) and their callbacks. memcpy, the first set's pools, the wheels' set-up and the loads' polls stay recompiled | CarRecord::Copy's memcpy is 44 bytes; SceneModel::Update tests the scene's +5000; SceneModel::SetUp's engine sound variant for parts word 11 of 3 or 4 is 1 (no tail call) |
| `native_save_data` | `src/game/save_data.cpp` | The save data's defaults (stats, progress, options, control maps, course records), a slot's create and delete, the two-player block, a course record's look-up, the boot objects' teardown, the players' controllers, MenuList::Init `sub_82209868`, TitleScreen::ResetPlayer. SaveData::NewGame `sub_82113FB0` too, called from `unlock_cut_cars`' override (`src/hooks/native_calls.h`) | ControlMap::SetDefault's 15 buttons; the two-player block is 240,100 bytes (two parts of 119,908) |
| `native_accessories` | `src/game/accessories.cpp` | The interior accessories' set at `[0x826B51F0]` (create, scale, acquire, release), the accessory's constructor and destructor, the skeleton's destructor, and the 36-byte AccessoryFile (its load and callback). The archive, the entries' own constructors and destructors, the skeleton base's construction stays recompiled. The entries (New, Destroy, OnLoaded), Accessory::Finish, SetAnchor, BindSkin, RecordEntry, SetTexture, Draw, Step, Matrix::FromScaleRotationTranslation, the skeleton's constructor, SetUp, Move and WaitForStep, the deleting destructors. the skeleton's Reset, node and bone matrices, Swing, SwingNode and Update, the skin matrices and their pool, DrawShapes and DrawShape. The skeleton's Step (its job set up and run; the job's queue word 0). |  |
| `native_strings_and_font` | `src/game/strings_and_font.cpp` | The string table at `[0x826B5914]` (Init, Release, the load checks, Strings::Get, a text's pages), a string with its arguments (Strings::FormatV `sub_8210AAC0`, Format, FormatGrouped), the font at `[0x826B58E0]`: Text::Init, Load and Draw, Font::Init, Load, Draw, SetParams, the layout (TextWidth, LineWidth, LineX, LineY, LineGlyphs) and the glyphs' vertices (CountGlyphs, BuildVertices `sub_82109BD0`, AddGlyph, ClipGlyph, OutCode), XPR::Release. Font::Font and its shaders, Font::DrawPass, the turned text's rotation and swprintf stay recompiled | The table is 2,256 bytes with its counts at +2188; the font is 8,400 bytes: its spacings at +8256/+8260, colors at +8336, shaders from +8368; FormatV's frame is 2,752 bytes (Format's 2,736) with its 2,048-byte text cleared once at the start and before 0xFFD7, 0xFFD3 and 0xFFD2 |
| `native_screen_constructors` | `src/game/screen_constructors.cpp` | 35 of the front end's screen constructors (panels, groups, node tables, list and node screens, the type 6 and 7 screens' sets). Six stay recompiled: the two panel screens (they allocate and test a member), the two list screens and PanelSet (they store through a pointer they load or get), ColorListScreen (it copies a word it loads) |  |
| `native_game_modes` | `src/game/game_modes.cpp` (types `src/game/game_modes.h`) | The modes' state machines (Equals, IndexOf, Add, Find, Handle, Transition::Assign/Make, the constructor), GameMessages::Dispatch and Modes::Tick (through subtick's wrappers, `src/hooks/native_calls.h`), Mode::Create, the modes' constructors and destructors (race, types 6, 7 and 8, the base), RaceMode::Init, the race mode's member's constructor and destructor, Buffer28, the race overlays' flags. RaceOverlaysMachine::Init (its 33 transitions), StateTable::Add for the set-ups' tables (`game::AddTransitions`); the race mode's world is `RaceWorldMachine`. The other modes' constructors and the course set-up's and two more machines' set-ups stay recompiled |  |
| `native_collision` | `src/game/collision.cpp` | The collision shapes and the pair solver: the box shape's set-up from two corners, its placement by a matrix, copies, clone and delete, getters and edge tables, the shapes' and queries' constructors, the shape record's set-up, placement (every tick), motion, bounds and translate; the box-box test (the cached separating face, the boxes in each other's unit box, their outcodes and corners), the impacts (corners crossing faces), the push-outs (corners, then edges), a contact's set and flip; the pair's next check time, its solve and response (every tick for each pair the world looks at). The matrix math (the vector library is `native_matrix_math`'s, called directly), memcpy, operator new and delete, the car physics' functions the response calls (CollisionObject::Translate, AccumulateForce, AddContact, RigidBody::ContactImpulseWith) and the two helpers that never ran in play (`sub_820BDF10`, `sub_820BC6E0`) stay recompiled; a pair with a fixed body meeting an impulse runs the recompiled solver all the way down (ContactImpulseWith reads its stack's leftovers then) | Three of the getters are shared by the linker with other classes (the same constant or field); the box's float copies keep the bits (the recompiled lfs/stfs quiet a signaling NaN on x86) |
| `native_car_physics` | `src/game/car_physics.cpp`, `vehicle_setup.cpp`, `rigid_body.cpp`, `collision_world.cpp`, `vehicle_step.cpp` (types in `src/game/physics.h`) | The whole car physics but a few steps. Set-ups and accessors (`car_physics.cpp`): the car data's, vehicle's, rigid bodies' and collision objects' constructors and resets, the collision surfaces' values, the vehicle's input setters and ramps, the wheels' surface values, the wheel records' copies, the rigid body's setters. The car data from a car and the vehicle's set-ups (`vehicle_setup.cpp`): Vehicle::SetupFromCar (the spec's numbers, each axle's tire, the tuning parts, the settings screen's offsets, the units converted and the numbers derived: the wheels' set-ups, center of mass, inertia, suspensions), Reset, SetUpPhysics, ResetPhysics, DestroyPhysics, SetUpGearing, SyncFromBody (twice a step). The rigid body (`rigid_body.cpp`): its reset, position, orientation and origin, its velocities from the momenta, the contact, pair and friction impulses, the effective mass, ApplyImpulses and Integrate. The collision world (`collision_world.cpp`): Setup, Create, Reset, Destroy, the query capacity; its objects (Init, AddObject, RemoveObject, ResetTransform, Translate, AccumulateForce, AddContact, the deleting destructor), their pairs, and each tick's Update (SolvePairs, CollideAll, Collide, the hits' Merge and Respond). The step (`vehicle_step.cpp`): Vehicle::PhysicsStep and 39 of its parts (BeginStep, the ground probe, the suspension, the tires and the magic formula, the brakes and ABS, traction control, the gearbox and ShiftGears, the steering's limits, inputs and feedback, the wheels' axes, the rest check, the engine, turbo and backfire, the torque split, the drivetrain and axles, UpdateAero, ApplyForces, UpdateTireWear, TurnWheels, Unflip), every part, the rigid body's functions and SyncFromBody called as our C++. Matrix::MultiplyTranslation too. Stay recompiled: SinCos (`sub_820B0CF8`), the matrix and quaternion math (the vector library is `native_matrix_math`'s, called directly), the C runtime's math, memset, memcpy, operator new and delete | The collision surface D's setter writes another default slot than its getter reads (as the original). RigidBody::ContactImpulseWith with a fixed body runs the original (it reads the body's angular term from stack leftovers), and every override here runs the original while `native_collision`'s CollisionPair::Solve runs the recompiled solver for such a pair. Four-wheel drive's mode 2 runs the recompiled torque split and with it the recompiled step (`sub_820B0228` reads f10 as its caller leaves it). A car with a tuning level past its table is set up by the original. The game's 0.0002 and 0.4 are a bit off those values, kept as they are. CollisionWorld::Create with a caller's buffer (never in play) runs the original |
| `native_vehicle` | `src/game/vehicle.cpp` | The vehicles every tick: Vehicle::Tick `sub_820C2E40` (the input, the two physics steps and the route positions after each, the status), Vehicle::ApplyInput `sub_820BFB68` (steering by the input's kind, the pedals ramped or by their curves, the handbrake, reverse, gear requests, nitrous), VehicleStatus::Update `sub_820C2208` (the place against the route, the wrong way flag, the distance, the engine's temperatures and power, the brakes' and oil's fade), RoutePosition::Step; placing a vehicle on the route (PlaceOnRoute, its frame from the road on the vector unit); the set-up for a car (SetUp, ResetForCar), VehicleStatus::Reset, PowerCurve::FromEngine, FromEngineStage, Build (from the engine's numbers or a stage's) and ShiftPeak, Vehicle::SetUpSurfaceGrip, Vehicle::SlipWheelValue (the tires' sounds), LinkTrackPositions, the nearest human car, the vehicles' block made and freed; construction, refresh, removal, UpdateTrackPositions, TrackPosition::Copy, the teardown, Matrix::FromRows, CameraCurve::Load. The physics step, the route positions' update, the set-ups' callees (SetupFromCar, SetUpPhysics, ResetPhysics) stay recompiled; the vector library (`native_matrix_math`) is called directly; ShiftPeak with more than 32 points, PlaceOnRoute with an offset across the road, SetUp with a nitrous level past 6 and NearestHumanVehicle past its table run the originals |  |
| `native_race_states` | `src/game/race_states.cpp`, `race_progress.cpp`, `race_end.cpp` (types in `src/game/race_states.h`) | The race mode's state machine (states 3 to 37): every handler and tick but the free run's link tick: the world loaded, the stage set up (SetUpStage: the progress's checks, route, slots, results, SP by record and the career's carried SP, the items listed) and its loads, the rolling and standing starts (the racers near, close and still, the AI settled, the racers put back), the countdown, the free run's links (LinkTick), the race tick (RaceTick, every tick: each racer's FollowRoute, CountTime, CheckLap, CountHits, CheckFinish, Damage, then DrainSp, CheckItem, Rank), the stage's and race's end, after the race and the menu (NextMessage), replays, quitting, the free run's start, the demo, the next stage's rivals. The progress (`race_progress.cpp`): Create, Reset, SetChecks, ReleaseRacers, StartRoute and RouteDistance (the course route's path and lengths), the time words (Time::Add, Sub, Clamp), the route's section tests (Before, Beside, Join, RoutePosition::NotAfter, MapToSection). What a race's end keeps (`race_end.cpp`): OnRaceEnd, the course record (CourseEntry::Clear, CourseRecord::Link, Unlink, Insert, Place, Add, CourseRecords::Save). RaceMode::ModeAfterRace `sub_8214F490` (the mode after the race; the endings through the boot mode), Career::UpdateLocation `sub_821115C0`, Replay::Keep (replay_snapshots.cpp's, called directly). RaceStates::Init `sub_821677B8` is native too (its 87 transitions from a table), and Race::SetUpRival is called directly (race_setup.cpp's). The race states' messages are `game::RaceMessage` (`game_modes.h`; `RaceStates` moved there too). Stay recompiled: RaceStates::CarsLoaded `sub_821610C0` is native (the stage loads call it directly), and the callees outside the area (the fades, the loading screen, the AI drivers, the replay, the racers' manager, the achievements, memcpy). Two-player standing starts run the original StandingStartTick (its system link messages carry stack words it never writes), and SetUpStage, NextStageTick, RacersClose and LinkTick run their originals without a player's record (or car) (they read address 8 or stack leftovers then) | The time words' clamp is 0 to 99:59.999 (0x820068BC, 0x820068C0); a hard hit is at 230.0 (0x8200974C, against the vehicle's +6160); the SP drain is (gap - 50) x 28 x 0.00667 + 4 (0x82009788, 0x820084D0, 0x820021B8); the tick's length is read at 0x82609304 |
| `native_material_passes` | `src/game/material_passes.cpp` | The part models' materials: counts and records, the alpha setters, the paint table's lookups, the two block-set tests. The paints, palette, textures and culling stay recompiled |  |
| `native_replay_snapshots` | `src/game/replay_snapshots.cpp` | The race snapshots: the bodies' states, the cars' parts and members, the track positions, the collision objects (Member4080), each vehicle's record (Record5232), the race snapshot (the racers' manager's entries and counts, then the records: Save, Copy, Destroy), RaceReplay::SaveStart, SaveEnd, RestoreStart and RestoreEnd, the input recordings' and the replay's destroys. Member1136::Copy and Replay::Keep (what the replay keeps of a race when it ends: `Replay`, `ReplayRacer`) |  |
| `native_ui_movies` | `src/game/ui_movies.cpp`, `ui_movie_draw.cpp`, `ui_movie_nodes.cpp`, `ui_movie_text.cpp` | The UI movies: file lookups and load fix-ups, UiMovie::Update and ApplyTrack (through subtick's overrides, `src/hooks/native_calls.h`), the drawing (transforms, pictures, primitives, nodes, the text queue, key curves), nodes, textures, text items, animation lists and times, the text setters, play/move/loop/finish, the movie table, open, load and unload. The named animations' set-up (`sub_8211D3D0`, `sub_8211E538`; their std::string temporaries on a cleared frame). Left recompiled: the ticker's step and offset (subtick's) |  |
| `native_data_load` | `src/game/data_load.cpp` | The boot data's set-up and unload: BootData::Load, CreateObjects and Unload, the race data's, input recordings' and replay's creates and their records' constructors, the defaults' bit sets (Defaults::Init `sub_820CCB60` with Bits224 and Bits480), the two boot movie lists' loads and frees, Text::Unload | Defaults::Init's sets written as the ranges it leaves |
| `native_race_sounds` | `src/game/race_sounds.cpp` | The race sounds' handlers (the listener, the countdowns, the rolling start, the next stage, an abort, leaving after the race) and two of the cars' sound steps. The sounds' ticks, the music's pick and the cars' updates stay recompiled |  |
| `native_race_screens` | `src/game/race_screens.cpp` | The race screens' page steps, the menu lists' selection and entries, the pause and after-race menus' answers, the race dialog's answer and destroy, the results screens' creates and starts. The screens' ticks, draws and transitions stay recompiled |  |
| `native_race_hud_object` | `src/game/race_hud_object.cpp` | The race HUD object: its gauges, gear, boost, player, warning, draw, item, touching test and teardown, the movies' starts and runs, PowInt. The UI movies, the HUD's set-up and its racers' ticks stay recompiled; RaceHud::RunMovie is `native_race_hud`'s |  |
| `native_course_scenery` | `src/game/course_scenery.cpp` (types in `src/game/course_scenery.h`) | The course scenery: the manager's create, set-up, start, load check, unload and destroy; its object pools; the streaming lists; Scenery::Update with CollectAreas, CollectModels and LimitLargeModels (every update); the draws (each pass): Scenery::Draw (through the frame state diff's wrapper), DrawArea, DrawSetLists, RecordHeadlightProjectors; the course set's, areas' lights' and area models' constructors, loads, callbacks, parses and resets; the texture animations (every frame). TextureAnimations::Advance is subtick's |  |
| `native_nearest_lights` | `src/game/lights.cpp` (types in `src/game/lights.h`, containers in `src/game/data_file.h`) | Lights::FindNearest `sub_820F3FF8`: the course lights nearest a point and within a cone, for the car models' lighting; the tests four lights at a time (SSE), the merge and sort one by one as the original | The w written is the float at `0x82000A20` |
| `native_scene_loaders` | `src/game/scene_loaders.cpp` (types in `src/game/scene_loads.h`) | The scene pools: their nodes, the first set's make, create and release; the seven pool objects' constructors, destructors, resets and releases; the car model's reset; the cockpit's, interior's and traffic car's file callbacks; the cockpit's and traffic car's texture binds; their loads' constructors, destructors and resets; the load checks; the parts' walks; CarParts::Part and SlotOf; ModelPoint::Find; an XPR's records by name. The loads themselves stay recompiled. `--log_scene_loaders` logs each distinct call (on or off, to compare runs) |  |
| `native_scene` | `src/game/scene.cpp` | The scene set-up's, scene assets' and car scene's constructors, the assets' destructor and release, the lists' destructor and DeleteAll, the pages freed in a range; the car scene's StartTeardown, Update (`hooks::NativeScene_CarSceneUpdate`, from frame_state_diff.cpp's wrapper), destructor, GetTga and SetInteriorWord; the first pool set's StartTeardownA, DestroyA and UpdateA; DestroyB; CarScene::Create. The loads (LoadAssets, OnFileLoaded, LoadsDone), InitLighting (the car scene's `CarSceneLighting`), SceneAssets::Reset and the part model's brightening (`sub_820D16B0`); XPR::Create and cos stay recompiled. The car scene is one type: `CarScene` (scene.h; load_poll.h's `CarSceneState` folded in) |  |
| `native_second_set` | `src/game/second_set.cpp` | The scene parts' point records: the constructors and destructors for the car body's parts, the cockpit, the interior, the lights, the traffic cars and the wheels, the scene objects' resets, the finds, a point record's node and shape names, the models' stream getters, Morph::Run. The groups' defaults, the searches, the draws, the morph's blend and the parts' releases stay recompiled |  |
| `native_load_poll` | `src/game/load_poll.cpp` (types in `src/game/load_poll.h`) | SceneModel::PollLoad and its finishers (the car model's check, the parts' build and selected texture, the interior with its dials and gauges, the cockpit, the lights, the traffic body, the wheels and their points), the palettes, the parts' vinyl textures, the paints (body and wheels, down to the first set's objects), the light kit's and lights' records, the gauges' table. Wheels::BindTextures and Wheels::ApplyPalette stay recompiled (they pass stack words they never write) | The scene model's flags at +5028 to +5104 |
| `native_car_makers` | `src/game/car_makers.cpp` (types in `src/game/car_makers.h`) | A garage car's reset, the garage cars' static set-up; the garage stage's car (SetCar, SetCarClass, FitCar, ShowCarById, ReloadModel, the record's copy and re-applies); SceneModelRecord::FromCar `sub_82159880` with its paint, wheels, interior choices, parts, decals and part order; CarModels::BlockOf; the tuning screen's car data (CarData::FromGarageCar); the stand's busy marker; the rival list screen's update `sub_8219F8A0` (its transitions stay recompiled) | The save's garage cars are 1,964 bytes; SetBytes' fields, SetPaint's wheel colors, FromCar's car offsets (from +1652), its five interior choices and its body kit table (0x82009318) are worked out from SBX's code; the rival list's globals are `0x826C7EE4` and `0x826C7EF0` |
| `native_texture_compression` | `src/game/texture_compression.cpp` | The blitter's constructor and the image codec's destructor. The encoders stay recompiled |  |
| `native_save_interface` | `src/game/save_interface.cpp` | The save interface's calls into the save devices (set-up, queries, save, load and delete requests), the save devices' constructor, getters and requests, the slot state handlers and their waits, the devices' teardown and the slots' buffers, the signed-in users, the save layer (SaveSlots, GameData::Find, the save buffers, the replays' list, entries, count, sort, save, load, delete and new numbers), PlayTime::Update and Add, the devices' root name. SaveGame::Write `sub_8228CEE8` too, called from autosave's override (`src/hooks/native_calls.h`). The content and file calls and the save and load steps stay recompiled | The replay buffer is 1,334,880 bytes and the game data's 129,200 |
| `native_std_list` | `src/game/std_list.cpp` | The C++ library's list of pointers: a node allocated, a list made, insert, erase, PtrList::Remove `sub_82099548`. operator new and delete stay recompiled; the error paths (a count or size too big, a bad iterator) run the recompiled functions |  |
| `native_std_string` | `src/game/std_string.cpp` | The C++ library's string: its storage (tidy, a new block, grow), assign, append, the constructors; String::Find and String::ReplaceAll. operator new and delete, memcpy_s, erase, replace and the wildcard search stay recompiled |  |
| `native_c_runtime` | `src/game/c_runtime.cpp` | The array constructor and destructor loops, wcslen, wcscmp, the ASCII case-blind compare, rand. The heap, the formatters, the parsers, the math kernels and the copies stay recompiled |  |
| `native_action_mappers` | `src/game/action_mappers.cpp` (types in `src/game/input.h`) | The input clients and their list, the four action mappers' set-up (ActionMappers::Init and Configure, the mapper's constructor, Bind, BindAll), their update every tick (ActionMappers::Update and ActionMapper::Update from subtick's wrappers, `hooks::NativeActionMappers_Update` and `_MapperUpdate`; the analog stage, curves, hysteresis, repeats), the setters and the read slots (held, pressed, fired, raw). And the digital stage, ActionMapper::Words (its words' bits 30 and 31, no action's, 0) |  |
| `native_ai_drivers` | `src/game/ai_drivers.cpp` (types in `src/game/ai_drivers.h`) | The AI drivers whole: each computer racer's tick (AiDrivers::UpdateAll: reading its car, the other racers' gaps and reactions), its path along the route (AiPath::Update: entries dropped and added by lane or by branch, the room left by the corners and the other cars, the line through the corners), its target speed by its state and the corners, its steering and pedals into the car's input (AiDriver::DriveCar), the states' set-ups (follow, hold off, race, let by, ranked starts), the skills and their timed triggers, RaceTime::FromTicks, and the set-ups and resets. Every function of the AI drivers is native (E10 added Stop, Resume, ResetControl, StopAndClear, the steering of corner kinds 2 and 3 with its helpers SteerToCornerEntry, SteerTowardApex and LimitInCorner, state 6's limit, the same-direction corner joins and the skill triggers' two measures); the C runtime's atan2, sin and cos stay recompiled |  |
| `native_app_start_up` | `src/game/app_start_up.cpp` | App::App, App::StartUp, ShutDownServices, ShutDown, the scene target (constructor, Create, Tiling::LargestTile), the app's interface getters and thunks, the app's globals' setters, the app camera entry's constructor, the services' shut-downs (the network's handles, the graphics objects, ActionMappers::ShutDown and ClientList::UnbindAll, SceneTarget::Destroy and its destructor, the globals' clears). Billboards::Init (stack arguments to D3DXCompileShader), CreateVertexDeclaration the XHV voice library and CameraPasses::ShutDown (an endless loop as compiled) stay recompiled |  |
| `native_app_states` | `src/game/app_states.cpp` | App::Update (Start/Back toggle, the handler maps, messages, requests), App::Start, IsRunning, RunHandler, RunListener, DeliverMessage, OnRunLoopEvent, ApplyRequest, ForEachMessage, ForEachRequest, the Add*Handler requests, SendMessage; the state stack (AppStates constructor, Create, AddLayer, IsEmpty, OnUpdate, OnUpdateToggled, OnMessage), the state layers (constructors, Push, ApplyOp, ApplyOps, Update, UpdateToggled, OnToggleOn/Off, AddChild, IsEmpty, the children's functors, the interface thunks), the operation queue (OpList, List::Clear, PtrList::ForEach), Delegate::Clone. A layer's pop and replace (ApplyOp 1 and 3), the step and teardown walks (messages 1, 5, 6) stay recompiled |  |
| `native_archive` | `src/game/archive.cpp` (types in `src/game/archive.h`, UCL in `src/game/ucl.cpp`) | The whole archive: Archive::Init (TOCs sized from and read from the `.TOC` files on the host; called from the patch loader's wrapper) and Shutdown, the TOC lookups, Archive::Load, the request queue (queue, cancel, cancel all, length, wait for idle), its list, Archive::FindLooseFile's walk (from the patch loader's wrapper), Ucl::Unpack, and the loader thread (queue order; the next `.DAT` read runs on a host thread into host buffers while the current request is unpacked and its callback runs; loose files through the game's read; UCL natively; decided once at boot). The shared load buffer's size is `--archive_shared_buffer_kb` (restart only). `--log_archive` logs each load. Also the list's DeleteNodes, Clear and destructors (plain and deleting; the request queue's and a slot's), the node's destructor, Semaphore::~Semaphore, the archive's six exit handlers, the loader thread's functor (ThreadCall::Invoke, Clone) |  |
| `native_boot_mode` | `src/game/boot_mode.cpp` | The boot mode: Boot::StartMovie, EndMovie, WaitForMovie (through title_screen.cpp's wrapper), BootMode::Init, NextMode, the +32 interface's slots, Mode::NextModeThunk, ModeDelegate::Invoke, ScreenMachine::ScreenMachine. BootMachine::Init (its three transitions from a table) |  |
| `native_c_runtime` (more) | `src/game/c_runtime.cpp` | 9 more of its set-ups, setters and getters |  |
| `native_camera_modes` | `src/game/camera_modes.cpp` (+ `camera_modes.h`) | The race camera's modes: the chase camera (Place, Follow, Update, its constructor), the hood camera (update, constructor), the race-start camera (its shots, update, constructor), the TV cameras' constructor and tracking, the scripted camera (Update, Step, the shots' Init and Step, the pad's next/previous), the cameras' target (CameraTarget::Track) and lens (ZoomFromFov), Quat::Rotate, Matrix::FromQuat and FromRows3, the camera director's state handlers, the camera paths (load, request, fix-up, Key::Value/Vec3, Hermite::Basis, RoutePoint) and route ranges, the camera animations (parse, find, evaluate, matrix, the eased blend, duration, load, free), the modes' lists, the rival logo's constructor, Open, Play and Close, its texture's XPR holder (InitXpr, ReleaseXpr, LoadXpr, its load callback, the movie texture records), CameraPath::Evaluate, TrackRoute::SliceFraction, the garage stage's camera (GarageCamera::Update) and the parking area's view (CourseView::Draw, through per_frame_logic.cpp's wrapper). TrackRoute::SplinePoint `sub_820AB658` (the route's Catmull-Rom spline and frame; its basis built once through the recompiled Matrix::FromValues), Curve::Evaluate `sub_820AC018`, TvCamera::Step `sub_821542E0` (every tick of the TV cameras), CameraDirector::InitStates (its 34 transitions from a table), CameraAnims::OnLoaded, the scripted camera's start (ScriptedCamera::Start, Cutscene::Cutscene: the cutscenes' scripts as a table of shots and fade cues, the rival logo per animation). The three-lane dot product is read from its x lane (lane 3), as the game reads it. |
| `native_cameras` | `src/game/cameras.cpp` (types in `src/game/race_camera.h`) | The cameras: the graphics library's camera class (Camera::Camera, SetViewportSize, Update), the 21 camera passes (CameraPasses::Init, InitPasses, Mode, SetMode, RenderTarget, MakeRenderTarget, EnableForView, RecordBegins, RecordEnds; CameraPass::Init, SetUpSurfaces, ReleaseSurfaces, Enable, Disable, SetZoom, Update, RecordViewport, RecordBegin, RecordEnd; RecordClear), the app's camera (AppCamera::AppCamera, AppCamera::Camera::Camera, AppCameraList and its word vector's Clear, Erase, PushBack, Insert and InsertN), the cube map's face as a surface (CubeTexture::GetCubeMapSurface), and the viewports (Viewports::Init and Release, Viewport::Init, SetZoom, Set, LookAt, Update, UpdateEntries). RecordBegins, RecordEnds, EnableForView and Disable keep the frame state diff's wrappers and CameraPass::Update subtick's (`src/hooks/native_calls.h`). The matrix math, sin/cos, tan and atan, the command list, the device's textures and surfaces, the device lock, VirtualAlloc, memset, atexit, and operator new stay recompiled |  |
| `native_race_camera` | `src/game/race_camera.cpp` (types in `src/game/race_camera.h`) | The race camera: RaceCamera::SetMode, Update, Start, Restore and ResetRolls, the cockpit camera (its start and update, reading the per-car cockpit points), CameraPass::SetFromViewport, Viewport::SetRoll and SetNearClip. SetMode and Update are called from subtick's overrides (`src/hooks/native_calls.h`). The chase, hood, TV and scripted cameras' own updates, Viewport::Update and the matrix building stay recompiled |  |
| `native_car_models` | `src/game/car_models.cpp` (types in `src/game/car_models.h`) | The car models' loads: the load slots (reset, load, shared load, release), the deferred releases, the car scene's set-up (its pools' objects made), the car model's sets a and b, the node files' and bodies' arrival (the node matrices and points, the body textures, the plate's call, the interior texture names), decals, exterior load, decal reload, release and decal callback, the vinyl sheet's corner, Texture::Create and Free, the interior's, cockpit's (set c), wheels' and second-set wheels' loads, the TGA reader (CreateImage, the reader, ParseHeader, Decode, DecodeRle, ToARGB), the team emblem, the plate's image lookup and CopyRect. CarModel::MakePlate and the vinyl drawing and compression stay recompiled | The asset ids: sets a 892/890, b 11062/11060, c 19927/19925; decals + 162, + 188, + 382; tires 581/583, calipers 886; emblems 167-187. The plate-image test reads the car model's +3720; CopyRect's target pitch is r6's high word; CarScene::SetUp keeps r5 at +4996; the plate's by-value struct is 44 bytes (the part order) |
| `native_car_sounds` | `src/game/car_sounds.cpp` | 7 of the car sounds' set-ups, resets, small setters, copies and getters (`docs/functions.md` lists them). The rest stays recompiled |  |
| `native_career` | `src/game/career.cpp` | 5 of the career' set-ups, resets, small setters, copies and getters (`docs/functions.md` lists them). The rest stays recompiled |  |
| `native_collision` (more) | `src/game/collision.cpp` | 1 more of its set-ups, setters and getters |  |
| `native_front_end_car_draw` | `src/game/front_end_car_draw.cpp` | 2 of the front end car draw' set-ups, resets, small setters, copies and getters (`docs/functions.md` lists them). The rest stays recompiled |  |
| `native_input` | `src/game/input.cpp` (types in `src/game/input.h`) | The input layer: Input::Create and the input manager's constructor (its handlers given to the dispatcher), its getters, Input::Update (from subtick's wrapper, `hooks::NativeInput_Update`), PhysicalPad::Read over XInput (XInputGetState, GetCapabilities, SetState), the input processors' update (sticks' dead zones and directions with the vector unit's normalize, buttons and repeats), Assign, the button tests, the constructors and the pads' values. LogicalPad::Build and Bind, InputManager::AddListener (the last listener reset, the new one added with PtrList::Insert and given the pad's processor's state) and RemoveListener `sub_82099658`, the processors' AnyPressed, AllHeld and Reset and the pads' motors (Tick, Speed) too: nothing of the input layer stays recompiled |  |
| `native_location_screen` | `src/game/location_screen.cpp` | 1 of the location screen' set-ups, resets, small setters, copies and getters (`docs/functions.md` lists them). The rest stays recompiled |  |
| `native_matrix_math` | `src/game/matrix_math.cpp` | 7 of the matrix math' set-ups, resets, small setters, copies and getters (`docs/functions.md` lists them); the vector library `sub_82290FD0` to `sub_82292048` (27: sqrtf, the matrix's translation, rotate and point transform, add, subtract, scales, cross and dot products, length, normalize, direction, lerp), game/math.h `game::vec`, in the game's float order (fused steps as one rounding, the dot on the vector unit with flush to zero), called directly by the native physics, collision, vehicle and race files (each call in the scalar unit's mode, as the overrides set it). The other math kernels (matrix multiply, inverse, quaternions, rotations) stay recompiled |  |
| `native_mode_tick` | `src/game/mode_tick.cpp` | ScreenFades::Init, FadeIn, FadeOut; ActionMappers::SetBlocked; Billboards::FlipRing; SignInWatch::OnModeChange; Players::SignedInSlot; Modes::SetSceneTargetMode and SetChecks; Presence::SetForMode; ColorRect::Record; lstrcmpA. ScreenFades::Update and RecordScissor, SignInWatch::CheckIdle and Update, ColorRect::RecordFlat, CompareStringA and Music::Play (wrapped by custom_music.cpp) stay recompiled |  |
| `native_model_animation` | `src/game/model_animation.cpp` (types in `src/game/model_animation.h`) | 33 of the models' animation functions: the track sets' set-ups, frees, sampling and stepping, the skeleton's construction, frees, node values and channel animation (with CursorCurve::Sample), the cursors, the primitive drawer's constructor, Init (its shader compiles answered by SBX's stored shaders), SetShaders and Draw. Model::Animate's C++ (`hooks::NativeModelAnimation_Animate`) is there for SBX's wrapper in `src/subtick/per_frame_logic.cpp` to call. Curve::Sample and Key::Interpolate stay recompiled |  |
| `native_models` | `src/game/models.cpp` (types in `src/game/model.h` and `src/game/model_animation.h`) | 48 of the models' functions: Model::Load (its weights rounded as the game rounds them) and Mesh::Parse, the models' and part models' constructors, destructors and releases, the XPR lists (`std::vector` of XPR pointers: reserve, assign, insert, clear, at, Get), the materials' lookups, XPR::Release and FindTexture, the resources' and textures' relocation, the vertex declarations and shared shaders, Shaders::LoadAll and LoadPair, the skeleton's set-up, bind, pose reset, local matrices and node matrices, Model::RecordShape and Model::RecordMaterials (each frame, into the command list), and the memory blocks (AllocPhysical, the put-off frees and their list). Calls into `native_model_animation`'s functions are guest calls | Mesh::Parse sets no fetch-word bits on the buffers; its XPR list is the texture provider |
| `native_post_effects` | `src/game/post_effect_objects.cpp` | 4 of the post effects' set-ups, resets, small setters, copies and getters (`docs/functions.md` lists them). The rest stays recompiled |  |
| `native_race_event` | `src/game/race_event.cpp` (types in `src/game/race_event.h`; the items' unlock block and conditions in `src/game/data_tables.h`) | The race event (the career race's opponents): all of EventCondition's tests, the car's (kinds 31 to 38, 40 to 60 and 63: the garage's selected car in the front end, else the race's first racer's car) among them, Met and State, the unlocks' states, Items::Beaten and Available, the event's pools, groups and list (Make, Init, Alloc, Free, Destroy, Trim, the copies, the sorts and promotions, Refresh, UpdateLocation), the racers found and the unlocked opponents and section rival placed, and the getters (`docs/functions.md` lists them) |  |
| `native_race_loading` | `src/game/race_loading.cpp` | The course set-up's Begin, OnCourseReady, Start, WaitCourse, WaitDraw, Restart, EndTick; LoadingScreen::Run and Finish; UiMovie::SetFrames; the system request's check, answer and `sub_82290810`; the race mode's reset, resume and leave (its +32 slots) and RaceMode::NextMode; CourseSetup::Init (its rules as a table). LoadingScreen::Show (tier 3) stays recompiled; the race mode's next-mode pick `sub_8214F490` is `race_end.cpp`'s (`native_race_states`) |  |
| `native_race_overlays` | `src/game/race_overlays.cpp` | The race overlays' objects: the sprites', smoke's, particles' and sparks' constructors, resets and destructors, their small setters, the overlay views' getters. The updates and recordings stay recompiled |  |
| `native_race_setup` | `src/game/race_setup.cpp` (types in `src/game/race_setup.h`) | The race set-up's records: the racers' car records cleared (settings, decals, options, the tuning reset), their decals from a build, the racers' records added (Racers::Add, Race::AddRacer), the stages (reset, clear, a stage and its racers added, their routes), the routes' ends, the course routes' table (CourseRoutes::Get, as C++ data), the race data's entries and the race data reset, the running mean, the packed time, a rival's location and the stats' mode counts, Decal::SetScaleX, Stages::SetWord4, RaceData::RivalCourse, the start positions (Race::StartPosition, Racers::SetStart, Race::PlaceRacers). Car::SetModel `sub_820CD648` (stock settings and a random license plate) and Car::FromBuild `sub_820CDA98` (a car from a `CarBuild`); the race's set-up, Race::SetUp `sub_82115F18` (the player's car from the garage, the rolling start's car, a rival's or the event's racers, the day's route bits, the counts) and Race::SetUpRival `sub_82112F00` (the rival's stage by its race kind; called directly by the race states). The records made on the stack (SetUp's, SetUpRival's, SetStart's traffic) have the bytes the original leaves from its stack as 0 (record +34, +35, +95, +1579, +1880-1887, +2228-2239, +3840-3875, +3884-3887, +3896-3903, +3908-3911, +3928-3935: the cars' unknown and padding fields; no reader found) |  |
| `native_race_world` | `src/game/race_world.cpp` | The racers' manager's Create, ResetWorld, TickVehicles, RefreshVehicles, EntryOfRecord, Neighbors, BranchesMeet, ReleaseForStage, KeepItemCarPosition, the streaming's dispatch and its three kinds (near, cruise, two players: the windows); RaceWorld::Tick, OnLoad, Release, Abort, Unload and an empty handler; the race event's starts (PlaceStarts and PlaceStartsCurrent, the four group placers, PlaceEntry, Entry); RoutePosition::ToMainRoad and StepToMainRoad; SortedList::Clear and Insert; RaceWorld::OnPausedTick; SaveData::FirstUnsetFlag and AddDistance. RaceWorld::Init (its machine's 24 rules as a table) and OnLoaded (the vehicles, AI drivers and manager made, the racers added, placed and settled); the manager's GiveVehicle, ResetVehicles, ListRacers and Refresh (the entries sorted by distance), the streaming passes (StreamOpponents, StreamTraffic, MoveUnseen with JumpSections), AddRacers, BuildNeighbors and NearSegment, Traffic::PickModel; the racers placed at a standing or rolling start (RaceStart::Place, PlaceRolling); `SortedList` (`game/race_world.h`, Clear and Insert called directly by RaceProgress::Rank). The stage step (`sub_82172268`, the system link's sync: it sends a message with two stack bytes it never writes; system link is being replaced) stays recompiled, and so does the C runtime the passes call |  |
| `native_racer_controllers` | `src/game/racer_controllers.cpp` | The cars' input records (made, freed), the replay's recording (HasRoom, Append), the players' pads read through the mappers (PlayerInput::Read and Control, Pad::IsConnected and IsWheel, PlayerControl::ReadPad from subtick's wrapper, `hooks::NativeRacerControllers_ReadPad`), the race flow's steps that drive the cars (OnSetUp, HoldAll, AllByAi, OnState16/22/23/34, PlayersAndHeldAi, PlayersAndAi, PlayersAndAiNoPause, OnHold, OnState7) and AiDriver::Setup. One car's record: PlayerControl::Update (the pad, the replay's playback and recording, InputRecording::Next), RacerControl::DriveByAi and DriveByAiWithPad, RaceFlow::ClearAllRecords (each builds the record in a local whose last two bytes, never written by the game, are 0; DriveByAiWithPad reads two stack words when a control map gives control 0, reported) |  |
| `native_scene_target` | `src/game/scene_target.cpp` | 1 of the scene target' set-ups, resets, small setters, copies and getters (`docs/functions.md` lists them). The rest stays recompiled |  |
| `native_scenery_lists` | `src/game/scenery_lists.cpp` | The course set's model lists (ModelList::Load `sub_82146CD0`, LoadPoints, Release), which set list entries the race draws (IsBEntryOn, IsCEntryOn, PointList::IsEntryOn) and Race::CourseLayout `sub_8228C7F0`, SceneryModel::ResetDrawState, AnimationSet::CurrentFrame, XPRList::Set, the depth pass's declaration, PassDescription's setters, Recorder::RecordSceneLights `sub_8257AD90` with the projectors. The draws and the other recorders stay recompiled | Race::CourseLayout is one whole function; the race data's mode is at +0xCA1F4 and play mode at +0xCA1F0; the scenery model's vtable is 0x8200673C |
| `native_sound_cues` | `src/game/sound_cues.cpp` | 12 of the sound cues' set-ups, resets, small setters, copies and getters (`docs/functions.md` lists them). The rest stays recompiled |  |
| `native_stand_models` | `src/game/stand_models.cpp` | The garage stand's car: GarageStage::MakeModel, the tuning screens' setters (parts, interior, paint, decals, stickers, lights, wheels and tires), GarageStage::SetWheel and FitAxles, TuningScreen::PreviewWheel, SetAeroSet, the second wheels' steps, the wheels' tire textures and grades (46 functions; `docs/functions.md` lists them). The re-applies are guest calls | SetWheel's 179-entry table (only each entry's model read) is a constant; SetDecalA/B and TuningScreen::SetTireGrade don't read past their tables for an index the game never passes; MakeModel's record has 0 where the original's reset left stack leftovers (none of them read) |
| `native_strings_and_font` (more) | `src/game/strings_and_font.cpp` | 2 more of its set-ups, setters and getters |  |
| `native_track_collision` | `src/game/track_collision.cpp`, `track_collision.h` | The track's collision (43 functions; `docs/functions.md` lists them): the collision mesh's and route file's prepare, load (their callbacks making the offsets pointers, the route bits' lists), free, and the race's TrackCollision::Load and Unload; the track positions' cells (TrackMesh::SliceContains, FindSlice, TrackPosition::CrossSection, FindCell) and the ground under them (TriangleInSlice, TriangleNormal, QuadHeight, ColorAt, FindTriangle, GroundHeight, TrackPosition::Update and Init, every tick for each car and wheel); the collision world's ground probe and ground query (TrackCollision::Ground, GroundCallback, GroundHits for boxes) and wall query (TrackCollision::WallHits, QueryWalls, WallQuery::GatherCells, AddCell, TestCell, IgnoresWall, ModeSkips, CornersThroughWall, EdgesAcrossWall, AddHit, Segments::Intersect2D); TrackCollision::Tick, ResetWorld, Racers::CarsCollide, Race::RacerCount, the course index. Float steps as the recompiled code does them (fused steps from double fmas, the vector unit's dot products, cross product and normalize with its flush to zero). TrackRoute::Follow and Point are `native_track_route`'s, called directly. Stay recompiled: the track position's two full searches (`sub_820F7DC8`, `sub_820F7D10`), the vector library, CollisionWorld::Update and Setup | Contact::Strength (`sub_820B8B98`) is a real getter (the contact's float at +64 in f1), not an empty function; the tick's track-contact strength (vehicle +6236) is the f1 it returns; GroundHits for a shape that isn't a box runs the original; a mesh section index of -1 that reaches TrackMesh::SliceKind reads the section table's word before it, as the original (it reads guest address 0 only if that word is 0, where ours would stop) |
| `native_track_route` | `src/game/track_route.cpp` | The course's route (`game/track_route.h`, the object at `0x826B57F0` and its file): all 39 of its functions: the normalizers (by links, branch masks, a path, lanes), the linear index, the link and branch steps, the lane and slice points, the distances (over links and along a path), the section and slice tests, and where a point is against a slice (`TrackRoute::Follow`, every track position each tick). Stays recompiled: Follow's full search `sub_820FB190` and the unit vector `sub_820F8E80` (neither seen in play), called with a frame of ours |  |
| `native_tuning_pages` | `src/game/tuning_pages.cpp` | 3 of the tuning pages' set-ups, resets, small setters, copies and getters (`docs/functions.md` lists them). The rest stays recompiled |  |
| `native_tuning_screen` | `src/game/tuning_screen.cpp` | 3 of the tuning screen' set-ups, resets, small setters, copies and getters (`docs/functions.md` lists them). The rest stays recompiled |  |
| `native_type67_modes` | `src/game/type67_modes.cpp` | 12 of the type67 modes' set-ups, resets, small setters, copies and getters (`docs/functions.md` lists them). The rest stays recompiled |  |
| `native_vehicle_accessors` | `src/game/vehicle_accessors.cpp` | 103 of the vehicle and race accessors (`docs/functions.md` lists them): the rigid body's (mass, gravity, center of mass, the velocity at a point, forces and torques at a point), the collision object's (list links, group bits, first contact), the collision world's (ground callback, contact pool, hit records), contacts', the collision box's set-up values, the vehicle's (by index, speed per frame and in km/h, a wheel's route position, a quaternion as a matrix, the spec sheet), the scene's pools, the stages, racers, race entries, pairs, save data by player, node lists, the copies and two debug switches, the wheels' slip (Vehicle::WheelSlip, MaxWheelSlip). The vector library stays recompiled |  |
| `native_xact` | `src/game/xact.cpp` | 23 of the xact' set-ups, resets, small setters, copies and getters (`docs/functions.md` lists them). The rest stays recompiled |  |
| `native_xaudio` | `src/game/xaudio.cpp` | 19 of the xaudio' set-ups, resets, small setters, copies and getters (`docs/functions.md` lists them). The rest stays recompiled |  |
| `native_options_load_save` | `src/game/options_load_save.cpp` | The options screen's load and save pages (9 and 10): their sub-pages (device check, question, note, the save's wait, close, cancel, the load's device answer), SetDialog and the Leave steps. The menu, the sounds, the UI movies and the save layer are called as they are | The options screen's words at +672 to +760; LoadPage::Note's kind 11 shows note 10, and LoadPage::DeviceAnswer acknowledges the failure for 3 and 7 |
| `native_race_flow` | `src/game/race_flow.cpp` | The race flow's handlers: RaceFlow::OnAbort (CarInputs::ClearAll), RaceFlow::AiUnlessFlagged and OnState14 (each racer to its AI driver). RaceFlow::Init `sub_8215E9A8` (the players' pads, its 53 transitions from a table; `RaceFlow` in `game_modes.h`) |  |
| `native_race_update` | `src/game/race_update.cpp` | The race update's lights: RaceLights::Update and UploadDirectional (the scene's directional lights normalized into the scene lights' arrays each frame). Car::TickUpdate `sub_8215A788` (every tick: the racers' models remade and posed, their wheels' matrices), RaceScene::VaryCar `sub_82159358`, RaceScene::RemakeCarModel `sub_8215A0E0`. RaceScene::Update and the cars' models and scenery stay recompiled |  |

## Testing a subsystem

Set its flag in F4 (or `--native_<name>=true` or `=false`), restart (the
loads run at boot), and play what it touches. Subtick is on by default, so
the tests below run with it on:

- `native_menu_sounds`: menu sounds, the sound and music volume options.
- `native_data_files`: boot, a race (course and car data), the menus' text.
- `native_framework`: boot to a race and back to the menus (the run loop, every handler added and removed); the debug text if shown.
- `native_car_specs`: the garage (car stats, tuning shop, tires, aero parts,
  wheels) and a race. A wrong swap or offset shows as wrong stats or a
  crash at boot.
- `native_menu_helpers`: up and down in the main, garage and pause menus
  (hold a direction to repeat), left and right on pages that step with them,
  accept and cancel.
- `native_race_hud`: a race's HUD movies: the countdown, the timer, the
  race-end overlays.
- `native_data_tables`: boot, then the shop's and the parts lists' names and
  prices, a rival battle's music. A wrong swap shows as wrong names or
  prices, or a crash at boot.
- `native_file_layer`: boot, a race, an autosave and a reload; the patch
  loader's files still load (its log).
- `native_track_zones`: a free run across several highway sections and a
  rival battle, in one-player and in play mode 6 (two players): the HUD's
  road names and signs from the first second of the race (the zones are set
  up once, at the HUD's set-up).
- `native_race_scene`: the race's start and end (the scene
  machine's handlers, the screen objects freed).
  Also the speed effect (nitrous on and off, split screen's two), a split-screen race's two screen objects.
- `native_shader_objects`: boot (the font's and the menus' shaders), a race
  (the cars' and the course's meshes): a wrong shader shows as missing or
  garbled drawing, or a crash at a load.
- `native_screen_objects`: a race at speed (the screen effect's strength),
  then exit to the garage (its release).
- `native_scene_models`: the garage (a car's parts, interior, wheels and
  decals as tuned), the tuning shop's changes, a race (the cars' models).
- `native_save_data`: a new game (the defaults), the options and the
  controller settings, a save and a reload, the title screen after a
  return to it.
- `native_accessories`: an interior view with accessories, driving over bumps and through corners (the charm swings and settles; it hangs still before the car moves), in each interior view and a replay; the garage's accessory choice. A wrong value shows as a charm stuck, spinning, drawn in the wrong place, flickering or missing.
- `native_race_camera`: a race from its intro: the start view (each of the
  options' three), the view button through chase, cockpit and hood, the
  cockpit's look stick and the chase camera's reset button, a pause and
  resume, a replay (with the TV cameras), a rival battle's intro, split
  screen. A wrong value shows as a camera in the wrong place, a wrong
  view after a switch, or a crash at the race start.
- `native_strings_and_font`: boot, the menus' text in each language, the
  pages of the help and the messages (paged text).
- `native_screen_constructors`: every front-end screen (type 6 and 7
  menus): the main menu, the garage, the shop, the tuning pages.
- `native_game_modes`: boot to a race and back (every mode change goes through Mode::Create, Modes::Tick and the dispatcher); the front end's music starts and stops (custom music sees the call from 0x82107B38).
- `native_collision`, `native_car_physics`, `native_vehicle`: a race on a
  few cars (the handling, the throttle, brake and handbrake, the surfaces:
  road, grass, walls), contact with the walls and other cars (side by side,
  a car run into from behind, a spin into another), a reset onto the road
  after a crash; then the race's replay from the start to the end (the cars
  in the same places at the same times, the contacts the same). A wrong
  value shows as a car that drives differently, goes through a wall or
  another car, flips, or a replay that drifts after a contact.
  For the step (`vehicle_step.cpp`): a replay recorded with the flag off played back
  with it on (it must follow the same lines to the end), cars with ABS,
  traction control, a turbo with and without a blow-off valve, nitrous,
  four-wheel drive, manual and automatic gearboxes; launches at the
  limiter, braking hard from speed, a spin, a car in the air and landing.
  The garage and the tuning shop: each car's stats and power graph (built
  with Vehicle::SetupFromCar on the menus' car data), a tuned car (every
  part at each level, other wheels, a body kit, the settings screen's
  offsets at their ends) driven in a race; a replay recorded with a tuned
  car on the Xbox 360 played back (its derived numbers drive it: a
  difference shows as a replay that drifts from the first corner).
- `native_track_collision`: a race and its replay from the start (the
  replay must follow the race exactly), with the cars over every kind of
  road (slopes, the slow surfaces at the sides, the cells where sections
  join) and into the walls at an angle and head-on, a car pushed along a
  wall; a race on another course and layout (the walls kept by layout and
  the route bits); a jump (the landing flag). A wrong value shows as a car
  floating or sinking, going through a wall, a different line in the
  replay, or a crash at the race's load.
  Also a car scraping along a wall at an
  angle and one hitting a wall's end corner-first (EdgesAcrossWall's
  pushes along the face and the wall's ends).
- `native_track_route`: a race with traffic and AI rivals on a course with
  forks and pit or slip roads (C1 or Wangan): the cars' and wheels' track
  positions (the HUD's position and distance, the minimap, a wrong-way or
  off-route reset), the AI following the road and taking branches, the
  rivals' distances; then a recorded replay played back with the flag on
  and off: it must follow the same line.
- `native_vehicle`, `native_vehicle_accessors`: a race on a few cars from
  the start (the placing on the grid, rolling and standing starts) to the
  finish, with the pad and the AI drivers (the steering, throttle, brake,
  handbrake, reverse, the gear changes manual and automatic, the nitrous);
  a reset onto the road after a crash (PlaceOnRoute, ResetForCar); driving
  the wrong way (the warning); the HUD's speed, the odometer and the
  temperatures; the cockpit and TV cameras (the nearest human car); then the
  race's replay, which must drive the same.
  Also the tires'
  squeal (Vehicle::SlipWheelValue, MaxWheelSlip, WheelSlip) in a slide
  and a burnout, the overlay's slip readout; each car's power graph in
  the garage and tuning shop and the race status's peak torque
  (PowerCurve::Build, ShiftPeak), the grip on each surface for each tire
  type and grade (SetUpSurfaceGrip: a car on grass, gravel and wet road
  with sport and racing tires).
- `native_race_states`: a race from the loading to the end: a rolling and a
  standing start, its countdown, laps and the finish (a course stage), the
  SP bars and a battle won and lost (both human cars in two-player play),
  the ranking and times on the HUD, the results and the course record
  (Time Attack's best ten), after the race the menu, the next stage of a
  career run and a replay; a quit from the pause menu; the free run's start
  and a rival met; the demo (ends by a button or after a minute). Compare a
  replay recorded on the Xbox 360 with the flag on and off.
- `native_material_passes`: the garage and a race: the cars' paint, their
  parts' transparency (windows, lights).
- `native_replay_snapshots`: a race, then its replay from the start to the
  end (block A restored at the start, block B saved before it); restart a
  race (the state restored); a replay recorded on the Xbox 360 played back
  to its end with the flag on and off (the cars on the same lines).
- `native_ui_movies`, `native_race_hud_object`, `native_race_screens`: the
  menus' and the race HUD's movies (the gauges, the gear, the boost, the
  timer, the warning), the pause and after-race menus and their answers,
  the results screens.
- `native_data_load`: boot (every object it makes), a race and its
  replay.
- `native_race_sounds`: a race from the countdown to the end and back to
  the garage, a rolling start, an abort from the pause menu, a rival
  battle's next stage: the music's start, stop and volume.
- `native_course_scenery`: a free run over the whole highway: the
  scenery loading in and out, the animated textures (signs, lights).
- `native_nearest_lights`: a night race past the lit stretches (tunnels,
  junctions): the car bodies lit by the lights they pass, as with the flag
  off.
- `native_scene_loaders`, `native_scene`, `native_second_set`,
  `native_load_poll`, `native_car_makers`: the garage (every car, its
  parts, interior, wheels, lights and paint as they load), the tuning
  shop's changes, a race with traffic (the traffic cars' models and
  lights), back to the garage.
- `native_texture_compression`: a car's custom decals or paint in the
  garage (the blitter and the codec).
- `native_save_interface`: the save and load screens (a device chosen, the
  saves listed, free space), an autosave, the play time shown.
- `native_std_list`, `native_std_string`, `native_c_runtime`: used all over
  (file names, menu text, the managers' listener lists, the traffic's and
  rivals' random picks): a boot to the garage, a race with traffic, the
  menus' text, a save and a load.
- `native_input`: boot (the manager is made there), the front end's menus with a pad (up and down held to repeat, accept, cancel), unplug and replug a pad in a race (the pause), rumble in a race.
  Also the pads after boot (the four action mappers add their listeners then: the menus and a race answer every pad), the rumble stopping after a hit (PadMotor::Tick).
- `native_action_mappers`: the menus' repeats (hold a direction), a race with a pad: throttle, brake, steering, handbrake, look, shifts, nitrous; a recorded replay plays back the same.
- `native_racer_controllers`: an attract race (state 34), a race from the start (states 1, 16, 23), the finish (state 22), a replay saved and played back (recording and its end message), split screen if available; pause by the button and by unplugging the pad.
  Also a stage of type 2 or 3 finished (state 22's PlayersAndAiNoPause: the players keep driving, the AI cars race on).
- `native_ai_drivers`: a race with AI rivals and traffic (an attract race does), both settings: the rivals' and traffic's lines through corners, overtakes and holding off, the state races (a rival battle's follow and hold-off, a ranked start), a stuck car backing up; and a replay recorded with the flag off played back with it on (the AI runs every tick, so a replay shows any difference). difftest: `out/E2/test/run.sh` (every override against the recompiled functions on a race built by the original set-ups, plus twelve race ticks in a row).
  Also corners of kinds 2 and 3 (tight bends at speed: the AI turns in, may lift or use the handbrake), a state 6 race (one AI following another), overlapping corners of the same direction, and skill triggers on route distance or SP.
- `native_cameras`: boot (the passes, viewports and the app's camera are set up once), the front end and garage (Viewport::LookAt), a race in each view (chase, cockpit and hood: the mirror's pass), split screen (the second viewport and the shadow passes 13-18), the reflections on the cars (the reflection's mode), a replay, then end the race and start another (Viewports::Release and Init). A wrong value shows as a wrong or black mirror, missing shadows or reflections, a camera pointing the wrong way, or a crash at boot or a race start.
- `native_camera_modes`: `out/E4/test/run.sh` (146 difftests: built path files and curves, animation tables, the race mode's member with viewports and race data, a route with forks, cars with bodies and wheels, the race's racers and stages, the scripted camera's shots, several ticks in a row for the per-tick cameras); in play, each view in a race (chase, hood, cockpit), the race start's look at the cars, the TV cameras in a replay or attract race and a rival cutscene, flag on and off.
  Also the rival intro cutscene (the rival's logo shows, plays, closes; logo 0 with the rival's texture), the TV cameras in a replay (their paths), the garage (orbit the car, zoom), and the parking area screen.
- `native_race_flow`: an abort from the pause menu (back to waiting for a
  stage, the cars' inputs cleared); a race's AI drivers taking over.
- `native_race_event`: the career: pick a mode and a location (the event's opponents listed in the location screen), race, win and lose against opponents (the unlocks and the event's refresh after a race), a race long enough for an opponent to unlock during it, and the hidden section rival (best streak 3, the player's car through the stretches the AI notes).
  Also the career's unlocks that test the car: a location screen with the garage's car changed (a tuned car, a 1990s car, a car with nitrous, decals, options, several cars of one model) and the opponents listed changing with it; in a race, the opponents unlocked during it.
- `native_race_setup`: start races of every kind (free run, a rival race, a chain of rivals, a time attack), check the opponents' cars (decals, mirrored decals), the start positions and routes, a replay of an Xbox 360 race; the stats' mode counts after races.
  Also a rival met on the road started (its course), and the next stage of a rival chain.
  Also the start positions of every route and a cruise with traffic (the 16 traffic records).
- `native_race_update`: a race at night and by day (the cars' and the course's directional lighting), a frame dump against one with the flag off.
- `native_race_world`: a race with traffic and opponents (vehicles given
  and taken as the player drives), exit to the garage (the distance driven
  in the save), abort a race while loading.
  Also a race's start with opponents placed (career events of each location: the race event's list at its groups' places and around the player), a two-player race (the streaming around the leader), a cruise with traffic far behind (the unseen cars moved).
- `native_scene`: the garage and the front end's car views (the car scene
  made and torn down), a race and back (the teardown's 50 updates), with
  `--find_per_frame_state` on and off.
- `native_race_loading`: a race's load (the fade in, the course wait, the
  fade out to black, the end), the loading screen's movie.
  Also a race's end to the menus (the race mode's next mode), Xbox Live's test screen (if reachable).
- `native_mode_tick`: every mode change (front end, race, replay, the
  boot movies): the scene target's passes, the sign-in watch's prompts, the
  screen fades.
- `native_app_states`: boot to a race; Start on the title (the toggle: messages 0 and 2) and Back while toggled.
- `native_app_start_up`: boot (App::App and StartUp run once); the scene target: a race's picture at each display mode. The shut-downs don't run in play (closing the window ends the game); E10c's t_app.cpp tests them.
- `native_boot_mode`: boot through the logo movies (and skip one where it's skippable) to the title.
- `native_race_world`: a free run with traffic long enough for traffic cars to be given and dropped (StreamTraffic), opponents met and passed on the highway (StreamOpponents, Refresh), a race start of each kind (standing: RaceStart::Place; rolling: PlaceRolling; a linked race if reachable), a cruise past the branch jumps (sections 194/201/252/259: MoveUnseen's JumpSections).
- `native_race_setup`: a career race from the garage (Race::SetUp: the player's car, the event's racers), day 1's rolling start, a rival met on the road (SetUpRival: each race kind, a rival with listed rivals), the next stage of a rival's chain; the garage's car stats (Car::SetModel, FromBuild).
- `native_race_loading`: a race's course set-up (CourseSetup::Init's rules).
- `native_scene`: the garage's first load and a race's (every asset's load and arrival), with `--find_per_frame_state` on and off; the car scene's lighting in the garage (the cars' spot lights).
- `native_camera_modes`, `native_matrix_math`: a race with the TV cameras (TvCamera::Step, the route's spline), the replay's cameras; the physics and collisions (the vector library called directly).
- `native_race_states`, `native_race_flow`, `native_race_scene`, `native_game_modes`, `native_boot_mode`: a boot (the boot movies), a race from the title (every race machine set up from its table: the countdown, the race, the pause and its menu, after the race, a replay, the next stage, quitting), the rival intro cutscene of several rivals (each animation's shots, fades and logo), back to the menus (the race's next mode: the garage, the parking area, the endings after the last event).
- `native_racer_controllers`: a recorded replay played back (the pad's look kept), the career's counted button (input flag 0x20000), the AI's cars and a player's car driven by its AI with the pad (DriveByAiWithPad).
- `native_accessories`: an interior view's accessories swinging (the skeleton's step).
- `native_replay_snapshots`: a race's replay after it ends (Replay::Keep: the racers, the stage, the start snapshot and inputs kept), watched twice.
