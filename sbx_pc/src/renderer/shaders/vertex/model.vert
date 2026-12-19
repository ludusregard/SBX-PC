// Model vertices (cars, the course, the garage and menu models). Each *_REG
// define names the interpolator an attribute goes to; POSITION, NORMAL,
// TANGENT, COLOR and UV0-UV2 name the vertex fetches.
//   NORMAL_REG       world-space normal; NORMALIZE_NORMAL scales it to length 1
//   TANGENT_REG      world-space tangent, length 1, bitangent sign in w
//   OLD_CLIP_POSITION_REG  last frame's position, for the velocity pass
//   STREAM_NORMAL_REG  the mesh's own world-space normal, for the AO normals
//                    target (course.frag). The game leaves a part's normal
//                    stream (type 0x0D, 16 bytes a vertex, right after the
//                    positions) bound to fetch constant 93 for course shaders
//                    without a normal. Read only when fetch 93 is that stream;
//                    else 0.
//   COURSE_LIGHTS_REG  seven interpolators: light 0's shadow map (matPLVPVS),
//                    the two projectors (matTXVPVS), the four light masks
//                    (matPLMVPVS)
//   FOG_REG          linear fog, 1 at the fog start and 0 at fogParamVS.y, in
//                    FOG_COMPONENT (x unless set; w when it shares the normal's)
#include "vertex.glsl"

#if TexOffsetVS_COUNT == 1
#define tex_offset(i) TexOffsetVS
#else
#define tex_offset(i) TexOffsetVS(i)
#endif

void vertex_shader(float vertex_index) {
  vec4 position = fetch_attribute(POSITION, 15u);
  out_position = MATRIX(matWVPVS) * position;
#if defined(WORLD_POSITION_REG) || defined(SHADOW_REG) || defined(COURSE_LIGHTS_REG)
  vec4 world_position = MATRIX(matWorldVS) * position;
#endif
#ifdef WORLD_POSITION_REG
  out_interpolators[WORLD_POSITION_REG].xyz = world_position.xyz;
#endif
#ifdef NORMAL_REG
  vec3 normal = MATRIX3(matWorldVS) * fetch_attribute(NORMAL, 7u).xyz;
#ifdef NORMALIZE_NORMAL
  normal = normalized(normal);
#endif
  out_interpolators[NORMAL_REG].xyz = normal;
#endif
#ifdef STREAM_NORMAL_REG
  {
    const uint kNormalStream = 93u;
    uint p0 = xe_fetch_word(XE_VF_CONSTANT_OF(POSITION) * 2u);
    uint p1 = xe_fetch_word(XE_VF_CONSTANT_OF(POSITION) * 2u + 1u);
    uint n0 = xe_fetch_word(kNormalStream * 2u), n1 = xe_fetch_word(kNormalStream * 2u + 1u);
    // Word 0: address in bits 2-31, type in bits 0-1 (3 = vertex buffer).
    // Word 1: size in words in bits 2-25.
    uint position_words = (p1 >> 2u) & 0xFFFFFFu, normal_words = (n1 >> 2u) & 0xFFFFFFu;
    uint position_stride = XE_VF_STRIDE_OF(POSITION);
    bool belongs = (n0 & 3u) == 3u && (n0 >> 2u) == (p0 >> 2u) + position_words &&
                   position_stride != 0u && normal_words * position_stride == position_words * 4u;
    vec3 stream_normal = vec3(0.0);
    if (belongs) {
      // 16_16_16_16_FLOAT (32), 4 words a vertex.
      stream_normal = xe_vfetch(kNormalStream, 0, 4u, 32u, 0u, 0, kXeVfSwizzleNone, vertex_index, 7u).xyz;
#ifdef matWorldVS
      stream_normal = MATRIX3(matWorldVS) * stream_normal;
#endif
      // Without matWorldVS (course unlit shaders) the mesh is already in world space.
      stream_normal = normalized(stream_normal);
    }
    out_interpolators[STREAM_NORMAL_REG].xyz = stream_normal;
  }
#endif
#ifdef TANGENT_REG
  vec4 tangent = fetch_attribute(TANGENT, 15u);
  out_interpolators[TANGENT_REG] = vec4(normalized(MATRIX3(matWorldVS) * tangent.xyz), tangent.w);
#endif
#ifdef UV0_REG
  out_interpolators[UV0_REG].xy = fetch_attribute(UV0, 3u).xy + tex_offset(0).xy;
#endif
#ifdef UV1_REG
  out_interpolators[UV1_REG].xy = fetch_attribute(UV1, 3u).xy + tex_offset(1).xy;
#endif
#ifdef UV2_REG
  out_interpolators[UV2_REG].xy = fetch_attribute(UV2, 3u).xy + tex_offset(2).xy;
#endif
#ifdef COLOR_REG
  out_interpolators[COLOR_REG] = fetch_attribute(COLOR, 15u) * MatColorVS;
#endif
#ifdef CLIP_POSITION_REG
  out_interpolators[CLIP_POSITION_REG] = out_position;
#endif
#ifdef CLIP_POSITION_REG_2
  out_interpolators[CLIP_POSITION_REG_2] = out_position;
#endif
#ifdef OLD_CLIP_POSITION_REG
  out_interpolators[OLD_CLIP_POSITION_REG] = MATRIX(matOldWVPVS) * position;
#endif
#ifdef SHADOW_REG
  out_interpolators[SHADOW_REG] = MATRIX(matDLVPVS) * world_position;
#endif
#ifdef COURSE_LIGHTS_REG
  out_interpolators[COURSE_LIGHTS_REG] = MATRIX(matPLVPVS) * world_position;
  for (int i = 0; i < 2; i++) {
    out_interpolators[COURSE_LIGHTS_REG + 1 + i] = MATRIX_AT(matTXVPVS, 4 * i) * world_position;
  }
  for (int i = 0; i < 4; i++) {
    out_interpolators[COURSE_LIGHTS_REG + 3 + i] = MATRIX_AT(matPLMVPVS, 4 * i) * world_position;
  }
#endif
#ifdef FOG_REG
#ifndef FOG_COMPONENT
#define FOG_COMPONENT x
#endif
  out_interpolators[FOG_REG].FOG_COMPONENT = fogParamVS.z * (fogParamVS.y - out_position.w);
#endif
}
