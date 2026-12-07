// The pipelines drawn with in earlier sessions, made again at start on a
// worker thread so draws don't stutter on a driver cache miss (20-100 ms).
// Kept in cache/pipeline_list.bin, appended to as pipelines appear. Stores
// microcode, not translated shaders, since translation can change between
// builds; the back end's own words hold the rest of the state.

#pragma once

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace renderer {

struct PipelineRecord {
  // MicrocodeHash (0: no pixel shader); register counts from SQ_PROGRAM_CNTL.
  uint64_t vertex_hash = 0, pixel_hash = 0;
  uint32_t vertex_num_reg = 0, pixel_num_reg = 0;
  // ShaderCache::Interface's fields.
  uint32_t interpolator_mask = 0;
  uint32_t param_gen_interpolator = UINT32_MAX;
  bool param_gen_point = false;
  bool rectangle_list = false;
  // Back end words: blending, depth, targets...
  std::vector<uint32_t> state;
};

class PipelineList {
 public:
  ~PipelineList();

  // A file of another version or state size is started over.
  void Open(const std::filesystem::path& file, uint32_t state_words);

  const std::vector<PipelineRecord>& records() const { return records_; }

  // Big-endian microcode, or null if the file doesn't hold it.
  const std::vector<uint8_t>* Microcode(uint64_t hash) const;

  // Appends a new pipeline, with each hash's microcode the first time it's
  // seen. pixel_ucode may be null when pixel_hash is 0.
  void Add(const PipelineRecord& record, const uint8_t* vertex_ucode, uint32_t vertex_size,
           const uint8_t* pixel_ucode, uint32_t pixel_size);

 private:
  void Append(uint32_t kind, const std::vector<uint8_t>& payload);

  std::vector<PipelineRecord> records_;
  std::unordered_map<uint64_t, std::vector<uint8_t>> microcode_;
  std::unordered_set<uint64_t> known_;  // the records' hashes
  uint32_t state_words_ = 0;
  std::FILE* file_ = nullptr;
};

}  // namespace renderer
