// The image map in the engine (see image_map.h).

#include "system/image_map.h"

#include "base/byte_order.h"
#include "base/log.h"
#include "base/settings.h"
#include "launcher/game_data.h"
#include "launcher/hashing.h"
#include "system/tables.h"

#include <rex/image_info.h>
#include <rex/runtime.h>
#include <rex/system/xmemory.h>

#include <algorithm>
#include <cstring>
#include <format>
#include <fstream>
#include <iterator>
#include <unordered_set>

SBX_SETTING_STRING(sbx_image_map, "off", "Overrides", "System",
                   "The game's image data from the installed image map (IMAGE/SBX.image): off, "
                   "check (compare with default.xex's and log the differences) or on (use the "
                   "file's)",
                   sbx::kRestart);

extern const rex::PPCImageInfo PPCImageConfig;

namespace sbx::image_map {
namespace {

// The most differences written to the log.
constexpr size_t kMaxListed = 32;

enum class Mode { kOff, kCheck, kOn };

Mode ReadMode() {
  const std::string& text = SBX_GET(sbx_image_map);
  if (text == "off" || text.empty()) {
    return Mode::kOff;
  }
  if (text == "check") {
    return Mode::kCheck;
  }
  if (text == "on") {
    return Mode::kOn;
  }
  SBX_LOG_WARN("image map: sbx_image_map = \"{}\" isn't off, check or on: off", text);
  return Mode::kOff;
}

using base::LoadBE32;

// The section's byte at `offset`: its stored bytes, then zeros.
uint8_t FileByte(const launcher::ImageSection& s, size_t offset) {
  return offset < s.bytes.size() ? s.bytes[offset] : 0;
}

uint32_t FileWord(const launcher::ImageSection& s, uint32_t address) {
  uint32_t word = 0;
  for (uint32_t i = 0; i < 4; ++i) {
    const uint32_t a = address + i;
    const uint8_t b = a >= s.start && a - s.start < s.size ? FileByte(s, a - s.start) : 0;
    word = word << 8 | b;
  }
  return word;
}

std::unordered_set<uint32_t> ImportSlots(const launcher::ImageMap& map) {
  std::unordered_set<uint32_t> slots;
  for (const launcher::ImageImport& import : map.imports) {
    slots.insert(import.slot & ~3u);
    if (import.thunk != 0) {
      slots.insert(import.thunk & ~3u);
    }
  }
  return slots;
}

bool ReadFile(const std::filesystem::path& path, std::vector<uint8_t>& data) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    return false;
  }
  data.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
  return !file.bad();
}

void LogReport(const launcher::ImageMap& map, const Report& report) {
  for (const SectionReport& s : report.sections) {
    SBX_LOG_INFO("image map: {} {:08X}-{:08X}, {} bytes: {} words differ", s.name, s.start,
                 s.start + s.size, s.size, s.differing_words);
  }
  // The loader points the kernel variable slots at the SDK's variables; the
  // other slots it leaves as loaded.
  for (const Difference& d : report.import_slots) {
    const auto import = std::find_if(map.imports.begin(), map.imports.end(), [&](const launcher::ImageImport& i) {
      return (i.slot & ~3u) == d.address || (i.thunk != 0 && (i.thunk & ~3u) == d.address);
    });
    SBX_LOG_INFO("image map: import {} {:08X} ({} ordinal {}{}): file {:08X}, loaded {:08X}",
                 (import->slot & ~3u) == d.address ? "slot" : "thunk", d.address, import->library,
                 import->ordinal(), import->thunk == 0 ? ", variable" : "", d.file, d.loaded);
  }
  for (const Difference& d : report.listed) {
    SBX_LOG_WARN("image map: {:08X}: file {:08X}, loaded {:08X}", d.address, d.file, d.loaded);
  }
  if (report.other > report.listed.size()) {
    SBX_LOG_WARN("image map: {} more differing words not listed", report.other - report.listed.size());
  }
  if (report.other == 0) {
    SBX_LOG_INFO("image map: the file matches the loaded image ({} import slots bound by the loader)",
                 report.import_slots.size());
  } else {
    SBX_LOG_ERROR("image map: {} words differ from the loaded image outside the import slots", report.other);
  }
}

