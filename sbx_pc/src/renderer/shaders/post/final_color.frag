// Final color from the game's display settings, each step clamped to 0-1:
//   USE_HSV_SCALE  hue += HSV_SCALE.x (turns), saturation, value *= .y, .z
//   CARIBRATE.x    brightness, added
//   USE_GAMMA      per-channel exponents GAMMA.xyz
//   CARIBRATE.y    contrast around 0.5
//   CARIBRATE.z    desaturation toward luminance
// With SBX's tone mapping (sbx_sprite_mode 5, passes*.cpp) nothing is clamped
// to 1: tone_mapping.frag rolls the highlights off after.
#include "common.glsl"

layout(location = 0) in vec4 uv;

layout(location = 0) out vec4 out_color;

vec3 rgb_to_hsv(vec3 color) {
  float value = max(max(color.r, color.g), color.b);
  float delta = value - min(min(color.r, color.g), color.b);
  if (delta == 0.0) return vec3(0.0, 0.0, value);
  vec3 below = ((value - color) / 6.0 + delta * 0.5) * (1.0 / delta);
  float hue;
  if (color.r == value) {
    hue = below.b - below.g;
  } else if (color.g == value) {
    hue = 1.0 / 3.0 + below.r - below.b;
  } else {
    hue = 2.0 / 3.0 + below.g - below.r;
  }
  if (hue < 0.0) hue += 1.0;
  if (hue > 1.0) hue -= 1.0;
  return vec3(hue, delta * (1.0 / value), value);
}

vec3 hsv_to_rgb(vec3 hsv) {
  float hue = fract(hsv.x), saturation = hsv.y, value = hsv.z;
  if (saturation == 0.0) return vec3(value);
  float h = hue * 6.0;
  float sector = floor(h);
  float f = h - sector;
  float p = value * (1.0 - saturation);
  float q = value * (1.0 - saturation * f);
  float t = value * (1.0 - saturation * (1.0 - f));
  if (sector == 0.0) return vec3(value, t, p);
  if (sector == 1.0) return vec3(q, value, p);
  if (sector == 2.0) return vec3(p, value, t);
  if (sector == 3.0) return vec3(p, q, value);
  if (sector == 4.0) return vec3(t, p, value);
  return vec3(value, p, q);
}

bool unclamped() { return (xe_sys.sbx_sprite_mode & 0xFFu) == 5u; }

vec4 limit(vec4 color) { return unclamped() ? max(color, 0.0) : clamp(color, 0.0, 1.0); }
vec3 limit(vec3 color) { return unclamped() ? max(color, 0.0) : clamp(color, 0.0, 1.0); }

void main() {
  vec4 color = limit(sample_2d(tx0, uv.xy));
  if (PS_CONSTANT_BOOL_USE_HSV_SCALE) {
    vec4 scale = PS_CONSTANT_PARAM_HSV_SCALE;
    vec3 hsv = rgb_to_hsv(color.rgb);
    color.rgb = hsv_to_rgb(vec3(hsv.x + scale.x, hsv.y * scale.y, hsv.z * scale.z));
  }
  vec4 calibration = PS_CONSTANT_PARAM_CARIBRATE;
  color = limit(color + calibration.x);
  if (PS_CONSTANT_BOOL_USE_GAMMA) {
    // Console pow: log of the absolute value, and 0 * log(0) is 0.
    vec3 log_color = log2(abs(color.rgb));
    vec3 gamma = PS_CONSTANT_PARAM_GAMMA.xyz;
    vec3 power = vec3(times(log_color.r, gamma.x), times(log_color.g, gamma.y),
                      times(log_color.b, gamma.z));
    color.rgb = limit(exp2(power));
  }
  color = limit((color - 0.5) * calibration.y + 0.5);
  float luminance = dot(color.rgb, vec3(0.299, 0.587, 0.114));
  color.rgb = mix(color.rgb, vec3(luminance), calibration.z);
  if (!xe_alpha_test_passes(color.a)) discard;
  out_color = xe_color_output(color, 0);
}
