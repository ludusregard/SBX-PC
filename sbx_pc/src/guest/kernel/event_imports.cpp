// The game's events and timers by handle (--sbx_kernel_handles): NtCreateEvent,
// NtSetEvent, NtClearEvent, NtCreateTimer, NtSetTimerEx, NtCancelTimer.
//
// Each object is in guest memory, as the kernel makes it (the object header,
// then the KEVENT or KTIMER), with a handle in SBX's table (handles.h); its
// state is its header's, so SBX's waits (sync.h) serve it by handle
// (NtWaitForSingleObjectEx) and by address (KeWaitForSingleObject after
// ObReferenceObjectByHandle). The answers are ReXGlue's:
// - an event's type is notification for 0, synchronization for anything
//   else; NtSetEvent's previous state is always 1;
// - a named object of the same kind is opened (one more count on its first
//   handle, STATUS_OBJECT_NAME_EXISTS); a name that's taken isn't given again;
// - a timer due at a negative time is relative (100 ns steps), at a positive
//   one an absolute system time; setting one clears its state; at its time it
//   is signalled (and every period after), and its routine (argument, the
//   system time's low and high words) is queued to the thread that set it;
//   a resumed timer isn't set (STATUS_TIMER_RESUME_IGNORED); NtCancelTimer's
//   state is always 0.
// A handle ReXGlue's table still holds goes to ReXGlue; any other handle gets
// STATUS_INVALID_HANDLE, as ReXGlue answers a dead one.

#include "base/log.h"
#include "game/threads.h"
#include "guest/kernel/clock.h"
#include "guest/kernel/handle_link.h"
#include "guest/kernel/handles.h"
#include "guest/kernel/imports.h"
#include "guest/kernel/memory_link.h"
#include "guest/kernel/objects.h"
#include "guest/kernel/sync.h"
#include "guest/kernel/threads.h"

#include <chrono>
#include <condition_variable>
#include <cstring>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <thread>

