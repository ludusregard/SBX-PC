// The game library's small runtime objects: the
// stopwatch over the performance counter, events and threads. The system
// calls under them (the counter, CreateEvent, CreateThread, the waits) stay
// with the system layer.

#include "game/platform_objects.h"

#include "base/settings.h"
#include "game/files.h"
#include "game/memory.h"
#include "game/model_animation.h"
#include "game/threads.h"
#include "game/xapi.h"

namespace game {

namespace {

using guest::At;
using guest::Guest;
using guest::i32_be;
using guest::u32_be;

constexpr float kNoTimeFloat = -1.0f;  // 0x82001BD8
constexpr double kNoTime = -1.0;       // 0x8201C298

// QueryPerformanceCounter and QueryPerformanceFrequency write their answer to
// the caller's frame (+80 of a 112-byte frame).
constexpr uint32_t kCounterFrame = 112;
constexpr uint32_t kCounterLocal = 80;

int64_t QueryCounter(Guest& g) {
  guest::StackFrame frame(g.ctx, kCounterFrame);
  const uint32_t value = frame.Local(kCounterLocal);
  game::xapi::PerformanceCounter(At<guest::be<int64_t>>(value));  // QueryPerformanceCounter
  return *At<guest::be<int64_t>>(value);
}

// A paused stopwatch's now is its pause time.
int64_t Now(Guest& g, const Stopwatch* watch) {
  const int64_t paused_at = watch->paused_at;
  return paused_at != 0 ? paused_at : QueryCounter(g);
}

double Seconds(int64_t ticks, int64_t frequency) { return double(ticks) / double(frequency); }

}  // namespace

void StopwatchConstruct(Guest& g, Stopwatch* watch) {
  watch->vtable = Stopwatch::kVtable;
  watch->paused_at = 0;
  watch->paused = 1;
  watch->lap_start = 0;
  watch->start = 0;
  watch->available = 0;
  watch->frequency = 0;
  guest::StackFrame frame(g.ctx, kCounterFrame);
  const uint32_t value = frame.Local(kCounterLocal);
  const bool read = game::xapi::PerformanceFrequency(g, At<guest::be<int64_t>>(value)) != 0;  // QueryPerformanceFrequency
  watch->frequency = *At<guest::be<int64_t>>(value);
  watch->available = read ? 1 : 0;
}

void StopwatchReset(Guest& g, Stopwatch* watch) {
  if (watch->available == 0) {
    return;
  }
  const int64_t now = Now(g, watch);
  watch->start = now;
  watch->lap_start = now;
  watch->paused_at = 0;
  watch->paused = 0;
}

// The time spent paused is taken out of the elapsed time.
void StopwatchResume(Guest& g, Stopwatch* watch) {
  if (watch->available == 0) {
    return;
  }
  const int64_t now = QueryCounter(g);
  if (watch->paused != 0) {
    watch->start = int64_t(watch->start) - int64_t(watch->paused_at) + now;
  }
  watch->lap_start = now;
  watch->paused_at = 0;
  watch->paused = 0;
}

void StopwatchPause(Guest& g, Stopwatch* watch) {
  if (watch->available == 0 || watch->paused != 0) {
    return;
  }
  const int64_t now = Now(g, watch);
  watch->paused_at = now;
  watch->lap_start = now;
  watch->paused = 1;
}

// A paused stopwatch moved on by a tenth of a second.
void StopwatchStepPaused(Stopwatch* watch) {
  if (watch->available == 0) {
    return;
  }
  watch->paused_at = int64_t(watch->paused_at) + int64_t(watch->frequency) / 10;
}

double StopwatchSeconds(Guest& g, Stopwatch* watch) {
  if (watch->available == 0) {
    return kNoTime;
  }
  return Seconds(Now(g, watch), watch->frequency);
}

double StopwatchElapsedSeconds(Guest& g, Stopwatch* watch) {
  if (watch->available == 0) {
    return kNoTime;
  }
  return Seconds(Now(g, watch) - int64_t(watch->start), watch->frequency);
}

// The time since the last lap, which starts a new one.
double StopwatchLapSeconds(Guest& g, Stopwatch* watch) {
  if (watch->available == 0) {
    return kNoTime;
  }
  const int64_t now = Now(g, watch);
  const int64_t lap = now - int64_t(watch->lap_start);
  watch->lap_start = now;
  return Seconds(lap, watch->frequency);
}

void StopwatchMark(Guest& g, Stopwatch* watch) { watch->mark = Now(g, watch); }

float StopwatchSinceMark(Guest& g, Stopwatch* watch) {
  if (watch->available == 0) {
    return kNoTimeFloat;
  }
  return float(Seconds(Now(g, watch) - int64_t(watch->mark), watch->frequency));
}

// ---- Events

constexpr uint32_t kSourceLineFormat = 0x82068E1C;  // "%s(%d):"
constexpr uint32_t kEventSource = 0x820698F8;       // ".\Src\Gpl\GPL_Event.cpp"
constexpr uint32_t kEventFailed = 0x820698DC;       // "Create Failed of Event.\n"

void EventCreate(Guest& g, GameEvent* event) {
  event->handle = -1;
  const int32_t handle = int32_t(threads::CreateEvent(g, 0, 0, 0));  // CreateEvent
  event->handle = handle;
  if (handle == 0 || handle == -1) {
    event->handle = -1;
    DebugPrintf(g, kSourceLineFormat, kEventSource, 13);  // the debug print
    DebugPrintf(g, kEventFailed);
    // The original stops here with a write to address 0.
    *reinterpret_cast<volatile uint32_t*>(guest::Host(0)) = 0;
  }
}

uint32_t EventClose(Guest& g, GameEvent* event) {
  if (event->handle == -1) {
    return uint32_t(-1);
  }
  return game::files::CloseAnyHandle(g, int32_t(event->handle));  // CloseHandle
}

uint32_t EventSignal(Guest& g, GameEvent* event) {
  if (event->handle == -1) {
    return uint32_t(-1);
  }
  return threads::SetEvent(g, int32_t(event->handle));  // SetEvent
}

bool EventWait(Guest& g, GameEvent* event, const u32_be* timeout) {
  if (event->handle == -1) {
    return false;
  }
  return threads::WaitForObject(g, int32_t(event->handle), uint32_t(*timeout), 0) == 0;  // WaitForSingleObject
}

// ---- Threads

namespace {

constexpr uint32_t kThreadStart = 0x825739E0;  // The thread procedure (ThreadRun).
constexpr uint32_t kCreateSuspended = 4;

// The priorities 0 to 4, highest first (THREAD_PRIORITY_HIGHEST to _LOWEST).
constexpr int32_t kThreadPriorities[] = {2, 1, 0, -1, -2};

}  // namespace

void ThreadConstruct(GameThread* thread) {
  thread->target = 0;
  thread->vtable = GameThread::kVtable;
  thread->handle = -1;
  thread->processor = 0;
  thread->priority = 2;
}

// The thread's handle isn't closed (Join closes it); the owner base's destructor leaves its vtable.
void ThreadDestroy(GameThread* thread) { thread->vtable = kThreadOwnerBaseVtable; }

uint32_t ThreadBegin(Guest& g, GameThread* thread, uint32_t target, const u32_be* processor,
                     const u32_be* priority) {
  thread->target = target != 0 ? target : guest::AddressOf(thread);
  thread->processor = *processor;
  thread->priority = *priority;
  const int32_t handle = int32_t(threads::CreateThread(g, 0, kThreadStart, guest::AddressOf(thread), // CreateThread
                                        kCreateSuspended, threads::kAnyProcessor, 0));
  thread->handle = handle;
  if (handle == -1) {
    return uint32_t(handle);
  }
  // The original indexes a five-word table on its frame: a priority past 4 reads
  // the frame's other words (the game's are 0 to 4); here it's normal.
  const uint32_t index = thread->priority;
  threads::SetThreadPriority(g, handle, index < 5 ? kThreadPriorities[index] : 0);  // SetThreadPriority
  threads::SetThreadProcessor(g, int32_t(thread->handle), uint32_t(thread->processor));  // XSetThreadProcessor
  return threads::ResumeThread(g, int32_t(thread->handle));  // ResumeThread
}

bool ThreadJoin(Guest& g, GameThread* thread, const u32_be* timeout) {
  if (thread->handle == -1) {
    return true;
  }
  if (threads::WaitForObject(g, int32_t(thread->handle), uint32_t(*timeout), 0) != 0) {  // WaitForSingleObject
    return false;
  }
  game::files::CloseAnyHandle(g, int32_t(thread->handle));  // CloseHandle
  thread->handle = -1;
  return true;
}

void ThreadSleep(Guest& g, const u32_be* milliseconds) {
  threads::Sleep(g, uint32_t(*milliseconds), 0);  // Sleep
}

}  // namespace game

