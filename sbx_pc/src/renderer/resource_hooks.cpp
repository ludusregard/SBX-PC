// The graphics library's resource entry points (textures, surfaces, vertex
// buffers, vertex declarations, reference counts, destruction, the texture
// queries and locks, GPU tile memory and the layout code under them), run
// through renderer::device (device_resources.h). The adapters only take the
// arguments (registers, and the stack words past the eighth).

#include "renderer/resource_hooks.h"

#include "renderer/device_resources.h"

#include "base/settings.h"

#include <cstring>

namespace {

using guest::At;
using guest::u32_be;
namespace device = renderer::device;

// The caller's frame: arguments past the eighth from +80, a doubleword each
// (the low word holds a 32-bit argument).
struct CallerFrame {
  uint8_t linkage[80];
  struct {
    u32_be high;
    u32_be value;
  } arguments[8];
};
static_assert(sizeof(CallerFrame) == 144);

const CallerFrame* Caller(uint32_t stack_pointer) { return At<CallerFrame>(stack_pointer); }

}  // namespace

#define SBX_DEVICE_RESOURCE_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                   \
  guest::Guest g(ctx, base);

// --- Texture layout ---

// The format's texel block: r3 the format, r4 and r5 the width and height out.
extern "C" GUEST_FUNC(sub_822A19F8) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A19F8)
  const device::FormatBlock block = device::BlockOf(ctx.r3.u32);
  *At<u32_be>(ctx.r4.u32) = block.width;
  *At<u32_be>(ctx.r5.u32) = block.height;
}

// TextureLayout::LevelCount: r3-r5 the size, r6 the border.
extern "C" GUEST_FUNC(sub_822A1B18) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A1B18)
  ctx.r3.u64 = device::TextureLevelCount(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

// TextureLayout::LevelBytes: r3-r5 the width, height and depth (padded in
// place), r6 the bits per texel, r7 the format, r8 the dimension, r9 linear.
extern "C" GUEST_FUNC(sub_822A1BA0) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A1BA0)
  u32_be* width = At<u32_be>(ctx.r3.u32);
  u32_be* height = At<u32_be>(ctx.r4.u32);
  u32_be* depth = At<u32_be>(ctx.r5.u32);
  uint32_t w = *width, h = *height, d = *depth;
  const uint32_t bytes = device::TextureLevelBytes(w, h, d, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32,
                                                   ctx.r9.u32);
  *width = w;
  *height = h;
  *depth = d;
  ctx.r3.u64 = bytes;
}

// TextureLayout::Sizes: r3-r5 the size, r6 the levels, r7 the format, r8 the
// dimension, r9 linear, r10 packed mips; on the stack the border, the pitch
// in bytes and where the pitch, base bytes and mip bytes go. Returns the levels.
extern "C" GUEST_FUNC(sub_822A1CB0) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A1CB0)
  const CallerFrame* caller = Caller(ctx.r1.u32);
  const device::TextureSizes sizes =
      device::TextureLayout(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32,
                            ctx.r9.u32, ctx.r10.u32, caller->arguments[0].value,
                            caller->arguments[2].value);
  *At<u32_be>(caller->arguments[3].value) = sizes.pitch;
  *At<u32_be>(caller->arguments[4].value) = sizes.base_bytes;
  *At<u32_be>(caller->arguments[5].value) = sizes.mip_bytes;
  ctx.r3.u64 = sizes.levels;
}

