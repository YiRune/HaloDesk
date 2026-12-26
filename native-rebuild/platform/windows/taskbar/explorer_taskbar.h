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
}  // namespace lume::platform::windows
