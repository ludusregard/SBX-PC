// SBX's own file service (--native_files): the game's file calls and its saves
// (the content packages) over host files, without the SDK's virtual file
// system or content manager. See files.cpp and content_packages.cpp.

#pragma once

#include "game/guest_types.h"
#include "game/system_library.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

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

// The system side, in files_system.cpp: what stays the SDK's (threads).

// The calling thread's handle.
uint32_t CurrentThreadHandle();
// Queues a call of guest `routine(context, argument1, argument2)` to the
// calling thread, run at its next alertable wait.
void QueueThreadCall(uint32_t routine, uint32_t context, uint32_t argument1, uint32_t argument2);
// The SDK's user data folder (where its content manager kept the saves).
std::filesystem::path SystemContentRoot();

}  // namespace game::files
