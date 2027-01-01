// Adapted from Smooth crates/shell/src/surface.rs, overlay.rs, views/quick.rs.
// Copyright 2026 Smooth contributors, GPL-3.0-only. Ported 2026-12-26.
#include "platform/windows/control_center/quick_panel_impl.h"
#include <shellscalingapi.h>

namespace lume::platform::windows::control_center {
using namespace quick_panel_internal;

namespace {
extern "C" float hd_panel_grow(float start, float span, float target, float space, int side);
bool SameRect(const RECT& a, const RECT& b) { return EqualRect(&a, &b) != FALSE; }
void BindPanelPair(HWND input, HWND visual, HWND dock) {
    if (input) window_layer::BindDockPopup(input, dock);
    if (visual) window_layer::BindDockPopup(visual, dock);
}
WidgetRect CapsuleRect(const RECT& a, const RECT& screen, float scale) {
    return {(a.left - screen.left) / scale, (a.top - screen.top) / scale,
            (a.right - a.left) / scale, (a.bottom - a.top) / scale};
}
}  // namespace

namespace quick_panel_internal {
// ImmAssociateContext may synchronously send WM_IME_SETCONTEXT on a
// previously focused panel. Publish the destination before returning its HIMC.
HIMC SelectInputPage(PanelView& view, Page page, HIMC context) {
    view.page = page;
    return page == Page::Start && !view.HasPopup() ? context : nullptr;
}

LPARAM ImeContextFlags(WPARAM active, LPARAM flags) {
    // This HWND has only one IME client, the inline Start search field.
    return active ? flags & ~static_cast<LPARAM>(ISC_SHOWUICOMPOSITIONWINDOW) : flags;
}
}  // namespace quick_panel_internal

QuickPanel::Impl::~Impl() {
    Hide();
    ResetFlyout(true);
    tray.Stop();
    light.reset();
    backend.reset();
    surface.Detach();
    if (visual) DestroyWindow(visual);
    if (hwnd) DestroyWindow(hwnd);
}

bool QuickPanel::Impl::Create() {
    if (hwnd && visual) return true;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = Procedure;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = ClassName;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    // Smooth win::pair: one click-through composition target and one rounded input window.
    const DWORD common = WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
    hwnd = CreateWindowExW(common, ClassName, L"HaloDesk 控制中心", WS_POPUP,
        0, 0, 1, 1, nullptr, nullptr, wc.hInstance, this);
    if (!hwnd) return false;
    visual = CreateWindowExW(common | WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_NOACTIVATE,
        ClassName, L"", WS_POPUP, 0, 0, 1, 1, hwnd, nullptr, wc.hInstance, nullptr);
    if (!visual || !SetLayeredWindowAttributes(visual, 0, 255, LWA_ALPHA) ||
        !window_layer::Register(hwnd, window_layer::Kind::Popup) ||
        !window_layer::Register(visual, window_layer::Kind::Popup)) {
        if (visual) DestroyWindow(visual);
        DestroyWindow(hwnd);
        visual = nullptr;
        return false;
    }
    const BOOL yes = TRUE;
    DwmSetWindowAttribute(visual, DWMWA_USE_HOSTBACKDROPBRUSH, &yes, sizeof(yes));
    DwmSetWindowAttribute(visual, DWMWA_EXCLUDED_FROM_PEEK, &yes, sizeof(yes));
    window_layer::SetAboveApplications(hwnd, true);
    window_layer::SetAboveApplications(visual, true);
    // Restore composition for application search only. Never expose network keys to the IME.
    defaultIme = ImmAssociateContext(hwnd, nullptr);
    backend = std::make_shared<Backend>(Results);
    light = std::make_shared<Backend>(DisplayResults);
    return true;
}

void QuickPanel::Impl::EndInput() {
    // ImmNotifyIME and ReleaseCapture may synchronously dispatch more
    // messages. Stop accepting input before unwinding the composition.
    trayFocusLostAt = 0;
    entering = pendingStartIcons = updatePowerRequested = false;
    if (!std::exchange(open, false)) return;
    KillTimer(hwnd, SliderFeedback);
    revealUpcoming = false;
    KillTimer(hwnd, TrayClickExpiry);
    firstClick = {};
    EndTrayLaunch();
    tray.ClearAnchor();
    if (anchor.startGestures) anchor.startGestures->Closed();
    CancelComposition();
    if (view.page == Page::Start && hwnd) ImmAssociateContext(hwnd, nullptr);
}

void QuickPanel::Impl::Hide() {
    // Return the Dock only after both popups are hidden and detached.
    // The callback may synchronously change policy or open another panel.
    const bool restore = visible || (open && anchor.entry == Page::Start);
    auto expanded = std::exchange(anchor.expanded, {});
    EndInput();
    if (anchor.notifications) anchor.notifications->ShowDetails(false);
    secret.reset();
    changing = trayPending = false;
    shellMenuOpen = false;
    fileSearch.Cancel();
    drag.Finish(view.devices.tray, false);
    dragPlace = 0;
    scrollStep = 0;
    sliding = visible = queued = false;
    deferredResults.reset();
    if (backend) backend->Begin();
    if (hwnd) {
        KillTimer(hwnd, RefreshWifi);
        KillTimer(hwnd, Settle);
        KillTimer(hwnd, TrayRefresh);
        KillTimer(hwnd, TrayInventory);
        KillTimer(hwnd, TrayScroll);
        KillTimer(hwnd, ShellMenuGuard);
        KillTimer(hwnd, StartFileSearch);
        KillTimer(hwnd, UsageCountdown);
        CancelTip();
        StopTileHover();
        EndTrayMenu();
        if (GetCapture() == hwnd) ReleaseCapture();
        for (HWND window : {visual, hwnd}) {
            if (!window) continue;
            window_layer::WantHidden(window);
            if (IsWindowVisible(window)) ShowWindow(window, SW_HIDE);
        }
    }
    surface.Reset();
    geometry = {};
    destination = {};
    dpi = 96;
    monitor = nullptr;
    if (anchor.interactionDock) BindPanelPair(hwnd, visual, nullptr);
    nativeFlyoutTransition.Clear();
    start = {};
    trayNotices.clear();
    anchor = {};
    view = {};
    perform = {};
    keyFocus = {};
    if (restore && expanded) expanded(false);
}

void QuickPanel::Impl::Close(bool deactivated) {
    if (!open) return;
    if (deactivated && anchor.entry != Page::Start) dismissed = AnimationSeconds();
    if (!visible || reduced) { Hide(); return; }
    EndInput();
    if (open || !visible) return;
    if (anchor.notifications) anchor.notifications->ShowDetails(false);
    CancelTip();
    EndTrayMenu();
    secret.reset();
    changing = false;
    shellMenuOpen = false;
    fileSearch.Cancel();
    sliding = false;
    if (GetCapture() == hwnd) ReleaseCapture();
    KillTimer(hwnd, RefreshWifi);
    KillTimer(hwnd, ShellMenuGuard);
    KillTimer(hwnd, StartFileSearch);
    KillTimer(hwnd, UsageCountdown);
    backend->Begin();
    // At a work-area edge or after a DPI fit, the app strip may have no
    // more room to grow backwards. Only retarget the closing composition.
    if (anchor.returnCapsule && anchor.entry != Page::Start) {
        const RECT current = anchor.returnCapsule();
        MONITORINFO info{sizeof(info)};
        if (!IsRectEmpty(&current) && MonitorFromRect(&current, MONITOR_DEFAULTTONULL) == monitor &&
            GetMonitorInfoW(monitor, &info)) {
            geometry.capsule = CapsuleRect(current, info.rcMonitor, geometry.scale);
        }
    }
    changedAt = AnimationSeconds();
    if (!surface.Present(view, geometry, true)) { Hide(); return; }
    if (!SetTimer(hwnd, Settle, 280, nullptr)) { Hide(); return; }
    // Start retreats with its temporary Dock. Arm cleanup before returning
    // the reveal, since this callback may synchronously hide the pair.
    if (anchor.entry == Page::Start && anchor.expanded)
        std::exchange(anchor.expanded, {})(false);
}

bool QuickPanel::Impl::RefreshClock(const DockSnapshot& snapshot, bool initial) {
    if (view.page != Page::Clock || (!initial && GetCapture() == hwnd)) return false;
    auto& page = view.clock;
    if (initial) {
        openingNote = false;
        page.Open(anchor.todos);
        if (anchor.notifications) anchor.notifications->ShowDetails(true);
    }
    SYSTEMTIME local{};
    GetLocalTime(&local);
    bool changed = page.UpdateTime(local, anchor.todos);
    if (anchor.notifications) {
        const auto notes = anchor.notifications->Details();
        if (notes != page.notes) {
            page.failedNote.reset();
            page.notes = notes;
            changed = true;
        }
    }
    const auto now = GetTickCount64();
    if (anchor.media.read && now >= page.nextTrackRead) {
        page.nextTrackRead = now + 850;
        auto track = anchor.media.read();
        if (!anchor.media.open) track.canOpen = false;
        if (!(page.track == track)) {
            page.track = std::move(track);
            changed = true;
        }
    }
    if (page.remaining != snapshot.remaining || page.timerTotal != snapshot.timerTotal) {
        page.remaining = snapshot.remaining;
        page.timerTotal = snapshot.timerTotal;
        changed = true;
    }
    return changed;
}

void QuickPanel::Impl::SetStatus(const DockSnapshot& snapshot) {
    const bool ac = snapshot.status.batteryAc;
    if (lastAc && *lastAc != ac) {
        // AC and DC have separate brightness policies. Do not reuse a
        // cached policy to write a value for the other power source.
        powerChecked = 0;
        ++powerRequest;
        for (std::size_t i = 0; i < screens.size(); ++i) {
            if (screens[i].internal) levels[i].checked = 0;
        }
        if (open && (view.page == Page::Power || view.page == Page::Main)) {
            ReadPower();
            if (view.page == Page::Main) ReadBrightness();
        }
    }
    lastAc = ac;
    // Keep action positions frozen from opening the menu until dismissal.
    if (view.menu.owner.command != Cmd::SessionMenu) view.updatePending = snapshot.updatePending;
    const auto volume = view.status.audioVolume;
    const auto muted = view.status.audioMuted;
    view.status = snapshot.status;
    if (view.adjusting == Cmd::Volume && view.status.audioAvailable) {
        view.status.audioVolume = volume;
        view.status.audioMuted = muted;
    }
    view.theme.accent = view.status.usageAccent;
    view.usage = snapshot.usage;
    view.networkName = snapshot.network;
    view.quiet = snapshot.quiet;
    view.focus = snapshot.focus;
    if (ShowsTray() && TrayNoticesChanged(snapshot)) {
        trayNotices = snapshot.trayNotices;
        view.traySummary = TrayNoticeSummary(trayNotices, false);
        if (drag.Started() || GetCapture() == hwnd) trayPending = true;
        else {
            ProjectTrayNotices(view.devices.tray, trayNotices);
            RefreshHoveredTip();
        }
    }
}

std::optional<PanelPlacement> quick_panel_internal::PlacePanel(const PanelAnchor& anchor, const PanelView& view,
                                                               RECT screen, unsigned monitorDpi, bool reduced) {
    const LONG roomX = screen.right - screen.left, roomY = screen.bottom - screen.top;
    const float w = view.PanelWidth(), h = view.Height();
    if (roomX < 180 || roomY < 215 || w <= 0 || h <= 0) return {};
    const bool atIcon = view.page == Page::Start;
    const RECT space = atIcon ? StartPage::Available(anchor, screen) : screen;
    if (!monitorDpi) monitorDpi = anchor.dpi ? anchor.dpi : 96;
    const unsigned dpi = std::min({monitorDpi,
        static_cast<unsigned>((space.right - space.left) * 96.f / (w + 2.f * Margin)),
        static_cast<unsigned>((space.bottom - space.top) * 96.f / (h + 2.f * Margin))});
    if (!dpi) return {};
    const float scale = dpi / 96.f;
    auto px = [=](float d) { return static_cast<LONG>(std::lround(d * scale)); };
    const auto& a = anchor.capsule;
    const auto edge = anchor.edge;
    const float ax = edge == dock::Edge::Left ? 0.f : edge == dock::Edge::Right ? 1.f : .5f;
    const float ay = edge == dock::Edge::Top ? 0.f : edge == dock::Edge::Bottom ? 1.f : .5f;
    // Smooth positions the destination away from the central island. Its
    // glass layer separately pins content to the middle of the outer edge.
    const bool horizontal = edge == dock::Edge::Top || edge == dock::Edge::Bottom;
    const auto& bar = anchor.bar;
    const int side = horizontal ? (a.left - bar.left) - (bar.right - a.right)
                                : (a.top - bar.top) - (bar.bottom - a.bottom);
    const auto fit = [&](LONG origin, LONG length, float extent, LONG start, LONG end, float align, bool grow) {
        const LONG desired = grow ?
            origin + px(hd_panel_grow((start - origin) / scale, (end - start) / scale, extent, length / scale, side)) :
            start + static_cast<LONG>(std::lround((end - start - px(extent)) * align));
        const LONG first = origin + px(Margin);
        return std::clamp(desired, first, std::max(first, origin + length - px(Margin) - px(extent)));
    };
    // The Start icon keeps its own centre. Only the status capsule grows
    // toward the free side of the Dock.
    const LONG x = fit(space.left, space.right - space.left, w, a.left, a.right, ax, !atIcon && horizontal);
    const LONG y = fit(space.top, space.bottom - space.top, h, a.top, a.bottom, ay, !atIcon && !horizontal);
    const PanelGeometry layout{CapsuleRect(a, screen, scale),
        {(x - screen.left)/scale, (y - screen.top)/scale, w, h},
        static_cast<float>(roomX), static_cast<float>(roomY), scale, ax, ay, reduced, anchor.bounce};
    return PanelPlacement{layout, {x, y, x + px(w), y + px(h)}, dpi};
}

bool QuickPanel::Impl::Layout() {
    // Both HWNDs persist across monitors. Equal pixel dimensions do not imply equal DPI or origin.
    monitor = MonitorFromRect(&anchor.capsule, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(monitor, &info)) return false;
    const RECT screen = info.rcMonitor;
    UINT xDpi = 0, yDpi = 0;
    if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &xDpi, &yDpi))) xDpi = 0;
    const auto placement = PlacePanel(anchor, view, screen, xDpi, reduced);
    if (!placement) return false;
    RECT host{};
    if (!visible || !GetWindowRect(visual, &host) || !SameRect(host, screen)) {
        if (!SetWindowPos(visual, HWND_TOPMOST, screen.left, screen.top, screen.right - screen.left,
                          screen.bottom - screen.top, SWP_NOACTIVATE | SWP_NOOWNERZORDER)) return false;
    }
    const RECT next = placement->destination;
    const bool resize = !visible || dpi != placement->dpi || !SameRect(next, destination);
    if (visible && dpi != placement->dpi) CancelTip();
    geometry = placement->geometry;
    dpi = placement->dpi;
    if (resize) {
        destination = next;
        const LONG width = next.right - next.left, height = next.bottom - next.top;
        const int diameter = MulDiv(56, dpi, 96);
        auto region = CreateRoundRectRgn(0, 0, width+1, height+1, diameter, diameter);
        if (!region || !SetWindowRgn(hwnd, region, FALSE)) {
            if (region) DeleteObject(region);
            return false;
        }
        if (!SetWindowPos(hwnd, HWND_TOPMOST, next.left, next.top, width, height,
                          SWP_NOACTIVATE | SWP_NOOWNERZORDER)) return false;
    }
    return true;
}

