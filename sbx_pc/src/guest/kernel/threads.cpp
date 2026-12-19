// SBX's guest threads (threads.h).

#include "guest/kernel/threads.h"

#include "base/log.h"
#include "game/threads.h"
#include "guest/kernel/clock.h"
#include "guest/kernel/handles.h"
#include "guest/kernel/imports.h"
#include "guest/kernel/memory_link.h"
#include "guest/kernel/objects.h"
#include "guest/kernel/sync.h"
#include "guest/kernel/thread_link.h"
#include "guest/memory.h"
#include "system/call_table.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <condition_variable>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <process.h>
#include <windows.h>
#else
#include <pthread.h>
#endif

namespace guest::kernel::threads {

using game::KernelThread;
using game::ListLink;
using game::ProcessorBlock;

// SBX's record of a thread. The guest side (object, processor block, slots,
// stack) is the game's; this holds where they are and what the host needs.
// Its handles are in SBX's one table (handles.h).
struct Thread : handles::Object {
  Thread() : handles::Object(handles::Kind::kThread) {}

  uint8_t* base = nullptr;
  uint32_t object_block = 0;  // the object's header, then the object
  uint32_t processor_block = 0;
  uint32_t tls_block = 0;
  thread_link::Stack stack;
  uint32_t thread_id = 0;
  uint32_t startup = 0;
  uint32_t start = 0;
  uint32_t context = 0;
  HostEntry host_entry;
  int32_t host_priority = 0;
  PPCContext* ctx = nullptr;  // on the thread, once it runs

  // Under handles::Lock(): its host thread hasn't finished.
  bool running = false;

  // The suspend count is the object's byte; it changes under this lock.
  std::mutex suspend_lock;
  std::condition_variable resumed;

  bool Busy() const override { return running; }
  void FreeGuestSide() override;
};

namespace {

// The kernel's blocks: the object header ahead of every object.
constexpr uint32_t kObjectHeaderSize = 0x18;
constexpr uint32_t kObjectHeaderType = 0x10;  // the object's type (its object type record)
// The import slot the loader points at the kernel's thread object type.
constexpr uint32_t kThreadObjectTypeSlot = 0x820007EC;
// What ReXGlue's kernel writes into a new thread object.
constexpr uint16_t kTimeoutBlockResult = 0x0100;
constexpr uint16_t kTimeoutBlockType = 0x0201;
constexpr uint32_t kKernelStackBelowTop = 240;
constexpr uint32_t kMsrMask = 0xFDFFD7FF;
constexpr uint16_t kQueuedCallType = 18;
// The smallest stack, and the steps a requested size is rounded to. 256 KB:
// native code keeps the original's frames and adds its own callers' (a worker
// asking 16 KB had little room past the guard page).
constexpr uint32_t kSmallestStack = 0x40000;
constexpr uint32_t kStackStep = 0x1000;
// The hardware threads.
constexpr uint32_t kProcessors = 6;
// The interrupt level the queued-call lists' lock raises to.
constexpr uint8_t kDispatchLevel = 2;
// A host thread's own stack: generated code runs deep.
constexpr size_t kHostStackSize = 16u << 20;
// SBX's thread ids start here, clear of ReXGlue's own.
constexpr uint32_t kFirstThreadId = 0x100;
// Below the interrupted registers' stack pointer for a queued call's frame.
constexpr uint32_t kQueuedCallFrame = 0x70;

// Thrown by ExitCurrent, caught where the host thread began.
struct ThreadEnded {};

thread_local Thread* current = nullptr;

struct TerminateNotification {
  uint32_t routine;
  uint32_t priority;
};
std::mutex& NotificationLock() {
  static std::mutex lock;
  return lock;
}
std::vector<TerminateNotification>& Notifications() {
  static std::vector<TerminateNotification> list;
  return list;
}

KernelThread* ObjectFor(const Thread& thread) { return At<KernelThread>(thread.object); }

ThreadRef AsThread(const handles::ObjectRef& object) {
  if (object == nullptr || object->kind != handles::Kind::kThread) {
    return nullptr;
  }
  return std::static_pointer_cast<Thread>(object);
}

void FreeGuestBlocks(Thread& thread) {
  memory_link::FreeKernelBlock(thread.object_block);
  memory_link::FreeKernelBlock(thread.tls_block);
  memory_link::FreeKernelBlock(thread.processor_block);
  thread.object_block = thread.object = thread.tls_block = thread.processor_block = 0;
}

}  // namespace

void Thread::FreeGuestSide() { FreeGuestBlocks(*this); }

namespace {

// --- Guest lists (LIST_ENTRY) ---

ListLink* Link(uint32_t address) { return At<ListLink>(address); }

void InitList(ListLink& head) {
  head.next = AddressOf(&head);
  head.previous = AddressOf(&head);
}

void InsertTail(uint32_t head, uint32_t entry) {
  const uint32_t last = Link(head)->previous;
  Link(entry)->next = head;
  Link(entry)->previous = last;
  Link(last)->next = entry;
  Link(head)->previous = entry;
}

void RemoveEntry(uint32_t entry) {
  const uint32_t next = Link(entry)->next;
  const uint32_t previous = Link(entry)->previous;
  Link(previous)->next = next;
  Link(next)->previous = previous;
}

// A spin lock in guest memory taken at the dispatch level by the thread
// whose registers are `ctx` (its processor block owns it meanwhile).
class GuestSpinLock {
 public:
  GuestSpinLock(const PPCContext& ctx, uint32_t lock) : ctx_(ctx), lock_(lock) {
    level_ = RaiseInterruptLevel(ctx_, kDispatchLevel);
    AcquireSpinLock(ctx_, lock_);
  }
  ~GuestSpinLock() { Release(); }
  void Release() {
    if (held_) {
      ReleaseSpinLock(lock_);
      if (level_ < kDispatchLevel) {
        LowerInterruptLevel(ctx_, level_);
      }
      held_ = false;
    }
  }
  void Retake() {
    level_ = RaiseInterruptLevel(ctx_, kDispatchLevel);
    AcquireSpinLock(ctx_, lock_);
    held_ = true;
  }
  GuestSpinLock(const GuestSpinLock&) = delete;
  GuestSpinLock& operator=(const GuestSpinLock&) = delete;

