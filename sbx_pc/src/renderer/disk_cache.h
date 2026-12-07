// On-disk shader and pipeline caches in cache/ next to the executable, to
// avoid a ~1 ms hitch per new pipeline. --native_renderer_disk_cache=false
// turns them off.

#pragma once

#include <cstdio>
#include <filesystem>

namespace renderer {

// Empty if the caches are off or the directory can't be made.
std::filesystem::path DiskCacheDirectory();

// _wfopen on Windows so non-ASCII folder names work.
std::FILE* OpenFile(const std::filesystem::path& path, const char* mode);

}  // namespace renderer
