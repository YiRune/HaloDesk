// Isolated private-desktop test for TrayCatalog and Shell_NotifyIconW hosting.
// Never starts a tray host on the user's real desktop or touches real Explorer.
#include "platform/windows/control_center/quick_panel.h"
#include "platform/windows/control_center/tray_attention.h"
#include "platform/windows/control_center/qq_tray_wake.h"
#include "platform/windows/control_center/tray_menu_layout.h"
#include "platform/windows/control_center/tray_hover_preview.h"
#include "platform/windows/control_center/tray_explorer.h"
#include "platform/windows/dock/dock_sources.h"
#include "platform/windows/taskbar/explorer_taskbar.h"

#include <windows.h>
#include <windowsx.h>
#include <objbase.h>
#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <cstring>
#include <future>
#include <iostream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using lume::platform::windows::control_center::TrayCatalog;
using lume::platform::windows::control_center::TrayClick;
using lume::platform::windows::control_center::TrayHover;
using lume::platform::windows::control_center::TrayItem;
namespace qq_wake = lume::platform::windows::control_center::qq_wake;

constexpr wchar_t kPrivateDesktopPrefix[] = L"LumeTrayHost-";
constexpr wchar_t kTestWindowClass[] = L"LumeTrayHostTestWindow";
constexpr UINT kCatalogChangedMsg = WM_APP + 0x120;
constexpr UINT kTrayCallbackMsg = WM_APP + 0x121;

int gFailures = 0;

void Check(bool ok, const char* description) {
    if (!ok) {
        std::cerr << "FAIL: " << description << '\n';
        ++gFailures;
    }
}

bool OnPrivateDesktop() {
    STARTUPINFOW startup{};
    GetStartupInfoW(&startup);
    const HDESK desktop = GetThreadDesktop(GetCurrentThreadId());
    wchar_t name[256]{};
    BOOL input = TRUE;
    DWORD bytes = 0;
    return desktop != nullptr && startup.lpDesktop != nullptr &&
           GetUserObjectInformationW(desktop, UOI_NAME, name, sizeof(name), &bytes) != FALSE &&
           std::wstring_view(name).find(kPrivateDesktopPrefix) == 0 &&
           std::wstring(L"WinSta0\\") + name == startup.lpDesktop &&
           GetUserObjectInformationW(desktop, UOI_IO, &input, sizeof(input), &bytes) != FALSE &&
           !input;
}

int RunIsolatedChild() {
    wchar_t executable[32768]{};
    const DWORD length = GetModuleFileNameW(nullptr, executable, static_cast<DWORD>(std::size(executable)));
    Check(length > 0 && length < std::size(executable), "locate test executable");
    if (gFailures) return 1;

    const std::wstring name =
        std::wstring(kPrivateDesktopPrefix) + std::to_wstring(GetCurrentProcessId()) + L"-" +
        std::to_wstring(GetTickCount64());
    constexpr DWORD access =
        DESKTOP_CREATEWINDOW | DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS | DESKTOP_ENUMERATE;
    HDESK desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, access, nullptr);
    Check(desktop != nullptr, "create inactive private test desktop");
    if (!desktop) return 1;

    std::wstring command = std::wstring(L"\"") + executable + L"\" --isolated-child";
    std::wstring location = std::wstring(L"WinSta0\\") + name;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.lpDesktop = location.data();
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);

    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    const bool bounded = job != nullptr &&
                         SetInformationJobObject(job, JobObjectExtendedLimitInformation,
                                                 &limits, sizeof(limits)) != FALSE;
    Check(bounded, "configure kill-on-close job object for isolated child");

    PROCESS_INFORMATION child{};
    const bool started = bounded &&
                         CreateProcessW(executable, command.data(), nullptr, nullptr, TRUE,
                                        CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, nullptr,
                                        &startup, &child) != FALSE;
    Check(started, "launch isolated tray host child process");

    DWORD exitCode = 1;
    if (started) {
        const bool assigned = AssignProcessToJobObject(job, child.hProcess) != FALSE;
        Check(assigned, "assign isolated child to job object");
        if (!assigned) {
            TerminateProcess(child.hProcess, 1);
        } else if (ResumeThread(child.hThread) == static_cast<DWORD>(-1)) {
            Check(false, "resume isolated child thread");
        } else {
            const bool finished = WaitForSingleObject(child.hProcess, 30000) == WAIT_OBJECT_0;
            Check(finished, "isolated tray host child finishes within timeout");
            if (finished) {
                Check(GetExitCodeProcess(child.hProcess, &exitCode) != FALSE,
                      "read isolated child exit code");
            }
        }
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
    }
    if (job) CloseHandle(job);
    CloseDesktop(desktop);
    return gFailures ? 1 : static_cast<int>(exitCode);
}

struct CallbackEvent {
    WPARAM wParam = 0;
    LPARAM lParam = 0;
};

using HoverClock = std::chrono::steady_clock;
double ElapsedMs(HoverClock::time_point start, HoverClock::time_point end = HoverClock::now()) {
    return std::chrono::duration<double, std::milli>(end - start).count();
}

struct WindowInbox {
    unsigned changeCount = 0;
    unsigned programChangeCount = 0;
    std::vector<CallbackEvent> callbacks;
    RECT doubleClickAnchor{};
    HWND popup = nullptr;
    unsigned ignored = 0;
    unsigned hoverQueries = 0;
    bool deferHide = false;
    bool legacyPreview = false;
    bool popupTopmost = true;
    bool shadowBorder = false;
    LONG shadowInset = 20;
    std::optional<RECT> customPopupBounds;
    HoverClock::time_point closedAt{};
    RECT firstFrame{};
    unsigned visibleMoves = 0;
};

LRESULT CALLBACK TestWindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* inbox = reinterpret_cast<WindowInbox*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (inbox) {
        if (msg == WM_NCHITTEST && hwnd == inbox->popup && inbox->shadowBorder) {
            RECT rc{};
            if (GetWindowRect(hwnd, &rc)) {
                const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                RECT inner = rc;
                InflateRect(&inner, -inbox->shadowInset, -inbox->shadowInset);
                if (!PtInRect(&inner, pt)) return HTTRANSPARENT;
            }
            return HTCLIENT;
        }
        if (msg == WM_COMMAND && LOWORD(wParam) == 12 && HIWORD(wParam) == BN_CLICKED) {
            ++inbox->ignored;
            return 0;
        }
        if (msg == kCatalogChangedMsg) {
            if (wParam == 0 && lParam == 1) ++inbox->programChangeCount;
            else ++inbox->changeCount;
            return 0;
        }
        if (msg == WM_WINDOWPOSCHANGED && hwnd == inbox->popup) {
            const auto* pos = reinterpret_cast<const WINDOWPOS*>(lParam);
            if (pos->flags & SWP_SHOWWINDOW) GetWindowRect(hwnd, &inbox->firstFrame);
            else if (!(pos->flags & SWP_NOMOVE) && IsWindowVisible(hwnd)) ++inbox->visibleMoves;
        }
        if (msg == kTrayCallbackMsg) {
            const HWND insertAfter = inbox->popupTopmost ? HWND_TOPMOST : HWND_TOP;
            auto showAt = [&](int x, int y, int w, int h) {
                if (inbox->customPopupBounds) {
                    const RECT& r = *inbox->customPopupBounds;
                    x = r.left;
                    y = r.top;
                    w = r.right - r.left;
                    h = r.bottom - r.top;
                }
                SetWindowPos(inbox->popup, insertAfter, x, y, w, h, SWP_SHOWWINDOW | SWP_NOACTIVATE);
            };
            if (LOWORD(lParam) == WM_LBUTTONDBLCLK ||
                (inbox->popup && (LOWORD(lParam) == WM_MOUSEMOVE || LOWORD(lParam) == NIN_POPUPOPEN))) {
                NOTIFYICONIDENTIFIER id{};
                id.cbSize = sizeof(id);
                id.hWnd = hwnd;
                id.uID = inbox->legacyPreview ? static_cast<UINT>(wParam) : HIWORD(lParam);
                RECT rect{};
                if (SUCCEEDED(Shell_NotifyIconGetRect(&id, &rect)) && !IsRectEmpty(&rect)) {
                    if (LOWORD(lParam) == WM_LBUTTONDBLCLK) inbox->doubleClickAnchor = rect;
                    const POINT pt{static_cast<short>(LOWORD(wParam)), static_cast<short>(HIWORD(wParam))};
                    if (LOWORD(lParam) != WM_LBUTTONDBLCLK && (inbox->legacyPreview || PtInRect(&rect, pt)))
                        ++inbox->hoverQueries;
                    // A legacy callback carries only an icon ID. This owner
                    // cannot open a preview without a successful rectangle query.
                    if (inbox->legacyPreview && LOWORD(lParam) == WM_MOUSEMOVE)
                        showAt(rect.left, rect.top - 76, 160, 76);
                }
            }
            inbox->callbacks.push_back({wParam, lParam});
            if (LOWORD(lParam) == NIN_POPUPCLOSE || LOWORD(lParam) == WM_MOUSELEAVE)
                inbox->closedAt = HoverClock::now();
            if (inbox->popup && LOWORD(lParam) == NIN_POPUPOPEN) {
                showAt(static_cast<short>(LOWORD(wParam)) + 20, static_cast<short>(HIWORD(wParam)) - 80, 160, 76);
            } else if (inbox->popup && !inbox->deferHide &&
                       (LOWORD(lParam) == NIN_POPUPCLOSE || LOWORD(lParam) == WM_MOUSELEAVE)) {
                ShowWindow(inbox->popup, SW_HIDE);
            }
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void Pump(DWORD milliseconds) {
    const ULONGLONG deadline = GetTickCount64() + milliseconds;
    do {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (milliseconds > 0) Sleep(5);
    } while (GetTickCount64() < deadline);
}

template <class Predicate>
bool PumpUntil(DWORD timeoutMs, Predicate&& predicate, HWND simulatedHover = nullptr) {
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    for (;;) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            // The pointer stays on the user's desktop. Until the test sends
            // its explicit leave, preserve the simulated position.
            if (simulatedHover && msg.hwnd == simulatedHover && msg.message == WM_MOUSELEAVE) continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (predicate()) return true;
        if (GetTickCount64() >= deadline) return false;
        Sleep(5);
    }
}

const TrayItem* FindByLabel(const std::vector<TrayItem>& items, std::wstring_view label) {
    for (const auto& item : items) {
        if (item.label == label) return &item;
    }
    return nullptr;
}

const TrayItem* FindByIdentity(const std::vector<TrayItem>& items, const TrayItem& target) {
    for (const auto& item : items) {
        if (item.SameIdentity(target)) return &item;
    }
    return nullptr;
}

bool HasV4Callback(const std::vector<CallbackEvent>& events, UINT iconId, UINT expectedEvent, POINT pt) {
    const WORD expectedX = static_cast<WORD>(pt.x);
    const WORD expectedY = static_cast<WORD>(pt.y);
    for (const auto& ev : events) {
        if (HIWORD(ev.lParam) == static_cast<WORD>(iconId) &&
            LOWORD(ev.lParam) == static_cast<WORD>(expectedEvent) &&
            LOWORD(ev.wParam) == expectedX &&
            HIWORD(ev.wParam) == expectedY) {
            return true;
        }
    }
    return false;
}

NOTIFYICONDATAW MakeNotifyIcon(HWND owner, UINT id) {
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = owner;
    data.uID = id;
    return data;
}

// Only the inactive test desktop gets a shell. Keep it in another process
// so the production shell-PID, destruction hook and restart paths all run.
constexpr UINT kFinishTaskbar = WM_APP + 0x45;
constexpr UINT kRecreateTaskbar = WM_APP + 0x46;
constexpr auto kBridge = L"Windows.UI.Composition.DesktopWindowContentBridge";

LRESULT CALLBACK ShellFixtureProc(HWND bar, UINT msg, WPARAM w, LPARAM l) {
    if (msg == kFinishTaskbar) {
        const auto bridge = CreateWindowExW(0, kBridge, nullptr, WS_CHILD, 0, 0, 16, 16, bar,
                                             nullptr, GetModuleHandleW(nullptr), nullptr);
        return bridge && SetPropW(bar, L"TaskbandHWND", bridge);
    }
    if (msg == kRecreateTaskbar) {
        DestroyWindow(bar);
        return reinterpret_cast<LRESULT>(CreateWindowExW(0, L"Shell_TrayWnd", nullptr, WS_POPUP,
            0, 100, 640, 40, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr));
    }
    if (msg == WM_COMMAND && !l && w == 0x1234) return SetPropW(bar, L"Test.Command", bar);
    if (msg == 0x574) return SetPropW(bar, L"Test.Start", bar);
    if (msg == WM_CLOSE) PostQuitMessage(0);
    return DefWindowProcW(bar, msg, w, l);
}

int RunShellFixture() {
    if (!OnPrivateDesktop() || GetShellWindow()) return 2;
    using SetShell = BOOL(WINAPI*)(HWND);
    SetShell publish = nullptr;
    const auto entry = GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetShellWindow");
    static_assert(sizeof(entry) == sizeof(publish));
    std::memcpy(&publish, &entry, sizeof(entry));
    const auto instance = GetModuleHandleW(nullptr);
    const auto shell = CreateWindowExW(0, L"Static", nullptr, WS_POPUP, 0, 0, 100, 100,
                                       nullptr, nullptr, instance, nullptr);
    if (!shell || !publish || !publish(shell) || GetShellWindow() != shell) return 3;
    WNDCLASSW cls{};
    cls.hInstance = instance;
    cls.lpszClassName = kBridge;
    cls.lpfnWndProc = DefWindowProcW;
    if (!RegisterClassW(&cls)) return 4;
    cls.lpszClassName = L"Shell_TrayWnd";
    cls.lpfnWndProc = ShellFixtureProc;
    if (!RegisterClassW(&cls)) return 5;
    if (!CreateWindowExW(0, cls.lpszClassName, nullptr, WS_POPUP, 0, 100, 640, 40,
                         nullptr, nullptr, instance, nullptr)) return 6;
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
    DestroyWindow(shell);
    return 0;
}

HWND FirstTrayProxy() {
    HWND h = FindWindowW(L"Shell_TrayWnd", nullptr);
    DWORD pid = 0;
    if (h) GetWindowThreadProcessId(h, &pid);
    return pid == GetCurrentProcessId() ? h : nullptr;
}

struct ShellFixture {
    HANDLE process = nullptr;
    HWND bar = nullptr;
    bool Start() {
        STARTUPINFOW startup{};
        GetStartupInfoW(&startup);
        wchar_t exe[32768]{};
        GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
        auto cmd = std::wstring(L"\"") + exe + L"\" --shell-fixture";
        PROCESS_INFORMATION pi{};
        if (!OnPrivateDesktop() || !CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                                                    nullptr, nullptr, &startup, &pi)) return false;
        CloseHandle(pi.hThread);
        process = pi.hProcess;
        if (!PumpUntil(2000, [&] {
            bar = lume::platform::windows::FindExplorerTaskbar();
            DWORD pid = 0;
            return bar && GetWindowThreadProcessId(bar, &pid) && pid == pi.dwProcessId;
        })) return false;
        return Finish();
    }
    bool Finish() {
        Pump(320);
        Check(!FirstTrayProxy(), "uninitialized taskbar never gets shadowed by the proxy");
        if (!SendMessageW(bar, kFinishTaskbar, 0, 0)) return false;
        return PumpUntil(2000, [&] {
            const auto proxy = FirstTrayProxy();
            return proxy && GetPropW(proxy, L"TaskbandHWND") == GetPropW(bar, L"TaskbandHWND");
        });
    }
    void Stop() {
        if (!process) return;
        if (bar) PostMessageW(bar, WM_CLOSE, 0, 0);
        Check(WaitForSingleObject(process, 1500) == WAIT_OBJECT_0, "private shell exits");
        CloseHandle(process);
        process = nullptr;
        bar = nullptr;
    }
    ~ShellFixture() { Stop(); }
};

