// Per-monitor brightness adapted from Smooth (54532c464760170e32c128003fa35e560bff170e,
// crates/platform/src/power.rs). Copyright (c) 2026 Smooth contributors,
// GPL-3.0-only (see vendor/smooth/LICENSE-GPL-3.0). Ported to C++ on 2026-12-26.
#include "platform/windows/control_center/panel_devices.h"

#include <windows.h>
#include <physicalmonitorenumerationapi.h>
#include <highlevelmonitorconfigurationapi.h>
#include <lowlevelmonitorconfigurationapi.h>
#include <oleauto.h>
#ifdef GetObject
#undef GetObject
#endif
#include <wbemidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace lume::platform::windows::control_center {
namespace {

using Microsoft::WRL::ComPtr;

constexpr DWORD kIoctlQueryBrightness = 0x00230498u;
constexpr DWORD kIoctlSetBrightness = 0x0023049Cu;
constexpr BYTE kVcpLuminance = 0x10u;
constexpr UINT32 kHdrDimmest = 1000u;
constexpr UINT32 kHdrStep = 50u;
constexpr INT32 kDisplayConfigColorInfo2 = 15;
constexpr UINT32 kDisplayConfigColorModeHdr = 2u;
constexpr INT32 kDisplayConfigSetSdrWhite = static_cast<INT32>(0xFFFFFFEEu);

struct AdvancedColorInfo2 {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header{};
    UINT32 flags = 0;
    UINT32 encoding = 0;
    UINT32 bits = 0;
    UINT32 mode = 0;
};
struct SetSdrWhiteLevel {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header{};
    UINT32 white = 0;
    BYTE last = 0;
};
static_assert(sizeof(AdvancedColorInfo2) == 36);
static_assert(sizeof(SetSdrWhiteLevel) == 28);

struct BstrGuard {
    BSTR value = nullptr;
    explicit BstrGuard(const wchar_t* text) : value(text ? SysAllocString(text) : nullptr) {}
    ~BstrGuard() { if (value) SysFreeString(value); }
    BstrGuard(const BstrGuard&) = delete;
    BstrGuard& operator=(const BstrGuard&) = delete;
};

struct VariantGuard {
    VARIANT value{};
    VariantGuard() { VariantInit(&value); }
    ~VariantGuard() { VariantClear(&value); }
    VariantGuard(const VariantGuard&) = delete;
    VariantGuard& operator=(const VariantGuard&) = delete;
};

struct ComInitGuard {
    bool initialized = false;
    ComInitGuard() {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        initialized = SUCCEEDED(hr);
    }
    ~ComInitGuard() { if (initialized) CoUninitialize(); }
    ComInitGuard(const ComInitGuard&) = delete;
    ComInitGuard& operator=(const ComInitGuard&) = delete;
};

template <class T>
DISPLAYCONFIG_DEVICE_INFO_HEADER MakeTargetHeader(INT32 type, const DISPLAYCONFIG_PATH_TARGET_INFO& target) noexcept {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header{};
    header.type = static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(type);
    header.size = static_cast<UINT32>(sizeof(T));
    header.adapterId = target.adapterId;
    header.id = target.id;
    return header;
}

bool IsBuiltInTechnology(DISPLAYCONFIG_VIDEO_OUTPUT_TECHNOLOGY tech) noexcept {
    return tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL ||
           tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_LVDS ||
           tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED ||
           tech == DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED;
}

// Extracts "DISPLAY\MODEL\INSTANCE" from a DisplayConfig "\\?\DISPLAY#MODEL#INSTANCE#{guid}" path.
std::wstring InstancePrefixFromDevicePath(const std::wstring& devicePath) {
    const std::wstring prefix = L"\\\\?\\";
    std::wstring trimmed = devicePath.rfind(prefix, 0) == 0 ? devicePath.substr(prefix.size()) : devicePath;
    const auto guidPos = trimmed.rfind(L"#{");
    if (guidPos != std::wstring::npos) trimmed.resize(guidPos);
    for (wchar_t& ch : trimmed) {
        if (ch == L'#') ch = L'\\';
    }
    return trimmed;
}

// WMI appends a numeric instance suffix. A partial hardware ID is never a match.
bool MatchesInstance(const std::wstring& text, const std::wstring& prefix) noexcept {
    if (prefix.empty() || text.size() < prefix.size() ||
        _wcsnicmp(text.c_str(), prefix.c_str(), prefix.size()) != 0) return false;
    if (text.size() == prefix.size()) return true;
    return text[prefix.size()] == L'_' && text.size() > prefix.size() + 1 &&
           text.find_first_not_of(L"0123456789", prefix.size() + 1) == std::wstring::npos;
}

struct MonitorRouting {
    DISPLAYCONFIG_PATH_TARGET_INFO target{};
    std::wstring instance, friendly;
    bool singleInternal = false;

