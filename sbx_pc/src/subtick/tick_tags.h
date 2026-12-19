// Tick replay's inputs (--tick_replay): what each handed-over command list
// needs for its frame to be drawn again between ticks. The main thread tags
// the render queue's chunks by owner as they're added and, on a tick's list,
// works out the cars' and cameras' two ends of the blend; the render thread
// finds the owner of each draw from the chunk being replayed.

#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "guest.h"

namespace subtick {

// tick_replay: 0 off, 1 check, 2 on.
enum class TickReplayMode : int { kOff = 0, kCheck = 1, kOn = 2 };
TickReplayMode TickReplay_Mode();
// After the GPU device was lost with tick replay on: off for the rest of
// the session (logged with `why`).
void TickReplay_DisableForSession(const char* why);

// A draw's owner: none (scenery, the HUD), the menus' garage stage, or a
// car (its address; its world matrix at +16).
constexpr uint32_t kOwnerNone = 0;
constexpr uint32_t kOwnerStage = 1;
inline bool IsCarOwner(uint32_t owner) { return owner > kOwnerStage; }

// A camera pass at the two ends of the frame's blend (amount 0 and 1), as
// CameraPass::Update builds them. Row-vector matrices, row by row.
struct TickCamera {
  bool valid = false;
  uint32_t pass = 0;
  float view[2][16] = {};
  float projection[2][16] = {};
  float view_projection[2][16] = {};
};

// A car's world matrix at the blend's two ends (amount 0 and 1).
struct TickCar {
  uint32_t car = 0;
  float pose[2][16] = {};
};

struct TickListInfo {
  uint64_t serial = 0;  // counts lists handed over
  bool logic_pass = true;
  // The frame's progress through the tick, as the cars and cameras were
  // blended for it.
  float amount = 0.0f;
  bool camera_cut = false;    // the main camera cut on this tick
  bool debug_camera = false;  // the debug camera holds the frame's camera
  bool in_race = false;
  // Tick replay draws the frames until the next tick from this list's (the
  // main loop runs no render-only passes meanwhile).
  bool between_ticks = false;
  // Chunk address -> owner, sorted by chunk.
  std::vector<std::pair<uint32_t, uint32_t>> owners;
  // A tick's list only (empty on render-only passes).
  std::vector<TickCar> cars;
  TickCamera main;    // pass 0 in races, the menu scene's camera in menus
  TickCamera mirror;  // the rear-view mirror's pass, races
  // The paint's reflection map (camera pass 4 in the 2D map's mode: from the
  // reflection center, the followed car or 1 m ahead of the eye, toward the
  // main camera's eye): the pass at the blend's two ends, and its view,
  // projection and view-projection as the list drew it. A tick's list only.
  enum ReflectionState : uint8_t { kReflectionNone, kReflectionNoted, kReflectionCube };
  uint8_t reflection_state = kReflectionNone;
  TickCamera reflection;
  float reflection_view[16] = {};
  float reflection_projection[16] = {};
  float reflection_view_projection[16] = {};
  // The cars' projectors this pass (shadows from above, the sun's, the
  // headlights'), as their passes draw the cars and the draws that receive
  // them sample them, and the ground planes (up, the car's height) beside
  // them. Row-vector matrices, row by row.
  std::vector<std::array<float, 16>> projectors;
  std::vector<std::array<float, 4>> projector_planes;
  // The headlights' projectors (carried by their car; not in `projectors`):
  // each pass draws the cars and the course from the light into its map, and
  // the draws that receive it sample the map through the same matrix. With the
  // light's place, which tells its car.
  struct Headlight {
    std::array<float, 16> projector;
    std::array<float, 3> light;
  };
  std::vector<Headlight> headlights;
  // The headlights' light slots the course's draws take (each light's
  // projector, place and beam direction; carried by its car, no map), with
  // the light's place, which tells its car. A direction's w is kept.
  std::vector<Headlight> light_projectors;
  struct LightVector {
    std::array<float, 4> value;
    std::array<float, 3> place;
    bool point = true;  // a place (moved with the car), else a direction (turned)
  };
  std::vector<LightVector> light_vectors;
  // The tick before's light slot notes (a tick's list only): a draw that took
  // its slots before the game moved the lights holds those, a tick behind.
  std::vector<Headlight> previous_light_projectors;
  std::vector<LightVector> previous_light_vectors;
  // The view-projections the cars' depth draws into the projectors' passes
  // were recorded with (each pass's projector, the sun's times the shadow
  // view), and chunk address -> index there, sorted by chunk.
  // Also every other view-projection a car's object was recorded with (the
  // main view's, the mirror's, a headlight's...): `caster_shadow` is 1 for
  // the ones a depth draw into a projector's pass began with.
  std::vector<std::array<float, 16>> casters;
  std::vector<uint8_t> caster_shadow;
  std::vector<std::pair<uint32_t, uint32_t>> caster_chunks;
};

// Main thread, around a car's or the garage stage's drawing (nested: the
// innermost wins).
void TickTags_OwnerBegin(uint32_t owner);
void TickTags_OwnerEnd();
// Main thread, RenderQueue::Add: a chunk queued, tagged with the current owner
// and, when its first slot is a car's recorded object, that object's
// view-projection (TickTags_NoteObject).
void TickTags_NoteChunk(uint32_t chunk, uint32_t first_object);
// Main thread, as a car's projector is set up (game/scene.cpp): its matrix
// (16 floats, row by row) and its ground plane (4 floats).
void TickTags_NoteProjector(const float* matrix);
void TickTags_NoteProjectorPlane(const float* plane);
// Main thread: a headlights' projector (16 floats, row by row) and the
// light's place (3 floats).
void TickTags_NoteHeadlight(const float* matrix, const float* light);
// Main thread: a light slot's projector (16 floats, row by row) and a light
// slot's place or direction (4 floats), with the light's place (3 floats).
void TickTags_NoteLightProjector(const float* matrix, const float* light);
void TickTags_NoteLightVector(const float* value, const float* light, bool point);
// Main thread, around a car's depth draw into a projector's pass: the
// view-projection it's recorded with (16 floats, row by row).
void TickTags_CasterBegin(const float* view_projection);
void TickTags_CasterEnd();
// Main thread, Recorder::RecordObject: a car's object (the game's recorded
// world x view-projection chunk) recorded through `view_projection` (16
// floats, row by row). A chunk queued with it as its first slot is a draw
// through that view-projection, whichever pass it's in.
void TickTags_NoteObject(uint32_t object, const float* view_projection);
// The car (TickCar::car) whose world at the list's point is nearest `place`,
// within `limit`; 0 if none.
uint32_t TickTags_NearestCar(const TickListInfo& info, const float* place, float limit);
// Main thread, as the pass's list is handed over: what was tagged since the
// last hand-over, with the blend's ends on a tick's list. Null when off.
// `main_pass`/`mirror_pass`: the camera passes the list was drawn with (0 none).
// `between_ticks`: TickListInfo::between_ticks.
std::shared_ptr<const TickListInfo> TickTags_TakeList(PPCContext& ctx, uint8_t* base,
                                                      bool logic_pass, bool in_race,
                                                      uint32_t main_pass, uint32_t mirror_pass,
                                                      bool between_ticks = false);

// Render thread: the list being replayed (null when off or none).
void TickTags_SetReplaying(std::shared_ptr<const TickListInfo> info);
std::shared_ptr<const TickListInfo> TickTags_Replaying();
// Render thread, RenderQueue::Render: around each queued chunk's run.
void TickTags_ChunkBegin(uint32_t chunk);
void TickTags_ChunkEnd();
// Render thread: the owner of the chunk running now (kOwnerNone outside one).
uint32_t TickTags_DrawOwner();
// Render thread: the chunk running now's index in TickListInfo::casters, or
// -1 when it isn't a car's depth draw into a projector's pass.
int TickTags_DrawCaster();
// Render thread, RenderQueue::Render: an object the list released (deleted
// or its reference dropped). Frames between ticks aren't drawn from a list
// whose draws name one. Forgotten at the next list.
void TickTags_NoteReleased(uint32_t object);
const std::vector<uint32_t>& TickTags_Released();

// The cars' blend (subtick/car_transforms.cpp's): position and rotation rows
// lerped, row lengths kept.
void TickTags_BlendPose(const float* a, const float* b, float t, float* out);

}  // namespace subtick
