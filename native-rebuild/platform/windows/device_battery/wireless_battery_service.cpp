#include "platform/windows/device_battery/wireless_battery_service.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include "platform/windows/local_settings_file_store.h"

#include <dbt.h>
#include <dwmapi.h>
#include <roapi.h>
#include <shellapi.h>

// Isolate third-party BatteryHub headers from Lume SE's /W4 /WX warnings.
#ifdef _MSC_VER
#pragma warning(push, 3)
#endif
#include "vendor/wireless-battery/brands.h"
#include "vendor/wireless-battery/devices.h"
#include "vendor/wireless-battery/drivers/drivers.h"
#include "vendor/wireless-battery/hid_listener.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <atomic>
#include <mutex>
#include <set>
#include <thread>
#include <utility>

namespace lume::platform::windows {
namespace {

constexpr wchar_t kMonitorWindowClass[] = L"LumeWirelessBatteryMonitorWindow";
constexpr UINT kDeviceChangeMsg = WM_APP + 0x511;

// GUID_DEVINTERFACE_HID {4D1E55B2-F16F-11CF-88CB-001111000030}
constexpr GUID kHidInterfaceGuid = {
    0x4D1E55B2, 0xF16F, 0x11CF, {0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30}
};
// GUID_BTHPORT_DEVICE_INTERFACE {0850302A-B344-4FDA-9BE9-90576B8D46F0}
constexpr GUID kBthPortInterfaceGuid = {
    0x0850302A, 0xB344, 0x4FDA, {0x9B, 0xE9, 0x90, 0x57, 0x6B, 0x8D, 0x46, 0xF0}
};

device_battery::DeviceKind MapKind(::DeviceKind kind) noexcept {
    switch (kind) {
        case ::DeviceKind::Mouse: return device_battery::DeviceKind::Mouse;
        case ::DeviceKind::Headset: return device_battery::DeviceKind::Headset;
        case ::DeviceKind::Keyboard: return device_battery::DeviceKind::Keyboard;
        case ::DeviceKind::Gamepad: return device_battery::DeviceKind::Gamepad;
        case ::DeviceKind::Phone: return device_battery::DeviceKind::Phone;
        case ::DeviceKind::Microphone: return device_battery::DeviceKind::Microphone;
        case ::DeviceKind::Speaker: return device_battery::DeviceKind::Speaker;
        case ::DeviceKind::Other: return device_battery::DeviceKind::Other;
    }
    return device_battery::DeviceKind::Other;
}

std::uint32_t BrandRgb(const ::DeviceStatus& s) noexcept {
    const Accent accent = BrandOf(s);
    if (accent == Accent::None) return 0;
    const BrandColor c = AccentColor(accent, false);
    return (static_cast<std::uint32_t>(c.r) << 16) |
           (static_cast<std::uint32_t>(c.g) << 8) |
           static_cast<std::uint32_t>(c.b);
}

std::optional<device_battery::RawDeviceReading> ReadSystemBattery() {
    SYSTEM_POWER_STATUS power{};
    if (!GetSystemPowerStatus(&power)) return std::nullopt;
    const bool hasBattery = power.BatteryFlag != 255 && !(power.BatteryFlag & 128);
    if (!hasBattery) return std::nullopt;

    device_battery::RawDeviceReading item;
    item.key = L"system:battery";
    item.name = L"本机电池";
    item.via = (power.ACLineStatus == 1) ? L"电源适配器" : L"内置电池";
    item.kind = device_battery::DeviceKind::Laptop;
    item.isSystemBattery = true;
    item.connected = true;
    item.charging = (power.BatteryFlag & BATTERY_FLAG_CHARGING) != 0;
    if (power.BatteryLifePercent <= 100) {
        item.percent = static_cast<int>(power.BatteryLifePercent);
    }
    item.full = power.ACLineStatus == 1 && item.percent >= 100;
    return item;
}

std::vector<device_battery::RawDeviceReading> ConvertDevices(const std::vector<::DeviceStatus>& polled) {
    std::vector<device_battery::RawDeviceReading> out;
    out.reserve(polled.size() + 1);
    if (auto sys = ReadSystemBattery()) {
        out.push_back(std::move(*sys));
    }
    for (const auto& s : polled) {
        device_battery::RawDeviceReading r;
        r.key = s.key;
        r.name = s.name;
        r.via = s.via;
        r.kind = MapKind(s.kind);
        r.percent = s.percent;
        r.detail = s.detail;
        r.levelText = s.levelText;
        r.charging = s.charging;
        r.full = s.full;
        r.asleep = s.asleep;
        r.connected = s.connected;
        r.millivolts = s.millivolts;
        r.graceSec = s.graceSec;
        r.unsupported = s.unsupported;
        r.brandColor = BrandRgb(s);
        r.subBatteries.reserve(s.batteries.size());
        for (const auto& sub : s.batteries) {
            r.subBatteries.push_back({sub.name, sub.percent, sub.charging, sub.full});
        }
        out.push_back(std::move(r));
    }
    return out;
}

bool IsShellDesktopWindow(HWND window) {
    if (!window) return false;
    DWORD pid = 0, shellPid = 0;
    GetWindowThreadProcessId(window, &pid);
    GetWindowThreadProcessId(GetShellWindow(), &shellPid);
    if (!shellPid || pid != shellPid) return false;
    wchar_t cls[64]{};
    GetClassNameW(window, cls, 64);
    return wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0;
}

const char* ForegroundPauseReason(bool pauseFullscreen, bool pauseMaximized) {
    if (!pauseFullscreen && !pauseMaximized) return nullptr;
    const HWND fg = GetForegroundWindow();
    if (!fg || !IsWindowVisible(fg) || IsIconic(fg)) return nullptr;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (!pid || pid == GetCurrentProcessId()) return nullptr;
    if (IsShellDesktopWindow(fg) || IsShellDesktopWindow(GetAncestor(fg, GA_ROOT))) return nullptr;

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(fg, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) {
        return nullptr;
    }

    RECT bounds{};
    if (FAILED(DwmGetWindowAttribute(fg, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds))) &&
        !GetWindowRect(fg, &bounds)) {
        return nullptr;
    }

