#version 450
// Resolve: samples averaged, scaled by the exponent bias, red/blue swapped
// per RB_COPY_DEST_INFO's copy_dest_swap.

#ifdef MULTISAMPLE
layout(set = 0, binding = 0) uniform sampler2DMS source;
#else
layout(set = 0, binding = 0) uniform sampler2D source;
#endif

layout(push_constant) uniform Constants {
  ivec2 offset;  // source minus destination
  int samples;   // 1: sample 0 only
  float scale;
  int swap_red_blue;
} constants;

layout(location = 0) out vec4 color;

void main() {
  ivec2 position = ivec2(gl_FragCoord.xy) + constants.offset;
#ifdef MULTISAMPLE
  vec4 sum = vec4(0.0);
  for (int i = 0; i < constants.samples; i++) {
    sum += texelFetch(source, position, i);
  }
  color = sum / float(constants.samples) * constants.scale;
#else
  color = texelFetch(source, position, 0) * constants.scale;
#endif
  if (constants.swap_red_blue != 0) {
    color = color.bgra;
  }
}
