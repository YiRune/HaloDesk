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
#include <chrono>
#include <cstdint>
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

std::wstring DisplaySsid(std::string_view bytes) {
    wchar_t text[DOT11_SSID_MAX_LENGTH]{};
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(),
        static_cast<int>(bytes.size()), text, DOT11_SSID_MAX_LENGTH);
    if (size && std::none_of(text, text + size, [](wchar_t c) { return c < L' '; }))
        return std::wstring(text, static_cast<std::size_t>(size));

    // Arbitrary bytes (including embedded NULs) must not truncate a row.
    constexpr wchar_t hex[] = L"0123456789ABCDEF";
    std::wstring result = L"0x";
    for (const auto c : bytes) {
        const auto byte = static_cast<unsigned char>(c);
        result += hex[byte >> 4];
        result += hex[byte & 15];
    }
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
bool SameNetwork(const WifiNetwork& row, const WLAN_AVAILABLE_NETWORK& item) {
    return SsidBytes(item.dot11Ssid) == row.ssidBytes && Text(item.strProfileName) == row.profile &&
        row.bssType == static_cast<unsigned>(item.dot11BssType) &&
        row.secure == (item.bSecurityEnabled != FALSE) &&
        row.authentication == static_cast<unsigned>(item.dot11DefaultAuthAlgorithm) &&
        row.cipher == static_cast<unsigned>(item.dot11DefaultCipherAlgorithm);
}

void AddNetwork(WifiList& list, const WLAN_INTERFACE_INFO& adapter, const WLAN_AVAILABLE_NETWORK& item) {
    const auto bytes = SsidBytes(item.dot11Ssid);
    if (bytes.empty()) return;
    auto match = std::find_if(list.networks.begin(), list.networks.end(), [&](const WifiNetwork& row) {
        return IsEqualGUID(row.adapter, adapter.InterfaceGuid) && SameNetwork(row, item);
    });
    const auto signal = static_cast<int>(std::min<ULONG>(item.wlanSignalQuality, 100));
    const bool connected = (item.dwFlags & WLAN_AVAILABLE_NETWORK_CONNECTED) != 0;
    const bool known = (item.dwFlags & WLAN_AVAILABLE_NETWORK_HAS_PROFILE) != 0 && item.strProfileName[0] != L'\0';
    if (match != list.networks.end()) {
        match->signal = std::max(match->signal, signal);
        match->connected = match->connected || connected;
        match->known = match->known || known;
        return;
    }
    WifiNetwork row;
    row.ssid = DisplaySsid(bytes);
    row.profile = Text(item.strProfileName);
    row.adapter = adapter.InterfaceGuid;
    row.signal = signal;
    row.secure = item.bSecurityEnabled != FALSE;
    row.known = known;
    row.connected = connected;
    row.ssidBytes = bytes;
    row.adapterName = Text(adapter.strInterfaceDescription);
    row.bssType = static_cast<unsigned>(item.dot11BssType);
    row.authentication = static_cast<unsigned>(item.dot11DefaultAuthAlgorithm);
    row.cipher = static_cast<unsigned>(item.dot11DefaultCipherAlgorithm);
    list.networks.push_back(std::move(row));
}