    const bool zoomed = IsZoomed(fg) != FALSE;
    if (pauseFullscreen) {
        QUERY_USER_NOTIFICATION_STATE qstate = QUNS_ACCEPTS_NOTIFICATIONS;
        const bool exclusive = SUCCEEDED(SHQueryUserNotificationState(&qstate)) &&
            (qstate == QUNS_RUNNING_D3D_FULL_SCREEN || qstate == QUNS_PRESENTATION_MODE);
        if (exclusive) return "fullscreen";

        const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(fg, GWL_STYLE));
        const bool ordinaryFrame = !(style & WS_POPUP) &&
            ((style & WS_THICKFRAME) || (style & WS_CAPTION) == WS_CAPTION);
        if (!zoomed || !ordinaryFrame) {
            if (const HMONITOR mon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST)) {
                MONITORINFO info{sizeof(info)};
                if (GetMonitorInfoW(mon, &info) &&
                    bounds.left <= info.rcMonitor.left && bounds.top <= info.rcMonitor.top &&
                    bounds.right >= info.rcMonitor.right && bounds.bottom >= info.rcMonitor.bottom) {
                    return "fullscreen";
                }
            }
        }
    }
    if (pauseMaximized && zoomed) return "maximized";
    return nullptr;
}

}  // namespace

struct WirelessBatteryService::Impl final : public ::IRefreshSink {
    Impl(HINSTANCE inst, std::string path, settings::IFileStore* externalFiles)
        : instance(inst),
          settingsPath(std::move(path)),
          files(externalFiles ? *externalFiles : localFiles),
          prefs(device_battery::LoadPreferences(files, settingsPath)),
          snapshot(std::make_shared<const device_battery::Snapshot>()) {}

    ~Impl() override { Stop(); }

    void RequestRefresh(std::uint32_t delayMs) override {
        SchedulePoll(delayMs);
    }

