#version 450
// --ao (passes_ao.cpp, ApplyXeGTAO): applies the AO to the 3D view, but not
// to the light target's additive light (glow planes, emissive lights, flares):
// color * ao + light * (1 - ao). The pipeline blends src + dst * src alpha,
// so this outputs light * (1 - ao) with ao as alpha.
//   binding 0: the AO history (rgba16f: .r the visibility; xegtao_temporal.comp)
//   binding 1: the light target (rgba16f), or a black texel without one

layout(set = 0, binding = 0) uniform sampler2D ao_history;
#ifdef MULTISAMPLE
layout(set = 0, binding = 1) uniform sampler2DMS light;
#else
layout(set = 0, binding = 1) uniform sampler2D light;
#endif

layout(push_constant) uniform Constants {
  float strength;  // 0: no change; 1: the AO as XeGTAO gives it
} constants;

layout(location = 0) out vec4 color_out;

void main() {
  ivec2 position = ivec2(gl_FragCoord.xy);
  float visibility = texelFetch(ao_history, position, 0).r;
  float ao = mix(1.0, clamp(visibility, 0.0, 1.0), constants.strength);
#ifdef MULTISAMPLE
  int samples = textureSamples(light);
  vec3 added = vec3(0.0);
  for (int i = 0; i < samples; i++) {
    added += texelFetch(light, position, i).rgb;
  }
  added /= float(samples);
#else
  ivec2 size = textureSize(light, 0);
  vec3 added = texelFetch(light, min(position, size - 1), 0).rgb;
#endif
  color_out = vec4(max(added, vec3(0.0)) * (1.0 - ao), ao);
}
