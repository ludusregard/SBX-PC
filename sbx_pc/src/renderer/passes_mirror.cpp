// The GPU's mirrors of guest memory that draws read vertices and indices
// from: copying ranges in, index ranges, and the checks on both.

#include "renderer/passes_state.h"
#include "renderer/frame_costs.h"

#include "base/log.h"
#include "base/settings.h"

#include <format>

SBX_SETTING_DECLARE(bool, native_renderer_log_details);  // renderer/renderer.cpp
SBX_SETTING_BOOL(native_renderer_device_mirror, true, "Renderer", "Caching",
                 "Vertex and index data in GPU memory, copied in as it changes (off: read "
                 "from system memory). Takes effect when the renderer starts.");

namespace renderer {

namespace {

// The lowest and highest of `count` indices as the GPU reads them, leaving
// out the restart index (all ones) when `skip_restart`; {UINT32_MAX, 0} if
// none. Plain loops so the compiler vectorizes them.
template <typename T, typename Swap>
std::pair<uint32_t, uint32_t> IndexRangeOf(const uint8_t* data, uint32_t count, bool skip_restart,
                                           Swap swap) {
  constexpr T kRestart = T(~T(0));
  T low = kRestart, high = 0;
  if (skip_restart) {
    // The restart index is the type's largest value, so it never lowers the
    // minimum; it's left out of the maximum.
    for (uint32_t i = 0; i < count; i++) {
      T value;
      std::memcpy(&value, data + sizeof(T) * i, sizeof(T));
      value = swap(value);
      low = std::min(low, value);
      high = std::max(high, value == kRestart ? T(0) : value);
    }
    if (low == kRestart) {
      return {UINT32_MAX, 0};  // only restarts
    }
  } else {
    for (uint32_t i = 0; i < count; i++) {
      T value;
      std::memcpy(&value, data + sizeof(T) * i, sizeof(T));
      value = swap(value);
      low = std::min(low, value);
      high = std::max(high, value);
    }
  }
  if (!count) {
    return {UINT32_MAX, 0};
  }
  return {low, high};
}

}  // namespace

namespace passes {

std::pair<uint32_t, uint32_t> IndexRange(const uint8_t* data, uint32_t count, bool index_32bit,
                                         uint32_t endian, bool skip_restart) {
  if (!index_32bit) {
    if (endian == uint32_t(guest_gpu::Endian::k8in16)) {
      return IndexRangeOf<uint16_t>(data, count, skip_restart,
                                    [](uint16_t v) { return uint16_t(__builtin_bswap16(v)); });
    }
    return IndexRangeOf<uint16_t>(data, count, skip_restart, [](uint16_t v) { return v; });
  }
  switch (guest_gpu::Endian(endian)) {
    case guest_gpu::Endian::k8in32:
      return IndexRangeOf<uint32_t>(data, count, skip_restart,
                                    [](uint32_t v) { return __builtin_bswap32(v); });
    case guest_gpu::Endian::k8in16:
      return IndexRangeOf<uint32_t>(data, count, skip_restart, [](uint32_t v) {
        return ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
      });
    case guest_gpu::Endian::k16in32:
      return IndexRangeOf<uint32_t>(data, count, skip_restart,
                                    [](uint32_t v) { return (v << 16) | (v >> 16); });
    default:
      return IndexRangeOf<uint32_t>(data, count, skip_restart, [](uint32_t v) { return v; });
  }
}

}  // namespace passes

bool Passes::State::CreateGuestMemoryMirror() {
  mirrors.resize(frames_in_flight);
  for (GuestMirror& mirror : mirrors) {
    if (!CreateGuestMemoryMirror(mirror)) {
      return false;
    }
  }
  SBX_LOG_INFO_IF(native_renderer_log_details,
                  "renderer: {} guest memory mirrors of {} MB", mirrors.size(),
                  kPhysicalMemorySize >> 20);
  // device_mirror: every mirror gets its GPU-memory copy, or none does.
  const bool wanted = SBX_GET(native_renderer_device_mirror);
  bool all = wanted;
  for (GuestMirror& mirror : mirrors) {
    all = all && mirror.device;
  }
  if (!all) {
    for (GuestMirror& mirror : mirrors) {
      if (mirror.device) {
        gpu_memory::Freed(gpu_memory::Kind::kMirror, mirror.device->allocated());
        gpu::DestroyAndClear(gpu_device, mirror.device);
      }
      mirror.dirty.clear();
    }
  }
  SBX_LOG_INFO("renderer: vertex and index data read from {}",
               all      ? std::format("GPU memory ({} copies of {} MB, updated as written)",
                                      mirrors.size(), kMirrorSize >> 20)
               : wanted ? std::string("system memory (no GPU memory for a copy)")
                        : std::string("system memory (native_renderer_device_mirror off)"));
  return true;
}

bool Passes::State::CreateGuestMemoryMirror(GuestMirror& mirror) {
  mirror.buffer = gpu_device->CreateBuffer(
      {kMirrorSize, gpu::kBufferStorage | gpu::kBufferIndex | gpu::kBufferCopySource,
       gpu::Memory::kUpload, "guest memory mirror"});
  if (!mirror.buffer) {
    SBX_LOG_ERROR("renderer: no host-visible memory for the guest memory mirror");
    return false;
  }
  gpu_memory::Allocated(gpu_memory::Kind::kMirror, mirror.buffer->allocated());
  mirror.mapped = mirror.buffer->mapped();
  if (SBX_GET(native_renderer_device_mirror)) {
    mirror.device = gpu_device->CreateBuffer(
        {kMirrorSize, gpu::kBufferStorage | gpu::kBufferIndex | gpu::kBufferCopyDest,
         gpu::Memory::kDevice, "guest memory mirror (GPU)"});
    if (mirror.device) {
      gpu_memory::Allocated(gpu_memory::Kind::kMirror, mirror.device->allocated());
      // All of it at the first frame: the GPU copy starts as the mirror is.
      mirror.Written(0, kMirrorSize);
    }
  }
  uint32_t* rectangles = reinterpret_cast<uint32_t*>(mirror.mapped + kRectangleIndices);
  for (uint32_t i = 0; i < kBuiltinPrimitives; i++) {
    if (i) {
      *rectangles++ = UINT32_MAX;
    }
    for (uint32_t j = 0; j < 4; j++) {
      *rectangles++ = i << 2 | j;
    }
  }
  uint32_t* quads = reinterpret_cast<uint32_t*>(mirror.mapped + kQuadIndices);
  for (uint32_t i = 0; i < kBuiltinPrimitives; i++) {
    for (uint32_t j : {0u, 1u, 2u, 0u, 2u, 3u}) {
      *quads++ = 4 * i + j;
    }
  }
  return true;
}

void Passes::State::Mirror(uint8_t* base, uint32_t address, uint32_t size, bool index,
                           uint64_t newest) {
  if (!size || address >= kPhysicalMemorySize) {
    return;
  }
  if (size > kPhysicalMemorySize - address) {
    size = kPhysicalMemorySize - address;
    newest = kNewestUnknown;  // asked of a larger range
  }
  uint64_t key = (uint64_t(address) << 32) | size;
  if (check_mirror) {
    uint64_t hash = base::Hash64(PhysicalHostAddress(base, address), size);
    auto [it, added] = mirrored_hashes.try_emplace(key, hash);
    if (!added && it->second != hash) {
      it->second = hash;
      stats.mirror_rewritten++;
      stats.mirror_rewritten_bytes += size;
      if (!stats.mirror_rewritten_sample_size) {
        stats.mirror_rewritten_sample_address = address;
        stats.mirror_rewritten_sample_size = size;
      }
    }
  }
  if (log_index_ranges) {
    index_range_counts.mirror_calls++;
  }
  if (!mirrored.insert(key).second) {
    if (log_index_ranges) {
      index_range_counts.mirror_repeats++;
    }
    return;  // already copied this frame
  }
  if (Buffers_Logging()) {
    Buffers_OnMirror(address, size, index);
  }
  if (Buffers_LogPhysicalWrites()) {
    Buffers_OnDrawnRange(address, size, index);
  }
  if (check_late_writes) {
    // Hashed again at the end of the frame.
    copied_ranges.push_back({address, size, base::Hash64(PhysicalHostAddress(base, address), size),
                             index, current_vertex_shader});
  }
  if (check_clobbers) {
    CheckClobbers(base, address, size, index);
  }
  if (check_mirror_frames) {
    uint64_t hash = base::Hash64(PhysicalHostAddress(base, address), size);
    auto [it, added] = range_history.try_emplace(key, RangeHistory{hash, 0, index});
    if (added) {
      mirror_new_bytes += size;
    } else if (it->second.hash != hash) {
      it->second.hash = hash;
      it->second.changes++;
      mirror_changed_bytes += size;
    }
    if (!index) {
      mirror_vertex_bytes += size;
    }
  }
  if (mirror_by_tick) {
    // The mirror has memcpy's writes as of the last logic pass's list (with
    // mirror_to_both, as of this frame's start). verify_mirror counts drawn
    // ranges missing a write (comparing with guest memory is slow).
    if (!verify_mirror) {
      return;
    }
    stats.mirror_checked++;
    uint32_t end = address + size;
    auto it = std::lower_bound(
        front_missing.begin(), front_missing.end(),
        std::make_pair(address > front_missing_longest ? address - front_missing_longest : 0, 0u));
    for (; it != front_missing.end() && it->first < end; ++it) {
      if (it->second <= address) {
        continue;
      }
      bool render_only = !Renderer_ReplayingLogicList();
      by_tick.stale[render_only]++;
      by_tick.stale_bytes[render_only] += size;
      stats.mirror_stale++;
      stats.mirror_stale_bytes += size;
      if (by_tick.stale_lines) {
        by_tick.stale_lines--;
        SBX_LOG_INFO("renderer: mirror by tick: frame {}, {} list: {} range {:08X} ({} "
                     "bytes) misses a write to {:08X}-{:08X}",
                     by_tick.frames, render_only ? "a render-only pass's" : "a logic pass's",
                     index ? "index" : "vertex", address, size, it->first, it->second);
      }
      break;
    }
    return;
  }
  // Only what memcpy wrote since this mirror last got the range: vertex and
  // index data has no other writer.
  GuestMirror& mirror = mirrors[frame];
  if (!copy_all) {
    auto [it, added] = mirror.copied.try_emplace(key, 0);
    if (log_index_ranges && !added) {
      // No write taken since the copy: the answer is known without the lookup.
      index_range_counts.newest_asked++;
      Buffers_NewestWrite(address, size);
      if (Buffers_Sequence() == it->second) {
        index_range_counts.nothing_taken++;
      }
    }
    if (!added && (newest != kNewestUnknown ? newest : Buffers_NewestWrite(address, size)) <=
                      it->second) {
      stats.mirror_skipped_bytes += size;
      // Slow: the mirror is uncached memory.
      if (verify_mirror &&
          (stats.mirror_checked++,
           std::memcmp(mirror.mapped + address, PhysicalHostAddress(base, address), size))) {
        stats.mirror_stale++;
        stats.mirror_stale_bytes += size;
        if (!stats.mirror_stale_sample_size) {
          stats.mirror_stale_sample_address = address;
          stats.mirror_stale_sample_size = size;
          stats.mirror_stale_sample_index = index;
        }
      }
      return;
    }
    it->second = Buffers_Sequence();
  }
  std::memcpy(mirror.mapped + address, PhysicalHostAddress(base, address), size);
  mirror.Written(address, size);
  stats.mirrored_bytes += size;
  g_frame_costs.mirror_bytes += size;
}

void Passes::State::MirrorByTickFrameStart(uint8_t* base) {
  by_tick.frames++;
  mirror_taken.clear();
  Buffers_TakeMirrorWrites(mirror_taken);
  for (auto& pending : mirror_pending) {
    pending.insert(pending.end(), mirror_taken.begin(), mirror_taken.end());
  }
  // The back mirror: no frame in flight reads it. Its last reader finished
  // (this slot's fence was waited on) as long as the front changed in an
  // earlier frame than this one.
  uint32_t back = front_mirror ^ 1;
  auto apply = [&](uint32_t m) {
    for (auto [start, end] : mirror_pending[m]) {
      end = std::min(end, kPhysicalMemorySize);
      if (start < end) {
        std::memcpy(mirrors[m].mapped + start, PhysicalHostAddress(base, start), end - start);
        mirrors[m].Written(start, end - start);
        by_tick.writes++;
        by_tick.bytes += end - start;
        g_frame_costs.mirror_bytes += end - start;
      }
    }
    mirror_pending[m].clear();
  };
  apply(back);
  // mirror_to_both: the front too. Frames in flight read it, but no write
  // was seen landing in data a frame drew around it
  // (--native_renderer_log_physical_writes). Not with tick replay on: frames
  // between ticks draw from the front as the tick left it, so its writes wait
  // until it is the back again.
  if (mirror_to_both && subtick::TickReplay_Mode() != subtick::TickReplayMode::kOn) {
    apply(front_mirror);
  }
  if (Renderer_ReplayingLogicList()) {
    front_mirror = back;
    by_tick.swaps++;
  }
  front_missing.clear();
  front_missing_longest = 0;
  for (auto [start, end] : verify_mirror ? mirror_pending[front_mirror]
                                          : std::vector<std::pair<uint32_t, uint32_t>>{}) {
    end = std::min(end, kPhysicalMemorySize);
    if (start < end) {
      front_missing.emplace_back(start, end);
      front_missing_longest = std::max(front_missing_longest, end - start);
    }
  }
  std::sort(front_missing.begin(), front_missing.end());
}

void Passes::State::CopyMirrorsToDevice(gpu::CommandList* uploads) {
  // Ranges closer than this are copied as one: the bytes between are the
  // same on both sides (every write into the mirror is in `dirty`).
  constexpr uint64_t kJoinGap = 4096;
  bool copied = false;
  for (GuestMirror& mirror : mirrors) {
    if (!mirror.device || mirror.dirty.empty()) {
      continue;
    }
    std::sort(mirror.dirty.begin(), mirror.dirty.end());
    mirror_copies.clear();
    for (auto [start, end] : mirror.dirty) {
      end = std::min<uint64_t>(end, kMirrorSize);
      if (start >= end) {
        continue;
      }
      if (!mirror_copies.empty() &&
          start <= mirror_copies.back().src_offset + mirror_copies.back().size + kJoinGap) {
        gpu::BufferCopy& last = mirror_copies.back();
        last.size = std::max(last.size, end - last.src_offset);
      } else {
        mirror_copies.push_back({start, start, end - start});
      }
    }
    mirror.dirty.clear();
    for (const gpu::BufferCopy& copy : mirror_copies) {
      device_mirror_bytes += copy.size;
      g_frame_costs.mirror_gpu_bytes += copy.size;
    }
    device_mirror_copies += mirror_copies.size();
    g_frame_costs.mirror_gpu_copies += uint32_t(mirror_copies.size());
    uploads->CopyBuffer(mirror.buffer, mirror.device, mirror_copies);
    copied = true;
  }
  if (copied) {
    // Before the frame's index and vertex reads (the uploads' list is
    // submitted first, in the same submission).
    uploads->Barrier(gpu::kSyncTransfer, gpu::kSyncAll, {}, gpu::kAccessTransferWrite,
                     gpu::kAccessMemoryRead);
  }
}

std::pair<uint32_t, uint32_t> Passes::State::DrawIndexRange(uint8_t* base, uint32_t address,
                                                            uint32_t count, bool index_32bit,
                                                            uint32_t endian, bool skip_restart) {
  if (!cache_index_ranges) {
    return IndexRange(PhysicalHostAddress(base, address), count, index_32bit, endian,
                      skip_restart);
  }
  uint64_t key = IndexRangeCache::Key(address, count, index_32bit, endian, skip_restart);
  IndexRangeCache::Entry& entry = index_cache.Find(key);
  std::pair<uint32_t, uint32_t> range;
  if (entry.key && entry.frame != mirror_frames) {
    draw_index_newest = Buffers_NewestWrite(address, count * (index_32bit ? 4 : 2));
  }
  if (entry.key && (entry.frame == mirror_frames || draw_index_newest <= entry.sequence)) {
    entry.frame = mirror_frames;
    range = {entry.low, entry.high};
    return range;
  }
  // Writes not yet taken get later sequences, so the entry is scanned again
  // once they are.
  uint64_t sequence = Buffers_Sequence();
  range = IndexRange(PhysicalHostAddress(base, address), count, index_32bit, endian,
                     skip_restart);
  if (!entry.key) {
    index_cache.Added();
  }
  entry = {key, sequence, mirror_frames, range.first, range.second};
  return range;
}

void Passes::State::CountIndexRange(uint32_t address, uint32_t count, bool index_32bit,
                                    uint32_t endian, bool skip_restart, uint32_t low,
                                    uint32_t high) {
  IndexRangeCounts& c = index_range_counts;
  c.scans++;
  c.indices += count;
  // A draw's count is far below 2^28, leaving room for the format.
  uint64_t key = (uint64_t(address) << 32) | (count & 0x0FFFFFFFu) |
                 (uint64_t(index_32bit) << 28) | (uint64_t(endian & 3) << 29) |
                 (uint64_t(skip_restart) << 31);
  uint64_t newest = Buffers_NewestWrite(address, count * (index_32bit ? 4 : 2));
  auto [it, added] = index_ranges_seen.try_emplace(
      key, IndexRangeSeen{Buffers_Sequence(), low, high, mirror_frames});
  if (added) {
    c.first++;
    c.distinct++;
    return;
  }
  IndexRangeSeen& seen = it->second;
  if (seen.frame == mirror_frames) {
    c.same_frame++;
  } else {
    c.distinct++;
  }
  if (newest > seen.sequence) {
    c.written++;
  } else {
    c.unchanged++;
    c.unchanged_indices += count;
    if (seen.low != low || seen.high != high) {
      if (!c.mismatched++) {
        uint32_t sample[] = {address, count, seen.low, seen.high, low, high};
        std::copy(std::begin(sample), std::end(sample), c.mismatch_sample);
      }
    }
  }
  seen = IndexRangeSeen{Buffers_Sequence(), low, high, mirror_frames};
}

void Passes::State::CheckClobbers(uint8_t* base, uint32_t address, uint32_t size, bool index) {
  // Overlapping earlier ranges: bytes differing from guest memory now are
  // about to be replaced under their draws.
  clobber_copies++;
  uint32_t end = address + size;
  uint32_t from = address > clobber_longest ? address - clobber_longest : 0;
  const uint8_t* mirror = draw_mirror().mapped;
  const uint8_t* guest = PhysicalHostAddress(base, 0);
  for (auto it = clobber_ranges.lower_bound(from);
       it != clobber_ranges.end() && it->first < end; ++it) {
    uint32_t lo = std::max(address, it->first), hi = std::min(end, it->second.end);
    if (lo >= hi || !std::memcmp(mirror + lo, guest + lo, hi - lo)) {
      continue;
    }
    uint32_t differing = 0, first = 0;
    for (uint32_t a = lo; a < hi; a++) {
      if (mirror[a] != guest[a]) {
        first = differing++ ? first : a;
      }
    }
    clobbers++;
    clobbered_bytes += differing;
    clobbers_by_shaders[{it->second.vertex_shader, it->second.pixel_shader, current_vertex_shader,
                         current_pixel_shader}]++;
    if (clobber_sample.empty()) {
      clobber_sample = std::format(
          "{} {:08X}-{:08X} of vs {:016X} ps {:016X} by {} {:08X}-{:08X} of vs {:016X} ps "
          "{:016X}: {} bytes differ from {:08X}",
          it->second.index ? "index" : "vertex", it->first, it->second.end,
          it->second.vertex_shader, it->second.pixel_shader, index ? "index" : "vertex", address,
          end, current_vertex_shader, current_pixel_shader, differing, first);
    }
  }
  clobber_ranges.insert({address, {end, index, current_vertex_shader, current_pixel_shader}});
  clobber_longest = std::max(clobber_longest, size);
}

void Passes::set_cache_index_ranges(bool cache) {
  state_->cache_index_ranges = cache;
}

void Passes::set_log_index_ranges(bool log) {
  state_->log_index_ranges = log;
}

std::string Passes::TakeIndexRanges() {
  State::IndexRangeCounts& c = state_->index_range_counts;
  double frames = double(std::max<uint64_t>(c.frames, 1));
  double scans = double(std::max<uint64_t>(c.scans, 1));
  double asked = double(std::max<uint64_t>(c.newest_asked, 1));
  std::string text = std::format(
      "index ranges: {:.1f} scans a frame ({:.0f} indices), {:.1f} distinct; of the scans, "
      "first seen {:.1f}%, seen earlier this frame {:.1f}%, written by memcpy since last "
      "scanned {:.1f}%, unchanged {:.1f}% ({:.0f} indices a frame), unchanged with another "
      "result {}; memcpy writes taken {:.1f} a frame; mirror: {:.1f} calls a frame, {:.1f}% "
      "already copied this frame, {:.1f} asked whether written, {:.1f}% of those with no "
      "write taken since the copy; {} ranges known",
      c.scans / frames, c.indices / frames, c.distinct / frames, 100.0 * c.first / scans,
      100.0 * c.same_frame / scans, 100.0 * c.written / scans, 100.0 * c.unchanged / scans,
      c.unchanged_indices / frames, c.mismatched, c.writes / frames, c.mirror_calls / frames,
      100.0 * c.mirror_repeats / double(std::max<uint64_t>(c.mirror_calls, 1)),
      c.newest_asked / frames, 100.0 * c.nothing_taken / asked,
      state_->index_ranges_seen.size());
  if (c.mismatched) {
    const uint32_t* m = c.mismatch_sample;
    text += std::format(" (e.g. {:08X} x{}: {}-{} kept, {}-{} scanned)", m[0], m[1], m[2], m[3],
                        m[4], m[5]);
  }
  uint64_t frame_sequence = c.frame_sequence;
  c = {};
  c.frame_sequence = frame_sequence;
  return text;
}

void Passes::set_copy_all(bool copy_all) {
  state_->copy_all = copy_all;
}

void Passes::set_mirror_to_both(bool to_both) {
  state_->mirror_to_both = to_both;
}

void Passes::set_mirror_by_tick(bool by_tick) {
  State& s = *state_;
  if (by_tick && s.mirrors.size() != 2) {
    SBX_LOG_WARN("renderer: mirror by tick needs two mirrors, not {}: off",
                 s.mirrors.size());
    return;
  }
  s.mirror_by_tick = by_tick;
  if (by_tick) {
    Buffers_CollectMirrorWrites();
  }
}

std::string Passes::TakeMirrorByTick() {
  State& s = *state_;
  if (!s.mirror_by_tick) {
    return {};
  }
  State::MirrorByTickStats& b = s.by_tick;
  std::string text = std::format(
      "{} frames, {} swaps; {} writes applied ({:.1f} MB); drawn ranges missing a write: {} in "
      "logic passes' lists ({:.2f} MB), {} in render-only passes' ({:.2f} MB)",
      b.frames, b.swaps, b.writes, b.bytes / 1048576.0, b.stale[0], b.stale_bytes[0] / 1048576.0,
      b.stale[1], b.stale_bytes[1] / 1048576.0);
  if (!s.mirrors.empty() && s.mirrors[0].device) {
    text += std::format("; copied to GPU memory: {} ranges ({:.1f} MB)", s.device_mirror_copies,
                        s.device_mirror_bytes / 1048576.0);
    s.device_mirror_copies = s.device_mirror_bytes = 0;
  }
  b.frames = b.swaps = b.writes = b.bytes = 0;
  b.stale[0] = b.stale[1] = b.stale_bytes[0] = b.stale_bytes[1] = 0;
  return text;
}

void Passes::set_verify_mirror(bool verify) {
  state_->verify_mirror = verify;
}

void Passes::set_check_mirror_frames(bool check) {
  state_->check_mirror_frames = check;
}

std::string Passes::TakeMirrorChanges() {
  State& s = *state_;
  std::vector<std::pair<uint64_t, State::RangeHistory>> changed;
  uint64_t bytes = 0;
  for (auto& [key, history] : s.range_history) {
    if (history.changes) {
      changed.emplace_back(key, history);
      bytes += key & 0xFFFFFFFF;
      history.changes = 0;
    }
  }
  std::sort(changed.begin(), changed.end(),
            [](const auto& a, const auto& b) { return a.second.changes > b.second.changes; });
  double frames = double(std::max<uint64_t>(s.mirror_frames, 1));
  std::string text = std::format(
      "per frame {:.2f} MB copied with changed contents, {:.2f} MB of ranges new, vertex "
      "buffers {:.2f} MB copied but {:.2f} MB within the draws' vertices; {} of {} ranges "
      "changed ({:.1f} MB)",
      s.mirror_changed_bytes / 1048576.0 / frames, s.mirror_new_bytes / 1048576.0 / frames,
      s.mirror_vertex_bytes / 1048576.0 / frames, s.used_vertex_bytes / 1048576.0 / frames,
      changed.size(), s.range_history.size(), bytes / 1048576.0);
  s.mirror_frames = s.mirror_changed_bytes = s.mirror_new_bytes = s.mirror_vertex_bytes =
      s.used_vertex_bytes = 0;
  for (size_t i = 0; i < changed.size() && i < 12; i++) {
    text += std::format("; {} {:08X} {} bytes x{}", changed[i].second.index ? "index" : "vertex",
                        uint32_t(changed[i].first >> 32), uint32_t(changed[i].first),
                        changed[i].second.changes);
  }
  return text;
}

void Passes::set_check_late_writes(bool check) {
  state_->check_late_writes = check;
}

std::string Passes::TakeLateWrites() {
  State& s = *state_;
  std::string text = std::format("{} of {} copied ranges changed by the end of the frame",
                                 s.late_written, s.late_checked);
  if (!s.late_sample.empty()) {
    text += ", e.g. " + s.late_sample + "; by vertex shader:";
    for (const auto& [shader, count] : s.late_by_shader) {
      text += std::format(" {:016X} x{}", shader, count);
    }
  }
  s.late_written = s.late_checked = 0;
  s.late_by_shader.clear();
  s.late_sample.clear();
  return text;
}

void Passes::set_check_clobbers(bool check) {
  state_->check_clobbers = check;
}

std::string Passes::TakeClobbers() {
  State& s = *state_;
  std::string text =
      std::format("{} of {} copies changed bytes an earlier copy this frame put in the mirror "
                  "({} bytes)",
                  s.clobbers, s.clobber_copies, s.clobbered_bytes);
  if (!s.clobber_sample.empty()) {
    text += ", e.g. " + s.clobber_sample + "; by shaders (earlier vs/ps, then vs/ps):";
    std::vector<std::pair<uint64_t, std::array<uint64_t, 4>>> pairs;
    for (const auto& [shaders, count] : s.clobbers_by_shaders) {
      pairs.push_back({count, shaders});
    }
    std::sort(pairs.rbegin(), pairs.rend());
    for (size_t i = 0; i < std::min<size_t>(pairs.size(), 12); i++) {
      const auto& [count, k] = pairs[i];
      text += std::format(" {:08X}/{:08X} by {:08X}/{:08X} x{};", k[0] >> 32, k[1] >> 32,
                          k[2] >> 32, k[3] >> 32, count);
    }
  }
  s.clobbers = s.clobbered_bytes = s.clobber_copies = 0;
  s.clobbers_by_shaders.clear();
  s.clobber_sample.clear();
  return text;
}

void Passes::set_check_mirror(bool check) {
  state_->check_mirror = check;
}

}  // namespace renderer
