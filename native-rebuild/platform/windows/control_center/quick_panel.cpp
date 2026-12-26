// Adapted from Smooth crates/shell/src/surface.rs, overlay.rs, views/quick.rs.
// Copyright 2026 Smooth contributors, GPL-3.0-only. Ported 2026-12-26.
#include "platform/windows/control_center/quick_panel.h"
#include "platform/windows/control_center/panel_palette.h"
#include "platform/windows/control_center/system_controls.h"
#include "platform/windows/dock/dock_popup_bounds.h"
#include "platform/windows/dock/dock_sources.h"
#include "platform/windows/dock/dock_spring.h"
#include "platform/windows/dock/frame_clock.h"
#include "platform/windows/material/acrylic_background.h"
#include "platform/windows/material/glass_scope.h"
#include "platform/windows/widget_ui/layered_surface.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include "core/ui/smooth_motion.h"
#include <windowsx.h>
#include <shellapi.h>
#include <roapi.h>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>

namespace lume::platform::windows::control_center {
namespace {
constexpr UINT Frame = WM_APP + 0x71a, Results = WM_APP + 0x71b;
constexpr wchar_t ClassName[] = L"HaloDesk.QuickPanel";
constexpr UINT_PTR RefreshWifi = 0x287;
constexpr float Margin = 14.f;
using Cmd = Command;
bool SameRect(const RECT& a, const RECT& b) { return EqualRect(&a, &b) != FALSE; }
void OpenPage(const wchar_t* uri) { ShellExecuteW(nullptr, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL); }

// Only work requested by an open panel is queued. Never exchange COM pointers
// across apartments or put an owning pointer in a message to a recycled HWND.
class Backend {
    using Apply = std::function<void()>;
    using Query = std::function<Apply()>;
    struct Job { UINT_PTR generation; Target target; Query query; };
    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    std::deque<Apply> done_;
    std::thread worker_;
    UINT_PTR generation_ = 0;
    bool stopping_ = false;
    void Run(HWND hwnd) {
        const auto apartment = RoInitialize(RO_INIT_MULTITHREADED);
        for (;;) {
            Job job;
            {
                std::unique_lock lock(mutex_);
                wake_.wait(lock, [&] { return stopping_ || !jobs_.empty(); });
                if (stopping_) break;
                job = std::move(jobs_.front());
                jobs_.pop_front();
            }
            try {
                auto apply = job.query();
                std::lock_guard lock(mutex_);
                if (!stopping_ && job.generation == generation_ && apply) {
                    done_.push_back(std::move(apply));
                    PostMessageW(hwnd, Results, generation_, 0);
                }
            } catch (...) { /* The native controls remain accessible. */ }
        }
        if (SUCCEEDED(apartment)) RoUninitialize();
    }
public:
    ~Backend() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
            jobs_.clear();
        }
        wake_.notify_one();
        if (worker_.joinable()) worker_.join();
    }
    void Begin() {
        std::lock_guard lock(mutex_);
        ++generation_;
        // A later surface supersedes pending tray invocations. Preserve committed device changes.
        jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(),
            [](const Job& j) { return j.target.command == Cmd::Empty || j.target.command == Cmd::Tray; }), jobs_.end());
        done_.clear();
    }
    void Queue(HWND hwnd, Target target, Query query) {
        std::lock_guard lock(mutex_);
        if (!worker_.joinable()) worker_ = std::thread([this, hwnd] { Run(hwnd); });
        if (target.IsSlider() && !jobs_.empty() && jobs_.back().generation == generation_ && jobs_.back().target == target)
            jobs_.pop_back();
        jobs_.push_back({generation_, target, std::move(query)});
        wake_.notify_one();
    }
    void Dispatch(UINT_PTR generation) {
        for (;;) {
            Apply apply;
            {
                std::lock_guard lock(mutex_);
                if (generation != generation_ || done_.empty()) return;
                apply = std::move(done_.front());
                done_.pop_front();
            }
            apply();
        }
    }
};
}  // namespace

