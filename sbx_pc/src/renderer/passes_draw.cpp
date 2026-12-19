// The game's draws: Passes::State::Draw, the draw state it reads, where a
// draw lands in its target, and inline vertices.

#include "renderer/passes_state.h"

#include "base/log.h"
#include "renderer/replaced_textures.h"
#include "base/settings.h"

#include <cfloat>
#include <format>

SBX_SETTING_DECLARE(bool, native_renderer_log_details);  // renderer/renderer.cpp
SBX_SETTING_DECLARE(bool, log_shader_ports);  // renderer/renderer.cpp
SBX_SETTING_DECLARE(bool, native_gpu_defs);  // renderer/shaders.cpp
SBX_SETTING_DECLARE(bool, half_pixel_offset);  // renderer/passes.cpp

namespace renderer {

namespace {

// The game's final color (BUILD_OUT 00000066: display settings, then the
// clamp to 1 that --tone_mapping replaces).
constexpr uint64_t kFinalColorShader = 0xC5EDA6DC536A2095ull;

// Renderer_SetDistanceFieldFont's sheets, one word each so a draw never
// mixes one sheet's address with another's spread or glow. Bits 47-63 the
// physical page (address >> 12; 0: empty), 32-43 spread and 0-11 glow radius
// (1/16 sheet pixels), 16-23 glow strength (1/255).
constexpr int kDistanceFieldFonts = 4;
std::atomic<uint64_t> g_distance_field_fonts[kDistanceFieldFonts];
std::atomic<uint32_t> g_distance_field_font_next{0};

// Renderer_SetCourseFog's, in one word so a draw never mixes two courses'.
// Bits 40-63 the color, 28-39 the start, 14-27 the end and 0-13 where nothing
// is drawn any more, in meters (0: none).
std::atomic<uint64_t> g_course_fog{0};

// The entry for a physical address, or 0.
uint64_t DistanceFieldFont(uint32_t physical) {
  const uint64_t page = physical >> 12;
  for (const std::atomic<uint64_t>& entry : g_distance_field_fonts) {
    const uint64_t value = entry.load(std::memory_order_acquire);
    if (value != 0 && (value >> 47) == page) {
      return value;
    }
  }
  return 0;
}

}  // namespace

// The SDK's reading of the draw state (renderer/sdk_gpu.cpp), for
// --native_gpu_defs off, until the cut.
// reach: unused with native_gpu_defs
guest_gpu::DepthControl SdkNormalizedDepthControl(const guest_gpu::RegisterFile& regs);
// reach: unused with native_gpu_defs
guest_gpu::HostViewport SdkHostViewport(const guest_gpu::RegisterFile& regs);
// reach: unused with native_gpu_defs
void SdkPreferredFacePolygonOffset(const guest_gpu::RegisterFile& regs, bool primitive_polygonal,
                                   float& scale, float& offset);
// reach: unused with native_gpu_defs
uint32_t SdkNormalizedColorMask(const guest_gpu::RegisterFile& regs,
                                uint32_t pixel_shader_writes_color_targets);

namespace {

// With --native_gpu_defs off: the SDK's draw state, with a warning (the first
// 32) where SBX's differs.
// reach: unused with native_gpu_defs
std::atomic<uint32_t> g_draw_state_differences = 0;
// reach: unused with native_gpu_defs
template <typename T>
T SdkDrawState(const char* what, const T& ours, const T& theirs) {
  if (std::memcmp(&ours, &theirs, sizeof(T)) != 0 && g_draw_state_differences++ < 32) {
    SBX_LOG_WARN("renderer: gpu_defs: SBX's {} differs from the SDK's", what);
  }
  return theirs;
}

guest_gpu::DepthControl DrawDepthControl(const guest_gpu::RegisterFile& regs) {
  guest_gpu::DepthControl depth = guest_gpu::NormalizedDepthControl(regs);
  if (!SBX_GET(native_gpu_defs)) {
    depth = SdkDrawState("depth control", depth, SdkNormalizedDepthControl(regs));
  }
  return depth;
}

guest_gpu::HostViewport DrawViewport(const guest_gpu::RegisterFile& regs) {
  guest_gpu::HostViewport viewport =
      guest_gpu::GetHostViewport(regs, SBX_GET(half_pixel_offset));
  if (!SBX_GET(native_gpu_defs)) {
    viewport = SdkDrawState("viewport", viewport, SdkHostViewport(regs));
  }
  return viewport;
}

void DrawPolygonOffset(const guest_gpu::RegisterFile& regs, bool primitive_polygonal,
                       float& slope, float& constant) {
  guest_gpu::PreferredFacePolygonOffset(regs, primitive_polygonal, slope, constant);
  if (!SBX_GET(native_gpu_defs)) {
    float sdk[2], ours[2] = {slope, constant};
    SdkPreferredFacePolygonOffset(regs, primitive_polygonal, sdk[0], sdk[1]);
    SdkDrawState("polygon offset", std::to_array(ours), std::to_array(sdk));
    slope = sdk[0];
    constant = sdk[1];
  }
}

uint32_t DrawColorMask(const guest_gpu::RegisterFile& regs, uint32_t writes_color_targets) {
  uint32_t mask = guest_gpu::NormalizedColorMask(regs, writes_color_targets);
  if (!SBX_GET(native_gpu_defs)) {
    mask = SdkDrawState("color mask", mask, SdkNormalizedColorMask(regs, writes_color_targets));
  }
  return mask;
}

// Command 18's item: [primitive type, base vertex << 16 | start index,
// primitive count]; the index count is count * a + b (the table at
// 0x82000940).
struct PrimitiveInfo {
  gpu::Topology topology;
  uint32_t a, b;
  bool strip;
  bool polygonal;
};

bool GetPrimitiveInfo(uint32_t type, PrimitiveInfo& out) {
  switch (type) {
    case 1:
      out = {gpu::Topology::kPointList, 1, 0, false, false};
      return true;
    case 2:
      out = {gpu::Topology::kLineList, 2, 0, false, false};
      return true;
    case 3:
      out = {gpu::Topology::kLineStrip, 1, 1, true, false};
      return true;
    case 4:
      out = {gpu::Topology::kTriangleList, 3, 0, false, true};
      return true;
    case 5:
      out = {gpu::Topology::kTriangleFan, 1, 2, true, true};
      return true;
    case 6:
      out = {gpu::Topology::kTriangleStrip, 1, 2, true, true};
      return true;
    case 8:  // rectangle list: inline draws only, as two-triangle strips
      out = {gpu::Topology::kTriangleStrip, 3, 0, false, true};
      return true;
    case 13:  // quad list: inline draws only, as a triangle list
      out = {gpu::Topology::kTriangleList, 4, 0, false, true};
      return true;
    default:
      return false;
  }
}

// Xenos blend factors and ops (as the plugin maps them).
gpu::BlendFactor BlendFactor(uint32_t factor) {
  static const gpu::BlendFactor kMap[17] = {
      gpu::BlendFactor::kZero,
      gpu::BlendFactor::kOne,
      gpu::BlendFactor::kZero,
      gpu::BlendFactor::kZero,
      gpu::BlendFactor::kSrcColor,
      gpu::BlendFactor::kOneMinusSrcColor,
      gpu::BlendFactor::kSrcAlpha,
      gpu::BlendFactor::kOneMinusSrcAlpha,
      gpu::BlendFactor::kDstColor,
      gpu::BlendFactor::kOneMinusDstColor,
      gpu::BlendFactor::kDstAlpha,
      gpu::BlendFactor::kOneMinusDstAlpha,
      gpu::BlendFactor::kConstantColor,
      gpu::BlendFactor::kOneMinusConstantColor,
      gpu::BlendFactor::kConstantAlpha,
      gpu::BlendFactor::kOneMinusConstantAlpha,
      gpu::BlendFactor::kSrcAlphaSaturate,
  };
  return factor < 17 ? kMap[factor] : gpu::BlendFactor::kZero;
}

gpu::BlendOp BlendOp(uint32_t op) {
  static const gpu::BlendOp kMap[5] = {gpu::BlendOp::kAdd, gpu::BlendOp::kSubtract,
                                       gpu::BlendOp::kMin, gpu::BlendOp::kMax,
                                       gpu::BlendOp::kReverseSubtract};
  return op < 5 ? kMap[op] : gpu::BlendOp::kAdd;
}

}  // namespace

Passes::State::DrawShape Passes::State::ShapeOf(const DrawCall& call,
                                                const TranslatedShader* vertex,
                                                const TranslatedShader* pixel) const {
  DrawShape shape;
  if (aspect == 1.0f) {
    return shape;
  }
  if (pixel) {
    shape.textured = !pixel->textures.empty();
    for (const ShaderTexture& texture : pixel->textures) {
      if (textures.ResolvedWide(
              &regs.values[reg::kFetchConstants + 6 * texture.fetch_constant])) {
        shape.samples_wide = true;
        break;
      }
    }
  }
  // The hand-written screen-space shaders without a matrix
  // (shaders/vertex/variants.txt: screen.vert).
  static constexpr uint64_t kScreenVertexShaders[] = {
      0xF5BD719D22A61B14ull, 0x7A210C9DBDC19257ull, 0xEC767F40947991F7ull,
      0x208503E5EA6BEA9Bull, 0x100B3DED4CFC57D1ull, 0x3E4D3F93E10ABFFFull};
  // The UI library's vertex shaders (game/ui_movie_draw.cpp's quads, and the
  // texts), by microcode: the screens, the HUD, the bumper view's mirror.
  static constexpr uint64_t kUiVertexShaders[] = {0x3612A3B0F7BBCBF9ull, 0xF0538A122649121Eull};
  shape.ui_library = vertex && std::find(std::begin(kUiVertexShaders), std::end(kUiVertexShaders),
                                         vertex->hash) != std::end(kUiVertexShaders);
  shape.screen_space =
      shape.ui_library || !regs.Get<guest_gpu::ViewportTransformControl>().vport_x_scale_ena ||
      (vertex && std::find(std::begin(kScreenVertexShaders), std::end(kScreenVertexShaders),
                           vertex->port_hash) != std::end(kScreenVertexShaders));
  // Inline vertices (the game's quads): the first two floats are the
  // position, in pixels or clip space. Covering the frame either way: a fade.
  if (call.inline_vertices && call.vertex_stride >= 8 && call.vertex_count <= 1024) {
    uint8_t* vertices = mirrors[mirror_by_tick ? front_mirror : frame].mapped;
    float x0 = FLT_MAX, y0 = FLT_MAX, x1 = -FLT_MAX, y1 = -FLT_MAX;
    for (uint32_t i = 0; i < call.vertex_count; i++) {
      const uint32_t at = call.vertex_address + i * call.vertex_stride;
      const float x = guest::LoadFloat(vertices, at), y = guest::LoadFloat(vertices, at + 4);
      x0 = std::min(x0, x);
      y0 = std::min(y0, y);
      x1 = std::max(x1, x);
      y1 = std::max(y1, y);
    }
    const bool pixels = x0 <= 2.0f && y0 <= 2.0f && x1 >= float(kShownWidth) - 2.0f &&
                        y1 >= float(kShownHeight) - 2.0f;
    const bool clip = x0 <= -0.99f && y0 <= -0.99f && x1 >= 0.99f && y1 >= 0.99f;
    shape.full_frame = pixels || clip;
    shape.has_center = !clip && std::isfinite(y0) && std::isfinite(y1);
    shape.center_x = (x0 + x1) * 0.5f;
    shape.center_y = (y0 + y1) * 0.5f;
  }
  return shape;
}

Passes::State::Mapping Passes::State::DrawMapping(const Target& target,
                                                  const DrawShape& shape) const {
  Mapping mapping;
  mapping.scale = BoxedOr(target);
  if (aspect == 1.0f) {
    return mapping;
  }
  if (UiTarget(target)) {
    if (!boxed && (shape.samples_wide || (!shape.textured && shape.full_frame))) {
      return mapping;  // the frame's 3D view, a fade: the whole frame
    }
    mapping.scale = {ui_scale, ui_scale};
    mapping.offset[0] = ui_offset[0];
    mapping.offset[1] = ui_offset[1];
    AnchorToEdge(mapping, shape, float(kShownWidth), float(kShownHeight));
    return mapping;
  }
  // The UI library's draws (not a fade) and screen-space pictures in a
  // stretched target: the screens' own MSAA target with the garage's 3D,
  // the bumper view's mirror in the 3D view.
  const bool fade = shape.full_frame && !shape.textured;
  const bool picture =
      !shape.samples_wide && ((shape.ui_library && !fade) ||
                              (shape.screen_space && shape.textured && !shape.full_frame));
  if (!boxed && target.scale.Stretched() && picture) {
    // Its shape kept, in the middle.
    const bool main = IsMainViewSurface(target.surface);
    const float width = float(main ? kMainViewWidth : kShownWidth);
    const float height = float(main ? kMainViewHeight : kShownHeight);
    const float unit = std::min(target.scale.x, target.scale.y);
    mapping.scale = {unit, unit};
    mapping.offset[0] = width * (target.scale.x - unit) * 0.5f;
    mapping.offset[1] = height * (target.scale.y - unit) * 0.5f;
    AnchorToEdge(mapping, shape, width, height);
  }
  return mapping;
}

// Draw's steps, in order, and what they work out for the steps after them.
// On the stack, one per draw; each step returning bool ends the draw on false.
// The steps every draw takes are inlined into Draw; those only for logging and
// dumps stay out of line.
struct Passes::State::DrawWork {
  DrawWork(State& s, gpu::CommandList* commands, uint8_t* base, uint32_t device,
           const DrawCall& call)
      : s(s), regs(s.regs), commands(commands), base(base), device(device), call(call) {}

