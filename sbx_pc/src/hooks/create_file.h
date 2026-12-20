// CreateFile (create_file.cpp), logged with --log_file_opens.

#pragma once

#include "game/guest_types.h"

#include <cstdint>

namespace hooks {

// CreateFile (sub_82292F48): guest path; the handle, or -1 (as a word).
uint32_t CreateGuestFile(guest::Guest& g, uint32_t path, uint32_t access, uint32_t share,
                         uint32_t security, uint32_t disposition, uint32_t flags,
                         uint32_t template_file);

}  // namespace hooks
