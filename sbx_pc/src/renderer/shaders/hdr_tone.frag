#version 450
// --hdr, the 3D view (race, garage, parking area): the scene before the SDR
// tone mapping
// (tone_mapping.frag), read as display-encoded like the game's own values
// (a 2.2 power to linear), the game's white at --hdr_paper_white, then the
// GT7 curve for an HDR display of --hdr_peak_nits. Out: scRGB (linear
// Rec.709, 1.0 is 80 cd/m^2).

layout(set = 0, binding = 0) uniform sampler2D source;  // the resolved main view
layout(set = 0, binding = 1) readonly buffer AutoExposure {
  float exposure;
  float log_average;
  uint frames;
  float unused;
} auto_exposure;

layout(push_constant) uniform Constants {
  float exposure;     // 2^tone_mapping_exposure
  int use_auto;       // --auto_exposure
  float paper_white;  // cd/m^2
  float peak;         // cd/m^2
  float input_scale;  // the view's stored values to the game's
  float pad0;
  float pad1;
  float pad2;
} constants;

layout(location = 0) out vec4 color;

#include "gt7_tone_mapping.glsl"

void main() {
  vec4 scene = texelFetch(source, ivec2(gl_FragCoord.xy), 0) * constants.input_scale;
  float exposure = constants.exposure;
  if (constants.use_auto != 0) {
    exposure *= auto_exposure.exposure;
  }
  vec3 linear = pow(max(scene.rgb * exposure, vec3(0.0)), vec3(2.2)) *
                (constants.paper_white / kGt7ReferenceLuminance);
  Gt7ToneMapping tone = gt7_tone_mapping(max(constants.peak, 250.0), false);
  vec3 mapped = gt7_rec2020_to_rec709(gt7_apply(tone, gt7_rec709_to_rec2020(linear)));
  color = vec4(max(mapped, vec3(0.0)) * (kGt7ReferenceLuminance / 80.0), 1.0);
}
