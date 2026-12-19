// Native C runtime helpers (--native_c_runtime): the array loops, the wide
// string helpers, rand, the start-up tables, the per-thread data, errno, the
// runtime's locks and the exit table. The math library is in
// c_runtime_math.cpp, the formatters in c_runtime_format.cpp, the string and
// memory functions in c_runtime_strings.cpp; the heap is native_memory's.

#include "base/settings.h"
#include "game/guest_types.h"
#include "game/std_types.h"
#include "game/c_runtime.h"
#include "game/memory.h"

SBX_SETTING_BOOL(native_c_runtime, true, "Overrides", "Runtime", "C runtime helpers.");

namespace {

using guest::At;
using guest::Guest;
using guest::u16_be;
using guest::u32_be;


bool On() { return SBX_GET(native_c_runtime); }

uint32_t ToLowerAscii(uint32_t c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

}  // namespace

namespace game {

// The vector constructor iterator: `constructor` on each of `count` elements of `size` bytes.
void ArrayConstruct(Guest& g, void* first, uint32_t size, int32_t count, uint32_t constructor) {
  for (int32_t i = 0; i < count; i++) {
    g.CallAddress(constructor, guest::AddressOf(first) + size * i);
  }
}

// The vector destructor iterator: last to first.
void ArrayDestroy(Guest& g, void* first, uint32_t size, int32_t count, uint32_t destructor) {
  for (int32_t i = count - 1; i >= 0; i--) {
    g.CallAddress(destructor, guest::AddressOf(first) + size * i);
  }
}

}  // namespace game

// The vector constructor iterator
extern "C" REX_FUNC(sub_82091278) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_82091278(ctx, base);
    return;
  }
  Guest g(ctx, base);
  game::ArrayConstruct(g, At<void>(ctx.r3.u32), ctx.r4.u32, ctx.r5.s32, ctx.r6.u32);
}

// The vector destructor iterator: last to first.
extern "C" REX_FUNC(sub_820900C0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_820900C0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  game::ArrayDestroy(g, At<void>(ctx.r3.u32), ctx.r4.u32, ctx.r5.s32, ctx.r6.u32);
}

// wcslen
extern "C" REX_FUNC(sub_8258F2F8) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8258F2F8(ctx, base);
    return;
  }
  Guest g(ctx, base);
  const u16_be* text = At<u16_be>(ctx.r3.u32);
  int32_t length = 0;
  while (text[length] != 0) {
    length++;
  }
  ctx.r3.s64 = length;
}

// wcscmp
extern "C" REX_FUNC(sub_8258D630) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8258D630(ctx, base);
    return;
  }
  Guest g(ctx, base);
  const u16_be* a = At<u16_be>(ctx.r3.u32);
  const u16_be* b = At<u16_be>(ctx.r4.u32);
  while (*a == *b && *b != 0) {
    a++;
    b++;
  }
  ctx.r3.s64 = *a < *b ? -1 : *a > *b ? 1 : 0;
}

// ASCII case-blind strncmp.
extern "C" REX_FUNC(sub_82592128) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_82592128(ctx, base);
    return;
  }
  Guest g(ctx, base);
  const uint8_t* a = At<uint8_t>(ctx.r3.u32);
  const uint8_t* b = At<uint8_t>(ctx.r4.u32);
  int32_t difference = 0;
  for (uint32_t left = ctx.r5.u32; left != 0; left--) {
    const uint32_t x = ToLowerAscii(*a++), y = ToLowerAscii(*b++);
    difference = int32_t(x - y);
    if (difference != 0 || x == 0) {
      break;
    }
  }
  ctx.r3.s64 = difference;
}

// rand
extern "C" REX_FUNC(sub_8258F558) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8258F558(ctx, base);
    return;
  }
  Guest g(ctx, base);
  // _getptd ends the program when it has no data; the address stays 0 as the original reads it.
  auto* thread = reinterpret_cast<game::crt::ThreadData*>(
      guest::Host(guest::AddressOf(game::crt::GetThreadData(g))));
  const uint32_t seed = thread->rand_seed * 214013u + 2531011u;
  thread->rand_seed = seed;
  ctx.r3.u64 = (seed >> 16) & 0x7FFF;
}

// Start-up and handlers

