// Our log takes over the SDK's log file.

#pragma once

namespace base {

// Call after the SDK opened its log file.
void TakeOverSdkLogFile();

}  // namespace base
