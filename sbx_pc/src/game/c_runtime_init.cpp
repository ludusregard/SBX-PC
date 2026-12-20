// The C runtime's start-up: the per-thread data's slots
// and the thread notify routine that frees a thread's data, the runtime's
// locks, the atexit table, the file handle and stream tables, the code page,
// the C++ library's locks and exit functions, and the run-time error
// messages. Each leaves guest memory as the console's runtime does; the
// objects stay the game's (critical sections, the thread-data block, the
// tables), made through the same calls.

#include "game/start_up.h"

#include "base/settings.h"
#include "game/c_runtime.h"
#include "game/memory.h"
#include "game/threads.h"
#include "game/xapi.h"
#include "guest/kernel/imports.h"
#include "guest/kernel/sync.h"

#include <atomic>
#include <bit>
#include <cstring>


namespace game {

using guest::At;
using guest::u32_be;

uint32_t AtomicAddGuestWord(u32_be* word, int32_t delta) {
  std::atomic_ref<uint32_t> raw(*reinterpret_cast<uint32_t*>(word));
  uint32_t expected = raw.load();
  uint32_t value;
  do {
    value = std::byteswap(expected) + uint32_t(delta);
  } while (!raw.compare_exchange_weak(expected, std::byteswap(value)));
  return value;
}

namespace crt {

namespace {

// The per-thread data's slot functions: the runtime calls these four through
// their words (fiber-local storage on Windows; thread-local here).
constexpr uint32_t kSlotAlloc = 0x829735BC, kSlotGetValue = 0x829735C0,
                   kSlotSetValue = 0x829735C4, kSlotFree = 0x829735C8;
// What _mtinit puts in them: TlsAlloc's stand-in and the kernel's TLS calls'
// import thunks.
constexpr uint32_t kTlsAllocStandIn = 0x8258FDE8, kTlsGetValueThunk = 0x825C0F1C,
                   kTlsSetValueThunk = 0x825C0F2C, kTlsFreeThunk = 0x825C0F4C;
// The TLS index holding the getter (__getvalueindex) and the slot index of
// the thread's data (__flsindex); -1 when not made.
constexpr uint32_t kGetterIndex = 0x8265B498, kDataIndex = 0x8265B494;
constexpr uint32_t kNoIndex = 0xFFFFFFFFu;
// The exception action table a new thread starts with (_XcptActTab).
constexpr uint32_t kExceptionActionTable = 0x8265BB40;
// _freefls, handed to the slot allocator as the data's destructor.
constexpr uint32_t kFreeThreadData = 0x8258FFB0;
// The runtime's thread notify record and its routine.
constexpr uint32_t kThreadNotifyRecord = 0x829735B0;
constexpr uint32_t kThreadNotifyRoutine = 0x825990C0;
// The routines the thread notify routine runs as a thread starts and ends
// (read-only data: both the empty function sub_821611F0).
constexpr uint32_t kThreadStartHook = 0x8206F180, kThreadEndHook = 0x8206F184;

// The runtime's numbered locks (_locktable): 36 entries of a critical
// section's address and a flag (1: one of the preallocated sections, made at
// start-up).
struct LockEntry {
  u32_be section;
  u32_be kind;
};
GUEST_SIZE(LockEntry, 8);
constexpr uint32_t kLockTable = 0x8265BA20;
constexpr int kLockCount = 36;
constexpr uint32_t kPreallocatedLock = 1;
// The preallocated critical sections (28 bytes each), handed out in order.
constexpr uint32_t kPreallocatedSections = 0x82973600;
constexpr uint32_t kCriticalSectionSize = 28;
constexpr uint32_t kLockSpinCount = 4000;
// The lock _mtinitlocknum holds while it fills an entry (_LOCKTAB_LOCK).
constexpr int32_t kLockTableLock = 10;
// __crtInitCritSecAndSpinCount's function word (0 until first used) and its
// default: InitializeCriticalSection, then 1.
constexpr uint32_t kSectionInitFunction = 0x8297378C;
constexpr uint32_t kSectionInitDefault = 0x82598FE0;

// The atexit table's ends (__onexitbegin, __onexitend).
constexpr uint32_t kExitTableBegin = 0x8297A774, kExitTableEnd = 0x8297A770;

// The file handle table: its count (_nhandle) and its first block of 32
// (__pioinfo[0]).
constexpr uint32_t kHandleCount = 0x8297A650, kHandleBlocks = 0x8297A660;
constexpr int kHandlesPerBlock = 32;
constexpr uint32_t kNoHandle = 0xFFFFFFFFu;
// The standard handles' entries: no OS handle (-2), open in text mode as a
// device (FOPEN | FDEV | FTEXT ... as the runtime writes them: 0xC1).
constexpr uint32_t kStandardHandleMissing = 0xFFFFFFFEu;
constexpr uint8_t kStandardHandleFlags = 0xC1;
constexpr int kStandardHandles = 3;

// The count of stream buffers made (_cflush) and their size.
constexpr uint32_t kStreamBuffersMade = 0x829735D4;
constexpr uint32_t kStreamBufferSize = 4096;
// _crt_debugger_hook's word.
constexpr uint32_t kDebuggerHookWord = 0x8297A64C;

// The stream table: its size (_nstream) and the table of stream pointers
// (__piob); the first 20 streams are the static _iob array.
constexpr uint32_t kStreamCount = 0x8297A768, kStreamTable = 0x8297A764;
constexpr uint32_t kDefaultStreams = 512, kStaticStreams = 20;

// __initmbctable's done flag, the C locale's multibyte information pointer,
// and the code page words it sets (__mbcodepage, __ismbcodepage).
constexpr uint32_t kMultibyteTableDone = 0x8297A778;
constexpr uint32_t kMultibyteInfoPointer = 0x8265C140;
constexpr uint32_t kMultibyteCodePage = 0x829737CC, kIsMultibyteCodePage = 0x829737BC;
constexpr uint32_t kCodePageNone = 0xFFFFFFFDu;  // _MB_CP_SBCS (-3)
// The single-byte code page's tables, copied into the information block.
constexpr uint32_t kSingleByteTemplate = 0x8265BD18;

// _Init_locks: the C++ library's four locks and the count of objects that
// hold them (starts at -1).
constexpr uint32_t kLibraryLockCount = 0x8265B148;
constexpr uint32_t kLibraryLocks = 0x82973470;
constexpr int kLibraryLockNumber = 4;

// The C++ library's exit functions (_Atexit's table) and its next slot.
constexpr uint32_t kLibraryExitFunctions = 0x82973570;
constexpr uint32_t kLibraryExitNext = 0x8265B164;
constexpr uint32_t kLibraryExitSlots = 10;

// The run-time error messages (_NMSG_WRITE's table): 23 pairs of an error
// number and its text.
struct RuntimeMessage {
  u32_be number;
  u32_be text;
};
GUEST_SIZE(RuntimeMessage, 8);
constexpr uint32_t kRuntimeMessages = 0x8265B768;
constexpr int kRuntimeMessageCount = 23;
// The banner's two messages (_FF_MSGBANNER): _RT_CRNL and _RT_BANNER.
constexpr uint32_t kMessageNewLine = 252, kMessageBanner = 255;
// _RT_HEAPINIT, when the process heap is missing.
constexpr uint32_t kMessageNoHeap = 30;

// errno's ENOMEM.
constexpr uint32_t kErrnoNoMemory = 12;

u32_be& Word(uint32_t address) { return *At<u32_be>(address); }

LockEntry& LockAt(int32_t number) { return At<LockEntry>(kLockTable)[number]; }

}  // namespace

// __crtInitCritSecAndSpinCount: the function word, set to the default on
// first use.
uint32_t InitSectionWithSpin(Guest& g, uint32_t section, uint32_t spin) {
  u32_be& function = Word(kSectionInitFunction);
  if (function == 0) {
    function = kSectionInitDefault;
  }
  return g.CallAddress(function, section, spin);
}


// The default section maker (sub_82598FE0).
uint32_t InitSection(Guest&, uint32_t section) {
  guest::kernel::InitializeCriticalSection(section);  // Xbox kernel: RtlInitializeCriticalSection
  return 1;
}

// _mtinitlocks (sub_82598C48): a preallocated section for each entry that
// asks for one; on a failure that entry is cleared and 0 comes back.
bool InitLocks(Guest& g) {
  uint32_t next_section = kPreallocatedSections;
  for (int i = 0; i < kLockCount; i++) {
    LockEntry& entry = LockAt(i);
    if (entry.kind != kPreallocatedLock) {
      continue;
    }
    entry.section = next_section;
    const uint32_t section = next_section;
    next_section += kCriticalSectionSize;
    if (InitSectionWithSpin(g, section, kLockSpinCount) == 0) {
      LockAt(i).section = 0;
      return false;
    }
  }
  return true;
}

// _mtdeletelocks (sub_82598CD0): frees the sections made on demand (the
// preallocated ones stay).
void DeleteLocks(Guest& g) {
  for (int i = 0; i < kLockCount; i++) {
    LockEntry& entry = LockAt(i);
    if (entry.section != 0 && entry.kind != kPreallocatedLock) {
      memory::Free(g, entry.section);
      entry.section = 0;
    }
  }
}

// _mtinitlocknum (sub_82598D60): makes lock `number`'s section on first use;
// 1, or 0 with errno ENOMEM.
uint32_t InitLock(Guest& g, int32_t number) {
  if (memory::ProcessHeapHandle() == 0) {  // GetProcessHeap: none is fatal
    WriteMessageBanner(g);
    WriteRuntimeMessage(g, kMessageNoHeap);
    crt::ExitRoutine(g, 255u);  // the first exit routine: KeBugCheck
  }
  if (LockAt(number).section != 0) {
    return 1;
  }
  const uint32_t section = memory::Malloc(g, kCriticalSectionSize);
  if (section == 0) {
    *At<u32_be>(ErrnoAddress(g)) = kErrnoNoMemory;
    return 0;
  }
  uint32_t result = 1;
  Lock(g, kLockTableLock);
  if (LockAt(number).section == 0) {
    if (InitSectionWithSpin(g, section, kLockSpinCount) == 0) {
      memory::Free(g, section);
      *At<u32_be>(ErrnoAddress(g)) = kErrnoNoMemory;
      result = 0;
    } else {
      LockAt(number).section = section;
    }
  } else {
    memory::Free(g, section);  // another thread made it first
  }
  Unlock(g, kLockTableLock);
  return result;
}

// _freefls (sub_8258FFB0): a thread's data and the buffers it owns.
void FreeThreadData(Guest& g, uint32_t data) {
  if (data == 0) {
    return;
  }
  ThreadData* thread = At<ThreadData>(data);
  const uint32_t buffers[] = {thread->error_text,       thread->name_buffer,
                              thread->wide_name_buffer, thread->time_text,
                              thread->time_fields,      thread->conversion_buffer};
  for (uint32_t buffer : buffers) {
    if (buffer != 0) {
      memory::Free(g, buffer);
    }
  }
  if (thread->exception_actions != kExceptionActionTable) {
    memory::Free(g, thread->exception_actions);
  }
  memory::Free(g, data);
}

// _freeptd (sub_82590060): `data`, or the calling thread's when 0, freed and
// its slot emptied.
void FreeThreadDataOf(Guest& g, uint32_t data) {
  if (Word(kDataIndex) != kNoIndex) {
    ProcessorBlock* processor = kernel::CurrentProcessor(g);
    if (data == 0 && guest::kernel::ThreadSlotValue(processor, Word(kGetterIndex)) != 0) {
      const uint32_t getter = guest::kernel::ThreadSlotValue(processor, Word(kGetterIndex));
      data = g.CallAddress(getter, uint32_t(Word(kDataIndex)));
    }
    g.CallAddress(Word(kSlotSetValue), uint32_t(Word(kDataIndex)), 0u);
    FreeThreadData(g, data);
  }
  if (Word(kGetterIndex) != kNoIndex) {
    guest::kernel::SetThreadSlotValue(kernel::CurrentProcessor(g), Word(kGetterIndex), 0);
  }
}

// The runtime's thread notify routine (sub_825990C0): a hook as a thread
// starts; a hook and the thread's data freed as it ends.
void NotifyThread(Guest& g, uint32_t starting) {
  if (starting != 0) {
    const uint32_t hook = Word(kThreadStartHook);
    if (hook != 0) {
      g.CallAddress(hook, starting);
    }
    return;
  }
  const uint32_t hook = Word(kThreadEndHook);
  if (hook != 0) {
    g.CallAddress(hook, starting);
  }
  FreeThreadDataOf(g, 0);
}

void EndThreads(Guest& g) {
  if (Word(kDataIndex) != kNoIndex) {
    g.CallAddress(Word(kSlotFree), uint32_t(Word(kDataIndex)));
    Word(kDataIndex) = kNoIndex;
  }
  if (Word(kGetterIndex) != kNoIndex) {
    guest::kernel::FreeThreadSlot(kernel::CurrentProcessor(g), Word(kGetterIndex));
    Word(kGetterIndex) = kNoIndex;
  }
  DeleteLocks(g);
}

bool InitThreads(Guest& g) {
  Word(kSlotAlloc) = kTlsAllocStandIn;
  Word(kSlotGetValue) = kTlsGetValueThunk;
  Word(kSlotSetValue) = kTlsSetValueThunk;
  Word(kSlotFree) = kTlsFreeThunk;
  ProcessorBlock* processor = kernel::CurrentProcessor(g);
  const uint32_t getter_index = guest::kernel::AllocateThreadSlot(processor);
  Word(kGetterIndex) = getter_index;
  if (getter_index == kNoIndex) {
    return false;
  }
  if (guest::kernel::SetThreadSlotValue(processor, getter_index, Word(kSlotGetValue)) == 0) {
    return false;
  }
  game::crt::InitPointers();  // _init_pointers
  if (!InitLocks(g)) {
    EndThreads(g);
    return false;
  }
  const uint32_t data_index = g.CallAddress(Word(kSlotAlloc), kFreeThreadData);
  Word(kDataIndex) = data_index;
  if (data_index == kNoIndex) {
    EndThreads(g);
    return false;
  }
  const uint32_t data = memory::Calloc(g, 1, sizeof(ThreadData));
  if (data == 0 ||
      g.CallAddress(Word(kSlotSetValue), uint32_t(Word(kDataIndex)), data) == 0) {
    EndThreads(g);
    return false;
  }
  ThreadData* thread = At<ThreadData>(data);
  thread->rand_seed = 1;
  thread->exception_actions = kExceptionActionTable;
  const uint32_t thread_id = threads::CurrentThreadId(g);  // GetCurrentThreadId
  thread->thread_id = thread_id;
  thread->handle = kNoHandle;
  ThreadNotifyRecord* record = At<ThreadNotifyRecord>(kThreadNotifyRecord);
  record->routine = kThreadNotifyRoutine;
  threads::RegisterThreadNotifyRoutine(g, At<ThreadNotifyRecord>(kThreadNotifyRecord), 1u);  // XRegisterThreadNotifyRoutine
  return true;
}

uint32_t InitExitTable(Guest& g) {
  const uint32_t table = memory::Calloc(g, 32, 4);
  Word(kExitTableBegin) = table;
  Word(kExitTableEnd) = table;
  if (table == 0) {
    return 24;
  }
  Word(table) = 0;
  return 0;
}

int32_t InitFileHandles(Guest& g) {
  const uint32_t block = memory::Calloc(g, kHandlesPerBlock, sizeof(HandleInfo));
  if (block == 0) {
    return -1;
  }
  Word(kHandleCount) = kHandlesPerBlock;
  Word(kHandleBlocks) = block;
  for (int i = 0; i < kHandlesPerBlock; i++) {
    HandleInfo& info = At<HandleInfo>(Word(kHandleBlocks))[i];
    info.flags = 0;
    info.pipe_char = '\n';
    info.lock_made = 0;
    info.text_mode = 0;
    info.peek_chars[0] = '\n';
    info.peek_chars[1] = '\n';
    info.os_handle = kNoHandle;
  }
  for (int i = 0; i < kStandardHandles; i++) {
    HandleInfo& info = At<HandleInfo>(Word(kHandleBlocks))[i];
    info.flags = kStandardHandleFlags;
    info.os_handle = kStandardHandleMissing;
  }
  return 0;
}

uint32_t InitStreams(Guest& g) {
  u32_be& count = Word(kStreamCount);
  if (count == 0) {
    count = kDefaultStreams;
  } else if (int32_t(uint32_t(count)) < int32_t(kStaticStreams)) {
    count = kStaticStreams;
  }
  uint32_t table = memory::Calloc(g, count, 4);
  Word(kStreamTable) = table;
  if (table == 0) {
    count = kStaticStreams;
    table = memory::Calloc(g, kStaticStreams, 4);
    Word(kStreamTable) = table;
    if (table == 0) {
      return 26;
    }
  }
  for (uint32_t i = 0; i < kStaticStreams; i++) {
    At<u32_be>(Word(kStreamTable))[i] = kStandardStreamTable + i * sizeof(Stream);
  }
  // A standard stream whose handle has no OS handle is marked closed (-2).
  for (int i = 0; i < kStandardHandles; i++) {
    const uint32_t os_handle = HandleInfoOf(i).os_handle;
    if (os_handle == kNoHandle || os_handle == kStandardHandleMissing || os_handle == 0) {
      At<Stream>(kStandardStreamTable)[i].file = -2;
    }
  }
  return 0;
}

// setSBCS (sub_8259C338): the information block as the single-byte code
// page has it.
void SetSingleByteCodePage(uint32_t info) {
  struct MultibyteInfo {
    u32_be references;
    u32_be code_page;
    u32_be is_multibyte;
    u32_be locale_id;
    guest::u16_be lead_byte_ranges[6];
    uint8_t character_types[257];
    uint8_t case_map[256];
  };
  GUEST_OFFSET(MultibyteInfo, lead_byte_ranges, 16);
  GUEST_OFFSET(MultibyteInfo, character_types, 28);
  GUEST_OFFSET(MultibyteInfo, case_map, 285);
  // In this order: the block may be the template itself (the C locale's is),
  // and then it ends up zeroed, as on the console.
  MultibyteInfo* block = At<MultibyteInfo>(info);
  const MultibyteInfo* source = At<MultibyteInfo>(kSingleByteTemplate);
  std::memset(block->character_types, 0, sizeof(block->character_types));
  block->code_page = 0;
  block->is_multibyte = 0;
  block->locale_id = 0;
  for (auto& range : block->lead_byte_ranges) {
    range = 0;
  }
  for (size_t i = 0; i < sizeof(block->character_types); i++) {
    block->character_types[i] = source->character_types[i];
  }
  for (size_t i = 0; i < sizeof(block->case_map); i++) {
    block->case_map[i] = source->case_map[i];
  }
}

uint32_t InitMultibyteTable(Guest& g) {
  if (Word(kMultibyteTableDone) == 0) {
    const uint32_t info = Word(kMultibyteInfoPointer);
    Word(kMultibyteCodePage) = kCodePageNone;
    Word(kIsMultibyteCodePage) = 0;
    SetSingleByteCodePage(info);
    Word(kMultibyteTableDone) = 1;
  }
  return 0;
}

uint32_t AcquireLibraryLocks(Guest& g, uint32_t object) {
  if (AtomicAddGuestWord(At<u32_be>(kLibraryLockCount), 1) == 0) {
    for (int i = 0; i < kLibraryLockNumber; i++) {
      crt::InitializeCriticalSection(
          g, kLibraryLocks + i * kCriticalSectionSize);  // InitializeCriticalSection
    }
  }
  return object;
}

// The sections are left as they are: their destructor does nothing
// (sub_821611F0).
void ReleaseLibraryLocks() { AtomicAddGuestWord(At<u32_be>(kLibraryLockCount), -1); }

void RunLibraryExitFunctions(Guest& g) {
  u32_be& next = Word(kLibraryExitNext);
  uint32_t slot = next;
  while (slot < kLibraryExitSlots) {
    const uint32_t function = At<u32_be>(kLibraryExitFunctions)[slot];
    next = slot + 1;
    if (function != 0) {
      g.CallAddress(function);
    }
    slot = next;
  }
}

// _NMSG_WRITE (sub_82594818): the message for `number` to the debugger.
void WriteRuntimeMessage(Guest& g, uint32_t number) {
  for (int i = 0; i < kRuntimeMessageCount; i++) {
    const RuntimeMessage& message = At<RuntimeMessage>(kRuntimeMessages)[i];
    if (message.number == number) {
      game::xapi::OutputDebugText(g, uint32_t(message.text));  // OutputDebugStringA
      return;
    }
  }
}

// _FF_MSGBANNER (sub_82594860).
void WriteMessageBanner(Guest& g) {
  WriteRuntimeMessage(g, kMessageNewLine);
  WriteRuntimeMessage(g, kMessageBanner);
}

// _getbuf (sub_8259A200): a 4 KB buffer for the stream, or its own 2-byte
// character buffer when there's no memory.
void GiveStreamBuffer(Guest& g, Stream* stream) {
  Word(kStreamBuffersMade) = Word(kStreamBuffersMade) + 1;
  const uint32_t buffer = memory::Malloc(g, kStreamBufferSize);
  stream->base = buffer;
  if (buffer != 0) {
    stream->buffer_size = int32_t(kStreamBufferSize);
    stream->flags = stream->flags | kStreamOwnBuffer;
  } else {
    stream->base = guest::AddressOf(&stream->char_buffer);
    stream->buffer_size = 2;
    stream->flags = stream->flags | kStreamNoBuffer;
  }
  stream->count = 0;
  stream->ptr = uint32_t(stream->base);
}

// _wctomb_s_l in the C locale (sub_8259C1D8): a wide character to one byte
// at `destination` (room for `size`); `*written` (when given) the bytes
// written, -1 on an error. 0, or the errno: EINVAL for a size past 2 GB,
// EILSEQ for a character past 255 (the buffer cleared), ERANGE for no room.
int32_t WideCharToByte(Guest& g, uint32_t written, uint32_t destination, uint32_t size,
                       uint32_t ch) {
  if (destination == 0 && size != 0) {
    if (written != 0) {
      Word(written) = 0;
    }
    return 0;
  }
  if (written != 0) {
    Word(written) = 0xFFFFFFFFu;
  }
  if (size > 0x7FFFFFFFu) {
    *At<u32_be>(ErrnoAddress(g)) = 22;  // EINVAL
    InvalidParameter(g);
    return 22;
  }
  if ((ch & 0xFFFF) > 255) {
    if (destination != 0 && size != 0) {
      FillMemory(destination, 0, size);
    }
    *At<u32_be>(ErrnoAddress(g)) = 42;  // EILSEQ
    return int32_t(uint32_t(*At<u32_be>(ErrnoAddress(g))));
  }
  if (destination != 0) {
    if (size == 0) {
      *At<u32_be>(ErrnoAddress(g)) = 34;  // ERANGE
      InvalidParameter(g);
      return 34;
    }
    *At<uint8_t>(destination) = uint8_t(ch);
  }
  if (written != 0) {
    Word(written) = 1;
  }
  return 0;
}

// The text of run-time error `number`, or 0.
uint32_t RuntimeMessageText(uint32_t number) {
  for (int i = 0; i < kRuntimeMessageCount; i++) {
    const RuntimeMessage& message = At<RuntimeMessage>(kRuntimeMessages)[i];
    if (message.number == number) {
      return message.text;
    }
  }
  return 0;
}

}  // namespace crt

}  // namespace game

