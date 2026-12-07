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
| `src/renderer/` (the front end) | `renderer.h` (the interface the game side calls: list handover, movies, frame end, exit), `command_lists.cpp` (the lists handed to the render thread: logic or render-only, and their cameras), `gpu_link.cpp`, `replay_hooks.cpp`, `draw_packets.*` and `state.*` (the device fields and the recorded command list), `buffers.*` (vertex and index data in guest memory), `app_window.*` (the SDK app's window and ours), `disk_cache.*` (the cache folder), `pipeline_list.*` (the pipelines to make at start), `frame_dump.*` (frame.json and DDS writing), `replaced_textures.*` (the texture library's redraws), `system_stats.*` (CPU, memory and GPU load for the F3 overlay), `frame_costs.h`, `gpu_memory.*`, `xbox_gamma_table.h`. |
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
| Layouts and barriers | Resource states, tracked per texture subresource as commands are recorded. Buffers are tracked per command list (they return to COMMON after each). Storage writes and reads are UAV barriers. |
| Dynamic depth bias, primitive restart's index size | In the pipeline on D3D12: a pipeline is made again per depth bias and index size it's drawn with. |
| Triangle fans | Lists, made in the mirror by the passes (`DeviceCaps::triangle_fans`). |
| Buffer/texture copies | Rows aligned to 256 bytes at 512-byte offsets; the caller's rows are repacked by the CPU when they aren't (texture staging is cached memory for that; readbacks are copied out once the GPU is done). |
| Blits | A copy when not scaled, else a triangle drawn by the backend. |
| Clears outside rendering | Through a render target view (copy-destination textures can be render targets for it). |
| Swapchain | Flip-discard, 3 buffers; `vsync` (on, fast, off) as Vulkan's FIFO, mailbox and immediate. |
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
  its `BindingDesc` says `read_only` (the guest memory's mirror is in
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
(`passes.cpp`).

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
`state.cpp`, `gpu_link.cpp`, `draw_packets.cpp`, `passes.cpp`,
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
  `passes.cpp` follows this table.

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
spanning is off there (greyed in F4, logged); run with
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
  then a worker thread makes the pipelines into the shared cache. The
  render thread takes them as they're done (`TakeWarmPipelines`, each
  frame and when a draw needs one it doesn't have); a draw that needs one
  before the worker gets to it makes it itself, and the worker's copy is
  dropped. The log says how many were made and how long it took.
- The pipeline cache is written every 10 s and when the game's window
  closes (`Renderer_OnExit`, from `app_window.cpp`).
- `--native_renderer_warm_pipelines=false` turns the warm-up off (the list
  is still kept).

On D3D12 there is no pipeline cache of ours: the DXIL is cached in
`cache/dxil/` and the drivers keep their own.

## Frame dumps

F4's Performance tab has a "Dump this frame" button: the next frame is
written into a new folder `frame_dumps/frame_NNN` next to `sbx.exe` (or in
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

`ApplyXeGTAO` and `BuildDepthMotion` are in `src/renderer/passes.cpp`; the
shaders in `src/renderer/shaders/depth_motion.frag` and
`src/renderer/shaders/xegtao/` (Intel's XeGTAO, compiled by
`src/renderer/shaders/compile_xegtao.py`, which patches `XeGTAO.hlsli` as it
compiles it; the file stays Intel's, and `xegtao/README.md` has its license).

**SSGI** (`--ssgi`, off; with `--ao`, greyed without it): one bounce of
diffuse light at the physical amount (`XeGtao::kSsgiStrength`, 1; more
only added noise), a soft accent to the AO, in `shaders/ssgi/`, on the AO's
depth MIP 0 and normals. Before the AO's apply (`TraceSsgi`) the view is
copied (resolved) as drawn, then at half size each pixel (one of each 2x2,
moving each frame) sends 6 cosine-weighted rays over its normal, 8 steps
out to 3 m (`XeGtao::kSsgiRadius`); the first surface a ray passes behind
(by over 1% of the depth, under 0.3 m plus the distance) gives its light,
times how much it faces back and a fall-off with distance, capped against
fireflies (`ssgi_trace.comp`). A history (`ssgi_temporal.comp`) blends it
at 0.1 a frame, reprojected with the motion vectors, dropped where the
view-space depth changed by 10% and on camera cuts, clipped to the 3x3
range widened by half. After the AO's apply `ssgi_apply.frag` adds it to
every sample, times an albedo stood in by the surface's own hue (0.45 grey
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
  `velocity_<view>.pfm` (the merged motion), `depth_<view>.pfm` (depth,
  view distance) and `object_ids_<view>.pfm` (draw number, -1 none; depth).
- **Camera cuts** (`--reset_effects_on_camera_cut`): each list's camera
  carries subtick's count of the main camera's cuts
  (`CarTransforms_CameraCutSerial`); a frame where it changed has no camera
  motion, no AO history, and starts `--blur_frame_blend`'s ring again
  (`Passes::State::CameraCutFrame`).
- **XeGTAO** runs after the whole 3D scene: depth MIPs, normals, the AO
  term, its denoise, then a history pass (`xegtao_temporal.comp`:
  reprojected with the motion vectors, dropped where the view distance
  changed by over 15%, clipped to the 3x3 neighborhood's mean +- 1.5
  standard deviations; XeGTAO's noise moves each frame so it averages
  out). The history (RGBA16F: visibility, view distance, frames) counts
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
shared passes (`passes.cpp`), so on both backends. Settings in F4, Graphics,
Anti-Aliasing and Experimental.

`--bloom` and `--motion_blur` (both on, Graphics > Enhancements > Post-Process) turn the
game's glow and motion blur off. `--bloom` is game state
(`src/hooks/post_effects.cpp`: Glow::SetStrength `sub_821359F0`, Glow::Record
`sub_821364B0`), so it works on both backends. A sample count for the motion
blur (the game's draw repeated at shorter lengths) was tried and dropped as
too subtle. The bloom's targets already draw at the frame's scale (256x144 is
768x432 at 4K).

The glow on frames without a tick (`GlowHistory` in `passes.cpp`): the
game copies the cross-faded glow (`E0D070FB58A4EA03`) into its history
texture only on ticks, and the star blurs after it read that texture, so
above 30 fps (and with the debug camera's pause) the bloom was the last
tick's. On a render-only frame the renderer makes that copy itself right
after the cross-fade, with the ticks' flags, having saved the history
first, and puts the saved history back at the frame's end: the stars read
this frame's glow, and the history still advances once a tick, so its trail
fades as before. If the game writes the history itself on a render-only
frame, its copy is kept. Frame dumps and `--native_renderer_log_glow` show
it as a history resolve (`h`) on render-only frames.

- **One at a time** (`--anti_aliasing`: `off`, `msaa` default (with
  `--msaa`'s samples), `cmaa2`, `fxaa`, `dlaa`, `fsr` (FSR Native AA),
  `xess` (XeSS Native AA); no restart). The others draw the 3D views with
  one sample. A `--render_scale` other than 100 takes `--upscaler` instead.
  F4 greys out what isn't used: `--upscaler` at 100%, `--anti_aliasing`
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
  every format involved (`DeviceCaps::max_samples`; F4 greys out the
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
  memory and GPU load from `system_stats.*`).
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
