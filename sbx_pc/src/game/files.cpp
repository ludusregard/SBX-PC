// SBX's own file service: the game's file calls over host
// files. "game:\" and "d:\" are the game data root (read-only), an open
// content package's root name ("TXR360:\") its folder (content_packages.cpp).
// Handles are SBX's own; a handle or path that isn't SBX's (the debug
// console's, "cache:", the system's objects) goes to the recompiled call.
//
// Overlapped reads and writes finish before the call returns: the record is
// filled and its event set, so the callers' polls find them done.

#include "game/files.h"

#include "base/launch.h"
#include "base/text.h"
#include "game/threads.h"
#include "base/settings.h"
#include "hooks/patch_loader.h"
#include "system/notifications.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <system_error>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#endif

namespace game::files {

using guest::At;
using guest::Guest;

bool On() { return true; }

namespace {

// The handle table. Values step by 4 from kFirstHandle and aren't reused until
// they wrap, so a stale handle the game closes late doesn't hit a new file.
constexpr uint32_t kFirstHandle = 0xF5000000;
constexpr uint32_t kHandleSpan = 0x00FFFFFC;

struct Table {
  std::mutex lock;
  std::map<uint32_t, std::shared_ptr<HandleObject>> objects;
  uint32_t next = 0;
  std::map<std::string, std::filesystem::path> roots;  // Upper-case root name: folder.
  std::filesystem::path data_root, content_root;
  bool roots_set = false;
};

Table& Handles() {
  static Table& table = *new Table;  // Never destroyed: threads may close late.
  return table;
}

using base::Upper;

}  // namespace

uint32_t AddHandle(std::shared_ptr<HandleObject> object) {
  Table& table = Handles();
  std::lock_guard hold(table.lock);
  uint32_t handle;
  do {
    table.next = (table.next + 4) % kHandleSpan;
    handle = kFirstHandle + table.next;
  } while (table.next == 0 || table.objects.count(handle) != 0);
  table.objects[handle] = std::move(object);
  return handle;
}

std::shared_ptr<HandleObject> FindHandle(uint32_t handle) {
  if ((handle & 0xFF000000) != kFirstHandle) {
    return nullptr;
  }
  Table& table = Handles();
  std::lock_guard hold(table.lock);
  const auto it = table.objects.find(handle);
  return it != table.objects.end() ? it->second : nullptr;
}

bool CloseHandle(uint32_t handle) {
  std::shared_ptr<HandleObject> object;
  {
    Table& table = Handles();
    std::lock_guard hold(table.lock);
    const auto it = table.objects.find(handle);
    if (it == table.objects.end()) {
      return false;
    }
    object = std::move(it->second);
    table.objects.erase(it);
  }
  return true;  // Destroyed (and its file closed) here, outside the lock.
}

void SetRoots(const std::filesystem::path& data_root, const std::filesystem::path& content_root) {
  Table& table = Handles();
  std::lock_guard hold(table.lock);
  table.data_root = data_root;
  table.content_root = content_root;
  table.roots_set = true;
}

std::filesystem::path DataRoot() {
  Table& table = Handles();
  {
    std::lock_guard hold(table.lock);
    if (table.roots_set) {
      return table.data_root;
    }
  }
  return patch_loader::GameDataRoot();
}

std::filesystem::path ContentRoot() {
  Table& table = Handles();
  {
    std::lock_guard hold(table.lock);
    if (table.roots_set) {
      return table.content_root;
    }
  }
  return SystemContentRoot();
}

bool MountRoot(const std::string& name, const std::filesystem::path& folder) {
  Table& table = Handles();
  std::lock_guard hold(table.lock);
  return table.roots.emplace(Upper(name), folder).second;
}

std::filesystem::path RootFolder(const std::string& name) {
  Table& table = Handles();
  std::lock_guard hold(table.lock);
  const auto it = table.roots.find(Upper(name));
  return it != table.roots.end() ? it->second : std::filesystem::path{};
}

void SetLastError(Guest& g, uint32_t error) { threads::SetLastError(g, error); }

void CompleteSystemCall(Guest& g, SystemOverlapped* overlapped, uint32_t result,
                        uint32_t extended_error, uint32_t length) {
  overlapped->thread = CurrentThreadHandle();
  overlapped->result = result;
  overlapped->extended_error = extended_error;
  overlapped->length = length;
  if (overlapped->event != 0) {
    threads::SetEvent(g, uint32_t(overlapped->event));  // SetEvent
  }
  if (overlapped->completion_routine != 0) {
    QueueThreadCall(overlapped->completion_routine, result, length, guest::AddressOf(overlapped));
  }
}

std::filesystem::path ResolveUnder(const std::filesystem::path& folder,
                                   const std::string& relative) {
  std::vector<std::string> parts;
  size_t start = 0;
  while (start <= relative.size()) {
    size_t end = relative.find_first_of("\\/", start);
    if (end == std::string::npos) {
      end = relative.size();
    }
    std::string part = relative.substr(start, end - start);
    if (!part.empty() && part != ".") {
      parts.push_back(std::move(part));
    }
    start = end + 1;
  }
  std::filesystem::path path = folder;
  for (size_t i = 0; i < parts.size(); i++) {
    const std::string& part = parts[i];
    if (part == "..") {
      return {};
    }
    std::error_code error;
    if (std::filesystem::exists(path / part, error)) {
      path /= part;
      continue;
    }
    std::filesystem::path found;
    const std::string wanted = Upper(part);
    std::filesystem::directory_iterator it(path, error), stop;
    for (; !error && it != stop; it.increment(error)) {
      if (Upper(it->path().filename().string()) == wanted) {
        found = it->path();
        break;
      }
    }
    if (!found.empty()) {
      path = found;
    } else if (i + 1 == parts.size()) {
      path /= part;  // A file to be made.
    } else {
      return {};
    }
  }
  return path;
}

}  // namespace game::files

