// The C runtime's ends and its debugger output (--native_c_runtime_exit, off
// by default: these change what happens, so they wait for a play test).
//
// - exit, _exit, _cexit (doexit), abort, terminate, _amsg_exit, a pure
//   virtual call, _invoke_watson and the runtime's first exit routine: the
//   reason and the caller logged, the log flushed, a message box, the game
//   stopped. The console ends the title the same way (the game never exits
//   on its own: closing the window ends the process).
// - A C++ throw (_CxxThrowException, std::_Throw, the string's length and
//   range errors, the library's debug message, the C++ unhandled exception
//   filter): the exception's type and what() logged, then the same stop. The
//   game has no catch on its ordinary paths, so nothing unwinds.
// - printf, and fputs, fflush and _write on the standard streams: to SBX's
//   log (the console had no console: the text went nowhere). Other file
//   streams the game doesn't use: logged and stopped.

#include "game/start_up.h"

#include "base/log.h"
#include "base/settings.h"
#include "game/c_runtime.h"

#include <rex/system.h>
#ifdef SBX_OWN_MAIN
#include <SDL3/SDL.h>
#endif

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

SBX_SETTING_BOOL(native_c_runtime_exit, false, "Overrides", "Runtime",
                 "The C runtime's exits and C++ throws log and stop; its debugger output goes "
                 "to the log.");

namespace game::crt {

namespace {

using guest::At;
using guest::u32_be;

// The exception's description (ThrowInfo) _CxxThrowException is handed, and
// what it points at: the list of types a catch could take it as, the most
// derived first.
struct ThrowInfo {
  u32_be attributes;
  u32_be destructor;
  u32_be forward_compat;
  u32_be catchable_types;
};
GUEST_SIZE(ThrowInfo, 16);
struct CatchableTypes {
  u32_be count;
  u32_be types[1];
};
struct CatchableType {
  u32_be properties;
  u32_be type;  // its type descriptor
  uint8_t unknown_8[12];
  u32_be size;
  u32_be copy;
};
GUEST_SIZE(CatchableType, 28);
// A type descriptor: its decorated name at +8 (".?AVlength_error@std@@").
constexpr uint32_t kTypeName = 8;

// An exception record (EXCEPTION_RECORD) as the C++ filter reads it: a C++
// throw has the code 0xE06D7363, three parameters, the first a magic number
// and then the object and its ThrowInfo.
struct CxxExceptionRecord {
  u32_be code;
  uint8_t unknown_4[12];
  u32_be parameter_count;
  u32_be magic;
  u32_be object;
  u32_be throw_info;
};
GUEST_OFFSET(CxxExceptionRecord, parameter_count, 16);
GUEST_OFFSET(CxxExceptionRecord, throw_info, 28);
constexpr uint32_t kCxxExceptionCode = 0xE06D7363;
constexpr uint32_t kCxxMagic1 = 0x19930520, kCxxMagic3 = 0x19930522;

// what() is the exception's virtual 1.
constexpr uint32_t kWhatSlot = 1;
// The texts _Xlen and _Xran throw with.
constexpr uint32_t kStringTooLong = 0x8206F0A8;      // "string too long"
constexpr uint32_t kBadStringPosition = 0x8206F128;  // "invalid string position"
// The unhandled exception filter that was set before the C++ one.
constexpr uint32_t kPreviousFilter = kPreviousExceptionFilter;
// _purecall's handler (_set_purecall_handler; 0 unless the game sets one).
constexpr uint32_t kPureCallHandler = 0x829735D8;

// The longest debugger line kept.
constexpr uint32_t kTextBuffer = 1024;

std::string GuestText(uint32_t text) {
  if (text == 0) {
    return "(null)";
  }
  return std::string(At<char>(text));
}

std::string TrimNewLines(std::string text) {
  while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
    text.pop_back();
  }
  return text;
}

// "length_error" from ".?AVlength_error@std@@".
std::string TypeName(uint32_t throw_info) {
  if (throw_info == 0) {
    return "(rethrow)";
  }
  const ThrowInfo* info = At<ThrowInfo>(throw_info);
  const CatchableTypes* types = At<CatchableTypes>(info->catchable_types);
  if (types->count == 0) {
    return "(unknown type)";
  }
  const CatchableType* type = At<CatchableType>(types->types[0]);
  std::string name = GuestText(type->type + kTypeName);
  if (name.rfind(".?A", 0) == 0 && name.size() > 4) {
    name = name.substr(4);
  }
  if (const size_t at = name.find("@@"); at != std::string::npos) {
    name = name.substr(0, at);
  }
  return name;
}

std::string What(Guest& g, uint32_t object) {
  if (object == 0) {
    return "";
  }
  return GuestText(g.CallVirtual(At<void>(object), kWhatSlot));
}

}  // namespace

[[noreturn]] void StopGame(std::string_view reason, uint32_t caller) {
  const std::string text = std::string(reason) + std::format(" (called from {:08X})", caller);
  SBX_LOG_ERROR("The game stopped: {}", text);
  std::fflush(nullptr);
  const std::string message = "The game stopped: " + text + "\n\nThe log has the details.";
#ifdef SBX_OWN_MAIN
  SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Shutokou Battle X", message.c_str(), nullptr);
#else
  rex::ShowSimpleMessageBox(rex::SimpleMessageBoxType::Error, message);
#endif
  std::_Exit(1);
}

