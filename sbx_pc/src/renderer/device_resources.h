// renderer::device's resource calls: the graphics library's resource
// objects (textures, surfaces, vertex buffers, vertex declarations) made,
// counted, locked and destroyed as the library does it, written into the same
// guest objects; the texture queries; GPU tile memory; and the device's
// record of each object (the renderer's handle, keyed by the guest object,
// with its locks). With --native_device the library's resource entry points
// run these (renderer/resource_hooks.cpp); with --device_compare each object
// made and each query answered is also done by the library's own code in
// scratch memory and compared word by word, and each unlock's count checked
// against the record's.
//
// The objects stay in guest memory: the game and the library's draw code
// read them.

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace renderer::device {

using guest::Guest;
using guest::u32_be;

// The kind in the low four bits of a resource's first word.
enum class ResourceKind : uint32_t {
  kVertexBuffer = 1,
  kIndexBuffer = 2,
  kTexture = 3,
  kSurface = 4,
  kVertexDeclaration = 5,
  kVertexShader = 6,
  kPixelShader = 7,
  // The library's next two kinds by their numbers (its constant buffers and
  // command buffers, as the order suggests; the game doesn't make them).
  kConstantBuffer = 8,
  kCommandBuffer = 9,
};

// What ResourceType answers (the library's resource types).
namespace resource_type {
constexpr uint32_t kVertexBuffer = 1, kIndexBuffer = 2, kTexture = 3, kSurface = 4;
constexpr uint32_t kTextureSurface = 16;  // a surface of a texture's level
constexpr uint32_t kVolumeTexture = 17, kCubeTexture = 18, kArrayTexture = 19;
constexpr uint32_t kLineTexture = 20;
}  // namespace resource_type

// The first words of every resource object.
struct ResourceHeader {
  // Bits 0-3 the kind (ResourceKind); 8-11 the locks held (Lock adds 0x100);
  // 20 set by the device's creation calls, 21 and 22 from the usage (21:
  // cached memory); 30 a surface of a texture (its parent at +24); 31 a
  // surface with tile memory.
  u32_be flags;
  u32_be reference_count;
  u32_be fence;       // the GPU's last use; 0 when made
  u32_be read_fence;  // what a read-only lock waits for
  u32_be unknown_16;
  // The data written through locks since the last unlock, in 128-byte lines
  // from the base address: the first line in bits 16-31, the line past the
  // last in bits 0-15; kFlushRangeEmpty when none.
  u32_be base_flush;
};
GUEST_SIZE(ResourceHeader, 24);
GUEST_OFFSET(ResourceHeader, read_fence, 12);
GUEST_OFFSET(ResourceHeader, base_flush, 20);

constexpr uint32_t kResourceKindMask = 0xF;
constexpr uint32_t kLockCountMask = 0xF00, kOneLock = 0x100;
constexpr uint32_t kFlagMadeByDevice = 0x00100000;
constexpr uint32_t kFlagCachedMemory = 0x00200000;
constexpr uint32_t kFlagChildSurface = 0x40000000;  // +24 is the parent texture
constexpr uint32_t kFlagTileMemory = 0x80000000;
constexpr uint32_t kFlushRangeEmpty = 0xFFFF0000;

// A texture: the header and the texture fetch constant SetTexture copies
// (fetch[0..5]: GPU fetch constant words 0-5).
struct TextureHeader : ResourceHeader {
  u32_be mip_flush;  // as base_flush, from the mip address
  // 0: type 2, the format's sign bits (2-9), the address modes (10-21), the
  //    pitch / 32 (22-30), tiled (31).
  // 1: the format (0-5), endianness (6-7), an array texture (10), the base
  //    address (12-31).
  // 2: the size, by dimension.
  // 3: the format's swizzle (0-12), exponent bias (13-18), the filters
  //    (19-30, the sampler states'), border (31).
  // 4: the mip levels (6-9: count - 1) and the sampler states' bits.
  // 5: the sampler states' bits (0-8), the dimension (9-10), packed mips
  //    (11), the mip address (12-31).
  u32_be fetch[6];
};
GUEST_SIZE(TextureHeader, 52);
GUEST_OFFSET(TextureHeader, fetch, 28);

// A surface (render target or depth stencil buffer) in GPU tile memory.
struct SurfaceHeader : ResourceHeader {
  // The GPU's surface info: the tile row (pitch in pixels, 0-13) and the
  // multisampling mode with the padded width (16-31). A surface of a
  // texture's level (kFlagChildSurface) keeps its texture here instead.
  u32_be surface_info;
  // Color or depth info: the tile memory base (0-11) and format bits. A
  // surface of a texture's level: the level (28-31) and face (22-27).
  u32_be info;
  // A depth surface's hi-stencil word (the register SetDepthStencilSurface
  // loads); 0 for color.
  u32_be hi_stencil;
  u32_be size;  // (width - 1) in bits 18-31, (height - 1) in bits 3-17
  u32_be format;
  u32_be tile_bytes;
};
GUEST_SIZE(SurfaceHeader, 48);
GUEST_OFFSET(SurfaceHeader, info, 28);
GUEST_OFFSET(SurfaceHeader, hi_stencil, 32);
GUEST_OFFSET(SurfaceHeader, tile_bytes, 44);

// A vertex buffer's header (made in place by FillVertexBufferHeader).
struct VertexBufferHeader : ResourceHeader {
  u32_be address;  // the data's address | 3 (endianness)
  u32_be size;     // the length (bits 2-25) | 2 (the fetch constant's type)
};
GUEST_SIZE(VertexBufferHeader, 32);

// The resources whose data is one block at +24 (index buffers, constant
// buffers; shaders are game::VertexShader and game::PixelShader).
struct DataResourceHeader : ResourceHeader {
  u32_be data;
};
GUEST_SIZE(DataResourceHeader, 28);

// A command buffer: its memory, or a callback that frees it.
struct CommandBufferHeader : ResourceHeader {
  uint8_t unknown_24[124];
  u32_be memory;  // 0: free_callback frees it
  u32_be unknown_152;
  u32_be free_context;
  uint8_t unknown_160[8];
  u32_be free_callback;
};
GUEST_SIZE(CommandBufferHeader, 172);
GUEST_OFFSET(CommandBufferHeader, memory, 148);
GUEST_OFFSET(CommandBufferHeader, free_context, 156);
GUEST_OFFSET(CommandBufferHeader, free_callback, 168);

// A vertex declaration; its elements follow (12 bytes each, the game's list
// without its end marker).
struct VertexDeclarationHeader : ResourceHeader {
  u32_be element_count;
  u32_be last_stream;      // the highest stream an element reads
  uint8_t streams_used[16];  // 0xFF for each stream an element reads
  // The id the vertex shaders patched for it keep (VertexShader::unknown_24);
  // 0 when made, given at its first patch.
  u32_be id;
};
GUEST_SIZE(VertexDeclarationHeader, 52);
GUEST_OFFSET(VertexDeclarationHeader, streams_used, 32);
GUEST_OFFSET(VertexDeclarationHeader, id, 48);

// A vertex element as the game lists them (the D3D9 layout); stream 0xFF
// ends the list.
struct VertexElement {
  guest::u16_be stream;
  guest::u16_be offset;
  u32_be type;
  uint8_t method, usage, usage_index, unknown_11;
};
GUEST_SIZE(VertexElement, 12);

// --- Texture layout (the library's texture code) ---

// The texel block of a format (its low six bits): width and height.
struct FormatBlock {
  uint32_t width = 1, height = 1;
};
FormatBlock BlockOf(uint32_t format);

// The number of mip levels down to 1x1 for the size (less the border on each
// side).
uint32_t TextureLevelCount(uint32_t width, uint32_t height, uint32_t depth, uint32_t border);

// One level's bytes: its width, height and depth padded to the GPU's tiles
// in place. `bits_per_texel` of the format; `dimension` 0-3 (1D, 2D, 3D,
// cube); `linear` the format's linear bit.
uint32_t TextureLevelBytes(uint32_t& width, uint32_t& height, uint32_t& depth,
                           uint32_t bits_per_texel, uint32_t format, uint32_t dimension,
                           uint32_t linear);

struct TextureSizes {
  uint32_t levels = 0;     // the count asked for, or down to the smallest
  uint32_t pitch = 0;      // the base level's padded width
  uint32_t base_bytes = 0;
  uint32_t mip_bytes = 0;  // the other levels
};
// The bytes of a texture's base level and mip levels.
TextureSizes TextureLayout(uint32_t width, uint32_t height, uint32_t depth, uint32_t levels,
                           uint32_t format, uint32_t dimension, uint32_t linear,
                           uint32_t packed_mips, uint32_t border, uint32_t pitch_bytes);

// What a texture header is made from.
struct TextureDescription {
  uint32_t type = resource_type::kTexture;  // 3, 17-20 (resource_type)
  uint32_t width = 0, height = 0, depth = 1;
  uint32_t levels = 0;  // 0: down to 1x1
  uint32_t usage = 0;
  uint32_t format = 0;
  uint32_t packed_mips = 2;  // 0 or 1, or 2: when there is more than one level
  uint32_t border = 0;
  uint32_t exponent_bias = 0;
  uint32_t pitch_bytes = 0;  // 0: from the width
};
// TextureHeader::Set: the header's common words and fetch constant (keeping
// the words' bits the sampler states own). Returns the base and mip bytes
// (levels and pitch as TextureLayout gives them).
TextureSizes SetTextureHeader(TextureHeader* header, const TextureDescription& description);
// Only the types above are made; the library's answer for others depends on
// its stack.
bool TextureTypeKnown(uint32_t type);

// Device::CreateTexture: the header and its memory (base and mip levels);
// 0 when memory runs out.
uint32_t CreateTexture(Guest& g, const TextureDescription& description);

// XGSetTextureHeaderEx: a texture header for memory the caller owns, built
// on the stack and copied to `header` (when not 0); the base and mip bytes
// to `base_bytes_out` and `mip_bytes_out` (when not 0). `mip_address`
// 0xFFFFFFFF: right after the base level. Returns the total bytes.
struct TextureHeaderPlacement {
  uint32_t base_address = 0, mip_address = 0;
  uint32_t header = 0, base_bytes_out = 0, mip_bytes_out = 0;
};
uint32_t FillTextureHeader(Guest& g, const TextureDescription& description,
                           const TextureHeaderPlacement& placement);

// XGSetVertexBufferHeader: a vertex buffer's header in place.
void FillVertexBufferHeader(VertexBufferHeader* header, uint32_t length, uint32_t usage,
                            uint32_t offset);

// Device::CreateVertexDeclaration: from the game's element list; 0 when
// memory runs out.
uint32_t CreateVertexDeclaration(Guest& g, uint32_t elements);

// The parameters a surface can be made with (D3DSURFACE_PARAMETERS).
struct SurfaceParameters {
  u32_be base;  // in tile memory
  u32_be hi_stencil_base;
  u32_be color_exponent_bias;
};
GUEST_SIZE(SurfaceParameters, 12);

struct SurfaceSizes {
  uint32_t tiles = 0;          // tile memory (5,120-byte tiles)
  uint32_t hi_stencil_tiles = 0;
};
// SurfaceHeader::Set.
SurfaceSizes SetSurfaceHeader(Guest& g, SurfaceHeader* header, uint32_t width, uint32_t height,
                              uint32_t format, uint32_t multisample,
                              const SurfaceParameters* parameters);
// Device::CreateSurface: the header and, without parameters, its tile
// memory; 0 when either runs out.
uint32_t CreateSurface(Guest& g, uint32_t width, uint32_t height, uint32_t format,
                       uint32_t multisample, uint32_t parameters);

// Resource::GetType.
uint32_t ResourceType(const ResourceHeader* resource);
// Resource::AddRef: a surface of a texture holds its texture too. Returns
// the new count.
uint32_t AddRef(ResourceHeader* resource);
// Resource::Release: the last reference destroys the object (and lets go
// of a surface's texture). Returns the new count.
uint32_t Release(Guest& g, ResourceHeader* resource);
// Resource::Destroy: waits for the GPU's last use, frees the object's data
// (by kind) and the object.
void Destroy(Guest& g, ResourceHeader* resource);

// --- Texture queries ---

// A texture's size from its fetch constant, border included.
struct TextureSize {
  uint32_t width = 0, height = 0, depth = 0;
};
TextureSize TextureDimensions(const TextureHeader* texture);
// The format word the texture was made with (from its fetch constant).
uint32_t TextureFormat(const TextureHeader* texture);

// A level's size (border included), its padded row bytes and its bytes.
struct LevelLayout {
  uint32_t width = 0, height = 0, depth = 0;
  uint32_t row_bytes = 0, bytes = 0;
};
LevelLayout TextureLevelLayout(const TextureHeader* texture, uint32_t level);

// What GetLevelDesc and GetDesc answer (D3DSURFACE_DESC).
struct SurfaceDescription {
  u32_be format;
  u32_be type;  // resource_type
  u32_be usage;
  u32_be pool;
  u32_be multisample;
  u32_be multisample_quality;
  u32_be width;
  u32_be height;
};
GUEST_SIZE(SurfaceDescription, 32);
// Texture::GetLevelDesc.
void DescribeTextureLevel(const TextureHeader* texture, uint32_t level,
                          SurfaceDescription* description);
// Surface::GetDesc.
void DescribeSurface(const SurfaceHeader* surface, SurfaceDescription* description);

// Where a mip level inside the packed tail sits (the levels of 16 texels
// and less share one tile): its offset in blocks across and down, its
// slice, and its byte offset.
struct PackedMipPlace {
  uint32_t blocks_across = 0, blocks_down = 0, slice = 0;
  uint32_t offset = 0;
};
PackedMipPlace PackedMipOffset(uint32_t tail_level, uint32_t width, uint32_t height,
                               uint32_t depth, uint32_t row_bytes, uint32_t slice_bytes,
                               uint32_t format);

// Where a face's level sits in memory and its layout.
struct LevelPlace {
  uint32_t address = 0;
  uint32_t row_bytes = 0, slice_bytes = 0, level_bytes = 0;
  uint32_t tail_offset = 0;  // inside the packed tail; 0 outside it
  uint32_t width = 0, height = 0, depth = 0;  // border included
};
LevelPlace TextureLevelPlace(const TextureHeader* texture, uint32_t face, uint32_t level);

// Texture::GetSurfaceLevel: a surface object for a level of the texture
// (holding a reference to it); 0 when memory runs out.
uint32_t TextureSurfaceLevel(Guest& g, uint32_t texture, uint32_t level);

// --- Locks ---

// What LockRect answers (D3DLOCKED_RECT).
struct LockedRect {
  u32_be pitch;
  u32_be bits;
};
GUEST_SIZE(LockedRect, 8);
// The area asked for (a RECT; only its left and top are read).
struct LockArea {
  u32_be left, top, right, bottom;
};
GUEST_SIZE(LockArea, 16);

// Lock flags as the library reads them.
constexpr uint32_t kLockNoFlushRange = 0x1;   // the written range isn't kept
constexpr uint32_t kLockNoGpuFlush = 0x2;     // no GPU cache flush
constexpr uint32_t kLockReadOnly = 0x10;      // waits on the read fence, cached view
constexpr uint32_t kLockReadFence = 0x1000;   // waits on the read fence

// Resource::Lock: waits for the GPU, flushes the GPU's caches over the
// range (or leaves it for the owning thread), widens the resource's flush
// range and counts the lock. `command_word` goes into the flush commands.
// Returns the address to write through.
uint32_t Lock(Guest& g, ResourceHeader* resource, uint32_t wait_reason, uint32_t level,
              uint32_t base_address, uint32_t mip_address, uint32_t address, uint32_t bytes,
              uint32_t flags, uint32_t command_word);
// Resource::Unlock: drops a lock; the last one empties the flush ranges.
// Returns the start of the last range emptied, else the resource (what the
// original leaves in its answer).
uint32_t Unlock(ResourceHeader* resource, uint32_t base_address, uint32_t mip_address);

// A locked face level: the address, the pitch (rows of blocks), the
// level's slice bytes and its offset inside the packed tail.
struct LockedLevel {
  uint32_t address = 0, pitch = 0, slice_bytes = 0, tail_offset = 0;
  uint32_t lock_answer = 0;  // what Lock returned
};
LockedLevel LockTextureLevel(Guest& g, TextureHeader* texture, uint32_t face, uint32_t level,
                             uint32_t flags);
// Texture::LockRect for a face: the locked rect for the area (0: all).
// Returns what Lock returned.
uint32_t LockTextureRect(Guest& g, TextureHeader* texture, uint32_t face, uint32_t level,
                         LockedRect* locked, const LockArea* area, uint32_t flags);
// Surface::LockRect and UnlockRect for a surface of a texture's level.
uint32_t LockSurfaceRect(Guest& g, SurfaceHeader* surface, LockedRect* locked,
                         const LockArea* area, uint32_t flags);
uint32_t UnlockSurfaceRect(SurfaceHeader* surface);

// The device's range of GPU addresses to flush, kept for the thread that
// owns the device when another thread locks: widened to take [start, end).
void WidenDeferredFlush(uint32_t range, uint32_t start, uint32_t end);

// --- GPU tile memory (render targets and depth buffers) ---

// The allocator: a bit per tile (set: used), behind a critical section.
struct TileMemoryMap {
  uint8_t lock[28];  // the critical section
  u32_be free_tiles;
  u32_be used[192];  // the first tile in each word's top bit
  u32_be end_marker;  // 0x55555555: ends the scans
};
GUEST_SIZE(TileMemoryMap, 804);
GUEST_OFFSET(TileMemoryMap, used, 32);
GUEST_OFFSET(TileMemoryMap, end_marker, 800);

// TileMemory::Allocate: the smallest run of free tiles that holds `count`.
// Writes the base (0xFFFFFFFF when none) unless the map couldn't be made.
bool AllocateTiles(Guest& g, uint32_t count, u32_be* base_out);
// TileMemory::Free.
void FreeTiles(Guest& g, uint32_t base, uint32_t count);
// The next run of free tiles from `position` (moved to its start); its
// length, 0 when none is left.
uint32_t NextFreeTiles(uint32_t map, u32_be* position);
// Marks tiles [start, end) used or free.
void MarkTiles(uint32_t map, uint32_t start, uint32_t end, bool used);

// --- The device's records ---

// What the device knows of a resource it made.
struct ResourceRecord {
  ResourceKind kind = ResourceKind::kTexture;
  uint32_t words[13] = {};  // the object's words as made (and as the device changes them)
  uint32_t locks = 0;       // locks held, after the device's last Lock or Unlock
};
// The record for a guest object; false when the device didn't make it.
bool FindResource(uint32_t object, ResourceRecord& record);
// How many objects the device holds.
uint32_t ResourceCount();

// --- Compares with the library (--device_compare) ---

// Each runs the library's own code on a copy in scratch memory with the same
// arguments and logs the words that differ from the device's object.
void CompareTextureHeader(Guest& g, uint32_t header, const TextureDescription& description,
                          const TextureSizes& sizes, const uint8_t before[52]);
void CompareFilledTextureHeader(Guest& g, const TextureDescription& description,
                                const TextureHeaderPlacement& placement, uint32_t total,
                                const uint8_t* header_written);
void CompareVertexBufferHeader(Guest& g, uint32_t header, uint32_t length, uint32_t usage,
                               uint32_t offset);
void CompareSurfaceHeader(Guest& g, uint32_t header, uint32_t width, uint32_t height,
                          uint32_t format, uint32_t multisample, uint32_t parameters,
                          const SurfaceSizes& sizes, const uint8_t before[48]);
void CompareTextureLevelDescription(Guest& g, uint32_t texture, uint32_t level,
                                    const SurfaceDescription& ours);
void CompareSurfaceDescription(Guest& g, uint32_t surface, const SurfaceDescription& ours);
void CompareTextureLevelPlace(Guest& g, uint32_t texture, uint32_t face, uint32_t level,
                              const LevelPlace& ours);
// The record's lock count against the object's (after an Unlock).
void CompareLocks(uint32_t object);
bool CompareOn();

// For the device's summary line: resources compared and differing since the
// last call.
void TakeResourceCounts(uint64_t& compared, uint64_t& differing);

}  // namespace renderer::device
