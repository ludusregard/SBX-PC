// Native save interface: the save interface, the
// save devices and their per-state slot handlers, the replay list, the play
// time and SaveGame::Write (for autosave).
//
// The content and file calls themselves (XContent and overlapped imports)
// and the save and load steps stay recompiled.

#include "base/settings.h"
#include "game/c_runtime.h"
#include "game/car_registry.h"
#include "game/files.h"
#include "game/memory.h"
#include "game/save_data.h"
#include "game/save_interface.h"
#include "game/strings.h"
#include "game/system_library.h"
#include "game/threads.h"
#include "game/xapi.h"
#include "hooks/car_sidecar.h"
#include "hooks/create_file.h"
#include "game/files.h"
#include "online/sessions.h"
#include "online/stats.h"
#include "renderer/buffers.h"

#include <cstring>


namespace {

using game::app::App;
using game::app::AppServicesSlot;
using game::ContentData;
using game::LocalTime;
using game::PlayTime;
using game::ReplayEntry;
using game::ReplayRecord;
using game::app::RunLoop;
using game::RunLoopEvent;
using game::SaveBuffers;
using game::SaveDevices;
using game::SaveSlot;
using game::SaveStats;
using game::SlotArrayHeader;
using game::Users;
using guest::At;
using guest::Guest;
using guest::i32_be;
using guest::u32_be;


// [it] App::Services (game/app.h; writable).
constexpr uint32_t kAppServices = 0x826AD970;
// [it + 4 x player] each player's controller (writable).
constexpr uint32_t kSaveController = 0x826AA884;
constexpr uint32_t kSaveNameFormat = 0x82011BAC;  // Read-only strings.
constexpr uint32_t kSaveNameText = 0x82011BDC;
constexpr uint32_t kSavePath = 0x82011B98;          // "TXR360:\TXR_DATA_1" (read-only)
constexpr uint32_t kBlankDisplayName = 0x82011BF0;  // UTF-16 " " (read-only)
constexpr uint32_t kGameDataFileName = 0x82628040;  // Writable.
constexpr uint32_t kSaveBytes = 129200;

void* AppServices() { return At<u32_be>(*At<u32_be>(kAppServices)); }

uint32_t AppPart(Guest& g, uint32_t slot) { return g.CallVirtual(AppServices(), slot); }

uint32_t UserCount(Guest& g) {
  const uint32_t users = AppPart(g, AppServicesSlot::kUsers);
  return g.CallVirtual(At<u32_be>(users), 1);
}

uint32_t UserAt(Guest& g, uint32_t i) {
  const uint32_t users = AppPart(g, AppServicesSlot::kUsers);
  return g.CallVirtual(At<u32_be>(users), 2, i);
}

SaveSlot* Slot(PPCContext& ctx) { return At<SaveDevices>(ctx.r3.u32)->Slot(ctx.r4.u32); }

SaveDevices* Devices(Guest& g) {
  return At<SaveDevices>(AppPart(g, AppServicesSlot::kSaveDevices));
}

constexpr uint32_t kRootName = 0x82001EAC;  // "TXR360" (read-only)
constexpr uint32_t kSaveRequestFrame = 160;
// The 9th argument, at the caller's r1 + 84.
struct SaveRequestStack {
  uint8_t linkage[84];
  u32_be thumbnail_size;
};
GUEST_OFFSET(SaveRequestStack, thumbnail_size, 84);
constexpr uint32_t kSlotArrayDeleteFlags = 3;  // For the vector deleting destructor.

// SaveInterface::SlotState (sub_820A0200): anything past the ten states is 0.
uint32_t SlotState(Guest& g, uint32_t slot) {
  const uint32_t state = g.CallVirtual(Devices(g), SaveDevices::kStateSlot, slot);
  return state <= SaveSlot::kDeleting ? state : 0;
}

// SaveInterface::Failure (sub_820A02E0): anything past the known failures is 0.
uint32_t SlotFailure(Guest& g, uint32_t slot) {
  const uint32_t failure = g.CallVirtual(Devices(g), SaveDevices::kFailureSlot, slot);
  return failure <= SaveSlot::kDeleteFailed ? failure : 0;
}

// SaveInterface::AcknowledgeFailure (sub_820A0398)
uint32_t AcknowledgeFailure(Guest& g, uint32_t slot) {
  return g.CallVirtual(Devices(g), SaveDevices::kAcknowledgeFailureSlot, slot);
}

// SaveInterface::Save (sub_820A0678): thumbnail_size goes on the stack at +84
// of the original's 160-byte frame, where the devices read it.
uint32_t RequestSave(Guest& g, uint32_t slot, const guest::u16_be* display_name,
                     const char* file_name, const char* path, uint32_t data, uint32_t size,
                     uint32_t thumbnail, uint32_t thumbnail_size) {
  guest::StackFrame frame(g.ctx, kSaveRequestFrame);
  SaveDevices* devices = Devices(g);
  At<SaveRequestStack>(frame.Local(0))->thumbnail_size = thumbnail_size;
  return g.CallVirtual(devices, SaveDevices::kRequestSaveSlot, slot, display_name, file_name,
                       path, data, size, thumbnail);
}

struct SaveRequest {
  uint32_t display_name;  // UTF-16
  const char* file_name;
  const char* path;
  uint32_t data;
  uint32_t data_size;
  uint32_t thumbnail;
  uint32_t thumbnail_size;
};

// SaveSlot::RequestSave, RequestLoad and RequestDelete (sub_820A5500,
// sub_820A5608, sub_820A5708): 0 unless the slot is ready. sub_82293790 is a
// wide string copy.
uint32_t RequestSlot(Guest& g, SaveDevices* devices, uint32_t index, const SaveRequest& request,
                     SaveSlot::Request kind) {
  if (g.CallVirtual(devices, SaveDevices::kStateSlot, index) != SaveSlot::kReady) {
    return 0;
  }
  SaveSlot* slot = devices->Slot(index);
  game::xapi::CopyWideText(AddressOf(slot->display_name), request.display_name);
  std::strcpy(slot->file_name, request.file_name);
  if (kind != SaveSlot::kDeleteRequest) {
    std::strcpy(slot->path, request.path);
    slot->data = request.data;
    slot->data_size = request.data_size;
    slot->thumbnail = request.thumbnail;
    slot->thumbnail_size = request.thumbnail_size;
  }
  slot->requests[kind] = 1;
  return 1;
}

// XGetOverlappedResult (sub_822936E0), not waiting: 1 done, 0 pending, else `error`.
int32_t WaitContent(Guest& g, uint8_t* overlapped, int32_t error) {
  const uint32_t result = game::threads::GetSystemOverlappedResult(g, reinterpret_cast<game::OverlappedRecord*>(overlapped), 0u, 0u);
  if (result == 0) {
    return 1;
  }
  return result == SaveSlot::kIoPending ? 0 : error;
}

// The save file's read or write wait: 1 done, 0 pending, else
// `disk_full_error` or `error`.
int32_t WaitFile(Guest& g, SaveSlot* slot, int32_t error, int32_t disk_full_error) {
  const uint32_t done = game::threads::GetOverlappedResult(g, uint32_t(slot->file_handle), reinterpret_cast<game::files::FileOverlapped*>(slot->file_overlapped),
                               &slot->file_bytes, 0u);  // GetOverlappedResult, not waiting
  const uint32_t last_error = game::threads::LastError(g);  // GetLastError
  if (done != 0) {
    return 1;
  }
  if (last_error == SaveSlot::kIoPending || last_error == SaveSlot::kIoIncomplete) {
    return 0;
  }
  return last_error == SaveSlot::kDiskFull ? disk_full_error : error;
}

// --- The slot's device selector, enumeration, item check and delete ---
// (Xbox Live/XAM content calls: XShowDeviceSelectorUI, XContentCreateEnumerator,
// XEnumerate, XContentCreate, XContentClose, XContentDelete,
// XContentGetDeviceData, XGetOverlappedResult; the game's thunks stay.)

constexpr uint32_t kSaveContentType = 1;
constexpr uint32_t kContentDataBytes = 308;
constexpr uint32_t kNoMoreFiles = 1627;

void ClearOverlapped(Guest& g, uint8_t* overlapped) {
  game::crt::FillMemory(guest::AddressOf(overlapped), 0u, 28u);  // memset
}

// SaveSlot::ShowDeviceSelector (sub_820A4B80): 1 when the selector is up,
// -13 otherwise. The 8-byte bytes-wanted argument is the frame's +80 (0).
int32_t ShowDeviceSelector(Guest& g, SaveDevices* devices, SaveSlot* slot) {
  guest::StackFrame frame(g.ctx, 96);
  *At<u32_be>(frame.Local(80)) = 0;
  std::memset(slot->selector_overlapped, 0, sizeof(slot->selector_overlapped));
  *At<u32_be>(frame.Local(84)) = 0;
  slot->device = 0;
  const uint64_t bytes_wanted = *At<guest::be<uint64_t>>(frame.Local(80));
  const uint32_t result = game::files::ShowDeviceSelectorUi(
      g, uint32_t(slot->user), kSaveContentType, uint32_t(devices->selector_flags), bytes_wanted,
      &slot->device,
      reinterpret_cast<game::files::SystemOverlapped*>(
          slot->selector_overlapped));  // XShowDeviceSelectorUI
  return result == SaveSlot::kIoIncomplete ? 1 : -13;
}

// SaveSlot::WaitDeviceSelector (state 4, sub_820A4AE0): once the selector is
// done the slot is ready with the device's free bytes (0 when cancelled).
uint32_t WaitDeviceSelector(Guest& g, SaveSlot* slot) {
  constexpr uint32_t kDeviceData = 80;
  constexpr uint32_t kFreeBytes = 96;  // In the device data.
  guest::StackFrame frame(g.ctx, 192);
  // The overlapped record's first word: its status.
  if (*reinterpret_cast<const u32_be*>(slot->selector_overlapped) == SaveSlot::kIoIncomplete) {
    return SaveSlot::kSelectingDevice;
  }
  const uint32_t result = game::threads::GetSystemOverlappedResult(g, reinterpret_cast<game::OverlappedRecord*>(slot->selector_overlapped), 0u, 0u);
  uint64_t free_bytes = 0;
  if (result == 0) {
    slot->requests[SaveSlot::kDeviceRequest] = 0;
    slot->requests[SaveSlot::kEnumerateRequest] = 1;
    game::files::GetContentDeviceData(
        uint32_t(slot->device),
        At<game::files::StorageDeviceData>(frame.Local(kDeviceData)));  // XContentGetDeviceData
    free_bytes = *At<guest::be<uint64_t>>(frame.Local(kFreeBytes));
  } else if (result == SaveSlot::kIoPending) {
    return SaveSlot::kSelectingDevice;
  } else {
    slot->requests[SaveSlot::kDeviceRequest] = 0;
  }
  slot->free_bytes = free_bytes;
  return SaveSlot::kReady;
}

// SaveSlot::Enumerate (sub_820A4BF0): starts listing the device's saves; 1
// started, -2 no device, -4 failed.
int32_t EnumerateSaves(Guest& g, SaveDevices* devices, SaveSlot* slot) {
  guest::StackFrame frame(g.ctx, 128);
  if (slot->device == 0) {
    return -2;
  }
  if (game::files::CreateContentEnumerator(
          uint32_t(slot->user), uint32_t(slot->device), kSaveContentType, 0u,
          uint32_t(devices->enumerate_count), &slot->enumerate_bytes,
          &slot->enumerate_handle) != 0) {  // XContentCreateEnumerator
    return -4;
  }
  if (slot->enumerate_bytes != devices->enumerate_count * kContentDataBytes) {
    return -4;
  }
  ClearOverlapped(g, slot->enumerate_overlapped);
  const uint32_t result = sbx::online::Enumerate(
      g, uint32_t(slot->enumerate_handle), uint32_t(slot->saves), uint32_t(slot->enumerate_bytes),
      0u, guest::AddressOf(slot->enumerate_overlapped));  // XEnumerate
  return result == SaveSlot::kIoIncomplete ? 1 : -4;
}

// SaveSlot::WaitEnumerate (sub_820A4CA8): 1 done (the count kept; none when
// there were no saves), 0 pending, -6 failed. The enumerator is closed once
// it's done.
int32_t WaitEnumerate(Guest& g, SaveSlot* slot) {
  guest::StackFrame frame(g.ctx, 112);
  const uint32_t result =
      game::threads::GetSystemOverlappedResult(g, reinterpret_cast<game::OverlappedRecord*>(slot->enumerate_overlapped), &slot->enumerate_found, 0u);
  if (result == 0 || result == kNoMoreFiles) {
    slot->save_count = result == 0 ? uint32_t(slot->enumerate_found) : 0u;
    game::files::CloseAnyHandle(g, uint32_t(slot->enumerate_handle));  // CloseHandle
    return 1;
  }
  if (result == SaveSlot::kIoPending) {
    return 0;
  }
  game::files::CloseAnyHandle(g, uint32_t(slot->enumerate_handle));
  return -6;
}

// SaveSlot::OpenItem (sub_820A4D38): opens save `item` under the root name;
// 1 started, -2 no device, -5 failed.
int32_t OpenItem(Guest& g, SaveDevices* devices, SaveSlot* slot, uint32_t item) {
  constexpr uint32_t kOpenExisting = 3;
  guest::StackFrame frame(g.ctx, 128);
  if (slot->device == 0) {
    return -2;
  }
  ClearOverlapped(g, slot->open_overlapped);
  const uint32_t result = game::files::CreateContent(
      g, uint32_t(slot->user), devices->root_name,
      At<ContentData>(slot->saves + item * kContentDataBytes), kOpenExisting, 0u, 0u,
      reinterpret_cast<game::files::SystemOverlapped*>(slot->open_overlapped));  // XContentCreate
  return result == SaveSlot::kIoIncomplete ? 1 : -5;
}

// SaveSlot::WaitOpenItem (sub_820A4DB8): once open, it's closed again; 1
// done, 0 pending, -7 failed.
int32_t WaitOpenItem(Guest& g, SaveDevices* devices, SaveSlot* slot) {
  guest::StackFrame frame(g.ctx, 112);
  const uint32_t result = game::threads::GetSystemOverlappedResult(g, reinterpret_cast<game::OverlappedRecord*>(slot->open_overlapped), 0u, 0u);
  if (result == 0) {
    game::files::CloseContent(
        g, devices->root_name,
        reinterpret_cast<game::files::SystemOverlapped*>(slot->open_overlapped));  // XContentClose
    return 1;
  }
  return result == SaveSlot::kIoPending ? 0 : -7;
}

// SaveSlot::Delete (sub_820A5400): deletes the save named by the request
// (its content data built from the slot's file and display names); 1
// started, -2 no device, -12 failed.
int32_t DeleteSave(Guest& g, SaveSlot* slot) {
  guest::StackFrame frame(g.ctx, 112);
  if (slot->device == 0) {
    return -2;
  }
  ClearOverlapped(g, slot->content_overlapped);
  game::crt::FillMemory(guest::AddressOf(&slot->content_device), 0u, kContentDataBytes);  // memset
  std::strcpy(slot->content_file_name, slot->file_name);
  game::xapi::CopyWideText(AddressOf(slot->content_display_name), AddressOf(slot->display_name));  // Wide string copy
  slot->content_device = slot->device;
  slot->content_type = kSaveContentType;
  const uint32_t result = game::files::DeleteContent(
      g, uint32_t(slot->user), reinterpret_cast<const ContentData*>(&slot->content_device),
      reinterpret_cast<game::files::SystemOverlapped*>(
          slot->content_overlapped));  // XContentDelete
  return result == SaveSlot::kIoIncomplete ? 1 : -12;
}

// SaveSlot::WaitClose (sub_820A5290): 1 done, 0 pending, -8 failed.
// sub_82292860 is CloseHandle.
int32_t WaitClose(Guest& g, SaveSlot* slot) {
  const uint32_t result = game::threads::GetSystemOverlappedResult(g, reinterpret_cast<game::OverlappedRecord*>(slot->content_overlapped), 0u, 0u);
  if (result == SaveSlot::kIoPending) {
    return 0;
  }
  if (slot->file_handle != -1) {
    game::files::CloseAnyHandle(g, uint32_t(slot->file_handle));
  }
  if (slot->file_event != 0) {
    game::files::CloseAnyHandle(g, slot->file_event);
  }
  return result == 0 ? 1 : -8;
}

// The slot state handlers the save devices' update runs; each returns the
// next state.

// SaveSlot::WaitForUser (state 0)
uint32_t WaitForUser(const SaveSlot* slot) {
  return slot->user >= 0 && slot->user <= 3 ? SaveSlot::kReady : SaveSlot::kNoUser;
}


// SaveSlot::WaitForDevice (state 1)
uint32_t WaitForDevice(Guest& g, SaveDevices* devices, SaveSlot* slot) {
  if (slot->requests[SaveSlot::kDeviceRequest] != 0) {
    return ShowDeviceSelector(g, devices, slot) == 1 ? SaveSlot::kSelectingDevice
                                                     : SaveSlot::kNoDevice;
  }
  return slot->device != 0 ? SaveSlot::kReady : SaveSlot::kNoDevice;
}

// SaveSlot::Failed (state 2)
uint32_t Failed(SaveSlot* slot) {
  if (slot->requests[SaveSlot::kFailureAcknowledged] == 0) {
    return SaveSlot::kFailed;
  }
  slot->requests[SaveSlot::kFailureAcknowledged] = 0;
  slot->failure = SaveSlot::kNoFailure;
  return SaveSlot::kReady;
}

// SaveSlot::Ready (state 3): the first raised request starts its work.
uint32_t Ready(Guest& g, SaveDevices* devices, SaveSlot* slot) {
  if (slot->device == 0) {
    return SaveSlot::kNoDevice;
  }
  u32_be* requests = slot->requests;
  if (requests[SaveSlot::kDeviceRequest] != 0) {
    return ShowDeviceSelector(g, devices, slot) ? SaveSlot::kSelectingDevice : SaveSlot::kReady;
  }
  if (requests[SaveSlot::kEnumerateRequest] != 0) {
    slot->enumerate_step = 1;
    requests[SaveSlot::kEnumerateRequest] = 0;
    return SaveSlot::kEnumerating;
  }
  if (requests[SaveSlot::kSaveRequest] != 0) {
    slot->operation_step = 1;
    requests[SaveSlot::kSaveRequest] = 0;
    return SaveSlot::kSaving;
  }
  if (requests[SaveSlot::kLoadRequest] != 0) {
    slot->operation_step = 1;
    requests[SaveSlot::kLoadRequest] = 0;
    return SaveSlot::kLoading;
  }
  if (requests[SaveSlot::kDeleteRequest] != 0) {
    slot->operation_step = 9;
    requests[SaveSlot::kDeleteRequest] = 0;
    return SaveSlot::kDeleting;
  }
  return SaveSlot::kReady;
}

// SaveSlot::EnumerateStep (state 5): a failed enumeration counts no saves.
uint32_t EnumerateStep(Guest& g, SaveDevices* devices, SaveSlot* slot) {
  if (slot->enumerate_step == 1) {
    const int32_t result = EnumerateSaves(g, devices, slot);
    if (result == 1) {
      slot->enumerate_step = 2;
    } else if (result == -2) {
      slot->enumerate_step = 0;
      return SaveSlot::kReady;
    } else if (result == -4) {
      slot->save_count = 0;
      slot->enumerate_step = 2;
    }
  } else if (slot->enumerate_step == 2) {
    const int32_t result = WaitEnumerate(g, slot);
    if (result == 1) {
      slot->enumerate_step = 0;
      slot->check_step = 1;
      return SaveSlot::kChecking;
    }
    if (result == -6) {
      slot->enumerate_step = 0;
      return SaveSlot::kReady;
    }
  }
  return SaveSlot::kEnumerating;
}

// True when `slot` holds the devices (claiming them if free).
bool ClaimDevices(SaveDevices* devices, SaveSlot* slot) {
  if (devices->owner == 0) {
    devices->owner = guest::AddressOf(slot);
  }
  return devices->owner == guest::AddressOf(slot);
}

u32_be& SaveFlag(SaveSlot* slot, uint32_t item) {
  return *guest::Element<u32_be>(slot->save_flags, item);
}

// SaveSlot::CheckStep (state 6): opens and closes each save; a save's flag
// stays set when it won't open (damaged).
uint32_t CheckStep(Guest& g, SaveDevices* devices, SaveSlot* slot) {
  if (!ClaimDevices(devices, slot)) {
    return SaveSlot::kChecking;
  }
  switch (uint32_t(slot->check_step)) {
    case 1:
      for (uint32_t item = 0; item < slot->save_count; item++) {
        SaveFlag(slot, item) = 1;
      }
      slot->check_item = 0;
      slot->check_step = 2;
      break;
    case 2: {
      if (slot->check_item < slot->save_count) {
        const int32_t result = OpenItem(g, devices, slot, slot->check_item);
        if (result == 1) {
          slot->check_step = 3;
          break;
        }
        if (result != -2) {
          slot->check_item += 1;
          break;
        }
      }
      slot->check_step = 0;
      devices->owner = 0;
      return SaveSlot::kReady;
    }
    case 3: {
      const int32_t result = WaitOpenItem(g, devices, slot);
      if (result == 1) {
        SaveFlag(slot, slot->check_item) = 0;
        slot->check_step = 4;
      } else if (result == -7) {
        slot->check_step = 2;
        slot->check_item += 1;
      }
      break;
    }
    case 4:
      if (WaitContent(g, slot->open_overlapped, -8) != 0) {  // SaveSlot::WaitCloseItem
        slot->check_step = 2;
        slot->check_item += 1;
      }
      break;
  }
  return SaveSlot::kChecking;
}

// --- The slot's save and load ---

// The save file's content (the slot's content data from its file and display
// names) created or opened: `mode` 1 creates it, others open it (3 first
// checks the device has room for the content's size). 1 started, -2 no
// device, -10 no room, -5 failed. (SaveSlot::Create, sub_820A4E78; Xbox Live:
// XContentCreate.)
int32_t CreateContent(Guest& g, SaveDevices* devices, SaveSlot* slot, uint32_t mode) {
  constexpr uint32_t kCreateAlways = 2;
  constexpr uint32_t kOpenExisting = 3;
  guest::StackFrame frame(g.ctx, 208);
  const uint32_t disposition = mode == 1 ? kCreateAlways : kOpenExisting;
  if (slot->device == 0) {
    return -2;
  }
  if (mode == 3) {
    const uint64_t needed = game::xapi::ContentSize(uint32_t(devices->unknown_60),
                                                    uint32_t(devices->unknown_64));  // XContentCalculateSize
    game::files::GetContentDeviceData(
        uint32_t(slot->device),
        At<game::files::StorageDeviceData>(frame.Local(80)));  // XContentGetDeviceData
    const uint64_t free_bytes = *At<guest::be<uint64_t>>(frame.Local(96));
    if (free_bytes < needed) {
      return -10;
    }
  }
  ClearOverlapped(g, slot->content_overlapped);
  game::crt::FillMemory(guest::AddressOf(&slot->content_device), 0u, kContentDataBytes);  // memset
  std::strcpy(slot->content_file_name, slot->file_name);
  game::xapi::CopyWideText(AddressOf(slot->content_display_name), AddressOf(slot->display_name));  // Wide string copy
  slot->content_device = slot->device;
  slot->content_type = kSaveContentType;
  const uint32_t result = game::files::CreateContent(
      g, uint32_t(slot->user), devices->root_name,
      reinterpret_cast<const ContentData*>(&slot->content_device), disposition, 0u, 0u,
      reinterpret_cast<game::files::SystemOverlapped*>(
          slot->content_overlapped));  // XContentCreate
  return result == SaveSlot::kIoIncomplete ? 1 : -5;
}

// Once the content is ready, the save file opened at the slot's path and the
// read or write started (SaveSlot::WriteFile, sub_820A4F88, and ReadFile,
// sub_820A5118): 1 started, 0 pending, -99 no event, -3 no file, -7 failed.
int32_t StartFile(Guest& g, SaveSlot* slot, bool write) {
  constexpr uint32_t kGenericWrite = 0x40000000;
  constexpr uint32_t kGenericRead = 0x80000000;
  constexpr uint32_t kShareRead = 1;
  constexpr uint32_t kCreateAlways = 2;
  constexpr uint32_t kOpenExisting = 3;
  constexpr uint32_t kOverlappedNormal = 0x40000080;  // FILE_FLAG_OVERLAPPED | FILE_ATTRIBUTE_NORMAL
  guest::StackFrame frame(g.ctx, 96);
  const uint32_t result = game::threads::GetSystemOverlappedResult(g, reinterpret_cast<game::OverlappedRecord*>(slot->content_overlapped), 0u, 0u);  // XGetOverlappedResult
  if (result == SaveSlot::kIoPending) {
    return 0;
  }
  if (result != 0) {
    slot->file_event = 0;
    slot->file_handle = -1;
    return -7;
  }
  slot->file_event = game::threads::CreateEvent(g, 0u, 0u, 0u);  // CreateEvent
  if (slot->file_event == 0) {
    return -99;
  }
  slot->file_handle = int32_t(hooks::CreateGuestFile(g, guest::AddressOf(slot->path),
                                                     write ? kGenericWrite : kGenericRead,
                                                     write ? 0u : kShareRead, 0u,
                                                     write ? kCreateAlways : kOpenExisting,
                                                     kOverlappedNormal, 0u));  // CreateFile (wrapped)
  if (slot->file_handle == -1) {
    return -3;
  }
  std::memset(slot->file_overlapped, 0, sizeof(slot->file_overlapped));
  *reinterpret_cast<u32_be*>(&slot->file_overlapped[16]) = uint32_t(slot->file_event);
  // The game data file: written without addon content, which goes to the
  // sidecar save beside it, and read back with it (hooks/car_sidecar.h).
  // Overlapped I/O finishes before the call returns.
  // Replays the same, with a key file each; one whose addon car isn't here
  // fails to load as a damaged file would.
  const bool game_data = std::strcmp(slot->file_name, At<char>(kGameDataFileName)) == 0;
  const bool replay = std::strncmp(slot->file_name, "rep", 3) == 0;
  auto* overlapped = reinterpret_cast<game::files::FileOverlapped*>(slot->file_overlapped);
  if (write) {
    uint32_t data = uint32_t(slot->data);
    if (game_data) {
      data = hooks::car_sidecar::BeforeWrite(g, data, uint32_t(slot->data_size), slot->path);
    } else if (replay) {
      data = hooks::car_sidecar::BeforeReplayWrite(g, data, uint32_t(slot->data_size), slot->path);
    }
    game::files::WriteFile(g, uint32_t(slot->file_handle), data, uint32_t(slot->data_size), &slot->file_bytes,
                           overlapped);
  } else {
    game::files::ReadFile(g, uint32_t(slot->file_handle), uint32_t(slot->data),
                          uint32_t(slot->data_size), &slot->file_bytes, overlapped);
    if (game_data) {
      hooks::car_sidecar::AfterRead(g, uint32_t(slot->data), uint32_t(slot->data_size), uint32_t(overlapped->bytes),
                                    slot->path);
    } else if (replay && !hooks::car_sidecar::AfterReplayRead(g, uint32_t(slot->data), uint32_t(slot->data_size),
                                                              uint32_t(overlapped->bytes), slot->path)) {
      constexpr uint32_t kStatusUnsuccessful = 0xC0000001;
      overlapped->status = kStatusUnsuccessful;
    }
  }
  return 1;
}

// SaveSlot::SetThumbnail (sub_820A5330): 1 started, -2 no device, -9
// failed. (Xbox Live: XContentSetThumbnail.)
int32_t SetThumbnail(Guest& g, SaveSlot* slot) {
  guest::StackFrame frame(g.ctx, 112);
  if (slot->device == 0) {
    return -2;
  }
  ClearOverlapped(g, slot->content_overlapped);
  const uint32_t result = game::files::SetContentThumbnail(
      g, uint32_t(slot->user), reinterpret_cast<const ContentData*>(&slot->content_device),
      uint32_t(slot->thumbnail), uint32_t(slot->thumbnail_size),
      reinterpret_cast<game::files::SystemOverlapped*>(
          slot->content_overlapped));  // XContentSetThumbnail
  return result == SaveSlot::kIoIncomplete ? 1 : -9;
}

// The slot's failure words a save or load leaves (+952 while it runs: 1 a
// failed step, 2 the device full).
constexpr uint32_t kSaveFailed = 2;
constexpr uint32_t kSaveDiskFull = 3;
constexpr uint32_t kLoadFailed = 4;

// SaveSlot::SaveStep (state 7, sub_820A5E10): create, write, close, then the
// thumbnail; a finished save asks for a new enumeration.
uint32_t SaveStep(Guest& g, SaveDevices* devices, SaveSlot* slot) {
  guest::StackFrame frame(g.ctx, 112);
  if (!ClaimDevices(devices, slot)) {
    return SaveSlot::kSaving;
  }
  auto stop = [&](uint32_t failure) {
    slot->operation_step = 0;
    if (failure != 0) {
      slot->failure = failure;
    }
    devices->owner = 0;
    return failure != 0 ? uint32_t(SaveSlot::kFailed) : uint32_t(SaveSlot::kReady);
  };
  // The save's end: a new enumeration asked; failed by the failure word.
  auto finish = [&]() {
    slot->requests[SaveSlot::kEnumerateRequest] = 1;
    const uint32_t failed = slot->delete_failed;
    if (failed == 0) {
      slot->operation_step = 0;
      devices->owner = 0;
      return uint32_t(SaveSlot::kReady);
    }
    return stop(failed == 1 ? kSaveFailed : kSaveDiskFull);
  };
  switch (uint32_t(slot->operation_step)) {
    case 1: {
      const int32_t result = CreateContent(g, devices, slot, 1);
      slot->delete_failed = 0;
      if (result == 1) {
        slot->operation_step = 2;
      } else if (result == -2) {
        return stop(0);
      } else if (result == -5 || result == -99) {
        return stop(kSaveFailed);
      } else if (result == -10) {
        return stop(kSaveDiskFull);
      }
      break;
    }
    case 2: {
      const int32_t result = StartFile(g, slot, true);
      if (result == 1) {
        slot->operation_step = 3;
      } else if (result == -3 || result == -7 || result == -99) {
        slot->delete_failed = 1;
        slot->operation_step = 5;
      }
      break;
    }
    case 3: {
      const int32_t result = WaitFile(g, slot, -9, -10);  // SaveSlot::WaitWrite
      if (result == 1) {
        slot->operation_step = 5;
      } else if (result == -9 || result == -10) {
        slot->delete_failed = result == -9 ? 1u : 2u;
        slot->operation_step = 5;
      }
      break;
    }
    case 5:
      game::files::CloseContent(g, devices->root_name,
                                reinterpret_cast<game::files::SystemOverlapped*>(
                                    slot->content_overlapped));  // XContentClose
      slot->operation_step = 6;
      break;
    case 6: {
      const int32_t result = WaitClose(g, slot);
      if (result == 0) {
        break;
      }
      if (result != 1 && slot->delete_failed == 0) {
        slot->delete_failed = 1;
      }
      if (slot->delete_failed == 0 && slot->thumbnail != 0) {
        slot->operation_step = 7;
        break;
      }
      slot->operation_step = 0;
      return finish();
    }
    case 7:
      if (SetThumbnail(g, slot) == 1) {
        slot->operation_step = 8;
        break;
      }
      return stop(kSaveFailed);
    case 8: {
      const int32_t result = WaitContent(g, slot->content_overlapped, -9);  // SaveSlot::WaitThumbnail
      if (result == 0) {
        break;
      }
      if (result != 1 && slot->delete_failed == 0) {
        slot->delete_failed = 1;
      }
      slot->operation_step = 0;
      return finish();
    }
  }
  return SaveSlot::kSaving;
}

// SaveSlot::LoadStep (state 8, sub_820A6090): open, read, close.
uint32_t LoadStep(Guest& g, SaveDevices* devices, SaveSlot* slot) {
  guest::StackFrame frame(g.ctx, 112);
  if (!ClaimDevices(devices, slot)) {
    return SaveSlot::kLoading;
  }
  auto stop = [&](uint32_t failure) {
    slot->operation_step = 0;
    if (failure != 0) {
      slot->failure = failure;
    }
    devices->owner = 0;
    return failure != 0 ? uint32_t(SaveSlot::kFailed) : uint32_t(SaveSlot::kReady);
  };
  switch (uint32_t(slot->operation_step)) {
    case 1: {
      const int32_t result = CreateContent(g, devices, slot, 0);
      slot->delete_failed = 0;
      if (result == 1) {
        slot->operation_step = 2;
      } else if (result == -2) {
        return stop(0);
      } else if (result == -5 || result == -99) {
        return stop(kLoadFailed);
      }
      break;
    }
    case 2: {
      const int32_t result = StartFile(g, slot, false);
      if (result == 1) {
        slot->operation_step = 4;
      } else if (result == -3 || result == -7 || result == -99) {
        slot->operation_step = 5;
        slot->delete_failed = 1;
      }
      break;
    }
    case 4: {
      const int32_t result = WaitFile(g, slot, -11, -11);  // SaveSlot::WaitRead
      if (result == 1) {
        slot->operation_step = 5;
      } else if (result == -11) {
        slot->operation_step = 5;
        slot->delete_failed = 1;
      }
      break;
    }
    case 5:
      game::files::CloseContent(g, devices->root_name,
                                reinterpret_cast<game::files::SystemOverlapped*>(
                                    slot->content_overlapped));  // XContentClose
      slot->operation_step = 6;
      break;
    case 6: {
      const int32_t result = WaitClose(g, slot);
      if (result != 1 && result == -8 && slot->delete_failed == 0) {
        slot->delete_failed = 1;
      }
      if (result == 0) {
        break;
      }
      return stop(slot->delete_failed != 0 ? kLoadFailed : 0);
    }
  }
  return SaveSlot::kLoading;
}

// SaveSlot::DeleteStep (state 9)
uint32_t DeleteStep(Guest& g, SaveDevices* devices, SaveSlot* slot) {
  if (!ClaimDevices(devices, slot)) {
    return SaveSlot::kDeleting;
  }
  if (slot->operation_step == 9) {
    const int32_t result = DeleteSave(g, slot);
    slot->delete_failed = 0;
    if (result == 1) {
      slot->operation_step = 10;
      return SaveSlot::kDeleting;
    }
    if (result == -2) {
      slot->operation_step = 0;
      devices->owner = 0;
      return SaveSlot::kReady;
    }
    if (result == -12) {
      slot->operation_step = 0;
      slot->failure = SaveSlot::kDeleteFailed;
      devices->owner = 0;
      return SaveSlot::kFailed;
    }
    return SaveSlot::kDeleting;
  }
  if (slot->operation_step == 10) {
    const int32_t result = WaitContent(g, slot->content_overlapped, -12);  // SaveSlot::WaitDelete
    if (result == 0) {
      return SaveSlot::kDeleting;
    }
    if (result == -12 && slot->delete_failed == 0) {
      slot->delete_failed = 1;
    }
    slot->operation_step = 0;
    devices->owner = 0;
    if (slot->delete_failed == 0) {
      return SaveSlot::kReady;
    }
    slot->failure = SaveSlot::kDeleteFailed;
    return SaveSlot::kFailed;
  }
  return SaveSlot::kDeleting;
}

// SaveSlot::AllocBuffers (sub_820A4788): -1 bytes asked of operator new[]
// (sub_8258C0C0) when the size would overflow.
void AllocBuffers(Guest& g, SaveSlot* slot, uint32_t count) {
  constexpr uint32_t kSaveBytes = 308;
  constexpr uint32_t kTooMany = 0xFFFFFFFFu;
  const uint32_t save_bytes = count <= kTooMany / kSaveBytes ? count * kSaveBytes : kTooMany;
  slot->saves = game::memory::OperatorNewArray(g, save_bytes);
  const uint32_t flag_bytes = count <= kTooMany / 4 ? count * 4 : kTooMany;
  slot->save_flags = game::memory::OperatorNewArray(g, flag_bytes);
}

// SlotArray::Reset (sub_820A5810)
void ResetSlotArray(Guest& g, u32_be& slots) {
  if (slots == 0) {
    return;
  }
  SlotArrayHeader* header = At<SlotArrayHeader>(slots - uint32_t(sizeof(SlotArrayHeader)));
  if (header->count != 0) {
    g.CallVirtual(At<SaveSlot>(slots), guest::kDeletingDestructorSlot, kSlotArrayDeleteFlags);
  } else {
    game::memory::OperatorDeleteArray(g, header);  // operator delete[]
  }
  slots = 0;
}

// SaveDevices::Destroy (sub_820A5908): the run loop's handlers aren't removed.
void DestroyDevices(Guest& g, SaveDevices* devices) {
  devices->vtable = SaveDevices::kVtable;
  if (devices->listener != 0) {
    game::files::CloseAnyHandle(g, devices->listener);
  }
  ResetSlotArray(g, devices->slots);
  devices->vtable = SaveDevices::kBaseVtable;
}

// SaveDevices::SaveDevices' frame: the delegates it hands the run loop.
struct SaveDevicesFrame {
  uint8_t linkage[80];
  game::app::Delegate update;
  uint8_t unknown_92[4];
  game::app::Delegate on_event;
  uint8_t unknown_108[68];
};
GUEST_OFFSET(SaveDevicesFrame, update, 80);
GUEST_OFFSET(SaveDevicesFrame, on_event, 96);
GUEST_SIZE(SaveDevicesFrame, 176);

constexpr uint32_t kSlotVtable = 0x82002150;
constexpr uint32_t kSlotCount = 4;
constexpr uint32_t kSelectorFlags = 512;
constexpr uint32_t kDevicesRootName = 0x820021A0;  // Read-only; SetRootName replaces it.
constexpr uint32_t kUpdate = 0x820A4838;            // SaveDevices::Update
constexpr uint32_t kOnEvent = 0x820A4A28;           // SaveDevices::OnEvent
// The slot state handlers, by SaveSlot::State.
constexpr uint32_t kSlotHandlers[10] = {0x820A4A98, 0x820A5AA0, 0x820A4AB8, 0x820A5B00,
                                        0x820A4AE0, 0x820A5BE8, 0x820A5CB0, 0x820A5E10,
                                        0x820A6090, 0x820A6238};

}  // namespace