    void SchedulePoll(std::uint32_t delayMs, bool force = false, bool hardwareArrival = false) {
        const std::uint64_t now = GetTickCount64();
        std::uint64_t target = now + delayMs;
        {
            std::lock_guard lock(scheduleMutex);
            if (!force && lastPollCompletedTick > 0) {
                // Genuine USB plug/unplug gets a short 3s cooldown; noisy HID activity
                // and DBT_DEVNODES_CHANGED bursts respect a 20s/35s cooldown so sleeping
                // peripherals never wake repeated 5s HID timeouts.
                const std::uint64_t minCooldownMs = hardwareArrival
                    ? 3000ULL
                    : (lastPollDurationMs >= 2500ULL ? 35000ULL : 20000ULL);
                const std::uint64_t earliest = lastPollCompletedTick + minCooldownMs;
                if (target < earliest) target = earliest;
            }
            if (!pendingScheduled || target < nextScheduledTick) {
                pendingScheduled = true;
                nextScheduledTick = target;
            }
            if (force) forceScheduled = true;
        }
        if (wakeEvent) SetEvent(wakeEvent);
    }

    bool Start() {
        std::lock_guard lock(lifecycleMutex);
        if (running.load()) return true;

        stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        wakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!stopEvent || !wakeEvent) {
            CleanupHandles();
            return false;
        }

        running = true;
        SchedulePoll(150);

        hidListener = std::make_unique<::HidEventListener>(::HidEventDecoders());
        hidListener->Start(*this);

        monitorReadyEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        monitorThread = std::thread([this] { RunMonitorWindow(); });
        if (monitorReadyEvent) {
            WaitForSingleObject(monitorReadyEvent, 2000);
            CloseHandle(monitorReadyEvent);
            monitorReadyEvent = nullptr;
        }

