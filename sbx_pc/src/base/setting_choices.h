// The fixed values a setting takes, as the F4 menu lists them, and the ranges
// of the ones shown as sliders. Also written out by --engine-info for the
// launcher.

#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sbx::settings {

struct Choice {
  std::string value, label;
};

// Empty for a setting with free values or a list made at run time (displays,
// languages).
std::vector<Choice> Choices(std::string_view name);

struct Range {
  int min, max;
  std::string_view format;  // printf format for a slider's text
};

std::optional<Range> SliderRange(std::string_view name);

}  // namespace sbx::settings
