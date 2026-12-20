// The saves as content packages: create, open, close, delete,
// enumerate, the thumbnail, the creator, the storage devices and their
// selector. The devices are the storage back-end's (system/storage/); each
// device's content is a folder on the host in the layout the SDK's content
// manager used, so the saves it wrote keep loading:
//
//   <device folder>/<profile id, 16 hex>/<title id, 8 hex>/<content type, 8 hex>/<file name>/
//   <device folder>/<profile id>/<title id>/Headers/<content type>/<file name>.header
//
// The .header file is the package's record (ContentHeader). While a package is
// open its root name ("TXR360") is a device for the file calls (files.cpp).
// Calls with an overlapped record finish before they return (997, "pending",
// with the record already filled).

#include "base/text.h"
#include "base/utf8_path.h"
#include "game/files.h"

#include "base/settings.h"
#include "game/save_interface.h"
#include "guest/kernel/imports.h"
#include "system/storage/storage_devices.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>

#include <string>
#include <system_error>
#include <vector>

namespace {

using game::ContentData;
using game::files::StorageDeviceData;
using game::files::SystemOverlapped;
using guest::At;
using guest::Guest;
using guest::u16_be;
using guest::u32_be;
namespace files = game::files;
namespace storage = sbx::storage;

constexpr uint32_t kTitleId = 0x474507D1;
// The one local profile's id, as the SDK's content manager named its folders.
constexpr uint64_t kProfileId = 0xB13EBABEBABEBABEull;
constexpr uint32_t kMaxUsers = 4;
constexpr uint32_t kMarketplaceContent = 2;  // Shared by every profile (id 0).
constexpr const char* kThumbnailFile = "__thumbnail.png";

// Results beyond the file errors in files.h.
constexpr uint32_t kNoSuchUser = 1301;
constexpr uint32_t kInvalidArgument = 0x80070057;
constexpr uint32_t kErrorCancelled = 1223;

// The record in a package's .header file. The padding words are written as 0.
struct ContentHeader {
  ContentData data;
  uint8_t unknown_308[4];
  guest::be<uint64_t> profile_id;  // 0: the profile it was opened for.
  u32_be title_id;
  uint8_t unknown_324[4];
};
GUEST_OFFSET(ContentHeader, profile_id, 312);
GUEST_OFFSET(ContentHeader, title_id, 320);
GUEST_SIZE(ContentHeader, 328);

// The folder a device's content is under; empty when the device holds none or
// isn't connected.
std::filesystem::path DeviceFolder(uint32_t device) {
  return device == 0 ? std::filesystem::path() : storage::Devices().ContentFolder(device);
}

uint64_t ProfileFor(uint32_t user) { return user < kMaxUsers ? kProfileId : 0; }

uint32_t AsHresult(uint32_t error) {
  return int32_t(error) <= 0 ? error : (error & 0xFFFF) | 0x80070000;
}

using base::Upper;

std::string FileName(const ContentData& data) {
  return std::string(data.file_name, strnlen(data.file_name, sizeof(data.file_name)));
}

// The record as the content manager keeps it: the display name up to its end
// (127 characters at most) and the file name, each zero filled.
ContentData Normalized(const ContentData& in) {
  ContentData out{};
  out.device_id = uint32_t(in.device_id);
  out.content_type = uint32_t(in.content_type);
  size_t length = 0;
  while (length < 127 && uint16_t(in.display_name[length]) != 0) {
    length++;
  }
  for (size_t i = 0; i < length; i++) {
    out.display_name[i] = uint16_t(in.display_name[i]);
  }
  const std::string name = FileName(in);
  std::memcpy(out.file_name, name.data(), name.size());
  return out;
}

bool SamePackage(const ContentData& a, const ContentData& b) {
  return uint32_t(a.device_id) == uint32_t(b.device_id) &&
         uint32_t(a.content_type) == uint32_t(b.content_type) && FileName(a) == FileName(b);
}

using base::PathFromUtf8;

std::string Utf8Name(const std::filesystem::path& path) {
  const std::u8string text = path.filename().u8string();
  return std::string(text.begin(), text.end());
}

std::string Hex(uint64_t value, int digits) {
  char text[24];
  std::snprintf(text, sizeof(text), "%0*llX", digits, static_cast<unsigned long long>(value));
  return text;
}

uint64_t FolderProfile(uint64_t profile, uint32_t content_type) {
  return content_type == kMarketplaceContent ? 0 : profile;
}

// `device_folder` is DeviceFolder's for the package's device.
std::filesystem::path PackageRoot(const std::filesystem::path& device_folder, uint64_t profile,
                                  uint32_t content_type) {
  return device_folder / Hex(profile, 16) / Hex(kTitleId, 8) / Hex(content_type, 8);
}

std::filesystem::path PackagePath(const std::filesystem::path& device_folder, uint64_t profile,
                                  const ContentData& data) {
  const uint32_t type = data.content_type;
  return PackageRoot(device_folder, FolderProfile(profile, type), type) /
         PathFromUtf8(FileName(data));
}

std::filesystem::path HeaderPath(const std::filesystem::path& device_folder,
                                 const std::string& file_name, uint64_t profile,
                                 uint32_t content_type) {
  return device_folder / Hex(FolderProfile(profile, content_type), 16) / Hex(kTitleId, 8) /
         "Headers" / Hex(content_type, 8) / PathFromUtf8(file_name + ".header");
}

bool Exists(const std::filesystem::path& path) {
  std::error_code error;
  return std::filesystem::exists(path, error);
}

// The open packages, by upper-case root name.
struct Package {
  ContentData data;
  std::filesystem::path folder;
};

struct Packages {
  std::mutex lock;
  std::map<std::string, Package> open;
};

Packages& OpenPackages() {
  static Packages& packages = *new Packages;
  return packages;
}

bool IsOpen(const ContentData& data) {
  Packages& packages = OpenPackages();
  std::lock_guard hold(packages.lock);
  for (const auto& [root, package] : packages.open) {
    if (SamePackage(package.data, data)) {
      return true;
    }
  }
  return false;
}

bool RootInUse(const std::string& root) {
  Packages& packages = OpenPackages();
  std::lock_guard hold(packages.lock);
  return packages.open.count(Upper(root)) != 0;
}

uint32_t Mount(const std::string& root, const ContentData& data,
               const std::filesystem::path& folder) {
  Packages& packages = OpenPackages();
  std::lock_guard hold(packages.lock);
  if (packages.open.count(Upper(root)) != 0 || !files::MountRoot(root, folder)) {
    return files::kErrorAlreadyExists;
  }
  packages.open[Upper(root)] = {data, folder};
  return files::kErrorNone;
}

uint32_t WriteHeader(const std::filesystem::path& device_folder, uint64_t profile,
                     const ContentData& data) {
  const std::filesystem::path path =
      HeaderPath(device_folder, FileName(data), profile, data.content_type);
  std::error_code error;
  if (!Exists(path.parent_path()) && !std::filesystem::create_directories(path.parent_path(), error)) {
    return files::kErrorAccessDenied;
  }
  ContentHeader header{};
  header.data = data;
  header.profile_id = 0;
  header.title_id = kTitleId;
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) {
    return files::kErrorFileNotFound;
  }
  out.write(reinterpret_cast<const char*>(&header), sizeof(header));
  return files::kErrorNone;
}

