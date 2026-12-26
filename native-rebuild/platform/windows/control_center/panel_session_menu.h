// Smooth contributors, GPL-3.0-only. Adapted 2026-12-26 from Smooth 54532c4,
// crates/shell/src/views/menu.rs (Menu::Power), acts.rs, and crates/platform/src/util.rs.
#pragma once

#include <windows.h>

namespace lume::platform::windows::control_center {

// Shows the localized session power menu (Lock, Sleep, Sign out, Restart, Shut down)
// using HaloDesk's LumeWidgetMenu glass popup anchored above the Dock power button.
// Executes only the action explicitly clicked by the user; Sign out, Restart, and
// Shut down require an extra confirmation defaulting to No. Never forces closure,
// alters token privileges, or bypasses UAC.
void ShowSessionMenu(HWND owner, POINT anchor);

}  // namespace lume::platform::windows::control_center