        workerThread = std::thread([this] { RunWorker(); });
        diag::Log("device-battery", "service started poll-s=" + std::to_string(prefs.pollIntervalSeconds));
        return true;
    }

    void Stop() {
        std::unique_lock lock(lifecycleMutex);
        if (!running.load()) return;
        running = false;
        if (stopEvent) SetEvent(stopEvent);
        if (wakeEvent) SetEvent(wakeEvent);
        const HWND hwnd = monitorHwnd.load();
        if (hwnd) PostMessageW(hwnd, WM_CLOSE, 0, 0);
        lock.unlock();

        if (hidListener) {
            hidListener->Stop();
            hidListener.reset();
        }
        if (workerThread.joinable()) workerThread.join();
        if (monitorThread.joinable()) monitorThread.join();

        ::ShutdownDevices();
        CleanupHandles();
        diag::Log("device-battery", "service stopped");
    }

    void CleanupHandles() {
        if (stopEvent) { CloseHandle(stopEvent); stopEvent = nullptr; }
        if (wakeEvent) { CloseHandle(wakeEvent); wakeEvent = nullptr; }
        if (monitorReadyEvent) { CloseHandle(monitorReadyEvent); monitorReadyEvent = nullptr; }
    }

    std::vector<::DeviceStatus> PollWithRetry() {
        const std::uint64_t firstStarted = GetTickCount64();
        std::vector<::DeviceStatus> first;
        try {
            first = ::PollAllDevices();
        } catch (...) {
            diag::Log("device-battery", "poll exception caught");
            return {};
        }
        const std::uint64_t firstElapsed = GetTickCount64() - firstStarted;

        bool incomplete = first.empty();
        for (const auto& s : first) {
            // Charging firmware (e.g. MCHOSE) intentionally omits intermediate percentage;
            // retrying every poll just doubles HID/BT latency with no new data.
            if (s.connected && !s.asleep && !s.charging && s.percent < 0 && s.levelText.empty()) {
                incomplete = true;
                break;
            }
        }
        const long prevCount = lastPolledCount.load();
        if (prevCount > 0 && static_cast<long>(first.size()) < prevCount) incomplete = true;
        // If the first pass already hit a slow sleeping-device timeout (>= 2.5 s),
        // an immediate retry 250 ms later just doubles the poll into ~10 s with no
        // new data. Let the regular poll cadence pick it up once the device wakes.
        if (!incomplete || firstElapsed >= 2500ULL || (first.empty() && prevCount == 0)) {
            lastPolledCount = static_cast<long>(first.size());
            return first;
        }
        if (WaitForSingleObject(stopEvent, 250) == WAIT_OBJECT_0) return first;

        std::vector<::DeviceStatus> second;
        try {
            second = ::PollAllDevices();
        } catch (...) {
            return first;
        }
        std::set<std::wstring> seen;
        for (const auto& s : second) seen.insert(s.key);
        for (const auto& s : first) {
            if (seen.insert(s.key).second) second.push_back(s);
        }
        lastPolledCount = static_cast<long>(second.size());
        return second;
    }

    void RunWorker() {
        const HRESULT roHr = RoInitialize(RO_INIT_MULTITHREADED);
        const bool roInitialized = SUCCEEDED(roHr);
        HANDLE handles[2] = {stopEvent, wakeEvent};

        while (running.load()) {
            DWORD waitMs = 60000;
            {
                std::lock_guard lock(scheduleMutex);
                const std::uint64_t now = GetTickCount64();
                if (pendingScheduled) {
                    if (nextScheduledTick <= now) {
                        waitMs = 0;
                    } else {
                        const std::uint64_t diff = nextScheduledTick - now;
                        waitMs = static_cast<DWORD>(std::min<std::uint64_t>(diff, 60000ULL));
                    }
                } else {
                    const int pollSec = CurrentPollIntervalSeconds();
                    const std::uint64_t nextRegular = lastPollCompletedTick + static_cast<std::uint64_t>(pollSec) * 1000ULL;
                    if (lastPollCompletedTick == 0 || nextRegular <= now) {
                        waitMs = 0;
                    } else {
                        const std::uint64_t diff = nextRegular - now;
                        waitMs = static_cast<DWORD>(std::min<std::uint64_t>(diff, 60000ULL));
                    }
                }
            }

            if (waitMs > 0) {
                const DWORD waited = WaitForMultipleObjects(2, handles, FALSE, waitMs);
                if (waited == WAIT_OBJECT_0) break;
                // Re-check whether our scheduled time has actually arrived.
                std::lock_guard lock(scheduleMutex);
                const std::uint64_t now = GetTickCount64();
                if (pendingScheduled && nextScheduledTick > now) continue;
                if (!pendingScheduled && lastPollCompletedTick > 0) {
                    const auto intervalMs = static_cast<std::uint64_t>(CurrentPollIntervalSeconds()) * 1000ULL;
                    if (now < lastPollCompletedTick + intervalMs) continue;
                }
            }

            if (!running.load()) break;
            bool forcePoll = false;
            {
                std::lock_guard lock(scheduleMutex);
                forcePoll = forceScheduled;
                pendingScheduled = false;
                forceScheduled = false;
            }

            const device_battery::Preferences curPrefs = GetPreferences();
            const bool hasInitialPoll = lastPollCompletedTick != 0;
            const char* pauseReason = (!forcePoll && hasInitialPoll)
                ? ForegroundPauseReason(curPrefs.pauseOnFullscreen, curPrefs.pauseOnMaximized)
                : nullptr;
            if (pauseReason) {
                if (activePauseReason != pauseReason) {
                    activePauseReason = pauseReason;
                    diag::Log("device-battery", std::string("polling paused reason=") + pauseReason);
                }
                if (WaitForMultipleObjects(2, handles, FALSE, 2000) == WAIT_OBJECT_0) break;
                continue;
            }
            if (!activePauseReason.empty()) {
                diag::Log("device-battery", "polling resumed from=" + activePauseReason);
                activePauseReason.clear();
            }

            ::SetAutoDetectEnabled(curPrefs.autoDetectUnknown);

            const std::uint64_t started = GetTickCount64();
            const auto rawDevices = ConvertDevices(PollWithRetry());
            const std::uint64_t finished = GetTickCount64();
            {
                std::lock_guard lock(scheduleMutex);
                lastPollCompletedTick = finished;
                lastPollDurationMs = finished >= started ? (finished - started) : 0;
                // Discard stale non-forced requests queued while this poll was running
                // so a slow poll never immediately re-triggers itself with 0ms gap.
                if (pendingScheduled && !forceScheduled && nextScheduledTick <= finished) {
                    pendingScheduled = false;
                }
            }

            if (!running.load()) break;

            device_battery::PollUpdate update;
            std::shared_ptr<const device_battery::Snapshot> published;
            {
                std::lock_guard lock(stateMutex);
                update = tracker.Ingest(rawDevices, prefs, alertOptions, finished);
                published = std::make_shared<const device_battery::Snapshot>(update.snapshot);
                snapshot = published;
            }

            diag::Log("device-battery",
                      "poll done elapsed-ms=" + std::to_string(finished - started) +
                      " visible=" + std::to_string(published->devices.size()) +
                      " discovered=" + std::to_string(published->allDiscovered.size()) +
                      " events=" + std::to_string(update.events.size()) +
                      " next-s=" + std::to_string(CurrentPollIntervalSeconds()));

            PublishSnapshot(published);
            if (!update.events.empty()) PublishEvents(update.events);
        }

        if (roInitialized) RoUninitialize();
    }

    int CurrentPollIntervalSeconds() const {
        std::lock_guard lock(stateMutex);
        const int base = std::clamp(prefs.pollIntervalSeconds,
                                    device_battery::kMinPollSeconds,
                                    device_battery::kMaxPollSeconds);
        // When any visible wireless peripheral is charging, poll moderately faster (25 s)
        // so reaching 100% is detected promptly while USB unplug events already trigger
        // an immediate poll via WM_DEVICECHANGE without hammering HID/Bluetooth every 8 s.
        if (snapshot) {
            for (const auto& d : snapshot->devices) {
                if (!d.isSystemBattery && d.connected && d.charging) {
                    return std::min(base, 25);
                }
            }
        }
        return base;
    }

    device_battery::Preferences GetPreferences() const {
        std::lock_guard lock(stateMutex);
        return prefs;
    }

    bool UpdatePreferences(const device_battery::Preferences& next) {
        std::shared_ptr<const device_battery::Snapshot> published;
        bool needRepoll = false;
        {
            std::lock_guard lock(stateMutex);
            if (!device_battery::SavePreferences(files, settingsPath, next)) return false;
            needRepoll = (next.autoDetectUnknown != prefs.autoDetectUnknown);
            const bool intervalShortened = next.pollIntervalSeconds < prefs.pollIntervalSeconds;
            prefs = next;
            published = std::make_shared<const device_battery::Snapshot>(
                tracker.ReapplyPreferences(prefs, false));
            snapshot = published;
            if (intervalShortened) needRepoll = true;
        }
        PublishSnapshot(published);
        if (needRepoll) SchedulePoll(100);
        else if (wakeEvent) SetEvent(wakeEvent);
        return true;
    }

    void SetAlertOptions(const device_battery::AlertOptions& options) {
        std::lock_guard lock(stateMutex);
        alertOptions = options;
    }

    void PublishSnapshot(const std::shared_ptr<const device_battery::Snapshot>& snap) {
        std::vector<SnapshotCallback> copy;
        {
            std::lock_guard lock(callbackMutex);
            copy.reserve(subscribers.size());
            for (const auto& [token, cb] : subscribers) copy.push_back(cb);
        }
        for (const auto& cb : copy) {
            if (cb) cb(snap);
        }
    }

    void PublishEvents(const std::vector<device_battery::BatteryEvent>& events) {
        EventCallback handler;
        {
            std::lock_guard lock(callbackMutex);
            handler = eventHandler;
        }
        if (handler) handler(events);
    }

    static LRESULT CALLBACK MonitorWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        if (msg == WM_NCCREATE) {
            const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!self) return DefWindowProcW(hwnd, msg, wParam, lParam);

        if (msg == WM_DEVICECHANGE) {
            if (wParam == DBT_DEVICEARRIVAL || wParam == DBT_DEVICEREMOVECOMPLETE) {
                if (self->hidListener) self->hidListener->DevicesChanged();
                self->SchedulePoll(wParam == DBT_DEVICEARRIVAL ? 1500u : 800u, false, true);
            } else if (wParam == DBT_DEVNODES_CHANGED) {
                // DBT_DEVNODES_CHANGED fires frequently for unrelated devices; only
                // refresh listener handles and let cooldown-gated scheduling debounce it.
                if (self->hidListener) self->hidListener->DevicesChanged();
                self->SchedulePoll(4000u, false, false);
            }
            return TRUE;
        }
        if (msg == WM_POWERBROADCAST) {
            if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
                if (self->hidListener) self->hidListener->DevicesChanged();
                self->SchedulePoll(2500u);
            } else if (wParam == PBT_APMPOWERSTATUSCHANGE) {
                self->SchedulePoll(250u);
            }
            return TRUE;
        }
        if (msg == WM_CLOSE) {
            DestroyWindow(hwnd);
            return 0;
        }
        if (msg == WM_DESTROY) {
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    void RunMonitorWindow() {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = MonitorWndProc;
        wc.hInstance = instance;
        wc.lpszClassName = kMonitorWindowClass;
        RegisterClassExW(&wc);

        // Hidden top-level WS_POPUP window so Windows delivers WM_DEVICECHANGE
        // and WM_POWERBROADCAST notifications cleanly.
        HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kMonitorWindowClass, L"",
                                    WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, this);
        monitorHwnd = hwnd;
        if (monitorReadyEvent) SetEvent(monitorReadyEvent);
        if (!hwnd) return;

        DEV_BROADCAST_DEVICEINTERFACE_W filter{};
        filter.dbcc_size = sizeof(filter);
        filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
        filter.dbcc_classguid = kHidInterfaceGuid;
        HDEVNOTIFY hidNotify = RegisterDeviceNotificationW(hwnd, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);

        filter.dbcc_classguid = kBthPortInterfaceGuid;
        HDEVNOTIFY bthNotify = RegisterDeviceNotificationW(hwnd, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);

        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (hidNotify) UnregisterDeviceNotification(hidNotify);
        if (bthNotify) UnregisterDeviceNotification(bthNotify);
        monitorHwnd = nullptr;
    }

    HINSTANCE instance = nullptr;
    std::string settingsPath;
    LocalSettingsFileStore localFiles;
    settings::IFileStore& files;

    std::mutex lifecycleMutex;
    std::atomic<bool> running{false};
    std::atomic<HWND> monitorHwnd{nullptr};
    std::atomic<long> lastPolledCount{0};
    HANDLE stopEvent = nullptr;
    HANDLE wakeEvent = nullptr;
    HANDLE monitorReadyEvent = nullptr;
    std::thread workerThread;
    std::thread monitorThread;
    std::unique_ptr<::HidEventListener> hidListener;

    std::mutex scheduleMutex;
    bool pendingScheduled = false;
    bool forceScheduled = false;
    std::uint64_t nextScheduledTick = 0;
    std::uint64_t lastPollCompletedTick = 0;
    std::uint64_t lastPollDurationMs = 0;
    std::string activePauseReason;

    mutable std::mutex stateMutex;
    device_battery::Preferences prefs;
    device_battery::AlertOptions alertOptions;
    device_battery::DeviceBatteryTracker tracker;
    std::shared_ptr<const device_battery::Snapshot> snapshot;

    std::mutex callbackMutex;
    std::uint64_t nextToken = 1;
    std::map<std::uint64_t, SnapshotCallback> subscribers;
    EventCallback eventHandler;
};