// TextureHeader::Set: r3 the type, r4-r6 the size, r7 the levels, r8 the
// usage, r9 the format, r10 packed mips; on the stack the border, the
// exponent bias, the pitch, the header and where its base and mip bytes go.
extern "C" GUEST_FUNC(sub_822A2BF0) {
  GUEST_FUNC_PROLOGUE();
  if (!device::TextureTypeKnown(ctx.r3.u32)) {
    // Flag off, or a type no texture of the game has.
    ::guest::NoNativeFunction(ctx, "sub_822A2BF0");
    return;
  }
  guest::Guest g(ctx, base);
  const CallerFrame* caller = Caller(ctx.r1.u32);
  device::TextureDescription d;
  d.type = ctx.r3.u32;
  d.width = ctx.r4.u32;
  d.height = ctx.r5.u32;
  d.depth = ctx.r6.u32;
  d.levels = ctx.r7.u32;
  d.usage = ctx.r8.u32;
  d.format = ctx.r9.u32;
  d.packed_mips = ctx.r10.u32;
  d.border = caller->arguments[0].value;
  d.exponent_bias = caller->arguments[1].value;
  d.pitch_bytes = caller->arguments[2].value;
  const uint32_t header = caller->arguments[3].value;
  const uint32_t base_out = caller->arguments[4].value;
  const uint32_t mip_out = caller->arguments[5].value;
  uint8_t before[sizeof(device::TextureHeader)];
  std::memcpy(before, At<uint8_t>(header), sizeof before);
  const device::TextureSizes sizes = device::SetTextureHeader(At<device::TextureHeader>(header), d);
  *At<u32_be>(base_out) = sizes.base_bytes;
  *At<u32_be>(mip_out) = sizes.mip_bytes;
}

// --- Textures ---

// Device::CreateTexture. A type no texture of the game has stops the game.
uint32_t renderer::device::CreateTextureOfType(guest::Guest& g, uint32_t width, uint32_t height,
                                               uint32_t depth, uint32_t levels, uint32_t usage,
                                               uint32_t format, uint32_t pool, uint32_t type) {
  if (!TextureTypeKnown(type)) {
    ::guest::NoNativeFunction(g.ctx, "sub_822A32F0");
  }
  TextureDescription d;
  d.width = width;
  d.height = height;
  d.depth = depth;
  d.levels = levels;
  d.usage = usage;
  d.format = format;
  d.type = type;
  return CreateTexture(g, d);
}

// r3-r5 the size, r6 the levels, r7 the usage, r8 the format, r9 the pool,
// r10 the type.
extern "C" GUEST_FUNC(sub_822A32F0) {
  GUEST_FUNC_PROLOGUE();
  guest::Guest g(ctx, base);
  ctx.r3.u64 = device::CreateTextureOfType(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                           ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32);
}

// XGSetTextureHeaderEx: r3-r5 the size, r6 the levels, r7 the usage, r8 the
// format, r9 packed mips, r10 the border; on the stack the exponent bias,
// the base and mip addresses, the pitch, the type, the header and where its
// base and mip bytes go. Returns the bytes.
extern "C" GUEST_FUNC(sub_82354858) {
  GUEST_FUNC_PROLOGUE();
  const CallerFrame* caller = Caller(ctx.r1.u32);
  if (!device::TextureTypeKnown(caller->arguments[4].value)) {
    // Flag off, or a type no texture of the game has.
    ::guest::NoNativeFunction(ctx, "sub_82354858");
    return;
  }
  guest::Guest g(ctx, base);
  device::TextureDescription d;
  d.width = ctx.r3.u32;
  d.height = ctx.r4.u32;
  d.depth = ctx.r5.u32;
  d.levels = ctx.r6.u32;
  d.usage = ctx.r7.u32;
  d.format = ctx.r8.u32;
  d.packed_mips = ctx.r9.u32;
  d.border = ctx.r10.u32;
  d.exponent_bias = caller->arguments[0].value;
  d.pitch_bytes = caller->arguments[3].value;
  d.type = caller->arguments[4].value;
  device::TextureHeaderPlacement placement;
  placement.base_address = caller->arguments[1].value;
  placement.mip_address = caller->arguments[2].value;
  placement.header = caller->arguments[5].value;
  placement.base_bytes_out = caller->arguments[6].value;
  placement.mip_bytes_out = caller->arguments[7].value;
  ctx.r3.u64 = device::FillTextureHeader(g, d, placement);
}