// Makes the pages under the file's sections writable for the copy and puts
// their protection back after it.
class WritableImage {
 public:
  WritableImage(rex::memory::Memory* memory, const launcher::ImageMap& map) : memory_(memory) {
    for (const launcher::ImageSection& s : map.sections) {
      rex::memory::BaseHeap* heap = memory_->LookupHeap(s.start);
      if (heap == nullptr || s.size == 0) {
        continue;
      }
      const uint32_t page = heap->page_size();
      const uint32_t first = s.start / page * page;
      for (uint32_t a = first; a - first < s.start - first + s.size; a += page) {
        uint32_t protect = 0;
        if (heap->QueryProtect(a, &protect) && (protect & rex::memory::kMemoryProtectWrite) == 0) {
          heap->Protect(a, page, protect | rex::memory::kMemoryProtectWrite);
          pages_.push_back({heap, a, page, protect});
        }
      }
    }
  }
  ~WritableImage() {
    for (const Page& p : pages_) {
      p.heap->Protect(p.address, p.size, p.protect);
    }
  }
  WritableImage(const WritableImage&) = delete;
  WritableImage& operator=(const WritableImage&) = delete;

 private:
  struct Page {
    rex::memory::BaseHeap* heap;
    uint32_t address;
    uint32_t size;
    uint32_t protect;
  };
  rex::memory::Memory* memory_;
  std::vector<Page> pages_;
};

}  // namespace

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

Report Compare(const launcher::ImageMap& map, const uint8_t* guest_base, size_t max_listed) {
  const std::unordered_set<uint32_t> slots = ImportSlots(map);
  Report report;
  for (const launcher::ImageSection& s : map.sections) {
    SectionReport section{s.name, s.start, s.size, 0};
    const uint8_t* memory = guest_base + s.start;
    uint32_t last_word = 0xFFFFFFFF;
    for (uint32_t offset = 0; offset < s.size; ++offset) {
      if (memory[offset] == FileByte(s, offset)) {
        continue;
      }
      const uint32_t word = (s.start + offset) & ~3u;
      if (word == last_word) {
        continue;
      }
      last_word = word;
      const Difference d{word, FileWord(s, word), LoadBE32(guest_base + word)};
      if (slots.count(word) != 0) {
        report.import_slots.push_back(d);
        continue;
      }
      ++section.differing_words;
      ++report.other;
      if (report.listed.size() < max_listed) {
        report.listed.push_back(d);
      }
    }
    report.sections.push_back(std::move(section));
  }
  return report;
}

void CopySections(const launcher::ImageMap& map, uint8_t* guest_base) {
  const std::unordered_set<uint32_t> slots = ImportSlots(map);
  for (const launcher::ImageSection& s : map.sections) {
    uint8_t* memory = guest_base + s.start;
    for (uint32_t offset = 0; offset < s.size; ++offset) {
      if (slots.count((s.start + offset) & ~3u) == 0) {
        memory[offset] = FileByte(s, offset);
      }
    }
  }
}

void OnImageLoaded(const std::filesystem::path& assets) {
  const Mode mode = ReadMode();
  if (mode == Mode::kOff) {
    return;
  }
  const std::filesystem::path path = assets / launcher::kImageMapFile;
  std::vector<uint8_t> data;
  if (!ReadFile(path, data)) {
    SBX_LOG_ERROR("image map: can't read {}: the game runs on default.xex's image", path.string());
    return;
  }
  launcher::ImageMap map;
  std::string error;
  if (!launcher::ReadImageMap(data, map, error) ||
      !Fits(map, uint32_t(PPCImageConfig.image_base), uint32_t(PPCImageConfig.image_size),
            uint32_t(PPCImageConfig.code_base), uint32_t(PPCImageConfig.code_size), error)) {
    SBX_LOG_ERROR("image map: {}: {}: the game runs on default.xex's image", path.string(), error);
    return;
  }
  SBX_LOG_INFO("image map: {} (build {}), {} sections, {} imports, {} header fields", path.string(),
               launcher::ToHex(map.digest), map.sections.size(), map.imports.size(), map.fields.size());

  rex::memory::Memory* memory = rex::Runtime::instance()->memory();
  uint8_t* guest_base = memory->TranslateVirtual<uint8_t*>(0);
  const Report report = Compare(map, guest_base, kMaxListed);
  LogReport(map, report);
  if (mode == Mode::kOn) {
    sbx::tables::ApplyTo(map, assets);
    WritableImage writable(memory, map);
    CopySections(map, guest_base);
    SBX_LOG_INFO("image map: the file's sections are the game's image ({} words replaced)", report.other);
  }
}

}  // namespace sbx::image_map