void ThrowException(Guest& g, uint32_t object, uint32_t throw_info, uint32_t caller) {
  StopGame(std::format("C++ exception {}: {}", TypeName(throw_info), What(g, object)), caller);
}

int32_t FilterCxxException(Guest& g, uint32_t exception_pointers, uint32_t caller) {
  const CxxExceptionRecord* record =
      At<CxxExceptionRecord>(*At<u32_be>(exception_pointers));
  if (record->code == kCxxExceptionCode && record->parameter_count == 3 &&
      record->magic >= kCxxMagic1 && record->magic <= kCxxMagic3) {
    StopGame(std::format("unhandled C++ exception {}: {}", TypeName(record->throw_info),
                         What(g, record->object)),
             caller);
  }
  const uint32_t previous = *At<u32_be>(kPreviousFilter);
  if (previous == 0) {
    return 0;
  }
  return int32_t(g.CallAddress(previous, exception_pointers));
}

int32_t PrintToLog(Guest& g, uint32_t format, uint32_t arguments) {
  if (format == 0) {
    *At<u32_be>(ErrnoAddress(g)) = 22;  // EINVAL
    InvalidParameter(g);
    return -1;
  }
  guest::StackFrame frame(g.ctx, 80 + kTextBuffer);
  const uint32_t buffer = frame.Local(80);
  int32_t length = FormatToBufferCounted(g, buffer, kTextBuffer - 1, format, arguments);
  if (length < 0) {
    length = int32_t(kTextBuffer - 1);
  }
  *At<uint8_t>(buffer + uint32_t(length)) = 0;
  SBX_LOG_INFO("game: {}", TrimNewLines(GuestText(buffer)));
  return length;
}

bool IsStandardStream(uint32_t stream) {
  return stream >= kStandardStreamTable && stream < kStandardStreamTable + 3 * sizeof(Stream);
}

void WriteStreamText(uint32_t text, uint32_t stream, uint32_t caller) {
  if (!IsStandardStream(stream)) {
    StopGame("fputs to a file stream", caller);
  }
  SBX_LOG_INFO("game: {}", TrimNewLines(GuestText(text)));
}

int32_t FlushStream(uint32_t stream, uint32_t caller) {
  if (stream != 0 && !IsStandardStream(stream)) {
    StopGame("fflush of a file stream", caller);
  }
  return 0;
}

int32_t WriteHandle(int32_t handle, uint32_t buffer, uint32_t count, uint32_t caller) {
  if (handle != 1 && handle != 2) {
    StopGame(std::format("_write to file handle {}", handle), caller);
  }
  std::string text(At<char>(buffer), count);
  SBX_LOG_INFO("game: {}", TrimNewLines(text));
  return int32_t(count);
}

}  // namespace game::crt

// The overrides

#define SBX_CRT_EXIT_FALLBACK(name)      \
  REX_FUNC_PROLOGUE();                   \
  if (!SBX_GET(native_c_runtime_exit)) { \
    __imp__##name(ctx, base);            \
    return;                              \
  }

namespace crt = game::crt;

// _purecall: its handler if the game set one, then the stop.
extern "C" REX_FUNC(sub_8258C818) {
  SBX_CRT_EXIT_FALLBACK(sub_8258C818)
  guest::Guest g(ctx, base);
  const uint32_t caller = ctx.lr;
  const uint32_t handler = *guest::At<guest::u32_be>(crt::kPureCallHandler);
  if (handler != 0) {
    g.CallAddress(handler);
  }
  crt::StopGame("pure virtual function call", caller);
}

// abort
extern "C" REX_FUNC(sub_82592AE8) {
  SBX_CRT_EXIT_FALLBACK(sub_82592AE8)
  crt::StopGame("abort", ctx.lr);
}

// doexit: r3 the exit code (exit, _exit, _cexit and _c_exit come here).
extern "C" REX_FUNC(sub_8258FC08) {
  SBX_CRT_EXIT_FALLBACK(sub_8258FC08)
  crt::StopGame(std::format("exit({})", ctx.r3.s32), ctx.lr);
}

// _amsg_exit: r3 the run-time error's number.
extern "C" REX_FUNC(sub_8258FB48) {
  SBX_CRT_EXIT_FALLBACK(sub_8258FB48)
  const uint32_t number = ctx.r3.u32;
  const uint32_t text = crt::RuntimeMessageText(number);
  crt::StopGame(std::format("run-time error {}: {}", number,
                            text != 0 ? std::string(guest::At<char>(text)) : std::string()),
                ctx.lr);
}

// The C runtime's first exit routine (KeBugCheck).
extern "C" REX_FUNC(sub_8258FB90) {
  SBX_CRT_EXIT_FALLBACK(sub_8258FB90)
  crt::StopGame(std::format("the C runtime's exit routine ({})", ctx.r3.s32), ctx.lr);
}

