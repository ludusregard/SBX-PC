#version 450
// Pixel shader D3805F85C206E40A, first found in 00000092.dat at 0x994E0
#extension GL_GOOGLE_include_directive : require
#define XE_PIXEL
#define XE_FLOAT_CONSTANTS 5
#include "xe_interface.glsl"

layout(set = 3, binding = 0) uniform texture2DArray xe_texture0;  // fetch constant 0, unsigned
layout(set = 3, binding = 1) uniform texture2DArray xe_texture1;  // fetch constant 0, signed
layout(set = 3, binding = 2) uniform textureCube xe_texture2;  // fetch constant 6, unsigned
layout(set = 3, binding = 3) uniform textureCube xe_texture3;  // fetch constant 6, signed
layout(set = 3, binding = 4) uniform sampler xe_sampler0;  // fetch constant 0
layout(set = 3, binding = 5) uniform sampler xe_sampler1;  // fetch constant 6

// cubetx0: sampler 6
// tx0: sampler 0
#define EyePos xe_fc[0]  // c4
#define MatParam xe_fc[1]  // c64
#define ModTexAlpha xe_fc[2]  // c67
#define fogColor xe_fc[3]  // c76
const vec4 lit255 = vec4(0.0, 1.0, 1.5, 0.0);

layout(constant_id = 0) const uint XE_INTERPOLATOR_MASK = 0xFFFFu;
layout(constant_id = 1) const int XE_PARAM_GEN_REGISTER = -1;
layout(location = 0) in vec4 xe_in_interpolator_0;
layout(location = 1) in vec4 xe_in_interpolator_1;
layout(location = 2) in vec4 xe_in_interpolator_2;
layout(location = 3) in vec4 xe_in_interpolator_3;
layout(location = 4) in vec4 xe_in_interpolator_4;
layout(location = 5) in vec4 xe_in_interpolator_5;
layout(location = 0) out vec4 xe_out_color_0;

vec4 xe_color0 = vec4(0.0);
bool xe_killed = false;

vec4 xe_input(int n, vec4 interpolator) {
  if (n == XE_PARAM_GEN_REGISTER) return xe_param_gen();
  return ((XE_INTERPOLATOR_MASK >> uint(n)) & 1u) != 0u ? interpolator : vec4(0.0);
}

void xe_shader() {
  precise vec4 r0 = xe_input(0, xe_in_interpolator_0);
  precise vec4 r1 = xe_input(1, xe_in_interpolator_1);
  precise vec4 r2 = xe_input(2, xe_in_interpolator_2);
  precise vec4 r3 = xe_input(3, xe_in_interpolator_3);
  precise vec4 r4 = xe_input(4, xe_in_interpolator_4);
  precise vec4 r5 = xe_input(5, xe_in_interpolator_5);
  bool p = false;
  do {
    r0.yzw = -r0.xyz + EyePos.xyz;
    r1.w = xe_dp3(r1.zxy, r1.zxy);
    { precise float v = xe_dp3(r0.wyz, r0.wyz); precise float s = inversesqrt(abs(r1.w)); r0.x = v; r1.w = s; }
    { precise vec3 v = xe_mul(r1.www, r1.xyz); precise float s = inversesqrt(abs(r0.x)); r1.xyz = v; r0.x = s; }
    r0.xyz = xe_mul(r0.wyz, r0.xxx);
    r5 = mix(lit255.yyyy, -r0.xyzz, equal(lit255.xxxy, vec4(0.0)));
    r1.w = xe_dp3(-r0.xyz, r1.zxy);
    r0.w = xe_dp4(r1.zxyw, r5);
    r0.xyz = xe_mul(-r1.xzy, r0.www) + -r0.yxz;
    r0 = xe_cube(r0.yyxz);
    { precise float v = r0.w; precise float s = 1.0 / abs(r0.z); r1.z = v; r1.x = s; }
    r1.xy = xe_mul(r0.yx, r1.xx) + lit255.zz;
    r3 = xe_tfetch2d(xe_texture0, xe_texture1, xe_sampler0, 0u, r3.xy, vec2(0.0014648438, 0.0014648438), 0.0, true);
    r0.yzw = xe_tfetchcube(xe_texture2, xe_texture3, xe_sampler1, 6u, r1.xyz, vec3(0.0014648438, 0.0014648438, 0.0), 0.0, true).xyz;
    r0.x = xe_max(r2.x, fogColor.w);
    { precise vec3 v = xe_mul(r0.yzw, MatParam.yyy); precise float s = r0.x; r1.xyz = v; r0.x = s; }
    { precise float v = xe_mul(r3.w, ModTexAlpha.x); precise float s = lit255.y; r0.z = v; r0.y = s; }
    { precise float e = clamp(xe_mul(r0.z, r4.w), 0.0, 1.0); xe_color0.w = e; }
    r4.xyz = xe_mul(r3.zyx, r4.zyx) + r1.zyx;
    { precise vec3 v = r4.zxy + -fogColor.xzy; precise float s = xe_min(r0.x, r0.y); r4.yzw = v; r4.x = s; }
    { precise vec3 e = xe_mul(r4.ywz, r4.xxx) + fogColor.xyz; xe_color0.xyz = e; }
    break;
  } while (false);
}

void main() {
  xe_shader();
  if (!xe_alpha_test_passes(xe_color0.a)) discard;
  xe_out_color_0 = xe_color_output(xe_color0, 0);
}
