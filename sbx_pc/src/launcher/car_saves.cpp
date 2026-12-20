// Addon cars in saves and replays (see car_saves.h).

#include "launcher/car_saves.h"

#include "base/hash.h"

#include <algorithm>
#include <cstring>

namespace launcher::car_saves {

namespace {

constexpr char kSidecarMagic[4] = {'S', 'B', 'X', 'C'};
constexpr char kReplayMagic[4] = {'S', 'B', 'X', 'R'};
constexpr uint32_t kVersion = 1;

// The save is big-endian.
uint32_t Be32(std::span<const uint8_t> b, uint32_t at) {
  return uint32_t(b[at]) << 24 | uint32_t(b[at + 1]) << 16 | uint32_t(b[at + 2]) << 8 | b[at + 3];
}
void SetBe32(std::span<uint8_t> b, uint32_t at, uint32_t v) {
  b[at] = uint8_t(v >> 24);
  b[at + 1] = uint8_t(v >> 16);
  b[at + 2] = uint8_t(v >> 8);
  b[at + 3] = uint8_t(v);
}
int16_t Be16(std::span<const uint8_t> b, uint32_t at) { return int16_t(uint16_t(b[at] << 8 | b[at + 1])); }
void SetBe16(std::span<uint8_t> b, uint32_t at, int16_t v) {
  b[at] = uint8_t(uint16_t(v) >> 8);
  b[at + 1] = uint8_t(v);
}

uint32_t NodeNext(uint32_t node) { return kGarageList + 4 * node; }
uint32_t NodeSlot(uint32_t node) { return kGarageList + 4 * node + 2; }
uint32_t CarAt(uint32_t slot) { return kGarageCars + kSavedCarBytes * slot; }
uint32_t ResultAt(uint32_t k) { return kResultCarIds + kResultBytes * k; }
uint32_t RecordAt(uint32_t index) {
  return kRecordCarIds + kRecordBytes * (index / kRecordEntries) + kRecordEntryBytes * (index % kRecordEntries);
}

// The garage list's nodes in order (at most 50; a broken list stops).
std::vector<uint32_t> ListNodes(std::span<const uint8_t> save) {
  std::vector<uint32_t> nodes;
  const int32_t count = Be16(save, kGarageCount);
  int32_t node = Be16(save, kGarageHead);
  while (node >= 0 && node < int32_t(kGarageSlots) && int32_t(nodes.size()) < count &&
         std::find(nodes.begin(), nodes.end(), uint32_t(node)) == nodes.end()) {
    nodes.push_back(uint32_t(node));
    node = Be16(save, NodeNext(uint32_t(node)));
  }
  return nodes;
}

// Little-endian writer and reader for the sidecar's own files.
class Writer {
 public:
  void U8(uint8_t v) { bytes.push_back(v); }
  void U32(uint32_t v) {
    for (int i = 0; i < 4; ++i) bytes.push_back(uint8_t(v >> (8 * i)));
  }
  void U64(uint64_t v) {
    U32(uint32_t(v));
    U32(uint32_t(v >> 32));
  }
  void Text(const std::string& s) {
    U32(uint32_t(s.size()));
    bytes.insert(bytes.end(), s.begin(), s.end());
  }
  void Bytes(const std::vector<uint8_t>& b) {
    U32(uint32_t(b.size()));
    bytes.insert(bytes.end(), b.begin(), b.end());
  }
  std::vector<uint8_t> bytes;
};

class Reader {
 public:
  explicit Reader(std::span<const uint8_t> b) : b_(b) {}
  bool ok() const { return ok_; }
  uint8_t U8() { return Take(1) ? b_[at_ - 1] : 0; }
  uint32_t U32() {
    if (!Take(4)) return 0;
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v |= uint32_t(b_[at_ - 4 + i]) << (8 * i);
    return v;
  }
  uint64_t U64() {
    const uint64_t low = U32();
    return low | uint64_t(U32()) << 32;
  }
  std::string Text() {
    const uint32_t n = U32();
    if (n > 256 || !Take(n)) {
      ok_ = false;
      return {};
    }
    return std::string(reinterpret_cast<const char*>(b_.data() + at_ - n), n);
  }
  std::vector<uint8_t> Bytes() {
    const uint32_t n = U32();
    if (n > 65536 || !Take(n)) {
      ok_ = false;
      return {};
    }
    return std::vector<uint8_t>(b_.begin() + (at_ - n), b_.begin() + at_);
  }
  // A count of entries at least `each` bytes long that still fit.
  uint32_t Count(size_t each) {
    const uint32_t n = U32();
    if (n > (b_.size() - std::min(at_, b_.size())) / each) {
      ok_ = false;
      return 0;
    }
    return n;
  }

