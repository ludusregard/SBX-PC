// The graphics device's guest object (the one the library made at start-up,
// its address at 0x8296E1F0): the state the device's calls keep in it, as the
// library laid it out. The renderer reads its register words and constants
// (state.cpp's ReadRegisters, passes*.cpp), and the library's code still
// running (start-up, present, the GPU link, the draws) reads the rest.
//
// The register words are the GPU's state registers as the draw sends them:
// each a register number, kept in blocks (DeviceObject::Register finds one).
// The dirty masks say which have changed since the last draw sent them.

#pragma once

#include "game/guest_types.h"
#include "renderer/device_resources.h"

#include <cstdint>

namespace renderer::device {

using guest::u32_be;
using u64_be = guest::be<uint64_t>;
using f32_be = guest::f32_be;

// The other-state dirty mask's flags (DeviceObject::other_state_dirty) that
// aren't register words: what the next draw has to work out again.
namespace other_state {
constexpr uint64_t kDepthSurface = 1ull << 5;    // the hi-stencil choice
constexpr uint64_t kAlphaTest = 1ull << 6;
constexpr uint64_t kVertexShader = 1ull << 7;    // the shader or declaration: patch again
constexpr uint64_t kPixelShader = 1ull << 8;
constexpr uint64_t kVertexFetch = 1ull << 10;    // the streams: vertex fetch constants
// What makes the draw load the shaders again (depth surface to pixel shader).
constexpr uint64_t kShaderLoad = kDepthSurface | kAlphaTest | kVertexShader | kPixelShader;
}  // namespace other_state

// DeviceObject::flags.
namespace device_flags {
constexpr uint8_t kPredicated = 0x2;     // predicated draws (tiling)
constexpr uint8_t kTilingTargets = 0x4;  // the draws are recorded for each tile
constexpr uint8_t kTiling = 0x20;        // between BeginTiling and EndTiling
constexpr uint8_t kSendOutputMode = 0x40;  // the shader load sends the output mode itself
// A device made to record commands into a buffer (CreateDevice's mode 2; not
// SBX's): a vertex shader is always patched as a copy, and the GPU link keeps
// each segment's place instead of kicking it.
constexpr uint8_t kRecording = 0x80;
}  // namespace device_flags

// DeviceObject::flags_10929.
namespace device_flags_10929 {
constexpr uint8_t kRemappedCopy = 0x1;  // the vertex shader runs as a copy remapped to the pixel shader's inputs
constexpr uint8_t kNoGpu = 0x4;         // the GPU link's waits end at once; the fences are written by the processor
constexpr uint8_t kIntervalWaited = 0x40;  // the present interval's wait was written (Swap clears it)
constexpr uint8_t kHiZOff = 0x8;        // the hi-Z test was turned off by the depth test
constexpr uint8_t kOutOfMemory = 0x80;  // the command buffer couldn't give room
}  // namespace device_flags_10929

// DeviceObject::flags_10930 (the GPU link's).
namespace device_flags_10930 {
constexpr uint8_t kPresentAgain = 0x8;  // the tiling worker presents again when its wait times out
constexpr uint8_t kRingWrapped = 0x10;  // the ring wrapped: the next flush covers the whole ring
}  // namespace device_flags_10930

// A stream source as the device keeps it.
struct DeviceStream {
  u32_be offset;
  u32_be buffer;
};

// As the game passes it to SetViewport.
struct DeviceViewport {
  u32_be x;
  u32_be y;
  u32_be width;
  u32_be height;
  f32_be min_z;
  f32_be max_z;
};

struct DeviceRect {
  guest::i32_be left;
  guest::i32_be top;
  guest::i32_be right;
  guest::i32_be bottom;
};

// A wait for the GPU's progress (the library's record, on the waiting
// function's stack): who waits, why, and when the progress last moved. The
// clock words are the waiting thread's (its kernel thread's +0x58).
struct GpuWait {
  u32_be device;
  u32_be reason;         // the wait's kind (0: not timed)
  u32_be fence_seen;     // the progress block's fence when last seen
  u32_be last_progress;  // the thread's clock word then
  u32_be start;          // the thread's clock word at the start
  u32_be start_time;     // the time base's low word at the start
};
GUEST_SIZE(GpuWait, 24);

// The GPU link's ring (the command segments and the data rooms between
// them): addresses are the CPU's.
struct DeviceRing {
  u32_be start;
  u32_be end;
  u32_be segment_min_bytes;  // a segment is at least this large
  // Where the data rooms taken since the segment began end (0: none yet;
  // they start past the segment's end).
  u32_be data_end;
  u32_be wraps;     // times the ring wrapped (the progress words keep the low two bits)
  u32_be low_end;   // after a wrap: where the rooms at the ring's start end
  u32_be segment_start;
  u32_be data_used;    // bytes of data rooms taken since the segment began
  u32_be data_budget;  // past this many, the segment ends at the next room
};
GUEST_SIZE(DeviceRing, 36);

// The begin record of a tiling list (BeginTiling's): the predicated list
// and the tiles.
struct TilingBeginRecord {
  u32_be predicated_list;
  u32_be tile_count;
  DeviceRect tiles[15];
};

// The GPU link's shared block: the primary ring's write position, the kicks
// waiting, and the tiling worker's state (the processor that runs a tiling
// list for each tile; its job is never started in SBX: the GPU link doesn't
// deliver its interrupt).
struct LinkState {
  u32_be lock;  // the worker's lock (taken while it reads a list)
  u32_be unknown_4;  // the primary ring (copied at creation)
  u32_be primary_write;  // the primary ring's write position, in words
  u32_be unknown_12;  // the primary ring's mask (copied at creation)
  // The function the worker calls for each command of a list, its argument,
  // and the command's index, count and data.
  u32_be job_function;
  u32_be job_argument;
  u32_be job_index;
  u32_be job_count;
  u32_be job_data;
  u32_be resume;  // where the list goes on after the commands
  // Bit 31: drawing the tile pass; 30: inside a 0x83 section; 29: inside a
  // 0x86 section.
  u32_be tile_flags;
  u32_be tile_index;
  u32_be depth;  // the worker's nesting
  u32_be busy;
  u32_be pending_kicks;
  u32_be spin_lock;
  uint8_t event[16];  // the worker's event (KEVENT)
  u32_be queued_list;  // the list handed to the worker (the interrupt's argument)
  u32_be list;         // the list block being read
  u32_be unknown_88;
  u32_be end_mark;  // 0xC0000000: the list's end
  u32_be unknown_96;
  u32_be unknown_100;
  u32_be waiting;  // 1 while a nested job waits for the worker
  u32_be l2_base;  // the locked cache's address
  TilingBeginRecord begin;
  u32_be tile_select;  // the tile select last written to the primary ring
  // Where the list goes on after a 0x83, 0x85 and 0x86 section, with its block.
  u32_be resume_83;
  u32_be list_83;
  u32_be resume_85;
  u32_be list_85;
  u32_be resume_86;
  u32_be list_86;
};
GUEST_SIZE(LinkState, 388);
GUEST_OFFSET(LinkState, spin_lock, 60);
GUEST_OFFSET(LinkState, queued_list, 80);
GUEST_OFFSET(LinkState, waiting, 104);
GUEST_OFFSET(LinkState, begin, 112);
GUEST_OFFSET(LinkState, tile_select, 360);

// One of the tiling worker's processors (six records).
struct TilingWorker {
  u32_be link;  // the device's LinkState
  u32_be processor;
  u32_be fence_value;  // the value its fence word reaches when it's done (low two bits from fence_flags)
  u32_be fence_flags;
  u32_be work;  // nonzero: the processor has a worker
  u32_be unknown_20;
  u32_be fence_gpu_address;
  u32_be fence_word;  // the word the GPU writes its progress into
  uint8_t event[16];  // KEVENT
  u32_be thread;
  u32_be thread_id;
};
GUEST_SIZE(TilingWorker, 56);
GUEST_OFFSET(TilingWorker, fence_word, 28);
GUEST_OFFSET(TilingWorker, event, 32);

// The interrupt's callback block (DeviceObject::interrupt_block): the GPU
// writes the callback and its argument, the interrupt calls it on the
// processors still set in `processors`. The present interval's wait polls
// `wait_word`.
struct InterruptBlock {
  u32_be processors;
  u32_be wait_word;
  u32_be unknown_8[2];
  u32_be callback;
  u32_be argument;
};
GUEST_OFFSET(InterruptBlock, wait_word, 4);
GUEST_OFFSET(InterruptBlock, callback, 16);
GUEST_OFFSET(InterruptBlock, argument, 20);

// The display's gamma ramp (its color lookup table): 256 entries a channel,
// 10 bits each at the top of a 16-bit word.
struct GammaRamp {
  guest::u16_be red[256];
  guest::u16_be green[256];
  guest::u16_be blue[256];
};
GUEST_SIZE(GammaRamp, 1536);

// The same as 128 line pieces a channel (the 10-bit float front buffer's
// ramp): each piece's start and rise.
struct GammaPiece {
  guest::u16_be base;
  guest::u16_be delta;
};
struct GammaRampPwl {
  GammaPiece red[128];
  GammaPiece green[128];
  GammaPiece blue[128];
};
GUEST_SIZE(GammaRampPwl, 1536);

// The video scaler's parameters as the game gives them (Swap's third
// argument): the front buffer's part to show, the size it's scaled to and
// the filter profile.
struct ScalerParameters {
  DeviceRect source;
  u32_be output_width;
  u32_be output_height;
  u32_be filter_profile;
};
GUEST_SIZE(ScalerParameters, 28);

// The scaler's settings the library works out from them: the source and
// output (0 for the display's), and each direction's filter and its three
// parameters.
struct ScalerSettings {
  DeviceRect source;
  u32_be output_width;
  u32_be output_height;
  u32_be vertical_filter;
  f32_be vertical_filter_parameters[3];
  u32_be horizontal_filter;
  f32_be horizontal_filter_parameters[3];
};
GUEST_SIZE(ScalerSettings, 56);

// A list of records in blocks of the command buffer (the GPU link's
// sub_8229C4C0 gives the next block).
struct DeviceRecordList {
  u32_be first_block;
  u32_be block;
  u32_be write;  // the next record
  u32_be end;    // past this, a new block
  u32_be device;
};
GUEST_SIZE(DeviceRecordList, 20);

struct DeviceObject {
  // Which constants (a bit for four registers, from the top) and register
  // words changed since the last draw.
  u64_be vertex_constants_dirty;
  u64_be pixel_constants_dirty;
  // Texture fetch constants (a bit each from the top), the bool and loop
  // constants (bit 31), the surface registers 0x2000-0x200F (bits 29-14).
  u64_be shader_state_dirty;
  // Registers 0x2100-0x2114 (bits 63-43), 0x2180-0x2184 (42-38),
  // 0x2200-0x220B (37-26), 0x2280-0x2294 (25-5).
  u64_be render_state_dirty;
  // Registers 0x2300-0x2325 (bits 63-26), 0x2380-0x2383 (25-22) and the
  // other_state flags.
  u64_be other_state_dirty;
  uint8_t unknown_40[16];
  // Every dirty mask the clears and resolves sent (SendRegisters), gathered.
  u64_be sent_shader_state;
  u64_be sent_render_state;
  u64_be sent_other_state;
  u32_be command_write;  // the last command word written
  u32_be command_end;  // the segment's end (command_limit is 160 bytes before it)
  u32_be command_limit;  // past this, the segment ends before more is written
  u32_be reference_count;
  // The setters and getters of the render states (by state / 4) and
  // sampler states, copied from 0x82628848 and 0x82628CD8 at start-up.
  u32_be render_state_setters[97];
  u32_be sampler_state_setters[20];
  u32_be render_state_getters[97];
  u32_be sampler_state_getters[20];
  uint8_t unknown_1032[120];
  // Six words a sampler; 26-31 hold vertex fetch constants (two words a
  // stream, stream 0 at the end, each next stream 8 bytes lower).
  u32_be fetch_constants[32][6];
  // c0-c255, four words each: the vertex shader's, then the pixel shader's.
  u32_be float_constants[2][256][4];
  // b0-b127 (bit 0 of the first word first), vertex then pixel.
  u32_be bool_constants[2][4];
  // i0-i15 (x, y and z a byte each), vertex then pixel.
  u32_be loop_constants[2][16];
  u32_be registers_2000[16];
  u32_be unknown_10336;
  // The screen scissor (top left, bottom right) SetScissorRect works out.
  u32_be window_scissor[2];
  u32_be registers_2100[21];
  u32_be registers_2180[5];
  u32_be registers_2200[12];
  u32_be registers_2280[21];
  u32_be registers_2300[38];
  u32_be registers_2380[4];
  uint8_t unknown_10752[128];
  u64_be unknown_10880;  // CreateDevice's copy of the library's word at 0x82628E30
  u32_be owner_thread;  // the thread that writes commands
  u32_be unknown_10892;
  // The address of the word the GPU writes the last fence it passed into.
  u32_be progress_block;
  // The interrupt's callback block: the GPU writes it, the interrupt calls
  // its +16 with its +20.
  u32_be interrupt_block;
  u32_be unknown_10904;
  // Nonzero: the fence a resource the GPU stops using gets (its +8).
  // 0: such a resource goes on the pending list instead (when its flags
  // share a bit with pending_mask).
  u32_be current_fence;
  u32_be pending_mask;
  // Register 0xF01's value: 14 at creation, bits 12-13 SetBackendControl's.
  u32_be backend_control;
  // The shader processors' register split (SetShaderGprAllocation): the
  // vertex shaders' registers in bits 12-18, the pixel shaders' in 4-10.
  u32_be gpr_allocation;
  uint8_t unknown_10924[4];
  uint8_t flags;  // device_flags; 0x10 and 0x20 tiling
  uint8_t flags_10929;  // device_flags_10929
  uint8_t flags_10930;  // 0x20 set by a shader pair whose program control bits 28-30 exceed 1; 0x80 hi-Z on the depth surface
  uint8_t unknown_10931;
  LinkState link;
  // EndTiling's interrupt goes to the processors 0x01000000 << this (unless
  // BeginTiling's flags name them).
  u32_be worker_processor;
  TilingWorker workers[6];
  u32_be unknown_11660;
  u32_be vertex_declaration;
  u32_be unknown_11668;
  // The GPU address range other threads' locks left to flush (end in the
  // first word, start in the second; widened in one 64-bit step).
  u32_be deferred_flush_end;
  u32_be deferred_flush_start;
  // The stream strides (as stream_strides) the loaded vertex shader was
  // patched for.
  uint8_t loaded_strides[16];
  u64_be unknown_11696;  // the draw sets it to 0xFFFFFFFFFF000000 when it sends the bool and loop constants
  // The blend states as the library keeps them: the color and alpha blends
  // (source, operation, destination; 72-92) in blend_states; blending on (bit
  // 31) and separate alpha (bit 30) and render state 384 (bits 23-29) in
  // blend_enables.
  u32_be blend_states;
  u32_be blend_enables;
  u32_be scissor_enable;
  u32_be color_write_masks[4];  // render states 212-224
  u32_be depth_enable;          // render state 40
  u32_be stencil_enable;        // render state 108
  u32_be point_sprite_enable;   // render state 184
  u32_be unknown_11744;
  f32_be point_size;            // render state 176
  f32_be point_size_min;        // 180
  f32_be point_size_max;        // 188
  uint8_t unknown_11760[20];
  // The sampler states the fetch constants don't hold whole, a byte a sampler.
  uint8_t max_anisotropy[26];
  uint8_t max_mip_level[26];
  uint8_t min_mip_level[26];
  uint8_t z_filter[26];  // bit 0 mag, 1 min, 2 separate Z filtering
  u32_be render_state_228[4];
  u32_be high_precision_blend[4];  // render states 312-324
  uint8_t unknown_11916[148];
  // The declaration SetFVF makes from a flexible vertex format (the device's
  // own; CreateDevice sets FVF 2, a float3 position) and the format.
  VertexDeclarationHeader fvf_declaration;
  VertexElement fvf_elements[15];
  uint8_t unknown_12296[8];
  u32_be fvf;
  u32_be index_buffer;
  u32_be render_targets[4];
  u32_be depth_stencil;
  DeviceStream streams[16];
  u32_be unknown_12460;
  uint8_t stream_strides[16];  // a byte a stream: the stride / 4
  u32_be textures[26];
  DeviceViewport viewport;  // as clamped to the target
  DeviceRect scissor_rect;
  f32_be clip_planes[6][4];  // the user clip planes (a, b, c, d)
  u32_be pixel_shader;
  u32_be vertex_shader;
  u32_be output_mode;  // the output mode last sent (register 0x2208's low bits; device_flags::kSendOutputMode)
  u32_be unknown_12732;
  // The tiles the next commands draw to (two bits a tile, EndTiling's
  // resolves); 0 for all. Nonzero: the viewport isn't clamped to tiling's size.
  u32_be tile_select;
  u32_be tile_selected;  // 1 while tile_select names tiles
  u32_be unknown_12744;  // BeginTiling sets 2
  u32_be tiling_first_target;  // render target 0, or without one the depth surface
  // Tiling's render targets and depth surface (BeginTiling), compared with
  // the bound ones.
  u32_be tiling_targets[5];
  // BeginTiling's tiles (at most 15): each rectangle, and its left and top
  // rounded down to 32 pixels.
  u32_be tile_count;
  DeviceRect tile_rects[15];
  u32_be tile_origins[15][2];
  // The tiles' right and bottom edges, the largest of each.
  u32_be tiling_width;
  u32_be tiling_height;
  u32_be tiling_flags;  // BeginTiling's; bits 24-29 the processors EndTiling's interrupt goes to
  u32_be unknown_13148;
  // The clear BeginTiling was given, for EndTiling's resolves.
  f32_be tiling_clear_color[4];
  f32_be tiling_clear_z;
  u32_be tiling_clear_stencil;
  uint8_t unknown_13176[8];
  // While tiling: where the ring holds the recorded commands from (and its
  // wrap count); the ring mustn't pass it, and segments aren't kicked.
  u32_be recorded_start;
  u32_be recorded_wraps;
  // The command position and ring wrap count of the last fences written.
  u32_be fenced_write;
  u32_be fenced_wraps;
  // While tiling (device_flags::kTilingTargets): a record per draw command,
  // its place and the predicate words the GPU sets for each tile.
  DeviceRecordList predicated_draws;
  // Tiling's list for the GPU link (BeginTiling's tiles, EndTiling's marks),
  // and as it stood when tiling began.
  DeviceRecordList tiling_list;
  DeviceRecordList saved_tiling_list;
  // The command buffer's words when tiling began (command_write, command_end
  // and the ring's 13748, 13744, 13736, 13740).
  u32_be saved_ring[6];
  u32_be hang_callback;  // called with the GPU hang's report (none in SBX)
  u32_be wait_callback;  // told each timed wait's length (none in SBX)
  u32_be unknown_13292;
  // An inline draw begun (BeginVertices, BeginIndexedVertices): where the
  // command buffer goes on at EndVertices, its vertices' and indices' room
  // and their sizes in words.
  u32_be inline_end;
  u32_be inline_vertices;
  u32_be inline_indices;
  u32_be inline_vertex_words;
  u32_be inline_index_words;
  uint8_t unknown_13316[48];
  u32_be pending_vertex_shader;  // SetVertexShader's argument
  u32_be capture;  // a command capture's record (none in SBX)
  u32_be unknown_13372;
  // The ring's allocator (the library's sub_8229BAD8) and its object (the device).
  u32_be ring_allocator;
  u32_be ring_allocator_object;
  u32_be pending_block;  // the pending list's block in the command buffer
  // The list of resources waiting for a fence (address / 4 with the top
  // bit kept, and -1), filled from pending_write up to pending_end.
  u32_be pending_write;
  u32_be pending_end;
  // A capture's list of segments (extra_block's blocks).
  u32_be extra_block;
  u32_be extra_write;
  u32_be extra_end;
  // CreateDevice's present parameters (back buffer size, the front buffer's
  // format and color space, the scaler): its copy of PresentParameters
  // (device_create.h, 124 bytes) starts here and ends with scaler_parameters.
  u32_be back_buffer_width;
  u32_be back_buffer_height;
  uint8_t unknown_13416[36];
  u32_be present_flags;  // bit 0: keep the output height the display's
  uint8_t unknown_13456[4];
  u32_be present_interval;  // render state 380
  uint8_t unknown_13464[8];
  u32_be front_buffer_format;
  u32_be front_buffer_color_space;
  uint8_t unknown_13480[24];
  // The scaler parameters Swap was last given, the settings the display
  // shows, and the settings the next Swap sends (a video mode set).
  ScalerParameters scaler_parameters;
  ScalerSettings scaler_settings;
  ScalerSettings pending_scaler;
  // The buffers CreateDevice makes (unless the parameters say not to): the
  // depth surface, the front buffer texture and the back buffer.
  u32_be auto_depth_stencil;
  u32_be auto_front_buffer;
  u32_be auto_back_buffer;
  // The primary ring's and the ring's memory when CreateDevice allocated
  // them (0 when the parameters gave them).
  u32_be allocated_primary_ring;
  u32_be allocated_ring;
  // Swap's copy of the front buffer texture's header (52 bytes): its
  // resource words, then its fetch constant (word 1: the base address).
  u32_be front_buffer_header[7];
  u32_be front_buffer_fetch[6];
  // The primary ring (the kicks' indirect buffers): its words and mask.
  u32_be primary_ring;
  u32_be primary_mask;
  // The GPU link's ring (the command segments, and the room the clears',
  // resolves' and inline draws' data takes).
  DeviceRing ring;
  // The fences to wait for before a segment reuses each half of the ring.
  u32_be segment_fences[2];
  uint8_t present_lock[28];  // the critical section the tiling worker's present takes
  // The gamma ramp the display has (its piece form for the 10-bit float
  // front buffer).
  union {
    GammaRamp gamma_ramp;
    GammaRampPwl gamma_ramp_pwl;
  };
  u32_be vblank_callback;
  // The vertical blanks counted (the library's interrupt handler, which
  // SBX never registers), the count at the last present, the blanks the
  // present interval still waits for, and the interval callback's calls.
  u32_be vblank_count;
  u32_be presented_vblank;
  u32_be vblanks_to_wait;
  u32_be interval_callbacks;
  u32_be unknown_15352;  // the kernel's user setting 10 (category 3)
  // A debug monitor's requests at the present (bits 0x100, 0x400) and its
  // last answer.
  u32_be monitor_flags;
  u32_be monitor_answer;
  // Where commands go when the ring has no room (4800 bytes).
  u32_be spare_commands;
  uint8_t unknown_15368[4800];
  u32_be capture_object;  // a capture's object (virtual calls; none in SBX)
  u32_be unknown_20172;
  // The display as the kernel describes it (VdGetCurrentDisplayInformation):
  // its size, the width its picture fills and its color format.
  u32_be display_width;
  u32_be display_height;
  u32_be display_fill_width;
  u32_be display_color_format;
  u32_be display_address;  // the front buffer's address the display was last given
  u32_be unknown_20196;
  u32_be unknown_20200;
  u32_be unknown_20204;
  u32_be unknown_20208;  // a chain of blocks freed at the release (DeviceChain)
  u32_be present_count;  // the presents (Swap's statistics)
  // Time base ticks between the last two presents, and the last present's
  // time base (low word first).
  u32_be present_ticks;
  u32_be present_time_low;
  u32_be present_time_high;
  f32_be time_base_frequency;  // the time base's ticks a second
  f32_be time_base_scale;  // the time base's step in seconds
  u32_be unknown_20236;
  // Two counts the present moves to 20256 and 20260 and clears.
  u64_be unknown_20240;
  u64_be unknown_20248;
  u32_be unknown_20256;
  u32_be unknown_20260;
  // A ring of eight time stamps in the progress block (+64), written by the
  // GPU at each present while a debug monitor asks for them.
  u32_be stamp_read;
  u32_be stamp_write;
  u32_be stamps_on;
  // The performance counters a debug monitor reads: their three blocks, the
  // state (1 to start, 2 counting, 3 or 0 with the clocks' gating), the
  // block read and the block written, and the frame last read.
  u32_be counter_blocks[3];  // freed at the release (DeviceBlock)
  u32_be counter_state;
  u32_be counter_read;
  u32_be counter_write;
  u32_be counter_frame;
  u32_be swap_answer;  // the system command buffer's word 1 at the last Swap
  u32_be debug_callback;  // told each primary ring write (none in SBX)
  // CreateDevice's flags: bit 0 the second segment fence; bits 24-29 the
  // tiling worker's processors.
  u32_be creation_flags;
  uint8_t unknown_20316[36];

