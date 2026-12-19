// The course's route (--native_track_route).
//
// The float math matches the guest code step for step: X360 replays depend on it.
// Still recompiled: the unit vector SlicePoint's far points use (sub_820F8E80).

#include "game/track_route.h"
#include "base/integer_ops.h"
#include "game/vector_unit.h"

#include <cmath>
#include <iterator>

#include <simde/x86/sse4.1.h>

#include "base/settings.h"

SBX_SETTING_BOOL(native_track_route, true, "Overrides", "Race",
                 "Course route and track positions.");

namespace game::track_route {

using guest::At;
using guest::Guest;

namespace {

// For the functions that take no route.
const Route* GameRoute() { return At<Route>(kRoute); }

const Section* SectionOf(const Route* route, const Place& place) {
  return route->SectionAt(place.section);
}

constexpr float kBoundsMargin = 20.0f;      // 0x82002520: sections' bounds widening.
constexpr float kNoDistance = 10000.0f;     // 0x820027CC: not linked (also 100 m squared).
constexpr float kShoulder = 0.5f;           // 0x82001BDC
constexpr float kFlatHeight = 9.0f;         // 0x8200681C: OnSlice's squared height ignored.
constexpr float kSideRoadScore = 10.0f;     // 0x82001FB0: added for sections of kinds 1 to 4.
constexpr float kFullSearchHeight = 100.0f; // 0x82002A10: Follow's full search, squared.
// The default branch masks (one mask, then 0): every branch but 7, 8 and 29.
constexpr uint32_t kMainRoadMasks = 0x82008948;
// In SpecialSection's order.
constexpr int16_t kSpecialSections[] = {293, 230, 156, 20, 39, 77};

// The guest code turns flush-to-zero off before each scalar float step.
void ScalarFloats(Guest& g) { g.ctx.fpscr.disableFlushMode(); }

// a * b + c, rounded once.
float MulAdd(float a, float b, float c) {
  return float(std::fma(double(a), double(b), double(c)));
}
// -(a * b - c), rounded once.
float NegMulSub(float a, float b, float c) {
  return -float(std::fma(double(a), double(b), -double(c)));
}

using game::vu::SquaredLength;

float Between(Guest& g, const Point3& a, const Point3& b) {
  ScalarFloats(g);
  const float dx = a.x - b.x;
  const float dy = a.y - b.y;
  const float dz = a.z - b.z;
  return std::sqrt(SquaredLength(g, dx, dy, dz));
}

void SetPoint(Point3* out, float x, float y, float z) {
  out->x = x;
  out->y = y;
  out->z = z;
}

// -1 when none links there.
int FindLink(const Section* section, int16_t number) {
  for (int i = 0; i < Section::kLinks; i++) {
    if (section->links[i].section == number) {
      return i;
    }
  }
  return -1;
}

bool HasBackLink(const Section* section) {
  for (int i = Section::kBack; i < Section::kBack + 3; i++) {
    if (section->links[i].section != -1) {
      return true;
    }
  }
  return false;
}

// The slice step across a link.
int32_t LinkDirection(int link) {
  if (link < Section::kBack) {
    return 1;
  }
  if (link < Section::kLeft) {
    return -1;
  }
  return 0;
}

bool SectionOnRoute(const Route* route, int16_t section) {
  return section >= 0 && section < int32_t(route->file->section_count);
}

bool OnRoute(const Route* route, const Place& place) {
  return SectionOnRoute(route, place.section) && place.slice >= 0 &&
         place.slice < SectionOf(route, place)->slice_count;
}

void ToStart(Place* place) {
  place->section = 0;
  place->slice = 0;
}

// The lane carried over a link: the link's lane, else the last lane (link 0)
// or the first, clamped to the new section's lanes.
void CarryLane(const Route* route, const Place* place, i16_be* lane, int link) {
  const int16_t carried = int16_t(LinkLane(route, place, link, *lane));
  *lane = carried;
  const int32_t lanes = SectionOf(route, *place)->SliceAt(0).lanes & 0x0F;
  if (carried >= 0) {
    if (carried >= lanes) {
      *lane = int16_t(lanes - 1);
    }
  } else {
    *lane = link == 0 ? int16_t(lanes - 1) : int16_t(0);
  }
}

void TakeForward(Place* place, int16_t section, int32_t slice_count) {
  place->section = section;
  place->slice = int16_t(place->slice - slice_count);
}

}  // namespace

// --- Places and the linear index ---

// TrackRoute::ToIndex: an index over all slices in table order.
int32_t ToIndex(Place place) {
  const Route* route = GameRoute();
  const int32_t count = int32_t(route->file->section_count);
  int32_t section = place.section;
  int32_t in_table = section < 0 ? 0 : (section > count - 1 ? count - 1 : section);
  int32_t index = place.slice;
  if (section >= count) {
    index += route->SectionAt(uint16_t(in_table))->slice_count;
  }
  for (int32_t i = 0; i < in_table; i++) {
    index += route->SectionAt(uint16_t(i))->slice_count;
  }
  return index;
}

// TrackRoute::FromIndex
Place FromIndex(int32_t index) {
  const Route* route = GameRoute();
  const int32_t count = int32_t(route->file->section_count);
  int32_t section = 0;
  while (section < count) {
    const int32_t slices = route->SectionAt(uint16_t(section))->slice_count;
    if (index < slices) {
      break;
    }
    index -= slices;
    section++;
  }
  if (section >= count) {
    index += route->SectionAt(uint16_t(count - 1))->slice_count;
  }
  if (section > count - 1) {
    section = count - 1;
  }
  Place place;
  place.section = int16_t(section);
  const int32_t last = route->SectionAt(uint16_t(place.section))->slice_count - 1;
  place.slice = int16_t(index < 0 ? 0 : (index > last ? last : index));
  return place;
}

// TrackRoute::ClampPosition: overflow goes to the next section in table
// order, not by the links.
Place ClampPlace(Place place) { return FromIndex(ToIndex(place)); }

// --- Links ---

// TrackRoute::Link: falls back to link 0 or 3, then the section itself.
int16_t Link(const Route* route, uint16_t section, uint16_t index) {
  const Section* from = route->SectionAt(section);
  const int16_t to = from->links[index].section;
  if (to != -1) {
    return to;
  }
  const int16_t first = from->links[index < 3 ? Section::kForward : Section::kBack].section;
  if (first != -1) {
    return first;
  }
  return int16_t(section);
}

// TrackRoute::StepBack
bool StepBack(const Route* route, Place* place) {
  const Section* section = SectionOf(route, *place);
  for (int i = Section::kBack + 2; i >= Section::kBack; i--) {
    const Place& link = section->links[i];
    if (link.section == -1) {
      continue;
    }
    if (i > Section::kBack) {
      const Section* to = route->SectionAt(link.section);
      const int kind = to->Kind();
      if (kind == 1 || kind == 3) {
        continue;
      }
      if (to->branch == 7 || to->branch == 13 || to->branch == 29) {
        continue;
      }
      if (!HasBackLink(to)) {
        continue;
      }
    }
    place->section = link.section;
    place->slice = int16_t(route->SectionAt(link.section)->slice_count + place->slice);
    return true;
  }
  return false;
}

// TrackRoute::StepForward
bool StepForward(const Route* route, Place* place, int32_t slice_count) {
  const Section* section = SectionOf(route, *place);
  for (int i = Section::kForward + 2; i >= Section::kForward; i--) {
    const Place& link = section->links[i];
    if (link.section == -1) {
      continue;
    }
    if (i > Section::kForward) {
      const int kind = route->SectionAt(link.section)->Kind();
      if (kind == 2 || kind == 4) {
        continue;
      }
    }
    TakeForward(place, link.section, slice_count);
    return true;
  }
  return false;
}

// TrackRoute::BranchesMatching: returns the count (at most 3).
int32_t BranchesMatching(const Route* route, Branch* out, const Section* section, uint32_t mask) {
  int32_t count = 0;
  for (int i = Section::kForward; i < Section::kForward + 3; i++) {
    const Place& link = section->links[i];
    if (link.section == -1) {
      continue;
    }
    const Section* to = route->SectionAt(link.section);
    const int kind = to->Kind();
    if (kind == 2 || kind == 4) {
      continue;
    }
    if ((base::Bit(to->branch) & mask) == 0) {
      continue;
    }
    out[count].section = link.section;
    out[count].link = int16_t(i);
    count++;
  }
  return count;
}

// TrackRoute::StepAlongPath: the path ends with a negative section.
bool StepAlongPath(const Route* route, Place* place, int32_t slice_count, const i16_be* path) {
  const Section* section = SectionOf(route, *place);
  for (const i16_be* entry = path; *entry >= 0; entry++) {
    for (int i = Section::kForward; i < Section::kForward + 3; i++) {
      const int16_t to = section->links[i].section;
      if (to != -1 && to == *entry) {
        TakeForward(place, to, slice_count);
        return true;
      }
    }
  }
  return false;
}

// TrackRoute::LinkLane
int32_t LinkLane(const Route* route, const Place* place, int32_t link, int32_t lane) {
  const Section* section = SectionOf(route, *place);
  if (section->links[link].section == -1) {
    return -1;
  }
  return section->link_lanes[link * Section::kLaneSlots + lane];
}

// TrackRoute::StepForwardMasked: masks end with 0.
bool StepForwardMasked(const Route* route, Place* place, int32_t slice_count, const u32_be* masks) {
  const Section* section = SectionOf(route, *place);
  for (const u32_be* mask = masks; *mask != 0; mask++) {
    Branch matches[3];
    if (BranchesMatching(route, matches, section, *mask) > 0) {
      TakeForward(place, matches[0].section, slice_count);
      return true;
    }
  }
  return StepForward(route, place, slice_count);
}

// TrackRoute::StepForwardLane: the lanes of skipped links still count.
bool StepForwardLane(const Route* route, Place* place, i16_be* lane, int32_t slice_count) {
  const Section* section = SectionOf(route, *place);
  int32_t lanes = 0;
  for (int i = Section::kForward; i < Section::kForward + 3; i++) {
    const int16_t to = section->links[i].section;
    if (to < 0) {
      continue;
    }
    const Section* next = route->SectionAt(to);
    lanes += next->SliceAt(0).lanes & 0x0F;
    const int kind = next->Kind();
    if (kind == 1 || kind == 3 || kind == 4) {
      continue;
    }
    if (*lane < lanes) {
      TakeForward(place, to, slice_count);
      CarryLane(route, place, lane, i);
      return true;
    }
  }
  for (int i = Section::kForward + 2; i >= Section::kForward; i--) {
    const int16_t to = section->links[i].section;
    if (to < 0) {
      continue;
    }
    const int kind = route->SectionAt(to)->Kind();
    if (kind == 1 || kind == 3 || kind == 4) {
      continue;
    }
    TakeForward(place, to, slice_count);
    const int16_t last = int16_t((SectionOf(route, *place)->SliceAt(0).lanes & 0x0F) - 1);
    *lane = last >= 0 ? last : int16_t(0);
    return true;
  }
  return false;
}

// TrackRoute::StepForwardLaneMasked
bool StepForwardLaneMasked(const Route* route, Place* place, i16_be* lane, int32_t slice_count,
                           const u32_be* masks) {
  const Section* section = SectionOf(route, *place);
  for (const u32_be* mask = masks; *mask != 0; mask++) {
    Branch matches[3];
    const int32_t count = BranchesMatching(route, matches, section, *mask);
    if (count <= 0) {
      continue;
    }
    int32_t lanes = 0;
    for (int i = Section::kForward; i < Section::kForward + 3; i++) {
      const int16_t to = section->links[i].section;
      if (to < 0) {
        continue;
      }
      lanes += route->SectionAt(to)->SliceAt(0).lanes & 0x0F;
      if (i != matches[0].link) {
        continue;
      }
      if (*lane < lanes || count <= 1) {
        TakeForward(place, matches[0].section, slice_count);
        CarryLane(route, place, lane, i);
        return true;
      }
    }
  }
  return false;
}

// TrackRoute::TakeBranch: moves an off-section place into the n-th linked
// section; side-road links count after the others.
bool TakeBranch(const Route* route, Place* place, int32_t branch) {
  if (OnRoute(route, *place)) {
    return true;
  }
  const Section* section = SectionOf(route, *place);
  const int32_t slice = place->slice;
  int32_t counted = 0;
  auto take = [&](int16_t to, int32_t new_slice) {
    place->section = to;
    place->slice = int16_t(new_slice);
    return Normalize(route, place, nullptr);
  };
  if (slice >= 0) {
    auto to_side_road = [&](const Place& link) {
      const int kind = route->SectionAt(link.section)->Kind();
      return kind == 2 || kind == 4;
    };
    for (int i = Section::kForward + 2; i >= Section::kForward; i--) {
      const Place& link = section->links[i];
      if (link.section == -1 || (i > Section::kForward && to_side_road(link))) {
        continue;
      }
      if (counted >= branch) {
        return take(link.section, slice - section->slice_count);
      }
      counted++;
    }
    for (int i = Section::kForward + 2; i > Section::kForward; i--) {
      const Place& link = section->links[i];
      if (link.section == -1 || !to_side_road(link)) {
        continue;
      }
      if (counted >= branch) {
        return take(link.section, slice - section->slice_count);
      }
      counted++;
    }
    return false;
  }
  auto from_side_road = [&](const Place& link) {
    const int kind = route->SectionAt(link.section)->Kind();
    return kind == 1 || kind == 3;
  };
  for (int i = Section::kBack + 2; i >= Section::kBack; i--) {
    const Place& link = section->links[i];
    if (link.section == -1) {
      continue;
    }
    if (i > Section::kBack &&
        (from_side_road(link) || !HasBackLink(route->SectionAt(link.section)))) {
      continue;
    }
    if (counted >= branch) {
      return take(link.section, route->SectionAt(link.section)->slice_count + slice);
    }
    counted++;
  }
  for (int i = Section::kBack + 2; i > Section::kBack; i--) {
    const Place& link = section->links[i];
    if (link.section == -1 || !from_side_road(link)) {
      continue;
    }
    if (counted >= branch) {
      return take(link.section, route->SectionAt(link.section)->slice_count + slice);
    }
    counted++;
  }
  return false;
}

// --- Normalizing a place ---

// TrackRoute::NormalizeBack
bool NormalizeBack(const Route* route, Place* place) {
  while (place->slice < 0) {
    if (!StepBack(route, place)) {
      if (place->section >= 0) {
        place->slice = 0;
      } else {
        ToStart(place);
      }
      return false;
    }
  }
  return true;
}

// TrackRoute::NormalizeForward
bool NormalizeForward(const Route* route, Place* place, const u32_be* masks) {
  for (;;) {
    const int32_t slice_count = SectionOf(route, *place)->slice_count;
    if (place->slice < slice_count) {
      return true;
    }
    const bool stepped = masks != nullptr ? StepForwardMasked(route, place, slice_count, masks)
                                          : StepForward(route, place, slice_count);
    if (!stepped) {
      if (place->section >= 0) {
        place->slice = int16_t(slice_count - 1);
      } else {
        ToStart(place);
      }
      return false;
    }
  }
}

// TrackRoute::NormalizeForwardPath
bool NormalizeForwardPath(const Route* route, Place* place, const i16_be* path,
                          const u32_be* masks) {
  if (path != nullptr) {
    for (;;) {
      const int32_t slice_count = SectionOf(route, *place)->slice_count;
      if (place->slice < slice_count) {
        return true;
      }
      if (!StepAlongPath(route, place, slice_count, path) &&
          !StepForward(route, place, slice_count)) {
        break;
      }
    }
  }
  return NormalizeForward(route, place, masks);
}

// TrackRoute::Normalize: a place left off the route goes to the start.
bool Normalize(const Route* route, Place* place, const u32_be* masks) {
  if (OnRoute(route, *place)) {
    return true;
  }
  if (SectionOnRoute(route, place->section)) {
    if (NormalizeBack(route, place) && NormalizeForward(route, place, masks)) {
      return true;
    }
    if (OnRoute(route, *place)) {
      return false;
    }
  }
  ToStart(place);
  return false;
}

// TrackRoute::NormalizePath
bool NormalizePath(const Route* route, Place* place, const i16_be* path, const u32_be* masks) {
  if (OnRoute(route, *place)) {
    return true;
  }
  if (SectionOnRoute(route, place->section)) {
    if (NormalizeBack(route, place) && NormalizeForwardPath(route, place, path, masks)) {
      return true;
    }
    if (OnRoute(route, *place)) {
      return false;
    }
  }
  ToStart(place);
  return false;
}

// TrackRoute::NormalizeLane
bool NormalizeLane(const Route* route, Place* place, i16_be* lane) {
  if (OnRoute(route, *place)) {
    return true;
  }
  if (place->slice >= 0) {
    for (;;) {
      const int32_t slice_count = SectionOf(route, *place)->slice_count;
      if (place->slice < slice_count) {
        return true;
      }
      if (!StepForwardLane(route, place, lane, slice_count)) {
        return Normalize(route, place, nullptr);
      }
    }
  }
  if (NormalizeBack(route, place)) {
    return true;
  }
  if (!OnRoute(route, *place)) {
    ToStart(place);
  }
  return false;
}

// TrackRoute::NormalizeLaneMasked
bool NormalizeLaneMasked(const Route* route, Place* place, i16_be* lane, const u32_be* masks) {
  if (OnRoute(route, *place)) {
    return true;
  }
  if (SectionOnRoute(route, place->section)) {
    if (place->slice >= 0) {
      for (;;) {
        const int32_t slice_count = SectionOf(route, *place)->slice_count;
        if (place->slice < slice_count) {
          return true;
        }
        if (!StepForwardLaneMasked(route, place, lane, slice_count, masks)) {
          return NormalizeLane(route, place, lane);
        }
      }
    }
    if (NormalizeBack(route, place)) {
      return true;
    }
    if (OnRoute(route, *place)) {
      return false;
    }
  }
  ToStart(place);
  return false;
}

// TrackRoute::ToMainRoad: searches up to 10 sections ahead, then 10 back.
bool ToMainRoad(const Route* route, Place* place, bool keep_slice) {
  const u32_be* masks = At<u32_be>(kMainRoadMasks);
  Place at = *place;
  int32_t moved = 0;
  bool found = false;
  for (int tries = 10;;) {
    if (IsMainRoad(route, &at)) {
      found = true;
      break;
    }
    if (--tries < 0) {
      break;
    }
    const int32_t slice_count = SectionOf(route, at)->slice_count;
    moved += slice_count - at.slice;
    at.slice = int16_t(slice_count);
    if (!Normalize(route, &at, masks)) {
      break;
    }
  }
  if (!found) {
    at = *place;
    moved = 0;
    for (int tries = 10;;) {
      if (IsMainRoad(route, &at)) {
        found = true;
        break;
      }
      if (--tries < 0) {
        break;
      }
      moved -= at.slice + 1;
      at.slice = -1;
      if (!Normalize(route, &at, masks)) {
        break;
      }
    }
  }
  if (!found) {
    return false;
  }
  if (keep_slice) {
    at.slice = int16_t(at.slice - moved);
  }
  const bool on_route = Normalize(route, &at, masks);
  *place = at;
  return on_route;
}

// --- Section and slice tests ---

// TrackRoute::SpecialSection: six hardcoded sections, probably of one course.
int32_t SpecialSection(const Route* route, const Place* place) {
  for (int32_t i = 0; i < int32_t(std::size(kSpecialSections)); i++) {
    if (place->section != kSpecialSections[i]) {
      continue;
    }
    const Section* section = SectionOf(route, *place);
    if (section->Kind() == 4 && section->SliceAt(place->slice).kind == 4) {
      return i;
    }
    return -1;
  }
  return -1;
}

// TrackRoute::SliceTest: purpose unknown.
bool SliceTest(const Route* route, const Place* place) {
  const Section* section = SectionOf(route, *place);
  const Slice& slice = section->SliceAt(place->slice);
  switch (section->Kind()) {
    case 1:
    case 2:
      return slice.mesh_section == section->SliceAt(0).mesh_section;
    case 3:
      return slice.kind != 3;
    case 4:
      return slice.kind == 4;
    default:
      return false;
  }
}

// TrackRoute::IsMainRoad
bool IsMainRoad(const Route* route, const Place* place) {
  const Section* section = SectionOf(route, *place);
  const int kind = section->Kind();
  if (kind >= 1 && kind <= 4) {
    return false;
  }
  return section->branch != 7 && section->branch != 8 && section->branch != 29;
}

// TrackRoute::SectionOutcode: 0 inside the widened bounds.
uint32_t SectionOutcode(Guest& g, const Route* route, const Vector* point, uint16_t number) {
  ScalarFloats(g);
  const Section* section = route->SectionAt(number);
  uint32_t code = 0;
  if (point->x < section->low.x - kBoundsMargin) {
    code = 1;
  } else if (point->x > section->high.x + kBoundsMargin) {
    code = 2;
  }
  if (point->y < section->low.y - kBoundsMargin) {
    code |= 4;
  } else if (point->y > section->high.y + kBoundsMargin) {
    code |= 8;
  }
  if (point->z < section->low.z - kBoundsMargin) {
    code |= 16;
  } else if (point->z > section->high.z + kBoundsMargin) {
    code |= 32;
  }
  return code;
}

// --- Points and distances ---

// TrackRoute::LanePoint: the lane's middle.
void LanePoint(Guest& g, const Route* route, Vector* out, const Place* place, int32_t lane) {
  const Slice& slice = route->SliceAt(*place);
  const int32_t lanes = slice.lanes & 0x0F;
  if (lane >= lanes) {
    lane = lanes - 1;
  }
  ScalarFloats(g);
  const float count = float(lanes);
  // (lane - (lanes - 1) / 2) / lanes of the road's width.
  const float across = NegMulSub(count - 1.0f, 0.5f, float(lane)) / count * slice.width;
  out->x = MulAdd(slice.side_x, across, slice.center.x);
  out->y = slice.center.y;
  out->w = 1.0f;
  out->z = MulAdd(slice.side_z, across, slice.center.z);
}

// TrackRoute::LaneAt
int32_t LaneAt(Guest& g, const Route* route, const Vector* point, const Place* place) {
  const Slice& slice = route->SliceAt(*place);
  const int32_t lanes = slice.lanes & 0x0F;
  if (lanes <= 1) {
    return 0;
  }
  ScalarFloats(g);
  const float across = MulAdd(point->z - slice.center.z, slice.side_z,
                              (point->x - slice.center.x) * slice.side_x);
  const float position = across / slice.width + 0.5f;  // 0 to 1 across the road.
  if (!(position > 0.0f)) {
    return 0;
  }
  if (!(position < 1.0f)) {
    return lanes - 1;
  }
  return int32_t(float(lanes) * position);  // Toward zero.
}

// TrackRoute::LinkDistance: adds to *distance only when linked.
bool LinkDistance(Guest& g, const Route* route, const Place* target, const Place* from,
                  float* distance, int32_t depth) {
  const Section* section = SectionOf(route, *from);
  for (int i = 0; i < Section::kLinks; i++) {
    const Place& link = section->links[i];
    if (link.section != target->section) {
      continue;
    }
    const Section* linked = route->SectionAt(link.section);
    const int back = FindLink(linked, from->section);
    if (back < 0) {
      return false;
    }
    const int32_t slices = link.slice - target->slice - linked->links[back].slice + LinkDirection(back);
    ScalarFloats(g);
    *distance = MulAdd(route->file->slice_length, float(slices), *distance);
    return true;
  }
  if (depth - 1 < 0) {
    return false;
  }
  for (int i = 0; i < Section::kLinks; i++) {
    const Place& link = section->links[i];
    if (link.section == -1 || link.section == from->section) {
      continue;
    }
    const int back = FindLink(route->SectionAt(link.section), from->section);
    if (back < 0) {
      continue;
    }
    // The game reads the back link's slice from this section's links.
    const int32_t slices = link.slice - section->links[back].slice + LinkDirection(back);
    ScalarFloats(g);
    float through = MulAdd(route->file->slice_length, float(slices), *distance);
    if (LinkDistance(g, route, target, &link, &through, depth - 1)) {
      *distance = through;
      return true;
    }
  }
  return false;
}

// TrackRoute::Distance: meters, over links two sections deep.
float Distance(Guest& g, const Route* route, const Place* from, const Place* to) {
  ScalarFloats(g);
  const float slice_length = route->file->slice_length;
  if (from->section != to->section) {
    float distance = float(to->slice) * slice_length;
    if (LinkDistance(g, route, from, to, &distance, 2)) {
      return distance;
    }
    return kNoDistance;
  }
  return float(to->slice - from->slice) * slice_length;
}

namespace {

}  // namespace

// Vector::Toward: the unit vector from b to a, the vector unit's way (its w the
// 1 / length estimate; all 0 for a = b); returns the length. Flush to zero is left
// on, as the original leaves it.
float UnitToward(Guest& g, Vector* out, const Point3& a, const Point3& b) {
  ScalarFloats(g);
  const float x = a.x - b.x;
  const float y = a.y - b.y;
  const float z = a.z - b.z;
  vu::VectorFloats(g);
  const vu::Vec v = vu::Make(x, y, z, 1.0f);
  const vu::Vec half = vu::Splat(0.5f);
  const vu::Vec dot = vu::Dot3(v, v);
  vu::Vec estimate = simde_mm_div_ps(vu::Splat(1.0f), simde_mm_sqrt_ps(dot));
  const vu::Vec step =
      vu::NegativeMultiplySubtract(vu::Multiply(dot, half), vu::Multiply(estimate, estimate), half);
  estimate = vu::MultiplyAdd(estimate, step, estimate);
  const vu::Vec zero = simde_mm_cmpeq_ps(dot, simde_mm_setzero_ps());
  const vu::Vec unit = vu::Multiply(v, estimate);
  const vu::Vec length = vu::Multiply(dot, estimate);
  vu::Store(*out, simde_mm_or_ps(simde_mm_andnot_ps(zero, unit), simde_mm_and_ps(zero, dot)));
  return vu::X(simde_mm_or_ps(simde_mm_andnot_ps(zero, length), simde_mm_and_ps(zero, dot)));
}

namespace {

Point3 Toward(Guest& g, const Point3& a, const Point3& b) {
  Vector unit;
  UnitToward(g, &unit, a, b);
  Point3 result;
  SetPoint(&result, unit.x, unit.y, unit.z);
  return result;
}

// SlicePoint's points 5 to 16: distance from b toward a.
struct FarPoint {
  enum From : uint8_t { kCenter, kEdge1, kEdge2 };
  From a, b;
  float distance;
};
constexpr FarPoint kFarPoints[] = {
    {FarPoint::kEdge2, FarPoint::kEdge1, 3.0f},   // 5
    {FarPoint::kEdge1, FarPoint::kEdge2, 3.0f},   // 6
    {FarPoint::kEdge1, FarPoint::kCenter, 1.5f},  // 7
    {FarPoint::kEdge2, FarPoint::kCenter, 1.5f},  // 8
    {FarPoint::kEdge2, FarPoint::kEdge1, 1.2f},   // 9
    {FarPoint::kEdge1, FarPoint::kEdge2, 1.2f},   // 10
    {FarPoint::kEdge2, FarPoint::kEdge1, 2.0f},   // 11
    {FarPoint::kEdge1, FarPoint::kEdge2, 2.0f},   // 12
    {FarPoint::kEdge1, FarPoint::kCenter, 2.5f},  // 13
    {FarPoint::kEdge2, FarPoint::kCenter, 2.5f},  // 14
    {FarPoint::kEdge1, FarPoint::kCenter, 5.0f},  // 15
    {FarPoint::kEdge2, FarPoint::kCenter, 5.0f},  // 16
};
constexpr uint32_t kFirstFarPoint = 5;

}  // namespace

// TrackRoute::SlicePoint: the slice isn't normalized. Nothing is written past 16.
void SlicePoint(Guest& g, Point3* out, uint32_t which, uint16_t number, int32_t index) {
  const Section* section = GameRoute()->SectionAt(number);
  const Point3& center = section->SliceAt(index).center;
  const Point3& edge_1 = section->Edge1(index);
  const Point3& edge_2 = section->Edge2(index);
  ScalarFloats(g);
  switch (which) {
    case 0:
    case 3:
      *out = center;
      return;
    case 1:
      *out = edge_1;
      return;
    case 2:
      *out = edge_2;
      return;
    case 4:
      SetPoint(out, (center.x + center.x) * 0.5f, (center.y + center.y) * 0.5f,
               (center.z + center.z) * 0.5f);
      return;
    default:
      break;
  }
  if (which < kFirstFarPoint || which >= kFirstFarPoint + std::size(kFarPoints)) {
    return;
  }
  const FarPoint& far = kFarPoints[which - kFirstFarPoint];
  auto point = [&](FarPoint::From from) -> const Point3& {
    return from == FarPoint::kCenter ? center : from == FarPoint::kEdge1 ? edge_1 : edge_2;
  };
  const Point3& base = point(far.b);
  const Point3 unit = Toward(g, point(far.a), base);
  ScalarFloats(g);
  // Point 5 adds x in the other order (differs only in a NaN's bits).
  const float x = which == kFirstFarPoint ? base.x + unit.x * far.distance
                                          : unit.x * far.distance + base.x;
  SetPoint(out, x, unit.y * far.distance + base.y, unit.z * far.distance + base.z);
}

// TrackRoute::Point: returns the normalized place's section.
uint16_t PointAt(Guest& g, const Route* route, Vector* out, const Place* place) {
  Place at = *place;
  if (Normalize(route, &at, nullptr)) {
    ScalarFloats(g);
    const Point3& center = route->SliceAt(at).center;
    out->x = center.x;
    out->y = center.y;
    out->z = center.z;
    out->w = 1.0f;
  }
  return uint16_t(at.section);
}

// TrackRoute::PathDistance: sums 3D distances between slice centers along the path.
float PathDistance(Guest& g, const Route* route, Place from, Place to, const i16_be* path,
                   int32_t length) {
  ScalarFloats(g);
  float distance = 0.0f;
  int32_t last = 0;
  for (int16_t k = int16_t(length - 1); k >= 0; k--) {
    if (path[k] == to.section) {
      last = k;
      break;
    }
  }
  Place at = from;
  Point3 previous;
  auto step = [&](Place* place, int32_t by) {
    place->slice = int16_t(place->slice + by);
    Normalize(route, place, nullptr);
    const Point3& center = route->SliceAt(*place).center;
    distance = Between(g, previous, center) + distance;
    previous = center;
  };
  for (int32_t k = 1; k < length; k++) {
    const int16_t next = path[k];
    const Section* section = SectionOf(route, at);
    previous = section->SliceAt(at.slice).center;
    const Section* next_section = route->SectionAt(next);
    const int back = FindLink(next_section, at.section);
    if (back >= 0) {
      const int32_t target = next_section->links[back].slice;
      ScalarFloats(g);
      if (at.slice < target) {
        while (at.slice < target) {
          step(&at, 1);
        }
      } else {
        while (at.slice > target) {
          step(&at, -1);
        }
      }
      // The link is read from the section the step started in.
      const int link = FindLink(section, next);
      if (link >= 0) {
        at.section = next;
        at.slice = section->links[link].slice;
        distance = Between(g, previous, route->SliceAt(at).center) + distance;
      }
    }
    if (at.section == to.section && k == last) {
      break;
    }
  }
  Place lesser = at;
  int32_t target = to.slice;
  if (to.slice < at.slice) {
    lesser = to;
    target = at.slice;
  }
  ScalarFloats(g);
  previous = route->SliceAt(lesser).center;
  while (lesser.slice != target) {
    step(&lesser, 1);
  }
  return distance;
}

// --- Where a point is ---

namespace {

float Along(const Vector* point, const Slice* slice) {
  return MulAdd(point->z - slice->center.z, slice->forward_z,
                (point->x - slice->center.x) * slice->forward_x);
}
float Across(const Vector* point, const Slice* slice) {
  return MulAdd(point->z - slice->center.z, slice->side_z,
                (point->x - slice->center.x) * slice->side_x);
}

}  // namespace


// TrackRoute::AlongSlice
Where AlongSlice(Guest& g, const Route* route, const Vector* point, const Place*,
                 const Slice* slice) {
  ScalarFloats(g);
  const float along = Along(point, slice);
  const float length = route->file->slice_length;
  if (!(along < -length) && !(along > length)) {
    return kOnSlice;
  }
  if (along < 0.0f) {
    return kBefore;
  }
  // The game normalizes the next slice here, then returns kPast regardless
  // (its record is never at address 0).
  return kPast;
}

// TrackRoute::Locate: LocateShoulder without the shoulders.
Where Locate(Guest& g, const Route* route, const Vector* point, const Place* place,
             const Slice* slice) {
  const Where along = AlongSlice(g, route, point, place, slice);
  if (along != kOnSlice) {
    return along;
  }
  ScalarFloats(g);
  const float across = Across(point, slice);
  const float half_width = slice->width * 0.5f;
  if (across < -slice->left_margin - half_width) {
    return kBeyondLeft;
  }
  if (across > slice->right_margin + half_width) {
    return kBeyondRight;
  }
  return kOnSlice;
}

// TrackRoute::LocateShoulder
Where LocateShoulder(Guest& g, const Route* route, const Vector* point, const Place* place,
                     const Slice* slice) {
  const Where along = AlongSlice(g, route, point, place, slice);
  if (along != kOnSlice) {
    return along;
  }
  ScalarFloats(g);
  const float across = Across(point, slice);
  const float half_width = slice->width * 0.5f;
  if (across < -slice->left_margin - half_width) {
    return kBeyondLeft;
  }
  if (across > slice->right_margin + half_width) {
    return kBeyondRight;
  }
  const float edge = half_width + kShoulder;
  if (across < -edge) {
    return kLeftShoulder;
  }
  if (across > edge) {
    return kRightShoulder;
  }
  return kOnSlice;
}

// TrackRoute::LocateAt
Where LocateAt(Guest& g, const Route* route, const Vector* point, const Place* place) {
  return LocateShoulder(g, route, point, place, &route->SliceAt(*place));
}

// TrackRoute::NoteShoulder: *best_distance is squared, in 3D.
Where NoteShoulder(Guest& g, const Route* route, const Vector* point, const Place* place,
                   Place* best, float* best_distance) {
  const Slice* slice = &route->SliceAt(*place);
  const Where where = LocateShoulder(g, route, point, place, slice);
  if (where == kLeftShoulder || where == kRightShoulder) {
    ScalarFloats(g);
    const float dy = point->y - slice->center.y;
    const float dx = point->x - slice->center.x;
    const float dz = point->z - slice->center.z;
    const float squared = MulAdd(dz, dz, MulAdd(dx, dx, dy * dy));
    if (squared < *best_distance) {
      *best = *place;
      *best_distance = squared;
    }
  }
  return where;
}

// TrackRoute::OnSlice: the score (lower is nearer) counts height only above 3 m.
bool OnSlice(Guest& g, const Route* route, const Vector* point, const Place* place,
             f32_be* score) {
  if (SectionOutcode(g, route, point, uint16_t(place->section)) != 0) {
    return false;
  }
  const Section* section = SectionOf(route, *place);
  const Slice* slice = &section->SliceAt(place->slice);
  if (Locate(g, route, point, place, slice) != kOnSlice) {
    return false;
  }
  if (score != nullptr) {
    ScalarFloats(g);
    const float dy = point->y - slice->center.y;
    float height = dy * dy;
    if (height < kFlatHeight) {
      height = 0.0f;
    }
    const int kind = section->Kind();
    if (kind >= 1 && kind <= 4) {
      height = height + kSideRoadScore;
    }
    const float dz = point->z - slice->center.z;
    const float dx = point->x - slice->center.x;
    *score = MulAdd(dx, dx, dz * dz) + height;
  }
  return true;
}

namespace {

constexpr float kFullSearchNone = 1000000.0f;  // 0x820067FC
constexpr float kFullSearchNear = 62500.0f;    // 0x820067F4: 250 m, squared.

// The search's best slice so far: the lowest OnSlice score.
struct FullSearchBest {
  Place place;
  float score;
};

// Each slice of the section scored against the best.
void ScoreSlices(Guest& g, const Route* route, const Vector* point, int16_t number, const Section* section,
                 FullSearchBest& best) {
  Place candidate;
  candidate.section = number;
  candidate.slice = 0;
  for (int16_t slice = 0; slice < section->slice_count; slice = int16_t(slice + 1)) {
    candidate.slice = slice;
    f32_be score = best.score;
    if (OnSlice(g, route, point, &candidate, &score) && float(score) < best.score) {
      best.score = score;
      best.place = candidate;
    }
  }
}

// Scores the slices of each linked section whose bounds hold the point.
// With `follow_links` the links are read from the last section scored, not
// `section` (as the original does for the previous section's links).
void ScoreLinked(Guest& g, const Route* route, const Vector* point, const Section* section, bool follow_links,
                 FullSearchBest& best) {
  const Section* links_of = section;
  for (int i = 0; i < Section::kLinks; i++) {
    const int16_t number = (follow_links ? links_of : section)->links[i].section;
    if (number == -1 || SectionOutcode(g, route, point, uint16_t(number)) != 0) {
      continue;
    }
    const Section* linked = route->SectionAt(uint16_t(number));
    links_of = linked;
    ScoreSlices(g, route, point, number, linked, best);
  }
}

bool Found(const FullSearchBest& best) { return uint16_t(best.place.section) != 0xFFFF; }

}  // namespace

// TrackRoute::FullSearch (Follow's last try): the slice nearest the point
// (OnSlice's score) among the sections linked to `section`, then the
// previous section and its links, each taken when within 250 m; then every
// section of kind 48 on. Failing all, the place as it was (or the previous
// section with its slice, or 0, 0).
Place FullSearch(Guest& g, const Route* route, Place place, const Vector* point, int16_t section,
                 int16_t before) {
  FullSearchBest best;
  best.place.section = -1;
  best.place.slice = 0;
  best.score = kFullSearchNone;
  if (section != -1) {
    ScoreLinked(g, route, point, route->SectionAt(uint16_t(section)), false, best);
    if (best.score < kFullSearchNear && Found(best)) {
      return best.place;
    }
  }
  if (before != -1 && before != section) {
    const Section* previous = route->SectionAt(uint16_t(before));
    if (SectionOutcode(g, route, point, uint16_t(before)) == 0) {
      ScoreSlices(g, route, point, before, previous, best);
    }
    ScoreLinked(g, route, point, previous, true, best);
    if (best.score < kFullSearchNear && Found(best)) {
      return best.place;
    }
  }
  for (int16_t number = 0; number < int32_t(route->file->section_count); number = int16_t(number + 1)) {
    const Section* candidate = route->SectionAt(uint16_t(number));
    if (candidate->kind < 48 || SectionOutcode(g, route, point, uint16_t(number)) != 0) {
      continue;
    }
    ScoreSlices(g, route, point, number, candidate, best);
  }
  if (Found(best)) {
    return best.place;
  }
  if (uint16_t(place.section) != 0xFFFF && uint16_t(place.slice) != 0xFFFF) {
    return place;
  }
  Place fallback;
  if (before != -1 && uint16_t(place.slice) != 0xFFFF) {
    fallback.section = before;
    fallback.slice = place.slice;
  } else {
    fallback.section = 0;
    fallback.slice = 0;
  }
  return fallback;
}

namespace {

}  // namespace

// TrackRoute::Follow: runs each tick for every track position. Tries up to six
// steps, then the nearest shoulder, then the full search within 10 m height.
void Follow(Guest& g, const Route* route, Place* place, const Vector* point,
            const Place* before) {
  Place at = *place;
  Place best;
  best.section = -1;
  best.slice = -1;
  float best_distance = kNoDistance;
  int32_t moved = 0;  // Net slices stepped.
  int32_t branch = 0;
  if (at.section >= 0 && at.slice >= 0) {
    for (int step = 0; step < 6; step++) {
      const Place was = at;
      const Where where = NoteShoulder(g, route, point, &at, &best, &best_distance);
      if (where == kOnSlice) {
        *place = at;
        return;
      }
      if (where == kPast || where == kBefore) {
        const int32_t by = where == kPast ? 1 : -1;
        at.slice = int16_t(was.slice + by);
        moved += by;
        Normalize(route, &at, nullptr);
        continue;
      }
      if (where > kBeyondRight) {
        break;
      }
      if (was.section == place->section) {
        const int side =
            where == kLeftShoulder || where == kBeyondLeft ? Section::kLeft : Section::kRight;
        const int16_t beside = route->SectionAt(was.section)->links[side].section;
        if (beside == -1) {
          break;
        }
        at.section = beside;
        Normalize(route, &at, nullptr);
        continue;
      }
      // Off the road in another section: try the original section's next branch.
      branch++;
      at.section = place->section;
      at.slice = int16_t(place->slice + moved);
      if (!TakeBranch(route, &at, branch)) {
        break;
      }
    }
  }
  if (best.section >= 0 && best.slice >= 0) {
    *place = best;
    return;
  }
  const Place found = FullSearch(g, route, *place, point, place->section, before->section);
  if (found.section < 0 || found.slice < 0) {
    return;
  }
  // The game also checks the slice's record isn't at address 0.
  ScalarFloats(g);
  const float dy = route->SliceAt(found).center.y - point->y;
  if (dy * dy < kFullSearchHeight) {
    *place = found;
  }
}

}  // namespace game::track_route

