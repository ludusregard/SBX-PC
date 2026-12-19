// The threads' link to ReXGlue (thread_link.h): the only file of SBX's
// threads that names ReXGlue's runtime. With --sbx_memory the records,
// stacks and image values are SBX's (title.cpp, guest/memory.h); ReXGlue's
// per-thread state stays bound for its answers that still run. In the build
// with SBX's own main() (SBX_OWN_MAIN) ReXGlue's runtime isn't made: every
// answer here is SBX's and the file names nothing of ReXGlue's.

#include "guest/kernel/thread_link.h"

#include "game/memory_page_ops.h"
#include "guest/kernel/title.h"
#include "guest/memory.h"

#ifndef SBX_OWN_MAIN
#include "game/memory.h"
#include "game/memory_sdk_space.h"

#include <rex/runtime.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/kernel_state.h>
#include <rex/system/thread_state.h>
#include <rex/system/user_module.h>
#include <rex/system/xmemory.h>
#include <rex/system/xthread.h>
#endif

#include <memory>

namespace guest::kernel::thread_link {

#ifdef SBX_OWN_MAIN

// SBX's memory is made before any guest thread (app/main.cpp).

namespace {

constexpr uint8_t kStackFill = 0xBE;

// The registers guest code runs on, one set a host thread: r1 the stack's
// top, r13 the processor block, the rest zero (as ReXGlue's per-thread state
// starts them).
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

// The function table SBX filled (title.cpp): every function, the import
// thunks among them.
PPCFunc* SdkFunction(uint32_t address) { return title::TableFunction(address); }

bool OnSdkThread() { return false; }

#else  // !SBX_OWN_MAIN

namespace {

// What a new stack is filled with.
constexpr uint8_t kStackFill = 0xBE;

rex::system::KernelState* Kernel() { return rex::system::kernel_state(); }

thread_local std::unique_ptr<rex::runtime::ThreadState> bound_state;

}  // namespace

uint32_t TitleProcess() {
  return SbxMemory() != nullptr ? title::TitleProcess() : Kernel()->GetTitleProcess();
}

uint32_t SystemProcess() {
  return SbxMemory() != nullptr ? title::SystemProcess() : Kernel()->GetSystemProcess();
}

uint32_t ImageStackSize() {
  if (SbxMemory() != nullptr) {
    return title::StackSize();
  }
  auto module = Kernel()->GetExecutableModule();
  return module ? module->stack_size() : 0;
}

uint32_t ImageEntryPoint() {
  if (SbxMemory() != nullptr) {
    return title::EntryPoint();
  }
  auto module = Kernel()->GetExecutableModule();
  return module ? module->entry_point() : 0;
}

bool AllocateStack(uint32_t size, Stack* stack) {
  game::memory::page_ops::StackPages pages;
  bool made;
  if (Memory* sbx = SbxMemory()) {
    game::memory::page_ops::SbxSpace space{*sbx};
    made = game::memory::page_ops::AllocateStack(space, size, kStackFill, &pages);
  } else {
    game::memory::page_ops::SdkSpace space{*game::memory::GuestMemory()};
    made = game::memory::page_ops::AllocateStack(space, size, kStackFill, &pages);
  }
  if (!made) {
    return false;
  }
  stack->allocation = pages.allocation;
  stack->limit = pages.limit;
  stack->top = pages.top;
  return true;
}

void FreeStack(const Stack& stack) {
  if (Memory* sbx = SbxMemory()) {
    game::memory::page_ops::SbxSpace space{*sbx};
    game::memory::page_ops::FreeStack(space, stack.allocation);
    return;
  }
  game::memory::page_ops::SdkSpace space{*game::memory::GuestMemory()};
  game::memory::page_ops::FreeStack(space, stack.allocation);
}

PPCContext* BindThreadState(uint32_t thread_id, uint32_t stack_top, uint32_t processor_block) {
  bound_state = std::make_unique<rex::runtime::ThreadState>(thread_id, stack_top, processor_block,
                                                            game::memory::GuestMemory());
  rex::runtime::ThreadState::Bind(bound_state.get());
  return bound_state->context();
}

void ReleaseThreadState() {
  rex::runtime::ThreadState::Bind(nullptr);
  bound_state.reset();
}

PPCFunc* SdkFunction(uint32_t address) {
  rex::Runtime* runtime = rex::Runtime::instance();
  if (runtime == nullptr || runtime->function_dispatcher() == nullptr) {
    return nullptr;
  }
  return runtime->function_dispatcher()->GetFunction(address);
}

bool OnSdkThread() { return rex::system::XThread::IsInThread(); }

#endif  // SBX_OWN_MAIN

}  // namespace guest::kernel::thread_link
