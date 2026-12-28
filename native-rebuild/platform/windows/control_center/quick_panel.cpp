// Adapted from Smooth crates/shell/src/surface.rs, overlay.rs, views/quick.rs.
// Copyright 2026 Smooth contributors, GPL-3.0-only. Ported 2026-12-26.
#include "platform/windows/control_center/quick_panel.h"
#include "platform/windows/control_center/tray_attention.h"
#include "platform/windows/control_center/tray_hover_preview.h"
#include "platform/windows/control_center/tray_explorer.h"
#include "platform/windows/control_center/tray_menu_layout.h"
#include "platform/windows/control_center/panel_shortcut_machine.h"
#include "platform/windows/control_center/system_controls.h"
#include "platform/windows/dock/dock_sources.h"
#include "platform/windows/dock/tray_preview.h"
#include "platform/windows/dock/tray_preview_policy.h"
#include "platform/windows/dock/dock_spring.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include "platform/windows/control_center/panel_picker.h"
#include "platform/windows/control_center/start_page.h"
#include "platform/windows/control_center/panel_start_search.h"
#include "platform/windows/control_center/panel_session_menu.h"
#include "platform/windows/organizer/organizer_icon_protocol.h"
#include <dwmapi.h>
#include <windowsx.h>
#include <imm.h>
#include <shellapi.h>
#include "platform/windows/control_center/panel_backend.h"
#include "platform/windows/control_center/panel_actions.h"
#include <algorithm>
#include <cmath>
#include <utility>

namespace lume::platform::windows::control_center {
namespace {
constexpr UINT Frame = WM_APP + 0x71a, Results = WM_APP + 0x71b, TrayChanged = WM_APP + 0x71c;
constexpr UINT DisplayResults = WM_APP + 0x71d;
constexpr auto ClassName = lume::window_ids::QuickPanelClass;
constexpr UINT_PTR RefreshWifi = 0x287, Settle = 0x288, TrayRefresh = 0x289, TrayScroll = 0x28a;
constexpr UINT_PTR TrayMenu = 0x28b, TrayTip = 0x28c;
constexpr UINT_PTR TrayInventory = 0x28d;
constexpr UINT_PTR StartFileSearch = 0x28e, ShellMenuGuard = 0x28f;
constexpr UINT_PTR TrayHoverWatch = 0x290;
constexpr UINT_PTR SliderFeedback = 0x291, TrayClickExpiry = 0x292;
constexpr UINT_PTR TrayLaunchWatch = 0x293;
constexpr UINT_PTR TrayPrograms = 0x294;
constexpr UINT TrayTipDelayMs = 150, TrayTipSwitchMs = 65, TrayNativeDwellMs = 45;
constexpr ULONGLONG TrayCrossingGraceMs = 160;
constexpr ULONGLONG TrayRetiringTtlMs = 5000;
constexpr UINT_PTR TileHover = 0x29e;
enum class MenuStep : unsigned { KeepWaiting, TrackOwner, WaitForExit, Clear, Close, Restore };
extern "C" MenuStep hd_tray_menu_step(HWND input, bool settled);
constexpr float Margin = 8.f;
extern "C" float hd_panel_grow(float start, float span, float target, float space, int side);
using Cmd = Command;
bool SameRect(const RECT& a, const RECT& b) { return EqualRect(&a, &b) != FALSE; }
WidgetRect CapsuleRect(const RECT& a, const RECT& screen, float scale) {
    return {(a.left - screen.left) / scale, (a.top - screen.top) / scale,
            (a.right - a.left) / scale, (a.bottom - a.top) / scale};
}
void OpenPage(const wchar_t* uri) { ShellExecuteW(nullptr, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL); }

// The backing allocation never grows and is scrubbed on cancel, completion
// or destruction. Only the masked length crosses the rendering boundary.
struct WifiSecret {
    std::wstring value;
    WifiSecret() { value.reserve(64); }
    ~WifiSecret() { SecureZeroMemory(value.data(), value.size() * sizeof(wchar_t)); }
    void Erase() {
        if (!value.empty()) { value.back() = 0; value.pop_back(); }
    }
};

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

// Identify a newly shown, nearby popup without reading its text or granting
// its process foreground rights.
struct TrayFlyout {
    std::uint64_t token = 0;
    DWORD pid = 0;
    std::wstring program;
    POINT point{};
    RECT vicinity{};
    unsigned scale = 96;
    HWND popup = nullptr;
    DWORD popupPid = 0;
    bool contextMenu = false;
    ULONGLONG started = 0;
    std::vector<HWND> existing;

