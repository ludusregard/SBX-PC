// Our own audio output, replacing the SDK's render driver and Audio Worker.

#pragma once

#include <rex/runtime.h>

namespace native_audio {

// Installs our audio system in the runtime's config.
void Configure(rex::RuntimeConfig& config);

}  // namespace native_audio
