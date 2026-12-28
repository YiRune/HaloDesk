#pragma once
#include "platform/windows/control_center/tray_catalog.h"
#include <dwmapi.h>

namespace lume::platform::windows::control_center {
// A resizable application can itself use WS_POPUP. It must never be treated
// as the preview that opened it, even when the two overlap on screen.
inline bool HasApplicationFrame(LONG_PTR style, LONG_PTR extended) {
    if (extended & WS_EX_APPWINDOW) return true;
    if (extended & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) return false;
    return (style & (WS_THICKFRAME | WS_MAXIMIZEBOX)) || (style & WS_CAPTION) == WS_CAPTION;
}

inline bool IsAttentionTarget(HWND root) {
    if (!root || !IsWindowVisible(root) || IsIconic(root)) return false;
    const auto style = GetWindowLongPtrW(root, GWL_STYLE);
    const auto extended = GetWindowLongPtrW(root, GWL_EXSTYLE);
    if (style & WS_CHILD) return false;
    if (!HasApplicationFrame(style, extended)) {
        // Borderless main windows need no minimum size. Exclude floating UI
        // and menus by ownership and role, independently of monitor DPI.
        if ((extended & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) || GetWindow(root, GW_OWNER) ||
            ((style & WS_POPUP) && (extended & WS_EX_TOPMOST))) return false;
    }
    DWORD cloaked = 0;
    return FAILED(DwmGetWindowAttribute(root, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) || !cloaked;
}

inline bool TrayNoticeFrom(const TrayNotice& notice, DWORD pid, const std::wstring& program) {
    if (pid && notice.pid == pid) return true;
    return !program.empty() && !notice.program.empty() && _wcsicmp(program.c_str(), notice.program.c_str()) == 0;
}
}  // namespace lume::platform::windows::control_center