// SaveDevices::SaveDevices (sub_820A6388): the run loop copies the delegates
// built in the frame.
void game::SaveDevicesConstruct(Guest& g, SaveDevices* devices, const game::SaveDevicesSetUp* set_up,
                      uint32_t enumerate_count) {
  guest::StackFrame stack(g.ctx, uint32_t(sizeof(SaveDevicesFrame)));
  SaveDevicesFrame* frame = At<SaveDevicesFrame>(stack.Local(0));
  devices->vtable = SaveDevices::kVtable;
  frame->update = {game::app::Delegate::kVtable, guest::AddressOf(devices), kUpdate};
  devices->unknown_12 = set_up->framework;
  devices->tick_key = set_up->tick_key;
  devices->listener_key = set_up->listener_key;
  g.CallVirtual(At<RunLoop>(set_up->run_loop), RunLoop::kAddTickHandlerSlot, &devices->tick_key,
                &frame->update);
  frame->update.vtable = game::app::Delegate::kBaseVtable;
  frame->on_event = {game::app::Delegate::kVtable, guest::AddressOf(devices), kOnEvent};
  g.CallVirtual(At<RunLoop>(set_up->run_loop), RunLoop::kAddListenerSlot, &devices->listener_key,
                &frame->on_event);
  frame->on_event.vtable = game::app::Delegate::kBaseVtable;

  devices->listener =
      game::system_library::CreateListener(1u);  // XNotifyCreateListener (storage devices)
  devices->selector_flags = kSelectorFlags;
  devices->slot_count = int32_t(kSlotCount);
  const uint32_t array = game::memory::OperatorNewArray(
      g, uint32_t(sizeof(SlotArrayHeader) + sizeof(SaveSlot) * kSlotCount));
  uint32_t slots = 0;
  if (array != 0) {
    At<SlotArrayHeader>(array)->count = kSlotCount;
    slots = array + uint32_t(sizeof(SlotArrayHeader));
    for (uint32_t i = 0; i < kSlotCount; i++) {
      SaveSlot* slot = guest::Element<SaveSlot>(slots, i);
      slot->vtable = kSlotVtable;
      slot->device = 0;
      slot->free_bytes = 0;
      for (u32_be& request : slot->requests) {
        request = 0;
      }
      slot->save_count = 0;
      slot->state = SaveSlot::kReady;
      slot->enumerate_step = 0;
      slot->operation_step = 0;
      slot->failure = SaveSlot::kNoFailure;
    }
  }
  devices->slots = slots;
  devices->enumerate_count = enumerate_count;
  // With a failed allocation the original gives buffers to slots at low
  // addresses; here none.
  if (devices->slots != 0) {
    for (int32_t i = 0; i < devices->slot_count; i++) {
      AllocBuffers(g, devices->Slot(uint32_t(i)), devices->enumerate_count);
    }
  }
  devices->owner = 0;
  for (uint32_t state = 0; state < 10; state++) {
    devices->handlers[state] = kSlotHandlers[state];
  }
  devices->unknown_60 = 1024;
  devices->unknown_64 = 1;
  std::strcpy(devices->root_name, At<char>(kDevicesRootName));
}

