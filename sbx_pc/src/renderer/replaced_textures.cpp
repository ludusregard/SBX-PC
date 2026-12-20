// The texture library's registrations and DDS loading.

#include "renderer/replaced_textures.h"

#include "base/hash.h"
#include "base/log.h"
#include "base/settings.h"
#include "renderer/state.h"

#include "renderer/gpu_defs.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

// Read once, like hooks/patch_loader.cpp, whose TOCs name the redraws.
SBX_SETTING_DECLARE(bool, patches);  // hooks/patch_loader.cpp
SBX_SETTING_DECLARE(bool, mods);     // hooks/packages.cpp
SBX_SETTING_DECLARE(bool, log_texture_library);  // hooks/texture_library.cpp
SBX_SETTING_BOOL(prefetch_redraws, true, "Renderer", "Caching",
                 "The texture library's redraws read from disk on a worker thread as the game "
                 "loads their textures (off: on the render thread, when first drawn).");

namespace renderer::replaced {


namespace {

std::mutex g_mutex;
std::map<uint32_t, std::shared_ptr<const Entry>> g_entries;  // by page
// By (file, offset), while a texture holds them.
std::map<std::pair<std::filesystem::path, uint64_t>, std::weak_ptr<const Image>> g_images;
// DDS files that couldn't be read, logged once each.
std::set<std::pair<std::filesystem::path, uint64_t>> g_failed;
std::atomic<uint64_t> g_generation{0};
std::set<uint32_t> g_mismatch_logged;
std::vector<uint32_t> g_new_pages;  // for TakeRegistered
std::vector<uint32_t> g_swapped_pages;  // for TakeSwapped
std::set<uint32_t> g_moved_logged;

// Read ahead (--prefetch_redraws): DDS files waiting for the worker, the
// ones it's reading, and those read and held until a texture takes them
// (at most kHeldBytes, each for kHeldTime).
using ImageKey = std::pair<std::filesystem::path, uint64_t>;
std::deque<std::shared_ptr<const Entry>> g_prefetch;
std::set<ImageKey> g_reading;
std::condition_variable g_read_done;
struct HeldImage {
  std::shared_ptr<const Image> image;
  std::chrono::steady_clock::time_point at;
};
std::map<ImageKey, HeldImage> g_held;
uint64_t g_held_bytes = 0;
constexpr uint64_t kHeldBytes = 768ull << 20;
constexpr std::chrono::seconds kHeldTime{60};

// How far from its registered page a texture is looked for. 0: only there
// (the physical page; hooks/texture_library.cpp PhysicalPage). Kept in case
// a texture is drawn from a copy nearby.
constexpr uint32_t kNearPages = 0;
std::atomic<bool> g_last_enabled{true};
std::atomic<bool> g_has_distance_fields{false};

uint32_t LoadLE32(const uint8_t* p) {
  uint32_t v;
  std::memcpy(&v, p, 4);
  return v;  // the host is little-endian
}

// The format and block layout from a DDS header.
bool ParseHeader(const uint8_t* h, size_t size, Image& out, size_t& data_start,
                 std::string& error) {
  if (size < 128 || std::memcmp(h, "DDS ", 4) != 0 || LoadLE32(h + 4) != 124) {
    error = "not a DDS";
    return false;
  }
  out.height = LoadLE32(h + 12);
  out.width = LoadLE32(h + 16);
  out.levels = std::max(LoadLE32(h + 28), 1u);
  uint32_t pf_flags = LoadLE32(h + 80);
  uint32_t four_cc = LoadLE32(h + 84);
  data_start = 128;
  auto block = [&](gpu::Format format, uint32_t bytes) {
    out.format = format;
    out.block_width = out.block_height = 4;
    out.bytes_per_block = bytes;
  };
  auto plain = [&](gpu::Format format, uint32_t bytes) {
    out.format = format;
    out.block_width = out.block_height = 1;
    out.bytes_per_block = bytes;
  };
  if (pf_flags & 0x4) {  // a FourCC
    if (four_cc == LoadLE32(reinterpret_cast<const uint8_t*>("DXT1"))) {
      block(gpu::Format::kBC1, 8);
    } else if (four_cc == LoadLE32(reinterpret_cast<const uint8_t*>("DXT3"))) {
      block(gpu::Format::kBC2, 16);
    } else if (four_cc == LoadLE32(reinterpret_cast<const uint8_t*>("DXT5"))) {
      block(gpu::Format::kBC3, 16);
    } else if (four_cc == LoadLE32(reinterpret_cast<const uint8_t*>("DX10"))) {
      if (size < 148) {
        error = "DX10 header cut short";
        return false;
      }
      data_start = 148;
      switch (LoadLE32(h + 128)) {  // DXGI_FORMAT
        case 71:  // BC1_UNORM
          block(gpu::Format::kBC1, 8);
          break;
        case 74:  // BC2_UNORM
          block(gpu::Format::kBC2, 16);
          break;
        case 77:  // BC3_UNORM
          block(gpu::Format::kBC3, 16);
          break;
        case 98:  // BC7_UNORM
        case 99:  // BC7_UNORM_SRGB, read as stored like the game's textures
          block(gpu::Format::kBC7, 16);
          break;
        case 28:  // R8G8B8A8_UNORM
          plain(gpu::Format::kR8G8B8A8Unorm, 4);
          break;
        case 87:  // B8G8R8A8_UNORM
          plain(gpu::Format::kB8G8R8A8Unorm, 4);
          break;
        case 11:  // R16G16B16A16_UNORM
          plain(gpu::Format::kR16G16B16A16Unorm, 8);
          break;
        case 10:  // R16G16B16A16_FLOAT
          plain(gpu::Format::kR16G16B16A16Float, 8);
          break;
        default:
          error = "DXGI format " + std::to_string(LoadLE32(h + 128)) + " isn't read";
          return false;
      }
    } else {
      error = "FourCC isn't read";
      return false;
    }
  } else if ((pf_flags & 0x40) && LoadLE32(h + 88) == 32) {  // 32-bit RGB(A)
    uint32_t red = LoadLE32(h + 92);
    if (red == 0x000000FF) {
      plain(gpu::Format::kR8G8B8A8Unorm, 4);
    } else if (red == 0x00FF0000) {
      plain(gpu::Format::kB8G8R8A8Unorm, 4);
    } else {
      error = "32-bit masks aren't read";
      return false;
    }
  } else {
    error = "pixel format isn't read";
    return false;
  }
  if (!out.width || !out.height || out.width > 16384 || out.height > 16384) {
    error = "size out of range";
    return false;
  }
  out.levels = std::min(out.levels, 32 - uint32_t(std::countl_zero(std::max(out.width,
                                                                              out.height))));
  return true;
}

void LayOutLevels(Image& image) {
  size_t at = 0;
  image.level_offsets.clear();
  image.level_sizes.clear();
  for (uint32_t level = 0; level < image.levels; level++) {
    uint32_t w = std::max(image.width >> level, 1u);
    uint32_t h = std::max(image.height >> level, 1u);
    size_t size = size_t((w + image.block_width - 1) / image.block_width) *
                  ((h + image.block_height - 1) / image.block_height) * image.bytes_per_block;
    image.level_offsets.push_back(at);
    image.level_sizes.push_back(size);
    at += size;
  }
}

// The DDS's levels; null with `error` set if it can't be read.
std::shared_ptr<const Image> ReadImage(const Entry& entry, std::string& error) {
  auto image = std::make_shared<Image>();
  std::vector<uint8_t> bytes(size_t(entry.size));
  std::ifstream in(entry.file, std::ios::binary);
  in.seekg(std::streamoff(entry.offset));
  in.read(reinterpret_cast<char*>(bytes.data()), std::streamsize(bytes.size()));
  size_t data_start = 0;
  if (!in) {
    error = "can't read it";
  } else if (ParseHeader(bytes.data(), bytes.size(), *image, data_start, error)) {
    LayOutLevels(*image);
    size_t end = data_start + image->level_offsets.back() + image->level_sizes.back();
    if (end > bytes.size()) {
      error = "its levels run past its size";
    } else {
      image->data.assign(bytes.begin() + ptrdiff_t(data_start), bytes.begin() + ptrdiff_t(end));
    }
  }
  if (image->data.empty()) {
    return nullptr;
  }
  return image;
}

// Under g_mutex: a read's result kept (or its failure noted), logged.
void Keep(const Entry& entry, const ImageKey& key, const std::shared_ptr<const Image>& image,
          const std::string& error, bool ahead) {
  if (!image) {
    g_failed.insert(key);
    SBX_LOG_WARN("texture library: {} in {} (at {}): {}; the game's texture is drawn", entry.name,
                 entry.file.string(), entry.offset, error);
    return;
  }
  SBX_LOG_INFO_IF(log_texture_library,
                  "texture library: {} read {}from {}: {}x{}, {} levels, {:.1f} MB (the game's "
                  "{}x{})",
                  entry.name, ahead ? "ahead " : "", entry.file.filename().string(),
                  image->width, image->height, image->levels, image->data.size() / 1048576.0,
                  entry.width, entry.height);
  g_images[key] = image;
}

// Under g_mutex: held images past their time, then the oldest over the cap.
void TrimHeld() {
  const auto now = std::chrono::steady_clock::now();
  for (auto it = g_held.begin(); it != g_held.end();) {
    if (now - it->second.at > kHeldTime) {
      g_held_bytes -= it->second.image->data.size();
      it = g_held.erase(it);
    } else {
      ++it;
    }
  }
  while (g_held_bytes > kHeldBytes && !g_held.empty()) {
    auto oldest = std::min_element(g_held.begin(), g_held.end(), [](const auto& a, const auto& b) {
      return a.second.at < b.second.at;
    });
    g_held_bytes -= oldest->second.image->data.size();
    g_held.erase(oldest);
  }
}

// One worker reading the registered redraws ahead, started with the first
// registration and joined at exit.
class Prefetcher {
 public:
  void Start() {
    std::call_once(started_, [this] { thread_ = std::thread([this] { Loop(); }); });
  }
  void Wake() { wake_.notify_one(); }
  ~Prefetcher() {
    {
      std::lock_guard lock(g_mutex);
      stop_ = true;
      g_prefetch.clear();
    }
    wake_.notify_all();
    if (thread_.joinable()) {
      thread_.join();
    }
  }