void QuickPanel::Impl::Resize() { Invalidate(); }

void QuickPanel::Impl::ResetInteraction() {
    if (GetCapture() == hwnd) ReleaseCapture();
    CancelTip();
    sliding = false;
    keyFocus = view.pressed = view.hovered = {};
    view.spots.clear();
}

bool QuickPanel::Impl::Toggle(PanelAnchor next, const DockSnapshot& snapshot, Action action) {
    if (!next.background && next.entry == Page::Start) {
        // The Dock magnifies, relocates and may be on another monitor.
        // Geometry positions a new Start but never identifies an open one.
        const auto current = anchor.startGestures ? anchor.startGestures->Current() : 0;
        const auto toggle = StartGestures::Resolve(next.startPress, current, open && anchor.entry == Page::Start);
        if (toggle == StartGestures::Action::Consumed) return true;
        if (toggle == StartGestures::Action::Close) { Close(); return true; }
    }
    if (IsRectEmpty(&next.capsule) || !Create()) return false;
    const auto target = MonitorFromRect(&next.capsule, MONITOR_DEFAULTTONEAREST);
    const auto page = next.background ? Page::Background : next.entry;
    next.entry = page;
    const bool sameOwner = page != Page::Start && next.statusOwner && next.statusOwner == anchor.statusOwner;
    const bool sameAnchor = monitor == target && next.interactionDock == anchor.interactionDock &&
                            (sameOwner || SameRect(next.capsule, anchor.capsule)) &&
                            (page == Page::Start) == (anchor.entry == Page::Start);
    if (open && sameAnchor) {
        if (anchor.entry != page) {
            if (anchor.notifications) anchor.notifications->ShowDetails(false);
            view.clock = {};
            anchor = std::move(next);
            // sameAnchor keeps both windows bound to the same interaction Dock.
            Navigate(page);
            if (!open) return true;
            SetStatus(snapshot);
            RefreshClock(snapshot, true);
            if (page == Page::Main) Fetch();
        } else Close();
        return true;
    }
    const double now = AnimationSeconds();
    if (page != Page::Start && !open && sameAnchor && now - dismissed < .20 && anchor.entry == page) return true;
    const bool resume = visible && sameAnchor && anchor.entry == page;
    if (!resume) {
        Hide();
        if (open || visible) return true; // A return callback opened a replacement.
    } else {
        view = {};
        start = {}; // A cancelled icon batch cannot be reused by a new snapshot.
    }
    suppressPopupChar = false;
    categoryFocus = menuFocus = keyFocus = {};
    anchor = std::move(next);
    if (!resume && anchor.interactionDock) BindPanelPair(hwnd, visual, anchor.interactionDock);
    monitor = target;
    perform = std::move(action);
    BOOL motion = TRUE;
    reduced = SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &motion, 0) && !motion;
    view.theme = WindowsTheme();
    if (darkOverride) view.theme.dark = *darkOverride;
    const auto inputContext = SelectInputPage(view, page, defaultIme);
    if (page == Page::Start) {
        if (auto cached = CachedStartApps(); cached && !cached->apps.empty()) {
            start.catalog = std::move(*cached);
            view.message.clear();
            start.Project(anchor, view);
        } else {
            view.message = L"正在读取应用…";
        }
    }
    view.embedTray = embedTray;
    view.embedTrayRow = 0;
    if (page == Page::Main) {
        PreferDisplay();
        if (powerChecked) view.devices.power = cachedPower;
        ShowDisplay();
        if (screens.empty()) view.readingBrightness = true;
    }
    view.RestoreTiles(anchor.quickTileOrder);
    view.layout = anchor.layout;
    EnterTray();
    trayPending = false;
    SetStatus(snapshot);
    RefreshClock(snapshot, true);
    open = true;
    ImmAssociateContext(hwnd, inputContext);
    if (!open) return true;
    // Publish the guard before dismissing the toast. Restoring its Dock
    // capsule can dispatch messages before our first frame is visible.
    if (const auto opening = anchor.opening) opening();
    if (!open) return true;
    if (anchor.startGestures) anchor.startGestures->Opened();
    entering = !reduced;
    changedAt = now;
    backend->Begin();
    if (!Layout() || !surface.Attach(visual)) { Hide(); return false; }
    if (!open || window_layer::Suppressed(hwnd)) { Hide(); return true; }
    // Submit the first composed frame while both HWNDs are still hidden.
    // Text layout or a cold graphics device must not consume a visible frame.
    changedAt = AnimationSeconds();
    if (!Paint(true)) { Hide(); return false; }
    if (!open) return true;
    // Sample native flyouts only once Smooth is ready to present, and only
    // cancel matching anchor guards / latch transition after it is visible.
    NativeFlyoutState nativeState = QueryNativeFlyoutState();
    visible = true;
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_SHOWWINDOW);
    if (!open) return true;
    SetWindowPos(visual, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_SHOWWINDOW | SWP_NOACTIVATE);
    if (!open) return true;
    SetForegroundWindow(hwnd);
    if (!open) return true;
    if (!IsWindowVisible(hwnd) || !IsWindowVisible(visual)) { Hide(); return true; }
    if (nativeState.overflow || nativeState.quickSettings) {
        CancelNativeFlyoutGuards(nativeState);
    }
    nativeFlyoutTransition.BeginOpen(nativeState, GetForegroundWindow() == hwnd);
    if ((!resume || page == Page::Start) && anchor.expanded) anchor.expanded(true);
    if (!open) return true;
    if (page == Page::Main) Fetch();
    else if (page == Page::Start) LoadStart();
    else if (page == Page::Usage && anchor.refreshUsageCountdowns) anchor.refreshUsageCountdowns();
    SyncUsageCountdownTimer();
    return true;
}

