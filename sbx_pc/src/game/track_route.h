// The course's route: the road as a graph of sections, each a run of slices.
// A place is a section and a slice; the slice may run past either end of its
// section, and the normalizers move it into the linked sections.

#pragma once

#include "game/guest_types.h"
#include "game/math.h"

namespace game::track_route {

using guest::f32_be;
using guest::i16_be;
using guest::ptr;
using guest::u16_be;
using guest::u32_be;

// Passed by address, or packed in a word (section in the high half).
struct Place {
  i16_be section;
  i16_be slice;
};
GUEST_SIZE(Place, 4);

inline Place Unpack(uint32_t word) {
  Place place;
  place.section = int16_t(word >> 16);
  place.slice = int16_t(word);
  return place;
}
inline uint32_t Pack(Place place) {
  return uint32_t(uint16_t(place.section)) << 16 | uint16_t(place.slice);
}

struct Point3 {
  f32_be x, y, z;
};
GUEST_SIZE(Point3, 12);

struct Slice {
  Point3 center;
  f32_be width;
  f32_be left_margin;    // How far beyond each side the slice still holds a point.
  f32_be right_margin;
  f32_be low;            // Raised by the race's route bits' lists (TrackRoute::OnLoaded).
  f32_be high;           // Lowered by them.
  u16_be mesh_section;   // The collision mesh's section and slice.
  u16_be mesh_slice;
  f32_be side_x;         // The direction across the road, to the right (x, z).
  f32_be side_z;
  f32_be forward_x;      // The direction along the road (x, z).
  f32_be forward_z;
  uint8_t unknown_52[4];
  uint8_t lanes;         // Low four bits.
  uint8_t kind;          // 3 and 4 are tested (SliceTest, SpecialSection).
  i16_be corner_count;   // Route corners on the slice (AiPath::AddCornersAt):
  u16_be corners[12];    // corner number and start slice.
};
GUEST_SIZE(Slice, 84);
GUEST_OFFSET(Slice, width, 12);
GUEST_OFFSET(Slice, low, 24);
GUEST_OFFSET(Slice, mesh_section, 32);
GUEST_OFFSET(Slice, side_x, 36);
GUEST_OFFSET(Slice, forward_x, 44);
GUEST_OFFSET(Slice, lanes, 56);
GUEST_OFFSET(Slice, kind, 57);

// Followed by its slices, then two tables of a point per slice (probably the
// road's two edges).
struct Section {
  static constexpr int kLinks = 12;
  // Links 0 to 2 lead forward, 3 to 5 back; 6 and 8 are the sections to the
  // left and right. Section -1 is no link.
  static constexpr int kForward = 0;
  static constexpr int kBack = 3;
  static constexpr int kLeft = 6;
  static constexpr int kRight = 8;
  static constexpr int kLaneLinks = 6;
  static constexpr int kLaneSlots = 8;
  static constexpr uint8_t kKindMask = 0x0F;

  i16_be slice_count;
  uint8_t kind;    // Low four bits: 0 plain road; 1 to 4 special-cased by the links.
  uint8_t branch;  // Its bit in the callers' branch masks.
  Point3 low;      // Bounds of its slices.
  Point3 high;
  Place links[kLinks];
  // For links 0 to 5, the lane taken from each lane (-1 none).
  int8_t link_lanes[kLaneLinks * kLaneSlots];

  int Kind() const { return kind & kKindMask; }

  const Slice& SliceAt(int32_t index) const {
    return reinterpret_cast<const Slice*>(this + 1)[index];
  }
  const Point3& Edge1(int32_t index) const {
    return EdgeTable(sizeof(Slice))[index];
  }
  const Point3& Edge2(int32_t index) const {
    return EdgeTable(sizeof(Slice) + sizeof(Point3))[index];
  }

 private:
  const Point3* EdgeTable(int32_t bytes_per_slice) const {
    const uint8_t* end = reinterpret_cast<const uint8_t*>(this + 1);
    return reinterpret_cast<const Point3*>(end + int32_t(slice_count) * bytes_per_slice);
  }
};
GUEST_SIZE(Section, 124);
GUEST_OFFSET(Section, kind, 2);
GUEST_OFFSET(Section, branch, 3);
GUEST_OFFSET(Section, low, 4);
GUEST_OFFSET(Section, high, 16);
GUEST_OFFSET(Section, links, 28);
GUEST_OFFSET(Section, link_lanes, 76);

// The route file, loaded per course. Its offsets become pointers in TrackRoute::OnLoaded.
struct File {
  u32_be section_count;
  u32_be corner_count;
  f32_be slice_length;         // Meters.
  ptr<ptr<Section>> sections;
  u32_be corners;              // A pointer per corner.
  u32_be lists;                // 12 List pointers, by route bit.
};
GUEST_OFFSET(File, slice_length, 8);
GUEST_OFFSET(File, sections, 12);
GUEST_OFFSET(File, lists, 20);

// Slices whose low or high limit is set when the race's route bit for the list is set.
struct List {
  struct Item {
    i16_be section;
    i16_be slice;
    f32_be value;
  };
  u16_be count;
  u16_be sets_high;  // 0: raises the slices' low limits; else lowers their high ones.
  Item items[1];     // count of them.
};
GUEST_OFFSET(List, items, 4);

struct Route {
  ptr<File> file;
  u32_be slice_total;  // Size of the linear index.
  u32_be state;        // 1 loading, 2 loaded, 0 freed.

