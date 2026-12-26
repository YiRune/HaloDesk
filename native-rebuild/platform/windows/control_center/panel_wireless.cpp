// Adapted 2026-12-26 from Smooth 54532c4, crates/platform/src/net.rs
// and crates/shell/src/views/quick.rs. Smooth contributors, GPL-3.0-only.
#include "platform/windows/control_center/panel_wireless.h"
#include <windows.h>
#include <wlanapi.h>
#include "platform/windows/silent_privacy.h"
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string_view>
#include <utility>

namespace lume::platform::windows::control_center {
namespace {

struct ClientTraits : winrt::handle_traits {
    static void close(HANDLE client) noexcept { WlanCloseHandle(client, nullptr); }
};
using Client = winrt::handle_type<ClientTraits>;

template<class T> struct BufferTraits {
    using type = T*;
    static constexpr type invalid() noexcept { return nullptr; }
    static void close(type buffer) noexcept { WlanFreeMemory(buffer); }
};
template<class T> using WlanBuffer = winrt::handle_type<BufferTraits<T>>;

template<std::size_t N> std::wstring_view Text(const wchar_t (&value)[N]) {
    return {value, static_cast<std::size_t>(std::find(value, value + N, L'\0') - value)};
}

std::string_view SsidBytes(const DOT11_SSID& ssid) {
    if (ssid.uSSIDLength > sizeof(ssid.ucSSID)) return {};
    return {reinterpret_cast<const char*>(ssid.ucSSID), ssid.uSSIDLength};
}

void AppendHex(std::wstring& result, std::string_view bytes) {
    constexpr wchar_t hex[] = L"0123456789ABCDEF";
    for (const auto c : bytes) {
        const auto byte = static_cast<unsigned char>(c);
        result += hex[byte >> 4];
        result += hex[byte & 15];
    }
}

std::wstring DisplaySsid(std::string_view bytes) {
    wchar_t text[DOT11_SSID_MAX_LENGTH]{};
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(),
        static_cast<int>(bytes.size()), text, DOT11_SSID_MAX_LENGTH);
    if (size && std::none_of(text, text + size, [](wchar_t c) { return c < L' '; }))
        return std::wstring(text, static_cast<std::size_t>(size));