// Dock deliberately skips its own process. A second process on this same
// inactive desktop gives the tray owner real, independently enumerable windows.
constexpr auto PreviewClass = L"LumeTrayHostTestPreview";
constexpr auto AppPreviewClass = L"LumeTrayHostTestAppPreview";
constexpr auto CaptionPreviewClass = L"LumeTrayHostTestCaptionPreview";
constexpr auto CachedPreviewClass = L"LumeTrayHostTestCachedPreview";
constexpr auto ClickedTaskClass = L"LumeTrayHostTestClickedTask";
constexpr auto MainClass = L"LumeTrayHostTestMain";
constexpr auto QQCardClass = L"Chrome_WidgetWin_1";

LRESULT CALLBACK FramelessCaptionProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    // Both CREATE and subsequent frame recalculations must have no non-client area.
    if (msg == WM_NCCALCSIZE) return 0;
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int RunPreviewProcess() {
    if (!OnPrivateDesktop()) return 2;
    auto make = [&](const wchar_t* name, WNDPROC proc, DWORD style, DWORD extended, int x, int y) {
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = proc;
        wc.lpszClassName = name;
        if (!RegisterClassW(&wc)) return HWND{};
        return CreateWindowExW(extended, name, name, style, x, y, 160, 76, nullptr, nullptr, wc.hInstance, nullptr);
    };
    const auto preview = make(PreviewClass, DefWindowProcW, WS_POPUP, 0, 0, 0);
    // Ordinary non-topmost WS_EX_APPWINDOW preview candidate.
    const auto explicitApp = make(AppPreviewClass, DefWindowProcW, WS_POPUP, WS_EX_APPWINDOW, 0, 0);
    // Frameless Chromium/Electron-style window retaining WS_CAPTION with zero NC frame.
    const auto captionPreview = make(CaptionPreviewClass, FramelessCaptionProc,
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, WS_EX_APPWINDOW, 0, 0);
    // Pre-existing WS_VISIBLE preview parked offscreen before hover starts.
    const auto cachedPreview = make(CachedPreviewClass, DefWindowProcW,
        WS_POPUP | WS_VISIBLE, WS_EX_APPWINDOW, -32000, -32000);
    // A compact borderless task window opened by an explicit user click.
    const auto clickedTask = make(ClickedTaskClass, DefWindowProcW, WS_POPUP, WS_EX_APPWINDOW, 0, 0);
    const auto main = make(MainClass, DefWindowProcW, WS_POPUP | WS_THICKFRAME, 0, 0, 0);
    const auto card = make(QQCardClass, FramelessCaptionProc,
        WS_CAPTION | WS_CLIPSIBLINGS | WS_MINIMIZEBOX,
        WS_EX_LAYERED | WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_WINDOWEDGE, 0, 0);
    if (!card) return 1;
    if (!preview || !explicitApp || !captionPreview || !cachedPreview || !clickedTask || !main) return 1;
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
    return 0;
}