    bool SameTarget(const MonitorRouting& other) const {
        return target.adapterId.LowPart == other.target.adapterId.LowPart &&
               target.adapterId.HighPart == other.target.adapterId.HighPart &&
               target.id == other.target.id && target.outputTechnology == other.target.outputTechnology &&
               instance == other.instance;
    }
};

std::optional<MonitorRouting> ResolveMonitorRouting(HMONITOR monitor) {
    MONITORINFOEXW monitorInfo{};
    monitorInfo.cbSize = sizeof(monitorInfo);
    if (!GetMonitorInfoW(monitor, &monitorInfo) || !monitorInfo.szDevice[0]) return {};
    MonitorRouting routing;
    UINT32 pathCount = 0;
    UINT32 modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS ||
        pathCount == 0) {
        return {};
    }
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(),
                           &modeCount, modes.data(), nullptr) != ERROR_SUCCESS) {
        return {};
    }
    paths.resize(pathCount);
    unsigned internalCount = 0;
    bool found = false;
    for (const auto& path : paths) {
        if (IsBuiltInTechnology(path.targetInfo.outputTechnology)) ++internalCount;
        DISPLAYCONFIG_SOURCE_DEVICE_NAME sourceName{};
        sourceName.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        sourceName.header.size = sizeof(sourceName);
        sourceName.header.adapterId = path.sourceInfo.adapterId;
        sourceName.header.id = path.sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&sourceName.header) != ERROR_SUCCESS) return {};
        if (_wcsicmp(sourceName.viewGdiDeviceName, monitorInfo.szDevice) != 0) continue;
        // One desktop source may drive several cloned targets.
        if (found || !path.targetInfo.targetAvailable) return {};
        found = true;
        routing.target = path.targetInfo;
    }
    if (!found) return {};
    DISPLAYCONFIG_TARGET_DEVICE_NAME name{};
    name.header = MakeTargetHeader<DISPLAYCONFIG_TARGET_DEVICE_NAME>(
        DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, routing.target);
    if (DisplayConfigGetDeviceInfo(&name.header) != ERROR_SUCCESS) return {};
    routing.instance = InstancePrefixFromDevicePath(name.monitorDevicePath);
    routing.friendly = name.monitorFriendlyDeviceName;
    if (routing.instance.empty()) return {};
    routing.singleInternal = internalCount == 1;
    return routing;
}

// The LCD alias is global. Use only for a single confirmed internal panel.
std::optional<int> InternalLcdBrightness(std::optional<int> set, BYTE& policy) {
    HANDLE device = CreateFileW(L"\\\\.\\LCD", 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                nullptr, OPEN_EXISTING, 0, nullptr);
    if (device == INVALID_HANDLE_VALUE) return {};
    struct Guard {
        HANDLE handle;
        ~Guard() { CloseHandle(handle); }
    } guard{device};
    DWORD returned = 0;
    BYTE payload[3]{};
    if (!DeviceIoControl(device, kIoctlQueryBrightness, nullptr, 0,
                         payload, sizeof(payload), &returned, nullptr) ||
        returned != sizeof(payload) || (payload[0] != 1 && payload[0] != 2) ||
        payload[payload[0]] > 100) return {};
    constexpr DWORD querySupported = 0x00230494u;
    BYTE levels[256]{};
    if (!DeviceIoControl(device, querySupported, nullptr, 0, levels, sizeof(levels), &returned, nullptr) ||
        !returned || returned > sizeof(levels)) return {};
    for (DWORD i = 0; i < returned; ++i) {
        if (levels[i] > 100) return {};
    }
    if (!set) {
        policy = payload[0];
        return payload[policy];
    }
    if (policy != payload[0]) return {};
    // Preserve the inactive power policy and choose a supported brightness step.
    payload[policy] = *std::min_element(levels, levels + returned, [&](BYTE a, BYTE b) {
        return std::abs(*set - a) < std::abs(*set - b);
    });
    if (!DeviceIoControl(device, kIoctlSetBrightness, payload, sizeof(payload),
                         nullptr, 0, &returned, nullptr)) return {};
    return payload[policy];
}