namespace {

// _cfltcvt's table.
constexpr uint32_t kFloatConversionTable = 0x8265B73C;
constexpr uint32_t kFloatConversionHelpers[10] = {
    0x825945E8, 0x82593998, 0x82593988, 0x82593990, 0x82593908,
    0x825945E8, 0x82594598, 0x82593928, 0x82593850, 0x825937B0,
};

constexpr uint32_t kHandler829735D0 = 0x829735D0;
constexpr uint32_t kHandler829735D8 = 0x829735D8;
constexpr uint32_t kHandler8297378C = 0x8297378C;
constexpr uint32_t kHandler82973788 = 0x82973788;
constexpr uint32_t kHandler82973788Default = 0x82598F08;
constexpr uint32_t kHandler8297A760 = 0x8297A760;
constexpr uint32_t kHandler8265B490 = 0x8265B490;
constexpr uint32_t kHandler8265B490Default = 0x8258FD68;

void SetWord(uint32_t address, uint32_t value) { *At<u32_be>(address) = value; }

}  // namespace

// RoutePosition::~RoutePosition (an empty destructor): r3 left as it is.
extern "C" REX_FUNC(sub_821611F0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_821611F0(ctx, base);
    return;
  }
}

// _cfltcvt_init
extern "C" REX_FUNC(sub_8258C530) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8258C530(ctx, base);
    return;
  }
  Guest g(ctx, base);
  for (int i = 0; i < 10; i++) {
    At<u32_be>(kFloatConversionTable)[i] = kFloatConversionHelpers[i];
  }
}

// _init_pointers
extern "C" REX_FUNC(sub_8258FD88) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8258FD88(ctx, base);
    return;
  }
  Guest g(ctx, base);
  SetWord(kHandler829735D0, 0);
  SetWord(kHandler8297378C, 0);
  SetWord(kHandler8297A760, 0);
  SetWord(kHandler829735D8, 0);
  SetWord(kHandler82973788, kHandler82973788Default);
  SetWord(kHandler8265B490, kHandler8265B490Default);
  ctx.r3.u64 = 0;
}

// _vsnprintf: _vsnprintf_l with no locale.
extern "C" REX_FUNC(sub_82590A78) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_82590A78(ctx, base);
    return;
  }
  Guest g(ctx, base);
  g.Call(sub_82590980, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, 0u, ctx.r6.u32);
}

// The handlers' setters. Return r3.
#define SBX_HANDLER_SETTER(address, global)   \
  extern "C" REX_FUNC(sub_##address) {        \
    REX_FUNC_PROLOGUE();                      \
    if (!On()) {                              \
      __imp__sub_##address(ctx, base);        \
      return;                                 \
    }                                         \
    Guest g(ctx, base);                       \
    SetWord(global, ctx.r3.u32);              \
  }

SBX_HANDLER_SETTER(82592BB8, kHandler829735D0)
SBX_HANDLER_SETTER(82594890, kHandler829735D8)
SBX_HANDLER_SETTER(82595730, kHandler8297A760)
SBX_HANDLER_SETTER(82598FD0, kHandler8297378C)

#undef SBX_HANDLER_SETTER

// Returns r3.
extern "C" REX_FUNC(sub_82598FB8) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_82598FB8(ctx, base);
    return;
  }
  Guest g(ctx, base);
  SetWord(kHandler82973788, kHandler82973788Default);
}

// Per-thread data, errno and the runtime's locks

