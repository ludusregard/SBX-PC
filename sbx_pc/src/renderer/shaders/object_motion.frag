#version 450
// Object motion (passes_ao.cpp, DrawObjectMotion): the game's velocity pass
// redrawn at the main view's size, its old matrix last drawn frame's instead
// of last tick's. The vertex shader is the game's (model.vert,
// CLIP_POSITION_REG=0 OLD_CLIP_POSITION_REG=1).
// Out (R16G16B16A16F): now minus last frame in UV (as depth_motion.frag), and
// the view distance (clip w).

layout(location = 0) in vec4 clip_position;
layout(location = 1) in vec4 old_clip_position;

layout(location = 0) out vec4 motion_out;

void main() {
  vec2 velocity = vec2(0.0);
  if (clip_position.w > 1e-6 && old_clip_position.w > 1e-6) {
    vec2 now = clip_position.xy / clip_position.w;
    vec2 then = old_clip_position.xy / old_clip_position.w;
    // The game's screen: y up in normalized device coordinates, down in UV.
    velocity = vec2(now.x - then.x, then.y - now.y) * 0.5;
  }
  motion_out = vec4(velocity, clip_position.w, 0.0);
}
