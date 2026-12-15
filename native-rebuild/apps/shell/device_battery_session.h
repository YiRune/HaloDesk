#pragma once
#include "apps/shell/material_selection_request.h"
#include "core/settings/file_store.h"
#include "core/ui/page_bridge.h"
#include "core/widget/widget_preferences.h"
#include "platform/windows/device_battery/wireless_battery_service.h"
#include <windows.h>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace lume::shell {

class DeviceBatterySession final {
public:
    using Notify = std::function<void(const std::wstring&, bool)>;

    DeviceBatterySession(HINSTANCE instance,
                         std::string widgetPrefsPath,
                         std::shared_ptr<platform::windows::WirelessBatteryService> service,
                         Notify notify,
                         std::function<void()> openSettings,
                         settings::IFileStore* files = nullptr);
    ~DeviceBatterySession();

    bool Restore();
    void SetEnglish(bool english);
    void SetMaterialSelectionHandler(MaterialSelectionHandler handler);
    std::optional<std::wstring> HandlePage(ui::PageCommand command);
    std::optional<std::wstring> HandleMessage(std::wstring_view raw);
    void NotifySnapshotUpdated();
    std::wstring State() const;
    void Shutdown();
    bool Running() const;
    HWND Handle() const;
    const widget::Preferences& Snapshot() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lume::shell