bool ReadHeader(const std::filesystem::path& device_folder, const std::string& file_name,
                uint64_t profile, uint32_t content_type, ContentHeader& header) {
  std::ifstream in(HeaderPath(device_folder, file_name, profile, content_type), std::ios::binary);
  return in && in.read(reinterpret_cast<char*>(&header), sizeof(header)) &&
         in.gcount() == std::streamsize(sizeof(header));
}

uint32_t CreatePackage(const std::string& root, const std::filesystem::path& device_folder,
                       uint64_t profile, const ContentData& data) {
  if (RootInUse(root)) {
    return files::kErrorAlreadyExists;
  }
  const std::filesystem::path folder = PackagePath(device_folder, profile, data);
  if (Exists(folder)) {
    return files::kErrorAlreadyExists;
  }
  std::error_code error;
  if (!std::filesystem::create_directories(folder, error)) {
    return files::kErrorAccessDenied;
  }
  return Mount(root, data, folder);
}

uint32_t OpenPackage(const std::string& root, const std::filesystem::path& device_folder,
                     uint64_t profile, const ContentData& data) {
  if (RootInUse(root)) {
    return files::kErrorAlreadyExists;
  }
  const std::filesystem::path folder = PackagePath(device_folder, profile, data);
  if (!Exists(folder)) {
    return files::kErrorFileNotFound;
  }
  return Mount(root, data, folder);
}

