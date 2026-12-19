// The system calls the game reaches only through the file layer's originals,
// for handles, packages and devices SBX's file and system layers don't hold:
//
// - Answered: XamEnumerate (no enumerator is open) is ERROR_INVALID_HANDLE;
//   XamContentClose (no package is open) is ERROR_FILE_NOT_FOUND, completed
//   at once (the calling thread's handle, the result, the result as the
//   extended error, length -1, the event set through SBX's table, the
//   completion routine queued to the thread); XMsgCancelIORequest waits on
//   the request's event when asked, and is 0.
// - Stopped with a log line (nothing in play reaches them): the XAM calls that
//   complete a request or set the last error (XMsgStartIORequest,
//   XamUserReadProfileSettings, XamUserAreUsersFriends, XamContentCreate,
//   XamContentDelete, XamContentGetCreator, XamContentSetThumbnail,
//   XamShowDeviceSelectorUI, XamShowMessageBoxUI) and the file calls for
//   devices SBX's file layer doesn't serve (NtCreateFile,
//   NtQueryFullAttributesFile, NtReadFile, NtWriteFile, NtQueryInformationFile,
//   NtSetInformationFile, NtFlushBuffersFile).

#include "base/log.h"
#include "game/system_library.h"
#include "game/threads.h"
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
// A failed request's length when it completes at once.
constexpr uint32_t kFailedLength = 0xFFFFFFFF;

[[noreturn]] void Stop(const char* import, const PPCContext& ctx, const std::string& what) {
  SBX_LOG_ERROR("kernel: {} from 0x{:08X}{}: SBX doesn't answer it (its file and system layers "
                "serve the game's own devices and requests); the game can't go on",
                import, uint32_t(ctx.lr), what);
  std::abort();
}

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

// A request completed at once by the calling SBX thread, as the kernel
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
    }
  }
  if (const uint32_t routine = request->completion_routine) {
    threads::QueueUserCall(ctx, *threads::Current(), routine, result, length, AddressOf(request));
  }
}

// XamEnumerate (handle, flags, buffer, size, items*, request): the caller's
// item count is left as it was.
void AnswerEnumerate(PPCContext& ctx, uint8_t*) { ctx.r3.u64 = kErrorInvalidHandle; }

// XamContentClose (root name, request).
void AnswerContentClose(PPCContext& ctx, uint8_t*) {
  if (threads::Current() == nullptr) {
    Unanswered("XamContentClose", ctx);
  }
  // Packages open only for XamContentCreate, which SBX doesn't answer: none
  // is open for this thread to close.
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
void AnswerCancelRequest(PPCContext& ctx, uint8_t*) {
  const OverlappedRecord* request = At<OverlappedRecord>(ctx.r3.u32);
  const uint32_t event = request->event;
  if (event == 0 || ctx.r4.u32 == 0) {
    ctx.r3.u64 = 0;
    return;
  }
  handles::ObjectRef object = handles::Find(event);
  if (object == nullptr || object->kind != handles::Kind::kEvent) {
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

// The XAM calls SBX doesn't answer.
#define SBX_STOPPED_CALL(name) \
  void Stop##name(PPCContext& ctx, uint8_t*) { Stop(#name, ctx, ""); }

SBX_STOPPED_CALL(XMsgStartIORequest)
SBX_STOPPED_CALL(XamUserReadProfileSettings)
SBX_STOPPED_CALL(XamUserAreUsersFriends)
SBX_STOPPED_CALL(XamContentCreate)
SBX_STOPPED_CALL(XamContentDelete)
SBX_STOPPED_CALL(XamContentGetCreator)
SBX_STOPPED_CALL(XamContentSetThumbnail)
SBX_STOPPED_CALL(XamShowDeviceSelectorUI)
SBX_STOPPED_CALL(XamShowMessageBoxUI)

#undef SBX_STOPPED_CALL

// The file calls for devices SBX's file layer doesn't serve: by path
// (OBJECT_ATTRIBUTES at `attributes`) or by handle (r3).
[[noreturn]] void StopFileCall(const char* import, const PPCContext& ctx, uint32_t attributes) {
  if (attributes != 0) {
    Stop(import, ctx, " (" + PathIn(attributes) + ")");
  }
  Stop(import, ctx, std::format(" (handle 0x{:08X})", ctx.r3.u32));
}

#define SBX_STOPPED_FILE_CALL(name, attributes) \
  void Stop##name(PPCContext& ctx, uint8_t*) { StopFileCall(#name, ctx, attributes); }

// NtCreateFile (handle*, access, attributes, ...), NtQueryFullAttributesFile
// (attributes, information*), and the calls by handle: NtReadFile and
// NtWriteFile (file, event, routine, context, status*, buffer, length,
// offset*) among them.
SBX_STOPPED_FILE_CALL(NtCreateFile, ctx.r5.u32)
SBX_STOPPED_FILE_CALL(NtQueryFullAttributesFile, ctx.r3.u32)
SBX_STOPPED_FILE_CALL(NtQueryInformationFile, 0u)
SBX_STOPPED_FILE_CALL(NtSetInformationFile, 0u)
SBX_STOPPED_FILE_CALL(NtFlushBuffersFile, 0u)
SBX_STOPPED_FILE_CALL(NtReadFile, 0u)
SBX_STOPPED_FILE_CALL(NtWriteFile, 0u)

#undef SBX_STOPPED_FILE_CALL

}  // namespace
}  // namespace guest::kernel

SBX_KERNEL_IMPORT(XamEnumerate, guest::kernel::AnswerEnumerate)
SBX_KERNEL_IMPORT(XamContentClose, guest::kernel::AnswerContentClose)
SBX_KERNEL_IMPORT(XMsgCancelIORequest, guest::kernel::AnswerCancelRequest)
SBX_KERNEL_IMPORT(XMsgStartIORequest, guest::kernel::StopXMsgStartIORequest)
SBX_KERNEL_IMPORT(XamUserReadProfileSettings, guest::kernel::StopXamUserReadProfileSettings)
SBX_KERNEL_IMPORT(XamUserAreUsersFriends, guest::kernel::StopXamUserAreUsersFriends)
SBX_KERNEL_IMPORT(XamContentCreate, guest::kernel::StopXamContentCreate)
SBX_KERNEL_IMPORT(XamContentDelete, guest::kernel::StopXamContentDelete)
SBX_KERNEL_IMPORT(XamContentGetCreator, guest::kernel::StopXamContentGetCreator)
SBX_KERNEL_IMPORT(XamContentSetThumbnail, guest::kernel::StopXamContentSetThumbnail)
SBX_KERNEL_IMPORT(XamShowDeviceSelectorUI, guest::kernel::StopXamShowDeviceSelectorUI)
SBX_KERNEL_IMPORT(XamShowMessageBoxUI, guest::kernel::StopXamShowMessageBoxUI)
SBX_KERNEL_IMPORT(NtCreateFile, guest::kernel::StopNtCreateFile)
SBX_KERNEL_IMPORT(NtQueryFullAttributesFile, guest::kernel::StopNtQueryFullAttributesFile)
SBX_KERNEL_IMPORT(NtQueryInformationFile, guest::kernel::StopNtQueryInformationFile)
SBX_KERNEL_IMPORT(NtSetInformationFile, guest::kernel::StopNtSetInformationFile)
SBX_KERNEL_IMPORT(NtFlushBuffersFile, guest::kernel::StopNtFlushBuffersFile)
SBX_KERNEL_IMPORT(NtReadFile, guest::kernel::StopNtReadFile)
SBX_KERNEL_IMPORT(NtWriteFile, guest::kernel::StopNtWriteFile)
