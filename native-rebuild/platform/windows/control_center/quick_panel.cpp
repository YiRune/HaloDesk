// Adapted from Smooth crates/shell/src/surface.rs, overlay.rs, views/quick.rs.
// Copyright 2026 Smooth contributors, GPL-3.0-only. Ported 2026-12-26.
#include "platform/windows/control_center/quick_panel.h"
#include "platform/windows/control_center/panel_shortcut_machine.h"
#include "platform/windows/control_center/system_controls.h"
#include "platform/windows/dock/dock_sources.h"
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
#include <cmath>
#include <utility>

namespace lume::platform::windows::control_center {
namespace {
constexpr UINT Frame = WM_APP + 0x71a, Results = WM_APP + 0x71b, TrayChanged = WM_APP + 0x71c;
constexpr auto ClassName = lume::window_ids::QuickPanelClass;
constexpr UINT_PTR RefreshWifi = 0x287, Settle = 0x288, TrayRefresh = 0x289, TrayScroll = 0x28a;
constexpr UINT_PTR TrayMenu = 0x28b, TrayTip = 0x28c;
constexpr UINT_PTR TrayInventory = 0x28d;
constexpr UINT_PTR StartFileSearch = 0x28e, ShellMenuGuard = 0x28f;
constexpr UINT TrayTipDelayMs = 150, TrayTipSwitchMs = 65;
constexpr UINT_PTR TileHover = 0x29e;
enum class MenuStep : unsigned { KeepWaiting, TrackOwner, WaitForExit, Clear, Close, Restore };
extern "C" MenuStep hd_tray_menu_step(HWND input, bool settled);
constexpr float Margin = 8.f;
extern "C" float hd_panel_grow(float start, float span, float target, float space, int side);
using Cmd = Command;
bool SameRect(const RECT& a, const RECT& b) { return EqualRect(&a, &b) != FALSE; }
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
}  // namespace

struct QuickPanel::Impl {
    HWND hwnd = nullptr;
    HMONITOR monitor = nullptr;
    PanelView view;
    StartPage start;
    bool pendingStartIcons = false;
    bool suppressPopupChar = false;
    bool shellMenuOpen = false;
    unsigned fileSearchSeq = 0;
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
    unsigned detailRequest = 0, brightnessRequest = 0;
    bool open = false, reduced = false, entering = false, visible = false, queued = false;
    double changedAt = 0, dismissed = -1;
    unsigned dpi = 96;
    RECT destination{};
    bool sliding = false;
    UINT releaseButton = WM_LBUTTONUP;
    POINT pressedAt{};
    int tileHoverPage = -1;
    unsigned wirelessRequest = 0;
    std::optional<bool> darkOverride;
    Target keyFocus;
    TrayCatalog tray;
    TrayDrag drag;
    bool trayPending = false, trackingMenu = false, waitingForExit = false, tipShown = false;
    std::optional<UINT_PTR> deferredResults;
    std::uint64_t lastClick = 0;
    std::uint32_t dragPlace = 0;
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
        // Restore composition for application search only. Never expose network keys to the IME.
        defaultIme = ImmAssociateContext(hwnd, nullptr);
        backend = std::make_shared<Backend>(Results);
        return true;
    }
    void EndInput() {
        // ImmNotifyIME and ReleaseCapture may synchronously dispatch more
        // messages. Stop accepting input before unwinding the composition.
        entering = pendingStartIcons = false;
        if (!std::exchange(open, false)) return;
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
        ++fileSearchSeq;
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
        start = {};
        anchor = {};
        view = {};
        lastClick = 0;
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
        ++fileSearchSeq;
        if (deactivated && anchor.entry != Page::Start) dismissed = AnimationSeconds();
        if (reduced) { Hide(); return; }
        sliding = false;
        if (GetCapture() == hwnd) ReleaseCapture();
        KillTimer(hwnd, RefreshWifi);
        KillTimer(hwnd, ShellMenuGuard);
        KillTimer(hwnd, StartFileSearch);
        backend->Begin();
        changedAt = AnimationSeconds();
        if (!surface.Present(view, geometry, true)) { Hide(); return; }
        SetTimer(hwnd, Settle, 280, nullptr);
    }
    bool RefreshClock(const DockSnapshot& snapshot, bool initial = false) {
        if (view.page != Page::Clock || (!initial && GetCapture() == hwnd)) return false;
        auto& page = view.clock;
        if (initial) {
            page.Open(anchor.todos);
            if (anchor.notifications) anchor.notifications->ShowDetails(true);
        }
        SYSTEMTIME local{};
        GetLocalTime(&local);
        bool changed = page.UpdateTime(local, anchor.todos);
        if (anchor.notifications) {
            const auto notes = anchor.notifications->Details();
            if (notes != page.notes) {
                page.notes = notes;
                changed = true;
            }
        }
        const auto now = GetTickCount64();
        if (anchor.media.read && now >= page.nextTrackRead) {
            page.nextTrackRead = now + 850;
            auto track = anchor.media.read();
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
        view.status = snapshot.status;
        view.theme.accent = view.status.usageAccent;
        view.usage = snapshot.usage;
        view.networkName = snapshot.network;
        view.quiet = snapshot.quiet;
        view.focus = snapshot.focus;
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
        geometry = {{(a.left - screen.left)/scale, (a.top - screen.top)/scale,
                     (a.right - a.left)/scale, (a.bottom - a.top)/scale},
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
    void EnterTray() {
        KillTimer(hwnd, TrayInventory);
        if (!ShowsTray()) {
            view.devices.tray.clear();
            return;
        }
        tray.RefreshExplorer();
        view.devices.tray = tray.Read(anchor.order);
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
        const auto& previous = view.devices.tray;
        if (!std::equal(previous.begin(), previous.end(), items.begin(), items.end(),
                        [](const auto& a, const auto& b) { return a.SameIdentity(b); })) {
            CancelTip();
            if (view.hovered.command == Cmd::Tray) view.hovered = {};
            if (keyFocus.command == Cmd::Tray) keyFocus = {};
        }
        view.devices.tray = std::move(items);
        Invalidate();
    }
    void CancelTip() {
        if (hwnd) KillTimer(hwnd, TrayTip);
        if (tipShown && hwnd && open && visible) SetTimer(hwnd, Settle, reduced ? 1 : 160, nullptr);
        tipShown = false;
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
    void DragTray(Target hit, POINT point, float x, float y) {
        dragPoint = point;
        if (!drag.Started()) {
            if (std::abs(point.x - pressedAt.x) < GetSystemMetricsForDpi(SM_CXDRAG, dpi) &&
                std::abs(point.y - pressedAt.y) < GetSystemMetricsForDpi(SM_CYDRAG, dpi)) return;
            lastClick = 0;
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
        if (page == Page::Main) view.RestoreTiles(anchor.quickTileOrder);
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
    void ReadBrightness() {
        const auto id = ++brightnessRequest;
        view.readingBrightness = true;
        backend->Async(hwnd, [this, screen = monitor, id] {
            const auto value = ScreenBrightness(screen);
            return [this, value, id] {
                if (!open || id != brightnessRequest) return;
                view.readingBrightness = false;
                view.devices.brightness = value;
                Invalidate();
            };
        });
    }
    void Fetch() {
        ReadBrightness();
        ReadPower();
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
        if (view.search.empty()) {
            if (hwnd) KillTimer(hwnd, StartFileSearch);
            ++fileSearchSeq;
            start.files.clear();
            start.filesQuery.clear();
        } else if (start.filesQuery != view.search) {
            if (hwnd) {
                KillTimer(hwnd, StartFileSearch);
                SetTimer(hwnd, StartFileSearch, 140, nullptr);
            }
        }
        start.Project(anchor, view);
        Invalidate();
    }
    void RefreshPopup(Target focus = {}) {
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
            const bool saved = app && !app->filePath.empty() && anchor.setDockPin &&
                               anchor.setDockPin(app->filePath, !dockPinned);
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
        const bool sameAnchor = monitor == target && SameRect(next.capsule, anchor.capsule) &&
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
        visible = true;
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_SHOWWINDOW);
        if (!open) return true;
        SetWindowPos(visual, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_SHOWWINDOW | SWP_NOACTIVATE);
        if (!open) return true;
        SetForegroundWindow(hwnd);
        if (!open) return true;
        if (!IsWindowVisible(hwnd) || !IsWindowVisible(visual)) { Hide(); return true; }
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
        if (t.command == Cmd::Volume && view.status.audioAvailable) {
            if (perform) perform(Cmd::Volume, next);
        } else if (t.command == Cmd::Brightness && view.devices.brightness) {
            if (*view.devices.brightness == next) return;
            view.devices.brightness = next;
            const auto id = ++brightnessRequest;
            backend->Queue(hwnd, t, [this, screen = monitor, next, id] {
                const auto set = ScreenBrightness(screen, next);
                return [this, set, id] {
                    if (!open || id != brightnessRequest) return;
                    view.readingBrightness = false;
                    view.devices.brightness = set;
                    if (!set) view.message = L"显示器未接受亮度调节";
                    Invalidate();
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
        case Cmd::ClockTab: page.agenda = t.index != 0; break;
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
                backend->Async(hwnd, [this, id = note->appId] {
                    const bool activated = dock_sources::ActivateNotificationApp(id);
                    return [this, activated] {
                        if (!open || view.page != Page::Clock) return;
                        if (activated) Close();
                        else InvokeClock({Cmd::NotificationCenter});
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
        if (!open || t.IsSlider() || t.command == Cmd::Empty) return;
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
            return; // Never forward stale submenu actions to the Dock.
        case Cmd::StartSearch: keyFocus = {}; SetFocus(hwnd); return;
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
        case Cmd::RetryBrightness: view.message.clear(); ReadBrightness(); break;
        case Cmd::Picker: Hide(); PickScreenColor(hwnd); return;
        case Cmd::SoundPage: Navigate(Page::Sound); return;
        case Cmd::Power: Navigate(Page::Power); return;
        case Cmd::NetworkPage: Navigate(Page::Wifi); return;
        case Cmd::BluetoothPage: Navigate(Page::Bluetooth); return;
        case Cmd::Output: SelectOutput(t); break;
        case Cmd::Mode: case Cmd::Plan: ChangePower(t); break;
        case Cmd::Network: ChooseNetwork(t); break;
        case Cmd::ChannelMute: MuteChannel(t); break;
        case Cmd::Mixer:
            ResetInteraction();
            view.mixer = !view.mixer;
            view.scroll = 0;
            if (!view.mixer && !changing) LoadControls();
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
            if (!drag.Started() && !(view.hovered == hit)) {
                view.hovered = hit;
                surface.Input(Feedback::Hover, view.Place(hit));
                const UINT delay = tipShown ? TrayTipSwitchMs : TrayTipDelayMs;
                CancelTip();
                if (open && ShowsTray() && hit.command == Cmd::Tray && !trackingMenu && GetCapture() != hwnd)
                    SetTimer(hwnd, TrayTip, delay, nullptr);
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
            if (open && view.page != anchor.entry) Navigate(anchor.entry);
            else if (key == VK_ESCAPE) Close();
            return;
        }
        if (open && (key == VK_PRIOR || key == VK_NEXT) && view.page == Page::Main && !view.mixer) {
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
            if (!self->open || !self->ShowsTray()) return 0;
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
        case organizer_icon_ipc::ContextMenuFinishedMessage:
            self->shellMenuOpen = false;
            KillTimer(window, ShellMenuGuard);
            return 0;
        case WM_TIMER:
            if (w == StartFileSearch) {
                KillTimer(window, StartFileSearch);
                if (self->open && self->view.page == Page::Start && !self->view.search.empty()) {
                    const auto seq = ++self->fileSearchSeq;
                    const auto query = self->view.search;
                    self->backend->Async(window, [self, seq, query] {
                        std::vector<StartFileResult> results;
                        try { results = SearchStartFiles(query, 18); } catch (...) {}
                        return [self, seq, query, data = std::move(results)]() mutable {
                            if (!self->open || self->view.page != Page::Start ||
                                seq != self->fileSearchSeq || self->view.search != query) return;
                            self->start.files = std::move(data);
                            self->start.filesQuery = query;
                            self->start.Project(self->anchor, self->view);
                            self->Invalidate();
                            self->LoadIcons();
                        };
                    });
                }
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
            if (w == TrayTip) {
                KillTimer(window, TrayTip);
                if (self->open && self->visible && self->ShowsTray() && !self->drag.Started() &&
                    !self->trackingMenu && GetCapture() != window && self->view.hovered.command == Cmd::Tray) {
                    if (self->surface.ShowTip(self->view, self->view.hovered)) {
                        self->tipShown = true;
                        SetTimer(window, Settle, self->reduced ? 1 : 260, nullptr);
                    }
                }
                return 0;
            }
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
            else if (LOWORD(w) == WA_INACTIVE &&
                     (self->view.page != Page::Start || reinterpret_cast<HWND>(l) != self->visual)) self->Close(true);
            return 0;
        case WM_CANCELMODE:
            if (self->view.MovingTile() && GetCapture() == window) { ReleaseCapture(); return 0; }
            [[fallthrough]];
        case WM_CLOSE: case WM_DISPLAYCHANGE:
            self->Hide(); return 0;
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
            if (self->deferredResults) {
                if (self->open) PostMessageW(window, Results, *self->deferredResults, 0);
                self->deferredResults.reset();
            }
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
            self->view.hovered = {};
            self->CancelTip();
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
                if (const auto* spot = self->view.Find(hit)) self->Slider(hit, spot->value + (up ? 2 : -2));
            } else if (!self->sliding && self->surface.Scroll(self->view, up ? -56.f : 56.f)) {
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
bool QuickPanel::StartTray() {
    if (!impl_) impl_ = std::make_unique<Impl>();
    return impl_->Create() && impl_->tray.Start(impl_->hwnd, TrayChanged);
}
void QuickPanel::StopTray() {
    if (!impl_) return;
    if (impl_->visible) impl_->Hide();
    impl_->tray.Stop();
    if (impl_->hwnd) {
        MSG stale{};
        while (PeekMessageW(&stale, impl_->hwnd, TrayChanged, TrayChanged, PM_REMOVE)) {}
    }
}
void QuickPanel::ToggleNative(const PanelAnchor& origin) {
    if (!impl_) impl_ = std::make_unique<Impl>();
    if (!impl_->Create()) return;
    // The OS may spend over a second waiting for Explorer. Serialize both
    // native flyouts off the UI thread and supersede unstarted requests.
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
bool QuickPanel::Contains(POINT p) const { return Visible() && PtInRect(&impl_->destination, p); }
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
        (AnimationSeconds() - impl_->changedAt > .2 && (IsTrayOverflowOpen() || IsQuickSettingsOpen()))) {
        Hide();
        return;
    }
    const auto& old = impl_->view.status;
    const auto& next = snapshot.status;
    const bool paletteChanged = old.usageAccent != next.usageAccent;
    if (impl_->view.page == Page::Clock) {
        if (impl_->RefreshClock(snapshot) || paletteChanged || old.time != next.time || old.date != next.date ||
            impl_->view.quiet != snapshot.quiet || impl_->view.focus != snapshot.focus) {
            impl_->SetStatus(snapshot);
            impl_->Invalidate();
        }
        return;
    }
    if (impl_->view.page == Page::Start && !paletteChanged) return;
    if (impl_->view.page == Page::Usage && impl_->view.usage.lines != snapshot.usage.lines)
        impl_->view.message.clear();
    if (!paletteChanged && old.usageRings == next.usageRings &&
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
