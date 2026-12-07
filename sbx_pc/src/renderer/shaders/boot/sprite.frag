// The game's 2D shaders compiled at boot.
//   TEXTURE       sample Texture
//   VERTEX_COLOR  multiply by the vertex color
//   ALPHA_CHANNEL texture channel used as alpha with the vertex color (fonts)
#include "common.glsl"
#include "menu_filter.glsl"
#include "font_sdf.glsl"
#include "ui_sdf.glsl"

layout(location = 0) in vec4 uv;
#ifdef VERTEX_COLOR
layout(location = 1) in vec4 v_color;
#endif

layout(location = 0) out vec4 out_color;

void main() {
#if defined(ALPHA_CHANNEL)
  float coverage = sample_2d(Texture, uv.xy).ALPHA_CHANNEL;
  if ((xe_sys.sbx_sprite_mode & 0xFFu) == 2u) {
    coverage = font_sdf_coverage(coverage, Texture_unsigned, Texture_sampler, uv.xy);
  }
  vec4 color = vec4(v_color.rgb, coverage * v_color.a);
#elif defined(TEXTURE)
  vec4 color;
  if ((xe_sys.sbx_sprite_mode & 0xFFu) == 3u) {
    color = ui_sdf_sample(Texture, uv.xy);
  } else {
    color = sample_menu(Texture, uv.xy);
  }
#if defined(VERTEX_COLOR)
  color *= v_color;
#endif
#else
  vec4 color = v_color;
#endif
  if (!xe_alpha_test_passes(color.a)) discard;
  out_color = xe_color_output(color, 0);
}
