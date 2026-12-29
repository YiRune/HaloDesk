// Adapted from Smooth crates/shell/src/surface.rs, overlay.rs, views/quick.rs.
// Copyright 2026 Smooth contributors, GPL-3.0-only. Ported 2026-12-26.
#include "platform/windows/control_center/quick_panel_impl.h"
#include "platform/windows/control_center/qq_tray_wake.h"

namespace lume::platform::windows::control_center {
using namespace quick_panel_internal;

namespace {
extern "C" MenuStep hd_tray_menu_step(HWND input, bool settled, bool iconGone);
bool NativeMenuWindow(HWND window) {
    wchar_t name[64]{};
    return GetClassNameW(window, name, ARRAYSIZE(name)) &&
        (wcscmp(name, L"#32768") == 0 || wcscmp(name, L"Xaml_WindowedPopupClass") == 0);
}
bool VisibleWindowBounds(HWND root, RECT& out) {
    if (!root || !IsWindowVisible(root) || IsIconic(root)) return false;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(root, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return false;
    const auto extended = GetWindowLongPtrW(root, GWL_EXSTYLE);
    if (extended & WS_EX_LAYERED) {
        BYTE alpha = 255;
        DWORD flags = 0;
        if (GetLayeredWindowAttributes(root, nullptr, &alpha, &flags) && (flags & LWA_ALPHA) && alpha < 8)
            return false;
    }
    RECT raw{};
    if (!GetWindowRect(root, &raw) || IsRectEmpty(&raw)) return false;
    RECT visible = raw;
    RECT frame{};
    if (SUCCEEDED(DwmGetWindowAttribute(root, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof(frame))) &&
        !IsRectEmpty(&frame)) {
        RECT clipped{};
        if (IntersectRect(&clipped, &visible, &frame)) visible = clipped;
    }
    RECT rgn{};
    const int rgnType = GetWindowRgnBox(root, &rgn);
    if (rgnType != ERROR && rgnType != NULLREGION && !IsRectEmpty(&rgn)) {
        OffsetRect(&rgn, raw.left, raw.top);
        RECT clipped{};
        if (IntersectRect(&clipped, &visible, &rgn)) visible = clipped;
    }
    if (IsRectEmpty(&visible)) return false;
    out = visible;
    return true;
}

bool IsWindowOnAnyMonitor(const RECT& bounds) {
    if (bounds.right - bounds.left <= 2 || bounds.bottom - bounds.top <= 2) return false;
    return MonitorFromRect(&bounds, MONITOR_DEFAULTTONULL) != nullptr;
}

bool HasPerPixelAlphaSurface(HWND root) {
    const auto extended = GetWindowLongPtrW(root, GWL_EXSTYLE);
    if (extended & WS_EX_NOREDIRECTIONBITMAP) return true;
    if (!(extended & WS_EX_LAYERED)) return false;
    BYTE alpha = 255;
    DWORD flags = 0;
    // SetLayeredWindowAttributes returns TRUE; UpdateLayeredWindow (per-pixel alpha) returns FALSE.
    return !GetLayeredWindowAttributes(root, nullptr, &alpha, &flags) || (flags & LWA_COLORKEY) != 0;
}

bool IsFramelessCaption(HWND root, const RECT& windowBounds) {
    RECT client{};
    if (!GetClientRect(root, &client)) return false;
    const LONG winH = windowBounds.bottom - windowBounds.top;
    const LONG cliH = client.bottom - client.top;
    return winH > 0 && winH - cliH <= 4;
}

bool IsPreviewWindowStyle(HWND root, LONG_PTR style, LONG_PTR extended, const RECT& bounds) {
    if ((style & WS_CHILD) || IsZoomed(root)) return false;
    // Click-through shadow/overlay HWNDs are never the interactive preview.
    if (extended & WS_EX_TRANSPARENT) return false;
    const bool resizableOrMax = (style & (WS_THICKFRAME | WS_MAXIMIZEBOX)) != 0;
    if ((extended & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) && !resizableOrMax) return true;
    if (resizableOrMax) return false;
    const bool hasCaption = (style & WS_CAPTION) == WS_CAPTION;
    // Frameless non-resizable surfaces (including ordinary WS_EX_APPWINDOW
    // without WS_EX_TOPMOST) qualify as tray previews during an active hover.
    if (!hasCaption) return true;
    // Some frameworks keep WS_CAPTION for DWM shadow on non-resizable
    // frameless flyouts while stripping the title bar or marking them topmost.
    return (extended & WS_EX_TOPMOST) != 0 || IsFramelessCaption(root, bounds);
}

bool IsCompactPreviewBounds(const RECT& bounds, unsigned scale) {
    const LONG w = bounds.right - bounds.left;
    const LONG h = bounds.bottom - bounds.top;
    if (w <= 2 || h <= 2) return false;
    const LONG maxW = MulDiv(560, static_cast<int>(scale), 96);
    const LONG maxH = MulDiv(600, static_cast<int>(scale), 96);
    if (w > maxW || h > maxH) return false;
    if (const HMONITOR mon = MonitorFromRect(&bounds, MONITOR_DEFAULTTONULL)) {
        MONITORINFO info{sizeof(info)};
        if (GetMonitorInfoW(mon, &info)) {
            const LONG workW = info.rcWork.right - info.rcWork.left;
            const LONG workH = info.rcWork.bottom - info.rcWork.top;
            if (workW > 0 && workH > 0 &&
                static_cast<long long>(w) * h * 100 > static_cast<long long>(workW) * workH * 45)
                return false;
        }
    }
    return true;
}
}  // namespace

namespace quick_panel_internal {
// A value means hide the panel before dispatching this action. A normal
// single click can open the owner's unread card even with hover disabled.
std::optional<TrayClick> HideAndOpenTrayAction(const PanelView& view, const TrayItem& item, TrayClick click) {
    if ((view.page != Page::Background && !(view.page == Page::Main && view.embedTray)) || !item.registration ||
        (click != TrayClick::Left && click != TrayClick::Double)) return std::nullopt;
    const auto owner = tray_preview::OwnerOf(item.program);
    if (owner != tray_preview::Owner::QQ && owner != tray_preview::Owner::WeChat) return std::nullopt;
    // Explorer's InvokePattern performs the default action on Left and ignores Double.
    return item.registration & explorer_tray::TokenFlag ? TrayClick::Left : TrayClick::Double;
}

// Some applications host the tray icon and the UI in separate processes.
// Require the owner PID, an explicit owner link or an exact executable path.
bool TrayOwner(HWND window, DWORD process, DWORD pid, const std::wstring& program) {
    if (!process) return false;
    if (process == pid) return true;
    DWORD owner = 0;
    if (const auto parent = GetWindow(window, GW_OWNER)) GetWindowThreadProcessId(parent, &owner);
    if (pid && owner == pid) return true;
    return !program.empty() && _wcsicmp(program.c_str(), dock_sources::ExecutablePathForPid(process).c_str()) == 0;
}

bool IsPointOnPopupSurface(HWND popup, HWND under, POINT cursor, unsigned scale,
                           bool overPanel, bool overOtherTrayIcon) {
    if (!popup) return false;
    RECT visible{};
    if (!VisibleWindowBounds(popup, visible) || !PtInRect(&visible, cursor)) return false;

    // Protect real child controls (e.g. an in-preview Ignore/Action button).
    if (under && under != popup && IsChild(popup, under) && IsWindowVisible(under)) {
        RECT childRect{};
        if (GetWindowRect(under, &childRect) && PtInRect(&childRect, cursor)) {
            const bool strictlySmaller = childRect.left > visible.left || childRect.right < visible.right ||
                                         childRect.top > visible.top || childRect.bottom < visible.bottom;
            if (strictlySmaller) return true;
        }
    }

    // Cross-process WindowFromPoint skips WM_NCHITTEST. Query the top-level
    // popup (never a STATIC child) so HTTRANSPARENT/HTNOWHERE shadows do not
    // trap the hover.
    DWORD_PTR hitResult = HTCLIENT;
    if (SendMessageTimeoutW(popup, WM_NCHITTEST, 0,
                            MAKELPARAM(static_cast<short>(cursor.x), static_cast<short>(cursor.y)),
                            SMTO_ABORTIFHUNG | SMTO_BLOCK, 15, &hitResult)) {
        const auto code = static_cast<LRESULT>(hitResult);
        if (code == HTNOWHERE || code == HTTRANSPARENT || code == HTERROR) return false;
    }

    // Frameless per-pixel-alpha surfaces often bake a translucent drop shadow
    // inside GetWindowRect. When the pointer enters that outer shadow band
    // over another tray icon or the panel background, treat it as outside.
    if (overOtherTrayIcon || overPanel) {
        const auto style = GetWindowLongPtrW(popup, GWL_STYLE);
        const auto extended = GetWindowLongPtrW(popup, GWL_EXSTYLE);
        // A layered tool may use constant alpha and still paint a shadow.
        // Give only a narrow edge to another icon, never the child above.
        const bool perPixel = HasPerPixelAlphaSurface(popup);
        if ((perPixel && tray_preview::HasShadowRim(style, extended)) ||
            (overOtherTrayIcon && tray_preview::LayeredToolRim(style, extended))) {
            const LONG w = visible.right - visible.left;
            const LONG h = visible.bottom - visible.top;
            const LONG maxBand = MulDiv(!perPixel ? 8 : overOtherTrayIcon ? 28 : 20, static_cast<int>(scale), 96);
            const LONG band = std::min<LONG>(maxBand, std::min(w, h) / 4);
            const LONG edgeDist = std::min({cursor.x - visible.left, visible.right - 1 - cursor.x,
                                            cursor.y - visible.top, visible.bottom - 1 - cursor.y});
            if (band > 0 && edgeDist < band) return false;
        }
    }
    return true;
}

bool TrayFlyout::Matches(HWND window) const {
    if (!token || (!pid && !contextMenu) || !window) return false;
    window = GetAncestor(window, GA_ROOT);
    RECT bounds{};
    if (!window || std::find(existing.begin(), existing.end(), window) != existing.end()) return false;
    if (!VisibleWindowBounds(window, bounds) || !IsWindowOnAnyMonitor(bounds)) return false;
    const auto style = GetWindowLongPtrW(window, GWL_STYLE);
    const auto extended = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (contextMenu) {
        if ((style & WS_CHILD) || (!(style & WS_POPUP) && !(extended & WS_EX_TOOLWINDOW)) ||
            HasApplicationFrame(style, extended)) return false;
    } else {
        if (!IsPreviewWindowStyle(window, style, extended, bounds) ||
            !IsCompactPreviewBounds(bounds, scale)) return false;
    }
    RECT overlap{};
    if (!IntersectRect(&overlap, &bounds, &vicinity)) return false;
    DWORD process = 0;
    if (!GetWindowThreadProcessId(window, &process)) return false;
    if (!(window == popup && process == popupPid) && !TrayOwner(window, process, pid, program)) {
        // UI Automation may have no callback owner. Only associate a new
        // system menu near the click, never an arbitrary app window.
        if (!contextMenu || pid || !NativeMenuWindow(window)) return false;
    }
    return true;
}

bool TrayFlyout::Track(HWND window) {
    if (!Matches(window)) return false;
    const auto root = GetAncestor(window, GA_ROOT);
    if (root != popup) {
        popup = root;
        popupPid = 0;
        if (popup) GetWindowThreadProcessId(popup, &popupPid);
    }
    return popup != nullptr;
}

void TrayFlyout::Begin(const TrayItem& item, POINT at, unsigned dpiScale, const std::vector<HWND>& reusable) {
    token = item.registration;
    pid = item.pid;
    program = item.program;
    point = at;
    scale = std::max(1u, dpiScale);
    started = GetTickCount64();
    const auto margin = MulDiv(160, static_cast<int>(scale), 96);
    vicinity = {at.x - margin, at.y - margin, at.x + margin, at.y + margin};
    existing.clear();
    struct SnapshotContext {
        TrayFlyout* self;
        const std::vector<HWND>* reusable;
    } ctx{this, &reusable};
    EnumWindows([](HWND window, LPARAM context) -> BOOL {
        auto& s = *reinterpret_cast<SnapshotContext*>(context);
        auto& self = *s.self;
        if (self.contextMenu) {
            if (self.Matches(window)) self.existing.push_back(window);
            return TRUE;
        }
        if (!IsWindowVisible(window)) return TRUE;
        if (std::find(s.reusable->begin(), s.reusable->end(), window) != s.reusable->end()) return TRUE;
        // Record pre-existing minimized or genuinely visible on-monitor windows.
        // Cached offscreen, 0x0, cloaked, or zero-alpha preview HWNDs remain eligible.
        if (IsIconic(window)) {
            self.existing.push_back(window);
            return TRUE;
        }
        RECT visible{};
        if (VisibleWindowBounds(window, visible) && IsWindowOnAnyMonitor(visible))
            self.existing.push_back(window);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
}

void TrayFlyout::FindPopup() {
    if (popup && Matches(popup)) return;
    popup = nullptr;
    popupPid = 0;
    EnumWindows([](HWND window, LPARAM context) -> BOOL {
        auto& self = *reinterpret_cast<TrayFlyout*>(context);
        return !self.Track(window);
    }, reinterpret_cast<LPARAM>(this));
}

bool RetiringPreview::Alive(ULONGLONG now) const {
    if (!popup || !popupPid || now - since >= TrayRetiringTtlMs) return false;
    RECT bounds{};
    if (!VisibleWindowBounds(popup, bounds)) return false;
    DWORD process = 0;
    return GetWindowThreadProcessId(popup, &process) && process == popupPid;
}

bool RetiringPreview::Owns(HWND window) const {
    return window && exclusion && (*exclusion)(GetAncestor(window, GA_ROOT));
}

bool TrayHoverSession::Active() const { return phase != Phase::Idle && phase != Phase::Closing; }

bool TrayHoverSession::Closing() const { return phase == Phase::Closing; }

POINT TrayHoverSession::CallbackPoint(POINT actual) const { return {actual.x, actual.y + hoverOffsetY}; }

void TrayHoverSession::Enter(Phase next, ULONGLONG now) {
    if (phase == next) return;
    phase = next;
    phaseSince = now;
}

void TrayHoverSession::PublishBroadExclusion() {
    lockedToPopup = false;
    // Copy only immutable identity and pre-existing windows. Never touch
    // mutable panel state from the Dock telemetry thread.
    exclusion = dock_sources::ExcludeTrayPreview([before = TrayFlyout(*this)](HWND window) {
        return before.Matches(window);
    });
}

void TrayHoverSession::LockExclusionToPopup() {
    if (!popup || !popupPid || lockedToPopup) return;
    lockedToPopup = true;
    // Once identified, exclude only this HWND+PID so clicking inside the
    // preview to open a real window never masks that new task, and the
    // preview stays excluded even if it drops TOPMOST while fading out.
    exclusion = dock_sources::ExcludeTrayPreview([held = popup, owner = popupPid](HWND window) {
        if (!window || window != held) return false;
        RECT bounds{};
        if (!VisibleWindowBounds(window, bounds)) return false;
        DWORD process = 0;
        return GetWindowThreadProcessId(window, &process) && process == owner;
    });
}

void TrayHoverSession::Prepare(const TrayItem& item, POINT at, unsigned dpiScale, const std::vector<HWND>& reusable) {
    Begin(item, at, dpiScale, reusable);
    owner = tray_preview::OwnerOf(program);
    lastMove = started;
    nextProbe = 0;
    PublishBroadExclusion();
}

bool TrayHoverSession::TrackAndLock(HWND window) {
    const HWND previous = popup;
    if (!Track(window)) return false;
    if (previous != popup) lockedToPopup = false;
    LockExclusionToPopup();
    return true;
}

void TrayHoverSession::FindPopupAndLock() {
    // A known preview can lose TOPMOST or move out of the vicinity while
    // fading. Keep its exact identity through Close, even when parked.
    if (lockedToPopup && popup && exclusion && (*exclusion)(popup)) return;
    lockedToPopup = false;
    FindPopup();
    if (popup) LockExclusionToPopup();
}

bool TrayHoverSession::Owns(HWND window) const {
    if (!window) return false;
    const HWND root = GetAncestor(window, GA_ROOT);
    if (!root) return false;
    if (exclusion && (*exclusion)(root)) return true;
    return Active() && Matches(root);
}

bool TrayHoverSession::CrossingToPreview(POINT cursor, POINT origin, unsigned dpiScale) const {
    if (phase == Phase::Preview || !popup) return false;
    RECT bounds{};
    if (!VisibleWindowBounds(popup, bounds)) return false;
    const auto distance = [&bounds](POINT p) {
        const double x = static_cast<double>(p.x - std::clamp(p.x, bounds.left, bounds.right));
        const double y = static_cast<double>(p.y - std::clamp(p.y, bounds.top, bounds.bottom));
        return x * x + y * y;
    };
    const auto pad = MulDiv(6, static_cast<int>(dpiScale), 96);
    const auto current = distance(cursor);
    return current <= static_cast<double>(pad) * pad || (cursor.x == origin.x && cursor.y == origin.y) ||
        current < distance(origin);
}

}  // namespace quick_panel_internal

bool QuickPanel::Impl::TrayLaunch::Match(HWND next) {
    if (target) return next == target;
    // Tool windows (including native tray popups) have their own
    // dismissal rules, even when hosted by the same application.
    if (!next || (GetWindowLongPtrW(next, GWL_EXSTYLE) & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE))) return false;
    DWORD process = 0;
    GetWindowThreadProcessId(next, &process);
    if (!TrayOwner(next, process, pid, program)) return false;
    target = next;
    return true;
}

bool QuickPanel::Impl::ShowsTray() const {
    return view.page == Page::Background || (view.page == Page::Main && view.embedTray);
}

bool QuickPanel::Impl::TrayNoticesChanged(const DockSnapshot& snapshot) const {
    return !std::equal(trayNotices.begin(), trayNotices.end(), snapshot.trayNotices.begin(),
                       snapshot.trayNotices.end(), [](const auto& a, const auto& b) { return a.id == b.id; });
}

void QuickPanel::Impl::EnterTray() {
    KillTimer(hwnd, TrayInventory);
    if (!ShowsTray()) {
        KillTimer(hwnd, TrayRefresh);
        trayPending = false;
        EndClick();
        EndTrayLaunch();
        view.devices.tray.clear();
        return;
    }
    tray.RefreshExplorer();
    view.devices.tray = tray.Read(anchor.order);
    ProjectTrayNotices(view.devices.tray, trayNotices);
    trayPending = false;
    // Only while the page is open. Some programs never send the proxy
    // a registration, even when Explorer receives updates and deletions.
    SetTimer(hwnd, TrayInventory, 2500, nullptr);
}

void QuickPanel::Impl::RefreshTray() {
    if (!open || !ShowsTray() || GetCapture() == hwnd) return;
    trayPending = false;
    KillTimer(hwnd, TrayRefresh);
    auto items = tray.Read(anchor.order);
    if (firstClick.token && std::none_of(items.begin(), items.end(), [this](const auto& icon) {
            return icon.registration == firstClick.token;
        })) {
        ExpireClick();
        if (!open) return;
    }
    ProjectTrayNotices(items, trayNotices);
    const auto& previous = view.devices.tray;
    if (!std::equal(previous.begin(), previous.end(), items.begin(), items.end(),
                    [](const auto& a, const auto& b) { return a.SameIdentity(b); })) {
        // A different application's registration can change while the
        // pointer is in the popup. Its owner is the token, not the slot.
        const bool retained = flyout.token && std::any_of(items.begin(), items.end(), [this](const auto& item) {
            return item.registration == flyout.token && item.pid == flyout.pid;
        });
        // An icon arriving elsewhere must not cancel the dwell timer under
        // a stationary pointer. Never transfer that timer to a new owner.
        const auto index = view.hovered.index;
        const bool sameHover = view.hovered.command == Cmd::Tray && index < previous.size() &&
            index < items.size() && previous[index].SameIdentity(items[index]);
        if (!sameHover) {
            CancelTip(retained);
            if (view.hovered.command == Cmd::Tray) view.hovered = {};
        } else if (previous[index].label != items[index].label ||
                   previous[index].hoverText != items[index].hoverText) RefreshHoveredTip();
        if (keyFocus.command == Cmd::Tray) keyFocus = {};
    } else if (view.hovered.command == Cmd::Tray && view.hovered.index < items.size()) {
        const auto index = view.hovered.index;
        if (previous[index].label != items[index].label || previous[index].hoverText != items[index].hoverText)
            RefreshHoveredTip();
    }
    const bool countChanged = previous.size() != items.size();
    view.devices.tray = std::move(items);
    // TrackOwner may have stopped polling while the app was foreground.
    // Wake the same menu timer on removal, without recursively refreshing.
    if (trackingMenu && !menuWindow.popup && !menuExit.started &&
        TrayMenuExit::Missing(view.devices.tray, menuWindow.token))
        SetTimer(hwnd, TrayMenu, 1, nullptr);
    view.embedTrayRow = std::min(view.embedTrayRow, view.EmbedTrayMaxRow());
    if (countChanged && view.page == Page::Main) {
        // Publish the new geometry and hit map together, before another pointer message.
        if (view.Height() != geometry.panel.height) ResetInteraction();
        if (!Paint()) Hide();
    } else Invalidate();
}

void QuickPanel::Impl::RefreshHoveredTip() {
    if (tipShown && view.hovered.command == Cmd::Tray && !trackingMenu)
        SetTimer(hwnd, TrayTip, TrayTipSwitchMs, nullptr);
}

void QuickPanel::Impl::PruneRetiring(ULONGLONG now) {
    retiring.erase(std::remove_if(retiring.begin(), retiring.end(),
        [now](const RetiringPreview& entry) { return !entry.Alive(now); }), retiring.end());
}

bool QuickPanel::Impl::IsRetiringWindow(HWND window) const {
    if (!window) return false;
    const HWND root = GetAncestor(window, GA_ROOT);
    return std::any_of(retiring.begin(), retiring.end(),
        [root](const RetiringPreview& entry) { return entry.Owns(root); });
}

std::uint64_t QuickPanel::Impl::DepartingRegistration(HWND window) const {
    if (!window) return 0;
    const HWND root = GetAncestor(window, GA_ROOT);
    if (flyout.Closing() && flyout.popup == root && flyout.Owns(root)) return flyout.token;
    // A rapid return may have reclaimed the exact HWND. Only this live
    // registration can interact with it again.
    for (const auto& entry : retiring) {
        if (entry.popup != root || !entry.Owns(root)) continue;
        if (flyout.Active() && entry.token == flyout.token && flyout.Owns(root)) return 0;
        return entry.token;
    }
    return 0;
}

bool QuickPanel::Impl::DepartingPreview(HWND window) const { return DepartingRegistration(window) != 0; }

bool QuickPanel::Impl::DepartingRim(HWND window, POINT cursor) const {
    return DepartingPreview(window) &&
        !IsPointOnPopupSurface(GetAncestor(window, GA_ROOT), window, cursor, dpi, true, true);
}

void QuickPanel::Impl::RetireCurrentFlyout(ULONGLONG now) {
    if (!flyout.popup || !flyout.popupPid) return;
    flyout.LockExclusionToPopup();
    if (!flyout.exclusion) return;
    retiring.erase(std::remove_if(retiring.begin(), retiring.end(),
        [hwndPopup = flyout.popup](const RetiringPreview& entry) { return entry.popup == hwndPopup; }),
        retiring.end());
    retiring.push_back({flyout.token, flyout.popup, flyout.popupPid, now,
                        std::move(flyout.exclusion), flyout.hidePosted});
    if (retiring.size() > 4) retiring.erase(retiring.begin());
}

bool QuickPanel::Impl::WatchEvery(UINT ms) {
    if (!hwnd) return false;
    if (hoverInterval == ms) return true;
    if (!SetTimer(hwnd, TrayHoverWatch, ms, nullptr)) return false;
    hoverInterval = ms;
    return true;
}

void QuickPanel::Impl::UpdateHoverTimer() {
    if (flyout.Active() || flyout.Closing()) return;
    if (trayFocusLostAt && open && WatchEvery(32)) return;
    if (!retiring.empty() && WatchEvery(250)) return;
    if (hoverInterval && hwnd) KillTimer(hwnd, TrayHoverWatch);
    hoverInterval = 0;
}

void QuickPanel::Impl::ResetFlyout(bool clearRetiring) {
    flyout = {};
    if (clearRetiring) {
        retiring.clear();
        trayFocusLostAt = 0;
    }
    UpdateHoverTimer();
}

void QuickPanel::Impl::StopFlyout(bool observeExit) {
    const auto now = GetTickCount64();
    if (flyout.Active()) {
        const HWND established = flyout.lockedToPopup ? flyout.popup : nullptr;
        flyout.FindPopupAndLock();
        flyout.Enter(HoverPhase::Closing, now);
        const bool sent = tray.Hover(flyout.token, TrayHover::Close, {});
        if (sent && established && established == flyout.popup &&
            flyout.owner == tray_preview::Owner::QQ && flyout.lockedToPopup &&
            flyout.pid && flyout.popupPid == flyout.pid && flyout.Matches(flyout.popup))
            flyout.closingQQCard = flyout.popup;
    }
    if (flyout.token && !trackingMenu && !firstClick.token) tray.ClearAnchor();
    if (!flyout.Closing()) {
        ResetFlyout();
        return;
    }
    if (!observeExit && !flyout.popup) {
        ResetFlyout();
        return;
    }
    if (!WatchEvery(24)) {
        RetireCurrentFlyout(now);
        ResetFlyout();
    }
}

bool QuickPanel::Impl::AwaitExit(bool returning) {
    if (!flyout.Closing()) return false;
    const auto now = GetTickCount64();
    if (!flyout.popup) {
        flyout.FindPopupAndLock();
        if (flyout.popup && !returning) {
            tray.Hover(flyout.token, TrayHover::Close, {});
        }
    }
    RECT bounds{};
    const bool visiblePopup = flyout.popup && flyout.Owns(flyout.popup) &&
                              VisibleWindowBounds(flyout.popup, bounds);
    if (tray_preview::AwaitClose(now - flyout.phaseSince, flyout.popup != nullptr,
                                visiblePopup && IsWindowOnAnyMonitor(bounds), returning)) {
        WatchEvery(24);
        return true;
    }
    if (visiblePopup) RetireCurrentFlyout(now);
    ResetFlyout();
    return false;
}

void QuickPanel::Impl::RetireQQCard(const TrayItem& next, POINT cursor, ULONGLONG now) {
    if (!flyout.closingQQCard || !next.pid || next.registration == flyout.token ||
        !tray_preview::ShouldRetireQQ(now - flyout.phaseSince, tray_preview::OwnerOf(next.program))) return;
    // One attempt per Close. Never touch an unrelated window or a card
    // first discovered after departure, even for a same-path process.
    const HWND card = flyout.closingQQCard;
    const auto foreground = GetForegroundWindow();
    if (card != flyout.popup || !flyout.Owns(card) || !flyout.Matches(card) ||
        firstClick.token || trayLaunch.watching || (foreground != hwnd && foreground != visual)) return;
    const auto source = tray.Describe(flyout.token);
    const auto target = tray.Describe(next.registration);
    if (source.pid != flyout.pid || source.registration != flyout.token ||
        target.pid != next.pid || target.registration != next.registration ||
        _wcsicmp(target.program.c_str(), next.program.c_str()) ||
        _wcsicmp(source.program.c_str(), flyout.program.c_str()) ||
        _wcsicmp(source.program.c_str(), dock_sources::ExecutablePathForPid(source.pid).c_str())) return;
    POINT latest{};
    const auto under = SamplePointer(latest);
    if ((under != hwnd && under != visual) || latest.x != cursor.x || latest.y != cursor.y ||
        GetForegroundWindow() != foreground || GetTickCount64() - flyout.phaseSince >= 224) return;
    flyout.closingQQCard = nullptr;
    flyout.hidePosted = tray_preview::HideQQCard(card, source.pid, flyout.iconCenter, latest, dpi);
}

void QuickPanel::Impl::CancelTip(bool moving) {
    if (hwnd) KillTimer(hwnd, TrayTip);
    flyout.pending = 0;
    if (tipShown && hwnd && open && visible) SetTimer(hwnd, Settle, reduced ? 1 : 160, nullptr);
    tipShown = false;
    if (!moving) StopFlyout(!open);
    else if (flyout.Active() && !WatchEvery(16)) StopFlyout();
}

const TrayItem* QuickPanel::Impl::HoveredIcon() const {
    if (!open || !visible || !ShowsTray() || drag.Started() || trackingMenu || GetCapture() == hwnd ||
        view.hovered.command != Cmd::Tray || view.hovered.index >= view.devices.tray.size()) return nullptr;
    return &view.devices.tray[view.hovered.index];
}

void QuickPanel::Impl::TextTip() {
    if (surface.ShowTip(view, view.hovered)) {
        tipShown = true;
        SetTimer(hwnd, Settle, reduced ? 1 : 260, nullptr);
    }
}

HWND QuickPanel::Impl::SamplePointer(POINT& cursor) const {
    if (anchor.trayPointerWindow) {
        cursor = trayPointer;
        return anchor.trayPointerWindow(cursor);
    }
    if (!GetCursorPos(&cursor)) return nullptr;
    return WindowFromPoint(cursor);
}

void QuickPanel::Impl::ShowTrayTip() {
    KillTimer(hwnd, TrayTip);
    if (open && visible && view.page == Page::Main && GetCapture() != hwnd &&
        (view.hovered.command == Cmd::Displays || view.hovered.command == Cmd::Mixer)) {
        TextTip();
        return;
    }
    const auto* item = HoveredIcon();
    if (!item) return;
    POINT cursor{};
    const HWND under = SamplePointer(cursor);
    bool onIcon = false;
    if (PtInRect(&destination, cursor) && (under == hwnd || under == visual || DepartingRim(under, cursor))) {
        auto [lx, ly] = Local(cursor);
        onIcon = surface.Hit(lx, ly) == view.hovered;
    }
    if (!onIcon) return;
    if (AllowsTrayHoverPreview()) {
        if (flyout.Active() && flyout.token == item->registration) {
            flyout.Enter(HoverPhase::Icon, GetTickCount64());
            if (!flyout.popup) TextTip();
            return;
        }
        if (flyout.Active()) StopFlyout(true);
        // Returning to A before B opened reuses A without waiting for its
        // asynchronous close. No pending B callback may fire afterwards.
        if (AwaitExit(flyout.token == item->registration && flyout.pid == item->pid)) {
            flyout.pending = item->registration;
            WatchEvery(24);
            return;
        }
        if (item->pid) {
            std::vector<HWND> reusable;
            for (auto& entry : retiring) {
                if (entry.token != item->registration || !entry.popup) continue;
                reusable.push_back(entry.popup);
                if (entry.hidePosted && entry.popupPid == item->pid && entry.Owns(entry.popup) &&
                    GetTickCount64() - entry.since < 500) {
                    flyout.reclaimedCard = entry.popup;
                    entry.hidePosted = false;
                }
            }
            flyout.Prepare(*item, trayPointer, dpi, reusable);
            SetTrayAnchor(*item, view.hovered, nullptr, &flyout);
            // Keep the old exact exclusion while Move may create a different
            // HWND. RetireCurrentFlyout deduplicates a reused window on exit.
            const auto callbackPoint = flyout.CallbackPoint(trayPointer);
            if (tray.Hover(flyout.token, TrayHover::Move, callbackPoint)) {
                flyout.Enter(HoverPhase::Icon, flyout.started);
                tray.Hover(flyout.token, TrayHover::Open, callbackPoint);
                flyout.FindPopupAndLock();
                if (WatchEvery(flyout.popup ? 80 : 16)) return;
            }
            StopFlyout();
        }
    }
    if (!tipShown) TextTip();
}

bool QuickPanel::Impl::HandoffToFlyout(HWND next) {
    if (!open || !AllowsTrayHoverPreview() || trackingMenu || GetCapture() == hwnd) return false;
    if (DepartingPreview(next)) {
        // A delayed activation must not rebind the current hover to the
        // previous owner, nor keep resetting the focus-loss deadline.
        if (!trayFocusLostAt) trayFocusLostAt = GetTickCount64();
        return WatchEvery(16);
    }
    if (!flyout.Active()) return false;
    // Cross-thread activation can precede the new HWND becoming visible.
    // An already visible, unrelated window still dismisses immediately.
    if (next && IsWindowVisible(next) && !flyout.TrackAndLock(next)) return false;
    trayFocusLostAt = GetTickCount64();
    return WatchEvery(16);
}

void QuickPanel::Impl::WatchFlyout() {
    if (!AllowsTrayHoverPreview()) {
        UpdateHoverTimer();
        return;
    }
    const auto now = GetTickCount64();
    PruneRetiring(now);

    POINT cursor{};
    const HWND under = open && ShowsTray() ? SamplePointer(cursor) : nullptr;
    const bool overPanel = open && ShowsTray() && PtInRect(&destination, cursor) != FALSE;
    Target panelHit{};
    if (overPanel) {
        auto [lx, ly] = Local(cursor);
        panelHit = surface.Hit(lx, ly);
    }
    const TrayItem* panelTrayItem = (overPanel && panelHit.command == Cmd::Tray &&
                                     panelHit.index < view.devices.tray.size())
                                        ? &view.devices.tray[panelHit.index]
                                        : nullptr;

    const bool departing = overPanel && DepartingRim(under, cursor);
    const bool onPanelWindow = under == hwnd || under == visual || departing;
    // A fading preview can receive all pointer messages. Re-sample the
    // actual cell beneath it, including a reversal while Close is pending.
    const bool sameIcon = panelTrayItem && panelTrayItem->registration == flyout.token;
    const bool coveredSwitch = departing && !sameIcon && !firstClick.token && now >= trayLaunch.until;
    if (panelTrayItem && onPanelWindow && !trackingMenu && !drag.Started() && GetCapture() != hwnd &&
        ((flyout.Closing() && (flyout.pending || coveredSwitch)) || (departing && flyout.Active() && sameIcon))) {
        if (!(view.hovered == panelHit)) {
            view.hovered = panelHit;
            surface.Input(Feedback::Hover, view.Place(panelHit));
        }
        trayPointer = cursor;
        if (flyout.Closing()) flyout.pending = panelTrayItem->registration;
    }
    const auto* item = HoveredIcon();
    const bool overOtherTrayIcon = flyout.Active() && panelTrayItem &&
                                   panelTrayItem->registration != flyout.token;

    bool overPopup = false;
    bool onCurrentIcon = flyout.Active() && item && item->registration == flyout.token &&
                         onPanelWindow && panelHit == view.hovered;
    if (flyout.Active() && !onCurrentIcon && under && !onPanelWindow) {
        const bool isOwnedPopup =
            (flyout.popup && GetAncestor(under, GA_ROOT) == flyout.popup && flyout.Owns(under)) ||
            flyout.TrackAndLock(under);
        if (isOwnedPopup) {
            if (IsPointOnPopupSurface(flyout.popup, under, cursor, dpi, overPanel, overOtherTrayIcon)) {
                overPopup = true;
            } else if (panelTrayItem && panelTrayItem->registration == flyout.token) {
                // Transparent border/shadow of the preview fell over its own icon.
                onCurrentIcon = true;
            }
        }
    }

    // A may retain foreground after Close while B is already open. Only
    // a fresh hit on another registration can sustain that handoff.
    if (trayFocusLostAt) {
        auto active = GetForegroundWindow();
        if (!active) active = GetActiveWindow();
        const auto departingToken = DepartingRegistration(active);
        const bool otherIcon = under && item && panelTrayItem == item &&
            item->registration != departingToken &&
            (onCurrentIcon || (flyout.Closing() && flyout.pending == item->registration && onPanelWindow));
        const bool otherPreview = flyout.Active() && flyout.token != departingToken && overPopup;
        const bool liveHandoff = departingToken && (otherIcon || otherPreview) &&
            !drag.Started() && GetCapture() != hwnd;
        const bool pointerKeepingPreview = flyout.Active() &&
            (overPopup || onCurrentIcon || flyout.phase == HoverPhase::Crossing);
        if (!open || active == hwnd || trackingMenu || trayLaunch.watching) {
            trayFocusLostAt = 0;
        } else if (liveHandoff) {
            // Don't drop the identity after five seconds of legitimate use
            // of B. Only the exact foreground preview can renew this lease.
            for (auto& old : retiring)
                if (old.token == departingToken && old.popup == active) old.since = now;
            trayFocusLostAt = now;
        } else if (pointerKeepingPreview && !departingToken &&
                   (flyout.Owns(active) || !active || !IsWindowVisible(active))) {
            trayFocusLostAt = now;
        } else if (now - trayFocusLostAt >= 320) {
            Close(true);
            return;
        }
    }

    if (flyout.Closing()) {
        const auto pending = flyout.pending;
        const bool returning = item && pending == flyout.token && item->registration == pending &&
                               item->pid == flyout.pid && onPanelWindow && panelHit == view.hovered;
        if (!returning && pending && item && item == panelTrayItem && item->registration == pending &&
            (under == hwnd || under == visual)) RetireQQCard(*item, cursor, now);
        if (AwaitExit(returning) || !pending) return;
        const auto* next = HoveredIcon();
        if (next && next->registration == pending) ShowTrayTip();
        return;
    }
    if (!flyout.Active()) {
        UpdateHoverTimer();
        return;
    }

    const auto elapsed = now - flyout.started;
    if (item && !onCurrentIcon && item->registration == flyout.token) {
        view.hovered = {};
        surface.Input(Feedback::Hover);
        if (!overPopup && overOtherTrayIcon) {
            view.hovered = panelHit;
            trayPointer = cursor;
            surface.Input(Feedback::Hover, view.Place(panelHit));
            StopFlyout(true);
            if (flyout.Closing()) {
                flyout.pending = panelTrayItem->registration;
                WatchEvery(24);
            } else {
                SetTimer(hwnd, TrayTip, panelTrayItem->pid ? TrayNativeDwellMs : TrayTipDelayMs, nullptr);
            }
            return;
        }
        CancelTip(true);
        if (!flyout.Active()) return;
    }

    if (flyout.popup) {
        RECT bounds{};
        if (!VisibleWindowBounds(flyout.popup, bounds)) {
            flyout.popup = nullptr;
            flyout.popupPid = 0;
            flyout.PublishBroadExclusion();
        }
    }
    if (!flyout.popup && (now >= flyout.nextProbe || !onCurrentIcon)) {
        flyout.FindPopupAndLock();
        flyout.nextProbe = now + (elapsed < 400 ? 16 : elapsed < 1000 ? 120 : 500);
    }
    // A queued hide can land just after A -> B -> A. Only refresh the
    // reclaimed registration once, and only while it is still hovered.
    if (flyout.reclaimedCard && (!onCurrentIcon || elapsed >= 500 ||
        !IsWindowVisible(flyout.reclaimedCard))) {
        const auto reclaimed = std::exchange(flyout.reclaimedCard, nullptr);
        DWORD pid = 0;
        if (onCurrentIcon && elapsed < 500 && !flyout.popup && !IsWindowVisible(reclaimed) &&
            GetWindowThreadProcessId(reclaimed, &pid) && pid == flyout.pid &&
            tray.Hover(flyout.token, TrayHover::Move, cursor))
            tray.Hover(flyout.token, TrayHover::Open, cursor);
    }
    if (flyout.popup && tipShown) {
        surface.Input(Feedback::Hover);
        if (onCurrentIcon) surface.Input(Feedback::Hover, view.Place(view.hovered));
        tipShown = false;
        SetTimer(hwnd, Settle, reduced ? 1 : 160, nullptr);
    }

    if (overPopup) {
        flyout.Enter(HoverPhase::Preview, now);
        WatchEvery(24);
    } else if (onCurrentIcon) {
        flyout.Enter(HoverPhase::Icon, now);
        if (!flyout.popup && !tipShown && elapsed >= 155) TextTip();
        WatchEvery(flyout.popup || elapsed >= 400 ? 80 : 16);
    } else if (overOtherTrayIcon) {
        view.hovered = panelHit;
        trayPointer = cursor;
        surface.Input(Feedback::Hover, view.Place(panelHit));
        StopFlyout(true);
        if (flyout.Closing()) {
            flyout.pending = panelTrayItem->registration;
            WatchEvery(24);
        } else {
            SetTimer(hwnd, TrayTip, panelTrayItem->pid ? TrayNativeDwellMs : TrayTipDelayMs, nullptr);
        }
    } else if (flyout.CrossingToPreview(cursor, trayPointer, dpi)) {
        flyout.Enter(HoverPhase::Crossing, now);
        if (now - flyout.phaseSince < TrayCrossingGraceMs) WatchEvery(16);
        else StopFlyout(true);
    } else {
        StopFlyout(true);
    }
}

void QuickPanel::Impl::EndTrayMenu() {
    if (trackingMenu) {
        KillTimer(hwnd, TrayMenu);
        tray.ClearAnchor();
        menuWindow = {};
    }
    trackingMenu = false;
    menuExit = {};
}

void QuickPanel::Impl::CheckTrayMenu(bool timer) {
    if (!trackingMenu || !open) return;
    // A pending poll owns the deadline. Avoid resolving focus halfway
    // through a WM_CANCELMODE / WM_ACTIVATE sequence.
    if (!timer && menuExit.started) return;
    const auto now = GetTickCount64();
    const auto elapsed = now - menuWindow.started;
    const bool popupClosed = menuWindow.popup != nullptr;
    if (popupClosed) {
        if (menuWindow.Matches(menuWindow.popup)) return;
        menuWindow.popup = nullptr;
    }
    // A late or non-activating menu needs an initial discovery window.
    // Once an observed popup disappears its own exit deadline takes over.
    const bool findingPopup = !popupClosed && !menuExit.started && elapsed < 950;
    if (findingPopup && !timer) return;
    if (popupClosed || findingPopup) {
        menuWindow.FindPopup();
        if (menuWindow.popup) {
            menuExit = {};
            SetTimer(hwnd, TrayMenu, 160, nullptr);
            return;
        }
    }
    const auto token = menuWindow.token;
    const bool explorer = (token & explorer_tray::TokenFlag) != 0;
    const bool settled = timer && menuExit.Settled(now);
    // Describe checks exactly one live registration, even if its owner is
    // still running. UIA refreshes asynchronously and posts TrayChanged;
    // the normal inventory timer is suspended while a menu is tracked.
    bool gone = false;
    if (explorer) {
        if (timer || popupClosed) tray.RefreshExplorer();
        gone = settled ? TrayMenuExit::Missing(tray.Read({}), token)
                       : TrayMenuExit::Missing(view.devices.tray, token);
    } else {
        gone = !tray.Describe(token).registration;
    }
    if (findingPopup && !gone) {
        SetTimer(hwnd, TrayMenu, elapsed < 180 ? 48 : 150, nullptr);
        return;
    }
    if (gone && !timer) {
        SetTimer(hwnd, TrayMenu, 1, nullptr);
        return;
    }
    const auto step = explorer ? TrayMenuExit::Explorer(GetForegroundWindow() == hwnd, settled, gone)
                               : hd_tray_menu_step(hwnd, settled, gone);
    if (step == MenuStep::TrackOwner && settled) {
        // A live owner can keep focus after invoking a command. Resume
        // tracking on the next foreground change without an idle timer.
        KillTimer(hwnd, TrayMenu);
        menuExit = {};
        return;
    }
    if (step == MenuStep::TrackOwner && !timer && !popupClosed) return;
    if (step == MenuStep::KeepWaiting || step == MenuStep::WaitForExit || step == MenuStep::TrackOwner) {
        // Do not sample the mouse button that dismissed the menu. Only a
        // still-live registration elsewhere at the deadline is a click-away.
        if (menuExit.Begin(now)) SetTimer(hwnd, TrayMenu, TrayMenuExit::PollMs, nullptr);
        return;
    }
    EndTrayMenu();
    if (step == MenuStep::Close) {
        Close(true);
    } else if (step == MenuStep::Restore || gone) {
        if (GetForegroundWindow() != hwnd && !SetForegroundWindow(hwnd) && open && IsWindowVisible(hwnd))
            SwitchToThisWindow(hwnd, TRUE);
        tray.RefreshExplorer();
        RefreshTray();
    }
}

namespace {
RECT TrayCellBounds(const PanelView& view, Target target, const RECT& destination, unsigned dpi) {
    const auto* spot = view.Find(target);
    if (!spot) return {};
    // Scroll clipping affects the hit area, but the full square tray
    // cell remains the owner's anchor even at the edge of the viewport.
    auto cell = *spot;
    auto& r = cell.bounds;
    if (r.height < r.width) {
        if (r.y <= view.body.y + .01f) r.y -= r.width - r.height;
        r.height = r.width;
    }
    return cell.ScreenRect(destination, dpi);
}

// Like notification activation, focus a known visible/minimized main window
// directly. Leave hidden windows and ambiguous identities to the tray owner.
bool FocusChatWindow(const TrayItem& item) {
    struct Search {
        DWORD pid;
        tray_preview::Owner owner;
        HWND main = nullptr;
    } search{item.pid, tray_preview::OwnerOf(item.program)};
    EnumWindows([](HWND window, LPARAM context) -> BOOL {
        auto& s = *reinterpret_cast<Search*>(context);
        DWORD pid = 0;
        if (!GetWindowThreadProcessId(window, &pid) || pid != s.pid ||
            !IsWindowVisible(window) || !IsWindowEnabled(window) || GetWindow(window, GW_OWNER)) return TRUE;
        const auto style = GetWindowLongPtrW(window, GWL_STYLE);
        const auto ex = GetWindowLongPtrW(window, GWL_EXSTYLE);
        if (!(style & (WS_THICKFRAME | WS_MAXIMIZEBOX)) ||
            (ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT)) ||
            qq_wake::IsPreview(window)) return TRUE;
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)
            return TRUE;
        wchar_t title[32]{};
        if (!GetWindowTextW(window, title, ARRAYSIZE(title))) return TRUE;
        if (s.owner == tray_preview::Owner::QQ ? _wcsicmp(title, L"QQ") && _wcsicmp(title, L"NTQQ")
            : wcscmp(title, L"微信") && _wcsicmp(title, L"WeChat") && _wcsicmp(title, L"Weixin")) return TRUE;
        if (s.main) { s.main = nullptr; return FALSE; }
        s.main = window;
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    DWORD pid = 0;
    if (!search.main || !GetWindowThreadProcessId(search.main, &pid) || pid != item.pid) return false;
    if (IsIconic(search.main)) ShowWindowAsync(search.main, SW_RESTORE);
    return SetForegroundWindow(search.main) || GetForegroundWindow() == search.main;
}
}  // namespace

void QuickPanel::Impl::SetTrayAnchor(const TrayItem& item, Target target, POINT* menuPoint, TrayHoverSession* hover) {
    RECT bounds = TrayCellBounds(view, target, destination, dpi);
    if (IsRectEmpty(&bounds)) { tray.ClearAnchor(); return; }
    if (hover) hover->iconCenter = {bounds.left + (bounds.right - bounds.left) / 2,
                                   bounds.top + (bounds.bottom - bounds.top) / 2};
    if (hover && hover->owner == tray_preview::Owner::WeChat) {
        MONITORINFO info{sizeof(info)};
        if (GetMonitorInfoW(monitor, &info)) {
            hover->hoverOffsetY = tray_preview::HoverOffsetY(hover->owner, bounds, info.rcWork, trayPointer, dpi);
            OffsetRect(&bounds, 0, hover->hoverOffsetY);
        }
    } else if (menuPoint) {
        MONITORINFO info{sizeof(info)};
        if (GetMonitorInfoW(monitor, &info)) {
            const auto menuRoom = SpaceInsideDock(info.rcWork, anchor.bar, anchor.edge, MulDiv(8, dpi, 96));
            const auto moved = FitTrayMenu(bounds, menuRoom);
            menuPoint->x += moved.left - bounds.left;
            menuPoint->y += moved.top - bounds.top;
            bounds = moved;
        }
    }
    tray.SetAnchor(item, bounds);
}

void QuickPanel::Impl::EndTrayLaunch() {
    if (trayLaunch.watching) KillTimer(hwnd, TrayLaunchWatch);
    trayLaunch = {};
}

bool QuickPanel::Impl::HandoffToLaunch(HWND next) {
    if (!open || !ShowsTray() || !trayLaunch.until || trackingMenu || GetCapture() == hwnd ||
        (!trayLaunch.watching && GetTickCount64() > trayLaunch.until)) return false;
    if (next && IsWindowVisible(next) && !trayLaunch.Match(GetAncestor(next, GA_ROOT))) return false;
    if (!trayLaunch.watching) trayLaunch.watching = SetTimer(hwnd, TrayLaunchWatch, 125, nullptr) != 0;
    if (trayLaunch.watching) firstClick.lostFocus = false;
    return trayLaunch.watching;
}

void QuickPanel::Impl::WatchTrayLaunch() {
    if (!trayLaunch.watching || !open || GetCapture() == hwnd) return;
    HWND active = GetForegroundWindow();
    if (!active) active = GetActiveWindow();
    if (active == hwnd) {
        // WM_CANCELMODE can precede the actual activation by several frames.
        if (trayLaunch.target || GetTickCount64() >= trayLaunch.until) EndTrayLaunch();
        return;
    }
    if (view.page == Page::Main && view.embedTray) {
        if (active && active != visual) Hide();
        else if (GetTickCount64() >= trayLaunch.until) EndTrayLaunch();
        return;
    }
    const auto now = GetTickCount64();
    if (DepartingPreview(active)) {
        if (firstClick.Waiting(now)) return;
    } else {
        if (flyout.Active() && flyout.Owns(active)) return;
        if (!active || !IsWindowVisible(active) || !trayLaunch.Match(active)) {
            if (trayLaunch.target || !firstClick.Waiting(now)) Close(true);
            return;
        }
    }
    if (!trayLaunch.left || now - trayLaunch.left < 520) return;
    POINT point{};
    const HWND under = SamplePointer(point);
    if (PtInRect(&destination, point) ||
        (flyout.Active() && !DepartingPreview(under) && flyout.Owns(under))) return;
    Close(true);
}

void QuickPanel::Impl::EndClick(bool replacing) {
    if (!firstClick.token) return;
    KillTimer(hwnd, TrayClickExpiry);
    firstClick = {};
    if (!replacing && !flyout.token && !trackingMenu) tray.ClearAnchor();
}

void QuickPanel::Impl::ExpireClick() {
    const bool lost = firstClick.lostFocus;
    EndClick();
    if (lost && open && ShowsTray() && !trackingMenu && !flyout.popup &&
        GetCapture() != hwnd && GetForegroundWindow() != hwnd) Close(true);
}

void QuickPanel::Impl::ClickTray(std::size_t index, TrayClick click, POINT point) {
    if (index >= view.devices.tray.size()) return;
    CancelTip();
    const auto& item = view.devices.tray[index];
    const auto dismiss = anchor.dismissTrayNotice;
    if (const auto action = HideAndOpenTrayAction(view, item, click)) {
        // EndInput clears the anchor and Hide drops the layout. Capture the
        // full cell first, then re-publish it for the synchronous callbacks.
        const auto target = item;
        const auto bounds = TrayCellBounds(view, {Cmd::Tray, static_cast<unsigned>(index)}, destination, dpi);
        const bool direct = !(target.registration & explorer_tray::TokenFlag) && target.pid &&
            tray.Describe(target.registration).pid == target.pid;
        if (direct) AllowSetForegroundWindow(target.pid);
        Hide();
        tray.SetAnchor(target, bounds);
        const bool opened = (direct && FocusChatWindow(target)) || tray.Invoke(target, *action, point);
        tray.ClearAnchor();
        if (opened && target.alert && dismiss) dismiss(target.alert);
        return;
    }
    const auto now = GetTickCount64();
    if (click == TrayClick::Left && firstClick.Second(item.registration, now))
        click = TrayClick::Double;
    const bool lost = firstClick.lostFocus;
    EndClick(true);
    EndTrayLaunch();
    EndTrayMenu();
    SetTrayAnchor(item, {Cmd::Tray, static_cast<unsigned>(index)}, click == TrayClick::Right ? &point : nullptr);
    // The app may activate synchronously on the first click. Give the
    // second click a chance without delaying the first notification.
    if (click == TrayClick::Left && item.registration) {
        const auto delay = GetDoubleClickTime();
        if (SetTimer(hwnd, TrayClickExpiry, delay, nullptr)) firstClick = {item.registration, now + delay};
    }
    const bool activate = click == TrayClick::Left || click == TrayClick::Double;
    const bool embeddedLaunch = activate && view.page == Page::Main && view.embedTray;
    if (activate && (embeddedLaunch || item.pid || !item.program.empty())) {
        trayLaunch = {item.pid, item.program, now + std::max(1500u, GetDoubleClickTime())};
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&track);
    }
    if (click == TrayClick::Right) {
        trackingMenu = true;
        menuWindow.contextMenu = true;
        menuWindow.Begin(item, point, dpi);
        SetTimer(hwnd, TrayMenu, 16, nullptr);
    }
    const auto alert = item.alert;
    if (tray.Invoke(item, click, point)) {
        if (alert && dismiss && activate) dismiss(alert);
        if (embeddedLaunch && open) {
            // UIA may activate asynchronously and has no guaranteed owner PID.
            HandoffToLaunch(nullptr);
            WatchTrayLaunch();
        } else if (lost && click == TrayClick::Double && open) {
            const HWND active = GetForegroundWindow();
            if (active != hwnd && !HandoffToLaunch(active)) Close(true);
        }
    } else if (open) {
        EndClick();
        EndTrayLaunch();
        EndTrayMenu();
        tray.ClearAnchor();
        RefreshTray();
    }
}

void QuickPanel::Impl::DragTray(Target hit, POINT point, float x, float y) {
    if (!ShowsTray()) return;
    dragPoint = point;
    if (!drag.Started()) {
        if (std::abs(point.x - pressedAt.x) < GetSystemMetricsForDpi(SM_CXDRAG, dpi) &&
            std::abs(point.y - pressedAt.y) < GetSystemMetricsForDpi(SM_CYDRAG, dpi)) return;
        EndClick();
        CancelTip();
        dragPlace = view.Place(view.pressed);
        drag.Begin(view.devices.tray, view.pressed.index);
        if (view.page == Page::Main && view.embedTray) {
            view.embedTrayDrag = static_cast<int>(view.pressed.index);
        }
        surface.Input(Feedback::Release);
        if (dragPlace) surface.Input(Feedback::TrayDrag, dragPlace, x, y);
    } else if (dragPlace) {
        surface.Input(Feedback::TrayDrag, dragPlace, x, y);
    }
    if (hit.command == Cmd::Tray && drag.Preview(view.devices.tray, hit.index)) {
        if (view.page == Page::Main && view.embedTray) view.embedTrayDrag = static_cast<int>(hit.index);
        Invalidate();
    }
    const auto& body = view.body;
    float step = 0;
    if (view.page == Page::Background && view.scrollLimit > 0) {
        if (y <= body.y + 18) step = -14;
        else if (y >= body.y + body.height - 18) step = 14;
    }
    if (step == scrollStep) return;
    scrollStep = step;
    if (step) SetTimer(hwnd, TrayScroll, 32, nullptr);
    else KillTimer(hwnd, TrayScroll);
}

void QuickPanel::Impl::DropTray(Target hit, float x, float y) {
    bool saved = false;
    // Retain the preview in the gutters between adjacent slots. Leave
    // the original order intact when dropped outside the tray.
    const bool inside = hit.command == Cmd::Tray || (hit.command == Cmd::Empty &&
        std::any_of(view.spots.begin(), view.spots.end(), [x, y](const Spot& spot) {
            const auto& r = spot.bounds;
            return spot.target.command == Cmd::Tray && x >= r.x - 4 && x <= r.x + r.width + 4 &&
                   y >= r.y - 4 && y <= r.y + r.height + 4;
        }));
    if (inside && anchor.saveOrder) {
        if (hit.command == Cmd::Tray) drag.Preview(view.devices.tray, hit.index);
        auto order = MergeTrayOrder(anchor.order, view.devices.tray);
        saved = order == anchor.order || anchor.saveOrder(order);
        if (saved) anchor.order = std::move(order);
        else view.message = L"无法保存后台应用顺序";
    }
    drag.Finish(view.devices.tray, saved);
    view.embedTrayDrag = -1;
    dragPlace = 0;
    surface.Input(Feedback::TrayDrag, 0, x, y);
    Invalidate();
}

}  // namespace lume::platform::windows::control_center
