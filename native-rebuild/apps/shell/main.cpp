#include <windows.h>
#include <cwchar>
#include "apps/shell/desktop_application.h"
#include "platform/windows/application_settings/application_settings_ports.h"
#include "platform/windows/application_settings/startup_task.h"
int RunShell(int argc, wchar_t** argv) {
    (void)argc; (void)argv;
#ifdef LUME_NATIVE_TESTING
    return 0;
#else
    if (const wchar_t* cmd = GetCommandLineW()) {
        if (std::wcsstr(cmd, L"--install-startup-task")) {
            const auto exe = lume::platform::windows::ApplicationSettingsExecutablePath();
            return lume::platform::windows::EnsureStartupTask(exe, L"--tray-only") ? 0 : 1;
        }
        if (std::wcsstr(cmd, L"--remove-startup-task")) {
            return lume::platform::windows::RemoveStartupTask() ? 0 : 1;
        }
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    return RunDesktopApplication(GetModuleHandleW(nullptr));
#endif
}
#ifndef LUME_NATIVE_TESTING
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) { return RunShell(0,nullptr); }
#endif
