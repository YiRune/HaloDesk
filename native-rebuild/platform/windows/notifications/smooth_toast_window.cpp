#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "smooth_toast_window.h"
#include "platform/windows/diagnostics/runtime_log.h"
#include "platform/windows/dock/dock_window.h"
#include "platform/windows/widget_ui/window_layer_policy.h"

#include <dwmapi.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>
#include <vector>

namespace {
namespace window_layer = lume::platform::windows::window_layer;

struct ToastRectFfi {
    float x, y, w, h;
};

enum class ToastPhase : std::uint32_t { Priming, Seed, Active, Closing, Restore, Handoff, Done };

struct ToastHitsFfi {
    ToastRectFfi card, dismiss;
    float radius;
    ToastPhase phase;
};

struct ToastSpecFfi {
    const wchar_t *title, *body, *source, *appName;
    const std::uint8_t *facePixels, *appIconPixels;
    std::uint32_t titleLen, bodyLen, sourceLen, appNameLen;
    std::uint32_t faceWidth, faceHeight, faceRound, appIconWidth, appIconHeight;
    std::uint32_t accent, dark, reduced, bounce, closing, hoverClose;
    std::uint32_t burstCount, pulseSeq;
    float scale, fromW, fromH, fromRadius;
    float fromRight, fromBottom, width, height, targetWidth;
    std::uint32_t anchored;
    float targetLeft, targetBottom;
};

static_assert(sizeof(ToastRectFfi) == 16 && sizeof(ToastHitsFfi) == 40);
static_assert(sizeof(ToastSpecFfi) == 168 && offsetof(ToastSpecFfi, burstCount) == 108 &&
    offsetof(ToastSpecFfi, pulseSeq) == 112 && offsetof(ToastSpecFfi, scale) == 116 &&
    offsetof(ToastSpecFfi, targetWidth) == 148 && offsetof(ToastSpecFfi, anchored) == 152 &&
    offsetof(ToastSpecFfi, targetLeft) == 156 && offsetof(ToastSpecFfi, targetBottom) == 160);

extern "C" int hd_toast_create(std::intptr_t hwnd, void** out);
extern "C" int hd_toast_draw(void* host, const ToastSpecFfi* spec, ToastHitsFfi* outHits);
extern "C" int hd_toast_tick(void* host, std::uint32_t hoverClose, ToastHitsFfi* outHits);
extern "C" int hd_toast_handoff(void* host);
extern "C" void hd_toast_destroy(void* host);

constexpr wchar_t kToastClassName[] = L"HaloDeskSmoothToastWindow";
constexpr UINT_PTR kTimerId = 1;
constexpr UINT kFrameIntervalMs = 16;
constexpr UINT kLeaveGraceMs = 1500;
constexpr float kHeight = 62.f;
constexpr float kMaxWidth = 320.f; // toast.rs FIXED_WIDTH

struct DwellTimer {
    ULONGLONG deadline;
    bool hovering = false;

    constexpr DwellTimer(ULONGLONG now, std::uint32_t duration)
        : deadline(now + std::clamp(duration, 2500u, 12000u)) {}

    constexpr bool Expired(ULONGLONG now, bool over) {
        if (hovering && !over) deadline = now + kLeaveGraceMs;
        hovering = over;
        return !over && now >= deadline;
    }
};

static_assert([] {
    DwellTimer timer{0, 5000};
    if (timer.Expired(4999, false) || !timer.Expired(5000, false)) return false;
    timer = {5000, 5000};
    if (timer.Expired(9999, true) || timer.Expired(15000, true) || timer.Expired(15001, false)) return false;
    return !timer.Expired(16500, false) && timer.Expired(16501, false) &&
        DwellTimer{0, 1}.deadline == 2500 && DwellTimer{0, 20000}.deadline == 12000;
}());

bool ContainsPoint(const ToastRectFfi& r, POINT pt) noexcept {
    return pt.x >= r.x && pt.x < r.x + r.w && pt.y >= r.y && pt.y < r.y + r.h;
}

const std::uint8_t* Pixels(const std::vector<std::uint8_t>& data, std::uint32_t w, std::uint32_t h) {
    if (!w || !h || w > 2048 || h > 2048 || data.size() != 4u * w * h) return nullptr;
    return data.data();
}

ATOM EnsureWindowClass(WNDPROC proc) {
    static ATOM atom = 0;
    if (atom != 0) return atom;
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kToastClassName;
    atom = RegisterClassExW(&wc);
    return atom;
}
} // namespace