namespace {

using game::GameEvent;
using game::GameThread;
using game::Stopwatch;
using guest::AddressOf;
using guest::At;
using guest::Guest;
using guest::u32_be;

}  // namespace

#define SBX_PLATFORM_OBJECTS_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                    \
  Guest g(ctx, base);

// ---- Stopwatch: r3 the stopwatch

extern "C" GUEST_FUNC(sub_82572B38) {  // Stopwatch::Stopwatch
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_82572B38)
  Stopwatch* watch = At<Stopwatch>(ctx.r3.u32);
  game::StopwatchConstruct(g, watch);
  ctx.r3.u64 = AddressOf(watch);
}

extern "C" GUEST_FUNC(sub_82572BB8) {  // Stopwatch::~Stopwatch
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_82572BB8)
  At<Stopwatch>(ctx.r3.u32)->vtable = Stopwatch::kVtable;
}

// Slot 0, the deleting destructor: r4 the flags.
extern "C" GUEST_FUNC(sub_82572FE0) {
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_82572FE0)
  const uint32_t watch = ctx.r3.u32;
  At<Stopwatch>(watch)->vtable = Stopwatch::kVtable;
  if ((ctx.r4.u32 & 1) != 0) {
    game::memory::OperatorDelete(g, watch);  // operator delete
  }
  ctx.r3.u64 = watch;
}

