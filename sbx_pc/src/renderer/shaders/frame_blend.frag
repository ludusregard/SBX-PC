#version 450
// Frame blending motion blur (--blur_frame_blend): a sliding average of the 3D
// view's rendered frames over the last game tick (1/30 s), kept sharp at the
// center of the screen. Needs --subtick and --max_fps above 30.
// `frames` is a ring; the shutter is the `count` frames ending at `current`.

layout(set = 0, binding = 0) uniform sampler2DArray frames;

layout(push_constant) uniform Constants {
  int current;     // the newest frame's layer
  int count;       // frames in the shutter, newest included (1: none to blend)
  float inner;     // radius (0 center, 1 corners) kept sharp
  float outer;     // radius from where the blur is full
  float strength;  // the full blur's share (0-1)
} constants;

layout(location = 0) out vec4 color;

void main() {
  ivec2 position = ivec2(gl_FragCoord.xy);
  vec4 now = texelFetch(frames, ivec3(position, constants.current), 0);
  vec2 size = vec2(textureSize(frames, 0).xy);
  float aspect = size.x / size.y;
  vec2 offset = (gl_FragCoord.xy / size - 0.5) * vec2(aspect, 1.0);
  float radius = length(offset) / length(vec2(0.5 * aspect, 0.5));
  float amount = smoothstep(constants.inner, max(constants.outer, constants.inner + 1e-3),
                            radius) * constants.strength;
  if (amount <= 0.0 || constants.count <= 1) {
    color = now;
    return;
  }
  int layers = textureSize(frames, 0).z;
  vec3 sum = vec3(0.0);
  for (int i = 0; i < constants.count; i++) {
    int layer = (constants.current - constants.count + 1 + i + layers) % layers;
    sum += texelFetch(frames, ivec3(position, layer), 0).rgb;
  }
  color = vec4(mix(now.rgb, sum / float(constants.count), amount), now.a);
}
