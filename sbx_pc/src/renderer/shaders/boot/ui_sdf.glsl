// UI library distance fields (sbx_sprite_mode 3, spread in 1/256 pixels from
// bit 8, glow as font_sdf.glsl): alpha is the edge distance, RGB the color.
// Always bilinear, through the game's sampler as menu_filter.glsl; no alpha
// weighting since the color has no dark fringe. See docs/shaders.md.
vec4 ui_sdf_sample(texture2DArray unsigned_view, texture2DArray signed_view, sampler s,
                   uint fetch_constant, vec2 uv) {
  // Before any branch: takes derivatives.
  float lod = textureQueryLod(sampler2DArray(unsigned_view, s), uv).x;
  int levels = textureQueryLevels(sampler2DArray(unsigned_view, s));
  int level = clamp(int(lod + 0.5), 0, max(levels - 1, 0));
  vec2 size0 = vec2(textureSize(sampler2DArray(unsigned_view, s), 0).xy);
  vec2 size = vec2(textureSize(sampler2DArray(unsigned_view, s), level).xy);
  vec2 per_pixel = fwidth(uv * size0);
  float texels_per_pixel = max(0.5 * (per_pixel.x + per_pixel.y), 1e-4);

  // Texel centers on whole numbers.
  vec2 p = (uv + vec2(kTexelRounding) / xe_texture_size_2d(fetch_constant)) * size - 0.5;
  vec2 base = floor(p);
  vec2 f = p - base;
  float lod_f = float(level);
  vec4 unsigned_sum = vec4(0.0), signed_sum = vec4(0.0);
  for (int i = 0; i < 4; i++) {
    vec2 offset = vec2(float(i & 1), float(i >> 1));
    vec2 w2 = mix(1.0 - f, f, offset);
    float weight = w2.x * w2.y;
    vec3 c = vec3((base + offset + 0.5) / size, 0.0);
    unsigned_sum += textureLod(sampler2DArray(unsigned_view, s), c, lod_f) * weight;
    signed_sum += textureLod(sampler2DArray(signed_view, s), c, lod_f) * weight;
  }
  vec4 texel = xe_texture_result(unsigned_sum, signed_sum, fetch_constant);

  float spread = float(xe_sys.sbx_sprite_mode >> 8u) / 256.0;
  // DDS pixels from the edge, positive inside.
  float edge = (texel.a - 0.5) * 2.0 * spread;
  float coverage = clamp(edge / texels_per_pixel + 0.5, 0.0, 1.0);
  uint glow = xe_sys.sbx_sprite_glow;
  if (glow != 0u) {
    float strength = float(glow & 0xFFu) / 255.0;
    float radius = max(float(glow >> 8u) / 256.0, 1e-3);
    coverage += (1.0 - coverage) * strength * exp(-max(-edge, 0.0) / radius);
  }
  return vec4(texel.rgb, coverage);
}