void QuickPanel::Impl::Invalidate() {
    if (open && !queued) queued = PostMessageW(hwnd, Frame, 0, 0) != FALSE;
}

bool QuickPanel::Impl::Paint(bool arranged) {
    queued = false;
    if (!open) return true;
    if ((!arranged && !Layout()) || !open || !surface.Present(view, geometry)) return false;
    if (std::exchange(revealUpcoming, false) && view.page == Page::Clock && view.clock.agenda &&
        view.clock.upcomingIndex >= 0)
        surface.Scroll(view, view.clock.upcomingIndex * 40.f - view.scroll);
    pendingStartIcons = false;
    if (composing && SearchActive()) PositionCandidates();
    LoadIcons();
    if (keyFocus.command != Cmd::Empty) surface.Input(Feedback::Focus, view.Place(keyFocus));
    else if (view.hovered.command != Cmd::Empty) surface.Input(Feedback::Hover, view.Place(view.hovered));
    const auto remaining = std::max(0., .145 - (AnimationSeconds() - changedAt));
    if (remaining <= 0.) entering = false;
    SetTimer(hwnd, Settle, entering ? static_cast<UINT>(remaining * 1000.) + 1 : 420, nullptr);
    return true;
}

void QuickPanel::Impl::SettleMotion() {
    KillTimer(hwnd, Settle);
    const bool wasEntering = entering;
    entering = false;
    if (!visible) return;
    WidgetRect current;
    const int moving = surface.Tick(current);
    if (moving < 0) { Hide(); return; }
    if (!open && (!moving || AnimationSeconds() - changedAt > .65)) { Hide(); return; }
    if (moving) SetTimer(hwnd, Settle, open ? 260 : 45, nullptr);
    if (pendingStartIcons && open && view.page == Page::Start) Invalidate();
    if (wasEntering && open && ShowsTray() && GetCapture() != hwnd && !trackingMenu) {
        POINT cursor{};
        if (GetCursorPos(&cursor) && PtInRect(&destination, cursor)) Pointer(WM_MOUSEMOVE, cursor);
    }
}

