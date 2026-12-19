#version 450
// Depth and motion vectors for the AO and the temporal passes, from a 3D
// view's depth:
//   0: depth (R32G32F): depth as drawn (0..1), view distance (clip w, game units).
//   1: velocity (RGBA16F): .rg now minus last frame, in UV. The camera's
//      motion, or where an object's draw is the surface seen, its own (its
//      reprojection: this frame's matrix inverted, then last frame's; IDs
//      from shaders/object_ids.frag). .b the same point's view distance last
//      frame over this frame's (1 without a last frame), so the temporal
//      passes can tell a disocclusion from a point that moved toward the
//      camera.
//   2: depth (R32F): depth as drawn, for the upscaler (one channel).
// With DLAA's jitter the depth is drawn at the pixel's center moved by it;
// the point is taken back there, so the motion has no jitter in it.
// The two matrices are pushed premultiplied to fit 128 bytes of push constants.
// They're the game's row-vector matrices (camera pass 0) pushed as is, so
// GLSL's column-major matrix * vector matches the game's vector * matrix.

#ifdef MULTISAMPLE
layout(set = 0, binding = 0) uniform sampler2DMS depth_source;
#else
layout(set = 0, binding = 0) uniform sampler2D depth_source;
#endif
// The object IDs (shaders/object_ids.frag): the draw's number (all ones for
// none) and its depth; and the draws' reprojections, by number, pushed as
// the game's row-vector matrices like `reprojection`.
layout(set = 0, binding = 1) uniform usampler2D object_ids;
layout(std430, set = 0, binding = 2) readonly buffer Reprojections {
  mat4 reprojections[];
};

layout(push_constant) uniform Constants {
  mat4 reprojection;        // last frame's view-projection * this frame's inverse
  vec4 inverse_w;           // this frame's inverse view-projection's w row
  vec2 extent;              // the view's drawn part, in pixels
  int has_previous;         // 0: no last frame (velocity 0)
  int has_objects;          // 1: the object IDs were drawn this frame
  vec2 jitter;              // this frame's, in UV (x right, y down)
} constants;

layout(location = 0) out vec2 depth_out;
layout(location = 1) out vec4 velocity_out;
layout(location = 2) out float upscale_depth_out;

void main() {
  ivec2 position = ivec2(gl_FragCoord.xy);
  // Sample 0: a pixel's samples share one depth except at edges.
  float depth = texelFetch(depth_source, position, 0).r;
  vec2 uv = gl_FragCoord.xy / constants.extent - constants.jitter;
  // The game's screen: y up in normalized device coordinates, down in pixels.
  vec4 ndc = vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0);
  // Homogeneous w = 1 / clip w.
  float w = dot(constants.inverse_w, ndc);
  float view_distance = w != 0.0 ? 1.0 / w : 0.0;
  depth_out = vec2(depth, view_distance);
  upscale_depth_out = depth;

  vec2 velocity = vec2(0.0);
  // Last frame's view distance over this frame's: previous.w below (last
  // frame's clip w times this frame's 1 / clip w).
  float distance_ratio = 1.0;
  if (constants.has_previous != 0 && w != 0.0) {
    // Last frame's clip position, times w (cancels below).
    vec4 previous = constants.reprojection * ndc;
    if (previous.w / w > 1e-6) {
      vec2 previous_ndc = previous.xy / previous.w;
      vec2 previous_uv = vec2(previous_ndc.x * 0.5 + 0.5, 0.5 - previous_ndc.y * 0.5);
      velocity = uv - previous_uv;
      distance_ratio = previous.w;
    }
    if (constants.has_objects != 0) {
      // The draw seen here: its view distance within 2% of the view's (the
      // IDs are at the pixel's center, the view's depth at sample 0).
      uvec2 object = texelFetch(object_ids, position, 0).xy;
      if (object.x != 0xFFFFFFFFu) {
        float object_w =
            dot(constants.inverse_w, vec4(ndc.xy, uintBitsToFloat(object.y), 1.0));
        float object_distance = object_w != 0.0 ? 1.0 / object_w : 0.0;
        if (abs(object_distance - view_distance) <= 0.02 * abs(view_distance) + 0.05) {
          // Last frame's clip position over this frame's clip w.
          vec4 previous = reprojections[object.x] * ndc;
          if (previous.w > 1e-6) {
            vec2 previous_ndc = previous.xy / previous.w;
            velocity = uv - vec2(previous_ndc.x * 0.5 + 0.5, 0.5 - previous_ndc.y * 0.5);
            distance_ratio = previous.w;
          }
        }
      }
    }
  }
  velocity_out = vec4(velocity, distance_ratio, 0.0);
}
