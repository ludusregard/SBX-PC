// The video imports (Vd*, video_imports.cpp) and the video mode the kernel
// tells the game (XGetVideoMode, VdQueryVideoMode): the console's 1280 x 720
// at 60 Hz, progressive, widescreen, high definition, the mode the game draws
// in (helper_imports.cpp). The kernel's GPU does no work of its own (SBX's
// renderer draws from the game's command lists), so the engine, interrupt and
// ring buffer calls change nothing. Addresses are guest addresses.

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

// Writes the mode at `mode_address` (VdQueryVideoMode, XGetVideoMode).
void WriteVideoMode(uint32_t mode_address);

// VdGetCurrentDisplayGamma: BT.709's kind (2) at `kind_out`, its power at
// `power_out`.
void GetDisplayGamma(uint32_t kind_out, uint32_t power_out);
// VdGetCurrentDisplayInformation: the display at `address`.
void GetDisplayInformation(uint32_t address);
// VdQueryVideoFlags: widescreen, 1024 and 1920 wide bits for the mode.
uint32_t QueryVideoFlags();
// VdGetSystemCommandBuffer: the buffer (0x94 bytes) and its second word.
void GetSystemCommandBuffer(uint32_t buffer, uint32_t second_out);
// VdInitializeScalerCommandBuffer (its destination and word count are the
// caller's stack arguments): `count` no-op words; the count.
uint32_t InitializeScalerCommandBuffer(uint32_t destination, uint32_t count);
// VdPersistDisplay: 64 bytes of physical memory at `pages_out` (the game
// frees them with MmFreePhysicalMemory); 1.
uint32_t PersistDisplay(uint32_t pages_out);
// VdSwap: the ring's packet for the front buffer (its fetch constant at
// `fetch`, pointed at physical memory); the size from the words at
// `width_word` and `height_word` (the caller's stack arguments).
void Swap(uint32_t ring, uint32_t fetch, uint32_t width_word, uint32_t height_word);

// The calls with nothing to do, and their answers.
inline uint32_t SetDisplayMode(uint32_t) { return 0; }
inline uint32_t InitializeEngines(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) { return 1; }
inline void ShutdownEngines() {}
inline uint32_t SetClockGating(uint32_t) { return 0; }
inline void SetGraphicsInterruptCallback(uint32_t, uint32_t) {}
inline void InitializeRingBuffer(uint32_t, uint32_t) {}
inline void SetRingReadPositionWriteBack(uint32_t, uint32_t) {}
inline void SetSystemCommandBufferMark(uint32_t) {}
inline uint32_t CallGraphicsNotificationRoutines(uint32_t, uint32_t) { return 0; }
inline uint32_t HsioTrainingSucceeded() { return 1; }
inline uint32_t RetrainEdramWorker(uint32_t) { return 0; }
inline uint32_t RetrainEdram(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {
  return 0;
}

}  // namespace guest::kernel
