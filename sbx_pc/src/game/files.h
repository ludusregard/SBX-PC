// SBX's own file service: the game's file calls and its saves
// (the content packages) over host files, without the SDK's virtual file
// system or content manager. See files.cpp and content_packages.cpp.

#pragma once

#include "game/guest_types.h"
#include "game/system_library.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace game {
struct ContentData;  // save_interface.h
}  // namespace game

namespace game::files {

using guest::u32_be;

// The overlapped record of the file calls (20 bytes).
struct FileOverlapped {
  u32_be status;  // 259 while pending.
  u32_be bytes;
  u32_be offset_low;
  u32_be offset_high;
  u32_be event;  // 0 for none.
};
GUEST_SIZE(FileOverlapped, 20);

// The overlapped record of the system's calls (system_library.h).
using SystemOverlapped = game::OverlappedRecord;

// Error codes the calls return or leave as the thread's last error.
enum Error : uint32_t {
  kErrorNone = 0,
  kErrorFileNotFound = 2,
  kErrorPathNotFound = 3,
  kErrorAccessDenied = 5,
  kErrorInvalidHandle = 6,
  kErrorNoMoreFiles = 18,
  kErrorHandleEof = 38,
  kErrorFileExists = 80,
  kErrorInvalidParameter = 87,
  kErrorDiskFull = 112,
  kErrorNegativeSeek = 131,
  kErrorAlreadyExists = 183,
  kErrorIoPending = 997,
  kErrorDeviceNotConnected = 1167,
  kErrorFunctionFailed = 1627,
};

// Whether new files, packages and enumerations are SBX's (the flag). Handles
// and packages already SBX's stay SBX's with it off.
bool On();

// Something the game holds a handle to.
struct HandleObject {
  virtual ~HandleObject() = default;
};

// A new handle for `object`: nonzero, never -1, and never one of the system's.
uint32_t AddHandle(std::shared_ptr<HandleObject> object);
// nullptr when `handle` isn't SBX's (or isn't a T).
std::shared_ptr<HandleObject> FindHandle(uint32_t handle);
template <typename T>
std::shared_ptr<T> Find(uint32_t handle) {
  return std::dynamic_pointer_cast<T>(FindHandle(handle));
}
// False when `handle` isn't SBX's.
bool CloseHandle(uint32_t handle);

// The system file calls SBX serves (files.cpp). CloseHandle (sub_82292860):
// SBX's files and notification listeners, else the system's; 1 when closed.
// WriteFile, ReadFile, GetFileSizeEx and SetFilePointer (sub_82293798,
// sub_82293A10, sub_82294D00, sub_8259FAA8) only take SBX's files.
uint32_t CloseAnyHandle(guest::Guest& g, uint32_t handle);
// CreateFile (sub_82292F48), from hooks/create_file.cpp's wrapper: `path` a
// guest string; the handle, or -1. A path outside SBX's file service ends the
// game (no system CreateFile is left).
uint32_t CreateGameFile(guest::Guest& g, uint32_t path, uint32_t access, uint32_t disposition,
                        uint32_t flags);
// XEnumerate (sub_82293778; content_packages.cpp), from online/stats.cpp's
// wrapper: SBX's save enumerations, the rest to the system's.
uint32_t Enumerate(guest::Guest& g, uint32_t handle, uint32_t buffer, uint32_t size,
                   uint32_t items_out, uint32_t overlapped);
uint32_t WriteFile(guest::Guest& g, uint32_t handle, uint32_t buffer, uint32_t length,
                   guest::u32_be* bytes, FileOverlapped* overlapped);
uint32_t ReadFile(guest::Guest& g, uint32_t handle, uint32_t buffer, uint32_t length,
                  guest::u32_be* bytes, FileOverlapped* overlapped);
uint32_t GetFileSizeEx(guest::Guest& g, uint32_t handle, uint32_t size_out);
uint32_t SetFilePointer(guest::Guest& g, uint32_t handle, uint32_t distance,
                        guest::u32_be* distance_high, uint32_t from);

// A content package's root name ("TXR360") is a device for the file calls
// while the package is open. Mounting fails when the name is in use.
bool MountRoot(const std::string& name, const std::filesystem::path& folder);
// Closes the files opened under it. False when it isn't mounted.
bool UnmountRoot(const std::string& name);
// The mounted package folder, or empty.
std::filesystem::path RootFolder(const std::string& name);

// The thread's last error (SetLastError, sub_822949F8).
void SetLastError(guest::Guest& g, uint32_t error);

// Finishes a system call's overlapped record as the system does: result,
// extended error and length, the event set, the completion routine queued.
void CompleteSystemCall(guest::Guest& g, SystemOverlapped* overlapped, uint32_t result,
                        uint32_t extended_error, uint32_t length);

// Folders: the game data root ("game:", "d:") and the content root (the saves).
// Taken from the app when not set.
void SetRoots(const std::filesystem::path& data_root, const std::filesystem::path& content_root);
std::filesystem::path DataRoot();
std::filesystem::path ContentRoot();

// `relative` (backslashes) under `folder`, each part matched without regard to
// case; the last part keeps its own name when it isn't there. Empty when a
// folder on the way isn't there.
std::filesystem::path ResolveUnder(const std::filesystem::path& folder, const std::string& relative);

// A storage device's description (XContentGetDeviceData's record).
struct StorageDeviceData {
  u32_be device_id;
  u32_be device_type;  // 1 hard drive, 2 memory unit (and USB), 4 disc.
  guest::be<uint64_t> total_bytes;
  guest::be<uint64_t> free_bytes;
  guest::u16_be name[28];
};
GUEST_OFFSET(StorageDeviceData, free_bytes, 16);
GUEST_SIZE(StorageDeviceData, 80);

// The content package calls (content_packages.cpp), as the system's: 997
// (pending) with an overlapped record, already finished. The devices are the
// storage back-end's (system/storage/storage_devices.h).
// XShowDeviceSelectorUI: the back-end's choice, at once; 1223 when cancelled.
uint32_t ShowDeviceSelectorUi(guest::Guest& g, uint32_t user, uint32_t content_type, uint32_t flags,
                              uint64_t bytes_wanted, u32_be* device, SystemOverlapped* overlapped);
// XContentCreate: `root` the device name it opens as.
uint32_t CreateContent(guest::Guest& g, uint32_t user, const char* root, const ContentData* record,
                       uint32_t how, u32_be* disposition, u32_be* license,
                       SystemOverlapped* overlapped);
// XContentDelete
uint32_t DeleteContent(guest::Guest& g, uint32_t user, const ContentData* record,
                       SystemOverlapped* overlapped);
// XContentClose
uint32_t CloseContent(guest::Guest& g, const char* root, SystemOverlapped* overlapped);
// XContentSetThumbnail
uint32_t SetContentThumbnail(guest::Guest& g, uint32_t user, const ContentData* record,
                             uint32_t image, uint32_t size, SystemOverlapped* overlapped);
// XContentGetCreator
uint32_t GetContentCreator(guest::Guest& g, uint32_t user, const ContentData* record,
                           u32_be* is_creator, guest::be<uint64_t>* creator,
                           SystemOverlapped* overlapped);
// XContentCreateEnumerator
uint32_t CreateContentEnumerator(uint32_t user, uint32_t device, uint32_t content_type,
                                 uint32_t flags, uint32_t per_call, u32_be* size, u32_be* handle);
// XContentGetDeviceData
uint32_t GetContentDeviceData(uint32_t device, StorageDeviceData* out);

// The system side, in files_system.cpp: what stays the SDK's (threads).

// The calling thread's handle.
uint32_t CurrentThreadHandle();
// Queues a call of guest `routine(context, argument1, argument2)` to the
// calling thread, run at its next alertable wait.
void QueueThreadCall(uint32_t routine, uint32_t context, uint32_t argument1, uint32_t argument2);
// The SDK's user data folder (where its content manager kept the saves).
std::filesystem::path SystemContentRoot();

}  // namespace game::files
