#include "platform/windows/control_center/panel_access.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <combaseapi.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <objbase.h>
#include <wrl/client.h>

#include <optional>
#include <string>

namespace lume::platform::windows::control_center {
namespace {

using Microsoft::WRL::ComPtr;

bool IsMtaThread() noexcept {
    APTTYPE aptType = APTTYPE_CURRENT;
    APTTYPEQUALIFIER qualifier = APTTYPEQUALIFIER_NONE;
    if (FAILED(CoGetApartmentType(&aptType, &qualifier))) return false;
    return aptType == APTTYPE_MTA;
}

ComPtr<IAudioEndpointVolume> DefaultCaptureVolume() {
    if (!IsMtaThread()) return {};
    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator))) ||
        !enumerator) {
        return {};
    }
    ComPtr<IMMDevice> device;
    if (FAILED(enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &device)) || !device) {
        return {};
    }
    ComPtr<IAudioEndpointVolume> volume;
    if (FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                reinterpret_cast<void**>(volume.GetAddressOf()))) ||
        !volume) {
        return {};
    }
    return volume;
}

std::optional<bool> ReadMicMute() {
    const auto volume = DefaultCaptureVolume();
    if (!volume) return std::nullopt;
    BOOL muted = FALSE;
    if (FAILED(volume->GetMute(&muted))) return std::nullopt;
    return muted != FALSE;
}

bool ToggleMicMute() {
    const auto volume = DefaultCaptureVolume();
    if (!volume) return false;
    BOOL muted = FALSE;
    if (FAILED(volume->GetMute(&muted))) return false;
    return SUCCEEDED(volume->SetMute(muted ? FALSE : TRUE, nullptr));
}

bool LaunchSystemExe(PCWSTR exeName) {
    if (!exeName || !exeName[0]) return false;

    std::wstring systemDir;
    UINT capacity = MAX_PATH;
    for (;;) {
        systemDir.resize(capacity);
        const UINT written = GetSystemDirectoryW(systemDir.data(), capacity);
        if (written == 0) return false;
        if (written < capacity) {
            systemDir.resize(written);
            break;
        }
        if (capacity >= 32768) return false;
        capacity = written + 1;
    }

    std::wstring fullPath = systemDir;
    if (!fullPath.empty() && fullPath.back() != L'\\' && fullPath.back() != L'/') {
        fullPath.push_back(L'\\');
    }
    fullPath += exeName;

    const DWORD attrs = GetFileAttributesW(fullPath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return false;
    }

    std::wstring cmdLine;
    cmdLine.reserve(fullPath.size() + 2);
    cmdLine.push_back(L'"');
    cmdLine += fullPath;
    cmdLine.push_back(L'"');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(fullPath.c_str(), cmdLine.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        systemDir.c_str(), &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

template <typename InfoT>
std::optional<bool> ReadSpiFlag(UINT getAction, DWORD onBit) noexcept {
    InfoT info{};
    info.cbSize = static_cast<UINT>(sizeof(info));
    if (!SystemParametersInfoW(getAction, info.cbSize, &info, 0)) return std::nullopt;
    return (info.dwFlags & onBit) != 0;
}

template <typename InfoT>
bool ToggleSpiFlag(UINT getAction, UINT setAction, DWORD onBit) noexcept {
    InfoT info{};
    info.cbSize = static_cast<UINT>(sizeof(info));
    if (!SystemParametersInfoW(getAction, info.cbSize, &info, 0)) return false;
    info.dwFlags ^= onBit;
    // Omit SPIF_UPDATEINIFILE so the change is session-only and not persisted.
    return SystemParametersInfoW(setAction, info.cbSize, &info, SPIF_SENDCHANGE) != FALSE;
}

}  // namespace

std::optional<bool> ReadAccess(AccessAction action) {
    try {
        switch (action) {
            case AccessAction::MicMute:
                return ReadMicMute();
            case AccessAction::Captions:
            case AccessAction::Magnifier:
            case AccessAction::Narrator:
            case AccessAction::Keyboard:
                return std::nullopt;
            case AccessAction::StickyKeys:
                return ReadSpiFlag<STICKYKEYS>(SPI_GETSTICKYKEYS, SKF_STICKYKEYSON);
            case AccessAction::FilterKeys:
                return ReadSpiFlag<FILTERKEYS>(SPI_GETFILTERKEYS, FKF_FILTERKEYSON);
            case AccessAction::ToggleKeys:
                return ReadSpiFlag<TOGGLEKEYS>(SPI_GETTOGGLEKEYS, TKF_TOGGLEKEYSON);
            default:
                return std::nullopt;
        }
    } catch (...) {
        return std::nullopt;
    }
}

bool InvokeAccess(AccessAction action) {
    try {
        switch (action) {
            case AccessAction::MicMute:
                return ToggleMicMute();
            case AccessAction::Captions:
                return LaunchSystemExe(L"LiveCaptions.exe");
            case AccessAction::Magnifier:
                return LaunchSystemExe(L"Magnify.exe");
            case AccessAction::Narrator:
                return LaunchSystemExe(L"Narrator.exe");
            case AccessAction::Keyboard:
                return LaunchSystemExe(L"osk.exe");
            case AccessAction::StickyKeys:
                return ToggleSpiFlag<STICKYKEYS>(SPI_GETSTICKYKEYS, SPI_SETSTICKYKEYS, SKF_STICKYKEYSON);
            case AccessAction::FilterKeys:
                return ToggleSpiFlag<FILTERKEYS>(SPI_GETFILTERKEYS, SPI_SETFILTERKEYS, FKF_FILTERKEYSON);
            case AccessAction::ToggleKeys:
                return ToggleSpiFlag<TOGGLEKEYS>(SPI_GETTOGGLEKEYS, SPI_SETTOGGLEKEYS, TKF_TOGGLEKEYSON);
            default:
                return false;
        }
    } catch (...) {
        return false;
    }
}

}  // namespace lume::platform::windows::control_center
