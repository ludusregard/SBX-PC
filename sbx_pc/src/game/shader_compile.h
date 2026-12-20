// D3DXCompileShader (shader_compile.cpp): the shaders SBX ships compiled.

#pragma once

#include "game/guest_types.h"

namespace game {

// D3DXCompileShader (sub_822B3678): the source's compiled shader into
// `shader_out`; errors_out and constants_out (each may be nullptr) are
// cleared. Below 0 on failure.
uint32_t D3DXCompileShader(guest::Guest& g, uint32_t source, uint32_t length, uint32_t profile,
                           guest::u32_be* shader_out, guest::u32_be* errors_out,
                           guest::u32_be* constants_out);

}  // namespace game
