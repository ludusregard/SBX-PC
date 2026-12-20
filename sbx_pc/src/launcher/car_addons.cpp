// Addon cars (see car_addons.h).

#include "launcher/car_addons.h"

#include "base/hash.h"
#include "launcher/table_patch.h"
#include "launcher/xml.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <set>

namespace launcher::cars {

namespace {

// data/KEYS.xml's car labels, by id.
constexpr const char* kStockLabels[kStockCars] = {
    "RX7",     "RX8",     "CON_X",   "ECLI",    "EVO9",    "N180",    "CIMA",    "Z33",     "Z32",
    "S30",     "SIL15",   "SKY35",   "SKY34",   "SKY32",   "IMP_GDB", "IMP_GC8", "ARISTO",  "CEL",
    "L86",     "CROWN",   "T86",     "SUPRA80", "SUPRA70", "BOSS00",  "BOSS01",  "BOSS02",  "BOSS03",
    "BOSS04",  "BOSS05",  "BOSS06",  "BOSS07",  "BOSS08",  "BOSS09",  "BOSS10",  "BOSS11",  "BOSS12",
    "BOSS13",  "BOSS14",  "BOSS15",  "BOSS16",  "BOSS17",  "BOSS18",  "BOSS19",  "BOSS20",  "BOSS21",
    "BOSS22",  "BOSS23",  "LEAD01",  "LEAD02",  "LEAD04",  "LEAD06",  "WON01",   "WON02",   "WON03",
    "WON04",   "MK100",   "MK110",   "VITZ",    "TOWN",    "ESTIMA",  "CEFIRO",  "AD",      "MARCH",
    "REGACY",  "TRACK01", "TRACK02", "BUS",     "LORRY",   "TRAILER", "FORESTER", "QUON",   "WON06"};

std::string Trim(std::string_view text) {
  const size_t start = text.find_first_not_of(" \t\r\n");
  if (start == std::string_view::npos) {
    return {};
  }
  return std::string(text.substr(start, text.find_last_not_of(" \t\r\n") - start + 1));
}

// --- The spec's fields ---

enum class Kind : uint8_t { kF32, kU32, kI32, kU16, kU8 };

uint32_t SizeOf(Kind kind) {
  switch (kind) {
    case Kind::kU16: return 2;
    case Kind::kU8: return 1;
    default: return 4;
  }
}

struct Field {
  const char* name;
  uint32_t offset;
  Kind kind;
  uint32_t count = 1;  // an array's elements
};

// Offsets in the record (game/car_spec.h: block 1 at 0, block 2 at 640).
constexpr Field kSpecFields[] = {
    {"inertia_factors", 16, Kind::kF32, 3},
    {"dimensions", 32, Kind::kF32, 3},
    {"center_of_mass_offset", 48, Kind::kF32, 3},
    {"box_low", 64, Kind::kF32, 3},
    {"box_high", 80, Kind::kF32, 3},
    {"front_camber", 96, Kind::kF32},
    {"front_grip_factor", 108, Kind::kF32},
    {"front_differential", 136, Kind::kF32, 3},
    {"front_height", 148, Kind::kF32},
    {"front_preload", 156, Kind::kF32},
    {"rear_camber", 160, Kind::kF32},
    {"rear_grip_factor", 172, Kind::kF32},
    {"rear_differential", 200, Kind::kF32, 3},
    {"rear_height", 212, Kind::kF32},
    {"rear_preload", 220, Kind::kF32},
    {"front_suspension", 224, Kind::kF32, 3},
    {"front_ride_height", 236, Kind::kF32},
    {"front_anti_roll", 240, Kind::kF32},
    {"rear_suspension", 244, Kind::kF32, 3},
    {"rear_ride_height", 256, Kind::kF32},
    {"rear_anti_roll", 260, Kind::kF32},
    {"front_brake_fade", 264, Kind::kF32},
    {"front_brake", 268, Kind::kF32},
    {"front_abs_threshold", 272, Kind::kF32},
    {"rear_brake_fade", 280, Kind::kF32},
    {"rear_brake", 284, Kind::kF32},
    {"rear_abs_threshold", 288, Kind::kF32},
    {"brake_heat_limit", 296, Kind::kF32},
    {"brake_heat_start", 300, Kind::kF32},
    {"handbrake_rate", 308, Kind::kF32},
    {"brake_split", 320, Kind::kF32},
    {"drive_type", 356, Kind::kU32},
    {"axle_table_index", 360, Kind::kU32},
    {"front_torque_share", 364, Kind::kF32},
    {"gear_count", 368, Kind::kU32},
    {"final_drive", 372, Kind::kF32},
    {"gear_ratios", 384, Kind::kF32, 9},
    {"shift_times", 492, Kind::kF32, 9},
    {"mass", 532, Kind::kF32},
    {"wheelbase", 536, Kind::kF32},
    {"front_track", 540, Kind::kF32},
    {"rear_track", 544, Kind::kF32},
    {"front_wheel_offset", 548, Kind::kF32},
    {"rear_wheel_offset", 552, Kind::kF32},
    {"reverse_throttle_rate", 556, Kind::kF32},
    {"front_lift", 560, Kind::kF32},
    {"rear_lift", 564, Kind::kF32},
    {"load_transfer", 584, Kind::kF32, 3},
    {"idle_rpm", 600, Kind::kF32},
    {"front_mass_share", 608, Kind::kF32},
    {"rear_mass_share", 612, Kind::kF32},
    {"steering_rate", 616, Kind::kF32},
    {"steering_return_rate", 620, Kind::kF32},
    {"max_steering_angle", 628, Kind::kF32},
    // Block 2.
    {"displacement", 640 + 8, Kind::kU32},
    {"engine_type", 640 + 68, Kind::kU8},
    {"turbo", 640 + 69, Kind::kU8},
    {"model_year", 640 + 88, Kind::kU32},
    {"value", 640 + 104, Kind::kU32},
    {"maker", 640 + 129, Kind::kU8},  // its maker string: 1935 + it
    {"list", 640 + 131, Kind::kU8},   // the dealer's list (0 or 1); nonzero: car 0's aero parts
    {"ride_height_steps", 640 + 300, Kind::kF32, 4},
    // The stock wheel's model (counted from 1 in memory).
    {"stock_wheel.model", 8380 + 40, Kind::kI32},
};

// An engine stage's fields (16 stages of 204 bytes at 980).
constexpr uint32_t kStages = 980, kStageBytes = 204, kStageCount = 16;
constexpr Field kStageFields[] = {
    {"max_rpm", 12, Kind::kF32},
    {"rev_limit", 20, Kind::kF32},
    {"torque", 24, Kind::kF32},
    {"torque_curve", 28, Kind::kF32, 32},
    {"engine_inertia", 156, Kind::kF32},
    {"torque_factor", 160, Kind::kF32},
    {"engine_braking", 164, Kind::kF32},
    {"engine_inertia_2", 168, Kind::kF32},
    {"turbo", 172, Kind::kU32},
    {"boost_gain", 176, Kind::kF32},
    {"max_boost", 180, Kind::kF32},
    {"boost_torque_loss", 188, Kind::kF32},
    {"blow_off", 192, Kind::kU32},
};

// A tire's fields (21 front at 4244, 21 rear at 6176, 92 bytes each).
constexpr uint32_t kFrontTires = 4244, kRearTires = 6176, kTireBytes = 92, kTireCount = 21;
constexpr Field kTireFields[] = {
    {"grip_a", 8, Kind::kF32},         {"grip_b", 12, Kind::kF32},       {"grip_c", 24, Kind::kF32},
    {"grip_d", 28, Kind::kF32},        {"radius", 44, Kind::kF32},       {"width", 48, Kind::kF32},
    {"mass", 52, Kind::kF32},          {"grip_forward", 64, Kind::kF32}, {"grip_lateral", 68, Kind::kF32},
    {"rim_diameter", 80, Kind::kF32},  {"aspect_ratio", 84, Kind::kF32}, {"rim_width", 88, Kind::kF32},
};

// A paint's fields (13 at 8116, 20 bytes each).
constexpr uint32_t kPaints = 8108 + 8, kPaintBytes = 20, kPaintCount = 13;
constexpr Field kPaintFields[] = {
    {"type", 0, Kind::kU16},
    {"hue", 4, Kind::kU16},
    {"saturation", 6, Kind::kU8},
};

// "name" or "name[N]": the name and the index (-1 none). False when the
// brackets don't read.
bool SplitIndex(std::string_view text, std::string_view& name, int64_t& index) {
  index = -1;
  const size_t open = text.find('[');
  if (open == std::string_view::npos) {
    name = text;
    return true;
  }
  if (text.back() != ']' || open + 2 > text.size() - 1) {
    return false;
  }
  name = text.substr(0, open);
  const std::string digits(text.substr(open + 1, text.size() - open - 2));
  char* end = nullptr;
  index = std::strtoll(digits.c_str(), &end, 10);
  return end && *end == 0 && index >= 0;
}

// The field `text` ("name" or "name[N]") in `fields` at `base`.
bool FindIn(std::span<const Field> fields, std::string_view text, uint32_t base, uint32_t& offset, Kind& kind) {
  std::string_view name;
  int64_t index = -1;
  if (!SplitIndex(text, name, index)) {
    return false;
  }
  for (const Field& f : fields) {
    if (name != f.name) {
      continue;
    }
    if ((f.count > 1) != (index >= 0) || index >= int64_t(f.count)) {
      return false;
    }
    offset = base + f.offset + uint32_t(index < 0 ? 0 : index) * SizeOf(f.kind);
    kind = f.kind;
    return true;
  }
  return false;
}

bool FindField(std::string_view text, uint32_t& offset, Kind& kind) {
  const size_t dot = text.find("].");
  if (dot != std::string_view::npos) {
    std::string_view group;
    int64_t n = -1;
    if (!SplitIndex(text.substr(0, dot + 1), group, n) || n < 0) {
      return false;
    }
    const std::string_view rest = text.substr(dot + 2);
    if (group == "stages" && n < kStageCount) {
      return FindIn(kStageFields, rest, kStages + uint32_t(n) * kStageBytes, offset, kind);
    }
    if ((group == "front_tires" || group == "rear_tires") && n < kTireCount) {
      return FindIn(kTireFields, rest, (group == "front_tires" ? kFrontTires : kRearTires) + uint32_t(n) * kTireBytes,
                    offset, kind);
    }
    if (group == "paints" && n < kPaintCount) {
      return FindIn(kPaintFields, rest, kPaints + uint32_t(n) * kPaintBytes, offset, kind);
    }
    return false;
  }
  return FindIn(kSpecFields, text, 0, offset, kind);
}

bool ReadValue(std::string_view text, Kind kind, std::vector<uint8_t>& bytes) {
  const std::string value = Trim(text);
  if (value.empty()) {
    return false;
  }
  char* end = nullptr;
  uint32_t word = 0;
  errno = 0;
  if (kind == Kind::kF32) {
    const float f = std::strtof(value.c_str(), &end);
    std::memcpy(&word, &f, 4);
  } else {
    const long long n = std::strtoll(value.c_str(), &end, 0);
    const long long low = kind == Kind::kI32 ? INT32_MIN : 0;
    const long long high = kind == Kind::kU8 ? 0xFF : kind == Kind::kU16 ? 0xFFFF : kind == Kind::kI32 ? INT32_MAX : 0xFFFFFFFFll;
    if (n < low || n > high) {
      return false;
    }
    word = uint32_t(n);
  }
  if (!end || *end != 0 || errno != 0) {
    return false;
  }
  const uint32_t size = SizeOf(kind);
  bytes.resize(size);
  for (uint32_t i = 0; i < size; ++i) {
    bytes[i] = uint8_t(word >> (8 * (size - 1 - i)));
  }
  return true;
}

bool ReadHex(std::string_view text, std::vector<uint8_t>& bytes) {
  std::string digits;
  for (char c : text) {
    if (!std::isspace(static_cast<unsigned char>(c))) {
      digits += c;
    }
  }
  if (digits.empty() || digits.size() % 2 != 0) {
    return false;
  }
  bytes.clear();
  for (size_t i = 0; i < digits.size(); i += 2) {
    char pair[3] = {digits[i], digits[i + 1], 0};
    char* end = nullptr;
    const long v = std::strtol(pair, &end, 16);
    if (!end || *end != 0) {
      return false;
    }
    bytes.push_back(uint8_t(v));
  }
  return true;
}

std::string NormalizedText(const std::string& text) {
  std::string out;
  out.reserve(text.size());
  for (char c : text) {
    if (c != '\r') {
      out += c;
    }
  }
  return out;
}

// The rows of the growable tables a car or block has (data/KEYS.xml's <Rows>).
constexpr CarTable kCarTables[] = {
    {"TachFaces", 1, false},       {"SplitTachFaces", 1, false},   {"AltTachFaces", 1, false},
    {"PageLayouts", 2, false},     {"AreaLayouts", 8, false},      {"InteriorMarks", 1, false},
    {"CarTires", 1, true},         {"CarWheels", 1, true},         {"PaintRecords", 1, true},
    {"CockpitPoints", 1, true},    {"BodyKits", 2, true},          {"AeroSets", 2, true},
    {"PaintVectors", 1, true},     {"CarModelNameList", 1, true},  {"GarageCameraPresets", 1, true},
    {"CarOpenings", 1, true},      {"EngineSoundRecords", 1, true}, {"CarInchUps", 1, false},
};

}  // namespace

IdRange RangeOf(int64_t id) {
  if (id == kNoCar) {
    return IdRange::kNone;
  }
  if (IsStockId(id)) {
    return IdRange::kStock;
  }
  if (id == kNoCarYet) {
    return IdRange::kNoCarYet;
  }
  if (id > kNoCarYet && id < kFirstAddonId) {
    return IdRange::kGuard;
  }
  return IsAddonRange(id) ? IdRange::kAddon : IdRange::kInvalid;
}

uint32_t Fnv1a32(std::string_view text) {
  uint32_t hash = 2166136261u;
  for (char c : text) {
    hash ^= uint8_t(c);
    hash *= 16777619u;
  }
  return hash;
}

std::map<std::string, int32_t> AssignIds(std::vector<std::string> keys) {
  std::sort(keys.begin(), keys.end());
  keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
  std::map<std::string, int32_t> ids;
  std::set<int32_t> taken;
  for (const std::string& key : keys) {
    if (taken.size() >= size_t(kAddonIdCount)) {
      break;
    }
    uint32_t slot = Fnv1a32(key) % uint32_t(kAddonIdCount);
    while (taken.count(kFirstAddonId + int32_t(slot))) {
      slot = (slot + 1) % uint32_t(kAddonIdCount);
    }
    taken.insert(kFirstAddonId + int32_t(slot));
    ids[key] = kFirstAddonId + int32_t(slot);
  }
  return ids;
}

bool ValidKey(std::string_view key) {
  return !key.empty() && key.size() <= 32 && std::all_of(key.begin(), key.end(), [](char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.';
  });
}

int32_t StockCarByLabel(std::string_view label) {
  for (int32_t id = 0; id < kStockCars; ++id) {
    if (label == kStockLabels[id]) {
      return id;
    }
  }
  if (!label.empty() && std::all_of(label.begin(), label.end(), [](char c) { return c >= '0' && c <= '9'; }) &&
      label.size() <= 3) {
    const int32_t id = std::atoi(std::string(label).c_str());
    return IsStockId(id) ? id : kNoCar;
  }
  return kNoCar;
}

std::string_view StockCarLabel(int32_t id) { return IsStockId(id) ? kStockLabels[id] : ""; }

bool IsCutCar(int32_t id) { return std::find(std::begin(kCutCarIds), std::end(kCutCarIds), id) != std::end(kCutCarIds); }

Ranked RankedRun(int32_t car_id, bool cut_cars_on, bool gameplay_baseline, bool gameplay_part) {
  if (IsAddonRange(car_id)) {
    return Ranked::kAddonCar;
  }
  if (!IsStockId(car_id)) {
    return Ranked::kNotACar;
  }
  if (IsCutCar(car_id) && !cut_cars_on) {
    return Ranked::kCutCarOff;
  }
  if (!gameplay_baseline) {
    return Ranked::kGameplayMods;
  }
  return gameplay_part ? Ranked::kAddonPart : Ranked::kYes;
}

std::string RankedReason(Ranked ranked) {
  switch (ranked) {
    case Ranked::kYes: return {};
    case Ranked::kAddonCar: return "Addon cars aren't ranked: the time is kept on this PC only.";
    case Ranked::kCutCarOff: return "This cut car is ranked only with unlock_cut_cars on: the time is kept on this PC only.";
    case Ranked::kNotACar: return "This car isn't one the leaderboards rank: the time is kept on this PC only.";
    case Ranked::kGameplayMods:
      return "A mod package (or patches off) changes how races play: the time is kept on this PC only.";
    case Ranked::kAddonPart:
      return "The car has an addon part that changes how it drives: the time is kept on this PC only.";
  }
  return {};
}

bool SpecField(std::string_view name, std::string_view value, SpecEdit& edit, std::string& error) {
  uint32_t offset = 0;
  Kind kind = Kind::kF32;
  if (!FindField(name, offset, kind)) {
    error = "the spec has no field \"" + std::string(name) + "\"";
    return false;
  }
  edit.offset = offset;
  edit.what = std::string(name);
  if (!ReadValue(value, kind, edit.bytes)) {
    error = "spec field " + std::string(name) + ": \"" + std::string(value) + "\" isn't a value for it";
    return false;
  }
  return true;
}

std::vector<std::string> SpecFieldNames() {
  std::vector<std::string> names;
  auto add = [&](std::span<const Field> fields, const std::string& prefix) {
    for (const Field& f : fields) {
      names.push_back(prefix + f.name + (f.count > 1 ? "[" + std::to_string(f.count) + "]" : ""));
    }
  };
  add(kSpecFields, "");
  add(kStageFields, "stages[16].");
  add(kTireFields, "front_tires[21].");
  add(kTireFields, "rear_tires[21].");
  add(kPaintFields, "paints[13].");
  return names;
}

void ApplySpecEdits(std::span<uint8_t> spec, const std::vector<SpecEdit>& edits) {
  for (const SpecEdit& e : edits) {
    if (e.offset + e.bytes.size() <= spec.size()) {
      std::copy(e.bytes.begin(), e.bytes.end(), spec.begin() + e.offset);
    }
  }
}

bool ParseCarEntries(const std::string& mod_xml, std::vector<CarDef>& cars, std::vector<std::string>& errors) {
  const size_t before = errors.size();
  const std::vector<xml::Element> root = xml::Elements(mod_xml, "Mod");
  if (root.empty()) {
    return true;
  }
  for (const xml::Element& e : xml::Elements(root[0].body, "Car")) {
    CarDef car;
    car.key = xml::Attribute(e.head, "Key");
    car.base = xml::Attribute(e.head, "Base");
    car.path = xml::Attribute(e.head, "Path");
    car.base_id = StockCarByLabel(car.base);
    if (!ValidKey(car.key)) {
      errors.push_back("MOD.xml: <Car Key=\"" + car.key + "\">: a key is 1-32 letters, digits, '_', '-' or '.'");
      continue;
    }
    if (StockCarByLabel(car.key) != kNoCar) {
      errors.push_back("MOD.xml: car " + car.key + ": a stock car's label isn't a key");
      continue;
    }
    if (car.base_id == kNoCar || car.base_id >= 55) {
      errors.push_back("MOD.xml: car " + car.key + ": Base \"" + car.base +
                       "\" isn't a stock car's label (data/KEYS.xml; traffic cars can't be a base)");
      continue;
    }
    if (car.path.empty()) {
      errors.push_back("MOD.xml: car " + car.key + " has no Path (its CAR.xml)");
      continue;
    }
    for (const CarDef& other : cars) {
      if (other.key == car.key) {
        errors.push_back("MOD.xml: car " + car.key + " is named twice");
      }
    }
    cars.push_back(std::move(car));
  }
  return errors.size() == before;
}

bool ParseCarFile(const std::string& text, CarDef& car, std::vector<std::string>& errors) {
  const size_t before = errors.size();
  const std::string where = "car " + car.key + ": ";
  const std::vector<xml::Element> root = xml::Elements(text, "Car");
  if (root.empty()) {
    errors.push_back(where + "its file has no <Car> element");
    return false;
  }
  car.unlocked = xml::Attribute(root[0].head, "Unlocked") != "false";
  for (const xml::Element& spec : xml::Elements(root[0].body, "Spec")) {
    for (const xml::Element& f : xml::Elements(spec.body, "Field")) {
      SpecEdit edit;
      std::string error;
      if (!SpecField(xml::Attribute(f.head, "Name"), xml::Attribute(f.head, "Value"), edit, error)) {
        errors.push_back(where + error);
      } else {
        car.spec.push_back(std::move(edit));
      }
    }
    for (const xml::Element& b : xml::Elements(spec.body, "Bytes")) {
      SpecEdit edit;
      const std::string offset = xml::Attribute(b.head, "Offset");
      char* end = nullptr;
      const unsigned long at = std::strtoul(offset.c_str(), &end, 0);
      if (offset.empty() || !end || *end != 0 || !ReadHex(b.body, edit.bytes) || at + edit.bytes.size() > kSpecBytes) {
        errors.push_back(where + "<Bytes Offset=\"" + offset + "\"> isn't hex bytes inside the 8,432-byte spec");
        continue;
      }
      edit.offset = uint32_t(at);
      edit.what = "bytes at " + offset;
      car.spec.push_back(std::move(edit));
    }
  }
  for (const xml::Element& aero : xml::Elements(root[0].body, "Aero")) {
    car.aero_id = StockCarByLabel(xml::Attribute(aero.head, "Car"));
    if (car.aero_id == kNoCar || car.aero_id > 22) {
      errors.push_back(where + "<Aero Car=\"" + xml::Attribute(aero.head, "Car") +
                       "\"> isn't a road car (ids 0-22 have aero parts)");
    }
  }
  for (const xml::Element& picture : xml::Elements(root[0].body, "Picture")) {
    const std::string frame = xml::Attribute(picture.head, "Frame");
    char* end = nullptr;
    const long n = std::strtol(frame.c_str(), &end, 10);
    if (frame.empty() || !end || *end != 0 || n < -1 || n > 44) {
      errors.push_back(where + "<Picture Frame=\"" + frame + "\"> isn't a picture (-1 none, 0-44)");
    } else {
      car.picture_frame = int32_t(n);
    }
  }
  for (const xml::Element& names : xml::Elements(root[0].body, "Names")) {
    const char* kAttributes[4] = {"Maker", "Name", "Class", "Help"};
    for (int k = 0; k < 4; ++k) {
      car.name_keys[k] = xml::Attribute(names.head, kAttributes[k]);
    }
  }
  for (const xml::Element& r : xml::Elements(root[0].body, "Row")) {
    CarRow row;
    row.table = xml::Attribute(r.head, "Table");
    const CarTable* table = FindCarTable(row.table);
    if (!table) {
      errors.push_back(where + "<Row Table=\"" + row.table + "\">: not a table a car has rows in");
      continue;
    }
    const std::string index = xml::Attribute(r.head, "Index");
    row.index = index.empty() ? 0 : uint32_t(std::strtoul(index.c_str(), nullptr, 10));
    if (row.index >= table->per) {
      errors.push_back(where + "<Row Table=\"" + row.table + "\" Index=\"" + index + "\">: a car has " +
                       std::to_string(table->per) + " row(s) there");
      continue;
    }
    row.from = xml::Attribute(r.head, "From");
    // Every other attribute is a field.
    std::string head = r.head;
    for (size_t at = head.find(' '); at != std::string::npos;) {
      const size_t eq = head.find('=', at);
      if (eq == std::string::npos) {
        break;
      }
      const std::string name = Trim(std::string_view(head).substr(at, eq - at));
      const char quote = head[eq + 1];
      const size_t close = head.find(quote, eq + 2);
      if (close == std::string::npos) {
        break;
      }
      if (name != "Table" && name != "Index" && name != "From" && !name.empty()) {
        row.fields.emplace_back(name, xml::Attribute(head, name));
      }
      at = close + 1;
    }
    for (const CarRow& other : car.rows) {
      if (other.table == row.table && other.index == row.index) {
        errors.push_back(where + "two <Row>s for " + row.table + " row " + std::to_string(row.index));
      }
    }
    car.rows.push_back(std::move(row));
  }
  const std::string line = car.key + "\n" + car.base + "\n";
  const std::string body = line + NormalizedText(text);
  car.content_hash = base::Hash64(body.data(), body.size());
  return errors.size() == before;
}

std::span<const CarTable> CarTables() { return kCarTables; }

const CarTable* FindCarTable(std::string_view name) {
  for (const CarTable& t : kCarTables) {
    if (name == t.name) {
      return &t;
    }
  }
  return nullptr;
}

std::vector<TablePatch> CarTablePatches(const std::vector<TableSchema>& schema, const std::vector<CarRowsSource>& cars,
                                        std::vector<std::string>& errors) {
  std::vector<TablePatch> patches;
  if (cars.empty()) {
    return patches;
  }
  for (const CarTable& table : kCarTables) {
    const TableSchema* t = nullptr;
    for (const TableSchema& s : schema) {
      if (s.name == table.name) {
        t = &s;
      }
    }
    if (!t || !t->grow || t->strings()) {
      errors.push_back(std::string("addon cars: ") + table.name + " isn't a growable table in TABLES.xml");
      continue;
    }
    const uint32_t stock = t->split ? t->split : t->count;
    std::string text = "<Table Name=\"" + t->name + "\" Mode=\"patch\">\n";
    for (const CarRowsSource& source : cars) {
      const uint32_t base = table.by_block ? source.base_block : uint32_t(source.base_id);
      for (uint32_t k = 0; k < table.per; ++k) {
        const CarRow* own = nullptr;
        for (const CarRow& r : source.car->rows) {
          if (r.table == table.name && r.index == k) {
            own = &r;
          }
        }
        std::string from;
        if (own && !own->from.empty()) {
          from = own->from;
        } else if (base * table.per + k < stock) {
          from = std::to_string(base * table.per + k);
        }
        text += "  <Row Add=\"true\"" + (from.empty() ? std::string() : xml::Attr("From", from));
        if (own) {
          for (const auto& [field, value] : own->fields) {
            text += xml::Attr(field, value);
          }
        }
        text += " />\n";
      }
    }
    text += "</Table>\n";
    TablePatch patch;
    patch.source = "addon cars";
    patch.file = std::string("addon cars' ") + table.name + " rows";
    std::vector<std::string> problems;
    if (!ReadTablePatch(schema, t->name, text, "", patch, problems)) {
      for (const std::string& p : problems) {
        errors.push_back("addon cars: " + p);
      }
      continue;
    }
    patches.push_back(std::move(patch));
  }
  return patches;
}

}  // namespace launcher::cars
