// Host textures: BC7 compression on a worker thread and the registrations the
// texture cache looks up.

#include "renderer/host_textures.h"

#include "base/hash.h"
#include "base/log.h"
#include "renderer/state.h"
#include "renderer/texture_encoding.h"


#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <utility>

namespace renderer::host_textures {


namespace {

// Physical page of a guest address (the 0xE0000000 view is a page on).
uint32_t PageOf(uint32_t address) {
  uint32_t physical = address & 0x1FFFFFFF;
  if (address >= 0xE0000000) {
    physical += 0x1000;
  }
  return (physical & 0x1FFFFFFF) >> 12;
}

struct Job {
  uint64_t serial = 0;
  GameTexture texture;
  Source source;
  std::string name;
};

struct Registered {
  std::shared_ptr<const replaced::Entry> entry;
  std::shared_ptr<const replaced::Image> image;
  uint32_t data_size = 0;
};

std::mutex g_mutex;
std::condition_variable g_wake;
std::deque<Job> g_jobs;
// The newest submission's serial by page; a job whose serial isn't it is
// dropped.
std::map<uint32_t, uint64_t> g_wanted;
std::map<uint32_t, Registered> g_registered;  // by page
std::vector<uint32_t> g_changed;
uint64_t g_next_serial = 1;
std::atomic<uint64_t> g_generation{0};

bool Wanted(uint32_t page, uint64_t serial) {
  std::lock_guard lock(g_mutex);
  auto it = g_wanted.find(page);
  return it != g_wanted.end() && it->second == serial;
}

// Halves RGBA pixels, averaging each 2 x 2.
std::vector<uint8_t> Halve(const std::vector<uint8_t>& pixels, uint32_t width, uint32_t height) {
  const uint32_t w = width / 2, h = height / 2;
  std::vector<uint8_t> out(size_t(w) * h * 4);
  for (uint32_t y = 0; y < h; y++) {
    const uint8_t* row0 = &pixels[size_t(2 * y) * width * 4];
    const uint8_t* row1 = row0 + size_t(width) * 4;
    uint8_t* to = &out[size_t(y) * w * 4];
    for (uint32_t x = 0; x < w; x++) {
      for (uint32_t c = 0; c < 4; c++) {
        const uint32_t sum = row0[8 * x + c] + row0[8 * x + 4 + c] + row1[8 * x + c] +
                             row1[8 * x + 4 + c];
        to[4 * x + c] = uint8_t((sum + 2) / 4);
      }
    }
  }
  return out;
}

// One level's blocks, rows of blocks shared out between threads. False if
// the job was dropped meanwhile.
bool EncodeLevel(const std::vector<uint8_t>& pixels, uint32_t width, uint32_t height,
                 uint8_t* out, uint32_t page, uint64_t serial) {
  const uint32_t blocks_x = width / 4, blocks_y = height / 4;
  std::atomic<uint32_t> next_row{0};
  std::atomic<bool> dropped{false};
  auto work = [&] {
    for (uint32_t by; (by = next_row.fetch_add(1)) < blocks_y;) {
      if (by % 64 == 0 && !Wanted(page, serial)) {
        dropped = true;
      }
      if (dropped) {
        return;
      }
      for (uint32_t bx = 0; bx < blocks_x; bx++) {
        uint8_t block[64];
        for (uint32_t j = 0; j < 4; j++) {
          std::memcpy(block + 16 * j, &pixels[(size_t(4 * by + j) * width + 4 * bx) * 4], 16);
        }
        texture_encoding::EncodeBC7(block, out + (size_t(by) * blocks_x + bx) * 16);
      }
    }
  };
  // Half the cores, leaving the game's and the renderer's threads theirs.
  const uint32_t helpers = std::clamp(std::thread::hardware_concurrency() / 2, 1u, 8u) - 1;
  std::vector<std::thread> threads;
  for (uint32_t i = 0; i < helpers; i++) {
    threads.emplace_back(work);
  }
  work();
  for (std::thread& t : threads) {
    t.join();
  }
  return !dropped;
}

void Run(Job& job) {
  const uint32_t page = PageOf(job.texture.address);
  if (!Wanted(page, job.serial)) {
    return;
  }
  const auto start = std::chrono::steady_clock::now();
  auto image = std::make_shared<replaced::Image>();
  image->format = gpu::Format::kBC7;
  image->block_width = image->block_height = 4;
  image->bytes_per_block = 16;
  image->width = job.source.width;
  image->height = job.source.height;
  std::vector<uint8_t> pixels = std::move(job.source.pixels);
  uint32_t width = job.source.width, height = job.source.height;
  image->levels = 0;
  while (true) {
    const size_t size = size_t(width / 4) * (height / 4) * 16;
    image->level_offsets.push_back(image->data.size());
    image->level_sizes.push_back(size);
    image->data.resize(image->data.size() + size);
    if (!EncodeLevel(pixels, width, height, image->data.data() + image->level_offsets.back(),
                     page, job.serial)) {
      return;
    }
    image->levels++;
    // The next level's sides must stay multiples of 4.
    if (width <= job.source.smallest_width || width % 8 != 0 || height % 8 != 0) {
      break;
    }
    pixels = Halve(pixels, width, height);
    width /= 2;
    height /= 2;
  }
  const double ms =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

  auto entry = std::make_shared<replaced::Entry>();
  entry->page = page;
  entry->guest_format = job.texture.format;
  entry->width = job.texture.width;
  entry->height = job.texture.height;
  entry->data_hash = job.texture.data_hash;
  entry->hash_size = job.texture.data_size;
  entry->offset = job.serial;  // tells registrations apart (SameReplacement)
  entry->full_width = image->width;
  entry->full_height = image->height;
  entry->levels = image->levels;
  entry->name = job.name;
  const uint32_t levels = image->levels;
  {
    std::lock_guard lock(g_mutex);
    auto it = g_wanted.find(page);
    if (it == g_wanted.end() || it->second != job.serial) {
      return;
    }
    g_registered[page] = {std::move(entry), std::move(image), job.texture.data_size};
    g_changed.push_back(page);
    g_generation.fetch_add(1, std::memory_order_relaxed);
  }
  SBX_LOG_INFO("renderer: {} at {:08X}: {}x{} BC7, {} levels, in {:.0f} ms", job.name,
               job.texture.address, job.source.width, job.source.height, levels, ms);
}

// One worker thread, started with the first submission, joined at exit.
class Worker {
 public:
  void Start() {
    std::call_once(started_, [this] { thread_ = std::thread([this] { Loop(); }); });
  }
  ~Worker() {
    {
      std::lock_guard lock(g_mutex);
      stop_ = true;
      g_wanted.clear();  // a job running stops at its next check
    }
    g_wake.notify_all();
    if (thread_.joinable()) {
      thread_.join();
    }
  }

