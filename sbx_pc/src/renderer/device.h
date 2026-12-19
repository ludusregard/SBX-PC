// renderer::device: SBX's graphics device API, in the shape of a D3D9
// device. The game's replay handlers (game/render_commands.cpp, with
// --native_device) and the render queue's single commands
// (game/render_queue.cpp) call it with what they hand the graphics library,
// so the device holds the state the renderer reads, written by calls instead
// of decoded from the library's device.
//
// The library's state calls are the device's (device_calls.h: it writes the
// device object's words itself); its draws, resolves and clears still run.
// With --device_compare the library's state calls run instead and at each
// draw the device compares the groups it knows with the library's device,
// logging the first mismatch of each group in a frame. With
// --device_draws_from_api the renderer reads the state the device knows from
// here (DrawsFromApi(), MergeRegisters(), LibraryWord()) and the rest from the
// device object.
//
// Render states become the GPU register bits the library's setters make of
// them (the setter table at 0x82628848), kept as the library keeps them for
// the draw: SetRenderState and the target setters write them.
//
// The resource calls (textures, surfaces, vertex buffers and declarations,
// reference counts) are device_resources.h's.
//
// Render thread only. A group (or one of its slots, or a register's bits) is
// known once the device has been told its value; state set past the device
// (the primitive drawer, a callback command) makes it unknown again, and
// unknown state isn't compared.

#pragma once

#include <array>
#include <bitset>
#include <cstdint>
#include <vector>

