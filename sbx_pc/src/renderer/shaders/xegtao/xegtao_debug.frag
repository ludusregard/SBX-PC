#version 450
// --ao_debug (passes_ao.cpp, DrawXeGTAODebug): one of XeGTAO's buffers,
// stretched over the frame.
//   1: the AO, as applied (white: no occlusion)
//   2: the view-space normals made from depth, as normal * 0.5 + 0.5
//   3: the denoiser's edges (black: an edge on every side)
//   4: the motion vectors (depth_motion.frag): red right, green down, blue
//      left or up, 1 at 16 pixels a frame

layout(set = 0, binding = 0) uniform sampler2D ao_history;  // rgba16f: .r the visibility
layout(set = 0, binding = 1) uniform usampler2D normals;  // r32ui, 11_11_10
layout(set = 0, binding = 2) uniform sampler2D edges;     // r32f, 2 bits a side
layout(set = 0, binding = 3) uniform sampler2D velocity;  // rg16f, UV a frame

layout(push_constant) uniform Constants {
  vec2 extent;  // the frame's drawn part, in pixels
  int mode;
} constants;

layout(location = 0) out vec4 color_out;

void main() {
  vec2 uv = gl_FragCoord.xy / constants.extent;
  ivec2 size = textureSize(ao_history, 0);
  ivec2 texel = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
  vec3 color = vec3(0.0);
  if (constants.mode == 1) {
    color = vec3(texelFetch(ao_history, texel, 0).r);
  } else if (constants.mode == 2) {
    uint packed = texelFetch(normals, texel, 0).r;
    color = vec3(float(packed & 0x7FFu) / 2047.0, float((packed >> 11) & 0x7FFu) / 2047.0,
                 float((packed >> 22) & 0x3FFu) / 1023.0);
  } else if (constants.mode == 3) {
    color = vec3(texelFetch(edges, texel, 0).r);
  } else if (constants.mode == 4) {
    ivec2 velocity_size = textureSize(velocity, 0);
    ivec2 at = clamp(ivec2(uv * vec2(velocity_size)), ivec2(0), velocity_size - 1);
    vec2 pixels = texelFetch(velocity, at, 0).rg * vec2(velocity_size) / 16.0;
    color = vec3(max(pixels, 0.0), max(-pixels.x, 0.0) + max(-pixels.y, 0.0));
  }
  color_out = vec4(color, 1.0);
}
