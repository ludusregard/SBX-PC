// What SBX's CORTAO passes share (--ao_method=cortao, passes_ao.cpp ApplyXeGTAO): they
// run on XeGTAO's inputs, so its view depth, normals, history and apply stay
// as they are.
//   - Depth: XeGTAO's view depth MIP 0 (view z), handed to CORTAO's prepass
//     as 1 / z with depthScale 1 and depthOffset 0, so its "linearization"
//     gives z back. Far (no distance) is CORTAO's sky (0).
//   - Normals: XeGTAO's (11_11_10 UNORM of n * 0.5 + 0.5, x right, y up, z
//     into the screen), z flipped to CORTAO's view space (z toward the eye).
//   - The AO term out as XeGTAO's: r32ui, the visibility times 255.

#define CORTAO_GLSL 1
#define CORTAO_PERSPECTIVE_PROJECTION 1
#define CORTAO_16_BIT 0  // no 16-bit types: the D3D12 path runs on feature level 11.0 GPUs

const float kSbxCortaoFar = 1.0e5;

vec3 sbx_cortao_unpack_normal(uint packed) {
  vec3 n = vec3(float(packed & 0x7FFu) / 2047.0, float((packed >> 11) & 0x7FFu) / 2047.0,
                float((packed >> 22) & 0x3FFu) / 1023.0) * 2.0 - 1.0;
  n.z = -n.z;
  float length_squared = dot(n, n);
  return length_squared > 1e-8 ? n * inversesqrt(length_squared) : vec3(0.0, 0.0, 1.0);
}

// Integer textures are only read with texelFetch: D3D12 below Shader Model 6.7
// can't sample them (CORTAO's README, "Shader Model 6.7 workarounds").

// textureLod with a point sampler, clamped, nearest MIP; outside reads 0
// (the sample's border sampler). `mips`: the texture's MIP count.
uint sbx_cortao_point_lod(utexture2D t, vec2 uv, float lod, int mips) {
  if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
    return 0u;
  }
  int mip = clamp(int(floor(lod + 0.5)), 0, mips - 1);
  ivec2 size = textureSize(t, mip);
  return texelFetch(t, clamp(ivec2(floor(uv * vec2(size))), ivec2(0), size - 1), mip).r;
}

// textureGatherOffset on MIP 0, clamped: (0,1), (1,1), (1,0), (0,0) of the
// 2x2 block under uv, moved by offset.
uvec4 sbx_cortao_gather(utexture2D t, vec2 uv, ivec2 offset) {
  ivec2 size = textureSize(t, 0);
  ivec2 base = ivec2(floor(uv * vec2(size) - 0.5)) + offset;
  ivec2 last = size - 1;
  return uvec4(texelFetch(t, clamp(base + ivec2(0, 1), ivec2(0), last), 0).r,
               texelFetch(t, clamp(base + ivec2(1, 1), ivec2(0), last), 0).r,
               texelFetch(t, clamp(base + ivec2(1, 0), ivec2(0), last), 0).r,
               texelFetch(t, clamp(base, ivec2(0), last), 0).r);
}

uint sbx_cortao_pack_visibility(float visibility) {
  return uint(clamp(visibility, 0.0, 1.0) * 255.0 + 0.5);
}