namespace guest::kernel {

namespace {

using handles::Kind;
using handles::ObjectRef;

// Where the object is in its block: after the object header.
constexpr uint32_t kObjectHeaderSize = sizeof(ObjectHeader);

// A new object's block, zeroed (as ReXGlue's kernel makes its objects), with
// its type's record in the header.
uint32_t AllocateObject(uint32_t object_size, uint32_t type_record) {
  const uint32_t size = kObjectHeaderSize + object_size;
  const uint32_t block = memory_link::AllocateKernelBlock(size);
  if (block != 0) {
    std::memset(Host(block), 0, size);
    At<ObjectHeader>(block)->type = type_record;
  }
  return block;
}

void WriteWord(uint32_t address, uint32_t value) {
  if (address != 0) {
    *At<u32_be>(address) = value;
  }
}

// The name in OBJECT_ATTRIBUTES, empty for none.
std::string NameIn(uint32_t attributes) {
  if (attributes == 0) {
    return {};
  }
  const uint32_t name = At<game::ObjectAttributes>(attributes)->name;
  if (name == 0) {
    return {};
  }
  const game::CountedString* text = At<game::CountedString>(name);
  if (text->length == 0 || text->text == 0) {
    return {};
  }
  return std::string(At<char>(text->text), uint16_t(text->length));
}

// The live object of SBX's at `handle` if it is of `kind`.
ObjectRef OfKind(uint32_t handle, Kind kind) {
  ObjectRef object = handles::Find(handle);
  return object != nullptr && object->kind == kind ? object : nullptr;
}

// Whether ReXGlue answers a call by handle: it holds the object. Said once
// per import when it happens on one of SBX's threads.
bool ToSdk(uint32_t handle, const char* import, const PPCContext& ctx) {
  if (handles::IsSbxHandle(handle) || !handle_link::SdkHolds(handle)) {
    return false;
  }
  if (threads::Current() != nullptr) {
    handle_link::NoteSdkAnswer(import, uint32_t(ctx.lr));
  }
  return true;
}

// Opens a named object of `kind` as ReXGlue does: one more count on its
// first handle, which goes to `handle_out`.
bool OpenNamed(const std::string& name, Kind kind, uint32_t handle_out) {
  if (name.empty()) {
    return false;
  }
  ObjectRef existing = handles::FindNamed(name, kind);
  if (existing == nullptr) {
    return false;
  }
  if (handle_out != 0) {
    handles::Retain(*existing);
    std::lock_guard lock(handles::Lock());
    WriteWord(handle_out, existing->handles.empty() ? 0 : existing->handles.front());
  }
  return true;
}

// Lists a new object with its first handle (and its name).
uint32_t AddObject(const ObjectRef& object, const std::string& name) {
  std::lock_guard lock(handles::Lock());
  const uint32_t handle = handles::AddLocked(object);
  handles::NameLocked(object, name);
  return handle;
}

// ---------------------------------------------------------------- events

struct Event : handles::Object {
  Event() : handles::Object(Kind::kEvent) {}
  uint32_t block = 0;
  void FreeGuestSide() override {
    memory_link::FreeKernelBlock(block);
    block = 0;
  }
};

// NtCreateEvent (handle*, attributes, type, initial state).
void AnswerCreateEvent(PPCContext& ctx, uint8_t*) {
  const uint32_t handle_out = ctx.r3.u32;
  const uint32_t attributes = ctx.r4.u32;
  const uint32_t type = ctx.r5.u32;
  const uint32_t initial = ctx.r6.u32;
  const std::string name = NameIn(attributes);
  if (OpenNamed(name, Kind::kEvent, handle_out)) {
    ctx.r3.u64 = kStatusObjectNameExists;
    return;
  }
  auto event = std::make_shared<Event>();
  event->block = AllocateObject(sizeof(DispatcherHeader), handle_link::EventObjectType());
  if (event->block == 0) {
    SBX_LOG_ERROR("kernel: no memory for an event; the game can't go on");
    std::abort();
  }
  event->object = event->block + kObjectHeaderSize;
  DispatcherHeader* header = At<DispatcherHeader>(event->object);
  header->type = type == 0 ? kNotificationEvent : kSynchronizationEvent;
  header->signal_state = initial != 0 ? 1 : 0;
  const uint32_t handle = AddObject(event, name);
  WriteWord(handle_out, handle);
  ctx.r3.u64 = kStatusSuccess;
}

// NtSetEvent (handle, previous state*).
void AnswerSetEvent(PPCContext& ctx, uint8_t* base) {
  const uint32_t handle = ctx.r3.u32;
  if (ToSdk(handle, "NtSetEvent", ctx)) {
    static constinit SdkImport sdk{"NtSetEvent"};
    sdk.Get()(ctx, base);
    return;
  }
  ObjectRef event = OfKind(handle, Kind::kEvent);
  if (event == nullptr) {
    ctx.r3.u64 = kStatusInvalidHandle;
    return;
  }
  const handles::Use use(event);
  if (event->object == 0) {
    ctx.r3.u64 = kStatusInvalidHandle;
    return;
  }
  WriteWord(ctx.r4.u32, SetEvent(event->object));
  ctx.r3.u64 = kStatusSuccess;
}

// NtClearEvent (handle).
void AnswerClearEvent(PPCContext& ctx, uint8_t* base) {
  const uint32_t handle = ctx.r3.u32;
  if (ToSdk(handle, "NtClearEvent", ctx)) {
    static constinit SdkImport sdk{"NtClearEvent"};
    sdk.Get()(ctx, base);
    return;
  }
  ObjectRef event = OfKind(handle, Kind::kEvent);
  if (event == nullptr) {
    ctx.r3.u64 = kStatusInvalidHandle;
    return;
  }
  const handles::Use use(event);
  if (event->object == 0) {
    ctx.r3.u64 = kStatusInvalidHandle;
    return;
  }
  ResetEvent(event->object);
  ctx.r3.u64 = kStatusSuccess;
}

// ---------------------------------------------------------------- timers

struct Timer : handles::Object {
  Timer() : handles::Object(Kind::kTimer) {}
  uint32_t block = 0;
  // Under TimerLock(): the setting in force (a new one, a cancel or the
  // object's end make the scheduled firing stale).
  uint64_t generation = 0;
  uint32_t period_ms = 0;
  uint32_t routine = 0;
  uint32_t argument = 0;
  threads::ThreadRef thread;  // the thread that set it, for its routine
  void FreeGuestSide() override;
};

std::mutex& TimerLock() {
  static std::mutex lock;
  return lock;
}

// The timers' host thread: fires each timer at its time.
class TimerService {
 public:
  static TimerService& Get() {
    static TimerService* service = new TimerService();  // runs for the process's life
    return *service;
  }

