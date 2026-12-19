// The vinyl sheet's host path: the host copy at sheet_resolution, drawn on a
// thread of its own, and the sheet compressed on the host (vinyl_sheet.h).

#include "game/vinyl_sheet.h"

#include "base/hash.h"
#include "base/log.h"
#include "base/settings.h"
#include "game/guest_types.h"
#include "guest/memory.h"
#include "renderer/buffers.h"
#include "renderer/host_textures.h"
#include "renderer/texture_encoding.h"

#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <utility>

SBX_SETTING_BOOL(native_vinyl_sheet, false, "Overrides", "Renderer",
                 "The vinyl sheet compressed on the host: BC7 for drawing, at sheet_resolution.");
SBX_SETTING_STRING(sheet_resolution, "1x", "Graphics", "Renderer/Game Buffers",
                   "The vinyl and sticker sheet: 1x, 2x or 4x its size, for sheets made after.");

namespace game::vinyl_sheet {

namespace {

using guest::At;
using guest::u32_be;

constexpr uint32_t kVinylCompress = 0x820ECCC8;  // Vinyl::Compress, the writer for the renderer.
constexpr uint32_t kLargestSide = 16384;          // the largest texture side drawn

// What the copy's thread does, in order.
struct Job {
  enum Kind { kStart, kDraw, kFinish, kDrop } kind = kDraw;
  uint32_t sheet = 0;
  uint64_t copy = 0;  // which copy of the sheet
  // kStart: the sheet's pixels so far, and the copy's scale.
  std::vector<uint32_t> pixels;
  uint32_t width = 0, height = 0, scale = 1;
  // kDraw.
  std::function<void(Canvas&)> draw;
  // kFinish: the game texture the copy is drawn for.
  renderer::host_textures::GameTexture texture;
};

std::mutex g_mutex;
std::condition_variable g_wake;
std::deque<Job> g_jobs;
// Copies still being drawn, by the sheet's pixels' address.
std::map<uint32_t, uint64_t> g_copying;
// Game textures whose copy is queued to finish (Forget cancels it).
std::set<uint32_t> g_finishing;
uint64_t g_next_copy = 1;

uint32_t Scale() {
  const std::string& value = SBX_GET(sheet_resolution);
  return value == "4x" ? 4 : value == "2x" ? 2 : 1;
}

// R, G, B, A bytes of an ARGB word.
void ToRGBA(uint32_t argb, uint8_t* out) {
  out[0] = uint8_t(argb >> 16);
  out[1] = uint8_t(argb >> 8);
  out[2] = uint8_t(argb);
  out[3] = uint8_t(argb >> 24);
}

// A block's bytes in the texture's endianness (the format's bits 6-7).
void ToGuestEndian(uint8_t block[16], uint32_t format) {
  switch ((format >> 6) & 3) {
    case 1:  // 8 in 16
      for (int i = 0; i < 16; i += 2) {
        std::swap(block[i], block[i + 1]);
      }
      break;
    case 2:  // 8 in 32
      for (int i = 0; i < 16; i += 4) {
        std::swap(block[i], block[i + 3]);
        std::swap(block[i + 1], block[i + 2]);
      }
      break;
    case 3:  // 16 in 32
      for (int i = 0; i < 16; i += 4) {
        std::swap(block[i], block[i + 2]);
        std::swap(block[i + 1], block[i + 3]);
      }
      break;
    default:
      break;
  }
}

renderer::host_textures::Source SourceOf(const uint32_t* argb, uint32_t width, uint32_t height,
                                         uint32_t sheet_width) {
  renderer::host_textures::Source source;
  source.width = width;
  source.height = height;
  source.pixels.resize(size_t(width) * height * 4);
  for (size_t i = 0; i < size_t(width) * height; i++) {
    ToRGBA(argb[i], &source.pixels[4 * i]);
  }
  // Mips down to the sheet's own size: never minified more than the game's.
  source.smallest_width = sheet_width;
  return source;
}

// Hands the host texture to the renderer unless its game texture went first.
void Submit(const renderer::host_textures::GameTexture& texture,
            renderer::host_textures::Source source) {
  std::lock_guard lock(g_mutex);
  if (g_finishing.erase(texture.address)) {
    renderer::host_textures::Submit(texture, std::move(source), "vinyl sheet");
  }
}

struct Copy {
  uint64_t copy = 0;
  Canvas canvas;
};

void Run(Job& job, std::map<uint32_t, Copy>& copies) {
  auto it = copies.find(job.sheet);
  const bool held = it != copies.end() && it->second.copy == job.copy;
  switch (job.kind) {
    case Job::kStart: {
      Copy& copy = copies[job.sheet];
      copy.copy = job.copy;
      Canvas& canvas = copy.canvas;
      canvas.scale = job.scale;
      canvas.width = job.width * job.scale;
      canvas.height = job.height * job.scale;
      canvas.pixels.assign(size_t(canvas.width) * canvas.height, 0);
      // Each of the sheet's pixels a scale x scale square.
      for (uint32_t y = 0; y < canvas.height; y++) {
        const uint32_t* row = &job.pixels[size_t(y / job.scale) * job.width];
        uint32_t* to = &canvas.pixels[size_t(y) * canvas.width];
        for (uint32_t x = 0; x < canvas.width; x++) {
          to[x] = row[x / job.scale];
        }
      }
      break;
    }
    case Job::kDraw:
      if (held) {
        job.draw(it->second.canvas);
      }
      break;
    case Job::kFinish:
      if (held) {
        Canvas canvas = std::move(it->second.canvas);
        copies.erase(it);
        Submit(job.texture,
               SourceOf(canvas.pixels.data(), canvas.width, canvas.height, job.texture.width));
      }
      break;
    case Job::kDrop:
      if (held) {
        copies.erase(it);
      }
      break;
  }
}

// The copies' thread, started with the first copy, joined at exit.
class Worker {
 public:
  void Start() {
    std::call_once(started_, [this] { thread_ = std::thread([this] { Loop(); }); });
  }
  ~Worker() {
    {
      std::lock_guard lock(g_mutex);
      stop_ = true;
    }
    g_wake.notify_all();
    if (thread_.joinable()) {
      thread_.join();
    }
  }

