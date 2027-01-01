#pragma once
#include <windows.h>
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include <cwchar>

namespace lume::platform::windows::desktop_level {
// Desktop widgets sit directly above Explorer's desktop host. That host can
// change after a widget was shown: a late desktop during boot, a wallpaper's
// 0x052C WorkerW split on Win10/early Win11, or an Explorer restart. Widgets
// restack themselves when they receive Message().
inline UINT Message() {
    static const UINT message = RegisterWindowMessageW(L"Lume.DesktopLevel.v1");
    return message;
}
// Explorer's control-message sink. Folder windows and file dialogs parent
// their icon view to one, and while they navigate it is briefly a top-level
// window: hidden near the top of the z-order, or visible with nonempty bounds.
// It is neither the desktop nor an application, so it must never become an
// anchor for moving visible desktop content.
inline bool NotificationSink(HWND window) {
    wchar_t name[32]{};
    return GetClassNameW(window,name,32) && wcscmp(name,L"CtrlNotifySink")==0;
}
// Explorer keeps the desktop's icon view in Progman or a WorkerW. Any other
// top-level window that parents a SHELLDLL_DefView (a navigating folder
// window's sink, an old-style file dialog) is not the desktop: taken for it,
// widgets and the Dock restack above that window, over every application.
// A window of this process may stand in for the host: isolated tests have no
// Explorer of their own.
inline bool HostsDesktopIcons(HWND window) {
    if (!FindWindowExW(window, nullptr, L"SHELLDLL_DefView", nullptr) || NotificationSink(window)) return false;
    DWORD pid = 0, shell = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid == GetCurrentProcessId()) return true;
    GetWindowThreadProcessId(GetShellWindow(), &shell);
    wchar_t name[16]{};
    return shell && pid == shell && GetClassNameW(window, name, 16) &&
        (!wcscmp(name, L"Progman") || !wcscmp(name, L"WorkerW"));
}
inline thread_local HWND cachedHost = nullptr;
inline thread_local void (*notifyDisplayHost)() = nullptr;
inline void InvalidateHostCache() { cachedHost = nullptr; }
inline HWND Host() {
    if (cachedHost && IsWindow(cachedHost) && HostsDesktopIcons(cachedHost)) return cachedHost;
    cachedHost = nullptr;
    HWND host = nullptr;
    EnumWindows([](HWND window, LPARAM out) -> BOOL {
        if (!HostsDesktopIcons(window)) return TRUE;
        *reinterpret_cast<HWND*>(out) = window;
        return FALSE;
    }, reinterpret_cast<LPARAM>(&host));
    if (host) {
        cachedHost = host;
        return host;
    }
    // Before the icon view exists, stay above the shell window: HWND_BOTTOM
    // would leave the widget behind Progman once Explorer finishes starting.
    return GetShellWindow();
}
inline bool IsDesktopWidget(HWND window) {
    if (GetPropW(window, lume::window_ids::DesktopWidgetProp)) return true;
    wchar_t name[64]{};
    return GetClassNameW(window, name, 64) && lume::window_ids::HasDesktopClassPrefix(name);
}
// The widget a glass surface or click-through display window draws for.
inline HWND SurfaceOwner(HWND window) {
    if (const auto owner = GetPropW(window, lume::window_ids::GlassSurfaceOwnerProp)) return reinterpret_cast<HWND>(owner);
    const auto input = static_cast<HWND>(GetPropW(window, lume::window_ids::DesktopCompanionOwnerProp));
    return input && lume::window_ids::DisplayForInput(input) == window ? input : nullptr;
}
// Lume's desktop layer: its widgets, their glass surfaces and display
// windows, which sit right below each owner. Hidden windows do not separate the layer.
inline bool InDesktopLayer(HWND window) {
    if (!IsWindowVisible(window)) return true;
    // Another Lume process counts too: taken for applications, two instances
    // would keep pushing their widgets below each other.
    if (IsDesktopWidget(window)) return true;
    // A split display has a shorter-lived connection to its input than to
    // its display worker. Peers and retiring surfaces are not application
    // ceilings. Never operate on them as if they were local companions.
    if (GetPropW(window, lume::window_ids::DisplayHostThreadProp) &&
        lume::window_ids::IsClass(window, lume::window_ids::DesktopDisplayClass)) return true;
    if (const HWND owner = SurfaceOwner(window)) {
        if (IsDesktopWidget(owner)) return true;
        return !IsWindow(owner) && lume::window_ids::IsClass(window, lume::window_ids::GlassSurfaceClass);
    }
    // A retiring canvas may already have lost its owner properties.
    return lume::window_ids::IsClass(window, lume::window_ids::GlassSurfaceClass);
}
inline bool AtBottom(HWND window) { return GetPropW(window, lume::window_ids::DesktopBottomProp) != nullptr; }
// Fixed bands inside the desktop layer, bottom to top: decorations that only
// show (the spectrum), ordinary widgets, the icon organizer, the Dock. A click
// reorders windows within a band only, so a widget never covers the icons or
// the Dock it happens to overlap. Surfaces share their owner's band.
enum class Band { Bottom = 0, Widget = 1, Shelf = 2, Dock = 3 };
inline Band BandOf(HWND window) {
    if (const HWND owner = SurfaceOwner(window)) window = owner;
    if (AtBottom(window)) return Band::Bottom;
    if (lume::window_ids::IsClass(window, lume::window_ids::DockIconsClass) ||
        lume::window_ids::IsClass(window, lume::window_ids::DockBarClass)) return Band::Dock;
    if (GetPropW(window, lume::window_ids::DesktopShelfProp)) return Band::Shelf;
    return Band::Widget;
}
// The window itself or one of its own surfaces.
inline bool SameFamily(HWND window, HWND other) { return other == window || SurfaceOwner(other) == window; }
// The lowest visible window of a higher band in the layer above `host`: a
// window of `window`'s band belongs directly below it (and its surfaces).
inline HWND BandCeiling(HWND window, HWND host) {
    if (!host) return nullptr;
    const auto band = BandOf(window);
    for (HWND above = GetWindow(host, GW_HWNDPREV); above && InDesktopLayer(above); above = GetWindow(above, GW_HWNDPREV)) {
        if (!IsWindowVisible(above) || SameFamily(window, above)) continue;
        if (BandOf(above) > band) return above;
    }
    return nullptr;
}
// A window of a higher band lies below `window` inside the layer.
inline bool BandViolated(HWND window, HWND host) {
    if (!host) return false;
    const auto band = BandOf(window);
    for (HWND above = GetWindow(host, GW_HWNDPREV); above && above != window && InDesktopLayer(above);
         above = GetWindow(above, GW_HWNDPREV))
        if (IsWindowVisible(above) && !SameFamily(window, above) && BandOf(above) > band) return true;
    return false;
}
// An application window (Lume's manager included) lies over part of `window`.
inline bool CoveredByApplication(HWND window) {
    RECT bounds{};
    if (!GetWindowRect(window, &bounds)) return false;
    for (HWND above = GetWindow(window, GW_HWNDPREV); above; above = GetWindow(above, GW_HWNDPREV)) {
        if (!IsWindowVisible(above) || IsIconic(above) || InDesktopLayer(above)) continue;
        if (GetWindowLongW(above, GWL_EXSTYLE) & (WS_EX_TOPMOST | WS_EX_TRANSPARENT)) continue;
        DWORD pid = 0;
        GetWindowThreadProcessId(above, &pid);
        // A widget's own popups (menu, editor) and glass do not cover it.
        if (pid == GetCurrentProcessId() && (GetWindow(above, GW_OWNER) == window || SurfaceOwner(above))) continue;
        RECT other{}, overlap{};
        if (GetWindowRect(above, &other) && IntersectRect(&overlap, &bounds, &other)) return true;
    }
    return false;
}
inline bool Above(HWND window, HWND other) {
    if (!window || !other) return false;
    for (HWND below = GetWindow(window, GW_HWNDNEXT); below; below = GetWindow(below, GW_HWNDNEXT))
        if (below == other) return true;
    return false;
}
inline thread_local HWND foregroundDesktop = nullptr;
inline bool IsDesktopForegroundWindow(HWND window, HWND host) {
    if (!window || !host) return false;
    if (window == host || GetAncestor(window, GA_ROOT) == host) return true;
    DWORD shellPid = 0, hostPid = 0, windowPid = 0;
    GetWindowThreadProcessId(GetShellWindow(), &shellPid);
    GetWindowThreadProcessId(host, &hostPid);
    GetWindowThreadProcessId(window, &windowPid);
    wchar_t name[32]{};
    return shellPid && shellPid == hostPid && shellPid == windowPid &&
        GetClassNameW(window, name, 32) && (!wcscmp(name, L"Progman") || !wcscmp(name, L"WorkerW"));
}
inline bool OwnDesktopInteraction(HWND window) {
    window=GetAncestor(window,GA_ROOT);
    for(unsigned depth=0;window&&depth<16;++depth) {
        DWORD pid=0;GetWindowThreadProcessId(window,&pid);
        if(pid!=GetCurrentProcessId())return false;
        const auto found=window_layer::windows.find(window);
        if(found!=window_layer::windows.end()) {
            if(window_layer::ResidentDesktop(found->second))return true;
            if(found->second.owner){window=found->second.owner;continue;}
        }
        if (IsDesktopWidget(window) || lume::window_ids::IsDockPanel(window)) return true;
        const HWND surfaceOwner=SurfaceOwner(window);
        window=surfaceOwner?surfaceOwner:GetWindow(window,GW_OWNER);
    }
    return false;
}
inline bool IsDesktopInteractionForeground(HWND window,HWND host) {
    // Widget menus, the launchpad, and Windows Shell surfaces (taskbar,
    // system tray overflow, desktop context menus) keep an existing desktop
    // interaction without bringing back applications that Explorer covered
    // with Win+D. They can also open while an application covers the desktop.
    return IsDesktopForegroundWindow(window,host)||
        (host&&foregroundDesktop==host&&
         (OwnDesktopInteraction(window)||shell_surface::ShellSurface(window)));
}
inline bool DesktopForeground(HWND host = Host()) {
    const HWND foreground = GetForegroundWindow();
    if (!host) return false;
    return foregroundDesktop == host || IsDesktopForegroundWindow(foreground, host);
}
// Explorer can temporarily rise above the manager during desktop transitions.
// The manager remains a ceiling even when it is below the selected host.
inline HWND ManagerCeiling() {
    HWND result = nullptr;
    EnumWindows([](HWND window, LPARAM out) -> BOOL {
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        if (pid != GetCurrentProcessId() || !IsWindowVisible(window) || IsIconic(window)) return TRUE;
        wchar_t name[64]{};
        if (GetClassNameW(window, name, 64) && wcscmp(name, lume::window_ids::ManagerClass) == 0)
            *reinterpret_cast<HWND*>(out) = window;
        return TRUE;
    }, reinterpret_cast<LPARAM>(&result));
    if (!result) return nullptr;
    const HWND manager = result;
    for (HWND below = GetWindow(manager, GW_HWNDNEXT); below; below = GetWindow(below, GW_HWNDNEXT))
        if (IsWindowVisible(below) && GetPropW(below, lume::window_ids::GlassSurfaceOwnerProp) == manager) result = below;
    return result;
}
// Every normal application is a ceiling, including one Explorer temporarily
// moved below the desktop host. Never exempt an entire process: manager windows
// in this process must still cover its desktop widgets.
inline HWND ApplicationCeiling(HWND host, bool desktop, HWND relocatingSurface = nullptr) {
    struct Scan { HWND host, last, relocating; bool desktop; } scan{host, nullptr, relocatingSurface, desktop};
    EnumWindows([](HWND window, LPARAM data) -> BOOL {
        auto& s = *reinterpret_cast<Scan*>(data);
        if (s.desktop && window == s.host) return FALSE;
        if (window == s.relocating) return TRUE;
        if (window == s.host || !IsWindowVisible(window) || IsIconic(window) || InDesktopLayer(window) ||
            window_layer::DesktopFamily(window) || window_layer::ShellDesktop(window) || NotificationSink(window) ||
            (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST)) return TRUE;
        DWORD cloak = 0; RECT bounds{};
        if (!GetWindowRect(window, &bounds) || IsRectEmpty(&bounds) ||
            (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloak, sizeof(cloak))) && cloak)) return TRUE;
        s.last = window; return TRUE;
    }, reinterpret_cast<LPARAM>(&scan));
    return scan.last;
}
inline HWND ApplicationCeiling(HWND host) { return ApplicationCeiling(host, DesktopForeground(host)); }
// Directly below a widget: its display window, then its glass.
inline void KeepOwnedGlassBelow(HWND owner) {
    const auto [glass, display] = window_layer::ResolveCompanions(owner);
    // During Win+D the visual travels with Progman while the unowned input can
    // still be behind it. Never pull either visual back to that stale position.
    const bool hosted = display && GetPropW(display, lume::window_ids::DisplayHostThreadProp);
    HWND above = hosted ? display : owner;
    for (const HWND surface : {hosted ? nullptr : display, glass}) {
        if (!surface || !IsWindowVisible(surface)) continue;
        if (GetWindow(above, GW_HWNDNEXT) != surface) {
            const bool otherThread = GetWindowThreadProcessId(surface, nullptr) != GetCurrentThreadId();
            if (surface == glass && otherThread) {
                // WGC can block this worker in a compositor RPC. Waiting for
                // its window procedure here freezes every desktop component.
                // The worker resolves its current family order when it resumes;
                // repeated Explorer events leave at most one request queued.
                if (!GetPropW(surface, lume::window_ids::GlassRestackPendingProp)) {
                    const bool marked = SetPropW(surface, lume::window_ids::GlassRestackPendingProp,
                        reinterpret_cast<HANDLE>(1)) != FALSE;
                    if (!PostMessageW(surface, lume::window_ids::GlassRestackMessage, 0, 0) && marked)
                        RemovePropW(surface, lume::window_ids::GlassRestackPendingProp);
                }
            } else {
                SetWindowPos(surface, above, 0, 0, 0, 0,
                    SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER |
                    (otherThread ? SWP_ASYNCWINDOWPOS : 0));
            }
        }
        above = surface;
    }
}
// Shared per-batch snapshot so RequestAll computes Host() and ApplicationCeiling()
// once across all desktop widgets instead of repeating DWM cloaking scans per widget.
struct BatchContext {
    bool active = false;
    HWND host = nullptr;
    HWND ceiling = nullptr;
    bool desktopFg = false;
};
inline thread_local BatchContext batchContext;
struct BatchScope {
    BatchContext previous;
    BatchScope(HWND host, HWND ceiling, bool desktopFg) : previous(batchContext) {
        batchContext = {true, host, ceiling, desktopFg};
    }
    ~BatchScope() { batchContext = previous; }
};
// Set by Watcher while running so bursts of queued RequestAll() calls coalesce
// into a single batched restack pass.
inline thread_local bool (*coalesceRequestAll)() = nullptr;
// Set while Place() restacks, so Changing() lets that move through.
inline thread_local HWND placingWindow = nullptr;
// EndDeferWindowPos dispatches WINDOWPOSCHANGING for every member. Permit
// only the requested insertions, never unrelated moves during a callback.
struct Insertion { HWND window, after; };
inline thread_local const std::vector<Insertion>* placingBatch = nullptr;
// Retained for existing callers; selection never grants cross-application order.
inline thread_local HWND selectedWidget = nullptr;
inline void RequestAll(bool immediate = false);
// Ignore implicit activation/owned-popup reorders. Place() and a direct
// Select() authorize only their own HWND, including during nested messages.
inline void Changing(LPARAM l) {
    auto* position = reinterpret_cast<WINDOWPOS*>(l);
    if (!position || position->hwnd == placingWindow || (position->flags & SWP_NOZORDER)) return;
    if (placingBatch) for (const auto& move : *placingBatch)
        if (move.window == position->hwnd && move.after == position->hwndInsertAfter) return;
    position->flags |= SWP_NOZORDER;
}
// An owned popup (search box, title editor) sits directly above its owner,
// not at the top of the Z-order where it would float over other programs.
inline void KeepAbove(HWND popup, HWND owner) {
    const HWND above = GetWindow(owner, GW_HWNDPREV);
    if (above != popup)
        SetWindowPos(popup, above ? above : HWND_TOP, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}
struct PlacementScope {
    HWND previous;
    explicit PlacementScope(HWND current) : previous(placingWindow) { placingWindow = current; }
    ~PlacementScope() { placingWindow = previous; }
};
// raise: move to the top of the window's band even when it already sits in it.
inline void Place(HWND window, bool show, bool raise = false);
// A click only changes order inside the desktop band, never above applications.
inline void Select(HWND window) {
    if (!IsDesktopWidget(window) || !IsWindowVisible(window) || AtBottom(window)) return;
    selectedWidget = window;
    Place(window, false, true);
}
// A click on a Lume desktop surface that is not a widget (the Dock): a widget
// lifted over an application returns to the desktop layer.
inline void Deselect() {
    if (!selectedWidget) return;
    selectedWidget = nullptr;
    RequestAll();
}
inline void ManagerSelected(HWND manager = nullptr) {
    selectedWidget = nullptr;
    if (manager && GetPropW(manager, window_layer::OwnerGlassSurfaceProp)) KeepOwnedGlassBelow(manager);
    RequestAll();
}
inline void Forget(HWND window) {
    if (selectedWidget == window) selectedWidget = nullptr;
    window_layer::ForgetCompanions(window);
}
// A hidden, unowned normal window gives desktop restorations a concrete
// insert-after sibling even when Explorer is the highest non-topmost window.
// Creation places a top-level window at the top of its normal band without
// showing or activating it. Keep it until Explorer moves above it; recreating
// it after every placement would feed the Dock's create/destroy event hooks.
class DesktopPlacementAnchor {
public:
    ~DesktopPlacementAnchor() { Reset(); }
    HWND Get() const { return window_; }
    void Reset() {
        const HWND old = window_; window_ = nullptr;
        if (old && IsWindow(old) && GetWindowThreadProcessId(old, nullptr) == GetCurrentThreadId())
            DestroyWindow(old);
    }
    HWND AboveHost(HWND host) {
        if (!host || !IsWindow(host)) return nullptr;
        if (Valid(host)) return window_;
        if (!Owned()) {
            Reset();
            window_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC",
                L"Lume desktop placement anchor", WS_POPUP | WS_DISABLED,
                0, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        }
        // Show Desktop (Win+D) raises Explorer to the top of the normal band,
        // and a window this background process creates or raises with
        // HWND_TOP stays below it. Leaving the topmost band is always honoured
        // and lands at the top of the normal band: above the raised desktop.
        if (Owned() && !Valid(host)) {
            constexpr UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
            SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0, flags);
            SetWindowPos(window_, HWND_NOTOPMOST, 0, 0, 0, 0, flags);
        }
        if (!Valid(host)) Reset();
        return window_;
    }
private:
    bool Owned() const {
        return window_ && IsWindow(window_) && GetWindowThreadProcessId(window_, nullptr) == GetCurrentThreadId();
    }
    bool Valid(HWND host) const {
        return window_ && IsWindow(window_) &&
            GetWindowThreadProcessId(window_, nullptr) == GetCurrentThreadId() &&
            !IsWindowVisible(window_) && !GetWindow(window_, GW_OWNER) &&
            !(GetWindowLongPtrW(window_, GWL_EXSTYLE) & WS_EX_TOPMOST) && Above(window_, host);
    }
    HWND window_ = nullptr;
};
inline thread_local DesktopPlacementAnchor desktopPlacementAnchor;
// Placement is a z-order request. Windows refuses it when the insert-after
// window belongs to a higher-integrity or protected process (a system overlay
// sitting right above the desktop), and the refusal covers the whole call --
// including its show -- with ERROR_ACCESS_DENIED. Fall back to the desktop
// host only. If that also fails, hide instead of trying higher applications.
inline bool RequestPlacement(HWND window, HWND anchor, UINT flags, HWND host) {
    const auto resolveCeiling = [&]() -> HWND {
        return (batchContext.active && batchContext.host == host) ? batchContext.ceiling : ApplicationCeiling(host);
    };
    const bool desktopFg = (batchContext.active && batchContext.host == host) ? batchContext.desktopFg : DesktopForeground(host);
    if(anchor&&anchor!=HWND_BOTTOM&&anchor!=HWND_TOPMOST&&anchor!=HWND_NOTOPMOST&&
       (GetWindowLongPtrW(anchor,GWL_EXSTYLE)&WS_EX_TOPMOST)) {
        const HWND ceiling=resolveCeiling();
        anchor=ceiling?ceiling:HWND_TOP;
    }
    if (!(flags & SWP_NOZORDER) && anchor == HWND_TOP && host && desktopFg) {
        if (const HWND ceiling = resolveCeiling()) anchor = ceiling;
        else if (const HWND sibling = desktopPlacementAnchor.AboveHost(host)) {
            // Creating the sibling can dispatch messages. A newly raised app
            // remains the upper boundary even if desktop state changed meanwhile.
            const HWND currentCeiling = ApplicationCeiling(host);
            anchor = currentCeiling ? currentCeiling : sibling;
        }
    }
    if (SetWindowPos(window, anchor, 0, 0, 0, 0, flags)) return true;
    // The desktop host keeps the window in its own layer (below applications),
    // so it is the correct fallback; walking up would insert the widget under
    // some application and leave it above the ones below that.
    if (host && host != anchor && SetWindowPos(window, host, 0, 0, 0, 0, flags)) return true;
    // Failure cannot grant permission to rise above a protected/system anchor.
    SetWindowPos(window, HWND_BOTTOM, 0, 0, 0, 0, (flags & ~SWP_SHOWWINDOW) | SWP_HIDEWINDOW);
    return false;
}
inline void Place(HWND window, bool show, bool raise) {
    PlacementScope scope(window);
    if(show&&window_layer::Suppressed(window))window_layer::WantVisible(window);
    if (window_layer::Suppressed(window)) return;
    show = show && !IsWindowVisible(window);
    // Calendar/weather own even-hidden topmost tooltip windows. Windows must
    // not reorder that owner group as a side effect of moving a glass/widget.
    const UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER |
                       (show ? SWP_SHOWWINDOW : 0);
    const HWND host = batchContext.active ? batchContext.host : Host();
    if (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST)
        SetWindowPos(window, HWND_BOTTOM, 0, 0, 0, 0, flags & ~SWP_SHOWWINDOW);
    HWND ceiling = batchContext.active ? batchContext.ceiling : ApplicationCeiling(host);
    if(selectedWidget && selectedWidget!=window && IsWindowVisible(selectedWidget) &&
       BandOf(selectedWidget)==BandOf(window) && (!ceiling || !Above(selectedWidget,ceiling)))ceiling=selectedWidget;
    // Show Desktop raises Explorer above still-visible application windows.
    // Those covered windows are no longer a ceiling until an app is restored.
    const bool desktopFg = batchContext.active ? batchContext.desktopFg : DesktopForeground(host);
    if (desktopFg && Above(host, ceiling)) ceiling = nullptr;
    if (!host) { RequestPlacement(window, HWND_BOTTOM, flags, nullptr); KeepOwnedGlassBelow(window); return; }
    if (AtBottom(window)) {
        // Right below the lowest of Lume's other desktop windows (Dock, widgets,
        // their glass), found walking up from the host. Inserting after one of
        // our own windows cannot be refused; inserting after a foreign window
        // above the host (a wallpaper or overlay) can be, and the usual
        // walk-up fallback would then lift this clear window over the Dock and
        // even over applications. Stop at the first application window.
        HWND anchor = nullptr, first = nullptr;
        for (HWND above = GetWindow(host, GW_HWNDPREV); above; above = GetWindow(above, GW_HWNDPREV)) {
            if (SameFamily(window, above)) continue;
            if (!IsWindowVisible(above)) continue;
            if (!first) first = above;
            DWORD pid = 0;
            GetWindowThreadProcessId(above, &pid);
            if (pid == GetCurrentProcessId()) {
                if (InDesktopLayer(above)) { anchor = above; break; }
                continue;
            }
            if ((GetWindowLongW(above, GWL_STYLE) & WS_CAPTION) == WS_CAPTION) break;
        }
        if (!anchor) anchor = first;
        if (ceiling && (!anchor || Above(anchor, ceiling))) anchor = ceiling;
        // Already directly below the anchor: leave the order alone.
        HWND below = anchor ? GetWindow(anchor, GW_HWNDNEXT) : nullptr;
        while (below && below != window && !IsWindowVisible(below)) below = GetWindow(below, GW_HWNDNEXT);
        if (!anchor && Above(host, window)) {
            RequestPlacement(window, HWND_TOP, flags, host);
            KeepOwnedGlassBelow(window);
            return;
        }
        if (!anchor || below == window) {
            if (show) RequestPlacement(window, nullptr, flags | SWP_NOZORDER, host);
            KeepOwnedGlassBelow(window);
            return;
        }
        // Never fall back to a higher anchor: keep the order rather than rise.
        RequestPlacement(window, anchor, flags, host);
        KeepOwnedGlassBelow(window);
        return;
    }
    // Already in the layer directly above the host, under every window of a
    // higher band: leave the order alone. Inserting after the window above
    // the host would put the widget below its own glass surface, and the
    // surface would then jump back (flicker).
    const bool reorder = raise || BandViolated(window, host);
    HWND after = GetWindow(host, GW_HWNDPREV);
    for (; after && InDesktopLayer(after); after = GetWindow(after, GW_HWNDPREV)) {
        if (after != window || Above(window, ceiling) || reorder) continue;
        if (show) {
            // Keep this slot, including higher desktop bands between the
            // window and the application ceiling. ShowWindow can raise it.
            RequestPlacement(window, GetWindow(window, GW_HWNDPREV), flags, host);
        }
        KeepOwnedGlassBelow(window);
        return;
    }
    // Below a higher band (the organizer, the Dock): directly under its
    // lowest window. Inserting after one of our own windows cannot be refused.
    if (const HWND upper = BandCeiling(window, host); upper && (!ceiling || !Above(upper, ceiling))) {
        RequestPlacement(window, upper, flags, host);
        KeepOwnedGlassBelow(window);
        return;
    }
    // Otherwise join the top of that layer, above every glass surface in it.
    // A non-topmost window cannot be inserted after a topmost one (Windows
    // ignores that); the top of the normal band is the same place.
    if (ceiling && (!after || Above(after, ceiling))) after = ceiling;
    const bool band = !after || (GetWindowLongW(after, GWL_EXSTYLE) & WS_EX_TOPMOST);
    // While the desktop is shown (Win+D, taskbar corner) Explorer holds the
    // foreground and Windows ignores HWND_TOP from a background process, so
    // the widget would stay under the raised desktop. Inserting after the
    // window directly above the host is still honoured.
    RequestPlacement(window, band ? HWND_TOP : after, flags, host);
    KeepOwnedGlassBelow(window);
}
inline thread_local bool restackingDesktop = false;
namespace detail {
inline bool DesktopReorder(DWORD event, HWND window, LONG object, LONG child) {
    // Top-level z-order changes on Windows 11 report the parent's client
    // object (#32769), not the WorkerW that moved, nor the covered HWNDs.
    return event == EVENT_OBJECT_REORDER && child == CHILDID_SELF &&
        (object == OBJID_CLIENT || object == OBJID_WINDOW) && window == GetDesktopWindow();
}

// Explorer can raise the host without a foreground change, or before the
// foreground event. Repair only the visible suffix it covered. This is a
// z-order operation: leave visibility, animations and SmartHide to their
// normal policy handlers. A raised host alone grants no desktop exemption.
inline bool RepairRaisedHost(HWND host, HWND foreground = GetForegroundWindow()) {
    if (!host || !IsWindowVisible(host) || restackingDesktop) return false;
    std::vector<Insertion> moves;
    bool coveredDisplay = false;
    for (HWND w = GetWindow(host, GW_HWNDNEXT); w; w = GetWindow(w, GW_HWNDNEXT)) {
        if (notifyDisplayHost && !coveredDisplay && GetPropW(w, lume::window_ids::DisplayHostThreadProp) &&
            IsWindowVisible(w) && SurfaceOwner(w)) coveredDisplay = true;
        const auto it = window_layer::windows.find(w);
        if (it == window_layer::windows.end()) continue;
        const auto& entry = it->second;
        if ((entry.kind != window_layer::Kind::Desktop && entry.kind != window_layer::Kind::Island) ||
            window_layer::Overlay(entry) || entry.suppressed || window_layer::Suppressed(w) ||
            !IsWindowVisible(w) || IsIconic(w) || (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TOPMOST) ||
            (!IsDesktopWidget(w) && !SurfaceOwner(w))) continue;
        moves.push_back({w, nullptr});
    }
    // SWP_NOOWNERZORDER can leave even a bound surface behind the host.
    // Only its worker may repair it. Keep the UI batch local to this thread.
    if (coveredDisplay) notifyDisplayHost();
    if (moves.empty()) return false;
    struct Guard {
        Guard() { restackingDesktop = true; }
        ~Guard() { restackingDesktop = false; }
    } guard;
    // An app may already have taken focus while its foreground event is
    // queued. Do not reuse a stale Show Desktop exemption in that interval.
    if (Above(host, ApplicationCeiling(host, IsDesktopInteractionForeground(foreground, host)))) return false;
    const auto retry = [] { RequestAll(); return false; };
    HWND after = GetWindow(host, GW_HWNDPREV);
    if (!after || (GetWindowLongPtrW(after, GWL_EXSTYLE) & WS_EX_TOPMOST)) {
        if (!desktopPlacementAnchor.AboveHost(host)) return retry();
        // Creating the hidden sibling can dispatch messages.
        const HWND current = GetForegroundWindow();
        if (Above(host, ApplicationCeiling(host, IsDesktopInteractionForeground(current ? current : foreground, host))))
            return false;
        after = GetWindow(host, GW_HWNDPREV);
    }
    if (!after || (GetWindowLongPtrW(after, GWL_EXSTYLE) & WS_EX_TOPMOST)) return retry();
    for (const auto& move : moves)
        if (GetWindowThreadProcessId(move.window, nullptr) != GetCurrentThreadId() ||
            !IsWindowVisible(move.window) || window_layer::Suppressed(move.window)) return retry();
    std::stable_sort(moves.begin(), moves.end(), [](const Insertion& a, const Insertion& b) {
        return BandOf(a.window) > BandOf(b.window);
    });
    HDWP batch = BeginDeferWindowPos(static_cast<int>(moves.size()));
    constexpr UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
    for (auto& move : moves) {
        move.after = after;
        if (!batch || !(batch = DeferWindowPos(batch, move.window, after, 0, 0, 0, 0, flags))) return retry();
        after = move.window;
    }
    placingBatch = &moves;
    const BOOL applied = EndDeferWindowPos(batch);
    placingBatch = nullptr;
    if (!applied) return retry();
    for (const auto& move : moves)
        if (!SurfaceOwner(move.window)) KeepOwnedGlassBelow(move.window);
    return true;
}

inline void RequestAllImpl(bool immediate, HWND (WINAPI* foreground)()) {
    if (!immediate && coalesceRequestAll && coalesceRequestAll()) return;
    // Explorer may raise the desktop during Win+D before queued widget
    // messages or the fallback timer run. Our own UI-thread windows can
    // repair their order now; never wait on another window/render thread.
    const bool direct = immediate && !restackingDesktop;
    struct Scope {
        bool previous;
        explicit Scope(bool value) : previous(restackingDesktop) { if (value) restackingDesktop = true; }
        ~Scope() { restackingDesktop = previous; }
    } scope(direct);
    const HWND host = Host();
    const bool desktopFg = DesktopForeground(host);
    const HWND ceiling = direct ? ApplicationCeiling(host) : nullptr;
    const auto dispatchAll = [&](bool sendDirect, bool requireDesktopInteraction) {
        struct Request {
            bool direct;
            bool requireDesktopInteraction;
            HWND host;
            HWND (WINAPI* foreground)();
        } request{sendDirect, requireDesktopInteraction, host, foreground};
        EnumWindows([](HWND window, LPARAM data) -> BOOL {
            const auto& request = *reinterpret_cast<Request*>(data);
            DWORD pid = 0;
            const DWORD thread = GetWindowThreadProcessId(window, &pid);
            if (pid != GetCurrentProcessId() || (!IsWindowVisible(window) && !window_layer::WantsDesktop(window)) ||
                !IsDesktopWidget(window)) return TRUE;
            if (request.direct && thread == GetCurrentThreadId() &&
                (!request.requireDesktopInteraction || IsDesktopInteractionForeground(request.foreground(), request.host)))
                SendMessageW(window, Message(), 0, 0);
            else PostMessageW(window, Message(), 0, 0);
            return TRUE;
        }, reinterpret_cast<LPARAM>(&request));
    };
    if (direct) {
        BatchScope batch(host, ceiling, desktopFg);
        dispatchAll(true, true);
    } else {
        dispatchAll(false, true);
    }
}
inline void DispatchCoalescedBatch() {
    if (restackingDesktop) return;
    struct Scope {
        bool previous;
        Scope() : previous(restackingDesktop) { restackingDesktop = true; }
        ~Scope() { restackingDesktop = previous; }
    } scope;
    const HWND host = Host();
    const bool desktopFg = DesktopForeground(host);
    const HWND ceiling = ApplicationCeiling(host);
    BatchScope batch(host, ceiling, desktopFg);
    EnumWindows([](HWND window, LPARAM) -> BOOL {
        DWORD pid = 0;
        const DWORD thread = GetWindowThreadProcessId(window, &pid);
        if (pid != GetCurrentProcessId() || (!IsWindowVisible(window) && !window_layer::WantsDesktop(window)) ||
            !IsDesktopWidget(window)) return TRUE;
        if (thread == GetCurrentThreadId()) SendMessageW(window, Message(), 0, 0);
        else PostMessageW(window, Message(), 0, 0);
        return TRUE;
    }, 0);
}
} // namespace detail
inline void RequestAll(bool immediate) { detail::RequestAllImpl(immediate, &GetForegroundWindow); }

