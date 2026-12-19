// The game's start-up (xstart): what the main thread does from its first
// instruction, as C++ in the original's order (start_up.h).
//
// --sbx_start_up (off by default) runs it in place of the recompiled xstart:
// on the main guest thread SBX makes with --sbx_kernel_threads on (the cut's
// step 4: the SDK's main thread then only waits for it), else on the main
// thread the SDK makes. --native_start_up (on) makes the steps under it native
// while the recompiled xstart still runs them.

#include "game/start_up.h"

#include "base/log.h"
#include "base/settings.h"
#include "game/system_library.h"
#include "game/threads.h"

#ifdef SBX_KERNEL_IMPORTS
#include "guest/kernel/threads.h"
#endif

#include <cstdlib>

SBX_SETTING_BOOL(native_start_up, true, "Overrides", "System",
                 "The C runtime's start-up, the static initializers and the run-time error "
                 "messages.");
SBX_SETTING_BOOL(sbx_start_up, false, "Overrides", "System",
                 "SBX's start-up runs the game's main thread from its first step (in place of "
                 "the recompiled xstart); with sbx_kernel_threads on, on a main thread SBX makes.");

namespace game::start_up {

namespace {

using guest::At;
using guest::u32_be;

// The atexit table's ends: -1 until __onexitinit makes the table.
constexpr uint32_t kExitTableBegin = 0x8297A774, kExitTableEnd = 0x8297A770;
// The kernel's command line (an import slot: the loader points it at the
// text).
constexpr uint32_t kCommandLineSlot = 0x820007DC;
// Set when the game takes its arguments from the command line (0 in SBX's
// image: main gets none).
constexpr uint32_t kUseCommandLine = 0x82955D28;
// The float conversions' set-up: a read-only pointer _cinit calls when set.
constexpr uint32_t kFloatSetUpPointer = 0x8206F17C;
// "main returned %d\n" for the debugger.
constexpr uint32_t kMainReturnedText = 0x82013090;
// xstart's frame and where it keeps main's arguments: the argument pointers
// (16 at most, then two zero words) and their text.
constexpr uint32_t kFrameSize = 496;
constexpr uint32_t kArgumentPointers = 112;
constexpr uint32_t kArgumentText = 192;
constexpr int kMostArguments = 16;
// The debug monitor's request when the heap can't be made.
constexpr uint32_t kMonitorNoHeap = 2;
// HalReturnToFirmware's "back to the dashboard".
constexpr uint32_t kReturnToDashboard = 1;

u32_be& Word(uint32_t address) { return *At<u32_be>(address); }

bool IsArgumentSpace(char c) { return c == ' ' || c == '\t'; }

// Splits the command line into words in xstart's frame, as the original:
// spaces and tabs separate words (each one skipped also writes a 0 to the
// text), double quotes group and are dropped, at most 17 words are taken.
// main's argc; `*argv` the pointers' address.
uint32_t SplitCommandLine(uint32_t frame, uint32_t* argv) {
  uint32_t slot = frame + kArgumentPointers;
  *argv = slot;
  uint32_t count = 0;
  uint32_t read = CommandLine();
  if (read != 0) {
    uint32_t write = frame + kArgumentText;
    char c = char(*At<uint8_t>(read));
    while (true) {
      while (IsArgumentSpace(c)) {
        read++;
        *At<uint8_t>(write++) = 0;
        c = char(*At<uint8_t>(read));
      }
      if (c == 0) {
        break;
      }
      count++;
      bool quoted = false;
      Word(slot) = write;
      slot += 4;
      while (true) {
        if (c == '"') {
          quoted = !quoted;
        } else {
          *At<uint8_t>(write++) = uint8_t(c);
        }
        read++;
        c = char(*At<uint8_t>(read));
        if (c == 0 || (!quoted && IsArgumentSpace(c))) {
          break;
        }
      }
      if (c == 0 || int32_t(count) > kMostArguments) {
        break;
      }
    }
    *At<uint8_t>(write) = 0;
  }
  Word(slot) = 0;
  Word(slot + 4) = 0;
  return count;
}

#ifdef SBX_KERNEL_IMPORTS
// The cut's step 4: with SBX's threads, SBX makes the game's main guest thread
// itself (the image's stack size and entry point, its local slots, a thread
// object and handle of SBX's) and runs the start-up on it. The SDK still
// launches its own main thread; that one only waits here for SBX's to end.
// The main thread's exit status.
uint32_t RunOnSbxMainThread(uint8_t* base) {
  namespace threads = guest::kernel::threads;
  threads::Created main = threads::StartMainThread(base, [](PPCContext& ctx, uint8_t* thread_base) {
    Guest g(ctx, thread_base);
    RunGame(g);
  });
  if (main.status != 0) {
    SBX_LOG_ERROR("start-up: SBX couldn't make the main thread (0x{:08X}); the game can't go on",
                  main.status);
    std::abort();
  }
  SBX_LOG_INFO("start-up: the game runs on SBX's main thread (id {})", main.thread_id);
  return threads::WaitForExit(*main.thread);
}
#endif

}  // namespace

uint32_t CommandLine() { return Word(kCommandLineSlot); }

void SetUpHeapOrQuit(Guest& g) {
  if (g.Call(sub_82295628) != 0) {  // the process heap's set-up
    return;
  }
  const uint32_t monitor = Word(Word(kernel::kDebugMonitorSlot));
  if (monitor != 0) {
    g.CallAddress(Word(monitor + kernel::kDebugMonitorRoutine), kMonitorNoHeap, 0u);
  }
  g.Call(__imp__HalReturnToFirmware, kReturnToDashboard);  // Xbox kernel
}

uint32_t RunCheckedInitializerTable(Guest& g, uint32_t begin, uint32_t end) {
  uint32_t result = 0;
  for (uint32_t entry = begin; entry < end && result == 0; entry += 4) {
    const uint32_t function = Word(entry);
    if (function != 0) {
      result = g.CallAddress(function);
    }
  }
  return result;
}

void RunInitializerTable(Guest& g, uint32_t begin, uint32_t end) {
  for (uint32_t entry = begin; entry < end; entry += 4) {
    const uint32_t function = Word(entry);
    if (function == 0 || function == 0xFFFFFFFFu) {
      continue;
    }
    if (const static_init::Entry* entry = static_init::Find(function)) {
      static_init::Run(g, *entry);
    } else {
      g.CallAddress(function);
    }
  }
}

uint32_t RunSystemInitializers(Guest& g) {
  return RunCheckedInitializerTable(g, kSystemInitializers, kSystemInitializersEnd);
}

uint32_t RunRuntimeInitializers(Guest& g) {
  const uint32_t float_set_up = Word(kFloatSetUpPointer);
  if (float_set_up != 0) {
    g.CallAddress(float_set_up);
  }
  const uint32_t result =
      RunCheckedInitializerTable(g, kRuntimeInitializers, kRuntimeInitializersEnd);
  if (result != 0) {
    return result;
  }
  RunInitializerTable(g, kStaticInitializers, kStaticInitializersEnd);
  return 0;
}

void RunGame(Guest& g) {
  guest::StackFrame frame(g.ctx, kFrameSize);
  Word(kExitTableEnd) = 0xFFFFFFFFu;
  Word(kExitTableBegin) = 0xFFFFFFFFu;
  SetUpHeapOrQuit(g);
  threads::CallThreadNotifyRoutines(g, 1);
  if (system_library::CheckPal50()) {
    g.Call(__imp__XamLoaderTerminateTitle);  // a PAL console at 50 Hz: refused
  }
  crt::InitThreads(g);
  RunSystemInitializers(g);
  RunRuntimeInitializers(g);
  uint32_t argc = 0;
  uint32_t argv = 0;
  if (Word(kUseCommandLine) != 0) {
    argc = SplitCommandLine(frame.Local(0), &argv);
  }
  const uint32_t result = g.Call(sub_82090108, argc, argv, 0u);  // main
  g.Call(sub_8258FD78);                                          // _cexit
  g.Call(__imp__DbgPrint, kMainReturnedText, result);
  g.Call(__imp__XamLoaderTerminateTitle);
}

}  // namespace game::start_up

