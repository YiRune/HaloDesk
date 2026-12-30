#include "platform/windows/taskbar/taskbar_runtime.h"
#include "platform/windows/taskbar/explorer_taskbar.h"
#include "platform/windows/taskbar/taskbar_port.h"
#include "platform/windows/taskbar/taskbar_watch.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>

namespace lume::platform::windows {
namespace {
constexpr ULONGLONG ClassicMaintainMs = 100;
constexpr ULONGLONG FullyHiddenMaintainMs = 1500;
bool TrayInteractionActive() {
    const auto foreground = GetForegroundWindow();
    wchar_t name[96]{};
    if (!foreground || !GetClassNameW(foreground, name, 96)) return false;
    if (!wcscmp(name, L"Shell_TrayWnd")) return IsExplorerTaskbar(foreground);
    return !wcscmp(name, L"NotifyIconOverflowWindow") || !wcscmp(name, L"TopLevelWindowForOverflowXamlIsland");
}
bool StartMenuInteractionActive() {
    const auto foreground = GetForegroundWindow();
    if (!foreground) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(foreground, &pid);
    if (!pid) return false;
    struct ForegroundCache {
        HWND hwnd = nullptr;
        DWORD pid = 0;
        bool isStartMenu = false;
    };
    static thread_local ForegroundCache cache{};
    if (foreground == cache.hwnd && pid == cache.pid) return cache.isStartMenu;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) {
        cache = {foreground, pid, false};
        return false;
    }
    wchar_t path[MAX_PATH]{};
    DWORD size = MAX_PATH;
    const bool ok = QueryFullProcessImageNameW(process, 0, path, &size) != FALSE;
    CloseHandle(process);
    bool match = false;
    if (ok) {
        const wchar_t* name = path;
        for (const wchar_t* p = path; *p; ++p) if (*p == L'\\' || *p == L'/') name = p + 1;
        match = _wcsicmp(name, L"StartMenuExperienceHost.exe") == 0 ||
                _wcsicmp(name, L"SearchHost.exe") == 0 ||
                _wcsicmp(name, L"SearchApp.exe") == 0 ||
                _wcsicmp(name, L"ShellExperienceHost.exe") == 0;
    }
    cache = {foreground, pid, match};
    return match;
}
bool TaskbarSlidOutOnScreen() {
    const HWND tray = FindExplorerTaskbar();
    if (!tray || !IsWindowVisible(tray)) return false;
    RECT rc{};
    if (!GetWindowRect(tray, &rc)) return false;
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(MonitorFromWindow(tray, MONITOR_DEFAULTTONEAREST), &mi)) return false;
    RECT visible{};
    if (!IntersectRect(&visible, &rc, &mi.rcMonitor)) return false;
    const LONG visW = visible.right - visible.left;
    const LONG visH = visible.bottom - visible.top;
    // An auto-hidden taskbar leaves only a 2px edge sliver inside the monitor.
    return std::min(visW, visH) >= 12;
}
bool Equal(const taskbar::Status& a, const taskbar::Status& b) {
    return a.preferences == b.preferences && a.mode == b.mode && a.error == b.error &&
        a.running == b.running && a.pendingRecovery == b.pendingRecovery && a.taskbars == b.taskbars &&
        a.active == b.active && a.hideApplied == b.hideApplied &&
        a.effectiveAutoHide == b.effectiveAutoHide && a.fullyHidden == b.fullyHidden &&
        a.autoHideDemand == b.autoHideDemand;
}
bool Equal(const taskbar::TransparencyStatus& a, const taskbar::TransparencyStatus& b) {
    return a.effectStatus == b.effectStatus && a.taskbarType == b.taskbarType && a.stage == b.stage && a.hresult == b.hresult &&
        a.registeredTaskbars == b.registeredTaskbars && a.backgrounds == b.backgrounds &&
        a.appliedTaskbars == b.appliedTaskbars;
}
}
struct TaskbarRuntime::Impl {
    Impl(TaskbarPaths paths, Notify changed, settings::IFileStore* files, PortFactory factory)
        : notify(std::move(changed)), store(files ? *files : localFiles),
          port(factory ? factory(paths, cancel) : paths.allowSystemEffects ? std::make_unique<WindowsTaskbarPort>(paths, cancel) : nullptr),
          controller(port ? std::make_unique<taskbar::Controller>(store, paths.stateFile, *port) : nullptr) {
        if (controller) { status.state = controller->Snapshot(); status.loaded = controller->Loaded(); }
        else { status.state.error = paths.allowSystemEffects ? taskbar::Error::Unsupported : taskbar::Error::SystemEffectsDisabled; status.loaded = taskbar::LoadState::Failed; }
    }
    ~Impl() { Shutdown(); }
    void Publish(bool exiting = false, std::optional<taskbar::Error> error = {}) {
        Notify callback;
        const auto nextState = controller->Snapshot();
        taskbar::TransparencyStatus transparency;
        if (nextState.preferences.enabled && nextState.preferences.transparentTaskbar) {
            if (taskbar::TransparencyDeferredByFullHide(nextState.preferences)) {
                transparency.effectStatus = nextState.running && nextState.error == taskbar::Error::None ? "applied" : "pending";
                transparency.stage = "deferred-fully-hidden";
                transparency.taskbarType = "hidden";
            } else if (nextState.mode == taskbar::Mode::Classic) {
                transparency.effectStatus = nextState.running && nextState.error == taskbar::Error::None ? "applied" : "pending";
                transparency.stage = "classic-accent";
                transparency.taskbarType = "classic";
                transparency.registeredTaskbars = static_cast<std::uint32_t>(nextState.taskbars);
                transparency.backgrounds = transparency.registeredTaskbars;
                transparency.appliedTaskbars = transparency.effectStatus == "applied" ? transparency.registeredTaskbars : 0;
            } else {
                transparency = port->Transparency();
                if (transparency.effectStatus == "inactive") transparency.effectStatus = "initializing";
            }
            if (nextState.error != taskbar::Error::None && !nextState.running && transparency.effectStatus != "applied")
                transparency.effectStatus = "failed";
        }
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto next = controller->Snapshot(); if (error) next.error = *error;
            const bool applying = pending.has_value();
            if (!Equal(status.state, next) || !Equal(status.transparency, transparency) || status.applying != applying || exiting) {
                status.state = next; status.loaded = controller->Loaded();
                if (!Equal(status.transparency, transparency)) {
                    diag::Log("taskbar-effect", "status=" + transparency.effectStatus + " stage=" + transparency.stage +
                        " type=" + transparency.taskbarType +
                        " hr=" + std::to_string(transparency.hresult) +
                        " registered=" + std::to_string(transparency.registeredTaskbars) +
                        " backgrounds=" + std::to_string(transparency.backgrounds) +
                        " applied=" + std::to_string(transparency.appliedTaskbars));
                }
                status.transparency = std::move(transparency);
                status.applying = applying; ++status.revision; callback = notify;
            }
            if (exiting) status.worker = false;
        }
        if (callback) callback();
    }
    bool Start(std::optional<taskbar::Preferences> next, std::optional<bool> demand = {}, unsigned revealMs = 0,
               unsigned startSuppressMs = 0) {
        std::lock_guard<std::mutex> operation(operationMutex);
        std::thread finished;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (stopped || !controller || status.loaded == taskbar::LoadState::Failed) return false;
            const auto now = GetTickCount64();
            if (revealMs) revealUntil = now + std::min(revealMs, 30000u);
            if (startSuppressMs) {
                const bool hidingEnabled = status.state.preferences.enabled && status.state.preferences.autoHideTaskbar;
                if (!hidingEnabled && !status.state.autoHideDemand) return false;
                startSuppressUntil = now + std::min(startSuppressMs, 15000u);
                startSuppressGraceUntil = now + 900;
                startSuppressReleaseDeadline = now + 2600;
                startSuppressAck = false;
            }
            if (status.worker) {
                if (next) { pending = *next; accepted = *next; }
                if (demand) pendingDemand = *demand;
                cancel = true; status.applying = true;
                SetEvent(requestEvent); return true;
            }
            if (worker.joinable()) finished = std::move(worker);
        }
        if (finished.joinable()) finished.join();
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (next) pending = *next;
            if (demand) demandValue = *demand; // No worker runs, so the mutex owns it.
            if (!next && !demandValue && !revealUntil && !startSuppressUntil &&
                !status.state.preferences.enabled && !status.state.pendingRecovery) return true;
            requestEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!requestEvent) { status.state.error = taskbar::Error::Watch; return false; }
            cancel = false; status.worker = true; status.applying = true;
            try { worker = std::thread([this] { Run(); }); }
            catch (...) {
                CloseHandle(requestEvent); requestEvent = nullptr;
                status.worker = false; status.applying = false; status.state.error = taskbar::Error::Watch;
                return false;
            }
            if (next) accepted = *next;
        }
        return true;
    }
    bool SuppressForStartMenu(unsigned milliseconds) {
        if (!milliseconds) return false;
        if (!Start({}, {}, 0, milliseconds)) return false;
        std::unique_lock<std::mutex> lock(mutex);
        startSuppressCv.wait_for(lock, std::chrono::milliseconds(120), [&] {
            return stopped || startSuppressAck || !startSuppressUntil;
        });
        return true;
    }
    void CloseEvent() {
        std::lock_guard<std::mutex> lock(mutex);
        if (requestEvent) { CloseHandle(requestEvent); requestEvent = nullptr; }
    }
    void Run() {
        TaskbarWatch watch;
        bool watching = false;
        unsigned failures = 0;
        ULONGLONG due = 0;
        bool settle = false;
        for (;;) {
            std::optional<taskbar::Preferences> request;
            bool stop = false, demand = false, reveal = false, startSuppress = false;
            {
                std::lock_guard<std::mutex> lock(mutex);
                stop = stopped; request = pending; pending.reset();
                if (pendingDemand) { demandValue = *pendingDemand; pendingDemand.reset(); }
                demand = demandValue;
                const auto now = GetTickCount64();
                if (revealUntil && now >= revealUntil) {
                    revealUntil = TrayInteractionActive() ? now + 1000 : 0;
                }
                reveal = revealUntil != 0;
                const bool hidingPreferred = (status.state.preferences.enabled && status.state.preferences.autoHideTaskbar) || demand;
                if (!reveal && hidingPreferred && StartMenuInteractionActive()) {
                    // Also cover pressing the physical Win key / Notification Center in
                    // auto-hide mode so Explorer does not expose the native taskbar.
                    startSuppressUntil = std::max(startSuppressUntil, now + 400);
                    startSuppressReleaseDeadline = std::max(startSuppressReleaseDeadline, now + 2200);
                } else if (startSuppressUntil && now >= startSuppressGraceUntil) {
                    // Keep the cloak on until Explorer finishes sliding the auto-hidden
                    // taskbar back to its 2px edge sliver so restoring opacity never flashes.
                    if (!TaskbarSlidOutOnScreen() || now >= startSuppressReleaseDeadline) {
                        startSuppressUntil = 0;
                    } else {
                        startSuppressUntil = std::max(startSuppressUntil, now + 150);
                    }
                }
                startSuppress = startSuppressUntil != 0;
                ResetEvent(requestEvent);
                if (!stop) cancel = false;
            }
            if (stop) {
                const bool restored = controller->Shutdown(request);
                watch.Stop(); CloseEvent(); Publish(true);
                controller.reset(); port.reset();
                std::lock_guard<std::mutex> lock(mutex);
                shutdownOk = restored; status.applying = false;
                startSuppressCv.notify_all();
                return;
            }
            if (controller->AutoHideDemand() != demand) {
                controller->SetAutoHideDemand(demand);
                failures = 0; settle = false;
            }
            controller->SetTrayReveal(reveal);
            controller->SetStartMenuSuppress(startSuppress);
            const auto before = controller->Snapshot();
            const bool reloaded = before.error == taskbar::Error::CoreRestartRequired && port->CoreReloadResolved();
            if (reloaded) port->ResetCoreFailure();
            if (request) { failures = 0; settle = false; }
            const bool wantsActive = before.active || (request && request->enabled);
            bool watchFailed = false;
            if (!watching && (before.pendingRecovery || wantsActive)) {
                watching = watch.Start();
                watchFailed = !watching;
            }
            // Restoration must work even when hooks/window creation fail. Keep
            // this worker alive while recovery is pending so its mutex ownership
            // never moves to a different thread. Enabling requires a listener.
            const bool ok = watchFailed && wantsActive
                ? controller->Shutdown() : request ? controller->Apply(*request)
                : reloaded ? controller->Tick()
                : taskbar::RequiresExplicitRetry(before.error) && (before.active || before.pendingRecovery)
                    ? controller->MaintainHiding() : controller->Tick();
            if (!ok && controller->Snapshot().error == taskbar::Error::Cancelled) {
                // Superseded by a newer request: run it instead of reporting.
                std::lock_guard<std::mutex> lock(mutex);
                if (stopped || pending || pendingDemand) continue;
            }
            const std::optional<taskbar::Error> watchError = watchFailed && ok && wantsActive
                ? std::optional<taskbar::Error>{taskbar::Error::Watch} : std::nullopt;
            Publish(false, watchError);
            const auto state = controller->Snapshot();
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (startSuppress && !startSuppressAck) {
                    startSuppressAck = true;
                    startSuppressCv.notify_all();
                }
                if (stopped || pending || pendingDemand) continue;
                accepted.reset(); // Settled failures remain failures; exit only flushes unfinished requests.
                if ((!state.active || watchFailed) && !state.pendingRecovery) status.worker = false;
            }
            if ((!state.active || watchFailed) && !state.pendingRecovery) {
                watch.Stop(); CloseEvent(); Publish(true, watchError); return;
            }
            if (taskbar::RequiresExplicitRetry(state.error)) {
                // A transparency failure must not disable the independent hide
                // maintenance cadence, nor restart the known-failing core.
                due = state.active || state.pendingRecovery ? GetTickCount64() + 1000 : 0;
                settle = false;
            } else if (!ok && (state.error == taskbar::Error::Discover ||
                       (state.error == taskbar::Error::ReadAutoHide && !FindExplorerTaskbar()))) {
                // TaskbarCreated can precede the XAML bridge and no further
                // event is guaranteed. Don't exhaust the failure budget at
                // sign-in or while Explorer is restarting.
                failures = 0;
                settle = false;
                due = GetTickCount64() + 500;
            } else if (!ok) {
                // Six bounded retries, then only a new request or shell event can retry.
                ++failures;
                due = !taskbar::RequiresExplicitRetry(state.error) && failures <= 6
                    ? GetTickCount64() + (std::min)(30000ULL, 1000ULL << (failures - 1)) : 0;
                settle = false;
            } else {
                failures = 0;
                due = settle ? 0 : GetTickCount64() + 120;
                settle = true; // One delayed reapply covers Explorer's own redraw.
                // Win10 Explorer rewrites the taskbar accent without a reliable
                // event (TranslucentTB blocks it with an Explorer hook). Keep the
                // classic accent maintained, as the 1.0.1 helper did.
                if (state.running && state.mode == taskbar::Mode::Classic && state.preferences.enabled &&
                    state.preferences.transparentTaskbar && !state.fullyHidden)
                    due = GetTickCount64() + ClassicMaintainMs;
                if (state.fullyHidden) {
                    const auto hiddenCheckAt = GetTickCount64() + FullyHiddenMaintainMs;
                    if (!due || due > hiddenCheckAt) due = hiddenCheckAt;
                }
                // Periodic readback also covers an external change without a
                // shell event, without retrying terminal transparency failures.
                if (state.running || state.hideApplied) {
                    const auto checkAt = GetTickCount64() + (state.fullyHidden ? FullyHiddenMaintainMs : 1000ULL);
                    if (!due || due > checkAt) due = checkAt;
                }
            }
            bool repeat = false;
            if (reveal || startSuppress) {
                const auto checkAt = GetTickCount64() + 100;
                if (!due || due > checkAt) due = checkAt;
            }
            while (!repeat) {
                HANDLE handles[2]{requestEvent, nullptr}; DWORD count = 1;
                const auto signal = port->ExitSignal();
                if (state.running && signal) handles[count++] = reinterpret_cast<HANDLE>(signal);
                const auto now = GetTickCount64();
                const DWORD wait = due ? static_cast<DWORD>(due > now ? due - now : 0) : INFINITE;
                const auto result = MsgWaitForMultipleObjectsEx(count, handles, wait, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                if (result == WAIT_OBJECT_0 || result == WAIT_TIMEOUT) { repeat = true; continue; }
                if (count == 2 && result == WAIT_OBJECT_0 + 1) { repeat = true; settle = false; continue; }
                if (result == WAIT_OBJECT_0 + count) {
                    MSG message{};
                    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                        TranslateMessage(&message); DispatchMessageW(&message);
                    }
                    const auto change = watch.Consume();
                    // A failing core's error dialog and exit generate window
                    // events themselves. Those events must not restart its
                    // backoff or turn the bounded retries into a tight loop.
                    // Framework and access failures require an explicit request.
                    const bool hidingPreferred = (state.preferences.enabled && state.preferences.autoHideTaskbar) || demand;
                    const bool startMenuNow = !reveal && hidingPreferred && StartMenuInteractionActive();
                    const bool fullyHiddenActive = state.fullyHidden || startSuppress || startMenuNow ||
                        taskbar::TransparencyDeferredByFullHide(state.preferences);
                    if (startMenuNow && !startSuppress) {
                        repeat = true;
                        break;
                    }
                    if (change != TaskbarWatch::Change::None &&
                        !taskbar::RequiresExplicitRetry(state.error) &&
                        (!failures || change == TaskbarWatch::Change::Environment)) {
                        if (change == TaskbarWatch::Change::Environment) failures = 0;
                        settle = false;
                        const auto after = GetTickCount64();
                        const auto delay = fullyHiddenActive ? 0ULL : 50ULL;
                        if (!due || due > after + delay) due = after + delay;
                    }
                } else {
                    Publish(false, taskbar::Error::Watch);
                    WaitForSingleObject(requestEvent, INFINITE); repeat = true;
                }
            }
        }
    }
    bool Shutdown() {
        std::lock_guard<std::mutex> operation(operationMutex);
        std::thread finishing;
        std::optional<taskbar::Preferences> request;
        bool needsDirectShutdown = false;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (stopped && !worker.joinable()) return shutdownOk;
            stopped = true; pending = accepted; cancel = true;
            if (requestEvent) SetEvent(requestEvent);
            if (worker.joinable()) finishing = std::move(worker);
            else if (controller) {
                request = pending;
                needsDirectShutdown = true;
            }
        }
        if (finishing.joinable()) finishing.join();
        if (needsDirectShutdown) {
            // No worker thread exists (e.g. Restore() was skipped or failed to
            // start the thread). Run shutdown only when recovery or an accepted
            // edit exists, so a disabled runtime never takes system ownership.
            bool restored = true;
            auto finalState = controller->Snapshot();
            if (finalState.pendingRecovery || request.has_value()) {
                restored = controller->Shutdown(request);
                finalState = controller->Snapshot();
            }
            controller.reset(); port.reset();
            std::lock_guard<std::mutex> lock(mutex);
            shutdownOk = restored;
            status.state = std::move(finalState);
            status.worker = false; status.applying = false;
            return shutdownOk;
        }
        std::lock_guard<std::mutex> lock(mutex);
        status.worker = false; status.applying = false;
        return shutdownOk;
    }
    TaskbarRuntimeStatus Snapshot() const { std::lock_guard<std::mutex> lock(mutex); return status; }
    LocalSettingsFileStore localFiles;
    Notify notify;
    taskbar::RecordStore store;
    std::atomic_bool cancel{false};
    std::unique_ptr<taskbar::ITaskbarPort> port;
    std::unique_ptr<taskbar::Controller> controller;
    mutable std::mutex mutex;
    std::mutex operationMutex;
    std::optional<taskbar::Preferences> pending;
    std::optional<taskbar::Preferences> accepted;
    std::optional<bool> pendingDemand;
    bool demandValue = false;
    ULONGLONG revealUntil = 0;
    ULONGLONG startSuppressUntil = 0;
    ULONGLONG startSuppressGraceUntil = 0;
    ULONGLONG startSuppressReleaseDeadline = 0;
    bool startSuppressAck = false;
    std::condition_variable startSuppressCv;
    std::thread worker;
    HANDLE requestEvent = nullptr;
    TaskbarRuntimeStatus status;
    bool stopped = false, shutdownOk = true;
};
TaskbarRuntime::TaskbarRuntime(TaskbarPaths p, Notify n, settings::IFileStore* f, PortFactory factory)
    : impl_(std::make_unique<Impl>(std::move(p), std::move(n), f, std::move(factory))) {}
