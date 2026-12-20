// The game's shader compiles answered from the shaders it compiled:
// D3DXCompileShader runs at boot only, for the
// font's, the primitive drawer's and the billboards' shaders, from HLSL source
// in the image. Their compiled output is in graphics/compiled_shaders.h (by
// source address), so the call hands back a copy of it in the library's
// buffer object, and the compiler itself is never reached. The buffer object
// (its vtable at 0x82017E08) is ported whole, since the callers release it
// through its vtable.

#include "game/memory.h"
#include "game/shader_compile.h"
#include "graphics/compiled_shaders.h"

#include "base/log.h"
#include "base/settings.h"
#include "game/guest_types.h"

#include <cstring>
#include <string_view>


namespace {

using guest::At;
using guest::Guest;
using guest::u32_be;

constexpr uint32_t kBufferVtable = 0x82017E08;
constexpr uint32_t kBufferAttributes = 0x24810000;  // XMemAlloc's, for the object and its data
constexpr uint32_t kUnknownId = 0x8201CD90;          // IID_IUnknown
constexpr uint32_t kBufferId = 0x8201CD70;           // IID_ID3DXBuffer

constexpr uint32_t kSuccess = 0;
constexpr uint32_t kFail = 0x80004005;
constexpr uint32_t kNoInterface = 0x80004002;
constexpr uint32_t kOutOfMemory = 0x8007000E;
constexpr uint32_t kInvalidCall = 0x8876086C;

// The buffer's vtable slots.
constexpr uint32_t kAddRefSlot = 1;
constexpr uint32_t kDeleteSlot = 5;
constexpr uint32_t kInitSlot = 6;

struct Buffer {
  u32_be vtable;
  u32_be references;
  u32_be size;
  u32_be data;
};
GUEST_SIZE(Buffer, 16);

uint32_t XMemAlloc(Guest& g, uint32_t bytes) {
  return game::memory::AllocateByAttributes(g, bytes, kBufferAttributes);
}
void XMemFree(Guest& g, uint32_t block) {
  game::memory::FreeByAttributes(g, block, kBufferAttributes);
}

// Buffer::Init (slot 6): the data's storage.
uint32_t InitBuffer(Guest& g, Buffer* buffer, uint32_t bytes) {
  const uint32_t data = XMemAlloc(g, bytes);
  buffer->data = data;
  if (data == 0) {
    return kOutOfMemory;
  }
  buffer->size = bytes;
  return kSuccess;
}

// D3DXCreateBuffer: r3 the size, r4 where the buffer goes.
uint32_t CreateBuffer(Guest& g, uint32_t bytes, u32_be* out) {
  if (out == nullptr) {
    return kInvalidCall;
  }
  Buffer* buffer = At<Buffer>(XMemAlloc(g, sizeof(Buffer)));
  if (buffer == nullptr) {
    return kOutOfMemory;
  }
  buffer->data = 0;
  buffer->vtable = kBufferVtable;
  buffer->size = 0;
  buffer->references = 1;
  const uint32_t result = g.CallVirtual(buffer, kInitSlot, bytes);
  if (int32_t(result) < 0) {
    g.CallVirtual(buffer, kDeleteSlot, 1u);
    return result;
  }
  *out = guest::AddressOf(buffer);
  return kSuccess;
}

bool SameId(uint32_t a, uint32_t b) { return std::memcmp(guest::Host(a), guest::Host(b), 16) == 0; }

// D3DXCompileShader: r3 the source, r4 its length, r8 the profile, r10 where
// the shader goes; on the caller's stack, +84 where the errors go and +92 the
// constant table's (each written only when asked, as the library does).
uint32_t CompileShader(Guest& g, uint32_t source, uint32_t length, uint32_t profile,
                       u32_be* shader_out, u32_be* errors_out, u32_be* constants_out) {
  if (errors_out != nullptr) {
    *errors_out = 0;
  }
  if (constants_out != nullptr) {
    *constants_out = 0;
  }
  const std::string_view profile_name(reinterpret_cast<const char*>(guest::Host(profile)));
  for (const auto& entry : graphics::compiled_shaders::kShaders) {
    if (entry.data == nullptr) {
      break;
    }
    if (entry.source != source || entry.length != length || profile_name != entry.profile) {
      continue;
    }
    u32_be made;
    const uint32_t result = CreateBuffer(g, entry.size, &made);
    if (int32_t(result) < 0) {
      return result;
    }
    std::memcpy(guest::Host(At<Buffer>(made)->data), entry.data, entry.size);
    if (shader_out != nullptr) {
      *shader_out = made;
    }
    return kSuccess;
  }
  SBX_LOG_ERROR("shader_compile: no compiled shader for source {:08X} ({} bytes, {})", source,
                length, profile_name);
  return kFail;
}

}  // namespace

