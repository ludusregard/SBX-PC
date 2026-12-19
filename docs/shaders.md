# Shaders

The game's shaders written as GLSL for the renderer, one file per
shader in `sbx_pc/src/renderer/shaders/game/`, made by
`sbx_pc/tools/shader_port/` from the game's shader files (see
`docs/game_data.md`, "Shaders", for the file format and where they load).
The part files' shaders (the cars' and the course objects' materials) have
their own page for the mod tool: `docs/part_shaders.md`. How the renderer
draws with them (the pipeline, the G-buffer targets the hand-written
shaders write, the post effects SBX adds) is in `docs/renderer.md`.

Status: all 160 shaders found are ported (39 vertex, 121 pixel), and all
160 have hand-written versions. Each port was run against the SDK's
translation of the same microcode with random inputs, and every pixel and
vertex output matched bit for bit (`tools/shader_port/check`). The 160
ports were written by `tools/shader_port/port_all.py` and are maintained by
hand now ("Changing and checking the ports"). The renderer uses them with
`--native_shaders` (on by default; `--native_shaders=false` translates the
microcode instead).

The ports are the reference. The shaders the renderer ships are all
hand-written GLSL that says what the shader does instead of what the
microcode does (see "Hand-written shaders"): the 121 pixel shaders (the 28
car part pixel shaders `ps_00`-`ps_27`, the course's 35 in `BUILD_CRS_OUT`
1248-1330, the 16 of the course's models with fog in its model `.dat`
files, the 27 post-effect pixel shaders and six lit ones in
`BUILD_OUT` 00000004-00000070 and 22801-22811's odd entries, the 9 the game
compiles at boot) and the 39 vertex shaders.

## What's ported

- The archive's shaders: `BUILD_OUT` 3-70 and 22800-22811.
- The course's: `BUILD_CRS_OUT` 1247-1358.
- Shaders inside `.dat` files (`port_all.py` scans them as it scans part
  files): the course's model files in `BUILD_CRS_OUT` (6-8, 26-30, 92-93,
  106-108, 165-169, 374, 1127-1129 and others: 25 shaders, unlit and lit
  materials with fog, `fogParamVS` / `fogColor`), and the interior
  accessories 23006-23008 (the car parts' shaders).
- The shaders the game compiles at boot (`src/graphics/compiled_shaders.h`).
- The part files' shaders: all 39 of the mod tool's (`vs_00`-`vs_10`,
  `ps_00`-`ps_27`; `port_all.py` reads `.part` files itself).

The ports are written from the game's microcode, not copies of it: the
repository has the GLSL and its SPIR-V, no Xbox 360 shader files. The
materials are simple (a few lighting models, one to three textures), so the
ports are also the place to change how something looks.

## How a port reads

A port is the shader's instructions in order, one statement each (or a
short block in braces when an instruction does two things at once).

- `r0`, `r1`, ... are the shader's registers; `p` is the predicate, `ps` the
  previous scalar result, `a0` the address register.
- Constants have their names from the shader's constant table
  (`matWVPVS_0`, `DLightDir_1`; an array's registers are `Name_0`,
  `Name_1`), defined as the packed constant buffer's element. Literal
  constants are written in place (`lit255`). A constant read relative to
  the loop index is `xe_fc[loop_aL.x + n]`.
- Bool constants are tested with `xe_bool(n)`, named in a comment (a pixel
  shader's bools are 128 on: `UseProjTex`, its b0, is 128).
- Vertex shaders write `xe_position` and `xe_interpolators[n]`, pixel
  shaders `xe_color0`.
- Shaders with loops or jumps run as a `switch` on the control flow index
  `pc` in a loop, as the microcode's control flow does; the others run
  straight through.
- The instructions without an operator are functions in
  `xe_interface.glsl`: `xe_mul` (a multiply where 0 times anything is 0),
  `xe_dp3`, `xe_max`, `xe_cube`, the fetches.

**Literal constants** (confirmed). A shader file can carry float constants
the compiler made from numbers in the HLSL. The block is at the offset in
the header's +0x0C: 24 bytes of header, then groups of a u16 place, a u16
count of floats, and the floats. The register is 208 + (place & 0xFFF) / 16,
so the literals fill the registers up to c255. The game uploads them with
the shader; the ports write them in place.

**Vertex fetches** (confirmed). In the files every vertex fetch reads fetch
constant 95 with format, stride and offset 0. The game fills them in for
the vertex declaration in use (the vertex shader patcher, `sub_822AB028`;
`PatchVertexShader` in `device_draws.cpp`), so one shader file runs with
several layouts and its hash at run time isn't the file's. The patcher
does more than fill in the fields: it sets where each component comes from
(the swizzle), sorts the fetches, and sets the mini-fetch and prefetch
bits. A port takes each fetch's fields (`XE_VF<n>_CONSTANT`, `_OFFSET`,
`_STRIDE`, `_FORMAT`, `_FLAGS`, `_EXP_ADJUST`, `_SWIZZLE`) as
specialization constants, which the renderer reads from the patched
instruction that does that fetch. The "layout-free hash" is the file's
microcode hash with the patched fields zeroed (each vertex fetch's bits
20-26 of word 0, bits 12-29 of word 1, and word 2); the table keeps each
fetch's first two words from the file (`vertex_fetch_words`) so the
renderer can match a patched shader to it (see "In the renderer").

## Same as the translation

A port computes what the SDK's SPIR-V translator does, step for step, and
takes its place without other changes: the same descriptor sets (0 guest
memory; 1 the constants: 0 system, 1 and 2 float, 3 bool and loop, 4 fetch;
2 and 3 the vertex and pixel textures, images then samplers), the same
texture and sampler order, the same float constant packing, the same
interpolator locations. In detail, as `xe_interface.glsl` does it:

- Arithmetic: every result is `precise` (the translator's NoContraction),
  multiplies use the 0 rule, `max`/`min` pick by `>=`/`<`, comparisons are
  ordered except "not equal", saturation is a clamp to 0-1.
- Texture fetches: the rounding offset (1.5/1024 of a texel, divided by the
  size from the fetch constant), the LOD bias (the fetch constant's word 4
  bits 12-21, plus the instruction's) applied by scaling the coarse
  derivatives, both the unsigned and the signed view sampled and picked per
  component by the system constants' signs (signed, biased `x * 2 - 1`, or
  gamma to linear), then the exponent bias.
- Vertex fetches: every format the translator reads, the endian swap from
  the fetch constant, the normalization constants as the translator's
  (exact float values), the "no zero" signed mode, the exponent.
- Vertex shaders: the vertex index (line loop closing index, endian, base,
  24-bit mask, clamp), the position to Vulkan's clip space (W reciprocal,
  XY and Z divided by W, NDC scale and offset), and rectangle lists: each
  invocation runs the shader for the rectangle's three vertices (indexed
  from guest memory when the draw has an index buffer) and makes the fourth
  corner, as the translator's `kRectangleListAsTriangleStrip`.
- Pixel shaders: the interpolators the vertex shader writes (others read as
  0), the generated parameter (pixel position, facing, line flag) in the
  register the renderer asks for, the alpha test, the render target's
  exponent bias and gamma conversion.

One thing kept as the translator has it though the hardware differs: the
texture result's exponent bias is read from the fetch constant's word 4
bits 13-18, which overlap the LOD bias (bits 12-21); the hardware's
exponent is word 3 bits 13-18. A texture with a LOD bias gets a wrong
exponent in both. Fixing it is one line in `xe_texture_result`, once the
translation is no longer the reference.

The ports don't do what no game shader uses; `ucode_to_glsl.py` refuses it
(`Unsupported`), and the renderer keeps translating such a shader: 3D or
stacked textures, unnormalized coordinates, register LOD or gradients,
texture fetch opcodes other than `tfetch`, mini vertex fetches, predicated
vertex fetches, subroutine calls, registers relative to the loop index,
memory export, depth export, the point size and vertex kill export. Point
sprites' generated coordinates (`param_gen_point`) aren't made either.

## In the renderer

`src/renderer/shader_ports.cpp` finds a shader's port and fits it to the draw;
`ShaderCache::Get` (`shaders.cpp`) uses it in place of a translation with
`--native_shaders`:

- A pixel shader's port is found by its microcode hash (the table,
  `game_shader_ports.h`, is written by `port_all.py`). A vertex shader's is
  found by `MatchVertexFetches`: for each of the port's fetches it finds the
  patched instruction that does it (same register, source and written
  components, in any order), puts the file's fetch words back and compares
  the layout-free hash.
- The port's SPIR-V is copied and fitted (`port_spirv.cpp`): the
  specialization constants' values (the interpolator mask and the
  generated parameter's register; rectangle lists and each vertex fetch's
  fields and swizzle, read from the matched instruction) and the
  interpolators' locations (an interpolator in the mask goes at its index
  among the mask's, the translator's locations; one that isn't goes at 16 + n, where
  nothing reads it). So the pipeline needs no VkSpecializationInfo.
- The constants and vertex buffers a shader reads still come from the
  microcode's analysis; the texture and sampler lists from the table.
- Ported vertex shaders read guest memory as one buffer, as the translator
  does when the device allows a 512 MB storage buffer; on a device that
  doesn't, vertex shaders are translated.
