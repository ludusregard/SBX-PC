# Renderer

SBX draws the game with its own renderer, in `sbx_pc/src/renderer/`
(namespace `renderer`). It replays the game's render command lists on a small
GPU layer of SBX's own, with one backend per graphics API: Vulkan (the
default, and the only one on Linux) and D3D12 (Windows). The API is chosen
with the `renderer_api` setting (F4, Graphics > Graphics API), at the next
start. There is no D3D11 backend, as in Xenia and ReXGlue: D3D12 runs on the
same feature level 11.0 GPUs, and D3D11 can't swizzle texture views. The
renderer is always built (the `SBX_RENDERER` define, `CMakeLists.txt`).

The game's shaders, as GLSL, are in `docs/shaders.md`; the part files'
shaders in `docs/part_shaders.md`. Plan and reasons for the two backends: the
Project doc `claude/sbx-renderer.md`.

Many settings keep their `native_` names (`--native_shaders`,
`--native_renderer_*`), so existing settings files still work. The F4
logging group is "Renderer", and the renderer's log lines start with
"renderer:".

## Layout

| Where | What |
|---|---|
| `src/renderer/gpu/gpu.h` | The GPU layer: devices, buffers, textures and views, samplers, shaders, binding layouts and sets, pipelines, command lists. No API in it. `gpu.cpp` has its shared helpers. |
| `src/renderer/` | Everything that draws: `passes.*` (drawing the list), `textures.*` (the texture cache), `shaders.*` / `shader_ports.*` / `port_spirv.*` (the game's shaders: the Xenos to SPIR-V translation and the ports), `overlay.*` (ImGui's panels), the generated SPIR-V headers, `renderer.cpp` (the frame loop: settings, dumps, stats; it implements `renderer.h`), `window.*` (the window, made on the main thread and shared by the backends, its size and the frame's shape and scale). Uses only `gpu.h` and `presenter.h`. |
| `src/renderer/` (the front end) | `renderer.h` (the interface the game side calls: list handover, movies, frame end, exit), `command_lists.cpp` (the lists handed to the render thread: logic or render-only, and their cameras), `gpu_link.cpp`, `replay_hooks.cpp`, `draw_packets.*` and `state.*` (the device fields and the recorded command list), `buffers.*` (vertex and index data in guest memory), `app_window.*` (the SDK app's window and ours), `disk_cache.*` (the cache folder), `pipeline_list.*` (the pipelines to make at start), `frame_dump.*` (frame.json and DDS writing), `replaced_textures.*` (the texture library's redraws), `host_textures.*` (textures SBX makes on the host and draws in place of a game texture: the vinyl sheet's BC7 copy), `texture_encoding.*` (BC7/DXT5 encoding), `system_stats.*` (CPU, memory and GPU load for the F3 overlay), `frame_costs.h`, `frame_timings.h` (F3's render timings), `hitch_log.*` (`log_hitches`), `vblank_clock.*` (the display's refresh times for the pacer), `gpu_memory.*`, `xbox_gamma_table.h`. |
| `src/renderer/presenter.h` | What a backend gives the frame loop besides the layer: its device, swapchain, each frame's command list, and showing the frame (letterboxed, with the overlay). |
| `src/renderer/shaders/` | The GLSL (and CMAA2's and XeGTAO's HLSL) every backend's shaders come from, and their compile scripts (`docs/shaders.md`). |
| `src/renderer/vulkan/` | The Vulkan backend: `gpu_vulkan.*` (the layer on Vulkan), `presenter_vulkan.cpp` (instance, device, swapchain), `overlay_vulkan.*` (ImGui's Vulkan back end), `vulkan_functions.*`, `device_context.h` (the Vulkan device as the renderer's parts see it). |
| `src/renderer/d3d/` | What the D3D backends share: `shader_cross.*` (SPIR-V to HLSL). |
| `src/renderer/d3d12/` | The D3D12 backend: `gpu_d3d12.*` and `gpu_d3d12_commands.cpp` (the layer), `presenter_d3d12.cpp` (DXGI swapchain), `overlay_d3d12.*` (ImGui's DX12 back end), `dxc.*` (DXC, loaded at run time). Windows only. |

## The GPU layer's rules

- It has Vulkan's shape with neutral names, so the shared code converts
  one for one and D3D12 maps closely: binding layouts and sets (D3D12
  descriptor tables), pipeline layouts (root signatures), push constants
  (root constants), explicit layout transitions and barriers (resource
  states), dynamic rendering.
- Numbers that reach the saved pipeline list (`cache/pipeline_list.bin`)
  are Vulkan's (also the Xenos numbers draws read): `Topology`, `CullMode`,
  `CompareOp`, `BlendFactor`, `BlendOp`. Don't renumber them. The color
  format there is `gpu::Format`'s (pipeline list version 2).
- Every shader is SPIR-V, made once from the GLSL. The D3D12 backend turns
  it into HLSL with SPIRV-Cross and compiles that with DXC, cached on disk.
  The GLSL stays the one source.
- A `BindingSet*` is an opaque handle (Vulkan's is the `VkDescriptorSet`):
  never deleted, given back by `ResetPool`.
- The Vulkan backend makes each call the renderer made before the layer,
  with the same flags: the Vulkan renderer draws as it did.
- GPU timing: a `TimestampPool` (Vulkan query pool; D3D12 timestamp query
  heap and a mapped readback buffer), `CommandList::ResetTimestamps`
  (outside rendering; nothing on D3D12), `WriteTimestamp` (bottom of the
  pipe; D3D12 flushes the barriers asked for first), `ResolveTimestamps`
  (D3D12's `ResolveQueryData`; nothing on Vulkan) and
  `Device::ReadTimestamps` after the list's fence. Null where the queue
  can't time (Vulkan `timestampValidBits` 0).

## Backends

### Vulkan

The default backend, and the only one on Linux. Vulkan is loaded at run
time; the build uses the SDK's own copy of the Vulkan headers. The device
enables `robustImageAccess` (CMAA2 reads and writes past the edges).

### D3D12

Done, in `src/renderer/d3d12/`, with the frame loop split from the Vulkan
code (`renderer.cpp`, `presenter.h`). How the layer maps onto it:

| Vulkan | D3D12 |
|---|---|
| Binding sets | Ranges of one shader-visible heap (1,000,000 descriptors), a range per pool: a set is one descriptor table. Views keep CPU descriptors that `WriteBindings` copies in. |
| Samplers in sets | Sampler tables made from each set's samplers, shared by sets with the same ones (the sampler heap holds 2048; emptied with a warning if it fills). |
| Layouts and barriers | Resource states, tracked per texture subresource as commands are recorded. Buffers are tracked per command list (they return to COMMON after each; `CopyBuffer` puts its destination back there itself, for the next list in the same submission). A buffer reached from COMMON by reads alone adds read states without barriers (the GPU-memory mirror is an index buffer and a shader resource). Storage writes and reads are UAV barriers. |
| Dynamic depth bias, primitive restart's index size | Depth bias is set on the command list (`ID3D12GraphicsCommandList9::RSSetDepthBias`, pipelines made with the dynamic depth bias flag) where the device has it (options 16, Agility SDK 1.608+ runtimes); the log says which at start. Else, and with `--native_renderer_d3d12_dynamic_depth_bias=false`, a pipeline is made again per depth bias it's drawn with. The strip cut (the index size) is always in the pipeline: at most two of each. The method is called by its place in the interface, since the oldest Windows SDK the build takes doesn't declare it. |
| Triangle fans | Lists, made in the mirror by the passes (`DeviceCaps::triangle_fans`). |
| Buffer/texture copies | Rows aligned to 256 bytes at 512-byte offsets; the caller's rows are repacked by the CPU when they aren't (texture staging is cached memory for that; readbacks are copied out once the GPU is done). |
| Blits | A copy when not scaled, else a triangle drawn by the backend. |
| Clears outside rendering | Through a render target view (copy-destination textures can be render targets for it). |
| Swapchain | Flip-discard, 3 buffers; `vsync` (off, fast, double, triple, adaptive; fast by default, with `max_fps` -1: the display's rate). See "Frame pacing". |
| Debug output | With `native_renderer_validation`, the debug layer is on and its messages go to the log. |
| Pipeline cache | None of ours: the DXIL is cached, the drivers keep their own. |

| Wide lines | A geometry shader (`d3d::WideLineGeometryShader`, made from the vertex shader's output struct) draws each line as a quad as wide as Vulkan's (the resolution scale, for the frame's size: `GraphicsPipelineDesc::line_target`). |
| Constant-alpha blending | `D3D12_BLEND_ALPHA_FACTOR` where the device has it (options 13); else the blend factor is set as (a, a, a, a) for pipelines whose color blend reads only the constant's alpha (`D3D12Pipeline::alpha_constant`). |

### Shaders on D3D

`d3d/shader_cross.cpp` turns each SPIR-V module into HLSL (SPIRV-Cross),
which DXC compiles to DXIL (shader model 6.0) when a pipeline first needs
it, with the pipeline's specialization constants as defines. The DXIL is
cached in `cache/dxil/`, by the SPIR-V, the constants and DXC's version.
On the way:

- Uniform buffers become read-only raw buffers (`ByteAddressBuffer`):
  `XeSystemConstants` has vec3s across 16-byte rows and a `uint[8]` at a
  stride of 4, which HLSL's constant buffers can't hold. On D3D12 each is a
  root SRV, its dynamic offset added to the address. The GLSL is unchanged.
- Registers: a binding's number in its set's space (`t`, `s` or `u` by its
  type; a combined texture and sampler is both). Push constants are `b0`,
  the base vertex and instance `b1` (D3D's `SV_VertexID` doesn't count from
  the draw's first vertex), in space 0.
- A storage buffer the shaders only read (GLSL's `readonly`) is an SRV, so
  its `BindingDesc` says `read_only` (the guest memory's mirror can be in
  upload memory, which can't be a UAV). Pipeline creation checks each
  shader's resources against the layout and logs a mismatch.
- A pixel shader's inputs are declared exactly as its vertex shader's
  outputs (`LinkPixelInputs`; the translator's vertex shaders write one
  array), so each value is in the same register on both sides, as D3D
  wants. An input no output writes reads 0. The DXIL is cached per pair.
- Clip space Y is flipped in the vertex shaders (Vulkan's +Y is down); the
  front face is the same.

### SDKs for the D3D12 backend

The Windows SDK, DXC (in `sbx_pc/thirdparty/dxc/`) and the SPIRV-Cross
submodule, with versions and links: `docs/build_run.md`, "Requirements".
Without SPIRV-Cross and DXC the build is Vulkan only.

### Switching without a restart

`--renderer_api`, `--native_renderer_validation`, `--width`, `--height`,
`--fullscreen`, `--display`, `--span_displays`, `--bezel_width`,
`--aspect_ratio`, `--motion_blur_quality` and
`--bloom_quality` are read as the renderer starts; when one changes,
`Renderer::Reload` (renderer.cpp) makes everything again after that
frame's present: the passes write the pipeline cache and drop their state
(`Passes::Shutdown`), the presenter goes with its device, and a new
presenter and passes are made on the same window, which is made for Vulkan
whatever the start's back end; except Vulkan after D3D12, which gets a new
window (a window DXGI's flip model has presented to doesn't show Vulkan's
presents). That window is made hidden; the old one stays on screen until
the new one has presented three frames (or 60 frames have passed), then
the new one is shown where the old one was and the old one destroyed
(`FinishWindowHandover`). The overlay's SDL back end moves to it. What the passes made isn't released one by
one: the GPU layer's `Device` tracks every object made through it
(`Create*`, the backends' `DoCreate*`) until destroyed, and the presenter's
destructor destroys what's left (`DestroyLeftovers`, pipelines first and
buffers last) before the device. The overlay's ImGui context and SDL
back end stay; only its Vulkan or DX12 back end is shut down and started
again. The guest memory mirrors are filled whole from the guest's readable
memory (`Passes::FillMirrors`): they're otherwise kept current only by the
writes seen since they were made, so a fresh one would miss the game's
geometry. A new size or fullscreen state is applied to the window without
waiting for the main thread (`ApplyWindowMode`), and the frame is shaped
for it at once (`TargetPixels`: the screen in fullscreen, else
`--width`/`--height`). In F4, `width` and `height` are typed first and
applied together by "Apply resolution" (one reload). If the back end asked for
doesn't start, the other one is tried. The resolve destinations the old
passes had made are made again in the new texture cache, cleared
(`TakeResolveSeeds`, `Seed`): a draw reading one before this frame's
resolve (the bloom's history) would otherwise load its guest memory, which
resolves never write (the rainbow).

### Testing a backend

Each backend is checked against Vulkan's frame dumps (the overlay's "Dump
this frame", or `--render_frame_dump`): the same scenes (boot, menus,
garage, a race, a replay), compared image by image.

## Hooks into the game

The game code and its render command list are the game's own; the renderer
replaces what the Xbox 360 Direct3D library did with them.

- `Renderer_OnListHandedOver` before the game's `Renderer::WaitForFrame`
  (`sub_82092E60`, main thread), with the list's camera
  (`CaptureListCamera`, `subtick/renderer_hooks.cpp`).
- `Renderer_OnReplayStart` and `Renderer_EndFrame` around the render
  thread's `Renderer::DrawFrame` (`sub_82091FB0`).
- `VideoOutput::WaitForVblank` (`sub_82573638`): the renderer gets no
  vblanks, so the device call stays and the present's 2-vblank wait is
  dropped. Without `--subtick` it holds 30 Hz there.
- `TextureCache_RaceLeft` when a race ends (`subtick/game_messages.cpp`).
- `AppWindow_SetSdkWindow` in `SbxApp::SetupPresentation` (`sbx_app.h`).
  The renderer draws in its own window; in exclusive mode the SDK's window
  is hidden and gets our window's events, so the app's close path works
  unchanged (`app_window.cpp`).
- `subtick::GameMessages_PassFromAnyThread` for the buffer logs
  (`buffers.cpp`).
- Every replay command handler is wrapped (`replay_hooks.cpp`,
  `REPLAY_COUNTED_HANDLER`), command 7 (set shader constants) included.
- The log takes over the SDK's log file at `SbxApp::OnPostInitLogging`
  (`base::TakeOverSdkLogFile`).
- `Renderer_OnExit` (from `app_window.cpp`) when the game's window closes.

Data addresses the renderer reads: the device pointer `0x8296E1F0`
(`state.h`), the command tables `0x8264EB40` and `0x8264EAA8`
(`replay_hooks.cpp`), and the constants `0x82000A24` and `0x82000940`
(`passes_targets.cpp`, `passes_draw.cpp`).

`draw_packets.cpp` can replace the library's indexed draw with one without
packets, but it's off: `--native_renderer_library_packets` defaults to true,
so the library's own draw runs, and its flush helpers mark what the renderer
reads again, which doesn't depend on the dirty-mask layout. The packet-free
draw's mask bookkeeping is not checked against SBX's library.

Left out: a lock-free AddRef/Release (`refcount.cpp`; only a speed-up, and
its patch sites `0x822A6794`/`0x822A6810`/`0x822A6818` aren't SBX's),
command list interpolation, replay statistics and a native memcpy.

## The Xbox D3D library (SBX's revision)

The Xbox 360 Direct3D library linked into SBX is another XDK revision than
ITC-Recomp's (the game code and the replay handlers match, the library does
not), so its device structure, register shadow and internal helpers were
derived for SBX. The values below are in the code (`state.h`,
`state.cpp`, `gpu_link.cpp`, `draw_packets.cpp`, `passes*.cpp`,
`replay_hooks.cpp`). The ITC-Recomp column is for matching only.

- **Device header**: the command buffer pointer and end are at +80/+88, so
  the header holds more than five dirty masks (+0 vertex constants, +8
  pixel constants, +16, +24, +32).
- **Device fields**, from aligned library functions and the GPU kick
  (votes in brackets):

  | SBX | Name in the code | ITC-Recomp |
  |---|---|---|
  | 10896 (27) | `kDeviceProgressBlock` | 10768 |
  | 10900 (13) | `kDeviceCallbackBlock` | 10772 |
  | 10908 (18) | `kDeviceCommandPosition` | 10780 |
  | 10928 (26) | `kDeviceTilingFlags` (bit 1, 0x2: predicated draws, to check) | 10808 |
  | 10929 (39) | `kDeviceFlags` (SBX tests bit 29 of the word, ITC bit 30) | 10809 |
  | 10940 (5) | `kDevicePrimaryWrite` | 10820 |
  | 10988 (8) | `kDevicePendingKicks` | 10868 |
  | 11664 (1) | `kDeviceVertexDeclaration` (to check) | 11552 |
  | 11696 (4) | `kDeviceHizState` | 11584 |
  | 11712 (3) | `kDeviceScissorEnable` | 11600 |
  | 12308 (draw) | `kDeviceIndexBuffer` | 12180 |
  | 12312 (14) | `kDeviceRenderTarget0` | 12184 |
  | 12328 (18) | `kDeviceDepthStencil` | 12200 |
  | 12608 (6) | `kDeviceScissorRect` | 12416 |
  | 12720 (1) | `kDevicePixelShader` (to check) | 12432 |
  | 12724 (2) | `kDeviceVertexShader` (to check) | 12436 |
  | 12772 (7) | tile count (EndTiling) | 12488 |
  | 13200 (5) | (the draw's packet block) | 12976 |
  | 13716/13720 | primary ring base / size mask (kick) | 13496/13500 |
  | 15336 (6) | `kDeviceVblankCount` | 15148 |
  | 20168 (13) | the kick's object (the device flags' bit set) | 19980 |
  | 20308 (5) | (kick) | 20124 |

  The kick's other-path flag is bit 0x4.

- **Register and constant shadow**: from `DrawIndexedVertices`
  (`sub_825A3ED0`). Constants and fetch/bool/loop are 128 bytes further
  than ITC-Recomp's, register blocks 32:

  | Block | SBX shadow | SBX mask, lo, width | ITC-Recomp shadow |
  |---|---|---|---|
  | vertex float constants | 1920 | +0 (all) | 1792 |
  | pixel float constants | 6016 | +8 (all) | 5888 |
  | fetch constants 0x4800 (6 words) | 1152 | +16, 32, 32 | 1024 |
  | bool 0x4900 / loop 0x4908 | 10112 / 10144 | +16, 31, 1 (also sets HiZ +11696) | 9984 / 10016 |
  | 0x2000 x16 | 10272 | +16, 14, 16 | 10240 |
  | 0x2100 x21 | 10348 | +24, 43, 21 | 10316 |
  | 0x2180 x5 | 10432 | +24, 38, 5 | 10400 |
  | 0x2200 x12 | 10452 | +24, 26, 12 | 10420 |
  | 0x2280 x21 | 10500 | +24, 5, 21 | 10468 |
  | 0x2300 x38 | 10584 | +32, 26, 38 | 10552 |
  | 0x2380 x4 | 10736 | +32, 18, 8 | 10704 |

  lo = 64 - rldicr shift - width: the bit that lands on top is unit 0. The
  masks and bits differ from ITC-Recomp's for almost every block, so the
  dirty-mask bookkeeping in `state.cpp`, `draw_packets.cpp` and
  `passes*.cpp` follows this table.

- **Draw helpers**: SBX's draw calls these flush helpers:

  | SBX | What | ITC-Recomp |
  |---|---|---|
  | `822AABF0` | register block flush (r4 mask, r5 first register, r6 shadow) | `822ADE30` |
  | `822AADE8` | float constants flush | `822AE1D0` |
  | `822AACB0` | fetch constants flush | `822AE070` |
  | `822ABA90` | shader load (+32 bits 5-8; ITC: +16 bits 49-52) | `822AED18` |
  | none | SBX stores HiZ inline in the draw | `822ADC08` (HiZ, register 0x2203) |
  | none | no second register-block writer | `822ADEF0` (register blocks 2) |
  | `822AAF10` (+32 bit 10) | not identified | none |
  | `822AAFF8` | BeginVertices only; not identified | none |

- **Draw entry points**, found through the matched command handlers:
  `825BE708`->`825A3ED0` (DrawIndexedVertices, command 18),
  `825BD8F0`->`825A31A0` (BeginVertices, command 19),
  `825BDDC0`->`825A35F0` (BeginIndexedVertices, command 27),
  `825BE300`->`825A3B00` (DrawVertices, command 17).
  `82304258` (ids 0, 36, 37, a 2-instruction stub) isn't a separate
  function in SBX.

## Resolve destinations

The texture cache (`textures.cpp`) keeps one image per resolve destination
and scale (an address resolved into from targets of different scales, as
the menus' frame and the race's 3D view, has one per scale); draws sample
the one written last. A memcpy write over the start of a resolve destination
not resolved into since drops it from the addresses draws sample
(`TextureCache::State::MarkWritten`). Without that, the renderer kept
sampling the resolved image after the game had freed the address and put a
texture there: a menu bitmap showed an old frame (one frame of the garage
menu's animation showing the last race's view, or the garage's background).

## Resolution and aspect ratio

The game draws a 1280x720 frame, its 3D view at 1024x576 (pitch 1040, 2x
MSAA), upscaled into the frame. `window.cpp` (`ComputeFrameShape`) picks the
frame's shape from `--aspect_ratio` (`auto`, the default: the window's
shape, or the screen's in fullscreen; or `width:height`, F4 offering 4:3,
16:10, 16:9, 21:9, 32:9 and 48:9; 1:1 to 6:1, so three 16:9 screens fit; a
renderer reload) and the largest
scale that fits the window. Targets are drawn at a scale per axis
(`Scale2`), and guest pixel positions (viewports, scissors, resolve
rectangles) are mapped to host pixels per draw (`Passes::State::Mapping`):

Displays (`--display`, Graphics > Window; `--span_displays`, `--bezel_width`,
`--display_angle`, Graphics > Window > Displays;
a renderer reload): `--display` picks the screen for fullscreen (0 the main
one, then SDL's order; F4 lists them by name). `--span_displays` makes the
window borderless over every display in that one's row (`CurrentSpan`, from
SDL's display bounds, read again on display events), Auto aspect taking the
whole row, and puts the HUD's 16:9 box over the chosen display
(`FrameShape::hud_center`, `Passes::Init`). `--bezel_width` shapes the frame
that many pixels wider per seam and presents one blit per display with the
strips behind the bezels left out (`PresentBlits`). A spanned desktop
(NVIDIA Surround, AMD Eyefinity) is one display to SBX: use the driver's
bezel correction there. Wayland doesn't let a window place itself, so
spanning is off there (grayed in F4, logged); run with
`SDL_VIDEO_DRIVER=x11` (XWayland) to span. Each display's part of the span
is its own pixel density (a gap between two at the left one's); where the
window's pixels differ (one density for the whole window), the parts are
scaled to it.

`--display_angle` (degrees, 0 flat; experimental, a renderer reload):
spanning, each display beside the chosen one is turned toward the viewer by
that much (two away by twice it). The frame is one planar wide view from an
eye in front of the chosen display's middle, as far as the 3D view's
projection puts it (half the frame's height times P11, this frame's camera),
shaped wide enough to cover the turned displays' outer edges (for the
camera seen last when the renderer started; 6:1 at most). Each display's
part of the window is then drawn again from it (`Passes::ApplyDisplayAngle`,
`shaders/display_angle.frag`): each pixel is a point on its turned display,
and the ray from the eye through it meets the frame's plane where the frame
is sampled; the same eye, so the picture lines up across the seams. The
bezels are gaps along the displays. What falls outside the frame is black:
the outer displays' top and bottom corners (the frame's vertical view is the
game's). The HUD stays on the chosen display, which is drawn as is. The
result is the window's size, and the presenters copy it as it is
(`PresentBlits`, `window.h` `AngledLayout`).

- **16:9**: one scale for everything, as before.
- **Another aspect**: the frame is 1280 x aspect wide in the guest's pixels
  (or 720 / aspect tall below 16:9). The frame-sized targets (pitch 1280:
  the frame, the menus' 3D views) and the 3D view are stretched to it.
  Pass 0's projection is divided across by the aspect
  (`subtick/car_transforms.cpp`, with `--camera_fov`): the same vertical
  view, more of it across (hor+).
- **The HUD and the screens** stay 16:9 (their XMD layouts are 16:9): a
  draw into a frame-sized target without MSAA (or the one resolved to the
  front buffer) goes into the frame's 16:9 middle at the plain scale
  (pillarboxed, or letterboxed below 16:9). Movies too.
- **What's of the 3D view's shape** fills the frame: a draw sampling a
  resolve destination made from a stretched target, or from a target drawn
  from one since its last clear (the bloom's), is placed by its target's
  stretched scale (`TextureCache::ResolvedWide`). So the game's combine and
  post effects, the garage view and copies of the frame fill it.
  A fade (untextured inline vertices covering the frame, in pixels or clip
  space) fills it too.
- **The UI library's draws in a stretched target** (its vertex shaders
  `3612A3B0F7BBCBF9` for quads and `F0538A122649121E` for texts, not a fade,
  sampling nothing of the 3D view's shape) keep their shape in the target's
  middle: the screens draw into the same 4x MSAA target as the garage's 3D
  view (backdrops, `NULL_bg`), and the bumper and cockpit views' mirror is
  a UI quad in the 3D view. So do other textured screen-space pictures
  there (a screen-space vertex shader, or the viewport transform off).
- A frame with nothing of the 3D view's shape (the screens, loading) is
  black outside the 16:9 middle (`ClearOutsideHud`).
- **Below 16:9 outside races** (the menus, the parking area: the replayed
  list's `ListCamera::in_race`), the frame is drawn 16:9 and letterboxed
  (`boxed`): the 3D view and frame-sized targets at one scale from their
  corner, the frame's screens in its middle and resolved from there, and
  pass 0's projection is left alone.
- **Away from 16:9** (always; these were `--aspect_ratio_tweaks`): below
  16:9 in races, the
  HUD's draws (inline vertices) go to the frame's edges by where their
  middle is in the 16:9 box (`AnchorToEdge`): the top third to the top, the
  bottom third to the bottom, the middle third's sides to the nearer edge
  (the minimap's name under it); the middle eighth across stays (countdowns,
  messages). The mirror's picture and frame move together. Not in a frame
  with a full-frame UI draw (a loading screen's backdrop over the race:
  `screen_frame`). Above 16:9 pass 0's near plane is the aspect squared
  closer (the game's depth is reversed: 1 at the near plane; near 0.27 to
  0.65 and far 5,000 seen, by camera), as the wider view's sides showed
  walls beside the camera cut.

**The game's small buffers** (Graphics > Renderer > Game Buffers; a renderer
reload): `auto` (the default) draws them at the resolution's scale, as the
game's other targets; 1x, 2x or 4x at that multiple of their own size (4096
a side at most; F4 shows each choice's size). Recognized by their
EDRAM pitch (`BufferQuality`, frame dumps 2026-12-05): `--shadow_quality`
the light-space maps (pitch 1040, one sample, 1024x1024: the shadow map's
depth, a second depth map and a color map; above 1x the material shaders
filter the shadow map's taps, `docs/shaders.md`), `--reflection_quality`
the car paint's reflection map (pitch 280, 4x MSAA, 256x256),
`--projected_texture_quality` the projected texture (pitch 560, 512x512;
with the motion blur's 512x288 velocity, which shares its depth target),
`--mirror_quality` the rear-view mirror (pitch 520, 4x MSAA, 512x128).
Their resolve destinations follow the targets' scale; the shaders sample
them by UV.

Not done: the menus' 3D views drawn with a camera other than pass 0 are
stretched rather than widened; fades drawn from vertex buffers (not
inline) cover only the 16:9 middle; XeGTAO in the letterboxed menus reads
the whole target. The game's culling follows the widened projection.

## Vertex and index data in GPU memory

Draws read vertices and indices from a mirror of guest memory
(`Passes::State::GuestMirror`, one per frame in flight: 512 MB of guest
memory, then SBX's own index lists, the frame's inline vertices and
triangle fans as lists). The CPU writes it (`memcpy`'s writes as they're
taken, inline vertices, fans) in host-visible memory, which the GPU would
read over the bus every frame. With `--native_renderer_device_mirror` (on)
each mirror has a copy in GPU memory that draws bind (`GuestMirror::drawn`):

- Every CPU write into a mirror goes through `GuestMirror::Written`, which
  keeps the ranges written since the last copy.
- `Passes::EndUploads` records the copies (`CopyMirrorsToDevice`: sorted,
  ranges less than 4 KB apart joined, then one barrier) into the texture
  uploads' list, which is submitted before the frame. The first frame copies
  the whole mirror; `FillMirrors` marks what it fills.
- It costs two copies of the mirror's size in GPU memory (about 1.2 GB). If
  either can't be made, both mirrors stay in system memory. The log says at
  start which it is. Takes effect when the renderer starts (a reload).
- The CPU reads (the inline quads' shape away from 16:9, the fans of kept
  frames, `verify_mirror`, `check_clobbers`) still read the host-visible
  copy.
- With `--native_renderer_log_stats` and `mirror_by_tick`, the mirror line
  adds the ranges and megabytes copied.

Not done: a GPU memory heap the CPU writes directly (resizable BAR; D3D12's
GPU upload heaps), which would also need the CPU reads moved to guest
memory.

## Pipeline warm-up

Making a pipeline the driver's cache doesn't hold takes 20-100 ms, so the
first draw of each shader would stutter (17 Vulkan pipelines took 475 ms on
the first run after a build, 19 took 2.9 ms on the next). The driver's cache
(`cache/pipelines.bin`, a `VkPipelineCache`) is kept, and the pipelines are
made before they're drawn:

- Every pipeline a draw makes is added to `cache/pipeline_list.bin`
  (`PipelineList`, `src/renderer/pipeline_list.*`): its shaders by
  microcode hash (each shader's microcode is kept once, as the shaders are
  made again from it: a build may translate or fit them differently), how
  they connect (the interface), and the backend's words for the rest (for
  Vulkan, the pipeline key after its handles). Nothing in it is Vulkan's.
- At start (`Passes::Init`, `StartPipelineWarmUp`), the shaders, modules and
  layouts for every listed pipeline are made on the render thread (quick:
  ports are fitted, earlier translations come from `cache/shaders.bin`),
  then worker threads (the hardware threads but two, at least one; at low
  priority, below the game's threads, since the menu's first frames can
  come while they run) make the pipelines into the shared cache, each
  taking the next in the list.
  The render thread takes them as they're done (`TakeWarmPipelines`, each
  frame and when a draw needs one it doesn't have); a draw that needs one
  before the workers get to it makes it itself, and the worker's copy is
  dropped. The log says how many were made and how long it took.
- The pipeline cache is written every 10 s and when the game's window
  closes (`Renderer_OnExit`, from `app_window.cpp`).
- `--native_renderer_warm_pipelines=false` turns the warm-up off (the list
  is still kept).

On D3D12 there is no pipeline cache of ours: the DXIL is cached in
`cache/dxil/` and the drivers keep their own. Making a pipeline there
includes DXC's compiles when the cache doesn't have them: each compile
takes a DXC compiler of its own (`Dxc`, more made as workers need them),
and a key being compiled on one thread is waited for, not compiled again,
by the others (`D3D12Device::CompileDxil`), so only one writes its file.

## Draws without an alpha test

Every game pixel shader ends with the alpha test (`xe_alpha_test_passes`,
`shaders/game/xe_interface.glsl`) and a discard, which turns off the GPU's
early depth test for every draw. A draw whose test always passes (compare
"always", not the dithered normals copy) gets a pipeline with
`XE_NO_ALPHA_TEST` (specialization constant 902) set, where the discard
compiles out (`kKeyNoAlphaTest`, a bit in `PipelineKey::light` so the
pipeline list's records keep their size). Only shaders whose SPIR-V has
the constant get the bit (`TranslatedShader::alpha_test_constant`), so a
header made before it changes nothing. `--native_renderer_no_alpha_test_pipelines=false`
turns it off. The course shaders' own fog discard (`course_fog.glsl`) stays.

## Frame dumps

F4's Performance tab has a "Dump this frame" button: the next frame is
written into a new folder `frame_dumps/frame_NNN` next to `sbx_pc.exe` (or in
`--render_frame_dump`):

- `frame.json`: every draw in order (target, primitive, both shaders with
  their hash, the port's hash and every float constant they read, the bool
  and loop constants, render states, vertex fetches, textures with their
  fetch constants decoded) and every resolve (source, destination, after
  which draw, which of the main view's it is).
- `textures/<address>_format<n>_<w>x<h>.dds`: each texture the frame read
  from guest memory, untiled and byte-swapped as the renderer loads it,
  every level and layer (cube maps as DDS cube maps), DX10 header. The
  fetch constant's swizzle isn't applied (it's in frame.json). Resolve
  destinations aren't written (their memory doesn't hold what was resolved
  into them); the resolves are in `resolve_*.pfm`.
- `shown.pfm` and `resolve_*.pfm`: the shown frame and the resolve
  destinations, as with `--native_renderer_dump`, which also writes
  `frame.json`.

`sbx_pc/tools/frame_dump/describe.py <folder>` lists the draws with the
game's names for them: the hand-written shader and its defines
(`src/renderer/shaders/*/variants.txt`), each constant's name (`matWVPVS`,
`DLightColor`, ...; from `src/renderer/shaders/game/shaders.json`), each
texture's sampler name (`tx0`, `spheretx0`, ...). `--ps <hash>` keeps one
pixel shader's draws (for example the garage car's paint, to see its lights
and maps), `--main-view` the 3D view's, `--resolves` lists the resolves in
order.

## XeGTAO and the G-buffer

`--ao` (off by default) runs ambient occlusion (CORTAO or Intel's XeGTAO,
by `--ao_method`; the `--ao_*` settings apply to both) on the 3D view in
the race view and the menu view (garage, shops, parking area: pitch 1280,
4x MSAA, drawn in tiles), kept over frames and applied before the
anti-aliasing and the post-processing. Glass, mirrors, the sky and light the
game adds (glows, underglow, headlights) are left out of it. Settings (F4,
Graphics > Enhancements > Ambient Occlusion): `--ao_quality` (0 low to 3 ultra, 2),
`--ao_denoise` (0 none to 3 soft, 2), `--ao_radius` (meters, 0.75),
`--ao_strength` (0-1, 1), `--ao_temporal` (the per-frame blend,
0.05; 1 turns the history off), `--ao_mirror` (off: the rear-view
mirror's own AO), `--ao_debug` (1 AO, 2 normals, 3 the denoiser's
edges, 4 motion vectors: red right, green down, blue left or up, full at
16 pixels a frame; 5 what `--ssgi` adds).

**CORTAO** (`--ao_method`, `cortao` or `xegtao`; `cortao` by default):
Daniel Isheden's CORTAO (`src/renderer/shaders/cortao/`, its headers
unmodified, MIT) takes XeGTAO's main pass and denoise; XeGTAO's depth,
normals (with the material normals merged), history and apply stay. Its
prepass packs XeGTAO's view z (handed over as 1 / z with depthScale 1,
depthOffset 0, so CORTAO's linearization gives z back) and the normals (z
flipped to CORTAO's view space) into 6 MIPs; the main pass traces 16 rays
with the 24x24x16 occluder lookup table (`generated_cortao_tables.h`, read
from a storage buffer) at 4, 8, 16 or 32 samples (`--ao_quality` 0-3)
over `--ao_radius`; its filter readies the term for the history. The
term goes out as XeGTAO's (r32ui, visibility x 255), raised to XeGTAO's
FinalValuePower (2.2) so both have the same contrast, over half XeGTAO's
radius times its radius multiplier (1.457; `XeGtao::kCortaoRadius`: over the
same radius its occlusion spreads about twice as far across the scenery),
reaching up to 0.3 of the view's height (CORTAO's default 0.2), with
`--cortao_backface_boost` (1.0) for the contact shadows under bumpers and
sills. XeGTAO's plane bias
(0.1 m: samples that close over the center's tangent plane, from the
material normals, don't occlude, fading in to twice it) is patched into
the main pass by `shaders/compile_cortao.py`, as `compile_xegtao.py` does
for XeGTAO; both go in CORTAO's parameter padding. No 16-bit types and
integer textures only fetched, never sampled, so the D3D12 path needs no
Shader Model 6.7. `RunCortao`; compiled by `shaders/compile_cortao.py` into
`generated_cortao.h`. `--ao_denoise` doesn't apply to it.

`ApplyXeGTAO` and `BuildDepthMotion` are in `src/renderer/passes_ao.cpp`; the
shaders in `src/renderer/shaders/depth_motion.frag` and
`src/renderer/shaders/xegtao/` (Intel's XeGTAO, compiled by
`src/renderer/shaders/compile_xegtao.py`, which patches `XeGTAO.hlsli` as it
compiles it; the file stays Intel's, and `xegtao/README.md` has its license).

**SSGI** (`--ssgi`, off; with `--ao`, grayed without it): one bounce of
diffuse light at the physical amount (`XeGtao::kSsgiStrength`, 1; more
only added noise), a soft accent to the AO, in `shaders/ssgi/`, on the AO's
depth MIP 0 and normals. Before the AO's apply (`TraceSsgi`) the view is
copied (resolved) as drawn, then at half size each pixel (one of each 2x2,
moving each frame) sends 6 cosine-weighted rays over its normal, 8 steps
out to 3 m (`XeGtao::kSsgiRadius`); the first surface a ray passes behind
(by over 1% of the depth, under 0.3 m plus the distance) gives its light,
times how much it faces back and a fall-off with distance, capped against
fireflies (`ssgi_trace.comp`). A history (`ssgi_temporal.comp`) blends it
at 0.1 a frame at 60 fps (scaled to the frame time), reprojected with the
motion vectors, dropped where the view-space depth isn't within 10% of the
one the point had last frame (the motion's .b) and on camera cuts, clipped to the 3x3
range widened by half. After the AO's apply `ssgi_apply.frag` adds it to
every sample, times an albedo stood in by the surface's own hue (0.45 gray
toward the hue), since the game keeps no albedo. Race and menu views
(the garage), wherever the AO runs. `--ao_debug=5` draws what it adds over
the frame: its color, as bright as its share of the pixel's own light
(full at twice the pixel).

- **Cameras.** Each command list hands over its camera (`CaptureListCamera`,
  `subtick/renderer_hooks.cpp`): camera pass 0's view-projection and
  projection in races; in menus the pass the 3D scene updates (the garage
  stage's step, the parking area's scene; `CarTransforms_MenuSceneCamera`).
  The rear-view mirror's camera (`--ao_mirror`) is the first pass after
  0 with a perspective projection of aspect 4 (within 0.05); its target is
  pitch 520, 4x MSAA, resolved at 512x128.
- **Depth and camera motion** (`BuildDepthMotion`, where XeGTAO runs): at
  the race view's second color resolve (`kXeGtaoRaceResolve`: the whole
  scene; the cars come after the first) or the menu view's first tiled
  resolve: depth as drawn, view distance, and camera motion from this
  frame's and last frame's view-projection (ours, per frame, since subtick
  blends the camera), or a moving object's (below). There is no separate
  G-buffer feature (the old
  `--gbuffer` is gone): the G-buffer to build new effects on is what the
  hand-written shaders write (below) with this depth.
- **Object motion** (`RecordObjectMotion`, `DrawObjectMotion`; race and
  menu views): every opaque draw whose vertex shader takes `matWVPVS`
  (c0-c3, as every model shader does) is matched to last drawn frame's
  same draw: its mesh (vertex shader, vertex fetches, indices) and, among
  draws of one mesh (wheels, the same car twice), the nearest matrix. Its
  reprojection (this frame's matrix inverted, then last frame's) goes in a
  per-frame buffer, and before the depth and motion the matched draws are
  drawn again into the view's ID target (`shaders/object_ids.frag`: the
  draw's number and depth). `depth_motion.frag` moves each pixel's point
  with its draw's reprojection where that draw's view distance is within 2%
  of the view's depth. Static scenery's reprojection is the camera's;
  traffic, wheels, the garage turntable and the parking area's cars get
  their own. A draw without a match keeps the camera's motion. (The game's
  own velocity pass, pixel shader 00000010, was tried first: it leaves out
  most car parts and the traffic.) A summary line ("object motion over N
  frames") is logged after 300 frames with object draws and every 3600
  after; frame dumps add, per view built that frame (race, menu, mirror),
  `velocity_<view>.pfm` (the merged motion; RGBA16F, .b last frame's view
  distance over this frame's), `depth_<view>.pfm` (depth,
  view distance) and `object_ids_<view>.pfm` (draw number, -1 none; depth).
- **Camera cuts** (`--reset_effects_on_camera_cut`): each list's camera
  carries subtick's count of the main camera's cuts
  (`CarTransforms_CameraCutSerial`); a frame where it changed has no camera
  motion, no AO history, and starts `--blur_frame_blend`'s ring again
  (`Passes::State::CameraCutFrame`).
- **XeGTAO** runs after the whole 3D scene: depth MIPs, normals, the AO
  term, its denoise, then a history pass (`xegtao_temporal.comp`:
  reprojected with the motion vectors, dropped where the history's view
  distance is over 5% from the one the point had last frame (the motion's
  .b: last frame's view distance over this frame's; until 2026-12-13 it was
  15% against this frame's distance, which let the ground just uncovered
  behind a car take the car's history, a trail at 60 fps), clipped to the 3x3 neighborhood's mean +- 1.5
  standard deviations; XeGTAO's noise moves each frame so it averages
  out). A point that a nearer surface close by moves differently from (a
  car's contact shadow on the ground it drives over: the ground's history
  keeps the shadow where the car was, and the depth test can't tell) keeps
  at most 3 frames of history, clipped to +- 0.5 deviations
  (`MovingOccluder`: 8 directions at 8, 24 and 48 pixels at 720p, scaled,
  looked for only where the history is kept, and done at the first sample
  at full strength;
  until 2026-12-13 this dragged a trail of shadow copies behind cars, seen
  through DLAA too since the AO is applied before it). The history (RGBA16F:
  visibility, view distance, frames) counts
  each pixel's frames: one just uncovered takes a depth-aware 5x5 average
  of the term for its first few frames, and the term's share starts at
  1 / frames down to `--ao_temporal`, so uncovered areas settle quickly
  instead of trailing noise. The result is multiplied into every
  sample of the 3D view before the anti-aliasing and post-processing.
- **What the hand-written shaders give it**
  (`src/renderer/shaders/game/xe_interface.glsl`):
  - A light target (location 2, RGBA16F, `xe_color_output`): the light a
    draw adds (the unlit material, additive blends, and light a shader
    marks with `xe_light_extra`, such as the course projector's underglow
    and headlights). The AO is applied as color x ao + light x (1 - ao).
  - A normals target (location 1, R32G32_UINT: the packed world-space
    normal and the fragment's view distance;
    `shaders/materials/normals_out.glsl`, `xe_out_normal`), written by
    every depth-writing draw of a shader with a normal. Course shaders
    without one pass the mesh's normal from fetch 93 (`STREAM_NORMAL_REG`,
    `shaders/vertex/model.vert`) when that stream starts right after the
    positions with as many vertices.
  - The AO's own depth (`xegtao_depth.comp`) is the normals target's view
    distances, over the view's depth where none was written;
    `xegtao_normals.comp` takes a normal only where its distance is the
    depth's (0.2% plus the depth's slope over a pixel), else the normal
    from depth.
  - Glass (`SBX_FAMILY` 4: shaders with `UV2_REG`, and `SBX_GLASS` in
    `shaders/post/variants.txt`, such as the windshield's
    `ps_4F4860F071E25904`) writes neither, so the AO looks through it.
    Additive draws never write the normals target.
  - Blended, non-additive model draws (wheels' alpha cutouts, grilles,
    cover glows) write the normals target only from a copy drawn first,
    color and depth off, with a dithered alpha test moved each frame (bit
    31 of the system flags, `kXeFlagSbxDitheredAlpha`); the history
    averages it into a smooth edge.
  - No-AO draws (bit 30, `kXeFlagSbxNoAo`: draws sampling the mirror's
    view, opaque draws without the depth test such as the sky) set the
    sign bit of their distance; `xegtao_depth.comp` writes a no-AO mask
    (R8) and the history pass sets the visibility to 1 there.
- **Plane bias:** a sample no higher than 0.1 m over the center's tangent
  plane doesn't occlude, fading in up to 0.2 m (`XeGtao::plane_bias`,
  passed in `GTAOConstants.Padding0`), so decals and parking markings make
  no AO.
- Surfaces drawn by a translated shader (`--native_shaders_off`) or without
  a pixel shader aren't in the AO's depth. Meshes authored flat (much of
  the parking area) give faceted normals, as their data has them.

## Post effects SBX adds

The game's own post effects (glow, motion blur, depth of field, tone
mapping) are its shaders, in `docs/shaders.md` ("Post effects", with
`--motion_blur_quality`, `--bloom_quality` and `--dof_quality`). These are SBX's, in the
shared passes (`passes_post.cpp`), so on both backends. Settings in F4, Graphics,
Anti-Aliasing and Experimental.

`--bloom` and `--motion_blur` (both on, Graphics > Enhancements > Post-Process) turn the
game's glow and motion blur off. `--bloom` is game state
(`src/hooks/post_effects.cpp`: Glow::SetStrength `sub_821359F0`, Glow::Record
`sub_821364B0`), so it works on both backends. A sample count for the motion
blur (the game's draw repeated at shorter lengths) was tried and dropped as
too subtle. The bloom's targets already draw at the frame's scale (256x144 is
768x432 at 4K).

The glow on frames without a tick (`GlowHistory` in `passes_state.h`): the
game copies the cross-faded glow (`E0D070FB58A4EA03`) into its history
texture only on ticks, and the star blurs after it read that texture, so
above 30 fps (and with the debug camera's pause) the bloom was the last
tick's. On a render-only frame the renderer makes that copy itself right
after the cross-fade, with the ticks' flags, having saved the history
first, and puts the saved history back at the frame's end: the stars read
this frame's glow, and the history still advances once a tick, so its trail
fades as before. If the game writes the history itself on a render-only
frame, its copy is kept. Frame dumps and `--native_renderer_log_glow` show
it as a history resolve (`h`) on render-only frames. The nitrous zoom blur
draws with the same shader into the main view; only cross-fades outside the
main view count, else the history's address and flags were the zoom's (the
glow history then resolved without its exponent bias -3: white haze).

- **One at a time** (`--anti_aliasing`: `off`, `msaa` default (with
  `--msaa`'s samples), `cmaa2`, `fxaa`, `dlaa`, `fsr` (FSR Native AA),
  `xess` (XeSS Native AA); no restart). The others draw the 3D views with
  one sample. A `--render_scale` other than 100 takes `--upscaler` instead.
  F4 grays out what isn't used: `--upscaler` at 100%, `--anti_aliasing`
  otherwise, `--msaa` unless MSAA is picked. (Only MSAA has sample counts:
  CMAA2 and FXAA have no such amount, and the upscalers' presets are the
  render scale.) The upscaler path still takes an MSAA view (its
  render-size targets resolved into the upscaler's input), unused for now.
- **Upscalers** (`--render_scale`, 25-200% a side of the 3D views, 100
  default: below 100 upscaled, above it supersampled; `--upscaler`: `dlss`,
  `fsr`, `xess`; at 100, `--anti_aliasing=dlaa`, `fsr` or `xess` runs the
  same upscaler at native size; no restart. The upscalers get their
  nearest quality preset (67%, 58%, 50%, 33%) and our render size.
  Supersampling runs the upscaler at the render size (native AA) and scales
  the result down into the full-size target with a linear blit (a box
  filter at 200%). The views always go through render-size targets
  (`render_res`, at 100% the same size) while an upscaler is on;
  `src/renderer/upscaler.h`, `upscaler_dlss.cpp`, `upscaler_fsr.cpp`,
  `upscaler_xess.cpp`, `Passes::State::ApplyUpscaler`). One interface
  (`Upscaler::Evaluate`), on Vulkan and D3D12; other libraries record into
  our lists through `CommandList::BeginNative` and `EndNative`.
  - **Where.** The race view at `kXeGtaoRaceResolve` (the whole scene,
    before the game's post) and the garage's view (and the menus' car
    views: the guest's 4x surfaces drawn while tiling) before its first
    tile is resolved. The draws before that are jittered (Halton 2,3,
    max(8, 8 / ratio²) phases, added to the system constants' NDC offset in
    the target's pixels, depth-only draws too); the depth and motion are
    built for them even without the AO (object motion included), with the
    jitter taken back out (`depth_motion.frag`'s third output is the R32F
    depth the upscalers read). Inputs: HDR color, motion at render size
    without jitter (last frame minus now, in render pixels), inverted
    depth, the upscaler's own exposure; a camera cut resets it. The
    surface samplers get log2(ratio) - 1 of mip bias on top of
    `--mip_bias` (NVIDIA's recommendation).
  - **Render size.** Below native the upscaled views draw into render-size
    targets (`Target::render_res`, keyed apart from the full-size ones;
    `State::IsUpscaledSurface`, `RenderSized`), so the depth and motion
    and the AO run at the render size too. The upscaler writes the
    full-size color target (made with storage use), and from then
    (`State::upscaled`) the resolves and the rest of the frame take the
    full-size targets. A resolve's clear after that clears the render-size
    twin too (the next frame draws into it). Native: into our own output,
    copied back over the view. A quality change (`SetUpscaleRatio`) drops
    the render-size targets and the race and garage views' depth and
    motion and AO once the GPU is idle; the next frame makes them again.
    Without the upscaler (or on a skipped frame) the render-size view is
    stretched into the full-size one.
  - **DLSS** through NGX, built when the DLSS SDK is in `thirdparty/dlss`
    (CMake's `SBX_DLSS_DIR`; `SBX_DLSS_DEV` takes the SDK's development
    runtime, with its on-screen information and debug keys).
    `nvngx_dlss.dll` ships next to the exe (`thirdparty/dlss/LICENSE.txt`).
  - **FSR** through the FSR SDK's signed loaders (`thirdparty/fsr`,
    Windows; FSR 4 on D3D12 where the GPU has it, else 3.1). The loader
    for the back end is loaded when FSR is first picked; the camera's
    near, far and field of view come from its projection.
  - **XeSS** through `libxess.dll` (`thirdparty/xess`, Windows). On Vulkan
    it's loaded at start: its instance and device extensions and features
    are asked for then (`presenter_vulkan.cpp`), and if the device can't
    be made with them it's made without, XeSS then off on Vulkan.
  - Vulkan: the upscalers' instance and device extensions are enabled
    where present.
- **Where they run.** Every method runs on the 3D view's whole scene
  (its second color resolve, before the bloom, motion blur and combine read
  it). In races
  that is the main view (pitch 1040, 2x MSAA, HDR stored at 8x; races make
  four main-view color resolves a frame). The garage and the menus' car
  views (pitch 1280, 4x MSAA, tiled, unscaled) are drawn whole, so they
  get their anti-aliasing once before the first tile is resolved, at the
  resolve's exponent bias. Both work on the samples tonemapped into 0..1
  (`shaders/aa_in.frag`) and undo it when writing back (`aa_out.frag`):
  an edge blended against a bright HDR pixel would otherwise stay bright.
  `--aa_debug` (Graphics > Debugging) shows where any method changed the
  picture, in red, the same for all of them. Where the anti-aliasing runs,
  `shaders/aa_debug.frag` writes how much it changed each pixel into a mask
  (R16 float, `MakeAaMask`): CMAA2's and FXAA's tonemapped input against
  the view after them, the upscaler's input against its output, or MSAA's
  samples against their average. After the post-processing the mask is
  blended over the picture in red (`aa_debug_show.frag`, `ShowAaDebug`), so
  the bloom never reads it: in a race at the game's final color (before
  the HUD), elsewhere (the garage) on the front buffer before it's shown,
  menus included.
- **MSAA** (`--anti_aliasing=msaa`; `--msaa`: `game` ("Original"), `2x`,
  `4x`, `8x`, `16x`; no restart): the
  samples of the surfaces the game draws with MSAA (the 3D views and the
  mirror). `game` keeps its own (2x race, 4x garage and mirror). The guest's
  MSAA mode still lays out EDRAM and tells the views apart; only our
  images' sample count changes. 8x and 16x only where the GPU takes them for
  every format involved (`DeviceCaps::max_samples`; F4 grays out the
  rest), else the most it takes. On a
  change, `RemakeMultisampledTargets` waits for the GPU and drops those
  targets and what was made for them (normals and light targets, the AA,
  final passes and frame blend, XeGTAO's sets on their views); the next
  draws make them again. Old settings files' `true`/`false` read as
  `game`/one sample.
- **CMAA2** (`--anti_aliasing=cmaa2`; `--cmaa2_threshold`, 0.05, lower
  finds more edges, no restart: a specialization constant, the kernels'
  pipelines kept per value): Intel's CMAA2, version 2.3 (Apache 2.0),
  `ApplyCmaa2`. `src/renderer/shaders/cmaa2/CMAA2.hlsl` is unmodified;
  `src/renderer/shaders/compile_cmaa2.py` patches and compiles it, for LDR
  input, into `generated_cmaa2.h`. The view's MSAA is resolved, CMAA2's four
  kernels (edges, dispatch arguments, process candidates, deferred apply)
  run, and the result is drawn back into every sample.
- **FXAA** (`--anti_aliasing=fxaa`): `src/renderer/shaders/fxaa.frag`,
  written after FXAA 3.11's quality algorithm, with luma from a tonemapped
  copy of the HDR values; `ApplyFxaa`. Same place as CMAA2: one full-screen
  draw back into the view.
- **Frame blending motion blur** (`--blur_frame_blend`, the blur's
  strength 0-1, 0 = off, Experimental; `--blur_frame_blend_center`, 0.3,
  the radius kept sharp; `--blur_frame_blend_edge`, 0.7, the radius of
  full blur; `--blur_frame_blend_shutter`, 1/8, the shutter in seconds or
  as a fraction): `src/renderer/shaders/frame_blend.frag`,
  `ApplyFrameBlend`, at the anti-aliasing's resolve, after it. A shutter
  as bxt.rs's Half-Life recorder blends sub-frames
  (https://bxt.rs/blog/motion-blur-for-half-life-video-recording-with-vulkan/),
  but sliding: each rendered frame shows the average of the main view's
  frames from the last shutter (a time, so it doesn't depend on the frame
  rate; a ring of up to 16 layers, the newest resolved into it), and, as
  in Halo 3, kept off the center (the current frame inside `center`, the
  average from `edge` out; radius 0 at the center to 1 at the corners).
  It needs `--subtick` and a high `--max_fps`. It restarts when a frame has
  no main view, and on a camera cut (above). Per-object blur comes for
  free, since the frames are the game's own interpolated ones.
- **Anisotropic filtering and mip bias** (`--anisotropic_filtering`,
  16x; `--mip_bias`, 0.0, negative is sharper; Graphics > Renderer > Textures): the
  samplers of 3D surfaces' materials (the shaders whose `SBX_FAMILY` is a
  model, course or glass one) get at least that anisotropy and the bias
  on top of the game's (`TextureCache::set_surface_filtering`). The game
  asks for none; its materials already pick MIPs from the screen
  derivatives at the render size.
- **Tone mapping** (`--tone_mapping`, `off` or `gt7`; `--tone_mapping_exposure`,
  stops; Graphics > Enhancements > Tone Mapping): the race's final color (ps
  `C5EDA6DC536A2095`, BUILD_OUT 66, into the main view) clamps to 1; the
  game draws no tone map or eye adaptation in races (frame dumps,
  2026-11-30). With `gt7` it's drawn without its clamps (sbx_sprite_mode
  5, `post/final_color.frag`), and at the main view's resolve after it
  (`ApplyFinalPasses`) `shaders/tone_mapping.frag` applies Polyphony's GT7
  curve. The menus' 3D view (garage, shops, parking area: 7e3, clamped only
  by its 8-bit resolve) gets the same passes before its first tile is
  resolved, after its AO and anti-aliasing (and the upscaler), on the part
  drawn, with its values taken at the resolve's exponent bias and written
  back divided by it (`input_scale`; `tiled_final`, one `FinalPasses` per
  view). Polyphony's GT7
  (`shaders/gt7_tone_mapping.glsl`, a port of the SIGGRAPH 2025
  sample, MIT; Rec.709 to 2020 and back around it). The game's 1.0 is the
  SDR paper white (250 cd/m^2): values to about 0.44 are unchanged, over
  that they roll off, reaching 1 at about 1.5 instead of clipping at 1.
  `--auto_exposure` (off; `_key` 0.18, `_range` 1.5 stops, `_low`/`_high`
  percentiles 0.5/0.95, `_speed` 1.5 a second, darkening half as fast):
  `shaders/exposure.comp`, one workgroup over a 128x72 grid of the view:
  a 64-bin log2 luminance histogram, the average between the percentiles,
  the exposure bringing it to the key, adapted and snapped on camera cuts.
- **HDR output** (`--hdr`, off, Graphics > Enhancements > HDR, a renderer reload;
  `--hdr_peak_nits` 0 (the display's, from D3D12's `IDXGIOutput6::GetDesc1`;
  Vulkan can't tell: 1000), `--hdr_paper_white` 200, read each frame): an
  FP16 scRGB swapchain (Vulkan `VK_EXT_swapchain_colorspace`,
  `EXTENDED_SRGB_LINEAR`; D3D12 `R16G16B16A16_FLOAT`, `G10_NONE_P709`);
  without one (Windows' HDR off) the presenter stays SDR and so do the
  passes. The game's frame stays 8-bit, so HDR rides beside it: `--hdr`
  turns on the GT7 path (the final color unclamped); at its resolve
  (`ApplyHdrScene`) the SDR result is kept (`Hdr::sdr`) and
  `shaders/hdr_tone.frag` maps the same scene for the display (the game's
  values read as 2.2-encoded, its white at the paper white, GT7's HDR curve
  to the peak, into scRGB). At the frame's end, before the Xbox gamma,
  `hdr_gain.frag` compares the frame with the kept SDR view: where they
  match (the 3D view, not the HUD, a fade or a menu) the gain is the HDR
  scene over the SDR one, else 1; after the gamma `hdr_encode.frag` turns
  the frame into scRGB at the paper white times the gain (`Hdr::out`, what
  the presenter shows). The gain takes the four texels around each frame
  pixel's place in the view, both as linear light, so a bright light's edge
  gets its own gain and no halo. The race's, garage's and parking area's
  3D view in HDR (each view's `FinalPasses` keeps its scene; the frame's
  last one is used); menus, movies and the HUD at the paper white (a
  letterboxed menu view below 16:9 too). HDR10 metadata (Rec.709
  primaries, D65, the peak as the most and the content's most, the paper
  white as the frame average) goes to DXGI's `SetHDRMetaData` and Vulkan's
  `VK_EXT_hdr_metadata` where the driver has it, again when they change
  (`hdr_present.h`). The F3/F4 overlay is drawn by ImGui into an 8-bit
  layer, then blended over the frame decoded and at the paper white
  (`HdrOverlay`, `shaders/hdr_overlay.frag`), in a window-sized FP16 image
  the presenter copies as it is.
- **Reflections over the AO**: the lit material's environment reflection
  (`ENV_CUBE`, `ENV_SPHERE`) also goes to the light target
  (`xe_light_extra`, `materials/lit.frag`), so the AO doesn't darken it
  (paint, mirror pods).
- **CAS** (`--cas`, off; `--cas_sharpness`, 0.5): AMD FidelityFX CAS
  (`shaders/cas/`, MIT; `shaders/cas.frag`, sharpen only), after the tone
  mapping at the same resolve, written back into the view's samples, so
  the HUD isn't sharpened. Race, garage and parking area.
- **Menu texture filtering**: on whenever the frame isn't the game's own
  1280x720, with no setting. The UI movies' point-sampled pictures are
  filtered in the sprite shaders: "Menu texture filtering" in
  `docs/shaders.md`.

## Debug camera

Graphics > Debugging's button, or F6 (`renderer/debug_camera.h`; groundwork
for a photo mode): the game pauses and a free camera takes the frame
camera's place, in races, the garage and the parking area. Needs
`--subtick`; not in an online race.

- **Pause**: every pass is render-only (no ticks released,
  `FramePacer::SetPaused`; frames at `--max_fps`), the progress between
  ticks held, so the cars stay where they were drawn; the pad isn't read
  for the cars meanwhile. On resume the tick clock goes on from there.
- **Camera**: the game draws from it, so its culling and every draw's
  matrices follow. Before each `CameraPass::Update` of the frame camera's
  pass (the race's pass 0, the menus' scene camera: the one the last list
  was drawn with) the camera's eye, a target ahead and up (with its roll)
  are written in and the game's roll set to 0
  (`CarTransforms_DebugCameraBeforeUpdate`); after it the near plane is
  0.1 m where the game's is farther (`DebugCameraNear`; the depth rows are
  put back when it's off); `--camera_fov`'s code takes
  the camera's field of view on pass 0 (hor+ kept). Off, the pass's values
  are put back. The world's up is the game camera's up without its roll,
  and the screen's right comes from the game's view, so the controls follow
  whichever way the game's axes go.
- **Controls**: WASD move, Q/E down and up, the right mouse button held to
  look, Shift 5 times faster, Ctrl 5 times slower, Z/C roll, the wheel the
  field of view (10-120), H the HUD; the pad: the left stick moves, the
  right looks, LB/RB down and up, the triggers slower and faster, the D-pad
  up and down the field of view. Not while the F4 panels are shown.
- **The renderer**: going on and off is a camera cut (no AO, SSGI or
  upscaler history across it). The camera's own motion gives the motion
  vectors (cars and scenery hold still), so the temporal effects work
  while it moves. The game's motion blur is off (its last view-projection
  is the paused tick's). The glow takes no history while paused
  (`hooks/post_effects.cpp`), so the bloom is the current view's alone
  (with the glow on render-only frames, below). H hides the UI library's
  draws, and in races the game's quads into the frame that don't cover it.
- Field of view on menus' scene cameras other than pass 0 isn't applied.

## F4 overlay

An ImGui overlay of SBX's own, drawn by the renderer on both backends
(`overlay.*`, with `vulkan/overlay_vulkan.*` and `d3d12/overlay_d3d12.*`;
ImGui's SDL3, Vulkan and DX12 back ends come from the SDK's ImGui checkout,
and ImGui itself is the SDK's, in `rexruntime`). It is drawn each frame
after the game's frame and before the present, at the window's own
resolution, in the font Intel One Mono (embedded,
`generated_overlay_font.h`, SIL Open Font License) with a lime accent.

- F4 shows and hides the settings window ("SBX (F4 to close)"): a search
  across every setting, tabs (Graphics, Game, Overrides, Logging, ReXGlue,
  Renderer, then any other group, then Performance: the frame's stats and
  "Dump this frame"), and a save bar for `sbx.toml`. F3 cycles the
  performance overlay (`--hud`: off, simple, advanced, verbose; CPU,
  memory and GPU load from `system_stats.*`). Advanced and verbose also
  show the threads' times, ms each, averaged over half a second: "Tick
  pass" and "Render-only" are the main thread's work for a logic pass and a
  render-only pass (from the pass's start to its list's hand-over), each
  with its draw step (the Draw message) and how many a second
  (`subtick::FramePacer::LatestPassTimes`); "Main waits" is the main
  thread's time between passes (the frame in flight, the pacing); "Render"
  is the render thread's work for a frame (its first command to the
  present, less the wait for a frame in flight), with that wait ("GPU
  wait") and the present (with vsync double or triple, the wait for the
  display). They also show the render timings below ("Render timings").
- The Graphics tab is in nested sections: a setting's group "Section/Part"
  is a part (a tree node) in its section (a collapsing header), the
  section's own settings first; the sections Window, Graphics API,
  Renderer, Enhancements, Game, Debugging in that order (`GroupedFlags`).
  `sbx.toml`'s section comments follow ("Graphics / Renderer / Textures").
- Settings are `SBX_SETTING_*` (`src/base/settings.h`). Most apply at once;
  the back end, window size and aspect, and post-process qualities with a
  renderer reload ("Switching without a restart"); those marked
  `sbx::kRestart` are shown "(restart)" and apply at the next start.
- The overlay runs on the render thread. SDL events reach it from the main
  thread through a queue, only while it's shown; while it's shown the
  mouse cursor is shown and SDL's text input is on.
- The system's side (`overlay_system.*`): the system dialogs
  (`src/system/system_ui.h`: the game's message boxes, the disc error)
  centered over a dimmed screen, taking the keyboard, mouse and player 1's
  pads while open (the game's input reads neutral); the achievements'
  pop-ups at the bottom (5 seconds, `--achievement_popups`) and F4's
  Achievements tab (before Performance), with the achievements' pictures
  as ImGui textures (`SDL_LoadPNG`, uploaded by the back end, again after
  a renderer switch). Japanese text comes from a system font merged into
  the built-in one when there's one (Yu Gothic, Meiryo or MS Gothic on
  Windows, Noto Sans CJK or Droid Sans Fallback on Linux).

## Render timings

F3's advanced and verbose views (and the F4 panels) show where the render
thread's and the GPU's time goes, averaged over half a second
(`frame_timings.h`). Nothing is timed while they're hidden: each zone and
GPU section is then one predictable branch.

- **GPU time**: timestamps in the frame's command list, read back when its
  frame-in-flight slot comes round again (its fence is waited on: no
  stall), 64 a frame at most. The time between two stamps goes to the
  innermost section open then (`timings::GpuScope`): `motion`
  (`BuildDepthMotion`), `AO` (`ApplyXeGTAO`, less SSGI), `SSGI`,
  `upscaler`, `AA` (`ApplyAntiAliasing`), `post` (`ApplyFinalPasses`,
  `ApplyFrameBlend`), `output` (`Passes::EndFrame`: the frame copied out,
  HDR output, gamma; `--display_angle`), `present` (the presenter's
  overlay and copy to the window, up to its last stamp, written by
  `Presenter::FrameEnding` before the list ends), and `game`: the rest
  (the game's draws, clears, resolves and its own post effects). The
  total is the first stamp to the last; texture uploads (their own list,
  submitted first) aren't in it. Advanced shows the three largest
  sections, verbose every one.
- **Draw CPU**: the render thread's draw path, `rdtsc` (steady_clock
  elsewhere) summed a frame: `draws` is every draw command's register
  read and draws (`Passes::AfterDraw`, `InlineDraw`); inside it
  `constants` (`PlaceConstants`), `textures` (`TextureSets`), `pipelines`
  (the pipeline key and lookup) and `submit` (the state calls and the
  draw). Tick replay's kept draws are in the steps, not in `draws`.
- **Draw caches** (verbose, a frame): texture sets made and found from
  earlier frames, how often the set cache was dropped, and the share of
  constant blocks found earlier in the frame.

## Frame pacing

How `vsync` presents, per backend (`presenter_vulkan.cpp`,
`presenter_d3d12.cpp`; the swapchain has 3 images, 2 with double):

| `vsync` | Vulkan | D3D12 (flip-discard) | Frames started by |
|---|---|---|---|
| off | IMMEDIATE (else MAILBOX) | `Present(0, ALLOW_TEARING)` | the pacer's clock (`max_fps`, -1: the display's rate) |
| fast (default) | MAILBOX (else IMMEDIATE) | `Present(0, 0)`: the newest frame at each refresh | the display's refreshes (`vblank_pacing`), else the pacer's clock |
| double, triple | FIFO, 2 or 3 images | `Present(1, 0)`, 2 or 3 buffers | the present's wait |
| adaptive | FIFO_RELAXED | `Present(1)` while frames keep up, else `Present(0, ALLOW_TEARING)` | the present's wait |

A pass's frame is drawn and presented when the next pass starts
(`functions.md`, "Subtick"), so frames are presented a frame period
apart. With fast and a CPU clock at the display's rate, that clock isn't
the display's: the two drift, and while the presents sit near a refresh
the render thread's few ms of jitter put two frames in one refresh (the
first dropped) and none in the next (the last shown twice). Each frame's
blend is still for its own time, so on screen motion jumps a frame ahead
and stops a frame, in bursts of seconds. Uncapped (`max_fps` 0) hides it:
each refresh shows the newest of many frames, all sampled close to it.

**`vblank_pacing`** (on; vsync fast with `max_fps` -1; Windows): a thread
waits for each vertical blank of the window's display (the display
driver's `D3DKMTWaitForVerticalBlankEvent`, `vblank_clock.cpp`) and hands
the pacer a filtered time of the last one and the measured period (the
median of 32; none while it's more than 5% off the display's reported
rate, as with variable refresh, so the pacer keeps its own clock). The
pacer (`FramePacer::VblankSlot`) then starts each pass at a slot one
refresh after the last, placed so its present lands a quarter of a
refresh after a refresh (the kick-to-present time is measured,
`OnPresented`): one new frame each refresh, with most of a refresh's
slack for the render thread and the GPU. A tick due before a slot is
released at that slot (up to a refresh late; its progress still counts
from when it was due, so the tick clock doesn't move), and with
`even_frame_pace` each frame is blended for a refresh after the last.
The log says when frames are on the display's refreshes and when they
fall back ("frame pacing: ..."). Elsewhere (Linux) the pacer keeps its
own clock; FIFO (double, triple) is the smooth choice there.

Off doesn't tear on Vulkan in a borderless window on Windows when the
driver presents Vulkan through a DXGI swapchain that the compositor
shows (NVIDIA's default present method); D3D12's off asks for tearing
and tears in a borderless fullscreen window that gets independent flip.

## Hitch log

`log_hitches` (off) logs a line for each frame longer than `hitch_ms`
(50) or than `hitch_factor` (2.5) times the median of the last 128 and 2
ms over it, at most 10 a second (`hitch_log.cpp`). A frame is from one
present's return to the next. The line has:

- the render thread: waiting for the list (the main thread late), the
  wait for the frame in flight (the GPU), its own work, the present;
- the main thread's last pass (a tick's or render-only): its work, its
  draw step and the wait after it (`FramePacer::LatestPass`);
- the draw CPU zones (as F3's, timed while the log is on);
- what was made: pipelines and shader translations (count and ms),
  textures made and uploaded (MB, ms, hashing), texture library redraws
  taken (and the time: a disk read unless read ahead), texture sets made, guest
  memory copied into the mirrors and from them to GPU memory
  (`frame_costs.h`);
- the game's loads since the frame before (`base/load_counts.h`): files
  delivered (MB, the loader's read waits, callbacks), sound banks made,
  and the main thread's wait for its loads (`Archive::WaitIdle`);
- the GPU's time by section, when its frame-in-flight slot is read two
  frames later (the line waits for it).

## The draw path's caches

What `Passes::State::Draw` keeps so each draw does less (all on the render
thread):

- **Texture sets across frames** (`--native_renderer_keep_texture_sets`,
  on). `texture_sets` (by the bound views', samplers' and layout's
  handles) isn't cleared each frame: its sets live in pools of their own.
  It's dropped when the texture cache destroys a view
  (`TextureCache::views_destroyed`; views are destroyed frames after
  they're retired, and a new view may then get a destroyed one's address),
  past 16,384 sets, or when a pool can't give a set. A dropped cache's
  pools are reset once every frame that may have used them is done (a
  full ring of frames later) and used again. Resolves and texture writes
  change what a fetch constant answers, not the views a set holds, so
  they need no drop. Off: dropped every frame (as before).
- **Constants shared within a frame** (`--native_renderer_dedupe_constants`,
  on, with `reuse_constants`). A block not equal to the draw before's is
  hashed and looked up among the frame's blocks of the same range (its
  bytes kept on the CPU side for the compare: the ring is write-combined
  memory); found, the draw points at it. Forgotten at the frame's start and
  when the constant block in use changes. A kind of block (system, vertex
  floats, pixel floats, bool/loop, fetch) whose lookups found under a
  tenth last frame isn't looked up, except every 64th frame.
- **Per draw**: the last answer of `GetTarget` for color and depth (forgotten
  when targets are dropped); the effect pages
  (`replaced::IsEffectPage`) from a per-thread copy made again when they
  change, asked only for draws into a view with view targets; the shader
  info only there too; `NormalsFor` once a draw (`BeginRendering` takes it);
  the texture binding layout on the `TranslatedShader`; the last pipeline
  layout and the last pipeline key (pipelines are never dropped); the
  main view's pixel shader list searched once a frame per shader.

## Tick replay

`tick_replay` (Game/Frame Rate: off, check, on; experimental, off by
default): the frame drawn on a tick is kept, and the frames between ticks are
drawn again from it with their constants moved to the frame's point in the
tick, instead of the game's draw step running on render-only passes. Races,
settled menus (garage, parking area) and the debug camera take this one path.
Off draws as before (render-only passes); check draws as off and compares
(below).

Tick replay is no longer developed (2026-12-16): inferring how each recorded
constant moves is where its bugs came from. Render-only passes (the game's
draw step run again each frame between ticks, from the cars and cameras
blended in guest memory) are the default path; tick replay's code stays
behind its setting. With it off, the F4 menu and the launcher gray out the
settings that only work with it (`tick_replay_ui`,
`tick_replay_reflection_map`, `tick_replay_light_lag_fix`,
`tick_replay_move_constants`, `tick_replay_self_test`, `log_tick_replay`).

The render-only path's checks (`--log_subtick`, Logging, off by default: for
testing, it costs frame rate; `SubtickCheck` in `renderer/kept_frame.*`, called from
`Passes`): with tick replay off, every fourth tick the float constants of the
tick frame, the first render-only frame after it and the next tick frame are
recorded (draws as `FrameKeeper` records them, without owners: the tags are
off). The draws are matched in order between the three frames (alike in
shaders, view, target, primitive type, index count and register numbers, a
short look-ahead; others skipped), and each value that changed is counted
as on the path, held at the tick's value or off it, with the same test as
tick replay's smoothness check (`SmoothCheckValue`; the frame's share
`(a - a0) / (1 + a1 - a0)`, each frame's point in the tick noted at the
hand-over in `ListCamera::amount`). Captures across a camera cut, without a
frame between, or with the next tick not the following one are dropped.
Every 5 s a "subtick: smoothness" line gives the counts (light registers and
each view apart) and the cost per frame, and a second line the registers
most often held or off (shader, register, the share against the one wanted,
the three values). A self-test as tick replay's (a frame between drawn at the
tick's own point must equal the tick frame) isn't done: it would need a
render-only pass at the tick's point that isn't shown. Values only the frame
between changed ("changed only between ticks") point at what a render-only
pass doesn't put back (`subtick/per_frame_logic.cpp`).

What the first log showed (2026-12-16, 60 Hz, KD3 Akagi; ~96% of changed
values on the path) and what changed:
- The game's motion blur (`ECB3EE190A8221F4` c100-c103, drawn on the blur's
  own target: nearly all of "other targets held") was held on every frame
  between: `MotionBlur::Record` (`sub_82134EC8`) takes the previous
  view-projection once a logic pass, so the blur grew through the tick and
  snapped back. Now (`--subtick`, tick replay off, in a race, no debug
  camera; `hooks/post_effects.cpp`) every frame's c100 is camera pass's
  view-projection one tick before the frame's point: each frame's is kept
  with its point (ticks + progress) and the one a tick back lerped from the
  two around it. That keeps the game's blur length at any frame rate and is
  what tick replay gives its frames (one tick behind, below); the renderer's
  own motion vectors keep using the last shown frame. After a cut (history
  started again) the oldest kept frame is used, so the blur builds up over a
  tick. The game's +8080/+8144 are left as it would leave them.
- Light slots a frame late: the cars' shaders take the headlights' slots
  (places p8-p15, beams p24-p31) from the globals `Scenery::Draw`'s
  `RecordHeadlightProjectors` writes, but `CarScene::DrawObjects` draws the
  cars before `Scenery::Draw`, so they drew the last frame's slots. The log's
  "off" entries fit that exactly: the share is 1 minus the wanted share (the
  frame between shows the tick frame's light, the next tick frame the frame
  between's), flagged only when frames are unevenly spaced. In a race
  `Car::TickUpdate` (the Update message) sets the racers' poses before the
  draw step, so `CarTransforms_BlendAll` blends them on every pass: the
  projectors (`DrawRaceProjectors`), other cars' lights (`SetCarLights`) and
  the scenery's slots use the pose the car is drawn with, on tick frames
  too (no sign in the log of a light a tick ahead on either kind of frame). Now `Race::DrawStep` writes the slots again
  right before `CarScene::DrawObjects` (`game::SceneryPrewriteLightSlots`,
  `game/course_scenery.cpp`): this frame's poses, in the order the last
  pass's last `RecordHeadlightProjectors` used (the mirror's pass trades
  slots 0 and 1), only when the scenery wrote them on the pass before, with
  `--native_course_scenery` and with tick replay off (it has its own lag
  fix). No projectors are recorded and nothing is noted. Also without
  `--subtick`, where the lag was a whole tick.
- Small changes in the projector rows (c88, c120) and the cars' c0-c3 near
  the threshold, off with the car's own WVP alike, are the car's motion
  (cockpit, slow), not a light leaving its car.
- The paint's reflection map (`29700DFE68415F45` into pitch 280, MSAA 2:
  camera pass 4): c0-c2 held and c3 changed only on frames between, a few
  hundred a window. Not explained yet; left as is.
- The wheels (`BAC3D418152C1FBA` c0, c1, c4, c5 held) spun and steered
  once a tick: `Car::TickUpdate` sets their spin and mount matrices (car+80
  to car+592) once a tick. Now blended with the car's matrix
  (`--subtick_wheels`, on by default; `car_transforms.cpp`, functions.md,
  "Subtick"). The spin is blended by its angle, so at speed (about 1 rad a
  tick) its rows move on an arc: the check may count some as off the path
  rather than held.
- The cost: the check measures itself at about 0.2 ms a frame (1.5 ms on a
  recorded frame), and with tick replay off nothing else of tick replay's
  runs per draw. Both logs are now off by default. With them off nothing of
  the check runs (`SubtickCheck::EndFrame` returns at once), the pacer keeps
  no timing sums (`FramePacer::OnTickReleased`) and the "tick replay:
  drawing/timing" lines are only logged with tick replay on or check (with it
  off their "main thread" sums were a clock read and a lock a tick: they
  measured the pacing, they didn't cost it).
- Off mode, reviewed again (2026-12-17, frame rate reported down since
  2026-12-13): every tick replay step is behind the mode or a recording
  flag: no tags, notes, camera ends, UI samples, light lag, feedback copies
  or held releases; per draw two flag tests. `TickReplay_Mode` is asked
  per queued chunk and object, so it keeps the parsed setting (a pointer
  test). What did change for every mode since 2026-12-11: `vsync` triple by
  default (was fast: FIFO now, so a frame over a refresh waits for the next
  one) and the AO history's moving occluder search (now only where the
  history is kept). F3's thread times tell where a frame's time goes.

Tags (main thread, `subtick/tick_tags.*`):
- Owners: `Car::DrawUpdate`'s wrapper tags its drawing with the car (address;
  world matrix at +16), the garage stage and the parking area's scene with
  `kOwnerStage` (innermost wins). `RenderQueue::Add` notes each chunk queued
  with the owner then. A chunk no one owns is scenery or screen space.
- At the hand-over (`Renderer::WaitForFrame`'s wrapper) the pass's chunk owners,
  the frame's point in the tick (`amount`), the camera cut and debug camera
  flags go with the list (`TickListInfo`, `Renderer_OnListHandedOver`). A
  tick's list also carries each car recorded this tick with its two poses and
  the main camera (pass 0 in races, the menu scene's camera in menus) and the
  mirror's camera at the blend's two ends: the pass rebuilt by
  `CameraPass::Update` from each end's values (eye, target, up, roll; plus
  `--camera_fov`'s projection) and put back byte for byte
  (`CarTransforms_CameraEnds`). Not blended (a cut, the debug camera): the same
  camera at both ends.
- Render thread: `RenderQueue::Render` runs each queued chunk inside
  `TickTags_ChunkBegin/End`, so `TickTags_DrawOwner` gives each draw's owner
  exactly. Without `native_render_queue` every draw is owner-less.

The keeper (`renderer/kept_frame.*`, in `Passes`):
- Each draw after it is issued: owner, view (race, menu, mirror, another
  target), shaders, primitive type and index count, inline or not, and the
  vertex and pixel float constants the shaders read, by register. The frame's
  other entries in order with their arguments: clears, resolves, tiling,
  tiled resolves, the front-buffer resolve, movies.
- A tick's frame becomes the kept frame unless it holds a movie or a readback
  (a frame dump), or came without tags; then the frames until the next tick
  draw as today. The kept frame notes the guest memory mirror's slot it read.
- Check mode: every frame between ticks is recorded too and compared draw by
  draw with the kept frame (matched in order with a short look-ahead):
  - c0-c3 (world x view-projection): predicted as
    `C x VP(a0)^-1 x [W(a0)^-1 x W(a)] x VP(a)` (the car part for a car's
    draws), both register layouts tried (rows, columns); the camera at the
    frame's point is the ends blended (placement rigid, projection linear),
    `VP(a0)` the camera the tick's frame drew with. Also the blended camera
    against the camera the frame was drawn with.
  - Other vertex registers that change: the eye at the frame's point, a row of
    the owner car's world matrix, or moved as c0-c3.
  - Pixel registers that change (lights): a point or direction carried by a
    car's move, a view-space one following the camera, or a car's in view
    space.
  - `log_tick_replay`: every 5 s, frames kept and why not, the share of draws
    matched, c0-c3 predicted right per layout and the worst miss, the camera
    blend's worst error, and the 16 most changed vertex and pixel registers by
    shader with the rule that explained each.

Step C, drawing between ticks (on):
- Main loop (`subtick/renderer_hooks.cpp`): in races and settled menus, when
  the render thread's own loop runs (`Renderer_BetweenTicksLoop`), every pass
  is a tick (`WaitForNextTick`): no render-only passes. Its list is marked
  `TickListInfo::between_ticks`. While the debug camera holds the game (no
  ticks), each pass's list is handed over as a tick's: kept and drawn as it
  is, with no frames between.
- Render thread (`FrameDriverLoop`, `game/framework.cpp`): after a tick's
  frame it waits for the next list with a timeout at each `--max_fps` slot
  (-1: the display's rate; 0: no wait); with no list by then it draws a frame
  between ticks (`Renderer_DrawBetweenTicks`) at
  `a = min(1, a0 + (now - s0) / tick)`, `a0` the tick frame's amount and `s0`
  when it started (the next tick frame starts as late after its tick). No
  frame once `a` reaches 1, or if it wouldn't be done (by the last frames'
  cost) before the next list: the next tick's due time plus how late this
  tick's list started after its tick (the main thread's logic and hand-over).
  The list always goes first. With vsync double or triple (presenting waits
  for the display) the k-th frame between is shown k refreshes after the
  tick frame, so it's drawn at once at `a = a0 + k * refresh / tick`, as many
  as the tick has whole refreshes for less one (one at 60 Hz, three at 120
  or 144 Hz); its cost is its work, without the presenter's wait for the
  display. The cost estimate eases down while it stops frames. `--log_tick_replay`
  also logs, every 5 s, the tick frames armed for frames between, why the
  others weren't (per reason), the frames between drawn, and why drawing
  stopped; and the timing: each kind of frame's time with its wait in the
  present, a tick's list's kick to its frame's start, and the main thread's
  late releases, tick logic and wait for the last frame.
- Recording (`Passes`, tick frames only): each draw with its device words
  (render targets, depth, shaders, declaration, index buffer, scissor), the
  registers `ReadState` changed since the last draw (`ReadRegisterNumbers`,
  `MergedRegisterNumbers`), its inline vertices, the vertex shader microcode
  it ran (the library's patched copy, or else the object's own microcode as
  patched in place for its declaration, once per object and declaration a
  frame: the library patches the object again for later draws, so between
  ticks it may hold another declaration's patch, which drew other draws'
  texture coordinates and normals), and the keeper's draw it became;
  the shaders each draw resolved (translations, interface) and the words it
  read from its render target, depth and index buffer objects (frames
  between read none of these live: the game frees, reuses and patches
  shader and buffer objects as areas stream and assets load, which drew
  wrong geometry and materials between ticks; a draw with none resolved on
  the tick isn't drawn);
  clears, resolves, tiling, tiled resolves and the front-buffer resolve with their arguments
  decoded (`ClearItem`, `ResolveItem`, `BeginTilingWith`, `TiledResolveWith`,
  `FrontBufferResolveWith`). The guest's command data isn't read again.
- A frame between ticks (`Passes::DrawKept`): the registers set back to the
  tick frame's start, then every entry runs again through the same code as
  on the tick, so Passes' own work runs live each frame: the AO and SSGI,
  motion vectors (the frame's blended camera is `Renderer_ReplayingCamera`),
  the upscalers with this frame's jitter, frame blend, glow, tone mapping and
  HDR, the final passes and `--display_angle`. Each draw's float constants
  are the kept ones moved to `a` (`Draw` takes them instead of the device's):
  - c0-c3, if `C x VP0^-1` (or `C^T x VP0^-1`) is affine (a world draw),
    become `C x VP0^-1 x [W(a0)^-1 W(a)] x VP(a)` in that layout (the car part
    for its car's draws); `VP(a)` from `tick_math::BlendCamera`, the mirror's
    draws with the mirror's camera; through the draw's own depth range when
    its view-projection's near and far planes aren't the kept camera's
    ("Depth ranges" below). Others (screen space) are left to D.
    Camera-centered draws (the sky: no owner, their world at the eye, by
    shaders once two tick frames with the eye moved had them there) keep
    their world at the eye: `W(a0)` moved by the eye's move, then `VP(a)`.
    Moved as world draws, a dome near the far plane crossed it where the
    camera moved toward it (no depth clamp) and was cut away between ticks.
  - Other vertex registers holding the tick's eye get the eye at `a`; rows or
    columns of the owner car's world at `a0` get it at `a`.
  - Then `KeptPatches_Apply` (step D) with the draw's inline vertices.
  Inline vertices go into this frame's part of the mirror's inline region.
  `Renderer_ReplayingLogicList()` is false, so the glow cross-fade and its
  history restore run as on today's in-between frames.
- Mirrors: the front mirror the tick frame read stays the front (it swaps only
  on a tick's list) and is never written while frames are drawn from it;
  frames between ticks need `mirror_by_tick` without per-draw mirroring
  diagnostics; with tick replay on, `mirror_to_both` leaves the front as the
  tick left it (its writes wait until it is the back again).
- Cuts: a cut tick's camera ends are the same camera, so nothing moves and the
  temporal passes reset on the tick frame as before.
- No added lag: with tick replay the main thread doesn't wait for the next
  tick at the pass's end (`Renderer::WaitForFrame`) but right after the next
  frame's kick (`FrameDriver::StartFrame`, `FramePacer_AfterFrameKick`), so a
  tick's list is drawn as soon as it's recorded and the next tick's input is
  read after the wait, as before.
- Releases: what a list with frames between ticks releases (`Resource::Release`
  pairs, the release list's deletes) is held and let go as the next list
  starts rendering (`RenderQueue::Render`), so the kept draws' objects stay
  valid for the whole tick. Lists without frames between release at once.
- The game's motion blur: c100-c103 (the last view-projection) hold the
  draw's c0-c3 as the last tick frame drew it (the next tick's c100-c103 are
  this tick's c0-c3 bit for bit, same layout). A scenery draw's move on the
  way there, `c100 + (a - a0) x (C - c100)` with C the tick's c0-c3, so each
  frame's previous view is one tick behind its camera and reaches the next
  tick's value as it comes. Moved with the camera's change instead
  (`C x VP0^-1 x VP(a)`), it kept the last tick's step relative to the frame's
  view and jumped back at each tick (off the smoothness check's path, more so
  with the camera's shake). A car's draw (its next value depends on its own
  world) and one too far from c0-c3 (a cut) still move with the camera.
  `--log_tick_replay`: a "motion blur" line counts both.
- Guest memory read by frames between ticks: vertex and index data come from
  the pinned mirror (triangle fans' indices too); shader objects and surfaces
  stay valid (releases held). Texture data stays as the tick frame left it:
  frames between ticks don't take the game's texture writes
  (`TextureCache::set_hold_writes`), which wait for the next tick frame (the
  game may be writing the next tick's textures meanwhile); nor a reload the
  tick frame put off (staging full), which would read the memory as it is
  now. A resolve's destination is the texture as the tick read it (its
  fetch constant kept with the resolve), not as its object is now: the game
  may have pointed it elsewhere since, while the draws sample the tick's.
- Feedback targets: a resolve destination the tick frame sampled before it
  wrote it (last frame's picture for the nitrous blur, eye adaptation, the
  glow's history). A frame between steps the effect once from the tick's
  result (the frame shown before it) and puts that result back at its end, so
  the history steps once a tick and is never older than the last frame shown.
  Starting from the tick's own input instead showed a picture a tick old, its
  lights a tick behind, on every frame between.
- Changed constants nothing proves to move (a scrolling texture, water, a
  fade) move on from the tick frame only where all four components moved by
  the same step (within a tenth) on the last three ticks running, and only
  for registers no car or camera ever explained in any draw of that shader
  (a light whose proof missed one tick isn't time-like); otherwise they keep
  the tick's value. Off with `tick_replay_move_constants`.
- Draws on other targets drawn through the main camera (smaller copies of the
  main view, as the depth and masks its full-screen passes sample in screen
  space: c0-c3 is a world matrix times the main camera's view-projection) move
  as the main view does, so they stay under what samples them. Which camera
  drew a draw on another target (the main camera, the reflection map's, a
  headlight's projector) is told by the closest fit: `C x VP^-1` through the
  draw's own depth range is the draw's own world (the identity for most of the
  course, rigid for cars) only through the camera that drew it; through
  another it's sheared and scaled by the two cameras' difference
  (`FitError`, the world's shape error). Affine alone can't tell: a
  perspective draw comes out affine within its tolerance through any
  perspective camera (row 3's tolerance scales with the translation), and a
  depth range that makes the last column exact can always be found. Taken in
  a fixed order, main-view copies and the reflection map's draws were moved
  through a headlight's projector or the main camera, off the path on every
  frame between.
- The paint's reflection map (camera pass 4 in the 2D map's mode, a 256x256
  4x MSAA target: pitch 280, MSAA 2) has its own camera: from the reflection
  center (the followed car in the outside views, 1 m ahead of the eye in the
  cockpit and hood views, raised by the course's reflection lift) toward the
  main camera's eye, up (0, 1, 0), 80 degrees. The paint (`lit.frag`,
  `sphere_reflection`) looks it up through the normal and the frame's eye and
  view, so a map left at the tick slid under the paint between ticks and
  jumped at the next (the reflections' jitter). The main thread notes the
  pass with a tick's list (`TickListInfo::reflection`: its ends by
  `CarTransforms_CameraEnds`, the pass's eye and target being blended like any
  camera pass's; and its view, projection and view-projection as drawn), and
  frames between draw the map again through that camera at their point
  (`tick_math::BlendCameraFrom`, as the mirror's): a draw on the map's target
  whose c0-c3 fits it (either layout, its own depth range) as the main view's
  draws are moved, a car's with its car's move too; its eye and view
  registers with the map's camera. Left as the tick drew it on a camera cut,
  with the debug camera, in the cube's mode (mode 1), and with
  `tick_replay_reflection_map` (Graphics > Game/Frame Rate, on) off. If the
  paint samples the map before the frame draws it (last frame's map), the
  map's resolve isn't stepped as a history (feedback targets below): each
  frame samples the last frame's redraw, as the game does at the frame rate.
  `--log_tick_replay`: a "reflection map" line (draws moved, cars', camera
  centered, through their own depth range; left as drawn and why; resolves
  not stepped as a history), and the smoothness line counts c0-c3 of the
  "reflection map" moves.
- Other draws on other targets (shadow and light maps, with cameras of their
  own) are drawn as the tick drew them, cars' too: a car's shadow stays at the
  tick's pose until the next tick (counted in the log line as cars' draws on
  other targets).
- Draws with no owner whose world (c0-c3 through their camera's
  view-projection) moved with one car on the last two ticks (a car's light,
  glow, neon or projector recorded outside the car's own draw) move with that
  car, in step C and for step D's constants.
- Not drawn between ticks (the tick's frame stays up, 30 fps that tick): a
  tick with a movie or a frame dump, one whose draws name an object its list
  released (`TickTags_NoteReleased`; only when releases aren't held), online
  catch-up ticks (the next tick is already due), and anything after a renderer
  reload until the next tick.

Step D (`renderer/kept_patches.*`, `subtick/ui_blend.*`): after step C's
camera and world patches, `KeptPatches_Apply` changes each kept draw drawn
again (`KeptPatches_BeginFrame` once a frame between ticks):

- Each new kept frame is matched draw by draw with the last one (same shaders,
  owner, type, count, view, color target and textures), only when the last one
  was the tick right before: in order within each run of equal draws, and
  where a run grew or shrank each takes the nearest by its vertex constants.
  Draws left over are matched again without their textures, each taken only
  when its world shows the same object (unmoved, or moved with its car; on
  another target, its c0-c3 unchanged). A draw with no match, or whose
  registers or inline vertex size changed, is drawn as the tick drew it. Every
  kept tick frame is taken into this history as it's kept
  (`KeptPatches_OnTickKept`), whether or not frames between are drawn from it,
  so a tick drawn with none (a hitch) doesn't cost the next ticks their proof.
  The proof itself (`KeptPatches_AnalyzeTick`) runs right after the tick
  frame's present, so neither the tick frame nor the frames between pay for
  it (the first frame between does it if the present didn't come). Nothing is matched, proven
  or learned across a camera cut or a camera change (the cut flag, the debug
  camera, a new projection): that tick's frames between move only by step C.
- Other targets (shadow maps, reflections, glow and blur targets: not a view,
  the frame or a frame-sized target) get no step D patch (those drawn through
  the main camera, and the reflection map's, still have c0-c3 moved in step
  C). What samples them (the
  shadow matrices of the draws that receive the shadows) is the tick's too, so
  shadows stay consistent with the map. Check mode lists the targets whose
  c0-c3 changed between ticks.
- Screen-space: draws on a view or frame-sized target that nobody owns, whose
  c0-c3 (if any) has no perspective divide and isn't explained by the
  camera's change. A 3D draw is the camera's (step C) or drawn as the tick
  drew it. A screen-space value is moved on from the tick frame by the last
  tick's change, at the frame's time since the tick frame (`a - a0`), only
  when it moved alike over the last two ticks (same direction, the two steps
  within half of each other, under half its size): a value that starts,
  stops, turns, blinks or switches keeps the tick's value rather than
  overshooting and stepping back at the next tick (the menus' flicker). The
  tick frame itself shows the tick's values, so moving forward keeps the
  motion one way. Inline vertices: only each vertex's first four words (its
  position), only ordinary floats, and all or nothing per draw (a glyph that
  changed or a sprite that started moving keeps the tick's vertices); texture
  coordinates and colors stay as the tick drew them. Eased motion (menu
  slides) isn't steady, so this alone left the UI at 30 Hz; the UI movies'
  draws take the next point instead.
- UI movies (`tick_replay_ui`, Game/Frame Rate, on by default;
  `subtick/ui_samples.*`, `renderer/kept_ui.*`): on a tick, right after a
  movie's outermost advancing update (`UiMovie::Update`, r4 0, in
  `per_frame_logic.cpp`), the movie is drawn twice more without advancing:
  from its animation lists before the update with the running animations
  moved on by 1 and 2 (half a tick and a whole tick, in 60ths of a second;
  clamped, looping ones not wrapped), as render-only passes draw it with tick
  replay off. Track writes are put back and sounds dropped as on render-only
  passes; the ticker's x is blended at the sample's time. The samples' draws
  go nowhere: `RenderQueue::Add` drops them and the command lists are put
  back. Their vertices (`UiMovie::DrawQuad`, and each queued text's glyph
  draws after `Font::Draw`) are paired with the tick's own draws in order by
  what tells them apart (layer, texture, blend, vertex count; a text's id,
  layer and font channel), with their scissors, and go with the list
  (`TickNotes::ui_draws`, only draws that move, and for one tick those that
  just stopped). A frame between finds a kept draw by its tick vertices and
  draws it between the tick and the half-tick sample, then the half-tick and
  the whole-tick sample, at `a - a0`: the tick frame shows the movies at the
  tick's time with the 3D at `a0`, so the UI moves on from there as the
  cameras and cars do, and reaches the next tick's draw (the whole-tick
  sample) as it comes. Positions and texture coordinates are lerped, colors
  per channel (fades); texture coordinates that jump (another sprite of the
  sheet) stay the tick's. A text whose glyphs changed or that scrolls moves
  as a whole by its style's move (not across a ticker's wrap, a jump over
  64). A clipped draw's scissor moves with it (the kept device words, for
  that draw). A draw with no match in a sample, or one shown on only one
  side, is drawn as the tick drew it (no ghost, no early pop); a draw that
  stopped since the tick before is held at the tick's vertices, not carried
  on by the screen-space extrapolation. Nothing changes the tick frames
  themselves. Values set by game code each tick rather than by an
  animation (the HUD's needles, numbers) are the same in the samples and
  are left as before.
- Constants (lights, projected headlights, underglow, reflections): each vertex
  or pixel register that changed between the two tick frames, and each run of
  four as a matrix, is explained once a tick against the draw's own car's move
  first, then the camera's change, the other cars' moves, and the cars' moves as
  the camera sees them. Each car is tested at three points of its motion (its
  blend's move between the two tick frames, its tick pose's move, and its move a
  tick earlier: lights built from a transform a tick off). The closest fit wins;
  an earlier source keeps it unless a later one misses by less than half as
  much, and another car's (not the draw's own) that a second car also fit is
  used only once the same car proved it on two ticks running, so cars driving
  alike in a pack aren't taken for each other (one that only that car fits is
  used at once). A single register as a point or direction (a light's
  position), as a row of a matrix stored by rows (a world or view), or as a
  column of one stored by columns on the change's other side (a projector or an
  inverse view, as a reflection lookup uses); four as a matrix multiplied on the
  left (a projector or inverse view by rows, a world or view by columns); or the
  eye. Frames between ticks move it the same way to their point, from the kept
  frame's values, so headlights projected on the road, underglow and reflections
  follow the cars and the camera with no tick of lag. Proof is strict: the
  change must be clearly larger than rounding and the miss small next to the
  change, so a value that only nearly fits (a fading color or attenuation while
  the camera barely moved) is never moved. A register that didn't change keeps
  its value, and so does one nothing explains: in the part shaders c8-c15 are
  `PntLightPos` (c16-23 `PntLightAtten`, c47-54 `PntLightColor`), so an
  unexplained change there is the game giving the slot another light (the
  nearest lights per object), a switch, not motion. Vertex constants the camera
  and world patches already moved (c0-c3, the eye, the owner's world rows, the
  motion blur's matrix) stay theirs.
  A register a car explained in some draw of its shader that misses every
  source's strict fit is moved with the car whose move misses it by under a
  third of its change (the draw's own car first, another only when no second
  car fits so loosely): a car's light built from the body's sprung transform,
  or barely moving, kept at the tick's place would sit a tick behind its car
  on every frame between.
  The cars' shadow projectors (game/scene.cpp: the two ground shadows seen
  from straight above, `matTXVPVS` c70-c73 and c74-c77 in the projected course
  shaders, and the sun's, c14-c17; the front end's sun shadow) are fitted
  around the camera's view between a little below the car and above it each
  tick (`FitShadowProjector`); their passes draw the car from above (its
  shadow and its neon's glow) and the course samples them through the same
  matrix, with `ProjectionPos` (pixel c68-c69) the ground plane (up, the car's
  height). The main thread notes each projector and plane with the list
  (`TickListInfo::projectors`, `projector_planes`). Frames between keep them
  and the receivers' constants as the tick drew them, and move the cars drawn
  through them instead: c0-c3 = W x P becomes C x P^-1 x [W(a0)^-1 W(a)] x P,
  exact for any W (a scaled or mirrored part too). P is the view-projection
  the draw was recorded with: the game's part draws into the shadow passes
  (`DrawWithShadow`, the ground shadows' `DrawGroundShadow`) note it around
  the draw (`TickTags_CasterBegin`, `TickListInfo::casters` and
  `caster_chunks`; the sun's is the projector times the shadow view), and
  every car object `Recorder::RecordObject` records notes the
  view-projection it was recorded with (`TickTags_NoteObject`; a queued
  chunk whose first slot is that object takes it, any pass). Those are told
  apart by origin, not shape (the ground shadows' and the neon's projectors
  are perspective warps, the sun's is orthographic): a shadow projector's
  is one a pass's depth draw began with or one of the noted projectors
  (`TickListInfo::caster_shadow`); the rest (the main view's smaller copies,
  the mirror, a headlight, a reflection) go their own paths. An untagged
  car draw on a depth target only one noted P drew to takes that P.
  Otherwise, with no recorded P at all, P is the noted projector whose world
  comes out most rigid, then nearest a car (its own car when tagged), counted
  apart in the log. The car is the draw's own (its owner tag), else the nearest within
  6 units. The shadow and the neon then stay under the car. A draw's other four registers that
  hold its world as c0-c3 implies it (`matWorldVS`, where lighting and the
  shadow maps are looked up) move with it, here and for a car's draws in the
  main view, so a part (a wheel, a door) shades where it is drawn; the
  receivers' patches leave them alone. The
  headlights' projector (c87-c90) is the car's own: its pass draws the cars
  and the course from the light into a map the course samples through the
  same matrix (the shadows other cars cast in the beam). The main thread
  notes it with the light's place (`TickListInfo::headlights`; its car is the
  nearest within 4 units). Frames between move it with that car, P(a) =
  [W(a0)^-1 W(a)]^-1 x P, in the receivers (always that car's move, never
  another car's fit) and draw its map again through P(a): a car's draw as
  C x P^-1 x [its car's move] x P(a), the course's as C x P^-1 x P(a), through
  the draw's own depth range. The map and the beam then agree, so the shadows
  in it stay with their cars. A draw with no recorded view-projection is
  taken by the projector it fits best, and only when it fits better than
  through the main camera or the reflection map's (the closest fit, above).
  A car's draw recorded through that projector (its object's view-projection)
  moves exactly with its own car, scaled or mirrored parts included. The
  headlights' light slots the course takes (each light's projector, c119 on,
  its place and its beam's direction, `Scenery::RecordHeadlightProjectors`)
  are noted too (`light_projectors`, `light_vectors`), and the car shaders'
  sphere-map view (`matView`) is the tick's camera view: after the patches,
  every draw's constants equal to one of these, matched to the last tick or
  not, are set to the frame's value (the light's car's move, the frame's
  view), so no beam or light keeps the tick's value on some draws while the
  map moves. The lighting eye (`EyePos`, p4) goes with that view: any
  register equal to the tick's eye is set to the frame's, or a frame between
  lit with the frame's view and the tick's eye (specular and reflections a
  step off every other frame). A 3x4 `matView` (p0-p2 only) is matched too.
  The tick before's light slot notes go with each tick's list as well
  (`previous_light_*`): a draw that took its slots before the game moved the
  lights holds those, a tick behind, and is moved with the same car, so it
  stays a tick behind on every frame as the tick frames show it.
  `--tick_replay_light_lag_fix` (on) removes that lag: the tick's notes and
  the tick before's pair up by their place in the list (the game notes its
  slots model by model, pass by pass), the same kind and the same car, and a
  tick frame's live draw whose light slot registers (pixel p8-p15 places,
  p24-p31 beams, vertex c119-c138 the slots' projectors) hold a value of the
  tick before takes the paired value of this tick (`FixLightLag`, by bits).
  The kept frame records those, so frames between start from this tick's
  values. A register the tick frame still drew with a tick before's value
  (unpaired, paired two ways, or outside those registers) moves with its car
  from that value: frames between must continue what the tick frame showed.
  (Until now a frame between gave such a register its pair's value: a light
  slot's beam, p24-p31, a tick ahead of the tick frames on every other frame,
  the strobe the self-test showed as "noted value" differences at the tick's
  own point.) The "lights:" line counts the tick before's notes left unpaired
  and paired two ways; the self-test lists the registers drawn a tick late.
  The noted places and beams are matched before the lighting eye, so a lamp
  near the eye (a bumper camera) moves with its car. Notes are only made
  with tick replay on or check, so the fix needs one of those.
- Light slots move as one light. A lit pixel shader's slot k is its place
  (p8+k), falloff (p16+k), beam (p24+k), cone (p32+k) and colors (p47+k,
  p55+k). After the analysis its beam takes its place's patch (same source
  and car, as a direction), or is kept when its place is. A slot whose light
  switched since the last tick (its place jumped over 4 units, or its falloff,
  cone or colors changed by over 2%) keeps the tick's place and beam: moved
  across the switch, one light would slide toward the other.
  Other course projectors are moved as whole matrices only: four registers
  proven a matrix, or all four a car's rows before, move with a car that fits
  them loosely (under a third of their change) or are kept whole, never one
  row alone (a row moved without the others jumps the light). The camera has
  no precedence over a car: a chase camera moves almost as the car does, and
  a projector moved by it drifts off the car between ticks, so the closer fit
  wins.
  A register explained as the camera's on two ticks is of that kind for its
  shader: in every draw of that shader it moves with the camera even when it
  switched, the draw changed or has no match in the last tick (not when it
  held the last tick's value while the camera moved, or is empty), so no
  draw's lights stay a tick behind the camera. A register a car carried in
  any draw, or one that changed some other way as often as it fit, isn't.
  `tick_replay_move_constants = false` keeps all of these as the tick drew
  them (to tell whether something wrong between ticks comes from them).
- The course's light billboards (`Billboards::BuildVertices`) are world-space
  quads in the billboards' ring, read from the pinned mirror: step C moves
  them with the camera; they face the tick's camera (turning them for the
  frame's camera needs their vertices rewritten per frame between: open).
- `--log_tick_replay` also logs, every 5 s, what the frames between ticks
  did with their draws: moved by the camera, by a car, camera-centered, not
  moved, on other targets; screen space moved on or kept; draws unmatched;
  constants moved by the camera, the own car, another car, a car as the
  camera sees it, or by kind (matrices and eyes among them), or changed and
  kept; sprites moved; and the vertex
  shaders drawn from the library's copy, as patched on the tick, or with a
  declaration mismatch; draws on other targets moved with the main camera;
  owner-less draws moved with a car; and other cars' constants kept while
  waiting for a second tick's proof; ticks not analyzed after a camera cut or
  change; draws matched only by the looser pass; constants moved with a car
  they fit only loosely; and the car-carried registers still kept or held
  back most often, with how far the nearest car misses them.
- `--log_tick_replay` also logs, every 5 s, the UI movies' line: draws moved
  to the frame's time (with their scissor), held as the tick drew them, and
  the main thread's movie updates sampled, draws noted moving or still after
  moving, draws with no match in a sample, texts moved as a whole and
  samples skipped (a command list chunk open or 3/4 full).
- World sprite lists are recorded with a draw per sprite under tick replay
  (`sprite_lists_one_draw` applies only with `tick_replay` off), so the
  corner moves below see the original's layout.
- World sprites, light trails and the opponent marker: their recorders note,
  on a tick, each sprite's corners as recorded and at the blend's two ends
  (`TickNotes_AddSprite`/`AddCentred`, sealed with the list in
  `TickTags_TakeList`). Inline vertices holding a recorded corner (world x, y,
  z, or projected by the kept frame's view-projection) move by the corner's
  change to the frame's point (the recorded corner moved by the ends' change
  from the tick's point, projected or not, less the recorded corner): at the
  tick's point they are exactly what the tick drew (set to the corner's value,
  a vertex that matched it only within rounding moved there: the self-test's
  rare inline difference).
- The cameras of a frame between (the kept draws' moves, the eye, the sprites
  and `Renderer::BlendedCamera` for SBX's own passes) are the camera the tick
  frame drew with, moved by the ends' change from the tick's point to the
  frame's (`tick_math::BlendCameraFrom`). The ends are rebuilt from the cars
  at the blend's two ends and miss the drawn camera by a little; taken as they
  are, every frame between sat that little off the tick frames around it,
  which showed as a faint strobe on lit and shiny surfaces. Every move is
  worked out as a difference from no move (X - I, in double: the camera's
  VP(a) - VP0 = D x VP0 + V(a) x dP with VP0 the view-projection the draws
  used; a car's W0^-1 x (W(a) - W0); through a projector P^-1 x (M - I) x P),
  added to the tick's own value (`tick_math::ApplyDelta`): at the tick's
  point it's exactly the tick frame's (composing VP0^-1 x VP(a) in float was
  up to 0.1% off through the headlights' projectors), and the game's
  view-projection is used as it is, not rebuilt as view x projection.
- Depth ranges (`tick_math::DepthRange`): draws in the camera's views can
  come with a view-projection whose depth mapping isn't the kept camera's
  (the same view and field of view, other near and far planes), so their
  c0-c3 is `W x VP0 x K`, K the identity but its depth column. Taken as
  `W x VP0`, the world `C x VP0^-1` recovered had the camera's translation in
  its homogeneous w: frames between moved such draws (most of the course)
  several times too far or too little and turned their direction rows, while
  the tick frames on both sides agreed (the smoothness line's "off the path,
  share 0" on c0-c3 of the course shaders, the tick and next tick values
  nearly equal and the frame between off: a judder of the whole view at the
  tick rate). K is worked out from C (W is affine: K's depth column is the
  one that gives `C x K^-1 x VP0^-1` the last column (0, 0, 0, 1)) and every
  camera move of c0-c3 (world, a car's, camera-centered, other targets drawn
  through the main camera, the motion blur's c100-c103) goes through it:
  `X_K - I = K^-1 (X - I) K`, still exactly 0 at the tick's point (the
  reflection map's and the headlights' maps' draws too, through their own
  cameras). The world
  rows moved with a car's draw (`matWorldVS`), the camera-centered test, and
  step D's owner-less-draw inference and own-world test take the world
  through K too. A difference that isn't in depth only (x or y feeding the
  depth) is moved as before and counted. `--log_tick_replay`: a "depth
  ranges" line every 5 s (draws moved through their own range, left as
  before, and up to four ranges seen as `z' = k2 z + k3 w` with a shader).
- The glow history: SBX restores the tick's history at every frame's end
  (`GlowHistory`), so each frame cross-fades once from the tick's history. The
  kept cross-fade must run as a frame between ticks does
  (`Renderer_ReplayingLogicList()` false), so `UpdateGlowHistory` copies and
  `RestoreGlowHistory` puts back as today. That history is the tick frame's
  own result, so the cross-fade's weight (the history's, the quad's vertex
  alpha) is raised to the frame's share of a tick since the tick frame: at
  the game's weight a frame between was a whole tick's step past the tick
  frame, and the glow around moving lights changed every other frame. The
  nitrous zoom blur (the same shader into the main view, last frame's view as
  its history) is weighted the same way.
- The patches' camera and car changes (`ChangeTo`'s view change, the cars'
  moves, a car as the camera sees it; an eye moved by the eye's move) are worked out as I + a^-1 x (b - a)
  in double (`ChangeBetween`): exactly I at the tick's own point (in float,
  view0^-1 x view0 moved a far point's w by up to 4%), and with an exact
  (0, 0, 0, 1) last column, so a point's w never moves.
- `--tick_replay_self_test` (logs only; needs tick replay on): once
  a kept frame, a slice of 32 of its draws (the next 32 each tick, round the
  frame) are worked out at the tick's own point through the same steps a frame
  between takes (camera and world moves, patches, noted values), without
  drawing, and compared with what the tick frame drew. At that point every
  move is no move, so any value that differs is a bug: every 5 s a line counts
  the draws and values that differ and lists the registers most often off
  (shader, register, the step that changed it, the draw's kind, the tick's
  value and the frame between's). Register words, textures and targets are
  replayed from the tick's words, so only float constants and inline vertices
  are compared. The glow weight above is left out (at the tick's point its
  result equals the tick frame's though its inputs differ). The same line
  also checks, at the frame between's own point, the pairs that must move
  together: lighting eyes left at the tick's eye in a camera draw, and light
  slots whose beam turned while their place stayed; and counts the light
  registers the tick frame drew a tick late (the tick before's notes, by
  shader and register). Its time is on the line and on the "timing" line
  (the whole frame each tick cost about two frames between: 11-17 ms).
- `--log_tick_replay`'s smoothness check: every fourth tick, the first frame
  between's constants as drawn (after every step) are kept and, at the next
  tick frame's analysis, compared register by register (draws matched between
  the two ticks) with the tick frames on both sides: a value moving with its
  source lies on the way from one to the other at the frame's share,
  (a - a0) / (1 + a1 - a0). Every 5 s a "smoothness" line counts the values
  on that path, held at the tick's value (a step at the tick rate), and off it
  (alternating every other frame: a tick late or early on frames between
  only, or changed only between ticks), the light registers (eye, slots,
  projectors) apart, and lists the registers most often held or off (shader,
  register, the share against the one wanted, the three values). Values that
  are a noted projector's row or ground plane (the cars' ground shadows'
  `matTXVPVS` and `ProjectionPos` in the receivers) are kept with their maps
  by design and counted apart, not as held. c0-c3 are also counted by how
  step C moved them (on/held/off per move kind, and those through their own
  depth range), and each listed c0-c3 register names its move.
- The cockpit needles are drawn by `Car::DrawUpdate` (owned by the car), at the
  tick's gauge values as render-only passes drew them: they move with the car's
  patch.
- The debug camera: its ends are its pass at the last two ticks
  (`TickBlend_DebugCameraEnds`). While the game is paused there are no ticks,
  so each pass's list is drawn as a tick's (step C).

## Build notes

- How the SDK is configured for the renderer (`REXGLUE_USE_VULKAN=ON`,
  `REXGLUE_USE_D3D12=OFF`: the renderer needs the SDK's Vulkan headers,
  `thirdparty/vulkan-headers`), SDL as a DLL and `sbx_xenos_shaders`:
  `docs/build_run.md`, "Windows". The SDK's own D3D12 backend is unused;
  SBX has its own. The Vulkan SDK install isn't needed for the headers.
- The Vulkan ImGui back end is built with `IMGUI_IMPL_VULKAN_NO_PROTOTYPES`:
  Vulkan is loaded at run time, so it takes its functions from us.
- Compiling the shaders needs `glslangValidator` and `spirv-opt`
  (`src/renderer/shaders/compile_game.py`, `docs/shaders.md`).

## Not known yet

- The command handler matches below 0.8 (commands 5, 11, 22, 30), and the
  lower-confidence library matches from the port (ITC address → SBX address,
  by calls, with the match score): `8229E3F0` → `8229BDA8` (0.99),
  `8229F1B0` → `8229CB08`, `8258E698` → `825742A0` (0.87), `822A6738` →
  `822A3D58` (0.60), `822A67B0` → `822A3DB8` (0.75; with `822A6738`, the
  reference counting). Exact ones for comparison: `8229E848` → `8229C1F8`,
  `8229E908` → `8229C2B8`, `8229DCC0` → `8229B698`, `8258EE98` → `82574AA8`,
  `822ADE30` → `822AABF0`, `825A7410` → `8258CB90` (memcpy), `8229DC28` →
  `8229B600`, `822A8808` → `822A5DB0`. ITC functions with no SBX match at
  the time: `82304258` (use unknown), `825BD8F0` (called by the replay
  hooks, likely the draw handler), `825BE708` (the indexed draw the
  packet-free draw path calls) and the draw path around `822AD`-`822AE`.
- The device fields marked "to check", the tiling flag's bit, and the
  shader object fields (+24, +48, +600; the vertex shader patcher matches
  0.97, so they're probably the same).
- `sub_822AAF10` and `sub_822AAFF8`, SBX-only draw helpers.
- Whether the deferred kicks' device offset in `gpu_link.cpp` (+13036) is
  SBX's.
