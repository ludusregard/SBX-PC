// The storage back-end's choice and the shared look-ups. See storage_devices.h.

#include "system/storage/storage_devices.h"

#include "base/log.h"
#include "base/settings.h"

SBX_SETTING_STRING(storage_backend, "hdd", "Game", "Saves",
                   "Storage devices: hdd (one hard drive, the save folder).",
                   sbx::kRestart);

namespace sbx::storage {

uint32_t GuestType(DeviceKind kind) {
  switch (kind) {
    case DeviceKind::kHardDrive:
      return 1;
    case DeviceKind::kMemoryUnit:
    case DeviceKind::kUsb:
      return 2;
    case DeviceKind::kDisc:
      return 4;
  }
  return 0;
}

StorageDevices& Devices() {
  static const std::unique_ptr<StorageDevices> devices = [] {
    const std::string name = SBX_GET(storage_backend);
    if (name != "hdd") {
      SBX_LOG_WARN("storage: no back-end \"{}\", using hdd", name);
    }
    std::unique_ptr<StorageDevices> made = MakeHardDriveDevices();
    SBX_LOG_INFO("storage: {} back-end", made->Name());
    return made;
  }();
  return *devices;
}

bool FindDevice(uint32_t id, Device* out) {
  if (id == 0) {
    return false;
  }
  for (const Device& device : Devices().List()) {
    if (device.id == id) {
      if (out != nullptr) {
        *out = device;
      }
      return true;
    }
  }
  return false;
}

}  // namespace sbx::storage
