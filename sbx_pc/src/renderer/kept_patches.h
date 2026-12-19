// Tick replay's patches past the camera and the cars' world (--tick_replay):
// what a frame between ticks drawn from the kept frame (renderer/kept_frame.h)
// changes in a kept draw after its c0-c3, world rows and eye were moved to
// the frame's point (docs/renderer.md, "Tick replay"):
//
// - Constants (vertex and pixel): each register, or four as a matrix, whose
//   change last tick was proven to be the camera's, a car's, or a car's as the
//   camera sees it (lights, projected headlights, reflection and light
//   matrices, the eye) is moved the same way to the frame's point, so they
//   follow the cars without a tick's lag; anything unproven stays as the tick
//   drew it.
// - The UI and other screen-space drawing: constants and inline vertices moved
//   on as they moved steadily over the last two ticks (otherwise as the tick
//   drew them). Draws on other targets stay as the tick drew them, except
//   those drawn through the main camera (Passes moves their c0-c3).
// - Draws with no owner whose world moved with a car on two ticks running
//   (car effects recorded outside the car's own draw) move with that car.
// - World-space sprites (light trails, world sprites, the opponent marker):
//   found in the kept inline vertices by their tick corners
//   (subtick/ui_blend.h) and moved to the frame's point.
//
// Render thread only; a no-op unless tick replay draws frames between ticks.

#pragma once

#include <cstdint>
#include <vector>

namespace renderer {

struct KeptFrame;
struct KeptDraw;

// One kept draw's constants and inline vertices as about to be placed for
// this frame, after the camera/world patches.
struct KeptConstants {
  // The draw's float registers, 4 floats each, in the kept frame's order for
  // it (KeptFrame::registers from KeptDraw::vertex_first/pixel_first).
  float* vertex = nullptr;
  float* pixel = nullptr;
  // The draw's inline vertices in guest byte order (big-endian words), null
  // when it has none.
  uint8_t* inline_vertices = nullptr;
  uint32_t inline_bytes = 0;
  uint32_t inline_stride = 0;
};

// Each tick frame as it becomes the kept frame: taken into the history the
// patches prove motion from, whether or not frames between are drawn from it
// (a tick with none still counts as the tick before the next).
void KeptPatches_OnTickKept(const KeptFrame& kept);
// After the tick frame's present (render thread): the work that proves how
// its constants moved, kept out of the frames between ticks and out of the
// tick frame itself (BeginFrame does it if this didn't come).
void KeptPatches_AnalyzeTick();
// Once a frame between ticks, before its draws: the kept frame it's drawn
// from and the frame's point in the tick.
void KeptPatches_BeginFrame(const KeptFrame& kept, float amount);
// Each kept draw drawn again (`draw` is one of the kept frame's draws).
void KeptPatches_Apply(const KeptDraw& draw, KeptConstants& constants, float amount);
// The car a kept draw with no owner moved with on the last two ticks (a car's
// glow, neon or projector recorded outside its own draw), or no owner.
uint32_t KeptPatches_InferredOwner(const KeptDraw& draw);

// --log_tick_replay: the draws patched since the last call, by kind.
struct KeptPatchCounts {
  uint64_t screen_moved = 0, screen_no_history = 0, unmatched = 0, sprite_corners = 0;
  // Constants moved: by the camera, the draw's own car, another car, a car as
  // the camera sees it, by their register's kind; matrices and eyes among
  // them; and changed registers nothing proved to move (kept), and those of
  // them moved on because they moved alike over the last two ticks.
  uint64_t by_camera = 0, by_own_car = 0, by_other_car = 0, by_car_view = 0, learned = 0,
           matrices = 0, eyes = 0, kept_changes = 0, steady = 0;
  // Draws with no owner moved with the car they moved with on two ticks, and
  // another car's constants waiting for a second tick's proof (kept).
  uint64_t inferred = 0, pending = 0;
  // Draws paired with the last tick's only by the second, looser pass (their
  // textures changed, their world the same object's), a tick each.
  uint64_t loose_matched = 0;
  // Ticks not analyzed: a camera cut or change since the tick before.
  uint64_t camera_changes = 0;
  // Constants moved with a car that fit it only loosely (a car's light off
  // its strict fit: built from the body's sprung transform, or at low speed).
  uint64_t near_fit = 0;
  // Car-carried matrices (projectors) no car fit even loosely: kept whole, a
  // tick each.
  uint64_t matrices_kept = 0;
  // The cars' projector matrices and ground planes in the draws that receive
  // them: kept as the tick drew them (their passes are too), a tick each.
  uint64_t projector_kept = 0;
  // The headlights' projectors in the draws that receive them: moved with
  // their car, as their maps are drawn again, a tick each.
  uint64_t headlight_moved = 0;
  // Light slots (place, beam, falloff, colors per slot) a tick each: given
  // another light since the last tick (kept whole), and beams made to move
  // as their place does (or kept with it).
  uint64_t slots_switched = 0, slots_joined = 0;
};
KeptPatchCounts KeptPatches_TakeCounts();
// --log_tick_replay: a register of `draw` (its `index`-th on that side) set
// to the frame's value after the patches (a noted light or the camera's
// view): not listed as kept.
void KeptPatches_NoteSet(const KeptDraw& draw, bool vertex, uint32_t index);
// --tick_replay_self_test: the counts (and kept registers) as they are, put
// back after the self-test's own pass so frames between report theirs only.
void KeptPatches_SaveCounts();
void KeptPatches_RestoreCounts();
// --log_tick_replay's smoothness check, once every four ticks: whether this
// frame between (drawn from `kept` at `amount`) is captured (call before its
// draws), and each of its draws' constants as drawn (after every step), with
// the registers matched to the tick before's light notes ((vertex ? 0 :
// 1 << 31) | index). Compared at the next tick frame's analysis; logged with
// KeptPatches_LogKept. `move`: how step C moved c0-c3 (passes_kept.cpp's KeptMove,
// low four bits) and its depth range (bits 4-5: the kept camera's, its own,
// not a depth-only difference), for the log.
bool KeptPatches_CaptureBetween(const KeptFrame& kept, float amount);
void KeptPatches_NoteBetween(const KeptDraw& draw, const float* vertex, const float* pixel,
                             const std::vector<uint32_t>& behind, uint8_t move = 0);
// --log_tick_replay: the registers a car carried somewhere that were still
// kept or held back most often since the last call (one line).
void KeptPatches_LogKept();

}  // namespace renderer
