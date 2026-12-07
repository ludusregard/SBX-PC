// The tick's physics input from the samples over the last tick's interval
// (--subtick_input_sensitivity s). Weights cover all five axes together:
// L is 1 for the newest sample (the tick's own record), P is a sample's change
// relative to the interval's biggest. Weight = (1 - s) L + s (L + P) / 2,
// normalized: 0 is the game's own reading, 1 half newest, half the biggest
// changes. The first sample is last tick's and gets no weight.

#include "base/settings.h"
#include "subtick/input.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

SBX_SETTING_DOUBLE(subtick_input_sensitivity, 0.5, "Graphics", "Game/Frame Rate", "0.0-1.0.");

namespace subtick {

ControlSample Input_Aggregate(const std::vector<ControlSample>& samples) {
  if (samples.empty()) {
    return ControlSample{};
  }
  const size_t last = samples.size() - 1;
  if (last == 0) {
    return samples[0];
  }
  const double s = std::clamp(SBX_GET(subtick_input_sensitivity), 0.0, 1.0);

  // Change from the previous sample, each axis scaled to the 16-bit range.
  std::vector<double> change(samples.size(), 0.0);
  double peak = 0;
  for (size_t i = 1; i < samples.size(); i++) {
    double sum = 0;
    for (int k = 0; k < 5; k++) {
      sum += std::abs(double(samples[i].axes[k]) - double(samples[i - 1].axes[k])) / 32767.0;
    }
    change[i] = sum;
    peak = std::max(peak, sum);
  }

  std::vector<double> weight(samples.size(), 0.0);
  double total = 0;
  for (size_t i = 1; i < samples.size(); i++) {
    double newest = i == last ? 1.0 : 0.0;
    double biggest = peak > 0 ? change[i] / peak : 0.0;
    weight[i] = (1 - s) * newest + s * (newest + biggest) / 2;
    total += weight[i];
  }
  if (total <= 0) {
    return samples[last];
  }

  ControlSample out;
  out.at = samples[last].at;
  out.presence = samples[last].presence;  // flags, not blended
  for (int k = 0; k < 5; k++) {
    double value = 0;
    for (size_t i = 1; i < samples.size(); i++) {
      value += weight[i] / total * double(samples[i].axes[k]);
    }
    out.axes[k] = int16_t(std::clamp(std::lround(value), -32768L, 32767L));
  }
  return out;
}

}  // namespace subtick
