// The course lights as Lights::FindNearest reads them: visible areas, each
// area's light set of light groups, each group's lights.

#pragma once

#include "game/course_scenery.h"
#include "game/guest_types.h"

namespace game {

using guest::f32_be;
using guest::ptr;
using guest::u32_be;

// A light's position, then its color (floats, 0-255), which the
// nearest-lights list copies.
struct LightHead {
  f32_be x, y, z;
  uint8_t unknown_12[4];
  f32_be red, green, blue, alpha;
};
GUEST_OFFSET(LightHead, red, 16);
GUEST_SIZE(LightHead, 32);

// A course light (the billboards draw each as a quad of its size).
struct CourseLight {
  LightHead head;
  f32_be width, height;
  uint8_t unknown_40[8];
};
GUEST_OFFSET(CourseLight, width, 32);
GUEST_SIZE(CourseLight, 48);

// A group of an area's lights, its lights after it (the next group after them).
struct LightGroup {
  // How its lights are drawn (LightGroups::Draw).
  static constexpr uint32_t kAlpha1024 = 0x200;
  static constexpr uint32_t kAlpha64 = 0x10;  // Else 32.
  static constexpr uint32_t kBlend2 = 0x40;   // Else 4.

  u32_be flags;
  u32_be texture;  // A texture id in the texture table.
  uint8_t unknown_8[36];
  u32_be light_count;
  uint8_t unknown_48[12];

  CourseLight* Light(uint32_t index) {
    return guest::Element<CourseLight>(guest::AddressOf(this) + uint32_t(sizeof(LightGroup)), index);
  }
};
GUEST_OFFSET(LightGroup, light_count, 44);
GUEST_SIZE(LightGroup, 60);

// An entry of an area's light set: a count, then the groups.
struct LightGroups {
  u32_be count;
  uint8_t unknown_4[12];
  LightGroup first;
};
GUEST_OFFSET(LightGroups, first, 16);

struct VisibleArea {
  uint8_t unknown_0[12];
  ptr<AreaLights> lights;
  uint8_t unknown_16[256];
};
GUEST_SIZE(VisibleArea, 272);

// The course scenery manager, as far as its visible areas.
struct LightSetOwner {
  uint8_t unknown_0[216];
  u32_be area_count;
  uint8_t unknown_220[4];
  u32_be areas;  // The address of its VisibleArea array.

  VisibleArea* Area(uint32_t index) { return guest::Element<VisibleArea>(areas, index); }
};
GUEST_OFFSET(LightSetOwner, area_count, 216);
GUEST_OFFSET(LightSetOwner, areas, 224);

// A nearest-lights list entry.
struct FoundLight {
  f32_be x, y, z, w;
  uint8_t unknown_16[16];
};
GUEST_SIZE(FoundLight, 32);

// Lights::FindNearest (sub_820F3FF8): up to `most` (at most 32) lights near
// `point` written to `out`, merged within `merge`, at most `farthest`
// (squared) away and with at least `least_dot` along `direction`; the count.
int32_t LightsFindNearest(guest::Guest& g, LightSetOwner* owner, FoundLight* out,
                          const Vector* point, int32_t most, const Vector* direction,
                          double merge, double farthest, double least_dot);

}  // namespace game