void TestRunningArea(lume::platform::windows::control_center::QuickPanel& panel, HWND input, LPARAM from, LPARAM to,
                     WindowInbox& app, POINT icon, POINT otherIcon,
                     std::optional<POINT>& pointerPosition, HWND& pointerWindow) {
    namespace sources = lume::platform::windows::dock_sources;
    STARTUPINFOW startup{};
    GetStartupInfoW(&startup);
    wchar_t exe[32768]{};
    GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
    auto cmd = std::wstring(L"\"") + exe + L"\" --preview-process";
    PROCESS_INFORMATION pi{};
    if (!OnPrivateDesktop() || !CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                                                nullptr, nullptr, &startup, &pi)) {
        Check(false, "start independent window owner on private desktop");
        return;
    }
    HWND popup = nullptr, explicitApp = nullptr, captionPreview = nullptr, cachedPreview = nullptr;
    HWND clickedTask = nullptr, main = nullptr, card = nullptr;
    const bool ready = PumpUntil(1800, [&] {
        popup = FindWindowW(PreviewClass, nullptr);
        explicitApp = FindWindowW(AppPreviewClass, nullptr);
        captionPreview = FindWindowW(CaptionPreviewClass, nullptr);
        cachedPreview = FindWindowW(CachedPreviewClass, nullptr);
        clickedTask = FindWindowW(ClickedTaskClass, nullptr);
        main = FindWindowW(MainClass, nullptr);
        card = FindWindowW(QQCardClass, nullptr);
        auto owned = [&](HWND w) {
            DWORD pid = 0;
            return w && GetWindowThreadProcessId(w, &pid) && pid == pi.dwProcessId;
        };
        return owned(popup) && owned(explicitApp) && owned(captionPreview) &&
               owned(cachedPreview) && owned(clickedTask) && owned(main) && owned(card);
    });
    Check(ready, "foreign previews and main window belong to the isolated helper");
    if (ready) {
        // The old owner ignores Close. Exercise the cross-process, non-activating
        // hide and a subsequent reuse without touching the real desktop.
        using lume::platform::windows::tray_preview::HideQQCard;
        const auto showCard = [&] {
            return SetWindowPos(card, HWND_TOPMOST, icon.x - 160, icon.y - 132, 320, 112,
                                SWP_SHOWWINDOW | SWP_NOACTIVATE) && IsWindowVisible(card);
        };
        Check(showCard(), "show retained QQ-shaped preview on private desktop");
        const HWND active = GetActiveWindow();
        Check(!HideQQCard(card, GetCurrentProcessId(), icon, otherIcon, 96) &&
              !HideQQCard(card, pi.dwProcessId, icon, {icon.x, icon.y - 60}, 96) &&
              !HideQQCard(card, pi.dwProcessId, {icon.x + 400, icon.y}, otherIcon, 96) &&
              IsWindowVisible(card), "wrong PID, pointer on a button, or unrelated geometry cannot hide a card");
        Check(HideQQCard(card, pi.dwProcessId, icon, otherIcon, 96) &&
              PumpUntil(224, [&] { return !IsWindowVisible(card); }) &&
              GetActiveWindow() == active && IsWindow(card),
              "retained foreign card hides within the original deadline without destruction or activation");
        Check(showCard(), "same preview HWND can be shown again by its owner");
        ShowWindow(card, SW_HIDE);
        const auto inspect = [&](HWND expected, const char* label) {
            const auto handle = reinterpret_cast<std::uint64_t>(expected);
            const auto apps = std::async(std::launch::async, [] { return sources::RunningApps(); }).get();
            const auto windows = sources::ProgramWindows();
            bool ok = expected ? apps.size() == 1 && apps.front().frontWindow == handle &&
                                 windows.size() == 1 && windows.front().handle == handle :
                                 apps.empty() && windows.empty();
            for (bool thumbnails : {false, true}) {
                lume::dock::Preferences settings{};
                settings.showRunning = true;
                settings.runningPreview = thumbnails;
                const auto items = lume::dock::DockItemsFor(settings, {}, apps, sources::PathKey);
                const auto n = std::count_if(items.begin(), items.end(), [](const auto& item) {
                    return item.kind == lume::dock::Kind::Running;
                });
                ok = ok && n == (expected ? 1 : 0);
            }
            if (!ok) {
                std::cerr << label << " expected=" << expected << " apps=" << apps.size()
                          << " windows=" << windows.size() << " cache=" << cachedPreview << " B=" << captionPreview;
                for (const auto& w : windows) std::cerr << " hwnd=" << reinterpret_cast<HWND>(w.handle);
                std::cerr << '\n';
            }
            Check(ok, label);
        };
        pointerPosition.reset();
        pointerWindow = nullptr;
        app.popup = popup;
        app.callbacks.clear();
        app.deferHide = true;
        app.popupTopmost = true;
        SendMessageW(input, WM_MOUSEMOVE, 0, from);
        Check(PumpUntil(500, [&] { return IsWindowVisible(popup); }, input) && app.callbacks.size() == 2,
              "hover alone shows independent preview without launching");
        inspect(nullptr, "a tray preview alone never adds a running icon or thumbnail");
        SetWindowPos(main, HWND_TOP, icon.x, icon.y - 80, 180, 90, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        inspect(main, "the same executable's real window survives grouping behind its preview");
        ShowWindow(main, SW_HIDE);
        // Opening a separate compact task window (e.g. clicking inside an identified preview)
        // must not be masked once the preview HWND is locked.
        Pump(50);
        SetWindowPos(clickedTask, HWND_TOP, icon.x + 20, icon.y - 80, 160, 76, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        inspect(clickedTask, "a separate task opened alongside an identified preview enters the running area");
        ShowWindow(clickedTask, SW_HIDE);
        SendMessageW(input, WM_MOUSELEAVE, 0, 0);
        pointerPosition = POINT{icon.x, icon.y + 120};
        pointerWindow = nullptr;
        Check(PumpUntil(650, [&] { return app.callbacks.size() == 3; }) && panel.IsTrayPopup(popup),
              "an asynchronously closing preview retains its identity");
        inspect(nullptr, "a retiring preview stays out of the task list");
        ShowWindow(popup, SW_HIDE);
        Pump(95);
        ShowWindow(popup, SW_SHOWNOACTIVATE);
        inspect(popup, "a standalone borderless window is eligible outside a hover");

        // Ordinary non-topmost WS_EX_APPWINDOW preview must be excluded while
        // preserving the pre-existing visible window.
        pointerPosition.reset();
        pointerWindow = nullptr;
        app.popup = explicitApp;
        app.popupTopmost = false;
        app.callbacks.clear();
        SendMessageW(input, WM_MOUSEMOVE, 0, from);
        Check(PumpUntil(550, [&] { return IsWindowVisible(explicitApp); }, input) &&
              panel.IsTrayPopup(explicitApp) && !panel.IsTrayPopup(popup),
              "ordinary non-topmost APPWINDOW preview is distinct from an existing borderless window");
        inspect(popup, "only the pre-existing window survives during non-topmost APPWINDOW hover");
        // Switching to icon B while A ignores Close must retire A and still exclude BOTH A and B!
        app.popup = captionPreview;
        app.legacyPreview = true;
        pointerPosition = otherIcon;
        pointerWindow = input;
        SendMessageW(input, WM_MOUSEMOVE, 0, to);
        const bool shownB = PumpUntil(900, [&] { return IsWindowVisible(captionPreview); }, input);
        if (!shownB || !panel.IsTrayPopup(explicitApp) || !panel.IsTrayPopup(captionPreview)) {
            RECT win{}, client{};
            GetWindowRect(captionPreview, &win);
            GetClientRect(captionPreview, &client);
            std::cerr << "switch visible=" << shownB << " A=" << panel.IsTrayPopup(explicitApp)
                      << " B=" << panel.IsTrayPopup(captionPreview) << " height=" << win.bottom - win.top
                      << " client=" << client.bottom << " events=" << app.callbacks.size() << '\n';
        }
        Check(shownB && panel.IsTrayPopup(explicitApp) && panel.IsTrayPopup(captionPreview),
              "retiring preview A and new frameless WS_CAPTION preview B coexist without blocking");
        inspect(popup, "multi-slot exclusion filters both retiring A and active B before grouping");
        SendMessageW(input, WM_MOUSELEAVE, 0, 0);
        pointerPosition = POINT{otherIcon.x, otherIcon.y + 120};
        pointerWindow = nullptr;
        Check(PumpUntil(650, [&] {
            return !app.callbacks.empty() && LOWORD(app.callbacks.back().lParam) == WM_MOUSELEAVE;
        }), "close frameless WS_CAPTION preview");
        ShowWindow(explicitApp, SW_HIDE);
        ShowWindow(captionPreview, SW_HIDE);
        ShowWindow(popup, SW_HIDE);
        app.legacyPreview = false;
        Pump(95);

        // Pre-existing WS_VISIBLE offscreen cached preview must NOT be frozen into `existing`.
        pointerPosition.reset();
        pointerWindow = nullptr;
        app.popup = cachedPreview;
        app.popupTopmost = false;
        app.callbacks.clear();
        SendMessageW(input, WM_MOUSEMOVE, 0, from);
        Check(PumpUntil(550, [&] {
            RECT rc{};
            return GetWindowRect(cachedPreview, &rc) && rc.left > -10000;
        }, input) && panel.IsTrayPopup(cachedPreview),
              "cached offscreen WS_VISIBLE preview candidate is recognized on hover");
        inspect(nullptr, "reused offscreen preview candidate never enters the running area");
        // Clicking the tray icon while retiring keeps the retiring preview out while allowing
        // the newly launched task window into the running area.
        SendMessageW(input, WM_LBUTTONDOWN, MK_LBUTTON, from);
        SendMessageW(input, WM_LBUTTONUP, 0, from);
        SetWindowPos(clickedTask, HWND_TOP, icon.x + 20, icon.y - 80, 160, 76, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        inspect(clickedTask, "clicking tray icon protects the clicked task while retiring preview stays excluded");
        ShowWindow(clickedTask, SW_HIDE);
        panel.Hide();
        Pump(90);
        inspect(nullptr, "closing the tray does not publish its still visible preview");
        SetWindowPos(cachedPreview, nullptr, -32000, -32000, 160, 76, SWP_NOACTIVATE | SWP_NOZORDER);
        ShowWindow(cachedPreview, SW_HIDE);
        Pump(90);
        app.deferHide = false;
        app.popupTopmost = true;
        app.popup = nullptr;
        app.callbacks.clear();
        pointerPosition.reset();
        pointerWindow = nullptr;
    }
    PostThreadMessageW(pi.dwThreadId, WM_QUIT, 0, 0);
    Check(WaitForSingleObject(pi.hProcess, 1500) == WAIT_OBJECT_0, "private window owner exits");
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

// Use the Rust layout at the actual client scale without moving the real cursor.
void TestPanelOrder(NOTIFYICONDATAW first, NOTIFYICONDATAW second, WindowInbox& app,
                    const std::string& firstKey, const std::string& secondKey) {
    using namespace lume::platform::windows::control_center;
    std::vector<TrayItem> attention;
    std::vector<std::wstring> programs;
    unsigned programUpdates = 0;
    QuickPanel panel;
    Check(panel.StartTray([&](const TrayItem& item) { attention.push_back(item); },
                          [&](const auto& paths) { programs = paths; ++programUpdates; }), "start isolated panel tray");
    Check(FirstTrayProxy() && lume::platform::windows::FindExplorerTaskbar() &&
          FirstTrayProxy() != lume::platform::windows::FindExplorerTaskbar(), "receiver is not a real taskbar");
    Check(Shell_NotifyIconW(NIM_ADD, &first) && Shell_NotifyIconW(NIM_ADD, &second), "populate panel");
    Pump(50);
    Check(attention.empty(), "startup registrations do not report unread activity");
    Check(PumpUntil(500, [&] { return !programs.empty(); }) && !panel.Visible(),
          "closed panel publishes registered program paths");
    auto frame = first;
    frame.uFlags = NIF_ICON;
    for (int i = 0; i < 4; ++i) {
        frame.hIcon = i % 2 ? first.hIcon : second.hIcon;
        Check(Shell_NotifyIconW(NIM_MODIFY, &frame) != FALSE, "update icon while the tray is closed");
        Pump(200);
        if (i < 2) Check(attention.empty(), "a single icon change is not a notification");
    }
    Check(!panel.Visible() && attention.size() == 1 && attention[0].pid == GetCurrentProcessId() &&
          attention[0].registration && attention[0].label == first.szTip && !attention[0].program.empty(),
          "a blinking registration reaches the Dock once without opening the panel");
    Check(programUpdates == 1, "animation frames do not retrigger program discovery");
    PanelAnchor anchor;
    HWND input = nullptr;
    HWND pointerWindow = nullptr;
    std::optional<POINT> pointerPosition;
    // Realistic private-desktop pointer simulation: always reports real screen
    // coordinates and ignores hidden windows just like WindowFromPoint.
    anchor.trayPointerWindow = [&](POINT& cursor) -> HWND {
        if (pointerPosition) cursor = *pointerPosition;
        if (pointerWindow && IsWindowVisible(pointerWindow)) return pointerWindow;
        if (input && IsWindowVisible(input)) {
            RECT rc{};
            if (GetWindowRect(input, &rc) && PtInRect(&rc, cursor)) return input;
        }
        return nullptr;
    };
    anchor.background = true;
    anchor.statusOwner = first.hWnd;
    unsigned returns = 0;
    anchor.expanded = [&](bool expanded) {
        if (!expanded) {
            Check(!panel.Visible(), "capsule returns only after the panel has left the screen");
            ++returns;
        }
    };
    anchor.capsule = RECT{400, 440, 616, 480};
    anchor.dpi = GetDpiForSystem();
    TrayOrder saved;
    unsigned saves = 0;
    bool writable = false;
    anchor.saveOrder = [&](const TrayOrder& order) {
        if (!writable) return false;
        saved = order;
        ++saves;
        return true;
    };
    Check(panel.Toggle(anchor, {}, {}), "open background grid");
    Pump(650);
    input = FindWindowW(L"HaloDesk.QuickPanel", L"HaloDesk 控制中心");
    RECT client{};
    Check(panel.Visible() && input && GetClientRect(input, &client), "find active input surface");
    if (!input || !panel.Visible()) return;

    const auto host = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED | WS_EX_TOOLWINDOW |
        WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP, 0, 0, 800, 1440, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    SmoothSurface layout;
    PanelView view;
    view.page = Page::Background;
    view.devices.tray.resize(2);
    const PanelGeometry geometry{{0, 0, 216, 40}, {0, 0, view.PanelWidth(), view.Height()}, 800, 1440, 1, 1, 1, 1};
    const bool rendered = host && SetLayeredWindowAttributes(host, 0, 255, LWA_ALPHA) &&
        layout.Attach(host) && layout.Present(view, geometry);
    const auto* left = view.Find({Command::Tray, 0});
    const auto* right = view.Find({Command::Tray, 1});
    Check(rendered && left && right, "measure both grid slots");
    layout.Detach();
    if (host) DestroyWindow(host);
    if (!rendered || !left || !right) return;
    auto point = [&](const Spot* spot) {
        const auto r = spot->bounds;
        return MAKELPARAM(std::lround((r.x + r.width * .5f) * client.right / view.PanelWidth()),
                          std::lround((r.y + r.height * .5f) * client.bottom / view.Height()));
    };
    const auto from = point(left), to = point(right);
    app.callbacks.clear();
    auto version = MakeNotifyIcon(first.hWnd, first.uID);
    version.uVersion = NOTIFYICON_VERSION_4;
    Check(Shell_NotifyIconW(NIM_SETVERSION, &version) != FALSE, "enable app-drawn tray popup");
    app.popup = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kTestWindowClass, L"Fixture",
        WS_POPUP, 0, 0, 160, 76, first.hWnd, nullptr, GetModuleHandleW(nullptr), &app);
    const HWND ignore = CreateWindowW(L"Button", L"忽略", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        8, 8, 80, 32, app.popup, reinterpret_cast<HMENU>(INT_PTR{12}), GetModuleHandleW(nullptr), nullptr);
    Check(app.popup && ignore, "create an app-owned action on the inactive desktop");
    auto centerOf = [](HWND w) {
        RECT r{};
        GetWindowRect(w, &r);
        return POINT{(r.left + r.right) / 2, (r.top + r.bottom) / 2};
    };
    const auto entered = HoverClock::now();
    SendMessageW(input, WM_MOUSEMOVE, 0, from);
    Check(PumpUntil(850, [&] { return IsWindowVisible(app.popup); }, input), "hover opens native app popup");
    const auto firstFrameMs = ElapsedMs(entered);
    std::cout << "first preview visible=" << firstFrameMs << "ms\n";
    Check(firstFrameMs < 140, "first native callback bypasses the text tooltip dwell");
    POINT iconPoint{static_cast<short>(LOWORD(from)), static_cast<short>(HIWORD(from))};
    ClientToScreen(input, &iconPoint);
    POINT otherIconPoint{static_cast<short>(LOWORD(to)), static_cast<short>(HIWORD(to))};
    ClientToScreen(input, &otherIconPoint);
    const auto pointMatches = [&](const CallbackEvent& ev) {
        return static_cast<short>(LOWORD(ev.wParam)) == iconPoint.x &&
               static_cast<short>(HIWORD(ev.wParam)) == iconPoint.y;
    };
    Check(app.callbacks.size() == 2 && pointMatches(app.callbacks[0]) && pointMatches(app.callbacks[1]) &&
          app.hoverQueries == 2, "Move and Open both resolve the icon before any button event");
    RECT currentPreview{};
    PumpUntil(180, [] { return false; }, input);
    Check(app.firstFrame.left == iconPoint.x + 20 && app.firstFrame.top == iconPoint.y - 80 &&
          GetWindowRect(app.popup, &currentPreview) && EqualRect(&currentPreview, &app.firstFrame) && !app.visibleMoves,
          "owner receives the correct position on first show and no post-show correction");
    Check(panel.IsTrayPopup(app.popup) && !panel.IsTrayPopup(input), "associate only the newly displayed popup");
    Check(!IsAttentionTarget(app.popup), "showing a no-activate preview does not acknowledge a notice");
    pointerPosition = POINT{iconPoint.x + 10, iconPoint.y - 6};
    pointerWindow = nullptr;
    SendMessageW(input, WM_MOUSELEAVE, 0, 0);
    Pump(125);
    Check(IsWindowVisible(ignore), "crossing the gap does not close the action");
    pointerPosition = centerOf(ignore);
    pointerWindow = ignore;
    Pump(210);
    Check(IsWindowVisible(ignore), "the pointer can stay on a child control past the crossing interval");
    if (IsWindowVisible(ignore)) SendMessageW(ignore, BM_CLICK, 0, 0);
    pointerWindow = nullptr;
    pointerPosition = POINT{iconPoint.x, iconPoint.y + 120};
    // A real Button may activate its parent during BM_CLICK. Simulate an
    // app returning focus to this thread's panel after handling the action.
    if (GetActiveWindow() == app.popup) SetActiveWindow(input);
    Check(app.ignored == 1 && panel.Visible(), "the application handles ignore without opening the tray icon");
    Check(PumpUntil(850, [&] { return !IsWindowVisible(app.popup); }), "leaving both surfaces closes the popup");
    Check(app.callbacks.size() == 3 && LOWORD(app.callbacks[0].lParam) == WM_MOUSEMOVE &&
          LOWORD(app.callbacks[1].lParam) == NIN_POPUPOPEN && LOWORD(app.callbacks[2].lParam) == NIN_POPUPCLOSE,
          "exactly one open and close with no click, activation or selection");
    pointerPosition.reset();

    // Shadow border (WM_NCHITTEST -> HTTRANSPARENT) overlapping icon B must close A and switch to B.
    app.callbacks.clear();
    app.shadowBorder = true;
    app.shadowInset = 20;
    app.customPopupBounds = RECT{otherIconPoint.x - 80, otherIconPoint.y - 70,
                                 otherIconPoint.x + 80, otherIconPoint.y + 10};
    SendMessageW(input, WM_MOUSEMOVE, 0, from);
    Check(PumpUntil(600, [&] { return IsWindowVisible(app.popup); }, input),
          "open preview with transparent shadow overlapping icon B");
    pointerPosition = centerOf(app.popup);
    pointerWindow = app.popup;
    SendMessageW(input, WM_MOUSELEAVE, 0, 0);
    Pump(200);
    Check(IsWindowVisible(app.popup), "pointer inside visible inner card keeps shadowed preview open");
    // Move off the visible edge into the 20px HTTRANSPARENT shadow right on top of icon B.
    pointerPosition = otherIconPoint;
    pointerWindow = app.popup;
    Check(PumpUntil(600, [&] { return !IsWindowVisible(app.popup); }),
          "moving off visible edge into HTTRANSPARENT shadow over icon B closes A");
    Check(PumpUntil(500, [&] {
        for (const auto& ev : app.callbacks)
            if (ev.wParam == second.uID && ev.lParam == WM_MOUSEMOVE) return true;
        return false;
    }), "closing shadowed A automatically hands hover to uncovered icon B");
    app.shadowBorder = false;
    app.customPopupBounds.reset();
    pointerWindow = nullptr;
    pointerPosition = POINT{iconPoint.x, iconPoint.y + 120};
    SendMessageW(input, WM_MOUSELEAVE, 0, 0);
    Pump(120);
    pointerPosition.reset();

    // Per-pixel-alpha WS_EX_LAYERED popup returning HTCLIENT in its baked shadow rim over icon B
    // must yield to icon B while still protecting a real child button near the edge.
    const HWND layered = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kTestWindowClass, L"LayeredShadowFixture", WS_POPUP, 0, 0, 160, 80, first.hWnd, nullptr,
        GetModuleHandleW(nullptr), &app);
    const HWND layeredBtn = CreateWindowW(L"Button", L"保留", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        8, 56, 60, 20, layered, reinterpret_cast<HMENU>(INT_PTR{12}), GetModuleHandleW(nullptr), nullptr);
    Check(layered && layeredBtn, "create per-pixel-alpha layered preview with edge child button");
    if (layered && layeredBtn) {
        const HWND savedPopup = app.popup;
        app.popup = layered;
        app.callbacks.clear();
        app.customPopupBounds = RECT{otherIconPoint.x - 80, otherIconPoint.y - 68,
                                     otherIconPoint.x + 80, otherIconPoint.y + 12};
        SendMessageW(input, WM_MOUSEMOVE, 0, from);
        Check(PumpUntil(600, [&] { return IsWindowVisible(layered); }, input),
              "open per-pixel-alpha layered preview overlapping icon B");
        SendMessageW(input, WM_MOUSELEAVE, 0, 0);
        pointerPosition = centerOf(layeredBtn);
        pointerWindow = layeredBtn;
        Pump(200);
        Check(IsWindowVisible(layered), "child button near layered preview edge stays protected");
        pointerPosition = otherIconPoint;
        pointerWindow = layered;
        Check(PumpUntil(600, [&] { return !IsWindowVisible(layered); }),
              "moving into per-pixel-alpha shadow rim over icon B closes layered preview");
        app.customPopupBounds.reset();
        app.popup = savedPopup;
        pointerWindow = nullptr;
        pointerPosition = POINT{iconPoint.x, iconPoint.y + 120};
        SendMessageW(input, WM_MOUSELEAVE, 0, 0);
        Pump(120);
        pointerPosition.reset();
    }
    if (layered) {
        // A layered owner may keep a fully opaque surface mapped after Close.
        // The pointer is eight pixels inside its lower edge over the next icon.
        const HWND savedPopup = app.popup;
        Check(SetLayeredWindowAttributes(layered, 0, 255, LWA_ALPHA) != FALSE,
              "use a constant-alpha tool preview with a retained edge");
        app.popup = layered;
        app.deferHide = true;
        app.customPopupBounds = RECT{otherIconPoint.x - 159, otherIconPoint.y - 220,
                                     otherIconPoint.x + 276, otherIconPoint.y + 8};
        for (const bool reverse : {true, false}) {
            app.callbacks.clear();
            SendMessageW(input, WM_MOUSEMOVE, 0, from);
            Check(PumpUntil(500, [&] { return IsWindowVisible(layered); }, input),
                  "open retained layered preview A");
            pointerWindow = layered;
            pointerPosition = otherIconPoint;
            SendMessageW(input, WM_MOUSELEAVE, 0, 0);
            Check(PumpUntil(180, [&] {
                return app.callbacks.size() == 3 && LOWORD(app.callbacks.back().lParam) == NIN_POPUPCLOSE;
            }), "edge over B closes A without another panel move");
            if (reverse) {
                // No WM_MOUSEMOVE reaches the panel through the old preview.
                pointerPosition = iconPoint;
                Check(PumpUntil(170, [&] {
                    return app.callbacks.size() == 5 && LOWORD(app.callbacks.back().lParam) == NIN_POPUPOPEN;
                }), "A to B to A replaces the queued B with the latest sampled icon");
                Pump(270);
                Check(app.callbacks.size() == 5 && panel.Visible(), "no stale B after reclaiming A");
            } else {
                Check(PumpUntil(390, [&] {
                    return app.callbacks.size() == 4 && app.callbacks.back().wParam == second.uID &&
                           app.callbacks.back().lParam == WM_MOUSEMOVE;
                }) && ElapsedMs(app.closedAt) < 400, "stubborn A gives way to B before the old 450 ms budget");
                SendMessageW(input, WM_ACTIVATE, WA_INACTIVE, reinterpret_cast<LPARAM>(layered));
                Check(panel.Visible(), "delayed activation of retired A cannot dismiss B");
                SendMessageW(input, WM_ACTIVATE, WA_ACTIVE, 0);
                Pump(260);
                Check(panel.Visible() && IsWindowVisible(layered) && app.callbacks.size() == 4,
                      "retired A under the pointer does not make B leave or reopen");
            }
            pointerPosition = POINT{otherIconPoint.x, otherIconPoint.y + 120};
            pointerWindow = nullptr;
            SendMessageW(input, WM_MOUSELEAVE, 0, 0);
            ShowWindow(layered, SW_HIDE);
            Pump(260);
            pointerPosition.reset();
        }
        app.customPopupBounds.reset();
        app.deferHide = false;
        app.popup = savedPopup;
        DestroyWindow(layered);
    }

    // Legacy ID-only protocol: WM_MOUSEMOVE opens using SetAnchor, leaving away skips
    // crossing grace, clears anchor, and delivers WM_MOUSELEAVE within 100 ms.
    version.uVersion = NOTIFYICON_VERSION;
    Check(Shell_NotifyIconW(NIM_SETVERSION, &version) != FALSE, "use an ID-only callback");
    app.callbacks.clear();
    app.hoverQueries = 0;
    app.legacyPreview = true;
    SendMessageW(input, WM_MOUSEMOVE, 0, from);
    Check(PumpUntil(850, [&] { return IsWindowVisible(app.popup); }, input) &&
          app.callbacks.size() == 1 && app.callbacks.front().wParam == first.uID &&
          app.callbacks.front().lParam == WM_MOUSEMOVE && app.hoverQueries == 1 &&
          app.firstFrame.top < iconPoint.y && app.firstFrame.bottom <= iconPoint.y &&
          iconPoint.y - app.firstFrame.bottom < MulDiv(80, anchor.dpi, 96) && !app.visibleMoves,
          "legacy owner opens next to its icon from one pointer move without a click");
    pointerPosition = POINT{iconPoint.x, iconPoint.y + 110};
    pointerWindow = nullptr;
    const auto leaveAt = HoverClock::now();
    SendMessageW(input, WM_MOUSELEAVE, 0, 0);
    NOTIFYICONIDENTIFIER hovered{};
    hovered.cbSize = sizeof(hovered);
    hovered.hWnd = first.hWnd;
    hovered.uID = first.uID;
    Check(PumpUntil(900, [&] {
        RECT ended{};
        return FAILED(Shell_NotifyIconGetRect(&hovered, &ended));
    }), "leaving the legacy icon releases the hit rectangle");
    Check(PumpUntil(150, [&] { return !IsWindowVisible(app.popup); }) &&
          app.callbacks.size() == 2 && app.callbacks.back().lParam == WM_MOUSELEAVE &&
          app.callbacks.back().wParam == first.uID, "move-only owner receives its matching leave");
    std::cout << "icon away to callback=" << ElapsedMs(leaveAt, app.closedAt)
              << "ms hidden=" << ElapsedMs(leaveAt) << "ms\n";
    Check(app.closedAt >= leaveAt && ElapsedMs(leaveAt, app.closedAt) <= 100,
          "moving away from the popup skips crossing grace");
    pointerPosition.reset();
    ShowWindow(app.popup, SW_HIDE);
    app.legacyPreview = false;
    version.uVersion = NOTIFYICON_VERSION_4;
    Check(Shell_NotifyIconW(NIM_SETVERSION, &version) != FALSE, "restore versioned popup callbacks");

    // Fast A->B with normal async close, late popup after close, and stubborn close-ignoring app.
    for (bool late : {false, true}) {
        const HWND previewWindow = app.popup;
        app.callbacks.clear();
        app.deferHide = true;
        if (late) app.popup = nullptr;
        SendMessageW(input, WM_MOUSEMOVE, 0, from);
        Check(PumpUntil(500, [&] { return app.callbacks.size() == 2; }, input), "open A before switch");
        SendMessageW(input, WM_MOUSEMOVE, 0, to);
        Check(PumpUntil(110, [&] { return app.callbacks.size() >= 3; }, input) &&
              LOWORD(app.callbacks[2].lParam) == NIN_POPUPCLOSE, "retire A on entering B");
        app.popup = previewWindow;
        if (late) ShowWindow(app.popup, SW_SHOWNOACTIVATE);
        PumpUntil(late ? 140 : 180, [] { return false; }, input);
        const auto count = late ? 4u : 3u;
        Check(IsWindowVisible(app.popup) && app.callbacks.size() == count &&
              LOWORD(app.callbacks.back().lParam) == NIN_POPUPCLOSE,
              "B briefly waits for A to hide, including a preview shown after close");
        if (late) {
            pointerPosition = POINT{iconPoint.x, iconPoint.y + 120};
            SendMessageW(input, WM_MOUSELEAVE, 0, 0);
            ShowWindow(app.popup, SW_HIDE);
            Pump(160);
            Check(app.callbacks.size() == count, "leaving B cancels its pending start");
            pointerPosition.reset();
            SendMessageW(input, WM_MOUSEMOVE, 0, to);
        }
        app.deferHide = false;
        ShowWindow(app.popup, SW_HIDE);
        app.legacyPreview = true;
        Check(PumpUntil(450, [&] { return IsWindowVisible(app.popup); }, input) &&
              app.callbacks.size() == count + 1 &&
              app.callbacks.back().wParam == second.uID && app.callbacks.back().lParam == WM_MOUSEMOVE,
              "B opens after A disappears without another pointer move");
        pointerPosition = POINT{otherIconPoint.x, otherIconPoint.y + 120};
        SendMessageW(input, WM_MOUSELEAVE, 0, 0);
        Check(PumpUntil(650, [&] { return !IsWindowVisible(app.popup); }), "B can close independently");
        app.legacyPreview = false;
        pointerPosition.reset();
    }

    // Stubborn app A that completely ignores NIN_POPUPCLOSE must NOT block icon B forever.
    {
        app.callbacks.clear();
        app.deferHide = true;
        SendMessageW(input, WM_MOUSEMOVE, 0, from);
        Check(PumpUntil(500, [&] { return IsWindowVisible(app.popup); }, input),
              "open stubborn preview A before switching to B");
        SendMessageW(input, WM_MOUSEMOVE, 0, to);
        app.legacyPreview = true;
        Check(PumpUntil(850, [&] {
            for (const auto& ev : app.callbacks)
                if (ev.wParam == second.uID && ev.lParam == WM_MOUSEMOVE) return true;
            return false;
        }, input) && panel.IsTrayPopup(app.popup),
              "close-ignoring preview A retires within bounded timeout and unblocks B");
        app.deferHide = false;
        app.legacyPreview = false;
        ShowWindow(app.popup, SW_HIDE);
        pointerPosition = POINT{otherIconPoint.x, otherIconPoint.y + 120};
        SendMessageW(input, WM_MOUSELEAVE, 0, 0);
        Pump(100);
        pointerPosition.reset();
    }
    DestroyWindow(app.popup);
    app.popup = nullptr;

    // Slow, unowned layered tools outside vicinity must never be repositioned or claimed.
    app.callbacks.clear();
    SendMessageW(input, WM_MOUSEMOVE, 0, from);
    Check(PumpUntil(850, [&] { return app.callbacks.size() == 2; }, input), "start delayed tool hover");
    PumpUntil(1100, [] { return false; }, input);
    const HWND tool = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED,
        kTestWindowClass, L"Tool", WS_POPUP, 0, 0, 290, 152, nullptr, nullptr, GetModuleHandleW(nullptr), &app);
    SetWindowLongPtrW(tool, GWL_STYLE, WS_CLIPSIBLINGS | WS_CLIPCHILDREN | WS_SYSMENU | WS_MINIMIZEBOX);
    RECT beforeTool{}, afterTool{};
    const HWND priorActive = GetActiveWindow();
    Check(tool && SetLayeredWindowAttributes(tool, 0, 255, LWA_ALPHA) &&
          SetWindowPos(tool, HWND_TOPMOST, iconPoint.x - 145, -24, 290, 152, SWP_SHOWWINDOW | SWP_NOACTIVATE) &&
          GetWindowRect(tool, &beforeTool), "show a separate aligned tool");
    PumpUntil(420, [] { return false; }, input);
    Check(GetWindowRect(tool, &afterTool) && EqualRect(&beforeTool, &afterTool) && !panel.IsTrayPopup(tool) &&
          GetActiveWindow() == priorActive && panel.Visible(), "no proxy correction of a third-party window");
    pointerPosition = POINT{iconPoint.x, iconPoint.y + 120};
    SendMessageW(input, WM_MOUSELEAVE, 0, 0);
    Check(PumpUntil(850, [&] { return app.callbacks.size() == 3; }) &&
          LOWORD(app.callbacks.back().lParam) == NIN_POPUPCLOSE, "leave closes delayed hover once");
    pointerPosition.reset();
    if (tool) DestroyWindow(tool);
    Check(panel.Visible(), "no-activate popup dismissal leaves panel visible");
    app.callbacks.clear();
    auto drag = [&] {
        SendMessageW(input, WM_LBUTTONDOWN, MK_LBUTTON, from);
        SendMessageW(input, WM_MOUSEMOVE, MK_LBUTTON, to);
        Pump(60);
    };
    drag();
    SendMessageW(input, WM_KEYDOWN, VK_ESCAPE, 0);
    Check(saves == 0 && app.callbacks.empty() && panel.Visible(), "cancel drag without activation or save");
    drag();
    SendMessageW(input, WM_LBUTTONUP, 0, to);
    Pump(80);
    Check(!saves && app.callbacks.empty(), "failed save cannot commit or launch");
    writable = true;
    drag();
    const auto gap = MAKELPARAM((LOWORD(from) + LOWORD(to)) / 2, HIWORD(from));
    SendMessageW(input, WM_LBUTTONUP, 0, gap);
    Pump(80);
    Check(saves == 1 && saved == TrayOrder{secondKey, firstKey} && app.callbacks.empty(),
          "save rollback restores order and dropping in the gutter commits the preview once");
    Check(!panel.DismissToStatus(nullptr) && !panel.DismissToStatus(input) && panel.Visible(),
          "unrelated Dock owners cannot close a status panel");
    Check(panel.DismissToStatus(anchor.statusOwner), "outside click starts status return");
    SendMessageW(input, WM_ACTIVATE, WA_INACTIVE, 0);
    Check(PumpUntil(1400, [&] { return returns == 1; }) && !panel.Visible() &&
          !panel.DismissToStatus(anchor.statusOwner), "click before deactivation returns one capsule");
    anchor.order = saved;
    Check(panel.Toggle(anchor, {}, {}), "open saved order");
    Pump(600);
    SendMessageW(input, WM_LBUTTONDOWN, MK_LBUTTON, from);
    SendMessageW(input, WM_LBUTTONUP, 0, from);
    Check(PumpUntil(800, [&] {
        for (const auto& ev : app.callbacks)
            if (ev.lParam == WM_LBUTTONUP) return ev.wParam == second.uID;
        return false;
    }), "first slot after reopening invokes second app");
    SendMessageW(input, WM_ACTIVATE, WA_INACTIVE, 0);
    if (panel.Visible()) Check(panel.DismissToStatus(anchor.statusOwner), "join an ongoing status return");
    Check(PumpUntil(1400, [&] { return returns == 2; }) && !panel.Visible(),
          "deactivation before outside click returns one capsule");

    // The owner may activate its preview before Windows can name the next
    // window, or report a child HWND after a slow response to NIN_POPUPOPEN.
    anchor.order = {firstKey, secondKey};
    Check(panel.Toggle(anchor, {}, {}), "reopen panel for activatable popup handoff");
    Pump(600);
    const HWND preview = CreateWindowExW(WS_EX_TOOLWINDOW, kTestWindowClass, L"ActivatableFixture",
        WS_POPUP, 0, 0, 160, 76, first.hWnd, nullptr, GetModuleHandleW(nullptr), &app);
    const HWND action = CreateWindowW(L"Button", L"忽略", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        8, 8, 80, 32, preview, reinterpret_cast<HMENU>(INT_PTR{12}), GetModuleHandleW(nullptr), nullptr);
    Check(preview && action && panel.Visible(), "create activatable preview and reopen tray");
    auto popupEvents = [&](UINT code) {
        unsigned count = 0;
        for (const auto& ev : app.callbacks) if (LOWORD(ev.lParam) == code) ++count;
        return count;
    };
    for (const bool delayed : {false, true}) {
        if (!preview || !action || !panel.Visible()) break;
        app.callbacks.clear();
        app.popup = delayed ? nullptr : preview;
        SendMessageW(input, WM_MOUSEMOVE, 0, from);
        Check(PumpUntil(850, [&] { return popupEvents(NIN_POPUPOPEN) == 1; }, input),
              "hover requests activatable preview");
        if (delayed) {
            // Reuse the same anchored window after the fast probe period.
            Check(!PumpUntil(1100, [&] { return popupEvents(NIN_POPUPCLOSE) != 0; }, input),
                  "slow app retains hover while polling backs off");
            app.popup = preview;
            ShowWindow(preview, SW_SHOWNOACTIVATE);
        }
        Check(panel.IsTrayPopup(preview) && panel.IsTrayPopup(action), "associate popup and child action");
        Check(!IsAttentionTarget(preview) && !IsAttentionTarget(action), "preview controls cannot clear notifications");
        RECT previewBounds{};
        GetWindowRect(preview, &previewBounds);
        HWND chat = CreateWindowExW(0, kTestWindowClass, L"Conversation", WS_POPUP | WS_THICKFRAME,
            previewBounds.left, previewBounds.top, 200, 150, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        ShowWindow(chat, SW_SHOWNOACTIVATE);
        Check(chat && IsAttentionTarget(chat) && !panel.IsTrayPopup(chat),
              "a small resizable conversation at the preview location is an app window");
        if (chat) DestroyWindow(chat);
        SendMessageW(input, WM_MOUSELEAVE, 0, 0);
        if (delayed) SendMessageW(input, WM_CANCELMODE, 0, 0);
        SendMessageW(input, WM_ACTIVATE, WA_INACTIVE, delayed ? reinterpret_cast<LPARAM>(action) : 0);
        SetActiveWindow(preview);
        pointerPosition = centerOf(action);
        pointerWindow = action;
        Pump(600);
        Check(panel.Visible() && !popupEvents(NIN_POPUPCLOSE) && IsWindowVisible(action),
              delayed ? "child-button handoff keeps tray open" : "null-HWND handoff keeps tray open");
        const auto before = app.ignored;
        if (delayed) {
            pointerWindow = nullptr;
            pointerPosition = POINT{iconPoint.x, iconPoint.y + 120};
            const auto departed = HoverClock::now();
            const bool hidden = PumpUntil(550, [&] { return !IsWindowVisible(preview); });
            std::cout << "button leave to callback=" << ElapsedMs(departed, app.closedAt)
                      << "ms hidden=" << ElapsedMs(departed) << "ms\n";
            Check(hidden && popupEvents(NIN_POPUPCLOSE) == 1 && app.closedAt >= departed &&
                  ElapsedMs(departed, app.closedAt) <= 100,
                  "leaving a foreground preview button delivers close within 100 ms");
            SetActiveWindow(input);
            pointerPosition.reset();
            continue;
        }
        if (IsWindowVisible(action)) SendMessageW(action, BM_CLICK, 0, 0);
        pointerWindow = nullptr;
        pointerPosition = POINT{iconPoint.x, iconPoint.y + 120};
        Check(app.ignored == before + 1, "app handles the action while the tray stays open");
        SetActiveWindow(input);
        SendMessageW(input, WM_MOUSELEAVE, 0, 0);
        Check(PumpUntil(1000, [&] { return !IsWindowVisible(preview); }) && panel.Visible() &&
              popupEvents(NIN_POPUPCLOSE) == 1, "return to tray closes only the preview exactly once");
        pointerPosition.reset();
    }
    app.popup = nullptr;
    if (preview) DestroyWindow(preview);

    app.callbacks.clear();
    SendMessageW(input, WM_LBUTTONDOWN, MK_LBUTTON, to);
    SendMessageW(input, WM_LBUTTONUP, 0, to);
    Check(PumpUntil(800, [&] {
        for (const auto& ev : app.callbacks)
            if (ev.lParam == WM_LBUTTONUP) return ev.wParam == second.uID;
        return false;
    }), "tray remains interactive after returning from an activatable popup");

    const HWND outside = CreateWindowExW(WS_EX_TOOLWINDOW, kTestWindowClass, L"Outside",
        WS_POPUP, 2000, 2000, 120, 80, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Check(outside != nullptr, "create unrelated window");
    if (outside) {
        app.popup = CreateWindowExW(WS_EX_TOOLWINDOW, kTestWindowClass, L"Temporary preview", WS_POPUP,
            0, 0, 140, 80, first.hWnd, nullptr, GetModuleHandleW(nullptr), &app);
        SendMessageW(input, WM_MOUSEMOVE, 0, from);
        Check(PumpUntil(850, [&] { return popupEvents(NIN_POPUPOPEN) == 1 && IsWindowVisible(app.popup); }, input),
              "begin a fresh hover before switching away");
        // Focus passes through the popup, so the panel won't receive a
        // second WA_INACTIVE when the unrelated window takes over.
        SendMessageW(input, WM_ACTIVATE, WA_INACTIVE, 0);
        SetActiveWindow(app.popup);
        SendMessageW(input, WM_MOUSELEAVE, 0, 0);
        pointerPosition = POINT{iconPoint.x, iconPoint.y + 150};
        pointerWindow = nullptr;
        ShowWindow(outside, SW_SHOW);
        SetActiveWindow(outside);
        Check(!panel.IsTrayPopup(outside), "unrelated window is not a preview");
        Check(PumpUntil(1400, [&] { return !panel.Visible() && returns == 3; }),
              "switching away during hover still closes tray and returns one capsule");
        pointerPosition.reset();
        if (panel.Visible()) panel.Hide();
        DestroyWindow(app.popup);
        app.popup = nullptr;
        DestroyWindow(outside);
    }

    // Foreground keep-alive must NEVER renew indefinitely when a preview
    // stays active and ignores NIN_POPUPCLOSE after the pointer leaves.
    for (const bool switchIcons : {false, true}) {
        const unsigned returnsBeforeStubborn = returns;
        Check(panel.Toggle(anchor, {}, {}), "reopen tray for stubborn foreground preview timeout");
        Pump(600);
        app.callbacks.clear();
        app.deferHide = true;
        app.popup = CreateWindowExW(WS_EX_TOOLWINDOW, kTestWindowClass, L"StubbornForeground", WS_POPUP,
            0, 0, 140, 80, first.hWnd, nullptr, GetModuleHandleW(nullptr), &app);
        SendMessageW(input, WM_MOUSEMOVE, 0, from);
        Check(PumpUntil(600, [&] { return IsWindowVisible(app.popup); }, input),
              "open stubborn foreground preview");
        SendMessageW(input, WM_MOUSELEAVE, 0, 0);
        SendMessageW(input, WM_ACTIVATE, WA_INACTIVE, 0);
        SetActiveWindow(app.popup);
        pointerPosition = centerOf(app.popup);
        pointerWindow = app.popup;
        Pump(200);
        Check(panel.Visible(), "panel stays open while pointer remains on stubborn foreground preview");
        const HWND oldPreview = app.popup;
        if (switchIcons) {
            // Both registrations use the same fixture process. A keeps activation
            // after Close while the panel itself receives the pointer over B.
            const HWND newPreview = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                kTestWindowClass, L"CurrentPreview", WS_POPUP, 0, 0, 160, 76, second.hWnd, nullptr,
                GetModuleHandleW(nullptr), &app);
            app.popup = newPreview;
            app.legacyPreview = true;
            pointerWindow = input;
            pointerPosition = otherIconPoint;
            SendMessageW(input, WM_MOUSEMOVE, 0, to);
            Check(PumpUntil(600, [&] {
                return popupEvents(NIN_POPUPCLOSE) == 1 && IsWindowVisible(newPreview);
            }, input), "B appears while A ignores Close");
            PumpUntil(520, [] { return false; }, input);
            Check(panel.Visible() && returns == returnsBeforeStubborn && GetActiveWindow() == oldPreview &&
                  panel.IsTrayPopup(oldPreview) && panel.IsTrayPopup(newPreview) && !popupEvents(WM_MOUSELEAVE),
                  "direct hit on B survives focus timeout without taking activation from A");
            pointerWindow = newPreview;
            pointerPosition = centerOf(newPreview);
            SendMessageW(input, WM_MOUSELEAVE, 0, 0);
            Pump(420);
            Check(panel.Visible() && GetActiveWindow() == oldPreview && !popupEvents(WM_MOUSELEAVE),
                  "entering B keeps the panel open with retired A still active");
        }
        // Now leave both preview and panel while preview stays active and ignores Close.
        pointerWindow = nullptr;
        pointerPosition = POINT{iconPoint.x, iconPoint.y + 150};
        Check(PumpUntil(1100, [&] { return !panel.Visible() && returns == returnsBeforeStubborn + 1; }) &&
              popupEvents(NIN_POPUPCLOSE) >= 1,
              "leaving a stubborn foreground preview closes the tray instead of renewing forever");
        if (switchIcons) Check(popupEvents(WM_MOUSELEAVE) == 1, "leaving both surfaces ends B exactly once");
        app.legacyPreview = false;
        app.deferHide = false;
        pointerPosition.reset();
        if (switchIcons) DestroyWindow(app.popup);
        DestroyWindow(oldPreview);
        app.popup = nullptr;
        returns = returnsBeforeStubborn; // keep downstream return-count assertions aligned
    }

    // A tray app can bring a normal main window to the foreground on either
    // click. Keep the pointer in the grid without moving the desktop cursor.
    const HWND main = CreateWindowExW(WS_EX_APPWINDOW, kTestWindowClass, L"RestoredApp",
        WS_OVERLAPPEDWINDOW, 20, 20, 250, 160, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    unsigned returnQueries = 0;
    anchor.returnCapsule = [&] {
        ++returnQueries;
        auto updated = anchor.capsule;
        OffsetRect(&updated, 34, 0); // app strip reached the work-area edge
        return updated;
    };
    Check(main && panel.Toggle(anchor, {}, {}), "open tray for launching a background application");
    Pump(600);
    RECT original{};
    Check(GetWindowRect(input, &original) != FALSE, "read open tray position");
    const auto clickSecond = [&] {
        SendMessageW(input, WM_MOUSEMOVE, 0, to);
        SendMessageW(input, WM_LBUTTONDOWN, MK_LBUTTON, to);
        SendMessageW(input, WM_LBUTTONUP, 0, to);
    };
    if (main && panel.Visible()) {
        app.callbacks.clear();
        clickSecond();
        ShowWindow(main, SW_SHOW);
        SetActiveWindow(main);
        SendMessageW(input, WM_ACTIVATE, WA_INACTIVE, reinterpret_cast<LPARAM>(main));
        const auto settle = GetDoubleClickTime() + 750;
        PumpUntil(settle, [] { return false; }, input);
        Check(panel.Visible() && returns == 3 && GetActiveWindow() == main && !panel.IsTrayPopup(main),
              "opening an app keeps tray available without stealing focus or treating it as a hover popup");
        if (panel.Visible()) {
            SetActiveWindow(input);
            clickSecond();
            clickSecond();
            SetActiveWindow(main);
            PumpUntil(850, [] { return false; }, input);
            RECT current{};
            Check(!returnQueries && GetWindowRect(input, &current) && EqualRect(&original, &current),
                  "new running items cannot move the open grid or its hit targets");
            Check(panel.Visible() && GetActiveWindow() == main && returns == 3,
                  "double-click launch also preserves tray and foreground application");
            SendMessageW(input, WM_MOUSELEAVE, 0, 0);
            pointerPosition = POINT{iconPoint.x, iconPoint.y + 150};
            pointerWindow = nullptr;
            Check(PumpUntil(1600, [&] { return !panel.Visible() && returns == 4; }),
                  "leaving the grid for the active app returns the capsule once");
            pointerPosition.reset();
            BOOL animations = FALSE;
            if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0) && animations)
                Check(returnQueries == 1, "animated return samples the current capsule only once");
        }
    } else Check(false, "tray available for application launch");
    if (main) DestroyWindow(main);

    // A slow tool menu can take focus after the system sent CANCELMODE.
    // An owner that opens toward the work area must clear the Dock on its first frame.
    anchor.returnCapsule = {};
    anchor.bar = {0, 420, 740, 500};
    Check(panel.Toggle(anchor, {}, {}), "open tray for native context menu");
    Pump(550);
    app.callbacks.clear();
    SendMessageW(input, WM_RBUTTONDOWN, MK_RBUTTON, from);
    SendMessageW(input, WM_RBUTTONUP, 0, from);
    SendMessageW(input, WM_CANCELMODE, 0, 0);
    SendMessageW(input, WM_ACTIVATE, WA_INACTIVE, 0);
    Pump(230);
    POINT menuPoint{};
    bool gotContext = false;
    for (const auto& ev : app.callbacks) if (LOWORD(ev.lParam) == WM_CONTEXTMENU) {
        menuPoint = {static_cast<short>(LOWORD(ev.wParam)), static_cast<short>(HIWORD(ev.wParam))};
        gotContext = true;
    }
    Check(gotContext && menuPoint.y < anchor.bar.top, "the context callback stays inside the free work area");
    const HWND menu = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kTestWindowClass, L"TrayMenu",
        WS_POPUP, menuPoint.x, menuPoint.y - 180, 135, 180, first.hWnd, nullptr, GetModuleHandleW(nullptr), &app);
    if (menu) {
        ShowWindow(menu, SW_SHOW);
        RECT initialMenu{};
        GetWindowRect(menu, &initialMenu);
        SetActiveWindow(menu);
        Pump(1150);
        RECT placed{}, overlap{};
        Check(panel.Visible() && panel.IsTrayPopup(menu) && returns == 4,
              "late right-click menu keeps the panel open after focus handoff");
        Check(GetWindowRect(menu, &placed) && EqualRect(&placed, &initialMenu) && !IntersectRect(&overlap, &placed, &anchor.bar) &&
              placed.right - placed.left == 135 && placed.bottom - placed.top == 180,
              "native menu clears the Dock from first show without later repositioning");
        DestroyWindow(menu);
    } else Check(false, "create delayed app-owned tray menu");
    panel.Hide();

    anchor.bar = {};
    Check(panel.Toggle(anchor, {}, {}), "reopen for independent process preview tests");
    Pump(600);
    TestRunningArea(panel, input, from, to, app, iconPoint, otherIconPoint, pointerPosition, pointerWindow);
    panel.Hide();

    Shell_NotifyIconW(NIM_DELETE, &first);
    Shell_NotifyIconW(NIM_DELETE, &second);
    Check(PumpUntil(500, [&] { return programs.empty(); }) && !panel.Visible(),
          "removing the final registration clears the program while the tray stays closed");
    panel.Stop();
}

