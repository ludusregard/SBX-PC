// SBX's thread local slots: KeTlsAlloc, KeTlsFree,
// KeTlsGetValue, KeTlsSetValue on the words ReXGlue's threads keep in guest
// memory.
//
// Which slots are taken is the process record's bitmap (a bit per slot from
// the top bit down, 1 when free). Each thread's slots are the block its
// thread object points at; its size is the process's slot bytes plus the
// image's thread data (the image asks for 64 slots and no data: 256 bytes).
// As in ReXGlue's kernel, a read may go one slot past the end and a write
// stops at it (the console doesn't check at all).

#include "base/log.h"
#include "guest/kernel/imports.h"
#include "guest/kernel/objects.h"
#include "guest/kernel/sync.h"

#include <bit>
#include <cstddef>
#include <mutex>

namespace guest::kernel {

namespace {

constexpr uint32_t kSlotLimit = 256;  // 8 bitmap words

// The bitmap's changes, one at a time (only SBX changes it while the group is on).
std::mutex& SlotLock() {
  static std::mutex lock;
  return lock;
}

game::KernelThread* Thread(uint32_t address) { return At<game::KernelThread>(address); }

KernelProcess* ProcessOf(const game::KernelThread* thread) {
  return At<KernelProcess>(thread->process);
}

// The bytes of a thread's slots.
uint32_t SlotBytes(const game::KernelThread* thread) {
  const KernelProcess* process = ProcessOf(thread);
  return uint32_t(uint16_t(process->tls_slot_bytes)) + uint32_t(process->tls_data_size);
}

bool StoreSlot(game::KernelThread* thread, uint32_t slot, uint32_t value) {
  if (slot * 4 >= SlotBytes(thread)) {
    return false;
  }
  *At<u32_be>(thread->tls_slots + slot * 4) = value;
  return true;
}

}  // namespace

uint32_t AllocateThreadSlot(game::ProcessorBlock* processor) {
  game::KernelThread* thread = Thread(processor->current_thread.address);
  KernelProcess* process = ProcessOf(thread);
  uint32_t slot = kTlsOutOfIndexes;
  {
    std::lock_guard lock(SlotLock());
    for (uint32_t word = 0; word < 8; ++word) {
      const uint32_t bits = process->tls_free_slots[word];
      if (bits == 0) {
        continue;
      }
      const uint32_t first = uint32_t(std::countl_zero(bits));
      process->tls_free_slots[word] = bits & ~(1u << (31 - first));
      slot = word * 32 + first;
      break;
    }
  }
  if (slot != kTlsOutOfIndexes) {
    StoreSlot(thread, slot, 0);
  }
  return slot;
}

uint32_t FreeThreadSlot(game::ProcessorBlock* processor, uint32_t slot) {
  if (slot == kTlsOutOfIndexes) {
    return 0;
  }
  if (slot >= kSlotLimit) {
    SBX_LOG_WARN("kernel: KeTlsFree of slot {}, past the last", slot);
    return 1;
  }
  const uint32_t thread_address = processor->current_thread.address;
  KernelProcess* process = ProcessOf(Thread(thread_address));
  const uint32_t word = slot / 32;
  const uint32_t bit = 1u << (31 - slot % 32);

  std::lock_guard lock(SlotLock());
  if (process->tls_free_slots[word] & bit) {
    SBX_LOG_WARN("kernel: KeTlsFree of slot {}, already free", slot);
    return 1;
  }
  // The process's threads, under the list's own spin lock (ReXGlue's kernel
  // links and unlinks threads under it).
  const uint32_t list = AddressOf(&process->thread_list_next);
  const uint32_t list_lock = AddressOf(&process->thread_list_lock);
  const uint8_t level = RaiseInterruptLevel(processor, kDispatchLevel);
  AcquireSpinLock(processor, list_lock);
  constexpr uint32_t kLinkOffset = offsetof(game::KernelThread, process_link_next);
  for (uint32_t link = *At<u32_be>(list); link != list; link = *At<u32_be>(link)) {
    StoreSlot(Thread(link - kLinkOffset), slot, 0);
  }
  ReleaseSpinLock(list_lock);
  if (level < kDispatchLevel) {
    LowerInterruptLevel(processor, level);
  }
  process->tls_free_slots[word] = process->tls_free_slots[word] | bit;
  return 1;
}

uint32_t ThreadSlotValue(game::ProcessorBlock* processor, uint32_t slot) {
  game::KernelThread* thread = Thread(processor->current_thread.address);
  if (slot * 4 > SlotBytes(thread)) {
    return 0;
  }
  return *At<u32_be>(thread->tls_slots + slot * 4);
}

uint32_t SetThreadSlotValue(game::ProcessorBlock* processor, uint32_t slot, uint32_t value) {
  return StoreSlot(Thread(processor->current_thread.address), slot, value) ? 1 : 0;
}

}  // namespace guest::kernel

// The kernel's TLS calls by their import thunks. The C runtime keeps these
// addresses in its slot words (_mtinit) and calls them by address, so each
// thunk answers with SBX's slots.
extern "C" GUEST_FUNC(sub_825C0F1C) {  // KeTlsGetValue(slot)
  GUEST_FUNC_PROLOGUE();
  ctx.r3.u64 = guest::kernel::ThreadSlotValue(guest::kernel::CurrentProcessor(ctx), ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_825C0F2C) {  // KeTlsSetValue(slot, value)
  GUEST_FUNC_PROLOGUE();
  ctx.r3.u64 = guest::kernel::SetThreadSlotValue(guest::kernel::CurrentProcessor(ctx), ctx.r3.u32,
                                                 ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_825C0F3C) {  // KeTlsAlloc()
  GUEST_FUNC_PROLOGUE();
  ctx.r3.u64 = guest::kernel::AllocateThreadSlot(guest::kernel::CurrentProcessor(ctx));
}

extern "C" GUEST_FUNC(sub_825C0F4C) {  // KeTlsFree(slot)
  GUEST_FUNC_PROLOGUE();
  ctx.r3.u64 = guest::kernel::FreeThreadSlot(guest::kernel::CurrentProcessor(ctx), ctx.r3.u32);
}
