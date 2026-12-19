// SBX's thread local slots (--sbx_kernel_tls): KeTlsAlloc, KeTlsFree,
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

// KeTlsAlloc: the lowest free slot, cleared in the calling thread, or
// TLS_OUT_OF_INDEXES.
uint32_t AllocateSlot(const PPCContext& ctx) {
  game::KernelThread* thread = Thread(CurrentThread(ctx));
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

// KeTlsFree: clears the slot in every thread of the process and frees it; 1,
// or 0 for TLS_OUT_OF_INDEXES.
uint32_t FreeSlot(const PPCContext& ctx, uint32_t slot) {
  if (slot == kTlsOutOfIndexes) {
    return 0;
  }
  if (slot >= kSlotLimit) {
    SBX_LOG_WARN("kernel: KeTlsFree of slot {}, past the last", slot);
    return 1;
  }
  const uint32_t thread_address = CurrentThread(ctx);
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
  const uint8_t level = RaiseInterruptLevel(ctx, 2);
  AcquireSpinLock(ctx, list_lock);
  constexpr uint32_t kLinkOffset = offsetof(game::KernelThread, process_link_next);
  for (uint32_t link = *At<u32_be>(list); link != list; link = *At<u32_be>(link)) {
    StoreSlot(Thread(link - kLinkOffset), slot, 0);
  }
  ReleaseSpinLock(list_lock);
  if (level < 2) {
    LowerInterruptLevel(ctx, level);
  }
  process->tls_free_slots[word] = process->tls_free_slots[word] | bit;
  return 1;
}

// KeTlsGetValue: the calling thread's slot, 0 past the end.
uint32_t SlotValue(const PPCContext& ctx, uint32_t slot) {
  game::KernelThread* thread = Thread(CurrentThread(ctx));
  if (slot * 4 > SlotBytes(thread)) {
    return 0;
  }
  return *At<u32_be>(thread->tls_slots + slot * 4);
}

// KeTlsSetValue: 1, or 0 past the end.
uint32_t SetSlotValue(const PPCContext& ctx, uint32_t slot, uint32_t value) {
  return StoreSlot(Thread(CurrentThread(ctx)), slot, value) ? 1 : 0;
}

void AnswerTlsAlloc(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = AllocateSlot(ctx); }
void AnswerTlsFree(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = FreeSlot(ctx, ctx.r3.u32); }
void AnswerTlsGetValue(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = SlotValue(ctx, ctx.r3.u32); }
void AnswerTlsSetValue(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = SetSlotValue(ctx, ctx.r3.u32, ctx.r4.u32);
}

}  // namespace
}  // namespace guest::kernel

using guest::kernel::Group;

SBX_KERNEL_IMPORT(KeTlsAlloc, Group::kTls, guest::kernel::AnswerTlsAlloc)
SBX_KERNEL_IMPORT(KeTlsFree, Group::kTls, guest::kernel::AnswerTlsFree)
SBX_KERNEL_IMPORT(KeTlsGetValue, Group::kTls, guest::kernel::AnswerTlsGetValue)
SBX_KERNEL_IMPORT(KeTlsSetValue, Group::kTls, guest::kernel::AnswerTlsSetValue)