// --- The overrides ---

namespace {

namespace route = game::track_route;
using game::Vector;
using guest::At;
using guest::Guest;
using guest::i16_be;
using guest::u32_be;

bool On() { return SBX_GET(native_track_route); }

const route::Route* RouteIn(const PPCRegister& r) { return At<route::Route>(r.u32); }
route::Place* PlaceIn(const PPCRegister& r) { return At<route::Place>(r.u32); }

}  // namespace

#define SBX_TRACK_ROUTE_FALLBACK(name) \
  REX_FUNC_PROLOGUE();                 \
  if (!On()) {                         \
    __imp__##name(ctx, base);          \
    return;                            \
  }                                    \
  Guest g(ctx, base);

// TrackRoute::ToIndex
extern "C" REX_FUNC(sub_820AB3C0) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820AB3C0)
  ctx.r3.s64 = route::ToIndex(route::Unpack(ctx.r3.u32));
}

// TrackRoute::FromIndex
extern "C" REX_FUNC(sub_820AB450) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820AB450)
  ctx.r3.u64 = route::Pack(route::FromIndex(ctx.r3.s32));
}

// TrackRoute::ClampPosition
extern "C" REX_FUNC(sub_820F8300) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F8300)
  *PlaceIn(ctx.r3) = route::ClampPlace(route::Unpack(ctx.r4.u32));
}

