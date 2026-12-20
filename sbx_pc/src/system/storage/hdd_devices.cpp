// The "hdd" storage back-end: the console with its hard drive and no memory
// units. The selector picks the hard drive at once (as the console does when
// one device fits and the game doesn't force the UI); its content is the save
// folder (game::files::ContentRoot), in the layout SBX has always written, so
// existing saves stay where they are. The disc is listed too and holds no
// content. The sizes are fixed: 20 GB with 3 GB free.

#include "system/storage/storage_devices.h"

#include "game/files.h"

namespace sbx::storage {

namespace {

constexpr uint32_t kHardDrive = 1;
constexpr uint32_t kDisc = 2;
constexpr uint64_t kGigabyte = 1024ull * 1024 * 1024;

class HardDriveDevices final : public StorageDevices {
 public:
  const char* Name() const override { return "hdd"; }

  std::vector<Device> List() const override {
    return {
        {kHardDrive, DeviceKind::kHardDrive, u"Hard Drive", 20 * kGigabyte, 3 * kGigabyte},
        {kDisc, DeviceKind::kDisc, u"Disc", 7 * kGigabyte, 0},
    };
  }

  Selection Select(const SelectorRequest&) override { return {kHardDrive}; }

  std::filesystem::path ContentFolder(uint32_t device) const override {
    return device == kHardDrive ? game::files::ContentRoot() : std::filesystem::path();
  }
};

}  // namespace

std::unique_ptr<StorageDevices> MakeHardDriveDevices() {
  return std::make_unique<HardDriveDevices>();
}

}  // namespace sbx::storage
