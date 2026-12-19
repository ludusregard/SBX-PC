// Tick replay's patches past the camera and the cars' world
// (renderer/kept_patches.h).

#include "renderer/kept_patches.h"

#include "base/log.h"
#include "base/settings.h"
#include "renderer/kept_frame.h"
#include "subtick/ui_blend.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <format>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

SBX_SETTING_BOOL(tick_replay_move_constants, true, "Graphics", "Game/Frame Rate",
                 "Tick replay (experimental): lights, projected lights and reflections follow the "
                 "cars and the camera in frames between ticks (off: as the tick drew them).");
SBX_SETTING_DECLARE(bool, log_tick_replay);  // renderer/kept_frame.cpp

namespace renderer {

namespace {

// What moves a constant between ticks: the camera, a car, or a car as the
// camera sees it.
enum class Source : uint8_t { kCamera, kCar, kCarView };

// How its source's change X (row-vector math) moves a constant.
enum class Form : uint8_t {
  kPoint,          // xyz as a point (w = 1) times X, w kept: a light's position
  kDirection,      // xyz as a direction (w = 0) times X, w kept
  kDirectionHeight,  // xyz as a direction, w a height moved with the car's origin: a
                     // projector's facing and the height it fades around
  kVector,         // all four times X: a row of a matrix stored by rows (a world, a view)
  kVectorInverse,  // all four times X^-1 transposed: a column of a matrix stored by
                   // columns on X's other side (a projector, an inverse view)
  kRowsInverse,    // four registers, X^-1 times them: a projector or inverse view by rows
  kRowsTranspose,  // four registers, X^T times them: a world or view by columns
  kEye,            // the eye
};

struct ConstantPatch {
  bool vertex = false;  // a vertex register (else a pixel one)
  uint32_t index = 0;   // in the draw's packed registers (the first of four for kRows*)
  Source source = Source::kCamera;
  Form form = Form::kPoint;
  uint32_t car = 0;      // the car whose move it follows (car sources)
  bool learned = false;  // by its register's kind, not its own change
  // Another car's (not the draw's own) that another car fit too: used only
  // once the same car proved it on two ticks running, so cars driving alike
  // aren't taken for each other.
  bool pending = false;
  bool near = false;  // fit its car only loosely (NearFit)
};

// A changed register nothing proved to move, and for how many ticks running it
// moved alike (a time-like value: a scrolling texture, water, a fade).
struct SteadyRegister {
  bool vertex = false;
  uint32_t index = 0;
  uint8_t streak = 0;
};

struct DrawPlan {
  int prev = -1;        // the same draw in the last tick frame
  bool screen = false;  // screen-space (not the camera's): moved on as it moved last tick
  std::vector<ConstantPatch> patches;
  uint32_t kept_changes = 0;  // registers that changed with nothing proven to move them (kept)
  // Those registers: moved on where they moved alike over the last ticks.
  std::vector<SteadyRegister> steady;
  // A draw with no owner whose world moved with a car (car effects recorded
  // outside the car's own draw: glows, neons, projectors): that car, and
  // whether the same car did on the tick before too (only then used).
  uint32_t inferred_car = 0;
  bool inferred_confirmed = false;
};

// A tick frame as kept, with what the patches need of it.
struct Snapshot {
  uint64_t frame_serial = 0;
  std::shared_ptr<const subtick::TickListInfo> info;
  ListCamera camera;
  std::vector<KeptDraw> draws;
  std::vector<uint16_t> registers;
  std::vector<float> values;
  // Inline vertices, taken the first time each draw is drawn again.
  std::vector<std::vector<uint8_t>> inline_bytes;
  std::vector<uint8_t> inline_taken;
  std::vector<uint32_t> inline_stride;
};

// Each car's move from the kept frame's point to this frame's.
struct CarMove {
  uint32_t car = 0;
  Mat4 move;
  Mat4 from;  // the car's world at the kept frame's point
};

// A camera from the kept frame's point to this frame's.
struct CameraChange {
  bool valid = false;
  Mat4 view0_inverse;  // the kept frame's view, inverted
  Mat4 view0;          // the kept frame's view
  Mat4 view;           // at this frame's point
  Mat4 view_change;    // view0^-1 x view
  Mat4 vp0, vp;        // view-projections: kept, at this frame's point
};

// A sprite corner to find in kept inline vertices: its tick value (world, or
// projected) and where it goes.
struct CornerKey {
  float x = 0.0f;
  uint32_t sprite = 0, corner = 0;
};

// A register's kind as seen over the ticks: the camera's (moved by `form`)
// once it fit on two ticks, unless it was a car's in some draw or missed as
// often as it fit.
struct Learned {
  Form form = Form::kPoint;
  uint8_t ticks = 0;
  uint16_t misses = 0;
  bool ruled_out = false;
  uint64_t serial = 0, miss_serial = 0;
};

bool Usable(const Learned& l) {
  return !l.ruled_out && l.ticks >= 2 && 2u * l.misses <= l.ticks;
}

struct State {
  // The last three tick frames, and how each of the last two matches the one
  // before it: a screen-space value moves on only as it moved over both.
  Snapshot current, previous, older;
  std::vector<DrawPlan> plans, previous_plans;
  const KeptFrame* kept = nullptr;
  bool active = false;
  float amount = 0.0f;
  std::vector<CarMove> moves;
  CameraChange main, mirror;
  std::shared_ptr<const subtick::TickNotes> notes;
  // This frame's sprite corners, sorted by x: world values, and projected
  // by the kept frame's main view-projection.
  std::vector<CornerKey> world_corners, clip_corners;
  std::vector<std::array<float, 12>> corners_now;  // each sprite's corners at this frame's point
  // Constants seen moving with the camera (by side, shader and register),
  // moved the same way where no change proves it (LearnedConstants).
  std::unordered_map<uint64_t, Learned> learned;
  // Registers (by side, shader and register) a car or the camera ever
  // explained: never moved on as time-like values.
  std::unordered_set<uint64_t> explained;
  // Those a car explained (a light, projector or reflection a car carries):
  // moved with a car that fits them only loosely rather than kept.
  std::unordered_set<uint64_t> car_explained;
  // Those proven to move as part of a four-register matrix: never moved alone.
  std::unordered_set<uint64_t> matrices;
  // Those a car moved as a matrix's row or column (kVector, kVectorInverse):
  // four running are a matrix too.
  std::unordered_set<uint64_t> row_vectors;
  // --log_tick_replay: car-carried registers kept or held back, by key.
  struct KeptRegister {
    bool vertex = false;
    uint64_t shader = 0;
    uint16_t reg = 0;
    uint64_t kept = 0, pending = 0, near = 0;
    float best_share = INFINITY;  // the nearest car's miss over the change
  };
  std::unordered_map<uint64_t, KeptRegister> kept_registers;
  // A tick frame taken but not analyzed yet (done after its present).
  bool pending = false;
  KeptPatchCounts counts;
  KeptPatchCounts saved_counts;  // --tick_replay_self_test
  // --log_tick_replay's smoothness check: a frame between as drawn (its
  // constants after every step), once every few ticks, compared at the next
  // tick's analysis with the tick frames on both sides of it.
  struct BetweenCapture {
    uint64_t serial = 0;  // the kept frame it was drawn from (0 none)
    uint64_t seen = 0;    // the last kept frame asked about
    float amount = 0.0f;
    std::vector<float> values;    // laid out as the kept frame's
    std::vector<uint8_t> drawn;   // per draw
    std::vector<uint8_t> moves;   // per draw: KeptPatches_NoteBetween's `move`
    std::vector<uint8_t> behind;  // per register: matched to the tick before's light notes
    uint32_t ticks = 0;
  } capture;
  struct SmoothRegister {
    bool vertex = false;
    uint64_t shader = 0;
    uint16_t reg = 0;
    uint8_t how = 0;  // 1 held at the tick's value, 2 off the path, 3 off (tick before's light)
    uint8_t move = 0xFF;  // c0-c3: the worst sample's step C move (0xFF other registers)
    uint64_t count = 0;
    float worst = -1.0f;
    float share = 0.0f, expected = 0.0f;
    float tick[4] = {}, between[4] = {}, next[4] = {};
  };
  struct SmoothStats {
    uint64_t ticks = 0, checked = 0, smooth = 0, held = 0, off = 0, flashed = 0;
    uint64_t lights_checked = 0, lights_held = 0, lights_off = 0;
    // Held values that are a noted projector's row or ground plane: kept with
    // their map by design (the map is drawn again through the same matrix).
    uint64_t projectors_kept = 0;
    // c0-c3 by step C's move (passes_kept.cpp's KeptMove) and depth range: on the
    // path, held, off.
    uint64_t moves[16][3] = {};
    uint64_t own_range[3] = {};
    std::unordered_map<uint64_t, SmoothRegister> registers;
  } smooth;
  std::unordered_map<uint64_t, KeptRegister> saved_kept_registers;
};

State& S() {
  static State state;
  return state;
}

bool Near(float a, float b, float tolerance) {
  return std::abs(a - b) <= tolerance * std::max(1.0f, std::abs(b));
}

bool Near3(const float* a, const float* b, float tolerance = 1e-3f) {
  return Near(a[0], b[0], tolerance) && Near(a[1], b[1], tolerance) && Near(a[2], b[2], tolerance);
}

// v (xyz, w) times a row-vector matrix.
void Transform(const float* v, float w, const Mat4& m, float out[4]) {
  for (int c = 0; c < 4; c++) {
    out[c] = v[0] * m.m[c] + v[1] * m.m[4 + c] + v[2] * m.m[8 + c] + w * m.m[12 + c];
  }
}

float RelativeError(const Mat4& a, const float* b) {
  float worst = 0.0f;
  for (int i = 0; i < 16; i++) {
    worst = std::max(worst, std::abs(a.m[i] - b[i]) / std::max(1.0f, std::abs(b[i])));
  }
  return worst;
}

const float* Values(const Snapshot& s, uint32_t first) {
  return s.values.data() + 4 * size_t(first);
}

// A car's world at a point of its tick's blend.
bool CarWorld(const subtick::TickListInfo& info, uint32_t car, float amount, Mat4& out) {
  for (const subtick::TickCar& c : info.cars) {
    if (c.car == car) {
      subtick::TickTags_BlendPose(c.pose[0], c.pose[1], amount, out.m);
      return true;
    }
  }
  return false;
}

bool SameDraw(const KeptDraw& a, const KeptDraw& b) {
  return a.vertex_shader == b.vertex_shader && a.pixel_shader == b.pixel_shader &&
         a.owner == b.owner && a.index_count == b.index_count && a.type == b.type &&
         a.inline_vertices == b.inline_vertices && a.target == b.target &&
         a.textures == b.textures;
}

// c0-c3 without a perspective divide (a 2D or orthographic draw), as rows or
// as columns.
bool Orthographic(const float* m) {
  auto flat = [&](int a, int b, int c, int w) {
    const float scale = std::abs(m[w]);
    return scale > 1e-6f && std::abs(m[a]) <= 1e-5f * scale && std::abs(m[b]) <= 1e-5f * scale &&
           std::abs(m[c]) <= 1e-5f * scale;
  };
  return flat(3, 7, 11, 15) || flat(12, 13, 14, 15);
}

// A value moved on from the tick frame's `y` at t of a tick: only when it moved
// alike over the last two ticks (from x2 to x1 to y), so a value that starts,
// stops, turns, switches or blinks keeps the tick's value instead of
// overshooting and stepping back at the next tick (the flicker).
bool Steady(float x2, float x1, float y) {
  const float d0 = x1 - x2, d1 = y - x1;
  if (!std::isfinite(d0) || !std::isfinite(d1) || d0 == 0.0f || d1 == 0.0f ||
      (d0 > 0.0f) != (d1 > 0.0f)) {
    return false;
  }
  // A step over half the value is a switch, not motion.
  if (std::abs(d1) > 0.5f * std::max(1.0f, std::abs(y))) {
    return false;
  }
  return std::abs(d1 - d0) <= 0.5f * std::max(std::abs(d0), std::abs(d1));
}

bool SameRegisters(const Snapshot& a, uint32_t a_first, const Snapshot& b, uint32_t b_first,
                   uint32_t count) {
  return std::equal(a.registers.begin() + a_first, a.registers.begin() + a_first + count,
                    b.registers.begin() + b_first);
}

// Whether `predicted` explains the change of `n` floats from `last` to `now`.
// A change too small to tell from rounding proves nothing, and the miss must
// be small next to the change itself: a constant that only nearly fits
// (a color that drifted while the camera barely moved) is not taken for a
// light, which would move it by the camera every frame between ticks.
bool Explains(const float* last, const float* now, const float* predicted, int n) {
  float change = 0.0f, scale = 1.0f, miss = 0.0f;
  for (int i = 0; i < n; i++) {
    change = std::max(change, std::abs(now[i] - last[i]));
    scale = std::max(scale, std::abs(now[i]));
    miss = std::max(miss, std::abs(predicted[i] - now[i]));
  }
  if (!std::isfinite(miss) || !std::isfinite(change) || change <= 1e-4f * scale) {
    return false;
  }
  return miss <= std::min(1e-3f * scale, std::max(0.05f * change, 2e-6f * scale));
}

// How far `predicted` misses the change, as a share of the miss Explains
// allows (at most 1), or a negative value when it doesn't explain it.
float MissShare(const float* last, const float* now, const float* predicted, int n) {
  float change = 0.0f, scale = 1.0f, miss = 0.0f;
  for (int i = 0; i < n; i++) {
    change = std::max(change, std::abs(now[i] - last[i]));
    scale = std::max(scale, std::abs(now[i]));
    miss = std::max(miss, std::abs(predicted[i] - now[i]));
  }
  if (!std::isfinite(miss) || !std::isfinite(change) || change <= 1e-4f * scale) {
    return -1.0f;
  }
  const float allowed = std::min(1e-3f * scale, std::max(0.05f * change, 2e-6f * scale));
  return miss <= allowed ? miss / std::max(allowed, 1e-30f) : -1.0f;
}

// Steady, and the two steps within a tenth of each other: a time-like value
// moves by the same step every tick.
bool SteadyTight(const float* x2, const float* x1, const float* y) {
  bool moved = false;
  for (int i = 0; i < 4; i++) {
    if (x2[i] == x1[i] && x1[i] == y[i]) {
      continue;
    }
    const float d0 = x1[i] - x2[i], d1 = y[i] - x1[i];
    if (!Steady(x2[i], x1[i], y[i]) ||
        std::abs(d1 - d0) > 0.1f * std::max(std::abs(d0), std::abs(d1))) {
      return false;
    }
    moved = true;
  }
  return moved;
}

bool Changed(const float* last, const float* now, int n) {
  float change = 0.0f, scale = 1.0f;
  for (int i = 0; i < n; i++) {
    change = std::max(change, std::abs(now[i] - last[i]));
    scale = std::max(scale, std::abs(now[i]));
  }
  return change > 1e-4f * scale;
}

// A source's change X and what the forms need of it.
struct Change {
  Source source = Source::kCamera;
  uint32_t car = 0;
  Mat4 x, x_inverse, x_inverse_t, x_t;
  bool valid = false;
  // A car's origin where the change starts (kDirectionHeight's height).
  bool has_origin = false;
  float origin[3] = {};
};

Change MakeChange(Source source, uint32_t car, const Mat4& x, const Mat4* from = nullptr) {
  Change c;
  c.source = source;
  c.car = car;
  c.x = x;
  if (from) {
    c.has_origin = true;
    std::copy(from->m + 12, from->m + 15, c.origin);
  }
  c.x_t = tick_math::Transpose(x);
  if (tick_math::Invert(x, c.x_inverse)) {
    c.x_inverse_t = tick_math::Transpose(c.x_inverse);
    c.valid = true;
  }
  return c;
}

// One register moved by a form: out (4 floats) from v.
void ApplyVector(Form form, const Change& c, const float* v, float out[4]) {
  switch (form) {
    case Form::kPoint:
      Transform(v, 1.0f, c.x, out);
      out[3] = v[3];
      break;
    case Form::kDirection:
      Transform(v, 0.0f, c.x, out);
      out[3] = v[3];
      break;
    case Form::kDirectionHeight: {
      Transform(v, 0.0f, c.x, out);
      float moved[4];
      Transform(c.origin, 1.0f, c.x, moved);
      out[3] = v[3] + (c.has_origin ? moved[1] - c.origin[1] : 0.0f);
      break;
    }
    case Form::kVector:
      Transform(v, v[3], c.x, out);
      break;
    case Form::kVectorInverse:
      Transform(v, v[3], c.x_inverse_t, out);
      break;
    default:
      std::copy(v, v + 4, out);
      break;
  }
}

// Four registers moved by a kRows* form.
Mat4 ApplyRows(Form form, const Change& c, const float* v) {
  const Mat4 rows = tick_math::Load(v);
  return tick_math::Multiply(form == Form::kRowsInverse ? c.x_inverse : c.x_t, rows);
}

uint64_t LearnedKey(bool vertex, uint64_t shader, uint16_t reg) {
  return (shader * 0x9E3779B97F4A7C15ull + reg) ^ (vertex ? 0x5555555555555555ull : 0);
}

// The changes a draw's constants are tested against, in order of preference:
// its own car first, then the camera, the other cars, and the cars as the
// camera sees them.
struct Candidates {
  std::vector<Change> cars, main_cars_view, mirror_cars_view;
  Change main_camera, mirror_camera;
};

// Registers whose change no source explains, by kind: a slot given another
// light, a draw with no match in the last tick, or one whose registers
// changed. A register proven to be a camera-moved constant on two ticks and
// never seen changing otherwise is moved the same way in every draw of its
// shader, so no draw's lights stay a tick behind the camera while others
// follow it. Unless the last tick held the same value while the camera moved
// (not the camera's in this draw) or the slot is empty.
void LearnedConstants(State& s, bool main_moved, bool mirror_moved) {
  const Snapshot& now = s.current;
  const Snapshot& last = s.previous;
  if (s.learned.empty()) {
    return;
  }
  for (size_t i = 0; i < now.draws.size(); i++) {
    const KeptDraw& nd = now.draws[i];
    DrawPlan& plan = s.plans[i];
    const bool camera_view = nd.view == kKeptRaceView || nd.view == kKeptMenuView ||
                             nd.view == kKeptMirrorView;
    if (!nd.screen_target || !camera_view || plan.screen) {
      continue;
    }
    const uint16_t* vr = now.registers.data() + nd.vertex_first;
    const bool has_wvp =
        nd.vertex_count >= 4 && vr[0] == 0 && vr[1] == 1 && vr[2] == 2 && vr[3] == 3;
    const bool perspective = has_wvp && !Orthographic(Values(now, nd.vertex_first));
    if (plan.prev < 0) {
      s.counts.unmatched++;
      if (nd.owner == subtick::kOwnerNone && !perspective) {
        continue;  // maybe screen space: no way to tell without the last tick
      }
    }
    const KeptDraw* ld = plan.prev >= 0 ? &last.draws[size_t(plan.prev)] : nullptr;
    const bool moved = nd.view == kKeptMirrorView ? mirror_moved : main_moved;
    for (int side = 0; side < 2; side++) {
      const bool vertex = side == 0;
      const uint32_t first = vertex ? nd.vertex_first : nd.pixel_first;
      const uint32_t count = vertex ? nd.vertex_count : nd.pixel_count;
      const uint64_t shader = vertex ? nd.vertex_shader : nd.pixel_shader;
      const bool same_layout =
          ld && (vertex ? ld->vertex_count : ld->pixel_count) == count &&
          SameRegisters(now, first, last, vertex ? ld->vertex_first : ld->pixel_first, count);
      const float* nv = Values(now, first);
      for (uint32_t r = 0; r < count; r++) {
        const uint16_t reg = now.registers[first + r];
        if (vertex && ((has_wvp && r < 4) || (reg >= 100 && reg <= 103))) {
          continue;  // c0-c3 and the motion blur's last view-projection: moved elsewhere
        }
        auto it = s.learned.find(LearnedKey(vertex, shader, reg));
        if (it == s.learned.end() || !Usable(it->second)) {
          continue;
        }
        if (std::any_of(plan.patches.begin(), plan.patches.end(), [&](const ConstantPatch& p) {
              return p.vertex == vertex &&
                     (p.index == r || ((p.form == Form::kRowsInverse ||
                                        p.form == Form::kRowsTranspose) &&
                                       r >= p.index && r < p.index + 4));
            })) {
          continue;
        }
        const float* nx = nv + 4 * r;
        if (nx[0] == 0.0f && nx[1] == 0.0f && nx[2] == 0.0f) {
          continue;
        }
        if (same_layout && moved &&
            std::memcmp(nx, Values(last, (vertex ? ld->vertex_first : ld->pixel_first)) + 4 * r,
                        4 * sizeof(float)) == 0) {
          continue;
        }
        plan.patches.push_back({vertex, r, Source::kCamera, it->second.form, 0, true});
        if (plan.kept_changes > 0) {
          plan.kept_changes--;
        }
        std::erase_if(plan.steady, [&](const SteadyRegister& sr) {
          return sr.vertex == vertex && sr.index == r;
        });
      }
    }
  }
}

// The light slots a lit pixel shader takes: slot k's place at p8+k, falloff
// p16+k, beam p24+k, cone p32+k, colors p47+k and p55+k (the game's tables:
// PntLightPos, PntLightAtten, SpotLightDir, SpotLightCone, PntLightColor,
// PntLightSpecularColor). A slot moves as one light: its beam with its place,
// by the same source, or both kept. A slot that took another light since the
// last tick (its place jumped, or its falloff, cone or color changed by over
// 2%) keeps the tick's values whole: moved or blended across the switch, one
// light would slide or flash toward the other between ticks.
void SlotGroups(State& s) {
  const Snapshot& now = s.current;
  const Snapshot& last = s.previous;
  constexpr float kJump = 4.0f;  // further than any car goes in a tick
  for (size_t i = 0; i < now.draws.size() && i < s.plans.size(); i++) {
    const KeptDraw& nd = now.draws[i];
    DrawPlan& plan = s.plans[i];
    if (plan.screen || nd.pixel_count == 0 || plan.patches.empty()) {
      continue;
    }
    const uint16_t* regs = now.registers.data() + nd.pixel_first;
    auto index_of = [&](uint16_t reg) -> int {
      for (uint32_t r = 0; r < nd.pixel_count; r++) {
        if (regs[r] == reg) {
          return int(r);
        }
      }
      return -1;
    };
    const KeptDraw* ld =
        plan.prev >= 0 && size_t(plan.prev) < last.draws.size() ? &last.draws[size_t(plan.prev)]
                                                                : nullptr;
    const bool same_layout = ld && ld->pixel_count == nd.pixel_count &&
                             SameRegisters(now, nd.pixel_first, last, ld->pixel_first,
                                           nd.pixel_count);
    const float* nv = Values(now, nd.pixel_first);
    const float* lv = same_layout ? Values(last, ld->pixel_first) : nullptr;
    auto patch_at = [&](int r) {
      return std::find_if(plan.patches.begin(), plan.patches.end(), [&](const ConstantPatch& p) {
        return !p.vertex && p.index == uint32_t(r) && p.form != Form::kRowsInverse &&
               p.form != Form::kRowsTranspose;
      });
    };
    for (uint16_t k = 0; k < 8; k++) {
      const int place = index_of(uint16_t(8 + k));
      const int beam = index_of(uint16_t(24 + k));
      if (place < 0 || beam < 0 || index_of(uint16_t(47 + k)) < 0) {
        continue;  // not a lit shader's slot
      }
      bool switched = false;
      if (lv) {
        float jump = 0.0f;
        for (int c = 0; c < 3; c++) {
          jump = std::max(jump, std::abs(nv[4 * place + c] - lv[4 * place + c]));
        }
        switched = !(jump <= kJump);
        for (uint16_t reg : {uint16_t(16 + k), uint16_t(32 + k), uint16_t(47 + k),
                             uint16_t(55 + k)}) {
          const int r = index_of(reg);
          for (int c = 0; r >= 0 && c < 4 && !switched; c++) {
            const float a = lv[4 * r + c], b = nv[4 * r + c];
            switched = !(std::abs(a - b) <= 0.02f * std::max(1.0f, std::abs(b)));
          }
        }
      }
      auto place_patch = patch_at(place);
      if (switched) {
        if (place_patch != plan.patches.end() || patch_at(beam) != plan.patches.end()) {
          s.counts.slots_switched++;
        }
        std::erase_if(plan.patches, [&](const ConstantPatch& p) {
          return !p.vertex && (p.index == uint32_t(place) || p.index == uint32_t(beam));
        });
        continue;
      }
      auto beam_patch = patch_at(beam);
      if (place_patch == plan.patches.end()) {
        if (beam_patch != plan.patches.end()) {
          plan.patches.erase(beam_patch);  // its place stays: so does its beam
          s.counts.slots_joined++;
        }
        continue;
      }
      if (place_patch->form != Form::kPoint) {
        continue;  // not a place moved as a point: left as found
      }
      ConstantPatch joined = *place_patch;
      joined.index = uint32_t(beam);
      joined.form = Form::kDirection;
      if (beam_patch == plan.patches.end()) {
        plan.patches.push_back(joined);
        s.counts.slots_joined++;
      } else if (beam_patch->source != joined.source || beam_patch->car != joined.car ||
                 beam_patch->pending != joined.pending || beam_patch->form != Form::kDirection) {
        *beam_patch = joined;
        s.counts.slots_joined++;
      }
    }
  }
}

// A draw's identity as SameDraw tells it (`textures` false: all but its
// textures, for the second, looser pass).
uint64_t DrawKey(const KeptDraw& d, bool textures) {
  uint64_t h = 0xCBF29CE484222325ull;
  auto mix = [&](uint64_t v) { h = (h ^ v) * 0x100000001B3ull; };
  mix(d.vertex_shader);
  mix(d.pixel_shader);
  mix(d.owner);
  mix(d.index_count);
  mix(d.type);
  mix(d.inline_vertices);
  mix(d.target);
  mix(d.view);
  if (textures) {
    mix(d.textures);
  }
  return h;
}

// How far apart two draws' vertex constants are (infinite with other
// registers): picks the nearest when a run of equal draws changed length.
float ConstantDistance(const Snapshot& now, const KeptDraw& a, const Snapshot& last,
                       const KeptDraw& b) {
  if (a.vertex_count != b.vertex_count ||
      !SameRegisters(now, a.vertex_first, last, b.vertex_first, a.vertex_count)) {
    return INFINITY;
  }
  const float* x = Values(now, a.vertex_first);
  const float* y = Values(last, b.vertex_first);
  float d = 0.0f;
  for (uint32_t k = 0; k < 4 * a.vertex_count; k++) {
    d += std::abs(x[k] - y[k]) / std::max(1.0f, std::abs(y[k]));
  }
  return std::isfinite(d) ? d : INFINITY;
}

// Each draw of this tick frame paired with its draw in the last (-1: none).
// First by everything that names a draw (SameDraw), in order within each run
// of equal draws; where a run changed length, each takes the nearest by its
// constants among the next few. Then the rest loosely (the same shaders,
// owner, size, view and target; the textures may differ), each taken only
// when its world shows the same object: unmoved, or moved with its car.
std::vector<int> MatchDraws(State& s, const Snapshot& now, const Snapshot& last,
                            const Candidates& candidates, const Mat4* main_vp_inverse,
                            const Mat4* mirror_vp_inverse) {
  std::vector<int> pairs(now.draws.size(), -1);
  std::vector<uint8_t> used(last.draws.size(), 0);
  auto pair = [&](uint32_t i, uint32_t j) {
    pairs[i] = int(j);
    used[j] = 1;
  };
  std::unordered_map<uint64_t, std::vector<uint32_t>> runs_last, runs_now;
  std::vector<uint64_t> keys_now(now.draws.size());
  for (uint32_t j = 0; j < last.draws.size(); j++) {
    runs_last[DrawKey(last.draws[j], true)].push_back(j);
  }
  for (uint32_t i = 0; i < now.draws.size(); i++) {
    keys_now[i] = DrawKey(now.draws[i], true);
    runs_now[keys_now[i]].push_back(i);
  }
  for (const auto& [key, ni] : runs_now) {
    const auto it = runs_last.find(key);
    if (it == runs_last.end()) {
      continue;
    }
    const std::vector<uint32_t>& lj = it->second;
    if (ni.size() == lj.size()) {
      for (size_t k = 0; k < ni.size(); k++) {
        if (SameDraw(now.draws[ni[k]], last.draws[lj[k]])) {
          pair(ni[k], lj[k]);
        }
      }
      continue;
    }
    // A run that grew or shrank: the shorter side in order, each taking the
    // nearest of the longer side's next (difference + 1).
    const bool fewer_now = ni.size() < lj.size();
    const std::vector<uint32_t>& shorter = fewer_now ? ni : lj;
    const std::vector<uint32_t>& longer = fewer_now ? lj : ni;
    const size_t slack = longer.size() - shorter.size();
    size_t next = 0;
    for (size_t k = 0; k < shorter.size() && next < longer.size(); k++) {
      size_t best = next;
      float best_distance = INFINITY;
      // Up to k + slack: the rest of the shorter side still finds partners.
      for (size_t c = next; c < longer.size() && c <= k + slack; c++) {
        const uint32_t a = fewer_now ? shorter[k] : longer[c];
        const uint32_t b = fewer_now ? longer[c] : shorter[k];
        const float d = ConstantDistance(now, now.draws[a], last, last.draws[b]);
        if (d < best_distance) {
          best_distance = d;
          best = c;
        }
      }
      const uint32_t a = fewer_now ? shorter[k] : longer[best];
      const uint32_t b = fewer_now ? longer[best] : shorter[k];
      if (SameDraw(now.draws[a], last.draws[b])) {
        pair(a, b);
      }
      next = best + 1;
    }
  }

  // The second pass: only a world-space draw (c0-c3 a world times its view's
  // view-projection) whose world is the same object's.
  auto same_object = [&](const KeptDraw& a, const KeptDraw& b) {
    if (a.view != b.view || a.vertex_count != b.vertex_count || a.vertex_count < 4 ||
        !SameRegisters(now, a.vertex_first, last, b.vertex_first, a.vertex_count)) {
      return false;
    }
    const uint16_t* r = now.registers.data() + a.vertex_first;
    if (r[0] != 0 || r[1] != 1 || r[2] != 2 || r[3] != 3) {
      return false;
    }
    const float* an = Values(now, a.vertex_first);
    const float* bl = Values(last, b.vertex_first);
    const Mat4* inverse = a.view == kKeptMirrorView ? mirror_vp_inverse
                          : a.view == kKeptRaceView || a.view == kKeptMenuView
                              ? main_vp_inverse
                              : nullptr;
    if (!inverse) {
      // Another target (its own camera): the same object only unchanged.
      return RelativeError(tick_math::Load(bl), an) <= 1e-4f;
    }
    for (bool columns : {false, true}) {
      Mat4 ml = tick_math::Load(bl), mn = tick_math::Load(an);
      if (columns) {
        ml = tick_math::Transpose(ml);
        mn = tick_math::Transpose(mn);
      }
      const Mat4 wl = tick_math::Multiply(ml, inverse[0]);
      const Mat4 wn = tick_math::Multiply(mn, inverse[1]);
      auto affine = [](const Mat4& w) {
        for (int row = 0; row < 4; row++) {
          const float size = 1.0f + std::abs(w.m[4 * row]) + std::abs(w.m[4 * row + 1]) +
                             std::abs(w.m[4 * row + 2]);
          if (!std::isfinite(w.m[4 * row + 3]) ||
              std::abs(w.m[4 * row + 3] - (row == 3 ? 1.0f : 0.0f)) > 2e-3f * size) {
            return false;
          }
        }
        return true;
      };
      if (!affine(wl) || !affine(wn)) {
        continue;
      }
      if (RelativeError(wl, wn.m) <= 1e-3f) {
        return true;
      }
      if (subtick::IsCarOwner(a.owner)) {
        for (const Change& c : candidates.cars) {
          if (c.car != a.owner) {
            continue;
          }
          const Mat4 predicted = tick_math::Multiply(wl, c.x);
          const float share = MissShare(wl.m, wn.m, predicted.m, 16);
          if (share >= 0.0f && share <= 0.5f) {
            return true;
          }
        }
      }
    }
    return false;
  };
  std::unordered_map<uint64_t, std::vector<uint32_t>> loose;
  for (uint32_t j = 0; j < last.draws.size(); j++) {
    if (!used[j]) {
      loose[DrawKey(last.draws[j], false)].push_back(j);
    }
  }
  for (uint32_t i = 0; i < now.draws.size(); i++) {
    if (pairs[i] >= 0) {
      continue;
    }
    const auto it = loose.find(DrawKey(now.draws[i], false));
    if (it == loose.end()) {
      continue;
    }
    for (uint32_t j : it->second) {
      if (!used[j] && same_object(now.draws[i], last.draws[j])) {
        pair(i, j);
        s.counts.loose_matched++;
        break;
      }
    }
  }
  return pairs;
}

// A value that is a row or column of a projector the tick noted (the cars'
// ground shadows, the sun's) or one of their ground planes: the receivers keep
// it as the tick drew it with the map drawn again through it (by design).
bool NotedProjectorValue(const subtick::TickListInfo& info, const float* x) {
  auto same = [&](const float* a, int stride) {
    for (int k = 0; k < 4; k++) {
      if (std::abs(x[k] - a[k * stride]) > 1e-5f * std::max(1.0f, std::abs(a[k * stride]))) {
        return false;
      }
    }
    return true;
  };
  for (const auto& p : info.projectors) {
    for (int i = 0; i < 4; i++) {
      if (same(p.data() + 4 * i, 1) || same(p.data() + i, 4)) {
        return true;
      }
    }
  }
  for (const auto& plane : info.projector_planes) {
    if (same(plane.data(), 1)) {
      return true;
    }
  }
  return false;
}

// --log_tick_replay: the frame between captured from the last tick frame
// (s.previous) against it and this tick frame (s.current), register by
// register in the draws matched between them. A value moving with its
// source passes the frame between on the way from one tick frame to the
// next, at the frame's share of the way: (a - a0) / (1 + a1 - a0). One left
// at the tick's value (held) steps at the tick rate; one off that path (a
// tick late or early on frames between only, or a value only the frames
// between change) alternates every other frame: the strobe.
void SmoothCheck(State& s) {
  State::BetweenCapture& c = s.capture;
  const Snapshot& now = s.current;
  const Snapshot& last = s.previous;
  if (c.serial == 0 || c.serial != last.frame_serial || !now.info || !last.info ||
      c.drawn.size() != last.draws.size() || c.values.size() != last.values.size()) {
    return;
  }
  c.serial = 0;
  const float a0 = last.info->amount, a1 = now.info->amount;
  const float expected = SmoothExpectedShare(a0, c.amount, a1);
  State::SmoothStats& t = s.smooth;
  t.ticks++;
  for (size_t i = 0; i < now.draws.size() && i < s.plans.size(); i++) {
    const DrawPlan& plan = s.plans[i];
    if (plan.prev < 0 || plan.screen || !c.drawn[size_t(plan.prev)]) {
      continue;
    }
    const KeptDraw& nd = now.draws[i];
    const KeptDraw& ld = last.draws[size_t(plan.prev)];
    for (int side = 0; side < 2; side++) {
      const bool vertex = side == 0;
      const uint32_t count = vertex ? nd.vertex_count : nd.pixel_count;
      const uint32_t nfirst = vertex ? nd.vertex_first : nd.pixel_first;
      const uint32_t lfirst = vertex ? ld.vertex_first : ld.pixel_first;
      if (count != (vertex ? ld.vertex_count : ld.pixel_count) ||
          !SameRegisters(now, nfirst, last, lfirst, count)) {
        continue;
      }
      for (uint32_t r = 0; r < count; r++) {
        const float* x0 = Values(last, lfirst) + 4 * r;
        const float* x1 = Values(now, nfirst) + 4 * r;
        const float* xb = c.values.data() + 4 * size_t(lfirst + r);
        const SmoothVerdict verdict = SmoothCheckValue(x0, xb, x1, expected);
        if (verdict.how == SmoothHow::kUnchanged) {
          continue;
        }
        const uint16_t reg = now.registers[nfirst + r];
        const bool light = SmoothLightRegister(vertex, reg);
        const bool behind = c.behind[lfirst + r] != 0;
        // c0-c3: how step C moved it, for the counts by move.
        const uint8_t move =
            vertex && reg < 4 && size_t(plan.prev) < c.moves.size() ? c.moves[size_t(plan.prev)]
                                                                     : uint8_t(0xFF);
        auto tally = [&](int outcome) {
          if (move != 0xFF) {
            t.moves[move & 15][outcome]++;
            t.own_range[outcome] += ((move >> 4) & 3) == 1;
          }
        };
        if (verdict.how == SmoothHow::kOnPath) {
          tally(0);
          t.smooth++;
          t.checked++;
          t.lights_checked += light;
          continue;
        }
        // 1 held, 2 off (or changed only by the frame between).
        uint8_t how = verdict.how == SmoothHow::kHeld ? 1 : 2;
        const float share = verdict.share, error = verdict.error;
        t.flashed += verdict.how == SmoothHow::kFlashed;
        if (how == 2 && behind) {
          how = 3;
        }
        if (how == 1 && NotedProjectorValue(*last.info, x0)) {
          t.checked++;
          t.projectors_kept++;
          continue;
        }
        tally(how == 1 ? 1 : 2);
        t.checked++;
        t.lights_checked += light;
        (how == 1 ? t.held : t.off)++;
        if (light) {
          (how == 1 ? t.lights_held : t.lights_off)++;
        }
        const uint64_t shader = vertex ? nd.vertex_shader : nd.pixel_shader;
        const uint64_t key = (LearnedKey(vertex, shader, reg) * 31) ^ how;
        State::SmoothRegister& sr = t.registers[key];
        sr.vertex = vertex;
        sr.shader = shader;
        sr.reg = reg;
        sr.how = how;
        sr.move = move;
        sr.count++;
        if (error > sr.worst || !std::isfinite(error)) {
          sr.worst = std::isfinite(error) ? error : 1e9f;
          sr.share = share;
          sr.expected = expected;
          std::copy(x0, x0 + 4, sr.tick);
          std::copy(xb, xb + 4, sr.between);
          std::copy(x1, x1 + 4, sr.next);
        }
      }
    }
  }
}

// The last tick frame to this one: which draws match, which are screen-space,
// and how each changed constant moved (lights, projectors, reflection and
// light matrices, the eye), proven by its change matching a source's change.
void Analyze(State& s) {
  const Snapshot& now = s.current;
  const Snapshot& last = s.previous;
  s.plans.assign(now.draws.size(), {});
  if (!last.info || !now.info || last.draws.empty()) {
    return;
  }
  const subtick::TickListInfo& ni = *now.info;
  const subtick::TickListInfo& li = *last.info;
  // Only the tick right before: a change over more than one tick isn't a
  // tick's motion.
  if (ni.serial != li.serial + 1) {
    return;
  }
  // Nor across a camera cut or a camera change (another camera kind, the
  // debug camera, a new projection): nothing is proven or learned there, and
  // the draws are drawn as the tick drew them until the next tick.
  if (ni.camera_cut || ni.debug_camera != li.debug_camera || ni.in_race != li.in_race ||
      now.camera.valid != last.camera.valid || now.camera.cut_serial != last.camera.cut_serial ||
      (now.camera.valid &&
       RelativeError(tick_math::Load(last.camera.projection), now.camera.projection) > 1e-3f)) {
    s.counts.camera_changes++;
    return;
  }

  // The cameras between the two tick frames.
  struct Between {
    bool valid = false, moved = false, eyes = false;
    Mat4 vp_change;    // VP_last^-1 x VP_now
    Mat4 view_change;  // view_last^-1 x view_now
    Mat4 last_view_inverse, now_view;
    float eye_last[3] = {}, eye_now[3] = {};
  };
  auto between = [](const float* last_view, const float* last_vp, const float* now_view,
                    const float* now_vp, bool valid) {
    Between b;
    Mat4 last_vp_inverse;
    if (!valid || !tick_math::Invert(tick_math::Load(last_vp), last_vp_inverse) ||
        !tick_math::Invert(tick_math::Load(last_view), b.last_view_inverse)) {
      return b;
    }
    b.now_view = tick_math::Load(now_view);
    b.vp_change = tick_math::Multiply(last_vp_inverse, tick_math::Load(now_vp));
    b.view_change = tick_math::Multiply(b.last_view_inverse, b.now_view);
    b.moved = RelativeError(tick_math::Load(last_vp), now_vp) > 1e-5f;
    b.eyes = tick_math::Eye(tick_math::Load(last_view), b.eye_last) &&
             tick_math::Eye(b.now_view, b.eye_now);
    b.valid = true;
    return b;
  };
  const Between main = between(last.camera.view, last.camera.view_projection, now.camera.view,
                                now.camera.view_projection,
                                last.camera.valid && now.camera.valid);
  const Between mirror =
      between(last.camera.mirror_view, last.camera.mirror_view_projection, now.camera.mirror_view,
              now.camera.mirror_view_projection,
              last.camera.mirror_valid && now.camera.mirror_valid);

  // Each car's move between the two tick frames (each at its own point), and
  // as each camera sees it.
  Candidates candidates;
  // The tick before the last (its car poses), when it's the one right before.
  const subtick::TickListInfo* oi =
      s.older.info && s.older.info->serial + 1 == li.serial ? s.older.info.get() : nullptr;
  for (const subtick::TickCar& car : ni.cars) {
    Mat4 w_now, w_last, w_last_inverse;
    if (!CarWorld(li, car.car, li.amount, w_last) || !tick_math::Invert(w_last, w_last_inverse)) {
      continue;
    }
    subtick::TickTags_BlendPose(car.pose[0], car.pose[1], ni.amount, w_now.m);
    const Mat4 move = tick_math::Multiply(w_last_inverse, w_now);
    if (Change c = MakeChange(Source::kCar, car.car, move, &w_last); c.valid) {
      candidates.cars.push_back(c);
    }
    // Lights and projectors built from a car's transform at another point of
    // its blend: the tick's own pose (the blend's end), or a tick behind (the
    // last tick's move). Each still follows the car's move in frames between.
    Mat4 end_last, end_last_inverse, end_now;
    if (CarWorld(li, car.car, 1.0f, end_last) && tick_math::Invert(end_last, end_last_inverse)) {
      subtick::TickTags_BlendPose(car.pose[0], car.pose[1], 1.0f, end_now.m);
      if (Change c = MakeChange(Source::kCar, car.car,
                                tick_math::Multiply(end_last_inverse, end_now), &end_last);
          c.valid) {
        candidates.cars.push_back(c);
      }
    }
    Mat4 w_older, w_older_inverse;
    if (oi && CarWorld(*oi, car.car, oi->amount, w_older) &&
        tick_math::Invert(w_older, w_older_inverse)) {
      if (Change c =
              MakeChange(Source::kCar, car.car, tick_math::Multiply(w_older_inverse, w_last),
                         &w_older);
          c.valid) {
        candidates.cars.push_back(c);
      }
    }
    for (int m = 0; m < 2; m++) {
      const Between& b = m == 0 ? main : mirror;
      if (!b.valid) {
        continue;
      }
      const Mat4 through =
          tick_math::Multiply(tick_math::Multiply(b.last_view_inverse, move), b.now_view);
      if (Change c = MakeChange(Source::kCarView, car.car, through); c.valid) {
        (m == 0 ? candidates.main_cars_view : candidates.mirror_cars_view).push_back(c);
      }
    }
  }
  if (main.valid && main.moved) {
    candidates.main_camera = MakeChange(Source::kCamera, 0, main.view_change);
  }
  if (mirror.valid && mirror.moved) {
    candidates.mirror_camera = MakeChange(Source::kCamera, 0, mirror.view_change);
  }
  std::vector<const Change*> order;

  // A tick's results by the values tested (the same lights and matrices
  // reach many draws): {found, source index in `order`-independent terms}.
  struct Found {
    bool found = false;
    Source source = Source::kCamera;
    Form form = Form::kPoint;
    uint32_t car = 0;
    bool ambiguous = false;  // another car fit too
  };
  // Notes each car that fits; two different ones make the result ambiguous.
  struct Fits {
    uint32_t car = 0;
    bool two = false;
    void Add(const Change& c) {
      if (c.source == Source::kCamera) {
        return;
      }
      if (car == 0) {
        car = c.car;
      } else if (c.car != car) {
        two = true;
      }
    }
  };
  // The same lights and matrices reach many draws: results by the values
  // tested, the draw's owner and view.
  std::unordered_map<uint64_t, Found> tested;
  auto key_of = [](const float* lx, const float* nx, int n, uint64_t extra) {
    uint64_t h = 0xCBF29CE484222325ull ^ extra;
    for (int k = 0; k < n; k++) {
      uint32_t a, b;
      std::memcpy(&a, lx + k, 4);
      std::memcpy(&b, nx + k, 4);
      h = (h ^ a) * 0x100000001B3ull;
      h = (h ^ b) * 0x100000001B3ull;
    }
    return h;
  };
  // Whether a fit with `share` (of the allowed miss) replaces the best so far:
  // an earlier source (the draw's own car) keeps it unless a later one misses
  // by less than half as much; the camera has no such precedence over a car
  // (a chase camera moves almost as the car does, and a car's projector or
  // light moved by the camera drifts off the car between ticks).
  auto Better = [](const Found& best, float best_share, const Change& c, float share) {
    if (!best.found) {
      return true;
    }
    if (best.source == Source::kCamera && c.source != Source::kCamera) {
      return share < best_share;
    }
    return share < 0.5f * best_share;
  };
  static constexpr Form kVectorForms[] = {Form::kPoint, Form::kDirection, Form::kDirectionHeight,
                                          Form::kVector, Form::kVectorInverse};
  auto test_vector = [&](const float* lx, const float* nx, const Between& camera) -> Found {
    if (camera.eyes && Near3(lx, camera.eye_last) && Near3(nx, camera.eye_now) &&
        Changed(lx, nx, 3)) {
      return {true, Source::kCamera, Form::kEye, 0};
    }
    // The best fit of all sources (cars in a pack move almost alike); an
    // earlier source (the draw's own car, then the camera) keeps it unless a
    // later one misses by less than half as much.
    Found best;
    float best_share = 2.0f;
    Fits fits;
    for (const Change* c : order) {
      for (Form form : kVectorForms) {
        if (form == Form::kDirectionHeight && !c->has_origin) {
          continue;
        }
        float out[4];
        ApplyVector(form, *c, lx, out);
        const int n = form == Form::kPoint || form == Form::kDirection ? 3 : 4;
        const float share = MissShare(lx, nx, out, n);
        if (share >= 0.0f) {
          fits.Add(*c);
        }
        if (share >= 0.0f && Better(best, best_share, *c, share)) {
          best = {true, c->source, form, c->car};
          best_share = share;
        }
      }
    }
    best.ambiguous = fits.two;
    return best;
  };
  auto test_rows = [&](const float* lx, const float* nx) -> Found {
    if (!Changed(lx, nx, 16)) {
      return {};
    }
    Found best;
    float best_share = 2.0f;
    Fits fits;
    for (const Change* c : order) {
      for (Form form : {Form::kRowsInverse, Form::kRowsTranspose}) {
        const Mat4 out = ApplyRows(form, *c, lx);
        const float share = MissShare(lx, nx, out.m, 16);
        if (share >= 0.0f) {
          fits.Add(*c);
        }
        if (share >= 0.0f && Better(best, best_share, *c, share)) {
          best = {true, c->source, form, c->car};
          best_share = share;
        }
      }
    }
    best.ambiguous = fits.two;
    return best;
  };
  // A changed register no source explains within Explains' bound, that a car
  // carried in some draw of its shader before: the car whose move misses it
  // by under a third of its change (the draw's own car first; any other only
  // when no second car fits so loosely). A car's light built from the body's
  // sprung transform, or barely moving, misses the strict bound; kept, it
  // would sit at the tick's place while its car moves on (a tick behind every
  // frame between).
  auto near_fit = [&](const float* lx, const float* nx, uint32_t owner, float& nearest) -> Found {
    float change = 0.0f, scale = 1.0f;
    for (int i = 0; i < 4; i++) {
      change = std::max(change, std::abs(nx[i] - lx[i]));
      scale = std::max(scale, std::abs(nx[i]));
    }
    if (!std::isfinite(change) || change <= 1e-4f * scale) {
      return {};
    }
    Found best;
    float best_miss = INFINITY;
    uint32_t loose_car = 0;
    bool two = false;
    for (const Change* c : order) {
      if (c->source == Source::kCamera) {
        continue;
      }
      for (Form form : kVectorForms) {
        if (form == Form::kDirectionHeight && !c->has_origin) {
          continue;
        }
        float out[4];
        ApplyVector(form, *c, lx, out);
        const int n = form == Form::kPoint || form == Form::kDirection ? 3 : 4;
        float miss = 0.0f;
        for (int i = 0; i < n; i++) {
          miss = std::max(miss, std::abs(out[i] - nx[i]));
        }
        if (!std::isfinite(miss)) {
          continue;
        }
        nearest = std::min(nearest, miss / change);
        if (miss > change / 3.0f) {
          continue;
        }
        if (loose_car == 0) {
          loose_car = c->car;
        } else if (c->car != loose_car) {
          two = true;
        }
        if (miss < best_miss) {
          best_miss = miss;
          best = {true, c->source, form, c->car};
        }
      }
    }
    if (best.found && best.car != owner && two) {
      return {};  // cars driving alike: no telling whose
    }
    return best;
  };

  // Four registers a car carried as a matrix (a projector) that no source
  // explains within Explains' bound: the car whose move (as a matrix form)
  // misses it by under a third of its change, the draw's own car first; any
  // other only when no second car fits so loosely. A projector built from the
  // car with its own up (not the body's pitch and roll) misses the strict
  // bound; kept, its light would sit where the tick left it while the car
  // moves on.
  auto near_rows = [&](const float* lx, const float* nx, uint32_t owner) -> Found {
    float change = 0.0f;
    for (int i = 0; i < 16; i++) {
      change = std::max(change, std::abs(nx[i] - lx[i]));
    }
    if (!std::isfinite(change) || !Changed(lx, nx, 16)) {
      return {};
    }
    Found best;
    float best_miss = INFINITY;
    uint32_t loose_car = 0;
    bool two = false;
    for (const Change* c : order) {
      if (c->source == Source::kCamera) {
        continue;
      }
      for (Form form : {Form::kRowsInverse, Form::kRowsTranspose}) {
        const Mat4 out = ApplyRows(form, *c, lx);
        float miss = 0.0f;
        for (int i = 0; i < 16; i++) {
          miss = std::max(miss, std::abs(out.m[i] - nx[i]));
        }
        if (!std::isfinite(miss) || miss > change / 3.0f) {
          continue;
        }
        if (loose_car == 0) {
          loose_car = c->car;
        } else if (c->car != loose_car) {
          two = true;
        }
        if (miss < best_miss) {
          best_miss = miss;
          best = {true, c->source, form, c->car};
        }
      }
    }
    if (best.found && best.car != owner && two) {
      return {};
    }
    return best;
  };

  // A world matrix from c0-c3 (rows or columns) through a view-projection's
  // inverse, when it is one (last column 0, 0, 0, 1). With a camera's inverse
  // in double (`vp_inverse_d`), through the draw's own depth range
  // (tick_math::DepthRange), as frames between move it.
  auto world_of = [](const float* c, const Mat4& vp_inverse, bool columns, Mat4& out,
                     const Mat4d* vp_inverse_d = nullptr) {
    Mat4 m = tick_math::Load(c);
    if (columns) {
      m = tick_math::Transpose(m);
    }
    out = tick_math::Multiply(m, vp_inverse);
    for (int r = 0; r < 4; r++) {
      const float size =
          1.0f + std::abs(out.m[4 * r]) + std::abs(out.m[4 * r + 1]) + std::abs(out.m[4 * r + 2]);
      if (!std::isfinite(out.m[4 * r + 3]) ||
          std::abs(out.m[4 * r + 3] - (r == 3 ? 1.0f : 0.0f)) > 2e-3f * size) {
        return false;
      }
    }
    if (vp_inverse_d) {
      out = tick_math::WorldThroughDepthRange(m, out, *vp_inverse_d,
                                              tick_math::DepthRangeOf(m, *vp_inverse_d));
    }
    return true;
  };
  Mat4 main_vp_inverse[2], mirror_vp_inverse[2];  // last, now
  const bool main_vps =
      last.camera.valid && now.camera.valid &&
      tick_math::Invert(tick_math::Load(last.camera.view_projection), main_vp_inverse[0]) &&
      tick_math::Invert(tick_math::Load(now.camera.view_projection), main_vp_inverse[1]);
  const bool mirror_vps =
      last.camera.mirror_valid && now.camera.mirror_valid &&
      tick_math::Invert(tick_math::Load(last.camera.mirror_view_projection),
                        mirror_vp_inverse[0]) &&
      tick_math::Invert(tick_math::Load(now.camera.mirror_view_projection), mirror_vp_inverse[1]);
  Mat4d main_vp_inverse_d[2], mirror_vp_inverse_d[2];
  if (main_vps) {
    tick_math::Invert(tick_math::Load(last.camera.view_projection), main_vp_inverse_d[0]);
    tick_math::Invert(tick_math::Load(now.camera.view_projection), main_vp_inverse_d[1]);
  }
  if (mirror_vps) {
    tick_math::Invert(tick_math::Load(last.camera.mirror_view_projection), mirror_vp_inverse_d[0]);
    tick_math::Invert(tick_math::Load(now.camera.mirror_view_projection), mirror_vp_inverse_d[1]);
  }

  const std::vector<int> pairs =
      MatchDraws(s, now, last, candidates, main_vps ? main_vp_inverse : nullptr,
                 mirror_vps ? mirror_vp_inverse : nullptr);
  for (size_t i = 0; i < now.draws.size(); i++) {
    if (pairs[i] < 0) {
      continue;
    }
    const size_t j = size_t(pairs[i]);
    const KeptDraw& nd = now.draws[i];
    const KeptDraw& ld = last.draws[j];
    DrawPlan& plan = s.plans[i];
    plan.prev = int(j);
    const bool mirror_view = nd.view == kKeptMirrorView;
    const Between& camera = mirror_view ? mirror : main;
    const bool camera_view = nd.view == kKeptRaceView || nd.view == kKeptMenuView ||
                             nd.view == kKeptMirrorView;

    // A draw with no owner whose world (c0-c3 through its camera's
    // view-projection) moved with a car: a car's light, glow or projector
    // recorded outside the car's own draw. Taken once the same car did on two
    // ticks running.
    const uint16_t* wr = now.registers.data() + nd.vertex_first;
    if (nd.owner == subtick::kOwnerNone && nd.vertex_count >= 4 && wr[0] == 0 && wr[1] == 1 &&
        wr[2] == 2 && wr[3] == 3 && ld.vertex_count >= 4 &&
        SameRegisters(now, nd.vertex_first, last, ld.vertex_first, 4)) {
      const bool by_mirror = nd.view == kKeptMirrorView;
      const Mat4* inverse = by_mirror ? (mirror_vps ? mirror_vp_inverse : nullptr)
                                      : (main_vps ? main_vp_inverse : nullptr);
      const Mat4d* inverse_d = by_mirror ? mirror_vp_inverse_d : main_vp_inverse_d;
      Mat4 wl, wn;
      if (inverse) {
        for (bool columns : {false, true}) {
          if (!world_of(Values(last, ld.vertex_first), inverse[0], columns, wl, &inverse_d[0]) ||
              !world_of(Values(now, nd.vertex_first), inverse[1], columns, wn, &inverse_d[1])) {
            continue;
          }
          if (Changed(wl.m, wn.m, 16)) {
            float best_share = 2.0f;
            for (const Change& c : candidates.cars) {
              const Mat4 predicted = tick_math::Multiply(wl, c.x);
              const float share = MissShare(wl.m, wn.m, predicted.m, 16);
              if (share >= 0.0f && share < best_share) {
                best_share = share;
                plan.inferred_car = c.car;
              }
            }
            if (plan.inferred_car != 0) {
              const DrawPlan* before =
                  size_t(j) < s.previous_plans.size() ? &s.previous_plans[size_t(j)] : nullptr;
              plan.inferred_confirmed = before && before->inferred_car == plan.inferred_car;
            }
          }
          break;
        }
      }
    }
    const uint32_t owner = nd.owner != subtick::kOwnerNone ? nd.owner
                           : plan.inferred_confirmed    ? plan.inferred_car
                                                        : subtick::kOwnerNone;

    // Another target (a shadow map, a reflection, glow or blur): drawn as the
    // tick drew it, so what samples it (the shadow matrices in the draws that
    // receive the shadows) stays consistent with it.
    if (!nd.screen_target) {
      continue;
    }

    // Screen-space: nobody's (not a car's or the garage stage's), its c0-c3
    // (if any) without a perspective divide and not moved by the camera's
    // change. A 3D draw is the camera's, or drawn as the tick drew it.
    const uint16_t* vr = now.registers.data() + nd.vertex_first;
    const bool has_wvp =
        nd.vertex_count >= 4 && vr[0] == 0 && vr[1] == 1 && vr[2] == 2 && vr[3] == 3;
    if (nd.owner == subtick::kOwnerNone && nd.vertex_count == ld.vertex_count &&
        SameRegisters(now, nd.vertex_first, last, ld.vertex_first, nd.vertex_count)) {
      bool world = has_wvp && !Orthographic(Values(now, nd.vertex_first));
      if (has_wvp && !world && camera_view && camera.valid && camera.moved) {
        const float* nv = Values(now, nd.vertex_first);
        const Mat4 lv = tick_math::Load(Values(last, ld.vertex_first));
        const Mat4 rows = tick_math::Multiply(lv, camera.vp_change);
        const Mat4 columns =
            tick_math::Transpose(tick_math::Multiply(tick_math::Transpose(lv), camera.vp_change));
        world = std::min(RelativeError(rows, nv), RelativeError(columns, nv)) <= 1e-3f;
      }
      plan.screen = !world;
    }
    if (plan.screen) {
      continue;
    }

    // The changes to test, the draw's own car first.
    order.clear();
    const Change* own = nullptr;
    for (const Change& c : candidates.cars) {
      if (c.car == owner) {
        own = &c;
        order.push_back(&c);
      }
    }
    const Change& camera_change = mirror_view ? candidates.mirror_camera : candidates.main_camera;
    if (camera_view && camera_change.valid) {
      order.push_back(&camera_change);
    }
    for (const Change& c : candidates.cars) {
      if (c.car != owner) {
        order.push_back(&c);
      }
    }
    if (camera_view) {
      for (const Change& c : mirror_view ? candidates.mirror_cars_view
                                         : candidates.main_cars_view) {
        if (c.car == owner) {
          order.insert(order.end(), &c);
        }
      }
      for (const Change& c : mirror_view ? candidates.mirror_cars_view
                                         : candidates.main_cars_view) {
        if (c.car != owner) {
          order.push_back(&c);
        }
      }
    }
    const bool can_eye = camera_view && camera.valid;
    // The same draw on the tick before the last, and its plan.
    const DrawPlan* before_plan =
        size_t(j) < s.previous_plans.size() ? &s.previous_plans[size_t(j)] : nullptr;
    const KeptDraw* before_draw =
        before_plan && oi && before_plan->prev >= 0 && size_t(before_plan->prev) < s.older.draws.size()
            ? &s.older.draws[size_t(before_plan->prev)]
            : nullptr;
    // Another car's patch waits until that car proved it on the tick before too.
    auto other_car_pending = [&](const ConstantPatch& p) {
      if (p.source == Source::kCamera || p.car == owner) {
        return false;
      }
      return !before_plan ||
             std::none_of(before_plan->patches.begin(), before_plan->patches.end(),
                          [&](const ConstantPatch& q) {
                            return q.vertex == p.vertex && q.index == p.index &&
                                   q.source == p.source && q.car == p.car;
                          });
    };

    // Constants that changed between the two tick frames, vertex and pixel.
    for (int side = 0; side < 2; side++) {
      const bool vertex = side == 0;
      const uint32_t count = vertex ? nd.vertex_count : nd.pixel_count;
      const uint32_t nfirst = vertex ? nd.vertex_first : nd.pixel_first;
      const uint32_t lfirst = vertex ? ld.vertex_first : ld.pixel_first;
      if (count != (vertex ? ld.vertex_count : ld.pixel_count) ||
          !SameRegisters(now, nfirst, last, lfirst, count)) {
        continue;
      }
      const uint64_t shader = vertex ? nd.vertex_shader : nd.pixel_shader;
      const float* nv = Values(now, nfirst);
      const float* lv = Values(last, lfirst);
      const uint16_t* regs = now.registers.data() + nfirst;
      std::vector<uint8_t> done(count, 0);
      // A car's projector (or its ground plane) as the receiving draws take
      // it: kept as the tick drew it, as its pass is (the cars drawn through
      // it move instead), so what's sampled stays under the car.
      auto near_equal = [](const float* a, const float* b, int n) {
        for (int i = 0; i < n; i++) {
          if (std::abs(a[i] - b[i]) > 1e-5f * std::max(1.0f, std::abs(b[i]))) {
            return false;
          }
        }
        return true;
      };
      auto projector = [&](const float* v) {
        for (const auto& m : ni.projectors) {
          if (near_equal(v, m.data(), 16)) {
            return true;
          }
          const Mat4 t = tick_math::Transpose(tick_math::Load(m.data()));
          if (near_equal(v, t.m, 16)) {
            return true;
          }
        }
        return false;
      };
      // A headlights' projector: moved with the car whose light it is, the one
      // its map is drawn again with (move^-1 x P), never another car's fit.
      // 0 when it isn't one; columns: stored by columns.
      auto headlight = [&](const float* v, bool& columns) -> uint32_t {
        for (const auto& h : ni.headlights) {
          for (bool c : {false, true}) {
            const Mat4 m = c ? tick_math::Transpose(tick_math::Load(h.projector.data()))
                             : tick_math::Load(h.projector.data());
            if (near_equal(v, m.m, 16)) {
              columns = c;
              return subtick::TickTags_NearestCar(ni, h.light.data(), 4.0f);
            }
          }
        }
        return 0;
      };
      auto projector_plane = [&](const float* v) {
        for (const auto& p : ni.projector_planes) {
          if (near_equal(v, p.data(), 4)) {
            return true;
          }
        }
        return false;
      };
      auto skip = [&](uint32_t r) {
        return vertex && ((has_wvp && r < 4) || (regs[r] >= 100 && regs[r] <= 103));
      };
      // The draw's own world (matWorldVS: c0-c3 through its camera's or its
      // projector's view-projection): moved with c0-c3 where the frame between
      // moves c0-c3 (passes*.cpp), so neither tested nor kept here.
      std::vector<Mat4> own_inverses;
      const Mat4d* own_inverse_d = nullptr;  // the camera's, in double
      if (vertex && has_wvp) {
        const bool by_mirror = nd.view == kKeptMirrorView;
        if (camera_view && (by_mirror ? mirror_vps : main_vps)) {
          own_inverses.push_back(by_mirror ? mirror_vp_inverse[1] : main_vp_inverse[1]);
          own_inverse_d = by_mirror ? &mirror_vp_inverse_d[1] : &main_vp_inverse_d[1];
        } else if (!camera_view) {
          for (const auto& m : ni.projectors) {
            Mat4 inverse;
            if (tick_math::Invert(tick_math::Load(m.data()), inverse)) {
              own_inverses.push_back(inverse);
            }
          }
        }
      }
      auto own_world = [&](const float* group) {
        for (const Mat4& inverse : own_inverses) {
          for (bool columns : {false, true}) {
            Mat4 w;
            if (!world_of(nv, inverse, columns, w, own_inverse_d)) {
              continue;
            }
            const Mat4 g = columns ? tick_math::Transpose(w) : w;
            bool near = true;
            for (int i = 0; i < 16 && near; i++) {
              near = std::abs(group[i] - g.m[i]) <= 2e-3f * std::max(1.0f, std::abs(g.m[i]));
            }
            if (near) {
              return true;
            }
          }
        }
        return false;
      };
      // Four consecutive registers moved together as a matrix.
      for (uint32_t r = 0; r + 3 < count; r++) {
        if (skip(r) || skip(r + 3) || regs[r + 1] != regs[r] + 1 || regs[r + 2] != regs[r] + 2 ||
            regs[r + 3] != regs[r] + 3 ||
            std::memcmp(nv + 4 * r, lv + 4 * r, 16 * sizeof(float)) == 0) {
          continue;
        }
        if (vertex && projector(nv + 4 * r)) {
          s.counts.projector_kept++;
          std::fill(done.begin() + r, done.begin() + r + 4, 1);
          r += 3;
          continue;
        }
        if (own_world(nv + 4 * r)) {
          std::fill(done.begin() + r, done.begin() + r + 4, 1);
          r += 3;
          continue;
        }
        if (bool columns = false; vertex) {
          if (const uint32_t light_car = headlight(nv + 4 * r, columns); light_car != 0) {
            if (columns) {
              for (uint32_t k = 0; k < 4; k++) {
                plan.patches.push_back({vertex, r + k, Source::kCar, Form::kVectorInverse, light_car});
              }
            } else {
              plan.patches.push_back({vertex, r, Source::kCar, Form::kRowsInverse, light_car});
            }
            s.counts.headlight_moved++;
            std::fill(done.begin() + r, done.begin() + r + 4, 1);
            r += 3;
            continue;
          }
        }
        const uint64_t extra =
            (uint64_t(owner) << 3) | (mirror_view ? 4 : 0) | (can_eye ? 2 : 0) | 1;
        const uint64_t at = key_of(lv + 4 * r, nv + 4 * r, 16, extra);
        auto hit = tested.find(at);
        const Found f =
            hit != tested.end() ? hit->second : tested[at] = test_rows(lv + 4 * r, nv + 4 * r);
        if (f.found) {
          plan.patches.push_back({vertex, r, f.source, f.form, f.car});
          plan.patches.back().pending = f.ambiguous && other_car_pending(plan.patches.back());
          for (uint32_t k = 0; k < 4; k++) {
            s.explained.insert(LearnedKey(vertex, shader, regs[r + k]));
            s.matrices.insert(LearnedKey(vertex, shader, regs[r + k]));
            if (f.source != Source::kCamera) {
              s.car_explained.insert(LearnedKey(vertex, shader, regs[r + k]));
            }
          }
          std::fill(done.begin() + r, done.begin() + r + 4, 1);
          r += 3;
          continue;
        }
        // A matrix (proven as one before, or all four rows a car's before):
        // moved as a whole with a car that fits it loosely, or kept whole.
        // Its rows alone are never tested: a row moved without the others
        // would garble the projector (lights jumping between ticks).
        bool matrix = true, car_rows = true;
        for (uint32_t k = 0; k < 4; k++) {
          const uint64_t key = LearnedKey(vertex, shader, regs[r + k]);
          matrix = matrix && s.matrices.contains(key);
          car_rows = car_rows && (s.matrices.contains(key) || s.row_vectors.contains(key)) &&
                     s.car_explained.contains(key);
        }
        if (!matrix && !car_rows) {
          continue;
        }
        if (car_rows) {
          const Found nf = near_rows(lv + 4 * r, nv + 4 * r, owner);
          if (nf.found) {
            plan.patches.push_back({vertex, r, nf.source, nf.form, nf.car});
            plan.patches.back().near = true;
            for (uint32_t k = 0; k < 4; k++) {
              s.matrices.insert(LearnedKey(vertex, shader, regs[r + k]));
            }
            std::fill(done.begin() + r, done.begin() + r + 4, 1);
            r += 3;
            continue;
          }
        }
        if (matrix || car_rows) {
          plan.kept_changes++;
          s.counts.matrices_kept++;
          if (SBX_GET(log_tick_replay)) {
            for (uint32_t k = 0; k < 4; k++) {
              State::KeptRegister& kr = s.kept_registers[LearnedKey(vertex, shader, regs[r + k])];
              kr.vertex = vertex;
              kr.shader = shader;
              kr.reg = regs[r + k];
              kr.kept++;
            }
          }
          std::fill(done.begin() + r, done.begin() + r + 4, 1);
          r += 3;
        }
      }
      for (uint32_t r = 0; r < count; r++) {
        if (done[r] || skip(r)) {
          continue;
        }
        const float* nx = nv + 4 * r;
        const float* lx = lv + 4 * r;
        if (std::memcmp(nx, lx, 4 * sizeof(float)) == 0) {
          continue;
        }
        if (!vertex && projector_plane(nx)) {
          s.counts.projector_kept++;
          continue;
        }
        const uint64_t extra =
            (uint64_t(owner) << 3) | (mirror_view ? 4 : 0) | (can_eye ? 2 : 0) | 0;
        const uint64_t at = key_of(lx, nx, 4, extra);
        auto hit = tested.find(at);
        const Found f = hit != tested.end()
                            ? hit->second
                            : tested[at] = test_vector(lx, nx, can_eye ? camera : Between{});
        const uint64_t key = LearnedKey(vertex, shader, regs[r]);
        if (f.found) {
          plan.patches.push_back({vertex, r, f.source, f.form, f.car});
          plan.patches.back().pending = f.ambiguous && other_car_pending(plan.patches.back());
          s.explained.insert(key);
          if (f.source != Source::kCamera) {
            s.car_explained.insert(key);
            if (f.form == Form::kVector || f.form == Form::kVectorInverse) {
              s.row_vectors.insert(key);
            }
          }
          if (f.source == Source::kCamera && f.form != Form::kEye) {
            Learned& l = s.learned[key];
            if (l.ticks == 0) {
              l.form = f.form;
            }
            if (l.form != f.form) {
              l.ruled_out = true;
            } else if (l.serial != ni.serial) {
              l.serial = ni.serial;
              l.ticks += l.ticks < 255;
            }
          } else if (f.source == Source::kCar) {
            // A world-space constant carried by a car here: not the camera's.
            if (auto it = s.learned.find(key); it != s.learned.end()) {
              it->second.ruled_out = true;
            }
          }
          continue;
        }
        if (Changed(lx, nx, 4) && s.car_explained.contains(key)) {
          float nearest = INFINITY;
          const Found nf = near_fit(lx, nx, owner, nearest);
          if (nf.found) {
            plan.patches.push_back({vertex, r, nf.source, nf.form, nf.car});
            plan.patches.back().near = true;
            continue;
          }
          if (SBX_GET(log_tick_replay)) {
            State::KeptRegister& k = s.kept_registers[key];
            k.vertex = vertex;
            k.shader = shader;
            k.reg = regs[r];
            k.best_share = std::min(k.best_share, nearest);
          }
        }
        if (Changed(lx, nx, 4)) {
          plan.kept_changes++;
          if (auto it = s.kept_registers.find(key); it != s.kept_registers.end()) {
            it->second.kept++;
          }
          // Moved on only as a time-like value: never explained by a car or
          // the camera, and moving by the same step on several ticks running.
          if (before_draw && !s.explained.contains(key)) {
            const uint32_t ofirst = vertex ? before_draw->vertex_first : before_draw->pixel_first;
            if ((vertex ? before_draw->vertex_count : before_draw->pixel_count) == count &&
                SameRegisters(s.older, ofirst, now, nfirst, count) &&
                SteadyTight(Values(s.older, ofirst) + 4 * r, lx, nx)) {
              uint8_t streak = 1;
              for (const SteadyRegister& sr : before_plan->steady) {
                if (sr.vertex == vertex && sr.index == r) {
                  streak = uint8_t(std::min(255, sr.streak + 1));
                  break;
                }
              }
              plan.steady.push_back({vertex, r, streak});
            }
          }
          // A known kind that changed with no source here (a slot given
          // another light, or not the camera's after all): counted once a
          // tick; a kind that misses as often as it fits isn't used.
          if (auto it = s.learned.find(key); it != s.learned.end() &&
                                             it->second.miss_serial != ni.serial) {
            it->second.miss_serial = ni.serial;
            it->second.misses += it->second.misses < 65535;
          }
        }
      }
    }
  }
  LearnedConstants(s, main.moved, mirror.moved);
  SlotGroups(s);
  SmoothCheck(s);
}

void Take(State& s, const KeptFrame& kept, bool analyze) {
  if (s.pending) {
    Analyze(s);  // the tick before, if its present didn't come
    s.pending = false;
  }
  s.older = std::move(s.previous);
  s.previous_plans = std::move(s.plans);
  s.previous = std::move(s.current);
  Snapshot& now = s.current;
  now = {};
  now.frame_serial = kept.frame_serial;
  now.info = kept.info;
  now.camera = kept.camera;
  now.draws = kept.draws;
  now.registers = kept.registers;
  now.values = kept.values;
  now.inline_bytes.assign(kept.draws.size(), {});
  now.inline_taken.assign(kept.draws.size(), 0);
  now.inline_stride.assign(kept.draws.size(), 0);
  if (analyze) {
    Analyze(s);
  } else {
    s.pending = true;
  }
}

// a^-1 x b for two placements (views, worlds) as I + a^-1 x (b - a) in
// double: exactly I when b is a (the tick's own point), and its last column
// exactly (0, 0, 0, 1) where both are affine, so a point's w never moves.
Mat4 ChangeBetween(const Mat4& a, const Mat4& b) {
  Mat4d a_inverse;
  if (!tick_math::Invert(a, a_inverse)) {
    Mat4 inverse;
    return tick_math::Invert(a, inverse) ? tick_math::Multiply(inverse, b) : tick_math::IdentityPlus({});
  }
  if (std::memcmp(a.m, b.m, sizeof(a.m)) == 0) {
    return tick_math::IdentityPlus({});
  }
  Mat4 x = tick_math::IdentityPlus(tick_math::Multiply(
      a_inverse, tick_math::Subtract(tick_math::ToDouble(b), tick_math::ToDouble(a))));
  auto affine = [](const Mat4& m) {
    return m.m[3] == 0.0f && m.m[7] == 0.0f && m.m[11] == 0.0f && m.m[15] == 1.0f;
  };
  if (affine(a) && affine(b)) {
    x.m[3] = x.m[7] = x.m[11] = 0.0f;
    x.m[15] = 1.0f;
  }
  return x;
}

CameraChange ChangeTo(const subtick::TickCamera& ends, float drawn_amount, const float* drawn_view,
                      const float* drawn_projection, const float* drawn_vp, bool drawn_valid,
                      float amount) {
  CameraChange c;
  if (!ends.valid || !drawn_valid) {
    return c;
  }
  Mat4 projection;
  c.vp0 = tick_math::Load(drawn_vp);
  tick_math::BlendCameraFrom(ends, drawn_amount, tick_math::Load(drawn_view),
                             tick_math::Load(drawn_projection), amount, c.view, projection, c.vp,
                             &c.vp0);
  c.view0 = tick_math::Load(drawn_view);
  if (!tick_math::Invert(c.view0, c.view0_inverse)) {
    return c;
  }
  c.view_change = ChangeBetween(c.view0, c.view);
  c.valid = true;
  return c;
}

uint32_t LoadWord(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return std::endian::native == std::endian::little ? std::byteswap(v) : v;
}

void StoreWord(uint8_t* p, uint32_t v) {
  if (std::endian::native == std::endian::little) {
    v = std::byteswap(v);
  }
  std::memcpy(p, &v, 4);
}

float LoadFloat(const uint8_t* p) {
  return std::bit_cast<float>(LoadWord(p));
}

void StoreFloat(uint8_t* p, float v) {
  StoreWord(p, std::bit_cast<uint32_t>(v));
}

// A word that reads as an ordinary float (not a packed color or an integer).
bool PlainFloat(uint32_t word) {
  const float v = std::bit_cast<float>(word);
  return word == 0 || (std::isfinite(v) && std::abs(v) > 1e-6f && std::abs(v) < 1e7f);
}

// A screen-space draw's inline vertices moved on from the tick frame's as
// they moved over the last two ticks: only each vertex's first
// `position_words` words, and only where all ticks hold ordinary floats
// (texture coordinates and colors stay as the tick drew them: a glyph or
// color that switched isn't motion). All or nothing: if any position that
// moved didn't move steadily (a glyph swapped, a sprite resized or started
// moving), the draw keeps the tick's vertices, never half moved.
void ExtrapolateWords(const uint8_t* older, const uint8_t* from, const uint8_t* to, uint8_t* out,
                      uint32_t bytes, uint32_t stride, uint32_t position_words, float t) {
  if (stride < 4) {
    return;
  }
  bool any = false;
  for (int pass = 0; pass < 2; pass++) {
    for (uint32_t vertex = 0; vertex + stride <= bytes; vertex += stride) {
      for (uint32_t word = 0; word < position_words && 4 * word + 4 <= stride; word++) {
        const uint32_t at = vertex + 4 * word;
        const uint32_t a0 = LoadWord(older + at), a = LoadWord(from + at), b = LoadWord(to + at);
        if (a0 == a && a == b) {
          continue;
        }
        if (!PlainFloat(a0) || !PlainFloat(a) || !PlainFloat(b)) {
          if (pass == 0) {
            return;  // a position word that's not a float changed
          }
          continue;
        }
        const float x2 = std::bit_cast<float>(a0), x = std::bit_cast<float>(a),
                    y = std::bit_cast<float>(b);
        if (pass == 0) {
          if (a == b) {
            continue;  // stopped: stays
          }
          if (!Steady(x2, x, y)) {
            return;
          }
          any = true;
        } else if (a != b) {
          StoreFloat(out + at, y + (y - x) * t);
        }
      }
    }
    if (!any) {
      return;
    }
  }
}

// The sprites' corners at this frame's point, and lookups by their tick values.
void PrepareSprites(State& s) {
  s.world_corners.clear();
  s.clip_corners.clear();
  s.corners_now.clear();
  if (!s.notes) {
    return;
  }
  const auto& sprites = s.notes->sprites;
  s.corners_now.resize(sprites.size());
  // From the corners the tick frame drew (`recorded`), by the ends' change
  // from the tick's point: at the tick's point a frame between draws the
  // sprite where the tick did (a lerp of the ends at the tick's point misses
  // a corner carried round by a turning car a little, every other frame).
  const float a0 = s.kept && s.kept->info ? s.kept->info->amount : 0.0f;
  for (uint32_t n = 0; n < sprites.size(); n++) {
    const subtick::SpriteNote& note = sprites[n];
    for (int k = 0; k < 12; k++) {
      const float change = (note.ends[1][k] - note.ends[0][k]) * (s.amount - a0);
      s.corners_now[n][k] = note.recorded[k] + change;
    }
    for (uint32_t corner = 0; corner < 4; corner++) {
      const float* p = note.recorded.data() + 3 * corner;
      s.world_corners.push_back({p[0], n, corner});
      if (s.main.valid) {
        float clip[4];
        Transform(p, 1.0f, s.main.vp0, clip);
        s.clip_corners.push_back({clip[0], n, corner});
      }
    }
  }
  auto by_x = [](const CornerKey& a, const CornerKey& b) { return a.x < b.x; };
  std::sort(s.world_corners.begin(), s.world_corners.end(), by_x);
  std::sort(s.clip_corners.begin(), s.clip_corners.end(), by_x);
}

// Inline vertices holding a sprite's tick corners, moved to this frame's
// point: world-space (x, y, z) or projected (x, y, z, w by the main camera).
// Each vertex moves by its corner's change (the corner now less as noted,
// projected or not), not to the corner's value: a vertex matches its corner
// only within rounding, and set to the noted value it moved at the tick's
// own point (the self-test's rare inline difference).
bool MoveSprites(State& s, KeptConstants& c) {
  if (s.world_corners.empty() || !c.inline_vertices || c.inline_stride < 12) {
    return false;
  }
  bool moved = false;
  const uint32_t count = c.inline_bytes / c.inline_stride;
  for (uint32_t v = 0; v < count; v++) {
    uint8_t* at = c.inline_vertices + size_t(v) * c.inline_stride;
    const float position[3] = {LoadFloat(at), LoadFloat(at + 4), LoadFloat(at + 8)};
    if (!std::isfinite(position[0])) {
      continue;
    }
    const float tolerance = 1e-4f * std::max(1.0f, std::abs(position[0]));
    auto search = [&](const std::vector<CornerKey>& keys, auto&& matches) -> const CornerKey* {
      auto it = std::lower_bound(keys.begin(), keys.end(), position[0] - tolerance,
                                 [](const CornerKey& k, float x) { return k.x < x; });
      for (; it != keys.end() && it->x <= position[0] + tolerance; ++it) {
        if (matches(*it)) {
          return &*it;
        }
      }
      return nullptr;
    };
    const CornerKey* world = search(s.world_corners, [&](const CornerKey& k) {
      return Near3(position, s.notes->sprites[k.sprite].recorded.data() + 3 * k.corner, 1e-4f);
    });
    if (world) {
      const float* to = s.corners_now[world->sprite].data() + 3 * world->corner;
      const float* from = s.notes->sprites[world->sprite].recorded.data() + 3 * world->corner;
      for (int k = 0; k < 3; k++) {
        if (to[k] != from[k]) {
          StoreFloat(at + 4 * k, position[k] + (to[k] - from[k]));
        }
      }
      moved = true;
      continue;
    }
    if (c.inline_stride < 16 || !s.main.valid) {
      continue;
    }
    const float w = LoadFloat(at + 12);
    const CornerKey* clip = search(s.clip_corners, [&](const CornerKey& k) {
      float projected[4];
      Transform(s.notes->sprites[k.sprite].recorded.data() + 3 * k.corner, 1.0f, s.main.vp0,
                projected);
      return Near3(position, projected, 1e-4f) && Near(w, projected[3], 1e-4f);
    });
    if (clip) {
      float projected[4], projected0[4];
      Transform(s.corners_now[clip->sprite].data() + 3 * clip->corner, 1.0f, s.main.vp, projected);
      Transform(s.notes->sprites[clip->sprite].recorded.data() + 3 * clip->corner, 1.0f,
                s.main.vp0, projected0);
      for (int k = 0; k < 4; k++) {
        if (projected[k] != projected0[k]) {
          StoreFloat(at + 4 * k, LoadFloat(at + 4 * k) + (projected[k] - projected0[k]));
        }
      }
      moved = true;
    }
  }
  return moved;
}

}  // namespace

void KeptPatches_BeginFrame(const KeptFrame& kept, float amount) {
  State& s = S();
  s.active = false;
  s.kept = nullptr;
  if (subtick::TickReplay_Mode() == subtick::TickReplayMode::kOff || !kept.valid || !kept.info) {
    return;
  }
  if (kept.frame_serial != s.current.frame_serial || s.current.draws.size() != kept.draws.size()) {
    Take(s, kept, true);
    s.notes = subtick::TickNotes_Find(kept.info->serial);
  }
  if (s.pending) {
    Analyze(s);
    s.pending = false;
  }
  s.kept = &kept;
  s.amount = amount;
  const subtick::TickListInfo& info = *kept.info;
  s.main = ChangeTo(info.main, info.amount, kept.camera.view, kept.camera.projection,
                    kept.camera.view_projection, kept.camera.valid, amount);
  s.mirror = ChangeTo(info.mirror, info.amount, kept.camera.mirror_view,
                      kept.camera.mirror_projection, kept.camera.mirror_view_projection,
                      kept.camera.mirror_valid, amount);
  s.moves.clear();
  for (const subtick::TickCar& car : info.cars) {
    Mat4 w0, wa, w0_inverse;
    subtick::TickTags_BlendPose(car.pose[0], car.pose[1], info.amount, w0.m);
    subtick::TickTags_BlendPose(car.pose[0], car.pose[1], amount, wa.m);
    if (tick_math::Invert(w0, w0_inverse)) {
      s.moves.push_back({car.car, ChangeBetween(w0, wa), w0});
    }
  }
  PrepareSprites(s);
  s.active = true;
}

// Changed constants nothing proved to move (time-based: a scrolling texture,
// water, a fade): moved on from the tick frame at t of a tick only where all
// four components moved by the same step on the last three ticks running
// (or not at all), and never for a register a car or the camera explained
// anywhere (a light or projector that missed this tick isn't time-like). A
// value that starts, stops, switches or blinks keeps the tick's.
static void MoveSteady(State& s, const KeptDraw& draw, const DrawPlan& plan, KeptConstants& c,
                float amount) {
  if (plan.steady.empty() || plan.prev < 0 || !SBX_GET(tick_replay_move_constants)) {
    return;
  }
  const Snapshot& now = s.current;
  const Snapshot& last = s.previous;
  const Snapshot& older = s.older;
  const size_t p = size_t(plan.prev);
  const int before = p < s.previous_plans.size() ? s.previous_plans[p].prev : -1;
  if (before < 0 || size_t(before) >= older.draws.size() || p >= last.draws.size()) {
    return;
  }
  const KeptDraw& ld = last.draws[p];
  const KeptDraw& od = older.draws[size_t(before)];
  const float t = std::clamp(amount - (now.info ? now.info->amount : 0.0f), 0.0f, 1.0f);
  for (const SteadyRegister& sr : plan.steady) {
    const bool vertex = sr.vertex;
    const uint32_t r = sr.index;
    if (sr.streak < 3 ||
        s.explained.contains(LearnedKey(vertex, vertex ? draw.vertex_shader : draw.pixel_shader,
                                        (vertex ? now.registers[draw.vertex_first + r]
                                                : now.registers[draw.pixel_first + r])))) {
      continue;
    }
    const uint32_t count = vertex ? draw.vertex_count : draw.pixel_count;
    const uint32_t first = vertex ? draw.vertex_first : draw.pixel_first;
    const uint32_t ofirst = vertex ? od.vertex_first : od.pixel_first;
    float* out = vertex ? c.vertex : c.pixel;
    if (!out || r >= count || (vertex ? od.vertex_count : od.pixel_count) != count ||
        !SameRegisters(older, ofirst, now, first, count)) {
      continue;
    }
    const float* x2 = Values(older, ofirst) + 4 * r;
    const float* x1 = Values(last, vertex ? ld.vertex_first : ld.pixel_first) + 4 * r;
    const float* y = Values(now, first) + 4 * r;
    float* o = out + 4 * r;
    if (std::memcmp(o, y, 4 * sizeof(float)) != 0) {
      continue;  // moved by another patch already
    }
    bool steady = true;
    for (int i = 0; i < 4 && steady; i++) {
      steady = (x2[i] == x1[i] && x1[i] == y[i]) || Steady(x2[i], x1[i], y[i]);
    }
    if (!steady) {
      continue;
    }
    for (int i = 0; i < 4; i++) {
      o[i] = y[i] + (y[i] - x1[i]) * t;
    }
    s.counts.steady++;
  }
}

void KeptPatches_Apply(const KeptDraw& draw, KeptConstants& c, float amount) {
  State& s = S();
  if (!s.active || !s.kept || s.kept->draws.empty()) {
    return;
  }
  const ptrdiff_t index = &draw - s.kept->draws.data();
  if (index < 0 || size_t(index) >= s.current.draws.size() || index >= ptrdiff_t(s.plans.size())) {
    return;
  }
  Snapshot& now = s.current;
  const DrawPlan& plan = s.plans[size_t(index)];

  // The tick frame's inline vertices, taken as first drawn again (before any
  // change), for the next tick's blend.
  if (c.inline_vertices && !now.inline_taken[size_t(index)]) {
    now.inline_taken[size_t(index)] = 1;
    now.inline_bytes[size_t(index)].assign(c.inline_vertices, c.inline_vertices + c.inline_bytes);
    now.inline_stride[size_t(index)] = c.inline_stride;
  }

  // Screen-space: moved on from the tick frame as it moved over the last two
  // ticks, at the frame's time since the tick frame (the tick frame itself
  // shows the tick's values, so blending back toward the last tick would step
  // backward every frame between ticks). A value that didn't move steadily
  // keeps the tick's; a draw whose structure changed (its registers, inline
  // vertex size or stride) is drawn as the tick drew it.
  if (plan.screen && plan.prev >= 0) {
    const Snapshot& last = s.previous;
    const KeptDraw& ld = last.draws[size_t(plan.prev)];
    const size_t p = size_t(plan.prev);
    const int before = p < s.previous_plans.size() ? s.previous_plans[p].prev : -1;
    if (before < 0 || size_t(before) >= s.older.draws.size()) {
      s.counts.screen_no_history++;
      return;  // no tick before the last to tell motion from a switch
    }
    s.counts.screen_moved++;
    const Snapshot& older = s.older;
    const KeptDraw& od = older.draws[size_t(before)];
    const float t = std::clamp(amount - (now.info ? now.info->amount : 0.0f), 0.0f, 1.0f);
    auto extrapolate = [&](float* out, const float* x2, const float* x1, const float* y,
                           uint32_t count) {
      if (!out) {
        return;
      }
      for (uint32_t r = 0; r < 4 * count; r++) {
        out[r] = Steady(x2[r], x1[r], y[r]) ? y[r] + (y[r] - x1[r]) * t : y[r];
      }
    };
    if (od.vertex_count == draw.vertex_count &&
        SameRegisters(older, od.vertex_first, now, draw.vertex_first, draw.vertex_count)) {
      extrapolate(c.vertex, Values(older, od.vertex_first), Values(last, ld.vertex_first),
                  Values(now, draw.vertex_first), draw.vertex_count);
    }
    if (od.pixel_count == draw.pixel_count && ld.pixel_count == draw.pixel_count &&
        SameRegisters(older, od.pixel_first, now, draw.pixel_first, draw.pixel_count) &&
        SameRegisters(last, ld.pixel_first, now, draw.pixel_first, draw.pixel_count)) {
      extrapolate(c.pixel, Values(older, od.pixel_first), Values(last, ld.pixel_first),
                  Values(now, draw.pixel_first), draw.pixel_count);
    }
    const size_t b = size_t(before);
    if (c.inline_vertices && p < last.inline_taken.size() && last.inline_taken[p] &&
        b < older.inline_taken.size() && older.inline_taken[b] &&
        last.inline_bytes[p].size() == c.inline_bytes && last.inline_stride[p] == c.inline_stride &&
        older.inline_bytes[b].size() == c.inline_bytes &&
        older.inline_stride[b] == c.inline_stride) {
      ExtrapolateWords(older.inline_bytes[b].data(), last.inline_bytes[p].data(),
                       now.inline_bytes[size_t(index)].data(), c.inline_vertices, c.inline_bytes,
                       c.inline_stride, 4, t);
    }
    return;
  }

  // World-space sprites in inline vertices.
  if (draw.inline_vertices) {
    s.counts.sprite_corners += MoveSprites(s, c);
  }

  // Constants proven to move with a source between ticks: lights,
  // projectors, reflection and light matrices, the eye.
  s.counts.kept_changes += plan.kept_changes;
  MoveSteady(s, draw, plan, c, amount);
  if (plan.patches.empty() || !SBX_GET(tick_replay_move_constants)) {
    return;
  }
  const CameraChange& camera = draw.view == kKeptMirrorView ? s.mirror : s.main;
  float eye[3] = {}, eye0[3] = {};
  const bool eye_valid =
      camera.valid && tick_math::Eye(camera.view, eye) && tick_math::Eye(camera.view0, eye0);
  const uint32_t owner = draw.owner != subtick::kOwnerNone ? draw.owner
                         : plan.inferred_confirmed      ? plan.inferred_car
                                                        : subtick::kOwnerNone;
  for (const ConstantPatch& patch : plan.patches) {
    if (patch.pending) {
      s.counts.pending++;
      if (SBX_GET(log_tick_replay)) {
        const uint32_t first = patch.vertex ? draw.vertex_first : draw.pixel_first;
        State::KeptRegister& k = s.kept_registers[LearnedKey(
            patch.vertex, patch.vertex ? draw.vertex_shader : draw.pixel_shader,
            now.registers[first + patch.index])];
        k.vertex = patch.vertex;
        k.shader = patch.vertex ? draw.vertex_shader : draw.pixel_shader;
        k.reg = now.registers[first + patch.index];
        k.pending++;
      }
      continue;
    }
    const bool rows = patch.form == Form::kRowsInverse || patch.form == Form::kRowsTranspose;
    const uint32_t count = patch.vertex ? draw.vertex_count : draw.pixel_count;
    float* values = patch.vertex ? c.vertex : c.pixel;
    if (!values || patch.index + (rows ? 4 : 1) > count) {
      continue;
    }
    const float* kept_values =
        Values(now, patch.vertex ? draw.vertex_first : draw.pixel_first) + 4 * patch.index;
    float* out = values + 4 * patch.index;
    // A vertex constant the camera and world patches already moved stays theirs.
    if (patch.vertex &&
        std::memcmp(out, kept_values, (rows ? 16 : 4) * sizeof(float)) != 0) {
      continue;
    }
    if (patch.form == Form::kEye) {
      if (!eye_valid) {
        continue;
      }
      // The register's own eye moved by the eye's move: unchanged at the
      // tick's point.
      for (int k = 0; k < 3; k++) {
        out[k] = kept_values[k] + (eye[k] - eye0[k]);
      }
      s.counts.eyes++;
      continue;
    }
    const Mat4* move = nullptr;
    const Mat4* from = nullptr;
    for (const CarMove& m : s.moves) {
      if (m.car == patch.car) {
        move = &m.move;
        from = &m.from;
        break;
      }
    }
    Mat4 x;
    switch (patch.source) {
      case Source::kCamera:
        if (!camera.valid) {
          continue;
        }
        x = camera.view_change;
        break;
      case Source::kCar:
        if (!move) {
          continue;
        }
        x = *move;
        break;
      case Source::kCarView:
        if (!move || !camera.valid) {
          continue;
        }
        // view0^-1 x move x view, as a difference from view0: I at the tick's point.
        x = ChangeBetween(camera.view0, tick_math::Multiply(*move, camera.view));
        break;
    }
    const Change change =
        MakeChange(patch.source, patch.car, x, patch.source == Source::kCar ? from : nullptr);
    if (!change.valid) {
      continue;
    }
    if (rows) {
      const Mat4 moved = ApplyRows(patch.form, change, kept_values);
      std::copy(moved.m, moved.m + 16, out);
      s.counts.matrices++;
    } else {
      ApplyVector(patch.form, change, kept_values, out);
    }
    if (patch.near) {
      s.counts.near_fit++;
    }
    if (patch.learned) {
      s.counts.learned++;
    } else if (patch.source == Source::kCamera) {
      s.counts.by_camera++;
    } else if (patch.source == Source::kCar) {
      (patch.car == owner ? s.counts.by_own_car : s.counts.by_other_car)++;
    } else {
      s.counts.by_car_view++;
    }
  }
}

void KeptPatches_OnTickKept(const KeptFrame& kept) {
  State& s = S();
  if (subtick::TickReplay_Mode() == subtick::TickReplayMode::kOff || !kept.valid || !kept.info) {
    return;
  }
  if (kept.frame_serial != s.current.frame_serial || s.current.draws.size() != kept.draws.size()) {
    Take(s, kept, false);
    s.notes = subtick::TickNotes_Find(kept.info->serial);
  }
}

void KeptPatches_AnalyzeTick() {
  State& s = S();
  if (s.pending) {
    Analyze(s);
    s.pending = false;
  }
}

uint32_t KeptPatches_InferredOwner(const KeptDraw& draw) {
  State& s = S();
  if (!s.active || !s.kept || s.kept->draws.empty() || !SBX_GET(tick_replay_move_constants)) {
    return subtick::kOwnerNone;
  }
  const ptrdiff_t index = &draw - s.kept->draws.data();
  if (index < 0 || size_t(index) >= s.plans.size()) {
    return subtick::kOwnerNone;
  }
  const DrawPlan& plan = s.plans[size_t(index)];
  if (!plan.inferred_confirmed) {
    return subtick::kOwnerNone;
  }
  s.counts.inferred++;
  return plan.inferred_car;
}

KeptPatchCounts KeptPatches_TakeCounts() {
  State& s = S();
  const KeptPatchCounts counts = s.counts;
  s.counts = {};
  return counts;
}

void KeptPatches_NoteSet(const KeptDraw& draw, bool vertex, uint32_t index) {
  State& s = S();
  if (s.kept_registers.empty()) {
    return;
  }
  const uint32_t first = vertex ? draw.vertex_first : draw.pixel_first;
  if (first + index >= s.current.registers.size()) {
    return;
  }
  s.kept_registers.erase(LearnedKey(vertex, vertex ? draw.vertex_shader : draw.pixel_shader,
                                    s.current.registers[first + index]));
}

void KeptPatches_SaveCounts() {
  State& s = S();
  s.saved_counts = s.counts;
  s.saved_kept_registers = s.kept_registers;
}

void KeptPatches_RestoreCounts() {
  State& s = S();
  s.counts = s.saved_counts;
  s.kept_registers = std::move(s.saved_kept_registers);
  s.saved_kept_registers.clear();
}

bool KeptPatches_CaptureBetween(const KeptFrame& kept, float amount) {
  State& s = S();
  State::BetweenCapture& c = s.capture;
  if (!SBX_GET(log_tick_replay) || !kept.valid || !kept.info || c.seen == kept.frame_serial ||
      kept.frame_serial != s.current.frame_serial) {
    return false;
  }
  // Once every four ticks: the first frame between of that tick.
  c.seen = kept.frame_serial;
  if (c.ticks++ % 4 != 0) {
    return false;
  }
  c.serial = kept.frame_serial;
  c.amount = amount;
  c.values.assign(kept.values.size(), 0.0f);
  c.drawn.assign(kept.draws.size(), 0);
  c.moves.assign(kept.draws.size(), 0);
  c.behind.assign(kept.registers.size(), 0);
  return true;
}

void KeptPatches_NoteBetween(const KeptDraw& draw, const float* vertex, const float* pixel,
                             const std::vector<uint32_t>& behind, uint8_t move) {
  State& s = S();
  State::BetweenCapture& c = s.capture;
  if (!s.kept || c.serial != s.kept->frame_serial || c.drawn.size() != s.kept->draws.size()) {
    return;
  }
  const ptrdiff_t index = &draw - s.kept->draws.data();
  if (index < 0 || size_t(index) >= c.drawn.size() ||
      4 * size_t(draw.vertex_first + draw.vertex_count) > c.values.size() ||
      4 * size_t(draw.pixel_first + draw.pixel_count) > c.values.size()) {
    return;
  }
  c.drawn[size_t(index)] = 1;
  if (size_t(index) < c.moves.size()) {
    c.moves[size_t(index)] = move;
  }
  std::copy(vertex, vertex + 4 * size_t(draw.vertex_count),
            c.values.begin() + 4 * size_t(draw.vertex_first));
  std::copy(pixel, pixel + 4 * size_t(draw.pixel_count),
            c.values.begin() + 4 * size_t(draw.pixel_first));
  for (uint32_t hit : behind) {
    const bool pixel_side = (hit >> 31) != 0;
    const uint32_t r = hit & 0x7FFFFFFFu;
    const size_t at = size_t(pixel_side ? draw.pixel_first : draw.vertex_first) + r;
    if (at < c.behind.size()) {
      c.behind[at] = 1;
    }
  }
}

void KeptPatches_LogKept() {
  State& s = S();
  if (State::SmoothStats& t = s.smooth; t.ticks > 0) {
    std::vector<const State::SmoothRegister*> worst;
    for (const auto& [key, r] : t.registers) {
      worst.push_back(&r);
    }
    std::sort(worst.begin(), worst.end(), [](const auto* a, const auto* b) {
      return a->count > b->count;
    });
    static constexpr const char* kHow[] = {"", "held at the tick's value", "off the path",
                                           "off the path, a tick before's light"};
    // passes_kept.cpp's KeptMove, in order.
    static constexpr const char* kMoves[16] = {
        "other view",   "world",          "car",           "camera-centered",
        "not moved",    "other target",   "other target, car", "projector, car",
        "headlight map, car", "headlight map, course", "reflection map", "reflection map, car",
        "", "", "", ""};
    static constexpr const char* kRanges[4] = {"", ", own depth range", ", not depth-only", ""};
    std::string text;
    for (size_t i = 0; i < worst.size() && i < 12; i++) {
      const State::SmoothRegister& r = *worst[i];
      const std::string move =
          r.move == 0xFF ? std::string()
                         : std::format(" [{}{}]", kMoves[r.move & 15], kRanges[(r.move >> 4) & 3]);
      text += std::format(
          "{}{:016X} {}{}{} ({}): {} times, share {:.2f} (want {:.2f}), tick ({:.4g} {:.4g} {:.4g} "
          "{:.4g}) between ({:.4g} {:.4g} {:.4g} {:.4g}) next tick ({:.4g} {:.4g} {:.4g} {:.4g})",
          i ? "; " : "", r.shader, r.vertex ? 'c' : 'p', r.reg, move, kHow[r.how], r.count,
          r.share, r.expected, r.tick[0], r.tick[1], r.tick[2], r.tick[3], r.between[0],
          r.between[1], r.between[2], r.between[3], r.next[0], r.next[1], r.next[2], r.next[3]);
    }
    std::string moves;
    for (int k = 0; k < 16; k++) {
      const uint64_t* n = t.moves[k];
      if (n[0] + n[1] + n[2] > 0) {
        moves += std::format("{}{} {}/{}/{}", moves.empty() ? "" : ", ", kMoves[k], n[0], n[1],
                             n[2]);
      }
    }
    if (!moves.empty()) {
      moves = std::format("; c0-c3 by step C's move (on/held/off): {} (own depth range {}/{}/{})",
                          moves, t.own_range[0], t.own_range[1], t.own_range[2]);
    }
    SBX_LOG_INFO("tick replay: smoothness (a frame between vs the tick frames on both sides, {} "
                 "ticks): {} changed values, {} on the path, {} held at the tick's value (step "
                 "at the tick rate), {} off the path ({} changed only between ticks); light "
                 "registers (eye, slots, projectors): {}, {} held, {} off; {} noted "
                 "projectors' rows and ground planes kept with their maps{}{}{}",
                 t.ticks, t.checked, t.smooth, t.held, t.off, t.flashed, t.lights_checked,
                 t.lights_held, t.lights_off, t.projectors_kept, moves,
                 text.empty() ? "" : "; most: ", text);
    t = {};
  }
  std::vector<const State::KeptRegister*> list;
  for (const auto& [key, k] : s.kept_registers) {
    if (k.kept + k.pending > 0) {
      list.push_back(&k);
    }
  }
  std::sort(list.begin(), list.end(), [](const auto* a, const auto* b) {
    return a->kept + a->pending > b->kept + b->pending;
  });
  std::string text;
  for (size_t i = 0; i < list.size() && i < 12; i++) {
    const State::KeptRegister& k = *list[i];
    // A matrix kept whole had no single-register fit tried: no nearest car.
    const std::string nearest =
        std::isfinite(k.best_share)
            ? std::format("nearest car misses {:.2f} of the change", k.best_share)
            : std::string("no car fit tried: a matrix kept whole");
    text += std::format("{}{:016X} {}{}: {} kept, {} held ({})", i ? "; " : "", k.shader,
                        k.vertex ? 'c' : 'p', k.reg, k.kept, k.pending, nearest);
  }
  if (!text.empty()) {
    SBX_LOG_INFO("tick replay: car-carried registers kept most: {}", text);
  }
  s.kept_registers.clear();
}

}  // namespace renderer
