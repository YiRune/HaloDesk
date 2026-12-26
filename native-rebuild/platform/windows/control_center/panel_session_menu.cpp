// Smooth contributors, GPL-3.0-only. Adapted 2026-12-26 from Smooth 54532c4,
// crates/shell/src/views/menu.rs (Menu::Power), acts.rs, and crates/platform/src/util.rs.
#include "platform/windows/control_center/panel_session_menu.h"

#include "platform/windows/widget_ui/LumeWidgetMenu.h"

#include <reason.h>

#include <string>
#include <thread>
#include <vector>

namespace lume::platform::windows::control_center {
namespace {

enum SessionCommand : UINT {
    kLock = 1,
    kSleep = 2,
    kSignOut = 3,
    kRestart = 4,
    kShutDown = 5,
};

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

void ShowSessionMenu(HWND owner, POINT anchor) {
    if (owner && !IsWindow(owner)) return;

    const std::vector<LumeWidgetMenu::Action> actions{
        {L"锁定", kLock},
        {L"睡眠", kSleep},
        {L"注销…", kSignOut},
        {L"", 0},  // Separator matching Smooth Menu::Power.
        {L"重启…", kRestart},
        {L"关机…", kShutDown},
    };

    const UINT selected = LumeWidgetMenu::ShowItems(
        owner, anchor, actions, true, LumeWidgetMenu::Scope::Application, true);

    switch (selected) {
    case kLock:
        LockWorkStation();
        break;
    case kSleep:
        RequestSleep();
        break;
    case kSignOut:
        if (ConfirmAction(owner, L"注销", L"确定要注销当前 Windows 会话吗？\n未保存的内容可能会丢失。")) {
            ExitWindowsEx(EWX_LOGOFF, SHTDN_REASON_FLAG_PLANNED);
        }
        break;
    case kRestart:
        if (ConfirmAction(owner, L"重启", L"确定要重启电脑吗？\n未保存的内容可能会丢失。")) {
            RunSystemShutdown(L"/r /t 0");
        }
        break;
    case kShutDown:
        if (ConfirmAction(owner, L"关机", L"确定要关闭电脑吗？\n未保存的内容可能会丢失。")) {
            RunSystemShutdown(L"/s /hybrid /t 0");
        }
        break;
    default:
        break;
    }
}

}  // namespace lume::platform::windows::control_center
