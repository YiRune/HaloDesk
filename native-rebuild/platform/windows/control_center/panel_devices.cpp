#include "platform/windows/control_center/panel_devices.h"
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>
#include <winrt/Windows.Devices.Radios.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <algorithm>
#include <chrono>
#include <cmath>

namespace lume::platform::windows::control_center {
namespace {
using Microsoft::WRL::ComPtr;
namespace radios = winrt::Windows::Devices::Radios;
using winrt::Windows::Foundation::AsyncStatus;
using namespace std::chrono_literals;

std::wstring ProcessLabel(DWORD pid) {
    if (!pid) return L"系统声音";
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!handle) return {};
    wchar_t path[1024]{};
    DWORD length = ARRAYSIZE(path);
    const bool ok = QueryFullProcessImageNameW(handle, 0, path, &length) != FALSE;
    CloseHandle(handle);
    if (!ok) return {};
    std::wstring name(path, length);
    name.erase(0, name.find_last_of(L"\\/") + 1);
    const auto dot = name.find_last_of(L'.');
    if (dot != std::wstring::npos) name.resize(dot);
    return name;
}
bool AudioSessions(Devices* read, const std::wstring& target, int level, std::optional<bool> mute = {}) {
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDevice> output;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&devices))) ||
        FAILED(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, &output))) return false;
    if (read) {
        ComPtr<IPropertyStore> properties;
        PROPVARIANT name{};
        if (SUCCEEDED(output->OpenPropertyStore(STGM_READ, &properties)) &&
            SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &name)) && name.vt == VT_LPWSTR && name.pwszVal)
            read->output = name.pwszVal;
        PropVariantClear(&name);
    }
    ComPtr<IAudioSessionManager2> manager;
    ComPtr<IAudioSessionEnumerator> sessions;
    int count = 0;
    if (FAILED(output->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, &manager)) ||
        FAILED(manager->GetSessionEnumerator(&sessions)) || FAILED(sessions->GetCount(&count))) return false;
    for (int i = 0; i < count; ++i) {
        ComPtr<IAudioSessionControl> control;
        ComPtr<IAudioSessionControl2> info;
        ComPtr<ISimpleAudioVolume> volume;
        AudioSessionState state{};
        LPWSTR raw = nullptr;
        if (FAILED(sessions->GetSession(i, &control)) || !control ||
            FAILED(control->GetState(&state)) || state == AudioSessionStateExpired ||
            FAILED(control.As(&info)) || FAILED(control.As(&volume)) ||
            FAILED(info->GetSessionInstanceIdentifier(&raw)) || !raw) continue;
        const std::wstring id(raw);
        CoTaskMemFree(raw);
        if (id.empty()) continue;
        if (!read) {
            if (target != id) continue;
            if (mute) return SUCCEEDED(volume->SetMute(*mute, nullptr));
            if (FAILED(volume->SetMasterVolume(static_cast<float>(std::clamp(level, 0, 100)) / 100.f, nullptr))) return false;
            return level == 0 || SUCCEEDED(volume->SetMute(FALSE, nullptr));
        }
        float value = 0.f;
        BOOL muted = FALSE;
        DWORD pid = 0;
        if (FAILED(volume->GetMasterVolume(&value)) || FAILED(volume->GetMute(&muted)) ||
            FAILED(info->GetProcessId(&pid))) continue;
        const auto label = ProcessLabel(pid);
        if (!label.empty()) read->mixer.push_back({id, label, static_cast<int>(std::lround(value * 100.f)), muted != FALSE});
    }
    return read != nullptr;
}
template<class Handler> bool VisitRadios(Handler visit) {
    try {
        auto op = radios::Radio::GetRadiosAsync();
        if (op.wait_for(1200ms) != AsyncStatus::Completed) { op.Cancel(); return false; }
        for (const auto& radio : op.GetResults()) {
            const auto kind = radio.Kind();
            if (kind != radios::RadioKind::WiFi && kind != radios::RadioKind::Bluetooth) continue;
            const auto state = radio.State();
            if (state != radios::RadioState::On && state != radios::RadioState::Off) continue;
            if (visit(kind == radios::RadioKind::WiFi ? RadioKind::Wifi : RadioKind::Bluetooth, radio)) return true;
        }
    } catch (const winrt::hresult_error&) {}
    return false;
}
}  // namespace

void ReadAudioDevices(Devices& devices, bool mixer) {
    devices.outputs = ReadAudioOutputs();
    devices.output.clear();
    devices.mixer.clear();
    if (mixer) AudioSessions(&devices, {}, 0);
}
bool SetChannelVolume(const std::wstring& id, int value) { return AudioSessions(nullptr, id, value); }
bool SetChannelMute(const std::wstring& id, bool mute) { return AudioSessions(nullptr, id, 0, mute); }

void ReadRadios(Devices& devices) {
    devices.wifi.reset();
    devices.bluetooth.reset();
    VisitRadios([&](RadioKind kind, const radios::Radio& radio) {
        const auto state = radio.State();
        if (state == radios::RadioState::On || state == radios::RadioState::Off) {
            auto& value = kind == RadioKind::Wifi ? devices.wifi : devices.bluetooth;
            if (!value) value = state == radios::RadioState::On;
        }
        return false;
    });
}
bool SetRadio(RadioKind kind, bool enabled) {
    bool applied = false;
    VisitRadios([&](RadioKind current, const radios::Radio& radio) {
        if (current != kind) return false;
        auto op = radio.SetStateAsync(enabled ? radios::RadioState::On : radios::RadioState::Off);
        if (op.wait_for(1800ms) != AsyncStatus::Completed) op.Cancel();
        else applied = op.GetResults() == radios::RadioAccessStatus::Allowed;
        return true; // Never try a second adapter on failure.
    });
    return applied;
}
}  // namespace lume::platform::windows::control_center
