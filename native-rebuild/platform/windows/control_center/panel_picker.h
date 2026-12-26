// Smooth contributors, GPL-3.0-only. Adapted 2026-12-26 from Smooth 54532c4,
// crates/shell/src/pick.rs, acts.rs and input.rs.
#pragma once

#include <windows.h>

namespace lume::platform::windows::control_center {

// Starts an interactive screen color picker when explicitly clicked by the user.
// Shows a per-monitor DPI-aware local preview and hex value beside the pointer.
// Left-click copies #RRGGBB to the clipboard (write-only); right-click or Esc cancels.
// Uses no global hooks, no full-screen capture, no clipboard reads, and no background threads.
void PickScreenColor(HWND owner);

}  // namespace lume::platform::windows::control_center
