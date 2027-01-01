#include "apps/shell/dock_session_impl.h"

namespace lume::shell::dock_session_internal {
using namespace platform::windows;
void RevealPath(const std::string& path) {
    PIDLIST_ABSOLUTE item = ILCreateFromPathW(OrganizerWide(path).c_str());
    if (!item) return;
    SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
    ILFree(item);
}
}  // namespace lume::shell::dock_session_internal

namespace lume::shell {
using namespace platform::windows;
using namespace dock_session_internal;
namespace {
bool CopyUtf8ToClipboard(HWND owner, const std::string& utf8) {
    const std::wstring wide = OrganizerWide(utf8);
    if (wide.empty()) return false;
    if (!OpenClipboard(owner)) return false;
    EmptyClipboard();
    const std::size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) { CloseClipboard(); return false; }
    if (void* dst = GlobalLock(mem)) {
        std::memcpy(dst, wide.c_str(), bytes);
        GlobalUnlock(mem);
    }
    const bool ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
    if (!ok) GlobalFree(mem);
    CloseClipboard();
    return ok;
}
bool HasAppDropExtension(std::string_view path) {
    const auto dot = path.find_last_of('.');
    if (dot == std::string_view::npos) return false;
    std::string ext(path.substr(dot));
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".exe" || ext == ".lnk" || ext == ".bat" || ext == ".cmd";
}
}  // namespace

bool DockSession::Impl::SameRunningApps(const std::vector<dock::RunningApp>& a, const std::vector<dock::RunningApp>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].executable != b[i].executable || a[i].name != b[i].name ||
            a[i].asWindows != b[i].asWindows || a[i].frontWindow != b[i].frontWindow ||
            a[i].frontProcess != b[i].frontProcess || a[i].otherWindows != b[i].otherWindows ||
            a[i].progressState != b[i].progressState ||
            std::abs(a[i].progress - b[i].progress) >= 0.005f) return false;
    }
    return true;
}

