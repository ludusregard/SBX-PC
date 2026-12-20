// The image map in the engine: the game's image data from the launcher's file
// (ASSETS/IMAGE/SBX.image, launcher/image_map.h), which the installer extracts
// from the player's own disc. SBX maps the file's sections into its guest
// memory with their protection, reserves the code range, binds the file's
// import list to SBX's kernel, answers RtlImageXexHeaderField from the file's
// header fields, and starts the main thread at the file's entry point with its
// stack size (guest/kernel/title.cpp). default.xex isn't read at run time.
// With sbx_image_source = tables there's no file: system/tables.h builds the
// map from SBX's layout and the table files.

#pragma once

#include "launcher/image_map.h"

#include <cstdint>
#include <string>

namespace sbx::image_map {

// The file's sections must lie in the image and outside the code range.
bool Fits(const launcher::ImageMap& map, uint32_t image_base, uint32_t image_size, uint32_t code_base,
          uint32_t code_size, std::string& error);

}  // namespace sbx::image_map