namespace {

using game::files::FileOverlapped;
using guest::At;
using guest::Guest;
using guest::u32_be;
namespace files = game::files;

// The statuses the file calls see, and the errors they become.
enum Status : uint32_t {
  kSuccess = 0,
  kPending = 0x103,
  kNoSuchFile = 0xC000000F,
  kEndOfFile = 0xC0000011,
  kAccessDenied = 0xC0000022,
  kNameNotFound = 0xC0000034,
  kNameCollision = 0xC0000035,
  kDiskFull = 0xC000007F,
  kIsADirectory = 0xC00000BA,
};

bool IsError(uint32_t status) { return (status & 0xC0000000) == 0xC0000000; }

uint32_t ErrorFor(uint32_t status) {
  switch (status) {
    case kSuccess:
      return files::kErrorNone;
    case kPending:
      return files::kErrorIoPending;
    case kNoSuchFile:
    case kNameNotFound:
      return files::kErrorFileNotFound;
    case kEndOfFile:
      return files::kErrorHandleEof;
    case kAccessDenied:
      return files::kErrorAccessDenied;
    case kNameCollision:
      return files::kErrorAlreadyExists;
    case kDiskFull:
      return files::kErrorDiskFull;
    default:
      return files::kErrorAccessDenied;
  }
}

// What an open did.
enum OpenInfo : uint32_t {
  kOpened = 1,
  kCreated = 2,
  kOverwritten = 3,
};

// How an open treats a file that is or isn't there.
enum Disposition : uint32_t {
  kOpenOnly = 1,         // Fails when missing.
  kCreateOnly = 2,       // Fails when there.
  kOpenOrCreate = 3,
  kOverwriteOnly = 4,    // Emptied; fails when missing.
  kOverwriteOrCreate = 5,
};

// The open calls' access bits.
constexpr uint32_t kGenericRead = 0x80000000;
constexpr uint32_t kGenericWrite = 0x40000000;
constexpr uint32_t kGenericAll = 0x10000000;
constexpr uint32_t kReadData = 0x1;
constexpr uint32_t kWriteData = 0x2;
constexpr uint32_t kAppendData = 0x4;
constexpr uint32_t kBackupSemantics = 0x02000000;  // CreateFile's flag: directories may open.

constexpr uint32_t kInvalidHandle = 0xFFFFFFFF;
constexpr uint32_t kInvalidAttributes = 0xFFFFFFFF;
constexpr uint32_t kInvalidPosition = 0xFFFFFFFF;  // SetFilePointer's failure (or a low word).

// File attributes as the game reads them.
constexpr uint32_t kAttributeReadOnly = 0x01;
constexpr uint32_t kAttributeDirectory = 0x10;
constexpr uint32_t kAttributeNormal = 0x80;

// ReadFileEx's completion goes through this guest routine (as the system's
// read calls it): it calls the caller's routine with (error, bytes, overlapped).
constexpr uint32_t kReadCompletion = 0x82292E28;

// An open host file.
struct HostFile : files::HandleObject {
  std::mutex lock;
  std::fstream stream;
  std::filesystem::path path;
  std::string root;  // The package's root name, empty for the data root.
  bool can_read = false;
  bool can_write = false;
  uint64_t position = 0;