void DockSession::Impl::StartTelemetryWorker() {
    if (options.verification || !helper) return;
    StopTelemetryWorker();
    auto state = std::make_shared<TelemetryShared>();
    state->target = helper;
    state->imeTarget.Select(lastExternalForeground);
    state->paused = gameIdle;
    state->windowEvents = hook && minimizeHook && foregroundHook && shellHookWindow;
    state->wantAudio = prefs.showStatusCapsule && prefs.showStatusVolume;
    state->wantBattery = prefs.showStatusCapsule && prefs.showStatusBattery;
    state->wantNetwork = prefs.showStatusCapsule && prefs.showStatusNetwork;
    state->wantIme = prefs.showStatusCapsule && prefs.showImeIndicator;
    telemetryState = state;
    try {
        telemetryThread = std::thread([state] {
            const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            const bool needUninit = SUCCEEDED(hr);
            ULONGLONG lastTheme = 0, lastAudio = 0, lastBattery = 0, lastNetwork = 0, lastTray = 0;
            DockRecycleSample recycle;
            DockRecycleLinks recycleLinks;
            ULONGLONG lastIme = 0;
            DockRunningRefresh runningRefresh;
            dock_sources::RunningWindowWatch windowWatch;
            RunningSnapshot lastPublished;
            for (;;) {
                bool wantAudio = true, wantBattery = true, wantNetwork = true, wantIme = true;
                bool forceWake = false, forceIme = false, forceRunning = false, forceBattery = false;
                bool readDesktop = false, doTray = false, paused = false, reloadLinks = false;
                std::optional<std::vector<std::wstring>> candidates;
                bool doMuteToggle = false;
                int volumeDelta = 0, desiredVolume = -1;
                HWND target = nullptr;
                DockImeTarget<HWND>::Ticket imeTicket;
                {
                    std::unique_lock lock(state->mutex);
                    if (state->stop) break;
                    if (state->paused) {
                        state->cv.wait(lock, [&] {
                            return state->stop || !state->paused || state->HasAudioCommand();
                        });
                        if (state->stop) break;
                        forceWake = !state->paused;
                    } else if (lastTheme != 0) {
                        const auto waitMs = std::chrono::milliseconds(
                            DockTelemetryDelay(state->wantIme, state->imeTarget.Capture().window != nullptr));
                        state->cv.wait_for(lock, waitMs, [&] {
                            return state->stop || state->paused || state->wakeNow || state->wakeIme ||
                                   state->wakeRunning || state->requestDesktop || state->HasAudioCommand() ||
                                   state->wakeBattery || state->demand.Pending();
                        });
                        if (state->stop) break;
                        if (state->paused && !state->HasAudioCommand()) continue;
                    }
                    forceWake |= std::exchange(state->wakeNow, false);
                    forceIme = std::exchange(state->wakeIme, false);
                    forceRunning = std::exchange(state->wakeRunning, false);
                    paused = state->paused;
                    if (!paused) {
                        forceBattery = std::exchange(state->wakeBattery, false);
                        readDesktop = std::exchange(state->requestDesktop, false);
                        auto& demand = state->demand;
                        doTray = demand.TakeTray(GetTickCount64(), lastTray, forceWake);
                        reloadLinks = std::exchange(demand.reloadLinks, false);
                        candidates = demand.TakeIcons();
                    }
                    doMuteToggle = std::exchange(state->pendingMuteToggle, false);
                    volumeDelta = std::exchange(state->pendingVolumeDelta, 0);
                    desiredVolume = std::exchange(state->desiredVolume, -1);
                    wantAudio = state->wantAudio;
                    wantBattery = state->wantBattery;
                    wantNetwork = state->wantNetwork;
                    wantIme = state->wantIme;
                    target = state->target;
                    imeTicket = state->imeTarget.Capture();
                }
                const auto now = GetTickCount64();
                bool anyChanged = false;
                bool batteryAvailChanged = false;
                bool trayChanged = false;
                bool runningChanged = false;

                // Process user audio commands FIRST on this single MTA worker so the UI STA
                // thread never calls MMDeviceEnumerator/IAudioEndpointVolume synchronously.
                dock_sources::LiveAudioStatus nextAudio;
                bool doAudio = false;
                if (desiredVolume >= 0) {
                    if (const auto updated = dock_sources::SetLiveVolume(desiredVolume + volumeDelta)) {
                        nextAudio = *updated;
                        doAudio = true;
                        lastAudio = now;
                    }
                } else if (volumeDelta != 0) {
                    if (const auto updated = dock_sources::AdjustLiveVolume(volumeDelta)) {
                        nextAudio = *updated;
                        doAudio = true;
                        lastAudio = now;
                    }
                }
                if (doMuteToggle) {
                    if (const auto updated = dock_sources::ToggleLiveMute()) {
                        nextAudio = *updated;
                        doAudio = true;
                        lastAudio = now;
                    }
                }
                // A queued user command can finish after suspension. It must not
                // initiate polling, even if the device disappeared meanwhile.
                if (paused || (doAudio && !forceWake && !forceIme && !forceRunning && !readDesktop &&
                    !forceBattery && !candidates && !doTray && lastTheme != 0)) {
                    if (!doAudio) continue;
                    {
                        std::lock_guard lock(state->mutex);
                        if (state->stop) break;
                        state->audio = nextAudio;
                    }
                    if (target && IsWindow(target)) PostMessageW(target, TelemetryUpdated, 0, 0);
                    continue;
                }

                dock_sources::ImeStatus nextIme;
                const bool doIme = wantIme && imeTicket.window && IsWindow(imeTicket.window) &&
                    (forceWake || forceIme || !lastIme || now - lastIme >= 300ULL);
                if (doIme) {
                    nextIme = dock_sources::ReadForegroundImeStatus(imeTicket.window);
                    lastIme = now;
                }

                if (runningRefresh.Due(now, forceWake || forceRunning, state->windowEvents,
                                       [&] { return windowWatch.Unchanged(); })) {
                    auto nextRunning = dock_sources::RunningApps(state->windowEvents ? &windowWatch : nullptr);
                    if (!lastPublished || !SameRunningApps(*lastPublished, nextRunning)) {
                        lastPublished = std::make_shared<const std::vector<dock::RunningApp>>(std::move(nextRunning));
                        runningChanged = true;
                    }
                    runningRefresh.Published(runningChanged);
                }

                bool nextLight = false;
                bool doTheme = forceWake || !lastTheme || now - lastTheme >= 2000ULL;
                if (doTheme) { nextLight = dock_sources::SystemUsesLightTheme(); lastTheme = now; }

                if (!doAudio && wantAudio && (forceWake || !lastAudio || now - lastAudio >= 1000ULL)) {
                    nextAudio = dock_sources::ReadLiveAudio();
                    doAudio = true;
                    lastAudio = now;
                }

                dock_sources::LiveBatteryStatus nextBattery;
                bool doBattery = wantBattery && (forceWake || forceBattery || !lastBattery || now - lastBattery >= 3000ULL);
                if (doBattery) { nextBattery = dock_sources::ReadLiveBattery(); lastBattery = now; }

                dock_sources::LiveNetworkStatus nextNetwork;
                bool doNetwork = wantNetwork && (forceWake || !lastNetwork || now - lastNetwork >= 6000ULL);
                if (doNetwork) { nextNetwork = dock_sources::ReadLiveNetwork(); lastNetwork = now; }

                dock_sources::TrayAppPresence nextTray;
                if (doTray) { nextTray = dock_sources::ReadTrayAppPresence(); lastTray = now; }
                // Resolve shortcuts only when the icon viewport changes, never on the UI thread.
                if (!paused && recycleLinks.Update(now, candidates, reloadLinks, dock_sources::IsRecycleBinIcon))
                    recycle = {};
                const bool recycleChanged = recycle.Due(!paused && !recycleLinks.icons.empty(), now, forceWake) &&
                    recycle.Publish(now, dock_sources::IsRecycleBinEmpty());

                {
                    std::lock_guard lock(state->mutex);
                    if (state->stop) break;
                    if (!state->ready) { state->ready = true; anyChanged = true; }
                    if (doIme) {
                        const bool changed = state->ime.isChinese != nextIme.isChinese ||
                            state->ime.capsLock != nextIme.capsLock ||
                            state->ime.imeBadge != nextIme.imeBadge ||
                            state->ime.shortLabel != nextIme.shortLabel ||
                            state->ime.fullLabel != nextIme.fullLabel;
                        if (state->imeTarget.Publish(imeTicket, changed)) {
                            state->ime = std::move(nextIme);
                            anyChanged = true;
                        }
                    }
                    if (runningChanged) state->runningApps = lastPublished;
                    if (recycleChanged && state->demand.recycleDirty) {
                        // A viewport change may retain the same bin shortcut.
                        // Re-publish for that viewport even if the value is stable.
                        recycle = {};
                    } else if (!state->demand.recycleDirty && (recycleChanged || !recycleLinks.retired.empty())) {
                        auto& changed = state->changedRecycleIcons;
                        changed = recycleLinks.retired;
                        if (recycleChanged) changed.insert(changed.end(), recycleLinks.icons.begin(), recycleLinks.icons.end());
                        anyChanged = true;
                    }
                    if (doTheme && state->lightTheme != nextLight) { state->lightTheme = nextLight; anyChanged = true; }
                    if (doAudio && (state->audio.available != nextAudio.available ||
                                    state->audio.muted != nextAudio.muted ||
                                    state->audio.volume != nextAudio.volume)) {
                        state->audio = nextAudio;
                        anyChanged = true;
                    }
                    if (doBattery) {
                        if (state->battery.available != nextBattery.available) batteryAvailChanged = true;
                        if (batteryAvailChanged || state->battery.charging != nextBattery.charging ||
                            state->battery.acOnline != nextBattery.acOnline ||
                            state->battery.powerSaver != nextBattery.powerSaver ||
                            state->battery.percent != nextBattery.percent ||
                            state->battery.remainingMinutes != nextBattery.remainingMinutes) {
                            state->battery = nextBattery;
                            anyChanged = true;
                        }
                    }
                    if (doNetwork && (state->network.connected != nextNetwork.connected ||
                                      state->network.ethernet != nextNetwork.ethernet ||
                                      state->network.wifi != nextNetwork.wifi ||
                                      state->network.signal != nextNetwork.signal ||
                                      state->network.label != nextNetwork.label)) {
                        state->network = std::move(nextNetwork);
                        anyChanged = true;
                    }
                    if (doTray && state->demand.PublishTray(state->trayPresence.wechat != nextTray.wechat ||
                                                          state->trayPresence.qq != nextTray.qq)) {
                        state->trayPresence = nextTray;
                        trayChanged = true;
                        anyChanged = true;
                    }
                    if (batteryAvailChanged) state->batteryChanged = true;
                    if (trayChanged) state->trayChanged = true;
                }
                if ((anyChanged || runningChanged) && target && IsWindow(target)) {
                    PostMessageW(target, TelemetryUpdated, 0, 0);
                }
                // A cold desktop can involve redirected folders. Publish
                // time-sensitive status first, then warm the application grid.
                if (readDesktop) {
                    auto paths = dock_sources::DesktopPaths();
                    {
                        std::lock_guard lock(state->mutex);
                        if (state->stop) break;
                        if (state->requestDesktop) continue; // changed again during enumeration
                        state->desktop = std::move(paths);
                    }
                    if (target) PostMessageW(target, TelemetryUpdated, 0, 0);
                }
            }
            dock_sources::ResetLiveAudioCache();
            if (needUninit) CoUninitialize();
        });
    } catch (...) {
        telemetryState.reset();
    }
}
void DockSession::Impl::RefreshPowerStatus() {
    if (!telemetryState) return;
    {
        std::lock_guard lock(telemetryState->mutex);
        if (telemetryState->paused || !telemetryState->wantBattery || telemetryState->wakeBattery) return;
        telemetryState->wakeBattery = true;
    }
    telemetryState->cv.notify_one();
}
void DockSession::Impl::SyncTelemetryOptions(bool wake, bool crossedOtherWindow, bool wakeRunning) {
    if (!telemetryState) return;
    const bool panel = quickPanel.Visible();
    if (panel && !panelTelemetry && !gameIdle && helper) SetTimer(helper, StatusTimer, StatusPollMs, nullptr);
    panelTelemetry = panel;
    {
        std::lock_guard lock(telemetryState->mutex);
        telemetryState->paused = gameIdle;
        telemetryState->wantAudio = (prefs.showStatusCapsule && prefs.showStatusVolume) || panel;
        telemetryState->wantBattery = (prefs.showStatusCapsule && prefs.showStatusBattery) || panel;
        telemetryState->wantNetwork = (prefs.showStatusCapsule && prefs.showStatusNetwork) || panel;
        telemetryState->wantIme = prefs.showStatusCapsule && prefs.showImeIndicator;
        const bool imeChanged = telemetryState->imeTarget.Select(lastExternalForeground, crossedOtherWindow);
        if (wake) telemetryState->wakeNow = true;
        if (imeChanged && !gameIdle && telemetryState->wantIme) telemetryState->wakeIme = true;
        if (wakeRunning) telemetryState->wakeRunning = true;
    }
    telemetryState->cv.notify_one();
}
void DockSession::Impl::StopTelemetryWorker() {
    if (telemetryState) {
        {
            std::lock_guard lock(telemetryState->mutex);
            telemetryState->stop = true;
            telemetryState->target = nullptr;
        }
        telemetryState->cv.notify_all();
    }
    if (telemetryThread.joinable()) telemetryThread.join();
    telemetryState.reset();
    liveTrayPresenceReady = false;
    liveImeReady = false;
    cachedRunningApps.reset();
}
void DockSession::Impl::PullTelemetrySnapshot() {
    if (!telemetryState) return;
    bool needRefresh = false;
    std::vector<std::wstring> changedRecycleIcons;
    bool primeIcons = false;
    {
        std::lock_guard lock(telemetryState->mutex);
        if (!telemetryState->ready) return;
        if (telemetryState->desktop) {
            if (!launchpadDesktopValid && prefs.launchpadEnabled) {
                launchpadDesktop = std::move(*telemetryState->desktop);
                launchpadDesktopValid = true;
                reloadIconLinks = true;
                firstPage.reset();
                primeIcons = true;
            }
            telemetryState->desktop.reset();
        }
        liveLightTheme = telemetryState->lightTheme;
        liveAudio = telemetryState->audio;
        liveBattery = telemetryState->battery;
        liveNetwork = telemetryState->network;
        liveTrayPresence = telemetryState->trayPresence;
        liveTrayPresenceReady = telemetryState->demand.trayReady;
        if (telemetryState->imeTarget.Ready()) {
            liveIme = telemetryState->ime;
            liveImeReady = true;
        }
        const bool runningChanged = telemetryState->runningApps && cachedRunningApps != telemetryState->runningApps;
        if (runningChanged) cachedRunningApps = telemetryState->runningApps;
        needRefresh = telemetryState->batteryChanged || telemetryState->trayChanged || runningChanged;
        changedRecycleIcons.swap(telemetryState->changedRecycleIcons);
        telemetryState->batteryChanged = false;
        telemetryState->trayChanged = false;
    }
    UpdateTrayStatus();
    if (!changedRecycleIcons.empty()) icons.Invalidate(changedRecycleIcons);
    // Reproject the published snapshot. SettleTimer requests a new scan for real window events.
    if (needRefresh && helper) Refresh();
    if (primeIcons && !firstPage && !gameIdle) UpdateIcons();
}

