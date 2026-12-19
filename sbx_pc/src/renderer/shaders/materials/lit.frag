// The game's lit material (car parts and most models): ambient, diffuse and
// specular from directional and point lights, color textures and an
// optional environment map. Defines (variants.txt): docs/shaders.md.
#include "common.glsl"

// --shadow_quality 2x or 4x: the shadow map's taps filtered (common.glsl,
// shadow_taps; shader_ports.cpp, kSpecShadowFilter).
layout(constant_id = 13) const bool SHADOW_FILTER = false;

// passes_state.h's ShaderFamily, read from the SPIR-V. 4 is glass, which the AO
// looks through: only windows and light covers have a third UV (UV2_REG,
// stream type 0x10).
#if defined(COURSE_MODEL)
// Course models' third UV is a normal map's.
layout(constant_id = 901) const int SBX_FAMILY = 3;
#elif defined(UV2_REG)
layout(constant_id = 901) const int SBX_FAMILY = 4;
#elif defined(SBX_GLASS_WHEN_BLENDED)
// 5: glass for the AO in blended draws only (the garage's translucent layer
// over the car shares its shader with solid parts).
layout(constant_id = 901) const int SBX_FAMILY = 5;
#else
layout(constant_id = 901) const int SBX_FAMILY = 1;
#endif

layout(location = POSITION_REG) in vec4 v_position;
layout(location = NORMAL_REG) in vec4 v_normal;
layout(location = COLOR_REG) in vec4 v_color;
#ifdef UV0_REG
layout(location = UV0_REG) in vec4 uv0;
#endif
#ifdef UV1_REG
layout(location = UV1_REG) in vec4 uv1;
#endif
#ifdef UV2_REG
layout(location = UV2_REG) in vec4 uv2;
#endif
#ifdef TANGENT_REG
layout(location = TANGENT_REG) in vec4 v_tangent;
#endif
#ifdef SHADOW_REG
layout(location = SHADOW_REG) in vec4 v_shadow;
#endif
#if defined(FOG_REG) && FOG_REG == NORMAL_REG
#define v_fog v_normal
#elif defined(FOG_REG)
layout(location = FOG_REG) in vec4 v_fog;
#endif

layout(location = 0) out vec4 out_color;
#include "normals_out.glsl"

vec3 surface_normal() {
#ifdef BTX0_UV
  vec3 bump = sample_2d(btx0, BTX0_UV.xy).xyz * 2.0 - 1.0;
  vec3 bitangent = cross(v_tangent.xyz, v_normal.xyz) * v_tangent.w;
  return normalize(bump.x * v_tangent.xyz + bump.y * bitangent + bump.z * v_normal.xyz);
#elif defined(NORMALIZE_NORMAL)
  return normalize(v_normal.xyz);
#else
  return v_normal.xyz;
#endif
}

#ifdef ModTexAlpha
#define TEXTURE_ALPHA_SCALE ModTexAlpha
#else
#define TEXTURE_ALPHA_SCALE vec4(1.0)
#endif

// Unlit surface color and opacity.
vec4 surface_color() {
#if defined(TX0_UV) && defined(TX1_UV) && defined(TX1_OVER)
  vec4 base = sample_2d(tx0, TX0_UV.xy), detail = sample_2d(tx1, TX1_UV.xy);
  float base_alpha = max(base.a, v_color.a);
  float alpha = base_alpha + detail.a - base_alpha * detail.a;
  vec3 color = detail.rgb * detail.a + base.rgb * base_alpha * (1.0 - detail.a);
  return vec4(alpha > 0.001 ? color / alpha : vec3(0.0), alpha);
#elif defined(TX0_UV) && defined(TX1_UV)
  vec4 base = sample_2d(tx0, TX0_UV.xy), detail = sample_2d(tx1, TX1_UV.xy);
  float base_alpha = base.a * TEXTURE_ALPHA_SCALE.x, detail_alpha = detail.a * TEXTURE_ALPHA_SCALE.y;
  return vec4(mix(base.rgb, detail.rgb, detail_alpha),
              1.0 - (1.0 - base_alpha) * (1.0 - detail_alpha));
#elif defined(TX0_UV) && defined(BASE_COLOR)
  vec4 texel = sample_2d(tx0, TX0_UV.xy);
  float alpha = texel.a * TEXTURE_ALPHA_SCALE.x;
#if defined(BASE_ALPHA) && defined(BASE_COLOR_OVER)
  return vec4(mix(texel.rgb, BaseColor.rgb, alpha), BaseColor.a);
#elif defined(BASE_ALPHA)
  return vec4(mix(BaseColor.rgb, texel.rgb, alpha), BaseColor.a);
#else
  return vec4(mix(BaseColor.rgb, texel.rgb, alpha), 1.0 - (1.0 - BaseColor.a) * (1.0 - alpha));
#endif
#elif defined(TX0_UV)
  vec4 texel = sample_2d(tx0, TX0_UV.xy);
  return vec4(texel.rgb, texel.a * TEXTURE_ALPHA_SCALE.x);
#elif defined(TX1_UV)
  vec4 texel = sample_2d(tx1, TX1_UV.xy);
  return vec4(texel.rgb, texel.a * TEXTURE_ALPHA_SCALE.y);
#elif defined(TX2_UV)
  vec4 texel = sample_2d(tx2, TX2_UV.xy);
  return vec4(texel.rgb, texel.a * TEXTURE_ALPHA_SCALE.z);
#else
  return vec4(1.0);
#endif
}

