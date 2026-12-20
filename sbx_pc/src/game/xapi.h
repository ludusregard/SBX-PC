// The rest of the system library (xapi.cpp): the memory
// copy and fill, text conversion and comparison, the clocks, local time and
// the time zone, the memory status, debug output and the debug monitor's
// notifications. Kernel calls go through threads_system.cpp (threads.h).

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace game {

using guest::u16_be;
using guest::u32_be;

struct LocalTime;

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

// The rest of the library's calls the game's code makes (guest addresses as
// words): QueryPerformanceFrequency and QueryPerformanceCounter (nonzero),
// GlobalMemoryStatus, XContentCalculateSize (`folders` the content's),
// OutputDebugStringA and W, the debug monitor's notifications 37 and 38,
// MultiByteToWideChar and WideCharToMultiByte (the flags and the default
// character left out: never read), CompareStringA (1 less, 2 equal, 3
// greater), GetLocalTime and GetFileSize (`high` may be null).
uint32_t PerformanceFrequency(guest::Guest& g, guest::be<int64_t>* frequency);
uint32_t PerformanceCounter(guest::be<int64_t>* counter);
void MemoryStatusOf(guest::Guest& g, MemoryStatus* status);
uint64_t ContentSize(uint32_t data_bytes, uint32_t folders);
void OutputDebugText(guest::Guest& g, uint32_t text);
void OutputDebugWideText(guest::Guest& g, uint32_t text);
uint32_t NotifyMonitor37(guest::Guest& g, uint32_t first, uint32_t second, uint32_t third);
uint32_t NotifyMonitor38(guest::Guest& g, uint32_t value);
uint32_t MultiByteToWideChar(guest::Guest& g, uint32_t code_page, uint32_t text, int32_t length,
                             uint32_t wide, int32_t capacity);
uint32_t WideCharToMultiByte(guest::Guest& g, uint32_t code_page, uint32_t wide, int32_t length,
                             uint32_t text, int32_t capacity, u32_be* used_default);
uint32_t CompareText(guest::Guest& g, uint32_t flags, uint32_t first, int32_t first_length,
                     uint32_t second, int32_t second_length);
void LocalTimeNow(guest::Guest& g, LocalTime* out);
uint32_t FileSize(guest::Guest& g, uint32_t file, u32_be* high);
// lstrcpyW (the C runtime's wcscpy): gives `to`.
uint32_t CopyWideText(uint32_t to, uint32_t from);
// XUserSetContext and XUserSetProperty: the Ex calls with no request.
uint32_t SetUserContext(guest::Guest& g, uint32_t user, uint32_t id, uint32_t value);
uint32_t SetUserProperty(guest::Guest& g, uint32_t user, uint32_t id, uint32_t size,
                         uint32_t value);

}  // namespace xapi
}  // namespace game