// TrackRoute::LanePoint
extern "C" REX_FUNC(sub_820F8548) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F8548)
  route::LanePoint(g, RouteIn(ctx.r3), At<Vector>(ctx.r4.u32), PlaceIn(ctx.r5), ctx.r6.s32);
}

// TrackRoute::LinkDistance
extern "C" REX_FUNC(sub_820F8600) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F8600)
  guest::f32_be* distance = At<guest::f32_be>(ctx.r6.u32);
  float value = *distance;
  const bool linked = route::LinkDistance(g, RouteIn(ctx.r3), PlaceIn(ctx.r4), PlaceIn(ctx.r5),
                                          &value, ctx.r7.s32);
  if (linked) {
    *distance = value;
  }
  ctx.r3.u64 = linked;
}

// TrackRoute::LaneAt
extern "C" REX_FUNC(sub_820F8800) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F8800)
  ctx.r3.s64 = route::LaneAt(g, RouteIn(ctx.r3), At<Vector>(ctx.r4.u32), PlaceIn(ctx.r5));
}

// TrackRoute::Link
extern "C" REX_FUNC(sub_820F88D0) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F88D0)
  ctx.r3.s64 = route::Link(RouteIn(ctx.r3), uint16_t(ctx.r4.u32), uint16_t(ctx.r5.u32));
}