namespace lume::notifications {

struct SmoothToastWindow::Impl {
    HWND hwnd = nullptr;
    HWND visual = nullptr;
    void* rustHost = nullptr;
    bool closing = false;
    bool hoverClose = false;
    unsigned burstCount = 1;
    std::uint32_t pulseSeq = 0;
    DwellTimer dwell{0, 0};
    RECT input{};
    int diameter = 0;
    SystemToastEvent currentEvent;
    AnchorOptions placementOptions;
    ULONGLONG nextAnchorCheck = 0;
    bool appIconOnly = false;
    ToastSpecFfi geometry{};
    ToastHitsFfi hits{};
    ActionCallback onActivate, onDismiss;
    SuppressionCheck suppressionCheck;
    std::function<void(bool)> morphHost, activeHost, pendingHost;
    RECT activeAnchor{};
    RECT pendingAnchor{};

    static LRESULT CALLBACK WndProc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_NCCREATE) {
            const auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (!self) {
            if (msg == WM_NCHITTEST) return HTTRANSPARENT;
            return DefWindowProcW(window, msg, wp, lp);
        }
        switch (msg) {
        case WM_SYSCOMMAND:
            if ((wp & 0xFFF0) == SC_CLOSE) return 0;
            break;
        case WM_TIMER:
            if (wp == kTimerId) self->OnTick();
            return 0;
        case WM_CLOSE:
            self->BeginExit();
            return 0;
        case WM_LBUTTONUP: {
            if (self->closing || !self->rustHost) return 0;
            if (self->Suppressed()) {
                self->DestroyWindowAndSurface();
                return 0;
            }
            const POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (!ContainsPoint(self->hits.card, pt)) return 0;
            const auto cb = ContainsPoint(self->hits.dismiss, pt) ? self->onDismiss : self->onActivate;
            const auto event = self->currentEvent;
            self->BeginExit();
            if (cb) cb(event);
            return 0;
        }
        case WM_NCHITTEST:
            if (self->hits.phase == ToastPhase::Restore || self->hits.phase == ToastPhase::Handoff)
                return HTTRANSPARENT;
            break;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_NCDESTROY:
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            self->hwnd = nullptr;
            self->visual = nullptr;
            self->ReleaseSurface();
            break;
        default:
            break;
        }
        return DefWindowProcW(window, msg, wp, lp);
    }

    void SetAnchor(const RECT& anchor) {
        if (EqualRect(&anchor, &activeAnchor)) return;
        if (activeHost) activeHost(false);
        activeHost = {};
        activeAnchor = anchor;
        if (!IsRectEmpty(&anchor)) {
            activeHost = pendingHost;
            if (activeHost) activeHost(true);
        }
    }

    void ReleaseSurface() noexcept {
        SetAnchor({});
        pendingAnchor = {};
        pendingHost = {};
        placementOptions = {};
        if (rustHost) hd_toast_destroy(std::exchange(rustHost, nullptr));
        closing = hoverClose = false;
        currentEvent = {};
        hits = {};
        input = {};
    }

    void DestroyWindowAndSurface() noexcept {
        if (hwnd) KillTimer(hwnd, kTimerId);
        ReleaseSurface();
        if (visual) DestroyWindow(std::exchange(visual, nullptr));
        if (hwnd) DestroyWindow(hwnd);
    }

    bool Suppressed() const {
        return (suppressionCheck && suppressionCheck()) ||
            window_layer::Suppressed(hwnd) || window_layer::Suppressed(visual);
    }

    bool Failure(const char* reason, int result = 0) const {
        platform::windows::diag::Log("notifications", std::string("smooth abort=") + reason +
            " phase=" + std::to_string(static_cast<unsigned>(hits.phase)) +
            " anchored=" + std::to_string(geometry.anchored) + " result=" + std::to_string(result));
        return false;
    }

    void Abort(const char* reason, int result = 0) {
        Failure(reason, result);
        DestroyWindowAndSurface();
    }

