// The wheels' set-ups (wheel_setups.cpp): the calls native code makes by name.

#pragma once

#include "game/guest_types.h"
#include "game/scene_points.h"

namespace game {

// A tire's sizes on every rim (sub_820E6B18): `rim` in inches, `width` its
// width, the aspect ratio in percent.
void FillTireSizes(guest::Guest& g, TireSize* sizes, int32_t rim, const guest::f32_be* width,
                   double aspect_ratio);
// The tire's morph weights for a rim (sub_820E6C00): four weights, the rim's
// weight and the half width offset out.
void TireMorphWeights(guest::Guest& g, int32_t rim, const TireSize* sizes, guest::f32_be* weights,
                      guest::f32_be* rim_weight, guest::f32_be* half_width_offset);
// WheelPoints::SetUp (sub_820E8250): the points, their links first. Wrapped
// by the parking area's hook, which may run it as set a.
void WheelPointsSetUp(guest::Guest& g, WheelPoints* points);

}  // namespace game