extern "C" GUEST_FUNC(sub_82572BC8) {  // Slot 1: Reset
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_82572BC8)
  game::StopwatchReset(g, At<Stopwatch>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82572D08) {  // Slot 2: Resume
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_82572D08)
  game::StopwatchResume(g, At<Stopwatch>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82572D78) {  // Slot 3: Pause
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_82572D78)
  game::StopwatchPause(g, At<Stopwatch>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82572DE0) {  // Slot 4: StepPaused
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_82572DE0)
  game::StopwatchStepPaused(At<Stopwatch>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82572E28) {  // Slot 5: Seconds
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_82572E28)
  ctx.f1.f64 = game::StopwatchSeconds(g, At<Stopwatch>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82572EB0) {  // Slot 6: ElapsedSeconds
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_82572EB0)
  ctx.f1.f64 = game::StopwatchElapsedSeconds(g, At<Stopwatch>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82572F40) {  // Slot 7: LapSeconds
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_82572F40)
  ctx.f1.f64 = game::StopwatchLapSeconds(g, At<Stopwatch>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82572FD8) {  // Slot 8: IsPaused
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_82572FD8)
  ctx.r3.u64 = At<Stopwatch>(ctx.r3.u32)->paused;
}

extern "C" GUEST_FUNC(sub_82572C28) {  // Slot 9: Mark
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_82572C28)
  game::StopwatchMark(g, At<Stopwatch>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82572C70) {  // Slot 10: SinceMark
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_82572C70)
  ctx.f1.f64 = double(game::StopwatchSinceMark(g, At<Stopwatch>(ctx.r3.u32)));
}

// ---- Events: r3 the event

extern "C" GUEST_FUNC(sub_82573858) {  // Event::Event
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_82573858)
  GameEvent* event = At<GameEvent>(ctx.r3.u32);
  game::EventCreate(g, event);
  ctx.r3.u64 = AddressOf(event);
}

extern "C" GUEST_FUNC(sub_825738F0) {  // Event::~Event
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_825738F0)
  ctx.r3.u64 = game::EventClose(g, At<GameEvent>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82573908) {  // Event::Signal
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_82573908)
  ctx.r3.u64 = game::EventSignal(g, At<GameEvent>(ctx.r3.u32));
}

// Event::Wait: r4 the timeout's address; 1 when signaled.
extern "C" GUEST_FUNC(sub_82573920) {
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_82573920)
  ctx.r3.u64 = game::EventWait(g, At<GameEvent>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

// ---- Threads: r3 the thread

extern "C" GUEST_FUNC(sub_82573A18) {  // Thread::Thread
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_82573A18)
  game::ThreadConstruct(At<GameThread>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_82573960) {  // Thread::~Thread
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_82573960)
  game::ThreadDestroy(At<GameThread>(ctx.r3.u32));
}

// Slot 0, the deleting destructor: r4 the flags.
extern "C" GUEST_FUNC(sub_82573A48) {
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_82573A48)
  const uint32_t thread = ctx.r3.u32;
  game::ThreadDestroy(At<GameThread>(thread));
  if ((ctx.r4.u32 & 1) != 0) {
    game::memory::OperatorDelete(g, thread);  // operator delete
  }
  ctx.r3.u64 = thread;
}

// The thread owner base's destructor: its vtable.
void game::ThreadOwnerBaseDestruct(uint32_t object) { At<u32_be>(object)[0] = kThreadOwnerBaseVtable; }
extern "C" GUEST_FUNC(sub_82574130) {
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_82574130)
  game::ThreadOwnerBaseDestruct(ctx.r3.u32);
}

// Thread::Begin: r4 the target, r5 the processor's address, r6 the priority's.
extern "C" GUEST_FUNC(sub_82573AA8) {
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_82573AA8)
  ctx.r3.u64 = game::ThreadBegin(g, At<GameThread>(ctx.r3.u32), ctx.r4.u32,
                                 At<u32_be>(ctx.r5.u32), At<u32_be>(ctx.r6.u32));
}

// Thread::Join: r4 the timeout's address; 1 once ended.
extern "C" GUEST_FUNC(sub_82573970) {
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_82573970)
  ctx.r3.u64 = game::ThreadJoin(g, At<GameThread>(ctx.r3.u32), At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

// Thread::Sleep: r4 the milliseconds' address (Sleep, which stays with the system layer).
extern "C" GUEST_FUNC(sub_82574140) {
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_82574140)
  game::ThreadSleep(g, At<u32_be>(ctx.r4.u32));
}

// The thread procedure: r3 the thread; its target's virtual 1, then 0.
extern "C" GUEST_FUNC(sub_825739E0) {
  SBX_PLATFORM_OBJECTS_FALLBACK(sub_825739E0)
  const GameThread* thread = At<GameThread>(ctx.r3.u32);
  g.CallVirtual(At<u32_be>(thread->target), 1);  // the thread's body
  ctx.r3.u64 = 0;
}
