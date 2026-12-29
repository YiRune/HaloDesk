#include "apps/shell/dynamic_island_session_impl.h"
#include "platform/windows/lume_window_ids.h"
#include <charconv>
#include <shlobj.h>
#include <shellscalingapi.h>

namespace lume::shell {
using namespace platform::windows;
namespace {
using namespace notifications;

bool PanelOpen(const DynamicIslandSessionOptions& options) {
    if (options.verification) return false;
    if (options.quickPanelOpen) return options.quickPanelOpen();
    // Hosts without the Dock callback still own a pair of QuickPanel windows.
    HWND panel = nullptr;
    while ((panel = FindWindowExW(nullptr, panel, window_ids::QuickPanelClass, nullptr)) != nullptr) {
        DWORD pid = 0;
        GetWindowThreadProcessId(panel, &pid);
        if (pid == GetCurrentProcessId() && IsWindowVisible(panel)) return true;
    }
    return false;
}

std::wstring MessageName(const IslandNotification& notice, bool english) {
    if (notice.icon == "wechat") return english ? L"WeChat" : L"微信";
    if (notice.icon == "qq") return L"QQ";
    return {};
}

// The receiver emits qq:<id>:<FILETIME> or <source>:attention:<FILETIME>.
// Preserve the arrival even when previews are disabled and all text is alike.
struct MessageIdentity {
    std::uint32_t id = 0;
    std::int64_t created = 0;
};

MessageIdentity ReceiverIdentity(std::string_view key) {
    const auto first = key.find(':');
    if (first == key.npos) return {};
    const auto second = key.find(':', first + 1);
    if (second == key.npos) return {};
    MessageIdentity result;
    const auto* end = key.data() + key.size();
    const auto created = std::from_chars(key.data() + second + 1, end, result.created);
    if (created.ec != std::errc{} || created.ptr != end || result.created <= 0) return {};
    const auto token = key.substr(first + 1, second - first - 1);
    if (token == "attention") return result;
    const auto id = std::from_chars(token.data(), token.data() + token.size(), result.id);
    if (id.ec != std::errc{} || id.ptr != token.data() + token.size()) return {};
    return result;
}

void IdentifyIslandSender(IslandNotification& notice, const SystemToastEvent* event, bool english) {
    // The island has two text rows. Keep the original body intact and put
    // the app, site and sender together in its heading, avoiding repeats.
    auto heading = event ? event->appName : MessageName(notice, english);
    if (event && !event->source.empty() && event->source != heading) {
        if (!heading.empty()) heading += L" · ";
        heading += event->source;
    }
    if (heading.empty() || notice.title.compare(0, heading.size(), heading) == 0) return;
    if (!notice.title.empty() && (!event || notice.title != event->appName))
        heading += L" · " + notice.title;
    notice.title = std::move(heading);
}

RECT MonitorArea(HMONITOR monitor) {
    MONITORINFO info{sizeof(info)};
    return GetMonitorInfoW(monitor, &info) ? info.rcMonitor : RECT{};
}

NotificationBubbleMode BubbleMode(const std::string& mode) {
    if (mode == "smooth") return NotificationBubbleMode::SmoothBubble;
    if (mode == "island") return NotificationBubbleMode::Island;
    return NotificationBubbleMode::Auto;
}
} // namespace

void DynamicIslandSession::RecoverNotificationSettings() {
    if (impl_->options.verification || impl_->stopped || impl_->bannerSuppressor) return;
    // Keep the recovery marker per user, independent of the install location.
    PWSTR localPath = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localPath))) return;
    const std::wstring directory = std::wstring(localPath) + L"\\HaloDesk";
    CoTaskMemFree(localPath);
    if (!CreateDirectoryW(directory.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return;
    auto suppressor = std::make_unique<OsBannerSuppressor>(directory + L"\\notification-takeover-recovery.json");
    if (!suppressor->RecoverIfNeeded()) {
        diag::Log("notifications", "recovery failed; takeover disabled");
        return;
    }
    impl_->bannerSuppressor = std::move(suppressor);
}

bool DynamicIslandSession::TakeoverActive() const { return impl_->wpn && impl_->wpn->Running(); }

void DynamicIslandSession::DismissSmoothToast() {
    impl_->smoothHistory.clear();
    impl_->smooth.Dismiss(true);
}

void DynamicIslandSession::Impl::StartTakeover() {
    if (options.verification || wpn || !notificationWakeWindow || !bannerSuppressor || !options.notificationHistory) return;
    // Do not suppress Windows until a reader and a UI-thread watchdog exist.
    // Stop joins the reader before the dispatcher or this session can disappear.
    const auto hwnd = notificationWakeWindow;
    const auto cookie = notificationWakeCookie;
    wpn = std::make_unique<WpnDbWatcher>();
    const bool started = SetTimer(hwnd, TakeoverHealthTimer, 2000, nullptr) &&
        wpn->Start([this, hwnd, cookie](const SystemToastEvent& event) {
            {
                std::lock_guard lock(toastMutex);
                if (incomingToasts.size() >= 100) incomingToasts.pop_front();
                incomingToasts.push_back(event);
            }
            PostMessageW(hwnd, NotificationWakeMessage, cookie, 0);
        });
    if (!started || !bannerSuppressor->SetSuppressed(true)) {
        diag::Log("notifications", "takeover unavailable");
        StopTakeover();
        return;
    }
    options.notificationHistory->SetExternalTakeover(true);
}

void DynamicIslandSession::Impl::StopTakeover() {
    if (notificationWakeWindow) KillTimer(notificationWakeWindow, TakeoverHealthTimer);
    wpn.reset(); // WpnDbWatcher::Stop signals and joins before clearing the queue.
    lastWpnQqAt = 0;
    lastWpnWechatAt = 0;
    incomingToasts.clear();
    smoothHistory.clear();
    smooth.Dismiss(true);
    if (options.notificationHistory) options.notificationHistory->SetExternalTakeover(false);
    if (bannerSuppressor && !bannerSuppressor->SetSuppressed(false))
        diag::Log("notifications", "restore failed; recovery marker retained");
}

void DynamicIslandSession::Impl::DrainToasts() {
    if (!wpn) return;
    if (!wpn->Running()) {
        diag::Log("notifications", "reader stopped; restoring Windows notifications");
        StopTakeover();
        return;
    }
    std::deque<SystemToastEvent> batch;
    {
        std::lock_guard lock(toastMutex);
        batch.swap(incomingToasts);
    }
    if (!batch.empty()) diag::Log("notifications", "wpn-batch count=" + std::to_string(batch.size()));
    for (const auto& event : batch) {
        if (!wpn || stopped) break;
        const auto id = lume::text::Wide(event.appId);
        const bool qq = IsQQNotificationSource(id) || IsQQExecutablePath(id);
        const bool wechat = IsWeChatExecutablePath(id) || id == L"WeChat" || id == L"Weixin";
        const auto group = qq ? "qq" : wechat ? "wechat" : "system";
        IslandNotification notice{std::string(group) + ":" + std::to_string(event.id) + ":" + std::to_string(event.arrivalTime),
            event.title.empty() ? event.appName : event.title, event.body,
            {}, group, group};
        if (qq) {
            notice.shown = [this] { if (wpn) lastWpnQqAt = Now(); };
        } else if (wechat) {
            notice.shown = [this] { if (wpn) lastWpnWechatAt = Now(); };
        }
        RouteToast(qq || wechat ? NotificationCategory::InstantMessage : NotificationCategory::SystemApp,
                   std::move(notice), &event);
    }
}

bool DynamicIslandSession::Impl::RouteToast(NotificationCategory category,
    IslandNotification notice, const SystemToastEvent* systemEvent) {
    const auto receiver = !systemEvent && category == NotificationCategory::InstantMessage
        ? ReceiverIdentity(notice.id) : MessageIdentity{};
    // The receiver fills in localized text for content-free Shell flashes.
    // Only their attention key distinguishes them from real WeChat messages.
    if (receiver.created && notice.icon == "wechat" && notice.id.rfind("wechat:attention:", 0) == 0 &&
        lastWpnWechatAt && Now() - lastWpnWechatAt < 4000 && wpn && wpn->Running()) {
        diag::Log("notifications", "route target=none reason=duplicate-wpn shown=0");
        return true;
    }
    // QQ needs a matching WinRT identity to preserve distinct messages in a burst.
    if (receiver.id && notice.icon == "qq" && wpn && wpn->Running() && options.notificationHistory &&
        lastWpnQqAt && Now() - lastWpnQqAt < 8000) {
        const auto history = options.notificationHistory->Details();
        const auto* match = history ? history->Find(receiver.id) : nullptr;
        if (match && match->created == receiver.created &&
            (IsQQNotificationSource(match->appId) || IsQQExecutablePath(match->appId))) {
            diag::Log("notifications", "route target=none reason=duplicate-wpn shown=0");
            return true;
        }
    }
    RouteContext context;
    context.mode = BubbleMode(notificationPreferences.Snapshot().notificationBubbleMode);
    context.doNotDisturb = doNotDisturb;
    context.focusActive = options.focusActive && options.focusActive();
    context.islandEnabled = notificationsEnabled && window.Handle();
    const RECT anchor = options.notificationAnchor ? options.notificationAnchor() : RECT{};
    context.dockVisible = !IsRectEmpty(&anchor);
    auto monitor = context.dockVisible ? MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST)
        : MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTOPRIMARY);
    const bool panelOpen = PanelOpen(options);
    // An open panel owns the capsule. With no usable island it stays silent.
    const bool externalNotice = systemEvent || category == NotificationCategory::InstantMessage;
    if (panelOpen) context.mode = NotificationBubbleMode::Island;
    // Resolve the target before testing fullscreen: the Dock and island may be
    // on different monitors. Each island mirror also enforces its own gate.
    auto target = RouteNotification(category, context).target;
    if (target == PresentationTarget::DynamicIsland) {
        const auto state = window_layer::ReadContext();
        HMONITOR maximized = nullptr;
        bool usable = false;
        EachWindow([&](auto& island) {
            if (!island.Handle()) return;
            const auto displayMonitor = MonitorFromWindow(island.Handle(), MONITOR_DEFAULTTONEAREST);
            const auto displayArea = MonitorArea(displayMonitor);
            if (IsRectEmpty(&displayArea) || window_layer::IsMonitorFullscreenOrBorderless(displayArea, state)) return;
            // SyncNoticeLayer enables hideFullscreen for transient notices.
            // Blocked() then hides the island even for an ordinary maximized app.
            if (externalNotice && !panelOpen && window_layer::MaximizedOn(displayArea, state)) {
                maximized = displayMonitor;
                return;
            }
            usable = true;
        });
        if (!usable && maximized) {
            if (!context.dockVisible) monitor = maximized;
            context.islandEnabled = false;
            target = RouteNotification(category, context).target;
        } else context.fullscreenOrBorderless = !usable;
    }
    const auto area = MonitorArea(monitor);
    if (target == PresentationTarget::SmoothToast) {
        context.fullscreenOrBorderless = panelOpen || IsRectEmpty(&area) || window_layer::IsMonitorFullscreenOrBorderless(area);
    }
    const auto decision = RouteNotification(category, context);
    const auto report = [decision](bool shown) {
        diag::Log("notifications", std::string("route target=") + ToString(decision.target) +
            " reason=" + decision.reason + " shown=" + (shown ? "1" : "0"));
        return shown;
    };
    if (systemEvent && decision.recordHistory && options.notificationHistory) {
        options.notificationHistory->IngestExternalToast(dock_sources::SystemNote::FromToast(*systemEvent));
    }
    // Consume suppressed queue entries so they cannot replay when Focus ends.
    if (decision.target == PresentationTarget::None) {
        report(false);
        return !notice.requireImmediate;
    }
    if (systemEvent && systemEvent->asks && bannerSuppressor && !panelOpen && !NotificationContext().locked) {
        // Preserve the interactive OS buttons which cannot be represented
        // by a single click-to-open action.
        if (bannerSuppressor->AllowCurrentBanner()) {
            diag::Log("notifications", "route target=native reason=interactive shown=1");
            if (notice.shown) notice.shown();
            return true;
        }
    }
    if (decision.target == PresentationTarget::SmoothToast &&
        (options.verification || NotificationContext().locked || (notice.requireImmediate && smooth.IsActive())))
        return report(false);
    if (!smooth.IsActive()) smoothHistory.clear();
    if (systemEvent) {
        using Identity = dock_sources::SystemNotificationWatcher::Identity;
        const Identity key{static_cast<std::uint32_t>(systemEvent->id), systemEvent->arrivalTime};
        std::vector<Identity> opened;
        if (decision.target == PresentationTarget::SmoothToast) {
            // A burst can alternate between apps. Opening one sender must
            // leave the others in ClockPage, even when they share the pill.
            if (smoothHistory.size() >= dock_sources::SystemNotificationWatcher::HistoryLimit) smoothHistory.pop_front();
            smoothHistory.push_back({systemEvent->appId, key});
            for (const auto& entry : smoothHistory)
                if (entry.appId == systemEvent->appId) opened.push_back(entry.key);
        } else {
            opened.push_back(key);
        }
        std::function<void()> markRead;
        if (decision.recordHistory && options.notificationHistory)
            markRead = options.notificationHistory->DismissOnOpen(std::move(opened));
        notice.activate = [app = lume::text::Wide(systemEvent->appId), markRead = std::move(markRead)] {
            if (dock_sources::ActivateNotificationApp(app) && markRead) markRead();
        };
    }
    if (decision.target == PresentationTarget::DynamicIsland) {
        if (externalNotice) IdentifyIslandSender(notice, systemEvent, english);
        if (systemEvent) {
            const auto bitmap = [](const auto& bgra, unsigned width, unsigned height) -> std::shared_ptr<const WidgetBitmap> {
                if (!width || !height || width > 512 || height > 512 || bgra.size() != width * height * 4) return {};
                auto image = std::make_shared<WidgetBitmap>();
                image->width = width;
                image->height = height;
                image->pixels.resize(width * height);
                std::copy(bgra.begin(), bgra.end(), reinterpret_cast<unsigned char*>(image->pixels.data()));
                return image;
            };
            notice.appIcon = bitmap(systemEvent->appIconBgra, systemEvent->appIconWidth, systemEvent->appIconHeight);
            const bool appIconOnly = notice.icon == "wechat" && notice.appIcon;
            notice.faceIcon = appIconOnly ? nullptr : bitmap(systemEvent->faceBgra, systemEvent->faceWidth, systemEvent->faceHeight);
            notice.faceRound = systemEvent->faceRound;
        }
        // ShowNotification may only enqueue the capsule. Report actual
        // presentation when the island starts its display timer.
        notice.shown = [report, onShown = std::move(notice.shown)] {
            report(true);
            if (onShown) onShown();
        };
        bool accepted = false;
        EachWindow([&](auto& island) { accepted = island.ShowNotification(notice) || accepted; });
        if (!accepted) report(false);
        return accepted;
    }
    SmoothToastWindow::AnchorOptions placement;
    placement.hasAnchorRect = context.dockVisible;
    placement.anchorRect = anchor;
    placement.monitor = monitor;
    if (context.dockVisible) {
        placement.anchorAvailable = [this, monitor] {
            if (!options.notificationAnchor) return false;
            const auto current = options.notificationAnchor();
            return !IsRectEmpty(&current) && MonitorFromRect(&current, MONITOR_DEFAULTTONULL) == monitor;
        };
    }
    UINT dpiX = 0, dpiY = 0;
    if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) || !dpiX)
        dpiX = GetDpiForSystem();
    placement.scale = static_cast<float>(dpiX) / 96.f;
    if (!systemEvent) placement.dwellMs = notice.durationMs;
    smooth.SetMorphHostCallback(options.setStatusCapsuleSuppressed);
    smooth.SetSuppressionCheck([this, area] {
        return stopped || doNotDisturb || PanelOpen(options) ||
            (options.focusActive && options.focusActive()) ||
            window_layer::IsMonitorFullscreenOrBorderless(area);
    });
    // Closing a bubble leaves its ClockPage history intact. The host owns
    // the exit animation and dispatches at most one action per presentation.
    smooth.SetCallbacks(
        [this, activate = std::move(notice.activate)](const auto&) {
            smoothHistory.clear();
            if (activate) activate();
        },
        [this, dismiss = std::move(notice.dismiss)](const auto&) {
            smoothHistory.clear();
            if (dismiss) dismiss();
        });
    if (systemEvent) {
        const bool shown = smooth.Show(SmoothToastPayload{*systemEvent, notice.icon == "wechat"}, placement);
        if (!shown) smoothHistory.clear();
        if (shown && notice.shown) notice.shown();
        return report(shown);
    }
    SystemToastEvent event;
    if (category == NotificationCategory::InstantMessage) {
        const bool wechat = notice.icon == "wechat";
        event.id = receiver.id;
        event.arrivalTime = receiver.created;
        event.appId = wechat ? "WeChat" : "QQ";
        event.appName = MessageName(notice, english);
    } else {
        static const auto executable = [] {
            wchar_t path[MAX_PATH]{};
            const auto length = GetModuleFileNameW(nullptr, path, MAX_PATH);
            return length < MAX_PATH ? lume::text::Utf8({path, length}) : std::string{};
        }();
        event.appId = executable;
        event.appName = L"HaloDesk";
    }
    ResolveToastApp(event);
    event.title = std::move(notice.title);
    event.body = std::move(notice.body);
    return report(smooth.Show(SmoothToastPayload{event, notice.icon == "wechat"}, placement));
}

void DynamicIslandSession::NotifyTimerElapsed() {
    if (impl_->stopped || impl_->options.verification || impl_->NotificationContext().locked) return;
    impl_->PresentNotification({"dock-timer", impl_->english ? L"Timer finished" : L"计时结束", {}, {}, "timer"});
}
} // namespace lume::shell
