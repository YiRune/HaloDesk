#include "platform/windows/taskbar/taskbar_visibility.h"
#include "platform/windows/taskbar/taskbar_desktop_recovery.h"
#include "platform/windows/taskbar/explorer_taskbar.h"
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

namespace {
void Check(bool ok, const char* what) {
    if (!ok) { std::cerr << "FAIL: " << what << '\n'; std::exit(1); }
}
void Pump() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
}
}
int main() {
    using namespace lume::platform::windows;
    // RepairOrphans enumerates every window on the calling thread's desktop.
    // Never run it against Explorer, even when a real instance has left a mark.
    const auto previous = GetThreadDesktop(GetCurrentThreadId());
    const auto name = L"LumeVisibilityTest-" + std::to_wstring(GetCurrentProcessId()) +
        L"-" + std::to_wstring(GetTickCount64());
    constexpr DWORD access = DESKTOP_CREATEWINDOW | DESKTOP_READOBJECTS |
        DESKTOP_WRITEOBJECTS | DESKTOP_ENUMERATE;
    const auto desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, access, nullptr);
    Check(previous && desktop && SetThreadDesktop(desktop), "use an isolated inactive desktop");
    Check(FindWindowW(L"Shell_TrayWnd", nullptr) == nullptr, "fixture desktop has no Explorer taskbar");
    {
        explorer_taskbar::Readiness ready;
        const auto a = reinterpret_cast<HWND>(UINT_PTR{10});
        const auto b = reinterpret_cast<HWND>(UINT_PTR{20});
        Check(!ready.Ready(nullptr, true), "a missing primary blocks full hiding");
        Check(ready.Observe(a, 1, false, false, false, 0), "Win10 needs no XAML bridge");
        Check(!ready.Observe(a, 1, true, false, false, 1), "Win11 waits for the tray");
        Check(!ready.Observe(a, 1, true, false, true, 100), "classic fallback starts at TrayNotifyWnd");
        Check(!ready.Observe(a, 1, true, false, true, 15099), "classic fallback waits fifteen seconds");
        Check(ready.Observe(a, 1, true, false, true, 15100), "classic shell eventually proceeds");
        Check(!ready.Observe(b, 1, true, false, true, 15101), "a replaced primary starts its own wait");
        Check(!ready.Observe(b, 2, true, false, true, 30101), "a replaced process starts its own wait");
        Check(!ready.Observe(b, 2, true, false, false, 45101), "loss of TrayNotifyWnd cancels fallback");
        Check(!ready.Observe(b, 2, true, false, true, 45102), "the wait does not survive a gap");
        Check(ready.Observe(b, 2, true, true, false, 45103), "XAML permits immediate hiding");
    }
    {
        using namespace taskbar_desktop_recovery;
        const Candidate covered{true, true, true, false, false, false, true, true, false};
        Check(CanRepair(covered, false, false), "visible secondary tray below desktop can recover after settling");
        Check(!CanRepair(covered, true, false), "system auto-hide retains control");
        Check(!CanRepair(covered, false, true), "Lume fully-hidden and Dock auto-hide demand retain control");
        auto c = covered; c.fullScreenAboveDesktop = true;
        Check(!CanRepair(c, false, false), "fullscreen app on secondary monitor prevents restoring its taskbar");
        c = covered; c.explorerTray = false;
        Check(!CanRepair(c, false, false), "same-class window in another process is rejected");
        c = covered; c.visible = false;
        Check(!CanRepair(c, false, false), "deliberately hidden tray is never shown");
        c = covered; c.opaque = false;
        Check(!CanRepair(c, false, false), "transparent hidden tray is never revived");
        c = covered; c.iconic = true;
        Check(!CanRepair(c, false, false), "minimized tray retains state");
        c = covered; c.cloaked = true;
        Check(!CanRepair(c, false, false), "cloaked or unknown-visibility tray retains state");
        c = covered; c.topmost = true;
        Check(!CanRepair(c, false, false), "healthy topmost primary tray requires no write");
        c = covered; c.belowDesktop = false;
        Check(!CanRepair(c, false, false), "healthy tray above desktop requires no write");
        c = covered; c.exposedMonitorEdge = false;
        Check(!CanRepair(c, false, false), "offscreen or undocked tray is left alone");
        Check(!CanRepair({}, false, false), "incomplete snapshot fails closed");
        Check(ExposedMonitorEdge({-2560, 1390, 0, 1440}, {-2560, 0, 0, 1440}),
              "left secondary monitor with negative coordinates has an exposed bottom tray");
        Check(ExposedMonitorEdge({2560, -1440, 2620, 0}, {2560, -1440, 5120, 0}),
              "vertical taskbar on above-right secondary monitor is supported");
        Check(!ExposedMonitorEdge({2560, 1438, 5120, 1480}, {2560, 0, 5120, 1440}),
              "partly offscreen auto-hide or disconnected tray is rejected");
        Check(!ExposedMonitorEdge({2800, 100, 4700, 160}, {2560, 0, 5120, 1440}),
              "floating third-party tray is not repositioned above desktop");
        Recovery recovery;
        Check(recovery.Tick(nullptr, false) == 0, "missing settled desktop cannot operate Explorer");
        recovery.Reset();
    }
    for (const bool layered : {false, true}) {
        const HWND window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | (layered ? WS_EX_LAYERED : 0),
            L"STATIC", L"Isolated taskbar visibility fixture", WS_POPUP,
            -30000, -30000, 160, 40, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Check(window != nullptr, "offscreen fixture created");
        if (layered) Check(SetLayeredWindowAttributes(window, RGB(1, 2, 3), 177, LWA_ALPHA | LWA_COLORKEY) != FALSE,
                           "preexisting layered attributes");
        ShowWindow(window, SW_SHOWNA);
        lume::taskbar::Visibility original;
        Check(taskbar_visibility::Capture(window, original) && original.visible, "capture original visibility");
        for (int i = 0; i < 3; ++i) {
            Check(taskbar_visibility::Hide(window), "full hiding applies repeatedly"); Pump();
            COLORREF key = 0; BYTE alpha = 255; DWORD flags = 0;
            Check(GetLayeredWindowAttributes(window, &key, &alpha, &flags) && alpha == 0 && flags == LWA_ALPHA,
                  "taskbar is fully transparent");
            Check((GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TRANSPARENT) != 0, "hidden taskbar is click-through");
            ShowWindow(window, SW_SHOWNA); // Simulate Explorer responding to the screen edge.
            Check(GetLayeredWindowAttributes(window, &key, &alpha, &flags) && alpha == 0,
                  "Explorer showing the window cannot reveal it");
        }
        Check(taskbar_visibility::Restore(window, original), "visibility restored"); Pump();
        Check(IsWindowVisible(window) && static_cast<std::uint32_t>(GetWindowLongPtrW(window, GWL_EXSTYLE)) == original.extendedStyle,
              "original visibility and styles restored");
        if (layered) {
            COLORREF key = 0; BYTE alpha = 0; DWORD flags = 0;
            Check(GetLayeredWindowAttributes(window, &key, &alpha, &flags) && key == RGB(1, 2, 3) &&
                  alpha == 177 && flags == (LWA_ALPHA | LWA_COLORKEY), "original layered attributes restored");
        }
        ShowWindow(window, SW_HIDE);
        Check(taskbar_visibility::Capture(window, original) && !original.visible &&
              taskbar_visibility::Hide(window) && taskbar_visibility::Restore(window, original), "initially hidden windows recover");
        Pump(); Check(!IsWindowVisible(window), "initial hidden state preserved");
        DestroyWindow(window);
    }
    {
        // A record lost while the window was hidden: capturing it again must
        // journal a visible original, so a later restore shows the taskbar.
        const HWND window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"Lost record fixture", WS_POPUP,
            -30000, -30000, 160, 40, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        ShowWindow(window, SW_SHOWNA);
        Check(taskbar_visibility::Hide(window) && taskbar_visibility::LooksHidden(window), "fixture fully hidden"); Pump();
        ShowWindow(window, SW_SHOWNA);  // Explorer shows it again; our marks remain.
        lume::taskbar::Visibility recaptured;
        Check(taskbar_visibility::Capture(window, recaptured) && recaptured.visible &&
              !(recaptured.extendedStyle & (WS_EX_LAYERED | WS_EX_TRANSPARENT)), "hidden state is never journaled as original");
        Check(taskbar_visibility::Restore(window, recaptured) && !taskbar_visibility::LooksHidden(window), "restore from recapture shows it");
        Pump();
        Check(IsWindowVisible(window) && !(GetWindowLongPtrW(window, GWL_EXSTYLE) & (WS_EX_LAYERED | WS_EX_TRANSPARENT)), "visible and opaque again");
        DestroyWindow(window);
    }
    {
        // Cross-thread offscreen fixture simulating Explorer's async queue.
        // Kept offscreen with WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE so the user's
        // desktop and focus are never disturbed.
        constexpr wchar_t OwnerMark[] = L"Lume.Taskbar.FullyHidden.v1";
        struct CrossThreadFixture {
            std::mutex mutex;
            std::condition_variable cv;
            HWND window = nullptr;
            bool ready = false;
            bool allowPump = true;
            bool paused = false;
            bool quit = false;
            std::uint64_t pumpCount = 0;
        } fixture;
        std::thread owner([&] {
            Check(SetThreadDesktop(desktop) != FALSE, "isolate the window owner too");
            const HWND window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                L"STATIC", L"Cross-thread taskbar visibility fixture", WS_POPUP,
                -30000, -30000, 160, 40, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
            if (window) ShowWindow(window, SW_SHOWNA);
            {
                std::lock_guard<std::mutex> lock(fixture.mutex);
                fixture.window = window;
                fixture.ready = true;
            }
            fixture.cv.notify_all();
            for (;;) {
                {
                    std::unique_lock<std::mutex> lock(fixture.mutex);
                    if (!fixture.allowPump && !fixture.quit) {
                        fixture.paused = true;
                        fixture.cv.notify_all();
                        fixture.cv.wait(lock, [&] { return fixture.quit || fixture.allowPump; });
                        fixture.paused = false;
                    }
                    if (fixture.quit) break;
                }
                MSG message{};
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                }
                {
                    std::lock_guard<std::mutex> lock(fixture.mutex);
                    ++fixture.pumpCount;
                }
                fixture.cv.notify_all();
                Sleep(2);
            }
            if (window) DestroyWindow(window);
        });
        const auto pauseOwner = [&] {
            std::unique_lock<std::mutex> lock(fixture.mutex);
            fixture.allowPump = false;
            fixture.cv.wait(lock, [&] { return fixture.paused; });
        };
        const auto resumeOwnerAndWaitPumps = [&](std::uint64_t extraPumps) {
            std::unique_lock<std::mutex> lock(fixture.mutex);
            const auto target = fixture.pumpCount + extraPumps;
            fixture.allowPump = true;
            fixture.cv.notify_all();
            fixture.cv.wait(lock, [&] { return fixture.pumpCount >= target; });
        };
        {
            std::unique_lock<std::mutex> lock(fixture.mutex);
            fixture.cv.wait(lock, [&] { return fixture.ready; });
        }
        const HWND window = fixture.window;
        Check(window != nullptr, "cross-thread offscreen fixture created");
        lume::taskbar::Visibility original;
        Check(taskbar_visibility::Capture(window, original) && original.visible,
              "capture cross-thread original visibility");

        // 1. Stale queued SW_HIDE race: Hide() queues SW_HIDE while the owning
        // thread is paused, so IsWindowVisible is still true when Restore() runs.
        // Restore() must still queue SW_SHOWNA after it so the window ends visible.
        Check(taskbar_visibility::Hide(window, false), "prime cross-thread cloak before pausing");
        pauseOwner();
        Check(taskbar_visibility::Hide(window) && IsWindowVisible(window),
              "cross-thread Hide queued while owner is paused");
        Check(!taskbar_visibility::Restore(window, original) && GetPropW(window, OwnerMark) != nullptr,
              "unresponsive owner retains mark even when old visible bit matches");
        resumeOwnerAndWaitPumps(3);
        Check(IsWindowVisible(window) && taskbar_visibility::Restore(window, original),
              "corrective SW_SHOWNA follows queued SW_HIDE and recovery can finish");
        Check(IsWindowVisible(window) != FALSE &&
              !(GetWindowLongPtrW(window, GWL_EXSTYLE) & (WS_EX_LAYERED | WS_EX_TRANSPARENT)),
              "window remains visible after queued SW_HIDE and SW_SHOWNA drain");

        // 2. Delayed SW_SHOWNA confirmation: Restore() must wait until the owning
        // thread actually applies SW_SHOWNA before returning true and removing mark.
        Check(taskbar_visibility::Hide(window), "cross-thread Hide before delayed restore");
        for (int i = 0; i < 50 && IsWindowVisible(window); ++i) Sleep(5);
        Check(!IsWindowVisible(window), "cross-thread window actually became hidden");
        pauseOwner();
        // Let the owner wake up and pump after 40ms once Restore() starts waiting.
        std::thread releaser([&] {
            Sleep(40);
            {
                std::lock_guard<std::mutex> lock(fixture.mutex);
                fixture.allowPump = true;
            }
            fixture.cv.notify_all();
        });
        Check(taskbar_visibility::Restore(window, original),
              "cross-thread Restore succeeds after delayed async show");
        releaser.join();
        Check(IsWindowVisible(window) != FALSE && GetPropW(window, OwnerMark) == nullptr,
              "cross-thread Restore does not return until visibility is actually applied");

        // 3. Unresponsive owning thread: Restore() must time out, return false,
        // keep OwnerMark intact, and Capture() must still normalize visible=true.
        Check(taskbar_visibility::Hide(window), "cross-thread Hide before blocked restore");
        for (int i = 0; i < 50 && IsWindowVisible(window); ++i) Sleep(5);
        Check(!IsWindowVisible(window), "cross-thread window hidden before blocked restore");
        pauseOwner();
        const auto startedAt = GetTickCount64();
        Check(!taskbar_visibility::Restore(window, original),
              "cross-thread Restore fails closed when SW_SHOWNA is not applied");
        Check(GetTickCount64() - startedAt < 2000,
              "cross-thread Restore timeout stays bounded");
        Check(GetPropW(window, OwnerMark) != nullptr,
              "failed cross-thread Restore retains OwnerMark for recovery");
        Check(taskbar_visibility::RepairOrphans() == 0 && GetPropW(window, OwnerMark) != nullptr,
              "RepairOrphans never touches a non-Explorer window even with OwnerMark");
        lume::taskbar::Visibility recaptured;
        Check(taskbar_visibility::Capture(window, recaptured) && recaptured.visible &&
              !(recaptured.extendedStyle & (WS_EX_LAYERED | WS_EX_TRANSPARENT)),
              "Capture normalizes an invisible window that still carries OwnerMark");
        {
            std::lock_guard<std::mutex> lock(fixture.mutex);
            fixture.allowPump = true;
        }
        fixture.cv.notify_all();
        Check(taskbar_visibility::Restore(window, recaptured) &&
              IsWindowVisible(window) != FALSE && GetPropW(window, OwnerMark) == nullptr,
              "retried Restore completes and clears OwnerMark once owner resumes");

        {
            std::lock_guard<std::mutex> lock(fixture.mutex);
            fixture.quit = true;
        }
        fixture.cv.notify_all();
        owner.join();
    }
    Check(!taskbar_visibility::Hide(nullptr), "invalid target rejected");
    Check(SetThreadDesktop(previous) && CloseDesktop(desktop), "release isolated desktop");
    std::cout << "taskbar visibility passed; Explorer untouched\n";
}