#ifdef SPECULAR
float highlight_facing(vec3 normal, vec3 direction) {
#ifdef BACKLIT_HIGHLIGHT
  return 1.0 - min(dot(normal, direction), 0.0);
#else
  return 1.0;
#endif
}

float highlight_cosine(vec3 reflection, vec3 direction) {
#ifdef TWO_SIDED
  return abs(dot(reflection, direction));
#else
  return dot(reflection, direction);
#endif
}

float fresnel(vec3 normal, vec3 to_eye) {
#ifdef FRESNEL
  float facing = 1.0 - max(dot(to_eye, normal), 0.0);
  float square = facing * facing;
  return square * square * facing * 0.8 + 0.2;  // facing^5
#else
  return 1.0;
#endif
}

float reflection_mask() {
#ifdef REFLECTION_MASK
  return sample_2d(refmasktx0, REFLECTION_MASK.xy).a;
#else
  return 0.0;
#endif
}

vec3 specular_color() {
#ifdef SPTX0_UV
  vec3 color = MatSpecularColor.rgb * sample_2d(sptx0, SPTX0_UV.xy).rgb;
#else
  vec3 color = MatSpecularColor.rgb;
#endif
#ifdef REFLECTION_MASK
  color = mix(color, vec3(0.1), reflection_mask());
#endif
#ifdef SPECULAR_ALPHA
  color *= sample_2d(tx0, TX0_UV.xy).a;
#endif
  return color;
}
#endif

float light_facing(float cosine) {
#ifdef TWO_SIDED
  return abs(cosine);
#else
  return max(cosine, 0.0);
#endif
}

struct Light {
  vec3 diffuse;
  vec3 specular;
};

// shadow: directional light 0's share let through.
Light gather_light(vec3 position, vec3 normal, vec3 reflection, float shadow, float view_factor) {
  Light light = Light(vec3(0.0), vec3(0.0));
#ifdef SPECULAR
  vec3 material_specular = specular_color() * view_factor;
#endif

#ifdef FIXED_LIGHTS
#ifndef DIRECTIONAL_COUNT
#define DIRECTIONAL_COUNT 3
#endif
#ifndef POINT_COUNT
#define POINT_COUNT 4
#endif
  LightRange directional = LightRange(DIRECTIONAL_COUNT, 0, 1);
  LightRange points = LightRange(POINT_COUNT, 0, 1);
#else
  LightRange directional = light_range(31u);
#ifndef POINT_LIGHT_LOOP
#define POINT_LIGHT_LOOP 30u
#endif
  LightRange points = light_range(POINT_LIGHT_LOOP);
#endif

#ifdef DLightDir
  for (int n = 0, i = directional.first; n < directional.count; n++, i += directional.step) {
    vec3 direction = DLightDir(i).xyz;  // toward the light
    float reach = i == 0 ? shadow : 1.0;
    vec3 diffuse = DLightColor(i).rgb * MatAmbientDiffuse.w * light_facing(dot(normal, direction));
    light.diffuse += scale_color(diffuse, reach);
#ifdef SPECULAR
    vec3 highlight = scale_color(DLightSpecularColor(i).rgb * material_specular,
                                 specular_power(highlight_cosine(reflection, direction), MatParam.x));
    highlight = scale_color(highlight, highlight_facing(normal, direction));
    light.specular += scale_color(highlight, reach);
#endif
  }
#endif

#ifdef PntLightPos
  for (int n = 0, i = points.first; n < points.count; n++, i += points.step) {
    vec3 to_light = PntLightPos(i).xyz - position;
    float distance2 = dot(to_light, to_light);
    vec3 direction = to_light * inversesqrt(distance2);
    vec3 falloff = PntLightAtten(i).xyz;
    float attenuation = 1.0 / (falloff.x * distance2 + falloff.y * sqrt(distance2) + falloff.z);
    vec4 cone = SpotLightCone(i);
    float cosine = dot(direction, SpotLightDir(i).xyz);
    float spot = cosine > cone.x ? 1.0 : (cosine - cone.y) * cone.z;
    if (spot > 0.0) {
      float strength = spot * attenuation;
      vec3 diffuse = scale_color(PntLightColor(i).rgb * MatAmbientDiffuse.w,
                                 light_facing(dot(normal, direction)));
      light.diffuse += scale_color(diffuse, strength);
#ifdef SPECULAR
      vec3 highlight = scale_color(PntLightSpecularColor(i).rgb * material_specular,
                                   specular_power(highlight_cosine(reflection, direction), MatParam.x));
      highlight = scale_color(highlight, highlight_facing(normal, direction));
      light.specular += scale_color(highlight, strength);
#endif
    }
  }
#endif
  return light;
}

