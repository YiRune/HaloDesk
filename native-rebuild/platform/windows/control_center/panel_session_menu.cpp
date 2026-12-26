// Smooth contributors, GPL-3.0-only. Adapted 2026-12-26 from Smooth 54532c4,
// crates/shell/src/views/menu.rs (Menu::Power), acts.rs, and crates/platform/src/util.rs.
#include "platform/windows/control_center/panel_session_menu.h"

#include "platform/windows/control_center/quick_panel_view.h"

#include <reason.h>

#include <string>
#include <thread>

namespace lume::platform::windows::control_center {
namespace {

using SetSuspendStateFn = BOOLEAN(WINAPI*)(BOOLEAN bHibernate, BOOLEAN bForce, BOOLEAN bWakeupEventsDisabled);

bool ConfirmAction(HWND owner, const wchar_t* title, const wchar_t* prompt) {
    const int answer = MessageBoxW(
        owner, prompt, title, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_TOPMOST);
    return answer == IDYES;
}

void RunSystemShutdown(const wchar_t* args) {
    wchar_t sysDir[MAX_PATH]{};
    const UINT len = GetSystemDirectoryW(sysDir, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return;

    std::wstring exePath;
    exePath.append(sysDir, len);
    exePath.append(L"\\shutdown.exe");

    std::wstring commandLine = L"\"";
    commandLine.append(exePath);
    commandLine.append(L"\" ");
    commandLine.append(args);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(exePath.c_str(), commandLine.data(), nullptr, nullptr, FALSE,
                       CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

void RequestSleep() {
    // Run asynchronously because SetSuspendState blocks until resume.
    // Never adjusts token privileges or passes bForce = TRUE.
    std::thread([] {
        HMODULE powrprof = LoadLibraryExW(L"powrprof.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!powrprof) return;
        const auto suspend = reinterpret_cast<SetSuspendStateFn>(
            reinterpret_cast<void*>(GetProcAddress(powrprof, "SetSuspendState")));
        if (suspend) {
            suspend(FALSE, FALSE, FALSE);
        }
        FreeLibrary(powrprof);
    }).detach();
}

}  // namespace

void ExecuteSessionCommand(HWND owner, Command selected) {
    if (owner && !IsWindow(owner)) return;
    switch (selected) {
    case Command::SessionLock:
        LockWorkStation();
        break;
    case Command::SessionSleep:
        RequestSleep();
        break;
    case Command::SessionSignOut:
        if (ConfirmAction(owner, L"注销", L"确定要注销当前 Windows 会话吗？\n未保存的内容可能会丢失。")) {
            ExitWindowsEx(EWX_LOGOFF, SHTDN_REASON_FLAG_PLANNED);
        }
        break;
    case Command::SessionRestart:
        if (ConfirmAction(owner, L"重启", L"确定要重启电脑吗？\n未保存的内容可能会丢失。")) {
            RunSystemShutdown(L"/r /t 0");
        }
        break;
    case Command::SessionShutDown:
        if (ConfirmAction(owner, L"关机", L"确定要关闭电脑吗？\n未保存的内容可能会丢失。")) {
            RunSystemShutdown(L"/s /hybrid /t 0");
        }
        break;
    default:
        break;
    }
}

}  // namespace lume::platform::windows::control_center
