#pragma once
#include <windows.h>
#include "platform/windows/lume_window_ids.h"
#include <string_view>

namespace lume::dock_menu {
inline constexpr UINT OpenIcon = 0x8101, ShellOptions = 0x8102;
inline constexpr UINT AddToApps = 0x8103, ShowInApps = 0x8104, EditCategories = 0x8105;
UINT ShowIcon(HWND owner, POINT position, bool frosted, bool none, bool startPinned,
              bool pin, bool remove, bool closeWindow, bool acrylic, bool shell,
              UINT appsAction = 0, bool categories = false);
inline bool IsOwner(std::wstring_view name) {
    return name == window_ids::DockIconsClass || name == window_ids::DockBarClass ||
           name == window_ids::LaunchpadClass || name == window_ids::CollectionPopupClass;
}
inline bool Live(bool dock, bool transparent, bool contrast) {
    return dock && transparent && !contrast;
}
}
