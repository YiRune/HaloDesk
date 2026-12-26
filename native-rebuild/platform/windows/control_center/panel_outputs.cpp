// Smooth contributors, GPL-3.0-only. Adapted 2026-12-26 from Smooth 54532c4,
// crates/platform/src/audio.rs and crates/shell/src/views/quick.rs.
#include "platform/windows/control_center/panel_outputs.h"

#include <mmdeviceapi.h>
#include <objbase.h>
#include <propsys.h>
#include <wrl/client.h>

#include <array>
#include <cwchar>
#include <utility>

namespace lume::platform::windows::control_center {
namespace {

using Microsoft::WRL::ComPtr;

// Local PROPERTYKEY definitions avoid <initguid.h> ODR risks and extra lib coupling.
// Values match Windows SDK mmdeviceapi.h and functiondiscoverykeys_devpkey.h.
constexpr PROPERTYKEY kDeviceFriendlyName = {
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}},
    14,
};
constexpr PROPERTYKEY kAudioEndpointFormFactor = {
    {0x1da5d803, 0xd492, 0x4edd, {0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}},
    0,
};

// Undocumented Windows audio policy client ported from Smooth audio.rs.
constexpr CLSID kPolicyConfigClientClsid = {
    0x870af99c, 0x171d, 0x4f9e, {0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9},
};

struct DECLSPEC_UUID("f8679f50-850a-41cf-9c72-430f290290c8") DECLSPEC_NOVTABLE IPolicyConfig : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormatPlaceholder() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormatPlaceholder() = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormatPlaceholder() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormatPlaceholder() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriodPlaceholder() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriodPlaceholder() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareModePlaceholder() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareModePlaceholder() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValuePlaceholder() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValuePlaceholder() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR deviceId, ERole role) = 0;
};

struct ScopedPropVariant {
    PROPVARIANT value{};
    ScopedPropVariant() = default;
    ScopedPropVariant(const ScopedPropVariant&) = delete;
    ScopedPropVariant& operator=(const ScopedPropVariant&) = delete;
    ~ScopedPropVariant() { PropVariantClear(&value); }
};

struct ScopedCoTaskStr {
    LPWSTR value = nullptr;
    ScopedCoTaskStr() = default;
    ScopedCoTaskStr(const ScopedCoTaskStr&) = delete;
    ScopedCoTaskStr& operator=(const ScopedCoTaskStr&) = delete;
    ~ScopedCoTaskStr() {
        if (value) CoTaskMemFree(value);
    }
};

std::wstring ReadDeviceId(IMMDevice* device) {
    if (!device) return {};
    ScopedCoTaskStr rawId;
    if (FAILED(device->GetId(&rawId.value)) || !rawId.value) return {};
    return rawId.value;
}

bool IsHeadphoneFormFactor(IPropertyStore* store) {
    ScopedPropVariant form;
    if (!store || FAILED(store->GetValue(kAudioEndpointFormFactor, &form.value))) return false;
    UINT factor = 1;  // Matches upstream default when unavailable.
    if (form.value.vt == VT_UI4) {
        factor = form.value.ulVal;
    } else if (form.value.vt == VT_UINT) {
        factor = form.value.uintVal;
    } else if (form.value.vt == VT_I4 && form.value.lVal >= 0) {
        factor = static_cast<UINT>(form.value.lVal);
    } else if (form.value.vt == VT_INT && form.value.intVal >= 0) {
        factor = static_cast<UINT>(form.value.intVal);
    }
    return factor == static_cast<UINT>(Headphones) || factor == static_cast<UINT>(Headset);
}

ComPtr<IMMDeviceEnumerator> CreateEnumerator() {
    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)))) {
        return {};
    }
    return enumerator;
}

}  // namespace

std::vector<AudioOutput> ReadAudioOutputs() {
    std::vector<AudioOutput> outputs;
    const auto enumerator = CreateEnumerator();
    if (!enumerator) return outputs;

    ComPtr<IMMDevice> current;
    std::wstring activeId;
    if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &current)) && current) {
        activeId = ReadDeviceId(current.Get());
    }

    ComPtr<IMMDeviceCollection> collection;
    UINT count = 0;
    if (FAILED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection)) || !collection ||
        FAILED(collection->GetCount(&count))) {
        return outputs;
    }

    outputs.reserve(count);
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> device;
        if (FAILED(collection->Item(i, &device)) || !device) continue;

        std::wstring id = ReadDeviceId(device.Get());
        if (id.empty()) continue;

        ComPtr<IPropertyStore> store;
        if (FAILED(device->OpenPropertyStore(STGM_READ, &store)) || !store) continue;

        ScopedPropVariant friendly;
        if (FAILED(store->GetValue(kDeviceFriendlyName, &friendly.value)) ||
            friendly.value.vt != VT_LPWSTR || !friendly.value.pwszVal || !friendly.value.pwszVal[0]) {
            continue;
        }

        AudioOutput entry;
        entry.active = !activeId.empty() && _wcsicmp(id.c_str(), activeId.c_str()) == 0;
        entry.headphones = IsHeadphoneFormFactor(store.Get());
        entry.id = std::move(id);
        entry.name = friendly.value.pwszVal;
        outputs.push_back(std::move(entry));
    }
    return outputs;
}

bool SelectAudioOutput(const std::wstring& id) {
    if (id.empty()) return false;

    const auto enumerator = CreateEnumerator();
    if (!enumerator) return false;

    ComPtr<IMMDevice> device;
    if (FAILED(enumerator->GetDevice(id.c_str(), &device)) || !device) return false;

    DWORD state = 0;
    if (FAILED(device->GetState(&state)) || state != DEVICE_STATE_ACTIVE) return false;

    ComPtr<IMMEndpoint> endpoint;
    EDataFlow flow = eCapture;
    if (FAILED(device.As(&endpoint)) || !endpoint ||
        FAILED(endpoint->GetDataFlow(&flow)) || flow != eRender) {
        return false;
    }

    ComPtr<IPolicyConfig> policy;
    if (FAILED(CoCreateInstance(kPolicyConfigClientClsid, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&policy))) || !policy) {
        return false;
    }

    constexpr std::array<ERole, 3> kRoles = {eConsole, eMultimedia, eCommunications};
    bool ok = true;
    for (const ERole role : kRoles) {
        if (FAILED(policy->SetDefaultEndpoint(id.c_str(), role))) {
            ok = false;
        }
    }
    return ok;
}

}  // namespace lume::platform::windows::control_center
