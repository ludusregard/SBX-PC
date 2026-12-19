// Tick replay: what a tick's frame is recorded as, the frames between ticks
// drawn from it with their constants moved, and its checks and counts.

#include "renderer/passes_state.h"

#include "base/log.h"
#include "renderer/kept_patches.h"
#include "renderer/kept_ui.h"
#include "base/settings.h"

#include <format>

SBX_SETTING_DECLARE(bool, log_tick_replay);  // renderer/kept_frame.cpp
SBX_SETTING_DECLARE(bool, tick_replay_self_test);  // renderer/kept_frame.cpp
SBX_SETTING_DECLARE(bool, tick_replay_light_lag_fix);  // renderer/passes.cpp
SBX_SETTING_DECLARE(bool, tick_replay_reflection_map);  // renderer/passes.cpp

namespace renderer {

namespace {

const uint32_t* g_kept_device_words = nullptr;  // render thread, while running one

const LoadedVertexShader kNoVertexShader;
// While a kept entry runs again: words the tick read from the objects its
// device words name (render target 0 and depth: +24, +28; the index buffer:
// +0, +24). The game may free and reuse those objects since.
constexpr uint32_t kKeptObjectSlots[3] = {0, 4, 8};  // in kKeptDeviceWords
constexpr uint32_t kKeptObjectOffsets[3][2] = {{24, 28}, {24, 28}, {0, 24}};
const uint32_t* g_kept_object_words = nullptr;  // 6 words, by slot and offset

}  // namespace

namespace passes {

// While a kept draw runs again: the library's patched copy of its vertex
// shader then (none: an empty one), and the object's own microcode as patched
// in place for its declaration then. The library patches the object again for
// later draws, so it may since hold another declaration's patch.
const LoadedVertexShader* g_kept_vertex_copy = nullptr;
const LoadedVertexShader* g_kept_vertex_snapshot = nullptr;

// A frame between ticks: the cameras and cars moved from the kept frame's
// point in the tick to the frame's.
struct KeptMotion {
  struct Camera {
    bool valid = false;
    Mat4 vp0_inverse, vp;  // the kept frame's view-projection inverted; the frame's
    // In double, as differences: VP(a) - VP0, and the change X - I =
    // VP0^-1 x (VP(a) - VP0). `still`: the tick's own point, no change.
    Mat4d vp0_inverse_d, vp_delta, change_delta;
    bool still = false;
    bool eye_valid = false;
    float eye0[3] = {}, eye[3] = {};
    Mat4 view0, view;  // the kept frame's view and the frame's (camera space)
    Mat4 vp0;          // the kept frame's view-projection
  };
  // The race's or menu's view, the rear-view mirror, the paint's reflection
  // map (its own camera; `reflection_why` a ReflectionWhy).
  Camera main, mirror, reflection;
  uint8_t reflection_why = 0;
  float since_tick = 0.0f;  // the frame's share of the tick since the kept frame (a - a0)
  struct Car {
    uint32_t car = 0;
    Mat4 w0, wa, move;  // its world at both points; w0^-1 x wa
    Mat4d move_delta;    // move - I in double (exactly 0 at the tick's point)
    bool still = false;
  };
  std::vector<Car> cars;
  // The cars' projectors as the tick drew their passes, and inverted.
  struct Projector {
    Mat4 p, inverse;
    Mat4d inverse_d;
    bool valid = true;  // invertible
  };
  std::vector<Projector> projectors;
  // The view-projections the cars' depth draws into the projectors' passes
  // were recorded with (TickListInfo::casters), and inverted; and per depth
  // target, the one its tagged draws used (-1 none), for the untagged ones.
  std::vector<Projector> casters;
  // Per caster: a shadow projector's (a depth draw into a projector's pass
  // began with it, or it's one of `projectors`). The rest (the main view's,
  // the mirror's, a headlight's, a reflection's camera) go their own paths.
  std::vector<bool> caster_shadow;
  std::vector<std::pair<uint32_t, int>> caster_targets;
  // The headlights' projectors (carried by their car): as the tick drew their
  // passes, inverted, and moved to the frame's point (their car's move:
  // move^-1 x P0, as the draws that receive them take them).
  struct Headlight {
    Mat4 p, inverse, pa;
    Mat4d inverse_d;
    Mat4d light_inverse_delta;  // the light's car's move inverted, minus I
    uint32_t car = 0;
    bool previous = false;  // noted on the tick before (a slot a tick behind)
  };
  std::vector<Headlight> headlights;
  // The headlights' light slots the course's draws take (TickListInfo::
  // light_projectors, light_vectors), moved with their car: projectors as
  // move^-1 x P0, places and directions through the move.
  std::vector<Headlight> light_projectors;
  struct LightVector {
    float value[4], moved[4];
    bool previous = false;  // noted on the tick before (a slot a tick behind)
  };
  std::vector<LightVector> light_vectors;
};

// A device word as the draw path reads it.
uint32_t DeviceWord(uint8_t* base, uint32_t device, uint32_t offset) {
  if (g_kept_device_words) {
    for (uint32_t i = 0; i < kKeptDeviceWordCount; i++) {
      if (kKeptDeviceWords[i] == offset) {
        return g_kept_device_words[i];
      }
    }
  }
  return device_api::LibraryWord(base, device, offset);
}

// An object's word as the draw path reads it: as the tick read it while a
// kept entry runs again, if the entry's device words name the object.
uint32_t ObjectWord(uint8_t* base, uint32_t object, uint32_t offset) {
  if (g_kept_object_words && g_kept_device_words && object) {
    for (uint32_t i = 0; i < 3; i++) {
      if (g_kept_device_words[kKeptObjectSlots[i]] != object) {
        continue;
      }
      for (uint32_t k = 0; k < 2; k++) {
        if (kKeptObjectOffsets[i][k] == offset) {
          return g_kept_object_words[2 * i + k];
        }
      }
    }
  }
  return guest::LoadU32(base, object + offset);
}

}  // namespace passes

// The pairs: this tick's notes and the tick before's in the same order (the
// game notes its slots model by model, pass by pass), the same kind and the
// same car; values that didn't change aren't kept.
void BuildLightLag(LightLag& lag, const subtick::TickListInfo* info) {
  lag.pixel.clear();
  lag.vertex.clear();
  lag.active = false;
  if (!info || !SBX_GET(tick_replay_light_lag_fix) ||
      subtick::TickReplay_Mode() == subtick::TickReplayMode::kOff) {
    return;
  }
  std::unordered_set<LightLag::Key, LightLag::KeyHash> ambiguous;
  auto add = [&](auto& map, const float* from, const float* to) {
    LightLag::Key key;
    std::memcpy(key.bits, from, sizeof(key.bits));
    if (std::memcmp(from, to, 16) == 0 || ambiguous.count(key)) {
      return;
    }
    std::array<float, 4> value;
    std::memcpy(value.data(), to, 16);
    auto [it, fresh] = map.emplace(key, value);
    if (!fresh && it->second != value) {
      map.erase(it);  // one old value, two new ones: leave it
      ambiguous.insert(key);
      lag.two_ways++;
    }
  };
  auto same_car = [&](const float* a, const float* b) {
    const uint32_t car = subtick::TickTags_NearestCar(*info, a, 4.0f);
    return car != 0 && car == subtick::TickTags_NearestCar(*info, b, 4.0f);
  };
  const auto& previous_vectors = info->previous_light_vectors;
  for (size_t i = 0; i < previous_vectors.size() && i < info->light_vectors.size(); i++) {
    const auto& from = previous_vectors[i];
    const auto& to = info->light_vectors[i];
    if (from.point == to.point && same_car(from.place.data(), to.place.data())) {
      add(lag.pixel, from.value.data(), to.value.data());
    } else {
      lag.unpaired++;
    }
  }
  lag.unpaired += previous_vectors.size() > info->light_vectors.size()
                      ? previous_vectors.size() - info->light_vectors.size()
                      : 0;
  const auto& previous_projectors = info->previous_light_projectors;
  for (size_t i = 0; i < previous_projectors.size() && i < info->light_projectors.size(); i++) {
    const auto& from = previous_projectors[i];
    const auto& to = info->light_projectors[i];
    if (!same_car(from.light.data(), to.light.data())) {
      lag.unpaired++;
      continue;
    }
    for (int r = 0; r < 4; r++) {
      add(lag.vertex, from.projector.data() + 4 * r, to.projector.data() + 4 * r);
      const float from_column[4] = {from.projector[r], from.projector[4 + r], from.projector[8 + r],
                                    from.projector[12 + r]};
      const float to_column[4] = {to.projector[r], to.projector[4 + r], to.projector[8 + r],
                                  to.projector[12 + r]};
      add(lag.vertex, from_column, to_column);
    }
  }
  lag.active = !lag.pixel.empty() || !lag.vertex.empty();
}

// A live draw's packed float constants (registers `first`.. of a run): the
// light slots' registers holding a value noted on the tick before take this
// tick's. Pixel p8-p15 (places) and p24-p31 (beams), vertex c119-c138 (the
// slots' projectors). True if any changed.
bool FixLightLag(LightLag& lag, uint32_t stage, uint32_t first, uint32_t count, uint32_t* values) {
  const auto& map = stage == 0 ? lag.vertex : lag.pixel;
  if (map.empty()) {
    return false;
  }
  bool changed = false;
  for (uint32_t i = 0; i < count; i++) {
    const uint32_t r = first + i;
    const bool slot = stage == 0 ? r >= 119 && r <= 138 : (r >= 8 && r <= 15) || (r >= 24 && r <= 31);
    if (!slot) {
      continue;
    }
    LightLag::Key key;
    std::memcpy(key.bits, values + 4 * i, sizeof(key.bits));
    auto it = map.find(key);
    if (it != map.end()) {
      std::memcpy(values + 4 * i, it->second.data(), 16);
      lag.replaced++;
      changed = true;
    }
  }
  return changed;
}

Passes::State::KeptEntry& Passes::State::RecordKeptEntry(KeptEventKind kind, uint8_t* base,
                                                          uint32_t device) {
  KeptEntry& entry = kept_recording.entries.emplace_back();
  entry.kind = kind;
  entry.device = device;
  entry.words = uint32_t(kept_recording.words.size());
  for (uint32_t offset : kKeptDeviceWords) {
    kept_recording.words.push_back(device_api::LibraryWord(base, device, offset));
  }
  for (uint32_t i = 0; i < 3; i++) {
    const uint32_t object = kept_recording.words[entry.words + kKeptObjectSlots[i]];
    for (uint32_t k = 0; k < 2 && object; k++) {
      entry.object_words[2 * i + k] = guest::LoadU32(base, object + kKeptObjectOffsets[i][k]);
    }
  }
  return entry;
}

void Passes::State::RecordKeptRegisters(KeptEntry& entry, uint8_t* base) {
  entry.deltas_first = uint32_t(kept_recording.deltas.size());
  for (size_t i = 0; i < kept_registers.size(); i++) {
    const uint32_t value = regs.values[kept_registers[i]];
    if (value != kept_shadow[i]) {
      kept_shadow[i] = value;
      kept_recording.deltas.emplace_back(uint32_t(i), value);
    }
  }
  entry.deltas_count = uint32_t(kept_recording.deltas.size()) - entry.deltas_first;
  // The library's patched copy of the bound vertex shader, if it's this one's.
  const uint32_t vertex_object = kept_recording.words[entry.words + 5];
  const LoadedVertexShader& loaded = g_loaded_vertex_shader;
  if (loaded.object && loaded.object == vertex_object) {
    auto& copies = kept_recording.vertex_copies;
    if (copies.empty() || copies.back().object != loaded.object ||
        copies.back().declaration_id != loaded.declaration_id ||
        copies.back().microcode != loaded.microcode) {
      copies.push_back(loaded);
    }
    entry.vertex_copy = int32_t(copies.size() - 1);
    return;
  }
  // Otherwise the object's own microcode, if patched for this declaration:
  // kept once per object and declaration a frame.
  const uint32_t declaration = kept_recording.words[entry.words + 7];
  const uint32_t declaration_id = declaration ? guest::LoadU32(base, declaration + 48) : 0;
  if (!vertex_object || guest::LoadU32(base, vertex_object + 24) != declaration_id) {
    return;
  }
  auto [it, added] = kept_recording.snapshot_index.try_emplace(
      uint64_t(vertex_object) << 32 | declaration_id,
      int32_t(kept_recording.vertex_snapshots.size()));
  if (added) {
    LoadedVertexShader& snapshot = kept_recording.vertex_snapshots.emplace_back();
    snapshot.object = vertex_object;
    snapshot.declaration_id = declaration_id;
    const uint32_t size = guest::LoadU32(base, vertex_object + 600);
    const uint8_t* microcode = PhysicalHostAddress(
        base, GpuPhysicalAddress(guest::LoadU32(base, vertex_object + 48)));
    snapshot.microcode.assign(microcode, microcode + size);
  }
  entry.vertex_snapshot = it->second;
}

namespace {

bool KeptNear(float a, float b) {
  return std::abs(a - b) <= 1e-4f * std::max(1.0f, std::abs(b));
}

bool KeptNear3(const float* a, const float* b) {
  return KeptNear(a[0], b[0]) && KeptNear(a[1], b[1]) && KeptNear(a[2], b[2]);
}

bool KeptNear4(const float* a, const float* b) {
  return KeptNear3(a, b) && KeptNear(a[3], b[3]);
}

// A row-vector matrix whose last column is (0, 0, 0, 1): a world matrix, as
// c0-c3 times the camera's view-projection inverted is for a world draw.
// Whether two matrices hold the same values (to rounding).
bool SameMatrix(const Mat4& a, const Mat4& b) {
  for (int i = 0; i < 16; i++) {
    if (std::abs(a.m[i] - b.m[i]) > 1e-4f * (1.0f + std::abs(a.m[i]))) {
      return false;
    }
  }
  return true;
}

// The view-projections cars' objects were recorded with, per 5 s: noted,
// shadow projectors' among them, and shadow ones that couldn't be inverted.
struct {
  uint64_t noted = 0, shadow = 0, rejected = 0;
} shadow_counts;

bool Affine(const Mat4& m) {
  constexpr float kTolerance = 2e-3f;
  for (int r = 0; r < 4; r++) {
    const float size =
        1.0f + std::abs(m.m[4 * r]) + std::abs(m.m[4 * r + 1]) + std::abs(m.m[4 * r + 2]);
    const float want = r == 3 ? 1.0f : 0.0f;
    if (!std::isfinite(m.m[4 * r + 3]) || std::abs(m.m[4 * r + 3] - want) > kTolerance * size) {
      return false;
    }
  }
  return true;
}

// How far a world's rotation rows are from a rigid frame (rows of one
// length at right angles, any scale), in double: 0 for a rigid world.
double ShapeError(const Mat4& w) {
  double lengths[3];
  for (int r = 0; r < 3; r++) {
    lengths[r] = std::sqrt(double(w.m[4 * r]) * w.m[4 * r] + double(w.m[4 * r + 1]) * w.m[4 * r + 1] +
                           double(w.m[4 * r + 2]) * w.m[4 * r + 2]);
  }
  const double longest = std::max({lengths[0], lengths[1], lengths[2]});
  const double shortest = std::min({lengths[0], lengths[1], lengths[2]});
  if (!(shortest > 0.0) || !std::isfinite(longest)) {
    return INFINITY;
  }
  double error = longest / shortest - 1.0;
  for (int a = 0; a < 3; a++) {
    for (int b = a + 1; b < 3; b++) {
      const double dot = double(w.m[4 * a]) * w.m[4 * b] + double(w.m[4 * a + 1]) * w.m[4 * b + 1] +
                         double(w.m[4 * a + 2]) * w.m[4 * b + 2];
      error = std::max(error, std::abs(dot) / (lengths[a] * lengths[b]));
    }
  }
  return error;
}

// How well c0-c3 (rows: `m`) fits a world through a camera's view-projection
// (`inverse`, also in double): the shape error of the world it gives,
// through the draw's own depth range. Affine() can't tell cameras apart: a
// perspective draw comes out affine within its tolerance through any
// perspective camera (row 3's tolerance scales with the translation), and a
// depth range can always be found that makes its last column exact. Through
// the camera that drew it, the world is the draw's own (the identity for
// most of the course, rigid for cars and their parts); through another, it
// is sheared and scaled by the two cameras' difference (fields of view,
// aspects, directions). INFINITY when not affine.
double FitError(const Mat4& m, const Mat4& inverse, const Mat4d& inverse_d) {
  const Mat4 world = tick_math::Multiply(m, inverse);
  if (!Affine(world)) {
    return INFINITY;
  }
  const tick_math::DepthRange range = tick_math::DepthRangeOf(m, inverse_d);
  return ShapeError(tick_math::WorldThroughDepthRange(m, world, inverse_d, range));
}
// The better of both register layouts.
double FitErrorEither(const Mat4& c, const Mat4& inverse, const Mat4d& inverse_d) {
  return std::min(FitError(c, inverse, inverse_d),
                  FitError(tick_math::Transpose(c), inverse, inverse_d));
}

void Store(const Mat4& m, float* out) {
  std::copy(m.m, m.m + 16, out);
}

// The last draw's, for --log_tick_replay (set by MoveKeptConstants).
struct LastDepthRange {
  tick_math::DepthRange::Kind kind = tick_math::DepthRange::kSame;
  double scale = 1.0, offset = 0.0;
} g_last_depth_range;
struct DepthRangeCounts {
  uint64_t own = 0, other = 0;
  struct Sample {
    uint64_t shader = 0;
    double scale = 0.0, offset = 0.0;
  };
  Sample samples[4];
  uint32_t sample_count = 0;
} g_depth_range_counts;

// How a kept draw's c0-c3 was moved (--log_tick_replay's counts).
enum class KeptMove {
  kOtherView,
  kWorld,
  kCar,
  kCameraCentered,
  kNotMoved,
  kOtherTargetWorld,  // another target drawn through the main camera, moved as the main view
  kOtherTargetCar,
  kProjectorCar,  // a car drawn through its projector, moved with the car
  kHeadlightCar,      // a car drawn into a headlights' map, through the moved projector
  kHeadlightScenery,  // the course drawn into a headlights' map, through the moved projector
  kReflection,        // the course drawn into the paint's reflection map, its camera moved
  kReflectionCar,     // a car drawn into the reflection map, its camera and the car moved
};

// The paint's reflection map (256x256, 4x MSAA: pitch 280, MSAA 2): drawn by
// camera pass 4 from the reflection center (the followed car, or 1 m ahead
// of the eye in the cockpit and hood views) toward the main camera's eye, and
// sampled by the paint (lit.frag, sphere_reflection) through the normal, the
// eye and the view of the frame. Frames between draw it again through its
// camera at the frame's point (as the tick's main camera and cars are), so
// the lookup and the picture agree; left as the tick drew it for the reasons
// below (--log_tick_replay's "reflection map" line).
enum ReflectionWhy : uint8_t {
  kReflectionMoved,
  kReflectionCut,          // the main camera cut on this tick
  kReflectionDebugCamera,  // the debug camera holds the frame
  kReflectionCubeMode,     // the cube's faces (mode 1), not the 2D map
  kReflectionNoNote,       // the tick noted no map camera (or not invertible)
  kReflectionOff,          // --tick_replay_reflection_map off
  kReflectionNotAffine,    // c0-c3 isn't a world through the noted view-projection
  kReflectionWhyCount,
};
bool IsReflectionTarget(uint32_t target) {
  return target != kKeptNoTarget && (target & 0x3FFF) == 280 && ((target >> 14) & 3) == 2;
}
// The last draw's (set by MoveKeptConstants): on the reflection map's
// target, and moved (`why` kReflectionMoved) or why not. MoveNotedConstants
// moves the eye and view of a moved one with the map's camera.
struct LastReflection {
  const KeptDraw* draw = nullptr;
  ReflectionWhy why = kReflectionMoved;
  bool centered = false;  // moved as camera-centered (the sky, at the map's eye)
} g_last_reflection;
struct ReflectionCounts {
  uint64_t moved = 0, cars = 0, centered = 0, own_range = 0;
  uint64_t left[kReflectionWhyCount] = {};
} g_reflection_counts;
// The motion blur's previous view-projection (c100-c103) of the last draw:
// 0 none, 1 moved toward the next tick's, 2 moved with the camera.
int g_last_previous_vp = 0;
uint64_t g_previous_vp_counts[3] = {};

// Draws centered on the camera (the sky): world x view-projection whose
// world sits at the eye. Told by their shaders once two tick frames with the
// eye moved had them at the eye, so a draw that is only near the eye once
// isn't taken for one. Moved as a world draw, a dome near the far plane
// crosses it where the camera moves toward it (no depth clamp) and is cut
// away between ticks. A dome may follow the eye on two axes only (kept at a
// height), so the axes it followed are kept and only those follow the eye's
// move. Render thread.
struct CameraCentered {
  bool seen = false, confirmed = false;
  uint8_t axes = 0;  // bit i: axis i was at the eye
  float eye[3] = {};
};
std::unordered_map<uint64_t, CameraCentered> g_camera_centered;
// --log_tick_replay: confirmed camera-centered draws on two axes, and those
// not at the eye on a tick (moved as world draws), with their worst offsets.
struct CameraCenteredCounts {
  uint64_t two_axes = 0, missed = 0;
  float worst[3] = {};
} g_camera_centered_counts;

int AxisCount(uint8_t axes) { return (axes & 1) + ((axes >> 1) & 1) + ((axes >> 2) & 1); }

// The axes of `position` at the eye: within 1/1000 of the eye's size, and at
// least 5 cm (the world is recovered through the inverted view-projection).
uint8_t AxesAtEye(const float* position, const float* eye) {
  float size = 1.0f;
  for (int i = 0; i < 3; i++) {
    size = std::max(size, std::abs(eye[i]));
  }
  const float tolerance = std::max(1e-3f * size, 0.05f);
  uint8_t axes = 0;
  for (int i = 0; i < 3; i++) {
    if (std::abs(position[i] - eye[i]) <= tolerance) {
      axes |= uint8_t(1u << i);
    }
  }
  return axes;
}

// The axes the draw's world follows the eye on, or 0 for a draw that isn't
// camera-centered.
uint8_t CameraCenteredDraw(const KeptDraw& draw, const Mat4& world, const float* eye0) {
  const uint8_t axes = AxesAtEye(world.m + 12, eye0);
  const uint64_t key = draw.vertex_shader * 0x9E3779B97F4A7C15ull ^ draw.pixel_shader;
  if (AxisCount(axes) < 2) {
    auto it = g_camera_centered.find(key);
    if (it != g_camera_centered.end() && it->second.confirmed) {
      CameraCenteredCounts& n = g_camera_centered_counts;
      n.missed++;
      for (int i = 0; i < 3; i++) {
        n.worst[i] = std::max(n.worst[i], std::abs(world.m[12 + i] - eye0[i]));
      }
    }
    return 0;
  }
  CameraCentered& c = g_camera_centered[key];
  if (!c.confirmed) {
    float moved = 0.0f;
    for (int i = 0; i < 3; i++) {
      moved = std::max(moved, std::abs(c.eye[i] - eye0[i]));
    }
    if (c.seen && axes == c.axes) {
      c.confirmed = moved > 0.25f;
    } else {
      c.seen = true;
      c.axes = axes;
      std::copy(eye0, eye0 + 3, c.eye);
    }
  }
  if (!c.confirmed) {
    return 0;
  }
  // A tick whose world matched on more axes than at confirmation follows on
  // the confirmed ones only.
  const uint8_t follow = axes & c.axes;
  if (AxisCount(follow) < 2) {
    return 0;
  }
  if (follow != 7) {
    g_camera_centered_counts.two_axes++;
  }
  return follow;
}

KeptMotion KeptMotionAt(const KeptFrame& kept, float amount) {
  KeptMotion motion;
  const subtick::TickListInfo& info = *kept.info;
  motion.since_tick = amount - info.amount;
  auto camera = [&](const subtick::TickCamera& ends, bool drawn, const float* drawn_view,
                    const float* drawn_projection, const float* drawn_vp) {
    KeptMotion::Camera c;
    if (!ends.valid || !drawn) {
      return c;
    }
    Mat4 view, projection;
    const Mat4 vp0 = tick_math::Load(drawn_vp);
    tick_math::BlendCameraFrom(ends, info.amount, tick_math::Load(drawn_view),
                               tick_math::Load(drawn_projection), amount, view, projection, c.vp,
                               &vp0, &c.vp_delta, &c.still);
    c.view0 = tick_math::Load(drawn_view);
    c.view = view;
    c.vp0 = vp0;
    if (!tick_math::Invert(vp0, c.vp0_inverse) || !tick_math::Invert(vp0, c.vp0_inverse_d)) {
      return c;
    }
    if (!c.still) {
      c.change_delta = tick_math::Multiply(c.vp0_inverse_d, c.vp_delta);
    }
    c.eye_valid = tick_math::Eye(tick_math::Load(drawn_view), c.eye0) && tick_math::Eye(view, c.eye);
    c.valid = true;
    return c;
  };
  motion.main = camera(info.main, kept.camera.valid, kept.camera.view, kept.camera.projection,
                       kept.camera.view_projection);
  motion.mirror = camera(info.mirror, kept.camera.mirror_valid, kept.camera.mirror_view,
                         kept.camera.mirror_projection, kept.camera.mirror_view_projection);
  // The reflection map's camera: from the car (or 1 m ahead of the eye)
  // toward the main eye, so it moves with both. Not across a cut or with the
  // debug camera (the tick's frame then stays as drawn), nor in the cube's
  // mode.
  if (!SBX_GET(tick_replay_reflection_map)) {
    motion.reflection_why = kReflectionOff;
  } else if (info.reflection_state == subtick::TickListInfo::kReflectionCube) {
    motion.reflection_why = kReflectionCubeMode;
  } else if (info.reflection_state != subtick::TickListInfo::kReflectionNoted) {
    motion.reflection_why = kReflectionNoNote;
  } else if (info.camera_cut) {
    motion.reflection_why = kReflectionCut;
  } else if (info.debug_camera) {
    motion.reflection_why = kReflectionDebugCamera;
  } else {
    motion.reflection = camera(info.reflection, true, info.reflection_view,
                               info.reflection_projection, info.reflection_view_projection);
    motion.reflection_why = motion.reflection.valid ? kReflectionMoved : kReflectionNoNote;
  }
  for (const subtick::TickCar& car : info.cars) {
    KeptMotion::Car& c = motion.cars.emplace_back();
    c.car = car.car;
    subtick::TickTags_BlendPose(car.pose[0], car.pose[1], info.amount, c.w0.m);
    subtick::TickTags_BlendPose(car.pose[0], car.pose[1], amount, c.wa.m);
    Mat4d w0_inverse;
    if (!tick_math::Invert(c.w0, w0_inverse)) {
      motion.cars.pop_back();
      continue;
    }
    c.still = std::memcmp(c.w0.m, c.wa.m, sizeof(c.w0.m)) == 0;
    if (!c.still) {
      c.move_delta = tick_math::Multiply(
          w0_inverse, tick_math::Subtract(tick_math::ToDouble(c.wa), tick_math::ToDouble(c.w0)));
    }
    c.move = tick_math::IdentityPlus(c.move_delta);
  }
  for (const auto& m : info.projectors) {
    KeptMotion::Projector& pr = motion.projectors.emplace_back();
    pr.p = tick_math::Load(m.data());
    if (!tick_math::Invert(pr.p, pr.inverse) || !tick_math::Invert(pr.p, pr.inverse_d)) {
      motion.projectors.pop_back();
    }
  }
  for (size_t i = 0; i < info.casters.size(); i++) {
    KeptMotion::Projector& pr = motion.casters.emplace_back();
    pr.p = tick_math::Load(info.casters[i].data());
    // Shadow projectors are told by where they came from, not their shape:
    // the cars' ground shadows and neon are perspective warps, the sun's is
    // orthographic.
    bool shadow = i < info.caster_shadow.size() && info.caster_shadow[i] != 0;
    for (const KeptMotion::Projector& projector : motion.projectors) {
      shadow = shadow || SameMatrix(pr.p, projector.p);
    }
    if (!tick_math::Invert(pr.p, pr.inverse) || !tick_math::Invert(pr.p, pr.inverse_d)) {
      pr.p = pr.inverse = Mat4{};  // kept in place: draws name casters by index
      pr.valid = false;
      shadow_counts.rejected += shadow ? 1 : 0;
    }
    shadow_counts.noted++;
    shadow_counts.shadow += shadow ? 1 : 0;
    motion.caster_shadow.push_back(shadow);
  }
  if (!motion.casters.empty()) {
    for (const KeptDraw& d : kept.draws) {
      if (d.caster < 0 || size_t(d.caster) >= motion.casters.size() ||
          !motion.caster_shadow[size_t(d.caster)] || d.depth_target == kKeptNoTarget) {
        continue;
      }
      auto it = std::find_if(motion.caster_targets.begin(), motion.caster_targets.end(),
                             [&](const auto& e) { return e.first == d.depth_target; });
      if (it == motion.caster_targets.end()) {
        motion.caster_targets.emplace_back(d.depth_target, d.caster);
      } else if (it->second != d.caster) {
        it->second = -1;  // the target took more than one: no guess for the untagged
      }
    }
  }
  for (const auto& h : info.headlights) {
    const uint32_t owner = subtick::TickTags_NearestCar(info, h.light.data(), 4.0f);
    const KeptMotion::Car* car = nullptr;
    for (const KeptMotion::Car& c : motion.cars) {
      if (c.car == owner) {
        car = &c;
      }
    }
    Mat4 move_inverse;
    Mat4d move_inverse_d;
    if (!car || !tick_math::Invert(car->move, move_inverse)) {
      continue;
    }
    KeptMotion::Headlight& hl = motion.headlights.emplace_back();
    hl.p = tick_math::Load(h.projector.data());
    hl.car = owner;
    hl.pa = car->still ? hl.p : tick_math::Multiply(move_inverse, hl.p);
    if (!car->still && tick_math::Invert(car->move, move_inverse_d)) {
      hl.light_inverse_delta =
          tick_math::Subtract(move_inverse_d, tick_math::ToDouble(tick_math::IdentityPlus({})));
    }
    if (!tick_math::Invert(hl.p, hl.inverse) || !tick_math::Invert(hl.p, hl.inverse_d)) {
      motion.headlights.pop_back();
    }
  }
  auto car_of = [&](const float* place) -> const KeptMotion::Car* {
    const uint32_t owner = subtick::TickTags_NearestCar(info, place, 4.0f);
    for (const KeptMotion::Car& c : motion.cars) {
      if (c.car == owner) {
        return &c;
      }
    }
    return nullptr;
  };
  // This tick's notes, then the tick before's: a draw that took a slot before
  // the game moved its lights holds last tick's value, a tick behind, and is
  // moved with the same car from the frame's point, so it stays where the
  // tick frame drew it. With --tick_replay_light_lag_fix the tick frame's own
  // slot registers were given this tick's values (FixLightLag) and the kept
  // frame holds those, so they match this tick's notes here; a register that
  // still holds the tick before's value was drawn so on the tick frame.
  // Taking this tick's note for it on frames between only put it a tick
  // ahead of the tick frames on every other frame (a strobe).
  for (int previous = 0; previous < 2; previous++) {
    const auto& projectors = previous ? info.previous_light_projectors : info.light_projectors;
    for (const auto& h : projectors) {
      const KeptMotion::Car* car = car_of(h.light.data());
      Mat4 move_inverse;
      if (!car || !tick_math::Invert(car->move, move_inverse)) {
        continue;
      }
      KeptMotion::Headlight& hl = motion.light_projectors.emplace_back();
      hl.p = tick_math::Load(h.projector.data());
      hl.car = car->car;
      hl.pa = car->still ? hl.p : tick_math::Multiply(move_inverse, hl.p);
      hl.previous = previous != 0;
    }
    const auto& vectors = previous ? info.previous_light_vectors : info.light_vectors;
    for (const auto& v : vectors) {
      const KeptMotion::Car* car = car_of(v.place.data());
      if (!car) {
        continue;
      }
      KeptMotion::LightVector& lv = motion.light_vectors.emplace_back();
      const float w = v.point ? 1.0f : 0.0f;  // a direction only turns
      for (int j = 0; j < 4; j++) {
        lv.value[j] = v.value[j];
      }
      for (int j = 0; j < 3; j++) {
        // As a difference: unmoved exactly at the tick's point.
        const Mat4d& d = car->move_delta;
        const auto& t = v.value;
        lv.moved[j] = float(t[j] + t[0] * d.m[j] + t[1] * d.m[4 + j] + t[2] * d.m[8 + j] +
                            w * d.m[12 + j]);
      }
      lv.moved[3] = v.value[3];
      lv.previous = previous != 0;
    }
  }
  return motion;
}

// Constants noted on the main thread as they were set (the headlights'
// projectors and light slots, the camera's view in the car shaders' sphere
// maps), set to the frame's values in every draw that takes them, matched
// to the draws of the last tick or not: the same values the headlights' maps
// are drawn again with, so a beam and its map always agree. Found by value
// in the tick's constants (`vertex0`, `pixel0`); written into `vertex` and
// `pixel`, over any patch. Counts by kind.
struct NotedCounts {
  uint64_t headlights = 0, light_projectors = 0, light_vectors = 0, views = 0, eyes = 0;
  uint64_t previous = 0;  // light slots matched to the tick before's notes
};
NotedCounts g_noted_counts;

// `previous_hits` (optional): the registers matched to the tick before's
// light notes, as (vertex ? 0 : 1 << 31) | index.
void MoveNotedConstants(const KeptDraw& draw, const KeptMotion& motion, const float* vertex0,
                        float* vertex, const float* pixel0, float* pixel,
                        std::vector<uint32_t>* previous_hits = nullptr) {
  auto exact = [](const float* a, const float* b, int n) {
    for (int i = 0; i < n; i++) {
      if (std::abs(a[i] - b[i]) > 1e-5f * std::max(1.0f, std::abs(b[i]))) {
        return false;
      }
    }
    return true;
  };
  // The tick's value moved by the noted value's change (pa - p): exactly the
  // tick's at its own point, whatever rounding the match allowed.
  auto moved = [](const float* v0, float* v, const float* p, const float* pa, int n) {
    for (int i = 0; i < n; i++) {
      v[i] = pa[i] == p[i] ? v0[i] : v0[i] + (pa[i] - p[i]);
    }
  };
  // A 4x4 group equal to `p` (rows) or its transpose: `pa` in the same layout.
  auto matrix = [&](const float* v0, float* v, const Mat4& p, const Mat4& pa) {
    if (exact(v0, p.m, 16)) {
      moved(v0, v, p.m, pa.m, 16);
      return true;
    }
    const Mat4 t = tick_math::Transpose(p);
    if (exact(v0, t.m, 16)) {
      const Mat4 ta = tick_math::Transpose(pa);
      moved(v0, v, t.m, ta.m, 16);
      return true;
    }
    return false;
  };
  // The view's first three rows (or columns) alone: a 3x4 matView the car
  // shaders' sphere maps take at p0-p2, the fourth register something else.
  auto view_rows = [&](const float* v0, float* v, const Mat4& p, const Mat4& pa) {
    if (exact(v0, p.m, 12)) {
      moved(v0, v, p.m, pa.m, 12);
      return true;
    }
    const Mat4 t = tick_math::Transpose(p);
    if (exact(v0, t.m, 12)) {
      const Mat4 ta = tick_math::Transpose(pa);
      moved(v0, v, t.m, ta.m, 12);
      return true;
    }
    return false;
  };
  // A draw into the reflection map MoveKeptConstants moved: the map's camera.
  const bool reflection =
      g_last_reflection.draw == &draw && g_last_reflection.why == kReflectionMoved;
  const KeptMotion::Camera* camera = draw.view == kKeptMirrorView ? &motion.mirror
                                     : draw.view == kKeptRaceView || draw.view == kKeptMenuView
                                         ? &motion.main
                                     : reflection ? &motion.reflection
                                                  : nullptr;
  const bool log = SBX_GET(log_tick_replay);
  for (int side = 0; side < 2; side++) {
    const uint32_t count = side == 0 ? draw.vertex_count : draw.pixel_count;
    const float* v0 = side == 0 ? vertex0 : pixel0;
    float* v = side == 0 ? vertex : pixel;
    for (uint32_t r = 0; r < count; r++) {
      uint32_t set = 0;  // registers set from r on
      if (r + 3 < count) {
        for (const KeptMotion::Headlight& hl : motion.headlights) {
          if (matrix(v0 + 4 * r, v + 4 * r, hl.p, hl.pa)) {
            g_noted_counts.headlights++;
            set = 4;
            break;
          }
        }
        for (size_t i = 0; !set && i < motion.light_projectors.size(); i++) {
          const KeptMotion::Headlight& hl = motion.light_projectors[i];
          if (matrix(v0 + 4 * r, v + 4 * r, hl.p, hl.pa)) {
            g_noted_counts.light_projectors++;
            g_noted_counts.previous += hl.previous ? 1 : 0;
            set = 4;
            for (uint32_t k = 0; k < 4 && hl.previous && previous_hits; k++) {
              previous_hits->push_back((side == 0 ? 0u : 1u << 31) | (r + k));
            }
          }
        }
        if (!set && camera && camera->valid &&
            matrix(v0 + 4 * r, v + 4 * r, camera->view0, camera->view)) {
          g_noted_counts.views++;
          set = 4;
        }
      }
      if (!set && side == 1 && r == 0 && count >= 3 && camera && camera->valid &&
          view_rows(v0, v, camera->view0, camera->view)) {
        g_noted_counts.views++;
        set = 3;
      }
      if (set) {
        for (uint32_t k = 0; k < set && log; k++) {
          KeptPatches_NoteSet(draw, side == 0, r + k);
        }
        r += set - 1;
        continue;
      }
      // A light's place or beam first (matched exactly): a lamp near the eye
      // (a bumper camera) is the car's, not the camera's.
      bool light = false;
      for (const KeptMotion::LightVector& lv : motion.light_vectors) {
        if (exact(v0 + 4 * r, lv.value, 4)) {
          moved(v0 + 4 * r, v + 4 * r, lv.value, lv.moved, 4);
          g_noted_counts.light_vectors++;
          g_noted_counts.previous += lv.previous ? 1 : 0;
          if (lv.previous && previous_hits) {
            previous_hits->push_back((side == 0 ? 0u : 1u << 31) | r);
          }
          if (log) {
            KeptPatches_NoteSet(draw, side == 0, r);
          }
          light = true;
          break;
        }
      }
      // The eye the lighting is worked out against (EyePos) goes with the
      // view: both the frame's, or a view set here would light from the
      // tick's eye (specular and reflections a step off every other frame).
      if (!light && camera && camera->valid && camera->eye_valid &&
          KeptNear3(v0 + 4 * r, camera->eye0)) {
        moved(v0 + 4 * r, v + 4 * r, camera->eye0, camera->eye, 3);
        g_noted_counts.eyes++;
        if (log) {
          KeptPatches_NoteSet(draw, side == 0, r);
        }
      }
    }
  }
}

// A draw through a headlights' projector P0 moved: W x [car's move] x
// [light's move]^-1 x P0 = C x X, X - I = P0^-1 x (N - I) x P0 with N the
// two moves (the light's alone for the course), in double.
Mat4d HeadlightChange(const KeptMotion::Headlight& hl, const KeptMotion::Car* car) {
  Mat4d n = hl.light_inverse_delta;  // (I + Mc)(I + Li) - I = Mc + Li + Mc Li
  if (car) {
    n = tick_math::Add(tick_math::Add(n, car->move_delta),
                       tick_math::Multiply(car->move_delta, hl.light_inverse_delta));
  }
  if (tick_math::IsZero(n)) {
    return {};
  }
  return tick_math::Multiply(tick_math::Multiply(hl.inverse_d, n), tick_math::ToDouble(hl.p));
}

// A draw into a headlights' map (the cars and the course seen from the light),
// c0-c3 = W x P: drawn again through the projector moved with its car, P(a),
// as the draws that receive the map take it, with W moved by its own car's
// move when it is a car's (rigid, within 4 units of one, its own when tagged)
// and kept otherwise (the course): C x P^-1 x [W(a0)^-1 W(a)] x P(a), through
// the draw's own depth range. Either register layout. Counted in `scenery`
// when W isn't a car's. Without a recorded view-projection the projector is
// the one c0-c3 fits best, and only when it fits better than `limit` (the
// other cameras' fits: a copy of the main view or the reflection map came out
// affine through a headlight's projector too, and was moved as its course).
bool MoveThroughHeadlight(const KeptDraw& draw, const KeptMotion& motion, float* vertex,
                          bool& scenery, double limit) {
  if (motion.headlights.empty()) {
    return false;
  }
  const Mat4 c = tick_math::Load(vertex);
  // m (c0-c3 as rows) moved through hl with `car`'s move.
  auto apply = [&](const Mat4& m, bool columns, const KeptMotion::Headlight& hl,
                   const KeptMotion::Car* car) {
    const tick_math::DepthRange range = tick_math::DepthRangeOf(m, hl.inverse_d);
    g_last_depth_range = {range.kind, range.scale, range.offset};
    const Mat4 out =
        tick_math::ApplyDelta(m, tick_math::ThroughDepthRange(HeadlightChange(hl, car), range));
    Store(columns ? tick_math::Transpose(out) : out, vertex);
    scenery = !car;
  };
  // Recorded through a headlights' projector (the object's view-projection,
  // noted on the main thread): exact, scaled or mirrored parts included,
  // moved with its own car (or the nearest within 4 units), else the course.
  if (draw.caster >= 0 && size_t(draw.caster) < motion.casters.size()) {
    const Mat4& recorded = motion.casters[size_t(draw.caster)].p;
    for (const KeptMotion::Headlight& hl : motion.headlights) {
      if (!SameMatrix(recorded, hl.p)) {
        continue;
      }
      for (bool columns : {false, true}) {
        const Mat4 m = columns ? tick_math::Transpose(c) : c;
        const Mat4 w = tick_math::Multiply(m, hl.inverse);
        if (!Affine(w)) {
          continue;
        }
        const KeptMotion::Car* best = nullptr;
        float best_distance = 4.0f;
        for (const KeptMotion::Car& car : motion.cars) {
          if (subtick::IsCarOwner(draw.owner)) {
            if (car.car == draw.owner) {
              best = &car;
              break;
            }
            continue;
          }
          const float dx = w.m[12] - car.w0.m[12], dy = w.m[13] - car.w0.m[13],
                      dz = w.m[14] - car.w0.m[14];
          const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
          if (distance < best_distance) {
            best_distance = distance;
            best = &car;
          }
        }
        apply(m, columns, hl, best);
        return true;
      }
    }
  }
  // The best fit over the projectors and layouts (the first wins a tie).
  const KeptMotion::Headlight* chosen = nullptr;
  const KeptMotion::Car* chosen_car = nullptr;
  bool chosen_columns = false;
  double chosen_fit = limit;
  for (bool columns : {false, true}) {
    const Mat4 m = columns ? tick_math::Transpose(c) : c;
    for (const KeptMotion::Headlight& hl : motion.headlights) {
      const Mat4 w = tick_math::Multiply(m, hl.inverse);
      const double fit = FitError(m, hl.inverse, hl.inverse_d);
      if (!(fit < chosen_fit)) {
        continue;
      }
      const KeptMotion::Car* best = nullptr;
      float lengths[3];
      for (int r = 0; r < 3; r++) {
        lengths[r] = std::sqrt(w.m[4 * r] * w.m[4 * r] + w.m[4 * r + 1] * w.m[4 * r + 1] +
                               w.m[4 * r + 2] * w.m[4 * r + 2]);
      }
      const float longest = std::max({lengths[0], lengths[1], lengths[2]});
      const float shortest = std::min({lengths[0], lengths[1], lengths[2]});
      if (shortest > 0.25f && longest < 4.0f && longest < 1.2f * shortest) {
        float best_distance = 4.0f;
        for (const KeptMotion::Car& car : motion.cars) {
          if (subtick::IsCarOwner(draw.owner) && car.car != draw.owner) {
            continue;
          }
          const float dx = w.m[12] - car.w0.m[12], dy = w.m[13] - car.w0.m[13],
                      dz = w.m[14] - car.w0.m[14];
          const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
          if (distance < best_distance) {
            best_distance = distance;
            best = &car;
          }
        }
      }
      if (subtick::IsCarOwner(draw.owner) && !best) {
        continue;  // a car's draw that isn't near its car: not this projector's
      }
      chosen = &hl;
      chosen_car = best;
      chosen_columns = columns;
      chosen_fit = fit;
    }
  }
  if (!chosen) {
    return false;
  }
  apply(chosen_columns ? tick_math::Transpose(c) : c, chosen_columns, *chosen, chosen_car);
  return true;
}

// Why draws on other targets near a car weren't moved through a projector,
// and the world rows moved with their draw (--log_tick_replay). Render thread.
struct ProjectorCounts {
  uint64_t not_rigid = 0, too_far = 0, world_rows = 0;
  uint64_t by_caster = 0, by_target = 0, by_fit = 0, not_affine = 0, no_car = 0;
  uint64_t rejected = 0, other_camera = 0;
  // A few casters moved through their recorded view-projection whose world
  // isn't rigid: the shader, its row lengths and largest cosine between rows.
  struct Sample {
    uint64_t shader = 0;
    float lengths[3] = {};
    float cosine = 0.0f;
  };
  Sample samples[4];
  uint32_t sample_count = 0;
} g_projector_counts;
// Why the last MoveThroughProjector call moved nothing (counted only when the
// draw ends up drawn as the tick drew it): 0 none, 1 not rigid, 2 too far, 3
// a car's draw recorded with another camera that no other path moved.
int g_projector_miss = 0;

// How far a world's rotation rows are from a rigid frame (rows of like length
// at right angles): about 0 for a car's world and its parts', mirrored or
// scaled alike. `longest`: its longest row.
float RigidError(const Mat4& w, float& longest) {
  float lengths[3];
  for (int r = 0; r < 3; r++) {
    lengths[r] = std::sqrt(w.m[4 * r] * w.m[4 * r] + w.m[4 * r + 1] * w.m[4 * r + 1] +
                           w.m[4 * r + 2] * w.m[4 * r + 2]);
  }
  longest = std::max({lengths[0], lengths[1], lengths[2]});
  const float shortest = std::min({lengths[0], lengths[1], lengths[2]});
  if (!(shortest > 0.05f) || !std::isfinite(longest)) {
    return INFINITY;
  }
  float error = longest / shortest - 1.0f;
  for (int a = 0; a < 3; a++) {
    for (int b = a + 1; b < 3; b++) {
      const float dot = w.m[4 * a] * w.m[4 * b] + w.m[4 * a + 1] * w.m[4 * b + 1] +
                        w.m[4 * a + 2] * w.m[4 * b + 2];
      error = std::max(error, std::abs(dot) / (lengths[a] * lengths[b]));
    }
  }
  return error;
}

// A draw's other four-register groups that hold its world as c0-c3 implies it
// (matWorldVS: the world position lighting and the shadow maps are looked up
// with) moved as c0-c3 was: world0 x move, in the group's layout. So a part
// moved with its car (a wheel, a door, the body) shades where it's drawn.
void MoveWorldRows(const uint16_t* registers, uint32_t count, float* vertex, const Mat4& world0,
                   const Mat4d& move_delta) {
  const Mat4 world0_t = tick_math::Transpose(world0);
  auto near16 = [](const float* a, const float* b) {
    for (int i = 0; i < 16; i++) {
      if (std::abs(a[i] - b[i]) > 2e-3f * std::max(1.0f, std::abs(b[i]))) {
        return false;
      }
    }
    return true;
  };
  for (uint32_t r = 4; r + 3 < count; r++) {
    if (registers[r + 1] != registers[r] + 1 || registers[r + 2] != registers[r] + 2 ||
        registers[r + 3] != registers[r] + 3 || (registers[r] >= 100 && registers[r] <= 103)) {
      continue;
    }
    float* x = vertex + 4 * r;
    // The register's own values moved by the car's move (W x move = W + W x
    // (move - I)): unchanged at the tick's point.
    if (near16(x, world0.m)) {
      Store(tick_math::ApplyDelta(tick_math::Load(x), move_delta), x);
    } else if (near16(x, world0_t.m)) {
      Store(tick_math::Transpose(
                tick_math::ApplyDelta(tick_math::Transpose(tick_math::Load(x)), move_delta)),
            x);
    } else {
      continue;
    }
    g_projector_counts.world_rows++;
    r += 3;
  }
}

// A car drawn through one of the cars' projectors into its pass (from straight
// above or the sun, the neon's or the headlights' pass), c0-c3 = W x P: the
// projector stays as the tick drew it (the draws that receive it sample the
// pass through the same P), and W moves with its car: C x P^-1 x
// [W(a0)^-1 W(a)] x P. The projector is the one whose world comes out most
// rigid (projectors are orthographic, so another one's can come out affine
// too), then nearest a car (its own car when tagged). Either register layout.
bool MoveThroughProjector(const KeptDraw& draw, const KeptMotion& motion, const uint16_t* registers,
                          float* vertex) {
  g_projector_miss = 0;
  if (motion.cars.empty()) {
    return false;
  }
  // A car's depth draw recorded through a known view-projection (tagged as it
  // was recorded, or untagged on a depth target only tagged ones of one
  // projector drew to): moved through exactly that, whatever the part's
  // scale, by its own car's move (the nearest car's within 6 units when
  // untagged by owner).
  int caster = draw.caster;
  bool by_target = false;
  if (caster < 0 && subtick::IsCarOwner(draw.owner) && draw.depth_target != kKeptNoTarget) {
    for (const auto& [target, index] : motion.caster_targets) {
      if (target == draw.depth_target) {
        caster = index;
        by_target = caster >= 0;
      }
    }
  }
  if (caster >= 0 && size_t(caster) < motion.casters.size() &&
      !motion.caster_shadow[size_t(caster)]) {
    // Recorded with another camera (the main view's smaller copies, the
    // mirror, a headlight): their own paths.
    g_projector_miss = subtick::IsCarOwner(draw.owner) ? 3 : 0;
    return false;
  }
  if (caster >= 0 && size_t(caster) < motion.casters.size()) {
    const KeptMotion::Projector& pr = motion.casters[size_t(caster)];
    if (!pr.valid) {
      g_projector_counts.rejected++;  // noted but not invertible
      return false;
    }
    const Mat4 c = tick_math::Load(vertex);
    for (bool columns : {false, true}) {
      const Mat4 m = columns ? tick_math::Transpose(c) : c;
      const Mat4 w = tick_math::Multiply(m, pr.inverse);
      if (!Affine(w)) {
        continue;
      }
      const KeptMotion::Car* car = nullptr;
      float best_distance = 6.0f;
      for (const KeptMotion::Car& k : motion.cars) {
        if (subtick::IsCarOwner(draw.owner)) {
          if (k.car == draw.owner) {
            car = &k;
          }
          continue;
        }
        const float dx = w.m[12] - k.w0.m[12], dy = w.m[13] - k.w0.m[13], dz = w.m[14] - k.w0.m[14];
        const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (distance < best_distance) {
          best_distance = distance;
          car = &k;
        }
      }
      if (!car) {
        g_projector_counts.no_car++;
        return false;
      }
      float longest = 0.0f;
      if (RigidError(w, longest) > 0.3f && g_projector_counts.sample_count < 4) {
        ProjectorCounts::Sample& sample = g_projector_counts.samples[g_projector_counts.sample_count++];
        sample.shader = draw.vertex_shader;
        float cosine = 0.0f;
        for (int a = 0; a < 3; a++) {
          sample.lengths[a] = std::sqrt(w.m[4 * a] * w.m[4 * a] + w.m[4 * a + 1] * w.m[4 * a + 1] +
                                        w.m[4 * a + 2] * w.m[4 * a + 2]);
        }
        for (int a = 0; a < 3; a++) {
          for (int b = a + 1; b < 3; b++) {
            const float dot = w.m[4 * a] * w.m[4 * b] + w.m[4 * a + 1] * w.m[4 * b + 1] +
                              w.m[4 * a + 2] * w.m[4 * b + 2];
            const float size = sample.lengths[a] * sample.lengths[b];
            cosine = std::max(cosine, size > 0.0f ? std::abs(dot) / size : 1.0f);
          }
        }
        sample.cosine = cosine;
      }
      // X - I = P^-1 x (move - I) x P, in double.
      const Mat4d change = tick_math::Multiply(
          tick_math::Multiply(pr.inverse_d, car->move_delta), tick_math::ToDouble(pr.p));
      Store(columns ? tick_math::Transpose(tick_math::ApplyDelta(m, change))
                    : tick_math::ApplyDelta(m, change),
            vertex);
      MoveWorldRows(registers, draw.vertex_count, vertex, w, car->move_delta);
      (by_target ? g_projector_counts.by_target : g_projector_counts.by_caster)++;
      return true;
    }
    g_projector_counts.not_affine++;
    return false;
  }
  if (motion.projectors.empty()) {
    return false;
  }
  constexpr float kMostError = 0.3f;  // rows' lengths within 30%, near right angles
  constexpr float kFarthest = 6.0f;   // from the car's origin
  const Mat4 c = tick_math::Load(vertex);
  const KeptMotion::Car* best_car = nullptr;
  const KeptMotion::Projector* best_projector = nullptr;
  bool best_columns = false;
  Mat4 best_world{};
  float best_score = INFINITY;
  bool affine = false, rigid = false;
  for (bool columns : {false, true}) {
    const Mat4 m = columns ? tick_math::Transpose(c) : c;
    for (const KeptMotion::Projector& pr : motion.projectors) {
      const Mat4 w = tick_math::Multiply(m, pr.inverse);
      if (!Affine(w)) {
        continue;
      }
      affine = true;
      float longest = 0.0f;
      const float error = RigidError(w, longest);
      if (!(error < kMostError && longest < 8.0f)) {
        continue;
      }
      rigid = true;
      for (const KeptMotion::Car& car : motion.cars) {
        if (subtick::IsCarOwner(draw.owner) && car.car != draw.owner) {
          continue;
        }
        const float dx = w.m[12] - car.w0.m[12], dy = w.m[13] - car.w0.m[13],
                    dz = w.m[14] - car.w0.m[14];
        const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
        // The most rigid world wins; the distance only breaks near ties.
        const float score = error + 0.002f * distance;
        if (distance < kFarthest && score < best_score) {
          best_score = score;
          best_car = &car;
          best_projector = &pr;
          best_columns = columns;
          best_world = w;
        }
      }
    }
  }
  if (!best_car) {
    if (affine && subtick::IsCarOwner(draw.owner)) {
      g_projector_miss = rigid ? 2 : 1;
    }
    return false;
  }
  const Mat4d change =
      tick_math::Multiply(tick_math::Multiply(best_projector->inverse_d, best_car->move_delta),
                          tick_math::ToDouble(best_projector->p));
  if (best_columns) {
    Store(tick_math::Transpose(tick_math::ApplyDelta(tick_math::Transpose(c), change)), vertex);
  } else {
    Store(tick_math::ApplyDelta(c, change), vertex);
  }
  MoveWorldRows(registers, draw.vertex_count, vertex, best_world, best_car->move_delta);
  g_projector_counts.by_fit++;
  return true;
}

// A kept draw's vertex constants moved to the frame's point: c0-c3 (world x
// view-projection, either register layout) by the camera's and its car's
// moves, the eye, and the rows of its car's world.
KeptMove MoveKeptConstants(const KeptFrame& kept, const KeptDraw& draw, const KeptMotion& motion,
                           float* vertex) {
  g_last_depth_range = {};
  g_last_reflection = {};
  g_last_previous_vp = 0;
  // The game's motion blur keeps the last view-projection in c100-c103: the
  // draw's c0-c3 as the last tick frame drew it (the next tick's c100-c103
  // are this tick's c0-c3, bit for bit, in the same layout). A scenery
  // draw's moves on the way there at the frame's share of the tick (a - a0),
  // so the blur's previous view stays one tick behind the frame's camera and
  // reaches the next tick's value as it comes (moved with the camera's change
  // instead, it kept the last tick's step relative to the frame's view, and
  // jumped back at each tick: off the path, with the camera's shake). Others
  // (a car's: its next value depends on its own world), or one too far from
  // c0-c3 (a cut), move with the camera as c0-c3 do.
  uint32_t previous_vp = UINT32_MAX;
  if (motion.main.valid) {
    const uint16_t* registers = kept.registers.data() + draw.vertex_first;
    const bool has_c0 = draw.vertex_count >= 4 && registers[0] == 0 && registers[1] == 1 &&
                        registers[2] == 2 && registers[3] == 3;
    for (uint32_t r = 0; r + 3 < draw.vertex_count; r++) {
      if (registers[r] == 100 && registers[r + 1] == 101 && registers[r + 2] == 102 &&
          registers[r + 3] == 103) {
        const Mat4d& change = motion.main.change_delta;
        float* x = vertex + 4 * r;
        const Mat4 m = tick_math::Load(x);
        bool near = has_c0 && r >= 4 && !subtick::IsCarOwner(draw.owner);
        for (int i = 0; i < 16 && near; i++) {
          near = std::abs(x[i] - vertex[i]) <= 0.2f * (1.0f + std::abs(vertex[i]));
        }
        if (near) {
          const float share = std::clamp(motion.since_tick, 0.0f, 1.0f);
          if (share > 0.0f) {
            for (int i = 0; i < 16; i++) {
              x[i] += share * (vertex[i] - x[i]);
            }
          }
          g_last_previous_vp = 1;
          previous_vp = r;
          break;
        }
        g_last_previous_vp = 2;
        // Its depth range is its camera pass's, as c0-c3's.
        if (Affine(tick_math::Multiply(m, motion.main.vp0_inverse))) {
          const tick_math::DepthRange range =
              tick_math::DepthRangeOf(m, motion.main.vp0_inverse_d);
          Store(tick_math::ApplyDelta(m, tick_math::ThroughDepthRange(change, range)), x);
          previous_vp = r;
        } else if (const Mat4 t = tick_math::Transpose(m);
                   Affine(tick_math::Multiply(t, motion.main.vp0_inverse))) {
          const tick_math::DepthRange range =
              tick_math::DepthRangeOf(t, motion.main.vp0_inverse_d);
          Store(tick_math::Transpose(
                    tick_math::ApplyDelta(t, tick_math::ThroughDepthRange(change, range))),
                x);
          previous_vp = r;
        }
        break;
      }
    }
  }
  const KeptMotion::Camera* camera = draw.view == kKeptMirrorView ? &motion.mirror
                                     : draw.view == kKeptRaceView || draw.view == kKeptMenuView
                                         ? &motion.main
                                         : nullptr;
  const uint16_t* registers = kept.registers.data() + draw.vertex_first;
  const bool has_wvp = draw.vertex_count >= 4 && registers[0] == 0 && registers[1] == 1 &&
                       registers[2] == 2 && registers[3] == 3;
  // Another target drawn through the main camera (a smaller copy of the main
  // view: depth or masks the main view's passes sample in screen space): moved
  // as the main view, so it stays under what samples it. Told by c0-c3 being
  // a world matrix times the main camera's view-projection; a shadow map or
  // reflection has its own camera (the paint's reflection map's below).
  // Which camera drew a draw on another target is told by the closest fit
  // (FitError): another camera's view-projection can come out affine within
  // Affine's tolerance (the reflection map's and the main view's copies were
  // moved through a headlight's projector or the main camera).
  bool other_target = false;
  // The paint's reflection map: through its own camera at the frame's point,
  // when c0-c3 is a world through the view-projection noted with the list
  // (either layout; the draw's own depth range is worked out below) that fits
  // at least as well as through the main camera. Another target only when it
  // fits the map's camera exactly (a rigid world, within rounding). Not a
  // car's depth draw into a shadow projector's pass (those are the
  // projectors').
  bool reflection = false;
  double main_fit = INFINITY, reflection_fit = INFINITY;
  if (!camera && has_wvp) {
    const Mat4 c = tick_math::Load(vertex);
    if (motion.main.valid) {
      main_fit = FitErrorEither(c, motion.main.vp0_inverse, motion.main.vp0_inverse_d);
    }
    const bool shadow_caster = draw.caster >= 0 && size_t(draw.caster) < motion.casters.size() &&
                               motion.caster_shadow[size_t(draw.caster)];
    if (motion.reflection.valid && !draw.screen_target && !shadow_caster) {
      reflection_fit =
          FitErrorEither(c, motion.reflection.vp0_inverse, motion.reflection.vp0_inverse_d);
    }
    const bool on_map = !draw.screen_target && IsReflectionTarget(draw.target);
    constexpr double kExactFit = 1e-4;
    if (std::isfinite(reflection_fit) && reflection_fit <= main_fit &&
        (on_map || reflection_fit < kExactFit)) {
      camera = &motion.reflection;
      reflection = true;
      g_last_reflection.draw = &draw;
      g_last_reflection.why = kReflectionMoved;
    } else if (on_map) {
      g_last_reflection.draw = &draw;
      g_last_reflection.why = motion.reflection.valid ? kReflectionNotAffine
                                                      : ReflectionWhy(motion.reflection_why);
    }
  }
  if (!camera && has_wvp && MoveThroughProjector(draw, motion, registers, vertex)) {
    return KeptMove::kProjectorCar;
  }
  if (bool scenery = false;
      !camera && has_wvp &&
      MoveThroughHeadlight(draw, motion, vertex, scenery, std::min(main_fit, reflection_fit))) {
    return scenery ? KeptMove::kHeadlightScenery : KeptMove::kHeadlightCar;
  }
  if (!camera && has_wvp && std::isfinite(main_fit)) {
    camera = &motion.main;
    other_target = true;
  }
  if (!camera || !camera->valid) {
    // A car's draw on a projector's pass left as the tick drew it, and why.
    if (g_projector_miss == 1) {
      g_projector_counts.not_rigid++;
    } else if (g_projector_miss == 2) {
      g_projector_counts.too_far++;
    } else if (g_projector_miss == 3) {
      g_projector_counts.other_camera++;
    }
    return KeptMove::kOtherView;
  }
  // A draw with no owner moved with a car on the last two ticks (its glow,
  // neon or projector recorded outside the car's own draw) moves with it.
  const uint32_t owner =
      subtick::IsCarOwner(draw.owner) ? draw.owner : KeptPatches_InferredOwner(draw);
  const KeptMotion::Car* car = nullptr;
  if (subtick::IsCarOwner(owner)) {
    for (const KeptMotion::Car& c : motion.cars) {
      if (c.car == owner) {
        car = &c;
        break;
      }
    }
  }
  // X = VP0^-1 x [W(a0)^-1 W(a)] x VP(a), as X - I in double:
  // VP0^-1 x (dVP + Mc x VP0 + Mc x dVP) with Mc = move - I and dVP =
  // VP(a) - VP0. Exactly 0 at the tick's own point.
  Mat4d change = camera->change_delta;
  if (car && !car->still) {
    const Mat4d& mc = car->move_delta;
    const Mat4d vp0 = tick_math::ToDouble(camera->vp0);
    const Mat4d sum = tick_math::Add(
        tick_math::Add(camera->vp_delta, tick_math::Multiply(mc, vp0)),
        tick_math::Multiply(mc, camera->vp_delta));
    change = tick_math::Multiply(camera->vp0_inverse_d, sum);
  }
  uint32_t first = 0;
  KeptMove kind = KeptMove::kNotMoved;
  // A camera-centered draw's world follows the eye: W(a0) moved by the eye's
  // move, then the frame's view-projection (in the draw's depth range).
  // As C x X plus the eye's move through VP(a): unchanged at the tick's point.
  auto centered = [&](const Mat4& c, uint8_t axes, const tick_math::DepthRange& range) {
    Mat4 out = tick_math::ApplyDelta(c, tick_math::ThroughDepthRange(change, range));
    const Mat4d vp = range.kind == tick_math::DepthRange::kOwn
                         ? tick_math::Multiply(tick_math::ToDouble(camera->vp), range.k)
                         : tick_math::ToDouble(camera->vp);
    for (int j = 0; j < 4; j++) {
      double sum = out.m[12 + j];
      for (int i = 0; i < 3; i++) {
        if (!(axes & (1u << i))) {
          continue;
        }
        sum += double(camera->eye[i] - camera->eye0[i]) * vp.m[i * 4 + j];
      }
      out.m[12 + j] = float(sum);
    }
    return out;
  };
  const bool may_center = !car && camera->eye_valid;
  if (has_wvp) {
    first = 4;
    const Mat4 c = tick_math::Load(vertex);
    const Mat4 rows = tick_math::Multiply(c, camera->vp0_inverse);
    const Mat4 t = tick_math::Transpose(c);
    const Mat4 columns = tick_math::Multiply(t, camera->vp0_inverse);
    // m: c0-c3 as rows; world: m through VP0^-1 (the gate, as before).
    auto move = [&](const Mat4& m, const Mat4& world) {
      const tick_math::DepthRange range = tick_math::DepthRangeOf(m, camera->vp0_inverse_d);
      g_last_depth_range = {range.kind, range.scale, range.offset};
      const Mat4 own_world =
          tick_math::WorldThroughDepthRange(m, world, camera->vp0_inverse_d, range);
      if (const uint8_t axes = may_center ? CameraCenteredDraw(draw, own_world, camera->eye0) : 0) {
        kind = KeptMove::kCameraCentered;
        return centered(m, axes, range);
      }
      kind = car ? KeptMove::kCar : KeptMove::kWorld;
      // C x X
      const Mat4 out = tick_math::ApplyDelta(m, tick_math::ThroughDepthRange(change, range));
      if (car) {
        MoveWorldRows(registers, draw.vertex_count, vertex, own_world, car->move_delta);
      }
      return out;
    };
    if (Affine(rows)) {
      Store(move(c, rows), vertex);
    } else if (Affine(columns)) {
      Store(tick_math::Transpose(move(t, columns)), vertex);
    }
  }
  for (uint32_t r = first; r < draw.vertex_count; r++) {
    if (r >= previous_vp && r < previous_vp + 4) {
      continue;  // moved above
    }
    float* x = vertex + 4 * r;
    if (camera->eye_valid && KeptNear3(x, camera->eye0)) {
      for (int i = 0; i < 3; i++) {
        x[i] += camera->eye[i] - camera->eye0[i];  // unchanged at the tick's point
      }
      continue;
    }
    if (!car) {
      continue;
    }
    if (kind == KeptMove::kNotMoved) {
      kind = KeptMove::kCar;
    }
    for (int row = 0; row < 4; row++) {
      const float column0[4] = {car->w0.m[row], car->w0.m[4 + row], car->w0.m[8 + row],
                                car->w0.m[12 + row]};
      // The register's own value moved by the row's change (exactly 0 at
      // the tick's point).
      if (KeptNear4(x, car->w0.m + 4 * row)) {
        for (int j = 0; j < 4; j++) {
          x[j] += car->wa.m[4 * row + j] - car->w0.m[4 * row + j];
        }
        break;
      }
      if (KeptNear4(x, column0)) {
        for (int j = 0; j < 4; j++) {
          x[j] += car->wa.m[4 * j + row] - car->w0.m[4 * j + row];
        }
        break;
      }
    }
  }
  if (other_target) {
    return kind == KeptMove::kCar ? KeptMove::kOtherTargetCar : KeptMove::kOtherTargetWorld;
  }
  if (reflection) {
    g_last_reflection.centered = kind == KeptMove::kCameraCentered;
    return kind == KeptMove::kCar ? KeptMove::kReflectionCar : KeptMove::kReflection;
  }
  return kind;
}

}  // namespace

void Passes::set_drawing_kept(bool drawing) {
  state_->drawing_kept = drawing;
}

const char* Passes::KeptBlocker() const {
  const State& s = *state_;
  const KeptFrame& kept = s.keeper.kept();
  if (subtick::TickReplay_Mode() != subtick::TickReplayMode::kOn) {
    return "tick replay not on";
  }
  if (!s.kept_run.valid) {
    return "no recorded run (not kept)";
  }
  if (!kept.valid || !kept.info) {
    return "no kept frame";
  }
  if (kept.frame_serial != s.kept_run.frame_serial) {
    return "kept frame and run differ";
  }
  if (!s.mirror_by_tick) {
    return "mirror_by_tick off";
  }
  if (s.MirrorPerDraw()) {
    return "per-draw mirroring diagnostics";
  }
  if (s.front_mirror != s.kept_run.mirror) {
    return "the mirror moved on";
  }
  return nullptr;
}

bool Passes::CanDrawKept() const {
  const State& s = *state_;
  const KeptFrame& kept = s.keeper.kept();
  return s.kept_run.valid && kept.valid && kept.info &&
         kept.frame_serial == s.kept_run.frame_serial && s.mirror_by_tick &&
         !s.MirrorPerDraw() && s.front_mirror == s.kept_run.mirror &&
         subtick::TickReplay_Mode() == subtick::TickReplayMode::kOn;
}

void Passes::TakeKeptCheckTime(double& total_ms, double& most_ms) {
  State& s = *state_;
  total_ms = std::chrono::duration<double, std::milli>(s.check_time).count();
  most_ms = std::chrono::duration<double, std::milli>(s.check_most).count();
  s.check_time = s.check_most = {};
}

void Passes::DrawKept(gpu::CommandList* commands, uint8_t* base, float amount) {
  State& s = *state_;
  if (!CanDrawKept()) {
    return;
  }
  const KeptFrame& kept = s.keeper.kept();
  const State::KeptRun& run = s.kept_run;
  const auto check_start = std::chrono::steady_clock::now();
  if (SBX_GET(tick_replay_self_test) && kept.frame_serial != s.self_test_serial) {
    s.self_test_serial = kept.frame_serial;
    s.SelfTestKept(kept, run, amount);
  }
  s.BeginFeedback(commands);
  KeptPatches_BeginFrame(kept, amount);
  s.capture_between = KeptPatches_CaptureBetween(kept, amount);
  const auto check_time = std::chrono::steady_clock::now() - check_start;
  s.check_time += check_time;
  s.check_most = std::max(s.check_most, check_time);
  const KeptMotion motion = KeptMotionAt(kept, amount);
  // The registers as the frame started; each entry's changes follow.
  for (size_t i = 0; i < s.kept_registers.size() && i < run.start.size(); i++) {
    s.regs.values[s.kept_registers[i]] = run.start[i];
  }
  const LoadedVertexShader loaded = g_loaded_vertex_shader;
  for (const State::KeptEntry& e : run.entries) {
    g_kept_device_words = run.words.data() + e.words;
    g_kept_object_words = e.object_words.data();
    const auto& a = e.args;
    switch (e.kind) {
      case KeptEventKind::kDraw:
        s.DrawKeptEntry(commands, base, kept, e, motion, amount);
        break;
      case KeptEventKind::kClear:
        s.ClearItem(commands, base, e.device, a[0], a[1], a[2], a[3]);
        break;
      case KeptEventKind::kResolve:
        s.kept_destination_fetch = e.destination_kept ? e.destination_fetch.data() : nullptr;
        s.ResolveItem(commands, base, e.device, a.data());
        s.kept_destination_fetch = nullptr;
        break;
      case KeptEventKind::kBeginTiling:
        s.BeginTilingWith(commands, base, e.device, a[0], a[1], std::bit_cast<float>(a[2]));
        break;
      case KeptEventKind::kTiledResolve: {
        const int32_t rect[4] = {int32_t(a[2]), int32_t(a[3]), int32_t(a[4]), int32_t(a[5])};
        const int32_t point[2] = {int32_t(a[8]), int32_t(a[9])};
        const float color[4] = {std::bit_cast<float>(a[10]), std::bit_cast<float>(a[11]),
                                std::bit_cast<float>(a[12]), std::bit_cast<float>(a[13])};
        s.kept_destination_fetch = e.destination_kept ? e.destination_fetch.data() : nullptr;
        s.TiledResolveWith(commands, base, e.device, a[0], a[1] ? rect : nullptr, a[6],
                           a[7] ? point : nullptr, color, std::bit_cast<float>(a[14]), a[15],
                           a[16]);
        s.kept_destination_fetch = nullptr;
        break;
      }
      case KeptEventKind::kEndTiling:
        s.tiling = false;
        break;
      case KeptEventKind::kFrontBufferResolve:
        s.FrontBufferResolveWith(commands, base, e.device, a[0]);
        break;
      case KeptEventKind::kMovie:
        break;  // never kept
    }
  }
  g_kept_device_words = nullptr;
  g_kept_object_words = nullptr;
  g_loaded_vertex_shader = loaded;
  s.kept_counts.frames++;
  if (SBX_GET(log_tick_replay)) {
    s.LogKeptCounts();
    s.LogKeptSources(base, run);
  }
}

namespace {

// --tick_replay_self_test: a frame between ticks drawn at the tick's own point
// must equal the tick frame (every move is then no move). Each kept frame's
// draws are worked out at that point through the same steps a frame between
// takes, without drawing, and each value that differs from what the tick
// drew is counted by shader and register, with the step that changed it.
// Register state, textures and targets are replayed from the tick's words
// as recorded, so only the float constants and inline vertices can differ.
struct SelfTestRegister {
  bool vertex = false;
  uint64_t shader = 0;
  uint16_t reg = 0;
  uint8_t step = 0;      // 0 camera/world moves, 1 patches, 2 noted values
  uint8_t move = 0;      // the draw's KeptMove
  uint64_t count = 0;
  float worst = 0.0f;
  float tick[4] = {}, replay[4] = {};
};
struct SelfTestStats {
  uint64_t frames = 0, draws = 0, draws_differing = 0, values_differing = 0,
           inline_differing = 0;
  // Halfway to the next tick: lighting eyes (EyePos) not at the frame's eye,
  // and light slots whose place and beam moved by different amounts (one
  // moved, the other left at the tick's).
  uint64_t eyes_behind = 0, slots_split = 0;
  // Registers still holding a tick before's light note at the tick's point
  // (the tick frame drew them a tick late: not fixed by FixLightLag).
  uint64_t behind = 0;
  std::map<std::tuple<uint64_t, bool, uint16_t>, uint64_t> behind_registers;  // shader, pixel, register
  // The self-test's own time per kept frame tested.
  std::chrono::steady_clock::duration time{}, most{};
  std::unordered_map<uint64_t, SelfTestRegister> registers;
  std::chrono::steady_clock::time_point since{};
} g_self_test;

const char* KeptMoveName(uint8_t move) {
  static constexpr const char* kNames[] = {"other view",      "world",          "car",
                                           "camera-centered", "not moved",      "other target",
                                           "other target car", "projector car", "headlight car",
                                           "headlight course"};
  return move < std::size(kNames) ? kNames[move] : "?";
}

}  // namespace

void Passes::State::SelfTestKept(const KeptFrame& kept, const KeptRun& run, float amount) {
  if (!kept.valid || !kept.info || run.entries.empty()) {
    return;
  }
  const auto started = std::chrono::steady_clock::now();
  const float a0 = kept.info->amount;
  // The tick's analysis first (normally done after its present), so its
  // per-tick counts aren't lost with the self-test's own.
  KeptPatches_OnTickKept(kept);
  KeptPatches_AnalyzeTick();
  // Counters the frames between report stay theirs.
  const auto noted = g_noted_counts;
  const auto projector = g_projector_counts;
  const auto shadows = shadow_counts;
  KeptPatches_SaveCounts();
  // A slice of the draws, from where the last kept frame's slice ended: the
  // whole frame costs about two frames between's work, too much to leave on.
  constexpr uint32_t kDrawsPerTick = 32;
  std::vector<size_t> slice;
  slice.reserve(kDrawsPerTick);
  const size_t entries = run.entries.size();
  size_t at = self_test_next % entries;
  for (size_t n = 0; n < entries && slice.size() < kDrawsPerTick; n++, at = (at + 1) % entries) {
    const KeptEntry& e = run.entries[at];
    if (e.kind == KeptEventKind::kDraw && e.draw >= 0 && size_t(e.draw) < kept.draws.size()) {
      slice.push_back(at);
    }
  }
  self_test_next = at;
  std::vector<uint32_t> behind;
  KeptPatches_BeginFrame(kept, a0);
  const KeptMotion motion = KeptMotionAt(kept, a0);
  SelfTestStats& t = g_self_test;
  t.frames++;
  const float* values = kept.values.data();
  std::vector<float> vertex, pixel;
  std::vector<uint8_t> inline_bytes;
  std::vector<uint8_t> flagged;
  for (size_t index : slice) {
    const KeptEntry& e = run.entries[index];
    const KeptDraw& draw = kept.draws[size_t(e.draw)];
    const float* vertex0 = values + 4 * size_t(draw.vertex_first);
    const float* pixel0 = values + 4 * size_t(draw.pixel_first);
    vertex.assign(vertex0, vertex0 + 4 * size_t(draw.vertex_count));
    pixel.assign(pixel0, pixel0 + 4 * size_t(draw.pixel_count));
    flagged.assign(size_t(draw.vertex_count) + draw.pixel_count, 0);
    bool differs = false;
    uint8_t move = 0;
    auto compare = [&](uint8_t step) {
      for (int side = 0; side < 2; side++) {
        const uint32_t count = side == 0 ? draw.vertex_count : draw.pixel_count;
        const float* before = side == 0 ? vertex0 : pixel0;
        const float* after = side == 0 ? vertex.data() : pixel.data();
        const uint32_t first = side == 0 ? draw.vertex_first : draw.pixel_first;
        for (uint32_t r = 0; r < count; r++) {
          uint8_t& f = flagged[side == 0 ? r : draw.vertex_count + r];
          if (f) {
            continue;
          }
          float worst = 0.0f;
          for (int k = 0; k < 4; k++) {
            const float b = before[4 * r + k], x = after[4 * r + k];
            const float d = std::abs(x - b);
            if (!(d <= 1e-4f * std::max(1.0f, std::abs(b)))) {
              worst = std::max(worst, std::isfinite(d) ? d : INFINITY);
            }
          }
          if (worst == 0.0f) {
            continue;
          }
          f = 1;
          differs = true;
          t.values_differing++;
          const uint16_t reg = kept.registers[first + r];
          const uint64_t shader = side == 0 ? draw.vertex_shader : draw.pixel_shader;
          const uint64_t key = (shader * 0x9E3779B97F4A7C15ull) ^ (uint64_t(side) << 63) ^
                               (uint64_t(reg) << 8) ^ step;
          SelfTestRegister& sr = t.registers[key];
          sr.vertex = side == 0;
          sr.shader = shader;
          sr.reg = reg;
          sr.step = step;
          sr.move = move;
          sr.count++;
          if (worst >= sr.worst) {
            sr.worst = worst;
            std::copy(before + 4 * r, before + 4 * r + 4, sr.tick);
            std::copy(after + 4 * r, after + 4 * r + 4, sr.replay);
          }
        }
      }
    };
    move = uint8_t(MoveKeptConstants(kept, draw, motion, vertex.data()));
    compare(0);
    KeptConstants constants;
    constants.vertex = vertex.data();
    constants.pixel = pixel.data();
    if (e.call.inline_vertices) {
      inline_bytes.assign(run.bytes.begin() + e.bytes_first,
                          run.bytes.begin() + e.bytes_first + e.bytes_count);
      constants.inline_vertices = inline_bytes.data();
      constants.inline_bytes = e.bytes_count;
      constants.inline_stride = e.call.vertex_stride;
    }
    KeptPatches_Apply(draw, constants, a0);
    if (e.call.inline_vertices) {
      int32_t scissor_move[4];
      KeptUi_Apply(kept, draw, run.bytes.data() + e.bytes_first, constants, a0, scissor_move);
    }
    compare(1);
    behind.clear();
    MoveNotedConstants(draw, motion, vertex0, vertex.data(), pixel0, pixel.data(), &behind);
    compare(2);
    for (uint32_t hit : behind) {
      const bool pixel_side = (hit >> 31) != 0;
      const uint32_t r = hit & 0x7FFFFFFFu;
      const uint16_t reg =
          kept.registers[(pixel_side ? draw.pixel_first : draw.vertex_first) + r];
      const uint64_t shader = pixel_side ? draw.pixel_shader : draw.vertex_shader;
      t.behind++;
      t.behind_registers[{shader, pixel_side, reg}]++;
    }
    if (e.call.inline_vertices &&
        std::memcmp(inline_bytes.data(), run.bytes.data() + e.bytes_first, e.bytes_count) != 0) {
      // Words, not floats: a sprite corner moved to within rounding still counts.
      bool far = false;
      for (uint32_t b = 0; b + 4 <= e.bytes_count && !far; b += 4) {
        uint32_t x, y;
        std::memcpy(&x, inline_bytes.data() + b, 4);
        std::memcpy(&y, run.bytes.data() + e.bytes_first + b, 4);
        if (x != y) {
          const float fx = std::bit_cast<float>(std::byteswap(x));
          const float fy = std::bit_cast<float>(std::byteswap(y));
          far = !(std::abs(fx - fy) <= 1e-4f * std::max(1.0f, std::abs(fy)));
        }
      }
      if (far) {
        t.inline_differing++;
        differs = true;
      }
    }
    t.draws++;
    t.draws_differing += differs;
  }
  // At the frame between's own point (halfway to the next tick at 60 Hz with
  // 30 Hz ticks), the pairs that must move together: a camera draw's
  // lighting eye with its camera, a light slot's place (p8+k) with its beam
  // (p24+k).
  const float half = amount > a0 && amount < 1.0f ? amount : a0 + 0.5f * (1.0f - a0);
  KeptPatches_BeginFrame(kept, half);
  const KeptMotion mid = KeptMotionAt(kept, half);
  for (size_t index : slice) {
    const KeptEntry& e = run.entries[index];
    const KeptDraw& draw = kept.draws[size_t(e.draw)];
    const KeptMotion::Camera* camera = draw.view == kKeptMirrorView ? &mid.mirror
                                       : draw.view == kKeptRaceView || draw.view == kKeptMenuView
                                           ? &mid.main
                                           : nullptr;
    if (!camera || !camera->valid || !camera->eye_valid || draw.pixel_count == 0) {
      continue;
    }
    const float* vertex0 = values + 4 * size_t(draw.vertex_first);
    const float* pixel0 = values + 4 * size_t(draw.pixel_first);
    vertex.assign(vertex0, vertex0 + 4 * size_t(draw.vertex_count));
    pixel.assign(pixel0, pixel0 + 4 * size_t(draw.pixel_count));
    MoveKeptConstants(kept, draw, mid, vertex.data());
    KeptConstants constants;
    constants.vertex = vertex.data();
    constants.pixel = pixel.data();
    KeptPatches_Apply(draw, constants, half);
    MoveNotedConstants(draw, mid, vertex0, vertex.data(), pixel0, pixel.data());
    const uint16_t* regs = kept.registers.data() + draw.pixel_first;
    auto index_of = [&](uint16_t reg) -> int {
      for (uint32_t r = 0; r < draw.pixel_count; r++) {
        if (regs[r] == reg) {
          return int(r);
        }
      }
      return -1;
    };
    auto moved = [&](int r) {
      for (int k = 0; k < 3; k++) {
        const float b = pixel0[4 * r + k];
        if (!(std::abs(pixel[4 * r + k] - b) <= 1e-4f * std::max(1.0f, std::abs(b)))) {
          return true;
        }
      }
      return false;
    };
    for (uint32_t r = 0; r < draw.pixel_count; r++) {
      if (KeptNear3(pixel0 + 4 * r, camera->eye0) && !KeptNear3(pixel.data() + 4 * r, camera->eye)) {
        t.eyes_behind++;
      }
    }
    for (uint16_t k = 0; k < 8; k++) {
      const int place = index_of(uint16_t(8 + k)), beam = index_of(uint16_t(24 + k));
      // A beam that doesn't turn while its place moves is fine (a car driving
      // straight): only a place left while its beam turned is split.
      if (place >= 0 && beam >= 0 && index_of(uint16_t(47 + k)) >= 0 && !moved(place) &&
          moved(beam)) {
        t.slots_split++;
      }
    }
  }
  g_noted_counts = noted;
  g_projector_counts = projector;
  shadow_counts = shadows;
  KeptPatches_RestoreCounts();

  const auto now = std::chrono::steady_clock::now();
  t.time += now - started;
  t.most = std::max(t.most, now - started);
  if (t.since.time_since_epoch().count() == 0) {
    t.since = now;
  }
  if (now - t.since < std::chrono::seconds(5)) {
    return;
  }
  t.since = now;
  std::vector<const SelfTestRegister*> list;
  for (const auto& [key, r] : t.registers) {
    list.push_back(&r);
  }
  std::sort(list.begin(), list.end(),
            [](const auto* a, const auto* b) { return a->count > b->count; });
  static constexpr const char* kSteps[] = {"camera/world move", "patch", "noted value"};
  std::vector<std::pair<std::tuple<uint64_t, bool, uint16_t>, uint64_t>> behind_list(
      t.behind_registers.begin(), t.behind_registers.end());
  std::sort(behind_list.begin(), behind_list.end(),
            [](const auto& a, const auto& b) { return a.second > b.second; });
  std::string behind_text;
  for (size_t i = 0; i < behind_list.size() && i < 8; i++) {
    const auto& [shader, pixel_side, reg] = behind_list[i].first;
    behind_text += std::format("{}{:016X} {}{}: {}", i ? ", " : "", shader,
                               pixel_side ? 'p' : 'c', reg, behind_list[i].second);
  }
  std::string text;
  for (size_t i = 0; i < list.size() && i < 16; i++) {
    const SelfTestRegister& r = *list[i];
    text += std::format(
        "{}{:016X} {}{} ({}, {} draw): {} times, worst {:.4g}, tick ({:.4g} {:.4g} {:.4g} "
        "{:.4g}) at the tick's point ({:.4g} {:.4g} {:.4g} {:.4g})",
        i ? "; " : "", r.shader, r.vertex ? 'c' : 'p', r.reg, kSteps[r.step], KeptMoveName(r.move),
        r.count, r.worst, r.tick[0], r.tick[1], r.tick[2], r.tick[3], r.replay[0], r.replay[1],
        r.replay[2], r.replay[3]);
  }
  SBX_LOG_INFO("tick replay: self-test (frames between at the tick's own point vs the tick "
               "frame; {} draws a tick, {:.2f} ms each tick, worst {:.2f}): {} frames, {} draws, "
               "{} differing ({} values, {} with inline vertices moved); at the frame between's "
               "point: {} lighting eyes left at the tick's, {} light slots' places left while "
               "their beams turned; {} light registers the tick frame drew a tick late (the tick "
               "before's notes, not fixed){}{}{}{}",
               kDrawsPerTick,
               t.frames ? std::chrono::duration<double, std::milli>(t.time).count() / t.frames : 0.0,
               std::chrono::duration<double, std::milli>(t.most).count(), t.frames, t.draws,
               t.draws_differing, t.values_differing, t.inline_differing, t.eyes_behind,
               t.slots_split, t.behind, behind_text.empty() ? "" : " (", behind_text,
               behind_text.empty() ? "" : ")", text.empty() ? "" : "; most: " + text);
  const auto since = t.since;
  t = {};
  t.since = since;
}

void Passes::State::LogKeptSources(uint8_t* base, const KeptRun& run) {
  // Once a log line: how many objects the kept frame names have changed in
  // memory since its tick (what reading them live would have drawn).
  const auto now = std::chrono::steady_clock::now();
  if (kept_source_since.time_since_epoch().count() == 0) {
    kept_source_since = now;
  }
  if (now - kept_source_since < std::chrono::seconds(5)) {
    return;
  }
  kept_source_since = now;
  KeptSourceCounts& c = kept_source_counts;
  for (const KeptEntry& e : run.entries) {
    for (uint32_t i = 0; i < 3; i++) {
      const uint32_t object = run.words[e.words + kKeptObjectSlots[i]];
      for (uint32_t k = 0; k < 2 && object; k++) {
        c.objects_changed +=
            guest::LoadU32(base, object + kKeptObjectOffsets[i][k]) != e.object_words[2 * i + k];
      }
    }
  }
  SBX_LOG_INFO("tick replay: frames between: {} draws run again with the tick's shaders, {} "
               "skipped (no shaders resolved on the tick); this tick's objects changed in "
               "memory since: {} words (surfaces, index buffers)",
               c.shaders_recorded, c.shaders_missing, c.objects_changed);
  c = {};
}

void Passes::State::LogKeptCounts() {
  const auto now = std::chrono::steady_clock::now();
  if (kept_counts_since.time_since_epoch().count() == 0) {
    kept_counts_since = now;
  }
  if (now - kept_counts_since < std::chrono::seconds(5)) {
    return;
  }
  kept_counts_since = now;
  const KeptCounts& c = kept_counts;
  const KeptPatchCounts p = KeptPatches_TakeCounts();
  SBX_LOG_INFO("tick replay: frames between: {} frames, {} draws: {} world (the camera's), {} "
               "cars', {} camera-centered (sky), {} not moved (screen space, not a world "
               "matrix), {} on other targets; screen space: {} moved on where steady, {} kept "
               "(no earlier tick); {} draws unmatched with the last tick (per tick); constants "
               "(lights, projectors, reflections) moved: {} by the camera, {} by their own "
               "car, {} by another car, {} by a car as the camera sees it, {} by their "
               "register's kind ({} as matrices, {} eyes), {} changed and kept; sprites: {} "
               "draws moved; vertex shaders: {} library copies, {} as patched on the tick, {} "
               "declaration mismatches; constants moved on steadily: {}; {} cars' draws on "
               "other targets (shadow maps; as the tick drew them); {} feedback targets "
               "stepped from the tick's result; {} draws on other targets moved with the main "
               "camera; {} owner-less draws moved with a car; {} other cars' constants kept "
               "(not proven two ticks running); {} ticks not analyzed (a camera cut or change); {} "
               "draws matched loosely (textures changed; per tick); {} constants moved with a "
               "car they fit loosely; {} car-carried matrices kept whole (per tick); {} cars' "
               "draws moved through their projectors (shadows, neon; the projectors kept); {} "
               "projector constants kept as the tick drew them (per tick); {} cars' and {} "
               "course draws drawn again into headlights' maps through the moved projectors; {} "
               "headlights' projectors moved with their car in the draws that receive them "
               "(per tick); light slots: {} given another light (kept whole), {} beams made "
               "to move with their place (per tick)",
               c.frames, c.draws, c.world, c.car, c.camera_centered, c.not_moved, c.other_view,
               p.screen_moved, p.screen_no_history, p.unmatched, p.by_camera, p.by_own_car,
               p.by_other_car, p.by_car_view, p.learned, p.matrices, p.eyes, p.kept_changes,
               p.sprite_corners, c.vertex_copies, c.vertex_snapshots, c.declaration_mismatches,
               p.steady, c.car_other_target, c.feedback, c.other_target_moved, p.inferred,
               p.pending, p.camera_changes, p.loose_matched, p.near_fit, p.matrices_kept,
               c.projector_car, p.projector_kept, c.headlight_car, c.headlight_scenery,
               p.headlight_moved, p.slots_switched, p.slots_joined);
  {
    CameraCenteredCounts& n = g_camera_centered_counts;
    if (n.two_axes || n.missed) {
      SBX_LOG_INFO("tick replay: camera-centered: {} following the eye on two axes only; {} "
                   "of their shaders' draws not at the eye (moved as world draws), worst "
                   "offsets {:.3f} {:.3f} {:.3f}",
                   n.two_axes, n.missed, n.worst[0], n.worst[1], n.worst[2]);
    }
    n = CameraCenteredCounts{};
  }
  if (DepthRangeCounts& n = g_depth_range_counts; n.own || n.other) {
    std::string ranges;
    for (uint32_t i = 0; i < n.sample_count; i++) {
      ranges += std::format("{}{:016X} z' = {:.4g} z + {:.4g} w", i ? "; " : "",
                            n.samples[i].shader, n.samples[i].scale, n.samples[i].offset);
    }
    SBX_LOG_INFO("tick replay: depth ranges: {} camera draws moved through their own depth "
                 "range (near and far planes other than the kept camera's), {} left as before "
                 "(not a depth-only difference){}{}",
                 n.own, n.other, ranges.empty() ? "" : "; ranges: ", ranges);
    n = DepthRangeCounts{};
  }
  if (ReflectionCounts& n = g_reflection_counts; n.moved || c.reflection_feedback ||
      std::any_of(std::begin(n.left), std::end(n.left), [](uint64_t x) { return x != 0; })) {
    SBX_LOG_INFO("tick replay: reflection map: {} draws moved with its camera ({} cars', {} "
                 "camera-centered, {} through their own depth range); left as the tick drew "
                 "them: {} not a world through the noted view-projection, {} camera cut, {} "
                 "debug camera, {} cube mode, {} no camera noted, {} setting off; {} resolves "
                 "not stepped as a history (sampled before drawn: frames between sample the "
                 "last frame's redraw)",
                 n.moved, n.cars, n.centered, n.own_range, n.left[kReflectionNotAffine],
                 n.left[kReflectionCut], n.left[kReflectionDebugCamera],
                 n.left[kReflectionCubeMode], n.left[kReflectionNoNote], n.left[kReflectionOff],
                 c.reflection_feedback);
    n = ReflectionCounts{};
  }
  if (uint64_t* n = g_previous_vp_counts; n[1] || n[2]) {
    SBX_LOG_INFO("tick replay: motion blur: {} previous view-projections (c100-c103) moved "
                 "toward the next tick's (this tick's c0-c3), {} with the camera (a car's, "
                 "or too far from c0-c3)",
                 n[1], n[2]);
  }
  std::fill(std::begin(g_previous_vp_counts), std::end(g_previous_vp_counts), 0);
  std::string samples;
  for (uint32_t i = 0; i < g_projector_counts.sample_count; i++) {
    const ProjectorCounts::Sample& x = g_projector_counts.samples[i];
    samples += std::format("{}{:016X} rows {:.2f} {:.2f} {:.2f}, cos {:.2f}", i ? "; " : "",
                           x.shader, x.lengths[0], x.lengths[1], x.lengths[2], x.cosine);
  }
  SBX_LOG_INFO("tick replay: shadow passes: cars' depth draws moved through the view-projection "
               "they were recorded with: {} tagged, {} by their depth target; {} with no recorded "
               "view-projection, through the best-fitting projector; not moved: {} not affine "
               "through theirs, {} no car, {} noted view-projection rejected (not invertible); {} "
               "world rows moved with their draw (matWorldVS); cars' draws on another target "
               "left as the tick drew them: {} not rigid through any projector, {} too far from "
               "their car, {} recorded with another camera; view-projections noted: {}, {} "
               "shadow projectors', {} rejected{}{}",
               g_projector_counts.by_caster, g_projector_counts.by_target,
               g_projector_counts.by_fit, g_projector_counts.not_affine, g_projector_counts.no_car,
               g_projector_counts.rejected, g_projector_counts.world_rows,
               g_projector_counts.not_rigid, g_projector_counts.too_far,
               g_projector_counts.other_camera, shadow_counts.noted, shadow_counts.shadow,
               shadow_counts.rejected, samples.empty() ? "" : "; not rigid (moved anyway): ",
               samples);
  SBX_LOG_INFO("tick replay: lights: set to the frame's values by what the tick noted (any "
               "draw, matched or not): {} headlights' projectors, {} light slots' projectors, {} "
               "light slots' places and beams ({} of the slots' by the tick before's notes), {} camera "
               "views (sphere maps), {} lighting eyes; {} glow cross-fades weighted by the "
               "frame's share of a tick; {} light slot registers a tick late given this tick's "
               "values on tick frames (--tick_replay_light_lag_fix; tick before's notes left "
               "unpaired {}, paired two ways {})",
               g_noted_counts.headlights, g_noted_counts.light_projectors,
               g_noted_counts.light_vectors, g_noted_counts.previous, g_noted_counts.views,
               g_noted_counts.eyes, c.glow_weights, light_lag.replaced, light_lag.unpaired,
               light_lag.two_ways);
  light_lag.replaced = light_lag.unpaired = light_lag.two_ways = 0;
  g_noted_counts = {};
  g_projector_counts = {};
  shadow_counts = {};
  KeptPatches_LogKept();
  KeptUi_Log();
  kept_counts = {};
}

void Passes::State::DrawKeptEntry(gpu::CommandList* commands, uint8_t* base, const KeptFrame& kept,
                                  const KeptEntry& e, const KeptMotion& motion, float amount) {
  State& s = *this;
  const KeptRun& run = s.kept_run;
  for (uint32_t i = 0; i < e.deltas_count; i++) {
    const auto& [index, value] = run.deltas[e.deltas_first + i];
    s.regs.values[s.kept_registers[index]] = value;
  }
  if (e.draw < 0 || size_t(e.draw) >= kept.draws.size()) {
    return;  // not drawn on the tick
  }
  const KeptDraw& draw = kept.draws[size_t(e.draw)];
  const float* values = kept.values.data();
  s.kept_vertex.assign(values + 4 * size_t(draw.vertex_first),
                       values + 4 * size_t(draw.vertex_first + draw.vertex_count));
  s.kept_pixel.assign(values + 4 * size_t(draw.pixel_first),
                      values + 4 * size_t(draw.pixel_first + draw.pixel_count));
  const KeptMove move = MoveKeptConstants(kept, draw, motion, s.kept_vertex.data());
  if (g_last_depth_range.kind == tick_math::DepthRange::kOwn) {
    DepthRangeCounts& n = g_depth_range_counts;
    n.own++;
    // A few distinct ranges: which passes these are.
    bool seen = false;
    for (uint32_t i = 0; i < n.sample_count; i++) {
      seen = seen || std::abs(n.samples[i].scale - g_last_depth_range.scale) <=
                         1e-3 * std::abs(n.samples[i].scale);
    }
    if (!seen && n.sample_count < 4) {
      n.samples[n.sample_count++] = {draw.vertex_shader, g_last_depth_range.scale,
                                     g_last_depth_range.offset};
    }
  } else if (g_last_depth_range.kind == tick_math::DepthRange::kOther) {
    g_depth_range_counts.other++;
  }
  g_previous_vp_counts[g_last_previous_vp]++;
  if (g_last_reflection.draw == &draw) {
    ReflectionCounts& n = g_reflection_counts;
    if (move == KeptMove::kReflection || move == KeptMove::kReflectionCar) {
      n.moved++;
      n.cars += move == KeptMove::kReflectionCar;
      n.centered += g_last_reflection.centered;
      n.own_range += g_last_depth_range.kind == tick_math::DepthRange::kOwn;
    } else if (move == KeptMove::kOtherView) {
      n.left[g_last_reflection.why]++;
    }
  }
  switch (move) {
    case KeptMove::kOtherView:
      s.kept_counts.other_view++;
      s.kept_counts.car_other_target += subtick::IsCarOwner(draw.owner);
      break;
    case KeptMove::kWorld:
      s.kept_counts.world++;
      break;
    case KeptMove::kCar:
      s.kept_counts.car++;
      break;
    case KeptMove::kCameraCentered:
      s.kept_counts.camera_centered++;
      break;
    case KeptMove::kNotMoved:
      s.kept_counts.not_moved++;
      break;
    case KeptMove::kOtherTargetWorld:
    case KeptMove::kOtherTargetCar:
      s.kept_counts.other_target_moved++;
      break;
    case KeptMove::kProjectorCar:
      s.kept_counts.projector_car++;
      break;
    case KeptMove::kHeadlightCar:
      s.kept_counts.headlight_car++;
      break;
    case KeptMove::kHeadlightScenery:
      s.kept_counts.headlight_scenery++;
      break;
    case KeptMove::kReflection:
    case KeptMove::kReflectionCar:
      break;  // g_reflection_counts
  }
  s.kept_counts.draws++;
  KeptConstants constants;
  constants.vertex = s.kept_vertex.data();
  constants.pixel = s.kept_pixel.data();
  DrawCall call = e.call;
  if (call.inline_vertices) {
    s.kept_inline.assign(run.bytes.begin() + e.bytes_first,
                         run.bytes.begin() + e.bytes_first + e.bytes_count);
    constants.inline_vertices = s.kept_inline.data();
    constants.inline_bytes = e.bytes_count;
    constants.inline_stride = call.vertex_stride;
  }
  KeptPatches_Apply(draw, constants, amount);
  s.kept_behind.clear();
  MoveNotedConstants(draw, motion, values + 4 * size_t(draw.vertex_first), s.kept_vertex.data(),
                     values + 4 * size_t(draw.pixel_first), s.kept_pixel.data(),
                     s.capture_between ? &s.kept_behind : nullptr);
  if (s.capture_between) {
    KeptPatches_NoteBetween(draw, s.kept_vertex.data(), s.kept_pixel.data(), s.kept_behind,
                            uint8_t(uint8_t(move) | (uint8_t(g_last_depth_range.kind) << 4)));
  }
  // A UI movie's draw at the frame's time (renderer/kept_ui.h), its scissor
  // moved with it.
  const uint32_t* tick_words = g_kept_device_words;
  std::array<uint32_t, kKeptDeviceWordCount> ui_words;
  int32_t scissor_move[4];
  if (call.inline_vertices &&
      KeptUi_Apply(kept, draw, run.bytes.data() + e.bytes_first, constants, amount,
                   scissor_move) &&
      tick_words && tick_words[kKeptScissorWords] != 0) {
    std::copy(tick_words, tick_words + kKeptDeviceWordCount, ui_words.begin());
    for (int k = 0; k < 4; k++) {
      ui_words[kKeptScissorWords + 1 + k] =
          uint32_t(int32_t(ui_words[kKeptScissorWords + 1 + k]) + scissor_move[k]);
    }
    g_kept_device_words = ui_words.data();
  }
  if (call.inline_vertices && draw.pixel_shader == kGlowCrossFade && kept.info) {
    // The glow's cross-fade (and the nitrous zoom blur, the same shader into
    // the main view), from the tick's result (put back after the frame): at
    // the game's weight a frame between took a whole tick's step past the
    // tick frame, so the glow around moving lights flickered every other
    // frame. Its weight (the history's, the quad's vertex alpha) raised to the
    // frame's share of a tick since the tick frame: one share further on.
    const float share = std::clamp(amount - kept.info->amount, 0.0f, 1.0f);
    const uint32_t stride = call.vertex_stride;
    for (uint32_t at = 28; stride >= 32 && at + 4 <= s.kept_inline.size(); at += stride) {
      uint32_t word;
      std::memcpy(&word, s.kept_inline.data() + at, 4);
      const float weight = std::bit_cast<float>(std::byteswap(word));
      if (weight > 0.0f && weight < 1.0f) {
        word = std::byteswap(std::bit_cast<uint32_t>(std::pow(weight, share)));
        std::memcpy(s.kept_inline.data() + at, &word, 4);
      }
    }
    s.kept_counts.glow_weights++;
  }
  if (call.inline_vertices) {
    // Into this frame's part of the inline vertices, as InlineDraw does.
    const uint32_t size = e.bytes_count;
    const uint32_t offset = (s.inline_offset + 15) & ~15u;
    if (!size || offset + size > s.inline_slot_size()) {
      s.stats.failed++;
      s.stats.failed_by[7]++;
      g_kept_device_words = tick_words;
      return;
    }
    s.inline_offset = offset + size;
    call.vertex_address = kInlineVertices + s.frame * s.inline_slot_size() + offset;
    std::memcpy(s.draw_mirror().mapped + call.vertex_address, s.kept_inline.data(), size);
    s.draw_mirror().Written(call.vertex_address, size);
    uint32_t* fetch = &s.regs.values[reg::kFetchConstants];
    fetch[2 * kInlineFetchConstant] = call.vertex_address | 3;
    fetch[2 * kInlineFetchConstant + 1] =
        0x10000000u | ((size / 4) << 2) | uint32_t(guest_gpu::Endian::k8in32);
  }
  g_kept_vertex_copy =
      e.vertex_copy >= 0 ? &run.vertex_copies[size_t(e.vertex_copy)] : &kNoVertexShader;
  g_kept_vertex_snapshot =
      e.vertex_snapshot >= 0 ? &run.vertex_snapshots[size_t(e.vertex_snapshot)] : nullptr;
  s.kept_constants[0] = s.kept_vertex.data();
  s.kept_constants[1] = s.kept_pixel.data();
  s.kept_constant_count[0] = draw.vertex_count;
  s.kept_constant_count[1] = draw.pixel_count;
  s.kept_draw_entry = &e;
  s.Draw(commands, base, e.device, call);
  s.kept_draw_entry = nullptr;
  g_kept_device_words = tick_words;
  g_kept_vertex_copy = g_kept_vertex_snapshot = nullptr;
  s.kept_constants[0] = s.kept_constants[1] = nullptr;
  if (s.glow_history.pending) {
    s.UpdateGlowHistory(commands, base);
  }
  if (call.inline_vertices) {
    MarkFetchConstantsDirty(1ull << (63 - kInlineFetchConstant / 3));
    MarkRegistersDirty(reg::kIndexOffset, 1ull << 63);
  }
}

}  // namespace renderer
