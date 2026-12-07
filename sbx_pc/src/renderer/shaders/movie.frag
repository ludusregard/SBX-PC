#version 450
// Movie frame: Y plus half-size U and V planes (bilinear, as the movie
// library samples them) to RGB with the library's constants for frames taller
// than 576 lines (BT.709 limited range, 0x8204D6B8).

layout(set = 0, binding = 0) uniform sampler2D y_plane;
layout(set = 0, binding = 1) uniform sampler2D u_plane;
layout(set = 0, binding = 2) uniform sampler2D v_plane;

layout(push_constant) uniform Constants {
  vec2 origin;  // movie rectangle in the target, in pixels
  vec2 size;
} constants;

layout(location = 0) out vec4 color;

void main() {
  vec2 uv = (gl_FragCoord.xy - constants.origin) / constants.size;
  float y = 1.164383 * (texture(y_plane, uv).r - 0.0625);
  float u = texture(u_plane, uv).r - 0.5;
  float v = texture(v_plane, uv).r - 0.5;
  color = vec4(y + 1.792652 * v, y - 0.213238 * u - 0.533004 * v, y + 2.112418 * u, 1.0);
}