// Watches Explorer for desktop host changes and asks widgets to restack.
// Owned by the UI thread; it relies on that thread's message loop.
class Watcher {
public:
    Watcher() = default;
    Watcher(const Watcher&) = delete;
    Watcher& operator=(const Watcher&) = delete;
    ~Watcher() { Stop(); }
    bool Start(HINSTANCE instance, bool protectFullscreen = true) {
        if (window_) return true;
        if (current_) return false;
        WNDCLASSEXW wc{}; wc.cbSize = sizeof(wc); wc.hInstance = instance;
        wc.lpfnWndProc = Procedure; wc.lpszClassName = L"LumeDesktopLevelWatch";
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
        // HWND_MESSAGE would not receive Explorer's TaskbarCreated broadcast.
        window_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"", WS_POPUP,
                                  0, 0, 0, 0, nullptr, nullptr, instance, this);
        if (!window_) return false;
        if (taskbarCreated_) ChangeWindowMessageFilterEx(window_, taskbarCreated_, MSGFLT_ALLOW, nullptr);
        current_ = this;
        coalesceRequestAll = &CoalesceRequestAll;
        window_layer::applicationCeiling=[] {
            if (batchContext.active) return batchContext.ceiling;
            return ApplicationCeiling(Host());
        };
        window_layer::desktopForeground=[] {
            if (batchContext.active) return batchContext.desktopFg;
            return DesktopForeground(Host());
        };
        window_layer::showInDesktopLayer=[](HWND window) {
            const auto it = window_layer::windows.find(window);
            if (it == window_layer::windows.end()) return;
            if (const HWND owner = it->second.owner) {
                PlacementScope placement(window);
                SetWindowPos(window, owner, 0, 0, 0, 0,
                    SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
            } else Place(window, true);
        };
        window_layer::Start(protectFullscreen);
        SetTimer(window_, PolicyTimer, 1000, nullptr);
        Hook();
        // A clicked widget is lifted above other windows. Once the user moves on
        // to anything else, it returns to the desktop layer; otherwise closing or
        // minimizing that other window would reveal the widget over the user's work.
        foregroundHook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, Foreground, 0, 0,
                                          WINEVENT_OUTOFCONTEXT);
        UpdateLocationHook(GetForegroundWindow());
        Sweep();
        return true;
    }
    void Stop() {
        if (current_ == this) {
            coalesceRequestAll = nullptr;
            window_layer::Stop();
            desktopPlacementAnchor.Reset();
            InvalidateHostCache();
        }
        requestAllPending_ = false;
        foregroundDesktop = nullptr;
        if (hook_) { UnhookWinEvent(hook_); hook_ = nullptr; }
        if (reorderHook_) { UnhookWinEvent(reorderHook_); reorderHook_ = nullptr; }
        if (foregroundHook_) { UnhookWinEvent(foregroundHook_); foregroundHook_ = nullptr; }
        if (locationHook_) { UnhookWinEvent(locationHook_); locationHook_ = nullptr; }
        locationPid_ = locationTid_ = 0;
        if (window_) { DestroyWindow(window_); window_ = nullptr; }
        if (current_ == this) current_ = nullptr;
    }
