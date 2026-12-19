// The system calls ReXGlue answers with its own current thread
// (--sbx_kernel_handles): on SBX's threads ReXGlue has none, so these are
// SBX's or stop with a log line.
//
// - Answered (the game reaches them through the file layer's originals, for
//   handles and packages SBX's file layer doesn't hold):
//   XamEnumerate on a handle ReXGlue holds no enumerator at is
//   ERROR_INVALID_HANDLE; XamContentClose of a package ReXGlue hasn't open is
//   ERROR_FILE_NOT_FOUND, completed as ReXGlue completes a request at once
//   (the calling thread's handle, the result, the result as the extended
//   error, length -1, the event set through SBX's table, the completion
//   routine queued to the thread); XMsgCancelIORequest waits on the request's
//   event when asked, and is 0.
// - Stopped on SBX's threads (nothing in play reaches them with --native_files,
//   --native_system and --sbx_system_offline on): the XAM calls that complete
//   a request or set the last error on ReXGlue's thread (XMsgStartIORequest,
//   XamUserReadProfileSettings, XamUserAreUsersFriends, XamContentCreate,
//   XamContentDelete, XamContentGetCreator, XamContentSetThumbnail,
//   XamShowDeviceSelectorUI, XamShowMessageBoxUI) and the file calls for
//   devices SBX's file layer doesn't serve (NtCreateFile,
//   NtQueryFullAttributesFile, NtReadFile, NtWriteFile, NtQueryInformationFile,
//   NtSetInformationFile, NtFlushBuffersFile). On ReXGlue's threads they're
//   ReXGlue's, unless a read or write hands ReXGlue one of SBX's events.

#include "base/log.h"
#include "game/system_library.h"
#include "game/threads.h"
#include "guest/kernel/handle_link.h"
#include "guest/kernel/handles.h"
#include "guest/kernel/imports.h"
#include "guest/kernel/objects.h"
#include "guest/kernel/sync.h"
#include "guest/kernel/threads.h"

#include <cstdlib>
#include <format>
#include <string>

