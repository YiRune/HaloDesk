#pragma once
#include <windows.h>

namespace lume::platform::windows::tray_preview {
// A composited flyout can retain a caption and minimize box without being
// a WS_POPUP. Never reject an ordinary caption, resizable or explicit task.
inline bool CompositedFlyout(LONG_PTR style, LONG_PTR extended) {
    constexpr LONG_PTR surface = WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_NOREDIRECTIONBITMAP;
    return (style & WS_CAPTION) == WS_CAPTION &&
        !(style & (WS_CHILD | WS_THICKFRAME | WS_MAXIMIZEBOX | WS_MAXIMIZE | WS_MINIMIZE)) &&
        (extended & surface) == surface && !(extended & WS_EX_APPWINDOW);
}

inline bool HasShadowRim(LONG_PTR style, LONG_PTR extended) {
    return !(style & (WS_CAPTION | WS_THICKFRAME)) || CompositedFlyout(style, extended);
}

inline bool LayeredToolRim(LONG_PTR style, LONG_PTR extended) {
    constexpr LONG_PTR tool = WS_EX_TOOLWINDOW | WS_EX_LAYERED;
    return (extended & tool) == tool && !(style & (WS_CAPTION | WS_THICKFRAME | WS_CHILD));
}

inline bool Parked(LONG_PTR style, LONG_PTR extended, bool iconic, bool onMonitor,
                   const RECT& bounds, unsigned dpi) {
    if (iconic || onMonitor) return false;
    if ((style & WS_POPUP) && !(style & (WS_CAPTION | WS_THICKFRAME))) return true;
    if (!CompositedFlyout(style, extended)) return false;
    const auto scale = static_cast<int>(dpi ? dpi : 96);
    return bounds.right - bounds.left <= MulDiv(560, scale, 96) &&
           bounds.bottom - bounds.top <= MulDiv(600, scale, 96);
}

// Measure both deadlines from Close. A late popup must not restart the wait.
inline bool AwaitClose(ULONGLONG elapsed, bool identified, bool onScreen, bool returning) {
    if (returning) return false;
    // Allow the usual ~180 ms asynchronous hide and another timer tick.
    // Slower owners retain their exclusion but cannot serialize the next hover.
    return identified ? onScreen && elapsed < 224 : elapsed < 180;
}
}  // namespace lume::platform::windows::tray_preview
