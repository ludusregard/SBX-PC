// Depth of field: scene (tx1) times PS_CONSTANT_PARAM_DOF.w; alpha 0 (sharp)
// to 0.92 by distance from the focus DOF.x, over DOF.z beyond and DOF.y nearer.
// DOF_QUALITY (--dof_quality, 1-8): above 1, the blurred scene is gathered
// over a disc of rings (as wide as the blur, up to 1.5 of tx1's texels) and
// the blur amount averaged over the depth's neighbors, so the low-resolution
// blur and the depth's stair steps don't show. 1 is the game's.
#include "common.glsl"

layout(constant_id = 12) const int DOF_QUALITY = 1;

layout(location = 0) in vec4 uv;

layout(location = 0) out vec4 out_color;

vec2 texture_size(texture2DArray unsigned_view, texture2DArray signed_view, sampler s,
                  uint fetch_constant) {
  return xe_texture_size_2d(fetch_constant);
}

float blur_at(vec2 at) {
  float depth = sample_2d(tx0, at).x;
  vec4 camera = PS_CONSTANT_PARAM_CAMERA, dof = PS_CONSTANT_PARAM_DOF;
  float distance = -camera.w / ((1.0 - depth) * camera.z - camera.y);
  float from_focus = distance - dof.x;
  return from_focus > 0.0 ? clamp((from_focus - dof.z) / dof.z, 0.0, 1.0)
                          : clamp((-from_focus - dof.y) / dof.y, 0.0, 1.0);
}

void main() {
  int quality = clamp(DOF_QUALITY, 1, 8);
  float blur = blur_at(uv.xy);
  vec3 scene = sample_2d(tx1, uv.xy).rgb;
  if (quality > 1) {
    vec2 depth_texel = 1.0 / texture_size(tx0);
    blur = (blur * 4.0 + blur_at(uv.xy + vec2(depth_texel.x, 0.0)) +
            blur_at(uv.xy - vec2(depth_texel.x, 0.0)) + blur_at(uv.xy + vec2(0.0, depth_texel.y)) +
            blur_at(uv.xy - vec2(0.0, depth_texel.y))) * 0.125;
    vec2 radius = 1.5 * blur / texture_size(tx1);
    float weight = 1.0;
    for (int ring = 1; ring < quality; ring++) {
      float along = float(ring) / float(quality - 1);
      int taps = 6 * ring;
      for (int k = 0; k < taps; k++) {
        float angle = 6.2831853 * (float(k) + 0.5 * float(ring & 1)) / float(taps);
        scene += sample_2d(tx1, uv.xy + vec2(cos(angle), sin(angle)) * radius * along).rgb;
        weight += 1.0;
      }
    }
    scene /= weight;
  }
  vec4 color = vec4(scene * PS_CONSTANT_PARAM_DOF.w, 0.92 * blur);
  if (!xe_alpha_test_passes(color.a)) discard;
  out_color = xe_color_output(color, 0);
}
