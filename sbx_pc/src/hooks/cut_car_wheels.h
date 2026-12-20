// The cut cars' wheels (cut_car_wheels.cpp): the wrapped game functions by
// name; each sets the registers its native reads, as a call would.

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace hooks {

// WheelShop::MaxInchUp: the wheel shop's inch-up count for the tuning menu (sub_821ED5D8)
uint32_t CutCarWheels_MaxInchUp(guest::Guest& g, uint32_t menu);
// Wheels::BlockDefault: the front and rear wheel numbers filled in (sub_820D3620)
void CutCarWheels_BlockDefault(guest::Guest& g, int32_t block, uint32_t front, uint32_t rear);
// Wheels::PickSetA (sub_820D8860)
void CutCarWheels_PickSetA(guest::Guest& g, uint32_t car);
// Wheels::PickSetB (sub_820D8900)
void CutCarWheels_PickSetB(guest::Guest& g, uint32_t car);

}  // namespace hooks
