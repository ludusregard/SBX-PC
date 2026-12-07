// The SDK names and opens the log file (logs/<app>_<n>.log); we take it over
// from its sink and forward the SDK's own lines into ours.

#include "base/log_sdk.h"

#include <memory>
#include <string>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/logging/sink.h>
#include <spdlog/sinks/base_sink.h>
#include <spdlog/sinks/rotating_file_sink.h>

#include "base/log.h"

REXCVAR_DECLARE(std::string, log_level);

namespace base {

namespace {

LogLevel FromSpdlog(spdlog::level::level_enum level) {
  switch (level) {
    case spdlog::level::trace:
    case spdlog::level::debug: return LogLevel::kDebug;
    case spdlog::level::info: return LogLevel::kInfo;
    case spdlog::level::warn: return LogLevel::kWarn;
    default: return LogLevel::kError;
  }
}

// The SDK's loggers already filter by --log_level; every line that gets
// here is written.
class ForwardSink : public spdlog::sinks::base_sink<spdlog::details::null_mutex> {
 protected:
  void sink_it_(const spdlog::details::log_msg& msg) override {
    WriteLogLine(FromSpdlog(msg.level),
                 std::string_view(msg.logger_name.data(), msg.logger_name.size()),
                 std::string_view(msg.payload.data(), msg.payload.size()));
  }
  void flush_() override {}
};

}  // namespace

void TakeOverSdkLogFile() {
  std::shared_ptr<spdlog::sinks::rotating_file_sink_mt> sdk_file;
  if (auto core = rex::GetLogger(rex::log::core())) {
    for (const auto& sink : core->sinks()) {
      if (auto file = std::dynamic_pointer_cast<spdlog::sinks::rotating_file_sink_mt>(sink)) {
        sdk_file = file;
      }
    }
  }
  if (!sdk_file) {
    // Without the SDK's file there's no name to take: our lines go nowhere.
    StartLogFile("", "off");
    return;
  }
  // Removed and turned off: a category the SDK registers later (such as "sys")
  // still gets the file sink. The SDK keeps the file open, unused.
  sdk_file->set_level(spdlog::level::off);
  rex::RemoveSink(sdk_file);
  rex::AddSink(std::make_shared<ForwardSink>());
  StartLogFile(sdk_file->filename(), REXCVAR_GET(log_level));
}

}  // namespace base