// TrackRoute::StepBack
extern "C" REX_FUNC(sub_820F8938) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F8938)
  ctx.r3.u64 = route::StepBack(RouteIn(ctx.r3), PlaceIn(ctx.r4));
}

// TrackRoute::StepForward
extern "C" REX_FUNC(sub_820F8A28) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F8A28)
  ctx.r3.u64 = route::StepForward(RouteIn(ctx.r3), PlaceIn(ctx.r4), *At<guest::i32_be>(ctx.r5.u32));
}

// TrackRoute::BranchesMatching
extern "C" REX_FUNC(sub_820F8AB0) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F8AB0)
  ctx.r3.s64 = route::BranchesMatching(RouteIn(ctx.r3), At<route::Branch>(ctx.r4.u32),
                                       At<route::Section>(ctx.r5.u32), *At<u32_be>(ctx.r6.u32));
}

// TrackRoute::StepAlongPath
extern "C" REX_FUNC(sub_820F8B38) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F8B38)
  ctx.r3.u64 = route::StepAlongPath(RouteIn(ctx.r3), PlaceIn(ctx.r4), *At<guest::i32_be>(ctx.r5.u32),
                                    At<i16_be>(ctx.r6.u32));
}

// TrackRoute::LinkLane
extern "C" REX_FUNC(sub_820F8BC8) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F8BC8)
  ctx.r3.s64 = route::LinkLane(RouteIn(ctx.r3), PlaceIn(ctx.r4), *At<i16_be>(ctx.r5.u32),
                               *At<i16_be>(ctx.r6.u32));
}

