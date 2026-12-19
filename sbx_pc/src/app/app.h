// SBX PC's own program (app/main.cpp), built with the CMake option
// SBX_OWN_MAIN (the cut's step 6): SBX's main(), with no ReXGlue app or
// runtime made. What other files ask of it.

#pragma once

#include <filesystem>
#include <string>

namespace app {

// The folder the saves live in (the files layer's content root): the
// profile's save folder with --profile (base/paths.h), else the one ReXGlue's
// app used, "Shutokou Battle X" in the user's Documents folder on Windows, in
// $XDG_DATA_HOME (else ~/.local/share) on Linux.
std::filesystem::path UserDataRoot();

// The window's title: the game's name and SBX PC's version.
std::string WindowTitle();

// Ends the program from any thread: the main thread's loop stops as when the
// window closes.
void Quit();

}  // namespace app