TaskbarRuntime::~TaskbarRuntime() = default;
bool TaskbarRuntime::Apply(taskbar::Preferences p) { return impl_->Start(p); }
bool TaskbarRuntime::Restore() {
    {
        // Serialize with Start()/Shutdown() and wait until no worker is running
        // or still exiting before touching the controller, without holding mutex
        // across EnumWindows/restore confirmation.
        std::lock_guard<std::mutex> operation(impl_->operationMutex);
        bool canRepair = false;
        {
            std::lock_guard<std::mutex> lock(impl_->mutex);
            canRepair = !impl_->stopped && impl_->controller && !impl_->status.worker && !impl_->worker.joinable();
        }
        if (canRepair) impl_->controller->RepairOrphans();
    }
    return impl_->Start({});
}
bool TaskbarRuntime::RequireAutoHide(bool value) { return impl_->Start({}, value); }
bool TaskbarRuntime::RevealForTray(unsigned milliseconds) { return milliseconds && impl_->Start({}, {}, milliseconds); }
bool TaskbarRuntime::SuppressForStartMenu(unsigned milliseconds) { return impl_->SuppressForStartMenu(milliseconds); }
bool TaskbarRuntime::Shutdown() { return impl_->Shutdown(); }
TaskbarRuntimeStatus TaskbarRuntime::Snapshot() const { return impl_->Snapshot(); }
}  // namespace lume::platform::windows