  // Section numbers are halfwords: the table is indexed by the low 16 bits.
  const Section* SectionAt(uint16_t number) const {
    return *guest::Element<ptr<Section>>(file->sections.address, number);
  }
  const Slice& SliceAt(Place place) const { return SectionAt(place.section)->SliceAt(place.slice); }
  // The route's load narrows slices.
  Slice* MutableSlice(uint16_t section, int32_t slice) const {
    return const_cast<Slice*>(&SectionAt(section)->SliceAt(slice));
  }
};
GUEST_SIZE(Route, 12);
constexpr uint32_t kRoute = 0x826B57F0;

// A forward link matching a branch mask (BranchesMatching).
struct Branch {
  i16_be section;
  i16_be link;
};
GUEST_SIZE(Branch, 4);

enum Where : int32_t {
  kOnSlice = 0,
  kPast = 1,          // Ahead of the slice.
  kBefore = 2,
  kLeftShoulder = 3,  // Within half a meter off the road.
  kRightShoulder = 4,
  kBeyondLeft = 5,    // Beyond the slice's margin.
  kBeyondRight = 6,
};

// --- Places and the linear index ---

int32_t ToIndex(Place place);
Place FromIndex(int32_t index);
Place ClampPlace(Place place);

// --- Links ---

int16_t Link(const Route* route, uint16_t section, uint16_t index);
bool StepBack(const Route* route, Place* place);
bool StepForward(const Route* route, Place* place, int32_t slice_count);
int32_t BranchesMatching(const Route* route, Branch* out, const Section* section, uint32_t mask);
bool StepAlongPath(const Route* route, Place* place, int32_t slice_count, const i16_be* path);
int32_t LinkLane(const Route* route, const Place* place, int32_t link, int32_t lane);
bool StepForwardMasked(const Route* route, Place* place, int32_t slice_count, const u32_be* masks);
bool StepForwardLane(const Route* route, Place* place, i16_be* lane, int32_t slice_count);
bool StepForwardLaneMasked(const Route* route, Place* place, i16_be* lane, int32_t slice_count,
                           const u32_be* masks);
bool TakeBranch(const Route* route, Place* place, int32_t branch);

// --- Normalizing a place ---

bool NormalizeBack(const Route* route, Place* place);
bool NormalizeForward(const Route* route, Place* place, const u32_be* masks);
bool NormalizeForwardPath(const Route* route, Place* place, const i16_be* path, const u32_be* masks);
bool Normalize(const Route* route, Place* place, const u32_be* masks);
bool NormalizePath(const Route* route, Place* place, const i16_be* path, const u32_be* masks);
bool NormalizeLane(const Route* route, Place* place, i16_be* lane);
bool NormalizeLaneMasked(const Route* route, Place* place, i16_be* lane, const u32_be* masks);
bool ToMainRoad(const Route* route, Place* place, bool keep_slice);

// --- Section and slice tests ---

int32_t SpecialSection(const Route* route, const Place* place);
bool SliceTest(const Route* route, const Place* place);
bool IsMainRoad(const Route* route, const Place* place);
uint32_t SectionOutcode(guest::Guest& g, const Route* route, const Vector* point, uint16_t section);

// --- Points and distances ---

void LanePoint(guest::Guest& g, const Route* route, Vector* out, const Place* place, int32_t lane);
// Vector::Toward (sub_820F8E80): the unit vector from b to a into `out`; returns the length.
float UnitToward(guest::Guest& g, Vector* out, const Point3& a, const Point3& b);
int32_t LaneAt(guest::Guest& g, const Route* route, const Vector* point, const Place* place);
bool LinkDistance(guest::Guest& g, const Route* route, const Place* target, const Place* from,
                  float* distance, int32_t depth);
float Distance(guest::Guest& g, const Route* route, const Place* from, const Place* to);
void SlicePoint(guest::Guest& g, Point3* out, uint32_t which, uint16_t section, int32_t slice);
uint16_t PointAt(guest::Guest& g, const Route* route, Vector* out, const Place* place);
float PathDistance(guest::Guest& g, const Route* route, Place from, Place to, const i16_be* path,
                   int32_t length);

// --- Where a point is ---

Where AlongSlice(guest::Guest& g, const Route* route, const Vector* point, const Place* place,
                 const Slice* slice);
Where Locate(guest::Guest& g, const Route* route, const Vector* point, const Place* place,
             const Slice* slice);
Where LocateShoulder(guest::Guest& g, const Route* route, const Vector* point, const Place* place,
                     const Slice* slice);
Where LocateAt(guest::Guest& g, const Route* route, const Vector* point, const Place* place);
Where NoteShoulder(guest::Guest& g, const Route* route, const Vector* point, const Place* place,
                   Place* best, float* best_distance);
bool OnSlice(guest::Guest& g, const Route* route, const Vector* point, const Place* place,
             f32_be* score);
void Follow(guest::Guest& g, const Route* route, Place* place, const Vector* point,
            const Place* before);
// Follow's last try (sub_820FB190): the nearest slice of the sections linked to `section`, the
// previous one's, then all; failing those, `place` (or a fallback).
Place FullSearch(guest::Guest& g, const Route* route, Place place, const Vector* point, int16_t section,
                 int16_t before);

}  // namespace game::track_route
