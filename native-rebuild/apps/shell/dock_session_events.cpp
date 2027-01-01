#include "apps/shell/dock_session_impl.h"
#include "apps/shell/dock_shortcut_policy.h"
#include "platform/windows/dock/dock_minimize_target.h"

namespace lume::shell {
using namespace platform::windows;
using namespace dock_session_internal;
namespace {
DockSystemTrayStatus ReadLiveTrayStatus(HWND targetForeground, const dock_sources::ImeStatus* cachedIme = nullptr) {
    DockSystemTrayStatus status;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t timeBuf[32]{};
    wchar_t timeFmt[8]{};
    if (GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_ITIME, timeFmt, ARRAYSIZE(timeFmt)) > 0 && timeFmt[0] == L'0') {
        const int hour12 = (now.wHour % 12) == 0 ? 12 : (now.wHour % 12);
        swprintf_s(timeBuf, L"%d:%02d", hour12, now.wMinute);
    } else {
        swprintf_s(timeBuf, L"%02d:%02d", now.wHour, now.wMinute);
    }
    static constexpr const wchar_t* shortDays[] = {
        L"周日", L"周一", L"周二", L"周三", L"周四", L"周五", L"周六"
    };
    static constexpr const wchar_t* weekdays[] = {
        L"星期日", L"星期一", L"星期二", L"星期三", L"星期四", L"星期五", L"星期六"
    };
    const wchar_t* shortDay = now.wDayOfWeek < 7 ? shortDays[now.wDayOfWeek] : L"";
    const wchar_t* weekday = now.wDayOfWeek < 7 ? weekdays[now.wDayOfWeek] : L"";
    wchar_t dateBuf[32]{};
    swprintf_s(dateBuf, L"%s %d", shortDay, now.wDay);
    wchar_t tipBuf[96]{};
    swprintf_s(tipBuf, L"%04d/%d/%d %s", now.wYear, now.wMonth, now.wDay, weekday);
    status.time = timeBuf;
    status.date = dateBuf;
    status.clockTooltip = tipBuf;
    const auto ime = cachedIme ? *cachedIme : dock_sources::ReadForegroundImeStatus(targetForeground);
    status.input = ime.shortLabel;
    status.imeBadge = ime.imeBadge;
    status.inputChinese = ime.isChinese;
    status.capsLock = ime.capsLock;
    if (ime.capsLock) {
        status.inputTooltip = ime.fullLabel.empty()
            ? L"大写锁定 (A)"
            : (L"大写锁定 · " + ime.fullLabel);
    } else {
        status.inputTooltip = ime.fullLabel.empty() ? L"输入法" : ime.fullLabel;
    }
    return status;
}
std::string LowerAsciiCopy(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) out.push_back(c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
    return out;
}
bool IsTransientTopmostMenu(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd)) return false;
    wchar_t cls[64]{};
    if (GetClassNameW(hwnd, cls, ARRAYSIZE(cls))) {
        if (wcscmp(cls, L"#32768") == 0 ||
            wcscmp(cls, L"LumeShellContextMenuOwner") == 0 ||
            wcscmp(cls, L"ControlCenterWindow") == 0 ||
            wcscmp(cls, L"TopLevelWindowForOverflowXamlIsland") == 0 ||
            wcscmp(cls, L"NotifyIconOverflowWindow") == 0 ||
            wcscmp(cls, L"Xaml_WindowedPopupClass") == 0) {
            return true;
        }
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId()) return false;
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const bool ordinaryApp = ((style & WS_THICKFRAME) != 0) || ((style & WS_MAXIMIZEBOX) != 0) ||
                             ((style & WS_CAPTION) == WS_CAPTION);
    if (ordinaryApp) return false;
    return (ex & WS_EX_TOPMOST) != 0 && ((style & WS_POPUP) != 0 || (ex & WS_EX_TOOLWINDOW) != 0);
}
bool CurrentDesktopAcceptsInput() {
    const HDESK input = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!input) return false;
    const HDESK thread = GetThreadDesktop(GetCurrentThreadId());
    wchar_t inputName[256]{}, threadName[256]{};
    DWORD bytes = 0;
    const bool active = thread && GetUserObjectInformationW(input, UOI_NAME, inputName, sizeof(inputName), &bytes) &&
        GetUserObjectInformationW(thread, UOI_NAME, threadName, sizeof(threadName), &bytes) && _wcsicmp(inputName, threadName) == 0;
    CloseDesktop(input);
    return active;
}
bool ExplorerTaskbarAt(POINT point) {
    const HWND hit = WindowFromPoint(point);
    const HWND tray = hit ? GetAncestor(hit, GA_ROOT) : nullptr;
    if (!IsExplorerTaskbar(tray)) return false;
    const auto exStyle = GetWindowLongPtrW(tray, GWL_EXSTYLE);
    if ((exStyle & (WS_EX_LAYERED | WS_EX_TRANSPARENT)) == (WS_EX_LAYERED | WS_EX_TRANSPARENT)) {
        COLORREF key = 0; BYTE alpha = 255; DWORD flags = 0;
        if (GetLayeredWindowAttributes(tray, &key, &alpha, &flags) && (flags & LWA_ALPHA) && alpha == 0)
            return false;
    }
    // When Windows native auto-hide taskbar is retracted, Shell_TrayWnd keeps a
    // 2px edge strip on screen (e.g. y=1438..1440). Treat only a visibly expanded
    // taskbar (> 8px inside the monitor) as blocking bottom-edge Dock summon.
    RECT trayRect{};
    MONITORINFO mon{sizeof(mon)};
    if (GetWindowRect(tray, &trayRect) &&
        GetMonitorInfoW(MonitorFromWindow(tray, MONITOR_DEFAULTTONEAREST), &mon)) {
        RECT visiblePart{};
        if (!IntersectRect(&visiblePart, &trayRect, &mon.rcMonitor)) return false;
        const LONG visW = visiblePart.right - visiblePart.left;
        const LONG visH = visiblePart.bottom - visiblePart.top;
        if (std::min(visW, visH) <= 8) return false;
    }
    return true;
}
}  // namespace

namespace dock_session_internal {
std::string StemLower(std::string_view path) {
    const auto slash = path.find_last_of("\\/");
    auto file = slash == std::string_view::npos ? path : path.substr(slash + 1);
    const auto dot = file.find_last_of('.');
    if (dot != std::string_view::npos) file = file.substr(0, dot);
    return LowerAsciiCopy(file);
}
bool MatchesAttentionSourceName(std::string_view stemOrName, std::string_view source) {
    const auto lower = LowerAsciiCopy(stemOrName);
    if (source == "qq") return lower == "qq" || lower == "ntqq";
    if (source == "wechat") return lower == "wechat" || lower == "weixin" || stemOrName == u8"微信";
    return false;
}
bool ItemMatchesAttentionSource(const dock::Item& item, std::string_view source) {
    if (!item.runningProgram.empty() && MatchesAttentionSourceName(StemLower(item.runningProgram), source)) return true;
    if (!item.target.empty() && MatchesAttentionSourceName(StemLower(item.target), source)) return true;
    if (!item.path.empty() && MatchesAttentionSourceName(StemLower(item.path), source)) return true;
    if (!item.name.empty() && MatchesAttentionSourceName(item.name, source)) return true;
    return false;
}
bool OwnIgnoredForeground(HWND hwnd) {
    if (!hwnd) return true;
    wchar_t cls[64]{};
    if (!GetClassNameW(hwnd, cls, ARRAYSIZE(cls))) return false;
    return wcscmp(cls, lume::window_ids::DockIconsClass) == 0 ||
           wcscmp(cls, lume::window_ids::DockBarClass) == 0 ||
           wcscmp(cls, lume::window_ids::WidgetMenuClass) == 0 ||
           wcscmp(cls, lume::window_ids::TrayClass) == 0 ||
           wcscmp(cls, L"HaloDesk.QuickPanel") == 0 ||
           wcscmp(cls, L"ControlCenterWindow") == 0 ||
           wcscmp(cls, L"TopLevelWindowForOverflowXamlIsland") == 0 ||
           wcscmp(cls, L"NotifyIconOverflowWindow") == 0;
}
}  // namespace dock_session_internal

