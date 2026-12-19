// The process heap (--native_memory): the game's one heap, made at start-up,
// under every small-block call. HeapAlloc, LocalAlloc, malloc, calloc,
// operator new and XMemAlloc's heap blocks all come from it, and any of their
// frees takes any of their blocks, as in the original (it has one heap too).
//
// The heap is a size-class allocator in guest memory: each block has a
// 16-byte header before it (the size asked for, so HeapSize and _msize give
// it back) and is 16-byte aligned, as the original's. Blocks up to 16 KB come
// from 4 MB chunks and go back to a free list of their class; larger ones get
// their own pages, given back when freed, so memory held by a class's free
// list stays small. One lock, as the original's heap
// lock: the game allocates on several threads.

#include "game/memory.h"

#include "base/settings.h"
#include "game/c_runtime.h"
#include "game/start_up.h"
#include "game/threads.h"

#include <array>
#include <bit>
#include <cstring>
#include <mutex>

SBX_SETTING_DECLARE(bool, native_library_leftovers);

namespace game::memory {

namespace {

using guest::At;
using guest::Element;
using guest::Guest;
using guest::u32_be;

// GetProcessHeap's word: the handle the set-up stores.
constexpr uint32_t kProcessHeap = 0x829738E8;
// The image's module handle (the loader fills the slot); its +88 is the image header.
constexpr uint32_t kModuleHandleSlot = 0x820007CC;
constexpr uint32_t kModuleImageHeader = 88;
// The image header's heap size field (0 asks for no heap).
constexpr uint32_t kHeapSizeField = 0x00020401;
// XMemAlloc's physical protections by attribute bits 28-29.
constexpr uint32_t kPhysicalProtections = 0x826286C0;

// The C runtime's largest request (malloc, realloc and calloc fail above it).
constexpr uint32_t kLargestRequest = 0xFFFFF000;

constexpr uint32_t kBlockMagic = 0x53425848;  // "SBXH"
constexpr uint32_t kHeaderBytes = 16;
constexpr uint32_t kBusy = 0x80000000;   // in HeapBlock::state, with the class
constexpr uint32_t kLarge = 0x40000000;  // a block on pages of its own

// Size classes: 16 to 1,024 bytes in 16-byte steps, then four steps per
// doubling up to 16 KB.
constexpr uint32_t kStepClasses = 64;
constexpr uint32_t kClassCount = kStepClasses + 4 * 4;
constexpr uint32_t kLargestClassBytes = 0x4000;
constexpr uint32_t kChunkBytes = 0x400000;
// A large block's pages can't pass the address space.
constexpr uint32_t kLargestBlock = 0x7FFF0000;

// XMemAlloc's attributes.
constexpr uint32_t kAttributePhysical = 0x80000000;
constexpr uint32_t kAttributeZero = 0x40000000;
constexpr uint32_t kAttributeAlignment = 0x0F000000;  // a power of two
constexpr uint32_t kAttributeAlignment4K = 0x0C000000;

// The header before each block.
struct HeapBlock {
  u32_be requested;  // the size asked for
  u32_be capacity;   // the bytes it has
  u32_be state;      // kBusy, kLarge, the class
  u32_be magic;
};
GUEST_SIZE(HeapBlock, 16);

uint32_t ClassCapacity(uint32_t size_class) {
  if (size_class < kStepClasses) {
    return (size_class + 1) * 16;
  }
  const uint32_t step = size_class - kStepClasses;
  const uint32_t doubling = 1024u << (step / 4);
  return doubling + (step % 4 + 1) * (doubling / 4);
}

// The smallest class that holds `bytes` (1 to 16 KB).
uint32_t ClassOf(uint32_t bytes) {
  if (bytes <= 1024) {
    return (bytes + 15) / 16 - 1;
  }
  const uint32_t last = bytes - 1;
  const uint32_t top_bit = 31 - uint32_t(std::countl_zero(last));
  const uint32_t doubling = 1u << top_bit;
  return kStepClasses + (top_bit - 10) * 4 + (last - doubling) / (doubling / 4);
}

struct Heap {
  std::mutex lock;
  std::array<uint32_t, kClassCount> free_blocks{};  // each class's first free block
  uint32_t chunk_next = 0;  // where the next new block's header goes
  uint32_t chunk_end = 0;
  uint32_t handle = 0;
};

Heap& ProcessHeap() {
  static Heap& heap = *new Heap;  // never destroyed: threads may free late
  return heap;
}

HeapBlock* HeaderOf(uint32_t block) { return At<HeapBlock>(block - kHeaderBytes); }

// The header of a busy block of the heap, or null.
HeapBlock* BusyHeader(uint32_t block) {
  if (block < kHeaderBytes || (block & 15) != 0) {
    return nullptr;
  }
  HeapBlock* header = HeaderOf(block);
  if (header->magic != kBlockMagic || (header->state & kBusy) == 0) {
    return nullptr;
  }
  return header;
}

uint32_t AllocateLarge(uint32_t bytes) {
  if (bytes > kLargestBlock) {
    return 0;
  }
  const uint32_t pages = AllocateHeapPages(bytes + kHeaderBytes);  // zeroed
  if (pages == 0) {
    return 0;
  }
  HeapBlock* header = At<HeapBlock>(pages);
  header->requested = bytes;
  header->capacity = ((bytes + kHeaderBytes + 0xFFF) & ~0xFFFu) - kHeaderBytes;
  header->state = kBusy | kLarge;
  header->magic = kBlockMagic;
  return pages + kHeaderBytes;
}

uint32_t AllocateSmall(Heap& heap, uint32_t bytes) {
  const uint32_t size_class = ClassOf(bytes != 0 ? bytes : 1);
  const uint32_t capacity = ClassCapacity(size_class);
  std::lock_guard hold(heap.lock);
  uint32_t block = heap.free_blocks[size_class];
  if (block != 0) {
    heap.free_blocks[size_class] = *At<u32_be>(block);  // the next free one
  } else {
    if (heap.chunk_end - heap.chunk_next < kHeaderBytes + capacity) {
      const uint32_t chunk = AllocateHeapPages(kChunkBytes);
      if (chunk == 0) {
        return 0;
      }
      heap.chunk_next = chunk;
      heap.chunk_end = chunk + kChunkBytes;
    }
    block = heap.chunk_next + kHeaderBytes;
    heap.chunk_next += kHeaderBytes + capacity;
  }
  HeapBlock* header = HeaderOf(block);
  header->requested = bytes;
  header->capacity = capacity;
  header->state = kBusy | size_class;
  header->magic = kBlockMagic;
  return block;
}

uint32_t CreateHeap() {
  Heap& heap = ProcessHeap();
  if (heap.handle == 0) {
    // The handle only names the heap; its page marks it as SBX's.
    heap.handle = AllocateHeapPages(0x1000);
    if (heap.handle != 0) {
      *At<u32_be>(heap.handle) = kBlockMagic;
    }
  }
  return heap.handle;
}

bool HeapOn(uint32_t handle) { return handle != 0 && handle == ProcessHeap().handle; }

uint32_t ProcessHeapHandle() { return *At<u32_be>(kProcessHeap); }

// LocalAlloc's LMEM_ZEROINIT (0x40) is HeapAlloc's HEAP_ZERO_MEMORY (8).
uint32_t LocalAllocate(uint32_t flags, uint32_t bytes) {
  return HeapAllocate(bytes, (flags >> 3) & kHeapZeroMemory);
}

// The C runtime's fast path: a block of at least one byte, 0 when it fails.
uint32_t TryMalloc(uint32_t bytes) {
  if (bytes > kLargestRequest || ProcessHeapHandle() == 0) {
    return 0;
  }
  return HeapAllocate(bytes != 0 ? bytes : 1, 0);
}

uint32_t TryCalloc(uint32_t count, uint32_t size) {
  if (count != 0 && kLargestRequest / count < size) {
    return 0;
  }
  const uint32_t bytes = count * size;
  return HeapAllocate(bytes != 0 ? bytes : 1, kHeapZeroMemory);
}

}  // namespace

// --- The heap ---

uint32_t HeapAllocate(uint32_t bytes, uint32_t flags) {
  if (bytes > kLargestClassBytes) {
    return AllocateLarge(bytes);  // new pages, already zeroed
  }
  const uint32_t block = AllocateSmall(ProcessHeap(), bytes);
  if (block != 0 && (flags & kHeapZeroMemory) != 0) {
    std::memset(At<uint8_t>(block), 0, HeaderOf(block)->capacity);
  }
  return block;
}

bool HeapRelease(uint32_t block) {
  Heap& heap = ProcessHeap();
  std::unique_lock hold(heap.lock);
  HeapBlock* header = BusyHeader(block);
  if (header == nullptr) {
    return false;
  }
  const uint32_t state = header->state;
  header->state = state & ~kBusy;
  if ((state & kLarge) != 0) {
    hold.unlock();
    FreeHeapPages(block - kHeaderBytes);
    return true;
  }
  const uint32_t size_class = state & ~(kBusy | kLarge);
  *At<u32_be>(block) = heap.free_blocks[size_class];
  heap.free_blocks[size_class] = block;
  return true;
}

uint32_t HeapReallocate(uint32_t block, uint32_t bytes, uint32_t flags) {
  HeapBlock* header = BusyHeader(block);
  if (header == nullptr) {
    return 0;
  }
  const uint32_t old_bytes = header->requested;
  if (bytes <= header->capacity) {
    if ((flags & kHeapZeroMemory) != 0 && bytes > old_bytes) {
      std::memset(At<uint8_t>(block + old_bytes), 0, bytes - old_bytes);
    }
    header->requested = bytes;
    return block;
  }
  if ((flags & kHeapReallocInPlaceOnly) != 0) {
    return 0;
  }
  const uint32_t moved = HeapAllocate(bytes, flags & kHeapZeroMemory);
  if (moved == 0) {
    return 0;
  }
  std::memcpy(At<uint8_t>(moved), At<uint8_t>(block), old_bytes);
  HeapRelease(block);
  return moved;
}

uint32_t HeapBlockSize(uint32_t block) {
  const HeapBlock* header = BusyHeader(block);
  return header != nullptr ? uint32_t(header->requested) : 0xFFFFFFFFu;
}

// --- The C runtime's own paths ---
//
// When SBX's heap gives no block (out of memory, a size past the runtime's
// limit) or a free is handed an address that isn't a block, the C runtime's
// functions run as the library has them, from their start: the new handler
// and a retry, errno, bad_alloc. Their heap calls are HeapAlloc's and the
// others' as the overrides below answer them.

namespace {

using guest::i32_be;

// _newmode: nonzero when malloc calls the new handler too (writable).
constexpr uint32_t kNewMode = 0x829735FC;
// The new handler (_set_new_handler's, writable; 0 for none).
constexpr uint32_t kNewHandler = 0x829735D0;
// ENOMEM and EINVAL.
constexpr int32_t kNoMemory = 12;
constexpr int32_t kInvalid = 22;

// The runtime's exception (std::exception as the C runtime lays it out): the
// text, and whether the object owns its copy of it.
struct RuntimeException {
  static constexpr uint32_t kVtable = 0x82000CD0;
  static constexpr uint32_t kBadAllocVtable = 0x82000CDC;

