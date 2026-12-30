// Adapted from Smooth crates/shell/src/surface.rs, overlay.rs, views/quick.rs.
// Copyright 2026 Smooth contributors, GPL-3.0-only. Ported 2026-12-26.
#include "platform/windows/control_center/quick_panel_impl.h"
#include <winrt/Windows.System.h>

namespace lume::platform::windows::control_center {
using namespace quick_panel_internal;

namespace quick_panel_internal {
HIMC SelectInputPage(PanelView&, Page, HIMC);
}

namespace {
void OpenPage(const wchar_t* uri) { ShellExecuteW(nullptr, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL); }
}  // namespace

void QuickPanel::Impl::ReadSound() {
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

void QuickPanel::Impl::ReadPower() {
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

void QuickPanel::Impl::ReadWireless() {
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

void QuickPanel::Impl::LoadControls() {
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

void QuickPanel::Impl::InvokeControl(Target target) {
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

void QuickPanel::Impl::StopTileHover() {
    KillTimer(hwnd, TileHover);
    tileHoverPage = -1;
}

void QuickPanel::Impl::DragQuickTile(Target hit, POINT point, bool wheel) {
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

void QuickPanel::Impl::CommitTile(unsigned slot) {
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

void QuickPanel::Impl::TurnTiles(int direction) {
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

void QuickPanel::Impl::SyncUsageCountdownTimer() {
    if (!hwnd) return;
    if (open && view.page == Page::Usage) SetTimer(hwnd, UsageCountdown, UsageCountdownMs, nullptr);
    else KillTimer(hwnd, UsageCountdown);
}

void QuickPanel::Impl::Navigate(Page page) {
    updatePowerRequested = false;
    KillTimer(hwnd, RefreshWifi);
    KillTimer(hwnd, UsageCountdown);
    ++wirelessRequest;
    ++detailRequest;
    secret.reset();
    view.passwordLength.reset();
    view.options.clear();
    changing = false;
    ResetInteraction();
    view.message.clear();
    view.reading = false;
    const bool leavingStart = view.page == Page::Start;
    view.menu = {};
    view.category.clear();
    const auto inputContext = SelectInputPage(view, page, defaultIme);
    if (leavingStart && page != Page::Start) CancelComposition();
    if (leavingStart || page == Page::Start) ImmAssociateContext(hwnd, open ? inputContext : nullptr);
    view.backgroundFromMain = page == Page::Background && anchor.entry == Page::Main;
    view.sliderWheel = {};
    view.adjusting = Cmd::Empty;
    if (page == Page::Main) {
        view.RestoreTiles(anchor.quickTileOrder);
        ReadBrightness();
    }
    EnterTray();
    view.scroll = 0;
    entering = !reduced;
    changedAt = AnimationSeconds();
    Resize();
    if (page == Page::Wifi || page == Page::Bluetooth) ReadWireless();
    else if (page == Page::Sound) ReadSound();
    else if (page == Page::Power) ReadPower();
    else if (page == Page::Usage && anchor.refreshUsageCountdowns) anchor.refreshUsageCountdowns();
    LoadControls();
    SyncUsageCountdownTimer();
}

void QuickPanel::Impl::PreferDisplay() {
    if (displayChosen || screens.empty() || screens.front().internal) return;
    for (unsigned i = 0; i < screens.size(); ++i) {
        if (screens[i].monitor == monitor) { selectedScreen = i; return; }
    }
}

void QuickPanel::Impl::ShowDisplay() {
    view.displayIndex = selectedScreen;
    if (view.displayNames.size() != screens.size()) {
        view.displayNames.clear();
        for (const auto& display : screens) view.displayNames.push_back(display.name);
    }
    const auto* level = selectedScreen < levels.size() ? &levels[selectedScreen] : nullptr;
    view.devices.brightness = level ? level->value : std::nullopt;
    view.readingBrightness = level ? level->busy : discovering;
}

void QuickPanel::Impl::TransferLevel(unsigned index) {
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

void QuickPanel::Impl::ReadBrightness(bool force) {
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

void QuickPanel::Impl::ResetDisplays() {
    if (light) light->Begin(); // Reject results for reused HMONITOR handles.
    screens.clear();
    levels.clear();
    selectedScreen = 0;
    displayChosen = false;
    discovering = false;
    view.displayNames.clear();
}

void QuickPanel::Impl::Fetch() {
    ReadBrightness();
    if (!powerChecked || GetTickCount64() - powerChecked >= 15000) ReadPower();
    ReadSound();
    RefreshRadios();
    LoadControls();
}

void QuickPanel::Impl::RefreshRadios() {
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

void QuickPanel::Impl::ChangePower(Target target) {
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

void QuickPanel::Impl::CancelJoin() {
    secret.reset();
    joining = {};
    view.passwordLength.reset();
    view.message.clear();
    ResetInteraction();
    Invalidate();
}

void QuickPanel::Impl::PasswordChar(wchar_t ch) {
    if (!open || !secret) return;
    if (ch == L'\b') secret->Erase();
    else if (ch >= L' ' && (ch < 127 || ch >= 160) && !(ch >= 0xd800 && ch <= 0xdfff) && secret->value.size() < 64) secret->value.push_back(ch);
    else return;
    view.passwordLength = static_cast<unsigned>(secret->value.size());
    Invalidate();
}

void QuickPanel::Impl::Join(WifiNetwork network) {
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

const std::wstring& QuickPanel::Impl::EmptyKey() {
    static const std::wstring empty;
    return empty;
}

void QuickPanel::Impl::ChooseNetwork(Target target) {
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

void QuickPanel::Impl::PairDevice(Target target) {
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

void QuickPanel::Impl::SelectOutput(Target target) {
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

void QuickPanel::Impl::MuteChannel(Target target) {
    if (target.index >= view.devices.mixer.size()) return;
    auto& app = view.devices.mixer[target.index];
    app.muted = !app.muted;
    backend->Queue(hwnd, target, [this, id = app.id, mute = app.muted] {
        const bool ok = SetChannelMute(id, mute);
        return [this, ok] { if (!ok && open) ReadSound(); };
    });
}

void QuickPanel::Impl::ProjectStart() {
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

void QuickPanel::Impl::SearchFiles() {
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

void QuickPanel::Impl::ResumeResults() {
    if (!deferredResults || GetCapture() == hwnd || (view.page == Page::Start && view.menu.Open())) return;
    if (open) PostMessageW(hwnd, Results, *deferredResults, 0);
    deferredResults.reset();
}

void QuickPanel::Impl::RefreshPopup(Target focus) {
    ResumeResults();
    if (view.HasPopup()) CancelComposition();
    ResetInteraction();
    if (view.page == Page::Start) ImmAssociateContext(hwnd, SearchActive() ? defaultIme : nullptr);
    // Commit the new top layer and its hit map before another pointer or key can arrive.
    if (!Paint(true)) { Hide(); return; }
    if (focus.command != Cmd::Empty && view.Find(focus)) FocusTarget(focus);
}

void QuickPanel::Impl::DismissPopup(bool keyboard) {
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

void QuickPanel::Impl::OpenMenu(Target owner, std::optional<POINT> point) {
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

void QuickPanel::Impl::ChooseMenu(Target choice) {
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

void QuickPanel::Impl::LoadStart() {
    backend->Async(hwnd, [this] {
        StartCatalog catalog;
        bool ok = false;
        try { catalog = ReadStartApps(); ok = true; } catch (...) {}
        return [this, ok, data = std::move(catalog)]() mutable {
            if (!open || view.page != Page::Start) return;
            if (!ok) {
                if (start.catalog.apps.empty()) {
                    view.message = L"暂时无法读取应用列表";
                    Invalidate();
                }
                return;
            }
            if (!start.catalog.apps.empty() && SameStartCatalog(start.catalog, data)) {
                if (view.message == L"正在读取应用…") {
                    view.message.clear();
                    Invalidate();
                }
                return;
            }
            start.ReplaceCatalog(std::move(data));
            view.message = start.catalog.apps.empty() ? L"暂时无法读取应用列表" : L"";
            ProjectStart();
        };
    });
}

void QuickPanel::Impl::LoadIcons() {
    if (!open || view.page != Page::Start) return;
    if (!start.fetching) {
        const auto generation = start.CatalogGeneration();
        auto request = start.MissingIcons(view);
        if (!request.empty()) {
            backend->Async(hwnd, [this, generation, batch = std::move(request)] {
                StartPage::Icons icons;
                for (const auto& item : batch) {
                    try { icons.emplace_back(item.first, ReadStartIcon(item.second)); } catch (...) {}
                }
                return [this, generation, data = std::move(icons)]() mutable {
                    if (!open || view.page != Page::Start || start.CatalogGeneration() != generation) return;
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

void QuickPanel::Impl::LaunchApp(std::size_t slot, bool elevated) {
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

bool QuickPanel::Impl::SearchActive() const { return open && view.page == Page::Start && !view.HasPopup(); }

void QuickPanel::Impl::PasteSearch() {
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

void QuickPanel::Impl::CancelComposition() {
    highSurrogate = 0;
    if (!std::exchange(composing, false) && view.preedit.empty()) return;
    view.preedit.clear();
    if (hwnd) if (const auto imc = ImmGetContext(hwnd)) {
        ImmNotifyIME(imc, NI_COMPOSITIONSTR, CPS_CANCEL, 0);
        ImmReleaseContext(hwnd, imc);
    }
}

void QuickPanel::Impl::PositionCandidates() {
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

namespace quick_panel_internal {
bool ApplySearchComposition(PanelView& view, LPARAM flags, const std::wstring& result,
                            std::wstring pending, LONG cursor) {
    if (view.page != Page::Start || view.HasPopup()) return false;
    if (flags & GCS_COMPSTR) view.preedit = std::move(pending);
    else if ((flags & GCS_RESULTSTR) || !flags) view.preedit.clear();
    const auto length = static_cast<unsigned>(view.preedit.size());
    view.preeditCursor = cursor < 0 ? length : std::min(length, static_cast<unsigned>(cursor));
    return (flags & GCS_RESULTSTR) && StartPage::CommitText(view, result);
}
}  // namespace quick_panel_internal

bool QuickPanel::Impl::Compose(LPARAM flags) {
    const auto imc = ImmGetContext(hwnd);
    if (!imc) return false;
    const auto read = [imc](DWORD field) {
        wchar_t buffer[256]{};
        const LONG bytes = ImmGetCompositionStringW(imc, field, buffer, sizeof(buffer));
        return bytes <= 0 ? std::wstring{} :
            std::wstring(buffer, std::min<std::size_t>(bytes / sizeof(wchar_t), std::size(buffer)));
    };
    std::wstring result, pending;
    if (flags & GCS_RESULTSTR) result = read(GCS_RESULTSTR);
    if (flags & GCS_COMPSTR) pending = read(GCS_COMPSTR);
    const LONG at = ImmGetCompositionStringW(imc, GCS_CURSORPOS, nullptr, 0);
    ImmReleaseContext(hwnd, imc);
    // Consume the result once; DefWindowProc would otherwise synthesize WM_IME_CHAR as well.
    const bool committed = ApplySearchComposition(view, flags, result, std::move(pending), at);
    composing = !view.preedit.empty();
    if (committed) ProjectStart();
    else Invalidate();
    return true;
}

void QuickPanel::Impl::SearchChar(wchar_t ch) {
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

void QuickPanel::Impl::Slider(Target t, int next) {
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
    } else if (t.command == Cmd::MediaSeek) {
        auto& track = view.clock.track;
        if (!track.id.empty() && track.canSeek && track.duration > 0) {
            const double seconds = static_cast<double>(next) / 100.0 * static_cast<double>(track.duration);
            track.position = static_cast<int>(std::lround(seconds));
            if (!sliding && anchor.media.seek) {
                anchor.media.seek(track, seconds);
                view.clock.nextTrackRead = 0;
            }
        }
    }
    Invalidate();
}

void QuickPanel::Impl::RefreshCalendar(bool keyboard) {
    view.clock.Refresh(anchor.todos);
    ResetInteraction();
    if (keyboard) {
        for (std::size_t i = 0; i < view.clock.cells.size(); ++i)
            if (view.clock.cells[i].selected) keyFocus = {Cmd::CalendarPick, static_cast<unsigned>(i)};
    }
    Invalidate();
}

void QuickPanel::Impl::InvokeClock(Target t) {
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
            // Launching can deactivate the panel and invalidate Backend's UI
            // completion. Post the read action independently to the UI queue.
            auto markRead = anchor.notifications->DismissOnOpen({{note->id, note->created}});
            winrt::Windows::System::DispatcherQueue ui{nullptr};
            try { ui = winrt::Windows::System::DispatcherQueue::GetForCurrentThread(); } catch (...) {}
            backend->Async(hwnd, [this, app = note->appId, id = note->id, created = note->created,
                                  epoch = detailRequest, ui, markRead = std::move(markRead)] {
                bool activated = false;
                try { activated = dock_sources::ActivateNotificationApp(app); } catch (...) {}
                if (activated) {
                    bool posted = false;
                    try { posted = ui && ui.TryEnqueue(markRead); } catch (...) {}
                    if (!posted) markRead(); // The weak history action is thread-safe.
                }
                return [this, activated, id, created, epoch] {
                    if (!open || view.page != Page::Clock || epoch != detailRequest) return;
                    openingNote = false;
                    const auto* current = view.clock.notes ? view.clock.notes->Find(id) : nullptr;
                    if (activated) {
                        // The backend completion may run ahead of the queue.
                        // Dismiss checks snapshot identity if the queue won.
                        if (anchor.notifications && current && current->created == created) {
                            anchor.notifications->Dismiss(*view.clock.notes, current);
                            view.clock.notes = anchor.notifications->Details();
                            view.clock.failedNote.reset();
                        }
                        Close();
                        return;
                    }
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

void QuickPanel::Impl::Invoke(Target t, TrayClick click, std::optional<POINT> point) {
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
    case Cmd::ToggleUsageCard:
        if (view.usage.cards && t.index < view.usage.cards->size()) {
            const auto& card = (*view.usage.cards)[t.index];
            if (!card.details.empty()) {
                auto& exp = view.expandedUsageCards;
                const auto it = std::find(exp.begin(), exp.end(), card.id);
                if (it == exp.end()) exp.push_back(card.id);
                else exp.erase(it);
                Invalidate();
            }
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
    case Cmd::BackgroundPage: Navigate(Page::Background); return;
    case Cmd::MediaSource: {
        auto& track = view.clock.track;
        if (track.sourceCount > 1 && anchor.media.cycleSource) {
            anchor.media.cycleSource();
            view.clock.nextTrackRead = 0;
            Invalidate();
        } else if (track.canOpen && anchor.media.open) {
            const auto activate = anchor.media.open;
            const auto current = track;
            if (activate(current)) Close();
            else if (open) {
                view.clock.nextTrackRead = 0;
                view.clock.track.canOpen = false;
                Invalidate();
            }
        }
        return;
    }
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

}  // namespace lume::platform::windows::control_center