bool ConnectWmiRoot(ComPtr<IWbemServices>& services) {
    ComPtr<IWbemLocator> locator;
    if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&locator)))) {
        return false;
    }
    BstrGuard ns(L"ROOT\\WMI");
    if (!ns.value) return false;
    if (FAILED(locator->ConnectServer(ns.value, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &services)) ||
        !services) {
        return false;
    }
    const HRESULT blanket = CoSetProxyBlanket(
        services.Get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
        RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
    return SUCCEEDED(blanket);
}

// WMI root\wmi fallback for internal panels when \\.\LCD is unavailable.
std::optional<int> InternalWmiBrightness(const std::wstring& instancePrefix, std::optional<int> set,
                                         std::wstring& wmiName) {
    ComInitGuard com;
    ComPtr<IWbemServices> services;
    if (!com.initialized || !ConnectWmiRoot(services)) return {};

    BstrGuard wql(L"WQL");
    BstrGuard query(set ? L"SELECT Active, InstanceName FROM WmiMonitorBrightnessMethods"
                        : L"SELECT Active, CurrentBrightness, InstanceName FROM WmiMonitorBrightness");
    if (!wql.value || !query.value) return {};

    ComPtr<IEnumWbemClassObject> enumerator;
    if (FAILED(services->ExecQuery(wql.value, query.value,
                                   WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY | WBEM_FLAG_ENSURE_LOCATABLE,
                                   nullptr, &enumerator)) || !enumerator) {
        return {};
    }

    std::wstring matched;
    std::wstring objectPath;
    int brightness = -1;
    for (;;) {
        ComPtr<IWbemClassObject> item;
        ULONG count = 0;
        const HRESULT hr = enumerator->Next(1500, 1, &item, &count);
        if (hr == WBEM_S_FALSE && count == 0) break;
        if (hr != S_OK || count != 1 || !item) return {};
        VariantGuard activeVar;
        if (FAILED(item->Get(L"Active", 0, &activeVar.value, nullptr, nullptr)) ||
            activeVar.value.vt != VT_BOOL) return {};
        if (activeVar.value.boolVal == VARIANT_FALSE) continue;

        VariantGuard instVar;
        if (FAILED(item->Get(L"InstanceName", 0, &instVar.value, nullptr, nullptr)) ||
            instVar.value.vt != VT_BSTR || !instVar.value.bstrVal) return {};
        if (!MatchesInstance(instVar.value.bstrVal, instancePrefix)) continue;
        if (!matched.empty()) return {};
        matched = instVar.value.bstrVal;
        if (set && _wcsicmp(matched.c_str(), wmiName.c_str()) != 0) return {};
        if (set) {
            VariantGuard pathVar;
            if (FAILED(item->Get(L"__PATH", 0, &pathVar.value, nullptr, nullptr)) ||
                pathVar.value.vt != VT_BSTR || !pathVar.value.bstrVal) {
                return {};
            }
            objectPath = pathVar.value.bstrVal;
        } else {
            VariantGuard levelVar;
            if (FAILED(item->Get(L"CurrentBrightness", 0, &levelVar.value, nullptr, nullptr))) return {};
            if (levelVar.value.vt == VT_UI1) brightness = static_cast<int>(levelVar.value.bVal);
            else if (levelVar.value.vt == VT_I4) brightness = levelVar.value.lVal;
            else if (levelVar.value.vt == VT_UI4) brightness = static_cast<int>(levelVar.value.ulVal);
            else return {};
        }
    }
    if (matched.empty()) return {};
    if (!set) {
        if (brightness < 0 || brightness > 100) return {};
        wmiName = matched;
        return brightness;
    }
    if (objectPath.empty()) return {};

    BstrGuard className(L"WmiMonitorBrightnessMethods");
    BstrGuard methodName(L"WmiSetBrightness");
    BstrGuard instancePath(objectPath.c_str());
    if (!className.value || !methodName.value || !instancePath.value) return {};

    ComPtr<IWbemClassObject> cls;
    ComPtr<IWbemClassObject> inParamsDef;
    ComPtr<IWbemClassObject> inParams;
    if (FAILED(services->GetObject(className.value, 0, nullptr, &cls, nullptr)) || !cls ||
        FAILED(cls->GetMethod(methodName.value, 0, &inParamsDef, nullptr)) || !inParamsDef ||
        FAILED(inParamsDef->SpawnInstance(0, &inParams)) || !inParams) {
        return {};
    }

    const int clamped = std::clamp(*set, 0, 100);
    VariantGuard timeoutVar;
    timeoutVar.value.vt = VT_I4;
    timeoutVar.value.lVal = 0;
    VariantGuard levelVar;
    levelVar.value.vt = VT_UI1;
    levelVar.value.bVal = static_cast<BYTE>(clamped);
    if (FAILED(inParams->Put(L"Timeout", 0, &timeoutVar.value, 0)) ||
        FAILED(inParams->Put(L"Brightness", 0, &levelVar.value, 0))) {
        return {};
    }

    ComPtr<IWbemClassObject> output;
    if (services->ExecMethod(instancePath.value, methodName.value, 0, nullptr,
                             inParams.Get(), &output, nullptr) != S_OK || !output) return {};
    VariantGuard result;
    if (FAILED(output->Get(L"ReturnValue", 0, &result.value, nullptr, nullptr)) ||
        !((result.value.vt == VT_I4 && result.value.lVal == 0) ||
          (result.value.vt == VT_UI4 && result.value.ulVal == 0))) return {};
    return clamped;
}