    // The overlay includes the whole morph path and shadow. Only the
    // currently visible rounded capsule claims mouse input.
    bool SyncInput() {
        const auto& r = hits.card;
        const RECT next{std::lround(r.x), std::lround(r.y), std::lround(r.x + r.w), std::lround(r.y + r.h)};
        const int d = std::lround(hits.radius * 2.f);
        if (EqualRect(&next, &input) && diameter == d) return true;
        HRGN region = CreateRoundRectRgn(next.left, next.top, next.right + 1, next.bottom + 1, d, d);
        if (!region || !SetWindowRgn(hwnd, region, FALSE)) {
            if (region) DeleteObject(region);
            return false;
        }
        input = next;
        diameter = d;
        return true;
    }

    void BeginExit() {
        if (!rustHost || closing) return;
        closing = true;
        hoverClose = false;
        geometry.closing = 1;
        const int result = hd_toast_draw(rustHost, &geometry, &hits);
        if (result < 0) Abort("close", result);
    }

    void OnTick() {
        if (!rustHost || !IsWindow(visual)) return Abort("lost-surface");
        if (Suppressed()) return Abort("tick-suppressed");
        const int result = hd_toast_tick(rustHost, hoverClose, &hits);
        if (result < 0) return Abort("tick", result);
        if (!SyncInput()) return Abort("tick-region");
        if (closing) {
            if (hits.phase == ToastPhase::Restore) {
                // Dock paints synchronously. Only then may the covering glass fade.
                SetAnchor({});
                if (rustHost && closing) {
                    const int handoff = hd_toast_handoff(rustHost);
                    if (handoff < 0) Abort("handoff", handoff);
                }
            } else if (hits.phase == ToastPhase::Done) {
                DestroyWindowAndSurface();
            }
            return;
        }
        if (hits.phase == ToastPhase::Priming) {
            // A failed compositor must not retain an invisible host forever.
            if (GetTickCount64() >= dwell.deadline) Abort("commit-timeout");
            return;
        }
        if (hits.phase == ToastPhase::Seed) {
            // The compositor has committed the seed. Leave the Dock in place
            // through the next frame before taking ownership of its pixels.
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            ShowWindow(visual, SW_SHOWNOACTIVATE);
            if (Suppressed()) return Abort("seed-suppressed");
            if (!IsWindowVisible(visual) || !IsWindowVisible(hwnd)) return Abort("seed-hidden");
            if (!SetTimer(hwnd, kTimerId, kFrameIntervalMs, nullptr)) return Abort("seed-timer");
            return;
        }
        const auto now = GetTickCount64();
        if (placementOptions.anchorAvailable && now >= nextAnchorCheck) {
            nextAnchorCheck = now + 140;
            if (!placementOptions.anchorAvailable()) {
                // The leased Dock can hide or the active slot can move while
                // opening. Keep this notification and its original deadline.
                platform::windows::diag::Log("notifications", "smooth detach=anchor-lost");
                auto fallback = placementOptions;
                fallback.hasAnchorRect = false;
                fallback.anchorAvailable = {};
                if (!Present({currentEvent, appIconOnly}, fallback, true)) {
                    DestroyWindowAndSurface();
                    return;
                }
            }
        }
        SetAnchor(pendingAnchor);
        POINT screen{};
        const bool havePointer = GetCursorPos(&screen) != FALSE;
        POINT pt = screen;
        const bool over = havePointer && ScreenToClient(hwnd, &pt) &&
            ContainsPoint(hits.card, pt) && WindowFromPoint(screen) == hwnd;
        hoverClose = over && ContainsPoint(hits.dismiss, pt);
        if (dwell.Expired(GetTickCount64(), over)) BeginExit();
    }

    bool EnsureCreated(const RECT& bounds) {
        if (hwnd && rustHost) return true;
        if (!EnsureWindowClass(&Impl::WndProc)) return Failure("register-class");
        const DWORD common = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP;
        const auto create = [&](DWORD style, HWND owner, Impl* self) {
            return CreateWindowExW(style, kToastClassName, L"", WS_POPUP, bounds.left, bounds.top,
                bounds.right - bounds.left, bounds.bottom - bounds.top, owner, nullptr, GetModuleHandleW(nullptr), self);
        };
        hwnd = create(common, nullptr, this);
        if (!hwnd) return Failure("create-input");
        visual = create(common | WS_EX_TRANSPARENT | WS_EX_LAYERED, hwnd, nullptr);
        if (!visual || !SetLayeredWindowAttributes(visual, 0, 255, LWA_ALPHA) ||
            !window_layer::Register(hwnd, window_layer::Kind::Popup) ||
            !window_layer::Register(visual, window_layer::Kind::Popup)) return Failure("create-visual");
        window_layer::SetAboveApplications(hwnd, true);
        window_layer::SetAboveApplications(visual, true);
        const BOOL yes = TRUE;
        DwmSetWindowAttribute(visual, DWMWA_USE_HOSTBACKDROPBRUSH, &yes, sizeof(yes));
        DwmSetWindowAttribute(visual, DWMWA_EXCLUDED_FROM_PEEK, &yes, sizeof(yes));
        const int result = hd_toast_create(reinterpret_cast<std::intptr_t>(visual), &rustHost);
        if (result < 0 || !rustHost) return Failure("create-compositor", result);
        if (!SetTimer(hwnd, kTimerId, kFrameIntervalMs, nullptr)) return Failure("create-timer");
        return true;
    }

