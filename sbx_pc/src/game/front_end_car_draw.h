// Front-end car license plates (front_end_car_draw.cpp).

#pragma once

#include <cstdint>

namespace game {

// Plates::Show and Plates::Hide (sub_820DEF48, sub_820DEF58): both plates of
// the car at its address.
void PlatesShow(uint32_t car);
void PlatesHide(uint32_t car);

}  // namespace game