 private:
  const PPCContext& ctx_;
  uint32_t lock_;
  uint8_t level_ = 0;
  bool held_ = true;
};

// --- Processors ---

// The processor for an affinity mask: its highest, or the next in turn for
// none, as ReXGlue's kernel picks them.
uint8_t ProcessorFor(uint8_t mask) {
  static std::atomic<uint32_t> next{0};
  if (mask == 0) {
    uint32_t seen = next.load();
    uint32_t chosen;
    do {
      chosen = (seen + 1) % kProcessors;
    } while (!next.compare_exchange_weak(seen, chosen));
    return uint8_t(chosen);
  }
  return uint8_t(7 - std::countl_zero(mask));
}

void SetProcessor(Thread& thread, uint8_t processor) {
  ObjectFor(thread)->current_processor = processor;
  At<ProcessorBlock>(thread.processor_block)->processor_number = processor;
}

// --- Calling guest code ---

// Through SBX's call table where it has the address, else ReXGlue's table.
void CallGuest(PPCContext& ctx, uint8_t* base, uint32_t address) {
  if (const sbx::call_table::Entry* entry = sbx::call_table::Find(address)) {
    entry->function(ctx, base);
    return;
  }
  if (PPCFunc* function = thread_link::SdkFunction(address)) {
    function(ctx, base);
    return;
  }
  SBX_LOG_ERROR("kernel: a thread's call to 0x{:08X}: no function there; the game can't go on",
                address);
  std::abort();
}

// Runs a queued call's routine (context, argument1, argument2) on registers
// of its own below the interrupted ones.
void RunQueuedRoutine(Thread& thread, uint32_t routine, uint32_t context, uint32_t argument1,
                      uint32_t argument2) {
  PPCContext side = *thread.ctx;
  side.r1.u64 = thread.ctx->r1.u32 - kQueuedCallFrame;
  side.r3.u64 = context;
  side.r4.u64 = argument1;
  side.r5.u64 = argument2;
  CallGuest(side, thread.base, routine);
}

// --- Queued calls ---

uint32_t UserList(const Thread& thread) { return AddressOf(&ObjectFor(thread)->apc_lists[1]); }

// Drops every queued call at the thread's end (no rundown routine runs: the
// ones queued here have none), and takes no more (as the console's kernel; a
// call queued to an ended thread would never run nor be freed).
void DropQueuedCalls(Thread& thread) {
  KernelThread* object = ObjectFor(thread);
  for (int mode = 1; mode >= 0; --mode) {
    const uint32_t head = AddressOf(&object->apc_lists[mode]);
    GuestSpinLock lock(*thread.ctx, AddressOf(&object->apc_lock));
    object->may_queue_apcs = 0;
    while (Link(head)->next != head) {
      const uint32_t link = Link(head)->next;
      const uint32_t record = link - uint32_t(offsetof(QueuedCall, link_next));
      QueuedCall* call = At<QueuedCall>(record);
      RemoveEntry(link);
      call->queued = 0;
      const bool ours = call->kernel_routine == QueuedCall::kNoKernelRoutine;
      lock.Release();
      if (ours) {
        memory_link::FreeKernelBlock(record);
      }
      lock.Retake();
    }
  }
}

// --- Making a thread ---

// The thread object as ReXGlue's kernel makes it.
void InitObject(Thread& thread, uint32_t process_address, uint32_t flags, uint32_t start) {
  KernelThread* object = ObjectFor(thread);
  const uint32_t self = thread.object;
  object->type = kThreadObject;
  object->suspend_count = (flags & kCreateSuspended) != 0 ? 1 : 0;
  object->timeout_list.next = self + 0x10;
  object->timeout_list.previous = self + 0x10;
  object->timeout_block.link.next = self + 0x20;
  object->timeout_block.link.previous = self + 0x20;
  object->timeout_block.thread = self;
  object->timeout_block.object = self + 0x18;
  object->timeout_block.result = kTimeoutBlockResult;
  object->timeout_block.type = kTimeoutBlockType;
  object->stack_base = thread.stack.top;
  object->stack_limit = thread.stack.limit;
  object->kernel_stack = thread.stack.top - kKernelStackBelowTop;
  object->tls_slots = thread.tls_block + At<KernelProcess>(process_address)->tls_data_size;
  object->state = 0;
  InitList(object->apc_lists[0]);
  InitList(object->apc_lists[1]);
  object->process = process_address;
  object->may_queue_apcs = 1;
  const uint32_t control = thread.processor_block + uint32_t(offsetof(ProcessorBlock, current_thread));
  object->processor_control = control;
  object->processor_control_copy = control;
  object->msr_mask = kMsrMask;
  object->stack_allocation = thread.stack.top;
  object->create_time = clock::SystemTime();
  InitList(object->timer_list);
  object->thread_id = thread.thread_id;
  object->start_address = start;
  InitList(object->list_154);
  object->last_error = 0;
  object->creation_flags = flags;
  object->unknown_17C = 1;
}

// Its processor block, as ReXGlue's kernel fills it.
void InitProcessorBlock(Thread& thread) {
  ProcessorBlock* block = At<ProcessorBlock>(thread.processor_block);
  block->tls_data = thread.tls_block;
  block->self = thread.processor_block;
  block->current_thread = ObjectFor(thread);
  block->processor_control =
      thread.processor_block + uint32_t(offsetof(ProcessorBlock, current_thread));
  block->interrupt_level = 0;
  block->stack_base = thread.stack.top;
  block->stack_limit = thread.stack.limit;
  block->dpc_active = 0;
}

// Links the thread into its process's list (under the list's spin lock, held
// by the new thread's processor block as ReXGlue's kernel does).
void LinkIntoProcess(Thread& thread, uint32_t process_address) {
  KernelThread* object = ObjectFor(thread);
  KernelProcess* process = At<KernelProcess>(process_address);
  object->process_type = process->process_type;
  object->process_type_copy = process->process_type;
  PPCContext owner{};
  owner.r13.u64 = thread.processor_block;
  GuestSpinLock lock(owner, AddressOf(&process->thread_list_lock));
  InsertTail(AddressOf(&process->thread_list_next), AddressOf(&object->process_link_next));
  process->thread_count = process->thread_count + 1;
}

// `owner` the registers whose processor block holds the list's lock.
void UnlinkFromProcess(Thread& thread, const PPCContext& owner) {
  KernelThread* object = ObjectFor(thread);
  KernelProcess* process = At<KernelProcess>(object->process);
  if (process == nullptr) {
    return;
  }
  GuestSpinLock lock(owner, AddressOf(&process->thread_list_lock));
  RemoveEntry(AddressOf(&object->process_link_next));
  process->thread_count = process->thread_count - 1;
}

// The host thread's life.
void Run(const ThreadRef& thread) {
  current = thread.get();
  PPCContext* ctx = thread_link::BindThreadState(thread->thread_id, thread->stack.top,
                                                 thread->processor_block);
  thread->ctx = ctx;
  ctx->fpscr.InitHost();
  HoldWhileSuspended();
  try {
    // Calls queued before it began, first (as ReXGlue's kernel runs them).
    RunUserCalls(*thread);
    uint32_t exit_code = 0;
    if (thread->host_entry) {
      thread->host_entry(*ctx, thread->base);
      exit_code = ctx->r3.u32;
    } else if (thread->startup != 0) {
      // The library's start-up runs the routine and ends the thread itself.
      ctx->r3.u64 = thread->start;
      ctx->r4.u64 = thread->context;
      CallGuest(*ctx, thread->base, thread->startup);
    } else {
      ctx->r3.u64 = thread->context;
      CallGuest(*ctx, thread->base, thread->start);
      exit_code = ctx->r3.u32;
    }
    ExitCurrent(exit_code);
  } catch (const ThreadEnded&) {
  }
  thread->ctx = nullptr;
  thread_link::ReleaseThreadState();
  current = nullptr;
  std::lock_guard lock(handles::Lock());
  thread->running = false;
  handles::FreeIfUnusedLocked(thread);
}

#ifdef _WIN32
unsigned __stdcall HostThreadEntry(void* start) {
  ThreadRef thread = std::move(*static_cast<ThreadRef*>(start));
  delete static_cast<ThreadRef*>(start);
  Run(thread);
  return 0;
}
#else
void* HostThreadEntry(void* start) {
  ThreadRef thread = std::move(*static_cast<ThreadRef*>(start));
  delete static_cast<ThreadRef*>(start);
  Run(thread);
  return nullptr;
}
#endif

bool StartHostThread(const ThreadRef& thread) {
  auto* start = new ThreadRef(thread);
#ifdef _WIN32
  const uintptr_t handle = _beginthreadex(nullptr, unsigned(kHostStackSize), HostThreadEntry, start,
                                          STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
  if (handle == 0) {
    delete start;
    return false;
  }
  ::CloseHandle(reinterpret_cast<HANDLE>(handle));
  return true;
#else
  pthread_attr_t attributes;
  pthread_attr_init(&attributes);
  pthread_attr_setstacksize(&attributes, kHostStackSize);
  pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
  pthread_t id;
  const int failed = pthread_create(&id, &attributes, HostThreadEntry, start);
  pthread_attr_destroy(&attributes);
  if (failed != 0) {
    delete start;
    return false;
  }
  return true;
#endif
}

// Makes a thread with a stack of `stack_size` (as given: ExCreateThread
// rounds first) in the process at `process_address`.
Created Make(const CreateParameters& parameters, uint32_t stack_size, uint32_t process_address) {
  static std::atomic<uint32_t> next_id{kFirstThreadId};
  Created created;
  auto thread = std::make_shared<Thread>();
  // With SBX's memory every guest thread runs on it, whoever starts it.
  Memory* sbx = SbxMemory();
  thread->base = sbx != nullptr ? sbx->base() : parameters.base;
  thread->startup = parameters.startup;
  thread->start = parameters.start;
  thread->context = parameters.context;
  thread->host_entry = parameters.host_entry;
  thread->thread_id = next_id.fetch_add(1);
  stack_size = std::max(stack_size, kSmallestStack);

  // In ReXGlue's order: the object, the stack, the slots, the processor block.
  thread->object_block = memory_link::AllocateKernelBlock(kObjectHeaderSize + sizeof(KernelThread));
  if (thread->object_block == 0) {
    SBX_LOG_WARN("kernel: no memory for a thread object");
    created.status = kStatusNoMemory;
    return created;
  }
  thread->object = thread->object_block + kObjectHeaderSize;
  *At<u32_be>(thread->object_block + kObjectHeaderType) = *At<u32_be>(kThreadObjectTypeSlot);
  if (!thread_link::AllocateStack(stack_size, &thread->stack)) {
    FreeGuestBlocks(*thread);
    created.status = kStatusNoMemory;
    return created;
  }
  const KernelProcess* process = At<KernelProcess>(process_address);
  const uint32_t data_size = process->tls_data_size;
  thread->tls_block = memory_link::AllocateKernelBlock(uint32_t(uint16_t(process->tls_slot_bytes)) +
                                                       data_size);
  thread->processor_block = memory_link::AllocateKernelBlock(sizeof(ProcessorBlock));
  if (thread->tls_block == 0 || thread->processor_block == 0) {
    SBX_LOG_WARN("kernel: no memory for a thread's local slots or processor block");
    thread_link::FreeStack(thread->stack);
    FreeGuestBlocks(*thread);
    created.status = kStatusNoMemory;
    return created;
  }
  if (data_size != 0 && process->tls_data_address != 0) {
    std::memcpy(Host(thread->tls_block), Host(process->tls_data_address),
                process->tls_raw_data_size);
  }

  InitObject(*thread, process_address, parameters.flags, parameters.start);
  LinkIntoProcess(*thread, process_address);
  InitProcessorBlock(*thread);
  if ((parameters.flags & 0x60) != 0) {
    thread->host_priority = (parameters.flags & 0x20) != 0 ? 1 : 0;
  }
  SetProcessor(*thread, ProcessorFor(uint8_t(parameters.flags >> 24)));

  {
    std::lock_guard lock(handles::Lock());
    created.handle = handles::AddLocked(thread);
    thread->running = true;
  }
  // The running thread holds a reference of its own until it ends.
  handles::Retain(*thread);
  created.object = thread->object;
  created.thread_id = thread->thread_id;
  created.thread = thread;
  if (!StartHostThread(thread)) {
    SBX_LOG_ERROR("kernel: the host wouldn't start a thread");
    PPCContext owner{};
    owner.r13.u64 = thread->processor_block;
    UnlinkFromProcess(*thread, owner);
    thread_link::FreeStack(thread->stack);
    {
      std::lock_guard lock(handles::Lock());
      thread->running = false;
    }
    handles::Release(created.handle);
    handles::Release(created.handle);
    created = {};
    created.status = kStatusNoMemory;
  }
  return created;
}

}  // namespace

bool On() { return Answers(Group::kThreads); }

Created Create(const CreateParameters& parameters) {
  uint32_t process = thread_link::TitleProcess();
  if ((parameters.flags & kCreateSystemThread) != 0) {
    SBX_LOG_WARN("kernel: the game makes a system thread");
    process = thread_link::SystemProcess();
  }
  uint32_t stack_size = parameters.stack_size != 0 ? parameters.stack_size : thread_link::ImageStackSize();
  stack_size = std::max(kSmallestStack, (stack_size + kStackStep - 1) & ~(kStackStep - 1));
  return Make(parameters, stack_size, process);
}

void ExitCurrent(uint32_t exit_code) {
  Thread* thread = current;
  if (thread == nullptr) {
    SBX_LOG_ERROR("kernel: a thread SBX didn't make ended as one of SBX's; the game can't go on");
    std::abort();
  }
  KernelThread* object = ObjectFor(*thread);
  object->terminated = 1;
  DropQueuedCalls(*thread);
  {
    std::lock_guard lock(DispatchLock());
    object->signal_state = 1;
    object->exit_status = exit_code;
  }
  WakeWaiters();
  UnlinkFromProcess(*thread, *thread->ctx);
  // The stack belongs to the thread's run, not its handles.
  thread_link::FreeStack(thread->stack);
  thread->stack = {};
  Dereference(*thread);
  throw ThreadEnded{};
}

Thread* Current() { return current; }

PPCContext& ContextOf(Thread& thread) { return *thread.ctx; }

uint32_t ObjectOf(const Thread& thread) { return thread.object; }

uint32_t IdOf(const Thread& thread) { return thread.thread_id; }

ThreadRef FromHandle(uint32_t handle) {
  if (handle == handles::kCurrentThreadHandle) {
    return current != nullptr ? std::static_pointer_cast<Thread>(current->shared_from_this())
                              : nullptr;
  }
  return AsThread(handles::Find(handle));
}

ThreadRef FromObject(uint32_t object) { return AsThread(handles::FromGuestObject(object)); }

uint32_t CurrentHandle() {
  if (current == nullptr) {
    return 0;
  }
  std::lock_guard lock(handles::Lock());
  return current->handles.empty() ? 0 : current->handles.front();
}

uint32_t Translate(uint32_t handle) {
  return handle == handles::kCurrentThreadHandle && current != nullptr ? CurrentHandle() : handle;
}

void Reference(Thread& thread) { handles::Retain(thread); }

void Dereference(Thread& thread) { handles::Unretain(thread); }

uint32_t Suspend(Thread& thread, uint32_t* previous) {
  std::unique_lock lock(thread.suspend_lock);
  KernelThread* object = ObjectFor(thread);
  *previous = object->suspend_count;
  object->suspend_count = uint8_t(object->suspend_count + 1);
  if (object->suspend_count == 0) {
    // Wrapped round: not suspended.
    return kStatusSuccess;
  }
  if (&thread == current) {
    thread.resumed.wait(lock, [&] { return object->suspend_count == 0; });
  } else if (thread.ctx != nullptr) {
    static std::atomic<bool> noted{false};
    if (!noted.exchange(true)) {
      SBX_LOG_WARN("kernel: thread {} suspended by another: it stops at its next wait or delay",
                   thread.thread_id);
    }
  }
  return kStatusSuccess;
}

uint32_t Resume(Thread& thread, uint32_t* previous) {
  {
    std::lock_guard lock(thread.suspend_lock);
    KernelThread* object = ObjectFor(thread);
    *previous = object->suspend_count;
    if (object->suspend_count > 0) {
      object->suspend_count = uint8_t(object->suspend_count - 1);
    }
  }
  thread.resumed.notify_all();
  return kStatusSuccess;
}

void HoldWhileSuspended() {
  Thread* thread = current;
  if (thread == nullptr) {
    return;
  }
  std::unique_lock lock(thread->suspend_lock);
  KernelThread* object = ObjectFor(*thread);
  thread->resumed.wait(lock, [&] { return object->suspend_count == 0; });
}

int32_t SetBasePriority(Thread& thread, int32_t increment) {
  const int32_t previous = thread.host_priority;
  thread.host_priority = increment;  // the next call's "before"
  ObjectFor(thread)->priority = uint8_t(std::clamp(increment, 0, 31));
  return previous;
}

uint32_t SetAffinity(Thread& thread, uint32_t affinity) {
  const uint32_t previous = 1u << ObjectFor(thread)->current_processor;
  SetProcessor(thread, ProcessorFor(uint8_t(affinity)));
  return previous;
}

bool QueueUserCall(const PPCContext& caller, Thread& thread, uint32_t routine, uint32_t context,
                   uint32_t argument1, uint32_t argument2) {
  const uint32_t record = memory_link::AllocateKernelBlock(sizeof(QueuedCall));
  if (record == 0) {
    SBX_LOG_WARN("kernel: no memory to queue a call to 0x{:08X}", routine);
    return false;
  }
  QueuedCall* call = At<QueuedCall>(record);
  call->thread = thread.object;
  call->kernel_routine = QueuedCall::kNoKernelRoutine;
  call->rundown_routine = QueuedCall::kNoRundownRoutine;
  call->routine = routine;
  call->type = kQueuedCallType;
  call->mode = routine != 0 ? 1 : 0;
  call->context = routine != 0 ? context : 0;
  call->queued = 0;

  KernelThread* object = ObjectFor(thread);
  bool queued = false;
  {
    GuestSpinLock lock(caller, AddressOf(&object->apc_lock));
    if (object->may_queue_apcs != 0) {
      call->argument1 = argument1;
      call->argument2 = argument2;
      InsertTail(AddressOf(&object->apc_lists[call->mode]),
                 record + uint32_t(offsetof(QueuedCall, link_next)));
      call->queued = 1;
      queued = true;
    }
  }
  if (!queued) {
    memory_link::FreeKernelBlock(record);
    SBX_LOG_WARN("kernel: thread {} has ended: its queued call to 0x{:08X} is dropped",
                 thread.thread_id, routine);
    return false;
  }
  WakeWaiters();
  return true;
}

bool HasUserCalls(const Thread& thread) {
  const KernelThread* object = ObjectFor(thread);
  const uint32_t head = UserList(thread);
  return Link(head)->next != head && object->apc_disable_count == 0;
}

bool RunUserCalls(Thread& thread) {
  KernelThread* object = ObjectFor(thread);
  const uint32_t head = UserList(thread);
  bool ran = false;
  GuestSpinLock lock(*thread.ctx, AddressOf(&object->apc_lock));
  while (Link(head)->next != head && object->apc_disable_count == 0) {
    const uint32_t link = Link(head)->next;
    const uint32_t record = link - uint32_t(offsetof(QueuedCall, link_next));
    QueuedCall* call = At<QueuedCall>(record);
    RemoveEntry(link);
    call->queued = 0;
    lock.Release();
    const uint32_t routine = call->routine;
    const uint32_t context = call->context;
    const uint32_t argument1 = call->argument1;
    const uint32_t argument2 = call->argument2;
    if (call->kernel_routine == QueuedCall::kNoKernelRoutine) {
      memory_link::FreeKernelBlock(record);
    }
    if (routine != 0) {
      RunQueuedRoutine(thread, routine, context, argument1, argument2);
    }
    ran = true;
    lock.Retake();
  }
  return ran;
}

void RegisterTerminateNotification(uint32_t routine, uint32_t priority, bool add) {
  std::lock_guard lock(NotificationLock());
  std::vector<TerminateNotification>& list = Notifications();
  if (add) {
    list.push_back({routine, priority});
    return;
  }
  auto found = std::find_if(list.begin(), list.end(),
                            [&](const TerminateNotification& n) { return n.routine == routine; });
  if (found != list.end()) {
    list.erase(found);
  }
}

Created StartMainThread(uint8_t* base, HostEntry entry) {
  CreateParameters parameters;
  parameters.base = base;
  parameters.start = thread_link::ImageEntryPoint();
  parameters.flags = kCreateSuspended;
  parameters.host_entry = std::move(entry);
  // The image's stack size as it stands (ExCreateThread's rounding isn't
  // the launch's).
  Created created = Make(parameters, thread_link::ImageStackSize(), thread_link::TitleProcess());
  if (created.status == kStatusSuccess) {
    uint32_t previous = 0;
    Resume(*created.thread, &previous);
  }
  return created;
}

uint32_t WaitForExit(Thread& thread) {
  const uint32_t object = thread.object;
  WaitForObjects(&object, 1, true, nullptr);
  return ObjectFor(thread)->exit_status;
}

}  // namespace guest::kernel::threads
