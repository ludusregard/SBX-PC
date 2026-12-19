// The game's unlit material: vertex color times an optional texture; course
// models add a second texture, a reflection and fog.
// Defines (variants.txt):
//   COLOR_REG, UV0_REG, UV1_REG  interpolators
//   POSITION_REG, NORMAL_REG  world position and normal (for ENV_CUBE)
//   TX0_UV              color texture tx0
//   TX1_UV              tx1 over tx0 via course_surface.glsl and its defines
//   ENV_CUBE            cubetx0 reflection by MatParam.y, added
//   FOG_REG, FOG_COMPONENT  model.vert's fog factor
//   COURSE_MODEL        course family, not unlit (whose color is all light)
#include "common.glsl"

// passes_state.h's ShaderFamily, read from the SPIR-V.
#ifdef COURSE_MODEL
layout(constant_id = 901) const int SBX_FAMILY = 3;
#else
layout(constant_id = 901) const int SBX_FAMILY = 2;
#endif

layout(location = COLOR_REG) in vec4 v_color;
#ifdef UV0_REG
layout(location = UV0_REG) in vec4 uv0;
#endif
#ifdef UV1_REG
layout(location = UV1_REG) in vec4 uv1;
#endif
#ifdef POSITION_REG
layout(location = POSITION_REG) in vec4 v_position;
#endif
#ifdef NORMAL_REG
layout(location = NORMAL_REG) in vec4 v_normal;
#endif
#ifdef FOG_REG
layout(location = FOG_REG) in vec4 v_fog;
#endif

layout(location = 0) out vec4 out_color;
#ifdef NORMAL_REG
#include "normals_out.glsl"
#endif

#ifdef TX1_UV
#include "course_surface.glsl"
#endif

void main() {
  vec4 color = v_color;
#if defined(TX1_UV)
  color = course_surface(v_color.rgb, v_color.a).color;
#elif defined(TX0_UV)
  vec4 texel = sample_2d(tx0, TX0_UV.xy);
  color.rgb *= texel.rgb;
  color.a *= texel.a * ModTexAlpha.x;
#endif
  color.a = clamp(color.a, 0.0, 1.0);
#ifdef ENV_CUBE
  vec3 normal = normalize(v_normal.xyz);
  vec3 to_eye = normalize(EyePos.xyz - v_position.xyz);
  vec3 reflection = 2.0 * dot(to_eye, normal) * normal - to_eye;
  color.rgb += sample_cube(cubetx0, reflection).rgb * MatParam.y;
#endif
#ifdef FOG_REG
#ifndef FOG_COMPONENT
#define FOG_COMPONENT x
#endif
  color.rgb = apply_fog(color.rgb, v_fog.FOG_COMPONENT);
#endif

  if (!xe_alpha_test_passes(color.a)) discard;
  out_color = xe_color_output(color, 0);
#ifdef NORMAL_REG
  write_normal(v_normal.xyz);
#endif
}
