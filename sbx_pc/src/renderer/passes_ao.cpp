// Ambient occlusion (XeGTAO, CORTAO) and SSGI, and what they read: each 3D
// view's depth and motion, the cars' own motion, and the normals and light
// targets. The upscalers take the depth and motion too.

#include "renderer/passes_state.h"

#include "base/log.h"
#include "base/settings.h"

#include "renderer/generated_depth_motion_frag.h"
#include "renderer/generated_depth_motion_ms_frag.h"
#include "renderer/generated_object_ids_frag.h"
#include "renderer/generated_ssgi_apply_frag.h"
#include "renderer/generated_ssgi_temporal_comp.h"
#include "renderer/generated_ssgi_trace_comp.h"
#include "renderer/generated_cortao.h"
#include "renderer/generated_cortao_tables.h"
#include "renderer/generated_xegtao.h"

SBX_SETTING_DECLARE(bool, native_renderer_log_details);  // renderer/renderer.cpp
SBX_SETTING_DECLARE(bool, ssgi);  // renderer/passes.cpp
SBX_SETTING_DECLARE(double, cortao_backface_boost);  // renderer/passes.cpp

namespace renderer {

namespace {

// A temporal pass's per-frame share of the new term, given at 60 fps, for a
// frame of `frame_ms`: the same history length in time at any frame rate
// (at a lower rate each frame moves further, so a per-frame share left the
// history twice as long on screen at 60 fps as at 120).
float HistoryWeight(float share_at_60, float frame_ms) {
  constexpr float kReferenceMs = 1000.0f / 60.0f;
  if (share_at_60 >= 1.0f) {
    return 1.0f;
  }
  return 1.0f - std::pow(1.0f - share_at_60, frame_ms / kReferenceMs);
}

// 4x4 matrices as 16 floats, row by row (the game's layout).

// By cofactors, in double; false if `m` is singular.
bool InvertMatrixD(const float m[16], double out[16]);
bool InvertMatrix(const float m[16], float out[16]) {
  double d[16];
  if (!InvertMatrixD(m, d)) {
    return false;
  }
  for (int i = 0; i < 16; i++) {
    out[i] = float(d[i]);
  }
  return true;
}

// inverse(now) * previous, all in double, rounded once: a reprojection.
// Done in float, far points (depth near 0) and large world positions came
// out a fraction of a pixel off, and differently each frame.
bool ReprojectionMatrix(const float now[16], const float previous[16], float out[16]) {
  double inverse[16];
  if (!InvertMatrixD(now, inverse)) {
    return false;
  }
  for (int r = 0; r < 4; r++) {
    for (int c = 0; c < 4; c++) {
      double sum = 0.0;
      for (int k = 0; k < 4; k++) {
        sum += inverse[r * 4 + k] * double(previous[k * 4 + c]);
      }
      out[r * 4 + c] = float(sum);
    }
  }
  return true;
}

bool InvertMatrixD(const float m[16], double out[16]) {
  double a[16], inv[16];
  for (int i = 0; i < 16; i++) {
    a[i] = m[i];
  }
  inv[0] = a[5] * a[10] * a[15] - a[5] * a[11] * a[14] - a[9] * a[6] * a[15] +
           a[9] * a[7] * a[14] + a[13] * a[6] * a[11] - a[13] * a[7] * a[10];
  inv[4] = -a[4] * a[10] * a[15] + a[4] * a[11] * a[14] + a[8] * a[6] * a[15] -
           a[8] * a[7] * a[14] - a[12] * a[6] * a[11] + a[12] * a[7] * a[10];
  inv[8] = a[4] * a[9] * a[15] - a[4] * a[11] * a[13] - a[8] * a[5] * a[15] +
           a[8] * a[7] * a[13] + a[12] * a[5] * a[11] - a[12] * a[7] * a[9];
  inv[12] = -a[4] * a[9] * a[14] + a[4] * a[10] * a[13] + a[8] * a[5] * a[14] -
            a[8] * a[6] * a[13] - a[12] * a[5] * a[10] + a[12] * a[6] * a[9];
  inv[1] = -a[1] * a[10] * a[15] + a[1] * a[11] * a[14] + a[9] * a[2] * a[15] -
           a[9] * a[3] * a[14] - a[13] * a[2] * a[11] + a[13] * a[3] * a[10];
  inv[5] = a[0] * a[10] * a[15] - a[0] * a[11] * a[14] - a[8] * a[2] * a[15] +
           a[8] * a[3] * a[14] + a[12] * a[2] * a[11] - a[12] * a[3] * a[10];
  inv[9] = -a[0] * a[9] * a[15] + a[0] * a[11] * a[13] + a[8] * a[1] * a[15] -
           a[8] * a[3] * a[13] - a[12] * a[1] * a[11] + a[12] * a[3] * a[9];
  inv[13] = a[0] * a[9] * a[14] - a[0] * a[10] * a[13] - a[8] * a[1] * a[14] +
            a[8] * a[2] * a[13] + a[12] * a[1] * a[10] - a[12] * a[2] * a[9];
  inv[2] = a[1] * a[6] * a[15] - a[1] * a[7] * a[14] - a[5] * a[2] * a[15] +
           a[5] * a[3] * a[14] + a[13] * a[2] * a[7] - a[13] * a[3] * a[6];
  inv[6] = -a[0] * a[6] * a[15] + a[0] * a[7] * a[14] + a[4] * a[2] * a[15] -
           a[4] * a[3] * a[14] - a[12] * a[2] * a[7] + a[12] * a[3] * a[6];
  inv[10] = a[0] * a[5] * a[15] - a[0] * a[7] * a[13] - a[4] * a[1] * a[15] +
            a[4] * a[3] * a[13] + a[12] * a[1] * a[7] - a[12] * a[3] * a[5];
  inv[14] = -a[0] * a[5] * a[14] + a[0] * a[6] * a[13] + a[4] * a[1] * a[14] -
            a[4] * a[2] * a[13] - a[12] * a[1] * a[6] + a[12] * a[2] * a[5];
  inv[3] = -a[1] * a[6] * a[11] + a[1] * a[7] * a[10] + a[5] * a[2] * a[11] -
           a[5] * a[3] * a[10] - a[9] * a[2] * a[7] + a[9] * a[3] * a[6];
  inv[7] = a[0] * a[6] * a[11] - a[0] * a[7] * a[10] - a[4] * a[2] * a[11] +
           a[4] * a[3] * a[10] + a[8] * a[2] * a[7] - a[8] * a[3] * a[6];
  inv[11] = -a[0] * a[5] * a[11] + a[0] * a[7] * a[9] + a[4] * a[1] * a[11] -
            a[4] * a[3] * a[9] - a[8] * a[1] * a[7] + a[8] * a[3] * a[5];
  inv[15] = a[0] * a[5] * a[10] - a[0] * a[6] * a[9] - a[4] * a[1] * a[10] +
            a[4] * a[2] * a[9] + a[8] * a[1] * a[6] - a[8] * a[2] * a[5];
  double det = a[0] * inv[0] + a[1] * inv[4] + a[2] * inv[8] + a[3] * inv[12];
  if (!std::isfinite(det) || std::fabs(det) < 1e-30) {
    return false;
  }
  for (int i = 0; i < 16; i++) {
    out[i] = inv[i] / det;
  }
  return true;
}

}  // namespace

const ListCamera& Passes::State::FrameCamera() {
  if (frame_camera_serial != frame_serial) {
    frame_camera_serial = frame_serial;
    frame_camera = Renderer_ReplayingCamera();
    // A list without its camera (none handed over) says nothing about cuts.
    camera_cut = false;
    if (frame_camera.valid) {
      camera_cut = has_cut_serial && frame_camera.cut_serial != last_cut_serial;
      last_cut_serial = frame_camera.cut_serial;
      has_cut_serial = true;
    }
  }
  return frame_camera;
}

Passes::State::ViewCamera Passes::State::CameraOf(ViewKind view) {
  const ListCamera& camera = FrameCamera();
  ViewCamera out;
  if (view == kMirrorView ? camera.valid && camera.in_race && camera.mirror_valid
                          : camera.valid && camera.in_race == (view == kRaceView)) {
    const bool mirror = view == kMirrorView;
    out.view = mirror ? camera.mirror_view : camera.view;
    out.projection = mirror ? camera.mirror_projection : camera.projection;
    out.view_projection = mirror ? camera.mirror_view_projection : camera.view_projection;
  }
  return out;
}

Passes::State::ViewKind Passes::State::ViewOf(const Target& color) {
  if (color.depth) {
    return kViewKinds;
  }
  // The mirror's (8_8_8_8), in races with its camera.
  if (color.surface.msaa == 2 && color.surface.pitch == kMirrorPitch) {
    return CameraOf(kMirrorView).view ? kMirrorView : kViewKinds;
  }
  if (color.format != gpu::Format::kR16G16B16A16Float) {
    return kViewKinds;
  }
  if (IsMainViewSurface(color.surface)) {
    return kRaceView;
  }
  // The guest's 4x (whatever --msaa draws), outside races.
  if (color.surface.msaa == 2) {
    const ListCamera& camera = FrameCamera();
    if (camera.valid && !camera.in_race) {
      return kMenuView;
    }
  }
  return kViewKinds;
}

bool Passes::State::CreateDepthMotionResources(DepthMotion& g, gpu::Extent2D extent) {
  g.extent = extent;
  const uint32_t usage = gpu::kTextureColorTarget | gpu::kTextureSampled | gpu::kTextureCopySource;
  if (!CreateImage(g.depth, gpu::TextureType::k2D, gpu::ViewType::k2D, gpu::Format::kR32G32Float,
                   {extent.width, extent.height, 1}, 1, usage, gpu::kAspectColor) ||
      !CreateImage(g.velocity, gpu::TextureType::k2D, gpu::ViewType::k2D,
                   gpu::Format::kR16G16B16A16Float, {extent.width, extent.height, 1}, 1, usage,
                   gpu::kAspectColor) ||
      !CreateImage(g.upscale_depth, gpu::TextureType::k2D, gpu::ViewType::k2D,
                   gpu::Format::kR32Float, {extent.width, extent.height, 1}, 1, usage,
                   gpu::kAspectColor)) {
    return false;
  }
  auto module = [&](const uint32_t* code, size_t size, gpu::Shader*& out) {
    out = MakeShader(gpu::kStagePixel, code, size);
    return out != nullptr;
  };
  if (!module(k_depth_motion_frag, sizeof(k_depth_motion_frag), g.build_pixel) ||
      !module(k_depth_motion_ms_frag, sizeof(k_depth_motion_ms_frag), g.build_pixel_ms)) {
    return false;
  }
  // Set 0 the depth (as a resolve's source), the object IDs and their
  // reprojections, 104 bytes of push constants (shaders/depth_motion.frag).
  g.build_set_layout =
      MakeBindingLayout({{0, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel},
                         {1, gpu::BindingType::kCombinedTextureSampler, 1, gpu::kStagePixel},
                         {2, gpu::BindingType::kStorageBuffer, 1, gpu::kStagePixel, true}});
  if (!g.build_set_layout) {
    return false;
  }
  g.build_layout = MakePipelineLayout({g.build_set_layout}, {gpu::kStagePixel, 0, 104});
  if (!g.build_layout) {
    return false;
  }
  const gpu::Format formats[3] = {gpu::Format::kR32G32Float, gpu::Format::kR16G16B16A16Float,
                                  gpu::Format::kR32Float};
  g.build_pipeline = MakeFullscreenPipeline(g.build_pixel, g.build_layout, formats[0],
                                            gpu::SampleCount::k1, 3, formats);
  g.build_pipeline_ms = MakeFullscreenPipeline(g.build_pixel_ms, g.build_layout, formats[0],
                                               gpu::SampleCount::k1, 3, formats);
  return g.build_pipeline != nullptr && g.build_pipeline_ms != nullptr;
}

bool Passes::State::MakeObjectMotion() {
  ObjectMotion& m = object_motion;
  if (m.made || m.failed) {
    return m.made;
  }
  m.failed = true;
  m.pixel = MakeShader(gpu::kStagePixel, k_object_ids_frag, sizeof(k_object_ids_frag));
  if (!m.pixel ||
      !CreateImage(m.none, gpu::TextureType::k2D, gpu::ViewType::k2D, gpu::Format::kR32G32Uint,
                   {1, 1, 1}, 1, gpu::kTextureSampled | gpu::kTextureColorTarget,
                   gpu::kAspectColor)) {
    SBX_LOG_ERROR("renderer: object motion: couldn't make its resources; off");
    return false;
  }
  for (uint32_t i = 0; i < frames_in_flight; i++) {
    gpu::Buffer* buffer = gpu_device->CreateBuffer({uint64_t(kMaxObjectDraws) * 64,
                                                    gpu::kBufferStorage, gpu::Memory::kUpload,
                                                    "object reprojections"});
    gpu::BindingPool* pool =
        MakePool(kViewKinds, {{gpu::BindingType::kCombinedTextureSampler, 2 * kViewKinds},
                              {gpu::BindingType::kStorageBuffer, kViewKinds}});
    if (!buffer || !pool) {
      SBX_LOG_ERROR("renderer: object motion: couldn't make its buffers; off");
      return false;
    }
    gpu_memory::Allocated(gpu_memory::Kind::kOther, buffer->allocated());
    m.buffers.push_back(buffer);
    m.pools.push_back(pool);
  }
  m.failed = false;
  m.made = true;
  return true;
}

void Passes::State::RecordObjectMotion(ViewKind view, const TranslatedShader& vertex,
                                       const uint32_t* fetch, uint64_t index_address,
                                       bool index_32bit, uint32_t index_count,
                                       const PipelineKey& key, gpu::BindingSet* const sets[4],
                                       const uint32_t offsets[5], const gpu::Viewport& viewport,
                                       const gpu::Rect2D& scissor, float bias_constant,
                                       float bias_slope) {
  ObjectMotion& m = object_motion;
  if (!MakeObjectMotion()) {
    return;
  }
  if (m.current_frame != frame_serial) {
    // The first this frame: last frame's become the previous (if it drew).
    if (m.current_frame + 1 == frame_serial) {
      std::swap(m.previous, m.current);
    } else {
      m.previous.clear();
      m.counts.fresh++;
    }
    m.current.clear();
    for (std::vector<ObjectDraw>& draws : m.draws) {
      draws.clear();
    }
    m.numbers = 0;
    m.current_frame = frame_serial;
    m.counts.frames++;
    LogObjectMotion();
  }
  m.counts.draws++;
  // matWVPVS: the first four packed vertex constants (Draw).
  const float* now = reinterpret_cast<const float*>(last_constants.bytes[1]);
  // The mesh: the view, the shader, its vertex fetches' buffers, the indices.
  std::array<uint32_t, 2 * 96 + 7> words{};
  uint32_t n = 0;
  words[n++] = uint32_t(view);
  words[n++] = uint32_t(vertex.hash);
  words[n++] = uint32_t(vertex.hash >> 32);
  words[n++] = uint32_t(index_address);
  words[n++] = uint32_t(index_address >> 32);
  words[n++] = index_count;
  words[n++] = index_32bit ? 1u : 0u;
  for (uint32_t k = 0; k < 96; k++) {
    if (vertex.vertex_fetch_constants[k >> 5] & (1u << (k & 31))) {
      words[n++] = fetch[2 * k];
      words[n++] = fetch[2 * k + 1];
    }
  }
  const uint64_t mesh = base::Hash64(words.data(), n * sizeof(uint32_t));
  ObjectMatrix& recorded = m.current[mesh].emplace_back();
  std::memcpy(recorded.matrix, now, sizeof(recorded.matrix));
  if (CameraCutFrame()) {
    m.counts.cut++;
    return;
  }
  // Last frame's: the same mesh's nearest matrix not taken yet.
  auto found = m.previous.find(mesh);
  ObjectMatrix* best = nullptr;
  float best_distance = 0.0f;
  if (found != m.previous.end()) {
    for (ObjectMatrix& candidate : found->second) {
      if (candidate.matched) {
        continue;
      }
      float distance = 0.0f;
      for (int i = 0; i < 16; i++) {
        distance += std::abs(candidate.matrix[i] - recorded.matrix[i]);
      }
      if (!best || distance < best_distance) {
        best = &candidate;
        best_distance = distance;
      }
    }
  }
  if (!best) {
    m.counts.unmatched++;
    return;
  }
  best->matched = true;
  float reprojection[16];
  if (!ReprojectionMatrix(recorded.matrix, best->matrix, reprojection)) {
    m.counts.unmatched++;
    return;
  }
  if (m.numbers >= kMaxObjectDraws) {
    m.counts.full++;
    return;
  }
  m.counts.matched++;
  // Row-vector matrices: this frame's inverse, then last frame's. Read
  // transposed by GLSL, as BuildDepthMotion's reprojection.
  const uint32_t number = m.numbers++;
  float* out = reinterpret_cast<float*>(m.buffers[frame]->mapped()) + 16 * number;
  std::memcpy(out, reprojection, sizeof(reprojection));
  ObjectDraw& draw = m.draws[view].emplace_back();
  draw.number = number;
  draw.vertex = key.vertex;
  draw.layout = key.layout;
  std::copy(sets, sets + 4, draw.sets);
  std::copy(offsets, offsets + 5, draw.offsets);
  draw.viewport = viewport;
  draw.scissor = scissor;
  draw.index_offset = index_address;
  draw.index_type = index_32bit ? gpu::IndexType::kUint32 : gpu::IndexType::kUint16;
  draw.index_count = index_count;
  draw.key = key;
  draw.bias_constant = bias_constant;
  draw.bias_slope = bias_slope;
}

bool Passes::State::DrawObjectMotion(gpu::CommandList* commands, ViewKind view) {
  ObjectMotion& m = object_motion;
  DepthMotion& g = depth_motions[view];
  if (!m.made || m.current_frame != frame_serial || m.draws[view].empty()) {
    return false;
  }
  if (!g.ids_tried) {
    g.ids_tried = true;
    g.ids_ready =
        CreateImage(g.ids, gpu::TextureType::k2D, gpu::ViewType::k2D, gpu::Format::kR32G32Uint,
                    {g.extent.width, g.extent.height, 1}, 1,
                    gpu::kTextureColorTarget | gpu::kTextureSampled | gpu::kTextureCopySource,
                    gpu::kAspectColor) &&
        CreateImage(g.ids_depth, gpu::TextureType::k2D, gpu::ViewType::k2D, kDepthFormat,
                    {g.extent.width, g.extent.height, 1}, 1, gpu::kTextureDepthTarget,
                    kDepthStencilAspects);
    if (g.ids_ready) {
      SBX_LOG_INFO_IF(native_renderer_log_details,
                      "renderer: object motion: the {}'s moving objects ({}x{})",
                      kViewNames[view], g.extent.width, g.extent.height);
    } else {
      SBX_LOG_ERROR("renderer: object motion: couldn't make the {}'s IDs; off there",
                    kViewNames[view]);
    }
  }
  if (!g.ids_ready) {
    return false;
  }
  EndRendering(commands);
  Transition(commands, g.ids.image, gpu::kAspectColor, g.ids_layout, gpu::Layout::kColorTarget);
  Transition(commands, g.ids_depth.image, kDepthStencilAspects, g.ids_depth_layout,
             gpu::Layout::kDepthTarget);
  // Depth cleared to far: 0 for the game's reversed depth (greater tests).
  bool reversed = false;
  for (const ObjectDraw& draw : m.draws[view]) {
    reversed |= draw.key.z_func == gpu::CompareOp::kGreater ||
                draw.key.z_func == gpu::CompareOp::kGreaterOrEqual;
  }
  const gpu::Rect2D area{{0, 0}, g.extent};
  gpu::RenderingDesc info;
  info.area = area;
  info.color_count = 1;
  info.colors[0].view = g.ids.view;
  info.colors[0].load = gpu::LoadOp::kClear;
  info.colors[0].clear_is_uint = true;
  info.colors[0].clear_uint[0] = UINT32_MAX;  // none (depth_motion.frag)
  info.depth.view = g.ids_depth.view;
  info.depth.load = gpu::LoadOp::kClear;
  info.depth.store = false;
  info.depth.clear_depth = reversed ? 0.0f : 1.0f;
  commands->BeginRendering(info);
  for (const ObjectDraw& draw : m.draws[view]) {
    PipelineKey key = draw.key;
    key.pixel = m.pixel;
    key.blend_enable = 0;
    key.write_mask = 0x3;
    key.src_color = key.dst_color = key.src_alpha = key.dst_alpha = gpu::BlendFactor(0);
    key.color_op = key.alpha_op = gpu::BlendOp(0);
    key.color_format = gpu::Format::kR32G32Uint;
    key.samples = gpu::SampleCount::k1;
    key.normals = key.normals_mask = key.light_mask = key.light = 0;
    gpu::PipelineLayout* layout = id_layouts[draw.layout];
    auto [it, added] = m.pipelines.try_emplace(key, nullptr);
    if (added && layout) {
      gpu::GraphicsPipelineDesc pipeline;
      pipeline.layout = layout;
      pipeline.vertex.shader = draw.vertex;
      pipeline.pixel.shader = m.pixel;
      pipeline.topology = key.topology;
      pipeline.primitive_restart = key.primitive_restart;
      pipeline.cull = gpu::CullMode(key.cull_mode);
      pipeline.front_clockwise = key.front_clockwise;
      pipeline.depth_bias = true;
      pipeline.line_width = g_line_width;
      pipeline.line_target[0] = g_line_target[0];
      pipeline.line_target[1] = g_line_target[1];
      pipeline.samples = gpu::SampleCount::k1;
      pipeline.depth_test = key.z_enable;
      pipeline.depth_write = key.z_write;
      pipeline.depth_compare = key.z_func;
      pipeline.color_count = 1;
      pipeline.color_formats[0] = gpu::Format::kR32G32Uint;
      pipeline.depth_format = kDepthFormat;
      it->second = gpu_device->CreateGraphicsPipeline(pipeline);
    }
    if (!it->second || !layout) {
      m.counts.no_pipeline++;
      if (!m.logged_pipeline) {
        m.logged_pipeline = true;
        SBX_LOG_WARN("renderer: object motion: couldn't make an ID pipeline; those draws "
                     "keep the camera's motion");
      }
      continue;
    }
    gpu::Rect2D scissor = draw.scissor;
    scissor.extent.width = std::min<uint32_t>(
        scissor.extent.width, uint32_t(std::max(0, int32_t(g.extent.width) - scissor.offset.x)));
    scissor.extent.height = std::min<uint32_t>(
        scissor.extent.height,
        uint32_t(std::max(0, int32_t(g.extent.height) - scissor.offset.y)));
    commands->SetViewport(draw.viewport);
    commands->SetScissor(scissor);
    commands->SetDepthBias(draw.bias_constant, 0.0f, draw.bias_slope);
    commands->BindPipeline(it->second);
    commands->BindSets(gpu::BindPoint::kGraphics, layout, 0, {draw.sets, 4}, {draw.offsets, 5});
    commands->PushConstants(layout, gpu::kStagePixel, 0, 4, &draw.number);
    commands->BindIndexBuffer(draw_mirror().drawn(), draw.index_offset, draw.index_type);
    commands->DrawIndexed(draw.index_count, 1, 0, 0, 0);
  }
  commands->EndRendering();
  recorded.valid = false;
  Transition(commands, g.ids.image, gpu::kAspectColor, g.ids_layout, gpu::Layout::kShaderRead);
  g.ids_frame = frame_serial;
  m.counts.drawn++;
  return true;
}

// A summary of the object motion now and then (the first after 300 frames
// with object draws, then every 3600).
void Passes::State::LogObjectMotion() {
  ObjectMotion& m = object_motion;
  ObjectMotion::Counts& c = m.counts;
  if (c.frames < (m.summaries == 0 ? 300u : 3600u)) {
    return;
  }
  m.summaries++;
  SBX_LOG_INFO("renderer: object motion over {} frames: {} draws, {} matched to last frame's, "
               "{} not ({} frames without last frame's, {} on cuts, {} past the buffer); "
               "IDs drawn {} times, {} not (no camera motion), {} without a pipeline",
               c.frames, c.draws, c.matched, c.unmatched, c.fresh, c.cut, c.full, c.drawn,
               c.not_drawn, c.no_pipeline);
  c = {};
}

void Passes::State::BuildDepthMotion(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                                     ViewKind view) {
  timings::GpuScope timed(commands, timings::kMotion);  // F3
  DepthMotion& g = depth_motions[view];
  const char* name = kViewNames[view];
  if (g.built_frame == frame_serial) {
    return;  // once a frame
  }
  const ViewCamera camera = CameraOf(view);
  if (!camera.view) {
    if (!g.logged_no_camera) {
      g.logged_no_camera = true;
      SBX_LOG_INFO_IF(native_renderer_log_details,
                      "renderer: depth and motion: a {} frame without its camera (in a "
                      "race, camera pass 0, or the mirror's; in the menus, their 3D scene's); "
                      "skipped until one has it",
                      name);
    }
    g.has_previous = false;
    return;
  }
  uint32_t depth_object = DeviceWord(base, device, kDeviceDepthStencil);
  Target* depth = depth_object ? GetTarget(commands, base, depth_object, true) : nullptr;
  const bool view_depth =
      depth && (view == kRaceView    ? IsMainViewSurface(depth->surface)
                : view == kMirrorView ? depth->surface.msaa == 2 &&
                                            depth->surface.pitch == kMirrorPitch
                                      : depth->surface.msaa == 2);
  if (!view_depth) {
    if (!g.logged_no_depth) {
      g.logged_no_depth = true;
      SBX_LOG_WARN("renderer: depth and motion: the depth bound isn't the {}'s ({}); "
                   "skipped",
                   name, depth ? "another surface" : "none");
    }
    return;
  }
  const gpu::Extent2D extent =
      view == kRaceView     ? MainViewDrawn(*depth)
      : view == kMirrorView ? gpu::Extent2D{std::min(ScaledBy(kMirrorExtent.width, depth->scale.x),
                                                     depth->extent.width),
                                            std::min(ScaledBy(kMirrorExtent.height, depth->scale.y),
                                                     depth->extent.height)}
                            : depth->extent;
  if (!g.tried) {
    g.tried = true;
    g.ready = CreateDepthMotionResources(g, extent);
    if (g.ready) {
      SBX_LOG_INFO_IF(native_renderer_log_details,
                      "renderer: depth and motion: depth and camera motion vectors "
                      "({}x{}) on the "
                      "{}",
                      extent.width, extent.height, name);
    } else {
      SBX_LOG_ERROR("renderer: depth and motion: couldn't create the {}'s resources; "
                    "off there",
                    name);
    }
  }
  if (!g.ready) {
    return;
  }
  if (extent.width != g.extent.width || extent.height != g.extent.height) {
    if (!g.logged_extent) {
      g.logged_extent = true;
      SBX_LOG_WARN("renderer: depth and motion: the {} is {}x{}, its buffers {}x{}; skipped",
                   name, extent.width, extent.height, g.extent.width, g.extent.height);
    }
    return;
  }
  float inverse[16];
  if (!InvertMatrix(camera.view_projection, inverse)) {
    if (!g.logged_singular) {
      g.logged_singular = true;
      SBX_LOG_WARN("renderer: depth and motion: the {}'s camera view-projection can't be "
                   "inverted; skipped",
                   name);
    }
    g.has_previous = false;
    return;
  }
  // A frame without it in between, or a camera cut: no motion to measure.
  const bool has_previous =
      g.has_previous && g.built_frame + 1 == frame_serial && !CameraCutFrame();
  // The moving objects' IDs, before the view's depth is read.
  const bool has_objects = has_previous && view != kMirrorView && DrawObjectMotion(commands, view);
  if (view != kMirrorView && !has_objects && object_motion.current_frame == frame_serial) {
    object_motion.counts.not_drawn++;
  }
  struct {
    float reprojection[16];  // row by row: read transposed by GLSL (see depth_motion.frag)
    float inverse_w[4];
    float extent[2];
    int32_t has_previous;
    int32_t has_objects;
    float jitter[2];
  } constants{};
  static_assert(sizeof(constants) == 104);
  // GLSL computes previous^T * inverse^T * ndc = (inverse * previous)^T * ndc.
  ReprojectionMatrix(camera.view_projection, has_previous ? g.previous : camera.view_projection,
                     constants.reprojection);
  for (int r = 0; r < 4; r++) {
    constants.inverse_w[r] = inverse[r * 4 + 3];
  }
  constants.extent[0] = float(extent.width);
  constants.extent[1] = float(extent.height);
  constants.has_previous = has_previous ? 1 : 0;
  constants.has_objects = has_objects ? 1 : 0;
  // The race view's draws were jittered (Draw).
  if (view == kRaceView && jittered) {
    constants.jitter[0] = jitter[0] / float(extent.width);
    constants.jitter[1] = jitter[1] / float(extent.height);
  }
  // The IDs, or a 1x1 stand-in (has_objects 0: never read), and this frame's
  // reprojections.
  ObjectMotion& m = object_motion;
  gpu::TextureView* objects = has_objects ? g.ids.view : nullptr;
  if (!has_objects && MakeObjectMotion()) {
    if (m.none_layout != gpu::Layout::kShaderRead) {
      EndRendering(commands);
      Transition(commands, m.none.image, gpu::kAspectColor, m.none_layout,
                 gpu::Layout::kShaderRead);
    }
    objects = m.none.view;
  }
  gpu::BindingSet* set = nullptr;
  set = objects ? gpu_device->AllocateSet(m.pools[frame], g.build_set_layout) : nullptr;
  if (!set) {
    if (!g.logged_no_set) {
      g.logged_no_set = true;
      SBX_LOG_WARN("renderer: depth and motion: no descriptor set for the {} this "
                   "frame; skipped",
                   name);
    }
    return;
  }
  const gpu::Layout read_layout = gpu::Layout::kDepthRead;
  Write({TextureWrite(set, 0, depth->sample_view, gpu::BindingType::kCombinedTextureSampler,
                      resolve_sampler, read_layout),
         TextureWrite(set, 1, objects, gpu::BindingType::kCombinedTextureSampler,
                      resolve_sampler),
         BufferWrite(set, 2, m.buffers[frame])});

  EndRendering(commands);
  Transition(commands, depth->image.image, depth->aspects(), depth->layout, read_layout);
  Transition(commands, g.depth.image, gpu::kAspectColor, g.depth_layout, gpu::Layout::kColorTarget);
  Transition(commands, g.velocity.image, gpu::kAspectColor, g.velocity_layout,
             gpu::Layout::kColorTarget);
  Transition(commands, g.upscale_depth.image, gpu::kAspectColor, g.upscale_depth_layout,
             gpu::Layout::kColorTarget);
  gpu::TextureView* const views[3] = {g.depth.view, g.velocity.view, g.upscale_depth.view};
  gpu::Rect2D area{{0, 0}, extent};
  gpu::RenderingDesc info;
  info.area = area;
  info.color_count = 3;
  for (uint32_t i = 0; i < 3; i++) {
    info.colors[i].view = views[i];
    info.colors[i].load = gpu::LoadOp::kDontCare;  // every pixel is written
  }
  commands->BeginRendering(info);
  gpu::Viewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
  commands->SetViewport(viewport);
  commands->SetScissor(area);
  commands->BindPipeline(depth->samples == gpu::SampleCount::k1 ? g.build_pipeline
                                                                : g.build_pipeline_ms);
  commands->BindSets(gpu::BindPoint::kGraphics, g.build_layout, 0, {&set, 1});
  commands->PushConstants(g.build_layout, gpu::kStagePixel, 0, sizeof(constants), &constants);
  commands->Draw(3, 1, 0, 0);
  commands->EndRendering();
  recorded.valid = false;
  Transition(commands, g.depth.image, gpu::kAspectColor, g.depth_layout, gpu::Layout::kShaderRead);
  Transition(commands, g.velocity.image, gpu::kAspectColor, g.velocity_layout,
             gpu::Layout::kShaderRead);
  Transition(commands, g.upscale_depth.image, gpu::kAspectColor, g.upscale_depth_layout,
             gpu::Layout::kShaderRead);
  // The depth target goes back to drawing at the next BeginRendering.

  std::memcpy(g.previous, camera.view_projection, sizeof(g.previous));
  std::memcpy(g.view, camera.view, sizeof(g.view));
  std::memcpy(g.projection, camera.projection, sizeof(g.projection));
  g.has_previous = true;
  g.built_frame = frame_serial;
}

bool Passes::State::CreateXeGTAOResources(ViewKind view, gpu::Extent2D extent) {
  XeGtao& x = xegtaos[view];
  const DepthMotion& depth_motion = depth_motions[view];
  x.extent = extent;
  const uint32_t w = extent.width, h = extent.height;
  constexpr uint32_t kUsage = gpu::kTextureStorage | gpu::kTextureSampled;
  auto image = [&](Image& out, gpu::Format format, uint32_t mips) {
    // All read with texelFetch or point sampling.
    return CreateImage(out, gpu::TextureType::k2D, gpu::ViewType::k2D, format, {w, h, 1}, 1, kUsage,
                       gpu::kAspectColor, 0, gpu::SampleCount::k1, mips);
  };
  if (!image(x.depth, gpu::Format::kR32Float, XeGtao::kDepthMips) ||
      !image(x.ao_depth, gpu::Format::kR32Float, 1) || !image(x.no_ao, gpu::Format::kR8Unorm, 1) ||
      !image(x.normals, gpu::Format::kR32Uint, 1) || !image(x.edges, gpu::Format::kR32Float, 1) ||
      !image(x.ao[0], gpu::Format::kR32Uint, 1) || !image(x.ao[1], gpu::Format::kR32Uint, 1) ||
      !image(x.history[0], gpu::Format::kR16G16B16A16Float, 1) ||
      !image(x.history[1], gpu::Format::kR16G16B16A16Float, 1)) {
    return false;
  }
  // The prefilter writes each MIP through its own view.
  for (uint32_t mip = 0; mip < XeGtao::kDepthMips; mip++) {
    gpu::TextureViewDesc view;
    view.type = gpu::ViewType::k2D;
    view.format = gpu::Format::kR32Float;
    view.base_mip = mip;
    view.mips = 1;
    view.layers = 1;
    x.depth_mip_views[mip] = gpu_device->CreateView(x.depth.image, view);
    if (!x.depth_mip_views[mip]) {
      return false;
    }
  }
  // The sample's g_samplerPointClamp.
  gpu::SamplerDesc sampler_info;
  sampler_info.mag = sampler_info.min = gpu::Filter::kNearest;
  sampler_info.mip = gpu::MipFilter::kNearest;
  sampler_info.address_u = sampler_info.address_v = sampler_info.address_w =
      gpu::AddressMode::kClampToEdge;
  sampler_info.max_lod = gpu::SamplerDesc::kNoLodClamp;
  x.sampler = gpu_device->CreateSampler(sampler_info);
  if (!x.sampler) {
    return false;
  }

  // Set 0 (shaders/xegtao/sbx_xegtao.hlsl's bindings 1-15).
  auto type_of = [](uint32_t binding) {
    switch (binding) {
      case 1: case 8: case 9: case 13: case 14:
        return gpu::BindingType::kSampledTexture;
      case 2:
        return gpu::BindingType::kSampler;
      default:
        return gpu::BindingType::kStorageTexture;
    }
  };
  constexpr uint32_t kBindings = 15;
  gpu::BindingDesc bindings[kBindings];
  for (uint32_t i = 0; i < kBindings; i++) {
    bindings[i] = {i + 1, type_of(i + 1), 1, gpu::kStageCompute};
  }
  x.set_layout = gpu_device->CreateBindingLayout(bindings);
  if (!x.set_layout) {
    return false;
  }
  x.layout =
      MakePipelineLayout({x.set_layout}, {gpu::kStageCompute, 0, sizeof(XeGTAO::GTAOConstants)});
  if (!x.layout) {
    return false;
  }
  // The debug view: the AO term, the normals, the edges, the motion vectors,
  // and 12 bytes (shaders/xegtao/xegtao_debug.frag).
  constexpr gpu::BindingType kCombined = gpu::BindingType::kCombinedTextureSampler;
  x.debug_set_layout = MakeBindingLayout({{0, kCombined, 1, gpu::kStagePixel},
                                          {1, kCombined, 1, gpu::kStagePixel},
                                          {2, kCombined, 1, gpu::kStagePixel},
                                          {3, kCombined, 1, gpu::kStagePixel}});
  if (!x.debug_set_layout) {
    return false;
  }
  x.debug_layout = MakePipelineLayout({x.debug_set_layout}, {gpu::kStagePixel, 0, 12});
  if (!x.debug_layout) {
    return false;
  }

  // The history pass: four images, a storage image and the no-AO mask, 12
  // bytes (shaders/xegtao/xegtao_temporal.comp).
  gpu::BindingDesc temporal_bindings[6];
  for (uint32_t i = 0; i < 6; i++) {
    temporal_bindings[i] = {i, i != 4 ? kCombined : gpu::BindingType::kStorageTexture, 1,
                            gpu::kStageCompute};
  }
  x.temporal_set_layout = gpu_device->CreateBindingLayout(temporal_bindings);
  if (!x.temporal_set_layout) {
    return false;
  }
  x.temporal_layout = MakePipelineLayout({x.temporal_set_layout}, {gpu::kStageCompute, 0, 12});
  if (!x.temporal_layout) {
    return false;
  }

  // Two compute sets (by which ao[] the denoise reads), four history sets
  // and two debug sets (by history[]).
  x.pool = MakePool(8, {{gpu::BindingType::kSampledTexture, 2 * 5},
                        {gpu::BindingType::kSampler, 2},
                        {gpu::BindingType::kStorageTexture, 2 * 9 + 4},
                        {kCombined, 4 * 5 + 2 * 4}});
  if (!x.pool) {
    return false;
  }
  for (uint32_t i = 0; i < 2; i++) {
    x.sets[i] = gpu_device->AllocateSet(x.pool, x.set_layout);
    x.debug_sets[i] = gpu_device->AllocateSet(x.pool, x.debug_set_layout);
    x.temporal_sets[i][0] = gpu_device->AllocateSet(x.pool, x.temporal_set_layout);
    x.temporal_sets[i][1] = gpu_device->AllocateSet(x.pool, x.temporal_set_layout);
    if (!x.sets[i] || !x.debug_sets[i] || !x.temporal_sets[i][0] || !x.temporal_sets[i][1]) {
      return false;
    }
  }
  // The images live as long as the sets: written once. Ours stay in GENERAL;
  // BuildDepthMotion leaves the view's depth in SHADER_READ_ONLY_OPTIMAL.
  constexpr gpu::Layout kGeneral = gpu::Layout::kGeneral;
  constexpr gpu::Layout kRead = gpu::Layout::kShaderRead;
  constexpr gpu::BindingType kSampled = gpu::BindingType::kSampledTexture;
  constexpr gpu::BindingType kStorage = gpu::BindingType::kStorageTexture;
  std::vector<gpu::BindingWrite> writes;
  writes.reserve(96);
  auto write = [&](gpu::BindingSet* set, uint32_t binding, gpu::BindingType type,
                   gpu::TextureView* view, gpu::Sampler* sampler = nullptr,
                   gpu::Layout layout = kGeneral) {
    writes.push_back(TextureWrite(set, binding, view, type, sampler, layout));
  };
  for (uint32_t i = 0; i < 2; i++) {
    gpu::BindingSet* set = x.sets[i];
    write(set, 1, kSampled, x.ao_depth.view);
    write(set, 2, gpu::BindingType::kSampler, nullptr, x.sampler);
    for (uint32_t mip = 0; mip < XeGtao::kDepthMips; mip++) {
      write(set, 3 + mip, kStorage, x.depth_mip_views[mip]);
    }
    write(set, 8, kSampled, x.depth.view);
    write(set, 9, kSampled, x.normals.view);
    write(set, 10, kStorage, x.normals.view);
    write(set, 11, kStorage, x.ao[0].view);
    write(set, 12, kStorage, x.edges.view);
    write(set, 13, kSampled, x.ao[i].view);
    write(set, 14, kSampled, x.edges.view);
    write(set, 15, kStorage, x.ao[1 - i].view);
    write(x.debug_sets[i], 0, kCombined, x.history[i].view, resolve_sampler);
    write(x.debug_sets[i], 1, kCombined, x.normals.view, resolve_sampler);
    write(x.debug_sets[i], 2, kCombined, x.edges.view, resolve_sampler);
    write(x.debug_sets[i], 3, kCombined, depth_motion.velocity.view, resolve_sampler, kRead);
    for (uint32_t j = 0; j < 2; j++) {
      gpu::BindingSet* temporal = x.temporal_sets[i][j];
      write(temporal, 0, kCombined, x.ao[i].view, resolve_sampler);
      write(temporal, 1, kCombined, depth_motion.velocity.view, resolve_sampler, kRead);
      write(temporal, 2, kCombined, depth_motion.depth.view, resolve_sampler, kRead);
      write(temporal, 3, kCombined, x.history[j].view, resolve_sampler);
      write(temporal, 4, kStorage, x.history[1 - j].view);
      write(temporal, 5, kCombined, x.no_ao.view, resolve_sampler);
    }
  }
  gpu_device->WriteBindings(writes);

  struct Kernel {
    const uint32_t* code;
    size_t size;
  };
  const Kernel kernels[8] = {
      {k_xegtao_prefilter_depths, sizeof(k_xegtao_prefilter_depths)},
      {k_xegtao_generate_normals, sizeof(k_xegtao_generate_normals)},
      {k_xegtao_main_low, sizeof(k_xegtao_main_low)},
      {k_xegtao_main_medium, sizeof(k_xegtao_main_medium)},
      {k_xegtao_main_high, sizeof(k_xegtao_main_high)},
      {k_xegtao_main_ultra, sizeof(k_xegtao_main_ultra)},
      {k_xegtao_denoise, sizeof(k_xegtao_denoise)},
      {k_xegtao_denoise_last, sizeof(k_xegtao_denoise_last)}};
  auto compute = [&](const uint32_t* code, size_t size, gpu::PipelineLayout* layout,
                     gpu::Pipeline*& out) {
    gpu::Shader* module = MakeShader(gpu::kStageCompute, code, size);
    if (!module) {
      return false;
    }
    out = MakeCompute(module, layout);
    gpu_device->Destroy(module);
    return out != nullptr;
  };
  auto pixel_module = [&](const uint32_t* code, size_t size, gpu::Shader*& out) {
    out = MakeShader(gpu::kStagePixel, code, size);
    return out != nullptr;
  };
  for (uint32_t i = 0; i < 8; i++) {
    if (!compute(kernels[i].code, kernels[i].size, x.layout, x.pipelines[i])) {
      return false;
    }
  }
  if (!compute(k_xegtao_temporal_comp, sizeof(k_xegtao_temporal_comp), x.temporal_layout,
               x.temporal_pipeline)) {
    return false;
  }
  // The normals merge (xegtao_normals.comp): the normals target (sampled),
  // ours and depth MIP 0 (storage), 64 bytes. Sets made at a target's first merge.
  x.merge_set_layout = MakeBindingLayout({{0, kSampled, 1, gpu::kStageCompute},
                                          {1, kStorage, 1, gpu::kStageCompute},
                                          {2, kStorage, 1, gpu::kStageCompute}});
  if (!x.merge_set_layout) {
    return false;
  }
  x.merge_layout = MakePipelineLayout({x.merge_set_layout}, {gpu::kStageCompute, 0, 64});
  if (!x.merge_layout) {
    return false;
  }
  x.merge_pool = MakePool(4, {{kSampled, 4}, {kStorage, 8}});
  if (!x.merge_pool ||
      !compute(k_xegtao_normals_comp, sizeof(k_xegtao_normals_comp), x.merge_layout,
               x.merge_pipeline) ||
      !compute(k_xegtao_normals_ms_comp, sizeof(k_xegtao_normals_ms_comp), x.merge_layout,
               x.merge_pipeline_ms)) {
    return false;
  }
  // The AO's depth (xegtao_depth.comp): the view's depth and the normals
  // target (sampled), the result (storage), 8 bytes (DepthUnpackConsts).
  // Sets by normals target.
  x.depth_set_layout = MakeBindingLayout({{0, kSampled, 1, gpu::kStageCompute},
                                          {1, kSampled, 1, gpu::kStageCompute},
                                          {2, kStorage, 1, gpu::kStageCompute},
                                          {3, kStorage, 1, gpu::kStageCompute}});
  if (!x.depth_set_layout) {
    return false;
  }
  x.depth_layout = MakePipelineLayout({x.depth_set_layout}, {gpu::kStageCompute, 0, 8});
  if (!x.depth_layout) {
    return false;
  }
  x.depth_pool = MakePool(5, {{kSampled, 10}, {kStorage, 10}});
  if (!x.depth_pool ||
      !compute(k_xegtao_depth_comp, sizeof(k_xegtao_depth_comp), x.depth_layout,
               x.depth_pipeline) ||
      !compute(k_xegtao_depth_normals_comp, sizeof(k_xegtao_depth_normals_comp), x.depth_layout,
               x.depth_pipeline_normals) ||
      !compute(k_xegtao_depth_normals_ms_comp, sizeof(k_xegtao_depth_normals_ms_comp),
               x.depth_layout, x.depth_pipeline_normals_ms)) {
    return false;
  }
  // The apply: the history and the light target (or a black texel), 4 bytes
  // (the strength). Sets per history and light target.
  x.apply_set_layout =
      MakeBindingLayout({{0, kCombined, 1, gpu::kStagePixel}, {1, kCombined, 1, gpu::kStagePixel}});
  if (!x.apply_set_layout) {
    return false;
  }
  x.apply_layout = MakePipelineLayout({x.apply_set_layout}, {gpu::kStagePixel, 0, 4});
  if (!x.apply_layout) {
    return false;
  }
  x.apply_pool = MakePool(8, {{kCombined, 2 * 8}});
  if (!x.apply_pool) {
    return false;
  }
  return pixel_module(k_xegtao_apply_frag, sizeof(k_xegtao_apply_frag), x.apply_pixel) &&
         pixel_module(k_xegtao_apply_ms_frag, sizeof(k_xegtao_apply_ms_frag), x.apply_pixel_ms) &&
         pixel_module(k_xegtao_debug_frag, sizeof(k_xegtao_debug_frag), x.debug_pixel);
}

bool Passes::State::CreateCortaoResources(ViewKind view) {
  XeGtao& x = xegtaos[view];
  const uint32_t w = x.extent.width, h = x.extent.height;
  if (!CreateImage(x.cortao_packed, gpu::TextureType::k2D, gpu::ViewType::k2D,
                   gpu::Format::kR32Uint, {w, h, 1}, 1,
                   gpu::kTextureStorage | gpu::kTextureSampled, gpu::kAspectColor, 0,
                   gpu::SampleCount::k1, XeGtao::kCortaoMips)) {
    return false;
  }
  for (uint32_t mip = 0; mip < XeGtao::kCortaoMips; mip++) {
    gpu::TextureViewDesc desc;
    desc.type = gpu::ViewType::k2D;
    desc.format = gpu::Format::kR32Uint;
    desc.base_mip = mip;
    desc.mips = 1;
    desc.layers = 1;
    x.cortao_mip_views[mip] = gpu_device->CreateView(x.cortao_packed.image, desc);
    if (!x.cortao_mip_views[mip]) {
      return false;
    }
  }
  x.cortao_table = MakeBuffer(sizeof(k_cortao_occluder_table_16),
                              gpu::kBufferStorage | gpu::kBufferCopyDest);
  if (!x.cortao_table) {
    return false;
  }
  gpu::SamplerDesc sampler_info;
  sampler_info.mag = sampler_info.min = gpu::Filter::kNearest;
  sampler_info.mip = gpu::MipFilter::kNearest;
  sampler_info.address_u = sampler_info.address_v = sampler_info.address_w =
      gpu::AddressMode::kClampToEdge;
  sampler_info.max_lod = gpu::SamplerDesc::kNoLodClamp;
  x.cortao_sampler = gpu_device->CreateSampler(sampler_info);
  if (!x.cortao_sampler) {
    return false;
  }
  constexpr gpu::BindingType kSampled = gpu::BindingType::kSampledTexture;
  constexpr gpu::BindingType kStorage = gpu::BindingType::kStorageTexture;
  constexpr gpu::BindingType kSamplerType = gpu::BindingType::kSampler;
  constexpr uint32_t kCompute = gpu::kStageCompute;
  // Prepass: depth, normals (sampled), the packed data's MIPs (storage).
  gpu::BindingDesc prepass[2 + XeGtao::kCortaoMips];
  prepass[0] = {0, kSampled, 1, kCompute};
  prepass[1] = {1, kSampled, 1, kCompute};
  for (uint32_t mip = 0; mip < XeGtao::kCortaoMips; mip++) {
    prepass[2 + mip] = {2 + mip, kStorage, 1, kCompute};
  }
  x.cortao_prepass_set_layout = gpu_device->CreateBindingLayout(prepass);
  // Main: the packed data, normals (sampled), the table (read-only buffer),
  // a sampler, the AO term (storage).
  x.cortao_main_set_layout =
      MakeBindingLayout({{0, kSampled, 1, kCompute},
                         {1, kSampled, 1, kCompute},
                         {2, gpu::BindingType::kStorageBuffer, 1, kCompute, true},
                         {3, kSamplerType, 1, kCompute},
                         {4, kStorage, 1, kCompute}});
  // Filter: the packed data, the AO term (sampled), a sampler, the result (storage).
  x.cortao_filter_set_layout = MakeBindingLayout({{0, kSampled, 1, kCompute},
                                                  {1, kSampled, 1, kCompute},
                                                  {2, kSamplerType, 1, kCompute},
                                                  {3, kStorage, 1, kCompute}});
  if (!x.cortao_prepass_set_layout || !x.cortao_main_set_layout || !x.cortao_filter_set_layout) {
    return false;
  }
  // Push constants: CORTAO's parameter structs (32, 80 and 16 bytes).
  x.cortao_prepass_layout = MakePipelineLayout({x.cortao_prepass_set_layout}, {kCompute, 0, 32});
  x.cortao_main_layout = MakePipelineLayout({x.cortao_main_set_layout}, {kCompute, 0, 80});
  x.cortao_filter_layout = MakePipelineLayout({x.cortao_filter_set_layout}, {kCompute, 0, 16});
  x.cortao_pool = MakePool(3, {{kSampled, 6},
                               {kStorage, XeGtao::kCortaoMips + 2},
                               {kSamplerType, 2},
                               {gpu::BindingType::kStorageBuffer, 1}});
  if (!x.cortao_prepass_layout || !x.cortao_main_layout || !x.cortao_filter_layout ||
      !x.cortao_pool) {
    return false;
  }
  x.cortao_prepass_set = gpu_device->AllocateSet(x.cortao_pool, x.cortao_prepass_set_layout);
  x.cortao_main_set = gpu_device->AllocateSet(x.cortao_pool, x.cortao_main_set_layout);
  x.cortao_filter_set = gpu_device->AllocateSet(x.cortao_pool, x.cortao_filter_set_layout);
  if (!x.cortao_prepass_set || !x.cortao_main_set || !x.cortao_filter_set) {
    return false;
  }
  // XeGTAO's images stay in GENERAL; so does the packed data.
  constexpr gpu::Layout kGeneral = gpu::Layout::kGeneral;
  std::vector<gpu::BindingWrite> writes;
  writes.push_back(TextureWrite(x.cortao_prepass_set, 0, x.depth.view, kSampled, nullptr, kGeneral));
  writes.push_back(
      TextureWrite(x.cortao_prepass_set, 1, x.normals.view, kSampled, nullptr, kGeneral));
  for (uint32_t mip = 0; mip < XeGtao::kCortaoMips; mip++) {
    writes.push_back(
        TextureWrite(x.cortao_prepass_set, 2 + mip, x.cortao_mip_views[mip], kStorage));
  }
  writes.push_back(
      TextureWrite(x.cortao_main_set, 0, x.cortao_packed.view, kSampled, nullptr, kGeneral));
  writes.push_back(TextureWrite(x.cortao_main_set, 1, x.normals.view, kSampled, nullptr, kGeneral));
  writes.push_back(BufferWrite(x.cortao_main_set, 2, x.cortao_table));
  writes.push_back(TextureWrite(x.cortao_main_set, 3, nullptr, kSamplerType, x.cortao_sampler));
  writes.push_back(TextureWrite(x.cortao_main_set, 4, x.ao[0].view, kStorage));
  writes.push_back(
      TextureWrite(x.cortao_filter_set, 0, x.cortao_packed.view, kSampled, nullptr, kGeneral));
  writes.push_back(TextureWrite(x.cortao_filter_set, 1, x.ao[0].view, kSampled, nullptr, kGeneral));
  writes.push_back(TextureWrite(x.cortao_filter_set, 2, nullptr, kSamplerType, x.cortao_sampler));
  writes.push_back(TextureWrite(x.cortao_filter_set, 3, x.ao[1].view, kStorage));
  gpu_device->WriteBindings(writes);
  auto compute = [&](const uint32_t* code, size_t size, gpu::PipelineLayout* layout,
                     gpu::Pipeline*& out) {
    gpu::Shader* module = MakeShader(gpu::kStageCompute, code, size);
    if (!module) {
      return false;
    }
    out = MakeCompute(module, layout);
    gpu_device->Destroy(module);
    return out != nullptr;
  };
  return compute(k_cortao_prepass_comp, sizeof(k_cortao_prepass_comp), x.cortao_prepass_layout,
                 x.cortao_prepass) &&
         compute(k_cortao_main_4_comp, sizeof(k_cortao_main_4_comp), x.cortao_main_layout,
                 x.cortao_main[0]) &&
         compute(k_cortao_main_8_comp, sizeof(k_cortao_main_8_comp), x.cortao_main_layout,
                 x.cortao_main[1]) &&
         compute(k_cortao_main_16_comp, sizeof(k_cortao_main_16_comp), x.cortao_main_layout,
                 x.cortao_main[2]) &&
         compute(k_cortao_main_32_comp, sizeof(k_cortao_main_32_comp), x.cortao_main_layout,
                 x.cortao_main[3]) &&
         compute(k_cortao_filter_comp, sizeof(k_cortao_filter_comp), x.cortao_filter_layout,
                 x.cortao_filter);
}

void Passes::State::RunCortao(gpu::CommandList* commands, ViewKind view,
                              const float tan_half_fov[2], float power) {
  XeGtao& x = xegtaos[view];
  const uint32_t w = x.extent.width, h = x.extent.height;
  auto barrier = [&] {
    commands->Barrier(gpu::kSyncComputeShader, gpu::kSyncComputeShader, {}, gpu::kAccessShaderWrite,
                      gpu::kAccessShaderRead | gpu::kAccessShaderWrite);
  };
  if (!x.cortao_table_loaded) {
    x.cortao_table_loaded = true;
    gpu::Layout layout = gpu::Layout::kUndefined;
    Transition(commands, x.cortao_packed.image, gpu::kAspectColor, layout, gpu::Layout::kGeneral);
    commands->UpdateBuffer(x.cortao_table, 0, sizeof(k_cortao_occluder_table_16),
                           k_cortao_occluder_table_16);
    commands->Barrier(gpu::kSyncTransfer, gpu::kSyncComputeShader, {}, gpu::kAccessTransferWrite,
                      gpu::kAccessShaderRead);
  }
  const uint32_t packed_resolution = w | (h << 16);
  const uint32_t seed = x.temporal < 1.0f ? (x.cortao_seed++) * 0x9E3779B9u : 0x12345678u;
  // Prepass: 1 / view z in, so CORTAO's linearization (1 / (d * 1 + 0)) gives z back.
  struct {
    uint32_t packed_resolution;
    float depth_scale, depth_offset;
    uint32_t random_seed, mip_count, padding[3];
  } prepass{packed_resolution, 1.0f, 0.0f, seed, XeGtao::kCortaoMips, {}};
  static_assert(sizeof(prepass) == 32);
  commands->BindPipeline(x.cortao_prepass);
  commands->BindSets(gpu::BindPoint::kCompute, x.cortao_prepass_layout, 0,
                     {&x.cortao_prepass_set, 1});
  commands->PushConstants(x.cortao_prepass_layout, gpu::kStageCompute, 0, sizeof(prepass),
                          &prepass);
  commands->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
  barrier();
  // Main pass: populateMainPassParameters for a centered perspective, y
  // flipped (texture coordinates go down, view y up).
  const float tan_x = tan_half_fov[0], tan_y = tan_half_fov[1];
  const float proj_x = 1.0f / tan_x, proj_y = 1.0f / tan_y;
  // maxScreenspaceRadiusHeightRatio 0.3 (CORTAO's default 0.2): a car close to
  // the camera needs the wider reach for the shadow under its bumper.
  // compile_xegtao.py gives XeGTAO's main pass the same cap.
  const float max_apparent = tan_y * 0.3f * 2.0f;
  struct {
    uint32_t packed_resolution, random_seed;
    float normal_bias, radius;
    float unproject[4];
    float projection[4];
    float max_apparent_circle_radius_coefficient, mip_bias, inverse_max_slope_compensation,
        backface_threshold;
    float backface_boost;
    uint32_t padding[3];
  } main_pass{packed_resolution,
              seed,
              tan_x / float(w) * std::sqrt(2.0f),
              // Half XeGTAO's reach: over the same radius CORTAO's occlusion
              // spreads about twice as far across the scenery.
              x.radius * XE_GTAO_DEFAULT_RADIUS_MULTIPLIER * XeGtao::kCortaoRadius,
              {2.0f * tan_x, -2.0f * tan_y, -tan_x, tan_y},
              {0.5f * proj_x, -0.5f * proj_y, -0.5f, -0.5f},
              max_apparent / std::sqrt(max_apparent * max_apparent + 1.0f),
              std::log2(proj_y * float(h) * 0.5f) - 4.0f,  // mipBias -4
              1.0f / 4.0f,                                // maxSlopeCompensation 4
              0.5f,                                       // backfaceThreshold
              std::clamp(float(SBX_GET(cortao_backface_boost)), 0.0f, 1.0f),
              // SBX's (sbx_cortao_main.comp): the plane bias, the visibility power.
              {std::bit_cast<uint32_t>(XeGtao::plane_bias), std::bit_cast<uint32_t>(power), 0}};
  static_assert(sizeof(main_pass) == 80);
  commands->BindPipeline(x.cortao_main[std::clamp(x.quality, 0, 3)]);
  commands->BindSets(gpu::BindPoint::kCompute, x.cortao_main_layout, 0, {&x.cortao_main_set, 1});
  commands->PushConstants(x.cortao_main_layout, gpu::kStageCompute, 0, sizeof(main_pass),
                          &main_pass);
  commands->Dispatch((w + 15) / 16, (h + 15) / 16, 1);
  barrier();
  // Filter: ao[0] into ao[1], each thread a 2x2 block.
  struct {
    uint32_t packed_resolution;
    float depth_sensitivity, normal_sensitivity;
    uint32_t padding;
  } filter{packed_resolution, 512.0f, 128.0f, 0};
  static_assert(sizeof(filter) == 16);
  commands->BindPipeline(x.cortao_filter);
  commands->BindSets(gpu::BindPoint::kCompute, x.cortao_filter_layout, 0,
                     {&x.cortao_filter_set, 1});
  commands->PushConstants(x.cortao_filter_layout, gpu::kStageCompute, 0, sizeof(filter), &filter);
  commands->Dispatch((w + 15) / 16, (h + 15) / 16, 1);
  barrier();
  x.final_ao = 1;
}

void Passes::State::ApplyXeGTAO(gpu::CommandList* commands, Target& main, ViewKind view) {
  timings::GpuScope timed(commands, timings::kAo);  // F3
  XeGtao& x = xegtaos[view];
  const DepthMotion& g = depth_motions[view];
  const char* name = kViewNames[view];
  if (x.applied_frame == frame_serial) {
    return;  // once a frame
  }
  if (!g.ready || g.built_frame != frame_serial) {
    if (!x.logged_no_depth_motion) {
      x.logged_no_depth_motion = true;
      SBX_LOG_INFO_IF(native_renderer_log_details,
                      "renderer: ao: a {} frame without its depth and motion (see their "
                      "log lines); skipped until one has them",
                      name);
    }
    return;
  }
  if (!x.tried) {
    x.tried = true;
    x.ready = CreateXeGTAOResources(view, g.extent);
    if (x.ready) {
      SBX_LOG_INFO_IF(native_renderer_log_details,
                      "renderer: ao: ambient occlusion ({}x{}) on the {}",
                      g.extent.width, g.extent.height, name);
    } else {
      SBX_LOG_ERROR("renderer: ao: couldn't create the {}'s resources; off there",
                    name);
    }
  }
  if (!x.ready || g.extent.width != x.extent.width || g.extent.height != x.extent.height) {
    return;
  }
  const uint32_t w = x.extent.width, h = x.extent.height;
  XeGTAO::GTAOSettings settings;
  settings.QualityLevel = x.quality;
  settings.DenoisePasses = x.denoise;
  settings.Radius = x.radius;
  XeGTAO::GTAOConstants constants{};
  // The game's projection is row-vector (D3D style), stored row by row.
  XeGTAO::GTAOUpdateConstants(constants, int(w), int(h), settings, g.projection, true, 0);
  static_assert(sizeof(constants) == 96);
  // With history the noise cycles over 64 frames and averages out; without, it stays put.
  const bool temporal = x.temporal < 1.0f;
  constants.NoiseIndex = temporal ? int32_t(x.noise_frame++ % 64) : 0;
  constants.Padding0 = x.plane_bias;  // unused by XeGTAO; our plane bias
  const bool has_history = temporal && x.history_frame != 0 &&
                           x.history_frame + 1 == frame_serial && !CameraCutFrame();

  EndRendering(commands);
  if (!x.layouts_set) {
    x.layouts_set = true;
    Image* images[9] = {&x.depth,       &x.normals,  &x.edges,
                        &x.ao[0],       &x.ao[1],    &x.history[0],
                        &x.history[1],  &x.ao_depth, &x.no_ao};
    for (Image* image : images) {
      gpu::Layout layout = gpu::Layout::kUndefined;
      Transition(commands, image->image, gpu::kAspectColor, layout, gpu::Layout::kGeneral);
    }
  }
  auto barrier = [&] {
    commands->Barrier(gpu::kSyncComputeShader, gpu::kSyncComputeShader, {}, gpu::kAccessShaderWrite,
                      gpu::kAccessShaderRead | gpu::kAccessShaderWrite);
  };
  auto bind = [&](uint32_t set) {
    commands->BindSets(gpu::BindPoint::kCompute, x.layout, 0, {&x.sets[set], 1});
  };
  // AO depth first: the normals target's view distances over the view's
  // depth (shaders/xegtao/xegtao_depth.comp).
  {
    NormalsTarget* targets = NormalsFor(&main);
    gpu::TextureView* key = targets ? targets->image.view : nullptr;
    auto [it, added] = x.depth_sets.try_emplace(key, nullptr);
    if (added) {
      it->second = gpu_device->AllocateSet(x.depth_pool, x.depth_set_layout);
      if (!it->second) {
        SBX_LOG_ERROR("renderer: ao: no depth descriptor set for the {}", name);
      } else {
        gpu::TextureView* const views[4] = {g.depth.view, key, x.ao_depth.view, x.no_ao.view};
        gpu::BindingWrite writes[4];
        uint32_t count = 0;
        for (uint32_t i = 0; i < 4; i++) {
          if (i == 1 && key == nullptr) {
            continue;  // not read without a normals target
          }
          writes[count++] =
              i >= 2 ? TextureWrite(it->second, i, views[i], gpu::BindingType::kStorageTexture)
                     : TextureWrite(it->second, i, views[i]);
        }
        gpu_device->WriteBindings({writes, count});
      }
    }
    gpu::Pipeline* pipeline = !targets ? x.depth_pipeline
                              : targets->samples != gpu::SampleCount::k1
                                  ? x.depth_pipeline_normals_ms
                                  : x.depth_pipeline_normals;
    if (it->second && pipeline) {
      if (targets) {
        Transition(commands, targets->image.image, gpu::kAspectColor, targets->layout,
                   gpu::Layout::kShaderRead);
      }
      const float unpack[2] = {constants.DepthUnpackConsts.x, constants.DepthUnpackConsts.y};
      commands->BindPipeline(pipeline);
      commands->BindSets(gpu::BindPoint::kCompute, x.depth_layout, 0, {&it->second, 1});
      commands->PushConstants(x.depth_layout, gpu::kStageCompute, 0, sizeof(unpack), unpack);
      commands->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
      barrier();
    }
  }
  bind(0);
  commands->PushConstants(x.layout, gpu::kStageCompute, 0, sizeof(constants), &constants);
  constexpr uint32_t kGroup = XE_GTAO_NUMTHREADS_X;  // 8x8 threads
  static_assert(XE_GTAO_NUMTHREADS_X == XE_GTAO_NUMTHREADS_Y);
  // Depth MIPs: 2x2 pixels a thread.
  commands->BindPipeline(x.pipelines[0]);
  commands->Dispatch((w + 15) / 16, (h + 15) / 16, 1);
  // Normals from depth; no barrier needed before it.
  commands->BindPipeline(x.pipelines[1]);
  commands->Dispatch((w + kGroup - 1) / kGroup, (h + kGroup - 1) / kGroup, 1);
  barrier();
  // Material normals merged over them where written.
  if (NormalsTarget* normals = NormalsFor(&main)) {
    if (MergeNormals(commands, view, *normals, w, h, constants.CameraTanHalfFOV.x,
                     constants.CameraTanHalfFOV.y)) {
      barrier();
      // MergeNormals bound its own set and constants.
      bind(0);
      commands->PushConstants(x.layout, gpu::kStageCompute, 0, sizeof(constants), &constants);
    }
  }
  if (cortao && !x.cortao_tried) {
    x.cortao_tried = true;
    x.cortao_ready = CreateCortaoResources(view);
    if (!x.cortao_ready) {
      SBX_LOG_ERROR("renderer: cortao: couldn't create the {}'s resources; XeGTAO there", name);
    }
  }
  if (cortao && x.cortao_ready) {
    const float tan_half_fov[2] = {constants.CameraTanHalfFOV.x, constants.CameraTanHalfFOV.y};
    RunCortao(commands, view, tan_half_fov, constants.FinalValuePower);
  } else {
    commands->BindPipeline(x.pipelines[2 + x.quality]);
    commands->Dispatch((w + kGroup - 1) / kGroup, (h + kGroup - 1) / kGroup, 1);
    barrier();
    // Without denoising, one pass still writes the final term.
    const uint32_t passes = uint32_t(std::max(x.denoise, 1));
    for (uint32_t pass = 0; pass < passes; pass++) {
      bind(pass % 2);  // reads ao[pass % 2], writes the other
      commands->BindPipeline(x.pipelines[pass + 1 == passes ? 7 : 6]);
      commands->Dispatch((w + 2 * kGroup - 1) / (2 * kGroup), (h + kGroup - 1) / kGroup, 1);
      barrier();
    }
    x.final_ao = passes % 2;
  }
  // Temporal: the final term blended into last frame's history.
  const uint32_t read = x.history_read, written = 1 - read;
  commands->BindPipeline(x.temporal_pipeline);
  commands->BindSets(gpu::BindPoint::kCompute, x.temporal_layout, 0,
                     {&x.temporal_sets[x.final_ao][read], 1});
  struct {
    float current_weight;
    float depth_tolerance;
    int32_t has_history;
  } temporal_constants{temporal ? HistoryWeight(std::max(x.temporal, 0.01f), frame_ms) : 1.0f,
                       XeGtao::kHistoryDepthTolerance, has_history ? 1 : 0};
  static_assert(sizeof(temporal_constants) == 12);
  commands->PushConstants(x.temporal_layout, gpu::kStageCompute, 0, sizeof(temporal_constants),
                          &temporal_constants);
  commands->Dispatch((w + kGroup - 1) / kGroup, (h + kGroup - 1) / kGroup, 1);
  x.history_read = written;
  x.history_frame = frame_serial;
  // History visible to the apply's pixel shader; earlier main-view drawing done first.
  commands->Barrier(gpu::kSyncComputeShader | gpu::kSyncColorOutput,
                    gpu::kSyncPixelShader | gpu::kSyncColorOutput, {},
                    gpu::kAccessShaderWrite | gpu::kAccessColorWrite,
                    gpu::kAccessShaderRead | gpu::kAccessColorRead | gpu::kAccessColorWrite);

  // --ssgi: the bounce from the view as drawn, before the AO darkens it.
  const float ndc_to_view[4] = {constants.NDCToViewMul.x, constants.NDCToViewMul.y,
                                constants.NDCToViewAdd.x, constants.NDCToViewAdd.y};
  const bool ssgi = SBX_GET(ssgi) && TraceSsgi(commands, main, view, ndc_to_view);

  // Applied to every sample under the light target's light:
  // color * ao + light * (1 - ao), with ao as the output alpha; color alpha kept.
  NormalsTarget* targets = NormalsFor(&main);
  gpu::TextureView* light_view = nullptr;
  bool light_multisampled = false;
  if (targets) {
    Transition(commands, targets->light.image, gpu::kAspectColor, targets->light_layout,
               gpu::Layout::kShaderRead);
    light_view = targets->light.view;
    light_multisampled = targets->samples != gpu::SampleCount::k1;
  } else {
    if (!no_light_ready) {
      no_light_ready = MakeNoLight(commands);
    }
    light_view = no_light_ready ? no_light.view : nullptr;
  }
  auto [it, added] =
      x.apply_pipelines.try_emplace({main.format, main.samples, light_multisampled}, nullptr);
  if (added) {
    gpu::BlendState blend;
    blend.enable = true;
    blend.src_color = gpu::BlendFactor::kOne;
    blend.dst_color = gpu::BlendFactor::kSrcAlpha;
    blend.color_op = gpu::BlendOp::kAdd;
    blend.src_alpha = gpu::BlendFactor::kZero;
    blend.dst_alpha = gpu::BlendFactor::kOne;
    blend.alpha_op = gpu::BlendOp::kAdd;
    blend.write_mask = gpu::kWriteR | gpu::kWriteG | gpu::kWriteB;
    it->second = MakeFullscreenPipeline(light_multisampled ? x.apply_pixel_ms : x.apply_pixel,
                                        x.apply_layout, main.format, main.samples, 1, nullptr,
                                        &blend);
    if (!it->second) {
      SBX_LOG_ERROR("renderer: ao: couldn't create the apply pipeline for format {}",
                    gpu::FormatName(main.format));
    }
  }
  gpu::BindingSet* apply_set = nullptr;
  if (light_view) {
    auto [set_it, set_added] = x.apply_light_sets.try_emplace({written, light_view}, nullptr);
    if (set_added) {
      set_it->second = gpu_device->AllocateSet(x.apply_pool, x.apply_set_layout);
      if (set_it->second) {
        Write({CombinedWrite(set_it->second, 0, x.history[written].view, resolve_sampler,
                             gpu::Layout::kGeneral),
               CombinedWrite(set_it->second, 1, light_view, resolve_sampler)});
      } else {
        SBX_LOG_ERROR("renderer: ao: no descriptor set for the {}'s apply", name);
      }
    }
    apply_set = set_it->second;
  }
  if (it->second && apply_set && x.strength > 0) {
    const gpu::Extent2D extent{std::min(w, main.extent.width), std::min(h, main.extent.height)};
    DrawIntoMainView(commands, main, extent, it->second, apply_set, &x.strength,
                     sizeof(x.strength), x.apply_layout);
  }
  if (ssgi) {
    ApplySsgi(commands, main, view);
  }
  x.applied_frame = frame_serial;
}

bool Passes::State::MergeNormals(gpu::CommandList* commands, ViewKind view, NormalsTarget& normals,
                                 uint32_t w, uint32_t h, float tan_half_x, float tan_half_y) {
  XeGtao& x = xegtaos[view];
  const DepthMotion& g = depth_motions[view];
  auto [it, added] = x.merge_sets.try_emplace(normals.image.view, nullptr);
  if (added) {
    it->second = gpu_device->AllocateSet(x.merge_pool, x.merge_set_layout);
    if (!it->second) {
      SBX_LOG_ERROR("renderer: ao: no descriptor set for the {}'s normals target",
                    kViewNames[view]);
    } else {
      Write({TextureWrite(it->second, 0, normals.image.view),
             TextureWrite(it->second, 1, x.normals.view, gpu::BindingType::kStorageTexture),
             TextureWrite(it->second, 2, x.depth_mip_views[0], gpu::BindingType::kStorageTexture)});
    }
  }
  const bool multisampled = normals.samples != gpu::SampleCount::k1;
  gpu::Pipeline* pipeline = multisampled ? x.merge_pipeline_ms : x.merge_pipeline;
  if (!it->second || !pipeline) {
    return false;
  }
  if (!x.logged_normals) {
    x.logged_normals = true;
    SBX_LOG_INFO_IF(native_renderer_log_details,
                    "renderer: ao: the {}'s materials' normals ({} samples) merged over "
                    "the ones from depth",
                    kViewNames[view], int(normals.samples));
  }
  Transition(commands, normals.image.image, gpu::kAspectColor, normals.layout,
             gpu::Layout::kShaderRead);
  // World to XeGTAO view space: the game's view is row-vector, so column j of
  // its rotation is view axis j; z flipped to point away from the eye if the
  // projection looks down -z (w = -z there).
  struct {
    float rows[3][4];
    float tan_half[2];
    float pixel_size[2];
  } c{};
  static_assert(sizeof(c) == 64);
  const float z_sign = g.projection[2 * 4 + 3] < 0.0f ? -1.0f : 1.0f;
  for (int j = 0; j < 3; j++) {
    for (int i = 0; i < 3; i++) {
      c.rows[j][i] = g.view[i * 4 + j] * (j == 2 ? z_sign : 1.0f);
    }
  }
  c.tan_half[0] = tan_half_x;
  c.tan_half[1] = tan_half_y;
  c.pixel_size[0] = 1.0f / float(w);
  c.pixel_size[1] = 1.0f / float(h);
  commands->BindPipeline(pipeline);
  commands->BindSets(gpu::BindPoint::kCompute, x.merge_layout, 0, {&it->second, 1});
  commands->PushConstants(x.merge_layout, gpu::kStageCompute, 0, sizeof(c), &c);
  commands->Dispatch((w + 7) / 8, (h + 7) / 8, 1);
  return true;
}

// A view's depth and motion back to unmade (its size changed); the next
// frame makes them again.
void Passes::State::ReleaseDepthMotion(ViewKind view) {
  DepthMotion& g = depth_motions[view];
  for (Image* image : {&g.depth, &g.velocity, &g.upscale_depth, &g.ids, &g.ids_depth}) {
    FreeImage(*image);
  }
  for (gpu::Pipeline** pipeline : {&g.build_pipeline, &g.build_pipeline_ms}) {
    gpu::DestroyAndClear(gpu_device, *pipeline);
  }
  for (gpu::Shader** shader : {&g.build_pixel, &g.build_pixel_ms}) {
    gpu::DestroyAndClear(gpu_device, *shader);
  }
  gpu::DestroyAndClear(gpu_device, g.build_layout);
  gpu::DestroyAndClear(gpu_device, g.build_set_layout);
  g = DepthMotion{};
}

// A view's AO back to unmade (its size changed), its settings kept.
bool Passes::State::CreateSsgiResources(ViewKind view, const Target& main) {
  XeGtao& x = xegtaos[view];
  const uint32_t w = x.extent.width, h = x.extent.height;
  x.ssgi_half = {std::max((w + 1) / 2, 1u), std::max((h + 1) / 2, 1u)};
  constexpr uint32_t kStored = gpu::kTextureStorage | gpu::kTextureSampled;
  if (!CreateImage(x.ssgi_radiance, gpu::TextureType::k2D, gpu::ViewType::k2D,
                   gpu::Format::kR16G16B16A16Float, {w, h, 1}, 1,
                   gpu::kTextureSampled | gpu::kTextureCopyDest, gpu::kAspectColor) ||
      !CreateImage(x.ssgi_bounce, gpu::TextureType::k2D, gpu::ViewType::k2D,
                   gpu::Format::kR16G16B16A16Float, {x.ssgi_half.width, x.ssgi_half.height, 1},
                   1, kStored, gpu::kAspectColor)) {
    return false;
  }
  for (Image& history : x.ssgi_history) {
    if (!CreateImage(history, gpu::TextureType::k2D, gpu::ViewType::k2D,
                     gpu::Format::kR16G16B16A16Float,
                     {x.ssgi_half.width, x.ssgi_half.height, 1}, 1, kStored, gpu::kAspectColor)) {
      return false;
    }
  }
  gpu::SamplerDesc linear;
  linear.mag = linear.min = gpu::Filter::kLinear;
  linear.address_u = linear.address_v = linear.address_w = gpu::AddressMode::kClampToEdge;
  x.ssgi_linear = gpu_device->CreateSampler(linear);
  constexpr auto kCombined = gpu::BindingType::kCombinedTextureSampler;
  constexpr auto kSampled = gpu::BindingType::kSampledTexture;
  constexpr auto kStorage = gpu::BindingType::kStorageTexture;
  x.ssgi_trace_set_layout = MakeBindingLayout({{0, kSampled, 1, gpu::kStageCompute},
                                               {1, kSampled, 1, gpu::kStageCompute},
                                               {2, kCombined, 1, gpu::kStageCompute},
                                               {3, kStorage, 1, gpu::kStageCompute}});
  x.ssgi_temporal_set_layout = MakeBindingLayout({{0, kCombined, 1, gpu::kStageCompute},
                                                  {1, kCombined, 1, gpu::kStageCompute},
                                                  {2, kCombined, 1, gpu::kStageCompute},
                                                  {3, kStorage, 1, gpu::kStageCompute}});
  x.ssgi_apply_set_layout = MakeBindingLayout(
      {{0, kCombined, 1, gpu::kStagePixel}, {1, kCombined, 1, gpu::kStagePixel}});
  if (!x.ssgi_linear || !x.ssgi_trace_set_layout || !x.ssgi_temporal_set_layout ||
      !x.ssgi_apply_set_layout) {
    return false;
  }
  x.ssgi_trace_layout = MakePipelineLayout({x.ssgi_trace_set_layout}, {gpu::kStageCompute, 0, 32});
  x.ssgi_temporal_layout =
      MakePipelineLayout({x.ssgi_temporal_set_layout}, {gpu::kStageCompute, 0, 8});
  x.ssgi_apply_layout = MakePipelineLayout({x.ssgi_apply_set_layout}, {gpu::kStagePixel, 0, 16});
  x.ssgi_pool = MakePool(5, {{kSampled, 2}, {kCombined, 12}, {kStorage, 3}});
  if (!x.ssgi_trace_layout || !x.ssgi_temporal_layout || !x.ssgi_apply_layout || !x.ssgi_pool) {
    return false;
  }
  x.ssgi_trace_set = gpu_device->AllocateSet(x.ssgi_pool, x.ssgi_trace_set_layout);
  for (uint32_t i = 0; i < 2; i++) {
    x.ssgi_temporal_sets[i] = gpu_device->AllocateSet(x.ssgi_pool, x.ssgi_temporal_set_layout);
    x.ssgi_apply_sets[i] = gpu_device->AllocateSet(x.ssgi_pool, x.ssgi_apply_set_layout);
    if (!x.ssgi_temporal_sets[i] || !x.ssgi_apply_sets[i]) {
      return false;
    }
  }
  if (!x.ssgi_trace_set) {
    return false;
  }
  const DepthMotion& g = depth_motions[view];
  constexpr gpu::Layout kGeneral = gpu::Layout::kGeneral;
  std::vector<gpu::BindingWrite> writes = {
      TextureWrite(x.ssgi_trace_set, 0, x.depth.view, kSampled, nullptr, kGeneral),
      TextureWrite(x.ssgi_trace_set, 1, x.normals.view, kSampled, nullptr, kGeneral),
      CombinedWrite(x.ssgi_trace_set, 2, x.ssgi_radiance.view, x.ssgi_linear),
      TextureWrite(x.ssgi_trace_set, 3, x.ssgi_bounce.view, kStorage, nullptr, kGeneral)};
  for (uint32_t i = 0; i < 2; i++) {
    // Reads history[i], writes the other; the apply reads history[i].
    gpu::BindingSet* t = x.ssgi_temporal_sets[i];
    writes.push_back(CombinedWrite(t, 0, x.ssgi_bounce.view, resolve_sampler, kGeneral));
    writes.push_back(CombinedWrite(t, 1, g.velocity.view, x.ssgi_linear));
    writes.push_back(CombinedWrite(t, 2, x.ssgi_history[i].view, x.ssgi_linear, kGeneral));
    writes.push_back(TextureWrite(t, 3, x.ssgi_history[1 - i].view, kStorage, nullptr, kGeneral));
    writes.push_back(
        CombinedWrite(x.ssgi_apply_sets[i], 0, x.ssgi_history[i].view, x.ssgi_linear, kGeneral));
    writes.push_back(CombinedWrite(x.ssgi_apply_sets[i], 1, x.ssgi_radiance.view,
                                   resolve_sampler));
  }
  gpu_device->WriteBindings(writes);
  gpu::Shader* trace =
      MakeShader(gpu::kStageCompute, k_ssgi_trace_comp, sizeof(k_ssgi_trace_comp));
  gpu::Shader* temporal =
      MakeShader(gpu::kStageCompute, k_ssgi_temporal_comp, sizeof(k_ssgi_temporal_comp));
  x.ssgi_apply_pixel =
      MakeShader(gpu::kStagePixel, k_ssgi_apply_frag, sizeof(k_ssgi_apply_frag));
  if (!trace || !temporal || !x.ssgi_apply_pixel) {
    return false;
  }
  x.ssgi_trace = MakeCompute(trace, x.ssgi_trace_layout);
  x.ssgi_temporal = MakeCompute(temporal, x.ssgi_temporal_layout);
  gpu_device->Destroy(trace);
  gpu_device->Destroy(temporal);
  (void)main;
  return x.ssgi_trace && x.ssgi_temporal;
}

bool Passes::State::TraceSsgi(gpu::CommandList* commands, Target& main, ViewKind view,
                              const float ndc_to_view[4]) {
  XeGtao& x = xegtaos[view];
  if (!x.ssgi_tried) {
    x.ssgi_tried = true;
    x.ssgi_ready = CreateSsgiResources(view, main);
    if (!x.ssgi_ready) {
      SBX_LOG_ERROR("renderer: ssgi: couldn't create the {}'s resources; off there",
                    kViewNames[view]);
    }
  }
  if (!x.ssgi_ready) {
    return false;
  }
  const uint32_t w = x.extent.width, h = x.extent.height;
  EndRendering(commands);
  if (!x.ssgi_layouts_set) {
    x.ssgi_layouts_set = true;
    for (Image* image : {&x.ssgi_bounce, &x.ssgi_history[0], &x.ssgi_history[1]}) {
      gpu::Layout layout = gpu::Layout::kUndefined;
      Transition(commands, image->image, gpu::kAspectColor, layout, gpu::Layout::kGeneral);
    }
  }
  // The view's light, before the AO.
  Transition(commands, main.image.image, gpu::kAspectColor, main.layout, gpu::Layout::kCopySource);
  Transition(commands, x.ssgi_radiance.image, gpu::kAspectColor, x.ssgi_radiance_layout,
             gpu::Layout::kCopyDest);
  gpu::TextureCopy copy;
  copy.src = copy.dst = {gpu::kAspectColor, 0, 0, 1};
  copy.extent = {std::min(w, main.extent.width), std::min(h, main.extent.height), 1};
  if (main.samples == gpu::SampleCount::k1 && main.format == gpu::Format::kR16G16B16A16Float) {
    commands->CopyTexture(main.image.image, gpu::Layout::kCopySource, x.ssgi_radiance.image,
                          gpu::Layout::kCopyDest, {&copy, 1});
  } else if (main.format == gpu::Format::kR16G16B16A16Float) {
    commands->ResolveTexture(main.image.image, gpu::Layout::kCopySource, x.ssgi_radiance.image,
                             gpu::Layout::kCopyDest, copy.src, copy.dst, copy.src_offset,
                             copy.dst_offset, copy.extent);
  } else {
    gpu::TextureBlit blit;
    blit.src_offsets[1] = blit.dst_offsets[1] = {int32_t(copy.extent.width),
                                                 int32_t(copy.extent.height), 1};
    if (main.samples != gpu::SampleCount::k1) {
      Transition(commands, x.ssgi_radiance.image, gpu::kAspectColor, x.ssgi_radiance_layout,
                 gpu::Layout::kShaderRead);
      return false;  // another format with MSAA: not taken
    }
    commands->BlitTexture(main.image.image, gpu::Layout::kCopySource, x.ssgi_radiance.image,
                          gpu::Layout::kCopyDest, {&blit, 1}, gpu::Filter::kNearest);
  }
  Transition(commands, x.ssgi_radiance.image, gpu::kAspectColor, x.ssgi_radiance_layout,
             gpu::Layout::kShaderRead);
  // The bounce.
  struct {
    float mul[2], add[2], pixel_size[2];
    float radius;
    uint32_t frame;
  } trace_constants{{ndc_to_view[0], ndc_to_view[1]},
                    {ndc_to_view[2], ndc_to_view[3]},
                    {1.0f / float(w), 1.0f / float(h)},
                    XeGtao::kSsgiRadius,
                    x.ssgi_noise++};
  static_assert(sizeof(trace_constants) == 32);
  commands->BindPipeline(x.ssgi_trace);
  commands->BindSets(gpu::BindPoint::kCompute, x.ssgi_trace_layout, 0, {&x.ssgi_trace_set, 1});
  commands->PushConstants(x.ssgi_trace_layout, gpu::kStageCompute, 0, sizeof(trace_constants),
                          &trace_constants);
  commands->Dispatch((x.ssgi_half.width + 7) / 8, (x.ssgi_half.height + 7) / 8, 1);
  commands->Barrier(gpu::kSyncComputeShader, gpu::kSyncComputeShader, {}, gpu::kAccessShaderWrite,
                    gpu::kAccessShaderRead | gpu::kAccessShaderWrite);
  // Its history.
  const bool has_history = x.ssgi_frame != 0 && x.ssgi_frame + 1 == frame_serial &&
                           !CameraCutFrame();
  struct {
    float current_weight;
    int32_t has_history;
  } temporal_constants{HistoryWeight(0.1f, frame_ms), has_history ? 1 : 0};
  commands->BindPipeline(x.ssgi_temporal);
  commands->BindSets(gpu::BindPoint::kCompute, x.ssgi_temporal_layout, 0,
                     {&x.ssgi_temporal_sets[x.ssgi_read], 1});
  commands->PushConstants(x.ssgi_temporal_layout, gpu::kStageCompute, 0,
                          sizeof(temporal_constants), &temporal_constants);
  commands->Dispatch((x.ssgi_half.width + 7) / 8, (x.ssgi_half.height + 7) / 8, 1);
  x.ssgi_read = 1 - x.ssgi_read;  // what was written
  x.ssgi_frame = frame_serial;
  commands->Barrier(gpu::kSyncComputeShader, gpu::kSyncPixelShader | gpu::kSyncComputeShader, {},
                    gpu::kAccessShaderWrite, gpu::kAccessShaderRead);
  return true;
}

void Passes::State::ApplySsgi(gpu::CommandList* commands, Target& main, ViewKind view) {
  timings::GpuScope timed(commands, timings::kSsgi);  // F3
  XeGtao& x = xegtaos[view];
  const float strength = XeGtao::kSsgiStrength;
  gpu::Pipeline*& pipeline = x.ssgi_apply[{main.format, main.samples}];
  if (!pipeline) {
    gpu::BlendState blend;
    blend.enable = true;
    blend.src_color = gpu::BlendFactor::kOne;
    blend.dst_color = gpu::BlendFactor::kOne;
    blend.color_op = gpu::BlendOp::kAdd;
    blend.src_alpha = gpu::BlendFactor::kZero;
    blend.dst_alpha = gpu::BlendFactor::kOne;
    blend.alpha_op = gpu::BlendOp::kAdd;
    blend.write_mask = gpu::kWriteR | gpu::kWriteG | gpu::kWriteB;
    pipeline = MakeFullscreenPipeline(x.ssgi_apply_pixel, x.ssgi_apply_layout, main.format,
                                      main.samples, 1, nullptr, &blend);
    if (!pipeline) {
      return;
    }
  }
  const uint32_t w = x.extent.width, h = x.extent.height;
  struct {
    float pixel_size[2];
    float strength;
    int32_t debug;
  } constants{{1.0f / float(w), 1.0f / float(h)}, strength, 0};
  const gpu::Extent2D extent{std::min(w, main.extent.width), std::min(h, main.extent.height)};
  DrawIntoMainView(commands, main, extent, pipeline, x.ssgi_apply_sets[x.ssgi_read], &constants,
                   sizeof(constants), x.ssgi_apply_layout);
}

void Passes::State::ReleaseXeGtao(ViewKind view) {
  XeGtao& x = xegtaos[view];
  for (gpu::TextureView*& v : x.depth_mip_views) {
    gpu::DestroyAndClear(gpu_device, v);
  }
  for (gpu::TextureView*& v : x.cortao_mip_views) {
    gpu::DestroyAndClear(gpu_device, v);
  }
  for (Image* image : {&x.depth, &x.normals, &x.edges, &x.ao[0], &x.ao[1], &x.ao_depth, &x.no_ao,
                       &x.history[0], &x.history[1], &x.cortao_packed, &x.ssgi_radiance,
                       &x.ssgi_bounce, &x.ssgi_history[0], &x.ssgi_history[1]}) {
    FreeImage(*image);
  }
  for (auto* pipelines : {&x.ssgi_apply, &x.ssgi_debug}) {
    for (auto& [key, pipeline] : *pipelines) {
      gpu::DestroyAndClear(gpu_device, pipeline);
    }
  }
  for (gpu::Pipeline** pipeline : {&x.ssgi_trace, &x.ssgi_temporal}) {
    gpu::DestroyAndClear(gpu_device, *pipeline);
  }
  gpu::DestroyAndClear(gpu_device, x.ssgi_apply_pixel);
  for (gpu::PipelineLayout** layout :
       {&x.ssgi_trace_layout, &x.ssgi_temporal_layout, &x.ssgi_apply_layout}) {
    gpu::DestroyAndClear(gpu_device, *layout);
  }
  for (gpu::BindingLayout** layout :
       {&x.ssgi_trace_set_layout, &x.ssgi_temporal_set_layout, &x.ssgi_apply_set_layout}) {
    gpu::DestroyAndClear(gpu_device, *layout);
  }
  gpu::DestroyAndClear(gpu_device, x.ssgi_pool);
  gpu::DestroyAndClear(gpu_device, x.ssgi_linear);
  FreeBuffer(x.cortao_table);
  for (gpu::Pipeline*& pipeline : x.pipelines) {
    gpu::DestroyAndClear(gpu_device, pipeline);
  }
  for (gpu::Pipeline*& pipeline : x.cortao_main) {
    gpu::DestroyAndClear(gpu_device, pipeline);
  }
  for (auto& [key, pipeline] : x.apply_pipelines) {
    gpu::DestroyAndClear(gpu_device, pipeline);
  }
  for (auto& [key, pipeline] : x.debug_pipelines) {
    gpu::DestroyAndClear(gpu_device, pipeline);
  }
  for (gpu::Pipeline** pipeline :
       {&x.depth_pipeline, &x.depth_pipeline_normals, &x.depth_pipeline_normals_ms,
        &x.temporal_pipeline, &x.cortao_prepass, &x.cortao_filter, &x.merge_pipeline,
        &x.merge_pipeline_ms}) {
    gpu::DestroyAndClear(gpu_device, *pipeline);
  }
  for (gpu::Shader** shader : {&x.apply_pixel, &x.debug_pixel, &x.apply_pixel_ms}) {
    gpu::DestroyAndClear(gpu_device, *shader);
  }
  for (gpu::PipelineLayout** layout :
       {&x.depth_layout, &x.layout, &x.temporal_layout, &x.debug_layout, &x.cortao_prepass_layout,
        &x.cortao_main_layout, &x.cortao_filter_layout, &x.merge_layout, &x.apply_layout}) {
    gpu::DestroyAndClear(gpu_device, *layout);
  }
  for (gpu::BindingLayout** layout :
       {&x.depth_set_layout, &x.set_layout, &x.temporal_set_layout, &x.debug_set_layout,
        &x.cortao_prepass_set_layout, &x.cortao_main_set_layout, &x.cortao_filter_set_layout,
        &x.merge_set_layout, &x.apply_set_layout}) {
    gpu::DestroyAndClear(gpu_device, *layout);
  }
  for (gpu::BindingPool** pool :
       {&x.depth_pool, &x.pool, &x.cortao_pool, &x.merge_pool, &x.apply_pool}) {
    gpu::DestroyAndClear(gpu_device, *pool);
  }
  for (gpu::Sampler** sampler : {&x.sampler, &x.cortao_sampler}) {
    gpu::DestroyAndClear(gpu_device, *sampler);
  }
  XeGtao kept;  // the settings stay
  kept.enabled = x.enabled;
  kept.quality = x.quality;
  kept.denoise = x.denoise;
  kept.radius = x.radius;
  kept.strength = x.strength;
  kept.debug = x.debug;
  kept.temporal = x.temporal;
  x = kept;
}

Passes::State::NormalsTarget* Passes::State::NormalsFor(const Target* color) {
  if (!color || color->depth) {
    return nullptr;
  }
  const ViewKind view = ViewOf(*color);
  if (view == kViewKinds || !xegtaos[view].enabled || !xegtaos[view].material_normals) {
    return nullptr;
  }
  auto [it, added] = normals_targets.try_emplace(color);
  NormalsTarget& n = it->second;
  if (added) {
    n.samples = color->samples;
    const gpu::Extent3D size{color->extent.width, color->extent.height, 1};
    constexpr uint32_t kUsage = gpu::kTextureColorTarget | gpu::kTextureSampled;
    n.ready = CreateImage(n.image, gpu::TextureType::k2D, gpu::ViewType::k2D, kNormalsFormat, size,
                          1, kUsage, gpu::kAspectColor, 0, color->samples) &&
              CreateImage(n.light, gpu::TextureType::k2D, gpu::ViewType::k2D, kLightFormat, size, 1,
                          kUsage, gpu::kAspectColor, 0, color->samples);
    if (n.ready) {
      SBX_LOG_INFO_IF(native_renderer_log_details,
                      "renderer: ao: view targets for the {} ({}x{}, {} samples)",
                      kViewNames[view], color->extent.width, color->extent.height,
                      int(color->samples));
    } else {
      SBX_LOG_ERROR("renderer: ao: couldn't make the {}'s view targets",
                    kViewNames[view]);
    }
  }
  return n.ready ? &n : nullptr;
}

const Passes::State::ShaderInfo& Passes::State::InfoOf(const TranslatedShader& shader) {
  auto [it, added] = shader_infos.try_emplace(&shader);
  ShaderInfo& info = it->second;
  // Ports only: a translated shader's locations 1 and 2 are the game's other render targets.
  if (!added || shader.port_hash == 0 || (shader.writes_color_targets & 6)) {
    return info;
  }
  // SPIR-V scan: OpDecorate (71) Location (30) / SpecId (1), OpVariable (59)
  // storage class Output (3), OpSpecConstant (50) defaults.
  std::unordered_map<uint32_t, uint32_t> locations, spec_ids, spec_values;
  std::unordered_set<uint32_t> outputs;
  const std::vector<uint32_t>& words = shader.spirv;
  for (size_t i = 5; i < words.size();) {
    const uint32_t count = words[i] >> 16, op = words[i] & 0xFFFF;
    if (count == 0 || i + count > words.size()) {
      break;
    }
    if (op == 71 && count >= 4 && words[i + 2] == 30) {
      locations[words[i + 1]] = words[i + 3];
    } else if (op == 71 && count >= 4 && words[i + 2] == 1) {
      spec_ids[words[i + 3]] = words[i + 1];
    } else if (op == 59 && count >= 4 && words[i + 3] == 3) {
      outputs.insert(words[i + 2]);
    } else if (op == 50 && count >= 4) {
      spec_values[words[i + 2]] = words[i + 3];
    }
    i += count;
  }
  for (const auto& [id, location] : locations) {
    if (outputs.count(id)) {
      info.writes_normal |= location == 1;
      info.writes_light |= location == 2;
    }
  }
  info.writes_light &= spec_ids.count(900) != 0;
  if (auto family = spec_ids.find(901); family != spec_ids.end()) {
    if (auto value = spec_values.find(family->second); value != spec_values.end() &&
                                                       value->second <= kModelLitGlassWhenBlended) {
      info.family = ShaderFamily(value->second);
    }
  }
  return info;
}

bool Passes::State::MotionWanted(uint32_t view) const {
  return xegtaos[view].enabled || (upscale && (view == kRaceView || view == kMenuView));
}

void Passes::State::XeGTAOAtResolve(gpu::CommandList* commands, uint8_t* base, uint32_t device,
                                    Target& main, ViewKind view) {
  BuildDepthMotion(commands, base, device, view);
  ApplyXeGTAO(commands, main, view);
}

bool Passes::State::MakeNoLight(gpu::CommandList* commands) {
  if (!CreateImage(no_light, gpu::TextureType::k2D, gpu::ViewType::k2D, kLightFormat, {1, 1, 1}, 1,
                   gpu::kTextureSampled | gpu::kTextureCopyDest, gpu::kAspectColor)) {
    return false;
  }
  EndRendering(commands);
  gpu::Layout layout = gpu::Layout::kUndefined;
  Transition(commands, no_light.image, gpu::kAspectColor, layout, gpu::Layout::kCopyDest);
  const float black[4] = {};
  gpu::ClearRange range{gpu::kAspectColor, 0, 1, 0, 1};
  commands->ClearColorTexture(no_light.image, gpu::Layout::kCopyDest, black, range);
  Transition(commands, no_light.image, gpu::kAspectColor, layout, gpu::Layout::kShaderRead);
  return true;
}

void Passes::State::DrawXeGTAODebug(gpu::CommandList* commands, Target& target,
                                    gpu::Extent2D extent) {
  XeGtao* applied = nullptr;
  for (XeGtao& candidate : xegtaos) {
    if (candidate.ready && candidate.applied_frame == frame_serial) {
      applied = &candidate;
      break;
    }
  }
  if (!applied || applied->debug <= 0) {
    return;
  }
  XeGtao& x = *applied;
  if (x.debug == 5) {
    // --ao_debug=5: what the SSGI adds (ssgi_apply.frag's debug).
    if (x.ssgi_ready && x.ssgi_frame == frame_serial) {
      gpu::Pipeline*& pipeline = x.ssgi_debug[{target.format, target.samples}];
      if (!pipeline) {
        pipeline = MakeFullscreenPipeline(x.ssgi_apply_pixel, x.ssgi_apply_layout, target.format,
                                          target.samples);
      }
      struct {
        float pixel_size[2];
        float strength;
        int32_t debug;
      } constants{{1.0f / float(extent.width), 1.0f / float(extent.height)},
                  XeGtao::kSsgiStrength, 1};
      if (pipeline) {
        DrawIntoMainView(commands, target, extent, pipeline, x.ssgi_apply_sets[x.ssgi_read],
                         &constants, sizeof(constants), x.ssgi_apply_layout);
      }
    }
    return;
  }
  auto [it, added] = x.debug_pipelines.try_emplace({target.format, target.samples}, nullptr);
  if (added) {
    it->second = MakeFullscreenPipeline(x.debug_pixel, x.debug_layout, target.format,
                                        target.samples);
  }
  if (!it->second) {
    return;
  }
  EndRendering(commands);
  Transition(commands, target.image.image, gpu::kAspectColor, target.layout,
             gpu::Layout::kColorTarget);
  gpu::Rect2D area{{0, 0}, extent};
  gpu::RenderingDesc info;
  info.area = area;
  info.color_count = 1;
  info.colors[0].view = target.image.view;
  info.colors[0].load = gpu::LoadOp::kLoad;
  commands->BeginRendering(info);
  gpu::Viewport viewport{0.0f, 0.0f, float(extent.width), float(extent.height), 0.0f, 1.0f};
  commands->SetViewport(viewport);
  commands->SetScissor(area);
  commands->BindPipeline(it->second);
  commands->BindSets(gpu::BindPoint::kGraphics, x.debug_layout, 0,
                     {&x.debug_sets[x.history_read], 1});
  struct {
    float extent[2];
    int32_t mode;
  } constants{{float(extent.width), float(extent.height)}, x.debug};
  static_assert(sizeof(constants) == 12);
  commands->PushConstants(x.debug_layout, gpu::kStagePixel, 0, sizeof(constants), &constants);
  commands->Draw(3, 1, 0, 0);
  commands->EndRendering();
  recorded.valid = false;
}

void Passes::set_xegtao(bool enabled, int32_t quality, int32_t denoise, float radius,
                        float strength, int32_t debug, float temporal, bool mirror) {
  for (uint32_t view = 0; view < State::kViewKinds; view++) {
    State::XeGtao& x = state_->xegtaos[view];
    x.temporal = std::clamp(temporal, 0.01f, 1.0f);
    x.enabled = enabled && (view != State::kMirrorView || mirror);
    x.quality = std::clamp(quality, 0, 3);
    x.denoise = std::clamp(denoise, 0, 3);
    x.radius = radius > 0 ? radius : 0.75f;
    x.strength = std::clamp(strength, 0.0f, 1.0f);
    x.debug = enabled ? std::clamp(debug, 0, 5) : 0;
  }
}

}  // namespace renderer
