// The storage devices the game saves to, as a back-end the way online play
// has one (storage_backend in sbx.toml). The content calls
// (game/content_packages.cpp) ask it which devices there are, which one the
// selector picks and where a device's content is; they keep the console's
// answers (records, results, overlapped completion) themselves. See
// docs/storage.md.
//
// Back-ends:
// - "hdd" (hdd_devices.cpp, the default): one hard drive, picked by the
//   selector at once with no UI, its content in the save folder; and the disc,
//   which holds no content.
//
// Any thread.

#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace sbx::storage {

// What a device is. The game sees the console's device type for it
// (GuestType).
enum class DeviceKind {
  kHardDrive,
  kMemoryUnit,
  kUsb,
  kDisc,
};

// The console's device types (XContentGetDeviceData's record): 1 hard drive,
// 2 memory unit, 4 disc. USB storage shows to games as a memory unit.
uint32_t GuestType(DeviceKind kind);

struct Device {
  uint32_t id = 0;  // Never 0: 0 means "any device" or "none" to the game.
  DeviceKind kind = DeviceKind::kHardDrive;
  std::u16string name;  // The record keeps 27 characters.
  uint64_t total_bytes = 0;
  uint64_t free_bytes = 0;
};

// XShowDeviceSelectorUI's arguments.
struct SelectorRequest {
  uint32_t user = 0;
  uint32_t content_type = 0;
  uint32_t flags = 0;
  uint64_t bytes_wanted = 0;
};

// The selector's answer: the device chosen, or 0 when the player cancelled.
struct Selection {
  uint32_t device = 0;
};

class StorageDevices {
 public:
  virtual ~StorageDevices() = default;

  virtual const char* Name() const = 0;

  // The devices connected now.
  virtual std::vector<Device> List() const = 0;

  // The device selector. A back-end answers at once (no picker yet; a picker
  // needs the request left pending, docs/storage.md "Later back-ends").
  virtual Selection Select(const SelectorRequest& request) = 0;

  // The folder a device's content is under (<XUID>/<title id>/<content
  // type>/...); empty for a device that holds none or isn't connected.
  virtual std::filesystem::path ContentFolder(uint32_t device) const = 0;
};

// The storage_backend's, made on first use (an unknown name is "hdd").
StorageDevices& Devices();

// The connected device with this id; false when there is none (0 included).
bool FindDevice(uint32_t id, Device* out);

// The back-ends.
std::unique_ptr<StorageDevices> MakeHardDriveDevices();

}  // namespace sbx::storage
