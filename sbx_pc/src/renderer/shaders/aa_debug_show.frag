#version 450
// --aa_debug, its second half: the mask (aa_debug.frag) drawn in red over
// the view after the post-processing, blended by how much changed.

layout(set = 0, binding = 0) uniform sampler2D mask;  // linear

layout(push_constant) uniform Constants {
  vec2 texel;  // 1 / the view's drawn size
  float gain;  // the change shown at full red
  // Not an array: HLSL (D3D12) puts each array element on its own 16 bytes.
  float pad0;
  float pad1;
} constants;

layout(location = 0) out vec4 color;

void main() {
  float change = texture(mask, gl_FragCoord.xy * constants.texel).r;
  color = vec4(1.0, 0.05, 0.02, clamp(change * constants.gain, 0.0, 1.0));
}
