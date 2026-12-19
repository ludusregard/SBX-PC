// The rest of the system library (--native_xapi, xapi.cpp): the memory
// copy and fill, text conversion and comparison, the clocks, local time and
// the time zone, the memory status, debug output and the debug monitor's
// notifications. Kernel calls go through threads_system.cpp (threads.h).

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace game {

using guest::u16_be;
using guest::u32_be;

// A date and time split into fields, as the kernel gives it (TIME_FIELDS).
struct TimeFields {
  u16_be year;
  u16_be month;
  u16_be day;
  u16_be hour;
  u16_be minute;
  u16_be second;
  u16_be millisecond;
  u16_be weekday;
};
GUEST_SIZE(TimeFields, 16);

// The console's time zone (TIME_ZONE_INFORMATION). The change dates are
// either a date (year set) or "the Nth weekday of the month" (year 0, `day`
// the week, 5 for the last).
struct TimeZoneInformation {
  guest::be<int32_t> bias;  // Minutes from local time to UTC.
  u16_be standard_name[32];
  uint8_t standard_date[16];  // A LocalTime.
  guest::be<int32_t> standard_bias;
  u16_be daylight_name[32];
  uint8_t daylight_date[16];  // A LocalTime.
  guest::be<int32_t> daylight_bias;
};
GUEST_SIZE(TimeZoneInformation, 172);
GUEST_OFFSET(TimeZoneInformation, standard_date, 68);
GUEST_OFFSET(TimeZoneInformation, standard_bias, 84);
GUEST_OFFSET(TimeZoneInformation, daylight_name, 88);
GUEST_OFFSET(TimeZoneInformation, daylight_date, 152);
GUEST_OFFSET(TimeZoneInformation, daylight_bias, 168);

// GlobalMemoryStatus's answer (MEMORYSTATUS).
struct MemoryStatus {
  u32_be size;
  u32_be load;
  u32_be total_physical;
  u32_be available_physical;
  u32_be total_page_file;
  u32_be available_page_file;
  u32_be total_virtual;
  u32_be available_virtual;
};
GUEST_SIZE(MemoryStatus, 32);

// The kernel's memory statistics (MM_STATISTICS), as GlobalMemoryStatus
// reads them.
struct MemoryStatistics {
  u32_be size;
  u32_be total_pages;
  u32_be kernel_pages;
  u32_be available_pages;
  u32_be title_total_virtual;
  u32_be title_reserved_virtual;
  // The title's physical, pool, stack, image, heap, virtual, page table and
  // cache pages.
  u32_be title_pages[8];
  u32_be system[11];  // The system's figures, as the title's from available_pages.
  u32_be highest_physical_page;
};
GUEST_SIZE(MemoryStatistics, 104);
GUEST_OFFSET(MemoryStatistics, title_pages, 0x18);
GUEST_OFFSET(MemoryStatistics, highest_physical_page, 0x64);

namespace xapi {

// XMemCpy: `count` bytes from `from` to `to` (the ranges shouldn't overlap;
// when they do, the bytes are the original's). Gives `to`.
uint32_t CopyMemory(guest::Guest& g, uint32_t to, uint32_t from, uint32_t count);
// XMemSet: `count` bytes at `to` set to the value's low byte. Gives `to`.
uint32_t FillMemory(uint32_t to, uint32_t value, uint32_t count);

// GetTickCount: milliseconds since the console started.
uint32_t TickCount();

}  // namespace xapi
}  // namespace game