// XGSetTextureHeader: a 2D texture's header. The exponent bias is 0.
uint32_t renderer::device::SetTextureHeader(guest::Guest& g, uint32_t width, uint32_t height,
                                            uint32_t levels, uint32_t usage, uint32_t format,
                                            uint32_t exponent_bias, uint32_t base_address,
                                            uint32_t mip_address, uint32_t pitch, uint32_t header,
                                            uint32_t base_bytes_out, uint32_t mip_bytes_out) {
  TextureDescription d;
  d.width = width;
  d.height = height;
  d.depth = 1;
  d.levels = levels;
  d.usage = usage;
  d.format = format;
  d.packed_mips = 2;
  d.border = 0;
  d.exponent_bias = 0;
  d.pitch_bytes = pitch;
  d.type = resource_type::kTexture;
  TextureHeaderPlacement placement;
  placement.base_address = base_address;
  placement.mip_address = mip_address;
  placement.header = header;
  placement.base_bytes_out = base_bytes_out;
  placement.mip_bytes_out = mip_bytes_out;
  return FillTextureHeader(g, d, placement);
}

// r3 and r4 the size, r5 the levels, r6 the usage, r7 the format, r8 the
// exponent bias, r9 and r10 the base and mip addresses; on the stack the
// pitch, the header and where its base and mip bytes go.
extern "C" GUEST_FUNC(sub_82354A58) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_82354A58)
  const CallerFrame* caller = Caller(ctx.r1.u32);
  ctx.r3.u64 = device::SetTextureHeader(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                        ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32,
                                        caller->arguments[0].value, caller->arguments[1].value,
                                        caller->arguments[2].value, caller->arguments[3].value);
}

// --- Vertex buffers and declarations ---

// XGSetVertexBufferHeader: r3 the length, r4 the usage, r6 the data's
// offset, r7 the header.
extern "C" GUEST_FUNC(sub_823547C8) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_823547C8)
  const uint32_t length = ctx.r3.u32, usage = ctx.r4.u32, offset = ctx.r6.u32;
  const uint32_t header = ctx.r7.u32;
  device::FillVertexBufferHeader(At<device::VertexBufferHeader>(header), length, usage, offset);
}

// Device::CreateVertexDeclaration: r3 the elements.
extern "C" GUEST_FUNC(sub_822A5F28) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A5F28)
  ctx.r3.u64 = device::CreateVertexDeclaration(g, ctx.r3.u32);
}

// The shader code's data cache flush after a shader is written: nothing to
// do on the PC (the GPU reads the code through the renderer).
void renderer::device::FlushShaderCode(uint32_t start, uint32_t end) {}

extern "C" GUEST_FUNC(sub_822A95C8) {
  GUEST_FUNC_PROLOGUE();
  device::FlushShaderCode(ctx.r3.u32, ctx.r4.u32);
}

// --- Surfaces ---

// SurfaceHeader::Set: r3 and r4 the size, r5 the format, r6 the
// multisampling, r7 the parameters, r8 the header, r9 and r10 where its tile
// and hi-stencil tile counts go.
extern "C" GUEST_FUNC(sub_822A2EF8) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A2EF8)
  const uint32_t width = ctx.r3.u32, height = ctx.r4.u32, format = ctx.r5.u32;
  const uint32_t multisample = ctx.r6.u32, parameters = ctx.r7.u32, header = ctx.r8.u32;
  const uint32_t tiles_out = ctx.r9.u32, hi_stencil_out = ctx.r10.u32;
  uint8_t before[sizeof(device::SurfaceHeader)];
  std::memcpy(before, At<uint8_t>(header), sizeof before);
  const device::SurfaceSizes sizes =
      device::SetSurfaceHeader(g, At<device::SurfaceHeader>(header), width, height, format,
                               multisample, At<device::SurfaceParameters>(parameters));
  *At<u32_be>(tiles_out) = sizes.tiles;
  *At<u32_be>(hi_stencil_out) = sizes.hi_stencil_tiles;
}

