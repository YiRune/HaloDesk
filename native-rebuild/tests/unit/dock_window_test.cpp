// Dock and launchpad windows with stand-in data: layout, hit testing, desktop
// level, magnification, drag reordering, paging, search filtering, open/close
// animation and ports. No program is started.
#include "platform/windows/dock/dock_window.h"
#include "platform/windows/dock/dock_spring.h"
#include "platform/windows/dock/dock_window_feedback.h"
#include "support/persistent_window.h"
#include "support/dock_layout.h"
#include "platform/windows/dock/launchpad_window.h"
#include "platform/windows/widget_ui/desktop_level.h"
#include "platform/windows/dock/dock_foreground.h"
#include "platform/windows/dock/dock_sources.h"
#include "platform/windows/organizer/organizer_drop_target.h"
#include "platform/windows/organizer/organizer_text.h"
#include "platform/windows/organizer/shell_drag.h"
#include "platform/windows/lume_window_ids.h"
#include <algorithm>
#include <objbase.h>
#include <windowsx.h>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <shellscalingapi.h>
#include <shlobj.h>
#include <string>
#include <string_view>
#include <tuple>
#include <wrl/client.h>

using namespace lume::platform::windows;
using lume::dock::Item;
using lume::dock::Kind;
namespace {
int failures = 0;
bool isolated = false;
HWND FixtureWindow(const wchar_t* className) {
    struct Search { const wchar_t* name; HWND found; } search{className, nullptr};
    EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM parameter) -> BOOL {
        auto& search = *reinterpret_cast<Search*>(parameter);
        wchar_t name[128]{};
        GetClassNameW(window, name, 128);
        if (wcscmp(name, search.name) != 0) return TRUE;
        search.found = window;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&search));
    return search.found;
}
void Check(bool ok, const char* text) { if (!ok) { std::cerr << "FAIL: " << text << '\n'; ++failures; } }
void DockForegroundOwnership() {
    using dock_sources::OwnsDockForeground;
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    const auto make = [&](DWORD ex, const wchar_t* title, DWORD style, HWND parent) {
        return CreateWindowExW(ex, L"STATIC", title, style, 0, 0, 120, 80, parent, nullptr, instance, nullptr);
    };
    const HWND target = make(0, L"Target", WS_OVERLAPPEDWINDOW | WS_VISIBLE, nullptr);
    const HWND child = make(0, L"Child", WS_CHILD | WS_VISIBLE, target);
    const HWND grandChild = make(0, L"GrandChild", WS_CHILD | WS_VISIBLE, child);
    const HWND popup = make(WS_EX_TOOLWINDOW, L"Popup", WS_POPUP | WS_VISIBLE, target);
    const HWND nestedPopup = make(WS_EX_TOOLWINDOW, L"NestedPopup", WS_POPUP | WS_VISIBLE, popup);
    const HWND popupChild = make(0, L"PopupChild", WS_CHILD | WS_VISIBLE, popup);
    const HWND otherMain = make(0, L"OtherMain", WS_OVERLAPPEDWINDOW | WS_VISIBLE, nullptr);
    const HWND appWindow = make(WS_EX_APPWINDOW, L"OwnedAppWindow", WS_POPUP | WS_VISIBLE, target);
    const HWND appWindowChild = make(0, L"AppWindowChild", WS_CHILD | WS_VISIBLE, appWindow);
    const HWND appWindowPopup = make(WS_EX_TOOLWINDOW, L"AppWindowPopup", WS_POPUP | WS_VISIBLE, appWindow);
    Check(target && child && grandChild && popup && nestedPopup && popupChild &&
          otherMain && appWindow && appWindowChild && appWindowPopup,
          "create synthetic foreground ownership windows");
    if (target && child && grandChild && popup && nestedPopup && popupChild &&
        otherMain && appWindow && appWindowChild && appWindowPopup) {
        Check(!OwnsDockForeground(nullptr, target) && !OwnsDockForeground(target, nullptr) &&
              !OwnsDockForeground(nullptr, nullptr), "null handles do not own foreground");
        Check(OwnsDockForeground(target, target), "visible non-minimized target owns itself");
        Check(OwnsDockForeground(target, child) && OwnsDockForeground(target, grandChild),
              "child and grandchild windows belong to target");
        Check(OwnsDockForeground(target, popup) && OwnsDockForeground(target, nestedPopup) &&
              OwnsDockForeground(target, popupChild),
              "owned popups and their children belong to target");
        Check(!OwnsDockForeground(target, otherMain),
              "independent same-PID main window does not belong to target");
        Check(!OwnsDockForeground(target, appWindow) &&
              !OwnsDockForeground(target, appWindowChild) &&
              !OwnsDockForeground(target, appWindowPopup),
              "WS_EX_APPWINDOW owned window and its descendants stay independent");
        ShowWindow(target, SW_MINIMIZE);
        Check(!OwnsDockForeground(target, target) && !OwnsDockForeground(target, popup),
              "minimized target does not own foreground");
        ShowWindow(target, SW_HIDE);
        Check(!OwnsDockForeground(target, target) && !OwnsDockForeground(target, child),
              "hidden target does not own foreground");
    }
    for (HWND w : {appWindowPopup, appWindowChild, appWindow, otherMain, popupChild, nestedPopup, popup, grandChild, child, target}) {
        if (w) DestroyWindow(w);
    }
}
void SmoothMotion() {
    using namespace lume::smooth;
    dock_motion::Carrier local, distant;
    local.Snap(false);
    distant.Snap(false);
    const float first = local.Carry(1., true, -12.f, 0.f, 0.f, 600.f);
    const float last = distant.Carry(1., true, 80.f, 600.f, 0.f, 600.f);
    Check(first == 0.f && std::abs(last - .075f) < .0001f, "motion starts at the pointer");
    local.Sample(1.04);
    distant.Sample(1.04);
    Check(local.opacity > .5f && local.y < distant.y && distant.opacity == 0.f && distant.y == 76.f,
          "the far island holds its hidden transform through its delay");
    Check(!local.Sample(2.) && !distant.Sample(2.) && local.scale == 1.f && distant.opacity == 1.f,
          "arrival settles to exact rest without idle frames");
    Check(local.Carry(2., false, -12.f, 0.f, 0.f, 600.f) > 0.f &&
          distant.Carry(2., false, 80.f, 600.f, 0.f, 600.f) == 0.f, "the furthest island retreats first");
    distant.Sample(2.05);
    const auto before = distant.down.At(2.05);
    const float opacity = distant.opacity;
    distant.Carry(2.05, true, 80.f, 600.f, 0.f, 600.f);
    const auto after = distant.down.At(2.05);
    Check(before.value == after.value && before.velocity == after.velocity && distant.opacity == opacity,
          "reversing a retreat preserves position, opacity and velocity");
    Check(!distant.Sample(3.) && distant.y == 0.f, "reversed wave stops");
    for (const int hz : {60, 120, 240}) for (float distance : {0.f, 300.f, 600.f}) {
        dock_motion::Carrier arriving, retiring;
        arriving.Snap(false);
        arriving.Carry(4., true, 0.f, distance, distance, distance);
        retiring.Snap(true);
        retiring.Carry(4., false, 0.f, distance, distance, distance);
        int arrivalHalf = 0, retreatHalf = 0;
        float opacityBefore = 1.f, previousY = 0.f;
        for (int frame = 1; frame <= hz / 4; ++frame) {
            const double elapsed = static_cast<double>(frame) / hz;
            arriving.Sample(4. + elapsed);
            const bool moving = retiring.Sample(4. + elapsed);
            if (!arrivalHalf && arriving.y <= 38.f) arrivalHalf = frame;
            if (!retreatHalf && retiring.y >= 38.f) retreatHalf = frame;
            Check(retiring.opacity <= opacityBefore && retiring.y >= previousY, "Dock retreat never rebounds");
            if (frame == hz / 20)
                Check(moving && retiring.opacity > .6f && retiring.y > 0.f,
                      "Dock remains visible through the first 50 ms of travel");
            if (elapsed >= Popover)
                Check(!moving && retiring.opacity == 0.f, "Dock retreat ends within the original popover time");
            else
                Check(moving && retiring.opacity > 0.f, "Dock keeps fading until the final frame");
            previousY = retiring.y;
            opacityBefore = retiring.opacity;
        }
        Check(arrivalHalf && retreatHalf && std::abs(arrivalHalf - retreatHalf) <= hz / 60,
              "arrival and retreat reach half travel within one 60 Hz frame of each other");
    }
    DockSpring press{1.f, 0.f};
    for (int n = 0; n < 96; ++n) press.Step(PressScale, 1.f / 240.f, Feedback, .0005f, false);
    Check(press.value == PressScale && press.velocity == 0.f, "critical press reaches .955 at 240 Hz");
    bool bounced = false;
    for (int n = 0; n < 240; ++n) {
        press.Step(1.f, 1.f / 240.f, Bounce, .0005f, false);
        bounced |= press.value > 1.f;
    }
    Check(bounced && press.value == 1.f && press.velocity == 0.f, "release overshoots then stops");
    Check(!press.Step(0.f, .01f, Sink, .0005f, true) && press.value == 0.f, "reduced motion snaps");
}
void Pump(DWORD milliseconds = 0) {
    const auto end = GetTickCount64() + milliseconds;
    // Private gestures use synchronous SendMessageW. Only service the
    // fixture's posts, timers, paint and sent messages, excluding device input.
    constexpr UINT fixtureMessages = (QS_POSTMESSAGE | QS_TIMER | QS_PAINT | QS_SENDMESSAGE) << 16;
    const UINT flags = PM_REMOVE | (isolated ? fixtureMessages : 0u);
    do {
        MSG m{};
        // Synthetic pointer input: drop the leave notice the real cursor triggers.
        // On a private desktop the queue-status mask can suppress generation
        // of low-priority WM_TIMER. Request timers explicitly, never QS_INPUT.
        while (PeekMessageW(&m, nullptr, 0, 0, flags) ||
               (isolated && PeekMessageW(&m, nullptr, WM_TIMER, WM_TIMER, PM_REMOVE))) {
            if (m.message == WM_MOUSELEAVE) continue;
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        if (milliseconds) Sleep(5);
    } while (GetTickCount64() < end);
}

struct PrimaryDisplay {
    HMONITOR handle = nullptr;
    MONITORINFOEXW info{};
    UINT dpiX = 0, dpiY = 0;
    bool valid = false;
};
PrimaryDisplay ReadPrimaryDisplay() {
    PrimaryDisplay display;
    display.handle = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    auto& info = display.info;
    info.cbSize = sizeof(info);
    display.valid = display.handle && GetMonitorInfoW(display.handle, &info) &&
        (info.dwFlags & MONITORINFOF_PRIMARY) != 0 && info.szDevice[0] != L'\0' &&
        !IsRectEmpty(&info.rcMonitor) && !IsRectEmpty(&info.rcWork) &&
        SUCCEEDED(GetDpiForMonitor(display.handle, MDT_EFFECTIVE_DPI, &display.dpiX, &display.dpiY)) &&
        display.dpiX != 0 && display.dpiY != 0;
    return display;
}
bool SameDisplay(const PrimaryDisplay& a, const PrimaryDisplay& b) {
    return a.handle == b.handle && wcscmp(a.info.szDevice, b.info.szDevice) == 0 &&
           EqualRect(&a.info.rcMonitor, &b.info.rcMonitor) && EqualRect(&a.info.rcWork, &b.info.rcWork) &&
           a.dpiX == b.dpiX && a.dpiY == b.dpiY;
}
std::ostream& operator<<(std::ostream& out, const RECT& r) {
    return out << '[' << r.left << ',' << r.top << ',' << r.right << ',' << r.bottom << ']';
}
std::ostream& operator<<(std::ostream& out, const PrimaryDisplay& display) {
    return out << (display.valid ? "" : "INVALID ") << display.handle << ' ' << OrganizerUtf8(display.info.szDevice)
               << " bounds=" << display.info.rcMonitor << " work=" << display.info.rcWork
               << " dpi=" << display.dpiX << 'x' << display.dpiY;
}

// Show reads the primary work area afresh. Display and work-area messages can
// reposition the Dock again during Pump, long after the initial layout check.
void CheckDockEdge(DockWindow& dock, const std::vector<Item>& items, const DockAppearance& look) {
    using lume::dock::Edge;
    const auto edge = look.edge;
    const auto insetOf = [edge](const RECT& bar, const RECT& work) {
        if (edge == Edge::Left) return bar.left - work.left;
        if (edge == Edge::Right) return work.right - bar.right;
        if (edge == Edge::Top) return bar.top - work.top;
        return work.bottom - bar.bottom;
    };
    constexpr int maxAttempts = 3;
    for (int attempt = 1; attempt <= maxAttempts; ++attempt) {
        const auto before = ReadPrimaryDisplay();
        const bool shown = dock.Show(items, look);
        const auto immediate = dock.ScreenBounds();
        const auto after = ReadPrimaryDisplay();
        Pump(120);
        const auto bar = dock.ScreenBounds();
        const auto pumped = ReadPrimaryDisplay();
        const bool sampled = before.valid && after.valid && pumped.valid;
        const bool stable = sampled && SameDisplay(before, after) && SameDisplay(after, pumped);
        const auto& work = pumped.info.rcWork;
        const auto initialInset = insetOf(immediate, after.info.rcWork);
        const auto inset = insetOf(bar, work);
        // The 100 DIP cross-axis span includes display fit and any shrink-to-fit.
        // Only the along-axis length animates. Pixel endpoints round separately.
        const auto thickness = lume::dock::Vertical(edge) ? bar.right - bar.left : bar.bottom - bar.top;
        const int expected = MulDiv(static_cast<int>(DockWindow::BottomMargin), static_cast<int>(thickness),
                                    static_cast<int>(DockWindow::BarHeight));
        const bool contained = !IsRectEmpty(&bar) && bar.left >= work.left && bar.top >= work.top &&
                               bar.right <= work.right && bar.bottom <= work.bottom;
        const bool placed = contained && inset >= 0 && inset < 50 && inset == initialInset &&
                            std::abs(inset - expected) <= 1;
        if (shown && stable && placed) return;

        std::cerr << "Dock edge=" << lume::dock::EdgeName(edge) << " attempt=" << attempt
                  << " shown=" << shown << " windowDpi=" << GetDpiForWindow(dock.Handle())
                  << "\n  before " << before << "\n  shown  " << after << " bar=" << immediate
                  << " inset=" << initialInset << "\n  pumped " << pumped << " bar=" << bar
                  << " inset=" << inset << " expected=" << expected << '\n';
        // A bad Show, unreadable display or stable placement failure is final.
        if (shown && sampled && !stable && attempt < maxAttempts) continue;
        if (!shown) Check(false, "render the Dock at each edge");
        else if (!sampled) Check(false, "read the primary display for Dock edge placement");
        else if (!stable) Check(false, "primary display remains stable during Dock edge placement");
        else Check(false, "dock bar is contained and close to its chosen work-area edge");
        return;
    }
}

float Scale(HWND window) { return static_cast<float>(GetDpiForWindow(window)) / 96; }
LPARAM At(HWND window, float x, float y) {
    const float scale = Scale(window);
    return MAKELPARAM(static_cast<int>(std::lround(x * scale)), static_cast<int>(std::lround(y * scale)));
}
// A point in the Dock's icon layer, from coordinates relative to the bar at rest.
// While hovering, the point under the pointer stays on the same icon.
RECT restBar{};
LPARAM DockAt(const DockWindow& dock, float x, float y) {
    RECT layer{};
    GetWindowRect(dock.Handle(), &layer);
    const RECT& bar = restBar;
    const float scale = lume::test::DockLayoutDpi(dock.Handle()) / 96.f;
    return MAKELPARAM(static_cast<int>(std::lround(bar.left - layer.left + x * scale)),
                      static_cast<int>(std::lround(bar.top - layer.top + y * scale)));
}
LPARAM IconAt(const DockWindow& dock, std::size_t index, int dx = 0) {
    RECT icon = dock.IconBounds(index), layer{};
    GetWindowRect(dock.Handle(), &layer);
    return MAKELPARAM((icon.left + icon.right) / 2 - layer.left + dx, (icon.top + icon.bottom) / 2 - layer.top);
}
// Drags items[index] horizontally by `pixels` in small steps.
void DragBy(const DockWindow& dock, std::size_t index, int pixels) {
    SendMessageW(dock.Handle(), WM_MOUSEMOVE, 0, IconAt(dock, index));
    Pump(400);
    const LPARAM start = IconAt(dock, index);
    SendMessageW(dock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, start);
    const int step = pixels > 0 ? 8 : -8;
    for (int moved = 0; std::abs(moved) < std::abs(pixels); moved += step) {
        SendMessageW(dock.Handle(), WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(GET_X_LPARAM(start) + moved, GET_Y_LPARAM(start)));
        Pump(16);
    }
    SendMessageW(dock.Handle(), WM_LBUTTONUP, 0, MAKELPARAM(GET_X_LPARAM(start) + pixels, GET_Y_LPARAM(start)));
}
LPARAM BeginDragBy(const DockWindow& dock, std::size_t index, int pixels) {
    SendMessageW(dock.Handle(), WM_MOUSEMOVE, 0, IconAt(dock, index));
    Pump(400);
    const LPARAM start = IconAt(dock, index);
    SendMessageW(dock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, start);
    const int step = pixels > 0 ? 8 : -8;
    for (int moved = 0; std::abs(moved) < std::abs(pixels); moved += step) {
        SendMessageW(dock.Handle(), WM_MOUSEMOVE, MK_LBUTTON,
                     MAKELPARAM(GET_X_LPARAM(start) + moved, GET_Y_LPARAM(start)));
        Pump(16);
    }
    SendMessageW(dock.Handle(), WM_MOUSEMOVE, MK_LBUTTON,
                 MAKELPARAM(GET_X_LPARAM(start) + pixels, GET_Y_LPARAM(start)));
    Pump(120);
    return MAKELPARAM(GET_X_LPARAM(start) + pixels, GET_Y_LPARAM(start));
}
int OrganizerDragScenario() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Check(SUCCEEDED(OleInitialize(nullptr)), "initialize organizer drag fixture OLE");
    unsigned pins = 0, opensWithFiles = 0, discarded = 0;
    std::vector<std::string> imported;
    DockWindowPorts ports;
    ports.drop = [&](const std::vector<std::string>& paths, std::size_t) {
        imported = paths; ++pins; return true;
    };
    ports.acceptsDrop = [](const Item&) { return false; };
    ports.openWithFiles = [&](const std::vector<std::string>&, const Item&) {
        ++opensWithFiles; return true;
    };
    ports.discard = [&](const Item&) { ++discarded; };
    DockWindow dock(GetModuleHandleW(nullptr), std::move(ports));
    DockAppearance look; look.transparent = true;
    Check(dock.Show({{Kind::Pinned, "C:\\LumeDragFixture\\existing.exe", "Existing"}}, look),
          "create isolated production Dock for organizer dragging");
    Pump(300);
    const auto icon = dock.IconBounds(0);
    const POINT point{(icon.left + icon.right) / 2, (icon.top + icon.bottom) / 2};
    SetWindowPos(dock.Handle(), HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    Pump();
    Check(GetAncestor(WindowFromPoint(point), GA_ROOT) == dock.Handle(),
          "drag probe point is over this fixture's actual icon HWND");
    Check(GetPropW(dock.Handle(), lume::window_ids::FileDropProp) != nullptr,
          "registered Dock advertises file drops to the organizer");
    Check(OverProgram(point), "organizer recognizes the Dock as a real external drop target");
    Check(!OverDesktop(point) && !OverOrganizer(point),
          "Dock drop is neither a desktop release nor a logical organizer move");
    const std::vector<std::string> source{"C:\\LumeDragFixture\\new.exe"};
    Check(dock.DropPathsAt(source, point) && pins == 1 && imported == source && opensWithFiles == 0,
          "dropping over an ordinary program pins the source instead of opening it as a file");
    WNDCLASSW type{}; type.hInstance = GetModuleHandleW(nullptr);
    type.lpfnWndProc = DefWindowProcW; type.lpszClassName = L"LumeOrganizerDragOrdinaryFixture";
    Check(RegisterClassW(&type) != 0, "register ordinary fixture window");
    HWND ordinary = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        type.lpszClassName, L"", WS_POPUP | WS_VISIBLE, 80, 80, 80, 80,
        nullptr, nullptr, type.hInstance, nullptr);
    Check(ordinary != nullptr, "create ordinary fixture window");
    Pump();
    Check(!OverProgram({120, 120}) && !OverOrganizer({120, 120}),
          "ordinary same-process surfaces remain excluded from organizer file drops");
    SetPropW(ordinary, lume::window_ids::DesktopShelfProp, reinterpret_cast<HANDLE>(1));
    OrganizerDropTarget shelf;
    POINT importedAt{};
    std::vector<std::string> shelfPaths;
    Check(shelf.Attach(ordinary, {}, [&](const std::vector<std::string>& paths, POINT at) {
        shelfPaths = paths;
        importedAt = at;
        return true;
    }), "attach the Organizer receiver to the fixture shelf");
    const auto start = IconAt(dock, 0);
    POINT end{120, 120};
    ScreenToClient(dock.Handle(), &end);
    const auto release = MAKELPARAM(end.x, end.y);
    SendMessageW(dock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, start);
    SendMessageW(dock.Handle(), WM_MOUSEMOVE, MK_LBUTTON, release);
    SendMessageW(dock.Handle(), WM_LBUTTONUP, 0, release);
    Check(shelfPaths == std::vector<std::string>{"C:\\LumeDragFixture\\existing.exe"} &&
          importedAt.x == 40 && importedAt.y == 40 && discarded == 0 && pins == 1,
          "dragging from the Dock adds its source to the Organizer at the release point without unpinning");
    shelf.Detach();
    Check(!OrganizerDropTarget::ShelfAt({120, 120}), "detached shelf no longer receives direct drops");
    DestroyWindow(ordinary);
    dock.Stop();
    OleUninitialize();
    if (failures) return 1;
    std::cout << "organizer to Dock target and ordinary-icon pin route passed\n";
    return 0;
}
constexpr wchar_t PrivateDesktopPrefix[] = L"LumeDockWindow-";
bool OnPrivateDesktop() {
    // Validate the actual thread desktop before OLE, the window fixtures or any
    // input path. An inherited desktop handle can override STARTUPINFO.lpDesktop.
    STARTUPINFOW startup{};
    GetStartupInfoW(&startup);
    const auto desktop = GetThreadDesktop(GetCurrentThreadId());
    wchar_t name[256]{};
    BOOL input = TRUE;
    DWORD bytes = 0;
    return desktop && startup.lpDesktop &&
        GetUserObjectInformationW(desktop, UOI_NAME, name, sizeof(name), &bytes) &&
        std::wstring_view(name).find(PrivateDesktopPrefix) == 0 &&
        std::wstring(L"WinSta0\\") + name == startup.lpDesktop &&
        GetUserObjectInformationW(desktop, UOI_IO, &input, sizeof(input), &bytes) && !input;
}
int RunIsolated(std::string_view scenario) {
    wchar_t executable[32768]{};
    const DWORD length = GetModuleFileNameW(nullptr, executable, 32768);
    Check(length > 0 && length < 32768, "find Dock fixture executable");
    if (failures) return 1;
    const auto name = PrivateDesktopPrefix + std::to_wstring(GetCurrentProcessId()) + L"-" +
                      std::to_wstring(GetTickCount64());
    constexpr DWORD access = DESKTOP_CREATEWINDOW | DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS | DESKTOP_ENUMERATE;
    HDESK desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, access, nullptr);
    Check(desktop != nullptr, "create private Dock test desktop");
    if (!desktop) return 1;
    std::wstring command = std::wstring(L"\"") + executable + L"\" --isolated-child";
    if (!scenario.empty()) {
        command += L' ';
        command.append(scenario.begin(), scenario.end());
    }
    std::wstring location = std::wstring(L"WinSta0\\") + name;
    STARTUPINFOW startup{}; startup.cb = sizeof(startup); startup.lpDesktop = location.data();
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION child{};
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    const bool bounded = job && SetInformationJobObject(job, JobObjectExtendedLimitInformation,
                                                       &limits, sizeof(limits));
    Check(bounded, "bound the private Dock fixture process");
    const bool started = bounded && CreateProcessW(executable, command.data(), nullptr, nullptr, TRUE,
        CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, nullptr, &startup, &child);
    Check(started, "start Dock scenario on its private desktop");
    DWORD code = 1;
    if (started) {
        const bool assigned = AssignProcessToJobObject(job, child.hProcess) != FALSE;
        Check(assigned, "assign Dock fixture lifetime");
        if (!assigned) {
            TerminateProcess(child.hProcess, 1);  // still suspended and outside the job
        } else if (ResumeThread(child.hThread) == static_cast<DWORD>(-1)) {
            Check(false, "resume private Dock fixture");
        } else {
            const DWORD timeout = scenario.empty() ? 90000 : 15000;
            const bool finished = WaitForSingleObject(child.hProcess, timeout) == WAIT_OBJECT_0;
            Check(finished, "private Dock fixture completes in time");
            if (finished) Check(GetExitCodeProcess(child.hProcess, &code) != FALSE, "read private Dock test result");
        }
        CloseHandle(child.hThread); CloseHandle(child.hProcess);
    }
    if (job) CloseHandle(job);
    CloseDesktop(desktop);
    return failures ? 1 : static_cast<int>(code);
}
bool MoveOnPrivatePanel(HWND panel, POINT screen) {
    // Only address a window owned by this fixture. Hit testing uses screen
    // coordinates, whereas WM_MOUSEMOVE is relative to the panel client.
    if (!panel || GetWindowThreadProcessId(panel, nullptr) != GetCurrentThreadId() ||
        WindowFromPoint(screen) != panel ||
        SendMessageW(panel, WM_NCHITTEST, 0, MAKELPARAM(screen.x, screen.y)) != HTCLIENT ||
        !ScreenToClient(panel, &screen)) return false;
    SendMessageW(panel, WM_MOUSEMOVE, 0, MAKELPARAM(screen.x, screen.y));
    return true;
}
void SystemItemDrops() {
    const std::string binPath = "C:/Lume/bin.lnk";
    const std::vector<Item> binItems{{Kind::Launchpad, {}, "Launchpad", false}, {Kind::Lume, {}, "Lume", true, 0},
                                     {Kind::Pinned, "C:/Apps/a.exe", "A", false, 0}, {Kind::Pinned, binPath, "Bin", false, 1}};
    std::vector<std::string> opened,pinned;std::string discarded;std::size_t placed=99;
    DockWindowPorts binPorts;
    binPorts.place=[&](std::size_t i,std::size_t,std::size_t){placed=i;};
    binPorts.drop=[&](const std::vector<std::string>& paths,std::size_t){pinned=paths;return true;};
    binPorts.acceptsDrop=[&](const Item& item){return item.path==binPath;};
    bool accept = true;
    binPorts.openWithFiles=[&](const std::vector<std::string>& paths,const Item&){opened=paths;return accept;};
    binPorts.acceptsDiscard=binPorts.acceptsDrop;
    binPorts.discard=[&](const Item& item){discarded=item.path;};
    DockWindow bin(GetModuleHandleW(nullptr), binPorts);
    Check(bin.Show(binItems, false), "recycle bin dock shows");Pump(600);
    RECT icon = bin.IconBounds(3);
    const POINT binCentre{(icon.left + icon.right) / 2, (icon.top + icon.bottom) / 2};
    const auto highlighted = [&] {
        const auto& pixels = bin.IconLayerBitmap().pixels;
        return std::any_of(pixels.begin(), pixels.end(), [](std::uint32_t pixel) {
            return (pixel >> 24) > 150 && (pixel & 0xff) > ((pixel >> 16) & 0xff) + 45;
        });
    };
    Check(bin.DragHover(binCentre) && bin.DragSlot() == DockWindow::None && bin.CollectionTarget() == binPath,
          "a file over the bin highlights it instead of opening a gap");
    Check(bin.Paint() && highlighted(), "the icon layer draws the drop affordance");
    bin.DragLeave();
    Check(bin.Paint() && !highlighted(), "drag leave clears the drop affordance");
    Check(bin.DropPathsAt({"C:/tmp/one.txt"}, binCentre) && opened.size() == 1, "hand off a file to a pinned app");
    Check(bin.DropPathsAt({"C:/tmp/x.txt", "C:/tmp/y.txt"}, binCentre) && opened.size() == 2,
          "a second drop does not wait for a recycle completion");
    accept = false;
    Check(!bin.DropPathsAt({"C:/tmp/failed.txt"}, binCentre), "application rejection is propagated");
    Check(bin.Paint() && !highlighted(), "a failed operation clears the drop affordance");
    accept = true;
    Check(bin.DropPathsAt({"C:/tmp/x.txt"}, binCentre), "a later drop can still open after rejection");
    Check(bin.Paint() && !highlighted(), "opening files never draws recycle feedback");
    // Exercise the registered OLE targets using Explorer's data object
    // with a native This PC item, rather than a synthetic file path.
    Microsoft::WRL::ComPtr<IDataObject> data;
    PIDLIST_ABSOLUTE desktop=nullptr,computer=nullptr;
    const bool resolved=SUCCEEDED(SHGetSpecialFolderLocation(nullptr,CSIDL_DESKTOP,&desktop))&&desktop&&
        SUCCEEDED(SHGetKnownFolderIDList(FOLDERID_ComputerFolder,0,nullptr,&computer))&&computer;
    if(resolved) {
        PCUITEMID_CHILD children[]{reinterpret_cast<PCUITEMID_CHILD>(computer)};
        Check(SUCCEEDED(SHCreateDataObject(desktop,1,children,nullptr,IID_PPV_ARGS(&data))),"create native This PC drag payload");
    }
    CoTaskMemFree(computer);CoTaskMemFree(desktop);
    Check(data!=nullptr,"resolve native This PC drag payload");
    const auto enterAndDrop=[&](HWND destination,POINT point,auto&& checkEnter){
        Microsoft::WRL::ComPtr<IDropTarget> target(reinterpret_cast<IDropTarget*>(GetPropW(destination,L"OleDropTargetInterface")));
        Check(target!=nullptr,"drop goes through the window's registered OLE target");
        if(!target||!data)return false;
        DWORD effect=DROPEFFECT_LINK;
        const POINTL screen{point.x,point.y};
        const bool accepted=SUCCEEDED(target->DragEnter(data.Get(),0,screen,&effect))&&effect==DROPEFFECT_LINK;
        Check(accepted,"Windows system location is accepted for direct drag");
        if(!accepted){target->DragLeave();return false;}
        checkEnter();
        effect=DROPEFFECT_LINK;
        return SUCCEEDED(target->Drop(data.Get(),0,screen,&effect))&&effect==DROPEFFECT_LINK;
    };
    Check(enterAndDrop(bin.Handle(),binCentre,[&]{
        Check(bin.DragSlot()!=DockWindow::None&&bin.CollectionTarget().empty(),"system drag opens a pinning gap over the Recycle Bin");
    }),"direct drop pins This PC even over the Recycle Bin");
    Check(pinned.size()==1&&IsManagedShellLocationShortcut(pinned.front())&&
        dock_sources::ShortcutTarget(pinned.front())=="::{20D04FE0-3AEA-1069-A2D8-08002B30309D}"&&
        opened==std::vector<std::string>{"C:/tmp/x.txt"},"Dock keeps the shell location out of the application callback");
    {
        LaunchpadPorts popupPorts;
        std::vector<std::string> received;
        popupPorts.dropIntoCollection=[&](const std::vector<std::string>& paths,const std::string& id) {
            if(id!="system-items")return false;
            received=paths;
            return true;
        };
        LaunchpadWindow popup(GetModuleHandleW(nullptr),std::move(popupPorts),LaunchpadWindow::Presentation::CollectionPopup);
        popup.SetCollection("system-items","System items");
        Check(popup.Show(bin.ScreenBounds(),false,lume::dock::Edge::Bottom,true),"open the Dock collection");
        popup.Settle();
        RECT bounds{};
        GetWindowRect(popup.Handle(),&bounds);
        Check(enterAndDrop(popup.Handle(),{(bounds.left+bounds.right)/2,(bounds.top+bounds.bottom)/2},[]{}),
            "the open Dock collection accepts a direct Windows system-item drop");
        Check(!pinned.empty()&&received==pinned,"the open collection receives the same shell location as the Dock");
        popup.Hide();
        Check(!IsWindowVisible(popup.Handle()) ||
              SendMessageW(popup.Handle(), WM_NCHITTEST, 0, MAKELPARAM(bounds.left, bounds.top)) == HTTRANSPARENT,
              "closing a Dock collection yields input to the Dock");
        popup.Stop();
    }
    Pump(400);
    const RECT a = bin.IconBounds(2);
    DragBy(bin, 2, binCentre.x - (a.left + a.right) / 2);Pump(400);
    Check(discarded == "C:/Apps/a.exe" && placed == 99, "a Dock icon dragged onto the bin leaves the Dock");
    bin.Stop();
}
}  // namespace
int main(int argc, char** argv) {
    // --isolated can be combined with any one of the existing scenario filters.
    // Never let an extra or malformed isolation argument select the live path.
    bool spawn = false;
    std::string_view scenario;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--isolated" && !spawn && !isolated) spawn = true;
        else if (arg == "--isolated-child" && !spawn && !isolated) isolated = true;
        else if (scenario.empty() && (arg == "--hover-only" || arg == "--system-items-only" ||
                 arg == "--organizer-drag-only" || arg == "--organizer-drag-scenario")) scenario = arg;
        else {
            std::cerr << "Invalid Dock test arguments\n";
            return 1;
        }
    }
    if (spawn || (!isolated && scenario == "--organizer-drag-only")) return RunIsolated(scenario);
    if (isolated) {
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
        if (!OnPrivateDesktop()) {
            std::cerr << "FAIL: expected a private, non-input Dock test desktop\n";
            return 1;
        }
    }
    if (scenario == "--organizer-drag-only" || scenario == "--organizer-drag-scenario") return OrganizerDragScenario();
    const bool hoverOnly = scenario == "--hover-only";
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    {   // The Recycle Bin shortcut accepts dropped files; other shortcuts do not.
        using namespace lume::platform::windows;
        const auto bin=ShellLocationShortcut(L"::{645FF040-5081-101B-9F08-00AA002F954E}");
        const auto pc=ShellLocationShortcut(L"::{20D04FE0-3AEA-1069-A2D8-08002B30309D}");
        Check(bin&&pc&&dock_sources::IsRecycleBin(*bin)&&!dock_sources::IsRecycleBin(*pc)&&!dock_sources::IsRecycleBin("C:\\Windows\\notepad.exe"),"recycle bin shortcut recognised");
        if(bin)Check(dock_sources::Recycle(nullptr,{*bin}).empty(),"the recycle bin never recycles itself");
    }
    if (scenario == "--system-items-only") {
        SystemItemDrops();
        CoUninitialize();
        return failures ? 1 : 0;
    }
    const std::vector<Item> items{{Kind::Launchpad, {}, "Launchpad", false}, {Kind::Lume, {}, "Lume", true, 0},
                                  {Kind::Pinned, "C:\\Apps\\a.exe", "A", true, 0}, {Kind::Pinned, "C:\\Apps\\b.exe", "B", false, 1},
                                  {Kind::Pinned, "C:\\Apps\\c.exe", "C", false, 2}, {Kind::Separator, {}, {}, false},
                                  {Kind::Running, "C:\\Apps\\d.exe", "D", true}};
    // Pure layout.
    SmoothMotion();
    Check(std::abs(DockWindow::Width(items) - (2 * DockWindow::Padding + 6 * DockWindow::IconSize + 1 + 6 * DockWindow::Gap)) < .01f,
          "width covers icons, separator and gaps");
    const auto third = DockWindow::Slot(items, 2);
    Check(DockWindow::Hit(items, third.x + 5, 30) == 2, "icon hit");
    Check(DockWindow::Hit(items, DockWindow::Slot(items, 5).x, 30) != 5, "separator is not clickable");
    Check(DockWindow::Hit(items, 2, 30) == DockWindow::None, "padding is background");
    Check(std::abs(DockWindow::Magnification(0) - DockWindow::MaxScale) < .001f &&
          DockWindow::Magnification(DockWindow::IconSize + DockWindow::Gap) > 1.25f &&
          DockWindow::Magnification(2 * (DockWindow::IconSize + DockWindow::Gap)) > 1.05f &&
          DockWindow::Magnification(3 * (DockWindow::IconSize + DockWindow::Gap)) == 1.f,
          "magnification reaches two neighbours on each side and none beyond");
    const auto lastPinned = DockWindow::Slot(items, 4);
    Check(DockWindow::DropSlot(items, third.x) == 1 && DockWindow::DropSlot(items, lastPinned.x + lastPinned.width) == 4 &&
          DockWindow::DropSlot(items, lastPinned.x + lastPinned.width, 2) == 3 && DockWindow::DropSlot(items, 0) == 0,
          "drop slots count the visible manager and other fixed items left of the point");

    std::size_t activated = DockWindow::None, context = 99;
    std::tuple<std::size_t, std::size_t, std::size_t> moved{99, 99, 99};
    unsigned iconReads=0;
    DockWindow dock(GetModuleHandleW(nullptr), {[&](const Item&)->std::shared_ptr<const WidgetBitmap>{++iconReads;return {};}, [&](std::size_t i) { activated = i; },
                                                [&](std::size_t i, POINT) { context = i; },
                                                [&](std::size_t index, std::size_t pinnedSlot, std::size_t lumePosition) {
                                                    moved = {index, pinnedSlot, lumePosition};
                                                }, {}});
    Check(dock.Show(items, false), "dock shows");
    // The SC_CLOSE handler can foreground Explorer. Never target a shell
    // outside the fixture if the station exposes one on the private desktop.
    if (isolated) {
        DockForegroundOwnership();
    }
    if (isolated && GetShellWindow()) {
        SendMessageW(dock.Handle(), WM_CLOSE, 0, 0);
        Check(IsWindow(dock.Handle()) != FALSE, "external WM_CLOSE keeps the isolated widget open");
    } else {
        Check(lume::test::SurvivesExternalClose(dock.Handle()), "Alt+F4 and external WM_CLOSE keep the widget open");
    }
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &monitor);
    const RECT bounds = dock.ScreenBounds();
    restBar = bounds;
    const auto layoutDpi = lume::test::DockLayoutDpi(dock.Handle());
    const int margin = MulDiv(static_cast<int>(DockWindow::BottomMargin), layoutDpi, 96);
    Check(std::abs(bounds.bottom - (monitor.rcWork.bottom - margin)) <= 1, "bar sits just above the work area bottom");
    Check(std::abs((bounds.left + bounds.right) / 2 - (monitor.rcWork.left + monitor.rcWork.right) / 2) <= 1, "bar is centred");
    Check(!(GetWindowLongPtrW(dock.Handle(), GWL_EXSTYLE) & WS_EX_TOPMOST), "dock is not topmost");
    Check(desktop_level::IsDesktopWidget(dock.Handle()) && desktop_level::IsDesktopWidget(dock.BarHandle()),
          "both dock layers join the desktop widget layer");
    // In the live scenario a maximized window can hide the Dock.
    const auto pairOrdered = [&] {
        if (!IsWindowVisible(dock.Handle())) return !IsWindowVisible(dock.BarHandle());
        HWND below = GetWindow(dock.Handle(), GW_HWNDNEXT);
        while (below && !IsWindowVisible(below)) below = GetWindow(below, GW_HWNDNEXT);
        return below == dock.BarHandle();
    };
    Check(pairOrdered(), "icon layer sits directly above the glass bar");
    // Explorer can temporarily hide a layered window during a desktop-host
    // restart. A desktop-level restack must recover both Dock layers without
    // requiring DockSession or the process to be restarted.
    const bool covered = !IsWindowVisible(dock.Handle());  // by a maximized window
    ShowWindow(dock.Handle(), SW_HIDE);
    ShowWindow(dock.BarHandle(), SW_HIDE);
    Check(covered || !dock.LayersVisible(), "hidden native Dock layers are detectable");
    SendMessageW(dock.Handle(), desktop_level::Message(), 0, 0);
    Check(dock.LayersVisible(), "desktop restack re-shows hidden Dock layers");
    Check(pairOrdered(), "restack keeps the glass immediately below icons");
    WINDOWPOS implicit{};
    implicit.hwnd = dock.BarHandle();
    SendMessageW(dock.BarHandle(), WM_WINDOWPOSCHANGING, 0, reinterpret_cast<LPARAM>(&implicit));
    Check((implicit.flags & SWP_NOZORDER) != 0, "glass bar rejects implicit z-order changes");
    // Hover magnifies the icon under the pointer more than its neighbours.
    if (isolated) Pump(750);  // sample the actual icon after the entrance wave
    SendMessageW(dock.Handle(), WM_MOUSEMOVE, 0, isolated ? IconAt(dock, 2) : DockAt(dock, third.x + third.width / 2, 40));
    Pump(500);
    Check(dock.ScaleOf(2) > 1.3f && dock.ScaleOf(2) > dock.ScaleOf(3) && dock.ScaleOf(3) > dock.ScaleOf(5) - .01f,
          "hover magnifies the pointed icon most");
    Pump(400);
    Check(!dock.Animating(), "stationary hover stops repainting after magnification settles");
    Check(dock.Show(items, true), "switching to frosted glass keeps the hovered Dock visible");
    Pump(450);
    Check(dock.LayersVisible() && dock.ScaleOf(2) > 1.3f && !dock.Animating(),
          "frosted glass keeps hover magnification stable without a repaint loop");
    Check(dock.Show(items, false), "switching back to liquid glass keeps the hovered Dock visible");
    Pump(450);
    Check(dock.LayersVisible() && dock.ScaleOf(2) > 1.3f && !dock.Animating(),
          "liquid glass restores the same settled hover state");
    if (hoverOnly) {
        dock.Stop();
        CoUninitialize();
        if (failures) return 1;
        std::cout << "Dock material switch and hover passed\n";
        return 0;
    }
    const auto beforeIconBatch=iconReads;
    for(int i=0;i<128;++i)dock.RequestPaint();
    Check(iconReads==beforeIconBatch,"icon completion redraws are deferred out of the notification handler");
    Pump(0);
    const auto batchReads=iconReads-beforeIconBatch;
    const auto beforeSinglePaint=iconReads;dock.Paint();
    Check(batchReads>0&&batchReads==iconReads-beforeSinglePaint,"128 icon completions paint one Dock frame");
    RECT grown{};
    GetWindowRect(dock.BarHandle(), &grown);
    Check(grown.right - grown.left > bounds.right - bounds.left, "the bar widens with magnified icons");
    // Far icons keep their size: only two neighbours on each side grow.
    Check(std::abs(dock.ScaleOf(6) - 1) < .01f, "the third icon away does not magnify");
    // A click without movement activates.
    SendMessageW(dock.Handle(), WM_MOUSEMOVE, 0, IconAt(dock, 2));
    Check(dock.Animating(), "pointer movement restarts dock animation after idle hover");
    Pump(400);
    SendMessageW(dock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, IconAt(dock, 2));
    SendMessageW(dock.Handle(), WM_LBUTTONUP, 0, IconAt(dock, 2));
    Check(activated == 2, "left click activates the item under the pointer");
    if (isolated) {
        // Keep the *screen* point, since the layered HWND moves on every resize.
        const auto original = dock.IconBounds(2);
        const POINT point{(original.left + original.right) / 2, (original.top + original.bottom) / 2};
        const auto atOriginal = [&] {
            POINT client = point;
            ScreenToClient(dock.Handle(), &client);
            return MAKELPARAM(client.x, client.y);
        };
        const auto stillHere = [&] {
            const auto current = dock.IconBounds(2);
            return std::abs((current.left + current.right) / 2 - point.x) <= 1;
        };
        auto grownItems = items;
        grownItems.push_back({Kind::Running, "C:/Apps/background.exe", "Background", true});
        Check(dock.Show(grownItems, false), "publish a new running app under a stationary click");
        Pump(135);
        Check(stillHere(), "first running slot cannot push the clicked application aside");
        grownItems.push_back({Kind::Running, "C:/Apps/second.exe", "Second", true});
        Check(dock.Show(grownItems, false), "publish a second running app during the animation");
        Pump(500);
        Check(stillHere() && !dock.Animating(), "clicked icon stays put as the new running slots settle");
        activated = DockWindow::None;
        SendMessageW(dock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, atOriginal());
        SendMessageW(dock.Handle(), WM_LBUTTONUP, 0, atOriginal());
        Check(activated == 2, "same screen point activates the same app, never its neighbour");
        activated = DockWindow::None;
        SendMessageW(dock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, atOriginal());
        Check(dock.Show(items, false), "running apps can disappear between press and release");
        SendMessageW(dock.Handle(), WM_LBUTTONUP, 0, atOriginal());
        Check(activated == 2 && stillHere(), "a refresh during the second press preserves its target");
        SendMessageW(dock.Handle(), WM_MOUSEMOVE, 0, IconAt(dock, 3));
        SendMessageW(dock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, IconAt(dock, 3));
        SendMessageW(dock.Handle(), WM_LBUTTONUP, 0, IconAt(dock, 3));
        Check(activated == 3, "a deliberate move can immediately activate the neighbouring app");
    }
    // Rest centres (screen pixels) for computing drag distances.
    SendMessageW(dock.Handle(), WM_MOUSELEAVE, 0, 0);
    Pump(800);
    std::vector<int> centre;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const RECT r = dock.IconBounds(i);
        centre.push_back((r.left + r.right) / 2);
    }
    const int pitch = centre[3] - centre[2];
    const auto drag = [&](std::size_t index, int pixels) {
        dock.Show(items, false); Pump(600);
        moved = {99, 99, 99};
        DragBy(dock, index, pixels);
        SendMessageW(dock.Handle(), WM_MOUSELEAVE, 0, 0);
        Pump(700);
        return moved;
    };
    // Pinned icons swap in both directions.
    Check(drag(2, pitch * 2 + pitch / 4) == std::tuple<std::size_t, std::size_t, std::size_t>{2, 2, 0},
          "first pinned icon moves right past two others");
    const auto movedLeftAcrossLume = drag(4, -(pitch * 3 + pitch / 4));
    Check(movedLeftAcrossLume == std::tuple<std::size_t, std::size_t, std::size_t>{4, 0, 1},
          "last pinned icon moves left across Lume");
    Check(drag(3, pitch + pitch / 4) == std::tuple<std::size_t, std::size_t, std::size_t>{3, 2, 0},
          "middle pinned icon moves one place right");
    const auto movedMiddleLeft = drag(3, -(pitch * 2 + pitch / 4));
    Check(movedMiddleLeft == std::tuple<std::size_t, std::size_t, std::size_t>{3, 0, 1},
          "middle pinned icon moves one place left across Lume");
    Check(drag(6, (centre[2] + centre[3]) / 2 - centre[6]) ==
              std::tuple<std::size_t, std::size_t, std::size_t>{6, 1, 0},
          "a running program dropped between pinned apps reports their insertion slot");
    SendMessageW(dock.Handle(), WM_MOUSELEAVE, 0, 0);
    Pump(800);
    Check(std::abs(dock.ScaleOf(2) - 1) < .01f, "leaving the dock returns icons to rest");
    // A launchpad item dragged over the Dock opens a gap; leaving closes it.
    RECT barNow{};
    GetWindowRect(dock.BarHandle(), &barNow);
    const POINT over{(barNow.left + barNow.right) / 2, (barNow.top + barNow.bottom) / 2};
    Check(dock.DragHover(over) && dock.DragSlot() != DockWindow::None, "a drag over the Dock opens a slot");
    Pump(500);
    Check(dock.GapOpen() > .9f, "the gap springs open");
    Check(!dock.DragHover({over.x, barNow.top - 400}) && dock.DragSlot() == DockWindow::None, "leaving the Dock closes the slot");
    Pump(500);
    Check(dock.GapOpen() < .05f, "the gap springs closed");
    SendMessageW(dock.Handle(), WM_RBUTTONUP, 0, DockAt(dock, 3, 40));
    Check(context == DockWindow::None, "right click on padding opens the background menu");
    SendMessageW(dock.Handle(), WM_MOUSELEAVE, 0, 0);Pump(600);
    DockAppearance appearance;
    appearance.transparent = true;
    appearance.positionMode = lume::dock::PositionLeft;
    appearance.positionOffset = 0;
    appearance.bottomOffset = 80; appearance.iconSpacing = 24;
    Check(dock.Show(items, appearance), "custom position and spacing apply");Pump(800);
    const RECT custom = dock.ScreenBounds(), customIcon = dock.IconBounds(2), nextCustomIcon = dock.IconBounds(3);
    const int effectiveDpi = static_cast<int>(GetDpiForWindow(dock.Handle()));
    const auto centreX = [](const RECT& rect) { return (rect.left + rect.right) / 2; };
    Check(centreX(custom) < centreX(bounds) && std::abs(custom.left - monitor.rcWork.left) <= 2 &&
          std::abs(custom.bottom - (bounds.bottom - MulDiv(80, effectiveDpi, 96))) <= 2,
          "the Dock moves up and aligns to the left");
    const auto customPitch = static_cast<int>(DockWindow::IconSize) + appearance.iconSpacing;
    Check(std::abs((nextCustomIcon.left - customIcon.left) - MulDiv(customPitch, layoutDpi, 96)) <= 2,
          "actual resting icon pitch follows the selected spacing");
    SendMessageW(dock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, IconAt(dock, 2));
    SendMessageW(dock.Handle(), WM_LBUTTONUP, 0, IconAt(dock, 2));
    Check(activated == 2, "custom-position icon remains clickable");
    Check(drag(2, MulDiv(190, effectiveDpi, 96)) == std::tuple<std::size_t, std::size_t, std::size_t>{2, 2, 0},
          "drag reordering uses the custom icon spacing");
    const int centeredBarLeft = monitor.rcWork.left +
        ((monitor.rcWork.right - monitor.rcWork.left) - (custom.right - custom.left)) / 2;
    appearance.positionOffset = 25;
    Check(dock.Show(items, appearance), "left offset moves toward the centre");Pump(800);
    Check(std::abs(dock.ScreenBounds().left - (monitor.rcWork.left + centeredBarLeft) / 2) <= 2,
          "left offset gradually moves the visible Dock toward the centre");
    appearance.positionOffset = 50;
    Check(dock.Show(items, appearance), "left offset can reach the centre");Pump(800);
    const RECT leftCentered = dock.ScreenBounds();
    Check(std::abs(leftCentered.left - centeredBarLeft) <= 2, "50 percent left offset reaches the centre");
    appearance.positionMode = lume::dock::PositionRight;
    appearance.positionOffset = 0;
    Check(dock.Show(items, appearance), "right alignment applies");Pump(800);
    const RECT right = dock.ScreenBounds();
    Check(centreX(right) > centreX(bounds) && std::abs(right.right - monitor.rcWork.right) <= 2,
          "right offset zero aligns the Dock to the right work-area edge");
    appearance.positionOffset = 50;
    Check(dock.Show(items, appearance), "right offset can reach the centre");Pump(800);
    Check(std::abs(centreX(dock.ScreenBounds()) - centreX(bounds)) <= 2, "50 percent right offset reaches the centre");
    appearance = {};
    Check(dock.Show(items, appearance), "restore default Dock appearance");Pump(800);
    const RECT restored = dock.ScreenBounds();
    Check(std::abs(restored.left - bounds.left) <= 2 && std::abs(restored.bottom - bounds.bottom) <= 2,
          "default layout restores centre and original height");
    // Lume may be hidden or moved between pinned entries; its drag and
    // context hit must remain independent of the visible array index.
    const std::vector<Item> movedItems{{Kind::Launchpad, {}, "Launchpad", false},
                                       {Kind::Pinned, "C:\\Apps\\a.exe", "A", false, 0},
                                       {Kind::Lume, {}, "Lume", true, 1},
                                       {Kind::Pinned, "C:\\Apps\\b.exe", "B", false, 1}};
    Check(dock.Show(movedItems, appearance), "dock shows Lume in a non-fixed slot");Pump(800);
    SendMessageW(dock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, IconAt(dock, 1));
    SendMessageW(dock.Handle(), WM_LBUTTONUP, 0, IconAt(dock, 1));
    Check(activated == 1, "non-fixed pinned item remains clickable");
    context = 99;
    SendMessageW(dock.Handle(), WM_RBUTTONUP, 0, IconAt(dock, 2));
    Check(context == 2, "moved Lume opens its item context menu");
    moved = {99, 99, 99};
    const int movedPitch = dock.IconBounds(3).left - dock.IconBounds(2).left;
    const auto aBeforeLumeDrag = dock.IconBounds(1);
    const LPARAM lumeDragEnd = BeginDragBy(dock, 2, -std::max(20, movedPitch * 2));
    const auto aDuringLumeDrag = dock.IconBounds(1);
    Check(aDuringLumeDrag.left > aBeforeLumeDrag.left + 8,
          "Lume drag makes the neighboring icon yield space");
    Pump(800);Check(!dock.Animating(),"stationary held drag stops its animation clock");
    SendMessageW(dock.Handle(),WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(GET_X_LPARAM(lumeDragEnd)+1,GET_Y_LPARAM(lumeDragEnd)));
    Check(dock.Animating(),"moving a held drag resumes frames");
    SendMessageW(dock.Handle(), WM_LBUTTONUP, 0, lumeDragEnd);
    SendMessageW(dock.Handle(), WM_MOUSELEAVE, 0, 0);Pump(700);
    Check(moved == std::tuple<std::size_t, std::size_t, std::size_t>{2, DockWindow::None, 0},
          "Lume drag reports its primary insertion slot");
    // A pinned icon crossing Lume must report the same side that the
    // animated preview uses. In particular, dropping past the last pinned
    // icon must not leave Lume in front of that icon after commit.
    const std::vector<Item> crossItems{{Kind::Launchpad, {}, "Launchpad", false},
                                       {Kind::Pinned, "C:\\Apps\\a.exe", "A", false, 0},
                                       {Kind::Lume, {}, "Lume", true, 1},
                                       {Kind::Pinned, "C:\\Apps\\b.exe", "B", false, 1}};
    const auto centreOf = [&](std::size_t index) {
        const auto r = dock.IconBounds(index);
        return (r.left + r.right) / 2;
    };
    Check(dock.Show(crossItems, appearance), "dock resets cross-Lume drag fixture");Pump(800);
    const int crossPitch = dock.IconBounds(3).left - dock.IconBounds(2).left;
    moved = {99, 99, 99};
    const int betweenLumeAndB = (centreOf(2) + centreOf(3)) / 2;
    DragBy(dock, 1, betweenLumeAndB - centreOf(1));
    SendMessageW(dock.Handle(), WM_MOUSELEAVE, 0, 0);Pump(700);
    Check(moved == std::tuple<std::size_t, std::size_t, std::size_t>{1, 0, 0},
          "pinned drag between Lume and B preserves the primary order");
    Check(dock.Show(crossItems, appearance), "dock resets cross-Lume drag fixture for trailing drop");Pump(800);
    moved = {99, 99, 99};
    const int afterB = centreOf(3) + std::max(20, crossPitch / 2);
    DragBy(dock, 1, afterB - centreOf(1));
    SendMessageW(dock.Handle(), WM_MOUSELEAVE, 0, 0);Pump(700);
    Check(moved == std::tuple<std::size_t, std::size_t, std::size_t>{1, 1, 0},
          "pinned drag past B keeps the primary preview order");
    const std::vector<Item> edgeItems{{Kind::Launchpad, {}, "Launchpad"}, {Kind::StartMenu, {}, "Start"},
        {Kind::Pinned, "C:\\Apps\\a.exe", "A", false, 0}, {Kind::Pinned, "C:\\Apps\\b.exe", "B", false, 1}};
    DockAppearance edgeLook;
    edgeLook.transparent = true;
    for (const auto edge : {lume::dock::Edge::Top, lume::dock::Edge::Left, lume::dock::Edge::Right, lume::dock::Edge::Bottom}) {
        edgeLook.edge = edge;
        CheckDockEdge(dock, edgeItems, edgeLook);
        const bool vertical = lume::dock::Vertical(edge);
        const auto first = dock.IconBounds(0), second = dock.IconBounds(1);
        // The newly inserted Start icon can still be growing. Compare the
        // baseline facing the chosen screen edge, which is fixed at every scale.
        const LONG baselineDelta = edge == lume::dock::Edge::Left ? first.left - second.left :
                                   edge == lume::dock::Edge::Right ? first.right - second.right :
                                   edge == lume::dock::Edge::Top ? first.top - second.top : first.bottom - second.bottom;
        Check((vertical ? first.bottom < second.bottom : first.right < second.right) && std::abs(baselineDelta) <= 1,
              "start follows launchpad on the correct axis");
        const auto click = IconAt(dock, 1);
        activated = DockWindow::None;
        SendMessageW(dock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, click);
        SendMessageW(dock.Handle(), WM_LBUTTONUP, 0, click);
        Check(activated == 1, "start icon is clickable on the chosen edge");
    }
    edgeLook.edge = lume::dock::Edge::Right;
    Check(dock.Show(edgeItems, edgeLook), "right-edge drag fixture shows");
    const auto dragStart = IconAt(dock, 2), dragEnd = IconAt(dock, 3);
    const auto destination = MAKELPARAM(GET_X_LPARAM(dragEnd), GET_Y_LPARAM(dragEnd) + 12);
    moved = {99, 99, 99};
    SendMessageW(dock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, dragStart);
    SendMessageW(dock.Handle(), WM_MOUSEMOVE, MK_LBUTTON, destination);
    SendMessageW(dock.Handle(), WM_LBUTTONUP, 0, destination);
    Check(std::get<0>(moved) == 2 && std::get<1>(moved) == 1, "right-edge drag reorders along the vertical axis");
    dock.Stop();
    Check(!dock.Handle() && !dock.BarHandle(), "stop destroys both windows");
    {
        const std::vector<Item> trayItems{{Kind::Launchpad, {}, "Launchpad", false},
            {Kind::Lume, {}, "Lume", true, 0}, {Kind::Separator, {}, {}, false},
            {Kind::SystemTray, {}, "控制中心", false}};
        std::size_t trayActivated = DockWindow::None;
        DockWindowPorts trayPorts;
        trayPorts.activate = [&](std::size_t index) { trayActivated = index; };
        DockWindow trayDock(GetModuleHandleW(nullptr), trayPorts);
        Check(trayDock.Show(trayItems, false), "control center Dock shows");Pump(750);
        const RECT tray = trayDock.IconBounds(3);
        RECT layer{};GetWindowRect(trayDock.Handle(), &layer);
        const auto trayBar = trayDock.ScreenBounds();
        const auto scaled = [&](float dip) {
            return MulDiv(static_cast<int>(dip), trayBar.bottom - trayBar.top, static_cast<int>(DockWindow::BarHeight));
        };
        Check(std::abs((tray.right - tray.left) - scaled(DockWindow::SystemTrayWidth)) <= 2 &&
              std::abs((tray.bottom - tray.top) - scaled(DockWindow::StatusHeight - 2 * DockWindow::StatusInset)) <= 2,
              "the control center uses the Status Zone slot dimensions");
        const LPARAM tile = MAKELPARAM((tray.left + tray.right) / 2 - layer.left, (tray.top + tray.bottom) / 2 - layer.top);
        SendMessageW(trayDock.Handle(), WM_MOUSEMOVE, 0, tile);Pump(300);
        Check(std::abs(trayDock.ScaleOf(3) - 1.f) < .01f, "the control center stays unmagnified in the Status Zone");
        SendMessageW(trayDock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, tile);
        SendMessageW(trayDock.Handle(), WM_LBUTTONUP, 0, tile);
        Check(trayActivated == 3, "clicking the control center tile activates it");
        trayDock.Stop();
    }
    {   // The status image and input window must agree on the new ring position.
        const std::vector<Item> itemsWithClock{{Kind::Launchpad, {}, "Launchpad"},
            {Kind::SystemTray, {}, "控制中心"}, {Kind::ImeIndicator, {}, "输入法"}, {Kind::Clock, {}, "时间"}};
        DockStatusLayout imageLayout;
        unsigned usageClicks = 0, otherClicks = 0;
        DockWindowPorts usagePorts;
        usagePorts.activate = [&](std::size_t) { ++otherClicks; };
        usagePorts.openUsage = [&] { ++usageClicks; };
        usagePorts.statusImage = [&](const DockSystemTrayStatus&, const DockStatusLayout& value) {
            imageLayout = value;
            return std::shared_ptr<const WidgetBitmap>{};
        };
        DockWindow usageDock(GetModuleHandleW(nullptr), usagePorts);
        DockAppearance usageLook;
        for (const auto edge : {lume::dock::Edge::Bottom, lume::dock::Edge::Top,
                                lume::dock::Edge::Left, lume::dock::Edge::Right}) {
            usageLook.edge = edge;
            Check(usageDock.Show(itemsWithClock, usageLook), "usage Dock shows");
            Pump(300);
            const auto& ime = imageLayout.slots[5];
            const auto& ring = imageLayout.usage;
            const auto& clockSlot = imageLayout.slots[6];
            const bool vertical = lume::dock::Vertical(edge);
            Check(imageLayout.edge == static_cast<unsigned>(edge) && ring.width == DockWindow::UsageWidth &&
                  (vertical ? (ime.y + ime.height <= ring.y && ring.y + ring.height <= clockSlot.y)
                            : (ime.x + ime.width <= ring.x && ring.x + ring.width <= clockSlot.x)),
                  "the quota ring lies between IME and clock");
            const RECT capsule = usageDock.StatusBounds();
            RECT layer{};
            GetWindowRect(usageDock.Handle(), &layer);
            const auto center = MAKELPARAM(
                capsule.left - layer.left + std::lround((ring.x + ring.width / 2) * imageLayout.dpi / 96.f),
                capsule.top - layer.top + std::lround((ring.y + ring.height / 2) * imageLayout.dpi / 96.f));
            const auto before = usageClicks;
            SendMessageW(usageDock.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, center);
            SendMessageW(usageDock.Handle(), WM_LBUTTONUP, 0, center);
            Check(usageClicks == before + 1 && otherClicks == 0, "ring click opens only usage on each edge");

            // The panel owns the status pixels until its return animation ends.
            // A newly visible application must grow the other side of the bar.
            Pump(450);
            const auto along = [vertical](RECT r) { return vertical ? r.top : r.left; };
            const auto start = along(usageDock.StatusBounds());
            usageDock.SetStatusExpanded(true);
            auto more = itemsWithClock;
            more.insert(more.begin() + 1, Item{Kind::Running, "C:/Apps/background.exe", "Background", true});
            Check(usageDock.Show(more, usageLook), "show running app during status expansion");
            Check(std::abs(along(usageDock.StatusBounds()) - start) <= 1, "no first-frame status jump");
            Pump(500);
            Check(std::abs(along(usageDock.StatusBounds()) - start) <= 1, "expanded status stays on its anchor");
            Check(usageDock.Show(itemsWithClock, usageLook), "remove running app during status expansion");
            Check(std::abs(along(usageDock.StatusBounds()) - start) <= 1, "removal preserves status anchor");
            Check(usageDock.Show(more, usageLook), "restore running app while still expanded");
            Pump(500);
            usageDock.SetStatusExpanded(false);
            Check(std::abs(along(usageDock.StatusBounds()) - start) <= 1, "return starts on the original capsule");
            Pump(650);
            Check(along(usageDock.StatusBounds()) > start + 2, "Dock recenters after capsule handback");
        }
        usageDock.Stop();
    }
    SystemItemDrops();
    {   // Dragging an icon up out of the Dock shows 移除 and removes it on release;
        // dragging it back in before release keeps it. Running icons request close.
        const std::vector<Item> outItems{{Kind::Launchpad, {}, "Launchpad", false}, {Kind::Pinned, "C:/Apps/a.exe", "A", false, 0},
                                         {Kind::Pinned, "C:/Apps/b.exe", "B", false, 1}, {Kind::Separator, {}, {}, false},
                                         {Kind::Running, "C:/Apps/c.exe", "C", true}};
        std::string discarded;std::size_t placed=99;
        DockWindowPorts outPorts;
        outPorts.place=[&](std::size_t i,std::size_t,std::size_t){placed=i;};
        outPorts.discard=[&](const Item& item){discarded=item.path;};
        DockWindow out(GetModuleHandleW(nullptr), outPorts);
        Check(out.Show(outItems, false), "drag-out dock shows");Pump(600);
        const auto dragUp = [&](std::size_t index, int up, bool release) {
            SendMessageW(out.Handle(), WM_MOUSEMOVE, 0, IconAt(out, index));Pump(300);
            const LPARAM start = IconAt(out, index);
            SendMessageW(out.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, start);
            for (int moved = 0; moved <= up; moved += 10) {
                SendMessageW(out.Handle(), WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(GET_X_LPARAM(start), GET_Y_LPARAM(start) - moved));
                Pump(16);
            }
            Pump(300);
            const bool removing = out.Removing();
            if (release) SendMessageW(out.Handle(), WM_LBUTTONUP, 0, MAKELPARAM(GET_X_LPARAM(start), GET_Y_LPARAM(start) - up));
            return removing;
        };
        const int away = static_cast<int>(160 * Scale(out.Handle()));
        Check(dragUp(1, away, false), "a pinned icon dragged above the Dock is marked for removal");
        HWND ghost = FixtureWindow(L"LumeNativeDockDragIcon");
        Check(ghost && IsWindowVisible(ghost), "the dragged icon follows the pointer outside the Dock");
        RECT ghostRect{};GetWindowRect(ghost, &ghostRect);RECT layer{};GetWindowRect(out.Handle(), &layer);
        Check(ghostRect.top < layer.top, "the dragged icon is drawn above the Dock's own window");
        {   // Back into the row before letting go: nothing is removed.
            const LPARAM back = IconAt(out, 2);
            SendMessageW(out.Handle(), WM_MOUSEMOVE, MK_LBUTTON, back);Pump(300);
            Check(!out.Removing(), "moving back over the Dock cancels the removal");
            SendMessageW(out.Handle(), WM_LBUTTONUP, 0, back);Pump(400);
            Check(discarded.empty(), "releasing inside the Dock does not remove");
        }
        Check(!IsWindowVisible(ghost), "the drag icon hides on release");
        dragUp(1, away, true);Pump(400);
        Check(discarded == "C:/Apps/a.exe", "releasing above the Dock removes the icon");
        discarded.clear();
        Check(dragUp(4, away, true) && discarded == "C:/Apps/c.exe", "running drag-out requests close for the correct program");
        Pump(400);
        out.Stop();
    }
    {   // A minimized window sits at the end of the Dock as a live thumbnail.
        WNDCLASSW wc{};wc.lpfnWndProc=DefWindowProcW;wc.lpszClassName=L"LumeDockThumbnailFixture";wc.hbrBackground=static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
        RegisterClassW(&wc);
        HWND source = CreateWindowExW(0, wc.lpszClassName, L"Fixture", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 80, 80, 640, 400,
                                      nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Pump(300);ShowWindow(source, SW_MINIMIZE);
        for (int i = 0; i < 60 && !IsIconic(source); ++i) Pump(50);
        Pump(300);
        std::vector<Item> withWindow{{Kind::Launchpad, {}, "Launchpad", false}, {Kind::Pinned, "C:/Apps/a.exe", "A", false, 0}};
        lume::dock::AppendWindows(withWindow, {{"C:/Apps/a.exe", "Fixture", reinterpret_cast<std::uint64_t>(source)}});
        Check(withWindow.size() == 4 && withWindow[2].kind == Kind::Separator && withWindow[3].kind == Kind::Window,
              "minimized windows follow a separator");
        DockWindowPorts thumbPorts;
        DockWindow thumbs(GetModuleHandleW(nullptr), thumbPorts);
        DockAppearance thumbLook;thumbLook.frosted = true;
        const auto* hold = isolated ? nullptr : std::getenv("LUME_DOCK_HOLD_MS");
        if (hold) thumbLook.bottomOffset = 160;  // above another dock, for screenshots
        Check(thumbs.Show(withWindow, thumbLook), "dock with a window shows");Pump(700);
        Check(thumbs.HasThumbnail(3), "the minimized window is drawn as a live DWM thumbnail");
        // Optional visual check: keep it on screen for a screenshot.
        if (hold) Pump(static_cast<DWORD>(std::atoi(hold)));
        {   // Resting the pointer on it shows a larger live preview above the Dock.
            SendMessageW(thumbs.Handle(), WM_MOUSEMOVE, 0, IconAt(thumbs, 3));
            HWND preview = nullptr;
            const auto deadline = GetTickCount64() + 1400;
            do {
                Pump(20);
                preview = FixtureWindow(L"LumeNativeDockPreview");
            } while ((!preview || !IsWindowVisible(preview) || thumbs.Animating()) && GetTickCount64() < deadline);
            RECT previewRect{}, barRect{};
            if (preview) GetWindowRect(preview, &previewRect);
            GetWindowRect(thumbs.BarHandle(), &barRect);
            const bool opened = preview && IsWindowVisible(preview) && previewRect.bottom <= barRect.top;
            if (!opened) std::cerr << "Preview visible=" << IsWindowVisible(preview)
                                  << " bottom=" << previewRect.bottom << " bar=" << barRect.top << '\n';
            Check(opened, "hovering a minimized window previews it above the Dock");
            SendMessageW(thumbs.Handle(), WM_MOUSEMOVE, 0, IconAt(thumbs, 1));Pump(300);
            Check(!preview || !IsWindowVisible(preview), "the preview hides when the pointer moves on");
            // Passing over it quickly and leaving the Dock never leaves a preview behind.
            SendMessageW(thumbs.Handle(), WM_MOUSEMOVE, 0, IconAt(thumbs, 3));Pump(60);
            SendMessageW(thumbs.Handle(), WM_MOUSELEAVE, 0, 0);Pump(700);
            preview = FixtureWindow(L"LumeNativeDockPreview");
            Check(!preview || !IsWindowVisible(preview), "a preview never appears after the pointer has left");
        }
        withWindow.pop_back();withWindow.pop_back();
        Check(thumbs.Show(withWindow, false), "restored window leaves");Pump(300);
        Check(!thumbs.HasThumbnail(3), "the thumbnail goes with its window");
        ShowWindow(source, SW_SHOWNOACTIVATE);
        withWindow.push_back({Kind::Separator});
        withWindow.push_back({Kind::Running, "C:/Apps/a.exe", "A", true});
        withWindow.back().window = reinterpret_cast<std::uint64_t>(source);
        Check(thumbs.Show(withWindow, thumbLook), "running preview mode shows");
        Pump(350);
        Check(thumbs.HasThumbnail(3) && !thumbs.HasThumbnail(1), "running preview uses DWM while its pin stays an icon");
        withWindow.back().window = 0;
        Check(thumbs.Show(withWindow, thumbLook) && !thumbs.HasThumbnail(3), "icon mode releases the running preview");
        thumbs.Stop();
        DestroyWindow(source);
    }

    // Launchpad layout and behaviour.
    const auto layout = LaunchpadWindow::LayoutFor(1100, 620);
    Check(layout.search.x + layout.search.width < layout.add.x &&
          std::abs((layout.add.y + layout.add.height / 2) - (layout.search.y + layout.search.height / 2)) < .01f &&
          layout.add.width == layout.add.height, "a round add button sits right of the search field");
    const auto first = LaunchpadWindow::Cell(layout, 0), last = LaunchpadWindow::Cell(layout, 20);
    Check(first.y >= layout.grid.y && last.y + last.height <= layout.grid.y + layout.grid.height + .01f, "3 rows fit the grid");
    Check(LaunchpadWindow::Hit(layout, 21, 0, 2, layout.add.x + 4, layout.add.y + 20).kind == LaunchpadWindow::HitKind::Add, "add hit");
    Check(LaunchpadWindow::Hit(layout, 21, 0, 2, layout.previous.x + 4, layout.previous.y + 4).kind == LaunchpadWindow::HitKind::None,
          "previous disabled on the first page");
    Check(LaunchpadWindow::Hit(layout, 21, 0, 2, layout.next.x + 4, layout.next.y + 4).kind == LaunchpadWindow::HitKind::Next, "next hit");
    const auto cellHit = LaunchpadWindow::Hit(layout, 21, 0, 2, last.x + last.width / 2, last.y + last.height / 2);
    Check(cellHit.kind == LaunchpadWindow::HitKind::Item && cellHit.index == 20, "cell hit");
    Check(LaunchpadWindow::Hit(layout, 3, 0, 1, last.x + last.width / 2, last.y + last.height / 2).kind == LaunchpadWindow::HitKind::None,
          "empty cells are not items");

    std::vector<lume::dock::Entry> entries;
    for (int i = 0; i < 30; ++i) entries.push_back({"C:\\Items\\" + std::to_string(i) + ".txt", "item " + std::to_string(i), false});
    entries.push_back({"C:\\Items\\special.txt", "special", true});
    entries.push_back({"collection:c1", "项目", true, true, "c1"});
    std::string opened, renamed;
    std::vector<std::string> arranged;
    int visibility = 0, backs = 0;
    LaunchpadWindow launchpad(GetModuleHandleW(nullptr), {
        [&] { return entries; },
        [](const std::vector<lume::dock::Entry>& all, const std::string& query) {
            std::vector<lume::dock::Entry> result;
            for (const auto& e : all) if (e.name.find(query) != std::string::npos) result.push_back(e);
            return result;
        },
        {}, [&](const lume::dock::Entry& e) { opened = e.path; }, {}, {}, [&] { ++visibility; },
        [&] { ++backs; }, [&](const std::string& id, const std::string& title) { renamed = id + "|" + title; }, {}, {}, {}, {},
        [&](std::vector<std::string> order) { arranged = std::move(order); }});
    Check(launchpad.Show(RECT{}, true), "launchpad shows");
    BOOL animate = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
    // Keep the native EDIT and its IME initialization off the opening path.
    Check(launchpad.SearchHandle() == nullptr,
          "search EDIT is deferred until interaction while the glass opens");
    RECT opening{};
    GetWindowRect(launchpad.Handle(), &opening);
    Pump(900);
    RECT open{};
    GetWindowRect(launchpad.Handle(), &open);
    Check(!animate || open.right - open.left > opening.right - opening.left, "the launchpad springs open from a smaller frame");
    const auto dpi = static_cast<int>(GetDpiForWindow(launchpad.Handle()));
    // The opening droplet scales the panel by its smaller axis instead of
    // cropping it, so the search panel sits inside the frame from the start.
    const double openW = open.right - open.left, openH = open.bottom - open.top;
    const double grow = std::min((opening.right - opening.left) / openW, (opening.bottom - opening.top) / openH);
    const double searchTop = LaunchpadWindow::LayoutFor(900, 540).search.y;
    const double searchAt = ((opening.bottom - opening.top) - openH * grow) / 2 + searchTop * dpi / 96.0 * grow;
    Check(!animate || (searchAt >= 0 && searchAt < opening.bottom - opening.top),
          "the glass crop never crosses the search panel");
    if (isolated) {
        const POINT blank{open.left + MulDiv(70, dpi, 96), open.bottom - MulDiv(30, dpi, 96)};
        const int before = launchpad.Page();
        const bool hit = MoveOnPrivatePanel(launchpad.Handle(), blank);
        Check(hit, "the opened launchpad takes the pointer over blank glass");
        if (hit) SendMessageW(launchpad.Handle(), WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA),
                              MAKELPARAM(blank.x, blank.y));
        Pump(150);
        const int after = launchpad.Page();
        Check(after == before + 1, "the opened launchpad takes the wheel over its panel");
        launchpad.Turn(before - after);
        launchpad.Settle();
    } else {
        // While the glass presents the panel, the window itself must still take
        // the pointer (wheel paging, clicks, drags), not pass it to the desktop.
        // Live acceptance alone exercises the OS input path over blank glass.
        POINT restore{};
        GetCursorPos(&restore);
        SetCursorPos(open.left + MulDiv(70, dpi, 96), open.bottom - MulDiv(30, dpi, 96));
        Pump(60);
        INPUT wheel{};
        wheel.type = INPUT_MOUSE;
        wheel.mi.dwFlags = MOUSEEVENTF_WHEEL;
        wheel.mi.mouseData = static_cast<DWORD>(-WHEEL_DELTA);
        const int before = launchpad.Page();
        SendInput(1, &wheel, sizeof(wheel));
        Pump(150);
        const int after = launchpad.Page();
        // Which window the OS routes pointer messages to over the panel: a
        // thread mouse hook sees only messages for this thread's windows, so a
        // pointer passing through to the desktop leaves it empty.
        static HWND routed = nullptr;
        routed = nullptr;
        const HHOOK hook = SetWindowsHookExW(WH_MOUSE, [](int code, WPARAM w, LPARAM l) -> LRESULT {
            if (code == HC_ACTION && w == WM_MOUSEMOVE) routed = reinterpret_cast<MOUSEHOOKSTRUCT*>(l)->hwnd;
            return CallNextHookEx(nullptr, code, w, l);
        }, nullptr, GetCurrentThreadId());
        for (int step = 0; step < 4; ++step) {
            // Blank glass beside the page dots: no icon or text drawn there.
            SetCursorPos(open.left + MulDiv(70, dpi, 96) + step * 7, open.bottom - MulDiv(30, dpi, 96) - step * 3);
            INPUT move{};
            move.type = INPUT_MOUSE;
            move.mi.dwFlags = MOUSEEVENTF_MOVE;
            move.mi.dx = 1;
            SendInput(1, &move, sizeof(move));
            Pump(40);
        }
        if (hook) UnhookWindowsHookEx(hook);
        SetCursorPos(restore.x, restore.y);
        std::cout << "pointer over the opened launchpad goes to " << routed << " (launchpad " << launchpad.Handle() << ")"
                  << std::endl;
        Check(!hook || routed == launchpad.Handle(), "the opened launchpad takes the pointer over its panel");
        std::cout << "wheel over the opened launchpad (material " << static_cast<int>(launchpad.MaterialState())
                  << "): page " << before << " -> " << after << std::endl;
        Check(after == before + 1, "the opened launchpad takes the wheel over its panel");
        launchpad.Turn(before - after);
        launchpad.Settle();
    }
    RECT searchClient{};
    GetClientRect(launchpad.Handle(), &searchClient);
    const auto searchBox = LaunchpadWindow::LayoutFor(
        static_cast<float>(searchClient.right) / Scale(launchpad.Handle()),
        static_cast<float>(searchClient.bottom) / Scale(launchpad.Handle())).search;
    const auto searchClick = At(launchpad.Handle(), searchBox.x + searchBox.width / 2, searchBox.y + searchBox.height / 2);
    SendMessageW(launchpad.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, searchClick);
    SendMessageW(launchpad.Handle(), WM_LBUTTONUP, 0, searchClick);
    Pump(30);
    const HWND createdSearch = launchpad.SearchHandle();
    Check(launchpad.Visible() && visibility == 1 && createdSearch &&
          IsWindowVisible(createdSearch) && GetFocus() == createdSearch,
          "clicking the search box creates, reveals, and focuses the native EDIT");
    Check(launchpad.Pages() == 2 && launchpad.PageEntries().size() == 21, "32 items over two pages");
    launchpad.Turn(1);
    Check(launchpad.Page() == 1 && launchpad.PageEntries().size() == 11, "second page");
    launchpad.Turn(5);
    Check(launchpad.Page() == 1, "turning clamps");
    launchpad.Turn(-1);
    launchpad.Settle();
    RECT glassBounds{}, transparentBounds{};
    GetWindowRect(launchpad.Handle(), &glassBounds);
    launchpad.SetMaterial(false, true);
    Pump(80);
    Check(launchpad.MaterialState() == WidgetMaterialState::Detached,
          "Dock no-material selection detaches the launchpad glass");
    GetWindowRect(launchpad.Handle(), &transparentBounds);
    Check(EqualRect(&glassBounds, &transparentBounds),
          "removing launchpad glass preserves the panel geometry");
    const POINT blankPanel{transparentBounds.left + MulDiv(5, dpi, 96),
                           transparentBounds.top + (transparentBounds.bottom - transparentBounds.top) / 2};
    if (isolated) {
        Check(MoveOnPrivatePanel(launchpad.Handle(), blankPanel), "transparent launchpad body keeps its input surface");
    } else {
        SetCursorPos(blankPanel.x, blankPanel.y); Pump(40);
        Check(WindowFromPoint(blankPanel) == launchpad.Handle(),
              "transparent launchpad body keeps its input surface");
    }
    const int noMaterialPage = launchpad.Page();
    launchpad.Turn(1);
    Check(launchpad.Page() == noMaterialPage + 1,
          "launchpad paging remains interactive without glass");
    launchpad.Turn(-1);
    launchpad.Settle();
    // Drag the first item onto the third cell.
    RECT client{};
    GetClientRect(launchpad.Handle(), &client);
    const float width = static_cast<float>(client.right) / Scale(launchpad.Handle());
    const float height = static_cast<float>(client.bottom) / Scale(launchpad.Handle());
    const auto live = LaunchpadWindow::LayoutFor(width, height);
    const auto from = LaunchpadWindow::Cell(live, 0), to = LaunchpadWindow::Cell(live, 2);
    const auto start = At(launchpad.Handle(), from.x + from.width / 2, from.y + from.height / 2);
    SendMessageW(launchpad.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, start);
    for (float x = from.x + from.width / 2; x <= to.x + to.width / 2; x += 10)
        SendMessageW(launchpad.Handle(), WM_MOUSEMOVE, MK_LBUTTON, At(launchpad.Handle(), x, from.y + from.height / 2));
    SendMessageW(launchpad.Handle(), WM_LBUTTONUP, 0, At(launchpad.Handle(), to.x + to.width / 2, to.y + to.height / 2));
    Check(arranged.size() == entries.size() && arranged[2] == entries[0].path && arranged[0] == entries[1].path,
          "dragging an item rearranges the launchpad");
    Check(launchpad.PageEntries()[2].path == entries[0].path, "the new arrangement is shown at once");
    launchpad.Settle();
    SetWindowTextW(launchpad.SearchHandle(), L"special");
    Pump();
    Check(launchpad.Page() == 0 && launchpad.PageEntries().size() == 1 && launchpad.Pages() == 1, "search filters and resets the page");
    const auto cell = LaunchpadWindow::Cell(live, 0);
    const auto click = At(launchpad.Handle(), cell.x + cell.width / 2, cell.y + cell.height / 2);
    SendMessageW(launchpad.Handle(), WM_LBUTTONDOWN, MK_LBUTTON, click);
    SendMessageW(launchpad.Handle(), WM_LBUTTONUP, 0, click);
    Check(opened == "C:\\Items\\special.txt" && !launchpad.Visible() && visibility == 2, "click opens the item and closes");
    Check(!animate || ((GetWindowLongPtrW(launchpad.Handle(), GWL_EXSTYLE) & WS_EX_TRANSPARENT) &&
          SendMessageW(launchpad.Handle(), WM_NCHITTEST, 0, MAKELPARAM(open.left, open.top)) == HTTRANSPARENT),
          "closing Launchpad returns the pointer before crossing its Dock icon");
    Pump(600);
    Check(!IsWindowVisible(launchpad.Handle()), "the close animation ends hidden");
    Check(launchpad.Show(RECT{}, false), "reopens");
    Check(!(GetWindowLongPtrW(launchpad.Handle(), GWL_EXSTYLE) & WS_EX_TRANSPARENT),
          "reopening restores pointer input");
    Check(launchpad.SearchHandle() == createdSearch && !IsWindowVisible(createdSearch),
          "reopening retains the lazily created EDIT hidden until interaction");
    if (animate) SendMessageW(launchpad.Handle(), WM_CHAR, L's', 0);
    launchpad.Settle();
    if (animate) {
        wchar_t text[8]{};
        GetWindowTextW(createdSearch, text, 8);
        Check(std::wstring(text) == L"s" && launchpad.PageEntries().size() == 1 && IsWindowVisible(createdSearch),
              "typing during opening transfers to the retained native search");
        SetWindowTextW(createdSearch, L"");
        Pump();
    }
    Check(launchpad.PageEntries().size() == 21, "reopening clears the search");
    {
        RECT normal{};GetClientRect(launchpad.Handle(),&normal);
        Check(launchpad.SetAppearance(60,120),"set small launchpad with large icons");launchpad.Settle();
        RECT reducedBounds{};GetClientRect(launchpad.Handle(),&reducedBounds);
        Check(reducedBounds.right<normal.right&&reducedBounds.bottom<normal.bottom,"launchpad panel actually resizes");
        const auto scaledLayout=LaunchpadWindow::LayoutFor(reducedBounds.right/Scale(launchpad.Handle()),reducedBounds.bottom/Scale(launchpad.Handle()),false,120);
        const int capacity=scaledLayout.columns*scaledLayout.rows;
        Check(capacity<21&&launchpad.PageEntries().size()==static_cast<std::size_t>(capacity)&&launchpad.Pages()>2,"small panel adapts paging to fit larger icons");
        const auto scaledCell=LaunchpadWindow::Cell(scaledLayout,0);
        Check(LaunchpadWindow::Hit(scaledLayout,launchpad.PageEntries().size(),0,launchpad.Pages(),scaledCell.x+scaledCell.width/2,scaledCell.y+scaledCell.height/2).kind==LaunchpadWindow::HitKind::Item,"scaled layout and input hit regions agree");
        Check(!launchpad.SetAppearance(59,100)&&!launchpad.SetAppearance(100,121),"invalid panel and icon settings rejected");
        Check(launchpad.SetAppearance(100,100),"restore launchpad dimensions");launchpad.Settle();
        Check(launchpad.PageEntries().size()==21,"default restores original page capacity");
    }
    // Collection tile and sub-page: back hit, inline rename commits on Enter.
    launchpad.SetCollection("c1", "项目");
    Check(LaunchpadWindow::Hit(LaunchpadWindow::LayoutFor(900, 540, true), 0, 0, 1,
                               LaunchpadWindow::LayoutFor(900, 540, true).back.x + 8,
                               LaunchpadWindow::LayoutFor(900, 540, true).back.y + 8, true).kind ==
              LaunchpadWindow::HitKind::Back,
          "collection sub-page exposes a back target");
    launchpad.SetCollection("", "");
    launchpad.Turn(1);
    launchpad.BeginRename("c1", "项目");
    SetWindowTextW(launchpad.SearchHandle(), L"改名");
    SendMessageW(launchpad.SearchHandle(), WM_KEYDOWN, VK_RETURN, 0);
    Check(renamed == "c1|改名", "Enter commits the collection rename");
    launchpad.SetCollection("", "");
    SendMessageW(launchpad.Handle(), WM_ACTIVATEAPP, FALSE, 0);
    Check(!launchpad.Visible(), "another program taking the foreground closes it");
    launchpad.Stop();

    // Dragging a launchpad item onto a collection tile moves it into the
    // collection instead of reordering it in the flat grid.
    std::vector<lume::dock::Entry> dropEntries{{"C:\\Items\\a.txt", "a", false},
                                               {"collection:c1", "项目", true, true, "c1"}};
    std::string movedInto;
    LaunchpadWindow dropPad(GetModuleHandleW(nullptr), {
        [&] { return dropEntries; }, [](const auto& all, const std::string&) { return all; },
        {}, {}, {}, {}, {}, {}, {}, {}, {}, [&](const lume::dock::Entry& entry, const std::string& id) {
            movedInto = entry.path + "|" + id;
            return true;
        }, {}, {}, {}, {}, {}});
    Check(dropPad.Show(RECT{}, false), "collection drop target shows");
    dropPad.Settle();
    RECT dropClient{};
    GetClientRect(dropPad.Handle(), &dropClient);
    const auto dropLayout = LaunchpadWindow::LayoutFor(
        static_cast<float>(dropClient.right) / Scale(dropPad.Handle()),
        static_cast<float>(dropClient.bottom) / Scale(dropPad.Handle()));
    const auto source = LaunchpadWindow::Cell(dropLayout, 0);
    const auto target = LaunchpadWindow::Cell(dropLayout, 1);
    SendMessageW(dropPad.Handle(), WM_LBUTTONDOWN, MK_LBUTTON,
                 At(dropPad.Handle(), source.x + source.width / 2, source.y + source.height / 2));
    SendMessageW(dropPad.Handle(), WM_MOUSEMOVE, MK_LBUTTON,
                 At(dropPad.Handle(), target.x + target.width / 2, target.y + target.height / 2));
    SendMessageW(dropPad.Handle(), WM_LBUTTONUP, 0,
                 At(dropPad.Handle(), target.x + target.width / 2, target.y + target.height / 2));
    Check(movedInto == "C:\\Items\\a.txt|c1", "dropping an item on a collection moves it into the collection");
    dropPad.Stop();

    // Pure policy assertions for directional native minimize/restore feedback.
    {
        using namespace dock_feedback;
        Pulse p;
        Check(!p.Trigger(1.0, false, false) && !p.ActiveAt(1.0, true), "disabled feedback never triggers");
        Check(p.Trigger(1.0, true, false) && p.ActiveAt(1.0, true) && !p.restore, "minimize feedback triggers");
        Check(!p.Trigger(1.0 + CoalesceSeconds * 0.5, true, false), "same-direction callback inside coalesce window is deduplicated");
        // Reverse direction (restore) inside coalesce window must NEVER be swallowed.
        const double revT = 1.0 + CoalesceSeconds * 0.5;
        Check(p.Trigger(revT, true, true) && p.restore && p.start == revT,
              "direction reversal inside coalesce window restarts immediately");
        const auto liftBottom = Sample(p, revT + RestoreDurationSeconds * 0.35, true, lume::dock::Edge::Bottom, 1);
        const auto liftTop    = Sample(p, revT + RestoreDurationSeconds * 0.35, true, lume::dock::Edge::Top, 1);
        const auto liftLeft   = Sample(p, revT + RestoreDurationSeconds * 0.35, true, lume::dock::Edge::Left, 1);
        const auto liftRight  = Sample(p, revT + RestoreDurationSeconds * 0.35, true, lume::dock::Edge::Right, 1);
        Check(liftBottom.moving && liftBottom.scaleY > 1.f && liftBottom.shiftY < 0.f,
              "restore lifts upward and expands slightly on bottom edge");
        Check(liftTop.shiftY > 0.f && liftLeft.shiftX > 0.f && liftRight.shiftX < 0.f,
              "restore lifts toward desktop interior across all 4 edges");
        const auto restoreSettled = Sample(p, revT + TotalSecondsFor(true) + 0.01, true, lume::dock::Edge::Bottom, 1);
        Check(!restoreSettled.moving && !p.Advance(revT + TotalSecondsFor(true) + 0.01, true),
              "restore settles within 380ms and stops clock");

        const double t0 = 5.0;
        Check(p.Trigger(t0, true, false) && !p.restore, "minimize restarts cleanly after restore");
        const auto waitFrame = Sample(p, t0 + MinimizeDelaySeconds * 0.5, true, lume::dock::Edge::Bottom, 1);
        Check(waitFrame.moving && waitFrame.scaleY == 1.f && waitFrame.shiftY == 0.f,
              "minimize delay holds rest pose while keeping clock active");
        const auto peakBottom = Sample(p, t0 + MinimizeDelaySeconds + MinimizeDurationSeconds * 0.22, true, lume::dock::Edge::Bottom, 1);
        const auto peakTop    = Sample(p, t0 + MinimizeDelaySeconds + MinimizeDurationSeconds * 0.22, true, lume::dock::Edge::Top, 1);
        const auto peakLeft   = Sample(p, t0 + MinimizeDelaySeconds + MinimizeDurationSeconds * 0.22, true, lume::dock::Edge::Left, 1);
        const auto peakRight  = Sample(p, t0 + MinimizeDelaySeconds + MinimizeDurationSeconds * 0.22, true, lume::dock::Edge::Right, 1);
        Check(peakBottom.moving && peakBottom.scaleY < 1.f && peakBottom.scaleX > 1.f && peakBottom.shiftY > 0.f,
              "minimize squashes slightly and shifts toward bottom edge");
        Check(peakTop.shiftY < 0.f && peakLeft.shiftX < 0.f && peakRight.shiftX > 0.f,
              "minimize shifts toward each of the 4 Dock edges");
        Check(TotalSecondsFor(false) <= 0.38 && TotalSecondsFor(true) <= 0.38,
              "both directional pulses complete within 380ms");
        Check(!Sample(p, t0 + MinimizeDelaySeconds + MinimizeDurationSeconds * 0.22, false, lume::dock::Edge::Bottom, 1).moving,
              "disabled/reduced-motion sample snaps cleanly to neutral");
        const auto settled = Sample(p, t0 + TotalSecondsFor(false) + 0.01, true, lume::dock::Edge::Bottom, 1);
        Check(!settled.moving && settled.scaleX == 1.f && settled.scaleY == 1.f && settled.shiftY == 0.f,
              "minimize settles cleanly back to rest pose");
        Check(!p.Advance(t0 + TotalSecondsFor(false) + 0.01, true) && !p.active,
              "Advance resets pulse after completion so no idle frames spin");

        struct PlainRect { float x, y, width, height; };
        const PlainRect base{100.f, 40.f, 48.f, 48.f};
        const auto anchoredBottom = ApplyVisual(base, peakBottom, lume::dock::Edge::Bottom);
        const auto anchoredTop    = ApplyVisual(base, peakTop, lume::dock::Edge::Top);
        const auto anchoredLeft   = ApplyVisual(base, peakLeft, lume::dock::Edge::Left);
        const auto anchoredRight  = ApplyVisual(base, peakRight, lume::dock::Edge::Right);
        Check(anchoredBottom.y > base.y && anchoredTop.y < base.y &&
              anchoredLeft.x < base.x && anchoredRight.x > base.x,
              "ApplyVisual anchors compression on each Dock edge side");
        Check(ApplyVisual(base, settled, lume::dock::Edge::Bottom).x == base.x &&
              ApplyVisual(base, settled, lume::dock::Edge::Bottom).width == base.width,
              "settled ApplyVisual restores exact original geometry");

        // Short-lived pending minimize pulse while covered: never queues restore,
        // expires cleanly, clears on disabled/reduced-motion, rejects wrong item.
        PendingPulse pending;
        Check(!pending.Arm("pinned:a", 1.0, false, false) && !pending.valid,
              "disabled covered pulse never arms");
        Check(!pending.Arm("pinned:a", 1.0, true, true) && !pending.valid,
              "restore while covered never arms pending pulse");
        Check(pending.Arm("pinned:a", 1.0, true, false) && pending.valid,
              "minimize while covered arms identity-bound pending pulse");
        Check(!pending.TakeIfFresh("pinned:b", 1.1, true) && pending.valid,
              "mismatched item does not steal pending pulse");
        Check(pending.TakeIfFresh("pinned:a", 1.1, true) && !pending.valid,
              "fresh matching uncover consumes pending pulse once");
        Check(!pending.TakeIfFresh("pinned:a", 1.1, true),
              "consumed pending pulse never replays twice");
        Check(pending.Arm("pinned:a", 2.0, true, false) &&
              !pending.TakeIfFresh("pinned:a", 2.0 + PendingTtlSeconds + 0.01, true) && !pending.valid,
              "stale pending pulse expires without replaying");
        Check(pending.Arm("pinned:a", 3.0, true, false) &&
              !pending.TakeIfFresh("pinned:a", 3.1, false) && !pending.valid,
              "disabled or reduced-motion clears pending pulse immediately");
    }

    CoUninitialize();
    if (failures) return 1;
    std::cout << "dock window passed\n";
    return 0;
}