namespace game::crt {

namespace {

// The per-thread data's slot: TlsGetValue's index for the getter, and the index the getter
// takes (__getvalueindex, __flsindex).
constexpr uint32_t kGetterIndex = 0x8265B498;
constexpr uint32_t kDataIndex = 0x8265B494;
// The getter and setter (FlsGetValue and FlsSetValue, or their TLS stand-ins).
constexpr uint32_t kDataGetter = 0x829735C0;
constexpr uint32_t kDataSetter = 0x829735C4;
// The multibyte information a new thread starts with (__initialmbcinfo).
constexpr uint32_t kInitialMultibyteInfo = 0x8265BB40;
// errno and _doserrno when a thread has no data.
constexpr uint32_t kFallbackErrno = 0x8265B338, kFallbackDosErrno = 0x8265B33C;
// The OS error to errno table (45 pairs).
struct OsErrorEntry {
  u32_be os_error;
  u32_be errno_code;
};
constexpr uint32_t kOsErrorTable = 0x8265B1D0;
constexpr int kOsErrorCount = 45;
// The runtime's locks: a critical section pointer and a flag each.
constexpr uint32_t kLockTable = 0x8265BA20;
constexpr int32_t kExitLock = 8;
// The exit table (__onexitbegin, __onexitend).
constexpr uint32_t kExitTableBegin = 0x8297A774, kExitTableEnd = 0x8297A770;

}  // namespace

// TlsSetValue on the getter's slot when it's empty (__set_flsgetvalue).
void SetDataGetter(Guest& g) {
  if (g.Call(__imp__KeTlsGetValue, uint32_t(*At<u32_be>(kGetterIndex))) == 0) {
    g.Call(__imp__KeTlsSetValue, uint32_t(*At<u32_be>(kGetterIndex)),
           uint32_t(*At<u32_be>(kDataGetter)));
  }
}

ThreadData* GetThreadDataOrNull(Guest& g) {
  const uint32_t last_error = g.Call(sub_82293960);  // GetLastError
  SetDataGetter(g);
  const uint32_t getter = g.Call(__imp__KeTlsGetValue, uint32_t(*At<u32_be>(kGetterIndex)));
  uint32_t data = g.CallAddress(getter, uint32_t(*At<u32_be>(kDataIndex)));
  if (data == 0) {
    // The thread's first call: a zeroed block of its own.
    data = memory::Calloc(g, 1, sizeof(ThreadData));
    if (data != 0) {
      if (g.CallAddress(*At<u32_be>(kDataSetter), uint32_t(*At<u32_be>(kDataIndex)), data) != 0) {
        ThreadData* thread = At<ThreadData>(data);
        thread->rand_seed = 1;
        thread->multibyte_info = kInitialMultibyteInfo;
        thread->thread_id = g.Call(sub_8259F4D0);  // GetCurrentThreadId
        thread->handle = 0xFFFFFFFFu;
      } else {
        memory::Free(g, data);
        data = 0;
      }
    }
  }
  g.Call(sub_822949F8, last_error);  // SetLastError
  return At<ThreadData>(data);
}

ThreadData* GetThreadData(Guest& g) {
  ThreadData* thread = GetThreadDataOrNull(g);
  if (thread == nullptr) {
    g.Call(sub_8258FB48, 16);  // _amsg_exit(_RT_THREAD)
  }
  return thread;
}

uint32_t ErrnoAddress(Guest& g) {
  ThreadData* thread = GetThreadDataOrNull(g);
  return thread != nullptr ? guest::AddressOf(&thread->errno_value) : kFallbackErrno;
}

uint32_t DosErrnoAddress(Guest& g) {
  ThreadData* thread = GetThreadDataOrNull(g);
  return thread != nullptr ? guest::AddressOf(&thread->dos_errno) : kFallbackDosErrno;
}

int32_t ErrnoFromOsError(uint32_t error) {
  for (int i = 0; i < kOsErrorCount; i++) {
    const OsErrorEntry& entry = At<OsErrorEntry>(kOsErrorTable)[i];
    if (entry.os_error == error) {
      return int32_t(uint32_t(entry.errno_code));
    }
  }
  if (error - 19 <= 17) {
    return 13;  // EACCES: the write-protect to sharing-buffer errors
  }
  return error - 188 <= 14 ? 8 : 22;  // ENOEXEC for the bad-executable errors, else EINVAL
}

void SetErrnoFromOsError(Guest& g, uint32_t error) {
  ThreadData* thread = GetThreadDataOrNull(g);
  *At<u32_be>(thread != nullptr ? guest::AddressOf(&thread->dos_errno) : kFallbackDosErrno) = error;
  const int32_t code = ErrnoFromOsError(error);
  thread = GetThreadDataOrNull(g);
  *At<u32_be>(thread != nullptr ? guest::AddressOf(&thread->errno_value) : kFallbackErrno) =
      uint32_t(code);
}

void Lock(Guest& g, int32_t number) {
  const uint32_t entry = kLockTable + uint32_t(number) * 8;
  if (*At<u32_be>(entry) == 0u && g.Call(sub_82598D60, number) == 0) {  // _mtinitlocknum
    g.Call(sub_8258FB48, 17);  // _amsg_exit(_RT_LOCK)
  }
  g.Call(__imp__RtlEnterCriticalSection, uint32_t(*At<u32_be>(entry)));
}

void Unlock(Guest& g, int32_t number) {
  g.Call(__imp__RtlLeaveCriticalSection, uint32_t(*At<u32_be>(kLockTable + uint32_t(number) * 8)));
}

uint32_t RegisterExitFunction(Guest& g, uint32_t function) {
  Lock(g, kExitLock);
  uint32_t result = 0;
  const uint32_t begin = *At<u32_be>(kExitTableBegin);
  uint32_t end = *At<u32_be>(kExitTableEnd);
  const uint32_t used = end - begin;
  if (end >= begin && used + 4 >= 4) {
    bool room = true;
    const uint32_t size = g.Call(sub_825947A8, begin);  // _msize
    if (size < used + 4) {
      // Grown by up to 2 KB at a time, or by 16 bytes when that fails.
      const uint32_t grow = size < 2048 ? size : 2048;
      uint32_t table = 0;
      if (size + grow >= size) {
        table = memory::Realloc(g, begin, size + grow);
      }
      if (table == 0 && size + 16 >= size) {
        table = memory::Realloc(g, begin, size + 16);
      }
      if (table == 0) {
        room = false;
      } else {
        *At<u32_be>(kExitTableBegin) = table;
        end = table + uint32_t(int32_t(used) >> 2) * 4;
      }
    }
    if (room) {
      *At<u32_be>(end) = function;
      *At<u32_be>(kExitTableEnd) = end + 4;
      result = function;
    }
  }
  Unlock(g, kExitLock);
  return result;
}

}  // namespace game::crt

