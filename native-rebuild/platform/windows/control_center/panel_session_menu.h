// Smooth contributors, GPL-3.0-only. Adapted 2026-12-26 from Smooth 54532c4,
// crates/shell/src/views/menu.rs (Menu::Power), acts.rs, and crates/platform/src/util.rs.
#pragma once

#include <windows.h>

namespace lume::platform::windows::control_center {

enum class Command;
// Local WUA metadata only. Run on a COM-initialized background thread.
bool WindowsUpdatePending();
DWORD UpdatePowerFlags(Command selected, bool pending);
// Only sign out asks for confirmation. Update choices never fall back to an
// ordinary shutdown, force applications closed, or request elevation.
void ExecuteSessionCommand(HWND owner, Command selected, bool updatePending = false);

}  // namespace lume::platform::windows::control_center