namespace guest::kernel {

namespace {

using game::OverlappedRecord;

// The system's answers.
constexpr uint32_t kErrorFileNotFound = 2;
constexpr uint32_t kErrorInvalidHandle = 6;
constexpr uint32_t kErrorIoPending = 997;
// A failed request's length, as ReXGlue completes it at once.
constexpr uint32_t kFailedLength = 0xFFFFFFFF;

[[noreturn]] void Stop(const char* import, const PPCContext& ctx, const std::string& what) {
  SBX_LOG_ERROR("kernel: ReXGlue can't answer {} from 0x{:08X}{}: its answer needs a thread of "
                "its own and its own events (turn native_files, native_system and "
                "sbx_system_offline on); the game can't go on",
                import, uint32_t(ctx.lr), what);
  std::abort();
}

bool OnSbxThread() { return threads::Current() != nullptr; }

// The path in an OBJECT_ATTRIBUTES, for the log.
std::string PathIn(uint32_t attributes) {
  if (attributes == 0) {
    return {};
  }
  const uint32_t name = At<game::ObjectAttributes>(attributes)->name;
  if (name == 0) {
    return {};
  }
  const game::CountedString* text = At<game::CountedString>(name);
  if (text->text == 0) {
    return {};
  }
  return std::string(At<char>(text->text), uint16_t(text->length));
}

// A request completed at once by the calling SBX thread, as ReXGlue's kernel
// completes one (CompleteOverlappedImmediate).
void CompleteAtOnce(const PPCContext& ctx, OverlappedRecord* request, uint32_t result) {
  const uint32_t length = result == 0 ? 0 : kFailedLength;
  request->thread = threads::CurrentHandle();
  request->result = result;
  request->extended_error = result;
  request->length = length;
  if (const uint32_t event = request->event) {
    if (handles::ObjectRef object = handles::Find(event);
        object != nullptr && object->kind == handles::Kind::kEvent) {
      const handles::Use use(object);
      if (object->object != 0) {
        SetEvent(object->object);
      }
    } else if (handle_link::SdkHolds(event)) {
      Stop("a request's completion", ctx, " (an event of ReXGlue's)");
    }
  }
  if (const uint32_t routine = request->completion_routine) {
    threads::QueueUserCall(ctx, *threads::Current(), routine, result, length, AddressOf(request));
  }
}

// XamEnumerate (handle, flags, buffer, size, items*, request).
void AnswerEnumerate(PPCContext& ctx, uint8_t* base) {
  const uint32_t handle = ctx.r3.u32;
  const uint32_t request = ctx.r8.u32;
  if (handle_link::SdkHoldsEnumerator(handle)) {
    if (request != 0 && handles::IsSbxHandle(At<OverlappedRecord>(request)->event)) {
      Stop("XamEnumerate", ctx, " (an enumerator of ReXGlue's, an event of SBX's)");
    }
    if (OnSbxThread()) {
      if (request != 0) {
        Stop("XamEnumerate", ctx, " (an enumerator of ReXGlue's, with a request)");
      }
      handle_link::NoteSdkAnswer("XamEnumerate", uint32_t(ctx.lr));
    }
    static constinit SdkImport sdk{"XamEnumerate"};
    sdk.Get()(ctx, base);
    return;
  }
  // ReXGlue writes an item count it never set when there's no request; SBX
  // leaves the caller's word.
  ctx.r3.u64 = kErrorInvalidHandle;
}

// XamContentClose (root name, request).
void AnswerContentClose(PPCContext& ctx, uint8_t* base) {
  if (!OnSbxThread()) {
    const OverlappedRecord* request = At<OverlappedRecord>(ctx.r4.u32);
    if (request != nullptr && handles::IsSbxHandle(request->event)) {
      Stop("XamContentClose", ctx, " (an event of SBX's)");
    }
    static constinit SdkImport sdk{"XamContentClose"};
    sdk.Get()(ctx, base);
    return;
  }
  // ReXGlue opens packages only for XamContentCreate, which can't run on
  // SBX's threads: none is open for this thread to close.
  OverlappedRecord* request = At<OverlappedRecord>(ctx.r4.u32);
  if (request == nullptr) {
    ctx.r3.u64 = kErrorFileNotFound;
    return;
  }
  CompleteAtOnce(ctx, request, kErrorFileNotFound);
  ctx.r3.u64 = kErrorIoPending;
}

// XMsgCancelIORequest (request, wait): waits on the request's event when
// asked (alertable, no limit); 0.
void AnswerCancelRequest(PPCContext& ctx, uint8_t* base) {
  const OverlappedRecord* request = At<OverlappedRecord>(ctx.r3.u32);
  const uint32_t event = request->event;
  if (event == 0 || ctx.r4.u32 == 0) {
    ctx.r3.u64 = 0;
    return;
  }
  handles::ObjectRef object = handles::Find(event);
  if (object == nullptr || object->kind != handles::Kind::kEvent) {
    if (handle_link::SdkHolds(event)) {
      if (OnSbxThread()) {
        handle_link::NoteSdkAnswer("XMsgCancelIORequest", uint32_t(ctx.lr));
      }
      static constinit SdkImport sdk{"XMsgCancelIORequest"};
      sdk.Get()(ctx, base);
      return;
    }
    ctx.r3.u64 = 0;
    return;
  }
  const handles::Use use(object);
  if (object->object != 0) {
    const uint32_t address = object->object;
    WaitForObjects(&address, 1, true, nullptr, AlertableWait("XMsgCancelIORequest", 1));
  }
  ctx.r3.u64 = 0;
}

// The XAM calls that need ReXGlue's current thread: ReXGlue's on its own
// threads, stopped on SBX's.
#define SBX_THREAD_GUARD(name)                                    \
  void Guard##name(PPCContext& ctx, uint8_t* base) {              \
    if (OnSbxThread()) {                                          \
      Stop(#name, ctx, "");                                       \
    }                                                             \
    static constinit SdkImport sdk{#name};                        \
    sdk.Get()(ctx, base);                                         \
  }

SBX_THREAD_GUARD(XMsgStartIORequest)
SBX_THREAD_GUARD(XamUserReadProfileSettings)
SBX_THREAD_GUARD(XamUserAreUsersFriends)
SBX_THREAD_GUARD(XamContentCreate)
SBX_THREAD_GUARD(XamContentDelete)
SBX_THREAD_GUARD(XamContentGetCreator)
SBX_THREAD_GUARD(XamContentSetThumbnail)
SBX_THREAD_GUARD(XamShowDeviceSelectorUI)
SBX_THREAD_GUARD(XamShowMessageBoxUI)

#undef SBX_THREAD_GUARD

// The file calls for devices SBX's file layer doesn't serve: by path
// (OBJECT_ATTRIBUTES in `attributes_register`) or by handle (r3).
void StopFileCall(const char* import, const PPCContext& ctx, uint32_t attributes) {
  if (attributes != 0) {
    Stop(import, ctx, " (" + PathIn(attributes) + ")");
  }
  Stop(import, ctx, std::format(" (handle 0x{:08X})", ctx.r3.u32));
}

#define SBX_FILE_GUARD(name, attributes_register)                 \
  void Guard##name(PPCContext& ctx, uint8_t* base) {              \
    if (OnSbxThread()) {                                          \
      StopFileCall(#name, ctx, attributes_register);              \
    }                                                             \
    static constinit SdkImport sdk{#name};                        \
    sdk.Get()(ctx, base);                                         \
  }

// NtCreateFile (handle*, access, attributes, ...), NtQueryFullAttributesFile
// (attributes, information*), and the calls by handle.
SBX_FILE_GUARD(NtCreateFile, ctx.r5.u32)
SBX_FILE_GUARD(NtQueryFullAttributesFile, ctx.r3.u32)
SBX_FILE_GUARD(NtQueryInformationFile, 0u)
SBX_FILE_GUARD(NtSetInformationFile, 0u)
SBX_FILE_GUARD(NtFlushBuffersFile, 0u)

#undef SBX_FILE_GUARD

// NtReadFile / NtWriteFile (file, event, routine, context, status*, buffer,
// length, offset*): on ReXGlue's threads too, ReXGlue can't set an event of
// SBX's.
void GuardReadWrite(const char* import, PPCContext& ctx) {
  if (OnSbxThread()) {
    StopFileCall(import, ctx, 0);
  }
  if (handles::IsSbxHandle(ctx.r4.u32)) {
    Stop(import, ctx, std::format(" (an event of SBX's, 0x{:08X})", ctx.r4.u32));
  }
}

void GuardNtReadFile(PPCContext& ctx, uint8_t* base) {
  GuardReadWrite("NtReadFile", ctx);
  static constinit SdkImport sdk{"NtReadFile"};
  sdk.Get()(ctx, base);
}

void GuardNtWriteFile(PPCContext& ctx, uint8_t* base) {
  GuardReadWrite("NtWriteFile", ctx);
  static constinit SdkImport sdk{"NtWriteFile"};
  sdk.Get()(ctx, base);
}

}  // namespace
}  // namespace guest::kernel

using guest::kernel::Group;

SBX_KERNEL_IMPORT(XamEnumerate, Group::kHandles, guest::kernel::AnswerEnumerate)
SBX_KERNEL_IMPORT(XamContentClose, Group::kHandles, guest::kernel::AnswerContentClose)
SBX_KERNEL_IMPORT(XMsgCancelIORequest, Group::kHandles, guest::kernel::AnswerCancelRequest)
SBX_KERNEL_IMPORT(XMsgStartIORequest, Group::kHandles, guest::kernel::GuardXMsgStartIORequest)
SBX_KERNEL_IMPORT(XamUserReadProfileSettings, Group::kHandles,
                  guest::kernel::GuardXamUserReadProfileSettings)
SBX_KERNEL_IMPORT(XamUserAreUsersFriends, Group::kHandles,
                  guest::kernel::GuardXamUserAreUsersFriends)
SBX_KERNEL_IMPORT(XamContentCreate, Group::kHandles, guest::kernel::GuardXamContentCreate)
SBX_KERNEL_IMPORT(XamContentDelete, Group::kHandles, guest::kernel::GuardXamContentDelete)
SBX_KERNEL_IMPORT(XamContentGetCreator, Group::kHandles, guest::kernel::GuardXamContentGetCreator)
SBX_KERNEL_IMPORT(XamContentSetThumbnail, Group::kHandles,
                  guest::kernel::GuardXamContentSetThumbnail)
SBX_KERNEL_IMPORT(XamShowDeviceSelectorUI, Group::kHandles,
                  guest::kernel::GuardXamShowDeviceSelectorUI)
SBX_KERNEL_IMPORT(XamShowMessageBoxUI, Group::kHandles, guest::kernel::GuardXamShowMessageBoxUI)
SBX_KERNEL_IMPORT(NtCreateFile, Group::kHandles, guest::kernel::GuardNtCreateFile)
SBX_KERNEL_IMPORT(NtQueryFullAttributesFile, Group::kHandles,
                  guest::kernel::GuardNtQueryFullAttributesFile)
SBX_KERNEL_IMPORT(NtQueryInformationFile, Group::kHandles,
                  guest::kernel::GuardNtQueryInformationFile)
SBX_KERNEL_IMPORT(NtSetInformationFile, Group::kHandles, guest::kernel::GuardNtSetInformationFile)
SBX_KERNEL_IMPORT(NtFlushBuffersFile, Group::kHandles, guest::kernel::GuardNtFlushBuffersFile)
SBX_KERNEL_IMPORT(NtReadFile, Group::kHandles, guest::kernel::GuardNtReadFile)
SBX_KERNEL_IMPORT(NtWriteFile, Group::kHandles, guest::kernel::GuardNtWriteFile)
