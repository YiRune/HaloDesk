#pragma once
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>

namespace lume::widget_ui {

// Process-lifetime GDI+ initialization. Calling GdiplusStartup/GdiplusShutdown
// on every context menu open repeatedly spawns and tears down GDI+ worker
// threads; keeping one lazy process-scoped token eliminates that per-click cost
// while remaining compatible with /DELAYLOAD:gdiplus.dll (nothing runs until
// the first call).
inline bool EnsureGdiplusStarted() {
    struct RuntimeGuard {
        ULONG_PTR token = 0;
        bool started = false;
        RuntimeGuard() {
            Gdiplus::GdiplusStartupInput input{};
            started = Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok;
        }
        ~RuntimeGuard() {
            if (started && token) {
                Gdiplus::GdiplusShutdown(token);
            }
        }
    };
    static RuntimeGuard guard;
    return guard.started;
}

}  // namespace lume::widget_ui