  u32_be vtable;
  u32_be what;
  i32_be owns_what;
};
GUEST_SIZE(RuntimeException, 12);

// operator new's bad_alloc, made once (guard bit 0) and copied for each
// throw; its destructor goes to atexit.
constexpr uint32_t kBadAllocGuard = 0x82973464;
constexpr uint32_t kBadAlloc = 0x82973458;
constexpr uint32_t kBadAllocText = 0x8265B09C;  // A word: the address of "bad allocation".
constexpr uint32_t kBadAllocDestructor = 0x825C0780;
// What _CxxThrowException is handed for bad_alloc. With --native_c_runtime_exit
// on the throw reads only its type's name; the copy constructor and
// type_info's destructor in it run only from the exception dispatch.
constexpr uint32_t kBadAllocThrowInfo = 0x820740FC;  // reach: target unused with native_c_runtime_exit

void SetErrno(Guest& g, int32_t value) { *At<i32_be>(crt::ErrnoAddress(g)) = value; }

// errno from the thread's last error (_get_errno_from_oserr(GetLastError())).
void SetErrnoFromLastError(Guest& g) {
  const int32_t value = crt::ErrnoFromOsError(threads::LastError(g));
  SetErrno(g, value);
}

// HeapAlloc, HeapFree and HeapReAlloc as their overrides answer them: the
// process heap's here; another heap's (none is ever made: every caller
// passes GetProcessHeap's handle) by the original.
uint32_t HeapAllocCall(Guest& g, uint32_t heap, uint32_t flags, uint32_t bytes) {
  if (!HeapOn(heap)) {
    return g.Call(__imp__sub_82297780, heap, flags, bytes);  // reach: unused with native_memory
  }
  return HeapAllocate(bytes, flags);
}

uint32_t HeapFreeCall(Guest& g, uint32_t heap, uint32_t flags, uint32_t block) {
  if (!HeapOn(heap)) {
    return g.Call(__imp__sub_82298068, heap, flags, block);  // reach: unused with native_memory
  }
  return block == 0 || HeapRelease(block) ? 1 : 0;
}

uint32_t HeapReAllocCall(Guest& g, uint32_t heap, uint32_t flags, uint32_t block,
                         uint32_t bytes) {
  if (!HeapOn(heap)) {
    return g.Call(__imp__sub_82298350, heap, flags, block, bytes);  // reach: unused with native_memory
  }
  return HeapReallocate(block, bytes, flags);
}

uint32_t HeapSizeCall(Guest& g, uint32_t heap, uint32_t flags, uint32_t block) {
  if (!HeapOn(heap)) {
    return g.Call(__imp__sub_82296A18, heap, flags, block);  // reach: unused with native_memory
  }
  return HeapBlockSize(block);
}

bool NewMode() { return *At<i32_be>(kNewMode) != 0; }

// The library's copy constructor of the runtime's exception (sub_8258BF28):
// an owned text is copied into a block of its own.
RuntimeException* CopyRuntimeException(Guest& g, RuntimeException* to,
                                       const RuntimeException* from) {
  to->vtable = RuntimeException::kVtable;
  const int32_t owns = from->owns_what;
  to->owns_what = owns;
  const uint32_t what = from->what;
  if (owns == 0) {
    to->what = what;
    return to;
  }
  if (what == 0) {
    to->what = 0;
    return to;
  }
  const uint32_t room = uint32_t(std::strlen(At<char>(what))) + 1;
  const uint32_t copy = Malloc(g, room);
  to->what = copy;
  if (copy != 0) {
    crt::CopyStringChecked(g, copy, room, from->what);
  }
  return to;
}

// operator new's bad_alloc: the static one made on first use, copied to the
// frame and thrown. The throw doesn't come back.
void ThrowBadAlloc(Guest& g) {
  u32_be& guard = *At<u32_be>(kBadAllocGuard);
  RuntimeException* bad_alloc = At<RuntimeException>(kBadAlloc);
  if ((guard & 1) == 0) {
    guard = guard | 1;
    bad_alloc->what = *At<u32_be>(kBadAllocText);
    bad_alloc->owns_what = 0;
    bad_alloc->vtable = RuntimeException::kBadAllocVtable;
    crt::RegisterExitFunction(g, kBadAllocDestructor);  // atexit
  }
  guest::StackFrame frame(g.ctx, 128);
  RuntimeException* thrown = At<RuntimeException>(frame.Local(80));
  CopyRuntimeException(g, thrown, bad_alloc);
  thrown->vtable = RuntimeException::kBadAllocVtable;
  g.Call(sub_82592C10, thrown, kBadAllocThrowInfo);  // _CxxThrowException
}

// _callnewh (sub_82592BC8): the new handler with the size; true when it gives
// nonzero.
bool CallNewHandler(Guest& g, uint32_t bytes) {
  const uint32_t handler = *At<u32_be>(kNewHandler);
  if (handler == 0) {
    return false;
  }
  return int32_t(g.CallAddress(handler, bytes)) != 0;
}

// malloc (sub_8258F430).
uint32_t MallocLibrary(Guest& g, uint32_t bytes) {
  if (bytes > kLargestRequest) {
    CallNewHandler(g, bytes);
    SetErrno(g, kNoMemory);
    return 0;
  }
  for (;;) {
    if (ProcessHeapHandle() == 0) {
      crt::WriteMessageBanner(g);
      crt::WriteRuntimeMessage(g, 30);  // _RT_HEAPINIT
      g.Call(sub_8258FB90, 255u);       // the first exit routine: KeBugCheck
    }
    if (const uint32_t block = HeapAllocCall(g, ProcessHeapHandle(), 0, bytes != 0 ? bytes : 1)) {
      return block;
    }
    if (!NewMode()) {
      SetErrno(g, kNoMemory);
      SetErrno(g, kNoMemory);
      return 0;
    }
    if (!CallNewHandler(g, bytes)) {
      SetErrno(g, kNoMemory);
      return 0;
    }
  }
}

// free (sub_8258F4F8): errno from the last error when the heap refuses it.
void FreeLibrary(Guest& g, uint32_t block) {
  if (block == 0) {
    return;
  }
  if (HeapFreeCall(g, ProcessHeapHandle(), 0, block) == 0) {
    SetErrnoFromLastError(g);
  }
}

// realloc (sub_82594640).
uint32_t ReallocLibrary(Guest& g, uint32_t block, uint32_t bytes) {
  if (block == 0) {
    return Malloc(g, bytes);
  }
  if (bytes == 0) {
    Free(g, block);
    return 0;
  }
  while (bytes <= kLargestRequest) {
    if (bytes == 0) {
      bytes = 1;
    }
    if (const uint32_t moved = HeapReAllocCall(g, ProcessHeapHandle(), 0, block, bytes)) {
      return moved;
    }
    if (!NewMode() || !CallNewHandler(g, bytes)) {
      SetErrnoFromLastError(g);
      return 0;
    }
  }
  CallNewHandler(g, bytes);
  SetErrno(g, kNoMemory);
  return 0;
}

// _calloc_impl (sub_82591A60): zeroed; ENOMEM to `error` (when given) on a
// failure, errno and the invalid parameter handler for a product past the
// limit.
uint32_t CallocLibrary(Guest& g, uint32_t count, uint32_t size, guest::i32_be* error) {
  if (count != 0 && kLargestRequest / count < size) {
    SetErrno(g, kNoMemory);
    crt::InvalidParameter(g);
    return 0;
  }
  uint32_t bytes = count * size;
  if (bytes == 0) {
    bytes = 1;
  }
  for (;;) {
    if (bytes <= kLargestRequest) {
      if (const uint32_t block = HeapAllocCall(g, ProcessHeapHandle(), kHeapZeroMemory, bytes)) {
        return block;
      }
    }
    if (!NewMode() || !CallNewHandler(g, bytes)) {
      if (error != nullptr) {
        *error = kNoMemory;
      }
      return 0;
    }
  }
}

// _msize (sub_825947A8): -1 with EINVAL for a null block.
uint32_t BlockSizeLibrary(Guest& g, uint32_t block) {
  if (block == 0) {
    SetErrno(g, kInvalid);
    crt::InvalidParameter(g);
    return 0xFFFFFFFFu;
  }
  return HeapSizeCall(g, ProcessHeapHandle(), 0, block);
}

// operator new (sub_8258C000): malloc and the new handler until one gives a
// block, else bad_alloc thrown.
uint32_t OperatorNewLibrary(Guest& g, uint32_t bytes) {
  for (;;) {
    if (const uint32_t block = Malloc(g, bytes)) {
      return block;
    }
    if (!CallNewHandler(g, bytes)) {
      break;
    }
  }
  ThrowBadAlloc(g);
  return 0;
}

uint32_t CopyException(Guest& g, uint32_t to, uint32_t from) {
  return guest::AddressOf(
      CopyRuntimeException(g, At<RuntimeException>(to), At<RuntimeException>(from)));
}

}  // namespace

// --- The C runtime ---

uint32_t Malloc(Guest& g, uint32_t bytes) {
  if (const uint32_t block = TryMalloc(bytes)) {
    return block;
  }
  if (!SBX_GET(native_library_leftovers)) {
    return g.Call(__imp__sub_8258F430, bytes);  // malloc: the new handler, errno
  }
  return MallocLibrary(g, bytes);
}

void Free(Guest& g, uint32_t block) {
  if (block != 0 && !HeapRelease(block)) {
    if (!SBX_GET(native_library_leftovers)) {
      g.Call(__imp__sub_8258F4F8, block);  // free: errno from the last error
      return;
    }
    FreeLibrary(g, block);
  }
}

uint32_t Realloc(Guest& g, uint32_t block, uint32_t bytes) {
  if (block == 0) {
    return Malloc(g, bytes);
  }
  if (bytes == 0) {
    Free(g, block);
    return 0;
  }
  if (bytes <= kLargestRequest) {
    if (const uint32_t moved = HeapReallocate(block, bytes, 0)) {
      return moved;
    }
  }
  if (!SBX_GET(native_library_leftovers)) {
    return g.Call(__imp__sub_82594640, block, bytes);  // realloc: the new handler, errno
  }
  return ReallocLibrary(g, block, bytes);
}

uint32_t Calloc(Guest& g, uint32_t count, uint32_t size) {
  if (const uint32_t block = TryCalloc(count, size)) {
    return block;
  }
  if (!SBX_GET(native_library_leftovers)) {
    return g.Call(__imp__sub_82591B38, count, size);  // calloc: the new handler, errno
  }
  // calloc: _calloc_impl with its error kept on the frame, then given to errno.
  guest::i32_be error;
  error = 0;
  const uint32_t block = CallocLibrary(g, count, size, &error);
  if (block == 0 && error != 0 && crt::ErrnoAddress(g) != 0) {
    SetErrno(g, error);
  }
  return block;
}

uint32_t OperatorNew(Guest& g, uint32_t bytes) {
  if (const uint32_t block = TryMalloc(bytes)) {
    return block;
  }
  if (!SBX_GET(native_library_leftovers)) {
    return g.Call(__imp__sub_8258C000, bytes);  // operator new: the new handler, bad_alloc
  }
  return OperatorNewLibrary(g, bytes);
}

void OperatorDelete(Guest& g, uint32_t block) { Free(g, block); }

uint32_t DeleteIfFlagged(Guest& g, uint32_t object, uint32_t flags) {
  if ((flags & 1) != 0) {
    g.Call(sub_8258C868, object);  // operator delete
  }
  return object;
}

// --- XMemAlloc and XMemFree ---

uint32_t AllocateByAttributes(Guest& g, uint32_t bytes, uint32_t attributes) {
  if ((attributes & kAttributePhysical) == 0) {
    return LocalAllocate((attributes >> 24) & 0x40, bytes);
  }
  if ((attributes & kAttributeAlignment) == 0) {
    attributes |= kAttributeAlignment4K;
  }
  const uint32_t alignment = 1u << ((attributes >> 24) & 0xF);
  const uint32_t protect = *Element<u32_be>(kPhysicalProtections, (attributes >> 28) & 3);
  const uint32_t block = AllocatePhysical(g, bytes, 0xFFFFFFFFu, alignment, protect);
  if (block != 0 && (attributes & kAttributeZero) != 0) {
    std::memset(At<uint8_t>(block), 0, bytes);
  }
  return block;
}

void FreeByAttributes(Guest& /*g*/, uint32_t block, uint32_t attributes) {
  if ((attributes & kAttributePhysical) != 0) {
    if (block != 0) {
      FreePhysical(block);
    }
    return;
  }
  if (block != 0) {
    HeapRelease(block);  // LocalFree; XMemFree drops its answer
  }
}

// The process heap's set-up (XAPI's, once at start-up). 1 when there is a
// heap or the image asks for none.
uint32_t SetUpProcessHeap(Guest& g) {
  const uint32_t module = *At<u32_be>(*At<u32_be>(kModuleHandleSlot));
  if (module != 0) {
    const uint32_t header = *At<u32_be>(module + kModuleImageHeader);
    const uint32_t field = g.Call(__imp__RtlImageXexHeaderField, header, kHeapSizeField);
    if (field != 0 && *At<u32_be>(field) == 0) {
      return 1;
    }
  }
  u32_be& handle = *At<u32_be>(kProcessHeap);
  if (handle == 0) {
    handle = CreateHeap();
  }
  return handle != 0 ? 1 : 0;
}

}  // namespace game::memory

