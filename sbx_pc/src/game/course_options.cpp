// COURSE.xml: a ported course's fog, draw distance, reflections and minimap size
// (course_options.h).

#include "game/course_options.h"

#include "base/log.h"
#include "game/guest_types.h"
#include "game/memory.h"
#include "game/race_camera.h"
#include "hooks/kd3_test.h"
#include "hooks/patch_loader.h"
#include "hooks/toc_xml.h"
#include "renderer/renderer.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace game {
namespace {

constexpr float kOverheadHeight = 8000.0f;   // Viewport::Init's.
constexpr float kOverheadZoom = 32768.0f;    // Viewport::SetZoom: over the height.
constexpr int kOverheadView = 18;

float g_map_zoom = 1.0f;
float g_reflection_lift = 0.0f;
float g_draw_distance = 0.0f;
float g_light_distance = 0.0f;

// `fallback` when the attribute isn't there or isn't a number.
float Number(const std::string& element, const char* name, float fallback) {
  const std::string text = toc_xml::Attribute(element, name);
  char* end = nullptr;
  const float value = std::strtof(text.c_str(), &end);
  return text.empty() || end == text.c_str() ? fallback : value;
}

// "#RRGGBB".
uint32_t Color(const std::string& text) {
  return uint32_t(std::strtoul(text.c_str() + (text.starts_with('#') ? 1 : 0), nullptr, 16)) &
         0xFFFFFF;
}

}  // namespace

void LoadCourseOptions(int32_t areas) {
  g_map_zoom = 1.0f;
  g_reflection_lift = 0.0f;
  g_draw_distance = 0.0f;
  g_light_distance = 0.0f;
  std::string text;
  std::filesystem::path file;
  if (areas >= 0) {
    if (const std::filesystem::path own = kd3_test::OptionsFile(uint32_t(areas)); !own.empty()) {
      file = own;  // temporary: F4's KD3 tab
    } else if (const std::filesystem::path served = patch_loader::FileOf(uint32_t(areas));
               !served.empty()) {
      file = toc_xml::FileIn(served.parent_path(), "COURSE.xml");
    }
  }
  if (!file.empty()) {
    text = toc_xml::Read(file);
  }
  float start = 0.0f, end = 0.0f, hide = 0.0f;
  uint32_t color = 0;
  for (const toc_xml::Element& e : toc_xml::Elements(text, "Fog")) {
    color = Color(toc_xml::Attribute(e.head, "Color"));
    start = Number(e.head, "Start", 0.0f);
    end = Number(e.head, "End", 0.0f);
    hide = Number(e.head, "Hide", end);
  }
  for (const toc_xml::Element& e : toc_xml::Elements(text, "Scenery")) {
    g_draw_distance = std::max(Number(e.head, "DrawDistance", 0.0f), 0.0f);
  }
  g_light_distance = g_draw_distance;
  for (const toc_xml::Element& e : toc_xml::Elements(text, "Lights")) {
    g_light_distance = std::max(Number(e.head, "Distance", g_draw_distance), 0.0f);
  }
  for (const toc_xml::Element& e : toc_xml::Elements(text, "Reflections")) {
    g_reflection_lift = std::clamp(Number(e.head, "Lift", 0.0f), 0.0f, 5.0f);
  }
  for (const toc_xml::Element& e : toc_xml::Elements(text, "Minimap")) {
    g_map_zoom = std::clamp(Number(e.head, "Zoom", 1.0f), 0.25f, 16.0f);
  }
  renderer::Renderer_SetCourseFog(color, start, end, hide);
  if (!file.empty()) {
    SBX_LOG_INFO("course: {}: fog #{:06X} from {} to {} m, hidden from {}, drawn to {}, "
                 "lights to {}, reflections {} m up, minimap x{}",
                 file.generic_string(), color, start, end, hide, g_draw_distance,
                 g_light_distance, g_reflection_lift, g_map_zoom);
  }
}

float CourseDrawDistance() { return g_draw_distance; }

float CourseLightDistance() { return g_light_distance; }

float CourseReflectionLift() { return g_reflection_lift; }

float CourseMapZoom() { return g_map_zoom; }

void ApplyCourseMapZoom() {
  const Viewports* viewports = guest::At<Viewports>(*guest::At<guest::u32_be>(kViewports));
  if (viewports == nullptr) {
    return;
  }
  const float height = kOverheadHeight / g_map_zoom;
  for (const auto& player : viewports->players) {
    Viewport* viewport = player.get();
    if (viewport != nullptr && float(viewport->overhead_height) != height) {
      viewport->overhead_height = height;
      viewport->views[kOverheadView].fov = kOverheadZoom / height;
    }
  }
}

}  // namespace game
