#include "platform/windows/taskbar/taskbar_watch.h"
#include <wtsapi32.h>
#include <cwchar>

namespace lume::platform::windows {
namespace {
bool IsStartMenuHostProcess(DWORD pid) {
    if (!pid) return false;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return false;
    wchar_t path[MAX_PATH]{};
    DWORD size = MAX_PATH;
    const bool ok = QueryFullProcessImageNameW(process, 0, path, &size) != FALSE;
    CloseHandle(process);
    if (!ok) return false;
    const wchar_t* name = path;
    for (const wchar_t* p = path; *p; ++p) if (*p == L'\\' || *p == L'/') name = p + 1;
    return _wcsicmp(name, L"StartMenuExperienceHost.exe") == 0 ||
           _wcsicmp(name, L"SearchHost.exe") == 0 ||
           _wcsicmp(name, L"SearchApp.exe") == 0 ||
           _wcsicmp(name, L"ShellExperienceHost.exe") == 0;
}
}  // namespace
thread_local TaskbarWatch* TaskbarWatch::current_ = nullptr;
TaskbarWatch::~TaskbarWatch() { Stop(); }
void TaskbarWatch::ReleaseExplorerHooks() {
    if (explorerObjects_) { UnhookWinEvent(explorerObjects_); explorerObjects_ = nullptr; }
    if (explorerState_) { UnhookWinEvent(explorerState_); explorerState_ = nullptr; }
    explorerPid_ = 0;
}
void TaskbarWatch::ReleaseStartMenuHooks() {
    if (startMenuObjects_) { UnhookWinEvent(startMenuObjects_); startMenuObjects_ = nullptr; }
    if (startMenuState_) { UnhookWinEvent(startMenuState_); startMenuState_ = nullptr; }
    startMenuPid_ = 0;
}
void TaskbarWatch::RefreshExplorerHooks() {
    DWORD pid = 0;
    if (const HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr)) {
        GetWindowThreadProcessId(tray, &pid);
    }
    if (!pid) {
        if (const HWND shell = GetShellWindow()) {
            GetWindowThreadProcessId(shell, &pid);
        }
    }
    if (pid == explorerPid_ && (!pid || (explorerObjects_ && explorerState_))) return;
    ReleaseExplorerHooks();
    if (!pid) return;
    explorerPid_ = pid;
    // Scope create..reorder and state-change hooks strictly to Explorer so
    // unrelated third-party windows never wake the taskbar worker.
    explorerObjects_ = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_REORDER, nullptr, EventProc,
                                       pid, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    explorerState_ = SetWinEventHook(EVENT_OBJECT_STATECHANGE, EVENT_OBJECT_STATECHANGE, nullptr, EventProc,
                                     pid, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
}
void TaskbarWatch::MaybeAttachStartMenuHost(HWND foreground) {
    DWORD pid = 0;
    GetWindowThreadProcessId(foreground, &pid);
    if (!pid || pid == explorerPid_) return;
    bool isHost = false;
    if (pid == lastCheckedFgPid_) {
        isHost = lastCheckedFgStartMenu_;
    } else {
        isHost = IsStartMenuHostProcess(pid);
        lastCheckedFgPid_ = pid;
        lastCheckedFgStartMenu_ = isHost;
    }
    if (!isHost) return;
    if (pid == startMenuPid_ && startMenuObjects_ && startMenuState_) return;
    ReleaseStartMenuHooks();
    startMenuPid_ = pid;
    startMenuObjects_ = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_REORDER, nullptr, EventProc,
                                        pid, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    startMenuState_ = SetWinEventHook(EVENT_OBJECT_STATECHANGE, EVENT_OBJECT_STATECHANGE, nullptr, EventProc,
                                      pid, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
}
bool TaskbarWatch::Start() {
    if (window_) return true;
    if (current_) return false;
    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{}; wc.cbSize = sizeof(wc); wc.hInstance = instance;
    wc.lpfnWndProc = WindowProc; wc.lpszClassName = L"LumeTaskbarWatch";
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    if (!taskbarCreated_) return false;
    // HWND_MESSAGE would not receive Explorer's broadcast messages.
    window_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"",
                              WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, this);
    if (!window_) return false;
    ChangeWindowMessageFilterEx(window_, taskbarCreated_, MSGFLT_ALLOW, nullptr);
    WTSRegisterSessionNotification(window_, NOTIFY_FOR_THIS_SESSION);
    current_ = this;
    foreground_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, EventProc,
                                  0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (!foreground_) { Stop(); return false; }
    RefreshExplorerHooks();
    if (const HWND fg = GetForegroundWindow()) MaybeAttachStartMenuHost(fg);
    return true;
}
void TaskbarWatch::Stop() {
    if (foreground_) { UnhookWinEvent(foreground_); foreground_ = nullptr; }
    ReleaseExplorerHooks();
    ReleaseStartMenuHooks();
    lastCheckedFgPid_ = 0;
    lastCheckedFgStartMenu_ = false;
    if (window_) {
        WTSUnRegisterSessionNotification(window_);
        DestroyWindow(window_);
        window_ = nullptr;
    }
    if (current_ == this) current_ = nullptr;
    change_ = Change::None;
}
TaskbarWatch::Change TaskbarWatch::Consume() {
    RefreshExplorerHooks();
    const auto change = change_;
    change_ = Change::None;
    return change;
}
LRESULT CALLBACK TaskbarWatch::WindowProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    auto* self = reinterpret_cast<TaskbarWatch*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        self = static_cast<TaskbarWatch*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (self) {
        if (message == self->taskbarCreated_) {
            self->change_ = Change::Environment;
            self->RefreshExplorerHooks();
        } else if (message == WM_DISPLAYCHANGE || message == WM_DWMCOMPOSITIONCHANGED)
            self->change_ = Change::Environment;
        else if (message == WM_WTSSESSION_CHANGE &&
                 (w == WTS_SESSION_UNLOCK || w == WTS_SESSION_LOCK ||
                  w == WTS_CONSOLE_CONNECT || w == WTS_REMOTE_CONNECT || w == WTS_SESSION_LOGON))
            self->change_ = Change::Environment;
        else if (message == WM_POWERBROADCAST &&
                 (w == PBT_APMRESUMEAUTOMATIC || w == PBT_APMRESUMESUSPEND))
            self->change_ = Change::Environment;
        else if ((message == WM_THEMECHANGED || message == WM_SETTINGCHANGE) && self->change_ == Change::None)
            self->change_ = Change::Appearance;
    }
    return DefWindowProcW(window, message, w, l);
}
void CALLBACK TaskbarWatch::EventProc(HWINEVENTHOOK, DWORD event, HWND window, LONG object, LONG, DWORD, DWORD) {
    if (!current_) return;
    const auto changed = [] {
        if (current_->change_ == Change::None) current_->change_ = Change::Appearance;
    };
    if (event == EVENT_SYSTEM_FOREGROUND) {
        changed();
        if (window) current_->MaybeAttachStartMenuHost(window);
        return;
    }
    if (object != OBJID_WINDOW || !window) return;
    const auto root = GetAncestor(window, GA_ROOT);
    const HWND target = root ? root : window;
    if (event == EVENT_OBJECT_STATECHANGE && target == GetForegroundWindow()) {
        changed(); return;
    }
    wchar_t name[64]{};
    if (GetClassNameW(target, name, 64) &&
        (!wcscmp(name, L"Shell_TrayWnd") || !wcscmp(name, L"Shell_SecondaryTrayWnd"))) {
        if (event == EVENT_OBJECT_SHOW) current_->change_ = Change::Environment;
        else changed();
    }
}
}  // namespace lume::platform::windows