  // A register word by the GPU's register number.
  u32_be& Register(uint32_t number);
};
GUEST_OFFSET(DeviceObject, sent_shader_state, 56);
GUEST_OFFSET(DeviceObject, command_write, 80);
GUEST_OFFSET(DeviceObject, command_limit, 88);
GUEST_OFFSET(DeviceObject, render_state_setters, 96);
GUEST_OFFSET(DeviceObject, sampler_state_setters, 484);
GUEST_OFFSET(DeviceObject, render_state_getters, 564);
GUEST_OFFSET(DeviceObject, sampler_state_getters, 952);
GUEST_OFFSET(DeviceObject, fetch_constants, 1152);
GUEST_OFFSET(DeviceObject, float_constants, 1920);
GUEST_OFFSET(DeviceObject, bool_constants, 10112);
GUEST_OFFSET(DeviceObject, loop_constants, 10144);
GUEST_OFFSET(DeviceObject, registers_2000, 10272);
GUEST_OFFSET(DeviceObject, window_scissor, 10340);
GUEST_OFFSET(DeviceObject, registers_2100, 10348);
GUEST_OFFSET(DeviceObject, registers_2180, 10432);
GUEST_OFFSET(DeviceObject, registers_2200, 10452);
GUEST_OFFSET(DeviceObject, registers_2280, 10500);
GUEST_OFFSET(DeviceObject, registers_2300, 10584);
GUEST_OFFSET(DeviceObject, registers_2380, 10736);
GUEST_OFFSET(DeviceObject, command_end, 84);
GUEST_OFFSET(DeviceObject, reference_count, 92);
GUEST_OFFSET(DeviceObject, owner_thread, 10888);
GUEST_OFFSET(DeviceObject, progress_block, 10896);
GUEST_OFFSET(DeviceObject, current_fence, 10908);
GUEST_OFFSET(DeviceObject, pending_mask, 10912);
GUEST_OFFSET(DeviceObject, gpr_allocation, 10920);
GUEST_OFFSET(DeviceObject, backend_control, 10916);
GUEST_OFFSET(DeviceObject, flags, 10928);
GUEST_OFFSET(DeviceObject, interrupt_block, 10900);
GUEST_OFFSET(DeviceObject, link, 10932);
GUEST_OFFSET(DeviceObject, worker_processor, 11320);
GUEST_OFFSET(DeviceObject, workers, 11324);
GUEST_OFFSET(DeviceObject, vertex_declaration, 11664);
GUEST_OFFSET(DeviceObject, deferred_flush_end, 11672);
GUEST_OFFSET(DeviceObject, loaded_strides, 11680);
GUEST_OFFSET(DeviceObject, unknown_11696, 11696);
GUEST_OFFSET(DeviceObject, blend_states, 11704);
GUEST_OFFSET(DeviceObject, scissor_enable, 11712);
GUEST_OFFSET(DeviceObject, color_write_masks, 11716);
GUEST_OFFSET(DeviceObject, depth_enable, 11732);
GUEST_OFFSET(DeviceObject, point_size, 11748);
GUEST_OFFSET(DeviceObject, max_anisotropy, 11780);
GUEST_OFFSET(DeviceObject, max_mip_level, 11806);
GUEST_OFFSET(DeviceObject, min_mip_level, 11832);
GUEST_OFFSET(DeviceObject, z_filter, 11858);
GUEST_OFFSET(DeviceObject, render_state_228, 11884);
GUEST_OFFSET(DeviceObject, high_precision_blend, 11900);
GUEST_OFFSET(DeviceObject, index_buffer, 12308);
GUEST_OFFSET(DeviceObject, render_targets, 12312);
GUEST_OFFSET(DeviceObject, depth_stencil, 12328);
GUEST_OFFSET(DeviceObject, streams, 12332);
GUEST_OFFSET(DeviceObject, stream_strides, 12464);
GUEST_OFFSET(DeviceObject, textures, 12480);
GUEST_OFFSET(DeviceObject, viewport, 12584);
GUEST_OFFSET(DeviceObject, scissor_rect, 12608);
GUEST_OFFSET(DeviceObject, clip_planes, 12624);
GUEST_OFFSET(DeviceObject, pixel_shader, 12720);
GUEST_OFFSET(DeviceObject, vertex_shader, 12724);
GUEST_OFFSET(DeviceObject, output_mode, 12728);
GUEST_OFFSET(DeviceObject, tile_select, 12736);
GUEST_OFFSET(DeviceObject, tiling_first_target, 12748);
GUEST_OFFSET(DeviceObject, tiling_targets, 12752);
GUEST_OFFSET(DeviceObject, tile_count, 12772);
GUEST_OFFSET(DeviceObject, tile_rects, 12776);
GUEST_OFFSET(DeviceObject, tile_origins, 13016);
GUEST_OFFSET(DeviceObject, tiling_width, 13136);
GUEST_OFFSET(DeviceObject, tiling_flags, 13144);
GUEST_OFFSET(DeviceObject, tiling_clear_color, 13152);
GUEST_OFFSET(DeviceObject, tiling_clear_stencil, 13172);
GUEST_OFFSET(DeviceObject, recorded_start, 13184);
GUEST_OFFSET(DeviceObject, fenced_write, 13192);
GUEST_OFFSET(DeviceObject, predicated_draws, 13200);
GUEST_OFFSET(DeviceObject, tiling_list, 13220);
GUEST_OFFSET(DeviceObject, saved_tiling_list, 13240);
GUEST_OFFSET(DeviceObject, saved_ring, 13260);
GUEST_OFFSET(DeviceObject, inline_end, 13296);
GUEST_OFFSET(DeviceObject, inline_index_words, 13312);
GUEST_OFFSET(DeviceObject, pending_vertex_shader, 13364);
GUEST_OFFSET(DeviceObject, pending_write, 13388);
GUEST_OFFSET(DeviceObject, present_interval, 13460);
GUEST_OFFSET(DeviceObject, back_buffer_width, 13408);
GUEST_OFFSET(DeviceObject, present_flags, 13452);
GUEST_OFFSET(DeviceObject, front_buffer_format, 13472);
GUEST_OFFSET(DeviceObject, scaler_parameters, 13504);
GUEST_OFFSET(DeviceObject, scaler_settings, 13532);
GUEST_OFFSET(DeviceObject, pending_scaler, 13588);
GUEST_OFFSET(DeviceObject, auto_front_buffer, 13648);
GUEST_OFFSET(DeviceObject, gamma_ramp, 13796);
GUEST_OFFSET(DeviceObject, monitor_flags, 15356);
GUEST_OFFSET(DeviceObject, display_width, 20176);
GUEST_OFFSET(DeviceObject, display_address, 20192);
GUEST_OFFSET(DeviceObject, present_count, 20212);
GUEST_OFFSET(DeviceObject, present_time_low, 20220);
GUEST_OFFSET(DeviceObject, unknown_20240, 20240);
GUEST_OFFSET(DeviceObject, stamp_read, 20264);
GUEST_OFFSET(DeviceObject, counter_blocks, 20276);
GUEST_OFFSET(DeviceObject, swap_answer, 20304);
GUEST_OFFSET(DeviceObject, hang_callback, 13284);
GUEST_OFFSET(DeviceObject, capture, 13368);
GUEST_OFFSET(DeviceObject, ring_allocator, 13376);
GUEST_OFFSET(DeviceObject, extra_block, 13396);
GUEST_OFFSET(DeviceObject, front_buffer_header, 13664);
GUEST_OFFSET(DeviceObject, front_buffer_fetch, 13692);
GUEST_OFFSET(DeviceObject, primary_ring, 13716);
GUEST_OFFSET(DeviceObject, ring, 13724);
GUEST_OFFSET(DeviceObject, segment_fences, 13760);
GUEST_OFFSET(DeviceObject, vblank_callback, 15332);
GUEST_OFFSET(DeviceObject, vblank_count, 15336);
GUEST_OFFSET(DeviceObject, interval_callbacks, 15348);
GUEST_OFFSET(DeviceObject, spare_commands, 15364);
GUEST_OFFSET(DeviceObject, capture_object, 20168);
GUEST_OFFSET(DeviceObject, time_base_scale, 20232);
GUEST_OFFSET(DeviceObject, unknown_10880, 10880);
GUEST_OFFSET(DeviceObject, backend_control, 10916);
GUEST_OFFSET(DeviceObject, fvf_declaration, 12064);
GUEST_OFFSET(DeviceObject, fvf, 12304);
GUEST_OFFSET(DeviceObject, front_buffer_format, 13472);
GUEST_OFFSET(DeviceObject, auto_depth_stencil, 13644);
GUEST_OFFSET(DeviceObject, allocated_ring, 13660);
GUEST_OFFSET(DeviceObject, present_lock, 13768);
GUEST_OFFSET(DeviceObject, unknown_15352, 15352);
GUEST_OFFSET(DeviceObject, display_width, 20176);
GUEST_OFFSET(DeviceObject, unknown_20208, 20208);
GUEST_OFFSET(DeviceObject, time_base_frequency, 20228);
GUEST_OFFSET(DeviceObject, debug_callback, 20308);
GUEST_OFFSET(DeviceObject, creation_flags, 20312);
GUEST_SIZE(DeviceObject, 20352);

}  // namespace renderer::device
