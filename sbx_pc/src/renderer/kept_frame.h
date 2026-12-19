// Tick replay (--tick_replay): the frame drawn on a tick, kept so the frames
// between ticks can be drawn again from it with their constants moved to the
// frame's point in the tick (docs/renderer.md, "Tick replay").
//
// The keeper records, in Passes, each game draw's owner (subtick/tick_tags.h),
// view, shaders, float constants by register and draw parameters, and the
// frame's other events (clears, resolves, tiling, the front-buffer resolve,
// movies) in order. A tick's frame becomes the kept frame. In check mode
// every frame between ticks is also recorded and compared draw by draw with
// what the kept frame moved to that frame's point would hold; nothing drawn
// changes. Render thread only.

#pragma once

#include <array>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <string>
#include <vector>

#include "renderer/renderer.h"
#include "subtick/tick_tags.h"

namespace renderer {

// Row-vector 4x4 matrices, row by row.
struct Mat4 {
  float m[16] = {};
};

// The same in double: changes worked out as differences from the identity
// (X - I), so a change of nothing is exactly nothing and ill-conditioned
// projectors keep their precision.
struct Mat4d {
  double m[16] = {};
};

namespace tick_math {
Mat4d ToDouble(const Mat4& a);
Mat4d Multiply(const Mat4d& a, const Mat4d& b);
Mat4d Add(const Mat4d& a, const Mat4d& b);
Mat4d Subtract(const Mat4d& a, const Mat4d& b);
bool Invert(const Mat4& a, Mat4d& out);
bool IsZero(const Mat4d& a);
// c + c x delta, per element in double: c moved by the change X = I + delta.
Mat4 ApplyDelta(const Mat4& c, const Mat4d& delta);
// I + delta as float.
Mat4 IdentityPlus(const Mat4d& delta);
Mat4 Multiply(const Mat4& a, const Mat4& b);
bool Invert(const Mat4& a, Mat4& out);
Mat4 Transpose(const Mat4& a);
Mat4 Load(const float* values);
// A camera at `amount` between its two ends: placement rigid (position lerped,
// rotation slerped), projection lerped. Fills view, projection and
// view-projection.
void BlendCamera(const subtick::TickCamera& camera, float amount, Mat4& view, Mat4& projection,
                 Mat4& view_projection);
// The same, anchored to the camera the tick frame drew with (`drawn_view`,
// `drawn_projection`, at the tick's own amount `drawn_amount`): the ends'
// change from the tick's point to `amount` applied to the drawn camera, so
// the camera at the tick's point is the drawn one exactly. The ends are
// rebuilt from the cars at the blend's two ends and miss the drawn camera
// by a little; unanchored, every frame between ticks sat that little off
// the tick frames on both sides of it.
// With `drawn_vp` (the view-projection the tick's draws used, which may differ
// a little from view x projection), view_projection is that moved by the
// ends' change, and `vp_delta` (VP(a) - VP drawn) and `still` (no change at
// all: the tick's own point) are filled: at the tick's point VP(a) is the
// drawn one exactly.
void BlendCameraFrom(const subtick::TickCamera& camera, float drawn_amount, const Mat4& drawn_view,
                     const Mat4& drawn_projection, float amount, Mat4& view, Mat4& projection,
                     Mat4& view_projection, const Mat4* drawn_vp = nullptr,
                     Mat4d* vp_delta = nullptr, bool* still = nullptr);
// The eye of a view matrix (its inverse's position row).
bool Eye(const Mat4& view, float out[3]);
// A draw's own depth range. Draws in the camera's views can come with a
// view-projection whose depth mapping isn't the kept camera's (the same view
// and field of view, other near and far planes), so c0-c3 (rows) is
// W x VP0 x K: K the identity but its depth column (z' = k0 x + k1 y + k2 z +
// k3 w). Moved as W x VP0 (C x VP0^-1 x X), the camera's translation went
// into the homogeneous w of the world C x VP0^-1 recovers: frames between
// moved such draws too far or too little and turned their direction rows,
// while the tick frames on both sides agreed (a judder at the tick rate). K
// comes from C itself (W is affine: K's column is the one that gives
// C x K^-1 x VP0^-1 the last column (0, 0, 0, 1)), and moves go through it:
// X_K - I = K^-1 (X - I) K, still exactly 0 at the tick's point.
struct DepthRange {
  enum Kind : uint8_t {
    kSame,   // the kept camera's (K = I)
    kOwn,    // another depth range, moved through it
    kOther,  // not a depth-only difference: moved as before
  };
  Kind kind = kSame;
  Mat4d k, k_inverse;
  double scale = 1.0, offset = 0.0;  // k2, k3 (the log's samples)
};
// c: c0-c3 as rows; vp0_inverse: the kept camera's view-projection inverted.
DepthRange DepthRangeOf(const Mat4& c, const Mat4d& vp0_inverse);
// A change X - I through the draw's depth range: K^-1 (X - I) K.
Mat4d ThroughDepthRange(const Mat4d& delta, const DepthRange& range);
// The draw's world C x K^-1 x VP0^-1 (`world`, C x VP0^-1, when K = I).
Mat4 WorldThroughDepthRange(const Mat4& c, const Mat4& world, const Mat4d& vp0_inverse,
                            const DepthRange& range);
}  // namespace tick_math

enum class KeptEventKind : uint8_t {
  kDraw,
  kClear,
  kResolve,
  kBeginTiling,
  kTiledResolve,
  kEndTiling,
  kFrontBufferResolve,
  kMovie,
};

// An event in the frame's order: a draw (its index in draws), or another
// Passes entry with its arguments as given (guest addresses and values).
struct KeptEvent {
  KeptEventKind kind = KeptEventKind::kDraw;
  uint32_t draw = 0;
  std::array<uint32_t, 10> args{};
};

// KeptDraw::target with no color target (depth only).
constexpr uint32_t kKeptNoTarget = 0xFFFFFFFFu;

// A draw as Passes worked it out.
struct KeptDraw {
  uint32_t owner = subtick::kOwnerNone;
  uint32_t view = 0xFF;  // Passes' view kind (race, menu, mirror), 0xFF another target
  uint64_t vertex_shader = 0, pixel_shader = 0;
  uint32_t type = 0, index_count = 0;
  bool inline_vertices = false;
  // The color target (pitch, MSAA, format and EDRAM base packed; kKeptNoTarget
  // depth only), and whether it's seen on screen: a view or a frame-sized
  // target (not a shadow, reflection or glow target).
  uint32_t target = kKeptNoTarget;
  uint32_t depth_target = kKeptNoTarget;  // the depth target, packed alike
  bool screen_target = false;
  // A car's depth draw into a projector's pass: the view-projection it was
  // recorded with, as its index in TickListInfo::casters (-1 none).
  int caster = -1;
  uint64_t textures = 0;  // the pixel shader's textures (their fetch constants), hashed
  // The float constants each stage reads, in KeptFrame's registers/values
  // from these starts: register numbers, then 4 floats each.
  uint32_t vertex_first = 0, vertex_count = 0;
  uint32_t pixel_first = 0, pixel_count = 0;
};

struct KeptFrame {
  bool valid = false;
  bool keepable = true;      // no movie or readback (dump) in it
  uint64_t frame_serial = 0;
  uint32_t mirror_slot = 0;  // the guest memory mirror's slot it read
  std::shared_ptr<const subtick::TickListInfo> info;
  ListCamera camera;  // what the list was drawn with
  std::vector<KeptDraw> draws;
  std::vector<KeptEvent> events;
  std::vector<uint16_t> registers;
  std::vector<float> values;