// The overrides

#define SBX_CRT_INIT_FALLBACK(name)  \
  GUEST_FUNC_PROLOGUE();             \
  guest::Guest g(ctx, base);

namespace crt = game::crt;

// _mtinit: 1 when made.
extern "C" GUEST_FUNC(sub_825900F8) {
  SBX_CRT_INIT_FALLBACK(sub_825900F8)
  ctx.r3.u64 = crt::InitThreads(g) ? 1 : 0;
}

// _mtterm
extern "C" GUEST_FUNC(sub_8258FE38) {
  SBX_CRT_INIT_FALLBACK(sub_8258FE38)
  crt::EndThreads(g);
}

// TlsAlloc's stand-in for the slot allocator (the destructor in r3 unused).
extern "C" GUEST_FUNC(sub_8258FDE8) {
  SBX_CRT_INIT_FALLBACK(sub_8258FDE8)
  ctx.r3.u64 = guest::kernel::AllocateThreadSlot(game::kernel::CurrentProcessor(g));  // KeTlsAlloc
}

// _mtinitlocks
extern "C" GUEST_FUNC(sub_82598C48) {
  SBX_CRT_INIT_FALLBACK(sub_82598C48)
  ctx.r3.u64 = crt::InitLocks(g) ? 1 : 0;
}

