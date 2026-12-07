// Motion blur: velocity tx1 (0.5 + motion / 4, screen_motion.frag) times
// PS_CONSTANT_PARAM_POSTBLUR.x, offsets capped at +-POSTBLUR.y; scene (tx0)
// taps at 1/3, 2/3 and 1 of it, weights 0.6, 0.3, 0.1; times POSTBLUR.w,
// alpha POSTBLUR.z. 0 where squared motion <= PS_CONSTANT_PARAM_POSTBLUR2.x.
// MOTION_BLUR_QUALITY (--motion_blur_quality, 1-8): taps per third, sharing
// its weight. 1 is the game's three taps.
#include "common.glsl"

layout(constant_id = 10) const int MOTION_BLUR_QUALITY = 1;

layout(location = 0) in vec4 uv;

layout(location = 0) out vec4 out_color;

void main() {
  vec4 blur = PS_CONSTANT_PARAM_POSTBLUR;
  vec2 stored = sample_2d(tx1, uv.xy).xy;
  vec2 motion = vec2(stored.x * 2.0 - 1.0, 1.0 - stored.y * 2.0);
  const float kWeights[3] = float[](0.6, 0.3, 0.1);
  int taps = clamp(MOTION_BLUR_QUALITY, 1, 8);
  // Sampled at every pixel so the texture level is defined.
  vec3 sum = vec3(0.0);
  for (int third = 0; third < 3; third++) {
    for (int k = 1; k <= taps; k++) {
      float along = (float(third) + float(k) / float(taps)) / 3.0;
      vec2 offset = clamp(motion * along * blur.x, -blur.y, blur.y);
      sum += sample_2d(tx0, uv.xy + offset).rgb * (kWeights[third] / float(taps));
    }
  }
  bool moving = dot(motion, motion) > PS_CONSTANT_PARAM_POSTBLUR2.x;
  vec4 color = moving ? vec4(sum * blur.w, blur.z) : vec4(0.0);
  if (!xe_alpha_test_passes(color.a)) discard;
  out_color = xe_color_output(color, 0);
}