// TrackRoute::SpecialSection
extern "C" REX_FUNC(sub_820F8C18) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F8C18)
  ctx.r3.s64 = route::SpecialSection(RouteIn(ctx.r3), PlaceIn(ctx.r4));
}

// TrackRoute::SliceTest
extern "C" REX_FUNC(sub_820F8CC8) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F8CC8)
  ctx.r3.u64 = route::SliceTest(RouteIn(ctx.r3), PlaceIn(ctx.r4));
}

// TrackRoute::IsMainRoad
extern "C" REX_FUNC(sub_820F8D78) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F8D78)
  ctx.r3.u64 = route::IsMainRoad(RouteIn(ctx.r3), PlaceIn(ctx.r4));
}

// TrackRoute::SectionOutcode
extern "C" REX_FUNC(sub_820F8DD0) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F8DD0)
  ctx.r3.u64 = route::SectionOutcode(g, RouteIn(ctx.r3), At<Vector>(ctx.r4.u32), uint16_t(ctx.r5.u32));
}

// TrackRoute::Distance
extern "C" REX_FUNC(sub_820F9158) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F9158)
  ctx.f1.f64 = route::Distance(g, RouteIn(ctx.r3), PlaceIn(ctx.r4), PlaceIn(ctx.r5));
}

// TrackRoute::NormalizeBack
extern "C" REX_FUNC(sub_820F9200) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F9200)
  ctx.r3.u64 = route::NormalizeBack(RouteIn(ctx.r3), PlaceIn(ctx.r4));
}