// _mtdeletelocks
extern "C" GUEST_FUNC(sub_82598CD0) {
  SBX_CRT_INIT_FALLBACK(sub_82598CD0)
  crt::DeleteLocks(g);
}

// _mtinitlocknum: r3 the lock's number.
extern "C" GUEST_FUNC(sub_82598D60) {
  SBX_CRT_INIT_FALLBACK(sub_82598D60)
  ctx.r3.u64 = crt::InitLock(g, ctx.r3.s32);
}

// __crtInitCritSecAndSpinCount's default: r3 the section.
extern "C" GUEST_FUNC(sub_82598FE0) {
  SBX_CRT_INIT_FALLBACK(sub_82598FE0)
  ctx.r3.u64 = crt::InitSection(g, ctx.r3.u32);
}

// __crtInitCritSecAndSpinCount: r3 the section, r4 the spin count.
extern "C" GUEST_FUNC(sub_82599010) {
  SBX_CRT_INIT_FALLBACK(sub_82599010)
  ctx.r3.u64 = crt::InitSectionWithSpin(g, ctx.r3.u32, ctx.r4.u32);
}

// The runtime's thread notify routine: r3 1 as a thread starts, 0 as it ends.
extern "C" GUEST_FUNC(sub_825990C0) {
  SBX_CRT_INIT_FALLBACK(sub_825990C0)
  crt::NotifyThread(g, ctx.r3.u32);
}

