#include "base/paths.h"

#include "base/launch.h"

#include <cstdlib>
#include <fstream>
#include <string>
#include <system_error>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace sbx::paths {

const std::filesystem::path& ProfileFolder() {
  static const std::filesystem::path folder = [] {
    const std::filesystem::path& given = launch::Get().profile;
    std::error_code ec;
    return given.empty() ? given : std::filesystem::absolute(given, ec);
  }();
  return folder;
}

std::filesystem::path ProfileSettingsFile() {
  return ProfileFolder().empty() ? std::filesystem::path() : ProfileFolder() / "sbx.toml";
}

std::filesystem::path ProfileSaveFolder() {
  return ProfileFolder().empty() ? std::filesystem::path() : ProfileFolder() / "saves";
}

namespace {

// The launcher's profiles::kInUseFile.
constexpr char kInUseFile[] = ".in_use";

long long ProcessId() {
#ifdef _WIN32
  return _getpid();
#else
  return getpid();
#endif
}

}  // namespace

void MarkProfileInUse() {
  if (ProfileFolder().empty()) {
    return;
  }
  std::ofstream(ProfileFolder() / kInUseFile, std::ios::binary | std::ios::trunc) << ProcessId() << "\n";
  static const bool registered = std::atexit(ReleaseProfile) == 0;
  (void)registered;
}

void ReleaseProfile() {
  if (ProfileFolder().empty()) {
    return;
  }
  // Only our own: another engine may have taken the profile since.
  const std::filesystem::path file = ProfileFolder() / kInUseFile;
  std::string text;
  std::getline(std::ifstream(file, std::ios::binary), text);
  if (text == std::to_string(ProcessId())) {
    std::error_code ec;
    std::filesystem::remove(file, ec);
  }
}

}  // namespace sbx::paths
