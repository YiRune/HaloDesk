// Adapted 2026-12-26 from Smooth 54532c4, crates/platform/src/net.rs
// and crates/shell/src/views/quick.rs. Smooth contributors, GPL-3.0-only.
#pragma once

#include <guiddef.h>
#include <optional>
#include <string>
#include <vector>

namespace lume::platform::windows::control_center {

struct WifiNetwork {
    std::wstring ssid, profile;
    GUID adapter{};
    int signal = 0;
    bool secure = false, known = false, connected = false;

    // Keep the complete row for SelectWifi. An SSID is up to 32 arbitrary
    // bytes and its display text alone cannot identify the selected network.
    std::string ssidBytes;
    std::wstring adapterName;
    unsigned bssType = 0, authentication = 0, cipher = 0;
};

struct WifiList {
    std::vector<WifiNetwork> networks;
    bool blocked = false;
};

struct PairedDevice {
    std::wstring name;
    bool connected = false;
    std::optional<int> battery;
};

// Called on the panel's MTA worker, only when the respective page is opened.
WifiList ReadWifiNetworks();
std::vector<PairedDevice> ReadPairedDevices();

// Only on an explicit click. True means Windows accepted the request.
// The next list refresh supplies the actual connection state. Unknown
// profiles and credentials are handled by the Windows network flyout.
bool SelectWifi(const WifiNetwork& network);

}  // namespace lume::platform::windows::control_center