  [[gnu::always_inline]] bool Targets();
  [[gnu::always_inline]] bool Primitive();
  [[gnu::always_inline]] bool ShaderMicrocode();
  [[gnu::always_inline]] bool LookUpShaders();
  [[gnu::always_inline]] bool Wanted();
  void DumpDraw();
  [[gnu::always_inline]] void WatchGlow();
  [[gnu::always_inline]] bool IndexBuffer();
  [[gnu::always_inline]] bool Visible();
  [[gnu::always_inline]] void VertexRange();
  [[gnu::always_inline]] void SystemConstants();
  [[gnu::always_inline]] void AoFlags();
  bool SamplesEffect() const;
  [[gnu::always_inline]] void CourseFog();
  [[gnu::always_inline]] void SpriteMode();
  [[gnu::always_inline]] bool PlaceConstants();
  [[gnu::always_inline]] bool PlaceFloatConstants();
  void CountFetchChanges();
  [[gnu::always_inline]] bool TextureSets();
  [[gnu::always_inline]] void StateKey();
  [[gnu::always_inline]] void ViewTargetKey();
  [[gnu::always_inline]] bool Pipelines();
  [[gnu::always_inline]] void DepthCopyKey();
  void RecordPipeline();
  [[gnu::always_inline]] void MirrorBuffers();
  [[gnu::always_inline]] bool Place();
  [[gnu::always_inline]] void DepthBias();
  [[gnu::always_inline]] bool Submit();
  [[gnu::always_inline]] bool RecordedStateOf(State::RecordedState& now,
                                              const float (&blend_constants)[4],
                                              uint32_t& first_index);
  [[gnu::always_inline]] void CountRepeated(const State::RecordedState& now,
                                            bool (&repeated)[9]);
  [[gnu::always_inline]] bool DrawNormalsCopy(const State::RecordedState& now,
                                              const float (&blend_constants)[4],
                                              uint32_t first_index);
  [[gnu::always_inline]] void IssueDraw(uint32_t first_index);
  void CountShaderPorts();
  [[gnu::always_inline]] void KeepDraw();
  [[gnu::always_inline]] void NoteViews();
  [[gnu::always_inline]] void RecordIdDraw();
  void ShaderId(IdDraw& id);

  State& s;
  guest_gpu::RegisterFile& regs;
  gpu::CommandList* const commands;
  uint8_t* const base;
  const uint32_t device;
  const DrawCall& call;

