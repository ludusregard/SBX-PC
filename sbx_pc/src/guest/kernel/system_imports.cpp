// The system calls for handles and packages SBX's file and system layers
// don't hold: XamEnumerate (no enumerator is open) is ERROR_INVALID_HANDLE;
// XamContentClose (no package is open) is ERROR_FILE_NOT_FOUND, completed at
// once (the calling thread's handle, the result, the result as the extended
// error, length -1, the event set through SBX's table, the completion routine
// queued to the thread); XMsgCancelIORequest waits on the request's event
// when asked, and is 0.

#include "game/system_library.h"
#include "game/threads.h"
#include "guest/kernel/handles.h"
#include "guest/kernel/imports.h"
#include "guest/kernel/objects.h"
#include "guest/kernel/sync.h"
#include "guest/kernel/threads.h"

namespace guest::kernel {

namespace {

using game::OverlappedRecord;

// The system's answers.
constexpr uint32_t kErrorFileNotFound = 2;
constexpr uint32_t kErrorInvalidHandle = 6;
constexpr uint32_t kErrorIoPending = 997;
// A failed request's length when it completes at once.
constexpr uint32_t kFailedLength = 0xFFFFFFFF;

// A request completed at once by the calling SBX thread, as the kernel
// completes one (CompleteOverlappedImmediate).
void CompleteAtOnce(OverlappedRecord* request, uint32_t result) {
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
    threads::Thread& self = *threads::Current();
    threads::QueueUserCall(threads::ProcessorOf(self), self, routine, result, length,
                           AddressOf(request));
  }
}

}  // namespace

uint32_t EnumerateItems(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {
  return kErrorInvalidHandle;
}

uint32_t CloseContent(uint32_t, uint32_t request_address, uint32_t caller) {
  if (threads::Current() == nullptr) {
    Unanswered("XamContentClose", caller);
  }
  // Packages open only for XamContentCreate, which SBX doesn't answer: none
  // is open for this thread to close.
  OverlappedRecord* request = At<OverlappedRecord>(request_address);
  if (request == nullptr) {
    return kErrorFileNotFound;
  }
  CompleteAtOnce(request, kErrorFileNotFound);
  return kErrorIoPending;
}

uint32_t CancelRequest(uint32_t request_address, uint32_t wait) {
  const OverlappedRecord* request = At<OverlappedRecord>(request_address);
  const uint32_t event = request->event;
  if (event == 0 || wait == 0) {
    return 0;
  }
  handles::ObjectRef object = handles::Find(event);
  if (object == nullptr || object->kind != handles::Kind::kEvent) {
    return 0;
  }
  const handles::Use use(object);
  if (object->object != 0) {
    const uint32_t address = object->object;
    WaitForObjects(&address, 1, true, nullptr, AlertableWait("XMsgCancelIORequest", 1));
  }
  return 0;
}

}  // namespace guest::kernel