// The overrides

#define SBX_START_UP_FALLBACK(name) \
  REX_FUNC_PROLOGUE();              \
  if (!SBX_GET(native_start_up)) {  \
    __imp__##name(ctx, base);       \
    return;                         \
  }                                 \
  guest::Guest g(ctx, base);

namespace start_up = game::start_up;

// xstart: the main thread's entry point.
extern "C" REX_FUNC(xstart) {
  REX_FUNC_PROLOGUE();
  if (!SBX_GET(sbx_start_up)) {
    __imp__xstart(ctx, base);
    return;
  }
#ifdef SBX_KERNEL_IMPORTS
  if (guest::kernel::threads::On() && guest::kernel::threads::Current() == nullptr) {
    ctx.r3.u64 = start_up::RunOnSbxMainThread(base);
    return;
  }
#endif
  guest::Guest g(ctx, base);
  start_up::RunGame(g);
}

// The process heap's set-up, or back to the dashboard.
extern "C" REX_FUNC(sub_82295700) {
  SBX_START_UP_FALLBACK(sub_82295700)
  start_up::SetUpHeapOrQuit(g);
}

// The system library's initializers: 0 when all ran.
extern "C" REX_FUNC(sub_822954E0) {
  SBX_START_UP_FALLBACK(sub_822954E0)
  ctx.r3.u64 = start_up::RunSystemInitializers(g);
}

// _cinit (r3 unused): 0 when all ran.
extern "C" REX_FUNC(sub_82295400) {
  SBX_START_UP_FALLBACK(sub_82295400)
  ctx.r3.u64 = start_up::RunRuntimeInitializers(g);
}

// GetCommandLineA
extern "C" REX_FUNC(sub_822953F0) {
  SBX_START_UP_FALLBACK(sub_822953F0)
  ctx.r3.u64 = start_up::CommandLine();
}

// _cexit: the exit functions, then back (doexit(0, 0, 1)).
extern "C" REX_FUNC(sub_8258FD78) {
  SBX_START_UP_FALLBACK(sub_8258FD78)
  g.Call(sub_8258FC08, 0u, 0u, 1u);  // doexit
}