namespace {

// --- The save layer ---

constexpr uint32_t kSaveBuffers = 0x8280F1F8;  // [it] the save buffers (writable)
constexpr uint32_t kPlayClock = 0x826B5870;    // Frames played (writable)
constexpr uint32_t kMemCommit = 0x1000;
constexpr uint32_t kMemRelease = 0x8000;
constexpr uint32_t kPageReadWrite = 4;
constexpr int32_t kMostReplays = 99;  // With fewer, the list can start with an empty entry.

enum SaveAnswer : uint32_t {
  kRoom = 0,
  kNoRoom = 2,
  kNoDevice = 3,
  kBusy = 4,
  kNotReplay = 5,
  kReplayRead = 6,
  kDone = 7,  // Also: the game data found.
  kFoundDamaged = 8,
};

SaveBuffers* Buffers() { return At<SaveBuffers>(*At<u32_be>(kSaveBuffers)); }

// SaveSlots::OfController (sub_8228CB68): the user count when not found.
int32_t SlotOfController(Guest& g, uint32_t controller) {
  const int32_t count = int32_t(UserCount(g));
  int32_t i = 0;
  while (i < count && UserAt(g, uint32_t(i)) != controller) {
    i++;
  }
  return count <= 0 ? count : i;
}

uint32_t PlayerSlot(Guest& g, uint32_t player) {
  return uint32_t(SlotOfController(g, *guest::Element<u32_be>(kSaveController, player)));
}

template <typename... Args>
uint32_t AskDevices(Guest& g, uint32_t vtable_slot, Args... args) {
  return g.CallVirtual(Devices(g), vtable_slot, args...);
}

bool Pending(Guest& g, uint32_t slot) {
  return AskDevices(g, SaveDevices::kPendingSlot, slot) != 0;
}
uint32_t SaveCount(Guest& g, uint32_t slot) {
  return AskDevices(g, SaveDevices::kSaveCountSlot, slot);
}
ContentData* SaveAt(Guest& g, uint32_t slot, uint32_t index) {
  return At<ContentData>(AskDevices(g, SaveDevices::kSaveAtSlot, slot, index));
}
// SaveInterface::FreeBytes: low word only.
uint32_t FreeBytes(Guest& g, uint32_t slot) {
  return uint32_t(AskDevices(g, SaveDevices::kFreeBytesSlot, slot));
}

// 0 when the slot's saves can be read.
uint32_t CheckSlot(Guest& g, uint32_t slot, uint32_t state) {
  if (state == SaveSlot::kFailed) {
    return kNoDevice;
  }
  if (state != SaveSlot::kReady || Pending(g, slot)) {
    return kBusy;
  }
  return 0;
}

bool IsReplayName(const char* name) { return name[0] == 'r' && name[1] == 'e' && name[2] == 'p'; }

}  // namespace