std::pair<float, float> QuickPanel::Impl::Local(POINT p) const {
    return {(p.x - destination.left) * 96.f / dpi, (p.y - destination.top) * 96.f / dpi};
}

void QuickPanel::Impl::Pointer(UINT message, POINT point) {
    if (!open || (entering && AnimationSeconds() - changedAt < .145)) return;
    auto [x, y] = Local(point);
    const Target hit = surface.Hit(x, y);
    keyFocus = {};
    if (message == WM_RBUTTONDOWN && view.MovingTile() && GetCapture() == hwnd) {
        ReleaseCapture();
        return;
    }
    if (hit.command == Cmd::DismissPopup && GetCapture() != hwnd &&
        (message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN || message == WM_MBUTTONDOWN)) {
        DismissPopup(false);
        return; // No capture, so this gesture's button-up cannot click through.
    }
    if (message == WM_MOUSEMOVE) {
        trayLaunch.left = 0;
        if (GetCapture() == hwnd && releaseButton == WM_LBUTTONUP &&
            (view.MovingTile() || view.TileSlot(view.pressed) != PanelView::NoTile)) {
            DragQuickTile(hit, point);
            if (view.MovingTile()) return;
        }
        if (GetCapture() == hwnd && view.pressed.command == Cmd::Tray && releaseButton == WM_LBUTTONUP &&
            ShowsTray())
            DragTray(hit, point, x, y);
        if (sliding) {
            if (const auto* spot = view.Find(view.pressed)) Slider(view.pressed, spot->Percentage(x));
        }
        if (hit.command == Cmd::Empty && view.MenuDivider(x, y)) return;
        if (AllowsTrayHoverPreview() && hit.command == Cmd::Tray && !drag.Started() && GetCapture() != hwnd) {
            trayPointer = point;
            const auto now = GetTickCount64();
            if (flyout.Active() && hit.index < view.devices.tray.size() &&
                view.devices.tray[hit.index].registration == flyout.token && now - flyout.lastMove >= 50 &&
                (point.x != flyout.point.x || point.y != flyout.point.y)) {
                flyout.point = point;
                flyout.lastMove = now;
                if (flyout.owner == tray_preview::Owner::WeChat)
                    SetTrayAnchor(view.devices.tray[hit.index], hit, nullptr, &flyout);
                tray.Hover(flyout.token, TrayHover::Move, flyout.CallbackPoint(point));
            }
        }
        if (!drag.Started() && !(view.hovered == hit)) {
            view.hovered = hit;
            surface.Input(Feedback::Hover, view.Place(hit));
            const UINT delay = tipShown ? TrayTipSwitchMs : TrayTipDelayMs;
            CancelTip(true);
            if (open && ShowsTray() && hit.command == Cmd::Tray && !trackingMenu && GetCapture() != hwnd) {
                const auto* item = HoveredIcon();
                if (AllowsTrayHoverPreview()) {
                    if (item && flyout.Active() && item->registration != flyout.token) StopFlyout(true);
                    SetTimer(hwnd, TrayTip, item && item->pid ? TrayNativeDwellMs : delay, nullptr);
                } else if (item) {
                    SetTimer(hwnd, TrayTip, delay, nullptr);
                }
            } else if (view.page == Page::Main && (hit.command == Cmd::Displays || hit.command == Cmd::Mixer))
                SetTimer(hwnd, TrayTip, 400, nullptr);
        }
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
        TrackMouseEvent(&track);
    } else if ((message == WM_LBUTTONDOWN && hit.command != Cmd::Empty) ||
               ((message == WM_RBUTTONDOWN || message == WM_MBUTTONDOWN) && hit.command == Cmd::Tray) ||
               (message == WM_RBUTTONDOWN && hit.command == Cmd::LaunchApp)) {
        if ((view.HasPopup() || hit.command == Cmd::LaunchApp) && !view.Find(hit)) return;
        if (GetCapture() == hwnd) return;
        releaseButton = message == WM_RBUTTONDOWN ? WM_RBUTTONUP : message == WM_MBUTTONDOWN ? WM_MBUTTONUP : WM_LBUTTONUP;
        pressedAt = point;
        CancelTip();
        SetCapture(hwnd);
        sliding = hit.IsSlider();
        view.pressed = view.hovered = hit;
        surface.Input(Feedback::Press, view.Place(hit), x, y);
        SetTimer(hwnd, Settle, 500, nullptr);
        if (sliding) {
            if (const auto* spot = view.Find(hit)) Slider(hit, spot->Percentage(x));
        }
    } else if (message == releaseButton && GetCapture() == hwnd) {
        if (view.MovingTile()) {
            CommitTile(view.TileSlot(hit));
            return;
        }
        const bool commitSeek = sliding && view.pressed.command == Cmd::MediaSeek;
        const Target seekTarget = view.pressed;
        const bool invoke = view.pressed == hit && !sliding && !drag.Started();
        if (drag.Started()) DropTray(hit, x, y);
        ReleaseCapture();
        if (commitSeek) {
            if (const auto* spot = view.Find(seekTarget)) Slider(seekTarget, spot->Percentage(x));
        } else if (invoke) Invoke(hit, message == WM_RBUTTONUP ? TrayClick::Right :
                                message == WM_MBUTTONUP ? TrayClick::Middle : TrayClick::Left, point);
    }
}

void QuickPanel::Impl::FocusTarget(Target t) {
    CancelTip();
    // Body::show may scroll any list. Export its new hit map together with
    // keyboard focus, just as the Start and folder lists do.
    if (!surface.Focus(view, t)) t = {};
    if (view.page == Page::Start || view.menu.Open()) LoadIcons();
    keyFocus = view.hovered = t;
}