private:
    static constexpr UINT_PTR SweepTimer = 1, SettleTimer = 2, DesktopTimer = 3, PolicyTimer = 4;
    static constexpr UINT PolicyMessage = WM_APP + 0x7d1;
    static constexpr UINT RequestAllMessage = WM_APP + 0x7d2;
    static bool CoalesceRequestAll() {
        if (!current_ || !current_->window_) return false;
        if (current_->requestAllPending_) return true;
        current_->requestAllPending_ = PostMessageW(current_->window_, RequestAllMessage, 0, 0) != FALSE;
        return current_->requestAllPending_;
    }
    // Scope EVENT_OBJECT_LOCATIONCHANGE to the current foreground window's
    // thread instead of (0, 0): a global location hook receives every
    // OBJID_CURSOR mouse-move event on the desktop and floods the UI queue.
    void UpdateLocationHook(HWND foreground) {
        DWORD pid = 0;
        const DWORD tid = foreground ? GetWindowThreadProcessId(foreground, &pid) : 0;
        if (!foreground || !pid || !tid || pid == GetCurrentProcessId()) {
            if (locationHook_) { UnhookWinEvent(locationHook_); locationHook_ = nullptr; }
            locationPid_ = locationTid_ = 0;
            return;
        }
        if (locationHook_ && pid == locationPid_ && tid == locationTid_) return;
        if (locationHook_) { UnhookWinEvent(locationHook_); locationHook_ = nullptr; }
        locationHook_ = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, Location,
                                        pid, tid, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        locationPid_ = locationHook_ ? pid : 0;
        locationTid_ = locationHook_ ? tid : 0;
    }
    static void CALLBACK Location(HWINEVENTHOOK, DWORD, HWND window, LONG object, LONG, DWORD, DWORD) {
        if (current_ && !current_->policyPending_ && object == OBJID_WINDOW && window == GetForegroundWindow())
            current_->policyPending_=PostMessageW(current_->window_, PolicyMessage, 0, 0)!=FALSE;
    }
    // While the desktop is in front, Explorer raises it again without a new
    // foreground change: after Win+D's animation and on every click on the
    // desktop (any monitor). Widgets restack this often until it leaves.
    static constexpr UINT DesktopMs = 250;
    static constexpr UINT SweepMs = 2000, SettleMs = 300, SweepCount = 30;
    static DWORD ShellProcess() {
        DWORD pid = 0;
        if (const auto shell = GetShellWindow()) GetWindowThreadProcessId(shell, &pid);
        return pid;
    }
    void Hook() {
        if (hook_) { UnhookWinEvent(hook_); hook_ = nullptr; }
        hookProcess_ = ShellProcess();
        hook_ = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_REORDER, nullptr, Event, hookProcess_, 0,
                                WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        // A desktop reorder is attributed to the thread that changed the
        // order, which need not be Explorer's. Never feed our own moves back.
        if (!reorderHook_) reorderHook_ = SetWinEventHook(EVENT_OBJECT_REORDER, EVENT_OBJECT_REORDER,
            nullptr, Event, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    }
    // Startup and Explorer restarts: restack periodically for one minute in
    // case the desktop host appears without a visible top-level show event.
    void Sweep() {
        if (notifyDisplayHost) notifyDisplayHost();
        sweeps_ = 0;
        SetTimer(window_, SweepTimer, SweepMs, nullptr);
        RequestAll();
    }
    static void CALLBACK Event(HWINEVENTHOOK hook, DWORD event, HWND window, LONG object, LONG child, DWORD, DWORD) {
        if (!current_ || child != CHILDID_SELF || !window) return;
        if (hook == current_->reorderHook_ || !current_->reorderHook_) {
            if (detail::DesktopReorder(event, window, object, child)) {
                if (detail::RepairRaisedHost(Host()))
                    SetTimer(current_->window_, SettleTimer, SettleMs, nullptr);
                return;
            }
            if (hook == current_->reorderHook_) return;
        }
        if (object != OBJID_WINDOW) return;
        if (GetAncestor(window, GA_PARENT) != GetDesktopWindow()) return;
        wchar_t name[16]{};
        if (!GetClassNameW(window, name, 16) || (wcscmp(name, L"WorkerW") && wcscmp(name, L"Progman"))) return;
        InvalidateHostCache();
        if (notifyDisplayHost) notifyDisplayHost();
        const HWND host = Host();
        detail::RepairRaisedHost(host);
        if (IsDesktopInteractionForeground(GetForegroundWindow(), host)) {
            window_layer::Refresh();
            RequestAll(true);
        }
        SetTimer(current_->window_, SettleTimer, SettleMs, nullptr);
    }
    static void CALLBACK Foreground(HWINEVENTHOOK, DWORD, HWND window, LONG, LONG, DWORD, DWORD) {
        if (current_) ForegroundChanged(window);
    }
public:
    static bool WatchesReorders() { return current_ && current_->reorderHook_; }
    // Called for every foreground change; public for tests.
    static void ForegroundChanged(HWND window) {
        if (current_) current_->UpdateLocationHook(window);
        const bool wasDesktop = foregroundDesktop != nullptr;
        const HWND host = Host();
        foregroundDesktop = IsDesktopInteractionForeground(window, host) ? host : nullptr;
        // A fullscreen exit can show residents synchronously inside Refresh.
        // Resolve their ceiling against the new foreground on that first show.
        window_layer::Refresh();
        if (foregroundDesktop) {
            if(IsDesktopForegroundWindow(window,host))selectedWidget = nullptr;
            detail::RepairRaisedHost(host, window);
            RequestAll(true);
            if (current_) {
                SetTimer(current_->window_, SettleTimer, SettleMs, nullptr);
                SetTimer(current_->window_, DesktopTimer, DesktopMs, nullptr);
            }
            return;
        }
        if (current_) KillTimer(current_->window_, DesktopTimer);
        if (wasDesktop) RequestAll();
        if (!selectedWidget || !window) return;
        // The selected widget itself, its glass and its popups (menus, editors) keep it selected.
        for (HWND w = window; w; w = GetWindow(w, GW_OWNER)) {
            if (w == selectedWidget || InDesktopLayer(w)) return;
            const HWND owner = SurfaceOwner(w);
            if (owner && (owner == selectedWidget || IsDesktopWidget(owner))) return;
        }
        selectedWidget = nullptr;
        RequestAll();
    }
private:
    static LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM w, LPARAM l) {
        auto* self = reinterpret_cast<Watcher*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<Watcher*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(window, message, w, l);
        if (message == RequestAllMessage) {
            self->requestAllPending_ = false;
            detail::DispatchCoalescedBatch();
            return 0;
        }
        if (message == PolicyMessage || (message == WM_TIMER && w == PolicyTimer)) {
            self->policyPending_=false;
            if (message == WM_TIMER && notifyDisplayHost) {
                const HWND host = Host();
                const HWND healthy = host && !IsHungAppWindow(host) ? host : nullptr;
                if (self->lastHost_ != healthy) {
                    self->lastHost_ = healthy;
                    notifyDisplayHost();
                }
            }
            window_layer::Refresh();
            if(self->slowPolicy_!=window_layer::balancedPolicyIdle) {
                self->slowPolicy_=window_layer::balancedPolicyIdle;
                SetTimer(window,PolicyTimer,self->slowPolicy_ ? 2000 : 1000,nullptr);
            }
            return 0;
        }
        if (message == self->taskbarCreated_ && self->taskbarCreated_) {
            InvalidateHostCache();
            self->Hook(); self->Sweep(); return 0;
        }
        if (message == WM_TIMER && w == DesktopTimer) {
            // Stop if the foreground left the desktop without an event reaching us.
            if (IsDesktopInteractionForeground(GetForegroundWindow(), Host())) RequestAll();
            else { foregroundDesktop = nullptr; KillTimer(window, DesktopTimer); RequestAll(); }
            return 0;
        }
        if (message == WM_TIMER && w == SettleTimer) {
            KillTimer(window, SettleTimer); RequestAll(); return 0;
        }
        if (message == WM_TIMER && w == SweepTimer) {
            if (!self->hookProcess_ && ShellProcess()) self->Hook();
            RequestAll();
            if (++self->sweeps_ >= SweepCount) KillTimer(window, SweepTimer);
            return 0;
        }
        return DefWindowProcW(window, message, w, l);
    }
    static inline Watcher* current_ = nullptr;
    HWND window_ = nullptr;
    HWND lastHost_ = nullptr;
    HWINEVENTHOOK hook_ = nullptr, reorderHook_ = nullptr, foregroundHook_ = nullptr, locationHook_ = nullptr;
    DWORD hookProcess_ = 0, locationPid_ = 0, locationTid_ = 0;
    UINT taskbarCreated_ = 0;
    unsigned sweeps_ = 0;
    bool policyPending_ = false, slowPolicy_ = false, requestAllPending_ = false;
};
}  // namespace lume::platform::windows::desktop_level