// GameData::Find (sub_8228D138): kNoDevice also when the save isn't there.
uint32_t game::FindGameData(Guest& g, uint32_t player) {
  const uint32_t slot = PlayerSlot(g, player);
  const int32_t count = int32_t(SaveCount(g, slot));
  if (const uint32_t answer = CheckSlot(g, slot, SlotState(g, slot))) {
    return answer;
  }
  const char* name = At<char>(kGameDataFileName);
  for (int32_t i = 0; i < count; i++) {
    if (std::strcmp(SaveAt(g, slot, uint32_t(i))->file_name, name) == 0) {
      const bool damaged = AskDevices(g, SaveDevices::kSaveFlagSlot, slot, uint32_t(i)) != 0;
      return damaged ? kFoundDamaged : kDone;
    }
  }
  return kNoDevice;
}

// SaveSlots::Device (sub_8228CE78)
uint32_t game::PlayerSaveDevice(Guest& g, uint32_t player) {
  const uint32_t slot = PlayerSlot(g, player);
  return AskDevices(g, SaveDevices::kDeviceSlot, slot);
}

// Replays::CheckRoom (sub_8228D428)
uint32_t game::ReplaysCheckRoom(Guest& g, uint32_t player) {
  const uint32_t slot = PlayerSlot(g, player);
  if (const uint32_t answer = CheckSlot(g, slot, SlotState(g, slot))) {
    return answer;
  }
  const uint32_t free_bytes = FreeBytes(g, slot);
  const uint32_t needed = uint32_t(game::xapi::ContentSize(SaveBuffers::kReplayBytes, 0u));  // In content blocks.
  return free_bytes >= needed ? kRoom : kNoRoom;
}

