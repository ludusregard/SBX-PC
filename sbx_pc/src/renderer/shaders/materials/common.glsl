// Shared texture sampling and lighting for the hand-written material shaders.
// compile_game.py's header defines constants by D3D name (EyePos,
// DLightDir(i)) and textures by sampler name (tx0, cubetx0); a texture name
// expands to its views, sampler and fetch constant.

// --- textures
// Game fetches are offset by 1.5/1024 texel (console rounding).
const float kTexelRounding = 0.0014648438;

#define sample_2d(texture, uv) \
  xe_tfetch2d(texture, uv, vec2(kTexelRounding), 0.0, true)

// Direction to the console cube fetch's face coordinates.
vec3 cube_face_coords(vec3 direction) {
  vec4 cube = xe_cube(direction.zzxy);
  return vec3(cube.yx / abs(cube.z) + 1.5, cube.w);
}
#define sample_cube(texture, direction) \
  xe_tfetchcube(texture, cube_face_coords(direction), vec3(kTexelRounding, kTexelRounding, 0.0), \
                0.0, true)

// --- light-space textures
// Texture y is down.
bool in_light_frustum(vec4 coords, out vec2 uv, out float depth) {
  vec3 p = coords.xyz * (1.0 / coords.w);
  uv = vec2(p.x * 0.5 + 0.5, 1.0 - (p.y * 0.5 + 0.5));
  depth = p.z;
  return abs(p.x) < 1.0 && abs(p.y) < 1.0 && p.z < 1.0 && p.z > 0.0;
}

// Shadow map taps, in texels.
const vec2 kShadowTaps[16] = vec2[](
    vec2(0.460800, -2.403328), vec2(-0.708608, -0.888832), vec2(1.925120, -1.630208),
    vec2(0.791552, -2.091008), vec2(-0.936960, -0.435200), vec2(-1.236992, -1.226752),
    vec2(1.760256, -0.771072), vec2(-0.051200, 0.107520), vec2(-1.241088, 1.167360),
    vec2(-1.899520, -0.004096), vec2(0.662528, 0.181248), vec2(0.700416, 0.279552),
    vec2(0.431104, 0.830464), vec2(-1.482752, 2.145280), vec2(2.423808, 0.549888),
    vec2(0.555008, 1.526784));

// Lit share of the taps, 1 outside the frustum. map_size in texels (the
// game's). `filtered` (SHADOW_FILTER, --shadow_quality 2x or 4x): each tap
// is compared at the 4 texels of the larger map around it and blended
// bilinearly, so its edges don't show the 16 taps' pattern. Call outside
// branches so the texture level is defined.
float shadow_taps(texture2DArray unsigned_view, texture2DArray signed_view, sampler s,
                  uint fetch_constant, vec4 coords, float map_size, bool filtered) {
  vec2 uv;
  float depth;
  bool inside = in_light_frustum(coords, uv, depth);
  float texel = 1.0 / map_size;
  float count = 0.0;
  if (filtered) {
    vec2 size = vec2(textureSize(sampler2DArray(unsigned_view, s), 0).xy);
    for (int k = 0; k < 16; k++) {
      vec2 at = (uv + kShadowTaps[k] * texel) * size - 0.5;
      vec2 f = fract(at);
      vec2 corner = (floor(at) + 0.5) / size;
      float lit[4];
      for (int c = 0; c < 4; c++) {
        vec2 offset = vec2(float(c & 1), float(c >> 1)) / size;
        float stored = xe_tfetch2d(unsigned_view, signed_view, s, fetch_constant,
                                   corner + offset, vec2(0.0), 0.0, true).x;
        lit[c] = stored < depth ? 1.0 : 0.0;
      }
      count += mix(mix(lit[0], lit[1], f.x), mix(lit[2], lit[3], f.x), f.y);
    }
  } else {
    for (int k = 0; k < 16; k++) {
      float stored = xe_tfetch2d(unsigned_view, signed_view, s, fetch_constant,
                                 uv + kShadowTaps[k] * texel, vec2(kTexelRounding), 0.0, true).x;
      if (stored < depth) count += 1.0;
    }
  }
  return inside ? count / 16.0 : 1.0;
}
#define shadow_test(map, coords, map_size) shadow_taps(map, coords, map_size, SHADOW_FILTER)

// --- lighting
// Up to 3 directional lights (count in loop constant 31) and 8 spot-coned
// point lights (loop constant 30).
//   MatAmbientDiffuse  ambient (rgb), diffuse share (w)
//   MatSpecularColor   specular color (rgb)
//   MatParam           specular exponent (x), environment map strength (y)
// Unused constants don't exist in a shader, so uses sit behind feature defines.

struct LightRange {
  int count;
  int first;
  int step;
};

LightRange light_range(uint loop_constant) {
  uint value = xe_loop_constant(loop_constant);
  return LightRange(int(value & 0xFFu), int((value >> 8u) & 0xFFu),
                    bitfieldExtract(int(value), 16, 8));
}

// pow(cosine, shininess) as the console computes it: log2 clamped to the most
// negative float, so shininess 0 gives 1; with a floor of 0, negative
// shininess on cosine 0 gives infinity.
#ifndef SPECULAR_FLOOR
#define SPECULAR_FLOOR 1e-5
#endif
float specular_power(float cosine, float shininess) {
  float log_cosine = max(log2(max(cosine, SPECULAR_FLOOR)), -3.40282347e38);
  return exp2(shininess * log_cosine);
}

// Console multiply: 0 * anything is 0, even infinity (GLSL would give NaN).
float times(float a, float b) { return (a == 0.0 || b == 0.0) ? 0.0 : a * b; }
vec3 scale_color(vec3 color, float factor) {
  if (factor == 0.0) return vec3(0.0);
  return mix(color * factor, vec3(0.0), equal(color, vec3(0.0)));
}
vec3 times(vec3 a, vec3 b) {
  return vec3(times(a.x, b.x), times(a.y, b.y), times(a.z, b.z));
}

// --- fog
// Linear fog: model.vert's FOG_REG factor, clamped to fogColor.w (minimum
// surface visibility) .. 1.
#ifdef fogColor
vec3 apply_fog(vec3 color, float fog) {
  return mix(fogColor.rgb, color, min(max(fog, fogColor.w), 1.0));
}
#endif