void QuickPanel::Impl::Key(WPARAM key, bool repeat) {
    if (!open) return;
    if (repeat && key == VK_ESCAPE && view.page == Page::Main) return;
    const bool popup = view.HasPopup();
    const bool spaceAction = key == VK_SPACE && view.page == Page::Start &&
                             keyFocus.command != Cmd::StartSearch && view.Find(keyFocus);
    // TranslateMessage queues WM_CHAR before we dismiss or activate the popup.
    suppressPopupChar = (popup && (key == VK_BACK || key == VK_SPACE)) || spaceAction;
    if (repeat && (popup || view.page == Page::Start) &&
        (key == VK_ESCAPE || key == VK_RETURN || key == VK_APPS || key == VK_F10 ||
         (key == VK_SPACE && suppressPopupChar))) return;
    if (GetCapture() == hwnd) {
        if (key == VK_ESCAPE) ReleaseCapture();
        return;
    }
    if (secret) {
        if (key == VK_ESCAPE) CancelJoin();
        else if (key == VK_RETURN) Join(joining);
        return;
    }
    if (popup && (key == VK_ESCAPE || key == VK_BACK)) { DismissPopup(true); return; }
    if (view.page == Page::Clock && !entering) {
        auto& calendar = view.clock;
        if (key == VK_HOME) { InvokeClock({Cmd::CalendarToday}); return; }
        if (key == VK_PRIOR || key == VK_NEXT) {
            calendar.Step(key == VK_NEXT ? 1 : -1);
            calendar.expanded = true;
            RefreshCalendar(true);
            return;
        }
        if (key == VK_ESCAPE && calendar.level != ClockPage::Level::Days) {
            calendar.level = ClockPage::Level::Days;
            RefreshCalendar(true);
            return;
        }
        if (calendar.expanded && (keyFocus.command == Cmd::CalendarPick || keyFocus.command == Cmd::Empty) &&
            (key == VK_LEFT || key == VK_RIGHT || key == VK_UP || key == VK_DOWN)) {
            const bool days = calendar.level == ClockPage::Level::Days;
            const int offset = (key == VK_LEFT || key == VK_UP ? -1 : 1) *
                (key == VK_UP || key == VK_DOWN ? (days ? 7 : 4) : 1);
            if (days) calendar.Move(offset);
            else {
                const auto level = calendar.level;
                calendar.level = level == ClockPage::Level::Months ? ClockPage::Level::Days : ClockPage::Level::Months;
                calendar.Step(offset);
                calendar.level = level;
            }
            RefreshCalendar(true);
            return;
        }
    }
    if (GetKeyState(VK_CONTROL) < 0 && view.TileSlot(keyFocus) != PanelView::NoTile &&
        (key == VK_LEFT || key == VK_RIGHT || key == VK_UP || key == VK_DOWN || key == VK_PRIOR || key == VK_NEXT)) {
        if (repeat) return;
        const Target source = keyFocus;
        const int from = static_cast<int>(view.TileSlot(source));
        const int step = key == VK_LEFT ? -1 : key == VK_RIGHT ? 1 : key == VK_UP ? -4 :
                         key == VK_DOWN ? 4 : key == VK_PRIOR ? -8 : 8;
        const int to = from + step;
        if (to < 0 || to >= static_cast<int>(PanelView::NoTile) ||
            ((key == VK_LEFT || key == VK_RIGHT) && from / 4 != to / 4)) return;
        view.tileFrom = static_cast<unsigned>(from);
        CommitTile(static_cast<unsigned>(to));
        if (open) FocusTarget(source);
        return;
    }
    const bool shift = GetKeyState(VK_SHIFT) < 0;
    if (view.page == Page::Start && (key == VK_APPS || (key == VK_F10 && shift))) {
        if (keyFocus.command == Cmd::LaunchApp) OpenMenu(keyFocus);
        return;
    }
    if (view.menu.Open()) {
        if (key == VK_PRIOR || key == VK_NEXT) return;
        if ((key == VK_HOME || key == VK_END) && !view.spots.empty()) {
            FocusTarget(key == VK_HOME ? view.spots.front().target : view.spots.back().target);
            return;
        }
    } else if (!view.category.empty()) {
        if (key == VK_TAB || key == VK_LEFT || key == VK_RIGHT || key == VK_DOWN || key == VK_UP ||
            key == VK_HOME || key == VK_END) {
            FocusTarget(view.CategoryFocus(keyFocus, key, shift));
            return;
        }
    } else if (view.page == Page::Start) {
        if (key == 'V' && GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0) {
            if (!repeat) PasteSearch();
            return;
        }
        if (key == VK_BACK) return; // WM_CHAR handles deletion, including UTF-16 pairs.
        if (key == VK_ESCAPE && !view.search.empty()) { view.search.clear(); ProjectStart(); return; }
        if (key == VK_RETURN && !view.Find(keyFocus)) {
            for (const auto& spot : view.spots) {
                if (spot.target.command == Cmd::LaunchApp) { Invoke(spot.target); return; }
            }
            return;
        }
        if (key == VK_SPACE && !spaceAction) return;
    }
    if (key == VK_ESCAPE || key == VK_BACK) {
        if (view.page == Page::Main && (view.displays || view.mixer)) {
            Invoke({view.displays ? Cmd::Displays : Cmd::Mixer});
            return;
        }
        if (open && view.page != anchor.entry) Navigate(anchor.entry);
        else if (key == VK_ESCAPE) Close();
        return;
    }
    if (view.ShowingTiles() && view.embedTray && keyFocus.command == Cmd::Tray && view.Find(keyFocus) &&
        (key == VK_UP || key == VK_DOWN || key == VK_PRIOR || key == VK_NEXT)) {
        const int step = key == VK_PRIOR || key == VK_NEXT ? PanelView::EmbedTrayMaxRows : 1;
        const int delta = key == VK_UP || key == VK_PRIOR ? -step : step;
        constexpr unsigned cols = PanelView::EmbedTrayCols;
        const auto count = static_cast<unsigned>(view.devices.tray.size());
        if (!count) return;
        const auto row = std::clamp(static_cast<int>(keyFocus.index / cols) + delta,
                                    0, static_cast<int>((count - 1) / cols));
        const Target next{Cmd::Tray, std::min(count - 1, static_cast<unsigned>(row) * cols + keyFocus.index % cols)};
        if (!view.Find(next) && view.ScrollEmbedTray(-delta * WHEEL_DELTA) &&
            !surface.ScrollEmbedded(view) && !surface.Present(view, geometry)) {
            Hide();
            return;
        }
        FocusTarget(next);
        return;
    }
    if (open && (key == VK_PRIOR || key == VK_NEXT) && view.ShowingTiles()) {
        TurnTiles(key == VK_NEXT ? 1 : -1);
        return;
    }
    if (open && (key == VK_PRIOR || key == VK_NEXT) && surface.Scroll(view, key == VK_NEXT ? view.body.height : -view.body.height)) {
        keyFocus = view.hovered = {};
        CancelTip();
        surface.Input(Feedback::Hover);
        LoadIcons();
        return;
    }
    if (!open || entering || view.spots.empty()) return;
    const auto* spot = view.Find(keyFocus);
    if (spot && key == VK_APPS && keyFocus.command == Cmd::Tray) { Invoke(keyFocus, TrayClick::Right); return; }
    if (spot && (key == VK_RETURN || key == VK_SPACE)) { Invoke(keyFocus); return; }
    if (spot && spot->target.IsSlider() && (key == VK_LEFT || key == VK_RIGHT)) {
        Slider(keyFocus, spot->value + (key == VK_RIGHT ? 2 : -2));
        return;
    }
    if (key != VK_TAB && key != VK_LEFT && key != VK_RIGHT && key != VK_DOWN && key != VK_UP) return;
    const bool prev = key == VK_UP || key == VK_LEFT || (key == VK_TAB && shift);
    const auto count = view.spots.size();
    const auto at = spot ? static_cast<std::size_t>(spot - view.spots.data()) : prev ? 0 : count - 1;
    FocusTarget(view.spots[(at + (prev ? count - 1 : 1)) % count].target);
}