uint32_t DeletePackage(const std::filesystem::path& device_folder, uint64_t profile,
                       const ContentData& data) {
  if (IsOpen(data)) {
    return files::kErrorAccessDenied;
  }
  std::error_code error;
  const auto removed =
      std::filesystem::remove_all(PackagePath(device_folder, profile, data), error);
  if (error) {
    return files::kErrorAccessDenied;
  }
  const bool header_removed = std::filesystem::remove(
      HeaderPath(device_folder, FileName(data), profile, data.content_type), error);
  return removed > 0 || header_removed ? files::kErrorNone : files::kErrorFileNotFound;
}

bool ClosePackage(const std::string& root) {
  Packages& packages = OpenPackages();
  {
    std::lock_guard hold(packages.lock);
    if (packages.open.erase(Upper(root)) == 0) {
      return false;
    }
  }
  files::UnmountRoot(root);  // Closes the files still open in it.
  return true;
}

// The finish of a call that completes at once.
void CompleteNow(Guest& g, SystemOverlapped* overlapped, uint32_t result) {
  files::CompleteSystemCall(g, overlapped, result, result, result == 0 ? 0 : 0xFFFFFFFF);
}

// XContentCreate (sub_82293610): (user, root name, record, how, disposition*,
// license*, overlapped). How: 1 new, 2 always new, 3 existing, 4 either, 5
// existing emptied. With an overlapped record a failure is 1627 there, the
// error itself the extended error, the length the disposition (1 created, 2
// opened). A device that holds no content (or isn't connected) is 1167.
uint32_t ContentCreate(Guest& g, uint32_t user, const char* root, const ContentData* in,
                       uint32_t how, u32_be* disposition_out, u32_be* license_out,
                       SystemOverlapped* overlapped) {
  if (in == nullptr || in->device_id == 0) {
    return files::kErrorInvalidParameter;
  }
  if (overlapped != nullptr && disposition_out != nullptr) {
    *disposition_out = 0;
  }
  const ContentData data = Normalized(*in);
  const uint64_t profile = ProfileFor(user);
  const std::filesystem::path device_folder = DeviceFolder(data.device_id);
  const bool exists = !device_folder.empty() && Exists(PackagePath(device_folder, profile, data));
  uint32_t result = files::kErrorInvalidParameter;
  bool create = false;
  bool open = false;
  switch (device_folder.empty() ? 0 : how & 0xF) {
    case 0:
      result = files::kErrorDeviceNotConnected;
      break;
    case 1:
      if (exists) {
        result = files::kErrorAlreadyExists;
      } else {
        create = true;
      }
      break;
    case 2:
      if (exists) {
        DeletePackage(device_folder, profile, data);
      }
      create = true;
      break;
    case 3:
      if (exists) {
        open = true;
      } else {
        result = files::kErrorPathNotFound;
      }
      break;
    case 4:
      open = exists;
      create = !exists;
      break;
    case 5:
      if (exists) {
        DeletePackage(device_folder, profile, data);
        create = true;
      } else {
        result = files::kErrorPathNotFound;
      }
      break;
  }
  const uint32_t disposition = create ? 1 : 2;
  if (disposition_out != nullptr) {
    *disposition_out = disposition;
  }
  const std::string root_name = root != nullptr ? root : "";
  if (create) {
    result = CreatePackage(root_name, device_folder, profile, data);
    if (result == files::kErrorNone) {
      WriteHeader(device_folder, profile, data);
    }
  } else if (open) {
    result = OpenPackage(root_name, device_folder, profile, data);
  }
  if (license_out != nullptr && result == files::kErrorNone) {
    *license_out = 0;
  }
  if (overlapped == nullptr) {
    return result;
  }
  files::CompleteSystemCall(g, overlapped, result != 0 ? files::kErrorFunctionFailed : 0,
                            AsHresult(result), disposition);
  return files::kErrorIoPending;
}

