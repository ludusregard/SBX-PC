// The race's screen object: the full-screen speed effect drawn in a camera
// pass. RaceScene::SetUp makes it.

#pragma once

#include "game/guest_types.h"

namespace game {

struct ScreenObject {
  guest::u32_be vertex_declaration;
  guest::u32_be texture;
  uint8_t unknown_8[16];
  uint8_t running;
  uint8_t unknown_25;
  uint8_t stopping;  // Set by ScreenObject::Stop while it runs.
  uint8_t strength_set;
  // The source's virtual slots 13, 21 and 22, kept when it starts.
  guest::f32_be source_value_28;
  guest::f32_be source_value_32;
  guest::f32_be source_value_36;
  uint8_t unknown_40[12];
  guest::f32_be strength;  // 0.0 to 1.0.
  guest::i32_be camera_pass;
  uint8_t unknown_60[4];
  guest::u32_be source;  // An object with a vtable, or 0.
  uint8_t unknown_68[76028];
  uint8_t uv_map[4];  // The ring points' texture coordinates (a std::map).
  uint8_t unknown_76100[51872];
};
GUEST_SIZE(ScreenObject, 127972);
GUEST_OFFSET(ScreenObject, stopping, 26);
GUEST_OFFSET(ScreenObject, source_value_28, 28);
GUEST_OFFSET(ScreenObject, strength, 52);
GUEST_OFFSET(ScreenObject, camera_pass, 56);
GUEST_OFFSET(ScreenObject, source, 64);
GUEST_OFFSET(ScreenObject, uv_map, 76096);

// ScreenObject::Start, Stop and SetSpeed (sub_8212DB48, sub_8212DBF8,
// sub_8212E928).
void ScreenObjectStart(guest::Guest& g, ScreenObject* object);
void ScreenObjectStop(ScreenObject* object);
void ScreenObjectSetSpeed(guest::Guest& g, ScreenObject* object, double strength);

}  // namespace game