// _freefls: r3 the thread's data.
extern "C" GUEST_FUNC(sub_8258FFB0) {
  SBX_CRT_INIT_FALLBACK(sub_8258FFB0)
  crt::FreeThreadData(g, ctx.r3.u32);
}

// _freeptd: r3 the thread's data, or 0 for the calling thread's.
extern "C" GUEST_FUNC(sub_82590060) {
  SBX_CRT_INIT_FALLBACK(sub_82590060)
  crt::FreeThreadDataOf(g, ctx.r3.u32);
}

// __onexitinit
extern "C" GUEST_FUNC(sub_8258C680) {
  SBX_CRT_INIT_FALLBACK(sub_8258C680)
  ctx.r3.u64 = crt::InitExitTable(g);
}

// _ioinit
extern "C" GUEST_FUNC(sub_8259A0D8) {
  SBX_CRT_INIT_FALLBACK(sub_8259A0D8)
  ctx.r3.s64 = crt::InitFileHandles(g);
}

// _initstdio
extern "C" GUEST_FUNC(sub_82592F48) {
  SBX_CRT_INIT_FALLBACK(sub_82592F48)
  ctx.r3.u64 = crt::InitStreams(g);
}

// __initmbctable
extern "C" GUEST_FUNC(sub_8259C3C8) {
  SBX_CRT_INIT_FALLBACK(sub_8259C3C8)
  ctx.r3.u64 = crt::InitMultibyteTable(g);
}