 private:
  void Loop() {
    std::map<uint32_t, Copy> copies;  // this thread's only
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
        // A draw for a copy dropped since it was queued isn't run.
        if (job.kind == Job::kDraw) {
          auto it = g_copying.find(job.sheet);
          if (it == g_copying.end() || it->second != job.copy) {
            bool finishing = false;
            for (const Job& later : g_jobs) {
              finishing |= later.kind == Job::kFinish && later.sheet == job.sheet &&
                           later.copy == job.copy;
            }
            if (!finishing) {
              continue;
            }
          }
        }
      }
      Run(job, copies);
    }
  }
  std::once_flag started_;
  std::thread thread_;
  bool stop_ = false;
};

Worker g_worker;

void Queue(Job job) {
  g_jobs.push_back(std::move(job));
  g_wake.notify_one();
}

}  // namespace

bool On() { return SBX_GET(native_vinyl_sheet); }

bool StartCopy(uint32_t sheet, uint32_t width, uint32_t height) {
  if (!On() || sheet == 0) {
    return false;
  }
  {
    std::lock_guard lock(g_mutex);
    if (g_copying.count(sheet)) {
      return true;
    }
  }
  const uint32_t scale = Scale();
  if (scale == 1 || !CanCompress(width, height) || width * scale > kLargestSide ||
      height * scale > kLargestSide) {
    return false;
  }
  Job job;
  job.kind = Job::kStart;
  job.sheet = sheet;
  job.width = width;
  job.height = height;
  job.scale = scale;
  job.pixels.resize(size_t(width) * height);
  const u32_be* from = At<u32_be>(sheet);
  for (size_t i = 0; i < job.pixels.size(); i++) {
    job.pixels[i] = from[i];
  }
  g_worker.Start();
  std::lock_guard lock(g_mutex);
  job.copy = g_next_copy++;
  g_copying[sheet] = job.copy;
  Queue(std::move(job));
  return true;
}

void QueueDraw(uint32_t sheet, std::function<void(Canvas&)> draw) {
  std::lock_guard lock(g_mutex);
  auto it = g_copying.find(sheet);
  if (it == g_copying.end()) {
    return;
  }
  Job job;
  job.kind = Job::kDraw;
  job.sheet = sheet;
  job.copy = it->second;
  job.draw = std::move(draw);
  Queue(std::move(job));
}

void Forget(uint32_t data) {
  if (data == 0) {
    return;
  }
  std::lock_guard lock(g_mutex);
  if (auto it = g_copying.find(data); it != g_copying.end()) {
    Job job;
    job.kind = Job::kDrop;
    job.sheet = data;
    job.copy = it->second;
    g_copying.erase(it);
    Queue(std::move(job));
  }
  g_finishing.erase(data);
  renderer::host_textures::Forget(data);
}

