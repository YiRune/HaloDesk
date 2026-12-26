// Smooth contributors, GPL-3.0-only. Adapted 2026-12-26 from Smooth 54532c4,
// crates/shell/src/views/menu.rs (Menu::Power), acts.rs, and crates/platform/src/util.rs.
#pragma once

#include <windows.h>

namespace lume::platform::windows::control_center {

enum class Command;
// Called only after an explicit choice in the Smooth submenu. Sign out, Restart, and
// Shut down require an extra confirmation defaulting to No. Never forces closure,
// alters token privileges, or bypasses UAC.
void ExecuteSessionCommand(HWND owner, Command selected);

}  // namespace lume::platform::windows::control_center