std::optional<bool> ShowsHdr(const DISPLAYCONFIG_PATH_TARGET_INFO& target) noexcept {
    AdvancedColorInfo2 info2{};
    info2.header = MakeTargetHeader<AdvancedColorInfo2>(kDisplayConfigColorInfo2, target);
    if (DisplayConfigGetDeviceInfo(&info2.header) == ERROR_SUCCESS) {
        if (info2.mode > kDisplayConfigColorModeHdr) return {};
        return info2.mode == kDisplayConfigColorModeHdr;
    }
    DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO info{};
    info.header = MakeTargetHeader<DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO>(
        DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO, target);
    const LONG status = DisplayConfigGetDeviceInfo(&info.header);
    if (status == ERROR_NOT_SUPPORTED) return false;
    if (status != ERROR_SUCCESS) return {};
    // Legacy advancedColorEnabled can also mean forced wide-gamut SDR.
    // Do not infer a writable channel from an ambiguous active mode.
    if ((info.value & 6u) == 6u) return {};
    return (info.value & 2u) != 0u;
}

int HdrLevelFromWhite(UINT32 white) noexcept {
    const UINT32 delta = white > kHdrDimmest ? white - kHdrDimmest : 0u;
    const double pct = static_cast<double>(delta) / static_cast<double>(kHdrStep);
    return std::clamp(static_cast<int>(std::lround(pct)), 0, 100);
}

UINT32 HdrWhiteFromLevel(int level) noexcept {
    const UINT32 clamped = static_cast<UINT32>(std::clamp(level, 0, 100));
    return kHdrDimmest + kHdrStep * clamped;
}

// External HDR SDR-content brightness (Smooth power.rs::hdr); never uses gamma.
std::optional<int> ExternalHdrBrightness(const DISPLAYCONFIG_PATH_TARGET_INFO& target,
                                         std::optional<int> set) {
    DISPLAYCONFIG_SDR_WHITE_LEVEL white{};
    white.header = MakeTargetHeader<DISPLAYCONFIG_SDR_WHITE_LEVEL>(
        DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL, target);
    if (DisplayConfigGetDeviceInfo(&white.header) != ERROR_SUCCESS || !white.SDRWhiteLevel) return {};
    if (!set) return HdrLevelFromWhite(white.SDRWhiteLevel);
    SetSdrWhiteLevel request{};
    request.header = MakeTargetHeader<SetSdrWhiteLevel>(kDisplayConfigSetSdrWhite, target);
    request.white = HdrWhiteFromLevel(*set);
    request.last = 1u;
    if (DisplayConfigSetDeviceInfo(&request.header) != ERROR_SUCCESS) return {};
    return set;
}

