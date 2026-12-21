#pragma once

namespace sptd {

// Test builds: with SPTD_DEV_BEHIND=1 every game window opens behind other windows and never takes the focus.
// Call before the window is created. Does nothing in release builds.
void KeepTestWindowsBehind();

}  // namespace sptd