  // Under TimerLock().
  void ScheduleLocked(const std::shared_ptr<Timer>& timer, std::chrono::steady_clock::time_point due) {
    due_.emplace(due, Due{timer, timer->generation});
    wake_.notify_all();
  }

 private:
  struct Due {
    std::shared_ptr<Timer> timer;
    uint64_t generation;
  };

  TimerService() {
    // The queued routines' lists are locked by a processor block: the
    // service's own, at the passive level.
    processor_block_ = memory_link::AllocateKernelBlock(sizeof(game::ProcessorBlock));
    std::thread([this] { Run(); }).detach();
  }

  void Run() {
    std::unique_lock lock(TimerLock());
    for (;;) {
      if (due_.empty()) {
        wake_.wait(lock);
        continue;
      }
      const auto next = due_.begin()->first;
      if (std::chrono::steady_clock::now() < next) {
        wake_.wait_until(lock, next);
        continue;
      }
      Due due = std::move(due_.begin()->second);
      due_.erase(due_.begin());
      if (due.generation != due.timer->generation) {
        continue;  // set again, cancelled or gone
      }
      if (due.timer->period_ms != 0) {
        ScheduleLocked(due.timer, next + std::chrono::milliseconds(due.timer->period_ms));
      }
      const uint32_t routine = due.timer->routine;
      const uint32_t argument = due.timer->argument;
      threads::ThreadRef thread = due.timer->thread;
      lock.unlock();
      Fire(due.timer, routine, argument, thread);
      lock.lock();
    }
  }

  void Fire(const std::shared_ptr<Timer>& timer, uint32_t routine, uint32_t argument,
            const threads::ThreadRef& thread) {
    const handles::Use use(timer);
    if (timer->object == 0) {
      return;
    }
    {
      std::lock_guard lock(DispatchLock());
      At<DispatcherHeader>(timer->object)->signal_state = 1;
    }
    WakeWaiters();
    if (routine != 0 && thread != nullptr) {
      const uint64_t time = clock::SystemTime();
      PPCContext caller{};
      caller.r13.u64 = processor_block_;
      threads::QueueUserCall(caller, *thread, routine, argument, uint32_t(time),
                             uint32_t(time >> 32));
    }
  }

