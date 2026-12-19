// Command lists handed from the game's thread to the render thread: whether a
// logic pass recorded each, and its camera.

#include "renderer/renderer.h"
#include "subtick/car_transforms.h"
#include "subtick/frame_pacer.h"
#include "subtick/tick_tags.h"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <mutex>

namespace renderer {

namespace {
// g_lists: any thread, under g_lists_mutex.
struct HandedList {
  bool logic_pass;
  ListCamera camera;
  std::shared_ptr<const subtick::TickListInfo> tick_info;
};
std::mutex g_lists_mutex;
std::deque<HandedList> g_lists;
bool g_replaying_logic_list = true;
ListCamera g_replaying_camera;  // render thread
uint64_t g_lists_missing = 0, g_lists_queued_most = 0;
}  // namespace

void Renderer_OnListHandedOver(bool logic_pass, const ListCamera& camera,
                               std::shared_ptr<const subtick::TickListInfo> tick_info) {
  subtick::GetFramePacer().OnListHandedOver(logic_pass);
  ListCamera noted = camera;
  noted.amount = subtick::CarTransforms_Progress();
  noted.tick = subtick::GetFramePacer().TicksReleased();
  noted.tick_cut = subtick::CarTransforms_CameraCutThisTick();
  std::lock_guard lock(g_lists_mutex);
  g_lists.push_back({logic_pass, noted, std::move(tick_info)});
}

void Renderer_OnReplayStart() {
  std::lock_guard lock(g_lists_mutex);
  g_lists_queued_most = std::max<uint64_t>(g_lists_queued_most, g_lists.size());
  if (g_lists.empty()) {
    // Not handed over by WaitForFrame: taken as a logic pass's.
    g_lists_missing++;
    g_replaying_logic_list = true;
    g_replaying_camera = {};
    subtick::TickTags_SetReplaying(nullptr);
    return;
  }
  g_replaying_logic_list = g_lists.front().logic_pass;
  g_replaying_camera = g_lists.front().camera;
  subtick::TickTags_SetReplaying(std::move(g_lists.front().tick_info));
  g_lists.pop_front();
}

bool Renderer_ReplayingLogicList() {
  return g_replaying_logic_list;
}

ListCamera Renderer_ReplayingCamera() {
  return g_replaying_camera;
}

bool Renderer_ReplayingInRace() {
  return g_replaying_camera.in_race;
}

void Renderer_SetReplayingBetweenTicks(const ListCamera& camera) {
  g_replaying_logic_list = false;
  g_replaying_camera = camera;
}

void Renderer_TakeListStats(uint64_t& missing, uint64_t& most) {
  std::lock_guard lock(g_lists_mutex);
  missing = g_lists_missing;
  most = g_lists_queued_most;
  g_lists_missing = g_lists_queued_most = 0;
}

}  // namespace renderer