// XContentClose (sub_82293638): (root name, overlapped).
uint32_t ContentClose(Guest& g, const std::string& root, SystemOverlapped* overlapped) {
  const uint32_t result = ClosePackage(root) ? files::kErrorNone : files::kErrorFileNotFound;
  if (overlapped == nullptr) {
    return result;
  }
  CompleteNow(g, overlapped, result);
  return files::kErrorIoPending;
}

// XContentDelete (sub_82293630): (user, record, overlapped). Not while open.
uint32_t ContentDelete(Guest& g, uint32_t user, const ContentData* in,
                       SystemOverlapped* overlapped) {
  const ContentData data = Normalized(*in);
  const std::filesystem::path device_folder = DeviceFolder(data.device_id);
  const uint32_t result = device_folder.empty()
                              ? files::kErrorDeviceNotConnected
                              : DeletePackage(device_folder, ProfileFor(user), data);
  if (overlapped == nullptr) {
    return result;
  }
  CompleteNow(g, overlapped, result);
  return files::kErrorIoPending;
}

// XContentSetThumbnail (sub_82293640): (user, record, image, size,
// overlapped). The image goes in the package as __thumbnail.png.
uint32_t ContentSetThumbnail(Guest& g, uint32_t user, const ContentData* in, uint32_t image,
                             uint32_t size, SystemOverlapped* overlapped) {
  const ContentData data = Normalized(*in);
  const std::filesystem::path device_folder = DeviceFolder(data.device_id);
  uint32_t result = files::kErrorDeviceNotConnected;
  if (!device_folder.empty()) {
    const std::filesystem::path folder = PackagePath(device_folder, ProfileFor(user), data);
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    result = files::kErrorFileNotFound;
    if (Exists(folder)) {
      std::ofstream out(folder / kThumbnailFile, std::ios::binary | std::ios::trunc);
      if (size != 0) {
        out.write(reinterpret_cast<const char*>(At<uint8_t>(image)), std::streamsize(size));
      }
      result = files::kErrorNone;
    }
  }
  if (overlapped == nullptr) {
    return result;
  }
  CompleteNow(g, overlapped, result);
  return files::kErrorIoPending;
}

// XContentGetCreator (sub_82293648): (user, record, is_creator*, profile id*,
// overlapped). Saves are always the player's own.
uint32_t ContentGetCreator(Guest& g, uint32_t user, const ContentData* in, u32_be* is_creator,
                           guest::be<uint64_t>* creator, SystemOverlapped* overlapped) {
  const ContentData data = Normalized(*in);
  const std::filesystem::path device_folder = DeviceFolder(data.device_id);
  uint32_t result = files::kErrorNone;
  if (device_folder.empty()) {
    result = files::kErrorDeviceNotConnected;
  } else if (!Exists(PackagePath(device_folder, ProfileFor(user), data))) {
    result = files::kErrorPathNotFound;
  } else if (data.content_type == 1) {
    if (is_creator != nullptr) {
      *is_creator = 1;
    }
    if (creator != nullptr) {
      if (user < kMaxUsers) {
        *creator = kProfileId;
      } else {
        result = kNoSuchUser;
      }
    }
  } else {
    if (is_creator != nullptr) {
      *is_creator = 0;
    }
    if (creator != nullptr) {
      *creator = 0;
    }
  }
  if (overlapped == nullptr) {
    return result;
  }
  CompleteNow(g, overlapped, result);
  return files::kErrorIoPending;
}