namespace renderer::device {

// The state groups, compared one by one.
enum class Group : uint32_t {
  kShaders,            // vertex and pixel shader objects
  kVertexDeclaration,
  kStreams,            // vertex buffers, offsets, strides
  kIndices,            // the index buffer
  kTextures,           // the texture object per sampler
  kBlend,              // the blend control per render target
  kFloatConstants,     // c0-c255 per stage
  kIntConstants,       // i0-i15 (loop constants) per stage
  kBoolConstants,      // b0-b127 per stage
  kTargets,            // render targets 0-3 and the depth stencil surface
  kViewport,
  kScissor,
  kRenderStates,       // the register bits the render states set
  kSamplerStates,      // the texture fetch constants (textures and sampler states)
  kVertexFetch,        // the vertex fetch constants (the streams, made at the draw)
  kCount
};
constexpr uint32_t kGroupCount = uint32_t(Group::kCount);
const char* GroupName(Group group);

enum class Stage : uint32_t { kVertex, kPixel };

constexpr uint32_t kSamplers = 32;   // texture fetch constants 0-31
constexpr uint32_t kStreams = 16;
constexpr uint32_t kRenderTargets = 4;
constexpr uint32_t kFloatConstants = 256;
constexpr uint32_t kIntConstants = 16;
constexpr uint32_t kBoolConstants = 128;
// Render and sampler states are identified by the byte offset the library
// indexes its setter tables with (4 apart).
constexpr uint32_t kRenderStates = 97;
constexpr uint32_t kSamplerStates = 32;
// The samplers with a texture fetch constant (six words each) and the
// library's per-sampler state bytes; the fetch constants past them are the
// vertex fetch constants.
constexpr uint32_t kTextureSamplers = 26;
constexpr uint32_t kFetchConstantWords = 6;

// As the game passes it to SetViewport.
struct Viewport {
  uint32_t x = 0, y = 0, width = 0, height = 0;
  float min_z = 0.0f, max_z = 0.0f;
};

struct ScissorRect {
  int32_t left = 0, top = 0, right = 0, bottom = 0;
};

struct Stream {
  uint32_t buffer = 0, offset = 0, stride = 0;
};

// The render states, by the byte offset the library indexes its setters with.
// 0-36 have no effect; 228, 380 and 384 only set the library's own words.
namespace render_state {
constexpr uint32_t kDepthEnable = 40, kDepthFunction = 44, kDepthWriteEnable = 48;
constexpr uint32_t kFillMode = 52, kCullMode = 56;
constexpr uint32_t kBlendEnable = 60, kSeparateAlphaBlendEnable = 64, kBlendFactor = 68;
constexpr uint32_t kSourceBlend = 72, kDestinationBlend = 76, kBlendOperation = 80;
constexpr uint32_t kSourceBlendAlpha = 84, kDestinationBlendAlpha = 88, kBlendOperationAlpha = 92;
constexpr uint32_t kAlphaTestEnable = 96, kAlphaReference = 100, kAlphaFunction = 104;
constexpr uint32_t kStencilEnable = 108, kTwoSidedStencil = 112;
constexpr uint32_t kStencilFail = 116, kStencilDepthFail = 120, kStencilPass = 124;
constexpr uint32_t kStencilFunction = 128, kStencilReference = 132, kStencilMask = 136;
constexpr uint32_t kStencilWriteMask = 140;
// The back faces' (counterclockwise) stencil: fail, depth fail, pass, function,
// reference, mask, write mask.
constexpr uint32_t kBackStencilFail = 144, kBackStencilDepthFail = 148, kBackStencilPass = 152;
constexpr uint32_t kBackStencilFunction = 156, kBackStencilReference = 160;
constexpr uint32_t kBackStencilMask = 164, kBackStencilWriteMask = 168;
constexpr uint32_t kClipPlaneEnable = 172;
constexpr uint32_t kPointSize = 176, kPointSizeMin = 180, kPointSpriteEnable = 184;
constexpr uint32_t kPointSizeMax = 188;
constexpr uint32_t kMultisampleEnable = 192, kMultisampleMask = 196;
constexpr uint32_t kScissorEnable = 200;
constexpr uint32_t kSlopeScaleDepthBias = 204, kDepthBias = 208;
constexpr uint32_t kColorWriteMask0 = 212;  // 212-224: render targets 0-3
constexpr uint32_t kTessellationControl = 232, kMinTessellationLevel = 236;
constexpr uint32_t kMaxTessellationLevel = 240;
// 244-272 and 276-304: a nibble each of two registers (interpolator wrapping).
constexpr uint32_t kWrapping0 = 244, kWrapping8 = 276;
// Off for screen-space vertices: no viewport transform and no clipping (the
// primitive drawer's toggle).
constexpr uint32_t kViewportEnable = 308;
constexpr uint32_t kHighPrecisionBlend0 = 312;  // 312-324: render targets 0-3
constexpr uint32_t kHalfPixelOffset = 328, kPrimitiveResetEnable = 332;
constexpr uint32_t kPrimitiveResetIndex = 336;
constexpr uint32_t kAlphaToMaskEnable = 340, kAlphaToMaskOffsets = 344;
constexpr uint32_t kGuardBandX = 348, kGuardBandY = 352, kDiscardBandX = 356;
constexpr uint32_t kDiscardBandY = 360;
constexpr uint32_t kHiStencilEnable = 364, kHiStencilWriteEnable = 368;
constexpr uint32_t kHiStencilFunction = 372, kHiStencilReference = 376;
constexpr uint32_t kPresentInterval = 380, kPresentImmediateThreshold = 384;
}  // namespace render_state

// The sampler states, by byte offset (named by their order and what their
// setters change in the texture fetch constant).
namespace sampler_state {
constexpr uint32_t kAddressU = 0, kAddressV = 4, kAddressW = 8, kBorderColor = 12;
constexpr uint32_t kMagFilter = 16, kMinFilter = 20, kMipFilter = 24, kMipLodBias = 28;
constexpr uint32_t kMaxMipLevel = 32, kMaxAnisotropy = 36;
constexpr uint32_t kMagFilterZ = 40, kMinFilterZ = 44, kSeparateZFilterEnable = 48;
constexpr uint32_t kMinMipLevel = 52, kTrilinearThreshold = 56, kAnisotropyBias = 60;
constexpr uint32_t kHorizontalGradientBias = 64, kVerticalGradientBias = 68;
constexpr uint32_t kWhiteBorderAlpha = 72, kPointBorderEnable = 76;
}  // namespace sampler_state

// The library's own bytes per sampler that its sampler setters keep and
// SetTexture reads.
enum class SamplerByte : uint32_t {
  kAnisotropy,    // the max anisotropy state
  kMaxMipLevel,
  kMinMipLevel,
  kZFilter,       // bit 0 the mag Z filter, 1 the min Z filter, 2 separate Z filtering
  kCount
};
constexpr uint32_t kSamplerByteCount = uint32_t(SamplerByte::kCount);

// The GPU registers the render states set, as the library keeps them for the
// draw (its register shadow the draw sends). The blend controls are the blend
// group's.
enum class Register : uint32_t {
  kPrimitiveResetIndex,
  kColorMask,          // 4 bits a render target
  kBlendRed,           // the blend factor, as floats
  kBlendGreen,
  kBlendBlue,
  kBlendAlpha,
  kBackStencil,        // reference, mask and write mask: a byte each
  kStencil,
  kAlphaReference,     // a float
  kWrapping0,          // render states 244-272, a nibble each
  kWrapping1,          // 276-304
  kDepthControl,       // depth and stencil tests
  kColorControl,       // alpha test and alpha to mask
  kHiStencil,
  kClipControl,
  kRasterControl,      // cull, fill, polygon offset, multisample, primitive reset
  kViewportTransform,
  kPointSize,          // height and width (12.4 fixed point), a halfword each
  kPointLimits,        // max and min (12.4), a halfword each
  kTessellationControl,
  kMaxTessellationLevel,
  kMinTessellationLevel,
  kHalfPixelOffset,
  kGuardBandVertical,  // floats
  kDiscardBandVertical,
  kGuardBandHorizontal,
  kDiscardBandHorizontal,
  kMultisampleMask,
  kPolygonOffsetFrontScale,  // floats
  kPolygonOffsetFrontOffset,
  kPolygonOffsetBackScale,
  kPolygonOffsetBackOffset,
  // The bound surfaces' info words (their header's +28): render targets 0-3
  // with the high precision blend states' format bits, and the depth surface.
  kColorInfo0,
  kDepthInfo,
  kColorInfo1,
  kColorInfo2,
  kColorInfo3,
  kCount
};
constexpr uint32_t kRegisterCount = uint32_t(Register::kCount);
// The GPU's number for each (the renderer's register file index).
uint32_t RegisterNumber(Register reg);
const char* RegisterName(Register reg);

// A register's value and which of its bits the device knows.
struct RegisterWord {
  uint32_t value = 0;
  uint32_t known = 0;
};

// What the device holds. Guest objects (shaders, buffers, textures,
// surfaces) by their guest address; constants as the GPU takes them.
struct State {
  uint32_t vertex_shader = 0, pixel_shader = 0;
  uint32_t vertex_declaration = 0;
  uint32_t index_buffer = 0;
  std::array<Stream, kStreams> streams{};
  std::array<uint32_t, kSamplers> textures{};
  std::array<uint32_t, kRenderTargets> blend_controls{};
  // Big-endian bytes, as the game hands them over.
  uint8_t float_constants[2][kFloatConstants][16] = {};
  // Each the x, y and z bytes packed as the GPU's loop constant.
  uint32_t int_constants[2][kIntConstants] = {};
  std::bitset<kBoolConstants> bool_constants[2];
  std::array<uint32_t, kRenderTargets> render_targets{};
  uint32_t depth_stencil = 0;
  // As the library keeps it: clamped to the render target.
  Viewport viewport;
  bool scissor_enable = false;
  ScissorRect scissor;
  uint32_t render_states[kRenderStates] = {};
  RegisterWord registers[kRegisterCount];
  uint32_t sampler_states[kSamplers][kSamplerStates] = {};
  // The texture fetch constants as the library builds them (its words at
  // device +1152, 24 bytes a sampler): SetTexture's copy of the texture's
  // header merged with the sampler states' bits.
  RegisterWord fetch_constants[kTextureSamplers][kFetchConstantWords];
  uint32_t sampler_bytes[kTextureSamplers][kSamplerByteCount] = {};
  std::bitset<kSamplerByteCount> known_sampler_bytes[kTextureSamplers];
  // The vertex fetch constants as the library makes them at a draw from the
  // streams the declaration reads (two words a stream), and whether the next
  // draw makes them again (a stream or the declaration set, or an inline
  // draw since).
  RegisterWord vertex_fetch[kStreams][2];
  bool vertex_fetch_dirty = false, known_vertex_fetch_dirty = false;
  bool tiling = false;

