// SDF font sheets: sbx_sprite_mode 2, spread in 1/256 sheet pixels from bit 8.
// The edge is blended over one screen pixel. Glow (sheet 22655, from 22654's
// field): sbx_sprite_glow's strength at the edge, 1/e per radius outward,
// fitted to the disc's 22655. See docs/game_data.md.

// Bilinear distance sample to pixel coverage.
float font_sdf_coverage(float distance, texture2DArray view, sampler s, vec2 uv) {
  float spread = float(xe_sys.sbx_sprite_mode >> 8u) / 256.0;
  vec2 texels = uv * vec2(textureSize(sampler2DArray(view, s), 0).xy);
  vec2 per_pixel = fwidth(texels);
  float texels_per_pixel = max(0.5 * (per_pixel.x + per_pixel.y), 1e-4);
  // Sheet pixels from the edge, positive inside.
  float edge = (distance - 0.5) * 2.0 * spread;
  float coverage = clamp(edge / texels_per_pixel + 0.5, 0.0, 1.0);
  uint glow = xe_sys.sbx_sprite_glow;
  if (glow != 0u) {
    float strength = float(glow & 0xFFu) / 255.0;
    float radius = max(float(glow >> 8u) / 256.0, 1e-3);
    coverage += (1.0 - coverage) * strength * exp(-max(-edge, 0.0) / radius);
  }
  return coverage;
}
