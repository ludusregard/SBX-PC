// How a draw's registers map to the host's depth test, viewport, polygon
// offset and color writes (gpu_defs.h).

#include "renderer/gpu_defs.h"

#include <cmath>

namespace renderer::guest_gpu {

namespace {

// value clamped to [low, high]; NaN gives low.
float ClampFloat(float value, float low, float high) {
  const float above_low = std::isgreater(value, low) ? value : low;
  return std::isless(above_low, high) ? above_low : high;
}

}  // namespace

DepthControl NormalizedDepthControl(const RegisterFile& regs) {
  const EdramMode mode = regs.Get<ModeControl>().edram_mode;
  if (mode != EdramMode::kColorDepth && mode != EdramMode::kDepthOnly) {
    DepthControl off;
    off.value = 0;
    return off;
  }
  DepthControl depth = regs.Get<DepthControl>();
  if (depth.z_enable && !depth.z_write_enable && depth.zfunc == CompareFunction::kAlways) {
    depth.z_enable = 0;
  }
  return depth;
}

void PreferredFacePolygonOffset(const RegisterFile& regs, bool primitive_polygonal, float& scale,
                                float& offset) {
  float slope = 0.0f, constant = 0.0f;
  const ScanModeControl mode = regs.Get<ScanModeControl>();
  if (primitive_polygonal) {
    if (mode.poly_offset_front_enable && !mode.cull_front) {
      slope = regs.GetFloat(reg::kPolygonOffsetFrontScale);
      constant = regs.GetFloat(reg::kPolygonOffsetFrontOffset);
    }
    // The back faces' offset only when the front gives none.
    if (mode.poly_offset_back_enable && !mode.cull_back && !slope && !constant) {
      slope = regs.GetFloat(reg::kPolygonOffsetBackScale);
      constant = regs.GetFloat(reg::kPolygonOffsetBackOffset);
    }
  } else if (mode.poly_offset_para_enable) {
    // Points and lines take the front offset, switched by its own bit.
    slope = regs.GetFloat(reg::kPolygonOffsetFrontScale);
    constant = regs.GetFloat(reg::kPolygonOffsetFrontOffset);
  }
  scale = slope;
  offset = constant;
}

HostViewport GetHostViewport(const RegisterFile& regs, bool half_pixel_offset) {
  const ClipControl clip = regs.Get<ClipControl>();
  const ViewportTransformControl vte = regs.Get<ViewportTransformControl>();
  const ScanModeControl mode = regs.Get<ScanModeControl>();

  // A viewport term that's off is scale 1, offset 0.
  const float scale_xy[2] = {
      vte.vport_x_scale_ena ? regs.GetFloat(reg::kViewportXScale) : 1.0f,
      vte.vport_y_scale_ena ? regs.GetFloat(reg::kViewportYScale) : 1.0f,
  };
  const float scale_z = vte.vport_z_scale_ena ? regs.GetFloat(reg::kViewportZScale) : 1.0f;
  const float offset_base_xy[2] = {
      vte.vport_x_offset_ena ? regs.GetFloat(reg::kViewportXOffset) : 0.0f,
      vte.vport_y_offset_ena ? regs.GetFloat(reg::kViewportYOffset) : 0.0f,
  };
  const float offset_z = vte.vport_z_offset_ena ? regs.GetFloat(reg::kViewportZOffset) : 0.0f;
  // The window offset and Direct3D 9's half-pixel offset, in whole and half
  // pixels.
  float offset_add_xy[2] = {};
  if (mode.vtx_window_offset_enable) {
    const WindowOffset window = regs.Get<WindowOffset>();
    offset_add_xy[0] += float(window.window_x_offset);
    offset_add_xy[1] += float(window.window_y_offset);
  }
  if (half_pixel_offset && regs.Get<VertexControl>().pix_center == PixelCenter::kD3DZero) {
    offset_add_xy[0] += 0.5f;
    offset_add_xy[1] += 0.5f;
  }

  HostViewport viewport;
  if (clip.clip_disable) {
    // Positions in pixels, not clipped: the largest target as the viewport,
    // the guest's viewport and offsets applied in the shader.
    for (uint32_t i = 0; i < 2; i++) {
      viewport.xy_offset[i] = 0;
      viewport.xy_extent[i] = kMaxTargetSide;
      const float side = float(kMaxTargetSide);
      const float pixels_to_ndc = 2.0f / side;
      viewport.ndc_scale[i] = scale_xy[i] * pixels_to_ndc;
      viewport.ndc_offset[i] = (offset_base_xy[i] - side * 0.5f + offset_add_xy[i]) * pixels_to_ndc;
    }
    viewport.z_min = 0.0f;
    viewport.z_max = 1.0f;
    viewport.ndc_scale[2] = scale_z;
    viewport.ndc_offset[2] = offset_z;
    return viewport;
  }

  // Clipped: the viewport's whole pixels, cropped to the target's possible
  // area, as the host viewport; the shader moves the position by what was
  // cut off or rounded away.
  for (uint32_t i = 0; i < 2; i++) {
    const float offset = offset_base_xy[i] + offset_add_xy[i];
    const float scale = scale_xy[i];
    const float half_extent = std::abs(scale_xy[i]);
    const float side = float(kMaxTargetSide);
    const uint32_t start = uint32_t(ClampFloat(offset - half_extent, 0.0f, side));
    const uint32_t end = uint32_t(ClampFloat(offset + half_extent, 0.0f, side));
    const uint32_t extent = end - start;
    viewport.xy_offset[i] = start;
    viewport.xy_extent[i] = extent;
    if (extent) {
      const float extent_float = float(extent);
      viewport.ndc_scale[i] = scale * 2.0f / extent_float;
      viewport.ndc_offset[i] =
          (float(offset) - (float(start) + extent_float * 0.5f)) * 2.0f / extent_float;
    } else {
      viewport.ndc_scale[i] = 1.0f;
      viewport.ndc_offset[i] = 0.0f;
    }
  }
  // Z: Direct3D's 0...W clip space as it is; -W...W moved into 0...W by the
  // shader (half, plus half), with the depth range moved to match.
  float depth_offset, depth_scale;
  if (clip.dx_clip_space_def) {
    depth_offset = offset_z;
    depth_scale = scale_z;
    viewport.ndc_scale[2] = 1.0f;
    viewport.ndc_offset[2] = 0.0f;
  } else {
    depth_offset = offset_z - scale_z;
    depth_scale = scale_z * 2.0f;
    viewport.ndc_scale[2] = 0.5f;
    viewport.ndc_offset[2] = 0.5f;
  }
  // The host's depth range is within 0...1; a reversed range is kept.
  viewport.z_min = ClampFloat(depth_offset, 0.0f, 1.0f);
  viewport.z_max = ClampFloat(depth_offset + depth_scale, 0.0f, 1.0f);
  return viewport;
}

uint32_t NormalizedColorMask(const RegisterFile& regs, uint32_t pixel_shader_writes_color_targets) {
  if (regs.Get<ModeControl>().edram_mode != EdramMode::kColorDepth) {
    return 0;
  }
  const uint32_t color_mask = regs.values[reg::kColorMask];
  uint32_t mask = 0;
  for (uint32_t i = 0; i < kMaxColorRenderTargets; i++) {
    if (!(pixel_shader_writes_color_targets & (1u << i))) {
      continue;
    }
    const ColorRenderTargetFormat format =
        regs.Get<ColorInfo>(ColorInfo::kTargetRegisters[i]).color_format;
    const uint32_t format_components = (1u << ColorRenderTargetFormatComponentCount(format)) - 1;
    uint32_t target_mask = (color_mask >> (4 * i)) & format_components;
    if (!target_mask) {
      continue;
    }
    // Components the format lacks count as written, so the host doesn't take
    // a partial-write path for them.
    target_mask |= 0b1111 & ~format_components;
    mask |= target_mask << (4 * i);
  }
  return mask;
}

}  // namespace renderer::guest_gpu
