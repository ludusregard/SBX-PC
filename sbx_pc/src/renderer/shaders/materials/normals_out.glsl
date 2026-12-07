// Normals target for --ao (location 1, xe_out_normal), R32G32_UINT:
//   .x smooth world normal * 0.5 + 0.5, packed 11_11_10 as XeGTAO does
//   .y clip w as float bits, or the sign bit alone for no AO
// xe_color_output writes .x 0; materials with a normal overwrite it. Dropped
// where the pipeline has no second target.

uint pack_normal(vec3 unit) {
  unit = clamp(unit * 0.5 + 0.5, 0.0, 1.0);
  return uint(unit.x * 2047.0 + 0.5) | (uint(unit.y * 2047.0 + 0.5) << 11) |
         (uint(unit.z * 1023.0 + 0.5) << 22);
}

void write_normal(vec3 world_normal) {
  float length_squared = dot(world_normal, world_normal);
  xe_out_normal = uvec2(length_squared > 1e-12
                            ? pack_normal(world_normal * inversesqrt(length_squared))
                            : 0u,
                        xe_normal_distance());
}
