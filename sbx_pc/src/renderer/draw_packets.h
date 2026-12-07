#pragma once

#include "guest.h"

namespace renderer {

// DrawIndexedVertices (sub_825A3ED0), without its GPU packets in exclusive mode.
void DrawPackets_IndexedDraw(PPCContext& ctx, uint8_t* base);

}  // namespace renderer
