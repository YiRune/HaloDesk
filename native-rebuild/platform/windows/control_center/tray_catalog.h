#pragma once
#include "platform/windows/widget_ui/widget_canvas.h"
#include <windows.h>
#include <memory>
#include <string>
#include <vector>

namespace lume::platform::windows::control_center {
// Only the UIA identity is actionable. Tooltips can change at any time,
// and artwork can be absent or ambiguous. Neither is persisted.
struct TrayItem {
    HWND host = nullptr;
    DWORD explorer = 0;
    std::vector<int> id;
    std::wstring label;
    std::shared_ptr<const WidgetBitmap> image;
    std::string pinKey;

    bool SameIdentity(const TrayItem& other) const noexcept {
        return host && explorer && !id.empty() &&
               host == other.host && explorer == other.explorer && id == other.id;
    }
};
std::vector<TrayItem> ReadTrayItems();
bool InvokeTrayItem(const TrayItem& item, bool contextMenu);
}  // namespace lume::platform::windows::control_center