  // Targets: render target 0 and depth, and the area both can be drawn in.
  uint32_t color_object;
  Target* color;
  Target* depth;
  gpu::Extent2D guest_extent, extent;
  // Primitive.
  uint32_t type, primitive_count;
  PrimitiveInfo primitive;
  bool rectangle_list, quad_list;
  int32_t base_vertex;
  uint32_t start_index, index_count;
  // ShaderMicrocode, LookUpShaders, Wanted.
  uint32_t program_control, vertex_object, pixel_object;
  const State::KeptEntry* kept_entry;
  bool live_shaders;
  uint32_t vertex_address;
  const uint8_t* vertex_ucode;
  uint32_t vertex_size, declaration_id, patched_for;
  bool vertex_copy;
  uint32_t pixel_address;
  const uint8_t* pixel_ucode;
  uint32_t pixel_size, context_misc;
  ShaderLookup lookup;
  TranslatedShader* vertex;
  TranslatedShader* pixel;
  bool main_view_draw;
  // IndexBuffer, Visible, VertexRange.
  bool index_32bit;
  uint32_t index_endian, index_address;
  guest_gpu::DepthControl depth_control;
  guest_gpu::HostViewport viewport_info;
  struct Scissor {
    uint32_t offset[2], extent[2];
  } scissor;
  uint32_t scissor_right, scissor_bottom;
  uint32_t max_vertex, min_vertex;
  bool mirror_per_draw;
  // SystemConstants to PlaceConstants.
  ShaderSystemConstants system;
  bool no_ao;
  uint32_t offsets[5];
  const uint32_t* fetch;
  // TextureSets to Pipelines.
  gpu::BindingLayout* vertex_layout;
  gpu::BindingLayout* pixel_layout;
  gpu::BindingSet* vertex_textures;
  gpu::BindingSet* pixel_textures;
  PipelineKey key, copy_key;
  State::NormalsTarget* normals;  // the color's view targets (ViewTargetKey, Place)
  bool depth_copy;
  gpu::Pipeline* pipeline;
  gpu::Pipeline* copy_pipeline;
  // Place, DepthBias, Submit.
  gpu::Viewport viewport;
  gpu::Rect2D scissor_rect;
  float draw_scale;
  float slope, constant;
  gpu::BindingSet* sets[4];
  uint32_t fan_count;
};

inline bool Passes::State::DrawWork::Targets() {
  // The bound surfaces: render target 0 and depth (others aren't drawn).
  color_object = DeviceWord(base, device, kDeviceRenderTarget0);
  uint32_t depth_object = DeviceWord(base, device, kDeviceDepthStencil);
  for (uint32_t i = 1; i < 4; i++) {
    // The same surface in another slot (seen: target 1 = target 0) adds nothing.
    if (uint32_t object = DeviceWord(base, device, kDeviceRenderTarget0 + 4 * i);
        object && object != color_object) {
      if (!s.logged_extra_targets) {
        s.logged_extra_targets = true;
        Surface extra = ReadSurface(base, object);
        Surface first = color_object ? ReadSurface(base, color_object) : Surface{};
        SBX_LOG_INFO_IF(native_renderer_log_details,
                        "renderer: render target {} bound ({:08X}: EDRAM base {}, pitch {}, "
                        "MSAA {}, format {}) with target 0 {:08X} (EDRAM base {}, pitch {}, MSAA {}, "
                        "format {})",
                        i, object, extra.edram_base, extra.pitch, extra.msaa, extra.format,
                        color_object, first.edram_base, first.pitch, first.msaa, first.format);
      }
      s.stats.extra_targets++;
      break;
    }
  }
  color = color_object ? s.GetTarget(commands, base, color_object, false) : nullptr;
  depth = depth_object ? s.GetTarget(commands, base, depth_object, true) : nullptr;
  if (!color && !depth) {
    s.stats.failed++;
    s.stats.failed_by[0]++;
    return false;
  }
  if (color && depth && color->samples != depth->samples) {
    s.stats.mismatched_samples++;
    return false;
  }
  // The area both can be drawn in, in the guest's pixels and the images'.
  guest_extent = color ? color->guest_extent : depth->guest_extent;
  extent = color ? color->extent : depth->extent;
  if (color && depth) {
    guest_extent = {std::min(color->guest_extent.width, depth->guest_extent.width),
                    std::min(color->guest_extent.height, depth->guest_extent.height)};
    extent = {std::min(color->extent.width, depth->extent.width),
              std::min(color->extent.height, depth->extent.height)};
  }
  return true;
}

inline bool Passes::State::DrawWork::Primitive() {
  type = call.type;
  uint32_t base_start = call.base_start;
  primitive_count = call.primitive_count;
  rectangle_list = type == 8;
  quad_list = type == 13;
  if (!GetPrimitiveInfo(type, primitive) ||
      ((rectangle_list || quad_list) && !call.inline_vertices)) {
    s.stats.unsupported++;
    return false;
  }
  // The base vertex is VGT_INDX_OFFSET; the item's upper half is the
  // library's argument, which it may already have applied to the vertex
  // buffers' addresses.
  int32_t item_base_vertex = int32_t(base_start) >> 16;
  base_vertex = int32_t(regs.values[reg::kIndexOffset]);
  if (!call.inline_vertices && base_vertex != item_base_vertex) {
    s.stats.base_vertex_differs++;
    if (!s.stats.base_vertex_sample[0] && !s.stats.base_vertex_sample[1]) {
      s.stats.base_vertex_sample = {uint32_t(item_base_vertex), uint32_t(base_vertex)};
    }
  }
  start_index = base_start & 0xFFFF;
  // Inline draws: vertices in order; indices only to expand rectangle and quad lists.
  index_count = call.inline_vertices ? call.vertex_count
                                     : primitive_count * primitive.a + primitive.b;
  return true;
}

inline bool Passes::State::DrawWork::ShaderMicrocode() {
  // Shaders, read through physical memory as the GPU reads them. A kept draw
  // run again takes the ones its tick resolved and reads no shader object.
  program_control = regs.values[reg::kProgramControl];
  vertex_object = DeviceWord(base, device, kDeviceVertexShader);
  pixel_object = DeviceWord(base, device, kDevicePixelShader);
  if (!vertex_object) {
    s.stats.failed++;
    s.stats.failed_by[1]++;
    return false;
  }
  kept_entry = s.kept_draw_entry;
  if (kept_entry && !kept_entry->shaders_kept) {
    s.kept_source_counts.shaders_missing++;
    return false;  // the tick resolved none: not drawn then either
  }
  live_shaders = !kept_entry;
  vertex_address = live_shaders ? guest::LoadU32(base, vertex_object + 48) : 0;
  vertex_ucode =
      live_shaders ? PhysicalHostAddress(base, GpuPhysicalAddress(vertex_address)) : nullptr;
  vertex_size = live_shaders ? guest::LoadU32(base, vertex_object + 600) : 0;
  uint32_t declaration = DeviceWord(base, device, kDeviceVertexDeclaration);
  declaration_id =
      declaration && live_shaders ? guest::LoadU32(base, declaration + 48) : 0;
  patched_for = live_shaders ? guest::LoadU32(base, vertex_object + 24) : 0;
  bool patched = g_vertex_shader_patches != s.vertex_shader_patches;
  s.vertex_shader_patches = g_vertex_shader_patches;
  // The object's microcode is patched for another declaration: the GPU runs
  // the copy the library patched in the command buffer instead.
  const LoadedVertexShader& loaded = g_kept_vertex_copy ? *g_kept_vertex_copy : g_loaded_vertex_shader;
  vertex_copy = false;
  // A frame between ticks: the object's microcode as the tick ran it, if the
  // library has since patched the object for another declaration (looked up
  // as on the tick).
  if (const LoadedVertexShader* snapshot = g_kept_vertex_snapshot;
      live_shaders && snapshot && declaration_id != patched_for && snapshot->object == vertex_object &&
      snapshot->declaration_id == declaration_id && snapshot->microcode.size() == vertex_size) {
    vertex_ucode = snapshot->microcode.data();
    patched_for = declaration_id;
    s.kept_counts.vertex_snapshots++;
  }
  if (live_shaders && declaration_id != patched_for && loaded.object == vertex_object &&
      loaded.declaration_id == declaration_id && loaded.microcode.size() == vertex_size) {
    vertex_ucode = loaded.microcode.data();
    patched_for = declaration_id;
    vertex_copy = true;
    s.stats.vertex_shader_copies++;
    s.kept_counts.vertex_copies += s.drawing_kept;
  }
  if (declaration_id != patched_for) {
    s.stats.declaration_mismatches++;
    s.kept_counts.declaration_mismatches += s.drawing_kept;
    s.stats.declaration_mismatches_patched += patched;
    if (s.declaration_lines.size() < 6) {
      s.declaration_lines.push_back(std::format(
          "vs object {:08X} patched for {} ({:016X}), bound declaration {:08X} id {}; this "
          "draw patched {}; last patch: object {:08X} declaration {:08X} id {}",
          vertex_object, patched_for, base::Hash64(vertex_ucode, vertex_size), declaration,
          declaration_id, patched, g_last_patch[0], g_last_patch[1], g_last_patch[2]));
    }
    if (!s.stats.declaration_sample[0] && !s.stats.declaration_sample[1]) {
      s.stats.declaration_sample = {patched_for, declaration_id};
    }
  }
  const bool live_pixel = pixel_object && live_shaders;
  pixel_address = live_pixel ? guest::LoadU32(base, pixel_object + 24) : 0;
  pixel_ucode =
      live_pixel ? PhysicalHostAddress(base, GpuPhysicalAddress(pixel_address)) : nullptr;
  pixel_size = live_pixel ? guest::LoadU32(base, pixel_object + 64) : 0;
  context_misc = regs.values[reg::kContextMisc];
  return true;
}

inline bool Passes::State::DrawWork::LookUpShaders() {
  // Each microcode hashed once; the interface says which interpolators
  // connect them (an unconnected one the pixel shader reads is undefined).
  auto look_up = [&] {
    ShaderLookup r;
    r.vertex_hash = MicrocodeHash(vertex_ucode, vertex_size);
    r.pixel_hash = pixel_ucode ? MicrocodeHash(pixel_ucode, pixel_size) : 0;
    r.interface = s.shaders->GetInterface(vertex_ucode, vertex_size, r.vertex_hash, pixel_ucode,
                                          pixel_size, r.pixel_hash, program_control,
                                          context_misc);
    r.interface.param_gen_point = type == 1;  // point list
    r.interface.rectangle_list = rectangle_list;
    r.vertex = s.shaders->Get(ShaderStage::kVertex, vertex_ucode, vertex_size, r.vertex_hash,
                              program_control & 0x3F, r.interface);
    if (pixel_object) {
      r.pixel = s.shaders->Get(ShaderStage::kPixel, pixel_ucode, pixel_size, r.pixel_hash,
                               (program_control >> 8) & 0x3F, r.interface);
    }
    return r;
  };
  // Cached by what the draw read from the shader objects, except for the
  // patched copy (its contents change at one address).
  if (kept_entry) {
    lookup = kept_entry->shaders;
    s.kept_source_counts.shaders_recorded++;
  } else if (s.cache_shader_lookups && !vertex_copy && !s.log_shader_lookups) {
    ShaderLookupTable::Key key = {{vertex_object, vertex_address, vertex_size, patched_for,
                                   declaration_id, pixel_object, pixel_address, pixel_size,
                                   program_control, context_misc,
                                   uint32_t(type == 1) | uint32_t(rectangle_list) << 1, 0}};
    const ShaderLookup* kept = nullptr;
    bool last = s.last_shader_valid && key == s.last_shader_key;
    if (last) {
      kept = &s.last_shader_lookup;
    } else {
      kept = s.shader_lookups.Find(key);
    }
    if (kept) {
      lookup = *kept;
    } else {
      lookup = look_up();
      // Failed translations aren't kept.
      if (lookup.vertex && (!pixel_object || lookup.pixel)) {
        s.shader_lookups.Add(key, lookup);
      }
    }
    s.last_shader_key = key;
    s.last_shader_lookup = lookup;
    s.last_shader_valid = lookup.vertex && (!pixel_object || lookup.pixel);
  } else {
    lookup = look_up();
  }
  if (s.kept_shader_entry >= 0) {
    State::KeptEntry& entry = s.kept_recording.entries[size_t(s.kept_shader_entry)];
    entry.shaders = lookup;
    entry.shaders_kept = true;
  }
  const ShaderCache::Interface& interface = lookup.interface;
  uint64_t pixel_hash = lookup.pixel_hash;
  if (s.log_shader_lookups && live_shaders) {
    State::ShaderKey keys[2] = {
        {vertex_object, vertex_address, vertex_size, patched_for, declaration_id, vertex_copy},
        {pixel_object, pixel_address, pixel_size, 0, 0, 0}};
    uint64_t hashes[2] = {lookup.vertex_hash, pixel_hash};
    s.CountShaderLookup(keys, hashes, program_control, context_misc, type == 1, rectangle_list);
  }
  if (pixel_ucode && interface.param_gen_interpolator < 16) {
    s.stats.param_gen_draws++;
    if (s.collect_interfaces) {
      s.param_gen_by_shader[pixel_hash] |=
          1u << interface.param_gen_interpolator;
    }
  }
  if (pixel_ucode && s.collect_interfaces) {
    s.interpolators_by_shader[pixel_hash] |=
        uint64_t(interface.interpolator_mask) << 16 * (program_control >> 18 & 1);
  }
  vertex = lookup.vertex;
  pixel = lookup.pixel;
  if (!vertex || (pixel_object && !pixel)) {
    s.stats.failed++;
    s.stats.failed_by[2]++;
    return false;
  }
  return true;
}

// The main view's pixel shaders this frame; false for a draw skipped.
inline bool Passes::State::DrawWork::Wanted() {
  main_view_draw = color && State::IsMainViewSurface(color->surface);
  if (pixel) {
    // Searched once a frame per shader (others may share its hash).
    if (main_view_draw && pixel->main_view_frame != s.frame_serial) {
      pixel->main_view_frame = s.frame_serial;
      if (std::find(s.frame_pixel_shaders.begin(), s.frame_pixel_shaders.end(), pixel->hash) ==
          s.frame_pixel_shaders.end()) {
        s.frame_pixel_shaders.push_back(pixel->hash);
      }
    }
    if (pixel->hash == s.skip_pixel_shader) {
      return false;  // debugging aid
    }
    // The game's velocity-based motion blur: skipping its one draw leaves the frame unblurred.
    constexpr uint64_t kMotionBlur = 0x7EB16456AAD56CBAull;
    if (s.skip_motion_blur && pixel->hash == kMotionBlur) {
      return false;
    }
  } else if (s.skip_pixel_shader == kSkipNoPixelShader) {
    return false;
  }
  return true;
}

// The frame dump's record of the draw (record_draws).
inline void Passes::State::DrawWork::DumpDraw() {
  // Raw, so recording keeps its usual timing; formatted with the dump.
  frame_dump::Draw& r = s.dump_frame.draws.emplace_back();
  r.main_view = main_view_draw;
  const Surface& surface = color ? color->surface : depth->surface;
  r.pitch = surface.pitch;
  r.msaa = surface.msaa;
  r.edram_base = surface.edram_base;
  r.surface_format = surface.format;
  r.has_color = color != nullptr;
  r.has_depth = depth != nullptr;
  r.primitive_type = type;
  r.count = call.inline_vertices ? call.vertex_count : primitive_count;
  r.inline_vertices = call.inline_vertices;
  // Each shader's float constants, from the device's copies.
  for (uint32_t stage = 0; stage < 2; stage++) {
    const TranslatedShader* shader = stage == 0 ? vertex : pixel;
    frame_dump::Shader& out = stage == 0 ? r.vertex : r.pixel;
    if (!shader) {
      continue;
    }
    out.hash = shader->hash;
    out.port_hash = shader->port_hash;
    uint32_t source =
        device + (stage == 0 ? kDeviceVertexFloatConstants : kDevicePixelFloatConstants);
    for (uint32_t c = 0; c < 256; c++) {
      if (shader->float_constants[c >> 6] & (uint64_t(1) << (c & 63))) {
        out.registers.push_back(c);
        auto& value = out.values.emplace_back();
        for (uint32_t k = 0; k < 4; k++) {
          value[k] = guest::LoadU32(base, source + 16 * c + 4 * k);
        }
      }
    }
  }
  std::memcpy(r.bool_loop_constants.data(),
              &regs.values[reg::kBoolConstants],
              sizeof(r.bool_loop_constants));
  for (uint32_t k = 0; k < 96; k++) {
    const uint32_t w0 = regs.values[reg::kFetchConstants + 2 * k];
    const uint32_t w1 = regs.values[reg::kFetchConstants + 2 * k + 1];
    if (vertex->vertex_fetch_constants[k >> 5] & (1u << (k & 31))) {
      r.vertex_fetches.push_back({k, w0, w1});
    } else if (k >= 88 && (w0 & 3) == 3 && (w1 & ~3u) != 0) {
      // Type 3 (a vertex buffer) with a size.
      r.unread_vertex_fetches.push_back({k, w0, w1});
    }
  }
  r.render_state = {regs.values[0x2200], regs.values[0x2201], regs.values[0x2202],
                    regs.values[0x2208], regs.values[0x2104], regs.values[0x2105],
                    regs.values[0x2106], regs.values[0x2107], regs.values[0x2108],
                    regs.values[0x210E]};
  for (const TranslatedShader* shader : {vertex, pixel}) {
    for (size_t i = 0; shader && i < shader->textures.size(); i++) {
      const ShaderTexture& texture = shader->textures[i];
      frame_dump::Texture& t = r.textures.emplace_back();
      t.pixel = shader == pixel;
      t.fetch_constant = texture.fetch_constant;
      t.is_signed = texture.is_signed;
      t.cube = texture.view_type == gpu::ViewType::kCube;
      t.volume = texture.view_type == gpu::ViewType::k3D;
      std::memcpy(t.fetch.data(),
                  &regs.values[reg::kFetchConstants + 6 * texture.fetch_constant],
                  sizeof(t.fetch));
    }
  }
}

// The glow's history and --log_glow.
inline void Passes::State::DrawWork::WatchGlow() {
  // The same shader draws the nitrous zoom blur into the main view (reading
  // last frame's 18C38000): not the glow's history, so not taken as it.
  if (pixel && pixel->hash == kGlowCrossFade && !pixel->textures.empty() &&
      !Renderer_ReplayingLogicList() && color_object && !main_view_draw) {
    const uint32_t* words = &regs.values[reg::kFetchConstants +
                                         6 * pixel->textures[0].fetch_constant];
    std::copy(words, words + 6, s.glow_history.fetch);
    s.glow_history.target = color_object;
    s.glow_history.pending = true;
  }
  if (s.log_glow && pixel && pixel->hash == kGlowCrossFade) {
    s.glow_frame.cross_fades++;
    s.glow_frame.constants.clear();
    if (call.inline_vertices) {
      // Its weight is the vertex color alpha.
      uint8_t* vertices = s.draw_mirror().mapped;
      s.glow_frame.constants += std::format(
          "vertex color {:.4g} {:.4g} {:.4g} {:.4g}; ",
          guest::LoadFloat(vertices, call.vertex_address + 16),
          guest::LoadFloat(vertices, call.vertex_address + 20),
          guest::LoadFloat(vertices, call.vertex_address + 24),
          guest::LoadFloat(vertices, call.vertex_address + 28));
    }
    for (uint32_t c = 0; c < 256; c++) {
      if (pixel->float_constants[c >> 6] & (uint64_t(1) << (c & 63))) {
        uint32_t at = device + kDevicePixelFloatConstants + 16 * c;
        s.glow_frame.constants += std::format(
            "c{} {:.4g} {:.4g} {:.4g} {:.4g}; ", c, guest::LoadFloat(base, at),
            guest::LoadFloat(base, at + 4), guest::LoadFloat(base, at + 8),
            guest::LoadFloat(base, at + 12));
      }
    }
    for (const ShaderTexture& texture : pixel->textures) {
      s.glow_frame.cross_fade_texture =
          regs.values[reg::kFetchConstants + 6 * texture.fetch_constant + 1] &
          0x1FFFF000u;
      break;
    }
  }
}

inline bool Passes::State::DrawWork::IndexBuffer() {
  // Index buffer: +0 bit 31 = 32-bit, bits 29-30 = endianness; +24 address.
  index_32bit = false;
  index_endian = 0;
  index_address = 0;
  if (!call.inline_vertices) {
    uint32_t index_buffer = DeviceWord(base, device, kDeviceIndexBuffer);
    if (!index_buffer) {
      s.stats.failed++;
      s.stats.failed_by[3]++;
      return false;
    }
    uint32_t index_word = ObjectWord(base, index_buffer, 0);
    index_32bit = index_word >> 31;
    index_endian = (index_word >> 29) & 3;
    index_address = GpuPhysicalAddress(ObjectWord(base, index_buffer, 24)) +
                    start_index * (index_32bit ? 4 : 2);
  }
  return true;
}

// The viewport and scissor; false when nothing is visible.
inline bool Passes::State::DrawWork::Visible() {
  depth_control = DrawDepthControl(regs);
  viewport_info = DrawViewport(regs);
  // The window scissor registers aren't in the shadow's flushed blocks, so
  // read the library's copy: enabled by render state 200 (device +11600),
  // rectangle (left, top, right, bottom) at +12416 from SetScissorRect.
  scissor = {{0, 0}, {guest_extent.width, guest_extent.height}};
  if (DeviceWord(base, device, kDeviceScissorEnable)) {
    int32_t left = int32_t(DeviceWord(base, device, kDeviceScissorRect));
    int32_t top = int32_t(DeviceWord(base, device, kDeviceScissorRect + 4));
    int32_t right = int32_t(DeviceWord(base, device, kDeviceScissorRect + 8));
    int32_t bottom = int32_t(DeviceWord(base, device, kDeviceScissorRect + 12));
    scissor.offset[0] = uint32_t(std::max(left, 0));
    scissor.offset[1] = uint32_t(std::max(top, 0));
    scissor.extent[0] = uint32_t(std::max(right - int32_t(scissor.offset[0]), 0));
    scissor.extent[1] = uint32_t(std::max(bottom - int32_t(scissor.offset[1]), 0));
  }
  scissor_right = std::min(scissor.offset[0] + scissor.extent[0], guest_extent.width);
  scissor_bottom = std::min(scissor.offset[1] + scissor.extent[1], guest_extent.height);
  if (!viewport_info.xy_extent[0] || !viewport_info.xy_extent[1] ||
      scissor.offset[0] >= scissor_right || scissor.offset[1] >= scissor_bottom) {
    s.stats.invisible++;
    if (!s.stats.invisible_sample[0]) {  // one example per log line
      s.stats.invisible_sample = {viewport_info.xy_offset[0], viewport_info.xy_offset[1],
                                  viewport_info.xy_extent[0], viewport_info.xy_extent[1],
                                  scissor.offset[0], scissor.offset[1], scissor.extent[0],
                                  scissor.extent[1]};
      s.stats.invisible_sample[0] |= 0x80000000u;  // mark as set
    }
    return false;  // nothing visible
  }
  return true;
}

// The vertices the draw reads (with the mirror copied per draw).
inline void Passes::State::DrawWork::VertexRange() {
  max_vertex = 0;
  min_vertex = UINT32_MAX;
  s.draw_index_newest = State::kNewestUnknown;
  if (call.inline_vertices) {
    min_vertex = 0;
    max_vertex = call.vertex_count - 1;
  }
  mirror_per_draw = s.MirrorPerDraw();
  if (!call.inline_vertices && index_count && mirror_per_draw) {
    bool skip_restart = primitive.strip && regs.Get<guest_gpu::ScanModeControl>().multi_prim_ib_ena;
    auto [low, high] = s.DrawIndexRange(base, index_address, index_count, index_32bit,
                                        index_endian, skip_restart);
    if (s.log_index_ranges) {
      s.CountIndexRange(index_address, index_count, index_32bit, index_endian, skip_restart, low,
                        high);
    }
    if (low <= high) {
      // Base vertex added to the extremes keeps their order unless the sum
      // wraps (a negative base vertex); then each index is taken again.
      int64_t low_sum = int64_t(int32_t(low)) + base_vertex;
      int64_t high_sum = int64_t(int32_t(high)) + base_vertex;
      if (low_sum >= 0 && high_sum <= INT32_MAX && int32_t(low) >= 0 && int32_t(high) >= 0) {
        min_vertex = uint32_t(low_sum);
        max_vertex = uint32_t(high_sum);
      } else {
        for (uint32_t i = 0; i < index_count; i++) {
          auto [index, unused] = IndexRange(PhysicalHostAddress(base, index_address) +
                                                (index_32bit ? 4 : 2) * i,
                                            1, index_32bit, index_endian, skip_restart);
          if (index == UINT32_MAX && !unused) {
            continue;  // the restart index
          }
          max_vertex = std::max(max_vertex, uint32_t(int32_t(index) + base_vertex));
          min_vertex = std::min(min_vertex, uint32_t(int32_t(index) + base_vertex));
        }
      }
    }
  }
}

inline void Passes::State::DrawWork::SystemConstants() {
  // System constants, for what these draws use.
  system = {};
  uint32_t flags = 0;
  auto vte = regs.Get<guest_gpu::ViewportTransformControl>();
  if (vte.vtx_xy_fmt) {
    flags |= kShaderFlagXYDividedByW;
  }
  if (vte.vtx_z_fmt) {
    flags |= kShaderFlagZDividedByW;
  }
  if (vte.vtx_w0_fmt) {
    flags |= kShaderFlagWNotReciprocal;
  }
  if (primitive.polygonal) {
    flags |= kShaderFlagPrimitivePolygonal;
  } else if (type == 2 || type == 3) {
    flags |= kShaderFlagPrimitiveLine;
  }
  auto color_control = regs.Get<guest_gpu::ColorControl>();
  uint32_t alpha_function = color_control.alpha_test_enable ? uint32_t(color_control.alpha_func)
                                                            : 7;  // always
  flags |= alpha_function << kShaderFlagAlphaPassIfLessShift;
  system.flags = flags;
  system.vertex_index_endian = guest_gpu::Endian(index_endian);
  system.vertex_base_index = base_vertex;
  system.vertex_index_min = regs.values[reg::kMinVertexIndex];
  system.vertex_index_max = regs.values[reg::kMaxVertexIndex];
  if (system.vertex_index_max <= system.vertex_index_min || call.inline_vertices) {
    system.vertex_index_min = 0;
    system.vertex_index_max = guest_gpu::kVertexIndexMask;
  }
  // Indices the clamp changes (the registers may be another draw's).
  if (index_count && (max_vertex > system.vertex_index_max ||
                      min_vertex < system.vertex_index_min)) {
    s.stats.clamped_draws++;
    if (!s.stats.clamped_sample[1]) {
      s.stats.clamped_sample = {min_vertex, max_vertex, system.vertex_index_min,
                                system.vertex_index_max};
    }
  }
  if (s.no_index_clamp) {
    system.vertex_index_min = 0;
    system.vertex_index_max = guest_gpu::kVertexIndexMask;
  }
  for (uint32_t i = 0; i < 3; i++) {
    system.ndc_scale[i] = viewport_info.ndc_scale[i];
    system.ndc_offset[i] = viewport_info.ndc_offset[i];
  }
  // DLSS's jitter: the race view's draws up to the upscaler (its depth-only
  // draws too), moved by this frame's sub-pixel offset. Host clip space has
  // y down (Vulkan's; D3D12's is flipped to match).
  if (s.jittered && !s.upscaled &&
      (color ? s.IsUpscaledSurface(color->surface) : depth && s.IsUpscaledSurface(depth->surface)) &&
      ((color ? !IsMainViewSurface(color->surface) : !IsMainViewSurface(depth->surface)) ||
       s.main_view_resolves < State::kXeGtaoRaceResolve)) {
    // In the target's pixels: NDC spans the host viewport (the guest's
    // viewport extent, which may be wider than the view, at the target's
    // scale; as the viewport below).
    const Scale2 scale = (color ? color : depth)->scale;
    const float width = float(viewport_info.xy_extent[0]) * scale.x;
    const float height = float(viewport_info.xy_extent[1]) * scale.y;
    if (width > 0.0f && height > 0.0f) {
      system.ndc_offset[0] += 2.0f * s.jitter[0] / width;
      system.ndc_offset[1] += 2.0f * s.jitter[1] / height;
    }
  }
  system.alpha_test_reference = regs.GetFloat(reg::kAlphaReference);
  // Each sampled texture's post-swizzle signs, a byte per fetch constant.
  for (const TranslatedShader* shader : {vertex, pixel}) {
    if (!shader) {
      continue;
    }
    for (const ShaderTexture& texture : shader->textures) {
      uint32_t index = texture.fetch_constant;
      uint8_t signs = TextureCache::SwizzledSigns(
          &regs.values[reg::kFetchConstants + 6 * index]);
      system.texture_swizzled_signs[index >> 2] |= uint32_t(signs) << (8 * (index & 3));
    }
  }
  for (uint32_t i = 0; i < 4; i++) {
    auto info = regs.Get<guest_gpu::ColorInfo>(guest_gpu::ColorInfo::kTargetRegisters[i]);
    int32_t bias = info.color_exp_bias;
    uint32_t scale_bits = uint32_t(0x3F800000 + (bias << 23));
    std::memcpy(&system.color_exp_bias[i], &scale_bits, 4);
  }
}

inline void Passes::State::DrawWork::AoFlags() {
  // --ao no-AO draws: those sampling the rear-view mirror's resolved
  // view, and opaque draws without the depth test (the sky). kXeFlagSbxNoAo,
  // bit 30 of the flags, past the layout's (ShaderFlags); see docs/renderer.md.
  static_assert(kShaderFlagFirstFree <= 30);
  no_ao = false;
  if (s.mirror_texture && pixel) {
    for (const ShaderTexture& texture : pixel->textures) {
      const uint32_t word =
          regs.values[reg::kFetchConstants + 6 * texture.fetch_constant + 1];
      if (GpuPhysicalAddress(word & 0xFFFFF000u) == s.mirror_texture) {
        no_ao = true;
        break;
      }
    }
  }
  {
    // RB_DEPTHCONTROL (0x2200) bit 1: the depth test; RB_BLENDCONTROL0
    // (0x2201) as ONE, ZERO, ADD for color and alpha: opaque.
    const bool depth_tested = (regs.values[0x2200] & 2) != 0;
    const bool opaque = (regs.values[0x2201] & 0x1FFF1FFF) == 0x00010001;
    no_ao = no_ao || (!depth_tested && opaque);
  }
  if (no_ao) {
    system.flags |= 1u << 30;
  }
}

// Effects (TOC 71's TSPEFFECT textures: tire smoke, backfire, particles)
// write the light target (XE_LIGHT) so the AO doesn't darken them; not in
// the normals target or the dithered depth copy. Asked only for draws into a
// view with view targets (ViewTargetKey).
bool Passes::State::DrawWork::SamplesEffect() const {
  if (pixel) {
    for (const ShaderTexture& texture : pixel->textures) {
      const uint32_t word =
          regs.values[reg::kFetchConstants + 6 * texture.fetch_constant + 1];
      if (replaced::IsEffectPage(GpuPhysicalAddress(word & 0xFFFFF000u) >> 12)) {
        return true;
      }
    }
  }
  return false;
}

inline void Passes::State::DrawWork::CourseFog() {
  // A ported course's fog, in fields no port reads otherwise; only the
  // course's shaders do (materials/course_fog.glsl). What's added to the
  // picture or subtracted from it (destination ONE) fades to nothing.
  if (const uint64_t fog = g_course_fog.load(std::memory_order_acquire); fog != 0) {
    const bool onto = ((regs.values[0x2201] >> 8) & 0x1F) == 1;
    const uint32_t color_bits = onto ? 0 : uint32_t(fog >> 40);
    const float start = float((fog >> 28) & 0xFFF);
    const float scale = 1.0f / (float((fog >> 14) & 0x3FFF) - start);
    const float hide = float(fog & 0x3FFF);
    system.point_constant_diameter[0] = float((color_bits >> 16) & 0xFF) / 255.0f;
    system.point_constant_diameter[1] = float((color_bits >> 8) & 0xFF) / 255.0f;
    system.point_screen_diameter_to_ndc_radius[0] = float(color_bits & 0xFF) / 255.0f;
    system.point_screen_diameter_to_ndc_radius[1] = start;
    std::memcpy(&system.textures_resolution_scaled, &scale, sizeof(scale));
    std::memcpy(&system.alpha_to_mask, &hide, sizeof(hide));
  }
}

inline void Passes::State::DrawWork::SpriteMode() {
  // The 2D sprite shaders' mode (sbx_sprite_mode) in the otherwise unused
  // point_vertex_diameter_min; its glow in point_vertex_diameter_max. 1 menu
  // texture filtering, 2 SDF font sheet, 3 UI library SDF (takes precedence
  // over 1); 4 a camera cut for the eye adaptation; 5 the final color without
  // its clamps (--tone_mapping). Only the ports read it. See docs/shaders.md.
  constexpr uint64_t kSpriteTexturedColored = 0x9567C79307ACC6F5ull;  // k82001070_ps_3_0
  constexpr uint64_t kSpriteTextured = 0x800BAA981E59B832ull;         // k820012E8_ps_3_0
  // The font's four shaders, one per channel of its sheet.
  constexpr uint64_t kFontChannels[4] = {0x958E44CCD28B2BE7ull, 0xCA0FB1474BA9BB09ull,
                                         0x95CDB2FE143FD9E7ull, 0xE2CEF62EAE21A6ABull};
  uint32_t sprite_mode = 0;
  const bool textured_sprite =
      pixel && (pixel->port_hash == kSpriteTexturedColored || pixel->port_hash == kSpriteTextured);
  uint64_t ui_sdf = 0;
  if (textured_sprite && !pixel->textures.empty()) {
    ui_sdf = s.textures.DistanceField(
        base, &regs.values[reg::kFetchConstants +
                           6 * pixel->textures[0].fetch_constant]);
  }
  if (ui_sdf != 0) {
    sprite_mode = uint32_t(ui_sdf);
    const uint32_t glow = uint32_t(ui_sdf >> 32);
    std::memcpy(&system.point_vertex_diameter_max, &glow, sizeof(uint32_t));
  } else if (textured_sprite && s.menu_texture_filtering) {
    sprite_mode = 1;
  } else if (pixel && !pixel->textures.empty() &&
             std::find(std::begin(kFontChannels), std::end(kFontChannels), pixel->port_hash) !=
                 std::end(kFontChannels)) {
    const uint32_t word = regs.values[reg::kFetchConstants +
                                      6 * pixel->textures[0].fetch_constant + 1];
    if (const uint64_t font = DistanceFieldFont(GpuPhysicalAddress(word & 0xFFFFF000u))) {
      const uint32_t spread = uint32_t(font >> 32) & 0xFFF;           // 1/16 pixels
      const uint32_t glow_radius = uint32_t(font) & 0xFFF;            // 1/16 pixels
      const uint32_t glow_strength = (uint32_t(font) >> 16) & 0xFF;   // 1/255
      sprite_mode = 2 | (spread * 16) << 8;
      const uint32_t glow = glow_strength == 0 ? 0 : glow_strength | (glow_radius * 16) << 8;
      std::memcpy(&system.point_vertex_diameter_max, &glow, sizeof(uint32_t));
    }
  }
  // The eye adaptation (adapted_luminance.frag, not a sprite shader) starts
  // from this frame's luminance on a camera cut: mode 4.
  constexpr uint64_t kAdaptedLuminance = 0x89DB3429AA053B0Eull;  // 00000034
  if (pixel && pixel->port_hash == kAdaptedLuminance && s.CameraCutFrame()) {
    sprite_mode = 4;
  }
  // The final color into the main view with --tone_mapping: no clamps
  // (final_color.frag), mode 5.
  if (pixel && pixel->port_hash == kFinalColorShader && s.tone_mapping && color &&
      IsMainViewSurface(color->surface)) {
    sprite_mode = 5;
  }
  if (sprite_mode != 0) {
    std::memcpy(&system.point_vertex_diameter_min, &sprite_mode, sizeof(uint32_t));
  }
}

inline bool Passes::State::DrawWork::PlaceConstants() {
  // Constants into this frame's ring: system, vertex float, pixel float,
  // bool/loop, fetch. A block equal to the last one written reuses it.
  static_assert(sizeof(system) <= kFloatConstantsRange);
  if (!s.ReserveDrawConstants() ||
      !s.PlaceConstants(0, &system, sizeof(system), sizeof(system), offsets[0])) {
    s.stats.failed++;
    s.stats.failed_by[4]++;
    return false;
  }
  if (!PlaceFloatConstants()) {
    return false;
  }
  // log_constant_changes: whether the fetch block changed in constants the shaders read.
  fetch = &regs.values[reg::kFetchConstants];
  if (s.log_constant_changes && s.last_constants.valid[4] &&
      s.last_constants.sizes[4] == kFetchConstantsRange) {
    CountFetchChanges();
  }
  if (!s.PlaceConstants(3, &regs.values[reg::kBoolConstants],
                        kBoolLoopConstantsRange, kBoolLoopConstantsRange, offsets[3]) ||
      !s.PlaceConstants(4, fetch, kFetchConstantsRange, kFetchConstantsRange, offsets[4])) {
    s.stats.failed++;
    s.stats.failed_by[4]++;
    return false;
  }
  s.stats.constants_draws++;
  return true;
}

// The vertex and pixel float constants the shaders read.
inline bool Passes::State::DrawWork::PlaceFloatConstants() {
  for (uint32_t stage = 0; stage < 2; stage++) {
    const TranslatedShader* shader = stage == 0 ? vertex : pixel;
    uint32_t source = device + (stage == 0 ? kDeviceVertexFloatConstants
                                           : kDevicePixelFloatConstants);
    // Only the registers the shader reads, packed, copied run by run (bit by
    // bit was ~14% of the render thread, mostly mispredicted branches).
    uint32_t* copy = reinterpret_cast<uint32_t*>(s.last_constants.bytes[1 + stage]);
    bool same = s.last_constants.valid[1 + stage];
    uint32_t packed = 0;
    for (uint32_t w = 0; shader && w < 4; w++) {
      uint64_t bits = shader->float_constants[w];
      while (bits) {
        uint32_t first = std::countr_zero(bits);
        uint32_t count = std::countr_one(bits >> first);
        bits = count == 64 ? 0 : bits & ~(((uint64_t(1) << count) - 1) << first);
        bool changed = false;
        if (s.kept_constants[stage]) {
          // Tick replay: the kept draw's, moved to this frame's point.
          if (packed + count <= s.kept_constant_count[stage]) {
            std::memcpy(copy + 4 * packed, s.kept_constants[stage] + 4 * packed, 16 * count);
          }
          changed = true;
        } else {
          if (!device_api::CopyFloatConstants(stage == 0 ? device_api::Stage::kVertex
                                                         : device_api::Stage::kPixel,
                                              64 * w + first, count, copy + 4 * packed,
                                              changed)) {
            changed = guest::CopyU32s(base, source + 16 * (64 * w + first), copy + 4 * packed,
                                      4 * count);
          }
          if (s.light_lag.active &&
              FixLightLag(s.light_lag, stage, 64 * w + first, count, copy + 4 * packed)) {
            changed = true;
          }
        }
        if (changed) {
          same = false;
        }
        packed += count;
      }
    }
    if (!s.PlaceConstants(1 + stage, copy, 16 * packed, kFloatConstantsRange,
                          offsets[1 + stage], true, same)) {
      s.stats.failed++;
      s.stats.failed_by[4]++;
      return false;
    }
  }
  return true;
}

// log_constant_changes: whether the fetch block changed in constants the shaders read.
inline void Passes::State::DrawWork::CountFetchChanges() {
  const uint32_t* last = reinterpret_cast<const uint32_t*>(s.last_constants.bytes[4]);
  if (std::memcmp(last, fetch, kFetchConstantsRange)) {
    s.stats.fetch_changed++;
    bool texture_differs = false, vertex_differs = false, vertex_address_only = true;
    for (const TranslatedShader* shader : {vertex, pixel}) {
      if (!shader) {
        continue;
      }
      for (const ShaderTexture& texture : shader->textures) {
        uint32_t i = 6 * texture.fetch_constant;
        texture_differs |= !!std::memcmp(last + i, fetch + i, 24);
      }
      for (const ShaderSampler& sampler : shader->samplers) {
        uint32_t i = 6 * sampler.fetch_constant;
        texture_differs |= !!std::memcmp(last + i, fetch + i, 24);
      }
    }
    for (uint32_t k = 0; vertex && k < 96; k++) {
      if (!(vertex->vertex_fetch_constants[k >> 5] & (1u << (k & 31)))) {
        continue;
      }
      if (last[2 * k + 1] != fetch[2 * k + 1]) {
        vertex_differs = true;
        vertex_address_only = false;
      } else if (last[2 * k] != fetch[2 * k]) {
        vertex_differs = true;
      }
    }
    s.stats.fetch_changed_texture += texture_differs;
    s.stats.fetch_changed_vertex += vertex_differs;
    s.stats.fetch_changed_vertex_address += vertex_differs && vertex_address_only;
    s.stats.fetch_changed_unread += !texture_differs && !vertex_differs;
  }
}

inline bool Passes::State::DrawWork::TextureSets() {
  vertex_layout = s.GetTextureLayout(vertex, gpu::kStageVertex);
  pixel_layout = s.GetTextureLayout(pixel, gpu::kStagePixel);
  if (!vertex_layout || !pixel_layout) {
    s.stats.failed++;
    s.stats.failed_by[5]++;
    return false;
  }
  if (s.log_texture_bindings) {
    s.CountDrawBindings(vertex, pixel);
  }
  vertex_textures = s.GetTextureSet(base, vertex, vertex_layout, 0);
  pixel_textures = s.GetTextureSet(base, pixel, pixel_layout, 1);
  if (!vertex_textures || !pixel_textures) {
    s.stats.failed++;
    s.stats.failed_by[6]++;
    return false;
  }
  return true;
}

// The pipeline key from the draw state.
inline void Passes::State::DrawWork::StateKey() {
  std::memset(&key, 0, sizeof(key));
  key.vertex = s.GetModule(vertex);
  key.pixel = s.GetModule(pixel);
  key.layout = s.GetPipelineLayout(vertex_layout, pixel_layout);
  key.topology = primitive.topology;
  auto mode = regs.Get<guest_gpu::ScanModeControl>();
  key.primitive_restart = (primitive.strip && mode.multi_prim_ib_ena) || rectangle_list;
  key.cull_mode = (mode.cull_front ? uint32_t(gpu::CullMode::kFront) : 0) |
                  (mode.cull_back ? uint32_t(gpu::CullMode::kBack) : 0);
  key.front_clockwise = mode.face != 0;
  if (depth) {
    key.z_enable = depth_control.z_enable;
    key.z_write = depth_control.z_write_enable;
    key.z_func = gpu::CompareOp(depth_control.zfunc);
  }
  key.color_format = color ? color->format : gpu::Format::kUndefined;
  key.depth = depth != nullptr;
  key.samples = color ? color->samples : depth->samples;
  auto blend = regs.Get<guest_gpu::BlendControl>(guest_gpu::BlendControl::kTargetRegisters[0]);
  key.src_color = BlendFactor(uint32_t(blend.color_srcblend));
  key.dst_color = BlendFactor(uint32_t(blend.color_destblend));
  key.color_op = BlendOp(uint32_t(blend.color_comb_fcn));
  key.src_alpha = BlendFactor(uint32_t(blend.alpha_srcblend));
  key.dst_alpha = BlendFactor(uint32_t(blend.alpha_destblend));
  key.alpha_op = BlendOp(uint32_t(blend.alpha_comb_fcn));
  key.blend_enable =
      !(key.src_color == gpu::BlendFactor::kOne && key.dst_color == gpu::BlendFactor::kZero &&
        key.color_op == gpu::BlendOp::kAdd && key.src_alpha == gpu::BlendFactor::kOne &&
        key.dst_alpha == gpu::BlendFactor::kZero && key.alpha_op == gpu::BlendOp::kAdd);
  // Normalized: nothing without a pixel shader, for a target it doesn't
  // write, or in depth-only EDRAM mode. The raw mask wrote undefined
  // fragment output: rainbow buildings from draws without a pixel shader.
  key.write_mask =
      DrawColorMask(regs, pixel ? pixel->writes_color_targets : 0) & 0xF;
}

inline void Passes::State::DrawWork::ViewTargetKey() {
  // View targets (attached by BeginRendering). Normals: every depth-writing
  // draw of a shader that writes one, except glass, additive draws and the
  // smooth-alpha solids (their own copy, below). Light: every shader that
  // writes it; XE_LIGHT for draws that only add light. See
  // docs/renderer.md.
  // Smooth-alpha solids (blended, non-additive model draws) write the
  // normals target from a copy drawn first, color and depth off, with a
  // dithered alpha test (kXeFlagSbxDitheredAlpha). Not course decals,
  // depth-biased or equal-tested draws, or glass.
  depth_copy = false;
  copy_key = {};
  normals = s.NormalsFor(color);
  if (normals) {
    const State::ShaderInfo* info = pixel ? &s.InfoOf(*pixel) : nullptr;
    const bool adds = key.blend_enable && key.dst_color == gpu::BlendFactor::kOne &&
                      key.color_op == gpu::BlendOp::kAdd;
    const bool effect = SamplesEffect();
    const State::XeGtao& x = s.xegtaos[s.ViewOf(*color)];
    key.normals = 1;
    const bool glass =
        info && (info->family == State::kModelGlass ||
                 (info->family == State::kModelLitGlassWhenBlended && key.blend_enable));
    depth_copy = !glass && !effect && !no_ao && x.alpha_depth && info &&
                 (info->family == State::kModelLit || info->family == State::kModelUnlit) &&
                 info->writes_normal && key.blend_enable && !adds && key.write_mask != 0 &&
                 key.z_enable && key.z_func != gpu::CompareOp::kEqual;
    // Opaque equal-tested draws count too: a second pass over depth that
    // may have come from a draw without a pixel shader.
    const bool sets_depth =
        key.z_enable &&
        (key.z_write || (key.z_func == gpu::CompareOp::kEqual && !key.blend_enable));
    key.normals_mask = info && info->writes_normal && (sets_depth || no_ao) && !adds && !glass &&
                               !effect &&
                               !depth_copy
                           ? 0xF
                           : 0;
    key.light_mask = info && info->writes_light ? key.write_mask : 0;
    key.light = x.light && key.light_mask != 0 &&
                (adds || effect || info->family == State::kModelUnlit);
  }
}

inline bool Passes::State::DrawWork::Pipelines() {
  if (!key.vertex || (pixel && !key.pixel) || !key.layout) {
    s.stats.failed++;
    return false;
  }
  // An alpha test that always passes (compare "always", not dithered):
  // the shader's discard is specialized out, so the GPU keeps early depth.
  // Not the normals copy (DepthCopyKey clears it: it's dithered).
  if (pixel && pixel->alpha_test_constant && s.skip_always_alpha_test &&
      ((system.flags >> kShaderFlagAlphaPassIfLessShift) & 7u) == 7u &&
      !(system.flags & (1u << 31))) {
    key.light |= kKeyNoAlphaTest;
  }
  if (depth_copy) {
    DepthCopyKey();
  }
  bool made = false;
  // Draws in a row mostly share a pipeline: the last one's key first.
  if (s.last_pipeline && !std::memcmp(&key, &s.last_pipeline_key, sizeof(key))) {
    pipeline = s.last_pipeline;
  } else {
    pipeline = s.GetPipeline(key, &made);
    if (pipeline) {
      s.last_pipeline_key = key;
      s.last_pipeline = pipeline;
    }
  }
  copy_pipeline = depth_copy ? s.GetPipeline(copy_key) : nullptr;
  if (made && vertex_ucode) {
    RecordPipeline();
  }
  if (s.watch_draws && main_view_draw &&
      (!s.watch_pixel_shader || (pixel && pixel->hash == s.watch_pixel_shader))) {
    s.WatchDraw(vertex, pixel, index_address, primitive_count, key,
                reinterpret_cast<const uint32_t*>(s.constant_block().mapped + offsets[0]),
                reinterpret_cast<const uint32_t*>(s.constant_block().mapped + offsets[1]),
                reinterpret_cast<const uint32_t*>(s.constant_block().mapped + offsets[2]),
                &regs.values[reg::kBoolConstants],
                &regs.values[reg::kFetchConstants]);
  }
  if (!pipeline) {
    s.stats.failed++;
    return false;
  }
  return true;
}

// The smooth-alpha solids' normals-only copy (ViewTargetKey).
inline void Passes::State::DrawWork::DepthCopyKey() {
  copy_key = key;
  copy_key.blend_enable = 0;
  copy_key.src_color = copy_key.src_alpha = gpu::BlendFactor::kOne;
  copy_key.dst_color = copy_key.dst_alpha = gpu::BlendFactor::kZero;
  copy_key.color_op = copy_key.alpha_op = gpu::BlendOp::kAdd;
  copy_key.write_mask = 0;
  copy_key.normals_mask = 0xF;
  copy_key.light_mask = 0;
  copy_key.light = 0;
  copy_key.z_write = 0;
  // Drawn before the draw itself, so it must pass at equal depth.
  if (copy_key.z_func == gpu::CompareOp::kLess) {
    copy_key.z_func = gpu::CompareOp::kLessOrEqual;
  } else if (copy_key.z_func == gpu::CompareOp::kGreater) {
    copy_key.z_func = gpu::CompareOp::kGreaterOrEqual;
  }
}

inline void Passes::State::DrawWork::RecordPipeline() {
  const ShaderCache::Interface& interface = lookup.interface;
  // Kept for the next session's warm-up.
  PipelineRecord record;
  record.vertex_hash = lookup.vertex_hash;
  record.vertex_num_reg = program_control & 0x3F;
  record.pixel_hash = pixel ? lookup.pixel_hash : 0;
  record.pixel_num_reg = (program_control >> 8) & 0x3F;
  record.interpolator_mask = interface.interpolator_mask;
  record.param_gen_interpolator = interface.param_gen_interpolator;
  record.param_gen_point = interface.param_gen_point;
  record.rectangle_list = interface.rectangle_list;
  record.state = PipelineStateWords(key);
  s.pipeline_list.Add(record, vertex_ucode, vertex_size, pixel ? pixel_ucode : nullptr,
                      pixel ? pixel_size : 0);
}

inline void Passes::State::DrawWork::MirrorBuffers() {
  // Indices and vertex buffers into the mirror (inline vertices are there
  // already). Vertex fetch constant: word 0 address (low 2 bits the type),
  // word 1 bits 2-25 the size in words.
  if (!call.inline_vertices && mirror_per_draw) {
    s.Mirror(base, index_address, index_count * (index_32bit ? 4 : 2), true,
             s.draw_index_newest);
  }
  // A vertex buffer is copied up to the highest vertex used, even past its
  // fetch constant's size, as the GPU reads whatever is there.
  for (uint32_t k = 0; k < 96 && !call.inline_vertices && mirror_per_draw; k++) {
    if (!(vertex->vertex_fetch_constants[k >> 5] & (1u << (k & 31)))) {
      continue;
    }
    uint32_t word0 = regs.values[reg::kFetchConstants + 2 * k];
    uint32_t word1 = regs.values[reg::kFetchConstants + 2 * k + 1];
    uint32_t size = ((word1 >> 2) & 0xFFFFFFu) * 4;
    for (const auto& [fetch_constant, stride_words] : vertex->vertex_strides) {
      uint64_t needed = (uint64_t(max_vertex) + 1) * stride_words * 4;
      if (fetch_constant == k && needed > size && needed < (64u << 20)) {
        s.stats.vertex_overruns++;
        if (!s.stats.vertex_overrun_sample[1]) {
          s.stats.vertex_overrun_sample = {word0 & 0x1FFFFFFCu, size, uint32_t(needed),
                                           max_vertex, stride_words};
        }
        size = uint32_t(needed);
      }
    }
    if (s.check_mirror_frames) {
      uint64_t begin = UINT64_MAX, end = 0;
      for (const auto& [fetch_constant, stride_words] : vertex->vertex_strides) {
        if (fetch_constant == k && min_vertex <= max_vertex) {
          begin = std::min(begin, uint64_t(min_vertex) * stride_words * 4);
          end = std::max(end, (uint64_t(max_vertex) + 1) * stride_words * 4);
        }
      }
      if (begin >= end) {
        begin = 0;
        end = size;  // stride unknown: the whole buffer
      }
      end = std::min<uint64_t>(end, size);
      if (begin < end) {
        uint32_t address = (word0 & 0x1FFFFFFCu) + uint32_t(begin);
        uint32_t length = uint32_t(end - begin);
        if (s.used_mirrored.insert((uint64_t(address) << 32) | length).second) {
          s.used_vertex_bytes += length;
        }
      }
    }
    s.Mirror(base, word0 & 0x1FFFFFFCu, size, false);
  }
}

// The target bound and where the draw lands in it; false for a hidden HUD draw.
inline bool Passes::State::DrawWork::Place() {
  s.BeginRendering(commands, color, depth, normals);
  if (color && State::IsMainViewSurface(color->surface) &&
      color->format == gpu::Format::kR16G16B16A16Float) {
    s.main_view = color;
  }
  // Placed from guest pixels by the targets' scale (color and depth share
  // one), or in the frame's 16:9 box (DrawMapping); the NDC scale and offset
  // are ratios, unchanged.
  s.boxed = s.aspect < 1.0f && !Renderer_ReplayingInRace();
  const State::DrawShape shape = s.ShapeOf(call, vertex, pixel);
  // The debug camera's HUD off: the UI library's draws, and in races the
  // game's quads into the frame that don't cover it (the 3D view and fades
  // do).
  if (s.hide_hud && !shape.samples_wide &&
      (shape.ui_library ||
       (color && color->screen && color->samples == gpu::SampleCount::k1 &&
        call.inline_vertices && !shape.full_frame && Renderer_ReplayingInRace()))) {
    return false;
  }
  if (shape.ui_library && shape.full_frame && !shape.samples_wide) {
    s.screen_frame = true;
  }
  for (Target* drawn : {color, depth}) {
    if (drawn && shape.samples_wide) {
      drawn->wide_content = true;
    }
  }
  const State::Mapping mapping = s.DrawMapping(color ? *color : *depth, shape);
  viewport = {mapping.X(float(viewport_info.xy_offset[0])),
              mapping.Y(float(viewport_info.xy_offset[1])),
              float(viewport_info.xy_extent[0]) * mapping.scale.x,
              float(viewport_info.xy_extent[1]) * mapping.scale.y,
              viewport_info.z_min,
              viewport_info.z_max};
  uint32_t scissor_left = uint32_t(std::max(mapping.RoundX(int32_t(scissor.offset[0])), 0));
  uint32_t scissor_top = uint32_t(std::max(mapping.RoundY(int32_t(scissor.offset[1])), 0));
  uint32_t scissor_right_scaled = uint32_t(std::max(mapping.RoundX(int32_t(scissor_right)), 0));
  uint32_t scissor_bottom_scaled = uint32_t(std::max(mapping.RoundY(int32_t(scissor_bottom)), 0));
  draw_scale = std::max(mapping.scale.x, mapping.scale.y);
  scissor_rect = {
      {int32_t(scissor_left), int32_t(scissor_top)},
      {std::min(scissor_right_scaled, extent.width) - std::min(scissor_left, extent.width),
       std::min(scissor_bottom_scaled, extent.height) - std::min(scissor_top, extent.height)}};
  return true;
}

inline void Passes::State::DrawWork::DepthBias() {
  // Set for every pipeline (it's dynamic in all of them), used with depth.
  slope = 0.0f;
  constant = 0.0f;
  if (depth) {
    // The guest's depth is float24 (24_8_FLOAT) or unorm24, the slope in 1/16 pixels.
    DrawPolygonOffset(regs, primitive.polygonal, slope, constant);
    constant *= depth->surface.format == uint32_t(guest_gpu::DepthRenderTargetFormat::kD24S8)
                    ? guest_gpu::kPolygonOffsetFactorUnorm24
                    : guest_gpu::kPolygonOffsetFactorFloat24;
    // Scaled pixels are smaller, so the slope scales too.
    slope *= guest_gpu::kPolygonOffsetScaleSubpixelUnit * std::max(draw_scale, 1.0f);
    if (constant != 0.0f || slope != 0.0f) {
      s.stats.depth_biased++;
    }
    if (key.z_enable && key.z_func == gpu::CompareOp::kEqual) {
      s.stats.depth_equal++;
    }
  }
}

inline bool Passes::State::DrawWork::RecordedStateOf(State::RecordedState& now,
                                                     const float (&blend_constants)[4],
                                                     uint32_t& first_index) {
  // Indexed draws bind the mirror at offset 0 and start with firstIndex, so
  // consecutive draws share the binding (unless an address isn't a multiple
  // of the index size).
  now.valid = true;
  now.viewport = viewport;
  now.scissor = scissor_rect;
  now.bias[0] = constant;
  now.bias[1] = slope;
  std::memcpy(now.blend_constants, blend_constants, sizeof(blend_constants));
  now.pipeline = pipeline;
  now.layout = key.layout;
  std::memcpy(now.sets, sets, sizeof(sets));
  std::memcpy(now.offsets, offsets, sizeof(offsets));
  now.indexed = rectangle_list || quad_list || !call.inline_vertices;
  now.index_buffer = s.draw_mirror().drawn();
  now.index_type = rectangle_list || quad_list || index_32bit ? gpu::IndexType::kUint32
                                                              : gpu::IndexType::kUint16;
  uint32_t index_bytes = now.index_type == gpu::IndexType::kUint32 ? 4 : 2;
  uint64_t index_start = rectangle_list ? kRectangleIndices
                         : quad_list    ? kQuadIndices
                                        : index_address;
  // Triangle fans where the back end has none: a list in the mirror.
  fan_count = 0;
  if (primitive.topology == gpu::Topology::kTriangleFan &&
      !s.gpu_device->caps().triangle_fans) {
    fan_count = s.FanToList(base, call.inline_vertices, index_32bit, index_address, index_count,
                            key.primitive_restart, index_start, now.index_type);
    if (!fan_count) {
      s.stats.unsupported++;
      return false;
    }
    now.indexed = true;
    index_bytes = now.index_type == gpu::IndexType::kUint32 ? 4 : 2;
  }
  first_index = 0;
  if (s.skip_repeated_state && index_start % index_bytes == 0) {
    first_index = uint32_t(index_start / index_bytes);
  } else {
    now.index_offset = index_start;
  }
  return true;
}

// Which state calls repeat the last draw's (stats.state_repeated).
inline void Passes::State::DrawWork::CountRepeated(const State::RecordedState& now,
                                                   bool (&repeated)[9]) {
  const State::RecordedState& last = s.recorded;
  auto same = [](const auto& a, const auto& b) { return !std::memcmp(&a, &b, sizeof(a)); };
  bool both_indexed = last.valid && now.indexed && last.indexed;
  if (last.valid) {
    repeated[0] = same(last.viewport, now.viewport);
    repeated[1] = same(last.scissor, now.scissor);
    repeated[2] = same(last.bias, now.bias);
    repeated[3] = same(last.blend_constants, now.blend_constants);
    repeated[4] = last.pipeline == now.pipeline;
    repeated[5] = last.layout == now.layout && same(last.sets, now.sets);
    repeated[6] = both_indexed && last.index_buffer == now.index_buffer &&
                  last.index_offset == now.index_offset && last.index_type == now.index_type;
    repeated[7] = both_indexed && last.index_buffer == now.index_buffer &&
                  last.index_type == now.index_type;
    repeated[8] = repeated[5] && same(last.offsets, now.offsets);
    s.stats.state_compared++;
    for (int i = 0; i < 9; i++) {
      s.stats.state_repeated[i] += repeated[i];
    }
    if (s.log_constant_changes && repeated[5] && !repeated[8]) {
      s.stats.offsets_differ++;
      uint32_t differ = 0;
      for (int i = 0; i < 5; i++) {
        if (last.offsets[i] != now.offsets[i]) {
          s.stats.offset_differs[i]++;
          differ |= 1u << i;
        }
      }
      s.stats.only_fetch_offset_differs += differ == 1u << 4;
    }
  }
}

// The smooth-alpha solid's normals-only copy; true if drawn.
inline bool Passes::State::DrawWork::DrawNormalsCopy(const State::RecordedState& now,
                                                     const float (&blend_constants)[4],
                                                     uint32_t first_index) {
  // Dithered alpha test (kXeFlagSbxDitheredAlpha, bit 31, past the
  // layout's flags), moved each frame by the reference.
  static_assert(kShaderFlagFirstFree <= 31);
  ShaderSystemConstants copy_system = system;
  copy_system.flags |= 1u << 31;
  copy_system.alpha_test_reference = float(s.frame_serial % 64);
  uint32_t copy_offsets[5];
  std::copy(offsets, offsets + 5, copy_offsets);
  if (!s.PlaceConstants(0, &copy_system, sizeof(copy_system), sizeof(copy_system),
                        copy_offsets[0])) {
    return false;
  }
  commands->SetViewport(viewport);
  commands->SetScissor(scissor_rect);
  commands->SetDepthBias(constant, 0.0f, slope);
  commands->SetBlendConstants(blend_constants);
  commands->BindPipeline(copy_pipeline);
  commands->BindSets(gpu::BindPoint::kGraphics, key.layout, 0, {sets, 4}, {copy_offsets, 5});
  if (now.indexed) {
    commands->BindIndexBuffer(now.index_buffer, now.index_offset, now.index_type);
  }
  IssueDraw(first_index);
  s.recorded.valid = false;
  return true;
}

inline void Passes::State::DrawWork::IssueDraw(uint32_t first_index) {
  if (fan_count) {
    commands->DrawIndexed(fan_count, 1, first_index, 0, 0);
  } else if (rectangle_list) {
    commands->DrawIndexed(RectangleIndexCount(index_count / 3), 1, first_index, 0, 0);
  } else if (quad_list) {
    commands->DrawIndexed(index_count / 4 * 6, 1, first_index, 0, 0);
  } else if (call.inline_vertices) {
    commands->Draw(index_count, 1, 0, 0);
  } else {
    commands->DrawIndexed(index_count, 1, first_index, 0, 0);
  }
}

// The state calls and the draw (and the normals-only copy before it).
inline bool Passes::State::DrawWork::Submit() {
  // RB_BLEND_RED/GREEN/BLUE/ALPHA, for the constant blend factors.
  float blend_constants[4];
  std::memcpy(blend_constants, &regs.values[0x2105], sizeof(blend_constants));
  sets[0] = s.draw_mirror().set;
  sets[1] = s.constant_block().set;
  sets[2] = vertex_textures;
  sets[3] = pixel_textures;

  State::RecordedState now{};
  uint32_t first_index;
  if (!RecordedStateOf(now, blend_constants, first_index)) {
    return false;
  }

  // State calls that repeat what the command buffer already holds; with
  // skip_repeated_state they aren't recorded again.
  const State::RecordedState& last = s.recorded;
  bool repeated[9] = {};
  CountRepeated(now, repeated);
  bool skip = s.skip_repeated_state;
  // Smooth-alpha solids: the normals-only copy first (not for depth-biased decals).
  if (copy_pipeline && constant == 0.0f && slope == 0.0f &&
      DrawNormalsCopy(now, blend_constants, first_index)) {
    skip = false;
  }
  if (!(skip && repeated[0])) {
    commands->SetViewport(viewport);
  }
  if (!(skip && repeated[1])) {
    commands->SetScissor(scissor_rect);
  }
  if (!(skip && repeated[2])) {
    commands->SetDepthBias(constant, 0.0f, slope);
  }
  if (!(skip && repeated[3])) {
    commands->SetBlendConstants(blend_constants);
  }
  if (!(skip && repeated[4])) {
    commands->BindPipeline(pipeline);
  }
  if (!(skip && repeated[8])) {
    commands->BindSets(gpu::BindPoint::kGraphics, key.layout, 0, {sets, 4}, {offsets, 5});
  }
  if (now.indexed && !(skip && repeated[6])) {
    commands->BindIndexBuffer(now.index_buffer, now.index_offset, now.index_type);
  }
  IssueDraw(first_index);
  if (!now.indexed && last.valid) {
    // A draw without indices leaves the earlier binding in place.
    now.indexed = last.indexed;
    now.index_buffer = last.index_buffer;
    now.index_offset = last.index_offset;
    now.index_type = last.index_type;
  }
  s.recorded = now;
  s.stats.drawn++;
  return true;
}

// log_shader_ports.
inline void Passes::State::DrawWork::CountShaderPorts() {
  // At the cut the translator goes: a draw without a port is then skipped.
  for (const TranslatedShader* shader : {vertex, pixel}) {
    if (!shader) {
      continue;
    }
    const size_t at = shader == vertex ? 0 : 2;
    if (shader->port_hash) {
      s.stats.shader_ports[at]++;
    } else {
      s.stats.shader_ports[at + 1]++;
      s.stats.without_port[shader->hash]++;
    }
  }
}

inline void Passes::State::DrawWork::KeepDraw() {
  // Tick replay and --log_subtick: the draw as worked out, its float
  // constants by register. Its color target and textures, so a draw matches
  // the last tick's only when it draws the same thing to the same place.
  const uint32_t view = color ? uint32_t(s.ViewOf(*color)) : 0xFFu;
  auto pack = [](const Surface& surface) -> uint32_t {
    return (surface.pitch & 0x3FFF) | (surface.msaa & 3) << 14 | (surface.format & 0xF) << 16 |
           (surface.edram_base & 0xFFF) << 20;
  };
  uint32_t target = kKeptNoTarget;
  if (color && !color->depth) {
    target = pack(color->surface);
  }
  const uint32_t depth_target = depth ? pack(depth->surface) : kKeptNoTarget;
  const bool screen_target =
      target != kKeptNoTarget &&
      (view < kViewKinds || color->screen || IsMainViewSurface(color->surface));
  uint64_t textures = 0xCBF29CE484222325ull;
  if (pixel) {
    for (const ShaderTexture& texture : pixel->textures) {
      const uint32_t* words = fetch + 6 * texture.fetch_constant;
      for (uint32_t word : {texture.fetch_constant, words[1], words[2]}) {
        textures = (textures ^ word) * 0x100000001B3ull;
      }
    }
  }
  const std::array<uint64_t, 4>* vertex_mask = vertex ? &vertex->float_constants : nullptr;
  const std::array<uint64_t, 4>* pixel_mask = pixel ? &pixel->float_constants : nullptr;
  const float* vertex_values = reinterpret_cast<const float*>(s.last_constants.bytes[1]);
  const float* pixel_values = reinterpret_cast<const float*>(s.last_constants.bytes[2]);
  if (s.keeper.recording()) {
    s.keeper.OnDraw(view, target, depth_target, screen_target, textures,
                    vertex ? vertex->hash : 0, pixel ? pixel->hash : 0, call.type, index_count,
                    call.inline_vertices, vertex_mask, vertex_values, pixel_mask, pixel_values);
  }
  if (s.subtick_check.recording()) {
    s.subtick_check.OnDraw(view, target, textures, vertex ? vertex->hash : 0,
                           pixel ? pixel->hash : 0, call.type, index_count, vertex_mask,
                           vertex_values, pixel_mask, pixel_values);
  }
}

inline void Passes::State::DrawWork::NoteViews() {
  // The game's final color into the main view: its resolve after this one
  // takes the tone mapping and CAS (ApplyFinalPasses).
  if (pixel && pixel->port_hash == kFinalColorShader && color &&
      IsMainViewSurface(color->surface)) {
    s.final_color_target = color;
  }
  // The race and menu views' opaque model draws (matWVPVS in c0-c3), for
  // the object motion (motion vectors, made with the AO).
  if (vertex && color && key.z_enable && key.z_write && !call.inline_vertices && !fan_count &&
      !rectangle_list && !quad_list && (vertex->float_constants[0] & 0xF) == 0xF) {
    const State::ViewKind view = s.ViewOf(*color);
    if ((view == State::kRaceView || view == State::kMenuView) && s.MotionWanted(view)) {
      s.RecordObjectMotion(view, *vertex, fetch, index_address, index_32bit, index_count, key,
                           sets, offsets, viewport, scissor_rect, constant, slope);
    }
  }
}

inline void Passes::State::DrawWork::RecordIdDraw() {
  // The draw ID pass redraws indexed draws only, of the first 3D view drawn
  // this frame (the race's main view, or the garage's).
  bool id_draw = false;
  if ((s.record_draws || s.id_view > 0) && color && !call.inline_vertices) {
    if (!s.id_target) {
      const State::ViewKind view = s.ViewOf(*color);
      if (view == State::kRaceView || view == State::kMenuView) {
        const gpu::Extent2D drawn =
            view == State::kRaceView ? s.MainViewDrawn(*color) : color->extent;
        s.id_target = color;
        s.id_extent = {std::min({drawn.width, color->extent.width, s.shown_extent.width}),
                       std::min({drawn.height, color->extent.height, s.shown_extent.height})};
      }
    }
    id_draw = color == s.id_target;
  }
  if (id_draw) {
    IdDraw& id = s.id_draws.emplace_back();
    if (s.record_draws) {
      // Frame dump: the draw's number in frame.json.
      id.number = uint32_t(s.dump_frame.draws.size() - 1);
    } else {
      ShaderId(id);
    }
    id.vertex = key.vertex;
    id.layout = key.layout;
    std::copy(sets, sets + 4, id.sets);
    std::copy(offsets, offsets + 5, id.offsets);
    id.viewport = viewport;
    id.scissor = scissor_rect;
    id.index_offset = index_address;
    id.index_type = index_32bit ? gpu::IndexType::kUint32 : gpu::IndexType::kUint16;
    id.index_count = index_count;
    id.key = key;
    id.bias_constant = constant;
    id.bias_slope = slope;
  }
}

inline void Passes::State::DrawWork::ShaderId(IdDraw& id) {
  // --shader_id_view: an ID from the pixel shader's hash, the draw's, the
  // vertex shader's, or the material's name (0xFFFFFFFF is "no draw").
  const uint64_t pixel_hash = pixel ? pixel->hash : 0;
  const uint64_t vertex_hash = vertex ? vertex->hash : 0;
  auto fold = [](uint64_t h) { return uint32_t(h ^ (h >> 32)); };
  uint32_t number = s.id_view == 3 ? fold(vertex_hash) : fold(pixel_hash);
  if (s.id_view == 2) {
    number ^= (s.id_view_draw + 1) * 0x9E3779B9u;
  } else if (s.id_view == 4) {
    number = s.MaterialOf(base, pixel).second;
  }
  if (number == UINT32_MAX) {
    number = UINT32_MAX - 1;
  }
  s.id_view_draw++;
  id.number = number;
  auto [at, added] = s.id_legend_index.try_emplace(number, s.id_legend_frame.size());
  if (added) {
    Passes::ShaderIdEntry& entry = s.id_legend_frame.emplace_back();
    entry.id = number;
    Passes::ShaderIdColor(number, entry.color);
    entry.pixel_shader = pixel_hash;
    entry.vertex_shader = vertex_hash;
    if (s.id_view == 2 || s.id_view == 4) {
      const material_names::Material& material = s.MaterialOf(base, pixel).first;
      entry.material = material.name;
      entry.origin = material.origin;
    }
  }
  s.id_legend_frame[at->second].draws++;
}

void Passes::State::Draw(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                         const DrawCall& call) {
  DrawWork w(*this, commands, base, device, call);
  if (!w.Targets() || !w.Primitive() || !w.ShaderMicrocode() || !w.LookUpShaders() ||
      !w.Wanted()) {
    return;
  }
  if (record_draws) {
    w.DumpDraw();
  }
  w.WatchGlow();

  current_vertex_shader = w.vertex->hash;
  current_pixel_shader = w.pixel ? w.pixel->hash : 0;
  last_base = base;

  if (!w.IndexBuffer() || !w.Visible()) {
    return;
  }
  w.VertexRange();
  w.SystemConstants();
  w.AoFlags();
  w.CourseFog();
  w.SpriteMode();
  // F3's zones (frame_timings.h): one branch each while not shown.
  {
    timings::ZoneScope zone(timings::kConstants);
    if (!w.PlaceConstants()) {
      return;
    }
  }
  {
    timings::ZoneScope zone(timings::kTextures);
    if (!w.TextureSets()) {
      return;
    }
  }
  {
    timings::ZoneScope zone(timings::kPipelines);
    w.StateKey();
    w.ViewTargetKey();
    if (!w.Pipelines()) {
      return;
    }
  }
  w.MirrorBuffers();
  if (!w.Place()) {
    return;
  }
  w.DepthBias();
  {
    timings::ZoneScope zone(timings::kSubmit);
    if (!w.Submit()) {
      return;
    }
  }
  if (SBX_GET(log_shader_ports)) {
    w.CountShaderPorts();
  }
  if (keeper.recording() || subtick_check.recording()) {
    w.KeepDraw();
  }
  w.NoteViews();
  w.RecordIdDraw();
}

void Passes::AfterDraw(gpu::CommandList* commands, uint8_t* base, uint32_t id, uint32_t payload,
                       uint32_t arg1) {
  State& s = *state_;
  // Only indexed draws for now (command 18, 12 bytes an item).
  if (id != 18) {
    s.stats.unsupported += arg1;
    return;
  }
  timings::ZoneScope zone(timings::kDraws);
  uint32_t device = guest::LoadU32(base, kDevicePointer);
  s.ReadState(base, device);
  for (uint32_t i = 0; i < arg1; i++) {
    uint32_t item = payload + 12 * i;
    DrawCall call;
    call.type = guest::LoadU32(base, item);
    call.base_start = guest::LoadU32(base, item + 4);
    call.primitive_count = guest::LoadU32(base, item + 8);
    State::KeptEntry* entry = nullptr;
    size_t kept_draws = 0;
    if (s.kept_recording_on) {
      entry = &s.RecordKeptEntry(KeptEventKind::kDraw, base, device);
      entry->call = call;
      s.RecordKeptRegisters(*entry, base);
      kept_draws = s.keeper.recorded_draws();
      s.kept_shader_entry = int32_t(s.kept_recording.entries.size() - 1);
    }
    s.Draw(commands, base, device, call);
    s.kept_shader_entry = -1;
    if (entry && s.keeper.recorded_draws() > kept_draws) {
      entry->draw = int32_t(kept_draws);
    }
    if (s.glow_history.pending) {
      s.UpdateGlowHistory(commands, base);
    }
  }
}

uint32_t Passes::State::FanToList(uint8_t* base, bool inline_vertices, bool index_32bit,
                                  uint32_t index_address, uint32_t count, bool restart,
                                  uint64_t& start, gpu::IndexType& type) {
  // Inline vertices are numbered by the host; guest indices are copied as
  // they are (the shaders swap them).
  const uint32_t bytes = inline_vertices || index_32bit ? 4 : 2;
  const uint32_t slot = fan_slot_size();
  const uint32_t offset = (fan_offset + 15) & ~15u;
  if (count < 3 || offset + uint64_t(count - 2) * 3 * bytes > slot) {
    return 0;
  }
  const uint32_t address = kFanIndices + (mirror_by_tick ? frame * slot : 0) + offset;
  uint8_t* out = draw_mirror().mapped + address;
  // A frame between ticks reads the tick's copy (the guest may be rewriting
  // its indices for the next tick meanwhile).
  const uint8_t* in = inline_vertices ? nullptr
                      : drawing_kept  ? draw_mirror().mapped + index_address
                                      : PhysicalHostAddress(base, index_address);
  auto read = [&](uint32_t i) {
    uint32_t value = i;
    if (in) {
      value = 0;
      std::memcpy(&value, in + size_t(i) * bytes, bytes);
    }
    return value;
  };
  const uint32_t cut = bytes == 4 ? 0xFFFFFFFFu : 0xFFFFu;
  uint32_t written = 0;
  for (uint32_t first = 0; first < count;) {
    uint32_t end = first;
    while (end < count && !(restart && in && read(end) == cut)) {
      end++;
    }
    const uint32_t hub = read(first);
    for (uint32_t k = first + 1; k + 1 < end; k++) {
      for (uint32_t value : {hub, read(k), read(k + 1)}) {
        std::memcpy(out + size_t(written++) * bytes, &value, bytes);
      }
    }
    first = end + 1;
  }
  fan_offset = offset + written * bytes;
  draw_mirror().Written(address, uint64_t(written) * bytes);
  start = address;
  type = bytes == 4 ? gpu::IndexType::kUint32 : gpu::IndexType::kUint16;
  return written;
}

void Passes::InlineDraw(gpu::CommandList* commands, uint8_t* base, uint32_t type, uint32_t count,
                        uint32_t stride, uint32_t data) {
  State& s = *state_;
  timings::ZoneScope zone(timings::kDraws);
  uint32_t size = count * stride;
  uint32_t offset = (s.inline_offset + 15) & ~15u;
  if (!count || !stride || offset + size > s.inline_slot_size()) {
    s.stats.failed++;
    s.stats.failed_by[7]++;
    return;
  }
  s.inline_offset = offset + size;
  DrawCall call;
  call.type = type;
  call.inline_vertices = true;
  call.vertex_count = count;
  call.vertex_stride = stride;
  call.vertex_address =
      kInlineVertices + (s.mirror_by_tick ? s.frame * s.inline_slot_size() : 0) + offset;
  std::memcpy(s.draw_mirror().mapped + call.vertex_address, base + data, size);
  s.draw_mirror().Written(call.vertex_address, size);
  s.stats.mirrored_bytes += size;
  uint32_t device = guest::LoadU32(base, kDevicePointer);
  s.ReadState(base, device);
  // What BeginVertices wrote to the GPU instead of the shadow.
  uint32_t* fetch = &s.regs.values[reg::kFetchConstants];
  fetch[2 * (kInlineFetchConstant - 2)] = 1;
  fetch[2 * (kInlineFetchConstant - 2) + 1] = 0;
  fetch[2 * (kInlineFetchConstant - 1)] = 1;
  fetch[2 * (kInlineFetchConstant - 1) + 1] = 0;
  fetch[2 * kInlineFetchConstant] = call.vertex_address | 3;
  fetch[2 * kInlineFetchConstant + 1] =
      0x10000000u | ((size / 4) << 2) | uint32_t(guest_gpu::Endian::k8in32);
  s.regs.values[reg::kIndexOffset] = 0;
  State::KeptEntry* entry = nullptr;
  size_t kept_draws = 0;
  if (s.kept_recording_on) {
    entry = &s.RecordKeptEntry(KeptEventKind::kDraw, base, device);
    entry->call = call;
    entry->bytes_first = uint32_t(s.kept_recording.bytes.size());
    entry->bytes_count = size;
    s.kept_recording.bytes.insert(s.kept_recording.bytes.end(), base + data, base + data + size);
    s.RecordKeptRegisters(*entry, base);
    kept_draws = s.keeper.recorded_draws();
    s.kept_shader_entry = int32_t(s.kept_recording.entries.size() - 1);
  }
  s.Draw(commands, base, device, call);
  s.kept_shader_entry = -1;
  if (entry && s.keeper.recorded_draws() > kept_draws) {
    entry->draw = int32_t(kept_draws);
  }
  if (s.glow_history.pending) {
    s.UpdateGlowHistory(commands, base);
  }
  // Read them from the shadow again next time.
  static_assert((kInlineFetchConstant - 2) / 3 == kInlineFetchConstant / 3);
  MarkFetchConstantsDirty(1ull << (63 - kInlineFetchConstant / 3));
  MarkRegistersDirty(reg::kIndexOffset, 1ull << 63);
}

void Renderer_SetCourseFog(uint32_t color, float start, float end, float hide) {
  const uint64_t from = uint64_t(std::clamp(start, 0.0f, 4095.0f));
  const uint64_t to = uint64_t(std::clamp(end, 0.0f, 16383.0f));
  const uint64_t last = std::max(to, uint64_t(std::clamp(hide, 0.0f, 16383.0f)));
  g_course_fog.store(
      to > from ? uint64_t(color & 0xFFFFFF) << 40 | from << 28 | to << 14 | last : 0,
      std::memory_order_release);
}

void Renderer_SetDistanceFieldFont(uint32_t base_address, float spread, float glow_strength,
                                   float glow_radius) {
  if (base_address == 0) {
    return;
  }
  const uint64_t page = GpuPhysicalAddress(base_address & 0xFFFFF000u) >> 12;
  auto sixteenths = [](float pixels) {
    return uint64_t(std::clamp(pixels, 0.0f, 255.0f) * 16.0f + 0.5f) & 0xFFF;
  };
  const uint64_t strength =
      glow_radius > 0.0f ? uint64_t(std::clamp(glow_strength, 0.0f, 1.0f) * 255.0f + 0.5f) : 0;
  const uint64_t value = page << 47 | sixteenths(spread) << 32 | strength << 16 |
                         (strength ? sixteenths(glow_radius) : 0);
  // The sheet's entry if it has one, else an empty one, else the oldest.
  int slot = -1;
  for (int i = 0; i < kDistanceFieldFonts && slot < 0; i++) {
    const uint64_t current = g_distance_field_fonts[i].load(std::memory_order_acquire);
    if (current != 0 && (current >> 47) == page) {
      slot = i;
    }
  }
  for (int i = 0; i < kDistanceFieldFonts && slot < 0; i++) {
    if (g_distance_field_fonts[i].load(std::memory_order_acquire) == 0) {
      slot = i;
    }
  }
  if (slot < 0) {
    slot = int(g_distance_field_font_next.fetch_add(1) % kDistanceFieldFonts);
  }
  g_distance_field_fonts[slot].store(value, std::memory_order_release);
}

}  // namespace renderer
