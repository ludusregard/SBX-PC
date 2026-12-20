// Online races: CarSound::Update played with the other player's car as a remote car
// (car_audio_log.cpp).

#pragma once

#include <cstdint>

namespace guest {
struct Guest;
}

namespace sbx::online {

// CarSound::Update (sub_8210FFA0): `sound` the car audio object.
void UpdateCarSound(guest::Guest& g, uint32_t sound);

}  // namespace sbx::online
