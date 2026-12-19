// What SBX's threads take from the title and SBX's memory (thread_link.cpp):
// the process records, the image's stack size and entry point (title.cpp),
// the stacks (guest/memory.h), and each host thread's guest registers.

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

// The calling host thread's guest registers: r1 the stack's top, r13 the
// processor block, the rest zero. Release them on the same thread before it
// ends.
PPCContext* BindThreadState(uint32_t thread_id, uint32_t stack_top, uint32_t processor_block);
void ReleaseThreadState();

}  // namespace guest::kernel::thread_link
