// A ported course's fog (its COURSE.xml; docs/courses.md): the color fades to
// the fog's along the view, then stays that (a hill still hides what's behind
// it) until sbx_fog_hide, past which nothing is drawn and the sky shows.
// No fog: sbx_fog_scale 0 (always, on the game's own courses). The sky takes
// none: it's a draw with no AO (kXeFlagSbxNoAo).
void course_fog(inout vec4 color) {
  if (xe_sys.sbx_fog_scale == 0.0 || (xe_sys.flags & kXeFlagSbxNoAo) != 0u) return;
  float away = 1.0 / gl_FragCoord.w;
  if (away >= xe_sys.sbx_fog_hide) discard;
  float seen = 1.0 - clamp((away - xe_sys.sbx_fog_start) * xe_sys.sbx_fog_scale, 0.0, 1.0);
  color.rgb = mix(xe_sys.sbx_fog_color, color.rgb, seen);
  xe_light_extra *= seen;
}