struct QuickPanel::Impl {
    HWND hwnd = nullptr;
    HMONITOR monitor = nullptr;
    PanelView view;
    PanelAnchor anchor;
    Action perform;
    std::unique_ptr<WidgetCanvas> canvas;
    LayeredSurface surface;
    FrameClock clock;
    std::unique_ptr<Backend> backend;
    bool open = false, reduced = false, entering = false;
    double changedAt = 0, clickAt = -1, dismissed = -1;
    unsigned dpi = 96;
    POINT origin{};
    RECT work{}, destination{};
    float width = 0, height = 0;
    smooth::Animated left, top, right, bottom, press{1.f};
    bool sliding = false, rightPress = false;
    unsigned wirelessRequest = 0;
    float paintX = 0, paintY = 0, paintZoom = 1;
    std::optional<bool> darkOverride;
    Target keyFocus;
    unsigned ownerDpi() const { return std::max(1u, anchor.dpi); }

    ~Impl() {
        Hide();
        backend.reset();
        if (hwnd) DestroyWindow(hwnd);
    }
    bool Create() {
        if (hwnd) return true;
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = Procedure;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = ClassName;
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_LAYERED, ClassName,
            L"HaloDesk 控制中心", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, wc.hInstance, this);
        if (!hwnd) return false;
        if (!window_layer::Register(hwnd, window_layer::Kind::Popup)) {
            DestroyWindow(hwnd);
            return false;
        }
        window_layer::SetAboveApplications(hwnd, true);
        backend = std::make_unique<Backend>();
        return true;
    }
    void Hide() {
        open = entering = sliding = false;
        if (backend) backend->Begin();
        clock.Pause();
        if (hwnd) {
            KillTimer(hwnd, RefreshWifi);
            if (GetCapture() == hwnd) ReleaseCapture();
            window_layer::WantHidden(hwnd);
            if (IsWindowVisible(hwnd)) ShowWindow(hwnd, SW_HIDE);
            ForgetAcrylicWindow(hwnd);
        }
        surface.Release();
        canvas.reset();
        view = {};
        perform = {};
        keyFocus = {};
        press.Set(1.f);
        clickAt = -1;
    }
    void Close(bool deactivated = false) {
        if (!open) return;
        if (deactivated) dismissed = AnimationSeconds();
        if (reduced) { Hide(); return; }
        open = false;
        entering = false;
        sliding = false;
        if (GetCapture() == hwnd) ReleaseCapture();
        KillTimer(hwnd, RefreshWifi);
        changedAt = AnimationSeconds();
        MoveTo(anchor.capsule, smooth::Retreat);
        Invalidate();
    }
    void SetStatus(const DockSnapshot& snapshot) {
        view.status = snapshot.status;
        view.networkName = snapshot.network;
        view.quiet = snapshot.quiet;
        view.awake = snapshot.awake;
    }
    bool Layout() {
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(monitor, &info)) return false;
        const LONG gap = MulDiv(6, static_cast<int>(ownerDpi()), 96);
        work = SpaceInsideDock(info.rcWork, anchor.bar, anchor.edge, gap);
        const float w = PanelView::Width, h = view.Height();
        const LONG roomX = work.right - work.left, roomY = work.bottom - work.top;
        if (roomX < 180 || roomY < 215) return false;
        dpi = std::min({ownerDpi(), static_cast<unsigned>(roomX * 96.f / (w + 2.f * Margin)),
                        static_cast<unsigned>(roomY * 96.f / (h + Margin))});
        if (!dpi) return false;
        const LONG bound = static_cast<LONG>(std::ceil(Margin * dpi / 96.f));
        work.left += bound; work.right -= bound;
        if (anchor.edge == dock::Edge::Top) work.bottom -= bound;
        else work.top += bound;
        const auto px = [&](float d) { return static_cast<LONG>(std::lround(d * dpi / 96.f)); };
        const auto r = DockPopupOrigin(work, anchor.capsule, anchor.edge, px(w), px(h));
        destination = {r.x, r.y, r.x + px(w), r.y + px(h)};
        RECT full{};
        UnionRect(&full, &destination, &anchor.capsule);
        if (open) {
            const double now = AnimationSeconds();
            RECT current{static_cast<LONG>(left.Value(now)), static_cast<LONG>(top.Value(now)),
                         static_cast<LONG>(right.Value(now)), static_cast<LONG>(bottom.Value(now))};
            UnionRect(&full, &full, &current);
        }
        const LONG guard = bound + px(12.f);
        InflateRect(&full, guard, guard);
        origin = {full.left, full.top};
        width = (full.right - full.left) * 96.f / dpi;
        height = (full.bottom - full.top) * 96.f / dpi;
        return true;
    }
    void MoveTo(RECT r, smooth::Spring spring) {
        const double now = AnimationSeconds();
        left.Go(now, static_cast<float>(r.left), spring, reduced);
        top.Go(now, static_cast<float>(r.top), spring, reduced);
        right.Go(now, static_cast<float>(r.right), spring, reduced);
        bottom.Go(now, static_cast<float>(r.bottom), spring, reduced);
    }
    void Resize() {
        if (!open || !Layout()) return;
        MoveTo(destination, smooth::Panel);
        Invalidate();
    }
    void ResetInteraction() {
        if (GetCapture() == hwnd) ReleaseCapture();
        sliding = false;
        keyFocus = view.pressed = view.hovered = view.flashing = {};
        press.Set(1.f);
        clickAt = -1;
        view.spots.clear();
    }
    void ReadSound() {
        backend->Queue(hwnd, {}, [this] {
            Devices state;
            ReadAudioDevices(state);
            return [this, data = std::move(state)]() mutable {
                if (!open) return;
                ResetInteraction();
                view.devices.output = std::move(data.output);
                view.devices.outputs = std::move(data.outputs);
                view.devices.mixer = std::move(data.mixer);
                Resize();
            };
        });
    }
    void ReadPower() {
        backend->Queue(hwnd, {}, [this] {
            auto power = ReadPowerOptions();
            return [this, data = std::move(power)]() mutable {
                if (!open) return;
                ResetInteraction();
                view.devices.power = std::move(data);
                Resize();
            };
        });
    }
    void ReadWireless() {
        const auto page = view.page;
        if (page != Page::Bluetooth && page != Page::Wifi) return;
        const auto id = ++wirelessRequest;
        view.reading = true;
        backend->Queue(hwnd, {}, [this, page, id] {
            Devices state;
            ReadRadios(state);
            if (page == Page::Wifi && state.wifi.value_or(false)) state.wireless = ReadWifiNetworks();
            if (page == Page::Bluetooth && state.bluetooth.value_or(false)) state.paired = ReadPairedDevices();
            return [this, page, id, data = std::move(state)]() mutable {
                if (!open || view.page != page || id != wirelessRequest) return;
                ResetInteraction();
                view.reading = false;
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
    void Navigate(Page page) {
        KillTimer(hwnd, RefreshWifi);
        ++wirelessRequest;
        ResetInteraction();
        view.message.clear();
        view.reading = false;
        view.page = page;
        view.scroll = 0;
        entering = !reduced;
        changedAt = AnimationSeconds();
        Resize();
        if (page == Page::Wifi || page == Page::Bluetooth) ReadWireless();
        else if (page == Page::Sound) ReadSound();
        else if (page == Page::Power) ReadPower();
    }
    void Fetch() {
        const auto screen = monitor;
        backend->Queue(hwnd, {}, [this] {
            auto tray = ReadTrayItems();
            return [this, items = std::move(tray)]() mutable {
                if (!open) return;
                ResetInteraction();
                view.devices.tray = std::move(items);
                view.loading = false;
                Resize();
            };
        });
        ReadPower();
        ReadSound();
        backend->Queue(hwnd, {}, [this] {
            Devices state;
            ReadRadios(state);
            return [this, wifi = state.wifi, bluetooth = state.bluetooth] {
                if (!open || view.reading) return;
                view.devices.wifi = wifi;
                view.devices.bluetooth = bluetooth;
                Invalidate();
            };
        });
        backend->Queue(hwnd, {}, [this, screen] {
            const auto value = ScreenBrightness(screen);
            return [this, value] {
                if (!open || !value) return;
                ResetInteraction();
                view.devices.brightness = value;
                Resize();
            };
        });
    }
    void ChangePower(Target target) {
        const bool plan = target.command == Cmd::Plan;
        if (plan ? target.index >= view.devices.power.plans.size() : target.index >= 3) return;
        const auto id = plan ? view.devices.power.plans[target.index].id : GUID{};
        backend->Queue(hwnd, target, [this, plan, id, index = target.index] {
            const bool ok = plan ? ApplyPowerPlan(id) : ApplyPowerMode(static_cast<PowerMode>(index));
            return [this, ok] {
                if (!open) return;
                if (view.page == Page::Power) view.message = ok ? L"" : L"无法切换，请检查电源设置";
                ReadPower();
            };
        });
    }
    void ChooseNetwork(Target target) {
        if (view.reading || target.index >= view.devices.wireless.networks.size()) return;
        const auto& network = view.devices.wireless.networks[target.index];
        if (!network.known && !network.connected) {
            Hide();
            OpenPage(L"ms-availablenetworks:");
            return;
        }
        view.message = network.connected ? L"正在断开…" : L"正在连接…";
        const auto id = ++wirelessRequest;
        backend->Queue(hwnd, target, [this, network, id] {
            const bool accepted = SelectWifi(network);
            return [this, accepted, id] {
                if (!open || id != wirelessRequest || view.page != Page::Wifi) return;
                view.message = accepted ? L"" : L"连接状态未改变";
                if (accepted) SetTimer(hwnd, RefreshWifi, 1400, nullptr);
                else Invalidate();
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
    bool Toggle(PanelAnchor next, const DockSnapshot& snapshot, Action action) {
        if (IsRectEmpty(&next.capsule) || !Create()) return false;
        const auto target = MonitorFromRect(&next.capsule, MONITOR_DEFAULTTONEAREST);
        if (open && monitor == target) { Close(); return true; }
        const double now = AnimationSeconds();
        if (!open && monitor == target && now - dismissed < .20) return true;
        const bool resume = canvas && !open && target == monitor && SameRect(next.capsule, anchor.capsule);
        if (!resume) Hide();
        else view = {}; // Reverse the animation, but never reuse stale device or tray targets.
        anchor = next;
        monitor = target;
        perform = std::move(action);
        BOOL motion = TRUE;
        reduced = SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &motion, 0) && !motion;
        view.theme = WindowsTheme();
        if (darkOverride) view.theme.dark = *darkOverride;
        if (!ThemeRegistryValue(L"ColorPrevalence", 0)) view.theme.accent = 0x8d7df9;
        SetStatus(snapshot);
        if (!Layout()) { Hide(); return false; }
        if (!resume) {
            canvas = std::make_unique<WidgetCanvas>();
            left.Set(static_cast<float>(anchor.capsule.left));
            top.Set(static_cast<float>(anchor.capsule.top));
            right.Set(static_cast<float>(anchor.capsule.right));
            bottom.Set(static_cast<float>(anchor.capsule.bottom));
        }
        ResetInteraction();
        open = true;
        entering = !reduced;
        changedAt = now;
        MoveTo(destination, smooth::Panel);
        backend->Begin();
        if (!Paint()) { Hide(); return false; }
        if (!open || window_layer::Suppressed(hwnd)) { Hide(); return true; }
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_SHOWWINDOW);
        SetForegroundWindow(hwnd);
        if (!IsWindowVisible(hwnd)) { Hide(); return true; }
        Fetch();
        return true;
    }
    void Invalidate() {
        if (hwnd && canvas && !clock.Running()) clock.Start(hwnd, Frame);
    }
    bool Paint() {
        if (!canvas || !hwnd) return false;
        const double now = AnimationSeconds();
        const float elapsed = static_cast<float>(now - changedAt);
        const bool moving = !left.Settled(now) || !top.Settled(now) || !right.Settled(now) || !bottom.Settled(now);
        if (!open && (!moving || elapsed > .28f)) { Hide(); return true; }
        const float opacity = open ? 1.f : std::clamp(1.f - elapsed / .26f, 0.f, 1.f);
        const float content = reduced ? 1.f : std::clamp(open ?
            (elapsed - smooth::ContentOut * .5f) / smooth::ContentIn : 1.f - elapsed / smooth::ContentOut, 0.f, 1.f);
        entering = entering && content < 1.f;
        const float k = 96.f / dpi;
        const WidgetRect frame{(left.Value(now) - origin.x) * k, (top.Value(now) - origin.y) * k,
            std::max(1.f, (right.Value(now) - left.Value(now)) * k),
            std::max(1.f, (bottom.Value(now) - top.Value(now)) * k)};
        const float radius = std::min({28.f, frame.width * .5f, frame.height * .5f});
        if (!canvas->Begin(width, height, dpi)) return false;
        for (int layer = 12; layer >= 1; --layer) {
            const float n = static_cast<float>(layer);
            canvas->Rounded({frame.x - n, frame.y + 3.f - n, frame.width + n * 2, frame.height + n * 2},
                            radius + n, 0, (13.f - n) * .0032f);
        }
        const auto& theme = view.theme;
        if (theme.transparency) PaintAcrylic(*canvas, hwnd, glass_scope::Dock, frame, radius, &origin, 0, dpi, 768);
        PaintPanelTint(*canvas, frame, radius, MakePalette(theme.dark, theme.accent), theme.transparency);
        view.press = press.Value(now);
        view.flash = reduced ? 1.f : std::clamp(static_cast<float>((now - clickAt) / smooth::Bloom), 0.f, 1.f);
        if (content > 0 && frame.width > 20 && frame.height > 20 &&
            canvas->PushClip({frame.x + 9.f, frame.y + 9.f, frame.width - 18.f, frame.height - 18.f})) {
            const float zoom = reduced || !open ? 1.f : .95f + .05f * std::min(elapsed / (smooth::ContentIn * 3), 1.f);
            const float x = frame.x + (frame.width - PanelView::Width * zoom) * .5f;
            const float y = frame.y + (frame.height - view.Height() * zoom) * .5f;
            paintX = x;
            paintY = y;
            paintZoom = zoom;
            canvas->Scale(zoom);
            canvas->Offset(x / zoom, y / zoom);
            view.Draw(*canvas, content);
            canvas->Offset(0, 0);
            canvas->Scale(1.f);
            canvas->PopClip();
        }
        const unsigned w = canvas->SurfaceWidth(), h = canvas->SurfaceHeight();
        void* pixels = surface.LockTarget(w, h);
        if (!pixels) { WidgetBitmap unused; canvas->Finish(unused); return false; }
        if (!canvas->FinishTo(pixels, w, h) ||
            !surface.PresentLocked(hwnd, &origin, static_cast<BYTE>(std::lround(opacity * 255.f)))) return false;
        if (!canvas) return true; // A monitor change can dismiss us during presentation.
        if (moving || entering || (!reduced && elapsed < smooth::ContentIn * 3) ||
            !press.Settled(now) || view.flash < 1.f) Invalidate();
        else clock.Pause();
        return true;
    }
    void Slider(Target t, int next) {
        next = std::clamp(next, 0, 100);
        if (t.command == Cmd::Volume && view.status.audioAvailable) {
            if (perform) perform(Cmd::Volume, next);
        } else if (t.command == Cmd::Brightness && view.devices.brightness) {
            if (*view.devices.brightness == next) return;
            view.devices.brightness = next;
            backend->Queue(hwnd, t, [this, screen = monitor, next] {
                const auto set = ScreenBrightness(screen, next);
                return [this, set, next] {
                    if (!open || set || view.devices.brightness != next) return;
                    view.message = L"显示器未接受亮度调节";
                    view.devices.brightness.reset();
                    Resize();
                };
            });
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
    void Invoke(Target t, bool context = false) {
        if (!open || t.IsSlider() || t.command == Cmd::Empty) return;
        const auto command = t.command;
        auto call = perform;
        const auto launch = [this](const wchar_t* uri) { Hide(); OpenPage(uri); };
        switch (command) {
        case Cmd::Tray: {
            if (t.index >= view.devices.tray.size()) return;
            const auto item = view.devices.tray[t.index];
            Hide();
            backend->Queue(hwnd, t, [item, context, call] {
                const bool ok = InvokeTrayItem(item, context);
                return [ok, call] { if (!ok && call) call(Cmd::Overflow, 0); };
            });
            return;
        }
        case Cmd::Back: Navigate(Page::Main); return;
        case Cmd::TrayPage: Navigate(Page::Tray); return;
        case Cmd::SoundPage: Navigate(Page::Sound); return;
        case Cmd::Power: Navigate(Page::Power); return;
        case Cmd::NetworkPage: Navigate(Page::Wifi); return;
        case Cmd::BluetoothPage: Navigate(Page::Bluetooth); return;
        case Cmd::Output: SelectOutput(t); break;
        case Cmd::Mode: case Cmd::Plan: ChangePower(t); break;
        case Cmd::Refresh: ReadWireless(); break;
        case Cmd::Network: ChooseNetwork(t); break;
        case Cmd::ChannelMute: MuteChannel(t); break;
        case Cmd::Mixer: ResetInteraction(); view.mixer = !view.mixer; view.scroll = 0; break;
        case Cmd::Appearance: darkOverride = view.theme.dark = !view.theme.dark; break;
        case Cmd::Bluetooth: case Cmd::Wifi: {
            auto& enabled = command == Cmd::Wifi ? view.devices.wifi : view.devices.bluetooth;
            if (!enabled) return;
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
                        Hide();
                        OpenPage(kind == RadioKind::Wifi ? L"ms-settings:network-wifi" : L"ms-settings:bluetooth");
                    }
                    Invalidate();
                };
            });
            break;
        }
        case Cmd::BluetoothSettings: launch(L"ms-settings:bluetooth"); return;
        case Cmd::WifiSettings: launch(L"ms-settings:network-wifi"); return;
        case Cmd::AudioSettings: launch(L"ms-settings:sound"); return;
        case Cmd::PowerSettings: launch(L"ms-settings:powersleep"); return;
        case Cmd::Privacy: launch(L"ms-settings:privacy-location"); return;
        case Cmd::Display: launch(L"ms-settings:display"); return;
        case Cmd::Night: launch(L"ms-settings:nightlight"); return;
        case Cmd::Cast: launch(L"ms-settings-connectabledevices:devicediscovery"); return;
        case Cmd::Accessibility: launch(L"ms-settings:easeofaccess"); return;
        case Cmd::WindowsSettings: launch(L"ms-settings:"); return;
        case Cmd::Lock: Hide(); LockWorkStation(); return;
        case Cmd::Quiet: case Cmd::StayAwake: case Cmd::Mute:
            if (call) call(command, 0);
            break;
        default:
            Hide();
            if (call) call(command, 0);
            return;
        }
        Invalidate();
    }
    std::pair<float, float> Local(POINT p) const {
        return {((p.x - origin.x) * 96.f / dpi - paintX) / paintZoom,
                ((p.y - origin.y) * 96.f / dpi - paintY) / paintZoom};
    }
    void Pointer(UINT message, POINT point) {
        if (!open || entering) return;
        const auto [x, y] = Local(point);
        const Target hit = view.Hit(x, y);
        keyFocus = {};
        if (message == WM_MOUSEMOVE) {
            if (sliding) {
                if (const auto* spot = view.Find(view.pressed)) Slider(view.pressed, spot->Percentage(x));
            }
            if (!(view.hovered == hit)) {
                view.hovered = hit;
                Invalidate();
            }
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&track);
        } else if ((message == WM_LBUTTONDOWN && hit.command != Cmd::Empty) ||
                   (message == WM_RBUTTONDOWN && hit.command == Cmd::Tray)) {
            rightPress = message == WM_RBUTTONDOWN;
            SetCapture(hwnd);
            sliding = hit.IsSlider();
            view.pressed = view.flashing = view.hovered = hit;
            clickAt = AnimationSeconds();
            view.clickX = x;
            view.clickY = y;
            press.Go(clickAt, smooth::PressScale, smooth::Feedback, reduced);
            if (sliding) {
                if (const auto* spot = view.Find(hit)) Slider(hit, spot->Percentage(x));
            }
            Invalidate();
        } else if ((rightPress ? message == WM_RBUTTONUP : message == WM_LBUTTONUP) && GetCapture() == hwnd) {
            const bool invoke = view.pressed == hit && !sliding;
            ReleaseCapture();
            if (invoke) Invoke(hit, message == WM_RBUTTONUP);
        }
    }
    void Key(WPARAM key) {
        if (key == VK_ESCAPE || key == VK_BACK) {
            if (open && view.page != Page::Main) Navigate(Page::Main);
            else if (key == VK_ESCAPE) Close();
            return;
        }
        if (open && (key == VK_PRIOR || key == VK_NEXT) && view.Scroll(key == VK_NEXT ? view.body.height : -view.body.height)) {
            ResetInteraction(); Invalidate(); return;
        }
        if (!open || entering || view.spots.empty()) return;
        const auto* spot = view.Find(keyFocus);
        if (spot && (key == VK_RETURN || key == VK_SPACE)) { Invoke(keyFocus); return; }
        if (spot && spot->target.IsSlider() && (key == VK_LEFT || key == VK_RIGHT)) {
            Slider(keyFocus, spot->value + (key == VK_RIGHT ? 2 : -2));
            return;
        }
        if (key != VK_TAB && key != VK_LEFT && key != VK_RIGHT && key != VK_DOWN && key != VK_UP) return;
        const bool prev = key == VK_UP || key == VK_LEFT || (key == VK_TAB && GetKeyState(VK_SHIFT) < 0);
        const auto count = view.spots.size();
        const auto at = spot ? static_cast<std::size_t>(spot - view.spots.data()) : prev ? 0 : count - 1;
        view.hovered = keyFocus = view.spots[(at + (prev ? count - 1 : 1)) % count].target;
        Invalidate();
    }
    static LRESULT CALLBACK Procedure(HWND window, UINT msg, WPARAM w, LPARAM l) {
        if (msg == WM_NCCREATE) {
            const auto* cs = reinterpret_cast<CREATESTRUCTW*>(l);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        }
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (!self) return DefWindowProcW(window, msg, w, l);
        switch (msg) {
        case Frame:
            self->clock.Consumed();
            if (!self->Paint()) self->Hide();
            return 0;
        case Results:
            if (self->backend) self->backend->Dispatch(w);
            return 0;
        case WM_TIMER:
            if (w != RefreshWifi) break;
            KillTimer(window, RefreshWifi);
            if (self->open && self->view.page == Page::Wifi) self->ReadWireless();
            return 0;
        case WM_ACTIVATE:
            if (LOWORD(w) == WA_INACTIVE) self->Close(true);
            return 0;
        case WM_CLOSE: case WM_CANCELMODE: case WM_DISPLAYCHANGE:
            self->Hide(); return 0;
        case WM_DPICHANGED:
            if (self->open && IsWindowVisible(window)) self->Hide();
            return 0;
        case WM_SHOWWINDOW:
            if (!w && self->open) self->Hide();
            break;
        case WM_CAPTURECHANGED:
            self->view.pressed = {};
            self->sliding = false;
            self->press.Go(AnimationSeconds(), 1.f, smooth::Bounce, self->reduced);
            self->Invalidate();
            return 0;
        case WM_MOUSELEAVE:
            self->view.hovered = {};
            self->Invalidate();
            return 0;
        case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_MOUSEMOVE: {
            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ClientToScreen(window, &pt);
            self->Pointer(msg, pt);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            const auto [x, y] = self->Local({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
            const auto hit = self->view.Hit(x, y);
            const bool up = GET_WHEEL_DELTA_WPARAM(w) > 0;
            if (!self->open || self->entering) return 0;
            if (hit.IsSlider()) {
                if (const auto* spot = self->view.Find(hit)) self->Slider(hit, spot->value + (up ? 2 : -2));
            } else if (!self->sliding && self->view.Scroll(up ? -56.f : 56.f)) {
                self->ResetInteraction();
                self->Invalidate();
            }
            return 0;
        }
        case WM_KEYDOWN: self->Key(w); return 0;
        case WM_NCHITTEST:
            // Transparent space for the shadow and spring must not intercept Dock clicks.
            if (!self->open || !self->canvas || !PtInRect(&self->destination, {GET_X_LPARAM(l), GET_Y_LPARAM(l)}))
                return HTTRANSPARENT;
            return HTCLIENT;
        case LumeAcrylicChangedMessage: self->Invalidate(); return 0;
        case WM_NCDESTROY:
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            self->hwnd = nullptr;
            break;
        }
        return DefWindowProcW(window, msg, w, l);
    }
};

QuickPanel::QuickPanel() = default;
QuickPanel::~QuickPanel() = default;
void QuickPanel::Stop() { impl_.reset(); }
void QuickPanel::Hide() {
    if (impl_ && impl_->canvas) impl_->Hide();
    else if (impl_ && impl_->backend) impl_->backend->Begin();
}
bool QuickPanel::Visible() const { return impl_ && impl_->canvas && IsWindowVisible(impl_->hwnd); }
bool QuickPanel::Contains(POINT p) const { return Visible() && PtInRect(&impl_->destination, p); }
bool QuickPanel::Toggle(PanelAnchor anchor, const DockSnapshot& snapshot, Action action) {
    if (!impl_) impl_ = std::make_unique<Impl>();
    return impl_->Toggle(anchor, snapshot, std::move(action));
}
void QuickPanel::Update(const DockSnapshot& snapshot) {
    if (!impl_ || !impl_->open) return;
    if (window_layer::Suppressed(impl_->hwnd) ||
        (AnimationSeconds() - impl_->changedAt > .2 && (IsTrayOverflowOpen() || IsQuickSettingsOpen()))) {
        Hide();
        return;
    }
    const auto& old = impl_->view.status;
    const auto& next = snapshot.status;
    if (old.audioVolume == next.audioVolume && old.audioMuted == next.audioMuted && old.audioAvailable == next.audioAvailable &&
        old.networkConnected == next.networkConnected && old.networkEthernet == next.networkEthernet &&
        old.networkWifi == next.networkWifi && old.networkSignal == next.networkSignal &&
        old.batteryAvailable == next.batteryAvailable && old.batteryPercent == next.batteryPercent &&
        old.batteryAc == next.batteryAc && old.batteryCharging == next.batteryCharging &&
        old.batteryPowerSaver == next.batteryPowerSaver && impl_->view.networkName == snapshot.network &&
        impl_->view.quiet == snapshot.quiet && impl_->view.awake == snapshot.awake) return;
    impl_->SetStatus(snapshot);
    impl_->Invalidate();
}
}  // namespace lume::platform::windows::control_center
