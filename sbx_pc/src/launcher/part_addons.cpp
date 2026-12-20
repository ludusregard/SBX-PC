// Addon parts and the stock parts' effects (see part_addons.h).

#include "launcher/part_addons.h"

#include "base/hash.h"
#include "launcher/car_addons.h"
#include "launcher/part_tables.h"
#include "launcher/xml.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <tuple>

namespace launcher::parts {

namespace {

// Aero records: CarSetup::aero_parts 0-5, body_kits 6-7.
constexpr KindInfo kKindInfo[kKinds] = {
    {"engine", 8, 16, 10, -1, 11, 15, -1, -1, {"stage_factor", "idle_rise", "inertia", nullptr}},
    {"intake", 16, 7, 7, -1, 1, 7, -1, -1, {"torque", "mass", nullptr, nullptr}},
    {"exhaust", 24, 7, 7, -1, -1, 0, -1, -1, {"torque", "mass", "curve_rise", nullptr}},
    {"nitrous", 28, 7, 7, -1, -1, 0, -1, -1, {"mass", "amount", "factor", nullptr}},
    {"transmission", 32, 7, 7, -1, -1, 0, -1, -1, {"mass", "shift_time", nullptr, nullptr}},
    {"drivetrain", 36, 7, 7, -1, -1, 0, -1, -1, {"gear_rise", "mass", "braking", "inertia"}},
    {"suspension", 40, 7, 7, -1, -1, 0, -1, -1, {"mass", "springs", "anti_roll", nullptr}},
    {"brakes", 48, 7, 7, -1, -1, 0, -1, -1, {"heat", "strength", "mass", nullptr}},
    {"weight", 60, 7, 7, -1, -1, 0, -1, -1, {"braking", "mass", "ride_height", nullptr}},
    {"front_bumper", 96, 11, 5, 0, 0, 13, 3, 3, {}},
    {"side_skirts", 100, 11, 5, 1, 3, 13, 120, 120, {}},
    {"rear_bumper", 104, 11, 5, 2, 2, 13, 107, 107, {}},
    {"rear_spoiler", 108, 11, 5, 3, 4, 13, 133, 133, {}},
    {"bonnet", 112, 6, 5, 4, 5, 8, 146, 146, {}},
    {"mirrors", 120, 4, 4, 5, 7, 4, -1, -1, {}},
    {"headlights", 124, 4, 4, -1, 8, 4, 184, 169, {}},
    {"tail_lights", 128, 4, 4, -1, 9, 4, 188, 173, {}},
    {"fenders", 132, 4, 4, 6, 10, 6, 193, 178, {}},
    {"body_kit", 136, 3, 3, 7, 6, 3, -1, -1, {}},
    {"front_wheel", 80, kStockWheels, kStockWheels, -1, -1, 0, -1, -1, {}},
    {"rear_wheel", 88, kStockWheels, kStockWheels, -1, -1, 0, -1, -1, {}},
};

constexpr StageField kStageFields[] = {
    {"max_rpm", 12, false},          {"rev_limit", 20, false},         {"torque", 24, false},
    {"engine_inertia", 156, false},  {"torque_factor", 160, false},    {"engine_braking", 164, false},
    {"engine_inertia_2", 168, false}, {"turbo", 172, true},            {"boost_gain", 176, false},
    {"max_boost", 180, false},       {"boost_torque_loss", 188, false}, {"blow_off", 192, true},
};

bool ReadDouble(std::string_view text, double& value) {
  const std::string s(text);
  if (s.empty()) {
    return false;
  }
  char* end = nullptr;
  value = std::strtod(s.c_str(), &end);
  return end && *end == 0 && std::isfinite(value);
}

bool ReadInt(std::string_view text, int32_t& value) {
  const std::string s(text);
  char* end = nullptr;
  const long n = std::strtol(s.c_str(), &end, 10);
  if (s.empty() || !end || *end != 0) {
    return false;
  }
  value = int32_t(n);
  return true;
}

// Every name="value" of an element's head, in order.
std::vector<std::pair<std::string, std::string>> Attributes(const std::string& head) {
  std::vector<std::pair<std::string, std::string>> out;
  size_t at = head.find_first_of(" \t\r\n");
  while (at != std::string::npos && at < head.size()) {
    const size_t eq = head.find('=', at);
    if (eq == std::string::npos) {
      break;
    }
    size_t name_start = head.find_first_not_of(" \t\r\n", at);
    std::string name = head.substr(name_start, eq - name_start);
    while (!name.empty() && (name.back() == ' ' || name.back() == '\t')) {
      name.pop_back();
    }
    const size_t open = head.find('"', eq);
    const size_t close = open == std::string::npos ? std::string::npos : head.find('"', open + 1);
    if (close == std::string::npos) {
      break;
    }
    out.emplace_back(name, xml::Attribute(head, name));
    at = close + 1;
  }
  return out;
}

// Each attribute of `head` a change; `known` says which names it takes.
template <typename Known>
void ReadChanges(const std::string& head, const std::string& where, Known known, std::vector<Change>& changes,
                 std::vector<std::string>& errors) {
  for (const auto& [name, text] : Attributes(head)) {
    if (!known(name)) {
      errors.push_back(where + ": no field \"" + name + "\"");
      continue;
    }
    Change c;
    if (!ReadChange(name, text, c)) {
      errors.push_back(where + ": " + name + "=\"" + text + "\" isn't a value (1.8, +0.1, -0.1 or x1.05)");
      continue;
    }
    changes.push_back(std::move(c));
  }
}

bool ReadPoint(const std::string& head, CurvePoint& point, std::string& error) {
  double rpm = 0, width = 800;
  if (!ReadDouble(xml::Attribute(head, "Rpm"), rpm) || rpm <= 0) {
    error = "a <Point> needs an Rpm";
    return false;
  }
  const std::string w = xml::Attribute(head, "Width");
  if (!w.empty() && (!ReadDouble(w, width) || width <= 0)) {
    error = "<Point Width> is rpm, more than 0";
    return false;
  }
  double power = 0, torque = 0;
  const bool has_power = ReadDouble(xml::Attribute(head, "Power"), power);
  const bool has_torque = ReadDouble(xml::Attribute(head, "Torque"), torque);
  if (has_power == has_torque) {
    error = "a <Point> has a Power (PS) or a Torque (kgf m), one of them";
    return false;
  }
  if (has_power) {
    torque = power / (kPsPerKgfmRpm * rpm);  // kgf m
  }
  point.rpm = float(rpm);
  point.width = float(width);
  point.newton_meters = float(torque / kKgfmPerNewtonMeter);
  return true;
}

// The body of a <Part>, <Stock> or <Level>: <Effect>, <Aero>, <Stage>, <Point>.
template <typename T>
void ReadRows(const std::string& body, Kind kind, const std::string& where, T& out, std::vector<std::string>& errors) {
  for (const xml::Element& e : xml::Elements(body, "Effect")) {
    if (!HasEffects(kind)) {
      errors.push_back(where + ": a " + Info(kind).name + " has no <Effect> row (it has <Aero> or none)");
      continue;
    }
    ReadChanges(e.head, where + " <Effect>", [&](const std::string& n) { return EffectField(kind, n) >= 0; },
                out.effects, errors);
  }
  for (const xml::Element& e : xml::Elements(body, "Aero")) {
    if (Info(kind).aero < 0) {
      errors.push_back(where + ": a " + std::string(Info(kind).name) + " has no aero record");
      continue;
    }
    ReadChanges(e.head, where + " <Aero>",
                [](const std::string& n) { return std::find(kAeroFields.begin(), kAeroFields.end(), n) != kAeroFields.end(); },
                out.aero, errors);
  }
  for (const xml::Element& e : xml::Elements(body, "Stage")) {
    if (kind != Kind::kEngine) {
      errors.push_back(where + ": only an engine part has a <Stage>");
      continue;
    }
    std::vector<Change> changes;
    ReadChanges(e.head, where + " <Stage>",
                [](const std::string& n) {
                  return std::any_of(std::begin(kStageFields), std::end(kStageFields),
                                     [&](const StageField& f) { return n == f.name; });
                },
                changes, errors);
    for (Change& c : changes) {
      for (const StageField& f : kStageFields) {
        if (c.field == f.name) {
          out.stage.push_back({f.offset, f.word, std::move(c)});
          break;
        }
      }
    }
  }
  for (const xml::Element& e : xml::Elements(body, "Point")) {
    CurvePoint point;
    std::string error;
    if (!ReadPoint(e.head, point, error)) {
      errors.push_back(where + ": " + error);
    } else {
      out.points.push_back(point);
    }
  }
}

void HashChanges(std::string& text, const std::vector<Change>& changes) {
  for (const Change& c : changes) {
    char line[96];
    std::snprintf(line, sizeof(line), "%s %d %.9g\n", c.field.c_str(), int(c.op), c.value);
    text += line;
  }
}

std::string GameplayText(Kind kind, int32_t from, int32_t doors, const std::vector<Change>& effects,
                         const std::vector<Change>& aero, const std::vector<StageChange>& stage,
                         const std::vector<CurvePoint>& points) {
  std::string text = std::string(Info(kind).name) + " " + std::to_string(from) + " " + std::to_string(doors) + "\n";
  HashChanges(text, effects);
  text += "aero\n";
  HashChanges(text, aero);
  text += "stage\n";
  for (const StageChange& s : stage) {
    HashChanges(text, {s.change});
  }
  for (const CurvePoint& p : points) {
    char line[96];
    std::snprintf(line, sizeof(line), "point %.9g %.9g %.9g\n", p.rpm, p.newton_meters, p.width);
    text += line;
  }
  return text;
}

}  // namespace

const KindInfo& Info(Kind kind) { return kKindInfo[size_t(kind) < kKinds ? size_t(kind) : 0]; }

bool KindByName(std::string_view name, Kind& kind) {
  for (size_t i = 0; i < kKinds; ++i) {
    if (name == kKindInfo[i].name) {
      kind = Kind(i);
      return true;
    }
  }
  return false;
}

const char* EffectTable(Kind kind) {
  static constexpr const char* kTables[] = {"PartEngine",     "PartIntake",     "PartExhaust",
                                            "PartNitrous",    "PartTransmission", "PartDrivetrain",
                                            "PartSuspension", "PartBrakes",     "PartWeight"};
  return HasEffects(kind) ? kTables[size_t(kind)] : nullptr;
}

bool IsAero(Kind kind) { return kind >= Kind::kFrontBumper && kind <= Kind::kBodyKit; }
bool HasEffects(Kind kind) { return kind <= Kind::kWeight; }

int EffectField(Kind kind, std::string_view field) {
  const KindInfo& info = Info(kind);
  for (int i = 0; i < kMaxEffectFields; ++i) {
    if (info.effects[i] && field == info.effects[i]) {
      return i;
    }
  }
  return -1;
}

EffectRow StockEffect(Kind kind, int32_t level, bool turbo) {
  using namespace stock;
  EffectRow row{0, 0, 0, 0};
  auto at = [&](const float* table, int count) { return level >= 0 && level < count ? table[level] : 0.0f; };
  switch (kind) {
    case Kind::kEngine:
      row = {at(turbo ? kTurboStages : kNaturalStages, 10), at(kStageIdleRise, 10), at(kStageInertia, 10), 0};
      break;
    case Kind::kIntake:
      row = {at(turbo ? kIntakeTurboTorque : kIntakeNaturalTorque, 7), at(turbo ? kIntakeTurboMass : kIntakeNaturalMass, 7),
             0, 0};
      break;
    case Kind::kExhaust:
      row = {at(turbo ? kComputerTurboTorque : kComputerNaturalTorque, 7), at(kComputerMass, 7),
             float(1.0 + double(level) * double(kCurveRisePerLevel)), 0};
      break;
    case Kind::kNitrous:
      row = {at(kExhaustMass, 7), level >= 0 && level < kNitrousLevels ? float(kNitrousAmounts[level]) : 0.0f,
             at(kNitrousFactors, kNitrousLevels), 0};
      break;
    case Kind::kTransmission: row = {at(kTransmissionMass, 7), at(kShiftTimes, 7), 0, 0}; break;
    case Kind::kDrivetrain:
      row = {at(kDrivetrainGearRise, 7), at(kDrivetrainMass, 7), at(kDrivetrainBraking, 7), at(kDrivetrainInertia, 7)};
      break;
    case Kind::kSuspension: row = {at(kSuspensionMass, 7), at(kSuspensionStiffness, 7), at(kSuspensionStiffness, 7), 0}; break;
    case Kind::kBrakes: row = {at(kBrakeHeat, 7), at(kBrakeStrength, 7), at(kBrakeMass, 7), 0}; break;
    case Kind::kWeight: row = {at(kWeightBraking, 7), at(kWeightMass, 7), at(kWeightRideHeight, 7), 0}; break;
    default: break;
  }
  return row;
}

bool ReadChange(std::string_view field, std::string_view text, Change& change) {
  change.field = std::string(field);
  if (text.empty()) {
    return false;
  }
  if (text[0] == 'x' || text[0] == 'X') {
    change.op = Change::Op::kMul;
    return ReadDouble(text.substr(1), change.value);
  }
  if (text[0] == '+' || text[0] == '-') {
    change.op = Change::Op::kAdd;
    return ReadDouble(text, change.value);
  }
  change.op = Change::Op::kSet;
  return ReadDouble(text, change.value);
}

double Apply(const Change& change, double value) {
  switch (change.op) {
    case Change::Op::kSet: return change.value;
    case Change::Op::kAdd: return value + change.value;
    case Change::Op::kMul: return value * change.value;
  }
  return value;
}

void ApplyEffects(Kind kind, EffectRow& row, const std::vector<Change>& changes) {
  for (const Change& c : changes) {
    const int i = EffectField(kind, c.field);
    if (i >= 0) {
      row[size_t(i)] = float(Apply(c, row[size_t(i)]));
    }
  }
}

CurvePoint PowerPoint(float rpm, float power, float width) {
  CurvePoint p;
  p.rpm = rpm;
  p.width = width > 0 ? width : 800.0f;
  p.newton_meters = float(double(power) / (double(kPsPerKgfmRpm) * double(rpm)) / double(kKgfmPerNewtonMeter));
  return p;
}

void ApplyCurvePoints(std::span<float, kCurvePoints> curve, float& torque, const std::vector<CurvePoint>& points) {
  if (points.empty() || !(torque > 0.0f)) {
    return;
  }
  for (const CurvePoint& p : points) {
    for (int i = 0; i < kCurvePoints; ++i) {
      const float rpm = float(i + 1) * kCurveRpmStep;
      const float distance = std::fabs(rpm - p.rpm);
      if (distance >= p.width) {
        continue;
      }
      const float share = 1.0f - distance / p.width;
      curve[size_t(i)] += p.newton_meters * share / torque;
      if (curve[size_t(i)] < 0.0f) {
        curve[size_t(i)] = 0.0f;
      }
    }
  }
  float most = 0.0f;
  for (float v : curve) {
    most = std::max(most, v);
  }
  if (most > 1.0f) {
    for (float& v : curve) {
      v = v / most;  // the highest point is exactly 1.0 (the game finds its peak by it)
    }
    torque *= most;
  }
}

std::span<const StageField> StageFields() { return kStageFields; }

void ApplyStage(std::span<uint8_t, 204> stage, const std::vector<StageChange>& changes) {
  for (const StageChange& s : changes) {
    if (s.offset + 4 > stage.size()) {
      continue;
    }
    uint8_t* at = stage.data() + s.offset;
    const uint32_t raw = uint32_t(at[0]) << 24 | uint32_t(at[1]) << 16 | uint32_t(at[2]) << 8 | at[3];
    uint32_t out;
    if (s.word) {
      out = uint32_t(int64_t(std::llround(Apply(s.change, double(raw)))));
    } else {
      out = std::bit_cast<uint32_t>(float(Apply(s.change, double(std::bit_cast<float>(raw)))));
    }
    at[0] = uint8_t(out >> 24);
    at[1] = uint8_t(out >> 16);
    at[2] = uint8_t(out >> 8);
    at[3] = uint8_t(out);
  }
}

void ApplyAero(AeroRecord& r, const std::vector<Change>& changes) {
  for (const Change& c : changes) {
    const size_t i = size_t(std::find(kAeroFields.begin(), kAeroFields.end(), c.field) - kAeroFields.begin());
    if (i < 4) {
      r.values[i] = float(Apply(c, r.values[i]));
    } else if (i < 6) {
      r.scales[i - 4] = float(Apply(c, r.scales[i - 4]));
    } else if (i == 6) {
      r.flags = uint32_t(int64_t(std::llround(Apply(c, double(r.flags)))));
    } else if (i < 9) {
      r.words[i - 7] = uint32_t(int64_t(std::llround(Apply(c, double(r.words[i - 7])))));
    }
  }
}

bool ReadPrice(std::string_view text, Price& price) {
  price = {};
  if (text.empty()) {
    return true;
  }
  price.set = true;
  if (text.starts_with("flat:")) {
    price.flat = true;
    return ReadDouble(text.substr(5), price.value) && price.value >= 0;
  }
  return ReadDouble(text, price.value) && price.value >= 0;
}

bool ParsePartsLines(const std::string& mod_xml, std::vector<PartsLine>& parts, std::vector<std::string>& errors) {
  const size_t before = errors.size();
  const std::vector<xml::Element> root = xml::Elements(mod_xml, "Mod");
  if (root.empty()) {
    return true;
  }
  for (const xml::Element& e : xml::Elements(root[0].body, "Parts")) {
    PartsLine line{xml::Attribute(e.head, "Car"), xml::Attribute(e.head, "Path")};
    if (line.car.empty() || line.path.empty()) {
      errors.push_back("MOD.xml: <Parts> needs a Car (a stock car's label or an addon car's key) and a Path");
      continue;
    }
    for (const PartsLine& other : parts) {
      if (other.car == line.car) {
        errors.push_back("MOD.xml: car " + line.car + " has two <Parts> files");
      }
    }
    parts.push_back(std::move(line));
  }
  return errors.size() == before;
}

bool ParsePartsFile(const std::string& text, const std::string& car, std::vector<PartDef>& parts,
                    std::vector<StockEdit>& stock, std::vector<std::string>& errors) {
  const size_t before = errors.size();
  const std::vector<xml::Element> root = xml::Elements(text, "Parts");
  if (root.empty()) {
    errors.push_back("parts of " + car + ": the file has no <Parts> element");
    return false;
  }
  for (const xml::Element& e : xml::Elements(root[0].body, "Part")) {
    PartDef part;
    part.car = car;
    part.key = xml::Attribute(e.head, "Key");
    const std::string where = "part " + car + "/" + part.key;
    if (!cars::ValidKey(part.key)) {
      errors.push_back("parts of " + car + ": <Part Key=\"" + part.key + "\">: a key is 1-32 letters, digits, '_', '-' or '.'");
      continue;
    }
    if (!KindByName(xml::Attribute(e.head, "Kind"), part.kind)) {
      errors.push_back(where + ": Kind \"" + xml::Attribute(e.head, "Kind") + "\" isn't a part kind");
      continue;
    }
    const std::string gameplay = xml::Attribute(e.head, "Gameplay");
    if (gameplay != "true" && gameplay != "false") {
      errors.push_back(where + ": Gameplay=\"true\" or \"false\" is required");
      continue;
    }
    part.gameplay = gameplay == "true";
    const KindInfo& info = Info(part.kind);
    const std::string from = xml::Attribute(e.head, "From");
    if (!from.empty() && (!ReadInt(from, part.from) || part.from < 0 || part.from >= info.menu)) {
      errors.push_back(where + ": From \"" + from + "\" isn't a stock level the shop has (0-" + std::to_string(info.menu - 1) + ")");
      continue;
    }
    if (part.kind == Kind::kBodyKit && part.from == 0) {
      errors.push_back(where + ": a body kit's From is a stock kit, 1 or 2 (its models, doors and mirrors)");
      continue;
    }
    const std::string doors = xml::Attribute(e.head, "Doors");
    if (!doors.empty()) {
      if (part.kind != Kind::kBodyKit || !ReadInt(doors, part.doors) || part.doors < 0 || part.doors > 2) {
        errors.push_back(where + ": Doors is a body kit's stock door place, 0-2");
        continue;
      }
    }
    if (!ReadPrice(xml::Attribute(e.head, "Price"), part.price)) {
      errors.push_back(where + ": Price is a share of the car's value (0.5) or flat:<amount>");
    }
    const std::string value = xml::Attribute(e.head, "Value");
    if (!value.empty() && (!ReadDouble(value, part.value) || part.value < 0)) {
      errors.push_back(where + ": Value is a share of the car's value");
    }
    ReadRows(e.body, part.kind, where, part, errors);
    if (!part.gameplay && (!part.effects.empty() || !part.aero.empty() || !part.stage.empty() || !part.points.empty())) {
      errors.push_back(where + ": a cosmetic part (Gameplay=\"false\") has no <Effect>, <Aero>, <Stage> or <Point>");
    }
    for (const xml::Element& m : xml::Elements(e.body, "Model")) {
      ModelLine line;
      const std::string set = xml::Attribute(m.head, "Set");
      line.set = set == "B" ? 'B' : 'A';
      line.path = xml::Attribute(m.head, "Path");
      if ((set != "A" && set != "B") || line.path.empty()) {
        errors.push_back(where + ": <Model> needs Set=\"A\" or \"B\" and a Path");
        continue;
      }
      if (info.set_a < 0) {
        errors.push_back(where + ": a " + std::string(info.name) + " has no model place of its own (it shows its From's)");
        continue;
      }
      part.models.push_back(std::move(line));
    }
    for (const PartDef& other : parts) {
      if (other.car == car && other.key == part.key) {
        errors.push_back(where + " is named twice");
      }
    }
    if (part.gameplay) {
      const std::string body = GameplayText(part.kind, part.from, part.doors, part.effects, part.aero, part.stage, part.points);
      part.hash = base::Hash64(body.data(), body.size());
    }
    parts.push_back(std::move(part));
  }
  for (const xml::Element& e : xml::Elements(root[0].body, "Stock")) {
    StockEdit edit;
    edit.car = car;
    const std::string where = "parts of " + car + ": <Stock>";
    if (!KindByName(xml::Attribute(e.head, "Kind"), edit.kind)) {
      errors.push_back(where + ": Kind \"" + xml::Attribute(e.head, "Kind") + "\" isn't a part kind");
      continue;
    }
    if (!ReadInt(xml::Attribute(e.head, "Level"), edit.level) || edit.level < 0 || edit.level >= Info(edit.kind).menu) {
      errors.push_back(where + ": Level isn't a stock level the shop has");
      continue;
    }
    edit.hidden = xml::Attribute(e.head, "Hidden") == "true";
    if (edit.hidden && edit.level == 0) {
      errors.push_back(where + ": level 0 (the stock part) can't be hidden");
      edit.hidden = false;
    }
    ReadRows(e.body, edit.kind, where, edit, errors);
    stock.push_back(std::move(edit));
  }
  return errors.size() == before;
}

void AssignLevels(std::vector<PartDef>& parts) {
  std::sort(parts.begin(), parts.end(), [](const PartDef& a, const PartDef& b) {
    return std::tie(a.car, a.kind, a.package, a.key) < std::tie(b.car, b.kind, b.package, b.key);
  });
  for (size_t i = 0; i < parts.size(); ++i) {
    const bool first = i == 0 || parts[i - 1].car != parts[i].car || parts[i - 1].kind != parts[i].kind;
    parts[i].level = first ? Info(parts[i].kind).first_addon : parts[i - 1].level + 1;
  }
}

std::vector<std::string> WheelsLines(const std::string& mod_xml) {
  std::vector<std::string> out;
  const std::vector<xml::Element> root = xml::Elements(mod_xml, "Mod");
  if (!root.empty()) {
    for (const xml::Element& e : xml::Elements(root[0].body, "Wheels")) {
      out.push_back(xml::Attribute(e.head, "Path"));
    }
  }
  return out;
}

bool ParseWheelsFile(const std::string& text, std::vector<PartDef>& wheels, std::vector<std::string>& errors) {
  std::vector<WheelBrandDef> brands;
  return ParseWheelsFile(text, wheels, brands, errors);
}

bool ParseWheelsFile(const std::string& text, std::vector<PartDef>& wheels, std::vector<WheelBrandDef>& brands,
                     std::vector<std::string>& errors) {
  const size_t before = errors.size();
  const std::vector<xml::Element> root = xml::Elements(text, "Wheels");
  if (root.empty()) {
    errors.push_back("WHEELS.xml: no <Wheels> element");
    return false;
  }
  for (const xml::Element& e : xml::Elements(root[0].body, "Brand")) {
    WheelBrandDef brand;
    brand.key = xml::Attribute(e.head, "Key");
    if (!cars::ValidKey(brand.key)) {
      errors.push_back("WHEELS.xml: <Brand Key=\"" + brand.key + "\">: a key is 1-32 letters, digits, '_', '-' or '.'");
      continue;
    }
    const std::string logo = xml::Attribute(e.head, "Logo");
    if (!logo.empty() && logo.find_first_not_of("0123456789-") == std::string::npos) {
      if (!ReadInt(logo, brand.logo) || brand.logo < 1 || brand.logo >= kWheelBrands) {
        errors.push_back("brand " + brand.key + ": Logo is a stock brand, 1-16, or a DDS file");
        continue;
      }
    } else if (!logo.empty()) {
      std::string upper = logo;
      for (char& c : upper) {
        c = char(c >= 'a' && c <= 'z' ? c - 32 : c);
      }
      if (!upper.ends_with(".DDS")) {
        errors.push_back("brand " + brand.key + ": Logo " + logo + " isn't a .dds file");
        continue;
      }
      brand.logo_path = logo;
    }
    for (const WheelBrandDef& other : brands) {
      if (other.key == brand.key) {
        errors.push_back("brand " + brand.key + " is named twice");
      }
    }
    brands.push_back(std::move(brand));
  }
  for (const xml::Element& e : xml::Elements(root[0].body, "Wheel")) {
    PartDef wheel;
    wheel.kind = Kind::kFrontWheel;
    wheel.key = xml::Attribute(e.head, "Key");
    const std::string where = "wheel " + wheel.key;
    if (!cars::ValidKey(wheel.key)) {
      errors.push_back("WHEELS.xml: <Wheel Key=\"" + wheel.key + "\">: a key is 1-32 letters, digits, '_', '-' or '.'");
      continue;
    }
    const std::string gameplay = xml::Attribute(e.head, "Gameplay");
    if (gameplay != "true" && gameplay != "false") {
      errors.push_back(where + ": Gameplay=\"true\" or \"false\" is required");
      continue;
    }
    wheel.gameplay = gameplay == "true";
    const std::string brand = xml::Attribute(e.head, "Brand");
    if (!brand.empty() && (brand[0] < '0' || brand[0] > '9') && cars::ValidKey(brand)) {
      wheel.brand_key = brand;  // an addon brand's key (checked when the brands are known)
    } else if (!ReadInt(brand, wheel.brand) || wheel.brand < 1 || wheel.brand >= kWheelBrands) {
      errors.push_back(where + ": Brand is the shop's brand list, 1-16 (0 is the car's own wheel), or an addon "
                               "brand's key");
      continue;
    }
    const std::string from = xml::Attribute(e.head, "From");
    if (from.empty() || !ReadInt(from, wheel.from) || wheel.from < 1 || wheel.from >= kStockWheels) {
      errors.push_back(where + ": From is a stock wheel number, 1-178 (its record)");
      continue;
    }
    if (!ReadPrice(xml::Attribute(e.head, "Price"), wheel.price)) {
      errors.push_back(where + ": Price is a share of the car's value or flat:<amount>");
    }
    bool sets[3] = {false, false, false};
    for (const xml::Element& m : xml::Elements(e.body, "Model")) {
      const std::string set = xml::Attribute(m.head, "Set");
      const std::string path = xml::Attribute(m.head, "Path");
      const int i = set == "T" ? 0 : set == "A" ? 1 : set == "B" ? 2 : -1;
      if (i < 0 || path.empty() || sets[i]) {
        errors.push_back(where + ": <Model> is Set=\"T\", \"A\" or \"B\" once each, with a Path");
        continue;
      }
      sets[i] = true;
      wheel.models.push_back({set[0], path});
    }
    if (!(sets[0] && sets[1] && sets[2])) {
      errors.push_back(where + ": a wheel has its three files: <Model Set=\"T\">, \"A\" and \"B\"");
      continue;
    }
    for (const PartDef& other : wheels) {
      if (other.key == wheel.key) {
        errors.push_back(where + " is named twice");
      }
    }
    if (wheel.gameplay) {
      const std::string body = "wheel " + std::to_string(wheel.from);
      wheel.hash = base::Hash64(body.data(), body.size());
    }
    wheels.push_back(std::move(wheel));
  }
  return errors.size() == before;
}

uint64_t StockEditsHash(const std::vector<StockEdit>& edits) {
  std::string text;
  for (const StockEdit& e : edits) {
    if (!e.gameplay()) {
      continue;
    }
    text += e.car + " " + std::to_string(e.level) + " ";
    text += GameplayText(e.kind, e.level, -1, e.effects, e.aero, e.stage, e.points);
  }
  return text.empty() ? 0 : base::Hash64(text.data(), text.size());
}

std::string ParkedWhere(const ParkedPart& p) {
  if (p.slot == kSaveWideSlot) {
    return "the save's shared parts";
  }
  return p.car + " (garage slot " + std::to_string(p.slot) + ")";
}

namespace {

std::string WriteEntries(const std::vector<ParkedPart>& entries, const char* root, const char* comment) {
  std::string text = std::string("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!-- ") + comment + " -->\n<" + root + ">\n";
  for (const ParkedPart& p : entries) {
    text += "  <Part" + xml::Attr("Car", p.car) + xml::Attr("Slot", std::to_string(p.slot)) + xml::Attr("Kind", p.kind) +
            xml::Attr("Key", p.part) + xml::Attr("Why", p.why) + (p.save.empty() ? std::string() : xml::Attr("Save", p.save)) +
            "/>\n";
  }
  text += std::string("</") + root + ">\n";
  return text;
}

bool ReadEntries(const std::string& text, const char* root_name, std::vector<ParkedPart>& entries) {
  entries.clear();
  const std::vector<xml::Element> root = xml::Elements(text, root_name);
  if (root.empty()) {
    return false;
  }
  for (const xml::Element& e : xml::Elements(root[0].body, "Part")) {
    ParkedPart p;
    p.car = xml::Attribute(e.head, "Car");
    int32_t slot = 0;
    ReadInt(xml::Attribute(e.head, "Slot"), slot);
    p.slot = uint32_t(slot);
    p.kind = xml::Attribute(e.head, "Kind");
    p.part = xml::Attribute(e.head, "Key");
    p.why = xml::Attribute(e.head, "Why");
    p.save = xml::Attribute(e.head, "Save");
    entries.push_back(std::move(p));
  }
  return true;
}

}  // namespace

std::string WriteParkedList(const std::vector<ParkedPart>& parked) {
  return WriteEntries(parked, "Parked",
                      "Written by SBX at each load: addon parts and cars the sidecar save keeps that couldn't go back "
                      "(docs/parts.md, \"Parked parts\").");
}

bool ReadParkedList(const std::string& text, std::vector<ParkedPart>& parked) {
  return ReadEntries(text, "Parked", parked);
}

bool NoticeLists(const ParkedPart& p) { return p.slot != kSaveWideSlot; }

std::string WriteForgetList(const std::vector<ParkedPart>& forget) {
  return WriteEntries(forget, "Forget",
                      "Written by the launcher's Mods tab: parked entries to drop from the sidecar save at the next load "
                      "(docs/parts.md, \"Parked parts\").");
}

bool ReadForgetList(const std::string& text, std::vector<ParkedPart>& forget) {
  return ReadEntries(text, "Forget", forget);
}

bool SameParked(const ParkedPart& a, const ParkedPart& b) {
  return a.car == b.car && a.slot == b.slot && a.kind == b.kind && a.part == b.part &&
         (a.save.empty() || b.save.empty() || a.save == b.save);
}

}  // namespace launcher::parts