  uint64_t Size() {
    stream.clear();
    stream.seekg(0, std::ios::end);
    const std::streamoff end = stream.tellg();
    return end > 0 ? uint64_t(end) : 0;
  }
};

// A guest path's device and the host path it names.
struct HostPath {
  bool ours = false;  // False: a device SBX doesn't serve.
  bool read_only = false;
  std::string root;  // The package root name, if any.
  std::filesystem::path path;  // Empty: a folder on the way isn't there.
};

HostPath Resolve(const char* text) {
  HostPath out;
  const char* colon = std::strchr(text, ':');
  if (colon == nullptr || colon == text || (colon[1] != '\\' && colon[1] != 0)) {
    return out;
  }
  std::string device(text, colon);
  for (char& c : device) {
    c = char(std::toupper(static_cast<unsigned char>(c)));
  }
  std::filesystem::path folder;
  if (device == "GAME" || device == "D") {
    folder = files::DataRoot();
    out.read_only = true;
    // PATCH_DATA and ADDON_DATA may be content layers outside the assets.
    std::string first = colon[1] == 0 ? std::string() : std::string(colon + 2);
    first = first.substr(0, first.find('\\'));
    for (char& c : first) {
      c = char(std::toupper(static_cast<unsigned char>(c)));
    }
    if (first == "PATCH_DATA" || first == "ADDON_DATA") {
      folder = sbx::launch::LayerParent(folder, first);
    }
  } else {
    folder = files::RootFolder(device);
    out.root = device;
  }
  if (folder.empty()) {
    return out;
  }
  out.ours = true;
  out.path = files::ResolveUnder(folder, colon[1] == 0 ? std::string() : std::string(colon + 2));
  return out;
}

struct OpenResult {
  uint32_t status = kSuccess;
  uint32_t info = 0;
  uint32_t handle = kInvalidHandle;
};

OpenResult Open(const HostPath& where, uint32_t access, uint32_t disposition) {
  OpenResult result;
  if (where.path.empty()) {
    result.status = kNoSuchFile;
    return result;
  }
  std::error_code error;
  const bool exists = std::filesystem::is_regular_file(where.path, error);
  const bool wants_write = (access & (kGenericWrite | kGenericAll | kWriteData | kAppendData)) != 0;
  const bool needs_file = disposition == kOpenOnly || disposition == kOverwriteOnly;
  if (!exists && needs_file) {
    result.status = kNoSuchFile;
    return result;
  }
  // The data root takes no writes, new files or overwrites.
  if (where.read_only && (wants_write || !exists || disposition == kOverwriteOnly ||
                          disposition == kOverwriteOrCreate)) {
    result.status = kAccessDenied;
    return result;
  }

  switch (disposition) {
    case kOpenOnly:
      result.info = kOpened;
      break;
    case kCreateOnly:
      if (exists) {
        result.status = kNameCollision;
        return result;
      }
      result.info = kCreated;
      break;
    case kOpenOrCreate:
      result.info = exists ? kOpened : kCreated;
      break;
    case kOverwriteOnly:
      result.info = kOverwritten;
      break;
    default:  // kOverwriteOrCreate
      result.info = exists ? kOverwritten : kCreated;
      break;
  }
  const bool truncate = result.info != kOpened;  // Also makes a new file.

  auto file = std::make_shared<HostFile>();
  file->path = where.path;
  file->root = where.root;
  file->can_read = (access & (kGenericRead | kGenericAll | kReadData)) != 0;
  file->can_write = wants_write;
  std::ios::openmode mode = std::ios::binary | std::ios::in;
  if (!where.read_only) {
    mode |= std::ios::out;
    if (truncate) {
      mode |= std::ios::trunc;
    }
  }
  file->stream.open(where.path, mode);
  if (!file->stream.is_open()) {
    result.status = kAccessDenied;
    return result;
  }
  result.handle = files::AddHandle(std::move(file));
  return result;
}

// CreateFile (sub_82292F48): (path, access, share, security, how, flags,
// template). The handle, or -1. The last error: 0, or 183 when CREATE_ALWAYS
// overwrote or OPEN_ALWAYS opened a file that was there.
uint32_t CreateFile(Guest& g, const char* text, const HostPath& where, uint32_t access,
                    uint32_t how, uint32_t flags) {
  // CreateFile's own dispositions to the open's.
  uint32_t disposition;
  switch (how) {
    case 1:  // CREATE_NEW
      disposition = kCreateOnly;
      break;
    case 2:  // CREATE_ALWAYS
      disposition = kOverwriteOrCreate;
      break;
    case 3:  // OPEN_EXISTING
      disposition = kOpenOnly;
      break;
    case 4:  // OPEN_ALWAYS
      disposition = kOpenOrCreate;
      break;
    case 5:  // TRUNCATE_EXISTING: needs write access.
      if ((access & kGenericWrite) != 0) {
        disposition = kOverwriteOnly;
        break;
      }
      [[fallthrough]];
    default:
      files::SetLastError(g, files::kErrorInvalidParameter);
      return kInvalidHandle;
  }
  const size_t length = std::strlen(text);
  const bool trailing_slash = length > 1 && text[length - 1] == '\\';

  OpenResult result;
  std::error_code error;
  if (!where.path.empty() && std::filesystem::is_directory(where.path, error) &&
      (flags & kBackupSemantics) == 0) {
    result.status = kIsADirectory;
  } else {
    result = Open(where, access, disposition);
  }
  if (IsError(result.status)) {
    uint32_t last_error = ErrorFor(result.status);
    if (result.status == kNameCollision) {
      last_error = files::kErrorFileExists;
    } else if (result.status == kIsADirectory) {
      last_error = trailing_slash ? files::kErrorPathNotFound : files::kErrorAccessDenied;
    }
    files::SetLastError(g, last_error);
    return kInvalidHandle;
  }
  const bool was_there = (how == 2 && result.info == kOverwritten) ||
                         (how == 4 && result.info == kOpened);
  files::SetLastError(g, was_there ? files::kErrorAlreadyExists : files::kErrorNone);
  return result.handle;
}

struct Transfer {
  uint32_t status = kSuccess;
  uint32_t bytes = 0;
};

// Reads at `offset`, or at the file's position when there's none. Reading
// at or past the end gives kEndOfFile.
Transfer ReadAt(HostFile& file, uint32_t buffer, uint32_t length, const uint64_t* offset) {
  Transfer out;
  if (!file.can_read) {
    out.status = kAccessDenied;
    return out;
  }
  std::lock_guard hold(file.lock);
  const uint64_t at = offset != nullptr ? *offset : file.position;
  const uint64_t size = file.Size();
  if (length != 0 && at >= size) {
    out.status = kEndOfFile;
    return out;
  }
  const uint32_t count = uint32_t(std::min<uint64_t>(length, size - std::min(at, size)));
  if (count != 0) {
    file.stream.clear();
    file.stream.seekg(std::streamoff(at));
    file.stream.read(reinterpret_cast<char*>(At<uint8_t>(buffer)), std::streamsize(count));
    out.bytes = uint32_t(std::max<std::streamsize>(file.stream.gcount(), 0));
  }
  file.position = at + out.bytes;
  return out;
}

Transfer WriteAt(HostFile& file, uint32_t buffer, uint32_t length, const uint64_t* offset) {
  Transfer out;
  if (!file.can_write) {
    out.status = kAccessDenied;
    return out;
  }
  std::lock_guard hold(file.lock);
  const uint64_t at = offset != nullptr ? *offset : file.position;
  if (length != 0) {
    file.stream.clear();
    file.stream.seekp(std::streamoff(at));
    file.stream.write(reinterpret_cast<const char*>(At<uint8_t>(buffer)), std::streamsize(length));
    if (!file.stream) {
      out.status = kDiskFull;
      return out;
    }
  }
  out.bytes = length;
  file.position = at + length;
  return out;
}

uint64_t OverlappedOffset(const FileOverlapped* overlapped) {
  return uint64_t(uint32_t(overlapped->offset_high)) << 32 | uint32_t(overlapped->offset_low);
}

// An overlapped transfer's end: the record's status and count, and its event
// set when it went through.
void FinishOverlapped(Guest& g, FileOverlapped* overlapped, const Transfer& done) {
  overlapped->status = done.status;
  overlapped->bytes = IsError(done.status) ? 0 : done.bytes;
  if (!IsError(done.status) && overlapped->event != 0) {
    game::threads::SetEvent(g, uint32_t(overlapped->event));  // SetEvent
  }
}

// ReadFile (sub_82293A10): (file, buffer, length, bytes*, overlapped). 1 when
// it read; at the end a plain read is 1 with 0 bytes, an overlapped one 0 with
// the last error 38.
uint32_t HostReadFile(Guest& g, HostFile& file, uint32_t buffer, uint32_t length, u32_be* bytes,
                  FileOverlapped* overlapped) {
  if (bytes != nullptr) {
    *bytes = 0;
  }
  if (overlapped != nullptr) {
    overlapped->status = kPending;
    const uint64_t offset = OverlappedOffset(overlapped);
    const Transfer done = ReadAt(file, buffer, length, &offset);
    FinishOverlapped(g, overlapped, done);
    if (!IsError(done.status)) {
      if (bytes != nullptr) {
        *bytes = uint32_t(overlapped->bytes);
      }
      return 1;
    }
    if (done.status == kEndOfFile && bytes != nullptr) {
      *bytes = 0;
    }
    files::SetLastError(g, ErrorFor(done.status));
    return 0;
  }
  const Transfer done = ReadAt(file, buffer, length, nullptr);
  if (!IsError(done.status) || done.status == kEndOfFile) {
    if (bytes != nullptr) {
      *bytes = done.bytes;
    }
    return 1;
  }
  files::SetLastError(g, ErrorFor(done.status));
  return 0;
}

// WriteFile (sub_82293798): (file, buffer, length, bytes*, overlapped).
uint32_t HostWriteFile(Guest& g, HostFile& file, uint32_t buffer, uint32_t length, u32_be* bytes,
                   FileOverlapped* overlapped) {
  if (bytes != nullptr) {
    *bytes = 0;
  }
  if (overlapped != nullptr) {
    overlapped->status = kPending;
    const uint64_t offset = OverlappedOffset(overlapped);
    const Transfer done = WriteAt(file, buffer, length, &offset);
    FinishOverlapped(g, overlapped, done);
    if (IsError(done.status)) {
      files::SetLastError(g, ErrorFor(done.status));
      return 0;
    }
    if (bytes != nullptr) {
      *bytes = uint32_t(overlapped->bytes);
    }
    return 1;
  }
  const Transfer done = WriteAt(file, buffer, length, nullptr);
  if (IsError(done.status)) {
    files::SetLastError(g, ErrorFor(done.status));
    return 0;
  }
  if (bytes != nullptr) {
    *bytes = done.bytes;
  }
  return 1;
}

// ReadFileEx (sub_82292E90): (file, buffer, length, overlapped, routine). The
// routine runs at the thread's next alertable wait. 1 when the read started.
uint32_t ReadFileEx(Guest& g, HostFile& file, uint32_t buffer, uint32_t length,
                    FileOverlapped* overlapped, uint32_t routine) {
  const uint64_t offset = OverlappedOffset(overlapped);
  const Transfer done = ReadAt(file, buffer, length, &offset);
  overlapped->status = done.status;
  overlapped->bytes = IsError(done.status) ? 0 : done.bytes;
  if (IsError(done.status)) {
    files::SetLastError(g, ErrorFor(done.status));
    return 0;
  }
  if (routine != 0) {
    files::QueueThreadCall(kReadCompletion, routine, guest::AddressOf(overlapped), 0);
  }
  return 1;
}

// SetFilePointer (sub_8259FAA8): (file, distance, distance_high*, from). The
// new position's low word, or -1 (the last error says whether it failed).
uint32_t HostSetFilePointer(Guest& g, HostFile& file, uint32_t distance, u32_be* distance_high,
                        uint32_t from) {
  int64_t move = distance_high != nullptr
                     ? int64_t(uint64_t(uint32_t(*distance_high)) << 32 | distance)
                     : int64_t(int32_t(distance));
  std::lock_guard hold(file.lock);
  int64_t base = 0;
  if (from == 2) {  // FILE_END
    base = int64_t(file.Size());
  } else if (from != 0) {  // FILE_CURRENT (and anything past FILE_END)
    base = int64_t(file.position);
  }
  const int64_t target = base + move;
  if (target < 0) {
    files::SetLastError(g, files::kErrorNegativeSeek);
    return kInvalidPosition;
  }
  if (distance_high == nullptr && (uint64_t(target) >> 32 & 0x7FFFFFFF) != 0) {
    files::SetLastError(g, files::kErrorInvalidParameter);
    return kInvalidPosition;
  }
  file.position = uint64_t(target);
  if (distance_high != nullptr) {
    *distance_high = uint32_t(uint64_t(target) >> 32);
  }
  const uint32_t low = uint32_t(target);
  if (low == kInvalidPosition) {
    files::SetLastError(g, files::kErrorNone);
  }
  return low;
}

// Windows file times (100 ns steps from 1601).
struct FileTimes {
  uint64_t created = 0, accessed = 0, written = 0;
};

FileTimes TimesOf(const std::filesystem::path& path) {
  FileTimes times;
#ifdef _WIN32
  WIN32_FILE_ATTRIBUTE_DATA data;
  if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) {
    auto join = [](const FILETIME& t) {
      return uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime;
    };
    times.created = join(data.ftCreationTime);
    times.accessed = join(data.ftLastAccessTime);
    times.written = join(data.ftLastWriteTime);
  }
#else
  struct stat info;
  if (stat(path.c_str(), &info) == 0) {
    constexpr uint64_t kFrom1601 = 116444736000000000ull;
    auto convert = [](const timespec& t) {
      return uint64_t(t.tv_sec) * 10000000ull + uint64_t(t.tv_nsec) / 100 + kFrom1601;
    };
    times.created = convert(info.st_ctim);
    times.accessed = convert(info.st_atim);
    times.written = convert(info.st_mtim);
  }
#endif
  return times;
}