WirelessBatteryService::WirelessBatteryService(HINSTANCE instance,
                                               std::string settingsPath,
                                               settings::IFileStore* files)
    : impl_(std::make_unique<Impl>(instance, std::move(settingsPath), files)) {}

WirelessBatteryService::~WirelessBatteryService() = default;

bool WirelessBatteryService::Start() { return impl_->Start(); }
void WirelessBatteryService::Stop() { impl_->Stop(); }
bool WirelessBatteryService::Running() const { return impl_->running.load(); }
void WirelessBatteryService::RefreshNow(std::uint32_t delayMs) { impl_->SchedulePoll(delayMs, delayMs == 0); }

std::shared_ptr<const device_battery::Snapshot> WirelessBatteryService::Latest() const {
    std::lock_guard lock(impl_->stateMutex);
    return impl_->snapshot;
}

device_battery::Preferences WirelessBatteryService::GetPreferences() const {
    return impl_->GetPreferences();
}

bool WirelessBatteryService::UpdatePreferences(const device_battery::Preferences& next) {
    return impl_->UpdatePreferences(next);
}

void WirelessBatteryService::SetAlertOptions(const device_battery::AlertOptions& options) {
    impl_->SetAlertOptions(options);
}

std::uint64_t WirelessBatteryService::SubscribeSnapshots(SnapshotCallback callback) {
    std::lock_guard lock(impl_->callbackMutex);
    const std::uint64_t token = impl_->nextToken++;
    impl_->subscribers[token] = std::move(callback);
    return token;
}

void WirelessBatteryService::UnsubscribeSnapshots(std::uint64_t token) {
    std::lock_guard lock(impl_->callbackMutex);
    impl_->subscribers.erase(token);
}

void WirelessBatteryService::SetEventHandler(EventCallback callback) {
    std::lock_guard lock(impl_->callbackMutex);
    impl_->eventHandler = std::move(callback);
}

}  // namespace lume::platform::windows
