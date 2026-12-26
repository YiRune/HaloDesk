#pragma once
#include "platform/windows/control_center/tray_catalog.h"

namespace lume::platform::windows::control_center::explorer_tray {
// No COM pointer leaves the MTA. A UI Automation runtime ID is valid only
// for this Explorer instance and this particular notification-area host.
struct Entry {
    HWND host = nullptr;
    DWORD explorer = 0;
    std::vector<int> id;
    TrayItem item;
    std::wstring source;
    bool SameTarget(const Entry& other) const noexcept {
        return host == other.host && explorer == other.explorer && id == other.id;
    }
};
using Inventory = std::vector<Entry>;
constexpr std::uint64_t TokenFlag = 1ull << 63;
bool Read(Inventory& out);
bool Invoke(const Entry& entry, bool contextMenu);
void Prepare(Inventory& current, const Inventory& previous);
void Merge(std::vector<TrayItem>& registrations, const Inventory& inventory);
}  // namespace lume::platform::windows::control_center::explorer_tray
