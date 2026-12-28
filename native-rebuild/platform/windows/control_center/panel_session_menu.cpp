// Smooth contributors, GPL-3.0-only. Adapted 2026-12-26 from Smooth 54532c4,
// crates/shell/src/views/menu.rs (Menu::Power), acts.rs, and crates/platform/src/util.rs.
#include "platform/windows/control_center/panel_session_menu.h"

#include "platform/windows/control_center/quick_panel_view.h"

#include <reason.h>
#include <wuapi.h>
#include <wrl/client.h>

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

DWORD RequestUpdatePower(DWORD flags) {
    // Enable only the caller's existing local shutdown privilege, on a
    // private thread token. Leave the process token and other threads alone.
    TOKEN_PRIVILEGES privilege{};
    privilege.PrivilegeCount = 1;
    privilege.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (!LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &privilege.Privileges[0].Luid))
        return GetLastError();
    HANDLE existing = nullptr;
    if (OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &existing)) {
        CloseHandle(existing);
        return ERROR_ACCESS_DENIED;
    }
    if (GetLastError() != ERROR_NO_TOKEN || !ImpersonateSelf(SecurityImpersonation))
        return GetLastError();
    struct Scope {
        HANDLE token = nullptr;
        ~Scope() {
            if (token) CloseHandle(token);
            RevertToSelf();
        }
    } scope;
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_ADJUST_PRIVILEGES, TRUE, &scope.token))
        return GetLastError();
    if (!AdjustTokenPrivileges(scope.token, FALSE, &privilege, 0, nullptr, nullptr) || GetLastError() != ERROR_SUCCESS)
        return GetLastError();
    return InitiateShutdownW(nullptr, nullptr, 0, flags, SHTDN_REASON_MAJOR_OPERATINGSYSTEM |
        SHTDN_REASON_MINOR_UPGRADE | SHTDN_REASON_FLAG_PLANNED);
}
}  // namespace

bool WindowsUpdatePending() {
    // Avoid scanning for new updates or interpreting unrelated file renames as updates.
    Microsoft::WRL::ComPtr<ISystemInformation> info;
    VARIANT_BOOL required = VARIANT_FALSE;
    return SUCCEEDED(CoCreateInstance(__uuidof(SystemInformation), nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&info))) &&
           SUCCEEDED(info->get_RebootRequired(&required)) && required == VARIANT_TRUE;
}

DWORD UpdatePowerFlags(Command selected, bool pending) {
    if (!pending) return 0;
    if (selected == Command::UpdateRestart) return SHUTDOWN_INSTALL_UPDATES | SHUTDOWN_RESTART;
    if (selected == Command::UpdateShutDown) return SHUTDOWN_INSTALL_UPDATES | SHUTDOWN_POWEROFF;
    return 0;
}

void ExecuteSessionCommand(HWND owner, Command selected, bool updatePending) {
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
        RunSystemShutdown(L"/r /t 0");
        break;
    case Command::SessionShutDown:
        RunSystemShutdown(L"/s /hybrid /t 0");
        break;
    case Command::UpdateRestart:
    case Command::UpdateShutDown: {
        const auto flags = UpdatePowerFlags(selected, updatePending);
        if (!flags || RequestUpdatePower(flags) != ERROR_SUCCESS)
            MessageBoxW(owner, L"Windows 未能启动更新操作。请在「设置 → Windows 更新」中检查更新状态。",
                        L"Windows 更新", MB_OK | MB_ICONWARNING);
        break;
    }
    default:
        break;
    }
}

}  // namespace lume::platform::windows::control_center
