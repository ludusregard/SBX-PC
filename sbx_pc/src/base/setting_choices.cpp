#include "base/setting_choices.h"

#include "online/regions.h"

#include <format>

namespace sbx::settings {

std::vector<Choice> Choices(std::string_view name) {
  if (name == "renderer_api") {
    return {{"vulkan", "Vulkan"}, {"d3d12", "D3D12"}};
  }
  if (name == "log_level") {
    return {{"trace", "Trace"}, {"debug", "Debug"}, {"info", "Info"}, {"warn", "Warn"},
            {"error", "Error"}, {"critical", "Critical"}, {"off", "Off"}};
  }
  if (name == "vsync") {
    return {{"off", "Off"},
            {"fast", "Fast"},
            {"double", "Double-buffered"},
            {"triple", "Triple-buffered"},
            {"adaptive", "Adaptive"}};
  }
  if (name == "tick_replay") {
    return {{"off", "Off"}, {"check", "Check (compare)"}, {"on", "On"}};
  }
  if (name == "units") {
    return {{"metric", "Metric"}, {"imperial", "Imperial"}};
  }
  if (name == "hud") {
    return {{"off", "Off"}, {"simple", "Simple"}, {"advanced", "Advanced"}, {"verbose", "Verbose"}};
  }
  if (name == "online_backend") {
    return {{"eos", "EOS (internet)"}, {"lan", "LAN"}, {"off", "Off"}};
  }
  if (name == "storage_backend") {
    return {{"hdd", "Hard drive"}};
  }
  if (name == "online_region") {
    std::vector<Choice> regions;
    for (const online::Region& region : online::kRegions) {
      regions.push_back({std::to_string(region.code), region.name});
    }
    return regions;
  }
  if (name == "aspect_ratio") {
    return {{"auto", "Auto"},   {"4:3", "4:3"},   {"16:10", "16:10"}, {"16:9", "16:9"},
            {"21:9", "21:9"},   {"32:9", "32:9"}, {"48:9", "48:9"}};
  }
  if (name == "ao_method") {
    return {{"cortao", "CORTAO"}, {"xegtao", "XeGTAO"}};
  }
  if (name == "debug_course_map") {
    // Course table rows (game/course_tables.h); others can be typed in the settings file.
    return {{"off", "Off"},
            {"0", "Race map, Night"},
            {"1", "Race map, Midnight"},
            {"2", "Race map, Dawn"},
            {"3", "Test course"}};
  }
  if (name == "sbx_image_source") {
    return {{"image", "SBX.image"}, {"tables", "Tables only"}};
  }
  if (name == "tone_mapping") {
    return {{"off", "Off"}, {"gt7", "GT7"}};
  }
  if (name == "anti_aliasing") {
    return {{"off", "Off"},   {"msaa", "MSAA"},          {"cmaa2", "CMAA2"},
            {"fxaa", "FXAA"}, {"dlaa", "DLAA"},          {"fsr", "FSR Native AA"},
            {"xess", "XeSS Native AA"}};
  }
  if (name == "upscaler") {
    return {{"dlss", "DLSS"}, {"fsr", "FSR"}, {"xess", "XeSS"}};
  }
  if (name == "msaa") {
    return {{"game", "Original"}, {"2x", "2x"}, {"4x", "4x"}, {"8x", "8x"}, {"16x", "16x"}};
  }
  // The game's buffers: their size at each multiple.
  struct GameBuffer {
    const char* name;
    uint32_t width, height;
  };
  static constexpr GameBuffer kGameBuffers[] = {{"shadow_quality", 1024, 1024},
                                                {"reflection_quality", 256, 256},
                                                {"projected_texture_quality", 512, 512},
                                                {"mirror_quality", 512, 128}};
  for (const GameBuffer& buffer : kGameBuffers) {
    if (name != buffer.name) {
      continue;
    }
    std::vector<Choice> choices = {{"auto", "Auto (resolution)"}};
    for (uint32_t times : {1u, 2u, 4u}) {
      const uint32_t width = buffer.width * times;
      const uint32_t height = buffer.height * times;
      choices.push_back({std::format("{}x", times),
                         width == height ? std::format("{}x ({})", times, width)
                                         : std::format("{}x ({}x{})", times, width, height)});
    }
    return choices;
  }
  // The vinyl sheet (game/vinyl_sheet.cpp): no "auto", its own size only.
  if (name == "sheet_resolution") {
    return {{"1x", "1x (1024)"}, {"2x", "2x (2048)"}, {"4x", "4x (4096)"}};
  }
  if (name == "anisotropic_filtering") {
    return {{"off", "Off"}, {"2x", "2x"}, {"4x", "4x"}, {"8x", "8x"}, {"16x", "16x"}};
  }
  if (name == "xbox_gamma") {
    return {{"off", "Off"}, {"hdtv", "HDTV"}, {"power", "Power"}};
  }
  return {};
}

std::optional<Range> SliderRange(std::string_view name) {
  if (name == "render_scale") {
    return Range{25, 200, "%d%%"};
  }
  return std::nullopt;
}

}  // namespace sbx::settings