// TrackRoute::StepForwardMasked
extern "C" REX_FUNC(sub_820F9280) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F9280)
  ctx.r3.u64 = route::StepForwardMasked(RouteIn(ctx.r3), PlaceIn(ctx.r4),
                                        *At<guest::i32_be>(ctx.r5.u32), At<u32_be>(ctx.r6.u32));
}

// TrackRoute::StepForwardLane
extern "C" REX_FUNC(sub_820F9328) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F9328)
  ctx.r3.u64 = route::StepForwardLane(RouteIn(ctx.r3), PlaceIn(ctx.r4), At<i16_be>(ctx.r5.u32),
                                      *At<guest::i32_be>(ctx.r6.u32));
}

// TrackRoute::StepForwardLaneMasked
extern "C" REX_FUNC(sub_820F94E0) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F94E0)
  ctx.r3.u64 = route::StepForwardLaneMasked(RouteIn(ctx.r3), PlaceIn(ctx.r4), At<i16_be>(ctx.r5.u32),
                                            *At<guest::i32_be>(ctx.r6.u32), At<u32_be>(ctx.r7.u32));
}

// TrackRoute::SlicePoint
extern "C" REX_FUNC(sub_820F9648) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F9648)
  route::SlicePoint(g, At<route::Point3>(ctx.r3.u32), ctx.r4.u32, uint16_t(ctx.r5.u32), ctx.r6.s32);
}

