#version 450
// --display_angle: one display's part of the window, drawn from the planar
// wide frame. Each pixel is a point on the turned display; the ray from the
// eye through it meets the frame's plane (the chosen display's) where the
// frame is sampled. Black where it misses the frame. window.h, AngledLayout.

layout(set = 0, binding = 0) uniform sampler2D frame;

layout(push_constant) uniform Constants {
  vec2 origin;     // the display's inner edge: x, z (the chosen display's pixels)
  vec2 direction;  // outward along it
  float inner;     // the window's x at the inner edge
  float outward;   // +1: x grows outward (right side), -1 (left)
  float eye;       // the eye's distance from the chosen display
  float half_width;  // the frame's plane: half its width
  float height;      // and its height
  float middle;      // the window's y of the displays' middle
  vec2 used;         // the frame's drawn part of the image sampled
} constants;

layout(location = 0) out vec4 color;

void main() {
  float along = (gl_FragCoord.x - constants.inner) * constants.outward;
  vec2 point = constants.origin + constants.direction * along;
  float y = gl_FragCoord.y - constants.middle;
  if (point.y <= constants.eye * 0.01) {
    color = vec4(0.0, 0.0, 0.0, 1.0);
    return;
  }
  vec2 plane = vec2(point.x, y) * (constants.eye / point.y);
  vec2 uv = vec2(0.5 + plane.x / (2.0 * constants.half_width), 0.5 + plane.y / constants.height);
  if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
    color = vec4(0.0, 0.0, 0.0, 1.0);
    return;
  }
  color = vec4(textureLod(frame, uv * constants.used, 0.0).rgb, 1.0);
}
