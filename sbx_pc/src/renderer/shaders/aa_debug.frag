#version 450
// --aa_debug, its first half: how much the anti-aliasing changed each pixel,
// into a mask (red channel), for any method. Before against after (CMAA2,
// FXAA, the upscalers; before possibly another size, and already tonemapped
// for CMAA2 and FXAA, whose input it is), or for MSAA the samples against
// their average. aa_debug_show.frag draws it after the post-processing.

#ifdef MULTISAMPLE
layout(set = 0, binding = 0) uniform sampler2DMS view;
#else
layout(set = 0, binding = 0) uniform sampler2D before;  // linear
layout(set = 0, binding = 1) uniform sampler2D after;
#endif

layout(push_constant) uniform Constants {
  vec2 before_scale;  // after's pixel to before's UV
  float exposure;     // the view's stored values times this ~ the screen's
  int before_toned;   // before is aa_in.frag's output already
  float pad;
} constants;

layout(location = 0) out vec4 mask;

// As aa_in.frag.
vec3 Tone(vec3 c) {
  c = max(c, vec3(0.0)) * constants.exposure;
  return c / (1.0 + max(max(c.r, c.g), c.b));
}

void main() {
  ivec2 position = ivec2(gl_FragCoord.xy);
  float change = 0.0;
#ifdef MULTISAMPLE
  int samples = textureSamples(view);
  vec3 average = vec3(0.0);
  for (int i = 0; i < samples; i++) {
    average += Tone(texelFetch(view, position, i).rgb);
  }
  average /= float(samples);
  for (int i = 0; i < samples; i++) {
    change = max(change, length(Tone(texelFetch(view, position, i).rgb) - average));
  }
#else
  vec3 now = Tone(texelFetch(after, position, 0).rgb);
  vec3 was = texture(before, (vec2(position) + 0.5) * constants.before_scale).rgb;
  if (constants.before_toned == 0) {
    was = Tone(was);
  }
  change = length(now - was);
#endif
  mask = vec4(change, 0.0, 0.0, 1.0);
}