// setSBCS: r3 the multibyte information block.
extern "C" GUEST_FUNC(sub_8259C338) {
  SBX_CRT_INIT_FALLBACK(sub_8259C338)
  crt::SetSingleByteCodePage(ctx.r3.u32);
}

// _Init_locks::_Init_locks: r3 the object, returned.
extern "C" GUEST_FUNC(sub_8258C350) {
  SBX_CRT_INIT_FALLBACK(sub_8258C350)
  ctx.r3.u64 = crt::AcquireLibraryLocks(g, ctx.r3.u32);
}

// _Init_locks::~_Init_locks
extern "C" GUEST_FUNC(sub_8258C3C0) {
  SBX_CRT_INIT_FALLBACK(sub_8258C3C0)
  crt::ReleaseLibraryLocks();
}

// The C++ library's exit functions (r3 unused).
extern "C" GUEST_FUNC(sub_8258C4B0) {
  SBX_CRT_INIT_FALLBACK(sub_8258C4B0)
  crt::RunLibraryExitFunctions(g);
}

// The float conversions' set-up through _cinit's pointer: _cfltcvt_init.
extern "C" GUEST_FUNC(sub_8258C5C8) {
  SBX_CRT_INIT_FALLBACK(sub_8258C5C8)
  game::crt::InitFloatConversion();  // _cfltcvt_init
}

