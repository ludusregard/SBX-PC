// Frame dump (overlay button, render_frame_dump): frame.json, DDS textures and
// PFM images. The back end records raw values only, so recording doesn't
// change the frame's timing.

#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace renderer::frame_dump {

// Float constants c0-c255 of the stage, as bits.
struct Shader {
  uint64_t hash = 0;  // MicrocodeHash; 0 for none
  // shaders/game/shaders.json's lookup_hash, 0 if translated.
  uint64_t port_hash = 0;
  std::vector<uint32_t> registers;
  std::vector<std::array<uint32_t, 4>> values;
};

// Fetch constant words are in host order.
struct Texture {
  bool pixel = false;  // the pixel shader's, else the vertex shader's
  uint32_t fetch_constant = 0;
  bool is_signed = false;
  bool cube = false;  // declared as a cube (else 2D or 2D array; 3D is "volume")
  bool volume = false;
  std::array<uint32_t, 6> fetch{};
};

struct Draw {
  uint32_t pitch = 0, msaa = 0, edram_base = 0, surface_format = 0;
  bool has_color = false, has_depth = false;
  bool main_view = false;
  bool inline_vertices = false;  // drawn from vertices the library copied in
  uint32_t primitive_type = 0, count = 0;
  Shader vertex, pixel;
  // RB_DEPTHCONTROL, RB_BLENDCONTROL0, RB_COLORCONTROL, RB_MODECONTROL,
  // RB_COLOR_MASK, RB_BLEND_RED/GREEN/BLUE/ALPHA, RB_ALPHA_REF.
  std::array<uint32_t, 10> render_state{};
  // 8 bool words, then 32 loop constants.
  std::array<uint32_t, 40> bool_loop_constants{};
  // Index, then words.
  std::vector<std::array<uint32_t, 3>> vertex_fetches;
  // Fetch constants 88-95 holding a vertex buffer the shader skips (e.g. the
  // course's normals).
  std::vector<std::array<uint32_t, 3>> unread_vertex_fetches;
  std::vector<Texture> textures;
};

struct Resolve {
  uint32_t after_draws = 0;  // how many of the frame's draws came before it
  uint32_t flags = 0;        // as the XDK's D3DRESOLVE flags
  uint32_t pitch = 0, msaa = 0, edram_base = 0, surface_format = 0;  // the source
  bool from_depth = false;
  bool has_rect = false;
  std::array<int32_t, 4> rect{};
  uint32_t destination = 0;  // the destination texture object (guest address)
  uint32_t destination_address = 0;  // where its data is (physical)
  uint32_t main_view_resolve = 0;  // the main view's nth resolve this frame, 0 if another
};

struct Frame {
  std::vector<Draw> draws;
  std::vector<Resolve> resolves;
};

// Each level's layers in turn, rows of blocks packed.
struct Image {
  uint32_t dxgi_format = 0;
  uint32_t width = 0, height = 0, layers = 1, levels = 1;
  uint32_t first_level = 0;  // 1 when the texture has only mips (the DDS starts there)
  bool cube = false;
  std::vector<std::vector<uint8_t>> subresources;
  // A resolve destination: its memory doesn't hold what's sampled.
  bool resolved = false;
};

// Reads the texture of a fetch constant's words; false if it can't.
using ReadTexture = std::function<bool(const std::array<uint32_t, 6>& fetch, Image& out)>;

// Writes frame.json and textures/<address>_<format>_<width>x<height>.dds.
// Resolve destinations are listed but not written. Returns textures written.
uint32_t Write(const std::filesystem::path& directory, const Frame& frame,
               const ReadTexture& read_texture);

// DDS with a DX10 header.
bool WriteDds(const std::filesystem::path& file, const Image& image);

}  // namespace renderer::frame_dump