bool DockSession::Impl::WantsSmartEdgeReveal() const {
    return ready && helper && !stopped && !summonCapturing && prefs.enabled && prefs.topmost;
}
bool DockSession::Impl::WantsEdgeSummon() const {
    if (options.verification || gameWindow || interactionDock) return false;
    return WantsSmartEdgeReveal() ||
        (ready && helper && !stopped && !gameIdle && !summonCapturing && prefs.enabled && prefs.summonEnabled &&
         prefs.summonMode == dock::SummonMode::Edge);
}
void DockSession::Impl::SyncMouseHookState(bool resetEdge, bool cancelPending) {
    if (!mouseState) return;
    const bool taskbarHidden = options.taskbarFullyHidden && options.taskbarFullyHidden();
    lastSyncedTaskbarHidden = taskbarHidden;
    std::optional<POINT> cursor;
    if (resetEdge && !options.verification) {
        POINT pt{};
        if (GetCursorPos(&pt)) cursor = pt;
    }
    auto nextScreens = std::make_shared<std::vector<DisplayMonitor>>(projected);
    auto nextSpans = std::make_shared<std::vector<RECT>>();
    nextSpans->reserve(projected.size());
    for (std::size_t slot = 0; slot < projected.size(); ++slot)
        nextSpans->push_back(slot < docks.size() ? docks[slot]->ScreenBounds() : RECT{});
    std::lock_guard<std::mutex> lock(mouseState->mutex);
    mouseState->helper = helper;
    mouseState->wantsEdge = WantsEdgeSummon();
    mouseState->summoned = summoned;
    mouseState->taskbarHidden = taskbarHidden;
    mouseState->edge = prefs.edge;
    mouseState->projected = std::move(nextScreens);
    mouseState->dockSpans = std::move(nextSpans);
    if (resetEdge) { mouseState->resetEdge = true; mouseState->resetCursor = cursor; }
    if (cancelPending) mouseState->cancelPending = true;
}
bool DockSession::Impl::EnsureSummonMouseHook() {
    if (options.verification) {
        ReleaseSummonMouseHook();
        return true;
    }
    SyncMouseHookState();
    if (mouseThread.joinable()) {
        if (mouseHookOk.load()) return true;
        bool exited = false;
        if (mouseSync) {
            std::lock_guard<std::mutex> lock(mouseSync->mutex);
            exited = mouseSync->exited;
        }
        if (!exited) return false;
        mouseThread.join();
        mouseSync.reset();
        mouseThreadId.store(0);
    }
    auto sync = std::make_shared<MouseHookStartSync>();
    mouseSync = sync;
    mouseHookOk.store(false);
    mouseThreadId.store(0);
    auto state = mouseState;
    std::atomic<DWORD>* outTid = &mouseThreadId;
    std::atomic_bool* outOk = &mouseHookOk;
    mouseThread = std::thread([state, sync, outTid, outOk] {
        MSG init{};
        PeekMessageW(&init, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
        const DWORD tid = GetCurrentThreadId();
        bool cancelledEarly = false;
        {
            std::lock_guard<std::mutex> lock(sync->mutex);
            sync->tid = tid;
            outTid->store(tid);
            cancelledEarly = sync->cancelled;
            if (cancelledEarly) {
                sync->ok = false;
                sync->ready = true;
                sync->exited = true;
            }
        }
        if (cancelledEarly) {
            outTid->store(0);
            sync->cv.notify_all();
            return;
        }
        hookState = state;
        hookPendingSlot.reset();
        hookHandle = SetWindowsHookExW(WH_MOUSE_LL, SummonMouse, GetModuleHandleW(nullptr), 0);
        const bool installed = hookHandle != nullptr;
        bool shouldRun = false;
        {
            std::lock_guard<std::mutex> lock(sync->mutex);
            sync->ok = installed && !sync->cancelled;
            outOk->store(sync->ok);
            sync->ready = true;
            shouldRun = sync->ok;
        }
        sync->cv.notify_all();
        if (shouldRun) {
            MSG msg{};
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        if (hookHandle) {
            UnhookWindowsHookEx(hookHandle);
            hookHandle = nullptr;
        }
        hookPendingSlot.reset();
        hookState.reset();
        outOk->store(false);
        outTid->store(0);
        {
            std::lock_guard<std::mutex> lock(sync->mutex);
            sync->exited = true;
        }
        sync->cv.notify_all();
    });
    std::unique_lock<std::mutex> lock(sync->mutex);
    sync->cv.wait_for(lock, std::chrono::milliseconds(1500), [&] { return sync->ready; });
    return mouseHookOk.load();
}
void DockSession::Impl::ReleaseSummonMouseHook() {
    if (mouseState) {
        std::lock_guard<std::mutex> lock(mouseState->mutex);
        mouseState->helper = nullptr;
        mouseState->wantsEdge = false;
        mouseState->summoned = false;
    }
    if (mouseSync) {
        DWORD tid = 0;
        {
            std::lock_guard<std::mutex> lock(mouseSync->mutex);
            mouseSync->cancelled = true;
            tid = mouseSync->tid;
        }
        if (tid) PostThreadMessageW(tid, WM_QUIT, 0, 0);
    } else if (const DWORD tid = mouseThreadId.load()) {
        PostThreadMessageW(tid, WM_QUIT, 0, 0);
    }
    if (mouseThread.joinable()) mouseThread.join();
    mouseSync.reset();
    mouseThreadId.store(0);
    mouseHookOk.store(false);
}
void DockSession::Impl::CancelEdgeSummon() {
    if (edgeSummonAt && helper) KillTimer(helper, EdgeSummonTimer);
    edgeSummonAt = 0;
    pendingEdgeSummon.reset();
    SyncMouseHookState(false, true);
}
void DockSession::Impl::ResetSummonEdge() {
    CancelEdgeSummon();
    if (!WantsEdgeSummon()) { SyncMouseHookState(); return; }
    SyncMouseHookState(true, true);
}
bool DockSession::Impl::SmoothStart() const { return prefs.startMenuUsesSmooth && !prefs.startMenuUsesLaunchpad; }
void DockSession::Impl::SyncPanelShortcut() {
    const auto route = SelectDockShortcuts(helper && ready && !stopped && prefs.enabled,
        options.verification, gameIdle, gameWindow != nullptr, summonCapturing, prefs.nativeSystemPanel, SmoothStart());
    const UINT start = route.win == DockWinAction::ToggleDock ? ToggleGameDock :
                       route.win == DockWinAction::SmoothStart ? OpenSmoothStart : 0;
    if (!start && !route.quickPanel) {
        panelShortcut.Stop();
    } else if (!panelShortcut.Start(helper, route.quickPanel ? OpenControlCenter : 0, start)) {
        diag::Log("dock", "Unable to register panel shortcuts");
    }
}
void DockSession::Impl::UpdateLaunchpadHotkey() {
    if (launchpadHotkeyRegistered && helper) UnregisterHotKey(helper, LaunchpadHotkeyId);
    launchpadHotkeyRegistered = false;
    if (!helper || !ready || !prefs.enabled || !prefs.launchpadEnabled || options.verification) return;
    const auto spec = dock::ParseHotkeyString(launchpadHotkeyStr);
    if (!spec.valid) return;
    UINT modifiers = MOD_NOREPEAT;
    if (spec.modifiers & 1) modifiers |= MOD_ALT;
    if (spec.modifiers & 2) modifiers |= MOD_CONTROL;
    if (spec.modifiers & 4) modifiers |= MOD_SHIFT;
    if (spec.modifiers & 8) modifiers |= MOD_WIN;
    launchpadHotkeyRegistered = RegisterHotKey(helper, LaunchpadHotkeyId, modifiers, spec.vk) != FALSE;
}
void DockSession::Impl::UpdateSummonTriggers(bool resetEdge) {
    if (summonHotkeyRegistered && helper) UnregisterHotKey(helper, SummonHotkeyId);
    summonHotkeyRegistered = false;
    UpdateLaunchpadHotkey();
    SyncPanelShortcut();
    const auto code = prefs.summonShortcutCode;
    if (!prefs.enabled || (!interactionDock && !prefs.topmost &&
        (!prefs.summonEnabled || (prefs.summonMode == dock::SummonMode::Shortcut && !code)))) EndSummon();
    if (WantsEdgeSummon()) {
        if (resetEdge || !mouseThread.joinable()) ResetSummonEdge();
        else SyncMouseHookState();
        EnsureSummonMouseHook();
    } else {
        CancelEdgeSummon();
        if (!summoned) ReleaseSummonMouseHook();
        else SyncMouseHookState();
    }
    if (!helper || !ready || !prefs.enabled || !prefs.summonEnabled || !code || summonCapturing ||
        prefs.summonMode != dock::SummonMode::Shortcut || options.verification) return;
    const unsigned encoded = code / 256;
    UINT modifiers = MOD_NOREPEAT;
    if (encoded & 1) modifiers |= MOD_ALT;
    if (encoded & 2) modifiers |= MOD_CONTROL;
    if (encoded & 4) modifiers |= MOD_SHIFT;
    if (encoded & 8) modifiers |= MOD_WIN;
    summonHotkeyRegistered = RegisterHotKey(helper, SummonHotkeyId, modifiers, code % 256) != FALSE;
}
void DockSession::Impl::StopSmartHidePoll() {
    if (helper) KillTimer(helper, SmartHideTimer);
    smartSummoned = false;
    smartLeaveAt = 0;
}
bool DockSession::Impl::CursorNearSummonedDock(POINT cursor) const {
    if (summonedSlot >= docks.size() || summonedSlot >= projected.size()) return false;
    if (HitSummonedDock(cursor) || docks[summonedSlot]->ContainsPreviewPoint(cursor)) return true;
    RECT zone = docks[summonedSlot]->ScreenBounds();
    if (IsRectEmpty(&zone)) return false;
    const auto& screen = projected[summonedSlot].bounds;
    constexpr LONG margin = 10, headroom = 18;
    switch (prefs.edge) {
    case dock::Edge::Top:
        zone.top = screen.top; zone.bottom += headroom; zone.left -= margin; zone.right += margin; break;
    case dock::Edge::Left:
        zone.left = screen.left; zone.right += headroom; zone.top -= margin; zone.bottom += margin; break;
    case dock::Edge::Right:
        zone.right = screen.right; zone.left -= headroom; zone.top -= margin; zone.bottom += margin; break;
    default:
        zone.bottom = screen.bottom; zone.top -= headroom; zone.left -= margin; zone.right += margin; break;
    }
    return PtInRect(&zone, cursor) != FALSE;
}
bool DockSession::Impl::DockInteractionActive() const {
    return docks[summonedSlot]->BusyInteracting() || pendingMenu.has_value() || launchpad.Visible() ||
           collectionPopup.Visible() || control_center::IsQuickSettingsOpen() ||
           control_center::IsTrayOverflowOpen() || IsTransientTopmostMenu(GetForegroundWindow());
}
void DockSession::Impl::PollSmartHide() {
    if (!smartSummoned || !summoned || summonedSlot >= docks.size()) {
        StopSmartHidePoll();
        return;
    }
    if (!docks[summonedSlot]->IsTemporarilySummoned()) {
        EndSummon();
        return;
    }
    if (quickPanel.Visible() || DockInteractionActive()) {
        smartLeaveAt = 0;
        return;
    }
    POINT cursor{};
    if (!GetCursorPos(&cursor) || CursorNearSummonedDock(cursor)) {
        smartLeaveAt = 0;
        return;
    }
    const auto now = GetTickCount64();
    if (!smartLeaveAt) { smartLeaveAt = now; return; }
    if (now - smartLeaveAt >= SmartHideLeaveMs) EndSummon();
}
void DockSession::Impl::EndSummon() {
    dismissOnStatusReturn = false;
    CancelEdgeSummon();
    StopSmartHidePoll();
    const bool wasSummoned = summoned;
    summoned = false;
    const HWND interaction = std::exchange(interactionDock, nullptr);
    if (interaction) {
        quickPanel.Hide();
        collectionPopup.Hide();
        launchpad.Hide();
        window_layer::EndDockInteraction(interaction);
    }
    SyncMouseHookState(false, true);
    if (!WantsEdgeSummon()) ReleaseSummonMouseHook();
    if (wasSummoned && summonedSlot < docks.size()) docks[summonedSlot]->RestoreDesktopLayer();
    if (interaction) SyncGameIdle();
}
void DockSession::Impl::DismissSummonedDock(POINT point) {
    if (!summoned || summonedSlot >= docks.size() || HitSummonedDock(point)) return;
    // A modal menu or panel can consume the click before the hook's posted
    // message arrives. Let it finish without dropping the whole interaction.
    if (interactionDock && (quickPanel.IsOpen() || launchpad.Visible() || collectionPopup.Visible() ||
        docks[summonedSlot]->BusyInteracting() || docks[summonedSlot]->ContainsPreviewPoint(point))) return;
    // While a status panel is open it owns the capsule pixels. Keep the
    // complete Dock up until the panel has handed the capsule back. Arm
    // before calling Close because reduced motion completes synchronously.
    dismissOnStatusReturn = true;
    if (!quickPanel.DismissToStatus(docks[summonedSlot]->Handle())) EndSummon();
}
void DockSession::Impl::RaiseDock(std::size_t slot, bool allowFullscreen, bool smartAutoHide) {
    if (slot >= projected.size() || !docks[slot]->SummonTemporarily(allowFullscreen)) return;
    if (!EnsureSummonMouseHook()) { docks[slot]->RestoreDesktopLayer(); return; }
    activeSlot = summonedSlot = slot;
    summoned = true;
    smartSummoned = smartAutoHide;
    smartLeaveAt = 0;
    SyncMouseHookState();
    if (smartAutoHide && helper) SetTimer(helper, SmartHideTimer, SmartHidePollMs, nullptr);
}
bool DockSession::Impl::OwnsGameInteraction(HWND foreground) const {
    if (!interactionDock || !gameWindow || !summoned || summonedSlot >= docks.size()) return false;
    DWORD pid = 0;
    if (!GetWindowThreadProcessId(gameWindow, &pid) || pid != gamePid) return false;
    if (!foreground || foreground == gameWindow || docks[summonedSlot]->OwnsInputWindow(foreground)) return true;
    if (window_layer::BelongsToDock(foreground, interactionDock)) return true;
    return pendingMenu.has_value() || quickPanel.IsOpen() || quickPanel.IsTrayPopup(foreground) ||
           launchpad.Visible() || collectionPopup.Visible() || IsTransientTopmostMenu(foreground) ||
           control_center::IsQuickSettingsOpen() || control_center::IsTrayOverflowOpen();
}
void DockSession::Impl::ToggleGameInteraction() {
    if (!helper || !ready || stopped || !prefs.enabled || summonCapturing || !gameWindow) return;
    const HWND game = gameWindow;
    DWORD pid = 0;
    const bool alive = GetWindowThreadProcessId(game, &pid) && pid == gamePid;
    if (interactionDock) {
        const HWND foreground = GetForegroundWindow();
        // An outgoing panel can still be visible after Alt+Tab. It is not
        // permission to take focus back from the newly selected application.
        const bool giveBack = alive && !options.verification && foreground != game &&
            (foreground == interactionDock || window_layer::BelongsToDock(foreground, interactionDock));
        EndSummon();
        if (giveBack && game == gameWindow && GetWindowThreadProcessId(game, &pid) && pid == gamePid) {
            if (IsIconic(game)) ShowWindowAsync(game, SW_RESTORE);
            SetForegroundWindow(game);
        }
        return;
    }
    if (!alive || (!options.verification && (GetForegroundWindow() != game || !CurrentDesktopAcceptsInput()))) return;
    if (summoned) EndSummon();
    // Resuming telemetry below refreshes the task list. Do not synchronously
    // enumerate Explorer and all windows twice on a warm Win press.
    if ((!checkedScreens || projected.empty()) && !Refresh(true)) return;
    if (projected.empty()) return;
    // Prefer the game's display. A single-screen configuration can still
    // intentionally point at a different monitor.
    const HMONITOR monitor = MonitorFromWindow(game, MONITOR_DEFAULTTONEAREST);
    std::size_t slot = 0;
    for (std::size_t i = 0; i < projected.size(); ++i) {
        if (MonitorFromRect(&projected[i].bounds, MONITOR_DEFAULTTONULL) == monitor) { slot = i; break; }
    }
    RaiseDock(slot, true, false);
    if (!summoned) return;
    const HWND root = docks[slot]->Handle();
    if (!window_layer::BeginDockInteraction(root)) { EndSummon(); return; }
    interactionDock = root;
    SyncGameIdle();
    // An explicit request may take foreground so a game that captures its
    // pointer on focus can yield it. Do not alter the game's capture or clip.
    if (!options.verification && interactionDock == root && GetForegroundWindow() == game)
        SetForegroundWindow(root);
}
void DockSession::Impl::BeginShortcutSummon() {
    if (stopped || summonCapturing || !prefs.enabled || !prefs.summonEnabled ||
        prefs.summonMode != dock::SummonMode::Shortcut || !prefs.summonShortcutCode ||
        (!summonHotkeyRegistered && !options.verification)) return;
    if (summoned) {
        if (summonedSlot < docks.size() && docks[summonedSlot]->IsTemporarilySummoned()) {
            EndSummon();
            return;
        }
        EndSummon();
    }
    POINT cursor{};
    if (!options.verification && GetCursorPos(&cursor)) for (std::size_t slot = 0; slot < projected.size(); ++slot)
        if (PtInRect(&projected[slot].bounds, cursor)) { activeSlot = slot; break; }
    if (gameIdle) Refresh(true);
    RaiseDock(activeSlot, true);
}
void DockSession::Impl::BeginEdgeSummon(bool dwellElapsed) {
    if (!pendingEdgeSummon) return;
    if (dwellElapsed && (!edgeSummonAt || GetTickCount64() < edgeSummonAt)) return;
    if (!dwellElapsed && edgeSummonAt) return;
    const auto slot = *pendingEdgeSummon;
    POINT cursor{};
    const RECT dockSpan = slot < docks.size() ? docks[slot]->ScreenBounds() : RECT{};
    const bool nativeHidden = options.taskbarFullyHidden && options.taskbarFullyHidden();
    const bool occupied = !nativeHidden && slot < projected.size() && DockSummonEdge::Occupied(projected[slot], prefs.edge);
    const LONG reboundTolerance = occupied ? 0 : 6;
    if (!WantsEdgeSummon() || slot >= projected.size() || !GetCursorPos(&cursor) ||
        !DockSummonEdge::AtSeam(cursor, projected[slot], prefs.edge, &dockSpan, nativeHidden, reboundTolerance) ||
        !CurrentDesktopAcceptsInput() || (!occupied && !nativeHidden && ExplorerTaskbarAt(cursor)) ||
        (summoned && docks[summonedSlot]->IsTemporarilySummoned())) {
        CancelEdgeSummon();
        return;
    }
    for (const auto button : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2}) {
        if (GetAsyncKeyState(button) < 0) { CancelEdgeSummon(); return; }
    }
    if (!dwellElapsed && occupied) {
        edgeSummonAt = GetTickCount64() + EdgeSummonDwellMs;
        if (!SetTimer(helper, EdgeSummonTimer, EdgeSummonDwellMs, nullptr)) CancelEdgeSummon();
        return;
    }
    CancelEdgeSummon();
    const bool explicitEdge = prefs.summonEnabled && prefs.summonMode == dock::SummonMode::Edge;
    if (!explicitEdge && !docks[slot]->IsAutoHidden() && !docks[slot]->IsObscured()) return;
    summoned = false;
    RaiseDock(slot, false, WantsSmartEdgeReveal());
}
bool DockSession::Impl::HitSummonedDock(POINT point) const {
    if (pendingMenu.has_value() || quickPanel.Contains(point)) return true;
    // The icon window includes transparent room for enlarged icons. Use
    // the actual hit so a click through this area dismisses the Dock.
    const HWND hit = GetAncestor(WindowFromPoint(point), GA_ROOT);
    if (!hit) return false;
    if (interactionDock && hit == gameWindow) return false;
    if (window_layer::BelongsToDock(hit, interactionDock)) return true;
    if (docks[summonedSlot]->OwnsInputWindow(hit) ||
        hit == launchpad.Handle() || hit == launchpad.SearchHandle() ||
        hit == collectionPopup.Handle()) return true;
    RECT qsRect{};
    if (control_center::QuickSettingsRect(qsRect) && PtInRect(&qsRect, point) != FALSE) return true;
    RECT ovRect{};
    if (control_center::TrayOverflowRect(ovRect) && PtInRect(&ovRect, point) != FALSE) return true;
    return IsTransientTopmostMenu(hit);
}
// Runs on its own dedicated thread with zero blocking OS calls (no
// WindowFromPoint / EnumWindows / DWM RPC), so a busy UI thread can never
// stall WH_MOUSE_LL or cause the cursor to freeze/teleport.
LRESULT CALLBACK DockSession::Impl::SummonMouse(int code, WPARAM message, LPARAM data) {
    if (code == HC_ACTION && hookState) {
        const auto& mouse = *reinterpret_cast<const MSLLHOOKSTRUCT*>(data);
        const bool click = message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN ||
                           message == WM_MBUTTONDOWN || message == WM_XBUTTONDOWN;
        if (message == WM_MOUSEMOVE || click) {
            HWND helper = nullptr;
            bool wantsEdge = false, summoned = false, doReset = false, taskbarHidden = false;
            dock::Edge edge = dock::Edge::Bottom;
            std::shared_ptr<const std::vector<DisplayMonitor>> projected;
            std::shared_ptr<const std::vector<RECT>> dockSpans;
            std::optional<POINT> resetCursor;
            {
                std::lock_guard<std::mutex> lock(hookState->mutex);
                helper = hookState->helper;
                wantsEdge = hookState->wantsEdge;
                summoned = hookState->summoned;
                taskbarHidden = hookState->taskbarHidden;
                edge = hookState->edge;
                projected = hookState->projected;
                dockSpans = hookState->dockSpans;
                if (hookState->resetEdge) {
                    doReset = true;
                    resetCursor = hookState->resetCursor;
                    hookState->resetEdge = false;
                }
                if (hookState->cancelPending) {
                    hookPendingSlot.reset();
                    hookState->cancelPending = false;
                }
            }
            if (doReset && projected) {
                hookPendingSlot.reset();
                hookEdge.Reset(resetCursor, *projected, edge, dockSpans.get(), taskbarHidden);
            }
            if (helper && projected) {
                if (message == WM_MOUSEMOVE && wantsEdge) {
                    if (hookPendingSlot) {
                        const bool validSlot = *hookPendingSlot < projected->size();
                        const RECT* span = (validSlot && dockSpans && *hookPendingSlot < dockSpans->size())
                            ? &(*dockSpans)[*hookPendingSlot] : nullptr;
                        if (!validSlot || !DockSummonEdge::AtSeam(mouse.pt, (*projected)[*hookPendingSlot], edge, span, taskbarHidden))
                            hookPendingSlot.reset();
                    }
                    const auto slot = hookEdge.Move(mouse.pt, *projected, edge, dockSpans.get(), taskbarHidden);
                    if (slot && !summoned && !hookPendingSlot &&
                        PostMessageW(helper, EdgeSummonRequested, static_cast<WPARAM>(*slot), 0))
                        hookPendingSlot = slot;
                } else if (click && summoned) {
                    PostMessageW(helper, SummonedDockDismissed,
                                 static_cast<WPARAM>(static_cast<std::uint32_t>(mouse.pt.x)),
                                 static_cast<LPARAM>(static_cast<std::uint32_t>(mouse.pt.y)));
                } else if (click && hookPendingSlot) {
                    hookPendingSlot.reset();
                    PostMessageW(helper, EdgeSummonCancelled, 0, 0);
                }
            }
        }
    }
    return CallNextHookEx(hookHandle, code, message, data);
}
void DockSession::Impl::DismissTrayNotice(std::uint64_t id) {
    const auto found = std::find_if(trayNotices.begin(), trayNotices.end(), [id](const auto& n) { return n.id == id; });
    if (found == trayNotices.end()) return;
    const auto notice = *found;
    trayNotices.erase(found);
    if (!notice.source.empty() && std::none_of(trayNotices.begin(), trayNotices.end(),
            [&](const auto& n) { return n.source == notice.source; })) {
        ClearAttentionSource(notice.source);
    } else if (!notice.program.empty() && std::none_of(trayNotices.begin(), trayNotices.end(),
            [&](const auto& n) { return n.program == notice.program; })) {
        attentionApps.erase(pathKey(OrganizerUtf8(notice.program)));
    }
    UpdateTrayStatus();
    if (helper) SetTimer(helper, SettleTimer, 15, nullptr);
}
void DockSession::Impl::ClearAllTrayAttention() {
    if (trayNotices.empty() && attentionSources.empty() && attentionApps.empty() && attentionWindows.empty()) return;
    trayNotices.clear();
    attentionSources.clear();
    attentionApps.clear();
    attentionWindows.clear();
    UpdateTrayStatus();
    if (helper) SetTimer(helper, SettleTimer, 15, nullptr);
}
void DockSession::Impl::ObserveImeForeground(HWND announced) {
    // An out-of-context foreground event may already be out of date.
    // Polling uses this same path to repair a missed event exactly once.
    const HWND fg = GetForegroundWindow();
    // A delayed B event after A -> B -> A invalidates the first A
    // without making B the target of the next sample.
    const bool crossedOtherWindow = announced && announced != fg;
    if (!fg || (fg == lastExternalForeground && !crossedOtherWindow) ||
        OwnIgnoredForeground(fg) || quickPanel.IsTrayPopup(fg)) return;
    lastExternalForeground = fg;
    liveImeReady = false;
    SyncTelemetryOptions(false, crossedOtherWindow);
}
void DockSession::Impl::UpdateTrayStatus() {
    if (!ready || (gameIdle && !summoned)) return;
    ObserveImeForeground();
    // Never replace a pending worker sample with synchronous cross-process
    // IME messages on the UI thread, or with the previous window's mode.
    if (telemetryState && !liveImeReady) {
        liveIme = {};
        liveIme.shortLabel = L"…";
    }
    trayStatus = ReadLiveTrayStatus(lastExternalForeground, telemetryState ? &liveIme : nullptr);
    if (helper && !options.verification && !gameIdle && !stopped) {
        // Deliver already scheduled reminders even when the ring is hidden.
        // No new quota reads are needed until the capsule or panel needs them.
        const auto resets = panelFeed.TakeResetCaptions();
        if ((prefs.showStatusCapsule && prefs.showStatusUsage) || quickPanel.Visible()) {
            panelFeed.Poll(helper, PanelFeedReady);
            trayStatus.usagePercent = panelFeed.Usage().used;
            trayStatus.usageRings = panelFeed.Usage().rings;
            trayStatus.usageAccent = panelFeed.Accent();
        }
        if (!resets.empty() && options.onUsageReset) options.onUsageReset(resets);
    }
    const bool autoCleared = PruneAttention();
    // A taskbar flash on its own is common during logon. Only a message
    // source or a blinking tray registration lights the background-apps
    // indicator. Pinning the same app to the Dock does not consume it.
    if (doNotDisturb) control_center::ForgetTrayPreviews(trayNotices);
    trayStatus.trayHasAttention = prefs.showStatusCapsule && prefs.showTrayBadge && !trayNotices.empty();
    if (trayStatus.trayHasAttention) trayStatus.trayAttentionTooltip = control_center::TrayNoticeSummary(trayNotices, !doNotDisturb);
    trayStatus.clockNotificationCount = ClockVisible() && prefs.showClockBadge ? systemNotifications.Count() : 0u;
    // All potentially blocking telemetry (audio COM, WLAN/adapters, battery, tray presence,
    // theme registry) is polled asynchronously on TelemetryWorker so the UI thread stays 0ms-blocked.
    trayStatus.lightTheme = liveLightTheme;
    trayStatus.audioAvailable = liveAudio.available;
    trayStatus.audioMuted = liveAudio.muted;
    trayStatus.audioVolume = liveAudio.volume;
    trayStatus.volumeHudActive = volumeHudActive;
    trayStatus.batteryAvailable = liveBattery.available;
    if (liveBattery.available) {
        trayStatus.batteryCharging = liveBattery.charging;
        trayStatus.batteryAc = liveBattery.acOnline;
        trayStatus.batteryPowerSaver = liveBattery.powerSaver;
        trayStatus.batteryPercent = liveBattery.percent;
        trayStatus.batteryLabel.clear();
        std::wstring tip = L"电池 " + std::to_wstring(liveBattery.percent) + L"%";
        if (liveBattery.charging) tip += L" · 正在充电";
        else if (liveBattery.acOnline) tip += L" · 已接通电源";
        else if (liveBattery.remainingMinutes > 0) {
            const int hrs = liveBattery.remainingMinutes / 60;
            const int mins = liveBattery.remainingMinutes % 60;
            if (hrs > 0) trayStatus.batteryLabel += std::to_wstring(hrs) + L" 小时 ";
            trayStatus.batteryLabel += std::to_wstring(mins) + L" 分钟";
            tip += L" · 预计可用 " + trayStatus.batteryLabel;
        }
        if (liveBattery.powerSaver) tip += L" · 节能模式";
        if (keepAwake) tip += L"\n保持唤醒已开启";
        trayStatus.batteryTooltip = std::move(tip);
    }
    if (doNotDisturb) {
        if (!trayStatus.clockTooltip.empty()) trayStatus.clockTooltip += L" · 勿扰已开启";
        else trayStatus.clockTooltip = L"勿扰已开启";
    }
    trayStatus.network = liveNetwork.label;
    trayStatus.networkConnected = liveNetwork.connected;
    trayStatus.networkEthernet = liveNetwork.ethernet;
    trayStatus.networkWifi = liveNetwork.wifi;
    trayStatus.networkSignal = liveNetwork.signal;
    trayStatus.networkTooltip = liveNetwork.label.empty()
        ? L"网络 · 点击选择 Wi-Fi"
        : (liveNetwork.label + (liveNetwork.wifi && liveNetwork.connected
            ? (L" · 信号 " + std::to_wstring(liveNetwork.signal) + L"% · 点击切换")
            : L" · 点击管理网络"));
    for (std::size_t slot = 0; slot < projected.size(); ++slot)
        docks[slot]->SetTrayStatus(trayStatus);
    if (quickPanel.Visible()) quickPanel.Update(PanelSnapshot());
    if (autoCleared && helper) SetTimer(helper, SettleTimer, 15, nullptr);
}
bool DockSession::Impl::PruneAttention() {
    constexpr ULONGLONG ttl = 15ULL * 60ULL * 1000ULL;
    const auto now = GetTickCount64();
    const auto expired = [now, ttl](ULONGLONG time) { return now >= time && now - time > ttl; };
    const auto prune = [](auto& entries, const auto& stale) {
        const auto count = entries.size();
        for (auto it = entries.begin(); it != entries.end();) {
            if (stale(*it)) it = entries.erase(it);
            else ++it;
        }
        return entries.size() != count;
    };
    const auto windows = prune(attentionWindows, [&](const auto& w) {
        return expired(w.second) || !IsWindow(reinterpret_cast<HWND>(w.first));
    });
    const auto apps = prune(attentionApps, [&](const auto& app) { return expired(app.second); });
    const auto sources = prune(attentionSources, [&](const auto& source) { return expired(source.second); });
    const bool tray = EraseTrayNotices([&](const auto& notice) { return expired(notice.time); });
    return windows || apps || sources || tray;
}
void DockSession::Impl::ClearAttentionForItem(const dock::Item& item) {
    bool changed = EraseTrayNotices([&](const auto& notice) {
        if (!notice.source.empty() && ItemMatchesAttentionSource(item, notice.source)) return true;
        if (notice.program.empty()) return false;
        const auto key = pathKey(OrganizerUtf8(notice.program));
        return key == pathKey(item.runningProgram) || key == pathKey(item.target) || key == pathKey(item.path);
    });
    if (item.window) changed |= attentionWindows.erase(item.window) > 0;
    for (const auto* p : {&item.runningProgram, &item.target, &item.path}) {
        if (!p->empty()) changed |= attentionApps.erase(pathKey(*p)) > 0;
    }
    for (const char* source : {"qq", "wechat"}) {
        if (ItemMatchesAttentionSource(item, source)) changed |= attentionSources.erase(source) > 0;
    }
    if (changed) {
        UpdateTrayStatus();
        if (helper) SetTimer(helper, SettleTimer, 15, nullptr);
    }
}
bool DockSession::Impl::EraseAttentionForWindow(HWND hwnd) {
    if (!hwnd || (attentionWindows.empty() && attentionApps.empty() && attentionSources.empty() && trayNotices.empty()))
        return false;
    const HWND root = GetAncestor(hwnd, GA_ROOT);
    const HWND fg = GetForegroundWindow();
    const HWND fgRoot = fg ? GetAncestor(fg, GA_ROOT) : nullptr;
    if (!root || root != fgRoot || OwnIgnoredForeground(root) ||
        quickPanel.IsTrayPopup(root) || !control_center::IsAttentionTarget(root)) return false;
    bool changed = attentionWindows.erase(reinterpret_cast<std::uint64_t>(hwnd)) > 0;
    if (root != hwnd) changed |= attentionWindows.erase(reinterpret_cast<std::uint64_t>(root)) > 0;
    DWORD pid = 0;
    GetWindowThreadProcessId(root, &pid);
    const auto exe = dock_sources::ExecutablePathForPid(pid);
    const auto utf8 = exe.empty() ? std::string{} : OrganizerUtf8(exe);
    const auto key = utf8.empty() ? std::string{} : pathKey(utf8);
    const auto stem = utf8.empty() ? std::string{} : StemLower(utf8);
    changed |= EraseTrayNotices([&](const auto& n) {
        return control_center::TrayNoticeFrom(n, pid, exe) ||
            (n.program.empty() && !stem.empty() && MatchesAttentionSourceName(stem, n.source));
    });
    if (!key.empty()) changed |= attentionApps.erase(key) > 0;
    if (!stem.empty()) {
        if (MatchesAttentionSourceName(stem, "qq")) changed |= attentionSources.erase("qq") > 0;
        if (MatchesAttentionSourceName(stem, "wechat")) changed |= attentionSources.erase("wechat") > 0;
    }
    return changed;
}
void DockSession::Impl::ClearAttentionForWindow(HWND hwnd) {
    if (EraseAttentionForWindow(hwnd)) {
        UpdateTrayStatus();
        if (helper) SetTimer(helper, SettleTimer, 15, nullptr);
    }
}
void DockSession::Impl::MarkAttentionWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid || pid == GetCurrentProcessId()) return;
    NotifyAttention({}, pid, hwnd);
}
void DockSession::Impl::NotifyAttention(std::string source, DWORD pid, HWND flash,
                     const control_center::TrayItem* icon, std::wstring detail) {
    if (stopped || !ready || (source.empty() && !pid)) return;
    // A visible but covered window, or a toast from the same process,
    // is not evidence that the user read the message.
    const auto fg = GetForegroundWindow();
    if (fg && !quickPanel.IsTrayPopup(fg) && control_center::IsAttentionTarget(fg)) {
        DWORD active = 0;
        GetWindowThreadProcessId(fg, &active);
        if (pid && active == pid) return;
        if (!pid && active && MatchesAttentionSourceName(
                StemLower(OrganizerUtf8(dock_sources::ExecutablePathForPid(active))), source)) return;
    }
    const auto now = GetTickCount64();
    if (flash) attentionWindows[reinterpret_cast<std::uint64_t>(flash)] = now;
    const auto exe = icon ? icon->program : pid ? dock_sources::ExecutablePathForPid(pid) : std::wstring{};
    if (!exe.empty()) {
        const auto utf8 = OrganizerUtf8(exe);
        const auto key = pathKey(utf8);
        if (!key.empty()) attentionApps[key] = now;
        if (source.empty()) {
            const auto stem = StemLower(utf8);
            if (MatchesAttentionSourceName(stem, "qq")) source = "qq";
            else if (MatchesAttentionSourceName(stem, "wechat")) source = "wechat";
        }
    }
    if (!source.empty()) attentionSources[source] = now;
    if (icon || !source.empty()) {
        control_center::TrayNotice n;
        n.source = source;
        n.pid = pid;
        n.program = exe;
        n.time = now;
        if (icon) {
            n.registration = icon->registration;
            n.detail = icon->label;
        } else if (!detail.empty() && !doNotDisturb) {
            n.detail = std::move(detail);
            n.preview = true;
        }
        control_center::RecordTrayNotice(trayNotices, std::move(n));
        if (!recheckAttention && helper && !gameIdle) SetTimer(helper, StatusTimer, StatusPollMs, nullptr);
        recheckAttention = true;
    }
    UpdateTrayStatus();
    if (helper) SetTimer(helper, SettleTimer, 15, nullptr);
}
void DockSession::Impl::ClearAttentionSource(const std::string& source) {
    if (stopped || !ready || source.empty()) return;
    bool changed = attentionSources.erase(source) > 0;
    changed |= EraseTrayNotices([&](const auto& n) { return n.source == source; });
    for (auto it = attentionApps.begin(); it != attentionApps.end();) {
        if (MatchesAttentionSourceName(StemLower(it->first), source)) {
            it = attentionApps.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }
    for (auto it = attentionWindows.begin(); it != attentionWindows.end();) {
        const HWND hwnd = reinterpret_cast<HWND>(it->first);
        DWORD pid = 0;
        if (IsWindow(hwnd)) GetWindowThreadProcessId(hwnd, &pid);
        const auto exe = pid ? dock_sources::ExecutablePathForPid(pid) : std::wstring{};
        if (!exe.empty() && MatchesAttentionSourceName(StemLower(OrganizerUtf8(exe)), source)) {
            it = attentionWindows.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }
    if (changed) {
        diag::Log("dock-attention", "cleared source=" + source);
        UpdateTrayStatus();
        if (helper) SetTimer(helper, SettleTimer, 15, nullptr);
    }
}
void DockSession::Impl::QueueRunningRefresh() {
    // A stream of hide/destroy messages must not keep moving the deadline.
    if (helper && ready && !stopped && !gameIdle && !runningRefreshQueued)
        runningRefreshQueued = SetTimer(helper, RunningRefreshTimer, 35, nullptr) != 0;
}
void DockSession::Impl::TrayProgramsChanged(const std::vector<std::wstring>& programs) {
    std::set<std::string> keys;
    for (const auto& program : programs) {
        const auto key = pathKey(OrganizerUtf8(program));
        if (!key.empty()) keys.insert(key);
    }
    if (keys == trayPrograms) return;
    trayPrograms = std::move(keys);
    if (!ready || stopped || gameIdle) return;
    // A window may have closed at the same time as the last tray icon.
    QueueRunningRefresh();
    if (cachedRunningApps) Refresh();
}
RECT DockSession::Impl::MinimizeDestination(HWND source, MinimizePulseTarget* pulseTarget) const {
    if (pulseTarget) *pulseTarget = {};
    if (!ready || applying || stopped || gameIdle || !prefs.enabled || !prefs.minimizeToDock ||
        projected.empty() || docks.size() < projected.size()) return {};
    DWORD pid = 0;
    if (!GetWindowThreadProcessId(source, &pid) || !pid) return {};
    const bool manager = pid == GetCurrentProcessId() && options.managerWindow && options.managerWindow() == source;
    const auto handle = reinterpret_cast<std::uint64_t>(source);
    const auto* app = !manager && minimizeApps ? dock_minimize::Group(*minimizeApps, handle, pid) : nullptr;
    if (!manager && !app) return {};

    std::optional<std::size_t> clicked;
    if (minimizeClick.at && GetTickCount64() - minimizeClick.at <= 500 &&
        minimizeClick.monitor < projected.size() && minimizeClick.item < items.size() &&
        minimizeClick.identity == dock::MotionKey(items[minimizeClick.item])) clicked = minimizeClick.item;
    const auto item = dock_minimize::ItemIndex(items, pathKey, handle, manager ? lumePath : app->executable,
                                                manager, clicked);
    if (!item) return {};
    std::size_t slot = 0;
    if (item == clicked) slot = minimizeClick.monitor;
    else if (projected.size() > 1) {
        const auto monitor = MonitorFromWindow(source, MONITOR_DEFAULTTONULL);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (!monitor || !GetMonitorInfoW(monitor, &info)) return {};
        for (; slot < projected.size(); ++slot)
            if (EqualRect(&projected[slot].bounds, &info.rcMonitor)) break;
        if (slot == projected.size()) return {};
    }
    const auto& bar = *docks[slot];
    if (!bar.Visible()) return {};
    const auto visible = bar.ItemAt(*item);
    if (!visible || dock::MotionKey(*visible) != dock::MotionKey(items[*item])) return {};
    // Auto-hide already supplies the resting icon, including the side edges.
    const RECT icon = bar.IconBounds(*item);
    RECT overlap{};
    if (!IntersectRect(&overlap, &icon, &projected[slot].bounds)) return {};
    // Confirmed on Windows 11 Build 26300 during synchronous HSHELL_GETMINRECT (inSend=1):
    // IsIconic(source)==TRUE means minimizing; FALSE means restoring.
    if (pulseTarget) *pulseTarget = {slot, *item, dock::MotionKey(items[*item]), !IsIconic(source), true};
    return icon;
}

LRESULT CALLBACK DockSession::Impl::ShellHookProc(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
    auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (self && self->shellHookMessage && message == self->shellHookMessage) {
        if (w == HSHELL_GETMINRECT && self->prefs.minimizeToDock && !self->gameIdle) {
            MinimizePulseTarget pulse{};
            const LRESULT ret = dock_minimize::Respond(l, [self, &pulse](HWND source) {
                return self->MinimizeDestination(source, &pulse);
            });
            if (ret == TRUE && pulse.valid && !self->gameIdle &&
                self->prefs.minimizeToDock && pulse.slot < self->docks.size() && self->docks[pulse.slot]) {
                self->docks[pulse.slot]->PulseWindowMotion(pulse.item, pulse.restore, pulse.identity);
            }
            return ret;
        }
        if (w == HSHELL_WINDOWDESTROYED || w == HSHELL_WINDOWCREATED) self->QueueRunningRefresh();
        if (w == HSHELL_FLASH) self->MarkAttentionWindow(reinterpret_cast<HWND>(l));
        else if (w == HSHELL_WINDOWACTIVATED || w == HSHELL_RUDEAPPACTIVATED)
            self->ClearAttentionForWindow(reinterpret_cast<HWND>(l));
    }
    return DefWindowProcW(hwnd, message, w, l);
}
void DockSession::Impl::CreateShellHook() {
    if (shellHookWindow || options.verification) return;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance;
    wc.lpfnWndProc = ShellHookProc;
    wc.lpszClassName = L"LumeDockShellHook";
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;
    shellHookMessage = RegisterWindowMessageW(L"SHELLHOOK");
    if (!shellHookMessage) return;
    // RegisterShellHookWindow requires a top-level popup window, never HWND_MESSAGE.
    shellHookWindow = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"",
                                      WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, this);
    if (!shellHookWindow || !RegisterShellHookWindow(shellHookWindow)) {
        if (shellHookWindow) { DestroyWindow(shellHookWindow); shellHookWindow = nullptr; }
    }
}
void DockSession::Impl::DestroyShellHook() {
    if (shellHookWindow) {
        DeregisterShellHookWindow(shellHookWindow);
        DestroyWindow(shellHookWindow);
        shellHookWindow = nullptr;
    }
}
bool DockSession::Impl::CreateHelper() {
    if (helper) return true;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.hInstance = instance;
    wc.lpfnWndProc = HelperProcedure;
    wc.lpszClassName = L"LumeDockSession";
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    helper = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, this);
    if (!helper) return false;
    current = this;
    iconCallbackAlive = std::make_shared<std::atomic_bool>(true);
    CreateShellHook();
    if (!options.verification) {
        hook = SetWinEventHook(EVENT_OBJECT_DESTROY, EVENT_OBJECT_HIDE, nullptr, WindowEvent, 0, 0,
                               WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        // Minimized windows join and leave the Dock promptly.
        minimizeHook = SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, nullptr, WindowEvent, 0, 0,
                                       WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        foregroundHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, ForegroundEvent, 0, 0,
                                         WINEVENT_OUTOFCONTEXT);
        desktopWatchId = dock_sources::WatchDesktop(helper, DesktopChangedMessage);
        energySaverNotify = RegisterPowerSettingNotification(helper, &dock_sources::EnergySaverStatusGuid(), DEVICE_NOTIFY_WINDOW_HANDLE);
        powerSavingNotify = RegisterPowerSettingNotification(helper, &dock_sources::PowerSavingStatusGuid(), DEVICE_NOTIFY_WINDOW_HANDLE);
        systemNotifications.Start(helper, SystemNotificationsUpdated);
        systemNotifications.SetPaused(gameIdle || !ClockVisible() || !prefs.showClockBadge);
        StartTelemetryWorker();
    }
    if (!gameIdle) {
        SetTimer(helper, PollTimer, 3000, nullptr);
        SetTimer(helper, StatusTimer, StatusPollMs, nullptr);
    }
    return true;
}
void DockSession::Impl::ReleaseMenuHover() {
    for (auto& dock : docks) dock->SetContextMenuOpen(false);
}
void DockSession::Impl::DestroyHelper(bool keepIcons) {
    pendingLaunch = {};
    runningRefreshQueued = false;
    trayPrograms.clear();
    panelShortcut.Stop();
    panelFeed.Stop();
    quickPanel.Stop();
    SetFocus(false);
    StopCountdown();
    pendingMenu.reset();
    ReleaseMenuHover();
    if (summonHotkeyRegistered && helper) UnregisterHotKey(helper, SummonHotkeyId);
    summonHotkeyRegistered = false;
    if (launchpadHotkeyRegistered && helper) UnregisterHotKey(helper, LaunchpadHotkeyId);
    launchpadHotkeyRegistered = false;
    if (desktopWatchId) { dock_sources::StopWatching(desktopWatchId); desktopWatchId = 0; }
    if (energySaverNotify) { UnregisterPowerSettingNotification(energySaverNotify); energySaverNotify = nullptr; }
    if (powerSavingNotify) { UnregisterPowerSettingNotification(powerSavingNotify); powerSavingNotify = nullptr; }
    if (iconCallbackAlive) iconCallbackAlive->store(false);
    EndSummon();
    ReleaseSummonMouseHook();
    CancelEdgeSummon();
    if (hook) { UnhookWinEvent(hook); hook = nullptr; }
    if (minimizeHook) { UnhookWinEvent(minimizeHook); minimizeHook = nullptr; }
    if (foregroundHook) { UnhookWinEvent(foregroundHook); foregroundHook = nullptr; }
    DestroyShellHook();
    StopTelemetryWorker();
    systemNotifications.Stop();
    trayNotices.clear();
    attentionApps.clear();
    attentionSources.clear();
    attentionWindows.clear();
    // Other organizer windows can still be decoding icons.
    (void)keepIcons;
    icons.ReleaseViewport(helper);
    launchpadDesktop.clear();
    firstPage.reset();
    launchpadDesktopValid = false;
    iconNotificationPending=std::make_shared<std::atomic_bool>(false);
    if (helper) { DestroyWindow(helper); helper = nullptr; }
    if (current == this) current = nullptr;
}
void CALLBACK DockSession::Impl::ForegroundEvent(HWINEVENTHOOK, DWORD, HWND window, LONG, LONG, DWORD, DWORD) {
    if (!current || current->stopped || !current->helper || !window) return;
    // The preview can still be active or the restored window cloaked
    // when the first activation arrives. Recheck once on the existing tick.
    current->recheckAttention = !current->trayNotices.empty();
    if (!OwnIgnoredForeground(window) && !current->quickPanel.IsTrayPopup(window)) {
        current->CheckPendingLaunch(window);
        current->ObserveImeForeground(window);
        current->ClearAttentionForWindow(window);
        if (!current->gameIdle) {
            SetTimer(current->helper, StatusTimer, 40, nullptr);
            const auto now = GetTickCount64();
            if (current->ClockVisible() && current->prefs.showClockBadge && now - current->lastNotificationWakeAt >= 350) {
                current->lastNotificationWakeAt = now;
                current->systemNotifications.Wake();
            }
        }
    }
}
void CALLBACK DockSession::Impl::WindowEvent(HWINEVENTHOOK, DWORD event, HWND window, LONG object, LONG child, DWORD, DWORD) {
    if (!current || current->gameIdle || !current->helper || object != OBJID_WINDOW || child != CHILDID_SELF || !window) return;
    // DESTROY may arrive after GetAncestor has stopped recognizing the HWND.
    if (event == EVENT_OBJECT_DESTROY || event == EVENT_OBJECT_HIDE) {
        const auto& apps = current->cachedRunningApps;
        if (apps && std::any_of(apps->begin(), apps->end(), [window](const auto& app) {
                return app.frontWindow == reinterpret_cast<std::uint64_t>(window);
            })) {
            current->QueueRunningRefresh();
            return;
        }
    }
    if (GetAncestor(window, GA_PARENT) != GetDesktopWindow()) return;
    const bool minimize = event == EVENT_SYSTEM_MINIMIZESTART || event == EVENT_SYSTEM_MINIMIZEEND;
    SetTimer(current->helper, SettleTimer, minimize ? 40 : 250, nullptr);
}
std::shared_ptr<const WidgetBitmap> DockSession::Impl::Cover(const dock::Item& item) {
    if (item.kind != dock::Kind::Window || !options.nowPlaying) return nullptr;
    const auto now = GetTickCount64();
    if (!playingCheckedAt || now - playingCheckedAt >= 1000) { playingCheckedAt = now; playing = options.nowPlaying(); }
    if (!playing || !playing->cover || playing->app.empty()) return nullptr;
    // Desktop players publish their exe name or path ("QQMusic.exe"), Store
    // apps "Family!App": compare whole names, so QQ never takes QQMusic's cover.
    const auto lower = [](std::string text) {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return text;
    };
    const auto stem = lower(std::filesystem::u8path(item.path).stem().u8string());
    auto app = lower(playing->app);
    if (const auto slash = app.find_last_of("\\/"); slash != std::string::npos) app.erase(0, slash + 1);
    if (app.size() > 4 && app.compare(app.size() - 4, 4, ".exe") == 0) app.resize(app.size() - 4);
    const auto bang = app.find('!');
    const auto family = app.substr(0, std::min(app.find('_'), bang));
    const bool same = !stem.empty() && (app == stem || (bang != std::string::npos && (family == stem || app.substr(bang + 1) == stem)));
    return same ? playing->cover : nullptr;
}
LRESULT CALLBACK DockSession::Impl::HelperProcedure(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
    auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (self && message == WM_HOTKEY && w == SummonHotkeyId) { self->BeginShortcutSummon(); return 0; }
    if (self && message == WM_HOTKEY && w == LaunchpadHotkeyId) { self->TriggerLaunchpad(); return 0; }
    if (self && message == DesktopChangedMessage) {
        self->launchpadDesktopValid = false;
        self->firstPage.reset();
        if (!self->prefs.launchpadEnabled && self->telemetryState) {
            auto& state = *self->telemetryState;
            std::lock_guard lock(state.mutex);
            if (state.demand.ReloadShortcuts()) state.cv.notify_one();
            return 0;
        }
        if (self->launchpad.Visible()) {
            self->launchpad.Refresh();
            self->UpdateIcons();
        } else self->RequestDesktopPaths();
        return 0;
    }
    if (self && message == WM_POWERBROADCAST && w == PBT_POWERSETTINGCHANGE && l != 0) {
        const auto* setting = reinterpret_cast<const POWERBROADCAST_SETTING*>(l);
        if (setting->DataLength >= sizeof(DWORD)) {
            DWORD val = 0;
            std::memcpy(&val, setting->Data, sizeof(DWORD));
            if (IsEqualGUID(setting->PowerSetting, dock_sources::EnergySaverStatusGuid())) {
                dock_sources::NotifyEnergySaverStatus(val != 0);
                self->RefreshPowerStatus();
            } else if (IsEqualGUID(setting->PowerSetting, dock_sources::PowerSavingStatusGuid())) {
                dock_sources::NotifyPowerSavingStatus(val != 0);
                self->RefreshPowerStatus();
            }
        }
        return TRUE;
    }
    if (self && message == EdgeSummonRequested) {
        const auto slot = static_cast<std::size_t>(w);
        if (slot < self->projected.size()) {
            self->pendingEdgeSummon = slot;
            self->BeginEdgeSummon(false);
        }
        return 0;
    }
    if (self && message == EdgeSummonCancelled) { self->CancelEdgeSummon(); return 0; }
    if (self && message == WM_TIMER && w == EdgeSummonTimer) { self->BeginEdgeSummon(true); return 0; }
    if (self && message == WM_TIMER && w == SmartHideTimer) { self->PollSmartHide(); return 0; }
    if (self && message == SummonedDockDismissed) {
        const POINT pt{static_cast<LONG>(static_cast<std::uint32_t>(w)),
                       static_cast<LONG>(static_cast<std::uint32_t>(l))};
        self->DismissSummonedDock(pt);
        return 0;
    }
    if (self && message == DockShellMenuResultMessage) {
        if (l >= 0 && l <= static_cast<LPARAM>(DockShellMenuAction::Reveal))
            self->FinishDockShellMenu(w, static_cast<DockShellMenuAction>(l));
        return 0;
    }
    if (self && message == IconsUpdated) {
        self->iconNotificationPending->store(false);
        for (std::size_t slot = 0; slot < self->projected.size(); ++slot) self->docks[slot]->RequestPaint();
        self->launchpad.Invalidate(); self->collectionPopup.Invalidate(); return 0;
    }
    if (self && message == SystemNotificationsUpdated) {
        self->UpdateTrayStatus();
        return 0;
    }
    if (self && message == TelemetryUpdated) {
        self->PullTelemetrySnapshot();
        return 0;
    }
    if (self && message == PanelFeedReady) {
        self->panelFeed.Dispatch(w);
        if (self->ready && !self->stopped && !self->gameIdle) self->UpdateTrayStatus();
        return 0;
    }
    if (self && message == ToggleGameDock) {
        self->ToggleGameInteraction();
        return 0;
    }
    if (self && (message == OpenControlCenter || message == OpenSmoothStart)) {
        const bool start = message == OpenSmoothStart;
        if (!self->prefs.enabled || (start ? !self->SmoothStart() : self->prefs.nativeSystemPanel)) return 0;
        if (!self->ready || self->gameIdle || self->gameWindow || self->stopped || self->options.verification) return 0;
        POINT cursor{};
        if (GetCursorPos(&cursor)) {
            for (std::size_t slot = 0; slot < self->projected.size(); ++slot) {
                if (PtInRect(&self->projected[slot].bounds, cursor)) { self->activeSlot = slot; break; }
            }
        }
        if (start) self->OpenPanel(false, DockWindow::None, control_center::Page::Start, w);
        else self->OpenPanel(false, DockWindow::None);
        return 0;
    }
    if (self && message == WM_TIMER && w == FocusTimer) {
        if (!self->focusEnds) return 0;
        const auto now = GetTickCount64();
        if (self->focusEnds > now) {
            SetTimer(hwnd, FocusTimer, static_cast<UINT>(self->focusEnds - now), nullptr);
            return 0;
        }
        if (self->focusActive) self->SetFocus(false);
        else {
            self->StopCountdown();
            if (!self->options.verification) {
                if (self->options.onTimerElapsed) self->options.onTimerElapsed();
                else MessageBeep(MB_ICONINFORMATION);
            }
            if (self->ready && !self->stopped) self->UpdateTrayStatus();
        }
        return 0;
    }
    if (self && message == WM_TIMER && w == NotificationFollowupTimer) {
        self->systemNotifications.Wake();
        if (self->notificationFollowups > 0) --self->notificationFollowups;
        if (self->notificationFollowups == 0) KillTimer(hwnd, NotificationFollowupTimer);
        return 0;
    }
    if (self && message == WM_TIMER && w == VolumeHudTimer) {
        KillTimer(hwnd, VolumeHudTimer);
        self->volumeHudActive = false;
        self->UpdateTrayStatus();
        return 0;
    }
    if (self && message == WM_TIMER && w == RunningRefreshTimer) {
        KillTimer(hwnd, RunningRefreshTimer);
        self->runningRefreshQueued = false;
        if (self->ready && !self->gameIdle && !self->stopped) {
            if (self->telemetryState) self->SyncTelemetryOptions(false, false, true);
            else self->Refresh();
        }
        return 0;
    }
    if (self && message == WM_TIMER && w == StatusTimer) {
        // A timer message queued before entering game idle must not rearm itself.
        if (self->gameIdle || self->stopped) { KillTimer(hwnd, StatusTimer); return 0; }
        self->CheckPendingLaunch();
        if (std::exchange(self->recheckAttention, false) && !self->trayNotices.empty() &&
            self->EraseAttentionForWindow(GetForegroundWindow())) SetTimer(hwnd, SettleTimer, 15, nullptr);
        self->UpdateTrayStatus();
        if (self->panelTelemetry != self->quickPanel.Visible()) self->SyncTelemetryOptions();
        if (!self->gameIdle && !self->stopped && self->helper == hwnd) {
            SYSTEMTIME now{};
            GetLocalTime(&now);
            const bool active = !self->pendingLaunch.pin.empty() || self->panelTelemetry ||
                self->recheckAttention || !self->foregroundHook;
            SetTimer(hwnd, StatusTimer, DockStatusDelay(active, now.wSecond * 1000u + now.wMilliseconds), nullptr);
        }
        return 0;
    }
    if (self && message == WM_TIMER && (w == SettleTimer || w == PollTimer)) {
        if (w == SettleTimer) KillTimer(hwnd, SettleTimer);
        if (self->gameIdle && !self->summoned) return 0;
        if (w == SettleTimer && !self->options.verification) {
            self->SyncTelemetryOptions(false, false, true);
        }
        self->Refresh();
        if(self->ready&&!self->icons.RetryMissing())OutputDebugStringW(L"Lume Dock icon recovery rejected\n");
        return 0;
    }
    return DefWindowProcW(hwnd, message, w, l);
}
}  // namespace lume::shell