// __CxxRestoreUnhandledExceptionFilter: the filter that was set before the
// C++ one (an exit function).
extern "C" GUEST_FUNC(sub_8259A800) {
  SBX_CRT_INIT_FALLBACK(sub_8259A800)
  game::threads::SetUnhandledExceptionFilter(uint32_t(*guest::At<guest::u32_be>(crt::kPreviousExceptionFilter)));
}

// _NMSG_WRITE: r3 the error's number.
extern "C" GUEST_FUNC(sub_82594818) {
  SBX_CRT_INIT_FALLBACK(sub_82594818)
  crt::WriteRuntimeMessage(g, ctx.r3.u32);
}

// _FF_MSGBANNER
extern "C" GUEST_FUNC(sub_82594860) {
  SBX_CRT_INIT_FALLBACK(sub_82594860)
  crt::WriteMessageBanner(g);
}

// _getbuf: r3 the stream.
extern "C" GUEST_FUNC(sub_8259A200) {
  SBX_CRT_INIT_FALLBACK(sub_8259A200)
  crt::GiveStreamBuffer(g, guest::At<game::crt::Stream>(ctx.r3.u32));
}

// _ValidateExecute: nonzero for a nonzero address.
extern "C" GUEST_FUNC(sub_8259E380) {
  GUEST_FUNC_PROLOGUE();
  ctx.r3.u64 = ctx.r3.u32 != 0 ? 1 : 0;
}

