// Simpler course materials: course_surface.glsl shaded by the vertex color.
// Defines (variants.txt), plus course_surface.glsl's:
//   POSITION_REG, NORMAL_REG, UV0_REG, UV1_REG, COLOR_REG  interpolators
//       (world position and normal, UVs, vertex color; no color: white)
//   ENV_CUBE      cubetx0 reflection by MatParam.y, masked by tx1's alpha
//   POINT_LIGHTS  course point lights, diffuse only, added to the shade
//   STREAM_NORMAL_REG  without NORMAL_REG: the mesh normal model.vert passes
//                 through, unread by the game's shader; not used (see the end)
#include "common.glsl"

// passes_state.h's ShaderFamily, read from the SPIR-V.
layout(constant_id = 901) const int SBX_FAMILY = 3;

#ifdef POSITION_REG
layout(location = POSITION_REG) in vec4 v_position;
#endif
#ifdef NORMAL_REG
layout(location = NORMAL_REG) in vec4 v_normal;
#endif
#ifdef UV0_REG
layout(location = UV0_REG) in vec4 uv0;
#endif
#ifdef UV1_REG
layout(location = UV1_REG) in vec4 uv1;
#endif
#ifdef COLOR_REG
layout(location = COLOR_REG) in vec4 v_color;
#endif

layout(location = 0) out vec4 out_color;
#ifdef STREAM_NORMAL_REG
layout(location = STREAM_NORMAL_REG) in vec4 v_stream_normal;
#endif
#if defined(NORMAL_REG) || defined(STREAM_NORMAL_REG)
#include "normals_out.glsl"
#endif

#include "course_surface.glsl"
#include "course_fog.glsl"
#ifdef POINT_LIGHTS
#include "course_lights.glsl"
#endif

#ifdef POINT_LIGHTS
vec3 point_light(vec3 position, vec3 normal) {
  vec3 light = vec3(0.0);
  for (int i = 0; i < kCourseLights; i++) {
    if (!course_light_on(i)) continue;
    LightReach reach = course_light_reach(i, position);
    if (reach.reaches) {
      vec3 diffuse = scale_color(PntLightColor(i).rgb, max(dot(normal, reach.direction), 0.0));
      light += scale_color(diffuse, reach.strength);
    }
  }
  return light;
}
#endif

void main() {
#ifdef COLOR_REG
  vec4 vertex_color = v_color;
#else
  vec4 vertex_color = vec4(1.0);
#endif
  vec3 shade = vertex_color.rgb;
#ifdef POINT_LIGHTS
  shade += point_light(v_position.xyz, normalize(v_normal.xyz));
#endif

  Surface surface = course_surface(shade, vertex_color.a);
  vec4 color = surface.color;
#ifdef ENV_CUBE
  vec3 normal = normalize(v_normal.xyz);
  vec3 to_eye = normalize(EyePos.xyz - v_position.xyz);
  vec3 reflection = 2.0 * dot(to_eye, normal) * normal - to_eye;
  color.rgb += sample_cube(cubetx0, reflection).rgb * MatParam.y * (1.0 - surface.detail_alpha);
#endif
  if (UseProjTex) color.rgb = max(color.rgb, 0.0);

  if (!xe_alpha_test_passes(color.a)) discard;
  course_fog(color);
  out_color = xe_color_output(color, 0);
#ifdef NORMAL_REG
  write_normal(v_normal.xyz);
#elif defined(STREAM_NORMAL_REG)
  // No normal from the stream (the AO takes the depth's): the game's unlit
  // shaders never read these meshes' normals, and some are smooth-shaded
  // boxes (the test course's windowed buildings) whose corner normals make
  // the AO shade whole faces. The distance is still written.
  write_normal(vec3(0.0));
#endif
}
