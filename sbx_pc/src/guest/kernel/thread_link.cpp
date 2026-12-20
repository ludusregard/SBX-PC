// What SBX's threads take from the title and SBX's memory (thread_link.h).
// SBX's memory is made before any guest thread (app/main.cpp).

#include "guest/kernel/thread_link.h"

#include "game/memory_page_ops.h"
#include "guest/kernel/title.h"
#include "guest/memory.h"

#include <memory>

namespace guest::kernel::thread_link {

namespace {

constexpr uint8_t kStackFill = 0xBE;

// The registers guest code runs on, one set a host thread: r1 the stack's
// top, r13 the processor block, the rest zero.
struct BoundRegisters {
  alignas(64) PPCContext context{};
};
thread_local std::unique_ptr<BoundRegisters> bound_registers;

}  // namespace

uint32_t TitleProcess() { return title::TitleProcess(); }
uint32_t SystemProcess() { return title::SystemProcess(); }
uint32_t ImageStackSize() { return title::StackSize(); }
uint32_t ImageEntryPoint() { return title::EntryPoint(); }

bool AllocateStack(uint32_t size, Stack* stack) {
  game::memory::page_ops::StackPages pages;
  game::memory::page_ops::SbxSpace space{*SbxMemory()};
  if (!game::memory::page_ops::AllocateStack(space, size, kStackFill, &pages)) {
    return false;
  }
  stack->allocation = pages.allocation;
  stack->limit = pages.limit;
  stack->top = pages.top;
  return true;
}

void FreeStack(const Stack& stack) {
  game::memory::page_ops::SbxSpace space{*SbxMemory()};
  game::memory::page_ops::FreeStack(space, stack.allocation);
}

PPCContext* BindThreadState(uint32_t thread_id, uint32_t stack_top, uint32_t processor_block) {
  (void)thread_id;
  bound_registers = std::make_unique<BoundRegisters>();
  PPCContext* ctx = &bound_registers->context;
  ctx->r1.u64 = stack_top;
  ctx->r13.u64 = processor_block;
  return ctx;
}

void ReleaseThreadState() { bound_registers.reset(); }

}  // namespace guest::kernel::thread_link