// XContentGetDeviceData (sub_82293658): (device, record*). 1167 for a device
// that isn't connected.
uint32_t ContentGetDeviceData(uint32_t device_id, StorageDeviceData* out) {
  storage::Device device;
  if (!storage::FindDevice(device_id, &device)) {
    return files::kErrorDeviceNotConnected;
  }
  *out = {};
  out->device_id = device.id;
  out->device_type = storage::GuestType(device.kind);
  out->total_bytes = device.total_bytes;
  out->free_bytes = device.free_bytes;
  for (size_t i = 0; i < device.name.size() && i < 27; i++) {
    out->name[i] = uint16_t(device.name[i]);
  }
  return files::kErrorNone;
}

// XShowDeviceSelectorUI (sub_82292D20): (user, content type, flags, bytes
// wanted, device*, overlapped). The back-end's choice; a cancel is 1223 in the
// record (the device left 0).
uint32_t ShowDeviceSelector(Guest& g, const storage::SelectorRequest& request, u32_be* device,
                            SystemOverlapped* overlapped) {
  const storage::Selection selection = storage::Devices().Select(request);
  if (device != nullptr) {
    *device = selection.device;
  }
  const uint32_t result = selection.device != 0 ? files::kErrorNone : kErrorCancelled;
  if (overlapped == nullptr) {
    return result;
  }
  CompleteNow(g, overlapped, result);
  return files::kErrorIoPending;
}

// A folder name as a display name (UTF-8 to UTF-16, 127 characters at most).
void SetDisplayName(ContentData& data, const std::string& name) {
  size_t out = 0;
  for (size_t i = 0; i < name.size() && out < 127;) {
    const uint8_t lead = uint8_t(name[i]);
    uint32_t code = lead;
    size_t extra = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : lead >= 0xC0 ? 1 : 0;
    code = extra == 3 ? lead & 0x07 : extra == 2 ? lead & 0x0F : extra == 1 ? lead & 0x1F : lead;
    i++;
    for (; extra > 0 && i < name.size(); extra--, i++) {
      code = code << 6 | (uint8_t(name[i]) & 0x3F);
    }
    if (code >= 0x10000) {
      if (out + 2 > 127) {
        break;
      }
      code -= 0x10000;
      data.display_name[out++] = uint16_t(0xD800 | code >> 10);
      data.display_name[out++] = uint16_t(0xDC00 | (code & 0x3FF));
    } else {
      data.display_name[out++] = uint16_t(code);
    }
  }
}

// The saves of a type: each package folder's header record, or one made from
// the folder's name when it has none.
// Each record's device is the one it was found on.
void ListPackages(uint32_t device_id, uint64_t profile, uint32_t content_type,
                  std::vector<ContentData>& out) {
  const std::filesystem::path device_folder = DeviceFolder(device_id);
  if (device_folder.empty()) {
    return;
  }
  std::error_code error;
  std::filesystem::directory_iterator it(PackageRoot(device_folder, profile, content_type), error),
      stop;
  for (; !error && it != stop; it.increment(error)) {
    std::error_code type_error;
    if (!it->is_directory(type_error)) {
      continue;
    }
    const std::string name = Utf8Name(it->path());
    ContentHeader header;
    if (ReadHeader(device_folder, name, profile, content_type, header)) {
      header.data.device_id = device_id;
      out.push_back(header.data);
      continue;
    }
    ContentData data{};
    data.device_id = device_id;
    data.content_type = content_type;
    SetDisplayName(data, name);
    std::memcpy(data.file_name, name.data(), std::min(name.size(), sizeof(data.file_name)));
    out.push_back(data);
  }
}

// An enumeration of saves (XContentCreateEnumerator's handle).
struct ContentList : files::HandleObject {
  std::mutex lock;
  std::vector<ContentData> items;
  uint32_t per_call = 0;
  size_t next = 0;
};