using game::crt::Guest;

// _getptd_noexit
extern "C" REX_FUNC(sub_8258FEB0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8258FEB0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = guest::AddressOf(game::crt::GetThreadDataOrNull(g));
}

// _getptd
extern "C" REX_FUNC(sub_8258FF70) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8258FF70(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = guest::AddressOf(game::crt::GetThreadData(g));
}

// __set_flsgetvalue
extern "C" REX_FUNC(sub_8258FDF0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8258FDF0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  game::crt::SetDataGetter(g);
}

// _errno
extern "C" REX_FUNC(sub_8258DA80) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8258DA80(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = game::crt::ErrnoAddress(g);
}

// __doserrno
extern "C" REX_FUNC(sub_8258DAB8) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8258DAB8(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = game::crt::DosErrnoAddress(g);
}

// _get_errno_from_oserr
extern "C" REX_FUNC(sub_8258DA18) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8258DA18(ctx, base);
    return;
  }
  ctx.r3.s64 = game::crt::ErrnoFromOsError(ctx.r3.u32);
}

// _dosmaperr
extern "C" REX_FUNC(sub_8258DAF0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8258DAF0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  game::crt::SetErrnoFromOsError(g, ctx.r3.u32);
}

// _lock
extern "C" REX_FUNC(sub_82598EA0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_82598EA0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  game::crt::Lock(g, ctx.r3.s32);
}

// _unlock
extern "C" REX_FUNC(sub_82598D40) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_82598D40(ctx, base);
    return;
  }
  Guest g(ctx, base);
  game::crt::Unlock(g, ctx.r3.s32);
}

// _lockexit
extern "C" REX_FUNC(sub_8258FB98) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8258FB98(ctx, base);
    return;
  }
  Guest g(ctx, base);
  game::crt::Lock(g, 8);
}

// _unlockexit
extern "C" REX_FUNC(sub_8258FBA0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8258FBA0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  game::crt::Unlock(g, 8);
}

// _onexit's __finally: _unlockexit.
extern "C" REX_FUNC(sub_8258C7C4) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8258C7C4(ctx, base);
    return;
  }
  Guest g(ctx, base);
  game::crt::Unlock(g, 8);
}

// _onexit
extern "C" REX_FUNC(sub_8258C6E0) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8258C6E0(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = game::crt::RegisterExitFunction(g, ctx.r3.u32);
}

// atexit: 0, or -1 when the table couldn't take it.
extern "C" REX_FUNC(sub_8258C7E8) {
  REX_FUNC_PROLOGUE();
  if (!On()) {
    __imp__sub_8258C7E8(ctx, base);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.s64 = game::crt::RegisterExitFunction(g, ctx.r3.u32) != 0 ? 0 : -1;
}