  void Clear();
};

// The view kinds Passes passes (its State::ViewKind).
constexpr uint32_t kKeptRaceView = 0, kKeptMenuView = 1, kKeptMirrorView = 2;

// Records each frame and keeps the tick's; check mode compares.
class FrameKeeper {
 public:
  FrameKeeper();
  ~FrameKeeper();
  // Before a frame's first command.
  void BeginFrame(uint64_t frame_serial, uint32_t mirror_slot);
  bool recording() const { return recording_; }
  // After a draw was issued. `masks`: the float registers each stage reads
  // (c0-c255, a bit each), `vertex`/`pixel`: their values packed in that order.
  void OnDraw(uint32_t view, uint32_t target, uint32_t depth_target, bool screen_target,
              uint64_t textures,
              uint64_t vertex_shader, uint64_t pixel_shader, uint32_t type,
              uint32_t index_count, bool inline_vertices, const std::array<uint64_t, 4>* vertex_mask,
              const float* vertex, const std::array<uint64_t, 4>* pixel_mask, const float* pixel);
  void OnEvent(KeptEventKind kind, std::initializer_list<uint32_t> args);
  // A frame that can't be drawn again from (a movie, a readback).
  void NotKeepable(const char* reason);
  // After the frame's last command. True if it became the kept frame.
  bool EndFrame();
  // Draws recorded so far this frame.
  size_t recorded_draws() const { return current_.draws.size(); }