namespace {

using game::memory::On;
using guest::Guest;

namespace memory = game::memory;

// HeapAlloc and friends on a heap that isn't the process heap (none is ever
// made) run the original.
bool OurHeap(uint32_t handle) { return memory::HeapOn(handle); }

}  // namespace

#define SBX_HEAP_FALLBACK(name) \
  REX_FUNC_PROLOGUE();          \
  if (!On()) {                  \
    __imp__##name(ctx, base);   \
    return;                     \
  }

// GetProcessHeap
extern "C" REX_FUNC(sub_82299090) {
  SBX_HEAP_FALLBACK(sub_82299090)
  ctx.r3.u64 = memory::ProcessHeapHandle();
}

// The process heap's set-up (XAPI, from xstart)
extern "C" REX_FUNC(sub_82295628) {
  SBX_HEAP_FALLBACK(sub_82295628)
  Guest g(ctx, base);
  ctx.r3.u64 = memory::SetUpProcessHeap(g);
}

// HeapAlloc: r3 the heap, r4 the flags, r5 the size
extern "C" REX_FUNC(sub_82297780) {
  REX_FUNC_PROLOGUE();
  if (!On() || !OurHeap(ctx.r3.u32)) {
    __imp__sub_82297780(ctx, base);  // reach: unused with native_memory
    return;
  }
  ctx.r3.u64 = memory::HeapAllocate(ctx.r5.u32, ctx.r4.u32);
}