namespace {

// How many of the `wanted` bytes from `address` are in committed, readable
// guest memory (all of them on ReXGlue's memory, which maps everything), and
// where they are in host memory. A physical view's address is read in
// physical memory itself: on the console every view sees all of it, while in
// SBX's memory a view's page can be left without access by a region another
// owner made there before (the sheet is locked read-only, so its pixels come
// through the 0xC0000000 view, which the sheet wasn't made through).
uint64_t ReadableBytes(uint32_t address, uint64_t wanted, const uint8_t** host) {
  *host = At<uint8_t>(address);
  guest::Memory* memory = guest::SbxMemory();
  if (memory == nullptr) {
    return wanted;
  }
  if (const uint32_t physical = memory->GetPhysicalAddress(address); physical != 0xFFFFFFFFu) {
    *host = memory->physical_base() + physical;
  }
  uint64_t have = 0;
  while (have < wanted) {
    const uint64_t at = uint64_t(address) + have;
    if (at > 0xFFFFFFFFu) {
      break;
    }
    // A physical view's pages: physical memory's own table (a page made
    // through any view is in it; its protection is physical memory's own).
    uint32_t query = uint32_t(at);
    guest::PageHeap* heap = memory->LookupHeap(query);
    if (const uint32_t physical = memory->GetPhysicalAddress(query); physical != 0xFFFFFFFFu) {
      heap = memory->physical_heap();
      query = physical;
    } else if (*host != At<uint8_t>(address)) {
      break;  // read in physical memory: it ends where the views do
    }
    guest::RegionInfo info;
    if (heap == nullptr || !heap->QueryRegionInfo(query, &info) ||
        (info.state & guest::kPageCommitted) == 0 || (info.protect & guest::kProtectRead) == 0 ||
        info.region_size == 0) {
      break;
    }
    // The run is counted from the start of `at`'s page.
    const uint32_t into_page = query & (heap->page_size() - 1);
    if (info.region_size <= into_page) {
      break;
    }
    have += info.region_size - into_page;
  }
  return have < wanted ? have : wanted;
}

}  // namespace

bool CanCompress(uint32_t width, uint32_t height) {
  return width != 0 && height != 0 && width % 4 == 0 && height % 4 == 0;
}

void Compress(uint32_t sheet, uint32_t pixels_at, uint32_t sheet_pitch, uint32_t width,
              uint32_t height, uint32_t bits, uint32_t pitch, uint32_t format) {
  // The sheet's pixels SBX's memory has: on the console a read past them
  // gives whatever memory follows; here a page no one has made faults.
  const uint64_t wanted = uint64_t(height - 1) * sheet_pitch + uint64_t(width) * 4;
  const uint8_t* source = nullptr;
  const uint64_t readable = ReadableBytes(pixels_at, wanted, &source);
  if (readable < wanted) {
    SBX_LOG_ERROR(
        "vinyl sheet: compress reads {} bytes from {:08X} ({}x{}, pitch {}), only {} are in memory; "
        "the rest read as 0",
        wanted, pixels_at, width, height, sheet_pitch, readable);
  }
  auto pixel = [&](uint32_t x, uint32_t y) -> uint32_t {
    const uint64_t offset = uint64_t(y) * sheet_pitch + uint64_t(x) * 4;
    return offset + 4 <= readable ? uint32_t(*reinterpret_cast<const u32_be*>(source + offset)) : 0u;
  };
  // The game's texture: DXT5 from the sheet's own pixels.
  for (uint32_t by = 0; by < height / 4; by++) {
    for (uint32_t bx = 0; bx < width / 4; bx++) {
      uint8_t pixels[64];
      for (uint32_t j = 0; j < 4; j++) {
        for (uint32_t i = 0; i < 4; i++) {
          ToRGBA(pixel(4 * bx + i, 4 * by + j), pixels + 16 * j + 4 * i);
        }
      }
      uint8_t block[16];
      renderer::texture_encoding::EncodeBC3(pixels, block);
      ToGuestEndian(block, format);
      std::memcpy(At<uint8_t>(bits + by * pitch + 16 * bx), block, 16);
    }
  }
  const uint32_t data_size = pitch * (height / 4);
  renderer::Buffers_RecordWrite(bits, data_size, kVinylCompress);

  renderer::host_textures::GameTexture texture;
  texture.address = bits;
  texture.format = format & 0x3F;
  texture.width = width;
  texture.height = height;
  texture.data_size = data_size;
  texture.data_hash = base::Hash64(At<uint8_t>(bits), data_size);
  const bool page_aligned = (bits & 0xFFF) == 0;

  // The renderer's: the host copy once its draws are done, or the sheet.
  {
    std::lock_guard lock(g_mutex);
    if (auto it = g_copying.find(sheet); it != g_copying.end()) {
      Job job;
      job.kind = page_aligned ? Job::kFinish : Job::kDrop;
      job.sheet = sheet;
      job.copy = it->second;
      job.texture = texture;
      g_copying.erase(it);
      if (page_aligned) {
        g_finishing.insert(bits);
      }
      Queue(std::move(job));
      return;
    }
    if (!page_aligned) {
      return;
    }
    g_finishing.insert(bits);
  }
  std::vector<uint32_t> argb(size_t(width) * height);
  for (uint32_t y = 0; y < height; y++) {
    for (uint32_t x = 0; x < width; x++) {
      argb[size_t(y) * width + x] = pixel(x, y);
    }
  }
  Submit(texture, SourceOf(argb.data(), width, height, width));
}

}  // namespace game::vinyl_sheet