DockWindow& DockSession::Impl::ActiveDock() const { return *docks[activeSlot]; }
DockWindowPorts DockSession::Impl::Ports(std::size_t slot) {
    DockWindowPorts ports{};
    ports.verification = options.verification;
    ports.icon = [this](const dock::Item& item) { return Icon(item); };
    if (!options.verification) {
        ports.openUsage = [this, slot] {
            activeSlot = slot;
            OpenPanel(false, DockWindow::None, control_center::Page::Usage);
        };
        ports.statusImage = [this, slot](const DockSystemTrayStatus& status, const DockStatusLayout& layout) {
            if (statusLayouts.size() <= slot) statusLayouts.resize(slot + 1);
            statusLayouts[slot] = layout;
            return quickPanel.StatusImage(status, layout);
        };
    }
    ports.activate = [this,slot](std::size_t index) { activeSlot=slot; Activate(ResolveDockItem(index)); };
    ports.context = [this,slot](std::size_t index, POINT point) { activeSlot=slot; DockMenu(ResolveDockItem(index), point); };
    ports.place = [this,slot](std::size_t index, std::size_t pinnedSlot, std::size_t lumePosition) {
        activeSlot=slot; Place(ResolveDockItem(index), pinnedSlot, lumePosition);
    };
    ports.overLaunchpad = [this](POINT screen) {
        return prefs.launchpadEnabled && launchpad.ContainsScreenPoint(screen);
    };
    ports.dropToLaunchpad = [this, slot](const dock::Item& item, POINT screen, bool toIcon) {
        activeSlot = slot;
        return AddDockApp(item, screen, toIcon);
    };
    ports.addApplications = [this, slot](const std::vector<std::string>& paths) {
        activeSlot = slot;
        return DropPathsToLaunchpad(paths);
    };
    ports.drop = [this](const std::vector<std::string>& paths, std::size_t slot) { return DropPaths(paths, slot); };
    ports.collect = [this](const std::string& path, const std::string& key) {
        if (!dock::IsCollectionKey(key) || !OnDock(key.substr(11)) || !dock::IsPinned(prefs, path, pathKey)) return false;
        return DropIntoCollection({path}, key.substr(11));
    };
    ports.dropCollection = [this](const std::vector<std::string>& paths, const std::string& key) {
        return dock::IsCollectionKey(key) && DropIntoCollection(paths, key.substr(11));
    };
    ports.acceptsDrop = [this](const dock::Item& item) {
        if (item.kind != dock::Kind::Pinned || item.path.empty()) return false;
        if (RecycleBinItem(item.path) || dock_sources::IsLocalDirectory(item.path)) return false;
        return HasAppDropExtension(item.path) || (!item.target.empty() && HasAppDropExtension(item.target));
    };
    ports.openWithFiles = [](const std::vector<std::string>& paths, const dock::Item& item) {
        if (paths.empty() || item.path.empty()) return false;
        std::vector<std::wstring> widePaths;
        widePaths.reserve(paths.size());
        for (const auto& p : paths) widePaths.push_back(OrganizerWide(p));
        return OpenApplicationWithFiles(OrganizerWide(item.path), widePaths);
    };
    ports.discard = [this](const dock::Item& item) { Discard(item); };
    ports.cover = [this](const dock::Item& item) { return Cover(item); };
    ports.windowsFor = [this](const dock::Item& item) {
        const auto& target = !item.runningProgram.empty() ? item.runningProgram :
                             !item.target.empty() ? item.target : item.path;
        if (IsLumePath(target) && options.managerWindow) {
            const HWND window = options.managerWindow();
            std::vector<dock::ProgramWindow> result;
            if (window && IsWindow(window) && (!managerVisible || managerVisible()) && IsWindowVisible(window))
                result.push_back({target, "HaloDesk", reinterpret_cast<std::uint64_t>(window), IsIconic(window) != FALSE});
            return result;
        }
        return dock_sources::ProgramWindowsFor(target, item.kind == dock::Kind::Pinned && item.runningProgram.empty());
    };
    ports.focusWindow = [this](std::uint64_t handle) {
        EndSummon();
        const HWND managerHwnd = options.managerWindow ? options.managerWindow() : nullptr;
        if (managerHwnd && reinterpret_cast<HWND>(handle) == managerHwnd && options.presentManager) {
            options.presentManager();
            return;
        }
        dock_sources::FocusWindow(handle);
    };
    ports.systemTray = [this] { return trayStatus; };
    ports.workAreaChanged = [this] {
        if (!helper || stopped) return;
        checkedScreens = 0;
        SetTimer(helper, SettleTimer, 50, nullptr);
    };
    ports.middleClick = [this,slot](std::size_t index) { activeSlot=slot; MiddleActivate(ResolveDockItem(index)); };
    ports.closeWindow = [this](std::uint64_t handle) { ClosePreviewWindow(handle); };
    ports.wheel = [this,slot](std::size_t index, int delta) { activeSlot=slot; HandleWheel(ResolveDockItem(index), delta); };
    ports.previewContext = [this,slot](std::uint64_t handle, POINT screen) { activeSlot=slot; PreviewWindowMenu(handle, screen); };
    return ports;
}
std::vector<DisplayMonitor> DockSession::Impl::ReadScreens() const {
    return options.monitors ? options.monitors() : ConnectedDisplayMonitors();
}
int DockSession::Impl::Primary(const std::vector<DisplayMonitor>& inventory) {
    const auto found = std::find_if(inventory.begin(), inventory.end(), [](const auto& monitor) { return monitor.primary; });
    return found == inventory.end() ? 1 : static_cast<int>(found - inventory.begin()) + 1;
}
std::string DockSession::Impl::ScreenIdentity(const std::vector<DisplayMonitor>& inventory, int screen) {
    if (screen <= 0 || screen > static_cast<int>(inventory.size())) return {};
    return OrganizerUtf8(DisplayMonitorIdentity(inventory[screen - 1]));
}
void DockSession::Impl::BindLegacyScreen() {
    if (prefs.screen > 0 && prefs.screenIdentity.empty())
        prefs.screenIdentity = ScreenIdentity(screens, prefs.screen);
}
int DockSession::Impl::SelectedScreen(const std::vector<DisplayMonitor>& inventory) const {
    return DisplayMonitorSelection(inventory, prefs.screen, OrganizerWide(prefs.screenIdentity));
}
std::vector<DisplayMonitor> DockSession::Impl::Targets() const {
    if (screens.empty()) return {};
    const auto primary = Primary(screens);
    if (prefs.screen != 0) {
        const int selected = SelectedScreen(screens);
        return {screens[(selected ? selected : primary) - 1]};
    }
    auto result = screens;
    std::swap(result.front(), result[primary - 1]);
    return result;
}
void DockSession::Impl::StopDocks() {
    minimizeApps.reset();
    minimizeClick = {};
    volumeWheel = {};
    quickPanel.Hide();
    EndSummon();
    for (auto& window : docks) window->Stop();
    projected.clear();
    activeSlot = 0;
}
bool DockSession::Impl::DragHover(POINT point, bool shortcut) {
    for (std::size_t slot = 0; slot < projected.size(); ++slot) {
        if (!docks[slot]->DragHover(point, shortcut)) continue;
        if (slot != activeSlot) ActiveDock().DragLeave();
        activeSlot = slot;
        return true;
    }
    ActiveDock().DragLeave();
    return false;
}

