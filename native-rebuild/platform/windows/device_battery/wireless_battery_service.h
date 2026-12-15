#pragma once
#include "core/device_battery/device_battery_model.h"
#include "core/settings/file_store.h"
#include <windows.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace lume::platform::windows {

// Shared background service for wireless peripheral + system battery monitoring.
// One instance lives in DesktopApplication and feeds the Desktop Widget,
// Dynamic Island (expanded card + live alerts), and Control Center.
class WirelessBatteryService final {
public:
    using SnapshotCallback = std::function<void(std::shared_ptr<const device_battery::Snapshot>)>;
    using EventCallback = std::function<void(const std::vector<device_battery::BatteryEvent>&)>;

    WirelessBatteryService(HINSTANCE instance,
                           std::string settingsPath,
                           settings::IFileStore* files = nullptr);
    ~WirelessBatteryService();

    WirelessBatteryService(const WirelessBatteryService&) = delete;
    WirelessBatteryService& operator=(const WirelessBatteryService&) = delete;

    bool Start();
    void Stop();
    bool Running() const;

    // Schedules an immediate asynchronous poll (debounced if already imminent).
    void RefreshNow(std::uint32_t delayMs = 0);

    std::shared_ptr<const device_battery::Snapshot> Latest() const;
    device_battery::Preferences GetPreferences() const;
    bool UpdatePreferences(const device_battery::Preferences& next);

    void SetAlertOptions(const device_battery::AlertOptions& options);

    std::uint64_t SubscribeSnapshots(SnapshotCallback callback);
    void UnsubscribeSnapshots(std::uint64_t token);
    void SetEventHandler(EventCallback callback);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lume::platform::windows
