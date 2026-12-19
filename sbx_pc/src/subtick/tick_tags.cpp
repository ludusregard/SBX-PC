// Tick replay's inputs (subtick/tick_tags.h).

#include "subtick/tick_tags.h"

#include "base/log.h"
#include "base/settings.h"
#include "renderer/debug_camera.h"
#include "subtick/car_transforms.h"
#include "subtick/ui_blend.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <string>
#include <unordered_map>

SBX_SETTING_DECLARE(bool, subtick);
SBX_SETTING_STRING(tick_replay, "off", "Graphics", "Game/Frame Rate",
                   "Experimental: frames between ticks drawn again from the tick's frame (off, "
                   "check, on). Off: the game's draw step runs again for each frame between "
                   "(render-only passes). check: also compares what tick replay would draw with "
                   "those frames.");

namespace subtick {

namespace {

// Main thread.
std::vector<uint32_t> g_owner_stack;
std::vector<std::pair<uint32_t, uint32_t>> g_owners;  // this pass's chunks
uint64_t g_serial = 0;
std::vector<std::array<float, 16>> g_projectors;      // this pass's
std::vector<std::array<float, 4>> g_projector_planes;  // this pass's
std::vector<TickListInfo::Headlight> g_headlights;     // this pass's
std::vector<TickListInfo::Headlight> g_light_projectors;  // this pass's
std::vector<TickListInfo::LightVector> g_light_vectors;  // this pass's
// The last tick's light slot notes, handed over again with the next tick's.
std::vector<TickListInfo::Headlight> g_last_light_projectors;
std::vector<TickListInfo::LightVector> g_last_light_vectors;
std::vector<std::array<float, 16>> g_casters;          // this pass's
std::vector<uint8_t> g_caster_shadow;                   // per g_casters entry
std::vector<std::pair<uint32_t, uint32_t>> g_caster_chunks;
int g_caster = -1;  // the depth draw being recorded's, while in one
// A car's recorded objects -> their view-projection's index in g_casters.
std::unordered_map<uint32_t, int> g_object_casters;
constexpr size_t kMostCasters = 256;

// The index of `view_projection` in g_casters, added if new; -1 when full.
// `shadow`: a depth draw into a projector's pass begins with it.
int CasterIndex(const float* view_projection, bool shadow) {
  for (size_t i = 0; i < g_casters.size(); i++) {
    if (std::equal(view_projection, view_projection + 16, g_casters[i].begin())) {
      g_caster_shadow[i] |= shadow ? 1 : 0;
      return int(i);
    }
  }
  if (g_casters.size() >= kMostCasters) {
    return -1;
  }
  std::copy(view_projection, view_projection + 16, g_casters.emplace_back().begin());
  g_caster_shadow.push_back(shadow ? 1 : 0);
  return int(g_casters.size() - 1);
}

// The paint's reflection map: camera pass 4 (592 bytes a pass from
// 0x826AA8E0; view +16, projection +80, view-projection +144), drawn in the
// mode CameraPasses' first word holds (0 the 2D map, 1 the cube's faces).
constexpr uint32_t kReflectionPass = 0x826AA8E0 + 4 * 592;
constexpr uint32_t kReflectionMode = 0x826AA8A0;

// Main thread, a tick's list: the 2D map's pass as the list drew it and at
// the blend's two ends (CarTransforms_CameraEnds: rebuilt from its eye and
// target at each end, the same camera at both when it isn't blended).
void NoteReflection(PPCContext& ctx, uint8_t* base, TickListInfo& info) {
  const uint32_t mode = guest::LoadU32(base, kReflectionMode);
  if (mode != 0) {
    info.reflection_state =
        mode == 1 ? TickListInfo::kReflectionCube : TickListInfo::kReflectionNone;
    return;
  }
  for (int i = 0; i < 16; i++) {
    info.reflection_view[i] = guest::LoadFloat(base, kReflectionPass + 16 + 4 * uint32_t(i));
    info.reflection_projection[i] = guest::LoadFloat(base, kReflectionPass + 80 + 4 * uint32_t(i));
    info.reflection_view_projection[i] =
        guest::LoadFloat(base, kReflectionPass + 144 + 4 * uint32_t(i));
  }
  if (CarTransforms_CameraEnds(ctx, base, kReflectionPass, info.reflection)) {
    info.reflection_state = TickListInfo::kReflectionNoted;
  }
}

// Render thread.
std::shared_ptr<const TickListInfo> g_replaying;
uint32_t g_chunk_owner = kOwnerNone;
int g_chunk_caster = -1;
int g_chunk_depth = 0;
std::vector<uint32_t> g_released;

}  // namespace

namespace {
std::atomic<bool> g_disabled_for_session{false};
}  // namespace

void TickReplay_DisableForSession(const char* why) {
  if (!g_disabled_for_session.exchange(true)) {
    SBX_LOG_ERROR("tick replay: off for this session: {}", why);
  }
}

TickReplayMode TickReplay_Mode() {
  if (!SBX_GET(subtick) || g_disabled_for_session.load(std::memory_order_relaxed)) {
    return TickReplayMode::kOff;
  }
  // Asked per queued chunk and per object: the text is compared only when
  // the setting holds another string (each value stays alive, base/settings.h).
  thread_local const std::string* parsed = nullptr;
  thread_local TickReplayMode parsed_mode = TickReplayMode::kOff;
  const std::string& mode = SBX_GET(tick_replay);
  if (&mode != parsed) {
    parsed = &mode;
    parsed_mode = mode == "check" ? TickReplayMode::kCheck
                  : mode == "on"  ? TickReplayMode::kOn
                                  : TickReplayMode::kOff;
  }
  return parsed_mode;
}

void TickTags_OwnerBegin(uint32_t owner) {
  g_owner_stack.push_back(owner);
}

void TickTags_OwnerEnd() {
  if (!g_owner_stack.empty()) {
    g_owner_stack.pop_back();
  }
}

void TickTags_NoteProjector(const float* matrix) {
  if (TickReplay_Mode() == TickReplayMode::kOff || g_projectors.size() >= 64) {
    return;
  }
  std::array<float, 16>& m = g_projectors.emplace_back();
  std::copy(matrix, matrix + 16, m.begin());
}

void TickTags_NoteProjectorPlane(const float* plane) {
  if (TickReplay_Mode() == TickReplayMode::kOff || g_projector_planes.size() >= 64) {
    return;
  }
  std::array<float, 4>& p = g_projector_planes.emplace_back();
  std::copy(plane, plane + 4, p.begin());
}

void TickTags_NoteHeadlight(const float* matrix, const float* light) {
  if (TickReplay_Mode() == TickReplayMode::kOff || g_headlights.size() >= 16) {
    return;
  }
  TickListInfo::Headlight& h = g_headlights.emplace_back();
  std::copy(matrix, matrix + 16, h.projector.begin());
  std::copy(light, light + 3, h.light.begin());
}

void TickTags_NoteLightProjector(const float* matrix, const float* light) {
  if (TickReplay_Mode() == TickReplayMode::kOff || g_light_projectors.size() >= 32) {
    return;
  }
  TickListInfo::Headlight& h = g_light_projectors.emplace_back();
  std::copy(matrix, matrix + 16, h.projector.begin());
  std::copy(light, light + 3, h.light.begin());
}

void TickTags_NoteLightVector(const float* value, const float* light, bool point) {
  if (TickReplay_Mode() == TickReplayMode::kOff || g_light_vectors.size() >= 64) {
    return;
  }
  TickListInfo::LightVector& v = g_light_vectors.emplace_back();
  std::copy(value, value + 4, v.value.begin());
  std::copy(light, light + 3, v.place.begin());
  v.point = point;
}

void TickTags_CasterBegin(const float* view_projection) {
  g_caster = -1;
  if (TickReplay_Mode() == TickReplayMode::kOff) {
    return;
  }
  g_caster = CasterIndex(view_projection, true);
}

void TickTags_NoteObject(uint32_t object, const float* view_projection) {
  if (object == 0 || g_owner_stack.empty() || !IsCarOwner(g_owner_stack.back()) ||
      TickReplay_Mode() == TickReplayMode::kOff) {
    return;
  }
  const int index = CasterIndex(view_projection, false);
  if (index >= 0) {
    g_object_casters[object] = index;
  }
}

void TickTags_CasterEnd() {
  g_caster = -1;
}

uint32_t TickTags_NearestCar(const TickListInfo& info, const float* place, float limit) {
  uint32_t best = 0;
  float best_distance = limit;
  for (const TickCar& car : info.cars) {
    float w[16];
    TickTags_BlendPose(car.pose[0], car.pose[1], info.amount, w);
    const float dx = w[12] - place[0], dy = w[13] - place[1], dz = w[14] - place[2];
    const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (distance < best_distance) {
      best_distance = distance;
      best = car.car;
    }
  }
  return best;
}

void TickTags_NoteChunk(uint32_t chunk, uint32_t first_object) {
  if (TickReplay_Mode() == TickReplayMode::kOff) {
    return;
  }
  const uint32_t owner = g_owner_stack.empty() ? kOwnerNone : g_owner_stack.back();
  if (owner != kOwnerNone) {
    g_owners.emplace_back(chunk, owner);
  }
  // The view-projection its object was recorded with (exact, any pass), else
  // the depth draw's being recorded.
  int caster = g_caster;
  if (first_object != 0 && !g_object_casters.empty()) {
    auto it = g_object_casters.find(first_object);
    if (it != g_object_casters.end()) {
      caster = it->second;
    }
  }
  if (caster >= 0) {
    g_caster_chunks.emplace_back(chunk, uint32_t(caster));
  }
}

std::shared_ptr<const TickListInfo> TickTags_TakeList(PPCContext& ctx, uint8_t* base,
                                                      bool logic_pass, bool in_race,
                                                      uint32_t main_pass, uint32_t mirror_pass,
                                                      bool between_ticks) {
  g_owner_stack.clear();  // a pass ends outside any car's drawing
  g_caster = -1;
  g_object_casters.clear();
  if (TickReplay_Mode() == TickReplayMode::kOff) {
    g_owners.clear();
    g_casters.clear();
    g_caster_shadow.clear();
    g_caster_chunks.clear();
    g_projectors.clear();
    g_projector_planes.clear();
    g_headlights.clear();
    g_light_projectors.clear();
    g_light_vectors.clear();
    g_last_light_projectors.clear();
    g_last_light_vectors.clear();
    return nullptr;
  }
  auto info = std::make_shared<TickListInfo>();
  info->serial = ++g_serial;
  info->logic_pass = logic_pass;
  info->in_race = in_race;
  info->amount = CarTransforms_Progress();
  info->camera_cut = CarTransforms_CameraCutThisTick();
  info->debug_camera = renderer::debug_camera::Active();
  info->between_ticks = between_ticks && logic_pass;
  info->owners.swap(g_owners);
  info->projectors.swap(g_projectors);
  info->projector_planes.swap(g_projector_planes);
  info->headlights.swap(g_headlights);
  info->light_projectors.swap(g_light_projectors);
  info->light_vectors.swap(g_light_vectors);
  if (logic_pass) {
    info->previous_light_projectors = std::move(g_last_light_projectors);
    info->previous_light_vectors = std::move(g_last_light_vectors);
    g_last_light_projectors = info->light_projectors;
    g_last_light_vectors = info->light_vectors;
  }
  info->casters.swap(g_casters);
  info->caster_shadow.swap(g_caster_shadow);
  info->caster_chunks.swap(g_caster_chunks);
  g_casters.clear();
  g_caster_shadow.clear();
  g_caster_chunks.clear();
  g_projectors.clear();
  g_projector_planes.clear();
  g_headlights.clear();
  g_light_projectors.clear();
  g_light_vectors.clear();
  // A chunk added twice takes its last owner.
  std::stable_sort(info->owners.begin(), info->owners.end(),
                   [](const auto& a, const auto& b) { return a.first < b.first; });
  std::stable_sort(info->caster_chunks.begin(), info->caster_chunks.end(),
                   [](const auto& a, const auto& b) { return a.first < b.first; });
  if (logic_pass) {
    CarTransforms_TickCars(info->cars);
    CarTransforms_CameraEnds(ctx, base, main_pass, info->main);
    CarTransforms_CameraEnds(ctx, base, mirror_pass, info->mirror);
    NoteReflection(ctx, base, *info);
    // The debug camera moves between ticks too: from its last tick's pass.
    if (info->debug_camera) {
      TickBlend_DebugCameraEnds(info->main);
    } else {
      TickBlend_ForgetDebugCamera();
    }
  }
  TickNotes_Seal(info->serial, logic_pass);
  return info;
}

void TickTags_SetReplaying(std::shared_ptr<const TickListInfo> info) {
  g_replaying = std::move(info);
  g_chunk_owner = kOwnerNone;
  g_chunk_caster = -1;
  g_chunk_depth = 0;
  g_released.clear();
}

std::shared_ptr<const TickListInfo> TickTags_Replaying() {
  return g_replaying;
}

void TickTags_ChunkBegin(uint32_t chunk) {
  if (g_chunk_depth++ > 0) {
    return;  // a chunk run from inside another keeps the outer one's owner
  }
  g_chunk_owner = kOwnerNone;
  g_chunk_caster = -1;
  if (!g_replaying) {
    return;
  }
  const auto& casters = g_replaying->caster_chunks;
  auto at = std::upper_bound(casters.begin(), casters.end(), chunk,
                             [](uint32_t value, const auto& entry) { return value < entry.first; });
  if (at != casters.begin() && std::prev(at)->first == chunk) {
    g_chunk_caster = int(std::prev(at)->second);
  }
  if (g_replaying->owners.empty()) {
    return;
  }
  const auto& owners = g_replaying->owners;
  auto it = std::upper_bound(owners.begin(), owners.end(), chunk,
                             [](uint32_t value, const auto& entry) { return value < entry.first; });
  if (it != owners.begin() && std::prev(it)->first == chunk) {
    g_chunk_owner = std::prev(it)->second;
  }
}

void TickTags_ChunkEnd() {
  if (g_chunk_depth > 0 && --g_chunk_depth == 0) {
    g_chunk_owner = kOwnerNone;
    g_chunk_caster = -1;
  }
}

uint32_t TickTags_DrawOwner() {
  return g_chunk_owner;
}

int TickTags_DrawCaster() {
  return g_chunk_caster;
}

void TickTags_NoteReleased(uint32_t object) {
  if (object != 0 && TickReplay_Mode() == TickReplayMode::kOn) {
    g_released.push_back(object);
  }
}

const std::vector<uint32_t>& TickTags_Released() {
  return g_released;
}

}  // namespace subtick