void Store64(uint32_t address, uint64_t value) {
  if (address != 0) {
    *At<guest::be<uint64_t>>(address) = value;
  }
}

// GetFileAttributes (sub_8259F690): the attributes, or -1 when it isn't there.
uint32_t GetFileAttributes(Guest& g, const HostPath& where) {
  std::error_code error;
  if (!where.path.empty() && std::filesystem::is_directory(where.path, error)) {
    return kAttributeDirectory;
  }
  if (!where.path.empty() && std::filesystem::is_regular_file(where.path, error)) {
    return kAttributeNormal | (where.read_only ? kAttributeReadOnly : 0);
  }
  files::SetLastError(g, files::kErrorFileNotFound);
  return kInvalidAttributes;
}

std::shared_ptr<HostFile> FileFor(uint32_t handle) { return files::Find<HostFile>(handle); }

}  // namespace

// Handles closed by a package's close (content_packages.cpp).
bool game::files::UnmountRoot(const std::string& name) {
  const std::string root = Upper(name);
  {
    Table& table = Handles();
    std::lock_guard hold(table.lock);
    if (table.roots.erase(root) == 0) {
      return false;
    }
  }
  std::vector<uint32_t> inside;
  {
    Table& table = Handles();
    std::lock_guard hold(table.lock);
    for (const auto& [handle, object] : table.objects) {
      const auto* file = dynamic_cast<const HostFile*>(object.get());
      if (file != nullptr && file->root == root) {
        inside.push_back(handle);
      }
    }
  }
  for (uint32_t handle : inside) {
    CloseHandle(handle);
  }
  return true;
}