    // Activation, foreground hooks and hit testing can each report a different
    // child of the same native surface. Only associate a new nearby popup.
    bool Matches(HWND window) const {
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
    bool Track(HWND window) {
        if (!Matches(window)) return false;
        const auto root = GetAncestor(window, GA_ROOT);
        if (root != popup) {
            popup = root;
            popupPid = 0;
            if (popup) GetWindowThreadProcessId(popup, &popupPid);
        }
        return popup != nullptr;
    }
    void Begin(const TrayItem& item, POINT at, unsigned dpiScale, const std::vector<HWND>& reusable = {}) {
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
    void FindPopup() {
        if (popup && Matches(popup)) return;
        popup = nullptr;
        popupPid = 0;
        EnumWindows([](HWND window, LPARAM context) -> BOOL {
            auto& self = *reinterpret_cast<TrayFlyout*>(context);
            return !self.Track(window);
        }, reinterpret_cast<LPARAM>(this));
    }
};

struct RetiringPreview {
    std::uint64_t token = 0;
    HWND popup = nullptr;
    DWORD popupPid = 0;
    ULONGLONG since = 0;
    std::shared_ptr<const dock_sources::TrayPreviewMatch> exclusion;
    bool hidePosted = false;

    bool Alive(ULONGLONG now) const {
        if (!popup || !popupPid || now - since >= TrayRetiringTtlMs) return false;
        RECT bounds{};
        if (!VisibleWindowBounds(popup, bounds)) return false;
        DWORD process = 0;
        return GetWindowThreadProcessId(popup, &process) && process == popupPid;
    }
    bool Owns(HWND window) const {
        return window && exclusion && (*exclusion)(GetAncestor(window, GA_ROOT));
    }
};

// There is only one active native hover at a time. It publishes its Dock
// exclusion before the first Move and locks to the identified preview HWND.
struct TrayHoverSession : TrayFlyout {
    enum class Phase { Idle, Icon, Crossing, Preview, Closing };
    Phase phase = Phase::Idle;
    std::shared_ptr<const dock_sources::TrayPreviewMatch> exclusion;
    bool lockedToPopup = false;
    tray_preview::Owner owner = tray_preview::Owner::Other;
    LONG hoverOffsetY = 0;
    HWND closingQQCard = nullptr;
    bool hidePosted = false;
    HWND reclaimedCard = nullptr;
    POINT iconCenter{};
    ULONGLONG lastMove = 0, nextProbe = 0, phaseSince = 0;
    std::uint64_t pending = 0;

    bool Active() const { return phase != Phase::Idle && phase != Phase::Closing; }
    bool Closing() const { return phase == Phase::Closing; }
    POINT CallbackPoint(POINT actual) const { return {actual.x, actual.y + hoverOffsetY}; }
    void Enter(Phase next, ULONGLONG now) {
        if (phase == next) return;
        phase = next;
        phaseSince = now;
    }
    void PublishBroadExclusion() {
        lockedToPopup = false;
        // Copy only immutable identity and pre-existing windows. Never touch
        // mutable panel state from the Dock telemetry thread.
        exclusion = dock_sources::ExcludeTrayPreview([before = TrayFlyout(*this)](HWND window) {
            return before.Matches(window);
        });
    }
    void LockExclusionToPopup() {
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
    void Prepare(const TrayItem& item, POINT at, unsigned dpiScale, const std::vector<HWND>& reusable) {
        Begin(item, at, dpiScale, reusable);
        owner = tray_preview::OwnerOf(program);
        lastMove = started;
        nextProbe = 0;
        PublishBroadExclusion();
    }
    bool TrackAndLock(HWND window) {
        const HWND previous = popup;
        if (!Track(window)) return false;
        if (previous != popup) lockedToPopup = false;
        LockExclusionToPopup();
        return true;
    }
    void FindPopupAndLock() {
        // A known preview can lose TOPMOST or move out of the vicinity while
        // fading. Keep its exact identity through Close, even when parked.
        if (lockedToPopup && popup && exclusion && (*exclusion)(popup)) return;
        lockedToPopup = false;
        FindPopup();
        if (popup) LockExclusionToPopup();
    }
    bool Owns(HWND window) const {
        if (!window) return false;
        const HWND root = GetAncestor(window, GA_ROOT);
        if (!root) return false;
        if (exclusion && (*exclusion)(root)) return true;
        return Active() && Matches(root);
    }
    bool CrossingToPreview(POINT cursor, POINT origin, unsigned dpiScale) const {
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
};
}  // namespace

struct QuickPanel::Impl {
    HWND hwnd = nullptr;
    HMONITOR monitor = nullptr;
    PanelView view;
    StartPage start;
    bool pendingStartIcons = false;
    bool suppressPopupChar = false;
    bool shellMenuOpen = false;
    FileSearchCancel fileSearch;
    Target categoryFocus, menuFocus;
    POINT menuScreenPoint{};
    HIMC defaultIme = nullptr;
    bool composing = false;
    wchar_t highSurrogate = 0;
    PanelAnchor anchor;
    Action perform;
    SmoothSurface surface;
    HWND visual = nullptr;
    PanelGeometry geometry{};
    std::shared_ptr<Backend> backend;
    std::shared_ptr<WifiSecret> secret;
    WifiNetwork joining;
    bool changing = false;
    bool openingNote = false;
    bool updatePowerRequested = false;
    unsigned detailRequest = 0;
    // Separate completion port: a slow display never holds up radios or audio,
    // and closing the panel does not discard a committed write or its result.
    std::shared_ptr<Backend> light;
    std::vector<BrightnessDisplay> screens;
    std::vector<DisplayLevel> levels;
    unsigned selectedScreen = 0;
    bool discovering = false;
    bool displayChosen = false;
    PowerOptions cachedPower;
    ULONGLONG powerChecked = 0;
    unsigned powerRequest = 0;
    std::optional<bool> lastAc;
    bool open = false, reduced = false, entering = false, visible = false, queued = false;
    double changedAt = 0, dismissed = -1;
    NativeFlyoutTransition nativeFlyoutTransition{};
    unsigned dpi = 96;
    RECT destination{};
    bool sliding = false;
    bool revealUpcoming = false;
    UINT releaseButton = WM_LBUTTONUP;
    POINT pressedAt{};
    int tileHoverPage = -1;
    unsigned wirelessRequest = 0;
    std::optional<bool> darkOverride;
    Target keyFocus;
    TrayCatalog tray;
    std::function<void(const TrayItem&)> trayAttention;
    std::function<void(const std::vector<std::wstring>&)> trayPrograms;
    bool programsQueued = false;
    TrayNotices trayNotices;
    TrayDrag drag;
    TrayHoverSession flyout;
    std::vector<RetiringPreview> retiring;
    UINT hoverInterval = 0;
    ULONGLONG trayFocusLostAt = 0;
    TrayFlyout menuWindow;
    POINT trayPointer{};
    bool trayPending = false, trackingMenu = false, waitingForExit = false, tipShown = false;
    std::optional<UINT_PTR> deferredResults;
    TrayClickGuard firstClick;
    // The double-click interval protects input delivery. The launched window
    // can keep focus independently while the pointer stays inside the grid.
    struct TrayLaunch {
        DWORD pid = 0;
        std::wstring program;
        ULONGLONG until = 0, left = 0;
        HWND target = nullptr;
        bool watching = false;
        bool Match(HWND next) {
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
    } trayLaunch;
    std::uint32_t dragPlace = 0;
    float scrollStep = 0;
    POINT dragPoint{};
    unsigned ownerDpi() const { return std::max(1u, anchor.dpi); }

    ~Impl() {
        Hide();
        ResetFlyout(true);
        tray.Stop();
        light.reset();
        backend.reset();
        surface.Detach();
        if (visual) DestroyWindow(visual);
        if (hwnd) DestroyWindow(hwnd);
    }
    bool Create() {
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
    void EndInput() {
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
        // Start and the temporary Dock reveal retreat together. The input
        // HWND remains visible until the composited exit animation settles.
        if (anchor.entry == Page::Start && anchor.expanded)
            std::exchange(anchor.expanded, {})(false);
        CancelComposition();
        if (view.page == Page::Start && hwnd) ImmAssociateContext(hwnd, nullptr);
    }
    void Hide() {
        EndInput();
        if (anchor.notifications) anchor.notifications->ShowDetails(false);
        const bool restore = visible;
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
        if (restore && anchor.expanded) anchor.expanded(false);
        nativeFlyoutTransition.Clear();
        start = {};
        trayNotices.clear();
        anchor = {};
        view = {};
        perform = {};
        keyFocus = {};
    }
    void Close(bool deactivated = false) {
        if (!open) return;
        EndInput();
        if (anchor.notifications) anchor.notifications->ShowDetails(false);
        CancelTip();
        EndTrayMenu();
        secret.reset();
        changing = false;
        shellMenuOpen = false;
        fileSearch.Cancel();
        if (deactivated && anchor.entry != Page::Start) dismissed = AnimationSeconds();
        if (reduced) { Hide(); return; }
        sliding = false;
        if (GetCapture() == hwnd) ReleaseCapture();
        KillTimer(hwnd, RefreshWifi);
        KillTimer(hwnd, ShellMenuGuard);
        KillTimer(hwnd, StartFileSearch);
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
        SetTimer(hwnd, Settle, 280, nullptr);
    }
    bool RefreshClock(const DockSnapshot& snapshot, bool initial = false) {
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
    void SetStatus(const DockSnapshot& snapshot) {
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
    bool Layout() {
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(monitor, &info)) return false;
        const RECT screen = info.rcMonitor;
        const LONG roomX = screen.right - screen.left, roomY = screen.bottom - screen.top;
        const float w = view.PanelWidth(), h = view.Height();
        if (visible && geometry.panel.height == h && geometry.panel.width == w &&
            geometry.width == roomX && geometry.height == roomY) return true;
        if (roomX < 180 || roomY < 215 || h <= 0) return false;
        const bool atIcon = view.page == Page::Start;
        const RECT space = atIcon ? StartPage::Available(anchor, screen) : screen;
        dpi = std::min({ownerDpi(), static_cast<unsigned>((space.right - space.left) * 96.f / (w + 2.f * Margin)),
                        static_cast<unsigned>((space.bottom - space.top) * 96.f / (h + 2.f * Margin))});
        if (!dpi) return false;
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
        const RECT next{x, y, x + px(w), y + px(h)};
        geometry = {CapsuleRect(a, screen, scale),
                    {(x - screen.left)/scale, (y - screen.top)/scale, w, h},
                    static_cast<float>(roomX), static_cast<float>(roomY), scale, ax, ay, reduced, anchor.bounce};
        if (!visible && !SetWindowPos(visual, HWND_TOPMOST, screen.left, screen.top, roomX, roomY,
                                      SWP_NOACTIVATE | SWP_NOOWNERZORDER)) return false;
        if (!visible || !SameRect(next, destination)) {
            destination = next;
            auto region = CreateRoundRectRgn(0, 0, px(w)+1, px(h)+1, px(56), px(56));
            if (!region || !SetWindowRgn(hwnd, region, FALSE)) {
                if (region) DeleteObject(region);
                return false;
            }
            if (!SetWindowPos(hwnd, HWND_TOPMOST, x, y, px(w), px(h), SWP_NOACTIVATE | SWP_NOOWNERZORDER)) return false;
        }
        return true;
    }
    void Resize() { Invalidate(); }
    void ResetInteraction() {
        if (GetCapture() == hwnd) ReleaseCapture();
        CancelTip();
        sliding = false;
        keyFocus = view.pressed = view.hovered = {};
        view.spots.clear();
    }
    bool ShowsTray() const {
        return view.page == Page::Background;
    }
    bool TrayNoticesChanged(const DockSnapshot& snapshot) const {
        return !std::equal(trayNotices.begin(), trayNotices.end(), snapshot.trayNotices.begin(),
                           snapshot.trayNotices.end(), [](const auto& a, const auto& b) { return a.id == b.id; });
    }
    void EnterTray() {
        KillTimer(hwnd, TrayInventory);
        if (!ShowsTray()) {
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
    void RefreshTray() {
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
        view.devices.tray = std::move(items);
        Invalidate();
    }
    void RefreshHoveredTip() {
        if (tipShown && view.hovered.command == Cmd::Tray && !trackingMenu)
            SetTimer(hwnd, TrayTip, TrayTipSwitchMs, nullptr);
    }
    using HoverPhase = TrayHoverSession::Phase;
    void PruneRetiring(ULONGLONG now) {
        retiring.erase(std::remove_if(retiring.begin(), retiring.end(),
            [now](const RetiringPreview& entry) { return !entry.Alive(now); }), retiring.end());
    }
    bool IsRetiringWindow(HWND window) const {
        if (!window) return false;
        const HWND root = GetAncestor(window, GA_ROOT);
        return std::any_of(retiring.begin(), retiring.end(),
            [root](const RetiringPreview& entry) { return entry.Owns(root); });
    }
    std::uint64_t DepartingRegistration(HWND window) const {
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
    bool DepartingPreview(HWND window) const { return DepartingRegistration(window) != 0; }
    bool DepartingRim(HWND window, POINT cursor) const {
        return DepartingPreview(window) &&
            !IsPointOnPopupSurface(GetAncestor(window, GA_ROOT), window, cursor, dpi, true, true);
    }
    void RetireCurrentFlyout(ULONGLONG now) {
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
    bool WatchEvery(UINT ms) {
        if (!hwnd) return false;
        if (hoverInterval == ms) return true;
        if (!SetTimer(hwnd, TrayHoverWatch, ms, nullptr)) return false;
        hoverInterval = ms;
        return true;
    }
    void UpdateHoverTimer() {
        if (flyout.Active() || flyout.Closing()) return;
        if (trayFocusLostAt && open && WatchEvery(32)) return;
        if (!retiring.empty() && WatchEvery(250)) return;
        if (hoverInterval && hwnd) KillTimer(hwnd, TrayHoverWatch);
        hoverInterval = 0;
    }
    void ResetFlyout(bool clearRetiring = false) {
        flyout = {};
        if (clearRetiring) {
            retiring.clear();
            trayFocusLostAt = 0;
        }
        UpdateHoverTimer();
    }
    void StopFlyout(bool observeExit = false) {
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
    // Wait briefly for an asynchronous Close so A and B do not overlap, but
    // never block forever on a slow or close-ignoring application.
    bool AwaitExit(bool returning = false) {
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
    void RetireQQCard(const TrayItem& next, POINT cursor, ULONGLONG now) {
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
    void CancelTip(bool moving = false) {
        if (hwnd) KillTimer(hwnd, TrayTip);
        flyout.pending = 0;
        if (tipShown && hwnd && open && visible) SetTimer(hwnd, Settle, reduced ? 1 : 160, nullptr);
        tipShown = false;
        if (!moving) StopFlyout(!open);
        else if (flyout.Active() && !WatchEvery(16)) StopFlyout();
    }
    const TrayItem* HoveredIcon() const {
        if (!open || !visible || !ShowsTray() || drag.Started() || trackingMenu || GetCapture() == hwnd ||
            view.hovered.command != Cmd::Tray || view.hovered.index >= view.devices.tray.size()) return nullptr;
        return &view.devices.tray[view.hovered.index];
    }
    void TextTip() {
        if (surface.ShowTip(view, view.hovered)) {
            tipShown = true;
            SetTimer(hwnd, Settle, reduced ? 1 : 260, nullptr);
        }
    }
    HWND SamplePointer(POINT& cursor) const {
        if (anchor.trayPointerWindow) {
            cursor = trayPointer;
            return anchor.trayPointerWindow(cursor);
        }
        if (!GetCursorPos(&cursor)) return nullptr;
        return WindowFromPoint(cursor);
    }
    void ShowTrayTip() {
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
        if (!tipShown) TextTip();
    }
    bool HandoffToFlyout(HWND next) {
        if (!open || !ShowsTray() || trackingMenu || GetCapture() == hwnd) return false;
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
    void WatchFlyout() {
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
    void EndTrayMenu() {
        if (trackingMenu) {
            KillTimer(hwnd, TrayMenu);
            tray.ClearAnchor();
            menuWindow = {};
        }
        trackingMenu = waitingForExit = false;
    }
    void CheckTrayMenu(bool settled) {
        if (!trackingMenu || !open) return;
        const auto elapsed = GetTickCount64() - menuWindow.started;
        if (menuWindow.popup) {
            if (menuWindow.Matches(menuWindow.popup)) return;
            menuWindow.popup = nullptr;
        }
        // A context menu can be late, non-activating, or hosted by a different
        // process. Do not let an intermediate WM_ACTIVATE consume the handoff.
        if (elapsed < 950) {
            if (!settled) return;
            menuWindow.FindPopup();
            if (menuWindow.popup) {
                SetTimer(hwnd, TrayMenu, 160, nullptr);
            } else SetTimer(hwnd, TrayMenu, elapsed < 180 ? 48 : 150, nullptr);
            return;
        }
        const HWND foreground = GetForegroundWindow();
        if (!foreground && elapsed < 1250) return;
        if (menuWindow.token & explorer_tray::TokenFlag) {
            // UIA's ShowContextMenu never started a Rust callback session.
            // In particular, do not consume a previous icon's focus state.
            EndTrayMenu();
            return;
        }
        const auto step = hd_tray_menu_step(hwnd, settled);
        if (step == MenuStep::KeepWaiting) return;
        if (step == MenuStep::TrackOwner) {
            KillTimer(hwnd, TrayMenu);
            waitingForExit = false;
        } else if (step == MenuStep::WaitForExit) {
            if (!waitingForExit) SetTimer(hwnd, TrayMenu, 120, nullptr);
            waitingForExit = true;
        } else {
            EndTrayMenu();
            if (step == MenuStep::Close) Close(true);
            if (step == MenuStep::Restore) SetForegroundWindow(hwnd);
        }
    }
    void SetTrayAnchor(const TrayItem& item, Target target, POINT* menuPoint = nullptr,
                       TrayHoverSession* hover = nullptr) {
        const auto* spot = view.Find(target);
        if (!spot) { tray.ClearAnchor(); return; }
        // Scroll clipping affects the hit area, but the full square tray
        // cell remains the owner's anchor even at the edge of the viewport.
        auto cell = *spot;
        auto& r = cell.bounds;
        if (r.height < r.width) {
            if (r.y <= view.body.y + .01f) r.y -= r.width - r.height;
            r.height = r.width;
        }
        RECT bounds = cell.ScreenRect(destination, dpi);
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
    void EndTrayLaunch() {
        if (trayLaunch.watching) KillTimer(hwnd, TrayLaunchWatch);
        trayLaunch = {};
    }
    bool HandoffToLaunch(HWND next) {
        if (!open || !ShowsTray() || !trayLaunch.until || trackingMenu || GetCapture() == hwnd ||
            (!trayLaunch.watching && GetTickCount64() > trayLaunch.until)) return false;
        if (next && IsWindowVisible(next) && !trayLaunch.Match(GetAncestor(next, GA_ROOT))) return false;
        if (!trayLaunch.watching) trayLaunch.watching = SetTimer(hwnd, TrayLaunchWatch, 125, nullptr) != 0;
        if (trayLaunch.watching) firstClick.lostFocus = false;
        return trayLaunch.watching;
    }
    void WatchTrayLaunch() {
        if (!trayLaunch.watching || !open || GetCapture() == hwnd) return;
        HWND active = GetForegroundWindow();
        if (!active) active = GetActiveWindow();
        if (active == hwnd) {
            // WM_CANCELMODE can precede the actual activation by several frames.
            if (trayLaunch.target || GetTickCount64() >= trayLaunch.until) EndTrayLaunch();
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
    void EndClick(bool replacing = false) {
        if (!firstClick.token) return;
        KillTimer(hwnd, TrayClickExpiry);
        firstClick = {};
        if (!replacing && !flyout.token && !trackingMenu) tray.ClearAnchor();
    }
    void ExpireClick() {
        const bool lost = firstClick.lostFocus;
        EndClick();
        if (lost && open && ShowsTray() && !trackingMenu && !flyout.popup &&
            GetCapture() != hwnd && GetForegroundWindow() != hwnd) Close(true);
    }
    void ClickTray(std::size_t index, TrayClick click, POINT point) {
        if (index >= view.devices.tray.size()) return;
        CancelTip();
        const auto& item = view.devices.tray[index];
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
        if ((click == TrayClick::Left || click == TrayClick::Double) && (item.pid || !item.program.empty())) {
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
        const auto dismiss = anchor.dismissTrayNotice;
        if (tray.Invoke(item, click, point)) {
            if (alert && dismiss && (click == TrayClick::Left || click == TrayClick::Double)) dismiss(alert);
            if (lost && click == TrayClick::Double && open) {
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
    void DragTray(Target hit, POINT point, float x, float y) {
        dragPoint = point;
        if (!drag.Started()) {
            if (std::abs(point.x - pressedAt.x) < GetSystemMetricsForDpi(SM_CXDRAG, dpi) &&
                std::abs(point.y - pressedAt.y) < GetSystemMetricsForDpi(SM_CYDRAG, dpi)) return;
            EndClick();
            CancelTip();
            dragPlace = view.Place(view.pressed);
            drag.Begin(view.devices.tray, view.pressed.index);
            surface.Input(Feedback::Release);
            if (dragPlace) surface.Input(Feedback::TrayDrag, dragPlace, x, y);
        } else if (dragPlace) {
            surface.Input(Feedback::TrayDrag, dragPlace, x, y);
        }
        if (hit.command == Cmd::Tray && drag.Preview(view.devices.tray, hit.index)) Invalidate();
        const auto& body = view.body;
        float step = 0;
        if (ShowsTray() && view.scrollLimit > 0) {
            if (y <= body.y + 18) step = -14;
            else if (y >= body.y + body.height - 18) step = 14;
        }
        if (step == scrollStep) return;
        scrollStep = step;
        if (step) SetTimer(hwnd, TrayScroll, 32, nullptr);
        else KillTimer(hwnd, TrayScroll);
    }
    void DropTray(Target hit, float x, float y) {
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
        dragPlace = 0;
        surface.Input(Feedback::TrayDrag, 0, x, y);
        Invalidate();
    }
    void ReadSound() {
        backend->Queue(hwnd, {}, [this, mixer = view.mixer || view.page == Page::Sound] {
            Devices state;
            ReadAudioDevices(state, mixer);
            return [this, data = std::move(state), mixer]() mutable {
                if (!open) return;
                if (view.page == Page::Sound || (mixer && view.mixer)) ResetInteraction();
                view.devices.output = std::move(data.output);
                view.devices.outputs = std::move(data.outputs);
                if (mixer) view.devices.mixer = std::move(data.mixer);
                if (view.page == Page::Sound) Resize();
                else Invalidate();
            };
        });
    }
    void ReadPower() {
        const auto request = ++powerRequest;
        backend->Queue(hwnd, {}, [this, request] {
            auto power = ReadPowerOptions();
            return [this, request, data = std::move(power)]() mutable {
                if (!open || request != powerRequest) return;
                cachedPower = data;
                powerChecked = data.mode || !data.plans.empty() ? GetTickCount64() : 0;
                if (view.page == Page::Power) ResetInteraction();
                view.devices.power = std::move(data);
                if (view.page == Page::Power) Resize();
                else Invalidate();
            };
        });
    }
    void ReadWireless() {
        const auto page = view.page;
        if (page != Page::Bluetooth && page != Page::Wifi) return;
        if (view.reading || secret) return;
        const auto id = ++wirelessRequest;
        view.reading = true;
        view.message = page == Page::Wifi ? L"正在刷新网络…" : L"正在查找附近设备…";
        Invalidate();
        backend->Async(hwnd, [this, page, id] {
            Devices state;
            ReadRadios(state);
            if (page == Page::Wifi && state.wifi.value_or(false)) state.wireless = ReadWifiNetworks();
            if (page == Page::Bluetooth && state.bluetooth.value_or(false)) state.paired = ReadPairedDevices();
            return [this, page, id, data = std::move(state)]() mutable {
                if (!open || view.page != page || id != wirelessRequest) return;
                ResetInteraction();
                view.reading = false;
                view.message.clear();
                if (page == Page::Wifi) {
                    view.devices.wifi = data.wifi;
                    view.devices.wireless = std::move(data.wireless);
                } else {
                    view.devices.bluetooth = data.bluetooth;
                    view.devices.paired = std::move(data.paired);
                }
                Invalidate();
            };
        });
    }
    void LoadControls() {
        const auto page = view.page;
        const auto visibleTiles = view.CurrentTiles();
        if (page != Page::Main && page != Page::Sound && page != Page::Access &&
            page != Page::Project && page != Page::Vpn) return;
        const auto id = ++detailRequest;
        backend->Async(hwnd, [this, page, visibleTiles, id] {
            auto options = ReadOptions(page);
            const auto toggles = page == Page::Main || page == Page::Sound ? ReadSwitches(visibleTiles) : ToggleValues{};
            return [this, id, toggles, options = std::move(options)]() mutable {
                if (!open || detailRequest != id) return;
                view.options = std::move(options);
                view.toggles = toggles;
                Invalidate();
            };
        });
    }
    void InvokeControl(Target target) {
        if (changing) return;
        const auto page = view.page;
        DetailOption row;
        if (target.command == Cmd::Option) {
            if (target.index >= view.options.size()) return;
            row = view.options[target.index];
        }
        changing = true;
        const auto id = ++detailRequest;
        view.message = L"正在处理…";
        backend->Async(hwnd, [this, page, target, row, id] {
            const bool ok = target.command == Cmd::Option ? ActivateOption(page, target.index, row)
                                                          : ActivateShortcut(target.command);
            return [this, ok, target, id] {
                if (!open || id != detailRequest) return;
                changing = false;
                view.message = ok ? L"" : L"此设备或系统不支持该操作";
                if (!ok && view.page == Page::Vpn) view.message = L"无法连接，请检查 VPN 凭据或网络";
                if (ok && target.command == Cmd::Airplane) RefreshRadios();
                LoadControls();
                Invalidate();
            };
        });
        Invalidate();
    }
    void StopTileHover() {
        KillTimer(hwnd, TileHover);
        tileHoverPage = -1;
    }
    void DragQuickTile(Target hit, POINT point, bool wheel = false) {
        if (!view.MovingTile()) {
            if (!wheel && std::abs(point.x - pressedAt.x) < GetSystemMetricsForDpi(SM_CXDRAG, dpi) &&
                std::abs(point.y - pressedAt.y) < GetSystemMetricsForDpi(SM_CYDRAG, dpi)) return;
            view.tileFrom = view.TileSlot(view.pressed);
            if (!view.MovingTile()) return;
            view.tileWheel = 0;
            view.hovered = {};
            surface.Input(Feedback::Release);
            surface.Input(Feedback::Hover);
            Invalidate();
        }
        const auto slot = view.TileSlot(hit);
        if (view.tileTo != slot) {
            view.tileTo = slot;
            Invalidate();
        }
        const int next = hit.command == Cmd::TilePage && hit.index != view.tilePage ? static_cast<int>(hit.index) : -1;
        if (tileHoverPage == next) return;
        StopTileHover();
        tileHoverPage = next;
        if (next >= 0) SetTimer(hwnd, TileHover, 360, nullptr);
    }
    void CommitTile(unsigned slot) {
        StopTileHover();
        const unsigned original = view.tileFrom / PanelView::TilesPerPage;
        const bool saved = view.DropTile(slot, [this](const auto& ids) {
            if (!anchor.saveQuickTiles || !anchor.saveQuickTiles(ids)) return false;
            anchor.quickTileOrder = ids;
            return true;
        });
        if (!saved || slot == PanelView::NoTile) view.tilePage = original;
        else view.tilePage = slot / PanelView::TilesPerPage;
        if (!saved) view.message = L"无法保存快捷按钮顺序";
        else if (!changing && slot != PanelView::NoTile) view.message.clear();
        view.tileWheel = 0;
        ResetInteraction();
        if (!Paint(true)) { Hide(); return; }
        // Same-page swaps and cancellations keep the same set of live switches.
        if (!changing && view.tilePage != original) LoadControls();
    }
    void TurnTiles(int direction) {
        if ((GetCapture() == hwnd && !view.MovingTile()) || !view.ChangeTiles(direction)) return;
        if (view.MovingTile()) {
            StopTileHover();
            view.tileTo = PanelView::NoTile;
            // Keep capture. Publish the destination hit map before the next button-up.
            // Provider results are deferred during capture, so read the final page at drop.
            if (!Paint(true)) { Hide(); return; }
            POINT cursor{};
            if (GetCursorPos(&cursor)) {
                auto [x, y] = Local(cursor);
                view.tileTo = view.TileSlot(surface.Hit(x, y));
                Invalidate();
            }
            return;
        }
        ResetInteraction();
        view.message.clear();
        changing = false;
        LoadControls();
        Invalidate();
    }
    void Navigate(Page page) {
        updatePowerRequested = false;
        KillTimer(hwnd, RefreshWifi);
        ++wirelessRequest;
        ++detailRequest;
        secret.reset();
        view.passwordLength.reset();
        view.options.clear();
        changing = false;
        ResetInteraction();
        view.message.clear();
        view.reading = false;
        view.page = page;
        view.menu = {};
        view.sliderWheel = {};
        view.adjusting = Cmd::Empty;
        if (page == Page::Main) {
            view.RestoreTiles(anchor.quickTileOrder);
            ReadBrightness();
        }
        view.category.clear();
        EnterTray();
        view.scroll = 0;
        entering = !reduced;
        changedAt = AnimationSeconds();
        Resize();
        if (page == Page::Wifi || page == Page::Bluetooth) ReadWireless();
        else if (page == Page::Sound) ReadSound();
        else if (page == Page::Power) ReadPower();
        LoadControls();
    }
    void PreferDisplay() {
        if (displayChosen || screens.empty() || screens.front().internal) return;
        for (unsigned i = 0; i < screens.size(); ++i) {
            if (screens[i].monitor == monitor) { selectedScreen = i; return; }
        }
    }
    void ShowDisplay() {
        view.displayIndex = selectedScreen;
        if (view.displayNames.size() != screens.size()) {
            view.displayNames.clear();
            for (const auto& display : screens) view.displayNames.push_back(display.name);
        }
        const auto* level = selectedScreen < levels.size() ? &levels[selectedScreen] : nullptr;
        view.devices.brightness = level ? level->value : std::nullopt;
        view.readingBrightness = level ? level->busy : discovering;
    }
    void TransferLevel(unsigned index) {
        auto& level = levels[index];
        if (level.busy) return;
        const auto target = level.Begin();
        light->Async(hwnd, [this, index, screen = screens[index].monitor, target] {
            const auto result = ScreenBrightness(screen, target);
            return [this, index, result, target] {
                auto& completed = levels[index];
                completed.Finish(result, GetTickCount64());
                if (completed.pending) TransferLevel(index);
                if (open && view.page == Page::Main && selectedScreen == index) {
                    if (target && !result) view.message = L"显示器未接受亮度调节";
                    ShowDisplay();
                    Invalidate();
                }
            };
        });
    }
    void ReadBrightness(bool force = false) {
        if (!screens.empty()) {
            if (force || levels[selectedScreen].Due(GetTickCount64())) TransferLevel(selectedScreen);
        } else if (!discovering) {
            discovering = true;
            light->Async(hwnd, [this, preferred = monitor] {
                auto data = BrightnessDisplays(preferred);
                return [this, data = std::move(data)]() mutable {
                    discovering = false;
                    screens = std::move(data);
                    levels.resize(screens.size());
                    PreferDisplay();
                    if (open && view.page == Page::Main) {
                        if (!screens.empty()) TransferLevel(selectedScreen);
                        ShowDisplay();
                        Invalidate();
                    }
                };
            });
        }
        ShowDisplay();
    }
    void ResetDisplays() {
        if (light) light->Begin(); // Reject results for reused HMONITOR handles.
        screens.clear();
        levels.clear();
        selectedScreen = 0;
        displayChosen = false;
        discovering = false;
        view.displayNames.clear();
    }
    void Fetch() {
        ReadBrightness();
        if (!powerChecked || GetTickCount64() - powerChecked >= 15000) ReadPower();
        ReadSound();
        RefreshRadios();
        LoadControls();
    }
    void RefreshRadios() {
        backend->Queue(hwnd, {}, [this] {
            Devices state;
            ReadRadios(state);
            return [this, data = std::move(state)] {
                if (!open || view.page != Page::Main) return;
                view.devices.wifi = data.wifi;
                view.devices.bluetooth = data.bluetooth;
                Invalidate();
            };
        });
    }
    void ChangePower(Target target) {
        const bool plan = target.command == Cmd::Plan;
        if (plan ? target.index >= view.devices.power.plans.size() : target.index >= 3) return;
        const auto id = plan ? view.devices.power.plans[target.index].id : GUID{};
        powerChecked = 0;
        ++powerRequest;
        backend->Queue(hwnd, target, [this, plan, id, index = target.index] {
            const bool ok = plan ? ApplyPowerPlan(id) : ApplyPowerMode(static_cast<PowerMode>(index));
            return [this, ok] {
                if (!open) return;
                if (view.page == Page::Power) view.message = ok ? L"" : L"无法切换，请检查电源设置";
                ReadPower();
            };
        });
    }
    void CancelJoin() {
        secret.reset();
        joining = {};
        view.passwordLength.reset();
        view.message.clear();
        ResetInteraction();
        Invalidate();
    }
    void PasswordChar(wchar_t ch) {
        if (!open || !secret) return;
        if (ch == L'\b') secret->Erase();
        else if (ch >= L' ' && (ch < 127 || ch >= 160) && !(ch >= 0xd800 && ch <= 0xdfff) && secret->value.size() < 64) secret->value.push_back(ch);
        else return;
        view.passwordLength = static_cast<unsigned>(secret->value.size());
        Invalidate();
    }
    void Join(WifiNetwork network) {
        if (view.reading) return;
        auto key = std::move(secret);
        CancelJoin();
        view.message = network.connected ? L"正在断开…" : L"正在连接…";
        view.reading = true;
        const auto id = ++wirelessRequest;
        backend->Async(hwnd, [this, network = std::move(network), id, key = std::move(key)] {
            const bool accepted = network.known || network.connected ? SelectWifi(network)
                : ConnectWifi(network, key ? key->value : EmptyKey());
            return [this, accepted, id] {
                if (!open || id != wirelessRequest || view.page != Page::Wifi) return;
                view.reading = false;
                view.message = accepted ? L"正在更新网络状态…" : L"无法连接，请检查密码或网络权限";
                if (accepted) SetTimer(hwnd, RefreshWifi, 1400, nullptr);
                Invalidate();
            };
        });
        Invalidate();
    }
    static const std::wstring& EmptyKey() {
        static const std::wstring empty;
        return empty;
    }
    void ChooseNetwork(Target target) {
        if (view.reading || secret || target.index >= view.devices.wireless.networks.size()) return;
        KillTimer(hwnd, RefreshWifi);
        const auto& network = view.devices.wireless.networks[target.index];
        if (WifiNeedsPassword(network)) {
            joining = network;
            secret = std::make_shared<WifiSecret>();
            view.passwordLength = 0;
            view.message = network.ssid;
            ResetInteraction();
        } else if (network.secure && !network.known && !network.connected) {
            view.message = L"此网络需要其他身份验证方式";
        } else Join(network);
    }
    void PairDevice(Target target) {
        if (view.reading || target.index >= view.devices.paired.size()) return;
        const auto& device = view.devices.paired[target.index];
        if (device.paired) return;
        const auto id = ++wirelessRequest;
        view.reading = true;
        view.message = L"等待设备确认配对…";
        backend->Async(hwnd, [this, device, id] {
            const bool ok = PairBluetooth(device);
            return [this, ok, id] {
                if (!open || id != wirelessRequest || view.page != Page::Bluetooth) return;
                view.reading = false;
                if (ok) ReadWireless();
                else view.message = L"未完成配对，请确认设备处于配对模式";
                Invalidate();
            };
        });
    }
    void SelectOutput(Target target) {
        if (target.index >= view.devices.outputs.size()) return;
        const auto& output = view.devices.outputs[target.index];
        if (output.active) return;
        backend->Queue(hwnd, target, [this, id = output.id] {
            const bool ok = SelectAudioOutput(id);
            return [this, ok] {
                if (!open) return;
                if (view.page == Page::Sound) view.message = ok ? L"" : L"请在声音设置中切换设备";
                ReadSound();
            };
        });
    }
    void MuteChannel(Target target) {
        if (target.index >= view.devices.mixer.size()) return;
        auto& app = view.devices.mixer[target.index];
        app.muted = !app.muted;
        backend->Queue(hwnd, target, [this, id = app.id, mute = app.muted] {
            const bool ok = SetChannelMute(id, mute);
            return [this, ok] { if (!ok && open) ReadSound(); };
        });
    }
    void ProjectStart() {
        ResetInteraction();
        if (!view.HasPopup() && view.scroll > 0) surface.Scroll(view, -view.scrollLimit);
        if (start.filesQuery != view.search) {
            fileSearch.Cancel();
            fileSearch = FileSearchCancel{};
            start.files.clear();
            start.filesQuery = view.search;
            KillTimer(hwnd, StartFileSearch);
            view.fileReads = !view.search.empty() && SetTimer(hwnd, StartFileSearch, 140, nullptr) ? 2u : 0u;
        }
        start.Project(anchor, view);
        Invalidate();
    }
    void SearchFiles() {
        KillTimer(hwnd, StartFileSearch);
        if (!open || view.page != Page::Start || view.search.empty() || !view.fileReads) return;
        const auto stop = fileSearch;
        for (const auto source : {FileSource::Folders, FileSource::Index}) {
            backend->Async(hwnd, [this, source, stop, query = view.search] {
                std::vector<StartFileResult> results;
                try { results = SearchStartFiles(query, source, stop); } catch (...) {}
                return [this, stop, data = std::move(results)]() mutable {
                    if (stop.Cancelled() || !open || view.page != Page::Start || !view.fileReads) return;
                    --view.fileReads;
                    if (!data.empty()) {
                        MergeStartFiles(start.files, std::move(data));
                        ResetInteraction();
                        start.Project(anchor, view);
                    }
                    Invalidate();
                };
            });
        }
    }
    void ResumeResults() {
        if (!deferredResults || GetCapture() == hwnd || (view.page == Page::Start && view.menu.Open())) return;
        if (open) PostMessageW(hwnd, Results, *deferredResults, 0);
        deferredResults.reset();
    }
    void RefreshPopup(Target focus = {}) {
        ResumeResults();
        if (view.HasPopup()) CancelComposition();
        ResetInteraction();
        if (view.page == Page::Start) ImmAssociateContext(hwnd, view.HasPopup() ? nullptr : defaultIme);
        // Commit the new top layer and its hit map before another pointer or key can arrive.
        if (!Paint(true)) { Hide(); return; }
        if (focus.command != Cmd::Empty && view.Find(focus)) FocusTarget(focus);
    }
    void DismissPopup(bool keyboard) {
        Target parent;
        if (view.menu.Open()) {
            parent = menuFocus;
            view.menu = {};
        } else if (!view.category.empty()) {
            if (keyboard && categoryFocus.command != Cmd::Empty) {
                // A pin edit may have moved the header. Restore the actual opener
                // (title or preview), without scrolling for a pointer-opened popup.
                for (std::size_t i = 1; i < view.start.size(); ++i) {
                    if (view.start[i].header && view.start[i].name == view.category) {
                        parent = {categoryFocus.command, static_cast<unsigned>(i)};
                        break;
                    }
                }
            }
            view.category.clear();
        } else return;
        RefreshPopup(keyboard ? parent : Target{});
    }
    void OpenMenu(Target owner, std::optional<POINT> point = {}) {
        const auto* spot = view.Find(owner);
        if (!spot || view.menu.Open() || changing) return;
        const auto& b = spot->bounds;
        float x = b.x + b.width * .5f, y = b.y;
        if (owner.command == Cmd::SessionMenu) {
            if (!view.category.empty()) return;
            view.menu.owner = owner;
        } else {
            if (!start.OpenAppMenu(view, owner.index, &anchor)) return;
            if (point) {
                const auto pos = Local(*point);
                x = pos.first;
                y = pos.second;
                menuScreenPoint = *point;
            } else {
                y += b.height * .5f;
                menuScreenPoint = {destination.left + std::lround(x * dpi / 96.f),
                                   destination.top + std::lround(y * dpi / 96.f)};
            }
        }
        view.menu.x = static_cast<unsigned>(std::lround(std::max(x, 0.f)));
        view.menu.y = static_cast<unsigned>(std::lround(std::max(y, 0.f)));
        menuFocus = point ? Target{} : owner;
        RefreshPopup();
    }
    void ChooseMenu(Target choice) {
        if (!view.Find(choice) || changing) return;
        if (view.menu.owner.command == Cmd::SessionMenu) {
            switch (choice.command) {
            case Cmd::UpdateRestart: case Cmd::UpdateShutDown:
                if (!view.updatePending) return;
                // Revalidate on the MTA. Closing the panel invalidates this
                // generation, so a late completion cannot power off the PC.
                DismissPopup(false);
                if (!open) return;
                updatePowerRequested = true;
                backend->Async(hwnd, [this, command = choice.command] {
                    const bool pending = WindowsUpdatePending();
                    return [this, command, pending] {
                        if (!open || !std::exchange(updatePowerRequested, false)) return;
                        Hide();
                        ExecuteSessionCommand(hwnd, command, pending);
                    };
                });
                return;
            case Cmd::SessionLock: case Cmd::SessionSleep: case Cmd::SessionSignOut:
            case Cmd::SessionRestart: case Cmd::SessionShutDown:
                Hide();
                ExecuteSessionCommand(hwnd, choice.command);
                return;
            default: return;
            }
        }
        if (!start.MatchesAppMenu(view, choice.index)) { DismissPopup(false); return; }
        if (choice.command == Cmd::MenuLaunch) {
            DismissPopup(false);
            LaunchApp(choice.index, false);
        } else if (choice.command == Cmd::MenuRunAsAdmin) {
            DismissPopup(false);
            LaunchApp(choice.index, true);
        } else if (choice.command == Cmd::MenuPin) {
            const bool pinned = view.menu.pinned;
            view.menu = {};
            const bool saved = start.TogglePin(anchor, view, choice.index);
            view.message = saved ? (pinned ? L"已在 HaloDesk 中取消固定" : L"已固定到 HaloDesk 开始菜单")
                                 : L"未能保存固定项";
            if (saved) start.Project(anchor, view);
            RefreshPopup();
        } else if (choice.command == Cmd::MenuDockPin) {
            const auto* app = start.Resolve(view, choice.index);
            const bool dockPinned = (view.start[choice.index].menuFlags & AppMenuFlags::DockPinned) != 0;
            view.menu = {};
            const auto target = app ? app->DockTarget() : std::wstring{};
            const auto save = anchor.setDockPin;
            const bool saved = !target.empty() && save && save(target, !dockPinned);
            if (!open || view.page != Page::Start) return;
            view.message = saved ? (dockPinned ? L"已从 Dock 取消固定" : L"已固定到 Dock")
                                 : L"未能更新 Dock 固定项";
            if (saved) start.Project(anchor, view);
            RefreshPopup();
        } else if (choice.command == Cmd::MenuOpenLocation) {
            if (const auto* file = start.ResolveFile(view, choice.index)) {
                const auto path = file->path;
                DismissPopup(false);
                changing = true;
                backend->Async(hwnd, [this, path] {
                    bool ok = false;
                    try { ok = OpenStartFileLocation(path); } catch (...) {}
                    return [this, ok] {
                        changing = false;
                        if (ok) Close();
                        else { view.message = L"无法打开文件位置"; Invalidate(); }
                    };
                });
                return;
            }
            const auto* app = start.Resolve(view, choice.index);
            if (!app) { DismissPopup(false); return; }
            const auto id = app->id;
            DismissPopup(false);
            changing = true;
            backend->Async(hwnd, [this, id] {
                bool ok = false;
                try { ok = OpenStartAppLocation(id); } catch (...) {}
                return [this, ok] {
                    changing = false;
                    if (ok) Close();
                    else { view.message = L"无法打开文件位置"; Invalidate(); }
                };
            });
        } else if (choice.command == Cmd::MenuUninstall) {
            const auto* app = start.Resolve(view, choice.index);
            if (!app) { DismissPopup(false); return; }
            const auto id = app->id;
            DismissPopup(false);
            changing = true;
            backend->Async(hwnd, [this, id] {
                bool ok = false;
                try { ok = UninstallStartApp(id); } catch (...) {}
                return [this, ok] {
                    changing = false;
                    if (ok) Close();
                    else { view.message = L"无法打开卸载程序"; Invalidate(); }
                };
            });
        } else if (choice.command == Cmd::MenuMoreOptions) {
            const auto* app = start.Resolve(view, choice.index);
            const auto* file = app ? nullptr : start.ResolveFile(view, choice.index);
            const auto shellPath = app ? app->shellPath : (file ? file->path : std::wstring{});
            const auto point = menuScreenPoint;
            auto showShell = anchor.showShellMenu;
            view.menu = {};
            RefreshPopup();
            if (!open) return;
            if (showShell && !shellPath.empty()) {
                shellMenuOpen = true;
                SetTimer(hwnd, ShellMenuGuard, 500, nullptr);
                if (!showShell(hwnd, point, shellPath)) {
                    shellMenuOpen = false;
                    KillTimer(hwnd, ShellMenuGuard);
                }
            }
        }
    }
    void LoadStart() {
        backend->Async(hwnd, [this] {
            StartCatalog catalog;
            try { catalog = ReadStartApps(); } catch (...) {}
            return [this, data = std::move(catalog)]() mutable {
                if (!open || view.page != Page::Start) return;
                start.catalog = std::move(data);
                view.message = start.catalog.apps.empty() ? L"暂时无法读取应用列表" : L"";
                ProjectStart();
            };
        });
    }
    void LoadIcons() {
        if (!open || view.page != Page::Start) return;
        if (!start.fetching) {
            auto request = start.MissingIcons(view);
            if (!request.empty()) {
                backend->Async(hwnd, [this, batch = std::move(request)] {
                    StartPage::Icons icons;
                    for (const auto& item : batch) {
                        try { icons.emplace_back(item.first, ReadStartIcon(item.second)); } catch (...) {}
                    }
                    return [this, data = std::move(icons)]() mutable {
                        if (!open || view.page != Page::Start) return;
                        start.Supply(view, std::move(data));
                        // The hit map did not change. Keep filling it in the background,
                        // but never re-rasterize the entire opening grid for every batch.
                        if (entering && AnimationSeconds() - changedAt < .145) {
                            pendingStartIcons = true;
                            LoadIcons();
                        } else Invalidate();
                    };
                });
            }
        }
        if (!start.fetchingFiles) {
            auto fileRequest = start.MissingFileIcons(view);
            if (!fileRequest.empty()) {
                backend->Async(hwnd, [this, batch = std::move(fileRequest)] {
                    StartPage::FileIcons icons;
                    for (const auto& path : batch) {
                        try { icons.emplace_back(path, ReadStartFileIcon(path)); } catch (...) {}
                    }
                    return [this, data = std::move(icons)]() mutable {
                        if (!open || view.page != Page::Start) return;
                        start.SupplyFileIcons(view, std::move(data));
                        if (entering && AnimationSeconds() - changedAt < .145) {
                            pendingStartIcons = true;
                            LoadIcons();
                        } else Invalidate();
                    };
                });
            }
        }
    }
    void LaunchApp(std::size_t slot, bool elevated = false) {
        if (!open || view.page != Page::Start || changing) return;
        if (const auto* file = start.ResolveFile(view, slot)) {
            changing = true;
            backend->Async(hwnd, [this, path = file->path] {
                bool ok = false;
                try { ok = OpenStartFile(path); } catch (...) {}
                return [this, ok] {
                    changing = false;
                    if (ok) Close();
                    else { view.message = L"无法打开文件"; Invalidate(); }
                };
            });
            return;
        }
        const auto* app = start.Resolve(view, slot);
        if (!app) return;
        changing = true;
        backend->Async(hwnd, [this, id = app->id, elevated] {
            bool ok = false;
            try { ok = LaunchStartApp(id, elevated); } catch (...) {}
            return [this, ok] {
                changing = false;
                if (ok) Close();
                else { view.message = L"无法打开应用，请重新打开开始菜单"; Invalidate(); }
            };
        });
    }
    bool SearchActive() const { return open && view.page == Page::Start && !view.HasPopup(); }
    void PasteSearch() {
        if (!SearchActive() || composing || !OpenClipboard(hwnd)) return;
        std::wstring text;
        if (const auto data = GetClipboardData(CF_UNICODETEXT)) {
            const auto size = std::min<std::size_t>(128, GlobalSize(data) / sizeof(wchar_t));
            if (const auto* value = static_cast<const wchar_t*>(GlobalLock(data))) {
                const auto* end = std::find_if(value, value + size, [](wchar_t c) { return c < L' '; });
                text.assign(value, end);
                GlobalUnlock(data);
            }
        }
        CloseClipboard();
        if (StartPage::CommitText(view, text)) ProjectStart();
    }
    void CancelComposition() {
        highSurrogate = 0;
        if (!std::exchange(composing, false) && view.preedit.empty()) return;
        view.preedit.clear();
        if (hwnd) if (const auto imc = ImmGetContext(hwnd)) {
            ImmNotifyIME(imc, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
            ImmReleaseContext(hwnd, imc);
        }
    }
    void PositionCandidates() {
        const auto* field = view.Find({Cmd::StartSearch});
        if (!field) return;
        const auto& box = field->bounds;
        const auto px = [&](float dip) { return static_cast<LONG>(std::lround(dip * dpi / 96.f)); };
        const LONG x = px(box.x + (field->value ? box.width * field->value / 100.f : 44.f));
        CANDIDATEFORM form{0, CFS_EXCLUDE, {x, px(box.y + box.height)},
            {px(box.x), px(box.y), px(box.x + box.width), px(box.y + box.height)}};
        if (const auto imc = ImmGetContext(hwnd)) {
            ImmSetCandidateWindow(imc, &form);
            ImmReleaseContext(hwnd, imc);
        }
    }
    bool Compose(LPARAM flags) {
        const auto imc = ImmGetContext(hwnd);
        if (!imc) return false;
        const auto read = [imc](DWORD field) {
            wchar_t buffer[256]{};
            const LONG bytes = ImmGetCompositionStringW(imc, field, buffer, sizeof(buffer));
            return bytes <= 0 ? std::wstring{} :
                std::wstring(buffer, std::min<std::size_t>(bytes / sizeof(wchar_t), std::size(buffer)));
        };
        std::wstring result;
        if (flags & GCS_RESULTSTR) result = read(GCS_RESULTSTR);
        if (flags & GCS_COMPSTR) view.preedit = read(GCS_COMPSTR);
        else if ((flags & GCS_RESULTSTR) || !flags) view.preedit.clear();
        const LONG at = ImmGetCompositionStringW(imc, GCS_CURSORPOS, nullptr, 0);
        ImmReleaseContext(hwnd, imc);
        composing = !view.preedit.empty();
        view.preeditCursor = at < 0 ? static_cast<unsigned>(view.preedit.size()) : static_cast<unsigned>(at);
        // Consume the result once; DefWindowProc would otherwise synthesize WM_IME_CHAR as well.
        if (StartPage::CommitText(view, result)) ProjectStart();
        else Invalidate();
        return true;
    }
    void SearchChar(wchar_t ch) {
        if (!open || view.HasPopup() || (ch < L' ' && ch != L'\b') || ch == 127) return;
        if (ch == L'\b') {
            if (view.search.empty()) return;
            if (IS_LOW_SURROGATE(view.search.back())) view.search.pop_back();
            if (!view.search.empty()) view.search.pop_back();
        } else {
            if (IS_HIGH_SURROGATE(ch)) { highSurrogate = ch; return; }
            const wchar_t pair[] = {std::exchange(highSurrogate, wchar_t{}), ch};
            if (IS_LOW_SURROGATE(ch) && !pair[0]) return;
            if (!StartPage::CommitText(view, IS_LOW_SURROGATE(ch) ?
                std::wstring_view(pair, 2) : std::wstring_view(&ch, 1))) return;
        }
        ProjectStart();
    }
    bool Toggle(PanelAnchor next, const DockSnapshot& snapshot, Action action) {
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
        const bool sameAnchor = monitor == target && (sameOwner || SameRect(next.capsule, anchor.capsule)) &&
                                (page == Page::Start) == (anchor.entry == Page::Start);
        if (open && sameAnchor) {
            if (anchor.entry != page) {
                if (anchor.notifications) anchor.notifications->ShowDetails(false);
                view.clock = {};
                anchor = std::move(next);
                Navigate(page);
                SetStatus(snapshot);
                RefreshClock(snapshot, true);
                if (page == Page::Main) Fetch();
            } else Close();
            return true;
        }
        const double now = AnimationSeconds();
        if (page != Page::Start && !open && sameAnchor && now - dismissed < .20 && anchor.entry == page) return true;
        const bool resume = visible && sameAnchor && anchor.entry == page;
        if (!resume) Hide();
        else {
            view = {};
            start = {}; // A cancelled icon batch cannot be reused by a new snapshot.
        }
        suppressPopupChar = false;
        categoryFocus = menuFocus = keyFocus = {};
        anchor = std::move(next);
        monitor = target;
        perform = std::move(action);
        BOOL motion = TRUE;
        reduced = SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &motion, 0) && !motion;
        view.theme = WindowsTheme();
        if (darkOverride) view.theme.dark = *darkOverride;
        if (page == Page::Start) {
            ImmAssociateContext(hwnd, defaultIme);
            view.message = L"正在读取应用…";
        }
        view.page = page;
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
        if (anchor.startGestures) anchor.startGestures->Opened();
        entering = !reduced;
        changedAt = now;
        backend->Begin();
        if (!surface.Attach(visual) || !Layout()) { Hide(); return false; }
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
        if (page == Page::Main) Fetch();
        else if (page == Page::Start) LoadStart();
        return true;
    }
    void Invalidate() {
        if (open && !queued) queued = PostMessageW(hwnd, Frame, 0, 0) != FALSE;
    }
    bool Paint(bool arranged = false) {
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
    void SettleMotion() {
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
    void Slider(Target t, int next) {
        next = std::clamp(next, 0, 100);
        if (t.command == Cmd::Volume || t.command == Cmd::Brightness) {
            view.adjusting = t.command;
            SetTimer(hwnd, SliderFeedback, 1000, nullptr);
            Invalidate();
        }
        if (t.command == Cmd::Volume && view.status.audioAvailable) {
            view.status.audioVolume = next;
            view.status.audioMuted = next == 0;
            if (perform) perform(Cmd::Volume, next);
        } else if (t.command == Cmd::Brightness && view.devices.brightness && selectedScreen < levels.size()) {
            if (*view.devices.brightness == next) return;
            levels[selectedScreen].Request(next);
            TransferLevel(selectedScreen);
            ShowDisplay();
        } else if (t.command == Cmd::Channel && t.index < view.devices.mixer.size()) {
            auto& app = view.devices.mixer[t.index];
            if (app.volume == next && !app.muted) return;
            app.muted = false;
            app.volume = next;
            backend->Queue(hwnd, t, [this, id = app.id, next] {
                const bool ok = SetChannelVolume(id, next);
                return [this, ok] {
                    if (!ok && open) { view.message = L"应用音量已失效，请重新打开"; Invalidate(); }
                };
            });
        }
        Invalidate();
    }
    void RefreshCalendar(bool keyboard = false) {
        view.clock.Refresh(anchor.todos);
        ResetInteraction();
        if (keyboard) {
            for (std::size_t i = 0; i < view.clock.cells.size(); ++i)
                if (view.clock.cells[i].selected) keyFocus = {Cmd::CalendarPick, static_cast<unsigned>(i)};
        }
        Invalidate();
    }
    void InvokeClock(Target t) {
        auto& page = view.clock;
        auto call = perform;
        using Level = ClockPage::Level;
        switch (t.command) {
        case Cmd::CalendarStep: page.Step(t.index ? 1 : -1); break;
        case Cmd::CalendarZoom:
            page.level = page.level == Level::Days ? Level::Months :
                         page.level == Level::Months ? Level::Years : Level::Days;
            page.expanded = true;
            break;
        case Cmd::CalendarToday: page.Today(); break;
        case Cmd::CalendarPick: if (!page.Pick(t.index)) return; break;
        case Cmd::CalendarExpand: page.expanded = !page.expanded; break;
        case Cmd::ClockTab:
            page.agenda = t.index != 0;
            revealUpcoming = t.index == 2;
            break;
        case Cmd::TimeSettings: Hide(); OpenPage(L"ms-settings:dateandtime"); return;
        case Cmd::NotificationAccess:
            if (dock_sources::RequestNotificationAccess()) {
                if (anchor.notifications) anchor.notifications->Wake();
                return;
            }
            [[fallthrough]];
        case Cmd::NotificationPrivacy: Hide(); OpenPage(L"ms-settings:privacy-notifications"); return;
        case Cmd::NotificationCenter: Hide(); if (call) call(t.command, 0); return;
        case Cmd::NotesClear: case Cmd::NoteDismiss: case Cmd::NoteOpen: {
            if (!page.notes || !anchor.notifications) return;
            const auto* note = t.command == Cmd::NotesClear ? nullptr : page.notes->Find(t.index);
            if (!note && t.command != Cmd::NotesClear) return;
            if (note && t.command == Cmd::NoteOpen) {
                // The shell can take a moment to resolve a desktop sender.
                // A repeated click must not start a second copy of the app.
                if (std::exchange(openingNote, true)) return;
                backend->Async(hwnd, [this, app = note->appId, id = note->id, created = note->created, epoch = detailRequest] {
                    bool activated = false;
                    try { activated = dock_sources::ActivateNotificationApp(app); } catch (...) {}
                    return [this, activated, id, created, epoch] {
                        if (!open || view.page != Page::Clock || epoch != detailRequest) return;
                        openingNote = false;
                        if (activated) { Close(); return; }
                        const auto* current = view.clock.notes ? view.clock.notes->Find(id) : nullptr;
                        if (current && current->created == created) {
                            view.clock.failedNote = id;
                            Invalidate();
                        }
                    };
                });
            } else anchor.notifications->Dismiss(*page.notes, note);
            return;
        }
        case Cmd::TaskToggle:
            if (!page.writable || !anchor.todos.toggle || t.index >= page.tasks.size()) return;
            anchor.todos.toggle(page.tasks[t.index]);
            if (!open || view.page != Page::Clock) return;
            break;
        case Cmd::TaskAdd: case Cmd::TaskEdit: {
            auto edit = anchor.todos.edit;
            if (!edit || !page.writable || (t.command == Cmd::TaskEdit && t.index >= page.tasks.size())) return;
            const auto id = t.command == Cmd::TaskEdit ? page.tasks[t.index].id : std::string{};
            const auto day = page.selected;
            Hide();
            edit(id, day);
            return;
        }
        case Cmd::Transport:
            if ((t.index == 3 || t.index == 4) && page.track.canOpen && anchor.media.open) {
                const auto activate = anchor.media.open;
                const auto track = page.track;
                if (activate(track)) Close();
                else if (open) {
                    page.nextTrackRead = 0;
                    page.track.canOpen = false;
                    Invalidate();
                }
                return;
            }
            if (anchor.media.control && !page.track.id.empty() && t.index <= static_cast<unsigned>(MediaButton::Next)) {
                anchor.media.control(page.track, static_cast<MediaButton>(t.index));
                page.nextTrackRead = 0;
            }
            return;
        case Cmd::FocusMinutes:
            page.minutes = std::clamp(page.minutes + (t.index ? 5 : -5), 5, 240);
            Invalidate();
            return;
        case Cmd::TimerStart: case Cmd::TimerPause: case Cmd::TimerEnd:
            if (call) call(t.command, t.index ? static_cast<int>(t.index) : page.minutes);
            return;
        default: return;
        }
        RefreshCalendar(keyFocus.command == Cmd::CalendarPick);
    }
    void Invoke(Target t, TrayClick click = TrayClick::Left, std::optional<POINT> point = std::nullopt) {
        if (!open || updatePowerRequested || t.IsSlider() || t.command == Cmd::Empty) return;
        if (view.menu.Open()) {
            if (click == TrayClick::Left) ChooseMenu(t);
            return;
        }
        if (!view.category.empty() && !view.Find(t)) return;
        const auto command = t.command;
        auto call = perform;
        if (view.page == Page::Clock && command >= Cmd::CalendarStep && command <= Cmd::TimerEnd) {
            InvokeClock(t);
            return;
        }
        const auto launch = [this](const wchar_t* uri) { Hide(); OpenPage(uri); };
        if (command == Cmd::Settings && view.page == Page::Start) { launch(L"ms-settings:"); return; }
        switch (command) {
        case Cmd::SessionMenu: OpenMenu(t, point); return;
        case Cmd::OpenCategory: case Cmd::CategoryTitle:
            if (start.OpenCategory(view, t.index)) {
                categoryFocus = point ? Target{} : t;
                RefreshPopup(point ? Target{} : Target{Cmd::LaunchApp, t.index + 1});
            }
            return;
        case Cmd::CloseCategory: DismissPopup(!point); return;
        case Cmd::LaunchApp:
            if (click == TrayClick::Right) OpenMenu(t, point);
            else LaunchApp(t.index);
            return;
        case Cmd::StartPin: OpenMenu({Cmd::LaunchApp, t.index}, point); return;
        case Cmd::DismissPopup: case Cmd::MenuLaunch: case Cmd::MenuPin: case Cmd::MenuRunAsAdmin:
        case Cmd::MenuDockPin: case Cmd::MenuOpenLocation: case Cmd::MenuUninstall: case Cmd::MenuMoreOptions:
        case Cmd::SessionLock: case Cmd::SessionSleep: case Cmd::SessionSignOut: case Cmd::SessionRestart:
        case Cmd::SessionShutDown:
        case Cmd::UpdateRestart: case Cmd::UpdateShutDown:
            return; // Never forward stale submenu actions to the Dock.
        case Cmd::StartSearch: keyFocus = {}; SetFocus(hwnd); return;
        case Cmd::WindowsStart:
            if (view.page == Page::Start && !view.HasPopup() && view.Find(t) && call) {
                call(command, 0);
                // The owner hides this panel before opening native Start.
                if (open && view.page == Page::Start) {
                    view.message = L"未能打开原生开始菜单";
                    Invalidate();
                }
            }
            return;
        case Cmd::ClearSearch: CancelComposition(); view.search.clear(); ProjectStart(); return;
        case Cmd::RefreshUsage:
            view.message.clear();
            if (call) call(command, 0);
            if (!view.usage.refreshing) {
                view.message = L"手动刷新每分钟可用一次，请稍后再试";
                Invalidate();
            }
            return;
        case Cmd::Tray: {
            if (!point) {
                const auto* spot = view.Find(t);
                if (!spot) return;
                const auto& r = spot->bounds;
                point = POINT{destination.left + std::lround((r.x + r.width * .5f) * dpi / 96.f),
                              destination.top + std::lround((r.y + r.height * .5f) * dpi / 96.f)};
            }
            ClickTray(t.index, click, *point);
            return;
        }
        case Cmd::Pair: PairDevice(t); break;
        case Cmd::CancelConnect: CancelJoin(); return;
        case Cmd::Connect: if (secret) Join(joining); return;
        case Cmd::Back: if (secret) { CancelJoin(); return; } Navigate(anchor.background ? Page::Background : Page::Main); return;
        case Cmd::Screenshot: launch(L"ms-screenclip:"); return;
        case Cmd::RetryBrightness: view.message.clear(); ReadBrightness(true); break;
        case Cmd::Picker: Hide(); PickScreenColor(hwnd); return;
        case Cmd::SoundPage: Navigate(Page::Sound); return;
        case Cmd::Power: Navigate(Page::Power); return;
        case Cmd::NetworkPage: Navigate(Page::Wifi); return;
        case Cmd::BluetoothPage: Navigate(Page::Bluetooth); return;
        case Cmd::Output: SelectOutput(t); break;
        case Cmd::Mode: case Cmd::Plan: ChangePower(t); break;
        case Cmd::Network: ChooseNetwork(t); break;
        case Cmd::ChannelMute: MuteChannel(t); break;
        case Cmd::SelectDisplay:
            if (!view.displays || t.index >= screens.size()) return;
            displayChosen = true;
            selectedScreen = t.index;
            view.sliderWheel = {};
            view.adjusting = Cmd::Empty;
            view.message.clear();
            ReadBrightness();
            [[fallthrough]];
        case Cmd::Displays:
        case Cmd::Mixer:
            ResetInteraction();
            view.displays = command == Cmd::Displays && !view.displays;
            view.mixer = command == Cmd::Mixer && !view.mixer;
            view.scroll = 0;
            if (view.mixer) {
                view.devices.mixer.clear();
                ReadSound();
            }
            else if (view.displays) ReadBrightness();
            else if (!changing) LoadControls();
            break;
        case Cmd::Appearance: darkOverride = view.theme.dark = !view.theme.dark; break;
        case Cmd::Bluetooth: case Cmd::Wifi: {
            auto& enabled = command == Cmd::Wifi ? view.devices.wifi : view.devices.bluetooth;
            if (secret || view.reading) return;
            if (!enabled) {
                view.message = L"无线设备暂时不可用";
                Invalidate();
                return;
            }
            const bool next = !*enabled;
            const auto kind = command == Cmd::Wifi ? RadioKind::Wifi : RadioKind::Bluetooth;
            ++wirelessRequest;
            view.reading = false;
            enabled.reset();
            backend->Queue(hwnd, t, [this, kind, next] {
                const bool ok = SetRadio(kind, next);
                return [this, ok, kind, next] {
                    if (!open) return;
                    auto& value = kind == RadioKind::Wifi ? view.devices.wifi : view.devices.bluetooth;
                    if (ok) {
                        value = next;
                        if (view.page == Page::Wifi || view.page == Page::Bluetooth) ReadWireless();
                    }
                    else {
                        value = !next;
                        view.message = L"系统未允许更改无线状态";
                    }
                    Invalidate();
                };
            });
            break;
        }
        case Cmd::BluetoothSettings: case Cmd::WifiSettings:
            if (view.page == Page::Main) Navigate(command == Cmd::WifiSettings ? Page::Wifi : Page::Bluetooth);
            else ReadWireless();
            return;
        case Cmd::AudioSettings: Navigate(Page::Sound); return;
        case Cmd::PowerSettings: ReadPower(); return;
        case Cmd::TilePage: TurnTiles(static_cast<int>(t.index) - static_cast<int>(view.tilePage)); return;
        case Cmd::Vpn: Navigate(Page::Vpn); return;
        case Cmd::Cast: case Cmd::Project: Navigate(Page::Project); return;
        case Cmd::Accessibility: Navigate(Page::Access); return;
        case Cmd::Night: case Cmd::Nearby: case Cmd::EnergySaver: case Cmd::Rotation:
        case Cmd::Airplane: case Cmd::Hotspot: case Cmd::Microphone: case Cmd::Captions:
        case Cmd::Option: InvokeControl(t); return;
        case Cmd::Lock: Hide(); LockWorkStation(); return;
        case Cmd::Quiet: case Cmd::Focus: case Cmd::Mute:
            if (command == Cmd::Mute && view.adjusting == Cmd::Volume) {
                view.adjusting = Cmd::Empty;
                KillTimer(hwnd, SliderFeedback);
            }
            if (call) call(command, command == Cmd::Focus && view.page == Page::Clock ? view.clock.minutes : 0);
            break;
        default:
            Hide();
            if (call) call(command, 0);
            return;
        }
        Invalidate();
    }
    std::pair<float, float> Local(POINT p) const {
        return {(p.x - destination.left) * 96.f / dpi, (p.y - destination.top) * 96.f / dpi};
    }
    void Pointer(UINT message, POINT point) {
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
            if (GetCapture() == hwnd && view.pressed.command == Cmd::Tray && releaseButton == WM_LBUTTONUP)
                DragTray(hit, point, x, y);
            if (sliding) {
                if (const auto* spot = view.Find(view.pressed)) Slider(view.pressed, spot->Percentage(x));
            }
            if (hit.command == Cmd::Empty && view.MenuDivider(x, y)) return;
            if (hit.command == Cmd::Tray && !drag.Started() && GetCapture() != hwnd) {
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
                    if (item && flyout.Active() && item->registration != flyout.token) StopFlyout(true);
                    SetTimer(hwnd, TrayTip, item && item->pid ? TrayNativeDwellMs : delay, nullptr);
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
            const bool invoke = view.pressed == hit && !sliding && !drag.Started();
            if (drag.Started()) DropTray(hit, x, y);
            ReleaseCapture();
            if (invoke) Invoke(hit, message == WM_RBUTTONUP ? TrayClick::Right :
                                    message == WM_MBUTTONUP ? TrayClick::Middle : TrayClick::Left, point);
        }
    }
    void FocusTarget(Target t) {
        CancelTip();
        if (view.page == Page::Start || view.menu.Open()) {
            if (!surface.Focus(view, t)) t = {};
            LoadIcons();
        } else surface.Input(Feedback::Focus, view.Place(t));
        keyFocus = view.hovered = t;
    }
    void Key(WPARAM key, bool repeat) {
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
    static LRESULT CALLBACK Procedure(HWND window, UINT msg, WPARAM w, LPARAM l) {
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
            self->trayPending = true;
            if (self->open && self->ShowsTray()) SetTimer(window, TrayRefresh, 32, nullptr);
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
            if (self->open && IsWindowVisible(window)) self->Hide();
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
            else if (hit.IsSlider()) {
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
            if (self->view.page == Page::Start && w) l &= ~static_cast<LPARAM>(ISC_SHOWUICOMPOSITIONWINDOW);
            break;
        case WM_IME_STARTCOMPOSITION:
            if (!self->SearchActive()) break;
            self->composing = true;
            self->PositionCandidates();
            return 0;
        case WM_IME_COMPOSITION:
            if (self->SearchActive() && self->Compose(l)) return 0;
            break;
        case WM_IME_ENDCOMPOSITION:
            if (!self->SearchActive()) break;
            self->composing = false;
            self->view.preedit.clear();
            self->Invalidate();
            return 0;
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
};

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
    if (impl_->open) impl_->Close();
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
void QuickPanel::Hide() {
    if (impl_ && impl_->visible) impl_->Hide();
    else if (impl_ && impl_->backend) impl_->backend->Begin();
}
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
    if (impl_->ShowsTray()) {
        if (!paletteChanged && !impl_->TrayNoticesChanged(snapshot)) return;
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
    if (impl_->view.page == Page::Usage && impl_->view.usage.lines != snapshot.usage.lines)
        impl_->view.message.clear();
    if (!paletteChanged && !powerChanged && old.usageRings == next.usageRings &&
        (impl_->view.page != Page::Usage || (impl_->view.usage.lines == snapshot.usage.lines &&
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