  // The kept tick frame (step C draws from it).
  const KeptFrame& kept() const { return kept_; }

 private:
  void Compare(const KeptFrame& tick, const KeptFrame& now);
  void LogSummary();

  bool recording_ = false;
  KeptFrame current_;
  KeptFrame kept_;
  const char* not_keepable_ = nullptr;

  struct Stats;
  std::unique_ptr<Stats> stats_;
};

// The smoothness checks (tick replay's and --log_subtick's): one value (4
// floats) of a frame between ticks against the tick frames on both sides. A
// value moving with its source lies on the way from one to the other at the
// frame's share of the way, (a - a0) / (1 + a1 - a0) (SmoothExpectedShare).
// Held at the tick's value it steps at the tick rate; off that path (a tick
// late or early on frames between only, or changed only between ticks) it
// alternates every other frame.
enum class SmoothHow : uint8_t {
  kUnchanged,  // the same on all three frames
  kOnPath,
  kHeld,       // at the tick's value
  kOff,
  kFlashed,    // only the frame between changed it (off the path)
};
struct SmoothVerdict {
  SmoothHow how = SmoothHow::kUnchanged;
  float share = 0.0f;  // the frame between's share of the change
  float error = 0.0f;  // how far off the path (INFINITY: flashed)
};
float SmoothExpectedShare(float a0, float a, float a1);
SmoothVerdict SmoothCheckValue(const float* tick, const float* between, const float* next,
                               float expected);
// Light registers, counted apart: the eye, the light slots' places and beams
// (pixel), the headlights' and slots' projectors (vertex).
bool SmoothLightRegister(bool vertex, uint16_t reg);

// --log_subtick: checks of the frames between ticks drawn by render-only
// passes (tick replay off). Every fourth tick the float constants of the tick
// frame, the first frame between after it and the next tick frame are
// recorded, their draws matched in order (shaders, target, draw and
// registers alike), and each changed value counted as on the path, held or
// off (SmoothCheckValue). Logged every 5 s with its cost. Render thread only.
class SubtickCheck {
 public:
  SubtickCheck();
  ~SubtickCheck();
  // Before a frame's first command: whether its draws are recorded.
  void BeginFrame();
  bool recording() const { return target_ != nullptr; }
  // After a draw was issued (FrameKeeper::OnDraw's arguments).
  void OnDraw(uint32_t view, uint32_t target, uint64_t textures, uint64_t vertex_shader,
              uint64_t pixel_shader, uint32_t type, uint32_t index_count,
              const std::array<uint64_t, 4>* vertex_mask, const float* vertex,
              const std::array<uint64_t, 4>* pixel_mask, const float* pixel);
  // After the frame's last command.
  void EndFrame();

 private:
  struct Recorded;
  struct Stats;
  void Compare();
  void Log();

  std::unique_ptr<Recorded> tick_, between_, next_;
  Recorded* target_ = nullptr;  // the frame being recorded
  int phase_ = 0;
  std::unique_ptr<Stats> stats_;
};

}  // namespace renderer
