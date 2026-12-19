// The units setting, the readouts' conversions and the unit tags (units.h).

#include "game/units.h"

#include "base/log.h"
#include "base/settings.h"
#include "game/memory.h"
#include "hooks/toc_xml.h"

#include <cmath>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <vector>

SBX_SETTING_STRING(units, "metric", "Game", "ITC",
                   "metric: the game's km/h, km, PS, kgm and kg. imperial: mph, miles, hp, lb-ft and lb "
                   "in the HUD, menus, results and text (unit pictures from the language pack at the next "
                   "start). The car's cockpit gauges stay metric.");
// Older name, still read: on means imperial.
SBX_SETTING_BOOL(speedometer_mph, false, "Game", "ITC", "Old name for units = imperial.");

namespace units {

namespace {

using guest::At;
using guest::u16_be;

constexpr double kMilesPerKm = 0.621371192;
constexpr double kHpPerPs = 0.98632;
constexpr double kLbFtPerKgm = 7.23301385;
constexpr double kLbPerKg = 2.20462262;

std::mutex g_mutex;
std::string g_language = "EN";
// Rules per string id: imperial only, applied before the tags.
struct Rule {
  std::u16string find, with;
};
std::multimap<uint32_t, Rule> g_rules;
// Resolved copies by their text, so each lives once.
std::unordered_map<std::u16string, uint32_t> g_copies;

std::u16string FromUtf8(std::string_view s) {
  std::u16string out;
  for (size_t i = 0; i < s.size();) {
    uint32_t c = uint8_t(s[i]);
    int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    c &= extra == 3 ? 0x07 : extra == 2 ? 0x0F : extra == 1 ? 0x1F : 0x7F;
    for (int k = 1; k <= extra && i + k < s.size(); k++) {
      c = (c << 6) | (uint8_t(s[i + k]) & 0x3F);
    }
    i += size_t(extra) + 1;
    if (c >= 0x10000) {
      c -= 0x10000;
      out.push_back(char16_t(0xD800 + (c >> 10)));
      out.push_back(char16_t(0xDC00 + (c & 0x3FF)));
    } else {
      out.push_back(char16_t(c));
    }
  }
  return out;
}

// "\n" in a rule is a line break.
std::u16string Unescape(std::u16string s) {
  for (size_t at = 0; (at = s.find(u"\\n", at)) != std::u16string::npos; at++) {
    s.replace(at, 2, 1, u'\n');
  }
  return s;
}

bool Japanese() { return g_language == "JP"; }

enum class Kind { kNone, kSpeed, kDistance, kPower, kTorque, kWeight };

Kind KindOf(std::u16string_view name) {
  if (name == u"speed") return Kind::kSpeed;
  if (name == u"dist") return Kind::kDistance;
  if (name == u"power") return Kind::kPower;
  if (name == u"torque") return Kind::kTorque;
  if (name == u"weight") return Kind::kWeight;
  return Kind::kNone;
}

// `label`: a unit standing alone ({u:...}); else after a number in a sentence.
std::u16string UnitWord(Kind kind, bool imperial, bool label) {
  if (!imperial) {
    switch (kind) {
      case Kind::kSpeed: return u"km/h";
      case Kind::kDistance: return u"km";
      case Kind::kPower: return u"PS";
      case Kind::kTorque: return u"kgm";
      case Kind::kWeight: return u"kg";
      default: return {};
    }
  }
  switch (kind) {
    case Kind::kSpeed: return u"mph";
    case Kind::kDistance: return Japanese() ? u"マイル" : label ? u"mi" : u"miles";
    case Kind::kPower: return u"hp";
    case Kind::kTorque: return u"lb-ft";
    case Kind::kWeight: return u"lb";
    default: return {};
  }
}

bool IsDigit(char16_t c) { return (c >= u'0' && c <= u'9') || (c >= u'０' && c <= u'９'); }

// Parses "300", "３００", "39.6"; false if anything else is in it.
bool ParseNumber(std::u16string_view text, double& value, bool& wide) {
  std::string ascii;
  wide = false;
  for (char16_t c : text) {
    if (c >= u'０' && c <= u'９') {
      ascii.push_back(char('0' + (c - u'０')));
      wide = true;
    } else if (c >= u'0' && c <= u'9') {
      ascii.push_back(char(c));
    } else if (c == u'.' || c == u'．') {
      ascii.push_back('.');
    } else if (c == u',' || c == u'，') {
    } else {
      return false;
    }
  }
  if (ascii.empty()) {
    return false;
  }
  value = std::strtod(ascii.c_str(), nullptr);
  return true;
}

std::u16string Digits(double value, int decimals, bool wide) {
  char buffer[32];
  std::snprintf(buffer, sizeof buffer, "%.*f", decimals, value);
  std::u16string out;
  for (const char* p = buffer; *p != 0; p++) {
    char16_t c = char16_t(*p);
    if (wide && c >= u'0' && c <= u'9') {
      c = char16_t(u'０' + (c - u'0'));
    } else if (wide && c == u'.') {
      c = u'．';
    }
    out.push_back(c);
  }
  return out;
}

// Rounded half away from zero to `decimals` (0 or 1).
std::u16string Rounded(double value, int decimals, bool wide) {
  const double scale = decimals == 0 ? 1.0 : 10.0;
  return Digits(std::round(value * scale) / scale, decimals, wide);
}

// An imperial figure in text: distances to one decimal; the others whole, or
// to one decimal when the metric figure has one (39.6 kgm).
std::u16string Converted(Kind kind, double value, bool decimal, bool wide) {
  const int decimals = decimal ? 1 : 0;
  switch (kind) {
    case Kind::kSpeed: return Rounded(value * kMilesPerKm, decimals, wide);
    case Kind::kDistance: return Rounded(value * kMilesPerKm, 1, wide);
    case Kind::kPower: return Rounded(value * kHpPerPs, decimals, wide);
    case Kind::kTorque: return Rounded(value * kLbFtPerKgm, decimals, wide);
    case Kind::kWeight: return Rounded(value * kLbPerKg, decimals, wide);
    default: return {};
  }
}

bool HasDecimal(std::u16string_view text) {
  return text.find(u'.') != std::u16string_view::npos || text.find(u'．') != std::u16string_view::npos;
}

// One tag's text, without its braces: "u:speed", "speed:300", "dist:200|125",
// "x:metric text|imperial text". False if it isn't one.
bool ResolveTag(std::u16string_view tag, bool imperial, std::u16string& out) {
  const size_t colon = tag.find(u':');
  if (colon == std::u16string_view::npos) {
    return false;
  }
  const std::u16string_view name = tag.substr(0, colon);
  std::u16string_view argument = tag.substr(colon + 1);
  if (name == u"x") {
    const size_t bar = argument.find(u'|');
    if (bar == std::u16string_view::npos) {
      return false;
    }
    out = std::u16string(imperial ? argument.substr(bar + 1) : argument.substr(0, bar));
    return true;
  }
  if (name == u"u") {
    const Kind kind = KindOf(argument);
    if (kind == Kind::kNone) {
      return false;
    }
    out = UnitWord(kind, imperial, true);
    return true;
  }
  const Kind kind = KindOf(name);
  if (kind == Kind::kNone) {
    return false;
  }
  std::u16string_view written;  // A hand-rounded imperial figure.
  if (const size_t bar = argument.find(u'|'); bar != std::u16string_view::npos) {
    written = argument.substr(bar + 1);
    argument = argument.substr(0, bar);
  }
  double value = 0.0;
  bool wide = false;
  if (!ParseNumber(argument, value, wide)) {
    return false;
  }
  std::u16string number = !imperial         ? std::u16string(argument)
                          : !written.empty() ? std::u16string(written)
                                             : Converted(kind, value, HasDecimal(argument), wide);
  out = number + (Japanese() ? u"" : u" ") + UnitWord(kind, imperial, false);
  return true;
}

std::u16string ResolveTags(const std::u16string& text, bool imperial) {
  std::u16string out;
  out.reserve(text.size());
  for (size_t at = 0; at < text.size();) {
    if (text[at] == u'{') {
      const size_t close = text.find(u'}', at + 1);
      std::u16string resolved;
      if (close != std::u16string::npos &&
          ResolveTag(std::u16string_view(text).substr(at + 1, close - at - 1), imperial, resolved)) {
        out += resolved;
        at = close + 1;
        continue;
      }
    }
    out.push_back(text[at++]);
  }
  return out;
}

}  // namespace

bool Imperial() { return SBX_GET(units) == "imperial" || SBX_GET(speedometer_mph); }

uint32_t ShownSpeed(uint32_t kmh) { return Imperial() ? uint32_t(double(kmh) * kMilesPerKm) : kmh; }
double ShownSpeed(double kmh) { return Imperial() ? kmh * kMilesPerKm : kmh; }
double ShownDistance(double km) { return Imperial() ? km * kMilesPerKm : km; }
uint32_t ShownWeight(uint32_t kg) {
  return Imperial() ? uint32_t(std::lround(double(int32_t(kg)) * kLbPerKg)) : kg;
}
uint32_t ShownPower(uint32_t ps) {
  return Imperial() ? uint32_t(std::lround(double(int32_t(ps)) * kHpPerPs)) : ps;
}
double ShownTorque(double kgm) { return Imperial() ? kgm * kLbFtPerKgm : kgm; }

void SetLanguage(const std::filesystem::path& addon, const std::string& code) {
  std::lock_guard lock(g_mutex);
  g_language = toc_xml::Upper(code);
  g_rules.clear();
  if (addon.empty()) {
    return;
  }
  const std::filesystem::path file = toc_xml::Resolve(addon, "LANGUAGE/" + g_language + "/UNITS/UNITS.xml");
  std::error_code ec;
  if (file.empty() || !std::filesystem::is_regular_file(file, ec)) {
    return;
  }
  const std::string text = toc_xml::Read(file);
  size_t count = 0;
  for (const toc_xml::Element& e : toc_xml::Elements(text, "Replace")) {
    const std::string id = toc_xml::Attribute(e.head, "Id");
    const std::string find = toc_xml::Attribute(e.head, "Find");
    if (id.empty() || find.empty()) {
      continue;
    }
    g_rules.emplace(uint32_t(std::strtoul(id.c_str(), nullptr, 10)),
                    Rule{Unescape(FromUtf8(find)), Unescape(FromUtf8(toc_xml::Attribute(e.head, "With")))});
    count++;
  }
  SBX_LOG_INFO("units: {} rules for language {}", count, g_language);
}

std::filesystem::path ImperialTextures(const std::filesystem::path& addon, const std::string& code) {
  if (!Imperial() || addon.empty()) {
    return {};
  }
  return toc_xml::FileIn(toc_xml::Resolve(addon, "LANGUAGE/" + toc_xml::Upper(code) + "/UNITS/IMPERIAL"),
                         "IMPERIAL.xml");
}

uint32_t Resolve(guest::Guest& g, uint32_t id, uint32_t text) {
  if (text == 0) {
    return text;
  }
  const bool imperial = Imperial();
  const u16_be* p = At<u16_be>(text);
  bool tagged = false;
  size_t length = 0;
  for (; length < 0x8000 && p[length] != 0; length++) {
    tagged = tagged || p[length] == u'{';
  }
  std::lock_guard lock(g_mutex);
  const auto rules = g_rules.equal_range(id);
  const bool ruled = imperial && rules.first != rules.second;
  if (!tagged && !ruled) {
    return text;
  }
  std::u16string source(length, u'\0');
  for (size_t i = 0; i < length; i++) {
    source[i] = char16_t(uint16_t(p[i]));
  }
  if (ruled) {
    for (auto it = rules.first; it != rules.second; ++it) {
      if (const size_t at = source.find(it->second.find); at != std::u16string::npos) {
        source.replace(at, it->second.find.size(), it->second.with);
      }
    }
  }
  const std::u16string resolved = ResolveTags(source, imperial);
  if (resolved == source && !ruled) {
    return text;  // braces that weren't tags
  }
  if (const auto it = g_copies.find(resolved); it != g_copies.end()) {
    return it->second;
  }
  const uint32_t bytes = uint32_t(resolved.size() + 1) * 2;
  const uint32_t copy = game::memory::OperatorNew(g, bytes);
  if (copy == 0) {
    return text;
  }
  u16_be* out = At<u16_be>(copy);
  for (size_t i = 0; i < resolved.size(); i++) {
    out[i] = uint16_t(resolved[i]);
  }
  out[resolved.size()] = 0;
  g_copies.emplace(resolved, copy);
  return copy;
}

}  // namespace units
