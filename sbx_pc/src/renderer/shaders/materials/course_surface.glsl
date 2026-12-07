// Course surfaces: tx0 with optional tx1 over it, scaled by ModTexAlpha.x/.y.
// Defines (variants.txt):
//   TX0_UV, TX1_UV      texture coordinates
//   DETAIL_ADD          tx1 added over tx0 by its coverage
//   DETAIL_BLEND        tx1 blended over tx0 by its coverage
//   VERTEX_ALPHA        vertex alpha scales tx1's coverage (tx0 alone: alpha)
//   SHADE_BASE          shade multiplies tx0 only
//   SHADE_DETAIL        shade multiplies tx1
//   SHADE_RESULT        shade multiplies the result
//   MODTEX_ALPHA        ModTexAlpha scales alphas instead of colors (also
//                       used by unlit.frag and lit.frag)
// With two textures the alpha is tx0's plus tx1's.

struct Surface {
  vec4 color;
  float detail_alpha;  // tx1's alpha (0 without tx1; scaled with MODTEX_ALPHA)
};

Surface course_surface(vec3 shade, float vertex_alpha) {
  vec4 base = sample_2d(tx0, TX0_UV.xy);
#ifdef MODTEX_ALPHA
  vec3 color = base.rgb;
  base.a *= ModTexAlpha.x;
#else
  vec3 color = base.rgb * ModTexAlpha.x;
#endif
#ifdef SHADE_BASE
  color *= shade;
#endif
#ifdef VERTEX_ALPHA
  float alpha_scale = vertex_alpha;
#else
  float alpha_scale = 1.0;
#endif

#ifdef TX1_UV
  vec4 detail = sample_2d(tx1, TX1_UV.xy);
#ifdef MODTEX_ALPHA
  vec3 detail_color = detail.rgb;
  detail.a *= ModTexAlpha.y;
#else
  vec3 detail_color = detail.rgb * ModTexAlpha.y;
#endif
#ifdef SHADE_DETAIL
  detail_color *= shade;
#endif
  float coverage = detail.a * alpha_scale;
#if defined(DETAIL_ADD)
  color += detail_color * coverage;
#elif defined(DETAIL_BLEND)
  color = mix(color, detail_color, coverage);
#endif
  float alpha = clamp(base.a + detail.a, 0.0, 1.0);
#else
  vec4 detail = vec4(0.0);
  float alpha = clamp(base.a * alpha_scale, 0.0, 1.0);
#endif

#ifdef SHADE_RESULT
  color *= shade;
#endif
  return Surface(vec4(color, alpha), detail.a);
}
