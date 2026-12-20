// Two-tone paint swatches in the car color select (--two_tone_swatches). A car whose
// paints have a drawn second color (shared pair 1004 materials: the L86/T86 lower body
// and the SUPRA70's beltline trim, docs/game_data.md "Paint") shows that color as the
// lower half of each swatch. The screen's XMD needs each row's `color_lower` picture,
// behind the pill, with the pill cut to its top half (the color screens in
// PATCH_DATA/BUILD/UI); a screen without it is left as it is. A car's
// default can be changed in PATCH_DATA/BUILD/CARS/PAINT.xml:
//
//   <Paint>
//     <Car Id="SUPRA70" TwoTone="0"/>
//   </Paint>

#include "base/launch.h"
#include "base/settings.h"
#include "game/car_dealer.h"
#include "game/car_makers.h"
#include "game/car_screens.h"
#include "game/car_spec.h"
#include "game/guest_types.h"
#include "game/type12_mode.h"
#include "game/ui_movie_nodes.h"
#include "guest.h"
#include "launcher/loose_data.h"
#include "hooks/paint_swatches.h"
#include "hooks/patch_loader.h"
#include "hooks/toc_xml.h"
#include "base/log.h"


#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <string>

SBX_SETTING_BOOL(two_tone_swatches, true, "Game", "Cars", "Two-tone paint swatches.");

namespace {

using game::CarDealerEntry;
using game::CarDealerList;
using game::CarSpec;
using game::MovieGroup;
using game::MovieNode;
using game::Paint;
using game::SwatchRecord;
using guest::At;
using guest::Guest;
using guest::f32_be;
using guest::i32_be;
using guest::u32_be;

constexpr uint32_t kCarDealer = 0x826C7E9C;  // The car dealer's list (writable).

// The dealer list's swatch records (CarShop::OpenColorSelect, sub_82182650): an
// array of pointers at +1140, its count at +1192.
constexpr uint32_t kSwatchRecords = 1140;
constexpr uint32_t kSwatchCount = 1192;

// The constants OpenColorSelect makes a record with.
constexpr uint32_t kMetallicValueBump = 0x82002FD4;  // Added to a type 1 paint's value.
constexpr uint32_t kOtherValueBump = 0x82002FD8;     // Added to the others'.
constexpr uint32_t kByteToUnit = 0x820021C0;         // Saturation and value x this.
constexpr uint32_t kUnitToByte = 0x82000C54;         // The RGB x this.

constexpr char kLowerHalf[] = "color_lower";  // The lower half's name in the screens.

// The cars whose models have pair-1004 materials, by car id.
constexpr uint32_t kL86 = 18;
constexpr uint32_t kT86 = 20;
constexpr uint32_t kSupra70 = 22;

bool On() { return SBX_GET(two_tone_swatches); }

// PAINT.xml's TwoTone values by car (the spec's id, e.g. SUPRA70), read once.
const std::map<std::string, bool>& Overrides() {
  static std::map<std::string, bool> overrides;
  static std::once_flag once;
  std::call_once(once, [] {
    const auto file = toc_xml::Resolve(
        launcher::loose::PatchFolder(
            sbx::launch::LayerParent(patch_loader::GameDataRoot(), "PATCH_DATA") / "PATCH_DATA", false),
        "CARS/PAINT.xml");
    if (file.empty()) {
      return;
    }
    for (const auto& car : toc_xml::Elements(toc_xml::Read(file), "Car")) {
      const std::string id = toc_xml::Upper(toc_xml::Attribute(car.head, "Id"));
      const std::string two_tone = toc_xml::Attribute(car.head, "TwoTone");
      if (!id.empty() && !two_tone.empty()) {
        overrides[id] = two_tone != "0";
      }
    }
    SBX_LOG_INFO("two_tone_swatches: {} car(s) set in {}", overrides.size(), file.string());
  });
  return overrides;
}

bool IsTwoTone(uint32_t car_id, const CarSpec& spec) {
  const char* raw = reinterpret_cast<const char*>(&spec.paints);  // The paints start with the id.
  std::string id(raw, strnlen(raw, 8));
  id.erase(id.find_last_not_of(' ') + 1);
  const auto& overrides = Overrides();
  if (auto it = overrides.find(toc_xml::Upper(id)); it != overrides.end()) {
    return it->second;
  }
  return car_id == kL86 || car_id == kT86 || car_id == kSupra70;
}

// The row's `color_lower` picture, or 0.
uint32_t LowerHalf(uint32_t row) {
  MovieGroup* scene = At<MovieGroup>(row);
  const uint32_t count = scene->scene_child_count;
  for (uint32_t k = 0; k < count; k++) {
    const uint32_t child = scene->EntryAt(scene->children + k)->value;
    if (child != 0 && std::strncmp(At<MovieNode>(child)->name, kLowerHalf, 16) == 0) {
      return child;
    }
  }
  return 0;
}

// A color as OpenColorSelect draws a swatch: the value bumped by the paint type and
// clamped, HSV to RGB (sub_8226F9D8), times kUnitToByte, truncated.
void SwatchColor(Guest& g, uint16_t type, uint16_t hue, uint8_t saturation, uint8_t value,
                 int32_t (&rgb)[3]) {
  const int32_t bump = int32_t(*At<u32_be>(type == Paint::kTwoShade ? kMetallicValueBump
                                                                     : kOtherValueBump));
  const int32_t bumped = std::clamp(int32_t(value) + bump, 0, 255);
  const float to_unit = *At<f32_be>(kByteToUnit);
  guest::StackFrame frame(g.ctx, 128);
  f32_be* hsv = At<f32_be>(frame.Local(80));
  f32_be* out = At<f32_be>(frame.Local(96));
  hsv[0] = float(hue);
  hsv[1] = float(saturation) * to_unit;
  hsv[2] = float(bumped) * to_unit;
  game::HsvToRgbColor(g, At<guest::f32_be>(frame.Local(96)),
                      At<guest::f32_be>(frame.Local(80)));  // HSV to RGB
  const float to_byte = *At<f32_be>(kUnitToByte);
  for (int i = 0; i < 3; i++) {
    rgb[i] = int32_t(float(out[i]) * to_byte);
  }
}

}  // namespace