// XContentCreateEnumerator (sub_82293650): (user, device, content type, flags,
// saves per call, buffer size*, handle*). Device 0: every device's.
uint32_t CreateContentList(uint32_t user, uint32_t device_id, uint32_t content_type,
                           uint32_t per_call, u32_be* size_out, u32_be* handle_out) {
  if ((device_id != 0 && !storage::FindDevice(device_id, nullptr)) || handle_out == nullptr) {
    if (size_out != nullptr) {
      *size_out = 0;
    }
    return kInvalidArgument;
  }
  if (size_out != nullptr) {
    *size_out = uint32_t(sizeof(ContentData)) * per_call;
  }
  auto list = std::make_shared<ContentList>();
  list->per_call = per_call;
  if (device_id != 0) {
    ListPackages(device_id, ProfileFor(user), content_type, list->items);
  } else {
    for (const storage::Device& device : storage::Devices().List()) {
      ListPackages(device.id, ProfileFor(user), content_type, list->items);
    }
  }
  *handle_out = files::AddHandle(std::move(list));
  return files::kErrorNone;
}

// XEnumerate on a save enumeration: (handle, buffer, size, count*,
// overlapped). The next saves into the buffer; 18 when there are none left
// (1627 in the overlapped record, 18 its extended error).
uint32_t EnumerateContent(Guest& g, ContentList& list, uint32_t buffer, u32_be* count_out,
                          SystemOverlapped* overlapped) {
  uint32_t result;
  uint32_t count = 0;
  if (buffer == 0) {
    result = kInvalidArgument;
  } else {
    std::lock_guard hold(list.lock);
    count = uint32_t(std::min<size_t>(list.items.size() - list.next, list.per_call));
    if (count == 0) {
      result = files::kErrorNoMoreFiles;
    } else {
      std::memcpy(At<uint8_t>(buffer), &list.items[list.next], count * sizeof(ContentData));
      list.next += count;
      result = files::kErrorNone;
    }
  }
  const uint32_t extended = AsHresult(result);
  if (result != 0 && overlapped != nullptr) {
    result = files::kErrorFunctionFailed;
  }
  if (count_out != nullptr) {
    *count_out = result == 0 ? count : 0;
    return result;
  }
  if (overlapped != nullptr) {
    files::CompleteSystemCall(g, overlapped, result, extended, count);
    return files::kErrorIoPending;
  }
  return files::kErrorInvalidParameter;
}

std::string RootName(const char* text) { return text != nullptr ? text : ""; }

}  // namespace

#define SBX_FILES_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();         \
  Guest g(ctx, base);

// XEnumerate (sub_82293778), from its wrapper (online/stats.cpp): SBX's save
// enumerations here, the rest (the online stats' with online off) to the
// system's XamEnumerate with no flags, as XEnumerate hands them on.
uint32_t game::files::Enumerate(Guest& g, uint32_t handle, uint32_t buffer, uint32_t size,
                                uint32_t items_out, uint32_t overlapped) {
  const auto list = files::Find<ContentList>(handle);
  if (list == nullptr) {
    // Xbox Live: XamEnumerate(handle, flags, buffer, size, items*, overlapped)
    return guest::kernel::EnumerateItems(handle, 0, buffer, size, items_out, overlapped);
  }
  return EnumerateContent(g, *list, buffer, At<u32_be>(items_out), At<SystemOverlapped>(overlapped));
}

// XShowDeviceSelectorUI
uint32_t game::files::ShowDeviceSelectorUi(Guest& g, uint32_t user, uint32_t content_type,
                                           uint32_t flags, uint64_t bytes_wanted, u32_be* device,
                                           SystemOverlapped* overlapped) {
  return ShowDeviceSelector(g, {user, content_type, flags, bytes_wanted}, device, overlapped);
}

extern "C" GUEST_FUNC(sub_82292D20) {
  SBX_FILES_FALLBACK(sub_82292D20)
  ctx.r3.u64 =
      files::ShowDeviceSelectorUi(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u64,
                                  At<u32_be>(ctx.r7.u32), At<SystemOverlapped>(ctx.r8.u32));
}

// XContentCreate
uint32_t game::files::CreateContent(Guest& g, uint32_t user, const char* root,
                                    const ContentData* record, uint32_t how, u32_be* disposition,
                                    u32_be* license, SystemOverlapped* overlapped) {
  return ContentCreate(g, user, root, record, how, disposition, license, overlapped);
}

