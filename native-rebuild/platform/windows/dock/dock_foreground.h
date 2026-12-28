#pragma once
#include <windows.h>

namespace lume::platform::windows::dock_sources {

// Returns true only when `foreground` is the visible, non-minimized `target`
// window itself, a child inside its real parent chain, or an owned popup
// without an independent taskbar button (WS_EX_APPWINDOW) in its owner chain.
// Never matches purely by PID or GA_ROOTOWNER.
inline bool OwnsDockForeground(HWND target, HWND foreground) noexcept {
    if (!target || !foreground || !IsWindow(target) || !IsWindow(foreground)) return false;
    if (!IsWindowVisible(target) || IsIconic(target)) return false;
    if (foreground == target) return true;

    HWND current = foreground;
    for (int depth = 0; depth < 64; ++depth) {
        const LONG_PTR style = GetWindowLongPtrW(current, GWL_STYLE);
        if ((style & WS_CHILD) == 0) break;
        const HWND parent = GetParent(current);
        if (!parent || parent == current) return false;
        if (parent == target) return true;
        current = parent;
    }

    for (int depth = 0; depth < 64; ++depth) {
        if (current == target) return true;
        const LONG_PTR ex = GetWindowLongPtrW(current, GWL_EXSTYLE);
        if ((ex & WS_EX_APPWINDOW) != 0) return false;
        const HWND owner = GetWindow(current, GW_OWNER);
        if (!owner || owner == current) return false;
        if (owner == target) return true;
        current = owner;
    }
    return false;
}

}  // namespace lume::platform::windows::dock_sources