bool DisconnectCurrent(HANDLE client, const WifiNetwork& row) {
    // WlanDisconnect takes only a GUID. Recheck the live association in
    // case the user or auto-connect switched networks since the last scan.
    WlanBuffer<void> buffer;
    DWORD size = 0;
    if (WlanQueryInterface(client, &row.adapter, wlan_intf_opcode_current_connection, nullptr,
        &size, buffer.put(), nullptr) != ERROR_SUCCESS || !buffer || size < sizeof(WLAN_CONNECTION_ATTRIBUTES))
        return false;
    const auto& current = *static_cast<const WLAN_CONNECTION_ATTRIBUTES*>(buffer.get());
    const auto& link = current.wlanAssociationAttributes;
    if (current.isState != wlan_interface_state_connected || Text(current.strProfileName) != row.profile ||
        SsidBytes(link.dot11Ssid) != row.ssidBytes || static_cast<unsigned>(link.dot11BssType) != row.bssType ||
        (current.wlanSecurityAttributes.bSecurityEnabled != FALSE) != row.secure) return false;
    return WlanDisconnect(client, &row.adapter, nullptr) == ERROR_SUCCESS;
}

}  // namespace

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
    for (DWORD i = 0; i < adapters.get()->dwNumberOfItems; ++i) {
        const auto& adapter = adapters.get()->InterfaceInfo[i];
        WlanBuffer<WLAN_AVAILABLE_NETWORK_LIST> networks;
        status = WlanGetAvailableNetworkList(client.get(), &adapter.InterfaceGuid, 0, nullptr, networks.put());
        if (status == ERROR_ACCESS_DENIED) denied = true;
        if (status != ERROR_SUCCESS || !networks) continue;
        for (DWORD j = 0; j < networks.get()->dwNumberOfItems; ++j)
            AddNetwork(list, adapter, networks.get()->Network[j]);
    }
    list.blocked = denied && list.networks.empty();
    std::stable_sort(list.networks.begin(), list.networks.end(), [](const WifiNetwork& a, const WifiNetwork& b) {
        if (a.connected != b.connected) return a.connected;
        if (a.known != b.known) return a.known;
        return a.signal > b.signal;
    });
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
    if (network.connected) return DisconnectCurrent(client.get(), network);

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

namespace {
namespace bt = winrt::Windows::Devices::Bluetooth;
using winrt::Windows::Devices::Enumeration::DeviceInformation;
using winrt::Windows::Devices::Enumeration::DeviceInformationKind;
using winrt::Windows::Devices::Enumeration::DeviceInformationCollection;
using winrt::Windows::Foundation::AsyncStatus;
using DeviceQuery = winrt::Windows::Foundation::IAsyncOperation<DeviceInformationCollection>;

constexpr wchar_t Connected[] = L"System.Devices.Aep.IsConnected";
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

void AddEndpoint(std::vector<Endpoint>& endpoints, const DeviceInformation& item) {
    const auto name = item.Name();
    const auto properties = item.Properties();
    const auto container = winrt::unbox_value_or<winrt::guid>(properties.TryLookup(EndpointContainer), {});
    const auto address = winrt::unbox_value_or<winrt::hstring>(properties.TryLookup(Address), L"");
    const bool connected = winrt::unbox_value_or<bool>(properties.TryLookup(Connected), false);

    // A single device can expose both classic and LE endpoints. Different
    // headsets of the same model may have identical display names.
    auto match = std::find_if(endpoints.begin(), endpoints.end(), [&](const Endpoint& endpoint) {
        return endpoint.Includes(container) || (!address.empty() &&
            CompareStringOrdinal(address.c_str(), -1, endpoint.address.c_str(), -1, TRUE) == CSTR_EQUAL);
    });
    if (match == endpoints.end()) match = endpoints.emplace(endpoints.end());
    match->device.connected = match->device.connected || connected;
    if (match->device.name.empty()) match->device.name = name.c_str();
    if (match->address.empty()) match->address = address;
    if (container != winrt::guid{} && !match->Includes(container)) match->containers.push_back(container);
}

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
    const auto deadline = GetTickCount64() + 1500;
    const auto classic = QueryPaired(false);
    const auto lowEnergy = QueryPaired(true);
    const auto collect = [&](const DeviceInformation& item) { AddEndpoint(endpoints, item); };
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

    std::vector<PairedDevice> devices;
    for (auto& endpoint : endpoints) {
        if (!endpoint.device.name.empty()) devices.push_back(std::move(endpoint.device));
    }
    std::stable_sort(devices.begin(), devices.end(), [](const PairedDevice& a, const PairedDevice& b) {
        if (a.connected != b.connected) return a.connected;
        return CompareStringOrdinal(a.name.c_str(), -1, b.name.c_str(), -1, TRUE) == CSTR_LESS_THAN;
    });
    return devices;
}

}  // namespace lume::platform::windows::control_center