#define SBX_SHADER_COMPILE_FALLBACK(name) \
  GUEST_FUNC_PROLOGUE();                  \
  Guest g(ctx, base);

// D3DXCompileShader
uint32_t game::D3DXCompileShader(Guest& g, uint32_t source, uint32_t length, uint32_t profile,
                                 u32_be* shader_out, u32_be* errors_out, u32_be* constants_out) {
  return CompileShader(g, source, length, profile, shader_out, errors_out, constants_out);
}

// r3 the source, r4 its length, r8 the profile, r10 where the shader goes; on
// the caller's stack, +84 where the errors go and +92 the constant table's.
extern "C" GUEST_FUNC(sub_822B3678) {
  SBX_SHADER_COMPILE_FALLBACK(sub_822B3678)
  ctx.r3.u64 = game::D3DXCompileShader(g, ctx.r3.u32, ctx.r4.u32, ctx.r8.u32,
                                       At<u32_be>(ctx.r10.u32),
                                       At<u32_be>(*At<u32_be>(ctx.r1.u32 + 84)),
                                       At<u32_be>(*At<u32_be>(ctx.r1.u32 + 92)));
}

// D3DXCreateBuffer: r3 the size, r4 where the buffer goes
extern "C" GUEST_FUNC(sub_822B8C18) {
  SBX_SHADER_COMPILE_FALLBACK(sub_822B8C18)
  ctx.r3.u64 = CreateBuffer(g, ctx.r3.u32, At<u32_be>(ctx.r4.u32));
}

// Buffer::QueryInterface (slot 0): r4 the interface id, r5 where it goes
extern "C" GUEST_FUNC(sub_822B8AF8) {
  SBX_SHADER_COMPILE_FALLBACK(sub_822B8AF8)
  u32_be* out = At<u32_be>(ctx.r5.u32);
  *out = 0;
  const uint32_t id = ctx.r4.u32;
  if (!SameId(id, kUnknownId) && !SameId(id, kBufferId)) {
    ctx.r3.u64 = kNoInterface;
    return;
  }
  Buffer* buffer = At<Buffer>(ctx.r3.u32);
  *out = ctx.r3.u32;
  g.CallVirtual(buffer, kAddRefSlot);
  ctx.r3.u64 = kSuccess;
}

// Buffer::AddRef (slot 1): the count at +4 up one; returns it. Other classes
// with their count at +4 share the function (XAudio's among them).
extern "C" GUEST_FUNC(sub_82448880) {
  SBX_SHADER_COMPILE_FALLBACK(sub_82448880)
  u32_be* count = At<u32_be>(ctx.r3.u32 + 4);
  const uint64_t now = uint64_t(uint32_t(*count)) + 1;
  *count = uint32_t(now);
  ctx.r3.u64 = now;
}

// Buffer::Release (slot 2): returns the count left
extern "C" GUEST_FUNC(sub_822B8A38) {
  SBX_SHADER_COMPILE_FALLBACK(sub_822B8A38)
  Buffer* buffer = At<Buffer>(ctx.r3.u32);
  const uint32_t before = buffer->references;
  const uint32_t left = before - 1;
  buffer->references = left;
  if (before == 1) {
    g.CallVirtual(buffer, kDeleteSlot, 1u);
  }
  ctx.r3.u64 = left;
}

// Buffer's deleting destructor (slot 5): r4 bit 0 frees the object
extern "C" GUEST_FUNC(sub_822B8BB0) {
  SBX_SHADER_COMPILE_FALLBACK(sub_822B8BB0)
  Buffer* buffer = At<Buffer>(ctx.r3.u32);
  const uint32_t flags = ctx.r4.u32;
  buffer->vtable = kBufferVtable;
  XMemFree(g, buffer->data);
  if ((flags & 1) != 0) {
    XMemFree(g, guest::AddressOf(buffer));
  }
  ctx.r3.u64 = guest::AddressOf(buffer);
}

// Buffer::Init (slot 6): r4 the size
extern "C" GUEST_FUNC(sub_822B8A98) {
  SBX_SHADER_COMPILE_FALLBACK(sub_822B8A98)
  ctx.r3.u64 = InitBuffer(g, At<Buffer>(ctx.r3.u32), ctx.r4.u32);
}