// _crt_debugger_hook: its word cleared (r3 unused).
extern "C" GUEST_FUNC(sub_8259C328) {
  GUEST_FUNC_PROLOGUE();
  *guest::At<guest::u32_be>(crt::kDebuggerHookWord) = 0;
}

// _wctomb_s_l: r3 where the count goes, r4 the buffer, r5 its size, r6 the
// character, r7 the locale (the C locale's: unused).
extern "C" GUEST_FUNC(sub_8259C1D8) {
  SBX_CRT_INIT_FALLBACK(sub_8259C1D8)
  ctx.r3.s64 = crt::WideCharToByte(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// wctomb_s: _wctomb_s_l with no locale.
extern "C" GUEST_FUNC(sub_8259C300) {
  SBX_CRT_INIT_FALLBACK(sub_8259C300)
  ctx.r3.s64 = crt::WideCharToByte(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// _exit: doexit(code, 1, 0).
extern "C" GUEST_FUNC(sub_8258FD68) {
  SBX_CRT_INIT_FALLBACK(sub_8258FD68)
  game::crt::Exit(g, ctx.r3.u32);  // doexit
}

// _fptrap, the float conversions' placeholder before their set-up: run-time
// error R6002 (no floating point support).
extern "C" GUEST_FUNC(sub_8259BF68) {
  SBX_CRT_INIT_FALLBACK(sub_8259BF68)
  game::crt::RuntimeErrorExit(g, 2u);  // _amsg_exit
}
