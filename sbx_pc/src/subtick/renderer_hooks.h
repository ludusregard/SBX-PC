// Subtick's wrappers of the render thread's frame and the vblank wait
// (renderer_hooks.cpp).

#pragma once

#include <cstdint>

namespace guest {
struct Guest;
}

namespace subtick {

// Renderer::DrawFrame (sub_82091FB0, the render thread): `driver` the frame
// driver; the renderer's replay begun and the frame ended around it.
void DrawFrame(guest::Guest& g, uint32_t driver);
// VideoOutput::WaitForVblank (sub_82573638): the device's wait, without the
// two vblanks (30 Hz held here without --subtick).
void WaitForVblank(guest::Guest& g, uint32_t output);

}  // namespace subtick