// GameData::Check (sub_8228D038): 1 when the player's device holds the game
// data, else whether a new one would fit (kRoom, kNoRoom); kNoDevice or
// kBusy as Replays::CheckRoom.
uint32_t game::GameDataCheck(Guest& g, uint32_t player) {
  const uint32_t slot = PlayerSlot(g, player);
  const int32_t count = int32_t(SaveCount(g, slot));
  if (const uint32_t answer = CheckSlot(g, slot, SlotState(g, slot))) {
    return answer;
  }
  const uint32_t free_bytes = FreeBytes(g, slot);
  const uint32_t needed = uint32_t(game::xapi::ContentSize(kSaveBytes, 0u));  // In content blocks.
  const char* name = At<char>(kGameDataFileName);
  for (int32_t i = 0; i < count; i++) {
    if (std::strcmp(SaveAt(g, slot, uint32_t(i))->file_name, name) == 0) {
      return 1;
    }
  }
  return free_bytes >= needed ? kRoom : kNoRoom;
}

namespace {

// Replays::Count (sub_8228D688): player 0's saves named "rep...".
uint32_t CountReplays(Guest& g, u32_be& count) {
  count = 0;
  const uint32_t state = SlotState(g, PlayerSlot(g, 0));
  const int32_t saves = int32_t(SaveCount(g, PlayerSlot(g, 0)));
  if (state == SaveSlot::kFailed) {
    return kNoDevice;
  }
  if (state != SaveSlot::kReady || Pending(g, PlayerSlot(g, 0))) {
    return kBusy;
  }
  for (int32_t i = 0; i < saves; i++) {
    if (IsReplayName(SaveAt(g, PlayerSlot(g, 0), uint32_t(i))->file_name)) {
      count += 1;
    }
  }
  return kDone;
}

// Replays::Sort (sub_8228CC28): swaps go through a copy in the original's
// 176-byte frame.
void SortReplays(Guest& g, uint32_t records) {
  struct SortFrame {
    uint8_t linkage[80];
    ReplayRecord copy;
  };
  guest::StackFrame frame(g.ctx, 176);
  ReplayRecord* copy = &At<SortFrame>(frame.Local(0))->copy;
  constexpr uint32_t kBytes = sizeof(ReplayRecord);
  for (int32_t i = 1; i - 1 < Buffers()->count - 1; i++) {
    ReplayRecord* first = guest::Element<ReplayRecord>(records, uint32_t(i - 1));
    for (int32_t j = i; j < Buffers()->count; j++) {
      ReplayRecord* other = guest::Element<ReplayRecord>(records, uint32_t(j));
      if (first->number > other->number) {
        renderer::Memcpy(g, guest::AddressOf(copy), guest::AddressOf(first), kBytes);  // memcpy
        renderer::Memcpy(g, guest::AddressOf(first), guest::AddressOf(other), kBytes);
        renderer::Memcpy(g, guest::AddressOf(other), guest::AddressOf(copy), kBytes);
      }
    }
  }
}

// A stack argument (the 9th on), 8 bytes apart.
struct StackArgument {
  u32_be value;
  uint8_t unknown_4[4];
};
GUEST_SIZE(StackArgument, 8);

// "rep_" and the record's twelve numbers.
constexpr uint32_t kReplayNameFormat = 0x82011C54;  // Read-only.
constexpr uint32_t kReplayDisplayFormat = 0x82011BF8;  // UTF-16, read-only.
constexpr uint32_t kReplayDataText = 0x82011C3C;  // "REPLAY DATA", UTF-16, read-only.
constexpr uint32_t kModeNames = 0x82628050;  // A UTF-16 name per mode (writable).
constexpr uint32_t kTimeSignBit = 0x80000000u;  // Not carried by the name.
constexpr uint32_t kMostMinutes = 59;
constexpr uint32_t kMostTime = 0x3BEFE7;  // 59:59.999.

// ReplayRecord::time's parts.
uint32_t TimeMinutes(uint32_t time) { return (time >> 16) & 0x7FFF; }
uint32_t TimeSeconds(uint32_t time) { return (time >> 10) & 0x3F; }
uint32_t TimeThousandths(uint32_t time) { return time & 0x3FF; }

// Replays::ReadEntry's frame: sscanf's last seven pointers, then the twelve
// numbers it reads.
struct ReadEntryFrame {
  uint8_t linkage[84];
  StackArgument arguments[7];
  uint8_t unknown_140[4];
  i32_be minutes;
  i32_be seconds;
  i32_be thousandths;
  i32_be year;
  i32_be month;
  i32_be day;
  i32_be hour;
  i32_be minute;
  i32_be mode;
  i32_be number;
  i32_be unknown_24;
  i32_be unknown_32;
  uint8_t unknown_192[48];
};
GUEST_OFFSET(ReadEntryFrame, minutes, 144);
GUEST_OFFSET(ReadEntryFrame, number, 180);
GUEST_SIZE(ReadEntryFrame, 240);

// Replays::ReadEntry (sub_8228D4C8): player 0's save `index` into a record and
// list entry when it's a replay. Numbers a short name leaves unread are the
// frame's, read as the original reads them.
uint32_t ReadReplayEntry(Guest& g, uint32_t index, ReplayRecord* record, ReplayEntry* entry) {
  guest::StackFrame stack(g.ctx, uint32_t(sizeof(ReadEntryFrame)));
  ReadEntryFrame* frame = At<ReadEntryFrame>(stack.Local(0));
  const uint32_t state = SlotState(g, PlayerSlot(g, 0));
  if (state == SaveSlot::kFailed) {
    return kNoDevice;
  }
  if (state != SaveSlot::kReady || Pending(g, PlayerSlot(g, 0))) {
    return kBusy;
  }
  ContentData* save = SaveAt(g, PlayerSlot(g, 0), index);
  if (!IsReplayName(save->file_name)) {
    return kNotReplay;
  }
  i32_be* on_stack[7] = {&frame->minute,  &frame->mode,    &frame->unknown_24, &frame->unknown_32,
                         &frame->minutes, &frame->seconds, &frame->thousandths};
  for (int i = 0; i < 7; i++) {
    frame->arguments[i].value = guest::AddressOf(on_stack[i]);
  }
  game::crt::ScanText(g, guest::AddressOf(save->file_name), uint32_t(std::strlen(save->file_name)),
                      kReplayNameFormat,
                      {guest::AddressOf(&frame->number), guest::AddressOf(&frame->year),
                       guest::AddressOf(&frame->month), guest::AddressOf(&frame->day),
                       guest::AddressOf(&frame->hour)});  // sscanf
  record->year = uint16_t(frame->year);
  record->month = uint16_t(frame->month);
  record->day = uint16_t(frame->day);
  record->hour = uint16_t(frame->hour);
  record->minute = uint16_t(frame->minute);
  record->mode = uint32_t(frame->mode);
  record->unknown_24 = uint32_t(frame->unknown_24);
  record->unknown_32 = uint32_t(frame->unknown_32);
  record->number = frame->number;
  record->time = (record->time & kTimeSignBit) | ((uint32_t(frame->minutes) & 0x7FFF) << 16) |
                 ((uint32_t(frame->seconds) & 0x3F) << 10) | (uint32_t(frame->thousandths) & 0x3FF);
  game::crt::CopyStringChecked(g, guest::AddressOf(entry->file_name), uint32_t(sizeof(entry->file_name)), guest::AddressOf(save->file_name));  // strcpy_s
  game::crt::CopyWideStringChecked(g, guest::AddressOf(entry->display_name), 128u, guest::AddressOf(save->display_name));  // Wide copy.
  entry->number = record->number;
  return kReplayRead;
}

// Replays::Save's frame: sprintf's last six stack arguments (swprintf's last
// two over the first two), then the names it builds.
struct SaveReplayFrame {
  uint8_t linkage[84];
  StackArgument arguments[5];
  u32_be last_argument;
  char file_name[42];
  uint8_t unknown_170[6];
  guest::u16_be display_name[128];
  uint8_t unknown_432[48];
};
GUEST_OFFSET(SaveReplayFrame, last_argument, 124);
GUEST_OFFSET(SaveReplayFrame, file_name, 128);
GUEST_OFFSET(SaveReplayFrame, display_name, 176);
GUEST_SIZE(SaveReplayFrame, 480);

// Replays::Save (sub_8228D228): the time in the name is capped at 59:59.999.
uint32_t SaveReplay(Guest& g, const ReplayRecord* record, uint32_t data) {
  guest::StackFrame stack(g.ctx, uint32_t(sizeof(SaveReplayFrame)));
  SaveReplayFrame* frame = At<SaveReplayFrame>(stack.Local(0));
  std::memset(frame->file_name, 0, sizeof(frame->file_name));
  game::crt::FillMemory(guest::AddressOf(frame->display_name), 0u, uint32_t(sizeof(frame->display_name)));  // memset
  uint32_t time = record->time;
  if ((time & 0x7FFF0000) > (kMostMinutes << 16)) {
    time = (time & kTimeSignBit) | kMostTime;
  }
  frame->arguments[0].value = record->mode;
  frame->arguments[1].value = uint32_t(game::CarBaseId(int32_t(uint32_t(record->unknown_24))));  // an addon car: its base's
  frame->arguments[2].value = record->unknown_32;
  frame->arguments[3].value = TimeMinutes(time);
  frame->arguments[4].value = TimeSeconds(time);
  frame->last_argument = TimeThousandths(time);
  game::crt::Sprintf(g, frame->file_name, kReplayNameFormat, uint32_t(record->number),
         uint32_t(record->year), uint32_t(record->month), uint32_t(record->day),
         uint32_t(record->hour), uint32_t(record->minute));  // sprintf
  const uint32_t mode_name = *guest::Element<u32_be>(kModeNames, record->mode);
  frame->arguments[0].value = uint32_t(record->hour);
  frame->arguments[1].value = uint32_t(record->minute);
  game::FormatWideText(g, guest::AddressOf(frame->display_name), kReplayDisplayFormat,
                       {kReplayDataText, uint32_t(record->number), mode_name, uint32_t(record->year),
                        uint32_t(record->month), uint32_t(record->day)});  // swprintf
  const uint32_t slot = PlayerSlot(g, 0);
  return RequestSave(g, slot, frame->display_name, frame->file_name, At<char>(kSavePath), data,
                     SaveBuffers::kReplayBytes, 0, 0);
}

}  // namespace