// TrackRoute::NormalizeForward
extern "C" REX_FUNC(sub_820F9D88) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F9D88)
  ctx.r3.u64 = route::NormalizeForward(RouteIn(ctx.r3), PlaceIn(ctx.r4), At<u32_be>(ctx.r5.u32));
}

// TrackRoute::NormalizeForwardPath
extern "C" REX_FUNC(sub_820F9E38) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F9E38)
  ctx.r3.u64 = route::NormalizeForwardPath(RouteIn(ctx.r3), PlaceIn(ctx.r4), At<i16_be>(ctx.r5.u32),
                                           At<u32_be>(ctx.r6.u32));
}

// TrackRoute::Normalize
extern "C" REX_FUNC(sub_820F9EC8) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F9EC8)
  ctx.r3.u64 = route::Normalize(RouteIn(ctx.r3), PlaceIn(ctx.r4), At<u32_be>(ctx.r5.u32));
}

// TrackRoute::NormalizePath
extern "C" REX_FUNC(sub_820F9FD8) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F9FD8)
  ctx.r3.u64 = route::NormalizePath(RouteIn(ctx.r3), PlaceIn(ctx.r4), At<i16_be>(ctx.r5.u32),
                                    At<u32_be>(ctx.r6.u32));
}

// TrackRoute::NormalizeLane
extern "C" REX_FUNC(sub_820FA0F0) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820FA0F0)
  ctx.r3.u64 = route::NormalizeLane(RouteIn(ctx.r3), PlaceIn(ctx.r4), At<i16_be>(ctx.r5.u32));
}