// Swatch::SetColor (sub_8217F160): r3 the row, r4 its record; the row's child 2 (the
// pill) gets the record's color. Then the row's lower half gets the second color.
void hooks::PaintSwatches_SetColor(guest::Guest& g, uint32_t row, uint32_t record_address) {
  game::CarDealerSetSwatchColor(guest::At<game::MovieGroup>(row),
                                guest::At<game::SwatchRecord>(record_address));
  if (!On() || row == 0 || record_address == 0) {
    return;
  }
  const uint32_t lower = LowerHalf(row);
  if (lower == 0) {
    return;
  }
  MovieNode* half = At<MovieNode>(lower);
  const SwatchRecord* record = At<SwatchRecord>(record_address);
  half->red = int32_t(record->red);  // One color unless the car is two-tone.
  half->green = int32_t(record->green);
  half->blue = int32_t(record->blue);

  // The record's paint: its place in the dealer list's records; the car shown.
  const uint32_t list_address = *At<u32_be>(kCarDealer);
  if (list_address == 0) {
    return;
  }
  const CarDealerList* list = At<CarDealerList>(list_address);
  const uint32_t count = *At<u32_be>(list_address + kSwatchCount);
  uint32_t paint = count;
  for (uint32_t i = 0; i < count; i++) {
    if (*guest::Element<u32_be>(list_address + kSwatchRecords, i) == record_address) {
      paint = i;
      break;
    }
  }
  // `entries` points at the table of entry pointers.
  const uint32_t entry_address = *guest::Element<u32_be>(
      uint32_t(list->entries), uint32_t(int32_t(list->first) + int32_t(list->offset)));
  if (paint == count || entry_address == 0) {
    return;
  }
  const CarDealerEntry* entry = At<CarDealerEntry>(entry_address);
  const CarSpec* spec = At<CarSpec>(entry_address);
  if (paint >= uint32_t(spec->paints.unknown_268) || !IsTwoTone(entry->car_id, *spec)) {
    return;
  }
  const Paint& p = spec->paints.paints[paint];
  int32_t rgb[3];
  SwatchColor(g, uint16_t(p.type), uint16_t(p.unknown_8), p.unknown_10[0], p.unknown_10[1], rgb);
  half->red = rgb[0];
  half->green = rgb[1];
  half->blue = rgb[2];
}

extern "C" GUEST_FUNC(sub_8217F160) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  hooks::PaintSwatches_SetColor(g, ctx.r3.u32, ctx.r4.u32);
}