// Replays::BuildList (sub_8228D760): the old arrays are freed but not cleared.
// With `add_empty` and fewer than 99 replays, entry 0 is an empty one (number 0).
uint32_t game::ReplaysBuildList(Guest& g, bool add_empty) {
  u32_be count;
  const uint32_t answer = CountReplays(g, count);
  if (answer != kDone) {
    return answer;
  }
  SaveBuffers* buffers = Buffers();
  if (buffers->records != 0) {
    game::memory::FreeVirtual(g, buffers->records, 0u, kMemRelease);  // VirtualFree
    buffers = Buffers();
  }
  if (buffers->entries != 0) {
    game::memory::FreeVirtual(g, buffers->entries, 0u, kMemRelease);
  }
  int32_t total = int32_t(uint32_t(count));
  const bool with_empty = total < kMostReplays && add_empty;
  if (with_empty) {
    total += 1;
  }
  const uint32_t record_bytes = uint32_t(total) * uint32_t(sizeof(ReplayRecord));
  const uint32_t entry_bytes = uint32_t(total) * uint32_t(sizeof(ReplayEntry));
  Buffers()->records = game::memory::AllocateVirtual(g, 0u, record_bytes, kMemCommit, kPageReadWrite);
  Buffers()->entries = game::memory::AllocateVirtual(g, 0u, entry_bytes, kMemCommit, kPageReadWrite);
  uint32_t next = 0;
  if (with_empty) {
    Buffers()->Record(0)->number = 0;
    Buffers()->Entry(0)->number = 0;
    next = 1;
  }
  Buffers()->count = total;
  ReplayRecord* record = Buffers()->Record(next);
  ReplayEntry* entry = Buffers()->Entry(next);
  for (uint32_t i = 0; i < SaveCount(g, PlayerSlot(g, 0)); i++) {
    const int32_t read = int32_t(ReadReplayEntry(g, i, record, entry));
    if (read == kNoDevice || read == kBusy) {
      return uint32_t(read);
    }
    if (read == kReplayRead) {
      record++;
      entry++;
    }
  }
  SortReplays(g, Buffers()->records);
  return kDone;
}

namespace {

ReplayEntry* FindReplayEntry(int32_t number) {
  SaveBuffers* buffers = Buffers();
  for (int32_t i = 0; i < buffers->count; i++) {
    ReplayEntry* entry = buffers->Entry(uint32_t(i));
    if (entry->number == number) {
      return entry;
    }
  }
  return nullptr;
}

}  // namespace

// Replays::Load (sub_8228D370)
uint32_t game::ReplaysLoad(Guest& g, uint32_t index) {
  const int32_t number = Buffers()->Record(index)->number;
  const uint32_t entry = guest::AddressOf(FindReplayEntry(number));
  const uint32_t slot = PlayerSlot(g, 0);
  // With no entry the original passes 42 and 0 on.
  return AskDevices(g, SaveDevices::kRequestLoadSlot, slot,
                    entry + uint32_t(offsetof(ReplayEntry, display_name)), entry, kSavePath,
                    uint32_t(Buffers()->replay), SaveBuffers::kReplayBytes);
}

// Replays::Delete (sub_8228D9A8): 0 when the number isn't in the list.
uint32_t game::ReplaysDelete(Guest& g, int32_t number) {
  ReplayEntry* entry = FindReplayEntry(number);
  if (entry == nullptr) {
    return 0;
  }
  const uint32_t slot = PlayerSlot(g, 0);
  AskDevices(g, SaveDevices::kRequestDeleteSlot, slot, entry->display_name, entry->file_name);
  return 1;
}

// Replays::SaveNew (sub_8228D918): numbered with the first number from 1 the
// sorted list doesn't have at its place, else the count + 1.
uint32_t game::ReplaysSaveNew(Guest& g) {
  SaveBuffers* buffers = Buffers();
  const int32_t end = buffers->count + 1;
  int32_t number = end;
  if (end > 1) {
    number = 1;
    while (number < end && buffers->Record(uint32_t(number))->number == number) {
      number++;
    }
  }
  At<ReplayRecord>(buffers->record)->number = number;
  return SaveReplay(g, At<ReplayRecord>(Buffers()->record), Buffers()->replay);
}

// SaveBuffers::Create (sub_8228CA98)
void game::SaveBuffersCreate(Guest& g) {
  if (*At<u32_be>(kSaveBuffers) != 0) {
    return;
  }
  auto alloc = [&](uint32_t bytes) {
    return game::memory::AllocateVirtual(g, 0u, bytes, kMemCommit, kPageReadWrite);  // VirtualAlloc
  };
  *At<u32_be>(kSaveBuffers) = alloc(uint32_t(sizeof(SaveBuffers)));
  std::memset(Buffers(), 0, sizeof(SaveBuffers));
  Buffers()->game_data = alloc(SaveBuffers::kGameDataBytes);
  Buffers()->replay = alloc(SaveBuffers::kReplayBytes);
  Buffers()->record = alloc(uint32_t(sizeof(ReplayRecord)));
}

namespace {

void FreeSaveBuffer(Guest& g, u32_be& buffer) {
  if (buffer != 0) {
    game::memory::FreeVirtual(g, buffer, 0u, kMemRelease);  // VirtualFree
    buffer = 0;
  }
}

// SaveBuffers::FreeReplayList (sub_8228CBD0)
void FreeReplayList(Guest& g) { FreeSaveBuffer(g, Buffers()->records); }

}  // namespace

// PlayTime::Add (sub_82110928): adds the frames since the stats' clock mark.
PlayTime* game::PlayTimeAdd(PlayTime* total, SaveStats* stats) {
  constexpr uint32_t kFramesPerSecond = 30;
  constexpr uint32_t kFramesPerMinute = 1800;
  constexpr uint32_t kFramesPerHour = 108000;
  const uint32_t now = *At<u32_be>(kPlayClock);
  PlayTime& time = stats->play_time;
  const uint32_t played = now - uint32_t(stats->play_clock_mark);
  stats->play_clock_mark = now;
  uint32_t hours = played / kFramesPerHour + uint32_t(time.hours);
  uint32_t minutes = played % kFramesPerHour / kFramesPerMinute + time.minutes;
  uint32_t seconds = played % kFramesPerMinute / kFramesPerSecond + time.seconds;
  uint32_t frames = played % kFramesPerSecond + time.frames;
  seconds += frames / kFramesPerSecond;
  frames %= kFramesPerSecond;
  minutes += seconds / 60;
  seconds %= 60;
  hours += minutes / 60;
  minutes %= 60;
  time.seconds = uint8_t(seconds);
  time.minutes = uint8_t(minutes);
  time.frames = uint8_t(frames);
  time.hours = hours;
  total->hours = hours;
  total->minutes = time.minutes;
  total->seconds = time.seconds;
  total->frames = time.frames;
  total->unknown_7 = time.unknown_7;
  return total;
}

// PlayTime::Update (sub_82112988)
void game::PlayTimeUpdate(game::SaveData* save) {
  PlayTime total;
  PlayTimeAdd(&total, &save->stats);
}

// SaveBuffers::Destroy: the header isn't checked.
void game::DestroySaveBuffers(Guest& g) {
  FreeReplayList(g);
  FreeSaveBuffer(g, Buffers()->game_data);
  FreeSaveBuffer(g, Buffers()->replay);
  FreeSaveBuffer(g, Buffers()->record);
  game::memory::FreeVirtual(g, *At<u32_be>(kSaveBuffers), 0u, kMemRelease);
  *At<u32_be>(kSaveBuffers) = 0;
}

#define SBX_SAVE_INTERFACE_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                  \
  Guest g(ctx, base);

namespace game {

// SaveInterface::Init
void SaveInterfaceInit(Guest& g, uint32_t app) {
  *At<u32_be>(kAppServices) = app;
  g.CallVirtual(Devices(g), SaveDevices::kSetRootNameSlot, kRootName);
}

// SaveInterface::Clear
void SaveInterfaceClear() { *At<u32_be>(kAppServices) = 0; }

}  // namespace game

// App::SaveDevices and App::Users: App::framework_input's slots 10 and 9.
extern "C" GUEST_FUNC(sub_820949C8) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820949C8)
  g.CallVirtual(At<u32_be>(App::FromServices(ctx.r3.u32)->framework_input), 10);
}

extern "C" GUEST_FUNC(sub_820949E0) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820949E0)
  g.CallVirtual(At<u32_be>(App::FromServices(ctx.r3.u32)->framework_input), 9);
}

// Users::SignedIn: the user's controller, or -1.
extern "C" GUEST_FUNC(sub_82099E00) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_82099E00)
  Users* users = At<Users>(ctx.r3.u32);
  const uint32_t user = ctx.r4.u32;
  if (user < users->count) {
    const int32_t controller = *guest::Element<guest::i32_be>(guest::AddressOf(users->controllers), user);
    if (guest::Element<game::UserRecord>(guest::AddressOf(users->records), uint32_t(controller))->signed_in != 0) {
      ctx.r3.u64 = uint32_t(controller);
      return;
    }
  }
  ctx.r3.s64 = -1;
}

// Save slot getters: r3 the slots, r4 the slot.
extern "C" GUEST_FUNC(sub_820A5970) {  // SaveSlot::RequestDevice
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A5970)
  Slot(ctx)->requests[0] = 1;
}

extern "C" GUEST_FUNC(sub_820A5988) {  // SaveSlot::Device
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A5988)
  ctx.r3.u64 = uint32_t(Slot(ctx)->device);
}

extern "C" GUEST_FUNC(sub_820A59B8) {  // SaveSlot::SaveCount
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A59B8)
  ctx.r3.u64 = uint32_t(Slot(ctx)->save_count);
}

extern "C" GUEST_FUNC(sub_820A5A10) {  // SaveSlot::State
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A5A10)
  ctx.r3.u64 = uint32_t(Slot(ctx)->state);
}

extern "C" GUEST_FUNC(sub_820A59A0) {  // SaveSlot::FreeBytes (a doubleword)
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A59A0)
  ctx.r3.u64 = uint64_t(Slot(ctx)->free_bytes);
}

// SaveSlot::SaveAt: r5 the index.
extern "C" GUEST_FUNC(sub_820A59D0) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A59D0)
  ctx.r3.u64 = guest::AddressOf(guest::Element<ContentData>(Slot(ctx)->saves, ctx.r5.u32));
}

// SaveSlot::Pending
extern "C" GUEST_FUNC(sub_820A5A28) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A5A28)
  uint32_t sum = 0;
  for (const u32_be& request : Slot(ctx)->requests) {
    sum += request;
  }
  ctx.r3.u64 = sum;
}

// SaveDevices::SetRootName
extern "C" GUEST_FUNC(sub_820A57A0) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A57A0)
  char* to = At<SaveDevices>(ctx.r3.u32)->root_name;
  for (const char* from = At<char>(ctx.r4.u32); (*to++ = *from++) != 0;) {
  }
}