// Device::CreateSurface: r3 and r4 the size, r5 the format, r6 the
// multisampling, r7 the parameters (0: its own tile memory).
extern "C" GUEST_FUNC(sub_822A3410) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A3410)
  ctx.r3.u64 =
      device::CreateSurface(g, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
}

// --- References ---

// Resource::GetType: r3 the resource.
extern "C" GUEST_FUNC(sub_822A3788) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A3788)
  (void)g;
  ctx.r3.u64 = device::ResourceType(At<device::ResourceHeader>(ctx.r3.u32));
}

// Resource::AddRef: r3 the resource.
extern "C" GUEST_FUNC(sub_822A3D58) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A3D58)
  (void)g;
  ctx.r3.u64 = device::AddRef(At<device::ResourceHeader>(ctx.r3.u32));
}

// Resource::Release: r3 the resource.
extern "C" GUEST_FUNC(sub_822A3DB8) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A3DB8)
  ctx.r3.u64 = device::Release(g, At<device::ResourceHeader>(ctx.r3.u32));
}

// Resource::Destroy: r3 the resource.
extern "C" GUEST_FUNC(sub_822A3818) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A3818)
  device::Destroy(g, At<device::ResourceHeader>(ctx.r3.u32));
}

// --- Texture queries ---

// The texture's size: r3 the texture, r4-r6 where its width, height and
// depth go.
extern "C" GUEST_FUNC(sub_822A1930) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A1930)
  (void)g;
  const device::TextureSize size = device::TextureDimensions(At<device::TextureHeader>(ctx.r3.u32));
  *At<u32_be>(ctx.r4.u32) = size.width;
  *At<u32_be>(ctx.r5.u32) = size.height;
  *At<u32_be>(ctx.r6.u32) = size.depth;
}

// Texture::Format: r3 the texture. Returns the format word.
extern "C" GUEST_FUNC(sub_822A1A90) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A1A90)
  (void)g;
  ctx.r3.u64 = device::TextureFormat(At<device::TextureHeader>(ctx.r3.u32));
}

// The level's layout: r3 the texture, r4 the level, r5-r9 where its width,
// height, depth, row bytes and bytes go.
extern "C" GUEST_FUNC(sub_822A2180) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A2180)
  (void)g;
  const device::LevelLayout layout =
      device::TextureLevelLayout(At<device::TextureHeader>(ctx.r3.u32), ctx.r4.u32);
  *At<u32_be>(ctx.r5.u32) = layout.width;
  *At<u32_be>(ctx.r6.u32) = layout.height;
  *At<u32_be>(ctx.r7.u32) = layout.depth;
  *At<u32_be>(ctx.r8.u32) = layout.row_bytes;
  *At<u32_be>(ctx.r9.u32) = layout.bytes;
}

// Texture::GetLevelDesc: returns the level's type.
uint32_t renderer::device::GetTextureLevelDesc(const TextureHeader* texture, uint32_t level,
                                               SurfaceDescription* description) {
  DescribeTextureLevel(texture, level, description);
  return description->type;
}

// Texture::GetLevelDesc: r3 the texture, r4 the level, r5 the description.
// Leaves the type in r3, as the original does.
extern "C" GUEST_FUNC(sub_822A2548) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A2548)
  ctx.r3.u64 = device::GetTextureLevelDesc(At<device::TextureHeader>(ctx.r3.u32), ctx.r4.u32,
                                           At<device::SurfaceDescription>(ctx.r5.u32));
}

// Texture::GetLevelDesc's entry: the original branches to the call above.
extern "C" GUEST_FUNC(sub_822A3160) {
  GUEST_FUNC_PROLOGUE();
  ctx.r3.u64 = device::GetTextureLevelDesc(At<device::TextureHeader>(ctx.r3.u32), ctx.r4.u32,
                                           At<device::SurfaceDescription>(ctx.r5.u32));
}

