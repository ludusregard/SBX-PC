#version 450
// AA input (--anti_aliasing=cmaa2 or fxaa): the view's samples tonemapped
// into 0..1, then averaged. The race view is HDR stored at 8x (resolve
// exponent bias -3, exposure 1/8); untonemapped, edges against bright pixels
// wouldn't blend.
// aa_out.frag and fxaa.frag undo the tonemap.

#ifdef MULTISAMPLE
layout(set = 0, binding = 0) uniform sampler2DMS source;
#else
layout(set = 0, binding = 0) uniform sampler2D source;
#endif

layout(push_constant) uniform Constants {
  float exposure;
} constants;

layout(location = 0) out vec4 color;

vec3 Tonemap(vec3 c) {
  c = max(c, vec3(0.0)) * constants.exposure;
  return c / (1.0 + max(max(c.r, c.g), c.b));
}

void main() {
  ivec2 position = ivec2(gl_FragCoord.xy);
#ifdef MULTISAMPLE
  int samples = textureSamples(source);
  vec3 rgb = vec3(0.0);
  float alpha = 0.0;
  for (int i = 0; i < samples; i++) {
    vec4 c = texelFetch(source, position, i);
    rgb += Tonemap(c.rgb);
    alpha += c.a;
  }
  color = vec4(rgb, alpha) / float(samples);
#else
  vec4 c = texelFetch(source, position, 0);
  color = vec4(Tonemap(c.rgb), c.a);
#endif
}
