// The image map in the engine (see image_map.h).

#include "system/image_map.h"

#include <format>

namespace sbx::image_map {

bool Fits(const launcher::ImageMap& map, uint32_t image_base, uint32_t image_size, uint32_t code_base,
          uint32_t code_size, std::string& error) {
  if (map.base != image_base || map.image_size != image_size) {
    error = std::format("the file's image is {:08X} + {:X}, the game's {:08X} + {:X}", map.base, map.image_size,
                        image_base, image_size);
    return false;
  }
  for (const launcher::ImageSection& s : map.sections) {
    const uint64_t end = uint64_t(s.start) + s.size;
    if (s.start < image_base || end > uint64_t(image_base) + image_size) {
      error = "section " + s.name + " isn't in the image";
      return false;
    }
    if (s.start < uint64_t(code_base) + code_size && end > code_base) {
      error = "section " + s.name + " overlaps the code";
      return false;
    }
  }
  return true;
}

}  // namespace sbx::image_map
