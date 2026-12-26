#pragma once

#include <windows.h>

namespace lume::test {

inline bool SurvivesExternalClose(HWND window) {
    if (!IsWindow(window)) return false;
    SendMessageW(window, WM_SYSCOMMAND, SC_CLOSE, 0);
    if (!IsWindow(window)) return false;
    SendMessageW(window, WM_CLOSE, 0, 0);
    return IsWindow(window) != FALSE;
}

} // namespace lume::test
