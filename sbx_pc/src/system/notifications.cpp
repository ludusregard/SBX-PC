// SBX's system notifications (see notifications.h).

#include "system/notifications.h"

#include <deque>
#include <mutex>
#include <utility>
#include <vector>

namespace sbx::notifications {
namespace {

struct Listener {
  bool open = false;
  uint64_t mask = 0;
  uint32_t max_version = 0;
  std::deque<std::pair<uint32_t, uint32_t>> queue;  // id, data
};

struct State {
  std::mutex lock;
  std::vector<Listener> listeners;  // By handle; closed ones stay in place.
  bool start_up_sent = false;
};

State& Get() {
  static State state;
  return state;
}

uint32_t Area(uint32_t id) { return (id >> 25) & 0x3F; }
uint32_t Version(uint32_t id) { return (id >> 16) & 0x1FF; }

void Queue(Listener& listener, uint32_t id, uint32_t data) {
  if ((listener.mask & (uint64_t(1) << Area(id))) == 0 || Version(id) > listener.max_version) {
    return;
  }
  listener.queue.emplace_back(id, data);
}

Listener* Find(State& state, uint32_t handle) {
  if (handle < kHandleBase || (handle - kHandleBase) % 4 != 0) {
    return nullptr;
  }
  const uint32_t index = (handle - kHandleBase) / 4;
  if (index >= state.listeners.size() || !state.listeners[index].open) {
    return nullptr;
  }
  return &state.listeners[index];
}

}  // namespace

uint32_t CreateListener(uint64_t mask, uint32_t max_version) {
  State& state = Get();
  std::lock_guard hold(state.lock);
  if (state.listeners.size() >= (0xFFFFFFFFu - kHandleBase) / 4) {
    return 0;
  }
  Listener& listener = state.listeners.emplace_back();
  listener.open = true;
  listener.mask = mask;
  listener.max_version = max_version;
  if (!state.start_up_sent && (mask & kSystemArea) != 0) {
    state.start_up_sent = true;
    Queue(listener, kSystemUi, 1);
    Queue(listener, kSystemUi, 0);
    Queue(listener, kSignInChanged, 1);
    Queue(listener, kSignInChanged, 1);
    Queue(listener, kInputDevicesChanged, 0);
    Queue(listener, kInputDevicesChanged, 0);
    Queue(listener, kInputDeviceConfigChanged, 0);
    Queue(listener, kInputDeviceConfigChanged, 0);
  }
  return kHandleBase + uint32_t(state.listeners.size() - 1) * 4;
}

bool GetNext(uint32_t handle, uint32_t only, uint32_t* id, uint32_t* data) {
  *id = 0;
  *data = 0;
  State& state = Get();
  std::lock_guard hold(state.lock);
  Listener* listener = Find(state, handle);
  if (listener == nullptr) {
    return false;
  }
  for (auto it = listener->queue.begin(); it != listener->queue.end(); ++it) {
    if (only != 0 && it->first != only) {
      continue;
    }
    *id = it->first;
    *data = it->second;
    listener->queue.erase(it);
    return true;
  }
  return false;
}

void Broadcast(uint32_t id, uint32_t data) {
  State& state = Get();
  std::lock_guard hold(state.lock);
  for (Listener& listener : state.listeners) {
    if (listener.open) {
      Queue(listener, id, data);
    }
  }
}

bool CloseListener(uint32_t handle) {
  State& state = Get();
  std::lock_guard hold(state.lock);
  Listener* listener = Find(state, handle);
  if (listener == nullptr) {
    return false;
  }
  listener->open = false;
  listener->queue.clear();
  return true;
}

void ResetForTest() {
  State& state = Get();
  std::lock_guard hold(state.lock);
  state.listeners.clear();
  state.start_up_sent = false;
}

}  // namespace sbx::notifications