// HeapFree: r3 the heap, r4 the flags, r5 the block. Nonzero when freed.
extern "C" REX_FUNC(sub_82298068) {
  REX_FUNC_PROLOGUE();
  if (!On() || !OurHeap(ctx.r3.u32)) {
    __imp__sub_82298068(ctx, base);  // reach: unused with native_memory
    return;
  }
  const uint32_t block = ctx.r5.u32;
  ctx.r3.u64 = block == 0 || memory::HeapRelease(block) ? 1 : 0;
}

// HeapReAlloc: r3 the heap, r4 the flags, r5 the block, r6 the size
extern "C" REX_FUNC(sub_82298350) {
  REX_FUNC_PROLOGUE();
  if (!On() || !OurHeap(ctx.r3.u32)) {
    __imp__sub_82298350(ctx, base);  // reach: unused with native_memory
    return;
  }
  ctx.r3.u64 = memory::HeapReallocate(ctx.r5.u32, ctx.r6.u32, ctx.r4.u32);
}

// HeapSize: r3 the heap, r4 the flags, r5 the block
extern "C" REX_FUNC(sub_82296A18) {
  REX_FUNC_PROLOGUE();
  if (!On() || !OurHeap(ctx.r3.u32)) {
    __imp__sub_82296A18(ctx, base);  // reach: unused with native_memory
    return;
  }
  ctx.r3.u64 = memory::HeapBlockSize(ctx.r5.u32);
}

