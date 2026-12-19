// The threads' link to ReXGlue (thread_link.cpp): what SBX's threads still
// take from it until the cut. With --sbx_memory the process records, the
// image's stack size and entry point and the stacks are SBX's (title.cpp,
// guest/memory.h); otherwise the process records are ReXGlue's title and
// system processes (its own threads are listed there too), the image's values
// come from the module it loaded and the stacks from its guest memory. Either
// way each SBX thread carries ReXGlue's per-thread state so ReXGlue's answers
// that still run on it (the device and audio driver calls) find the thread's
// registers.

#pragma once

#include "guest.h"

#include <cstdint>

namespace guest::kernel::thread_link {

// The process records (KernelProcess) in guest memory.
uint32_t TitleProcess();
uint32_t SystemProcess();

// The image's default stack size and entry point.
uint32_t ImageStackSize();
uint32_t ImageEntryPoint();

// A guest stack in the stack range (0x70000000-0x7F000000): `size` rounded up
// to the range's page, a no-access guard page below and above, filled with
// 0xBE. `limit` is its lowest usable address, `top` one past its highest.
struct Stack {
  uint32_t allocation = 0;
  uint32_t limit = 0;
  uint32_t top = 0;
};
bool AllocateStack(uint32_t size, Stack* stack);
void FreeStack(const Stack& stack);

// ReXGlue's per-thread state for the calling host thread: its registers are
// the ones guest code runs on (r1 the stack's top, r13 the processor block).
// Release it on the same thread before it ends.
PPCContext* BindThreadState(uint32_t thread_id, uint32_t stack_top, uint32_t processor_block);
void ReleaseThreadState();

// ReXGlue's function for a guest address (the start routines SBX's call table
// hasn't), or null.
PPCFunc* SdkFunction(uint32_t address);

// Whether the calling thread is one of ReXGlue's.
bool OnSdkThread();

}  // namespace guest::kernel::thread_link
