// The game library's small runtime objects: the
// stopwatch over the performance counter, events and threads.

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace game {

// A stopwatch over the performance counter (vtable 0x82068EAC). Counts are
// the counter's ticks; a paused stopwatch reads its pause time as now.
struct Stopwatch {
  static constexpr uint32_t kVtable = 0x82068EAC;

  guest::u32_be vtable;
  uint8_t unknown_4[4];
  uint8_t available;  // The counter's frequency was read.
  uint8_t paused;
  uint8_t unknown_10[6];
  guest::be<int64_t> frequency;
  guest::be<int64_t> paused_at;  // 0 while running.
  guest::be<int64_t> lap_start;
  guest::be<int64_t> start;
  guest::be<int64_t> mark;
};
GUEST_OFFSET(Stopwatch, available, 8);
GUEST_OFFSET(Stopwatch, frequency, 16);
GUEST_OFFSET(Stopwatch, paused_at, 24);
GUEST_OFFSET(Stopwatch, mark, 48);
GUEST_SIZE(Stopwatch, 56);

// The stopwatch's virtual slots.
struct StopwatchSlots {
  static constexpr uint32_t kReset = 1;
  static constexpr uint32_t kResume = 2;
  static constexpr uint32_t kPause = 3;
  static constexpr uint32_t kStepPaused = 4;
  static constexpr uint32_t kSeconds = 5;
  static constexpr uint32_t kElapsedSeconds = 6;
  static constexpr uint32_t kLapSeconds = 7;
  static constexpr uint32_t kIsPaused = 8;
  static constexpr uint32_t kMark = 9;
  static constexpr uint32_t kSinceMark = 10;
};

void StopwatchConstruct(guest::Guest& g, Stopwatch* watch);
void StopwatchReset(guest::Guest& g, Stopwatch* watch);
void StopwatchResume(guest::Guest& g, Stopwatch* watch);
void StopwatchPause(guest::Guest& g, Stopwatch* watch);
void StopwatchStepPaused(Stopwatch* watch);
double StopwatchSeconds(guest::Guest& g, Stopwatch* watch);
double StopwatchElapsedSeconds(guest::Guest& g, Stopwatch* watch);
double StopwatchLapSeconds(guest::Guest& g, Stopwatch* watch);
void StopwatchMark(guest::Guest& g, Stopwatch* watch);
float StopwatchSinceMark(guest::Guest& g, Stopwatch* watch);

// An event: one handle word, -1 when there's none.
struct GameEvent {
  guest::i32_be handle;
};
GUEST_SIZE(GameEvent, 4);

// Creates an auto-reset event, not signaled. A failure prints and stops the game.
void EventCreate(guest::Guest& g, GameEvent* event);
// The handle closed (left as it was).
// CloseHandle's answer, or -1 with no handle.
uint32_t EventClose(guest::Guest& g, GameEvent* event);
// SetEvent's answer, or -1 with no handle.
uint32_t EventSignal(guest::Guest& g, GameEvent* event);
// True when the event was signaled within `*timeout` milliseconds.
bool EventWait(guest::Guest& g, GameEvent* event, const guest::u32_be* timeout);

// The base of threads and the objects that own them (its destructor leaves this vtable).
constexpr uint32_t kThreadOwnerBaseVtable = 0x82000ECC;
// The thread owner base's destructor (sub_82574130): `object` gets that vtable.
void ThreadOwnerBaseDestruct(uint32_t object);

// A thread (vtable 0x82069910): it runs its target's virtual 1.
struct GameThread {
  static constexpr uint32_t kVtable = 0x82069910;

  guest::u32_be vtable;
  guest::i32_be handle;  // -1 when there's none.
  guest::u32_be target;  // Its virtual 1 is the thread's body.
  guest::u32_be processor;
  guest::u32_be priority;  // 0 highest to 4 lowest.
};
GUEST_SIZE(GameThread, 20);

void ThreadConstruct(GameThread* thread);
void ThreadDestroy(GameThread* thread);
// Creates the thread suspended, sets its priority and processor, and resumes it;
// the resume's answer, or -1 when it couldn't be made. A null target runs the thread's own.
uint32_t ThreadBegin(guest::Guest& g, GameThread* thread, uint32_t target,
                     const guest::u32_be* processor, const guest::u32_be* priority);
// True once the thread has ended within `*timeout` (its handle closed), or when there's none.
bool ThreadJoin(guest::Guest& g, GameThread* thread, const guest::u32_be* timeout);
// Sleep for `*milliseconds` (Thread::Sleep).
void ThreadSleep(guest::Guest& g, const guest::u32_be* milliseconds);

}  // namespace game
