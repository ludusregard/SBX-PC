// The game's start-up (xstart) as SBX's C++ (start_up.cpp), the C runtime's
// start-up under it (c_runtime_init.cpp) and the static initializers
// (static_init.cpp).
//
// The order is the original's: the process heap, the thread notify routines,
// the PAL 50 Hz check, the C runtime's per-thread data and locks, the system
// library's and the C runtime's initializers (the static initializers among
// them), then the game's main with the command line's words.

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace game {

using guest::Guest;

// Adds `delta` to a guest word as one atomic step, as the console's
// lwarx/stwcx. loops do (other threads may change the word at the same time);
// the new value.
uint32_t AtomicAddGuestWord(guest::u32_be* word, int32_t delta);

namespace start_up {

// xstart: everything the game's main thread does from its first instruction,
// main included; the title ends after it (main never returns in play).
void RunGame(Guest& g);

// The process heap's set-up; with no heap the title goes back to the
// dashboard (sub_82295700).
void SetUpHeapOrQuit(Guest& g);
// The system library's initializers (sub_822954E0): the table at
// kSystemInitializers, until one fails; its result (0 for all done).
uint32_t RunSystemInitializers(Guest& g);
// _cinit (sub_82295400): the float conversions' set-up, the C runtime's
// initializers (until one fails: its result) and the static initializers;
// 0 when all ran.
uint32_t RunRuntimeInitializers(Guest& g);
// The command line the kernel hands the title (sub_822953F0).
uint32_t CommandLine();
// _cexit (sub_8258FD78): doexit(0, 0, 1), the exit functions then back.
void CleanUpForExit(Guest& g);

// Calls each function of a guest table of initializers [begin, end): the
// one SBX has as C++ directly (RunKnownInitializer), the rest by address.
// The C runtime's _initterm skips 0 and -1 entries.
void RunInitializerTable(Guest& g, uint32_t begin, uint32_t end);
// _initterm_e: stops at the first entry that returns nonzero; that result.
uint32_t RunCheckedInitializerTable(Guest& g, uint32_t begin, uint32_t end);

// The initializer tables in the image's .data (writable: read each time).
constexpr uint32_t kSystemInitializers = 0x825F0000, kSystemInitializersEnd = 0x825F000C;
constexpr uint32_t kStaticInitializers = 0x825F0010, kStaticInitializersEnd = 0x825F0278;
constexpr uint32_t kRuntimeInitializers = 0x825F027C, kRuntimeInitializersEnd = 0x825F0288;

}  // namespace start_up

// The static initializers (static_init.cpp), in _initterm's order.
namespace static_init {

using Initializer = void (*)(Guest& g);
struct Entry {
  uint32_t address;       // the original's address in the image's table
  Initializer construct;  // null when it constructs nothing
  uint32_t destructor;    // registered with atexit after the constructor; 0 for none
};
// The 153 entries of the table at start_up::kStaticInitializers.
extern const Entry kTable[];
extern const int kTableSize;
// The entry for the initializer at `address`, or null.
const Entry* Find(uint32_t address);
// Constructs the entry's global and registers its destructor.
void Run(Guest& g, const Entry& entry);

}  // namespace static_init

// The C runtime's start-up (c_runtime_init.cpp).
namespace crt {

// _mtinit (sub_825900F8): the per-thread data's slots, the locks, the main
// thread's data and the thread notify routine that frees a thread's data;
// false when any of it fails (what was made is taken down again).
bool InitThreads(Guest& g);
// _mtterm (sub_8258FE38).
void EndThreads(Guest& g);
// __onexitinit (sub_8258C680): the atexit table, 32 entries; 0, or 24
// (ENOMEM) without it.
uint32_t InitExitTable(Guest& g);
// _ioinit (sub_8259A0D8): the first block of 32 file handles; 0, or -1.
int32_t InitFileHandles(Guest& g);
// _initstdio (sub_82592F48): the stream table; 0, or 26 without it.
uint32_t InitStreams(Guest& g);
// __initmbctable (sub_8259C3C8): the single-byte code page, once; 0.
uint32_t InitMultibyteTable(Guest& g);
// _Init_locks's constructor and destructor (sub_8258C350, sub_8258C3C0):
// the first makes the C++ library's four locks, the last leaves them.
uint32_t AcquireLibraryLocks(Guest& g, uint32_t object);
void ReleaseLibraryLocks();
// The C++ library's exit functions (sub_8258C4B0): the 10 slots, in order.
void RunLibraryExitFunctions(Guest& g);

// The runtime's locks: _mtinitlocks (sub_82598C48), _mtdeletelocks
// (sub_82598CD0), _mtinitlocknum (sub_82598D60: 1, or 0 with errno ENOMEM).
bool InitLocks(Guest& g);
void DeleteLocks(Guest& g);
uint32_t InitLock(Guest& g, int32_t number);
// __crtInitCritSecAndSpinCount (sub_82599010) and its default
// (sub_82598FE0): nonzero when the section was made.
uint32_t InitSectionWithSpin(Guest& g, uint32_t section, uint32_t spin);
uint32_t InitSection(Guest& g, uint32_t section);
// _freefls (sub_8258FFB0) and _freeptd (sub_82590060: 0 for the calling
// thread's data).
void FreeThreadData(Guest& g, uint32_t data);
void FreeThreadDataOf(Guest& g, uint32_t data);
// The runtime's thread notify routine (sub_825990C0).
void NotifyThread(Guest& g, uint32_t starting);
// setSBCS (sub_8259C338).
void SetSingleByteCodePage(uint32_t info);
// _NMSG_WRITE (sub_82594818) and _FF_MSGBANNER (sub_82594860): run-time
// error messages to the debugger; the text of one (0 for an unknown number).
void WriteRuntimeMessage(Guest& g, uint32_t number);
void WriteMessageBanner(Guest& g);
uint32_t RuntimeMessageText(uint32_t number);
// _wctomb_s_l (sub_8259C1D8).
int32_t WideCharToByte(Guest& g, uint32_t written, uint32_t destination, uint32_t size,
                       uint32_t ch);
// _getbuf (sub_8259A200).
struct Stream;
void GiveStreamBuffer(Guest& g, Stream* stream);

// The unhandled exception filter set before the C++ one, put back at exit.
constexpr uint32_t kPreviousExceptionFilter = 0x829737A8;

// The runtime's ends (c_runtime_exit.cpp): each logs the reason and its
// caller (the return address in `g`), then stops the game.
// doexit (sub_8258FC08), _amsg_exit (sub_8258FB48), the first exit routine
// (sub_8258FB90), _invoke_watson (sub_82595788).
[[noreturn]] void Exit(Guest& g, int32_t code);
[[noreturn]] void RuntimeErrorExit(Guest& g, uint32_t number);
[[noreturn]] void ExitRoutine(Guest& g, int32_t code);
[[noreturn]] void InvokeWatson(Guest& g);
// _CxxThrowException (sub_82592C10) and std::_Throw (sub_8258C158).
[[noreturn]] void ThrowCxxException(Guest& g, uint32_t object, uint32_t throw_info);
[[noreturn]] void Throw(Guest& g, uint32_t exception);
// The file streams' calls the game doesn't use: _lseeki64 (sub_8259C040),
// _read (sub_8259E1E8), _putwc_nolock (sub_8259D4F0), _flswbuf (sub_8259F2F8).
[[noreturn]] uint32_t SeekHandle(Guest& g, int32_t handle, uint64_t offset, int32_t origin);
[[noreturn]] int32_t ReadHandle(Guest& g, int32_t handle, uint32_t buffer, uint32_t count);
[[noreturn]] uint32_t PutWideChar(Guest& g, uint32_t ch, Stream* stream);
[[noreturn]] uint32_t FlushWideBuffer(Guest& g, uint32_t ch, Stream* stream);
// std::_Xlen (sub_8258C1A0) and std::_Xran (sub_8258C2D8): a string too long,
// a position past its end.
[[noreturn]] void LengthError(Guest& g);
[[noreturn]] void RangeError(Guest& g);
// _write (sub_82596C18) to the standard streams: to the log.
int32_t Write(Guest& g, int32_t handle, uint32_t buffer, uint32_t count);
// printf (sub_82591FE0): the arguments' words in the caller's parameter area
// (its stack + 24), where the stack ones would follow; to the log.
int32_t PrintFromWords(Guest& g, uint32_t format, const uint64_t* words, int count);
template <typename Format, typename... Args>
int32_t Print(Guest& g, Format format, Args... args) {
  static_assert(sizeof...(Args) <= 7);
  const uint64_t words[] = {Guest::Word(args)..., 0};
  return PrintFromWords(g, uint32_t(Guest::Word(format)), words, int(sizeof...(Args)));
}

}  // namespace crt

}  // namespace game