// CloseHandle's own path for a handle that isn't SBX's file or listener (the
// system's objects: events, threads, enumerations): the kernel closes it; a
// failure sets the thread's last error from the status. 1 when closed.
static uint32_t CloseSystemHandle(Guest& g, uint32_t handle) {
  const uint32_t status = game::kernel::CloseHandle(g, handle);
  if (game::kernel::Failed(status)) {
    game::threads::SetLastErrorFromStatus(g, status);
    return 0;
  }
  return 1;
}

// The overrides. With the flag off new opens are the system's; handles that
// are SBX's are always served here.
//
// No path the game opens in play is outside SBX's file service ("cache:" and
// "net:" are never built, no caller opens a folder), so a handle that isn't
// SBX's never reaches the file calls below.

// CreateFile (sub_82292F48), from its wrapper (hooks/create_file.cpp).
uint32_t game::files::CreateGameFile(Guest& g, uint32_t path, uint32_t access,
                                     uint32_t disposition, uint32_t flags) {
  const char* text = At<char>(path);
  if (text != nullptr) {
    const HostPath where = Resolve(text);
    std::error_code error;
    const bool folder_open = (flags & kBackupSemantics) != 0 && !where.path.empty() &&
                             std::filesystem::is_directory(where.path, error);
    if (where.ours && !folder_open) {  // Folders open as the system's.
      return CreateFile(g, text, where, access, disposition, flags);
    }
  }
  g.SetArguments(path, access);  // for the log
  ::guest::NoNativeFunction(g.ctx, "sub_82292F48");
}