DockSession::Impl::Impl(HINSTANCE i, DockSessionOptions o, Notify n, std::function<void()> manager, std::function<void()> settings,
     std::function<bool()> visible, settings::IFileStore* f)
    : instance(i), options(std::move(o)), notify(std::move(n)), openManager(std::move(manager)),
      openSettings(std::move(settings)), managerVisible(std::move(visible)), files(f ? *f : local),
      launchpad(i, LaunchpadPorts{
          [this] {
              if (!collectionId.empty()) {
                  if (const auto* collection = dock::FindCollection(prefs, collectionId))
                      return dock::CollectionItems(*collection, pathKey);
                  return std::vector<dock::Entry>{};
              }
              EnsureDesktopPaths();
              return dock::LaunchpadItems(launchpadDesktop, prefs.added, prefs.order, pathKey,
                                          searchKey, prefs.collections, prefs.removed);
          },
          [this](const std::vector<dock::Entry>& all, const std::string& query) { return dock::Filter(all, query, searchKey); },
          [this](const std::string& path) { return icons.Find(OrganizerWide(path)); },
          [this](const dock::Entry& entry) { OpenEntry(entry); },
          [this](const dock::Entry& entry, POINT point) { EntryMenu(entry, point); },
          [this](POINT point) { AddMenu(point); },
          [this] { UpdateIcons(); },
          [this] { BackCollection(); },
          [this](const std::string& id, const std::string& title) { RenameCollectionEntry(id, title); },
          [this](const std::vector<std::string>& paths, const std::string& id) { return DropIntoCollection(paths, id); },
          [this](const std::vector<std::string>& paths) { return DropPathsToLaunchpad(paths); },
          [this](const dock::Entry& entry, const std::string& id) { return MoveIntoCollection(entry, id); },
          [this](const dock::Entry& entry) { return RemoveCollectionMember(entry); },
          [this](std::vector<std::string> order) { ArrangeLaunchpad(std::move(order)); },
          [this](POINT screen) { return DragHover(screen); },
          [this](const dock::Entry& entry, POINT screen) {
              if (entry.kind == dock::EntryKind::Command || entry.kind == dock::EntryKind::Window) return false;
              if (!DragHover(screen)) return false;
              if (entry.collection) {
                  const auto gap = ActiveDock().DragSlot();
                  ActiveDock().DragLeave();
                  if (gap == DockWindow::None) return false;
                  auto next = prefs;
                  if (dock::PinCollection(next, entry.collectionId, pathKey, gap) != dock::Change::Changed) return false;
                  const bool saved = Apply(std::move(next));
                  Changed(saved);
                  return saved;
              }
              const bool accepted = ActiveDock().DropPathsAt({entry.path}, screen, true);
              ActiveDock().DragLeave();
              return accepted;
          },
          [this] { ActiveDock().DragLeave(); },
          {},
          [this](bool maximized) {
              auto next = prefs;
              next.launchpadMaximized = maximized;
              Update(next);
          },
          [this](const std::string& query) -> std::vector<dock::Entry> {
              std::vector<dock::Entry> matches;
              if (query.empty()) return matches;
              const auto qk = searchKey(query);
              if (qk.empty()) return matches;
              for (const auto& win : dock_sources::ProgramWindows()) {
                  if (win.title.empty() && win.executable.empty()) continue;
                  const auto tk = searchKey(win.title);
                  const auto nk = searchKey(dock::EntryName(win.executable));
                  if (tk.find(qk) != std::string::npos || nk.find(qk) != std::string::npos) {
                      dock::Entry e;
                      e.kind = dock::EntryKind::Window;
                      e.windowHandle = win.handle;
                      e.path = win.executable;
                      e.name = win.title.empty() ? dock::EntryName(win.executable) : win.title;
                      e.subtitle = u8"已打开窗口";
                      matches.push_back(std::move(e));
                      if (matches.size() >= 8) break;
                  }
              }
              return matches;
          },
          [this](const std::string& text) { return CopyUtf8ToClipboard(launchpad.Handle(), text); },
          [this](dock::QuickCommandId cmd) { ExecuteQuickCommand(cmd); },
          [this] { UpdateIcons(); },
          [this] { return prefs.categoriesEnabled ? prefs.categories : std::vector<dock::Collection>{}; },
          [this](const std::string& id) { return CategoryEntries(id); },
          [this](const dock::Entry& entry, const std::string& id) {
              return !entry.collection && entry.kind == dock::EntryKind::File && SetMembership(entry.path, id, true);
          },
          [this](const std::vector<std::string>& paths, const std::string& id) {
              return DropPathsToLaunchpad(paths, id);
          }}),
      collectionPopup(i, PopupPorts(), LaunchpadWindow::Presentation::CollectionPopup) {
    std::wstring module(32768, L'\0');
    const auto moduleLength = GetModuleFileNameW(nullptr, module.data(), static_cast<DWORD>(module.size()));
    if (moduleLength && moduleLength < module.size()) {
        module.resize(moduleLength);
        artworkDirectory = std::filesystem::path(module).parent_path() / L"ui/assets/dock";
    } else module.clear();
    if (const auto normalized = organizer::NormalizeLocalPath(OrganizerUtf8(module))) lumePath = *normalized;
    docks.push_back(std::make_unique<DockWindow>(instance, Ports(0)));
    screens = ReadScreens();
    Load();
    BindLegacyScreen();
}
void DockSession::Impl::EnsureDesktopPaths() {
    if (launchpadDesktopValid) return;
    launchpadDesktop = dock_sources::DesktopPaths();
    reloadIconLinks = true;
    launchpadDesktopValid = true;
    firstPage.reset();
}
void DockSession::Impl::RequestDesktopPaths() {
    if (!telemetryState || !prefs.launchpadEnabled || launchpadDesktopValid) return;
    {
        std::lock_guard lock(telemetryState->mutex);
        telemetryState->desktop.reset();
        telemetryState->requestDesktop = true;
    }
    telemetryState->cv.notify_one();
}
void DockSession::Impl::ExecuteQuickCommand(dock::QuickCommandId cmd) {
    launchpad.Hide();
    EndSummon();
    switch (cmd) {
    case dock::QuickCommandId::Lock: ExecuteStartQuickCommand(116); break;
    case dock::QuickCommandId::Sleep: ExecuteStartQuickCommand(117); break;
    case dock::QuickCommandId::RestartExplorer:
        ShellExecuteW(nullptr, L"open", L"cmd.exe", L"/c taskkill /f /im explorer.exe && start explorer.exe", nullptr, SW_HIDE);
        break;
    case dock::QuickCommandId::Settings:
        if (openSettings) openSettings();
        break;
    case dock::QuickCommandId::TaskManager: ExecuteStartQuickCommand(111); break;
    }
}
void DockSession::Impl::ToggleKeepAwake() {
    keepAwake = !keepAwake;
    if (keepAwake) {
        SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
    } else {
        SetThreadExecutionState(ES_CONTINUOUS);
    }
    UpdateTrayStatus();
}
bool DockSession::Impl::RunCountdown(UINT duration) {
    if (!helper || !duration || !SetTimer(helper, FocusTimer, duration, nullptr)) return false;
    focusEnds = GetTickCount64() + duration;
    pausedMs = 0;
    return true;
}
void DockSession::Impl::StopCountdown() {
    if (helper) KillTimer(helper, FocusTimer);
    focusEnds = pausedMs = timerTotal = 0;
}
void DockSession::Impl::SetFocus(bool active, int minutes) {
    if (focusActive == active) return;
    if (active) {
        const auto duration = static_cast<UINT>(std::clamp(minutes, 5, 240) * 60000);
        if (!RunCountdown(duration)) return;
        timerTotal = duration / 1000;
        focusSetQuiet = !doNotDisturb;
    } else StopCountdown();
    focusActive = active;
    if (focusSetQuiet) {
        doNotDisturb = active;
        if (!active) focusSetQuiet = false;
    }
    if (onDoNotDisturbToggle) onDoNotDisturbToggle(doNotDisturb || focusActive);
    if (ready && !stopped) UpdateTrayStatus();
}
void DockSession::Impl::ToggleDoNotDisturb() {
    focusSetQuiet = false;
    doNotDisturb = !doNotDisturb;
    if (onDoNotDisturbToggle) onDoNotDisturbToggle(doNotDisturb || focusActive);
    UpdateTrayStatus();
}
void DockSession::Impl::PreviewWindowMenu(std::uint64_t handle, POINT point) {
    if (stopped || !ready || !handle) return;
    const bool topmost = dock_sources::IsWindowTopmost(handle);
    std::vector<LumeWidgetMenu::Action> actions;
    actions.push_back({topmost ? L"✓ 取消置顶窗口" : L"置顶窗口 (Always on Top)", 1});
    if (screens.size() > 1) actions.push_back({L"移至另一屏幕", 2});
    actions.push_back({L"", 0});
    actions.push_back({L"关闭窗口", 3});
    UINT command = 0;
    {
        MenuHoverGuard guard(this);
        command = Menu([&] {
            return LumeWidgetMenu::ShowItems(ActiveDock().Handle(), point, actions, true,
                                             LumeWidgetMenu::Scope::Application, true);
        });
    }
    if (stopped || !ready || !command) return;
    if (command == 1) dock_sources::ToggleWindowTopmost(handle);
    else if (command == 2) dock_sources::MoveWindowToNextMonitor(handle);
    else if (command == 3) ClosePreviewWindow(handle);
}
void DockSession::Impl::ShowFolderFlyout(const std::string& folderPath, std::size_t index) {
    if (collectionPopup.Visible() && popupFolderPath == folderPath) {
        collectionPopup.Hide();
        popupFolderPath.clear();
        return;
    }
    launchpad.Hide();
    popupId.clear();
    popupFolderPath = folderPath;
    collectionPopup.SetCollection("folder:" + folderPath, dock::EntryName(folderPath));
    RECT anchor = ActiveDock().IconBounds(index);
    if (IsRectEmpty(&anchor)) anchor = ActiveDock().ScreenBounds();
    if (!collectionPopup.Show(anchor, prefs.frosted, prefs.edge, prefs.transparent, prefs.acrylic, interactionDock)) {
        popupFolderPath.clear();
        OpenOrganizerTarget(OrganizerWide(folderPath));
    } else {
        UpdateIcons();
    }
}
LaunchpadPorts DockSession::Impl::PopupPorts() {
    LaunchpadPorts p;
    p.entries = [this] {
        if (!popupFolderPath.empty()) {
            std::vector<dock::Entry> entries;
            for (const auto& path : dock_sources::DirectoryEntriesNewestFirst(popupFolderPath, 64)) {
                dock::Entry e;
                e.path = path;
                e.name = dock::EntryName(path);
                entries.push_back(std::move(e));
            }
            return entries;
        }
        const auto* collection = dock::FindCollection(prefs, popupId);
        return collection ? dock::CollectionItems(*collection, pathKey) : std::vector<dock::Entry>{};
    };
    p.icon = [this](const std::string& path) { return icons.Find(OrganizerWide(path)); };
    p.visibility = [this] { UpdateIcons(); };
    p.pageChanged = p.visibility;
    p.open = [this](const dock::Entry& entry) {
        OpenOrganizerTarget(OrganizerWide(entry.path));
    };
    p.context = [this](const dock::Entry& entry, POINT point) {
        if (!popupFolderPath.empty()) {
            // A modal menu can pump a collection refresh. Keep the selected
            // entry and its original folder stable until the command returns.
            const auto folder = popupFolderPath;
            const dock::Item item{dock::Kind::Pinned, entry.path, entry.name};
            const bool pinned = dock::IsPinned(prefs, item.path, pathKey);
            const auto apps = AppsCommand(item);
            std::vector<LumeWidgetMenu::Action> rows{
                {L"打开", 1},
                {L"在资源管理器中显示", 2},
                {L"在资源管理器中打开文件夹", 3},
                {pinned ? L"从 Dock 取消固定" : L"固定到 Dock", 4},
            };
            if (apps) {
                rows.push_back({apps == dock_menu::AddToApps ? L"添加到应用" : L"在应用中显示", apps});
                if (prefs.categoriesEnabled && !prefs.categories.empty())
                    rows.push_back({L"应用分类…", dock_menu::EditCategories});
            }
            const UINT cmd = Menu([&] {
                return LumeWidgetMenu::ShowItems(collectionPopup.Handle(), point, rows, true,
                                                 LumeWidgetMenu::Scope::Application, true);
            });
            if (stopped || !ready || !cmd) return;
            if (cmd == dock_menu::ShowInApps) collectionPopup.Hide();
            if (RunAppsCommand(cmd, item, collectionPopup.Handle(), point)) return;
            if (cmd == 1) OpenOrganizerTarget(OrganizerWide(item.path));
            else if (cmd == 2) { collectionPopup.Hide(); RevealPath(item.path); }
            else if (cmd == 3) { collectionPopup.Hide(); OpenOrganizerTarget(OrganizerWide(folder)); }
            else if (cmd == 4) {
                auto next = prefs;
                const auto change = pinned ? dock::Unpin(next, item.path, pathKey) : dock::Pin(next, item.path, pathKey);
                if (change == dock::Change::Limit) { error = "limit"; Changed(false); }
                else if (change == dock::Change::Changed) Update(std::move(next));
            }
            return;
        }
        PopupEntryMenu(entry, point);
    };
    p.backgroundContext = [this](POINT point) {
        if (!popupFolderPath.empty()) {
            const auto folder = popupFolderPath;
            const UINT cmd = Menu([&] {
                return LumeWidgetMenu::ShowItems(collectionPopup.Handle(), point, {
                    {L"在资源管理器中打开文件夹", 1},
                }, true, LumeWidgetMenu::Scope::Application, true);
            });
            if (cmd == 1) { collectionPopup.Hide(); OpenOrganizerTarget(OrganizerWide(folder)); }
            return;
        }
        PopupMenu(point);
    };
    p.back = [this] { popupFolderPath.clear(); collectionPopup.Hide(); };
    p.rename = [this](const std::string& id, const std::string& title) {
        if (popupFolderPath.empty()) RenameCollectionEntry(id, title);
    };
    p.dropIntoCollection = [this](const std::vector<std::string>& paths, const std::string& id) {
        return popupFolderPath.empty() && DropIntoCollection(paths, id);
    };
    p.dropPaths = [this](const std::vector<std::string>& paths) {
        return popupFolderPath.empty() && DropIntoCollection(paths, popupId);
    };
    p.arrange = [this](std::vector<std::string> paths) {
        if (!popupFolderPath.empty()) return;
        auto next = prefs;
        if (dock::ArrangeCollection(next, popupId, std::move(paths), pathKey) == dock::Change::Changed) Update(next);
    };
    p.dragOutside = [this](POINT point) { return DragHover(point, popupFolderPath.empty()); };
    p.dropOutside = [this](const dock::Entry& entry, POINT point) {
        if (!popupFolderPath.empty()) {
            if (!DragHover(point, false)) { ActiveDock().DragLeave(); return false; }
            const bool accepted = ActiveDock().DropPathsAt({entry.path}, point);
            ActiveDock().DragLeave();
            return accepted;
        }
        return DropMember(entry, point, popupId);
    };
    p.leaveOutside = [this] { ActiveDock().DragLeave(); };
    return p;
}
bool DockSession::Impl::OnDock(const std::string& id) const {
    return std::find(prefs.dockCollections.begin(), prefs.dockCollections.end(), id) != prefs.dockCollections.end();
}
void DockSession::Impl::ShowCollection(const std::string& id) {
    const auto* collection = dock::FindCollection(prefs, id);
    if (!collection) return;
    if (collectionPopup.Visible() && popupId == id && popupFolderPath.empty()) { collectionPopup.Hide(); return; }
    launchpad.Hide();
    popupFolderPath.clear();
    popupId = id;
    collectionPopup.SetCollection(id, collection->title);
    RECT anchor = ActiveDock().ScreenBounds();
    for (std::size_t n = 0; n < items.size(); ++n)
        if (items[n].kind == dock::Kind::Collection && items[n].path == dock::CollectionKey(id)) { anchor = ActiveDock().IconBounds(n); break; }
    if (!collectionPopup.Show(anchor, prefs.frosted, prefs.edge, prefs.transparent, prefs.acrylic, interactionDock)) { error = "collection-popup"; Changed(false); }
}
void DockSession::Impl::SyncPopup() {
    if (!collectionPopup.Visible()) return;
    if (!popupFolderPath.empty()) {
        collectionPopup.SetMaterial(prefs.frosted, prefs.transparent, prefs.acrylic);
        return;
    }
    const auto* collection = dock::FindCollection(prefs, popupId);
    if (!collection || !OnDock(popupId)) { collectionPopup.Hide(); return; }
    collectionPopup.SetCollection(popupId, collection->title);
    collectionPopup.SetMaterial(prefs.frosted, prefs.transparent, prefs.acrylic);
}
void DockSession::Impl::CollectionMenu(const std::string& id, HWND owner, POINT point) {
    const auto* found = dock::FindCollection(prefs, id);
    if (!found) return;
    const auto title = found->title;
    const UINT command = Menu([&] { return LumeWidgetMenu::ShowLaunchpadCollection(owner, point); });
    if (stopped || !ready) return;
    if (command == RenameCollectionCommand) {
        if (!collectionPopup.Visible() || popupId != id) ShowCollection(id);
        collectionPopup.BeginRename(id, title);
    } else if (command == DeleteCollectionCommand) DeleteCollection(id);
}
void DockSession::Impl::PopupMenu(POINT point) { const auto id = popupId; CollectionMenu(id, collectionPopup.Handle(), point); }
bool DockSession::Impl::DropMember(const dock::Entry& entry, POINT point, const std::string& id) {
    if (!DragHover(point)) { ActiveDock().DragLeave(); return false; }
    const auto target = ActiveDock().CollectionTarget();
    const auto slot = ActiveDock().DragSlot();
    if (!target.empty() && !dock::IsCollectionKey(target)) {
        const bool accepted = ActiveDock().DropPathsAt({entry.path}, point);
        ActiveDock().DragLeave();
        return accepted;
    }
    ActiveDock().DragLeave();
    if (dock::IsCollectionKey(target))
        return target != dock::CollectionKey(id) && DropIntoCollection({entry.path}, target.substr(11));
    if (slot == DockWindow::None) return false;
    auto next = prefs;
    const auto change = dock::MoveFromDockCollection(next, id, entry.path, slot, pathKey, lumePath);
    if (change == dock::Change::Limit) { error = "limit"; Changed(false); return false; }
    if (change != dock::Change::Changed) return false;
    const bool ok = Apply(std::move(next));
    Changed(ok);
    if (ok) launchpad.Refresh();
    return ok;
}
void DockSession::Impl::PopupEntryMenu(const dock::Entry& entry, POINT point) {
    const auto path = entry.path;
    const auto id = popupId;
    const auto pinned = dock::IsPinned(prefs, path, pathKey);
    const auto command = Menu([&] { return LumeWidgetMenu::ShowDockItem(collectionPopup.Handle(), point, pinned, false, true,
        false, false, false, false, true, false, false, !IsManagedShellLocationShortcut(path),
        prefs.launchpadEnabled ? dock_menu::ShowInApps : 0,
        prefs.launchpadEnabled && prefs.categoriesEnabled && !prefs.categories.empty()); });
    if (stopped || !ready) return;
    if (command == Reveal) { collectionPopup.Hide(); RevealPath(path); return; }
    if (command == dock_menu::ShowInApps) { collectionPopup.Hide(); ShowApp(path); return; }
    if (command == dock_menu::EditCategories) { MembershipMenu(collectionPopup.Handle(), point, path); return; }
    auto next = prefs;
    const auto change = command == Pin ? dock::Pin(next, path, pathKey)
                      : command == Unpin ? dock::Unpin(next, path, pathKey)
                      : command == RemoveFromCollectionCommand ? dock::RemoveFromCollection(next, id, path, pathKey)
                      : dock::Change::Unchanged;
    if (change == dock::Change::Limit) { error = "limit"; Changed(false); return; }
    if (change == dock::Change::Changed) { Update(std::move(next)); launchpad.Refresh(); }
}
DockSession::Impl::~Impl() { Shutdown(); }

