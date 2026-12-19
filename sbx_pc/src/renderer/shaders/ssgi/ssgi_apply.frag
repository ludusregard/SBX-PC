#version 450
// --ssgi (passes_ao.cpp, ApplySsgi): the bounce added to the 3D view after the
// AO, colored by the surface (its own light's hue stands in for its albedo,
// which the game doesn't keep). The pipeline adds (one + one).
// --ao_debug=5 (DrawXeGTAODebug): what it adds, drawn over the frame: its
// color, as bright as its share of the pixel's own light (full at twice).
//   binding 0: the bounce's history (rgba16f, half size; linear sampler)
//   binding 1: the view's light before the AO (rgba16f)

layout(set = 0, binding = 0) uniform sampler2D bounce;
layout(set = 0, binding = 1) uniform sampler2D radiance;

layout(push_constant) uniform Constants {
  vec2 pixel_size;  // 1 / the view's (or with debug, the frame's) size
  float strength;
  int debug;
} constants;

layout(location = 0) out vec4 color_out;

float Luma(vec3 c) {
  return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

void main() {
  vec2 uv = gl_FragCoord.xy * constants.pixel_size;
  vec3 light = max(texture(bounce, uv).rgb, vec3(0.0));
  vec3 own = constants.debug != 0 ? texture(radiance, uv).rgb
                                  : texelFetch(radiance, ivec2(gl_FragCoord.xy), 0).rgb;
  own = max(own, vec3(0.0));
  float brightest = max(max(own.r, own.g), own.b);
  vec3 hue = brightest > 1e-4 ? own / brightest : vec3(1.0);
  vec3 albedo = 0.45 * mix(vec3(1.0), hue, 0.6);
  vec3 added = light * albedo * constants.strength;
  if (constants.debug != 0) {
    float share = Luma(added) / max(Luma(own), 1e-4);
    float top = max(max(added.r, added.g), added.b);
    vec3 tint = top > 1e-6 ? added / top : vec3(0.0);
    color_out = vec4(tint * clamp(share * 0.5, 0.0, 1.0), 1.0);
    return;
  }
  color_out = vec4(added, 0.0);
}