LRESULT CALLBACK QuickPanel::Impl::Procedure(HWND window, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<CREATESTRUCTW*>(l);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    }
    auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!self) return DefWindowProcW(window, msg, w, l);
    switch (msg) {
    case TrayChanged:
        if (!w && l == 1) {
            // Membership changes are independent of icon repaint messages.
            // Bound the delay even when many applications register in a row.
            if (self->trayPrograms && !self->programsQueued)
                self->programsQueued = SetTimer(window, TrayPrograms, 32, nullptr) != 0;
            return 0;
        }
        if (w && l && self->trayAttention) {
            const auto item = self->tray.Describe(static_cast<std::uint64_t>(l));
            if (item.registration && item.pid == w) self->trayAttention(item);
        }
        if (!self->open || !self->ShowsTray()) return 0;
        // Coalesce icon bursts without postponing layout indefinitely.
        if (!self->trayPending) self->trayPending = SetTimer(window, TrayRefresh, 32, nullptr) != 0;
        return 0;
    case Frame:
        if (!self->Paint()) self->Hide();
        return 0;
    case DisplayResults:
        if (self->light) self->light->Dispatch(w);
        return 0;
    case Results:
        // Initial device queries can change the height and hit map.
        // Keep the layout stable until the pointer gesture has finished.
        if (GetCapture() == window || (self->view.page == Page::Start && self->view.menu.Open()))
            self->deferredResults = w;
        else if (self->backend) self->backend->Dispatch(w);
        return 0;
    case organizer_icon_ipc::ContextMenuFinishedMessage:
        self->shellMenuOpen = false;
        KillTimer(window, ShellMenuGuard);
        return 0;
    case WM_TIMER:
        if (w == UsageCountdown) {
            if (!self->open || self->view.page != Page::Usage) KillTimer(window, UsageCountdown);
            else if (self->anchor.refreshUsageCountdowns) self->anchor.refreshUsageCountdowns();
            else self->Invalidate();
            return 0;
        }
        if (w == TrayPrograms) {
            KillTimer(window, TrayPrograms);
            self->programsQueued = false;
            if (self->trayPrograms) self->trayPrograms(self->tray.Programs());
            return 0;
        }
        if (w == SliderFeedback) {
            if (self->sliding) return 0;
            KillTimer(window, SliderFeedback);
            self->view.adjusting = Cmd::Empty;
            self->Invalidate();
            return 0;
        }
        if (w == StartFileSearch) {
            self->SearchFiles();
            return 0;
        }
        if (w == ShellMenuGuard) {
            if (!self->shellMenuOpen || !self->open) {
                KillTimer(window, ShellMenuGuard);
                return 0;
            }
            if (!FindWindowW(L"LumeShellContextMenuOwner", nullptr) && GetForegroundWindow() == window) {
                self->shellMenuOpen = false;
                KillTimer(window, ShellMenuGuard);
            }
            return 0;
        }
        if (w == TileHover) {
            const int page = self->tileHoverPage;
            self->StopTileHover();
            if (page >= 0 && self->open && self->view.MovingTile() && GetCapture() == window)
                self->TurnTiles(page - static_cast<int>(self->view.tilePage));
            return 0;
        }
        if (w == TrayMenu) { self->CheckTrayMenu(true); return 0; }
        if (w == TrayLaunchWatch) { self->WatchTrayLaunch(); return 0; }
        if (w == TrayClickExpiry) {
            if (!self->firstClick.Waiting(GetTickCount64())) self->ExpireClick();
            return 0;
        }
        if (w == TrayTip) { self->ShowTrayTip(); return 0; }
        if (w == TrayHoverWatch) { self->WatchFlyout(); return 0; }
        if (w == TrayInventory) {
            if (!self->open || !self->ShowsTray()) KillTimer(window, TrayInventory);
            else if (!self->trackingMenu && GetCapture() != window) self->tray.RefreshExplorer();
            return 0;
        }
        if (w == TrayRefresh) {
            KillTimer(window, TrayRefresh);
            self->RefreshTray();
            return 0;
        }
        if (w == TrayScroll) {
            if (self->drag.Started() && GetCapture() == window && self->surface.Scroll(self->view, self->scrollStep)) {
                auto [x, y] = self->Local(self->dragPoint);
                const auto hit = self->surface.Hit(x, y);
                if (self->dragPlace) self->surface.Input(Feedback::TrayDrag, self->dragPlace, x, y);
                if (hit.command == Cmd::Tray && self->drag.Preview(self->view.devices.tray, hit.index))
                    self->Invalidate();
            } else {
                self->scrollStep = 0;
                KillTimer(window, TrayScroll);
            }
            return 0;
        }
        if (w == Settle) { self->SettleMotion(); return 0; }
        if (w != RefreshWifi) break;
        KillTimer(window, RefreshWifi);
        if (self->open && self->view.page == Page::Wifi) self->ReadWireless();
        return 0;
    case WM_ACTIVATE:
        if (self->trackingMenu) self->CheckTrayMenu(false);
        else if (self->shellMenuOpen) {}
        else if (LOWORD(w) != WA_INACTIVE) {
            self->trayFocusLostAt = 0;
            self->firstClick.lostFocus = false;
            self->nativeFlyoutTransition.NoteForeground();
            if (self->trayLaunch.watching) self->EndTrayLaunch();
        }
        // Only the standalone tray keeps its grid alive behind a launched app.
        else if (self->open && self->view.page == Page::Main && self->view.embedTray &&
                 (self->firstClick.token || self->trayLaunch.watching ||
                  GetTickCount64() < self->trayLaunch.until)) self->Hide();
        else if (self->HandoffToFlyout(reinterpret_cast<HWND>(l))) return 0;
        else if (self->HandoffToLaunch(reinterpret_cast<HWND>(l))) return 0;
        else if (self->ShowsTray() && self->firstClick.Waiting(GetTickCount64())) self->firstClick.lostFocus = true;
        else if (self->view.page != Page::Start || reinterpret_cast<HWND>(l) != self->visual) self->Close(true);
        return 0;
    case WM_CANCELMODE:
        if (self->trackingMenu) { self->CheckTrayMenu(false); return 0; }
        if (self->view.MovingTile() && GetCapture() == window) { ReleaseCapture(); return 0; }
        if (self->HandoffToFlyout(nullptr) || self->HandoffToLaunch(nullptr)) return 0;
        [[fallthrough]];
    case WM_CLOSE:
        self->Hide(); return 0;
    case WM_DISPLAYCHANGE:
        self->ResetDisplays();
        self->Hide(); return 0;
    case WM_POWERBROADCAST:
        if (w == PBT_APMRESUMEAUTOMATIC) {
            self->ResetDisplays();
            if (self->open && self->view.page == Page::Main) {
                self->ReadBrightness();
                self->Invalidate();
            }
        }
        break;
    case WM_DPICHANGED:
        // Moving the hidden input HWND in Layout sends this synchronously.
        // Only discard an already presented scene, including a closing one.
        if (self->visible) self->Hide();
        return 0;
    case WM_SHOWWINDOW:
        if (!w && self->open) self->Hide();
        break;
    case WM_CAPTURECHANGED:
        if (self->view.MovingTile()) {
            self->StopTileHover();
            self->view.tilePage = self->view.tileFrom / PanelView::TilesPerPage;
            self->view.CancelTile();
            self->view.tileWheel = 0;
            self->Invalidate();
        }
        KillTimer(window, TrayScroll);
        self->ResumeResults();
        if (self->trayPending && self->open && self->ShowsTray()) SetTimer(window, TrayRefresh, 32, nullptr);
        self->scrollStep = 0;
        if (self->drag.Started()) {
            self->drag.Finish(self->view.devices.tray, false);
            self->view.embedTrayDrag = -1;
            self->dragPlace = 0;
            self->surface.Input(Feedback::TrayDrag, 0);
            self->Invalidate();
        }
        self->view.pressed = {};
        self->sliding = false;
        self->surface.Input(Feedback::Release);
        return 0;
    case WM_MOUSELEAVE:
        if (self->trayLaunch.until && !self->trayLaunch.left) self->trayLaunch.left = GetTickCount64();
        self->view.hovered = {};
        self->CancelTip(true);
        self->surface.Input(Feedback::Hover);
        return 0;
    case WM_MBUTTONDOWN: case WM_MBUTTONUP:
    case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_MOUSEMOVE: {
        POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ClientToScreen(window, &pt);
        self->Pointer(msg, pt);
        return 0;
    }
    case WM_MOUSEHWHEEL:
    case WM_MOUSEWHEEL: {
        auto [x, y] = self->Local({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
        const auto hit = self->surface.Hit(x, y);
        const bool up = GET_WHEEL_DELTA_WPARAM(w) > 0;
        if (!self->open || self->entering) return 0;
        if (self->view.HasPopup()) {
            const auto& b = self->view.body;
            if (self->view.menu.Open() || GetCapture() == window || hit.command == Cmd::DismissPopup ||
                x < b.x || x >= b.x + b.width || y < b.y || y >= b.y + b.height) return 0;
        }
        if (self->view.page == Page::Clock) {
            if (GetCapture() == window) return 0;
            const auto* head = self->view.Find({Cmd::CalendarExpand});
            if (head && y >= head->bounds.y - 4.f) {
                const int delta = GET_WHEEL_DELTA_WPARAM(w) * (msg == WM_MOUSEHWHEEL ? -1 : 1);
                if (self->view.clock.Wheel(delta)) self->RefreshCalendar();
                return 0;
            }
            const auto& list = self->view.body;
            if (y < list.y || y >= list.y + list.height) return 0;
        }
        if (msg == WM_MOUSEWHEEL && self->view.page == Page::Main && self->view.embedTray &&
            (GetCapture() != window || self->drag.Started()) && self->view.InEmbedTray(x, y, hit)) {
            if (self->view.ScrollEmbedTray(GET_WHEEL_DELTA_WPARAM(w))) {
                self->EndClick();
                self->CancelTip(true);
                self->keyFocus = self->view.hovered = {};
                if (!self->surface.ScrollEmbedded(self->view) &&
                    !self->surface.Present(self->view, self->geometry)) {
                    self->Hide();
                    return 0;
                }
                // Re-hit the newly exposed global slot even if the pointer
                // stays still. DragTray retains the original registration.
                self->Pointer(WM_MOUSEMOVE, {GET_X_LPARAM(l), GET_Y_LPARAM(l)});
            }
            return 0;
        }
        if (GetCapture() == window && self->releaseButton == WM_LBUTTONUP && !self->view.MovingTile() &&
            self->view.TileSlot(self->view.pressed) != PanelView::NoTile)
            self->DragQuickTile(hit, {GET_X_LPARAM(l), GET_Y_LPARAM(l)}, true);
        if (self->view.MovingTile() || (self->view.InTiles(x, y) && GetCapture() != window)) {
            auto& remainder = self->view.tileWheel;
            const int delta = GET_WHEEL_DELTA_WPARAM(w) * (msg == WM_MOUSEHWHEEL ? 1 : -1);
            if ((delta < 0) != (remainder < 0)) remainder = 0;
            remainder += delta;
            if (std::abs(remainder) >= WHEEL_DELTA) {
                const int direction = remainder > 0 ? 1 : -1;
                remainder %= WHEEL_DELTA;
                self->TurnTiles(direction);
            }
        } else if (msg == WM_MOUSEHWHEEL) return 0;
        else if (hit.IsSlider() && hit.command != Cmd::MediaSeek) {
            const int steps = self->view.sliderWheel.Steps(hit, GET_WHEEL_DELTA_WPARAM(w));
            if (!steps) return 0;
            const auto& panel = self->view;
            if (hit.command == Cmd::Volume) {
                if (!panel.status.audioMuted || steps > 0)
                    self->Slider(hit, (panel.status.audioMuted ? 0 : panel.status.audioVolume) + steps);
            }
            else if (hit.command == Cmd::Brightness && panel.devices.brightness)
                self->Slider(hit, *panel.devices.brightness + steps);
            else if (hit.command == Cmd::Channel && hit.index < panel.devices.mixer.size()) {
                const auto& app = panel.devices.mixer[hit.index];
                if (!app.muted || steps > 0) self->Slider(hit, (app.muted ? 0 : app.volume) + steps);
            }
        } else if (!self->sliding && self->surface.Scroll(self->view, up ? -56.f : 56.f)) {
            if (self->ShowsTray()) {
                self->ExpireClick();
                if (!self->open) return 0;
                self->tray.ClearAnchor();
            }
            self->keyFocus = self->view.hovered = {};
            self->CancelTip();
            self->surface.Input(Feedback::Hover);
            self->LoadIcons();
        }
        return 0;
    }
    case WM_IME_SETCONTEXT:
        return DefWindowProcW(window, msg, w, ImeContextFlags(w, l));
    case WM_IME_STARTCOMPOSITION:
        if (!self->SearchActive()) return 0;
        self->composing = true;
        self->PositionCandidates();
        return 0;
    case WM_IME_COMPOSITION:
        if (self->SearchActive()) self->Compose(l);
        return 0;
    case WM_IME_ENDCOMPOSITION:
        if (!self->SearchActive()) return 0;
        self->composing = false;
        self->view.preedit.clear();
        self->Invalidate();
        return 0;
    case WM_IME_CHAR:
        if (!self->SearchActive()) return 0;
        break;
    case WM_PASTE:
        self->PasteSearch();
        return 0;
    case WM_CHAR:
        if (self->suppressPopupChar && (w == VK_BACK || w == VK_SPACE)) {
            self->suppressPopupChar = false;
            return 0;
        }
        if (self->view.page == Page::Start) self->SearchChar(static_cast<wchar_t>(w));
        else self->PasswordChar(static_cast<wchar_t>(w));
        return 0;
    case WM_SYSKEYDOWN:
        if (self->view.page != Page::Start || w != VK_F10 || GetKeyState(VK_SHIFT) >= 0) break;
        [[fallthrough]];
    case WM_KEYDOWN:
        if (self->composing && self->SearchActive()) break;
        self->Key(w, (l & (1LL << 30)) != 0); return 0;
    case WM_NCHITTEST:
        // Transparent space for the shadow and spring must not intercept Dock clicks.
        if (!self->open || !self->visible || !PtInRect(&self->destination, {GET_X_LPARAM(l), GET_Y_LPARAM(l)}))
            return HTTRANSPARENT;
        return HTCLIENT;
    case WM_NCDESTROY:
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        self->hwnd = nullptr;
        break;
    }
    return DefWindowProcW(window, msg, w, l);
}

QuickPanel::QuickPanel() = default;
bool QuickPanel::StartTray(std::function<void(const TrayItem&)> attention,
                           std::function<void(const std::vector<std::wstring>&)> programs) {
    if (!impl_) impl_ = std::make_unique<Impl>();
    impl_->trayAttention = std::move(attention);
    impl_->trayPrograms = std::move(programs);
    return impl_->Create() && impl_->tray.Start(impl_->hwnd, TrayChanged);
}
void QuickPanel::StopTray() {
    if (!impl_) return;
    if (impl_->visible) impl_->Hide();
    impl_->ResetFlyout(true);
    impl_->tray.Stop();
    impl_->trayAttention = {};
    impl_->trayPrograms = {};
    impl_->programsQueued = false;
    if (impl_->hwnd) {
        KillTimer(impl_->hwnd, TrayPrograms);
        MSG stale{};
        while (PeekMessageW(&stale, impl_->hwnd, TrayChanged, TrayChanged, PM_REMOVE)) {}
    }
}
void QuickPanel::ToggleNative(const PanelAnchor& origin) {
    if (!impl_) impl_ = std::make_unique<Impl>();
    if (!impl_->Create()) return;
    // The OS may spend over a second waiting for Explorer. Serialize both
    // native flyouts off the UI thread and supersede unstarted requests.
    // Dismiss synchronously so a pending 280 ms Settle timer cannot fire Hide()
    // and call backend->Begin(), which would cancel the queued native toggle.
    if (impl_->open || impl_->visible) impl_->Hide();
    impl_->backend->Begin();
    impl_->backend->Queue(impl_->hwnd, {}, [origin]() -> std::function<void()> {
        auto r = origin.capsule;
        const int gap = MulDiv(6, origin.dpi, 96);
        POINT p{(r.left + r.right) / 2, (r.top + r.bottom) / 2};
        auto placement = TrayPlacement::Above;
        switch (origin.edge) {
        case dock::Edge::Bottom: r.top = origin.bar.top; p.y = r.top - gap; break;
        case dock::Edge::Top: placement = TrayPlacement::Below; r.bottom = origin.bar.bottom; p.y = r.bottom + gap; break;
        case dock::Edge::Left: placement = TrayPlacement::Right; r.right = origin.bar.right; p.x = r.right + gap; break;
        case dock::Edge::Right: placement = TrayPlacement::Left; r.left = origin.bar.left; p.x = r.left - gap; break;
        }
        if (origin.background) ToggleTrayOverflow(p, placement);
        else ToggleNativeQuickSettings(r, placement);
        return {};
    });
}
std::shared_ptr<const WidgetBitmap> QuickPanel::StatusImage(const DockSystemTrayStatus& status,
                                                          const DockStatusLayout& layout) {
    if (!impl_) impl_ = std::make_unique<Impl>();
    if (!impl_->Create() || !impl_->surface.Attach(impl_->visual)) return {};
    PanelView idle;
    idle.status = status;
    idle.usage.rings = status.usageRings;
    idle.layout = layout;
    idle.networkName = status.network;
    idle.theme.dark = !status.lightTheme;
    idle.theme.accent = status.usageAccent;
    return impl_->surface.StatusImage(idle);
}
QuickPanel::~QuickPanel() = default;
void QuickPanel::Stop() { impl_.reset(); }
void QuickPanel::SetEmbedTray(bool enabled) {
    if (!impl_) {
        if (!enabled) return;
        impl_ = std::make_unique<Impl>();
    }
    if (impl_->embedTray == enabled && impl_->view.embedTray == enabled) return;
    impl_->embedTray = enabled;
    impl_->view.embedTray = enabled;
    if (impl_->open && impl_->view.page == Page::Main) {
        impl_->ResetInteraction();
        impl_->EnterTray();
        if (!impl_->Paint()) impl_->Hide();
    }
}
bool QuickPanel::EmbedTray() const { return impl_ && impl_->embedTray; }
void QuickPanel::Hide() {
    if (IsOpen()) impl_->Hide();
    else if (impl_ && impl_->backend) impl_->backend->Begin();
}
// Keep toasts out from the first composed frame through the closing animation.
bool QuickPanel::IsOpen() const { return impl_ && (impl_->open || impl_->visible); }
bool QuickPanel::Visible() const { return impl_ && impl_->visible && IsWindowVisible(impl_->hwnd); }
bool QuickPanel::IsTrayPopup(HWND window) const {
    return impl_ && (impl_->flyout.Owns(window) || impl_->IsRetiringWindow(window) ||
                     (impl_->trackingMenu && impl_->menuWindow.Matches(window)));
}
bool QuickPanel::Contains(POINT p) const {
    if (!Visible()) return false;
    if (PtInRect(&impl_->destination, p)) return true;
    if (!impl_->flyout.Active() && !impl_->trackingMenu) return false;
    const HWND under = WindowFromPoint(p);
    if (impl_->trackingMenu && impl_->menuWindow.Matches(under)) return true;
    if (!impl_->flyout.Active() || !impl_->flyout.Owns(under)) return false;
    const HWND root = GetAncestor(under, GA_ROOT);
    return IsPointOnPopupSurface(root, under, p, impl_->dpi, false, false);
}
bool QuickPanel::DismissToStatus(HWND owner) {
    if (!owner || !Visible() || impl_->anchor.statusOwner != owner || !impl_->anchor.expanded ||
        impl_->anchor.entry == Page::Start) return false;
    // The mouse hook and WM_ACTIVATE can arrive in either order. Close is
    // idempotent and Hide returns the capsule exactly once, even without motion.
    impl_->Close(true);
    return true;
}
bool QuickPanel::Toggle(PanelAnchor anchor, const DockSnapshot& snapshot, Action action) {
    if (!impl_) impl_ = std::make_unique<Impl>();
    return impl_->Toggle(anchor, snapshot, std::move(action));
}
void QuickPanel::Update(const DockSnapshot& snapshot) {
    if (!impl_ || !impl_->open) return;
    impl_->CheckTrayMenu(false);
    if (!impl_->open) return;
    if (window_layer::Suppressed(impl_->hwnd) ||
        impl_->nativeFlyoutTransition.ShouldHide(
            AnimationSeconds() - impl_->changedAt > .2, impl_->trackingMenu,
            QueryNativeFlyoutState(), GetForegroundWindow())) {
        Hide();
        return;
    }
    const auto& old = impl_->view.status;
    const auto& next = snapshot.status;
    const bool paletteChanged = old.usageAccent != next.usageAccent;
    const bool trayChanged = impl_->ShowsTray() && impl_->TrayNoticesChanged(snapshot);
    if (impl_->view.page == Page::Background) {
        if (!paletteChanged && !trayChanged) return;
        impl_->SetStatus(snapshot);
        impl_->Invalidate();
        return;
    }
    const bool powerChanged = impl_->view.menu.owner.command != Cmd::SessionMenu &&
        impl_->view.updatePending != snapshot.updatePending;
    if (impl_->view.page == Page::Clock) {
        if (impl_->RefreshClock(snapshot) || paletteChanged || old.time != next.time || old.date != next.date ||
            impl_->view.quiet != snapshot.quiet || impl_->view.focus != snapshot.focus) {
            impl_->SetStatus(snapshot);
            impl_->Invalidate();
        }
        return;
    }
    if (impl_->view.page == Page::Start && !paletteChanged && !powerChanged) return;
    const bool usageCardsChanged = impl_->view.usage.cards != snapshot.usage.cards;
    if (impl_->view.page == Page::Usage && (impl_->view.usage.lines != snapshot.usage.lines || usageCardsChanged))
        impl_->view.message.clear();
    if (!paletteChanged && !powerChanged && !trayChanged && old.usageRings == next.usageRings &&
        (impl_->view.page != Page::Usage || (impl_->view.usage.lines == snapshot.usage.lines &&
        !usageCardsChanged &&
        impl_->view.usage.refreshing == snapshot.usage.refreshing &&
        impl_->view.usage.cliUnavailable == snapshot.usage.cliUnavailable)) && old.time == next.time && old.date == next.date && old.input == next.input &&
        old.imeBadge == next.imeBadge && old.capsLock == next.capsLock &&
        old.audioVolume == next.audioVolume && old.audioMuted == next.audioMuted && old.audioAvailable == next.audioAvailable &&
        old.networkConnected == next.networkConnected && old.networkEthernet == next.networkEthernet &&
        old.networkWifi == next.networkWifi && old.networkSignal == next.networkSignal &&
        old.batteryAvailable == next.batteryAvailable && old.batteryPercent == next.batteryPercent &&
        old.batteryAc == next.batteryAc && old.batteryCharging == next.batteryCharging &&
        old.batteryPowerSaver == next.batteryPowerSaver && old.batteryLabel == next.batteryLabel &&
        impl_->view.networkName == snapshot.network &&
        impl_->view.quiet == snapshot.quiet && impl_->view.focus == snapshot.focus) return;
    impl_->SetStatus(snapshot);
    impl_->Invalidate();
}
}  // namespace lume::platform::windows::control_center