// terminate
extern "C" REX_FUNC(sub_82598F08) {
  SBX_CRT_EXIT_FALLBACK(sub_82598F08)
  crt::StopGame("terminate", ctx.lr);
}

// _invoke_watson: an invalid parameter with no handler.
extern "C" REX_FUNC(sub_82595788) {
  SBX_CRT_EXIT_FALLBACK(sub_82595788)
  crt::StopGame("invalid parameter (_invoke_watson)", ctx.lr);
}

// _CxxThrowException: r3 the object, r4 its ThrowInfo.
extern "C" REX_FUNC(sub_82592C10) {
  SBX_CRT_EXIT_FALLBACK(sub_82592C10)
  guest::Guest g(ctx, base);
  crt::ThrowException(g, ctx.r3.u32, ctx.r4.u32, ctx.lr);
}

// std::_Throw: r3 the exception (the library's no-exceptions build prints
// what() and aborts).
extern "C" REX_FUNC(sub_8258C158) {
  SBX_CRT_EXIT_FALLBACK(sub_8258C158)
  guest::Guest g(ctx, base);
  crt::StopGame(std::format("exception: {}", crt::What(g, ctx.r3.u32)), ctx.lr);
}

// _Debug_message: r3 the message, r4 the file (or 0).
extern "C" REX_FUNC(sub_8258C0C8) {
  SBX_CRT_EXIT_FALLBACK(sub_8258C0C8)
  crt::StopGame(std::format("{} {}", crt::GuestText(ctx.r3.u32),
                            ctx.r4.u32 != 0 ? crt::GuestText(ctx.r4.u32) : std::string()),
                ctx.lr);
}

// std::_Xlen: a string too long.
extern "C" REX_FUNC(sub_8258C1A0) {
  SBX_CRT_EXIT_FALLBACK(sub_8258C1A0)
  crt::StopGame("C++ exception length_error: " + crt::GuestText(crt::kStringTooLong), ctx.lr);
}

// std::_Xran: a position past a string's end.
extern "C" REX_FUNC(sub_8258C2D8) {
  SBX_CRT_EXIT_FALLBACK(sub_8258C2D8)
  crt::StopGame("C++ exception out_of_range: " + crt::GuestText(crt::kBadStringPosition),
                ctx.lr);
}

// __CxxUnhandledExceptionFilter: r3 the exception pointers.
extern "C" REX_FUNC(sub_8259A740) {
  SBX_CRT_EXIT_FALLBACK(sub_8259A740)
  guest::Guest g(ctx, base);
  ctx.r3.s64 = crt::FilterCxxException(g, ctx.r3.u32, ctx.lr);
}

// printf: r3 the format, its arguments in r4-r10 then on the caller's stack.
// The arguments go to the caller's parameter area, where the stack ones
// follow, as the original stores them.
extern "C" REX_FUNC(sub_82591FE0) {
  SBX_CRT_EXIT_FALLBACK(sub_82591FE0)
  guest::Guest g(ctx, base);
  const PPCRegister* registers[] = {&ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7,
                                    &ctx.r8, &ctx.r9, &ctx.r10};
  const uint32_t arguments = ctx.r1.u32 + 24;
  for (int i = 0; i < 7; i++) {
    *guest::At<guest::be<uint64_t>>(arguments + i * 8) = registers[i]->u64;
  }
  ctx.r3.s64 = crt::PrintToLog(g, ctx.r3.u32, arguments);
}

// fputs: r3 the text, r4 the stream.
extern "C" REX_FUNC(sub_82592CF8) {
  SBX_CRT_EXIT_FALLBACK(sub_82592CF8)
  crt::WriteStreamText(ctx.r3.u32, ctx.r4.u32, ctx.lr);
  ctx.r3.u64 = 0;
}

// fflush: r3 the stream (0 for all).
extern "C" REX_FUNC(sub_825929E8) {
  SBX_CRT_EXIT_FALLBACK(sub_825929E8)
  ctx.r3.s64 = crt::FlushStream(ctx.r3.u32, ctx.lr);
}

// _write: r3 the handle, r4 the bytes, r5 their count.
extern "C" REX_FUNC(sub_82596C18) {
  SBX_CRT_EXIT_FALLBACK(sub_82596C18)
  ctx.r3.s64 = crt::WriteHandle(ctx.r3.s32, ctx.r4.u32, ctx.r5.u32, ctx.lr);
}

// The file streams' other calls: none is used by the game.
#define SBX_FILE_STREAM_STOP(name, what) \
  extern "C" REX_FUNC(name) {            \
    SBX_CRT_EXIT_FALLBACK(name)          \
    crt::StopGame(what, ctx.lr);         \
  }

SBX_FILE_STREAM_STOP(sub_8259C040, "_lseeki64 on a file stream")
SBX_FILE_STREAM_STOP(sub_8259E1E8, "_read from a file stream")
SBX_FILE_STREAM_STOP(sub_8259D4F0, "_putwc_nolock to a file stream")
SBX_FILE_STREAM_STOP(sub_8259F2F8, "_flswbuf on a file stream")

#undef SBX_FILE_STREAM_STOP
