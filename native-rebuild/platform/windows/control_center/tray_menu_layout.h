#pragma once
#include "platform/windows/dock/dock_popup_bounds.h"

namespace lume::platform::windows::control_center {
// Work in physical screen coordinates, including negative-origin monitors.
inline RECT FitTrayMenu(RECT bounds, const RECT& room) {
    const auto width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    if (IsRectEmpty(&room) || width <= 0 || height <= 0 ||
        width > room.right - room.left || height > room.bottom - room.top) return bounds;
    const auto x = std::clamp(bounds.left, room.left, room.right - width);
    const auto y = std::clamp(bounds.top, room.top, room.bottom - height);
    return {x, y, x + width, y + height};
}
}  // namespace lume::platform::windows::control_center
