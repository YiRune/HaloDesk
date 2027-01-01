#pragma once
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/shell_surface.h"
#include "platform/windows/widget_ui/desktop_peek.h"
#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <algorithm>
#include <cstdint>
#include <functional>
#include <unordered_map>
#include <utility>
#include <cwchar>
#include <vector>

namespace lume::platform::windows::window_layer {
enum class Kind { Desktop, Popup, Editor, ExplicitTool, Island };
struct Context {
    HWND foreground = nullptr;
    bool foreignForeground = false;
    bool allDisplays = false;
    bool exclusive = false;
    std::vector<RECT> fullscreen;
    std::vector<RECT> maximized;
    // Cached with the foreground policy, independently of fullscreen hiding.
    // Used only to suspend invisible desktop content, never to hide overlays.
    RECT foregroundBounds{};
    // Shares the fullscreen hiding policy with exclusive D3D, but is not
    // itself evidence that the user is playing a game.
    bool presentation = false;
};
inline bool Covers(const RECT& window, const RECT& monitor) {
    return window.left <= monitor.left && window.top <= monitor.top &&
           window.right >= monitor.right && window.bottom >= monitor.bottom;
}
inline bool Intersects(const RECT& a, const RECT& b) {
    RECT overlap{}; return IntersectRect(&overlap, &a, &b) != FALSE;
}
inline bool ShellDesktop(HWND window) {
    DWORD pid = 0, shell = 0;
    GetWindowThreadProcessId(window, &pid); GetWindowThreadProcessId(GetShellWindow(), &shell);
    wchar_t name[64]{}; GetClassNameW(window, name, 64);
    return shell && pid == shell && (!wcscmp(name, L"Progman") || !wcscmp(name, L"WorkerW"));
}
using shell_surface::ShellSurfaceImage;
using shell_surface::ExplorerSurfaceClass;
using shell_surface::ShellSurface;
inline bool ExclusiveNotificationState(QUERY_USER_NOTIFICATION_STATE state) {
    return state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_PRESENTATION_MODE;
}
inline bool OrdinaryFrame(DWORD style) {
    // Keep maximized Chromium, Qt and UWP custom frames out of the game
    // classification even when hiding the taskbar expands their work area.
    return (style & WS_CAPTION) == WS_CAPTION ||
        ((style & WS_THICKFRAME) && (style & WS_MAXIMIZEBOX));
}
inline bool ForegroundCoversMonitor(const RECT& bounds, const RECT& monitor, bool maximized, DWORD style,
                                   QUERY_USER_NOTIFICATION_STATE notification) {
    const bool ordinaryFrame = OrdinaryFrame(style);
    // Borderless fullscreen games can report 1-2px inset extended frame bounds
    // while still occupying the entire display.
    const bool covers = ordinaryFrame
        ? Covers(bounds, monitor)
        : (bounds.left <= monitor.left + 2 && bounds.top <= monitor.top + 2 &&
           bounds.right >= monitor.right - 2 && bounds.bottom >= monitor.bottom - 2);
    return covers &&
        (!maximized || !ordinaryFrame || ExclusiveNotificationState(notification));
}
inline bool ForegroundCanOccludeContent(DWORD exStyle) {
    return !(exStyle & (WS_EX_LAYERED | WS_EX_TRANSPARENT));
}
// Keep geometry and notification-state decisions together. Clearing only the
// monitor list for a taskbar thumbnail would let stale QUNS fullscreen state
// immediately turn that same shell foreground into global suppression.
inline void ApplyForegroundProtection(Context& result, bool shellForeground, QUERY_USER_NOTIFICATION_STATE state) {
    result.exclusive = false;
    result.allDisplays = false;
    result.presentation = !shellForeground && state == QUNS_PRESENTATION_MODE;
    if (shellForeground) {
        result.fullscreen.clear();
        result.maximized.clear();
        result.foreignForeground = false;
        result.foregroundBounds = {};
        return;
    }
    if (ExclusiveNotificationState(state)) {
        result.exclusive = true;
        result.allDisplays = result.fullscreen.empty();
    }
}
inline void CollectFullscreen(Context& result, RECT bounds, bool maximized, DWORD style,
                              QUERY_USER_NOTIFICATION_STATE notification) {
    struct Scan {
        RECT bounds;
        bool maximized;
        DWORD style;
        QUERY_USER_NOTIFICATION_STATE notification;
        std::vector<RECT>& displays;
    } scan{bounds, maximized, style, notification, result.fullscreen};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL {
        auto& value = *reinterpret_cast<Scan*>(data);
        MONITORINFO info{sizeof(info)};
        if (GetMonitorInfoW(monitor, &info) && ForegroundCoversMonitor(value.bounds, info.rcMonitor,
                value.maximized, value.style, value.notification))
            value.displays.push_back(info.rcMonitor);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&scan));
}
inline void CollectBorderlessOwner(Context& result, HWND foreground) {
    const HWND owner = GetAncestor(foreground, GA_ROOTOWNER);
    if (!owner || owner == foreground || !IsWindowVisible(owner) || IsIconic(owner)) return;
    const auto style = static_cast<DWORD>(GetWindowLongPtrW(owner, GWL_STYLE));
    if (OrdinaryFrame(style) || ShellDesktop(owner)) return;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(owner, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return;
    RECT bounds{};
    if (SUCCEEDED(DwmGetWindowAttribute(owner, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds))) ||
        GetWindowRect(owner, &bounds))
        CollectFullscreen(result, bounds, IsZoomed(owner) != FALSE, style, QUNS_ACCEPTS_NOTIFICATIONS);
}
inline Context Capture() {
    Context result; result.foreground = GetForegroundWindow();
    const HWND foreground = result.foreground;
    QUERY_USER_NOTIFICATION_STATE state = QUNS_ACCEPTS_NOTIFICATIONS;
    if (FAILED(SHQueryUserNotificationState(&state))) state = QUNS_ACCEPTS_NOTIFICATIONS;
    DWORD pid = 0; GetWindowThreadProcessId(foreground, &pid);
    const bool application = foreground && IsWindowVisible(foreground) && !IsIconic(foreground) &&
        pid && pid != GetCurrentProcessId() && !ShellDesktop(foreground);
    result.foreignForeground = application;
    bool ordinaryNonFullscreen = false;
    if (application) {
        RECT bounds{};
        DWORD cloaked = 0;
        const bool hidden = SUCCEEDED(DwmGetWindowAttribute(foreground, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked;
        if (!hidden && (SUCCEEDED(DwmGetWindowAttribute(foreground, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds))) ||
                        GetWindowRect(foreground, &bounds))) {
            const auto exStyle = GetWindowLongPtrW(foreground, GWL_EXSTYLE);
            if (ForegroundCanOccludeContent(static_cast<DWORD>(exStyle))) result.foregroundBounds = bounds;
            const bool maximized = IsZoomed(foreground) != FALSE;
            const auto style = static_cast<DWORD>(GetWindowLongPtrW(foreground, GWL_STYLE));
            CollectFullscreen(result, bounds, maximized, style, state);
            if (result.fullscreen.empty()) CollectBorderlessOwner(result, foreground);
            if (maximized) {
                if (const HMONITOR mon = MonitorFromWindow(foreground, MONITOR_DEFAULTTONEAREST)) {
                    MONITORINFO info{sizeof(info)};
                    if (GetMonitorInfoW(mon, &info)) result.maximized.push_back(info.rcMonitor);
                }
            }
            if (OrdinaryFrame(style) && result.fullscreen.empty()) {
                if (const HMONITOR mon = MonitorFromWindow(foreground, MONITOR_DEFAULTTONEAREST)) {
                    MONITORINFO info{sizeof(info)};
                    if (GetMonitorInfoW(mon, &info) && !Covers(bounds, info.rcMonitor))
                        ordinaryNonFullscreen = true;
                }
            }
        }
    }
    // When the user Alt+Tabs out of a D3D fullscreen game to a normal windowed
    // application, SHQueryUserNotificationState can keep reporting QUNS_RUNNING_D3D_FULL_SCREEN
    // while the game stays visible behind it. Do not treat that stale QUNS state
    // as fullscreen protection for the active desktop window.
    if (ordinaryNonFullscreen && ExclusiveNotificationState(state))
        state = QUNS_ACCEPTS_NOTIFICATIONS;
    bool shellForeground = ShellDesktop(foreground) || ShellDesktop(GetAncestor(foreground, GA_ROOT));
    // Avoid opening the foreground process on ordinary windowed-app refreshes.
    if (!shellForeground && (!result.fullscreen.empty() || !result.maximized.empty() || ExclusiveNotificationState(state)))
        shellForeground = ShellSurface(foreground);
    ApplyForegroundProtection(result, shellForeground, state);
    return result;
}
// Global budget for desktop surfaces, set on the watcher's UI thread.
inline thread_local bool balancedIdle=false;
inline thread_local bool balancedPolicyIdle=false;
inline thread_local std::function<bool(const Context&)> balancedPolicy;
inline thread_local bool fullscreenProtection=true;
inline bool Protected(const RECT& bounds, const Context& state, bool hideFullscreen = true) {
    return fullscreenProtection && (state.allDisplays || ((hideFullscreen || state.exclusive) &&
        std::any_of(state.fullscreen.begin(), state.fullscreen.end(),
            [&](const RECT& display) { return Intersects(bounds, display); })));
}
inline bool MaximizedOn(const RECT& bounds, const Context& state) {
    return fullscreenProtection &&
        std::any_of(state.maximized.begin(), state.maximized.end(),
            [&](const RECT& display) { return Intersects(bounds, display); });
}
inline thread_local Context context;
inline thread_local bool enabled = false, applying = false;
inline thread_local bool contextInitialized = false;
inline thread_local std::uint64_t updateCount = 0;
inline thread_local std::function<void(HWND, Kind, bool)> observer;
inline thread_local std::function<HWND()> applicationCeiling;
inline thread_local std::function<bool()> desktopForeground;
inline thread_local void (*showInDesktopLayer)(HWND) = nullptr;
// Injection seam for isolated tests; production always reads the actual desktop.
inline thread_local std::function<Context()> contextReader;
inline Context ReadContext() { return contextReader ? contextReader() : Capture(); }
// Notifications and deliberate edge summons never inherit a resident
// widget's opt-out from fullscreen suppression.
inline bool IsMonitorFullscreenOrBorderless(const RECT& area, const Context& state) {
    return state.allDisplays || (state.exclusive && state.fullscreen.empty()) ||
        std::any_of(state.fullscreen.begin(), state.fullscreen.end(),
            [&](const RECT& monitor) { return Intersects(area, monitor); });
}
inline bool IsMonitorFullscreenOrBorderless(const RECT& area) {
    return IsMonitorFullscreenOrBorderless(area, ReadContext());
}
struct Entry {
    Kind kind; HWND owner; bool wanted; bool suppressed; bool pending = false;
    bool aboveApplications = false, hideFullscreen = true;
    bool contentOccluded = false;
    bool fullscreenBypass = false;
    // Logical attachment for a user-invoked Dock popup. Never a Win32 owner.
    HWND interactionDock = nullptr;
};
inline thread_local std::unordered_map<HWND, Entry> windows;
inline constexpr wchar_t OwnerGlassSurfaceProp[] = L"Lume.OwnerGlassSurface.v1";
struct CompanionEntry {
    HWND glass = nullptr;
    HWND display = nullptr;
    bool scanned = false;
};
inline thread_local std::unordered_map<HWND, CompanionEntry> companions;
// Some users of the header-only policy have no display worker. Installed by
// DesktopDisplayHost on the thread that owns the registered input windows.
inline thread_local void (*displayPolicyChanged)(HWND) = nullptr;
inline void RegisterDisplayCompanion(HWND owner, HWND display) {
    if (!lume::window_ids::LocalWindow(owner) || !lume::window_ids::LocalWindow(display) ||
        GetPropW(display, lume::window_ids::DesktopCompanionOwnerProp) != owner ||
        !SetPropW(owner, lume::window_ids::OwnerDisplaySurfaceProp, display)) return;
    companions[owner].display = display;
}
inline void UnregisterDisplayCompanion(HWND owner, HWND display) {
    if (display && GetPropW(owner, lume::window_ids::OwnerDisplaySurfaceProp) == display)
        RemovePropW(owner, lume::window_ids::OwnerDisplaySurfaceProp);
    const auto it = companions.find(owner);
    if (it != companions.end() && (!display || it->second.display == display)) it->second.display = nullptr;
}
inline void ForgetCompanions(HWND window) {
    if (!window) return;
    companions.erase(window);
    for (auto& pair : companions) {
        if (pair.second.display == window) pair.second.display = nullptr;
        if (pair.second.glass == window) pair.second.glass = nullptr;
    }
}
inline std::pair<HWND, HWND> ResolveCompanions(HWND owner) {
    if (!lume::window_ids::LocalWindow(owner)) return {nullptr, nullptr};
    HWND propGlass = reinterpret_cast<HWND>(GetPropW(owner, OwnerGlassSurfaceProp));
    if (propGlass && (!lume::window_ids::LocalWindow(propGlass) ||
        GetPropW(propGlass, lume::window_ids::GlassSurfaceOwnerProp) != owner)) {
        propGlass = nullptr;
    }
    auto& entry = companions[owner];
    if (propGlass) {
        entry.glass = propGlass;
    } else if (entry.glass && (!lume::window_ids::LocalWindow(entry.glass) ||
               GetPropW(entry.glass, lume::window_ids::GlassSurfaceOwnerProp) != owner)) {
        entry.glass = nullptr;
        entry.scanned = false;
    }
    entry.display = lume::window_ids::DisplayForInput(owner);
    const bool registeredOwner = windows.find(owner) != windows.end();
    const bool hasLiveGlassOwner = GetPropW(owner, lume::window_ids::GlassOwnerProp) != nullptr;
    // Registered production owners track display companions directly and glass
    // surfaces via OwnerGlassSurfaceProp, avoiding EnumWindows entirely.
    // Unregistered fixtures fall back to a single cached EnumWindows scan.
    if (!entry.scanned && !entry.glass && (!registeredOwner || hasLiveGlassOwner)) {
        struct Search { HWND owner, glass; } search{owner, entry.glass};
        EnumWindows([](HWND window, LPARAM data) -> BOOL {
            auto& s = *reinterpret_cast<Search*>(data);
            DWORD pid = 0;
            GetWindowThreadProcessId(window, &pid);
            if (pid != GetCurrentProcessId()) return TRUE;
            if (!s.glass && GetPropW(window, lume::window_ids::GlassSurfaceOwnerProp) == s.owner) s.glass = window;
            return !s.glass;
        }, reinterpret_cast<LPARAM>(&search));
        entry.glass = search.glass;
        entry.scanned = true;
    }
    return {entry.glass, entry.display};
}
inline const Entry* IslandPolicy(const Entry& entry) {
    const Entry* current=&entry;
    for(unsigned depth=0;depth<8;++depth) {
        if(current->kind==Kind::Island)return current;
        const auto parent=windows.find(current->owner);
        if(parent==windows.end())break;
        current=&parent->second;
    }
    return nullptr;
}
inline bool Overlay(const Entry& entry) {
    const Entry* current = &entry;
    for (unsigned depth = 0; depth < 8; ++depth) {
        if ((current->kind == Kind::Island || current->kind == Kind::Desktop || current->kind == Kind::Popup) &&
            current->aboveApplications) return true;
        const auto parent = windows.find(current->owner);
        if (parent == windows.end()) break;
        current = &parent->second;
    }
    return false;
}
inline bool Suppressed(HWND window) {
    return window && GetPropW(window, lume::window_ids::LayerSuppressedProp) != nullptr;
}
inline bool Registered(HWND window) {
    return window && GetPropW(window, lume::window_ids::LayerRoleProp) != nullptr;
}
inline bool ResidentDesktop(const Entry& entry) {
    return !entry.owner && (entry.kind == Kind::Desktop || entry.kind == Kind::Island) && !Overlay(entry);
}
inline bool WantsDesktop(HWND window) {
    const auto found = windows.find(window);
    return found != windows.end() && ResidentDesktop(found->second) && found->second.wanted;
}
// Explicit lifecycle hiding (for example a suspended clock) differs from
// Explorer minimizing/hiding a still-enabled resident surface during Win+D.
inline void WantHidden(HWND window) {
    const auto found = windows.find(window);
    if (found != windows.end()) found->second.wanted = false;
}
inline void RestoreDesktop(HWND window) {
    const auto found = windows.find(window);
    if (found == windows.end() || !ResidentDesktop(found->second) || !found->second.wanted ||
        found->second.suppressed || Suppressed(window) || !desktopForeground || !desktopForeground() ||
        (!IsIconic(window) && IsWindowVisible(window))) return;
    // DockDesktopLayer::Place decides visibility for the pair after checking
    // SmartHide. Showing its icon root here would immediately hide it again
    // on every desktop refresh while an overlapping app remains above it.
    if (!IsIconic(window) && lume::window_ids::IsClass(window, lume::window_ids::DockIconsClass)) return;
    // Restore without activation. The module's restack handler immediately
    // places it inside its desktop band, under the same application ceiling.
    // No topmost transition is needed to undo Show Desktop minimization.
    if (showInDesktopLayer && !IsIconic(window)) showInDesktopLayer(window);
    else ShowWindow(window, SW_SHOWNOACTIVATE);
}
inline bool DesktopFamily(HWND window) {
    const auto role=reinterpret_cast<ULONG_PTR>(GetPropW(window,lume::window_ids::LayerRoleProp));
    return role==static_cast<ULONG_PTR>(Kind::Desktop)+1 || role==static_cast<ULONG_PTR>(Kind::Popup)+1 ||
        role==static_cast<ULONG_PTR>(Kind::Island)+1;
}
inline bool OwnerBlocks(const Entry& entry) {
    // A submenu can be visited before its parent in Update(). Follow only
    // popup owners, using the same bound as Overlay and IslandPolicy.
    const Entry* current = &entry;
    for (unsigned depth = 0; depth < 8 && current->owner; ++depth) {
        const HWND owner = current->owner;
        if (!IsWindow(owner) || Suppressed(owner)) return true;
        if (current->kind != Kind::Popup) break;
        if (!IsWindowVisible(owner)) return true;
        const auto parent = windows.find(owner);
        if (parent == windows.end() || parent->second.kind != Kind::Popup || parent->second.fullscreenBypass) break;
        current = &parent->second;
    }
    return false;
}
// Only descendants of the Dock that owns the current explicit interaction
// may follow it above a game. Ordinary popups and widgets stay suppressed.
inline HWND InteractionRoot(const Entry& entry, unsigned* distance = nullptr) {
    const Entry* node = &entry;
    for (unsigned depth = 0; depth < 8 && (node->kind == Kind::Popup || node->kind == Kind::ExplicitTool); ++depth) {
        const HWND parent = node->interactionDock ? node->interactionDock : node->owner;
        if (!parent) break;
        const auto found = windows.find(parent);
        if (found == windows.end()) break;
        node = &found->second;
        if (node->kind == Kind::Desktop && node->interactionDock == parent && node->fullscreenBypass) {
            if (distance) *distance = depth + 1;
            return parent;
        }
    }
    return nullptr;
}
inline bool BelongsToDock(HWND window, HWND dock) {
    const auto found = windows.find(window);
    return dock && found != windows.end() && InteractionRoot(found->second) == dock;
}
inline bool Blocked(HWND window, const Entry& entry, const Context& state, const RECT* proposed = nullptr) {
    if (!enabled || entry.kind == Kind::ExplicitTool || entry.fullscreenBypass) return false;
    if (OwnerBlocks(entry)) return true;
    if (entry.kind == Kind::Popup) {
        const HWND dock = InteractionRoot(entry);
        if (dock && IsWindowVisible(dock) && !Suppressed(dock)) return false;
    }
    RECT bounds{}; if(proposed)bounds=*proposed;else GetWindowRect(window, &bounds);
    if (IsRectEmpty(&bounds) && entry.owner) GetWindowRect(entry.owner, &bounds);
    const auto* island=IslandPolicy(entry);
    if (balancedIdle && entry.kind!=Kind::Editor) return true;
    if (island && island->hideFullscreen && MaximizedOn(bounds, state)) return true;
    return Protected(bounds,state,island?island->hideFullscreen:true);
}
inline void HideCompanions(HWND owner) {
    const auto [glass, display] = ResolveCompanions(owner);
    if (glass) {
        // The material worker owns this HWND and checks the owner's current
        // suppression flag before every show; never wait on that thread here.
        PostMessageW(glass, lume::window_ids::GlassRestackMessage, 0, 0);
        ShowWindowAsync(glass, SW_HIDE);
    }
    if (displayPolicyChanged) displayPolicyChanged(owner);
    if (display && !GetPropW(display, lume::window_ids::DisplayHostThreadProp)) {
        ShowWindowAsync(display, SW_HIDE);
    }
}
inline UINT RestackMessage() { static const UINT value = RegisterWindowMessageW(L"Lume.DesktopLevel.v1"); return value; }
inline UINT PolicyMessage() { static const UINT value = RegisterWindowMessageW(L"Lume.DisplayPolicy.v1"); return value; }
inline UINT ContentVisibilityMessage() { static const UINT value = RegisterWindowMessageW(L"Lume.ContentVisibility.v1"); return value; }
inline bool ContentOccluded(HWND window) {
    if (!enabled || !context.foreignForeground || IsRectEmpty(&context.foregroundBounds)) return false;
    const auto found = windows.find(window);
    if (found == windows.end()) return false;
    const Entry* entry=&found->second;
    for(unsigned depth=0;entry->owner&&depth<8;++depth) {
        const auto owner=windows.find(entry->owner);if(owner==windows.end())return false;entry=&owner->second;
    }
    if(!ResidentDesktop(*entry)||entry->fullscreenBypass)return false;
    RECT bounds{};
    return GetWindowRect(window, &bounds) && !IsRectEmpty(&bounds) && Covers(context.foregroundBounds, bounds);
}
inline bool ContentVisible(HWND window) {
    return window && IsWindowVisible(window) && !IsIconic(window) && !Suppressed(window) && !ContentOccluded(window);
}
inline void Apply(HWND window) {
    const auto found = windows.find(window); if (found == windows.end() || !IsWindow(window)) return;
    const bool occluded = ContentOccluded(window);
    if (found->second.contentOccluded != occluded) {
        found->second.contentOccluded = occluded;
        if(occluded)SetPropW(window,lume::window_ids::ContentOccludedProp,reinterpret_cast<HANDLE>(1));
        else RemovePropW(window,lume::window_ids::ContentOccludedProp);
        PostMessageW(window, ContentVisibilityMessage(), 0, 0);
        // Only on coverage transitions. Wake worker-owned material HWNDs
        // without restacking, hiding or waiting for their message threads.
        if (const auto [glass, display] = ResolveCompanions(window); glass) {
            (void)display;
            PostMessageW(glass, ContentVisibilityMessage(), 0, 0);
        }
    }
    const Entry previous = found->second;
    const bool blocked = Blocked(window, previous, context);
    if (blocked == previous.suppressed && !(Suppressed(window) && !blocked) &&
        !(blocked && IsWindowVisible(window))) return;
    found->second.suppressed = blocked;
    const bool wasApplying = applying; applying = true;
    if (blocked) {
        SetPropW(window, lume::window_ids::LayerSuppressedProp, reinterpret_cast<HANDLE>(1));
        HideCompanions(window);
        if (previous.kind == Kind::Popup) {
            found->second.wanted = false;
        }
        if (previous.kind == Kind::Popup || previous.kind == Kind::Desktop || previous.kind == Kind::Island)
            SendMessageW(window, WM_CANCELMODE, 0, 0);
        if (GetCapture() == window) ReleaseCapture();
        if (IsWindow(window)) ShowWindow(window, SW_HIDE);
    } else {
        RemovePropW(window, lume::window_ids::LayerSuppressedProp);
        if (previous.wanted) {
            if (showInDesktopLayer && !Overlay(previous) && !IsIconic(window) &&
                (previous.kind == Kind::Desktop || ResidentDesktop(previous))) {
                // Show in the resolved slot, without a visible trip to HWND_BOTTOM.
                showInDesktopLayer(window);
            } else {
                const HWND ceiling = applicationCeiling ? applicationCeiling() : nullptr;
                SetWindowPos(window, Overlay(previous)?HWND_TOPMOST:
                    previous.kind == Kind::Editor && ceiling ? ceiling : HWND_BOTTOM, 0, 0, 0, 0,
                    SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
            }
            PostMessageW(window, RestackMessage(), 0, 0);
        }
        if (displayPolicyChanged) displayPolicyChanged(window);
    }
    applying = wasApplying;
    if (observer) observer(window, previous.kind, blocked);
}
inline bool SameRects(const std::vector<RECT>& a, const std::vector<RECT>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (!EqualRect(&a[i], &b[i])) return false;
    return true;
}
inline bool SameContext(const Context& a, const Context& b) {
    return a.foreground == b.foreground &&
        a.foreignForeground == b.foreignForeground &&
        a.allDisplays == b.allDisplays &&
        a.exclusive == b.exclusive &&
        a.presentation == b.presentation &&
        EqualRect(&a.foregroundBounds, &b.foregroundBounds) &&
        SameRects(a.fullscreen, b.fullscreen) &&
        SameRects(a.maximized, b.maximized);
}
inline void Update(const Context& next) {
    context = next;
    contextInitialized = true;
    ++updateCount;
    std::vector<HWND> roots, children;
    for (const auto& pair : windows) (pair.second.owner ? children : roots).push_back(pair.first);
    for (const auto window : roots) Apply(window);
    for (const auto window : children) Apply(window);
}
inline void Refresh() {
    if (!enabled) return;
    auto next=ReadContext();
    const bool nextPolicyIdle=balancedPolicy && balancedPolicy(next);
    const bool nextIdle=fullscreenProtection && nextPolicyIdle;
    // Skip redundant Apply() sweeps whenever context and balanced-idle state
    // are unchanged, including when maximized windows are open. Keep checking
    // while fullscreen/allDisplays is active so widget moves update promptly.
    if (contextInitialized && nextIdle == balancedIdle && nextPolicyIdle == balancedPolicyIdle &&
        SameContext(context, next) && context.fullscreen.empty() && !context.allDisplays) {
        // Owner visibility can change without changing the foreground context.
        // Let Update take a snapshot before WM_CANCELMODE can destroy a menu.
        const bool cancelPopup = std::any_of(windows.begin(), windows.end(), [](const auto& pair) {
            const auto& entry = pair.second;
            return entry.kind == Kind::Popup && !entry.suppressed && !entry.fullscreenBypass && OwnerBlocks(entry);
        });
        if (!cancelPopup) return;
    }
    balancedPolicyIdle=nextPolicyIdle;
    balancedIdle=nextIdle;
    Update(next);
}
inline void WantVisible(HWND window) {
    const auto i=windows.find(window);if(i==windows.end())return;
    i->second.wanted=true;
    if(enabled)context=ReadContext();
    Apply(window);
}
inline void Start(bool protectFullscreen = true) {
    fullscreenProtection = protectFullscreen;
    enabled = true;
    contextInitialized = false;
    Refresh();
}
inline void Stop() {
    enabled = false;
    contextInitialized = false;
    fullscreenProtection = true;
    balancedPolicy={}; balancedIdle=false; balancedPolicyIdle=false;
    Update({});
    contextInitialized = false;
    companions.clear();
    observer = {}; desktopForeground = {}; showInDesktopLayer = nullptr;
}
inline void EndDockInteraction(HWND dock);
inline LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR) {
    if (message == WM_SYSCOMMAND && (w & 0xfff0) == SC_MINIMIZE) {
        const auto i = windows.find(window);
        if (i != windows.end() && i->second.kind == Kind::Desktop) return 0;
    }
    if (message == RestackMessage()) RestoreDesktop(window);
    if(message==PolicyMessage()) {
        const auto i=windows.find(window);if(i!=windows.end())i->second.pending=false;
        if(enabled)context=ReadContext();Apply(window);return 0;
    }
    if (message == WM_NCDESTROY) {
        EndDockInteraction(window);
        windows.erase(window); ForgetCompanions(window); RemovePropW(window, lume::window_ids::LayerSuppressedProp);
        RemovePropW(window,lume::window_ids::ContentOccludedProp);
        desktop_peek::Forget(window);
        RemovePropW(window, lume::window_ids::LayerRoleProp); RemoveWindowSubclass(window, Procedure, id);
        return DefSubclassProc(window, message, w, l);
    }
    if (message == WM_WINDOWPOSCHANGING && l) {
        auto* position = reinterpret_cast<WINDOWPOS*>(l);
        auto found = windows.find(window);
        if (found != windows.end() && !applying) {
            if (position->flags & SWP_HIDEWINDOW) {
                const bool desktopTransition = ResidentDesktop(found->second) &&
                    (IsIconic(window) || (desktopForeground && desktopForeground()));
                if (!desktopTransition) found->second.wanted = false;
            }
            if (position->flags & SWP_SHOWWINDOW) {
                found->second.wanted = true;
                if (enabled) context = ReadContext();
            }
            RECT proposed{};GetWindowRect(window,&proposed);
            const LONG width=proposed.right-proposed.left,height=proposed.bottom-proposed.top;
            if(!(position->flags&SWP_NOMOVE)){proposed.left=position->x;proposed.top=position->y;proposed.right=proposed.left+width;proposed.bottom=proposed.top+height;}
            if(!(position->flags&SWP_NOSIZE)){proposed.right=proposed.left+position->cx;proposed.bottom=proposed.top+position->cy;}
            if (Blocked(window, found->second, context,&proposed)) {
                if(found->second.kind==Kind::Popup)found->second.wanted=false;
                SetPropW(window, lume::window_ids::LayerSuppressedProp, reinterpret_cast<HANDLE>(1));
                if (displayPolicyChanged) displayPolicyChanged(window);
                position->flags = (position->flags & ~SWP_SHOWWINDOW) | SWP_HIDEWINDOW | SWP_NOACTIVATE;
                if(!found->second.pending)found->second.pending=PostMessageW(window,PolicyMessage(),0,0)!=FALSE;
            } else if((position->flags&SWP_SHOWWINDOW) && (found->second.suppressed || Suppressed(window))) {
                // A deliberate show can follow its owner's restoration before
                // the queued family refresh. Clear the old policy state now;
                // otherwise a later protection event may skip hiding this popup.
                found->second.suppressed=false;
                RemovePropW(window,lume::window_ids::LayerSuppressedProp);
            }
            if (found->second.kind != Kind::ExplicitTool && !found->second.fullscreenBypass &&
                !Overlay(found->second) && !(position->flags & SWP_NOZORDER) &&
                position->hwndInsertAfter == HWND_TOPMOST) {
                const HWND ceiling = applicationCeiling ? applicationCeiling() : nullptr;
                position->hwndInsertAfter = found->second.kind == Kind::Popup && ceiling ? ceiling : HWND_NOTOPMOST;
                position->flags |= SWP_NOACTIVATE | SWP_NOOWNERZORDER;
            }
            if(enabled && found->second.kind==Kind::Popup && !found->second.fullscreenBypass && !Overlay(found->second) && context.foreignForeground &&
               ((position->flags&SWP_SHOWWINDOW)||!(position->flags&SWP_NOZORDER)) && applicationCeiling) {
                if(const HWND ceiling=applicationCeiling()){
                    position->hwndInsertAfter=ceiling;position->flags&=~SWP_NOZORDER;
                    position->flags|=SWP_NOACTIVATE|SWP_NOOWNERZORDER;
                }
            }
        }
    }
    return DefSubclassProc(window, message, w, l);
}
inline bool Register(HWND window, Kind kind, HWND owner = nullptr, bool aboveApplications = false, bool hideFullscreen = true) {
    if (!window || GetWindowThreadProcessId(window, nullptr) != GetCurrentThreadId()) return false;
    if (windows.count(window)) return true;
    if (!SetWindowSubclass(window, Procedure, 0x4c5952, 0)) return false;
    const auto inserted=windows.emplace(window, Entry{kind,owner,IsWindowVisible(window)!=FALSE,false,false,
        kind==Kind::Island&&aboveApplications,hideFullscreen});
    if (owner && GetPropW(window, lume::window_ids::DesktopCompanionOwnerProp) == owner)
        RegisterDisplayCompanion(owner, window);
    SetPropW(window, lume::window_ids::LayerRoleProp, reinterpret_cast<HANDLE>(static_cast<ULONG_PTR>(kind) + 1));
    // Aero Peek previews another application by fading ordinary windows. The
    // Dock, widgets and their display companions remain part of the desktop,
    // including an island the user keeps above apps. Editors and transient
    // popups retain normal preview behavior; the manager is never registered
    // as a desktop surface. Fullscreen suppression still hides these HWNDs.
    if (kind == Kind::Desktop || kind == Kind::Island) desktop_peek::SetExcluded(window, true);
    if (kind != Kind::ExplicitTool && !Overlay(inserted.first->second) && (GetWindowLongPtrW(window,GWL_EXSTYLE)&WS_EX_TOPMOST))
        SetWindowPos(window,HWND_BOTTOM,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOOWNERZORDER);
    if (enabled) { context = ReadContext(); Apply(window); }
    return true;
}
inline void ConfigureIsland(HWND window,bool aboveApplications,bool hideFullscreen) {
    const auto found=windows.find(window);
    if(found==windows.end()||found->second.kind!=Kind::Island)return;
    found->second.aboveApplications=aboveApplications;found->second.hideFullscreen=hideFullscreen;
    if(enabled){context=ReadContext();Apply(window);}
}
inline void SetAboveApplications(HWND window,bool aboveApplications) {
    const auto found=windows.find(window);
    if(found==windows.end()||(found->second.kind!=Kind::Desktop&&found->second.kind!=Kind::Island&&found->second.kind!=Kind::Popup))return;
    if(found->second.aboveApplications==aboveApplications)return;
    found->second.aboveApplications=aboveApplications;
    if(enabled){context=ReadContext();Apply(window);}
}
inline bool BeginDockInteraction(HWND dock) {
    const auto root = windows.find(dock);
    if (root == windows.end() || root->second.kind != Kind::Desktop || !root->second.fullscreenBypass ||
        !root->second.aboveApplications || !IsWindowVisible(dock) || Suppressed(dock)) return false;
    root->second.interactionDock = dock;
    return true;
}
inline void BindDockPopup(HWND popup, HWND dock) {
    const auto found = windows.find(popup);
    if (found == windows.end() || found->second.kind != Kind::Popup) return;
    const auto root = windows.find(dock);
    if (dock && (root == windows.end() || root->second.interactionDock != dock ||
                 root->second.kind != Kind::Desktop || !root->second.fullscreenBypass)) dock = nullptr;
    if (found->second.interactionDock == dock) return;
    found->second.interactionDock = dock;
    // The caller hides both the input and visual HWNDs before unbinding.
    // Reapplying during teardown could re-enter their WM_CANCELMODE handler.
    if (dock && enabled) Apply(popup);
}
inline void EndDockInteraction(HWND dock) {
    const auto root = windows.find(dock);
    if (!dock || root == windows.end() || root->second.interactionDock != dock) return;
    std::vector<std::pair<unsigned, HWND>> family;
    for (const auto& [window, entry] : windows) {
        unsigned depth = 0;
        if (InteractionRoot(entry, &depth) == dock) family.emplace_back(depth, window);
    }
    root->second.interactionDock = nullptr;
    // Close child menus before their owners, even with fullscreen protection
    // disabled. Modal menus own capture and run a nested message pump.
    std::sort(family.begin(), family.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& item : family) BindDockPopup(item.second, nullptr);
    for (const auto& item : family) {
        const HWND window = item.second;
        if (windows.find(window) == windows.end()) continue;
        if (lume::window_ids::IsClass(window, lume::window_ids::WidgetMenuClass)) {
            SendMessageW(window, WM_CANCELMODE, 0, 0);
            if (GetCapture() == window) ReleaseCapture();
        } else if (enabled) {
            Apply(window);
        }
    }
}
inline bool SetFullscreenBypass(HWND window,bool bypass) {
    if (!bypass) EndDockInteraction(window);
    const auto found=windows.find(window);
    if(found==windows.end())return false;
    if(found->second.kind==Kind::Popup) {
        const auto owner=windows.find(found->second.owner);
        if(bypass&&(owner==windows.end()||!owner->second.fullscreenBypass))return false;
    } else if(found->second.kind!=Kind::Desktop)return false;
    if(found->second.fullscreenBypass==bypass)return true;
    found->second.fullscreenBypass=bypass;
    if(enabled){context=ReadContext();Apply(window);}
    if(bypass) {
        if (const auto [glass, display] = ResolveCompanions(window); glass) {
            (void)display;
            PostMessageW(glass, lume::window_ids::GlassRestackMessage, 0, 0);
        }
    }
    return true;
}
} // namespace lume::platform::windows::window_layer
