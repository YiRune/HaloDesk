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
    std::wstring displayName;
};

struct WifiList {
    std::vector<WifiNetwork> networks;
    bool blocked = false;
};

struct PairedDevice {
    std::wstring name;
    bool connected = false;
    std::optional<int> battery;
    std::wstring id;
    bool paired = true;
};

// Called on the panel's MTA worker, only when the respective page is opened.
WifiList ReadWifiNetworks();
std::vector<PairedDevice> ReadPairedDevices();

// Pure normalization helper: deduplicates WLAN rows for the same network on
// the same adapter without merging distinct raw SSIDs, BSS types, security
// suites, saved profiles, or adapters. Preserves connection state, saved
// profile metadata, disconnectability, and populates displayName to distinguish
// intentionally separate rows sharing the same display SSID.
std::vector<WifiNetwork> NormalizeWifiNetworks(const std::vector<WifiNetwork>& raw);

// SelectWifi retains the existing disconnect / saved-profile click behaviour.
bool SelectWifi(const WifiNetwork& network);
bool WifiNeedsPassword(const WifiNetwork& network);

// Explicit user actions only. Run on an MTA worker, as these wait for Windows.
// Pass an empty password for open Wi-Fi. The caller owns and clears its input.
bool ConnectWifi(const WifiNetwork& network, const std::wstring& password);
bool PairBluetooth(const PairedDevice& device);

}  // namespace lume::platform::windows::control_center