bool DockSession::Impl::Runtime(const dock::Preferences& value) {
    SyncEmbeddedTray();
    if (!value.enabled) {
        ready = false;
        launchpad.Stop();
        collectionPopup.Stop();
        StopDocks();
        DestroyHelper(true);
        items.clear();
        return true;
    }
    if (!CreateHelper()) {
        diag::Log("dock", "helper creation failed, win32=" + std::to_string(GetLastError()));
        return false;
    }
    ready = true;
    if (value.nativeSystemPanel) panelShortcut.Stop();
    if (nativeSystemTray) {
        quickPanel.StopTray();
        trayPrograms.clear();
    }
    if (!Refresh(true)) return false;
    if (!nativeSystemTray && !options.verification &&
        !quickPanel.StartTray([this](const auto& icon) { NotifyAttention({}, icon.pid, nullptr, &icon); },
                              [this](const auto& programs) { TrayProgramsChanged(programs); })) {
        diag::Log("dock", "Unable to start Smooth notification area");
        if (applying) return false;
    }
    launchpad.SetBounce(value.bounce);
    collectionPopup.SetBounce(value.bounce);
    if (value.launchpadEnabled) {
        RequestDesktopPaths();
        launchpad.SetMaterial(value.frosted, value.transparent, value.acrylic);
        launchpad.SetBackdropTransparent(value.launchpadTransparent);
        collectionPopup.SetMaterial(value.frosted, value.transparent, value.acrylic);
        collectionPopup.SetBackdropTransparent(value.launchpadTransparent);
        if (!launchpad.SetAppearance(value.launchpadScale, value.launchpadIconScale)) {
            diag::Log("dock", "launchpad appearance failed");
            return false;
        }
        launchpad.SetMaximized(value.launchpadMaximized);
    } else {
        launchpad.Stop();
    }
    return ActiveDock().Visible();
}
void DockSession::Impl::SetGameIdle(bool idle, HWND foregroundGame) {
    policyIdle = idle;
    DWORD pid = 0;
    if (foregroundGame && !GetWindowThreadProcessId(foregroundGame, &pid)) foregroundGame = nullptr;
    const bool changed = gameWindow != foregroundGame || gamePid != pid;
    gameWindow = foregroundGame;
    gamePid = pid;
    if (interactionDock && changed) EndSummon();
    if (changed && gameIdle == idle && ready && helper && !stopped &&
        (prefs.summonMode == dock::SummonMode::Edge || prefs.topmost)) {
        UpdateSummonTriggers(true);
        return;
    }
    SyncGameIdle();
}
void DockSession::Impl::SyncGameIdle() {
    const bool idle = policyIdle && !interactionDock;
    if (gameIdle==idle) {
        if (ready && helper && !stopped) SyncPanelShortcut();
        return;
    }
    gameIdle=idle;
    if (idle) { minimizeClick = {}; minimizeApps.reset(); }
    if (!idle && !ready && prefs.enabled && !stopped && restoreAttempts && !restoreTimer) ScheduleRestore();
    if (!helper || !ready || stopped) return;
    SyncPanelShortcut();
    for (std::size_t i=0;i<projected.size();++i) docks[i]->RefreshDesktopLayer();
    if (idle) {
        pendingLaunch = {};
        if (summoned) EndSummon();
        KillTimer(helper,PollTimer);
        KillTimer(helper,SettleTimer);
        KillTimer(helper,StatusTimer);
        KillTimer(helper,NotificationFollowupTimer);
        KillTimer(helper,VolumeHudTimer);
        volumeHudActive = false;
        notificationFollowups = 0;
        systemNotifications.SetPaused(true);
        quickPanel.Hide();
        SyncTelemetryOptions(false);
        launchpad.Hide();
        collectionPopup.Hide();
        playing.reset(); playingCheckedAt=0;
    } else {
        systemNotifications.SetPaused(!ClockVisible() || !prefs.showClockBadge);
        SyncTelemetryOptions(true);
        SetTimer(helper,PollTimer,3000,nullptr);
        SetTimer(helper,StatusTimer,StatusPollMs,nullptr);
        UpdateTrayStatus();
        Refresh(true);
    }
    if (prefs.summonMode == dock::SummonMode::Edge || prefs.topmost) UpdateSummonTriggers(true);
}
void DockSession::Impl::CancelRestore() {
    if (!restoreTimer) return;
    KillTimer(nullptr, restoreTimer);
    restoreTimers.erase(restoreTimer);
    restoreTimer = 0;
}
void CALLBACK DockSession::Impl::RetryRestore(HWND, UINT, UINT_PTR timer, DWORD) {
    const auto it = restoreTimers.find(timer);
    if (it == restoreTimers.end()) return;
    auto* self = it->second;
    if (self->applying) return;
    self->CancelRestore();
    if (self->stopped || self->gameIdle || !self->prefs.enabled) return;
    const bool recovered = self->Restore(true);
    if (self->notify && (recovered || !self->restoreTimer))
        self->notify(self->State(), !recovered);
}
void DockSession::Impl::ScheduleRestore() {
    static constexpr UINT delays[] = {750, 1500, 3000, 6000, 12000};
    if (restoreTimer || stopped || !prefs.enabled || restoreAttempts >= ARRAYSIZE(delays)) return;
    restoreTimer = SetTimer(nullptr, 0, delays[restoreAttempts++], RetryRestore);
    if (restoreTimer) restoreTimers.emplace(restoreTimer, this);
    else diag::Log("dock", "could not schedule recovery");
}
bool DockSession::Impl::Restore(bool retry) {
    if (stopped || applying) return false;
    CancelRestore();
    if (!retry) restoreAttempts = 0;
    applying = true;
    ResolveTargets();
    const bool ok = Runtime(prefs);
    if (!ok) {
        Runtime({});
        error = "runtime";
        ScheduleRestore();
        diag::Log("dock", restoreTimer ? "restore failed, retry pending" : "restore failed, no retries left");
    } else {
        UpdateSummonTriggers(true);
        error.clear();
        if (retry) diag::Log("dock", "restored after retry " + std::to_string(restoreAttempts));
        restoreAttempts = 0;
    }
    applying = false;
    return ok;
}
bool DockSession::Impl::Apply(dock::Preferences next, std::optional<bool> trayChoice) {
    if (stopped || applying || !dock::Valid(next, pathKey)) return false;
    applying = true;
    const auto previous = prefs;
    const bool previousTray = nativeSystemTray;
    nativeSystemTray = trayChoice.value_or(previousTray);
    const bool providerChanged = next.nativeSystemPanel != prefs.nativeSystemPanel || nativeSystemTray != previousTray;
    if (next.edge != prefs.edge || providerChanged) {
        quickPanel.Hide();
        collectionPopup.Hide();
        launchpad.Hide();
    }
    prefs = next;
    ResolveTargets();
    const bool ok = Runtime(next);
    // Save a concrete tray choice before changing the legacy combined bit.
    // A failed main save must leave the previous choice intact on restart.
    const bool choiceSaved = ok && (!providerChanged || SaveTrayChoice(nativeSystemTray));
    if (!choiceSaved || !Save(prefs)) {
        const bool restoredChoice = !choiceSaved || previousTray == nativeSystemTray || SaveTrayChoice(previousTray);
        nativeSystemTray = previousTray;
        prefs = previous;
        ResolveTargets();
        const bool rollback = Runtime(previous);
        if (rollback) CancelRestore();
        else if (previous.enabled) ScheduleRestore();
        UpdateSummonTriggers(true);
        error = rollback && restoredChoice ? (ok ? "save" : "runtime") : "rollback";
        applying = false;
        return false;
    }
    CancelRestore();
    restoreAttempts = 0;
    const bool summonEdgeChanged = next.summonMode != previous.summonMode || next.edge != previous.edge ||
        next.summonEnabled != previous.summonEnabled;
    if (summonEdgeChanged && (next.summonMode == dock::SummonMode::Edge || previous.summonMode == dock::SummonMode::Edge)) EndSummon();
    UpdateSummonTriggers(summonEdgeChanged);
    systemNotifications.SetPaused(gameIdle || !ClockVisible() || !prefs.showClockBadge);
    SyncTelemetryOptions(true);
    load = "loaded";
    error.clear();
    applying = false;
    SyncPopup();
    return true;
}
void DockSession::Impl::Changed(bool saved) { if (notify) notify(State(saved, saved), !saved); }
void DockSession::Impl::Update(dock::Preferences next) { const bool saved = Apply(std::move(next)); Changed(saved); }

