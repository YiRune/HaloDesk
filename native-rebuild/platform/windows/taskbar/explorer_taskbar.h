#pragma once
#include <windows.h>
#include <cwchar>

namespace lume::platform::windows {
namespace explorer_taskbar {
inline bool IsClass(const wchar_t* name) noexcept {
    return !std::wcscmp(name, L"Shell_TrayWnd") || !std::wcscmp(name, L"Shell_SecondaryTrayWnd");
}

inline bool IsExplorerImage(DWORD pid) noexcept {
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return false;
    constexpr wchar_t suffix[] = L"\\explorer.exe";
    wchar_t path[MAX_PATH + ARRAYSIZE(suffix)]{}, directory[MAX_PATH]{};
    DWORD length = static_cast<DWORD>(ARRAYSIZE(path));
    const bool read = QueryFullProcessImageNameW(process, 0, path, &length) != FALSE;
    CloseHandle(process);
    const UINT count = GetWindowsDirectoryW(directory, MAX_PATH);
    return read && count && count < MAX_PATH && length > count &&
        !_wcsnicmp(path, directory, count) && !_wcsicmp(path + count, suffix);
}
}  // namespace explorer_taskbar

// A tray icon receiver can be the first Shell_TrayWnd on the desktop.
// Hidden and auto-hidden Explorer bars must remain discoverable for restore.
inline bool IsExplorerTaskbar(HWND window) noexcept {
    wchar_t name[64]{};
    if (!window || !GetClassNameW(window, name, 64) || !explorer_taskbar::IsClass(name)) return false;
    DWORD pid = 0;
    if (!GetWindowThreadProcessId(window, &pid) || !pid || pid == GetCurrentProcessId() ||
        GetAncestor(window, GA_ROOT) != window) return false;
    DWORD shell = 0;
    if (const HWND desktop = GetShellWindow()) GetWindowThreadProcessId(desktop, &shell);
    // Explorer can create the bar before publishing its desktop at sign-in.
    return shell ? pid == shell : explorer_taskbar::IsExplorerImage(pid);
}

inline HWND FindExplorerTaskbar() noexcept {
    for (HWND bar = nullptr; (bar = FindWindowExW(nullptr, bar, L"Shell_TrayWnd", nullptr));)
        if (IsExplorerTaskbar(bar)) return bar;
    return nullptr;
}

namespace explorer_taskbar {
// Discovery must also work during recovery. Only mutation paths wait for a
// published desktop and a laid-out taskbar, including hidden Explorer bars.
struct Readiness {
    HWND primary = nullptr;
    DWORD pid = 0;
    ULONGLONG since = 0;

    bool Observe(HWND bar, DWORD owner, bool win11, bool bridge, bool notify, ULONGLONG now) noexcept {
        if (!bar || !owner || !win11 || bridge || !notify) {
            *this = {};
            return bar && owner && (!win11 || bridge);
        }
        // Win11 may use a classic taskbar. Count only continuous time with
        // TaskbandHWND, a usable rectangle and TrayNotifyWnd on this shell.
        if (primary != bar || pid != owner) *this = {bar, owner, now};
        return now - since >= 15000;
    }

    bool Ready(HWND bar, bool win11) noexcept {
        DWORD owner = 0, shell = 0;
        RECT bounds{};
        if (!bar || !GetWindowThreadProcessId(GetShellWindow(), &shell) || !shell ||
            shell == GetCurrentProcessId() || !GetWindowThreadProcessId(bar, &owner) || owner != shell ||
            !GetPropW(bar, L"TaskbandHWND") || !GetWindowRect(bar, &bounds) || IsRectEmpty(&bounds)) {
            *this = {};
            return false;
        }
        struct Children { DWORD pid; bool bridge = false, notify = false; } found{owner};
        if (win11) EnumChildWindows(bar, [](HWND child, LPARAM data) -> BOOL {
            auto& children = *reinterpret_cast<Children*>(data);
            DWORD pid = 0;
            wchar_t name[96]{};
            if (GetWindowThreadProcessId(child, &pid) && pid == children.pid && GetClassNameW(child, name, 96)) {
                children.bridge |= !std::wcscmp(name, L"Windows.UI.Composition.DesktopWindowContentBridge");
                children.notify |= !std::wcscmp(name, L"TrayNotifyWnd");
            }
            return !children.bridge;
        }, reinterpret_cast<LPARAM>(&found));
        return Observe(bar, owner, win11, found.bridge, found.notify, GetTickCount64());
    }
};
}  // namespace explorer_taskbar
}  // namespace lume::platform::windows
