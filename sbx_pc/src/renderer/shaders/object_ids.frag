#version 450
// Object motion IDs (passes_ao.cpp, DrawObjectMotion): a 3D view's opaque model
// draws drawn again after the scene, each writing its number (its
// reprojection's index this frame) and its depth. depth_motion.frag reads
// them. R32G32_UINT; the vertex shader is the draw's own.

layout(push_constant) uniform Constants {
  uint number;
} constants;

layout(location = 0) out uvec2 id_out;

void main() {
  id_out = uvec2(constants.number, floatBitsToUint(gl_FragCoord.z));
}
