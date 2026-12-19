#version 450
// --shader_id_view: the draw ID image over the frame, one color per ID, edges
// darkened so similar colors stay distinguishable.

layout(set = 0, binding = 0) uniform usampler2D ids;  // r32ui, 0xFFFFFFFF: none

layout(push_constant) uniform Constants {
  vec2 extent;     // the frame's drawn part, in pixels
  vec2 id_extent;  // the ID image's drawn part, in its pixels
} constants;

layout(location = 0) out vec4 color_out;

// Must match ShaderIdColor in passes_debug.cpp (overlay legend).
vec3 IdColor(uint id) {
  uint h = id;
  h ^= h >> 16;
  h *= 0x7FEB352Du;
  h ^= h >> 15;
  h *= 0x846CA68Bu;
  h ^= h >> 16;
  return vec3(0.2) + 0.8 * vec3(float(h & 0xFFu), float((h >> 8) & 0xFFu),
                                float((h >> 16) & 0xFFu)) / 255.0;
}

void main() {
  vec2 uv = gl_FragCoord.xy / constants.extent;
  ivec2 last = ivec2(constants.id_extent) - 1;
  ivec2 texel = clamp(ivec2(uv * constants.id_extent), ivec2(0), last);
  uint id = texelFetch(ids, texel, 0).r;
  if (id == 0xFFFFFFFFu) {
    color_out = vec4(0.0);
    return;
  }
  uint right = texelFetch(ids, min(texel + ivec2(1, 0), last), 0).r;
  uint below = texelFetch(ids, min(texel + ivec2(0, 1), last), 0).r;
  vec3 color = IdColor(id);
  if (right != id || below != id) {
    color *= 0.35;
  }
  color_out = vec4(color, 1.0);
}