 private:
  void Loop() {
    while (true) {
      Job job;
      {
        std::unique_lock lock(g_mutex);
        g_wake.wait(lock, [this] { return stop_ || !g_jobs.empty(); });
        if (stop_) {
          return;
        }
        job = std::move(g_jobs.front());
        g_jobs.pop_front();
      }
      Run(job);
    }
  }
  std::once_flag started_;
  std::thread thread_;
  bool stop_ = false;
};

Worker g_worker;

}  // namespace

void Submit(const GameTexture& texture, Source source, std::string name) {
  const uint32_t page = PageOf(texture.address);
  {
    std::lock_guard lock(g_mutex);
    const uint64_t serial = g_next_serial++;
    g_wanted[page] = serial;
    if (g_registered.erase(page)) {
      g_changed.push_back(page);
      g_generation.fetch_add(1, std::memory_order_relaxed);
    }
    // Jobs for this page not started yet are dropped now.
    std::erase_if(g_jobs, [&](const Job& j) { return PageOf(j.texture.address) == page; });
    g_jobs.push_back({serial, texture, std::move(source), std::move(name)});
  }
  g_worker.Start();
  g_wake.notify_one();
}

void Forget(uint32_t address) {
  const uint32_t page = PageOf(address);
  std::lock_guard lock(g_mutex);
  g_wanted.erase(page);
  std::erase_if(g_jobs, [&](const Job& j) { return PageOf(j.texture.address) == page; });
  if (g_registered.erase(page)) {
    g_changed.push_back(page);
    g_generation.fetch_add(1, std::memory_order_relaxed);
  }
}

std::shared_ptr<const replaced::Entry> Match(uint8_t* base, const uint32_t fetch[6]) {
  if (g_generation.load(std::memory_order_relaxed) == 0) {
    return nullptr;  // nothing made yet
  }
  uint32_t page, format, width, height;
  if (!replaced::GameTexture(fetch, page, format, width, height)) {
    return nullptr;
  }
  std::shared_ptr<const replaced::Entry> entry;
  uint32_t data_size = 0;
  {
    std::lock_guard lock(g_mutex);
    auto it = g_registered.find(page);
    if (it == g_registered.end()) {
      return nullptr;
    }
    entry = it->second.entry;
    data_size = it->second.data_size;
  }
  if (entry->guest_format != format || entry->width != width || entry->height != height) {
    return nullptr;
  }
  if (base && base::Hash64(PhysicalHostAddress(base, page << 12), data_size) != entry->data_hash) {
    return nullptr;
  }
  return entry;
}

std::shared_ptr<const replaced::Image> ImageOf(const replaced::Entry& entry) {
  std::lock_guard lock(g_mutex);
  auto it = g_registered.find(entry.page);
  if (it == g_registered.end() || it->second.entry.get() != &entry) {
    return nullptr;
  }
  return it->second.image;
}

std::vector<uint32_t> TakeChanged() {
  std::lock_guard lock(g_mutex);
  return std::exchange(g_changed, {});
}

uint64_t Generation() { return g_generation.load(std::memory_order_relaxed); }

}  // namespace renderer::host_textures
