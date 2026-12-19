// SBX's kernel helpers (--sbx_kernel_helpers): time, the Rtl string and time
// helpers, status to error codes, the console settings, memory statistics,
// DbgPrint and the sprintf family. Each gives what ReXGlue's kernel gives
// for the same input: the game was tested against those answers.

#include "base/log.h"
#include "base/settings.h"
#include "game/threads.h"
#include "game/xapi.h"
#include "guest/kernel/clock.h"
#include "guest/kernel/format.h"
#include "guest/kernel/imports.h"
#include "guest/kernel/memory_link.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>

// The console settings the game asks for (ExGetXConfigSetting, XGetLanguage);
// handed on to ReXGlue's settings of the same name while it's linked.
SBX_SETTING_INT(user_language, 1, "ReXGlue", "Kernel",
                "The console's language (1 English, 2 Japanese, 3 German, 4 French, 5 "
                "Spanish, 6 Italian, 7 Korean, 8 Traditional Chinese, 9 Portuguese).");
SBX_SETTING_INT(user_country, 103, "ReXGlue", "Kernel", "The console's country (103 the US).");

namespace guest::kernel {

namespace {

using game::CountedString;
using game::MemoryStatistics;
using game::TimeFields;

// Kernel statuses the helpers give.
constexpr uint32_t kSuccess = 0;
constexpr uint32_t kBufferOverflow = 0x80000005;
constexpr uint32_t kInvalidParameter = 0xC000000D;
constexpr uint32_t kBufferTooSmall = 0xC0000023;
constexpr uint32_t kInvalidParameter1 = 0xC00000EF;
constexpr uint32_t kInvalidParameter2 = 0xC00000F0;
constexpr uint32_t kInvalidParameter3 = 0xC00000F1;

// --- Time ---

using Steps = std::chrono::duration<int64_t, std::ratio<1, 10'000'000>>;
using StepTime = std::chrono::time_point<std::chrono::system_clock, Steps>;

// January 1, 1601, where the console's times count from.
constexpr std::chrono::sys_days kTimeStart =
    std::chrono::year{1601} / std::chrono::January / std::chrono::day{1};

// KeQuerySystemTime: the time at `time_out` when given.
void QuerySystemTime(uint32_t time_out) {
  const uint64_t time = clock::SystemTime();
  if (time_out) {
    *At<be<uint64_t>>(time_out) = time;
  }
}

// RtlTimeToTimeFields: the time's calendar date and time of day.
void TimeToFields(uint32_t time, uint32_t fields_out) {
  const StepTime when = StepTime(kTimeStart) + Steps(int64_t(uint64_t(*At<be<uint64_t>>(time))));
  const auto day = std::chrono::floor<std::chrono::days>(when);
  const std::chrono::year_month_day date{day};
  const std::chrono::hh_mm_ss clock_time{std::chrono::floor<std::chrono::milliseconds>(when - day)};
  TimeFields* fields = At<TimeFields>(fields_out);
  fields->year = uint16_t(int(date.year()));
  fields->month = uint16_t(unsigned(date.month()));
  fields->day = uint16_t(unsigned(date.day()));
  fields->weekday = uint16_t(std::chrono::weekday{day}.c_encoding());
  fields->hour = uint16_t(clock_time.hours().count());
  fields->minute = uint16_t(clock_time.minutes().count());
  fields->second = uint16_t(clock_time.seconds().count());
  fields->millisecond = uint16_t(clock_time.subseconds().count());
}

// RtlTimeFieldsToTime: 1 with the time written, 0 when the fields make no
// date (the weekday isn't read).
uint32_t FieldsToTime(uint32_t fields_address, uint32_t time_out) {
  const TimeFields* fields = At<TimeFields>(fields_address);
  const uint16_t year = fields->year;
  const uint16_t month = fields->month;
  const uint16_t day = fields->day;
  if (year < 1601 || month < 1 || month > 12 || day < 1 || day > 31 || fields->hour > 23 ||
      fields->minute > 59 || fields->second > 59 || fields->millisecond > 999) {
    return 0;
  }
  const std::chrono::year_month_day date{std::chrono::year{year}, std::chrono::month{month},
                                         std::chrono::day{day}};
  if (!date.ok()) {
    return 0;
  }
  const StepTime when = StepTime(std::chrono::sys_days(date)) +
                        std::chrono::hours{uint16_t(fields->hour)} +
                        std::chrono::minutes{uint16_t(fields->minute)} +
                        std::chrono::seconds{uint16_t(fields->second)} +
                        std::chrono::milliseconds{uint16_t(fields->millisecond)};
  *At<be<uint64_t>>(time_out) = uint64_t((when - StepTime(kTimeStart)).count());
  return 1;
}

// --- Strings (ANSI_STRING and UNICODE_STRING are both a CountedString) ---

// RtlInitAnsiString: the string over `text` (empty for none).
void InitString(uint32_t string, uint32_t text) {
  CountedString* counted = At<CountedString>(string);
  if (text) {
    const uint16_t length = uint16_t(std::strlen(reinterpret_cast<const char*>(At<char>(text))));
    counted->length = length;
    counted->capacity = uint16_t(length + 1);
  } else {
    counted->length = 0;
    counted->capacity = 0;
  }
  counted->text = text;
}

// The characters of 16-bit text at `text`, up to its terminator.
uint32_t WideLength(uint32_t text) {
  uint32_t length = 0;
  while (*At<u16_be>(text + 2 * length) != 0) {
    ++length;
  }
  return length;
}

// RtlInitUnicodeString: the string over `text` (empty for none). The byte
// counts keep only 16 bits of the character count, as ReXGlue's do.
void InitWideString(uint32_t string, uint32_t text) {
  CountedString* counted = At<CountedString>(string);
  if (text) {
    const uint32_t length = WideLength(text);
    counted->length = uint16_t(uint16_t(length) * 2);
    counted->capacity = uint16_t(uint16_t(length + 1) * 2);
    counted->text = text;
  } else {
    counted->length = 0;
    counted->capacity = 0;
    counted->text = 0;
  }
}

// The 16-bit string's characters as UTF-8 (a lone surrogate stops the game:
// ReXGlue's conversion throws there).
std::string WideToUtf8(const CountedString& wide) {
  std::string out;
  const uint32_t count = uint16_t(wide.length) / 2;
  for (uint32_t i = 0; i < count; ++i) {
    uint32_t c = *At<u16_be>(wide.text + 2 * i);
    if (c >= 0xD800 && c <= 0xDFFF) {
      const uint32_t low = i + 1 < count ? uint32_t(*At<u16_be>(wide.text + 2 * (i + 1))) : 0;
      if (c > 0xDBFF || low < 0xDC00 || low > 0xDFFF) {
        SBX_LOG_ERROR("kernel: RtlUnicodeStringToAnsiString of a broken UTF-16 string at "
                      "0x{:08X}; the game can't go on",
                      uint32_t(wide.text));
        std::abort();
      }
      c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
      ++i;
    }
    if (c < 0x80) {
      out += char(c);
    } else if (c < 0x800) {
      out += char(0xC0 | (c >> 6));
      out += char(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
      out += char(0xE0 | (c >> 12));
      out += char(0x80 | ((c >> 6) & 0x3F));
      out += char(0x80 | (c & 0x3F));
    } else {
      out += char(0xF0 | (c >> 18));
      out += char(0x80 | ((c >> 12) & 0x3F));
      out += char(0x80 | ((c >> 6) & 0x3F));
      out += char(0x80 | (c & 0x3F));
    }
  }
  return out;
}

// RtlUnicodeStringToAnsiString: the 16-bit string as UTF-8, in a new kernel
// block (`allocate`) or the 8-bit string's own buffer, cut to fit
// (STATUS_BUFFER_OVERFLOW; that path leaves the length as it was).
uint32_t WideStringToString(uint32_t string, uint32_t wide, uint32_t allocate) {
  const std::string text = WideToUtf8(*At<CountedString>(wide));
  if (text.size() > 0xFFFF - 1) {
    return kInvalidParameter2;
  }
  CountedString* counted = At<CountedString>(string);
  if (allocate) {
    const uint32_t buffer = memory_link::AllocateKernelBlock(uint32_t(text.size() + 1));
    std::memcpy(At<char>(buffer), text.c_str(), text.size() + 1);
    counted->length = uint16_t(text.size());
    counted->capacity = uint16_t(text.size() + 1);
    counted->text = buffer;
    return kSuccess;
  }
  const uint32_t capacity = uint16_t(counted->capacity);
  char* buffer = At<char>(counted->text);
  uint32_t status = kSuccess;
  if (capacity < text.size() + 1) {
    status = kBufferOverflow;
    if (capacity == 0) {
      return status;  // ReXGlue's kernel would write before the buffer here.
    }
    std::memcpy(buffer, text.data(), capacity - 1);
  } else {
    std::memcpy(buffer, text.data(), text.size() + 1);
  }
  buffer[capacity - 1] = '\0';
  return status;
}

// RtlFreeAnsiString: frees the string's kernel block and empties it.
void FreeString(uint32_t string) {
  CountedString* counted = At<CountedString>(string);
  if (counted->text) {
    memory_link::FreeKernelBlock(counted->text);
  }
  counted->length = 0;
  counted->capacity = 0;
  counted->text = 0;
}

// RtlMultiByteToUnicodeN: each byte widened, as many as fit; the bytes
// written at `written_out` when given. Gives 0.
uint32_t MultiByteToWide(uint32_t wide, uint32_t wide_bytes, uint32_t written_out,
                         uint32_t text, uint32_t text_bytes) {
  const uint32_t count = std::min(wide_bytes >> 1, text_bytes);
  for (uint32_t i = 0; i < count; ++i) {
    *At<u16_be>(wide + 2 * i) = *At<uint8_t>(text + i);
  }
  if (written_out) {
    *At<u32_be>(written_out) = count << 1;
  }
  return 0;
}

// RtlUnicodeToMultiByteN: each character narrowed ('?' past 0xFF), as many
// as fit; the bytes written at `written_out` when given. Gives 0.
uint32_t WideToMultiByte(uint32_t text, uint32_t text_bytes, uint32_t written_out,
                         uint32_t wide, uint32_t wide_bytes) {
  const uint32_t count = std::min(wide_bytes >> 1, text_bytes);
  for (uint32_t i = 0; i < count; ++i) {
    const uint16_t c = *At<u16_be>(wide + 2 * i);
    *At<uint8_t>(text + i) = c < 256 ? uint8_t(c) : uint8_t('?');
  }
  if (written_out) {
    *At<u32_be>(written_out) = count;
  }
  return 0;
}

// --- Status codes ---

struct StatusError {
  uint32_t status;
  uint32_t error;
};

constexpr StatusError kStatusErrors[] = {
#include "guest/kernel/status_errors.inc"
};

// RtlNtStatusToDosError: the Win32 error for a kernel status.
uint32_t StatusToError(uint32_t status) {
  if (status == 0 || (status & 0x20000000)) {
    return status;  // Success, or a customer code: given back as is.
  }
  if ((status >> 16) == 0x8007) {
    return status & 0xFFFF;  // A Win32 error wrapped as an HRESULT.
  }
  if ((status & 0xF0000000) == 0xD0000000) {
    status &= ~0x30000000u;
  }
  const auto found = std::lower_bound(
      std::begin(kStatusErrors), std::end(kStatusErrors), status,
      [](const StatusError& entry, uint32_t value) { return entry.status < value; });
  if (found != std::end(kStatusErrors) && found->status == status) {
    return found->error;
  }
  if ((status >> 16) == 0xC001) {
    return status & 0xFFFF;
  }
  return 317;  // ERROR_MR_MID_NOT_FOUND
}

// --- Console settings ---

// ExGetXConfigSetting: a setting's value into `buffer` (with no buffer and a
// size of 0, only its size).
uint32_t ConfigSetting(uint16_t category, uint16_t setting, uint32_t buffer,
                       uint16_t buffer_size, uint16_t& size) {
  uint8_t value[4] = {};
  auto word = [&](uint32_t v) {
    size = 4;
    *reinterpret_cast<u32_be*>(value) = v;
  };
  if (category == 2) {  // Secured settings
    if (setting != 2) {
      SBX_LOG_WARN("kernel: console setting 2/0x{:04X} isn't known", setting);
      return kInvalidParameter2;
    }
    word(0x00001000);  // The region: the US and Canada.
  } else if (category == 3) {  // User settings
    switch (setting) {
      case 1:  // The time zone's bias, names, dates and biases: none.
      case 2:
      case 3:
      case 4:
      case 5:
      case 6:
      case 7: word(0); break;
      case 9: word(uint32_t(SBX_GET(user_language))); break;
      case 0xA: word(0x00040000); break;  // Video flags
      case 0xB: word(0x00010001); break;  // Audio flags
      case 0xC: word(0x40); break;        // Retail flags
      case 0xE:                           // Country
        size = 1;
        value[0] = uint8_t(SBX_GET(user_country));
        break;
      case 0x19:  // Parental controls: online play and accounts allowed.
        size = 1;
        value[0] = 3;
        break;
      default:
        SBX_LOG_WARN("kernel: console setting 3/0x{:04X} isn't known", setting);
        return kInvalidParameter2;
    }
  } else {
    SBX_LOG_WARN("kernel: console settings category 0x{:04X} isn't known", category);
    return kInvalidParameter1;
  }
  if (buffer) {
    if (buffer_size < size) {
      size = 0;
      return kBufferTooSmall;
    }
    std::memcpy(At<uint8_t>(buffer), value, size);
  } else if (buffer_size) {
    size = 0;
    return kInvalidParameter3;
  }
  return kSuccess;
}

// The import: the size at `size_out` when given (0 on a failure).
uint32_t GetConfigSetting(uint16_t category, uint16_t setting, uint32_t buffer,
                          uint16_t buffer_size, uint32_t size_out) {
  uint16_t size = 0;
  const uint32_t status = ConfigSetting(category, setting, buffer, buffer_size, size);
  if (size_out) {
    *At<u16_be>(size_out) = size;
  }
  return status;
}

// --- Memory statistics ---

// MmQueryStatistics: fills the record (its size word must be set) with the
// figures ReXGlue's kernel gives: fixed ones, and the free pages and
// reserved bytes from the physical pages in use.
uint32_t QueryMemoryStatistics(uint32_t statistics_address) {
  MemoryStatistics* statistics = At<MemoryStatistics>(statistics_address);
  if (!statistics) {
    return kInvalidParameter;
  }
  if (statistics->size != uint32_t(sizeof(MemoryStatistics))) {
    return kBufferTooSmall;
  }
  std::memset(statistics, 0, sizeof(MemoryStatistics));
  const memory_link::PhysicalPages pages = memory_link::PhysicalPageUse();
  statistics->size = uint32_t(sizeof(MemoryStatistics));
  statistics->total_pages = 0x00020000;  // 512 MB of 4 KB pages
  statistics->kernel_pages = 0x00000100;
  statistics->available_pages = 0x00020000 - 0x00000100 - pages.used;
  statistics->title_total_virtual = 0x2FFE0000;
  statistics->title_reserved_virtual = pages.reserved_bytes;
  statistics->title_pages[0] = 0x00001000;  // physical
  statistics->title_pages[1] = 0x00000010;  // pool
  for (int i = 2; i < 8; ++i) {
    statistics->title_pages[i] = 0x00000100;  // stack, image, heap, virtual, page table, cache
  }
  statistics->highest_physical_page = 0x0001FFFF;
  return kSuccess;
}

// --- printf (the imports themselves: their arguments are variadic) ---

// sprintf (buffer, format, ...): the characters written, or -1.
void AnswerSprintf(PPCContext& ctx, uint8_t*) {
  const uint32_t buffer = ctx.r3.u32;
  const uint32_t format_text = ctx.r4.u32;
  if (buffer == 0 || format_text == 0) {
    ctx.r3.u64 = ~0ull;
    return;
  }
  format::Arguments arguments = format::Arguments::Variadic(ctx, 2);
  std::string out;
  const int32_t count = format::Format(format_text, arguments, out);
  char* text = At<char>(buffer);
  if (count <= 0) {
    text[0] = '\0';
  } else {
    std::memcpy(text, out.data(), size_t(count));
    text[count] = '\0';
  }
  ctx.r3.u64 = uint64_t(int64_t(count));
}

// _vsnprintf (buffer, size, format, va_list): the characters the text has,
// or -1; at most `size` written, terminated when there's room.
void AnswerVsnprintf(PPCContext& ctx, uint8_t*) {
  const uint32_t buffer = ctx.r3.u32;
  const int32_t size = int32_t(ctx.r4.u32);
  const uint32_t format_text = ctx.r5.u32;
  if (buffer == 0 || size <= 0 || format_text == 0) {
    ctx.r3.u64 = ~0ull;
    return;
  }
  format::Arguments arguments = format::Arguments::List(ctx.r6.u32);
  std::string out;
  const int32_t count = format::Format(format_text, arguments, out);
  char* text = At<char>(buffer);
  if (count < 0) {
    text[0] = '\0';
  } else if (count <= size) {
    std::memcpy(text, out.data(), size_t(count));
    if (count < size) {
      text[count] = '\0';
    }
  } else {
    std::memcpy(text, out.data(), size_t(size));
  }
  ctx.r3.u64 = uint64_t(int64_t(count));
}

// vswprintf (buffer, format, va_list) on 16-bit text: the characters
// written, or -1.
void AnswerVswprintf(PPCContext& ctx, uint8_t*) {
  const uint32_t buffer = ctx.r3.u32;
  const uint32_t format_text = ctx.r4.u32;
  if (buffer == 0 || format_text == 0) {
    ctx.r3.u64 = ~0ull;
    return;
  }
  format::Arguments arguments = format::Arguments::List(ctx.r5.u32);
  std::u16string out;
  const int32_t count = format::FormatWide(format_text, arguments, out);
  if (count <= 0) {
    *At<u16_be>(buffer) = 0;
  } else {
    for (int32_t i = 0; i < count; ++i) {
      *At<u16_be>(buffer + 2 * uint32_t(i)) = uint16_t(out[size_t(i)]);
    }
    *At<u16_be>(buffer + 2 * uint32_t(count)) = 0;
  }
  ctx.r3.u64 = uint64_t(int64_t(count));
}

// DbgPrint (format, ...): the text to our log, trailing spaces and line
// ends dropped. Gives 0.
void AnswerDbgPrint(PPCContext& ctx, uint8_t*) {
  const uint32_t format_text = ctx.r3.u32;
  if (format_text != 0) {
    format::Arguments arguments = format::Arguments::Variadic(ctx, 1);
    std::string out;
    if (format::Format(format_text, arguments, out) > 0) {
      while (!out.empty() && std::isspace(static_cast<unsigned char>(out.back()))) {
        out.pop_back();
      }
      SBX_LOG_INFO("DbgPrint: {}", out);
    }
  }
  ctx.r3.u64 = 0;
}

// --- The imports: arguments from the guest registers, answers in r3 ---

void AnswerQuerySystemTime(PPCContext& ctx, uint8_t*) { QuerySystemTime(ctx.r3.u32); }
void AnswerQueryPerformanceFrequency(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = clock::kTimeBaseFrequency;
}
void AnswerTimeToTimeFields(PPCContext& ctx, uint8_t*) { TimeToFields(ctx.r3.u32, ctx.r4.u32); }
void AnswerTimeFieldsToTime(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = FieldsToTime(ctx.r3.u32, ctx.r4.u32);
}
void AnswerInitAnsiString(PPCContext& ctx, uint8_t*) { InitString(ctx.r3.u32, ctx.r4.u32); }
void AnswerInitUnicodeString(PPCContext& ctx, uint8_t*) {
  InitWideString(ctx.r3.u32, ctx.r4.u32);
}
void AnswerUnicodeStringToAnsiString(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = WideStringToString(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}
void AnswerFreeAnsiString(PPCContext& ctx, uint8_t*) { FreeString(ctx.r3.u32); }
void AnswerMultiByteToUnicodeN(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = MultiByteToWide(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
}
void AnswerUnicodeToMultiByteN(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = WideToMultiByte(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
}
void AnswerNtStatusToDosError(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = StatusToError(ctx.r3.u32);
}
void AnswerGetXConfigSetting(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = GetConfigSetting(uint16_t(ctx.r3.u32), uint16_t(ctx.r4.u32), ctx.r5.u32,
                                uint16_t(ctx.r6.u32), ctx.r7.u32);
}
void AnswerQueryStatistics(PPCContext& ctx, uint8_t*) {
  ctx.r3.u64 = QueryMemoryStatistics(ctx.r3.u32);
}

}  // namespace
}  // namespace guest::kernel

using guest::kernel::Group;

SBX_KERNEL_IMPORT(KeQuerySystemTime, Group::kHelpers, guest::kernel::AnswerQuerySystemTime)
SBX_KERNEL_IMPORT(KeQueryPerformanceFrequency, Group::kHelpers,
                  guest::kernel::AnswerQueryPerformanceFrequency)
SBX_KERNEL_IMPORT(RtlTimeToTimeFields, Group::kHelpers, guest::kernel::AnswerTimeToTimeFields)
SBX_KERNEL_IMPORT(RtlTimeFieldsToTime, Group::kHelpers, guest::kernel::AnswerTimeFieldsToTime)
SBX_KERNEL_IMPORT(RtlInitAnsiString, Group::kHelpers, guest::kernel::AnswerInitAnsiString)
SBX_KERNEL_IMPORT(RtlInitUnicodeString, Group::kHelpers, guest::kernel::AnswerInitUnicodeString)
SBX_KERNEL_IMPORT(RtlUnicodeStringToAnsiString, Group::kHelpers,
                  guest::kernel::AnswerUnicodeStringToAnsiString)
SBX_KERNEL_IMPORT(RtlFreeAnsiString, Group::kHelpers, guest::kernel::AnswerFreeAnsiString)
SBX_KERNEL_IMPORT(RtlMultiByteToUnicodeN, Group::kHelpers,
                  guest::kernel::AnswerMultiByteToUnicodeN)
SBX_KERNEL_IMPORT(RtlUnicodeToMultiByteN, Group::kHelpers,
                  guest::kernel::AnswerUnicodeToMultiByteN)
SBX_KERNEL_IMPORT(RtlNtStatusToDosError, Group::kHelpers, guest::kernel::AnswerNtStatusToDosError)
SBX_KERNEL_IMPORT(ExGetXConfigSetting, Group::kHelpers, guest::kernel::AnswerGetXConfigSetting)
SBX_KERNEL_IMPORT(MmQueryStatistics, Group::kHelpers, guest::kernel::AnswerQueryStatistics)
SBX_KERNEL_IMPORT(sprintf, Group::kHelpers, guest::kernel::AnswerSprintf)
SBX_KERNEL_IMPORT(_vsnprintf, Group::kHelpers, guest::kernel::AnswerVsnprintf)
SBX_KERNEL_IMPORT(vswprintf, Group::kHelpers, guest::kernel::AnswerVswprintf)
SBX_KERNEL_IMPORT(DbgPrint, Group::kHelpers, guest::kernel::AnswerDbgPrint)