namespace native = lume::platform::windows::control_center::explorer_tray;

void TestTrayNotices() {
    using namespace lume::platform::windows::control_center;
    using lume::platform::windows::SpaceInsideDock;
    const RECT work{-1400, -200, -100, 820};
    for (const auto edge : {lume::dock::Edge::Bottom, lume::dock::Edge::Top,
                            lume::dock::Edge::Left, lume::dock::Edge::Right}) {
        const RECT bar = edge == lume::dock::Edge::Bottom ? RECT{-1140, 740, -400, 810} :
                         edge == lume::dock::Edge::Top ? RECT{-1140, -195, -400, -125} :
                         edge == lume::dock::Edge::Left ? RECT{-1390, 0, -1320, 670} : RECT{-180, 0, -110, 670};
        const RECT room = SpaceInsideDock(work, bar, edge, 12);
        const auto fit = FitTrayMenu({bar.left, bar.top, bar.left + 160, bar.top + 220}, room);
        RECT overlap{};
        Check(!IntersectRect(&overlap, &fit, &bar) && fit.left >= room.left && fit.top >= room.top &&
              fit.right <= room.right && fit.bottom <= room.bottom &&
              fit.right - fit.left == 160 && fit.bottom - fit.top == 220,
              "all Dock edges exclude the menu footprint on a negative-coordinate display");
    }
    TrayNotices notices;
    TrayNotice blink;
    blink.pid = 11;
    blink.program = L"C:\\Apps\\Mail.exe";
    blink.registration = 101;
    blink.detail = L"Mail\r\n2 new messages";
    RecordTrayNotice(notices, blink);
    Check(TrayNoticeSummary(notices, true) == L"Mail · 2 new messages",
          "collapsed tray reports native status instead of an anonymous dot");
    std::vector<TrayItem> items{{100, L"Mail", {}, "first", 11, blink.program},
                                {101, L"Mail\n2 new messages", {}, "second", 11, blink.program},
                                {102, L"微信", {}, "third", 12, L"C:\\Apps\\Weixin.exe"}};
    ProjectTrayNotices(items, notices);
    Check(!items[0].alert && items[1].alert && !items[2].alert &&
          items[1].hoverText.find(L"2 new messages") != std::wstring::npos, "exact blinking icon wins over duplicate PID");
    TrayNotice chat;
    chat.source = "wechat";
    chat.preview = true;
    chat.detail = L"Sender · hello";
    RecordTrayNotice(notices, chat);
    Check(TrayNoticeSummary(notices, false).find(L"微信") != std::wstring::npos &&
          TrayNoticeSummary(notices, false).find(L"Mail") != std::wstring::npos, "multiple sources remain identifiable");
    std::swap(items[1], items[2]);
    ProjectTrayNotices(items, notices);
    Check(!items[0].alert && items[1].alert && items[2].alert && items[1].hoverText.find(L"Sender") != std::wstring::npos,
          "reordered icons retain the correct owner and preview");
    Check(ForgetTrayPreviews(notices), "preview opt-out erases transient text");
    Check(TrayNoticeFrom(blink, blink.pid, {}) && !TrayNoticeFrom(blink, 45, L"D:\\Other\\Mail.exe"),
          "match the registering process without accepting an unrelated copy with the same file name");
    notices.erase(std::remove_if(notices.begin(), notices.end(), [](const auto& n) {
        return TrayNoticeFrom(n, 45, L"C:\\Apps\\MAIL.exe");
    }), notices.end());
    Check(notices.size() == 1 && notices.front().source == chat.source,
          "an app's separate UI process clears just its own alert");
    ProjectTrayNotices(items, notices);
    Check(!items[2].alert && items[2].hoverText.empty() && items[1].alert &&
          items[1].hoverText.find(L"Sender") == std::wstring::npos, "acknowledge one app without clearing another");
    items.push_back({103, L"微信", {}, "fourth", 13, items[1].program});
    ProjectTrayNotices(items, notices);
    Check(!items[1].alert && !items[3].alert, "an ambiguous chat must not be attributed to the wrong account");
}

