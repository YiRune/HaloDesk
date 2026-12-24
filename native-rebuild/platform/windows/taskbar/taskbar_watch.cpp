#include "platform/windows/taskbar/taskbar_watch.h"
#include <wtsapi32.h>
#include <cwchar>

namespace lume::platform::windows {
thread_local TaskbarWatch* TaskbarWatch::current_ = nullptr;
TaskbarWatch::~TaskbarWatch() { Stop(); }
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
    // Avoid global EVENT_OBJECT_LOCATIONCHANGE: it delivers every OBJID_CURSOR
    // mouse-move event across the desktop. Runtime already polls every 1000ms.
    objects_ = SetWinEventHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_REORDER, nullptr, EventProc,
                               0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    stateObjects_ = SetWinEventHook(EVENT_OBJECT_STATECHANGE, EVENT_OBJECT_STATECHANGE, nullptr, EventProc,
                                    0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (!foreground_ || !objects_ || !stateObjects_) { Stop(); return false; }
    return true;
}
void TaskbarWatch::Stop() {
    if (foreground_) { UnhookWinEvent(foreground_); foreground_ = nullptr; }
    if (objects_) { UnhookWinEvent(objects_); objects_ = nullptr; }
    if (stateObjects_) { UnhookWinEvent(stateObjects_); stateObjects_ = nullptr; }
    if (window_) {
        WTSUnRegisterSessionNotification(window_);
        DestroyWindow(window_);
        window_ = nullptr;
    }
    if (current_ == this) current_ = nullptr;
    change_ = Change::None;
}
TaskbarWatch::Change TaskbarWatch::Consume() { const auto change = change_; change_ = Change::None; return change; }
LRESULT CALLBACK TaskbarWatch::WindowProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    auto* self = reinterpret_cast<TaskbarWatch*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        self = static_cast<TaskbarWatch*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (self) {
        if (message == self->taskbarCreated_ || message == WM_DISPLAYCHANGE || message == WM_DWMCOMPOSITIONCHANGED)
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
    if (event == EVENT_SYSTEM_FOREGROUND) { changed(); return; }
    if (object != OBJID_WINDOW || !window) return;
    const auto root = GetAncestor(window, GA_ROOT);
    if (event == EVENT_OBJECT_STATECHANGE &&
        (root ? root : window) == GetForegroundWindow()) {
        changed(); return;
    }
    wchar_t name[64]{};
    if (GetClassNameW(root ? root : window, name, 64) &&
        (!wcscmp(name, L"Shell_TrayWnd") || !wcscmp(name, L"Shell_SecondaryTrayWnd"))) {
        if (event == EVENT_OBJECT_SHOW) current_->change_ = Change::Environment;
        else changed();
    }
}
}  // namespace lume::platform::windows
