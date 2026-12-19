// The launcher's window: the games next to it, setting one up from a disc,
// verify, repair and uninstall, the engine's settings, the profiles, and
// starting it. Runs until the window closes; returns the process exit code.

#pragma once

#include <filesystem>

namespace launcher {

int RunWindow(const std::filesystem::path& root);

}  // namespace launcher