// Dynamically loaded Dxva2.dll for both high-level DDC/CI and low-level VCP 0x10.
struct DdcApi {
    HMODULE lib = LoadLibraryExW(L"Dxva2.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    template <class T>
    T Get(const char* name) const noexcept {
        if (!lib) return nullptr;
        const FARPROC proc = GetProcAddress(lib, name);
        if (!proc) return nullptr;
        T fn = nullptr;
        static_assert(sizeof(fn) == sizeof(proc));
        std::memcpy(&fn, &proc, sizeof(fn));
        return fn;
    }
    decltype(&GetNumberOfPhysicalMonitorsFromHMONITOR) count =
        Get<decltype(count)>("GetNumberOfPhysicalMonitorsFromHMONITOR");
    decltype(&GetPhysicalMonitorsFromHMONITOR) open =
        Get<decltype(open)>("GetPhysicalMonitorsFromHMONITOR");
    decltype(&DestroyPhysicalMonitors) closeAll =
        Get<decltype(closeAll)>("DestroyPhysicalMonitors");
    decltype(&GetMonitorCapabilities) capabilities =
        Get<decltype(capabilities)>("GetMonitorCapabilities");
    decltype(&GetMonitorBrightness) readHigh =
        Get<decltype(readHigh)>("GetMonitorBrightness");
    decltype(&SetMonitorBrightness) writeHigh =
        Get<decltype(writeHigh)>("SetMonitorBrightness");
    decltype(&GetVCPFeatureAndVCPFeatureReply) readVcp =
        Get<decltype(readVcp)>("GetVCPFeatureAndVCPFeatureReply");
    decltype(&SetVCPFeature) writeVcp =
        Get<decltype(writeVcp)>("SetVCPFeature");
    DdcApi() = default;
    ~DdcApi() { if (lib) FreeLibrary(lib); }
    DdcApi(const DdcApi&) = delete;
    DdcApi& operator=(const DdcApi&) = delete;
};

enum class Channel { None, Lcd, Wmi, Hdr, High, Vcp };

struct Binding {
    MonitorRouting routing;
    Channel channel = Channel::None;
    std::wstring wmiName;
    BYTE policy = 0;
    DWORD minimum = 0;
    DWORD maximum = 0;
};

// Async reads and queued writes can run on different threads. Reserve one
// entry per monitor, releasing the cache lock before any driver or COM call.
struct Slot {
    HMONITOR monitor = nullptr;
    bool busy = false;
    Binding binding;
};
struct BindingCache {
    std::array<Slot, 16> slots{};
    std::mutex mutex;
    std::condition_variable ready;
};

BindingCache& MonitorCache() {
    // Thread-pool reads may outlive panel teardown and global destructors.
    // Keep only this bounded table alive; it never owns a device handle.
    static auto* const cache = new BindingCache;
    return *cache;
}

class Reservation {
public:
    explicit Reservation(HMONITOR monitor) {
        std::unique_lock lock(cache.mutex);
        cache.ready.wait(lock, [this, monitor] {
            Slot* available = nullptr;
            for (auto& entry : cache.slots) {
                if (entry.monitor == monitor) {
                    if (entry.busy) return false;
                    slot = &entry;
                    return true;
                }
                if (!entry.busy && (!available || !entry.monitor)) available = &entry;
            }
            if (!available) return false;
            slot = available;
            slot->monitor = monitor;
            slot->binding = {};
            return true;
        });
        slot->busy = true;
    }
    ~Reservation() {
        {
            std::lock_guard lock(cache.mutex);
            slot->busy = false;
        }
        cache.ready.notify_all();
    }
    Reservation(const Reservation&) = delete;
    Reservation& operator=(const Reservation&) = delete;
    Binding& Get() const noexcept { return slot->binding; }
private:
    BindingCache& cache = MonitorCache();
    Slot* slot = nullptr;
};

std::optional<int> DdcBrightness(const DdcApi& api, HMONITOR monitor, Binding& binding,
                                 std::optional<int> set) {
    PHYSICAL_MONITOR panel{};
    if (!api.open || !api.closeAll || !api.open(monitor, 1, &panel)) return {};
    struct Guard {
        const DdcApi& driver;
        PHYSICAL_MONITOR* physical;
        ~Guard() { driver.closeAll(1, physical); }
    } guard{api, &panel};
    // Dxva2 supplies an opaque identifier. Some drivers use zero for the
    // first physical display. A successful enumeration followed by a valid
    // range read identifies a usable channel, even for that display.
    const HANDLE handle = panel.hPhysicalMonitor;
    if (handle == INVALID_HANDLE_VALUE) return {};

    DWORD lo = 0, current = 0, hi = 0;
    DWORD caps = 0, temperatures = 0;
    const bool high = (!set || binding.channel == Channel::High) &&
        api.readHigh && api.writeHigh &&
        (set || (api.capabilities && api.capabilities(handle, &caps, &temperatures) &&
                 (caps & MC_CAPS_BRIGHTNESS) != 0)) &&
        api.readHigh(handle, &lo, &current, &hi) && hi > lo && hi <= 65535u &&
        current >= lo && current <= hi;
    if (!high) {
        // Some single external monitors expose only VCP. Probe on read, never
        // switch to VCP after a failed high-level readback or write.
        if (set && binding.channel != Channel::Vcp) return {};
        lo = 0;
        MC_VCP_CODE_TYPE type = MC_MOMENTARY;
        if (!api.readVcp || !api.writeVcp ||
            !api.readVcp(handle, kVcpLuminance, &type, &current, &hi) ||
            type != MC_SET_PARAMETER || !hi || hi > 65535u || current > hi) return {};
    }
    const double range = static_cast<double>(hi - lo);
    if (!set) {
        binding.channel = high ? Channel::High : Channel::Vcp;
        binding.minimum = lo;
        binding.maximum = hi;
        return static_cast<int>(std::lround((current - lo) * 100.0 / range));
    }
    if (binding.minimum != lo || binding.maximum != hi) return {};
    // A DDC read can block while a display is unplugged or switched to HDR.
    const auto currentRoute = ResolveMonitorRouting(monitor);
    if (!currentRoute || !binding.routing.SameTarget(*currentRoute) ||
        ShowsHdr(currentRoute->target).value_or(true)) return {};
    const DWORD raw = lo + static_cast<DWORD>(std::lround(*set * range / 100.0));
    const BOOL ok = high ? api.writeHigh(handle, raw) : api.writeVcp(handle, kVcpLuminance, raw);
    if (!ok) return {};
    return set;
}

std::optional<int> TransferBrightness(HMONITOR monitor, Binding& binding, std::optional<int> set) {
    const auto routing = ResolveMonitorRouting(monitor);
    if (!routing || (set && !binding.routing.SameTarget(*routing))) return {};
    binding.routing = *routing;

    DdcApi api;
    DWORD count = 0;
    if (!api.count || !api.count(monitor, &count) || count != 1) return {};
    if (IsBuiltInTechnology(routing->target.outputTechnology)) {
        if (routing->singleInternal && (!set || binding.channel == Channel::Lcd)) {
            if (auto value = InternalLcdBrightness(set, binding.policy)) {
                binding.channel = Channel::Lcd;
                return value;
            }
        }
        if (set && binding.channel != Channel::Wmi) return {};
        binding.channel = Channel::Wmi;
        return InternalWmiBrightness(routing->instance, set, binding.wmiName);
    }

    const auto hdr = ShowsHdr(routing->target);
    if (!hdr) return {};
    if (*hdr) {
        if (set && binding.channel != Channel::Hdr) return {};
        binding.channel = Channel::Hdr;
        return ExternalHdrBrightness(routing->target, set);
    }
    if (set && binding.channel != Channel::High && binding.channel != Channel::Vcp) return {};
    return DdcBrightness(api, monitor, binding, set);
}

}  // namespace

