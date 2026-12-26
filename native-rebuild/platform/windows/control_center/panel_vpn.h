#pragma once

#include <string>
#include <vector>

namespace lume::platform::windows::control_center {

struct VpnEntry {
    std::wstring name;
    bool connected = false;
};

// Called on the panel's background MTA worker thread.
// Enumerates saved VPN entries from the default Windows RAS phonebooks only.
std::vector<VpnEntry> ReadVpn();

// Called on the panel's background MTA worker thread on explicit user action.
// Disconnects a connected default-phonebook VPN entry, or attempts a bounded,
// non-interactive dial using system-saved credentials without reading/logging
// plaintext passwords. Returns false on stale state, interactive prompts,
// errors, or timeout.
bool ToggleVpn(const VpnEntry& entry);

}  // namespace lume::platform::windows::control_center
