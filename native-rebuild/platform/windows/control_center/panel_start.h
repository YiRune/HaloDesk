#pragma once

#include "platform/windows/widget_ui/widget_canvas.h"

#include <memory>
#include <string>
#include <vector>

namespace lume::platform::windows::control_center {

// The Start panel has its own AppsFolder catalog, independent of Launchpad.
struct StartApp {
    std::wstring id, name, group;
    int pin = -1;  // Zero-based Windows Start order, -1 when not matched.
};

struct StartCatalog {
    std::vector<StartApp> apps;
    bool synced = false;  // A Windows Start layout was available for this snapshot.
};

// Call from a background MTA. Only IDs from the catalog are valid shell targets.
StartCatalog ReadStartApps();
std::shared_ptr<const WidgetBitmap> ReadStartIcon(const std::wstring& id);
bool LaunchStartApp(const std::wstring& id);

}  // namespace lume::platform::windows::control_center