extern "C" GUEST_FUNC(sub_82112988) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_82112988)
  game::PlayTimeUpdate(At<game::SaveData>(ctx.r3.u32));
}

// r3 passed on as r4; r5 as the first call leaves it.
#define SBX_DEVICES_CALL(address, slot)                                         \
  extern "C" GUEST_FUNC(sub_##address) {                                        \
    SBX_SAVE_INTERFACE_FALLBACK(sub_##address)                                  \
    const uint32_t a = ctx.r3.u32;                                              \
    const uint32_t devices = AppPart(g, AppServicesSlot::kSaveDevices);         \
    g.CallVirtual(At<u32_be>(devices), slot, a);                                \
  }

SBX_DEVICES_CALL(820A03F0, 1)  // SaveInterface::RequestDevice
SBX_DEVICES_CALL(820A04B0, 4)  // SaveInterface::SaveCount
SBX_DEVICES_CALL(820A0560, 8)  // SaveInterface::Pending
SBX_DEVICES_CALL(820A05B8, 2)  // SaveInterface::Device

#undef SBX_DEVICES_CALL

// SaveInterface::FreeBytes
extern "C" GUEST_FUNC(sub_820A0508) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A0508)
  ctx.r3.u64 = FreeBytes(g, ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_820A0610) {  // SaveInterface::SaveAt
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A0610)
  const uint32_t a = ctx.r3.u32, b = ctx.r4.u32;
  const uint32_t devices = AppPart(g, AppServicesSlot::kSaveDevices);
  g.CallVirtual(At<u32_be>(devices), 5, a, b);
}

// SaveInterface::UserCount and UserAt: the users' slots 1 and 2.
extern "C" GUEST_FUNC(sub_820A07C0) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A07C0)
  UserCount(g);
}

extern "C" GUEST_FUNC(sub_820A0808) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A0808)
  UserAt(g, ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_8228CB68) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_8228CB68)
  ctx.r3.s64 = SlotOfController(g, ctx.r3.u32);
}

// Plain getters: the word at +92, and Users::count (+216).
extern "C" GUEST_FUNC(sub_8236FD60) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_8236FD60)
  struct Object92 {
    uint8_t unknown_0[92];
    u32_be word_92;
  };
  ctx.r3.u64 = uint32_t(At<Object92>(ctx.r3.u32)->word_92);
}

extern "C" GUEST_FUNC(sub_82473DE8) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_82473DE8)
  ctx.r3.u64 = uint32_t(At<Users>(ctx.r3.u32)->count);
}

// SaveInterface::Init
extern "C" GUEST_FUNC(sub_820A01A0) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A01A0)
  game::SaveInterfaceInit(g, ctx.r3.u32);
}

// SaveInterface::Clear
extern "C" GUEST_FUNC(sub_820A01F0) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A01F0)
  game::SaveInterfaceClear();
}

extern "C" GUEST_FUNC(sub_820A0200) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A0200)
  ctx.r3.u64 = SlotState(g, ctx.r3.u32);
}

// SaveInterface::Failure
extern "C" GUEST_FUNC(sub_820A02E0) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A02E0)
  ctx.r3.u64 = SlotFailure(g, ctx.r3.u32);
}

// SaveInterface::AcknowledgeFailure
extern "C" GUEST_FUNC(sub_820A0398) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A0398)
  AcknowledgeFailure(g, ctx.r3.u32);
}

// SaveInterface::SaveFlag
extern "C" GUEST_FUNC(sub_820A0448) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A0448)
  const uint32_t slot = ctx.r3.u32, item = ctx.r4.u32;
  g.CallVirtual(Devices(g), SaveDevices::kSaveFlagSlot, slot, item);
}

extern "C" GUEST_FUNC(sub_820A0678) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A0678)
  ctx.r3.u64 = RequestSave(g, ctx.r3.u32, At<guest::u16_be>(ctx.r4.u32), At<char>(ctx.r5.u32),
                           At<char>(ctx.r6.u32), ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32);
}

// SaveInterface::Load
extern "C" GUEST_FUNC(sub_820A06F8) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A06F8)
  const uint32_t slot = ctx.r3.u32, name = ctx.r4.u32, file = ctx.r5.u32, path = ctx.r6.u32,
                 buffer = ctx.r7.u32, size = ctx.r8.u32;
  g.CallVirtual(Devices(g), SaveDevices::kRequestLoadSlot, slot, name, file, path, buffer, size);
}

// SaveInterface::Delete
extern "C" GUEST_FUNC(sub_820A0768) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A0768)
  const uint32_t slot = ctx.r3.u32, name = ctx.r4.u32, file = ctx.r5.u32;
  g.CallVirtual(Devices(g), SaveDevices::kRequestDeleteSlot, slot, name, file);
}

// The save devices' vtable slots: r3 the devices, r4 the slot.

// SaveDevices::SaveFlag (slot 6)
extern "C" GUEST_FUNC(sub_820A59F0) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A59F0)
  ctx.r3.u64 = uint32_t(SaveFlag(Slot(ctx), ctx.r5.u32));
}

// SaveDevices::Failure (slot 11) and AcknowledgeFailure (slot 12).
extern "C" GUEST_FUNC(sub_820A5A70) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A5A70)
  ctx.r3.u64 = uint32_t(Slot(ctx)->failure);
}

extern "C" GUEST_FUNC(sub_820A5A88) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A5A88)
  Slot(ctx)->requests[SaveSlot::kFailureAcknowledged] = 1;
}

// SaveSlot::RequestSave (slot 15)
extern "C" GUEST_FUNC(sub_820A5500) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A5500)
  const SaveRequest request{ctx.r5.u32,
                            At<char>(ctx.r6.u32),
                            At<char>(ctx.r7.u32),
                            ctx.r8.u32,
                            ctx.r9.u32,
                            ctx.r10.u32,
                            At<SaveRequestStack>(ctx.r1.u32)->thumbnail_size};
  ctx.r3.u64 = RequestSlot(g, At<SaveDevices>(ctx.r3.u32), ctx.r4.u32, request,
                           SaveSlot::kSaveRequest);
}

// SaveSlot::RequestLoad (slot 16)
extern "C" GUEST_FUNC(sub_820A5608) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A5608)
  const SaveRequest request{ctx.r5.u32, At<char>(ctx.r6.u32), At<char>(ctx.r7.u32),
                            ctx.r8.u32, ctx.r9.u32,           0,
                            0};
  ctx.r3.u64 = RequestSlot(g, At<SaveDevices>(ctx.r3.u32), ctx.r4.u32, request,
                           SaveSlot::kLoadRequest);
}

// SaveSlot::RequestDelete (slot 17)
extern "C" GUEST_FUNC(sub_820A5708) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A5708)
  const SaveRequest request{ctx.r5.u32, At<char>(ctx.r6.u32), nullptr, 0, 0, 0, 0};
  ctx.r3.u64 = RequestSlot(g, At<SaveDevices>(ctx.r3.u32), ctx.r4.u32, request,
                           SaveSlot::kDeleteRequest);
}

// Slot state handlers: r3 the devices, r4 the slot.
#define SBX_SLOT_HANDLER(address, call)                       \
  extern "C" GUEST_FUNC(sub_##address) {                      \
    SBX_SAVE_INTERFACE_FALLBACK(sub_##address)                \
    [[maybe_unused]] SaveDevices* devices = At<SaveDevices>(ctx.r3.u32); \
    SaveSlot* slot = At<SaveSlot>(ctx.r4.u32);                \
    ctx.r3.u64 = call;                                        \
  }

SBX_SLOT_HANDLER(820A4A98, WaitForUser(slot))                  // state 0
SBX_SLOT_HANDLER(820A5AA0, WaitForDevice(g, devices, slot))    // state 1
SBX_SLOT_HANDLER(820A4AB8, Failed(slot))                       // state 2
SBX_SLOT_HANDLER(820A5B00, Ready(g, devices, slot))            // state 3
SBX_SLOT_HANDLER(820A5BE8, EnumerateStep(g, devices, slot))    // state 5
SBX_SLOT_HANDLER(820A5CB0, CheckStep(g, devices, slot))        // state 6
SBX_SLOT_HANDLER(820A6238, DeleteStep(g, devices, slot))       // state 9
SBX_SLOT_HANDLER(820A5E10, SaveStep(g, devices, slot))         // state 7
SBX_SLOT_HANDLER(820A6090, LoadStep(g, devices, slot))         // state 8

#undef SBX_SLOT_HANDLER

// Step waits: r4 the slot.
#define SBX_SLOT_WAIT(address, call)                \
  extern "C" GUEST_FUNC(sub_##address) {            \
    SBX_SAVE_INTERFACE_FALLBACK(sub_##address)      \
    SaveSlot* slot = At<SaveSlot>(ctx.r4.u32);      \
    ctx.r3.s64 = call;                              \
  }

SBX_SLOT_WAIT(820A4E28, WaitContent(g, slot->open_overlapped, -8))      // WaitCloseItem
SBX_SLOT_WAIT(820A54B0, WaitContent(g, slot->content_overlapped, -12))  // WaitDelete
SBX_SLOT_WAIT(820A53B0, WaitContent(g, slot->content_overlapped, -9))   // WaitThumbnail
SBX_SLOT_WAIT(820A5088, WaitFile(g, slot, -9, -10))                     // WaitWrite
SBX_SLOT_WAIT(820A5218, WaitFile(g, slot, -11, -11))                    // WaitRead
SBX_SLOT_WAIT(820A5290, WaitClose(g, slot))                             // WaitClose
SBX_SLOT_WAIT(820A4F88, StartFile(g, slot, true))                       // WriteFile
SBX_SLOT_WAIT(820A5118, StartFile(g, slot, false))                      // ReadFile
SBX_SLOT_WAIT(820A5330, SetThumbnail(g, slot))                          // SetThumbnail

// SaveSlot::Create: r3 the devices, r4 the slot, r5 the mode.
extern "C" GUEST_FUNC(sub_820A4E78) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A4E78)
  ctx.r3.s64 = CreateContent(g, At<SaveDevices>(ctx.r3.u32), At<SaveSlot>(ctx.r4.u32), ctx.r5.u32);
}

#undef SBX_SLOT_WAIT

// SaveDevices::OnEvent
extern "C" GUEST_FUNC(sub_820A4A28) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A4A28)
  SaveDevices* devices = At<SaveDevices>(ctx.r3.u32);
  RunLoop* run_loop = At<RunLoop>(ctx.r4.u32);
  if (At<RunLoopEvent>(ctx.r5.u32)->kind == RunLoopEvent::kShutDown) {
    g.CallVirtual(run_loop, RunLoop::kRemoveTickHandlerSlot, &devices->tick_key);
    g.CallVirtual(run_loop, RunLoop::kRemoveListenerSlot, &devices->listener_key);
  }
}

extern "C" GUEST_FUNC(sub_820A4788) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A4788)
  AllocBuffers(g, At<SaveSlot>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_820A6388) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A6388)
  const uint32_t devices = ctx.r3.u32;
  game::SaveDevicesConstruct(g, At<SaveDevices>(devices), At<game::SaveDevicesSetUp>(ctx.r4.u32),
                   ctx.r5.u32);
  ctx.r3.u64 = devices;
}

