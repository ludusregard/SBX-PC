#version 450
// --hdr: the F3/F4 overlay, drawn by ImGui into an 8-bit layer (its colors
// premultiplied by the coverage), over the scRGB frame at the paper white.
// Blended one, one minus the layer's alpha.

layout(set = 0, binding = 0) uniform sampler2D layer;

layout(push_constant) uniform Constants {
  float paper_white;  // cd/m^2
} constants;

layout(location = 0) out vec4 color;

void main() {
  vec4 drawn = texelFetch(layer, ivec2(gl_FragCoord.xy), 0);
  vec3 straight = drawn.a > 0.0 ? clamp(drawn.rgb / drawn.a, 0.0, 1.0) : vec3(0.0);
  color = vec4(pow(straight, vec3(2.2)) * (constants.paper_white / 80.0) * drawn.a, drawn.a);
}
