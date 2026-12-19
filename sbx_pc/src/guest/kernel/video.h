// The video mode the kernel tells the game (XGetVideoMode, VdQueryVideoMode):
// the console's 1280 x 720 at 60 Hz, progressive, widescreen, high
// definition, the mode the game draws in (helper_imports.cpp).

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace guest::kernel {

// The mode.
constexpr uint32_t kVideoWidth = 1280;
constexpr uint32_t kVideoHeight = 720;
constexpr float kVideoRefreshRate = 60.0f;

// X_VIDEO_MODE.
struct VideoMode {
  u32_be width;
  u32_be height;
  u32_be interlaced;
  u32_be widescreen;
  u32_be high_definition;
  f32_be refresh_rate;
  u32_be video_standard;  // 1 NTSC
  u32_be unknown_1C;
  u32_be unknown_20;
  u32_be reserved[3];
};
GUEST_SIZE(VideoMode, 48);
GUEST_OFFSET(VideoMode, refresh_rate, 0x14);

// X_DISPLAY_INFO (VdGetCurrentDisplayInformation): the front buffer, the
// scaler and the display.
struct DisplayInformation {
  u16_be front_buffer_width;
  u16_be front_buffer_height;
  uint8_t front_buffer_color_format;
  uint8_t front_buffer_pixel_format;
  uint8_t unknown_6[2];
  u32_be scaler_source_left;
  u32_be scaler_source_top;
  u32_be scaler_source_right;
  u32_be scaler_source_bottom;
  u32_be scaled_output_width;
  u32_be scaled_output_height;
  u32_be vertical_filter_type;
  f32_be vertical_filter[3];
  u32_be horizontal_filter_type;
  f32_be horizontal_filter[3];
  u16_be overscan_left;
  u16_be overscan_top;
  u16_be overscan_right;
  u16_be overscan_bottom;
  u16_be display_width;
  u16_be display_height;
  f32_be display_refresh_rate;
  u32_be display_interlaced;
  uint8_t display_color_format;
  uint8_t unknown_55;
  u16_be actual_display_width;
};
GUEST_SIZE(DisplayInformation, 0x58);
GUEST_OFFSET(DisplayInformation, scaled_output_width, 0x18);
GUEST_OFFSET(DisplayInformation, horizontal_filter_type, 0x30);
GUEST_OFFSET(DisplayInformation, overscan_left, 0x40);
GUEST_OFFSET(DisplayInformation, display_refresh_rate, 0x4C);
GUEST_OFFSET(DisplayInformation, actual_display_width, 0x56);
GUEST_OFFSET(DisplayInformation, display_width, 0x48);

// Writes the mode at `mode_address`.
void WriteVideoMode(uint32_t mode_address);

}  // namespace guest::kernel
