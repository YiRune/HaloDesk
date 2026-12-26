// Adapted from Smooth crates/shell/src/surface.rs, overlay.rs, views/quick.rs.
// Copyright 2026 Smooth contributors, GPL-3.0-only. Ported 2026-12-26.
#include "platform/windows/control_center/quick_panel.h"
#include "platform/windows/control_center/system_controls.h"
#include "platform/windows/dock/dock_sources.h"
#include "platform/windows/dock/dock_spring.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include "platform/windows/control_center/panel_picker.h"
#include <dwmapi.h>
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
constexpr UINT Frame = WM_APP + 0x71a, Results = WM_APP + 0x71b, TrayChanged = WM_APP + 0x71c;
constexpr wchar_t ClassName[] = L"HaloDesk.QuickPanel";
constexpr UINT_PTR RefreshWifi = 0x287, Settle = 0x288, TrayRefresh = 0x289, TrayScroll = 0x28a;
constexpr UINT_PTR TrayMenu = 0x28b;
enum class MenuStep : unsigned { KeepWaiting, TrackOwner, WaitForExit, Clear, Close, Restore };
extern "C" MenuStep hd_tray_menu_step(HWND input, bool settled);
constexpr float Margin = 6.f;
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
            } catch (...) { /* An unavailable device must not stop other queued reads. */ }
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
        // A later surface supersedes pending reads. Preserve committed device changes.
        jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(),
            [](const Job& j) { return j.target.command == Cmd::Empty; }), jobs_.end());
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
    SmoothSurface surface;
    HWND visual = nullptr;
    PanelGeometry geometry{};
    std::unique_ptr<Backend> backend;
    bool open = false, reduced = false, entering = false, visible = false, queued = false;
    double changedAt = 0, dismissed = -1;
    unsigned dpi = 96;
    RECT destination{};
    bool sliding = false;
    UINT releaseButton = WM_LBUTTONUP;
    POINT pressedAt{};
    unsigned wirelessRequest = 0;
    std::optional<bool> darkOverride;
    Target keyFocus;
    TrayCatalog tray;
    TrayDrag drag;
    bool trayPending = false, trackingMenu = false, waitingForExit = false;
    std::optional<UINT_PTR> deferredResults;
    std::uint64_t lastClick = 0;
    ULONGLONG clickedAt = 0;
    float scrollStep = 0;
    POINT dragPoint{};
    unsigned ownerDpi() const { return std::max(1u, anchor.dpi); }

    ~Impl() {
        tray.Stop();
        Hide();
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
        backend = std::make_unique<Backend>();
        return true;
    }
    void Hide() {
        const bool restore = visible;
        drag.Finish(view.devices.tray, false);
        scrollStep = 0;
        open = entering = sliding = visible = queued = false;
        deferredResults.reset();
        if (backend) backend->Begin();
        if (hwnd) {
            KillTimer(hwnd, RefreshWifi);
            KillTimer(hwnd, Settle);
            KillTimer(hwnd, TrayRefresh);
            KillTimer(hwnd, TrayScroll);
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
        anchor = {};
        view = {};
        lastClick = 0;
        perform = {};
        keyFocus = {};
    }
    void Close(bool deactivated = false) {
        if (!open) return;
        EndTrayMenu();
        if (deactivated) dismissed = AnimationSeconds();
        if (reduced) { Hide(); return; }
        open = entering = sliding = false;
        if (GetCapture() == hwnd) ReleaseCapture();
        KillTimer(hwnd, RefreshWifi);
        backend->Begin();
        changedAt = AnimationSeconds();
        if (!surface.Present(view, geometry, true)) { Hide(); return; }
        SetTimer(hwnd, Settle, 280, nullptr);
    }
    void SetStatus(const DockSnapshot& snapshot) {
        view.status = snapshot.status;
        view.networkName = snapshot.network;
        view.quiet = snapshot.quiet;
        view.focus = snapshot.focus;
    }
    bool Layout() {
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(monitor, &info)) return false;
        const RECT screen = info.rcMonitor;
        const LONG roomX = screen.right - screen.left, roomY = screen.bottom - screen.top;
        const float w = PanelView::Width, h = view.Height();
        if (roomX < 180 || roomY < 215 || h <= 0) return false;
        dpi = std::min({ownerDpi(), static_cast<unsigned>(roomX * 96.f / (w + 2.f * Margin)),
                        static_cast<unsigned>(roomY * 96.f / (h + 2.f * Margin))});
        if (!dpi) return false;
        const float scale = dpi / 96.f;
        auto px = [=](float d) { return static_cast<LONG>(std::lround(d * scale)); };
        const auto& a = anchor.capsule;
        const auto edge = anchor.edge;
        const float ax = edge == dock::Edge::Left ? 0.f : edge == dock::Edge::Right ? 1.f : .5f;
        const float ay = edge == dock::Edge::Top ? 0.f : edge == dock::Edge::Bottom ? 1.f : .5f;
        // The outer edge stays on the capsule. Only shift inward to stay on this screen.
        const LONG x = std::clamp(a.left + static_cast<LONG>(std::lround((a.right-a.left-px(w))*ax)),
                                  screen.left + px(Margin), screen.right - px(Margin) - px(w));
        const LONG y = std::clamp(a.top + static_cast<LONG>(std::lround((a.bottom-a.top-px(h))*ay)),
                                  screen.top + px(Margin), screen.bottom - px(Margin) - px(h));
        const RECT next{x, y, x + px(w), y + px(h)};
        geometry = {{(a.left - screen.left)/scale, (a.top - screen.top)/scale,
                     (a.right - a.left)/scale, (a.bottom - a.top)/scale},
                    {(x - screen.left)/scale, (y - screen.top)/scale, w, h},
                    static_cast<float>(roomX), static_cast<float>(roomY), scale, ax, ay, reduced};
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
        sliding = false;
        keyFocus = view.pressed = view.hovered = {};
        view.spots.clear();
    }
    bool ShowsTray() const {
        return view.page == Page::Main || view.page == Page::Background || view.page == Page::Tray;
    }
    void RefreshTray() {
        if (!open || !ShowsTray() || GetCapture() == hwnd) return;
        trayPending = false;
        KillTimer(hwnd, TrayRefresh);
        auto items = tray.Read(anchor.order);
        const auto& previous = view.devices.tray;
        if (!std::equal(previous.begin(), previous.end(), items.begin(), items.end(),
                        [](const auto& a, const auto& b) { return a.SameIdentity(b); })) {
            if (view.hovered.command == Cmd::Tray) view.hovered = {};
            if (keyFocus.command == Cmd::Tray) keyFocus = {};
        }
        view.devices.tray = std::move(items);
        Invalidate();
    }
    void EndTrayMenu() {
        if (trackingMenu) KillTimer(hwnd, TrayMenu);
        trackingMenu = waitingForExit = false;
    }
    void CheckTrayMenu(bool settled) {
        if (!trackingMenu || !open) return;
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
    void ClickTray(std::size_t index, TrayClick click, POINT point) {
        if (index >= view.devices.tray.size()) return;
        const auto& item = view.devices.tray[index];
        const auto now = GetTickCount64();
        if (click == TrayClick::Left && lastClick == item.registration && now - clickedAt < GetDoubleClickTime())
            click = TrayClick::Double;
        lastClick = click == TrayClick::Left ? item.registration : 0;
        clickedAt = now;
        EndTrayMenu();
        if (click == TrayClick::Right) {
            trackingMenu = true;
            SetTimer(hwnd, TrayMenu, 500, nullptr);
        }
        if (!tray.Invoke(item, click, point) && open) {
            EndTrayMenu();
            RefreshTray();
        }
    }
    void DragTray(Target hit, POINT point, float y) {
        dragPoint = point;
        if (!drag.Started()) {
            if (std::abs(point.x - pressedAt.x) < GetSystemMetricsForDpi(SM_CXDRAG, dpi) &&
                std::abs(point.y - pressedAt.y) < GetSystemMetricsForDpi(SM_CYDRAG, dpi)) return;
            lastClick = 0;
            drag.Begin(view.devices.tray, view.pressed.index);
            surface.Input(Feedback::Release);
        }
        if (hit.command == Cmd::Tray && drag.Preview(view.devices.tray, hit.index)) Invalidate();
        const auto& body = view.body;
        float step = 0;
        if (view.page == Page::Tray && view.scrollLimit > 0) {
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
        Invalidate();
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
        if (ShowsTray()) {
            view.devices.tray = tray.Read(anchor.order);
            trayPending = false;
        }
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
        ReadPower();
        ReadSound();
        backend->Queue(hwnd, {}, [this] {
            Devices state;
            ReadRadios(state);
            if (state.bluetooth.value_or(false)) state.paired = ReadPairedDevices();
            return [this, data = std::move(state)]() mutable {
                if (!open || view.reading) return;
                view.devices.wifi = data.wifi;
                view.devices.bluetooth = data.bluetooth;
                view.devices.paired = std::move(data.paired);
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
        const Page page = next.background ? Page::Background : Page::Main;
        if (open && monitor == target) {
            if (view.page != page && anchor.background != next.background) {
                anchor.background = next.background;
                Navigate(page);
                if (page == Page::Main) Fetch();
            } else Close();
            return true;
        }
        const double now = AnimationSeconds();
        if (!open && monitor == target && now - dismissed < .20 && anchor.background == next.background) return true;
        const bool resume = visible && target == monitor && SameRect(next.capsule, anchor.capsule);
        if (!resume) Hide();
        else view = {};
        anchor = std::move(next);
        monitor = target;
        perform = std::move(action);
        BOOL motion = TRUE;
        reduced = SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &motion, 0) && !motion;
        view.theme = WindowsTheme();
        if (darkOverride) view.theme.dark = *darkOverride;
        if (!ThemeRegistryValue(L"ColorPrevalence", 0)) view.theme.accent = 0x8d7df9;
        view.page = page;
        view.layout = anchor.layout;
        view.devices.tray = tray.Read(anchor.order);
        trayPending = false;
        SetStatus(snapshot);
        open = true;
        entering = !reduced;
        changedAt = now;
        backend->Begin();
        if (!surface.Attach(visual) || !Layout()) { Hide(); return false; }
        if (!open || window_layer::Suppressed(hwnd)) { Hide(); return true; }
        visible = true;
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_SHOWWINDOW);
        SetWindowPos(visual, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_SHOWWINDOW | SWP_NOACTIVATE);
        changedAt = AnimationSeconds();
        if (!Paint(true)) { Hide(); return false; }
        SetForegroundWindow(hwnd);
        if (!IsWindowVisible(hwnd) || !IsWindowVisible(visual)) { Hide(); return true; }
        if (!resume && anchor.expanded) anchor.expanded(true);
        if (page == Page::Main) Fetch();
        return true;
    }
    void Invalidate() {
        if (open && !queued) queued = PostMessageW(hwnd, Frame, 0, 0) != FALSE;
    }
    bool Paint(bool arranged = false) {
        queued = false;
        if (!open) return true;
        if ((!arranged && !Layout()) || !open || !surface.Present(view, geometry)) return false;
        if (keyFocus.command != Cmd::Empty) surface.Input(Feedback::Focus, view.Place(keyFocus));
        else if (view.hovered.command != Cmd::Empty) surface.Input(Feedback::Hover, view.Place(view.hovered));
        const auto remaining = std::max(0., .145 - (AnimationSeconds() - changedAt));
        if (remaining <= 0.) entering = false;
        SetTimer(hwnd, Settle, entering ? static_cast<UINT>(remaining * 1000.) + 1 : 420, nullptr);
        return true;
    }
    void SettleMotion() {
        KillTimer(hwnd, Settle);
        entering = false;
        if (!visible) return;
        WidgetRect current;
        const int moving = surface.Tick(current);
        if (moving < 0) { Hide(); return; }
        if (!open && (!moving || AnimationSeconds() - changedAt > .65)) { Hide(); return; }
        if (moving) SetTimer(hwnd, Settle, open ? 260 : 45, nullptr);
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
    void Invoke(Target t, TrayClick click = TrayClick::Left, std::optional<POINT> point = std::nullopt) {
        if (!open || t.IsSlider() || t.command == Cmd::Empty) return;
        const auto command = t.command;
        auto call = perform;
        const auto launch = [this](const wchar_t* uri) { Hide(); OpenPage(uri); };
        switch (command) {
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
        case Cmd::Back: Navigate(anchor.background ? Page::Background : Page::Main); return;
        case Cmd::Screenshot: launch(L"ms-screenclip:"); return;
        case Cmd::Picker: Hide(); PickScreenColor(hwnd); return;
        case Cmd::TrayPage: Navigate(Page::Tray); return;
        case Cmd::SoundPage: Navigate(Page::Sound); return;
        case Cmd::Power: Navigate(Page::Power); return;
        case Cmd::NetworkPage: Navigate(Page::Wifi); return;
        case Cmd::BluetoothPage: Navigate(Page::Bluetooth); return;
        case Cmd::Output: SelectOutput(t); break;
        case Cmd::Mode: case Cmd::Plan: ChangePower(t); break;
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
        case Cmd::WifiSettings: launch(view.page == Page::Main ? L"ms-settings:network" : L"ms-settings:network-wifi"); return;
        case Cmd::AudioSettings: launch(L"ms-settings:sound"); return;
        case Cmd::PowerSettings: launch(L"ms-settings:powersleep"); return;
        case Cmd::Privacy: launch(L"ms-settings:privacy-location"); return;
        case Cmd::Night: launch(L"ms-settings:nightlight"); return;
        case Cmd::Cast: launch(L"ms-settings-connectabledevices:devicediscovery"); return;
        case Cmd::Accessibility: launch(L"ms-settings:easeofaccess"); return;
        case Cmd::Lock: Hide(); LockWorkStation(); return;
        case Cmd::Quiet: case Cmd::Focus: case Cmd::Mute:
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
        return {(p.x - destination.left) * 96.f / dpi, (p.y - destination.top) * 96.f / dpi};
    }
    void Pointer(UINT message, POINT point) {
        if (!open || (entering && AnimationSeconds() - changedAt < .145)) return;
        auto [x, y] = Local(point);
        const Target hit = surface.Hit(x, y);
        keyFocus = {};
        if (message == WM_MOUSEMOVE) {
            if (GetCapture() == hwnd && view.pressed.command == Cmd::Tray && releaseButton == WM_LBUTTONUP)
                DragTray(hit, point, y);
            if (sliding) {
                if (const auto* spot = view.Find(view.pressed)) Slider(view.pressed, spot->Percentage(x));
            }
            if (!(view.hovered == hit)) {
                view.hovered = hit;
                surface.Input(Feedback::Hover, view.Place(hit));
            }
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&track);
        } else if ((message == WM_LBUTTONDOWN && hit.command != Cmd::Empty) ||
                   ((message == WM_RBUTTONDOWN || message == WM_MBUTTONDOWN) && hit.command == Cmd::Tray)) {
            if (GetCapture() == hwnd) return;
            releaseButton = message == WM_RBUTTONDOWN ? WM_RBUTTONUP : message == WM_MBUTTONDOWN ? WM_MBUTTONUP : WM_LBUTTONUP;
            pressedAt = point;
            SetCapture(hwnd);
            sliding = hit.IsSlider();
            view.pressed = view.hovered = hit;
            surface.Input(Feedback::Press, view.Place(hit), x, y);
            SetTimer(hwnd, Settle, 500, nullptr);
            if (sliding) {
                if (const auto* spot = view.Find(hit)) Slider(hit, spot->Percentage(x));
            }
        } else if (message == releaseButton && GetCapture() == hwnd) {
            const bool invoke = view.pressed == hit && !sliding && !drag.Started();
            if (drag.Started()) DropTray(hit, x, y);
            ReleaseCapture();
            if (invoke) Invoke(hit, message == WM_RBUTTONUP ? TrayClick::Right :
                                    message == WM_MBUTTONUP ? TrayClick::Middle : TrayClick::Left, point);
        }
    }
    void Key(WPARAM key) {
        if (GetCapture() == hwnd) {
            if (key == VK_ESCAPE) ReleaseCapture();
            return;
        }
        if (key == VK_ESCAPE || key == VK_BACK) {
            if (open && view.page != Page::Main && view.page != Page::Background) Navigate(anchor.background ? Page::Background : Page::Main);
            else if (key == VK_ESCAPE) Close();
            return;
        }
        if (open && (key == VK_PRIOR || key == VK_NEXT) && surface.Scroll(view, key == VK_NEXT ? view.body.height : -view.body.height)) {
            keyFocus = view.hovered = {};
            surface.Input(Feedback::Hover);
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
        const bool prev = key == VK_UP || key == VK_LEFT || (key == VK_TAB && GetKeyState(VK_SHIFT) < 0);
        const auto count = view.spots.size();
        const auto at = spot ? static_cast<std::size_t>(spot - view.spots.data()) : prev ? 0 : count - 1;
        view.hovered = keyFocus = view.spots[(at + (prev ? count - 1 : 1)) % count].target;
        surface.Input(Feedback::Focus, view.Place(keyFocus));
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
            self->trayPending = true;
            if (self->open && self->ShowsTray()) SetTimer(window, TrayRefresh, 32, nullptr);
            return 0;
        case Frame:
            if (!self->Paint()) self->Hide();
            return 0;
        case Results:
            // Initial device queries can change the height and hit map.
            // Keep the layout stable until the pointer gesture has finished.
            if (GetCapture() == window) self->deferredResults = w;
            else if (self->backend) self->backend->Dispatch(w);
            return 0;
        case WM_TIMER:
            if (w == TrayMenu) { self->CheckTrayMenu(true); return 0; }
            if (w == TrayRefresh) {
                KillTimer(window, TrayRefresh);
                self->RefreshTray();
                return 0;
            }
            if (w == TrayScroll) {
                if (self->drag.Started() && GetCapture() == window && self->surface.Scroll(self->view, self->scrollStep)) {
                    auto [x, y] = self->Local(self->dragPoint);
                    const auto hit = self->surface.Hit(x, y);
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
            else if (LOWORD(w) == WA_INACTIVE) self->Close(true);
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
            KillTimer(window, TrayScroll);
            if (self->deferredResults) {
                if (self->open) PostMessageW(window, Results, *self->deferredResults, 0);
                self->deferredResults.reset();
            }
            if (self->trayPending && self->open && self->ShowsTray()) SetTimer(window, TrayRefresh, 32, nullptr);
            self->scrollStep = 0;
            if (self->drag.Started()) {
                self->drag.Finish(self->view.devices.tray, false);
                self->Invalidate();
            }
            self->view.pressed = {};
            self->sliding = false;
            self->surface.Input(Feedback::Release);
            return 0;
        case WM_MOUSELEAVE:
            self->view.hovered = {};
            self->surface.Input(Feedback::Hover);
            return 0;
        case WM_MBUTTONDOWN: case WM_MBUTTONUP:
        case WM_LBUTTONDOWN: case WM_LBUTTONUP: case WM_RBUTTONDOWN: case WM_RBUTTONUP: case WM_MOUSEMOVE: {
            POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ClientToScreen(window, &pt);
            self->Pointer(msg, pt);
            return 0;
        }
        case WM_MOUSEWHEEL: {
            auto [x, y] = self->Local({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
            const auto hit = self->surface.Hit(x, y);
            const bool up = GET_WHEEL_DELTA_WPARAM(w) > 0;
            if (!self->open || self->entering) return 0;
            if (hit.IsSlider()) {
                if (const auto* spot = self->view.Find(hit)) self->Slider(hit, spot->value + (up ? 2 : -2));
            } else if (!self->sliding && self->surface.Scroll(self->view, up ? -56.f : 56.f)) {
                self->keyFocus = self->view.hovered = {};
                self->surface.Input(Feedback::Hover);
            }
            return 0;
        }
        case WM_KEYDOWN: self->Key(w); return 0;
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
bool QuickPanel::StartTray() {
    if (!impl_) impl_ = std::make_unique<Impl>();
    return impl_->Create() && impl_->tray.Start(impl_->hwnd, TrayChanged);
}
std::shared_ptr<const WidgetBitmap> QuickPanel::StatusImage(const DockSystemTrayStatus& status,
                                                          const DockStatusLayout& layout) {
    if (!impl_) impl_ = std::make_unique<Impl>();
    if (!impl_->Create() || !impl_->surface.Attach(impl_->visual)) return {};
    PanelView idle;
    idle.status = status;
    idle.layout = layout;
    idle.networkName = status.network;
    idle.theme.dark = !status.lightTheme;
    return impl_->surface.StatusImage(idle);
}
QuickPanel::~QuickPanel() = default;
void QuickPanel::Stop() { impl_.reset(); }
void QuickPanel::Hide() {
    if (impl_ && impl_->visible) impl_->Hide();
    else if (impl_ && impl_->backend) impl_->backend->Begin();
}
bool QuickPanel::Visible() const { return impl_ && impl_->visible && IsWindowVisible(impl_->hwnd); }
bool QuickPanel::Contains(POINT p) const { return Visible() && PtInRect(&impl_->destination, p); }
bool QuickPanel::Toggle(PanelAnchor anchor, const DockSnapshot& snapshot, Action action) {
    if (!impl_) impl_ = std::make_unique<Impl>();
    return impl_->Toggle(anchor, snapshot, std::move(action));
}
void QuickPanel::Update(const DockSnapshot& snapshot) {
    if (!impl_ || !impl_->open) return;
    impl_->CheckTrayMenu(false);
    if (!impl_->open) return;
    if (window_layer::Suppressed(impl_->hwnd) ||
        (AnimationSeconds() - impl_->changedAt > .2 && (IsTrayOverflowOpen() || IsQuickSettingsOpen()))) {
        Hide();
        return;
    }
    const auto& old = impl_->view.status;
    const auto& next = snapshot.status;
    if (old.time == next.time && old.date == next.date && old.input == next.input &&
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