// TrackRoute::NormalizeLaneMasked
extern "C" REX_FUNC(sub_820FA230) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820FA230)
  ctx.r3.u64 = route::NormalizeLaneMasked(RouteIn(ctx.r3), PlaceIn(ctx.r4), At<i16_be>(ctx.r5.u32),
                                          At<u32_be>(ctx.r6.u32));
}

// TrackRoute::TakeBranch
extern "C" REX_FUNC(sub_820FA388) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820FA388)
  ctx.r3.u64 = route::TakeBranch(RouteIn(ctx.r3), PlaceIn(ctx.r4), *At<guest::i32_be>(ctx.r5.u32));
}

// TrackRoute::ToMainRoad
extern "C" REX_FUNC(sub_820FA608) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820FA608)
  ctx.r3.u64 = route::ToMainRoad(RouteIn(ctx.r3), PlaceIn(ctx.r4), ctx.r5.u32 != 0);
}

// TrackRoute::Point
extern "C" REX_FUNC(sub_820FA740) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820FA740)
  ctx.r3.u64 = route::PointAt(g, RouteIn(ctx.r3), At<Vector>(ctx.r4.u32), PlaceIn(ctx.r5));
}

// TrackRoute::PathDistance
extern "C" REX_FUNC(sub_820FA8B0) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820FA8B0)
  ctx.f1.f64 = route::PathDistance(g, RouteIn(ctx.r3), route::Unpack(ctx.r4.u32),
                                   route::Unpack(ctx.r5.u32), At<i16_be>(ctx.r6.u32), ctx.r7.s32);
}

// TrackRoute::AlongSlice
extern "C" REX_FUNC(sub_820FAD58) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820FAD58)
  ctx.r3.s64 = route::AlongSlice(g, RouteIn(ctx.r3), At<Vector>(ctx.r4.u32), PlaceIn(ctx.r5),
                                 At<route::Slice>(ctx.r6.u32));
}

// TrackRoute::Locate
extern "C" REX_FUNC(sub_820FAE68) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820FAE68)
  ctx.r3.s64 = route::Locate(g, RouteIn(ctx.r3), At<Vector>(ctx.r4.u32), PlaceIn(ctx.r5),
                             At<route::Slice>(ctx.r6.u32));
}

// TrackRoute::LocateShoulder
extern "C" REX_FUNC(sub_820FAF10) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820FAF10)
  ctx.r3.s64 = route::LocateShoulder(g, RouteIn(ctx.r3), At<Vector>(ctx.r4.u32), PlaceIn(ctx.r5),
                                     At<route::Slice>(ctx.r6.u32));
}

// TrackRoute::NoteShoulder
extern "C" REX_FUNC(sub_820FAFE0) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820FAFE0)
  guest::f32_be* best_distance = At<guest::f32_be>(ctx.r7.u32);
  float value = *best_distance;
  ctx.r3.s64 = route::NoteShoulder(g, RouteIn(ctx.r3), At<Vector>(ctx.r4.u32), PlaceIn(ctx.r5),
                                   PlaceIn(ctx.r6), &value);
  *best_distance = value;
}

// TrackRoute::OnSlice
extern "C" REX_FUNC(sub_820FB098) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820FB098)
  ctx.r3.u64 = route::OnSlice(g, RouteIn(ctx.r3), At<Vector>(ctx.r4.u32), PlaceIn(ctx.r5),
                              At<guest::f32_be>(ctx.r6.u32));
}

// TrackRoute::Follow
extern "C" REX_FUNC(sub_820FB560) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820FB560)
  route::Follow(g, RouteIn(ctx.r3), PlaceIn(ctx.r4), At<Vector>(ctx.r5.u32), PlaceIn(ctx.r6));
}

// TrackRoute::LocateAt
extern "C" REX_FUNC(sub_820FB768) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820FB768)
  ctx.r3.s64 = route::LocateAt(g, RouteIn(ctx.r3), At<Vector>(ctx.r4.u32), PlaceIn(ctx.r5));
}

// Vector::Toward: r3 out, r4 a, r5 b; the length in f1.
extern "C" REX_FUNC(sub_820F8E80) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820F8E80)
  ctx.f1.f64 = double(route::UnitToward(g, At<Vector>(ctx.r3.u32), *At<route::Point3>(ctx.r4.u32),
                                        *At<route::Point3>(ctx.r5.u32)));
}

// TrackRoute::FullSearch: r3 the route, r4 the place (searched from and
// written), r5 the point, r6 the section, r7 the previous section (halfwords).
extern "C" REX_FUNC(sub_820FB190) {
  SBX_TRACK_ROUTE_FALLBACK(sub_820FB190)
  route::Place* place = At<route::Place>(ctx.r4.u32);
  *place = route::FullSearch(g, RouteIn(ctx.r3), *place, At<Vector>(ctx.r5.u32), int16_t(ctx.r6.u32),
                             int16_t(ctx.r7.u32));
}
