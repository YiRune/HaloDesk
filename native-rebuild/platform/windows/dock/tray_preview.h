#pragma once
#include <windows.h>
#include <functional>
#include <memory>

namespace lume::platform::windows::dock_sources {
// The tray owner can show a taskbar-eligible window on the very first Move.
// Publish an immutable matcher before dispatch. Active and retiring previews
// may briefly coexist across fast switches. Window enumeration also runs off
// the UI thread.
using TrayPreviewMatch = std::function<bool(HWND)>;
[[nodiscard]] std::shared_ptr<const TrayPreviewMatch> ExcludeTrayPreview(TrayPreviewMatch match);
}  // namespace lume::platform::windows::dock_sources