extern "C" GUEST_FUNC(sub_82293610) {
  SBX_FILES_FALLBACK(sub_82293610)
  ctx.r3.u64 = files::CreateContent(g, ctx.r3.u32, At<char>(ctx.r4.u32),
                                    At<ContentData>(ctx.r5.u32), ctx.r6.u32, At<u32_be>(ctx.r7.u32),
                                    At<u32_be>(ctx.r8.u32), At<SystemOverlapped>(ctx.r9.u32));
}

// XContentDelete
uint32_t game::files::DeleteContent(Guest& g, uint32_t user, const ContentData* record,
                                    SystemOverlapped* overlapped) {
  return ContentDelete(g, user, record, overlapped);
}

extern "C" GUEST_FUNC(sub_82293630) {
  SBX_FILES_FALLBACK(sub_82293630)
  ctx.r3.u64 = files::DeleteContent(g, ctx.r3.u32, At<ContentData>(ctx.r4.u32),
                                    At<SystemOverlapped>(ctx.r5.u32));
}

// XContentClose: SBX's packages here whatever the flag.
uint32_t game::files::CloseContent(Guest& g, const char* root, SystemOverlapped* overlapped) {
  return ContentClose(g, RootName(root), overlapped);
}

extern "C" GUEST_FUNC(sub_82293638) {
  GUEST_FUNC_PROLOGUE();
  Guest g(ctx, base);
  ctx.r3.u64 = files::CloseContent(g, At<char>(ctx.r3.u32), At<SystemOverlapped>(ctx.r4.u32));
}

// XContentSetThumbnail
uint32_t game::files::SetContentThumbnail(Guest& g, uint32_t user, const ContentData* record,
                                          uint32_t image, uint32_t size,
                                          SystemOverlapped* overlapped) {
  return ContentSetThumbnail(g, user, record, image, size, overlapped);
}

extern "C" GUEST_FUNC(sub_82293640) {
  SBX_FILES_FALLBACK(sub_82293640)
  ctx.r3.u64 = files::SetContentThumbnail(g, ctx.r3.u32, At<ContentData>(ctx.r4.u32), ctx.r5.u32,
                                          ctx.r6.u32, At<SystemOverlapped>(ctx.r7.u32));
}

// XContentGetCreator
uint32_t game::files::GetContentCreator(Guest& g, uint32_t user, const ContentData* record,
                                        u32_be* is_creator, guest::be<uint64_t>* creator,
                                        SystemOverlapped* overlapped) {
  return ContentGetCreator(g, user, record, is_creator, creator, overlapped);
}

extern "C" GUEST_FUNC(sub_82293648) {
  SBX_FILES_FALLBACK(sub_82293648)
  ctx.r3.u64 = files::GetContentCreator(g, ctx.r3.u32, At<ContentData>(ctx.r4.u32),
                                        At<u32_be>(ctx.r5.u32), At<guest::be<uint64_t>>(ctx.r6.u32),
                                        At<SystemOverlapped>(ctx.r7.u32));
}

// XContentCreateEnumerator
uint32_t game::files::CreateContentEnumerator(uint32_t user, uint32_t device, uint32_t content_type,
                                              uint32_t flags, uint32_t per_call, u32_be* size,
                                              u32_be* handle) {
  return CreateContentList(user, device, content_type, per_call, size, handle);
}

extern "C" GUEST_FUNC(sub_82293650) {
  SBX_FILES_FALLBACK(sub_82293650)
  ctx.r3.u64 =
      files::CreateContentEnumerator(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
                                     At<u32_be>(ctx.r8.u32), At<u32_be>(ctx.r9.u32));
}

// XContentGetDeviceData. The adapter leaves r11 as it came: the device
// selector's wait (sub_820A4AE0) stores it as the free bytes.
uint32_t game::files::GetContentDeviceData(uint32_t device, StorageDeviceData* out) {
  return ContentGetDeviceData(device, out);
}

extern "C" GUEST_FUNC(sub_82293658) {
  SBX_FILES_FALLBACK(sub_82293658)
  ctx.r3.u64 = files::GetContentDeviceData(ctx.r3.u32, At<StorageDeviceData>(ctx.r4.u32));
}
