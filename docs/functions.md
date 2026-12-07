# Known functions

Names for the generated `sub_XXXXXXXX` functions, worked out so far. The
address is the function's location in the original `default.xex`, so it also
matches Ghidra or IDA. Names are our own guesses; the game shipped without
symbols. The data files the code reads are described in
`docs/game_data.md`.

Status:

- **Native**: plain C++ in `sbx_pc/src/` that doesn't use the
  PowerPC context (`ctx`): normal arguments and host structs (it may
  still read and write guest memory through `src/guest.h` while
  recompiled code shares the data). The game reaches it without `ctx`,
  from native or overridden callers, and the recompiled original is no
  longer called (except behind a fallback flag or to check against it).
  The end state for every function.
- **Overridden**: an `extern "C" REX_FUNC(sub_XXXXXXXX)` override in
  `sbx_pc/src/` (or a macro defining one) does the work instead of
  the original: a thin adapter in front of native code, or a body that
  still uses `ctx` (calling guest code, reading registers, or a copy of
  the generated body with an edit, marked `PATCH:`). It may call the
  original when its flag is off, or to check itself against it.
- **Wrapped**: an override that does something of its own (skipping
  render-only passes, logging, timing) and still calls the original
  (`__imp__sub_XXXXXXXX`) for the work.

The generated code is never edited in place: every build regenerates it.
A function usually moves from recompiled or Wrapped to Overridden to
Native as the `ctx` edge moves up through its callers.
`sbx_pc/tools/check_function_statuses.py` checks this column against
`src/` (an override marked Native, a status with no override, an override
with no row); run it after changing either.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82090108` | `main` | Overridden | The framework made into a holder on the stack, run (RunFramework), then the holder's destructor; returns App::Run's answer. |  <!-- replaces --> |
| `sub_825739E0` | `Thread::Start` |  | Entry point of the game's threads: calls vtable slot 1 of the object at start context + 8. |
| `sub_82095FD8` |  |  | A worker thread's loop (started through `sub_825739E0`): waits on an event, runs jobs through function pointers, signals events; it opens the game's data files at boot. Busy only around loads. |
| `sub_8209A8F0` | `App::Run` | Overridden | Framework::Init and Start, then passes of tick handlers and requests until none is left; slots 5/4 send events 1 or 0 (and restart). Returns 0. |  <!-- replaces --> |
| `sub_8209A400` | `ForEachTickHandler` | Overridden | The run loop's functor called with each tick handler's key and delegate, in key order. |  <!-- replaces --> |
| `sub_82093280` | `Renderer::Init` |  | Sets the vblank interval (2 = 30 fps) via `sub_82573100`, then subscribes renderer callbacks to numbered events (2, 3, 5, 6, 16). |
| `sub_82092E60` | `Renderer::WaitForFrame` | Wrapped | Tick handler on the main thread. Blocks until the render thread signals the frame is done (event at this+392), swaps, and starts the next frame. With `--subtick`, then paces the coming pass (`src/subtick/renderer_hooks.cpp`, see "Subtick"). While the intro movie plays, every pass is render-only (the front end frozen; `src/hooks/intro_movie.cpp`), with or without `--subtick`. |
| `sub_82092050` | `Renderer::ThreadLoop` |  | Render thread loop; started through `sub_825739E0`. Draws one frame each time the main thread asks, after a 2-vblank wait. |
| `sub_82091B60` | `Renderer::Present` |  | Flushes, waits for the vblank interval (`sub_825737E8` → `sub_82573638`), then swaps buffers. Event 5. |
| `sub_82091FB0` | `Renderer::DrawFrame` | Wrapped | Render thread: calls each draw listener in the list at renderer+28. |
| `sub_82091CC0` |  |  | Draw listener between the scene draw and present: resolves the frame into a front buffer (`sub_82573538`) and waits for the GPU to go idle (`sub_8229CB08`). |
| `sub_82098DF0` | `Scene::Update` | Wrapped | Tick handler on the scene object (0x40026FE0 at the menu). Calls the current mode object at +64 (vtable slots 6 and 2). |
| `sub_82098E68` | `Scene::Draw` | Wrapped | Draw listener on the same object. Calls the mode object's draw (vtable slot 5), reading live game state. |
| `sub_8216F0F8` | `Delegate::Invoke` |  | Calls the function at +8 with the argument at +4. Used for tick and draw listeners. |
| `sub_8222E468` | `MemberDelegate::Invoke` |  | Calls the member function at +8 on the object at +4, adjusted by +12. |
| `sub_82573100` |  |  | Receives the frame interval from `sub_82093280` in r6 (2) and stores it at +0x130 (0 and 1 store 1, 2 stores 2, 4 stores 3, 0x80000000 stores 0); `VideoOutput::WaitForVblank` waits that many vblanks before each present. Setting it to 1 runs all game logic at 60 ticks a second (see "60 Hz tick notes"). |
| `sub_82573638` | `VideoOutput::WaitForVblank` | Overridden | r3 the video output: calls the device (`sub_8229DD58` with [+140]), then waits for the vblank interval at +0x130 (+304). With `--subtick` only the device call runs; the pacer holds the rate (`src/subtick/renderer_hooks.cpp`). |
| `sub_82573920` | `Event::Wait` |  | r3 = event, r4 = pointer to timeout (-1 = forever). |
| `sub_82573908` | `Event::Signal` |  | r3 = event. |
| `sub_822AE7E8` |  |  | Graphics driver present bookkeeping (frame counter at +20024). Library code, not game timing. |
| `sub_8259F788` | `QueryPerformanceCounter` |  | System library. |
| `sub_820BFF60` | `Vehicle::GetSpeedKmh` |  | Returns the float at vehicle+48 (m/s) times 3.6. |
| `sub_820943D8` | `App::Update` | Overridden | Player 1's Start toggles the app (messages 0/2), Back while toggled asks a step (message 1); the handlers for the toggle's state, those run every pass, the messages delivered and the requests applied. |  <!-- replaces --> |
| `sub_82106478` | `GameMessages::Dispatch` | Overridden | Each queued message handed to every state machine (StateTable::Handle), the handler's functor called. Wrapped by src/subtick/game_messages.cpp, which calls our C++ when it doesn't run its own (hooks::NativeGameModes_Dispatch). |  <!-- replaces --> |
| `sub_82106410` | `StateTable::Handle` | Overridden | (replaces) Picks the handler for (state +9604, message) and moves to its next state; returns the handler. Our C++ (hooks::NativeGameModes_Handle) now builds the key on the host and calls StateTable::Find's C++ directly. Wrapped by title_screen.cpp. |
| `sub_82099700` | `Input::Update` | Wrapped | r3 the input manager: the four pads read (PhysicalPad::Read), the logical pads built (LogicalPad::Build), each logical pad's processor and last listener updated (slot 1). Skipped on render-only passes (`src/subtick/input.cpp`, which calls `hooks::NativeInput_Update`, `--native_input`). |
| `sub_82159540` | `Race::DrawStep` | Wrapped | The race's draw step (Draw message). Writes a field at +64 of the object its calls return. Noted to tell races from menus (`src/subtick/game_messages.cpp`). |
| `sub_820A3B98` | `CameraPass::Update` | Wrapped | (keep the row's text, add:) Our C++ with `--native_cameras` (`hooks::NativeCameras_PassUpdate`, called by subtick's wrapper in place of the recompiled function). |
| `sub_8209BE70` | `Matrix::Multiply` |  | out (r3) = a (r4) * b (r5), 4x4. |
| `sub_8257ACD0` | `Recorder::RecordObject` | Overridden | r4 the view-projection, r5 the world matrix: a chunk of its own: command 7 (vertex c0-c8, 0x00010009), c0-c3 world x view-projection (Matrix::Multiply), c4-c7 the world (Matrix::Copy), c8 the scene's eye (0x8264EA40), 36. Returns the command's first slot. The subtick wrapper (`src/subtick/car_transforms.cpp`, --log_record_matrix) calls `hooks::NativeSceneryLists_RecordObject` (our C++ with --native_scenery_lists, else the original).|replaces `sub_8257ACD0` |
| `sub_8257AAE0` | `Model::IsShapeVisible` | Overridden | r4 the view-projection, r5 the world matrix, r6 the shape: world x view-projection (Matrix::Multiply into its 192-byte frame at +96, the w's 1 first); the shape's 8 bounding box corners (mesh +96) by the columns (the vector unit's dot products, denormals flushed), / w, flipped when w < 0; 0 when all eight are past x or y +-1.01, or all behind (w < 0) or all z < 0.|replaces `sub_8257AAE0` |
| `sub_825758A0` | `Command::SetShaderConstants` | Wrapped | Render thread, command 7: r3 = payload, r4 = register count, r5 = stage << 24 \| type << 16 \| start << 8 \| count. |
| `sub_82572638` | `CommandList::AllocateSlots` |  | r3 = list, r4 = slot count; returns the first 16-byte slot. |
| `sub_820BFF88` | `Vehicle::GetDistancePerFrame` | Overridden | Speed (m/s) times a hard-coded 1/30 s. |
| `sub_820C2E40` | `Vehicle::Tick` | Overridden | r3 a vehicle, r4 its racer, r5 its car or 0, r6 count the distance: the speed in km/h and the place kept in the status, then twice ApplyInput, the one-shot flags (0x10003) cleared, PhysicsStep with the step length at `0x825F17E8`, UpdateTrackPositions; then VehicleStatus::Update. |
| `sub_820B6330` | `Vehicle::PhysicsStep` | Overridden | The car's physics step (SBX's `Vehicle::Step`; twice a tick, f1 the step's length): BeginStep, byte +2456 set, SyncFromBody, ProbeGround, UpdateSuspension, the collision box's lowering (the object's +144 = -the lowest wheel travel, from 1000.0), TractionControl, ShiftGears, UpdateSteering, UpdateWheelAxes, SuspensionTorques, WheelLoads, UpdateTireGrip, UpdateTorqueSplit, UpdateEngineTorque, UpdateTurbo, UpdateAtRest; the wheels' impulses and ABS counts cleared, the axles' ABS thresholds from the car data's +140, +144; +2368 substeps of AntiLock, BrakeTorques, UpdateTireForces, AccumulateTireForces, RollingResistance, UpdateDrivetrain; then UpdateAero, ApplyForces, SyncFromBody, ProbeGround, UpdateWheelAxes, UpdateBrakeHeat, UpdateBackfire, UpdateTireWear, TurnWheels, Unflip; +2520 = +2516, bytes +2444, +2445 cleared. Four-wheel drive's mode 2 (+2376) runs the recompiled step (see `sub_820B1FF8`). |
| `sub_820AF9D0` | `Vehicle::BeginStep` | Overridden | The step's start: f1 the step's length into +2352 and 1/f1 into +2356, the five force accumulators (+2544 to +2608) zeroed from the zero vector, +2448 and +2452 0.0, each axle's differential lock (`[+2144 + 4i]` +116) cleared, the step count +3152 up by 1. |
| `sub_820BFB68` | `Vehicle::ApplyInput` | Overridden | r3 a vehicle, r4 its input record (`game::CarInput`): steering by the input's kind (the pad: SteerTowards, digital or analog; a wheel: `sub_820B6008`; an AI driver: SetSteering), the brake and throttle ramped or by their curves (x^2 shaped by the player's setting), the handbrake, the reverse, the gear requests (automatic: 0x2000; else 0x1 up, 0x2 down) and the nitrous toggle (0x10000). |
| `sub_820B1678` | `Vehicle::TractionControl` | Overridden | Byte +2400 cleared; while the driven pair's (wheels 2-3 when the car data's +180 front share is below 0.5, else 0-1) mean long slip (+268) is above +2396 and their mean spin above 30.0, the counter +2392 climbs to 30 steps, else down to 0; the throttle +284 is scaled by 1 - counter / 30 (clamped), +2400 set when that changed it. |
| `sub_820C1B98` |  | Overridden | Each step: updates five tracked positions (the car, `sub_82249148` of car+336, into car+5232+16; then 4 wheels, 368 bytes apart) through `sub_820F8350`. |
| `sub_820C2208` | `VehicleStatus::Update` | Overridden | r3 the status (vehicle +6160), r4 the vehicle, r5 its car or 0, r6 count the distance: the route's direction at its slice, how far along and across it the vehicle is, the wrong way flag (set past 45 degrees, cleared within 60), the trip and odometer, the engine's water and oil temperatures and the power (with a car), the brakes' and oil's fade (at least 0.5 and 0.7). |
| `sub_8216F398` | `RaceManager::TickVehicles` | Overridden | Each racer's vehicle ticked (Vehicle::Tick, its record's car, distance counted). |
| `sub_8215DBF8` | `PlayerControl::ReadPad` | Wrapped | r3 the car input, r4 the racer, r5 the player, r6 the message dispatcher, r7 may pause: the record from the player's control map (save data + 128,960 + 120 x player) through PlayerInput::Control: throttle, brake, steering, handbrake, look with their dead zones, buttons as flags, the feels (+128,952 + 3 x player); a lost pad (or [0x826B7420], [0x826B7424]) or the pause button posts 30 (player 1) and 29. `src/subtick/input.cpp` calls `hooks::NativeRacerControllers_ReadPad` (`--native_racer_controllers`). |
| `sub_821024D8` | `PlayerInput::Read` | Overridden | r3 the player, r4 an action id, r5 the kind (0 held, 1 pressed, 2 fired, 3 raw u16, 4 float), r6 the answer: the mapper of the player's controller (its slot 8, 10, 12, 14 or 5); 0 with the entry disabled. |
| `sub_82102610` | `PlayerInput::Control` | Overridden | r3 the player, r4 a control (0-30), r5, r6 as PlayerInput::Read: one action or an axis of two (the first negated when not 0, else the second); returns 1 for the pad's controls, 0 for the others. |
| `sub_82105790` | `SaveData::Of` (GameData::Get) | Overridden | Returns `[0x826B5838 + 4 x r3]`: r3 an index, 0 the save (`docs/game_data.md`). |
| `sub_82577498` | `PhysicalPad::Read` | Overridden | r3 the pad, r4 the user index's address: XInput's state into the 40 values (buttons, sticks and their halves, triggers), flags 0x1 connected, 0x2 just connected (capabilities read), 0x4 just lost; the motors ticked and sent. |
| `sub_82577150` | `LogicalPad::Build` | Overridden | r3 a logical pad: its 40 values (+36) the sum of its enabled bindings' pads' values (their slot 1), values 0 to 7 kept within -1.0 to 1.0, 8 to 39 at most 1.0. From Input::Update and subtick's render-pass refresh. |
| `sub_8210C218` | `ActionMapper::Rebuild` | Overridden | r3 the states, r4 the config, r5 the raw values: Analog, each action's Hysteresis into a word, then ActionMapper::Words (ours, called directly). |  <!-- replaces --> |
| `sub_8210B908` | `ActionMapper::Analog` | Overridden | r3 the analog stage, r4 its config (kinds, links), r5 the raw values: each action through its curve (kind 1 from 0, 2 centered; an action whose earlier link has a raw value: 0). |
| `sub_8210B850` | `ActionMapper::Hysteresis` | Overridden | r3 the states (mapper + 448), r4 the action, f1 its value, r6 the config: the on/off state; when on, its link suppressed for its count. |
| `sub_8210BCD8` | `ActionMapper::Words` (UpdateButtons) | Overridden | r3 the states (mapper + 448), r4 the config, r5 the thresholds' word's address: an action held while its threshold is on, it's digital (1) and its link (an earlier action) isn't held; held before (with the pending fires), held, pressed (with the pending), released; fired: pressed plus each action's repeat (slot 1, given whether held); pending cleared. Bits 30 and 31 of the words 0 (the original's are stack bits; the reads test an action's bit). |  <!-- replaces --> |
| `sub_8210B6A0` | `ActionRepeat::Update` | Overridden | The repeats' slot 1: r3 the repeat, r4 held: count +4, delay +8, period +12; fires at delay + period, then every period. |
| `sub_8215C0A0` |  |  | The race overlays' Update handler: `RaceOverlays::Run` on r3 + 9608. |
| `sub_8215C0A8` |  |  | The race overlays' Update handler while paused: `RaceOverlays::Record` on r3 + 9608. |
| `sub_8226F9D8` | `Color::HsvToRgb` |  | A leaf: hue (degrees) x 1/60 (`0x820029C0`) gives the sector, then saturation and value. Likely converts the car paint colors (`docs/game_data.md`, car specs): halving its 1/60 swapped them. `sub_821E6F28` is a copy. |
| `sub_8210F260` |  |  | Wind sound; scales with speed. |
| `sub_8213DE38` | `AiPath::Update` | Overridden | The path kept for the tick: the leader's branch, the entries passed dropped and new ones added, the planned stretch (to the look-ahead and 20 meters on), the room left by the car and the others, and the line over it. |
| `sub_8213BEB8` | `AiPath::Reset` | Overridden | No entries (each back to its defaults), corners or sections. |
| `sub_820F1038` | `TextureAnimations::Advance` | Overridden | From the draw step part `sub_820F5F48`: advances the flipbook animation set at r3+1060 (`sub_821453B0`). Skipped on render-only passes (`src/subtick/per_frame_logic.cpp`); otherwise our C++ for it with `--native_course_scenery` (`src/game/course_scenery.cpp`). |
| `sub_821453B0` |  | Overridden | Calls `sub_82145350` on every animation in a set: count at +0, then offsets to each animation. |
| `sub_82145350` |  | Overridden | Advances one flipbook animation: frame count +0, current frame +4, tick counter +8 (wraps at the length at +12), frame start ticks from +16. |
| `sub_82145410` | `AnimationSet::CurrentFrame` | Overridden | r4 the animation: its current frame's 8-byte entry (after the animation's table), or 0 past its frames.|replaces `sub_82145410` |
| `sub_821452C8` | `AnimationSet::FindByTexture` | Overridden | Finds the animation in set r3 whose texture (after its key frames and one word) is r4; -1 if none. An animation without keys never matches. |
| `sub_82146F00` |  |  | Draws the light groups: for each group, builds a light list on the stack (count +32, 48-byte lights at +36, from static level data) and picks its texture's current animation frame. Calls `sub_8209CED0` → `sub_8209CD58`. |
| `sub_820F5610` | `Minimap::Draw` | Wrapped | From the draw step part `sub_820F5F48`; steps the minimap blink clock at `0x826B5784`/`0x826B5788` after drawing. Both put back on render-only passes (`src/subtick/per_frame_logic.cpp`). |
| `sub_8257A460` | `ModelAnimations::Apply` | Wrapped | From `Scenery::Draw`, every pass: r3 a scene model; two animation lists at +304 (16-byte entries, time +12) and +364 (32-byte entries, time +16), each applied at its time (`sub_825873B8`, `sub_82586710`), then stepped one frame (`sub_82587498`, `sub_825867D8`: +1.0, wrapping at the clip's end, clips 80 bytes at the list's +8, start +72, end +76). The course's moving textures. On render-only passes applied at the logic pass's time plus the frame's progress and put back (`src/subtick/per_frame_logic.cpp`). The step itself is our C++ with `--native_model_animation` (`hooks::NativeModelAnimation_Animate`, `src/game/model_animation.cpp`), called from the wrapper in place of the recompiled function. |
| `sub_82107A38` | `Modes::Tick` | Overridden | Play frames counted; a mode made when there's none; the menu music loaded once in the front end; action mappers, frame countdown, mode loads; the next-mode query and the mode ended on a change; the menu music unloaded leaving the front end. Wrapped by src/subtick/per_frame_logic.cpp, which calls our C++ (hooks::NativeGameModes_Tick). |  <!-- replaces --> |
| `sub_82110928` | `PlayTime::Add` | Overridden | The frames played since the stats' mark (+6040) split into hours, minutes, seconds and frames (30, 1800, 108000 frames) and added to the stats' play time (+6032 to +6038) with the carries; the total into r3. |
| `sub_82107CB8` | `Boot::StartMovie` | Overridden | The next boot movie played (Movies::Play), the index up, ScreenFades::FadeIn. |  <!-- replaces --> |
| `sub_82107D80` | `Boot::WaitForMovie` | Overridden | The movie started once ready; on a skip button (skippable) or once finished, a fade out and message 1 queued. Wrapped by src/hooks/title_screen.cpp, which calls our C++ (hooks::NativeBootMode_WaitForMovie). |  <!-- replaces --> |
| `sub_82107D20` | `Boot::EndMovie` | Overridden | Movies::Stop and Release. |  <!-- replaces --> |
| `sub_820A4678` | `Movie::IsFinished` |  | 1 when the playing movie has finished. (Wrapped for the old `--skip_cutscenes` until 2026-11-23; that now skips the movies in our player, `src/movies/movie.cpp`.) |
| `sub_82292F48` | `CreateFile` | Wrapped | The only caller of `NtCreateFile`; r3 = path. |
| `sub_8221FC48` | `TitleScreen::Update` | Wrapped | Counts idle ticks on the title screen and starts the attract race at 600. |
| `sub_8221EC18` | `Splash::Run` | Wrapped | r3 the boot splash's step. Once (+0 clear): `UiMovie::PlayNamed` of movie key 46 (file 22591, the Genki logo and the warning), named animation 0, and +0 = 1. Then `UiMovie::Run` each tick; when it's no longer going, the front end's state object (`[0x8280DE38]`) gets +8 = -1 and +12 = 5 and +0 = 0 (the title follows). With `--skip_splash` that hand-over is made at once (`src/hooks/intro_movie.cpp`). |
| `sub_8221E768` | `Splash::WaitForLoad` |  | r3 the splash's handler: once `UiMovies::IsLoaded(46)` (+9608 = 1), its state (+9604) becomes 4 (or 9 when +9612 is set). |
| `sub_8221EA48` | `Splash::Free` |  | r3 the splash's handler: movie key 46's object found (`sub_8211B5C0`), `sub_8211E1B8` on it, and with +9616 set the movie deleted (`UiMovies::Delete`) and +9608 = 0. |
| `sub_820F3FF8` | `Lights::FindNearest` | Overridden | Collects the lights nearest a point, nearest first. Arguments: r3 the light set owner (list at r3+216: count +0, array +8 of 272-byte entries, each's +12 → +80 a light set), r4 the output, r5 the point, r6 the most lights to keep (at most 32; 0 returned above), r9 a direction vector, f1 a merge radius, f2 the farthest squared distance, f3 the least dot product. For each light (48 bytes: position xyz at +0, 32 bytes copied out): skipped beyond f2, or when the direction to it dotted with r9 is below f3 (a cone); within f1 of a light already kept, it replaces that one if nearer, else is dropped; otherwise insertion-sorted by squared distance into a 33-entry array on its ~2 KB guest stack frame. Writes 32 bytes a light to r4 (position with w = the float at `0x82000A20`, then the light's +16..+31) and returns the count. A light set's count (+0) is little-endian (byte-swapped after `lwz`); `sub_82292170` gives each of its entries, whose +0 count says how many times the entry's one light group (count +60, lights from +76) is scanned: the group pointer isn't advanced, so a count above 1 scans the same lights again (the merge then drops the copies). Only caller: `sub_820C8F10`. |
| `sub_820C8F10` |  |  | Asks `sub_820F3FF8` for up to 10 lights near a point (r1+112) in a cone (cosine-like value from `sub_8258E218` of a setting at `[r27+11844]+5500` times a constant) of the course scenery manager at `[0x826B51FC]` (its visible areas' light sets). Called from `0x820E19B8`, `0x820E66F0` and `0x820DC028`. |
| `sub_82292170` | `DataFile::GetEntry` | Overridden | Reads a container (`docs/game_data.md`): r3 the container, r4 an index; returns r3 plus the r4-th of the little-endian offsets at r3+4 (the count at +0 bounds r4; 0 beyond it); with r5's low byte set, 0 for an entry whose first word is 0. Light sets are containers; `sub_820F3FF8` passes r5 = 0. |
| `sub_8209E348` | `Archive::Init` | Overridden | At boot: allocates the two TOC buffers, reads `DATA\BUILD\TXR\BUILD.TOC` and `BUILD_CRS.TOC` into them, opens `game:\DATA\BUILD\TXR\BUILD.DAT` and `BUILD_CRS.DAT`, allocates the shared load buffer (r4, 0xC80000 from `sub_821066D0`) and the 10 MB staging ring, takes the three semaphores and starts the loader thread (the runner r3's second virtual, with the functor at `0x825F0B30`). The game sizes the TOC buffers from the entry counts built into the XEX (`0x825F0A90`, `0x825F0AA0`); ours (`hooks::NativeArchive_Init`, `src/game/archive.cpp`, `--native_archive`) sizes them from the `.TOC` files and reads them on the host (the same for the game's own files; the game's Init runs if they can't be read). The patch loader's wrapper (`src/hooks/patch_loader.cpp`) calls it, then changes the TOC entries of the ids it replaces. The functor's +20 gets a word of Init's frame the game never writes; ours keeps the frame and copies the same word. With the native Init the shared load buffer is `--archive_shared_buffer_kb` KiB (never less than r4; the game's size if the larger allocation fails). |
| `sub_8209D4D0` | `Archive::Shutdown` | Overridden | Frees the shared load buffer, the staging ring and the TOC buffers, and closes the two `.DAT` handles (a failed close: the read error). Called from `sub_82106800`. |
| `sub_8209D988` | `Archive::GetToc` | Overridden | r3 a file id: returns the `BUILD` TOC buffer for ids below 23009, else the `BUILD_CRS` one. |
| `sub_8209DF80` | `Archive::Load` | Overridden | r3 a file id, r4 the destination, r5-r8 options: reads the id's TOC entry (start sector, stored and decompressed size), checks `Archive::FindLooseFile`, and queues a read for the loader thread (`sub_8209DD38`). Ids at or above 23009 are in `BUILD_CRS`. r8 is a read size that overrides the TOC's stored size; every caller passes 0. A decompressed size of 0 means the entry is stored as is (no unpacking). |
| `sub_8209D9F8` | `Archive::FindLooseFile` | Overridden | r3 a file id (the game's, 0-24367): returns the loose file's path from the table at `0x825F0AB0`, or 0. Paths are relative (`DATA\TXR\MOVIE\OPENING.WMV`); the loose read (`sub_8209E0E0`) opens them under `game:\`. Only caller: `Archive::Load`. Returns a PATCH_DATA override's path first (`src/hooks/patch_loader.cpp`); else, with `--native_archive`, our walk of the table (`game::FindLooseFile`, `src/game/archive.cpp`). |
| `sub_8258C000` | `operator new` |  | r3 a size; returns the block (retries through the new handler when out of memory). |
| `sub_8209DD38` | `Archive::Queue` | Overridden | r3 a 40-byte request (`Archive::Load`'s): copies it into a free slot (`Archive::FindSlot`) at the end of the queue, under the queue's lock; wakes the loader when nothing was queued and no wake is pending. Returns the serial, or -1 when all 960 slots are taken. Serials count up to 0x7FFFFFFF, then start from 0. |
| `sub_8209E250` | `Archive::LoaderThread` | Overridden | The loader thread's body (no direct callers; started by `Archive::Init`; never returns). The game's: takes requests off the queue, reads them from a `.DAT` (`sub_8209DE20`, asynchronously, whole sectors) or a loose file (`sub_8209E0E0`), and unpacks a compressed one (`Ucl::Unpack`) while the next is read, alternating the two 5 MB halves of a staging ring. Ours (`--native_archive`, decided once at boot; the game's loop when the `.DAT` files don't open on the host): queue order. The next request's `.DAT` read runs on a host thread, into host memory, while the current one is unpacked or copied and its callback runs. The next request is marked as started where the game's picker marks it: before a compressed request's callback (except under flag 0x1, or a plain next request into the same destination), after a plain one's. Loose files are read through the game's read (`sub_8209E0E0`). No 5 MB limit. Stored UCL blocks go through the game's memcpy, bounced through the staging ring. Loads into the shared buffer that don't fit are refused (not written; the callback still runs). Callbacks get r3 the serial, r4 the data, r5 the size, r6 the context. Signals the idle semaphore when `Archive::WaitIdle` asked and the queue drained. `--log_archive` logs each load with its read, wait, overlap, unpack and callback times. |
| `sub_8209DED0` | `Archive::PickNext` |  | The loader's picker (r3 the previous request): finishes a plain previous request (`sub_8209D7A8`) before picking the next; a compressed one is chained to the next (`sub_8209DA70`) and finished after the next read. Not picked early when both have flag 0x1, or when the next one is plain and reads into the same destination. Ours: the native loader thread (`sub_8209E250`). |
| `sub_8209DA70` | `Archive::PickAndChain` |  | Picks the request after r3 (state 1, set up by `sub_8209D5B0`) and chains r3 to it (+84, r3 state 2); with none, r3 is chained to itself. |
| `sub_8209D5B0` | `Archive::SetUpRequest` |  | Sets up a picked request for its read. |
| `sub_8209D7A8` | `Archive::FinishRequest` |  | Runs the request's callback and frees its slot; VirtualFrees the data under flag 0x2 without 0x1000. |
| `sub_8209DE20` | `Archive::ReadDat` |  | Reads a request (asynchronously; completion `0x8209D928`) from `BUILD.DAT` or `BUILD_CRS.DAT` (byte offset = start sector << 11); a failed read calls `sub_8209AD48`. |
| `sub_8209E0E0` |  |  | The loose read (r3 a request slot): opens `game:\` + the request's path through the game's file class, seeks to the slot's +64, reads +68 bytes into +76, closes it and signals the read-done semaphore (`0x826AA748`). Our loader calls it for loose files and takes the semaphore back. |
| `sub_82292050` | `Ucl::Unpack` | Overridden | Unpacks a UCL stream (`uclpack` layout: 18-byte header, then blocks of BE decompressed size, stored size, data; a stored block is copied as is). Calls `sub_82292238` per block. Ours (`src/game/ucl.cpp`, host memory only) stops before writing past the expected size; the original checks a compressed block after unpacking it. Checked against 16 `BUILD.DAT` entries and their GUT Archive Tools dumps. |
| `sub_82292238` |  |  | Decompresses one UCL block. |
| `sub_820A0860` | `Archive::GetSize` | Overridden | r3 a file id: the TOC entry's decompressed size, or its stored size when that is 0. |
| `sub_820F2E58` | `Scenery::Create` | Overridden | The 248-byte course scenery manager (`docs/game_data.md`, "Courses"), stored at `0x826B51FC`; its draw settings (+196 the passes' mask 0x38435, +200 to +212 four floats), its texture provider at +228; then `Scenery::Init`. From `sub_82159798` (races) and `sub_82225548` (front end). |
| `sub_820F11F0` | `Scenery::Init` | Overridden | r3 the manager: stores it at `0x826B51F4` and clears its lists and fields (+172 and +176, the object last asked for, -1). |
| `sub_820F1310` | `Scenery::ClearGlobal` | Overridden | Sets `0x826B51F4` to 0. |
| `sub_82159798` | `RaceScene::LoadScenery` | Overridden | Scenery::Create, its manager kept at the scene's +0; Scenery::Setup (mode 1, one view or two in play mode 4, the course index's asset and record from 0x825F2E40) and Scenery::StartLoad. |
| `sub_8228C478` | `Race::CourseIndex` | Overridden | r3 x 3 + r4: the race's course index (place, variant). `CourseIndex` in `src/game/track_collision.cpp` (TrackCollision::Load calls it directly; the adapter stays for `sub_82159798`). |
| `sub_8228C488` |  |  | (r3 + 2) x 3 + r4: the front end's course index (scene, variant). From `sub_82229DD8`. |
| `sub_820F2EF0` | `Scenery::Setup` | Overridden | r3 the manager, r4 the 44-byte configuration: `Scenery::SetupPools`, then one 272-byte visible-area record per area at +224. Returns that block. |
| `sub_820F25B0` | `Scenery::SetupPools` | Overridden | Copies the configuration to +8 (mode 2 with one view takes `[[+40]]`); builds the light key table (+140, count +128) and the model key table (+168, count +156) from the course record at `[+36]`; sets up the five pools (sizes 60, 60, 3824, 88, 560; a pool whose flag is clear keeps the previous one's sizes). Pool 4's buffer is the shared load buffer (+188) when it's large enough; its data size is 0. |
| `sub_820F1EC0` | `Scenery::PoolSizes` | Overridden | The area and model counts and each pool's data size (mode 0: the sum, else the largest; models at most 16). The areas end at the first without lights. |
| `sub_820F13C0` | `SceneryConfig::ModelAsset` | Overridden | r3 the configuration, r4 an area, r5 a model: the model's id (the area's first id + r5), or -1 past its last. |
| `sub_820F1C90` | `Scenery::StartLoad` | Overridden | Loads the course set (pool 2); in mode 0 lists every area and model to load; with pool 0, its object too. |
| `sub_820F1DF8` | `Scenery::IsLoaded` | Overridden | Polled until the course is in: while +192 is set both lists all loaded (`SceneryList::LoadAll`), then the object last asked for loaded (or not in use). |
| `sub_820F23B0` | `CourseSet::Load` | Overridden | Loads set file 1 (`[+36]+12`) into a block of its own and set file 2 (`[+36]+8`) into the object, the last with the callback `CourseSet::OnLoaded`. |
| `sub_820F2148` | `CourseSet::OnLoaded` | Overridden | `Archive::Load` callback (r6 the set): `CourseSet::Parse`, then frees set file 1's block, then marks it loaded. |
| `sub_820F1900` | `CourseSet::Parse` | Overridden | Set file 1: entry 0 an XPR2, 1 a model, 2-7 lists of models. Set file 2: entry 0 the areas, 1 the light groups' textures and animations, 2 the light groups. |
| `sub_820F2188` | `AreaLights::Load` | Overridden | Loads an area's light file (id from the light key table by the object's key at +84) into its data with the callback `AreaLights::OnLoaded` (`sub_820F1AC0`). |
| `sub_820F1050` | `AreaLights::Parse` | Overridden | +80 = the light file's entry 0: the light set `Lights::FindNearest` reads. |
| `sub_820F2250` | `AreaModel::Load` | Overridden | Loads an area model (id from the model key table by the key at +64) into the manager's +188 (the shared load buffer) with the callback `AreaModel::OnLoaded` (`sub_820F1B78`). |
| `sub_820F10E8` | `AreaModel::Parse` | Overridden | Entry 0 into the model at +80, entry 1 into the XPR2 at +528; +56 and +60 point at them when there. |
| `sub_820F4428` | `Scenery::Update` | Overridden | Each update: the enabled camera passes set from their viewports (`sub_820AA460`); both lists cleared and filled from each view (`Scenery::CollectAreas`, then `CollectModels`), sorted and cut to +96 and +104 (`LimitLargeModels` between); loaded all at once (mode 0) or streamed; the visible areas (+216, +224) from the listed areas that are in and seen, with their listed models in and within viewport 0's far distance (each marked seen); streaming, the unseen released. 208-byte frame as the original's. |
| `sub_820F5F48` | `Scenery::Draw` | Overridden | Each frame's passes: the texture provider reset; the texture animations stepped and the visible models' animations applied (`sub_820F1038`, `sub_8257A460`) unless +196 has 0x4000; the set's XPR in slot 0; the sky (+196 0x10: the set's model, world the identity at the camera's eye, range 5,000 to 50,000), the set's model list (+528, 0x20: models within the view's far distance), the visible areas (`DrawArea`, 10 passes then 3), the set lists (`DrawSetLists`), the light groups (0x400) and the minimap after its clear (`sub_8209FB30`, `sub_820F5610`). The pass records are 24-byte tables at 0x825F2FE8 to 0x825F31B0. Our C++ through `hooks::NativeCourseScenery_Draw`, called by the frame state diff's wrapper (`src/debug/frame_state_diff.cpp`). |
| `sub_820FF4B8` | `TrackCollision::Load` | Overridden | Once a race: a 4-byte block into `0x826B5808` (operator new; its +0 then 4), `CollisionWorld::Setup` (`sub_820FF3A0`), the course index (place 1 for race layouts 8-10, else place 0 and the race data's +32), the mesh and the route freed and prepared, then loaded from the course entry's asset ids (`[0x825F2E44 + 8 x index]` +0 mesh, +4 route). |
| `sub_820F7680` | `TrackMesh::Load` | Overridden | r3 `0x826B57FC`, r4 the mesh id: a block of its size (`Archive::GetSize`, VirtualAlloc) into +4, `Archive::Load` into it with the callback `TrackMesh::OnLoaded` (`sub_820F6890`) and the mesh. |
| `sub_820F9D08` | `TrackRoute::Load` | Overridden | r3 `0x826B57F0`, r4 the route id: as `TrackMesh::Load` into +0, callback `TrackRoute::OnLoaded`. Returns 0. |
| `sub_820F8F30` | `TrackRoute::OnLoaded` | Overridden | `Archive::Load`'s callback (r6 the route): the route file's offsets made pointers (+12 sections, +16 corners, +20 the 12 lists; each table's count read again each entry, unsigned); for each set bit 0-11 of the race data's +24, the listed route slices' +24 raised (list +2 = 0) or +28 lowered to the listed values (items 8 bytes from the list's +4: section, slice, value; negative ones skipped); the route's +4 = the sections' slice counts summed; +8 = 2. |
| `sub_820FD5A8` | `WallQuery::IgnoresWall` | Overridden | r3 &the wall's kind, r4 &the template shape's word +112: whether the wall is left out of this race. Kind 2: the word is 2; 3: the word 0, race mode (race data +827892) 2 and the stage flags (race data +446052) without 0x20 and 0x40; 8, 9, 10: the word 2 or the mode not 2, else by the race data's +20 (0x10; 0x4 and 0x8; 0x20); 16-22, 30-41: `WallQuery::ModeSkips` or the race data's +4 (the layout) isn't the kind's (16-22: 0-6, 30-37: 11-18, 38, 39: 21, 22, 40, 41: 19, 20); 23: ModeSkips, else kept for layouts 4, 5, 7; 50-61: kept when bit (kind - 50) of the race data's +24 is set; any other kind is left out (r5 isn't read). |
| `sub_8213D278` | `AiPath::AddCornersAt` | Overridden | The first route corner listed on an entry's slice that the path isn't taking, ends past the slice and runs through the path's sections, added (joined to the last corner). |
| `sub_8213ADD8` | `AiPath::PreferredSections` | Overridden | A profile's list of preferred sections (ended by a negative), by its two bytes, or none. |
| `sub_82289118` | `TrackZones::Update` | Overridden | The HUD's 70 route zones (hard-coded ranges): road names and signs. Calls each zone's update in list order. |
| `sub_8209AD48` |  |  | Read error: ends in `sub_82292D50`, which shows the dirty-disc screen (`XamShowDirtyDiscErrorUI`). |
| `sub_82572370` |  |  | Reads a whole opened file into a buffer (r3 the file, r4 the buffer, r5 a pointer to the size); used for the TOCs and `DEBFONT.XPR`. |
| `sub_820CC048` | `Params::Load` | Overridden | The twelve `Archive::Load`s of BUILD 72-83 into their tables, the parameter object as context (callbacks `sub_820CBFE8`, `sub_820CBE48`, `sub_820C9B90` for 74-82, `sub_820CBB30`); r3 the last serial. |
| `sub_821744D8` | `RaceSounds::OnSceneStart` |  | Loads BUILD 22887, the loose `DATA\AUDIO\CAR_SE.XWB`, and starts the music (`Music::PlayRoaming`): the race sounds' state 1, message 4 (next state 38, or 24 in a replay). See `docs/audio.md`. |
| `sub_82094BB8` | `App::App` | Overridden | Vtables, four handler maps, App::Update as tick handler 8 and OnRunLoopEvent as listener 9 on the run loop, the state stack, camera (368 bytes), movie (312), sound manager, then App::StartUp. |  <!-- replaces --> |
| `sub_8228CEE8` | `SaveGame::Write` | Overridden | One of four functions (with `sub_8228CFA8`, `sub_8228D228`, `sub_8228D370`) that open the save, `TXR360:\TXR_DATA_1`: formats the save's display name with the local time and asks the save interface for the write (`sub_820A0678`, 129,200 bytes). Logged by `src/hooks/autosave.cpp`'s override, which calls our C++ for it with `--native_save_interface` (`src/game/save_interface.cpp`). |
| `sub_8228CDD0` | `SaveGame::DeviceState` | Wrapped | The save device's state. Logged with `--log_autosave` (`src/hooks/autosave.cpp`), as are the four below. |
| `sub_8228CE08` | `SaveGame::Status` | Wrapped | Logged with `--log_autosave`. |
| `sub_8228CE40` | `SaveGame::Pump` | Wrapped | The save's pump. Logged with `--log_autosave`. |
| `sub_8228CD98` | `SaveGame::Finish` | Wrapped | Logged with `--log_autosave`. |
| `sub_8228CFA8` | `SaveGame::Read` | Wrapped | Opens and reads the save. Logged with `--log_autosave`. |
| `sub_82113D28` | `SaveData::Clear` | Overridden | r3 the save: zeroes it and sets its defaults. |
| `sub_82113FB0` | `SaveData::NewGame` | Overridden | r3 the save: clears it (`SaveData::Clear`) and sets a new game's state, including the car unlock bits at +0x1985C (every car but CON_X, ECLI, S30, L86, T86 and BOSS00). Run by the title menu's new game and at boot on the empty saves. Sets the cut cars' bits after it (`src/hooks/unlock_cut_cars.cpp`, `--unlock_cut_cars`), whose override calls our C++ for it with `--native_save_data` (`src/game/save_data.cpp`). |
| `sub_82114278` | `SaveData::NewGameKeepCars` | Wrapped | r3 the save: a new game that keeps the garage (+6120), the word at +6116 and the unlock bits at +0x1985C (copies them out, runs `SaveData::NewGame`, copies them back). From the title menu (`sub_8221F568`). Sets the cut cars' bits after it (`src/hooks/unlock_cut_cars.cpp`). |
| `sub_82114D88` | `SaveData::Unlock` |  | r3 the save, r5 what to unlock (a switch of 42 cases), r6 its id. One case sets car r6's bit at +0x1985C if it isn't set yet; new unlocks are queued for the garage notifications. |
| `sub_8217F2A0`, `sub_82272370`, `sub_8224A0E8` |  |  | Build the car lists (the starter cars and the shop): for each of the 72 cars with its bit set at save +0x1985C, copy its specs (`sub_820C9C38`) into list 0 or 1 by spec byte +771 (0 for the road cars, 1 for CON_X and the rival cars). |
| `sub_820C9C38` | `Params::GetCarSpec` | Overridden | r3 a car id: returns its 8,432-byte record in the car specs (BUILD 72). |
| `sub_820C9C50` | `Params::GetWheel` | Overridden | r3 a wheel number: returns record r3 - 1 of BUILD 73 (the wheels), or 0 for 0 (the stock wheel). |
| `sub_820C9BA0` | `Params::GetCarParts` | Overridden | r3 the output (9 pointers), r4 a road car id: points into BUILD 74-82, the aero parts (strides 280, 280, 280, 280, 168, 168, 84, 108, 72). |
| `sub_820CBFE8` |  | Overridden | Load callback for BUILD 72: stores the car count (size / 8432) at params+56 and byte-swaps the records (`sub_820CBF90` → `sub_820CBF08`, one swap per block: `sub_820CA2A0` block 1, `sub_820CBC10` block 2, `sub_820CA780` engine stage, `sub_820CAA48` tire, `sub_820CB1F8` paint, `sub_820CB328` wheel). |
| `sub_820CB1F8` | `Paint::Swap` | Overridden | Swaps a car's paint block, and fills in each slot's second shade (+12) for solid and metallic paints (`docs/game_data.md`). |
| `sub_820C96C8` | `CarSpec::GetTire` | Overridden | r3 the spec, r4 the tire type (0-4), r5 the grade (1-5), r6 1 for the rear: returns tire 0 for type 0, else (type - 1) x 5 + grade. |
| `sub_821ED5D8` | `WheelShop::MaxInchUp` | Wrapped | r3 the tuning menu: how many inch-ups the wheel shop offers for the garage car it shows, by car id: 20 minus the stock rim diameter, at most 4, on the road cars (RX8 2, RX7 3, N180 4); 0 for CON_X, the cut cars and any id over 22. The cut cars get the same rule (ECLI 3, L86/S30/T86 4) with `--cut_car_wheels` (`src/hooks/cut_car_wheels.cpp`). |
| `sub_820C44C8` | `Tire::InchUp` | Overridden | r3 a tire (a copy), r4 inches: bigger rims with the same outer diameter; recomputes width, aspect ratio, rim width and grip (`docs/game_data.md`, "Tires"). |
| `sub_820C4698` | `Car::CopySpec` | Overridden | r3 a car object, r4 its spec: copies block 1 to car+2240, block 2 to +1888, the engine stage at level [car+1652] to +2880, paint to +3364, and the front and rear tire (with inch-up) to +3084 and +3176; +3876, +3880 the widths' change. |
| `sub_820C47A8` | `Car::Refresh` | Overridden | r3 a car object (car id at +12): `Car::CopySpec`, then the aero parts (`Car::ApplyAero`) and the front and rear wheels (+3268, +3316). 50+ callers (garage, shop, race setup). |
| `sub_820C4378` | `Car::ApplyAero` | Overridden | r3 a car object, r4 its `Params::GetCarParts` pointers: copies the aero part records at the levels in car+1740 to +1780 to car+3636 to +3875, through one getter per part (`sub_820CB5E8` ... `sub_820CBA30`; level 0 = no part). |
| `sub_820CB468` | `AeroPart::Swap` | Overridden | Byte-swaps a 28-byte part record after it's copied. |
| `sub_820C4360` | `Car::GetSpecSheet` | Overridden | r3 a car object: returns car+1888 (its copy of block 2), or 0. |
| `sub_820C2608` | `Vehicle::SetupFromCar` | Overridden | **Replaces the row at line 191.** r3 a car data, r4 a car: the car loader. The spec's first block's numbers copied in (dimensions, mass, tracks, center of mass, the collision box's corners with w 1.0, steering, brakes, ABS, the axles' cambers and differentials, suspension, the drive type, the axle numbers' index), the gearbox (a negative ratio made positive), the engine stage (rpm, torque, the 32-point torque curve copied again up to the rev limit x 0.0025 points: past 32 the copy runs on into the next fields, as the game's), the displacement from block 2's word +8; each axle's tire (`CarData::FillAxle`), the axle numbers' record (`[0x825F17CC + 4 x index]`, writable); `Vehicle::ApplyTuning`, `CarData::ApplySettings`; the car's flag 0x2: the brakes fade at once and the center of mass x 0.8; the axles' mounts (half the wheelbase ahead and behind, the ride heights, across the width change less half the track, a camber setting moving it by the lean, `sin`); copies (+1808 to +1816, +264 to +272, the ratios' words, +1424, +1600); `CarData::ConvertUnits`, `CarData::Derive`. A car with a tuning level past its table (the original reads its stack there; none the game makes) is set up by the original. Callers read neither r3 nor f1. |
| `sub_820C0B48` | `Vehicle::ApplyTuning` | Native | **Replaces the row at line 192.** r3 a car data, r4 the car: the tuning parts by level, each a table of the original's (seven entries a part, the engine stage's ten; separate turbo and NA tables): the engine stage (inertia, idle, mass at the front by the cylinders), the exhaust's mass, the computer and intake (torque, the curve's factor), the transmission (shift times), the drivetrain, the suspension (springs), the brakes, other wheels (3 kg off, the inch-ups), the weight reduction, the aero parts and body kits (road cars: `memcpy` of the kit's record to the stack, its flags pick parts 3 and 4); the tracks; the parts' mass moved onto the axles; clamps; the torque curve's dips raised by the computer's factor. |
| `sub_822B8A90` |  | Overridden | Returns [r3+8] (with r3 = car+1644: the engine stage level). |
| `sub_820A0A88` | `Shaders::LoadAll` | Overridden | At boot: every shared shader pair (BUILD 3-69 as 0-33, 22800-22810 as 1000-1005, BUILD_CRS 24256-24366 as 2000-2055) through LoadPair's C++, then the shared tables set; r3 and r4 left the two tables as SetSharedShaders leaves them. |
| `sub_820A09D8` | `Shaders::LoadPair` | Overridden | r3 the vertex file id, r4 the pair: both files placed back to back in the shaders' buffer (`[0x82694E14]` + the cursor at `0x826B19B8`, moved on), a 12-byte context (the two places, the pair), two `Archive::Load`s, the second with `Shaders::OnPairLoaded`. |
| `sub_821364B0` | `Glow::Record` | Wrapped | The glow (bloom) recorder in races: builds the cross-fade quad (pixel shader `E0D070FB58A4EA03`, the vertex color's alpha is the history weight at +8460) and the glow constants c33 (+8436/+8440, +8452 the glow strength, +8456, +8476).. Its +40 (set by `Glow::Glow` `sub_821370E8`, cleared by Record) makes the weight 0 for a frame: no history; set on camera cut ticks (`--reset_effects_on_camera_cut`, `src/hooks/post_effects.cpp`). |
| `sub_82134EC8` | `View::UploadPreviousViewProjection` | Wrapped | r3 the view. Records vertex c100 x4, the motion blur's previous view-projection: copied from view+8080 (this tick's) when view+48 is set (a pass that ran the game logic) and view+44 is 0, else from view+8144 (the previous tick's). The view moves the pair on after the logic pass, so it's the same matrix all tick. Read by the motion blur's vertex shader (`matOldWVPVS`, BUILD 9/67). (The motion blur's record, vtable `0x820087F8` slot 0: the post effects share a base with +36 the camera pass, +40 a first-frame flag it clears.) On camera cut ticks both matrices are the camera pass's for the call, so there's no camera motion (`--reset_effects_on_camera_cut`, `src/hooks/post_effects.cpp`). |
| `sub_820A3088` | `Matrix::RotateZ` |  | r3 out, r4 in, r5 &angle: out = in * RotZ. |
| `sub_820A0E18` | `Matrix::Copy` |  | r3 destination, r4 source, 4x4. |
| `sub_8257CC90` | `Matrix::LookAt` |  | r3 out, r4 eye, r5 target, r6 up: a row-vector view matrix, forward = target - eye. |
| `sub_8257CBC0` | `Matrix::Perspective` |  | r3 out, f1 field of view, f2 aspect, f3 near, f4 far. |
| `sub_8257CF28` | `Projector::Build` |  | r3 out, r4 eye, r5 target, r6 up, f1-f4 field of view, aspect, near, far: look-at * perspective * a fixed bias (a projected texture's matrix, e.g. the headlights). |
| `sub_820D02A8` | `Model::Draw` |  | Draws a model: a visibility test (`sub_8257AAE0`), then `Recorder::RecordObject`. |
| `sub_820D04B0` | `CarPart::Draw` |  | r3 the part (nothing if its model at +4 is 0), r4 the camera, r5 the world matrix; calls `Model::Draw`. |
| `sub_8215A788` | `Car::TickUpdate` | Overridden | r3 the scene's cars: each racer's model remade when asked (0x200; VaryCar for 0x2), posed: body matrix only under the cockpit camera (mode 2) on its viewport, else draw flags, gauges (+4984 speed, revs, boost, power, oil, water), body matrix, each wheel's spin and mount matrices, blur levels; the models no racer has let go. |
| `sub_820DA930` | `Car::DrawUpdate` | Wrapped | Draw's per-car update (r3 = car - 4288), on every pass: takes 1.0 off car+704 (the boost; the tick sets it again), then draws the car's parts. The boost is replayed from the logic pass on render-only passes (`src/subtick/per_frame_logic.cpp`). |
| `sub_820E4DC0` |  |  | r3 the dash: calls `Dash::PoseTachometer` when [dash+20] is set, then `sub_820E35C0` when [dash+2180] is. |
| `sub_820E3EB0` | `Dash::PoseTachometer` | Wrapped | r3 the dash, r4 the car, r5 the camera passes: poses the tachometer needle from `Dial::TachometerAngles`. |
| `sub_820E4178` | `Dash::PoseDials` | Wrapped | r3 the dash, r4 the car, r5 the camera passes: poses up to seven needles, each from `Dial::Angle`. |
| `sub_820D32D0` | `Dial::Angle` |  | A needle's angle from a gauge value. |
| `sub_820D3388` | `Dial::TachometerAngles` |  | The tachometer's two angles from the revs. |
| `sub_8211D4B8` | `UiMovie::Update` | Overridden | r3 the movie, r4 0 = advance a frame and draw, 1 = draw only. Runs the HUD, the race start countdown and the pause menus. Advancing is replayed from the logic pass on render-only passes (`src/subtick/per_frame_logic.cpp`), whose override calls our C++ for it with `--native_ui_movies` (`src/game/ui_movies.cpp`): the queued and looping animations applied (`sub_82585FD8`) and their times stepped, the ended ones taken off the queue. |
| `sub_8211CF58` | `UiMovie::DrawQueuedText` | Overridden | r3 the movie, r4 its text list (+0 the 128-byte items, +8 their count), r5 draw only: each queued text drawn and taken off, last first. The item copied into the frame (`sub_8211B0A0`); its matrix's origin is the text's place (`sub_820AB518`); the matrix's scales and the item's clip written into the text node (+28, +32, +40 to +52); the font's style built in the frame from the node (pivot, rotation, color times the item's, alpha, box, spacings, alignments, layer) with the page from the node's size flags (+76: bit 0 page 0, 1 page 1, 2 page 2, 3 page 3, 4 page 2 with glyphs at 0.65, none page 2). A scrolling text's x from `TickerText::Offset`, then `TickerText::Step` unless draw only. The text's page copied (`Strings::CopyPage`) and drawn (`Text::Draw`). |
| `sub_8211B9D0` | `TickerText::Offset` | Wrapped | r3 the movie, r4 the text's draw (+0 x, +8 width, +120 id): the x a scrolling text is drawn at, from its record in the movie's node map (movie+39884: +4 set, +8 frame count, +12 frames before it scrolls, +16 speed). Between ticks taken between the last two frame counts (`src/subtick/per_frame_logic.cpp`). |
| `sub_8211BB10` | `TickerText::Step` | Wrapped | r3 the movie, r4 the text's id: counts a frame on its record. Skipped on render-only passes (`src/subtick/per_frame_logic.cpp`). |
| `sub_821196D0` | `AudioManager::PlayCue` | Wrapped | From the AudioManager's 2D and 3D cue slots (`sub_82119808`, `sub_821197D8`; its vtable is `0x82008318`, so `MenuSound::Play`'s slot 10 is `sub_82119808`). Nothing is started while the menus' drawing is redrawn between ticks (`src/subtick/per_frame_logic.cpp`). |
| `sub_82210730` | `RaceHud::RunCountdown` | Wrapped | r3 the HUD: runs the countdown movie (+612) and stores whether it's still going in +436, which the countdown state's Update (`sub_8216AA40`) waits on. Called from that state's Draw (`sub_8216A1C8`), so on every pass; on render-only passes +436 keeps the logic pass's value (`src/subtick/per_frame_logic.cpp`): a replay after a race stayed in the countdown state, with the race HUD and the race's pause menu. |
| `sub_82225DE0` | `ParkingArea::DrawScene` (`CourseView::Draw`) | Wrapped | r3 the area (`[0x8280DE60]`): the draws' targets set; camera pass 0 enabled, viewport 0 looking from +592 at +608 (up y), near clip 0.01, far 5000, roll +664, zoom +668; `sub_8209F998`, `sub_8209F9F8`, then its scenery (+552: `sub_820F4428`, Scenery::Draw). Our C++ is `hooks::NativeCameraModes_CourseViewDraw`, called from subtick/per_frame_logic.cpp's wrapper (keep the rest of the existing row's text about the redraws). |
| `sub_8217DD48` | `GarageStage::Step` | Wrapped | r3 the stage's holder (+0 the stage, 6208 bytes, `VirtualAlloc`), r5 keep the camera's pitch in range: moves the camera around the car (`sub_82179EE8` → `CameraPass::Update`), turns and poses the car (`sub_8217A9D0`) and draws it on its stage (`sub_820C5BA0`, `sub_820C8238`). Called from the garage's and shops' messages, once a tick; drawn again between ticks with `--subtick` (`src/subtick/per_frame_logic.cpp`). The camera passes it updates are noted for the renderer's own passes (`CarTransforms_MenuSceneBegin`/`End`, `--ao`). |
| `sub_8217A620` | `PowerGraph::Draw` | Wrapped | f1 the graph's left x, f2 its base y, r6 a car data (+1280 the rev limit, +1292 32 torque points 400 rpm apart, +1420 their scale; r3 passed on, not read): the torque and power curves as line segments (`Line::RecordFlat`, `sub_82179558`). From `TuningScreen::DrawPowerGraph` (`sub_821DD790`, the tuning screen's update `sub_821E5010`) and the garage's car lists (`sub_8224E050`, `sub_8224E0E0`), once a tick. In the menus with --subtick each call is noted with a copy of the curve and drawn again on render-only passes (`src/subtick/per_frame_logic.cpp`): it flickered. |
| `sub_82585FD8` | `UiMovie::ApplyAnimation` | Overridden | The animation's tracks and sub-animations at time f1 on the node; whether it's still going. |
| `sub_82585C40` | `UiMovie::ApplyTrack` | Overridden | r3 the node, r4 the track (+0 its property id), f1 t: writes one word into the node. Some tracks add to the value instead of setting it. r5 and r6 the keys t is between; a key blends as a step, a line or a curve. Subtick's override (`src/subtick/per_frame_logic.cpp`: the adds once a tick; on render-only passes every word a track writes is put back after the outermost update has drawn, as the nodes are outside the bytes the replay restores) calls our C++ for it with `--native_ui_movies` (`src/game/ui_movies.cpp`). |
| `sub_82585560` | `UiMovie::TrackProperty` | Overridden | Property r3's descriptor, the table cleared and filled on first use. |
| `sub_82582D50` | `UiMovie::Child` | Overridden | The child r4 of a group or scene (the entry [+108] + r4). |
| `sub_82119D50` | `UiMovie::RestorePose` | Overridden | The live scene's nodes put back to the rest pose (common fields, then per type), groups and scenes recursed. |
| `sub_8210B140` | `ActionMappers::Update` | Wrapped | r3 the client list: each bound mapper's update (through `sub_8210C4A8`). `src/subtick/input.cpp` calls `hooks::NativeActionMappers_Update` (`--native_action_mappers`). |
| `sub_8210C4A8` | `ActionMapper::Update` | Wrapped | r3 the mapper: the raw values from the logical pad (`[+2880]`, both directions of values 0, 1, 4, 5; 2 and 6) and 14 of the listener's buttons, the six axes from pairs, then Rebuild. `src/subtick/input.cpp` calls `hooks::NativeActionMappers_MapperUpdate` (`--native_action_mappers`). |
| `sub_82209F78` | `MenuList::Update` |  | A menu list's update. |
| `sub_8209A1C0` | `TickHandler::Invoke` | Overridden | The delegate's slot 1 with r4 = the run loop. Wrapped by src/debug/frame_state_diff.cpp, which calls our C++ (hooks::NativeFramework_TickHandlerInvoke). |  <!-- replaces --> |
| `sub_820DC5C8` | `BlinkTimers::Advance` | Wrapped | Steps the blink timers; once a tick: skipped on render-only passes (`src/subtick/per_frame_logic.cpp`). |
| `sub_8215BE00` | `RaceOverlays::Run` | Overridden | The race overlays (25 objects at r3, e.g. the marker above opponents, the light trails): update (vtable slot 4) and record (slot 5). With `--subtick`, the update here on logic passes, the recording moved to just before `Race::DrawStep` on every pass (`src/subtick/per_frame_logic.cpp`, "Race overlays"); otherwise the original. |
| `sub_8215BE80` | `RaceOverlays::Record` | Overridden | Records the 25 overlays (slot 5) without updating them; from the paused handler `sub_8215C0A8`. With `--subtick` in a race, on logic passes it only saves the list, and the recording happens before `Race::DrawStep` on every pass, as for `RaceOverlays::Run`. |
| `sub_821281B0` | | Wrapped | World-space sprite list recorder (r3 = list, r4 = camera pass, its +144 used): the light trails. Corners blended between ticks. |
| `sub_82127C08` | | Wrapped | Single world-space sprite recorder (r3 = sprite, r4 = camera pass), reached through `sub_82128CF8`. Corners blended between ticks, except for the marker (blended by its centre in `sub_8212BDA0`). |
| `sub_8212BDA0` | | Wrapped | The opponent marker's overlay record (vtable slot 5; r3 = overlay, r4 = camera pass index): builds the sprite on the stack from its centre (overlay +176..+184, set once a tick) and axes facing the camera pass's eye. With `--subtick` the centre is blended between ticks for the call. |
| `sub_82102BB0` | `InputRecording::Next` | Overridden | r3 the record, r4 the player: the recording's record at its count (the cursor while a replay plays) copied out and the count stepped, while below 54,000; 1, else 0. From PlayerControl::Update only. |  <!-- replaces --> |
| `sub_821573E0` | `RaceCamera::Update` | Wrapped | The race mode's Update handler (`0x82157948` jumps to it): the race camera's tick (see "Race camera"). Wrapped for the rival intro's logo by `src/subtick/per_frame_logic.cpp`, which calls our C++ for it with `--native_race_camera` (`src/game/race_camera.cpp`). |
| `sub_8220F7B0` | `RivalLogo::Draw` | Overridden | Draws the rival's logo: with its entry's flag 8, its UI movie looked up and run, and flag 16 set when it's over. Kept for render-only passes by `src/subtick/per_frame_logic.cpp`, which calls our C++ for it with `--native_race_hud` (`src/game/race_hud.cpp`). |
| `sub_8246BD88` | `MoviePlayer::OpenFile` |  | The movie player's file open (through a vtable); calls `CreateFile`. |
| `sub_820AE840` |  | Overridden | The render thread's command that starts the boot movie. |
| `sub_82106540` | `Bgm::Load` | Wrapped | r4 a bank name: looks it up in the table at `0x820069B0` (`bgm_tmp_01`-`17`, `BGM_SYSTEM`) and loads its sound bank (BUILD 22970 + i) and wave bank (22988 + i), or `SB_SYSTEM_SE` (22885, 22886) for any other name, through the sound object at `[0x826B5960]` (vtable slot 4). See `docs/audio.md`. Who calls it, by return address: "Music" in `docs/audio.md`. Custom music rolls first, by the caller, and for a blocked song hands it another name from the same list (`src/hooks/custom_music.cpp`). |
| `sub_82173C70` | `Music::PlayRoaming` |  | r3 the scene: by its play mode (+9652, a copy of the race data's +827888), play modes 2, 4, 5, 6 play one of entries 1-5 of `0x82609334` with `sub_8258F558() % 5` (the game's random roll), other modes entry 0 (`bgm_tmp_06`). From `sub_821744D8` and `sub_82174668`. |
| `sub_821741B8` | `Music::PlayRequested` |  | r3 the scene: plays the music each bit at +9644 requests and clears it (0x40, 0x80, 0x100, 0x200-0x2000: "Highway and race music (slot 2)" in `docs/audio.md`). |
| `sub_821743B0` | `Music::RequestBattle` |  | r3 the scene: sets the music bit at +9644 for the opponent, by its record's (`sub_821172E0`) class byte (+35) and its id ("Highway and race music (slot 2)" in `docs/audio.md`). |
| `sub_82174AD0` | `RaceSounds::TickAfterBattle` |  | The race sounds' tick in state 30 (after a battle): the car sounds' tick, the music change steps (`docs/audio.md`), loading the win or lose music itself (entry 11 or 12 of `0x82609334`). |
| `sub_822624F0` |  |  | Plays `bgm_tmp_14` or `bgm_tmp_08` by comparing +9672 and +9668 of r31 (race end, by the custom music categories; not checked). |
| `sub_821B8580` |  |  | Plays one of the 17 `bgm_tmp_` tracks by a setting (`[[r31+32544]+740]`, 0 = `bgm_tmp_01`): the music select. |
| `sub_82175238` | `RaceSounds::Init` |  | Copies the race data's play mode (+827888) to the scene's +9652, allocates the seven car slots' engine bank buffers, makes the car sounds (`CarSounds::Init`) and registers the race sounds' handlers: (state, message) -> handler, next state, listed in "The race sounds" in `docs/audio.md`. |
| `sub_82118818` |  |  | Builds `data\audio\%s.xgs` and reads the XACT global settings (`TXR_XACT.XGS`). |
| `sub_8244D0A0` | `AudioRenderDriver::Register` | Overridden | r3 the driver object (callback argument +12, handle +16), r4 the mixer callback: `XAudioRegisterRenderDriverClient`. Reached only through a vtable. |
| `sub_8244D128` | `AudioRenderDriver::Submit` | Overridden | r4 the mixed buffer (descriptor from `sub_82448738`): `XAudioSubmitRenderDriverFrame`. |
| `sub_8244D188` | `AudioRenderDriver::Destroy` | Wrapped | Unregisters the client (`XAudioUnregisterRenderDriverClient`). |
| `sub_821199B0` | `AudioManager::AudioManager` |  | r3 the object (0x658 bytes), r4 the app, r5 the engine name, r6 the bank slot count: the XLAudio engine (XAudio, X3DAudio), the listener, the bank slots, the XGS load task (`sub_82118818`), its tick handler `AudioManager::Update` and app event listener `AudioManager::OnAppEvent`. Made by `sub_82119D08` from `sub_82094BB8` (`txr_xact`, 3 slots). Vtable `0x82008318`; its 33 slots are listed in `docs/audio.md`. |
| `sub_82119288` | `AudioManager::Update` |  | A run-loop tick handler: XACT DoWork, every playing sound's update (`Sound::Update`), finished sounds dropped. |
| `sub_821192F8` | `AudioManager::OnAppEvent` |  | An app event listener: on 5 every sound released, on 6 it registers again (suspend and resume, probably). |
| `sub_82118220` | `AudioManager::Load` |  | Vtable slot 4: r4 the slot, r5 the name, r6 a flag, r7 and r8 the wave and sound bank archive ids: a `BankPair` made into the slot and loaded. From `Bgm::Load`. |
| `sub_821182F8` | `AudioManager::Release` |  | Vtable slot 5: r4 the slot: its `BankPair` released. |
| `sub_82118368` | `AudioManager::IsLoading` |  | Vtable slot 6: r4 the slot: 1 while either bank isn't in. |
| `sub_821183D8` | `AudioManager::IsLoaded` |  | Vtable slot 7: r4 the slot: 1 once both banks are in. |
| `sub_82118448` | `AudioManager::IsEmpty` |  | Vtable slot 8: r4 the slot: 1 if it holds no `BankPair`. |
| `sub_82118C60` | `AudioManager::StopCue` |  | Vtable slot 13: r4 the slot, r5 the cue: every playing one-shot of that cue stopped. |
| `sub_82118D28` | `AudioManager::IsCuePlaying` |  | Vtable slot 14: r4 the slot, r5 the cue: 1 if one is playing. |
| `sub_82117FD0` | `AudioManager::GetCategory` |  | Vtable slot 29: r4 the name: the XACT category, -1 for none. |
| `sub_82117FD8` | `AudioManager::SetCategoryVolume` |  | Vtable slot 30: r4 the category, r5 the volume. |
| `sub_82117FE0` | `AudioManager::PauseCategory` |  | Vtable slot 31: r4 the category paused. Slot 32 (`sub_82117FE8`) unpauses it. |
| `sub_82117E70` | `BankPair::BankPair` |  | r3 the pair (0x70 bytes): its fields (`docs/audio.md`), then `BankPair::Load`. |
| `sub_82117A30` | `BankPair::Load` |  | Both banks read from the archive: slot 2 into the fixed buffers `[0x826B5968]` and `[0x826B596C]`, the other slots into new ones; the archive's callbacks make the XACT banks. |
| `sub_821174B0` | `Sound::Sound` |  | r3 the sound (0x18 bytes), r4 the slot, r5 the cue, r6 the bank interface: its cue holder (`Emitter::Emitter`) prepared. |
| `sub_821175A0` | `Sound::Update` |  | Plays the cue once prepared, applies its 3D, and plays a stopped sound again when its +9 is set. |
| `sub_82110180` | `AudioSystem::Init` |  | At boot (`sub_821066D0`): r3 the AudioManager into `[0x826B5960]`, the volume globals to 1.0, the music buffers (`[0x826B5968]` 3 MB, `[0x826B596C]` 512 bytes), `SB_SYSTEM_SE` into slot 0 (`Bgm::Load`), the car sounds' X3DAudio at `0x826B5970`. |
| `sub_821102B0` | `AudioSystem::Shutdown` |  | Slot 0 released and the music buffers freed. From `sub_82106800`. |
| `sub_8210FC00` | `CarSounds::Init` |  | The seven car audio objects (0x4F0 bytes each) into `[0x826B591C]` and the car submix voice into `[0x826B5924]` (6 channels, 48 kHz, its effect from `0x826065C0`). From `RaceSounds::Init`. |
| `sub_8210FE48` | `CarSounds::Release` |  | The seven car audio objects and the submix released. From `sub_82175198` (state 37, message 50). |
| `sub_8210FEC0` | `CarSounds::StopAll` |  | `CarSound::Stop` on each of the seven slots. |
| `sub_82173DE0` | `CarSounds::Tick` |  | The cars' tick, from the race sounds' ticks in states 38, 23 and 30: waits out scene+9656, skips the cars while the state bit 0x4000 is set or 0x20000 isn't, builds each car whose banks just loaded, then `CarSound::Update` for every race car; pauses the cars while the system UI flags `[0x826B7420]`, `[0x826B7424]` are set. |
| `sub_82174048` | `CarSounds::Build` |  | Builds every race car's audio object from its loaded banks and sets the state bit 0x20000. From the race sounds' ticks while scene+9648 is 1, and `RaceSounds::OnRollingStart`. |
| `sub_8210FFA0` | `CarSound::Update` | Wrapped | r3 the car audio object (the car at +400): its 3D (`sub_8210E4D8`), engine (`sub_8210E958`) and `car_se` parts; the submix's effect by the car's tunnel flag. See "Car sounds" in `docs/audio.md`. Online, a car with +6148 0x80 (the peer's) but not 0x01 has 0x80 cleared for the call, so only this PC's car takes the player's path (`src/online/car_audio_log.cpp`); with `online_log`, logs each object's car once. |
| `sub_8210E4D8` | `CarSound::Update3D` |  | X3DAudio for the car from the camera; every output level times the effects level `0x82606BC0` (the cockpit view: unpositioned, 0.4 times it). |
| `sub_8210E958` | `CarSound::UpdateEngine` |  | The engine's two banks of four layers, crossfaded and pitched by rpm and throttle on the set's curve block. |
| `sub_82174668` | `RaceSounds::TickDriving` |  | The race sounds' tick in state 38: builds or ticks the cars, then the music change steps (`docs/audio.md`), with `Music::PlayRoaming`. `sub_82174890` (state 23, a battle), `sub_82174DE8` (17) and `sub_82174FF0` (10) are the same with `Music::PlayRequested`; only 38, 23 and 30 tick the cars. |
| `sub_821737C8` | `RaceSounds::FadeMusic` |  | One fade step: the music level (`0x82606B74`) down by the saved level (`0x82606BBC`) x 0.1, the Music category set; 1 once at 0. |
| `sub_82173888` | `RaceSounds::RestoreMusicLevel` |  | The music level back to the saved level, the Music category set. |
| `sub_821739A8` | `RaceSounds::Pause` |  | Message 29: every car slot paused and the Music category paused. |
| `sub_82173A40` | `RaceSounds::Unpause` |  | Message 29 in the paused states: the cars resumed (slot 0 seven times, as `RaceSounds::ResumeCars`) and the Music category unpaused. |
| `sub_82173AC0` | `RaceSounds::StopCars` |  | Messages 31, 49, 58: every car slot paused; the music plays on. |
| `sub_82174A60` | `RaceSounds::OnBattleOver` |  | Messages 34, 36 and 19: the effects level x 0, the cars' tick, the music level saved, a music change asked for. |
| `sub_82173900` | `RaceSounds::TickLeaving` |  | State 37's tick: once, cue (2, 0) stopped and every car slot paused. |
| `sub_821078D0` | `Mode::Create` | Overridden | r4 the type (1-12): its mode from operator new built by its constructor (11, out of range or no memory: 0). |  <!-- replaces --> |
| `sub_8214D900` | `SystemUi::Update` |  | The sign-in UI and system message box flags (`[0x826B7420]`, `[0x826B7424]`) around `XamShowSigninUI` and `XamShowMessageBoxUI`. |
| `sub_82582450` | `XLAudio::InitAudio` |  | `XAudioInitialize`: 6 channels, 48 kHz. |
| `sub_825828F0` | `XLAudio::CreateEngine` |  | r4 a game file (the XGS): `XACTCreateEngine` (`sub_825A4B68`) and Initialize with its contents. |
| `sub_8257C880` | `XPR::Create` | Wrapped | r3 the XPR object, r4 the loaded file: checks `XPR2`, copies the header to normal memory and the data to physical memory, relocates each `TX` resource (`docs/game_data.md`, "XPR2 loading"). Object: +0 header, +4 its size, +8 data, +12 its size, +16 records, +20 record count. The wrapper knows an id's packs by their header bytes and hashes each texture's content before the original runs, then registers the textures the texture library replaces or adds with the renderer, after the original has relocated them (`src/hooks/texture_library.cpp`; `docs/game_data.md`, "Texture library"). |
| `sub_8257CA30` | `XPR::GetTexture` |  | r3 the XPR object, r4 an index: that resource's header; an index past the end gives resource 0. |
| `sub_8257C7A0` | `XPR::FindTexture` | Overridden | r4 a name: the first record whose name matches (`_stricmp`) gives the header + its offset; 0 with no records, no name or no match. |
| `sub_8257C9C0` | `XPR::Release` | Overridden | The header block through FreeLater, the data block through FreePhysicalLater (`0x807F0000`), every word cleared. |
| `sub_82354AC8` | `TextureHeader::Relocate` | Overridden | r4 added to +32 above its low 12 bits, r5 to +48 when the texture has more than one mip level. r3 left the level count. |
| `sub_82573B80` | `Memory::Alloc` |  | r3 a size: page-aligned memory, tagged `XLMM`. |
| `sub_82573CC8` | `Memory::AllocPhysical` | Overridden | r3 bytes, r4 XMemAlloc's attributes: under the memory blocks' lock (`0x8296E198`), `XMemAlloc((r3 + 8191) & ~0xFFF)`, its 4 KB header `XLMM`, kind 2, countdown 1; the block after it, or 0. |
| `sub_8257A150` | `XPRList::XPRList` | Overridden | Vtable `0x82069A94`, the vector cleared, r4 slots (-1: 64) reserved and assigned empty (Reserve's and Assign's C++, the value on the host). |
| `sub_8257A018` | `XPRList::Set` | Overridden | r4 the slot, r5 the texture: stored; a slot past the list's size or room (or no storage) runs the original, which grows it.|replaces `sub_8257A018` |
| `sub_82579FB8` | `XPRList::Get` | Overridden | Vtable slot 3: r4 a slot, its XPR or 0 (no storage, past the size). |
| `sub_825797A8` | `XPRList::GetTexture` |  | r4 the XPR's index, r5 the texture's: `XPR::GetTexture` on that XPR. Vtable +20 (and +24, +28). |
| `sub_82579808` | `XPRList::FindTexture` |  | r4 the XPR's index, r5 a name: `XPR::FindTexture`. Vtable +32. |
| `sub_8257C238` | `Model::Load` | Overridden | r4 the mesh file, r5 an XPR2 file or 0: `Model::Release`, `Mesh::Parse`, the XPR made (`XPR::Create`) and set in the XPR list's slot 0 (slot 4 of its vtable; +48 = the list); then each skinned mesh's weights rounded to thousandths (x 1000 + 0.5 fused, truncated, x 0.001), each vertex's last weight 1 less the others. Returns the shape count. |
| `sub_8257BD58` | `Mesh::Parse` | Overridden | The `00 15 00 00` version (else `Version Error %x`), `Mesh::LoadShaders`, the header (the file up to its vertex data) copied to `Memory::AllocVirtual`'s block (+16) and its offsets made addresses (+28 to +44, the meshes' +396 to +408 and their weights', the materials' +384), the skeleton and track sets from its sections (with header +76), the float4 set always; with shapes, the vertex data into `AllocPhysicalEx(size, 0, -1, 4, 0x404)` (+20) and each mesh's buffers (one when skinned) and materials' buffers relocated. Its memcpys keep the original's return addresses. |
| `sub_8257A620` | `Mesh::LoadShaders` | Overridden | Loads the mesh file's vertex and pixel shaders (`XPhysicalAlloc Error Vertex Shader` / `Pixel  Shader`). |
| `sub_8257AE50` | `Model::RecordShape` | Overridden | r4 a shape, r5 the group, r6 whether to set the shaders, r7 a pixel constant (c76) or 0, r8 a vertex scale (c86) or 0. 0 with no materials; else a chunk: header (10), the vertex declaration, the streams (11; two for types 9 and 10 or a third of 6) and a skinned mesh's indices (22), sampler state 28 of samplers 0-3; per material the shaders (own pair or shared), vertex c9-c13 (the textures' colors from the model's float4 track values, then the material's color, the material animation and the model's slot-1 hook with the blend index's frame address), pixel c63-c67, blend (the table at `0x8264EC14`), render states 96/100 (group 0) and 56, the textures (XPR list slot 5) and their sampler states, the environment textures (slots 6 and 5), c86 and c76 with their defaults put back after the draw (12, 18); command 36. Returns the header slot. A 304-byte frame as the original's; its arguments saved in the caller's frame. |
| `sub_8257BA38` | `Model::RecordShapeDepth` | Overridden | r4 the shape, r5 the group, r7 a mask, r8 the alpha flag: 0 for a group without materials; else one chunk: the depth declaration (10, `sub_8256F4F0` of the mesh's +260), stream 1 (11: +320, or a skinned mesh's +412, stride +264), pixel c43 from 0x8264EA70, a skinned mesh's indices (22, its +408's +20), then each material passing the mask (its +404) and the alpha flag (its +388): render states 100 (+112) and 56 (+344), its indices (12, &+352), the draw (18: +348, +340); 36. Model::MaterialCount called before each material, as the original.|replaces `sub_8257BA38` (`Model::RecordShapeUntextured`) |
| `sub_820CEA60` | `Model::RecordMaterials` | Overridden | A car part's shape (r3 the part model, r4 the shape, r5 the group, r6 whether to set the shaders): 0 with no materials; else a chunk: header (10), the vertex declaration, the streams and skin indices (as RecordShape's); per material the shaders (own pair, or the shared pair: 1005 when the part's +440 is set, 1000 for 1004), blend (the table at `0x825F1854`), vertex c9-c13 (four (0, 0, 0, 1), the textures' colors from the float4 track values, the material's color), pixel c63-c67, render states 96 (group 0), 48 (0 with `[0x826B4DE4]` set), 100 and 56 (2 and 6 swapped with `[0x826B4DE0]`); the textures: none (4 unset) for an untextured own pair; for shared pairs 1000/1004 the vinyl sheet (+444), 1001 the XPR list's, 1002 the XPR list's and the vinyl sheet, 1003 the XPR list's with the part's +460 for the id +436 names, the others none; for own pairs category 3 the part's +452 (one texture), category 5 `CameraPasses::RenderTarget(0)` (one texture), else +456 (with +432) or +460 (first id +436's) for every sampler, else the XPR list's; with their sampler states; sampler 6's environment texture (`[0x8296DD50]` or XPR list slot 6) and states 16, 20, 36 when bit 4 of +104, an own pair or category 1, 2, 7, 9, 10; the draw (12, 18); command 36. Returns the header slot. A 288-byte frame as the original's. |
| `sub_820CE7B8` | `Model::SetVinylTextures` | Overridden | r4, r5 to the part's +444 and +448. |
| `sub_820D5B70` | `CarModel::LoadExterior` | Overridden | The 3,696-byte set-up copied to +32, a new vinyl sheet (`Texture::Create`, A8R8G8B8 at the size at `0x825F2520`, into +6684, +6688), the team emblem into sticker group 7's first record (kind 9) for blocks 18 and up, set a or b by `[[+7256] + 8]`, then `LoadDecals`. |
| `sub_820D5680` | `CarModel::LoadSetA` | Overridden | Node file 892 + 226 x block and body XPR2 890 + 226 x block, each into pages of its own (`CarModel::AllocPages`); a size of 0 isn't loaded (the body's slot then empty). |
| `sub_820D5768` | `CarModel::LoadSetB` | Overridden | Node file 11062 + 197 x block through `LoadSlot::Load`, body XPR2 11060 + 197 x block into the shared buffer (no size check). |
| `sub_820D57F8` | `CarModel::LoadDecals` | Overridden | The six vinyl layers (record layers 0-5; id + 162 for 0-2, + 188 for 3-5) into +4092, then the 48 stickers from the last (groups of six: record layers 18, 12, 24, 30, 48, 42, 36, 6; id + 382, or the id itself for kind 9) into +4380, through `LoadShared`; a negative index leaves the slot empty. +4088 = 2, or 3 when nothing was asked for. Returns 1. |
| `sub_820D53F8` | `CarModel::OnDecalLoaded` | Overridden | The request's slot (a layer's, else a sticker's) marked arrived, `Vinyl::DrawDecals`, the slot reset; once no decal slot (either of a record's two) is loading, `Vinyl::ClearCorner` and `Vinyl::Compress`, +4088 = 3. |
| `sub_820D5C30` | `CarModel::SetVinylTextures` | Overridden | r3 a cockpit body: its six part models (+688) given its car model's sheet (`Model::SetVinylTextures` with +6684, +6692). |
| `sub_820D0620` | `LoadSlot::LoadShared` | Overridden | The same into the car scene's shared load buffer (`[0x826B2B24]` +5008, its size +5012) when the asset is smaller than it, else state 1 (empty). |
| `sub_820D0588` | `LoadSlot::Load` | Overridden | r4 the asset id, r5 the context, r6 the callback: into its own pages (VirtualAlloc of the asset's size); state 2 and 1, or state 1 (empty) and 0 for a size of 0. |
| `sub_820D7660` | `CarInterior::Load` | Overridden | The 120-byte set-up copied to +28; for set b the parts (11060/197/190, or set c's 19925/55/49 under a cockpit) then the accessories' slot 1 with the record's accessory and +116; for set a (890/226/219 or set c's) then slot 1 for 0 to 2, each answer's +808 = 0. |
| `sub_820D73E0` | `CarInterior::LoadParts` | Overridden | Six ids from r4 + block x r5 + r6 into +160 through `LoadShared` (callback `0x820D7228`). |
| `sub_820E6CA8` | `SceneWheels::SetUp` | Overridden | The 156-byte record copied to +32; the defaults row (44 bytes at `0x82004490`, by the block, or 45 + `[[+16776]]` for a traffic record of kind 3) into +112 to +152 (+120, the caliper texture, only when the record's +100 is 0); copied back to r4; `Wheels::BlockDefault` for blocks 18 and up with both wheel numbers -1; +148, +152 = the number isn't 190 when not negative; pool 5 of `[0x826B2B20]` claimed and got, +28 it, its +24 the car model (or +3264 the traffic record), `ScenePools::SetUp`. A record with +100 set and no car model runs the original (it reads the block through 0). |
| `sub_820D3620` | `Wheels::BlockDefault` | Wrapped | r3 a model block (18-44), r4 and r5 the front and rear wheel numbers: sets them to a fixed wheel per block (AD00 for the four cut cars, TA03 for BOSS00, wheel 18 for CON_X). The ECLI keeps -1 (its own stock wheel), and the L86, S30 and T86 get the BOSS00's wheel, or -1 with `--cut_car_steelies` (`src/hooks/cut_car_wheels.cpp`, `--cut_car_wheels`). |
| `sub_820D8DD8` | `Wheels::SetUp` | Overridden | The 156-byte record copied to +28, `Wheels::PickSetA` or `Wheels::PickSetB` by the model set (set a's in the parking area with `--parking_area_garage_wheels`, `src/hooks/parking_area_wheels.cpp`; without `--native_car_models` the original runs with the model set at 0 for the call), then for the front and rear the tire (581, or 583 when the record's +116 is set), the part and XPR2 (by their slots' ids) and the caliper (886), through `LoadShared`. |
| `sub_820D8860` | `Wheels::PickSetA` | Wrapped | Front and rear wheel XPR2 (+2144, +2168) and set a's wheel part (587 + 3i, the detailed rim, nuts and `punch` shapes) at +1168, +1192 from the wheel numbers at +44 and +60 (-1 stock: wheel = model block if <= 19, else AD00). With `--cut_car_steelies`, the L86, S30 and T86's stock wheel becomes the LORRY's after it (`src/hooks/cut_car_wheels.cpp`). |
| `sub_820D8900` | `Wheels::PickSetB` | Wrapped | The same with set b's wheel part (588 + 3i, the race's simple wheel: `B0`-`B2_12/20`, `B_space`) at +1168 and +1192; traffic (+28 = 3) uses wheel 20 + `[[r3+3264]]`. Wrapped like `sub_820D8860`. |
| `sub_82225548` | `ParkingArea::SetUpScene` | Wrapped | The parking area's course scenery (`Scenery::Create`) and car scene: `CarScene::SetUp` with set b (1) and seven car models, as the race's. `--parking_area_garage_wheels` is taken here for the scene (`src/hooks/parking_area_wheels.cpp`). |
| `sub_8215A250` | `Race::SetUpCarScene` | Wrapped | The race's car scene: `CarScene::SetUp` with set b (1). The parking area's garage wheels are turned off for the scene. |
| `sub_8217E9F0` | `GarageStage::SetUpCarScene` | Wrapped | The garage stage's car scene: `CarScene::SetUp` with set a (0). The parking area's garage wheels are turned off for the scene. |
| `sub_820E8250` | `WheelPoints::SetUp` | Wrapped | r3 the points' links: the tires, both calipers and, by the car scene's +4 (the model set), the loaded wheel part linked to `rims_a` (set a's shape names at `0x825F2964`) or `rims_b` (set b's at `0x825F2980`). Run with the car scene's +4 at 0 in the parking area with `--parking_area_garage_wheels`. |
| `sub_820ECA60` | `SceneWheels::Draw` | Wrapped | r3 the scene wheels: `sub_820EC7A0` when its +40 is set, else `sub_820EC668`; both step the calipers, tires and, by the car scene's +4, `rims_a` or `rims_b`. Run with the car scene's +4 at 0 in the parking area with `--parking_area_garage_wheels`. |
| `sub_820D6498` | `CarInterior::LoadSetCBody` | Overridden | The 144-byte set-up copied to +28; node file 19927 + 55 x block (`LoadSlot::Load`, +176), body 19925 + 55 x block into the shared buffer (+400), six parts by the record's choices (body id + choice + 3, 16, 19, 31, 36; the cabin + 35) into +536. The original's message for an empty node file, formatted into its frame and read by nothing, is left out. |
| `sub_820D3D18` | `Vinyl::DrawDecals` | Overridden | Each arrived layer and sticker (state not 0, 1, 2): decoded (`TGA::CreateImage`), its file released, drawn (`DrawDecal`: a 1,024 x 1,024 layer as region 9 at scale 1; layers 0-2 into layer 0's kind's region; 3-5 into regions 1 and 2; stickers into their record's region, mirrored by it), its pixels freed; DrawDecal's arguments in a 368-byte frame as the original's. A decal whose region is past 9 runs the original. Returns 1. |
| `sub_820EE4A8` | `Vinyl::DrawDecal` | Overridden | r3 the region (table `0x825F2A00`; past 9 the original), r4 mirrored, r5 to r7 the TGA header by value, r8, r9 the offset, f1 the angle; the caller's +96 the scale, +116 the pixels, +132 the sheet's data: the decal's corners through `DecalCorner` (center the decal's, offset less the center plus half the region), texels the decal's corners (left and right swapped when mirrored), two triangles into the region (the sheet's pitch `[0x825F2520]` x 4), in a 400-byte frame as the original's. |
| `sub_820D3920` | `Vinyl::ClearCorner` | Overridden | The sheet's bottom-left corner (sizes at `0x825F2520`, read from memory) cleared row by row. |
| `sub_820ECCC8` | `Vinyl::Compress` | Overridden | A DXT5 texture (`0x1A200054`) the sheet's size; both surfaces locked (the sheet's read-only) and described; `XGCompressSurface` (its arguments past r10 in a 272-byte frame as the original's: the source format, no rect, flags 1; f1 0.0); unlocked, released; the old sheet freed (`Texture::Free`) and the new texture in its place. |
| `sub_820ECB40` | `Texture::Create` | Overridden | A 52-byte header (VirtualAlloc, cleared), `XGSetTextureHeader` (1 level, usage 2; its stack arguments in a 160-byte frame as the original's), the data (`XPhysicalAlloc(size, -1, 0, 0x404)`, cleared), `Resource::Relocate`. Returns 1. |
| `sub_820ECC58` | `TGA::CreateImage` | Overridden | A reader in a 208-byte frame (as the original's): constructed, loaded, `TGA::ToARGB`, its header copied out, destroyed with the file kept. Returns 1. |
| `sub_820EE8E8` | `TGAReader::Load` | Overridden | 5 while it holds a file; else the size and file kept, `TGA::ParseHeader`, `TGA::Decode`. |
| `sub_820EEA68` | `TGA::ParseHeader` | Overridden | The file's 18-byte header, its 16-bit fields little-endian. Returns 0. |
| `sub_820EEFD8` | `TGA::Decode` | Overridden | 24 or 32 bits only (else 4); the pixels allocated (w x h x 3 or 4) before the type is checked; type 2 copied from byte 18, type 10 `TGA::DecodeRle`, others `OutputDebugStringA` and 4. |
| `sub_820EEF28` | `TGA::DecodeRle` | Overridden | Type 10: a count byte, bit 7 set one pixel repeated count + 1 times, else count + 1 raw pixels (3 or 4 bytes by the header's depth), until the pixels decoded reach width x height - 1 (a 1-pixel image decodes nothing). Its two packet helpers (`sub_820EEC18`, `sub_820EECC8`, only called from it) are done in line. Returns 0. |
| `sub_820EED78` | `TGA::ToARGB` | Overridden | New pages of top-down ARGB words from the bottom-up rows; 24-bit pixels get alpha 255. |
| `sub_820EDF38` | `SoftRaster::DrawTriangle` | Overridden | The vertices sorted by y (ties keep their order), rows from int(y + 0.5); the long edge's split at the middle row; each row's ends at i / n (fused as the original), their texels at (i + 0.5) / n corrected to the end pixels' centers, then `DrawSpan` with the texel-centers flag. |
| `sub_820EDC70` | `SoftRaster::DrawSpan` | Overridden | One row: the ends in either order (the right one left out), the texels 0.5 less with the flags' top bit (the caller's stack +84), clipped at the left and right with the texels moved along, each pixel's texel at i / n (`BlendPixel`). |
| `sub_820ED0D0` | `SoftRaster::BlendPixel` | Overridden | r3 the image, r4 where the canvas' address is, r5 the region (+8 pitch), r6, r7 the pixel, r8 the texel's two floats: the texel sampled (`SampleTexel`), skipped at alpha 0, else mixed over the canvas pixel by its alpha out of 256 (red and blue each product shifted down first, alpha and green together). Returns the texel. |
| `sub_8218C240` | `PostRace::Check` | Overridden | Post-race check: once loaded (+9608), waits for a counter (global at `0x826C7EC4`) to reach 60 before setting the next state at +9604. The 60 is 1 here (`src/hooks/post_race.cpp`; its setting is hidden, fixed at 1): with 60, the screen stays black after quest races on fast hardware. It's also the garage top's load step, run on every entry to the garage (`docs/menus.md`); r3 is the garage top's handler object, which autosave notes. |

## Font

The text font (BUILD 22656, `docs/game_data.md`, "Font"). The font object
holds its descriptions (one per font, picked by the style's +60, and +108
for the second pass a style can ask for at +112), its style at +16, the
current description at +36, and the shaders: vertex declaration +8368,
vertex shader +8372, a pixel shader per channel at +8376.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_821089D8` | `Font::CreateShaders` | Overridden | The vertex declaration from the elements at 0x825F3280 (+8368); the vertex shader compiled from `[0x825F32C0]` (`main`, `vs_3_0`, flags 0) and made (+8372); the four pixel shaders from the sources at 0x826B58E4 (`ps_2_0`) (+8376..). Each compile's buffer: slot 3 for the code, slot 2 released. D3DXCompileShader's stack arguments at the 160-byte frame's +84 (errors out, +100) and +92 (0); the buffer out +96.|replaces `sub_821089D8` |
| `sub_82109280` | `Font::LoadSheet` | Wrapped | r4 the container, r6 the description it fills: +0 the glyph table's header, +4 its entries, +8 the XPR, +12 the texture, +16/+20 the texture's width and height (`sub_822A3160`, level 0), +24 1. Reached only through a pointer. The wrapper puts 576 x 928 there for a sheet that is an exact multiple of that size, so a larger sheet maps like the original (`src/hooks/font.cpp`). |
| `sub_822A3160` | `Texture::GetLevelDesc` |  | r3 the texture, r4 the level, r5 the description: width at +24, height at +28. |
| `sub_8210A530` | `Font::Draw` | Overridden | r4 the style, r5 the text: Font::SetParams, the page from the style's +60, Font::DrawPass (recompiled) pass 0; with the style's +112, again on the page at +108, pass 1.|replaces `sub_8210A530` (`Font::DrawText`) |
| `sub_8210A020` | `Font::DrawPass` | Overridden | r4 the text, r5 the pass: nothing for no text or no glyphs (Font::CountGlyphs); one chunk on the command list: a first slot (kind 5), SetTexture (the page's), render states 60 1, 72 6, 76 7, 308 0, 56 0, the scissor (31, the clip rectangle as halfwords) or 200 0, sampler 0's states 24 2, 20 1, 16 1, the vertex declaration (10) and shader (8), each channel's vertices inline (21, 144 bytes a glyph, CommandList::AllocateBytes), the glyphs (BuildVertices, or `sub_82109EB0` for pass 1), each channel's pixel shader (9) and DrawPrimitiveUP (19: triangle list, 6 a glyph, stride 24), 308 1, 36; then the render queue's slot 4 with the first slot, the style's +116 + 1 and f1 0.0 (-1000.0 for pass 1).|replaces `sub_8210A020` (`Font::BuildText`) |
| `sub_82108330` | `Font::CountGlyphs` | Overridden | r4 four counts, r5 the text: each character but spaces, `\n` and color codes counted in its glyph's channel (page breaks too). Returns the length.|replaces `sub_82108330` |
| `sub_82109BD0` | `Font::BuildVertices` | Overridden | r4 the text: the lines counted (to a page break), each line from Font::LineX and LineY; every character to the end: a space moves x on, `\n` starts the next line, 0xFFD6 the style's color, 0xFFF6-0xFFFF the font's colors (+8336), others Font::AddGlyph (and the second pass's point at +64 + 8i); x on by (advance + spacing) × the scale. A turned text calls `sub_82109910` first. Returns 0.|replaces `sub_82109BD0` (`Font::LayOutText`) |
| `sub_82109EB0` | `Font::LayOutPositioned` |  | Like `Font::LayOutText` with each glyph's position taken from the font's table at +64. |
| `sub_82109680` | `Font::AddGlyph` | Overridden | r6 the character, r7 the color, f1/f2 the top left: six vertices at its channel's write pointer (0x826B58BC), the cell's place in the sheet (columns = sheet width / cell width) as u, v; clipped (kept: the pointer on 144 bytes; dropped: its count down) or, turned, each vertex through `sub_82109088` (recompiled). A cell width of 0 runs the original.|replaces `sub_82109680` |
| `sub_82108DB0` | `Font::ClipGlyph` | Overridden | r4 a glyph's six vertices: 1 with no clip rectangle; 0 when wholly outside; else each vertex outside moved to the edge, its u or v by the same distance / the scale / the sheet's size.|replaces `sub_82108DB0` |

## Fixed time step

The game never measures elapsed time. Each pass of `App::Run`
(`sub_8209A8F0`) is assumed to be 1/30 s, so running the loop at 60 fps
doubles game speed. Functions that load the step as a float constant from
`.rdata` (`1/30` at `0x820029C4`, `1/60` at `0x820029C0`):

- 1/30: `sub_820B1678`, `sub_820B8BC0`, `sub_820BFF88`, `sub_820C2208`,
  `sub_8210DBE8`, `sub_8210F390`, `sub_8211F6F0`, `sub_82129DE0`
- 1/60: `sub_820B0DD0`, `sub_8226F9D8`, `sub_82153E40`, `sub_821E6F28`

Not all of these are time steps. `sub_8226F9D8` and `sub_821E6F28` are HSV to
RGB conversions: 1/60 turns a hue in degrees into its sector, so halving
`0x820029C0` swapped the car paint colors (green and blue). `sub_820B0DD0`
is the car's creation (its first step length, car+0x930). `sub_820B1678`
uses 1/30 as "per counted step".

Every load of those two floats in `.text` was checked (2026-10-17, a
`lis`/`addi`/`lfs` scan of `default.xex.decrypt`): only these functions read
them, each with one `lfs` (`sub_820B1678` at `0x820B173C`, `sub_820BFF88` at
`0x820BFF90`, `sub_8226F9D8` at `0x8226FA30`, `sub_821E6F28` at
`0x821E6F80`). The neighboring floats (`0x820029B0` to `0x820029CC`) are
separate constants.

Also loaded, and not yet checked:

- 30.0 at `0x82000D54` (22 functions): `sub_820A9DE0`, `sub_820AA040`,
  `sub_820C5BA0`, `sub_820DC8E8`, `sub_820DCD88`, `sub_820DD298`,
  `sub_82110C18`, `sub_821121F0`, `sub_82121920`, `sub_82164500`,
  `sub_8222BE40`, `sub_82450A78`, `sub_82467398`, `sub_824673F8`,
  `sub_8246ACB0`, `sub_82482410`, `sub_82568948`, `sub_8256D8F8`, and leaf
  functions (no `.pdata` entry) with the load at `0x820B16E0`, `0x820DC154`,
  `0x82143D18` and `0x8256B76C`. 30.0 also at `0x82002B80` (`sub_820C0B48`),
  `0x82002BAC` (`sub_8210EAB0`), `0x82007F50` (`sub_8210F390`), `0x82008744`
  (`sub_8212F278`, `sub_8212F5D8`), `0x8200A108` (`sub_8218FF88`) and
  `0x82010028` (`sub_82121920`).
- 60.0 at `0x82000F0C` (9 functions): a leaf ending at `0x82095790`
  (returns a / b * 60), `sub_820A7C08` (compares against 60),
  `sub_82110C18` and `sub_821110B0` (copied into tables on the stack), a
  leaf with the load at `0x821441A0` (compares against 60), `sub_821447D8`
  and `sub_82144958` (a value times a constant, clamped to 60),
  `sub_8217B770`, `sub_8217DFF0` (passed as f1). 60.0 also at
  `0x82002950` (`sub_820B0DD0`, stored into the object at +0x934 and
  +0x938). Some of these are likely not times (60
  degrees, a speed limit), so these constants are shared and can't be
  patched as a whole.
- 1/30 and 1/60 as `.data` variables (writable, so possibly tuning values):
  1/60 at `0x825F17E8` (`sub_820BFB68`, `sub_820C2E40` and a leaf with the
  load at `0x820BFF54`),
  `0x82609328` (`sub_8216E590`, `sub_821703B8`) and `0x82609370`
  (`sub_82151B18`); 1/30 at `0x8260707C` (`sub_82126C10`, `sub_82126D10`,
  `sub_82126EA8`, `sub_82127428`, `sub_821275E0`), `0x825F3204`
  (`sub_820FF1A0`), `0x82607690` (`sub_82144558`), `0x82609304`
  (`sub_82160FE8`) and `0x82609374` (`sub_82151B18`); many more are only
  written by static initializers (`0x825BE8CC` to `0x825BF1F4`).

Integer frame counts (for example `cmpwi r11,60`) aren't included.

## 60 Hz tick notes

A true tick rate upgrade would run all game logic at 60 ticks a second. It's
parked: the game keeps its 30 Hz tick (see "Subtick"), as the original
replays depend on it. What trying it showed:

- A present interval of 1 vblank instead of 2 (`sub_82573100`) runs the
  main loop and all game logic 60 times a second. Play time then counts
  every other tick (`sub_82107A38`).
- The step lengths are 1/30 at `0x820029C4` (`.rdata`, mapped read-only, so
  the page has to be made writable for a write and put back) and the cars'
  step length at `0x825F17E8` (1/60). The 1/60 at `0x820029C0` isn't a step
  length to halve: it's also the HSV conversion's 1/60, and halving it
  swaps the car paint colors.
- At 60 ticks with only the two `.rdata` constants halved, the game still
  ran at twice the speed: the cars are stepped by `0x825F17E8`, not by them
  (see "Vehicle stepping"), and some of their users aren't step lengths
  (`sub_820B1678`).
- Halving only the cars' step length at 30 ticks halved the cars' speed and
  nothing else. At 60 ticks with it halved, the car's speed was right
  (timed with a stopwatch), but grip and the rest of the handling felt
  doubled: what runs once a tick (`sub_820C2208`, the rest of game logic)
  ran twice as often.

What a real upgrade would also need: everything that counts ticks
(`sub_820B1678`, the action mappers' repeats, UI movies, the title screen's
600, the 30.0 and 60.0 users above, integer frame counts) scaled.

## Vehicle stepping

The game already steps the cars twice a tick. `Vehicle::Tick`
(`sub_820C2E40`), once a tick per car, runs two steps of 1/60 s
(`[0x825F17E8]`, a `.data` float only ever read): each applies the car's
control record (`Vehicle::ApplyControls`, `sub_820BFB68`), clears the
record's one-shot bits (`0x00010003`: the first step sees them, the second
doesn't), steps the physics (`Vehicle::Step`, `sub_820B6330`) and calls
`sub_820C1B98`. Then it calls `sub_820C2208` (the odometer, which reads
1/30) once.

`Vehicle::Step` stores the step length at car+0x930 and its inverse at
car+0x934 (`sub_820AF9D0`), then runs the car's physics parts and an inner
loop of car+0x940 iterations (10, set when the car is created in
`sub_820B0DD0`). Checked 2026-10-23 in the generated code: nine parts under
it read +0x930, none reads +0x934 or +0x938 (60.0 from creation), so the
physics scales with the step length. The one exception is `sub_820B1678`,
which counts steps (a ramp to 30). `Vehicle::ApplyControls` scales its rates
by `[0x825F17E8]`, not by the step it's given.

The control records: a table of pointers at `0x826B5810`, one per car index.
The race modes (`sub_82163CC8`, `sub_82164188`, `sub_82171950`) build a
car's record on the stack and copy its 5 words into the table's record just
before calling `Vehicle::Tick`. The player's record comes from
`PlayerControls::Build` (`sub_8215DBF8`), which reads the action mappers:
pads (`Input::Update`) -> action mappers (`ActionMappers::Update`, from
`sub_82107A38`) -> `Input::QueryAbstract` / `Input::Query` -> the record.

## Subtick

Frames between the game's 30 Hz ticks, with the cars' input sampled
between ticks and the cars' drawn matrices blended between ticks. Game
logic and car physics keep their 30 Hz tick, so the original replays stay
compatible. `src/subtick/`, all behind `--subtick` (on by default). The only
other switches are `--max_fps`, `--subtick_input` (on with it),
and `--subtick_input_sensitivity`; everything else here is always on with `--subtick`:

- **Passes** (`renderer_hooks.cpp`, `frame_pacer.cpp`,
  `game_messages.cpp`): after `Renderer::WaitForFrame`, the pacer picks the
  coming main loop pass. When the next 30 Hz tick is due it's a logic pass;
  otherwise, in races, it waits for the next frame slot (`--max_fps`, 60 by
  default, 0 = unlimited) and the pass is render-only: `GameMessages::Dispatch`
  consumes Update messages without delivering them (main thread only), so
  the pass draws the same state again. Menus stay at 30 fps (their state
  tables tick on message 1 and draw on message 0; see "Menus" below). A pass is in a race when the last
  logic pass ran `Race::DrawStep`. The present's 2-vblank wait is dropped.
- **Car input** (`input.cpp`, `input_weights.cpp`, `--subtick_input`):
  the player's record gets one input for the tick: the samples taken over
  the last tick's interval, weighted as a whole (all five axes together) by
  `Input_Aggregate`. The weights are (1 - s) x [newest] + s x ([newest] +
  biggest change) / 2, normalized, where the change is a sample's move from
  the one before it over all axes, relative to the largest in the interval.
  The first sample (last tick's) gets no weight. `--subtick_input_sensitivity`
  (s, 0.0 to 1.0): 0 is the tick's own input only, as the game reads it; 1
  is half newest, half the biggest changes (flicks and brake blips count).
  The presence bits come from the newest sample. Physics is unchanged.
  Substepping the physics (N steps a tick) was tried and broke the car's feel
  from 4 steps up (the physics assumes its step count), so it was removed.
  Car physics stays at 30 Hz, two steps a tick, and steering a once-a-tick
  step: a decision, not a gap. Turning `--subtick` off mid-race works.
- **Input** (`input.cpp`, `--subtick_input`, on with `--subtick`):
  `Input::Update` is skipped and `ActionMappers::Update` runs once a tick,
  so presses, menu repeats and the input
  listeners count ticks. At the start of each render-only pass in a race,
  the pads are read again (`PhysicalPad::Read` with the flags and rumble
  timers put back, `LogicalPad::Build`) and the mappers updated with their
  digital state put back (+448..+471, +1852..+2451 and the 16 bytes of each
  repeat object), so only the analog values move. The record's five axes
  are then worked out as `PlayerControls::Build` does (the same integer
  curves and dead zones) and kept as a sample. The tick's own record is the
  last sample; the last one carries over as the next tick's first.
  The weighted input (see "Car input") is written into the record by the
  `PlayerControls::Build` override, right as it's built, before the race
  mode copies it anywhere. The race mode's caller (`sub_8215E390`) then
  hands the record to the replay recorder (`sub_82102B30`) or, playing a
  replay, replaces it from the replay (`sub_82102BB0`). So a replay stores
  exactly the input the physics used and plays back 1:1. (Before, the
  weighted input was swapped in inside `Vehicle::Tick` only, so replays
  stored the tick's own input and played back "sloppy".) `Vehicle::Tick` is
  the game's own. AI cars and traffic get no samples and run as the game
  does.
- **Cars** (`car_transforms.cpp`): the world matrix at car+16 is set once
  a tick. `Car::DrawUpdate` (`sub_820DA930`, once per view) records it as
  the tick's pose on logic passes, once per car per tick (the pacer's tick
  count). Before `Race::DrawStep` (`sub_82159540`) on every pass, every car
  recorded this tick is blended between its last two poses by the frame's
  progress, and put back after the step if it still holds the blend. On a
  logic pass, cars whose matrix already holds the new pose are recorded
  first; the game sets the rest during the draw, so `Car::DrawUpdate` also
  writes the blend for its own draw when the matrix isn't blended yet.
  Blended: position and rotation rows (each row keeps its length). Only
  consecutive ticks blend; over 8 m in a tick is a cut (a traffic car
  recycled elsewhere). Wheel spin and steering still step per tick.
- **Main camera** (`car_transforms.cpp`): camera pass 0 (array at
  `0x826AA8E0`, 592 bytes a pass) holds the eye (+400), target
  (+416), up (+432) and roll (+448). `CameraPass::Update` (`sub_820A3B98`)
  builds the view (+16) and view-projection (+144 = view x projection +80)
  from them, several times a Draw. On pass 0 in a race each call is matched
  by its order within the pass; the logic pass records what each is given,
  and on every pass a call given exactly the tick's values builds from the
  blend. Calls given other values are left alone. A cut isn't blended:
  - **The game's own switches** (`--subtick_camera_cuts`), reported by the
    native camera code itself through `game::NoteCameraCut`
    (`src/game/camera_cuts.h`; counted in `src/subtick/camera_cuts.cpp`):
    `RaceCamera::SetMode` (every call starts the mode's camera again: the
    view button, the race start, a restore, the intros' ends, the camera
    director's switches to modes 3, 4 and 5, which go through it), the
    chase camera's reset (its +380 set when its update runs), a TV camera
    showing another zone or path (`TvCamera::Step`, by the path record it
    evaluates; buffers are reused, so the zone too), a scripted camera's
    shot ending or a camera picked with `sub_82153BE0`/`sub_82153CA8`
    (reported at its next update, which is when the new shot's first frame
    is written), and the garage camera taking a preset
    (`GarageStage::SetCameraPreset` `sub_8217B198`). Each switch is counted;
    every camera pass's pose takes a new count as a cut at its next record,
    so a pass updated before the switch in its tick is cut on the tick its
    new values show (`CarTransforms_GameCameraCut`). With
    `--native_camera_modes` or `--native_race_camera` off nothing is
    reported. The TV cameras' kind (+448) is only ever 0.
  - A motion test (the eye or the target breaking from its motion) was the
    fallback until 2026-11-18; dropped: it cut where nothing switched
    (unpausing at speed made the car jitter for a tick) and didn't catch
    the garage's switches.
  - `--log_camera_cuts` logs each cut and what made it.

  The blend stays in the pass for the rest of the frame and the
  tick's values go back when the next pass starts
  (`CarTransforms_EndFrame`, before any game logic). The draw reads the eye
  and target besides the view: the camera position the cars' paint
  reflections are worked out against (`0x8264EA40`, copied from the eye per
  view by `sub_820C5BA0` and by `sub_820F3398`, and passed in each part's
  upload, c8, by `sub_8257ACD0`), and the direction the light glows'
  billboards face (`sub_8209C800`). Put back right after each call, those
  got the tick's eye against a blended view: the reflections and the head
  and tail light glows shook while the geometry didn't.
- **`--camera_fov`** (`car_transforms.cpp`, `CarTransforms_CameraFov`, called in the `sub_820A3B98` wrapper after the game's update, with or without `--subtick`): scales pass 0's projection, P00 (+80) and P11 (+100, the row-major diagonal), by one factor, so P11 = cot(fov / 2) and the aspect is kept. Then view-projection (+144) is rebuilt as view (+16) times projection, as `sub_8209BE70` does. Values 10 to 170 degrees; 0 is the game's own. The game's values are kept and put back when the flag is 0, and taken again when the game writes the projection. Before the update, the projection was not used: the update calls a virtual method on the pass (slot 0 of its vtable, `f1` = the constant at `0x82000A24`, `r4`/`r5` = +504/+508) before it builds the view and the view-projection, so a change made earlier can be overwritten. Not yet checked in the game; the recorder sometimes draws from a stack copy of the camera (see "Recorder"), so the race world may not follow pass 0. Safe range 30 to 60 degrees (the game's is about 47; F4, Graphics/Camera). It changes every use of camera pass 0, so the replay and the wanderer and boss cinematic camera tracks change too; limiting it to racing is planned. `--log_record_matrix` (off) is a diagnostic for it, still in the code.
- **Cars and the view-projection** (`CarTransforms_RebuildCamera`): the
  cars' parts are drawn with pass 0's +144 as it is when `Car::DrawUpdate`
  runs (the part draw multiplies it with car+16 into the frame's draw
  packets). `Race::DrawStep` draws the cars (`sub_820C5BA0`) before its own
  camera updates (`sub_820F5F48`). On a logic pass the Update message has
  already run `CameraPass::Update` on pass 0 for the frame (5 calls against
  4 on render-only passes), but render-only passes skip Update, so the cars
  were drawn with the previous frame's camera while the world used the new
  one (every car jumped ahead and back, ABAB, with the world smooth). On
  render-only passes in a race, `CameraPass::Update` now runs on pass 0
  just before `Race::DrawStep`.
- **One progress per frame** (`FramePacer::FrameProgress`): the blend's
  progress through the tick is taken once, when the pass starts, and used
  for everything blended in that frame. Read at each use, a logic pass built
  its camera early in Update and drew the cars ~10 ms later at a larger
  progress, so the cars were a few cm out of step with the camera on logic
  frames (plain in the cockpit view).
- **Per-frame logic** (`per_frame_logic.cpp`): what runs from Draw and
  counts passes is kept to once a tick on render-only passes: blink timers,
  texture animations, the minimap blink clock, play time, UI movies and the
  boost value (replayed from the logic pass's state). The course models'
  animations (`ModelAnimations::Apply`, `sub_8257A460`, from
  `Scenery::Draw`: the scrolling textures; the flipbooks are
  `TextureAnimations::Advance`) stepped one frame each pass, so they ran
  faster with the frame rate (John's test, 2026-11-11). On render-only
  passes they're applied at the logic pass's time plus the frame's
  progress, and the times put back: they step once a tick and move smoothly
  between. Works (John's test, 2026-11-11).
- **Screen fades and the race exit** (`per_frame_logic.cpp`): the fades
  (`Fade::Update`, `sub_8209D250`) step once a call of the per-frame logic
  `sub_82107A38`, from Draw, and the race's forced exit waits for them
  (`sub_82166940` posts message 49, leaving the race, once the four fade
  counts at `0x82694DBC`/`0x82694DC4` are 0; about 20 passes after the
  race-end message 34). At 60 fps the exit came twice as soon and cut the
  race-end music. On render-only passes the fade counts and the countdown
  at `0x825F180C` are put back (a fade the call starts is kept); the fade is
  still drawn every frame.
- **Without `--subtick`** (`renderer_hooks.cpp`): the present's vblank wait
  is dropped either way, so the pacer holds the game at the 30 Hz tick.
- **Race overlays** (`per_frame_logic.cpp`): the marker above opponents,
  the tire smoke and the light trails behind head and tail lights,
  world-space sprites recorded with a camera pass's view-projection (+144)
  as it is when they record. The game records them during Update
  (`RaceOverlays::Run`, `sub_8215BE00`, from handler `sub_8215C0A0`), which
  render-only passes skip; they used to be recorded on render-only passes
  with the logic pass's cameras, so they were drawn with an older camera
  than the world and shook against it. Now the update (vtable slot 4) runs
  in Update on logic passes and the recording (slot 5) on every pass just
  before `Race::DrawStep`, once pass 0 holds the frame's camera
  (`PerFrameLogic_RecordRaceOverlays`; the other passes as the update saw
  them). A logic pass records if the overlays were updated on the latest
  tick or the one before (its update can come after its draw step), the one
  before only if it was an update, not the paused recording (the results
  menu: the logic pass resuming a free run drew the destroyed health gauge
  again for one tick, John's test, 2026-11-11; still there in his next
  test); a
  render-only pass only if they were updated on the latest, so once they
  stop (the race over: the rival's marker and gauge) the frames between
  ticks stop drawing them at once. While paused the overlays aren't updated: the paused Update
  handler `sub_8215C0A8` only records them (`RaceOverlays::Record`,
  `sub_8215BE80`), so they were drawn on logic frames and not between them
  (the marker and the tire smoke flickering every other frame). That
  recording is moved before `Race::DrawStep` on every pass too.
- **World-space sprite corners** (`per_frame_logic.cpp`): a sprite's four corners
  (16 floats at +80) are written once a tick, so with the camera blended
  they ran ahead of their car early in each tick. The two recorders,
  `sub_821281B0` (sprite lists, the light trails; count at +0x109F0, sprite
  i at +80 + 64i) and `sub_82127C08` (single sprites, the marker), blend
  the corners between their last two ticks by the frame's progress while
  they record, then put them back. Lists are matched by list and order in
  the pass, single sprites by sprite, caller and order. A corner that moved
  over 10 units in a tick is a new sprite. More may turn up.
- **Opponent marker** (`per_frame_logic.cpp`, `sub_8212BDA0`): its record
  builds the sprite each call from a centre set once a tick (overlay
  +176..+184) and axes facing the camera's eye. With the camera blended the
  axes, and so the corners, change every frame, so the corner blending
  above never matched it and the centre stepped once a tick against the
  blended car. The centre is blended between its last two ticks instead.

- **Menus** (with `--subtick`; the `--subtick_menus` flag was removed once it
  worked, John's tests 2026-11-11; `renderer_hooks.cpp`, `game_messages.cpp`, `per_frame_logic.cpp`):
  render-only passes outside races too, paced as in races. The dispatcher's
  handlers are all state tables (`StateTable::Handle`) keyed by
  (state, message id). Messages 0 and 1 are posted every pass, the others
  are events. The race updates on 0 and draws on 1 (`Race::DrawStep` is
  handler `sub_8215A778`, state 38, message 1; the HUD's `RaceHud::RunMovie`
  callers too). The menus' tables use 1 for their tick: set-up and loading
  (`VirtualAlloc`), timers, sounds (the title's `sub_82221640`), and 0 for
  their UI movies with the logic around them (the garage top: 0
  `sub_8218E400`, 1 `sub_8218E0A0`; the title: 0 `sub_82221C08`, 1
  `sub_822215A0`). The first version skipped 0 and delivered 1 as in races:
  black frames between ticks, the garage's scrolling text too fast, crashes
  on mode changes (John's test, 2026-11-11). Now a render-only pass in the
  menus delivers no message. It consumes the pass's own 0 and 1 (the next
  logic pass posts its own) and leaves any event queued for the next logic
  pass. In their place, the top-level UI movie updates the last logic pass's
  messages made are drawn again, from the state each had then, at the time
  between (UI movie animations, below). Render-only passes start only
  once the scene's mode (`Scene::Draw`'s +64) has been the same for two
  logic passes out of a race, so a mode change sets up on ticks.
  `--log_render_only_draws` logs a render-only frame
  whose draw count differs from the logic frame's: a screen drawing
  something other than UI movies in its messages. John's first run
  (2026-11-11) showed several (2 draws against 86, 112 against 349). The
  garage's 3D (`GarageStage::Step`, `sub_8217DD48`, called from the garage
  top's message 0 `sub_8218E400` and the shops') is one: it's noted with the
  UI movie updates, in order, and drawn again, from the stage as it was before the logic pass's call (6208
  bytes, put back after). Its camera calls are blended as in races, counted
  only within the stage's steps, and the car is blended by
  `Car::DrawUpdate`. John's test (2026-11-11): the garage's 3D is right,
  but the door and hood sounds played on every redraw until the next tick,
  so no sound is started while redrawing (`AudioManager::PlayCue`; the
  first try hooked the wrong vtable slot and didn't stop it). The parking
  area's 3D drew on ticks only: its handler (`sub_8222C840`, found with a
  diagnostic logging where 3D objects were recorded from out of a race,
  since removed) draws it itself, so its scene and cars are noted and drawn
  again too (`ParkingArea::DrawScene`, `sub_82225DE0`). The
  garage's scrolling text isn't moved by its UI movie: the movie's text draw
  steps a per-text frame count (`TickerText::Step`, `sub_8211BB10`) after
  each draw, so it scrolled once a frame with the UI redrawn. The step is
  skipped between ticks, and the x taken between the last two counts
  (`TickerText::Offset`, `sub_8211B9D0`; works, John's test 2026-11-11). A first try, moving queued text that moved steadily, didn't
  change it and is gone. Garage sub-menu openings (to the course select or
  the tuning shop, not mode changes) sometimes hung until `--subtick_menus`
  (then a flag)
  or `--subtick` was toggled (John's test, 2026-11-11, at 90 fps too). The
  redraw calls what the logic pass's messages called, and those can post
  messages (an animation ending, a menu stepping on); posted again, the next
  logic pass took them twice. The queue is now put back after the redraw
  (`--log_message_handlers` logs when the redraw changed it). That wasn't
  it: John's next run (log 008) never logged it, and the hangs came at the
  same place each time: the garage top's close (message 5, `sub_8218C350`)
  then nothing until he toggled a flag, when its "closed" step (state 8,
  message 3, `sub_8218C3D0`) ran at once; the tuning shop's close the same.
  A closing menu waits in a state whose only entry is message 3, and with
  frames between ticks that message sometimes never came (what posts it
  isn't found: something the close starts, likely the UI movie's closing
  animation). Now, while any handler waits in such a state (checked after
  each logic pass from its state table: entries 48 bytes, key state +0 and
  message +4, count +9600, state +9604), the menus run at 30 Hz, as for a
  mode change; over 10 s in one is taken as resting there.
  `--log_message_handlers` logs when a wait starts and ends. Works (John's
  test, 2026-11-11, log 009): every wait ended on the next tick (2 passes),
  so message 3 comes at once without the frames between ticks; the drop to
  30 Hz isn't noticeable (the screen is black then). What on those frames
  held it back isn't known.
  `--log_message_handlers`
  logs each handler with its message id (it logged the local copy's address
  before, so every handler showed as Update).
- **UI movies in races, frames between ticks** (`per_frame_logic.cpp`): a
  render-only pass draws only the UI movie updates the tick's logic pass
  made (by movie and order; draw-only updates too). The HUD was drawn for a
  frame after a race's result took it down (race to free run, John's
  tests 2026-11-11): drawn on a frame between ticks with no logic pass's
  draw behind it. Works (John's test, 2026-11-11).
- **UI movie animations** (`per_frame_logic.cpp`; was `--subtick_ui_blend`,
  removed once it worked, John's tests 2026-11-11): on a render-only pass, a UI movie
  replayed from its state before the logic pass's update has its running
  animations' times moved on by 2 (the update's step a tick, in 60ths of a
  second) times the frame's progress, so menu slides and HUD animations
  move between ticks. Within each animation's length; a looping one isn't
  wrapped early. Anything an animation triggers at a key (a sound, a
  message) would happen twice: sounds and messages started during the
  menus' redraw are dropped (above).

Not done yet: wheel spin and steering change once a tick; the lights on
car models (headlight and tail light sources, not the glow billboards) are
unchecked and may need the same camera-position fix as the paint
reflections.

## Native game code

The functions `docs/native-code.md` rewrites as our own C++, by flag. With
a flag off, each override calls the recompiled function. The car specs'
other functions (`Params::GetCarSpec`, `Car::Refresh` and the rest) are in
the first table, by the cars' other functions.

### `native_framework`

The getters are shared by the linker across classes (one function for
every class with a word at that offset), so they're named by offset.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82090840` |  | Overridden | Getter: r3's byte at +133 (the framework's flag `App::Run` reads). |
| `sub_82090848` |  | Overridden | Getter: r3's byte at +134. |
| `sub_82467570` |  | Overridden | Getter: r3's word at +60. |
| `sub_82090850` |  | Overridden | Getter: r3's word at +64. |
| `sub_82090858` |  | Overridden | Getter: r3's word at +80. |
| `sub_82472750` |  | Overridden | Getter: r3's word at +68. |
| `sub_8246CD28` |  | Overridden | Getter: r3's word at +44. |
| `sub_82090908` |  | Overridden | Thunk, the +36 interface's slot 1: the input manager (r3 - 12, its word at +64). |
| `sub_82090900` |  | Overridden | Thunk, the +52 interface's slot 2: the renderer (r3 - 44, +68). |
| `sub_82090910` |  | Overridden | Thunk, the +52 interface's slot 1: the worker pool (r3 - 28, +44). |
| `sub_820908B8` |  | Overridden | Thunk, the +24 interface's slot 4 (r3 - 16, +68). |
| `sub_82090938` |  | Overridden | Thunk, the +52 interface's slot 3: the scene (r3 - 32, +60). |
| `sub_820909B0` |  | Overridden | Thunk, the +36 interface's slot 2: the renderer (r3 - 28, +68). |
| `sub_820909B8` |  | Overridden | Thunk, the +36 interface's slot 4: the worker pool (r3 - 12, +44). |
| `sub_820909D8` |  | Overridden | Thunk, the +36 interface's slot 3: the scene (r3 - 16, +60). |
| `sub_82091120` | `DebugText::SetPosition` | Overridden | Vtable slot 2: r4, r5 the x and y words' addresses; sets the debug font's cursor and line start (`0x8296E140`), and leaves r3, r4 = x, y and r11 as the original does. |
| `sub_82571988` | `DebugFont::SetPosition` | Overridden | r3, r4 = x, y: the debug font's cursor and line start. |
| `sub_82090340` | `Framework::Start` | Overridden | The app's Start (its interface's slot 9). |  <!-- new --> |
| `sub_82090358` | `Framework::OnTick` | Overridden | Tick handler 7: the input processor asked for, +133 cleared; once the app stops running, handler 7 removed and +134 set. |  <!-- new --> |
| `sub_82090A88` | `Framework::Create` | Overridden | 136 bytes from operator new built by Framework::Framework into the holder (0 without memory). |  <!-- new --> |
| `sub_82090B48` | `Framework::Init` | Overridden | Each service made by its factory from a set-up block on the stack (users, save devices, two worker pools, frame driver, frame start, scene, input, debug text, graphics, two pool makers also into 0x8296DD70/74, the app), then Framework::OnTick added as tick handler 7. Returns 1. |  <!-- new --> |
| `sub_82091230` | `DebugText::Create` | Overridden | 52 bytes built by DebugText::DebugText (recompiled), or 0. |  <!-- new --> |
| `sub_82091BE8` | `HandlerMap::Iterator::operator--` | Overridden | The previous node in key order (from the end, the last). |  <!-- new --> |
| `sub_82091D48` | `HandlerMap::ForEach` | Overridden | The member functor called with each node's key and delegate (one register); the functor handed back at r3. |  <!-- new --> |
| `sub_82092548` | `HandlerMap::InsertNode` | Overridden | A red node hung left or right of `where`, the size up, the red-black fix-up; a full map is the original's. |  <!-- new --> |
| `sub_82092888` | `HandlerMap::Insert` | Overridden | std::map::insert with unique unsigned keys: the key's node or a new one, and whether it was inserted. |  <!-- new --> |
| `sub_82092A08` | `RequestVector::InsertN` | Overridden | `count` copies of a 12-byte request before `where` (moved up, or a bigger block from PtrList::AllocateNodes); too long is the original's. |  <!-- new --> |
| `sub_82092F30` | `RequestVector::Insert` | Overridden | One request inserted; the iterator to it. |  <!-- new --> |
| `sub_820930D0` | `RequestVector::PushBack` | Overridden | A request appended (Insert when full). |  <!-- new --> |
| `sub_820934C8` | `FrameDriver::Create` | Overridden | 400 bytes built by FrameDriver::Init; its +20 interface, or 0. |  <!-- new --> |
| `sub_82093520` | `FrameStart::OnTick` | Overridden | The debug text's position reset to (64, 64) (its slot 2), then the deferred frees (sub_82573DD8). |  <!-- new --> |
| `sub_82093638` | `FrameStart::FrameStart` | Overridden | Itself added to the run loop as tick handler 4 and listener 2 (delegates on the stack). |  <!-- new --> |
| `sub_820938E0` | `HandlerMap::RotateRight` | Overridden | The node's left child takes its place. |  <!-- new --> |
| `sub_820939F0` | `HandlerMap::RotateLeft` | Overridden | The node's right child takes its place. |  <!-- new --> |
| `sub_82093A58` | `HandlerMap::NewNode` | Overridden | A 24-byte node with its links, key, delegate and color. |  <!-- new --> |
| `sub_82093CE8` | `MessageVector::Erase` | Overridden | The range taken out, the rest moved down. |  <!-- new --> |
| `sub_82093D70` | `RequestVector::Erase` | Overridden | The range taken out, the rest moved down. |  <!-- new --> |
| `sub_82093E10` | `MessageVector::Clear` | Overridden | Every message erased. |  <!-- new --> |
| `sub_82093E78` | `RequestVector::Clear` | Overridden | Every request erased. |  <!-- new --> |
| `sub_82093EE0` | `MessageVector::InsertN` | Overridden | `count` copies of a word before `where` (moved up, or a bigger block); too long is the original's. |  <!-- new --> |
| `sub_82094728` | `MessageVector::Insert` | Overridden | One word inserted; the iterator to it. |  <!-- new --> |
| `sub_82094B08` | `MessageVector::PushBack` | Overridden | A word appended (Insert when full). |  <!-- new --> |
| `sub_820950E0` | `App::Create` | Overridden | 132 bytes built by App::App; its interface (+20), or 0. |  <!-- new --> |
| `sub_82095BC0` | `WorkerPool::Create` | Overridden | 296 bytes built by WorkerPool::WorkerPool; its +8 interface, or 0. |  <!-- new --> |
| `sub_82096818` | `FrameStart tick thunk` | Overridden | Tail call of r3's slot 0. |  <!-- new --> |
| `sub_82096828` | `FrameStart listener thunk` | Overridden | Tail call of r3's slot 1. |  <!-- new --> |
| `sub_82099198` | `Scene::Create` | Overridden | 80 bytes built by Scene::Scene, or 0. |  <!-- new --> |
| `sub_8209A130` | `Users::Create` | Overridden | 256 bytes built by Users::Users, or 0. |  <!-- new --> |
| `sub_8209A240` | `HandlerMap::Iterator::operator++` | Overridden | The next node in key order (the end stays). |  <!-- new --> |
| `sub_8209A330` | `HandlerMap::AllocateNodes` | Overridden | count x 24 bytes from operator new; too many is the original's. |  <!-- new --> |
| `sub_8209A4D0` | `HandlerMap::NewHead` | Overridden | A black head node, its links cleared. |  <!-- new --> |
| `sub_8209A530` | `ForEachRequest` | Overridden | The run loop's functor called with each request. |  <!-- new --> |
| `sub_8209A5F8` | `HandlerMap::HandlerMap` | Overridden | An empty map: its head linked to itself. |  <!-- new --> |
| `sub_8209A6C8` | `RunLoop::ApplyRequest` | Overridden | 0/2 add a tick handler/listener, 1/3 remove one (HandlerMap::Find, the delegate released, HandlerMap::Erase). |  <!-- new --> |
| `sub_8209AB78` | `RunLoop::AddTickHandler` | Overridden | Request 0 (key, cloned delegate) queued. |  <!-- new --> |
| `sub_8209AC18` | `RunLoop::AddListener` | Overridden | Request 2 queued. |  <!-- new --> |
| `sub_8209ACB8` | `RunFramework` | Overridden | A run loop on the stack, App::Run, the loop's destructor. |  <!-- new --> |
| `sub_820A65F0` | `SaveDevices::Create` | Overridden | 116 bytes built by SaveDevices::SaveDevices (r4 a setting), or 0. |  <!-- new --> |
| `sub_820AC800` | `PoolMaker2::PoolMaker2` | Overridden | Vtable 0x820027F8 and the interface's slot 1 answer at +4. |  <!-- new --> |
| `sub_820AC8B0` | `PoolMaker::PoolMaker` | Overridden | Vtable 0x82002800 and the interface's slot 1 answer at +4. |  <!-- new --> |
| `sub_82118650` | `MessageVector::Allocate` | Overridden | count x 4 bytes; too many is the original's. |  <!-- new --> |
| `sub_820903E0` | `FrameworkHolder::~FrameworkHolder` | Overridden | r3 the holder: the framework, if any, deleted (its vtable's slot 0 with r4 = 1, a tail call); r3 that call's answer, or 0. Only main calls it (never reached). |
| `sub_82091E28` | `RequestVector::CopyBackward` | Overridden | std::copy_backward of 12-byte requests: r3 first, r4 end, r5 where the copies end; the last first, each request's words in order. Returns where the copies start (r5 - (r4 - r3) / 12 x 12, signed divide). |
| `sub_82090F78` | `DebugText::DebugText` | Overridden | r3 the debug text (52 bytes), r4 its set-up: vtable 0x82000BD8, the set-up's interface, a PoolJob (+8) with a Delegate (+32) to its draw `0x82090E00`; kept at `0x8265CD60`; the job handed to the set-up's worker pool (slot 1, r5 = 1). The job's result (+28) is 0 (the game: a word of its frame). |

### `native_menu_sounds`

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82110318` | `MenuSound::Play` | Overridden | r3 the cue: plays it from bank 0 at volume 1.0 (`Sound::Play`'s three arguments by address, in a 112-byte frame). |
| `sub_82173710` | `Sound::Play` | Overridden | r3 the bank's address, r4 the cue's: the sound manager's 2D play slot at volume 1.0; the slot call returns to `0x8217374C`. |
| `sub_821B80C8` | `SoundOptions::SetEffectsVolume` | Overridden | r3 the setting (0-15): sets the effects category's volume and its two globals. |
| `sub_821B8198` | `SoundOptions::SetMusicVolume` | Overridden | r3 the setting (0-15): sets the music category's volume and its global. |

### `native_car_specs`

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820C9B78` | `Params::Exists` | Overridden | 1 when the car parameters are loaded. |
| `sub_820C9C80` | `Params::FirstWheelOfModel` | Overridden | r3 a wheel model: its first record + 1, or 0. |
| `sub_820C9B90` |  | Overridden | Load callback for BUILD 74 to 82 (the aero parts): nothing to swap (their getters swap a copy); counts the load down. |
| `sub_820CBB30` |  | Overridden | Load callback for BUILD 83: swaps its 40-byte records. |
| `sub_820CBE48` |  | Overridden | Load callback for BUILD 73 (the wheels): the wheel count, each wheel swapped, each record's model (+40) up by one, and each model's first record at params +64 + 4 x model. |
| `sub_820CB5E8` |  | Overridden | Aero part getter for BUILD 74: r3 the output (left in r3), r4 the parts (9 pointers), r5 the level; copies the record and swaps the copy. Called from `Car::ApplyAero`. |
| `sub_820CB670` |  | Overridden | Aero part getter for BUILD 75: r3 the output (left in r3), r4 the parts (9 pointers), r5 the level; copies the record and swaps the copy. Called from `Car::ApplyAero`. |
| `sub_820CB6F8` |  | Overridden | Aero part getter for BUILD 76: r3 the output (left in r3), r4 the parts (9 pointers), r5 the level; copies the record and swaps the copy. Called from `Car::ApplyAero`. |
| `sub_820CB780` |  | Overridden | Aero part getter for BUILD 77: r3 the output (left in r3), r4 the parts (9 pointers), r5 the level; copies the record and swaps the copy. Called from `Car::ApplyAero`. |
| `sub_820CB808` |  | Overridden | Aero part getter for BUILD 78: r3 the output (left in r3), r4 the parts (9 pointers), r5 the level; copies the record and swaps the copy. Called from `Car::ApplyAero`. |
| `sub_820CB890` |  | Overridden | Aero part getter for BUILD 79: r3 the output (left in r3), r4 the parts (9 pointers), r5 the level; copies the record and swaps the copy. Called from `Car::ApplyAero`. |
| `sub_820CB918` |  | Overridden | Aero part getter for BUILD 80: r3 the output (left in r3), r4 the parts (9 pointers), r5 the level; copies the record and swaps the copy. Called from `Car::ApplyAero`. |
| `sub_820CB9A0` |  | Overridden | Aero part getter for BUILD 81: r3 the output (left in r3), r4 the parts (9 pointers), r5 the level; copies the record and swaps the copy. Called from `Car::ApplyAero`. |
| `sub_820CBA30` |  | Overridden | Aero part getter for BUILD 82: r3 the output (left in r3), r4 the parts (9 pointers), r5 the level; copies the record and swaps the copy. Called from `Car::ApplyAero`. |
| `sub_820CBAC0` |  | Overridden | r3 the parts: how many of BUILD 81's first two records (the body kits) have a first float other than 0.0. |
| `sub_820C94F0` | `CarSpec::SwapVector` | Overridden | Three words swapped, the fourth set to 1.0. |
| `sub_820C9700` | `Params::Init` | Overridden | The parameter object (operator new, 468 bytes) into [0x826B2B28], no wheel model yet (-1s), then two passes over BUILD 72-83: their sizes (TOC), the block (operator new[] of the total), each table's place in it; the loads pending counted. |
| `sub_820C9B30` | `Params::Free` | Overridden | The block (operator delete[]) and the object (operator delete) freed, [0x826B2B28] = 0. |
| `sub_820C9CB0` | `CarSpec::SwapMatrix` | Overridden | 16 words swapped. |
| `sub_820C9F38` | `CarSpec::SwapBlock1At368` | Overridden | Block 1 +368: 40 words (the gear ratios among them). |
| `sub_820CA098` | `CarSpec::SwapBlock1At264` | Overridden | Block 1 +264: two runs of three words and 15 words; r3 its +16. |
| `sub_820CA220` | `CarSpec::Swap3` | Overridden | 3 words swapped. |
| `sub_820CA2A0` | `CarSpec::SwapBlock1` | Overridden | Block 1's swap (five vectors with w = 1.0, two 16-word runs, the words from +224); r3 block 1 + 368. |
| `sub_820CA780` | `EngineStage::Swap` | Overridden | A 204-byte engine stage's words from +8 swapped. |
| `sub_820CAA48` | `Tire::Swap` | Overridden | A 92-byte tire's floats from +8 swapped. |
| `sub_820CACC0` | `CarSpec::SwapBlock2At8` | Overridden | Block 2 +8: five words and +56 swapped, the nine floats between set to 0.0. |
| `sub_820CAD90` | `CarSpec::Swap5` | Overridden | 5 words swapped. |
| `sub_820CAE60` | `CarSpec::SwapBlock2At132` | Overridden | Block 2 +132: 42 words swapped. |
| `sub_820CB150` | `CarSpec::Swap4` | Overridden | 4 words swapped. |
| `sub_820CB2D0` | `Wheel::SwapColor` | Overridden | A wheel's 12-byte color record: two halfwords and a word. |
| `sub_820CB328` | `Wheel::Swap` | Overridden | A 48-byte wheel record: its two colors and four words; r3 the second color. |
| `sub_820CB3F8` | `Params::SwapTable83Record` | Overridden | 10 words of a BUILD 83 record swapped. |
| `sub_820CB588` | `AeroPart::Swap36` | Overridden | `AeroPart::Swap`, then the words at +28 and +32 (BUILD 81 and 82). |
| `sub_820CBBB0` | `Params::SwapWheels` | Overridden | `Wheel::Swap` on each wheel record (+60 of them). |
| `sub_820CBC10` | `CarSpec::SwapBlock2` | Overridden | Block 2's swap (its bytes and model name kept); r3 block 2 + 300. |
| `sub_820CBF08` | `CarSpec::Swap` | Overridden | A spec's byte swap: block 1, block 2, 16 engine stages, 21 front and rear tires, the paints, the stock wheel; r3 the stock wheel's second color. |
| `sub_820CBF90` | `Params::SwapCarSpecs` | Overridden | `CarSpec::Swap` on each of the specs (count at +56). |

### `native_menu_helpers`

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82184468` | `MenuCursor::Update` | Overridden | Moves the menu cursor from the player's input, with the repeat while a direction is held. The action mapper it reads stays recompiled. |
| `sub_821843C8` | `MenuCursor::Pressed` | Overridden | Whether the player's entry is pressed this tick, from the action mapper's slots. |

### `native_race_hud`

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82211F50` | `RaceHud::RunMovie` | Overridden | Runs the UI movie for the race HUD's state: the countdown, the timer, the race-end overlays. The movies stay recompiled. |

### `native_data_tables`

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82116F18` | `DataTables::Init` | Overridden | Sets up the item records and the tables' blocks. |
| `sub_821173A8` | `DataTables::Load` | Overridden | Runs the twelve loads into the tables Init set up. |
| `sub_82117240` |  | Overridden | Load callback for asset 94: the item count (400) and the loads pending. |
| `sub_82117228` |  | Overridden | Load callback for asset 84: nothing to swap. |
| `sub_82117258` |  | Overridden | Swap callback for the eight 56-byte tables. |
| `sub_82117158` |  | Overridden | Swap callback for asset 95's 20-byte table. |
| `sub_821171C0` |  | Overridden | Swap callback for asset 96's 40-byte table. |
| `sub_82111A70` |  | Overridden | Byte swap of one data-table entry on its own. |
| `sub_82111AC0` |  | Overridden | Byte swap of one data-table entry on its own. |
| `sub_82112A30` |  | Overridden | Byte swap of one data-table entry on its own. |
| `sub_821172C0` | `DataTables::IsLoading` | Overridden | 1 while loads are pending. |
| `sub_821172E0` | `DataTables::Item` | Overridden | Returns the item's record (`game::DataItem`). |
| `sub_82116F10` | `ItemRecords::Item` | Overridden | Returns the item's record; the item is in r4. |
| `sub_821172F8` | `DataTables::Entry56` | Overridden | An entry of one of the eight 56-byte tables. |
| `sub_82117318` | `DataTables::Find20` | Overridden | The index of the first matching entry in asset 95's table, or -1. |
| `sub_82117378` |  | Overridden | Entry lookup in the 20-byte table (Entry20) or the 40-byte table (Entry40). |
| `sub_82117390` |  | Overridden | Entry lookup in the 20-byte table (Entry20) or the 40-byte table (Entry40). |
| `sub_820C9578` | `SwapWord` | Overridden | r3's word's four bytes reversed in place (the 360's lfs/stfs round trip, signaling NaNs unchanged). |

### `native_file_layer`

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82572488` | `File::File` | Overridden | Constructor: sets the object up and returns it in r3. |
| `sub_82572130` | `File::~File` | Overridden | Destructor. |
| `sub_82579070` | `AsyncFile::AsyncFile` | Overridden | Constructor. |
| `sub_825790B0` | `AsyncFile::~AsyncFile` | Overridden | Destructor. |
| `sub_820A69B8` | `GameFile::GameFile` | Overridden | Constructor. |
| `sub_820A69F8` | `GameFile::~GameFile` | Overridden | Destructor. |
| `sub_825791D8` | `Path::Path` | Overridden | Constructor. |
| `sub_825791F8` | `Path::~Path` | Overridden | Destructor; writes the vtable again. |
| `sub_820A6B98` | `GamePath::GamePath` | Overridden | Constructor, also used as its destructor. |
| `sub_82579250` | `Path::Build` | Overridden | Builds a path from the path (r3), the kind (r4) and the name (r5). |
| `sub_820A6BA8` | `GamePath::SetGame` | Overridden | Sets the game's folder name in the path; a name of 0 isn't checked for. |
| `sub_820A6A08` | `GameFile::OpenWrite` | Overridden | By name: the name made a plain path (a Path in its 640-byte frame), File::OpenWrite (`sub_82572140`) on it; 1 when it opened. |
| `sub_820A6AD8` | `GameFile::OpenAsync` | Overridden | As OpenWrite, with AsyncFile's open (`sub_825790C0`). |
| `sub_820A6B40` | `GameFile` deleting destructor | Overridden | The destructor, then operator delete with bit 0 of r4; returns r3. |
| `sub_820A6C20` | `GamePath::Set` | Overridden | As SetGame with the second plain path kind (1). |
| `sub_820A6C98` | `GamePath` deleting destructor | Overridden | As Path's, with GamePath's vtable. |
| `sub_82579160` | `AsyncFile::Detach` | Overridden | Returns the handle (+4) and sets it to -1, without closing it. |
| `sub_82579178` | `AsyncFile` deleting destructor | Overridden | As GameFile's. |
| `sub_825791F0` | `Path::Text` | Overridden | Returns r3 + 4, the text. |
| `sub_82579208` | `Path` deleting destructor | Overridden | The vtable written again, then operator delete with bit 0 of r4. |

### `native_track_zones`

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82151288` |  | Overridden | List Link (List16, List64 or List128): the position's low halfword is linked in. |
| `sub_820FE150` |  | Overridden | List Link (List16, List64 or List128). |
| `sub_82288988` |  | Overridden | List Link (List16, List64 or List128). |
| `sub_820FE1B8` |  | Overridden | List Insert (List16, List64 or List128). |
| `sub_82289000` |  | Overridden | List Insert (List16, List64 or List128). |
| `sub_820FDE20` | `RouteRange::Init` | Overridden | Takes the start and the end, empties both lists, and sets the state and +1060 to 1. |
| `sub_820FE750` |  | Overridden | Stores a position in the caller's frame and inserts it into a list. |
| `sub_820FDD60` | `RouteRange::ToNeighbor` | Overridden | Writes the position out for a neighboring section. |
| `sub_820FDEE8` |  | Overridden | A RouteRange test (WithinEnds, OnPath, Test or Update); the position's address is in r4. |
| `sub_820FE220` |  | Overridden | A RouteRange test (WithinEnds, OnPath, Test or Update); the position's address is in r4. |
| `sub_820FE580` |  | Overridden | A RouteRange test (WithinEnds, OnPath, Test or Update); the position's address is in r4. |
| `sub_820FE700` |  | Overridden | A RouteRange member; not yet matched to its name. |
| `sub_82288928` | `Zone::Reset` | Overridden | Empties the zone's range list, then sets the index, the flag (0) and the vehicle. |
| `sub_822888E0` | `Zone::IsInside` | Overridden | Whether the zone holds the position. |
| `sub_82288F90` | `ZoneRanges::Insert` | Overridden | Links a range into the zone's list at the position and copies it (1,064 bytes) into the new node's slot with the library's memcpy (`sub_8258CB90`, wrapped by the renderer). Returns the copy. |
| `sub_82289068` |  | Overridden | A zone's answer: the last range's, or the copy's with no ranges. |
| `sub_820C94B8` | `Racers::Vehicle` | Overridden | The racer's vehicle, or 0 when there's no racer or its flag 0x40 isn't set. |
| `sub_822888E8` | `TrackZones::Destroy` | Overridden | Deletes the owner when there is one, and clears it. |
| `sub_822891B8` | `TrackZones::IsInside` | Overridden | The zone's IsInside, by its place in the list. |
| `sub_82289208` | `Zone0::Setup` | Overridden | Zone 0's set-up (slot 0 of its class's vtable `0x820117C0`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (248, 0)-(248, 43). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289270` | `Zone1::Setup` | Overridden | Zone 1's set-up (slot 0 of its class's vtable `0x820117CC`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (186, 113)-(183, 25). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_822892D8` | `Zone2::Setup` | Overridden | Zone 2's set-up (slot 0 of its class's vtable `0x820117D8`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (287, 4)-(288, 23). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289340` | `Zone3::Setup` | Overridden | Zone 3's set-up (slot 0 of its class's vtable `0x820117E4`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (288, 24)-(289, 24). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_822893A8` | `Zone4::Setup` | Overridden | Zone 4's set-up (slot 0 of its class's vtable `0x820117F0`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (224, 112)-(178, 31). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289410` | `Zone5::Setup` | Overridden | Zone 5's set-up (slot 0 of its class's vtable `0x820117FC`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (119, 43)-(125, 21). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289478` | `Zone6::Setup` | Overridden | Zone 6's set-up (slot 0 of its class's vtable `0x82011808`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (115, 52)-(116, 23). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_822894E0` | `Zone7::Setup` | Overridden | Zone 7's set-up (slot 0 of its class's vtable `0x82011814`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (95, 10)-(97, 17). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289548` | `Zone8::Setup` | Overridden | Zone 8's set-up (slot 0 of its class's vtable `0x82011820`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (139, 10)-(139, 51). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_822895B0` | `Zone9::Setup` | Overridden | Zone 9's set-up (slot 0 of its class's vtable `0x8201182C`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (109, 40)-(91, 41). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289618` | `Zone10::Setup` | Overridden | Zone 10's set-up (slot 0 of its class's vtable `0x82011838`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (6, 12)-(6, 53). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289680` | `Zone11::Setup` | Overridden | Zone 11's set-up (slot 0 of its class's vtable `0x82011844`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (9, 69)-(9, 108). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_822896E8` | `Zone12::Setup` | Overridden | Zone 12's set-up (slot 0 of its class's vtable `0x82011850`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (2, 17)-(2, 25). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289750` | `Zone13::Setup` | Overridden | Zone 13's set-up (slot 0 of its class's vtable `0x8201185C`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (270, 52)-(272, 21). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_822897B8` | `Zone14::Setup` | Overridden | Zone 14's set-up (slot 0 of its class's vtable `0x82011868`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (206, 1)-(207, 17). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289820` | `Zone15::Setup` | Overridden | Zone 15's set-up (slot 0 of its class's vtable `0x82011874`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (25, 9)-(26, 15). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289888` | `Zone16::Setup` | Overridden | Zone 16's set-up (slot 0 of its class's vtable `0x82011880`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (265, 5)-(265, 45). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_822898F0` | `Zone17::Setup` | Overridden | Zone 17's set-up (slot 0 of its class's vtable `0x8201188C`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (199, 1)-(200, 25). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289958` | `Zone18::Setup` | Overridden | Zone 18's set-up (slot 0 of its class's vtable `0x82011898`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (260, 40)-(261, 23). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_822899C0` | `Zone19::Setup` | Overridden | Zone 19's set-up (slot 0 of its class's vtable `0x820118A4`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (203, 127)-(171, 17). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289A28` | `Zone20::Setup` | Overridden | Zone 20's set-up (slot 0 of its class's vtable `0x820118B0`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (46, 17)-(47, 17). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289A90` | `Zone21::Setup` | Overridden | Zone 21's set-up (slot 0 of its class's vtable `0x820118BC`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (252, 94)-(253, 17). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289AF8` | `Zone22::Setup` | Overridden | Zone 22's set-up (slot 0 of its class's vtable `0x820118C8`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (194, 22)-(174, 17). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289B60` | `Zone23::Setup` | Overridden | Zone 23's set-up (slot 0 of its class's vtable `0x820118D4`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (76, 89)-(83, 19). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289BC8` | `Zone24::Setup` | Overridden | Zone 24's set-up (slot 0 of its class's vtable `0x820118E0`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (30, 683)-(29, 19). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289C30` | `Zone25::Setup` | Overridden | Zone 25's set-up (slot 0 of its class's vtable `0x820118EC`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (56, 210)-(57, 25). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289C98` | `Zone26::Setup` | Overridden | Zone 26's set-up (slot 0 of its class's vtable `0x820118F8`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (276, 81)-(277, 23). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289D00` | `Zone27::Setup` | Overridden | Zone 27's set-up (slot 0 of its class's vtable `0x82011904`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (219, 77)-(220, 19). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289D68` | `Zone28::Setup` | Overridden | Zone 28's set-up (slot 0 of its class's vtable `0x82011910`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (140, 19)-(142, 9). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289DD0` | `Zone29::Setup` | Overridden | Zone 29's set-up (slot 0 of its class's vtable `0x8201191C`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (14, 99)-(16, 0). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289E38` | `Zone30::Setup` | Overridden | Zone 30's set-up (slot 0 of its class's vtable `0x82011928`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (33, 5)-(35, 13). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289EA0` | `Zone31::Setup` | Overridden | Zone 31's set-up (slot 0 of its class's vtable `0x82011934`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (72, 104)-(73, 11). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289F08` | `Zone32::Setup` | Overridden | Zone 32's set-up (slot 0 of its class's vtable `0x82011940`, called by TrackZones::Create): Zone::Reset, then its 2 ranges (section, slice): (246, 39)-(246, 87); (181, 88)-(182, 14). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_82289FB0` | `Zone33::Setup` | Overridden | Zone 33's set-up (slot 0 of its class's vtable `0x8201194C`, called by TrackZones::Create): Zone::Reset, then its 2 ranges (section, slice): (246, 88)-(247, 26); (181, 25)-(181, 87). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228A058` | `Zone34::Setup` | Overridden | Zone 34's set-up (slot 0 of its class's vtable `0x82011958`, called by TrackZones::Create): Zone::Reset, then its 2 ranges (section, slice): (248, 0)-(249, 68); (186, 113)-(185, 25). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228A100` | `Zone35::Setup` | Overridden | Zone 35's set-up (slot 0 of its class's vtable `0x82011964`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (249, 69)-(250, 53). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228A168` | `Zone36::Setup` | Overridden | Zone 36's set-up (slot 0 of its class's vtable `0x82011970`, called by TrackZones::Create): Zone::Reset, then its 2 ranges (section, slice): (251, 14)-(251, 93); (186, 40)-(186, 80). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228A208` | `Zone37::Setup` | Overridden | Zone 37's set-up (slot 0 of its class's vtable `0x8201197C`, called by TrackZones::Create): Zone::Reset, then its 6 ranges (section, slice): (252, 94)-(256, 15); (252, 94)-(242, 25) taking 239 at forks; (194, 22)-(191, 20) taking 188 at forks; (194, 22)-(177, 25) taking 174 at forks; (76, 89)-(82, 28) taking 79 at forks; (76, 89)-(257, 0) taking 83 at forks. Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1200 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228A3B0` | `Zone38::Setup` | Overridden | Zone 38's set-up (slot 0 of its class's vtable `0x82011988`, called by TrackZones::Create): Zone::Reset, then its 2 ranges (section, slice): (258, 1)-(258, 155); (193, 55)-(194, 21). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228A458` | `Zone39::Setup` | Overridden | Zone 39's set-up (slot 0 of its class's vtable `0x82011994`, called by TrackZones::Create): Zone::Reset, then its 6 ranges (section, slice): (260, 40)-(263, 17) taking 261 at forks; (260, 40)-(237, 15) taking 235 at forks; (203, 127)-(197, 25) taking 195 at forks; (203, 127)-(173, 14) taking 171 at forks; (46, 17)-(49, 26) taking 47 at forks; (46, 17)-(52, 15) taking 50 at forks. Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1216 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228A608` | `Zone40::Setup` | Overridden | Zone 40's set-up (slot 0 of its class's vtable `0x820119A0`, called by TrackZones::Create): Zone::Reset, then its 2 ranges (section, slice): (264, 45)-(264, 120); (202, 5)-(203, 77). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228A6B0` | `Zone41::Setup` | Overridden | Zone 41's set-up (slot 0 of its class's vtable `0x820119AC`, called by TrackZones::Create): Zone::Reset, then its 2 ranges (section, slice): (265, 5)-(267, 17); (199, 1)-(202, 6). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228A758` | `Zone42::Setup` | Overridden | Zone 42's set-up (slot 0 of its class's vtable `0x820119B8`, called by TrackZones::Create): Zone::Reset, then its 2 ranges (section, slice): (269, 74)-(269, 236); (204, 119)-(205, 21). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228A800` | `Zone43::Setup` | Overridden | Zone 43's set-up (slot 0 of its class's vtable `0x820119C4`, called by TrackZones::Create): Zone::Reset, then its 6 ranges (section, slice): (270, 52)-(274, 31); (270, 52)-(234, 9) taking 232 at forks; (206, 1)-(209, 20) taking 207 at forks; (206, 1)-(1, 2) taking 168 at forks; (25, 9)-(24, 22) taking 22 at forks; (25, 9)-(28, 30) taking 26 at forks. Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1200 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228A9A8` | `Zone44::Setup` | Overridden | Zone 44's set-up (slot 0 of its class's vtable `0x820119D0`, called by TrackZones::Create): Zone::Reset, then its 2 ranges (section, slice): (276, 81)-(277, 23); (210, 0)-(210, 131). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228AA50` | `Zone45::Setup` | Overridden | Zone 45's set-up (slot 0 of its class's vtable `0x820119DC`, called by TrackZones::Create): Zone::Reset, then its 2 ranges (section, slice): (278, 80)-(279, 21); (215, 5)-(217, 18). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228AAF8` | `Zone46::Setup` | Overridden | Zone 46's set-up (slot 0 of its class's vtable `0x820119E8`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (223, 41)-(212, 3). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228AB60` | `Zone47::Setup` | Overridden | Zone 47's set-up (slot 0 of its class's vtable `0x820119F4`, called by TrackZones::Create): Zone::Reset, then its 4 ranges (section, slice): (280, 15)-(280, 55); (281, 15)-(281, 55); (221, 51)-(223, 40); (222, 51)-(223, 40). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1200 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228AC58` | `Zone48::Setup` | Overridden | Zone 48's set-up (slot 0 of its class's vtable `0x82011A00`, called by TrackZones::Create): Zone::Reset, then its 4 ranges (section, slice): (282, 0)-(285, 11); (283, 0)-(285, 11); (219, 77)-(221, 50); (219, 77)-(222, 50). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1200 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228AD50` | `Zone49::Setup` | Overridden | Zone 49's set-up (slot 0 of its class's vtable `0x82011A0C`, called by TrackZones::Create): Zone::Reset, then its 2 ranges (section, slice): (286, 0)-(286, 50); (219, 24)-(219, 55). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228ADF0` | `Zone50::Setup` | Overridden | Zone 50's set-up (slot 0 of its class's vtable `0x82011A18`, called by TrackZones::Create): Zone::Reset, then its 6 ranges (section, slice): (287, 4)-(290, 7) taking 288 at forks; (287, 4)-(245, 9) taking 243 at forks; (225, 17)-(227, 13); (178, 17)-(180, 9); (119, 43)-(124, 14) taking 122 at forks; (119, 43)-(127, 28) taking 125 at forks. Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1200 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228AF90` | `Zone51::Setup` | Overridden | Zone 51's set-up (slot 0 of its class's vtable `0x82011A24`, called by TrackZones::Create): Zone::Reset, then its 2 ranges (section, slice): (290, 8)-(291, 14); (224, 112)-(94, 25) taking 243 at forks. Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228B048` | `Zone52::Setup` | Overridden | Zone 52's set-up (slot 0 of its class's vtable `0x82011A30`, called by TrackZones::Create): Zone::Reset, then its 2 ranges (section, slice): (291, 15)-(291, 80); (224, 75)-(224, 110). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228B0E8` | `Zone53::Setup` | Overridden | Zone 53's set-up (slot 0 of its class's vtable `0x82011A3C`, called by TrackZones::Create): Zone::Reset, then its 3 ranges (section, slice): (115, 52)-(119, 3) taking 113 at forks; (95, 10)-(103, 17) taking 96 at forks; (95, 10)-(103, 17) taking 97 at forks. Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1216 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228B1D0` | `Zone54::Setup` | Overridden | Zone 54's set-up (slot 0 of its class's vtable `0x82011A48`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (115, 20)-(115, 51). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228B238` | `Zone55::Setup` | Overridden | Zone 55's set-up (slot 0 of its class's vtable `0x82011A54`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (0, 0)-(0, 0). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228B298` | `Zone56::Setup` | Overridden | Zone 56's set-up (slot 0 of its class's vtable `0x82011A60`, called by TrackZones::Create): Zone::Reset, then its 2 ranges (section, slice): (113, 37)-(114, 97); (105, 145)-(106, 36). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228B340` | `Zone57::Setup` | Overridden | Zone 57's set-up (slot 0 of its class's vtable `0x82011A6C`, called by TrackZones::Create): Zone::Reset, then its 2 ranges (section, slice): (112, 232)-(113, 36); (107, 10)-(107, 78). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228B3E8` | `Zone58::Setup` | Overridden | Zone 58's set-up (slot 0 of its class's vtable `0x82011A78`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (107, 288)-(107, 348). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228B450` | `Zone59::Setup` | Overridden | Zone 59's set-up (slot 0 of its class's vtable `0x82011A84`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (111, 112)-(111, 257). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228B4B8` | `Zone60::Setup` | Overridden | Zone 60's set-up (slot 0 of its class's vtable `0x82011A90`, called by TrackZones::Create): Zone::Reset, then its 2 ranges (section, slice): (139, 10)-(146, 12) taking 142 at forks; (109, 40)-(93, 13) taking 91 at forks. Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228B578` | `Zone61::Setup` | Overridden | Zone 61's set-up (slot 0 of its class's vtable `0x82011A9C`, called by TrackZones::Create): Zone::Reset, then its 2 ranges (section, slice): (151, 1)-(152, 45); (161, 55)-(161, 149). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228B620` | `Zone62::Setup` | Overridden | Zone 62's set-up (slot 0 of its class's vtable `0x82011AA8`, called by TrackZones::Create): Zone::Reset, then its 2 ranges (section, slice): (6, 12)-(8, 69); (9, 69)-(11, 16). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228B6D0` | `Zone63::Setup` | Overridden | Zone 63's set-up (slot 0 of its class's vtable `0x82011AB4`, called by TrackZones::Create): Zone::Reset, then its 2 ranges (section, slice): (5, 20)-(5, 90); (12, 80)-(13, 70). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228B778` | `Zone64::Setup` | Overridden | Zone 64's set-up (slot 0 of its class's vtable `0x82011AC0`, called by TrackZones::Create): Zone::Reset, then its range (section, slice): (17, 27)-(19, 13). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228B7E0` | `Zone65::Setup` | Overridden | Zone 65's set-up (slot 0 of its class's vtable `0x82011ACC`, called by TrackZones::Create): Zone::Reset, then its 2 ranges (section, slice): (30, 205)-(30, 292); (45, 374)-(45, 504). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228B880` | `Zone66::Setup` | Overridden | Zone 66's set-up (slot 0 of its class's vtable `0x82011AD8`, called by TrackZones::Create): Zone::Reset, then its 2 ranges (section, slice): (30, 683)-(34, 20) taking 31 at forks; (38, 0)-(44, 35). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228B938` | `Zone67::Setup` | Overridden | Zone 67's set-up (slot 0 of its class's vtable `0x82011AE4`, called by TrackZones::Create): Zone::Reset, then its 2 ranges (section, slice): (55, 258)-(55, 476); (75, 271)-(75, 379). Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228B9D8` | `Zone68::Setup` | Overridden | Zone 68's set-up (slot 0 of its class's vtable `0x82011AF0`, called by TrackZones::Create): Zone::Reset, then its 2 ranges (section, slice): (56, 75)-(56, 181); (72, 104)-(74, 20) taking 73 at forks. Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1184 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228BA88` | `Zone69::Setup` | Overridden | Zone 69's set-up (slot 0 of its class's vtable `0x82011AFC`, called by TrackZones::Create): Zone::Reset, then its 3 ranges (section, slice): (56, 210)-(58, 35) taking 57 at forks; (67, 56)-(72, 10) taking 69 at forks; (67, 56)-(72, 10) taking 70 at forks. Native: one routine (`SetUpZone`) over the table `kZoneRanges`; the range built at the original's stack place (frame 1216 + 96) so the copy's unfilled list slots are the same bytes. |
| `sub_8228BB70` | `TrackZones::Create` | Overridden | The zones' owner for the race: operator new (1,199,156 bytes), TrackZones::TrackZones, stored at `0x8280F1F4` (0 if new fails: ours stops there). The followed racer: 1 when the race data's play mode (+827888) is 6, its word +444820 (read before the new) is 2, the current stage's first word (Stages::Copy `sub_820FFED8` into the frame + 112) isn't 1 and `[0x826B72E4]` is 0; else 0. Its vehicle (Racers::Vehicle). The 128-slot list reset, the 70 zones (+1036 + 17,116 x i) added in order, then each zone's set-up (vtable slot 0) with (its place, the vehicle): ours directly for the 70, else through the vtable with the pair at frame + 96. Runs in a 240-byte guest frame as the original. Once a HUD set-up (`sub_82210038`). |

### `native_race_scene`

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_8215B628` | `RaceScene::RaceScene` | Overridden | Constructor: sets up the scene's light sets and post-effect values. |
| `sub_8215B698` | `RaceScene::Create` | Overridden | Makes the scene, or 0 when the allocation fails. |
| `sub_8215B4A8` | `RaceScene::DestroyCars` | Overridden | Frees the cars' records from the scene's +16. |
| `sub_8215B6F0` | `RaceScene::Destroy` | Overridden | Frees the cars' records and deletes the scene. |
| `sub_8215A370` | `RaceLights::InitEntry` | Overridden | Sets up one light entry, by its index. |
| `sub_8215AF70` | `RaceLights::SetUp` | Overridden | Sets up the light entries and counts the two kinds. |
| `sub_8228C498` | `Glows::SetParams` | Overridden | Sets the 11 glow floats. |
| `sub_8228C9A8` | `RaceScene::SetEffectParams` | Overridden | Sets the color filters' parameters; split screen uses filters 6 and 10, else filter 2. |
| `sub_8215A758` | `RaceSceneMachine::TogglePause` | Overridden | Toggles pause and the post effects' pause state on the scene. |
| `sub_8215B0D0` | `RaceSceneMachine::Resume` | Overridden | Clears the resume flag (+9608) and runs the post effects' pause toggle when it was set. |
| `sub_82158A88` | `RaceScene::UnloadScenery` | Overridden | Scenery::Unload and Destroy, then RecordClear(0, 0, 49, 0, 0). |
| `sub_82159728` | `RaceScene::Teardown` | Overridden | UnloadScenery, CarScene::StartTeardown, CarScene::Update 50 times, PostEffects::DestroyRace, the three screen objects destroyed, freed and cleared. |
| `sub_8215A778` | `RaceSceneMachine::OnDraw` | Overridden | Race::DrawStep on the scene (through subtick's wrapper). |
| `sub_8215B090` | `RaceSceneMachine::OnStart` | Overridden | `sub_82159798` (the course scenery made) on the scene, +9608 = 0. |
| `sub_8215B488` | `RaceSceneMachine::OnSetUp` | Overridden | RaceScene::SetUp on the scene. |
| `sub_8215B498` | `RaceSceneMachine::OnUpdate` | Overridden | RaceScene::Update on the scene. |
| `sub_8215B738` | `RaceSceneMachine::OnEnd` | Overridden | Teardown, then RaceScene::Destroy. |
| `sub_8215B0F8` | `RaceScene::SetUp` | Overridden | Race::SetUpCarScene (wrapped), RaceLights::SetUp, the screen objects (split screen: post passes 5, 9, 6, 7, 11, 10 and two 1024 x 288; else 1, 2, 3 and one 1024 x 576), RaceScene::SetEffectParams. |
| `sub_8215B2A8` | `RaceScene::Update` | Overridden | RaceLights::Update, Scenery::Update, Car::TickUpdate, sub_821324E0, then each player's speed effect: started with the nitrous on, stopped off, its strength km/h / 300. |
| `sub_8215B768` | `RaceSceneMachine::Init` | Overridden | r3 the scene machine: RaceScene::Create, state 1, its 11 transitions from a table. |

### `native_shader_objects`

The graphics library's shader objects. A file's object is 592 bytes when its magic's low 7 bits are set (a vertex shader), else 56.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_822A5B08` | `ShaderFile::Parse` | Overridden | r3 the file, r4 a 16-byte record: the file, the object's size, the microcode and its size. |
| `sub_822A5CD0` | `VertexShader::Init` | Overridden | r3 the object (cleared, 592 bytes), r4 the microcode: the fetch count at +60, the fetch words at +68, their constants at +196. |
| `sub_822A5B58` | `PixelShader::Init` | Overridden | r3 the object (cleared, 56 bytes), r4 the microcode at +24. |
| `sub_822A7348` | `VertexShader::CopyHeader` | Overridden | The 592 bytes cleared, the file's header copied after them (XMemCpy). |
| `sub_822A7210` | `PixelShader::CopyHeader` | Overridden | The 56 bytes cleared, the file's header copied after them (XMemCpy). |
| `sub_822A7388` | `VertexShader::Create` | Overridden | r3 the file: the object (XMemAlloc 0x24800000) and its microcode (0xA5800000, a 0x0BADF00D word after it, flushed); the object or 0. |
| `sub_822A7250` | `PixelShader::Create` | Overridden | As the vertex shader's, the microcode XMemAlloc'd 0xB5800000, no flush. |
| `sub_8257A620` | `Mesh::LoadShaders` | Overridden | r3 the model, r4 its shader section: the pairs' objects and microcode (AllocPhysicalEx flags 4 vertex, 0x404 pixel; the vertex microcode copied with XMemCpy, the pixel one with memcpy). |
| `sub_820A08B8` | `Shaders::OnPairLoaded` | Overridden | The archive's callback for a shared pair (r6 the context): the tables at 0x826AF998 (vertex) and 0x826AD978 (pixel), then the context deleted. |

### `native_screen_objects`

The race's screen object: +52 its strength, +76096 its UvMap. The UvMap and UvColumn trees and the rings' set-up stay recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_8212E928` | `ScreenObject::SetSpeed` | Overridden | f1 the strength, clamped to [0.0, 1.0], into +52 (+27 = 1); when running (+24), sub_8212E440 with 0.0 first. |
| `sub_8212DDE0` | `ScreenObject::Release` | Overridden | The vertex declaration (+0) and texture (+4) released with the device locked. |
| `sub_82131B98` | `ScreenObject::~ScreenObject` | Overridden | Release, then UvMap::~UvMap on +76096. |
| `sub_8212DB48` | `ScreenObject::Start` | Overridden | When its camera pass (+56) is recorded this frame and it isn't running: running (+24), and its source's (+64) slots 13, 21, 22 (f1) kept at +28, +32, +36. |
| `sub_8212DBF8` | `ScreenObject::Stop` | Overridden | +26 = 1 when running and not already set. |

### `native_scene_models`

The scene models' records and links, on the record types in `game/scene_loads.h` and `SceneModel` in `game/scene_models.h`.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820F0CE0` | `Accessories::Get` | Overridden | [0x826B51F0], the accessories' set. |
| `sub_820D9480` | `SceneModel::Accessory` | Overridden | r3 an interior: the set's entry by its +140 (3: none), + 48, or 0. |
| `sub_82173DA0` | `SceneModel::OnSoundLoaded` | Overridden | The archive's callback for SetUp's two sounds: the slot's byte (0x826C7DF8) up, its word (0x826C7E54) = 1 at 2. |
| `sub_820E6F60` | `SceneWheels::SetRecord` | Overridden | +16776 = r4. |
| `sub_820DC710` | `SetCarModel` | Overridden | +24 = the car model. |
| `sub_820DEF70` | `SceneParts::Link` | Overridden | +24 the car model, +28 its skeleton ([model + 24] + 3760). |
| `sub_820DEF88` | `SceneParts::SetRecord` | Overridden | +37248 = r4. |
| `sub_820E3398` | `SceneInterior::Link` | Overridden | +24 the car model, +28 and +32 its skeleton and node block. |
| `sub_820E3220` |  | Overridden | +11452 = r4. |
| `sub_820D3910` | `CarModel::SetRecord` | Overridden | memcpy of the 3,696-byte car record to +32. |
| `sub_820D3780` | `Record12::Reset` | Overridden | +0 = -1, +4 and +8 the float at 0x82001BD8. |
| `sub_820D07D0` | `Layer::Reset` | Overridden | A 64-byte vinyl layer or sticker record's defaults. |
| `sub_820D0848` | `CarRecord::Reset` | Overridden | The 3,696-byte car record's defaults: its vectors, its 54 layers reset, the layers' kinds and the part order. |
| `sub_820D31A0` | `PartsRecord::Reset` | Overridden | The 60-byte parts record cleared, +52 = 3. |
| `sub_820D3488` | `InteriorRecord::Reset` | Overridden | The 120-byte interior record cleared, then its defaults. |
| `sub_820D3100` | `CockpitRecord::Reset` | Overridden | +0 to +16 cleared, the interior record at +24. |
| `sub_820D3548` | `WheelsRecord::Reset` | Overridden | The 156-byte wheels record's defaults. |
| `sub_820D3128` | `Pool4Record::Reset` | Overridden | The 52-byte record cleared, then 1.0 at nine floats. |
| `sub_820D4250` | `CarRecord::SetW` | Overridden | 1.0 into the car record's rows and layers. |
| `sub_820D94D8` | `SceneModelRecord::Reset` | Overridden | The 4,244-byte record: kind 1, then each part's defaults. |
| `sub_820DAF08` | `SceneModelRecord::SceneModelRecord` | Overridden | CarRecord::SetW on +16, Record12::Reset on +4080 and +4092. |
| `sub_820D7B98` | `CarRecord::Copy` | Overridden | r3 to, r4 from: the fields one by one and a 44-byte memcpy of the part order. |
| `sub_820DAF58` | `SceneModelRecord::Copy` | Overridden | +0, the car record, then the other records (memcpy). |
| `sub_820C3AB0` | `CarModel::AllocPages` | Overridden | VirtualAlloc(r5 bytes) into [r4]. |
| `sub_820D9E48` | `SceneModel::Update` | Overridden | Every frame: the deferred build's countdown (+5044, +5040), then the interior's accessory anchored when there is one. |
| `sub_820E0458` | `SceneParts::Apply` | Overridden | Unless its record is kind 1, r4 copied to +108 (60 bytes) and the parts rebuilt (sub_820E0188). |
| `sub_820E3E20` | `SceneInterior::Apply` | Overridden | r4 (120 bytes) copied to +40 and the cockpit's +28, the six lights' +452, then sub_820E3500. |
| `sub_820D9A10` | `SceneModel::ReloadDecals` | Overridden | With +5036 set (not kind 3): the car record set from +48 and the decals rebuilt. |
| `sub_820D9AC8` | `SceneModel::AddSecondWheels` | Overridden | Once (+5032): the scene's pool 5 entry made and linked; 1, or 0 when done before. |
| `sub_820C58E0` | `ScenePools::SetUpB` | Overridden | The car scene's pool r4 object r5 (List::At on +4896 + 12 x pool); 0 unless in use (+16 = 3); set up from r6 by the pool (0 to 7; the wheels' set-up a guest call). Returns the object. |
| `sub_820D6668` | `Pool4Object::OnLoaded` | Overridden | When its slot's request is r3: Model::Load of r4 into +112, the buffer released, state 3. |
| `sub_820D67F8` | `Pool4Object::Load` | Overridden | The record to +28 (52); asset 1115 + 226 x block (set A) or 11256 + 197 x block into the slot at +80 (OnLoaded). |
| `sub_820D68C0` | `CarParts::OnPartLoadedA` | Overridden | Archive::Load's callback (r3 the request, r6 the parts): the matching slot of 216's model loaded, its buffer released, state 3. |
| `sub_820D6938` | `CarParts::OnPartLoadedB` | Overridden | As OnPartLoadedA over 17 slots. |
| `sub_820D6D40` | `CarParts::LoadSetA` | Overridden | Each of 216 slots loads asset 893 + 226 x block + i (LoadSlot::LoadShared, OnPartLoadedA). |
| `sub_820D9538` | `SceneModel::Build` | Overridden | Traffic: no car model (-1), no cockpit, its body (pool 6) and wheels. Others: car model, parts, interior, lights, wheels; a cockpit for kind 2 in a scene with cockpits (its record from the parts words, +5 and +7 adjusted), else +5080 = 1. |
| `sub_820DA420` | `SceneModel::ApplyRecord` | Overridden | Once SceneModel::LoadsDone (`sub_820D9FE0`): block 5's choice; the car record to the car model; scene +4 0: the parts and interior applied in place; else new ones made and the old released. Kind 2 in a cockpit scene: the cockpit made again. |
| `sub_820DB0C8` | `SceneModel::SetUp` | Overridden | +5024 = 1, the record copied, the wheels record's kind; block 5's interior choice; +4916 = 0.3 or 0.1 by the scene's +4; in a race scene outside mode 5 ([0x825F3264]) its slot's (+20) engine sounds cleared and loaded (0x826062A0's ids by block and variant); then built now, or held (+5040) while +5044 counts. |
| `sub_820DB488` | `SceneCarModel::SetUp` | Overridden | +3728 = the car scene; CarRecord::Copy to +32; the first set's pool 0 claimed and set up from it into +24. |
| `sub_820DBAF0` | `SceneCockpit::SetUp` | Overridden | The record to +36 (144); the first set's cockpit body (pool 2) into +32 and set up; its interior (car scene pool 3) into +28, marked the cockpit's (+11656, +11612), linked, its +28 and +32 the body's +208 and +496; SetUpB of it with +60. |
| `sub_820DC718` | `ScenePool4::SetUp` | Overridden | As SceneParts::SetUp with pool 4: the record (52) to +32, the object in +28. |
| `sub_820DEF98` | `SceneParts::SetUp` | Overridden | The record to +108 (memcpy, 60); the first set's pool 1 claimed into +104, given the car model, set up from +108. |
| `sub_820E33B8` | `SceneInterior::SetUp` | Overridden | +11668 = the car scene; the record to +40 (120); the first set's pool 3 into +36 (its +3088 = 1 for a cockpit's), given the car model, set up. |
| `sub_820E5588` | `SceneTraffic::SetUp` | Overridden | +9796 = the car scene; the record to +32 (3,696); the first set's pool 6 into +9760, set up from the caller's record. |
| `sub_820D6DA0` | `CarParts::LoadSetB` | Overridden | Set B's 17 slots from +96: asset 11060 + 197 x block plus, by slot, a parts record word and an offset (slot 1 7 x word 0 + word 1 + 16; 13 and 16 fixed; 7, 9 and 14 none; 4 none when its word is 13), each through LoadSlot::LoadShared with OnPartLoadedB. With `--unlock_cut_cars`, a cut car's words go through `CutCars_PartWord` first; the record is left as it is. |
| `sub_820D71C0` | `CarParts::Load` | Overridden | The 60-byte record copied (memcpy) to +28; then by the pools' model set ([+106000] +8): 0 CarParts::LoadSetA, 1 LoadSetB, others nothing. |
| `sub_820D86C0` | `TrafficCar::Load` | Overridden | CarRecord::Copy to +32; +7392 = the first set; LoadSlot::Load of asset 22528 + the car's number into the node slot (+3744, TrafficCar::OnFileLoaded); on failure the error sprintf'd into a buffer on its 1,136-byte frame; then a 16 x 16 A8R8G8B8 Texture::Create into the release words +3728 and +3732. |

### `native_save_data`

The save data's defaults, on `SaveData` and its parts (`game/save_data.h`); a memset's clear is done in place, then the fields that aren't 0 set. SaveData::NewGame (`sub_82113FB0`) keeps `unlock_cut_cars`' override, which calls ours.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82105830` | `Stats::Stats` | Overridden | The stats' records' defaults. |
| `sub_82113828` | `Stats::ResetRecords` | Overridden | The 15 records' defaults (their three indices -1), then +720 = 0. |
| `sub_82113880` | `Stats::Reset` | Overridden | The stats cleared and their defaults. |
| `sub_82113D28` | `SaveData::Clear` | Overridden | Progress::Clear: the 119,908 bytes cleared, its fields, Stats::Reset on +48. |
| `sub_821134F8` | `BitSet400::SetAll` | Overridden | Bits 0 to 399 set. |
| `sub_82105A18` | `ControlMap::SetDefault` | Overridden | The 15 actions' buttons. |
| `sub_82105AB8` | `Options::SetDefaults` | Overridden | The options and their four control maps. |
| `sub_82105E98` | `CourseRecords::Reset` | Overridden | The header cleared, then the 22 records' own reset (sub_82105E20). |
| `sub_82105748` | `SaveData::Delete` | Overridden | The slot's save (0x826B5838 + 4 x slot) deleted and cleared. |
| `sub_82105938` | `SaveData::Create` | Overridden | A save (129,200 bytes) made for the slot and its defaults set. |
| `sub_8209F718` | `Players::ResetControllers` | Overridden | Controller i = i (0x826AA884), then 0x826B73F8 = 1. |
| `sub_82209868` | `MenuList::Init` | Overridden | A menu list: its count, shown, cursor words, and its flags VirtualAlloc'd anew; the 9th and 10th arguments at the caller's r1 + 84 and + 92. |
| `sub_8221F7A8` | `TitleScreen::ResetPlayer` | Overridden | The title's menu list set up, the player flags, save 0 made again, the controllers reset. |
| `sub_820CCA60` | `Defaults::Table50A8` | Overridden | 0x826B4D88. |
| `sub_820CCA70` | `Defaults::Table3044` | Overridden | 0x826B2D24. |
| `sub_820CCA80` | `Defaults::Table3E34` | Overridden | 0x826B3B14. |
| `sub_820CCA90` | `Defaults::Table3C24` | Overridden | 0x826B3904. |
| `sub_820CCAA0` | `Defaults::Table50E4` | Overridden | 0x826B4DC4. |
| `sub_821057E8` | `SaveData::TwoPlayerBlock` | Overridden | Slot 1's word. |
| `sub_821057F8` | `SaveData::Teardown` | Overridden | The input recordings, the replay and the race data freed, save 0 deleted, the data tables freed. Never runs in play. |
| `sub_821058B0` | `SaveData::CreateTwoPlayerBlock` | Overridden | The two-player block (240,100 bytes: two players' save data up to their course records, one set of options) made into slot 1 (0x826B583C), both stats made, Progress::SetDefaults on each half and the options' defaults. |
| `sub_82105D88` | `CourseRecords::Of` | Overridden | r3 + 20 + 408 x (course x 2 + traffic), r4 the pair. |

### `native_accessories`

The interior accessories (`src/game/accessories.cpp`, types in `src/game/accessories.h`): the set at [0x826B51F0] (32 bytes: three entries of 1,104 bytes, each a count, an AccessoryFile at +4 and the accessory at +48, then a scale), the accessory's constructor and destructor, the skeleton's destructor, and the 36-byte AccessoryFile (+4 the asset, +8 the archive's serial, +12 its state: 0 none, 1 loading, 2 loaded, +16 the data, +20 its size, +24 whether the data is its own pages, +28 a callback and +32 its context). The archive, VirtualAlloc and VirtualFree, the entries' own constructors and destructors, the skeleton's construction and the accessory's texture stay recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820F0AE0` | `AccessoryFile::AccessoryFile` | Overridden | The vtable (0x82006710) and the defaults. |
| `sub_820F0A80` | `AccessoryFile::SetData` | Overridden | r4 the data, r5 whether it's the file's own; loaded. |
| `sub_820F0B20` | `AccessoryFile::Load` | Overridden | r4 the asset, r5 a buffer (0: its own pages), r6 a callback and r7 its context: Archive::Load with OnArchiveDone; the serial. |
| `sub_820F0AB0` | `AccessoryFile::OnArchiveDone` | Overridden | For the file's serial: loaded, then its callback with r6 its context. |
| `sub_820F0760` | `AccessoryFile::FreeData` | Overridden | [r3] VirtualFree'd and cleared. |
| `sub_820F0BC0` | `AccessoryFile::Reset` | Overridden | Its own data cancelled or freed, its defaults. |
| `sub_820F0C48` | `AccessoryFile::~AccessoryFile` | Overridden | Its vtable, `AccessoryFile::Reset`, then the empty base vtable (0x82000A40). |
| `sub_820F0648` | `AccessoriesBase::AccessoriesBase` | Overridden | The vtable (0x82006704), the three entries 0. |
| `sub_820F09E8` | `AccessoriesBase::~AccessoriesBase` | Overridden | Its vtable, `Accessories::ReleaseAll`, then the empty base vtable. |
| `sub_820F0CF0` | `Accessories::Accessories` | Overridden | The base, the vtable (0x82006718), the scale 1.0. |
| `sub_820F0DD8` | `Accessories::New` | Overridden | 32 bytes of pages made a set, or 0. |
| `sub_820F0EC8` | `Accessories::Create` | Overridden | The set made once. |
| `sub_820F0D90` | `Accessories::SetScale` | Overridden | r4 the scale to each entry's accessory (+1024) and the set's +16. |
| `sub_820F0E20` | `Accessories::Free` | Overridden | The set at [r3] destroyed (vtable slot 0) and its pages freed. |
| `sub_820F0F08` | `Accessories::Destroy` | Overridden | The set freed, if there is one. |
| `sub_820F0968` | `Accessories::ReleaseAll` | Overridden | Each held entry released once. |
| `sub_820F0920` | `Accessories::Release` | Overridden | r4 the index (3: none): its count down, destroyed at 0. |
| `sub_820F0870` | `Accessories::AcquireEntry` | Overridden | r4 the index, r5 the texture: the entry made (its file loaded) or its count up; the accessory, or 0. |
| `sub_820F0D48` | `Accessories::Acquire` | Overridden | AcquireEntry, then the set's scale to the accessory. |
| `sub_820EF0C8` | `Accessory::Accessory` | Overridden | `PartModel::PartModel`, vtable 0x820066C0, its two files (+464, +500) and skeleton (+544) made, its position and rotation (+992, +1008) (0, 0, 0, 1), its scale (+1024) 1, +1044 = 1. |
| `sub_820EF180` | `Accessory::~Accessory` | Overridden | The skeleton and files destroyed, then `PartModel::~PartModel`. |
| `sub_820EFE58` | `AccessorySkeleton::~AccessorySkeleton` | Overridden | Its vtables (0x820066D8, +176 0x820066D4) and its members' (+216, +220, +240) put back, its file (+180) destroyed, +176 the empty vtable, then `sub_82580088`. |
| `sub_820EF0C0` | `Accessory::Step` | Overridden | r3 the accessory, r4 the job queue: its skeleton's step (AccessorySkeleton::Step, ours, called directly). |  <!-- replaces --> |
| `sub_820EF1D8` | `Accessory::Finish` | Overridden | Once the model's file has loaded: Model::Load from its two files (r4: the files reset), then once the skeleton is set up the anchor (+992) from its anchor node's translation and +1048 = 1. Returns +1048. |  <!-- new --> |
| `sub_820EF288` | `Accessory::SetAnchor` | Overridden | AccessorySkeleton::Move, then the anchor = the matrix's position. |  <!-- new --> |
| `sub_820EF2D8` | `Accessory::BindSkin` | Overridden | The skin matrices (`sub_82570698`, now called directly) with the skeleton's matrices, then sub_8257A8D0 for each skinned shape (Mesh +428 = 1). |
| `sub_820EF358` | `Accessory::RecordEntry` | Overridden | A chunk of three command list slots (two constant blocks, kind 3, a shape's record, kind 4); returns the first. |  <!-- new --> |
| `sub_820EF3D8` | `Accessory::SetTexture` | Overridden | The texture kept (+1040); once loaded and when the model's XPR has more textures, every material of groups 0 and 1 of the shape (or all) given it. |  <!-- new --> |
| `sub_820EF4D0` | `Matrix::FromScaleRotationTranslation` | Overridden | The identity (memcpy), the scale on the diagonal, RotateX, Y, Z each multiplied in, the position as row 3. |  <!-- new --> |
| `sub_820EF5C0` | `Accessory deleting destructor` | Overridden | Accessory::~Accessory, operator delete with r4 bit 0. |  <!-- new --> |
| `sub_820EF8F8` | `Accessory::Draw` | Overridden | The step's job waited for, the world matrix built; when visible (+1044 bit 0) BindSkin and DrawShapes (now called directly) with the pass's +144. |
| `sub_820EF9A8` | `AccessorySkeleton::WaitForStep` | Overridden | The job at +216 waited for (sub_82095138). |  <!-- new --> |
| `sub_820EFB78` | `AccessorySkeleton::Move` | Overridden | The anchor matrix copied in; before the first step also the start matrix and +416 = (0,0,0,1). |  <!-- new --> |
| `sub_820EFEE8` | `AccessorySkeleton deleting destructor (+176)` | Overridden | r3 - 176, then sub_820F0458's steps. |  <!-- new --> |
| `sub_820EFEF0` | `AccessorySkeleton::SetUp` | Overridden | Once its node file has loaded: Skeleton::SetUp, the first node whose name holds "root" as the anchor node, set up, reset. Returns +260. |  <!-- new --> |
| `sub_820F0270` | `AccessorySkeleton::AccessorySkeleton` | Overridden | SkeletonBase, vtables, its file, its job, the identity matrices, no swing. |  <!-- new --> |
| `sub_820F0458` | `AccessorySkeleton deleting destructor` | Overridden | The destructor, operator delete with r4 bit 0. |  <!-- new --> |
| `sub_820F06B0` | `AccessoryEntry::OnLoaded` | Overridden | The entry file's three parts given to the accessory's files, Finish(1), SetTexture(+1040, -1). |  <!-- new --> |
| `sub_820F07B0` | `AccessoryEntry::New` | Overridden | 1104 bytes of pages: count 1, its file and accessory built; or 0. |  <!-- new --> |
| `sub_820F0818` | `AccessoryEntry::Destroy` | Overridden | The accessory and file destroyed, the pages freed, the slot cleared. |  <!-- new --> |
| `sub_820F0960` | `(empty slot)` | Overridden | Nothing. |  <!-- new --> |
| `sub_820F0A30` | `AccessoriesBase deleting destructor` | Overridden | The destructor, operator delete with r4 bit 0. |  <!-- new --> |
| `sub_820F0C90` | `AccessoryFile deleting destructor` | Overridden | The destructor, operator delete with r4 bit 0. |  <!-- new --> |
| `sub_820F0E70` | `Accessories::~Accessories (deleting)` | Overridden | Vtable 0x82006718, AccessoriesBase::~AccessoriesBase, operator delete with r4 bit 0. |  <!-- new --> |
| `sub_820EF610` | `Accessory::DrawShape` | Overridden | The two groups' sort keys (`0x8296DD6C`, `0x8296DD60`) given the mesh's +436 (at most 680) while it draws; for each group with materials its record (Model::RecordShape) handed to the renderer (`[0x8296DD7C]` slot 4) at -depth (group 0) or depth, and with a second view again with its object at depth 0 (group 0's record by `sub_8257BA38`); group 1's second sort key is the caller's stack word at r1 + 84. |
| `sub_820EF838` | `Accessory::DrawShapes` | Overridden | r4/r5 the view-projection and world, r6/r7 a second view's (r6 0 none), r8/r9 its sort keys, r10 a shape (-1 all): the object's constants (Recorder::RecordObject), the world's (`sub_8257AD90`), then each shape drawn at the object's depth (+72). |
| `sub_820EF9B0` | `AccessorySkeleton::Reset` | Overridden | Each node's state (+136) back to the file's rest pose (translation, angles, scale; the extra row for nodes with bit 0x40), angle and angle speed 0, the anchor and start matrices the identity (memcpy'd from the frame), +416 and the swing (0, 0, 0, 1), steps 0. |
| `sub_820EFBF0` | `AccessorySkeleton::SwingNode` | Overridden | r4 the bone, r5 the swing: a swinging bone (bit 0x100, with a parent) placed at its parent's matrix; while stepping its point (BoneMatrix +0) moved back by the swing and down 0.2 (after its first step), on by its velocity (+32, x 0.075), kept within its length (NodeRecord +140) of the parent, its velocity pulled toward the parent (x 3) and damped (0.9); the matrix's position the point. Before the first step the point hangs its length below the parent at rest. |
| `sub_820EFFA0` | `AccessorySkeleton::Swing` | Overridden | The anchor's move since the start, less +416, times max(pow(1.3, rise), 1) (pow called twice, as the game's max) x 1.3, averaged into the swing vector (x 0.5); each bone swung (`sub_820EFBF0`); while stepping (+152, +264), the angle driven by the swing's length (sign the swing's x; gain 1.2 falling, 0.6 rising; x 0.8), its speed damped (0.675, 0.9), +416 the anchor's move and the start matrix the anchor's; then `sub_8257FBD8`, `sub_82580D60`, steps = 1. |
| `sub_820F04A8` | `AccessorySkeleton::Update` | Overridden | The node matrices; each bone's y angle a quarter turn plus atan2 of the anchor's forward (x, z) plus the swing's angle, the bone matrices; the skeleton base's node matrices (`sub_82581AA8`); the swing. |
| `sub_8256F630` | `SkinMatrices::Allocate` | Overridden | r3 a count: under the lock `0x8296DD90` (ScopedLock), that many matrices from this frame's block of the pool at `0x8296DBE0` (index, two used counts, two blocks, the limit); 0 and an error print (`sub_82586A00`) when full. |
| `sub_82570698` | `SkinMatrices::Build` | Overridden | r3 the nodes' matrices, r4 the bones', r5 a count: matrices from the pool, each the transpose of bone x node (vmsum4fp128 dots, each read from its element 0). Returns them (ours writes nothing when the pool is full; the game writes at guest address 0). |
| `sub_82580398` | `AccessorySkeleton::NodeMatrices` | Overridden | Each plain node (kind 4 or below): its angles wrapped into -pi..pi and stored back, its matrix the identity turned by them (RotateX, RotateY, RotateZ into the frame's +208, each multiplied in), then by the file's matrix, at its translation. |
| `sub_825805F0` | `AccessorySkeleton::BoneMatrices` | Overridden | Each bone (bit 0x80): its matrix the identity turned by its state's angles (read as each turn comes; frame +144), then the file's matrix, at its translation. |
| `sub_820F05A8` | `AccessorySkeleton::Step` | Overridden | r3 the skeleton, r4 the job queue: the step's job (+216) set up (AccessorySkeleton::Update on the skeleton, not queued, its queue word 0), then handed to the queue (slot 1) or, with no queue (as Accessory::Step always calls it), AccessorySkeleton::Update at once. |

### `native_strings_and_font`

The string table at [0x826B5914] (2,256 bytes: +0 the 17 files, +68 their loaded flags, +136 the mask, +2188 the counts). The font's drawing and the formatting stay recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_8210A990` | `Strings::Init` | Overridden | The table made once (VirtualAlloc). |
| `sub_8210A980` | `Strings::OnLoaded` | Overridden | The archive's callback: [r6] = 1. |
| `sub_8210A668` | `Strings::Release` | Overridden | r4 a mask: each loaded file's count down, freed at 0. |
| `sub_821082C0` | `Font::IsLoaded` | Overridden | 1 when a page is asked for and each one asked for is loaded. |
| `sub_8210A898` | `Strings::IsLoaded` | Overridden | 1 when a file is asked for, each one is loaded, and the font is. |
| `sub_8220FA18` | `Text::IsLoaded` | Overridden | The table and the font. |
| `sub_8210A930` | `Strings::Get` | Overridden | r4 the id: its file by the bounds at 0x82007DB0, DataFile::GetEntry of the rest. |
| `sub_8210A6F0` | `Strings::PageCount` | Overridden | r4 the text: its page breaks (0xFFD1). |
| `sub_8210A718` | `Strings::CopyPage` | Overridden | r4 out, r5 the text, r6 the page, r7 the lines to skip: the page appended (wcscat). |
| `sub_821083C0` | `Font::OutCode` | Overridden | r4 a vertex: 1/2/4 left of, right of, across the clip rectangle; 8/16/32 above, below, across.|new |
| `sub_82108488` | `Font::SetParams` | Overridden | r4 the style: kept at +16; the top left (+56/+60) = the position less (scale - 1) × the scale origin, a whole pixel; the spacings (+8256/+8260) from the style's ints.|new |
| `sub_82108578` | `Font::LineWidth` | Overridden | r4 a line: as TextWidth for one line (to `\n` or a page break); justified text the plain sum. f1.|new |
| `sub_82108688` | `Font::LineY` | Overridden | r4 the line count, r5 the line: its y by the vertical alignment in the box (+72); a line is the cell height × the glyph scale (truncated) plus the line spacing; justified text sets the line spacing that fills the box. An unknown alignment leaves f1.|new |
| `sub_82108930` | `Font::LineGlyphs` | Overridden | r4 a line: the glyphs in it (16-bit; colors not counted). Leaves r10.|new |
| `sub_82108980` | `XPR::Release` | Overridden | r3 a slot: its XPR destroyed (`sub_8257CA60`), freed (operator delete) and the slot cleared.|new |
| `sub_82108C50` | `Font::TextWidth` | Overridden | r4 the style, r5 the text: the widest line up to a page break (each glyph's advance × the glyph scale, truncated, plus the letter spacing but for justified text), less the spacing, × the scale; f1. A `\n` counts its own advance.|new |
| `sub_82109100` | `Font::LineX` | Overridden | r4 a line: its x by the horizontal alignment in the box (+68 × the scale), a whole pixel; justified text sets the letter spacing that fills the box (Font::LineGlyphs). An unknown alignment gives the line's width. f1.|new |
| `sub_821095B8` | `Font::Load` | Overridden | r4 a mask of pages: added to +12; each page asked for without a file gets a page (operator new, 28 bytes), its file's memory (VirtualAlloc of the asset's size, assets 22654-22657 at 0x82007BF4) and Archive::Load with Font::OnPageLoaded.|new |
| `sub_82109B28` | `Font::Init` | Overridden | The font (8,400 bytes, VirtualAlloc) into [0x826B58E0], set up by Font::Font (recompiled).|new |
| `sub_8210A7B0` | `Strings::FormatGrouped` | Overridden | r4 an int, r5 the output (appended): its magnitude with thousands separators, a negative one then the whole output after a '-' ("--2147483648" for the smallest int). The original where its 256-unit buffer would overrun or the output has 0xFFFF.|new |
| `sub_8210AAC0` | `Strings::FormatV` | Overridden | r4 the output (appended), r5 a string id, r6 a va_list (8-byte slots): the string with 0xFFD7 (an inner string id), 0xFFEC-0xFFF5 (`%Nd`), 0xFFE2-0xFFEB (`%.Nf` of the slot's double as a float), 0xFFD8-0xFFE1 (`%0Nd`), 0xFFD3 (grouped) and 0xFFD2 (`sub_82108B90`) replaced; the numbers by the game's swprintf in a 2,752-byte guest frame (+96 the format, +608 the text). Returns r4.|new |
| `sub_8210ACF0` | `Strings::Format` | Overridden | As FormatV with the arguments as varargs (r6-r10 stored at the caller's r1 + 40, the va_list), no 0xFFD2; a 2,736-byte frame.|new |
| `sub_8210AEF8` | `Text::Init` | Overridden | No arguments, once at boot: Font::Init, then Strings::Init.|new |
| `sub_825BE990` |  | Overridden | A static initializer: the font's four pixel shader sources at 0x826B58E4 (12 bytes each: the HLSL from `[0x825F32C4]`.., its strlen, 0).|new |
| `sub_82109348` | `Font::Font` | Overridden | +0 the video output (the owner `[0x8265CD68]`'s slot 7, then slot 3), +4 the command list and +8 the render queue (the render manager `[0x826AA880]`'s slot 8, then slots 1 and 2); Device::Lock (its word at the 128-byte frame's +88), Font::CreateShaders, Device::Unlock; the pages (+20) and their files (+40) cleared; the ten colors at +8336 (255 234 0, 44 242 242, 82 240 105, 198 66 14, 0 255 0, 127 127 127, then zeros); +12 = 0. Returns 14.|new |
| `sub_8210A5C0` | `swprintf` | Overridden | r3 the buffer, r4 the format, r5.. the arguments: r5-r10 stored in the caller's parameter area (+32 to +79, the stack arguments after them) and that handed to vswprintf (`sub_8258F420`) as the va_list, from a 96-byte frame (the va_list kept at +80).|new |

### `native_game_modes`

The modes' state machines: up to 200 entries of 48 bytes (a 16-byte key, the handler at +16), the count at +9600. StateTable::Handle (`sub_82106410`) keeps `title_screen.cpp`'s override, which calls ours.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82106980` | `Modes::Modes` | Overridden | r4 the owner: the vtable and the modes' globals. |
| `sub_821061D0` | `StateKey::Equals` | Overridden | The two keys' four words. |
| `sub_82106230` | `StateTable::IndexOf` | Overridden | The key's entry, or -1. |
| `sub_821062E8` | `StateTable::Add` | Overridden | r4 the key, r5 the handler: replaced, or a new entry. |
| `sub_82106380` | `StateTable::Find` | Overridden | The key's handler, or the default one (0x826B5848, made once). |
| `sub_82107230` | `StateTable::StateMachine` | Overridden | The 200 entries cleared, their handlers empty (0x82006954). |
| `sub_82106D98` | `Mode::Mode` | Overridden | The vtables. |
| `sub_8215BCB8` | `RaceOverlaysMachine::SetFlags` | Overridden | The 25 overlays' +772 and +776 = 1. |
| `sub_8215BDA0` | `RaceOverlaysMachine::ClearFlags` | Overridden | +772, +776 and +780 = 0. |
| `sub_8215BCF0` | `RaceOverlaysMachine::SetFlag820` | Overridden | +772 = 1, +776 = 0. |
| `sub_8215BD30` | `RaceOverlaysMachine::ResetOverlays` | Overridden | Each overlay's vtable slot 3, then +780 = 1. |
| `sub_82106170` | `Transition::Assign` | Overridden | An entry copied, its handler's target pointed at its own object. |  <!-- new --> |
| `sub_82106290` | `Transition::Make` | Overridden | An entry made from a key and a handler. |  <!-- new --> |
| `sub_82106CD8` | `RaceModeMember::DeletingDestructor` | Overridden | The destructor, then operator delete with r4 bit 0. |  <!-- new --> |
| `sub_82106D28` | `ModeType8Member::~ModeType8Member` | Overridden | Its front-end members' destructors (recompiled). |  <!-- new --> |
| `sub_821074E0` | `RaceMode::RaceMode` | Overridden | Mode::Mode, dispatcher emptied, vtables, its nine state machines (and the member, XPR and overlays list). |  <!-- new --> |
| `sub_82107640` | `RaceMode::~RaceMode` | Overridden | RaceOverlays::Destroy, the XPR's and the member's destructors, the base vtables. |  <!-- new --> |
| `sub_821076B8` | `RaceMode::DeletingDestructor` | Overridden | The destructor, then operator delete with r4 bit 0. |  <!-- new --> |
| `sub_82107708` | `ModeType8Member::ModeType8Member` | Overridden | Its front-end members and four screen machines. |  <!-- new --> |
| `sub_82107798` | `ModeType8::ModeType8` | Overridden | Mode::Mode, dispatcher emptied, vtables, its member. |  <!-- new --> |
| `sub_82107820` | `ModeType8::~ModeType8` | Overridden | Its member's destructor, the base vtables. |  <!-- new --> |
| `sub_82107880` | `ModeType8::DeletingDestructor` | Overridden | The destructor, then operator delete with r4 bit 0. |  <!-- new --> |
| `sub_821503B0` | `RaceMode::Init` | Overridden | Each state machine set up (the race flow's, the director's, the race states', the scene machine's and the overlays' ours, called directly; the course set-up's, the race world's, 8216C590's and 82175238's recompiled), all given to the dispatcher, sub_82245470(1, 0, -1), the next-mode delegate. |  <!-- replaces --> |
| `sub_821506B8` | `Buffer28::Free` | Overridden | The block VirtualFree'd (MEM_RELEASE) and cleared. |  <!-- new --> |
| `sub_8222D748` | `Mode::NoNextMode` | Overridden | The answer cleared. |  <!-- new --> |
| `sub_822342E8` | `ModeType6::ModeType6` | Overridden | Mode::Mode, dispatcher emptied, +848 = 0, vtables. |  <!-- new --> |
| `sub_82243E90` | `ModeType7::ModeType7` | Overridden | Mode::Mode, dispatcher emptied, vtables. |  <!-- new --> |
| `sub_82243F28` | `Mode::DeletingDestructor` | Overridden | The base vtables, then operator delete with r4 bit 0. |  <!-- new --> |
| `sub_8215C618` | `RaceOverlaysMachine::Init` | Overridden | r3 the overlays machine: state 0, its 33 transitions from a table (the overlays made, set up, run, recorded while paused, freed; their flags by the race's messages). |

### `native_screen_constructors`

The front end's screen constructors, on the types in `game/screen_constructors.h`: each sets its vtable and defaults (mostly -1 for no node), then its own node numbers, and makes its members in order.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82256928` | `NodeBase::NodeBase` | Overridden | Constructor. |
| `sub_8224C888` | `PanelGroupBase::PanelGroupBase` | Overridden | Constructor. |
| `sub_8224B148` | `PanelCBase::PanelCBase` | Overridden | Constructor. |
| `sub_8224A9F0` | `PanelDBase::PanelDBase` | Overridden | Constructor. |
| `sub_8224C958` | `PanelEBase::PanelEBase` | Overridden | Constructor. |
| `sub_8222E2A0` | `PanelE::PanelE` | Overridden | Constructor. |
| `sub_8224D468` | `PanelFBase::PanelFBase` | Overridden | Constructor. |
| `sub_8222F730` | `Panel6C::Panel6C` | Overridden | Constructor. |
| `sub_8223F270` | `Panel7C::Panel7C` | Overridden | Constructor. |
| `sub_8222F8A0` | `Panel6D::Panel6D` | Overridden | Constructor. |
| `sub_8223F450` | `Panel7D::Panel7D` | Overridden | Constructor. |
| `sub_8222E388` | `Panel6F::Panel6F` | Overridden | Constructor. |
| `sub_8223DE58` | `Panel7F::Panel7F` | Overridden | Constructor. |
| `sub_8222E128` | `PanelGroup::PanelGroup` | Overridden | Constructor. |
| `sub_8222F6C8` | `PanelGroup6B::PanelGroup6B` | Overridden | Constructor. |
| `sub_8223F218` | `PanelGroup7B::PanelGroup7B` | Overridden | Constructor. |
| `sub_82248770` | `PanelSetBase::PanelSetBase` | Overridden | Constructor. |
| `sub_822477C0` | `GroupPair::GroupPair` | Overridden | Constructor. |
| `sub_8224A9A8` | `MachineScreen::MachineScreen` | Overridden | Constructor. |
| `sub_82233FE8` | `Type6Screen0::Type6Screen0` | Overridden | Constructor. |
| `sub_82243B48` | `Type7Screen0::Type7Screen0` | Overridden | Constructor. |
| `sub_822457A0` | `NodeTable::NodeTable` | Overridden | Constructor. |
| `sub_82245818` | `PairedNodeTable::PairedNodeTable` | Overridden | Constructor. |
| `sub_822458D0` | `ColorNodeTable::ColorNodeTable` | Overridden | Constructor. |
| `sub_8224FC08` | `ListScreen::ListScreen` | Overridden | Constructor. |
| `sub_8224FD70` | `ListPartBase::ListPartBase` | Overridden | Constructor. |
| `sub_8224FF58` | `ListPartInnerBase::ListPartInnerBase` | Overridden | Constructor. |
| `sub_82250018` | `ListPartInner::ListPartInner` | Overridden | Constructor. |
| `sub_82250280` | `ListPart::ListPart` | Overridden | Constructor. |
| `sub_822549B0` | `NodeListScreen::NodeListScreen` | Overridden | Constructor. |
| `sub_82254B38` | `TitledListScreen::TitledListScreen` | Overridden | Constructor. |
| `sub_82257D50` | `NodeScreen::NodeScreen` | Overridden | Constructor. |
| `sub_82235090` | `Type6NodeScreen::Type6NodeScreen` | Overridden | Constructor. |
| `sub_82234B50` | `Type6Screens::Type6Screens` | Overridden | Constructor. |
| `sub_822446C8` | `Type7Screens::Type7Screens` | Overridden | Constructor. |

### `native_collision`

The collision shapes: their constructors, getters, bounds and placements. The box-box tests, impacts and pair solver stay recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820BD000` | `Query::Query` | Overridden | Constructor: the two shapes cleared, the four point sets' pointers set, the vectors' w cleared (`game/collision.h`, `Query`). |
| `sub_820BAE70` | `Shape::Shape` | Overridden | Constructor: the center at 0, radius 0, no rotation, its four defaults (0.5, 0.5, 0.25, 0.05) (`game/collision.h`, `Shape`). |
| `sub_820BAFD0` | `BoxShape::BoxShape` | Overridden | Constructor: Shape::Shape, the corners' and faces' w cleared, BoxShape::SetCorners. |
| `sub_820B9D38` | `BoxShape::Corner` | Overridden | r3 + 176 + 16 x r4. |
| `sub_820B9D48` | `BoxShape::Face` | Overridden | r3 + 304 + 32 x r4. |
| `sub_820BA4C8` | `BoxShape::SetCacheWord` | Overridden | +160 + 4 x r4 = r5. |
| `sub_820BA4D8` | `BoxShape::CacheWord` | Overridden | +160 + 4 x r4. |
| `sub_820BA8A8` | `BoxShape::CopyCache` | Overridden | r4's 16-byte cache into r3's. |
| `sub_820BA998` | `Shape::Radius` | Overridden | f1 = +32. |
| `sub_820BA1C8` | `BoxShape::LowerCorner` | Overridden | r4 the axis: the corner of the axis' face with the lower distance. |
| `sub_820BA210` | `BoxShape::FaceDistance` | Overridden | r4 the face, r5 a point: the dot with its direction less its distance. |
| `sub_820BA150` | `BoxShape::Translate` | Overridden | r4 added to the corners and center, the faces' distances moved. |
| `sub_822B8A90` | `WordAt8` | Overridden | r3's +8 (shared). |
| `sub_820BA978` | `CollisionShape::CurrentCenter` | Overridden | +8's +48. |
| `sub_820BA988` | `CollisionShape::PreviousCenter` | Overridden | +4's +48. |
| `sub_820BAB08` | `CollisionShape::Type` | Overridden | The shape's vtable slot 4. |
| `sub_820BAC48` | `CollisionShape::Previous` | Overridden | The shape's slot 4, then +4. |
| `sub_820BAC88` | `CollisionShape::Current` | Overridden | The shape's slot 4, then +8. |
| `sub_820BAA50` | `CollisionShape::UpdateBounds` | Overridden | Every tick: the box around the previous and current centers, grown by the radius. |
| `sub_820BA8F8` | `CollisionShape::~CollisionShape` | Overridden | The two placements deleted and cleared. |
| `sub_822DF518` | `Query::SetShapes` | Overridden | +0, +4 = r4, r5 (shared). |
| `sub_820BC740` | `Contact::Set` | Overridden | r4 to +0, r5 to +16 and +32, f1 and f2 to +48 and +52. |
| `sub_820BC690` | `Contact::Flip` | Overridden | +16 and +32 scaled by -1. |
| `sub_82468988` | `BoxShape::CornerCount` | Overridden | 8 (a constant getter the linker shares). |
| `sub_82469648` | `BoxShape::FaceCount` | Overridden | 6 (shared). |
| `sub_820B9D58` | `BoxShape::EdgeCount` | Overridden | 12 (shared). |
| `sub_820B9DF8` | `BoxShape::EdgeStart` | Overridden | The edge r4's first corner (0x825F0D04). |
| `sub_820B9E10` | `BoxShape::EdgeEnd` | Overridden | The edge r4's second corner (0x825F0D34). |
| `sub_820B9E28` | `BoxEdges::Start` | Overridden | The edge r3's first corner. |
| `sub_820B9E40` | `BoxEdges::End` | Overridden | The edge r3's second corner. |
| `sub_820B9840` | `BoxShape::SetCorners` | Overridden | r3 the box, r4 and r5 its low and high corners (in its own space): the center (their sum x 0.5), the radius (half the diagonal), the half extents and their inverses, the 8 corners (corner i takes the low corner's x, y, z where bit 0, 1, 2 of i is set), the 6 faces (+x, +y, +z through the high corner, -x, -y, -z through the low one), the cache cleared, no rotation. r3 comes back as the axes' last row (+96), as the original leaves it, for its virtual callers (slot 6, `sub_820BB0B8`). |
| `sub_820B9AB0` | `BoxShape::Place` | Overridden | Virtual slot 9: r3 the box, r4 a matrix, r5 the box to place (the template's type asked, unused): its half extents and inverses copied, its center and corners through the matrix, the faces along the matrix's rows (distance through corner 0; the minus faces' distances 2 x the half extent less the plus face's, a fused step), the axes the rows. r3 as SetCorners'. |
| `sub_820B9D60` | `BoxShape::FaceDirection` | Overridden | Virtual slot 16: r3 the box, r4 an edge: the +x, +y, +z face normals scaled by the edge's three factors (16-byte entries at `0x825F0D70`, writable data, read each time) and summed into the one shared vector at `0x826B2AC0`, returned. |
| `sub_820BB4D0` | `BoxShape::BoxShape(const&)` | Overridden | r3 the new box, r4 the box: Shape::Shape(const&) (`sub_820BA9A0`), the box's vtable `0x82002B10`, the half extents, inverses and cache words, the corners (128 bytes) and faces (192) by memcpy. Returns r3. From `CollisionShape::Place` and `sub_820BF4C8`. |
| `sub_820BB060` | `BoxShape::Clone` | Overridden | Virtual slot 5: r3 the box, r4 memory or 0 (then 496 bytes from operator new `sub_8258C000`): a new box (`sub_820BAFD0`) from r3's corners 7 and 0. Returns it, or 0 when there's no memory. |
| `sub_820BAF88` | `Shape::DeletingDestructor` | Overridden | Virtual slot 0 (the box's too): r3 the shape, r4 the flags: the vtable back to Shape's (`0x82002A88`), freed with bit 0 (operator delete `sub_8258C868`). Returns r3. |
| `sub_820BB3C8` | `CollisionShape::SetUp` | Overridden | r3 a shape record (a collision object's +32), r4 the shape, r5 the body's matrix, r6 memory or 0: the old placed copies deleted (slot 0, r4 = 1) and cleared, two clones (slot 5) each placed by the matrix (slot 9), +0 the shape, the motion the identity (`sub_82291120`), the bottom lowering 0.0, the bounds. From `CollisionObject::Init` (`sub_820B78A0`). |
| `sub_820BB5A0` | `CollisionShape::Place` | Overridden | Every tick for each active object: r3 the record, r4 the body's matrix. The two copies swapped (last tick's current becomes the previous; the old previous is placed anew); when the copy is a box (slot 4 answers 2) and the bottom lowering (+112) isn't 0.0, placed from a copy of the shape on the stack with its low corner's y lowered by it (BoxShape::BoxShape(const&), SetCorners), else from the shape (slot 9); the cache carried over (slot 22), the motion, the bounds. From `sub_820B7838` and `CollisionWorld::Update` (`sub_820B9158`). |
| `sub_820BAB20` | `CollisionShape::Translate` | Overridden | r3 the record, r4 an offset: the current copy moved (slot 10), the motion's position again (as UpdateMotion), the bounds. From `CollisionObject::Translate` (`sub_820B7A00`, a response's push). |
| `sub_820BB968` | `CollisionPair::NextCheckTime` | Overridden | r3 a pair: in f1, the world's clock (`0x826B2A60`) plus (the centers' distance less both shapes' radii) over the bodies' speeds summed (`sub_820B6740`); the clock plus the step (`0x826B2A64`) when either object's +272 or +276 is set or the speeds sum to 0.0. From `CollisionWorld::SolvePairs` (`sub_820B8648`). |
| `sub_820BBC78` | `CollisionPair::Solve` | Overridden | r3 a pair; returns 1 when the objects touched. A query in its frame (Query::Query, the two shape records): separated (`Query::Separated`, the pair's +24 the cache): 0. Else up to 10 impacts and then up to 3 push-outs along the direction from B's previous center to A's (scaled per axis by both objects' +208, (1, 0, 0) when its squared length is under 0.01, normalized), each answered by `CollisionPair::Respond`; returns 1 after a response when either object doesn't push out of the other or the boxes came apart (`Query::SeparatedAfterMove`). A fixed body where the impulse applies runs the recompiled solver with every override under it recompiled too (RigidBody::ContactImpulseWith reads its stack's leftovers then). From `CollisionWorld::SolvePairs`. |
| `sub_820BE2C8` | `BoxBox::SwapForImpact` | Overridden | r3 a query: the contact flipped, A and B swapped and their blocks (+8 with +16, +12 with +20). From `BoxBox::FindImpact` and `sub_820BE698`, `sub_820BE9E8` (other shapes, never run). |
| `sub_820BEA28` | `BoxBox::SwapForPushOut` | Overridden | r3 a query: the direction (+96) x -1.0, the contact flipped, A and B swapped and their current blocks (+12, +20). From `BoxBox::FindPushOut` and `sub_820BEA88` (never run). |
| `sub_820BF960` | `BoxBox::FindPushOut` | Overridden | The push-out table's box-box entry (`0x825F0E40` entry 8): r3 a query. Unless a current block is wholly beyond a face of the other: `BoxBox::PushOutCorners`, swapped, again, swapped back; when no depth was found, `BoxBox::PushOutEdges`. |
| `sub_820BA9A0` | `Shape::Shape(const&)` | Native | The vtable `0x82002A88`, +16 to +32 and the center copied, the axes (+64, 48 bytes) by memcpy, +112. Only from `BoxShape::BoxShape(const&)`. Its floats are copied bit for bit (the recompiled lfs/stfs quiet a signaling NaN on x86; the Xbox's don't). |
| `sub_820BACC8` | `CollisionShape::UpdateMotion` | Native | r3 a record: the motion (+48) from the previous copy to the current one: rows the current axes dotted with the previous ones, the position the move of the center, then that with the turn taken about the current center. Only from `CollisionShape::Place`. |
| `sub_820BA268` | `BoxShape::RelativePlacement` | Native | r3 box A, r4 a block, r5 box B: B as A's unit box sees it: its center ((dot(B's center, A's normal i) - A's distance i) x A's inverse half extent i + 1.0, fused) and the 3x3 (B's normal j against A's normal i, times A's inverse half extent i and B's half extent j, each entry's products in the game's order). Only from `BoxBox::Separated`. |
| `sub_820BA438` | `BoxShape::RelativeCenter` | Native | As `sub_820BA268`, the center only. Only from `BoxBox::SeparatedAfterMove`. |
| `sub_820BB148` | `BoxBox::FaceSeparates` | Native | r3 and r4 a face of one box at its previous and current placement, r5 and r6 the other box's two placements: whether the other's center is out past its reach along the face's normal at both (the previous gap below the reach: no). Only from `BoxBox::Separated`. |
| `sub_820BCF00` | `BoxBox::Outcode` | Native | r3 a block: which faces of the unit box it's wholly beyond (its center past 1.0 + its reach along the axis: bits 1, 2 for x, 4, 8 for y, 16, 32 for z). From `BoxBox::Separated` and `SeparatedAfterMove`. |
| `sub_820BC7B0` | `BoxBox::BlockCorners` | Native | r3 a block: its 8 corners (+80, 32 bytes apart: corner 0 the center plus the three axes, then 1, 3, 2, 6, 4, 5, 7 each twice an axis from one before it) and each corner's outcode (+16). Only from `BoxBox::Separated`. |
| `sub_820BCB20` | `BoxBox::MoveCorners` | Native | A block's corners moved by an offset (`sub_82291DF8`), their outcodes again. Only from `BoxBox::SeparatedAfterMove`. |
| `sub_820BD0B8` | `BoxBox::Separated` | Native | r3 a query, r4 the pair's cache: the cached face (A's in bits 0x3F, B's in 0x3F00) tried first (`BoxBox::FaceSeparates`); else B in A's unit box at both placements and their outcodes, a shared bit keeps them apart (cached); the same for A in B (cached << 8); else the cache cleared and the four blocks' corners made. Only from `Query::Separated`. |
| `sub_820BD340` | `Query::Separated` | Native | r3 a query, r4 the cache: both shapes boxes (slot 4 = 2): `BoxBox::Separated`, else `sub_820BCD60` (other shapes, never run). Only from `CollisionPair::Solve`. |
| `sub_820BD3B0` | `BoxBox::SeparatedAfterMove` | Native | r3 a query, after a response moved the boxes: the current blocks' centers again and their outcodes; one sharing a bit with its previous block's: 1. Else each current block's corners moved by its center's change. Only from `Query::SeparatedAfterMove`. |
| `sub_820BD518` | `Query::SeparatedAfterMove` | Native | As `sub_820BD340`, with `BoxBox::SeparatedAfterMove`. Only from `CollisionPair::Solve`. |
| `sub_820BCCB8` | `Query::FindImpact` | Native | r3 a query: the contact reset (depth 0.0, time and +88 2.0), the impact test for the two shapes' types (`0x825F0E64`, entry type A x 3 + type B, through the table); 1 when the time is under 1.01. Only from `CollisionPair::Solve`. |
| `sub_820BCC08` | `Query::FindPushOut` | Native | r3 a query, r4 a direction (copied to +96): the contact reset, the push-out test from `0x825F0E40` likewise; 1 when the depth is above 0.0. Only from `CollisionPair::Solve`. |
| `sub_820BEAD8` | `BoxBox::CornerImpacts` | Native | r3 a query: each of A's corners that crossed into B between the placements (beyond a face before, not now): the time it crosses that face within the face, the earliest under the query's sets the contact (Contact::Set with the corner, B's face normal, the depth -FaceDistance, the time). Only from `BoxBox::FindImpact`. |
| `sub_820BDF88` | `BoxBox::PushOutCorners` | Native | r3 a query: the direction in B's unit box; for each of A's corners inside B, the push out along it (`sub_820BDF10` per axis, recompiled), the longest kept; back in world units along B's normals; deeper than the query's: the contact with that direction (`sub_820BC6E0`, recompiled). Only from `BoxBox::FindPushOut`. |
| `sub_820BEEB8` | `BoxBox::EdgesCrossing` | Native | r3 12 words out, r4 a block: for each edge (the edge tables at `0x825F0D04`, `0x825F0D34`), 1 when it passes through a face of the unit box (its ends' outcodes differ and share no bit; the crossing within the face, a NaN counting as within); whether any does. Only from `BoxBox::PushOutEdges`. |
| `sub_820BF158` | `BoxBox::PushOutEdges` | Native | r3 a query: each crossing edge of A against each of B's: the normal across both (turned away from B's edge, slot 16), the gap along it (at least 0.001, a double), the midpoints close enough, pushing along the query's direction; the smallest gap, under 100000.0 and deeper than the query's, sets the contact at B's edge's midpoint. Only from `BoxBox::FindPushOut`. |
| `sub_820BB6B0` | `CollisionPair::Respond` | Native | r3 object A, r4 object B, r5 the query's contact: pushed apart (when either's push-out groups +260 take the other's groups +244, depth + 0.01 above 0.0: each moved by `CollisionObject::Translate` by its share, the other's mass over both; a fixed one isn't moved, the other takes it all), an impulse (`RigidBody::ContactImpulseWith` x `[0x825F0E34]` along the normal into `CollisionObject::AccumulateForce`, when either's response groups +256 take the other), a contact on each (`CollisionObject::AddContact`: the point, the normal, the impulse, the other object and its groups). Only from `CollisionPair::Solve`. |

### `native_car_physics`

The car physics' set-ups and accessors. Float steps are the originals'. The vehicle's step and the collision world stay recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820AEBA0` | `CarData::SetDefaults` | Overridden | Its fields set and its calls made, in the original's order. |
| `sub_820AEE68` | `CarData::CarData` | Overridden | Its fields set and its calls made, in the original's order. |
| `sub_820B4160` | `Vehicle::Vehicle` | Overridden | Its fields set and its calls made, in the original's order. |
| `sub_820BC280` | `CollisionSurfaces::Reset` | Overridden | Its fields set and its calls made, in the original's order. |
| `sub_820BC398` | `CollisionWorld::ResetSurfaces` | Overridden | Its fields set and its calls made, in the original's order. |
| `sub_820BA8D0` | `CollisionShape::Init` | Overridden | Its fields set and its calls made, in the original's order. |
| `sub_820B7988` | `CollisionObject::CollisionObject` | Overridden | Its fields set and its calls made, in the original's order. |
| `sub_820B79E0` | `CollisionObject::~CollisionObject` | Overridden | Its fields set and its calls made, in the original's order. |
| `sub_820B77C8` | `RigidBody::RigidBody` | Overridden | Its fields set and its calls made, in the original's order. |
| `sub_820B6180` | `Vehicle::RefreshFromBody` | Overridden | Its fields set and its calls made, in the original's order. |
| `sub_820B3AB8` | `Vehicle::SetValue2388` | Overridden | +2388 = f1 clamped, +2385 = r4's byte, +2396 = 1.0 - f1 x k clamped (fused). |
| `sub_820B3B28` | `Vehicle::SetGearValues` | Overridden | The gear's ratios into +2304 and +2308, +2312 to +2324. |
| `sub_820B0360` | `Vehicle::RampReverseThrottle` | Overridden | +288 ramped by the car's rate (fused) up to 1.0, or 0.0. |
| `sub_820B03A8` | `Vehicle::RampHandbrake` | Overridden | +296 the same. |
| `sub_820B03F0` | `Vehicle::SurfaceValue` | Overridden | r4 the wheel: its surface record's +0, or 0.0. |
| `sub_820B0938` | `Wheel::Copy` | Overridden | r4 into r3, field by field. |
| `sub_820B0BA8` | `WheelRecord2::Copy` | Overridden | The 120 bytes. |
| `sub_820B7050` | `RigidBody::SetCenterOfMassPosition` | Overridden | sub_82291258 on +224, then UpdateOrigin. |
| `sub_820B7088` | `RigidBody::SetOrientation` | Overridden | r4 to +80 normalized, then UpdateOrientation and UpdateOrigin. |
| `sub_820B70D8` | `RigidBody::SetVelocity` | Overridden | r4 scaled by +4 into +176, then UpdateVelocity. |
| `sub_820B7120` | `RigidBody::SetInertia` | Overridden | +352 and their inverses at +368, then UpdateOrientation. |
| `sub_820BC040` | `CollisionSurface::A` | Overridden | f1 by r3's bits (0x01000000, 0x02000000, 0x04000000, else the default). |
| `sub_820BC088` | `CollisionSurface::B` | Overridden | As A. |
| `sub_820BC0D0` | `CollisionSurface::C` | Overridden | As A. |
| `sub_820BC118` | `CollisionSurface::D` | Overridden | As A. |
| `sub_820BC378` | `CollisionSurface::OfC` | Overridden | C. |
| `sub_820BC380` | `CollisionSurface::OfD` | Overridden | D. |
| `sub_820BC388` | `CollisionSurface::OfA` | Overridden | A. |
| `sub_820BC390` | `CollisionSurface::OfB` | Overridden | B. |
| `sub_820B3CA0` | `Vehicle::SetBrake` | Overridden | f1 clamped to [0.0, 1.0] into +292. |
| `sub_820B3CD0` | `Vehicle::SetHandbrake` | Overridden | f1 clamped into +296. |
| `sub_820B3D00` | `Vehicle::SetThrottle` | Overridden | f1 clamped into +284. |
| `sub_820B0448` | `Vehicle::SurfaceValue20` | Overridden | The record's +20 (0.0), into the wheel's +612. |
| `sub_820B04A0` | `Vehicle::SurfaceValue12` | Overridden | The record's +12 (1.0), into +600. |
| `sub_820B04F8` | `Vehicle::SurfaceValue16` | Overridden | The record's +16 (1.0), into +604. |
| `sub_820BC160` | `CollisionSurface::SetA` | Overridden | r4's bits, f1. |
| `sub_820BC1A8` | `CollisionSurface::SetB` | Overridden | As SetA. |
| `sub_820BC1F0` | `CollisionSurface::SetC` | Overridden | As SetA. |
| `sub_820BC238` | `CollisionSurface::SetD` | Overridden | As SetA; its default slot differs from D's getter, as in the original. |
| `sub_820B65A8` | `RigidBody::SetPosition` | Overridden | r4 the position: the body's matrix put there, the origin from it, the center of mass = it + the offset (+192) turned by the orientation (+224). |
| `sub_820B68D8` | `RigidBody::EffectiveMassAt` | Overridden | r4 three floats out, r5 a point: per world axis e, 1 / ((e / m + ((r x e) I^-1) x r) . e), r the point less the center of mass. |
| `sub_820B6B18` | `RigidBody::ContactImpulse` | Overridden | r4 a point, r5 a normal; f1 the impulse that stops the point moving into the surface (0.0 when it moves away); the effective mass kept at +512. |
| `sub_820B6BE8` | `RigidBody::FrictionImpulse` | Overridden | r3 out, r4 the body, r5 a point, r6 the normal, f1 x f2 the limit: against the point's sliding (n x (n x v), normalized), at most the limit and ContactImpulse along it; zero when it doesn't slide (|v|^2 0, or the sliding's at most 0.01). Returns out. |
| `sub_820B6D10` | `RigidBody::UpdateOrigin` | Overridden | The center of mass (+16) from the orientation's position row; the origin (+208) = it less the turned offset; the body's matrix's position (origin, 1.0). |
| `sub_820B6DD8` | `RigidBody::UpdateOrientation` | Overridden | The orientation (+224) from the quaternion (+80), its rows into the body's matrix, the world inverse inertia (+416) = R diag(+368) R^T (two Matrix::Multiply). |
| `sub_820B6F68` | `RigidBody::UpdateVelocity` | Overridden | Velocity = momentum x 1/m; the speed (+160) and direction (+144, (1, 0, 0) at rest); above the speed cap (+48) the velocity and momentum brought down to it. |
| `sub_820B7168` | `RigidBody::ContactImpulseWith` | Overridden | r3 body A, r4 a point, r5 the normal, r6 body B; f1 the impulse stopping the two points closing (0.0 when parting); A's +512 the pair's effective mass. With a fixed body (byte +0 = 1; the original reads that body's term from its stack's leftovers) the adapter runs the original. |
| `sub_820B7318` | `RigidBody::UpdateAngularVelocity` | Overridden | Angular velocity (+96) = the world inverse inertia x the angular momentum (+400); above the spin cap (+112) both scaled down to it. |
| `sub_820B73A0` | `RigidBody::SetAngularVelocity` | Overridden | r4 the angular velocity: the angular momentum = R (I (R^T w)), then UpdateAngularVelocity. |
| `sub_820B7458` | `RigidBody::ApplyImpulses` | Overridden | f1 the step: the torque and force summed into the angular momentum and momentum (and cleared), the velocities updated; nothing when fixed. |
| `sub_820B74F8` | `RigidBody::Integrate` | Overridden | f1 dt (twice a tick, 1/60): torque into the angular momentum (damped by +384, fused), the rotation turned by the spin (axis-angle quaternion, SetOrientation), gravity and the force into the momentum (damped by +164), the center of mass moved by the velocity; nothing when fixed. |
| `sub_820B7670` | `RigidBody::Reset` | Overridden | memset 528; mass 1.0, gravity (0, -9.8, 0), no caps (FLT_MAX), no damping, inertia 0.4, the identity quaternion (`0x82628100`), at the origin at rest; +12 and +516 = 0. |
| `sub_820B7838` | `CollisionObject::ResetTransform` | Overridden | +288 (moved) = 1; the shape record placed twice by the body's matrix (CollisionShapePlace). |
| `sub_820B78A0` | `CollisionObject::Init` | Overridden | r4 the body, r5 the shape, r6 the groups, r7 memory for the copies: the shape record set up (CollisionShapeSetUp), +248 to +260 = -1, pushes, contacts, flags 0, size (1, 1, 1) (w kept), torque scale 1.0. |
| `sub_820B7A00` | `CollisionObject::Translate` | Overridden | r4 an offset: the body's center of mass, the shape's current copy (CollisionShapeTranslate) and the pass's push-out (+304) moved; +284 = 0. |
| `sub_820B7AF0` | `CollisionObject::AddContact` | Overridden | A contact from the world's pool put first on +240; returns it or 0. |
| `sub_820B7C90` | `CollisionObject::AccumulateForce` | Overridden | r4 a point, r5 a force: +176 += (point - center) x force, +160 per axis the force's when larger in magnitude, +284 = 0, +192 += 1. |
| `sub_820B7D68` | `CollisionRecords::Merge` | Overridden | r3 out, r4 the summary, r5 the hits, r6 the count: hits copied, those with the same key merged (points, normals averaged; pushes as direction x depth summed, averaged, back to a direction and depth), the rest moved up; the summary the average of the surface hits (or the only hit). Returns the count. |
| `sub_820B8060` | `CollisionObject::Respond` | Overridden | r4 hits, r5 count, r6 &flag (the first query): merged into the world's +68; pushed out by the summary when +260 takes the surface; each merged hit of a surface +256 takes answered (ContactImpulse with the bounce from C, the rolling push from D x 0.85^speed, the friction from A plus the shape's +28, or the shape's alone, B its share), applied at once, a contact added; the first query skipped for a spinning car square on the ground. |
| `sub_820B83E0` | `CollisionObject::Collide` | Overridden | The two queries (`[0x826B2A58]` walls, `[0x826B2A5C]` ground) on the world's +64 hits; each query's hits to Respond (first 1, then 0). |
| `sub_820B8480` | `CollisionWorld::Reset` | Overridden | +56 = 0, +60 = 32, +20 = 0, every object on the free list, +28, +40, +52 = 0; ResetSurfaces. |
| `sub_820B8550` | `CollisionWorld::Destroy` | Overridden | The objects through the first one's vtable slot 0 (r4 3) or their block freed, the pairs and contacts freed, the world freed, `[0x826B2A68]` = 0. |
| `sub_820B8648` | `CollisionWorld::SolvePairs` | Overridden | f1 the step: the clock `[0x826B2A60]` moved (back by 3600 past it, with the pairs' times), `[0x826B2A64]` the step; up to two passes: each pair due or moved re-timed (CollisionPairNextCheckTime) and, within the step, solved (Solve's adapter, `sub_820BBC78`); on a hit both collided with the track and put back; after a pass with hits each object's push-out x its size moves its body. |
| `sub_820B8888` | `CollisionWorld::CollideAll` | Overridden | Collide for each active object whose +272 is 0. |
| `sub_820B8920` | `CollisionWorld::RemovePair` | Overridden | r3 an index: unlinked, the last pair moved into its slot, +40 -= 1. |
| `sub_820B8990` | `CollisionWorld::RemovePairsByGroups` | Overridden | r3 an object, r4 groups: its pairs with objects of the groups removed, unless the other way still collides (A's +244 against B's +248 or the reverse). |
| `sub_820B8A40` | `CollisionWorld::RemovePairsOf` | Overridden | Every pair with the object removed (the moved pair tested again). |
| `sub_820B8AB8` | `CollisionWorld::HasPair` | Overridden | 1 when a pair holds both objects (either order). |
| `sub_820B8BC0` | `CollisionWorld::Create` | Overridden | r3 objects, r4 pairs, r5 contacts: the world (72 bytes) into `[0x826B2A68]`, its 320-byte objects (new[] with a count, each constructed, all free), pairs, 2 x 32 query hits and contacts (their w's 0.0), step 1/30, ResetSurfaces, the default queries and callback. With a buffer (r6, never in play) the original runs. |
| `sub_820B8FA0` | `CollisionObject::DeletingDestructor` | Overridden | Vtable slot 0: r4 bit 1 an array (count at -16, destroyed from the last), bit 0 freed too. Returns the block. |
| `sub_820B9028` | `CollisionWorld::SetQueryCapacity` | Overridden | r3 n: the old hits freed, 2n new (or the world's buffer), their w's 0.0; +68 the second half. |
| `sub_820B9158` | `CollisionWorld::Update` | Overridden | f1 the step (0.0 when the cars don't collide): each active object placed by its body unless +284, contacts cleared; SolvePairs when the step isn't 0.0; CollideAll; each object with contacts and pushes: the largest push as a force, the torque / pushes x +224, ApplyImpulses(1.0); then pushes cleared, +288 = 0. |
| `sub_820B92D8` | `CollisionWorld::RemoveObject` | Overridden | To the free list, +28 -= 1, its pairs removed. |
| `sub_820B9340` | `CollisionWorld::AddPairs` | Overridden | r4 groups: a pair (+28 0.0, linked) with each other active object of the groups, unless they share a nonzero owner (+268) or are paired already. |
| `sub_820B9400` | `CollisionWorld::AddObject` | Overridden | r3 a body, r4 a shape, r5 groups: the first free object made active, Init (memory the world's +0), AddPairs with its +248. Returns it. With no free object (never in play) the original runs. |
| `sub_820BBA88` | `CollisionWorld::UnlinkPair` | Overridden | The pair out of A's and B's lists (the heads +264 moved on). |
| `sub_820BBB78` | `CollisionWorld::MovePair` | Overridden | r4 the new slot: the heads and neighbors repointed, the 32 bytes copied (memcpy, `sub_8258CB90`). |
| `sub_820BBEB0` | `CollisionWorld::LinkPair` | Overridden | r4 A, r5 B: +28 0.0, links 0, appended to A's and B's lists. |
| `sub_820FF3A0` | `CollisionWorld::Setup` | Overridden | Create(50, 1,000, 100); the track's queries (`0x820FF300`, `0x820FED20`) and callback (`0x820FEC00`); 32 hits a query; the surfaces: C 0.0, D 0.0/1.0/1.0, A 0.0/0.5/0.25, B 0.0 (for 0x02000000, 0x01000000, 0x04000000). |
| `sub_820AFAC0` | `Vehicle::SuspensionTorques` | Overridden | For each wheel on the ground the tire's long impulse (+284) lifts the body: the rear by the car data's +1824 (impulse below 0) or +1828, the front by -(ground forward · wheel forward) × car data +1820; into the wheel's force accumulator along the ground's up and its suspension force (+8), and `RigidBody::AddForceAt` (`sub_820B6878`) at the contact (+160) with (0, force, 0) less its part along the ground normal. |
| `sub_820AFC18` | `Vehicle::WheelLoads` | Overridden | Each wheel's load +280: its suspension force (+8) when on the ground (+17) and not below 0, else 0.0; all 0.0 with no wheel down (+348). |
| `sub_820AFC90` | `Vehicle::TurnWheels` | Overridden | Each wheel's rotation angle +28 on by -(spin × dt), the turn slowed past ±0.52 (0.52 - d × 0.032 / d × -0.032 - 0.52), wrapped by whole turns (`fctiwz` of angle / 2π) into -π to π. |
| `sub_820AFFB0` | `Vehicle::EngineTorque` | Overridden | f1 the normalized rpm: 0.0 at 1.0 or more; else at least idle (car data +1628), the 32-point curve at +1292 lerped at rpm × 32 - 1 (point 32 is +1420), × turbo factor +2956 × peak torque +1424. The curve's index wraps below its first point as the original's does. |
| `sub_820B0080` | `Vehicle::SuspensionSpring` | Overridden | r4 the wheel, f1 the change of travel, r6 the mount's speed: the wheel's spring and damper over +2368 substeps (axle data +96 mass, +100 inverse, +108 spring, +112/+116 damping, +120 travel limit, stiffer ×20 past 0.8 of it; the anti-roll +132 from the partner's travel), the travel into +0; returns the change of speed × -1/dt × mass. A wheel dropping away faster than the spring reaches returns -static load (+128). |
| `sub_820B0550` | `SteerRecord::Fill` | Overridden | r3 the record (vehicle +2984), r7 the front axle's car data, f1 a load, f2 its scale, f3 the tires' grip factor: the self-aligning numbers (+8 load, +12 × 1.05, +20 stiffness × the load bent past +28 by 0.2, +16 × f3, the ratios over 3× the loads, +32). |
| `sub_820B0600` | `Vehicle::AntiLock` | Overridden | Each wheel's brake +200 = the pedal +292; with ABS (+2386), 10 km/h or more and the pedal down, a wheel on the ground with long slip below 0 whose slip (`sqrtf`) passes 1 - its axle's threshold gets 0.0 and +204 counts up. |
| `sub_820B0720` | `Vehicle::BrakeTorques` | Overridden | Each wheel's +212, +216, +300 cleared; with brake or handbrake: the torque = brake × efficiency (+2432) × the car data's front (+264) or rear (+268) brake × the axle's static load, the rear plus the handbrake's (+272 × rear load × +296), its footbrake share into +216 (1.0 at the front). |
| `sub_820B07F0` | `Vehicle::AccumulateTireForces` | Overridden | Each wheel's impulses +284, +288 += substep/step × its long (+308) and side (+304) forces; its accumulator += (forward × long + side axis × side) × substep/step. |
| `sub_820B08B0` | `Tire::MagicFormula` | Overridden | r4 the coefficients (B, C, D, E), f1 x: D sin(C atan((E/B) atan(Bx) + (1 - E)x) B)), the C runtime's `atan` and `sin` (recompiled) rounded to float. |
| `sub_820B1EB0` | `Vehicle::UpdateTireGrip` | Overridden | Each wheel on the ground: SurfaceValue12, the load's share of the axle data's +140 × +144 (× 0.2, clamped ±0.2) through MagicFormula (`0x825F0CD4`), × grip factor +148 × (1 - |(+88 + camber) × 2/π|) × the surface; ≥ 0, × the axle's grip → +236; the force limit +316 = +140 × +144 × +2408 × grip. Off the ground both 0.0. |
| `sub_820B1FF8` | `Vehicle::UpdateTorqueSplit` | Overridden | The axles' torque shares +1988, +2116 from the car data's +180; four-wheel drive's mode 3 by the axles' loads (front's at least +180, at most 0.5), modes 4-5 in a forward gear by the rear's load share (at most 0.5). Mode 2 runs the original: its callee `sub_820B0228` reads f10 as its caller left it. |
| `sub_820B21D0` | `Vehicle::UpdateEngineTorque` | Overridden | Throttle +284 (+288 in reverse), cut by the rev limiter (+2244 timer, 0.05 s at the limit +1284, byte +2248) and by an upshift with the clutch out (+2264 not 1, no handbrake, +2256 below the gear); +2516 the throttle used; EngineTorque × +1552 × +2412 × throttle, nitrous (+2424, +2416, +2420) above idle × 1.2, × the oil factor +2428, less engine braking; into +2240 and +2236 (× -1 in reverse with the clutch in). |
| `sub_820B23A0` | `Vehicle::UpdateTurbo` | Overridden | The boost +2944 toward its target (gain +1616 × rpm (× rpm above 1.0) × throttle; 0.6 with none) by 0.1, held below the cap (1.0 in neutral and reverse) by 0.4; with a turbo (+1604): the blow-off valve (+1605) lets it off on a lift near the top (byte +2960), else the wastegate (+2952, +2948); the torque factor +2956 = 1 - (max - boost) / (max - 0.6) × +1612, at most 1.0. |
| `sub_820B25E0` | `Vehicle::RollingResistance` | Overridden | With a wheel down, each wheel on the ground's spin moves toward 0 by substep / (axle inertia × 0.5) × |radius × load × 0.015|, not past it. |
| `sub_820B28E0` | `Vehicle::UpdateAero` | Overridden | Drag from the ground-frame speed (+384 forward, +392 side): car data +1800/+1804 × v² × +1808 × +2404 × 0.6, against the motion, into the body's forces +2608; moving forward the downforce (-ground up × v² × 0.5 × +1812 front, +1816 rear) into the wheels' accumulators; the engine's shake: +2340 += rpm × 5, at 1.0 a push (× -12 or × 5 by the count +2344 mod 4) into the front wheels, the count on. |
| `sub_820B2EA8` | `Vehicle::UpdateFreeAxle` | Overridden | r4 the axle's first wheel: an undriven axle's wheels' spin changes by -(long force × radius) / (inertia × 0.5) × substep, then the brakes stop it (to 0 at most); +252 the spin's momentum; a braking wheel's brake force +212 from the change. |
| `sub_820B2FC8` | `Vehicle::AxleReactionTorque` | Overridden | r4 the axle's first wheel: each wheel's +352 = (-sign(spin) × |brake torque| - long force) × radius; returns their sum in f1. |
| `sub_820B3068` | `Vehicle::UpdateDrivenAxle` | Overridden | r4 the axle's first wheel, f1 the drive: the limited-slip differential (lock = |half inertia × drive| × +260/+264 (throttle or not) + +268; locked when the wheels' torques differ by less: axle +116 set), braked wheels held when they'd stop or reverse (their torque to the other, two passes), the spins, brake forces +212 and the axle's mean spin +2192. Near no drive braked wheels stop and +2192 decays × 0.25. |
| `sub_820B3460` | `Vehicle::UpdateBrakeHeat` | Overridden | Each braking wheel's heat +220 += spin × front radius × brake force × dt × `[0x825F0CAC]` (kept from the last braking wheel), cooled toward 20.0 by speed² × `[0x826B2A54]` + `[0x825F0CB0]`, clamped to [20, +164]; the fade +3232 grows while a brake heats faster than it cools past +168, wears off by dt × 0.5, clamped [0, 100]; +3236 its copy. |
| `sub_820B3620` | `Vehicle::UpdateBackfire` | Overridden | With +2512: the charge +2500 builds on throttle (+2516 > 0.8) above half the limit in a forward gear (+2524 × dt / gear × 1/3, × max boost with a turbo), drains by dt, clamped to dt × +2524 × 4 + 5; charged, a lift (> 0.2), a shift (+2281 with +2256) or the latch +3240 above 0.7 of the limit fires: +2504 set, +2508 the strength, the charge spent. |
| `sub_820B3860` | `Vehicle::UpdateTireWear` | Overridden | In a wear mode (+2496), each wheel below 1.0 wears by load × slip speed × 1e-5 × +2436 × dt × the axle data's +180 × SurfaceValue16 × 0.1 (≤ 0.05, × 0.3125 mode 2, × 0.15625 mode 1); every wheel +292 += their mean (≤ 1.0); mode 0 zeroes them. Each axle's grip +96 = the axle data's +188/+192 blended by +2628, × 1.25 with +2383 and the brake above 1, × (1 - +184 × mean wear⁴) unless +2625. |
| `sub_820B3BA8` | `Vehicle::SetSteering` | Overridden | f1 the input: byte +276 set, +280 = f1 clamped to [-1, 1]; +3104 = sin(max angle × steer) / sin(max angle) × min(|wheel 1 spin| × 0.1 + |wheel 0 spin|, 1) + the front side forces' mean / the front axle data's +144. |
| `sub_820B3D30` | `SteerRecord::Curve` | Overridden | r3 the record, f1 the slip angle (negated beyond ±π/2): x = |tan| / load × half peak (3.0 past 3× the ratio), the cubic x/6 - x²/6 + x³/18 - x⁴/162 (as the game's constants), signed as the tangent. The C runtime's `tan` stays recompiled. |
| `sub_820B3E18` | `Vehicle::UpdateTireForces` | Overridden | The axles' inertia +1996, +2124 (wheel inertia + share × (1 - clutch) × +2320 × 0.5 for the driven); per wheel the rolling speed (spin × radius) against the body's velocity at it (`RigidBody::PointVelocity`) along and across, the slip speed +356, the slips +268, +264 (over the faster, ≥ 0.0006/substep, clamped), the slip angle +260 (`atan2`), the forces from MagicFormula (`0x825F0CB4`, `0x825F0CC4`) kept within a circle, × the limit, less SurfaceValue20's drag × speed² → +308 (and +332), +304. |
| `sub_820B4610` | `Vehicle::UpdateDrivetrain` | Overridden | +2200 = +2196; the clutch² and the ratio (negated in reverse); AxleReactionTorque / UpdateFreeAxle by the drive type +2376; the engine (inertia +1548 + +1560, torque +2240) and the driven axle(s) solved over the substep, UpdateDrivenAxle given each axle's drive; the engine's speed +2212, momentum +2208, rpm +2228 (idle to the limit), +2220, and the tachometer +2224 ((+2220 × 4 + +2224) × the double 0.2). |
| `sub_820B5420` | `Vehicle::UpdateWheelSuspension` | Overridden | r4 the wheel: byte +16 cleared; the mount's velocity (`RigidBody::PointVelocity`) along the ground matrix's up, SuspensionSpring with -ground distance; +4 = -its speed; the force = static load + its result, 0.0 and off the ground at the droop limit (axle data +124) or when it pulls; else on the ground and +348 up. |
| `sub_820B5E70` | `Vehicle::SteerTowards` | Overridden | f1 the target (forced to -1/1 by bytes r4/r5), f2 the step, f3 the speed's sensitivity: rates from the car data's +316/+320, slower with speed (+328); SteerRecord::Fill with the front mean load, +3104 = SteerRecord::Curve of the front mean side slip; +280 moves toward the target by at most the rate (the return rate when +304 - +92 has the move's sign), clamped to [-1, 1]. Returns the curve in f1. |
| `sub_820B61C0` | `Vehicle::UpdateSuspension` | Overridden | +348 = 0; the wheels' order by load (+2176, a bubble sort; a NaN doesn't move), each travel into +12; UpdateWheelSuspension in that order; each wheel's force along the ground's up into its accumulator. |
| `sub_820B62C8` | `Vehicle::ShiftGears` | Overridden | `Vehicle::UpdateGearbox` (`sub_820B4B88`, recompiled) with r4 = 0 (by itself) for one gear or an automatic (+2249), else 1; +2348 = -1.0 in reverse, else 1.0. Leaves r3 the vehicle (the recompiled caller reads it). |
| `sub_820B0DD0` | `Vehicle::Reset` | Overridden | r3 the vehicle's physics part: its state to defaults: the vectors zero (`Vec4::Copy` from `0x82955D00`), the ground's up (0, 1, 0), the ground and body matrices the identity, no car data, no input, the wheels and axles cleared (`memset`), each wheel's camber rotation `Quaternion::FromAxisAngle`(axis `0x826281C0`, 1.0), the step 1/60 s at 60 a second with 10 substeps of 1/600, flags 2, every scale 1.0, the surfaces off, the turbo and downforce reset, +3248 and +3312 the identity (`memcpy` from its stack). From `Vehicle::Vehicle` (`car_physics.cpp`), SetUpPhysics, ResetPhysics. |
| `sub_820B12B0` | `Vehicle::SyncFromBody` | Overridden | r3 the vehicle's physics part: the body's matrix rows (w 0.0), speed, angular velocity and matrix (`RigidBody::Matrix`, `Speed`, `AngularVelocity`, `Matrix::CopyRows`); `sin` of +88 (dropped, as the game's); each wheel's position (its set-up point moved up by its travel) and mount point (without) through the body's matrix (`Matrix::TransformPoint`), its lateral offset from the set-up; +3312 = +3248 about the body's position (`Matrix::MultiplyTranslation`, `Multiply`), the body's word +12 its address; each axle's mounts' midpoint and track. Twice a physics step (`Vehicle::PhysicsStep`) and from the set-ups and `Vehicle::RefreshFromBody`. |
| `sub_820B4940` | `Vehicle::SetUpGearing` | Overridden | r3 the vehicle's physics part: the driven wheels' radius and inertia by the drive type (front; rear; or the rear's radius and the axles' mean inertia), +2328 the engine's inertia at the wheels, `Vehicle::SetGearValues`; the shift-up speeds: the top gear's 130 / radius, each other gear's the first wheel speed (130 / 36 steps) where the engine passes 0.95 of the rev limit or the next gear pulls harder (`Vehicle::EngineTorque` twice a step, x the per-gear table, x 0.9); +2300, the torque curve's peak's rpm (+2296) and +2292 (0.4 of the idle, with the game's 0.4 a bit under, plus 0.6 of the peak). From SetUpPhysics and ResetPhysics. |
| `sub_820B5508` | `Vehicle::SetUpPhysics` | Overridden | r3 the vehicle's physics part, r4 its car data, r5 automatic (to +2249), r6 its collision groups: `Vehicle::Reset`, the wheels cleared, each wheel's axle and car data axle, the mass with the wheels; a 528-byte rigid body (operator new, `RigidBody::RigidBody`) set up (Reset, SetMass, SetInertia, SetCenterOfMass, the speed cap at `0x82002954`, the spin cap 4.0, gravity (0, -9.8, 0)); a 496-byte collision box from the car data's corners (`BoxShape::BoxShape`) and its four values; the collision object (`CollisionWorld::AddObject`), its size (1, 0.25, 1), its +224 0.2, its groups (all removed, then the own and 0x07000000, 0x01000000 off); no input; the downforce and its shares (clamped to 0 to 1); `Vehicle::SetUpGearing`, `SyncFromBody`, `ProbeGround`; the drive type, the axles' torque and load splits and ABS thresholds; a one-gear car's gear values. From `sub_820C2F70`. |
| `sub_820B59A0` | `Vehicle::ResetPhysics` | Overridden | r3, r4 as SetUpPhysics', r5 the groups (automatic always 1): SetUpPhysics' steps with the body kept (only reset), the old collision object out of the world (`CollisionWorld::RemoveObject`) and the old box deleted (slot 0, r4 = 1) before the new ones; +352 and +384 zeroed. From `sub_820C31D0`. |
| `sub_820B0D58` | `Vehicle::DestroyPhysics` | Overridden | r3 the vehicle's physics part: the collision object out of the world (`CollisionWorld::RemoveObject`), the box deleted (slot 0, r4 = 1), the body's empty destructor (`sub_821611F0`) and operator delete; each pointer 0. From `vehicle.cpp` (`DestroyDynamics`). |
| `sub_820AED80` | `CarData::FillAxle` | Native | r3 a car data, r4 a tire's +8 to +36 and +44 to +76 (+40 not used), r5 front: the axle's two slip curves (2 / b x a, a / b squared), the tire's values, the wheel's radius, its inverse, the tire's width, the wheel's mass and inertia (mass x radius squared). |
| `sub_820AEF00` | `CarData::ConvertUnits` | Native | r3 a car data: the ramp rates and two more to their inverses, the steering rates to 1 / (rate x 0.75 / 6), degrees to radians (the steering, each axle's camber and two angles), the lift numbers x 0.00058, the idle and rev limit over the maximum rpm (the rev limit clamped to 0 to 1, a NaN kept), the engine's inertia (torque x `[0x825F0CA4]`, writable, x the curve's sum). |
| `sub_820AF0A8` | `CarData::Derive` | Native | r3 a car data: a radius of 0.0 made 0.3; each axle's contact point (its mount lowered by the radius and the camber's lean, `cos`, `sin`); the four wheels' set-ups (the right ones as the axle, the left mirrored in z; the offset from the front's radius for every wheel, as the game has it; the camber's sin, cos and rotation, `Quaternion::FromAxisAngle`); the wheels' center (the vector library); the mass with the wheels, the inertia (x 0.8), the axles' distances (0.0 made 0.01), the brakes' strengths, each axle's weight share and load; the roll axis (`sqrtf`, the vector library); the effective masses at the axles (a 528-byte rigid body on its stack: RigidBody's set-ups and `EffectiveMassAt` four times, the rear mount at the front's height); the suspensions (springs x 9800, dampers x `sqrtf`(4 k m), the preload clamped, a NaN kept); +152; the aero (factor or 1 x the areas); the shift rates. |
| `sub_820C03E8` | `CarData::ApplySettings` | Native | r3 a car data, r4 the car, r5 its spec's block 2: the settings screen's signed offsets (car +72 to +94): the rear wing (with one), the toes (`asin`) and cambers, the springs and anti-roll bars (at least 0), the dampers (`pow`(2^0.2, offset), at most 1), the ride heights (the spec's steps x 0.0002, the game's a bit over) and the center by their mean, the brakes, ABS, the torque split (four-wheel drive with it on), the gears and final drive, the differential (with one: the locking table 1, 1, 1.5, 2 x 294). |
| `sub_820AFD78` | `Vehicle::Unflip` | Overridden | A slow car (+48 below 2.0) whose up (+16) is far from the ground's (its dot with +96 below -0.8) is put back on its wheels: the ground under the body's center (`CollisionWorld::Callback`), a matrix with the ground's normal as its up, its forward the normal crossed with +2528 and normalized, its first row the forward crossed with itself and normalized (the game's: a zero row), its quaternion (`Quaternion::FromMatrix`); the body's center of mass back to the car data's +96 (`RigidBody::SetCenterOfMass`), the center lowered by the ground's distance (`sub_820B7050`), the orientation set (`sub_820B7088`), +3128 = 0. `game/vehicle_step.cpp` (`--native_car_physics`). |
| `sub_820B0C50` | `Matrix::MultiplyTranslation` | Overridden | r3 out, r4 a matrix, r5 a vector: out = r4 × the translation by (x, y, z) (an identity with the vector's x, y, z and 1.0 as its fourth row, in its 192-byte frame at +112), through `Matrix::Multiply` (`sub_8209BE70`). Leaves flush to zero on. 14 callers (the car's draw matrix, the minimap, the scenery). `game/vehicle_step.cpp` (`--native_car_physics`). |
| `sub_820B17A0` | `Vehicle::UpdateSteering` | Overridden | The steering's limits: the car data's +324, narrowed with the speed when byte +276 is 1 (+328 / (+328 + speed past 1.3)); widened toward a counter-steer from the body's spin about its up and the slip term +92 (the factors at `0x825F0CE8`, `0x825F0CEC`, writable), at most 80 degrees; the angle +304 = the input +280 times the limit on its side (+316 or +320); the front wheels' angles +308 (left) and +312 (right), the outer one from the wheelbase (+4) and track (+8) through `tan` and `atan`; +328 the last angle, +324 eased toward the angle within the limit, +3112 = the forward speed (+384) / the wheelbase × the angle. `game/vehicle_step.cpp` (`--native_car_physics`). |
| `sub_820B19F8` | `Vehicle::UpdateWheelAxes` | Overridden | Each wheel's toe +36 (its lean, `atan2` of its travel +0 against its offset +24, its side impulse +288 and the car's toe +212 of the axle), its forward +144 and side +128 axes (the ground's turned by the toe and the front wheels' angles +308/+312, `SinCos`), the rear axle's axes the ground's; then each wheel's velocity at its contact point +336 (`RigidBody::PointVelocity`), its speeds along +320 (the last at +324) and across +328, its camber +32 and rotation +48 (`Quaternion::FromAxisAngle` about `0x826281C0`). `game/vehicle_step.cpp` (`--native_car_physics`). |
| `sub_820B26A0` | `Vehicle::UpdateAtRest` | Overridden | The at-rest byte +2928: 1 when +2384 is set; else, with a collision object, slow (+48 below 1.0) with no throttle, from the first contact with the track or a wall (groups 0x03000000) weaker than 70.0, by which side of the body's center (along the ground's up) it is; 0 otherwise; also 1 stopped (below 0.08) with no throttle or in neutral and a wheel down. At rest: neutral (+2256 the gear before), the wheels' spin, momentum and forces cleared, the body's velocity but its y, its angular momentum and its spin zeroed (`sub_820B70D8`, `sub_820B67D8`, `RigidBody::SetAngularVelocity`). `game/vehicle_step.cpp` (`--native_car_physics`). |
| `sub_820B2B58` | `Vehicle::ApplyForces` | Overridden | +2440 = speed²; the center of mass moved to the car data's +112 when no wheel is down (+3128 set), back to +96 when one is; each wheel's force +2544 + 16i on the body at its contact point (`RigidBody::AddForceAt`) and summed in the ground frame into +368 (`Matrix::InverseRotate`); a car tipped past its limits (0.9 down, 0.99 in the air, then 0.95 once tipped, +3241) has its spin set toward the ground's up, or stopped; +80, +84 from +2972, +2976 and the ground-frame sums; +2464 the body's force, the step's body force +2608 added (a car at rest has its horizontal force cancelled), +2480 its torque; `RigidBody::Integrate` over +2352; the body's flags +516 bit 0 accelerating, bit 1 a wheel down. Two dot products whose results are unused are kept. `game/vehicle_step.cpp` (`--native_car_physics`). |
| `sub_820B42B8` | `Vehicle::ProbeGround` | Overridden | For each wheel the ground under its position (`CollisionWorld::Callback` with its track position +20, kept for the next call): +96 the distance (the normal's y × the depth, plus `Vehicle::SurfaceValue`), +112 the normal, +176 the surface, +160 the contact point under the mount; the axles' contact midpoints; the ground frame (+96 the mean normal, +112 and +128 from the body's +32, each normalized; the matrix +144); the slip term +92 (side over forward speed, or `atan2` past 0.3 of it, × the speed² up to 10.0 × -0.1); +3108 the yaw rate; the axles' velocities +1968, +2096; +384 the velocity in the ground frame; +88 the roll. `game/vehicle_step.cpp` (`--native_car_physics`). |
| `sub_820B4B88` | `Vehicle::UpdateGearbox` | Overridden | r4 set for a manual gearbox. +2281, +2282 cleared; with one gear (a CVT) +2288 eased toward the throttle's ratio within the car data's +1568 to +1596 and below the rev limit's (a small step a call), and the gear values. +2384 set: clutch 0, neutral. Otherwise the shift timer +2268 runs down (the clutch coming in, a launch from neutral by the car data's rate +1668, a downshift ending once the engine has spun up, an upshift once it's down to the new gear's speed); automatic shifts up past +2632 + 4 × gear with the clutch in and the driven wheels gripping (mean slip below 0.1), down below the last gear's × 0.8; the requests +2284/+2285 (blocked by +2286), reverse, neutral near a stall, pulling away (+2276 gentle, +2277 a launch past half the limit); a shift sets the timer (and the car data's rate for it: 1 / time) and the gear values (`sub_820B3B28`). The clutch +2264 ramps up by 0.05 a call. The requests and +2286 cleared. Leaves r3 the vehicle. `game/vehicle_step.cpp` (`--native_car_physics`). |

### `native_vehicle`

The vehicles' construction, refresh, removal and route positions.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820BFF50` | `Vehicle::Refresh` | Overridden | Vehicle::RefreshFromBody on its physics part. |
| `sub_820C2000` | `Vehicles::DestroyAll` | Overridden | The 7 vehicles from the last back: each one's wheel route positions destroyed, then its physics part. |
| `sub_820C2EF8` | `Vehicle::Construct` | Overridden | Vehicle::Vehicle on its physics part, CarData::CarData, and the five route positions' vectors given w = 1 (`game/vehicle.h`, `Vehicle`). |
| `sub_820C1F70` | `RoutePosition::Copy` | Overridden | r4 into r3 (`game/vehicle.h`, `RoutePosition`). |
| `sub_820C1B98` | `Vehicle::UpdateTrackPositions` | Overridden | Every tick: the body's and the wheels' points into their route positions, each updated. |
| `sub_820C1F00` | `Vehicle::RemoveFromWorld` | Overridden | The collision object taken out of the world, the other object deleted. |
| `sub_820BF9F0` | `Matrix::FromRows` | Overridden | A 4x4 matrix from four 16-byte rows, copied word by word (r3 out, r4 to r7 the rows). |
| `sub_820BFB20` | `CameraCurve::Load` | Overridden | r3 a camera's curve, r4 which, r5 a word: its 90 values from the table at `0x825F0E98` + 360 x r4 (read from guest memory), the 90 it keeps zeroed, +720 = r5. |
| `sub_8216EE38` | `RoutePosition::Step` | Overridden | r3 a place (section, slice), r4 slices, r5 a branch kind: the slice moved by r4, then TrackRoute::Normalize with AiPath::BranchMasksFor's masks for the kind (the kind on its frame's +80 as the original). |
| `sub_820BFA80` | `VehicleStatus::Reset` | Overridden | r3 the status, r4 the vehicle: the status cleared (the temperatures 80.0, the power 1.0, the place -1), the engine's power curve built on its frame (PowerCurve::FromEngine, ShiftPeak) for its peak torque (+104). |
| `sub_820CE598` | `PowerCurve::FromEngine` | Overridden | r3 a power curve, r4 an engine's numbers (the car data's +1268 on): +1044 = the rev limit (r4 +12), then PowerCurve::Build with r4 + 24. |
| `sub_820C1B28` | `Vehicle::LinkTrackPositions` | Overridden | r3 a vehicle: its +2980 = its route position; each wheel's (+436 + 368 i) = its route position, also given to the collision box's placed copy (slot 20). |
| `sub_820C39E0` | `Vehicles::Create` | Overridden | The 7 vehicles' block (43,904 bytes): made, each constructed, stored at `0x826B2B14`, then cleared (memset), as the game does. |
| `sub_820C3988` | `Vehicles::Destroy` | Overridden | The block at `0x826B2B14` destroyed (Vehicles::DestroyAll) and freed; the pointer cleared. |
| `sub_820C3418` | `Vehicle::PlaceOnRoute` | Overridden | r3 a vehicle, r4 a place, f1 the speed (km/h), f2 an offset across, r6 a lane, r7 0 to face back: the route positions set, the body turned along the road (forward between the slices back and on, across the slice's edges, made orthonormal on the vector unit), its velocity, its position (the lane's point or the slice's center, 0.3 up), the wheels' route positions, no spin. With f2 not 0.0 (never in play) the original runs. |
| `sub_820C2068` | `Racers::NearestHumanVehicle` | Overridden | r3 a point, r4 n: the nth nearest human car (in-world flags 0x1 or 0x80) by squared distance, the game's selection sort over the racers' count kept. More than 7 racers or n past the table run the original. |
| `sub_820C2F70` | `Vehicle::SetUp` | Overridden | r3 a vehicle, r4 its car: SetupFromCar, the status reset, SetUpPhysics (1, 7), the route positions linked, value 2388 from the car's byte +76, ABS, the gearbox's kind (+2512, +2524), a turbo's blow-off (stage 8 and up), automatic, the surface grip, the nitrous by level (0 to 6; past it the original runs), the box's groups. |
| `sub_820C31D0` | `Vehicle::ResetForCar` | Overridden | As Vehicle::SetUp with ResetPhysics (7), and a turbo's stage only setting the blow-off byte. |
| `sub_820A88B0` | `CollisionObject::SetFloat224` | Overridden | r3 a collision object, f1: +224 = f1. |
| `sub_820B67F0` | `RigidBody::SetFloat112` | Overridden | r3 a body, f1: +112 = f1. |
| `sub_820B7BB8` | `CollisionObject::ClearBits252` | Overridden | r3 an object, r4 bits: cleared in +252. |
| `sub_820B7BC8` | `CollisionObject::AddResponseGroups` | Overridden | r3 an object, r4 bits: set in +256. |
| `sub_820B7BD8` | `CollisionObject::RemoveResponseGroups` | Overridden | r3 an object, r4 bits: cleared in +256. |
| `sub_820B7BE8` | `CollisionObject::AddPushOutGroups` | Overridden | r3 an object, r4 bits: set in +260. |
| `sub_820B7BF8` | `CollisionObject::RemovePushOutGroups` | Overridden | r3 an object, r4 bits: cleared in +260. |
| `sub_820B94E8` | `BoxShape::SetFloat20` | Overridden | r3 the vehicle's box (+344), f1: +20 = f1. |
| `sub_820B94F8` | `BoxShape::SetFloat28` | Overridden | r3 the box, f1: +28 = f1. |
| `sub_820B9500` | `BoxShape::SetFloat24` | Overridden | r3 the box, f1: +24 = f1. |
| `sub_820CC210` | `BoxShape::SetFloat16` | Overridden | r3 the box, f1: +16 = f1. |
| `sub_820C0148` | `Vehicle::SlipWheelValue` | Overridden | f1 a speed (km/h), kept as the threshold (/ 3.6, `0x826B2B18`) on the first call (bit 0 of `0x826B2B1C`): of the wheels on the ground slipping past it (as `Vehicle::WheelSlip` measures), the long slip +268 of the one slipping most; 0.0 when none. `game/vehicle.cpp` (`--native_vehicle`). |
| `sub_820C1C20` | `Vehicle::SetUpSurfaceGrip` | Overridden | r4 the car: tire wear off (+2496 = 0) when the car's +3888 has 0x2 or 0x4, else 1; for the front and rear the tire's type and grade (the car's +1708/+1712, +1716/+1720; grade 0 for type 0) give two factors (the type's pairs at `0x825F1450`, `0x825F1510` lerped by grade / 4, × 0.04 + 0.8); nine 24-byte records, one a surface, each the type's grip at `0x825F1530` (× the second factor for surfaces 1 and 8, the first for the others, × `0x825F1438`) with four fixed numbers and grip² / (grade / 4 + 1) / 4, copied (`memcpy`) to +5716 + 24 s (front) or +5932 + 24 s and pointed to from +2668 + 4 s, +2796 + 4 s. `game/vehicle.cpp` (`--native_vehicle`). |
| `sub_820CDF98` | `PowerCurve::ShiftPeak` | Overridden | r4 a shift in 100 rpm steps: the peak's rpm +1052 = (peak +1024 + 1) × 400 + shift × 100 within +1040 and +1044; the rpm axis remapped (the points before the peak end at it, those after stretch from it to the end); each of the +1028 points' torque looked up at its rpm on the remapped axis into the second table (+512 + 16 i: rpm, torque, power), the most power into +1056 and its rpm into +1060. A leaf that keeps its remapped axis below r1 (ours on the host). Past 32 points the original runs. Leaves r3 the curve (four callers return it). `game/vehicle.cpp` (`--native_vehicle`). |
| `sub_820CE1F0` | `PowerCurve::Build` | Overridden | r4 33 floats (a torque curve and its scale): both tables cleared; +1048 the scale, +1040 = 800.0, +1028 the points of 0.01 or more; every 400 rpm a point's torque (× the scale) and power (× `0x82003360`), a point below 0.01 carried on from the two before it (2 × the last less the one before, at least 0.0; the first two read the words before the curve), +1024 the peak torque's point; +1032, +1036 how far the peak may move down and up (in 100 rpm steps, at most 20 each way); then `PowerCurve::ShiftPeak` by 0. `game/vehicle.cpp` (`--native_vehicle`). |
| `sub_820CE3C0` | `PowerCurve::BuildFromStage` | Overridden | As PowerCurve::Build, the scale at the stage's +24 and the 32 points from +28. |
| `sub_820CE5B0` | `PowerCurve::FromEngineStage` | Overridden | r3 a curve, r4 an engine stage: its rev limit (+20) to +1044, then BuildFromStage. From kind 40 only. |

### `native_race_states`

The race states' simple handlers, the progress' reset and the route helpers, on `RaceStates` and `RaceProgress` (`game/race_states.h`). The race's ticks stay recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82161218` | `RaceStates::ClearStep` | Overridden | `step` cleared. |
| `sub_82161238` | `RaceStates::OnQuit` | Overridden | `phase` cleared. |
| `sub_82161248` | `RaceStates::FadeInFree` | Overridden | `ticks`, +9620 and `phase` cleared, then the fade in (`sub_8209D158`, screen 5). |
| `sub_82161278` | `RaceStates::FadeOut` | Overridden | The fade out (`sub_8209D1E8`, screen 15). |
| `sub_821617F0` | `RaceStates::Unload` | Overridden | The progress at [0x826C7D90] deleted. |
| `sub_82162280` | `RaceStates::OnStandingStart` | Overridden | The start's words and [0x826B65D0] cleared, then `sub_82139350`. |
| `sub_821627B0` | `RaceProgress::Reset` | Overridden | The race entry reset (`RaceEntry::Reset`), then the slots, the race's and the path's lists, the length, lap distances, checks, item and damage factors. |
| `sub_82162C90` | `RaceStates::Begin` | Overridden | The words cleared and the progress reset. |
| `sub_821600F8` | `Time::Sub` | Overridden | [r3] - [r4] in milliseconds, a time word again (Time::Pack `sub_82101850`). |
| `sub_82160170` | `RoutePosition::NotAfter` | Overridden | 1 when r3's place isn't past r4's along the route. |
| `sub_82160CB0` | `RaceProgress::CountTime` | Overridden | Racer r5's `time_count` up, its `time` from it (`RaceTime::FromTicks` `sub_821018B0`). |
| `sub_82160D18` | `RouteSections::Before` | Overridden | The section (r3 or one beside it) whose link ahead is r4, else -1. |
| `sub_82160E20` | `RouteSections::Beside` | Overridden | 1 when r3 is r4 or one of its links beside (6 to 9) is. |
| `sub_820FF5A8` | `Time::Add` | Overridden | [r3] + [r4] in milliseconds, a time word again (Time::Pack `sub_82101850`). |
| `sub_820FF8E0` | `Time::Clamp` | Overridden | r3 kept within the words at 0x820068BC (0) and 0x820068C0 (99:59.999). |
| `sub_82105D58` | `CourseEntry::Clear` | Overridden | A course entry's words cleared, its times the no-time word (0x820068BC). |
| `sub_82105DA8` | `CourseRecords::Save` | Overridden | A course stage's record (types 1, 3) copied (memcpy) to the save's records by the course and traffic setting. |
| `sub_82105EF0` | `CourseRecord::Link` | Overridden | The first free slot linked in at position r4, the count up. |
| `sub_82105F58` | `CourseRecord::Unlink` | Overridden | The slot at position r4 put back on the free list, the count down. |
| `sub_82105FC0` | `CourseRecord::Insert` | Overridden | A slot linked at position r5 and entry r4 copied into its entry (memcpy). |
| `sub_82106030` | `CourseRecord::Place` | Overridden | The position total time r4 takes in the record (the first longer entry's), the count when none. |
| `sub_821060E0` | `CourseRecord::Add` | Overridden | Entry r4 put in its place (the tenth dropped when full), the best's laps r5 kept when first; the place. |
| `sub_821601D8` | `RaceProgress::RouteDistance` | Overridden | The course route's path walked from its start to its finish by the route's kind (0-5 by three branches, 6-7 by a branch order, 8 a loop, 9-10 the start alone, 11 on its list of sections, a section beside standing in), then the race's length and each lap's along it (`TrackRoute::PathDistance`). |
| `sub_82160C28` | `RaceProgress::Rank` | Overridden | The racers sorted by distance along the route (`SortedList::Clear` and `Insert` on the stack), each given its place. |
| `sub_82160EA8` | `RouteSections::Join` | Overridden | Whether r3 reaches r4 through a link ahead and a link beside it; the two links to r5 and r6 (-1, -1 for none). |
| `sub_82160FE8` | `RaceProgress::TickFraction` | Overridden | Time r5 taken back by the part of the tick the car was past the line (its place along the slice against its distance per tick; the tick's length read at 0x82609304). |
| `sub_82161170` | `RaceStates::OnRollingStart` | Overridden | Faded out when the fade's alpha is 0; `phase` cleared. |
| `sub_821611D0` | `RaceStates::ShowLoading` | Overridden | `ticks` cleared, the loading screen shown (`sub_82245470`(0, 2, 669)). |
| `sub_821611F8` | `RaceStates::ShowLoadingFromStart` | Overridden | `phase` and `ticks` cleared, the loading screen shown. |
| `sub_82161228` | `RaceStates::OnQuit2` | Overridden | `step` = 1 (the quit's reason 1). |
| `sub_82161298` | `RaceStates::QuitFree` | Overridden | `phase` and `ticks` cleared, faded out. |
| `sub_821612C0` | `RaceStates::StartDemo` | Overridden | Faded in, `ticks` cleared. |
| `sub_82161310` | `RaceProgress::ReleaseRacers` | Overridden | The slots' racers let go after a stage (a held one restarts, the stage's flags cleared), then `RaceManager::Refresh`. |
| `sub_821613A8` | `RaceStates::NewStage` | Overridden | A battle stage for the player and a rival met in the free run, or the rival's item's event (`Race::SetUpRival`) or screen (`sub_82111650`, then 0). |
| `sub_821614A0` | `RaceProgress::StartRoute` | Overridden | The race's start: a battle's at the first human car, a course stage's at its route's first place with `RouteDistance` and the path up to the human car listed for every racer. |
| `sub_82161800` | `RoutePosition::MapToSection` | Overridden | Place r4 moved onto section r3 next to its own: the same slice for plain sections of one length or a shared link back (0 when past its end), else the slice as far from the end along the slices' centers. |
| `sub_821622B0` | `RaceStates::OnCountdown` | Overridden | Unless the input is replayed the cars put back (`sub_82104EB0`) and the HUD flag set; battles of types 2 and 3 start their route. |
| `sub_82162328` | `RaceStates::OnGo` | Overridden | The other stages start their route; every racer's route followed once. |
| `sub_821623A8` | `RaceStates::OnRaceEnd` | Overridden | Unless a replay: the results kept (`RaceEntries::Add`), by race mode the course record, the stats, the achievements or the winner's place; the recordings kept (`Replay::Keep`); the race's flags cleared. |
| `sub_821625D0` | `RaceStates::OnStageEnd` | Overridden | `phase` cleared, the stage-over flag set, faded out. |
| `sub_82162610` | `RaceStates::ClearRaceFlags` | Overridden | The race's flags 0x40, 0x20, 0x1000 and 0x2000 cleared. |
| `sub_82162680` | `RaceStates::OnReplay` | Overridden | Faded out, the words cleared, flag 0x2000 set. |
| `sub_821626F0` | `RaceStates::OnReplayStart` | Overridden | A battle stage (or a two-player race's stage not of type 1) marks flag 0x2000; the loading screen shown. |
| `sub_82162888` | `RaceProgress::SetChecks` | Overridden | The stage's type kept and its checks set: course stages (1, 3) time, laps, finish and ranking; battles (0, 2) SP, damage and hits (the item check for a career stage with its word +4). |
| `sub_82162960` | `RaceStates::RacersStill` | Overridden | The ticks in a row no racer touched anything (30 at most); 1 at 30. |
| `sub_82162A20` | `RaceStates::NextMessage` | Overridden | After a stage: the next stage (41), the end (48) or the free run (7); the racers released, the progress reset. |
| `sub_82162F70` | `RaceProgress::DrainSp` | Overridden | SP drained from a car behind a rival by the gap (50 to 200 m), faster by the racer's stage word; out at 0 SP; the race over when a human car or every rival is out. |
| `sub_821632B8` | `RaceProgress::CheckItem` | Overridden | A career battle's rival with an item of kind 1 uses it at half its SP: the progress lists its item and the stage ends (9, 4). |
| `sub_821633C8` | `RaceStates::SetUpStage` | Overridden | The stage's racers put in the progress (checks, route, slots, results, SP by record, the player's SP carried over, items listed); the original without a player's record. |
| `sub_82163958` | `RaceStates::RacersNear` | Overridden | 1 when every racer of the stage is on the player's car's section or one its links lead to. |
| `sub_82163B20` | `RaceStates::RacersClose` | Overridden | 1 when every racer of the stage is within 50 m of the player's car (the slices' centers); the original without a player's record. |
| `sub_82164498` | `RaceStates::AbortTick` | Overridden | Once the screen is black, 44 posted and the state 3. |
| `sub_82164500` | `RaceStates::LinkTick` | Overridden | The free run's tick: its ticks counted (and below 5 km/h); a special place starts its event (8); a rival ahead (on a linked section, within 15 m and 20 degrees) while the player flashes the lights at 45 to 95 km/h within 30 km/h of it starts a battle (`NewStage`, 17 or 19); else the race event's next stage (17). The original without the player's car. |
| `sub_821649E8` | `RaceStates::StageLoadTick` | Overridden | Once the cars are loaded: a career's rolling start (14), else the loading wait, faded in, the two players' cameras; then the standing start (27). |
| `sub_82164CE8` | `RaceStates::RollingStartTick` | Overridden | Once faded: started, the racers held and placed rolling (`RaceStart::PlaceRolling`), the load (15) posted. |
| `sub_82164E30` | `RaceStates::RollingLoadTick` | Overridden | The loading wait, the rolling start (10) and the AI's group; once settled and faded, the racers placed and 11, 16 posted. |
| `sub_82165188` | `RaceStates::StandingLoadTick` | Overridden | The loading wait, faded in and told it's loaded; once faded, the standing start (27). |
| `sub_82165338` | `RaceStates::CountdownTick` | Overridden | Called off (19) when a racer isn't near; else after 120 ticks the race goes (28), the AI drivers reset. |
| `sub_821654A8` | `RaceStates::RaceTick` | Overridden | The race's tick: each racer's route and checks (time, laps, hits, finish, damage), then SP, the item check and the ranking; an end posts the stage's end (24) or the race over (34). |
| `sub_82165808` | `RaceStates::AfterRaceTick` | Overridden | A replay plays again (42, play mode 5) or ends (36); a race goes to the menu (38). |
| `sub_821658D8` | `RaceStates::AfterReplayTick` | Overridden | Faded out, told it's loaded, then the replay's flags cleared and 37 posted. |
| `sub_82165A78` | `RaceStates::MenuLoadTick` | Overridden | The same for the menu (38). |
| `sub_82165C20` | `RaceStates::NextStageTick` | Overridden | State 13, once faded: the item's rivals joined to the stage behind the player's car (`RoutePosition::StepToMainRoad`), placed rolling, 22 posted; the original without a player's record. |
| `sub_82165EB0` | `RaceStates::RollingReloadTick` | Overridden | State 14: the loading wait with the cars loaded, then 10 and 23; once settled and faded, the racers placed and 25 posted. |
| `sub_82166240` | `RaceStates::StageReloadTick` | Overridden | State 15: the loading wait, then the stage's load (17). |
| `sub_82166398` | `RaceStates::QuitTick` | Overridden | The pause left (29); the end (48), the replay's end (36), or the race over with the player retired (34). |
| `sub_821664B8` | `RaceStates::CalledOffTick` | Overridden | A battle called off: after 30 ticks the end (48) or the free run (7) posted, the racers released and the progress reset. |
| `sub_821665A0` | `RaceStates::ReplaySetUpTick` | Overridden | Once faded: marked a replay, the race's end saved (`RaceReplay::SaveEnd`), the replay started (43). |
| `sub_821666F0` | `RaceStates::ReplayModeTick` | Overridden | Play mode 5's replay: marked, started (43). |
| `sub_821667A8` | `RaceStates::ReplayLoadTick` | Overridden | The loading wait, faded in, the stage set up again, the countdown (26) posted. |
| `sub_82166940` | `RaceStates::EndWhenFaded` | Overridden | Once the fades are done, 49 (leaving the race) posted. |
| `sub_821669A8` | `RaceStates::OnWorldLoaded` | Overridden | The loading screen shown; the demo (46), the replay (42), the free run (5) or a stage (17) posted by the play mode and the stage's type. |
| `sub_82166A80` | `RaceStates::FreeStartTick` | Overridden | After 90 ticks, while no human car is on a slice `TrackRoute::SliceTest` holds, the free run (7) posted once faded. |
| `sub_82166E50` | `RaceStates::OnContinue` | Overridden | `NextMessage`'s answer posted. |
| `sub_82166EC8` | `RaceStates::DemoTick` | Overridden | The demo ended by a player's buttons 152 or 159 (their action mappers' slot 10) or after 1,800 ticks: faded out, the end (48). |
| `sub_82167128` | `RaceStates::FreeRunTick` | Overridden | The link tick with race mode 2. |
| `sub_82167160` | `RaceStates::StandingStartTick` | Overridden | The standing start: called off when a racer isn't near; the racers settled (still, close, AI settled), then the countdown (26); from 900 ticks the racers put back in five steps. Two-player races run the original (their system link messages). |
| `sub_82167748` | `RaceProgress::Create` | Overridden | The 7,248-byte progress made (operator new) into [0x826C7D90], its results' running means cleared. |
| `sub_82161B20` | `RaceProgress::FollowRoute` | Overridden | Each racer's tick: the brakes, nitrous ticks, mean and top speed and kilometers counted; the sections it passed followed (the slot's and the race's lists), its distance along the route measured (`TrackRoute::PathDistance`); off the route (1, 3). |
| `sub_82161F60` | `RaceProgress::CheckLap` | Overridden | A lap recorded when the car is at or past the next lap's place on the course route (`CourseRoutes::Get`, memcpy) and has come that far: the race time less the earlier laps, by the tick's fraction. |
| `sub_821620F8` | `RaceProgress::Damage` | Overridden | The SP a battle's hit costs: a car's (above 3,000 SP) or the track's damage factor x 10 or x 40, made smaller by the contact's strength x 0.001, doubled, 500 at most. |
| `sub_82162CE8` | `RaceProgress::CheckFinish` | Overridden | The car past the stage's finish once it has come the route's length: its time by the tick's fraction, the race over (1, 1 for the player's car, else 1, 2). |
| `sub_82162DD8` | `RaceProgress::CountHits` | Overridden | Hits on the track and by cars: one at 230 (the vehicle's +6160) marks a hard hit; each holds 15 ticks, then the lap's count goes up (999 at most) and is copied to the results. |
| `sub_821610C0` | `RaceStates::CarsLoaded` | Overridden | Whether each racer in the current stage (Stages::HasRacer) has its race scene car's model made (scene + 32 + 4,288 x vehicle: the model, +4,272 its pool 7 slot, -1 none) and loaded (SceneModel::PollLoad). The race states' stage-load ticks call it directly. |
| `sub_821677B8` | `RaceStates::Init` | Overridden | r3 the race states: RaceProgress::Create, the progress (+9624) [0x826C7D90], RaceProgress::Reset, state 1, its 87 transitions from a table. |
| `sub_821115C0` | `Career::UpdateLocation` (probably) | Overridden | r3 the save: RaceEvent::UpdateLocation on the location of the save's +6108 (14 to 19: locations 4 to 9; else 4), by address. From RaceMode::ModeAfterRace only. |
| `sub_8214F490` | `RaceMode::ModeAfterRace` | Overridden | r3 the answer (r4 the mode, not read): the mode a race goes to. The title's race (flag 0x8000): [0x8262644C] = 1, the title (4); a session's (0x10000): sub_8228FAB0, mode 12; by the play mode: 0 a fade in, then as the title's; 2, 3, 4: 6, 7, 8; 5: 12 with race mode 7 and a session ([0x8280FE38]), else 10; 6: 12; else race modes 0 and 1 the garage (2), else by sub_821166F0's answer (the next event): 8, or 6 with the save's +117168 0, play the endings' movies through the boot mode (3; the boot movies set, a fade in, sub_82116418); else the save's +119900 set, and with +117168 set the race flags 0x8 (to 9) and 0x10 (Career::UpdateLocation, to 5) checked and cleared, else 9; with no event the flags decide (0x8: the garage on day 1 of the career, else 9). The answer's padding 0 (the original's are stack bytes). Returns r3. |

### `native_material_passes`

The part models' materials: counts, records, alpha setters, the paint table's lookups.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820D3218` | `TableVector` | Overridden | r3 = the paint table's vector (r4, r5). |
| `sub_820D3248` | `IsBlockSetA` | Overridden | 1 for 1, 26, 28, 33 and 36. |
| `sub_820D3280` | `IsBlockSetB` | Overridden | 1 for 10 and 37. |
| `sub_820D3370` | `RecordAt` | Overridden | The paint record r3 (0x82003660, 48 bytes). |
| `sub_8257A3C0` | `Model::MaterialTotal` | Overridden | r4 the mesh: its material count. |
| `sub_8257A400` | `Model::MaterialAt` | Overridden | r4 the mesh, r5 the material. |
| `sub_820D1848` | `PartModel::SetAlpha` | Overridden | f1 into each material's +12, both passes. |
| `sub_820D1780` | `PartModel::SetPair1002Alpha` | Overridden | The same for the materials of kind 1002. |

### `native_replay_snapshots`

The race snapshots' copies (`src/game/replay_snapshots.cpp`, types in `src/game/replay_snapshots.h`): each save and restore one list of field copies between the live object and its snapshot, run one way or the other; the snapshot-to-snapshot copies copy every field. The originals' memcpys stay calls. The replay's own save and restore stay recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82104480` | `Record5232::RestoreTrack` | Overridden | The snapshot's words, track block (memcpy) and five route positions into the vehicle r4. |
| `sub_82103320` | `BodyState::Restore` | Overridden | The body state's fields (its layout the same both ways) from r3 to r4. |
| `sub_82102DE8` | `Member1136::Restore` | Overridden | The member's fields (its four wheel blocks among them) from the snapshot r3 to r4. |
| `sub_82102C30` | `Part464::Restore` | Overridden | The part's fields and five points from the snapshot r3 to r4. |
| `sub_821044F0` | `Record5232::SaveTrack` | Overridden | RestoreTrack the other way. |
| `sub_82103B68` | `BodyState::Save` | Overridden | Restore the other way. |
| `sub_82103638` | `Member1136::Save` | Overridden | Restore the other way. |
| `sub_82103480` | `Part464::Save` | Overridden | Restore the other way. |
| `sub_82104560` | `Record5232::CopyTrack` | Overridden | Every field of the snapshot r4 to r3. |
| `sub_82103CC8` | `BodyState::Copy` | Overridden | Every field of r4 to r3. |
| `sub_82104330` | `Part464::Copy` | Overridden | Every field of the snapshot r4 to r3. |
| `sub_821045D0` | `Member4080::CopyShapes` | Overridden | Two parts' snapshots and the 100 bytes after them. |
| `sub_82104708` | `Member4080::Copy` | Overridden | Its word, its shapes, three blocks after them. |
| `sub_82102D20` | `Member4080::Restore` | Overridden | r3 a record's collision-object snapshot, r4 the collision object (0 none): nothing without a saved object or an object; else its shape record's box, motion and bottom lowering, its template shape as its shape, its two placed shape copies (Part464::Restore), its pushes, sizes and push-out put back. |
| `sub_82103570` | `Member4080::Save` | Overridden | r3 the snapshot, r4 the collision object: +0 = 0 without one; else +0 = 1 and the object's state saved (the reverse of Restore, without the template). |
| `sub_82104648` | `Record5232::Restore` | Overridden | r3 a vehicle's record, r4 the vehicle: its track state, body state, physics member and collision object put back. |
| `sub_821046A8` | `Record5232::Save` | Overridden | The same four saved. |
| `sub_821047A0` | `RaceSnapshot::Destroy` | Overridden | The array destructor iterator (empty destructor) over each record's four wheel route positions, the last record first. |
| `sub_82104868` | `RaceReplay::RestoreStart` | Overridden | The recordings rewound, the world reset, the manager put back from block A, ResetVehicles(1), each saved vehicle restored and resettled, the racers listed, the recordings' +0x2225B0 = 1. |
| `sub_82104A08` | `RaceReplay::RestoreEnd` | Overridden | The same from block B, each restored vehicle also put back on the route at its speed and side (Vehicle::PlaceOnRoute) unless it's a players' car (flags 0x81) that touched nothing. |
| `sub_82104C28` | `RaceSnapshot::Save` | Overridden | r3 a snapshot: +2852 = 0; each vehicle in use (+6148) saved into its record; the racers' manager's 100 entries (memcpy each), its seven vehicle slots and six counts copied into the head. |
| `sub_82104D30` | `Record5232::Copy` | Overridden | r3 to, r4 from: track, body, member (Member1136::Copy, our C++), collision object copied. Returns r3. |
| `sub_82104E50` | `InputRecordings::~InputRecordings` | Overridden | Both snapshots destroyed (B first), operator delete with r4 bit 0. Returns r3. |
| `sub_82104EB0` | `RaceReplay::SaveStart` | Overridden | The recordings rewound, both blocks' records marked unused, the race saved into block A, the world and vehicles reset, the saved vehicles put back from A (track links and collision transform reset), the racers listed. |
| `sub_82104FD8` | `RaceReplay::SaveEnd` | Overridden | Block B's records marked unused, the race saved into it. |
| `sub_82105018` | `RaceSnapshot::Copy` | Overridden | r3 to, r4 from: the head (2,852 bytes) by memcpy, +2852, then each record copied. Returns r3. |
| `sub_82105070` | `InputRecordings::Destroy` | Overridden | When made, destroyed and freed (the pointer left). |
| `sub_82105090` | `Replay::Destroy` | Overridden | When made, its snapshot destroyed and the replay freed (the pointer left). |
| `sub_82103E30` | `Member1136::Copy` | Overridden | r3 to, r4 from (Member1136Snapshot's, 2,938 bytes): every field copied (the floats by their bits), its three memcpys as calls. Returns r3. |
| `sub_821050D8` | `Replay::Keep` | Overridden | r3 the replay, r4 the race data, r5 the input recordings, r6 the save (0 none), r7 the stage before the current one: the race data's bytes 4-35 and racers' counts; each of the 113 records' car head (1,880 bytes, memcpy), flags, start, speed and two words (ReplayRacer, 1,904 bytes); the stage (Stages::Copy's, once, straight in); the last race entry's four words (of [0x826B580C]; with no entries the guest's words at 3916); the race data's mode words; the start snapshot (RaceSnapshot::Copy) and player 1's inputs (memcpy); course, variant, the stage's first four pairs' car ids and type; the save's +8 (a cleared one's without a save); +215372 0. |

### `native_ui_movies`

The UI movies (the XMD/X2D menu and HUD scenes): the file lookups, the update and track apply (`game/ui_movies.cpp`, types in `game/ui_movies.h`); the drawing side: transforms, pictures, primitives, nodes, the text queue, the key curves, the load fix-ups (`game/ui_movie_draw.cpp`); the nodes, textures, text items, animation lists and times, lookups (`game/ui_movie_nodes.cpp`); the text setters, play/move/loop/finish, the movie table, open, load and unload (`game/ui_movie_text.cpp`). Left recompiled: the ticker's step and offset (`sub_8211BB10`, `sub_8211B9D0`: subtick's own), `sub_8211D3D0` and `sub_8211E538` (std::string temporaries from stack bytes they never write). `sub_8211D4B8` and `sub_82585C40` keep subtick's overrides, which call ours; every call to them goes through the override so subtick's wrappers run. DrawPrimitive with more than 16 vertices runs the original (its frame holds 16).

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_8211D378` | `UiMovie::DestroyNamedAnimations` | Overridden | Its 1,024 named animations destroyed (sub_820913F0), last first. |
| `sub_8211E380` | `UiMovie::UiMovie` | Overridden | Its members and named animations made, +48, +37040 and its node map cleared. |
| `sub_8258BCC8` | `Animation::NodeTrack` | Overridden | r3 + 16 x (r4 + 1). |
| `sub_8258BCD8` | `Track::Key` | Overridden | r3 + 32 x r4 + 16. |
| `sub_82582CF8` | `VertexOffset` | Overridden | 16 x (r3 + 2 x (r4 + 4)). |
| `sub_82586358` | `IsXmd` | Overridden | "XMD\0001\0" at r3. |
| `sub_82586538` | `IsMovieFile` | Overridden | "X2D\0005\0" at r3 + 8. |
| `sub_8211B988` | `UiMovie::TextFirstLine` | Overridden | A text's first line (the node r4's +24): r3 the movie, r4 the text's id; 0 when the movie hasn't the text. |
| `sub_8211BB88` | `UiMovie::TextScrolls` | Overridden | Whether a text scrolls (the node r4's +4): r3 the movie, r4 the text's id; 0 when the movie hasn't the text. |
| `sub_8258BCE8` | `MovieFile::NodeTrackList` | Overridden | The file's table entry r4 (+32 its count). |
| `sub_8258BD00` | `MovieFile::KeyList` | Overridden | The table entry r4 (+40). |
| `sub_8258BD18` | `MovieFile::SubAnimation` | Overridden | The table entry r4 (+48). |
| `sub_825865D0` | `MovieFile::Animation` | Overridden | The table entry r4 (+16). |
| `sub_8211A078` | `UiNode::CopyFields` | Overridden | r4 a node given r5's fields by r4's tag: the common ones (+12 to +80), then a picture's (+100 to +136), a primitive's (+100 to +108 and each vertex, `sub_82582D20`) or a text's (all but +108, its id, and +112). |
| `sub_8211A300` | `UiMovie::ResetNodeFields` | Overridden | r4 (a sub-scene or -1) and r5 a node: its fields copied from the file's scene to the live and saved ones (CopyFields), not its subtree. |
| `sub_8211A3B0` | `UiMovie::ResetNode` | Overridden | The node's common fields copied from the file's scene to the live and saved ones, then each one's subtree put back (`sub_82119D50`). |
| `sub_8211A748` | `UiMovie::FindNode` | Overridden | r4 a sub-scene's index in the live scene or -1, r5 a child's index: the node (`UiMovie::Child`, `sub_82582D50`, once or twice). |
| `sub_8211A788` | `UiMovie::SetNodeColor` | Overridden | The node found, its color (+56 to +64) set to entry r6 of the table at 0x820083A0 (r, g, b words). Returns the node. |
| `sub_8211A800` | `UiMovie::SetColor` | Overridden | The same for node r4, color r5. |
| `sub_8211A830` | `UiMovie::SetLayer` | Overridden | Node r4's drawing layer (+72) for layer number r5: (n + 62) x 2 up to 11, (n + 290) x 2 up to 665 for 12 to 43, else 665. |
| `sub_8211A890` | `UiMovie::ClearTextIds` | Overridden | Every `TXT` chunk after the live scene's, up to the `TRM` chunk, loses its text id (+108). |
| `sub_8211A8D8` | `UiMovie::SetNodeTexture` | Overridden | The node found; r6 its texture entry (a primitive's +104, a picture's +108; other nodes left). Returns the node. |
| `sub_8211A958` | `MovieWords::Reserve` | Overridden | r3 a word array, r4 a capacity: when new, a new block (operator new[]), the words that fit copied, the old freed. |
| `sub_8211A9E8` | `TextItem::TextItem` | Overridden | A 128-byte queued text: +0 = 0, an identity transform at +16, +80 to +96 = 0.0. Returns it. |
| `sub_8211AA98` | `TextItem::~TextItem` | Overridden | +80 = 0.0, +0 = 0, the identity at +16. Leaves r3 at +16. |
| `sub_8211AB18` | `Quad::Quad` | Overridden | An identity transform at +0, +64 and +68 (the blend) = 0, +72 = 2. Returns it. |
| `sub_8211ABB8` | `UiMovie::InitAnimationLists` | Overridden | The movie's +0 to +24 and loaded flag (+40912) cleared, its queue and looping lists emptied (`FixedList::Reset`). |
| `sub_8211AC78` | `UiMovie::SetPictureTexture` | Overridden | The picture found; the movie's texture its entry names (`sub_82582D40`, the entry's first word an index into +28's array) replaced with r6. Returns the old one. |
| `sub_8211ACF8` | `UiMovie::GetPictureTexture` | Overridden | The same lookup; returns that texture. |
| `sub_8211AD60` | `UiMovie::SwapTexture` | Overridden | Texture r4 replaced with r5; returns the old one. |
| `sub_8211AD78` | `UiMovie::ResetPose` | Overridden | The live and saved scenes put back to the file's (`sub_82119D50` twice, nodes 0). |
| `sub_8211ADD0` | `UiMovie::ShowNode` | Overridden | The node found, +80 (visible) = 1. Returns it. |
| `sub_8211AE18` | `UiMovie::HideNode` | Overridden | The same, +80 = 0. |
| `sub_8211AE60` | `UiMovie::FreeTexts` | Overridden | Each text record's 2 KB buffer (VirtualFree, MEM_RELEASE) and the record (operator delete) freed; the text map's count = 0. |
| `sub_8211AED0` | `UiMovies::Reset` (probably) | Overridden | A screen's start: 0x826B5990 cleared, the UI movies given the render manager's renderer and command list (its slot 8, then slots 2 and 1; `sub_82582E90`), every movie table entry (0x826B59AC) marked free (key -1, no movie; nothing freed), seven words from 0x826B5984 cleared. |
| `sub_8211AFE8` | `MovieWords::MovieWords` | Overridden | The movie's textures: 512 words (operator new[]), none used. |
| `sub_8211B038` | `MovieWords::Append` | Overridden | The word at r4 appended, the capacity doubled first when full. |
| `sub_8211B0A0` | `TextItem::operator=` | Overridden | r4's +0, transform, +80, +84 to +96 and +100 to +112 copied to r3. Returns r3. |
| `sub_8211B160` | `TextItem::DeletingDestructor` | Overridden | r4 bit 1: an array (its count 16 bytes before), each destroyed last first; else one item. Bit 0: freed (operator delete[] or delete). Returns the block. |
| `sub_8211B1E8` | `TextList::TextList` | Overridden | 512 text items made in one 65,552-byte block (operator new[], the count in its first word); none when it fails. |
| `sub_8211B250` | `AnimationList::RemoveAt` | Overridden | The link at position r4 taken out and put first on the free links, count - 1. |
| `sub_8211B2B8` | `MoviePairs::MoviePairs` | Overridden | The movie table: 64 pairs, cleared (operator new[]; none when it fails). |
| `sub_8211B330` | `MoviePairs::Reserve` | Overridden | As `MovieWords::Reserve` for 8-byte pairs, the new block cleared. |
| `sub_8211B400` | `AnimationList::LinkFree` | Overridden | The first free link put in at position r4 (16-bit), count + 1. No check for a full list. |
| `sub_8211B468` | `AnimationList::Get` | Overridden | The 40-byte slot at position r5 of list r4 copied to r3. Returns r3. |
| `sub_8211B540` | `TextMap::Set` | Overridden | r3 the text map (128 {id, record} pairs, count +1024): the record for id [r4] set to [r5], or appended (the count stored first: a 129th lands on it). |
| `sub_8211B5C0` | `UiMovies::Find` | Overridden | r3 the pairs, r4 a key's address: the value's address, or 0x826B59BC. |
| `sub_8211B628` | `MoviePairs::Append` | Overridden | The pair at r4 appended, the capacity doubled first when full. |
| `sub_8211B6A0` | `AnimationList::Insert` | Overridden | A free link put in at position r5 (`LinkFree`), slot r4 copied to it. Returns the list's slot. |
| `sub_8211B710` | `UiMovie::Unload` | Overridden | The file's three copies freed (VirtualFree), the scenes cleared, the texture entries cleared and freed last first, the queued text items taken off, the texture set released (`sub_82108980`), the loaded flag cleared, the texts freed (`sub_8211AE60`). |
| `sub_8211B830` | `UiMovie::GetText` | Overridden | r4 a text id's address: the id given (the map's count + 1) when 0; its record (`TextMap::Find`), or a new one (operator new, 28 bytes) with a cleared 2 KB buffer (VirtualAlloc). |
| `sub_8211B8F0` | `UiMovie::TextString` | Overridden | Text r4's buffer, or the empty string at 0x820083C4. |
| `sub_8211B940` | `UiMovie::TextPage` | Overridden | Text r4's page (+20), or 0. |
| `sub_8211BBD0` | `UiMovie::AnimationTime` | Overridden | r4 a sub-scene or -1, r5 an animation: f1 its slot's time (+20), looked for in the looping list then the queue; -1.0 when neither has it. |
| `sub_8211BCE8` | `UiMovie::NamedAnimationTime` | Overridden | The same for named animation r4 (the slot's +8). |
| `sub_8211BDE8` | `UiMovie::IsNamedActive` | Overridden | 1 when named animation r4 is looping or queued, else 0. |
| `sub_8211BEE0` | `UiMovie::AssignLayers` | Overridden | r4 the scene, r5 a group (or the scene), r6 a layer, r7 by bucket: the group's children sorted into 64 buckets by their layer offset (+72, at most 63; on the guest stack, a 16,800-byte frame as the original's), then groups and sub-scenes recursed into, pictures, primitives and texts given their layer (`SetLayer`; the bucket's number when r7 is set). From the movie's load. |
| `sub_8211C068` | `UiMovies::IsLoaded` | Overridden | r3 a movie's id: 1 when its movie (the table at 0x826B59AC, `sub_8211B5C0`) has loaded (+40912). An id not in the table reads the movie word the find gives for none. |
| `sub_8211C338` | `UiMovieTable::Set` | Overridden | r3 the movie table, r4 and r5 the key's and value's addresses: the value set when the key is there, else the pair appended (`sub_8211B628`) from its frame. |
| `sub_8211C3C8` | `UiMovie::SetText` | Overridden | r3 the movie, r4 a scene's index or -1, r5 a child's, r6 a string id, r7 on its arguments (stored in the caller's area as a va_list): the text node's text cleared, its page 0, the string formatted into it (`Strings::FormatV`), the text map set. A node that isn't a text runs the original (an endless loop: the game's assert). |
| `sub_8211C498` | `UiMovie::SetCharText` | Overridden | As SetText with r6 an 8-bit string, converted by the font (`sub_82108B90`); the page kept. |
| `sub_8211C640` | `UiMovie::ClearText` | Overridden | The looked-up node's text cleared and its scroll restarted (+8 = 0). No text check. |
| `sub_8211C6C0` | `UiMovie::SetTextScrollSpeed` | Overridden | The looked-up node's text: +12 = r6 (the frames before it scrolls), +16 = f1 (the speed). |
| `sub_8211C740` | `UiMovie::ScrollText` | Overridden | The looked-up node's text: +4 = r6 (scrolling), +12 = 45, +16 = 4.0 (0x820021B8). |
| `sub_8211C7C8` | `UiMovie::RestartTextScroll` | Overridden | The looked-up node's text's +8 (frames scrolled) = 0. |
| `sub_8211C908` | `UiMovie::SetNumberText` | Overridden | The looked-up node's text cleared and a number formatted into it (`Strings::Format`): string 8 for 0, else string 9 with r6 (all 64 bits). |
| `sub_8211C9B0` | `UiMovie::SetNodeText` | Overridden | SetText with the node given (r4), r5 the string id, r6 on its arguments. |
| `sub_8211CA68` | `UiMovie::SetNodeCharText` | Overridden | SetCharText with the node given (r4), r5 the string. |
| `sub_8211CAF8` | `UiMovie::ShowNextPage` | Overridden | r3 the movie, r4 a text node: when the text has a page after the one shown (`Strings::PageCount`), shows it and returns 1, else 0; the text map set either way. |
| `sub_8211CB88` | `UiMovie::HasNextPage` | Overridden | The same test without the step or the map. |
| `sub_8211CBE0` | `UiMovie::SetNodeNumberText` | Overridden | SetNumberText with the node given (r4), r5 the number (64 bits). |
| `sub_8211CC68` | `UiMovie::SetNameText` | Overridden | r3 the movie, r4 a text node, r5 a racer's name record (+4 a kind, +8 an index, +10 a flag; +12, +16, +18 a second part's): kind 5 is one string (6012 + index, 0 to 70); else each part's string (kind 0: 5652 or 5832 + index, 1: 6083 +, 4: 5547 +; second kind 2: 5742 or 5922 +, 3: 6087 +) in string 533, when both have one. Through SetNodeText, the registers after the ones set passed on as they came. |
| `sub_8211CDA0` | `UiMovie::SetNodeTextV` | Overridden | r3 the movie, r4 a node, r5 a string id, r6 a va_list: the text cleared and the string formatted; no text check, the page kept. |
| `sub_8211CE18` | `UiMovie::ClearNodeText` | Overridden | r3 the movie, r4 a node: its text cleared (scroll and page kept). |
| `sub_8211D440` | `UiMovie::Draw` | Overridden | r3 the movie: drawn as its update draws without applying animations: the live scene's pose saved (`sub_82119D50`), laid out (`sub_825850F8`), texts drawn (`sub_8211CF58`), the two draw lists sent (`sub_825831B8` 676, 148). |
| `sub_8211DA40` | `UiMovie::RevealText` | Overridden | ShowNextPage on the looked-up node (r4, r5). |
| `sub_8211DA98` | `UiMovie::HasMoreText` | Overridden | HasNextPage on the looked-up node. |
| `sub_8211DAF0` | `UiMovie::SetChildNameText` | Overridden | SetNameText on the looked-up node, r6 the name record. |
| `sub_8211DC88` | `UiMovie::PlayNamed` | Overridden | r3 the movie, r4 a named animation's index, r5 to r8 the slot's with-next, backwards, remove-at-end and hold: unless it's looping (r3 then its position there) or r4 is negative, queued at the queue's end (`sub_8211B6A0`) at time 0, or its length when backwards (the word as it is), and copied to the movie's last started (+40920). The movie's id is passed to `src/hooks/intro_movie.cpp` first, as `UiMovie::Play`'s. |
| `sub_8211DDA0` | `UiMovie::MoveAnimation` | Overridden | r3 the movie, r4 a scene's index or -1, r5 an animation's, r6 nonzero to move it from the queue to the looping list's end, 0 the other way (each slot copied into its frame to test, `sub_8211B468`; taken off, `sub_8211B250`; appended, `sub_8211B6A0`). |
| `sub_8211DEA8` | `UiMovie::MoveNamedAnimation` | Overridden | The same by a named animation's index (r4), r5 the direction. |
| `sub_8211DF98` | `UiMovie::Loop` | Overridden | MoveAnimation to the looping list. |
| `sub_8211DFA8` | `UiMovie::LoopLast` | Overridden | The last started animation looped: by name when it was started by name, else by its scene and index. |
| `sub_8211DFE8` | `UiMovie::Unloop` | Overridden | MoveAnimation back to the queue. |
| `sub_8211DFF0` | `UiMovie::UnloopNamed` | Overridden | MoveNamedAnimation back to the queue. |
| `sub_8211DFF8` | `UiMovie::Finish` | Overridden | r3 the movie, r4 a scene's index or -1, r5 an animation's: moved to the queue, then, when queued, applied at its end (`sub_82585FD8` at its length, or 0 when backwards) and taken off: the scene keeps its end pose. |
| `sub_8211E1B8` | `UiMovie::FinishAll` | Overridden | r3 the movie: every looping animation moved to the queue's end, then every queued one applied at its end and taken off, first to last. |
| `sub_8211E320` | `UiMovie::~UiMovie` | Overridden | r3 the movie: its named animations destroyed (`sub_8211D378`), its draw context's destructor (`sub_821611F0`), its text draws' array (`sub_8211B160`, when there is one) and its textures' array (`operator delete[]`) freed. |
| `sub_8211E418` | `UiMovies::Delete` | Overridden | r3 a movie's id: when the table has a movie for it, unloaded (`sub_8211B710`), destroyed, freed (`operator delete`) and its table value set to 0. |
| `sub_8211E488` | `UiMovies::DeleteAll` | Overridden | Every movie in the table deleted by its id. |
| `sub_8211E4D8` | `NamedAnimation::Assign` | Overridden | r3 a named animation, r4 another: its name assigned (`std::string::assign`, all of it), its scene and animation copied. From `sub_8211E538`. |
| `sub_8211E530` | `UiMovies::DeleteAllJump` | Overridden | A jump to DeleteAll. |
| `sub_8211E6C0` | `UiMovie::OnLoaded` | Overridden | `Archive::Load`'s callback, r4 the loaded XMD archive, r6 the movie: its X2D file (entry 0, up to its TRM chunk's end) copied into three new buffers (VirtualAlloc), fixed up, their scenes kept (+16 live, +20 saved, +24 the file's); each scene's layers set (`sub_8211BEE0`), the texts' ids cleared and the texts freed, the named animations made (`sub_8211E538`). With more than one entry, entry 1 is a texture set: an XPR made (+12) and each texture appended to +28 with its width and height. The archive freed, +40912 (loaded) = 1. |
| `sub_8211E958` | `UiMovie::Load` | Overridden | r3 the movie, r4 its file's id: a buffer of the file's size (`Archive::GetSize`, VirtualAlloc) and `Archive::Load` with `UiMovie::OnLoaded` as the callback and the movie as its context. |
| `sub_8211E9C8` | `UiMovies::Open` | Overridden | r3 a movie's id, r4 its file's id: unless the table has a movie for the id (0), a movie made (40,976 bytes, `UiMovie::UiMovie`), its lists set up (`sub_8211ABB8`), its id kept (+40916), its file loaded and the movie put in the table; 1. Each id opened and its file are passed to `src/hooks/intro_movie.cpp`, which waits for the title's movie (file 22557). |
| `sub_82582CC0` | `MovieChunks::Find` | Overridden | r3 a chunk (+0 tag, +4 the offset to the next), r4 a tag: the next chunk tagged r4, or 0 at the "TRM" end (the end chunk when r4 is "TRM"). |
| `sub_82582D10` | `Primitive::TextureEntry` | Overridden | r3 + 128 + 16 x r4. |
| `sub_82582D20` | `Primitive::Vertex` | Overridden | Its 32-byte vertex r4, after its [+112] texture entries. |
| `sub_82582D40` | `Picture::TextureEntry` | Overridden | r3 + 144 + 16 x r4. |
| `sub_82582D68` | `Scene::Animation` | Overridden | The animation r4 of a scene (the entry [+116] + r4). |
| `sub_82582D80` | `UiMovie::FixUpScene` | Overridden | r3 the scene, r4 the file: its entries' offsets made pointers (its animations through MovieFile::Animation), its sub-scenes the same. Returns 1. |
| `sub_82582E28` | `Clip::Intersect` | Overridden | r3's clip narrowed by r4's: x0 and y1 the larger, y0 and x1 the smaller. Returns r3. |
| `sub_82582EA8` | `UiMovie::ResetClip` | Overridden | Two chunks keyed r3 handed to the renderer: the clip back to 0, 0, 1280, 720 (at -10000), then the clip off (at -9000). |
| `sub_82583028` | `DrawContext::DrawContext` | Overridden | Identity matrix, no clip, color 1.0, +96..+108 cleared. Returns r3. |
| `sub_825830F0` | `DrawContext::Copy` | Overridden | r3 = r4: the matrix (Matrix::Copy, w words set first), clip, color, textures, text list, +104, the scaled flag. Returns r3. |
| `sub_825831B8` | `UiMovie::ResetClipAfter` | Overridden | `UiMovie::ResetClip` keyed r4 (UiMovie::Update's last draws, keys 676 and 148). |
| `sub_825831C8` | `UiMovie::RecordTexturedQuad` | Overridden | r3 a quad, r4 its key: one chunk on the command list (`[0x8297307C]`): its clip or the clip off, its texture, blend states by +68, sampler states by +112, its 24-byte vertices (position, an a-r-g-b word, u, v), handed to the renderer (`[0x82973078]`, slot 4) at depth 0. |
| `sub_82583790` | `UiMovie::RecordQuad` | Overridden | As `sub_825831C8` without a texture (no texture commands, no u and v). |
| `sub_82583D18` | `TextItem::Copy` | Overridden | r3 = r4: its node, matrix (Matrix::Copy), depth, color and clip. Returns r3. |
| `sub_82583DC0` | `UiMovie::ApplyTransform` | Overridden | r3 the context, r4 the node: its clip (offset by the context's matrix's third row, kept or intersected), its color tinting the context's, its transform in front of the context's matrix (moved, turned, scaled about its pivot; steps doing nothing skipped). |
| `sub_825842E0` | `UiMovie::DrawQuad` | Overridden | r3 a quad, r4 its key: recorded with or without a texture, then the clip reset (key + 1) when clipped. |
| `sub_82584438` | `UiMovie::DrawPicture` | Overridden | r3 the context, r5 the picture, r6 the layer: a 4-vertex quad from (0, 0) to its size, in the context's color, its texture's pixel rectangle (or 0 to 1), flipped, clipped, drawn at the layer's depth. |
| `sub_82584A40` | `UiMovie::DrawPrimitive` | Overridden | As DrawPicture with the primitive's vertices (colors tinted, squared when +100 is set). More than 16 vertices run the original. |
| `sub_82584DF8` | `TextList::Append` | Overridden | r3 the list, r4 a text: copied into the next slot, the list doubled first when full (`sub_82584350`). Returns the slot. |
| `sub_82584E68` | `UiMovie::QueueText` | Overridden | r3 the context, r5 the text node, r6 the layer: its transform applied; with a text list, a text item (node, matrix, depth, color, clip) appended. |
| `sub_82584F40` | `UiMovie::DrawNode` | Overridden | r3 the context, r4 the scene, r5 the node, r6 the layer: its transform, then its children last first with a copy of the context each (hidden or scaled-to-nothing ones skipped): groups and scenes walked, pictures and primitives drawn, texts queued. |
| `sub_825850F8` | `UiMovie::Draw` | Overridden | r3 the context (movie + 64), r4 the scene, r5 the textures, r6 the text list, r7 +104: the scene drawn at layer 0. |
| `sub_82585118` | `Key::EaseInteger` | Overridden | r3, r4 the keys, f1 t: an integer track's eased value (the second key's curve values), truncated. |
| `sub_82585228` | `Key::CubicFloat` | Overridden | A float track's cubic between the keys, tangents from tan of the second key's curve values; in f1. |
| `sub_82585310` | `Key::CubicInteger` | Overridden | The same for an integer track, truncated, in r3. |
| `sub_825863C8` | `XmdFile::Entry` | Overridden | r3 + [r3 + 16 + 4 x r4] while r4 is below [+12], else 0. |
| `sub_825863F0` | `XmdFile::Check` | Overridden | 16-byte aligned and IsXmd. (Its byte swap for files not reading "XMD" never runs after IsXmd and isn't kept.) |
| `sub_825865A8` | `MovieFile::Scene` | Overridden | r3 + [r3 + 4] when tagged "SCE", else 0. |
| `sub_825865E8` | `UiMovie::FixUpFile` | Overridden | A loaded movie file (16-byte aligned, IsMovieFile): its table's offsets made pointers, its scene and animations fixed up. Returns 1, or 0 when it isn't one. |
| `sub_8258BD30` | `UiMovie::FixUpAnimation` | Overridden | r3 the animation, r4 the file: its entries' offsets made pointers, its sub-animations' animations looked up (MovieFile::Animation). Returns 1. |
| `sub_8211B4E0` | `TextMap::Find` | Overridden | r3 a movie's text map (128 {id, record} pairs, count at +1024), r4 an id's address: the record's slot, or 0x826B59B8 when the id isn't there (the id read only when the count isn't 0). Called by subtick's ticker text (`src/subtick/per_frame_logic.cpp`), `ui_movies.cpp`'s node lookups and the text getters. |
| `sub_8211C0B8` | `RaceHud::DrawMirror` | Overridden | r3 a primitive node (the HUD's node 19): drawn as a quad with blend 4, key 597 (`sub_825842E0`), textured with render target 0 (`sub_8209F8A0`): each vertex at its place plus the node's, scaled by 0.8 (`sub_820AB518`), its texture coordinates its pixels over the texture's size, the node's color and alpha (times 255). The rear-view mirror. |
| `sub_8211DB38` | `UiMovie::Play` | Overridden | r3 the movie, r4 a scene's index or -1, r5 an animation's index in it (`sub_82582D68`), r6 to r9 the slot's with-next, backwards, remove-at-end and hold: unless the looping list has it (r3 then the animation), queued at the queue's end at time 0 (its length when backwards, the word as it is) and copied to the movie's last started (+40920). The movie's id is passed to `src/hooks/intro_movie.cpp` first: the title's movie (file 22557) starting starts the intro. |
| `sub_8211DFA0` | `UiMovie::LoopNamed` | Overridden | MoveNamedAnimation to the looping list. |
| `sub_8211E0E0` | `UiMovie::FinishNamed` | Overridden | r3 the movie, r4 a named animation's index: moved to the queue, then, when queued, applied at its end (`sub_82585FD8` at its length, or 0 when backwards) and taken off. |
| `sub_8211E378` | `UiMovie::Run` | Overridden | A jump to UiMovie::Update (`sub_8211D4B8`, called through subtick's override): r3 the movie, r4 1 to draw only. |
| `sub_82582E90` | `UiMovie::SetRenderer` | Overridden | r3 and r4 stored at `0x82973078` (the renderer) and `0x8297307C` (the command list). |
| `sub_8211D3D0` | `NamedAnimation::NamedAnimation` | Overridden | r3 the entry: an empty name (from a temporary std::string), no scene or animation. Returns it. |
| `sub_8211E538` | `UiMovie::MakeNamedAnimations` | Overridden | r3 the movie, r4 a scene: child scenes first, then each animation named "scene/animation" into the next named animation (+37040 the count). |

### `native_data_load`

The boot data's set-up. The records' and recordings' layouts are in `game/replay_snapshots.h`; the constructors set their vectors' w words.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82245750` | `LoadingScreen::Load` | Overridden | Its two words at 0x8280EEB0 and 0x8280EE68 cleared, then movies 0x582E, 0x582D and 0x582F loaded (sub_82245658). |
| `sub_82105618` | `InputRecordings::InputRecordings` | Overridden | Its fourteen records made (two runs of seven). |
| `sub_825BF238` | `Replay826D8520::StaticInit` | Overridden | The static replay's seven records at 0x826FD440 made, its destructor registered. |
| `sub_825BF340` | `Replay82816E50::StaticInit` | Overridden | The same for the records at 0x828452D0. |
| `sub_82104410` | `Part464::Part464` | Overridden | Its vectors' w = 0. |
| `sub_82104800` | `Member4080::Member4080` | Overridden | Its two parts made as Part464s, then its own vectors' w = 0. |
| `sub_82102A10` | `Member1136::Member1136` | Overridden | Its vectors' w = 0. |
| `sub_82104D90` | `Record5232::Record5232` | Overridden | Its own vectors' w (1.0 for the first twenty), its block at +1136 made as a Member1136, then its Member4080. |
| `sub_820CCAB0` | `Bits224::Fill` | Overridden | Bits 0 to 198 set. |
| `sub_820CCB08` | `Bits480::Fill` | Overridden | Bits 0 to 453 set. |
| `sub_82102390` | `RaceData::Create` | Overridden | The race data (827,904 bytes) made into [0x826B580C]. |
| `sub_82105678` | `InputRecordings::Create` | Overridden | Made into [0x826B582C]. |
| `sub_821056D0` | `Replay::Create` | Overridden | Made with its seven records into [0x826B5830]. |
| `sub_821059D8` | `BootData::CreateObjects` | Overridden | The boot's objects, in order. |
| `sub_821067A0` | `BootData::Load` | Overridden | Once: the boot's steps. |
| `sub_820CCB60` | `Defaults::Init` | Overridden | The defaults' bit sets (the unlocked cars', two new game sets, the new game's, 48 group sets of 15 words at 0x826B2D60), each cleared and its bit ranges set; the scratch set at 0x826B3D44 ends cleared. |
| `sub_82106858` | `BootData::Unload` | Overridden | When the boot's load ran: the car parameters, the two movie lists, the save data's teardown (`sub_821057F8`) and the text freed, then `sub_821611F0`. Never runs in play. |
| `sub_8210AF60` | `Text::Unload` | Overridden | `sub_82109B68` (the font's teardown) and `sub_8210A608`. |
| `sub_82245658` | `LoadingScreen::AddMovie` | Overridden | A UI movie (40,976 bytes) made, loaded with r3's asset and appended to the list at 0x8280EE70. |
| `sub_822456E0` | `LoadingScreen::Free` | Overridden | The list's movies destroyed and freed from the last. |
| `sub_8228E658` | `OtherMovies::Add` | Overridden | As LoadingScreen::AddMovie, for the list at 0x8280F618. |
| `sub_8228E6E0` | `OtherMovies::Load` | Overridden | The three movies whose ids are at 0x8262808C loaded into the list at 0x8280F618, their words cleared, then UiMovie::SetRenderer (`sub_82582E90`) with the render manager's renderer and command list. |
| `sub_8228E7C0` | `OtherMovies::Free` | Overridden | As LoadingScreen::Free, for the list at 0x8280F618. |

### `native_race_sounds`

The race sounds' handlers. The sounds' ticks stay recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82173B18` | `RaceSounds::ResumeCars` | Overridden | `CarSound::ResumeAll` (`sub_8210E440`) seven times, on car slot 0 each time (as the original). |
| `sub_82173D90` | `RaceSounds::OnEffectsBankLoaded` | Overridden | [0x826C7E70] = 1. |
| `sub_82173760` | `RaceSounds::SetListener` | Overridden | The sound manager's slots 26, 25 and 27. |
| `sub_82173BE0` | `RaceSounds::OnStageCountdown` | Overridden | The effects' level back, the cars to be built, no longer held. |
| `sub_82173BB8` | `RaceSounds::OnAbortDone` | Overridden | The same, the level last. |
| `sub_82173C08` | `RaceSounds::OnRollingStartDone` | Overridden | With the cars built and not held, every car's sounds stopped; then the cars to be built again, no longer held. |
| `sub_82174828` | `RaceSounds::OnCountdown` | Overridden | `CarSound::Update` on car slot 0, a music change asked for, the rival music picked. |
| `sub_82174D20` | `RaceSounds::OnLeaveAfterRace` | Overridden | The cars' tick, a music change asked for, the effects' level back. |
| `sub_82174D88` | `RaceSounds::OnNextStage` | Overridden | Every car's sounds stopped, a music change asked for with the cars held, the rival music picked. |
| `sub_82173B60` | `RaceSounds::OnAbort` | Overridden | Every car's sounds stopped, a music change asked for with the cars held. |
| `sub_82174F80` | `RaceSounds::OnRollingStart` | Overridden | The cars built when they're to be, a music change asked for, the rival music picked. |

### `native_race_screens`

The race screens' small parts (`src/game/race_screens.cpp`, types in `src/game/race_screens.h`). The screens' ticks and draws stay recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82209840` | `ScreenPages::Init` | Overridden | +0, +4 and +8 = r4, +12 and +20 = -1, +24 = 0. |
| `sub_822159C8` | `RaceDialog::Destroy` | Overridden | Its list ([0x826C7F9C]) destroyed (`sub_82209958`), its three blocks freed (VirtualFree), the three globals cleared. |
| `sub_82218140` | `AfterRaceMenu::Close` | Overridden | `sub_82209958` on its list ([0x826C7FBC]). |
| `sub_8220B5C8` | `PauseMenu::Close` | Overridden | `sub_8220B3D8` on r3. |
| `sub_82209810` | `ScreenPages::Go` | Overridden | r4 the page, r5 the next (-1 none), r6 its own. |
| `sub_822097D0` | `ScreenPages::Finish` | Overridden | The pending page taken. |
| `sub_8242B828` | `MenuList::Selection` | Overridden | The word at +16. |
| `sub_822099C8` | `MenuList::SetSelection` | Overridden | +16 = r4, +20 the old one. |
| `sub_822099A8` | `MenuList::SetEnabled` | Overridden | The entry r4's flag = r5. |
| `sub_822099B8` | `MenuList::IsEnabled` | Overridden | The entry r4's flag. |
| `sub_8220A368` | `PauseMenu::AnswerPage` | Overridden | [[0x826C7F7C] + 140]. |
| `sub_822183C8` | `AfterRaceMenu::AnswerPage` | Overridden | [[0x826C7FB4] + 12]. |
| `sub_82215A38` | `RaceDialog::Answer` | Overridden | +32 cleared; 1 for choice 1, else 2. |
| `sub_82216E08` | `CareerResults::Create` | Overridden | 212 bytes of pages into [0x826C7FA8]. |
| `sub_8221CF18` | `RaceResults::Create` | Overridden | 52 bytes into [0x8280DE28]. |
| `sub_8221D5B8` | `SplitResults::Create` | Overridden | 40 bytes into [0x8280DE2C]. |
| `sub_82219508` | `AfterRaceMenu::Start` | Overridden | Its set-up, its pages to page 1. |
| `sub_82216EA0` | `CareerResults::Start` | Overridden | Its pages to page 1. |

### `native_race_hud_object`

The race HUD object. The UI movies and the HUD's set-up stay recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82210028` | `RaceHud::ClearWarning` | Overridden | +468 (the warning) = 0. |
| `sub_8220FFF8` | `RaceHud::StartCountdown` | Overridden | +436 = 1, then the countdown movie (+612) started (`sub_8211DB38`, r4 = -1, r5 to r9 0). |
| `sub_822104A0` | `RaceHud::StartMovie1` | Overridden | The movie at +628 started (`sub_8211DC88`, then `sub_8211DFA0`). |
| `sub_82210600` | `RaceHud::FinishMovie1` | Overridden | `sub_8211E0E0` on the movie at +628. |
| `sub_82210880` | `RaceHud::RunMovie1` | Overridden | UiMovie::Run on the movie at +628. |
| `sub_8220FA90` | `RaceScreens::DrawPauseMenu` | Overridden | The pause menu's (+1012) draw, `sub_8220D848`. |
| `sub_8220FA98` | `RaceScreens::DrawAfterRaceMenu` | Overridden | The after-race menu's (+1020) draw, `sub_822197F0`. |
| `sub_82210BA0` | `RaceHud::SetBoost` | Overridden | Node 5's +36 = the boost. |
| `sub_82210A90` | `RaceHud::ShowGauge` | Overridden | r5 into nodes 12 + r4 and 9 + r4. |
| `sub_82210B38` | `RaceHud::SetGear` | Overridden | The gear into node 11's frame. |
| `sub_82210418` | `RaceHud::SetPlayer` | Overridden | +16 the player, +440 its vehicle. |
| `sub_82213608` | `RaceHud::Touching` | Overridden | Whether r4's vehicle touches groups 0x07000000. |
| `sub_82210850` | `RaceHud::DrawWarning` | Overridden | With +468 set, the warning movie drawn. |
| `sub_82210630` | `RaceHud::Draw` | Overridden | The movie run, then node 19 drawn with +472 and +12 set. |
| `sub_82211FA0` | `RaceHud::UpdateItem` | Overridden | The race data's item shown when it's changed. |
| `sub_82211F08` | `RaceHud::TearDown` | Overridden | sub_822888E8, then its node list freed. |
| `sub_822119A8` | `PowInt` | Overridden | f1 to the power r4 (doubles). |

### `native_course_scenery`

The course scenery's pool objects and lookups, on the types in `game/course_scenery.h`. `sub_820F1038` keeps subtick's override, which calls ours.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820FB8B8` | `PoolObject::Reset` | Overridden | No flags or key, its data unused. |
| `sub_820F18B0` | `ModelList::Init` | Overridden | Its fixed list reset, its word cleared. |
| `sub_820F1310` | `Scenery::ClearGlobal` | Overridden | [0x826B51F4] cleared. |
| `sub_820F20C0` | `CourseSet::InitParts` | Overridden | Its XPR cleared, its model made, its six lists initialized, its last words cleared. |
| `sub_820F0FC8` | `CourseSet::Reset` | Overridden | Its XPR reset, model released and lists reset, then its pool object's flags, key and data. |
| `sub_820FB798` | `PoolObject::AllocData` | Overridden | r3 the object's data: r4 bytes (to 64) from it. |
| `sub_820FB878` | `PoolObject::ClearLoadFlags` | Overridden | 0x3C cleared. |
| `sub_820FB888` | `PoolObject::MarkLoaded` | Overridden | 0x2 cleared, 0x8 set. |
| `sub_824A7668` | `PoolObject::Key` | Overridden | No key (shared). |
| `sub_820F1AB0` | `AreaLights::Key` | Overridden | 4 bytes at +84. |
| `sub_820F1B68` | `AreaModel::Key` | Overridden | 4 bytes at +64. |
| `sub_820FB9F0` | `PoolObject::PoolObject` | Overridden | Constructor. |
| `sub_820FB8D0` | `PoolObject::SetKey` | Overridden | The key copied where its Key slot says. |
| `sub_820FB9E0` | `ObjectPools::Pool` | Overridden | The pool r4. |
| `sub_820FBFB8` | `ObjectPools::Object` | Overridden | The pool r4's object r5. |
| `sub_820FBEA0` | `ObjectPools::Load` | Overridden | The object, its slot 1. |
| `sub_820F13C0` | `SceneryConfig::ModelAsset` | Overridden | The model r4's r5-th asset, or -1. |
| `sub_820F1418` | `SceneryList::Clear` | Overridden | r4's +4 and +8 cleared. |
| `sub_820F1320` | `Scenery::AllocPhysical` | Overridden | Physical memory, counted in (0x826B51F8). |
| `sub_820F1378` | `Scenery::FreePhysical` | Overridden | Counted out, then freed. |
| `sub_82145350` | `Animation::Advance` | Overridden | Every frame: one step on (frame, key). |
| `sub_821453B0` | `AnimationSet::Advance` | Overridden | Each animation one step on. |
| `sub_820FB7D0` | `PoolObject::IsLoaded` | Overridden | Flags 0x9. |
| `sub_820FB7E8` | `PoolObject::IsVisible` | Overridden | Flags 0x19. |
| `sub_820FB800` | `PoolObject::IsExpiring` | Overridden | Flags 0x29. |
| `sub_820FB818` | `PoolObject::SetVisible` | Overridden | 0x10 cleared, or set once loaded. |
| `sub_820FB848` | `PoolObject::SetExpiring` | Overridden | 0x20 cleared, or set once loaded. |
| `sub_820F1098` | `AreaModel::~Model` | Overridden | The area model's model's destructor; deleted with r4 bit 0. |
| `sub_820F1188` | `AreaModel::Reset` | Overridden | Its model and XPR in use released, then `PoolObject::Reset`. |
| `sub_820F1428` | `SceneryList::LoadAll` | Overridden | Each item's object taken and loaded the first time its key is asked for (queue below 480); 1 once all are in. |
| `sub_820F1550` | `SceneryList::Stream` | Overridden | Each item's object found, or taken and loaded (queue below 960). |
| `sub_820F1650` | `SceneryList::ReleaseUnused` | Overridden | Loaded objects not seen: expiring for two updates, then released. |
| `sub_820F1718` | `SceneryList::Add` | Overridden | The item for r6, r7 gets the nearer distance (f1) and r8's bits, or is added. |
| `sub_820F17C0` | `SceneryList::Sort` | Overridden | Items r5 to r6 nearest first (quicksort, the middle as pivot). |
| `sub_820F1AC0` | `AreaLights::OnLoaded` | Overridden | `Archive::Load` callback (r6): parsed, marked loaded. |
| `sub_820F1AF8` | `AreaModel::AreaModel` | Overridden | Pool 4's constructor: a pool object, its model (vtable 0x8200673C) and XPR made. |
| `sub_820F1B78` | `AreaModel::OnLoaded` | Overridden | `Archive::Load` callback (r6): parsed, marked loaded. |
| `sub_820F1BB0` | `Scenery::UnloadPools` | Overridden | The pools shut down, pool 0's block and the lists' blocks freed, the lists cleared. |
| `sub_820F2308` | `CourseSet::CourseSet` | Overridden | Pool 2's constructor: a pool object, its parts made, its files and lists cleared. |
| `sub_820F24C8` | `Scenery::MakePoolObject` | Overridden | The pools' factory: pools 0 and 1 a pool object and a word, 2 a course set, 3 area lights, 4 an area model. |
| `sub_820F29E0` | `Scenery::Destroy` | Overridden | Both manager pointers cleared, the manager freed. |
| `sub_820F2A20` | `Scenery::Unload` | Overridden | The visible areas freed, then `Scenery::UnloadPools`. |
| `sub_820FB7C0` | `PoolObject::InUse` | Overridden | Flags 0x1. |
| `sub_820FB930` | `PoolObject::KeyEquals` | Overridden | 1 when it has no key or its key's bytes are r4's. |
| `sub_820FBAB8` | `ObjectPools::Init` | Overridden | r4 pools from r5's 24-byte descriptors in one physical block (64-byte aligned); each object made by the factory (or as a plain pool object), all free. |
| `sub_820FBC98` | `ObjectPools::Shutdown` | Overridden | Every object reset (slot 2), the block freed. |
| `sub_820FBD50` | `ObjectPools::Find` | Overridden | The first used object in use whose key is r5's; its index or -1. |
| `sub_820FBDD8` | `ObjectPools::Acquire` | Overridden | The pool's first free object: in use, its key set (r5), first on the used list; its index or -1. |
| `sub_820FBF08` | `ObjectPools::Release` | Overridden | The object reset (slot 2), first on the free list; returns the next used one. |
| `sub_820F2A68` | `Scenery::LimitLargeModels` | Overridden | With more models listed than kept (+104): large models (number from a threshold by area: 24, 11, 18, 9, 54) among those kept past the 6th (11th with two views) swapped with the next listed one that isn't large. Areas are 0 to 4 in every course. |
| `sub_820F2F68` | `Scenery::CollectAreas` | Overridden | r4 the view, r5 the viewport: each area of the course set's area file: 0 with the eye inside its rectangle, else half the far distance when the eye moved that far each way is inside, else the nearest corner; within the far distance + 70, added to the areas' list with the view's passes' bits. |
| `sub_820F31A0` | `Scenery::CollectModels` | Overridden | Each model of the listed areas: its nearest corner (0 with the eye inside), within the far distance + 50 and seen by one of the view's passes, added to the models' list. |
| `sub_820F3A40` | `Scenery::DrawArea` | Overridden | Each pass, a visible area (r5) when the pass (r4 +32), the manager (+196) and the area share a bit: the headlights' projectors, the draw keys and the pass's view; each area model drawn (shadow passes 10, 13, 16: its shapes' depth; else its textures set in the provider at +228, its shapes, then the depth after passes 0 to 2 when their post effect is there); with +196's 0x400 outside the shadow passes, its light groups. 400-byte frame as the original's. |
| `sub_820F3398` | `Scenery::RecordHeadlightProjectors` | Overridden | The pass's camera from its viewport; with a player car, the car scene's first eight car models' headlights into eight slots (0x8296DE40 on: position, beam shape, two colors, direction, extra; 0 and 1 traded in pass 2), the direction normalized as the original's vector code (bit for bit); for the first five a projector built (`sub_8257CF28`) and recorded on the command list (header 5, vertex constants, the matrix, command 36) for the render queue (key 371 in pass 2, else 150); then 0x8264EA60 the scene's +5280. Always the draw keys and 0x8264EA40 the pass's eye. 640-byte frame as the original's. |
| `sub_820F5178` | `Scenery::DrawSetLists` | Overridden | A pass of the course set's lists: the set's XPR in slot 1, the keys and view; every model of +1596, the entries of +2124 and +2652 that are on (`sub_821460E0`, `sub_821461E8`; their draw state reset), each with the identity world and range 10,000 to 50,000; then the point list's (+3180) entries that are on (`sub_821463A8`) drawn (`sub_821468E8`) with the race's current light setting. 384-byte frame as the original's. |

### `native_scene_loaders`

The scene loaders (`src/game/scene_loaders.cpp`, types in `src/game/scene_loads.h`): the loads' constructors and destructors, the wheels' and pool 4 objects' resets and releases, and the load checks. The loads stay recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820D3A80` | `CarModelLoads::CarModelLoads` | Overridden | Its skeleton (+32), two XPRs (+272) and two XPR lists (+320, reserved size -1) made. |
| `sub_820D3AE0` | `CarModelLoads::~CarModelLoads` | Overridden | The same destroyed, the last first. |
| `sub_820D5CB8` | `CockpitLoads::CockpitLoads` | Overridden | A car model's loads, then six part models at +512. |
| `sub_820D5D38` | `CockpitLoads::~CockpitLoads` | Overridden | The part models destroyed, the last first, then the model loads. |
| `sub_820D78F0` | `TrafficLoads::TrafficLoads` | Overridden | Skeleton at +48, XPRs at +288, lists at +336, six part models at +528. |
| `sub_820D7970` | `TrafficLoads::~TrafficLoads` | Overridden | The same destroyed, the last first. |
| `sub_820D8C28` | `WheelsLoads::WheelsLoads` | Overridden | Part models at +48, +1024 and +2144 (two each), XPRs at +2000, lists at +2048. |
| `sub_820D8CD8` | `WheelsLoads::~WheelsLoads` | Overridden | The same destroyed, the last first. |
| `sub_820D6C38` | `CarPartsLoads::CarPartsLoads` | Overridden | The 216 part models (at +5184, after their 216 load slots) made, w = 1 on the 30 points at +105424. |
| `sub_820D69B0` | `CarParts::Release` | Overridden | For each of the 216 parts: its load slot freed (`LoadSlot::Free`), its model released and cleared. r3 is 96 bytes before the loads. |
| `sub_820D6C98` | `CarPartsLoads::~CarPartsLoads` | Overridden | The 216 part models destroyed, the last first. |
| `sub_820D8810` | `Wheels::Reset` | Overridden | +24 = 0, +3268 = [0x826B2B20] (read live), `WheelsRecord::Reset` on +28, `sub_820D8760` on the loads at +192. |
| `sub_820D65F8` | `Pool4Object::Reset` | Overridden | +24 = 0, `Pool4Record::Reset` on +28, `LoadSlot::Reset` on +80, the part model at +112 released and cleared, +576 = [0x826B2B20] (read live). |
| `sub_820D66D0` | `Pool4Object::Release` | Overridden | Its slot freed, its model released, then `Pool4Object::Reset`. |
| `sub_820D8B30` | `Wheels::Release` | Overridden | The eight load slots of its loads freed, then `Wheels::Reset`. |
| `sub_820D6710` | `Pool4Object::SetRecord` | Overridden | memcpy of the 52-byte record at r4 into +28. |
| `sub_820D38C8` | `CarModel::IsLoaded` | Overridden | 0 while either of the two loads at +3952 is loading (state 2); else whether its own load's (+3728) state isn't 2. |
| `sub_820D66B8` | `Pool4Object::IsLoaded` | Overridden | Whether its load's state (+100) isn't 2. |
| `sub_8257C838` | `XPR::Count` | Overridden | +20, or 0 without a header (+16 = 0). |
| `sub_820C3A50` | `ScenePools::MakeA` | Overridden | The 140-byte first set at [0x826B2B20], +4 = 0. |
| `sub_820C3DE8` | `ScenePools::CreateA` | Overridden | The first set's counts from r4's sizes, the deferred releases' records, then each pool's objects in pages of their own, made on the pool's list with their index. |
| `sub_820C4298` | `ScenePools::ReleaseA` | Overridden | Pool r4's object r5 released as its class does, its +16 = 0. |
| `sub_820CE5C0` | `NameMatches` | Overridden | Same length, same letters ignoring case; '*' on either side matches any. |
| `sub_820D0710` | `AllocPages` | Overridden | [r3] = VirtualAlloc(0, r4, MEM_COMMIT, PAGE_READWRITE). |
| `sub_820D0768` | `XPR::FindByName` | Overridden | The first record whose name matches r4 (`NameMatches`), or -1. |
| `sub_820D1EB8` | `PartModel::WalkMaterials` | Overridden | Each shape's materials looked up; nothing kept. |
| `sub_820D37F8` | `CarModelLoads::Reset` | Overridden | Its slots reset, node values freed, XPRs released, providers reset, the decals' and sheets' words cleared. |
| `sub_820D4228` | `CarModel::SelectedTexture` | Overridden | The body XPR's texture of the record's name choice (+7232 + 4 x [+3708]), or 0. |
| `sub_820D43F0` | `CarModel::~CarModel` | Overridden | Released, its loads destroyed, off its list. |
| `sub_820D5538` | `CarModel::CarModel` | Overridden | Pool 0: node, vtable 0x82004F74, record and loads made, the matrices' and points' w = 1, then `CarModel::Reset`. |
| `sub_820D5630` | `CarModel::DeletingDestructor` | Overridden | The destructor, then deleted with r4 bit 0. |
| `sub_820D5C70` | `Cockpit::ApplyPalettes` | Overridden | On its six arrived parts. |
| `sub_820D5EE0` | `Cockpit::Release` | Overridden | Its buffers freed and slots reset, XPRs and providers released, record and anchor reset. |
| `sub_820D5FD0` | `Cockpit::SetPaints` | Overridden | On its six arrived parts (r4 to r9). |
| `sub_820D6048` | `Cockpit::Cockpit` | Overridden | Pool 2: node, vtable 0x82005000, loads made, its record, anchor and slots reset. |
| `sub_820D6178` | `Cockpit::~Cockpit` | Overridden | Released, its loads destroyed, off its list. |
| `sub_820D6448` | `Cockpit::DeletingDestructor` | Overridden | The destructor, then deleted with r4 bit 0. |
| `sub_820D6720` | `Pool4Object::Pool4Object` | Overridden | Pool 4: node, vtable 0x82005044, its part model made, then `Pool4Object::Reset`. |
| `sub_820D6780` | `Pool4Object::~Pool4Object` | Overridden | Its slot freed, model released, reset, part destroyed, off its list. |
| `sub_820D6870` | `Pool4Object::DeletingDestructor` | Overridden | The destructor, then deleted with r4 bit 0. |
| `sub_820D69F8` | `CarParts::SlotOf` | Overridden | A set a part kind's slot from r5 (and r6 for kinds 1, 8, 9); above 15 r3 as it is. |
| `sub_820D6AC0` | `CarParts::Part` | Overridden | The arrived part model of kind r4, or 0. |
| `sub_820D6B68` | `CarParts::WalkMaterials` | Overridden | `sub_820D1EB8` on each arrived part (216, or 187 outside set a). |
| `sub_820D6BD0` | `CarParts::ApplyPalettes` | Overridden | `PartModel::ApplyPalette` on each arrived part. |
| `sub_820D6CE8` | `CarParts::~CarParts` | Overridden | Released, its loads destroyed, off its list. |
| `sub_820D6F08` | `CarParts::IsLoaded` | Overridden | Set a: none of 216 loading; set b: of the first 17; else 0. |
| `sub_820D7038` | `CarParts::SetPaints` | Overridden | `PartModel::SetPaint` (r4 to r9) on each arrived part. |
| `sub_820D70D8` | `CarParts::CarParts` | Overridden | Pool 1: node, vtable 0x82005074, loads made, the 216 parts reset, the record's defaults, +106000 = [0x826B2B20]. |
| `sub_820D7170` | `CarParts::DeletingDestructor` | Overridden | The destructor, then deleted with r4 bit 0. |
| `sub_820D7228` | `Interior::OnPartLoaded` | Overridden | `Archive::Load` callback (r3 the request, r6 the interior): the matching slot's part loaded, its buffer freed, state 3. |
| `sub_820D72A8` | `Interior::Release` | Overridden | Its parts released; set a gives back the three accessories, set b the record's one. |
| `sub_820D7340` | `Interior::ApplyPalettes` | Overridden | On its six arrived parts. |
| `sub_820D7388` | `Interior::~Interior` | Overridden | Released, its parts destroyed, off its list. |
| `sub_820D7440` | `Interior::IsLoaded` | Overridden | Sets a and b: none of its parts loading; and the accessories all loaded. |
| `sub_820D74F0` | `Interior::SetPaints` | Overridden | On its six arrived parts (r4 to r9). |
| `sub_820D7568` | `Interior::Interior` | Overridden | Pool 3: node, vtable 0x8200507C, six parts made and reset, record's defaults, +3092 = [0x826B2B20]. |
| `sub_820D7610` | `Interior::DeletingDestructor` | Overridden | The destructor, then deleted with r4 bit 0. |
| `sub_820D7760` | `TrafficCar::Reset` | Overridden | +7392 = [0x826B2B20], record reset, slots reset, XPRs and providers released, the eight release ids cleared, parts reset. |
| `sub_820D7840` | `TrafficCar::Release` | Overridden | Its eight deferred releases handed back (`sub_820C3D60`), node file freed, then `TrafficCar::Reset`. |
| `sub_820D78A8` | `TrafficCar::ApplyPalettes` | Overridden | On its six arrived parts. |
| `sub_820D7B40` | `TrafficCar::~TrafficCar` | Overridden | Released, its loads destroyed, off its list. |
| `sub_820D85C0` | `TrafficCar::TrafficCar` | Overridden | Pool 6: node, vtable 0x82005094, record and loads made, w = 1 on its points and matrices, then `TrafficCar::Reset`. |
| `sub_820D8670` | `TrafficCar::DeletingDestructor` | Overridden | The destructor, then deleted with r4 bit 0. |
| `sub_820D8760` | `WheelsLoads::Reset` | Overridden | For both sides: slots reset, models released and cleared, XPR released, provider reset. |
| `sub_820D8D80` | `Wheels::~Wheels` | Overridden | Released, its loads destroyed, off its list. |
| `sub_820D9238` | `Wheels::Wheels` | Overridden | Pool 5: node, vtable 0x820050E0, two records reset, loads made, then `Wheels::Reset`. |
| `sub_820D92B0` | `Wheels::DeletingDestructor` | Overridden | The destructor, then deleted with r4 bit 0. |
| `sub_820F0668` | `Accessories::AllLoaded` | Overridden | Each entry there has its accessory's +1048 set. |
| `sub_82579600` | `PoolNode::PoolNode` | Overridden | r4 the list: vtable 0x82069A90, appended. |
| `sub_82579678` | `PoolNode::~PoolNode` | Overridden | Taken off its list when on one. |
| `sub_8257C858` | `XPR::RecordName` | Overridden | Record r4's name (16-byte records, +12), or 0 past the count. |
| `sub_820D0090` | `ModelPoint::Find` | Overridden | r3 a point record, r4 a part model: the record cleared; with a skeleton (+408), it posed and the node named at the record's +160 found: the record's matrix the node's, its position x 0.1, times the identity turned -pi/2 about y; +144 the position, +80 the inverse, +224 the node. 1 when found. 368-byte frame as the original's. |
| `sub_820D3B38` | `CarModel::Reset` | Overridden | +7256 = [0x826B2B20], the car record and loads reset; the tires' and seats' matrices the identity (memcpy from one built at +96 of its 304-byte frame), their positions (0, 0, 0, 1); the six name lookups -1; +7200 = 0, the anchor (0, 0, 0, 1). |
| `sub_820D61D0` | `Cockpit::OnFileLoaded` | Overridden | `Archive::Load` callback (r3 the request, r4 the buffer, r6 the cockpit): a part built, a body XPR made and set in its provider, or the node file bound and posed, then the last "acce_null" node's matrix (+3472) and the anchor (+3488) from its position x 0.1, turned. 256-byte frame as the original's. |
| `sub_820D80E0` | `TrafficCar::OnFileLoaded` | Overridden | `Archive::Load` callback (r3 the request, r6 the car): "<name>_ex" printed in its frame; entry 0 the body XPR; `sub_820ED308` given the four release words and the part order by value (r7 to r10 and the frame's +80, +88); +7056 the "<name>_ex" record; entry 1 the nodes, the four tires' matrices (+7136); their positions (+7072) x 0.1, turned, w 0; entries 2 to 7 the six parts; the buffer freed, state 3. 1,344-byte frame as the original's. |
| `sub_820D5DB0` | `Cockpit::BindTextures` | Overridden | 0 while any of its files is loading; else the interior texture ("<name>_inte_on", or "<name>_inte_on_0<n>" with the record's +20) for car blocks below 18 into +3504 and each part's +452, each part's provider the cockpit's; 1. Its 1,168-byte frame holds the name. |
| `sub_820D79E8` | `TrafficCar::BindTextures` | Overridden | 0 while its file is loading; else each part's provider the car's and `sub_820CE7B8`; with a variant (record +160 above 0) and a body texture, "<name>_ex_0<n>" into +7060 and each part's +460, +436 the body texture; 1. Its 1,184-byte frame holds the name. |

### `native_scene`

The scene's set-ups, on `SceneAssets` and `CarScene` (`game/scene.h`). Its updates stay recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820D0AE0` | `SceneSetUp::SceneSetUp` | Overridden | +36 and +40 cleared. |
| `sub_820D0750` | `FreePagesIn` | Overridden | The pages at [r3] freed (VirtualFree). |
| `sub_820C4E00` | `SceneAssets::SceneAssets` | Overridden | Its XPRs and records cleared, its XPR lists and part models made. |
| `sub_820C4F58` | `SceneAssets::~SceneAssets` | Overridden | Its lists, XPRs and part models destroyed, last first. |
| `sub_820C8760` | `CarScene::CarScene` | Overridden | Its assets made, its eight entries cleared, its 22 vectors' w = 1.0. |
| `sub_82579750` | `List::~List` | Overridden | sub_825795A8 on it. |
| `sub_820C4A80` | `SceneAssets::Release` | Overridden | Its load slots freed and pages released, its last part model released, then sub_820C4880. |
| `sub_820C3A90` | `ScenePools::StartTeardownA` | Overridden | The first set's +4 = 4 and +0 = 2. |
| `sub_820C3B08` | `ScenePools::DestroyA` | Overridden | Each of the first set's seven pools emptied (slot 0 with 0, VirtualFree). |
| `sub_820C3BB0` | `ScenePools::UpdateA` | Overridden | The first set's teardown after its ticks (pools emptied, pending releases freed, pages and set freed), else each pending release counted down and freed at 0. |
| `sub_820C4B80` | `CarScene::StartTeardown` | Overridden | With a scene: +0 = 4, +48 = 2, StartTeardownA, Accessories::ReleaseAll. |
| `sub_820C4C60` | `CarScene::GetTga` | Overridden | memcpy of assets +928 (20 bytes) to r4, `[r5]` = assets +948. |
| `sub_820C5768` | `ScenePools::DestroyB` | Overridden | CarScene::LoadsDone, then each of the eight pools emptied. |
| `sub_820C8708` | `CarScene::SetInteriorWord` | Overridden | Each pool 7 model's ready interior's +11616 = r4. |
| `sub_820C8EB0` | `CarScene::~CarScene` | Overridden | The eight lists destroyed (last first), the assets, the set-up record's empty destructor, operator delete with r4 bit 0. Returns r3. |
| `sub_825795A8` | `List::DeleteAll` | Overridden | Each first object's slot 0 with 1 until empty. |
| `sub_820C8808` | `CarScene::Create` | Overridden | VirtualAlloc 5,488 bytes at [0x826B2B24], CarScene::CarScene; 0x825F1804/08 = 167/270; ScenePools::MakeA and its set kept at +4992; InitLighting (+5200) and SceneAssets::Reset called as our C++, +4996..+5004 = 0; sub_820D1F78, Accessories::Create and SetScale (1/12, w 1). |
| `sub_820C4880` | `SceneAssets::Reset` | Overridden | Every load slot reset, the XPRs released and their lists emptied (slot 2), the part models released, the page words 0, in the assets' order. |
| `sub_820C88F8` | `CarScene::LoadAssets` | Overridden | The assets asked (callback OnFileLoaded, the scene as context): shared 585, 140 (model set 0 or +4996), 887, 143, 144, own 141, shared 142, 145, 105, 106; set 0: own 107, shared 108; own 128-131 (set 1: 132-135) with shared 136-139; shared 109-127; shared 97-100 (set 1: 101-104). |
| `sub_820C5088` | `CarScene::OnFileLoaded` | Overridden | r3 the request, r4 the file, r6 the scene: the slot with that request: its XPR made (XPR::Create) and listed (list slot 4), its part model loaded from the slot before (Model::Load) and brightened (`sub_820D16B0`, 1.0), or its image made (TGA::CreateImage with the file size); buffers given back, state 3. |
| `sub_820C5550` | `CarScene::LoadsDone` | Overridden | 0 while slot 0, 48, 72, 184, 388, 880, 4072 or 4560[3] is loading, or an object in use in the second set isn't done (car models: CarModel::IsReady and decals not loading; pools 1-6 their Finish; scene models +5040 clear); else 1. |
| `sub_820C82E0` | `CarScene::InitLighting` | Overridden | r3 the scene's +5200 (`CarSceneLighting`): 11 vectors of constants, three spot cones (cos 2.5 degrees inside, cos 50/40/35 outside by the C runtime's cos, 1 / their difference, the full angle), three more vectors, 0.04. |
| `sub_820D16B0` | `Model::Brighten` (probably) | Overridden | r3 a model, r4 a shape, f1 a factor: MaterialCount (group 0, unused; then group 1); each material's vertex color x, y, z times the factor when x is below 1.1, w 1.0, blend 2. |

### `native_second_set`

The scene parts' point records (`src/game/second_set.cpp`, types in `src/game/scene_points.h`): their constructors and destructors for the car body's parts, the cockpit, the interior, the lights, the traffic cars and the wheels, the scene objects' resets and the finds; the models' stream getters and the morph's run. Each group of 240-byte point records is made with `PointRecord::PointRecord`, then given its defaults (recompiled; they name the shapes, from writable tables in `.data`). The finds look each record up in a model by node (`sub_820D0090`) or shape (`sub_820CE8F0`); some then link it (`sub_820D16B0`, a distance in f1). The defaults, the searches, the models' draws and the morph's blend stay recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820DF160` | `PartsPoints::InitLeftDoor` | Overridden | 25 records, w = 1 on the four points at +6016, the left door's defaults (`sub_820DE3C8`). |
| `sub_820DF1B8` | `PartsPoints::InitRightDoor` | Overridden | The same with the right door's defaults (`sub_820DE638`). |
| `sub_820E0F48` | `PartsPoints::InitHeadlights` | Overridden | 13 records, w = 1 on the four points after them, the defaults (`sub_820DF2E8`). |
| `sub_820DFBB8` | `PartsPoints::InitMufflers` | Overridden | w = 1 on 16 points, then 5 records, the defaults (`sub_820DEE88`). |
| `sub_820E25D8` | `PartsPoints::PartsPoints` | Overridden | The car body's groups in order (front bumper 11, cooler, rear bumper 7, side skirts, rear spoiler 3, bonnet 2, the doors, both doors 23, three singles, headlights, tail lights 15, fenders 7, cabin 5, engine 2, mufflers, shadows 4), each made and given its defaults. |
| `sub_820DBE00` | `CockpitPoints::CockpitPoints` | Overridden | Its groups (3, 2, 1, 2, 1, 8 records) made and given their defaults. |
| `sub_820E4BC8` | `InteriorPoints::InteriorPoints` | Overridden | A record, then five groups (12, 22, 4, 4, 4 records after a 16-byte header) made and given their defaults. |
| `sub_820DD970` | `LightPoints::LightPoints` | Overridden | Three groups of 18 records (after a 16-byte header) made and given their defaults. |
| `sub_820DC518` | `LightPoints::Reset` | Overridden | The three groups' defaults again, +8..+40 = 0. |
| `sub_820E64D8` | `TrafficPoints::TrafficPoints` | Overridden | Body (6), headlights (7) and tail lights (12) made and given their defaults. |
| `sub_820E5470` | `TrafficPoints::Reset` | Overridden | +0 = 0, the three groups' defaults again. |
| `sub_820E8668` | `WheelPoints::InitTire` | Overridden | 6 records at +368, w = 1 on the two points after them, the tire's defaults (`sub_820E70A0`). |
| `sub_820E95A8` | `WheelPoints::InitRimA` | Overridden | 7 records at +32, two points, rim A's defaults (`sub_820E7500`). |
| `sub_820EA4D8` | `WheelPoints::InitRimB` | Overridden | The same with rim B's defaults (`sub_820E77F0`). |
| `sub_820EAF18` | `WheelPoints::InitBrakes` | Overridden | 12 records at +32, two points, the brakes' defaults (`sub_820E7B78`). |
| `sub_820EC880` | `WheelPoints::WheelPoints` | Overridden | Two tires, two of each rim, two brakes. |
| `sub_820E81B0` | `WheelPoints::Reset` | Overridden | +0..+24 = 0, each part's defaults again, then +2172, +5468, +8956, +13644 = 0. |
| `sub_820E27D8` | `PartsPoints::~PartsPoints` | Overridden | Every record destroyed (the empty destructor `sub_821611F0`), the last first. |
| `sub_820DBEC8` | `CockpitPoints::~CockpitPoints` | Overridden | The same. |
| `sub_820E4CB0` | `InteriorPoints::~InteriorPoints` | Overridden | The same. |
| `sub_820DDA08` | `LightPoints::~LightPoints` | Overridden | The same. |
| `sub_820EC8F0` | `WheelPoints::~WheelPoints` | Overridden | The same. |
| `sub_820E6570` | `TrafficPoints::~TrafficPoints` | Overridden | The same. |
| `sub_820DE2B0` | `PartsPoints::FindRearSpoiler` | Overridden | 3 records by shape; records 2 and 1 linked (5.0). |
| `sub_820DE378` | `PartsPoints::FindBonnet` | Overridden | Record 0 by node, record 1 by shape. |
| `sub_820DE430` | `PartsPoints::FindLeftDoor` | Overridden | 25 records (0 and 1 by node); records 7 to 10 linked (5.0). |
| `sub_820DE6C8` | `PartsPoints::FindRightDoor` | Overridden | 25 records (0 and 1 by node). |
| `sub_820DE7E8` | `PartsPoints::FindDoors` | Overridden | 23 records by shape; records 3 to 10 linked (5.0). |
| `sub_820DEA20` | `PartsPoints::FindTailLights` | Overridden | 15 records (0 to 7 by node); records 8 to 12 linked (5.0). |
| `sub_820DEAE8` | `PartsPoints::FindFenders` | Overridden | 7 records by shape; records 3 and 4 linked (5.0). |
| `sub_820DECA0` | `PartsPoints::FindCabin` | Overridden | 5 records by shape; records 0 and 1 linked (5.0). |
| `sub_820DB778` | `CockpitPoints::FindHeadlights` | Overridden | 8 records (0 to 3 by node); records 5 and 6 linked (1.0). |
| `sub_820E2E60` | `InteriorPoints::FindMeters` | Overridden | The group's 22 records (0 to 6 by node). |
| `sub_820E3070` | `InteriorPoints::FindSeats` | Overridden | The group's 4 records (0 and 1 by node). |
| `sub_820DC468` | `LightPoints::FindGroup` | Overridden | The group's 18 records each by shape, then linked (1.0). |
| `sub_820DC570` | `LightPoints::Find` | Overridden | `LightPoints::FindGroup` on each of the three groups. |
| `sub_820E5128` | `TrafficPoints::FindBody` | Overridden | The 6 records by shape in the models r7, r4, r6, r6, r4, r5. |
| `sub_820E5328` | `TrafficPoints::FindHeadlights` | Overridden | 7 records (0 to 3 by node); record 5 linked (3.0). |
| `sub_820E53F8` | `TrafficPoints::FindTailLights` | Overridden | 12 records (0 to 7 by node); records 9 and 10 linked (3.0). |
| `sub_820E00B8` | `SceneParts::Reset` | Overridden | `sub_820D31A0` on +108, the parts' defaults (`sub_820DFC98`) on +176, its words cleared, +37284 = [0x826B2B24] (read live), memset of 68 at +32. |
| `sub_820DBA90` | `SceneCockpit::Reset` | Overridden | Its words cleared, +4316 = [0x826B2B24] (read live), `sub_820D3100` on +36, the cockpit's defaults (`sub_820DB880`) on +192, +4272 = the address of +36. |
| `sub_820E3310` | `SceneInterior::Reset` | Overridden | Its words cleared, `sub_820D3488` on +40, the interior's defaults (`sub_820E31A0`) on +160, +11668 = [0x826B2B24] (read live). |
| `sub_820DC6B0` | `SceneLights::Reset` | Overridden | Its words cleared, `Pool4Record::Reset` on +32, `LightPoints::Reset` on +96, +13160 = [0x826B2B24] (read live); the points' and each group's first word = the address of +32. |
| `sub_820E5520` | `SceneTraffic::Reset` | Overridden | `sub_820D0848` on +32, `TrafficPoints::Reset` on +3728, +9760..+9792 = 0. |
| `sub_820E8490` | `SceneWheels::Reset` | Overridden | Its words cleared, +16784 = [0x826B2B24] (read live), `WheelsRecord::Reset` on +32, `WheelPoints::Reset` on +192. |
| `sub_820D9DD0` | `SceneModelBlock::SceneModelBlock` | Overridden | w = 1 on its 38 points. |
| `sub_820D0030` | `PointRecord::PointRecord` | Overridden | w = 1 on its nine points, then `PointRecord::Clear` (`sub_820CE7C8`). |
| `sub_8257A610` | `Morph::Run` | Overridden | r4's +8 and +12 = r5 and r6, then Morph::Blend. |
| `sub_820CE698` | `PointRecord::SetNode` | Overridden | r4's name to +160. |
| `sub_820CE6C0` | `PointRecord::SetShape` | Overridden | r4's name to +192. |
| `sub_8257A360` | `Model::StreamData` | Overridden | The mesh r4's +388. |
| `sub_8257A378` | `Model::StreamSize` | Overridden | +268. |
| `sub_8257A390` | `Model::StreamData2` | Overridden | +392. |
| `sub_8257A3A8` | `Model::StreamSize2` | Overridden | +284. |

### `native_load_poll`

The records and paints set as loads finish, the car model's ready check (`src/game/load_poll.cpp`, on the types in `src/game/scene_loads.h` and `src/game/scene_points.h`). The polls and the paints' own functions stay recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820D8B88` | `Wheels::SetRecord` | Overridden | memcpy of the 156-byte record into +28. |
| `sub_820D8B98` | `Wheels::SetCaliperTexture` | Overridden | The record's caliper texture (+116) on the two calipers (+2336, +2800). |
| `sub_820DC7E8` | `SceneLights::SetRecord` | Overridden | memcpy of the 52-byte record into +32, then `Pool4Object::SetRecord`. |
| `sub_820DC838` | `SceneLights::ApplyRecord` | Overridden | +104..+136 = 0, `SetRecord`, the record's texture on the model at +13152. |
| `sub_820E04B0` | `SceneParts::ApplyPaint` | Overridden | `sub_820D7038([+104], the paints)`. |
| `sub_820E3E18` | `SceneInterior::ApplyPaint` | Overridden | `sub_820D74F0([+36], the paints)`. |
| `sub_820DBDA8` | `SceneCockpit::ApplyPaint` | Overridden | `sub_820D5FD0([+32])`, then `SceneInterior::ApplyPaint([+28])`, the paints passed on. |
| `sub_820E5DC0` | `SceneTraffic::ApplyPaint` | Overridden | `TrafficCar::SetPaint([+9760], the paints)`. |
| `sub_820D32A0` | `GaugeTableEntry` | Overridden | Replaces `sub_820D32A0` (unchanged). |
| `sub_820D3CE8` | `CarModel::IsReady` | Overridden | IsLoaded for set a or b ([+7256] + 8), else 0. |
| `sub_820D6F88` | `CarParts::SetVinylTextures` | Overridden | Each part model (216 in set a, 187 in set b but 7, 9, 14): +48 = the car model's +4048, `Model::SetVinylTextures` with its sheet. |
| `sub_820D7AC8` | `TrafficCar::SetPaint` | Overridden | `PartModel::SetPaint` on each of the six parts (+4256) whose slot (+4124) is 3. |
| `sub_820D8EA8` | `Wheels::ApplyPaint` | Overridden | `PartModel::SetPaintBody` on the tires (+240 with paints 1, 0, 2; +704 with 4, 3, 5) and the rims or brakes (+1216 with 0, 1, 2; +1680 with 3, 4, 5). |
| `sub_820D9830` | `SceneModel::ApplyPaint` | Overridden | Once ready, the record's three colors (+64, +80, +96, in r4 to r9): a traffic body's, or the parts', interior's and (after `CarModel::SetVinylTextures`) cockpit's. |
| `sub_820D9918` | `SceneModel::ApplyWheelPaint` | Overridden | Once ready, not traffic, with the wheels record's +4 set and wheels: the record's six wheel colors (+112 to +207) on the first set's wheels. |
| `sub_820D99D8` | `SceneModel::ApplyLightKit` | Overridden | Once ready, not traffic, with a light kit: `SceneLights::ApplyRecord(+5084, +4224)`. |
| `sub_820D9B68` | `SceneModel::ApplyPalettes` | Overridden | The first set's palettes: a traffic body's, or a car's parts', interior's and cockpit's; then `Wheels::ApplyPalette`. |
| `sub_820D9FE0` | `SceneModel::PollLoad` | Overridden | 0 with +5028 or +5040 set. Traffic (kind 3): the body (+5092, unless +5096) and then the wheels' +16780 = its tire positions; cars: the car model (IsReady and its decals' state 3), parts, interior, cockpit, lights; then the wheels (+5100, unless +5104); 0 at the first not finished. With every part's flag set (+5052, +5064, +5072, +5056, +5080 in a race, +5104, +5088) +5036 = 1; the first time it isn't, every flag set and the palettes, wheel points, parts' vinyl textures, paint, light record and wheel paint applied. 1. |
| `sub_820DBC68` | `SceneCockpit::Finish` | Overridden | Once `Cockpit::BindTextures([+32])`: the interior's +11664 = the body's +3504 and `SceneInterior::Finish`; then +4312 = 1, the body's six part models, `CockpitPoints::Find`. |
| `sub_820DD6D8` | `SceneLights::Finish` | Overridden | Once `Pool4Object::IsLoaded([+28])`: +13156 = 1, +13152 its model, the record's texture, the model's +48 = the car scene's +364, `LightPoints::Find`. |
| `sub_820DF018` | `SceneParts::SetSelectedTexture` | Overridden | Each part model present: +452 = `CarModel::SelectedTexture`. |
| `sub_820E0188` | `SceneParts::Build` | Overridden | +32 + 4k = `CarParts::Part([+104], k, ...)` for the 17 kinds by the record's choices (kind 4 none for choice 13), `PartsPoints::Reset`, the points' links (+37252 to +37268), `PartsPoints::Find`, `CarParts::WalkMaterials`, `SceneParts::SetSelectedTexture`. With `--unlock_cut_cars`, a cut car's words go through `CutCars_PartWord` first (a variant with no model becomes stock). |
| `sub_820E2A30` | `SceneParts::Finish` | Overridden | 1 once +100; else +100 = `CarParts::IsLoaded([+104])` and, loaded with the scene's +4 0 or 1, `SceneParts::Build`. |
| `sub_820E2C08` | `InteriorDials::SetBlock` | Overridden | +4 the block, +2896 its record (`sub_820D3370`), +8 the car scene's +1132 or +1064 by `sub_820D3280`, `sub_820D3248`. |
| `sub_820E2EB0` | `InteriorMeters::SetGauge` | Overridden | Gauges 0-6 (others the original): the provider at +5296, the texture (3 at most in a race) on its point record's model and shape (records 7, 8, 11, 12, 15, 16, 17), +5328 the table entry. |
| `sub_820E3500` | `SceneInterior::SetGauges` | Overridden | Each of seven gauge choices (record +8, 12 bytes) enabled, but the second on block 5: `InteriorMeters::SetGauge` with the car scene's +4816 + 20 x image. |
| `sub_820E3D08` | `SceneInterior::Finish` | Overridden | Once `Interior::IsLoaded([+36])`: its six part models (+11632) given +32 and the cockpit's texture (+11664) or the selected one, `InteriorDials::SetBlock`, the meters' block and provider, the links (+11600 to +11608), `InteriorPoints::Find`, `SceneInterior::SetGauges`, +11660 = 1. |
| `sub_820E5658` | `SceneTraffic::Finish` | Overridden | Once `TrafficCar::BindTextures([+9760])`: its skeleton, six part models and second texture (+5184, +5188) linked, `TrafficPoints::Find`; +9792 never set. |
| `sub_820E6F10` | `SceneWheels::Finish` | Overridden | Once `Wheels::BindTextures([+28])`: +16768 = 1. |
| `sub_820E84F0` | `SceneWheels::SetUpPoints` | Overridden | Once: the points' links (+192: the car model, or the traffic record and tire positions; the record; the tire, rim and caliper models), `WheelPoints::SetUp`, `Wheels::SetRecord`, `Wheels::SetCaliperTexture`, +16772 = 1. |
| `sub_820E85E8` | `SceneWheels::ApplyPaint` | Overridden | Six paints (r4 to r10, then the caller's stack +88 to +127) on `[+28]`. |
| `sub_820D8F68` | `Wheels::ApplyPalette` | Overridden | `PartModel::ApplyPalette` on the six models, then `SetMaterials` with flags 3 and 4 (material +80, +84 = the record's two floats for the end) on the tires and rims or brakes, categories 1 and 2, front then rear. |
| `sub_820D9300` | `Wheels::BindTextures` | Overridden | 0 while the calipers' second slot is loading; else the six models' texture providers (tires and calipers the car scene's, rims or brakes the wheels' own lists), the record's tire textures on the tires, then `PartModel::SetMaterials` on both tires with only flag 4 (material +84 = 0.0). 1. |

### `native_car_makers`

The garage cars' resets.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82110370` | `GarageCar::Reset` | Overridden | Its fields set and its calls made, in the original's order. |
| `sub_825BF2C8` | `GarageCars::StaticInit` | Overridden | Its fields set and its calls made, in the original's order. |
| `sub_820D06C0` | `CarRecord::ResetBytes` | Overridden | Its fields set and its calls made, in the original's order. |
| `sub_82158AD0` | `CarModels::BlockOf` | Overridden | r3 a car id: its model block (a 71-entry table: ids 1-71), 0 out of range. |
| `sub_82158B04` |  | Overridden | `CarModels::BlockOf`'s case for id 1 (a function of its own): 1. |
| `sub_82158C70` | `SceneModelRecord::SetPaint` | Overridden | r3 a record, r4 a car, r5 the paint pick (-1 the car's, -2 its custom color): the paint's three colors (traffic: the pick only), then the wheels' colors. |
| `sub_821590E0` | `CarRecord::SetBytes` | Overridden | r3 a car record, r4 the car's options (+1568): the part order reset, then set from the option bytes; +3680 the first byte. |
| `sub_821591C8` | `SceneModelRecord::SetChoice` | Overridden | r3 out, r4:r5 a 12-byte {a, b, c} in two doublewords: none for c 0, else 1, c - 1, 3a - 3 + a step. |
| `sub_82159260` | `SceneModelRecord::SetWheels` | Overridden | r3 a record, r4 a car: the wheels' record (wheel models, calipers, each tire's rim, width mm and aspect %); r3 the car's block 2. |
| `sub_82176C90` | `GarageStage::FitCar` | Overridden | r3 the holder, r4 a car: a car data built in the frame, then the stage's car sizes (+6096 to +6204) from it. |
| `sub_82176E48` | `GarageStage::ReapplyRecord` | Overridden | The stage's scene model's paint, wheel paint, record and light kit applied again, its decals reloaded. |
| `sub_82176EB0` | `GarageStage::ReapplyRecordNoDecals` | Overridden | As `sub_82176E48` without the decals. |
| `sub_82177AB0` | `CarData::FromGarageCar` | Overridden | r4 a garage car, r5 a car data: a car built in the frame from it (Init, 1,880 bytes, Refresh), added as a racer, the car data set up from it. |
| `sub_8217D768` | `GarageStage::ReloadModel` | Overridden | r3 the holder, r4 a model block or -1: counts frames; from the fourth, once the model has loaded, releases it and sets up a new one for the block (1), else 0. |
| `sub_8217DB48` | `GarageStage::CopyRecord` | Overridden | r3 the stage's holder, r4 a record: `SceneModelRecord::Copy` onto the stage's scene model's record. |
| `sub_8217DC40` | `GarageStage::SetCar` | Overridden | r3 the holder, r4 a car, r5 the paint pick: the scene model's record from the car, copied, the stage fitted, the record re-applied. |
| `sub_8217DCB0` | `GarageStage::SetCarClass` | Overridden | As `SetCar` without the fit: the record's +3768 = 1 for a pick of 1, 2 or 4; re-applied without decals. |
| `sub_82180B40` | `GarageStage::ShowCarById` | Overridden | r3 the paint pick: the dealer's shown car built in the frame and set on the stage (`SetCar`). |
| `sub_82180BE0` | `GarageStage::ShowCarByIdWithClass` | Overridden | As `sub_82180B40` with `SetCarClass`. |
| `sub_8219D230` | `GarageScreen::ShowBusyMarker` | Overridden | Movie 6's named animations 86, 87 finished, 86 and 85 played, 85 looped. |
| `sub_8219D2D0` | `GarageScreen::HideBusyMarker` | Overridden | Movie 6's 86, 87, 85 finished, 87 played. |
| `sub_8219D350` |  | Overridden | As `sub_8219D2D0`, then 87 finished. |
| `sub_821DD738` | `TuningScreen::SetUpCarData` | Overridden | r3 the tuning screen: the selected garage car (the save's garage list walked) into the screen's car data. |
| `sub_82159880` | `SceneModelRecord::FromCar` | Overridden | r3 a scene model record, r4 a car, r5 the paint pick: the record reset; its kind (2 players, flags 0x81; 1 other cars, 0x2; 3 traffic) and model block; wheels and paint; for players the cockpit (from the aero levels), light kits, five interior choices and accessory; for cars the parts (engine stage and its class, the aero levels, or a body kit's entry from the table at 0x82009318 by model block, with the kit's flags from `AeroParts::Get82`), the 46 decals into the record's layers; the class flag (car +4 of 1, 2 or 4); for cars the pool 4 record from the car's three slots and each tire grade's class; last `CarRecord::SetBytes` (r3). The body kit table has entries for blocks 0-17 only; with `--unlock_cut_cars` the cut cars (blocks 19-22) get no kit. |
| `sub_8219F8A0` | `RivalListScreen::Update` | Overridden | The rival list screen's update (through its vtable; the game names the screen `TXR_MenuRivalList`): the transition machine `[0x826C7EE4]` runs its transition (one of 21, given the machine's +24; done: the queued one next, or the level settles), none running: movie 6 runs unless leaving (level 4). Then with the screen's `[0x826C7EF0]` +0x3265C set: the stand's busy marker shown or hidden by `GarageStage::IsBusy`, `GarageStage::ReloadModel` until it answers, then the selected entry's car (+0x2C784 + 52 x +0x32664, its +48 to `Car::FromBuild`) built in the frame and set on the stand (`SetCar`, `Command` 54), and once shown `GarageStage::Step`; without it, a shown marker hidden (`sub_8219D350`). |

### `native_texture_compression`

The blitter's constructor and the codec's destructor.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_8235F798` | `Blitter::Blitter` | Overridden | Its fields set and its calls made, in the original's order. |
| `sub_823D6F20` | `ImageCodec::~ImageCodec` | Overridden | Its fields set and its calls made, in the original's order. |

### `native_save_interface`

The save interface's queries (`src/game/save_interface.cpp`, types in `src/game/save_interface.h`). The content calls stay recompiled. `SaveGame::Write` (`sub_8228CEE8`) is here too, called from autosave's override.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820949C8` | `App::SaveDevices` | Overridden | [+8]'s slot 10. |
| `sub_820949E0` | `App::Users` | Overridden | [+8]'s slot 9. |
| `sub_82099E00` | `Users::SignedIn` | Overridden | The user r4's controller when signed in, else -1. |
| `sub_820A5970` | `SaveSlot::RequestDevice` | Overridden | The slot's +960 = 1. |
| `sub_820A59A0` | `SaveSlot::FreeBytes` | Overridden | The doubleword at +40. |
| `sub_820A59D0` | `SaveSlot::SaveAt` | Overridden | r5's save. |
| `sub_820A5A28` | `SaveSlot::Pending` | Overridden | The six requests' sum. |
| `sub_820A57A0` | `SaveDevices::SetRootName` | Overridden | r4's name to +16. |
| `sub_82112988` | `PlayTime::Update` | Overridden | sub_82110928 with its frame and r3 + 48. |
| `sub_820A07C0` | `SaveInterface::UserCount` | Overridden | The users' slot 1. |
| `sub_820A0808` | `SaveInterface::UserAt` | Overridden | The users' slot 2. |
| `sub_8228CB68` | `SaveSlots::OfController` | Overridden | The first user the controller is, or the count. |
| `sub_820A5988` | `SaveSlot::Device` | Overridden | +36. |
| `sub_820A59B8` | `SaveSlot::SaveCount` | Overridden | +984. |
| `sub_820A5A10` | `SaveSlot::State` | Overridden | +988. |
| `sub_820A03F0` | `SaveInterface::RequestDevice` | Overridden | The save devices' slot 1. |
| `sub_820A04B0` | `SaveInterface::SaveCount` | Overridden | Slot 4. |
| `sub_820A0508` | `SaveInterface::FreeBytes` | Overridden | Slot 3, its low word (the 64-bit answer was passed on whole before). |
| `sub_820A0560` | `SaveInterface::Pending` | Overridden | Slot 8. |
| `sub_820A05B8` | `SaveInterface::Device` | Overridden | Slot 2. |
| `sub_820A0610` | `SaveInterface::SaveAt` | Overridden | Slot 5. |
| `sub_8236FD60` | `word +92` | Overridden | The word at +92. |
| `sub_82473DE8` | `word +216` | Overridden | The word at +216 (a Users' count). |
| `sub_820A01A0` | `SaveInterface::Init` | Overridden | r3 (the app's interface) into 0x826AD970; the save devices' root name set to "TXR360". |
| `sub_820A01F0` | `SaveInterface::Clear` | Overridden | 0x826AD970 = 0. |
| `sub_820A0200` | `SaveInterface::SlotState` | Overridden | Slot 7 (the slot's state); past 9, 0. |
| `sub_820A02E0` | `SaveInterface::Failure` | Overridden | Slot 11 (the slot's failure); past 5, 0. |
| `sub_820A0398` | `SaveInterface::AcknowledgeFailure` | Overridden | Slot 12. |
| `sub_820A0448` | `SaveInterface::SaveFlag` | Overridden | Slot 6 (r4 an enumerated save). |
| `sub_820A0678` | `SaveInterface::Save` | Overridden | Slot 15 (RequestSave), the arguments shifted one register, the thumbnail's size on the stack (+84 of its 160-byte frame). |
| `sub_820A06F8` | `SaveInterface::Load` | Overridden | Slot 16 (RequestLoad). |
| `sub_820A0768` | `SaveInterface::Delete` | Overridden | Slot 17 (RequestDelete). |
| `sub_820A4788` | `SaveSlot::AllocBuffers` | Overridden | The saves' (r4 x 308 bytes) and their flags' arrays, operator new[]. |
| `sub_820A4A28` | `SaveDevices::OnEvent` | Overridden | On event 1, its tick handler and listener removed from the run loop (slots 4 and 3). |
| `sub_820A4A98` | `SaveSlot::WaitForUser` | Overridden | State 0: 3 once the slot's user is 0 to 3. |
| `sub_820A4AB8` | `SaveSlot::Failed` | Overridden | State 2: until the failure is acknowledged. |
| `sub_820A4E28` | `SaveSlot::WaitCloseItem` | Overridden | XGetOverlappedResult on +100: 1 done, 0 pending, else -8. |
| `sub_820A5088` | `SaveSlot::WaitWrite` | Overridden | GetOverlappedResult on the file, then GetLastError: 1, 0 pending, -10 disk full, else -9. |
| `sub_820A5218` | `SaveSlot::WaitRead` | Overridden | As WaitWrite, else -11. |
| `sub_820A5290` | `SaveSlot::WaitClose` | Overridden | The content's close waited on; done or failed, the file's handle and event closed; 1, 0, -8. |
| `sub_820A53B0` | `SaveSlot::WaitThumbnail` | Overridden | The same on +136, else -9. |
| `sub_820A54B0` | `SaveSlot::WaitDelete` | Overridden | The same on +136, else -12. |
| `sub_820A5500` | `SaveSlot::RequestSave` | Overridden | When the slot is ready: the names, data and thumbnail copied in, the save's request raised; 1, else 0. |
| `sub_820A5608` | `SaveSlot::RequestLoad` | Overridden | As RequestSave, with no thumbnail and the load's request. |
| `sub_820A5708` | `SaveSlot::RequestDelete` | Overridden | As RequestSave with the names only and the delete's request. |
| `sub_820A5810` | `SlotArray::Reset` | Overridden | The slots freed (their vector deleting destructor, or operator delete[] of an empty header), the word cleared. |
| `sub_820A5908` | `SaveDevices::Destroy` | Overridden | The listener closed, the slots freed, the vtable stepped down. |
| `sub_820A59F0` | `SaveDevices::SaveFlag` | Overridden | The slot's flag for r5's save (1 when it couldn't be opened). |
| `sub_820A5A70` | `SaveDevices::Failure` | Overridden | The slot's +992. |
| `sub_820A5A88` | `SaveDevices::AcknowledgeFailure` | Overridden | The slot's +980 = 1. |
| `sub_820A5AA0` | `SaveSlot::WaitForDevice` | Overridden | State 1: the device selector on request, else 3 once there's a device. |
| `sub_820A5B00` | `SaveSlot::Ready` | Overridden | State 3: the first request raised starts (selector, enumeration, save, load, delete). |
| `sub_820A5BE8` | `SaveSlot::EnumerateStep` | Overridden | State 5: the enumeration and its wait (`sub_820A4BF0`, `sub_820A4CA8`). |
| `sub_820A5CB0` | `SaveSlot::CheckStep` | Overridden | State 6: each save opened and closed again (`sub_820A4D38`, `sub_820A4DB8`), its flag cleared when it opened. |
| `sub_820A6238` | `SaveSlot::DeleteStep` | Overridden | State 9: the delete (`sub_820A5400`) and its wait. |
| `sub_820A6338` | `SaveDevices` deleting destructor | Overridden | Destroy, then operator delete with bit 0 of r4. |
| `sub_8228CA98` | `SaveBuffers::Create` | Overridden | When none: the 24-byte header and its three buffers (129,200, 1,334,880 and 36 bytes), VirtualAlloc. |
| `sub_8228CBB8` | `Users::Name` | Overridden | XUserGetName of player r3's controller into r4, 16 bytes. |
| `sub_8228CBD0` | `SaveBuffers::FreeReplayList` | Overridden | The replays' records freed (VirtualFree) and cleared. |
| `sub_8228CC28` | `Replays::Sort` | Overridden | The records sorted by number (+28) by swaps through a copy in its frame (memcpy). |
| `sub_8228CCE0` | `SaveBuffers::Destroy` | Overridden | The replays' records, the three buffers and the header freed; 0x8280F1F8 = 0. |
| `sub_8228CE78` | `SaveSlots::Device` | Overridden | r3 a player: SaveInterface::Device on their slot. |
| `sub_8228CEB0` | `SaveSlots::Pending` | Overridden | r3 a player: SaveInterface::Pending on their slot. |
| `sub_8228D138` | `GameData::Find` | Overridden | The game data's save among player r3's saves: 7, 8 when damaged, 3 not there (or no device), 4 busy. |
| `sub_8228D370` | `Replays::Load` | Overridden | Record r3's replay (the entry by its number) loaded into the replay buffer from player 0's slot. |
| `sub_8228D428` | `Replays::CheckRoom` | Overridden | 0 when player r3's device has room for a replay (1,334,880 bytes in blocks, `sub_82293660`), 2 if not, 3 no device, 4 busy. |
| `sub_8228D688` | `Replays::Count` | Overridden | Player 0's saves named `rep...` counted into r3; 7. |
| `sub_8228D760` | `Replays::BuildList` | Overridden | The replays' records and entries made again (with an empty first one when r3 and under 99), each save read (ReadEntry, recompiled), the records sorted; 7. |
| `sub_8228D918` | `Replays::SaveNew` | Overridden | The record being saved numbered with the first free number, then Replays::Save (recompiled). |
| `sub_8228D988` | `Replays::SaveAs` | Overridden | The record being saved numbered r3, then Replays::Save. |
| `sub_8228D9A8` | `Replays::Delete` | Overridden | The replay numbered r3 deleted from player 0's slot; 1, or 0 when not listed. |
| `sub_8228DA28` | `Replays::SaveFlag` | Overridden | SaveInterface::SaveFlag on player 0's slot with record r3's number. |
| `sub_820A6388` | `SaveDevices::SaveDevices` | Overridden | Its update and event handler added to the run loop (member delegates in its 176-byte frame; the run loop clones them), the storage devices' listener (XNotifyCreateListener), the four slots and their buffers, the state handlers, the root name's default. |
| `sub_8228D228` | `Replays::Save` | Overridden | r3 a record, r4 the data: the file name (sprintf, the time capped at 59:59.999) and display name (swprintf) built in its 480-byte frame, then SaveInterface::Save on player 0's slot (1,334,880 bytes, no thumbnail). |
| `sub_8228D4C8` | `Replays::ReadEntry` | Overridden | r3 an enumerated save, r4 a record, r5 a list entry: when player 0's save is a replay (`rep...`), its twelve numbers read from the file name (sscanf into its 240-byte frame, seven pointers on the stack) into the record, the names into the entry; 6, or 5 not a replay, 3 no device, 4 busy. |

### `native_std_list`

The C++ library's list of pointers (a list: +4 its head node, +8 its size; a node: next, previous, value). operator new and delete stay recompiled; the error paths run the recompiled functions.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820993A8` | `PtrList::AllocateNodes` | Overridden | r3 the count: count x 12 bytes from operator new (`sub_8258C000`). |
| `sub_82099A40` | `PtrList::IncSize` | Overridden | r3 the list, r4 how many: the size up by that. |
| `sub_82099420` | `PtrList::PtrList` | Overridden | A head node linked to itself, the size 0. Returns the list. |
| `sub_82099AE0` | `PtrList::Insert` | Overridden | r4 the iterator to put it before, r5 the value's address: a node linked in, the size up by one. |
| `sub_82118970` | `PtrList::Erase` | Overridden | r3 where the result iterator goes, r4 the list, r5 the iterator: its node unlinked and freed (`sub_8258C868`), the size down by one; the result is at the next node. |
| `sub_82099548` | `PtrList::Remove` | Overridden | r3 the list, r4 &the value: every node holding it erased. |

### `native_std_string`

The C++ library's narrow string (28 bytes: +4 the text in place under a capacity of 16, else its block; +20 the length; +24 the capacity). operator new and delete, memcpy_s (`sub_8258C9F0`), erase (`sub_82091460`), append from a string (`sub_820A6E18`), replace (`sub_82578698`) and the wildcard search (`sub_82577FC0`) stay recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820913F0` | `std::string::_Tidy` | Overridden | r4 whether built, r5 the length kept: a block's text moved into place and the block freed; the length r5, the capacity 15. |
| `sub_82091378` | `std::allocator<char>::allocate` | Overridden | r3 bytes from operator new. |
| `sub_82091520` | `std::string::_Copy` | Overridden | r4 the capacity wanted, r5 the text kept: a new block (16n - 1, or half as much again as the old), the text copied. |
| `sub_82091608` | `std::string::_Grow` | Overridden | r4 the length wanted, r5 whether to trim: a new block, a tidy into place, or the text emptied. Returns whether the length is above 0. |
| `sub_820917E8` | `std::string::assign` | Overridden | r4 another string, r5 where in it, r6 how much. Returns the string. |
| `sub_820918D0` | `std::string::assign` | Overridden | r4 text, r5 how much. Returns the string. |
| `sub_820A6F18` | `std::string::append` | Overridden | r4 text, r5 how much. Returns the string. |
| `sub_82578268` | `std::string::string` | Overridden | Empty. |
| `sub_82091AD8` | `std::string::string` | Overridden | From r4's text. |
| `sub_82578A50` | `std::string::string` | Overridden | From r4's text, with an allocator (the one above). |
| `sub_825788C0` | `std::string::string` | Overridden | From r4's string, r5 where in it, r6 how much. |
| `sub_825781F0` | `String::Find` | Overridden | r4 the pattern, r5 and r6 where the match's position and length go, r7 where to start: the wildcard search over the text. Returns the match's address or 0. |
| `sub_82578908` | `String::ReplaceAll` | Overridden | r4 the pattern, r5 the text to put in, r6 how many matches at most (0: all). Returns the string's text. |

### `native_c_runtime`

The C runtime's small functions. The heap, the formatters, the parsers, the math kernels and the copies stay recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82091278` | `vector constructor iterator` | Overridden | r3 the first object, r4 a size, r5 how many, r6 the constructor, called on each in order. |
| `sub_820900C0` | `vector destructor iterator` | Overridden | The same with a destructor, from the last back. |
| `sub_8258F2F8` | `wcslen` | Overridden |  |
| `sub_8258D630` | `wcscmp` | Overridden | -1, 0 or 1. |
| `sub_82592128` | `__ascii_strnicmp` | Overridden | At most r5 bytes, A to Z taken as a to z: the difference of the first that differ. |
| `sub_8258F558` | `rand` | Overridden | The thread's seed (`sub_8258FF70`'s data, +20) x 214013 + 2531011; returns bits 16 to 30. |

### `native_action_mappers`

The action mappers' set-ups, resets, small setters, copies and getters (`src/game/action_mappers.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_8210AF88` | `InputClient::InputClient` | Overridden | 4 stores. |
| `sub_8210AFD8` | `InputClientList::InputClientList` | Overridden | 12 stores. |
| `sub_8210B028` | `InputClientList::Add` | Overridden | No stores; calls `sub_82582078`. |
| `sub_8210C1B0` | `ActionMapper::ResetStages` | Overridden | 150 stores; calls `sub_8210BBE8`, `sub_8210BC70`. |
| `sub_82581DE0` | `ClientNode::ClientNode` | Overridden | 3 stores. |
| `sub_82581ED0` | `ClientList::ClientList` | Overridden | 10 stores. |
| `sub_8209F360` | `ActionMappers::Configure` | Overridden | r3 the settings set (kept at 0x825F0B64): every mapper's actions 151-180 given the set's thresholds, repeat and curve (slots 2, 4, 7; the 32-byte sets at 0x825F0B68). |
| `sub_8209F568` | `ActionMappers::Init` | Overridden | r3 the input owner (0x826AA858), r4 the settings set: the input client list (0x826AA85C) and four mappers (0x826AA860, 8 bytes an entry) made, added, bound, configured. |
| `sub_8210B030` | `InputClientList::BindAll` | Overridden | r3 the list: each mapper bound to the owner's (+36) slot 9 (the input manager) and counted. Returns 1. |
| `sub_8210B268` | `ActionMapper::IndexOf` | Overridden | r4 an action id: id - 151, or 30 outside 151-180. |
| `sub_8210B29C` | `ActionMapper::IndexOf (case 0)` | Overridden | Returns 0: IndexOf's jump table's case 0, split off by the recompiler. |
| `sub_8210B398` | `ActionMapper::Bind` | Overridden | r3 the mapper, r4 the input manager: the listener (+2464) added to the player's logical pad (slot 3), that pad's values (slot 2, then the pad's slot 1) into +2880; +2884 = 1. Returns 1. |
| `sub_8210B560` | `ActionMapper::ResetAnalog` | Overridden | r3 the analog stage (mapper + 1072): each curve's slot 0, then the 30 raw values and floats cleared. |
| `sub_8210B5D0` | `ActionMapper::CurveUnsigned` | Overridden | r3 the analog stage, r4 the action, r5 its raw value: raw / 32,767 through the curve's slot 1; f1. |
| `sub_8210B628` | `ActionMapper::CurveCentered` | Overridden | As CurveUnsigned, (raw - 16,383) / 16,383.5 (the axes). |
| `sub_8210B6F0` | `ActionCurve::Apply` | Overridden | The curves' slot 1: r3 the curve (center +4, dead zone +8, maximum +12), f1 the value: -1 to 1 past the dead zone. |
| `sub_8210B7D0` | `ActionMapper::SetThreshold` | Overridden | Slot 2: r3 the mapper, r4 an id, f1 on, f2 off, r7 the suppress ticks (+1852 + 20i). Returns the place. |
| `sub_8210B9E0` | `ActionMapper::ResetWords` | Overridden | r3 the states: each repeat's slot 0, the six words cleared. |
| `sub_8210BB60` | `ActionMapper::AnalogRaw` | Overridden | Slot 14: an action's raw value (+1072), 0 for an unknown id. |
| `sub_8210BBE8` | `ActionMapper::InitCurves` | Overridden | r3 the analog stage: the 30 curves pointed at, reset, given center 0, dead zone 0, maximum 1; then ResetAnalog. |
| `sub_8210BC70` | `ActionMapper::InitRepeats` | Overridden | r3 the states: the 30 repeats pointed at, reset, given delay 20, period 10; then ResetWords. |
| `sub_8210BF28` | `ActionMapper::SetRepeat` | Overridden | Slot 4: r4 an id, r5 the delay, r6 the period. |
| `sub_8210BF68` | `ActionMapper::SetCurve` | Overridden | Slot 7: r4 an id, f1 the center, f2 the dead zone, f3 the maximum. |
| `sub_8210BFA8` | `ActionMapper::Held` | Overridden | Slot 8: an action's bit in the held word (+448). |
| `sub_8210C078` | `ActionMapper::Pressed` | Overridden | Slot 10: the pressed word (+456). |
| `sub_8210C148` | `ActionMapper::Fired` | Overridden | Slot 12: the fired word (+464). |
| `sub_8210C2B8` | `ActionMapper::ActionMapper` | Overridden | r3 the mapper (2,896 bytes), r4 the player: client type 2, the listener, the stages reset, thresholds 0.4/0.3, repeats 20/3, links (opposite stick directions), axes 24-29 centered. |
| `sub_82572AA8` | `InputProcessor::TestHeld` | Overridden | As TestPressed, InputProcessor::AllHeld (recompiled). |
| `sub_82581F30` | `ClientList::Find` | Overridden | r3 a type, r4 n: the n-th node of the type in the list at [0x82973074]. |
| `sub_82581F80` | `ClientList::Count` | Overridden | r3 the list, r4 a type, r5 a byte (count one first): the count at +12 + 4 x type. |
| `sub_82581FB0` | `ClientList::BoundCount` | Overridden | As Count, at +24. |
| `sub_82582078` | `ClientList::Add` | Overridden | r3 a node: at the end of the list at [0x82973074], its type counted. |

### `native_ai_drivers`

The ai drivers' set-ups, resets, small setters, copies and getters (`src/game/ai_drivers.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820C9488` | `CarInput::Clear` | Overridden | A car's input record cleared. |
| `sub_82139548` | `AiDriver::Reset` | Overridden | Its follow state, car state, path, skill's targets and pedals reset; its tick starts over. |
| `sub_821397E8` | `AiDriver::InitPath` | Overridden | The points' w set (the drivers' table is cleared after, by AiDrivers::Create). |
| `sub_82139838` | `AiDrivers::DestroyRings` | Overridden | Each driver's path entries destroyed, the last driver first. |
| `sub_8213B190` | `AiCorner::ClearKind` | Overridden | The corner record's kind cleared. |
| `sub_8213B1A0` | `AiPath::ClearCorners` | Overridden | No corners: the count and all 8 records cleared. |
| `sub_8213CF88` | `AiPath::ResetFor` | Overridden | The path given to its driver, by lane. |
| `sub_8213DFA0` | `AiSkill::Reset` | Overridden | The defaults (no triggers running). |
| `sub_8213E008` | `AiSkill::Clear` | Overridden | The skill reset, with no source and its triggers off. |
| `sub_82144298` | `AiDriver::ClearOthers` | Overridden | The other racers' records it keeps, and its reaction counts, cleared. |
| `sub_82144E18` | `AiDriver::ClearCarState` | Overridden | What it read of its car cleared. |
| `sub_821018B0` | `RaceTime::FromTicks` | Overridden | A tick count (30 a second) packed as a time: bit 31 the sign, then 15 bits of minutes, 6 of seconds and 10 of milliseconds. |
| `sub_821377D8` | `AiDriver::SetParams` | Overridden | The racer's AI profile (or none), its skill's source its +120. |
| `sub_821377F8` | `AiDriver::SteerToTarget` | Overridden | The look-ahead (farther the faster, past where it is along its slice), the target point there and the angles to it. Returns false without one. |
| `sub_82137980` | `AiDriver::AccumulateSteer` | Overridden | The steering request turned toward the target heading and angle, more where the car slides against the turn. |
| `sub_82137B50` | `AiDriver::LimitByCurve` | Overridden | How far the driver is toward the edge of its room on a corner's side (at one of the corner's entries): raises the fraction to it (1.0 at most). |
| `sub_82137BE8` | `AiDriver::ThrottleForSpeed` | Overridden | Brake hard well above the target speed, let off above it, ease the throttle just below it; none above the speed limit, or (before racing) facing more than a quarter turn from the target. |
| `sub_82137CC8` | `AiDriver::LimitSpeed` | Overridden | The target speed lowered to a corner point's: the scale times its factor (CornerFactor), plus what the slices before it allow (SpeedOverDistance). |
| `sub_82137E58` | `AiDriver::SetSkill` | Overridden | The skill loaded, its triggers on or off, the cruise speed from it. |
| `sub_82137FF0` | `AiDriver::Restart` | Overridden | Stopped, the path reset, in state 5 with the racers' mask. |
| `sub_82138058` | `AiDrivers::UpdateAll` | Overridden | Each racer's driver's tick (through its function), then each pair of racers compared (by the lower index's driver). |
| `sub_82138158` | `AiDriver::Of` | Overridden | The driver of a racer index (no bounds check), or null without the table. |
| `sub_82138180` | `AiDrivers::ResetAll` | Overridden | Each AI racer's driver restarted, with the mask of all of them. |
| `sub_82138250` | `AiDriver::ClearPlan` | Overridden | The state cleared; a path following branch kinds goes back to none. |
| `sub_821382F0` | `AiDriver::UpdateTrack` | Overridden | The car read against the path's next slice, the skill's triggers, and the fixed sections noted for a player's car. |
| `sub_821383D8` | `AiDriver::UpdateIdle` | Overridden | The path kept, the pedals and steering off. |
| `sub_821384F8` | `AiDriver::UpdateState` | Overridden | The state's limit on the target speed. |
| `sub_82138570` | `AiDriver::LimitSpeedBlend` | Overridden | LimitSpeed with the point's radius eased toward the corner's blend radius by the fraction (when it's past it). |
| `sub_821385C8` | `AiDriver::EaseThrottleForSteer` | Overridden | Less throttle the more it slides. |
| `sub_82138618` | `AiDriver::EaseThrottleForSlide` | Overridden | Less throttle turning hard at speed (by the drive: front, rear or four-wheel). |
| `sub_821386E0` | `AiDriver::LimitThrottle` | Overridden | The throttle within the skill's cap, and eased near the engine's rev limit. |
| `sub_821387D0` | `AiDriver::StartRace` | Overridden | Racing (by lane, the skill's triggers on), flagged for a player's car. |
| `sub_82138878` | `AiDriver::SetState2or3` | Overridden | Following (2) or holding off (3, `*hold`) the racers in the mask. |
| `sub_821388F0` | `AiDriver::SetStateFromList` | Overridden | By its place in a ranked list of racers: with two, holding off the other; with more, the first two hold off each other and the rest follow the one two places ahead. |
| `sub_821389F8` | `AiDriver::SetState4` | Overridden | Racing the racers in the mask. |
| `sub_82138AB0` | `AiDrivers::StartGroup` | Overridden | Every AI racer's driver following (2) the human racers' group (the mask of those without flags 0x4 and 0x8), all on the branch kind the leader's section gives. |
| `sub_82138BF0` | `AiDrivers::ClearAll` | Overridden | Each racer's driver stopped and its plan cleared. |
| `sub_82138C58` | `AiDriver::UpdateStarting` | Overridden | Once it is, UpdateTrack from then on. |
| `sub_82138EC8` | `AiDriver::UpdatePedals` | Overridden | The throttle and brake requests for the target speed, eased for the car's yaw and slide, then the pedals eased toward them. |
| `sub_821390C0` | `AiDriver::LimitForCorner` | Overridden | The target speed limited by a corner of the path, at its entry, apex and exit by how far the driver is still to go. |
| `sub_82139350` | `AiDrivers::StartRanked` | Overridden | The AI racers ranked (a player's car last, then by their gap to the player, largest first), each one's state set by its place in the list; the others race them (state 4). |
| `sub_82139638` | `AiDriver::UpdateTargetSpeed` | Overridden | The target speed from the car's kind (or its cruise speed once racing), its state's limit, then each corner's. |
| `sub_82139710` | `AiDriver::UpdateSteerInput` | Overridden | The steering request by how the first corner with a kind is taken. |
| `sub_82139770` | `AiDriver::UpdateSpeed` | Overridden | The target speed, scaled by the skill's speed scale (0.25% a point, -100 to 100). |
| `sub_82139898` | `AiDrivers::AllSettled` | Overridden | Whether every AI racer's state is done (each tested on a copy of its driver) and, with more than one, the slowest is above 65 km/h. |
| `sub_82139990` | `AiDriver::UpdateSteering` | Overridden | The steering request damped by the yaw rate, scaled to the car's steering limits; the steering eased toward it (0.2 a tick) within -1.0 to 1.0. |
| `sub_82139AF8` | `AiDriver::Drive` | Overridden | The tick's steering and pedals into the car's input (stopped hard in a car held by the race, backing up when stuck). |
| `sub_82139C80` | `AiDrivers::Create` | Overridden | The drivers' table made, cleared, and each driver set up for its racer index and vehicle. |
| `sub_82139D58` | `AiDrivers::Destroy` | Overridden | The table freed. |
| `sub_82139DB0` | `AiDriver::Update` | Overridden | Started (or stopped, by `*stop`) as the race asks, the path kept and the car driven. |
| `sub_82139E40` | `AiPathEntry::SetLaneOffset` | Overridden | The lane kept within the slice's lanes, and the line at its middle. |
| `sub_82139ED8` | `AiPath::NormalizeByLane` | Overridden | A place moved along the route keeping its lane (by `masks` or any branch); the entry takes it. Returns whether there was one. |
| `sub_82139F88` | `AiPath::TargetPoint` | Overridden | The point `distance` along the line from the look-ahead entry, between it and the next. Returns false past the path's end. |
| `sub_8213A088` | `AiPath::RefreshPoints` | Overridden | The planned entries' points from their offsets across their slices. |
| `sub_8213A100` | `AiPath::MeasureOthers` | Overridden | For each racer to react to, where along the path it's met, how far that is, the two cars' widths and where it is across the road. The list ends at the first met past the path. |
| `sub_8213A310` | `AiPath::SpreadOffset` | Overridden | `delta` spread over the entries from `from` to `to` (to's share the most), each kept within its room; where one hits its limit, the rest is spread back over the ones before it, and its leftover toward `to` goes on it. |
| `sub_8213A4C8` | `AiPath::DropPassedSections` | Overridden | The sections the driver has left dropped from the front of the list (all of them when its section isn't on it). |
| `sub_8213A5D8` | `AiPath::ApplyCornerLine` | Overridden | A corner's line set on the entries it covers from its next entry on, joined to the corners beside it by their slopes. |
| `sub_8213A750` | `AiPath::JoinCorners` | Overridden | Two corners that meet (`a` before `b`) joined: from the slice `*at` the line runs from a's toward b's, each corner's side by its own slope. |
| `sub_8213A9A8` | `AiPath::JoinCornersShort` | Overridden | Two corners joined where the second's table ends before the first starts (`*at` slices apart): the line runs from the second's last offset to the first's first. |
| `sub_8213AA90` | `AiPath::SharesSections` | Overridden | Whether a route corner runs through the path's sections in the same order (from the first one they share). |
| `sub_8213AB68` | `AiPath::IsSlow` | Overridden | Whether a corner it's in (one started) is taken by kind 2 or 3. |
| `sub_8213ABC8` | `AiPath::HasKind2Ahead` | Overridden | Whether a corner it's in is taken by kind 2. |
| `sub_8213AC20` | `AiPath::WithinRoadAt` | Overridden | Whether an offset across the road is on it (within its margins) a car's diagonal ahead. |
| `sub_8213ACC8` | `AiPath::NoteFixedSections` | Overridden | For a player's car going the right way, which of the course's fixed places it's at (sections 13 and 4, slices 0 to 9; 14 and 5, slices 0 to 4), on the race event's flags. |
| `sub_8213AE28` | `AiPathEntry::Widen` | Overridden | The room left after a car's width on each side, and `*shift` toward one side (both at the middle when they cross). |
| `sub_8213AEA0` | `AiPathEntry::NarrowToOther` | Overridden | The entry's room narrowed to another entry's (widened by `*width`, about `*center`). |
| `sub_8213AF40` | `AiPathEntry::NarrowToOtherEx` | Overridden | An entry's room narrowed to another entry's, with a width on each side grown by a step while it narrows (else set back). Returns whether it narrowed. |
| `sub_8213B048` | `AiPathEntry::BlockLeft` | Overridden | A car's edge carried on to the entry (`*edge` less its step, `*reach` grown by it and `*width`), the room on that side cut back to it. |
| `sub_8213B0B0` | `AiPathEntry::BlockRight` | Overridden | A car's right edge carried on to an entry, the room on the right cut back to it. |
| `sub_8213B118` | `AiCorner::Init` | Overridden | A corner record for a route corner listed on a slice (`listed` its number and the slice it starts from, `slice` the path entry's), its direction by the corner's sign. |
| `sub_8213B208` | `AiPath::CompareBranches` | Overridden | Which of two sections the driver takes (-1, 0, 1): never a special one, a player's car avoids branches 7 and 8, then the profile's preferred sections, then the branch masks. |
| `sub_8213B388` | `AiPath::NormalizeByBranch` | Overridden | A place moved along the route by the branch masks (through the profile's preferred sections when it has them); the entry takes it at the slice's center. Returns whether there was one. |
| `sub_8213B498` | `AiPath::KeepToCornerSide` | Overridden | The room on a corner's inside cut back by a margin (and a shift toward it) over the entries to the end given. |
| `sub_8213B5B0` | `AiPath::AvoidOnLeft` | Overridden | Room kept on the left of a racer: its line plus the widths (more for its slide), and the entries up to where it's met cut back to it (BlockLeft), or each one's room toward it. |
| `sub_8213B7D0` | `AiPath::AvoidOnRight` | Overridden | The same on the right. |
| `sub_8213B9D8` | `AiPath::ClampOffset` | Overridden | An entry's line kept within its room, the difference spread back over the entries from `*from` to `*to`. |
| `sub_8213BA48` | `AiPath::ApplyCornerLines` | Overridden | Each corner's line on the path. |
| `sub_8213BAA0` | `AiPath::AdvanceCorners` | Overridden | The corners moved back by the entries passed; those passed whole dropped (the rest moved down, the last cleared). |
| `sub_8213BBC0` | `AiPath::NarrowBehind` | Overridden | From an entry back to the path's first, each one's room narrowed to the one after it, until one doesn't narrow. |
| `sub_8213BC70` | `AiPath::LeaderBranchKind` | Overridden | With the course's branch flags, the branch kind of the section the driver's car is in, for the leader (the driver nearest the player: kept when its gap is above `*gap`). |
| `sub_8213BD98` | `AiPath::RaceAllowsSides` | Overridden | Whether the race mode lets the drivers take side sections (modes 4, 7 and 8, and 5 with the race's other object's word +6100 1 or 3). |
| `sub_8213BDF8` | `AiPath::BranchMasksFor` | Overridden | The branch masks for a branch kind under the course's flags (the first list when none applies). |
| `sub_8213BF78` | `AiPath::SetMode` | Overridden | By lane (1) or by branch (0); a change resets the path. |
| `sub_8213BFC0` | `AiPath::FindSideSection` | Overridden | The section beside the car's (left and right links) it would rather be in and whose slice holds `point`, as a packed place (its own when none). |
| `sub_8213C0E0` | `AiPath::SetRanges` | Overridden | Each planned entry's room after the car's width (and its slide toward a side, by branch), kept off each corner's inside by the car's diagonal. |
| `sub_8213C1F8` | `AiPath::ChooseSideForOther` | Overridden | Which side of a racer to pass (by where it is, the room there and which way the driver is from it), its line set a car's width that way. |
| `sub_8213C308` | `AiPath::FollowTargets` | Overridden | The planned entries' line toward the corners' line, within their room and the path's largest step from the one before. |
| `sub_8213C438` | `AiPath::ContinueLine` | Overridden | The line carried on from `before` over the planned entries from `*k`, within their room and the largest step. |
| `sub_8213C538` | `AiPath::DropOffRouteCorners` | Overridden | The corners from the first that leaves the path's sections on dropped (the last kept unjoined from it). |
| `sub_8213C670` | `AiPath::JoinCornerPair` | Overridden | Two corners of the path joined: overlapping ones by their slopes (the same direction: recompiled, by the second's exit radius), ones close apart (100 meters at most) by a short join. |
| `sub_8213C760` | `AiPath::ApproachCorner` | Overridden | The line moved toward the corner's entry line (80% of it, within half the largest step a slice) up to its start. Returns whether the plan ended first. |
| `sub_8213C948` | `AiPath::CornerToEntry` | Overridden | The line from where it is to the corner's turn-in point: the corner's line, or carried on from the entry before where that keeps it inside. |
| `sub_8213CB00` | `AiPath::CornerToApex` | Overridden | The line from the turn-in to the apex: the corner's line kept where it's inside, else eased toward it. |
| `sub_8213CC90` | `AiPath::CornerToExit` | Overridden | The line from the apex to the exit: 80% of the way from the entry before toward the corner's line, eased out where it's inside it. |
| `sub_8213CE30` | `AiPath::BranchMasks` | Overridden | The branch masks the path follows: its branch kinds' list, its profile's, a player's car's, or by the course when the race lets the drivers take side sections (0 none for a car without one of the three ids). |
| `sub_8213CFC0` | `AiPath::AvoidOthers` | Overridden | Room kept around each racer to react to: a side chosen for one to pass, both sides for the first to give way to. |
| `sub_8213D0C0` | `AiPath::PlanCorners` | Overridden | The line over the planned entries through each corner (approach, entry, apex, exit), then carried on. |
| `sub_8213D3B8` | `AiPath::KeepBranch` | Overridden | Whether the path keeps to place `b` rather than `a` (by CompareBranches, else whether `point` is on b's slice). |
| `sub_8213D450` | `AiPath::FollowLeaderBranch` | Overridden | Once racing with the course's branch flags and no profile of kind 4 or 5, within 50 meters of a player's car: the branch kind of that car's section as the path's second. |
| `sub_8213D600` | `AiPath::Extend` | Overridden | The path extended up to 200 meters (80 entries, and ten a tick) along the route by its normalizer, each new entry's room narrowed to the one before it (and back along the path), its corners added; then the corners' line, and whether the look-ahead is in a corner. |
| `sub_8213DA48` | `AiPath::LeftEntry` | Overridden | Whether the car has left the path's first entry (past its slice, back before it: the path dropped, or off its road on a branch the path doesn't keep); else the driver takes the entry's place and lane. |
| `sub_8213DBE8` | `AiPath::DropPassed` | Overridden | The entries the car has left dropped from the front (six at most, else the path starts over), the corners and sections moved on, and the new first entry's line through the car. |
| `sub_8213DDB8` | `AiPath::PlanLine` | Overridden | The line over the planned entries (through the corners when there are any). |
| `sub_8213E038` | `AiSkill::Load` | Overridden | The values from the source's seven halfwords, or the defaults with a full throttle cap (and a lower steering scale outside play mode 0). |
| `sub_8213E208` | `AiSkill::SetSource` | Overridden | The skill reset, with its source (the profile's values) or none. |
| `sub_8213E260` | `AiSkill::TriggerStarts` | Overridden | Whether a trigger's condition holds (kinds 0 to 14). |
| `sub_8213E450` | `AiSkill::TriggerEnds` | Overridden | Whether a running trigger stops: its condition no longer holds (kinds 0 to 9), or its timer runs out (10 to 14). |
| `sub_8213E600` | `AiSkill::Update` | Overridden | Each trigger that starts (its timer 150 ticks) adds its value to the percentage; each that ends takes it off. Returns whether the percentage changed. |
| `sub_82143868` | `AiDriver::UpdateLane` | Overridden | The car's place and lane on the route. |
| `sub_821438C0` | `AiDriver::ReadCar` | Overridden | The car's sizes and handling factors, once its vehicle is there. Returns whether it is. |
| `sub_821439B8` | `AiDriver::KeepsGapFrom` | Overridden | Whether it may close on a racer: not one its state names, nor, while it follows or holds off (states 2 and 3), one ahead that does the same. |
| `sub_82143A50` | `AiDriver::SpeedOverDistance` | Overridden | The speed a distance allows (fewer meters count above 100 km/h). |
| `sub_82143A88` | `AiDriver::PickTarget` | Overridden | The racer its state names to follow or hold off: the nearest ahead, else the farthest behind. Kept once picked. |
| `sub_82143B28` | `AiDriver::PickTargetBehind` | Overridden | The nearest of the named racers behind it. |
| `sub_82143BA0` | `AiDriver::UpdateHalfWidth` | Overridden | How far the car reaches across the road at its angle to it. |
| `sub_82143C10` | `AiDriver::AdjustForOther` | Overridden | The speed limits lowered for a racer closing from behind that it gives way to: its speed plus what the room to it allows (`*ahead`: counted from its entry). |
| `sub_82143D10` | `AiDriver::CornerFactor` | Overridden | A corner point's speed factor from its radius (faster above 10.0) and its width (slower below the car's diagonal), at least 30.0. |
| `sub_82143D78` | `Angle::Wrap` | Overridden | One turn added or taken off an angle beyond half a turn. |
| `sub_82143DC0` | `AiOther::UpdateFlags` | Overridden | What it was last (ahead 0x8, behind 0x10), and a change between them (0x4 to ahead, 0x2 to behind). |
| `sub_82143E38` | `AiOther::Update` | Overridden | The new gap (ahead positive) with `reach` the two cars' lengths: within reach they're beside each other (2), else ahead (3) or behind (1) with the ticks until they meet at the closing rate. |
| `sub_82143F80` | `AiOther::Mirror` | Overridden | The other driver's record of this one (the gap the other way round). |
| `sub_82144010` | `AiOther::PlanReaction` | Overridden | What to do about a racer (its reaction flags and the ticks it acts in), by where it is, the skill's halfwords and `scale`. |
| `sub_82144330` | `AiDriver::ResetOthers` | Overridden | Its records of the others cleared, and each other driver's record of it. |
| `sub_821443F0` | `AiDriver::CompareWith` | Overridden | The gap to another racer along the route (from their slices and their offsets along them), each one's record of the other updated; cleared without the other's vehicle. |
| `sub_82144558` | `AiDriver::ReactToOthers` | Overridden | The racers to react to (those planned within `ticks` path entries), in the order they're met, nearest ahead first. |
| `sub_821447D8` | `AiDriver::UpdateState2` | Overridden | Following its target: a little slower than it when close ahead, held back when it's beside or just behind, faster to catch it up from behind. |
| `sub_82144958` | `AiDriver::UpdateState3` | Overridden | Holding off its target: matching its speed close ahead, catching it up from behind. |
| `sub_82144AB0` | `AiDriver::UpdateState4` | Overridden | Racing its target: flat out within 50 meters behind, slowed to 20.0 within 50 ahead. |
| `sub_82144C18` | `AiDriver::UpdateState5` | Overridden | Letting the nearest named racer behind by (within 30 meters, 70% of its speed). |
| `sub_82144C98` | `AiDriver::IsSettled` | Overridden | Whether its state is done: no target, or the target within 20 meters (state 2) or 1.5 meters (state 3). |
| `sub_82144D48` | `AiDriver::IsFree` | Overridden | Whether it has no state to keep (none, or state 6), and isn't a player's car still racing. |
| `sub_82144D98` | `AiDriver::ClearFollow` | Overridden | Its place, lane, flags and state cleared. |
| `sub_82144E98` | `AiDriver::UpdateAgainstPlayer` | Overridden | The gap to the first racer ahead in a player's car (and its passes counted), and the stuck count: a slow car with no state to keep counts up to 4,500, then backs up until the count is spent. |
| `sub_82145048` | `AiDriver::ResetFollow` | Overridden | Its follow state (ClearFollow) and what it read of its car (ClearCarState) cleared. |
| `sub_82145080` | `AiDriver::ReadVehicle` | Overridden | The car's point, heading, speed, yaw rate and steering limits, where it is across and along the road (`slice` the path's slice ahead, or null), and its stuck count. |
| `sub_82145260` | `AiDriver::ReadVehicleOwnSlice` | Overridden | ReadVehicle across the car's own slice. |
| `sub_8215D5C8` | `AiDriver::DriveCar` | Overridden | An AI racer's input for the tick (cleared, then filled by its driver). |
| `sub_82137A28` | `AiDriver::SteerTowardApex` | Overridden | r5 where the room outside goes: with room past the half width and turning into the corner, the request (+6104) = target heading + request + half the target angle, eased by 1 - room / diagonal when the diagonal is longer; returns 1 (also when turning out, after AccumulateSteer); else AccumulateSteer and 0. |
| `sub_82137D58` | `AiDriver::LimitInCorner` | Overridden | r5 &may slide: from 100 km/h (or 20 km/h and 80% of the target), with the request beyond 0.2 of its side's steering limit into the corner: yawing less than 0.4 into it, the throttle request cut and the request doubled; may slide, beyond 1.2 and yawing 0.2 up to the lesser of 1.0 and +132: the throttle cut and the handbrake (+6100) set. |
| `sub_82137ED0` | `AiDriver::Stop` | Overridden | r3 a driver: flags' low 3 bits 2 (the AI drives, stopped); with a vehicle the path by lane (AiPath::SetMode 1); the skill's triggers off (+6052 = 0) and the skill reset; cruise speed (+12) 73.0; the vehicle's brake efficiency (+2432) 1.0. |
| `sub_82137F58` | `AiDriver::Resume` | Overridden | r3 a driver: flags' low 3 bits cleared; with a vehicle the path by branch (SetMode 0); the skill reset, its triggers off; cruise speed the skill's first value (+6020). |
| `sub_82137FD8` | `AiDriver::ResetControl` | Overridden | r3 a driver: flags' low 2 bits 2, then Stop. From AiDriver::Setup (racer_controllers.cpp, directly: `game::AiDriverResetControl`). |
| `sub_82138438` | `AiDriver::SteerThroughCorner` | Overridden | Corner kind 3: above 20 km/h SteerTowardApex; then the throttle request (+6108) cut when faster than the target speed and turned into the corner, or (turned out of it) faster, or drifting and yawing out. At 20 km/h or less the request accumulates (AccumulateSteer). |
| `sub_82138A68` | `AiDriver::StopAndClear` | Overridden | ResetControl, then ClearPlan. From AiDrivers::ClearAll. |
| `sub_82138CA0` | `AiDriver::SteerToCornerEntry` | Overridden | r5 &the entry's slices along the path (at least the look-ahead): with too little room outside (the second entry's room past the driver's offset, below its half width) as kind 3; else the request turned at that path entry (atan2 of the offset, Angle::Wrap) plus the target angle when turning, plus the target heading, plus the room / diagonal x the turn (within 45 degrees, from no room on); then LimitInCorner (no slide). Past the path, or at the car's own point, the request accumulates. |
| `sub_821395E0` | `AiDriver::SteerIntoCorner` | Overridden | Corner kind 2 (r3 the driver, r4 the corner): before the corner's apex (its +52 plus the corner's start, from 0) SteerToCornerEntry at its turn-in (+50 plus the start); past it the corner becomes kind 3 (SteerThroughCorner). |
| `sub_8213A870` | `AiPath::JoinCornersByExit` | Overridden | r4, r5 two overlapping corners of one direction (the second's exit radius below 100), r6 &the overlap: the first's position (+14) the overlap (at most its turn-in), its join-in slope (+28) the second's table offset at its last entry (less what was held back) less its own, over turn-in - overlap slices; joins_in (+36) 1. |
| `sub_8213A900` | `AiPath::JoinCornersByEntry` | Overridden | The same with the exit radius 100 or more: the second's join-out slope (+32) the first's offset less the second's over the second's entry - its apex, joins_out (+37) 1, its position at most its apex; the first's position as ByExit. |
| `sub_8213E0E8` | `AiSkill::RouteDistanceMeasure` | Overridden | r3 a driver: the race progress's result (entry +2184's parts, its count first) whose +4 is the driver's profile's id: its route distance (+824) truncated; 0 without a profile or result. Skill trigger kinds 4 and 5. |
| `sub_8213E170` | `AiSkill::SpMeasure` | Overridden | The same result's SP (+784) x 1/120 (0x82007FF8) in f1; 0.0 without one. Kinds 6 and 7. |
| `sub_82144B30` | `AiDriver::LimitBehindState6` | Overridden | r4 &the target speed: PickTargetBehind; a target also in state 6: the speed at most 0.7 x (its speed + the room between them past both half widths, x +136, x 100 / own speed above 100 km/h, when there's room). |

### `native_app_start_up`

The app start up' set-ups, resets, small setters, copies and getters (`src/game/app_start_up.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_8209AD00` | `SetAppInterface84` | Overridden | 1 stores. |
| `sub_8209AD20` | `ReadError::SetApp` | Overridden | 1 stores. |
| `sub_8209F6B8` | `SetRenderApp` | Overridden | 1 stores. |
| `sub_820A7568` | `AppCameraEntry::AppCameraEntry` | Overridden | 4 stores. |
| `sub_8225D588` | `ClearWords8110` | Overridden | 2 stores. |
| `sub_82094A30` |  | Overridden | The word at +112. |
| `sub_82094A38` |  | Overridden | The word at +108. |
| `sub_82094938` | `App::FrameDriver` | Overridden | Tail call of the slot 2 of the interface at +20. |  <!-- new --> |
| `sub_82094950` | `App::SceneFromInterface8` | Overridden | Tail call of the slot 3 of the interface at +16. |  <!-- new --> |
| `sub_82094968` | `App getter` | Overridden | Tail call of the slot 1 of the interface at +20. |  <!-- new --> |
| `sub_82094980` | `App getter` | Overridden | Tail call of the slot 4 of the interface at +16. |  <!-- new --> |
| `sub_82094AB8` | `App::FrameDriverFromInterface16` | Overridden | r3 - 12, then sub_82094968. |  <!-- new --> |
| `sub_82094AC8` | `App thunk` | Overridden | r3 - 8, then sub_82094950. |  <!-- new --> |
| `sub_82094AD8` | `App::FrameDriverFromInterface8` | Overridden | r3 - 4, then sub_82094938. |  <!-- new --> |
| `sub_82094AF8` | `App thunk` | Overridden | r3 - 12, then sub_82094938. |  <!-- new --> |
| `sub_82094B00` | `App::SceneFromInterface16` | Overridden | r3 - 8, then sub_82094E08. |  <!-- new --> |
| `sub_8209AEF8` | `Tiling::LargestTile` | Overridden | The widest and tallest tile of a tiling block. |  <!-- new --> |
| `sub_8209B190` | `SceneTarget::SceneTarget` | Overridden | Under the device lock: 1024x576 depth and color surfaces, a 1280x720 texture, and depth and color surfaces for the largest tile (rounded per multisample type). |  <!-- new --> |
| `sub_8209B498` | `SceneTarget::Create` | Overridden | r3 into 0x8265CD68; a 32-byte scene target into 0x8265CD6C (0 without memory). |  <!-- new --> |
| `sub_821066D0` | `App::StartUp` | Overridden | Every service set up in order (read error, render app, scene target, archive with 0xC80000, action mappers, camera passes, screen fades, movies, billboards, sound globals, save interface, network manager...). |  <!-- new --> |
| `sub_82106800` | `App::ShutDownServices` | Overridden | The services' shut-downs in order (the network's, the scene target's, the action mappers', the graphics objects' and the globals' as our C++; CameraPasses::ShutDown `sub_8209FCC0` and the others recompiled). |
| `sub_821068A0` | `App::ShutDown` | Overridden | BootData::Unload, then ShutDownServices. |  <!-- new --> |
| `sub_8209AD10` | `ClearAppInterface84` | Overridden | `[0x8265CD64]` = 0 (r3 left as it came). |
| `sub_8209AD30` | `ReadError::ClearApp` | Overridden | `[0x825F032C]` = 0. |
| `sub_8209B3E0` | `SceneTarget::~SceneTarget` | Overridden | Under the device lock (Device::Lock/Unlock, the lock word in a 128-byte frame) its depth, color, tile depth, tile color surfaces and texture released (`sub_822A3DB8`) and cleared, in that order. |
| `sub_8209BDD8` | `SceneTarget::Destroy` | Overridden | The video output (`[0x8265CD68]`) cleared, then the scene target (`[0x8265CD6C]`), if any, destroyed (`sub_8209B3E0`) and deleted; the global cleared. With a target the destructor asks the cleared video output for the device (the game reads through guest address 0; the app never shuts down in play). |
| `sub_8209C278` | `ReleaseGraphicsObjects` | Overridden | The objects at `[0x82694D84]` then `[0x82694D80]`, when set, released (`sub_822A3DB8`). |
| `sub_8209F270` | `ActionMappers::ShutDown` | Overridden | The input owner (`[0x826AA858]`) cleared, the client list's mappers unbound (`sub_8210B0C8`), each player's mapper (`0x826AA860`, 8 bytes each) and the client list (`[0x826AA85C]`) deleted (slot 0, r4 = 1). |
| `sub_8209F6C8` | `ClearRenderApp` | Overridden | `[0x826AA880]` = 0. |
| `sub_8210B0C8` | `ClientList::UnbindAll` | Overridden | r3 the client list: while i < ClientList::Count(list, 2, 0) (asked again each pass), ActionMapper::Unbind (`sub_8210B4B0`) of ClientList::Find(2, i). Returns 1. |
| `sub_821471C8` | `Network::CloseHandles` | Overridden | CloseHandle (`sub_82292860`) on `[0x826B6580]` and `[0x826B6584]`. |
| `sub_8214C8A8` | `Network::ShutDown` | Overridden | `sub_821471C8`, then `sub_8214D8B0`. |
| `sub_8214D8B0` | `Network::CloseHandle` | Overridden | `[0x826B740C]` closed when not 0 or -1, then it and `[0x826B745C]` cleared. |

### `native_app_states`

The app states' set-ups, resets, small setters, copies and getters (`src/game/app_states.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820950D8` | `App::SendMessage` | Overridden | No stores; calls `sub_82094B08`. |
| `sub_820ACFA0` | `StateLayer::StateLayer` | Overridden | 4 stores; calls `sub_82099420`, `sub_820ACF40`. |
| `sub_820AD5E8` | `StateLayer state slot 5` | Overridden | No stores; calls `sub_820AD508`. |
| `sub_820ADA60` | `StateLayer::StateLayer` | Overridden | 4 stores; calls `sub_82099420`, `sub_820ACF40`, `sub_820AD958`. |
| `sub_820ADFA8` | `StateLayer state slot 8` | Overridden | No stores; calls `sub_820ADD88`. |
| `sub_820ADFB0` | `StateLayer state slot 9` | Overridden | No stores; calls `sub_820ADE98`. |
| `sub_820AE040` | `AppStates::OnUpdate` | Overridden | No stores; calls `sub_820ADD88`. |
| `sub_820AE048` | `AppStates::OnUpdateToggled` | Overridden | No stores; calls `sub_820ADE98`. |
| `sub_820937A0` | `App::Start` | Overridden | The modes' holder (8 bytes, Modes::Modes with 4) added to the state stack (its slot 1). |  <!-- new --> |
| `sub_82093808` | `App::IsRunning` | Overridden | 1 while the state stack isn't empty. |  <!-- new --> |
| `sub_82093848` | `App::RunHandler` | Overridden | The delegate's slot 1 with r4 = the app's interface. |  <!-- new --> |
| `sub_82093890` | `App::RunListener` | Overridden | The delegate's slot 1 with r4 = the app's interface, r5 = the message's address (+92). |  <!-- new --> |
| `sub_82093AC0` | `App::ForEachMessage` | Overridden | The functor called with each queued message. |  <!-- new --> |
| `sub_82093B40` | `App::ForEachRequest` | Overridden | The functor called with each request (type and key, delegate). |  <!-- new --> |
| `sub_82093BC8` | `App::DeliverMessage` | Overridden | The message kept at +92 and given to every listener. |  <!-- new --> |
| `sub_82093C58` | `App::OnRunLoopEvent` | Overridden | Run loop event 0: message 5; 1: message 6 and the app's tick handler 8 and listener 9 removed. |  <!-- new --> |
| `sub_820941F8` | `App::ApplyRequest` | Overridden | Even types add a handler to a map (0 handlers, 2 toggled, 4 always, 6 listeners), odd types remove it. |  <!-- new --> |
| `sub_82094E58` | `App::AddHandler` | Overridden | Request 0 (key, cloned delegate) queued. |  <!-- new --> |
| `sub_82094EF8` | `App::AddToggledHandler` | Overridden | Request 2 queued. |  <!-- new --> |
| `sub_82094F98` | `App::AddAlwaysHandler` | Overridden | Request 4 queued. |  <!-- new --> |
| `sub_82095038` | `App::AddListener` | Overridden | Request 6 queued. |  <!-- new --> |
| `sub_820ACCB8` | `StateLayer::OnToggleOff's functor` | Overridden | The child's state slot 5. |  <!-- new --> |
| `sub_820ACCD8` | `StateLayer::Update's functor` | Overridden | The child's state slots 8 and 10. |  <!-- new --> |
| `sub_820ACD40` | `StateLayer::UpdateToggled's functor` | Overridden | The child's state slots 9 and 10. |  <!-- new --> |
| `sub_820ACDA8` | `StateLayer::IsEmpty` | Overridden | 1 with no states and no children. |  <!-- new --> |
| `sub_820ACE68` | `OpList::AllocateNodes` | Overridden | count x 16 bytes; too many is the original's. |  <!-- new --> |
| `sub_820ACEE0` | `OpList::BuyNode` | Overridden | A 16-byte node with its links and operation. |  <!-- new --> |
| `sub_820ACF40` | `OpList::OpList` | Overridden | An empty queue. |  <!-- new --> |
| `sub_820AD228` | `PtrList::ForEach` | Overridden | The member functor called with each node's value. |  <!-- new --> |
| `sub_820AD2C8` | `OpList::ForEach` | Overridden | The member functor called with each operation (one register). |  <!-- new --> |
| `sub_820AD368` | `StateLayer::OnToggleOn` | Overridden | The top state's slot 3, then each child through sub_820ACC90. |  <!-- new --> |
| `sub_820AD508` | `StateLayer::OnToggleOff` | Overridden | The top state's slot 5, then each child through sub_820ACCB8. |  <!-- new --> |
| `sub_820AD5F0` | `OpList::IncSize` | Overridden | The size up; too long is the original's. |  <!-- new --> |
| `sub_820AD890` | `StateLayer::AddChild` | Overridden | The child entered (slot 1) and put last among the children. |  <!-- new --> |
| `sub_820AD958` | `StateLayer::Push` | Overridden | A push of the state queued. |  <!-- new --> |
| `sub_820ADAE8` | `StateLayer::ApplyOp` | Overridden | 0 a child layer holding the state, 2 the state pushed (top covered, new top entered); 1 and 3 (pop, replace) the original's. |  <!-- new --> |
| `sub_820ADCF0` | `StateLayer::ApplyOps` | Overridden | Each queued operation applied, then the queue cleared. |  <!-- new --> |
| `sub_820ADD88` | `StateLayer::Update` | Overridden | The top state's slots 8 and 10, each child's, then the queued operations. |  <!-- new --> |
| `sub_820ADE98` | `StateLayer::UpdateToggled` | Overridden | As Update with slot 9. |  <!-- new --> |
| `sub_820ADFB8` | `AppStates::AddLayer` | Overridden | A layer holding the state added to the root. |  <!-- new --> |
| `sub_820AE028` | `AppStates::IsEmpty` | Overridden | The root's state slot 11 (tail call). |  <!-- new --> |
| `sub_820AE050` | `AppStates::OnMessage` | Overridden | 0 toggle on, 1 step (recompiled), 2 toggle off, 5 teardown (recompiled), 6 also its three handlers removed. |  <!-- new --> |
| `sub_820AE1D0` | `Delegate::Clone` | Overridden | A 12-byte copy, or 0. |  <!-- new --> |
| `sub_820AE230` | `AppStates::AppStates` | Overridden | The root layer, then its update (key 8), toggled update (key 2) and message (listener 9) delegates added to the app. |  <!-- new --> |
| `sub_820AE380` | `AppStates::Create` | Overridden | 12 bytes built by AppStates::AppStates, or 0. |  <!-- new --> |
| `sub_82118900` | `List::Clear` | Overridden | The head linked to itself, the size 0, every old node freed. |  <!-- new --> |

### `native_archive`

The archive (`src/game/archive.cpp`, types in `src/game/archive.h`): the TOC lookups, `Archive::Load` and the request queue, the list it's made of, and `Ucl::Unpack` (`src/game/ucl.cpp`). `Archive::GetToc`, `Archive::GetSize`, `Archive::Load`, `Archive::Queue`, `Archive::FindLooseFile` and `Ucl::Unpack` have their rows above. The loader thread, `Archive::Init` and `Archive::Shutdown` stay recompiled (the plan: our own archive service).

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_822925A8` | `ListNode::ListNode` | Overridden | r3 the node, r4 its link. |
| `sub_822925C0` | `List::List` | Overridden | r3 the list, r4 whether it deletes its nodes; +8 the count, +12 the head, +16 the tail. |
| `sub_822925E8` | `List::Append` | Overridden | r3 the list, r4 the node: linked after the tail; 1, or 0 for no node. |
| `sub_82292640` | `List::Remove` | Overridden | r3 the list, r4 the node: unlinked (the node keeps its own link); 1, or 0 when it isn't there. |
| `sub_8209D938` | `Archive::FindSlot` | Overridden | r3 a serial (-1 for a free slot): the first of the 960 92-byte slots at `0x82694E48` holding it, or 0. |
| `sub_8209DC40` | `Archive::Cancel` | Overridden | r3 a serial: under the lock, a request the loader hasn't started (+52 0) is taken off the queue and its slot freed. 1, also when there's no such request; 0 when it's loading. |
| `sub_8209DCB0` | `Archive::CancelQueued` | Overridden | r3 whether to wait: drops every waiting request with flag 0x4000 (every `Archive::Load` sets it); then `Archive::WaitIdle` when asked. |
| `sub_8209D8D0` | `Archive::QueueLength` | Overridden | The queue's count (`0x826AA7E8` +8), under the lock. |
| `sub_8209D850` | `Archive::WaitIdle` | Overridden | With requests queued, sets `0x82694DE8` so the loader signals the idle semaphore (`0x826AA770`) once the queue drains, and waits on it. |
| `sub_8209DEA0` | `ThreadCall::Invoke` | Overridden | r3 the functor, r4 the argument: its +4 function called with it. |
| `sub_8209E088` | `ThreadCall::Clone` | Overridden | r3 the functor: an 8-byte copy (operator new, vtable 0x82001DB4), or 0. |
| `sub_822926C8` | `List::DeleteNodes` | Overridden | r3 the first node, r4 delete: each next read, then the node's slot 0 (r4 = 1). |
| `sub_82292730` | `List::Clear` | Overridden | DeleteNodes(head, +4); count, head, tail 0. |
| `sub_82292778` | `List::~List` | Overridden | vtable 0x820125F0, Clear. (Also the request queue's.) |
| `sub_82292788` | `List::~List` (deleting) | Overridden | As above, then operator delete with r4 bit 0. Returns r3. |
| `sub_8209D9A8` | `RequestQueue::~RequestQueue` (deleting) | Overridden | ~List, delete with r4 bit 0. |
| `sub_822426A0` | `ListNode::~ListNode` | Overridden | vtable 0x82000A40. |
| `sub_82238758` | `RequestSlot::~RequestSlot` (deleting) | Overridden | ~ListNode, delete with r4 bit 0. |
| `sub_825C0058` | (exit handler) | Overridden | ~List of the archive queue's request list (`0x826AA7E8`). |
| `sub_825C00D8` | (exit handler) | Overridden | The 960 request slots' ~ListNode, the last first. |
| `sub_825C0068` | (exit handler) | Overridden | ~Semaphore of the queue's lock (`0x826AA7C0`). |
| `sub_825C0078` | (exit handler) | Overridden | ~Semaphore of idle (`0x826AA770`). |
| `sub_825C0088` | (exit handler) | Overridden | ~Semaphore of work (`0x826AA798`). |
| `sub_825C0098` | (exit handler) | Overridden | ~Semaphore of read_done (`0x826AA748`). |
| `sub_82577EB8` | `Semaphore::~Semaphore` | Overridden | `sub_821611F0` (empty) on +4, then `sub_825738F0` (CloseHandle unless -1). |

### `native_boot_mode`

The boot mode' set-ups, resets, small setters, copies and getters (`src/game/boot_mode.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82107480` | `ScreenMachine::ScreenMachine` | Overridden | 10 stores; calls `sub_82107230`. |
| `sub_82107D48` | `Boot +32 slot 0` | Overridden | Mode 12 asked for with r4 2 or 3, else 4; returns 1. |  <!-- new --> |
| `sub_82107D70` | `Boot +32 slot 2` | Overridden | No mode asked for (13). |  <!-- new --> |
| `sub_82107EA8` | `Boot +32 slot 1` | Overridden | Message 1 queued on the mode's dispatcher. |  <!-- new --> |
| `sub_82108090` | `BootMode::Init` | Overridden | BootMachine::Init (ours, called directly), the machine given to the dispatcher, the next-mode delegate, no mode asked, not paused. |  <!-- replaces --> |
| `sub_82108140` | `BootMode::NextMode` | Overridden | The movie paused/resumed, an Update dispatched; once the machine is in state 2, the mode asked for, the boot again or the boot's next mode. |  <!-- new --> |
| `sub_8214F480` | `Mode::NextModeThunk` | Overridden | The mode's slot 6 (tail call). |  <!-- new --> |
| `sub_82243B88` | `ModeDelegate::Invoke` | Overridden | The function called with an answer on the stack and object + adjustment; the answer copied out. |  <!-- new --> |
| `sub_82107EF8` | `BootMachine::Init` | Overridden | r3 the boot machine: its three transitions added from a table (state 0 Update: StartMovie to 1; 1 Update: WaitForMovie; 1 message 1: EndMovie to 2), the movie not started (+9608). |

### `native_c_runtime` (tables)

More of the c runtime (`src/game/c_runtime.cpp`): set-ups, resets, small setters, copies and getters, generated from SBX's code and checked against the recompiled functions.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_821611F0` |  | Overridden | No stores. |
| `sub_8258C530` | `_cfltcvt_init` | Overridden | 10 stores. |
| `sub_8258FD88` | `_init_pointers` | Overridden | 6 stores. |
| `sub_82590A78` | `_vsnprintf` | Overridden | No stores; calls `sub_82590980`. |
| `sub_82592BB8` |  | Overridden | 1 stores. |
| `sub_82594890` |  | Overridden | 1 stores. |
| `sub_82595730` |  | Overridden | 1 stores. |
| `sub_82598FB8` |  | Overridden | 1 stores. |
| `sub_82598FD0` |  | Overridden | 1 stores. |

### `native_camera_modes`

The camera modes' set-ups, resets, small setters, copies and getters (`src/game/camera_modes.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_8214E6E8` | `CameraAnims::Clear` | Overridden (replaces the existing row) | The loaded animations' count (0x826C7C78, the end of the table at 0x826B7478) = 0. |
| `sub_8220F5D0` | `RivalLogo::RivalLogo` | Overridden | No logo (-1), made (flags 0x2), movie, name and asset 0, its texture holder (+20) set up (XPRHolder::InitXpr). |
| `sub_820AB5A8` | `Matrix::FromRows3` | Overridden | The identity (at the address aligned down to 16), its first three rows from three vectors. |
| `sub_820ABD60` | `CameraPath::RoutePoint` | Overridden | A route point by a place (clamped) at t (`TrackRoute::SplinePoint`, recompiled) plus an offset turned by its frame. |
| `sub_820ABE20` | `CameraPath::FixTriple` | Overridden | A path vector's three values: a curve index (kind 2) made the curve's address (kind 1). |
| `sub_820ABE90` | `CameraPath::FixGroup` | Overridden | A path key's point (96 bytes): its vectors and values fixed as FixTriple. |
| `sub_820ABF38` | `CameraPath::FixKey` | Overridden | A 216-byte path key: its field of view, zoom, eye and target fixed. |
| `sub_820ABFB8` | `CameraPath::FixKeys` | Overridden | A 20-byte path record: its first key's index made an address, each key fixed. |
| `sub_820AC130` | `Key::Value` | Overridden | A path value at t: a constant, or `Curve::Evaluate` (stays recompiled), times 12.5. |
| `sub_820AC188` | `Key::Vec3` | Overridden | A path vector at t as a point (w 1). |
| `sub_820FE420` | `RouteRange::Advance` | Overridden | The place a distance in slices on from a range's start, taking its forks, stopping at its end section. |
| `sub_820FE6B8` | `RouteRange::CameraAt` | Overridden | The slice along a range at a place (`RouteRange::Test` with the range forced on), else -1. |
| `sub_8214E660` | `CameraAnimBlock::Free` | Overridden | An animation channel's frames freed (`VirtualFree`). |
| `sub_8214E6B0` | `CameraAnims::SetGlobals` | Overridden | The blend's globals (`0x826B7460`-`0x826B7470`: two frames, time 0, length, animation). |
| `sub_8214E708` | `CameraAnim::Free` | Overridden | An animation object's channels freed, last first. |
| `sub_8214E770` | `CameraAnim::ParseObject` | Overridden | A camera animation file's object copied to its own block (340 bytes), each channel (64) and its frames (XMemSet, XMemCpy). |
| `sub_8214E970` | `CameraAnims::Find` | Overridden | A loaded animation by asset (table `0x826B7478`, 264 bytes each): its objects, or 0. |
| `sub_8214E9C0` | `CameraAnim::EvalCamera` | Overridden | A camera object's eye, roll and zoom at a frame (zoom 240 / tan(atan(focal x 25.4 / (film x 2)))). |
| `sub_8214EB50` | `CameraAnim::EvalTarget` | Overridden | A target object's place at a frame (x, y, -z, 1). |
| `sub_8214EC00` | `CameraAnim::Matrix` | Overridden | A transform object's matrix at a frame: a quarter turn about y, its x, y, z turns (degrees), its position. |
| `sub_8214EE58` | `CameraAnims::FreeAll` | Overridden | Every loaded animation freed, last first (each entry copied to the frame with memcpy, as the game does). |
| `sub_8214EFE0` | `CameraAnims::Evaluate` | Overridden | An animation's camera and target at a frame; 0 when not loaded. |
| `sub_8214F090` | `CameraAnims::ObjectMatrix` | Overridden | An animation's first transform object's matrix (`CameraAnim::Matrix`, recompiled). |
| `sub_8214F118` | `CameraAnims::Duration` | Overridden | An animation's length: its first transform's or camera's first channel's +16, else 0. |
| `sub_8214F190` | `CameraAnims::Load` | Overridden | An animation's file asked of the archive (`CameraAnims::OnLoaded` its callback). |
| `sub_8214F200` | `CameraAnims::Blend` | Overridden | The camera between two frames of an animation (SetGlobals'), eased; the time on; 1 once at the length. |
| `sub_82150708` | `CameraPath::OnLoaded` | Overridden | The archive's callback for a camera path file: curves fixed, the buffer's first and last path set, state 3 (loaded). |
| `sub_82150798` | `FadeCue::Step` | Overridden | A shot's fade: at its start frame fade in or out over its length; the frame counts on unless held. |
| `sub_82150840` | `CameraDirector::Start` | Overridden | Viewports made; both updated, near clip 0.75, fov 1, far plane 5000; follow player 1; chase angle 2; animations cleared. |
| `sub_82150908` | `CameraDirector::ToView4` | Overridden | Viewport 0's mode 4 (TV); split screen ended, player 2 followed when the last race entry's +3924 is 2. |
| `sub_821509C0` | `CameraDirector::ToView5` | Overridden | Viewport 0's mode 5 (scripted); the view saved. |
| `sub_821509E0` | `CameraDirector::ToView3` | Overridden | Viewport 0's mode 3. |
| `sub_82150A50` | `Camera::ZoomFromFov` | Overridden | width / 2 x tan(half the angle, wrapped into -pi..pi with fctiwz). |
| `sub_82150B00` | `Quat::Rotate` | Overridden | A vector turned by a quaternion (w 1). |
| `sub_82150BA0` | `Matrix::FromQuat` | Overridden | A quaternion (by value in r4, r5) as a rotation, scaled by 2 / its length squared (the vector unit's dot). |
| `sub_82150CE8` | `CameraPath::Load` | Overridden | A camera path buffer's file asked of the archive (state 1, then 2). |
| `sub_82150ED0` | `CameraPath::Request` | Overridden | A zone's camera path (its record's asset, `0x82608C90`) into an empty or loaded buffer. |
| `sub_82150F40` | `IntroCamera::StepShot` | Overridden | A race-start shot: the viewport's eye and target moved with the car, done at 29 frames; frames held while `[0x82694DB4]` is set. |
| `sub_82151160` | `CameraDirector::Release` | Overridden | Animations freed; in play modes 1-3 the view kept as the save data's camera_view and start_view; viewports released. |
| `sub_82151218` | `CameraDirector::SetState3` | Overridden | The director's machine state = 3. |
| `sub_82151228` | `CameraDirector::ToView3IfCourse` | Overridden | Mode 3 in a race (play mode 1) not on courses 8-10. |
| `sub_821512F0` | `List40::Link` | Overridden | The TV cameras' 40-node zone list: a free node linked at a position. |
| `sub_82151358` | `CameraTarget::Track` | Overridden | A camera's target (camera + 32, `CameraTarget`): the last pose kept, the car's position, the point between its rear wheels' mounts, its turn (quaternion and matrix) and route position copied in. No car: nothing. |
| `sub_82151540` | `ChaseCamera::Place` | Overridden | The viewport's car-space points set; with a car, followed, its turn normalized and kept, the target 1.3 up, its route place at +376. |
| `sub_82151708` | `ChaseCamera::Follow` | Overridden | The lens; the turn eased toward the car's (at once past a right angle), normalized; eye and target moved with the car. |
| `sub_82151F30` | `ViewCamera2::Update` | Overridden | Vtable slot 0: tracked, the lens, the points moved with the car; the reflections' center a meter along the view. |
| `sub_82152188` | `CameraPath::~CameraPath` | Overridden | The path buffer's destructor (vtable `0x820092D0`): freed, deleted with flag bit 0. |
| `sub_821521E0` | `IntroCamera::MakeShot` | Overridden | A race-start shot of a car: eye on an orbit from its length and height, target at half height, the shared up and other target (statics under 0x826C7CA0). |
| `sub_821523D8` | `List16::Copy32` | Overridden | A 32-byte item (a fade) copied out (memcpy). |
| `sub_82152450` | `List16::Insert32` | Overridden | A fade linked in and copied (memcpy). |
| `sub_821524C0` | `List16::Insert608` | Overridden | A scripted shot linked in and copied (memcpy). |
| `sub_82152530` | `List16::Insert20` | Overridden | A 20-byte item linked in and copied. |
| `sub_821525B8` | `List40::Insert` | Overridden | A zone linked and stored in the 40-node list. |
| `sub_82152620` | `ChaseCamera::ChaseCamera` | Overridden | Made in place (vtable 0x82006ABC): eye behind and above the car at the view angle (+372, table 0x8200924C), statics under 0x826C7CD0, lens, place, track, first follow. |
| `sub_82152D30` | `ViewCamera2::ViewCamera2` | Overridden | The hood camera made in place (vtable 0x82006ACC): its four car-space points (statics under 0x826C7D70), the lens, eye and target from the car's size, its curve, its turn at +1088. |
| `sub_82153280` | `TvCamera::TvCamera` | Overridden | The TV cameras made in place (vtable 0x820092F0): path buffers, the chase camera inside (angle 2), the lens, each zone's range from its record (`0x82608C90`) with its forks. |
| `sub_821537E8` | `ScriptedShot::Step` | Overridden | A shot's frame: its animation's camera at its time placed on its car into a viewport view, its fades stepped, the time on; flags 4 not loaded, 32 ended. |
| `sub_82153A10` | `ScriptedCamera::Step` | Overridden | The rival logo played until shown, the shot stepped (the next at its end, the logo closed after the last), the viewport's lens, eye, target, up; the logo drawn while shown (return address 0x82153BC8). |
| `sub_82153E40` | `IntroCamera::Update` | Overridden | Vtable slot 0: the shots in turn, then a second-long swing from beside the car to behind it (`0x826C7D74` its start); race data camera_flags 0x1 when done. |
| `sub_82154230` | `ScriptedCamera::OnPad` | Overridden | Vtable slot 1: pad buttons 164 / 163 call NextCamera / PreviousCamera (through their wrappers). |
| `sub_82154918` | `TvCamera::Track` | Overridden | While another view shows: the TV zones the place is in listed (`RouteRange::Update`), the first not held by a path buffer asked for (none once one is held). |
| `sub_82154B00` | `ScriptedShot::Init` | Overridden | A 608-byte shot from its script: asset 22822 + kind (a table in its frame), its car, its fades copied, the animation loaded. |
| `sub_82156F08` | `IntroCamera::IntroCamera` | Overridden | The race-start camera (vtable 0x820092F8): a shot for each stage racer whose record has 0x2 (flag 0x400 with an item of kind 1 or 3 first; four in its frame, the count after them). |
| `sub_82157948` | `CameraDirector::UpdateThunk` | Overridden | The handler InitStates registers: `RaceCamera::Update` (through its wrapper). |
| `sub_8220F668` | `RivalLogo::Open` | Overridden | A never-opened logo (flags 0x2): its movie record (`0x8200CA28`) copied, `UiMovies::Open`; logo 0 loads its texture (`0x8200CB58`). -1: flags 1. |
| `sub_82291488` | `Hermite::Basis` | Overridden | Two values (a curve's time and value) on the cubic Hermite curve between two keys at t. |
| `sub_820AC200` | `CameraPath::Evaluate` | Overridden | r3 a path key, r4 the view out, r5 the zone's range, r6 the anchor (position, rotation), f1 t (clamped to 0..1; a NaN kept): the view's roll (+8 x -pi/180), zoom (32000 / +16), eye and target (Key::Vec3), each blended toward its route offset from the anchor (normalized, turned) and toward its spline point (RouteRange::Advance, CameraPath::RoutePoint); an eye or target neither moved has z flipped. Curve::Evaluate called from its 272-byte frame. |
| `sub_820F9A28` | `TrackRoute::SliceFraction` | Overridden | r3 a place, r4 a point: the point projected onto the line between the slice's two edge points and the next slice's (the next section's first, by link 0, past the end), then onto the line between the projections; f1 how far along (vmsum3fp128 dots). |
| `sub_8217B198` | `GarageStage::SetCameraPreset` | Overridden | r4 the preset (a stage command 14-64 minus 14, `sub_8217DFF0`), r5 the stage, r6 its scene model. Until the camera shows (+112 0) kept in the stage's +6088 (`GarageStage::Step` takes it). Else the preset for the car's model block (the table at +404, 290 per block, into the loaded presets at +408, count +4504; missing: read from address 0, as the game does): pitch, distance, field of view and zoom, +240 (roll at +248) and the orbit point +256 on the camera, the stage's +80; +6088 back to -1. A camera cut. |
| `sub_82179EE8` | `GarageCamera::Update` | Overridden | r3 the garage stage's +112: the render app's command list and renderer kept (`0x8296DD78`, `0x8296DD7C`; `0x8296DD54` 0), the eye at the camera's distance turned by its pitch (+100) and yaw (+176), zoom 640 / tan(fov +224 in radians) kept at +108 and set, near clip 0.01, roll (+248); eye and target moved to +256 (Vec4::Transform in its frame), viewport 0 looking along them, camera pass 0 set from it and enabled, the scene eye (`0x8264EA40`) the eye. |
| `sub_8220F428` | `MovieTexture::Set` | Overridden | r3 the 12-byte record, r4 a texture: the texture and its level 0 width and height (Texture::GetLevelDesc `sub_822A3160` into a frame; the game's memset before is given 0 bytes). |
| `sub_8220F490` | `XPRHolder::InitXpr` | Overridden | r3 the 72-byte holder: +0 -1, XPR::XPR at +4, flags 2, the previous textures 0, the movie's slots 3 and 4. |
| `sub_8220F4F0` | `XPRHolder::ReleaseXpr` | Overridden | +0 -1, XPR::Release (+4), flags 1, the previous textures 0. |
| `sub_8220F540` | `XPRHolder::OnLoaded` | Overridden | The archive's callback, r4 the data, r6 the holder: flags | 0x8, XPR::Create (wrapped), textures 0 and 1 (XPR::GetTexture) kept as movie textures (+32, +44), then 0x8 -> 0x10 (loaded). |
| `sub_8220F600` | `XPRHolder::LoadXpr` | Overridden | r3 the holder, r4 the asset: flags | 0x4 around Archive::Load into `[0x82694E14]` with OnLoaded and the holder. |
| `sub_8220F708` | `RivalLogo::Close` | Overridden | A shown logo's movie finished (UiMovie::FinishAll), logo 0's slots given back and its texture released (ReleaseXpr), the movie deleted (UiMovies::Delete); then movie 0, which -1, closed (0x1), name and asset 0. |
| `sub_8220F838` | `RivalLogo::Play` | Overridden | An opening logo (0x4) starts once ready (logo 0: its texture loaded, holder 0x10; others: UiMovies::IsLoaded, asked either way): logo 0's two textures swapped into the movie's slots 3 and 4 (UiMovie::SwapTexture, what they held kept at +76), the movie's animation (+12) played (UiMovie::PlayNamed), opening -> shown (0x8). The movie by its key from the table `0x826B59AC` (a 144-byte frame's word). |
| `sub_820AB658` | `TrackRoute::SplinePoint` | Overridden | r3 the point, r4 the route's frame there, r5 a place (section high), f1 t: the Catmull-Rom spline (its basis built once at `0x826B2A10`, flag bit 0 of `0x826B2A50`, through `Matrix::FromValues` `sub_82090000` and an exit handler) through the slice before, the slice and the two after (links followed at a section's ends; the walk repeats until all four are found), the point halved; the frame's rows the blended chord direction, the cross product and the blended edge difference (vector unit normalizes), the last two flipped when the second points down. Called directly by CameraPath::RoutePoint. |
| `sub_820AC018` | `Curve::Evaluate` | Overridden | r4 the curve, f1 t: the value at the end key's time x t (held, linear, or `Hermite::Basis`). Past the end key the game returns a word of its frame it never wrote; ours 0. Called directly by Key::Value and CameraPath::Evaluate. |
| `sub_821542E0` | `TvCamera::Step` | Overridden | r3 the TV cameras: the car tracked, the zones listed (the one in use kept), its camera path requested in every free buffer, or (loaded) the path covering the car's slice evaluated into the camera's view (+368) and the viewport (zoom, near clip, roll, eye, target, up, reflection center); on a slice change the next path's view (or the zones beyond the section's links requested) gives the viewport's +1840 (`next_eye`). +352 last slice, +356 the slice past the path. |
| `sub_8214EEF8` | `CameraAnims::OnLoaded` | Overridden | The archive's callback for CameraAnims::Load, r4 the file, r6 the load's record (its asset): each object up to and with the end object (kind 14) parsed (CameraAnim::ParseObject), the next at +8 + its header size; the animation (its slots past the count 0) added to the table at 0x826B7478; the record and the file freed (VirtualFree). |
| `sub_82154C58` | `ScriptedCamera::Start` (Cutscene::Cutscene) | Overridden | r3 the scripted camera, r4 the viewport, r5 the car: Member56896::Member56896, the car and viewport, the race lens (zoom for 55 degrees at the screen's height, the near clip), CameraTarget::Track; no animation, its lists reset, the animations freed and cleared; the stage's racers whose car is marked 0x2 (up to four; one whose racer is flagged 0x400 and whose item's race kind is 1 or 3 first); the animation (0 to 29) by the first's item (or its item's kind), its script's shots (a table: kind, racer, fade cues) made (ScriptedShot::Init) and listed; RivalLogo::RivalLogo and Open with the animation's logo (animation 1: logo 0 with the rival's texture by item). Returns r3. |
| `sub_82157950` | `CameraDirector::InitStates` | Overridden | r3 the race mode's member: its machine (+16) in state 1 with its 34 transitions from a table (each handler a member function with adjustment 0 on the member, vtable 0x820092D4), the camera's mode, saved view and start view 0. |

### `native_cameras`

The cameras' set-ups, resets, small setters, copies and getters (`src/game/cameras.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_8209FAB0` | `CameraPasses::Init` | Overridden | 15 stores; calls `sub_8209FA58`. |
| `sub_820A0B50` | `CameraPass::Enable` | Overridden | 1 stores. |
| `sub_820AADF8` | `Viewport::Update` | Overridden | No stores; calls `sub_820AA508`. |
| `sub_8209F810` | `CameraPasses::Mode` | Overridden | For 1, the reflection's mode (0 a 2D map, 1 the cube's six faces); -1 otherwise. |
| `sub_8209F830` | `CameraPasses::SetMode` | Overridden | For 1: the mode, and pass 4's field of view for it (80 degrees for mode 0, 90 for mode 1) through its virtual 1. |
| `sub_8209F8A0` | `CameraPasses::RenderTarget` | Overridden | Render target id 0-12's texture from the words before the passes (id 1 by the mode); 0 past 12. Its split-off case 0 (`sub_8209F8D4`) merged. |
| `sub_8209FA58` | `CameraPasses::InitPasses` | Overridden | The 21 passes set up (pass i of type i, CameraPass::Init), then the mode applied again. |
| `sub_8209FB30` | `RecordClear` | Overridden | r4 key, r5 flags, r6 color, r7 depth (an integer made a float): a clear on its own on the command list, handed to the render queue. |
| `sub_8209FCE8` | `CameraPasses::MakeRenderTarget` | Overridden | Render target id's texture made again (the old one released) with the device locked: sizes and formats per id, id 1 a cube map in mode 1. |
| `sub_820A0B60` | `CameraPass::RecordViewport` | Overridden | The pass's viewport (command 30, depths 0 to 1) in a chunk handed to the render queue with r4. |
| `sub_820A0F98` | `CameraPass::ReleaseSurfaces` | Overridden | Types 3, 4 and 10-20 release their color and depth surfaces. |
| `sub_820A1018` | `CameraPass::RecordBegin` | Overridden | The pass's start: targets bound and cleared (mirror, reflection, overhead), the shadow and effect passes' depth targets, clear and render-state chunk; keys by type. |
| `sub_820A1F88` | `CameraPass::RecordEnd` | Overridden | The pass's end: its surfaces resolved into its render target (the cube's faces for 5-9), the shadow and effect passes' state chunk again; keys by type. |
| `sub_820A3160` | `CameraPass::SetUpSurfaces` | Overridden | The pass's color and depth surfaces: the device's for 0-2, the cube's face and pass 4's for 5-9 (mode 1), else its render target made and surfaces of its size created (EDRAM after the color, or {0, -1, 0} for 10, 13, 16, 20). |
| `sub_820A3FD8` | `CameraPass::Init` | Overridden | r4 the type: Camera::Camera, the type's viewport, zoom, planes, clear and fixed fields, the planes and size copied, CameraPass::Update (through subtick's wrapper), SetUpSurfaces. Returns 0. |
| `sub_820A8B00` | `AppCamera::AppCamera` | Overridden | The app's +120: vtables, its 832-byte camera, its list with one entry, settings, the camera placed at (0, -10, -10) at the screen's size and 45 degrees, three handlers on the app's events. |
| `sub_820A8EF8` | `WordVector::Erase` | Overridden | r3 out, r4 the vector, r5 and r6 the iterators: the tail moved down (memmove_s), the end moved back; out = first. Bad iterators run the original (its trap). |
| `sub_820A9110` | `WordVector::Clear` | Overridden | Every word erased (its end set to its start); a broken vector runs the original (its trap). |
| `sub_820A97D8` | `AppCameraList::AppCameraList` | Overridden | Vtable `0x82002738`, an empty 16-byte vector (or none), cleared. |
| `sub_820A9840` | `AppCameraList::Add` | Overridden | Virtual 1: a non-zero entry pushed onto the vector (WordVector::PushBack, now our C++). |
| `sub_820A9DE0` | `AppCamera::Camera::Camera` | Overridden | Camera::Camera, vtable `0x82002768`, its eye, target and copies, limits (+-89, +-45, 45, 0.09, 1.5, 0, 30, 200). |
| `sub_820AA330` | `CameraPass::SetZoom` | Overridden | f1 the zoom: +516, and the field of view atan(height / 2 / zoom) wrapped into -pi..pi. |
| `sub_820AA3E8` | `Viewports::Release` | Overridden | Both viewports and the block VirtualFree'd, the holder cleared. |
| `sub_820AA508` | `Viewport::UpdateEntries` | Overridden | The twenty views from the eye, target and up: the camera (the last kept), the mirror, the reflection's six faces, the shadow and effect views, the overhead view. |
| `sub_820AAE00` | `Viewport::Set` | Overridden | Eye, target, up and reflection center set, then the views. |
| `sub_820AAE48` | `Viewport::SetZoom` | Overridden | f1 for the camera's views, the reflection's fixed zoom for 2-7, 32,768 / height for the overhead view. |
| `sub_820AAF20` | `Viewport::LookAt` | Overridden | Eye and target, up (0, 1, 0, 1), the reflection center at the target, then the views. |
| `sub_820AAFA8` | `Viewport::Init` | Overridden | Zoom for the display's width (tan 62.5 degrees), roll 0, pass 0's near plane 1, far planes from the passes, the three once-made vectors, the defaults, the overhead height 8,000. |
| `sub_820AB310` | `Viewports::Init` | Overridden | The 12-byte block and two 1,872-byte viewports VirtualAlloc'd, cleared and set up; one in use. |
| `sub_82578BD0` | `Camera::SetViewportSize` | Overridden | Virtual 0: the size (unsigned) as floats, the aspect, the projection rebuilt. |
| `sub_82578C38` | `Camera::Update` | Overridden | Virtual 2: the view from the position and Euler angles, the aspect, the projection, the view-projection and the view scale. |
| `sub_82578EB0` | `Camera::Camera` | Overridden | The camera class's defaults (640 x 480, 4:3, pi/4, planes 0.1 and 3,000, at (0, -10, -30)), the projection and the view. Returns r3. |
| `sub_820A9300` | `WordVector::InsertN` | Overridden | r3 the vector, r4 where, r5 the count, r6 the value's address: the words after `where` moved up (memmove_s), or all moved to a bigger block (half as big again or as needed, `sub_82118650`) and the old deleted; too long the length error (`sub_821193E8`). |
| `sub_820A9650` | `WordVector::Insert` | Overridden | r3 the iterator out, r4 the vector, r5 where (64-bit iterator), r6 the value's address: InsertN of 1; the out (vector, first + offset) at r3. |
| `sub_820A9730` | `WordVector::PushBack` | Overridden | r3 the vector, r4 the value's address: in place while there's room, else Insert at the end. |
| `sub_822A3238` | `CubeTexture::GetCubeMapSurface` | Overridden | r3 the texture, r4 the face, r5 the level: the texture's layout asked for (`sub_822A25D8`, answers in the frame, unused), a 48-byte surface (XMemAlloc `sub_82295118`, 0x64800000) with header 0x40100004 plus the texture's bit 0x00200000, references 1, +20 0xFFFF0000, +24 the texture, +28 level << 28 and face << 22 over the block's low 22 bits; the texture AddRef'd (`sub_822A3D58`). 0 without memory. |

### `native_race_camera`

The race camera (`src/game/race_camera.cpp`, types in `src/game/race_camera.h`), written from SBX's code. How a frame's camera is made:

1. `RaceCamera::Update` (the race mode's Update message, r3 the race mode's member `RaceModeMember`, r4 the message dispatcher) reads the followed car's control record (`0x826B5810`, by the member's +77392): the view button (0x40) steps the player 1 viewport's mode (chase → cockpit → hood → chase; with `RaceData::camera_flags` 0x80, likely replays, chase → TV → cockpit → hood; none in split screen), button 0x80 resets the chase camera, and the look stick (+12, a halfword) turns the cockpit camera by up to 60 degrees. A mode that differs from the member's (+9628) goes to `RaceCamera::SetMode`. Then the active camera's update (vtable slot 0; two in split screen) and `Viewport::Update` on each viewport.
2. The camera mode writes its viewport's eye (+1600), target (+1616) and up (+1632) (`[0x826B29C8]`: two viewports of 1,872 bytes, then the split screen flag).
3. `Viewport::Update` (`sub_820AA508`) keeps the main view's last eye, target and up (+1760), copies the new ones into view 0, and builds the rear-view mirror's view (1) and the reflection cube's views (2-7) from them. A viewport's 20 views of 80 bytes go one to a camera pass: eye +16, target +32, up +48, roll +64, field of view +68.
4. `CameraPass::SetFromViewport` copies a view into its camera pass and builds the pass's matrices (`CameraPass::Update`).

The modes, each an object in the race mode's member (`RaceModeMember`, `src/game/game_modes.h`); +68512 and +68516 point at the active one (one a player):

| Mode | Object | Start (snaps the camera) | Update (vtable slot 0) | What |
|---|---|---|---|---|
| 0 | +12976 | `sub_82152620` | `sub_821528E0` (follows with `sub_82151708`) | Chase. Its distance is half the car's length + 2.6 m and its height half the car's height - 0.1 m (block 2's dimensions, `docs/game_data.md`), raised by one of five angles (6, 9, 12, 17, 22 degrees at `0x8200924C`, by its +372) |
| 1 | +11856 | `CockpitCamera::Start` | `CockpitCamera::Update` | Cockpit: the car model's cockpit points (below) |
| 2 | +9648, +10752 | `sub_82152D30` | `sub_82151F30` | Hood: eye (-length/10, height/2, 0) and target (length/2, height/2, 0) in car space, from block 2. Both players' in split screen |
| 3 | +67744 | `sub_82156F08` | `sub_82153E40` | Not identified (one of the 1/60 users) |
| 4 | +13360 | `sub_82153280` | `sub_82157380` (the chase camera inside it at +43136, then `sub_821542E0`, or `sub_82150D70` with +448 set) | TV cameras: the trackside zone the car is in (+452 zones of 1,064 bytes at +456) at +360 |
| 5 | +56880 | `sub_82154C58` | `sub_821541E0` → `sub_82153A10` | Scripted camera: an animation (+352) of shots (608 bytes each, the list at +952); `sub_821537E8` evaluates one, its result's bit 0x20 ends it (+360 steps). The race intros and the rival intro (which draws the rival's logo) |

The cockpit points: a table at `0x82608D20` (writable data, read live), 45 entries of 32 bytes, an eye and a target (x, y, z, 1) in car space (x forward, y up, z to the side), one per car model block (`docs/game_data.md`, "Car models": 0 RX7 ... 44 LEAD06). The block is the +48 of the car model item in the player car's scene (`sub_820C5B28`: kind 3, type 2). The right-hand-drive cars sit at z = -0.34 to -0.42; the left-hand-drive ECLI (19), WON04 (39) and LEAD04 (43) at +0.33; BOSS03 (26) at 0; CON_X (18) and BOSS20 (35) share theirs.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82157188` | `RaceCamera::SetMode` | Overridden | r3 the member, r4 the mode: both viewports' mode (+1860) and the member's (+9628) set, `sub_82290970` on +68528, the viewports' rolls reset, the mode's camera started on the followed racer's car (+9636; mode 2 in split screen: one for each player). Reports a camera cut (`game::NoteCameraCut`). |
| `sub_82157728` | `RaceCamera::Start` | Overridden | The race start's view from the options (`SaveOptions::camera_view`: 0 hood, 1 cockpit, 2 chase), hood in split screen (play mode 4 sets the split screen flag); with play mode 6, the followed racer from `sub_820FFED8`. Then SetMode, and the view kept at +9632. |
| `sub_82157868` | `RaceCamera::Restore` | Overridden | The followed racer again, then the player 1 viewport's mode back to +9632 (SetMode on the next Update), or hood for both in split screen. |
| `sub_821509F8` | `RaceCamera::ResetRolls` | Overridden | Both viewports' roll 0. |
| `sub_82152A28` | `CockpitCamera::Start` | Overridden | r3 the camera, r4 the viewport, r5 the car: set up, the viewport's car-space defaults (eye (-0.32, 1, -0.3), target (1, 1, -0.3), up (0, 1, 0), +1744 (-0.8, 1.1, 0)), the car's pose taken. |
| `sub_82151B18` | `CockpitCamera::Update` | Overridden | The field of view (55 degrees for the screen, `sub_82150A50`), near clip 0.1, roll 0; the car's cockpit points moved with the car (its rotation then its position) into the eye and target (and +1664), the up (0, 1, 0) turned with the car, the target turned about the up axis by the look angle (+1104), the reflection cube 1 m ahead of the eye. Our C++ falls back to the start's defaults if the car model isn't found (the original doesn't check). |
| `sub_820AA460` | `CameraPass::SetFromViewport` | Overridden | r3 the pass, r4 the player, r5 the view: eye, target and up copied, `CameraPass::SetFov` (`sub_820AA330`) with the view's field of view, +388 and the roll, then `CameraPass::Update`. |
| `sub_820AA288` | `Viewport::SetRoll` | Overridden | f1 brought into -pi..pi, written to every view's roll but view 18's; view 1 (the mirror) the other way. |
| `sub_820AA320` | `Viewport::SetNearClip` | Overridden | f1 to camera pass 0's +384 (likely the near clip; 0.1 in the cockpit). |
| `sub_821528E0` | `ChaseCamera::Update` | Wrapped (replaces the existing row: add "our C++ through hooks::NativeCameraModes_ChaseUpdate") | Follow (0.07, 0.1); on the reset (+380) the eye 7.2 behind and 6.0 up along the view's line; +352 the eye. |
| `sub_82157380` | `TvCameras::Update` | Recompiled | The embedded chase camera's update (+43136, vtable slot 0), then `sub_82150D70` if the kind (+448, only ever 0) is set, else `TvCamera::Step` (`sub_821542E0`, which reports the cuts). |
| `sub_821541E0` | `ScriptedCamera::Update` | Wrapped (replaces the existing row: add "our C++ through hooks::NativeCameraModes_ScriptedUpdate") | `ScriptedCamera::Step` (recompiled, from a 96-byte frame); done or none: race data camera_flags bit 0x1. |
| `sub_82153BE0`, `sub_82153CA8` | `ScriptedCamera::NextCamera`, `PreviousCamera` | Overridden | From its vtable slot 1 (`sub_82154230`) on pad codes 164 and 163; a camera cut at its next update. |

### `native_car_models`

The car models' set-ups, resets, small setters, copies and getters (`src/game/car_models.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820D04F0` | `LoadSlot::Reset` | Overridden | +0 = 0, +4 (the request) = -1, the size, buffer, shared flag and state 0. |
| `sub_820EE9C8` | `TGAReader::TGAReader` | Overridden | The name emptied (`_Tidy`, assign ""), the header and image cleared, +32 = 0. |
| `sub_820EEA30` | `TGAHeader::Clear` | Overridden | Every field 0 (+3, +9 left). |
| `sub_820EEBA8` | `TGAImage::Clear` | Overridden | +4 to +24 = 0. |
| `sub_820C3AF0` | `FreePagesAt` | Overridden | VirtualFree of `[r4]`. |
| `sub_820C3D60` | `DeferRelease` | Overridden | r3 the first pool set, r4 to r7 a texture's four words: into the first of the set's 4 x (+12 + +40) release records (`[+52]`, 20 bytes) whose state is 0, state 2. |
| `sub_820C4BD0` | `PlateImage` | Overridden | r3 the car scene, r4 a kind, r5 an index: the scene's TGA header (`+3732 + 20j`, j = 0, 4, 7, 11, 15 by kind + r5) copied to r6 and its pixels (`+3656 + 4j`) into `[r7]`. |
| `sub_820D0518` | `LoadSlot::ReleaseBuffer` | Overridden | Its own pages freed (VirtualFree) and +16 = 0; a shared buffer is only let go. |
| `sub_820D3998` | `TeamEmblem` | Overridden | r4 the car's block: the team emblem's sticker id for blocks 18 (178), 24-25 (167, 168), 27-35 (169-177), 36-40 (183-187), 41-44 (179-182), else -1. |
| `sub_820D41A8` | `CarModel::Release` | Overridden | The node file's and bodies' pages released, `Skeleton::FreeNodeValues`, both sheets (+6684, +6700) put off, then `CarModel::Reset`. |
| `sub_820D59C8` | `CarModel::ReloadDecals` | Overridden | The old sheet put off (`DeferRelease`), +4088 = 0, three layer and six sticker slots reset, a new sheet, the team emblem, `LoadDecals`. A record whose +3688 (car model +3720) is 1 (a plate image drawn into the sheet, `sub_820C4C60`) runs the original. |
| `sub_820ECC00` | `Texture::Free` | Overridden | The header freed (VirtualFree) and the data (`XPhysicalFree`), each cleared when set. |
| `sub_820ED268` | `CopyRect` | Overridden | Rows of 32-bit pixels copied (memcpy a row): r3 the target, r4 (x, y), r5 (width, height), r6's high word the target's pitch, r8 the source, r9 (x, y), the caller's stack +96 the source's pitch. |
| `sub_820EE958` | `TGAReader::~TGAReader` | Overridden | The file and the pixels freed (VirtualFree), the name destroyed. |
| `sub_820EEBC8` | `TGAImage::Free` | Overridden | Its pixels (+12) freed and cleared. |
| `sub_820C8B88` | `CarScene::SetUp` | Overridden | r3 the scene, r4 the 48-byte record, r5 kept at +4996: state 3, the record's words and the pools' counts (+8 to +36), +40, +44; `PaintPalette::Init`; +5008, +5012 the archive's shared buffer (`0x82694E14`, `0x82694E10`) or the record's; `CarScene::LoadAssets`; each pool's objects VirtualAlloc'd (3,744, 37,296, 4,320, 11,680, 13,168, 16,800, 9,808, 5,120 bytes) and constructed on the list at +4896 + 12 x pool, their +20 the index; then `ScenePools::CreateA([+4992], r4)`. A failed allocation is skipped (the original stores the index at address 20). |
| `sub_820D4448` | `CarModel::OnFileLoaded` | Overridden | Archive::Load's callback for set a (r3 the request, r6 the car model), in a 1,552-byte frame as the original's: sprintf of "<car>_inte_off" into +384. A body XPR2 (+3956 / +3980 the request): `XPR::Create` over its pages, the texture provider's slot 4, state 3, the pages freed; for the first, `CarModel::MakePlate` (the record's part order, 44 bytes by value: r7 to r10, the frame's +80 and +88) and the interior textures by name (+7232, and "..._0" 1 to 5 into +7236). The node file (+3732): the skeleton bound and posed, state 3, the tires', seats' and `acce_null` node matrices kept (+6720 to +7104, +7200), their positions turned a quarter about y and scaled 0.1 (+6976 to +7024, +7168, +7184 when all seven were found, +7216). A record that draws a plate image (+3720 = 1) runs the original for its first body. |
| `sub_820D4C28` | `CarModel::OnFileLoadedB` | Overridden | The same for set b: "_inte_on", the XPR made over the request's buffer (the shared one), +3968 = 0 then state 3, nothing freed. |
| `sub_820ED308` | `CarModel::MakePlate` | Overridden | r3 to r6 where textures A's and B's header and data go; the record's 11-word part order by value (W0 to W7 in r7 to r10, the first of each pair in the high word; W8, W9 at the caller's +80, W10 at +88; nothing further is read). Five of the car scene's images by W0 (`PlateImage` kinds 0, 2, 4, 3 and the base plate, kind 1, image W0 - 1 from 2) into its 1,168-byte frame; the 11 slots' places (`0x825F2AA0`, writable) sized from the images; both textures the base plate's size (`Texture::Create`), A's level 0 pitch (`GetSurfaceLevel`, `LockRect`, `UnlockRect`, `Resource::Release`); the base plate copied into both; then by slot (`CopyRect`): 0 the region's mark (30 x 33 from its sixth row) into B only; 1 the kana cell for W1 (bounds at `0x8200662C`, 12 a row); 2-4 W3-W5 (12 none); 5 the region cell W2 (6 a row); 6, 7, 9, 10 the digits W6, W7, W9, W10 (48 wide); 8 the separator (25 wide, from x 528) unless W8 is 12. Returns the frame's +192, as the original leaves it. |
| `sub_820ECE20` | `Vinyl::DecalCorner` | Overridden | r3 out, r4 the corner, r5 the center, r6 the scale, r8 the offset, f1 the angle: ((p - c) s) turned by sin and cos (`sub_8258E140`, `sub_8258E218`, each rounded to a float), the cross terms fused (fmsubs, fmadds), then + c + t. |
| `sub_820ECED8` | `SoftRaster::SampleTexel` | Overridden | r3 the image (+0 pixels, +4 width, +8 height, +12 pitch in bytes), f1, f2 u, v: bilinear: the four pixels at int(u), int(v) and the next (a negative index clamps both to 0, one past the end both to the last), mixed by the fractions times 256 (`[0x82001F84]`) along x then y. Conversions saturate as the generated fctiwz/fctidz. Returns the ARGB word; its conversion words below the caller's stack aren't written. |

### `native_car_physics` (tables)

More of the car physics (`src/game/car_physics.cpp`): set-ups, resets, small setters, copies and getters, generated from SBX's code and checked against the recompiled functions.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820AFA60` | `Matrix::CopyRows` | Overridden | A copy between its arguments, field by field. |
| `sub_820B6730` | `RigidBody::SetFloat48` | Overridden | A copy between its arguments, field by field. |

### `native_car_sounds`

The car sounds' set-ups, resets, small setters, copies and getters (`src/game/car_sounds.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_8210CF40` | `EngineSound::EngineSound` | Overridden | 22 stores. |
| `sub_8210CFB8` | `CarSound::CarSound` | Overridden | 122 stores. |
| `sub_8210D760` | `EngineLayer::Start` | Overridden | 4 stores; calls `sub_8210D1D8`. |
| `sub_8210E260` | `CarSound::Release` | Overridden | 1 stores; calls `sub_8210D670`, `sub_8258C940`. |
| `sub_8210E308` | `CarSound::Stop` | Overridden | 1 stores; calls `sub_8210D670`. |
| `sub_8210E3A8` | `CarSound::PauseAll` | Overridden | No stores; calls `sub_8210D590`. |
| `sub_8210E440` | `CarSound::ResumeAll` | Overridden | No stores; calls `sub_8210D610`. |

### `native_career`

The career' set-ups, resets, small setters, copies and getters (`src/game/career.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82111598` | `PlayTime::Mark` | Overridden | 1 stores. |
| `sub_821104A8` | `DayBlock::WinStreak` | Overridden | The halfword at +4828. |
| `sub_821104B0` | `DayBlock::BestStreak` | Overridden | The halfword at +4830. |
| `sub_821104C8` | `DayBlock::Word4832` | Overridden | The word at +4832. |
| `sub_82110A80` | `Stats::WinStreak` | Overridden | The halfword at +5970. |

### `native_collision` (tables)

More of the collision (`src/game/collision.cpp`): set-ups, resets, small setters, copies and getters, generated from SBX's code and checked against the recompiled functions.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820BEE70` | `BoxBox::FindImpact` | Overridden | The impact table's box-box entry (`0x825F0E64` entry 8): r3 a query: `BoxBox::CornerImpacts` and `BoxBox::SwapForImpact`, twice (A's corners into B, then B's into A), as plain C++. |

### `native_framework` (tables)

More of the framework (`src/game/framework.cpp`): set-ups, resets, small setters, copies and getters, generated from SBX's code and checked against the recompiled functions.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82090408` | `RunFrameworkAt` | Overridden | No stores; calls `sub_8209ACB8`. |
| `sub_82090500` | `Framework::Framework` | Overridden | 46 stores. |
| `sub_8209AAC0` | `RunLoop::RunLoop` | Overridden | 1 stores; calls `sub_8209A5F8`. |

### `native_front_end_car_draw`

The front end car draw' set-ups, resets, small setters, copies and getters (`src/game/front_end_car_draw.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820DEF48` | `Plates::Show` | Overridden | 2 stores. |
| `sub_820DEF58` | `Plates::Hide` | Overridden | 2 stores. |

### `native_game_modes` (tables)

More of the game modes (`src/game/game_modes.cpp`): set-ups, resets, small setters, copies and getters, generated from SBX's code and checked against the recompiled functions.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82106928` | `XPRHolder::XPRHolder` | Overridden | 12 stores. |
| `sub_82106B78` | `Buffers28::~Buffers28` | Overridden | No stores; calls `sub_82150C90`. |
| `sub_82106BC8` | `Member56896::Member56896` | Overridden | 21 stores; calls `sub_82106928`. |
| `sub_82106C68` | `RaceModeMember::~RaceModeMember` | Overridden | 7 stores; calls `sub_82106B78`, `sub_8257CA60`. |
| `sub_82107290` | `RaceModeMember::RaceModeMember` | Overridden | 91 stores; calls `sub_82106BC8`, `sub_82107230`, `sub_82153110`. |
| `sub_82108280` | `MachineMember::MachineMember` | Overridden | 2 stores; calls `sub_82107230`. |
| `sub_82150C90` | `Buffer28::~Buffer28` | Overridden | 1 stores; calls `sub_821506B8`. |
| `sub_82150CA0` | `Buffer28::Reset` | Overridden | 4 stores; calls `sub_821506B8`. |
| `sub_82153110` | `Member13360::Member13360` | Overridden | 69 stores; calls `sub_82150CA0`. |
| `sub_82153D78` | `Member67760::Member67760` | Overridden | 62 stores. |

### `native_input`

The input' set-ups, resets, small setters, copies and getters (`src/game/input.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_825729F8` | `InputProcessor::InputProcessor` | Overridden | 1 stores; calls `sub_82577950`. |
| `sub_82577368` | `LogicalPad::Values` | Overridden | No stores. |
| `sub_82577370` | `LogicalPad::LogicalPad` | Overridden | 9 stores. |
| `sub_825773E8` | `PhysicalPad::PhysicalPad` | Overridden | 8 stores. |
| `sub_82577950` | `InputProcessorBase::InputProcessorBase` | Overridden | 16 stores. |
| `sub_82582398` | `PhysicalPad::Values` | Overridden | No stores. |
| `sub_820991E0` | `InputManager::GetProcessor` | Overridden | Slot 1: r3 the manager, r4 an index's address: processor i (+1840 + 416i). |
| `sub_820991F8` | `InputManager::GetLogicalPad` | Overridden | Slot 2: logical pad i (+8 + 196i). |
| `sub_82099288` | `InputProcessor::Assign` | Overridden | r3 the processor, r4 another: everything from +16 copied (the button values and lengths moved as floats). |
| `sub_82099530` | `InputManager::GetPhysicalPad` | Overridden | Slot 5: physical pad i (+988 + 212i). |
| `sub_820997F0` | `InputManager::InputManager` | Overridden | r3 the manager (3,984 bytes), r4 the set-up's block: pads, processors and listener lists made, the tick (message 5, Input::Update) and message 7 (`sub_82099210`) handlers given to the dispatcher (its slots 2 and 1, 12-byte functors on the stack), the pads bound (LogicalPad::Bind). |
| `sub_820999F8` | `Input::Create` | Overridden | r3 the set-up's block: the manager from operator new, made; 0 when the allocation fails. |
| `sub_82572A48` | `InputProcessor::TestPressed` | Overridden | r3 the processor, r4 a mask's address: InputProcessor::AnyPressed (recompiled) with a stack copy. |
| `sub_82572A78` | `InputProcessor::TestRepeat` | Overridden | As TestPressed, PressedOrRepeat. |
| `sub_82577488` | `PhysicalPad::Flags` | Overridden | r3 out, r4 the pad: out = the pad's flags (+4). |
| `sub_82577A08` | `InputProcessor::Update` | Overridden | Slot 1: r3 the processor, r4 a pad: the pad's values (its slot 1): sticks past their dead zones, the directions normalized (vector unit) and their lengths, the 32 buttons' held, pressed, released words and held counts. |
| `sub_82577DA0` | `InputProcessor::PressedOrRepeat` | Overridden | r4 a mask's address: its lowest button held and on its first tick or at the repeat delay. |
| `sub_8259FBF0` | `XInputGetCapabilities` | Overridden | XamInputGetCapabilities with r3-r5 as given. |
| `sub_8259FBF8` | `XInputGetState` | Overridden | XamInputGetState(user, 0, state). |
| `sub_8259FC08` | `XInputSetState` | Overridden | XamInputSetState(user, 0, vibration, 0, 0, 0). |
| `sub_82099B58` | `InputManager::AddListener` | Overridden | Slot 3: r3 the manager, r4 a logical pad's index's address, r5 a processor: the pad's listener list's last processor reset (InputProcessor::Reset), the processor added at the end (PtrList::Insert) and given the pad's processor's state (Assign). Returns the processor. The original keeps r5 in its caller's frame word (+36) for Insert's value. |
| `sub_82577128` | `LogicalPad::Bind` | Overridden | r3 a logical pad, r4 a binding's index's address, r5 a pad: binding i (+4 + 8i) enabled with that pad. |
| `sub_82577C80` | `InputProcessor::Reset` | Overridden | r3 a processor: the sticks, their normalized values and directions (all four lanes 0.0), the lengths, the pressed, released and held bits and the held counts cleared; the dead zones, button values and repeat's ticks kept. |
| `sub_82577D60` | `InputProcessor::AllHeld` | Overridden | r3 a processor, r4 a mask's address: whether every bit of the mask is held (+272). |
| `sub_82577D80` | `InputProcessor::AnyPressed` | Overridden | r3 a processor, r4 a mask's address: whether any bit of the mask was pressed (+264). |
| `sub_82586FE0` | `PadMotor::Speed` | Overridden | r3 a motor: its speed in f1. |
| `sub_82586FE8` | `PadMotor::Tick` | Overridden | r3 a rumble motor (12 bytes: speed, held, ticks): unless held (+4), a positive tick count (+8) counted down; at 0 the speed (+0) is 0.0. |
| `sub_82099658` | `InputManager::RemoveListener` | Overridden | r3 the manager, r4 &the logical pad, r5 the processor: reset, removed from the pad's listeners; the last one left starts from the pad's processor (Assign). |

### `native_location_screen`

The location screen' set-ups, resets, small setters, copies and getters (`src/game/location_screen.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_822254A0` | `LocationScreen::Reset` | Overridden | 6 stores; calls `sub_82225310`. |

### `native_matrix_math`

The matrix math' set-ups, resets, small setters, copies and getters (`src/game/matrix_math.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_8209B158` | `SetWsToOne` | Overridden | 4 stores. |
| `sub_820A9B80` | `ObjectInverse` | Overridden | No stores; calls `sub_820A9AD8`. |
| `sub_82291120` | `Matrix::SetIdentity` | Overridden | No stores; calls `sub_82290FE0`. |
| `sub_82291218` | `Matrix::FromQuaternionAndRow` | Overridden | 4 stores; calls `sub_82291130`. |
| `sub_822913C8` | `Matrix::MultiplyReversed` | Overridden | No stores; calls `sub_82290FD8`. |
| `sub_820AB640` | `Vec3::SwapXZ` | Overridden | No stores. |
| `sub_82290FE0` | `Matrix::Set` | Overridden | A copy between its arguments, field by field. |
| `sub_82290FD0` | `sqrtf` | Overridden | f1: the double's square root rounded to float. |
| `sub_82291258` | `Matrix::SetTranslation` | Overridden | r3 the matrix, r4 the point: position row (x, y, z, 1). Returns the row. |
| `sub_822912C0` | `Matrix::Rotate` | Overridden | r3 out = r5 by r4's rotation rows (fused steps), w 0. |
| `sub_82291330` | `Matrix::TransformPoint` | Overridden | As Rotate, plus the position row; w 0. |
| `sub_82291A68` | `Vec3::Add` | Overridden | r3 = r4 + r5 (x, y, z), w 1. |
| `sub_82291AA8` | `Vec3::Sub` | Overridden | r3 = r4 - r5, w 1. |
| `sub_82291AE8` | `Vec4::ScaleTo` | Overridden | r3 = r4 x f1, all four (f1 the caller's double). |
| `sub_82291B48` | `Vec3::CrossW1` | Overridden | r3 = r4 x r5 (fmsubs), w 1; each component read between the stores. |
| `sub_82291BB0` | `Vec3::Dot` | Overridden | r3 . r4 on the vector unit (vmsum3fp, flush to zero), element 0 in f1. |
| `sub_82291BF0` | `Vec3::Normalize` | Overridden | r3 = r4 / its length, w 1; f1 the length. |
| `sub_82291C40` | `Vec3::Direction` | Overridden | r3 = (r4 - r5) normalized, w 1; f1 the distance. |
| `sub_82291CB0` | `Vec3::Length` | Overridden | f1 sqrt(r3 . r3). |
| `sub_82291CD8` | `Vec3::NormalizeSelf` | Overridden | Normalize(r3, r3). |
| `sub_82291CE0` | `Vec3::Sum` | Overridden | r3.w = 0 then Add. Returns r3. |
| `sub_82291D20` | `Vec3::Difference` | Overridden | r3.w = 0 then Sub. Returns r3. |
| `sub_82291D60` | `Vec3::SubFrom` | Overridden | r3 -= r4. |
| `sub_82291D70` | `Vec4::ScaleBy` | Overridden | r3 *= f1 (all four). |
| `sub_82291D78` | `Vec4::DivideBy` | Overridden | r3 *= 1 / f1 (f1 left the reciprocal). |
| `sub_82291D90` | `Vec3::DifferenceW1` | Overridden | Sub through a temporary. |
| `sub_82291DF8` | `Vec3::AddTo` | Overridden | r3 += r4. |
| `sub_82291E08` | `Vec3::SumW1` | Overridden | Add through a temporary. |
| `sub_82291E70` | `Vec4::Scaled` | Overridden | r3.w = 0, then r3 = r4 x f1. |
| `sub_82291EB0` | `Vec4::Scaled` (r5) | Overridden | As sub_82291E70 with the vector in r5. |
| `sub_82291EF0` | `Vec4::ScaledW1` | Overridden | r3 = (r4 x f1).xyz, w 1. |
| `sub_82291F58` | `Vec3::Cross` | Overridden | r3 = r4 x r5, w 0. |
| `sub_82291FA8` | `Vec3::Lerp` | Overridden | r3 = r5 - (r5 - r6) x f1, w 1. |
| `sub_82292048` | `Vec3::DotOf` | Overridden | As Dot. |

### `native_mode_tick`

The mode tick' set-ups, resets, small setters, copies and getters (`src/game/mode_tick.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_8209CF08` | `ScreenFades::Init` | Overridden | 16 stores. |
| `sub_8209F450` | `ActionMappers::SetBlocked` | Overridden | 4 stores. |
| `sub_8209BE38` | `Billboards::FlipRing` | Overridden | The billboards' ring half flipped (0x82694D78) and its vertex count cleared. |
| `sub_8209D158` | `ScreenFades::FadeIn` | Overridden | r3 passes, r4-r6 the color, r7 the layer: the layer's in count and duration, out count and alpha 0, color set; the other layer's counts and alpha 0. |
| `sub_8209D1E8` | `ScreenFades::FadeOut` | Overridden | The layer's out count and duration = r3, in count and alpha 0, color set. |
| `sub_8209E920` | `SignInWatch::OnModeChange` | Overridden | With 0x826AA850 = 1 player 0's save deleted and made again; the watch's state and seven checks 0, the flag 0. |
| `sub_8209F750` | `Players::SignedInSlot` | Overridden | r3 a player: its controller's user's index among the signed-in users (0x826B7414 bits), or -1. |
| `sub_821068C8` | `Modes::SetSceneTargetMode` | Overridden | r4 the new mode's type: the scene target's (`[0x8265CD6C]`) +28 = 1 for 1, 3 for 3, 4 for 2, 5-8, 12, else 0. |
| `sub_82106900` | `Modes::SetSceneTargetMode` (type 3) | Overridden | The switch's type 3 piece: mode 3. |
| `sub_821069F0` | `Modes::SetChecks` | Overridden | r4 the type: the sign-in watch's seven checks set by it (type 1 by the play mode and the stage, Stages::Copy). |
| `sub_8217A260` | `ColorRect::Record` | Overridden | r3 the rectangle: kind +64 0 RecordFlat, 1 `sub_821787A8`, every argument as it came; above 1 nothing. |
| `sub_82290868` | `Presence::SetForMode` | Overridden | r3 the type: player 0's user's context 0 (some types) then the presence context 0x8001 set through `sub_822929B0` (r8 passed as it came). |
| `sub_82293B78` | `lstrcmpA` | Overridden | CompareStringA less 2; when that answers 0, the strings compared here (null first -1, both null 0, null second 1, else the first differing bytes). |

### `native_model_animation`

The model animation' set-ups, resets, small setters, copies and getters (`src/game/model_animation.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_8257EEF0` | `Skeleton::Skeleton` | Overridden | The base, +176 = 0, vtable `0x82069C30`. |
| `sub_82580088` | `SkeletonBase::~SkeletonBase` | Overridden | The base's vtable, then Free. |
| `sub_825866D8` | `TrackSet::TrackSet` | Overridden | Cleared, its values 0. |
| `sub_82586FC0` | `RecordClear` | Overridden | A 12-byte record (a physical pad's +168, +180): +0 = 0.0, +4, +8 = 0. |
| `sub_82587638` | `TrackSet::Clear` | Overridden | The section, its count and tracks 0, the start time 0.0. |
| `sub_825877D8` | `SkeletonCursor::Clear` | Overridden | Its words 0, its start time 0.0. |
| `sub_8257EF38` | `Skeleton::FreeNodeValues` | Overridden | +176 freed and cleared. |
| `sub_8257EF98` | `Skeleton::LoadNodeValues` | Overridden | r4 the part file's +0x28 section: with node values, instance 0's cursor bound to it and each entry's node value (x and z its time, y its +16). |
| `sub_8257F038` | `Skeleton::NodeCount` | Overridden | The node file's node count, 0 without node values. |
| `sub_8257F058` | `Skeleton::UpdateMatrices` | Overridden | With node values, `Skeleton::UpdateNodeMatrices`. |
| `sub_8257F070` | `Skeleton::ApplyAnimation` | Overridden | Each entry of instance 0's cursor: its node's channels sampled at the node's time (its value's z) into the node's state. |
| `sub_8257F180` | `Skeleton::~Skeleton` | Overridden | The vtable, +176 freed, the base's destructor. |
| `sub_8257F918` | `SkeletonBase::SkeletonBase` | Overridden | Vtable `0x82069C40`, +16 the identity, the view's first word cleared (`sub_82587918`), +128 to +160 cleared. |
| `sub_8257FA00` | `SkeletonBase::Free` | Overridden | The cursors, node states, bone blocks and own matrices freed and cleared. |
| `sub_82586710` | `TrackSet::Sample32` | Overridden | The same for 32-byte values, +20 the mask of the floats written. |
| `sub_825867D8` | `TrackSet::Advance32` | Overridden | The same for 32-byte values. |
| `sub_82586900` | `TrackSet::Setup32` | Overridden | As SetupFloat4 with 32-byte values (time +16). |
| `sub_82586A60` | `PrimitiveDrawer::PrimitiveDrawer` | Overridden | Vtable `0x8206EFB4`, +4 a 4-byte block (operator new) for its declaration. |
| `sub_82586D98` | `PrimitiveDrawer::SetShaders` | Overridden | Vtable slot 2: r5 its vertex shader (0 or 1), r6 its pixel shader (0 to 4) from the tables at `0x8297338C` and `0x829733A4` set on the device (r4). |
| `sub_82586E88` | `PrimitiveDrawer::Draw` | Overridden | Vtable slot 3: its declaration set, `BeginVertices` for r7 24-byte vertices of type r5, r6 copied in (memcpy, the original's return address), `EndVertices`. |
| `sub_82587120` | `TrackSet::ReleaseArray` | Overridden | Its values (a counted array) freed, +16 = 0. |
| `sub_82587180` | `TrackSet::Setup208` | Overridden | As SetupFloat4 with 208-byte values (eleven rows' last floats 1.0), then each track's time (`sub_8258BDC8`) and set-up (`sub_82587020`), both recompiled. |
| `sub_825872B8` | `TrackSet::Release` | Overridden | Its values (no header) freed, +16 = 0. |
| `sub_82587318` | `TrackSet::SetupFloat` | Overridden | As SetupFloat4 with a float a track (no header). |
| `sub_825873B8` | `TrackSet::SampleFloat4` | Overridden | r4 a track: its value (0, 0, 1), then each channel's curve (`Curve::Sample`) at the value's time into the float it names. |
| `sub_82587498` | `TrackSet::Advance` | Overridden | r4 a track, f1 the step: the time + step, looped between the track's start and end; 1 when it looped. |
| `sub_82587538` | `TrackSet::SetupFloat4` | Overridden | r4 the part file's +0x2C section: the old values freed, the section bound, a 16-byte value a track (counted; -1 bytes past `0x0FFFFFFF`) with +12 1.0, then each one's time the start time. |
| `sub_82587658` | `TrackSet::Count` | Overridden | The track count, 0 with no section. |
| `sub_825876E0` | `TrackSet::View` | Overridden | r4 a section or 0: the section, its track count's address (+16), its tracks (+20), its default start time (+4). |
| `sub_82587800` | `SkeletonCursor::View` | Overridden | As TrackSet::View, +16 = 0. |
| `sub_82587858` | `CursorCurve::Sample` | Overridden | r4 the keys, r5 the channel's key cursor, r6 the key count, f1 the time: before the first key or past the last their value; else from the cursor's pair on (wrapping) to the pair around the time, `Key::Interpolate` (recompiled). |
| `sub_8258BE30` | `TrackSet::StartTime` | Overridden | r4 a track or -1: the track's +72 or the section's +4 in f1; 0.0 with no section. |
| `sub_82586B20` | `PrimitiveDrawer::Init` | Overridden | Vtable slot 0, once at boot. Its vertex declaration from the elements at `0x8265B04C` (`CreateVertexDeclaration`, into its +4 block; `!! CREATE VERTEX DECLARATION ERROR !!` printed when it gives 0); then its two vertex shaders (`vs_3_0`, `main`, the 12-byte entries at `0x8297338C`) and five pixel shaders (`ps_3_0`, at `0x829733A4`): each compiled (`D3DXCompileShader`, the game's compiler; the renderer draws its own ports for them), the compiler's errors printed and released on a failure, the shader made from the buffer's microcode (`VertexShader::Create`, `PixelShader::Create`) into the entry's +8, the buffer released. A 160-byte frame as the original's (+84 where the errors go, +92 no constant table, the buffers at +96 and +100). |

### `native_models`

The models' set-ups, resets, small setters, copies and getters (`src/game/models.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820A0A88` | `Shaders::LoadAll` | Overridden | 1 stores; calls `sub_820A09D8`. |
| `sub_820CE6E8` | `PartModel::PartModel` | Overridden | `Model::Model`, the part's vtable `0x8200336C`, its own words cleared (+436 = -1). |
| `sub_820CE750` | `PartModel::~PartModel` | Overridden | The vtable and its words again, then `Model::~Model`. |
| `sub_820CE788` | `PartModel::Clear` | Overridden | +432 to +460 cleared, +436 = -1. |
| `sub_820CE7B8` | `Model::SetVinylTextures` | Overridden | 2 stores. |
| `sub_8256F240` | `SetSharedShaders` | Overridden | r3, r4 the shared vertex and pixel shader tables, to `0x8296DC14` and `0x8296DC18`. |
| `sub_82574180` | `ScopedLock::ScopedLock` | Overridden | r4 the lock, kept at r3 and taken. |
| `sub_825741B8` | `ScopedLock::~ScopedLock` | Overridden | Its lock let go. |
| `sub_8257A1C0` | `Model::Model` | Overridden | Vtable `0x82069AF8`, its XPR and XPR list (64 slots), skeleton and five track sets made, its words cleared. |
| `sub_8257A858` | `Model::~Model` | Overridden | `Model::Release`, the track sets, the skeleton, the XPR list and the XPR, the last first. |
| `sub_8257C780` | `XPR::XPR` | Overridden | The six words cleared. |
| `sub_8257CA60` | `XPR::~XPR` | Overridden | `XPR::Release`'s C++. |
| `sub_822A3150` | `TextureHeader::MipLevelCount` | Overridden | ((+44 >> 6) & 0xF) + 1. |
| `sub_82354B30` | `Resource::Relocate` | Overridden | r3 a resource header, r4 the data's address: by its type (`sub_822A3788`), 1 adds r4 to +24 above its low 2 bits, 2 and 8 add it, 3 and 17-20 relocate a texture (mips too when +48 has an address); others nothing. |
| `sub_82570568` | `DynamicVertices::Allocate` | Overridden | r3 where the header goes, r4 the size: space in this frame's half of the vertex ring at 0x8296DBE0 (two halves; data, bytes and headers used, capacity) for a skinned mesh's posed vertices, with a vertex buffer header from the pool at 0x82959BE0 (`sub_823547C8`, then relocated); 128-byte aligned. The CPU skinning (`sub_82571858`: `sub_825707D8`, `sub_82570920`, `sub_82570B00`, `sub_82570D40`, `sub_82570EE8`) fills it with plain stores, so SBX marks the space as written for the renderer's mirrors (`Buffers_RecordWrite`), with the flag off too; without it the cockpit charms, the only skinned meshes, drew from stale data. |
| `sub_8256F258` | `SharedVertexShader` | Overridden | r3 a pair: its entry of the shared vertex table, 0 before the table is set. |
| `sub_8256F280` | `SharedPixelShader` | Overridden | The same for the pixel table. |
| `sub_8256F2A8` | `VertexDeclaration` | Overridden | r3, r4, r5 a shape's three stream types: the kinds of the first and third (tables at `0x8264E960`, `0x8264E9A8`) pick a declaration from the tables around `0x8296DC54` by the second (9, 10, 5, 11); anything else prints `XLMDL::System::GetVertexDeclaration Error` and gives the default. |
| `sub_82573EF8` | `PendingFrees::IncSize` | Overridden | The size + r4; past `0x3FFFFFFF` the original's `length_error` path. |
| `sub_82573F98` | `PendingFrees::Insert` | Overridden | `std::list::_Insert`: r4 the node to insert before, r5 the value's address; a 12-byte node from operator new. r3 left the list. |
| `sub_82574010` | `Memory::FreeLater` | Overridden | r3 a block: under the lock, when its header carries `XLMM`, the header put at the end of the pending frees (the `std::list` at `0x8296E1B4`), freed some frames later. |
| `sub_82574098` | `Memory::FreePhysicalLater` | Overridden | As FreeLater, r4 (XMemFree's attributes) stored in the header first. |
| `sub_82576800` | `PointerVector::Allocate` | Overridden | operator new(4 × r4); a count whose bytes overflow takes the original's path (never seen). |
| `sub_825768C0` | `PointerVector::Clear` | Overridden | The end set to the start; returns the start. |
| `sub_82579948` | `XPRList::~XPRList` | Overridden | The vtable, the vector cleared, its storage freed (operator delete), the words cleared. |
| `sub_82579B98` | `PointerVector::InsertN` | Overridden | `_Insert_n(r4, r5, *r6)`: new storage of half again the capacity (at least the new size) with the front and back moved in, or the tail moved up in place (`memmove_s`, `copy_backward`), the copies stored. |
| `sub_82579E70` | `PointerVector::Reserve` | Overridden | `reserve(r4)`: past `0x3FFFFFFF` `_Xlen`; below the capacity nothing; else new storage, the elements copied, the old storage freed. |
| `sub_82579F48` | `PointerVector::At` | Overridden | `std::vector<T*>::at`: the element's address; `_Xran` (it throws) out of range. |
| `sub_8257A0D0` | `PointerVector::Assign` | Overridden | `assign(r4, *r5)`: cleared, then InsertN at the start. |
| `sub_8257A270` | `Model::Release` | Overridden | Its header copy, vertex data, shader pairs' four blocks and the pairs' table through FreeLater, its words cleared, its XPR released. |
| `sub_8257A3D8` | `Model::MaterialCount` | Overridden | r4 a shape, r5 the group: the shape's material block's +8 (group 0) or +12. |
| `sub_8257A420` | `Model::Material` | Overridden | r4 a shape, r5 an index, r6 the group: the material (group 1's after group 0's). |
| `sub_8257F1D8` | `Skeleton::Bind` | Overridden | SetUp for one instance, then a Vector a node (+176; x, y, z 0.0). |
| `sub_8257F2A8` | `Skeleton::ResetPose` | Overridden | With node values, each node's state back to the file's translation, angles and scale (and its +64 row with kind bit 0x40), then `Skeleton::ApplyAnimation`. |
| `sub_82580098` | `SkeletonBase::SetUp` | Overridden | r4 a node file, r5 matrices or 0, r6 the instances (1 when not above 0): `SkeletonBase::Free`, a cleared cursor an instance, the file's view, a 144-byte state a node (counted array; the rows' last floats 1.0, the cursors 0), its own matrices unless given, a 64-byte block a bone (+52 = 1), +140 the first bone's state. |
| `sub_82581AA8` | `Skeleton::UpdateNodeMatrices` | Overridden | The root's matrix × the skeleton's; in node order a plain node's (kind 4 or below) × its parent's with the translation row of the node it names, kinds 8 and 16 by `sub_82580E48` and `sub_82581540`; then the bones' (bit 0x80) × their parents'. `Matrix::Multiply` stays recompiled. |
| `sub_82587928` | `NodeFile::View` | Overridden | r3 the view, r4 a node file: its sections' offsets made addresses, +36 = +32 + 16, +44 = the node count less the bone count. |
| `sub_8257F410` | `Skeleton::LocalMatrices` | Overridden | With node values, each plain node's (kind 4 or below) angles wrapped into [-pi, pi] (pi with the angle's sign added, truncated turns of 2 pi taken off, fused) and stored back, its matrix the identity with the scale on the diagonal turned by RotateX, RotateY, RotateZ (each into the frame's matrix at +208 and multiplied in) and the file's matrix, its translation in row 3; then each bone's (bit 0x80) the same from its state without the scale or the wrap. A 384-byte frame as the original's. |

### `native_post_effects`

The post effects' set-ups, resets, small setters, copies and getters (`src/game/post_effect_objects.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_8212DAC8` | `GlareDef::GlareDef` | Overridden | 20 stores. |
| `sub_82133C80` | `ColorFilter::~ColorFilter` | Overridden | 1 stores; calls `sub_82131EB0`. |
| `sub_82134E68` | `MotionBlur::~MotionBlur` | Overridden | 1 stores; calls `sub_82131EB0`, `sub_82132738`. |
| `sub_82135908` | `Glow::~Glow` | Overridden | 1 stores; calls `sub_82131EB0`, `sub_82132738`. |

### `native_race_event`

The race event' set-ups, resets, small setters, copies and getters (`src/game/race_event.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_821418A8` | `RaceEvent::RaceEvent` | Overridden | (replaces) The groups' and list's blocks unset. |
| `sub_8213EC10` | `Unlock::HasSectionCondition` | Overridden | A condition of kind 65. |
| `sub_8213EC48` | `EventCondition::CategoryMask` | Overridden | The categories (64-bit mask) whose items at the level, in the location's group and modes are all won. |
| `sub_8213ED08` | `EventCondition::FloatAtLeast` | Overridden | A float at least each argument set. |
| `sub_82141608` | `Unlock::All` | Overridden | Both conditions' states: 0, 2 (one coming) or 1. |
| `sub_82141668` | `Unlock::Any` | Overridden | Either condition's state: 1, 2 or 0. |
| `sub_821416C8` | `Unlock::StateKind2` | Overridden | A kind 2 item's unlock, only coming while an unwon kind 0 item of its category isn't its rival. |
| `sub_821417A0` | `Unlock::StateKind5` | Overridden | A kind 5 item's unlock, only coming while any unwon item isn't of kind 5. |
| `sub_82141848` | `Unlock::State` | Overridden | An item's unlock state by its kind. |
| `sub_821418F0` | `RaceEvent::SetMode` | Overridden | Mode, location, and the mode's streak from the save. |
| `sub_82141950` | `RaceEvent::FindRacer` | Overridden | The racers' slot whose record is the entry's item: found flag, route place out, 2 owned / 1 (flag 0x20 cleared) / 0. |
| `sub_82141A28` | `RaceEvent::FirstOwned` | Overridden | The first found list item counting as owned and never raced, or -1. |
| `sub_82141B48` | `RaceEvent::GroupItem` | Overridden | A location 4-9 group's open item by index, else item 0. |
| `sub_82141B98` | `RaceEvent::SectionRival` | Overridden | The waiting section rival's item when open; its racer put 40 m behind the place. |
| `sub_82141CE0` | `EventGroup::Free` | Overridden | The group's block freed. |
| `sub_82141D30` | `EventGroup::Alloc` | Overridden | The group's entries' block (VirtualAlloc). |
| `sub_82141DA8` | `EventPools::CopyIds` | Overridden | A pool's ids into a group and the event's list. |
| `sub_82141E28` | `RaceEvent::SectionRivalCurrent` | Overridden | SectionRival on the current event. |
| `sub_82141E50` | `RaceEvent::CurrentFirstOwned` | Overridden | FirstOwned on the current event, -1 without one. |
| `sub_82141E70` | `RaceEvent::Current` | Overridden | The event ([0x826B5D50]). |
| `sub_82141E80` | `RaceEvent::Count` | Overridden | The current event's list count. |
| `sub_82141EB0` | `Items::Beaten` | Overridden | The item won, and its rivals (theirs for race kind 3). |
| `sub_82141F50` | `Items::Available` | Overridden | Listed and its availability condition met. |
| `sub_82141FA8` | `RaceEvent::Alloc` | Overridden | The list's and every group's blocks. |
| `sub_82142050` | `RaceEvent::Free` | Overridden | The list's and groups' blocks freed. |
| `sub_821420C8` | `RaceEvent::PlaceUnlocked` | Overridden | The listed items unlocked in the race placed among the racers (2,000 m apart, owned ones 40 m behind). |
| `sub_821425F8` | `EventGroup::PromoteFlagged` | Overridden | Found locked entries moved into the open part. |
| `sub_82142750` | `EventGroup::SortOpen` | Overridden | Unbeaten open entries first, sorted by kind, sort key, id. |
| `sub_82142918` | `EventGroup::PromoteUnlocked` | Overridden | Unlocked listed entries moved into the open part (swapped in past 6), then sorted. |
| `sub_82142A80` | `EventPools::AddRivalsOf` | Overridden | A race kind 3 item's rivals (recursively) into the locked pool. |
| `sub_82142AF8` | `EventPools::ToGroup` | Overridden | A location 0-3's pools into its group and the list. |
| `sub_82142B60` | `EventPools::ToGroupNoList` | Overridden | A location 4-9's pools into its group. |
| `sub_82142C60` | `RaceEvent::PlaceUnlockedCurrent` | Overridden | PlaceUnlocked on the current event. |
| `sub_82142C88` | `RaceEvent::Refresh` | Overridden | Open listed items marked found, groups 0-3 promoted and sorted; FirstOwned. |
| `sub_82142DE0` | `EventPools::AddRivals` | Overridden | An item's rivals into the locked pool. |
| `sub_82142E58` | `EventPools::Trim` | Overridden | Pools cut to the cap: open sorted, won shuffled (rand), rivals added. |
| `sub_821430A8` | `RaceEvent::RefreshCurrent` | Overridden | Refresh on the current event (0 without one). |
| `sub_821430C8` | `RaceEvent::UpdateLocation` | Overridden | A location's group sorted and its unlocked items promoted. |
| `sub_821432D8` | `EventPools::AddItem` | Overridden | An item into its location's pools by its unlock state. |
| `sub_821433D8` | `RaceEvent::Init` | Overridden | The event made for a mode and location (pools, caps, groups, list, section rival). |
| `sub_82143780` | `RaceEvent::Destroy` | Overridden | The event and its blocks freed. |
| `sub_821437E8` | `RaceEvent::Make` | Overridden | The event made once and set up, unless the data tables are loading. |
| `sub_8213E708` | `EventCondition::DayDivisible` | Overridden | Kind 3: the day divisible by every argument (by 0 as the 360's divide: 0). |
| `sub_8213E7A0` | `EventCondition::RacedAll` | Overridden | Kind 13: every argument item raced. |
| `sub_8213E840` | `EventCondition::RacedCount` | Overridden | Kind 14: item args[0] raced at least args[1] times. |
| `sub_8213E8D0` | `EventCondition::WonAll` | Overridden | Kind 17: every argument item won. |
| `sub_8213E950` | `EventCondition::WinCount` | Overridden | Kind 18: item args[0] won at least args[1] times. |
| `sub_8213E9D0` | `EventCondition::LocationCleared` | Overridden | Kind 23: no unwon item of kinds 0 or 2 in the location group at or under the level. |
| `sub_8213EA90` | `EventCondition::RecordWord6` | Overridden | Kind 24: item args[0]'s record +6 at least args[1]. |
| `sub_8213EB10` | `EventCondition::ModeStreak` | Overridden | Kind 26: the event's mode (by the image's table) args[0], raced args[1] times in a row. |
| `sub_8213EB98` | `EventCondition::SectionRival` | Overridden | Kind 65: a best streak of 3 today and the player's car on both stretches of a pair. |
| `sub_8213ED60` | `EventCondition::DayAtLeast` | Overridden | Kind 1: the save's day at least every argument; from day 999 the answer wanted. |
| `sub_8213EDE0` | `EventCondition::Weekday` | Overridden | Kind 2: the day % 7 one of the arguments; from day 999 the answer wanted. |
| `sub_8213EE70` | `EventCondition::DayDigit` | Overridden | Kind 4: a decimal digit of the day one of the arguments. |
| `sub_8213EF10` | `EventCondition::DayDigitSum` | Overridden | Kind 5: the day's digit sum one of the arguments. |
| `sub_8213EFB0` | `EventCondition::Money` | Overridden | Kind 10: save +6116 x 1,000 at least every argument. |
| `sub_8213F020` | `EventCondition::Races22` | Overridden | Kind 6: the stats' race count +22 at least every argument. |
| `sub_8213F090` | `EventCondition::Races20` | Overridden | Kind 7: the stats' race count +20 at least every argument. |
| `sub_8213F100` | `EventCondition::Wins` | Overridden | Kind 8: the stats' wins at least every argument. |
| `sub_8213F170` | `EventCondition::WonCategoryCount` | Overridden | Kind 9: how many item categories have every item won (32-bit shift as the game's) at least every argument. |
| `sub_8213F240` | `EventCondition::Save6024` | Overridden | Kind 11: the stats' float +5976 at least every argument (FloatAtLeast). |
| `sub_8213F288` | `EventCondition::Save5952` | Overridden | Kind 12: the stats' running mean (+5904) at least every argument. |
| `sub_8213F2D0` | `EventCondition::Save6032` | Overridden | Kind 15: the stats' float +5984 truncated (fctiwz) at least every argument. |
| `sub_8213F350` | `EventCondition::BestTime` | Overridden | Kind 16: the best time (RaceTime::FromTicks) in seconds at least every argument. |
| `sub_8213F3D0` | `EventCondition::WonCategories` | Overridden | Kind 19: every argument below 48 a category with all items won. |
| `sub_8213F488` | `EventCondition::Won383To391` | Overridden | Kind 20: items 383 to 391 won, counted, at least every argument. |
| `sub_8213F578` | `EventCondition::FullCategories` | Overridden | Kind 21: CategoryMask's bits counted at least args[2]. |
| `sub_8213F620` | `EventCondition::FullCategoriesAny` | Overridden | Kind 22: as kind 21 in all three modes, at least args[1]. |
| `sub_8213F6C0` | `EventCondition::Table8D94` | Overridden | Kind 25: the image's word at 0x82008CDC one of the arguments. |
| `sub_8213F760` | `EventCondition::Save6052` | Overridden | Kind 27: the stats' count +6004 at least every argument. |
| `sub_8213F7D0` | `EventCondition::Save6054` | Overridden | Kind 28: the stats' count +6006 at least every argument. |
| `sub_8213F840` | `EventCondition::Save5910` | Overridden | Kind 30: the stats' count +5862 at least every argument. |
| `sub_8213F8B0` | `EventCondition::Save4908` | Overridden | Kind 39: the stats' float +4860 at least every argument. |
| `sub_8213F8F8` | `EventCondition::GarageCount` | Overridden | Kind 62: the garage's car count (unsigned) at least every argument. |
| `sub_821411B0` | `EventCondition::Met` | Overridden | A condition's test by kind (the car's kinds 31-38, 40-60, 63 still recompiled) against the answer wanted. Kind 66 is met when its option byte is at or below 0. |
| `sub_82141588` | `EventCondition::State` | Overridden | 1 met; 2 for kinds that can come true in play; 1 for 67; else 0. |
| `sub_8213F968` | `EventCondition::CarIdOneOf` | Overridden | Kind 31: the car's id (+12) one of the arguments. |
| `sub_8213FA60` | `EventCondition::SpecByte129OneOf` | Overridden | Kind 32: the spec sheet's byte +129 one of the arguments. |
| `sub_8213FB50` | `EventCondition::HasFlag` | Overridden | Kind 33: the set-up's flag (+1648) 1. |
| `sub_8213FBF0` | `EventCondition::EngineType7` | Overridden | Kind 34: the spec sheet's engine type (+68) 7. |
| `sub_8213FCB0` | `EventCondition::UsesCar0Parts` | Overridden | Kind 35: the spec sheet's byte +131 1. |
| `sub_8213FD70` | `EventCondition::ModelYear1990s` | Overridden | Kind 36: the spec sheet's model year (+88) 1990 to 1999. |
| `sub_8213FE30` | `EventCondition::Spec92Is4` | Overridden | Kind 37: the spec sheet's words +92 4 and +96 0. |
| `sub_8213FEF8` | `EventCondition::DistanceAtLeast` | Overridden | Kind 38 (garage): the car's kilometers (its saved +1888) at least every argument (FloatAtLeast). |
| `sub_8213FF70` | `EventCondition::MostPowerAtLeast` | Overridden | Kind 40 (garage): the car rebuilt in a 5,088-byte frame (Car::Init at +1152, its 1,880 bytes copied, Car::Refresh), its engine stage's power curve (+80: PowerCurve::FromEngineStage, ShiftPeak by 0), the most power (+1056) at least every argument. |
| `sub_82140040` | `EventCondition::NoTuning` | Overridden | Kind 41: the engine, intake, computer, nitrous, transmission, drivetrain, suspension, brake, differential and weight levels and both tire grades 0. |
| `sub_82140160` | `EventCondition::TuningAtLeast` | Overridden | Kind 42: args[0] set and each of kind 41's levels at least it. |
| `sub_82140298` | `EventCondition::WeightLevelAtLeast` | Overridden | Kind 43: the weight level at least every argument. |
| `sub_82140368` | `EventCondition::ComputerLevelAtLeast` | Overridden | Kind 44: the computer level at least every argument. |
| `sub_82140438` | `EventCondition::AeroLevel8Set` | Overridden | Kind 45: aero level 8 (set-up +128) not 0. |
| `sub_821404D8` | `EventCondition::Setup148Set` | Overridden | Kind 46: the set-up's +148 not 0. |
| `sub_82140578` | `EventCondition::Setup144Set` | Overridden | Kind 47: the set-up's +144 not 0. |
| `sub_82140618` | `EventCondition::AnyAeroPart` | Overridden | Kind 48: any of aero levels 0 to 4 and 6 to 9 not 0. |
| `sub_82140718` | `EventCondition::AeroLevel3` | Overridden | Kind 49: aero level 3 not 0 (0 or more when the spec sheet's +120 is set). |
| `sub_82140810` | `EventCondition::StockTires` | Overridden | Kind 50: both tires' types and grades 0. |
| `sub_821408D0` | `EventCondition::MixedWheels` | Overridden | Kind 51: the front and rear wheels differ. |
| `sub_82140978` | `EventCondition::HasNitrous` | Overridden | Kind 52: the nitrous level not 0. |
| `sub_82140A18` | `EventCondition::TuningSlotSet` | Overridden | Kind 53: a tuning slot's +8 (set-up +184, 12 apart, five) 1 to 4. |
| `sub_82140AE0` | `EventCondition::HasDecal96` | Overridden | Kind 54 (garage): one of the six decals at +96 (i or i + 3) with an image. |
| `sub_82140B88` | `EventCondition::AeroLevel5Is1Or2` | Overridden | Kind 55: aero level 5 1 or 2. |
| `sub_82140C30` | `EventCondition::SlotSet` | Overridden | Kind 56 (garage): a car slot's first word (+1584, 20 apart, three) set. |
| `sub_82140CC8` | `EventCondition::HasDecalImage101` | Overridden | Kind 57 (garage): one of the 40 decals at +288 with image 101. |
| `sub_82140E60` | `EventCondition::OptionByte1Is70` | Overridden | Kind 58 (garage): option byte 1 (+1569) 70. |
| `sub_82140EE8` | `EventCondition::OptionBytesCount` | Overridden | Kind 59 (garage): with args[0] 0 to 9 and args[1] above 0, how many of option bytes 6 to 9 and 2 to 4 are args[0], at least args[1]. |
| `sub_82140FD8` | `EventCondition::Levels16And17AtMostMinus5` | Overridden | Kind 60 (garage): the settings' levels 16 and 17 (+88, +89, signed) both -5 or less. |
| `sub_82141068` | `EventCondition::SameModelAtLeast` | Overridden | Kind 63 (garage): the most cars of one id (not negative) among the garage's list, at least every argument. |
| `sub_8215D540` | `RaceFlow::ClearAllRecords` | Overridden | (r3, r4 not read) every racer's car input record (0x826B5810 by the vehicle's low byte) set from a cleared input (its last two bytes 0). Returns 1. |  <!-- replaces --> |
| `sub_82575740` | `Command::SetRenderState` | Wrapped | Command 1. [state, value]: the device's setter for that render state. |
| `sub_825757A0` | `Command::SetSamplerState` | Wrapped | Command 2. [sampler, state, value]. |
| `sub_82575800` | `Command::SetBlendState` | Wrapped | Command 3. [render target, blend control]: the RB_BLENDCONTROL register for that target. |
| `sub_82575850` | `Command::SetTexture` | Wrapped | Command 4. [sampler, texture]: the texture's fetch constant into the shadow. |
| `sub_82574608` | `Command::SetHelperVertices` | Wrapped | Command 5. Inline vertex data for the helper object (24 bytes a vertex). |
| `sub_82574630` | `Command::SetHelperIndices` | Wrapped | Command 6. Inline index data for the helper object (2 or 4 bytes an index). |
| `sub_82575A58` | `Command::SetVertexShader` | Wrapped | Command 8. [shader]. |
| `sub_82575AA8` | `Command::SetPixelShader` | Wrapped | Command 9. [shader]. |
| `sub_82575AF8` | `Command::SetVertexDeclaration` | Wrapped | Command 10. [declaration]. |
| `sub_82575B48` | `Command::SetStreamSource` | Wrapped | Command 11. [stream, buffer, offset, stride]: the buffer's fetch constant. |
| `sub_82575BA0` | `Command::SetIndices` | Wrapped | Command 12. [index buffer]; once per indexed draw (command 18). |
| `sub_82574668` | `Command::HelperSetUp` | Wrapped | Command 13. Ids 13 and 14 (one handler): stores three words for the helper object and calls its slot 2. |
| `sub_82575BF0` | `Command::HelperDraw` | Wrapped | Command 15. The helper object's draw (slot 3) from its inline data. The renderer draws those vertices. |
| `sub_82575C98` | `Command::HelperDrawIndexed` | Wrapped | Command 16. The same, slot 4 (indexed). |
| `sub_82575D50` | `Command::DrawVertices` | Wrapped | Command 17. [type, start, count]: `DrawVertices` (`sub_825A3B00`). |
| `sub_82575DC8` | `Command::DrawIndexedVertices` | Wrapped | Command 18. [type, base and start, count]: `DrawIndexedVertices` (`sub_825A3ED0`). |
| `sub_82575E48` | `Command::DrawPrimitiveUP` | Wrapped | Command 19. [type, count, stride, data]: `BeginVertices` (`sub_825A31A0`), a copy, `End` (`sub_825A3AE0`). |
| `sub_82575EC0` |  | Wrapped | Command 20. [object], skipped if 0. Not identified. |
| `sub_825746E0` | `Command::Skip` | Wrapped | Command 21. Skips its payload (inline data or padding). |
| `sub_82577018` |  | Wrapped | Command 22. [object, flag]: asks the object (slot 2); not ready with the flag set, runs its slots 1 and 3. Not identified. |
| `sub_82575F10` | `Command::SetRenderTarget` | Wrapped | Command 23. [index, surface]. |
| `sub_82575F60` | `Command::SetDepthStencilSurface` | Wrapped | Command 24. [surface]. |
| `sub_82575FB0` | `Command::Resolve` | Wrapped | Command 25. EDRAM to a texture: flags, rects, destination, clear values. The renderer handles it from its items. |
| `sub_82576108` | `Command::Clear` | Wrapped | Command 26. [count, rects, flags, color, Z, stencil]. |
| `sub_82576180` | `Command::DrawIndexedPrimitiveUP` | Wrapped | Command 27. Inline indices and vertices: `BeginIndexedVertices` (`sub_825A35F0`), copies, `End`. |
| `sub_825746F0` | `Command::Callback` | Wrapped | Command 28. [object]: its slot 0 with the device. Runs the boot movies' frame (`sub_820AE840`). |
| `sub_82576250` | `Command::RestoreTargets` | Wrapped | Command 29. Sets render targets 0-3 and depth from the saved set, by bit. |
| `sub_82576348` | `Command::SetViewport` | Wrapped | Command 30. [x, y, width, height, min Z, max Z]. |
| `sub_825763C8` | `Command::SetScissorRect` | Wrapped | Command 31. [left, top, right, bottom]. |
| `sub_82576450` | `Command::BeginTiling` | Wrapped | Command 32. Predicated tiling: [flags, tile count, tile rects]. |
| `sub_825764D0` | `Command::EndTiling` | Wrapped | Command 33. [flags, destination]: resolves each tile (`sub_822AC858`, passed on to the renderer). |
| `sub_82576550` | `Command::SaveTargets` | Wrapped | Command 34. Saves the viewport, render targets 0-3 and depth. |
| `sub_825765B8` | `Command::RestoreSaved` | Wrapped | Command 35. Restores what 34 saved. |
| `sub_82575148` |  | Wrapped | Single command 15 (the helper object's draw) from the second table: marked as command 15 so the renderer draws its inline vertices. In a race only 5, 7, 13 and 15 come this way (the minimap's player triangle). |
| `sub_825A31A0` | `Device::BeginVertices` | Wrapped | r3 the device, r4 the primitive type, r5 the vertex count, r6 the stride: where in the command buffer the caller copies the vertices. Noted for `Device::EndVertices`. |
| `sub_825A3AE0` | `Device::EndVertices` | Wrapped | After the copy: the renderer draws the inline vertices (commands 15 and 19; others are logged once). |
| `sub_825A3B00` | `Device::DrawVertices` | Wrapped | Logged once per caller when called outside command 17. |
| `sub_825A35F0` | `Device::BeginIndexedVertices` | Wrapped | Logged once per caller when called outside command 27. |
| `sub_825A3ED0` | `Device::DrawIndexedVertices` | Overridden | r3 the device, r4 the primitive type, r5 the base vertex, r6 the start index, r7 the index count: writes the dirty state's packets and DRAW_INDX (`native::DrawPackets_IndexedDraw`, which runs the original to check itself with `--native_renderer_check_draw_writes`). |
| `sub_822AB028` | `Device::PatchVertexShader` | Wrapped | r3 the shader, r4 the microcode, r5 the declaration: patches the shader for the declaration. Counted; when the GPU may still be using the shader's microcode the library patches a copy in the command buffer, which is kept for the renderer. |
| `sub_822AC858` | `Device::Resolve` | Wrapped | r3 the device, r4 flags, r5 the source rect, r6 the destination texture, r7 the destination point, r10 the clear color, f1 the clear Z. In command 33 one per tile (the tile count at device +12772), passed to the renderer; logged outside 25 and 33. |
| `sub_82573538` | `VideoOutput::ResolveFrontBuffer` | Wrapped | r3 the video output: resolves render target 0 into one of its two front buffer textures (+4 x (68 + [+268])) outside any command; the renderer shows that target. The intro movie's frame, while it plays, is drawn over render target 0 first (`src/hooks/intro_movie.cpp`). |
| `sub_8229C8D8` |  | Wrapped | Ends the command segment when the buffer is full (and kicks it); counted, so the draw check can leave those calls out. |
| `sub_822AADE8` |  | Wrapped | The draw's float constant packet writer (r3 the device). Checked against the renderer with `--native_renderer_check_draw_writes`. |
| `sub_822AABF0` |  | Wrapped | The draw's register block writer: r4 the mask, r5 the first register; the blocks are marked dirty for the renderer, then written. |
| `sub_822AACB0` |  | Wrapped | The draw's fetch constant writer: r4 the mask; marked dirty for the renderer, then written. |
| `sub_8229BDA8` | `GpuLink::Kick` | Overridden | r3 the device, r4 pairs of (size in words, address), r5 the pair count. No GPU: the buffers' packets are walked and only their effects outside the GPU are made (memory writes, interrupts, fences into the progress block), so the library sees each kick done at once. Logged with `--native_renderer_log_gpu`. |
| `sub_8229C1F8` | `GpuLink::DeferredKick` | Overridden | r3 the device, r5 the address, r6 the size, r7 the interrupts the buffer raises. The library queues a buffer while interrupts are outstanding; with every kick done at once nothing is deferred, so it kicks at once and leaves the count at 0. |
| `sub_822B1888` |  | Wrapped | EndTiling's (`sub_825A47F0`) insert of the worker callback into the command stream. Logged with `--native_renderer_log_gpu`. |
| `sub_822B1748` |  | Wrapped | The callback that wakes CPU 2's library worker (`sub_822B1678`), which submits deferred kicks. Logged. |
| `sub_822B1450` |  | Wrapped | The worker's job. Logged. |
| `sub_8258CB90` | `memcpy` | Wrapped | The library's memcpy (r3 the destination, r4 the source, r5 the size): copies into the physical views are recorded for the renderer's buffers once done; with `--native_renderer_log_buffers`, copies into a known buffer header are logged. |
| `sub_822B3678` | `D3DXCompileShader` | Recompiled | r3 the source, r4 its length, r8 the profile, r10 where the shader goes. Runs at boot for the font's and the primitive drawer's shaders; the renderer draws hand-written ports in their place by microcode hash (`src/renderer/shaders/boot/variants.txt`). Their compiled output is kept in `src/graphics/compiled_shaders.h`; the hook that captured it (`src/hooks/shader_compiles.cpp`, `--dump_shader_compiles`) was removed once the ports were written and is in git history (cf9d2b5). |
| `sub_82445678` |  | Overridden | Reads the XMA registers' context array address at boot: nothing to read. |
| `sub_82445690` | `XmaObject::Create` | Overridden | r3 the stream count, r4 their descriptions (12 bytes: sample rate, output ring samples, channels), r5 flags (bit 0: contexts made later), r6 out: the object's handle. |
| `sub_824458C0` | `XmaObject::Destroy` | Overridden | r3 the object. |
| `sub_82445910` | `XmaObject::ReleaseContexts` | Overridden | Only the contexts' made state is kept. |
| `sub_824460E0` | `XmaObject::MakeContexts` | Overridden | The same. |
| `sub_82445988` | `XmaObject::ContextsMade` | Overridden | 1 when made. |
| `sub_82445998` | `XmaObject::SetInputBuffer` | Overridden | (object, stream, data, size in bytes): starts the sound, or queues it as the second input. |
| `sub_82445A70` | `XmaObject::IsPlaying` | Overridden | (object, stream, address): 1 if the sound at that address is still playing or queued. |
| `sub_82445AD0` | `XmaObject::HasFreeInput` | Overridden | (object, stream): 1 unless both input slots are taken. |
| `sub_82445B28` | `XmaObject::IsIdle` | Overridden | (object, stream): 1 if no sound is playing. |
| `sub_82445B90` | `XmaObject::ReadyCount` | Overridden | (object, stream): samples ready, at most the output ring the 360 would have had. |
| `sub_82445DC0` | `XmaObject::ReadPosition` | Overridden | (object, stream, out): where to read (a staging buffer in guest memory) and how many samples there are readable in one go. |
| `sub_82445C08` | `XmaObject::Take` | Overridden | (object, stream, samples, out): takes up to that many; where they were read from; returns how many. |
| `sub_82445FF8` | `XmaObject::TakenCount` | Overridden | (object, stream): samples taken so far. |
| `sub_82445E68` | `XmaObject::ResetStream` | Overridden | (object, stream): the sound stopped. |
| `sub_82445F30` | `XmaObject::ErrorStatus` | Overridden | (object, stream): none. |
| `sub_82445F80` | `XmaObject::SetLoopData` | Overridden | (object, stream, the loop data: start and end bits, subframes, count). A custom track takes only the loop count. |
| `sub_82446088` | `XmaObject::SetStart` | Overridden | (object, stream, the start's bit offset, subframes to skip). Not for a custom track. |
| `sub_82446018` | `XmaObject::InputPosition` | Overridden | (object, stream, out): the input buffer, the read offset and a word; zeros (logged once). Called by the voice's flush (`sub_824539F0`). |
| `sub_824461B0` | `XmaObject::Lock` | Overridden | Nothing to wait for: 0. |
| `sub_82446310` | `XmaObject::IsLocked` | Overridden | 1. The hardware wait polls it. |
| `sub_82446248` | `XmaObject::WaitForHardware` | Overridden | r3 the object: nothing to wait for, 0. |
| `sub_82446490` | `XmaObject::Unlock` | Overridden | Decodes ahead and moves finished streams on. |
| `sub_825613F8` | `Voice::Worker` | Overridden | The voice chat library's worker (r3 the engine): signals its started event (engine +1304) and returns without running; in play it found no talkers and fed nothing. The engine itself is still made by `Voice::Init`. |
| `sub_820AEAF8` | `Movie::Play` | Overridden | r3 the movie, r4 the file. |
| `sub_820AE3C8` | `Movie::Start` | Overridden | r3 the movie. |
| `sub_820AE710` | `Movie::Stop` | Overridden | r3 the movie. |
| `sub_820AE780` | `Movie::Pause` | Overridden | r3 the movie. |
| `sub_820AE7E0` | `Movie::Resume` | Overridden | r3 the movie. |
| `sub_820AE968` | `Movie::GetState` | Overridden | r3 the movie: its state (the only one whose r3 the callers read). |
| `sub_820AE410` | `Movie::Release` | Overridden | r3 the movie. |
| `sub_820A0B40` | `CameraPass::Disable` | Wrapped | Per camera pass, in a loop over the passes: +588 = 0. The wrapper calls `hooks::NativeCameras_Disable`. |
| `sub_820AA160` | `CameraPasses::EnableForView` | Wrapped | A part of the draw step: the passes this frame draws (one player or split screen, the mirror in the cockpit and hood views, the reflection's faces in the cube's mode). The wrapper calls `hooks::NativeCameras_EnableForView`. |
| `sub_8209F998` | `CameraPasses::RecordBegins` | Wrapped | A part of the draw step: CameraPass::RecordBegin for each enabled pass in order. The frame state diff's wrapper calls `hooks::NativeCameras_RecordBegins` (`--native_cameras`). |
| `sub_8209F9F8` | `CameraPasses::RecordEnds` | Wrapped | A part of the draw step: CameraPass::RecordEnd for each enabled pass in order. The wrapper calls `hooks::NativeCameras_RecordEnds`. |
| `sub_820C93A8` | `CarScene::Update` | Wrapped | The scene's teardown after its ticks (DestroyB, assets released, destroyed, freed), else its models updated and 0x825F180C = 3; then UpdateA, and the accessories' update with no scene. Our C++ is `hooks::NativeScene_CarSceneUpdate`, called by frame_state_diff.cpp's wrapper. |
| `sub_820C5BA0` |  | Wrapped | Draws the cars. |
| `sub_82132438` |  | Wrapped | A part of the draw step. |
| `sub_821325C0` |  | Wrapped | A part of the draw step. |
| `sub_8212F5D8` |  | Wrapped | A part of the draw step. |

### `native_race_loading`

The race loading' set-ups, resets, small setters, copies and getters (`src/game/race_loading.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_8214F450` | `CourseSetup::OnCourseReady` | Overridden | 1 stores. |
| `sub_8214F460` | `CourseSetup::Begin` | Overridden | 6 stores. |
| `sub_8214FA98` | `CourseSetup::Start` | Overridden | Message 2, then a fade in of 5 passes from black (layer 0). Returns 5. |
| `sub_8214FB30` | `CourseSetup::WaitCourse` | Overridden | Message 3 and +9648 = 0 once the scenery, collision mesh, route and text are loaded and the data tables aren't loading; else the compiled-out print. |
| `sub_8214FC30` | `CourseSetup::WaitDraw` | Overridden | Once the archive queue is empty, a fade out of 15 passes (unless already black), +9648 = 1; once black, message 4, +9608 and +9648 = 0. |
| `sub_8214FD28` | `CourseSetup::Restart` | Overridden | State 3, message 3. |
| `sub_8214FD80` | `CourseSetup::EndTick` | Overridden | +9644 counted; message 50 once the scenery and car scene are loaded, the archive is idle, 3 ticks passed and layer 0 isn't fading; else CarScene::Update. |
| `sub_82245438` | `LoadingScreen::Run` | Overridden | r3 a screen (-1 the shown one), 3 and up nothing: UiMovie::Run(movie, 0). |
| `sub_82245618` | `LoadingScreen::Finish` | Overridden | UiMovie::FinishNamed(movie, its animation). |
| `sub_8228DF18` | `UiMovie::SetFrames` | Overridden | r3 a movie, r4, r5: each TXT chunk's +72 = r5, PRM and PIC = r4, up to TRM. |
| `sub_82290810` | (system request) | Overridden | When `[0x8280FE38]` and `sub_82290708` answer nonzero, `sub_8228FBC8` on it, returns 1; else 0. |
| `sub_8214F848` | `RaceMode::Leave` | Overridden | r3 the mode + 32, r4 a kind. With the course set-up in state 7 and sub_8220FC18 (the text) nonzero: initialized 0, race flag 0x8000 (kinds 0, 1, 4) or 0x10000 (2, 3, 5, 6) set, sub_8225E218 in play mode 6 at a stage not of type 1 (kind 4 always); 1. Else sub_8220FA68; 0. (Probably.) |
| `sub_8214F980` | `RaceMode::Reset` | Overridden | r3 the mode + 32: its machines' states 37 (machine_128648 24, the overlays 6), initialized 1, the race entries' last word 1, sub_8220FA80 on the text. (Probably.) |
| `sub_8214FA18` | `RaceMode::Resume` | Overridden | r3 the mode + 32: race flags 0x8000 and 0x10000 cleared, sub_8220FCA0 on the text, initialized 1. (Probably.) |
| `sub_82150580` | `RaceMode::NextMode` | Overridden | (as before) ... once the course set-up is done (35), RaceMode::ModeAfterRace (ours, called directly) answers into r3's answer. |  <!-- replaces (its last clause) --> |
| `sub_8228FBC8` | `SystemRequest::Answer` | Overridden | r3 the request: its debug lines (compiled out), then its kind's answer (recompiled). |
| `sub_82290708` | `SystemRequest::Check` | Overridden | The Xbox Live test's request: 0 when [0x826B7418] is outside [0x826B7404]..[0x82608ADC] (debug print) or the pad's bit ([0x826AA884]) isn't in both masks; else its kind's ([0x826B6574]: 0, 4109-4113) step (recompiled, r3 the request), 0 when kind 4112's is below 0; 1. |
| `sub_8214FE68` | `CourseSetup::Init` | Overridden | r3 the set-up: state 1; 11 rules: 1-0 Start; 1-2 Begin -> 3; 3-0 WaitCourse; 3-3 OnCourseReady -> 4; 4-0 WaitDraw; 4-4 -> 7; 7-44 -> 32; 32-0 Restart; 7-49 -> 37; 37-0 EndTick; 37-50 nothing -> 35; end ticks (+9644) 0. |

### `native_race_overlays`

The race overlays' objects (`src/game/race_overlays.cpp`, types in `src/game/race_overlays.h`): their constructors, resets and destructors, the small setters, and the overlay views' getters. The overlays' updates and recordings stay recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_8211EBB0` | `LightSprite::Reset` | Overridden | Its sprite state reset (points to (0, 0, 0, 1), flags 0, 0, 0, 1), +116 = 4, the point at +272 to (0, 0, 0, 1). |
| `sub_8211F220` | `LightSprite::LightSprite` | Overridden | `Overlay::Overlay`, vtable `0x820083D4`, w = 1 on its points. |
| `sub_8211F5F0` | `ModelSprite::Reset` | Overridden | Its sprite state (at +224) reset, then +336 = 9, +340 = 4, +344 = 9, +348 = 12, +352 = 0, +404 and +408 = -1, twelve points to (0, 0, 0, 1). |
| `sub_82122A40` | `ModelSprite::ModelSprite` | Overridden | `Overlay::Overlay`, vtable `0x82008478`, w = 1 on its points. |
| `sub_82123480` | `Overlay::SetTextures104` | Overridden | +104 = r4. |
| `sub_82125F38` | `CarOverlays::ClearViews` | Overridden | The 25 views at +4 = 0. |
| `sub_82126068` | `Overlay::Overlay` | Overridden | The base vtable `0x82008568`; the destructors call it to put it back. |
| `sub_82126278` | `ViewDesc::Clear` | Overridden | +0 and +4 = 0. |
| `sub_82126288` | `OverlayView::OverlayView` | Overridden | Vtable `0x82000A40`, +4 and +8 = 0. |
| `sub_82126478` | `OverlayView::WheelSlip` | Overridden | `sub_820BFFB8` on +4. |
| `sub_82126480` | `OverlayView::HasPoint` | Overridden | `sub_820D9A78` on +8. |
| `sub_8212ACC0` | `SmokeEmitter::SmokeEmitter` | Overridden | w = 1 on its ten points and its ten particles' points (720 bytes; particles at +240). |
| `sub_8212AD18` | `Smoke::~Smoke` | Overridden | Vtable `0x8200868C`, each of the 45 emitters' particles destroyed (`sub_820900C0`, last first), then `Overlay::Overlay`. |
| `sub_8212AE38` | `Particle::Particle` | Overridden | w = 1 on its two points (48 bytes). |
| `sub_8212B9F0` | `ParticlesB::~ParticlesB` | Overridden | Vtable `0x820086B8`, each of the 15 slots' particle destroyed (last first), then `Overlay::Overlay`. |
| `sub_8212BB98` | `Marker::Reset` | Overridden | Its sprite state (at +128) reset, the camera position (+272) to (0, 0, 0, 1), +288 = 1. |
| `sub_8212C580` | `Marker::Marker` | Overridden | `Overlay::Overlay`, vtable `0x820086EC`, w = 1 on its points. |
| `sub_8212D6F8` | `Sparks::Sparks` | Overridden | `Overlay::Overlay`, vtable `0x82008724`, w = 1 on the 200 sparks' points (144 bytes each from +128) and the 32 points after. |
| `sub_8215BDE0` | `RaceOverlays::Clear` | Overridden | The 25 overlays at r3 unset. |
| `sub_821262A8` | `OverlayView::Set` | Overridden | +4..+12 = the three words at r4. |
| `sub_82129438` | `Trail::SetLastPosition` | Overridden | +64144 = the point at r4. |
| `sub_8212A2D0` | `Smoke::SetVelocity` | Overridden | +32544 = the vector at r4. |
| `sub_8212B4D8` | `ParticlesB::SetPosition` | Overridden | +2784 = the point at r4. |
| `sub_8212BD78` | `Marker::SetCameraPosition` | Overridden | +272 = the point at r4. |
| `sub_8212CDC0` | `Sparks::SetPosition` | Overridden | +28944 = the point at r4. |

### `native_race_setup`

The race set-up's records (`src/game/race_setup.cpp`, types in `src/game/race_setup.h`): the racers' car records cleared, the racers' and the race data's entries reset, the stages and course record reset. The race set-up itself stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820CC248` | `Car::ResetDecals40` | Overridden | The 40 decals at r3 (car +288; 32 bytes each): scale 1, 1, image -1, the rest 0. |
| `sub_820CC998` | `Car::ResetDecals6` | Overridden | The same for the 6 decals at r3 (car +96). |
| `sub_820CCA18` | `Car::Reset1568` | Overridden | The car's options (+1568): bytes 0, 0, 5, 0, 0, 0, 1, 2, 1, 2, 0 and +12 = 0. |
| `sub_820CD368` | `Car::SetupVehicle` | Overridden | `Vehicle::SetupFromCar` (`sub_820C2608`) with r3 and r4 swapped. |
| `sub_820CD378` | `Car::Init` | Overridden | `Car::Clear`, then +3888 = 0, +3892 = 1. |
| `sub_820CD500` | `Car::ResetSettings` | Overridden | The car's settings (+16): nine halves at +0 = 0, bytes +56..+78 = 2, 2, 2, 2, 3, 7, fifteen 0s, 10, 0. |
| `sub_820CD590` | `Car::Clear` | Overridden | Its header cleared (+4 = -1), `sub_820CD3B8` on +1644 (r4 = 0), the settings, decals and options reset, the three slots at +1584 cleared. |
| `sub_820FF6A8` | `CourseBlock::Clear` | Overridden | 76 bytes: memset of 64, then +60..+72 = 0. |
| `sub_820FF958` | `RacerRecord::Init` | Overridden | `Car::Init`, then +3904, +3906 (halves), +3912, +3916 = -1, +3920 = 0.0, +3924 = 0. |
| `sub_820FFAC8` | `Racers::Reset` | Overridden | The 4 words after the 113 records (3936 bytes each) = 0, then each `RacerRecord::Init`. |
| `sub_821019B0` | `Stages::Reset` | Overridden | Memset of 1224; each of the 10 stages (80 bytes): +0 = 4, four (-1, 2) pairs at +44; then `CourseRecord::Reset` on +812. |
| `sub_82101EA8` | `RaceEntryPart::RaceEntryPart` | Overridden | A race entry's part (972 bytes): +792 = 0.0, +796 = 0. |
| `sub_821020F0` | `RaceEntry::Reset` | Overridden | A race entry (3936 bytes): +3908 = 1, the rest of its header 0; each of its 4 parts `sub_82102038` then +784, +788 = 12000; `sub_82101B18` on +3892. |
| `sub_82102158` | `RaceEntries::Reset` | Overridden | Memset of 381800, then each of the 97 entries' `RaceEntry::Reset`. |
| `sub_82102330` | `RaceData::ResetGlobal` | Overridden | `sub_82102278` on the race data ([0x826B580C], read live). |
| `sub_82102340` | `RaceData::RaceData` | Overridden | The 97 entries' (at +446056) parts made with `RaceEntryPart::RaceEntryPart` (vector constructor iterator). |
| `sub_82105E20` | `CourseRecord::Reset` | Overridden | `CourseBlock::Clear` on +332; the ten slots a free list (index i, next i + 1, the last -1); +40, +48 = 0, +42, +44, +46 = -1. |
| `sub_820CC1F8` | `Decal::SetScaleY` | Overridden | +4 = f1. |
| `sub_820CC200` | `Decal::Set8` | Overridden | +8 = f1. |
| `sub_820CC208` | `Decal::Set12` | Overridden | +12 = f1. |
| `sub_820CC218` | `Decal::Set20` | Overridden | The halfword +20 and bytes +22, +23 from one word. |
| `sub_820CC220` | `Decal::SetFlipped` | Overridden | +28 = r4. |
| `sub_820CD3B8` | `CarTuning::Reset` | Overridden | The tuning levels cleared, the flag kept as 0/1, +168 = 3, five (1, 0, 0) slots. |
| `sub_820CD9D0` | `CarDecal::FromBuild` | Overridden | A decal from a build's 36-byte entry (a negative scale stored positive, flipped). |
| `sub_820FF9B0` | `Racers::Add` | Overridden | A car's record added (ids 0-71); its index or -1. |
| `sub_820FFC08` | `Stages::AddRacer` | Overridden | A racer and word added to a stage (-1 the one at the count); the stage and its count read again for each word, as the original (a fifth pair's racer lands on the count). |
| `sub_82101780` | `Race::RivalLocation` | Overridden | Locations 14-19 plus 11-21 and the offset, else 8. |
| `sub_821017E8` | `RunningMean::Add` | Overridden | (mean x n + value x weight) / (n + weight), the game's float steps. |
| `sub_82101850` | `Time::Pack` | Overridden | Milliseconds packed: sign, minutes, seconds, milliseconds. |
| `sub_82101910` | `Race::AddRacer` | Overridden | Flags 0x1 / 0x80 for the first two, 0x400 with r5, then Racers::Add. |
| `sub_82101978` | `Race::AddStage` | Overridden | A stage of the type added (4: none). |
| `sub_82101A50` | `Stages::Clear` | Overridden | Stages::Reset keeping the last word (the race data's camera flags). |
| `sub_82101B18` | `Route::Reset` | Overridden | Course 0, route 20, and its ends (CourseRoutes::Get, Pairs::Last). |
| `sub_82101B98` | `Route::Set` | Overridden | Course, route (48: course + 20), and its ends. |
| `sub_82101EC0` | `Race::SetRoute` | Overridden | Route::Set on the race data's route. |
| `sub_82102018` | `Stages::SetRoute` | Overridden | Route::Set on a stage's route (-1 the current). |
| `sub_82102038` | `RaceEntryPart::Reset` | Overridden | A race entry's part reset (blocks cleared, a running mean of 0 counted once). |
| `sub_82102278` | `RaceData::Reset` | Overridden | The race data's route, racers, stages and entries reset; play mode 7, race mode 2. |
| `sub_82110A30` | `SaveStats::CountMode` | Overridden | The mode's race count and the streak in it (both capped at 9,999). |
| `sub_820CC1F0` | `Decal::SetScaleX` | Overridden | +0 = f1. |
| `sub_820FFAA8` | `RaceData::RivalCourse` | Overridden | The race data's +8: the course a rival met on the road is raced on (Race::SetUpRival's r3). |
| `sub_820FFBD8` | `Stages::SetWord4` | Overridden | r3 the stages, r4 a word, r5 a stage (-1 the one at the count, +800): the stage's +4. From RaceStates::NextStageTick (directly) and Race::SetUpRival. |
| `sub_82101C20` | `Race::StartPosition` | Overridden | r3 a route: its start place as a word. Routes 1-13 and 43-46 fixed places, 14-19 the course routes' entries 11, 13 ... 21 and 20-42 entries 0-22 (CourseRoutes::Get, its first place), any other (135, 0). |
| `sub_82101ED8` | `Racers::SetStart` | Overridden | r3 the racers, r4 the route, r5 the stage's type. With the racers' [2] set, the 16 traffic cars' records added (RacerRecord::Init, Car::SetModel 55-70, flag 0x4, Car::Refresh, 70.0 km/h, place 0); then the players' records (0x1, 0x80) start at the route's start position, they and the 0x2 ones at 0.0 km/h for stage types 2 and 3, else 70.0. Returns 1. |
| `sub_821021D0` | `Race::PlaceRacers` | Overridden | In race modes 0 and 4 the save's course record (by course and traffic: racers' [2] == 0) copied into the stages; then Racers::SetStart for the race's route and the current stage's type. |
| `sub_821000A0` | `CourseRoutes::Get` | Overridden | r3 out, r4 an entry 0-22: the 184-byte entry (`CourseRouteEntry`) from the game's table (the original builds the whole table on its stack each call): 5 places, the sections listed (to -1), a word (5,400, 8,000, 4,000, 12,000 for routes 0-7 in pairs, 2,000 for 8 on). Past the table the original runs. |
| `sub_820CD648` | `Car::SetModel` | Overridden | r3 the car, r4 the model: the spec's stock settings (the tuning reset with the turbo flag, final drive, forward gears, levels 0, 2-5, 20-21 (the torque split for drive types 2+), stock parts and slots, tires) and a random license plate (options bytes: class 5 within the small-car limits 2000 cc / 4700 / 2000 / 1700 mm, else 33; region, letter, four digits by rand); option byte 10 for models 56, 64-68, 70. |
| `sub_820CDA98` | `Car::FromBuild` | Overridden | r3 the car, r4 a `CarBuild` (2,808 bytes, race_setup.h): cleared, SetModel by the build's id, its ids, 6 + 40 decals (groups 0, 2, 4, 6-8, 10, 11 of twelve), final drive and gears 1-6 x (1 + 0.05 step), 23 levels (mapped), options, slots, tuning, wheels (`Params::FirstWheelOfModel` + which). |
| `sub_82112F00` | `Race::SetUpRival` | Overridden | r3 the course (48: by the item's location, 0-9 to 20, 22, 24, 25, 31, 33, 35, 37, 39, 41), r4 the item, r5 make the records: the rival's record made (flag 0x2) or found; the stage gets racer 0 and the rival; by race kind: 0 the route; 1 the rival's rivals in a chain made (0x302), word 4 1; 2 and 5 its rivals added (0x202, or found and flagged 0x800); 3 a stage for each rival's rivals on through the last's (0x302); 4 and 5 race mode 3 and the rival location's own route (type 1). The records' bytes the original leaves from its stack are 0. Returns 1. |
| `sub_82115F18` | `Race::SetUp` | Overridden | r3 the save, r4 the rival (-1 none): the save's +6112 48, the race data reset, rand % 10, play mode 1, race mode 2, the course variant (the save's mode); the player's car (the garage's selected one over a fresh car, +3892 from the options) added; traffic by mode (1: 2, 2: 1, else 3), the racers' [3] 5, the route; then day 1: the rolling start's car (model 11, its options set) on a stage; a rival: SetUpRival (made); else the event's list's records (its place, start, 0x300 while not found) and the first owned item as the rival (found). The course flags, the day's two route bits (0x820080B4), PlaceRacers, the route's race count (stats +5838) and CountMode. |

### `native_race_world`

The race world' set-ups, resets, small setters, copies and getters (`src/game/race_world.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82141F90` | `RoutePosition::ToMainRoad` | Overridden | Calls TrackRoute::ToMainRoad's C++ (`sub_820FA608`) directly and returns its answer. |
| `sub_821433C0` | `RaceEvent::PlaceStartsCurrent` | Overridden | PlaceStarts on the current event (r3 &the start kind, r4 &the place). |
| `sub_8216E408` | `RaceWorld::OnPausedTick` | Overridden | No stores. |
| `sub_8216E930` | `SortedList::Clear` | Overridden | SortedList::Clear (game/race_world.h). |
| `sub_82112120` | `SaveData::FirstUnsetFlag` | Overridden | The first clear bit of 0-5 of the save's +6092, or 6. |
| `sub_82116DA0` | `SaveData::AddDistance` | Overridden | r3 a save, f1 a distance: the selected garage car's +1888 becomes f1; the gain added to the save's +4908 and +6040 too. |
| `sub_8216E3F8` | `RaceWorld::OnLoad` | Overridden | TrackCollision::Load on `[0x826B5808]`. |
| `sub_8216E450` | `RaceManager::EntryOfRecord` | Overridden | r3 a racer record's index: the manager's entry made from it, or 0. |
| `sub_8216E510` | `RaceManager::ResetWorld` | Overridden | r3 the manager: each vehicle in use removed from the world, its slot 0; each AI driver reset; the track's collision world reset; the traffic clock 0x826B2A60 = 0.0 and +2948 = 0. |
| `sub_8216E948` | `SortedList::Insert` | Overridden | r3 the list, r4 a value, f1 its key: a node linked in by key from the last inserted. |
| `sub_8216EDC0` | `RoutePosition::StepToMainRoad` | Overridden | r3 a place, r4 slices, r5 a branch kind: stepped, put on the main road (slice kept), normalized with the kind's masks. Returns the normalize's answer. |
| `sub_8216F110` | `RaceWorld::Unload` | Overridden | In play mode 1's races 2 and 3 the player's trip added to save 0's distance (AddDistance); vehicles, AI drivers, the track's collision and the manager freed. |
| `sub_8216F1C8` | `RaceWorld::Abort` | Overridden | Vehicles, AI drivers and the manager freed, the machine's state 2. |
| `sub_8216F220` | `RaceWorld::Release` | Overridden | Each racer's vehicle's +2384 byte cleared. |
| `sub_8216F420` | `RaceManager::RefreshVehicles` | Overridden | Each racer's vehicle refreshed from its body. |
| `sub_821721F8` | `RaceManager::Stream` | Overridden | By the race mode: 2, 3 StreamCruise, 5 StreamTwoPlayers, 0, 1, 4, 6-8 StreamNear, above 8 nothing. |
| `sub_82172260` | (empty handler) | Overridden | The race world machine's empty handler. |
| `sub_82141AD8` | `RaceEvent::PlaceEntry` | Overridden | r3 the event, r4 the route, r5 &a list index, r6 a place, r7 &the step, r8 branch masks: the place normalized, the entry's start set to it, the place's slice stepped on. |
| `sub_82141E90` | `RaceEvent::Entry` | Overridden | r3 &a list index: the current event's list entry. |
| `sub_821422A8` | `RaceEvent::PlaceGroupSplit` | Overridden | r3 the event, r4 a place (word), r5 &the step, r6 &the group, r7 &the mode: the group's first half (rounded up) from the place, the rest from the mode's section start (0x82008D5C / 0x82008D30) on the main road. |
| `sub_821423C8` | `RaceEvent::PlaceGroupAt` | Overridden | r3 the event, r4 &a place, r5 the step, r6 &the group, r7 &both ways: the group from the place; both ways: (open + 2) / 2 forward, the rest backward from a step behind it. |
| `sub_82142500` | `RaceEvent::PlaceGroupAlternating` | Overridden | r3 the event, r4 and r5 two places (words), r6 &the step, r7 &the group: both on the main road, then the group's entries in turn at each. |
| `sub_82142D38` | `RaceEvent::PlaceGroupDefault` | Overridden | r3 the event, r4 &the step, r5 &the group: group 0 alternating at sections 284/218, group 1 at 153/107, groups 2 and 3 both ways from 44 and 66; others nothing. |
| `sub_82143120` | `RaceEvent::PlaceStarts` | Overridden | r3 the event, r4 &the start kind, r5 &the start place: from 40 m behind the start (main road), 2,000 m apart; the start kind (0-19) picks a mode and the player's group: placed both ways (modes 4, 5), split (a clear flag set, SaveData::FirstUnsetFlag) or forward; the other groups at their own places. |
| `sub_8216E708` | `RaceManager::BranchesMeet` | Overridden | r3, r4 two section branches (bytes): 1 for the same, the main road (0) or 29 as the second, a first of 0, 4-8, 11-14 or 29, and the pairs 1-(3,4,5,11,12), 2-(3,4,6,11,12), 3-(1,2,6,8,13); else 0. (`sub_8216E75C` is its jump table's case 1, made a function by the recompiler.) |
| `sub_8216E7C8` | `RaceManager::Neighbors` | Overridden | r3 the manager, r4 &an entry: other entries in use (0x1, not 0x4, 0x8, 0x20) on its section's branch within 500 m ahead (1), behind (2), both (3) by TrackRoute::Distance; 0 for none or no place. |
| `sub_8216F280` | `RaceWorld::ReleaseForStage` | Overridden | Every racer's vehicle +2384 = 0; for a current stage of type 2/3 (or play mode 6 and not type 1) the stage's racer pairs' vehicles +2384 = 1. |
| `sub_8216F478` | `RaceManager::Create` | Overridden | operator new (364,152 bytes) at [0x826C7D9C]: entries cleared (place, vehicle, record, +4 -1; traffic entries' +4 0), +2804 list -1, counts and the racers' and vehicle slots 0, the 300 sections' neighbor counts 0. |
| `sub_82170BE0` | `RaceManager::StreamTwoPlayers` | Overridden | The leading player (entry 1 when, with race flag 0x20 or 0x40, its route distance is past entry 0's), the windows from the faster speed: far 5 x speed + 250 / 280, near 2 x speed + 250 / 280, capped (800; then 770, 740/770); count 0, StreamOpponents and StreamTraffic (our C++, called directly; the window). |
| `sub_82170D20` | `RaceManager::StreamNear` | Overridden | The same around the first human entry (0x4), its windows by fmadds; the passes called directly. |
| `sub_82170E50` | `RaceManager::KeepItemCarPosition` | Overridden | The first racer whose record has flag 0x400: its body's position (RigidBody::Position, Vec4::Copy) to 0x826B5E94 (x, y, z). |
| `sub_821720C0` | `RaceManager::StreamCruise` | Overridden | StreamNear, then RaceManager::MoveUnseen (sub_82171CE8, our C++). |
| `sub_82172A80` | `RaceWorld::Tick` | Overridden | r3 the world's machine: when +9608 is set, with race flag 0x20 and a link side ([0x826B65D8] not 255) the side's player records' result +784 cleared, else sub_82172268; then Stream, AiDrivers::UpdateAll, TickVehicles, TrackCollision::Tick, RefreshVehicles. |
| `sub_82172BE8` | `RaceWorld::Init` | Overridden | r3 the world's machine: state 1, ticking (+9608) 0, or 1 in play mode 6 with the current stage's +76 (racers) 2 or more; its 24 rules added (StateTable::Add, `game::AddStateRules`): 1-0 OnLoad -> 2; 2-3 OnLoaded; 2-0 nothing; 2-4 -> 3; 3-5, 3-46 Release -> 7; 3-17 ReleaseForStage -> 7; 3-42 -> 24; 7-0 Tick; 7-28 Release; 7-29, 7-31, 7-58 -> 24; 7-44 Abort -> 32; 24-0 OnPausedTick (added twice); 24-29, 24-58, 24-31 -> 7; 24-44 Abort -> 32; 7-49, 24-49 -> 37; 37-0 nothing; 37-50 Unload -> 35. The functors' words the original never writes (its stack's) are 0. |
| `sub_82171950` | `RaceWorld::OnLoaded` | Overridden | The race data's 0x2000 for a stage of type 2 or 3 (play mode 6: any but type 1, the stage's racers held); Vehicles::Create, each of the 7 set up for record 0's car and taken out of the world; AiDrivers::Create, RaceManager::Create, AddRacers; each racer's vehicle reset for its car and placed (ClampPosition of its place, its record's start speed, lanes alternating but in race modes 0 and 1); 30 ticks of AiDrivers::UpdateAll, DriveCar into the input records, Vehicle::Tick, TrackCollision::Tick; each vehicle's trip from its record's +3920; ListRacers; 0x200; KeepItemCarPosition. |
| `sub_8216E590` | `RaceManager::GiveVehicle` | Overridden | r3 the manager, r4 an entry: a free vehicle (slot 0 or -1; SetUp if -1, else ResetForCar), placed at its record's start and speed for a stage racer (0x10; held at speed 0) or its place at 70 km/h (0x820098B4), input cleared, SpeedAndPlace, one PhysicsStep (tick 0x82609328), status update; flags 0x240, slot 1. r3 1, or 0 with none free. |
| `sub_8216F5D8` | `RaceManager::ResetVehicles` | Overridden | r3 the manager, r4 mark: count and both counts 0; each entry with a vehicle (records, then the 3 traffic) set up again, 0x200 if marked, slot 1, input cleared, AiDriver::Setup (its item, held), listed; traffic ticks 0. |
| `sub_8216FD10` | `RaceManager::ListRacers` | Overridden | Around the first human's vehicle's place: entries 0x20/0x80 taken back; humans key 0.0, 0x10/0x400 0.01, others by ground distance (slice centers, y 0) + 1.0 if BranchesMeet, else taken back; listed in key order if they have a vehicle; then the traffic in use. |
| `sub_8216F838` | `RaceManager::Refresh` | Overridden | As ListRacers (0x8 keyed first too), all counts 0; the vehicles past the 4th taken back; then up to 4: below 330 m (0x820098AC) given (stops when none is free) or kept, kept to 380 m (0x820098B0), else taken back; with the race data's 0x4000 the traffic taken out, else listed. |
| `sub_8216FFD8` | `RaceManager::StreamOpponents` | Overridden | r3 the manager, r4 the entry streamed around, f1 give, f2 keep: as Refresh's sort and give (a failed give prints and goes on); the opponents' count 0 first. |
| `sub_821703B8` | `RaceManager::StreamTraffic` | Overridden | r3 the manager, r4 the leader, r5 the other player or 0, f1 near, f2 drop: the race data's 0x4000 takes all traffic out; each traffic car's slot ticks counted (past 216,000 to 60), taken back past `drop` from both, else listed; unless 0x2000, every 90 ticks with room (traffic_allowed) a free entry gets a vehicle: `near` / slice length slices ahead of the leader (behind it when it's the wrong way round, or below 70 / 1.5 km/h without 0x1000: 1 - that, from the other player's place) on the main road, none if a racer is within 20 m; model by PickModel (race data's +827872 + its pick + entry), flags 0x242, lane by the leader's side of the road, placed at 70 km/h, started, AiDriver::Setup (no item). The original's search of the neighbor lists is never reached (it needs a negative count). |
| `sub_82171CE8` | `RaceManager::MoveUnseen` | Overridden | r3 the manager, r4 the human: with the course flags 0x10/0x20 the jumps of branch kinds 2/3 turned off by an entry already near their sections; the entries in the race take their vehicle's place (unseen ticks 0, slot ticks counted); the others count a tick, JumpSections, and step one slice once the slice time passes (slice length x 1.5428572, by the human's pace with four opponents, 0x10 and meeting branches; x 2.0, 0.8, 1.3 with neighbors ahead, behind, both). |
| `sub_821716B8` | `RaceManager::JumpSections` | Overridden | r3 an entry, r4 &the human's position, r5 &its branch, r6/r7 &the kind 2/3 flags: an entry whose item's location is 3 (not branch 12 or sections 79-86, 187-188, 191-192, 194, 251-253, 256-257) or 2 (not branch 11 or 46-52, 193-194, 197-198, 201-203, 258-261, 263-265) moved to section 194/201 (252/259 with the human on branch 1), unless on the human's branch within 2,500 m (6,250,000 squared, 0x82009910); the flag cleared. |
| `sub_82170F10` | `RaceManager::AddRacers` | Overridden | r3 the manager, r4 the race data's racers: BuildNeighbors; play mode 1 race mode 2: PlaceStartsCurrent (save +6108); each record's entry (AI starts: a stage's racers from the player's start, +1 slice each along the route or -1 on the main road on day 1; event racers at their event entry; others 30 slices apart back on the main road; traffic records listed in +2804); the 4 nearest under 330 m given vehicles 0-3 (humans first); up to 3 traffic cars (records' [2]) spread over 300 m ahead (0x820098A8, 15.0 0x820029A8) on the main road, flags 0x42. |
| `sub_8216EB60` | `RaceManager::BuildNeighbors` | Overridden | r3 the manager's +2952: for each section but branches 0 and 29, the other-branch sections (11 and 12 only with their own) not linked to it whose first or last slice center is within 20 m of its line (NearSegment); each list starts with the section, counts at +362952. |
| `sub_8216EA68` | `RaceManager::NearSegment` | Overridden | r3 a line (two points), f1 a distance, r4 a point: 1 when the point's foot is within the distance, past the start and before twice the length (the vector library's Sub, Normalize, Dot, ScaleTo, Add, Direction). |
| `sub_8216EF18` | `Traffic::PickModel` | Overridden | r3 a pick, r4 a branch: a model 0-15 from one of two 42-entry tables (branches 7, 8, 13, 14 the second). |
| `sub_82163CC8` | `RaceStart::Place` | Overridden | r3 the race states, r4 settle, r5 back on the main road: each stage racer placed (held for type 2/3 or race mode 8; lanes alternate): race mode 8 at the link's start (progress +7244 when linked, else 0x826B65DA), on the main road, in a lane it has, kept as its record's start; else from the player's place, the others 1, 2... slices on (along the route for types 1-3, the main road otherwise) or back on the main road; with settle 30 ticks (300 in play mode 6 but type 1) of driving. |
| `sub_82164188` | `RaceStart::PlaceRolling` | Overridden | r3 the race states, r4 settle: Place unsettled; then the stage's item cars (all AI on day 1 or for type 2/3) from the player's place 10, 12... slices ahead (all) or back on the main road at 70 km/h, lanes alternating, not held; settle: 30 ticks of the item cars. |

### `native_racer_controllers`

The racer controllers' set-ups, resets, small setters, copies and getters (`src/game/racer_controllers.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82102488` | `CarInputs::Destroy` | Overridden | No stores; calls `sub_8258C868`. |
| `sub_8215D538` | `RaceFlow::OnEnd` | Overridden | No stores; calls `sub_82102488`. |
| `sub_8215DAE0` | `RaceFlow::OnHold` | Overridden | No stores; calls `sub_8215D960`. |
| `sub_8215E808` | `RaceFlow::OnState7` | Overridden | No stores; calls `sub_8215E598`. |
| `sub_8209F478` | `Pad::IsConnected` | Overridden | r3 a mapper entry: the player's physical pad (the input owner's slot 9, then the manager's slot 5) has flag 0x1. |
| `sub_8209F4F0` | `Pad::IsWheel` | Overridden | r3 a mapper entry: the pad's capabilities subtype (+193) has 0x2. |
| `sub_821023E0` | `CarInputs::Create` | Overridden | Seven 20-byte car inputs from operator new into 0x826B5810, each cleared. |
| `sub_82102AF0` | `InputRecording::HasRoom` | Overridden | r3 the player: the recording's count (+1,080,000) under 54,000. |
| `sub_82102B30` | `InputRecording::Append` | Overridden | r3 a car input, r4 the player: copied to the end of the player's recording ([0x826B582C] + 1,080,004 x player) while it has room; 1, else 0. |
| `sub_8215D678` | `RaceFlow::OnSetUp` | Overridden | r3 the race flow: the car inputs made; unless the stage is of type 2 or 3 (or play mode 6 with the stage's +0 not 1) the flow's +9608 bit 0x1. |
| `sub_8215D960` | `RaceFlow::HoldAll` | Overridden | Every racer held by its AI driver (RacerControl::DriveByAi with 1). Returns 1. |
| `sub_8215D9B8` | `RaceFlow::AllByAi` | Overridden | r3 the race flow, r4 passed on: the players' cars (vehicle +6148 bit 0x1, 0x80) by RacerControl::DriveByAiWithPad with the player at +9612, +9616, the others DriveByAi held. Returns 1. |
| `sub_8215DAE8` | `RaceFlow::OnState16` | Overridden | State 16: HoldAll, or with the stage of type 2 or 3 (or play mode 6 not the first player's stage) `sub_8215D540` (every record cleared). |
| `sub_8215DB88` | `RaceFlow::OnState34` | Overridden | State 34: every racer by its AI driver, held unless the first player's car. |
| `sub_8215E598` | `RaceFlow::PlayersAndHeldAi` | Overridden | r3 the race flow, r4 the dispatcher: the players' cars by PlayerControl::Update (the second may pause only when the first didn't), the others held. Returns 1. |
| `sub_8215E668` | `RaceFlow::PlayersAndAi` | Overridden | As PlayersAndHeldAi; the others race when their racer's flags have 0x10 and not 0x4000. |
| `sub_8215E810` | `RaceFlow::OnState22` | Overridden | State 22: AllByAi, or `sub_8215E748` as OnState16 decides. |
| `sub_8215E8A8` | `RaceFlow::OnState23` | Overridden | State 23 (the race): PlayersAndAi or `sub_8215E748`; then the replay's end flag (race data +446,052 bit 0x20000) cleared and, while replaying (0x40), message 34 posted. |
| `sub_8216EEA0` | `AiDriver::Setup` | Overridden | r3, r4, r5 the racer's, the item id's, the hold flag's addresses: the driver reset, given the item's profile (none for a negative id), held (ResetControl) or started. |
| `sub_8215E748` | `RaceFlow::PlayersAndAiNoPause` | Overridden | r3 the race flow, r4 the dispatcher: the players' cars (vehicle +6148 bit 0x1, 0x80) by PlayerControl::Update with the player at +9612, +9616, neither allowed to pause; the others by RacerControl::DriveByAi, held only when their racer is out (flags 0x4000). Returns 1. |
| `sub_8215D738` | `RacerControl::DriveByAiWithPad` | Overridden | r4 the car, r5 stop, r6 the player (r3 not read): unless the race holds the records (flag 0x100), the car's record from AiDriver::DriveCar, with the player's map's button 5 (pressed: flag 0x40) and look stick (its source flag; through the look's dead zone and scale). |
| `sub_8215D8B8` | `RacerControl::DriveByAi` | Overridden | r3 the car, r4 stop: unless the race holds the records (flag 0x100), the car's record from AiDriver::DriveCar (its last two bytes 0). |
| `sub_8215E390` | `PlayerControl::Update` | Overridden | r3 the racer's record, r4 its car, r5 the player, r6 the dispatcher, r7 may pause: unless the race holds the records, a manual car's automatic gearbox off; the record cleared for a car marked 0x400 (+3888), else read by PlayerControl::ReadPad (wrapped), then replaced from the replay while one plays (InputRecording::Next; the pad's look and flags 0x40/0x80 kept; its end flagged 0x20000) or appended while recording (flag 0x20); in the career the first player's release of input flag 0x20000 counted (the race data's +827864). Returns ReadPad's answer (0 held or cleared). |

### `native_scene_target`

The scene target' set-ups, resets, small setters, copies and getters (`src/game/scene_target.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_8209B178` | `SceneTarget::RecordBoundTargets` | Overridden | No stores; calls `sub_8209AF68`. |

### `native_scenery_lists`

The scenery lists' set-ups, resets, small setters, copies and getters (`src/game/scenery_lists.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82145338` | `SceneryModel::ResetDrawState` | Overridden | 3 stores. |
| `sub_82146DD0` | `ModelList::LoadPoints` | Overridden | 24 stores; calls `sub_82146CD0`. |
| `sub_82146EF8` | `PassDescription::SetBillboardPass` | Overridden | 2 stores. |
| `sub_8256F6D8` | `SceneLights::RecordProjectors` | Overridden | 92 stores. |
| `sub_8209BE60` | `PassDescription::Set` | Overridden | +0 = r4, +4 = r6.|new |
| `sub_821460E0` | `ModelList::IsBEntryOn` | Overridden | r4 the entry: its bit in the race data's +24 (entries 0-2: 0x20, 0x40, 0x80; 3-7: 0x1-0x10; 8-11: 0x100-0x800).|new |
| `sub_821461E8` | `ModelList::IsCEntryOn` | Overridden | r4 the entry: play mode 5 none; 3 (and 4 at a stage of type 0) entry 24; else entry 0-23 when the course layout is its (4-11, 14, 15, 12, 13, 0, 1, 3, 2, 16-23), none with camera flag 0x80, and 16-23 only with 0x20 or 0x40.|new |
| `sub_821463A8` | `PointList::IsEntryOn` | Overridden | r4 the entry: none without race data, with camera flag 0x80 or play mode 5; race modes 4 and 7 entry n for course n (0-7); mode 3 entries 8-15 for courses 11-18, 16-19 for 21, 22, 19, 20.|new |
| `sub_82146848` | `ModelList::Release` | Overridden | Each model in list order: Model::Release, then its vtable slot 0 with 1 (the deleting destructor) when not null.|new |
| `sub_82146CD0` | `ModelList::Load` | Overridden | r4 a container: the list reset, then for each of its models (its first word, little-endian) a 448-byte scenery model (operator new, Model::Model, vtable 0x8200673C) loaded from its entry (DataFile::GetEntry, Model::Load) and put at the end; +0 the count.|new |
| `sub_8228C7F0` | `Race::CourseLayout` | Overridden | No arguments: the race's layout, or -1: mode (race +0xCA1F4) 8 by the course (+4: 16-19, 23, 23, 22, 23); modes 3, 4, 7 or a stage of type 1 (`sub_820FFD38`) by the course (0-7: 16-23, 11-22: 4-15); mode 2 by the flags at +20.|new |
| `sub_8256F4F0` | `VertexDeclarations::ForDepth` | Overridden | r3 a stream type: 11 gives `[0x8296DD30]`, others `[0x8296DD2C]`.|new |
| `sub_8257AD90` | `Recorder::RecordSceneLights` | Overridden | A chunk on the command list (`[0x8296DD78]`): command 7 (pixel c0-c62): the view (`0x8264EA00`, Matrix::Copy), the eye (`0x8264EA40`), the directions (`sub_82571500`, recompiled), the projectors; then 36. Returns the command's slot.|new |
| `sub_8257C660` | `Model::DrawShapeDepth` | Overridden | r4 the view-projection, r5 the world, r6 the shape, r7 the group (byte), r8 a mask, r9 a flag: nothing without meshes (+28) or out of view (IsShapeVisible); Recorder::RecordObject; a 2-slot queue entry (its own chunk); when the group has materials (the mesh's materials +8/+12): kinds 3 (the object's constants) and 4 (Model::RecordShapeDepth(model, shape, group 0/1, 0, mask, flag)), to the render queue (`[0x8296DD7C]` slot 4) with the key `[0x8296DD5C]` and f1 = minus the object's c3.z.|new |
| `sub_82146618` | `SceneryModel::DrawShape` | Overridden | r4 the view-projection, r5 the world, r6 the shape, r7 the depth pass, r8 pixel c76, r9 the c86 range, r10 the shared pair offset: nothing without meshes (+28) or out of view; two 3-slot entries (one chunk), Recorder::RecordObject, RecordSceneLights; per group with materials (Model::MaterialCount): kinds 3, 3, 4 (SceneryModel::RecordShape(model, shape, group, 1, r8, r9, r10)) to the render queue: group 0 with `[0x8296DD6C]` at minus the object's depth (its c3.z), group 1 with `[0x8296DD60]` at it; with r7, a 2-slot entry: 3 and 4 (Model::RecordShapeDepth(model, shape, 0, 1, 0, 0)) with `[0x8296DD68]`. 208-byte frame.|new |
| `sub_821468E8` | `PointList::Draw` | Overridden | r4 the entry, r5 the camera pass: its view-projection (+144) copied (memcpy) into a 512-byte frame at +288; model 0 (+436 = the list's +608 animations, +48 = +612 provider, +432 = 1) at each point of groups +616 to 2, model 1 at group 3's (16 bytes a point: x, y, z, the turn in degrees); a point with y below -1000 skipped; else identity, RotateY(w × 0.0174533), Multiply, RotateY(-pi/2), Multiply, MultiplyTranslation (the point, w 1), SceneryModel::DrawShape(model, +288, +80, 0, 0, 0, the range (10000, 50000, 0, 0), 0).|new |
| `sub_8257C430` | `Model::DrawShape` | Overridden | As SceneryModel::DrawShape with Model::RecordShape (r8, r9 only) and the groups tested by the mesh's material counts.|new |
| `sub_82145460` | `SceneryModel::RecordShape` | Overridden | r4 the shape, r5 the group, r6 set the shaders, r7 pixel c76, r8 the c86 range, r9 the shared pair offset: 0 without materials; one chunk: the vertex declaration (`sub_8256F2A8`), 2 or 3 streams, a skinned mesh's indices, samplers 0-3's state 28 (the mesh's +432), 16/20 = 4 and 36 = 3; each material: shaders (own pair, or shared + r9), vertex c9-c13 (texture colors, material animation), the model's slot 1 hook (shape, index, &c13, &blend), pixel c63-c67, the blend (table 0x82008DAC), group 0's 96/100, cull, textures (the provider's slot 5; animated through AnimationSet::CurrentFrame) with sampler states 0, 4 and 24 (the model's +432), environment textures (flags 0x2: slot 6, 0x4: slot 5, stage 6), c86/c76, the draw, c86/c76 put back (0x8264EA80, 0x8264EA90); samplers' 16/20 back to 1; 36. 304-byte frame (+80 blend, +84 header, +96 c67, +112 c64).|new |
| `sub_82571500` | `SceneLights::RecordDirections` | Overridden | r3 the constants (35 vectors): the 3 sun directions at 0x8296DDB0 normalized, 8 + 8 colors (0x8296DE40, 0x8296DEC0) copied, the 8 projector directions at 0x8296E040 normalized, their 8 colors (0x8296E0C0) copied. Normalized: xyz length's reciprocal square root with one Newton step, all four lanes scaled; zero length gives zeros; in the vector unit's own steps (flush mode on), bit for bit.|new |

### `native_sound_cues`

The sound cues' set-ups, resets, small setters, copies and getters (`src/game/sound_cues.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82105B48` | `SoundBankHolder::SoundBankHolder` | Overridden | 3 stores. |
| `sub_82117558` | `Sound::Start` | Overridden | 1 stores. |
| `sub_821178C8` | `BankPair::Release` | Overridden | 1 stores. |
| `sub_82118010` | `AudioManager::GetEngine` | Overridden | No stores. |
| `sub_825820C8` | `Emitter::Emitter` | Overridden | 59 stores. |
| `sub_82582B00` | `WaveBankHolder::WaveBankHolder` | Overridden | 4 stores. |
| `sub_82582B60` | `Listener::Listener` | Overridden | 14 stores. |
| `sub_821178D8` | `BankPair::SoundBank` | Overridden | The word at +76. |
| `sub_821176D0` | `Sound::Set3D` | Overridden | A copy between its arguments, field by field. |
| `sub_82117F70` | `AudioManager::SetListenerPosition` | Overridden | A copy between its arguments, field by field. |
| `sub_82117F78` | `AudioManager::SetListenerOrientation` | Overridden | A copy between its arguments, field by field. |
| `sub_82117F80` | `AudioManager::SetListenerVelocity` | Overridden | A copy between its arguments, field by field. |

### `native_stand_models`

The stand models' set-ups, resets, small setters, copies and getters (`src/game/stand_models.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820D8BE0` | `Wheels::SetTireTextures` | Overridden | PartModel::SetTexture on the front and rear tires with their grades, every pass. |
| `sub_820E7058` | `SceneWheels::SetTireGrades` | Overridden | The front and rear grades (r4, r5) into its record, Wheels::SetRecord, then SetTireTextures. |
| `sub_820DEF68` | `SceneParts::LightValue` | Overridden | f1 = the parts points' float after the headlights (+27664). |
| `sub_820D9C08` | `SceneModel::ApplyInterior` | Overridden | SceneInterior::SetRecord on its interior (+5068) with its interior record (+3804). |
| `sub_820E34A8` | `SceneInterior::SetRecord` | Overridden | The 120-byte record copied (memcpy) to +40 and to the copy at [+36] + 28. |
| `sub_820E6F68` | `SceneWheels::SetSizes` | Overridden | +104 = r4, +108 = r5, the front and rear sizes (12 bytes each in r6:r7 and r8:r9) into +76 and +88, then Wheels::SetRecord. |
| `sub_820E6FF8` | `SceneWheels::SetWord68` | Overridden | The wheels record's +68 = r4, then Wheels::SetRecord. |
| `sub_820E7010` | `SceneWheels::SetCaliperTexture` | Overridden | The calipers' texture (+88 of the record) = r4, Wheels::SetRecord and SetCaliperTexture. |
| `sub_82176BE8` | `GarageStage::FitAxles` | Overridden | Car::SetupVehicle of the car into a car data on the 1,968-byte frame; its two axles' first three floats into the stage's +6176 and +6192 (w 1.0). |
| `sub_82176F10` | `GarageStage::ReloadDecals` | Overridden | SceneModel::ReloadDecals on the stage's model. |
| `sub_82176F50` | `GarageStage::SetPart` | Overridden | The parts record's word for slot r4 (0 to 15; 6 and 7, 8 and 9 share; 13 none) = r5, then ApplyRecord. |
| `sub_82177038` | `GarageStage::SetInteriorClass` | Overridden | The interior's class (+3808): 0 below 3, 1 below 7, else 2. Not re-applied; returns the model. |
| `sub_821770A0` | `GarageStage::SetInteriorWord` | Overridden | Kind r4 1, 4 or 5: +3908, +3900 or +3896 = r5; then ApplyRecord. |
| `sub_82177120` | `GarageStage::SetWheelExtras` | Overridden | +4136 = r4, +4156 = r5, each given to the wheels (SetWord68, SetCaliperTexture). |
| `sub_82177180` | `GarageStage::SetTireGrade` | Overridden | The front (1), rear (2) or both (0) tires' grade (+4080, +4096) = r5; then SceneWheels::SetTireGrades. |
| `sub_82177210` | `GarageStage::SetInteriorLevel` | Overridden | +3908 = 0, 1 or 2 by r4 (below 3, below 6); +3912 = 0 below 1, else 1; then ApplyRecord. |
| `sub_821772A0` | `GarageStage::SetInteriorPair` | Overridden | The interior's part index (+3904) = r4, +3900 = r5; then ApplyRecord. |
| `sub_82177300` | `GarageStage::SetAccessory` | Overridden | The interior's accessory (+3916) = r4 and +3920 = r5, then SceneModel::ApplyInterior. |
| `sub_82177360` | `GarageStage::SetChoice` | Overridden | The interior's choice r4 (+3812 + 12 x r4) = (1, r5, r6); then ApplyRecord. |
| `sub_821773C8` | `GarageStage::ClearChoice` | Overridden | The interior's choice r4 off; then ApplyRecord. |
| `sub_82177420` | `GarageStage::SetDecalWord` | Overridden | +3736 = r4, then SceneModel::ReloadDecals. |
| `sub_82177470` | `GarageStage::SetLightsOn` | Overridden | r4 set: +4976 = 1, +4980 = 0.0; else +4976 = 0, +4980 = the parts' light value. Returns the model. |
| `sub_821774F8` | `GarageStage::SetAero` | Overridden | The car record's +3680 word (+3728) = r4; then ApplyRecord. |
| `sub_82177548` | `GarageStage::SetAero2` | Overridden | +3732 = r4; then ApplyRecord. |
| `sub_821775E8` | `GarageStage::SetWord5016` | Overridden | The model's +5016 = r4. |
| `sub_82177630` | `GarageStage::ClearLightKit` | Overridden | The light kit's group r4 (0 to 2, 3 all) texture word cleared, then SceneModel::ApplyLightKit. |
| `sub_821777F8` | `GarageStage::SetParts` | Overridden | Six parts record words from r4 to r9, the aero set's word 0, then ApplyRecord. |
| `sub_82177868` | `GarageStage::SetDecalA` | Overridden | Decal r4 (0 to 2: layer 2, 1, 0): r5, r6 (the flip), f1 and f2 (position), f3 (angle), f4 (size; its x mirrored by the flip). Returns the model. |
| `sub_82177928` | `GarageStage::SetDecalB` | Overridden | As SetDecalA on layers 5, 4, 3. |
| `sub_821779E8` | `GarageStage::AddSecondWheels` | Overridden | SceneModel::AddSecondWheels on the stage's model. |
| `sub_82177A28` | `GarageStage::ApplyWheelPaint` | Overridden | SceneModel::ApplyWheelPaint on the stage's model. |
| `sub_82177A68` | `GarageStage::SetWheelWord` | Overridden | The wheels record's +8 (+4076) = r4. |
| `sub_82177C98` | `GarageStage::SecondWheelsPending` | Overridden | The model's +5032. |
| `sub_821790C8` | `GarageStage::SetColor0` | Overridden | (f1, f2, f3, 1.0) into the car record's first paint color (+64), then SceneModel::ApplyPaint. |
| `sub_82179158` | `GarageStage::SetColor1` | Overridden | As SetColor0 on the second color (+80). |
| `sub_821791E8` | `GarageStage::SetColor2` | Overridden | As SetColor0 on the third color (+96). |
| `sub_82179278` | `GarageStage::SetColor3` | Overridden | As SetColor0 (+64), then SceneModel::ApplyWheelPaint. Never passed by the game. |
| `sub_82179308` | `GarageStage::SetColor4` | Overridden | As SetColor1 (+80), then ApplyWheelPaint. Never passed. |
| `sub_82179398` | `GarageStage::SetColor5` | Overridden | As SetColor2 (+96), then ApplyWheelPaint. Never passed. |
| `sub_82179428` | `GarageStage::SetSticker` | Overridden | Sticker r5 of area r4 (layer 6 x (area + 1) + slot; other areas the last group): its kind by the area, r6, r7, the position in r8:r9, f1, the size at the caller's r1 + 96. Returns the model. |
| `sub_8217BAA8` | `GarageStage::SetAeroSet` | Overridden | The selected garage car's body kit (Params::GetCarParts, AeroParts::Get82 of r4 + 1, on the 224-byte frame); the aero sets' entry (0x82009990, 24 bytes, by the model's block and r4) into the parts record (-1 kept; the fifth and sixth from r5, r6); +3768 = r4 + 1 when the kit's word +24 has 8. Then ApplyRecord. The aero set table has entries for blocks 0-17 only; with `--unlock_cut_cars` a cut car keeps its parts (word 6 = 0, then ApplyRecord). |
| `sub_8217BC20` | `GarageStage::SetWheel` | Overridden | Wheel r4 (0 the spec's stock wheel, above 178 the last; its model from the 179-entry table) on the front (1), rear (2) or both (0): the models, colors (hue, saturation and value / 255) and two floats into the record; the car's (r6) tire sizes (rim, width x 1000, profile x 100); FitAxles, SetSizes. Runs on the original's 3,120-byte frame. A negative r4 runs the original. |
| `sub_821CADC8` | `TuningScreen::StepSecondWheels` | Overridden | Not pending and step (+25244) 1: AddSecondWheels, step 2; else not pending and step 2: ApplyWheelPaint, step 0. |
| `sub_821CAF70` | `TuningScreen::SetTireGrade` | Overridden | Tire choice r5 (0 to 4) as grade 0, 1, 1, 2, 2 for r4 0 to 2; else nothing. |
| `sub_821DDE78` | `TuningScreen::PreviewWheel` | Overridden | The selected garage car copied into a car on the 4,016-byte frame (Car::Init, 1,880 bytes, flags +3888|= 1, Car::Refresh), then SetWheel. |
| `sub_8217DB98` | `GarageStage::MakeModel` | Overridden | Unless the stage has its model (+16): a record on its 4,384-byte frame (+80; cleared, constructed, reset, its block = r4), pool 7 claimed into the stage's +8 and set up from it; the model's +4296 and the stage's +6056 = r5, +16 = 1, `[0x826C7E88]`'s +20 = 1. The record's bytes its reset leaves are 0 (the original's were stack leftovers; the one the model keeps, the cockpit record's +20, is never read before it's set). |

### `native_strings_and_font` (tables)

More of the strings and font (`src/game/strings_and_font.cpp`): set-ups, resets, small setters, copies and getters, generated from SBX's code and checked against the recompiled functions.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_8210A888` | `Text::Draw` | Overridden | r4 the style, r5 the text: Font::Draw's C++ on the font.|moves from `native_strings_and_font (tables)` |
| `sub_8210AF20` | `Text::Load` | Overridden | Font::Load's C++ (pages 0-3), then Strings::Load (`sub_8210AA00`, files 0 and 15).|moves from `native_strings_and_font (tables)` |

### `native_track_collision`

The track collision' set-ups, resets, small setters, copies and getters (`src/game/track_collision.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820F84E0` | `TrackRoute::Prepare` | Overridden | r3 the route: +8 = 1 (loading), +0 = 0. |
| `sub_820F84F8` | `TrackRoute::Free` | Overridden | r3 the route: +8 = 0, its file VirtualFreed, +0 = 0. |
| `sub_820FF100` | `TrackCollision::Unload` | Overridden | r3 the collision world: `CollisionWorld::Clear` (`sub_820B8550`), the mesh and the route freed (their C++ called directly), the block at `[0x826B5808]` deleted. |
| `sub_820F6778` | `TrackMesh::InitScratch` | Overridden | r3 the mesh's 8-byte block: +0 = 0, +4 = an 8 KB block (VirtualAlloc 0x801000, 4). Returns the 8 KB block. |
| `sub_820F67C8` | `TrackMesh::Prepare` | Overridden | r3 the mesh: +8 = 1, +4 = 0, +0 = an 8-byte block (VirtualAlloc) set up by `InitScratch`. |
| `sub_820F6820` | `TrackMesh::Free` | Overridden | r3 the mesh: the block's 8 KB and the block VirtualFreed (+0 = 0), the file (+4 = 0). The state stays. |
| `sub_820F6890` | `TrackMesh::OnLoaded` | Overridden | `Archive::Load`'s callback (r6 the mesh): the file's section table (+4) and each entry made pointers (the count read again each entry, unsigned); +8 = 2. |
| `sub_820F68E8` | `TrackMesh::SliceKind` | Overridden | r3 the mesh, r4 a track position: its cell's slice's halfword +24 (30, 31, 32 give the position's flags 2, 4, 8). |
| `sub_820F6918` | `TrackMesh::SliceContains` | Overridden | r3 a slice, r4 its section's outline, r5 a point: 1 when the point's y is within 1000.0 of the slice's +20 (a NaN passes), its x and z within 250.0 of the corners' mean (each axis, then 62500.0 squared; the mean by fmsubs of 1/count), and on the inner side of each edge of the 3 or 4 corners (+12 to +18, +18 0xFFFF for 3; cross product at most 0.001). |
| `sub_820F6AC8` | `TrackMesh::FindSlice` | Overridden | r3 a section, r4 a slice or -1, r5 a point: the first slice holding the point among all (-1) or max(r4 - 4, 0) to min(r4 + 4, count) - 1; else -1. |
| `sub_820F6CF8` | `TrackMesh::ColorAt` | Overridden | r3 out, r4 a point, r5 a triangle, r6 the section's vertices, r7 its colors (5 bits a channel): the three vertices' (a quad's 0-1-2, or 2-3-0 when (p - v2) x (v0 - v2) is below 0.0) colors interpolated at the point into out's x, y, z, times 1/248 (`0x820067F8`). |
| `sub_820F7090` | `TrackPosition::CrossSection` | Overridden | r3 a track position, r4 the mesh, r5 a point: its slice looked for near where it was (from 0 when negative); out of the section's range, in the sections any link leads to; still out, from the section's last slice (before the start) or slice 0 (past the end); a slice left out of range becomes 0. Returns 1 when one was found. |
| `sub_820F71D8` | `TrackMesh::TriangleInSlice` | Overridden | r3 a section, r4 a slice, r5 a point, r6 1 to skip slow surfaces (kinds 4, 20 after 9 and up count as 0 and 20 as 4): the first of the slice's triangles (+0 count, +2 first; a quad when +6 isn't 0xFFFF) the point is inside in x and z (each edge's cross product at most 0.001), else -1. |
| `sub_820F7348` | `TrackMesh::TriangleNormal` | Overridden | r3 out, r4 a section, r5 a triangle, r6, r7, r8 the places (0-3) of vertices b, a, c: (c - a) x (a - b) as the game works it out (fmsubs), w 1.0, normalized by the vector unit (estimate and one Newton step, flush to zero; 0 stays 0), w 1.0 again. |
| `sub_820F7470` | `TrackMesh::QuadHeight` | Overridden | r3 out, r4 a section, r5 a quad, r6 a point: the halves 0-1-2 or 0-2-3 (by (v0 - p) x (v2 - p) above 0.0) and 1-2-3 or 0-1-3 (by (v1 - p) x (v3 - p)), their planes' heights at the point averaged (f1); out = their normals' mean, normalized with its w as it was. |
| `sub_820F76F8` | `TrackMesh::FindTriangle` | Overridden | r3 the mesh, r4, r5 out (the section's and triangle's addresses), r6 a point, r7 a track position: the triangle under the point in the position's slice, the slices 1, -1, 2, -2 from it (`0x820067E4`), the slices the section's links from this slice lead to, then for each link from within 2 slices (target section not negative) its slice (unless it leaves from this one) and the slices beside it. Returns the slice found in (a link's slice zero-extended), else -1. |
| `sub_820F7980` | `TrackMesh::GroundHeight` | Overridden | r3 the mesh, r4 a point, r5 a track position, r6 color out (0, 0, 0, 1 first) or 0, r7 normal out (0, 1, 0, 1 first) or 0: the triangle under the point (`FindTriangle`; the slice as a halfword, -1: none, returns -1); slow surfaces (4, 20) look for another triangle in the slice and beside it, else the height is 0.02 lower; the height from a quad with flag +10 bit 0 (`QuadHeight`) or the triangle's plane, plus 0.005; within 100.0 of the point's y: y set, the color (`ColorAt`) and the normal (normalized again; its w the estimate) written, the surface kind returned; else -2. |
| `sub_820F7F70` | `TrackPosition::FindCell` | Overridden | r3 the mesh, r4 a track position, r5 its point: section -1 runs `sub_820F7DC8` (full search, recompiled) and returns 0; else its slice, then +1, -1, +2, -2, +3, -3 (within the section); past the end or at or before the start, the slice stored and `CrossSection`; else a cell any link leads to; then a slice of the sections the position's section links to (`FindSlice` near the link's slice, else all, confirmed by `SliceContains`). Only a slice left at 0xFFFF runs `sub_820F7DC8` (-1) then `sub_820F7D10` (-2), else the slice put back (-3). Returns 0 otherwise. |
| `sub_820F8350` | `TrackPosition::Update` | Overridden | r3 a track position: `FindCell` on the mesh `0x826B57FC`; the point 0.5 higher and `GroundHeight` (color +32, normal +48; y put back when it returns -1 or less); +82 = 1 for kinds 4 and 20, or 2, 4, 8 for the cell's kinds 30, 31, 32; then `TrackRoute::Follow` (`sub_820FB560`, recompiled) on `0x826B57F0` with the route position before (+4, a word on its 144-byte frame's +80). |
| `sub_820F8458` | `TrackPosition::Init` | Overridden | r3 a track position: `TrackRoute::Point` (`sub_820FA740`) into its point; its cell from the route slice's word +32 (the section's +124 + 84 x slice); +80, +82 = 0; `TrackPosition::Update`. |
| `sub_820FBFE0` | `WallQuery::AddCell` | Overridden | r3 a wall query, r4 a cell (section, slice): 0 when listed (+112, count +108), else added at +112 + 4 x count and 1 (no limit checked). |
| `sub_820FC058` | `WallQuery::GatherCells` | Overridden | r3 a wall query, r4 the mesh: +108 = 0; for each of the current copy's lower corners (half its slot 11, signed), its track position (slot 21) gives a cell added with `AddCell`; when new, the slices before and after it (within the section) and the cells of the section's links from it or them. Returns +108. |
| `sub_820FC1B0` | `WallQuery::AddHit` | Overridden | r3 a wall query, r4 surface bits: the world's next hit record (`sub_820B8B28` the room; past it the last record again): the query's point, normal, push, depth and depth again x 1.05, the bits, +60 the key (+104), +64 the time (+4). Returns the room. |
| `sub_820FC298` | `WallQuery::CornersThroughWall` | Overridden | r3 a wall query: for each corner of the box (the order `0x8200689C` for the first 8), its move from the previous copy: skipped when it didn't move in x and z, isn't moving into the wall, ends in front of it, or started beyond its reach (move x 1.1 past the plane); its place pushed back onto the wall, when between the wall's ends, is a hit (`AddHit`, 0x01000000). Returns 1 when one was. |
| `sub_820FC528` | `Segments::Intersect2D` | Overridden | r3 four point pointers (a, b, c, d), r4 out: 0 when a-b and c-d don't cross in x and z (bounds, then sides), else 1 with out's x and z the crossing (around the four points' mean, 0.25). |
| `sub_820FC740` | `WallQuery::ModeSkips` | Overridden | r3 &the template shape's word +112: 1 when it's 2; by the race mode (race data +827892): 1 below 3, for 6 and above 8, and for 5 unless `[[0x826C7D90] + 6100]` is 1 or 3; otherwise 0 when the stage flags (race data +446052) have 0x20 or 0x40, else 1. |
| `sub_820FD9F8` | `WallQuery::TestCell` | Overridden | r3 a wall query, r4 the mesh, r5 a cell: for each of the slice's walls (+4 count, +6 first, 8 bytes from the section's +80): skipped when it has a kind `IgnoresWall` leaves out, or is in the tested list (+628, 6 bytes, searched up to min(+624, 128), added while +624 is below 128); its ends (+16, +32), direction (`sub_82291C40`; zero length skipped), its negation, the level normal (up `0x82628200` x direction, vector unit), the ends along it and the plane's distance; `CornersThroughWall`, else `EdgesAcrossWall` (recompiled; its 256-byte frame kept so that runs as under the original). |
| `sub_820FDD00` | `TrackCollision::QueryWalls` | Overridden | r3 a wall query, r4 the mesh: +624 = 0, `GatherCells`, then `TestCell` on each cell (+108 read again each time). |
| `sub_820FEA48` | `TrackCollision::Ground` | Overridden | r3 a ground result, r4 a point, r5 a track position: without one, flat ground (up `0x826281D0`, depth = the point's y, 0x04000000). Else the point 0.5 higher; its last height and kind when x and z equal the position's last, else `GroundHeight` (normal into the position's +48) and the position's point updated. With a kind: +80 = it, the result's normal and copy, +48 the kind, depth = y - height (+0.005 for 4, 20); without: up, 0.0, 0x04000000, the position's point = the point. Returns 1. |
| `sub_820FEC00` | `TrackCollision::GroundCallback` | Overridden | The world's +8 (Vehicle::ProbeGround): `Ground`, then the result's +48 &= 0x80FFFFFF. Returns 1. |
| `sub_820FEC48` | `TrackCollision::ResetWorld` | Overridden | `CollisionWorld::Reset` (`sub_820B8480`), then the surface values for 0x02000000, 0x01000000, 0x04000000: C 0, 0, 0; D 0, 1, 1; A 0, 0.5, 0.25; B 0, 0, 0 (`sub_820BC1F0`, `sub_820BC238`, `sub_820BC160`, `sub_820BC1A8`). |
| `sub_820FED20` | `TrackCollision::GroundHits` | Overridden | The world's second query (r3 hit records, r4 the shape): for a box (vtable `0x82002B10`; other shapes run the original): records +48 = 0.0, its type (slot 4), its lower corners (`BoxShape::LowerCorner`, order 0, 2, 1, 3) each against the track position of its place (slot 21), the lowest; when below its last height, `Ground` under it (result on its 384-byte frame's +224); in the ground, one hit: point, normal, copy, depth 0.01 - result, surface, key 0. Returns 1 when the world's room is above 0, else 0. |
| `sub_820FF148` | `Racers::CarsCollide` | Overridden | r3 the racers (race data +48): 0 when the count (+444768) is 1 or a record's car +3888 has 0x8, else 1. |
| `sub_820FF1A0` | `TrackCollision::Tick` | Overridden | Once the mesh and route are loaded: `CollisionWorld::Update` (`sub_820B9158`, f1 `[0x825F3204]`, 0.0 when the cars don't collide); for each racer (`[[0x826C7D9C] + 2868 + 4i] + 20`, `Vehicle::Get`): +6152 = 0, then per contact (`[+340] + 240`, `sub_820B8BA0` with -1) bit 1 for another object, else bit 2 and +6236 = `sub_820B8B98`'s f1 (a bare `blr`: the f1 `CollisionWorld::Update` left); +6240 counts ticks with +348 0, else after 10 or more bit 4 and +6232 = the count, +6240 = 0. |
| `sub_820FF300` | `TrackCollision::WallHits` | Overridden | The world's first query (r3 hit records, r4 the shape record): a wall query on its 1,584-byte frame (+80), w's set, `CollisionShape::UpdateBounds`, records' first +64 and the query's time = 2.0, count 0; `QueryWalls` on the mesh. Returns the count. |
| `sub_8216E4A0` | `Race::RacerCount` | Overridden | `[[0x826C7D9C] + 2924]`. |
| `sub_820FC7D0` | `WallQuery::EdgesAcrossWall` | Overridden | The box's edges (slot 15) but 1, 3, 9 and 10, each from its last place to this one (slot 12 on the previous and current shapes) against the query's wall: passed over when beyond the wall all along or moving away; where the edge's new place crosses the wall's line (`Segments::Intersect2D`) an end that went through is the hit (the deeper), else the wall's ends inside the box's side faces (slots 13, 14; all but 1 and 4), moved out by the edge's face (0 and 5: face 2; 2 and 6: 0; 4 and 7: 3; 8 and 11: 5) × 4.8 and crossed with the edge, push from the crossing (`Vec3::Direction`); not crossing, the edge's move normalized as the push and the wall's ends moved back by it; the hit (`WallQuery::AddHit`, 0x01000000) at the edge's mean height. Returns 1 when one hit. `game/track_collision.cpp` (`--native_track_collision`). |

### `native_track_route`

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_820AB3C0` | `TrackRoute::ToIndex` | Overridden | r3 a place (packed): its index over all sections' slices in the table's order (the route read from `0x826B57F0`). A section past the last counts as the last with its slices added; below 0 as section 0. |
| `sub_820AB450` | `TrackRoute::FromIndex` | Overridden | r3 an index: the place (packed) holding it, kept on the route (past the end, the last section's slices added back; the slice clamped to its section). |
| `sub_820F8300` | `TrackRoute::ClampPosition` | Overridden | r3 out, r4 a place (packed): the place through the linear index and back: a slice past its section's end lands in the next section in the table's order (not by links). Returns out (`sub_820ABD60` reads it). |
| `sub_820F8548` | `TrackRoute::LanePoint` | Overridden | r3 the route, r4 out (x, y, z, 1), r5 a place, r6 a lane (kept below the slice's lane count): the slice's center moved across the road (side direction +36, +40) by (lane - (n - 1) / 2) / n of the width; y the center's. |
| `sub_820F8600` | `TrackRoute::LinkDistance` | Overridden | r3 the route, r4 the place to reach, r5 the place to search from, r6 in and out the distance, r7 the depth: when the search place's section links to the target's (any of its 12 links) and that one links back, adds (link's slice - target's slice - back link's slice, plus 1 for a forward back link, minus 1 for a back one) slices; else through each link (not -1, not to its own section) whose section links back, one level less deep (the back link's slice read from the searching section's links at the found index). Written only when found; returns 1 then. |
| `sub_820F8800` | `TrackRoute::LaneAt` | Overridden | r3 the route, r4 a point, r5 a place: the lane the point is in (its offset across the road over the width plus 0.5, times the lanes' count, toward zero; 0 at or below 0, the last lane at or above 1; 0 for one lane). |
| `sub_820F88D0` | `TrackRoute::Link` | Overridden | r3 the route, r4 a section, r5 a link: the link's section; for none, link 0 (links 0 to 2) or link 3 (the others); for none there too, the section itself. |
| `sub_820F8938` | `TrackRoute::StepBack` | Overridden | r3 the route, r4 a place: into the previous section by back links 5, 4, then 3 (5 and 4 only to a section not of kinds 1 or 3, not branch 7, 13 or 29, with a back link of its own); the slice plus the new section's slices. 1 when taken. |
| `sub_820F8A28` | `TrackRoute::StepForward` | Overridden | r3 the route, r4 a place, r5 &the section's slices: into the next section by forward links 2, 1, then 0 (2 and 1 not to kinds 2 and 4); the slice less the count. 1 when taken. |
| `sub_820F8AB0` | `TrackRoute::BranchesMatching` | Overridden | r3 the route, r4 out (section, link pairs), r5 a section, r6 &a mask: the forward links whose section isn't of kind 2 or 4 and whose branch's bit (slw: none from 32 on) is in the mask. Returns their count. |
| `sub_820F8B38` | `TrackRoute::StepAlongPath` | Overridden | r3 the route, r4 a place, r5 &the slices' count, r6 a path (halfwords ending with a negative one): into the first path section a forward link leads to; the slice less the count. 1 when found. |
| `sub_820F8BC8` | `TrackRoute::LinkLane` | Overridden | r3 the route, r4 a place, r5 &a link, r6 &a lane: the signed byte at the section's +76 + 8 x link + lane (the lane on the link's other side); -1 when the link is none. |
| `sub_820F8C18` | `TrackRoute::SpecialSection` | Overridden | r3 the route, r4 a place: for sections 293, 230, 156, 20, 39 and 77, 0 to 5 in that order when the section is of kind 4 and the slice's byte +57 is 4; else -1. |
| `sub_820F8CC8` | `TrackRoute::SliceTest` | Overridden | r3 the route, r4 a place: by the section's kind: 1 and 2, whether the slice's mesh section (+32) is the first slice's; 3, the slice's kind (+57) isn't 3; 4, it is 4; others 0. |
| `sub_820F8D78` | `TrackRoute::IsMainRoad` | Overridden | r3 the route, r4 a place: 1 for a section not of kinds 1 to 4 and not branch 7, 8 or 29. |
| `sub_820F8DD0` | `TrackRoute::SectionOutcode` | Overridden | r3 the route, r4 a point, r5 a section: the point against the section's bounds (+4 to +24) widened by 20.0 (`0x82002520`): bits 1/2 x below/above, 4/8 y, 16/32 z. |
| `sub_820F9158` | `TrackRoute::Distance` | Overridden | r3 the route, r4 a place, r5 another: f1 the distance in meters (slices times the file's +8): in one section the slices' difference; else `TrackRoute::LinkDistance` two deep from the second's slice; 10000.0 (`0x820027CC`) when not linked. r3 not kept (its callers read only f1). |
| `sub_820F9200` | `TrackRoute::NormalizeBack` | Overridden | r3 the route, r4 a place: while the slice is negative, `TrackRoute::StepBack`; with none, slice 0 (or (0, 0) for a negative section) and 0. |
| `sub_820F9280` | `TrackRoute::StepForwardMasked` | Overridden | r3 the route, r4 a place, r5 &the slices' count, r6 branch masks (words ending with 0): the first mask with a matching branch gives the next section (its first match); none, `TrackRoute::StepForward`. |
| `sub_820F9328` | `TrackRoute::StepForwardLane` | Overridden | r3 the route, r4 a place, r5 &a lane, r6 &the slices' count: the forward link (0 to 2, kinds 1, 3 and 4 not taken) whose lanes (the linked sections' first slices' lanes added in link order) hold the lane; the lane carried over (`TrackRoute::LinkLane` in the new section; none: the last lane for link 0, else 0; kept below the lanes). With none, links 2 to 0 to a section not of kinds 1, 3 or 4, onto its last lane. |
| `sub_820F94E0` | `TrackRoute::StepForwardLaneMasked` | Overridden | As `StepForwardLane` with branch masks (r7): per mask, its first match taken when the lane is within the lanes up to its link or it's the only match. |
| `sub_820F9648` | `TrackRoute::SlicePoint` | Overridden | r3 out (x, y, z), r4 which, r5 a section, r6 a slice (the route read from `0x826B57F0`): 0 and 3 the center, 1 and 2 the two edge points (the tables at +124 + 84 n and + 96 n), 4 the center's half-sum; 5 to 16 a point 3.0, 1.5, 1.2, 2.0, 2.5 or 5.0 m from an edge or the center toward the other edge or out to an edge (the unit vector `sub_820F8E80`, recompiled, on a frame of ours); others nothing. |
| `sub_820F9D88` | `TrackRoute::NormalizeForward` | Overridden | r3 the route, r4 a place, r5 branch masks or 0: while past the section's end, `StepForwardMasked` (masks) or `StepForward`; with none, the last slice (or (0, 0) for a negative section) and 0. |
| `sub_820F9E38` | `TrackRoute::NormalizeForwardPath` | Overridden | r3 the route, r4 a place, r5 a path or 0, r6 branch masks: forward along the path (`StepAlongPath`, else `StepForward`), then `NormalizeForward`. |
| `sub_820F9EC8` | `TrackRoute::Normalize` | Overridden | r3 the route, r4 a place, r5 branch masks or 0: 1 when on the route; else with its section on the route, back then forward; 0 (the place kept when it ended on the route, else (0, 0)). |
| `sub_820F9FD8` | `TrackRoute::NormalizePath` | Overridden | As `Normalize`, forward by `NormalizeForwardPath` (r5 a path, r6 masks). |
| `sub_820FA0F0` | `TrackRoute::NormalizeLane` | Overridden | r3 the route, r4 a place, r5 &a lane: past the end, `StepForwardLane` until in a section, else `Normalize`; before the start, `NormalizeBack`, (0, 0) when that fails off the route. No check of the section's range first. |
| `sub_820FA230` | `TrackRoute::NormalizeLaneMasked` | Overridden | As `NormalizeLane` by `StepForwardLaneMasked` (r6 masks) first, then `NormalizeLane`; a section off the route gives (0, 0). |
| `sub_820FA388` | `TrackRoute::TakeBranch` | Overridden | r3 the route, r4 a place, r5 &n: 1 when on the route; past the end, the n-th forward link counting 2 to 0 (2 and 1 to kinds 2 and 4 after the others); before the start, the n-th back link 5 to 3 (5 and 4 to sections with a back link not of kinds 1 or 3), then 5 and 4 to kinds 1 and 3; then `Normalize`. 0 with no n-th. |
| `sub_820FA608` | `TrackRoute::ToMainRoad` | Overridden | r3 the route, r4 a place, r5 keep the slice: up to 10 sections ahead then up to 10 back (`Normalize` with the default mask list at `0x82008948`: 0xDFFFFE7F, 0) to the first main-road section (`IsMainRoad`); r5 set, the slice moved back by the slices stepped; the place written and `Normalize`'s answer returned; 0 and nothing written with none. |
| `sub_820FA740` | `TrackRoute::Point` | Overridden | r3 the route, r4 out (x, y, z, 1), r5 a place: the slice's center of the place normalized in a copy (nothing written when off the route). Returns the normalized section (halfword). |
| `sub_820FA8B0` | `TrackRoute::PathDistance` | Overridden | r3 the route, r4 a place a (packed), r5 b, r6 a path, r7 its length: f1 the distance from a to b along the path, 3D center to center (`vmsum3fp` then `fsqrts`): for each path entry after the first, the slices stepped (normalized) to where the next section links back to the current one, then over the current section's link to it; stops at the path's last entry that is b's section; then from the lesser slice to the greater in the lesser one's section. Loops forever on data whose steps never meet (as the original). |
| `sub_820FAD58` | `TrackRoute::AlongSlice` | Overridden | r3 the route, r4 a point, r5 a place, r6 its slice: 0 within a slice's length of the center along the road (+44, +48), 2 behind, 1 ahead (the original's next-slice normalize and null-record test can't change the answer: not made). |
| `sub_820FAE68` | `TrackRoute::Locate` | Overridden | As `LocateShoulder` without the shoulders: 0, 1, 2, 5, 6. |
| `sub_820FAF10` | `TrackRoute::LocateShoulder` | Overridden | r3 the route, r4 a point, r5 a place, r6 its slice: `AlongSlice`'s 1 or 2; else across the road (+36, +40): 5 below -(left margin +16) - width/2, 6 above right margin (+20) + width/2, 3 below -(width/2 + 0.5), 4 above width/2 + 0.5, else 0. |
| `sub_820FAFE0` | `TrackRoute::NoteShoulder` | Overridden | r3 the route, r4 a point, r5 a place, r6 in and out the best place, r7 in and out its squared distance: `LocateShoulder` for the place; on a shoulder (3, 4) and nearer the center (squared, 3D) than r7, r6 and r7 updated. Returns where. |
| `sub_820FB098` | `TrackRoute::OnSlice` | Overridden | r3 the route, r4 a point, r5 a place, r6 out the score or 0: 1 when within the section's bounds (`SectionOutcode`) and on the slice between its margins (`Locate`); the score the squared height (0 below 9.0, `0x8200681C`) plus 10.0 for kinds 1 to 4 (`0x82001FB0`) plus the squared distance in x and z. |
| `sub_820FB560` | `TrackRoute::Follow` | Overridden | r3 the route, r4 a place, r5 a point, r6 the place before: up to six steps from the place (`NoteShoulder`): 0 done; 1, 2 the next or previous slice; 3 to 6 the section beside (link 6 left, 8 right) in the place's own section, else its next branch (`TakeBranch`, the slices stepped added). Then the best shoulder, else the full search (`sub_820FB190`, recompiled, its place on a frame of ours) when its slice is within 10 m in height (100.0 `0x82002A10`). Once a tick per track position (`TrackPosition::Update`). r3 not kept (not read). |
| `sub_820FB768` | `TrackRoute::LocateAt` | Overridden | r3 the route, r4 a point, r5 a place: `LocateShoulder` with the place's own slice. |
| `sub_820F8E80` |  |  | r3 out, r4 a, r5 b: out = (a - b) normalized (vector unit, 0 stays 0), f1 its length. From `TrackRoute::SlicePoint` (points 5 to 16), `sub_820FA7D8`. |
| `sub_820FB190` | `TrackRoute::FullSearch` |  | r3 the route, r4 in and out a place, r5 a point, r6 the place's section, r7 the section before: the nearest slice holding the point (`TrackRoute::OnSlice`'s score) among the linked sections, the section before's, then all. Only caller `TrackRoute::Follow`, when its steps find nothing. |

### `native_track_zones` (tables)

More of the track zones (`src/game/track_zones.cpp`): set-ups, resets, small setters, copies and getters, generated from SBX's code and checked against the recompiled functions.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_822889F0` | `TrackZones::TrackZones` | Overridden | 70 stores. |

### `native_tuning_pages`

The tuning pages' set-ups, resets, small setters, copies and getters (`src/game/tuning_pages.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_821F50F8` | `DecalImages::RestoreStickerMovie` | Overridden | No stores; calls `sub_82205FA0`. |
| `sub_821FC6A0` | `TuningScreen::SetUpVinylBusyIcon` | Overridden | 5 stores. |
| `sub_82205FA0` | `DecalImages::RestoreMovieTexture` | Overridden | No stores; calls `sub_821F6CD8`, `sub_82202780`. |

### `native_tuning_screen`

The tuning screen' set-ups, resets, small setters, copies and getters (`src/game/tuning_screen.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_821FC1C0` | `TuningScreen::DebugLayerSet` | Overridden | No stores. |
| `sub_821FC240` | `TuningScreen::DebugEditPosition` | Overridden | No stores. |
| `sub_821FC2B8` | `TuningScreen::DebugEditView` | Overridden | No stores. |

### `native_type67_modes`

The type67 modes' set-ups, resets, small setters, copies and getters (`src/game/type67_modes.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82178328` | `GarageStage::ResetPose` | Overridden | 14 stores. |
| `sub_82179E58` | `CameraPreset::CameraPreset` | Overridden | 15 stores. |
| `sub_8217E808` | `GarageCamera::Init` | Overridden | 3 stores; calls `sub_8217B770`, `sub_8217E1C0`. |
| `sub_82184340` | `Dialog::OpenMovies` | Overridden | No stores; calls `sub_8211E9C8`. |
| `sub_821B9708` | `ControllerOptions::OnLeft` | Overridden | 2 stores; calls `sub_82292D70`. |
| `sub_821BABA8` | `ControllerOptions::Open` | Overridden | 1 stores. |
| `sub_8222FA58` | `Type6Dialog::Shown` | Overridden | 1 stores. |
| `sub_82231C80` | `Type6Screen0::OnLeft` | Overridden | 3 stores; calls `sub_82292D70`. |
| `sub_8223DDA8` | `PanelScreen::InitWords` | Overridden | 2 stores. |
| `sub_8223F558` | `Type7Dialog::Shown` | Overridden | 1 stores. |
| `sub_82241948` | `Type7Screen0::OnLeft` | Overridden | 3 stores; calls `sub_82292D70`. |
| `sub_82274630` | `ScreenMachine::Wait` | Overridden | 1 stores. |

### `native_vehicle_accessors`

The vehicle accessors' set-ups, resets, small setters, copies and getters (`src/game/vehicle_accessors.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82098DE8` | `RigidBody::Force` | Overridden | No stores. |
| `sub_820B65A0` | `Contact::Position` | Overridden | No stores. |
| `sub_820B6710` | `RigidBody::Field80` | Overridden | No stores. |
| `sub_820B6718` | `RigidBody::Velocity` | Overridden | No stores. |
| `sub_820B6720` | `RigidBody::Field144` | Overridden | No stores. |
| `sub_820B6728` | `RigidBody::Field160` | Overridden | No stores. |
| `sub_820B67C8` | `RigidBody::Orientation` | Overridden | No stores. |
| `sub_820B67D0` | `RigidBody::Matrix` | Overridden | No stores. |
| `sub_820B67E8` | `RigidBody::AngularVelocity` | Overridden | No stores. |
| `sub_820B67F8` | `RigidBody::AddForce` | Overridden | No stores; calls `sub_82291DF8`. |
| `sub_820B6800` | `RigidBody::AddTorque` | Overridden | No stores; calls `sub_82291DF8`. |
| `sub_820B7B60` | `CollisionObject::SetWord264` | Overridden | 1 stores. |
| `sub_820B8600` | `Collision::SetGlobal78` | Overridden | 1 stores. |
| `sub_820B8610` | `Collision::SetGlobal7C` | Overridden | 1 stores. |
| `sub_820BFFA0` | `Vehicle::Identity` | Overridden | No stores. |
| `sub_820FFC00` | `Stages::SetWord808` | Overridden | 1 stores. |
| `sub_82249148` | `RigidBody::Position` | Overridden | No stores. |
| `sub_8236FD40` | `RigidBody::Torque` | Overridden | No stores. |
| `sub_82432A68` | `DebugSwitchOn` | Overridden | No stores. |
| `sub_82433058` | `DebugSwitchOff` | Overridden | No stores. |
| `sub_82579560` | `List::Init` | Overridden | 2 stores. |
| `sub_820B64D0` | `RigidBody::IsFixed` | Overridden | The byte at +0. |
| `sub_820B7B58` | `CollisionObject::Word264` | Overridden | The word at +264. |
| `sub_820B8B98` | `Contact::Strength` | Overridden | The float (f1) at +64. |
| `sub_820B94F0` | `Object344::Float28` | Overridden | The float (f1) at +28. |
| `sub_820BFF78` | `Vehicle::Float2224` | Overridden | The float (f1) at +2224. |
| `sub_820BFF80` | `Vehicle::Speed` | Overridden | The float (f1) at +48. |
| `sub_820FFDB8` | `Stages::Word808` | Overridden | The word at +808. |
| `sub_825741C0` | `RigidBody::Mass` | Overridden | The float (f1) at +4. |
| `sub_820B7C08` | `CollisionObject::SetSize` | Overridden | A copy between its arguments, field by field. |
| `sub_820B7C10` | `CollisionRecord::Copy` | Overridden | A copy between its arguments, field by field. |
| `sub_820FFFE8` | `Pair::Copy` | Overridden | A copy between its arguments, field by field. |
| `sub_82291B20` | `Vec4::Copy` | Overridden | A copy between its arguments, field by field. |
| `sub_820B64D8` | `RigidBody::SetGravity` | Overridden | r3 a body, r4 gravity: +480 = gravity, +496 = gravity x the mass (the vector library, its temporary on the guest stack). |
| `sub_820B6530` | `RigidBody::SetMass` | Overridden | r3 a body, f1 the mass: +4 = f1, +8 = 1/f1 (0.0 when fixed), +496 = +480 x f1. |
| `sub_820B6670` | `RigidBody::SetCenterOfMass` | Overridden | r3 a body, r4 an offset: +192 = it; the orientation matrix's position = the origin + the offset turned; +16 = that, w 0.0. |
| `sub_820B6740` | `RigidBody::MaxSpeed` | Overridden | r3 a body: 0.0 when fixed, else +48. |
| `sub_820B6760` | `RigidBody::PointVelocity` | Overridden | r3 out, r4 a body, r5 a point: the velocity + spin x (point - center of mass). Returns out. |
| `sub_820B6808` | `RigidBody::AddForceAt` | Overridden | r3 a body, r4 a force, r5 a point: the torque += (point - center of mass) x force, the force += force. |
| `sub_820B6878` | `RigidBody::AddTorqueAt` | Overridden | As AddForceAt, the torque only (r3 as the library's add leaves it). |
| `sub_820B7A90` | `CollisionObject::Link` | Overridden | r3 an object, r4 a list's head: put first (+228 next, +232 previous). |
| `sub_820B7AB8` | `CollisionObject::Unlink` | Overridden | r3 an object, r4 a list's head: taken out. |
| `sub_820B7B30` | `CollisionObject::FirstContact` | Overridden | r3 an object, r4 groups: its first contact (+240, linked by +68) with a bit of r4 in +4, or 0. |
| `sub_820B7B68` | `CollisionObject::AddGroups` | Overridden | r3 an object, r4 groups: the new ones set in +248; those in the low 24 bits to CollisionWorld::AddPairs. |
| `sub_820B7B90` | `CollisionObject::RemoveGroups` | Overridden | r3 an object, r4 groups: cleared in +248; those set and in the low 24 bits to CollisionWorld::RemovePairsByGroups. |
| `sub_820B8620` | `CollisionWorld::SetCallback` | Overridden | r3: the collision world's (`[0x826B2A68]`) +8. |
| `sub_820B8630` | `CollisionWorld::Callback` | Overridden | The function at the world's +8, with the registers as they came. |
| `sub_820B88E0` | `CollisionWorld::NewContact` | Overridden | The next of the world's 80-byte contacts (+48, +52 used, +44 the capacity), or 0 when full. |
| `sub_820B8B28` | `CollisionWorld::QueryCount` | Overridden | The world's +60. |
| `sub_820B8B38` | `CollisionWorld::Hits` | Overridden | The world's +64. |
| `sub_820B8B48` | `CollisionWorld::MergedHits` | Overridden | The world's +68. |
| `sub_820B8B58` | `Contact::Object` | Overridden | r3 a contact: +0 when the top byte of +4 is 0, else 0. |
| `sub_820B8B78` | `Contact::OtherObject` | Overridden | r3 a contact: +0 when the top byte of +4 isn't 0, else 0. |
| `sub_820B8BA0` | `Contact::Next` | Overridden | r3 a contact, r4 groups: the next (+68 on) with a bit of r4 in +4, or 0. |
| `sub_820BFFA8` | `Vehicle::WheelContact` | Overridden | r3 a vehicle, r4 a wheel: its route position (+5328 + 96 r4). |
| `sub_820C0288` | `Vehicle::Get` | Overridden | r3 an index: `[0x826B2B14]` + 6,272 x r3, or 0 without the block. |
| `sub_820C03B0` | `Vehicle::SpeedAndPlace` | Overridden | r3 out, r4 a vehicle: +0 the speed in km/h, +4 and +6 its route place. |
| `sub_820C02B0` | `Quaternion::ToMatrix3` | Overridden | r3 out, r4 a quaternion: the rotation's three rows (x, y, z; scaled by 2 over the squared length, the vector unit's `vmsum4fp`). |
| `sub_820C0370` | `Quaternion::ToMatrix` | Overridden | As ToMatrix3, then the fourth row (0, 0, 0, 1). |
| `sub_82579570` | `List::At` | Overridden | r3 a node list, r4 n: the nth node (+8 linked); 0 when empty, the first when n is past the end. |
| `sub_820C40D8` | `ScenePools::ClaimA` | Overridden | r3 the first pool set, r4 a pool: the first object not in use made in use (state 3); its index, or -1. |
| `sub_820C5868` | `ScenePools::ClaimB` | Overridden | As ClaimA on the car scene's lists (+4896). |
| `sub_820C4230` | `ScenePools::GetA` | Overridden | r3 the first pool set, r4 a pool, r5 an index: the object if in use, else 0. |
| `sub_820C59D8` | `ScenePools::GetB` | Overridden | As GetA on the car scene's lists. |
| `sub_820C4148` | `ScenePools::SetUp` | Overridden | r3 the first pool set, r4 a pool, r5 an index, r6 a record: an object in use set up by its pool's function; the object, or 0. |
| `sub_820C5818` | `CarScene::UpdateModels` | Overridden | Each scene model in use (the list at +4980) updated (`sub_820D9E48`). |
| `sub_820C5B28` | `ScenePools::FindModel` | Overridden | r3 the car scene, r4 a type, r5 n: the nth scene model in use of the type, or 0. |
| `sub_820FFA68` | `RaceData::SetWord59618` | Overridden | r3 (unless 0): the race data's racers' word +444776. |
| `sub_820FFA88` | `RaceData::SetWord5961C` | Overridden | r3 (unless 0): the race data's racers' word +444780. |
| `sub_820FFAB8` | `RaceData::SetWord32` | Overridden | r3: the race data's +32. |
| `sub_820FFB48` | `Racers::IndexOf` | Overridden | r3 the racers, r4 an id: the record whose +3912 is r4, or -1. |
| `sub_820FFB80` | `Stages::HasNext` | Overridden | r3 the stages: 1 while the current (+804) is before the last (+800 - 1). |
| `sub_820FFBA0` | `Stages::SetType` | Overridden | r3 the stages, r4 a type (4 none), r5 a stage (-1 a new one after +800). |
| `sub_820FFD38` | `Stages::Type` | Overridden | r3 the stages, r4 a stage (-1 the current): its +0. |
| `sub_820FFD58` | `Stages::Word4` | Overridden | As Stages::Type: its +4. |
| `sub_820FFD80` | `Stages::IsType2Or3` | Overridden | As Stages::Type: 1 for types 2 and 3. |
| `sub_820FFDC0` | `Stages::Word76` | Overridden | As Stages::Type: its +76. |
| `sub_820FFDE8` | `Stages::Racer` | Overridden | r3 the stages, r4 a pair, r5 a stage: the pair's racer (+44 + 8 r4). |
| `sub_820FFE18` | `Stages::RacerWord` | Overridden | As Stages::Racer: the pair's second word. |
| `sub_820FFE48` | `Stages::HasRacer` | Overridden | r3 the stages, r4 a racer id, r5 a stage: 1 when one of its four pairs (ended by -1) is it. |
| `sub_820FFE98` | `Stages::Words24` | Overridden | r3 out, r4 the stages, r5 a stage: its four words at +24. |
| `sub_820FFED8` | `Stages::Copy` | Overridden | r3 out, r4 the stages, r5 a stage: its 80 bytes (memcpy). Returns out. |
| `sub_820FFF28` | `RaceEntry::AddPart` | Overridden | r3 a race entry, r4, r5: its next part's +0 and +4; the count (+0) up. |
| `sub_820FFF58` | `RaceEntries::Add` | Overridden | r3 the race entries, r4 an entry: copied after the last (memcpy, 3,936 bytes); the count (+381792) up. |
| `sub_820FFFA8` | `RaceEntries::At` | Overridden | r3 the race entries, r4 an index (-1 the last, 0 when none). |
| `sub_82100000` | `Pairs::Last` | Overridden | r3 out, r4 five pairs of halfwords: the pair before the first unused (0xFFFF), or the fifth. |
| `sub_82100060` | `Pairs::At` | Overridden | r3 out, r4 five pairs, r5 i: pair i, or (0xFFFF, 0xFFFF) from 5. |
| `sub_820BFFB8` | `Vehicle::WheelSlip` | Overridden | r4 a wheel, f1 a threshold (km/h): 0.0 off the ground (+17 of the wheel at +416 + 368 × r4); else the length of the tire's rolling speed (spin +248 × the axle's radius +52) less the body's velocity at the wheel's mount +64 along and across it (+144, +128), when above the threshold / 3.6, else 0.0. `game/vehicle_accessors.cpp` (`--native_vehicle_accessors`). |
| `sub_820C00C8` | `Vehicle::MaxWheelSlip` | Overridden | The largest `Vehicle::WheelSlip` of the four wheels (from 0.0; a NaN, once met, kept). `game/vehicle_accessors.cpp` (`--native_vehicle_accessors`). |

### `native_xact`

The xact' set-ups, resets, small setters, copies and getters (`src/game/xact.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82587918` | `XACTWaveEntry::XACTWaveEntry` | Overridden | 1 stores. |
| `sub_825A74F0` | `XACTVariable::XACTVariable` | Overridden | 47 stores. |
| `sub_825A75F0` | `XACTGlobalSettings::XACTGlobalSettings` | Overridden | 16 stores. |
| `sub_825A83A8` | `XACTNodePool::XACTNodePool` | Overridden | 38 stores. |
| `sub_825A88C0` | `XACTGlobalSettingsBase::XACTGlobalSettingsBase` | Overridden | 11 stores. |
| `sub_825AA498` | `XACTCue::DetachSound` | Overridden | 2 stores. |
| `sub_825AB208` | `XACTCue::MakeInstanceVariable` | Overridden | No stores; calls `sub_825AB0F8`. |
| `sub_825AC9E8` | `XACTSoundBankBase::XACTSoundBankBase` | Overridden | 50 stores. |
| `sub_825ACBA0` | `XACTSoundBank::AddListener` | Overridden | No stores; calls `sub_825AEA28`. |
| `sub_825ACD00` | `XACTSoundBank::XACTSoundBank` | Overridden | 8 stores; calls `sub_825AC9E8`. |
| `sub_825AD9B8` | `XACTWaveBank::AddListener` | Overridden | No stores; calls `sub_825AEA28`. |
| `sub_825B16D8` | `XACTFader::XACTFader` | Overridden | 6 stores. |
| `sub_825B1708` | `XACTFader::~XACTFader` | Overridden | 1 stores. |
| `sub_825B2478` | `XACTWaveBankRoot::XACTWaveBankRoot` | Overridden | 51 stores. |
| `sub_825B4318` | `XACTWaveBankBase::XACTWaveBankBase` | Overridden | 3 stores; calls `sub_825B2478`. |
| `sub_825B5E98` | `XACTEvent::~XACTEvent` | Overridden | 1 stores. |
| `sub_825B8E70` | `XACTInMemoryWave::XACTInMemoryWave` | Overridden | 12 stores; calls `sub_825B7A80`. |
| `sub_825BAC80` | `XACTTrackInstance::XACTTrackInstance` | Overridden | 17 stores. |
| `sub_8209A2C8` | `XACTWaveEntry::GetPlayLength` | Overridden | The word at +24. |
| `sub_820A88D0` | `XACTWaveEntry::GetLoopStart` | Overridden | The word at +28. |
| `sub_82370758` | `XACTWaveEntry::GetLoopLength` | Overridden | The word at +32. |
| `sub_8242B820` | `MenuList::GetPreviousSelection` | Overridden | The word at +20. |
| `sub_825BD8F8` | `XACTPlayWaveEvent::GetLoopCount` | Overridden | The byte at +52. |

### `native_xaudio`

The xaudio' set-ups, resets, small setters, copies and getters (`src/game/xaudio.cpp`), generated from SBX's code and checked against the recompiled functions. The rest of the subsystem stays recompiled.

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82447AF0` | `XAudioSourceVoice::DeletingDestructor` | Overridden | No stores; calls `sub_82447508`. |
| `sub_82447F90` | `XAudio::Alloc` | Overridden | No stores; calls `sub_82295118`. |
| `sub_82447FA0` | `XAudio::Free` | Overridden | No stores; calls `sub_822951B0`. |
| `sub_824483B0` | `XAudioSubmixVoice::DeletingDestructor` | Overridden | No stores; calls `sub_82448118`. |
| `sub_82448AB0` | `XAudioVoice::SetRootVtable` | Overridden | 1 stores. |
| `sub_82448B90` | `XAudio::MixerCallback` | Overridden | No stores; calls `sub_82444FB8`. |
| `sub_82449498` | `XAudioDefaultAllocator::~XAudioDefaultAllocator` | Overridden | 3 stores; calls `sub_824492B8`. |
| `sub_8244DCE0` | `XAudioMatrix::Destruct` | Overridden | 3 stores. |
| `sub_8244E760` | `XAudioCodec::Destruct` | Overridden | 2 stores; calls `sub_824529C0`. |
| `sub_8244EDC0` | `XAudioVoice::ConstructOutputs` | Overridden | 1 stores; calls `sub_8244FB88`. |
| `sub_82450598` | `ReverbCore::Defaults` | Overridden | 19 stores. |
| `sub_82450A58` | `ReverbCore::SetStereo` | Overridden | 1 stores. |
| `sub_82452980` | `CodecBase::CodecBase` | Overridden | 7 stores. |
| `sub_824529C0` | `CodecBase::~CodecBase` | Overridden | 1 stores; calls `sub_824565E8`. |
| `sub_824529D8` | `CodecBase::Init` | Overridden | 6 stores; calls `sub_82456620`, `sub_8258CB90`. |
| `sub_824554E8` | `PcmCodec::~PcmCodec` | Overridden | 3 stores; calls `sub_8244E760`. |
| `sub_824565E8` | `PacketLists::Clear` | Overridden | No stores; calls `sub_824448F0`. |
| `sub_824566E0` | `PacketLists::Init` | Overridden | 6 stores. |
| `sub_8244F7C8` | `XAudioVoice::SetFormatWords` | Overridden | A copy between its arguments, field by field. |

### `native_race_flow`

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_82102438` | `CarInputs::ClearAll` | Overridden | The seven cars' input records cleared (`CarInput::Clear`). |
| `sub_8215D700` | `RaceFlow::OnAbort` | Overridden | The inputs cleared, the flow's state 3. |
| `sub_8215DA58` | `RaceFlow::AiUnlessFlagged` | Overridden | Each racer to its AI driver (`RacerControl::DriveByAi`), held unless in the stage and not out; 1. |
| `sub_8215DB80` | `RaceFlow::OnState14` | Overridden | The same (a jump to it). |
| `sub_8215E9A8` | `RaceFlow::Init` | Overridden | r3 the race flow: state 1, its step 0, the players' pads (0, 1; both 0 in play mode 6), its 53 transitions from a table. |

### `native_race_update`

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_8215A6A0` | `RaceLights::UploadDirectional` | Overridden | A directional light's direction normalized (the vector unit's steps) and its rows into the scene lights' arrays. |
| `sub_8215B000` | `RaceLights::Update` | Overridden | The eye place reset to (0, 0, 0, 1) and each kind 1 light uploaded. |
| `sub_82159358` | `RaceScene::VaryCar` | Overridden | r3 the car, r4-r6 three numbers: its license plate from a running number (no rand). |
| `sub_8215A0E0` | `RaceScene::RemakeCarModel` | Overridden | r4 the car scene, r5 the scene car, r6 the car, r7 the paint: once loaded, its pool 7 slot released and claimed again, record from the car, set up, pose and first wheel spin the identity; 1 when made. |

### `native_options_load_save`

Our own C++ behind `--native_options_load_save` (`docs/native-code.md`).

| Address | Name | Status | Notes |
|---|---|---|---|
| `sub_821B8458` | `LoadPage::Close` | Overridden | Sub-page 4: the page left by step 41; +760 = 1. |
| `sub_821B8998` | `SavePage::Close` | Overridden | As the load's, step 42. |
| `sub_821B89E0` | `OptionsSavePages::Cancel` | Overridden | Sub-page 5 of both pages: +760 = 1. |
| `sub_821B9C38` | `SavePage::SetDialog` | Overridden | As the load's for page 10 (steps 47, 46; +692, +696). |
| `sub_821B9D88` | `LoadPage::SetDialog` | Overridden | r3 the kind, r4 the dialog (0 question, 1 note, 2 wait): with a dialog, the page shown again (steps 44, 43) on its sub-page; the kind kept (+676). |
| `sub_821BA160` | `LoadPage::CheckDevice` | Overridden | Sub-page 0: unless the selector is up, the wait with a device, else question 7. |
| `sub_821BA1B8` | `LoadPage::DeviceAnswer` | Overridden | Sub-page 6: by GameData::Find, note 10 (the failure acknowledged) or 11. |
| `sub_821BA210` | `SavePage::CheckDevice` | Overridden | As the load's, question 11 with no device. |
| `sub_821BA268` | `SavePage::Wait` | Overridden | Sub-page 3: after 90 ticks, the check's answer (GameData::Check) or the save's end (a failure's note, acknowledged, or note 9). |
| `sub_821BACF8` | `LoadPage::Answer` | Overridden | Sub-page 1: the question's answer by its kind (load the game data, ask for a device, close). |
| `sub_821BAE88` | `LoadPage::Note` | Overridden | Sub-page 2: a note; kind 3 asks for a device by itself after 45 ticks. |
| `sub_821BAFB8` | `SavePage::Answer` | Overridden | Sub-page 1: as the load's (save the game data, ask for a device, close). |
| `sub_821BB168` | `SavePage::Note` | Overridden | Sub-page 2: as the load's. |
| `sub_821C4A10` | `LoadPage::Leave` | Overridden | Step 41: the options movie's leave (labels 841 and 843 + the cursor, animation 10), then back to page 0 and the save buffers freed. |
| `sub_821C4AF8` | `SavePage::Leave` | Overridden | Step 42: as the load's (labels 857 and 859 +, animation 11). |
