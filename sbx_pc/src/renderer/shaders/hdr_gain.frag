#version 450
// --hdr, before the Xbox gamma: how much brighter each pixel of the frame is
// in HDR (hdr_tone.frag) than as SDR. Where the frame still shows the 3D
// view (race, garage, parking area) as the SDR tone mapping left it, the HDR
// scene over the SDR one; where the HUD, a fade or a menu changed it, 1
// (paper white). Both are taken as linear light from the same four texels,
// so a bright light's edge gets its own gain, not a halo.

layout(set = 0, binding = 0) uniform sampler2D frame;  // `shown`, before the gamma
layout(set = 0, binding = 1) uniform sampler2D sdr;    // the 3D view, tone mapped
layout(set = 0, binding = 2) uniform sampler2D hdr;    // hdr_tone.frag's (linear)

layout(push_constant) uniform Constants {
  vec2 texel;         // 1 / the frame's drawn size
  float paper_white;  // cd/m^2
  float sdr_scale;    // the kept view's stored values to the game's
} constants;

layout(location = 0) out vec4 gain;

void main() {
  vec3 shown = texelFetch(frame, ivec2(gl_FragCoord.xy), 0).rgb;
  // The four texels around the frame pixel's place in the view, weighted.
  vec2 size = vec2(textureSize(sdr, 0));
  vec2 at = gl_FragCoord.xy * constants.texel * size - 0.5;
  ivec2 base = ivec2(floor(at));
  vec2 f = at - vec2(base);
  vec4 weights = vec4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);
  ivec2 last = textureSize(sdr, 0) - 1;
  vec3 ref = vec3(0.0), sdr_linear = vec3(0.0), hdr_linear = vec3(0.0);
  for (int i = 0; i < 4; i++) {
    ivec2 p = clamp(base + ivec2(i & 1, i >> 1), ivec2(0), last);
    vec3 s = clamp(texelFetch(sdr, p, 0).rgb * constants.sdr_scale, 0.0, 1.0);
    ref += s * weights[i];
    sdr_linear += pow(s, vec3(2.2)) * weights[i];
    hdr_linear += texelFetch(hdr, p, 0).rgb * weights[i];
  }
  vec3 difference = abs(shown - ref);
  float match = 1.0 - smoothstep(0.012, 0.04, max(max(difference.r, difference.g), difference.b));
  sdr_linear *= constants.paper_white / 80.0;
  vec3 ratio = clamp(hdr_linear / max(sdr_linear, vec3(1e-3)), 0.0, 125.0);
  gain = vec4(mix(vec3(1.0), ratio, match), 1.0);
}
