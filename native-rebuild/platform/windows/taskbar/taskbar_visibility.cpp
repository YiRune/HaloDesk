#include "platform/windows/taskbar/taskbar_visibility.h"
#include "platform/windows/taskbar/explorer_taskbar.h"

namespace lume::platform::windows::taskbar_visibility {
namespace {
constexpr wchar_t OwnerMark[] = L"Lume.Taskbar.FullyHidden.v1";
constexpr UINT RestoreConfirmMs = 250;
bool Responding(HWND window) {
    // SetWindowLongPtr can synchronously call the owning thread for WM_STYLECHANGING.
    // Don't enter it when an Explorer queue has already stopped responding.
    return GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId() ||
        SendMessageTimeoutW(window, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK | SMTO_ERRORONEXIT,
                            RestoreConfirmMs, nullptr) != 0;
}
bool SetStyle(HWND window, LONG_PTR style) {
    SetLastError(ERROR_SUCCESS);
    return SetWindowLongPtrW(window, GWL_EXSTYLE, style) != 0 || GetLastError() == ERROR_SUCCESS;
}
}
bool LooksHidden(HWND window) {
    if (!IsWindow(window)) return false;
    const auto style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if ((style & (WS_EX_LAYERED | WS_EX_TRANSPARENT)) != (WS_EX_LAYERED | WS_EX_TRANSPARENT)) return false;
    COLORREF key = 0; BYTE alpha = 255; DWORD flags = 0;
    return GetLayeredWindowAttributes(window, &key, &alpha, &flags) && (flags & LWA_ALPHA) && alpha == 0;
}
bool Capture(HWND window, taskbar::Visibility& out) {
    if (!IsWindow(window)) return false;
    out.extendedStyle = static_cast<std::uint32_t>(GetWindowLongPtrW(window, GWL_EXSTYLE));
    out.visible = IsWindowVisible(window) != FALSE;
    if (GetPropW(window, OwnerMark) &&
        (LooksHidden(window) || !out.visible || (out.extendedStyle & WS_EX_TRANSPARENT))) {
        // Already hidden or partially altered under our mark (a lost record or
        // interrupted restore): never journal that as the original, or restoring
        // would leave the taskbar invisible or click-through.
        out.extendedStyle &= ~static_cast<std::uint32_t>(WS_EX_LAYERED | WS_EX_TRANSPARENT);
        out.visible = true; out.colorKey = 0; out.alpha = 255; out.layeredFlags = 0;
        return true;
    }
    if (out.extendedStyle & WS_EX_LAYERED) {
        COLORREF key = 0; BYTE alpha = 255; DWORD flags = 0;
        if (!GetLayeredWindowAttributes(window, &key, &alpha, &flags)) return false;
        out.colorKey = key; out.alpha = alpha; out.layeredFlags = flags;
    }
    return true;
}
bool Hide(HWND window, bool hideWindow) {
    if (!IsWindow(window)) return false;
    const auto style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    const auto hiddenStyle = style | WS_EX_LAYERED | WS_EX_TRANSPARENT;
    if (style != hiddenStyle && !Responding(window)) return false;
    if (!GetPropW(window, OwnerMark) && !LooksHidden(window) &&
        !SetPropW(window, OwnerMark, reinterpret_cast<HANDLE>(1))) return false;
    if (style != hiddenStyle && !SetStyle(window, hiddenStyle)) return false;
    COLORREF key = 0; BYTE alpha = 255; DWORD flags = 0;
    if ((!GetLayeredWindowAttributes(window, &key, &alpha, &flags) || alpha != 0 || flags != LWA_ALPHA) &&
        !SetLayeredWindowAttributes(window, 0, 0, LWA_ALPHA)) return false;
    if (!LooksHidden(window)) return false;
    if (!hideWindow) return true;
    // Opacity and click-through prevent edge activation from revealing or
    // intercepting the desktop even before Explorer handles this async request.
    return !IsWindowVisible(window) || ShowWindowAsync(window, SW_HIDE) != FALSE;
}
bool Restore(HWND window, const taskbar::Visibility& original) {
    if (!IsWindow(window)) return false;
    constexpr LONG_PTR mask = WS_EX_LAYERED | WS_EX_TRANSPARENT;
    const auto style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    const bool hadOwnerMark = GetPropW(window, OwnerMark) != nullptr;
    const bool sameThread = GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId();
    const bool currentlyVisible = IsWindowVisible(window) != FALSE;
    const bool needShowCommand = original.visible != currentlyVisible || hadOwnerMark;
    // A queued SW_HIDE can still be pending even when the visibility bit looks
    // right. Queue the correction while cloaked, before a synchronous style edit.
    if (needShowCommand && !ShowWindowAsync(window, original.visible ? SW_SHOWNA : SW_HIDE)) return false;
    if (!sameThread && !Responding(window)) return false;
    if ((style & WS_EX_LAYERED) && !(original.extendedStyle & WS_EX_LAYERED)) {
        COLORREF key = 0; BYTE alpha = 255; DWORD flags = 0;
        if (GetLayeredWindowAttributes(window, &key, &alpha, &flags) &&
            (flags & LWA_ALPHA) && alpha == 0) {
            SetLayeredWindowAttributes(window, 0, 255, LWA_ALPHA);
        }
    }
    const auto currentStyle = GetWindowLongPtrW(window, GWL_EXSTYLE);
    const auto restoredStyle = (currentStyle & ~mask) | (original.extendedStyle & mask);
    if (currentStyle != restoredStyle && !SetStyle(window, restoredStyle)) return false;
    if ((original.extendedStyle & WS_EX_LAYERED) &&
        !SetLayeredWindowAttributes(window, original.colorKey, original.alpha, original.layeredFlags)) return false;
    if ((GetWindowLongPtrW(window, GWL_EXSTYLE) & mask) != (original.extendedStyle & mask)) return false;
    if (original.extendedStyle & WS_EX_LAYERED) {
        COLORREF key = 0; BYTE alpha = 255; DWORD flags = 0;
        if (!GetLayeredWindowAttributes(window, &key, &alpha, &flags) ||
            flags != original.layeredFlags || ((flags & LWA_COLORKEY) && key != original.colorKey) ||
            ((flags & LWA_ALPHA) && alpha != original.alpha)) return false;
    }
    if (!sameThread && needShowCommand) {
        // An accepted ShowWindowAsync request is not proof that Explorer applied
        // it. Wait briefly (never on a hung window) and keep OwnerMark intact on
        // timeout so retry or next-startup recovery can still find the taskbar.
        if ((IsWindowVisible(window) != FALSE) != original.visible) {
            if (IsHungAppWindow(window)) return false;
            const auto start = GetTickCount64();
            while (IsWindow(window) && (IsWindowVisible(window) != FALSE) != original.visible) {
                if (GetTickCount64() - start >= RestoreConfirmMs) return false;
                Sleep(5);
            }
        }
        if (!IsWindow(window)) return false;
    }
    if (original.visible && (original.extendedStyle & WS_EX_TOPMOST) &&
        (!currentlyVisible || !(GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST))) {
        SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS);
    }
    RemovePropW(window, OwnerMark);
    RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_FRAME);
    return true;
}
int RepairOrphans() {
    struct State { int repaired = 0; } state;
    EnumWindows([](HWND window, LPARAM data) -> BOOL {
        if (!IsExplorerTaskbar(window) || !GetPropW(window, OwnerMark)) return TRUE;
        const auto style = GetWindowLongPtrW(window, GWL_EXSTYLE);
        const bool visible = IsWindowVisible(window) != FALSE;
        if (!LooksHidden(window) && visible && !(style & WS_EX_TRANSPARENT)) {
            RemovePropW(window, OwnerMark);
            return TRUE;
        }
        taskbar::Visibility normal;
        normal.extendedStyle = static_cast<std::uint32_t>(style) &
            ~static_cast<std::uint32_t>(WS_EX_LAYERED | WS_EX_TRANSPARENT);
        normal.visible = true;
        if (Restore(window, normal)) ++reinterpret_cast<State*>(data)->repaired;
        return TRUE;
    }, reinterpret_cast<LPARAM>(&state));
    return state.repaired;
}
}