  std::multimap<std::chrono::steady_clock::time_point, Due> due_;
  std::condition_variable wake_;
  uint32_t processor_block_ = 0;
};

void Timer::FreeGuestSide() {
  {
    std::lock_guard lock(TimerLock());
    generation++;
    thread = nullptr;
  }
  memory_link::FreeKernelBlock(block);
  block = 0;
}

// NtCreateTimer (handle*, attributes, type: 0 notification, 1 synchronization).
void AnswerCreateTimer(PPCContext& ctx, uint8_t*) {
  const uint32_t handle_out = ctx.r3.u32;
  const uint32_t attributes = ctx.r4.u32;
  const uint32_t type = ctx.r5.u32;
  const std::string name = NameIn(attributes);
  if (OpenNamed(name, Kind::kTimer, handle_out)) {
    ctx.r3.u64 = kStatusObjectNameExists;
    return;
  }
  if (type > 1) {
    SBX_LOG_ERROR("kernel: NtCreateTimer of type {} from 0x{:08X}; the game can't go on", type,
                  uint32_t(ctx.lr));
    std::abort();
  }
  auto timer = std::make_shared<Timer>();
  timer->block = AllocateObject(sizeof(KernelTimer), handle_link::TimerObjectType());
  if (timer->block == 0) {
    SBX_LOG_ERROR("kernel: no memory for a timer; the game can't go on");
    std::abort();
  }
  timer->object = timer->block + kObjectHeaderSize;
  DispatcherHeader* header = At<DispatcherHeader>(timer->object);
  header->type = type == 0 ? kNotificationTimer : kSynchronizationTimer;
  header->signal_state = 0;
  const uint32_t handle = AddObject(timer, name);
  WriteWord(handle_out, handle);
  ctx.r3.u64 = kStatusSuccess;
}

using i64_be = guest::be<int64_t>;

// NtSetTimerEx (handle, due time*, routine, mode, argument, resume, period
// in ms, unused).
void AnswerSetTimer(PPCContext& ctx, uint8_t* base) {
  const uint32_t handle = ctx.r3.u32;
  if (ToSdk(handle, "NtSetTimerEx", ctx)) {
    static constinit SdkImport sdk{"NtSetTimerEx"};
    sdk.Get()(ctx, base);
    return;
  }
  const int64_t due_time = *At<i64_be>(ctx.r4.u32);
  const uint32_t routine = ctx.r5.u32;
  const uint32_t argument = ctx.r7.u32;
  const uint32_t resume = ctx.r8.u32;
  const uint32_t period_ms = ctx.r9.u32;
  auto timer = std::static_pointer_cast<Timer>(OfKind(handle, Kind::kTimer));
  if (timer == nullptr) {
    ctx.r3.u64 = kStatusInvalidHandle;
    return;
  }
  if (resume != 0) {
    ctx.r3.u64 = kStatusTimerResumeIgnored;
    return;
  }
  threads::Thread* setter = threads::Current();
  if (routine != 0 && setter == nullptr) {
    SBX_LOG_ERROR("kernel: NtSetTimerEx with a routine from a thread ReXGlue made (0x{:08X}); "
                  "the game can't go on",
                  uint32_t(ctx.lr));
    std::abort();
  }
  const handles::Use use(timer);
  if (timer->object == 0) {
    ctx.r3.u64 = kStatusInvalidHandle;
    return;
  }
  const auto due = clock::Deadline(due_time);
  std::lock_guard lock(TimerLock());
  timer->generation++;
  timer->period_ms = period_ms;
  timer->routine = routine;
  timer->argument = argument;
  timer->thread = setter != nullptr && routine != 0 ? threads::FromHandle(handles::kCurrentThreadHandle)
                                                    : nullptr;
  {
    std::lock_guard dispatch(DispatchLock());
    At<DispatcherHeader>(timer->object)->signal_state = 0;
  }
  TimerService::Get().ScheduleLocked(timer, due);
  ctx.r3.u64 = kStatusSuccess;
}

// NtCancelTimer (handle, current state*).
void AnswerCancelTimer(PPCContext& ctx, uint8_t* base) {
  const uint32_t handle = ctx.r3.u32;
  if (ToSdk(handle, "NtCancelTimer", ctx)) {
    static constinit SdkImport sdk{"NtCancelTimer"};
    sdk.Get()(ctx, base);
    return;
  }
  auto timer = std::static_pointer_cast<Timer>(OfKind(handle, Kind::kTimer));
  if (timer != nullptr) {
    std::lock_guard lock(TimerLock());
    timer->generation++;
  }
  WriteWord(ctx.r4.u32, 0);
  ctx.r3.u64 = timer != nullptr ? kStatusSuccess : kStatusInvalidHandle;
}

}  // namespace
}  // namespace guest::kernel

using guest::kernel::Group;

SBX_KERNEL_IMPORT(NtCreateEvent, Group::kHandles, guest::kernel::AnswerCreateEvent)
SBX_KERNEL_IMPORT(NtSetEvent, Group::kHandles, guest::kernel::AnswerSetEvent)
SBX_KERNEL_IMPORT(NtClearEvent, Group::kHandles, guest::kernel::AnswerClearEvent)
SBX_KERNEL_IMPORT(NtCreateTimer, Group::kHandles, guest::kernel::AnswerCreateTimer)
SBX_KERNEL_IMPORT(NtSetTimerEx, Group::kHandles, guest::kernel::AnswerSetTimer)
SBX_KERNEL_IMPORT(NtCancelTimer, Group::kHandles, guest::kernel::AnswerCancelTimer)