void TestInventory() {
    TestTrayNotices();
    native::Inventory list(4);
    for (int i = 0; i < 4; ++i) list[static_cast<std::size_t>(i)].id = {i};
    list[0].item.label = L"Duplicate";
    list[1].item.label = L"Duplicate";
    list[2].item.label = L"Status\nUpdated";
    list[3].item.label = L"Extra";
    native::Prepare(list, {});
    std::vector<TrayItem> items{{11, L"Duplicate", {}, "one"}, {12, L"Status\r\nOld", {}, "two"}};
    native::Merge(items, list);
    Check(items.size() == 4 && items[0].registration == 11 && items[1].registration == 12,
          "one registration consumes only one matching live node");
    Check(items.size() == 4 && items[2].orderKey != list[0].item.orderKey &&
          (items[3].registration & native::TokenFlag), "extra entries keep distinct identities");
    auto next = list;
    next[2].item.label = L"Status\nNew";
    next[3].id = {17};
    native::Prepare(next, list);
    Check(next[2].item.SameIdentity(list[2].item) && !next[3].item.SameIdentity(list[3].item),
          "refreshed tooltip keeps its token and recycled target gets a new token");
    std::vector<TrayItem> restored;
    for (const auto& entry : next) restored.push_back(entry.item);
    native::Merge(restored, next);
    Check(restored.size() == next.size(), "restored direct registrations suppress all duplicates");

    using lume::platform::windows::WidgetBitmap;
    auto pixels = std::make_shared<WidgetBitmap>();
    pixels->width = pixels->height = 1;
    pixels->pixels = {0xff3d7df0};
    native::Inventory labels(4);
    for (std::size_t i = 0; i < labels.size(); ++i) labels[i].id = {static_cast<int>(30 + i)};
    labels[0].item.label = L" \tAlpha ";
    labels[1].item.label = L"\u3000Beta\r\nnew state";
    labels[2].item.label = L"Extra";
    labels[3].item.label = L"Dynamic";
    labels[2].item.image = pixels;
    auto copy = std::make_shared<WidgetBitmap>(*pixels);
    Check(native::MatchArtwork(labels[3], pixels, L"app:variant1:1") &&
          native::MatchArtwork(labels[3], copy, L"app:variant2:1") &&
          labels[3].item.image && labels[3].source.empty(), "same pixels survive ambiguous installation keys");
    auto conflict = labels[3];
    auto other = std::make_shared<WidgetBitmap>(*pixels);
    other->pixels[0] = 0xff790000;
    for (const auto* stem : {L"qq", L"ntqq", L"wechat", L"weixin"}) {
        native::Inventory initial(1);
        initial.front().source = std::wstring(L"app:") + stem + L":1";
        initial.front().item.image = pixels;
        native::Prepare(initial, {});
        auto updated = initial;
        updated.front().item.image = other;
        native::Prepare(updated, initial);
        const auto& chat = updated.front().item;
        const bool qq = !wcscmp(stem, L"qq") || !wcscmp(stem, L"ntqq");
        Check(chat.program == std::wstring(stem) + L".exe" && (chat.registration & native::TokenFlag) &&
              chat.SameIdentity(initial.front().item) && chat.image == (qq ? pixels : other),
              "UIA chat stems route to default invocation and only QQ keeps stable artwork");
    }
    Check(!native::MatchArtwork(conflict, other, L"app:unrelated:1") && !conflict.item.image,
          "different pixels do not pick an arbitrary installation");
    native::Prepare(labels, {});
    std::vector<TrayItem> primary{{31, L"Alpha", pixels, "one"}, {32, L"Beta\nold state", pixels, "two"}};
    native::Merge(primary, labels);
    Check(primary.size() == 4 && primary[0].registration == 31 && primary[1].registration == 32 &&
          primary[2].label == L"Extra" && primary[3].image && labels[0].directToken == 31 &&
          labels[1].directToken == 32, "normalize outer whitespace and preserve the original action");
    auto cold = labels;
    for (auto& e : cold) { e.directToken = 0; e.directImage.reset(); }
    std::vector<TrayItem> fallback{{41, L"first.exe", pixels, "one"}, {42, L"second.exe", pixels, "two"}};
    native::Merge(fallback, cold);
    Check(fallback.size() == 4 && fallback[2].image && fallback[3].image,
          "unmatched native aliases do not add duplicate blank tiles beside path-only registrations");
    native::Inventory distinct(1);
    distinct[0].item.label = L"Another live icon";
    native::Prepare(distinct, {});
    std::vector<TrayItem> separate{{51, L"sender.exe", pixels, "unrelated"}};
    native::Merge(separate, distinct);
    Check(separate.size() == 2 && separate.back().SameIdentity(distinct[0].item),
          "unrelated live captions survive even while a path-only sender is unmatched");
    auto refreshed = cold;
    refreshed[3].item.label = L"Dynamic\nstatus changed";
    refreshed[3].item.image.reset();
    native::Prepare(refreshed, labels);
    std::vector<TrayItem> delayed{{31, L"A new tooltip", pixels, "one"}};
    native::Merge(delayed, refreshed);
    Check(delayed.size() == 4 && delayed[1].image && delayed[3].image &&
          refreshed[3].item.SameIdentity(labels[3].item), "same node retains pixels when a direct event or artwork is late");
    auto replaced = cold;
    replaced[0].id = {425};
    native::Prepare(replaced, labels);
    Check(!replaced[0].directImage && !replaced[0].directToken, "a new runtime ID never inherits a dead registration");
}

