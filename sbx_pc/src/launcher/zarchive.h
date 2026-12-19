// ZArchive (.zar) sources: see zarchive.cpp.

#pragma once

#include "launcher/source.h"

#include <filesystem>
#include <memory>
#include <string>

namespace launcher {

// Whether the file ends with a ZArchive footer (the extension doesn't matter).
bool IsZArchive(const std::filesystem::path& path);

std::unique_ptr<Source> OpenZArchive(const std::filesystem::path& path, std::string& error);

}  // namespace launcher
