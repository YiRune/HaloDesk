#pragma once
#include <windows.h>

namespace lume::platform::windows::control_center {

enum class TrayPlacement { Above, Below, Left, Right };

// Opens the native notification overflow next to an anchor in screen pixels.
bool OpenTrayOverflow(POINT anchor, TrayPlacement placement = TrayPlacement::Below);
// Toggles the native notification overflow: closes it if visible, else opens it.
bool ToggleTrayOverflow(POINT anchor, TrayPlacement placement = TrayPlacement::Below);

// Opens or closes the native Windows Quick Settings (ControlCenterWindow) and
// anchors it cleanly beside/above the Dock's Quick Settings cluster.
bool ToggleNativeQuickSettings(RECT anchor, TrayPlacement placement = TrayPlacement::Above);
// Dismisses native Quick Settings if currently open (non-blocking).
void CloseNativeQuickSettings();
// Fast non-blocking visibility & geometry queries for Dock smart-hide / summon.
bool IsQuickSettingsOpen();
bool QuickSettingsRect(RECT& out);
bool IsTrayOverflowOpen();
bool TrayOverflowRect(RECT& out);
// Cancels any background anchor guards during application shutdown.
void ShutdownNativeControls();

}  // namespace lume::platform::windows::control_center
