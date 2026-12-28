#pragma once
#include <windows.h>
#include <appmodel.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <propkey.h>
#include <wrl/client.h>
#include <string>
#include <string_view>

namespace lume::platform::windows::app_identity {
inline std::wstring ProcessAumid(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    UINT32 length = 0;
    const LONG probe = GetApplicationUserModelId(process, &length, nullptr);
    if (probe != ERROR_INSUFFICIENT_BUFFER || length <= 1 || length > 1024) {
        CloseHandle(process);
        return {};
    }
    std::wstring id(length, L'\0');
    const LONG result = GetApplicationUserModelId(process, &length, id.data());
    CloseHandle(process);
    if (result != ERROR_SUCCESS || length <= 1) return {};
    id.resize(length - 1);
    return id;
}

inline std::wstring WindowAumid(HWND window) {
    Microsoft::WRL::ComPtr<IPropertyStore> store;
    if (FAILED(SHGetPropertyStoreForWindow(window, IID_PPV_ARGS(&store))) || !store) return {};
    PROPVARIANT value{};
    std::wstring result;
    if (SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID, &value)) && value.vt == VT_LPWSTR && value.pwszVal) {
        result = value.pwszVal;
    }
    PropVariantClear(&value);
    return result;
}

inline bool IsApplicationWindow(HWND window) {
    if (!IsWindow(window) || !IsWindowVisible(window)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (!pid || pid == GetCurrentProcessId()) return false;
    const auto extended = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (GetWindow(window, GW_OWNER) && !(extended & WS_EX_APPWINDOW)) return false;
    if ((extended & WS_EX_TOOLWINDOW) && !(extended & WS_EX_APPWINDOW)) return false;
    if ((extended & WS_EX_NOACTIVATE) && !(extended & WS_EX_APPWINDOW)) return false;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return false;
    if (!GetWindowTextLengthW(window)) return false;
    wchar_t cls[64]{};
    GetClassNameW(window, cls, ARRAYSIZE(cls));
    for (const auto* shell : {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"}) {
        if (!wcscmp(cls, shell)) return false;
    }
    return true;
}

inline bool Same(std::wstring_view a, std::wstring_view b) {
    return !a.empty() && a.size() == b.size() &&
        CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

// A notification can identify a registered application or an executable.
// A path is only a lookup key; it must never be passed to ShellExecute.
enum class Kind { Invalid, Aumid, Executable };
inline Kind Classify(std::wstring_view id) {
    if (id.empty() || id.size() > 1024 || id.front() <= L' ' || id.back() <= L' ') return Kind::Invalid;
    for (const auto c : id) if (c < 0x20 || c == 0x7f) return Kind::Invalid;
    if (id.find_first_of(L"/<>|\"*?") != std::wstring_view::npos) return Kind::Invalid;
    if (id.size() > 4 && Same(id.substr(id.size() - 4), L".exe")) {
        const bool drive = (id[0] >= L'A' && id[0] <= L'Z') || (id[0] >= L'a' && id[0] <= L'z');
        if (id.size() < 8 || !drive || id[1] != L':' || id[2] != L'\\' ||
            id.find(L':', 2) != std::wstring_view::npos || id.find(L"\\..\\") != std::wstring_view::npos ||
            id.find(L"\\\\") != std::wstring_view::npos) return Kind::Invalid;
        return Kind::Executable;
    }
    if (id.size() > 256 || id.front() == L'.' || id.find_first_of(L"\\: ") != std::wstring_view::npos)
        return Kind::Invalid;
    return Kind::Aumid;
}

inline int Match(std::wstring_view appId, std::wstring_view windowId, std::wstring_view processId) {
    // A window's explicit identity wins over the shared host's process identity.
    if (!windowId.empty()) return Same(appId, windowId) ? 4 : 0;
    return Same(appId, processId) ? 2 : 0;
}
}  // namespace lume::platform::windows::app_identity