// LocalAlloc: r3 the flags, r4 the size
extern "C" REX_FUNC(sub_82295968) {
  SBX_HEAP_FALLBACK(sub_82295968)
  ctx.r3.u64 = memory::LocalAllocate(ctx.r3.u32, ctx.r4.u32);
}

// LocalFree: 0 when freed, else the block
extern "C" REX_FUNC(sub_822959B0) {
  SBX_HEAP_FALLBACK(sub_822959B0)
  const uint32_t block = ctx.r3.u32;
  ctx.r3.u64 = block == 0 || memory::HeapRelease(block) ? 0 : block;
}

// XMemAlloc: r3 the size, r4 the attributes
extern "C" REX_FUNC(sub_82295118) {
  SBX_HEAP_FALLBACK(sub_82295118)
  Guest g(ctx, base);
  ctx.r3.u64 = memory::AllocateByAttributes(g, ctx.r3.u32, ctx.r4.u32);
}

// XMemFree: r3 the block, r4 the attributes
extern "C" REX_FUNC(sub_822951B0) {
  SBX_HEAP_FALLBACK(sub_822951B0)
  Guest g(ctx, base);
  memory::FreeByAttributes(g, ctx.r3.u32, ctx.r4.u32);
}

// malloc
extern "C" REX_FUNC(sub_8258F430) {
  SBX_HEAP_FALLBACK(sub_8258F430)
  Guest g(ctx, base);
  ctx.r3.u64 = memory::Malloc(g, ctx.r3.u32);
}

