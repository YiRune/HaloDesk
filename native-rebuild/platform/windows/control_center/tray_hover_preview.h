#pragma once
#include "platform/windows/dock/tray_preview_policy.h"
#include <string>

namespace lume::platform::windows::tray_preview {
enum class Owner { Other, QQ, WeChat };

// A live registration's executable, never an icon label or a window title.
inline Owner OwnerOf(const std::wstring& path) {
    const auto slash = path.find_last_of(L"\\/");
    const auto* name = path.c_str() + (slash == std::wstring::npos ? 0 : slash + 1);
    if (!_wcsicmp(name, L"QQ.exe") || !_wcsicmp(name, L"NTQQ.exe")) return Owner::QQ;
    if (!_wcsicmp(name, L"Weixin.exe") || !_wcsicmp(name, L"WeChat.exe")) return Owner::WeChat;
    return Owner::Other;
}

// The lower-screen WeChat preview extends ~5 DIPs below the center. Keep
// the actual pointer inside the advertised square, even at the bottom rim.
inline LONG HoverOffsetY(Owner owner, const RECT& cell, const RECT& work, POINT cursor, unsigned dpi) {
    if (owner != Owner::WeChat || !PtInRect(&cell, cursor) || IsRectEmpty(&work) ||
        cell.top < work.top + (work.bottom - work.top) / 2 || cell.bottom > work.bottom) return 0;
    const LONG gap = MulDiv(10, static_cast<int>(dpi ? dpi : 96), 96);
    const LONG available = cell.bottom - 1 - cursor.y;
    return -(gap < available ? gap : available);
}

// This is deliberately narrower than the Dock's preview exclusion. The
// t19 QQ card is a non-resizable Chrome surface directly above the icon.
inline bool QQCard(LONG_PTR style, LONG_PTR extended, const RECT& bounds, POINT icon, unsigned dpi) {
    if (!CompositedFlyout(style, extended) || !(style & WS_MINIMIZEBOX) ||
        (style & (WS_SYSMENU | WS_POPUP | WS_DISABLED)) ||
        (extended & (WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT)) || IsRectEmpty(&bounds)) return false;
    const auto scale = static_cast<int>(dpi ? dpi : 96);
    return bounds.left <= icon.x && icon.x < bounds.right &&
           icon.y >= bounds.bottom && icon.y - bounds.bottom <= MulDiv(48, scale, 96) &&
           bounds.right - bounds.left <= MulDiv(400, scale, 96) &&
           bounds.bottom - bounds.top <= MulDiv(480, scale, 96);
}

// A switch must be deliberate. Leave time for the normal Close and a quick
// return to A. Never extend the regular deadline for an unresponsive app.
inline bool ShouldRetireQQ(ULONGLONG elapsed, Owner next) {
    return next == Owner::WeChat && elapsed >= 150 && AwaitClose(elapsed, true, true, false);
}

// Only for a previously authenticated, freshly surfaced preview. Do not
// send WM_CLOSE, change any styles, move the window, or change activation.
inline bool HideQQCard(HWND card, DWORD ownerPid, POINT icon, POINT pointer, unsigned dpi) {
    RECT bounds{};
    wchar_t cls[64]{};
    DWORD pid = 0;
    if (!card || !ownerPid || GetAncestor(card, GA_ROOT) != card || GetWindow(card, GW_OWNER) ||
        !GetClassNameW(card, cls, ARRAYSIZE(cls)) || wcscmp(cls, L"Chrome_WidgetWin_1") ||
        !IsWindowVisible(card) || IsIconic(card) || !GetWindowRect(card, &bounds) ||
        PtInRect(&bounds, pointer) || !MonitorFromRect(&bounds, MONITOR_DEFAULTTONULL) ||
        !QQCard(GetWindowLongPtrW(card, GWL_STYLE), GetWindowLongPtrW(card, GWL_EXSTYLE), bounds, icon, dpi) ||
        IsHungAppWindow(card) || GetForegroundWindow() == card ||
        !GetWindowThreadProcessId(card, &pid) || pid != ownerPid) return false;
    return SetWindowPos(card, nullptr, 0, 0, 0, 0, SWP_ASYNCWINDOWPOS | SWP_HIDEWINDOW |
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOOWNERZORDER) != FALSE;
}
}  // namespace lume::platform::windows::tray_preview