 private:
  bool Take(size_t n) {
    if (!ok_ || b_.size() - at_ < n) {
      ok_ = false;
      return false;
    }
    at_ += n;
    return true;
  }
  std::span<const uint8_t> b_;
  size_t at_ = 0;
  bool ok_ = true;
};

void WriteRefs(Writer& w, const std::vector<SidecarRef>& refs) {
  w.U32(uint32_t(refs.size()));
  for (const SidecarRef& r : refs) {
    w.U32(r.index);
    w.Text(r.key);
    w.U64(r.hash);
  }
}

void ReadRefs(Reader& r, std::vector<SidecarRef>& refs) {
  const uint32_t n = r.Count(16);
  for (uint32_t i = 0; i < n && r.ok(); ++i) {
    SidecarRef ref;
    ref.index = r.U32();
    ref.key = r.Text();
    ref.hash = r.U64();
    refs.push_back(std::move(ref));
  }
}

}  // namespace

uint64_t StockHash(std::span<const uint8_t> save) { return base::Hash64(save.data(), save.size()); }

std::vector<uint8_t> WriteSidecar(const Sidecar& s) {
  Writer w;
  w.bytes.assign(std::begin(kSidecarMagic), std::end(kSidecarMagic));
  w.U32(kVersion);
  w.U64(s.stock_hash);
  w.U32(uint32_t(s.cars.size()));
  for (const SidecarCar& c : s.cars) {
    w.Text(c.key);
    w.U64(c.hash);
    w.U32(c.place);
    w.U8(c.selected ? 1 : 0);
    w.Bytes(c.record);
  }
  WriteRefs(w, s.results);
  WriteRefs(w, s.records);
  w.U32(uint32_t(s.unlocks.size()));
  for (const SidecarUnlock& u : s.unlocks) {
    w.Text(u.key);
    w.U8(u.unlocked ? 1 : 0);
  }
  return w.bytes;
}

bool ReadSidecar(std::span<const uint8_t> bytes, Sidecar& s, std::string& error) {
  s = {};
  if (bytes.size() < 16 || std::memcmp(bytes.data(), kSidecarMagic, 4) != 0) {
    error = "not an SBX sidecar save";
    return false;
  }
  Reader r(bytes.subspan(4));
  if (r.U32() != kVersion) {
    error = "a sidecar save of another version";
    return false;
  }
  s.stock_hash = r.U64();
  const uint32_t cars = r.Count(21);
  for (uint32_t i = 0; i < cars && r.ok(); ++i) {
    SidecarCar c;
    c.key = r.Text();
    c.hash = r.U64();
    c.place = r.U32();
    c.selected = r.U8() != 0;
    c.record = r.Bytes();
    if (c.record.size() != kSavedCarBytes) {
      error = "a garage car's record isn't 1,964 bytes";
      return false;
    }
    s.cars.push_back(std::move(c));
  }
  ReadRefs(r, s.results);
  ReadRefs(r, s.records);
  const uint32_t unlocks = r.Count(5);
  for (uint32_t i = 0; i < unlocks && r.ok(); ++i) {
    SidecarUnlock u;
    u.key = r.Text();
    u.unlocked = r.U8() != 0;
    s.unlocks.push_back(std::move(u));
  }
  if (!r.ok()) {
    error = "the sidecar save is cut short";
    s = {};
    return false;
  }
  return true;
}

void SplitSave(std::span<const uint8_t> live, const Resolver& resolver, const Sidecar& parked,
               std::vector<uint8_t>& stock, Sidecar& sidecar) {
  stock.assign(live.begin(), live.end());
  sidecar = {};
  const std::span<uint8_t> out(stock);
  std::string key;
  uint64_t hash = 0;
  int32_t base_id = 0;
  // Garage cars: taken out of the list from the last, so the places stay.
  const std::vector<uint32_t> nodes = ListNodes(live);
  const uint32_t selected = Be32(live, kGarageSelected);
  uint32_t new_selected = selected;
  for (size_t p = nodes.size(); p-- > 0;) {
    const uint32_t slot = uint32_t(Be16(live, NodeSlot(nodes[p])));
    if (slot >= kGarageSlots) {
      continue;
    }
    const int32_t id = int32_t(Be32(live, CarAt(slot) + kSavedCarId));
    if (!resolver.addon_of(id, key, hash, base_id)) {
      continue;
    }
    SidecarCar car{key, hash, uint32_t(p), p == selected, {}};
    car.record.assign(live.begin() + CarAt(slot), live.begin() + CarAt(slot) + kSavedCarBytes);
    sidecar.cars.insert(sidecar.cars.begin(), std::move(car));
    // Unlink the node: the one before it (or the head) skips it; it goes on the free list.
    const int16_t next = Be16(out, NodeNext(nodes[p]));
    if (p == 0) {
      SetBe16(out, kGarageHead, next);
    } else {
      SetBe16(out, NodeNext(nodes[p - 1]), next);
    }
    SetBe16(out, NodeNext(nodes[p]), Be16(out, kGarageFreeHead));
    SetBe16(out, kGarageFreeHead, int16_t(nodes[p]));
    SetBe16(out, kGarageCount, int16_t(Be16(out, kGarageCount) - 1));
    std::fill(out.begin() + CarAt(slot), out.begin() + CarAt(slot) + kSavedCarBytes, uint8_t(0));
    if (p == selected) {
      new_selected = 0;
    } else if (p < selected && new_selected > 0) {
      new_selected -= 1;
    }
  }
  if (new_selected != selected) {
    SetBe32(out, kGarageSelected, new_selected);
  }
  // The last results and course records: the base car's id in the stock file.
  for (uint32_t k = 0; k < kResults; ++k) {
    const int32_t id = int32_t(Be32(live, ResultAt(k)));
    if (resolver.addon_of(id, key, hash, base_id)) {
      sidecar.results.push_back({k, key, hash});
      SetBe32(out, ResultAt(k), uint32_t(base_id));
    }
  }
  for (uint32_t i = 0; i < kRecordGroups * kRecordEntries; ++i) {
    const int32_t id = int32_t(Be32(live, RecordAt(i)));
    if (resolver.addon_of(id, key, hash, base_id)) {
      sidecar.records.push_back({i, key, hash});
      SetBe32(out, RecordAt(i), uint32_t(base_id));
    }
  }
  // Parked cars stay as they were read (their places after the live ones).
  for (const SidecarCar& car : parked.cars) {
    sidecar.cars.push_back(car);
    sidecar.cars.back().selected = false;
  }
  sidecar.stock_hash = StockHash(stock);
}

void MergeSave(std::span<uint8_t> save, const Sidecar& sidecar, const Resolver& resolver, Sidecar& parked,
               MergeReport& report) {
  parked = {};
  report = {};
  const bool same_stock = StockHash(save) == sidecar.stock_hash;
  for (const SidecarCar& car : sidecar.cars) {
    const int32_t id = resolver.id_of(car.key);
    const int16_t count = Be16(save, kGarageCount);
    const int16_t free_node = Be16(save, kGarageFreeHead);
    if (id < 0 || count >= int16_t(kGarageSlots) || free_node < 0 || free_node >= int16_t(kGarageSlots)) {
      parked.cars.push_back(car);
      report.parked += id < 0 ? 1 : 0;
      report.no_room += id < 0 ? 0 : 1;
      continue;
    }
    // Linked in at its place (or the end), as the game's FixedList::Link.
    const std::vector<uint32_t> nodes = ListNodes(save);
    const uint32_t place = std::min<uint32_t>(car.place, uint32_t(nodes.size()));
    SetBe16(save, kGarageFreeHead, Be16(save, NodeNext(uint32_t(free_node))));
    if (place == 0) {
      SetBe16(save, NodeNext(uint32_t(free_node)), Be16(save, kGarageHead));
      SetBe16(save, kGarageHead, free_node);
    } else {
      SetBe16(save, NodeNext(uint32_t(free_node)), Be16(save, NodeNext(nodes[place - 1])));
      SetBe16(save, NodeNext(nodes[place - 1]), free_node);
    }
    SetBe16(save, kGarageCount, int16_t(count + 1));
    const uint32_t slot = uint32_t(Be16(save, NodeSlot(uint32_t(free_node))));
    if (slot < kGarageSlots) {
      std::copy(car.record.begin(), car.record.end(), save.begin() + CarAt(slot));
      SetBe32(save, CarAt(slot) + kSavedCarId, uint32_t(id));
    }
    const uint32_t selected = Be32(save, kGarageSelected);
    if (car.selected) {
      SetBe32(save, kGarageSelected, place);
    } else if (place <= selected && count > 0) {
      SetBe32(save, kGarageSelected, selected + 1);
    }
    report.cars += 1;
  }
  report.stock_changed = !same_stock && (!sidecar.results.empty() || !sidecar.records.empty());
  // Results and records only into the file they were taken from.
  if (!report.stock_changed) {
    for (const SidecarRef& r : sidecar.results) {
      const int32_t id = resolver.id_of(r.key);
      if (id >= 0 && r.index < kResults) {
        SetBe32(save, ResultAt(r.index), uint32_t(id));
        report.results += 1;
      }
    }
    for (const SidecarRef& r : sidecar.records) {
      const int32_t id = resolver.id_of(r.key);
      if (id >= 0 && r.index < kRecordGroups * kRecordEntries) {
        SetBe32(save, RecordAt(r.index), uint32_t(id));
        report.records += 1;
      }
    }
  }
  parked.unlocks = sidecar.unlocks;
}

namespace {

// Each car word of a replay: its racer (or 1000 + k) and offset.
template <typename F>
void ForEachReplayCar(F&& f) {
  for (uint32_t k = 0; k < 4; ++k) {
    f(kReplayHeaderKey + k, kReplayHeaderCars + 4 * k);
  }
  for (uint32_t n = 0; n < kReplayRacers; ++n) {
    f(n, kReplayRacerCars + kReplayRacerBytes * n);
  }
}

uint32_t ReplayCarOffset(uint32_t racer) {
  return racer >= kReplayHeaderKey ? kReplayHeaderCars + 4 * (racer - kReplayHeaderKey)
                                   : kReplayRacerCars + kReplayRacerBytes * racer;
}

}  // namespace

void SplitReplay(std::span<const uint8_t> live, const Resolver& resolver, std::vector<uint8_t>& stock,
                 std::vector<ReplayKey>& keys) {
  stock.assign(live.begin(), live.end());
  keys.clear();
  if (live.size() != kReplayBytes) {
    return;
  }
  ForEachReplayCar([&](uint32_t racer, uint32_t at) {
    std::string key;
    uint64_t hash = 0;
    int32_t base_id = 0;
    if (resolver.addon_of(int32_t(Be32(live, at)), key, hash, base_id)) {
      keys.push_back({racer, key, hash});
      SetBe32(stock, at, uint32_t(base_id));
    }
  });
}

bool MergeReplay(std::span<uint8_t> replay, const std::vector<ReplayKey>& keys, const Resolver& resolver,
                 std::string& missing) {
  if (replay.size() != kReplayBytes) {
    return keys.empty();
  }
  std::vector<std::pair<uint32_t, int32_t>> writes;
  for (const ReplayKey& k : keys) {
    const int32_t id = resolver.id_of(k.key);
    if (id < 0 || (resolver.hash_of && resolver.hash_of(k.key) != k.hash) ||
        (k.racer >= kReplayRacers && (k.racer < kReplayHeaderKey || k.racer >= kReplayHeaderKey + 4))) {
      missing = k.key;
      return false;
    }
    writes.emplace_back(ReplayCarOffset(k.racer), id);
  }
  for (const auto& [at, id] : writes) {
    SetBe32(replay, at, uint32_t(id));
  }
  return true;
}

std::vector<uint8_t> WriteReplayKeys(const std::vector<ReplayKey>& keys) {
  Writer w;
  w.bytes.assign(std::begin(kReplayMagic), std::end(kReplayMagic));
  w.U32(kVersion);
  w.U32(uint32_t(keys.size()));
  for (const ReplayKey& k : keys) {
    w.U32(k.racer);
    w.Text(k.key);
    w.U64(k.hash);
  }
  return w.bytes;
}

bool ReadReplayKeys(std::span<const uint8_t> bytes, std::vector<ReplayKey>& keys, std::string& error) {
  keys.clear();
  if (bytes.size() < 12 || std::memcmp(bytes.data(), kReplayMagic, 4) != 0) {
    error = "not an SBX replay key file";
    return false;
  }
  Reader r(bytes.subspan(4));
  if (r.U32() != kVersion) {
    error = "a replay key file of another version";
    return false;
  }
  const uint32_t n = r.Count(16);
  for (uint32_t i = 0; i < n && r.ok(); ++i) {
    ReplayKey k;
    k.racer = r.U32();
    k.key = r.Text();
    k.hash = r.U64();
    keys.push_back(std::move(k));
  }
  if (!r.ok()) {
    error = "the replay key file is cut short";
    keys.clear();
    return false;
  }
  return true;
}

}  // namespace launcher::car_saves