 private:
  void Loop() {
    std::unique_lock lock(g_mutex);
    while (true) {
      wake_.wait(lock, [this] { return stop_ || !g_prefetch.empty(); });
      if (stop_) {
        return;
      }
      std::shared_ptr<const Entry> entry = std::move(g_prefetch.front());
      g_prefetch.pop_front();
      const ImageKey key{entry->file, entry->offset};
      auto it = g_images.find(key);
      if ((it != g_images.end() && !it->second.expired()) || g_failed.count(key) ||
          g_reading.count(key)) {
        continue;
      }
      g_reading.insert(key);
      lock.unlock();
      std::string error;
      std::shared_ptr<const Image> image = ReadImage(*entry, error);
      lock.lock();
      g_reading.erase(key);
      Keep(*entry, key, image, error, true);
      if (image) {
        HeldImage& held = g_held[key];
        g_held_bytes += image->data.size() - (held.image ? held.image->data.size() : 0);
        held = {image, std::chrono::steady_clock::now()};
        TrimHeld();
      }
      g_read_done.notify_all();
    }
  }
  std::once_flag started_;
  std::thread thread_;
  std::condition_variable wake_;
  bool stop_ = false;
};

// After the globals it uses, so it stops before they go.
Prefetcher g_prefetcher;

}  // namespace

bool Enabled() {
  static const bool enabled_at_start = SBX_GET(patches) || SBX_GET(mods);
  bool enabled = enabled_at_start;
  if (g_last_enabled.exchange(enabled, std::memory_order_relaxed) != enabled) {
    g_generation.fetch_add(1, std::memory_order_relaxed);
  }
  return enabled;
}

uint64_t SpriteWords(const Entry& entry) {
  if (entry.spread <= 0.0f) {
    return 0;
  }
  auto fixed = [](float pixels) {
    return uint64_t(std::clamp(pixels, 0.0f, 65535.0f) * 256.0f + 0.5f) & 0xFFFFFF;
  };
  const uint64_t mode = 3 | fixed(entry.spread) << 8;
  const uint64_t strength = uint64_t(std::clamp(entry.glow_strength, 0.0f, 1.0f) * 255.0f + 0.5f);
  const uint64_t glow =
      strength && entry.glow_radius > 0.0f ? strength | fixed(entry.glow_radius) << 8 : 0;
  return mode | glow << 32;
}

bool HasDistanceFields() { return g_has_distance_fields.load(std::memory_order_relaxed); }

namespace {
std::shared_mutex g_effect_mutex;
std::set<uint32_t> g_effect_pages;
std::atomic<bool> g_has_effect_pages{false};
// Bumped with each change, under the lock: a reader's copy is stale then.
std::atomic<uint64_t> g_effect_generation{1};

// A thread's copy of the effect pages, open-addressed (pages are 20 bits,
// so ~0u is free): looked up per texture per draw without the lock.
struct EffectPageCopy {
  static constexpr uint32_t kEmpty = ~0u;
  uint64_t generation = 0;
  std::vector<uint32_t> table;
  static size_t Slot(uint32_t page) { return size_t(page * 0x9E3779B1u); }
  void Fill(const std::set<uint32_t>& pages) {
    size_t size = 16;
    while (size < pages.size() * 2) {
      size *= 2;
    }
    table.assign(size, kEmpty);
    for (uint32_t page : pages) {
      size_t i = Slot(page) & (size - 1);
      while (table[i] != kEmpty) {
        i = (i + 1) & (size - 1);
      }
      table[i] = page;
    }
  }
  bool Has(uint32_t page) const {
    const size_t mask = table.size() - 1;
    for (size_t i = Slot(page) & mask;; i = (i + 1) & mask) {
      if (table[i] == page) {
        return true;
      }
      if (table[i] == kEmpty) {
        return false;
      }
    }
  }
};
}  // namespace

void SetEffectPage(uint32_t page, bool effect) {
  std::unique_lock lock(g_effect_mutex);
  if (effect) {
    g_effect_pages.insert(page);
  } else {
    g_effect_pages.erase(page);
  }
  g_has_effect_pages.store(!g_effect_pages.empty(), std::memory_order_relaxed);
  g_effect_generation.fetch_add(1, std::memory_order_release);
}

bool IsEffectPage(uint32_t page) {
  if (!g_has_effect_pages.load(std::memory_order_relaxed)) {
    return false;
  }
  // The calling thread's copy (the render thread's), made again after a change.
  thread_local EffectPageCopy copy;
  if (g_effect_generation.load(std::memory_order_acquire) != copy.generation) {
    std::shared_lock lock(g_effect_mutex);
    copy.Fill(g_effect_pages);
    copy.generation = g_effect_generation.load(std::memory_order_relaxed);
  }
  return copy.Has(page);
}

bool ReadHeader(const std::filesystem::path& file, uint64_t offset, uint64_t size,
                uint32_t& width, uint32_t& height, uint32_t& levels, std::string& error) {
  uint8_t header[148] = {};
  std::ifstream in(file, std::ios::binary);
  in.seekg(std::streamoff(offset));
  in.read(reinterpret_cast<char*>(header), std::streamsize(std::min<uint64_t>(size, 148)));
  if (!in && in.gcount() < 128) {
    error = "can't read it";
    return false;
  }
  Image image;
  size_t data_start = 0;
  if (!ParseHeader(header, size_t(std::min<uint64_t>(size, 148)), image, data_start, error)) {
    return false;
  }
  LayOutLevels(image);
  if (data_start + image.level_offsets.back() + image.level_sizes.back() > size) {
    error = "its levels run past its size";
    return false;
  }
  width = image.width;
  height = image.height;
  levels = image.levels;
  return true;
}

bool GameTexture(const uint32_t fetch_words[6], uint32_t& page, uint32_t& format, uint32_t& width,
             uint32_t& height) {
  guest_gpu::TextureFetch fetch;
  std::memcpy(&fetch, fetch_words, sizeof(fetch));
  if (fetch.type != guest_gpu::FetchConstantType::kTexture ||
      fetch.dimension != guest_gpu::DataDimension::k2DOrStacked || fetch.stacked) {
    return false;
  }
  page = fetch.base_address & 0x1FFFF;
  format = uint32_t(fetch.format);
  width = fetch.size_2d.width + 1u;
  height = fetch.size_2d.height + 1u;
  return page != 0;
}

uint64_t HashData(const uint8_t* data, uint32_t size) {
  return base::Hash64(data, size);
}

uint64_t HashGuest(uint8_t* base, uint32_t page, uint32_t size) {
  return base::Hash64(PhysicalHostAddress(base, page << 12), size);
}

void Register(Entry entry) {
  uint32_t page = entry.page;
  if (entry.spread > 0.0f) {
    g_has_distance_fields.store(true, std::memory_order_relaxed);
  }
  auto shared = std::make_shared<const Entry>(std::move(entry));
  // Read ahead now that the game has loaded the texture: its first draw
  // then finds the DDS in memory.
  const bool prefetch = SBX_GET(prefetch_redraws) && Enabled() && !shared->file.empty();
  {
    std::lock_guard lock(g_mutex);
    if (prefetch) {
      g_prefetch.push_back(shared);
    }
    g_entries[page] = std::move(shared);
    g_new_pages.push_back(page);
  }
  g_generation.fetch_add(1, std::memory_order_relaxed);
  if (prefetch) {
    g_prefetcher.Start();
    g_prefetcher.Wake();
  }
}

void Unregister(const std::vector<uint32_t>& pages) {
  {
    std::lock_guard lock(g_mutex);
    for (uint32_t page : pages) {
      if (g_entries.erase(page)) {
        g_new_pages.push_back(page);
      }
    }
  }
  g_generation.fetch_add(1, std::memory_order_relaxed);
}

std::shared_ptr<const Entry> Match(uint8_t* base, const uint32_t fetch[6]) {
  if (!Enabled()) {
    return nullptr;
  }
  uint32_t page, format, width, height;
  if (!GameTexture(fetch, page, format, width, height)) {
    return nullptr;
  }
  std::lock_guard lock(g_mutex);
  if (g_entries.empty()) {
    return nullptr;
  }
  // The nearest entry within kNearPages of this format and size whose data
  // matches guest memory.
  std::shared_ptr<const Entry> best;
  uint32_t best_distance = UINT32_MAX;
  auto from = g_entries.lower_bound(page > kNearPages ? page - kNearPages : 0);
  for (auto it = from; it != g_entries.end() && it->first <= page + kNearPages; ++it) {
    const Entry& e = *it->second;
    if (e.guest_format != format || e.width != width || e.height != height) {
      continue;
    }
    uint32_t distance = it->first > page ? it->first - page : page - it->first;
    if (distance >= best_distance) {
      continue;
    }
    if (base && HashGuest(base, page, e.hash_size) != e.data_hash) {
      continue;
    }
    best = it->second;
    best_distance = distance;
  }
  if (best && best_distance && base && g_moved_logged.insert(page).second) {
    SBX_LOG_INFO_IF(log_texture_library,
                    "texture library: {}: drawn from {:08X}, {} pages from where it was registered "
                    "({:08X})",
                    best->name, page << 12, int64_t(page) - int64_t(best->page), best->page << 12);
  }
  if (!best && base && !g_mismatch_logged.count(page)) {
    for (auto it = from; it != g_entries.end() && it->first <= page + kNearPages; ++it) {
      const Entry& e = *it->second;
      if (e.guest_format == format && e.width == width && e.height == height) {
        g_mismatch_logged.insert(page);
        SBX_LOG_WARN("texture library: a texture at {:08X} (format {} {}x{}) is where {}'s game texture "
                     "was ({:08X}) but its data isn't the same; drawn from the guest",
                     page << 12, format, width, height, e.name, e.page << 12);
        break;
      }
    }
  }
  return best;
}

std::shared_ptr<const Image> Load(const Entry& entry) {
  const ImageKey key{entry.file, entry.offset};
  {
    std::unique_lock lock(g_mutex);
    // Being read ahead: waited for rather than read twice.
    g_read_done.wait(lock, [&] { return !g_reading.count(key); });
    if (auto it = g_images.find(key); it != g_images.end()) {
      if (auto image = it->second.lock()) {
        // The texture holds it from here.
        if (auto held = g_held.find(key); held != g_held.end()) {
          g_held_bytes -= held->second.image->data.size();
          g_held.erase(held);
        }
        return image;
      }
    }
    if (g_failed.count(key)) {
      return nullptr;
    }
  }
  std::string error;
  std::shared_ptr<const Image> image = ReadImage(entry, error);
  std::lock_guard lock(g_mutex);
  Keep(entry, key, image, error, false);
  return image;
}

std::vector<uint32_t> TakeRegistered() {
  std::lock_guard lock(g_mutex);
  return std::exchange(g_new_pages, {});
}

void MarkSwapped(const std::vector<uint32_t>& pages) {
  {
    std::lock_guard lock(g_mutex);
    g_swapped_pages.insert(g_swapped_pages.end(), pages.begin(), pages.end());
  }
  g_generation.fetch_add(1, std::memory_order_relaxed);
}

std::vector<uint32_t> TakeSwapped() {
  std::lock_guard lock(g_mutex);
  return std::exchange(g_swapped_pages, {});
}

uint64_t Generation() {
  Enabled();  // a change of the flag counts
  return g_generation.load(std::memory_order_relaxed);
}

}  // namespace renderer::replaced