// free
extern "C" REX_FUNC(sub_8258F4F8) {
  SBX_HEAP_FALLBACK(sub_8258F4F8)
  Guest g(ctx, base);
  memory::Free(g, ctx.r3.u32);
}

// realloc
extern "C" REX_FUNC(sub_82594640) {
  SBX_HEAP_FALLBACK(sub_82594640)
  Guest g(ctx, base);
  ctx.r3.u64 = memory::Realloc(g, ctx.r3.u32, ctx.r4.u32);
}

// calloc
extern "C" REX_FUNC(sub_82591B38) {
  SBX_HEAP_FALLBACK(sub_82591B38)
  Guest g(ctx, base);
  ctx.r3.u64 = memory::Calloc(g, ctx.r3.u32, ctx.r4.u32);
}

// _calloc_impl: r3 the count, r4 the size, r5 where its errno goes on a failure
extern "C" REX_FUNC(sub_82591A60) {
  SBX_HEAP_FALLBACK(sub_82591A60)
  if (const uint32_t block = memory::TryCalloc(ctx.r3.u32, ctx.r4.u32)) {
    ctx.r3.u64 = block;
    return;
  }
  if (!SBX_GET(native_library_leftovers)) {
    __imp__sub_82591A60(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = memory::CallocLibrary(g, ctx.r3.u32, ctx.r4.u32,
                                     guest::At<guest::i32_be>(ctx.r5.u32));
}

// _msize: a null block gives -1 with EINVAL and the invalid parameter handler
extern "C" REX_FUNC(sub_825947A8) {
  SBX_HEAP_FALLBACK(sub_825947A8)
  if (ctx.r3.u32 == 0) {
    if (!SBX_GET(native_library_leftovers)) {
      __imp__sub_825947A8(ctx, base);
      return;
    }
    Guest g(ctx, base);
    ctx.r3.s64 = int32_t(memory::BlockSizeLibrary(g, 0));
    return;
  }
  ctx.r3.u64 = memory::HeapBlockSize(ctx.r3.u32);
}

// operator new
extern "C" REX_FUNC(sub_8258C000) {
  SBX_HEAP_FALLBACK(sub_8258C000)
  Guest g(ctx, base);
  ctx.r3.u64 = memory::OperatorNew(g, ctx.r3.u32);
}

// operator new[]
extern "C" REX_FUNC(sub_8258C0C0) {
  SBX_HEAP_FALLBACK(sub_8258C0C0)
  Guest g(ctx, base);
  ctx.r3.u64 = memory::OperatorNew(g, ctx.r3.u32);
}

// operator delete
extern "C" REX_FUNC(sub_8258C868) {
  SBX_HEAP_FALLBACK(sub_8258C868)
  Guest g(ctx, base);
  memory::OperatorDelete(g, ctx.r3.u32);
}

// operator delete[]
extern "C" REX_FUNC(sub_8258C940) {
  SBX_HEAP_FALLBACK(sub_8258C940)
  Guest g(ctx, base);
  memory::OperatorDelete(g, ctx.r3.u32);
}

// _callnewh: r3 the size; 1 when the new handler gave nonzero.
extern "C" REX_FUNC(sub_82592BC8) {
  SBX_HEAP_FALLBACK(sub_82592BC8)
  if (!SBX_GET(native_library_leftovers)) {
    __imp__sub_82592BC8(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = memory::CallNewHandler(g, ctx.r3.u32) ? 1 : 0;
}

// The C runtime's exception, copy constructor: r3 the new one, r4 the one
// copied. Returns r3.
extern "C" REX_FUNC(sub_8258BF28) {
  SBX_HEAP_FALLBACK(sub_8258BF28)
  if (!SBX_GET(native_library_leftovers)) {
    __imp__sub_8258BF28(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = memory::CopyException(g, ctx.r3.u32, ctx.r4.u32);
}