// Explicit read-only check on the user's desktop. No host, broadcast, calls
// to Invoke, icon updates, input or application names in the output.
int InspectExplorer() {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return 2;
    native::Inventory rows;
    const bool ok = native::Read(rows);
    CoUninitialize();
    if (!ok || rows.empty()) return 3;
    std::vector<bool> padded;
    for (const auto& row : rows) padded.push_back(native::TrimLabel(row.item.label) != row.item.label);
    native::Prepare(rows, {});
    std::size_t artwork = 0, pairs = 0, aliases = 0;
    std::cout << "Artwork slots (one-based)";
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].item.image) {
            ++artwork;
            std::cout << " " << i + 1;
        }
        if (rows.size() > 48 && i != 0) continue;
        for (std::size_t j = i + 1; j < rows.size(); ++j) {
            std::vector<TrayItem> direct;
            for (std::size_t k = 0; k < rows.size(); ++k) {
                if (k != i && k != j)
                    direct.push_back({k + 1, rows[k].item.label, {}, "direct" + std::to_string(k)});
            }
            auto snapshot = rows;
            native::Merge(direct, snapshot);
            Check(direct.size() == rows.size(), "every pair of missed notifications is restored");
            ++pairs;
            // Use the actual snapshot where possible and model senders that
            // provide a bitmap and executable but no matching tooltip.
            if (!rows[i].item.image || !rows[j].item.image) continue;
            auto mixed = rows;
            direct.clear();
            for (std::size_t k = 0; k < rows.size(); ++k) {
                if (k == i || k == j) continue;
                const auto caption = padded[k] && !rows[k].item.image ?
                    std::to_wstring(k) + L".exe" : rows[k].item.label;
                direct.push_back({k + 1, caption, rows[i].item.image, "direct" + std::to_string(k)});
            }
            native::Merge(direct, mixed);
            Check(direct.size() == rows.size() && direct[direct.size() - 2].SameIdentity(rows[i].item) &&
                  direct.back().SameIdentity(rows[j].item) && direct[direct.size() - 2].image && direct.back().image,
                  "padded aliases never displace the missing artwork or introduce blank tiles");
            ++aliases;
        }
    }
    std::cout << "\nExplorer live=" << rows.size() << " PNG=" << artwork << " missing-pairs=" << pairs
              << " artwork-pairs-with-aliases=" << aliases << "\n";
    return gFailures ? 1 : 0;
}

