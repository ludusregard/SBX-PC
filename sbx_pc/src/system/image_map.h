// The image map in the engine (--sbx_image_map): the game's image data from
// the launcher's file (ASSETS/IMAGE/SBX.image, launcher/image_map.h), which the
// installer extracts from the player's own disc, in place of the bytes the SDK
// loads from default.xex.
//
//   off    the SDK's loaded image, as before
//   check  compares the file with the loaded image word by word and logs the
//          differences (the import slots the loader binds are expected)
//   on     the same check, then copies the file's sections over the loaded
//          image (the import slots stay as the loader bound them)
//
// What the engine still takes from default.xex with this on: the SDK's loader
// runs as before, for the import binding (the 10 kernel variable slots it
// points at the SDK's kernel variables, and the import thunks it registers in
// its function table), the module record (RtlImageXexHeaderField, the module
// handle at 0x820007CC, the title id), the entry point and stack size it
// starts the main thread with, the pages' protection from the security info,
// and the code bytes it maps (nothing reads them: the code is recompiled or
// native). Step 5 (--sbx_memory) drops it: SBX maps the file's sections into
// its own guest memory with their protection, reserves the code range, binds
// the file's import list to SBX's kernel, answers RtlImageXexHeaderField from
// the file's header fields, and starts the main thread at the file's entry
// point with its stack size. Then default.xex isn't read at run time and the
// launcher stops installing it.

#pragma once

#include "launcher/image_map.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace sbx::image_map {

// After the SDK has loaded default.xex and before the game starts
// (SbxApp::OnPostLoadXexImage). `assets` is the installed content folder.
void OnImageLoaded(const std::filesystem::path& assets);

// --- The parts, on guest memory at `guest_base` (guest address 0) ---

struct Difference {
  uint32_t address;  // a word's, 4-byte aligned
  uint32_t file;     // the word in the file (big-endian, as the game reads it)
  uint32_t loaded;   // the word in memory
};

struct SectionReport {
  std::string name;
  uint32_t start = 0;
  uint32_t size = 0;
  size_t differing_words = 0;  // import slots not counted
};

struct Report {
  std::vector<SectionReport> sections;
  std::vector<Difference> import_slots;  // bound by the loader: expected
  std::vector<Difference> listed;        // the first other differences, by address
  size_t other = 0;                      // all other differing words
};

// The file's sections must lie in the image and outside the code range.
bool Fits(const launcher::ImageMap& map, uint32_t image_base, uint32_t image_size, uint32_t code_base,
          uint32_t code_size, std::string& error);

// Word by word: the file's sections (zeros past each one's stored bytes)
// against memory. Lists up to `max_listed` differences outside import slots.
Report Compare(const launcher::ImageMap& map, const uint8_t* guest_base, size_t max_listed);

// Writes the file's sections over memory, leaving every import slot as it is.
// Memory must be writable there.
void CopySections(const launcher::ImageMap& map, uint8_t* guest_base);

}  // namespace sbx::image_map
