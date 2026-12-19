#version 450
// AMD FidelityFX CAS (--cas_sharpness), sharpen only, on the 3D view after the
// tone mapping (passes_post.cpp, ApplyFinalPasses), so the HUD isn't sharpened.
// `source` is a copy of the frame's 3D view; the result goes back where it
// came from (origin), alpha kept. The CAS headers are AMD's (cas/, MIT).

layout(set = 0, binding = 0) uniform sampler2D source;

layout(push_constant) uniform Constants {
  ivec2 origin;  // the copied rectangle's top-left in the frame
  float peak;    // CasSetup's const1.x: -1 / lerp(8, 5, sharpness)
  float input_scale, output_scale;  // the source's values to the game's, and back
} constants;

layout(location = 0) out vec4 color;

#define A_GPU 1
#define A_GLSL 1
#include "cas/ffx_a.h"

AF3 CasLoad(ASU2 p) {
  return texelFetch(source, clamp(p, ivec2(0), textureSize(source, 0) - 1), 0).rgb *
         constants.input_scale;
}
void CasInput(inout AF1 r, inout AF1 g, inout AF1 b) {}

#include "cas/ffx_cas.h"

void main() {
  const ivec2 position = ivec2(gl_FragCoord.xy) - constants.origin;
  const AU4 const0 = AU4(0u);
  const AU4 const1 = AU4(floatBitsToUint(constants.peak), 0u, 0u, 0u);
  AF1 r, g, b;
  CasFilter(r, g, b, AU2(position), const0, const1, true);
  color = vec4(vec3(r, g, b) * constants.output_scale, texelFetch(source, position, 0).a);
}