void DockSession::Impl::Shutdown() {
    if (stopped) return;
    panelShortcut.Stop();
    SetFocus(false);
    StopCountdown();
    stopped = true;
    if (keepAwake) {
        keepAwake = false;
        SetThreadExecutionState(ES_CONTINUOUS);
    }
    quickPanel.Stop();
    control_center::ShutdownNativeControls();
    CancelRestore();
    ready = false;
    launchpad.Stop();
    collectionPopup.Stop();
    StopDocks();
    DestroyHelper();
}

DockSession::DockSession(HINSTANCE instance, DockSessionOptions options, Notify notify, std::function<void()> openManager,
                         std::function<void()> openSettings, std::function<bool()> managerVisible, settings::IFileStore* files)
    : impl_(std::make_unique<Impl>(instance, std::move(options), std::move(notify), std::move(openManager),
                                   std::move(openSettings), std::move(managerVisible), files)) {}
DockSession::~DockSession() = default;
bool DockSession::Restore() { return impl_->Restore(); }
void DockSession::SetMaterialSelectionHandler(MaterialSelectionHandler handler) { impl_->materialSelection=std::move(handler); }
std::optional<std::wstring> DockSession::HandlePage(ui::PageCommand command) { return impl_->HandlePage(command); }
std::wstring DockSession::State() const { return impl_->State(); }
bool DockSession::Running() const { return impl_->Running(); }
HWND DockSession::Handle() const { return impl_->ActiveDock().Handle(); }
RECT DockSession::MinimizeDestination(HWND source) const { return impl_->MinimizeDestination(source); }
void DockSession::SetGameIdle(bool idle, HWND game) { impl_->SetGameIdle(idle, game); }
bool DockSession::OwnsGameInteraction(HWND foreground) const { return impl_->OwnsGameInteraction(foreground); }
void DockSession::Refresh() { impl_->Refresh(); }
void DockSession::NotifyAttention(const std::string& source, std::uint32_t pid, std::wstring preview) {
    impl_->NotifyAttention(source, pid, nullptr, nullptr, std::move(preview));
}
void DockSession::ForgetTrayPreviews() {
    if (control_center::ForgetTrayPreviews(impl_->trayNotices)) impl_->UpdateTrayStatus();
}
void DockSession::ClearAttentionSource(const std::string& source) { impl_->ClearAttentionSource(source); }
dock_sources::SystemNotificationWatcher& DockSession::NotificationHistory() { return impl_->systemNotifications; }
bool DockSession::FocusActive() const { return impl_->focusActive; }
RECT DockSession::NotificationAnchor() const {
    if (!impl_->ready || impl_->stopped || impl_->gameIdle || impl_->activeSlot >= impl_->docks.size()) return {};
    const auto& bar = impl_->ActiveDock();
    // The restore probe deliberately sees applications *under* a summoned
    // Dock. They cannot cover its topmost capsule.
    if (!bar.Visible() || !window_layer::ContentVisible(bar.Handle()) ||
        !window_layer::ContentVisible(bar.BarHandle()) || bar.IsAutoHidden() ||
        (!bar.IsTemporarilySummoned() && bar.IsCoveredForNotification())) return {};
    const RECT bounds = bar.StatusBounds();
    return !IsRectEmpty(&bounds) && MonitorFromRect(&bounds, MONITOR_DEFAULTTONULL) ? bounds : RECT{};
}
bool DockSession::QuickPanelOpen() const { return impl_->quickPanel.IsOpen(); }
void DockSession::SetStatusCapsuleSuppressed(bool active) {
    // Only one Smooth toast exists. The active monitor may change before
    // dismissal, so release the toast's claim on every other Dock as well.
    for (std::size_t i = 0; i < impl_->docks.size(); ++i)
        impl_->docks[i]->SetStatusCapsuleSuppressed(active && i == impl_->activeSlot);
}
void DockSession::OpenUsage() { impl_->OpenPanel(false, DockWindow::None, control_center::Page::Usage); }
bool DockSession::ToggleLaunchpad() { return impl_->ToggleLaunchpad(); }
void DockSession::TriggerLaunchpad() { impl_->TriggerLaunchpad(); }
void DockSession::SetDoNotDisturbCallback(std::function<void(bool)> onToggle, bool initialState) {
    impl_->SetDoNotDisturbCallback(std::move(onToggle), initialState);
}
void DockSession::SetLaunchpadHotkey(const std::string& hotkey) { impl_->SetLaunchpadHotkey(hotkey); }
const dock::Preferences& DockSession::Snapshot() const { return impl_->prefs; }
void DockSession::Shutdown() { impl_->Shutdown(); }
}  // namespace lume::shell
