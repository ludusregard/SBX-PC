#version 450
// --hdr, last: the frame (after the Xbox gamma, display-encoded) to scRGB at
// --hdr_paper_white, brightened where hdr_gain.frag found the 3D view.

layout(set = 0, binding = 0) uniform sampler2D frame;
layout(set = 0, binding = 1) uniform sampler2D gain;

layout(push_constant) uniform Constants {
  float paper_white;  // cd/m^2
  int use_gain;       // this frame has an HDR scene
  float pad0;
  float pad1;
} constants;

layout(location = 0) out vec4 color;

void main() {
  ivec2 position = ivec2(gl_FragCoord.xy);
  vec3 shown = clamp(texelFetch(frame, position, 0).rgb, 0.0, 1.0);
  vec3 linear = pow(shown, vec3(2.2)) * (constants.paper_white / 80.0);
  if (constants.use_gain != 0) {
    linear *= texelFetch(gain, position, 0).rgb;
  }
  color = vec4(linear, 1.0);
}
