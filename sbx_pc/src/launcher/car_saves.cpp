// Addon cars in saves and replays (see car_saves.h).

#include "launcher/car_saves.h"

#include "base/hash.h"
#include "launcher/car_addons.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <set>

namespace launcher::car_saves {

namespace {

constexpr char kSidecarMagic[4] = {'S', 'B', 'X', 'C'};
constexpr char kReplayMagic[4] = {'S', 'B', 'X', 'R'};
constexpr uint32_t kVersion = 2;  // 1: no stand-ins, parts or replay parts (still read)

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

int32_t LevelOf(std::span<const uint8_t> b, uint32_t car, parts::Kind kind) {
  return int32_t(Be32(b, car + kSavedCarSetup + parts::Info(kind).setup_offset));
}
void SetLevel(std::span<uint8_t> b, uint32_t car, parts::Kind kind, int32_t level) {
  SetBe32(b, car + kSavedCarSetup + parts::Info(kind).setup_offset, uint32_t(level));
}

std::string CarName(int32_t id, const std::string& key) {
  if (!key.empty()) {
    return key;
  }
  const std::string_view label = cars::StockCarLabel(id);
  return label.empty() ? "car " + std::to_string(id) : std::string(label);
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
    w.U8(c.stand_in ? 1 : 0);
    w.U32(c.stand_in_slot);
    w.U64(c.stand_in_hash);
  }
  WriteRefs(w, s.results);
  WriteRefs(w, s.records);
  w.U32(uint32_t(s.unlocks.size()));
  for (const SidecarUnlock& u : s.unlocks) {
    w.Text(u.key);
    w.U8(u.unlocked ? 1 : 0);
  }
  w.U32(uint32_t(s.parts.size()));
  for (const SidecarPart& p : s.parts) {
    w.U32(p.slot);
    w.U32(uint32_t(p.car_id));
    w.Text(p.car_key);
    w.U8(p.kind);
    w.Text(p.key);
    w.U64(p.hash);
    w.U8(p.owned ? 1 : 0);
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
  const uint32_t version = r.U32();
  if (version < 1 || version > kVersion) {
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
    if (version >= 2) {
      c.stand_in = r.U8() != 0;
      c.stand_in_slot = r.U32();
      c.stand_in_hash = r.U64();
    }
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
  if (version >= 2) {
    const uint32_t count = r.Count(26);
    for (uint32_t i = 0; i < count && r.ok(); ++i) {
      SidecarPart p;
      p.slot = r.U32();
      p.car_id = int32_t(r.U32());
      p.car_key = r.Text();
      p.kind = r.U8();
      p.key = r.Text();
      p.hash = r.U64();
      p.owned = r.U8() != 0;
      s.parts.push_back(std::move(p));
    }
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
  const std::vector<uint32_t> nodes = ListNodes(live);
  const uint32_t selected = Be32(live, kGarageSelected);
  // Parts: every garage car's addon parts to level 0, their keys to the sidecar.
  for (uint32_t node : nodes) {
    const uint32_t slot = uint32_t(Be16(live, NodeSlot(node)));
    if (slot >= kGarageSlots) {
      continue;
    }
    const int32_t id = int32_t(Be32(live, CarAt(slot) + kSavedCarId));
    std::string car_key;
    if (resolver.addon_of(id, key, hash, base_id)) {
      car_key = key;
    }
    for (size_t k = 0; k < parts::kKinds && resolver.part_at; ++k) {
      const parts::Kind kind = parts::Kind(k);
      const int32_t level = LevelOf(live, CarAt(slot), kind);
      if (level < parts::Info(kind).first_addon) {
        continue;
      }
      std::string part;
      uint64_t part_hash = 0;
      if (resolver.part_at(id, uint8_t(k), level, part, part_hash)) {
        sidecar.parts.push_back({slot, car_key.empty() ? id : -1, car_key, uint8_t(k), part, part_hash, false});
      }
      SetLevel(out, CarAt(slot), kind, 0);  // never a level past the stock room in the stock file
    }
    if (resolver.owned_of) {
      for (const OwnedPart& o : resolver.owned_of(slot)) {
        sidecar.parts.push_back({slot, car_key.empty() ? id : -1, car_key, o.kind, o.key, o.hash, true});
      }
    }
  }
  // The save's shared owned addon parts (wheels): no car, as the stock owned wheel bits.
  if (resolver.owned_of) {
    for (const OwnedPart& o : resolver.owned_of(parts::kSaveWideSlot)) {
      sidecar.parts.push_back({parts::kSaveWideSlot, -1, "", o.kind, o.key, o.hash, true});
    }
  }
  // Addon garage cars: their records (parts already at 0) to the sidecar, the
  // stand-in in their slot.
  for (size_t p = 0; p < nodes.size(); ++p) {
    const uint32_t slot = uint32_t(Be16(live, NodeSlot(nodes[p])));
    if (slot >= kGarageSlots) {
      continue;
    }
    const int32_t id = int32_t(Be32(live, CarAt(slot) + kSavedCarId));
    if (!resolver.addon_of(id, key, hash, base_id)) {
      continue;
    }
    SidecarCar car{key, hash, uint32_t(p), p == selected, {}};
    car.record.assign(out.begin() + CarAt(slot), out.begin() + CarAt(slot) + kSavedCarBytes);
    SetBe32(out, CarAt(slot) + kSavedCarId, uint32_t(kStandInCar));
    car.stand_in = true;
    car.stand_in_slot = slot;
    car.stand_in_hash = base::Hash64(out.data() + CarAt(slot), kSavedCarBytes);
    sidecar.cars.push_back(std::move(car));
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
  // Parked cars and parts stay as they were read (cars after the live ones).
  for (const SidecarCar& car : parked.cars) {
    sidecar.cars.push_back(car);
    sidecar.cars.back().selected = false;
  }
  for (const SidecarPart& part : parked.parts) {
    sidecar.parts.push_back(part);
  }
  sidecar.stock_hash = StockHash(stock);
}

void MergeSave(std::span<uint8_t> save, const Sidecar& sidecar, const Resolver& resolver, Sidecar& parked,
               MergeReport& report) {
  parked = {};
  report = {};
  const bool same_stock = StockHash(save) == sidecar.stock_hash;
  std::map<std::string, uint32_t> car_slots;  // addon cars put back: their slots
  auto in_list = [&](uint32_t slot) {
    for (uint32_t node : ListNodes(save)) {
      if (uint32_t(Be16(save, NodeSlot(node))) == slot) {
        return true;
      }
    }
    return false;
  };
  for (const SidecarCar& car : sidecar.cars) {
    const int32_t id = resolver.id_of(car.key);
    const uint32_t s = car.stand_in_slot;
    const bool stand_in_there = car.stand_in && s < kGarageSlots && in_list(s) &&
                                base::Hash64(save.data() + CarAt(s), kSavedCarBytes) == car.stand_in_hash;
    if (id < 0) {
      parked.cars.push_back(car);
      report.parked += 1;
      report.parked_parts.push_back({car.key, s, "car", car.key,
                                     stand_in_there ? "its package isn't installed; the slot shows the stand-in " +
                                                          std::string(cars::StockCarLabel(kStandInCar)) + " until it is"
                                                    : "its package isn't installed",
                                     {}});
      continue;
    }
    if (stand_in_there) {
      // Back in its own slot: the list and the selection are already the live ones.
      std::copy(car.record.begin(), car.record.end(), save.begin() + CarAt(s));
      SetBe32(save, CarAt(s) + kSavedCarId, uint32_t(id));
      car_slots[car.key] = s;
      report.cars += 1;
      continue;
    }
    const int16_t count = Be16(save, kGarageCount);
    const int16_t free_node = Be16(save, kGarageFreeHead);
    if (count >= int16_t(kGarageSlots) || free_node < 0 || free_node >= int16_t(kGarageSlots)) {
      parked.cars.push_back(car);
      report.no_room += 1;
      report.parked_parts.push_back({car.key, s, "car", car.key, "the garage is full", {}});
      continue;
    }
    // Linked in at its place (or the end), as the game's FixedList::Link. A
    // stand-in the player changed (in the original game) stays theirs.
    const std::vector<uint32_t> nodes = ListNodes(save);
    const uint32_t place = car.stand_in ? uint32_t(nodes.size()) : std::min<uint32_t>(car.place, uint32_t(nodes.size()));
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
      car_slots[car.key] = slot;
    }
    const uint32_t selected = Be32(save, kGarageSelected);
    if (car.selected && !car.stand_in) {
      SetBe32(save, kGarageSelected, place);
    } else if (place <= selected && count > 0) {
      SetBe32(save, kGarageSelected, selected + 1);
    }
    report.cars += 1;
  }
  // Parts: back on their car while it's there with the stock part of the kind.
  std::set<std::string> parked_car_keys;
  for (const SidecarCar& car : parked.cars) {
    parked_car_keys.insert(car.key);
  }
  for (const SidecarPart& part : sidecar.parts) {
    const parts::Kind kind = parts::Kind(part.kind < parts::kKinds ? part.kind : 0);
    const std::string kind_name = parts::Info(kind).name;
    const std::string car_name = part.slot == parts::kSaveWideSlot ? "save" : CarName(part.car_id, part.car_key);
    auto park = [&](const std::string& why) {
      parked.parts.push_back(part);
      report.parked_parts.push_back({car_name, part.slot, kind_name, part.key, why, {}});
    };
    if (part.kind >= parts::kKinds) {
      park("a part kind this version doesn't know");
      continue;
    }
    if (part.slot == parts::kSaveWideSlot) {
      // The save's shared owned parts: back while their package is installed.
      std::string why;
      const int32_t level = part.owned && resolver.level_of ? resolver.level_of(-1, part.kind, part.key, 0, why) : -1;
      if (level < 0) {
        park(why.empty() ? "its package isn't installed" : why);
        continue;
      }
      report.owned.push_back({parts::kSaveWideSlot, {part.kind, part.key, part.hash}});
      report.parts += 1;
      continue;
    }
    uint32_t slot = part.slot;
    int32_t id = part.car_id;
    if (!part.car_key.empty()) {
      if (parked_car_keys.count(part.car_key)) {
        parked.parts.push_back(part);  // with its car (the car's notice names it)
        continue;
      }
      const auto found = car_slots.find(part.car_key);
      if (found == car_slots.end()) {
        park("its car isn't in the garage");
        continue;
      }
      slot = found->second;
      id = int32_t(Be32(save, CarAt(slot) + kSavedCarId));
    } else if (slot >= kGarageSlots || !in_list(slot) || int32_t(Be32(save, CarAt(slot) + kSavedCarId)) != part.car_id) {
      park("garage slot " + std::to_string(part.slot) + " no longer holds the " + car_name);
      continue;
    }
    std::string why;
    const int32_t level = resolver.level_of ? resolver.level_of(id, part.kind, part.key, part.hash, why) : -1;
    if (level < 0) {
      park(why.empty() ? "its package isn't installed" : why);
      continue;
    }
    if (part.owned) {
      report.owned.push_back({slot, {part.kind, part.key, part.hash}});
    } else {
      if (LevelOf(save, CarAt(slot), kind) != 0) {
        park("the car has another " + kind_name + " fitted since");
        continue;
      }
      SetLevel(save, CarAt(slot), kind, level);
    }
    report.parts += 1;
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
  // Parts first (by the live ids), then the cars.
  for (uint32_t n = 0; n < kReplayRacers && resolver.part_at; ++n) {
    const uint32_t head = kReplayRacerHead + kReplayRacerBytes * n;
    const int32_t id = int32_t(Be32(live, head + kSavedCarId));
    for (size_t k = 0; k < parts::kKinds; ++k) {
      const parts::Kind kind = parts::Kind(k);
      const int32_t level = LevelOf(live, head, kind);
      if (level < parts::Info(kind).first_addon) {
        continue;
      }
      std::string key;
      uint64_t hash = 0;
      if (resolver.part_at(id, uint8_t(k), level, key, hash)) {
        ReplayKey entry{n, key, hash};
        entry.part = true;
        entry.kind = uint8_t(k);
        keys.push_back(entry);
      }
      SetLevel(std::span<uint8_t>(stock), head, kind, 0);
    }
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
    if (k.part) {
      continue;
    }
    const int32_t id = resolver.id_of(k.key);
    if (id < 0 || (resolver.hash_of && resolver.hash_of(k.key) != k.hash) ||
        (k.racer >= kReplayRacers && (k.racer < kReplayHeaderKey || k.racer >= kReplayHeaderKey + 4))) {
      missing = k.key;
      return false;
    }
    writes.emplace_back(ReplayCarOffset(k.racer), id);
  }
  // Parts on the cars as this PC has them (checked before anything is written).
  std::map<uint32_t, int32_t> ids;  // racer: this PC's id
  for (const ReplayKey& k : keys) {
    if (!k.part && k.racer < kReplayRacers) {
      ids[k.racer] = resolver.id_of(k.key);
    }
  }
  std::vector<std::pair<uint32_t, int32_t>> levels;
  for (const ReplayKey& k : keys) {
    if (!k.part) {
      continue;
    }
    const uint32_t head = kReplayRacerHead + kReplayRacerBytes * k.racer;
    std::string why;
    int32_t level = -1;
    if (k.racer < kReplayRacers && k.kind < parts::kKinds && resolver.level_of) {
      const auto found = ids.find(k.racer);
      const int32_t id = found != ids.end() ? found->second : int32_t(Be32(replay, head + kSavedCarId));
      level = resolver.level_of(id, k.kind, k.key, k.hash, why);
    }
    if (level < 0) {
      if (k.hash != 0) {  // a gameplay part: the inputs would play differently
        missing = k.key;
        return false;
      }
      continue;  // cosmetic: the stock part
    }
    levels.emplace_back(head + kSavedCarSetup + parts::Info(parts::Kind(k.kind)).setup_offset, level);
  }
  for (const auto& [at, id] : writes) {
    SetBe32(replay, at, uint32_t(id));
  }
  for (const auto& [at, level] : levels) {
    SetBe32(replay, at, uint32_t(level));
  }
  return true;
}

void ForgetParked(Sidecar& parked, std::vector<parts::ParkedPart>& listed,
                  const std::vector<parts::ParkedPart>& forget, std::vector<parts::ParkedPart>& applied) {
  if (forget.empty()) {
    return;
  }
  auto forgotten = [&](const parts::ParkedPart& entry) {
    for (const parts::ParkedPart& f : forget) {
      if (parts::SameParked(f, entry)) {
        return true;
      }
    }
    return false;
  };
  std::vector<parts::ParkedPart> kept;
  for (const parts::ParkedPart& entry : listed) {
    if (!forgotten(entry)) {
      kept.push_back(entry);
      continue;
    }
    applied.push_back(entry);
    if (entry.kind == "car") {
      std::erase_if(parked.cars,
                    [&](const SidecarCar& car) { return car.key == entry.part && car.stand_in_slot == entry.slot; });
      continue;
    }
    std::erase_if(parked.parts, [&](const SidecarPart& part) {
      return part.slot == entry.slot && part.key == entry.part &&
             (part.kind < parts::kKinds ? std::string(parts::Info(parts::Kind(part.kind)).name) == entry.kind
                                        : entry.kind == parts::Info(parts::Kind(0)).name);
    });
  }
  listed = std::move(kept);
}

std::vector<std::string> CheckStockSave(std::span<const uint8_t> save) {
  std::vector<std::string> problems;
  if (save.size() != kSaveBytes) {
    problems.push_back("the save isn't 129,200 bytes");
    return problems;
  }
  const int32_t count = Be16(save, kGarageCount);
  const std::vector<uint32_t> nodes = ListNodes(save);
  if (count < 0 || count > int32_t(kGarageSlots) || int32_t(nodes.size()) != count) {
    problems.push_back("the garage list doesn't hold its count of cars");
  }
  if (count > 0 && Be32(save, kGarageSelected) >= uint32_t(count)) {
    problems.push_back("the selected car is past the garage list");
  }
  for (uint32_t node : nodes) {
    const uint32_t slot = uint32_t(Be16(save, NodeSlot(node)));
    if (slot >= kGarageSlots) {
      problems.push_back("a garage node's slot is past the 50 slots");
      continue;
    }
    const std::string where = "garage slot " + std::to_string(slot) + ": ";
    const int32_t id = int32_t(Be32(save, CarAt(slot) + kSavedCarId));
    if (!cars::IsStockId(id)) {
      problems.push_back(where + "car id " + std::to_string(id) + " isn't a stock car");
    }
    for (size_t k = 0; k < parts::kKinds; ++k) {
      const parts::Kind kind = parts::Kind(k);
      const int32_t level = LevelOf(save, CarAt(slot), kind);
      const int32_t least = kind == parts::Kind::kRearSpoiler ? -1 : 0;  // -1: no spoiler
      if (level < least || level >= parts::Info(kind).first_addon) {
        problems.push_back(where + parts::Info(kind).name + " level " + std::to_string(level) + " is past the stock room");
      }
    }
    for (uint32_t bit = kOwnedBitsUsed; bit < 480; ++bit) {
      if (Be32(save, CarAt(slot) + kSavedCarOwned + 4 * (bit / 32)) & (1u << (bit % 32))) {
        problems.push_back(where + "owned bit " + std::to_string(bit) + " is past the stock bit map");
        break;
      }
    }
  }
  auto check_id = [&](uint32_t at, const std::string& what) {
    const int32_t id = int32_t(Be32(save, at));
    if (id != -1 && !cars::IsStockId(id)) {
      problems.push_back(what + ": car id " + std::to_string(id) + " isn't a stock car");
    }
  };
  for (uint32_t k = 0; k < kResults; ++k) {
    check_id(ResultAt(k), "result " + std::to_string(k));
  }
  for (uint32_t i = 0; i < kRecordGroups * kRecordEntries; ++i) {
    check_id(RecordAt(i), "course record " + std::to_string(i));
  }
  return problems;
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
    w.U8(k.part ? 1 : 0);
    w.U8(k.kind);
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
  const uint32_t version = r.U32();
  if (version < 1 || version > kVersion) {
    error = "a replay key file of another version";
    return false;
  }
  const uint32_t n = r.Count(16);
  for (uint32_t i = 0; i < n && r.ok(); ++i) {
    ReplayKey k;
    k.racer = r.U32();
    k.key = r.Text();
    k.hash = r.U64();
    if (version >= 2) {
      k.part = r.U8() != 0;
      k.kind = r.U8();
    }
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