// SaveDevices' deleting destructor (vtable slot 0): r4 bit 0 frees.
extern "C" GUEST_FUNC(sub_820A6338) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A6338)
  SaveDevices* devices = At<SaveDevices>(ctx.r3.u32);
  const uint32_t flags = ctx.r4.u32;
  DestroyDevices(g, devices);
  if ((flags & 1) != 0) {
    game::memory::OperatorDelete(g, devices);  // operator delete
  }
  ctx.r3.u64 = guest::AddressOf(devices);
}

extern "C" GUEST_FUNC(sub_820A5908) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A5908)
  DestroyDevices(g, At<SaveDevices>(ctx.r3.u32));
}

// SlotArray::Reset: r3 the word holding the slots.
extern "C" GUEST_FUNC(sub_820A5810) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A5810)
  ResetSlotArray(g, *At<u32_be>(ctx.r3.u32));
}

// --- The save layer ---

// SaveSlots::Device and SaveSlots::Pending: r3 a player.
extern "C" GUEST_FUNC(sub_8228CE78) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_8228CE78)
  ctx.r3.u64 = game::PlayerSaveDevice(g, ctx.r3.u32);
}

// SaveSlots::Pending: the devices' answer for the player's slot.
uint32_t game::SaveSlotsPending(Guest& g, uint32_t player) {
  const uint32_t slot = PlayerSlot(g, player);
  return AskDevices(g, SaveDevices::kPendingSlot, slot);
}
extern "C" GUEST_FUNC(sub_8228CEB0) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_8228CEB0)
  ctx.r3.u64 = game::SaveSlotsPending(g, ctx.r3.u32);
}

// Users::Name (probably): r3 a player, r4 a buffer.
void game::PlayerProfileName(Guest& g, uint32_t player, uint32_t buffer) {
  const uint32_t controller = *guest::Element<u32_be>(kSaveController, player);
  sbx::online::UserGetName(g, controller, buffer, 16u);  // XUserGetName
}
extern "C" GUEST_FUNC(sub_8228CBB8) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_8228CBB8)
  game::PlayerProfileName(g, ctx.r3.u32, ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_8228D138) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_8228D138)
  ctx.r3.u64 = game::FindGameData(g, ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_8228D038) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_8228D038)
  ctx.r3.u64 = game::GameDataCheck(g, ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_8228D428) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_8228D428)
  ctx.r3.u64 = game::ReplaysCheckRoom(g, ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_8228D688) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_8228D688)
  ctx.r3.u64 = CountReplays(g, *At<u32_be>(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8228D4C8) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_8228D4C8)
  ctx.r3.u64 =
      ReadReplayEntry(g, ctx.r3.u32, At<ReplayRecord>(ctx.r4.u32), At<ReplayEntry>(ctx.r5.u32));
}

extern "C" GUEST_FUNC(sub_8228D228) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_8228D228)
  ctx.r3.u64 = SaveReplay(g, At<ReplayRecord>(ctx.r3.u32), ctx.r4.u32);
}

extern "C" GUEST_FUNC(sub_8228D760) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_8228D760)
  ctx.r3.u64 = game::ReplaysBuildList(g, ctx.r3.u32 != 0);
}

extern "C" GUEST_FUNC(sub_8228CC28) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_8228CC28)
  SortReplays(g, ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_8228D370) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_8228D370)
  ctx.r3.u64 = game::ReplaysLoad(g, ctx.r3.u32);
}

extern "C" GUEST_FUNC(sub_8228D918) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_8228D918)
  game::ReplaysSaveNew(g);
}

// Replays::SaveAs: r3 the number.
uint32_t game::ReplaysSaveAs(Guest& g, int32_t number) {
  At<ReplayRecord>(Buffers()->record)->number = number;
  return SaveReplay(g, At<ReplayRecord>(Buffers()->record), Buffers()->replay);
}
extern "C" GUEST_FUNC(sub_8228D988) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_8228D988)
  ctx.r3.u64 = game::ReplaysSaveAs(g, int32_t(ctx.r3.u32));
}

extern "C" GUEST_FUNC(sub_8228D9A8) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_8228D9A8)
  ctx.r3.u64 = game::ReplaysDelete(g, int32_t(ctx.r3.u32));
}

// Replays::SaveFlag (probably): r3 a record's index; passes its number as the save index.
uint32_t game::ReplaysSaveFlag(Guest& g, uint32_t index) {
  const int32_t number = Buffers()->Record(index)->number;
  const uint32_t slot = PlayerSlot(g, 0);
  return AskDevices(g, SaveDevices::kSaveFlagSlot, slot, number);
}
extern "C" GUEST_FUNC(sub_8228DA28) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_8228DA28)
  ctx.r3.u64 = game::ReplaysSaveFlag(g, ctx.r3.u32);
}

// SaveBuffers::Create, FreeReplayList and Destroy.
extern "C" GUEST_FUNC(sub_8228CA98) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_8228CA98)
  game::SaveBuffersCreate(g);
}

extern "C" GUEST_FUNC(sub_8228CBD0) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_8228CBD0)
  FreeReplayList(g);
}

extern "C" GUEST_FUNC(sub_8228CCE0) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_8228CCE0)
  game::DestroySaveBuffers(g);
}

extern "C" GUEST_FUNC(sub_82110928) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_82110928)
  game::PlayTimeAdd(At<PlayTime>(ctx.r3.u32), At<SaveStats>(ctx.r4.u32));
}

// SaveGame::Write (sub_8228CEE8): the display name is built in the original's
// 368-byte frame. Called from autosave's override (autosave.cpp).
void game::SaveInterfaceWrite(Guest& g) {
  struct WriteFrame {
    uint8_t linkage[80];
    LocalTime time;
    guest::u16_be name[128];  // UTF-16
  };
  guest::StackFrame frame(g.ctx, 368);
  WriteFrame* locals = At<WriteFrame>(frame.Local(0));
  LocalTime* time = &locals->time;
  guest::u16_be* name = locals->name;
  game::crt::FillMemory(guest::AddressOf(name), 0u, uint32_t(sizeof(locals->name)));  // memset
  game::PlayTimeUpdate(game::SaveDataOf(0));  // GameData::Get
  game::xapi::LocalTimeNow(g, time);  // Local time.
  game::FormatWideText(g, guest::AddressOf(name), kSaveNameFormat,
                       {kSaveNameText, uint32_t(time->year), uint32_t(time->month), uint32_t(time->day),
                        uint32_t(time->hour), uint32_t(time->minute)});  // swprintf
  const uint32_t save = guest::AddressOf(game::SaveDataOf(0));  // GameData::Get
  const uint32_t slot = uint32_t(SlotOfController(g, *At<u32_be>(kSaveController)));
  RequestSave(g, slot, name, At<char>(kGameDataFileName), At<char>(kSavePath), save, kSaveBytes,
              0, 0);
}

// The save layer's per-player calls, each on the player's save slot. Called
// from autosave's traces (autosave.cpp), which log their results.

// SaveGame::Finish (sub_8228CD98): asks the player's slot to pick its device
// again (SaveInterface::RequestDevice).
uint32_t PlayerRequestDevice(Guest& g, uint32_t player) {
  const uint32_t slot = PlayerSlot(g, player);
  return AskDevices(g, SaveDevices::kRequestDeviceSlot, slot);
}

// SaveGame::Read (sub_8228CFA8): clears the game data buffer and asks the
// player's slot to load the save into it.
uint32_t ReadGameData(Guest& g, uint32_t player) {
  const uint32_t slot = PlayerSlot(g, player);
  game::crt::FillMemory(uint32_t(Buffers()->game_data), 0u, kSaveBytes);  // memset
  return AskDevices(g, SaveDevices::kRequestLoadSlot, slot, kBlankDisplayName, kGameDataFileName,
                    kSavePath, uint32_t(Buffers()->game_data), kSaveBytes);
}

#define SBX_SAVE_GAME_CALL(name, address, call) \
  uint32_t game::SaveInterface##name(Guest& g, uint32_t player) { return call; }

SBX_SAVE_GAME_CALL(Finish, 8228CD98, PlayerRequestDevice(g, player))
SBX_SAVE_GAME_CALL(DeviceState, 8228CDD0, SlotState(g, PlayerSlot(g, player)))
SBX_SAVE_GAME_CALL(Status, 8228CE08, SlotFailure(g, PlayerSlot(g, player)))
SBX_SAVE_GAME_CALL(Pump, 8228CE40, AcknowledgeFailure(g, PlayerSlot(g, player)))
SBX_SAVE_GAME_CALL(Read, 8228CFA8, ReadGameData(g, player))

#undef SBX_SAVE_GAME_CALL

// The slot's device selector, enumeration, item check and delete: r3 the
// devices, r4 the slot (r5 the save for OpenItem). Each returns its status.
extern "C" GUEST_FUNC(sub_820A4B80) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A4B80)
  ctx.r3.u64 = uint64_t(int64_t(ShowDeviceSelector(g, At<SaveDevices>(ctx.r3.u32), At<SaveSlot>(ctx.r4.u32))));
}

extern "C" GUEST_FUNC(sub_820A4AE0) {  // State 4's handler
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A4AE0)
  ctx.r3.u64 = WaitDeviceSelector(g, At<SaveSlot>(ctx.r4.u32));
}

extern "C" GUEST_FUNC(sub_820A4BF0) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A4BF0)
  ctx.r3.u64 = uint64_t(int64_t(EnumerateSaves(g, At<SaveDevices>(ctx.r3.u32), At<SaveSlot>(ctx.r4.u32))));
}

extern "C" GUEST_FUNC(sub_820A4CA8) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A4CA8)
  ctx.r3.u64 = uint64_t(int64_t(WaitEnumerate(g, At<SaveSlot>(ctx.r4.u32))));
}

extern "C" GUEST_FUNC(sub_820A4D38) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A4D38)
  ctx.r3.u64 = uint64_t(int64_t(
      OpenItem(g, At<SaveDevices>(ctx.r3.u32), At<SaveSlot>(ctx.r4.u32), ctx.r5.u32)));
}

extern "C" GUEST_FUNC(sub_820A4DB8) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A4DB8)
  ctx.r3.u64 = uint64_t(int64_t(WaitOpenItem(g, At<SaveDevices>(ctx.r3.u32), At<SaveSlot>(ctx.r4.u32))));
}

extern "C" GUEST_FUNC(sub_820A5400) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A5400)
  ctx.r3.u64 = uint64_t(int64_t(DeleteSave(g, At<SaveSlot>(ctx.r4.u32))));
}

// The r4th slot's save creator check (Xbox Live/XAM: XContentGetCreator):
// r5 the content data; the result words on the frame (+80, +88).
extern "C" GUEST_FUNC(sub_820A57C8) {
  SBX_SAVE_INTERFACE_FALLBACK(sub_820A57C8)
  SaveDevices* devices = At<SaveDevices>(ctx.r3.u32);
  const uint32_t index = ctx.r4.u32;
  const uint32_t content = ctx.r5.u32;
  guest::StackFrame frame(g.ctx, 112);
  ctx.r3.u64 = game::files::GetContentCreator(g, uint32_t(devices->Slot(index)->user),
                                              At<ContentData>(content), At<u32_be>(frame.Local(80)),
                                              At<guest::be<uint64_t>>(frame.Local(88)), nullptr);
}