    bool Present(const SmoothToastPayload& payload, const AnchorOptions& options, bool detaching = false) {
        const auto& p = payload.event;
        if (!std::isfinite(options.scale)) return Failure("scale");
        const bool anchored = options.hasAnchorRect && !IsRectEmpty(&options.anchorRect);
        const RECT anchor = anchored ? options.anchorRect : RECT{};
        const HMONITOR monitor = options.monitor ? options.monitor : anchored
            ? MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST) : MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY);
        if (hwnd && placementOptions.monitor != monitor) DestroyWindowAndSurface();
        if (Suppressed()) return Failure("show-suppressed");
        MONITORINFO mi{sizeof(mi)};
        if (!GetMonitorInfoW(monitor, &mi)) return Failure("monitor");
        const auto& area = anchored ? mi.rcMonitor : mi.rcWork;
        const float scale = std::clamp(options.scale, 0.5f, 8.f);
        const auto placement = ComputePlacement(area, anchored ? &anchor : nullptr, scale);
        // Only the shadow can extend onto a neighbouring display. Window
        // policy checks the entire HWND against that display's fullscreen apps.
        RECT bounds{};
        if (!IntersectRect(&bounds, &placement.bounds, &mi.rcMonitor)) return Failure("bounds");
        const auto& target = placement.target;
        const bool updating = rustHost && !closing;
        if (!EnsureCreated(bounds)) return false;
        if (!detaching) {
            burstCount = updating ? std::min(99u, burstCount + 1) : 1;
            if (updating) ++pulseSeq;
        }

        // Only scalar geometry outlives this call. hd_toast_draw consumes
        // borrowed UTF-16 and BGRA synchronously and retains the painted layer.
        geometry = {};
        geometry.scale = scale;
        geometry.dark = options.dark;
        geometry.accent = options.accent;
        geometry.reduced = options.reducedMotion;
        geometry.bounce = options.bounceLevel;
        geometry.width = static_cast<float>(bounds.right - bounds.left);
        geometry.height = static_cast<float>(bounds.bottom - bounds.top);
        geometry.targetWidth = static_cast<float>(target.right - target.left);
        geometry.targetLeft = static_cast<float>(target.left - bounds.left);
        geometry.targetBottom = static_cast<float>(target.bottom - bounds.top);
        geometry.anchored = anchored;
        geometry.burstCount = burstCount;
        geometry.pulseSeq = pulseSeq;
        geometry.fromW = anchored ? (anchor.right - anchor.left) / scale : 88.f;
        geometry.fromH = anchored ? (anchor.bottom - anchor.top) / scale : 36.f;
        geometry.fromRadius = std::min(geometry.fromW, geometry.fromH) * .5f;
        geometry.fromRight = anchored ? static_cast<float>(anchor.right - bounds.left)
            : geometry.targetLeft + geometry.targetWidth;
        geometry.fromBottom = anchored ? static_cast<float>(anchor.bottom - bounds.top)
            : geometry.targetBottom + 20.f * scale;
        auto spec = geometry;
        spec.title = p.title.c_str();
        spec.titleLen = static_cast<std::uint32_t>(p.title.size());
        spec.body = p.body.c_str();
        spec.bodyLen = static_cast<std::uint32_t>(p.body.size());
        spec.source = p.source.c_str();
        spec.sourceLen = static_cast<std::uint32_t>(p.source.size());
        spec.appName = p.appName.c_str();
        spec.appNameLen = static_cast<std::uint32_t>(p.appName.size());
        spec.appIconPixels = Pixels(p.appIconBgra, p.appIconWidth, p.appIconHeight);
        spec.appIconWidth = p.appIconWidth;
        spec.appIconHeight = p.appIconHeight;
        if (!payload.appIconOnly || !spec.appIconPixels) {
            spec.facePixels = Pixels(p.faceBgra, p.faceWidth, p.faceHeight);
            spec.faceWidth = p.faceWidth;
            spec.faceHeight = p.faceHeight;
            spec.faceRound = p.faceRound;
        }
        spec.hoverClose = hoverClose;
        const int result = hd_toast_draw(rustHost, &spec, &hits);
        if (result < 0) return Failure("draw", result);
        if (!SyncInput()) return Failure("show-region");

        const auto position = [&](HWND window) {
            return SetWindowPos(window, HWND_TOPMOST, bounds.left, bounds.top,
                bounds.right - bounds.left, bounds.bottom - bounds.top,
                SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        };
        if (!position(hwnd) || !position(visual)) return Failure("position");
        if (Suppressed()) return Failure("position-suppressed");
        closing = false;
        if (!detaching) {
            currentEvent = p;
            appIconOnly = payload.appIconOnly;
            dwell = {GetTickCount64(), updating ? 5000u : options.dwellMs};
        }
        placementOptions = options;
        placementOptions.monitor = monitor;
        nextAnchorCheck = GetTickCount64() + 140;
        pendingAnchor = anchor;
        // Bind before the asynchronous seed commits. The active Dock can
        // change in between, so a late lookup by active slot is unsafe.
        pendingHost = anchored ? platform::windows::DockWindow::StatusCapsuleHost(anchor) : nullptr;
        if (anchored && !pendingHost) pendingHost = morphHost;
        return true;
    }
};

