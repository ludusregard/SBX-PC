// Tick replay's notes from the main thread (subtick/ui_blend.h).

#include "subtick/ui_blend.h"

#include <cstring>
#include <map>
#include <mutex>

namespace subtick {

namespace {

// Main thread: notes since the last hand-over.
TickNotes g_pending;

// Kept for the last few logic lists: the render thread asks for the kept
// frame's list, a tick or two behind.
constexpr size_t kKeptLists = 8;
std::mutex g_mutex;
std::map<uint64_t, std::shared_ptr<const TickNotes>> g_sealed;

// The debug camera's ends at the last tick, by pass.
std::map<uint32_t, TickCamera> g_debug_cameras;

bool On() {
  return TickReplay_Mode() != TickReplayMode::kOff;
}

}  // namespace

void TickNotes_AddSprite(const float* recorded, const float* before, const float* now) {
  if (!On()) {
    return;
  }
  SpriteNote& note = g_pending.sprites.emplace_back();
  for (int corner = 0; corner < 4; corner++) {
    for (int k = 0; k < 3; k++) {
      note.recorded[corner * 3 + k] = recorded[corner * 4 + k];
      note.ends[0][corner * 3 + k] = before[corner * 4 + k];
      note.ends[1][corner * 3 + k] = now[corner * 4 + k];
    }
  }
}

void TickNotes_AddCentred(const float* recorded, const float* at, const float* before,
                          const float* now) {
  if (!On()) {
    return;
  }
  SpriteNote& note = g_pending.sprites.emplace_back();
  for (int corner = 0; corner < 4; corner++) {
    for (int k = 0; k < 3; k++) {
      const float value = recorded[corner * 4 + k];
      note.recorded[corner * 3 + k] = value;
      note.ends[0][corner * 3 + k] = value + (before[k] - at[k]);
      note.ends[1][corner * 3 + k] = value + (now[k] - at[k]);
    }
  }
}

void TickNotes_Seal(uint64_t serial, bool logic_pass) {
  if (!logic_pass) {
    // A render-only pass's sprites are blended in guest memory as before.
    g_pending.sprites.clear();
    UiSamples_DropNotes();
    return;
  }
  auto notes = std::make_shared<TickNotes>();
  notes->sprites.swap(g_pending.sprites);
  UiSamples_TakeNotes(notes->ui_draws);
  std::lock_guard lock(g_mutex);
  g_sealed[serial] = std::move(notes);
  while (g_sealed.size() > kKeptLists) {
    g_sealed.erase(g_sealed.begin());
  }
}

std::shared_ptr<const TickNotes> TickNotes_Find(uint64_t serial) {
  std::lock_guard lock(g_mutex);
  auto it = g_sealed.find(serial);
  return it == g_sealed.end() ? nullptr : it->second;
}

void TickBlend_DebugCameraEnds(TickCamera& camera) {
  if (!camera.valid) {
    return;
  }
  TickCamera& last = g_debug_cameras[camera.pass];
  const TickCamera now = camera;
  if (last.valid) {
    // From the last tick's camera to this one's.
    std::memcpy(camera.view[0], last.view[1], sizeof(camera.view[0]));
    std::memcpy(camera.projection[0], last.projection[1], sizeof(camera.projection[0]));
    std::memcpy(camera.view_projection[0], last.view_projection[1],
                sizeof(camera.view_projection[0]));
  }
  last = now;
}

void TickBlend_ForgetDebugCamera() {
  g_debug_cameras.clear();
}

}  // namespace subtick
