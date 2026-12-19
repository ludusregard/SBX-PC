// SBX's guest threads (--sbx_kernel_threads): every thread the game makes is a
// host thread of SBX's with a guest stack, a processor block (r13) and a
// thread object in guest memory, laid out as ReXGlue's kernel lays them out,
// and a handle in SBX's own range.
//
// - Creation (ExCreateThread): the stack from guest memory's stack range, a
//   guard page each side, filled with 0xBE; the thread object, its processor
//   block and its local slots from the kernel's blocks; linked into its
//   process's thread list (ReXGlue's title process while ReXGlue still makes
//   threads of its own). The start routine runs through SBX's call table
//   where it has an entry, else ReXGlue's function table.
// - Handles: in SBX's one table (handles.h), counted as ReXGlue counts them.
// - Exit (ExTerminateThread, or the start routine returning): its queued calls
//   are dropped, the object is signalled under the dispatch lock (waits on it
//   end), it leaves the process's list, the stack goes back; the object, block
//   and slots go when the last handle and reference do.
// - Queued calls (APCs) go in the thread object's user list in guest memory
//   and run at the thread's alertable waits and delays.
// - Suspension: a thread made suspended waits before its first step; a thread
//   that suspends itself waits until another resumes it; another running
//   thread stops at its next wait or delay (the console stops it at once).
//
// While ReXGlue is linked each thread also carries ReXGlue's per-thread state
// (thread_link.h), so ReXGlue's answers that still run find its registers.

#pragma once

#include "guest.h"
#include "game/guest_types.h"

#include <cstdint>
#include <functional>
#include <memory>

namespace guest::kernel::threads {

// ExCreateThread's flags: made suspended; in the system process; the thread
// object in place of a handle; the top byte an affinity mask (0: any).
constexpr uint32_t kCreateSuspended = 0x1;
constexpr uint32_t kCreateSystemThread = 0x2;
constexpr uint32_t kCreateReturnsObject = 0x80;

// A queued call (KAPC), as ReXGlue's kernel keeps them in guest memory.
struct QueuedCall {
  static constexpr uint32_t kNoKernelRoutine = 0xF00DFF00;
  static constexpr uint32_t kNoRundownRoutine = 0xF00DFF01;

  uint16_t type;  // 18, in the host's byte order as ReXGlue's kernel keeps it
  uint8_t mode;        // 1: user mode
  uint8_t queued;
  guest::u32_be thread;
  guest::u32_be link_next;
  guest::u32_be link_previous;
  guest::u32_be kernel_routine;
  guest::u32_be rundown_routine;
  guest::u32_be routine;
  guest::u32_be context;
  guest::u32_be argument1;
  guest::u32_be argument2;
};
GUEST_SIZE(QueuedCall, 40);

// SBX's record of one of its threads.
struct Thread;
using ThreadRef = std::shared_ptr<Thread>;

// Whether SBX makes and answers the threads (the setting, with sync and TLS
// on; read once).
bool On();

// A function the main thread runs in place of a start routine.
using HostEntry = std::function<void(PPCContext& ctx, uint8_t* base)>;

struct CreateParameters {
  uint8_t* base = nullptr;   // guest memory
  uint32_t stack_size = 0;   // 0: the image's
  uint32_t startup = 0;      // XapiThreadStartup: runs (start, context); 0 for none
  uint32_t start = 0;        // the start routine
  uint32_t context = 0;      // its argument
  uint32_t flags = 0;        // ExCreateThread's
  HostEntry host_entry;      // the main thread's start-up, in place of `start`
};

struct Created {
  uint32_t status = 0;
  uint32_t handle = 0;
  uint32_t object = 0;
  uint32_t thread_id = 0;
  ThreadRef thread;
};

// ExCreateThread: a status; with success the handle (one reference), the
// object and the id.
Created Create(const CreateParameters& parameters);

// ExTerminateThread on the calling SBX thread: doesn't return.
[[noreturn]] void ExitCurrent(uint32_t exit_code);

// The calling thread's record, null on a thread SBX didn't make.
Thread* Current();
// Its registers (the context guest code runs on).
PPCContext& ContextOf(Thread& thread);
uint32_t ObjectOf(const Thread& thread);
uint32_t IdOf(const Thread& thread);

// The thread behind one of SBX's handles (or the pseudo handle on an SBX
// thread); null for any other handle or object.
ThreadRef FromHandle(uint32_t handle);
// The thread whose object is at `object`; null when it isn't one of SBX's.
ThreadRef FromObject(uint32_t object);
// The calling SBX thread's first handle (what ReXGlue's kernel gives for the
// pseudo handle), 0 when it has none left.
uint32_t CurrentHandle();
// The pseudo handle on an SBX thread as its first handle; any other handle
// as it is.
uint32_t Translate(uint32_t handle);

// A reference (ObReferenceObjectByHandle, the running thread's own): a count
// on the thread's first handle (handles.h). The object, block and slots go
// with the last handle once the thread has ended.
void Reference(Thread& thread);
void Dereference(Thread& thread);

// NtSuspendThread / NtResumeThread: the count before. Suspending the calling
// thread waits until another resumes it.
uint32_t Suspend(Thread& thread, uint32_t* previous);
uint32_t Resume(Thread& thread, uint32_t* previous);
// The calling SBX thread waits here while another thread has suspended it.
void HoldWhileSuspended();

// KeSetBasePriorityThread: the thread's host priority before (ReXGlue's
// answer: 1 for a thread made with flag 0x20 among 0x60, else 0); the object's
// priority byte becomes the increment held to 0-31.
int32_t SetBasePriority(Thread& thread, int32_t increment);
// KeSetAffinityThread: the processor's bit before; the thread moves to the
// highest processor of the mask (the next in turn for none).
uint32_t SetAffinity(Thread& thread, uint32_t affinity);

// Queued calls. QueueUserCall adds one to the thread's user list (false when
// the thread takes none); `caller` is the calling thread's registers (its
// processor block owns the list's lock meanwhile).
bool QueueUserCall(const PPCContext& caller, Thread& thread, uint32_t routine, uint32_t context,
                   uint32_t argument1, uint32_t argument2);
bool HasUserCalls(const Thread& thread);
// Runs the calling thread's user calls (at an alertable wait); true when any ran.
bool RunUserCalls(Thread& thread);

// ExRegisterTitleTerminateNotification: kept, as ReXGlue keeps them, for the
// title's end (no routine runs: the title ends with the process).
void RegisterTerminateNotification(uint32_t routine, uint32_t priority, bool add);

// --- The main thread (the cut's step 4) ---

// SBX's main guest thread: the image's stack size and entry point, made
// suspended and resumed as ReXGlue makes its own; runs `entry`.
Created StartMainThread(uint8_t* base, HostEntry entry);
// Waits for an SBX thread to end; its exit status.
uint32_t WaitForExit(Thread& thread);

}  // namespace guest::kernel::threads