// Surface::GetDesc: r3 the surface, r4 the description. Leaves r3 as the
// original does (the type for a surface of a texture's level).
extern "C" GUEST_FUNC(sub_822A3538) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A3538)
  const uint32_t surface = ctx.r3.u32;
  const device::SurfaceHeader* header = At<device::SurfaceHeader>(surface);
  device::SurfaceDescription* description = At<device::SurfaceDescription>(ctx.r4.u32);
  const bool of_texture = (header->flags & device::kFlagChildSurface) != 0;
  if (of_texture) {
    ctx.r3.u64 = device::ResourceType(At<device::ResourceHeader>(header->surface_info));
  }
  device::DescribeSurface(header, description);
}

// The packed tail's place of a level: r3 the level in the tail, r4-r6 the
// size, r7 the row bytes, r8 the slice bytes, r9 the format, r10 and the
// two stack words where the blocks across and down and the slice go.
// Returns the byte offset.
extern "C" GUEST_FUNC(sub_822A2028) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A2028)
  (void)g;
  const CallerFrame* caller = Caller(ctx.r1.u32);
  const device::PackedMipPlace place = device::PackedMipOffset(
      ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, ctx.r9.u32);
  *At<u32_be>(ctx.r10.u32) = place.blocks_across;
  *At<u32_be>(caller->arguments[0].value) = place.blocks_down;
  *At<u32_be>(caller->arguments[1].value) = place.slice;
  ctx.r3.u64 = place.offset;
}

// A face level's place, the answers through the pointers.
void renderer::device::GetTextureLevelPlace(const TextureHeader* texture, uint32_t face,
                                            uint32_t level, u32_be* row_bytes, u32_be* slice_bytes,
                                            u32_be* level_bytes, u32_be* tail_offset, u32_be* width,
                                            u32_be* height, u32_be* depth, u32_be* address) {
  const LevelPlace place = TextureLevelPlace(texture, face, level);
  *address = place.address;
  *row_bytes = place.row_bytes;
  *slice_bytes = place.slice_bytes;
  *level_bytes = place.level_bytes;
  *width = place.width;
  *height = place.height;
  *depth = place.depth;
  *tail_offset = place.tail_offset;
}

// r3 the texture, r4 the face, r5 the level; where the answers go: r6 the
// row bytes, r7 the slice bytes, r8 the level's bytes, r9 the packed tail
// offset, r10 the width, the stack words the height, depth and address.
extern "C" GUEST_FUNC(sub_822A25D8) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A25D8)
  const CallerFrame* caller = Caller(ctx.r1.u32);
  device::GetTextureLevelPlace(
      At<device::TextureHeader>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, At<u32_be>(ctx.r6.u32),
      At<u32_be>(ctx.r7.u32), At<u32_be>(ctx.r8.u32), At<u32_be>(ctx.r9.u32),
      At<u32_be>(ctx.r10.u32), At<u32_be>(caller->arguments[0].value),
      At<u32_be>(caller->arguments[1].value), At<u32_be>(caller->arguments[2].value));
}

// Texture::GetSurfaceLevel: r3 the texture, r4 the level. Returns the
// surface, or 0.
extern "C" GUEST_FUNC(sub_822A3168) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A3168)
  ctx.r3.u64 = device::TextureSurfaceLevel(g, ctx.r3.u32, ctx.r4.u32);
}

// --- Locks ---

// Resource::Lock: r3 the resource, r4 the wait's reason, r5 the level, r6
// and r7 the base and mip addresses, r8 the address, r9 the bytes, r10 the
// flags; on the stack the flush command's word. Returns the address.
extern "C" GUEST_FUNC(sub_822A3A18) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A3A18)
  const CallerFrame* caller = Caller(ctx.r1.u32);
  ctx.r3.u64 = device::Lock(g, At<device::ResourceHeader>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32,
                            ctx.r6.u32, ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32,
                            caller->arguments[0].value);
}

// Resource::Unlock: r3 the resource, r4 and r5 the base and mip addresses.
extern "C" GUEST_FUNC(sub_822A3C50) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A3C50)
  (void)g;
  const uint32_t resource = ctx.r3.u32;
  ctx.r3.u64 = device::Unlock(At<device::ResourceHeader>(resource), ctx.r4.u32, ctx.r5.u32);
}