SmoothToastWindow::SmoothToastWindow() : impl_(std::make_unique<Impl>()) {}

SmoothToastWindow::~SmoothToastWindow() {
    impl_->DestroyWindowAndSurface();
}

void SmoothToastWindow::SetCallbacks(ActionCallback onActivate, ActionCallback onDismiss) {
    impl_->onActivate = std::move(onActivate);
    impl_->onDismiss = std::move(onDismiss);
}

void SmoothToastWindow::SetSuppressionCheck(SuppressionCheck check) {
    impl_->suppressionCheck = std::move(check);
}

void SmoothToastWindow::SetMorphHostCallback(std::function<void(bool)> onMorphActive) {
    impl_->morphHost = std::move(onMorphActive);
}

bool SmoothToastWindow::Show(const SystemToastEvent& event, const AnchorOptions& options) {
    return Show(SmoothToastPayload{event}, options);
}

bool SmoothToastWindow::Show(const SmoothToastPayload& payload, const AnchorOptions& options) {
    if (impl_->Present(payload, options)) return true;
    impl_->DestroyWindowAndSurface();
    return false;
}

void SmoothToastWindow::Dismiss(bool immediate) {
    if (immediate) impl_->DestroyWindowAndSurface();
    else impl_->BeginExit();
}

bool SmoothToastWindow::IsActive() const noexcept {
    return impl_->hwnd != nullptr;
}

SmoothToastWindow::Placement SmoothToastWindow::ComputePlacement(
    const RECT& area, const RECT* anchor, float scale) noexcept {
    const auto px = [scale](float dip) { return std::lround(dip * scale); };
    const LONG edge = px(12.f);
    const LONG margin = px(40.f); // Smooth's 34 DIP shadow and downward offset.
    const LONG width = std::min(px(kMaxWidth), std::max(0L, area.right - area.left - 2 * edge));
    const LONG height = px(kHeight);
    LONG left = area.right - edge - width;
    LONG bottom = area.bottom - edge;
    if (anchor) {
        // The status capsule sits to the right of the app icons. Never grow
        // across them, even when the Dock reaches the monitor's right edge.
        if (anchor->left <= left) {
            left = anchor->left;
            bottom = anchor->bottom;
        } else {
            left = std::max(area.left + edge, std::min(anchor->right, area.right - edge) - width);
            bottom = anchor->top - px(10.f);
        }
        bottom = std::clamp(bottom, area.top + height, std::max(area.top + height, area.bottom));
    }
    RECT target{left, bottom - height, left + width, bottom};
    RECT bounds = target;
    if (anchor) UnionRect(&bounds, &target, anchor);
    InflateRect(&bounds, margin, margin);
    return {bounds, target};
}

} // namespace lume::notifications
