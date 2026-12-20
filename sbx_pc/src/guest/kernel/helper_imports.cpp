// More of SBX's kernel helpers: the word compare and
// fill, the raised exceptions, the debugger break, the fatal stops, the
// return to the dashboard, the video mode and the console's language. Each gives what ReXGlue's
// kernel gives for the same input, except where ReXGlue's would break into a
// debugger: SBX logs what and from where, and stops (with no debugger
// attached ReXGlue's ends the game there too on Windows).

#include "base/log.h"
#include "base/settings.h"
#include "game/guest_types.h"
#include "game/threads.h"
#include "guest/kernel/imports.h"
#include "guest/kernel/video.h"
#include "hooks/patch_loader.h"

#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <string>

SBX_SETTING_DECLARE(int32_t, user_language);  // helpers.cpp

namespace guest::kernel {

uint32_t CompareMemoryWords(uint32_t source, uint32_t length, uint32_t pattern) {
  if (source % 4 != 0 || length % 4 != 0) {
    return 0;
  }
  uint32_t matches = 0;
  for (uint32_t i = 0; i < length / 4; ++i) {
    if (*At<u32_be>(source + 4 * i) == pattern) {
      ++matches;
    }
  }
  return matches;
}

void FillMemoryWords(uint32_t destination, uint32_t length, uint32_t pattern) {
  for (uint32_t i = 0; i < length / 4; ++i) {
    *At<u32_be>(destination + 4 * i) = pattern;
  }
}

namespace {

// What SetThreadName raises (its parameters).
struct ThreadNameInfo {
  u32_be type;  // 0x1000
  u32_be name;
  u32_be thread_id;
  u32_be flags;
};
GUEST_SIZE(ThreadNameInfo, 16);

constexpr uint32_t kSetThreadName = 0x406D1388;
constexpr uint32_t kCppException = 0xE06D7363;

// A guest string, at most `limit` characters (empty for 0).
std::string GuestText(uint32_t address, size_t limit = 128) {
  std::string text;
  if (address == 0) {
    return text;
  }
  for (const char* c = At<char>(address); *c != '\0' && text.size() < limit; ++c) {
    text.push_back(*c >= 32 && *c < 127 ? *c : '?');
  }
  return text;
}

}  // namespace

void RaiseException(uint32_t record_address, uint32_t caller) {
  const game::ExceptionRecord* record = At<game::ExceptionRecord>(record_address);
  switch (uint32_t(record->code)) {
    case kSetThreadName: {
      const ThreadNameInfo* info = reinterpret_cast<const ThreadNameInfo*>(record->parameters);
      SBX_LOG_DEBUG("kernel: thread {} named \"{}\"", int32_t(uint32_t(info->thread_id)),
                    GuestText(info->name, 64));
      return;
    }
    case kCppException:
      // (_CxxThrowException logs its type.)
      SBX_LOG_ERROR("kernel: a C++ exception (object 0x{:08X}, throw information 0x{:08X}) "
                    "thrown from 0x{:08X} has no handler; the game can't go on",
                    uint32_t(record->parameters[1]), uint32_t(record->parameters[2]), caller);
      break;
    default:
      SBX_LOG_ERROR("kernel: exception 0x{:08X} raised from 0x{:08X} (at 0x{:08X}) has no "
                    "handler; the game can't go on",
                    uint32_t(record->code), caller, uint32_t(record->address));
      break;
  }
  std::abort();
}

void BreakIntoDebugger(uint32_t caller) {
  SBX_LOG_ERROR("kernel: DbgBreakPoint from 0x{:08X} (a debugger break); the game can't go on",
                caller);
  std::abort();
}

void BugCheck(uint32_t code, uint32_t parameter1, uint32_t parameter2, uint32_t parameter3,
              uint32_t parameter4, uint32_t caller) {
  SBX_LOG_ERROR("kernel: *** STOP 0x{:08X} (0x{:08X}, 0x{:08X}, 0x{:08X}, 0x{:08X}) from "
                "0x{:08X}; the game can't go on",
                code, parameter1, parameter2, parameter3, parameter4, caller);
  std::abort();
}

void ReturnToFirmware(uint32_t routine, uint32_t caller) {
  SBX_LOG_ERROR("kernel: the game asked to go back to the dashboard (routine {}) from 0x{:08X}",
                routine, caller);
  std::exit(0);
}

void WriteVideoMode(uint32_t mode_address) {
  VideoMode* mode = At<VideoMode>(mode_address);
  *mode = VideoMode{};
  mode->width = kVideoWidth;
  mode->height = kVideoHeight;
  mode->interlaced = 0;
  mode->widescreen = kVideoWidth * 3 >= kVideoHeight * 4 ? 1u : 0u;
  mode->high_definition = kVideoWidth >= 1280 || kVideoHeight >= 720 ? 1u : 0u;
  mode->refresh_rate = kVideoRefreshRate;
  mode->video_standard = 1;
  mode->unknown_1C = 0x4A;
  mode->unknown_20 = 0x01;
}

// XGetLanguage: the console language of SBX's language setting (its
// ADDON.xml code), else user_language (1 English).
uint32_t ConsoleLanguage() {
  struct Code {
    const char* code;
    uint32_t language;
  };
  static constexpr Code kCodes[] = {{"EN", 1}, {"JP", 2}, {"JA", 2}, {"DE", 3},  {"FR", 4},
                                    {"ES", 5}, {"ESP", 5}, {"IT", 6}, {"KO", 7}, {"ZH", 8},
                                    {"PT", 9}, {"PL", 11}, {"RU", 12}};
  std::string active = patch_loader::ActiveLanguage();
  for (char& c : active) {
    c = char(std::toupper(static_cast<unsigned char>(c)));
  }
  uint32_t language = uint32_t(SBX_GET(user_language));
  for (const Code& code : kCodes) {
    if (active == code.code) {
      language = code.language;
    }
  }
  return language;
}

}  // namespace guest::kernel