int RunChildScenario() {
    TestInventory();
    if (!OnPrivateDesktop()) {
        std::cerr << "FAIL: refusing to run tray host test outside an inactive private desktop\n";
        return 2;
    }
    Check(FindWindowW(L"Shell_TrayWnd", nullptr) == nullptr,
          "private desktop has no pre-existing Shell_TrayWnd");
    if (gFailures) return 1;

    const HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = TestWindowProc;
    wc.hInstance = instance;
    wc.lpszClassName = kTestWindowClass;
    Check(RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS,
          "register test message window class");

    WindowInbox targetInbox;
    WindowInbox appInbox;
    HWND targetHwnd = CreateWindowExW(0, kTestWindowClass, L"tray-target", WS_POPUP,
                                      0, 0, 1, 1, nullptr, nullptr, instance, &targetInbox);
    HWND appHwnd = CreateWindowExW(0, kTestWindowClass, L"tray-app", WS_POPUP,
                                   0, 0, 1, 1, nullptr, nullptr, instance, &appInbox);
    Check(targetHwnd != nullptr && appHwnd != nullptr, "create local target and simulated app windows");
    if (!targetHwnd || !appHwnd) {
        if (appHwnd) DestroyWindow(appHwnd);
        if (targetHwnd) DestroyWindow(targetHwnd);
        return 1;
    }

    const HICON iconA = LoadIconW(nullptr, IDI_APPLICATION);
    const HICON iconB = LoadIconW(nullptr, IDI_INFORMATION);
    Check(iconA != nullptr && iconB != nullptr, "load built-in system HICONs");

    TrayCatalog catalog;
    const bool started = catalog.Start(targetHwnd, kCatalogChangedMsg);
    Check(started, "TrayCatalog::Start succeeds on private desktop");
    Check(!FindWindowW(L"Shell_TrayWnd", nullptr), "host waits without a proxy before Explorer starts");
    ShellFixture shell;
    if (!started) {
        DestroyWindow(appHwnd);
        DestroyWindow(targetHwnd);
        return 1;
    }

    Check(shell.Start(), "host attaches only after shell, taskband and XAML are ready");
    if (gFailures) return 1;
    const auto beforeRecreate = FirstTrayProxy();
    SendMessageW(beforeRecreate, WM_COMMAND, 0x1234, 0);
    SendMessageW(beforeRecreate, 0x574, 0, 0);
    Check(PumpUntil(700, [&] {
        return GetPropW(shell.bar, L"Test.Command") && GetPropW(shell.bar, L"Test.Start");
    }), "menu commands and taskbar startup reach the attached shell asynchronously");
    shell.bar = reinterpret_cast<HWND>(SendMessageW(shell.bar, kRecreateTaskbar, 0, 0));
    Check(shell.bar && PumpUntil(1200, [&] { return !IsWindow(beforeRecreate) && !FirstTrayProxy(); }),
          "same-process taskbar destruction releases the proxy before the maintenance timer");
    Check(shell.bar && shell.Finish(), "a new taskbar in the same process waits for readiness");
    const auto oldProxy = FirstTrayProxy();
    shell.Stop();
    Check(PumpUntil(1200, [&] { return !IsWindow(oldProxy) && !FirstTrayProxy(); }),
          "shell exit destroys the proxy before the next maintenance interval");
    Check(shell.Start(), "host reattaches to a replacement shell without restarting the catalog");
    if (gFailures) return 1;

    wchar_t selfPathBuffer[32768]{};
    const DWORD selfPathLen =
        GetModuleFileNameW(nullptr, selfPathBuffer, static_cast<DWORD>(std::size(selfPathBuffer)));
    const std::wstring selfPath(selfPathBuffer, selfPathLen);
    Check(!selfPath.empty() && selfPathLen < std::size(selfPathBuffer), "resolve current test process path");
    auto hasProgram = [](const std::vector<std::wstring>& programs, const std::wstring& expected) {
        return std::any_of(programs.begin(), programs.end(), [&](const std::wstring& path) {
            return _wcsicmp(path.c_str(), expected.c_str()) == 0;
        });
    };
    Check(catalog.Programs().empty(), "Programs is empty before registering icons");

    // 1. NIM_ADD two icons and verify bitmap extraction, identity, notifications and ordering.
    NOTIFYICONDATAW nidAlpha = MakeNotifyIcon(appHwnd, 101u);
    nidAlpha.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nidAlpha.uCallbackMessage = kTrayCallbackMsg;
    nidAlpha.hIcon = iconA;
    wcscpy_s(nidAlpha.szTip, L"HaloDesk Alpha");
    Check(Shell_NotifyIconW(NIM_ADD, &nidAlpha) != FALSE, "Shell_NotifyIconW NIM_ADD alpha succeeds");

    NOTIFYICONDATAW nidBeta = MakeNotifyIcon(appHwnd, 102u);
    nidBeta.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nidBeta.uCallbackMessage = kTrayCallbackMsg;
    nidBeta.hIcon = iconB;
    wcscpy_s(nidBeta.szTip, L"HaloDesk Beta");
    Check(Shell_NotifyIconW(NIM_ADD, &nidBeta) != FALSE, "Shell_NotifyIconW NIM_ADD beta succeeds");

    std::vector<TrayItem> items;
    const bool addedVisible = PumpUntil(3000, [&] {
        items = catalog.Read({});
        return targetInbox.changeCount > 0 &&
               FindByLabel(items, L"HaloDesk Alpha") != nullptr &&
               FindByLabel(items, L"HaloDesk Beta") != nullptr;
    });
    Check(addedVisible, "added tray icons appear asynchronously with change notification");
    Check(targetInbox.programChangeCount == 1 && hasProgram(catalog.Programs(), selfPath),
          "adding two same-process icons emits one program-set notification and exposes path in Programs");

    TrayItem alpha{};
    TrayItem beta{};
    if (const auto* found = FindByLabel(items, L"HaloDesk Alpha")) alpha = *found;
    if (const auto* found = FindByLabel(items, L"HaloDesk Beta")) beta = *found;

    Check(!alpha.orderKey.empty() && !beta.orderKey.empty(), "tray items expose non-empty orderKey");
    Check(alpha.SameIdentity(alpha) && !alpha.SameIdentity(beta), "SameIdentity distinguishes icons");
    Check(alpha.image != nullptr && alpha.image->width > 0 && alpha.image->height > 0 &&
              alpha.image->pixels.size() ==
                  static_cast<std::size_t>(alpha.image->width) * alpha.image->height,
          "alpha icon carries valid WidgetBitmap pixels");

    const auto ordered = catalog.Read({beta.orderKey, alpha.orderKey});
    Check(ordered.size() >= 2 && ordered[0].SameIdentity(beta) && ordered[1].SameIdentity(alpha),
          "Read(order) respects requested orderKey sequence");

    // 2. NIM_MODIFY tooltip.
    const unsigned changesBeforeModify = targetInbox.changeCount;
    const unsigned programChangesBeforeModify = targetInbox.programChangeCount;
    NOTIFYICONDATAW modifyTip = MakeNotifyIcon(appHwnd, 101u);
    modifyTip.uFlags = NIF_TIP;
    wcscpy_s(modifyTip.szTip, L"HaloDesk Alpha Updated");
    Check(Shell_NotifyIconW(NIM_MODIFY, &modifyTip) != FALSE, "NIM_MODIFY tooltip succeeds");

    TrayItem updatedAlpha{};
    const bool tipUpdated = PumpUntil(3000, [&] {
        items = catalog.Read({});
        const auto* found = FindByIdentity(items, alpha);
        if (found && found->label == L"HaloDesk Alpha Updated") {
            updatedAlpha = *found;
            return true;
        }
        return false;
    });
    Check(tipUpdated && targetInbox.changeCount > changesBeforeModify,
          "tooltip modification updates label while preserving identity");
    Check(updatedAlpha.orderKey == alpha.orderKey, "tooltip modification keeps orderKey stable");
    NOTIFYICONDATAW swapIcon = MakeNotifyIcon(appHwnd, 101u);
    swapIcon.uFlags = NIF_ICON;
    swapIcon.hIcon = iconB;
    Check(Shell_NotifyIconW(NIM_MODIFY, &swapIcon) != FALSE, "NIM_MODIFY icon swap succeeds");
    swapIcon.hIcon = iconA;
    Check(Shell_NotifyIconW(NIM_MODIFY, &swapIcon) != FALSE, "NIM_MODIFY icon restore succeeds");
    Pump(40);
    Check(targetInbox.programChangeCount == programChangesBeforeModify,
          "tooltip and icon updates do not emit program-set notification");

    // 3. NIM_MODIFY hidden state (NIS_HIDDEN) then restore visibility.
    NOTIFYICONDATAW hideAlpha = MakeNotifyIcon(appHwnd, 101u);
    hideAlpha.uFlags = NIF_STATE;
    hideAlpha.dwState = NIS_HIDDEN;
    hideAlpha.dwStateMask = NIS_HIDDEN;
    Check(Shell_NotifyIconW(NIM_MODIFY, &hideAlpha) != FALSE, "NIM_MODIFY NIS_HIDDEN succeeds");

    const bool hiddenOk = PumpUntil(3000, [&] {
        items = catalog.Read({});
        return FindByIdentity(items, alpha) == nullptr && FindByIdentity(items, beta) != nullptr;
    });
    Check(hiddenOk, "NIS_HIDDEN removes icon from visible Read results");
    Check(hasProgram(catalog.Programs(), selfPath),
          "Programs retains process path while its icon is hidden");

    hideAlpha.dwState = 0;
    Check(Shell_NotifyIconW(NIM_MODIFY, &hideAlpha) != FALSE, "NIM_MODIFY unhide succeeds");
    const bool unhiddenOk = PumpUntil(3000, [&] {
        items = catalog.Read({});
        const auto* found = FindByIdentity(items, alpha);
        if (found) updatedAlpha = *found;
        return found != nullptr;
    });
    Check(unhiddenOk, "clearing NIS_HIDDEN restores icon visibility");
    Check(targetInbox.programChangeCount == programChangesBeforeModify,
          "hide and unhide do not emit program-set notification");

    // 4. NIM_SETVERSION 4 and Left / Right / Double / Middle click callbacks.
    NOTIFYICONDATAW setVer = MakeNotifyIcon(appHwnd, 101u);
    setVer.uVersion = NOTIFYICON_VERSION_4;
    Check(Shell_NotifyIconW(NIM_SETVERSION, &setVer) != FALSE, "NIM_SETVERSION 4 succeeds");
    Pump(40);
    items = catalog.Read({});
    if (const auto* found = FindByIdentity(items, alpha)) updatedAlpha = *found;

    const POINT leftPt{-320, 480};
    auto getIconRect = [](HWND owner, UINT id) {
        NOTIFYICONIDENTIFIER nii{};
        nii.cbSize = sizeof(nii);
        nii.hWnd = owner;
        nii.uID = id;
        RECT rc{};
        const HRESULT hr = Shell_NotifyIconGetRect(&nii, &rc);
        return std::pair<HRESULT, RECT>{hr, rc};
    };
    const RECT negAnchor{-320, -140, -284, -98};
    catalog.SetAnchor(updatedAlpha, negAnchor);
    {
        const auto [hr, rc] = getIconRect(appHwnd, 101u);
        Check(SUCCEEDED(hr) && EqualRect(&rc, &negAnchor),
              "SetAnchor makes Shell_NotifyIconGetRect return negative multi-monitor RECT");
        const auto [otherHr, otherRc] = getIconRect(appHwnd, 102u);
        (void)otherRc;
        Check(FAILED(otherHr), "Shell_NotifyIconGetRect does not answer unanchored icon");
    }
    // UIA-only item or empty rect clears stale anchor instead of poisoning direct registrations.
    TrayItem uiaOnly{};
    uiaOnly.registration = native::TokenFlag | 1;
    catalog.SetAnchor(uiaOnly, RECT{10, 20, 50, 60});
    Check(FAILED(getIconRect(appHwnd, 101u).first), "UIA-only SetAnchor clears direct anchor");
    catalog.SetAnchor(updatedAlpha, RECT{10, 20, 10, 60});
    Check(FAILED(getIconRect(appHwnd, 101u).first), "degenerate rect clears direct anchor");
    catalog.SetAnchor(updatedAlpha, RECT{100, 200, 148, 254});
    Check(SUCCEEDED(getIconRect(appHwnd, 101u).first), "valid DPI-scaled rect restores anchor");
    catalog.ClearAnchor();
    Check(FAILED(getIconRect(appHwnd, 101u).first), "ClearAnchor invalidates Shell_NotifyIconGetRect");
    // Hidden icon invalidates anchor immediately.
    catalog.SetAnchor(updatedAlpha, negAnchor);
    NOTIFYICONDATAW hideForAnchor = MakeNotifyIcon(appHwnd, 101u);
    hideForAnchor.uFlags = NIF_STATE;
    hideForAnchor.dwState = NIS_HIDDEN;
    hideForAnchor.dwStateMask = NIS_HIDDEN;
    Check(Shell_NotifyIconW(NIM_MODIFY, &hideForAnchor) != FALSE, "NIM_MODIFY hide for anchor check");
    Check(PumpUntil(1000, [&] { return FAILED(getIconRect(appHwnd, 101u).first); }),
          "NIS_HIDDEN invalidates active anchor");
    hideForAnchor.dwState = 0;
    Check(Shell_NotifyIconW(NIM_MODIFY, &hideForAnchor) != FALSE, "NIM_MODIFY unhide after anchor check");
    Check(PumpUntil(3000, [&] {
              items = catalog.Read({});
              const auto* found = FindByIdentity(items, alpha);
              if (found) updatedAlpha = *found;
              return found != nullptr;
          }),
          "unhide restores icon before hover and invoke checks");
    // Set anchor immediately before hover and invoke.
    catalog.SetAnchor(updatedAlpha, negAnchor);
    appInbox.callbacks.clear();
    Check(catalog.Hover(beta.registration, TrayHover::Move, leftPt) &&
          !catalog.Hover(beta.registration, TrayHover::Open, leftPt), "legacy icon receives mouse movement only");
    Check(catalog.Hover(updatedAlpha.registration, TrayHover::Move, leftPt) &&
          catalog.Hover(updatedAlpha.registration, TrayHover::Open, leftPt) &&
          catalog.Hover(updatedAlpha.registration, TrayHover::Close, leftPt), "v4 rich popup protocol");
    Check(PumpUntil(500, [&] { return appInbox.callbacks.size() == 4; }) &&
          appInbox.callbacks.front().wParam == 102 && appInbox.callbacks.front().lParam == WM_MOUSEMOVE &&
          HasV4Callback(appInbox.callbacks, 101u, WM_MOUSEMOVE, leftPt) &&
          HasV4Callback(appInbox.callbacks, 101u, NIN_POPUPOPEN, leftPt) &&
          HasV4Callback(appInbox.callbacks, 101u, NIN_POPUPCLOSE, {}), "legacy UID and signed v4 hover coordinates");
    auto plain = MakeNotifyIcon(appHwnd, 101u);
    plain.uFlags = NIF_TIP | NIF_SHOWTIP;
    wcscpy_s(plain.szTip, L"Plain");
    Check(Shell_NotifyIconW(NIM_MODIFY, &plain) &&
          !catalog.Hover(updatedAlpha.registration, TrayHover::Open, leftPt) &&
          !catalog.Hover(native::TokenFlag | 1, TrayHover::Move, leftPt), "standard tooltip and UIA-only fallbacks");
    appInbox.callbacks.clear();
    Check(catalog.Invoke(updatedAlpha, TrayClick::Left, leftPt), "Invoke Left succeeds");
    Check(PumpUntil(2000, [&] {
              return HasV4Callback(appInbox.callbacks, 101u, NIN_SELECT, leftPt) &&
                     HasV4Callback(appInbox.callbacks, 101u, WM_LBUTTONUP, leftPt);
          }),
          "version-4 Left click delivers expected callback with coordinates and icon id");

    const POINT rightPt{330, 490};
    appInbox.callbacks.clear();
    Check(catalog.Invoke(updatedAlpha, TrayClick::Right, rightPt), "Invoke Right succeeds");
    Check(PumpUntil(2000, [&] {
              return HasV4Callback(appInbox.callbacks, 101u, WM_CONTEXTMENU, rightPt) &&
                     HasV4Callback(appInbox.callbacks, 101u, WM_RBUTTONUP, rightPt);
          }),
          "version-4 Right click delivers context menu / right-up callback");

    const POINT doublePt{340, 500};
    appInbox.callbacks.clear();
    Check(catalog.Invoke(updatedAlpha, TrayClick::Double, doublePt), "Invoke Double succeeds");
    Check(PumpUntil(2000, [&] {
              return HasV4Callback(appInbox.callbacks, 101u, WM_LBUTTONDBLCLK, doublePt);
          }),
          "version-4 Double click delivers WM_LBUTTONDBLCLK callback");
    Check(appInbox.callbacks.size() == 3 && LOWORD(appInbox.callbacks.front().lParam) == WM_MOUSEMOVE &&
          LOWORD(appInbox.callbacks.back().lParam) == WM_LBUTTONUP,
          "an ordinary second click never replays the first down/up pair");

    // Keep the private test registration and simulate the chat owner metadata
    // that routes a single panel gesture through the standalone open ABI.
    auto chat = updatedAlpha;
    for (const auto* path : {L"QQ.exe", L"ntqq.exe", L"WeChat.exe", L"Weixin.exe"}) {
        chat.program = path;
        appInbox.callbacks.clear();
        appInbox.doubleClickAnchor = {};
        catalog.SetAnchor(chat, negAnchor);
        Check(catalog.Invoke(chat, TrayClick::Double, leftPt), "standalone chat open succeeds");
        catalog.ClearAnchor();
        Check(EqualRect(&appInbox.doubleClickAnchor, &negAnchor) && FAILED(getIconRect(appHwnd, 101u).first),
              "chat callback can query the live anchor before immediate cleanup");
        const UINT expected[]{WM_MOUSEMOVE, WM_LBUTTONDOWN, WM_LBUTTONUP, WM_LBUTTONDBLCLK, WM_LBUTTONUP};
        Check(appInbox.callbacks.size() == std::size(expected) &&
              std::equal(std::begin(expected), std::end(expected), appInbox.callbacks.begin(),
                  [&](UINT msg, const CallbackEvent& event) {
                      return LOWORD(event.lParam) == msg && HIWORD(event.lParam) == 101 &&
                          event.wParam == MAKEWPARAM(leftPt.x, leftPt.y);
                  }), "complete v4 double click without an extra selection or popup");
    }

    const POINT middlePt{350, 510};
    appInbox.callbacks.clear();
    Check(catalog.Invoke(updatedAlpha, TrayClick::Middle, middlePt), "Invoke Middle succeeds");
    Check(PumpUntil(2000, [&] {
              return HasV4Callback(appInbox.callbacks, 101u, WM_MBUTTONUP, middlePt);
          }),
          "version-4 Middle click delivers WM_MBUTTONUP callback");

    // 5. NIM_DELETE and stale TrayItem rejection.
    const unsigned programChangesBeforeDeleteFirst = targetInbox.programChangeCount;
    const TrayItem staleAlpha = updatedAlpha;
    catalog.SetAnchor(updatedAlpha, negAnchor);
    Check(SUCCEEDED(getIconRect(appHwnd, 101u).first), "anchor active before delete");
    NOTIFYICONDATAW delAlpha = MakeNotifyIcon(appHwnd, 101u);
    Check(Shell_NotifyIconW(NIM_DELETE, &delAlpha) != FALSE, "NIM_DELETE alpha succeeds");
    const bool deletedOk = PumpUntil(3000, [&] {
        items = catalog.Read({});
        return FindByIdentity(items, staleAlpha) == nullptr && FindByIdentity(items, beta) != nullptr;
    });
    Check(deletedOk, "deleted icon disappears from Read");
    Check(hasProgram(catalog.Programs(), selfPath) &&
              targetInbox.programChangeCount == programChangesBeforeDeleteFirst &&
              programChangesBeforeDeleteFirst == programChangesBeforeModify,
          "deleting first of two same-process icons preserves program without emitting program-set notification");
    Check(FAILED(getIconRect(appHwnd, 101u).first), "NIM_DELETE invalidates active anchor");

    appInbox.callbacks.clear();
    Check(qq_wake::hosts.Wake(GetCurrentProcessId(), leftPt) == qq_wake::Result::Missing,
          "non-QQ registrations cannot receive an island QQ wake");
    Check(qq_wake::hosts.WakeWeChat(GetCurrentProcessId(), leftPt) == qq_wake::Result::Missing,
          "non-WeChat registrations cannot receive an island WeChat wake");
    Check(!catalog.Invoke(staleAlpha, TrayClick::Left, POINT{360, 520}),
          "Invoke refuses deleted/stale TrayItem");
    Check(!catalog.Hover(staleAlpha.registration, TrayHover::Move, leftPt) &&
          !catalog.Hover(staleAlpha.registration, TrayHover::Close, leftPt), "no hover after registration deletion");
    Pump(60);
    Check(appInbox.callbacks.empty(), "stale TrayItem delivers no callback");

    // 6. Stop / Restart lifecycle and pre-stop stale item rejection.
    const TrayItem staleBeforeStop = beta;
    catalog.SetAnchor(beta, RECT{200, 300, 236, 336});
    Check(SUCCEEDED(getIconRect(appHwnd, 102u).first), "anchor active before Stop");
    catalog.Stop();
    Pump(50);
    Check(FindWindowW(L"Shell_TrayWnd", nullptr) == shell.bar, "Stop leaves only the simulated Explorer taskbar");
    Check(qq_wake::hosts.WakeWeChat(0, leftPt) == qq_wake::Result::Missing,
          "Stop revokes the WeChat callback");
    Check(catalog.Read({}).empty(), "Read returns empty after Stop");
    Check(qq_wake::hosts.Wake(0, leftPt) == qq_wake::Result::Missing,
          "Stop revokes the island wake before destroying its host");
    Check(catalog.Programs().empty(), "Programs returns empty after Stop");
    Check(FAILED(getIconRect(appHwnd, 102u).first), "Stop invalidates active anchor");

    appInbox.callbacks.clear();
    Check(!catalog.Invoke(staleBeforeStop, TrayClick::Left, POINT{100, 100}),
          "Invoke fails while TrayCatalog is stopped");
    Pump(50);
    Check(appInbox.callbacks.empty(), "stopped TrayCatalog delivers no callback");

    const unsigned programChangesBeforeRestart = targetInbox.programChangeCount;
    Check(catalog.Start(targetHwnd, kCatalogChangedMsg), "TrayCatalog restarts cleanly after Stop");
    Check(FirstTrayProxy() != nullptr, "Shell_TrayWnd is ready after restart");

    NOTIFYICONDATAW nidGamma = MakeNotifyIcon(appHwnd, 103u);
    nidGamma.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nidGamma.uCallbackMessage = kTrayCallbackMsg;
    nidGamma.hIcon = iconA;
    wcscpy_s(nidGamma.szTip, L"HaloDesk Restarted");
    Check(Shell_NotifyIconW(NIM_ADD, &nidGamma) != FALSE, "NIM_ADD after restart succeeds");

    NOTIFYICONDATAW verGamma = MakeNotifyIcon(appHwnd, 103u);
    verGamma.uVersion = NOTIFYICON_VERSION_4;
    Check(Shell_NotifyIconW(NIM_SETVERSION, &verGamma) != FALSE, "NIM_SETVERSION 4 after restart succeeds");

    TrayItem gamma{};
    const bool restartedVisible = PumpUntil(3000, [&] {
        items = catalog.Read({});
        const auto* found = FindByLabel(items, L"HaloDesk Restarted");
        if (found) gamma = *found;
        return found != nullptr;
    });
    Check(restartedVisible, "new icon added after restart appears in Read");

    appInbox.callbacks.clear();
    Check(!catalog.Invoke(staleBeforeStop, TrayClick::Left, POINT{120, 120}),
          "pre-stop TrayItem remains stale after restart");
    Pump(50);
    Check(appInbox.callbacks.empty(), "pre-stop stale TrayItem delivers no callback after restart");

    const POINT gammaPt{210, 260};
    Check(catalog.Invoke(gamma, TrayClick::Left, gammaPt), "Invoke works on post-restart TrayItem");
    Check(PumpUntil(2000, [&] {
              return HasV4Callback(appInbox.callbacks, 103u, NIN_SELECT, gammaPt) ||
                     HasV4Callback(appInbox.callbacks, 103u, WM_LBUTTONUP, gammaPt);
          }),
          "post-restart TrayItem delivers version-4 callback");

    // Same-process dual-icon lifecycle with an iconless registration:
    // removing the first icon keeps Programs populated; removing the last emits (0, 1).
    Check(targetInbox.programChangeCount == programChangesBeforeRestart + 1 &&
              hasProgram(catalog.Programs(), selfPath),
          "post-restart registration emits program-set notification and restores Programs");
    NOTIFYICONDATAW nidDelta = MakeNotifyIcon(appHwnd, 104u);
    nidDelta.uFlags = NIF_MESSAGE | NIF_TIP;
    nidDelta.uCallbackMessage = kTrayCallbackMsg;
    wcscpy_s(nidDelta.szTip, L"HaloDesk Iconless");
    Check(Shell_NotifyIconW(NIM_ADD, &nidDelta) != FALSE, "NIM_ADD iconless second icon succeeds");
    Pump(40);
    Check(hasProgram(catalog.Programs(), selfPath) &&
              targetInbox.programChangeCount == programChangesBeforeRestart + 1,
          "second same-process iconless registration keeps one program entry without duplicate notification");
    NOTIFYICONDATAW delGamma = MakeNotifyIcon(appHwnd, 103u);
    Check(Shell_NotifyIconW(NIM_DELETE, &delGamma) != FALSE, "NIM_DELETE first of post-restart pair succeeds");
    Check(PumpUntil(3000, [&] {
              items = catalog.Read({});
              return FindByIdentity(items, gamma) == nullptr;
          }),
          "deleted gamma disappears from Read");
    Check(hasProgram(catalog.Programs(), selfPath) &&
              targetInbox.programChangeCount == programChangesBeforeRestart + 1,
          "iconless remaining registration keeps program path without emitting program-set notification");
    NOTIFYICONDATAW delDelta = MakeNotifyIcon(appHwnd, 104u);
    Check(Shell_NotifyIconW(NIM_DELETE, &delDelta) != FALSE, "NIM_DELETE last icon succeeds");
    const bool lastRemoved = PumpUntil(3000, [&] {
        return targetInbox.programChangeCount > programChangesBeforeRestart + 1 &&
               !hasProgram(catalog.Programs(), selfPath);
    });
    Check(lastRemoved && targetInbox.programChangeCount == programChangesBeforeRestart + 2 &&
              catalog.Programs().empty(),
          "deleting last icon clears Programs and emits program-set notification");
    catalog.Stop();
    if (!gFailures) {
        const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        Check(SUCCEEDED(apartment), "panel apartment");
        if (SUCCEEDED(apartment)) {
            TestPanelOrder(nidAlpha, nidBeta, appInbox, alpha.orderKey, beta.orderKey);
            CoUninitialize();
        }
    }
    DestroyWindow(appHwnd);
    DestroyWindow(targetHwnd);

    if (gFailures) return 1;
    std::cout << "PASS dock tray host test on inactive private desktop\n";
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--shell-fixture") return RunShellFixture();
    if (argc == 2 && std::string_view(argv[1]) == "--preview-process") return RunPreviewProcess();
    if (argc == 2 && std::string_view(argv[1]) == "--inspect-explorer") return InspectExplorer();
    if (argc >= 2 && std::string_view(argv[1]) == "--isolated-child") {
        return RunChildScenario();
    }
    return RunIsolatedChild();
}