std::vector<BrightnessDisplay> BrightnessDisplays(HMONITOR preferred) {
    std::vector<HMONITOR> monitors;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR handle, HDC, LPRECT, LPARAM context) -> BOOL {
        reinterpret_cast<std::vector<HMONITOR>*>(context)->push_back(handle);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&monitors));
    std::vector<BrightnessDisplay> displays;
    for (const auto monitor : monitors) {
        const auto route = ResolveMonitorRouting(monitor);
        if (!route) continue; // A cloned/ambiguous output cannot be safely addressed.
        const bool internal = IsBuiltInTechnology(route->target.outputTechnology);
        std::wstring label = internal ? L"内置显示器" : L"外接显示器";
        if (!route->friendly.empty()) label += L" · " + route->friendly;
        displays.push_back({monitor, std::move(label), internal});
    }
    const auto priority = [preferred](const auto& d) {
        return d.internal ? 0 : d.monitor == preferred ? 1 : 2;
    };
    std::stable_sort(displays.begin(), displays.end(), [&](const auto& a, const auto& b) {
        return priority(a) < priority(b);
    });
    if (displays.size() > 1) {
        for (std::size_t i = 0; i < displays.size(); ++i)
            displays[i].name = std::to_wstring(i + 1) + L"  " + displays[i].name;
    }
    return displays;
}

std::optional<int> ScreenBrightness(HMONITOR monitor, std::optional<int> set) {
    if (!monitor) return {};
    Reservation reservation(monitor);
    auto& cached = reservation.Get();
    Binding binding;
    if (set) {
        if (cached.channel == Channel::None) return {};
        binding = std::move(cached);
        *set = std::clamp(*set, 0, 100);
    }
    // A failed operation invalidates this monitor until a fresh successful read.
    cached = {};
    const auto result = TransferBrightness(monitor, binding, set);
    if (result) cached = std::move(binding);
    return result;
}

}  // namespace lume::platform::windows::control_center
