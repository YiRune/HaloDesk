#include "platform/windows/control_center/panel_toggles.h"

#include <windows.h>
#include <objbase.h>
#include <wrl/client.h>
#include <wrl/wrappers/corewrappers.h>
#include <windows.foundation.h>
#include <cstring>

namespace lume::platform::windows::control_center {
namespace {

using Microsoft::WRL::ComPtr;

// Private RmSvc interface. Restrict activation to the local COM server.
constexpr CLSID kClsidRadioManagementApi = {
    0x581333f6u, 0x28dbu, 0x41beu,
    {0xbcu, 0x7au, 0xffu, 0x20u, 0x1fu, 0x12u, 0xf3u, 0xf6u}
};

struct DECLSPEC_NOVTABLE __declspec(uuid("DB3AFBFB-08E6-46C6-AA70-BF9A34C30AB7"))
IRadioManager : public IUnknown {
    virtual HRESULT STDMETHODCALLTYPE IsRMSupported(DWORD* state) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetUIRadioInstances(IUnknown** instances) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetSystemRadioState(
        int* enabled, int* param2, DWORD* reason) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetSystemRadioState(int enabled) = 0;
    virtual HRESULT STDMETHODCALLTYPE Refresh() = 0;
    virtual HRESULT STDMETHODCALLTYPE OnHardwareSliderChange(int p1, int p2) = 0;
};

struct ComInitGuard {
    bool initialized = false;
    ComInitGuard() {
        const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        initialized = SUCCEEDED(hr);
    }
    ~ComInitGuard() {
        if (initialized) CoUninitialize();
    }
    ComInitGuard(const ComInitGuard&) = delete;
    ComInitGuard& operator=(const ComInitGuard&) = delete;
};

bool CreateRadioManager(ComPtr<IRadioManager>& manager) {
    if (FAILED(CoCreateInstance(kClsidRadioManagementApi, nullptr, CLSCTX_LOCAL_SERVER,
                                IID_PPV_ARGS(&manager))) || !manager) {
        return false;
    }
    DWORD supported = 0;
    return manager->IsRMSupported(&supported) == S_OK && supported != 0u;
}

std::optional<bool> AirplaneState(IRadioManager* manager) {
    int systemRadiosEnabled = -1;
    int auxState = 0;
    DWORD reason = 0;
    if (manager->GetSystemRadioState(&systemRadiosEnabled, &auxState, &reason) != S_OK ||
        (systemRadiosEnabled != 0 && systemRadiosEnabled != 1)) {
        return std::nullopt;
    }
    // System radios disabled == Airplane Mode enabled.
    return systemRadiosEnabled == 0;
}

std::optional<bool> ReadAirplane() {
    ComInitGuard com;
    ComPtr<IRadioManager> manager;
    if (!com.initialized || !CreateRadioManager(manager)) return std::nullopt;
    return AirplaneState(manager.Get());
}

bool WriteAirplane(bool enabled) {
    ComInitGuard com;
    ComPtr<IRadioManager> manager;
    if (!com.initialized || !CreateRadioManager(manager)) return false;
    const auto current = AirplaneState(manager.Get());
    if (!current) return false;
    if (*current == enabled) return true;
    if (manager->SetSystemRadioState(enabled ? 0 : 1) != S_OK) return false;
    return AirplaneState(manager.Get()) == enabled;
}

// The Windows Settings handlers expose a typed property for each switch.
// This is an internal ABI. Check the interface, property type and policy on
// every request. Never invoke an Action item, which could open system UI.
// ABI reference: GPII/windows settingsHelper/SettingsHelperLib/ISettingItem.h
// (d5a5a66059c308729ca6f8099e06819f77fdddb9).
using Microsoft::WRL::Wrappers::HString;
using Microsoft::WRL::Wrappers::HStringReference;
struct __declspec(uuid("40C037CC-D8BF-489E-8697-D66BAA3221BF")) BooleanSetting : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE Id(HSTRING*) = 0;
    virtual HRESULT STDMETHODCALLTYPE Type(int*) = 0;
    virtual HRESULT STDMETHODCALLTYPE Policy(boolean*) = 0;
    virtual HRESULT STDMETHODCALLTYPE Enabled(boolean*) = 0;
    virtual HRESULT STDMETHODCALLTYPE Applicable(boolean*) = 0;
    virtual HRESULT STDMETHODCALLTYPE Description(HSTRING*) = 0;
    virtual HRESULT STDMETHODCALLTYPE Updating(boolean*) = 0;
    virtual HRESULT STDMETHODCALLTYPE Read(HSTRING, IInspectable**) = 0;
    virtual HRESULT STDMETHODCALLTYPE Write(HSTRING, IInspectable*) = 0;
};

struct Provider {
    using GetSetting = HRESULT (WINAPI*)(HSTRING, IInspectable**, UINT32);
    GetSetting get = nullptr;
    explicit Provider(const wchar_t* module) {
        // Provider objects may retain asynchronous references. Load each
        // allowlisted System32 module once for the life of the process.
        const auto lib = LoadLibraryExW(module, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!lib) return;
        const auto entry = GetProcAddress(lib, "GetSetting");
        static_assert(sizeof(get) == sizeof(entry));
        std::memcpy(&get, &entry, sizeof(get));
    }
    ComPtr<BooleanSetting> Open(const wchar_t* name) const {
        HString key;
        ComPtr<IInspectable> object;
        ComPtr<BooleanSetting> item;
        constexpr int booleanType = 3;
        int type = 0;
        if (!get || FAILED(key.Set(name)) || get(key.Get(), &object, 0) != S_OK || !object ||
            FAILED(object.As(&item)) || item->Type(&type) != S_OK || type != booleanType) return {};
        boolean enabled = false, managed = true;
        if (!Ready(item.Get()) || item->Policy(&managed) != S_OK || managed ||
            item->Enabled(&enabled) != S_OK || !enabled) return {};
        return item;
    }
    static bool Ready(BooleanSetting* item) {
        for (int retry = 0; retry < 40; ++retry) {
            boolean updating = true;
            if (item->Updating(&updating) != S_OK) return false;
            if (!updating) return true;
            Sleep(10);
        }
        return false;
    }
};

ComPtr<BooleanSetting> Resolve(SystemToggle toggle) {
    // The common settings provider initializes shared property infrastructure.
    static const Provider common(L"SettingsHandlers_nt.dll");
    if (!common.get) return {};
    switch (toggle) {
    case SystemToggle::Rotation: {
        static const Provider display(L"SettingsHandlers_PCDisplay.dll");
        return display.Open(L"SystemSettings_Display_IsRotationLockedQuickAction");
    }
    case SystemToggle::NightLight: {
        static const Provider display(L"SettingsHandlers_Display.dll");
        return display.Open(L"SystemSettings_Display_BlueLight_ManualToggleQuickAction");
    }
    case SystemToggle::Nearby: {
        static const Provider sharing(L"SettingsHandlers_SharedExperiences_Rome.dll");
        return sharing.Open(L"SystemSettings_SharedExperiences_NearShareEnabled");
    }
    case SystemToggle::EnergySaver: {
        static const Provider power(L"SettingsHandlers_OneCore_BatterySaver.dll");
        SYSTEM_POWER_STATUS status{};
        if (GetSystemPowerStatus(&status) && status.BatteryFlag != 255 && (status.BatteryFlag & 128)) {
            auto ac = power.Open(L"SystemSettings_PowerAndBattery_EnergySaver_QuickActions_AcOnly");
            if (ac) return ac;
        }
        return power.Open(L"SystemSettings_BatterySaver_LandingPage_OverrideControl");
    }
    default: return {};
    }
}

std::optional<bool> ReadProperty(BooleanSetting* item) {
    if (!item) return {};
    ComPtr<IInspectable> boxed;
    ComPtr<ABI::Windows::Foundation::IPropertyValue> property;
    boolean state = false;
    if (item->Read(HStringReference(L"Value").Get(), &boxed) != S_OK || !boxed ||
        FAILED(boxed.As(&property)) || property->GetBoolean(&state) != S_OK) return {};
    return state != 0;
}
}  // namespace

std::optional<bool> ReadToggle(SystemToggle toggle) {
    if (toggle == SystemToggle::Airplane) return ReadAirplane();
    return ReadProperty(Resolve(toggle).Get());
}

bool WriteToggle(SystemToggle toggle, bool enabled) {
    if (toggle == SystemToggle::Airplane) return WriteAirplane(enabled);
    auto item = Resolve(toggle);
    const auto state = ReadProperty(item.Get());
    if (!state) return false;
    if (*state == enabled) return true;
    ComPtr<ABI::Windows::Foundation::IPropertyValueStatics> factory;
    ComPtr<IInspectable> boxed;
    if (FAILED(RoGetActivationFactory(HStringReference(RuntimeClass_Windows_Foundation_PropertyValue).Get(),
                                      IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateBoolean(enabled, &boxed)) || !boxed ||
        item->Write(HStringReference(L"Value").Get(), boxed.Get()) != S_OK) return false;
    return Provider::Ready(item.Get()) && ReadProperty(item.Get()) == enabled;
}
}  // namespace lume::platform::windows::control_center
