// The saves as content packages (--native_files): create, open, close, delete,
// enumerate, the thumbnail, the creator, the storage device and its selector,
// as folders on the host in the layout the SDK's content manager used, so the
// saves it wrote keep loading:
//
//   <content root>/<profile id, 16 hex>/<title id, 8 hex>/<content type, 8 hex>/<file name>/
//   <content root>/<profile id>/<title id>/Headers/<content type>/<file name>.header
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
#include "hooks/native_calls.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>

SBX_SETTING_DECLARE(bool, native_library_leftovers);
#include <string>
#include <system_error>
#include <vector>

namespace {

using game::ContentData;
using game::files::SystemOverlapped;
using guest::At;
using guest::Guest;
using guest::u16_be;
using guest::u32_be;
namespace files = game::files;

constexpr uint32_t kTitleId = 0x474507D1;
// The one local profile's id, as the SDK's content manager named its folders.
constexpr uint64_t kProfileId = 0xB13EBABEBABEBABEull;
constexpr uint32_t kMaxUsers = 4;
constexpr uint32_t kMarketplaceContent = 2;  // Shared by every profile (id 0).
constexpr const char* kThumbnailFile = "__thumbnail.png";

// Results beyond the file errors in files.h.
constexpr uint32_t kNoSuchUser = 1301;
constexpr uint32_t kInvalidArgument = 0x80070057;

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

// The storage devices the game can pick: the hard drive and the disc.
enum DeviceId : uint32_t {
  kHardDrive = 1,
  kDisc = 2,
};

// A storage device's description (XContentGetDeviceData's record).
struct StorageDeviceData {
  u32_be device_id;
  u32_be device_type;  // 1 hard drive, 4 disc.
  guest::be<uint64_t> total_bytes;
  guest::be<uint64_t> free_bytes;
  u16_be name[28];
};
GUEST_OFFSET(StorageDeviceData, free_bytes, 16);
GUEST_SIZE(StorageDeviceData, 80);

struct StorageDevice {
  uint32_t id;
  uint32_t type;
  uint64_t total_bytes;
  uint64_t free_bytes;
  const char* name;
};
constexpr uint64_t kGigabyte = 1024ull * 1024 * 1024;
constexpr StorageDevice kDevices[] = {
    {kHardDrive, 1, 20 * kGigabyte, 3 * kGigabyte, "Dummy HDD"},
    {kDisc, 4, 7 * kGigabyte, 0, "Dummy ODD"},
};

const StorageDevice* FindDevice(uint32_t id) {
  for (const StorageDevice& device : kDevices) {
    if (device.id == id) {
      return &device;
    }
  }
  return nullptr;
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

std::filesystem::path PackageRoot(uint64_t profile, uint32_t content_type) {
  return files::ContentRoot() / Hex(profile, 16) / Hex(kTitleId, 8) / Hex(content_type, 8);
}

std::filesystem::path PackagePath(uint64_t profile, const ContentData& data) {
  const uint32_t type = data.content_type;
  return PackageRoot(FolderProfile(profile, type), type) /
         PathFromUtf8(FileName(data));
}

std::filesystem::path HeaderPath(const std::string& file_name, uint64_t profile,
                                 uint32_t content_type) {
  return files::ContentRoot() / Hex(FolderProfile(profile, content_type), 16) /
         Hex(kTitleId, 8) / "Headers" / Hex(content_type, 8) /
         PathFromUtf8(file_name + ".header");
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

uint32_t WriteHeader(uint64_t profile, const ContentData& data) {
  const std::filesystem::path path = HeaderPath(FileName(data), profile, data.content_type);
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

bool ReadHeader(const std::string& file_name, uint64_t profile, uint32_t content_type,
                ContentHeader& header) {
  std::ifstream in(HeaderPath(file_name, profile, content_type), std::ios::binary);
  return in && in.read(reinterpret_cast<char*>(&header), sizeof(header)) &&
         in.gcount() == std::streamsize(sizeof(header));
}

uint32_t CreatePackage(const std::string& root, uint64_t profile, const ContentData& data) {
  if (RootInUse(root)) {
    return files::kErrorAlreadyExists;
  }
  const std::filesystem::path folder = PackagePath(profile, data);
  if (Exists(folder)) {
    return files::kErrorAlreadyExists;
  }
  std::error_code error;
  if (!std::filesystem::create_directories(folder, error)) {
    return files::kErrorAccessDenied;
  }
  return Mount(root, data, folder);
}

uint32_t OpenPackage(const std::string& root, uint64_t profile, const ContentData& data) {
  if (RootInUse(root)) {
    return files::kErrorAlreadyExists;
  }
  const std::filesystem::path folder = PackagePath(profile, data);
  if (!Exists(folder)) {
    return files::kErrorFileNotFound;
  }
  return Mount(root, data, folder);
}

uint32_t DeletePackage(uint64_t profile, const ContentData& data) {
  if (IsOpen(data)) {
    return files::kErrorAccessDenied;
  }
  std::error_code error;
  const auto removed = std::filesystem::remove_all(PackagePath(profile, data), error);
  if (error) {
    return files::kErrorAccessDenied;
  }
  const bool header_removed =
      std::filesystem::remove(HeaderPath(FileName(data), profile, data.content_type), error);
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
// opened).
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
  const bool exists = Exists(PackagePath(profile, data));
  uint32_t result = files::kErrorInvalidParameter;
  bool create = false;
  bool open = false;
  switch (how & 0xF) {
    case 1:
      if (exists) {
        result = files::kErrorAlreadyExists;
      } else {
        create = true;
      }
      break;
    case 2:
      if (exists) {
        DeletePackage(profile, data);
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
        DeletePackage(profile, data);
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
    result = CreatePackage(root_name, profile, data);
    if (result == files::kErrorNone) {
      WriteHeader(profile, data);
    }
  } else if (open) {
    result = OpenPackage(root_name, profile, data);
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
  const uint32_t result = DeletePackage(ProfileFor(user), Normalized(*in));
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
  const std::filesystem::path folder = PackagePath(ProfileFor(user), Normalized(*in));
  std::error_code error;
  std::filesystem::create_directories(folder, error);
  uint32_t result = files::kErrorFileNotFound;
  if (Exists(folder)) {
    std::ofstream out(folder / kThumbnailFile, std::ios::binary | std::ios::trunc);
    if (size != 0) {
      out.write(reinterpret_cast<const char*>(At<uint8_t>(image)), std::streamsize(size));
    }
    result = files::kErrorNone;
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
  uint32_t result = files::kErrorNone;
  if (!Exists(PackagePath(ProfileFor(user), data))) {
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

// XContentGetDeviceData (sub_82293658): (device, record*).
uint32_t ContentGetDeviceData(uint32_t device_id, StorageDeviceData* out) {
  const StorageDevice* device = FindDevice(device_id);
  if (device == nullptr) {
    return files::kErrorDeviceNotConnected;
  }
  *out = {};
  out->device_id = device->id;
  out->device_type = device->type;
  out->total_bytes = device->total_bytes;
  out->free_bytes = device->free_bytes;
  for (size_t i = 0; device->name[i] != 0 && i < 27; i++) {
    out->name[i] = uint16_t(device->name[i]);
  }
  return files::kErrorNone;
}

// XShowDeviceSelectorUI (sub_82292D20): (user, content type, flags, bytes
// wanted, device*, overlapped). The hard drive, picked at once.
uint32_t ShowDeviceSelector(Guest& g, u32_be* device, SystemOverlapped* overlapped) {
  if (device != nullptr) {
    *device = kHardDrive;
  }
  if (overlapped == nullptr) {
    return files::kErrorNone;
  }
  CompleteNow(g, overlapped, files::kErrorNone);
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
std::vector<ContentData> ListPackages(uint64_t profile, uint32_t content_type) {
  std::vector<ContentData> out;
  std::error_code error;
  std::filesystem::directory_iterator it(PackageRoot(profile, content_type), error), stop;
  for (; !error && it != stop; it.increment(error)) {
    std::error_code type_error;
    if (!it->is_directory(type_error)) {
      continue;
    }
    const std::string name = Utf8Name(it->path());
    ContentHeader header;
    if (ReadHeader(name, profile, content_type, header)) {
      out.push_back(header.data);
      continue;
    }
    ContentData data{};
    data.device_id = kHardDrive;
    data.content_type = content_type;
    SetDisplayName(data, name);
    std::memcpy(data.file_name, name.data(), std::min(name.size(), sizeof(data.file_name)));
    out.push_back(data);
  }
  return out;
}

// An enumeration of saves (XContentCreateEnumerator's handle).
struct ContentList : files::HandleObject {
  std::mutex lock;
  std::vector<ContentData> items;
  uint32_t per_call = 0;
  size_t next = 0;
};

// XContentCreateEnumerator (sub_82293650): (user, device, content type, flags,
// saves per call, buffer size*, handle*).
uint32_t CreateContentList(uint32_t user, uint32_t device_id, uint32_t content_type,
                           uint32_t per_call, u32_be* size_out, u32_be* handle_out) {
  const StorageDevice* device = device_id == 0 ? nullptr : FindDevice(device_id);
  if ((device_id != 0 && device == nullptr) || handle_out == nullptr) {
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
  if (device == nullptr || device->id == kHardDrive) {
    list->items = ListPackages(ProfileFor(user), content_type);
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
  REX_FUNC_PROLOGUE();           \
  if (!files::On()) {            \
    __imp__##name(ctx, base);    \
    return;                      \
  }                              \
  Guest g(ctx, base);

// XEnumerate (sub_82293778), from its wrapper (online/stats.cpp): SBX's save
// enumerations here, the rest (the online stats' with online off) to the
// system's XamEnumerate with no flags, as XEnumerate hands them on.
void hooks::NativeFiles_Enumerate(PPCContext& ctx, uint8_t* base) {
  const auto list = files::Find<ContentList>(ctx.r3.u32);
  if (list == nullptr) {
    if (!SBX_GET(native_library_leftovers)) {
      __imp__sub_82293778(ctx, base);
      return;
    }
    Guest g(ctx, base);
    // Xbox Live: XamEnumerate(handle, flags, buffer, size, items*, overlapped)
    ctx.r3.u64 = g.Call(__imp__XamEnumerate, ctx.r3.u32, 0u, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                        ctx.r7.u32);
    return;
  }
  Guest g(ctx, base);
  ctx.r3.u64 = EnumerateContent(g, *list, ctx.r4.u32, At<u32_be>(ctx.r6.u32),
                                At<SystemOverlapped>(ctx.r7.u32));
}

// XShowDeviceSelectorUI(user, content type, flags, bytes wanted, device*, overlapped)
extern "C" REX_FUNC(sub_82292D20) {
  SBX_FILES_FALLBACK(sub_82292D20)
  ctx.r3.u64 = ShowDeviceSelector(g, At<u32_be>(ctx.r7.u32), At<SystemOverlapped>(ctx.r8.u32));
}

// XContentCreate(user, root name, record, how, disposition*, license*, overlapped)
extern "C" REX_FUNC(sub_82293610) {
  SBX_FILES_FALLBACK(sub_82293610)
  ctx.r3.u64 = ContentCreate(g, ctx.r3.u32, At<char>(ctx.r4.u32), At<ContentData>(ctx.r5.u32),
                             ctx.r6.u32, At<u32_be>(ctx.r7.u32), At<u32_be>(ctx.r8.u32),
                             At<SystemOverlapped>(ctx.r9.u32));
}

// XContentDelete(user, record, overlapped)
extern "C" REX_FUNC(sub_82293630) {
  SBX_FILES_FALLBACK(sub_82293630)
  ctx.r3.u64 = ContentDelete(g, ctx.r3.u32, At<ContentData>(ctx.r4.u32),
                             At<SystemOverlapped>(ctx.r5.u32));
}

// XContentClose(root name, overlapped): SBX's packages here whatever the flag.
extern "C" REX_FUNC(sub_82293638) {
  REX_FUNC_PROLOGUE();
  Guest g(ctx, base);
  const std::string root = RootName(At<char>(ctx.r3.u32));
  if (!files::On() && !RootInUse(root)) {
    __imp__sub_82293638(ctx, base);  // reach: unused with native_files
    return;
  }
  ctx.r3.u64 = ContentClose(g, root, At<SystemOverlapped>(ctx.r4.u32));
}

// XContentSetThumbnail(user, record, image, size, overlapped)
extern "C" REX_FUNC(sub_82293640) {
  SBX_FILES_FALLBACK(sub_82293640)
  ctx.r3.u64 = ContentSetThumbnail(g, ctx.r3.u32, At<ContentData>(ctx.r4.u32), ctx.r5.u32,
                                   ctx.r6.u32, At<SystemOverlapped>(ctx.r7.u32));
}

// XContentGetCreator(user, record, is_creator*, profile id*, overlapped)
extern "C" REX_FUNC(sub_82293648) {
  SBX_FILES_FALLBACK(sub_82293648)
  ctx.r3.u64 = ContentGetCreator(g, ctx.r3.u32, At<ContentData>(ctx.r4.u32),
                                 At<u32_be>(ctx.r5.u32), At<guest::be<uint64_t>>(ctx.r6.u32),
                                 At<SystemOverlapped>(ctx.r7.u32));
}

// XContentCreateEnumerator(user, device, content type, flags, per call, size*, handle*)
extern "C" REX_FUNC(sub_82293650) {
  SBX_FILES_FALLBACK(sub_82293650)
  ctx.r3.u64 = CreateContentList(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r7.u32,
                                 At<u32_be>(ctx.r8.u32), At<u32_be>(ctx.r9.u32));
}

// XContentGetDeviceData(device, record*). r11 is left as it came: the device
// selector's wait (sub_820A4AE0, recompiled) stores it as the free bytes.
extern "C" REX_FUNC(sub_82293658) {
  SBX_FILES_FALLBACK(sub_82293658)
  ctx.r3.u64 = ContentGetDeviceData(ctx.r3.u32, At<StorageDeviceData>(ctx.r4.u32));
}
