#version 450
// SBX's tone mapping (--tone_mapping), on the race's main view right after
// the game's final color (ps C5EDA6DC536A2095, drawn without its clamps) and
// on the menus' 3D view (garage, parking area) before it's resolved: the
// GT7 curve's highlight roll-off in place of the clamp to 1, after the
// exposure (--tone_mapping_exposure, times exposure.comp's with
// --auto_exposure). The game's 1.0 is the SDR paper white (250 cd/m^2).

layout(set = 0, binding = 0) uniform sampler2D source;  // the resolved main view
layout(set = 0, binding = 1) readonly buffer AutoExposure {
  float exposure;
  float log_average;
  uint frames;
  float unused;
} auto_exposure;

layout(push_constant) uniform Constants {
  float exposure;      // 2^tone_mapping_exposure
  int use_auto;        // --auto_exposure
  float input_scale;   // the view's stored values to the game's (its resolve's bias)
  float output_scale;  // and back, for the view (1 into a copy)
} constants;

layout(location = 0) out vec4 color;

#include "gt7_tone_mapping.glsl"

const float kGameWhite = kGt7SdrPaperWhite / kGt7ReferenceLuminance;

void main() {
  vec4 scene = texelFetch(source, ivec2(gl_FragCoord.xy), 0);
  scene.rgb *= constants.input_scale;
  float exposure = constants.exposure;
  if (constants.use_auto != 0) {
    exposure *= auto_exposure.exposure;
  }
  vec3 rgb = gt7_rec709_to_rec2020(max(scene.rgb, vec3(0.0)) * (exposure * kGameWhite));
  Gt7ToneMapping tone = gt7_tone_mapping(kGt7SdrPaperWhite, true);
  color = vec4(max(gt7_rec2020_to_rec709(gt7_apply(tone, rgb)), vec3(0.0)) * constants.output_scale,
               scene.a);
}