  // What the device has been told since it was last made unknown.
  bool known_shaders[2] = {};
  bool known_declaration = false, known_indices = false;
  std::bitset<kStreams> known_streams;
  std::bitset<kSamplers> known_textures;
  std::bitset<kRenderTargets> known_blend;
  std::bitset<kFloatConstants> known_float_constants[2];
  std::bitset<kIntConstants> known_int_constants[2];
  std::bitset<kBoolConstants> known_bool_constants[2];
  std::bitset<kRenderTargets> known_render_targets;
  bool known_depth_stencil = false, known_viewport = false;
  bool known_scissor_enable = false, known_scissor = false;
  std::bitset<kRenderStates> known_render_states;
};

// The device's state, for the renderer.
const State& Current();

// --device_draws_from_api: the renderer draws from the device's state where
// the device knows it.
bool DrawsFromApi();

// With DrawsFromApi(): the bits of the GPU registers the device knows (the
// render state registers, the blend controls, the surfaces' info words and
// the texture and vertex fetch constants) over `register_values` (the
// renderer's register file, indexed by register number, as read from the
// library). Does nothing otherwise.
void MergeRegisters(uint32_t* register_values);
// Every register MergeRegisters can write (tick replay keeps them per draw).
void MergedRegisterNumbers(std::vector<uint32_t>& out);

// A word of the library's device the renderer reads (its render targets,
// depth surface, shaders, index buffer, scissor), at `offset`: with
// DrawsFromApi() the device's own value when it knows it, else the library's.
uint32_t LibraryWord(uint8_t* base, uint32_t device, uint32_t offset);

// With DrawsFromApi(): the stage's float constants first .. first + count - 1
// as the GPU takes them (four words each) into `out` when the device knows
// them all; returns false otherwise (read the library's). `changed` is set
// when a word differs from what `out` held.
bool CopyFloatConstants(Stage stage, uint32_t first, uint32_t count, uint32_t* out,
                        bool& changed);

// The render state's value as the library's setter takes it; sets the
// register bits the setter sets.
void SetRenderState(uint32_t state, uint32_t value);
// The sampler state as the library's setter takes it; sets the fetch
// constant bits the setter sets. `base`: the game's memory (the bound
// texture's header and the library's anisotropy table are read).
void SetSamplerState(uint8_t* base, uint32_t sampler, uint32_t state, uint32_t value);
void SetBlendControl(uint32_t target, uint32_t value);
// The texture's fetch constant from its header (read from `base`), merged
// with the sampler states' bits as the library does.
void SetTexture(uint8_t* base, uint32_t sampler, uint32_t texture);
void SetVertexShader(uint32_t shader);
void SetPixelShader(uint32_t shader);
void SetVertexDeclaration(uint32_t declaration);
void SetStreamSource(uint32_t stream, uint32_t buffer, uint32_t offset, uint32_t stride);
void SetIndices(uint32_t index_buffer);
// `data` is the game's guest memory: count float4s, integer vectors (x, y
// and z are used) or boolean words (bit 0 is used).
void SetFloatConstants(Stage stage, uint32_t first, const uint8_t* data, uint32_t count);
void SetIntConstants(Stage stage, uint32_t first, const uint8_t* data, uint32_t count);
void SetBoolConstants(Stage stage, uint32_t first, const uint8_t* data, uint32_t count);
// The library also puts back the target's color write mask and loads its
// info word (render target), or the depth and stencil enables, the depth
// info word and the hi-stencil register (depth); the surface's header is
// read from the game's memory.
void SetRenderTarget(uint32_t index, uint32_t surface);
void SetDepthStencil(uint32_t surface);
// Clamps the viewport to the render target (or, without one, the depth
// surface) as the library does; reads the surface's size from its header.
void SetViewport(uint8_t* base, const Viewport& viewport);
void SetScissorEnable(bool enable);
void SetScissorRect(const ScissorRect& rect);
void BeginTiling();
void EndTiling();

// State set past the device: the groups become unknown.
void ForgetGroup(Group group);
void ForgetAll();

enum class DrawKind : uint32_t { kIndexed, kVertices, kInlineVertices, kInlineIndexed };

// After the library's draw (command `command`; `single`: the render queue's
// single command of that id, not the replayed one): makes the vertex fetch
// constants as the library does at a draw, then compares the known state
// with the library's device (with --device_compare).
void Draw(uint8_t* base, DrawKind kind, uint32_t command, bool single = false);

// At the frame's end (the front buffer resolve): the per-frame logs start
// again.
void EndFrame();

}  // namespace renderer::device
