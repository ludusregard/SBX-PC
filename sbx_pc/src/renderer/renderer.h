// The renderer: draws the game's replayed render commands in its own window.

#pragma once

#include <chrono>
#include <cstdint>
#include <memory>

namespace subtick {
struct TickListInfo;
}

namespace renderer {

// The camera a command list was recorded with, for our own passes: camera
// pass 0 in a race, the 3D scene's camera pass in the menus. Row-vector
// matrices, row by row.
struct ListCamera {
  bool valid = false;
  bool in_race = false;
  // subtick::CarTransforms_CameraCutSerial (0 without
  // --reset_effects_on_camera_cut). A change resets our passes' history.
  uint64_t cut_serial = 0;
  // Set at the hand-over (Renderer_OnListHandedOver): the pass's point in the
  // tick (subtick::CarTransforms_Progress), the ticks released by then, and
  // whether the camera cut on that tick (--log_subtick's checks).
  float amount = 0.0f;
  uint64_t tick = 0;
  bool tick_cut = false;
  float view[16] = {};
  float projection[16] = {};
  float view_projection[16] = {};
  // The rear-view mirror's camera pass: the one with a 4:1 perspective
  // projection. Races only.
  bool mirror_valid = false;
  float mirror_view[16] = {};
  float mirror_projection[16] = {};
  float mirror_view_projection[16] = {};
};

// Main thread, as a pass's command list is handed to the render thread
// (before Renderer::WaitForFrame). OnReplayStart (render thread) takes the
// next list's values for Renderer_ReplayingLogicList and ReplayingCamera,
// and tick replay's (subtick::TickTags_Replaying).
void Renderer_OnListHandedOver(bool logic_pass, const ListCamera& camera = {},
                               std::shared_ptr<const subtick::TickListInfo> tick_info = nullptr);

// The frame's aspect over 16:9 (--aspect_ratio; 1 at 16:9 and before the
// renderer starts), for the main camera's projection. Any thread.
float Renderer_FrameAspect();

// Registers an SDF font sheet (src/hooks/font.cpp; docs/game_data.md).
// base_address as the fetch constant holds it; spread in sheet pixels from
// the edge to 0 or 255; the glow falls to 1/e every glow_radius pixels.
// Up to four sheets, by address. Any thread.
void Renderer_SetDistanceFieldFont(uint32_t base_address, float spread, float glow_strength = 0.0f,
                                   float glow_radius = 0.0f);

// The course's fog (src/game/course_options.cpp): its color (0xRRGGBB) and
// where it starts, is all there is, and where nothing is drawn any more, in
// meters from the camera. An end not past the start: none. Any thread.
void Renderer_SetCourseFog(uint32_t color, float start, float end, float hide);
void Renderer_OnReplayStart();
bool Renderer_ReplayingLogicList();
ListCamera Renderer_ReplayingCamera();
// Whether the list replaying was recorded in a race (ListCamera::in_race).
bool Renderer_ReplayingInRace();
// Since the last call: frames replayed with no list, and the most lists
// waiting at a frame's start.
void Renderer_TakeListStats(uint64_t& missing, uint64_t& most);

// Render thread, before a command handler runs: r3 = payload, r4 = arg1,
// r5 = arg2.
void Renderer_OnCommand(uint8_t* base, uint32_t id, uint32_t payload, uint32_t arg1,
                        uint32_t arg2);

// Render thread, after a command handler has run. For draws, the device's
// register shadow is then complete (the draw call fills in part of it).
void Renderer_AfterCommand(uint8_t* base, uint32_t id, uint32_t payload, uint32_t arg1,
                           uint32_t arg2);

// Render thread, at End (sub_825A3AE0) of an inline vertex draw begun by
// BeginVertices (sub_825A31A0). data: guest address of the vertices.
void Renderer_InlineDraw(uint8_t* base, uint32_t type, uint32_t count, uint32_t stride,
                         uint32_t data);

// Render thread, at the frame's end (sub_82573538, outside the command
// list): render target 0 resolved into `front_buffer`.
void Renderer_FrontBufferResolve(uint8_t* base, uint32_t device, uint32_t front_buffer);

// Render thread, in command 33 (EndTiling): each Resolve (sub_822AC858),
// arguments as guest addresses.
void Renderer_TiledResolve(uint8_t* base, uint32_t device, uint32_t flags, uint32_t rect,
                           uint32_t destination, uint32_t point, uint32_t clear_color,
                           float clear_z, uint32_t tile, uint32_t tiles);

// Render thread, in command 28 (Movie::RenderFrame, src/hooks/movies.cpp):
// Y plane plus half-size U and V, unpadded rows, over render target 0.
void Renderer_DrawMovie(uint8_t* base, uint32_t device, uint32_t width, uint32_t height,
                        const uint8_t* y, const uint8_t* u, const uint8_t* v);

// Render thread, after each frame's replay and present.
void Renderer_EndFrame();

// Tick replay's frames between ticks (docs/renderer.md, "Tick replay").
// Render thread, its own loop (game/framework.cpp) running or not.
void Renderer_SetBetweenTicksLoop(bool running);
// Any thread: whether that loop runs (the main loop may then run ticks only).
bool Renderer_BetweenTicksLoop();
// Render thread, waiting for the next list: when the next frame between ticks
// is due; false when none comes before the next list.
bool Renderer_NextBetweenTicks(std::chrono::steady_clock::time_point& at);
// Render thread: a frame between ticks drawn now from the kept tick frame.
void Renderer_DrawBetweenTicks();
// Render thread, around a frame between ticks: the frame replays no list
// (Renderer_ReplayingLogicList false) and draws with `camera`.
void Renderer_SetReplayingBetweenTicks(const ListCamera& camera);

// Main thread, at exit: writes the pipeline cache, stops background work.
void Renderer_OnExit();

}  // namespace renderer