- `--native_shaders_off=<hash>,<hash>` keeps the listed shaders translated (until the cut, which drops the translator: a shader with no port then logs once and its draws are skipped)
  (the hash at run time or the port's), to find which port a difference
  comes from. Ports aren't written to the disk cache.
- `SystemConstants`' offsets the ports read are `static_assert`ed in
  `shaders.cpp`.

## Hand-written shaders

The ports compute what the microcode computes, register by register, which
makes them exact but hard to change. The hand-written shaders in
`src/renderer/shaders/materials/` are the same shaders written as ordinary GLSL:
named inputs, a lighting loop, a texture blend. They're what the renderer
ships; the ports stay in `src/renderer/shaders/game/` as the reference
they're checked against.

- The hand-written shaders are in four folders: `materials/` (lit and
  unlit models), `post/` (post effects and screen passes), `boot/` (the
  2D shaders the game compiles at boot) and `vertex/` (every vertex
  shader). Each folder's `variants.txt` lists
  its shaders: the name in `game/` (the port's, `ps_<hash>` or `vs_<hash>`), the file it's
  made from, and the defines that pick its features. A shader that isn't
  listed ships as its port. The files are compiled side by side, so a file
  name is used once across the folders.
- `compile_game.py` puts a header in front of each listed shader, made from
  `game/shaders.json`: `xe_interface.glsl`, the constants by their D3D names
  (`EyePos`, `DLightDir(i)` for an array, as the translator packs them),
  the textures by their sampler names (`tx0`, `cubetx0`) at the
  translator's bindings, and the defines; a constant's size as
  `<name>_COUNT`; for a vertex shader, each vertex fetch's fields as
  specialization constants (100 + 10 per fetch, as the ports have them).
  The result replaces the port
  under the same `k_game_` name in `generated_game_shaders.h`, so the table
  and the renderer don't change. `--emit <folder>` writes every shader's
  full source instead, for the check.
- `common.glsl` has what the material shaders share: the texture fetches
  (with the console's rounding offset), cube map coordinates, the light
  loops' ranges (loop constants 30 and 31), the highlight, and multiplies
  where 0 times anything is 0 (`times`, `scale_color`).
- A sampler name that shares a fetch constant with another (the course's
  four `plmask` names, all fetch constant 11) is defined as the first one.
  A constant array the shader uses only part of (`DLightColor[2]` alone)
  gets a table of where its elements are. A shader can test for a constant
  with `#ifdef` (`lit.frag` uses `ModTexAlpha` only where it exists).

### The lit material

`lit.frag` is 25 of the 28 car part shaders; the
others are `unlit.frag`. Ambient (`AmbientColor` plus
`MatAmbientDiffuse.rgb`), diffuse and specular light from up to 3
directional lights and 8 point lights, each point light with a falloff
`1 / (a*d^2 + b*d + c)` (`PntLightAtten`) and a spot cone (`SpotLightCone`:
full inside the cosine x, `(cosine - y) * z` outside). The defines:

| Define | What |
|---|---|
| `POSITION_REG`, `NORMAL_REG`, `COLOR_REG`, `UV0_REG`-`UV2_REG`, `TANGENT_REG` | The interpolator each input is in. |
| `NORMALIZE_NORMAL` | Normalize the interpolated normal (some shaders use it as is). |
| `TX0_UV`-`TX2_UV` | Color textures and their coordinates; with tx0 and tx1, tx1 is blended over tx0 by its alpha. |
| `TX1_OVER` | With tx0 and tx1, tx1 laid over tx0 as layers (22805): tx0's alpha is at least the vertex alpha, the alpha is a + b - ab, and the color (tx1 times its alpha plus tx0 times what shows through) is divided by it, 0 where the alpha is under 0.001. The vertex alpha isn't multiplied in again. |
| `BASE_COLOR` | tx0 over the `BaseColor` constant, by tx0's alpha. |
| `BTX0_UV` | A normal map (needs `TANGENT_REG`). |
| `SPECULAR`, `SPTX0_UV` | Highlights; a specular map multiplying `MatSpecularColor`. |
| `SPECULAR_FLOOR` | The smallest cosine the highlight uses (1e-5 unless set; ps_11 and ps_12 use 0). |
| `ENV_CUBE`, `ENV_SPHERE` | A reflection from `cubetx0` or `spheretx0`, by `MatParam.y`. |
| `PROJTEX_CLAMP` | No negative colors when `UseProjTex` is set. |
| `ALPHA_SATURATE` | Clamp the alpha to 0-1. |
| `FIXED_LIGHTS` | Always 3 directional and 4 point lights (00000016); otherwise loop constants 31 and 30 say how many. |
| `SHADOW_REG` | A shadow map for directional light 0 (`dlshd00`, the 16 taps in `common.glsl`) when `UseProjTex` is set. |
| `BACKLIT_HIGHLIGHT` | Each highlight times 1 - min(N.L, 0) (22801-22809). |
| `TWO_SIDED` | Lit from both sides (22805): the diffuse light by abs(N.L), the highlight by abs(R.L) (with `SPECULAR_FLOOR=0.0`). |
| `DIRECTIONAL_COUNT`, `POINT_COUNT` | With `FIXED_LIGHTS`, how many (3 and 4 unless set). A shader without one kind's constants has none of it. |
| `REFLECTION_MASK=<uv>` | `refmasktx0`'s alpha moves the specular color toward 0.1 and the reflection toward 0.7 (22801). |
| `SPECULAR_ALPHA` | tx0's alpha scales the specular color and the reflection (22803, 22807). |
| `FRESNEL` | The highlights and the reflection times 0.2 + 0.8 * (1 - N.V)^5. |
| `BASE_ALPHA`, `BASE_COLOR_OVER` | The alpha is `BaseColor`'s; the base color over tx0 instead of under it. |
| `SPHERE_NORMALIZE` | The sphere map's view direction is normalized. |
| `POINT_LIGHT_LOOP` | The loop constant counting the point lights (30u unless set; the course's models use 31u). |
| `DETAIL_ADD`, `DETAIL_BLEND` | With tx0 and tx1, the course's models' surface (`course_surface.glsl` with `MODTEX_ALPHA`, `VERTEX_ALPHA`): the light times the vertex color is the shade (`SHADE_BASE`, `SHADE_RESULT`), the highlights added over it; the alpha is the textures'. |
| `FOG_REG`, `FOG_COMPONENT` | The fog factor's interpolator and component (x, or w when it's the normal's): the color fades toward `fogColor` (`apply_fog`, `common.glsl`). |
| `COURSE_MODEL` | The renderer's course family (3), not the models' lit (1) or glass (4). |

### The course materials

`course_surface.glsl` is their textures: tx0,
and tx1 over it, each scaled by its `ModTexAlpha` component; tx1 is added
(`DETAIL_ADD`) or blended (`DETAIL_BLEND`) by its alpha, times the vertex
alpha with `VERTEX_ALPHA`; the alpha is tx0's plus tx1's (tx0's times the
vertex alpha with tx0 alone). The shade (the vertex color, plus the light
where there are lights) multiplies tx0 (`SHADE_BASE`), tx1
(`SHADE_DETAIL`), the result (`SHADE_RESULT`), or nothing.

With `MODTEX_ALPHA` (the course's models) `ModTexAlpha` scales the
textures' alphas instead of their colors: tx1 covers by its alpha times
`ModTexAlpha.y` (and the vertex alpha), and the alpha is
`tx0.a * ModTexAlpha.x + tx1.a * ModTexAlpha.y`.
`course_lights.glsl` is the course's point lights: four, each on when its
color's w is over 0.5, with the falloff and spot cone above.

- `course.frag` (21 shaders): unlit; with a reflection (`ENV_CUBE`: the
  cube map by `MatParam.y`, times 1 minus tx1's alpha); or with the point
  lights' diffuse light added to the vertex color (`POINT_LIGHTS`).
- `course_projected.frag` (14 shaders): the point lights with diffuse light
  and a highlight (exponent 30), and with `UseProjTex` the light-space
  textures. Light 0 has a shadow map (`plshd00`, 16 taps at fixed offsets
  over `shadowMapSize.x`): the share of taps whose stored depth is less
  than the point's, 1 outside the map's frustum. With `--shadow_quality`
  above 1x (`SHADOW_FILTER`, specialization constant 13, in `lit.frag` too)
  each tap is compared at the 4 texels of the larger map around it and
  blended bilinearly (`shadow_taps` in `common.glsl`). Each light has a mask
  (`plmask00`), 0 outside its frustum. A frustum is x and y within -1 to 1
  and the depth within 0 to 1, after dividing by w; its texture's y is
  down. Two projectors: `prjtx0` subtracts the sum of its channels,
  `prjtx1` adds its color times 3, each times how much the surface faces it
  (the interpolated normal with `ProjectionPos.xyz`) and a fade over 3
  units from its height (`ProjectionPos.w`); then no negative colors.
  `COLOR_REG` is left out of the four shaders without a vertex color: they
  add only the highlight. `BTX0_UV`: a normal map, whose alpha scales the
  normal (so it dims the diffuse light and the highlight).
- The interpolators are in the same order in all 14: position, normal,
  tangent (with a normal map), the texture coordinates, light 0's shadow
  map coordinates (`SHADOW_REG`), the two projectors', the four lights'
  masks', the vertex color.

### The course's models with fog

25 shaders in the model `.dat` files of
`BUILD_CRS_OUT`: 6-8, 26-30, 92-93, 106-108, 165-169, 374, 1127-1129.
Linear fog: the vertex shader's factor `fogParamVS.z * (fogParamVS.y - w)`
(`model.vert`, `FOG_REG`), which the pixel shader keeps within
`fogColor.w` and 1 and fades the color toward `fogColor` by. `unlit.frag`
(8): the vertex color times tx0, or `course_surface.glsl`'s two textures
(`TX1_UV`), with an optional reflection (`ENV_CUBE`: the cube map by
`MatParam.y`, not scaled by tx1). `lit.frag` (8): the point lights only
(loop constant 31, `POINT_LIGHT_LOOP=31u`) with highlights, one texture or
`course_surface.glsl`'s two (`DETAIL_ADD`, `DETAIL_BLEND`), and an optional
normal map. All are the course's family (`COURSE_MODEL`); those with a
normal write it to the normals target.

### Post effects

In `post/`, by `BUILD_OUT` entry: the velocity buffer
(`screen_motion`, 10/14/68) and motion blur (8, 70); the glow: bright
passes (24-32: a 3x3 or 4x4 block reduced by average, maximum, exp or log
luminance, scaled by how far it's over a threshold), separable Gaussian
blurs of 5, 9 and 13 taps (48-62), an 8-tap blur with given offsets and
weights (38), the four levels combined (40, 42) and added to the scene
(46); the eye's adapted luminance (34) and tone mapping (36, 44); depth of
field (64); the final color adjustments from the display settings (66:
HSV, brightness, gamma, contrast, saturation); and textured or constant
colors (4, 6, 12, 18-22). Three take more samples than the game's when set
(F4, Graphics > Enhancements > Post-Process; with `--native_shaders`, a
renderer reload):
`--motion_blur_quality` (1-8) splits each of the motion blur's three taps
into that many along its third of the path, sharing its weight;
`--bloom_quality` (1-8) gives the glow's Gaussian blurs that many taps per
texel over the same width, weighted along the kernel between its taps and
scaled back to its total; `--dof_quality` (1-8) gathers the depth of
field's blurred scene (tx1) over a disc of rings (6 taps a ring, quality
minus 1 rings, as wide as the blur up to 1.5 of tx1's texels) and averages
the blur amount over the depth's four neighbors (half its weight), so the
low-resolution blur and the depth's stair steps don't show. They are
specialization constants (10, 11 and 12, set in `shader_ports.cpp`), so
at 1 the shaders are the game's.

### Boot

In `boot/`: sprites, the font (one
texture channel as alpha), a depth view and a hue gradient.

### Menu texture filtering

In `boot/menu_filter.glsl`. On whenever the
frame isn't the game's own 1280x720, any lower or higher resolution, with
no setting (the old `--menu_texture_filtering` is gone). The game draws
the UI movies' pictures (the XMD screens, the HUD)
point-sampled: the UI movie drawer (`sub_825831C8`, `sub_82583790`) sets
sampler 0's mag and min filters to linear only when its movie's context
flag (movie+172, context +108, copied down the scene by `sub_825830F0`) is
set, and the game never sets it. That is 1:1 at 720p and blocky above it.
The two textured sprite variants sample through `sample_menu`: when the
frame isn't 1280x720, where the fetch constant asks for point on mag and min, it
reads the 4 nearest texels through the game's own sampler (so its clamp or
wrap still applies) and blends them bilinearly, colors weighted by alpha so
transparent texels don't darken cut-out edges. The renderer sets the
system constants' `point_vertex_diameter_min` (`sbx_sprite_mode`, which no
port reads) to 1 for those two shaders' draws only; samplers and the
game's state are left as they are. The fonts already draw linear and
aren't changed.

### Distance-field font

In `boot/font_sdf.glsl`. A font file sbxr_tools'
`font_upscale` packs has a third container file, its SBXF
(`docs/game_data.md`, "SDF fonts"), saying its sheet holds signed distance
fields. `src/hooks/font.cpp` reads it at `Font::LoadSheet` and gives the
renderer the sheet's address, spread and glow
(`Renderer_SetDistanceFieldFont`; up to four sheets, by address). For the
four font shaders' draws of those sheets the renderer sets
`sbx_sprite_mode` to 2, the spread in 1/256 sheet pixels from bit 8, and
`point_vertex_diameter_max` (`sbx_sprite_glow`, also unread by the ports)
to the glow: strength in 1/255 in the low byte, radius in 1/256 sheet
pixels from bit 8, 0 for none. `sprite.frag`'s font variants turn the
sampled distance into coverage over one screen pixel (`fwidth` of the
sheet's texels), so text is sharp at any resolution, then add the glow
outside the edge, before the game's color multiply: coverage + (1 -
coverage) * strength * exp(-distance / radius). 22655 is drawn this way
from 22654's glyphs. Other fonts and sheets draw as before.

### UI library distance fields

In `boot/ui_sdf.glsl`. A texture library
redraw that is a distance field (`docs/game_data.md`, "Texture library":
alpha the distance, RGB the color) is drawn by the two textured sprite shaders with
`sbx_sprite_mode` 3, the spread in 1/256 DDS pixels from bit 8, and its
glow in `sbx_sprite_glow` as the font's. The texture cache says which
draws those are (`TextureCache::DistanceField`, asked before the draw's
views are made, so a texture not made yet answers by what it will be made
from); mode 3 comes before menu texture filtering's 1. The shader samples
bilinearly whatever the game's sampler asks (its four nearest texels, as
`menu_filter.glsl`), turns the distance into coverage over one screen
pixel, adds the glow outside the edge in the color there, then the game's
vertex color multiplies.

### Vertex shaders

In `vertex/`, all 39. The game patches each vertex fetch
for the vertex layout in use (stride, offsets, formats), and the renderer
reads the fields back into specialization constants (`shader_ports.cpp`);
the hand-written shaders read each attribute through the same
`xe_vfetch` by its fetch's index, so the renderer's table and fitting are
the ports'. `vertex.glsl` has what they share: `fetch_attribute(n, used)`,
`MATRIX(name)` (a D3D matrix constant, four float4 rows for row vectors,
as a GLSL `mat4`, so `MATRIX(m) * v` is the same transform; `MATRIX_AT`
for a constant that holds several), the interpolators by register, and
`main()` with the rectangle-list expansion (each invocation runs the shader
for the rectangle's three vertices and makes the fourth). The defines name
which fetch each attribute is (`POSITION`, `NORMAL`, `TANGENT`, `COLOR`,
`UV0`-`UV2`, in the shader's order) and which interpolator each output goes
to (the `*_REG` defines, as the pixel shaders read them).

- `screen.vert` (8): the post effects', sprites' and boot screens' quads:
  the position as given (`POSITION_2D`: x and y only, z 0 and w 1;
  `POSITION_3D`: w 1), moved by half a pixel (`PIXEL_CENTER`), offset by
  `VS_CONSTANT_PARAM_POS_OFFSET` (`POSITION_OFFSET`) or through a matrix
  (`TRANSFORM=<constant>`), and the color and up to three sets of
  coordinates passed on.
- `model.vert` (31): the position through `matWVPVS`; the world position
  (`matWorldVS`) and normal (its 3x3; `NORMALIZE_NORMAL`), the tangent
  (normalized, with the bitangent's sign in w), the coordinates plus
  `TexOffsetVS` (one per set when it has several), the vertex color times
  `MatColorVS`; the position again (`CLIP_POSITION_REG`) and last frame's
  (`OLD_CLIP_POSITION_REG`, `matOldWVPVS`, for the velocity pass); the
  world position in a light's space: the directional light's shadow map
  (`SHADOW_REG`, `matDLVPVS`), or the course's seven (`COURSE_LIGHTS_REG`:
  light 0's shadow map `matPLVPVS`, the two projectors `matTXVPVS`, the
  four masks `matPLMVPVS`, in the order `course_projected.frag` reads them).
  The course's models also write the fog factor, `fogParamVS.z *
  (fogParamVS.y - w)` (`FOG_REG`, in .x of its own interpolator or .w of the
  normal's, `FOG_COMPONENT=w`).

### Where they differ from the ports

They use GLSL's arithmetic, not the
console's: no `precise`, ordinary `max` and `dot`, and a multiply where
infinity times 0 is NaN, not 0. Where an infinity comes up from ordinary inputs
they keep the console's result with `times` and `scale_color`: the
highlight (`pow(0, shininess)` with a floor of 0 and a negative
shininess, or a cosine over 1 with a scaled normal) and the course lights'
strength (a falloff of 1 / 0) are multiplied into their colors that way,
and so is `lit.frag`'s surface color into the light (a surface color of 0
under an infinite light is 0).
The course's projected shaders sample the light-space textures at every
pixel and use them where they apply; the ports sample inside branches,
where the texture level (picked from neighboring pixels' coordinates) is
undefined. They also read every interpolator they declare, without the
port's interpolator mask: an interpolator the vertex shader doesn't write
reads 0 on the console and in a port, but is undefined here.

### Checking them

`check_ports.py --tolerance <relative>` compares the
shipped shaders (`--emit`'s sources, or with `--hookup` the renderer's own
lookup) against the translation. The inputs then have no infinities and
every interpolator written; a value counts as the same when it's within
the tolerance of the other (relative to the largest value in its pixel, and
at least 1), or when either is infinite or NaN. `--outliers` (default
0.2%) is the share of values that may be further off, for random inputs
that make a result ill-conditioned (a falloff near a pole, a highlight's
exponent on a cosine near 0). `--levels 1` makes the random textures one
level, so the level picked doesn't matter: the course's projected shaders
are checked that way. All 104 earlier hand-written shaders pass at 1e-4 (seed 1)
and 1e-3 (seeds 2 and 3), 6 cases each, also through the renderer's lookup
(`--hookup`); the earlier ones also on seeds 4-7. 22803 has 10 values past
1e-4 on seed 1 (8 allowed): a point light's falloff near a pole, in the
thousands; it passes at 1e-3 on every seed. 22805 passes at 1e-4 (seed 1,
4 values past it) and 1e-3 (seeds 2-5). The 30 earlier vertex shaders pass at 1e-4
(seed 1) and 1e-3 (seeds 2 and 3), 6 cases each with random vertex
layouts (every other case a rectangle list), checked against their ports
(which match the translation bit for bit). Until 2026-12-16 those layouts
had no swizzles or sorting, which is how the old lookup missed nearly every
patched vertex shader; with the patcher's swizzles, sorting and
mini-fetches all 39 vertex shaders pass (the ports bit for bit, the shipped
ones within 1e-4, 6 cases each). The 25 course model shaders with
fog pass at 1e-4 (seeds 1-3, 6 cases; seed 1 also 16 cases)
and 1e-3 (seeds 2-7), also through `--hookup` (seeds 1-3);
2C24438EE5261A70, 78E50AFCBDBBEFE3 and 2A3C54DD81674719 have 1-3 values
past 1e-4 on seeds 2 or 3 (a falloff or a highlight's exponent; within the
0.2% allowed).

## The disc's loose shaders

`assets/DATA/SHADERS/` (118 files, named: `SYSTEM_SHADER_DOF.xpu`,
`XBM_SH_T1.xvu`, `GlareStarPS.xpu`...) is never loaded: the xex names none
of them (only `BUILD.DAT`, `BUILD_CRS.DAT` and the audio, movie and debug
font files under `DATA`). The game's shaders are `BUILD.DAT`'s entries 3-69
and those embedded in the part files, which carry no names; the ports are
named by their microcode hash, with the file they were first found in. The
loose ones look like an earlier build of the same library (no file matches
byte for byte; the closest share about three quarters of their bytes). By
their constant names some match game shaders, which gives those their
library names:

| Loose file | Game shaders (`BUILD_OUT`) |
|---|---|
| `SYSTEM_SHADER_DOF.xpu` | 64 (depth of field, `ps_D8928E2407A68256`) |
| `SYSTEM_SHADER_GAUSS_V/H_3_3`, `_5_5`, `_7_7.xpu` | 48/50 and 60/62, 52/54, 56/58 (the Gaussian blurs, 5, 9 and 13 taps; sizes by the closest bytes) |
| `SYSTEM_SHADER_SCREEN_DOWN_4X4.xpu` | 24-32 (the downsamples, the bright pass) |
| `SYSTEM_SHADER_SCREEN_MERGE_S_B.xpu` | 36, 44, 46 (merges: tone map, glow add) |
| `SYSTEM_SHADER_SCREEN_STAR.xpu` | 38 (the weighted blur, `g_avSampleOffsets`) |
| `SYSTEM_SHADER_001.xvu` | 9, 67 (the motion blur's vertex shader, `matOldWVPVS`) |
| `SYSTEM_SHADER_004.xvu`, `SYSTEM_SHADER_POSITION.xvu` | 3, 5, 13 (`matWVPVS` only) |
| `SYSTEM_SHADER_005.xvu` | 15, 22800, 22802, 22806 |

The rest (the `XBM_SH_*` materials, `HDR_Screen*`, `DofLv*`, `GlareStar*`,
`OutDoorLight*`) match nothing the game loads.

The ports of these carry the name in their header (`// Library name:
SYSTEM_SHADER_DOF ...`), and `post/variants.txt` after the ids.

## Changing and checking the ports

The ports in `src/renderer/shaders/game/` and the hand-written shaders are
edited by hand. `compile_game.py` compiles them into
`generated_game_shaders.h` (it needs glslangValidator and spirv-opt):

```
cd sbx_pc/src/renderer/shaders
py compile_game.py
```

`tools/shader_port/port_all.py` wrote the ports, `shaders.json` and the
renderer's table (`game_shader_ports.h`) from the game's shader files.
Running it again writes over the ports in `game/`. Its command line, and
`write_doc.py` for the two generated tables, are in
`tools/shader_port/README.md`.

`tools/shader_port/check` runs ports against translations (on any Vulkan
device; lavapipe is enough) and is how a change to a port or to the
interface is checked. With `--tolerance` it checks the hand-written
shaders instead ("Checking them" above).

## Catalog

<!-- Generated by tools/shader_port/write_doc.py catalog; don't edit by hand. -->
| Shader | Found in | Constants | Textures | Notes |
|---|---|---|---|---|
| `ps_4B65AAC8168F306F` | 00000004 | `DLightColor` |  |  |
| `ps_29209E4634AA3A87` | 00000006.dat at 0x66500, 00000006.dat at 0x67440, 00000007.dat at 0x513C0, 00000008.dat at 0x2BDE0, 00000009.dat at 0x4AFC0, 00000009.dat at 0x4BF00, 00000010.dat at 0x82CE0, 00000010.dat at 0x83C20 and 1727 more | `ModTexAlpha`, `fogColor` | 0 `tx0` | 1 literal constants |
| `ps_8980560975420BA8` | 00000006.dat at 0x66960, 00000007.dat at 0x51820, 00000008.dat at 0x2C240, 00000009.dat at 0x4BA80, 00000010.dat at 0x837A0, 00000011.dat at 0x8BA80, 00000012.dat at 0x478C0, 00000013.dat at 0x47B80 and 474 more | `ModTexAlpha`, `fogColor` | 1 `tx1`, 0 `tx0` | 1 literal constants |
| `ps_850C020132B1643F` | 00000006.dat at 0x66EA0, 00000007.dat at 0x51D60, 00000008.dat at 0x2C780, 00000009.dat at 0x4B4C0, 00000010.dat at 0x831E0, 00000011.dat at 0x8BFC0, 00000012.dat at 0x47E00, 00000013.dat at 0x480C0 and 319 more | `EyePos`, `MatParam`, `ModTexAlpha`, `fogColor` | 6 `cubetx0` (cube), 1 `tx1`, 0 `tx0` | 1 literal constants |
| `ps_7C91ACFDA08200EB` | 00000006 | `DLightColor` | 0 `tx0` |  |
| `ps_7EB16456AAD56CBA` | 00000008, 00000070 | `PS_CONSTANT_PARAM_POSTBLUR`, `PS_CONSTANT_PARAM_POSTBLUR2` | 1 `tx1`, 0 `tx0` | Motion blur; 2 literal constants |
| `ps_ECCA4F5E7E71FB5F` | 00000010, 00000014, 00000068 |  |  | 1 literal constants |
| `ps_E0D070FB58A4EA03` | 00000012, 00000018, 00000020 |  | 0 `tx0` | Glow history cross-fade |
| `ps_6E9AB15C8DAAAB83` | 00000016 | `AmbientColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `shadowMapSize` | 10 `dlshd00`, 0 `tx0` | Lighting; 10 literal constants |
| `ps_BDFAB64758384F20` | 00000022 |  | 0 `tx0` | 1 literal constants |
| `ps_0E2F6DFFB4C83835` | 00000024 | `PS_CONSTANT_PARAM_0`, `PS_CONSTANT_TEX_SIZE` | 0 `tx0` | 1 literal constants |
| `ps_78E50AFCBDBBEFE3` | 00000026.dat at 0x4AB20, 00000027.dat at 0xAFA60, 00000028.dat at 0xB8500, 00000029.dat at 0x121D40, 00000030.dat at 0x1F5E20, 00000031.dat at 0x6BB40, 00000032.dat at 0xB9460, 00000033.dat at 0xD0740 and 745 more | `AmbientColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `fogColor` | 2 `btx0`, 1 `tx1`, 0 `tx0` | loops; 2 literal constants |
| `ps_334EC6D5C29CDC42` | 00000026.dat at 0x4B5E0, 00000027.dat at 0xB0520, 00000028.dat at 0xB8FC0, 00000029.dat at 0x122800, 00000030.dat at 0x1F5380, 00000031.dat at 0x6C600, 00000032.dat at 0xB9F20, 00000033.dat at 0xD1200 and 882 more | `AmbientColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `fogColor` | 1 `btx0`, 0 `tx0` | loops; 2 literal constants |
| `ps_A9D603AA2B0CB74E` | 00000026.dat at 0x4BFC0, 00000027.dat at 0xB0F00, 00000028.dat at 0xB99A0, 00000029.dat at 0x123F60, 00000030.dat at 0x1F75C0, 00000031.dat at 0x6CFE0, 00000032.dat at 0xBA900, 00000033.dat at 0xD1BE0 and 736 more | `AmbientColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `fogColor` | 0 `tx0` | loops; 1 literal constants |
| `ps_7AE2E252A0E6D6B2` | 00000026.dat at 0x4CCE0, 00000027.dat at 0xB1C20, 00000028.dat at 0xBA6C0, 00000029.dat at 0x123A60, 00000030.dat at 0x1F70C0, 00000031.dat at 0x6DD00, 00000034.dat at 0x136C40, 00000038.dat at 0x12ECC0 and 345 more | `ModTexAlpha`, `fogColor` | 1 `tx1`, 0 `tx0` | 1 literal constants |
| `ps_2B77D92EF843AECC` | 00000026 | `PS_CONSTANT_PARAM_0`, `PS_CONSTANT_TEX_SIZE` | 0 `tx0` | 1 literal constants |
| `ps_673F221F054ED0A8` | 00000028 | `PS_CONSTANT_PARAM_0`, `PS_CONSTANT_TEX_SIZE` | 0 `tx0` | 2 literal constants |
| `ps_A4B1AB95DB54F3A7` | 00000029.dat at 0x123180, 00000030.dat at 0x1F6C20, 00000107.dat at 0x80020, 00000108.dat at 0x68140, 00000115.dat at 0x2255A0, 00000116.dat at 0x28C5E0, 00000117.dat at 0x94A40, 00000118.dat at 0x6DDC0 and 28 more | `ModTexAlpha`, `fogColor` | 0 `tx0`, 1 `tx1` | 1 literal constants |
| `ps_E8E9B15BB250C9A2` | 00000030 | `PS_CONSTANT_PARAM_0`, `PS_CONSTANT_TEX_SIZE` | 0 `tx0` | 1 literal constants |
| `ps_F21079DB9D2217A1` | 00000032 | `PS_CONSTANT_PARAM_0`, `PS_CONSTANT_TEX_SIZE` | 0 `tx0` | 3 literal constants |
| `ps_89DB3429AA053B0E` | 00000034 |  | 0 `tx0`, 1 `tx1` | 1 literal constants |
| `ps_8D3C07B2BE57E921` | 00000036 | `PS_CONSTANT_PARAM_0` | 0 `tx0`, 1 `tx1` | 2 literal constants |
| `ps_61DB6B3F91E0ED87` | 00000038 | `g_avSampleOffsets`, `g_avSampleWeights` | 0 `tx0` | Blur (sample offsets and weights) |
| `ps_9750599DF5ED3B39` | 00000040 | `PS_CONSTANT_PARAM_0`, `PS_CONSTANT_PARAM_1` | 3 `tx3`, 2 `tx2`, 0 `tx0`, 1 `tx1` | Bloom combine |
| `ps_28D0B59C5CB55C37` | 00000042 | `PS_CONSTANT_PARAM_0`, `PS_CONSTANT_PARAM_1` | 3 `tx3`, 2 `tx2`, 0 `tx0`, 1 `tx1`, 4 `tx4` | 1 literal constants |
| `ps_39755C8589500F4C` | 00000044 | `PS_CONSTANT_PARAM_0` | 0 `tx0`, 1 `tx1` | 1 literal constants |
| `ps_CC253DC700BC8028` | 00000046 | `PS_CONSTANT_PARAM_0` | 0 `tx0`, 2 `tx2` | 1 literal constants |
| `ps_92A5199E7EA052BB` | 00000048, 00000060 | `PS_CONSTANT_TEX_SIZE` | 0 `tx0` | 1 literal constants |
| `ps_4592974A77C2F02C` | 00000050, 00000062 | `PS_CONSTANT_TEX_SIZE` | 0 `tx0` | 1 literal constants |
| `ps_CEA84F137BB1E483` | 00000052 | `PS_CONSTANT_TEX_SIZE` | 0 `tx0` | 2 literal constants |
| `ps_41798B3BB7FDDB71` | 00000054 | `PS_CONSTANT_TEX_SIZE` | 0 `tx0` | 2 literal constants |
| `ps_85D67A0216D12CB9` | 00000056 | `PS_CONSTANT_TEX_SIZE` | 0 `tx0` | 3 literal constants |
| `ps_3EF414175C8B86B3` | 00000058 | `PS_CONSTANT_TEX_SIZE` | 0 `tx0` | 3 literal constants |
| `ps_D8928E2407A68256` | 00000064 | `PS_CONSTANT_PARAM_CAMERA`, `PS_CONSTANT_PARAM_DOF` | 0 `tx0`, 1 `tx1` | Depth of field; 1 literal constants |
| `ps_C5EDA6DC536A2095` | 00000066 | `PS_CONSTANT_BOOL_USE_GAMMA`, `PS_CONSTANT_BOOL_USE_HSV_SCALE`, `PS_CONSTANT_PARAM_CARIBRATE`, `PS_CONSTANT_PARAM_GAMMA`, `PS_CONSTANT_PARAM_HSV_SCALE` | 0 `tx0` | Final color (gamma, HSV, calibration); loops; 4 literal constants |
| `ps_D3805F85C206E40A` | 00000092.dat at 0x994E0, 00000093.dat at 0x4ACC0, 00000465.dat at 0x994E0, 00000466.dat at 0x4ACC0, 00000838.dat at 0x994E0, 00000839.dat at 0x4A880 | `EyePos`, `MatParam`, `ModTexAlpha`, `fogColor` | 0 `tx0`, 6 `cubetx0` (cube) | 1 literal constants |
| `ps_2C24438EE5261A70` | 00000106.dat at 0xC3E80, 00000107.dat at 0x80540, 00000108.dat at 0x68FA0, 00000112.dat at 0xAA1A0, 00000113.dat at 0x19CAE0, 00000479.dat at 0xC3E80, 00000480.dat at 0x80540, 00000481.dat at 0x68FA0 and 7 more | `AmbientColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `fogColor` | 1 `tx1`, 0 `tx0` | loops; 1 literal constants |
| `ps_CA8B013CDC0F3880` | 00000107.dat at 0x80F80, 00000108.dat at 0x67340, 00000165.dat at 0xC73C0, 00000166.dat at 0xAE3C0, 00000176.dat at 0xB4F00, 00000177.dat at 0x67420, 00000178.dat at 0xF4F20, 00000179.dat at 0x97EE0 and 91 more | `AmbientColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `fogColor` | 2 `btx0`, 0 `tx0`, 1 `tx1` | loops; 2 literal constants |
| `ps_9C3EB0925F0E75E8` | 00000107.part at 0x1C60, 00000128.part at 0x6BA0, 00000129.part at 0x6100, 00000130.part at 0x6780, 00000131.part at 0x7380, 00000132.part at 0x4100, 00000133.part at 0x47A0, 00000134.part at 0x4960 and 5 more | `AmbientColor`, `DLightColor`, `DLightDir`, `MatAmbientDiffuse`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `SpotLightCone`, `SpotLightDir` | 0 `tx0` | part shader `ps_00`; loops; 1 literal constants |
| `ps_B0F0ACD4B7AFFEC8` | 00000141.part at 0x780, 00000886.part at 0x453E0 | `ModTexAlpha` | 0 `tx0` | part shader `ps_01` |
| `ps_4D8316206D386104` | 00000165.dat at 0xC7E00, 00000166.dat at 0xAEE00, 00000169.dat at 0x122D00, 00000170.dat at 0x72A00, 00000171.dat at 0x44B40, 00000172.dat at 0xEE420, 00000176.dat at 0xB5940, 00000177.dat at 0x67E60 and 97 more | `AmbientColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `fogColor` | 0 `tx0`, 1 `tx1` | loops; 1 literal constants |
| `ps_7436AD1E3A817843` | 00000374.dat at 0x6098E90, 00000374.dat at 0x609B1E0, 00000374.dat at 0x60A1310, 00000374.dat at 0x60A5720, 00000747.dat at 0x5DC0E90, 00000747.dat at 0x5DC31E0, 00000747.dat at 0x5DC9310, 00000747.dat at 0x5DCD720 and 5 more | `fogColor` |  | 1 literal constants |
| `ps_76DEE068496E05C1` | 00000581.part at 0xADEA0, 00000583.part at 0xB5E20, 00000588.part at 0xAE40, 00000591.part at 0xAE40, 00000594.part at 0xAE40, 00000597.part at 0xAE40, 00000600.part at 0xAE40, 00000609.part at 0x137E0 and 81 more | `AmbientColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `matView` | 6 `spheretx0`, 0 `tx0` | part shader `ps_02`; loops; 2 literal constants |
| `ps_BDEC67D7B4DF91A1` | 00000581.part at 0xAE9A0, 00000583.part at 0xB6920, 00000587.part at 0x45940, 00000590.part at 0x34400, 00000593.part at 0x3FB00, 00000596.part at 0x35D60, 00000602.part at 0x3CD60, 00000611.part at 0x55520 and 4378 more | `AmbientColor`, `DLightColor`, `DLightDir`, `MatAmbientDiffuse`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `SpotLightCone`, `SpotLightDir` | 0 `tx0` | part shader `ps_03`; loops; 1 literal constants |
| `ps_ADC9112A32A92816` | 00000587.part at 0x44800, 00000590.part at 0x33CE0, 00000593.part at 0x3E9C0, 00000596.part at 0x34C20, 00000599.part at 0x3D580, 00000602.part at 0x3BC20, 00000605.part at 0x42960, 00000608.part at 0x35CA0 and 931 more | `AmbientColor`, `DLightColor`, `DLightDir`, `MatAmbientDiffuse`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `SpotLightCone`, `SpotLightDir` |  | part shader `ps_04`; loops; 1 literal constants |
| `ps_B2B10AE1E0E9FE13` | 00000587.part at 0x44EC0, 00000590.part at 0x332C0, 00000593.part at 0x3F080, 00000596.part at 0x352E0, 00000599.part at 0x3CB60, 00000602.part at 0x3C2E0, 00000605.part at 0x41F40, 00000608.part at 0x35280 and 69 more | `AmbientColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `matView` | 6 `spheretx0` | part shader `ps_05`; loops; 2 literal constants |
| `ps_72DE42674BE25160` | 00000599.part at 0x3DCA0, 00000603.part at 0xAE40, 00000605.part at 0x43080, 00000606.part at 0xAE40, 00000608.part at 0x363C0, 00000621.part at 0xAE40, 00000624.part at 0xAE40, 00000648.part at 0xAE40 and 2358 more | `AmbientColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex` | 0 `tx0` | part shader `ps_06`; loops; 2 literal constants |
| `ps_503D67F05D6DAA03` | 00000644.part at 0x38E60, 00000659.part at 0x21FC0, 00000662.part at 0xF2A0, 00000665.part at 0x203C0, 00000668.part at 0x21FC0, 00000671.part at 0x534C0, 00000674.part at 0x2C300, 00000677.part at 0x24FC0 and 49 more | `AmbientColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex` |  | part shader `ps_07`; loops; 2 literal constants |
| `ps_919CB09ADFA6FA77` | 00000647.part at 0x21640, 00000650.part at 0x21640, 00000653.part at 0x21640, 00000656.part at 0x21640, 00000659.part at 0x21640, 00000668.part at 0x21640, 00000689.part at 0x21640, 00001345.part at 0x12400 and 993 more | `AmbientColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex` | 6 `cubetx0` (cube) | part shader `ps_08`; loops; 2 literal constants |
| `ps_7D284F3081040B09` | 00000886.part at 0x44A60 | `AmbientColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex` | 0 `tx0` | part shader `ps_09`; loops; 2 literal constants |
| `ps_4D4E75047AD3113C` | 00000888.part at 0x1A500 | `AmbientColor`, `DLightColor`, `DLightDir`, `MatAmbientDiffuse`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `SpotLightCone`, `SpotLightDir` |  | part shader `ps_10`; loops; 1 literal constants |
| `ps_D44A670FAC1645E2` | 00000888.part at 0x1ABE0 | `AmbientColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir` |  | part shader `ps_11`; loops; 1 literal constants |
| `ps_E879BF6541C75A18` | 00000888.part at 0x1B500 | `AmbientColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir` | 0 `tx0` | part shader `ps_12`; loops; 1 literal constants |
| `ps_081DC50B5AC61E86` | 00000888.part at 0x1BEA0 | `AmbientColor`, `DLightColor`, `DLightDir`, `MatAmbientDiffuse`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `SpotLightCone`, `SpotLightDir` | 0 `tx0` | part shader `ps_13`; loops; 1 literal constants |
| `ps_27A79CBF2701BC34` | 00000893.part at 0x10A20, 00000894.part at 0xFFC0, 00000895.part at 0xD580, 00000896.part at 0xF840, 00000897.part at 0x14EC0, 00001044.part at 0x12540, 00001047.part at 0x12240, 00001076.part at 0x91C0 and 269 more | `AmbientColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex` | 6 `cubetx0` (cube), 0 `tx0`, 1 `tx1` | part shader `ps_14`; loops; 2 literal constants |
| `ps_F3C0D4132DB33EFE` | 00000893.part at 0x123C0, 00000894.part at 0x111C0, 00000895.part at 0xE780, 00000896.part at 0x10A40, 00000897.part at 0x160C0, 00000904.part at 0xEBC0, 00000997.part at 0x79E0, 00000998.part at 0x9E00 and 1589 more | `ModTexAlpha`, `UseProjTex` | 0 `tx0` | part shader `ps_15`; 1 literal constants |
| `ps_7ECFFC514C780F01` | 00000893.part at 0x12840, 00000894.part at 0x11640, 00000895.part at 0xEC00, 00000896.part at 0x10EC0, 00000897.part at 0x16540, 00000904.part at 0xF040, 00000997.part at 0x8DA0, 00000998.part at 0xB1C0 and 2963 more | `AmbientColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex` | 6 `cubetx0` (cube), 0 `tx0` | part shader `ps_16`; loops; 2 literal constants |
| `ps_2A3C54DD81674719` | 00001127.dat at 0x705A0, 00001128.dat at 0x3F380, 00001129.dat at 0x414A0, 00001130.dat at 0x3A3C0, 00001131.dat at 0x3F700, 00001132.dat at 0x414A0, 00001133.dat at 0x478A0, 00001134.dat at 0x3DA80 and 20 more | `AmbientColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `fogColor` | 0 `tx0` | loops; 1 literal constants |
| `ps_A64847247373F057` | 00001127.dat at 0x70E80, 00001129.dat at 0x41D80 | `ModTexAlpha`, `fogColor` | 1 `tx1`, 0 `tx0` | 1 literal constants |
| `ps_66C8F66AB374DDAD` | 00001127.dat at 0x71CA0, 00001128.dat at 0x401A0, 00001129.dat at 0x42760, 00001130.dat at 0x3B1E0, 00001131.dat at 0x40520, 00001132.dat at 0x422C0, 00001133.dat at 0x48280, 00001134.dat at 0x3E8A0 and 20 more | `AmbientColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `fogColor` | 1 `btx0`, 0 `tx0` | loops; 2 literal constants |
| `ps_92355BEBF0E0C743` | 00001248, 00001304, 00001358 | `ModTexAlpha`, `UseProjTex` | 0 `tx0` | 1 literal constants |
| `ps_197CCCA2D2748351` | 00001250, 00001306, 00001346 | `ModTexAlpha`, `UseProjTex` | 1 `tx1`, 0 `tx0` | 1 literal constants |
| `ps_959EB72BB94E0226` | 00001252, 00001308, 00001348 | `ModTexAlpha`, `UseProjTex` | 1 `tx1`, 0 `tx0` | 1 literal constants |
| `ps_B9876682F784223B` | 00001254, 00001310, 00001350 | `ModTexAlpha`, `UseProjTex` | 1 `tx1`, 0 `tx0` | 1 literal constants |
| `ps_AF8C30E46F0F278A` | 00001256, 00001312, 00001352 | `ModTexAlpha`, `UseProjTex` | 1 `tx1`, 0 `tx0` | 1 literal constants |
| `ps_1D294C09E07EEED7` | 00001258, 00001314, 00001354 | `ModTexAlpha`, `UseProjTex` | 1 `tx1`, 0 `tx0` | 1 literal constants |
| `ps_53C20517319EB8FE` | 00001260, 00001316, 00001356 | `ModTexAlpha`, `UseProjTex` | 1 `tx1`, 0 `tx0` | 1 literal constants |
| `ps_BCE303B3AB695944` | 00001262 | `EyePos`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `ProjectionPos`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `shadowMapSize` | 8 `plshd00`, 11 `plmask30`, 0 `tx0`, 9 `prjtx0`, 10 `prjtx1` | loops; 10 literal constants |
| `ps_D81F95EF99CDCE7A` | 00001264 | `EyePos`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `ProjectionPos`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `shadowMapSize` | 8 `plshd00`, 11 `plmask30`, 1 `tx1`, 0 `tx0`, 9 `prjtx0`, 10 `prjtx1` | loops; 10 literal constants |
| `ps_FB2B0F39180042D3` | 00001266 | `EyePos`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `ProjectionPos`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `shadowMapSize` | 8 `plshd00`, 11 `plmask30`, 1 `tx1`, 0 `tx0`, 9 `prjtx0`, 10 `prjtx1` | loops; 10 literal constants |
| `ps_87D87FF305829A05` | 00001268 | `EyePos`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `ProjectionPos`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `shadowMapSize` | 8 `plshd00`, 11 `plmask30`, 1 `tx1`, 0 `tx0`, 9 `prjtx0`, 10 `prjtx1` | loops; 10 literal constants |
| `ps_7D9889AF739804C8` | 00001270 | `EyePos`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `ProjectionPos`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `shadowMapSize` | 8 `plshd00`, 11 `plmask30`, 1 `tx1`, 0 `tx0`, 9 `prjtx0`, 10 `prjtx1` | loops; 10 literal constants |
| `ps_A79C043EB585A204` | 00001272 | `EyePos`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `ProjectionPos`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `shadowMapSize` | 8 `plshd00`, 11 `plmask30`, 1 `tx1`, 0 `tx0`, 9 `prjtx0`, 10 `prjtx1` | loops; 10 literal constants |
| `ps_654A188A1FB15D27` | 00001274 | `EyePos`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `ProjectionPos`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `shadowMapSize` | 8 `plshd00`, 11 `plmask30`, 1 `tx1`, 0 `tx0`, 9 `prjtx0`, 10 `prjtx1` | loops; 10 literal constants |
| `ps_A38DF64E59CB943C` | 00001276 | `EyePos`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `ProjectionPos`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `shadowMapSize` | 1 `btx0`, 8 `plshd00`, 11 `plmask30`, 0 `tx0`, 9 `prjtx0`, 10 `prjtx1` | loops; 11 literal constants |
| `ps_4C302AE01D306FF7` | 00001278 | `EyePos`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `ProjectionPos`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `shadowMapSize` | 2 `btx0`, 8 `plshd00`, 11 `plmask30`, 1 `tx1`, 0 `tx0`, 9 `prjtx0`, 10 `prjtx1` | loops; 11 literal constants |
| `ps_F1E007F29B8A84AE` | 00001280 | `EyePos`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `ProjectionPos`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `shadowMapSize` | 2 `btx0`, 8 `plshd00`, 11 `plmask30`, 1 `tx1`, 0 `tx0`, 9 `prjtx0`, 10 `prjtx1` | loops; 11 literal constants |
| `ps_B6F76A9071E1A15B` | 00001282 | `EyePos`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `ProjectionPos`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `shadowMapSize` | 2 `btx0`, 8 `plshd00`, 11 `plmask30`, 1 `tx1`, 0 `tx0`, 9 `prjtx0`, 10 `prjtx1` | loops; 11 literal constants |
| `ps_B6BE65E9A178357D` | 00001284 | `EyePos`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `ProjectionPos`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `shadowMapSize` | 2 `btx0`, 8 `plshd00`, 11 `plmask30`, 1 `tx1`, 0 `tx0`, 9 `prjtx0`, 10 `prjtx1` | loops; 11 literal constants |
| `ps_794AB03BE0B770F4` | 00001286 | `EyePos`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `ProjectionPos`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `shadowMapSize` | 2 `btx0`, 8 `plshd00`, 11 `plmask30`, 1 `tx1`, 0 `tx0`, 9 `prjtx0`, 10 `prjtx1` | loops; 11 literal constants |
| `ps_33AE995D552BA7E8` | 00001288 | `EyePos`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `ProjectionPos`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `shadowMapSize` | 2 `btx0`, 8 `plshd00`, 11 `plmask30`, 1 `tx1`, 0 `tx0`, 9 `prjtx0`, 10 `prjtx1` | loops; 11 literal constants |
| `ps_3D74C039B92C9A15` | 00001290 | `EyePos`, `MatParam`, `ModTexAlpha`, `UseProjTex` | 6 `cubetx0` (cube), 1 `tx1`, 0 `tx0` | 1 literal constants |
| `ps_A479B633DDE45E6F` | 00001292 | `EyePos`, `MatParam`, `ModTexAlpha`, `UseProjTex` | 6 `cubetx0` (cube), 1 `tx1`, 0 `tx0` | 1 literal constants |
| `ps_A88B5308CB429EB7` | 00001294 | `EyePos`, `MatParam`, `ModTexAlpha`, `UseProjTex` | 6 `cubetx0` (cube), 1 `tx1`, 0 `tx0` | 1 literal constants |
| `ps_0FC44A2B3333CB61` | 00001296 | `EyePos`, `MatParam`, `ModTexAlpha`, `UseProjTex` | 6 `cubetx0` (cube), 1 `tx1`, 0 `tx0` | 1 literal constants |
| `ps_F785BBAF1CB0FC6D` | 00001298 | `EyePos`, `MatParam`, `ModTexAlpha`, `UseProjTex` | 6 `cubetx0` (cube), 1 `tx1`, 0 `tx0` | 1 literal constants |
| `ps_E4790209FE04D555` | 00001300 | `EyePos`, `MatParam`, `ModTexAlpha`, `UseProjTex` | 6 `cubetx0` (cube), 1 `tx1`, 0 `tx0` | 1 literal constants |
| `ps_BEBB1AEC84FE7D2F` | 00001302 | `EyePos`, `MatParam`, `ModTexAlpha`, `UseProjTex` | 6 `cubetx0` (cube), 0 `tx0` | 1 literal constants |
| `ps_CACE8FF17E207767` | 00001318, 00001332 | `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `SpotLightCone`, `SpotLightDir`, `UseProjTex` | 0 `tx0` | loops; 1 literal constants |
| `ps_02E137445D415E82` | 00001320, 00001334 | `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `SpotLightCone`, `SpotLightDir`, `UseProjTex` | 1 `tx1`, 0 `tx0` | loops; 1 literal constants |
| `ps_FBC2D684E3A1C861` | 00001322, 00001336 | `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `SpotLightCone`, `SpotLightDir`, `UseProjTex` | 1 `tx1`, 0 `tx0` | loops; 1 literal constants |
| `ps_0D4BBF8CA1BD0F47` | 00001324, 00001338 | `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `SpotLightCone`, `SpotLightDir`, `UseProjTex` | 1 `tx1`, 0 `tx0` | loops; 1 literal constants |
| `ps_72A2AB5CBA6A34A1` | 00001326, 00001340 | `ModTexAlpha`, `UseProjTex` | 1 `tx1`, 0 `tx0` | 1 literal constants |
| `ps_10A76937892E52F3` | 00001328, 00001342 | `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `SpotLightCone`, `SpotLightDir`, `UseProjTex` | 1 `tx1`, 0 `tx0` | loops; 1 literal constants |
| `ps_A31B395C13508BBB` | 00001330, 00001344 | `ModTexAlpha`, `UseProjTex` | 1 `tx1`, 0 `tx0` | 1 literal constants |
| `ps_B69BADFDF194591C` | 00002174.part at 0x128E0, 00002177.part at 0x122A0, 00002204.part at 0xDF80, 00002205.part at 0xF5C0, 00002206.part at 0xF980, 00002207.part at 0xE900, 00002209.part at 0x10020, 00002210.part at 0x10020 and 182 more | `AmbientColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex` | 6 `cubetx0` (cube), 2 `tx2` | part shader `ps_17`; loops; 2 literal constants |
| `ps_B4CDFEA09B540BC3` | 00002618.part at 0x8300, 00012585.part at 0x6E80 | `AmbientColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex` | 0 `btx0` | part shader `ps_18`; loops; 2 literal constants |
| `ps_0E1E9AD0349FAC43` | 00002626.part at 0x161E0, 00002629.part at 0x15D40, 00002656.part at 0xE080, 00002657.part at 0xC840, 00002658.part at 0xC780, 00002659.part at 0xC440, 00002664.part at 0x2AB40, 00004434.part at 0x185E0 and 105 more | `AmbientColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex` | 0 `tx0`, 1 `tx1` | part shader `ps_19`; loops; 2 literal constants |
| `ps_9545946DCF6DAA68` | 00002927.part at 0x15C20, 00002928.part at 0x185C0, 00002929.part at 0x168C0, 00002930.part at 0x1A5E0, 00002931.part at 0x18FE0, 00002938.part at 0x21620, 00002947.part at 0x2EC0, 00002948.part at 0x5B40 and 39 more | `AmbientColor`, `DLightColor`, `DLightDir`, `MatAmbientDiffuse`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `SpotLightCone`, `SpotLightDir` | 1 `tx1` | part shader `ps_20`; loops; 1 literal constants |
| `ps_703BAF8642EAEBBC` | 00003756.part at 0x103E0, 00003759.part at 0x111E0, 00003786.part at 0x12BE0, 00003787.part at 0x13080, 00003788.part at 0x14880, 00003789.part at 0x12200, 00003790.part at 0xE360, 00003791.part at 0xEEE0 and 28 more | `AmbientColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex` | 2 `tx2` | part shader `ps_21`; loops; 2 literal constants |
| `ps_31BAD415DAE7A479` | 00004961.part at 0xD260, 00005065.part at 0x12EE0, 00005091.part at 0x45C0, 00005104.part at 0x8680, 00005118.part at 0x3960, 00005130.part at 0x3960, 00005151.part at 0x1BD20, 00005179.part at 0x3F6A0 and 11 more | `AmbientColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex` | 0 `sptx0`, 6 `cubetx0` (cube) | part shader `ps_22`; loops; 2 literal constants |
| `ps_BD9BB201950E597D` | 00005372.part at 0xA480, 00009892.part at 0xA480, 00010796.part at 0xA480, 00014976.part at 0xA480, 00018916.part at 0xA480, 00019704.part at 0xA480 | `AmbientColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex` | 1 `tx1` | part shader `ps_23`; loops; 2 literal constants |
| `ps_B69B96EA03E33591` | 00009210.part at 0x15480, 00009214.part at 0x16540, 00009218.part at 0xC2E0, 00018321.part at 0x15480, 00018325.part at 0x16540, 00018329.part at 0xC2E0, 00021936.part at 0x13B00, 00021940.part at 0x9B20 | `AmbientColor`, `BaseColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex` | 6 `cubetx0` (cube), 0 `tx0` | part shader `ps_24`; loops; 2 literal constants |
| `ps_806BEF915614FFDB` | 00011249.part at 0x9EC0, 00011446.part at 0x8CA0, 00011840.part at 0xACA0, 00011840.part at 0xAF60, 00012234.part at 0xA680, 00012431.part at 0xA4C0, 00012431.part at 0xA780, 00012628.part at 0xB820 and 43 more | `UseProjTex` |  | part shader `ps_25` |
| `ps_799FD00553C9E4AA` | 00022402.part at 0x3BE40, 00022403.part at 0x1DA0, 00022410.part at 0x34F20, 00022411.part at 0x19C0, 00022414.part at 0x3460, 00022418.part at 0x3DE80, 00022419.part at 0x48E0, 00022422.part at 0x3420 and 52 more | `AmbientColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex` | 1 `sptx0`, 6 `cubetx0` (cube), 0 `tx0` | part shader `ps_26`; loops; 2 literal constants |
| `ps_9631C4722114ACD5` | 00022402.part at 0x3C900, 00022405.part at 0x78E0, 00022406.part at 0x2A60, 00022407.part at 0x43A0, 00022458.part at 0x30B20, 00022461.part at 0x5100, 00022462.part at 0x5B00, 00022463.part at 0x2B80 and 8 more | `AmbientColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex` | 1 `sptx0`, 0 `tx0` | part shader `ps_27`; loops; 2 literal constants |
| `ps_A3888CA6DC7CAAAA` | 00022801 | `AmbientColor`, `BaseColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `matView`, `shadowMapSize` | 0 `tx0`, 7 `dlshd00`, 6 `spheretx0` | 11 literal constants |
| `ps_375EE1E85E22C6A3` | 00022803 | `AmbientColor`, `BaseColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `matView`, `shadowMapSize` | 0 `tx0`, 7 `dlshd00`, 6 `spheretx0` | 10 literal constants |
| `ps_0E7B2A6B2E322308` | 00022805 | `AmbientColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `matView` | 1 `tx1`, 0 `tx0`, 6 `spheretx0` | 2 literal constants |
| `ps_0B0CB89AB60BE5C7` | 00022807 | `AmbientColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex`, `matView`, `shadowMapSize` | 0 `tx0`, 7 `dlshd00`, 6 `spheretx0` | 10 literal constants |
| `ps_AFAAAD8C18FA5956` | 00022809 | `AmbientColor`, `DLightColor`, `DLightDir`, `DLightSpecularColor`, `EyePos`, `MatAmbientDiffuse`, `MatParam`, `MatSpecularColor`, `ModTexAlpha`, `PntLightAtten`, `PntLightColor`, `PntLightPos`, `PntLightSpecularColor`, `SpotLightCone`, `SpotLightDir`, `UseProjTex` | 6 `cubetx0` (cube), 0 `tx0` | loops; 2 literal constants |
| `ps_4F4860F071E25904` | 00022811 | `UseProjTex` | 0 `tx0` | 1 literal constants |
| `ps_9567C79307ACC6F5` | k82001070_ps_3_0 |  | 0 `Texture` |  |
| `ps_800BAA981E59B832` | k820012E8_ps_3_0 |  | 0 `Texture` |  |
| `ps_46E16128D157D50B` | k82001540_ps_3_0 |  |  |  |
| `ps_E2CEF62EAE21A6AB` | k82006D28_ps_2_0 |  | 0 `Texture` |  |
| `ps_95CDB2FE143FD9E7` | k82006F90_ps_2_0 |  | 0 `Texture` |  |
| `ps_CA0FB1474BA9BB09` | k820071F8_ps_2_0 |  | 0 `Texture` |  |
| `ps_958E44CCD28B2BE7` | k82007460_ps_2_0 |  | 0 `Texture` |  |
| `ps_D6135642F477C186` | k8206E308_ps_3_0 | `EndY`, `StartY` |  | 2 literal constants |
| `ps_3290DE6676442FB7` | k8206E848_ps_3_0 |  | 0 `Texture` | 1 literal constants |
| `vs_B2BD800956768112` | 00000003 | `matWVPVS` |  | 1 vertex fetches; layout-free hash `22751FB6850AB182` |
| `vs_F5D1EFF5F688FB63` | 00000005 | `matWVPVS` |  | 2 vertex fetches; layout-free hash `872AB1DEEEE73E77` |
| `vs_73414D65F693B1C6` | 00000006.dat at 0x662C0, 00000006.dat at 0x67200, 00000007.dat at 0x51180, 00000008.dat at 0x2BBA0, 00000009.dat at 0x4AD80, 00000009.dat at 0x4BCC0, 00000010.dat at 0x82AA0, 00000010.dat at 0x839E0 and 1727 more | `MatColorVS`, `TexOffsetVS`, `fogParamVS`, `matWVPVS` |  | 3 vertex fetches; layout-free hash `B38B79D3A5E7BEB4` |
| `vs_9A2B5DF017BEF650` | 00000006.dat at 0x66700, 00000007.dat at 0x515C0, 00000008.dat at 0x2BFE0, 00000009.dat at 0x4B820, 00000010.dat at 0x83540, 00000011.dat at 0x8B820, 00000012.dat at 0x47660, 00000013.dat at 0x47920 and 865 more | `MatColorVS`, `TexOffsetVS`, `fogParamVS`, `matWVPVS` |  | 4 vertex fetches; layout-free hash `6485DB3696EED1AC` |
| `vs_E1FDE1A886663F1D` | 00000006.dat at 0x66BA0, 00000007.dat at 0x51A60, 00000008.dat at 0x2C480, 00000009.dat at 0x4B1C0, 00000010.dat at 0x82EE0, 00000011.dat at 0x8BCC0, 00000012.dat at 0x47B00, 00000013.dat at 0x47DC0 and 319 more | `MatColorVS`, `TexOffsetVS`, `fogParamVS`, `matWVPVS`, `matWorldVS` |  | 5 vertex fetches; layout-free hash `139C5D6EEBFF117D` |
| `vs_F5BD719D22A61B14` | 00000007, 00000043, 00000063, 00000065 |  |  | 2 vertex fetches; layout-free hash `8EA8D034F269C561` |
| `vs_13D2A485CE84A7A9` | 00000009, 00000067 | `matOldWVPVS`, `matWVPVS` |  | 1 vertex fetches; layout-free hash `CF9DDAA6E451517F` |
| `vs_7A210C9DBDC19257` | 00000011, 00000017, 00000021, 00000023, 00000025, 00000027, 00000029, 00000031 and 14 more |  |  | 3 vertex fetches; layout-free hash `DE12D11D2A0EEA8D` |
| `vs_1579E2CF1BCA8E4D` | 00000013 | `matWVPVS` |  | 1 vertex fetches; layout-free hash `597DAE8323874E68` |
| `vs_14A3DA2062CEEF19` | 00000015, 00022800, 00022802, 00022806 | `MatColorVS`, `TexOffsetVS`, `matDLVPVS`, `matWVPVS`, `matWorldVS` |  | 4 vertex fetches; layout-free hash `2A5C8ED27033CACB` |
| `vs_EC767F40947991F7` | 00000019 | `VS_CONSTANT_PARAM_POS_OFFSET` |  | 3 vertex fetches; layout-free hash `6A69A934A7DE925F` |
| `vs_87970D553E7A7218` | 00000026.dat at 0x4A7A0, 00000027.dat at 0xAF6E0, 00000028.dat at 0xB8180, 00000029.dat at 0x1219C0, 00000030.dat at 0x1F5AA0, 00000031.dat at 0x6B7C0, 00000032.dat at 0xB90E0, 00000033.dat at 0xD03C0 and 844 more | `MatColorVS`, `TexOffsetVS`, `fogParamVS`, `matWVPVS`, `matWorldVS` |  | 7 vertex fetches; layout-free hash `F69AFC7A7072EF8A` |
| `vs_13F1AFDD3A5E466C` | 00000026.dat at 0x4B280, 00000027.dat at 0xB01C0, 00000028.dat at 0xB8C60, 00000029.dat at 0x1224A0, 00000030.dat at 0x1F5020, 00000031.dat at 0x6C2A0, 00000032.dat at 0xB9BC0, 00000033.dat at 0xD0EA0 and 910 more | `MatColorVS`, `TexOffsetVS`, `fogParamVS`, `matWVPVS`, `matWorldVS` |  | 6 vertex fetches; layout-free hash `1D48EEF3FDC6B991` |
| `vs_9310A8F52339C4E5` | 00000026.dat at 0x4BD00, 00000027.dat at 0xB0C40, 00000028.dat at 0xB96E0, 00000029.dat at 0x123CA0, 00000030.dat at 0x1F7300, 00000031.dat at 0x6CD20, 00000032.dat at 0xBA640, 00000033.dat at 0xD1920 and 764 more | `MatColorVS`, `TexOffsetVS`, `fogParamVS`, `matWVPVS`, `matWorldVS` |  | 4 vertex fetches; layout-free hash `82A939E89F49C466` |
| `vs_208503E5EA6BEA9B` | 00000069 |  |  | 4 vertex fetches; layout-free hash `6EA2862C5A46E2D8` |
| `vs_9B4811B090E1746F` | 00000092.dat at 0x99220, 00000093.dat at 0x4AA00, 00000465.dat at 0x99220, 00000466.dat at 0x4AA00, 00000838.dat at 0x99220, 00000839.dat at 0x4A5C0 | `MatColorVS`, `TexOffsetVS`, `fogParamVS`, `matWVPVS`, `matWorldVS` |  | 4 vertex fetches; layout-free hash `F80D9020DBEADDEA` |
| `vs_6AED151AB0ED3E80` | 00000106.dat at 0xC3BA0, 00000107.dat at 0x80260, 00000108.dat at 0x68CC0, 00000112.dat at 0xA9EC0, 00000113.dat at 0x19C800, 00000165.dat at 0xC7B20, 00000166.dat at 0xAEB20, 00000169.dat at 0x122A20 and 112 more | `MatColorVS`, `TexOffsetVS`, `fogParamVS`, `matWVPVS`, `matWorldVS` |  | 5 vertex fetches; layout-free hash `5CC3720EDFECE7A5` |
| `vs_93F94842A4742732` | 00000141.part at 0x580, 00000886.part at 0x451E0 | `MatColorVS`, `TexOffsetVS`, `matWVPVS` |  | part shader `vs_01`; 3 vertex fetches; layout-free hash `2911F82AB7D14D75` |
| `vs_0F5D499758C1F179` | 00000374.dat at 0x6098CB0, 00000374.dat at 0x609B000, 00000374.dat at 0x60A1130, 00000374.dat at 0x60A5540, 00000747.dat at 0x5DC0CB0, 00000747.dat at 0x5DC3000, 00000747.dat at 0x5DC9130, 00000747.dat at 0x5DCD540 and 5 more | `MatColorVS`, `fogParamVS`, `matWVPVS` |  | 2 vertex fetches; layout-free hash `0DBA3A75BFD1CA2D` |
| `vs_93996C44777D8E9A` | 00000581.part at 0xADC20, 00000581.part at 0xAE720, 00000583.part at 0xB5BA0, 00000583.part at 0xB66A0, 00000587.part at 0x456C0, 00000588.part at 0xABC0, 00000590.part at 0x34180, 00000591.part at 0xABC0 and 9831 more | `MatColorVS`, `TexOffsetVS`, `matWVPVS`, `matWorldVS` |  | part shader `vs_02`; 4 vertex fetches; layout-free hash `98552BD957DA772B` |
| `vs_07147F7735F408F8` | 00000587.part at 0x445E0, 00000587.part at 0x44CA0, 00000590.part at 0x330A0, 00000590.part at 0x33AC0, 00000593.part at 0x3E7A0, 00000593.part at 0x3EE60, 00000596.part at 0x34A00, 00000596.part at 0x350C0 and 2066 more | `MatColorVS`, `matWVPVS`, `matWorldVS` |  | part shader `vs_03`; 3 vertex fetches; layout-free hash `071F92CECE40CE18` |
| `vs_5C74FD27B62E9881` | 00000888.part at 0x1A2C0, 00000888.part at 0x1A9A0 | `MatColorVS`, `matWVPVS`, `matWorldVS` |  | part shader `vs_04`; 3 vertex fetches; layout-free hash `D65363FC4B5B768F` |
| `vs_92D1BAEBC654F09A` | 00000888.part at 0x1B260, 00000888.part at 0x1BC00 | `MatColorVS`, `TexOffsetVS`, `matWVPVS`, `matWorldVS` |  | part shader `vs_05`; 4 vertex fetches; layout-free hash `B8F926785FF076E4` |
| `vs_C56643D9D12D081E` | 00000893.part at 0x10780, 00000894.part at 0xFD20, 00000895.part at 0xD2E0, 00000896.part at 0xF5A0, 00000897.part at 0x14C20, 00001044.part at 0x122A0, 00001047.part at 0x11FA0, 00001076.part at 0x8F20 and 511 more | `MatColorVS`, `TexOffsetVS`, `matWVPVS`, `matWorldVS` |  | part shader `vs_06`; 5 vertex fetches; layout-free hash `EFF9097B18FFCD68` |
| `vs_FA17356113DFBFDA` | 00000893.part at 0x121E0, 00000894.part at 0x10FE0, 00000895.part at 0xE5A0, 00000896.part at 0x10860, 00000897.part at 0x15EE0, 00000904.part at 0xE9E0, 00000997.part at 0x7800, 00000998.part at 0x9C20 and 1589 more | `MatColorVS`, `TexOffsetVS`, `matWVPVS` |  | part shader `vs_07`; 3 vertex fetches; layout-free hash `769378B0B07E7627` |
| `vs_86F28F82FA50FE98` | 00001249, 00001251, 00001253, 00001255, 00001257, 00001259, 00001305, 00001307 and 10 more | `MatColorVS`, `TexOffsetVS`, `matWVPVS` |  | 4 vertex fetches; layout-free hash `1684090CC7241117` |
| `vs_1DA94D62376538E1` | 00001261 | `MatColorVS`, `TexOffsetVS`, `matPLMVPVS`, `matPLVPVS`, `matTXVPVS`, `matWVPVS`, `matWorldVS` |  | 4 vertex fetches; layout-free hash `36FEF714C44C5112` |
| `vs_4044B298F90682EF` | 00001263, 00001265, 00001267, 00001269, 00001271, 00001273 | `MatColorVS`, `TexOffsetVS`, `matPLMVPVS`, `matPLVPVS`, `matTXVPVS`, `matWVPVS`, `matWorldVS` |  | 5 vertex fetches; layout-free hash `4EFF1B399073C3A3` |
| `vs_6B79546EE6E18088` | 00001275 | `MatColorVS`, `TexOffsetVS`, `matPLMVPVS`, `matPLVPVS`, `matTXVPVS`, `matWVPVS`, `matWorldVS` |  | 5 vertex fetches; layout-free hash `188488ABC9198C5E` |
| `vs_6C30284CE74E8A43` | 00001277, 00001279, 00001281, 00001283, 00001285, 00001287 | `MatColorVS`, `TexOffsetVS`, `matPLMVPVS`, `matPLVPVS`, `matTXVPVS`, `matWVPVS`, `matWorldVS` |  | 6 vertex fetches; layout-free hash `E3F7CF8B2ABF2599` |
| `vs_9AD90069B3591514` | 00002174.part at 0x12620, 00002177.part at 0x11FE0, 00002204.part at 0xDCC0, 00002205.part at 0xF300, 00002206.part at 0xF6C0, 00002207.part at 0xE640, 00002209.part at 0xFD60, 00002210.part at 0xFD60 and 218 more | `MatColorVS`, `TexOffsetVS`, `matWVPVS`, `matWorldVS` |  | part shader `vs_08`; 6 vertex fetches; layout-free hash `44AB8939D5E2D90B` |
| `vs_B4B2C218930C8A30` | 00002618.part at 0x8000, 00012585.part at 0x6B80 | `MatColorVS`, `TexOffsetVS`, `matWVPVS`, `matWorldVS` |  | part shader `vs_09`; 5 vertex fetches; layout-free hash `498D5634CB36CBF4` |
| `vs_BB9F34FE57827C8D` | 00011249.part at 0x9D20, 00011446.part at 0x8B00, 00011840.part at 0xAB00, 00011840.part at 0xADC0, 00012234.part at 0xA4E0, 00012431.part at 0xA320, 00012431.part at 0xA5E0, 00012628.part at 0xB680 and 43 more | `MatColorVS`, `matWVPVS` |  | part shader `vs_10`; 2 vertex fetches; layout-free hash `56D058A119CF8AA7` |
| `vs_0AA13C6A33820C28` | 00022804, 00001289, 00001291, 00001293, 00001295, 00001297, 00001299, 00001319 and 11 more | `MatColorVS`, `TexOffsetVS`, `matWVPVS`, `matWorldVS` |  | 5 vertex fetches; layout-free hash `7DD79DCA71D9C08A` |
| `vs_C5A6F2B6C0BD3BC4` | 00022808, 00000107.part at 0x19E0, 00000128.part at 0x6920, 00000129.part at 0x5E80, 00000130.part at 0x6500, 00000131.part at 0x7100, 00000132.part at 0x3E80, 00000133.part at 0x4520 and 10 more | `MatColorVS`, `TexOffsetVS`, `matWVPVS`, `matWorldVS` |  | part shader `vs_00`; 4 vertex fetches; layout-free hash `2EFC0344109EEBF9` |
| `vs_E76C7F598230D74B` | 00022810, 00001247, 00001303, 00001357 | `MatColorVS`, `TexOffsetVS`, `matWVPVS` |  | 3 vertex fetches; layout-free hash `44ED2F6944F3BD86` |
| `vs_EB69AFFB9A940463` | k82001770_vs_3_0 | `matWVP` |  | 3 vertex fetches; layout-free hash `170AA3A01190DCED` |
| `vs_100B3DED4CFC57D1` | k820076C8_vs_3_0 |  |  | 1 literal constants; 3 vertex fetches; layout-free hash `A3F683FD360FA72B` |
| `vs_3E4D3F93E10ABFFF` | k8206EB20_vs_3_0 |  |  | 1 literal constants; 3 vertex fetches; layout-free hash `022E32C30924B782` |
