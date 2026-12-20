#pragma once

#include "guest.h"

namespace guest {
struct Guest;
}

namespace renderer {

// The command segment ended when full (GpuLink::EndSegment, sub_8229C8D8, the
// kick): the command write position back.
uint32_t EndCommandSegment(guest::Guest& g, uint32_t device);

}  // namespace renderer