// CloseHandle(handle): 1 when closed. Handles are routed by owner: SBX's files,
// SBX's notification listeners, else the system's.
uint32_t game::files::CloseAnyHandle(Guest& g, uint32_t handle) {
  if (sbx::notifications::CloseListener(handle)) {
    return 1;
  }
  if (!CloseHandle(handle)) {
    return CloseSystemHandle(g, handle);
  }
  return 1;
}

extern "C" GUEST_FUNC(sub_82292860) {
  GUEST_FUNC_PROLOGUE();
  Guest g(ctx, base);
  ctx.r3.u64 = files::CloseAnyHandle(g, ctx.r3.u32);
}

// ReadFileEx(file, buffer, length, overlapped, routine)
extern "C" GUEST_FUNC(sub_82292E90) {
  GUEST_FUNC_PROLOGUE();
  const auto file = FileFor(ctx.r3.u32);
  if (file == nullptr) {
    ::guest::NoNativeFunction(ctx, "sub_82292E90");
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = ReadFileEx(g, *file, ctx.r4.u32, ctx.r5.u32, At<FileOverlapped>(ctx.r6.u32),
                          ctx.r7.u32);
}

// WriteFile(file, buffer, length, bytes*, overlapped). Only SBX's files.
uint32_t game::files::WriteFile(Guest& g, uint32_t handle, uint32_t buffer, uint32_t length,
                                u32_be* bytes, FileOverlapped* overlapped) {
  const auto file = FileFor(handle);
  if (file == nullptr) {
    ::guest::NoNativeFunction(g.ctx, "sub_82293798");
  }
  return HostWriteFile(g, *file, buffer, length, bytes, overlapped);
}

extern "C" GUEST_FUNC(sub_82293798) {
  GUEST_FUNC_PROLOGUE();
  Guest g(ctx, base);
  ctx.r3.u64 = files::WriteFile(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, At<u32_be>(ctx.r6.u32),
                                At<FileOverlapped>(ctx.r7.u32));
}

// ReadFile(file, buffer, length, bytes*, overlapped). Only SBX's files.
uint32_t game::files::ReadFile(Guest& g, uint32_t handle, uint32_t buffer, uint32_t length,
                               u32_be* bytes, FileOverlapped* overlapped) {
  const auto file = FileFor(handle);
  if (file == nullptr) {
    ::guest::NoNativeFunction(g.ctx, "sub_82293A10");
  }
  return HostReadFile(g, *file, buffer, length, bytes, overlapped);
}

extern "C" GUEST_FUNC(sub_82293A10) {
  GUEST_FUNC_PROLOGUE();
  Guest g(ctx, base);
  ctx.r3.u64 = files::ReadFile(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, At<u32_be>(ctx.r6.u32),
                               At<FileOverlapped>(ctx.r7.u32));
}

// GetFileSizeEx(file, size*): 1. Only SBX's files.
uint32_t game::files::GetFileSizeEx(Guest& g, uint32_t handle, uint32_t size_out) {
  const auto file = FileFor(handle);
  if (file == nullptr) {
    ::guest::NoNativeFunction(g.ctx, "sub_82294D00");
  }
  uint64_t size;
  {
    std::lock_guard hold(file->lock);
    size = file->Size();
  }
  Store64(size_out, size);
  return 1;
}

extern "C" GUEST_FUNC(sub_82294D00) {
  GUEST_FUNC_PROLOGUE();
  Guest g(ctx, base);
  ctx.r3.u64 = files::GetFileSizeEx(g, ctx.r3.u32, ctx.r4.u32);
}

// GetFileAttributes(path)
extern "C" GUEST_FUNC(sub_8259F690) {
  GUEST_FUNC_PROLOGUE();
  Guest g(ctx, base);
  const char* text = At<char>(ctx.r3.u32);
  if (text != nullptr) {
    const HostPath where = Resolve(text);
    if (where.ours) {
      ctx.r3.u64 = GetFileAttributes(g, where);
      return;
    }
  }
  ::guest::NoNativeFunction(ctx, "sub_8259F690");
}

// GetFileTime(file, created*, accessed*, written*): 1.
extern "C" GUEST_FUNC(sub_8259F708) {
  GUEST_FUNC_PROLOGUE();
  const auto file = FileFor(ctx.r3.u32);
  if (file == nullptr) {
    ::guest::NoNativeFunction(ctx, "sub_8259F708");
    return;
  }
  Guest g(ctx, base);
  const FileTimes times = TimesOf(file->path);
  Store64(ctx.r4.u32, times.created);
  Store64(ctx.r5.u32, times.accessed);
  Store64(ctx.r6.u32, times.written);
  ctx.r3.u64 = 1;
}

// SetFilePointer(file, distance, distance_high*, from). Only SBX's files.
uint32_t game::files::SetFilePointer(Guest& g, uint32_t handle, uint32_t distance,
                                     u32_be* distance_high, uint32_t from) {
  const auto file = FileFor(handle);
  if (file == nullptr) {
    ::guest::NoNativeFunction(g.ctx, "sub_8259FAA8");
  }
  return HostSetFilePointer(g, *file, distance, distance_high, from);
}

extern "C" GUEST_FUNC(sub_8259FAA8) {
  GUEST_FUNC_PROLOGUE();
  Guest g(ctx, base);
  ctx.r3.u64 = files::SetFilePointer(g, ctx.r3.u32, ctx.r4.u32, At<u32_be>(ctx.r5.u32), ctx.r6.u32);
}

// FlushFileBuffers(file): 1.
extern "C" GUEST_FUNC(sub_8259FD10) {
  GUEST_FUNC_PROLOGUE();
  const auto file = FileFor(ctx.r3.u32);
  if (file == nullptr) {
    ::guest::NoNativeFunction(ctx, "sub_8259FD10");
    return;
  }
  {
    std::lock_guard hold(file->lock);
    file->stream.flush();
  }
  ctx.r3.u64 = 1;
}