    // Arbitrary bytes (including embedded NULs) must not truncate a row.
    std::wstring result = L"0x";
    AppendHex(result, bytes);
    return result;
}

// WlanScan is asynchronous. Start all adapters together on page open and
// use Windows' cached list if the shared wait expires or notifications fail.
struct Scan {
    GUID adapter;
    winrt::handle ready;
};

void WINAPI ScanFinished(PWLAN_NOTIFICATION_DATA data, PVOID context) noexcept {
    if (!data || data->NotificationSource != WLAN_NOTIFICATION_SOURCE_ACM ||
        (data->NotificationCode != wlan_notification_acm_scan_complete &&
         data->NotificationCode != wlan_notification_acm_scan_fail)) return;
    for (const auto& scan : *static_cast<const std::vector<Scan>*>(context)) {
        if (scan.ready && IsEqualGUID(scan.adapter, data->InterfaceGuid)) SetEvent(scan.ready.get());
    }
}

bool ScanAdapters(HANDLE client, std::vector<Scan>& scans) {
    const bool watching = WlanRegisterNotification(client, WLAN_NOTIFICATION_SOURCE_ACM, FALSE,
        ScanFinished, &scans, nullptr, nullptr) == ERROR_SUCCESS;
    bool denied = false;
    for (const auto& scan : scans) {
        const auto result = WlanScan(client, &scan.adapter, nullptr, nullptr, nullptr);
        if (result == ERROR_ACCESS_DENIED) denied = true;
        if (result != ERROR_SUCCESS && scan.ready) SetEvent(scan.ready.get());
    }
    if (watching) {
        const auto deadline = GetTickCount64() + 1200;
        for (const auto& scan : scans) {
            const auto now = GetTickCount64();
            if (now >= deadline) break;
            if (scan.ready) WaitForSingleObject(scan.ready.get(), static_cast<DWORD>(deadline - now));
        }
        WlanRegisterNotification(client, WLAN_NOTIFICATION_SOURCE_NONE, FALSE, nullptr, nullptr, nullptr, nullptr);
    }
    return denied;
}

// The adapter, saved profile and security type are part of a row's identity.
// In particular a similarly named open network cannot inherit a saved profile.
bool SameProfile(std::wstring_view a, std::wstring_view b) {
    return a.size() == b.size() &&
        (a.empty() || _wcsnicmp(a.data(), b.data(), a.size()) == 0);
}

bool SameRadioNetwork(const WifiNetwork& a, const WifiNetwork& b) {
    return IsEqualGUID(a.adapter, b.adapter) && a.ssidBytes == b.ssidBytes &&
        a.bssType == b.bssType && a.secure == b.secure &&
        a.authentication == b.authentication && a.cipher == b.cipher;
}

bool SameNetwork(const WifiNetwork& row, const WLAN_AVAILABLE_NETWORK& item) {
    return SsidBytes(item.dot11Ssid) == row.ssidBytes && SameProfile(Text(item.strProfileName), row.profile) &&
        row.bssType == static_cast<unsigned>(item.dot11BssType) &&
        row.secure == (item.bSecurityEnabled != FALSE) &&
        row.authentication == static_cast<unsigned>(item.dot11DefaultAuthAlgorithm) &&
        row.cipher == static_cast<unsigned>(item.dot11DefaultCipherAlgorithm);
}

WifiNetwork FromWlanItem(const WLAN_INTERFACE_INFO& adapter, const WLAN_AVAILABLE_NETWORK& item) {
    const auto bytes = SsidBytes(item.dot11Ssid);
    WifiNetwork row;
    if (bytes.empty()) return row;
    row.ssid = DisplaySsid(bytes);
    row.profile = Text(item.strProfileName);
    row.adapter = adapter.InterfaceGuid;
    row.signal = static_cast<int>(std::min<ULONG>(item.wlanSignalQuality, 100));
    row.secure = item.bSecurityEnabled != FALSE;
    row.known = (item.dwFlags & WLAN_AVAILABLE_NETWORK_HAS_PROFILE) != 0 && !row.profile.empty();
    row.connected = (item.dwFlags & WLAN_AVAILABLE_NETWORK_CONNECTED) != 0;
    row.ssidBytes = bytes;
    row.adapterName = Text(adapter.strInterfaceDescription);
    row.bssType = static_cast<unsigned>(item.dot11BssType);
    row.authentication = static_cast<unsigned>(item.dot11DefaultAuthAlgorithm);
    row.cipher = static_cast<unsigned>(item.dot11DefaultCipherAlgorithm);
    return row;
}

struct ActiveConnection {
    bool valid = false;
    bool temporary = false;
    std::string ssidBytes;
    std::wstring profile;
    unsigned bssType = 0;
    bool secure = false;
    unsigned authentication = 0;
    unsigned cipher = 0;
};

ActiveConnection QueryActiveConnection(HANDLE client, const GUID& adapter) {
    ActiveConnection active;
    WlanBuffer<void> buffer;
    DWORD size = 0;
    if (WlanQueryInterface(client, &adapter, wlan_intf_opcode_current_connection, nullptr,
        &size, buffer.put(), nullptr) != ERROR_SUCCESS || !buffer || size < sizeof(WLAN_CONNECTION_ATTRIBUTES))
        return active;
    const auto& current = *static_cast<const WLAN_CONNECTION_ATTRIBUTES*>(buffer.get());
    if (current.isState != wlan_interface_state_connected) return active;
    const auto bytes = SsidBytes(current.wlanAssociationAttributes.dot11Ssid);
    if (bytes.empty()) return active;
    active.valid = true;
    active.temporary = current.wlanConnectionMode == wlan_connection_mode_temporary_profile;
    active.ssidBytes = bytes;
    active.profile = Text(current.strProfileName);
    active.bssType = static_cast<unsigned>(current.wlanAssociationAttributes.dot11BssType);
    active.secure = current.wlanSecurityAttributes.bSecurityEnabled != FALSE;
    active.authentication = static_cast<unsigned>(current.wlanSecurityAttributes.dot11AuthAlgorithm);
    active.cipher = static_cast<unsigned>(current.wlanSecurityAttributes.dot11CipherAlgorithm);
    return active;
}

bool MatchesActive(const ActiveConnection& active, const WifiNetwork& row) {
    return active.valid && row.ssidBytes == active.ssidBytes && row.bssType == active.bssType &&
        row.secure == active.secure && row.authentication == active.authentication && row.cipher == active.cipher;
}

void ReconcileActiveConnection(std::vector<WifiNetwork>& rows, const ActiveConnection& active) {
    if (!active.valid) return;
    if (!active.temporary && !active.profile.empty()) {
        // Ensure the real saved-profile connection owns connected=true and a
        // duplicate profileless beacon row cannot steal connected state.
        bool matchedProfile = false;
        for (auto& row : rows) {
            if (!MatchesActive(active, row)) continue;
            if (!row.profile.empty() && SameProfile(row.profile, active.profile)) {
                row.connected = true;
                row.known = true;
                matchedProfile = true;
            }
        }
        if (matchedProfile) {
            for (auto& row : rows) {
                if (MatchesActive(active, row) && row.profile.empty()) row.connected = false;
            }
        }
    } else if (active.temporary) {
        // A temporary-profile connection has no saved profile; keep it on the
        // profileless row so SelectWifi disconnects via the temporary check.
        for (auto& row : rows) {
            if (!MatchesActive(active, row)) continue;
            row.connected = row.profile.empty();
        }
    }
}

bool CurrentNetwork(HANDLE client, const WifiNetwork& row, bool temporary) {
    const auto active = QueryActiveConnection(client, row.adapter);
    if (!active.valid || row.ssidBytes != active.ssidBytes || row.bssType != active.bssType ||
        row.secure != active.secure) return false;
    if (!temporary) return !row.profile.empty() && SameProfile(active.profile, row.profile);
    return active.temporary && active.authentication == row.authentication && active.cipher == row.cipher;
}

// Smooth net.rs profile(): use the adapter's actual security suite. Never
// retry a protected network as open or submit an enterprise password as a PSK.
const wchar_t* Authentication(const WifiNetwork& row) {
    if (!row.secure)
        return row.authentication == DOT11_AUTH_ALGO_80211_OPEN && row.cipher == DOT11_CIPHER_ALGO_NONE
            ? L"open" : nullptr;
    if (row.cipher != DOT11_CIPHER_ALGO_CCMP && row.cipher != DOT11_CIPHER_ALGO_TKIP) return nullptr;
    if (row.authentication == DOT11_AUTH_ALGO_RSNA_PSK) return L"WPA2PSK";
    if (row.authentication == DOT11_AUTH_ALGO_WPA_PSK) return L"WPAPSK";
    if (row.authentication == DOT11_AUTH_ALGO_WPA3_SAE && row.cipher == DOT11_CIPHER_ALGO_CCMP) return L"WPA3SAE";
    return nullptr;
}

void AppendEscaped(std::wstring& xml, std::wstring_view text) {
    for (const auto c : text) {
        switch (c) {
        case L'&': xml += L"&amp;"; break;
        case L'<': xml += L"&lt;"; break;
        case L'>': xml += L"&gt;"; break;
        case L'"': xml += L"&quot;"; break;
        case L'\'': xml += L"&apos;"; break;
        default: xml += c; break;
        }
    }
}

bool SubmitTemporary(HANDLE client, const WifiNetwork& row, const wchar_t* auth, std::wstring_view password) {
    const bool rawKey = password.size() == 64 && row.authentication != DOT11_AUTH_ALGO_WPA3_SAE &&
        std::all_of(password.begin(), password.end(), [](wchar_t c) {
            return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F');
        });
    if (row.secure) {
        if (!rawKey && (password.empty() || password.size() > 63 ||
            (password.size() < 8 && row.authentication != DOT11_AUTH_ALGO_WPA3_SAE))) return false;
        if (std::any_of(password.begin(), password.end(), [](wchar_t c) { return c < L' '; })) return false;
    } else if (!password.empty()) return false;

    struct Profile {
        std::wstring text;
        ~Profile() { SecureZeroMemory(text.data(), text.size() * sizeof(wchar_t)); }
    } profile;
    auto& xml = profile.text;
    xml = L"<?xml version=\"1.0\"?><WLANProfile xmlns=\"http://www.microsoft.com/networking/WLAN/profile/v1\"><name>";
    AppendEscaped(xml, row.ssid);
    xml += L"</name><SSIDConfig><SSID><hex>";
    AppendHex(xml, row.ssidBytes);
    xml += L"</hex></SSID></SSIDConfig><connectionType>ESS</connectionType><connectionMode>";
    xml += row.secure ? L"auto" : L"manual";
    xml += L"</connectionMode><MSM><security><authEncryption><authentication>";
    xml += auth;
    xml += L"</authentication><encryption>";
    xml += !row.secure ? L"none" : row.cipher == DOT11_CIPHER_ALGO_TKIP ? L"TKIP" : L"AES";
    xml += L"</encryption><useOneX>false</useOneX></authEncryption>";
    constexpr std::wstring_view end = L"</security></MSM></WLANProfile>";
    if (row.secure) {
        xml += L"<sharedKey><keyType>";
        xml += rawKey ? L"networkKey" : L"passPhrase";
        xml += L"</keyType><protected>false</protected><keyMaterial>";
        // Allocate once before inserting any secret. No intermediate escaped
        // password or reallocated buffer survives the synchronous API call.
        constexpr std::wstring_view close = L"</keyMaterial></sharedKey>";
        xml.reserve(xml.size() + password.size() * 6 + close.size() + end.size());
        AppendEscaped(xml, password);
        xml += close;
    }
    xml += end;
    WLAN_CONNECTION_PARAMETERS params{};
    params.wlanConnectionMode = wlan_connection_mode_temporary_profile;
    params.strProfile = xml.c_str();
    params.dot11BssType = dot11_BSS_type_infrastructure;
    return WlanConnect(client, &row.adapter, &params, nullptr) == ERROR_SUCCESS;
}

struct Join {
    const WifiNetwork& row;
    winrt::handle done{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    std::atomic_bool success{false};
};

void WINAPI Joined(PWLAN_NOTIFICATION_DATA data, PVOID context) noexcept {
    auto& join = *static_cast<Join*>(context);
    if (!data || data->NotificationSource != WLAN_NOTIFICATION_SOURCE_ACM ||
        data->NotificationCode != wlan_notification_acm_connection_complete ||
        !IsEqualGUID(join.row.adapter, data->InterfaceGuid) || !data->pData ||
        data->dwDataSize < offsetof(WLAN_CONNECTION_NOTIFICATION_DATA, strProfileXml)) return;
    const auto& result = *static_cast<const WLAN_CONNECTION_NOTIFICATION_DATA*>(data->pData);
    if (result.wlanConnectionMode != wlan_connection_mode_temporary_profile ||
        SsidBytes(result.dot11Ssid) != join.row.ssidBytes) return;
    join.success = result.wlanReasonCode == WLAN_REASON_CODE_SUCCESS;
    SetEvent(join.done.get());
}

}  // namespace

std::wstring SecurityLabel(const WifiNetwork& row) {
    if (!row.secure) return L"开放";
    std::wstring base;
    switch (row.authentication) {
    case DOT11_AUTH_ALGO_WPA3_SAE: base = L"WPA3"; break;
    case DOT11_AUTH_ALGO_WPA3_ENT:
    case DOT11_AUTH_ALGO_WPA3_ENT_192: base = L"WPA3-企业"; break;
    case DOT11_AUTH_ALGO_RSNA_PSK: base = L"WPA2"; break;
    case DOT11_AUTH_ALGO_RSNA: base = L"WPA2-企业"; break;
    case DOT11_AUTH_ALGO_WPA_PSK: base = L"WPA"; break;
    case DOT11_AUTH_ALGO_WPA: base = L"WPA-企业"; break;
    case DOT11_AUTH_ALGO_OWE: base = L"OWE"; break;
    default: base = L"加密"; break;
    }
    if (row.cipher == DOT11_CIPHER_ALGO_TKIP) base += L"/TKIP";
    return base;
}

std::wstring BssLabel(unsigned bssType) {
    if (bssType == static_cast<unsigned>(dot11_BSS_type_independent)) return L"Ad-hoc";
    if (bssType == static_cast<unsigned>(dot11_BSS_type_infrastructure)) return L"基础架构";
    return L"BSS " + std::to_wstring(bssType);
}

void AssignDisplayNames(std::vector<WifiNetwork>& rows) {
    for (auto& row : rows) row.displayName = row.ssid;

    // Group indices strictly by displayed SSID text. Unique rows stay untouched.
    std::map<std::wstring, std::vector<std::size_t>> groups;
    for (std::size_t i = 0; i < rows.size(); ++i) groups[rows[i].ssid].push_back(i);

    for (const auto& [ssid, indices] : groups) {
        if (indices.size() <= 1) continue;

        const auto& first = rows[indices[0]];
        bool diffAdapter = false;
        bool diffSecurity = false;
        bool diffBss = false;
        bool diffProfile = false;
        for (std::size_t idx : indices) {
            const auto& row = rows[idx];
            if (!IsEqualGUID(row.adapter, first.adapter)) diffAdapter = true;
            if (row.secure != first.secure || row.authentication != first.authentication ||
                row.cipher != first.cipher) diffSecurity = true;
            if (row.bssType != first.bssType) diffBss = true;
            if (!SameProfile(row.profile, first.profile)) diffProfile = true;
        }

        // Only qualify along dimensions that actually differ in this group.
        std::map<std::wstring, unsigned> seen;
        for (std::size_t idx : indices) {
            auto& row = rows[idx];
            std::wstring detail;
            auto append = [&](std::wstring_view part) {
                if (part.empty()) return;
                if (!detail.empty()) detail += L" · ";
                detail += part;
            };
            if (diffAdapter) {
                append(row.adapterName.empty() ? L"网卡" : row.adapterName);
            }
            if (diffSecurity) {
                append(SecurityLabel(row));
            }
            if (diffBss) {
                append(BssLabel(row.bssType));
            }
            if (diffProfile) {
                if (!row.profile.empty()) append(row.profile);
                else append(row.connected ? L"临时连接" : L"未保存");
            }
            row.displayName = detail.empty() ? ssid : (ssid + L" (" + detail + L")");
            ++seen[row.displayName];
        }

        // Fallback ordinal only when rows still collide (e.g. identical empty
        // adapter names or raw non-UTF-8 SSIDs sharing "0x..." text).
        std::map<std::wstring, unsigned> emitted;
        for (std::size_t idx : indices) {
            auto& row = rows[idx];
            if (seen[row.displayName] <= 1) continue;
            const unsigned number = ++emitted[row.displayName];
            if (number > 1) {
                row.displayName += L" (" + std::to_wstring(number) + L")";
            }
        }
    }
}

std::vector<WifiNetwork> NormalizeWifiNetworks(const std::vector<WifiNetwork>& raw) {
    std::vector<WifiNetwork> out;
    out.reserve(raw.size());
    std::vector<WifiNetwork> profilelessIdle;

    auto merge = [](WifiNetwork& dst, const WifiNetwork& src) {
        dst.signal = std::max(dst.signal, std::clamp(src.signal, 0, 100));
        dst.connected = dst.connected || src.connected;
        dst.known = dst.known || (src.known && !src.profile.empty());
        if (dst.profile.empty() && !src.profile.empty()) dst.profile = src.profile;
        if (dst.adapterName.empty() && !src.adapterName.empty()) dst.adapterName = src.adapterName;
    };

    // Pass 1: preserve distinct saved profiles and active profileless
    // (temporary-profile) connections on each adapter. A duplicate connected
    // raw row matching an already-connected saved profile collapses into it.
    for (const auto& input : raw) {
        if (input.ssidBytes.empty()) continue;
        WifiNetwork item = input;
        item.signal = std::clamp(item.signal, 0, 100);
        if (item.profile.empty()) item.known = false;

        if (item.profile.empty() && !item.connected) {
            profilelessIdle.push_back(std::move(item));
            continue;
        }

        auto match = std::find_if(out.begin(), out.end(), [&](const WifiNetwork& existing) {
            if (!SameRadioNetwork(existing, item)) return false;
            if (SameProfile(existing.profile, item.profile)) return true;
            // On one adapter only one connection can be active at a time, so a
            // profileless connected duplicate belongs to the connected profile.
            if (existing.connected && item.connected &&
                (existing.profile.empty() != item.profile.empty())) return true;
            return false;
        });
        if (match != out.end()) merge(*match, item);
        else out.push_back(std::move(item));
    }

    // Pass 2: Windows WlanGetAvailableNetworkList emits a raw profileless row
    // alongside a saved-profile row for the same network. Fold it into the
    // best matching radio row (connected > known > strongest signal), never
    // across adapters, raw SSID bytes, BSS types, or security suites.
    for (const auto& item : profilelessIdle) {
        WifiNetwork* best = nullptr;
        for (auto& existing : out) {
            if (!SameRadioNetwork(existing, item)) continue;
            if (!best ||
                (existing.connected && !best->connected) ||
                (existing.connected == best->connected && existing.known && !best->known) ||
                (existing.connected == best->connected && existing.known == best->known &&
                 existing.signal > best->signal)) {
                best = &existing;
            }
        }
        if (best) merge(*best, item);
        else out.push_back(item);
    }

    std::stable_sort(out.begin(), out.end(), [](const WifiNetwork& a, const WifiNetwork& b) {
        if (a.connected != b.connected) return a.connected;
        if (a.known != b.known) return a.known;
        return a.signal > b.signal;
    });
    AssignDisplayNames(out);
    return out;
}

WifiList ReadWifiNetworks() {
    WifiList list;
    // The callback context stays immutable from registration through handle
    // close, including when removing the notification subscription fails.
    std::vector<Scan> scans;
    Client client;
    DWORD version = 0;
    auto status = WlanOpenHandle(WLAN_API_VERSION_2_0, nullptr, &version, client.put());
    WlanBuffer<WLAN_INTERFACE_INFO_LIST> adapters;
    if (status == ERROR_SUCCESS && client) status = WlanEnumInterfaces(client.get(), nullptr, adapters.put());
    if (status != ERROR_SUCCESS || !adapters || !adapters.get()->dwNumberOfItems) {
        list.blocked = status == ERROR_ACCESS_DENIED;
        return list;
    }
    if (!HasExistingCapabilityAccess(L"wiFiControl")) {
        list.blocked = true;
        return list;
    }
    for (DWORD i = 0; i < adapters.get()->dwNumberOfItems; ++i) {
        scans.push_back({adapters.get()->InterfaceInfo[i].InterfaceGuid,
            winrt::handle{CreateEventW(nullptr, TRUE, FALSE, nullptr)}});
    }
    bool denied = ScanAdapters(client.get(), scans);
    std::vector<WifiNetwork> raw;
    for (DWORD i = 0; i < adapters.get()->dwNumberOfItems; ++i) {
        const auto& adapter = adapters.get()->InterfaceInfo[i];
        WlanBuffer<WLAN_AVAILABLE_NETWORK_LIST> networks;
        status = WlanGetAvailableNetworkList(client.get(), &adapter.InterfaceGuid, 0, nullptr, networks.put());
        if (status == ERROR_ACCESS_DENIED) denied = true;
        if (status != ERROR_SUCCESS || !networks) continue;
        std::vector<WifiNetwork> adapterRows;
        adapterRows.reserve(networks.get()->dwNumberOfItems);
        for (DWORD j = 0; j < networks.get()->dwNumberOfItems; ++j) {
            auto row = FromWlanItem(adapter, networks.get()->Network[j]);
            if (!row.ssidBytes.empty()) adapterRows.push_back(std::move(row));
        }
        ReconcileActiveConnection(adapterRows, QueryActiveConnection(client.get(), adapter.InterfaceGuid));
        raw.insert(raw.end(),
            std::make_move_iterator(adapterRows.begin()), std::make_move_iterator(adapterRows.end()));
    }
    list.networks = NormalizeWifiNetworks(raw);
    list.blocked = denied && list.networks.empty();
    return list;
}

bool SelectWifi(const WifiNetwork& network) {
    if (network.ssidBytes.empty() || IsEqualGUID(network.adapter, GUID{}) ||
        (!network.connected && (!network.known || network.profile.empty())) ||
        !HasExistingCapabilityAccess(L"wiFiControl")) return false;

    Client client;
    DWORD version = 0;
    if (WlanOpenHandle(WLAN_API_VERSION_2_0, nullptr, &version, client.put()) != ERROR_SUCCESS || !client)
        return false;
    // WlanDisconnect takes only a GUID. Recheck in case the association changed.
    if (network.connected) {
        const bool temporary = !network.known && network.profile.empty();
        return CurrentNetwork(client.get(), network, temporary) &&
            WlanDisconnect(client.get(), &network.adapter, nullptr) == ERROR_SUCCESS;
    }

    WlanBuffer<WLAN_AVAILABLE_NETWORK_LIST> networks;
    if (WlanGetAvailableNetworkList(client.get(), &network.adapter, 0, nullptr, networks.put()) != ERROR_SUCCESS ||
        !networks) return false;
    for (DWORD i = 0; i < networks.get()->dwNumberOfItems; ++i) {
        const auto& item = networks.get()->Network[i];
        if (!(item.dwFlags & WLAN_AVAILABLE_NETWORK_HAS_PROFILE) || !SameNetwork(network, item)) continue;
        if (item.dwFlags & WLAN_AVAILABLE_NETWORK_CONNECTED) return true;
        if (!item.bNetworkConnectable) return false;
        WLAN_CONNECTION_PARAMETERS params{};
        params.wlanConnectionMode = wlan_connection_mode_profile;
        params.strProfile = network.profile.c_str();
        params.dot11BssType = item.dot11BssType;
        return WlanConnect(client.get(), &network.adapter, &params, nullptr) == ERROR_SUCCESS;
    }
    return false;
}

bool WifiNeedsPassword(const WifiNetwork& network) {
    return !network.known && !network.connected && network.secure && Authentication(network) != nullptr;
}

bool ConnectWifi(const WifiNetwork& network, const std::wstring& password) {
    if (network.connected) return false;
    if (network.known) return password.empty() && SelectWifi(network);
    const auto auth = Authentication(network);
    if (!auth || network.bssType != static_cast<unsigned>(dot11_BSS_type_infrastructure) ||
        IsEqualGUID(network.adapter, GUID{}) ||
        network.ssidBytes.empty() || network.ssidBytes.size() > DOT11_SSID_MAX_LENGTH ||
        network.ssid != DisplaySsid(network.ssidBytes) || !HasExistingCapabilityAccess(L"wiFiControl")) return false;

    Join join{network}; // The notification context outlives the WLAN handle.
    Client client;
    DWORD version = 0;
    if (!join.done || WlanOpenHandle(WLAN_API_VERSION_2_0, nullptr, &version, client.put()) != ERROR_SUCCESS ||
        !client) return false;
    WlanBuffer<WLAN_AVAILABLE_NETWORK_LIST> networks;
    if (WlanGetAvailableNetworkList(client.get(), &network.adapter, 0, nullptr, networks.put()) != ERROR_SUCCESS ||
        !networks) return false;
    for (DWORD i = 0; i < networks.get()->dwNumberOfItems; ++i) {
        const auto& item = networks.get()->Network[i];
        if (!SameNetwork(network, item)) continue;
        if (!item.bNetworkConnectable ||
            (item.dwFlags & (WLAN_AVAILABLE_NETWORK_HAS_PROFILE | WLAN_AVAILABLE_NETWORK_CONNECTED))) return false;
        if (WlanRegisterNotification(client.get(), WLAN_NOTIFICATION_SOURCE_ACM, FALSE, Joined, &join,
            nullptr, nullptr) != ERROR_SUCCESS) return false;
        // Smooth's Cmd::Check, without ever writing a failed password or
        // deleting a profile created by another application during the join.
        const bool completed = SubmitTemporary(client.get(), network, auth, password) &&
            WaitForSingleObject(join.done.get(), 15000) == WAIT_OBJECT_0;
        WlanRegisterNotification(client.get(), WLAN_NOTIFICATION_SOURCE_NONE, FALSE, nullptr, nullptr, nullptr, nullptr);
        if (!completed || !join.success || !CurrentNetwork(client.get(), network, true)) return false;
        const DWORD flags = WLAN_PROFILE_USER | WLAN_PROFILE_CONNECTION_MODE_SET_BY_CLIENT |
            (network.secure ? WLAN_PROFILE_CONNECTION_MODE_AUTO : 0);
        // A name collision or policy can disallow saving a successful connection.
        WlanSaveTemporaryProfile(client.get(), &network.adapter, network.ssid.c_str(), nullptr, flags, FALSE, nullptr);
        return true;
    }
    return false;
}

namespace {
namespace bt = winrt::Windows::Devices::Bluetooth;
using winrt::Windows::Devices::Enumeration::DeviceInformation;
using winrt::Windows::Devices::Enumeration::DeviceInformationKind;
using winrt::Windows::Devices::Enumeration::DeviceInformationCollection;
using winrt::Windows::Devices::Enumeration::DeviceWatcher;
using winrt::Windows::Devices::Enumeration::DevicePairingResultStatus;
using winrt::Windows::Foundation::AsyncStatus;
using DeviceQuery = winrt::Windows::Foundation::IAsyncOperation<DeviceInformationCollection>;

constexpr wchar_t Connected[] = L"System.Devices.Aep.IsConnected";
constexpr wchar_t Present[] = L"System.Devices.Aep.IsPresent";
constexpr wchar_t Protocol[] = L"System.Devices.Aep.ProtocolId";
constexpr wchar_t Address[] = L"System.Devices.Aep.DeviceAddress";
constexpr wchar_t EndpointContainer[] = L"System.Devices.Aep.ContainerId";
constexpr wchar_t DeviceContainer[] = L"System.Devices.ContainerId";
constexpr wchar_t BatteryLevel[] = L"{104EA319-6EE2-4701-BD47-8DDBF425BBE5} 2";

struct Endpoint {
    PairedDevice device;
    winrt::hstring address;
    // Classic and LE can report different containers for the same address.
    std::vector<winrt::guid> containers;
    bool Includes(const winrt::guid& id) const {
        return std::find(containers.begin(), containers.end(), id) != containers.end();
    }
};

DeviceQuery QueryPaired(bool lowEnergy) {
    try {
        const auto selector = lowEnergy ? bt::BluetoothLEDevice::GetDeviceSelectorFromPairingState(true)
                                        : bt::BluetoothDevice::GetDeviceSelectorFromPairingState(true);
        return DeviceInformation::FindAllAsync(selector, {Connected, EndpointContainer, Address},
            DeviceInformationKind::AssociationEndpoint);
    } catch (const winrt::hresult_error&) { return nullptr; }
}

template<class Visitor> void VisitDevices(const DeviceQuery& query, ULONGLONG deadline, Visitor visit) {
    if (!query) return;
    try {
        auto state = query.Status();
        const auto now = GetTickCount64();
        if (state == AsyncStatus::Started && now < deadline)
            state = query.wait_for(std::chrono::milliseconds(deadline - now));
        if (state == AsyncStatus::Started) query.Cancel();
        if (state != AsyncStatus::Completed) return;
        for (const auto& item : query.GetResults()) {
            try { visit(item); }
            catch (const winrt::hresult_error&) { /* A device can disappear mid-query. */ }
        }
    } catch (const winrt::hresult_error&) { /* Keep results from the other transport. */ }
}

void AddEndpoint(std::vector<Endpoint>& endpoints, const DeviceInformation& item, bool paired) {
    const auto id = item.Id();
    if (id.empty()) return;
    const auto name = item.Name();
    const auto properties = item.Properties();
    if (!paired) {
        const auto pairing = item.Pairing();
        if (name.empty() || pairing.IsPaired() || !pairing.CanPair() ||
            !winrt::unbox_value_or<bool>(properties.TryLookup(Present), true)) return;
    }
    const auto container = winrt::unbox_value_or<winrt::guid>(properties.TryLookup(EndpointContainer), {});
    const auto address = winrt::unbox_value_or<winrt::hstring>(properties.TryLookup(Address), L"");
    const bool connected = winrt::unbox_value_or<bool>(properties.TryLookup(Connected), false);

    // A single device can expose both classic and LE endpoints. Different
    // headsets of the same model may have identical display names.
    auto match = std::find_if(endpoints.begin(), endpoints.end(), [&](const Endpoint& endpoint) {
        return endpoint.device.id == id.c_str() || endpoint.Includes(container) || (!address.empty() &&
            CompareStringOrdinal(address.c_str(), -1, endpoint.address.c_str(), -1, TRUE) == CSTR_EQUAL);
    });
    if (match == endpoints.end()) {
        match = endpoints.emplace(endpoints.end());
        match->device.id = id.c_str();
        match->device.paired = paired;
    } else if (match->device.paired && !paired) {
        // A paired headset can advertise an additional unpaired LE endpoint.
        return;
    }
    match->device.connected = match->device.connected || connected;
    if (match->device.name.empty()) match->device.name = name.c_str();
    if (match->address.empty()) match->address = address;
    if (container != winrt::guid{} && !match->Includes(container)) match->containers.push_back(container);
}

// Unpaired selectors trigger discovery. Keep partial results even when the
// radio's complete discovery cycle takes longer than the page's snapshot.
class NearbyQuery {
    struct State {
        std::mutex mutex;
        std::map<winrt::hstring, DeviceInformation> devices;
        winrt::handle complete{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    };
    // WinRT can deliver a final update after Stop. No callback owns a pointer
    // to the panel, the caller's vector, or this stack object.
    std::shared_ptr<State> state_ = std::make_shared<State>();
    DeviceWatcher watcher_{nullptr};
public:
    explicit NearbyQuery(bool lowEnergy) {
        if (!state_->complete) return;
        try {
            const auto selector = lowEnergy ? bt::BluetoothLEDevice::GetDeviceSelectorFromPairingState(false)
                                            : bt::BluetoothDevice::GetDeviceSelectorFromPairingState(false);
            auto watcher = DeviceInformation::CreateWatcher(selector, {Connected, EndpointContainer, Address, Present},
                DeviceInformationKind::AssociationEndpoint);
            watcher.Added([state = state_](const auto&, const DeviceInformation& item) {
                std::lock_guard lock(state->mutex);
                state->devices.insert_or_assign(item.Id(), item);
            });
            watcher.Updated([state = state_](const auto&, const auto& update) {
                std::lock_guard lock(state->mutex);
                const auto found = state->devices.find(update.Id());
                if (found != state->devices.end()) found->second.Update(update);
            });
            watcher.Removed([state = state_](const auto&, const auto& update) {
                std::lock_guard lock(state->mutex);
                state->devices.erase(update.Id());
            });
            watcher.EnumerationCompleted([state = state_](const auto&, const auto&) {
                SetEvent(state->complete.get());
            });
            watcher.Start();
            watcher_ = std::move(watcher);
        } catch (const winrt::hresult_error&) { /* Paired devices are still available. */ }
    }
    ~NearbyQuery() {
        try { if (watcher_) watcher_.Stop(); } catch (const winrt::hresult_error&) {}
    }
    void Collect(std::vector<Endpoint>& endpoints, ULONGLONG deadline) {
        if (!watcher_) return;
        const auto now = GetTickCount64();
        if (now < deadline) WaitForSingleObject(state_->complete.get(), static_cast<DWORD>(deadline - now));
        std::map<winrt::hstring, DeviceInformation> devices;
        {
            std::lock_guard lock(state_->mutex);
            devices.swap(state_->devices);
        }
        for (const auto& entry : devices) {
            try { AddEndpoint(endpoints, entry.second, false); }
            catch (const winrt::hresult_error&) { /* The endpoint left during scanning. */ }
        }
    }
};

void AddBattery(std::vector<Endpoint>& endpoints, const DeviceInformation& item) {
    const auto properties = item.Properties();
    const auto level = winrt::unbox_value_or<std::uint8_t>(properties.TryLookup(BatteryLevel), 255);
    if (level > 100) return;
    const auto container = winrt::unbox_value_or<winrt::guid>(properties.TryLookup(DeviceContainer), {});
    if (container != winrt::guid{}) {
        for (auto& endpoint : endpoints) {
            if (!endpoint.Includes(container)) continue;
            if (endpoint.device.connected) endpoint.device.battery = level;
            return;
        }
    }

    // Some drivers omit the container. Use Smooth's name prefix match
    // only if the longest prefix is unique and no container contradicts it.
    const auto name = item.Name();
    PairedDevice* best = nullptr;
    bool ambiguous = false;
    for (auto& endpoint : endpoints) {
        auto& device = endpoint.device;
        if (device.name.empty() || device.name.size() > name.size()) continue;
        const auto size = static_cast<int>(device.name.size());
        if (CompareStringOrdinal(name.c_str(), size, device.name.c_str(), size, TRUE) != CSTR_EQUAL) continue;
        if (!best || best->name.size() < device.name.size()) {
            best = &device;
            ambiguous = container != winrt::guid{} && !endpoint.containers.empty();
        } else if (best->name.size() == device.name.size()) {
            ambiguous = true;
        }
    }
    if (best && best->connected && !ambiguous && !best->battery) best->battery = level;
}
}  // namespace

std::vector<PairedDevice> ReadPairedDevices() {
    std::vector<Endpoint> endpoints;
    const auto start = GetTickCount64();
    const auto deadline = start + 1500;
    const auto classic = QueryPaired(false);
    const auto lowEnergy = QueryPaired(true);
    NearbyQuery availableClassic(false), availableLE(true);
    const auto collect = [&](const DeviceInformation& item) { AddEndpoint(endpoints, item, true); };
    VisitDevices(classic, deadline, collect);
    VisitDevices(lowEnergy, deadline, collect);

    // Read the driver's existing property only. Never open a GATT session,
    // pair, or change radio state to obtain a missing battery percentage.
    if (std::any_of(endpoints.begin(), endpoints.end(), [](const Endpoint& e) { return e.device.connected; })) {
        try {
            const auto query = DeviceInformation::FindAllAsync(L"System.Devices.DeviceInstanceId:~<\"BTH\"",
                {BatteryLevel, DeviceContainer}, DeviceInformationKind::Device);
            VisitDevices(query, GetTickCount64() + 800,
                [&](const DeviceInformation& item) { AddBattery(endpoints, item); });
        } catch (const winrt::hresult_error&) { /* Battery information is optional. */ }
    }

    availableClassic.Collect(endpoints, start + 2500);
    availableLE.Collect(endpoints, start + 2500);
    std::vector<PairedDevice> devices;
    for (auto& endpoint : endpoints) {
        if (!endpoint.device.name.empty()) devices.push_back(std::move(endpoint.device));
    }
    std::stable_sort(devices.begin(), devices.end(), [](const PairedDevice& a, const PairedDevice& b) {
        if (a.paired != b.paired) return a.paired;
        if (a.connected != b.connected) return a.connected;
        return CompareStringOrdinal(a.name.c_str(), -1, b.name.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    });
    return devices;
}

bool PairBluetooth(const PairedDevice& device) {
    if (device.paired || device.id.empty()) return false;
    try {
        // Re-open the exact Bluetooth association endpoint, never a name match.
        const auto lookup = DeviceInformation::CreateFromIdAsync(device.id, {Protocol, Present},
            DeviceInformationKind::AssociationEndpoint);
        const auto state = lookup.wait_for(std::chrono::seconds(3));
        if (state == AsyncStatus::Started) lookup.Cancel();
        if (state != AsyncStatus::Completed) return false;
        const auto item = lookup.GetResults();
        if (!item || device.id != item.Id().c_str()) return false;
        const auto properties = item.Properties();
        constexpr winrt::guid classic{"e0cbf06c-cd8b-4647-bb8a-263b43f0f974"};
        constexpr winrt::guid lowEnergy{"bb7bb05e-5972-42b5-94fc-76eaa7084d49"};
        const auto protocol = winrt::unbox_value_or<winrt::guid>(properties.TryLookup(Protocol), {});
        if (protocol != classic && protocol != lowEnergy) return false;
        const auto pairing = item.Pairing();
        if (pairing.IsPaired()) return true;
        if (!pairing.CanPair() || !winrt::unbox_value_or<bool>(properties.TryLookup(Present), true)) return false;

        // Basic pairing leaves all PIN / confirmation UI to Windows.
        const auto operation = pairing.PairAsync();
        const auto completed = operation.wait_for(std::chrono::seconds(45));
        if (completed == AsyncStatus::Started) operation.Cancel();
        if (completed != AsyncStatus::Completed) return false;
        const auto status = operation.GetResults().Status();
        return status == DevicePairingResultStatus::Paired || status == DevicePairingResultStatus::AlreadyPaired;
    } catch (const winrt::hresult_error&) { return false; }
}

}  // namespace lume::platform::windows::control_center
