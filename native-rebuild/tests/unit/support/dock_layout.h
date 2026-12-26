#pragma once
#include "platform/windows/widget_ui/widget_placement.h"
#include <algorithm>
#include <cmath>

namespace lume::test {
// Dock geometry uses its display-adjusted DIP scale. User offsets are in
// regular Windows DIPs. Keep these units distinct even at 100% icon size.
inline int DockLayoutDpi(HWND dock, int iconScale = 100) {
    const auto monitor = MonitorFromWindow(dock, MONITOR_DEFAULTTONEAREST);
    const auto fit = platform::windows::widget_placement::MonitorFitScale(monitor);
    return std::max(48, static_cast<int>(std::lround(GetDpiForWindow(dock) * fit * iconScale / 100.)));
}
} // namespace lume::test