#if defined(DETAIL_ADD) || defined(DETAIL_BLEND)
#include "course_surface.glsl"
#endif

#ifdef ENV_SPHERE
vec3 sphere_reflection(vec3 reflection) {
  vec3 view = reflection.x * matView(0).xyz + reflection.y * matView(1).xyz +
              reflection.z * matView(2).xyz;
#ifdef SPHERE_NORMALIZE
  view = normalize(view);
#endif
  vec3 r = vec3(-view.xy, 1.0 - view.z);
  vec2 uv = r.xy / (2.0 * length(r)) + 0.5;
  return sample_2d(spheretx0, uv).rgb;
}
#endif

void main() {
  vec3 position = v_position.xyz;
  vec3 normal = surface_normal();
  vec3 reflection = vec3(0.0);
  float view_factor = 1.0;
#ifdef SPECULAR
  vec3 to_eye = normalize(EyePos.xyz - position);
  reflection = 2.0 * dot(to_eye, normal) * normal - to_eye;
  view_factor = fresnel(normal, to_eye);
#endif
  float shadow = 1.0;
#ifdef SHADOW_REG
  if (UseProjTex) shadow = shadow_test(dlshd00, v_shadow, shadowMapSize.x);
#endif
  Light light = gather_light(position, normal, reflection, shadow, view_factor);

#if defined(DETAIL_ADD) || defined(DETAIL_BLEND)
  vec3 shade = times(AmbientColor.rgb + MatAmbientDiffuse.rgb + light.diffuse, v_color.rgb);
  vec4 color = course_surface(shade, v_color.a).color;
  color.rgb += light.specular;
#else
  vec4 surface = surface_color();

  vec3 lighting = AmbientColor.rgb + MatAmbientDiffuse.rgb + light.diffuse;
  vec4 color;
  // times(): falloff can be infinite; the console gives 0 * inf = 0.
  color.rgb = times(times(surface.rgb, v_color.rgb), lighting) + light.specular;
#ifdef TX1_OVER
  color.a = surface.a;  // the vertex alpha is in it
#else
  color.a = surface.a * v_color.a;
#endif
#endif
#ifdef ALPHA_SATURATE
  color.a = clamp(color.a, 0.0, 1.0);
#endif
  // The environment's reflection goes to the light target too (xe_light_extra),
  // so the AO doesn't darken it (mirror pods, paint): it's light reflected,
  // not ambient.
  vec3 reflected = vec3(0.0);
#ifdef ENV_CUBE
  reflected += sample_cube(cubetx0, reflection).rgb * MatParam.y;
#endif
#ifdef ENV_SPHERE
  float strength = MatParam.y;
#ifdef REFLECTION_MASK
  strength = mix(strength, 0.7, reflection_mask());
#endif
#ifdef SPECULAR_ALPHA
  strength *= sample_2d(tx0, TX0_UV.xy).a;
#endif
  reflected += sphere_reflection(reflection) * strength * view_factor;
#endif
  color.rgb += reflected;
#ifdef PROJTEX_CLAMP
  if (UseProjTex) color.rgb = max(color.rgb, 0.0);
#endif
#ifdef FOG_REG
#ifndef FOG_COMPONENT
#define FOG_COMPONENT x
#endif
  color.rgb = apply_fog(color.rgb, v_fog.FOG_COMPONENT);
#endif

  xe_light_extra = min(max(reflected, 0.0), max(color.rgb, 0.0));
  if (!xe_alpha_test_passes(color.a)) discard;
  out_color = xe_color_output(color, 0);
  write_normal(v_normal.xyz);  // geometry normal, not the normal map's
}
