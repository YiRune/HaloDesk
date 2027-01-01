#include "platform/windows/dock/dock_desktop_layer.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/taskbar/explorer_taskbar.h"
#include "platform/windows/widget_ui/desktop_level.h"
#include <dwmapi.h>
#include <algorithm>
#include <cwchar>
#include <vector>

namespace lume::platform::windows {
namespace {
thread_local std::vector<DockDesktopLayer*> watchers;
bool OwnOverlay(HWND window) {
    // Do not exempt the whole process: Lume's management/music window must
    // cover the Dock just like a browser or game. Only desktop surfaces and
    // Dock panel window families are part of the Dock interaction.
    for (unsigned depth = 0; window && depth < 16; ++depth) {
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        if (pid != GetCurrentProcessId()) return false;
        if (desktop_level::IsDesktopWidget(window) || lume::window_ids::IsDockPanel(window) ||
            lume::window_ids::IsClass(window, L"HaloDeskSmoothToastWindow")) return true;
        if (const HWND owner = desktop_level::SurfaceOwner(window)) window = owner;
        else window = GetWindow(window, GW_OWNER);
    }
    return false;
}
bool ShellDesktop(HWND window, HWND host, DWORD shellPid) {
    if (window == host) return true;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (!shellPid || pid != shellPid) return false;
    wchar_t name[32]{};
    return GetClassNameW(window, name, 32) &&
           (wcscmp(name, L"WorkerW") == 0 || wcscmp(name, L"Progman") == 0);
}
// Explorer taskbars (primary or secondary) may momentarily fail
// window_layer::ShellSurface() when GetShellWindow() is unavailable during
// shell restart or taskbar restoration. Never treat them as normal apps.
bool ShellOrTaskbar(HWND window) {
    return window_layer::ShellSurface(window) || IsExplorerTaskbar(window);
}
// Ordinary applications cover a resident Dock through z-order, never SW_HIDE.
// Only the shared foreground fullscreen/exclusive policy suppresses its monitor.
bool TargetRect(HWND bar, const RECT* restBounds, RECT& out) {
    if (restBounds && !IsRectEmpty(restBounds)) { out = *restBounds; return true; }
    return bar && GetWindowRect(bar, &out) && !IsRectEmpty(&out);
}
bool TransientPopup(HWND window, LONG_PTR exStyle) {
    if ((exStyle & WS_EX_TOOLWINDOW) && !(exStyle & WS_EX_APPWINDOW)) return true;
    wchar_t name[64]{};
    if (!GetClassNameW(window, name, 64)) return false;
    for (const auto* popup : {
        L"#32768",
        L"SysShadow",
        L"tooltips_class32",
        L"LumeShellContextMenuOwner",
        L"TopLevelWindowForOverflowXamlIsland",
        L"NotifyIconOverflowWindow",
        L"ControlCenterWindow",
        L"Xaml_WindowedPopupClass",
    }) {
        if (wcscmp(name, popup) == 0) return true;
    }
    return false;
}
bool WindowBounds(HWND window, RECT& out) {
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &out, sizeof(out))) &&
        !IsRectEmpty(&out)) return true;
    return GetWindowRect(window, &out) && !IsRectEmpty(&out);
}
bool OrdinaryWindowFrame(DWORD style) {
    const bool hasWindowFrame = (style & WS_THICKFRAME) != 0 ||
                                (style & WS_CAPTION) == WS_CAPTION;
    return hasWindowFrame &&
           (!(style & WS_POPUP) || ((style & WS_THICKFRAME) && (style & WS_MAXIMIZEBOX)));
}
bool IgnoredOverlayOrPopup(HWND window, LONG_PTR exStyle) {
    if (((exStyle & WS_EX_TRANSPARENT) && (exStyle & (WS_EX_LAYERED | WS_EX_NOACTIVATE))) ||
        TransientPopup(window, exStyle)) return true;
    if (exStyle & WS_EX_LAYERED) {
        BYTE alpha = 255;
        DWORD flags = 0;
        if (GetLayeredWindowAttributes(window, nullptr, &alpha, &flags) && (flags & LWA_ALPHA) && alpha < 220)
            return true;
    }
    return false;
}
// Resolves the active foreground application window that governs unified Dock
// occlusion and fullscreen protection. Desktop, shell surfaces, own overlays,
// and passive transparent/popup windows do not occlude or fullscreen-block.
HWND ResolveForegroundApp(HWND host, DWORD shellPid) {
    if (desktop_level::DesktopForeground(host)) return nullptr;
    HWND fg = GetForegroundWindow();
    for (int hop = 0; fg && hop < 2; ++hop) {
        if (!IsWindowVisible(fg) || IsIconic(fg)) return nullptr;
        if (OwnOverlay(fg) || ShellDesktop(fg, host, shellPid) ||
            desktop_level::NotificationSink(fg) || ShellOrTaskbar(fg)) return nullptr;
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(fg, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return nullptr;
        const LONG_PTR exStyle = GetWindowLongPtrW(fg, GWL_EXSTYLE);
        if (!IgnoredOverlayOrPopup(fg, exStyle)) return fg;
        const HWND owner = GetAncestor(fg, GA_ROOTOWNER);
        if (!owner || owner == fg) return nullptr;
        fg = owner;
    }
    return nullptr;
}
// Unified foreground-based borderless fullscreen detection: only the active
// foreground application can fullscreen-block bottom-edge Dock summon, so
// Alt+Tabbing from a borderless game to a smaller non-maximized window
// immediately allows summoning the Dock.
bool ForegroundBorderlessFullscreenOn(const RECT& area) {
    const HMONITOR target = MonitorFromRect(&area, MONITOR_DEFAULTTONEAREST);
    if (!target) return false;
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(target, &info)) return false;
    const RECT& mon = info.rcMonitor;
    const HWND host = desktop_level::Host();
    DWORD shellPid = 0;
    GetWindowThreadProcessId(GetShellWindow(), &shellPid);
    const HWND fg = ResolveForegroundApp(host, shellPid);
    if (!fg) return false;
    RECT bounds{};
    if (!WindowBounds(fg, bounds)) return false;
    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(fg, GWL_STYLE));
    const bool coversMon = bounds.left <= mon.left + 2 && bounds.top <= mon.top + 2 &&
                           bounds.right >= mon.right - 2 && bounds.bottom >= mon.bottom - 2;
    return !OrdinaryWindowFrame(style) && coversMon;
}
bool FullscreenProtected(HWND bar, const RECT* restBounds = nullptr) {
    RECT area{};
    if (!TargetRect(bar, restBounds, area)) GetWindowRect(bar, &area);
    if (!window_layer::enabled) return false;
    if (window_layer::balancedIdle) return true;
    const auto ctx = window_layer::ReadContext();
    if (window_layer::contextReader) {
        if (ctx.allDisplays || ctx.exclusive) return true;
        return !IsRectEmpty(&area) &&
               std::any_of(ctx.fullscreen.begin(), ctx.fullscreen.end(),
                           [&](const RECT& display) { return window_layer::Intersects(area, display); });
    }
    if (ctx.allDisplays || ctx.exclusive) return true;
    return !IsRectEmpty(&area) && ForegroundBorderlessFullscreenOn(area);
}
enum class OverlapCheck { None, SmartHide, Notification };
bool WindowOverlapsDock(HWND window, const RECT& dockRect, HMONITOR target, OverlapCheck check) {
    RECT bounds{};
    if (!WindowBounds(window, bounds)) return false;
    RECT overlap{};
    const bool realOverlap = IntersectRect(&overlap, &bounds, &dockRect) != FALSE &&
                             (overlap.right - overlap.left) >= 1 &&
                             (overlap.bottom - overlap.top) >= 1;
    return realOverlap ||
           (check == OverlapCheck::SmartHide && IsZoomed(window) &&
            MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST) == target);
}
thread_local unsigned scanCount = 0;
struct DesktopScan {
    bool overlapped = false;
    HWND ceiling = nullptr;
};
DesktopScan ScanDesktop(HWND bar, HWND host, const RECT* restBounds, OverlapCheck check, bool checkCeiling) {
    DesktopScan out{};
    if (check == OverlapCheck::None && !checkCeiling) return out;
    DWORD shellPid = 0;
    GetWindowThreadProcessId(GetShellWindow(), &shellPid);
    RECT dockRect{};
    HMONITOR target = nullptr;
    if (check != OverlapCheck::None && bar && TargetRect(bar, restBounds, dockRect)) {
        target = MonitorFromRect(&dockRect, MONITOR_DEFAULTTONEAREST);
    }
    struct Search {
        HWND host = nullptr;
        DWORD shellPid = 0;
        bool desktop = false;
        OverlapCheck check = OverlapCheck::None;
        bool checkCeiling = false;
        RECT dockRect{};
        HMONITOR target = nullptr;
        HWND bar = nullptr;
        bool overlapped = false;
        HWND ceiling = nullptr;
    } search{host, shellPid, desktop_level::DesktopForeground(host),
             check, checkCeiling, dockRect, target, bar};
    ++scanCount;
    EnumWindows([](HWND window, LPARAM data) -> BOOL {
        auto& s = *reinterpret_cast<Search*>(data);
        // Only real overlap above the resident bar can hide a notification
        // anchor. Smart hide still anticipates maximized apps and restacking.
        if (s.check == OverlapCheck::Notification) {
            if (window == s.bar) return FALSE;
            DWORD pid = 0;
            GetWindowThreadProcessId(window, &pid);
            if (pid == GetCurrentProcessId()) return TRUE;
        }
        if (s.desktop && window == s.host) return FALSE;
        if (!IsWindowVisible(window) || IsIconic(window)) return TRUE;
        if (OwnOverlay(window) || ShellDesktop(window, s.host, s.shellPid) ||
            desktop_level::NotificationSink(window)) return TRUE;
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return TRUE;
        const LONG_PTR exStyle = GetWindowLongPtrW(window, GWL_EXSTYLE);
        if (s.target && !ShellOrTaskbar(window) && !IgnoredOverlayOrPopup(window, exStyle)) {
            if (WindowOverlapsDock(window, s.dockRect, s.target, s.check)) {
                // Any visible normal window overlapping the Dock triggers smart auto-hide
                // (not only the foreground window), preventing the Dock from ever appearing
                // half-buried behind a background window after Alt+Tab or launching a small app.
                s.overlapped = true;
                return FALSE;
            }
        }
        if (s.checkCeiling && !(exStyle & WS_EX_TOPMOST)) {
            RECT bounds{};
            if (GetWindowRect(window, &bounds) && !IsRectEmpty(&bounds)) {
                // EnumWindows visits top to bottom. The lowest normal application
                // (including its glass/owned popups) is the strict upper boundary.
                s.ceiling = window;
            }
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    out.overlapped = search.overlapped;
    out.ceiling = search.overlapped ? nullptr : search.ceiling;
    return out;
}
// Request the application ceiling on the first smart-hide probe as well.
// The overlap predicate, desktop stop point and early exit stay identical.
DesktopScan ScanRestack(HWND bar, HWND host, const RECT* rest, DockDesktopLayer::RestackScan& decision) {
    const HWND foreground = GetForegroundWindow();
    if (rest && decision.bar == bar && decision.host == host && decision.foreground == foreground &&
        EqualRect(&decision.rest, rest))
        return {decision.overlapped, decision.ceiling};
    const auto scan = ScanDesktop(bar, host, rest, OverlapCheck::SmartHide, true);
    if (rest) decision = {bar, host, foreground, scan.ceiling, *rest, scan.overlapped};
    return scan;
}
constexpr UINT Flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
bool DockVisual(HWND window, HWND icons, HWND bar) {
    if (!GetPropW(window, lume::window_ids::DisplayHostThreadProp)) return false;
    const auto owner = desktop_level::SurfaceOwner(window);
    return owner == icons || owner == bar;
}
HWND NextVisible(HWND window, HWND icons, HWND bar) {
    for (HWND below=GetWindow(window,GW_HWNDNEXT); below; below=GetWindow(below,GW_HWNDNEXT))
        if (IsWindowVisible(below) && !DockVisual(below, icons, bar)) return below;
    return nullptr;
}
bool OverlayAbove(HWND icons, HWND bar) {
    for (HWND window=GetWindow(icons,GW_HWNDPREV);window;window=GetWindow(window,GW_HWNDPREV))
        if (IsWindowVisible(window) && !(GetWindowLongPtrW(window,GWL_EXSTYLE)&WS_EX_TOPMOST) &&
            !DockVisual(window, icons, bar) && OwnOverlay(window)) return true;
    return false;
}
void Demote(HWND window) {
    if (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST) {
        desktop_level::PlacementScope placement(window);
        SetWindowPos(window, HWND_BOTTOM, 0, 0, 0, 0, Flags);
    }
}
}  // namespace

void DockDesktopLayer::Display(DisplayMode mode, HWND anchor) {
    if (!iconsDisplay_.id || !barDisplay_.id) return;
    if (window_layer::Suppressed(icons_) || window_layer::Suppressed(bar_)) mode = DisplayMode::Hidden;
    DesktopDisplayHost::SetGroupState(groupId_, ++displayEpoch_, mode, anchor);
}
bool DockDesktopLayer::Start(HWND icons, HWND bar, bool verification) {
    Stop();
    icons_ = icons;
    bar_ = bar;
    groupId_ = reinterpret_cast<std::uintptr_t>(icons);
    barDisplay_ = DesktopDisplayHost::Register(bar, DisplayBand::Dock, groupId_, 0);
    iconsDisplay_ = DesktopDisplayHost::Register(icons, DisplayBand::Dock, groupId_, 1);
    if (!barDisplay_.id || !iconsDisplay_.id) { Stop(); return false; }
    Display(DisplayMode::Hidden); // Place first checks fullscreen, SmartHide and the application ceiling.
    verification_ = verification;
    if (verification_) return true;
    watchers.push_back(this);
    constexpr DWORD ranges[][2]{{EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND},
        {EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND},
        {EVENT_OBJECT_DESTROY, EVENT_OBJECT_REORDER},
        {EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED},
        {EVENT_SYSTEM_MOVESIZESTART, EVENT_SYSTEM_MOVESIZEEND}};
    for (std::size_t i = 0; i < hooks_.size(); ++i)
        hooks_[i] = SetWinEventHook(ranges[i][0], ranges[i][1], nullptr, Event, 0, 0, WINEVENT_OUTOFCONTEXT);
    UpdateLocationHook(GetForegroundWindow());
    // The normal path is event-driven, with no per-frame window enumeration.
    // Keep a bounded fallback only if Windows could not install every hook.
    fallback_ = std::find(hooks_.begin(), hooks_.end(), nullptr) != hooks_.end();
    if (fallback_) SetTimer(icons_, FallbackTimer, 1500, nullptr);
    return true;
}
void DockDesktopLayer::Stop() {
    DesktopDisplayHost::Retire(iconsDisplay_);
    DesktopDisplayHost::Retire(barDisplay_);
    iconsDisplay_ = barDisplay_ = {};
    if (summoned_) Restore();
    if (icons_) window_layer::SetAboveApplications(icons_, false);
    if (bar_) window_layer::SetAboveApplications(bar_, false);
    for (auto& hook : hooks_) { if (hook) UnhookWinEvent(hook); hook = nullptr; }
    if (locationHook_) { UnhookWinEvent(locationHook_); locationHook_ = nullptr; }
    locationPid_ = 0;
    if (icons_) {
        KillTimer(icons_, FallbackTimer);
        KillTimer(icons_, LocationTimer);
        KillTimer(icons_, DragPollTimer);
    }
    watchers.erase(std::remove(watchers.begin(), watchers.end(), this), watchers.end());
    icons_ = bar_ = nullptr;
    restBounds_ = {};
    hasRestBounds_ = false;
    pending_ = locationPending_ = dragPolling_ = covered_ = fallback_ = summoned_ = false;
}
void DockDesktopLayer::SetRestBounds(const RECT& bounds) {
    restBounds_ = bounds;
    hasRestBounds_ = !IsRectEmpty(&bounds);
}
bool DockDesktopLayer::IsFullscreenProtected() const {
    if (!bar_) return false;
    const RECT* rest = hasRestBounds_ ? &restBounds_ : nullptr;
    return FullscreenProtected(bar_, rest);
}
unsigned DockDesktopLayer::ScanCountForTesting() { return scanCount; }
bool DockDesktopLayer::ShouldCover(RestackScan* decision) const {
    if (!bar_) return false;
    if (window_layer::balancedIdle) return true;
    const RECT* rest = hasRestBounds_ ? &restBounds_ : nullptr;
    if (FullscreenProtected(bar_, rest)) return true;
    if (smartHide_ && decision) return ScanRestack(bar_, desktop_level::Host(), rest, *decision).overlapped;
    return smartHide_ && ScanDesktop(bar_, desktop_level::Host(), rest, OverlapCheck::SmartHide, false).overlapped;
}
bool DockDesktopLayer::IsObscured() const {
    if (!bar_) return false;
    // RestoreDesktopLayer needs to see windows underneath a summoned Dock.
    if (covered_ || ShouldCover()) return true;
    if (smartHide_) return false; // ShouldCover already scanned for overlap.
    const RECT* rest = hasRestBounds_ ? &restBounds_ : nullptr;
    return ScanDesktop(bar_, desktop_level::Host(), rest, OverlapCheck::SmartHide, false).overlapped;
}
bool DockDesktopLayer::IsOverlappedByWindow() const {
    const RECT* rest = hasRestBounds_ ? &restBounds_ : nullptr;
    return bar_ && !summoned_ && ScanDesktop(bar_, desktop_level::Host(), rest, OverlapCheck::Notification, false).overlapped;
}
void DockDesktopLayer::SetSmartHide(bool enabled) {
    if (smartHide_ == enabled) return;
    smartHide_ = enabled;
    UpdateLocationHook(GetForegroundWindow());
    if (icons_ && bar_) Place();
}
// Scope EVENT_OBJECT_LOCATIONCHANGE to the active foreground window's thread
// instead of (0, 0): a global location hook receives every OBJID_CURSOR mouse
// move across the desktop and floods the UI thread queue (stalling WH_MOUSE_LL).
void DockDesktopLayer::UpdateLocationHook(HWND foreground) {
    if (verification_) return;
    if (!smartHide_ || summoned_ || !icons_) {
        if (locationHook_) { UnhookWinEvent(locationHook_); locationHook_ = nullptr; }
        locationPid_ = 0;
        StopDragPoll();
        return;
    }
    if (foreground) {
        const LONG_PTR ex = GetWindowLongPtrW(foreground, GWL_EXSTYLE);
        if (IgnoredOverlayOrPopup(foreground, ex)) {
            if (const HWND owner = GetAncestor(foreground, GA_ROOTOWNER); owner && owner != foreground)
                foreground = owner;
        }
    }
    if (!foreground) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(foreground, &pid);
    // Keep the existing process hook intact when focus briefly touches our own
    // overlays, the desktop host, or shell surfaces so dragging never goes blind.
    if (!pid || pid == GetCurrentProcessId() ||
        foreground == desktop_level::Host() || ShellOrTaskbar(foreground)) {
        return;
    }
    if (locationHook_ && pid == locationPid_) return;
    if (locationHook_) { UnhookWinEvent(locationHook_); locationHook_ = nullptr; }
    // Bind to the entire foreground process (tid = 0) so multi-threaded apps
    // (Chromium/Electron/Explorer) never miss EVENT_OBJECT_LOCATIONCHANGE.
    locationHook_ = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, Event,
                                    pid, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    locationPid_ = locationHook_ ? pid : 0;
}
void DockDesktopLayer::StartDragPoll() {
    if (!smartHide_ || summoned_ || !icons_ || dragPolling_) return;
    dragPolling_ = SetTimer(icons_, DragPollTimer, DragPollMs, nullptr) != 0;
}
void DockDesktopLayer::StopDragPoll() {
    if (dragPolling_ && icons_) KillTimer(icons_, DragPollTimer);
    dragPolling_ = false;
}
void DockDesktopLayer::DragPollTimerElapsed() {
    if (!smartHide_ || summoned_ || !icons_ || (GetAsyncKeyState(VK_LBUTTON) >= 0 && GetAsyncKeyState(VK_RBUTTON) >= 0)) {
        StopDragPoll();
        Request();
        return;
    }
    Request();
}
void DockDesktopLayer::Request() {
    if (locationPending_ && icons_) {
        KillTimer(icons_, LocationTimer);
        locationPending_ = false;
    }
    if (!pending_ && icons_ && (covered_ || IsWindowVisible(icons_) || IsWindowVisible(bar_) || window_layer::WantsDesktop(icons_)))
        pending_ = PostMessageW(icons_, Message, 0, 0) != FALSE;
}
void DockDesktopLayer::RequestDebounced() {
    if (pending_ || locationPending_ || !icons_) return;
    if (!(covered_ || IsWindowVisible(icons_) || IsWindowVisible(bar_) || window_layer::WantsDesktop(icons_))) return;
    locationPending_ = SetTimer(icons_, LocationTimer, LocationDebounceMs, nullptr) != 0;
}
void DockDesktopLayer::LocationTimerElapsed() {
    if (icons_) KillTimer(icons_, LocationTimer);
    locationPending_ = false;
    Request();
}
void CALLBACK DockDesktopLayer::Event(HWINEVENTHOOK hook, DWORD event, HWND window, LONG object,
                                      LONG child, DWORD, DWORD) {
    // The shared watcher handles the desktop container's reorder for all
    // residents, including this pair. A standalone Dock has only this hook.
    if (desktop_level::detail::DesktopReorder(event, window, object, child)) {
        if (!desktop_level::Watcher::WatchesReorders())
            desktop_level::detail::RepairRaisedHost(desktop_level::Host());
        return;
    }
    if (event == EVENT_OBJECT_LOCATIONCHANGE) {
        if (object != OBJID_WINDOW || child != CHILDID_SELF) return;
        if (!window || !IsWindow(window) || window == GetDesktopWindow() || GetAncestor(window, GA_ROOT) != window) return;
        if (!IsWindowVisible(window) || IsIconic(window) || ShellOrTaskbar(window)) return;
        if (OwnOverlay(window)) return;
        bool hasTarget = false;
        for (auto* watcher : watchers)
            if (watcher->smartHide_ && !watcher->summoned_ && watcher->locationHook_ == hook) {
                hasTarget = true;
                break;
            }
        if (!hasTarget) return;
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return;
        for (auto* watcher : watchers)
            if (watcher->smartHide_ && !watcher->summoned_ && watcher->locationHook_ == hook)
                watcher->RequestDebounced();
        return;
    }
    if (event == EVENT_SYSTEM_MOVESIZESTART) {
        if (window && IsWindow(window) && !OwnOverlay(window)) {
            for (auto* watcher : watchers)
                if (std::find(watcher->hooks_.begin(), watcher->hooks_.end(), hook) != watcher->hooks_.end()) {
                    watcher->UpdateLocationHook(window);
                    watcher->StartDragPoll();
                    watcher->Request();
                }
        }
        return;
    }
    if (event == EVENT_SYSTEM_MOVESIZEEND) {
        for (auto* watcher : watchers)
            if (std::find(watcher->hooks_.begin(), watcher->hooks_.end(), hook) != watcher->hooks_.end()) {
                watcher->StopDragPoll();
                watcher->Request();
            }
        return;
    }
    if (event == EVENT_SYSTEM_FOREGROUND) {
        for (auto* watcher : watchers)
            if (std::find(watcher->hooks_.begin(), watcher->hooks_.end(), hook) != watcher->hooks_.end())
                watcher->UpdateLocationHook(window);
        if (window && OwnOverlay(window)) {
            // The launchpad (or a widget) taking the foreground does not move any
            // application. A restack here enumerated every window mid-opening and
            // cost the launchpad's first frames; the next real change still lands.
            return;
        }
    } else if (event >= EVENT_OBJECT_CREATE) {
        if (object != OBJID_WINDOW || child != CHILDID_SELF) return;
        if (IsWindow(window) && window != GetDesktopWindow() && GetAncestor(window, GA_ROOT) != window) return;
        if (OwnOverlay(window)) return;  // our own placements cannot feed back
        if (event != EVENT_OBJECT_DESTROY && IsWindow(window) && ShellOrTaskbar(window)) {
            if (window_layer::ShellDesktop(window) && !desktop_level::Watcher::WatchesReorders())
                desktop_level::detail::RepairRaisedHost(desktop_level::Host());
            return;
        }
    }
    const bool highFreqObject = event == EVENT_OBJECT_REORDER;
    for (auto* watcher : watchers)
        if (std::find(watcher->hooks_.begin(), watcher->hooks_.end(), hook) != watcher->hooks_.end()) {
            if (highFreqObject) watcher->RequestDebounced();
            else watcher->Request();
        }
}
void DockDesktopLayer::Place(bool allowHide) {
    RestackScan decision;
    Place(allowHide, decision);
}
void DockDesktopLayer::Place(bool allowHide, RestackScan& decision) {
    if (!icons_ || !bar_) return;
    if (summoned_ && !summonFullscreenBypass_ && FullscreenProtected(bar_, hasRestBounds_ ? &restBounds_ : nullptr)) {
        Restore();
        return;
    }
    if (summoned_) {
        covered_ = false;
        KillTimer(icons_, FallbackTimer);
        KillTimer(icons_, LocationTimer);
        locationPending_ = false;
        if (retractingBehindTaskbar_) {
            desktop_level::KeepOwnedGlassBelow(bar_);
            return;
        }
        window_layer::SetAboveApplications(icons_, true);
        window_layer::SetAboveApplications(bar_, true);
        // Do not re-push an already-topmost summoned Dock to the very top of
        // HWND_TOPMOST: newer topmost popups (system tray overflow and tray
        // icon right-click menus) must stay above the Dock.
        const bool alreadyTopmost = IsWindowVisible(bar_) && IsWindowVisible(icons_) &&
            (GetWindowLongPtrW(bar_, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0 &&
            (GetWindowLongPtrW(icons_, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
        if (!alreadyTopmost) {
            for (const HWND window : {bar_, icons_}) {
                desktop_level::PlacementScope placement(window);
                SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, Flags | SWP_SHOWWINDOW);
            }
        }
        Display(DisplayMode::Summoned, bar_);
        desktop_level::KeepOwnedGlassBelow(bar_);
        return;
    }
    if(window_layer::balancedIdle) {
        // The shared foreground watcher resumes every display. An invisible
        // Dock needs neither its own recovery timer nor a desktop Z-order scan.
        KillTimer(icons_,FallbackTimer);
        covered_=true;
        Display(DisplayMode::Hidden);
        window_layer::SetAboveApplications(icons_, false);
        window_layer::SetAboveApplications(bar_, false);
        window_layer::Apply(icons_);
        window_layer::Apply(bar_);
        return;
    }
    // The bar follows the icon root, including its minimized state. Its
    // application ceiling and visibility are restored as the same pair below.
    const HWND host = desktop_level::Host();
    if ((IsIconic(icons_) || IsIconic(bar_)) && desktop_level::DesktopForeground(host) &&
        !window_layer::Suppressed(icons_)) {
        decision = {}; // Restoring an input window can change Z-order.
        if (IsIconic(icons_)) ShowWindow(icons_, SW_SHOWNOACTIVATE);
        if (IsIconic(bar_)) ShowWindow(bar_, SW_SHOWNOACTIVATE);
    }
    const RECT* rest = hasRestBounds_ ? &restBounds_ : nullptr;
    const bool fullscreen = window_layer::Suppressed(icons_) || window_layer::Suppressed(bar_) || FullscreenProtected(bar_, rest);
    const DesktopScan scan = fullscreen ? DesktopScan{} :
        smartHide_ ? ScanRestack(bar_, host, rest, decision) :
                     ScanDesktop(bar_, host, rest, OverlapCheck::None, true);
    const bool covered = fullscreen || (allowHide && scan.overlapped);
    if (smartHide_ && !locationHook_) UpdateLocationHook(GetForegroundWindow());
    if (covered != covered_) {
        covered_ = covered;
        // Recheck while protected or auto-hidden so a missed event cannot leave it stuck.
        if (covered_) SetTimer(icons_, FallbackTimer, 250, nullptr);
        else if (fallback_) SetTimer(icons_, FallbackTimer, 1500, nullptr);
        else KillTimer(icons_, FallbackTimer);
    }
    const HWND ceiling = covered_ ? nullptr : scan.ceiling;
    if (covered_) Display(DisplayMode::Hidden);
    // Explorer destroys many child/IME HWNDs while navigating. A queued
    // destroy event no longer tells us whether its HWND was a top-level app.
    // Reconcile real changes, but never move an already-correct Dock pair:
    // moving its UI-owned bar makes the worker-owned glass follow later.
    if (!covered_ && host && IsWindowVisible(icons_) && IsWindowVisible(bar_) &&
        !IsIconic(icons_) && !IsIconic(bar_) &&
        !(GetWindowLongPtrW(icons_,GWL_EXSTYLE)&WS_EX_TOPMOST) &&
        !(GetWindowLongPtrW(bar_,GWL_EXSTYLE)&WS_EX_TOPMOST) &&
        NextVisible(icons_,icons_,bar_)==bar_ && desktop_level::Above(bar_,host) &&
        (!ceiling || desktop_level::Above(ceiling,icons_)) && !OverlayAbove(icons_,bar_)) {
        Display(DisplayMode::Desktop, bar_);
        const HWND below=NextVisible(bar_,icons_,bar_);
        if (!below || desktop_level::SurfaceOwner(below)!=bar_)
            desktop_level::KeepOwnedGlassBelow(bar_);
        return;
    }
    // The post-placement animation check must see any changes caused by moving the pair.
    decision = {};
    // Show or hide only when visibility changes; even an unchanged show can
    // cause Windows to reorder owned input-method windows.
    for (const HWND window : {icons_, bar_}) {
        if ((IsWindowVisible(window)!=FALSE)==!covered_) continue;
        desktop_level::PlacementScope placement(window);
        SetWindowPos(window, nullptr, 0, 0, 0, 0, Flags | SWP_NOZORDER | (covered_ ? SWP_HIDEWINDOW : SWP_SHOWWINDOW));
    }
    if (covered_) return;
    Demote(icons_);
    Demote(bar_);
    // A raised/rebuilding Explorer host may be above applications. In that
    // inconsistent state prefer being covered by the desktop over covering an
    // application. Missing hosts likewise fall back to the bottom, never TOP.
    HWND anchor = ceiling ? ceiling : (host ? HWND_TOP : HWND_BOTTOM);
    // While the desktop is shown (Win+D, taskbar corner) Explorer holds the
    // foreground and Windows ignores HWND_TOP from this background process:
    // insert right after the window above the desktop host instead.
    if (!ceiling && host && desktop_level::DesktopForeground(host)) {
        HWND above = GetWindow(host, GW_HWNDPREV);
        while (above && (above == icons_ || above == bar_ || desktop_level::InDesktopLayer(above)))
            above = GetWindow(above, GW_HWNDPREV);
        // Inserting after a topmost taskbar/overlay promotes an unowned
        // window into its topmost band. The next idle sweep then demotes
        // icons and bar separately, briefly leaving the glass above icons,
        // before promoting them again. Stay in the normal band instead.
        if (above && !(GetWindowLongPtrW(above, GWL_EXSTYLE) & WS_EX_TOPMOST)) anchor = above;
        // Only topmost windows (the island, the taskbar) above the raised
        // desktop: HWND_TOP would be ignored and the Dock would stay under it.
        // Join the shared placement anchor at the top of the normal band.
        else if (const HWND sibling = desktop_level::desktopPlacementAnchor.AboveHost(host)) anchor = sibling;
    }
    // When lowering the group below an application, move the background and
    // its worker-owned glass first. Lowering icons first exposes the glass
    // above them until the later calls finish (and can capture the icons).
    // Raising the group retains the opposite order below: icons, bar, glass.
    if (anchor != HWND_TOP && anchor != HWND_BOTTOM && desktop_level::Above(icons_, anchor)) {
        desktop_level::PlacementScope placement(bar_);
        if (SetWindowPos(bar_, anchor, 0, 0, 0, 0, Flags))
            desktop_level::KeepOwnedGlassBelow(bar_);
    }
    {
        desktop_level::PlacementScope placement(icons_);
        UINT flags = Flags;
        if ((ceiling && desktop_level::Above(ceiling, icons_) &&
             (!host || desktop_level::Above(icons_, host))) ||
            (anchor == HWND_TOP && (!GetWindow(icons_, GW_HWNDPREV) ||
             (GetWindowLongPtrW(GetWindow(icons_, GW_HWNDPREV), GWL_EXSTYLE) & WS_EX_TOPMOST))))
            flags |= SWP_NOZORDER;
        // RequestPlacement retries a refused protected anchor against the
        // desktop host. Visibility was already reconciled above.
        desktop_level::RequestPlacement(icons_,anchor,flags,host);
    }
    {
        desktop_level::PlacementScope placement(bar_);
        SetWindowPos(bar_, icons_, 0, 0, 0, 0, Flags);
    }
    // The lower input is now below the application ceiling. Use it as the
    // final insertion point before the worker rebinds both visuals to Explorer.
    Display(DisplayMode::Desktop, bar_);
    desktop_level::KeepOwnedGlassBelow(bar_);
}
void DockDesktopLayer::PlaceBehindTaskbar() {
    if (!icons_ || !bar_ || !summoned_) return;
    const RECT* rest = hasRestBounds_ ? &restBounds_ : nullptr;
    RECT dockRect{};
    if (!TargetRect(bar_, rest, dockRect)) return;
    const HMONITOR target = MonitorFromRect(&dockRect, MONITOR_DEFAULTTONEAREST);
    if (!target) return;
    struct FindTray { HMONITOR target; HWND tray; } search{target, nullptr};
    EnumWindows([](HWND w, LPARAM data) -> BOOL {
        auto& s = *reinterpret_cast<FindTray*>(data);
        if (!IsWindowVisible(w) || !IsExplorerTaskbar(w)) return TRUE;
        if (MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST) == s.target) {
            s.tray = w;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    if (!search.tray) return;
    retractingBehindTaskbar_ = true;
    // Tuck the retracting Dock directly under the resident taskbar (still above
    // normal apps) so it slides smoothly behind taskbars of any height.
    {
        desktop_level::PlacementScope placement(icons_);
        SetWindowPos(icons_, search.tray, 0, 0, 0, 0, Flags);
    }
    {
        desktop_level::PlacementScope placement(bar_);
        SetWindowPos(bar_, icons_, 0, 0, 0, 0, Flags);
    }
    Display(DisplayMode::BehindTray, search.tray);
    desktop_level::KeepOwnedGlassBelow(bar_);
}
bool DockDesktopLayer::Summon(bool allowFullscreen) {
    if (!icons_ || !bar_) return false;
    if (allowFullscreen) {
        if (!window_layer::SetFullscreenBypass(icons_, true)) return false;
        if (!window_layer::SetFullscreenBypass(bar_, true)) {
            window_layer::SetFullscreenBypass(icons_, false);
            return false;
        }
    } else if (FullscreenProtected(bar_, hasRestBounds_ ? &restBounds_ : nullptr)) {
        return false;
    }
    const bool wasBehindTray = retractingBehindTaskbar_;
    summonFullscreenBypass_ = allowFullscreen;
    retractingBehindTaskbar_ = false;
    summoned_ = true;
    covered_ = false;
    UpdateLocationHook(nullptr);
    KillTimer(icons_, FallbackTimer);
    window_layer::SetAboveApplications(icons_, true);
    window_layer::SetAboveApplications(bar_, true);
    bool ok = true;
    if (wasBehindTray || !IsWindowVisible(bar_) || !IsWindowVisible(icons_) || !(GetWindowLongPtrW(bar_, GWL_EXSTYLE) & WS_EX_TOPMOST) ||
        !(GetWindowLongPtrW(icons_, GWL_EXSTYLE) & WS_EX_TOPMOST)) {
        for (const HWND window : {bar_, icons_}) {
            desktop_level::PlacementScope placement(window);
            ok = SetWindowPos(window, HWND_TOPMOST, 0, 0, 0, 0, Flags | SWP_SHOWWINDOW) != FALSE && ok;
        }
    }
    if (!ok) { Restore(); return false; }
    Display(DisplayMode::Summoned, bar_);
    desktop_level::KeepOwnedGlassBelow(bar_);
    return true;
}
void DockDesktopLayer::Restore() {
    summoned_ = false;
    retractingBehindTaskbar_ = false;
    if (summonFullscreenBypass_) {
        if (bar_) window_layer::SetFullscreenBypass(bar_, false);
        if (icons_) window_layer::SetFullscreenBypass(icons_, false);
        summonFullscreenBypass_ = false;
    }
    if (icons_) window_layer::SetAboveApplications(icons_, false);
    if (bar_) window_layer::SetAboveApplications(bar_, false);
    UpdateLocationHook(GetForegroundWindow());
    Place();
}
}  // namespace lume::platform::windows