// A texture face level's lock: r3 the texture, r4 the face, r5 the level,
// r6 the flags; r7-r10 where the address, pitch, slice bytes and packed
// tail offset go. Returns what Lock returned.
extern "C" GUEST_FUNC(sub_822A2A98) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A2A98)
  const uint32_t address_out = ctx.r7.u32, pitch_out = ctx.r8.u32;
  const uint32_t slice_out = ctx.r9.u32, tail_out = ctx.r10.u32;
  const device::LockedLevel locked = device::LockTextureLevel(
      g, At<device::TextureHeader>(ctx.r3.u32), ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
  *At<u32_be>(slice_out) = locked.slice_bytes;
  *At<u32_be>(tail_out) = locked.tail_offset;
  *At<u32_be>(pitch_out) = locked.pitch;
  *At<u32_be>(address_out) = locked.address;
  ctx.r3.u64 = locked.lock_answer;
}

// Texture::LockRect for a face: r3 the texture, r4 the face, r5 the level,
// r6 the locked rect, r7 the area (0: all), r8 the flags.
extern "C" GUEST_FUNC(sub_822A2B60) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A2B60)
  ctx.r3.u64 = device::LockTextureRect(g, At<device::TextureHeader>(ctx.r3.u32), ctx.r4.u32,
                                       ctx.r5.u32, At<device::LockedRect>(ctx.r6.u32),
                                       At<device::LockArea>(ctx.r7.u32), ctx.r8.u32);
}

// Surface::LockRect: r3 the surface, r4 the locked rect, r5 the area, r6
// the flags.
extern "C" GUEST_FUNC(sub_822A35D0) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A35D0)
  ctx.r3.u64 = device::LockSurfaceRect(g, At<device::SurfaceHeader>(ctx.r3.u32),
                                       At<device::LockedRect>(ctx.r4.u32),
                                       At<device::LockArea>(ctx.r5.u32), ctx.r6.u32);
}

// Surface::UnlockRect: r3 the surface.
extern "C" GUEST_FUNC(sub_822A19E0) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822A19E0)
  (void)g;
  device::SurfaceHeader* surface = At<device::SurfaceHeader>(ctx.r3.u32);
  const uint32_t texture = surface->surface_info;
  ctx.r3.u64 = device::UnlockSurfaceRect(surface);
}

// The device's deferred flush range: r3 the range, r4 and r5 the start and
// end to take in.
extern "C" GUEST_FUNC(sub_8229B7B0) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_8229B7B0)
  (void)g;
  device::WidenDeferredFlush(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

// --- GPU tile memory ---

// TileMemory::Allocate: r3 the tiles, r4 where the base goes. Returns 1 when
// they were found.
extern "C" GUEST_FUNC(sub_822B0C70) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822B0C70)
  ctx.r3.u64 = device::AllocateTiles(g, ctx.r3.u32, At<u32_be>(ctx.r4.u32)) ? 1 : 0;
}

// TileMemory::Free: r3 the base, r4 the tiles.
extern "C" GUEST_FUNC(sub_822B0C20) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822B0C20)
  device::FreeTiles(g, ctx.r3.u32, ctx.r4.u32);
}

// The next free run: r3 the map, r4 the position (moved to the run).
// Returns its length.
extern "C" GUEST_FUNC(sub_822B0A08) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822B0A08)
  (void)g;
  ctx.r3.u64 = device::NextFreeTiles(ctx.r3.u32, At<u32_be>(ctx.r4.u32));
}

// Marks tiles: r3 the map, r4 and r5 the first and the end, r6 used (not
// 0) or free.
extern "C" GUEST_FUNC(sub_822B0AE8) {
  SBX_DEVICE_RESOURCE_FALLBACK(sub_822B0AE8)
  (void)g;
  device::MarkTiles(ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32 != 0);
}
